#include "audio/audio.h"
#include "base/log.h"
#include "base/memory.h"
#include "base/thread.h"

#include <xtl.h>
#include <xvoice.h>

#include <string.h>

namespace nx
{
    namespace
    {
        constexpr DWORD kChunks = 4;
        constexpr DWORD kChunkFrames = 1024;  // 21 ms
        constexpr DWORD kChunkBytes = kChunkFrames * 4;

        // One looping hardware buffer in four parts. A thread fills the part after the one being played.
        class XboxAudioOutput final : public AudioOutput
        {
        public:
            ~XboxAudioOutput() override { stop(); }

            bool start(Mix mix, void* user) override
            {
                m_mix = mix;
                m_user = user;
                if (FAILED(DirectSoundCreate(nullptr, &m_sound, nullptr)))
                {
                    NX_ERROR("DirectSoundCreate failed");
                    return false;
                }
                WAVEFORMATEX format = {};
                format.wFormatTag = WAVE_FORMAT_PCM;
                format.nChannels = 2;
                format.nSamplesPerSec = kMixRate;
                format.wBitsPerSample = 16;
                format.nBlockAlign = 4;
                format.nAvgBytesPerSec = kMixRate * 4;
                DSBUFFERDESC desc = {};
                desc.dwSize = sizeof(desc);
                desc.dwBufferBytes = kChunkBytes * kChunks;
                desc.lpwfxFormat = &format;
                if (FAILED(m_sound->CreateSoundBuffer(&desc, &m_buffer, nullptr)))
                {
                    NX_ERROR("no sound buffer");
                    return false;
                }
                void* memory = nullptr;
                DWORD bytes = 0;
                if (FAILED(m_buffer->Lock(0, kChunkBytes * kChunks, &memory, &bytes, nullptr, nullptr, 0)))
                {
                    return false;
                }
                memset(memory, 0, bytes);
                m_buffer->Unlock(memory, bytes, nullptr, 0);
                // The hardware's default leaves headroom for sixty-four voices; there is only this one.
                m_buffer->SetHeadroom(0);
                if (FAILED(m_buffer->Play(0, 0, DSBPLAY_LOOPING)))
                {
                    return false;
                }
                m_running.store(true);
                m_thread = startThread([](void* self) { static_cast<XboxAudioOutput*>(self)->run(); }, this, ThreadPriority::Audio);
                return static_cast<bool>(m_thread);
            }

            void stop() override
            {
                m_running.store(false);
                if (m_thread)
                {
                    joinThread(m_thread);
                    m_thread = {};
                }
                if (m_buffer)
                {
                    m_buffer->Stop();
                    m_buffer->Release();
                    m_buffer = nullptr;
                }
                if (m_sound)
                {
                    m_sound->Release();
                    m_sound = nullptr;
                }
            }

            const char* name() const override { return "DirectSound"; }

        private:
            void run()
            {
                DWORD filled = 0;
                while (m_running.load())
                {
                    DirectSoundDoWork();
                    DWORD play = 0, write = 0;
                    if (SUCCEEDED(m_buffer->GetCurrentPosition(&play, &write)))
                    {
                        // Everything except the part being played, up to the one before it.
                        const DWORD playing = play / kChunkBytes % kChunks;
                        while (filled != playing)
                        {
                            void* memory = nullptr;
                            DWORD bytes = 0;
                            if (FAILED(m_buffer->Lock(filled * kChunkBytes, kChunkBytes, &memory, &bytes, nullptr, nullptr, 0)))
                            {
                                break;
                            }
                            m_mix(static_cast<i16*>(memory), bytes / 4, m_user);
                            m_buffer->Unlock(memory, bytes, nullptr, 0);
                            filled = (filled + 1) % kChunks;
                        }
                    }
                    sleepMilliseconds(4);
                }
            }

            // The Communicator's microphone, on whichever controller has one, 16,000 a second: packets given to it to
            // fill, read as they come back, and given again.
            static constexpr u32 kMicRate = 16000, kMicPackets = 4, kMicFrames = kMicRate / 50;

            bool listen(bool on) override
            {
                m_wantsMic = on;
                if (!on)
                {
                    closeMic();
                    return true;
                }
                return openMic();
            }

            bool openMic()
            {
                if (m_mic)
                {
                    return true;
                }
                const DWORD present = XGetDevices(XDEVICE_TYPE_VOICE_MICROPHONE);
                DWORD port = 0;
                while (port < 4 && !(present & (1u << port)))
                {
                    port++;
                }
                if (port == 4)
                {
                    return false;
                }
                WAVEFORMATEX format = {};
                format.wFormatTag = WAVE_FORMAT_PCM;
                format.nChannels = 1;
                format.nSamplesPerSec = kMicRate;
                format.wBitsPerSample = 16;
                format.nBlockAlign = 2;
                format.nAvgBytesPerSec = kMicRate * 2;
                if (FAILED(XVoiceCreateMediaObject(XDEVICE_TYPE_VOICE_MICROPHONE, port, kMicPackets, &format, &m_mic)))
                {
                    m_mic = nullptr;
                    return false;
                }
                for (u32 i = 0; i < kMicPackets; i++)
                {
                    give(i);
                }
                m_nextPacket = 0;
                return true;
            }

            void give(u32 i)
            {
                XMEDIAPACKET packet = {};
                packet.pvBuffer = m_micData[i];
                packet.dwMaxSize = sizeof(m_micData[i]);
                packet.pdwCompletedSize = &m_micDone[i];
                packet.pdwStatus = &m_micStatus[i];
                m_micStatus[i] = static_cast<DWORD>(XMEDIAPACKET_STATUS_PENDING);
                if (FAILED(m_mic->Process(nullptr, &packet)))
                {
                    m_micStatus[i] = static_cast<DWORD>(XMEDIAPACKET_STATUS_FAILURE);
                }
            }

            void closeMic()
            {
                if (m_mic)
                {
                    m_mic->Flush();
                    m_mic->Release();
                    m_mic = nullptr;
                }
            }

            u32 heard(float* into, u32 most) override
            {
                if (m_mic == nullptr && (!m_wantsMic || !openMic()))
                {
                    return 0;
                }
                u32 taken = 0;
                // In the order they were given: each that has come back, read and given again.
                while (taken + kMicFrames <= most && m_micStatus[m_nextPacket] != static_cast<DWORD>(XMEDIAPACKET_STATUS_PENDING))
                {
                    const u32 i = m_nextPacket;
                    if (m_micStatus[i] != static_cast<DWORD>(XMEDIAPACKET_STATUS_SUCCESS))
                    {
                        // Taken out: tried again later.
                        closeMic();
                        break;
                    }
                    const u32 frames = m_micDone[i] / 2 < kMicFrames ? m_micDone[i] / 2 : kMicFrames;
                    for (u32 f = 0; f < frames; f++)
                    {
                        into[taken++] = static_cast<float>(m_micData[i][f]) / 32768.0f;
                    }
                    give(i);
                    m_nextPacket = (m_nextPacket + 1) % kMicPackets;
                }
                return taken;
            }

            u32 hearingRate() const override { return kMicRate; }

            XMediaObject* m_mic = nullptr;
            bool m_wantsMic = false;
            short m_micData[kMicPackets][kMicFrames];
            DWORD m_micDone[kMicPackets] = {};
            DWORD m_micStatus[kMicPackets] = {};
            u32 m_nextPacket = 0;

            LPDIRECTSOUND m_sound = nullptr;
            LPDIRECTSOUNDBUFFER m_buffer = nullptr;
            Mix m_mix = nullptr;
            void* m_user = nullptr;
            ThreadHandle m_thread;
            std::atomic<bool> m_running{ false };
        };
    }

    AudioOutput* createAudioOutput()
    {
        return create<XboxAudioOutput>(MemTag::Audio);
    }
}
