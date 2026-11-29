// Sounds made by script, so that a game has them before it has any of its own: #include "shared:sfx.as", then
// Sfx::coin().play(), and so on. Each is made the first time it is asked for, and kept. Swap any for a recording when
// there is one: Assets::sound("shared:sound/coin.wav").

namespace Sfx
{
    const uint Rate = 48000;
    const float Gain = 2;   // all of them, louder or softer
    uint seed = 1234567;

    // -1 to 1, the same each run.
    float noise()
    {
        seed = seed * 1664525 + 1013904223;
        return float(seed >> 8) / 8388608.0f - 1;
    }

    // A note that slides from one pitch to another, fading: wave 0 square, 1 sine, 2 triangle, 3 noise. noiseMix adds
    // that much noise; low smooths it (1 none, nearer 0 duller).
    Samples@ make(float from, float to, float seconds, int wave = 0, float volume = 0.5f, float noiseMix = 0, float low = 1)
    {
        Samples@ s = Samples(uint(seconds * Rate));
        float phase = 0, smooth = 0;
        for (uint i = 0; i < s.frames; i++)
        {
            float t = float(i) / s.frames;
            phase += (from + (to - from) * t) / Rate;
            float f = phase - floor(phase), v;
            if (wave == 0) v = f < 0.5f ? 1.0f : -1.0f;
            else if (wave == 1) v = sin(f * 6.2831853f);
            else if (wave == 2) v = 1 - 4 * abs(f - 0.5f);
            else v = noise();
            if (noiseMix > 0) v = v * (1 - noiseMix) + noise() * noiseMix;
            smooth += (v - smooth) * low;
            // In quickly, and away.
            float level = min(1.0f, float(i) / 200) * pow(1 - t, 2);
            s.set(i, clamp(smooth * level * volume * Gain, -1, 1));
        }
        return s;
    }

    // Notes one after another: an arpeggio, as a jingle.
    Samples@ notes(const array<float> &in pitches, float each, int wave = 0, float volume = 0.4f)
    {
        uint per = uint(each * Rate);
        Samples@ s = Samples(per * pitches.length());
        for (uint n = 0; n < pitches.length(); n++)
        {
            float phase = 0;
            for (uint i = 0; i < per; i++)
            {
                float t = float(i) / per;
                phase += pitches[n] / Rate;
                float f = phase - floor(phase);
                float v = wave == 1 ? sin(f * 6.2831853f) : f < 0.5f ? 1.0f : -1.0f;
                s.set(n * per + i, clamp(v * min(1.0f, float(i) / 100) * (1 - t * 0.7f) * volume * Gain, -1, 1));
            }
        }
        return s;
    }

    Samples@ coin_, jump_, hurt_, thud_, crunch_, step_, win_, lose_, blip_, select_, open_, pop_;

    Samples@ coin() { if (coin_ is null) @coin_ = notes({ 988, 1319 }, 0.06f, 0, 0.3f); return coin_; }               // picking something up
    Samples@ jump() { if (jump_ is null) @jump_ = make(260, 720, 0.18f, 0, 0.3f); return jump_; }
    Samples@ hurt() { if (hurt_ is null) @hurt_ = make(420, 70, 0.35f, 0, 0.4f, 0.5f, 0.5f); return hurt_; }
    Samples@ thud() { if (thud_ is null) @thud_ = make(110, 40, 0.18f, 3, 0.6f, 0, 0.08f); return thud_; }          // something heavy landing
    Samples@ crunch() { if (crunch_ is null) @crunch_ = make(0, 0, 0.07f, 3, 0.25f, 0, 0.35f); return crunch_; }    // digging, breaking
    Samples@ step() { if (step_ is null) @step_ = make(180, 120, 0.04f, 2, 0.25f); return step_; }
    Samples@ win() { if (win_ is null) @win_ = notes({ 523, 659, 784, 1047, 784, 1047 }, 0.09f, 0, 0.3f); return win_; }
    Samples@ lose() { if (lose_ is null) @lose_ = notes({ 392, 330, 262, 196 }, 0.14f, 0, 0.3f); return lose_; }
    Samples@ blip() { if (blip_ is null) @blip_ = make(880, 880, 0.04f, 1, 0.3f); return blip_; }                    // moving in a menu
    Samples@ select() { if (select_ is null) @select_ = make(660, 990, 0.09f, 0, 0.25f); return select_; }           // choosing
    Samples@ open() { if (open_ is null) @open_ = notes({ 659, 880, 1319 }, 0.08f, 1, 0.4f); return open_; }       // a door, a way out
    Samples@ pop() { if (pop_ is null) @pop_ = make(300, 900, 0.08f, 1, 0.4f); return pop_; }
}
