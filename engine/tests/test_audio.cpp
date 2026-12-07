#include "test.h"

#include "audio/audio.h"
#include "audio/decoder.h"
#include "audio/tracker.h"
#include "base/memory.h"
#include "base/thread.h"
#include "formats/adpcm.h"

#include <math.h>
#include <algorithm>
#include <stdlib.h>
#include <string.h>
#include <string>

using namespace nx;

namespace
{
    void put(std::string& out, u32 value, int bytes)
    {
        for (int i = 0; i < bytes; i++)
        {
            out += static_cast<char>(value >> (i * 8));
        }
    }

    // A tone, as a WAV file.
    std::string makeWav(u32 frames, u32 channels, u32 rate, float hz, float volume)
    {
        std::string data;
        for (u32 i = 0; i < frames; i++)
        {
            const float v = sinf(6.2831853f * hz * static_cast<float>(i) / static_cast<float>(rate)) * volume;
            for (u32 c = 0; c < channels; c++)
            {
                put(data, static_cast<u16>(static_cast<i16>(v * 32767)), 2);
            }
        }
        std::string out = "RIFF";
        put(out, 36 + static_cast<u32>(data.size()), 4);
        out += "WAVEfmt ";
        put(out, 16, 4);
        put(out, 1, 2);
        put(out, channels, 2);
        put(out, rate, 4);
        put(out, rate * channels * 2, 4);
        put(out, channels * 2, 2);
        put(out, 16, 2);
        out += "data";
        put(out, static_cast<u32>(data.size()), 4);
        return out + data;
    }

    SoundData* load(const std::string& file)
    {
        return loadSound(reinterpret_cast<const u8*>(file.data()), file.size());
    }

    std::string makeAdpcm(const i16* samples, u32 frames, u32 channels, u32 rate)
    {
        std::string out = "NXA1";
        put(out, rate, 4);
        put(out, frames, 4);
        put(out, channels, 4);
        int steps[2] = {};
        for (u32 at = 0; at < frames; at += kAdpcmFrames)
        {
            u8 block[kAdpcmChannelBytes * 2];
            adpcmEncodeBlock(samples + static_cast<size_t>(at) * channels, frames - at < kAdpcmFrames ? frames - at : kAdpcmFrames, channels, steps, block);
            out.append(reinterpret_cast<const char*>(block), adpcmBlockBytes(channels));
        }
        return out;
    }

    struct Mixer
    {
        Audio audio;
        u32 finished = 0;
        i16 out[4800 * 2];

        Mixer()
        {
            audio.init(createNullAudioOutput(false));
            audio.onFinished([](void*, void* self) { static_cast<Mixer*>(self)->finished++; }, this);
        }

        // The loudest sample on each side.
        void mix(u32 frames, int& left, int& right)
        {
            audio.mix(out, frames);
            audio.update();
            left = right = 0;
            for (u32 i = 0; i < frames; i++)
            {
                left = abs(out[i * 2]) > left ? abs(out[i * 2]) : left;
                right = abs(out[i * 2 + 1]) > right ? abs(out[i * 2 + 1]) : right;
            }
        }
    };
}

NX_TEST(soundsPlayAndEnd)
{
    Mixer m;
    SoundData* tone = load(makeWav(4800, 1, 48000, 440, 0.5f));
    NX_EXPECT(tone && tone->channels == 1 && tone->rate == 48000 && tone->frames == 4800);
    int owner = 0, l = 0, r = 0;
    const Voice v = m.audio.play(*tone, &owner, {});
    NX_EXPECT(v && m.audio.playing(v));
    m.mix(2400, l, r);
    NX_EXPECT(l > 9000 && l < 13000 && r > 9000 && r < 13000);  // half volume, equal loudness
    NX_EXPECT(m.audio.playing(v) && fabsf(m.audio.position(v) - 0.05f) < 0.005f);
    NX_EXPECT(m.audio.level() > 0.2f);
    m.mix(4800, l, r);
    NX_EXPECT(!m.audio.playing(v) && m.finished == 1 && m.audio.voicesInUse() == 0);
    m.mix(4800, l, r);
    NX_EXPECT(l == 0 && r == 0);
    // A name that has ended does nothing, even once its voice is in use again.
    PlayOptions loop;
    loop.loop = true;
    const Voice again = m.audio.play(*tone, &owner, loop);
    m.audio.stop(v, 0);
    for (int i = 0; i < 10; i++)
    {
        m.mix(4800, l, r);
    }
    NX_EXPECT(m.audio.playing(again) && l > 9000);

    m.audio.setPan(again, -1);
    m.mix(4800, l, r);
    m.mix(4800, l, r);
    NX_EXPECT(l > 14000 && r < 100);
    m.audio.setPaused(again, true);
    m.mix(4800, l, r);
    NX_EXPECT(l == 0 && m.audio.playing(again));
    m.audio.setPaused(again, false);
    m.audio.setBusVolume(Bus::Effects, 0);
    m.mix(4800, l, r);
    m.mix(4800, l, r);
    m.mix(4800, l, r);
    NX_EXPECT(l < 10);
    m.audio.setBusVolume(Bus::Effects, 1);
    m.audio.stop(again, 0.05f);
    m.mix(4800, l, r);
    m.mix(4800, l, r);
    NX_EXPECT(!m.audio.playing(again) && l == 0 && m.finished == 2);
    m.audio.shutdown();
    freeSound(tone);
}

NX_TEST(voicesAreLimited)
{
    Mixer m;
    SoundData* tone = load(makeWav(48000, 2, 48000, 220, 0.9f));
    int owner = 0, l = 0, r = 0;
    PlayOptions quiet;
    quiet.priority = 10;
    for (u32 i = 0; i < Audio::kVoices; i++)
    {
        NX_EXPECT(static_cast<bool>(m.audio.play(*tone, &owner, quiet)));
    }
    m.mix(4800, l, r);
    NX_EXPECT(l > 24000);  // loud, but bent rather than wrapped round
    quiet.priority = 5;
    NX_EXPECT(!m.audio.play(*tone, &owner, quiet));
    m.mix(4800, l, r);
    NX_EXPECT(m.audio.voicesInUse() == Audio::kVoices);  // too unimportant to take one
    NX_EXPECT(!m.audio.play(*tone, &owner, {}));
    m.mix(4800, l, r);
    NX_EXPECT(m.audio.voicesInUse() == Audio::kVoices - 1);  // made way
    NX_EXPECT(static_cast<bool>(m.audio.play(*tone, &owner, {})));

    // More commands than fit are refused, not written past the end.
    m.mix(4800, l, r);
    for (int i = 0; i < 2000; i++)
    {
        m.audio.setMasterVolume(static_cast<float>(i % 2));
    }
    m.mix(4800, l, r);

    // Nonsense from a script.
    const float nan = sqrtf(-1.0f);
    const float nonsense[] = { nan, -5.0f, 1e30f };
    for (const float bad : nonsense)
    {
        PlayOptions o;
        o.volume = o.pan = o.pitch = o.fadeIn = bad;
        m.audio.play(*tone, &owner, o);
        m.mix(4800, l, r);
    }

    // Closing a screen ends its voices, paused or not.
    m.audio.pauseGroup(0, true);
    m.audio.stopGroup(0, 0.01f);
    m.mix(4800, l, r);
    m.mix(4800, l, r);
    NX_EXPECT(m.audio.voicesInUse() == 0);
    m.audio.shutdown();
    freeSound(tone);
}

NX_TEST(adpcmIsCloseToTheOriginal)
{
    for (u32 channels = 1; channels <= 2; channels++)
    {
        constexpr u32 frames = 5000;
        i16* samples = static_cast<i16*>(memAlloc(frames * channels * 2, MemTag::Audio));
        for (u32 i = 0; i < frames * channels; i++)
        {
            samples[i] = static_cast<i16>(sinf(static_cast<float>(i / channels) * 0.05f * static_cast<float>(1 + i % channels)) * 12000);
        }
        const std::string file = makeAdpcm(samples, frames, channels, 22050);
        NX_EXPECT(file.size() < frames * channels * 2 / 3);
        SoundData* sound = load(file);
        NX_EXPECT(sound && sound->kind == SoundKind::Adpcm && sound->frames == frames && sound->channels == channels);
        u32 got = 0;
        i16* back = sound ? decodeAll(*sound, got) : nullptr;
        NX_EXPECT(back && got == frames);
        double error = 0;
        for (u32 i = 0; back && i < frames * channels; i++)
        {
            error += fabs(static_cast<double>(back[i]) - samples[i]);
        }
        NX_EXPECT(error / (frames * channels) < 150);
        memFree(back);
        freeSound(sound);
        memFree(samples);
    }
}

NX_TEST(compressedSoundsLoopWithoutAllocating)
{
    Mixer m;
    i16 samples[2000];
    for (int i = 0; i < 2000; i++)
    {
        samples[i] = static_cast<i16>(sinf(static_cast<float>(i) * 0.06f) * 15000);
    }
    SoundData* sound = load(makeAdpcm(samples, 2000, 1, 48000));
    int owner = 0, l = 0, r = 0;
    PlayOptions o;
    o.loop = true;
    const Voice v = m.audio.play(*sound, &owner, o);
    const size_t before = memStatsTotal().totalCount;
    for (int i = 0; i < 20; i++)
    {
        m.mix(4800, l, r);
        NX_EXPECT(l > 5000 && m.audio.playing(v) && m.audio.position(v) < 0.05f);
    }
    NX_EXPECT(memStatsTotal().totalCount == before);
    m.audio.shutdown();
    NX_EXPECT(m.finished == 1);
    freeSound(sound);
}

NX_TEST(spectrumFindsTheTone)
{
    Mixer m;
    SoundData* low = load(makeWav(48000, 1, 48000, 120, 0.8f));
    SoundData* high = load(makeWav(48000, 1, 48000, 6000, 0.8f));
    int l = 0, r = 0;
    u32 bands[2] = {};
    SoundData* tones[] = { low, high };
    for (u32 t = 0; t < 2; t++)
    {
        int owner = 0;
        const Voice v = m.audio.play(*tones[t], &owner, {});
        m.audio.spectrum(0);
        for (int i = 0; i < 4; i++)
        {
            m.mix(2400, l, r);
        }
        for (u32 b = 0; b < 32; b++)
        {
            bands[t] = m.audio.spectrum(b) > m.audio.spectrum(bands[t]) ? b : bands[t];
        }
        m.audio.stop(v, 0);
        for (int i = 0; i < 60; i++)
        {
            m.audio.spectrum(0);
            m.mix(2400, l, r);
        }
    }
    NX_EXPECT(bands[0] < 8 && bands[1] > 20);
    NX_EXPECT(m.audio.spectrum(32) == 0 && m.audio.wave(512) == 0);
    m.audio.shutdown();
    freeSound(low);
    freeSound(high);
}

NX_TEST(busEffectsChangeWhatIsHeard)
{
    Mixer m;
    SoundData* low = load(makeWav(48000, 1, 48000, 150, 0.5f));
    SoundData* high = load(makeWav(48000, 1, 48000, 6000, 0.5f));
    SoundData* click = load(makeWav(2400, 1, 48000, 1000, 0.5f));   // a twentieth of a second
    int l = 0, r = 0;
    int owner = 0;
    // How loud a tone is once it has settled, with whatever is on the bus.
    const auto loudness = [&](const SoundData& tone)
    {
        const Voice v = m.audio.play(tone, &owner, {});
        m.mix(4800, l, r);
        m.mix(2400, l, r);
        const int heard = l;
        m.audio.stop(v, 0);
        for (int i = 0; i < 10; i++)
        {
            m.mix(4800, l, r);
        }
        return heard;
    };
    const int plainHigh = loudness(*high), plainLow = loudness(*low);
    NX_EXPECT(plainHigh > 8000 && plainLow > 8000);

    BusEffectSettings muffled;
    muffled.lowPass = 500;
    m.audio.setEffects(Bus::Effects, muffled, 0);
    NX_EXPECT(loudness(*high) < plainHigh / 20);           // gone
    NX_EXPECT(loudness(*low) > plainLow * 8 / 10);         // still there

    BusEffectSettings thin;
    thin.highPass = 2000;
    m.audio.setEffects(Bus::Effects, thin, 0);
    NX_EXPECT(loudness(*low) < plainLow / 20);
    NX_EXPECT(loudness(*high) > plainHigh * 8 / 10);

    // Only the bus that has them: music goes through as it was.
    PlayOptions music;
    music.bus = Bus::Music;
    const Voice tune = m.audio.play(*low, &owner, music);
    m.mix(4800, l, r);
    m.mix(2400, l, r);
    NX_EXPECT(l > plainLow * 8 / 10);
    m.audio.stop(tune, 0);
    m.mix(4800, l, r);

    // An echo: a short sound, heard again a quarter of a second later, when it has stopped.
    BusEffectSettings echo;
    echo.echo = 0.6f;
    echo.echoDelay = 0.25f;
    echo.echoFeedback = 0;
    m.audio.setEffects(Bus::Effects, echo, 0);
    m.audio.play(*click, &owner, {});
    m.mix(4800, l, r);                     // the click, and silence after it
    int quiet = 0;
    m.mix(4800, quiet, r);
    m.mix(4800, l, r);                     // 0.2 to 0.3 seconds: the echo
    NX_EXPECT(quiet < 100 && l > 3000);

    // A room: what is heard goes on after the sound has stopped, and with none, it doesn't.
    const auto tail = [&]()
    {
        m.audio.play(*click, &owner, {});
        m.mix(4800, l, r);
        m.mix(4800, l, r);
        const int after = l;
        for (int i = 0; i < 40; i++)
        {
            m.mix(4800, l, r);
        }
        return after;
    };
    BusEffectSettings hall;
    hall.reverb = 1;
    hall.room = 0.9f;
    m.audio.setEffects(Bus::Effects, hall, 0);
    NX_EXPECT(tail() > 300);
    m.audio.clearEffects(0);
    NX_EXPECT(tail() == 0);

    m.audio.shutdown();
    freeSound(low);
    freeSound(high);
    freeSound(click);
}

NX_TEST(moreBusEffectsChangeWhatIsHeard)
{
    Mixer m;
    SoundData* low = load(makeWav(48000, 1, 48000, 120, 0.1f));
    SoundData* mid = load(makeWav(48000, 1, 48000, 1000, 0.1f));
    SoundData* high = load(makeWav(48000, 1, 48000, 8000, 0.1f));
    SoundData* loud = load(makeWav(48000, 1, 48000, 1000, 0.5f));
    int l = 0, r = 0;
    int owner = 0;
    const auto loudness = [&](const SoundData& tone)
    {
        const Voice v = m.audio.play(tone, &owner, {});
        m.mix(4800, l, r);
        m.mix(2400, l, r);
        const int heard = l;
        m.audio.stop(v, 0);
        for (int i = 0; i < 10; i++)
        {
            m.mix(4800, l, r);
        }
        return heard;
    };
    const int plainLow = loudness(*low), plainMid = loudness(*mid), plainHigh = loudness(*high), plainLoud = loudness(*loud);
    NX_EXPECT(plainLow > 1500 && plainMid > 1500 && plainHigh > 1500 && plainLoud > 8000);

    // The equaliser: lows up, middle and highs down.
    BusEffectSettings eq;
    eq.low = 12;
    eq.mid = -12;
    eq.high = -12;
    m.audio.setEffects(Bus::Effects, eq, 0);
    NX_EXPECT(loudness(*low) > plainLow * 3);
    NX_EXPECT(loudness(*mid) < plainMid / 3);
    NX_EXPECT(loudness(*high) < plainHigh / 3);

    // Distortion drives a quiet tone up towards full.
    BusEffectSettings driven;
    driven.distortion = 1;
    m.audio.setEffects(Bus::Effects, driven, 0);
    NX_EXPECT(loudness(*mid) > plainMid * 4);

    // A compressor presses a loud tone down, and leaves a quiet one alone.
    BusEffectSettings pressed;
    pressed.threshold = -18;
    pressed.ratio = 20;
    m.audio.setEffects(Bus::Effects, pressed, 0);
    NX_EXPECT(loudness(*loud) < plainLoud / 2);
    const int quiet = loudness(*mid);
    NX_EXPECT(quiet > plainMid * 8 / 10 && quiet < plainMid * 12 / 10);

    // Chorus and flanger add a copy: louder where it lines up, never more than twice.
    for (int which = 0; which < 2; which++)
    {
        BusEffectSettings waver;
        (which ? waver.flanger : waver.chorus) = 1;
        waver.flangerFeedback = 0;
        m.audio.setEffects(Bus::Effects, waver, 0);
        const int heard = loudness(*mid);
        NX_EXPECT(heard != plainMid && heard <= plainMid * 21 / 10);
    }

    // And back to nothing.
    m.audio.clearEffects(0);
    for (int i = 0; i < 20; i++)
    {
        m.mix(4800, l, r);
    }
    NX_EXPECT(abs(loudness(*mid) - plainMid) <= plainMid / 50);

    m.audio.shutdown();
    freeSound(low);
    freeSound(mid);
    freeSound(high);
    freeSound(loud);
}

NX_TEST(damagedSoundsDontCrash)
{
    i16 samples[1200] = {};
    const std::string good[] = { makeWav(1000, 2, 22050, 300, 0.5f), makeAdpcm(samples, 1200, 1, 22050) };
    u32 random = 12345;
    const auto next = [&] { random ^= random << 13; random ^= random >> 17; random ^= random << 5; return random; };
    for (const std::string& file : good)
    {
        for (u32 i = 0; i < 400; i++)
        {
            std::string bad = file;
            if (i % 2)
            {
                bad.resize(next() % bad.size());
            }
            for (u32 n = 0; n < 1 + i % 8 && !bad.empty(); n++)
            {
                bad[next() % (i % 3 && bad.size() > 48 ? 48 : bad.size())] = static_cast<char>(next());
            }
            SoundData* sound = load(bad);
            if (sound)
            {
                NX_EXPECT(sound->channels == 1 || sound->channels == 2);
                Mixer m;
                int l = 0, r = 0, owner = 0;
                m.audio.play(*sound, &owner, {});
                m.mix(1000, l, r);
                m.audio.shutdown();
                freeSound(sound);
            }
        }
    }
    NX_EXPECT(load("") == nullptr && load("OggS") == nullptr && load("ID3") == nullptr);
}

NX_TEST(jobsRunInOrder)
{
    struct State
    {
        std::atomic<int> done{ 0 };
        int order[100];
    } state;
    struct Job
    {
        State* state;
        int number;
    } jobs[100];
    JobQueue queue;
    NX_EXPECT(queue.start());
    const ThreadFunction run = [](void* job)
    {
        Job& j = *static_cast<Job*>(job);
        j.state->order[j.state->done.load()] = j.number;
        j.state->done++;
    };
    for (int i = 0; i < 100; i++)
    {
        jobs[i] = { &state, i };
        while (!queue.add(run, &jobs[i]))
        {
            sleepMilliseconds(1);
        }
    }
    queue.stop();
    NX_EXPECT(state.done.load() == 100);
    for (int i = 0; i < 100; i++)
    {
        NX_EXPECT(state.order[i] == i);
    }
}

NX_TEST(mixingRunsOnItsOwnThread)
{
    i16 samples[3000] = {};
    SoundData* sounds[] = { load(makeWav(4000, 1, 22050, 300, 0.5f)), load(makeAdpcm(samples, 3000, 1, 44100)) };
    Audio audio;
    u32 finished = 0, started = 0;
    NX_EXPECT(audio.init(createNullAudioOutput(true)));
    audio.onFinished([](void*, void* count) { ++*static_cast<u32*>(count); }, &finished);
    u32 random = 99;
    Voice voices[8];
    for (u32 i = 0; i < 300; i++)
    {
        random = random * 1664525 + 1013904223;
        Voice& v = voices[(random >> 8) % 8];
        PlayOptions o;
        o.loop = (random >> 12) % 4 == 0;
        audio.setGroup((random >> 16) % 3);
        switch ((random >> 20) % 7)
        {
        case 0: audio.stop(v, 0.01f); break;
        case 1: audio.setVolume(v, 0.3f, 0.02f); break;
        case 2: audio.setPitch(v, 1.5f); break;
        case 3: audio.pauseGroup(1, (random >> 24) % 2 != 0); break;
        case 4: audio.stopGroup(2, 0.02f); break;
        default:
            v = audio.play(*sounds[(random >> 10) % 2], &finished, o);
            started += v ? 1 : 0;
            break;
        }
        audio.spectrum(0);
        audio.update();
        sleepMilliseconds(1);
    }
    audio.shutdown();
    NX_EXPECT(started > 50 && finished == started);
    freeSound(sounds[0]);
    freeSound(sounds[1]);
}

namespace
{
    // A MOD of one pattern, four channels: a square wave at C-4 (period 428), then at C-5 from row 32. Its wave is 32
    // samples, or as many as asked.
    std::string makeMod(u32 wave = 32, int effect = 0, int param = 0)
    {
        std::string m(1084, '\0');
        memcpy(&m[0], "test", 4);
        // Sample 1: 32 samples a wave, 64 of them, looped all through.
        const u32 words = 32 * 64 / 2;
        m[20 + 22] = static_cast<char>(words >> 8);
        m[20 + 23] = static_cast<char>(words & 0xFF);
        m[20 + 25] = 64;
        m[20 + 28] = static_cast<char>(words >> 8);
        m[20 + 29] = static_cast<char>(words & 0xFF);
        m[950] = 1;   // one order: pattern 0
        memcpy(&m[1080], "M.K.", 4);
        std::string pattern(64 * 4 * 4, '\0');
        const auto note = [&](int row, int period) {
            char* c = &pattern[static_cast<size_t>(row) * 16];
            c[0] = static_cast<char>(period >> 8);
            c[1] = static_cast<char>(period & 0xFF);
            c[2] = 0x10;   // sample 1
        };
        note(0, 428);
        note(32, 214);
        pattern[2] = static_cast<char>(pattern[2] | effect);   // the first note's effect
        pattern[3] = static_cast<char>(param);
        m += pattern;
        for (u32 i = 0; i < words * 2; i++)
        {
            m += static_cast<char>(i % wave < wave / 2 ? 100 : -100);
        }
        return m;
    }

    // How often a sound crosses zero going up, a second, in so many frames from one.
    double pitch(const i16* stereo, u32 from, u32 count)
    {
        u32 ups = 0;
        for (u32 i = from + 1; i < from + count; i++)
        {
            ups += stereo[(i - 1) * 2] < 0 && stereo[i * 2] >= 0;
        }
        return ups * 48000.0 / count;
    }
}

NX_TEST(trackerMusicPlaysItsNotesAndEnds)
{
    const std::string file = makeMod();
    SoundData* sound = load(file);
    NX_EXPECT(sound && sound->kind == SoundKind::Tracker && sound->channels == 2 && sound->rate == kMixRate);
    u32 frames = 0;
    i16* all = sound ? decodeAll(*sound, frames) : nullptr;
    // 64 rows of 6 ticks, each 960 frames at 125 a minute: then it would play its one order again, and has ended.
    NX_EXPECT(all && frames == 64 * 6 * 960);
    // C-4 is 8363 samples a second through 32 a wave, 261 a second; C-5 twice that.
    const double low = all ? pitch(all, 4800, 48000) : 0, high = all ? pitch(all, 32 * 6 * 960 + 4800, 48000) : 0;
    NX_EXPECT(low > 255 && low < 268);
    NX_EXPECT(high > 512 && high < 534);
    memFree(all);
    freeSound(sound);
    // Not a song: the mark is wrong.
    std::string broken = file;
    memcpy(&broken[1080], "NOPE", 4);
    NX_EXPECT(load(broken) == nullptr);
}

NX_TEST(trackerBreaksAtOnceFromADelayedRow)
{
    // Two patterns. The first breaks to row 5 of the second on a row it also delays (D05, EE2): as ProTracker plays it,
    // the delay is waited out on row 5, which is never read, and it goes on from row 6. So the break there is missed.
    std::string file = makeMod();
    file.insert(1084 + 1024, std::string(1024, '\0'));
    file[950] = 2;
    file[953] = 1;
    const auto effect = [&](int pattern, int row, int channel, int what, int param) {
        const size_t at = 1084 + static_cast<size_t>(pattern * 1024 + row * 16 + channel * 4);
        file[at + 2] = static_cast<char>(what);
        file[at + 3] = static_cast<char>(param);
    };
    effect(0, 3, 0, 0xE, 0xE2);
    effect(0, 3, 1, 0xD, 0x05);
    effect(1, 5, 0, 0xD, 0x00);
    SoundData* sound = load(file);
    u32 frames = 0;
    i16* all = sound ? decodeAll(*sound, frames) : nullptr;
    // Rows 0 to 3, two more for the delay, then 6 to 63.
    NX_EXPECT(all && frames == (4 + 2 + 58) * 6 * 960);
    memFree(all);
    freeSound(sound);
}

NX_TEST(trackerPansAndFinetunesByEffects)
{
    std::string out(48000 * 2 * 2, '\0');
    i16* stereo = reinterpret_cast<i16*>(&out[0]);
    // How loud each side is, over a second.
    const auto sides = [&](const std::string& file, double& left, double& right) {
        TrackerSong* song = openTracker(reinterpret_cast<const u8*>(file.data()), file.size());
        left = right = 0;
        if (song == nullptr)
        {
            return;
        }
        playTracker(*song, stereo, 48000);
        for (u32 i = 0; i < 48000; i++)
        {
            left += fabs(stereo[i * 2]);
            right += fabs(stereo[i * 2 + 1]);
        }
        closeTracker(song);
    };
    double left = 0, right = 0;
    sides(makeMod(32, 0xE, 0x80), left, right);   // E80: all the way left
    NX_EXPECT(left > 1000000 && right < left / 100);
    sides(makeMod(32, 0xE, 0x8F), left, right);   // E8F: right
    NX_EXPECT(right > 1000000 && left < right / 100);
    // E57: seven eighths of a semitone up, C-4's 261 a second near 275.
    const std::string fine = makeMod(32, 0xE, 0x57);
    TrackerSong* song = openTracker(reinterpret_cast<const u8*>(fine.data()), fine.size());
    NX_EXPECT(song != nullptr);
    if (song)
    {
        playTracker(*song, stereo, 48000);
        const double heard = pitch(stereo, 4800, 40000);
        NX_EXPECT(heard > 270 && heard < 282);
        closeTracker(song);
    }
}

NX_TEST(trackerPlaysNotesByThemselves)
{
    const std::string file = makeMod();
    TrackerSong* song = openTracker(reinterpret_cast<const u8*>(file.data()), file.size());
    NX_EXPECT(song != nullptr);
    if (song == nullptr)
    {
        return;
    }
    std::string out(48000 * 2 * 2, '\0');
    i16* stereo = reinterpret_cast<i16*>(&out[0]);
    // C-5 on the second channel, as typed: heard at its pitch, and the song not going on.
    playTrackerNote(*song, 1, 1, 61);
    mixTrackerNotes(*song, stereo, 48000);
    const double heard = pitch(stereo, 4800, 40000);
    NX_EXPECT(heard > 512 && heard < 534);
    u32 order = 9, row = 9;
    trackerPosition(*song, order, row);
    NX_EXPECT(order == 0 && row == 0);
    // Let go: it dies away, to nothing.
    playTrackerNote(*song, 1, 0, 0);
    mixTrackerNotes(*song, stereo, 48000);
    bool quiet = true;
    for (u32 i = 24000 * 2; i < 48000 * 2; i++)
    {
        quiet = quiet && stereo[i] == 0;
    }
    NX_EXPECT(quiet);
    // And every note at once.
    playTrackerNote(*song, 0, 1, 49);
    playTrackerNote(*song, 3, 1, 37);
    quietTracker(*song);
    mixTrackerNotes(*song, stereo, 48000);
    quiet = true;
    for (u32 i = 24000 * 2; i < 48000 * 2; i++)
    {
        quiet = quiet && stereo[i] == 0;
    }
    NX_EXPECT(quiet);
    // A channel it hasn't, or no note: nothing.
    playTrackerNote(*song, 31, 1, 49);
    closeTracker(song);
}

NX_TEST(trackerLoopsMutesAndTakesChangesAsItPlays)
{
    const std::string file = makeMod(), slower = makeMod(64);
    const u32 pattern = 64 * 6 * 960;
    std::string out(static_cast<size_t>(pattern) * 2 * 2 * 2, '\0');
    i16* stereo = reinterpret_cast<i16*>(&out[0]);
    TrackerSong* song = openTracker(reinterpret_cast<const u8*>(file.data()), file.size());
    NX_EXPECT(song != nullptr);
    if (song == nullptr)
    {
        return;
    }
    // The pattern again and again: twice it, and on.
    loopTracker(*song, TrackerLoop::Pattern);
    NX_EXPECT(playTracker(*song, stereo, pattern * 2) == pattern * 2);
    // Once: it ends where the pattern does, on its last row.
    seekTracker(*song, 0, 60);
    loopTracker(*song, TrackerLoop::PatternOnce);
    NX_EXPECT(playTracker(*song, stereo, pattern) == 4 * 6 * 960);
    u32 order = 9, row = 0;
    trackerPosition(*song, order, row);
    NX_EXPECT(order == 0 && row == 63);
    // The song round again as it would end.
    seekTracker(*song, 0, 0);
    loopTracker(*song, TrackerLoop::Song);
    NX_EXPECT(playTracker(*song, stereo, pattern * 2) == pattern * 2);
    // Muted, its one channel isn't heard.
    seekTracker(*song, 0, 0);
    muteTracker(*song, 0, true);
    playTracker(*song, stereo, 48000);
    bool silent = true;
    for (u32 i = 0; i < 48000 * 2; i++)
    {
        silent = silent && stereo[i] == 0;
    }
    NX_EXPECT(silent);
    muteTracker(*song, 0, false);
    // Changed as it plays: its sample a wave twice as long, heard an octave lower, the note going on.
    seekTracker(*song, 0, 0);
    playTracker(*song, stereo, 9600);
    TrackerSong* edited = openTracker(reinterpret_cast<const u8*>(slower.data()), slower.size());
    NX_EXPECT(edited && updateTracker(*song, *edited));
    closeTracker(edited);
    playTracker(*song, stereo, 48000);
    const double heard = pitch(stereo, 4800, 40000);
    NX_EXPECT(heard > 126 && heard < 136);
    trackerPosition(*song, order, row);
    NX_EXPECT(order == 0 && row > 0 && row < 32);
    // Another kind of song, or other channels, isn't taken.
    std::string eight = makeMod();
    memcpy(&eight[1080], "8CHN", 4);
    TrackerSong* other = openTracker(reinterpret_cast<const u8*>(eight.data()), eight.size());
    NX_EXPECT(other == nullptr || !updateTracker(*song, *other));
    closeTracker(other);
    closeTracker(song);
}

NX_TEST(voicesSeekAndLoopBetweenPoints)
{
    Mixer m;
    i16 samples[48000];
    for (int i = 0; i < 48000; i++)
    {
        samples[i] = static_cast<i16>(sinf(static_cast<float>(i) * 0.06f) * 15000);
    }
    SoundData* sounds[2] = { load(makeWav(48000, 1, 48000, 440, 0.5f)), load(makeAdpcm(samples, 48000, 1, 48000)) };
    for (SoundData* sound : sounds)
    {
        NX_EXPECT(sound != nullptr);
        int owner = 0, l = 0, r = 0;
        const Voice v = m.audio.play(*sound, &owner, {});
        m.mix(480, l, r);
        m.audio.seek(v, 0.5f);
        m.mix(480, l, r);
        NX_EXPECT(fabsf(m.audio.position(v) - 0.51f) < 0.005f);
        // Between two points, over and over, from wherever it is.
        m.audio.setLoop(v, true, 0.2f, 0.3f);
        float lowest = 1, highest = 0;
        for (int i = 0; i < 100; i++)
        {
            m.mix(480, l, r);
            if (i > 60)
            {
                lowest = std::min(lowest, m.audio.position(v));
                highest = std::max(highest, m.audio.position(v));
            }
        }
        NX_EXPECT(m.audio.playing(v) && l > 5000);
        NX_EXPECT(lowest >= 0.19f && highest <= 0.31f && highest - lowest > 0.05f);
        // Let go: on to the end, and over.
        m.audio.setLoop(v, false, 0, 0);
        for (int i = 0; i < 20; i++)
        {
            m.mix(4800, l, r);
        }
        NX_EXPECT(!m.audio.playing(v));
    }
    m.audio.shutdown();
    for (SoundData* sound : sounds)
    {
        freeSound(sound);
    }
}

namespace
{
    void putLe(std::string& s, size_t at, u32 v, int bytes)
    {
        for (int i = 0; i < bytes; i++)
        {
            s[at + i] = static_cast<char>(v >> (8 * i));
        }
    }

    // An XM of one empty pattern and so many instruments, each a 263-byte header saying it is instrumentLength long, of
    // count samples with headers sampleHeader long; and after each, as many 40-byte sample headers as are written,
    // each saying its sample is sampleBytes long.
    std::string makeXm(u32 instruments, u32 instrumentLength, u32 count, u32 sampleHeader, u32 written, u32 sampleBytes = 0)
    {
        std::string x(336, '\0');
        memcpy(&x[0], "Extended Module: ", 17);
        x[37] = 0x1A;
        putLe(x, 58, 0x104, 2);
        putLe(x, 60, 276, 4);
        putLe(x, 64, 1, 2);   // one order
        putLe(x, 68, 2, 2);   // two channels
        putLe(x, 70, 1, 2);   // one pattern
        putLe(x, 72, instruments, 2);
        putLe(x, 74, 1, 2);
        putLe(x, 76, 6, 2);
        putLe(x, 78, 125, 2);
        std::string pattern(9, '\0');
        putLe(pattern, 0, 9, 4);
        putLe(pattern, 5, 64, 2);   // 64 rows, nothing packed: empty
        x += pattern;
        for (u32 i = 0; i < instruments; i++)
        {
            std::string h(263, '\0');
            putLe(h, 0, instrumentLength, 4);
            putLe(h, 27, count, 2);
            putLe(h, 29, sampleHeader, 4);
            x += h;
            for (u32 k = 0; k < written; k++)
            {
                std::string s(40, '\0');
                putLe(s, 0, sampleBytes, 4);
                x += s;
            }
        }
        return x;
    }

    bool opens(const std::string& file)
    {
        TrackerSong* song = openTracker(reinterpret_cast<const u8*>(file.data()), file.size());
        closeTracker(song);
        return song != nullptr;
    }
}

NX_TEST(trackerRefusesXmsThatAskForTooMuch)
{
    // As FastTracker 2 writes them: one instrument of one sample, empty.
    NX_EXPECT(opens(makeXm(1, 263, 1, 40, 1)));
    // Headers of no length, so the same few bytes would be every instrument, each of 65535 samples.
    NX_EXPECT(!opens(makeXm(128, 0, 65535, 0, 0)));
    // More samples than the file has room for the headers of, or sample headers shorter than one.
    NX_EXPECT(!opens(makeXm(1, 263, 65535, 40, 1)));
    NX_EXPECT(!opens(makeXm(1, 263, 2, 0, 2)));
    // Lengths that, added to where it is, would wrap round where a size_t is 32 bits.
    NX_EXPECT(!opens(makeXm(1, 263, 1, 0x80000000u, 1)));
    NX_EXPECT(!opens(makeXm(1, 0xFFFFFF00u, 1, 40, 1)));
    // A sample longer than what is left: read as empty, not past the end.
    NX_EXPECT(opens(makeXm(1, 263, 1, 40, 1, 0x80000000u)));
    NX_EXPECT(opens(makeXm(1, 263, 1, 40, 1, 0xFFFFFFF0u)));
}

NX_TEST(decodingAllStopsAtTheMost)
{
    // A sound that says how long it is isn't decoded when that's too long; one that doesn't is given up part way.
    SoundData* wav = load(makeWav(1000, 2, 22050, 300, 0.5f));
    u32 frames = 7;
    i16* all = wav ? decodeAll(*wav, frames, 999) : nullptr;
    NX_EXPECT(wav && all == nullptr && frames == 0);
    all = wav ? decodeAll(*wav, frames, 1000) : nullptr;
    NX_EXPECT(all && frames == 1000);
    memFree(all);
    freeSound(wav);
    const std::string file = makeMod();
    SoundData* song = load(file);
    all = song ? decodeAll(*song, frames, 10000) : nullptr;
    NX_EXPECT(song && all == nullptr && frames == 0);
    freeSound(song);
}

NX_TEST(commandsThatDontFitAreSentLater)
{
    // More than the mixer's queue holds before it next mixes: none of them lost, the Stop at the end included.
    SoundData* tone = load(makeWav(4800, 1, 48000, 440, 0.5f));
    NX_EXPECT(tone != nullptr);
    if (tone == nullptr)
    {
        return;
    }
    {
        Mixer m;
        int owner = 0, l = 0, r = 0;
        PlayOptions loop;
        loop.loop = true;
        const Voice v = m.audio.play(*tone, &owner, loop);
        for (int i = 0; i < 400; i++)
        {
            m.audio.setPan(v, i % 2 ? -1.0f : 1.0f);
        }
        m.audio.stop(v, 0);
        for (int i = 0; i < 4 && m.audio.playing(v); i++)
        {
            m.mix(480, l, r);
        }
        NX_EXPECT(v && !m.audio.playing(v) && m.finished == 1);
    }
    freeSound(tone);
}
