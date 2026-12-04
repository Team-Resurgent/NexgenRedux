#include "platform/xdk/platform_xdk.h"
#include "base/log.h"

#include "platform/machines.h"

#include <xtl.h>

#include <stdio.h>

// The Xbox 360: XInput for pads and keyboards, the title's own disc or folder (game:) for media.
namespace nx
{
    namespace
    {
        // Goes to the debug output, which a dev kit or Xenia shows.
        void debugSink(LogLevel level, const char* message)
        {
            static const char* const names[] = { "info", "warn", "error" };
            char line[1024];
            snprintf(line, sizeof(line), "[%s] %s\n", names[static_cast<int>(level)], message);
            OutputDebugStringA(line);
        }

        class PlatformXbox360 final : public PlatformXdk
        {
        public:
            // Saves go beside the title until the package on the hard disk is open.
            PlatformXbox360() : PlatformXdk("game:\\media", "game:\\saves", kAnySize) {}

            bool init()
            {
                setLogSink(debugSink);
                mountSaves();
                return true;
            }

            // Saves go in a package of the title's own on the hard disk, seen as save:. Opened for the first player if
            // one is signed in, or for nobody.
            bool moveSaves(u32 device) override
            {
                if (device == 0)
                {
                    return false;
                }
                if (m_mounted)
                {
                    XContentFlush("save", nullptr);
                    XContentClose("save", nullptr);
                    m_mounted = false;
                }
                m_device = device;
                mountSaves();
                return m_mounted;
            }

            void mountSaves()
            {
                XCONTENT_DATA content = {};
                content.DeviceID = m_device;  // the hard disk, unless the player chose another
                content.dwContentType = XCONTENTTYPE_SAVEDGAME;
                const wchar_t* shown = L"Nexgen Redux";
                for (u32 i = 0; shown[i] && i + 1 < XCONTENT_MAX_DISPLAYNAME_LENGTH; i++)
                {
                    content.szDisplayName[i] = shown[i];
                }
                snprintf(content.szFileName, sizeof(content.szFileName), "nexgen");
                for (const DWORD user : { DWORD(0), DWORD(XUSER_INDEX_NONE) })
                {
                    const DWORD result = XContentCreate(user, "save", &content, XCONTENTFLAG_OPENALWAYS, nullptr, nullptr, nullptr);
                    if (result == ERROR_SUCCESS)
                    {
                        m_saves = "save:";
                        m_mounted = true;
                        return;
                    }
                    if (user == XUSER_INDEX_NONE)
                    {
                        NX_WARN("saves: no package on the hard disk (%lu)", static_cast<unsigned long>(result));
                    }
                }
                // Beside the title, where that can be written.
                CreateDirectoryA("game:\\saves", nullptr);
            }

            // What is written is kept once the package is flushed.
            void savesChanged() override
            {
                if (m_mounted)
                {
                    XContentFlush("save", nullptr);
                }
            }

            // There is one screen, and the GPU device owns it.
            bool openWindow(const WindowDesc&) override { return true; }
            void* nativeWindow() override { return nullptr; }

            bool pumpEvents() override
            {
                for (DWORD i = 0; i < kMaxPads; i++)
                {
                    m_input.pads[i] = readPad(i);
                    m_input.namePad(i, m_input.pads[i].connected ? "Xbox 360 controller" : "");
                }
                m_input.settle();
                readKeyboard();
                return true;
            }

            static Key keyOf(WORD vk)
            {
                if (vk >= 'A' && vk <= 'Z')
                {
                    return static_cast<Key>(static_cast<u32>(Key::A) + (vk - 'A'));
                }
                if (vk >= '0' && vk <= '9')
                {
                    return static_cast<Key>(static_cast<u32>(Key::Num0) + (vk - '0'));
                }
                switch (vk)
                {
                case VK_UP: return Key::Up;
                case VK_DOWN: return Key::Down;
                case VK_LEFT: return Key::Left;
                case VK_RIGHT: return Key::Right;
                case VK_SPACE: return Key::Space;
                case VK_RETURN: return Key::Enter;
                case VK_ESCAPE: return Key::Escape;
                case VK_TAB: return Key::Tab;
                case VK_BACK: return Key::Backspace;
                case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return Key::Shift;
                case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return Key::Control;
                default: return Key::None;
                }
            }

            // A USB keyboard, or the chatpad on a controller.
            void readKeyboard()
            {
                XINPUT_KEYSTROKE stroke;
                for (u32 n = 0; n < 32 && XInputGetKeystroke(XUSER_INDEX_ANY, XINPUT_FLAG_KEYBOARD, &stroke) == ERROR_SUCCESS; n++)
                {
                    const bool up = (stroke.Flags & XINPUT_KEYSTROKE_KEYUP) != 0;
                    xbox360::noteKeystroke(stroke.Flags);
                    const Key key = keyOf(stroke.VirtualKey);
                    m_input.press(key, !up);
                    if (!up && stroke.Unicode)
                    {
                        m_input.type(stroke.Unicode);
                    }
                }
            }

            void rumble(u32 pad, float heavy, float light) override
            {
                XINPUT_VIBRATION motors = {};
                motors.wLeftMotorSpeed = static_cast<WORD>(heavy * 65535);
                motors.wRightMotorSpeed = static_cast<WORD>(light * 65535);
                XInputSetState(pad, &motors);
            }

            const InputState& input() const override { return m_input; }

            bool setSaveFolder(const char* path) override
            {
                CreateDirectoryA(path, nullptr);
                return PlatformXdk::setSaveFolder(path);
            }

            float refreshRate() override
            {
                XVIDEO_MODE mode = {};
                XGetVideoMode(&mode);
                return mode.RefreshRate > 1 ? mode.RefreshRate : 60.0f;
            }
            const char* name() const override { return "Xbox 360"; }
            u32 processors() override { return 6; }   // three cores of two threads

            std::string locale() override
            {
                static const char* const kLanguages[] = { "", "en", "ja", "de", "fr", "es", "it", "ko", "zh-Hant", "pt", "zh-Hans", "pl", "ru" };
                const DWORD language = XGetLanguage();
                return language < sizeof(kLanguages) / sizeof(kLanguages[0]) ? kLanguages[language] : "";
            }

        private:
            static Gamepad readPad(DWORD index)
            {
                Gamepad pad;
                XINPUT_STATE state;
                if (XInputGetState(index, &state) != ERROR_SUCCESS)
                {
                    return pad;
                }
                pad.connected = true;
                const auto set = [&](bool down, Button button)
                {
                    if (down)
                    {
                        pad.buttons |= 1u << static_cast<u32>(button);
                    }
                };
                const WORD b = state.Gamepad.wButtons;
                set(b & XINPUT_GAMEPAD_DPAD_UP, Button::Up);
                set(b & XINPUT_GAMEPAD_DPAD_DOWN, Button::Down);
                set(b & XINPUT_GAMEPAD_DPAD_LEFT, Button::Left);
                set(b & XINPUT_GAMEPAD_DPAD_RIGHT, Button::Right);
                set(b & XINPUT_GAMEPAD_START, Button::Start);
                set(b & XINPUT_GAMEPAD_BACK, Button::Back);
                set(b & XINPUT_GAMEPAD_LEFT_THUMB, Button::LeftStick);
                set(b & XINPUT_GAMEPAD_RIGHT_THUMB, Button::RightStick);
                set(b & XINPUT_GAMEPAD_A, Button::A);
                set(b & XINPUT_GAMEPAD_B, Button::B);
                set(b & XINPUT_GAMEPAD_X, Button::X);
                set(b & XINPUT_GAMEPAD_Y, Button::Y);
                set(b & XINPUT_GAMEPAD_LEFT_SHOULDER, Button::LeftShoulder);
                set(b & XINPUT_GAMEPAD_RIGHT_SHOULDER, Button::RightShoulder);
                pad.leftTrigger = state.Gamepad.bLeftTrigger / 255.0f;
                pad.rightTrigger = state.Gamepad.bRightTrigger / 255.0f;
                pad.leftX = removeDeadZone(state.Gamepad.sThumbLX / 32767.0f);
                pad.leftY = removeDeadZone(state.Gamepad.sThumbLY / 32767.0f);
                pad.rightX = removeDeadZone(state.Gamepad.sThumbRX / 32767.0f);
                pad.rightY = removeDeadZone(state.Gamepad.sThumbRY / 32767.0f);
                return pad;
            }

            u32 m_device = 1;
            bool m_mounted = false;
            InputState m_input;
        };
    }

    Platform* createPlatform()
    {
        PlatformXbox360* platform = create<PlatformXbox360>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}
