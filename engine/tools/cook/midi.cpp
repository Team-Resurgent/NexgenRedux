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
                    else if (type == 0x03 && m.name.empty() && p + length <= end)
                    {
                        m.name.assign(reinterpret_cast<const char*>(b.data() + p), length);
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
        bool loops = false;
        int volume = 52;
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

    // General MIDI's families, as a few kinds of sound.
    Instrument forProgram(int program)
    {
        const int family = program / 8;
        switch (family)
        {
        case 0: return struck("piano", "triangle 261.6 1.6s vol 0.45 grit 0.02 fade 2.2");
        case 1: return struck("bells", "sine 261.6 1.4s vol 0.45 fade 1.6");
        case 2: return held("organ", 6, 0.8, 0);
        case 3: return struck("guitar", "saw 261.6 1.2s vol 0.35 soft 0.5 fade 2");
        case 4: return struck("bass", "saw 261.6 1.0s vol 0.45 soft 0.6 fade 1.4");
        case 5: case 6: return held("strings", 10, 0.75, 0);
        case 7: return held("brass", 8, 0.9, 0);
        case 8: case 9: return held("reed and pipe", 3, 0.5, 0);
        case 10: return held("lead", 0, 0, 0.5);
        case 11: return held("pad", 4, 0.4, 0);
        default: return held("synth", 0, 0, 0.25);
        }
    }

    // Drums by what is hit, as General MIDI's drum keys are: each its own sample, so that in the drums' channels the
    // sample says which it is. 0 kick, 1 snare, 2 clap, 3 closed hat, 4 open hat, 5 crash, 6 ride, 7 tom and the rest.
    constexpr int kDrums = 8;

    int drumKind(int key)
    {
        switch (key)
        {
        case 35: case 36: return 0;
        case 37: case 38: case 40: return 1;
        case 39: return 2;
        case 42: case 44: return 3;
        case 46: return 4;
        case 49: case 52: case 55: case 57: return 5;
        case 51: case 53: case 59: return 6;
        default: return 7;
        }
    }

    Instrument drum(int kind)
    {
        static const char* const names[kDrums] = { "kick", "snare", "clap", "closed hat", "open hat", "crash", "ride", "tom" };
        static const char* const lines[kDrums] = {
            "sine 160>45 0.3s vol 0.9 fade 1.5",
            "noise 0 0.22s vol 0.7 soft 0.3 grit 0.3 fade 1.8",
            "noise 0 0.16s vol 0.6 soft 0.15 fade 2.2",
            "noise 0 0.07s vol 0.4 fade 2.5",
            "noise 0 0.35s vol 0.35 fade 1.2",
            "noise 0 1.2s vol 0.45 soft 0.05 fade 1",
            "noise 3200 0.6s vol 0.3 fade 1.4",
            "sine 220>110 0.3s vol 0.8 fade 1.5",
        };
        Instrument i = struck(names[kind], lines[kind]);
        i.name = std::string(names[kind]) + " (drums)";
        return i;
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
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--channels" && i + 1 < argc)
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
    if (from.empty() || to.empty())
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
    // A row at the tick nearest it.
    const double ticksPerRow = static_cast<double>(m.division) / perBeat;
    const auto rowOf = [&](unsigned long tick) { return static_cast<long>(std::lround(static_cast<double>(tick) / ticksPerRow)); };

    // Instruments: one for each program played, and one for each kind of drum.
    std::vector<Instrument> instruments;
    std::vector<int> programOf;   // program, or 1000 + drum kind
    const auto instrumentFor = [&](const Note& n) {
        const int key = n.channel == 9 ? 1000 + drumKind(n.key) : n.program;
        for (size_t i = 0; i < programOf.size(); i++)
        {
            if (programOf[i] == key) return static_cast<int>(i) + 1;
        }
        if (instruments.size() >= 31) return 0;
        instruments.push_back(key >= 1000 ? drum(key - 1000) : forProgram(key));
        programOf.push_back(key);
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
        int key;            // the program, or -1 for the drums
        long first = 0;
        int most = 0;       // notes at once
        int from = 0, count = 0;
    };
    std::vector<Group> groups;
    const auto groupOf = [&](const Note& n) {
        const int key = n.channel == 9 ? -1 : n.program;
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
        if (inst.loops && end > start && end < patterns * 64 && at(end, chosen).period == 0 && at(end, chosen).effect == 0)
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

    // Written: the header, the samples' lengths, the orders, the patterns and the samples.
    std::string out;
    std::string title = m.name.empty() ? std::filesystem::path(std::u8string(from.begin(), from.end())).stem().string() : m.name;
    title.resize(20, '\0');
    out += title;
    for (int s = 0; s < 31; s++)
    {
        std::string name(22, '\0');
        int words = 0, volume = 0, loopStart = 0, loopWords = 1;
        if (s < static_cast<int>(instruments.size()))
        {
            const Instrument& inst = instruments[static_cast<size_t>(s)];
            name.replace(0, std::min<size_t>(22, inst.name.size()), inst.name.substr(0, 22));
            words = static_cast<int>(inst.data.size() / 2);
            volume = inst.volume;
            if (inst.loops)
            {
                loopWords = words;
            }
        }
        out += name;
        const unsigned char h[8] = { static_cast<unsigned char>(words >> 8), static_cast<unsigned char>(words), 0, static_cast<unsigned char>(volume),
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
