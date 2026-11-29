// cook music import: a MIDI file made into a ProTracker MOD, to change in a tracker. Its notes are put on rows (four to a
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
        int volume = 52;
        // A MOD's own sample keeps its loop and finetune as they were.
        int loopStart = 0, loopLength = 0, finetune = 0;
        bool fromMod = false;
    };

    constexpr double kTwoPi = 6.283185307179586;
    constexpr double kRate = 8363;   // what a MOD's C-2 plays a sample at

    signed char clip8(double v) { return static_cast<signed char>(std::max(-127.0, std::min(127.0, std::round(v * 127)))); }

    // A held tone: whole waves of 32 samples, so that it is C-2 at period 428 and loops without a click. MIDI's note 60
    // is C-2 then.
    Instrument held(const std::string& name, int harmonics, double bright, double pulse)
    {
        Instrument i;
        i.name = name;
        i.loops = true;
        const int n = 32 * 64;
        for (int k = 0; k < n; k++)
        {
            const double f = (k % 32) / 32.0;
            double v = 0;
            if (pulse > 0)
            {
                v = (f < pulse ? 1 : -1) * 0.6 + std::sin(kTwoPi * f) * 0.4;
            }
            else
            {
                for (int h = 1; h <= harmonics; h++)
                {
                    v += std::sin(kTwoPi * f * h) * std::pow(bright, h - 1) / h;
                }
                v *= 0.7;
            }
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

    // The sounds there are to choose, by name; a program's family is one of the first eleven.
    const char* const kSounds[] = { "piano", "bells", "organ", "guitar", "bass", "strings", "brass", "reed", "lead", "pad", "synth",
                                    "kick", "snare", "clap", "closed hat", "open hat", "crash", "ride", "tom" };
    const char* const kFamilies[] = { "Piano", "Chromatic", "Organ", "Guitar", "Bass", "Strings", "Ensemble", "Brass", "Reed", "Pipe",
                                      "Synth lead", "Synth pad", "Synth effects", "Ethnic", "Percussive", "Sound effects" };

    const char* soundForProgram(int program)
    {
        static const char* const byFamily[16] = { "piano", "bells", "organ", "guitar", "bass", "strings", "strings", "brass", "reed", "reed",
                                                  "lead", "pad", "synth", "synth", "bells", "synth" };
        return byFamily[(program / 8) & 15];
    }

    // Drums by what is hit, as General MIDI's drum keys are.
    const char* soundForDrum(int key)
    {
        switch (key)
        {
        case 35: case 36: return "kick";
        case 37: case 38: case 40: return "snare";
        case 39: return "clap";
        case 42: case 44: return "closed hat";
        case 46: return "open hat";
        case 49: case 52: case 55: case 57: return "crash";
        case 51: case 53: case 59: return "ride";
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

    // Sample n (1 to 31) of a MOD: its bytes, volume, finetune and loop, as they are.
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
        static const char* const lines[] = {
            "triangle 261.6 1.6s vol 0.45 grit 0.02 fade 2.2", "sine 261.6 1.4s vol 0.45 fade 1.6", nullptr, "saw 261.6 1.2s vol 0.35 soft 0.5 fade 2",
            "saw 261.6 1.0s vol 0.45 soft 0.6 fade 1.4", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
            "sine 160>45 0.3s vol 0.9 fade 1.5", "noise 0 0.22s vol 0.7 soft 0.3 grit 0.3 fade 1.8", "noise 0 0.16s vol 0.6 soft 0.15 fade 2.2",
            "noise 0 0.07s vol 0.4 fade 2.5", "noise 0 0.35s vol 0.35 fade 1.2", "noise 0 1.2s vol 0.45 soft 0.05 fade 1",
            "noise 3200 0.6s vol 0.3 fade 1.4", "sine 220>110 0.3s vol 0.8 fade 1.5",
        };
        for (size_t k = 0; k < sizeof(kSounds) / sizeof(kSounds[0]); k++)
        {
            if (choice != kSounds[k]) continue;
            switch (k)
            {
            case 2: out = held("", 6, 0.8, 0); break;
            case 5: out = held("", 10, 0.75, 0); break;
            case 6: out = held("", 8, 0.9, 0); break;
            case 7: out = held("", 3, 0.5, 0); break;
            case 8: out = held("", 0, 0, 0.5); break;
            case 9: out = held("", 4, 0.4, 0); break;
            case 10: out = held("", 0, 0, 0.25); break;
            default: out = struck("", lines[k]); break;
            }
            return true;
        }
        why = "there is no sound called \"" + choice + "\": " + std::string(kSounds[0]);
        for (size_t k = 1; k < sizeof(kSounds) / sizeof(kSounds[0]); k++) why += std::string(", ") + kSounds[k];
        why += ", wav:FILE, line:LINE or mod:FILE:SAMPLE";
        return false;
    }

    // --- The MOD ---

    struct Cell
    {
        int period = 0, sample = 0, effect = 0, param = 0;
    };

    int periodOf(int note)   // 0 is C-0, 24 C-2 (428)
    {
        note = std::max(0, std::min(59, note));
        return static_cast<int>(std::lround(428.0 * std::pow(2.0, -(note - 24) / 12.0)));
    }

    int wrongArgs(const std::string& why)
    {
        fprintf(stderr, "%s\ncook music --help says what can be asked.\n", why.c_str());
        return 2;
    }
}

int musicImport(int argc, char** argv)
{
    std::string from, to;
    int channels = 8, perBeat = 4;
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
    const auto instrumentFor = [&](const Note& n) {
        const int key = n.channel == 9 ? 100000 + n.key : n.channel * 128 + n.program;
        for (size_t i = 0; i < keyOf.size(); i++)
        {
            if (keyOf[i] == key) return static_cast<int>(i) + 1;
        }
        if (instruments.size() >= 31) return 0;
        std::string choice = n.channel == 9 ? soundForDrum(n.key) : soundForProgram(n.program);
        if (n.channel != 9 && !channelSound[n.channel].empty()) choice = channelSound[n.channel];
        for (const auto& d : drumSound)
            if (n.channel == 9 && d.first == n.key) choice = d.second;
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
    const long most = 64L * 64;   // 64 patterns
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
        // MIDI's 60 is C-2, as each sample is made.
        int note = n.channel == 9 ? 24 : n.key - 36;
        note += channelShift[n.channel];
        for (const auto& d : drumShift)
            if (n.channel == 9 && d.first == n.key) note += d.second;
        while (note < 0) note += 12;
        while (note > 59) note -= 12;
        Cell& c = at(start, chosen);
        c.period = periodOf(note);
        c.sample = sample;
        const int volume = std::max(1, std::min(64, n.velocity * 64 / 127));
        const Instrument& inst = instruments[static_cast<size_t>(sample - 1)];
        if (volume < inst.volume) { c.effect = 0xC; c.param = volume; }
        busyUntil[static_cast<size_t>(chosen)] = end;
        // Let go where it ends, unless another note begins there: a held one is cut, as a key is let go.
        const bool holds = inst.loops || (inst.fromMod && inst.loopLength > 2);
        if (holds && end > start && end < patterns * 64 && at(end, chosen).period == 0 && at(end, chosen).effect == 0)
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
    // Written: the header, the samples' lengths, the orders, the patterns and the samples.
    std::string out;
    std::string title = m.name.empty() ? std::filesystem::path(std::u8string(from.begin(), from.end())).stem().string() : m.name;
    title.resize(20, '\0');
    out += title;
    for (int s = 0; s < 31; s++)
    {
        std::string name(22, '\0');
        int words = 0, volume = 0, loopStart = 0, loopWords = 1, finetune = 0;
        if (s < static_cast<int>(instruments.size()))
        {
            const Instrument& inst = instruments[static_cast<size_t>(s)];
            name.replace(0, std::min<size_t>(22, inst.name.size()), inst.name.substr(0, 22));
            words = static_cast<int>(inst.data.size() / 2);
            volume = inst.volume;
            finetune = inst.finetune;
            if (inst.fromMod)
            {
                loopStart = inst.loopStart / 2;
                loopWords = std::max(1, inst.loopLength / 2);
            }
            else if (inst.loops)
            {
                loopWords = words;
            }
        }
        out += name;
        const unsigned char h[8] = { static_cast<unsigned char>(words >> 8), static_cast<unsigned char>(words), static_cast<unsigned char>(finetune), static_cast<unsigned char>(volume),
                                     static_cast<unsigned char>(loopStart >> 8), static_cast<unsigned char>(loopStart), static_cast<unsigned char>(loopWords >> 8), static_cast<unsigned char>(loopWords) };
        out.append(reinterpret_cast<const char*>(h), 8);
    }
    out += static_cast<char>(patterns);
    out += static_cast<char>(127);
    for (int o = 0; o < 128; o++)
    {
        out += static_cast<char>(o < patterns ? o : 0);
    }
    char tag[8];
    if (channels == 4) snprintf(tag, sizeof(tag), "M.K.");
    else if (channels < 10) snprintf(tag, sizeof(tag), "%dCHN", channels);
    else snprintf(tag, sizeof(tag), "%dCH", channels);
    out.append(tag, 4);
    for (const Cell& c : cells)
    {
        const unsigned char b[4] = { static_cast<unsigned char>((c.sample & 0xF0) | ((c.period >> 8) & 0x0F)), static_cast<unsigned char>(c.period & 0xFF),
                                     static_cast<unsigned char>(((c.sample & 0x0F) << 4) | (c.effect & 0x0F)), static_cast<unsigned char>(c.param) };
        out.append(reinterpret_cast<const char*>(b), 4);
    }
    for (const Instrument& inst : instruments)
    {
        out.append(reinterpret_cast<const char*>(inst.data.data()), inst.data.size() & ~static_cast<size_t>(1));
    }
    std::ofstream o(std::filesystem::path(std::u8string(to.begin(), to.end())), std::ios::binary);
    if (!o.write(out.data(), static_cast<std::streamsize>(out.size())))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    printf("%s: %zu notes, %zu instruments, %d channels, %ld patterns", to.c_str(), notes.size() - static_cast<size_t>(dropped), instruments.size(), channels, patterns);
    if (dropped) printf(", %d notes left out where more played at once than there are channels", dropped);
    if (cut) printf(", cut at 64 patterns");
    printf("\n");
    return 0;
}
