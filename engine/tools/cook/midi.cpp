// cook music import: a MIDI file made into an XM, to change in a tracker. Its notes are put on rows (four to a
// beat unless asked), spread over as many channels as are asked, each instrument a sample made by script as cook sound
// makes them, its drums (channel 10) a kick, a snare, a hat and a tom. Its tempo is the MOD's, and changes as it does.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "sf2.h"
#include "xm.h"

bool makeSoundLine(const std::string& line, std::vector<float>& out, std::string& why);

namespace
{
    using Bytes = std::vector<unsigned char>;

    struct Note
    {
        unsigned long start = 0, end = 0;   // ticks
        int channel = 0, key = 0, velocity = 100, program = 0;
    };

    struct Tempo
    {
        unsigned long tick;
        double bpm;
    };

    struct Midi
    {
        int division = 480;   // ticks to a beat
        std::vector<Note> notes;
        std::vector<Tempo> tempos;
        std::string name;
        std::string channelNames[16];   // the name of the track that plays each channel, if it has one
    };

    unsigned long be(const Bytes& b, size_t at, int n)
    {
        unsigned long v = 0;
        for (int i = 0; i < n; i++)
        {
            v = v << 8 | b[at + static_cast<size_t>(i)];
        }
        return v;
    }

    // Standard MIDI files, formats 0 and 1, timed in ticks to a beat.
    bool readMidi(const Bytes& b, Midi& m, std::string& why)
    {
        if (b.size() < 14 || memcmp(b.data(), "MThd", 4) != 0)
        {
            why = "it isn't a MIDI file";
            return false;
        }
        const unsigned long headerLength = be(b, 4, 4);
        const unsigned long tracks = be(b, 10, 2);
        const unsigned long division = be(b, 12, 2);
        if (division & 0x8000)
        {
            why = "its time is in frames a second, not beats, which isn't read";
            return false;
        }
        m.division = static_cast<int>(division ? division : 480);
        size_t at = 8 + headerLength;
        for (unsigned long t = 0; t < tracks && at + 8 <= b.size(); t++)
        {
            if (memcmp(b.data() + at, "MTrk", 4) != 0)
            {
                at += 8 + be(b, at + 4, 4);
                continue;
            }
            const size_t end = std::min(b.size(), at + 8 + be(b, at + 4, 4));
            size_t p = at + 8;
            unsigned long tick = 0;
            unsigned char status = 0;
            std::string trackName;
            int programs[16] = {};
            std::vector<Note> open;
            while (p < end)
            {
                unsigned long delta = 0;
                for (int k = 0; k < 4 && p < end; k++)
                {
                    const unsigned char c = b[p++];
                    delta = delta << 7 | (c & 0x7F);
                    if (!(c & 0x80))
                    {
                        break;
                    }
                }
                tick += delta;
                if (p >= end)
                {
                    break;
                }
                unsigned char s = b[p];
                if (s & 0x80)
                {
                    p++;
                    if (s < 0xF0)
                    {
                        status = s;
                    }
                }
                else
                {
                    s = status;   // running status
                }
                if (s == 0xFF)
                {
                    if (p + 1 > end) break;
                    const unsigned char type = b[p++];
                    unsigned long length = 0;
                    for (int k = 0; k < 4 && p < end; k++)
                    {
                        const unsigned char c = b[p++];
                        length = length << 7 | (c & 0x7F);
                        if (!(c & 0x80)) break;
                    }
                    if (type == 0x51 && length == 3 && p + 3 <= end)
                    {
                        const unsigned long microseconds = be(b, p, 3);
                        if (microseconds)
                        {
                            m.tempos.push_back({ tick, 60000000.0 / static_cast<double>(microseconds) });
                        }
                    }
                    else if (type == 0x03 && p + length <= end)
                    {
                        trackName.assign(reinterpret_cast<const char*>(b.data() + p), length);
                        if (m.name.empty())
                        {
                            m.name = trackName;
                        }
                    }
                    p += length;
                    continue;
                }
                if (s == 0xF0 || s == 0xF7)
                {
                    unsigned long length = 0;
                    for (int k = 0; k < 4 && p < end; k++)
                    {
                        const unsigned char c = b[p++];
                        length = length << 7 | (c & 0x7F);
                        if (!(c & 0x80)) break;
                    }
                    p += length;
                    continue;
                }
                const int kind = s >> 4, channel = s & 15;
                const int needs = kind == 0xC || kind == 0xD ? 1 : 2;
                if (p + static_cast<size_t>(needs) > end)
                {
                    break;
                }
                const int a = b[p], c = needs > 1 ? b[p + 1] : 0;
                p += static_cast<size_t>(needs);
                if (kind == 0xC)
                {
                    programs[channel] = a;
                }
                else if (kind == 0x9 && c > 0)
                {
                    if (m.channelNames[channel].empty() && !trackName.empty())
                    {
                        m.channelNames[channel] = trackName;
                    }
                    Note n;
                    n.start = tick;
                    n.channel = channel;
                    n.key = a;
                    n.velocity = c;
                    n.program = programs[channel];
                    open.push_back(n);
                }
                else if (kind == 0x8 || (kind == 0x9 && c == 0))
                {
                    for (size_t i = 0; i < open.size(); i++)
                    {
                        if (open[i].channel == channel && open[i].key == a)
                        {
                            open[i].end = tick;
                            m.notes.push_back(open[i]);
                            open.erase(open.begin() + static_cast<long>(i));
                            break;
                        }
                    }
                }
            }
            for (Note& n : open)
            {
                n.end = tick;   // never let go: to the end of the track
                m.notes.push_back(n);
            }
            at = end;
        }
        if (m.notes.empty())
        {
            why = "there are no notes in it";
            return false;
        }
        std::sort(m.tempos.begin(), m.tempos.end(), [](const Tempo& x, const Tempo& y) { return x.tick < y.tick; });
        return true;
    }

    // --- Instruments ---

    struct Instrument
    {
        std::string name;
        std::vector<signed char> data;
        bool loops = false;     // all of it, as those made here loop
        bool fromFont = false;  // a SoundFont's: its XM instrument as it was made, not the sample here
        int fontBank = 0, fontProgram = 0, fontKey = -1;   // which preset, and for a drum which key
        xm::Instrument made;
        int volume = 52;
        // A MOD's own sample keeps its loop and finetune as they were.
        int loopStart = 0, loopLength = 0, finetune = 0;
        int relative = 0;   // an XM's: the semitones its C-4 is heard as
        bool fromMod = false;
    };

    constexpr double kTwoPi = 6.283185307179586;
    constexpr double kRate = 8363;   // what a MOD's C-2 plays a sample at

    signed char clip8(double v) { return static_cast<signed char>(std::max(-127.0, std::min(127.0, std::round(v * 127)))); }

    // What a held tone has besides its wave, as a SID voice might: voices beside it a cycle apart over the loop (a
    // chorus), vibrato, a pulse's width swinging, the loudness wobbling. Each moves a whole number of times in the loop,
    // so that it comes round where it began, and the loop joins without a click.
    struct Moving
    {
        int voices = 1;               // 3: one a cycle sharp and one a cycle flat, besides
        double vibrato = 0;           // of a wave, either way
        int vibratoTimes = 0;         // in the loop, about a second: so many times a second
        double pwm = 0;
        int pwmTimes = 0;
        double tremolo = 0;
        int tremoloTimes = 0;
    };

    // A held tone: whole waves of 32 samples, so that it is C-2 at period 428, 256 of them looped, about a second. MIDI's
    // note 60 is C-2 then.
    Instrument held(const std::string& name, int harmonics, double bright, double pulse, const Moving& moving)
    {
        Instrument i;
        i.name = name;
        i.loops = true;
        const int cycles = 256, n = 32 * cycles;
        const auto wave = [&](double f, double width) {
            f -= std::floor(f);
            if (pulse > 0)
            {
                return (f < width ? 1 : -1) * 0.6 + std::sin(kTwoPi * f) * 0.4;
            }
            double v = 0;
            for (int h = 1; h <= harmonics; h++)
            {
                v += std::sin(kTwoPi * f * h) * std::pow(bright, h - 1) / h;
            }
            return v * 0.7;
        };
        for (int k = 0; k < n; k++)
        {
            const double at = static_cast<double>(k) / n;   // through the loop, 0 to 1
            const double shake = moving.vibrato * std::sin(kTwoPi * moving.vibratoTimes * at);
            const double width = std::min(0.95, std::max(0.05, pulse + moving.pwm * std::sin(kTwoPi * moving.pwmTimes * at)));
            double v = 0;
            for (int voice = 0; voice < moving.voices; voice++)
            {
                const int c = cycles + (voice == 1 ? 1 : voice == 2 ? -1 : 0);
                v += wave(c * at + shake, width);
            }
            v /= std::pow(static_cast<double>(moving.voices), 0.8);   // voices lining up now and then, not clipping
            v *= 1 - moving.tremolo * 0.5 * (1 - std::cos(kTwoPi * moving.tremoloTimes * at));
            i.data.push_back(clip8(v * 0.8));
        }
        return i;
    }

    // A struck or plucked one, from a line as cook sound reads them, at C (261.6), dying away by itself.
    Instrument struck(const std::string& name, const std::string& line)
    {
        Instrument i;
        i.name = name;
        std::vector<float> made;
        std::string why;
        if (!makeSoundLine(line, made, why))
        {
            return i;
        }
        // From 48000 a second to the MOD's rate.
        const size_t n = static_cast<size_t>(made.size() * kRate / 48000.0) & ~static_cast<size_t>(1);
        for (size_t k = 0; k < n; k++)
        {
            i.data.push_back(clip8(made[std::min(made.size() - 1, static_cast<size_t>(static_cast<double>(k) * 48000.0 / kRate))]));
        }
        return i;
    }

    // The sounds there are to choose, by name: each from a line as cook sound reads them, struck and dying away, or
    // held, of so many harmonics so bright, or a pulse so wide, looped.
    struct Made
    {
        const char* name;
        const char* line;
        int harmonics;
        double bright, pulse;
        Moving moving;
        const char* like = nullptr;   // held: the line nearest it, to hear it by, and begin one's own from
    };
    const Made kMade[] = {
        { "piano", "triangle 261.6 1.6s vol 0.45 grit 0.02 fade 2.2", 0, 0, 0, {} },
        { "bells", "sine 261.6 1.4s vol 0.45 fade 1.6", 0, 0, 0, {} },
        { "organ", nullptr, 6, 0.8, 0, { .tremolo = 0.18, .tremoloTimes = 6 }, "sine 261.6 1s vol 0.4 tremolo 0.18 6 fade 0" },
        { "guitar", "saw 261.6 1.2s vol 0.35 soft 0.5 fade 2", 0, 0, 0, {} },
        { "bass", "saw 261.6 1.0s vol 0.45 soft 0.6 fade 1.4", 0, 0, 0, {} },
        { "strings", nullptr, 10, 0.75, 0, { .voices = 3, .vibrato = 0.02, .vibratoTimes = 5 }, "saw 261.6 1s vol 0.35 soft 0.4 vibrato 0.004 5 fade 0" },
        { "brass", nullptr, 8, 0.9, 0, { .vibrato = 0.025, .vibratoTimes = 5 }, "saw 261.6 1s vol 0.4 soft 0.2 vibrato 0.005 5 fade 0" },
        { "reed", nullptr, 3, 0.5, 0, { .vibrato = 0.03, .vibratoTimes = 5 }, "triangle 261.6 1s vol 0.45 vibrato 0.006 5 fade 0" },
        { "lead", nullptr, 0, 0, 0.5, { .vibrato = 0.02, .vibratoTimes = 6, .pwm = 0.2, .pwmTimes = 2 }, "square 261.6 1s vol 0.35 pwm 0.2 2 vibrato 0.004 6 fade 0" },
        { "pad", nullptr, 4, 0.4, 0, { .voices = 3, .tremolo = 0.15, .tremoloTimes = 1 }, "triangle 261.6 1s vol 0.4 vibrato 0.01 5 tremolo 0.15 1 fade 0" },
        { "synth", nullptr, 0, 0, 0.25, { .pwm = 0.15, .pwmTimes = 3 }, "square 261.6 1s vol 0.35 duty 0.25 pwm 0.15 3 fade 0" },
        { "epiano", "sine 261.6 1.6s vol 0.45 fm 1 0.35 fade 2.2", 0, 0, 0, {} },
        { "marimba", "sine 261.6 0.6s vol 0.5 fm 4 0.25 fade 3.5", 0, 0, 0, {} },
        { "vibes", "sine 261.6 2s vol 0.4 fm 4 0.12 tremolo 0.35 5 fade 1.4", 0, 0, 0, {} },
        { "harp", "triangle 261.6 1.4s vol 0.45 soft 0.3 fade 2.5", 0, 0, 0, {} },
        { "pluck", "saw 261.6 0.7s vol 0.4 filter low 3000>300 0.3 fade 2", 0, 0, 0, {} },
        { "steel", "sine 261.6 1s vol 0.45 fm 1.5 0.5 fade 2.2", 0, 0, 0, {} },
        { "flute", nullptr, 2, 0.15, 0, { .vibrato = 0.04, .vibratoTimes = 5 }, "sine 261.6 1s vol 0.45 vibrato 0.006 5 fade 0" },
        { "chip", nullptr, 0, 0, 0.125, {}, "square 261.6 1s vol 0.3 duty 0.125 fade 0" },
        { "sid bass", "saw 261.6 0.8s vol 0.35 filter low 2500>200 0.8 fade 1", 0, 0, 0, {} },
        { "sid lead", "square 261.6 2s vol 0.3 pwm 0.35 2 vibrato 0.008 6 fade 0.3", 0, 0, 0, {} },
        { "choir", nullptr, 5, 0.35, 0, { .voices = 3, .vibrato = 0.025, .vibratoTimes = 5 }, "triangle 261.6 1s vol 0.4 soft 0.3 vibrato 0.006 5 fade 0" },
        { "trumpet", nullptr, 12, 0.95, 0, { .vibrato = 0.02, .vibratoTimes = 5 }, "saw 261.6 1s vol 0.4 vibrato 0.005 5 fade 0" },
        { "accordion", nullptr, 5, 0.7, 0, { .voices = 3, .tremolo = 0.1, .tremoloTimes = 6 }, "square 261.6 1s vol 0.35 duty 0.4 tremolo 0.2 6 fade 0" },
        { "dist guitar", "saw 261.6 1.5s vol 1 filter low 2200 0.3 fade 0.7", 0, 0, 0, {} },
        { "sitar", "saw 261.6 1.3s vol 0.45 fm 2 0.3 filter band 2000>800 0.4 fade 2", 0, 0, 0, {} },
        { "timpani", "sine 261.6>250 1.2s vol 0.45 fm 1.5 0.12 fade 2.5", 0, 0, 0, {} },
        { "kick", "sine 160>45 0.3s vol 0.9 fade 1.5", 0, 0, 0, {} },
        { "snare", "noise 0 0.22s vol 0.7 soft 0.3 grit 0.3 fade 1.8", 0, 0, 0, {} },
        { "clap", "noise 0 0.16s vol 0.6 soft 0.15 fade 2.2", 0, 0, 0, {} },
        { "closed hat", "noise 0 0.07s vol 0.4 fade 2.5", 0, 0, 0, {} },
        { "open hat", "noise 0 0.35s vol 0.35 fade 1.2", 0, 0, 0, {} },
        { "crash", "noise 0 1.2s vol 0.45 soft 0.05 fade 1", 0, 0, 0, {} },
        { "ride", "noise 3200 0.6s vol 0.3 fade 1.4", 0, 0, 0, {} },
        { "tom", "sine 220>110 0.3s vol 0.8 fade 1.5", 0, 0, 0, {} },
        { "cowbell", "square 540 0.3s vol 0.35 fm 1.48 0.4 soft 0.3 fade 2.5", 0, 0, 0, {} },
        { "shaker", "noise 0 0.09s vol 0.3 attack 0.02 fade 1.5", 0, 0, 0, {} },
        { "conga", "sine 300>200 0.25s vol 0.7 fm 1.5 0.15 fade 2", 0, 0, 0, {} },
        { "rim", "square 1800 0.03s vol 0.4 soft 0.4 fade 3", 0, 0, 0, {} },
        { "triangle", "sine 4200 1s vol 0.25 fm 2.76 0.3 fade 2", 0, 0, 0, {} },
        { "woodblock", "sine 900 0.06s vol 0.6 fm 2.3 0.3 fade 3", 0, 0, 0, {} },
        { "timbale", "triangle 420>380 0.35s vol 0.5 ring 1.6 fade 2.5", 0, 0, 0, {} },
        { "splash", "noise 0 0.5s vol 0.4 soft 0.02 fade 1.6", 0, 0, 0, {} },
        { "guiro", "noise 2500 0.25s vol 0.3 tremolo 1 40 fade 1", 0, 0, 0, {} },
    };
    const char* const kFamilies[] = { "Piano", "Chromatic", "Organ", "Guitar", "Bass", "Strings", "Ensemble", "Brass", "Reed", "Pipe",
                                      "Synth lead", "Synth pad", "Synth effects", "Ethnic", "Percussive", "Sound effects" };

    // General MIDI's 128 instruments, by name.
    const char* const kGeneralMidi[128] = {
        "Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-tonk Piano", "Electric Piano 1", "Electric Piano 2", "Harpsichord", "Clavinet",
        "Celesta", "Glockenspiel", "Music Box", "Vibraphone", "Marimba", "Xylophone", "Tubular Bells", "Dulcimer",
        "Drawbar Organ", "Percussive Organ", "Rock Organ", "Church Organ", "Reed Organ", "Accordion", "Harmonica", "Tango Accordion",
        "Nylon Guitar", "Steel Guitar", "Jazz Guitar", "Clean Guitar", "Muted Guitar", "Overdriven Guitar", "Distortion Guitar", "Guitar Harmonics",
        "Acoustic Bass", "Fingered Bass", "Picked Bass", "Fretless Bass", "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2",
        "Violin", "Viola", "Cello", "Contrabass", "Tremolo Strings", "Pizzicato Strings", "Orchestral Harp", "Timpani",
        "String Ensemble 1", "String Ensemble 2", "Synth Strings 1", "Synth Strings 2", "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit",
        "Trumpet", "Trombone", "Tuba", "Muted Trumpet", "French Horn", "Brass Section", "Synth Brass 1", "Synth Brass 2",
        "Soprano Sax", "Alto Sax", "Tenor Sax", "Baritone Sax", "Oboe", "English Horn", "Bassoon", "Clarinet",
        "Piccolo", "Flute", "Recorder", "Pan Flute", "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina",
        "Square Lead", "Sawtooth Lead", "Calliope Lead", "Chiff Lead", "Charang Lead", "Voice Lead", "Fifths Lead", "Bass and Lead",
        "New Age Pad", "Warm Pad", "Polysynth Pad", "Choir Pad", "Bowed Pad", "Metallic Pad", "Halo Pad", "Sweep Pad",
        "Rain", "Soundtrack", "Crystal", "Atmosphere", "Brightness", "Goblins", "Echoes", "Sci-fi",
        "Sitar", "Banjo", "Shamisen", "Koto", "Kalimba", "Bagpipe", "Fiddle", "Shanai",
        "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock", "Taiko Drum", "Melodic Tom", "Synth Drum", "Reverse Cymbal",
        "Guitar Fret Noise", "Breath Noise", "Seashore", "Bird Tweet", "Telephone Ring", "Helicopter", "Applause", "Gunshot",
    };

    // General MIDI's 128, each the made sound nearest it.
    const char* soundForProgram(int program)
    {
        static const char* const byProgram[128] = {
            "piano", "piano", "piano", "piano", "epiano", "epiano", "pluck", "pluck",                    // pianos
            "bells", "bells", "bells", "vibes", "marimba", "marimba", "bells", "pluck",                  // chromatic
            "organ", "organ", "organ", "organ", "organ", "accordion", "accordion", "accordion",          // organs
            "guitar", "guitar", "guitar", "guitar", "pluck", "dist guitar", "dist guitar", "guitar",     // guitars
            "bass", "bass", "bass", "bass", "bass", "bass", "sid bass", "sid bass",                      // basses
            "strings", "strings", "strings", "strings", "strings", "pluck", "harp", "timpani",           // strings
            "strings", "strings", "strings", "strings", "choir", "choir", "choir", "brass",              // ensembles
            "trumpet", "trumpet", "brass", "trumpet", "brass", "brass", "brass", "brass",                // brass
            "reed", "reed", "reed", "reed", "reed", "reed", "reed", "reed",                              // reeds
            "flute", "flute", "flute", "flute", "flute", "flute", "flute", "flute",                      // pipes
            "chip", "lead", "sid lead", "flute", "sid lead", "pad", "lead", "sid bass",                  // synth leads
            "pad", "pad", "pad", "choir", "pad", "pad", "pad", "pad",                                    // synth pads
            "synth", "synth", "bells", "pad", "synth", "synth", "synth", "synth",                        // synth effects
            "sitar", "pluck", "pluck", "pluck", "marimba", "reed", "strings", "reed",                    // ethnic
            "bells", "cowbell", "steel", "marimba", "tom", "tom", "tom", "crash",                        // percussive
            "synth", "synth", "synth", "synth", "synth", "synth", "synth", "crash",                      // sound effects
        };
        return byProgram[program & 127];
    }

    // Drums by what is hit, as General MIDI's drum keys are.
    const char* soundForDrum(int key)
    {
        switch (key)
        {
        case 35: case 36: return "kick";
        case 37: return "rim";
        case 38: case 40: return "snare";
        case 39: return "clap";
        case 42: case 44: return "closed hat";
        case 46: return "open hat";
        case 49: case 57: return "crash";
        case 52: case 55: return "splash";
        case 51: case 53: case 59: return "ride";
        case 56: return "cowbell";
        case 54: case 69: case 70: case 82: return "shaker";
        case 60: case 61: case 62: case 63: case 64: return "conga";
        case 65: case 66: return "timbale";
        case 73: case 74: return "guiro";
        case 75: case 76: case 77: return "woodblock";
        case 80: case 81: return "triangle";
        default: return "tom";
        }
    }

    // A WAV's samples, its channels mixed, at the MOD's rate.
    bool readWav(const std::string& path, Instrument& out, std::string& why)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
        if (!in)
        {
            why = "can't read " + path;
            return false;
        }
        Bytes b(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
        const auto le = [&](size_t at, int n) {
            unsigned long v = 0;
            for (int k = n - 1; k >= 0; k--) v = v << 8 | b[at + static_cast<size_t>(k)];
            return v;
        };
        if (b.size() < 44 || memcmp(b.data(), "RIFF", 4) != 0)
        {
            why = path + " isn't a WAV";
            return false;
        }
        unsigned long channels = 0, rate = 0, bits = 0, format = 0;
        size_t at = 12;
        while (at + 8 <= b.size())
        {
            const unsigned long size = le(at + 4, 4);
            if (!memcmp(b.data() + at, "fmt ", 4) && size >= 16)
            {
                format = le(at + 8, 2);
                channels = le(at + 10, 2);
                rate = le(at + 12, 4);
                bits = le(at + 22, 2);
            }
            else if (!memcmp(b.data() + at, "data", 4) && channels && rate && (bits == 8 || bits == 16) && format == 1)
            {
                const size_t bytes = bits / 8, frames = std::min<size_t>(size, b.size() - at - 8) / (bytes * channels);
                std::vector<float> mono(frames);
                for (size_t f = 0; f < frames; f++)
                {
                    float sum = 0;
                    for (unsigned long c = 0; c < channels; c++)
                    {
                        const size_t p = at + 8 + (f * channels + c) * bytes;
                        sum += bits == 8 ? (b[p] - 128) / 128.0f : static_cast<float>(static_cast<short>(le(p, 2))) / 32768.0f;
                    }
                    mono[f] = sum / static_cast<float>(channels);
                }
                const size_t n = std::min<size_t>(131070, static_cast<size_t>(frames * kRate / rate)) & ~static_cast<size_t>(1);
                for (size_t k = 0; k < n; k++)
                {
                    out.data.push_back(clip8(mono[std::min(frames - 1, static_cast<size_t>(static_cast<double>(k) * rate / kRate))]));
                }
                return true;
            }
            at += 8 + size + (size & 1);
        }
        why = path + " isn't a WAV of 8 or 16-bit PCM";
        return false;
    }

    // Instrument n (1 to 128) of an XM: its first sample, made 8-bit, its volume, finetune (to a MOD's sixteenths),
    // relative note and loop.
    bool readXmSample(const Bytes& b, const std::string& path, int n, Instrument& out, std::string& why)
    {
        const auto le16 = [&](size_t at) { return at + 2 <= b.size() ? static_cast<size_t>(b[at] | b[at + 1] << 8) : 0; };
        const auto le32 = [&](size_t at) { return at + 4 <= b.size() ? static_cast<size_t>(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | static_cast<size_t>(b[at + 3]) << 24) : 0; };
        const size_t patterns = le16(70), instruments = le16(72);
        if (n < 1 || static_cast<size_t>(n) > instruments)
        {
            why = path + " has no instrument " + std::to_string(n);
            return false;
        }
        size_t at = 60 + le32(60);
        for (size_t p = 0; p < patterns && at < b.size(); p++) at += le32(at) + le16(at + 7);
        for (int k = 1; k <= n && at + 29 <= b.size(); k++)
        {
            const size_t size = le32(at), count = le16(at + 27);
            const size_t sampleHeader = count ? le32(at + 29) : 40;
            std::string name(reinterpret_cast<const char*>(b.data() + at + 4), 22);
            at += size;
            size_t data = at + count * sampleHeader;
            if (k < n)
            {
                for (size_t s = 0; s < count; s++) data += le32(at + s * sampleHeader);
                at = data;
                continue;
            }
            if (count == 0 || at + 18 > b.size())
            {
                why = path + " has no sample in instrument " + std::to_string(n);
                return false;
            }
            const size_t bytes = le32(at), type = b[at + 14];
            const bool wide = type & 0x10;
            const size_t unit = wide ? 2 : 1, length = std::min(bytes, b.size() > data ? b.size() - data : 0) / unit;
            out.data.resize(length);
            int v = 0;
            for (size_t i = 0; i < length; i++)
            {
                if (wide)
                {
                    v = static_cast<short>(v + static_cast<short>(le16(data + i * 2)));
                    out.data[i] = static_cast<signed char>(v >> 8);
                }
                else
                {
                    v = static_cast<signed char>(v + static_cast<signed char>(b[data + i]));
                    out.data[i] = static_cast<signed char>(v);
                }
            }
            out.volume = std::min<int>(64, b[at + 12]);
            out.finetune = (static_cast<signed char>(b[at + 13]) / 16) & 15;
            out.relative = static_cast<signed char>(b[at + 16]);
            out.loopStart = (type & 3) ? static_cast<int>(le32(at + 4) / unit) : 0;
            out.loopLength = (type & 3) ? static_cast<int>(le32(at + 8) / unit) : 0;
            out.fromMod = true;
            name = name.substr(0, name.find('\0'));
            for (char& c : name) c = static_cast<unsigned char>(c) < 32 ? ' ' : c;
            out.name = name;
            return true;
        }
        why = path + " has no instrument " + std::to_string(n);
        return false;
    }

    // Sample n (1 to 31) of a MOD: its bytes, volume, finetune and loop, as they are; or instrument n of an XM.
    bool readModSample(const std::string& path, int n, Instrument& out, std::string& why)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
        if (!in)
        {
            why = "can't read " + path;
            return false;
        }
        Bytes b(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
        if (b.size() >= 80 && !memcmp(b.data(), "Extended Module: ", 17)) return readXmSample(b, path, n, out, why);
        if (b.size() < 1084 || n < 1 || n > 31)
        {
            why = path + " isn't a MOD with a sample " + std::to_string(n);
            return false;
        }
        // Its channels, from the mark, and so where the samples begin.
        const char* tag = reinterpret_cast<const char*>(b.data() + 1080);
        int channels = 0;
        if (!memcmp(tag, "M.K.", 4) || !memcmp(tag, "M!K!", 4) || !memcmp(tag, "FLT4", 4) || !memcmp(tag, "4CHN", 4)) channels = 4;
        else if (!memcmp(tag, "FLT8", 4) || !memcmp(tag, "CD81", 4) || !memcmp(tag, "OKTA", 4)) channels = 8;
        else if (tag[0] >= '1' && tag[0] <= '9' && !memcmp(tag + 1, "CHN", 3)) channels = tag[0] - '0';
        else if (tag[0] >= '1' && tag[0] <= '3' && tag[1] >= '0' && tag[1] <= '9' && (!memcmp(tag + 2, "CH", 2) || !memcmp(tag + 2, "CN", 2))) channels = (tag[0] - '0') * 10 + tag[1] - '0';
        if (channels == 0)
        {
            why = path + " isn't a MOD that can be read";
            return false;
        }
        int patterns = 0;
        for (int o = 0; o < 128; o++) patterns = std::max(patterns, b[952 + static_cast<size_t>(o)] + 1);
        size_t at = 1084 + static_cast<size_t>(patterns) * 64 * static_cast<size_t>(channels) * 4;
        for (int k = 1; k <= 31; k++)
        {
            const size_t h = 20 + static_cast<size_t>(k - 1) * 30;
            const size_t length = be(b, h + 22, 2) * 2;
            if (k == n)
            {
                if (length == 0)
                {
                    why = path + " has no sample " + std::to_string(n);
                    return false;
                }
                const size_t have = at < b.size() ? std::min(length, b.size() - at) : 0;
                out.data.assign(reinterpret_cast<const signed char*>(b.data() + at), reinterpret_cast<const signed char*>(b.data() + at + have));
                out.finetune = b[h + 24] & 15;
                out.volume = std::min<int>(64, b[h + 25]);
                out.loopStart = static_cast<int>(be(b, h + 26, 2)) * 2;
                out.loopLength = static_cast<int>(be(b, h + 28, 2)) * 2;
                out.fromMod = true;
                std::string name(reinterpret_cast<const char*>(b.data() + h), 22);
                name = name.substr(0, name.find('\0'));
                for (char& c : name) c = static_cast<unsigned char>(c) < 32 ? ' ' : c;
                out.name = name;
                return true;
            }
            at += length;
        }
        return false;
    }

    // A sound chosen by name, or "wav:" and a WAV's path, "line:" and a line as cook sound reads them, or "mod:", a MOD's
    // path, ":" and which of its samples.
    bool soundNamed(const std::string& choice, Instrument& out, std::string& why)
    {
        if (choice.rfind("mod:", 0) == 0)
        {
            const size_t colon = choice.rfind(':');
            const int n = colon > 4 ? atoi(choice.c_str() + colon + 1) : 0;
            return readModSample(choice.substr(4, colon > 4 ? colon - 4 : std::string::npos), n, out, why);
        }
        if (choice.rfind("wav:", 0) == 0)
        {
            return readWav(choice.substr(4), out, why);
        }
        if (choice.rfind("line:", 0) == 0)
        {
            out = struck("", choice.substr(5));
            why = out.data.empty() ? "\"" + choice.substr(5) + "\" isn't a sound's line: cook sound --help" : "";
            return !out.data.empty();
        }
        for (const Made& m : kMade)
        {
            if (choice != m.name) continue;
            out = m.line ? struck("", m.line) : held("", m.harmonics, m.bright, m.pulse, m.moving);
            return true;
        }
        why = "there is no sound called \"" + choice + "\": " + std::string(kMade[0].name);
        for (size_t k = 1; k < sizeof(kMade) / sizeof(kMade[0]); k++) why += std::string(", ") + kMade[k].name;
        why += ", wav:FILE, line:LINE or mod:FILE:SAMPLE";
        return false;
    }

    // --- The MOD ---

    struct Cell
    {
        int period = 0, sample = 0, effect = 0, param = 0;
        bool off = false;   // the note let go (XM's key off)
    };

    int periodOf(int note)   // 0 is C-0, 24 C-2 (428)
    {
        note = std::max(-24, std::min(71, note));   // XM's C-0 to B-7
        return static_cast<int>(std::lround(428.0 * std::pow(2.0, -(note - 24) / 12.0)));
    }

    int wrongArgs(const std::string& why)
    {
        fprintf(stderr, "%s\ncook music --help says what can be asked.\n", why.c_str());
        return 2;
    }
}

// General MIDI's drum keys, 35 to 81, by name.
static const char* const kGeneralMidiDrums[47] = {
    "Acoustic Bass Drum", "Bass Drum", "Side Stick", "Acoustic Snare", "Hand Clap", "Electric Snare", "Low Floor Tom", "Closed Hi-Hat",
    "High Floor Tom", "Pedal Hi-Hat", "Low Tom", "Open Hi-Hat", "Low-Mid Tom", "Hi-Mid Tom", "Crash Cymbal 1", "High Tom",
    "Ride Cymbal 1", "Chinese Cymbal", "Ride Bell", "Tambourine", "Splash Cymbal", "Cowbell", "Crash Cymbal 2", "Vibraslap",
    "Ride Cymbal 2", "Hi Bongo", "Low Bongo", "Mute Hi Conga", "Open Hi Conga", "Low Conga", "High Timbale", "Low Timbale",
    "High Agogo", "Low Agogo", "Cabasa", "Maracas", "Short Whistle", "Long Whistle", "Short Guiro", "Long Guiro",
    "Claves", "Hi Wood Block", "Low Wood Block", "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle",
};

// Every sound made here for an instrument or drum: its name, its line (or, held, the line nearest it), whether it is
// held, and General MIDI's instruments it is for, a line of JSON each.
int musicInstruments()
{
    for (const Made& m : kMade)
    {
        std::string programs;
        for (int p = 0; p < 128; p++)
        {
            if (!strcmp(soundForProgram(p), m.name))
            {
                programs += std::string(programs.empty() ? "\"" : ",\"") + kGeneralMidi[p] + "\"";
            }
        }
        for (int key = 35; key <= 81; key++)
        {
            if (!strcmp(soundForDrum(key), m.name))
            {
                programs += std::string(programs.empty() ? "\"" : ",\"") + kGeneralMidiDrums[key - 35] + "\"";
            }
        }
        static const char* const drums[] = { "kick", "snare", "clap", "closed hat", "open hat", "crash", "ride", "tom", "cowbell", "shaker", "conga",
                                             "rim", "triangle", "woodblock", "timbale", "splash", "guiro" };
        bool drum = false;
        for (const char* d : drums) drum = drum || !strcmp(d, m.name);
        printf("{\"name\":\"%s\",\"line\":\"%s\",\"held\":%s,\"drum\":%s,\"programs\":[%s]}\n", m.name, m.line ? m.line : m.like,
               m.line ? "false" : "true", drum ? "true" : "false", programs.c_str());
    }
    return 0;
}

int musicImport(int argc, char** argv)
{
    std::string from, to;
    int channels = 8, perBeat = 4;
    std::string fontPath;                 // a SoundFont to play every channel and drum not given another sound
    bool info = false;
    std::string channelSound[16];         // chosen for a MIDI channel, from 1
    std::vector<std::pair<int, std::string>> drumSound;   // chosen for a drum key
    int channelShift[16] = {};                            // semitones, for a MIDI channel
    std::vector<std::pair<int, int>> drumShift;           // semitones, for a drum key
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--info")
        {
            info = true;
        }
        else if (a == "--transpose" && i + 1 < argc)
        {
            // 2=-12 for a channel, d42=5 for a drum key.
            const std::string v = argv[++i];
            const size_t eq = v.find('=');
            const bool drumKey = !v.empty() && v[0] == 'd';
            const int n = eq == std::string::npos ? 0 : atoi(v.substr(drumKey ? 1 : 0, eq - (drumKey ? 1 : 0)).c_str());
            const int by = eq == std::string::npos ? 0 : atoi(v.c_str() + eq + 1);
            if (eq == std::string::npos || by < -48 || by > 48 || (!drumKey && (n < 1 || n > 16)) || (drumKey && (n < 1 || n > 127)))
            {
                return wrongArgs("--transpose wants a MIDI channel or d and a drum key, and semitones: 2=-12, d42=5");
            }
            if (drumKey) drumShift.push_back({ n, by });
            else channelShift[n - 1] = by;
        }
        else if ((a == "--sound" || a == "--drum") && i + 1 < argc)
        {
            const std::string v = argv[++i];
            const size_t eq = v.find('=');
            const int n = eq == std::string::npos ? 0 : atoi(v.substr(0, eq).c_str());
            if (eq == std::string::npos || (a == "--sound" && (n < 1 || n > 16)) || (a == "--drum" && (n < 1 || n > 127)))
            {
                return wrongArgs(a == "--sound" ? "--sound wants a MIDI channel, 1 to 16, and a sound: 1=strings" : "--drum wants a drum key and a sound: 42=open hat");
            }
            if (a == "--sound") channelSound[n - 1] = v.substr(eq + 1);
            else drumSound.push_back({ n, v.substr(eq + 1) });
        }
        else if (a == "--soundfont" && i + 1 < argc)
        {
            fontPath = argv[++i];
        }
        else if (a == "--channels" && i + 1 < argc)
        {
            channels = atoi(argv[++i]);
            if (channels < 4 || channels > 32)
            {
                return wrongArgs("--channels wants 4 to 32");
            }
        }
        else if (a == "--rows-per-beat" && i + 1 < argc)
        {
            perBeat = atoi(argv[++i]);
            if (perBeat < 1 || perBeat > 16)
            {
                return wrongArgs("--rows-per-beat wants 1 to 16");
            }
        }
        else if (a.size() > 1 && a[0] == '-')
        {
            return wrongArgs(a + " isn't an option");
        }
        else if (from.empty()) from = a;
        else if (to.empty()) to = a;
        else return wrongArgs("\"" + a + "\" is one too many");
    }
    if (from.empty() || (to.empty() && !info))
    {
        return wrongArgs("say the MIDI file, and the MOD to write");
    }
    Bytes file;
    {
        std::ifstream in(std::filesystem::path(std::u8string(from.begin(), from.end())), std::ios::binary | std::ios::ate);
        if (!in)
        {
            fprintf(stderr, "can't read %s\n", from.c_str());
            return 1;
        }
        file.resize(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    Midi m;
    std::string why;
    if (!readMidi(file, m, why))
    {
        fprintf(stderr, "%s: %s\n", from.c_str(), why.c_str());
        return 1;
    }
    // What it has, for whoever is to choose its sounds: a line of JSON for each channel and program it plays, and one
    // for each drum key.
    if (info)
    {
        // Notes at once, of a channel (or all the drums), on its rows: the channels it would want.
        const auto most = [&](int channel) {
            std::vector<std::pair<long, int>> changes;
            const double perRow = static_cast<double>(m.division) / perBeat;
            for (const Note& n : m.notes)
            {
                if (n.channel != channel) continue;
                const long start = std::lround(static_cast<double>(n.start) / perRow);
                changes.push_back({ start, 1 });
                changes.push_back({ std::max(start + 1, std::lround(static_cast<double>(n.end) / perRow)), -1 });
            }
            std::sort(changes.begin(), changes.end(), [](const auto& x, const auto& y) { return x.first < y.first || (x.first == y.first && x.second < y.second); });
            int now = 0, top = 0;
            for (const auto& c : changes) top = std::max(top, now += c.second);
            return top;
        };
        const auto json = [](const std::string& t) {
            std::string o;
            for (char c : t)
            {
                if (c == '"' || c == '\\') o += '\\';
                if (static_cast<unsigned char>(c) >= 32) o += c;
            }
            return o;
        };
        for (int ch = 0; ch < 16; ch++)
        {
            std::vector<int> programs;
            for (const Note& n : m.notes)
                if (n.channel == ch && ch != 9 && std::find(programs.begin(), programs.end(), n.program) == programs.end()) programs.push_back(n.program);
            for (int program : programs)
            {
                int count = 0, low = 127, high = 0;
                for (const Note& n : m.notes)
                    if (n.channel == ch && n.program == program)
                    {
                        count++;
                        low = std::min(low, n.key);
                        high = std::max(high, n.key);
                    }
                printf("{\"channel\":%d,\"program\":%d,\"family\":\"%s\",\"track\":\"%s\",\"notes\":%d,\"low\":%d,\"high\":%d,\"most\":%d,\"sound\":\"%s\"}\n",
                       ch + 1, program, kFamilies[(program / 8) & 15], json(m.channelNames[ch]).c_str(), count, low, high, most(ch), soundForProgram(program));
            }
        }
        std::vector<int> keys;
        for (const Note& n : m.notes)
            if (n.channel == 9 && std::find(keys.begin(), keys.end(), n.key) == keys.end()) keys.push_back(n.key);
        std::sort(keys.begin(), keys.end());
        for (int key : keys)
        {
            int count = 0;
            for (const Note& n : m.notes) count += n.channel == 9 && n.key == key;
            printf("{\"drum\":%d,\"notes\":%d,\"track\":\"%s\",\"most\":%d,\"sound\":\"%s\"}\n", key, count, json(m.channelNames[9]).c_str(), most(9), soundForDrum(key));
        }
        return 0;
    }
    // A row at the tick nearest it.
    const double ticksPerRow = static_cast<double>(m.division) / perBeat;
    const auto rowOf = [&](unsigned long tick) { return static_cast<long>(std::lround(static_cast<double>(tick) / ticksPerRow)); };

    // Instruments: one for each MIDI channel (and each program it changes to), and one for each drum key; each the
    // sound chosen for it, or the one its program or key is. Named for its channel and what it is, so that which is
    // which can be seen.
    std::vector<Instrument> instruments;
    std::vector<int> keyOf;   // channel * 128 + program, or 100000 + drum key
    bool failed = false;
    // A SoundFont: its preset for each program, its drum kit (bank 128) for the drums; envelopes in ticks at the song's
    // first tempo.
    sf2::Font font;
    if (!fontPath.empty())
    {
        std::string fontWhy;
        if (!sf2::read(fontPath, font, fontWhy))
        {
            fprintf(stderr, "%s\n", fontWhy.c_str());
            return 1;
        }
    }
    const double firstBpm = m.tempos.empty() || m.tempos[0].tick > 0 ? 120 : m.tempos[0].bpm;
    const double tickMs = 2500.0 / std::max(32, std::min(255, static_cast<int>(std::lround(firstBpm * perBeat / 4.0))));
    const auto instrumentFor = [&](const Note& n) {
        const int key = n.channel == 9 ? 100000 + n.key : n.channel * 128 + n.program;
        for (size_t i = 0; i < keyOf.size(); i++)
        {
            if (keyOf[i] == key) return static_cast<int>(i) + 1;
        }
        if (instruments.size() >= 128) return 0;
        // From the SoundFont, unless a sound was chosen for it.
        // A sound of preset:BANK:PROGRAM is the SoundFont's own, another than it would choose.
        std::string asked;
        if (n.channel == 9)
        {
            for (const auto& d : drumSound)
                if (d.first == n.key) asked = d.second;
        }
        else
        {
            asked = channelSound[n.channel];
        }
        int askedBank = -1, askedProgram = 0;
        if (asked.compare(0, 7, "preset:") == 0 && sscanf(asked.c_str() + 7, "%d:%d", &askedBank, &askedProgram) == 2)
        {
            asked.clear();
        }
        if (!font.presets.empty() && asked.empty())
        {
            Instrument inst;
            const sf2::Preset* preset = askedBank >= 0 ? sf2::find(font, askedBank, askedProgram) : sf2::find(font, n.channel == 9 ? 128 : 0, n.program);
            const bool made = preset && (n.channel == 9 ? sf2::key(font, *preset, n.key, tickMs, inst.made) : sf2::instrument(font, *preset, tickMs, inst.made));
            if (made)
            {
                char name[64];
                if (n.channel == 9)
                    snprintf(name, sizeof(name), "10 %s %d", inst.made.name.c_str(), n.key);
                else
                    snprintf(name, sizeof(name), "%d %s", n.channel + 1, inst.made.name.c_str());
                inst.made.name = name;
                inst.name = name;
                inst.fromFont = true;
                inst.fontBank = preset->bank;
                inst.fontProgram = preset->program;
                inst.fontKey = n.channel == 9 ? n.key : -1;
                inst.volume = 64;
                instruments.push_back(inst);
                keyOf.push_back(key);
                return static_cast<int>(instruments.size());
            }
        }
        std::string choice = n.channel == 9 ? soundForDrum(n.key) : soundForProgram(n.program);
        if (n.channel != 9 && !channelSound[n.channel].empty() && channelSound[n.channel].compare(0, 7, "preset:") != 0) choice = channelSound[n.channel];
        for (const auto& d : drumSound)
            if (n.channel == 9 && d.first == n.key && d.second.compare(0, 7, "preset:") != 0) choice = d.second;
        Instrument inst;
        std::string problem;
        if (!soundNamed(choice, inst, problem))
        {
            fprintf(stderr, "%s\n", problem.c_str());
            failed = true;
            soundNamed(n.channel == 9 ? soundForDrum(n.key) : soundForProgram(n.program), inst, problem);
        }
        char name[64];
        const std::string what = inst.fromMod && !inst.name.empty() ? inst.name
                                 : choice.rfind("wav:", 0) == 0 ? std::filesystem::path(std::u8string(choice.begin() + 4, choice.end())).stem().string()
                                 : choice.rfind("line:", 0) == 0 ? "line" : choice;
        if (n.channel == 9)
            snprintf(name, sizeof(name), "10 %s %d", what.c_str(), n.key);
        else
            snprintf(name, sizeof(name), "%d %s", n.channel + 1, (m.channelNames[n.channel].empty() || inst.fromMod ? what : m.channelNames[n.channel]).c_str());
        inst.name = name;
        instruments.push_back(inst);
        keyOf.push_back(key);
        return static_cast<int>(instruments.size());
    };

    std::vector<Note> notes = m.notes;
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.start < b.start || (a.start == b.start && a.key > b.key); });
    long lastRow = 0;
    for (const Note& n : notes)
    {
        lastRow = std::max(lastRow, std::max(rowOf(n.end), rowOf(n.start) + 1));   // the row after its last
    }
    const long most = 256L * 64;   // 256 patterns, an XM's most
    const bool cut = lastRow > most;
    lastRow = std::min(lastRow, most);
    const long patterns = (lastRow + 63) / 64;
    std::vector<Cell> cells(static_cast<size_t>(patterns * 64 * channels));
    const auto at = [&](long row, int channel) -> Cell& { return cells[static_cast<size_t>(row * channels + channel)]; };

    // Each instrument its own channels, side by side, as many as it plays notes at once, in the order they first play;
    // the drums, all of them, one instrument. If they don't all fit, those with the most at once give some up first,
    // down to one each, and the lowest notes of their chords are left out, so that each part stays in its own channels.
    // Only an instrument left without any, when there are more than channels, takes whichever is free.
    struct Group
    {
        int key;            // the MIDI channel, or -1 for the drums
        long first = 0;
        int most = 0;       // notes at once
        int from = 0, count = 0;
    };
    std::vector<Group> groups;
    const auto groupOf = [&](const Note& n) {
        const int key = n.channel == 9 ? -1 : n.channel;
        for (size_t g = 0; g < groups.size(); g++)
            if (groups[g].key == key) return static_cast<int>(g);
        groups.push_back({ key, rowOf(n.start) });
        return static_cast<int>(groups.size()) - 1;
    };
    {
        // Notes at once, a row at a time: where each begins and ends.
        std::vector<std::vector<std::pair<long, int>>> changes;
        for (const Note& n : notes)
        {
            const int g = groupOf(n);
            if (static_cast<size_t>(g) >= changes.size()) changes.resize(static_cast<size_t>(g) + 1);
            const long start = rowOf(n.start);
            changes[static_cast<size_t>(g)].push_back({ start, 1 });
            changes[static_cast<size_t>(g)].push_back({ std::max(start + 1, rowOf(n.end)), -1 });
        }
        for (size_t g = 0; g < groups.size(); g++)
        {
            std::sort(changes[g].begin(), changes[g].end(), [](const auto& x, const auto& y) { return x.first < y.first || (x.first == y.first && x.second < y.second); });
            int now = 0;
            for (const auto& c : changes[g])
            {
                now += c.second;
                groups[g].most = std::max(groups[g].most, now);
            }
        }
        for (Group& g : groups) g.count = std::max(1, g.most);
        int total = 0;
        for (const Group& g : groups) total += g.count;
        while (total > channels)
        {
            Group* widest = nullptr;
            for (Group& g : groups)
                if (g.count > 1 && (widest == nullptr || g.count > widest->count)) widest = &g;
            if (widest == nullptr) break;   // one each, and still too many: those past the last channel share
            widest->count--;
            total--;
        }
        int next = 0;
        for (Group& g : groups)
        {
            g.from = std::min(next, channels - 1);
            g.count = std::max(0, std::min(g.count, channels - g.from));
            next += g.count;
        }
    }
    std::vector<long> busyUntil(static_cast<size_t>(channels), -1);
    int dropped = 0;
    for (const Note& n : notes)
    {
        const long start = rowOf(n.start);
        long end = std::max(start + 1, rowOf(n.end));
        if (start >= lastRow) continue;
        const int sample = instrumentFor(n);
        if (sample == 0) { dropped++; continue; }
        const Group& group = groups[static_cast<size_t>(groupOf(n))];
        const auto free = [&](int c) { return busyUntil[static_cast<size_t>(c)] <= start && at(start, c).period == 0; };
        int chosen = -1;
        for (int c = group.from; c < group.from + group.count && chosen < 0; c++)
            if (free(c)) chosen = c;
        for (int c = 0; c < channels && chosen < 0 && group.count == 0; c++)
            if (free(c)) chosen = c;
        if (chosen < 0) { dropped++; continue; }
        // MIDI's 60 is C-2 (XM's C-4), as each sample is made; a SoundFont's notes over XM's eight octaves, others a MOD's
        // five.
        const bool fromFont = instruments[static_cast<size_t>(sample - 1)].fromFont;
        int note = n.channel == 9 ? 24 : n.key - 36;
        note += channelShift[n.channel];
        for (const auto& d : drumShift)
            if (n.channel == 9 && d.first == n.key) note += d.second;
        const int lowest = fromFont ? -24 : 0, highest = fromFont ? 71 : 59;
        while (note < lowest) note += 12;
        while (note > highest) note -= 12;
        Cell& c = at(start, chosen);
        c.period = periodOf(note);
        c.sample = sample;
        const int volume = std::max(1, std::min(64, n.velocity * 64 / 127));
        const Instrument& inst = instruments[static_cast<size_t>(sample - 1)];
        if (volume < inst.volume) { c.effect = 0xC; c.param = volume; }
        busyUntil[static_cast<size_t>(chosen)] = end;
        // Let go where it ends, unless another note begins there: a held one is cut, as a key is let go; a SoundFont's let
        // go, its release heard.
        const bool holds = inst.loops || (inst.fromMod && inst.loopLength > 2);
        if (inst.fromFont && end > start && end < patterns * 64 && at(end, chosen).period == 0 && !at(end, chosen).off)
        {
            at(end, chosen).off = true;
        }
        else if (holds && end > start && end < patterns * 64 && at(end, chosen).period == 0 && at(end, chosen).effect == 0)
        {
            at(end, chosen).effect = 0xC;
            at(end, chosen).param = 0;
        }
    }

    // Speed and tempo: 6 ticks a row, which makes the tempo its beats a minute at four rows a beat; and as it changes.
    const auto setEffect = [&](long row, int effect, int param) {
        for (int c = channels - 1; c >= 0; c--)
        {
            if (at(row, c).effect == 0 && at(row, c).param == 0)
            {
                at(row, c).effect = effect;
                at(row, c).param = param;
                return true;
            }
        }
        return false;
    };
    const auto tempoFor = [&](double bpm) { return std::max(32, std::min(255, static_cast<int>(std::lround(bpm * perBeat / 4.0)))); };
    setEffect(0, 0xF, 6);
    setEffect(0, 0xF, tempoFor(m.tempos.empty() || m.tempos[0].tick > 0 ? 120 : m.tempos[0].bpm));
    for (const Tempo& t : m.tempos)
    {
        const long row = rowOf(t.tick);
        if (row > 0 && row < lastRow)
        {
            setEffect(row, 0xF, tempoFor(t.bpm));
        }
    }

    if (failed)
    {
        return 1;   // a sound asked for that can't be had: nothing written
    }
    // Written as an XM: each pattern 64 rows, a note's loudness in the volume column, each instrument its one sample.
    xm::Song song;
    song.name = m.name.empty() ? std::filesystem::path(std::u8string(from.begin(), from.end())).stem().string() : m.name;
    song.channels = channels;
    for (long p = 0; p < patterns; p++)
    {
        song.orders.push_back(static_cast<int>(p));
        song.rows.push_back(64);
        std::vector<xm::Cell> laid(static_cast<size_t>(64 * channels));
        for (size_t i = 0; i < laid.size(); i++)
        {
            const Cell& c = cells[static_cast<size_t>(p * 64 * channels) + i];
            xm::Cell& x = laid[i];
            x.note = c.off && c.period == 0 ? 97 : xm::noteOfPeriod(c.period);
            x.instrument = c.sample;
            x.effect = c.effect;
            x.param = c.param;
            if (c.effect == 0xC)
            {
                x.volume = 0x10 + std::min(64, c.param);
                x.effect = x.param = 0;
            }
            // Each note panned as its channel was in a MOD (as the Amiga's: left, right, right, left), an XM having no
            // pans of its own channels': in the effect column if it is free, or else the volume column. A SoundFont's
            // instruments keep their own.
            const int channel = static_cast<int>(i % static_cast<size_t>(channels));
            const bool left = (channel & 3) == 0 || (channel & 3) == 3;
            if (c.period && c.sample && !instruments[static_cast<size_t>(c.sample - 1)].fromFont)
            {
                if (x.effect == 0 && x.param == 0)
                {
                    x.effect = 8;
                    x.param = left ? 0x40 : 0xC0;
                }
                else if (x.volume == 0)
                {
                    x.volume = left ? 0xC4 : 0xCC;
                }
            }
        }
        song.patterns.push_back(laid);
    }
    for (const Instrument& inst : instruments)
    {
        if (inst.fromFont)
        {
            song.instruments.push_back(inst.made);
            continue;
        }
        xm::Sample x;
        x.name = inst.name;
        for (signed char v : inst.data) x.data.push_back(static_cast<short>(v * 256));
        x.volume = inst.volume;
        x.finetune = xm::finetuneOfMod(inst.finetune);
        x.relative = inst.relative;
        if (inst.fromMod && inst.loopLength > 2)
        {
            x.loopStart = static_cast<size_t>(inst.loopStart);
            x.loopLength = static_cast<size_t>(inst.loopLength);
        }
        else if (!inst.fromMod && inst.loops)
        {
            x.loopLength = x.data.size();
        }
        song.instruments.push_back(x);
    }
    const std::string out = xm::write(song);
    std::ofstream o(std::filesystem::path(std::u8string(to.begin(), to.end())), std::ios::binary);
    if (!o.write(out.data(), static_cast<std::streamsize>(out.size())))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    // Which of the SoundFont's presets each of its instruments is, for an editor to change it again.
    for (size_t i = 0; i < instruments.size(); i++)
    {
        const Instrument& inst = instruments[i];
        if (!inst.fromFont) continue;
        if (inst.fontKey >= 0)
            printf("instrument %zu soundfont %d:%d key %d\n", i + 1, inst.fontBank, inst.fontProgram, inst.fontKey);
        else
            printf("instrument %zu soundfont %d:%d\n", i + 1, inst.fontBank, inst.fontProgram);
    }
    printf("%s: %zu notes, %zu instruments, %d channels, %ld patterns", to.c_str(), notes.size() - static_cast<size_t>(dropped), instruments.size(), channels, patterns);
    if (dropped) printf(", %d notes left out where more played at once than there are channels", dropped);
    if (cut) printf(", cut at 256 patterns");
    printf("\n");
    return 0;
}
