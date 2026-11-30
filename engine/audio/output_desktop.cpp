#include "audio/audio.h"
#include "base/memory.h"

extern "C"
{
    int nx_device_start(void (*mix)(short* stereo, unsigned int frames, void* user), void* user, unsigned int rate, int steady);
    void nx_device_stop(void);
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
                if (m_started)
                {
                    nx_device_stop();
                    m_started = nx_device_start(m_mix, m_user, kMixRate, 0) != 0;
                }
                return true;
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
            }

            const char* name() const override { return m_started ? nx_device_name() : "stopped"; }

        private:
            bool m_started = false;
            bool m_listening = false;
            Mix m_mix = nullptr;
            void* m_user = nullptr;
        };
    }

    AudioOutput* createAudioOutput()
    {
        return create<DesktopAudioOutput>(MemTag::Audio);
    }
}
