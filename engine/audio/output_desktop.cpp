#include "audio/audio.h"
#include "base/log.h"
#include "base/memory.h"

extern "C"
{
    int nx_device_start(void (*mix)(short* stereo, unsigned int frames, void* user), void* user, unsigned int rate, int steady);
    void nx_device_stop(void);
    int nx_device_lost(void);
    const char* nx_device_name(void);
    int nx_capture_start(unsigned int rate);
    void nx_capture_stop(void);
    unsigned int nx_capture_take(float* into, unsigned int most);
    unsigned int nx_device_list(int capture, char* names, unsigned int size, unsigned int most);
    void nx_device_choose(int capture, const char* name);
    const char* nx_device_chosen(int capture);
}

namespace nx
{
    namespace
    {
        class DesktopAudioOutput final : public AudioOutput
        {
        public:
            ~DesktopAudioOutput() override { stop(); }

            bool start(Mix mix, void* user) override
            {
                m_mix = mix;
                m_user = user;
                m_started = nx_device_start(mix, user, kMixRate, 0) != 0;
                return m_started;
            }

            bool listen(bool on) override
            {
                m_listening = false;
                if (!on)
                {
                    nx_capture_stop();
                    return true;
                }
                m_listening = nx_capture_start(kMixRate) != 0;
                return m_listening;
            }

            u32 devices(bool microphone, char (*names)[128], u32 most) override { return nx_device_list(microphone ? 1 : 0, &names[0][0], 128, most); }

            // The one chosen, at once: what plays, or listens, stopped and begun again on it.
            bool choose(bool microphone, const char* name) override
            {
                nx_device_choose(microphone ? 1 : 0, name);
                if (microphone)
                {
                    if (m_listening)
                    {
                        nx_capture_stop();
                        m_listening = nx_capture_start(kMixRate) != 0;
                    }
                    return true;
                }
                if (m_started || m_silent)
                {
                    if (m_started)
                    {
                        nx_device_stop();
                    }
                    begin();
                }
                return true;
            }

            // One unplugged stops by itself. Then it plays on the system's own, as the one chosen isn't there any more.
            void tend() override
            {
                if (m_started && nx_device_lost())
                {
                    NX_WARN("audio: the sound device stopped; playing on another");
                    nx_device_stop();
                    begin();
                }
            }

            const char* chosen(bool microphone) const override { return nx_device_chosen(microphone ? 1 : 0); }

            u32 heard(float* into, u32 most) override { return nx_capture_take(into, most); }
            u32 hearingRate() const override { return kMixRate; }

            void stop() override
            {
                nx_capture_stop();
                if (m_started)
                {
                    m_started = false;
                    nx_device_stop();  // returns once its thread has finished with us
                }
                silent(false);
            }

            const char* name() const override { return m_started ? nx_device_name() : m_silent ? m_silent->name() : "stopped"; }

        private:
            // Played on again: on the one chosen if it is there, else the system's own; if neither starts, on a clock
            // that plays nothing, so that sounds still finish and are given back and new ones can be played.
            void begin()
            {
                silent(false);   // never two of them mixing at once
                m_started = nx_device_start(m_mix, m_user, kMixRate, 0) != 0;
                if (!m_started)
                {
                    NX_WARN("audio: no sound device would start; playing nothing");
                    silent(true);
                }
            }

            void silent(bool on)
            {
                if (on && m_silent == nullptr)
                {
                    m_silent = createNullAudioOutput(true);
                    if (m_silent && !m_silent->start(m_mix, m_user))
                    {
                        destroy(m_silent);
                        m_silent = nullptr;
                    }
                }
                else if (!on && m_silent)
                {
                    m_silent->stop();
                    destroy(m_silent);
                    m_silent = nullptr;
                }
            }

            bool m_started = false;
            bool m_listening = false;
            Mix m_mix = nullptr;
            void* m_user = nullptr;
            AudioOutput* m_silent = nullptr;  // the clock that plays nothing, while no device will
        };
    }

    AudioOutput* createAudioOutput()
    {
        return create<DesktopAudioOutput>(MemTag::Audio);
    }
}
