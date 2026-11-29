// Sounds made by script, so that a game has them before it has any of its own: #include "shared:sfx.as", then
// Sfx::coin().play(), and so on. Each is made the first time it is asked for, and kept. Make others from a line that
// says how they go, Sfx::sound("saw 1400>180 0.22s vol 0.3"), as Nexgen Cook's Sounds window shows them. Swap any for
// a recording when there is one: Assets::sound("shared:sound/coin.wav").
//
// A line is words in any order:
//     square, sine, triangle, saw or noise   the wave (square if not said)
//     440        a pitch, in hertz            260>720   sliding from one to another      988,1319   notes in turn
//     A4, C4>C5, G4,E4,C4    the same by the notes' names: C4 middle C, with # or b, F#3, Bb2
//     0.18s      how long, all of it          vol 0.3   how loud                          grit 0.5   noise mixed in
//     soft 0.5   duller, 0 to 1               attack 0.01   seconds to come in            fade 2   how it dies away
//     vibrato 0.05 12   a wobble: how much, how fast     duty 0.25   a square's width     seed 7   another noise
// Noise at a pitch changes that often; at 0 it is white. cook sound makes the same sound as a WAV.

namespace Sfx
{
    const uint Rate = 48000;
    const float Gain = 2;   // all of them, louder or softer

    // The sound a line says. Null, and the reason in the log, if it can't be read.
    Samples@ sound(const string &in line)
    {
        int wave = 0;
        array<float> notes = { 440 };
        bool slide = false;
        float seconds = 0.2f, volume = 0.4f, grit = 0, soft = 0, attack = 0.004f, fade = 2, depth = 0, rate = 0, duty = 0.5f;
        uint seed = 1234567;

        array<string> words;
        array<string>@ split = line.split(" ");
        for (uint i = 0; i < split.length(); i++)
            if (split[i].length() > 0)
                words.insertLast(split[i]);
        const array<string> waves = { "square", "sine", "triangle", "saw", "noise" };
        for (uint i = 0; i < words.length(); i++)
        {
            string w = words[i];
            int known = waves.find(w);
            if (known >= 0)
            {
                wave = known;
                continue;
            }
            if (w == "vol" || w == "grit" || w == "soft" || w == "attack" || w == "fade" || w == "duty" || w == "seed" || w == "vibrato")
            {
                float v = 0;
                if (i + 1 >= words.length() || !number(words[++i], v))
                    return wrong(line, "\"" + w + "\" wants a number after it");
                if (w == "vol") volume = v;
                else if (w == "grit") grit = v;
                else if (w == "soft") soft = v;
                else if (w == "attack") attack = v;
                else if (w == "fade") fade = v;
                else if (w == "duty") duty = v;
                else if (w == "seed") seed = uint(v);
                else
                {
                    depth = v;
                    if (i + 1 >= words.length() || !number(words[++i], rate))
                        return wrong(line, "\"vibrato\" wants how much and how fast");
                }
                continue;
            }
            if (w.length() > 1 && w.substr(w.length() - 1) == "s")
            {
                if (!number(w.substr(0, w.length() - 1), seconds) || seconds <= 0)
                    return wrong(line, "\"" + w + "\" isn't a length");
                continue;
            }
            // A pitch: 440, 260>720 or 988,1319.
            slide = w.findFirst(">") >= 0;
            array<string>@ parts = w.split(slide ? ">" : ",");
            notes.resize(0);
            for (uint p = 0; p < parts.length(); p++)
            {
                float hz = 0;
                if (!pitchOf(parts[p], hz) || hz < 0)
                    return wrong(line, "\"" + w + "\" isn't a word a sound has");
                notes.insertLast(hz);
            }
            if (notes.length() == 0 || (slide && notes.length() != 2))
                return wrong(line, "\"" + w + "\" isn't a pitch");
        }
        if (seconds > 30)
            return wrong(line, "30 seconds at most");

        // Made as cook sound makes it.
        uint frames = uint(seconds * Rate);
        Samples@ s = Samples(frames);
        uint count = slide ? 1 : notes.length();
        uint per = frames / count > 0 ? frames / count : 1;
        float low = 1 - min(max(soft, 0.0f), 0.99f);
        float attackFrames = max(attack * Rate, 1.0f);
        float phase = 0, smooth = 0, held = 0;
        state = seed;
        for (uint i = 0; i < frames; i++)
        {
            uint note = i / per < count ? i / per : count - 1;
            float t = float(i) / frames;
            float into = float(i - note * per) / per;
            float pitch = slide ? notes[0] + (notes[1] - notes[0]) * t : notes[note];
            if (depth > 0)
                pitch *= 1 + depth * sin(6.2831853f * rate * float(i) / Rate);
            float was = phase;
            phase += pitch / Rate;
            float f = phase - floor(phase), v;
            if (wave == 0) v = f < duty ? 1.0f : -1.0f;
            else if (wave == 1) v = sin(f * 6.2831853f);
            else if (wave == 2) v = 1 - 4 * abs(f - 0.5f);
            else if (wave == 3) v = 2 * f - 1;
            else
            {
                if (pitch <= 0 || floor(phase * 2) != floor(was * 2) || i == 0)
                    held = noise();
                v = held;
            }
            if (grit > 0)
                v = v * (1 - grit) + noise() * grit;
            smooth += (v - smooth) * low;
            float level = min(1.0f, float(i - note * per) / attackFrames) * pow(max(1 - into, 0.0f), fade);
            s.set(i, clamp(smooth * level * volume * Gain, -1, 1));
        }
        return s;
    }

    // -1 to 1, the same each run of the same seed.
    uint state;
    float noise()
    {
        state = state * 1664525 + 1013904223;
        return float(state >> 8) / 8388608.0f - 1;
    }

    // A pitch: hertz, or a note's name, C4 middle C, A4 440, with # or b: C#3, Bb2.
    bool pitchOf(const string &in text, float &out to)
    {
        int letter = text.length() >= 2 ? "ABCDEFG".findFirst(text.substr(0, 1)) : -1;
        if (letter >= 0)
        {
            const array<int> steps = { 9, 11, 0, 2, 4, 5, 7 };
            int semitone = steps[letter];
            uint at = 1;
            string mark = text.substr(1, 1);
            if (mark == "#") { semitone++; at++; }
            else if (mark == "b") { semitone--; at++; }
            uint used = 0;
            int64 octave = parseInt(text.substr(at), 10, used);
            if (used == 0 || at + used != text.length() || octave < 0 || octave > 9)
                return false;
            int midi = int(octave + 1) * 12 + semitone;
            to = 440.0f * pow(2.0f, float(midi - 69) / 12.0f);
            return true;
        }
        return number(text, to);
    }

    bool number(const string &in text, float &out to)
    {
        uint used = 0;
        to = float(parseFloat(text, used));
        return text.length() > 0 && used == text.length();
    }

    Samples@ wrong(const string &in line, const string &in why)
    {
        print("Sfx::sound(\"" + line + "\"): " + why);
        return null;
    }

    // The sounds every game has: cook sound --list has the same lines.
    array<string> names;
    array<Samples@> made;
    Samples@ kept(const string &in name, const string &in line)
    {
        int at = names.find(name);
        if (at >= 0)
            return made[at];
        Samples@ s = sound(line);
        names.insertLast(name);
        made.insertLast(s);
        return s;
    }

    Samples@ coin() { return kept("coin", "square 988,1319 0.12s vol 0.3 fade 0.5"); }            // picking something up
    Samples@ jump() { return kept("jump", "square 260>720 0.18s vol 0.3"); }
    Samples@ hurt() { return kept("hurt", "square 420>70 0.35s vol 0.4 grit 0.5 soft 0.5"); }
    Samples@ thud() { return kept("thud", "noise 0 0.18s vol 0.6 soft 0.92"); }                   // something heavy landing
    Samples@ crunch() { return kept("crunch", "noise 0 0.07s vol 0.25 soft 0.65"); }              // digging, breaking
    Samples@ step() { return kept("step", "triangle 180>120 0.04s vol 0.25"); }
    Samples@ win() { return kept("win", "square 523,659,784,1047,784,1047 0.54s vol 0.3 fade 0.5"); }
    Samples@ lose() { return kept("lose", "square 392,330,262,196 0.56s vol 0.3 fade 0.5"); }
    Samples@ blip() { return kept("blip", "sine 880 0.04s vol 0.3"); }                            // moving in a menu
    Samples@ select() { return kept("select", "square 660>990 0.09s vol 0.25"); }                 // choosing
    Samples@ open() { return kept("open", "sine 659,880,1319 0.24s vol 0.4 fade 0.5"); }          // a door, a way out
    Samples@ pop() { return kept("pop", "sine 300>900 0.08s vol 0.4"); }
    Samples@ laser() { return kept("laser", "saw 1400>180 0.22s vol 0.3 soft 0.3"); }
    Samples@ explosion() { return kept("explosion", "noise 0 0.7s vol 0.6 soft 0.85 fade 1.5"); }
    Samples@ powerup() { return kept("powerup", "square 300>1200 0.4s vol 0.3 duty 0.25 vibrato 0.05 16 fade 1"); }
}
