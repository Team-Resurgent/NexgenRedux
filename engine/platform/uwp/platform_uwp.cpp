#include "gpu/d3d11/uwp_window.h"
#include "platform/windows/platform_windows.h"
#include "base/log.h"
#include "base/thread.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Devices.Input.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Media.SpeechSynthesis.h>
#include <winrt/Windows.Storage.FileProperties.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.Display.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Text.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <stdio.h>
#include <string.h>

#include <vector>

// The app's own main, which its build renames: here the system calls us, not the other way round.
int nxAppMain(int argc, char** argv);

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Graphics::Display;
using namespace winrt::Windows::System;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::ViewManagement;
namespace gaming = winrt::Windows::Gaming::Input;

namespace nx
{
    namespace
    {
        class PlatformUwp final : public PlatformWindows
        {
        public:
            ~PlatformUwp() override
            {
                if (m_window)
                {
                    m_window.KeyDown(m_keyDown);
                    m_window.CharacterReceived(m_typed);
                    m_window.KeyUp(m_keyUp);
                    m_window.PointerMoved(m_pointerMoved);
                    m_window.PointerPressed(m_pointerPressed);
                    m_window.PointerReleased(m_pointerReleased);
                    m_window.PointerWheelChanged(m_wheel);
                    winrt::Windows::Devices::Input::MouseDevice::GetForCurrentView().MouseMoved(m_mouseMoved);
                    winrt::Windows::ApplicationModel::DataTransfer::Clipboard::ContentChanged(m_clipChanged);
                    m_window.Activated(m_activated);
                    m_window.Closed(m_closed);
                    m_window.VisibilityChanged(m_shown);
                    SystemNavigationManager::GetForCurrentView().BackRequested(m_back);
                }
                CoreApplication::Suspending(m_suspending);
                CoreApplication::Resuming(m_resuming);
            }

            bool init()
            {
                const hstring base = Package::Current().InstalledLocation().Path();
                const hstring saves = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path();
                // Left, the system puts the app to sleep, and it is frozen as soon as this returns: what must be kept is
                // written now. The dispatcher doesn't return until the app is woken again.
                m_suspending = CoreApplication::Suspending([this](const IInspectable&, const SuspendingEventArgs&)
                {
                    if (m_sleeper)
                    {
                        m_sleeper(m_sleeperUser, true);
                    }
                });
                m_resuming = CoreApplication::Resuming([this](const IInspectable&, const IInspectable&)
                {
                    if (m_sleeper)
                    {
                        m_sleeper(m_sleeperUser, false);
                    }
                });
                return setFolders(base.c_str(), saves.c_str());
            }

            bool openWindow(const WindowDesc& desc) override
            {
                m_window = CoreWindow::GetForCurrentThread();
                if (!m_window)
                {
                    return false;
                }
                // On a television, the whole screen: nothing important is drawn at its edges.
                const ApplicationView view = ApplicationView::GetForCurrentView();
                view.SetDesiredBoundsMode(ApplicationViewBoundsMode::UseCoreWindow);
                view.TryResizeView({ static_cast<float>(desc.width), static_cast<float>(desc.height) });

                const auto key = [this](const KeyEventArgs& args, bool down)
                {
                    m_input.press(translateKey(static_cast<u32>(args.VirtualKey())), down);
                };
                m_keyDown = m_window.KeyDown([key](const CoreWindow&, const KeyEventArgs& args) { key(args, true); });
                m_keyUp = m_window.KeyUp([key](const CoreWindow&, const KeyEventArgs& args) { key(args, false); });
                m_typed = m_window.CharacterReceived([this](const CoreWindow&, const CharacterReceivedEventArgs& args)
                {
                    m_input.type(args.KeyCode());
                });
                const auto pointer = [this](const CoreWindow&, const PointerEventArgs& args)
                {
                    const auto point = args.CurrentPoint();
                    const float scale = pixelScale();
                    const float x = point.Position().X * scale, y = point.Position().Y * scale;
                    // A finger is a touch, and the mouse too, as Windows makes one on the desktop.
                    if (point.PointerDevice().PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Touch)
                    {
                        m_input.touch(point.PointerId(), x, y, point.IsInContact());
                    }
                    m_input.hasMouse = true;
                    m_input.mouseX = x;
                    m_input.mouseY = y;
                    const auto properties = point.Properties();
                    m_input.pressButton(0, properties.IsLeftButtonPressed());
                    m_input.pressButton(1, properties.IsRightButtonPressed());
                    m_input.pressButton(2, properties.IsMiddleButtonPressed());
                    m_input.pressButton(3, properties.IsXButton1Pressed());
                    m_input.pressButton(4, properties.IsXButton2Pressed());
                };
                m_pointerMoved = m_window.PointerMoved(pointer);
                m_pointerPressed = m_window.PointerPressed(pointer);
                m_pointerReleased = m_window.PointerReleased(pointer);
                m_wheel = m_window.PointerWheelChanged([this](const CoreWindow&, const PointerEventArgs& args)
                {
                    const auto properties = args.CurrentPoint().Properties();
                    (properties.IsHorizontalMouseWheel() ? m_input.wheelX : m_input.wheel) += static_cast<float>(properties.MouseWheelDelta()) / 120.0f;
                });
                // How far the mouse moves, even with the pointer hidden and held (lockMouse), for looking about.
                m_mouseMoved = winrt::Windows::Devices::Input::MouseDevice::GetForCurrentView().MouseMoved(
                    [this](const winrt::Windows::Devices::Input::MouseDevice&, const winrt::Windows::Devices::Input::MouseEventArgs& args)
                {
                    m_input.turnX += static_cast<float>(args.MouseDelta().X);
                    m_input.turnY += static_cast<float>(args.MouseDelta().Y);
                });
                m_activated = m_window.Activated([this](const CoreWindow&, const WindowActivatedEventArgs& args)
                {
                    m_focused = args.WindowActivationState() != CoreWindowActivationState::Deactivated;
                    if (!m_focused)
                    {
                        // Key-ups go elsewhere from here on, so nothing may stay held.
                        m_input.releaseAll();
                    }
                    else
                    {
                        readClipboard();   // it may have changed meanwhile, and can only be read now
                    }
                    showPointer();   // a held pointer is let go while the window is left
                });
                m_clipChanged = winrt::Windows::ApplicationModel::DataTransfer::Clipboard::ContentChanged([this](const IInspectable&, const IInspectable&) { readClipboard(); });
                m_closed = m_window.Closed([this](const CoreWindow&, const CoreWindowEventArgs&) { m_quit = true; });
                m_visible = m_window.Visible();
                m_shown = m_window.VisibilityChanged([this](const CoreWindow&, const VisibilityChangedEventArgs& args) { m_visible = args.Visible(); });
                // B is a button like any other, not a way out of the app.
                m_back = SystemNavigationManager::GetForCurrentView().BackRequested([](const IInspectable&, const BackRequestedEventArgs& args) { args.Handled(true); });

                m_native.window = reinterpret_cast<::IUnknown*>(get_abi(m_window));
                m_native.user = this;
                m_native.size = [](void* self, u32& width, u32& height) { static_cast<PlatformUwp*>(self)->pixelSize(width, height); };
                m_window.Activate();
                m_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
                return true;
            }

            void* nativeWindow() override { return m_window ? &m_native : nullptr; }
            bool focused() const override { return m_focused; }
            float dpiScale() override { return m_window ? pixelScale() : 1.0f; }

            // The system's pointer: its shapes, hidden, or hidden and held for looking about (the mouse's movement still
            // comes, as turnX and turnY). It can't be a picture: the engine draws that, with this one hidden.
            void setPointer(PointerShape shape) override
            {
                m_shape = shape;
                showPointer();
            }
            void hidePointer(bool hide) override
            {
                m_pointerHidden = hide;
                showPointer();
            }
            void lockMouse(bool on) override
            {
                m_wantLocked = on;
                showPointer();
            }

            // Read as it changes, as UWP gives it only by waiting, which its window's thread may not do.
            bool clipboard(std::string& text) override
            {
                const Lock hold(m_clipLock);
                text = m_clip;
                return true;
            }
            bool setClipboard(const char* text) override
            {
                try
                {
                    winrt::Windows::ApplicationModel::DataTransfer::DataPackage package;
                    package.SetText(winrt::to_hstring(text ? text : ""));
                    winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
                }
                catch (const winrt::hresult_error&)
                {
                    return false;   // not while another app has focus
                }
                const Lock hold(m_clipLock);
                m_clip = text ? text : "";
                return true;
            }

            bool pumpEvents() override
            {
                m_input.settle();
                if (m_window)
                {
                    m_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
                }
                // A deletion on the system's keyboard is a press of Backspace, one each time round.
                const size_t back = static_cast<size_t>(Key::Backspace);
                if (m_pressingBack)
                {
                    m_input.keys[back] = false;
                    m_pressingBack = false;
                }
                else if (m_backspaces > 0)
                {
                    m_input.keys[back] = true;
                    m_pressingBack = true;
                    m_backspaces--;
                }
                readPads();
                return !m_quit;
            }

            void rumble(u32 pad, float heavy, float light) override
            {
                if (pad < kMaxPads)
                {
                    m_motors[pad].LeftMotor = heavy;
                    m_motors[pad].RightMotor = light;
                    shake(pad);
                }
            }

            void rumbleTriggers(u32 pad, float left, float right) override
            {
                if (pad < kMaxPads)
                {
                    m_motors[pad].LeftTrigger = left;
                    m_motors[pad].RightTrigger = right;
                    shake(pad);
                }
            }

            // --- The system's keyboard: an edit context of our own, told of nothing but what is typed ---

            void showKeyboard(bool on) override
            {
                using namespace winrt::Windows::UI::Text::Core;
                if (!m_window)
                {
                    return;
                }
                if (!m_edit)
                {
                    m_edit = CoreTextServicesManager::GetForCurrentView().CreateEditContext();
                    m_edit.InputScope(CoreTextInputScope::Text);
                    m_edit.InputPaneDisplayPolicy(CoreTextInputPaneDisplayPolicy::Manual);
                    m_edit.TextRequested([](const CoreTextEditContext&, const CoreTextTextRequestedEventArgs& args) { args.Request().Text(L""); });
                    m_edit.SelectionRequested([](const CoreTextEditContext&, const CoreTextSelectionRequestedEventArgs& args) { args.Request().Selection({ 0, 0 }); });
                    m_edit.TextUpdating([this](const CoreTextEditContext&, const CoreTextTextUpdatingEventArgs& args)
                    {
                        // What was there is taken away a letter at a time, then what replaces it typed.
                        const CoreTextRange range = args.Range();
                        m_backspaces += range.EndCaretPosition > range.StartCaretPosition ? range.EndCaretPosition - range.StartCaretPosition : 0;
                        for (const wchar_t c : args.Text())
                        {
                            m_input.type(static_cast<u32>(c));
                        }
                    });
                }
                const auto pane = InputPane::GetForCurrentView();
                if (on)
                {
                    m_edit.NotifyFocusEnter();
                    pane.TryShow();
                }
                else
                {
                    pane.TryHide();
                    m_edit.NotifyFocusLeave();
                }
            }
            // What it covers, from the bottom of the window, in pixels: the pane's own rectangle is in the view's units.
            float keyboardCover() override
            {
                if (!m_window || !m_edit)
                {
                    return 0;
                }
                const auto covered = InputPane::GetForCurrentView().OccludedRect();
                if (covered.Height <= 0)
                {
                    return 0;
                }
                const float bottom = m_window.Bounds().Height, top = covered.Y < bottom ? covered.Y : bottom;
                const double scale = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel();
                return static_cast<float>((bottom - top) * scale);
            }

            // --- Sleep ---

            void onSleep(SleepHandler handler, void* user) override
            {
                m_sleeper = handler;
                m_sleeperUser = user;
            }

            // --- The system's pickers, waited for while the window goes on taking its events ---

            std::string chooseFile(const char*, const char* kinds, bool save, const char* suggested) override
            {
                using namespace winrt::Windows::Storage::Pickers;
                try
                {
                    std::vector<hstring> endings = endingsOf(kinds);
                    if (save)
                    {
                        const std::string name = suggested ? suggested : "";
                        const size_t dot = name.rfind('.');
                        if (endings.empty())
                        {
                            endings.push_back(winrt::to_hstring(dot != std::string::npos ? name.substr(dot) : std::string(".dat")));
                        }
                        FileSavePicker picker;
                        picker.FileTypeChoices().Insert(L"File", winrt::single_threaded_vector<hstring>(std::move(endings)));
                        picker.SuggestedFileName(winrt::to_hstring(dot != std::string::npos ? name.substr(0, dot) : name));
                        const auto file = waitFor(picker.PickSaveFileAsync());
                        if (!file)
                        {
                            return {};
                        }
                        m_chosenFile = file;
                        return winrt::to_string(file.Name());
                    }
                    FileOpenPicker picker;
                    for (const hstring& e : endings)
                    {
                        picker.FileTypeFilter().Append(e);
                    }
                    if (endings.empty())
                    {
                        picker.FileTypeFilter().Append(L"*");
                    }
                    const auto file = waitFor(picker.PickSingleFileAsync());
                    return file ? bringIn(file) : std::string();
                }
                catch (const winrt::hresult_error&)
                {
                    return {};
                }
            }

            bool writeChosen(const void* data, size_t size) override
            {
                if (!m_chosenFile)
                {
                    return false;
                }
                try
                {
                    const u8* bytes = static_cast<const u8*>(data);
                    waitFor(winrt::Windows::Storage::FileIO::WriteBytesAsync(m_chosenFile, winrt::array_view<const u8>(bytes, bytes + size)));
                    return true;
                }
                catch (const winrt::hresult_error&)
                {
                    return false;
                }
            }

            std::vector<std::string> chooseFolder(const char*) override
            {
                using namespace winrt::Windows::Storage::Pickers;
                std::vector<std::string> names;
                try
                {
                    FolderPicker picker;
                    picker.FileTypeFilter().Append(L"*");
                    const auto folder = waitFor(picker.PickSingleFolderAsync());
                    if (!folder)
                    {
                        return names;
                    }
                    for (const auto& file : waitFor(folder.GetFilesAsync()))
                    {
                        const std::string name = names.size() < 1024 ? bringIn(file) : std::string();
                        if (!name.empty())
                        {
                            names.push_back(name);
                        }
                    }
                }
                catch (const winrt::hresult_error&)
                {
                }
                return names;
            }

            const InputState& input() const override { return m_input; }
            bool visible() const override { return m_visible; }

            u64 totalMemory() override { return MemoryManager::AppMemoryUsageLimit(); }

            u64 freeMemory() override
            {
                const u64 used = MemoryManager::AppMemoryUsage();
                const u64 limit = MemoryManager::AppMemoryUsageLimit();
                return limit > used ? limit - used : 0;
            }

            const char* name() const override { return m_xbox ? "Xbox" : "Windows UWP"; }

            // --- The system's own: battery, staying awake, notices, a voice ---

            int padBattery(u32 pad) const override
            {
                const auto pads = gaming::Gamepad::Gamepads();
                if (pad >= pads.Size())
                {
                    return -1;
                }
                const auto report = pads.GetAt(pad).TryGetBatteryReport();
                if (!report || !report.RemainingCapacityInMilliwattHours() || !report.FullChargeCapacityInMilliwattHours())
                {
                    return -1;
                }
                const int full = report.FullChargeCapacityInMilliwattHours().Value();
                return full > 0 ? report.RemainingCapacityInMilliwattHours().Value() * 100 / full : -1;
            }

            void keepAwake(bool on) override
            {
                if (!m_display)
                {
                    m_display = winrt::Windows::System::Display::DisplayRequest();
                }
                if (on && !m_awake)
                {
                    m_display.RequestActive();
                }
                else if (!on && m_awake)
                {
                    m_display.RequestRelease();
                }
                m_awake = on;
            }

            bool notify(const char* title, const char* text) override
            {
                using namespace winrt::Windows::UI::Notifications;
                const auto xml = ToastNotificationManager::GetTemplateContent(ToastTemplateType::ToastText02);
                const auto lines = xml.GetElementsByTagName(L"text");
                lines.GetAt(0).AppendChild(xml.CreateTextNode(winrt::to_hstring(title ? title : "")));
                lines.GetAt(1).AppendChild(xml.CreateTextNode(winrt::to_hstring(text ? text : "")));
                ToastNotificationManager::CreateToastNotifier().Show(ToastNotification(xml));
                return true;
            }

            bool say(const char* text) override
            {
                using namespace winrt::Windows::Media;
                if (!m_voice)
                {
                    m_voice = SpeechSynthesis::SpeechSynthesizer();
                    m_player = Playback::MediaPlayer();
                }
                m_player.Pause();
                // Made into sound in the background, then played as it comes.
                auto made = m_voice.SynthesizeTextToStreamAsync(winrt::to_hstring(text ? text : ""));
                made.Completed([player = m_player](const auto& done, AsyncStatus status)
                {
                    if (status == AsyncStatus::Completed)
                    {
                        const auto stream = done.GetResults();
                        player.Source(winrt::Windows::Media::Core::MediaSource::CreateFromStream(stream, stream.ContentType()));
                        player.Play();
                    }
                });
                return true;
            }

            void stopSaying() override
            {
                if (m_player)
                {
                    m_player.Pause();
                }
            }

        private:
            // "png;jpg" as the pickers take them: ".png", ".jpg".
            static std::vector<hstring> endingsOf(const char* kinds)
            {
                std::vector<hstring> endings;
                std::string one;
                for (const char* c = kinds ? kinds : "";; c++)
                {
                    if (*c == ';' || *c == 0)
                    {
                        if (!one.empty())
                        {
                            endings.push_back(winrt::to_hstring("." + one));
                        }
                        one.clear();
                        if (*c == 0)
                        {
                            break;
                        }
                    }
                    else
                    {
                        one += *c;
                    }
                }
                return endings;
            }

            // The window goes on taking its events until it is done: the pickers are the system's, on this thread.
            template <typename Async>
            auto waitFor(const Async& async)
            {
                while (async.Status() == AsyncStatus::Started)
                {
                    m_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
                    Sleep(5);
                }
                return async.GetResults();
            }

            // A chosen file copied in as the player's own, under a name that is the same on every machine: "own:name".
            std::string bringIn(const winrt::Windows::Storage::StorageFile& file)
            {
                using namespace winrt::Windows::Storage;
                std::string name;
                for (const wchar_t c : file.Name())
                {
                    name += plainLetter(c < 128 ? static_cast<char>(c) : '_');
                }
                if (name.empty() || name.size() > 60 || name[0] == '.' || waitFor(file.GetBasicPropertiesAsync()).Size() > 64ull * 1024 * 1024)
                {
                    NX_WARN("a file that was chosen is too large, or its name won't do");
                    return {};
                }
                const StorageFolder own = waitFor(ApplicationData::Current().LocalFolder().CreateFolderAsync(L"own", CreationCollisionOption::OpenIfExists));
                waitFor(file.CopyAsync(own, winrt::to_hstring(name), NameCollisionOption::ReplaceExisting));
                return "own:" + name;
            }

            void shake(u32 pad)
            {
                const auto pads = gaming::Gamepad::Gamepads();
                if (pad < pads.Size())
                {
                    pads.GetAt(pad).Vibration(m_motors[pad]);
                }
            }

            void showPointer()
            {
                if (!m_window)
                {
                    return;
                }
                if (m_pointerHidden || (m_wantLocked && m_focused))
                {
                    m_window.PointerCursor(nullptr);
                    return;
                }
                static constexpr CoreCursorType kShapes[] = { CoreCursorType::Arrow, CoreCursorType::Hand, CoreCursorType::IBeam,
                    CoreCursorType::Cross, CoreCursorType::Wait, CoreCursorType::SizeAll, CoreCursorType::SizeWestEast,
                    CoreCursorType::SizeNorthSouth, CoreCursorType::UniversalNo };
                static_assert(sizeof(kShapes) / sizeof(kShapes[0]) == static_cast<size_t>(PointerShape::Count));
                const size_t i = static_cast<size_t>(m_shape);
                m_window.PointerCursor(CoreCursor(kShapes[i < static_cast<size_t>(PointerShape::Count) ? i : 0], 0));
            }

            void readClipboard()
            {
                try
                {
                    using namespace winrt::Windows::ApplicationModel::DataTransfer;
                    const DataPackageView content = Clipboard::GetContent();
                    if (!content.Contains(StandardDataFormats::Text()))
                    {
                        const Lock hold(m_clipLock);
                        m_clip.clear();
                        return;
                    }
                    content.GetTextAsync().Completed([this](const IAsyncOperation<hstring>& reading, AsyncStatus status)
                    {
                        if (status == AsyncStatus::Completed)
                        {
                            const std::string text = winrt::to_string(reading.GetResults());
                            const Lock hold(m_clipLock);
                            m_clip = text;
                        }
                    });
                }
                catch (const winrt::hresult_error&)
                {
                    // not while another app has focus: read when the window has it again
                }
            }

            float pixelScale() const
            {
                return static_cast<float>(DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel());
            }

            void pixelSize(u32& width, u32& height)
            {
                const Rect bounds = m_window.Bounds();
                const float scale = pixelScale();
                width = static_cast<u32>(bounds.Width * scale + 0.5f);
                height = static_cast<u32>(bounds.Height * scale + 0.5f);
            }

            void readPads()
            {
                const auto pads = gaming::Gamepad::Gamepads();
                const u32 count = pads.Size() < kMaxPads ? pads.Size() : kMaxPads;
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    Gamepad pad;
                    pad.connected = i < count;
                    // A pad works only while the window is in front.
                    if (pad.connected && m_focused)
                    {
                        static const struct { gaming::GamepadButtons mask; Button button; } map[] = {
                            { gaming::GamepadButtons::DPadUp, Button::Up }, { gaming::GamepadButtons::DPadDown, Button::Down },
                            { gaming::GamepadButtons::DPadLeft, Button::Left }, { gaming::GamepadButtons::DPadRight, Button::Right },
                            { gaming::GamepadButtons::Menu, Button::Start }, { gaming::GamepadButtons::View, Button::Back },
                            { gaming::GamepadButtons::LeftThumbstick, Button::LeftStick }, { gaming::GamepadButtons::RightThumbstick, Button::RightStick },
                            { gaming::GamepadButtons::A, Button::A }, { gaming::GamepadButtons::B, Button::B },
                            { gaming::GamepadButtons::X, Button::X }, { gaming::GamepadButtons::Y, Button::Y },
                            { gaming::GamepadButtons::LeftShoulder, Button::LeftShoulder }, { gaming::GamepadButtons::RightShoulder, Button::RightShoulder },
                        };
                        const gaming::GamepadReading reading = pads.GetAt(i).GetCurrentReading();
                        for (const auto& m : map)
                        {
                            if ((reading.Buttons & m.mask) == m.mask)
                            {
                                pad.buttons |= 1u << static_cast<u32>(m.button);
                            }
                        }
                        pad.leftX = removeDeadZone(static_cast<float>(reading.LeftThumbstickX));
                        pad.leftY = removeDeadZone(static_cast<float>(reading.LeftThumbstickY));
                        pad.rightX = removeDeadZone(static_cast<float>(reading.RightThumbstickX));
                        pad.rightY = removeDeadZone(static_cast<float>(reading.RightThumbstickY));
                        pad.leftTrigger = static_cast<float>(reading.LeftTrigger);
                        pad.rightTrigger = static_cast<float>(reading.RightTrigger);
                    }
                    m_input.pads[i] = pad;
                    m_input.namePad(i, pad.connected ? "Xbox controller" : "");
                }
            }

            CoreWindow m_window{ nullptr };
            UwpWindow m_native;
            InputState m_input;
            event_token m_keyDown, m_keyUp, m_typed, m_pointerMoved, m_pointerPressed, m_pointerReleased, m_wheel, m_activated, m_closed, m_back;
            const bool m_xbox = winrt::Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily() == L"Windows.Xbox";
            bool m_focused = true;
            bool m_quit = false;
            event_token m_mouseMoved, m_clipChanged;
            PointerShape m_shape = PointerShape::Arrow;
            bool m_pointerHidden = false, m_wantLocked = false;
            Mutex m_clipLock;
            std::string m_clip;   // the system's clipboard, as last read
            winrt::Windows::System::Display::DisplayRequest m_display{ nullptr };
            bool m_awake = false;
            winrt::Windows::Media::SpeechSynthesis::SpeechSynthesizer m_voice{ nullptr };
            winrt::Windows::Media::Playback::MediaPlayer m_player{ nullptr };
            gaming::GamepadVibration m_motors[kMaxPads] = {};
            winrt::Windows::UI::Text::Core::CoreTextEditContext m_edit{ nullptr };
            int m_backspaces = 0;
            bool m_pressingBack = false;
            winrt::Windows::Storage::StorageFile m_chosenFile{ nullptr };
            event_token m_suspending, m_resuming;
            SleepHandler m_sleeper = nullptr;
            void* m_sleeperUser = nullptr;
            event_token m_shown;
            bool m_visible = true;
        };

        // The log goes to a file, as there is no console: LocalState\nexgen.log.
        void openLog()
        {
            const hstring folder = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path();
            // Shared, so it can be read while the app runs.
            FILE* file = _wfreopen((folder + L"\\nexgen.log").c_str(), L"w", stdout);
            if (file)
            {
                setvbuf(file, nullptr, _IONBF, 0);
            }
        }

        struct View : implements<View, IFrameworkView>
        {
            void Initialize(const CoreApplicationView& view)
            {
                // Run() isn't called until the view is activated.
                view.Activated([](const CoreApplicationView&, const IActivatedEventArgs&) { CoreWindow::GetForCurrentThread().Activate(); });
            }

            void SetWindow(const CoreWindow&) {}
            void Load(const hstring&) {}
            void Uninitialize() {}

            void Run()
            {
                openLog();
                char program[] = "showcase";
                char* argv[] = { program };
                nxAppMain(1, argv);
            }
        };

        struct ViewSource : implements<ViewSource, IFrameworkViewSource>
        {
            IFrameworkView CreateView() { return make<View>(); }
        };
    }

    Platform* createPlatform()
    {
        PlatformUwp* platform = create<PlatformUwp>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}

int __stdcall WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    init_apartment();
    CoreApplication::Run(make<nx::ViewSource>());
    return 0;
}
