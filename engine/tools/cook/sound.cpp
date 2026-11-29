// cook sound: a sound made from a line that says how it goes, written as a WAV the engine plays. The same line made by
// a game's script, with Sfx::sound in shared/sfx.as, is the same sound: the two make it the same way, so change both
// together.
//
// A line is words in any order:
//     square, sine, triangle, saw or noise   the wave (square if not said)
//     440        a pitch, in hertz            260>720   sliding from one to another      988,1319   notes in turn
//     0.18s      how long, all of it          vol 0.3   how loud                          grit 0.5   noise mixed in
//     soft 0.5   duller, 0 to 1               attack 0.01   seconds to come in            fade 2   how it dies away
//     vibrato 0.05 12   a wobble: how much, how fast     duty 0.25   a square's width     seed 7   another noise
// Noise at a pitch changes that often; at 0 it is white.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    const char kSoundHelp[] =
        "Makes a sound from a line that says how it goes, as a WAV the engine plays.\n"
        "\n"
        "  cook sound \"<line>\" <out.wav>\n"
        "  cook sound --preset <name> <out.wav>         one of the sounds every game has in shared/sfx.as\n"
        "  cook sound --list                            those, each with its line\n"
        "\n"
        "A line is words in any order:\n"
        "  square, sine, triangle, saw, noise    the wave (square if not said)\n"
        "  440 | 260>720 | 988,1319              a pitch in hertz, one sliding to another, or notes in turn;\n"
        "  A4 | C4>C5 | G4,E4,C4                 or by the notes' names, C4 middle C, with # or b: F#3, Bb2\n"
        "  0.18s                                 how long\n"
        "  vol V        how loud (0.4)            grit G       noise mixed in, 0 to 1\n"
        "  soft S       duller, 0 to 1            attack A     seconds to come in (0.004)\n"
        "  fade F       how it dies away: 0 not at all, 1 evenly, 2 quickly at first (2)\n"
        "  vibrato D R  a wobble, D of the pitch R times a second     duty D   a square's width (0.5)\n"
        "  seed N       other noise\n"
        "Noise at a pitch changes that often; noise 0 is white. A script makes the same sound with\n"
        "Sfx::sound(\"<line>\"), from shared/sfx.as.\n"
        "\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    const unsigned kRate = 48000;
    const float kGain = 2;   // as Sfx::Gain

    struct Preset
    {
        const char* name;
        const char* line;
    };
    // As shared/sfx.as has them.
    const Preset kPresets[] = {
        { "coin", "square 988,1319 0.12s vol 0.3 fade 0.5" },
        { "jump", "square 260>720 0.18s vol 0.3" },
        { "hurt", "square 420>70 0.35s vol 0.4 grit 0.5 soft 0.5" },
        { "thud", "noise 0 0.18s vol 0.6 soft 0.92" },
        { "crunch", "noise 0 0.07s vol 0.25 soft 0.65" },
        { "step", "triangle 180>120 0.04s vol 0.25" },
        { "win", "square 523,659,784,1047,784,1047 0.54s vol 0.3 fade 0.5" },
        { "lose", "square 392,330,262,196 0.56s vol 0.3 fade 0.5" },
        { "blip", "sine 880 0.04s vol 0.3" },
        { "select", "square 660>990 0.09s vol 0.25" },
        { "open", "sine 659,880,1319 0.24s vol 0.4 fade 0.5" },
        { "pop", "sine 300>900 0.08s vol 0.4" },
        { "laser", "saw 1400>180 0.22s vol 0.3 soft 0.3" },
        { "explosion", "noise 0 0.7s vol 0.6 soft 0.85 fade 1.5" },
        { "powerup", "square 300>1200 0.4s vol 0.3 duty 0.25 vibrato 0.05 16 fade 1" },
    };

    struct Sound
    {
        int wave = 0;   // 0 square, 1 sine, 2 triangle, 3 saw, 4 noise
        std::vector<float> notes = { 440 };
        bool slide = false;   // notes[0] to notes[1]
        float seconds = 0.2f, volume = 0.4f, grit = 0, soft = 0, attack = 0.004f, fade = 2, depth = 0, rate = 0, duty = 0.5f;
        unsigned seed = 1234567;
    };

    // The parts of a text between one character.
    std::vector<std::string> split(const std::string& text, char by)
    {
        std::vector<std::string> parts;
        size_t from = 0;
        while (from <= text.size())
        {
            size_t to = text.find(by, from);
            if (to == std::string::npos)
            {
                to = text.size();
            }
            if (by != ' ' || to > from)
            {
                parts.push_back(text.substr(from, to - from));
            }
            from = to + 1;
        }
        return parts;
    }

    // A pitch: hertz, or a note's name, C4 middle C, A4 440, with # or b: C#3, Bb2.
    bool pitchOf(const std::string& text, float& to)
    {
        if (text.size() >= 2 && text[0] >= 'A' && text[0] <= 'G')
        {
            static const int steps[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G, from C
            int semitone = steps[text[0] - 'A'];
            size_t at = 1;
            if (text[at] == '#') { semitone++; at++; }
            else if (text[at] == 'b') { semitone--; at++; }
            char* end = nullptr;
            const long octave = strtol(text.c_str() + at, &end, 10);
            if (end == text.c_str() + at || *end || octave < 0 || octave > 9)
            {
                return false;
            }
            const int midi = static_cast<int>(octave + 1) * 12 + semitone;
            to = 440.0f * powf(2.0f, static_cast<float>(midi - 69) / 12.0f);
            return true;
        }
        char* end = nullptr;
        to = strtof(text.c_str(), &end);
        return !text.empty() && end && *end == 0;
    }

    bool number(const std::string& text, float& to)
    {
        char* end = nullptr;
        to = strtof(text.c_str(), &end);
        return !text.empty() && end && *end == 0;
    }

    // What the line says, or why it can't be read.
    std::string parse(const std::string& line, Sound& s)
    {
        const std::vector<std::string> words = split(line, ' ');
        static const char* const kWaves[] = { "square", "sine", "triangle", "saw", "noise" };
        for (size_t i = 0; i < words.size(); i++)
        {
            const std::string& w = words[i];
            bool wave = false;
            for (int k = 0; k < 5; k++)
            {
                if (w == kWaves[k])
                {
                    s.wave = k;
                    wave = true;
                }
            }
            if (wave)
            {
                continue;
            }
            const auto value = [&](float& to) -> bool { return i + 1 < words.size() && number(words[++i], to); };
            if (w == "vol" || w == "grit" || w == "soft" || w == "attack" || w == "fade" || w == "duty" || w == "seed")
            {
                float v = 0;
                if (!value(v))
                {
                    return "\"" + w + "\" wants a number after it";
                }
                if (w == "vol") s.volume = v;
                else if (w == "grit") s.grit = v;
                else if (w == "soft") s.soft = v;
                else if (w == "attack") s.attack = v;
                else if (w == "fade") s.fade = v;
                else if (w == "duty") s.duty = v;
                else s.seed = static_cast<unsigned>(v);
                continue;
            }
            if (w == "vibrato")
            {
                if (!value(s.depth) || !value(s.rate))
                {
                    return "\"vibrato\" wants how much and how fast";
                }
                continue;
            }
            if (w.size() > 1 && w.back() == 's')
            {
                if (!number(w.substr(0, w.size() - 1), s.seconds) || s.seconds <= 0)
                {
                    return "\"" + w + "\" isn't a length";
                }
                continue;
            }
            // A pitch: 440, 260>720 or 988,1319.
            const bool slide = w.find('>') != std::string::npos;
            std::vector<float> notes;
            for (const std::string& part : split(w, slide ? '>' : ','))
            {
                float hz = 0;
                if (!pitchOf(part, hz) || hz < 0)
                {
                    return "\"" + w + "\" isn't a word a sound has";
                }
                notes.push_back(hz);
            }
            if (notes.empty() || (slide && notes.size() != 2))
            {
                return "\"" + w + "\" isn't a pitch";
            }
            s.notes = notes;
            s.slide = slide;
        }
        if (s.seconds > 30)
        {
            return "30 seconds at most";
        }
        return "";
    }

    // The samples, -1 to 1: as Sfx::sound makes them.
    std::vector<float> make(const Sound& s)
    {
        const unsigned frames = static_cast<unsigned>(s.seconds * kRate);
        std::vector<float> out(frames);
        const unsigned count = s.slide ? 1 : static_cast<unsigned>(s.notes.size());
        const unsigned per = frames / count > 0 ? frames / count : 1;
        unsigned seed = s.seed;
        const auto noise = [&]() {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<float>(seed >> 8) / 8388608.0f - 1;
        };
        const float low = 1 - fminf(fmaxf(s.soft, 0), 0.99f);
        const float attack = fmaxf(s.attack * kRate, 1);
        float phase = 0, smooth = 0, held = 0;
        for (unsigned i = 0; i < frames; i++)
        {
            const unsigned note = i / per < count ? i / per : count - 1;
            const float t = static_cast<float>(i) / frames;
            const float into = static_cast<float>(i - note * per) / per;
            float pitch = s.slide ? s.notes[0] + (s.notes[1] - s.notes[0]) * t : s.notes[note];
            if (s.depth > 0)
            {
                pitch *= 1 + s.depth * sinf(6.2831853f * s.rate * static_cast<float>(i) / kRate);
            }
            const float was = phase;
            phase += pitch / kRate;
            const float f = phase - floorf(phase);
            float v;
            switch (s.wave)
            {
            case 0: v = f < s.duty ? 1.0f : -1.0f; break;
            case 1: v = sinf(f * 6.2831853f); break;
            case 2: v = 1 - 4 * fabsf(f - 0.5f); break;
            case 3: v = 2 * f - 1; break;
            default:
                if (pitch <= 0 || floorf(phase * 2) != floorf(was * 2) || i == 0)
                {
                    held = noise();
                }
                v = held;
                break;
            }
            if (s.grit > 0)
            {
                v = v * (1 - s.grit) + noise() * s.grit;
            }
            smooth += (v - smooth) * low;
            const float level = fminf(1.0f, static_cast<float>(i - note * per) / attack) * powf(fmaxf(1 - into, 0), s.fade);
            out[i] = fminf(fmaxf(smooth * level * s.volume * kGain, -1), 1);
        }
        return out;
    }

    void put(std::string& b, unsigned v, int bytes)
    {
        for (int k = 0; k < bytes; k++)
        {
            b += static_cast<char>((v >> (8 * k)) & 0xff);
        }
    }

    bool writeWav(const std::filesystem::path& path, const std::vector<float>& samples)
    {
        std::string b = "RIFF";
        const unsigned data = static_cast<unsigned>(samples.size() * 2);
        put(b, 36 + data, 4);
        b += "WAVEfmt ";
        put(b, 16, 4);
        put(b, 1, 2);   // PCM
        put(b, 1, 2);   // one channel
        put(b, kRate, 4);
        put(b, kRate * 2, 4);
        put(b, 2, 2);
        put(b, 16, 2);
        b += "data";
        put(b, data, 4);
        for (float v : samples)
        {
            put(b, static_cast<unsigned>(static_cast<int>(lrintf(v * 32767)) & 0xffff), 2);
        }
        std::ofstream out(path, std::ios::binary);
        return out.write(b.data(), static_cast<std::streamsize>(b.size())) && out.flush();
    }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook sound --help says what can be asked.\n", why.c_str());
        return 2;
    }
}

// A sound's line made into samples at 48000 a second, for the rest of cook (music import's instruments). False, and
// why, if the line can't be read.
bool makeSoundLine(const std::string& line, std::vector<float>& out, std::string& why)
{
    Sound s;
    why = parse(line, s);
    if (!why.empty())
    {
        return false;
    }
    out = make(s);
    return true;
}

int cookSound(int argc, char** argv)
{
    std::string line, to;
    bool haveLine = false;
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "-h" || a == "--help")
        {
            fputs(kSoundHelp, stdout);
            return 0;
        }
        if (a == "--list")
        {
            for (const Preset& p : kPresets)
            {
                printf("%-10s %s\n", p.name, p.line);
            }
            return 0;
        }
        if (a == "--preset")
        {
            if (i + 1 >= argc)
            {
                return wrong("--preset wants a name");
            }
            const std::string name = argv[++i];
            for (const Preset& p : kPresets)
            {
                if (name == p.name)
                {
                    line = p.line;
                    haveLine = true;
                }
            }
            if (!haveLine)
            {
                return wrong("there is no sound called " + name + ": cook sound --list says which there are");
            }
        }
        else if (!haveLine)
        {
            line = a;
            haveLine = true;
        }
        else if (to.empty())
        {
            to = a;
        }
        else
        {
            return wrong("\"" + a + "\" is one too many");
        }
    }
    if (!haveLine || to.empty())
    {
        return wrong("say how the sound goes, and the WAV to write");
    }
    Sound s;
    if (const std::string why = parse(line, s); !why.empty())
    {
        return wrong(why);
    }
    const std::vector<float> samples = make(s);
    if (!writeWav(std::filesystem::path(std::u8string(to.begin(), to.end())), samples))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    printf("%s: %.2f seconds\n", to.c_str(), static_cast<double>(samples.size()) / kRate);
    return 0;
}
