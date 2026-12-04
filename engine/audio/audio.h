#pragma once

#include "audio/effects.h"
#include "base/types.h"

#include <atomic>

namespace nx
{
    constexpr u32 kMixRate = 48000;

    enum class SoundKind : u8
    {
        Pcm,    // samples in memory: short effects
        Adpcm,  // cooked: a quarter of the size, decoded while playing
        Ogg,    // compressed in memory, decoded while playing
        Tracker,  // MOD or XM, its patterns played while playing
        Stream  // made as it plays, by a video: its data is a SoundStream
    };

    // Samples written as they are made and played as they come, from one thread to the other. Silence while none
    // have come; the end once it is over and all have been played.
    struct SoundStream
    {
        i16* samples = nullptr;   // capacity frames, interleaved in the sound's channels
        u32 capacity = 0;
        u32 channels = 2;
        std::atomic<u32> written{ 0 };  // frames, ever
        std::atomic<u32> read{ 0 };
        std::atomic<bool> over{ false };
        std::atomic<u32> skip{ 0 };     // played from here at least: what was written before it is left out

        u32 waiting() const { return written.load(std::memory_order_acquire) - read.load(std::memory_order_acquire); }
        u32 room() const { return capacity - waiting(); }
        // As many as there is room for.
        u32 write(const i16* frames, u32 count);
        // Leaves out what has been written and not played, as the one playing it comes to it.
        void flush() { skip.store(written.load(std::memory_order_relaxed), std::memory_order_release); }
    };

    // A loaded sound. Shared by every voice that plays it, and never changed after loading.
    struct SoundData
    {
        SoundKind kind = SoundKind::Pcm;
        u32 channels = 0;  // 1 or 2
        u32 rate = 0;
        u32 frames = 0;    // 0 if not known without decoding it all
        u8* data = nullptr;  // from memAlloc
        size_t bytes = 0;
    };

    // Takes a whole file: WAV, Ogg Vorbis, MOD, XM or cooked (MP3 and FLAC are made into these by the cook tool). WAV becomes samples; the others stay as they
    // are. nullptr if it can't be read. Free with freeSound.
    SoundData* loadSound(const u8* file, size_t size);
    void freeSound(SoundData* sound);

    enum class Bus : u8 { Effects, Music, Interface, Count };

    struct SoundDecoder;

    struct Voice
    {
        u32 value = 0;
        explicit operator bool() const { return value != 0; }
    };

    struct PlayOptions
    {
        float volume = 1;
        float pan = 0;    // -1 left to 1 right
        float pitch = 1;
        bool loop = false;
        float loopStart = 0, loopEnd = 0;   // seconds: where a loop goes back to, and from (0, the end)
        Bus bus = Bus::Effects;
        u8 priority = 128;  // a higher one may take the voice of a lower one
        float fadeIn = 0;   // seconds
    };

    class AudioOutput
    {
    public:
        using Mix = void (*)(i16* stereo, u32 frames, void* user);

        virtual ~AudioOutput() = default;
        // Starts calling mix from its own thread.
        virtual bool start(Mix mix, void* user) = 0;
        virtual void stop() = 0;
        virtual const char* name() const = 0;
        // Once a frame, on the game thread, while started: a chance to notice that it has stopped by itself (a device
        // unplugged) and to play on another, or on a clock, so that mixing never stops for good.
        virtual void tend() {}

        // The microphone: listened to from now, or not. False where there is none.
        virtual bool listen(bool on) { (void)on; return false; }
        // What it has heard since last asked, -1 to 1, one channel, up to so many; and how many of them a second.
        virtual u32 heard(float* into, u32 most) { (void)into; (void)most; return 0; }
        virtual u32 hearingRate() const { return 0; }

        // What there is to play on, or listen to: up to most names, how many there are.
        virtual u32 devices(bool microphone, char (*names)[128], u32 most) { (void)microphone; (void)names; (void)most; return 0; }
        // Played on, or listened to, from now: by name, "" for the system's own. False where it can't choose.
        virtual bool choose(bool microphone, const char* name) { (void)microphone; (void)name; return false; }
        virtual const char* chosen(bool microphone) const { (void)microphone; return ""; }
    };

    // The platform's sound, or one that plays nothing. Release with nx::destroy.
    AudioOutput* createAudioOutput();
    // Runs its own clock when timed; otherwise only when someone calls Audio::mix.
    AudioOutput* createNullAudioOutput(bool timed);

    // Plays sounds on a fixed number of voices. The game thread sends commands; the mixing thread owns
    // everything that plays. Neither ever waits for the other, and nothing is allocated while mixing.
    class Audio : NonCopyable
    {
    public:
        static constexpr u32 kVoices = 32;

        ~Audio() { shutdown(); }

        // Takes ownership of the output.
        bool init(AudioOutput* output);
        void shutdown();

        // Called when a voice is done with a sound it was given, on the game thread, from update().
        using Finished = void (*)(void* owner, void* user);
        void onFinished(Finished callback, void* user);

        // Once a frame.
        void update();

        // Put to sleep, as when the app goes behind another: nothing is played or listened to until woken, and then
        // both go on as they were. For the platform's sleep handler.
        void suspend(bool asleep);
        bool suspended() const { return m_suspended; }

        // --- The microphone ---

        // Listening from now, or not: false where there is none.
        bool listen(bool on);
        bool listening() const { return m_listening; }
        // How loud it is now, 0 to 1.
        float hearingLevel() const { return m_hearingLevel; }
        u32 hearingRate() const { return m_output ? m_output->hearingRate() : 0; }
        AudioOutput* output() { return m_output; }
        // What it has heard since last asked, oldest first, up to so many: its last ten seconds are kept.
        u32 takeHeard(float* into, u32 most);

        // The sound must stay loaded until the finished callback gives back its owner. No voice if
        // all are busy with more important things.
        Voice play(const SoundData& sound, void* owner, const PlayOptions& options);
        // The same for a sound that is the owner's own, such as a video's: free(owner) is called, from update(), once
        // nothing plays it any more, instead of the finished callback. No voice leaves it to the caller.
        Voice playOwn(const SoundData& sound, void* owner, void (*free)(void*), const PlayOptions& options);
        void stop(Voice voice, float fadeOut);
        void setVolume(Voice voice, float volume, float seconds);
        void setPan(Voice voice, float pan);
        void setPitch(Voice voice, float pitch);
        void setPaused(Voice voice, bool paused);
        // To so many seconds in, at once; not a stream, and a tracker's song only to its start.
        void seek(Voice voice, float seconds);
        // Loops it between two points in seconds (an end of 0 is the sound's end) from now; loop false plays on to the end.
        void setLoop(Voice voice, bool loop, float start, float end);
        bool playing(Voice voice) const;
        // Seconds into the sound.
        float position(Voice voice) const;

        // Filters, reverb and echo for everything on a bus, gliding there over so many seconds.
        void setEffects(Bus bus, const BusEffectSettings& settings, float seconds);
        const BusEffectSettings& effects(Bus bus) const { return m_effectSettings[static_cast<size_t>(bus)]; }
        // Every bus back to none.
        void clearEffects(float seconds);

        void setBusVolume(Bus bus, float volume);
        float busVolume(Bus bus) const { return m_busVolume[static_cast<size_t>(bus)]; }
        void setMasterVolume(float volume);
        float masterVolume() const { return m_master; }

        // Stops voices that a screen started, when it closes. Pauses them while it is covered.
        void setGroup(u32 group) { m_group = group; }
        u32 group() const { return m_group; }
        void stopGroup(u32 group, float fadeOut);
        // A voice that no screen owns: it plays on as screens open and close, until it is stopped. The one kept before
        // fades out. A game's music, across its menus.
        void keep(Voice voice);
        Voice kept() const { return slotOf(m_kept) ? m_kept : Voice{}; }
        void pauseGroup(u32 group, bool paused);

        u32 voicesInUse() const;
        u32 voicesRefused() const { return m_refused; }
        // How loud the output has been lately, 0 to 1.
        float level() const { return m_level.load(std::memory_order_relaxed); }
        // Strength of one of 32 frequency bands, low to high, 0 to 1.
        float spectrum(u32 band);
        // One of the last 512 output samples, -1 to 1, oldest first.
        float wave(u32 index);

        const char* outputName() const { return m_output ? m_output->name() : "none"; }

        // Mixes the next frames. Called by the output's thread; public for tests.
        void mix(i16* stereo, u32 frames);

    private:
        struct Channel;  // the mixing thread's side of a voice
        struct Command;

        // The game thread's side of a voice.
        struct Slot
        {
            u32 generation = 1;
            bool used = false;
            u8 priority = 0;
            u32 group = 0;
            float startVolume = 0;
            double started = 0;
            void* owner = nullptr;
            void (*free)(void*) = nullptr;   // the owner's, for a sound of its own
            std::atomic<u32> finished{ 0 };   // the generation that has finished
            std::atomic<u32> positionMs{ 0 };
            std::atomic<SoundDecoder*> retired{ nullptr };  // closed by the game thread, as it frees memory
        };

        static constexpr u32 kCommands = 256;
        static constexpr u32 kHistory = 2048;

        Slot* slotOf(Voice voice);
        const Slot* slotOf(Voice voice) const;
        bool send(const Command& command);
        // Sent now, or kept in order and sent from update() once there is room: for what mustn't be lost.
        bool sendSoon(const Command& command);
        void sendBacklog();
        void run(const Command& command);
        void mixChannel(u32 index, float* buffer, u32 frames);
        void analyse();

        AudioOutput* m_output = nullptr;
        // What the microphone has heard, its last ten seconds round and round, and how loud the latest of it was.
        float* m_heard = nullptr;
        u32 m_heardSize = 0, m_heardStart = 0, m_heardCount = 0;
        bool m_listening = false;
        bool m_suspended = false;
        float m_hearingLevel = 0;
        Slot m_slots[kVoices];
        Channel* m_channels = nullptr;
        Command* m_commands = nullptr;
        std::atomic<u32> m_commandsWritten{ 0 };
        std::atomic<u32> m_commandsRead{ 0 };
        // The game thread's: those that didn't fit, oldest first.
        Command* m_backlog = nullptr;
        u32 m_backlogCount = 0;

        float m_busVolume[static_cast<size_t>(Bus::Count)] = { 1, 1, 1 };
        float m_master = 1;
        // The mixing thread's copies, which glide so a change doesn't click.
        float m_busNow[static_cast<size_t>(Bus::Count)] = { 1, 1, 1 };
        float m_busGoal[static_cast<size_t>(Bus::Count)] = { 1, 1, 1 };
        float m_masterNow = 1, m_masterGoal = 1;

        // Each bus is mixed by itself, through its effects, and then with the others.
        BusEffects m_busEffects[static_cast<size_t>(Bus::Count)];
        float* m_busMix = nullptr;
        // The game thread's: what was asked for, and the memory it made for reverb and echo, which mixing borrows.
        BusEffectSettings m_effectSettings[static_cast<size_t>(Bus::Count)];
        ReverbMemory* m_reverbMemory[static_cast<size_t>(Bus::Count)] = {};
        EchoMemory* m_echoMemory[static_cast<size_t>(Bus::Count)] = {};
        WaverMemory* m_waverMemory[static_cast<size_t>(Bus::Count)] = {};

        std::atomic<i16>* m_history = nullptr;  // mono, for analysis only
        std::atomic<u32> m_historyAt{ 0 };
        std::atomic<float> m_level{ 0 };
        float m_bands[32] = {};
        float m_wave[512] = {};
        u32 m_analyse = 0;  // frames left to, since someone last asked

        Finished m_finished = nullptr;
        void* m_finishedUser = nullptr;
        u32 m_group = 0;
        Voice m_kept;
        u32 m_refused = 0;
        u64 m_clock = 0;
    };
}
