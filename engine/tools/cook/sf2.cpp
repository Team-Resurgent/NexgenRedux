// SoundFont 2 read: its RIFF chunks (the samples, then the presets' and instruments' bags of generators and the sample
// headers), each preset's zones worked out as a key finds them, and made into XM instruments.
#include "sf2.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace sf2
{
    namespace
    {
        using Bytes = std::vector<unsigned char>;

        unsigned le16(const unsigned char* p) { return p[0] | p[1] << 8; }
        unsigned le32(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<unsigned>(p[3]) << 24; }

        std::string text(const unsigned char* p, size_t size)
        {
            std::string s(reinterpret_cast<const char*>(p), size);
            s = s.substr(0, s.find('\0'));
            for (char& c : s) c = static_cast<unsigned char>(c) < 32 ? ' ' : c;
            while (!s.empty() && s.back() == ' ') s.pop_back();
            return s;
        }

        struct Chunk
        {
            const unsigned char* at = nullptr;
            size_t size = 0;
        };

        // The chunks of a LIST, by their names.
        void chunks(const unsigned char* at, size_t size, std::vector<std::pair<std::string, Chunk>>& out)
        {
            size_t k = 0;
            while (k + 8 <= size)
            {
                const std::string id(reinterpret_cast<const char*>(at + k), 4);
                const size_t length = le32(at + k + 4);
                if (k + 8 + length > size) break;
                if (id == "LIST" && length >= 4) chunks(at + k + 12, length - 4, out);
                else out.push_back({ id, { at + k + 8, length } });
                k += 8 + length + (length & 1);
            }
        }

        struct Gen
        {
            unsigned op;
            int amount;          // as a signed number
            int low, high;       // as a range
        };

        // A bag's generators, one zone's.
        std::vector<Gen> gens(const Chunk& bags, const Chunk& g, unsigned bag)
        {
            std::vector<Gen> out;
            if ((bag + 1) * 4 + 4 > bags.size) return out;
            const unsigned from = le16(bags.at + bag * 4), to = le16(bags.at + (bag + 1) * 4);
            for (unsigned k = from; k < to && (k + 1) * 4 <= g.size; k++)
            {
                const unsigned char* p = g.at + k * 4;
                out.push_back({ le16(p), static_cast<short>(le16(p + 2)), p[2], p[3] });
            }
            return out;
        }

        // A zone's values from its generators, over those it had.
        void apply(Zone& z, const std::vector<Gen>& list, bool adding)
        {
            for (const Gen& g : list)
            {
                const int a = g.amount;
                switch (g.op)
                {
                case 43: z.keyLow = std::max(z.keyLow, g.low); z.keyHigh = std::min(z.keyHigh, g.high); break;
                case 44: z.velocityLow = std::max(z.velocityLow, g.low); z.velocityHigh = std::min(z.velocityHigh, g.high); break;
                case 51: z.coarse = adding ? z.coarse + a : a; break;
                case 52: z.fine = adding ? z.fine + a : a; break;
                case 48: z.attenuation = adding ? z.attenuation + a : a; break;
                case 17: z.pan = adding ? z.pan + a : a; break;
                case 34: z.attack = adding ? z.attack + a : a; break;
                case 35: z.hold = adding ? z.hold + a : a; break;
                case 36: z.decay = adding ? z.decay + a : a; break;
                case 37: z.sustain = adding ? z.sustain + a : a; break;
                case 38: z.release = adding ? z.release + a : a; break;
                default: break;
                }
                if (adding) continue;
                switch (g.op)
                {
                case 0: z.start += a; break;
                case 4: z.start += a * 32768; break;
                case 1: z.end += a; break;
                case 12: z.end += a * 32768; break;
                case 2: z.loopStart += a; break;
                case 45: z.loopStart += a * 32768; break;
                case 3: z.loopEnd += a; break;
                case 50: z.loopEnd += a * 32768; break;
                case 54: z.modes = a & 3; break;
                case 58: z.rootKey = a; break;
                case 53: z.sample = static_cast<int>(static_cast<unsigned>(a) & 0xFFFF); break;
                default: break;
                }
            }
        }

        bool has(const std::vector<Gen>& list, unsigned op)
        {
            return std::any_of(list.begin(), list.end(), [&](const Gen& g) { return g.op == op; });
        }

        // A zone's sample, as XM's: its data, its loop, tuned so that XM's note `playedAs` sounds as MIDI's `key`.
        xm::Sample sampleOf(const Font& font, const Zone& z, int key, int playedAs)
        {
            xm::Sample out;
            if (z.sample < 0 || static_cast<size_t>(z.sample) >= font.samples.size()) return out;
            const SampleHeader& h = font.samples[static_cast<size_t>(z.sample)];
            const long from = std::max(0L, static_cast<long>(h.start) + z.start), to = std::min(static_cast<long>(font.data.size()), static_cast<long>(h.end) + z.end);
            if (to <= from) return out;
            out.name = h.name.substr(0, 22);
            out.data.assign(font.data.begin() + from, font.data.begin() + to);
            const long loopStart = static_cast<long>(h.loopStart) + z.loopStart - from, loopEnd = static_cast<long>(h.loopEnd) + z.loopEnd - from;
            if ((z.modes & 1) && loopStart >= 0 && loopEnd > loopStart + 1 && loopEnd <= to - from)
            {
                out.loopStart = static_cast<size_t>(loopStart);
                out.loopLength = static_cast<size_t>(loopEnd - loopStart);
                out.data.resize(static_cast<size_t>(loopEnd));   // nothing past the loop is heard
            }
            const int root = z.rootKey >= 0 ? z.rootKey : h.originalPitch;
            const double semitones = 12 * log2(std::max(1u, h.rate) / 8363.0) + (key - root) - (playedAs - 49) + z.coarse + (z.fine + h.correction) / 100.0;
            out.relative = static_cast<int>(floor(semitones));
            out.finetune = static_cast<int>(lround((semitones - out.relative) * 128));
            if (out.finetune > 127)
            {
                out.relative++;
                out.finetune -= 128;
            }
            out.relative = std::max(-96, std::min(95, out.relative));
            out.volume = std::max(0, std::min(64, static_cast<int>(lround(64 * pow(10.0, -std::max(0, z.attenuation) / 200.0)))));
            out.pan = std::max(0, std::min(255, 128 + z.pan * 127 / 500));
            return out;
        }

        double seconds(int timecents) { return timecents <= -12000 ? 0 : pow(2.0, timecents / 1200.0); }

        // A zone's volume envelope, as XM's: attack, hold and decay to the sustain, held there while the key is; its
        // release as fading.
        void envelope(const Zone& z, double tickMs, xm::Instrument& out)
        {
            const auto ticks = [&](double s) { return static_cast<int>(lround(s * 1000 / tickMs)); };
            const int sustain = std::max(0, std::min(64, static_cast<int>(lround(64 * pow(10.0, -std::max(0, std::min(1440, z.sustain)) / 200.0)))));
            int t = 0;
            const int attack = ticks(seconds(z.attack)), hold = ticks(seconds(z.hold)), decay = ticks(seconds(z.decay));
            out.volume.push_back({ 0, attack > 0 ? 0 : 64 });
            if (attack > 0) out.volume.push_back({ t += attack, 64 });
            if (hold > 0) out.volume.push_back({ t += hold, 64 });
            if (sustain < 64) out.volume.push_back({ t += std::max(1, decay), sustain });
            out.sustain = static_cast<int>(out.volume.size()) - 1;
            const int release = std::max(1, ticks(seconds(z.release)));
            out.fadeout = std::max(1, std::min(0xFFF, 32768 / release));
        }
    }

    bool read(const std::string& path, Font& font, std::string& why)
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
        if (b.size() < 12 || memcmp(b.data(), "RIFF", 4) || memcmp(b.data() + 8, "sfbk", 4))
        {
            why = path + " isn't a SoundFont (.sf2)";
            return false;
        }
        std::vector<std::pair<std::string, Chunk>> all;
        chunks(b.data() + 12, b.size() - 12, all);
        const auto get = [&](const char* id) {
            for (const auto& c : all)
                if (c.first == id) return c.second;
            return Chunk{};
        };
        const Chunk smpl = get("smpl"), phdr = get("phdr"), pbag = get("pbag"), pgen = get("pgen"), inst = get("inst"), ibag = get("ibag"),
                    igen = get("igen"), shdr = get("shdr");
        if (!smpl.at || !phdr.at || !inst.at || !shdr.at)
        {
            why = path + " is a SoundFont without its samples or presets";
            return false;
        }
        font.data.resize(smpl.size / 2);
        for (size_t k = 0; k < font.data.size(); k++) font.data[k] = static_cast<short>(le16(smpl.at + k * 2));
        for (size_t k = 0; k + 1 < shdr.size / 46; k++)   // the last, "EOS", isn't one
        {
            const unsigned char* p = shdr.at + k * 46;
            SampleHeader h;
            h.name = text(p, 20);
            h.start = le32(p + 20);
            h.end = le32(p + 24);
            h.loopStart = le32(p + 28);
            h.loopEnd = le32(p + 32);
            h.rate = le32(p + 36);
            h.originalPitch = p[40] > 127 ? 60 : p[40];
            h.correction = static_cast<signed char>(p[41]);
            font.samples.push_back(h);
        }
        // The instruments' zones: each over the instrument's own first zone, if that has no sample (its global one).
        std::vector<std::vector<Zone>> instruments;
        const size_t instCount = inst.size / 22;
        for (size_t i = 0; i + 1 < instCount; i++)
        {
            const unsigned from = le16(inst.at + i * 22 + 20), to = le16(inst.at + (i + 1) * 22 + 20);
            std::vector<Zone> zones;
            Zone global;
            for (unsigned bag = from; bag < to; bag++)
            {
                const std::vector<Gen> list = gens(ibag, igen, bag);
                if (!has(list, 53))
                {
                    if (bag == from) apply(global, list, false);
                    continue;
                }
                Zone z = global;
                apply(z, list, false);
                zones.push_back(z);
            }
            instruments.push_back(zones);
        }
        // The presets: each zone of each instrument they use, within the preset zone's keys and loudness, the preset's
        // tunings and envelope added to the instrument's.
        const size_t presetCount = phdr.size / 38;
        for (size_t i = 0; i + 1 < presetCount; i++)
        {
            const unsigned char* p = phdr.at + i * 38;
            Preset preset;
            preset.name = text(p, 20);
            preset.program = static_cast<int>(le16(p + 20));
            preset.bank = static_cast<int>(le16(p + 22));
            const unsigned from = le16(p + 24), to = le16(phdr.at + (i + 1) * 38 + 24);
            std::vector<Gen> global;
            for (unsigned bag = from; bag < to; bag++)
            {
                std::vector<Gen> list = gens(pbag, pgen, bag);
                if (!has(list, 41))
                {
                    if (bag == from) global = list;
                    continue;
                }
                std::vector<Gen> all_ = global;
                all_.insert(all_.end(), list.begin(), list.end());
                int which = -1;
                for (const Gen& g : list)
                    if (g.op == 41) which = static_cast<int>(static_cast<unsigned>(g.amount) & 0xFFFF);
                if (which < 0 || static_cast<size_t>(which) >= instruments.size()) continue;
                for (Zone z : instruments[static_cast<size_t>(which)])
                {
                    apply(z, all_, true);
                    if (z.keyLow <= z.keyHigh && z.velocityLow <= z.velocityHigh) preset.zones.push_back(z);
                }
            }
            font.presets.push_back(preset);
        }
        if (font.presets.empty())
        {
            why = path + " has no presets";
            return false;
        }
        return true;
    }

    const Preset* find(const Font& font, int bank, int program)
    {
        for (const Preset& p : font.presets)
            if (p.bank == bank && p.program == program) return &p;
        for (const Preset& p : font.presets)
            if (p.bank == (bank == 128 ? 128 : 0) && (bank == 128 || p.program == program)) return &p;
        return font.presets.empty() ? nullptr : &font.presets[0];
    }

    namespace
    {
        // The zone a key plays at a loudness of 100, or nearest it: -1 if the preset has none.
        int zoneFor(const Preset& preset, int key)
        {
            int best = -1, distance = 1 << 30;
            for (size_t k = 0; k < preset.zones.size(); k++)
            {
                const Zone& z = preset.zones[k];
                const int off = key < z.keyLow ? z.keyLow - key : key > z.keyHigh ? key - z.keyHigh : 0;
                const int loud = 100 < z.velocityLow ? z.velocityLow - 100 : 100 > z.velocityHigh ? 100 - z.velocityHigh : 0;
                const int d = off * 1000 + loud;
                if (d < distance)
                {
                    distance = d;
                    best = static_cast<int>(k);
                }
            }
            return best;
        }
    }

    bool instrument(const Font& font, const Preset& preset, double tickMs, xm::Instrument& out)
    {
        out = xm::Instrument();
        out.name = preset.name.substr(0, 22);
        // Each key's zone; then 16 of them at most, those playing most keys, the rest's keys played by the kept one
        // whose keys are nearest.
        int zoneOf[96];
        std::vector<int> used;
        for (int k = 0; k < 96; k++)
        {
            zoneOf[k] = zoneFor(preset, k + 12);
            if (zoneOf[k] >= 0 && std::find(used.begin(), used.end(), zoneOf[k]) == used.end()) used.push_back(zoneOf[k]);
        }
        if (used.empty()) return false;
        if (used.size() > 16)
        {
            std::stable_sort(used.begin(), used.end(), [&](int a, int b) { return std::count(zoneOf, zoneOf + 96, a) > std::count(zoneOf, zoneOf + 96, b); });
            used.resize(16);
        }
        for (int k = 0; k < 96; k++)
        {
            auto it = std::find(used.begin(), used.end(), zoneOf[k]);
            if (it == used.end())
            {
                int best = 0, distance = 1 << 30;
                for (size_t u = 0; u < used.size(); u++)
                {
                    const Zone& z = preset.zones[static_cast<size_t>(used[u])];
                    const int d = std::min(abs(k + 12 - z.keyLow), abs(k + 12 - z.keyHigh));
                    if (d < distance)
                    {
                        distance = d;
                        best = static_cast<int>(u);
                    }
                }
                out.map[k] = static_cast<unsigned char>(best);
            }
            else
            {
                out.map[k] = static_cast<unsigned char>(it - used.begin());
            }
        }
        // Each played at its keys' notes: XM's note for MIDI's key k is k - 11.
        for (int u : used)
        {
            const Zone& z = preset.zones[static_cast<size_t>(u)];
            out.samples.push_back(sampleOf(font, z, 60, 49));
        }
        envelope(preset.zones[static_cast<size_t>(zoneOf[48] >= 0 ? zoneOf[48] : used[0])], tickMs, out);
        return true;
    }

    bool key(const Font& font, const Preset& preset, int key, double tickMs, xm::Instrument& out)
    {
        out = xm::Instrument();
        const int z = zoneFor(preset, key);
        if (z < 0) return false;
        out.name = preset.name.substr(0, 22);
        out.samples.push_back(sampleOf(font, preset.zones[static_cast<size_t>(z)], key, 49));
        if (out.samples[0].data.empty()) return false;
        envelope(preset.zones[static_cast<size_t>(z)], tickMs, out);
        return true;
    }
}
