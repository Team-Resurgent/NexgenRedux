#include "audio/tracker.h"
#include "base/endian.h"
#include "audio/audio.h"
#include "base/memory.h"

#include <math.h>
#include <new>
#include <string.h>

// A song is read into one shape whichever it came from: patterns of cells, instruments of samples (a MOD's sample is
// an instrument of one), and the order the patterns play in. Pitches are notes (1 is C-0, 49 C-4) turned into periods:
// for XM's linear tables, 64 to a semitone; otherwise as the Amiga had them, 428 for C-4, which slides are made in.
namespace nx
{
    namespace
    {
        constexpr u32 kMaxChannels = 32;
        constexpr int kKeyOff = 97;

        struct Sample
        {
            i16* data = nullptr;
            u32 length = 0, loopStart = 0, loopLength = 0;
            u8 loop = 0;   // 0 none, 1 forward, 2 back and forth
            u8 volume = 64;
            u8 pan = 128;
            signed char finetune = 0;   // 128 to a semitone
            signed char relative = 0;   // semitones
        };

        struct Envelope
        {
            u16 x[12] = {};
            u16 y[12] = {};
            u8 points = 0, sustain = 0, loopStart = 0, loopEnd = 0;
            u8 flags = 0;   // 1 on, 2 sustain, 4 loop
        };

        struct Instrument
        {
            Sample* samples = nullptr;
            u32 sampleCount = 0;
            u8 map[96] = {};
            Envelope volume, pan;
            u16 fadeout = 0;
            u8 vibratoType = 0, vibratoSweep = 0, vibratoDepth = 0, vibratoRate = 0;   // its own vibrato, every note
        };

        struct Cell
        {
            u8 note, instrument, volume, effect, param;
        };

        struct Pattern
        {
            u32 rows = 64;
            Cell* cells = nullptr;   // rows by channels
        };

        struct Channel
        {
            const Instrument* instrument = nullptr;
            const Sample* sample = nullptr;
            double position = 0;
            bool backwards = false, playing = false;
            int note = 0;
            int period = 0, base = 0, target = 0;   // now, as the row set it, and where a slide to a note goes
            int volume = 0, pan = 128;
            float gainLeft = 0, gainRight = 0;   // as heard, moved toward the new each sample, so changes don't click
            // A note cut off mid-wave would jump to nothing, and click: what it last gave dies away over a few
            // milliseconds instead, under whatever comes next.
            float lastLeft = 0, lastRight = 0, tailLeft = 0, tailRight = 0;
            // Effects, and what they remember.
            u8 effect = 0, param = 0;
            u8 portaUp = 0, portaDown = 0, portaNote = 0, volumeSlide = 0, fine = 0, offset = 0, retrig = 0, panSlide = 0, globalSlide = 0, extraFine = 0;
            u8 fineUp = 0, fineDown = 0, fineVolumeUp = 0, fineVolumeDown = 0;   // XM's, each its own
            u8 tremor = 0;
            int tremorAt = 0, retrigCount = 0;
            bool tremorOff = false;   // Txy: silent for now
            u8 vibratoSpeed = 0, vibratoDepth = 0, vibratoAt = 0, tremoloSpeed = 0, tremoloDepth = 0, tremoloAt = 0;
            u8 vibratoWave = 0, tremoloWave = 0;   // E4x, E7x: 0 sine, 1 a ramp down, 2 square, 3 at random; 4 more, not begun again by a note
            bool glissando = false;                // E3x: slides to a note in semitones
            int tremolo = 0;
            int loopRow = 0, loopCount = 0;
            int delay = -1;   // a note held back to this tick
            Cell held = {};
            // XM's envelopes, and the fading after a key is let go.
            bool keyOn = false;
            u32 volumeTick = 0, panTick = 0;
            int fade = 65536;
            u8 autoAt = 0;                 // the instrument's own vibrato: where in its wave
            int autoAmount = 0, autoSweep = 0;
        };
    }

    struct TrackerSong
    {
        char name[24] = {};
        bool linear = false, mod = false;
        bool ours = false;   // an XM Nexgen wrote (a MOD made one, a MIDI or SID made into one): as loud as a MOD
        u32 channels = 4;
        u32 orderCount = 0, restart = 0;
        u8 orders[256] = {};
        Pattern* patterns = nullptr;
        u32 patternCount = 0;
        Instrument* instruments = nullptr;
        u32 instrumentCount = 0;
        u32 startSpeed = 6, startTempo = 125;

        // Playing.
        Channel channel[kMaxChannels];
        u32 order = 0, row = 0, tick = 0, speed = 6, tempo = 125;
        int global = 64;
        u32 left = 0;   // samples until the next tick
        int breakRow = -1, jumpOrder = -1, patternDelay = 0, delayed = 0;
        bool loopJump = false;   // the jump is a pattern loop's (E6x), not the song coming round
        bool ended = false;
        u8 played[256] = {};   // the orders played, to know it has come round
        TrackerLoop loop = TrackerLoop::Off;
        u32 muted = 0;         // a bit a channel
    };

    namespace
    {
        u16 be16(const u8* p) { return static_cast<u16>(p[0] << 8 | p[1]); }

        template <typename T>
        T* fresh(size_t count)
        {
            // So many that their size wouldn't fit a size_t (on a 32-bit target, a few GB) is refused, not wrapped.
            if (count > (static_cast<size_t>(-1) - 1) / sizeof(T))
            {
                return nullptr;
            }
            T* items = static_cast<T*>(memAlloc(count * sizeof(T) + 1, MemTag::Audio));
            if (items)
            {
                for (size_t i = 0; i < count; i++)
                {
                    new (&items[i]) T();
                }
            }
            return items;
        }

        // Channels a MOD has, from the mark at 1080; 0 if it isn't one.
        u32 modChannels(const u8* file, size_t size)
        {
            if (size < 1084)
            {
                return 0;
            }
            const char* m = reinterpret_cast<const char*>(file + 1080);
            if (!memcmp(m, "M.K.", 4) || !memcmp(m, "M!K!", 4) || !memcmp(m, "FLT4", 4) || !memcmp(m, "4CHN", 4))
            {
                return 4;
            }
            if (!memcmp(m, "FLT8", 4) || !memcmp(m, "CD81", 4) || !memcmp(m, "OKTA", 4))
            {
                return 8;
            }
            if (m[0] >= '1' && m[0] <= '9' && !memcmp(m + 1, "CHN", 3))
            {
                return static_cast<u32>(m[0] - '0');
            }
            if (m[0] >= '1' && m[0] <= '3' && m[1] >= '0' && m[1] <= '9' && (!memcmp(m + 2, "CH", 2) || !memcmp(m + 2, "CN", 2)))
            {
                const u32 n = static_cast<u32>((m[0] - '0') * 10 + m[1] - '0');
                return n <= kMaxChannels ? n : 0;
            }
            return 0;
        }

        bool isXm(const u8* file, size_t size) { return size > 336 && !memcmp(file, "Extended Module: ", 17); }

        bool readMod(TrackerSong& s, const u8* file, size_t size)
        {
            s.mod = true;
            s.channels = modChannels(file, size);
            memcpy(s.name, file, 20);
            s.orderCount = file[950] ? file[950] : 1;
            if (s.orderCount > 128)
            {
                s.orderCount = 128;
            }
            u32 patterns = 0;
            for (u32 i = 0; i < 128; i++)
            {
                s.orders[i] = file[952 + i];
                if (i < s.orderCount && file[952 + i] + 1u > patterns)
                {
                    patterns = file[952 + i] + 1u;
                }
            }
            s.restart = file[951] < s.orderCount ? file[951] : 0;
            s.patternCount = patterns;
            s.patterns = fresh<Pattern>(patterns);
            s.instrumentCount = 31;
            s.instruments = fresh<Instrument>(31);
            if (!s.patterns || !s.instruments)
            {
                return false;
            }
            size_t at = 1084;
            for (u32 p = 0; p < patterns; p++)
            {
                Pattern& pattern = s.patterns[p];
                pattern.cells = fresh<Cell>(64 * s.channels);
                if (!pattern.cells)
                {
                    return false;
                }
                for (u32 i = 0; i < 64 * s.channels; i++, at += 4)
                {
                    if (at + 4 > size)
                    {
                        break;
                    }
                    const u8* c = file + at;
                    const int period = (c[0] & 0x0F) << 8 | c[1];
                    Cell& cell = pattern.cells[i];
                    cell.instrument = static_cast<u8>((c[0] & 0xF0) | c[2] >> 4);
                    cell.effect = c[2] & 0x0F;
                    cell.param = c[3];
                    // The note nearest the period: 428 is C-4.
                    cell.note = period > 0 ? static_cast<u8>(49 + lrint(12 * log(428.0 / period) / log(2.0))) : 0;
                }
            }
            for (u32 i = 0; i < 31; i++)
            {
                const u8* h = file + 20 + i * 30;
                Instrument& instrument = s.instruments[i];
                instrument.samples = fresh<Sample>(1);
                if (!instrument.samples)
                {
                    return false;
                }
                instrument.sampleCount = 1;
                Sample& sample = instrument.samples[0];
                sample.length = be16(h + 22) * 2u;
                const int fine = h[24] & 0x0F;
                sample.finetune = static_cast<signed char>((fine > 7 ? fine - 16 : fine) * 16);
                sample.volume = h[25] > 64 ? 64 : h[25];
                sample.loopStart = be16(h + 26) * 2u;
                sample.loopLength = be16(h + 28) * 2u;
                if (sample.length > size - (at < size ? at : size))
                {
                    sample.length = static_cast<u32>(size - (at < size ? at : size));
                }
                if (sample.loopLength > 2 && sample.loopStart < sample.length)
                {
                    sample.loop = 1;
                    if (sample.loopStart + sample.loopLength > sample.length)
                    {
                        sample.loopLength = sample.length - sample.loopStart;
                    }
                }
                sample.data = fresh<i16>(sample.length);
                if (!sample.data)
                {
                    return false;
                }
                for (u32 k = 0; k < sample.length; k++)
                {
                    sample.data[k] = static_cast<i16>(static_cast<signed char>(file[at + k]) * 256);
                }
                at += sample.length;
            }
            // The Amiga's channels: left, right, right, left.
            for (u32 c = 0; c < s.channels; c++)
            {
                s.channel[c].pan = (c & 3) == 0 || (c & 3) == 3 ? 64 : 192;
            }
            return true;
        }

        bool readXm(TrackerSong& s, const u8* file, size_t size)
        {
            memcpy(s.name, file + 17, 20);
            s.ours = !memcmp(file + 38, "Nexgen", 6);
            const u32 header = readU32(file + 60);
            s.orderCount = readU16(file + 64);
            s.restart = readU16(file + 66);
            s.channels = readU16(file + 68);
            s.patternCount = readU16(file + 70);
            s.instrumentCount = readU16(file + 72);
            s.linear = readU16(file + 74) & 1;
            s.startSpeed = readU16(file + 76);
            s.startTempo = readU16(file + 78);
            if (s.channels == 0 || s.channels > kMaxChannels || s.orderCount == 0 || s.orderCount > 256 || s.patternCount > 256 || s.instrumentCount > 128)
            {
                return false;
            }
            memcpy(s.orders, file + 80, s.orderCount);
            if (s.restart >= s.orderCount)
            {
                s.restart = 0;
            }
            s.patterns = fresh<Pattern>(s.patternCount + 1);   // one more, empty, for orders past the last
            s.instruments = fresh<Instrument>(s.instrumentCount);
            if (!s.patterns || !s.instruments)
            {
                return false;
            }
            // Every length read from the file is checked against what is left of it (size - at), never added to at
            // first: on a 32-bit target at + a length can wrap round and pass. at never goes past size.
            if (header > size - 60)
            {
                return false;
            }
            size_t at = 60 + static_cast<size_t>(header);
            for (u32 p = 0; p <= s.patternCount; p++)
            {
                Pattern& pattern = s.patterns[p];
                u32 packed = 0;
                if (p < s.patternCount)
                {
                    if (size - at < 9)
                    {
                        return false;
                    }
                    pattern.rows = readU16(file + at + 5);
                    packed = readU16(file + at + 7);
                    // A pattern's header is 9 bytes; one shorter would have the next read from the same bytes.
                    const u32 patternHeader = readU32(file + at);
                    if (patternHeader < 9)
                    {
                        return false;
                    }
                    at += patternHeader < size - at ? patternHeader : size - at;
                }
                if (pattern.rows == 0 || pattern.rows > 256)
                {
                    pattern.rows = 64;
                }
                pattern.cells = fresh<Cell>(pattern.rows * s.channels);
                if (!pattern.cells)
                {
                    return false;
                }
                const size_t end = packed < size - at ? at + packed : size;
                for (u32 i = 0; i < pattern.rows * s.channels && at < end; i++)
                {
                    Cell& cell = pattern.cells[i];
                    u8 b = file[at++];
                    u8 has = 0x1F;
                    if (b & 0x80)
                    {
                        has = b;
                    }
                    else
                    {
                        at--;
                    }
                    u8* parts[5] = { &cell.note, &cell.instrument, &cell.volume, &cell.effect, &cell.param };
                    for (int k = 0; k < 5; k++)
                    {
                        if ((has & (1 << k)) && at < end)
                        {
                            *parts[k] = file[at++];
                        }
                    }
                }
                at = p < s.patternCount ? end : at;
            }
            for (u32 i = 0; i < s.instrumentCount; i++)
            {
                if (size - at < 29)
                {
                    return false;
                }
                Instrument& instrument = s.instruments[i];
                const u8* h = file + at;
                const u32 length = readU32(h);
                const u32 count = readU16(h + 27);
                u32 sampleHeader = 40;
                // An instrument's header is at least the 29 bytes read, or 243 with samples; a sample's header is
                // 40. Shorter, and the same few bytes could serve as every instrument and sample, each asking for
                // memory. Each sample's header takes 40 bytes of the file, so a count the file can't hold is refused
                // too, and so are more than the 256 read here.
                if (length < (count > 0 ? 243u : 29u) || count > 256)
                {
                    return false;
                }
                if (count > 0)
                {
                    if (size - at < 243)
                    {
                        return false;
                    }
                    sampleHeader = readU32(h + 29);
                    if (sampleHeader < 40 || length > size - at || count > (size - at - length) / sampleHeader)
                    {
                        return false;
                    }
                    memcpy(instrument.map, h + 33, 96);
                    for (int k = 0; k < 12; k++)
                    {
                        instrument.volume.x[k] = readU16(h + 129 + k * 4);
                        instrument.volume.y[k] = readU16(h + 131 + k * 4);
                        instrument.pan.x[k] = readU16(h + 177 + k * 4);
                        instrument.pan.y[k] = readU16(h + 179 + k * 4);
                    }
                    instrument.volume.points = h[225] > 12 ? 12 : h[225];
                    instrument.pan.points = h[226] > 12 ? 12 : h[226];
                    instrument.volume.sustain = h[227];
                    instrument.volume.loopStart = h[228];
                    instrument.volume.loopEnd = h[229];
                    instrument.pan.sustain = h[230];
                    instrument.pan.loopStart = h[231];
                    instrument.pan.loopEnd = h[232];
                    instrument.volume.flags = h[233];
                    instrument.pan.flags = h[234];
                    instrument.fadeout = readU16(h + 239);
                    instrument.vibratoType = h[235];
                    instrument.vibratoSweep = h[236];
                    instrument.vibratoDepth = h[237];
                    instrument.vibratoRate = h[238];
                }
                at += length < size - at ? length : size - at;
                instrument.sampleCount = count;
                instrument.samples = count ? fresh<Sample>(count) : nullptr;
                if (count && !instrument.samples)
                {
                    return false;
                }
                u32 bytes[256] = {};
                bool wide[256] = {};
                for (u32 k = 0; k < count && k < 256; k++)
                {
                    if (size - at < 40)
                    {
                        return false;
                    }
                    const u8* sh = file + at;
                    Sample& sample = instrument.samples[k];
                    bytes[k] = readU32(sh);
                    wide[k] = sh[14] & 0x10;
                    const u32 unit = wide[k] ? 2 : 1;
                    sample.length = bytes[k] / unit;
                    sample.loopStart = readU32(sh + 4) / unit;
                    sample.loopLength = readU32(sh + 8) / unit;
                    sample.volume = sh[12] > 64 ? 64 : sh[12];
                    sample.finetune = static_cast<signed char>(sh[13]);
                    sample.loop = sh[14] & 3;
                    sample.pan = sh[15];
                    sample.relative = static_cast<signed char>(sh[16]);
                    if (sample.loop == 3)
                    {
                        sample.loop = 1;
                    }
                    if (sample.loopStart >= sample.length || sample.loopLength == 0)
                    {
                        sample.loop = 0;
                    }
                    else if (sample.loopLength > sample.length - sample.loopStart)
                    {
                        sample.loopLength = sample.length - sample.loopStart;
                    }
                    at += sampleHeader < size - at ? sampleHeader : size - at;
                }
                // The samples, each a difference from the one before.
                for (u32 k = 0; k < count && k < 256; k++)
                {
                    Sample& sample = instrument.samples[k];
                    if (bytes[k] > size - at)
                    {
                        sample.length = sample.loop = 0;
                        at = size;
                        continue;
                    }
                    sample.data = fresh<i16>(sample.length);
                    if (!sample.data)
                    {
                        return false;
                    }
                    int v = 0;
                    for (u32 n = 0; n < sample.length; n++)
                    {
                        if (wide[k])
                        {
                            v = static_cast<i16>(v + static_cast<i16>(readU16(file + at + n * 2)));
                        }
                        else
                        {
                            v = static_cast<signed char>(v + static_cast<signed char>(file[at + n]));
                        }
                        sample.data[n] = static_cast<i16>(wide[k] ? v : v * 256);
                    }
                    at += bytes[k];
                }
            }
            return true;
        }

        // A period for a note, as the song's tables have it.
        int periodOf(const TrackerSong& s, int note, int finetune)
        {
            if (s.linear)
            {
                return 7680 - (note - 1) * 64 - finetune / 2;
            }
            return static_cast<int>(lrint(428.0 * pow(2.0, -(note - 49) / 12.0 - finetune / 1536.0)));
        }

        // How many of a sample's samples a second a period plays.
        double rateOf(const TrackerSong& s, int period)
        {
            if (s.linear)
            {
                return 8363.0 * pow(2.0, (4608 - period) / 768.0);
            }
            return period > 0 ? 8363.0 * 428 / period : 0;
        }

        const u8 kSine[32] = { 0, 24, 49, 74, 97, 120, 141, 161, 180, 197, 212, 224, 235, 244, 250, 253, 255, 253, 250, 244, 235, 224, 212, 197, 180, 161, 141, 120, 97, 74, 49, 24 };

        int wave(u8 at) { return (at & 32) ? -kSine[at & 31] : kSine[at & 31]; }

        // A vibrato's or tremolo's wave, of the shape E4x or E7x chose, -255 to 255 over 64 steps.
        int wave(u8 at, u8 shape)
        {
            switch (shape & 3)
            {
            case 1: return (((at & 63) < 32 ? 0 : 255) - (at & 63) * 4) * 2;   // a ramp down, as OpenMPT's
            case 2: return (at & 32) ? -255 : 255;
            case 3:
            {
                u32 h = (at & 63) * 2654435761u;   // at random, but the same each time round
                return static_cast<int>(h >> 23) - 256;
            }
            default: return wave(at);
            }
        }

        // An envelope's value at a tick, 0 to 64.
        int envelopeAt(const Envelope& e, u32 tick)
        {
            if (e.points == 0)
            {
                return 64;
            }
            if (e.points == 1 || tick <= e.x[0])
            {
                return e.y[0];
            }
            for (int i = 1; i < e.points; i++)
            {
                if (tick <= e.x[i])
                {
                    const int span = e.x[i] - e.x[i - 1];
                    return span > 0 ? e.y[i - 1] + (static_cast<int>(e.y[i]) - e.y[i - 1]) * static_cast<int>(tick - e.x[i - 1]) / span : e.y[i];
                }
            }
            return e.y[e.points - 1];
        }

        // The envelope a tick on: held at its sustain while the key is, round its loop.
        void envelopeStep(const Envelope& e, u32& tick, bool keyOn)
        {
            if (!(e.flags & 1) || e.points == 0)
            {
                return;
            }
            if ((e.flags & 2) && keyOn && e.sustain < e.points && tick == e.x[e.sustain])
            {
                return;
            }
            tick++;
            if ((e.flags & 4) && e.loopEnd < e.points && e.loopStart < e.points && tick >= e.x[e.loopEnd])
            {
                tick = e.x[e.loopStart];
            }
        }

        void clampVolume(int& v) { v = v < 0 ? 0 : v > 64 ? 64 : v; }

        // The note playing is cut: it dies away rather than stopping at once, and the next comes in from nothing over a
        // millisecond or so, as the gain moves to it.
        void cut(Channel& c)
        {
            c.tailLeft += c.lastLeft;
            c.tailRight += c.lastRight;
            c.lastLeft = c.lastRight = 0;
            c.gainLeft = c.gainRight = 0;
        }

        void clampPeriod(const TrackerSong& s, int& p)
        {
            const int low = s.linear ? 1 : 28, high = s.linear ? 7680 : 6848;
            p = p < low ? low : p > high ? high : p;
        }

        void slideVolume(Channel& c, u8 param)
        {
            if (param & 0xF0)
            {
                c.volume += param >> 4;
            }
            else
            {
                c.volume -= param & 0x0F;
            }
            clampVolume(c.volume);
        }

        void slideToNote(const TrackerSong& s, Channel& c)
        {
            const int step = c.portaNote * (s.linear ? 4 : 1);
            if (c.base < c.target)
            {
                c.base = c.base + step > c.target ? c.target : c.base + step;
            }
            else if (c.base > c.target)
            {
                c.base = c.base - step < c.target ? c.target : c.base - step;
            }
            c.period = c.base;
            // In semitones, with glissando: the note nearest where the slide has come to.
            if (c.glissando && c.base != c.target)
            {
                const int finetune = c.sample ? c.sample->finetune : 0;
                const int note = s.linear ? (7680 - c.base + finetune / 2 + 32) / 64 + 1
                                          : 49 + static_cast<int>(lrint(12 * log(428.0 / c.base) / log(2.0) - finetune / 128.0));
                c.period = periodOf(s, note, finetune);
            }
        }

        void vibrato(const TrackerSong& s, Channel& c)
        {
            const int delta = wave(c.vibratoAt, c.vibratoWave) * c.vibratoDepth * ((c.vibratoWave & 3) == 1 ? -1 : 1);
            c.period = c.base + (s.linear ? delta >> 5 : delta >> 7);
            c.vibratoAt = static_cast<u8>(c.vibratoAt + c.vibratoSpeed);
        }

        void again(Channel& c)
        {
            cut(c);
            c.position = 0;
            c.backwards = false;
            c.playing = c.sample != nullptr;
        }

        // R: the note started again, its volume changed first as the effect's high nibble says.
        void retrigger(Channel& c)
        {
            static const int kAdd[16] = { 0, -1, -2, -4, -8, -16, 0, 0, 0, 1, 2, 4, 8, 16, 0, 0 };
            const int how = c.retrig >> 4;
            c.volume = how == 6 ? c.volume * 2 / 3 : how == 7 ? c.volume / 2 : how == 14 ? c.volume * 3 / 2 : how == 15 ? c.volume * 2 : c.volume + kAdd[how];
            clampVolume(c.volume);
            again(c);
        }

        void trigger(TrackerSong& s, Channel& c, int note)
        {
            if (!c.instrument || note < 1 || note > 96)
            {
                return;
            }
            const u8 which = c.instrument->map[note - 1];
            if (which >= c.instrument->sampleCount)
            {
                return;
            }
            c.sample = &c.instrument->samples[which];
            c.note = note;
            c.target = periodOf(s, note + c.sample->relative, c.sample->finetune);
            clampPeriod(s, c.target);
        }

        // A row's cell, at its first tick.
        void startCell(TrackerSong& s, Channel& c, const Cell& cell)
        {
            const bool slide = cell.effect == 3 || cell.effect == 5 || (cell.volume >> 4) == 0xF;
            // Each row from the note's own pitch and loudness, as OpenMPT plays it: what the row before's arpeggio,
            // vibrato or tremolo left on its last tick is gone.
            c.period = c.base;
            c.tremolo = 0;
            const bool noted = cell.note && cell.note < 97;
            if (cell.instrument && cell.instrument <= s.instrumentCount)
            {
                // As OpenMPT plays it: a MOD's number with no note gives its volume, the sample playing going on; an XM's
                // with no note, or sliding to a note, keeps its instrument (FastTracker 2's), its volume and pan the
                // playing sample's, its envelopes begun again.
                const Instrument* named = &s.instruments[cell.instrument - 1];
                const bool keep = !s.mod && (!noted || slide);
                if (!keep) c.instrument = named;
                if (s.mod && (noted || !c.sample))
                {
                    c.sample = &c.instrument->samples[0];
                }
                const Sample* sample = s.mod && !noted && named->sampleCount ? &named->samples[0] : c.sample;
                if (!s.mod && noted && !keep)
                {
                    const u8 which = c.instrument->map[cell.note - 1];
                    sample = which < c.instrument->sampleCount ? &c.instrument->samples[which] : nullptr;
                }
                if (sample)
                {
                    c.volume = sample->volume;
                    if (!s.mod)
                    {
                        c.pan = sample->pan;
                    }
                }
                c.keyOn = true;
                c.volumeTick = c.panTick = 0;
                c.fade = 65536;
            }
            if (cell.note == kKeyOff || (cell.effect == 20 && cell.param == 0))
            {
                c.keyOn = false;
                if (!c.instrument || !(c.instrument->volume.flags & 1))
                {
                    c.volume = 0;
                }
            }
            else if (cell.note && cell.note < 97)
            {
                if (slide && c.sample && c.playing)
                {
                    c.note = cell.note;
                    c.target = periodOf(s, cell.note + c.sample->relative, c.sample->finetune);
                    clampPeriod(s, c.target);
                }
                else
                {
                    trigger(s, c, cell.note);
                }
                if (!slide && c.sample)
                {
                    c.base = c.period = c.target;
                    cut(c);
                    c.position = 0;
                    c.backwards = false;
                    c.playing = true;
                    c.keyOn = true;
                    c.volumeTick = c.panTick = 0;
                    c.fade = 65536;
                    c.vibratoAt = (c.vibratoWave & 4) ? c.vibratoAt : 0;
                    c.tremoloAt = (c.tremoloWave & 4) ? c.tremoloAt : 0;
                    c.autoAt = 0;
                    const Instrument* in = c.instrument;
                    c.autoSweep = in && in->vibratoSweep ? (in->vibratoDepth << 8) / in->vibratoSweep : 0;
                    c.autoAmount = in && !in->vibratoSweep ? in->vibratoDepth << 8 : 0;
                }
            }
            // The volume column.
            const u8 v = cell.volume;
            if (v >= 0x10 && v <= 0x50)
            {
                c.volume = v - 0x10;
            }
            else if (v >> 4 == 0x8)
            {
                c.volume -= v & 15;
            }
            else if (v >> 4 == 0x9)
            {
                c.volume += v & 15;
            }
            else if (v >> 4 == 0xA)
            {
                c.vibratoSpeed = static_cast<u8>(v & 15);
            }
            else if (v >> 4 == 0xC)
            {
                c.pan = (v & 15) << 4;   // as FastTracker 2: 0 to 240
            }
            else if (v >> 4 == 0xF && (v & 15))
            {
                c.portaNote = static_cast<u8>((v & 15) << 4);
            }
            clampVolume(c.volume);

            c.effect = cell.effect;
            c.param = cell.param;
            if (cell.effect != 29) c.tremorOff = false;
            const u8 p = cell.param, x = p >> 4, y = p & 15;
            switch (cell.effect)
            {
            // A MOD's effects say how much each time; an XM's remember the last when it is 0.
            case 0x1: if (p || s.mod) c.portaUp = p; break;
            case 0x2: if (p || s.mod) c.portaDown = p; break;
            case 0x3: if (p) c.portaNote = p; break;
            case 0x4:
                if (x) c.vibratoSpeed = x;   // a step a tick of its 64: round in 64/x ticks, as ProTracker's
                if (y) c.vibratoDepth = y;
                break;
            case 0x5: case 0x6: case 0xA: if (p || s.mod) c.volumeSlide = p; break;
            case 0x7:
                if (x) c.tremoloSpeed = x;
                if (y) c.tremoloDepth = y;
                break;
            case 0x8: c.pan = p; break;
            case 0x9:
                if (p && (s.mod || noted)) c.offset = p;
                if (noted && !(!s.mod && (cell.volume >> 4) == 0xF))
                {
                    cut(c);
                    c.position = c.offset * 256.0;
                    if (c.sample)
                    {
                        const Sample& m = *c.sample;
                        const u32 loopEnd = m.loopStart + m.loopLength;
                        if (s.mod && m.loop && c.position >= m.length) c.position = m.loopStart;
                        else if (!s.mod && m.loop && c.position >= loopEnd) c.playing = false;
                        else if (c.position >= m.length) c.playing = false;
                    }
                }
                break;
            case 0xB: s.jumpOrder = p; s.breakRow = 0; break;   // a break to its left is undone, as OpenMPT
            case 0xC: c.volume = p > 64 ? 64 : p; break;
            case 0xD: s.breakRow = x * 10 + y; if (s.jumpOrder < 0) s.jumpOrder = static_cast<int>(s.order) + 1; break;
            case 0xE:
                switch (x)
                {
                case 0x1: if (y) c.fineUp = y; c.base -= (s.mod ? y : c.fineUp) * (s.linear ? 4 : 1); clampPeriod(s, c.base); c.period = c.base; break;
                case 0x2: if (y) c.fineDown = y; c.base += (s.mod ? y : c.fineDown) * (s.linear ? 4 : 1); clampPeriod(s, c.base); c.period = c.base; break;
                case 0x3: c.glissando = y != 0; break;
                case 0x4: c.vibratoWave = y & 7; break;
                case 0x7: c.tremoloWave = y & 7; break;
                case 0x8: c.pan = y * 17; break;
                case 0x5:
                    // The note on this row at another finetune, eighths of a semitone, -8 to 7.
                    if (c.sample && cell.note && cell.note < 97)
                    {
                        const int finetune = s.mod ? (y > 7 ? y - 16 : y) * 16 : (y - 8) * 16;   // an XM's from 8
                        c.target = periodOf(s, c.note + c.sample->relative, finetune);
                        clampPeriod(s, c.target);
                        if (cell.effect != 3 && cell.effect != 5)
                        {
                            c.base = c.period = c.target;
                        }
                    }
                    break;
                case 0x6:
                    if (y == 0)
                    {
                        c.loopRow = static_cast<int>(s.row);
                    }
                    else if (c.loopCount == 0)
                    {
                        c.loopCount = y;
                        s.breakRow = c.loopRow;
                        s.jumpOrder = static_cast<int>(s.order);
                        s.loopJump = true;
                    }
                    else if (--c.loopCount > 0)
                    {
                        s.breakRow = c.loopRow;
                        s.jumpOrder = static_cast<int>(s.order);
                        s.loopJump = true;
                    }
                    break;
                case 0xA: if (y) c.fineVolumeUp = y; c.volume += s.mod ? y : c.fineVolumeUp; clampVolume(c.volume); break;
                case 0xB: if (y) c.fineVolumeDown = y; c.volume -= s.mod ? y : c.fineVolumeDown; clampVolume(c.volume); break;
                case 0x9:
                    // On the first tick too: a MOD's with no note, an XM's E90.
                    if (s.mod ? (y && !noted) : y == 0) again(c);
                    break;
                case 0xC: if (y == 0) c.volume = 0; break;   // EC0: silent at once
                case 0xE: s.patternDelay = y; break;
                default: break;
                }
                break;
            case 0xF:
                if (p == 0) break;
                if (p < 32) s.speed = p;
                else s.tempo = p;
                break;
            case 16: s.global = p > 64 ? 64 : p; break;   // G
            case 17: if (p) c.globalSlide = p; break;     // H
            case 20: break;                               // K: at its tick
            case 25: if (p) c.panSlide = p; break;        // P
            case 27:                                      // R
                if (x) c.retrig = static_cast<u8>((c.retrig & 0x0F) | x << 4);
                if (y) c.retrig = static_cast<u8>((c.retrig & 0xF0) | y);
                if (noted)
                {
                    c.retrigCount = 0;
                }
                else if ((c.retrig & 15) && ++c.retrigCount >= (c.retrig & 15))
                {
                    c.retrigCount = 0;
                    retrigger(c);
                }
                break;
            case 29: if (p) c.tremor = p; break;          // T
            case 21:                                      // L: the envelope from tick xx
                c.volumeTick = p;
                if (c.instrument && (c.instrument->volume.flags & 2)) c.panTick = p;
                break;
            case 33:                                      // X
                if (x == 1) { if (y) c.extraFine = y; c.base -= c.extraFine; }
                if (x == 2) { if (y) c.extraFine = y; c.base += c.extraFine; }
                clampPeriod(s, c.base);
                c.period = c.base;
                break;
            default: break;
            }
        }

        // The ticks after a row's first.
        void tickCell(TrackerSong& s, Channel& c, u32 tick)
        {
            const u8 p = c.param, x = p >> 4, y = p & 15;
            c.period = c.base;
            c.tremolo = 0;
            switch (c.effect)
            {
            case 0x0:
                if (p)
                {
                    // A MOD's in turn from the row's first tick; an XM's as FastTracker 2 counts, from its last.
                    const u32 at = s.mod ? tick % 3 : (s.speed - tick % s.speed) % 3;
                    const int n = at == 1 ? x : at == 2 ? y : 0;
                    c.period = s.linear ? c.base - n * 64 : static_cast<int>(lrint(c.base * pow(2.0, -n / 12.0)));
                }
                break;
            case 0x1: c.base -= c.portaUp * (s.linear ? 4 : 1); clampPeriod(s, c.base); c.period = c.base; break;
            case 0x2: c.base += c.portaDown * (s.linear ? 4 : 1); clampPeriod(s, c.base); c.period = c.base; break;
            case 0x3: slideToNote(s, c); break;
            case 0x4: vibrato(s, c); break;
            case 0x5: slideToNote(s, c); slideVolume(c, c.volumeSlide); break;
            case 0x6: vibrato(s, c); slideVolume(c, c.volumeSlide); break;
            case 0x7:
                c.tremolo = wave(c.tremoloAt, c.tremoloWave) * c.tremoloDepth >> 6;
                c.tremoloAt = static_cast<u8>(c.tremoloAt + c.tremoloSpeed);
                break;
            case 0xA: slideVolume(c, c.volumeSlide); break;
            case 0xE:
                if (x == 0x9 && y && tick % y == 0)
                {
                    again(c);
                }
                if (x == 0xC && tick == y)
                {
                    c.volume = 0;
                }
                break;
            case 17:   // H
                if (c.globalSlide & 0xF0)
                {
                    s.global += c.globalSlide >> 4;
                }
                else
                {
                    s.global -= c.globalSlide & 15;
                }
                s.global = s.global < 0 ? 0 : s.global > 64 ? 64 : s.global;
                break;
            case 20:   // K
                if (tick == p)
                {
                    c.keyOn = false;
                    if (!c.instrument || !(c.instrument->volume.flags & 1))
                    {
                        c.volume = 0;
                    }
                }
                break;
            case 25:   // P
                c.pan += (c.panSlide & 0xF0) ? c.panSlide >> 4 : -(c.panSlide & 15);
                c.pan = c.pan < 0 ? 0 : c.pan > 255 ? 255 : c.pan;
                break;
            case 29:   // T: on x+1 ticks, off y+1, over and over
                c.tremorOff = (c.tremorAt++ % ((c.tremor >> 4) + (c.tremor & 15) + 2)) > (c.tremor >> 4);
                break;
            case 27:   // R
            {
                const int every = c.retrig & 15;
                if (every && ++c.retrigCount >= every)
                {
                    c.retrigCount = 0;
                    retrigger(c);
                }
                break;
            }
            default: break;
            }
        }

        void tickVolumeColumn(const TrackerSong& s, Channel& c, const Cell& cell)
        {
            const u8 v = cell.volume;
            switch (v >> 4)
            {
            case 0x6: c.volume -= v & 15; break;
            case 0x7: c.volume += v & 15; break;
            case 0xB:
                // Vibrato, at this depth (and the speed it has), unless the effect column has one going already.
                if (v & 15) c.vibratoDepth = v & 15;
                if (c.effect != 0x4 && c.effect != 0x6) vibrato(s, c);
                break;
            case 0xF:
                // A slide to the note, unless the effect column slides already.
                if (c.effect != 0x3 && c.effect != 0x5) slideToNote(s, c);
                break;
            case 0xD: c.pan = (v & 15) ? c.pan - (v & 15) : 0; break;   // D0 hard left, as FastTracker 2
            case 0xE: c.pan += v & 15; break;
            default: break;
            }
            clampVolume(c.volume);
            c.pan = c.pan < 0 ? 0 : c.pan > 255 ? 255 : c.pan;
        }

        const Pattern& patternNow(const TrackerSong& s)
        {
            const u32 p = s.orders[s.order];
            return s.patterns[p < s.patternCount ? p : s.patternCount - (s.mod ? 1 : 0)];
        }

        // Going on to another order: kept in this one, from its start, or ended there, if only its pattern plays.
        bool staysInOrder(TrackerSong& s)
        {
            if (s.loop == TrackerLoop::PatternOnce)
            {
                s.ended = true;
                s.row = patternNow(s).rows - 1;   // where it ended
                return true;
            }
            if (s.loop == TrackerLoop::Pattern)
            {
                s.row = 0;
                return true;
            }
            return false;
        }

        // Come round to a part played already: the end, unless it goes round again.
        void cameRound(TrackerSong& s)
        {
            if (s.loop == TrackerLoop::Song)
            {
                memset(s.played, 0, sizeof(s.played));
                return;
            }
            s.ended = true;
        }

        // Onto the next row, or the next order.
        void nextRow(TrackerSong& s)
        {
            if (s.patternDelay > 0)
            {
                s.patternDelay--;
                s.delayed = 1;   // the row again, its notes not played again
                // A MOD's break or jump on a delayed row is taken at once, as ProTracker takes it: the delay is waited
                // out on the row gone to, which is never read.
                if (!s.mod || s.jumpOrder < 0)
                {
                    return;
                }
            }
            if (s.jumpOrder >= 0)
            {
                const u32 to = static_cast<u32>(s.jumpOrder);
                const u32 row = static_cast<u32>(s.breakRow < 0 ? 0 : s.breakRow);
                const bool same = to == s.order;   // a loop within the pattern
                const bool back = same && row <= s.row && !s.loopJump;   // to its own start, or before: round again (a pattern loop isn't)
                s.jumpOrder = s.breakRow = -1;
                s.loopJump = false;
                if (!same && staysInOrder(s))
                {
                    return;
                }
                s.order = to < s.orderCount ? to : s.orderCount;
                s.row = row;
                if (back)
                {
                    cameRound(s);
                }
                if (!same)
                {
                    if (s.order >= s.orderCount)
                    {
                        s.order = s.restart;
                    }
                    if (s.played[s.order])
                    {
                        cameRound(s);
                    }
                    s.played[s.order] = 1;
                }
                if (s.row >= patternNow(s).rows)
                {
                    s.row = 0;
                }
                return;
            }
            if (++s.row >= patternNow(s).rows)
            {
                s.row = 0;
                if (staysInOrder(s))
                {
                    return;
                }
                if (++s.order >= s.orderCount)
                {
                    s.order = s.restart;
                }
                // Orders past the last pattern, 254 and 255 as some trackers mark them, are skipped.
                for (u32 guard = 0; guard < s.orderCount && s.orders[s.order] >= 254; guard++)
                {
                    s.order = s.order + 1 < s.orderCount ? s.order + 1 : s.restart;
                }
                if (s.played[s.order])
                {
                    cameRound(s);
                }
                s.played[s.order] = 1;
            }
        }

        void doTick(TrackerSong& s)
        {
            const Pattern& pattern = patternNow(s);
            const Cell* row = pattern.cells + static_cast<size_t>(s.row) * s.channels;
            for (u32 i = 0; i < s.channels; i++)
            {
                Channel& c = s.channel[i];
                const Cell& cell = row[i];
                // Envelopes and fading, each tick: stepped before the tick's cell, so that a note begun on it is heard
                // from its envelope's first point, as OpenMPT plays it.
                if (c.instrument && !s.mod)
                {
                    envelopeStep(c.instrument->volume, c.volumeTick, c.keyOn);
                    envelopeStep(c.instrument->pan, c.panTick, c.keyOn);
                    if (!c.keyOn)
                    {
                        c.fade -= c.instrument->fadeout * 2;   // as FastTracker 2 fades
                        c.fade = c.fade < 0 ? 0 : c.fade;
                    }
                }
                if (s.tick == 0)
                {
                    const bool delay = cell.effect == 0xE && (cell.param >> 4) == 0xD && (cell.param & 15);
                    if (delay)
                    {
                        c.delay = cell.param & 15;
                        c.held = cell;
                        c.effect = cell.effect;
                        c.param = cell.param;
                        c.period = c.base;
                        c.tremolo = 0;
                    }
                    else if (s.delayed == 0)
                    {
                        startCell(s, c, cell);
                        // An XM's vibrato going on holds where it is on a row's first tick, as FastTracker 2 plays it; a
                        // MOD's goes back to the note there, as ProTracker's (as OpenMPT plays a MOD).
                        if (!s.mod && (cell.effect == 0x4 || cell.effect == 0x6))
                        {
                            const int delta = wave(c.vibratoAt, c.vibratoWave) * c.vibratoDepth * ((c.vibratoWave & 3) == 1 ? -1 : 1);
                            c.period = c.base + (s.linear ? delta >> 5 : delta >> 7);
                        }
                    }
                }
                else
                {
                    if (c.delay >= 0 && s.tick == static_cast<u32>(c.delay))
                    {
                        Cell held = c.held;
                        held.effect = held.param = 0;
                        startCell(s, c, held);
                        c.delay = -1;
                    }
                    tickCell(s, c, s.tick);
                    tickVolumeColumn(s, c, cell);
                }
                if (c.instrument && !s.mod)
                {
                    // The instrument's own vibrato, every tick, as FastTracker 2's: sweeping in while the key is held.
                    const Instrument& in = *c.instrument;
                    if (in.vibratoDepth && c.sample)
                    {
                        if (c.autoSweep && c.keyOn)
                        {
                            c.autoAmount += c.autoSweep;
                            if ((c.autoAmount >> 8) >= in.vibratoDepth)
                            {
                                c.autoAmount = in.vibratoDepth << 8;
                                c.autoSweep = 0;
                            }
                        }
                        c.autoAt = static_cast<u8>(c.autoAt + in.vibratoRate);
                        int w = 0;
                        switch (in.vibratoType & 3)
                        {
                        case 1: w = c.autoAt > 127 ? 64 : -64; break;                                   // square
                        case 2: w = (((c.autoAt >> 1) + 64) & 127) - 64; break;                         // a ramp up
                        case 3: w = (((0 - (c.autoAt >> 1)) + 64) & 127) - 64; break;                   // a ramp down
                        default: w = wave(static_cast<u8>(c.autoAt >> 2)) / 4; break;                   // sine
                        }
                        c.period += w * c.autoAmount >> 14;
                    }
                }
            }
            if (++s.tick >= s.speed)
            {
                s.tick = 0;
                s.delayed = 0;
                nextRow(s);
            }
        }

        // One channel into the mix, for so many samples.
        void mixChannel(const TrackerSong& s, Channel& c, float* mix, u32 frames)
        {
            const Sample* sample = c.sample;
            if (!c.playing || !sample || !sample->data || sample->length == 0)
            {
                return;
            }
            int volume = c.tremorOff ? 0 : c.volume + c.tremolo;
            clampVolume(volume);
            float level = volume / 64.0f * s.global / 64.0f;
            int pan = c.pan;
            if (c.instrument && !s.mod)
            {
                if (c.instrument->volume.flags & 1)
                {
                    level *= envelopeAt(c.instrument->volume, c.volumeTick) / 64.0f;
                }
                level *= c.fade / 65536.0f;
                if (c.instrument->pan.flags & 1)
                {
                    const int e = envelopeAt(c.instrument->pan, c.panTick) - 32;
                    pan += e * (128 - (pan > 128 ? pan - 128 : 128 - pan)) / 32;
                    pan = pan < 0 ? 0 : pan > 255 ? 255 : pan;
                }
            }
            const float targetLeft = level * sqrtf((255 - pan) / 255.0f), targetRight = level * sqrtf(pan / 255.0f);
            const double step = rateOf(s, c.period) / kMixRate;
            const double end = sample->loop ? sample->loopStart + sample->loopLength : sample->length;
            for (u32 i = 0; i < frames; i++)
            {
                c.gainLeft += (targetLeft - c.gainLeft) * 0.02f;
                c.gainRight += (targetRight - c.gainRight) * 0.02f;
                const u32 at = static_cast<u32>(c.position);
                if (at >= sample->length)
                {
                    c.playing = false;
                    cut(c);
                    return;
                }
                const float into = static_cast<float>(c.position - at);
                const float a = sample->data[at];
                u32 nextAt = at + 1;
                if (nextAt >= end)
                {
                    nextAt = sample->loop == 1 ? sample->loopStart : at;
                }
                const float b = nextAt < sample->length ? sample->data[nextAt] : a;
                const float v = (a + (b - a) * into) / 32768.0f;
                c.lastLeft = v * c.gainLeft;
                c.lastRight = v * c.gainRight;
                mix[i * 2] += c.lastLeft;
                mix[i * 2 + 1] += c.lastRight;
                c.position += c.backwards ? -step : step;
                if (sample->loop == 2)
                {
                    if (!c.backwards && c.position >= end)
                    {
                        c.position = 2 * end - c.position - 1;
                        c.backwards = true;
                    }
                    if (c.backwards && c.position < sample->loopStart)
                    {
                        c.position = 2.0 * sample->loopStart - c.position;
                        c.backwards = false;
                    }
                }
                else if (c.position >= end)
                {
                    if (sample->loop == 1)
                    {
                        while (c.position >= end)
                        {
                            c.position -= sample->loopLength;
                        }
                    }
                    else
                    {
                        c.playing = false;
                        cut(c);
                        return;
                    }
                }
            }
        }

        void start(TrackerSong& s)
        {
            for (u32 i = 0; i < kMaxChannels; i++)
            {
                const int pan = s.channel[i].pan;
                s.channel[i] = Channel();
                s.channel[i].pan = s.mod ? pan : 128;
            }
            s.order = s.row = s.tick = 0;
            s.speed = s.startSpeed ? s.startSpeed : 6;
            s.tempo = s.startTempo >= 32 ? s.startTempo : 125;
            s.global = 64;
            s.left = 0;
            s.breakRow = s.jumpOrder = -1;
            s.patternDelay = s.delayed = 0;
            s.ended = false;
            memset(s.played, 0, sizeof(s.played));
            while (s.order < s.orderCount && s.orders[s.order] >= 254)
            {
                s.order++;
            }
            if (s.order >= s.orderCount)
            {
                s.order = 0;
            }
            s.played[s.order] = 1;
        }
    }

    bool isTracker(const u8* file, size_t size) { return isXm(file, size) || modChannels(file, size) > 0; }

    TrackerSong* openTracker(const u8* file, size_t size)
    {
        if (!isTracker(file, size))
        {
            return nullptr;
        }
        TrackerSong* s = create<TrackerSong>(MemTag::Audio);
        if (s == nullptr)
        {
            return nullptr;
        }
        const bool ok = isXm(file, size) ? readXm(*s, file, size) : readMod(*s, file, size);
        if (!ok || s->channels == 0 || s->patternCount == 0)
        {
            closeTracker(s);
            return nullptr;
        }
        for (char& ch : s->name)
        {
            ch = ch >= 32 && ch < 127 ? ch : 0;
        }
        s->name[sizeof(s->name) - 1] = 0;
        start(*s);
        return s;
    }

    void closeTracker(TrackerSong* s)
    {
        if (s == nullptr)
        {
            return;
        }
        for (u32 i = 0; s->instruments && i < s->instrumentCount; i++)
        {
            for (u32 k = 0; s->instruments[i].samples && k < s->instruments[i].sampleCount; k++)
            {
                memFree(s->instruments[i].samples[k].data);
            }
            memFree(s->instruments[i].samples);
        }
        memFree(s->instruments);
        for (u32 p = 0; s->patterns && p <= s->patternCount; p++)
        {
            if (p < s->patternCount || !s->mod)
            {
                memFree(s->patterns[p].cells);
            }
        }
        memFree(s->patterns);
        destroy(s);
    }

    namespace
    {
        // So many frames of what the channels play, the song going on with them (its ticks), or not.
        u32 render(TrackerSong& s, i16* stereo, u32 frames, bool rows)
        {
            float mix[512 * 2], unheard[512 * 2];
            u32 done = 0;
            // Louder with fewer channels, as a tracker's own mixer is.
            // An XM as OpenMPT plays one, a little quieter than a MOD; one Nexgen wrote as loud as the MOD it was.
            const float master = (s.mod || s.ours ? 1.0f : 0.65f) * (s.channels <= 4 ? 0.42f : 0.84f / sqrtf(static_cast<float>(s.channels)));
            while (done < frames)
            {
                if (rows && s.left == 0)
                {
                    // The end is known on the last tick, which is played still.
                    if (s.ended)
                    {
                        break;
                    }
                    doTick(s);
                    s.left = kMixRate * 5 / (s.tempo * 2);
                }
                u32 count = frames - done;
                count = !rows || count < s.left ? count : s.left;
                count = count < 512 ? count : 512;
                memset(mix, 0, sizeof(float) * 2 * count);
                if (s.muted)
                {
                    memset(unheard, 0, sizeof(float) * 2 * count);
                }
                for (u32 i = 0; i < s.channels; i++)
                {
                    Channel& c = s.channel[i];
                    float* into = s.muted >> i & 1 ? unheard : mix;
                    // What was cut off before, dying away; then what plays now.
                    for (u32 k = 0; k < count && (c.tailLeft != 0 || c.tailRight != 0); k++)
                    {
                        into[k * 2] += c.tailLeft;
                        into[k * 2 + 1] += c.tailRight;
                        c.tailLeft *= 0.993f;
                        c.tailRight *= 0.993f;
                        if (c.tailLeft * c.tailLeft + c.tailRight * c.tailRight < 1e-10f)
                        {
                            c.tailLeft = c.tailRight = 0;
                        }
                    }
                    mixChannel(s, c, into, count);
                }
                for (u32 i = 0; i < count * 2; i++)
                {
                    float v = mix[i] * master;
                    v = v > 1 ? 1 : v < -1 ? -1 : v;
                    stereo[done * 2 + i] = static_cast<i16>(v * 32767);
                }
                done += count;
                s.left -= rows ? count : 0;
            }
            return done;
        }
    }

    u32 playTracker(TrackerSong& s, i16* stereo, u32 frames) { return render(s, stereo, frames, true); }

    void mixTrackerNotes(TrackerSong& s, i16* stereo, u32 frames) { render(s, stereo, frames, false); }

    void playTrackerNote(TrackerSong& s, u32 channel, u32 instrument, u32 note)
    {
        if (channel >= s.channels)
        {
            return;
        }
        Channel& c = s.channel[channel];
        if (note == 0 || note > 96)
        {
            if (c.playing)
            {
                c.playing = false;
                cut(c);
            }
            return;
        }
        Cell cell = {};
        cell.note = static_cast<u8>(note);
        cell.instrument = static_cast<u8>(instrument <= s.instrumentCount ? instrument : 0);
        startCell(s, c, cell);
        c.effect = c.param = 0;
        c.tremolo = 0;
    }

    void timeTracker(TrackerSong& s, u32 speed, u32 tempo)
    {
        if (speed >= 1 && speed < 32)
        {
            s.speed = speed;
        }
        if (tempo >= 32 && tempo < 256)
        {
            s.tempo = tempo;
        }
    }

    void quietTracker(TrackerSong& s)
    {
        for (u32 i = 0; i < s.channels; i++)
        {
            playTrackerNote(s, i, 0, 0);
        }
    }

    void rewindTracker(TrackerSong& s) { start(s); }

    void seekTracker(TrackerSong& s, u32 order, u32 row)
    {
        start(s);
        if (order >= s.orderCount)
        {
            return;
        }
        // The speed and tempo as they would be by then: every change before it, in the order played.
        for (u32 o = 0; o <= order; o++)
        {
            s.order = o;
            const Pattern& p = patternNow(s);
            const u32 rows = o < order ? p.rows : (row < p.rows ? row : 0);
            for (u32 r = 0; r < rows; r++)
            {
                for (u32 c = 0; c < s.channels; c++)
                {
                    const Cell& cell = p.cells[static_cast<size_t>(r) * s.channels + c];
                    if (cell.effect == 0xF && cell.param)
                    {
                        if (cell.param < 32) s.speed = cell.param;
                        else s.tempo = cell.param;
                    }
                }
            }
        }
        s.order = order;
        s.row = row < patternNow(s).rows ? row : 0;
        memset(s.played, 0, sizeof(s.played));
        s.played[s.order] = 1;
    }

    void trackerPosition(const TrackerSong& s, u32& order, u32& row)
    {
        order = s.order;
        row = s.row;
    }

    void loopTracker(TrackerSong& s, TrackerLoop loop)
    {
        s.loop = loop;
        if (loop == TrackerLoop::Song)
        {
            s.ended = false;
        }
    }

    void muteTracker(TrackerSong& s, u32 channel, bool muted)
    {
        if (channel < kMaxChannels)
        {
            s.muted = muted ? s.muted | 1u << channel : s.muted & ~(1u << channel);
        }
    }

    bool updateTracker(TrackerSong& s, TrackerSong& e)
    {
        if (e.channels != s.channels || e.mod != s.mod || e.linear != s.linear)
        {
            return false;
        }
        // Each channel's instrument and sample, by their places, in the edited song.
        for (u32 i = 0; i < s.channels; i++)
        {
            Channel& c = s.channel[i];
            const Instrument* instrument = nullptr;
            const Sample* sample = nullptr;
            if (c.instrument && s.instruments)
            {
                const u32 n = static_cast<u32>(c.instrument - s.instruments);
                if (n < e.instrumentCount)
                {
                    instrument = &e.instruments[n];
                    const u32 k = c.sample ? static_cast<u32>(c.sample - c.instrument->samples) : 0xFFFFFFFFu;
                    sample = k < instrument->sampleCount ? &instrument->samples[k] : nullptr;
                }
            }
            c.instrument = instrument;
            c.sample = sample;
            if (!sample || !sample->data || c.position >= sample->length)
            {
                c.playing = false;
            }
        }
        auto swap = [](auto& a, auto& b) { auto t = a; a = b; b = t; };
        swap(s.patterns, e.patterns);
        swap(s.patternCount, e.patternCount);
        swap(s.instruments, e.instruments);
        swap(s.instrumentCount, e.instrumentCount);
        swap(s.orderCount, e.orderCount);
        swap(s.restart, e.restart);
        swap(s.startSpeed, e.startSpeed);
        swap(s.startTempo, e.startTempo);
        for (u32 i = 0; i < 256; i++)
        {
            swap(s.orders[i], e.orders[i]);
        }
        for (u32 i = 0; i < sizeof(s.name); i++)
        {
            swap(s.name[i], e.name[i]);
        }
        if (s.order >= s.orderCount)
        {
            s.order = 0;
        }
        if (s.row >= patternNow(s).rows)
        {
            s.row = 0;
        }
        return true;
    }

    u32 trackerChannels(const TrackerSong& s) { return s.channels; }

    const char* trackerName(const TrackerSong& s) { return s.name; }
}
