#include "platform/windows/platform_windows.h"
#include "base/log.h"
#include "input/pad_mapping.h"
#include "platform/machines.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <sapi.h>
#include <xinput.h>

#include "platform/windows/wide.h"

#include <string.h>
#include <wchar.h>

#include <vector>

namespace nx
{
    namespace
    {
        constexpr wchar_t kWindowClass[] = L"NexgenWindow";

        // --- Gamepads that aren't XInput's: a PlayStation pad and the like, as raw HID, through hid.dll's parser, which
        // is loaded when the first is seen. Which of its buttons and axes is which comes from input/pad_mapping. ---

        struct HidCaps   // HIDP_CAPS
        {
            USHORT usage, usagePage, inputLength, outputLength, featureLength, reserved[17];
            USHORT links, inputButtonCaps, inputValueCaps, inputIndices, outputButtonCaps, outputValueCaps, outputIndices, featureButtonCaps, featureValueCaps, featureIndices;
        };

        struct HidValueCaps   // HIDP_VALUE_CAPS
        {
            USHORT usagePage;
            UCHAR reportId;
            BOOLEAN isAlias;
            USHORT bitField, linkCollection, linkUsage, linkUsagePage;
            BOOLEAN isRange, isStringRange, isDesignatorRange, isAbsolute, hasNull;
            UCHAR reserved;
            USHORT bitSize, reportCount, reserved2[5];
            ULONG unitsExp, units;
            LONG logicalMin, logicalMax, physicalMin, physicalMax;
            USHORT usageMin, usageMax, stringMin, stringMax, designatorMin, designatorMax, indexMin, indexMax;   // usageMin is the usage, if not a range
        };

        using HidGetCaps = LONG(WINAPI*)(void*, HidCaps*);
        using HidGetValueCaps = LONG(WINAPI*)(int, HidValueCaps*, USHORT*, void*);
        using HidGetUsages = LONG(WINAPI*)(int, USHORT, USHORT, USHORT*, ULONG*, void*, char*, ULONG);
        using HidGetUsageValue = LONG(WINAPI*)(int, USHORT, USHORT, USHORT, ULONG*, void*, char*, ULONG);
        constexpr LONG kHidOk = 0x00110000;

        struct Hid
        {
            HMODULE library = nullptr;
            HidGetCaps getCaps = nullptr;
            HidGetValueCaps getValueCaps = nullptr;
            HidGetUsages getUsages = nullptr;
            HidGetUsageValue getUsageValue = nullptr;
            bool tried = false;

            bool ready()
            {
                if (!tried)
                {
                    tried = true;
                    library = LoadLibraryW(L"hid.dll");
                    if (library)
                    {
                        getCaps = reinterpret_cast<HidGetCaps>(reinterpret_cast<void*>(GetProcAddress(library, "HidP_GetCaps")));
                        getValueCaps = reinterpret_cast<HidGetValueCaps>(reinterpret_cast<void*>(GetProcAddress(library, "HidP_GetValueCaps")));
                        getUsages = reinterpret_cast<HidGetUsages>(reinterpret_cast<void*>(GetProcAddress(library, "HidP_GetUsages")));
                        getUsageValue = reinterpret_cast<HidGetUsageValue>(reinterpret_cast<void*>(GetProcAddress(library, "HidP_GetUsageValue")));
                    }
                }
                return getCaps && getValueCaps && getUsages && getUsageValue;
            }
        };

        struct HidPad
        {
            HANDLE device = nullptr;
            std::vector<char> parsed;   // the device's own description of its reports
            struct Value
            {
                USHORT page, usage;
                LONG low, high;
                USHORT bits;
                int axis;      // which of RawPad's axes, or -1
                int hat;       // which of its hats, or -1
            };
            std::vector<Value> values;
            const PadMapping* mapping = nullptr;
            RawPad raw;
        };

        class PlatformWin32 final : public PlatformWindows
        {
        public:
            ~PlatformWin32() override
            {
                // The notices' icon beside the clock, which would otherwise stay there after the game is gone.
                if (m_noticeIcon)
                {
                    NOTIFYICONDATAW icon = {};
                    icon.cbSize = sizeof(icon);
                    icon.hWnd = m_window;
                    icon.uID = 1;
                    Shell_NotifyIconW(NIM_DELETE, &icon);
                }
                if (m_voice)
                {
                    m_voice->Release();
                }
                if (m_window)
                {
                    DestroyWindow(m_window);
                }
                UnregisterClassW(kWindowClass, GetModuleHandleW(nullptr));
            }

            bool init()
            {
                SetConsoleOutputCP(CP_UTF8);
                SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
                wchar_t base[kMaxPath];
                const DWORD length = GetModuleFileNameW(nullptr, base, kMaxPath);
                wchar_t* slash = length && length < kMaxPath ? wcsrchr(base, L'\\') : nullptr;
                wchar_t saves[kMaxPath];
                const DWORD found = GetEnvironmentVariableW(L"LOCALAPPDATA", saves, kMaxPath);
                if (slash == nullptr || found == 0 || found >= kMaxPath || wcscat_s(saves, L"\\Nexgen") != 0)
                {
                    NX_ERROR("cannot find the program's folder");
                    return false;
                }
                *slash = 0;
                return setFolders(base, saves);
            }

            bool openWindow(const WindowDesc& desc) override
            {
                WNDCLASSEXW wc = {};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = windowProc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // the arrow
                // The program's own, from app/nexgen.rc, when it has one.
                wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
                wc.hIconSm = wc.hIcon;
                wc.lpszClassName = kWindowClass;
                RegisterClassExW(&wc);

                wchar_t title[256] = L"";
                MultiByteToWideChar(CP_UTF8, 0, desc.title, -1, title, 256);

                RECT rect = { 0, 0, static_cast<LONG>(desc.width), static_cast<LONG>(desc.height) };
                AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
                m_window = CreateWindowExW(0, kWindowClass, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                    rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, this);
                if (m_window == nullptr)
                {
                    NX_ERROR("CreateWindow failed (%lu)", GetLastError());
                    return false;
                }
                // Windows makes a window no bigger than the screen as it is made. A hidden one, which is drawn to be
                // recorded, is given the size asked for: its frames must be the size the recorder reads.
                m_hidden = desc.hidden;
                if (m_hidden)
                {
                    SetWindowPos(m_window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
                DragAcceptFiles(m_window, TRUE);
                applyTitleBar();   // dark, if the system's apps are
                // How far the mouse moves, as it is told, whatever the pointer does.
                RAWINPUTDEVICE devices[3] = {};
                devices[0].usUsagePage = 1;
                devices[0].usUsage = 2;   // the mouse
                devices[0].hwndTarget = m_window;
                for (int i = 1; i < 3; i++)
                {
                    devices[i].usUsagePage = 1;
                    devices[i].usUsage = static_cast<USHORT>(i == 1 ? 4 : 5);   // joysticks and gamepads
                    devices[i].dwFlags = RIDEV_DEVNOTIFY;
                    devices[i].hwndTarget = m_window;
                }
                RegisterRawInputDevices(devices, 3, sizeof(RAWINPUTDEVICE));
                if (!desc.hidden)
                {
                    ShowWindow(m_window, SW_SHOW);
                }
                return true;
            }

            void* nativeWindow() override { return m_window; }

            // --- The system's own: dialogs, notices, staying awake, a voice, batteries ---

            std::string chooseFile(const char* title, const char* kinds, bool save, const char* suggested) override
            {
                // "Pictures (*.png;*.jpg)", then the pattern, then the end, as the dialog takes them.
                std::wstring patterns, filter;
                for (const wchar_t c : windows::wide(kinds))
                {
                    patterns += patterns.empty() || patterns.back() == L';' ? std::wstring(L"*.") + c : std::wstring(1, c);
                }
                filter = patterns.empty() ? std::wstring(L"All\0*.*\0", 8) : patterns + L'\0' + patterns + L'\0';
                filter += L'\0';
                wchar_t path[kMaxPath] = L"";
                wcsncpy_s(path, windows::wide(suggested).c_str(), _TRUNCATE);
                const std::wstring heading = windows::wide(title);
                OPENFILENAMEW how = {};
                how.lStructSize = sizeof(how);
                how.hwndOwner = m_window;
                how.lpstrFilter = filter.c_str();
                how.lpstrFile = path;
                how.nMaxFile = kMaxPath;
                how.lpstrTitle = heading.c_str();
                how.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);
                if (!(save ? GetSaveFileNameW(&how) : GetOpenFileNameW(&how)))
                {
                    return {};
                }
                if (save)
                {
                    m_chosen = path;
                    const wchar_t* last = wcsrchr(path, L'\\');
                    char name[kMaxPath * 3] = "";
                    WideCharToMultiByte(CP_UTF8, 0, last ? last + 1 : path, -1, name, sizeof(name), nullptr, nullptr);
                    return name;
                }
                const std::string name = keepOwn(path, false);
                return name.empty() ? std::string() : "own:" + name;
            }

            std::vector<std::string> chooseFolder(const char* title) override
            {
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                IFileOpenDialog* dialog = nullptr;
                if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
                {
                    return {};
                }
                DWORD how = 0;
                dialog->GetOptions(&how);
                dialog->SetOptions(how | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                dialog->SetTitle(windows::wide(title).c_str());
                std::vector<std::string> names;
                IShellItem* item = nullptr;
                wchar_t* path = nullptr;
                if (SUCCEEDED(dialog->Show(m_window)) && SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                {
                    names = keepFolder(path);
                    CoTaskMemFree(path);
                }
                if (item)
                {
                    item->Release();
                }
                dialog->Release();
                return names;
            }

            bool writeChosen(const void* data, size_t size) override
            {
                if (m_chosen.empty())
                {
                    return false;
                }
                const HANDLE file = CreateFileW(m_chosen.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file == INVALID_HANDLE_VALUE)
                {
                    return false;
                }
                DWORD put = 0;
                const bool fine = WriteFile(file, data, static_cast<DWORD>(size), &put, nullptr) && put == size;
                CloseHandle(file);
                return fine;
            }

            bool notify(const char* title, const char* text) override
            {
                // A balloon from an icon of the game's own beside the clock, which Windows shows as a notice.
                NOTIFYICONDATAW icon = {};
                icon.cbSize = sizeof(icon);
                icon.hWnd = m_window;
                icon.uID = 1;
                icon.uFlags = NIF_INFO | NIF_ICON | NIF_TIP;
                icon.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(m_window, GCLP_HICON));
                icon.dwInfoFlags = NIIF_NONE;
                wcsncpy_s(icon.szTip, windows::wide(title).c_str(), _TRUNCATE);
                wcsncpy_s(icon.szInfoTitle, windows::wide(title).c_str(), _TRUNCATE);
                wcsncpy_s(icon.szInfo, windows::wide(text).c_str(), _TRUNCATE);
                if (!m_noticeIcon)
                {
                    m_noticeIcon = Shell_NotifyIconW(NIM_ADD, &icon) != FALSE;
                    return m_noticeIcon;
                }
                return Shell_NotifyIconW(NIM_MODIFY, &icon) != FALSE;
            }

            void keepAwake(bool on) override { SetThreadExecutionState(on ? ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : ES_CONTINUOUS); }

            bool say(const char* text) override
            {
                if (m_voice == nullptr)
                {
                    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                    if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&m_voice))))
                    {
                        m_voice = nullptr;
                        return false;
                    }
                }
                return SUCCEEDED(m_voice->Speak(windows::wide(text).c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr));
            }

            void stopSaying() override
            {
                if (m_voice)
                {
                    m_voice->Speak(L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
                }
            }

            int padBattery(u32 pad) const override
            {
                XINPUT_BATTERY_INFORMATION info = {};
                if (pad >= 4 || !m_xinput[pad] || XInputGetBatteryInformation(pad, BATTERY_DEVTYPE_GAMEPAD, &info) != ERROR_SUCCESS ||
                    info.BatteryType == BATTERY_TYPE_WIRED || info.BatteryType == BATTERY_TYPE_DISCONNECTED || info.BatteryType == BATTERY_TYPE_UNKNOWN)
                {
                    return -1;
                }
                static const int levels[4] = { 5, 30, 65, 100 };
                return levels[info.BatteryLevel & 3];
            }

            bool pumpEvents() override
            {
                m_input.settle();
                MSG message;
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    if (message.message == WM_QUIT)
                    {
                        m_quit = true;
                    }
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                readPads();
                keepMouse();
                return !m_quit;
            }

            const InputState& input() const override { return m_input; }

            // Every monitor, as Windows lists them.
            static std::vector<RECT> monitors()
            {
                std::vector<RECT> all;
                EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT rect, LPARAM user) -> BOOL {
                    reinterpret_cast<std::vector<RECT>*>(user)->push_back(*rect);
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&all));
                return all;
            }

            u32 displayCount() override
            {
                const size_t count = monitors().size();
                return count ? static_cast<u32>(count) : 1;
            }

            bool displaySize(u32 index, u32& width, u32& height) override
            {
                const std::vector<RECT> all = monitors();
                if (index >= all.size())
                {
                    return false;
                }
                width = static_cast<u32>(all[index].right - all[index].left);
                height = static_cast<u32>(all[index].bottom - all[index].top);
                return true;
            }

            u32 currentDisplay() override
            {
                MONITORINFO info = { sizeof(info) };
                if (m_window == nullptr || !GetMonitorInfoW(MonitorFromWindow(m_window, MONITOR_DEFAULTTONEAREST), &info))
                {
                    return 0;
                }
                const std::vector<RECT> all = monitors();
                for (size_t i = 0; i < all.size(); i++)
                {
                    if (EqualRect(&all[i], &info.rcMonitor))
                    {
                        return static_cast<u32>(i);
                    }
                }
                return 0;
            }

            float dpiScale() override
            {
                const UINT dpi = m_window ? GetDpiForWindow(m_window) : GetDpiForSystem();
                return dpi ? static_cast<float>(dpi) / 96.0f : 1.0f;
            }

            bool takeClose() override
            {
                const bool close = m_close;
                m_close = false;
                return close;
            }

            u64 totalMemory() override { return memory().ullTotalPhys; }
            u64 freeMemory() override { return memory().ullAvailPhys; }
            const char* name() const override { return "Windows"; }

            bool setFullscreen(bool on) override
            {
                if (m_window == nullptr || on == m_fullscreen)
                {
                    return m_window != nullptr;
                }
                if (on)
                {
                    // Without a border, over the whole of the monitor it is on: nothing changes mode, so it is quick to go in and out.
                    m_placement.length = sizeof(m_placement);
                    GetWindowPlacement(m_window, &m_placement);
                    MONITORINFO monitor = {};
                    monitor.cbSize = sizeof(monitor);
                    GetMonitorInfoW(MonitorFromWindow(m_window, MONITOR_DEFAULTTONEAREST), &monitor);
                    SetWindowLongPtrW(m_window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                    const RECT& r = monitor.rcMonitor;
                    SetWindowPos(m_window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
                }
                else
                {
                    SetWindowLongPtrW(m_window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
                    SetWindowPlacement(m_window, &m_placement);
                    SetWindowPos(m_window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
                }
                m_fullscreen = on;
                return true;
            }

            bool fullscreen() const override { return m_fullscreen; }

            void setTitle(const char* text) override
            {
                wchar_t title[256] = L"";
                MultiByteToWideChar(CP_UTF8, 0, text, -1, title, 256);
                if (m_window)
                {
                    SetWindowTextW(m_window, title);
                }
            }

            bool setTitleBar(const TitleBar& bar) override
            {
                m_titleBar = bar;
                return applyTitleBar();
            }

            // Through DWM, found when it is first wanted, so that the program starts where there is none to ask.
            bool applyTitleBar()
            {
                using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
                static SetAttribute set = []
                {
                    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
                    return dwm ? reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) : nullptr;
                }();
                if (m_window == nullptr || set == nullptr)
                {
                    return false;
                }
                const TitleBar& t = m_titleBar;
                const auto put = [&](DWORD what, DWORD value) { return SUCCEEDED(set(m_window, what, &value, sizeof(value))); };
                const auto colour = [](u32 rgb) -> DWORD { return rgb >= TitleBar::kNone ? rgb : ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF); };
                // DWMWA_USE_IMMERSIVE_DARK_MODE, 20, from Windows 10 2004 on; Windows 11 has the rest.
                bool done = put(20, t.dark < 0 ? windows::darkMode() : t.dark > 0);
                const bool coloured = t.back != TitleBar::kSystem || t.text != TitleBar::kSystem || t.border != TitleBar::kSystem;
                if (coloured || m_coloured)
                {
                    done = put(35, colour(t.back)) && done;    // DWMWA_CAPTION_COLOR
                    done = put(36, colour(t.text)) && done;    // DWMWA_TEXT_COLOR
                    done = put(34, colour(t.border)) && done;  // DWMWA_BORDER_COLOR
                    m_coloured = coloured;
                }
                if (t.corners != TitleBar::Corners::System || m_cornered)
                {
                    done = put(33, static_cast<DWORD>(t.corners)) && done;   // DWMWA_WINDOW_CORNER_PREFERENCE: 0 as it is, 1 square, 2 round, 3 small
                    m_cornered = t.corners != TitleBar::Corners::System;
                }
                if (t.backdrop != TitleBar::Backdrop::System || m_backed)
                {
                    done = put(38, static_cast<DWORD>(t.backdrop)) && done;  // DWMWA_SYSTEMBACKDROP_TYPE, Windows 11 22H2 on
                    m_backed = t.backdrop != TitleBar::Backdrop::System;
                }
                return done;
            }

            bool setWindowSize(u32 width, u32 height) override
            {
                if (m_window == nullptr || m_fullscreen || width < 64 || height < 64)
                {
                    return false;
                }
                RECT rect = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
                AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(m_window));
                ShowWindow(m_window, SW_RESTORE);
                return SetWindowPos(m_window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER) != 0;
            }

            void setPointer(PointerShape shape) override
            {
                static const WORD kShapes[] = { 32512, 32649, 32513, 32515, 32514, 32646, 32644, 32645, 32648 };   // IDC_ARROW and the rest
                m_shape = shape;
                m_pointer = LoadCursorW(nullptr, MAKEINTRESOURCEW(kShapes[static_cast<u32>(shape) < 9 ? static_cast<u32>(shape) : 0]));
                showPointerNow();
            }

            // A cursor of the picture: its colours and alpha, with a mask that hides nothing.
            bool movePointer(float x, float y) override
            {
                if (m_window == nullptr)
                {
                    return false;
                }
                POINT at = { static_cast<LONG>(x), static_cast<LONG>(y) };
                ClientToScreen(m_window, &at);
                return SetCursorPos(at.x, at.y) != 0;
            }

            // The window's own picture: big in the task bar and Alt+Tab, small on its title.
            bool setIcon(const u8* rgba, u32 width, u32 height) override
            {
                if (m_window == nullptr || rgba == nullptr || width == 0 || height == 0)
                {
                    return false;
                }
                BITMAPINFO info = {};
                info.bmiHeader.biSize = sizeof(info.bmiHeader);
                info.bmiHeader.biWidth = static_cast<LONG>(width);
                info.bmiHeader.biHeight = -static_cast<LONG>(height);   // top row first
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                HDC screen = GetDC(nullptr);
                HBITMAP colour = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                ReleaseDC(nullptr, screen);
                HBITMAP mask = CreateBitmap(static_cast<int>(width), static_cast<int>(height), 1, 1, nullptr);
                HICON made = nullptr;
                if (colour && mask && bits)
                {
                    u8* to = static_cast<u8*>(bits);
                    for (u32 i = 0; i < width * height; i++)
                    {
                        to[i * 4 + 0] = rgba[i * 4 + 2];
                        to[i * 4 + 1] = rgba[i * 4 + 1];
                        to[i * 4 + 2] = rgba[i * 4 + 0];
                        to[i * 4 + 3] = rgba[i * 4 + 3];
                    }
                    ICONINFO icon = {};
                    icon.fIcon = TRUE;
                    icon.hbmMask = mask;
                    icon.hbmColor = colour;
                    made = CreateIconIndirect(&icon);
                }
                if (colour) DeleteObject(colour);
                if (mask) DeleteObject(mask);
                if (made == nullptr)
                {
                    return false;
                }
                SendMessageW(m_window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(made));
                SendMessageW(m_window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(made));
                if (m_icon)
                {
                    DestroyIcon(m_icon);
                }
                m_icon = made;
                return true;
            }

            bool windowPlace(int& x, int& y) override
            {
                RECT r;
                if (m_window == nullptr || !GetWindowRect(m_window, &r))
                {
                    return false;
                }
                x = r.left;
                y = r.top;
                return true;
            }

            bool onScreen(int x, int y, u32 width, u32 height) const override
            {
                // Enough of its top to take hold of, on a monitor that is there.
                const RECT top = { x, y, x + static_cast<LONG>(width), y + 40 };
                return MonitorFromRect(&top, MONITOR_DEFAULTTONULL) != nullptr && height > 0;
            }

            bool setWindowPlace(int x, int y) override
            {
                if (m_window == nullptr || m_fullscreen)
                {
                    return false;
                }
                ShowWindow(m_window, SW_RESTORE);
                return SetWindowPos(m_window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER) != 0;
            }

            bool setMinimumSize(u32 width, u32 height) override
            {
                m_minWidth = width;
                m_minHeight = height;
                return m_window != nullptr;
            }

            bool setMaximised(bool on) override
            {
                if (m_window == nullptr || m_fullscreen)
                {
                    return false;
                }
                ShowWindow(m_window, on ? SW_MAXIMIZE : SW_RESTORE);
                return true;
            }

            bool maximised() const override { return m_window && IsZoomed(m_window); }

            float refreshRate() override
            {
                MONITORINFOEXW monitor = {};
                monitor.cbSize = sizeof(monitor);
                DEVMODEW mode = {};
                mode.dmSize = sizeof(mode);
                if (m_window && GetMonitorInfoW(MonitorFromWindow(m_window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                    EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
                {
                    return static_cast<float>(mode.dmDisplayFrequency);
                }
                return 0;
            }

            bool setPointerPicture(const u8* rgba, u32 width, u32 height, u32 hotX, u32 hotY) override
            {
                if (m_picture)
                {
                    DestroyIcon(m_picture);
                    m_picture = nullptr;
                }
                if (rgba == nullptr)
                {
                    setPointer(m_shape);
                    return true;
                }
                BITMAPINFO info = {};
                info.bmiHeader.biSize = sizeof(info.bmiHeader);
                info.bmiHeader.biWidth = static_cast<LONG>(width);
                info.bmiHeader.biHeight = -static_cast<LONG>(height);   // top row first
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                HDC screen = GetDC(nullptr);
                HBITMAP colour = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                ReleaseDC(nullptr, screen);
                HBITMAP mask = CreateBitmap(static_cast<int>(width), static_cast<int>(height), 1, 1, nullptr);
                if (colour && mask && bits)
                {
                    u8* to = static_cast<u8*>(bits);
                    for (u32 i = 0; i < width * height; i++)
                    {
                        to[i * 4 + 0] = rgba[i * 4 + 2];
                        to[i * 4 + 1] = rgba[i * 4 + 1];
                        to[i * 4 + 2] = rgba[i * 4 + 0];
                        to[i * 4 + 3] = rgba[i * 4 + 3];
                    }
                    ICONINFO icon = {};
                    icon.fIcon = FALSE;
                    icon.xHotspot = hotX;
                    icon.yHotspot = hotY;
                    icon.hbmMask = mask;
                    icon.hbmColor = colour;
                    m_picture = CreateIconIndirect(&icon);
                }
                if (colour) DeleteObject(colour);
                if (mask) DeleteObject(mask);
                if (m_picture == nullptr)
                {
                    return false;
                }
                m_pointer = m_picture;
                showPointerNow();
                return true;
            }

            // The pointer as it is chosen, at once if it is over the window.
            void showPointerNow()
            {
                POINT at;
                RECT inside;
                if (m_window && GetCursorPos(&at) && ScreenToClient(m_window, &at) && GetClientRect(m_window, &inside) && PtInRect(&inside, at) && !m_locked)
                {
                    SetCursor(m_pointer);
                }
            }

            bool focused() const override { return m_focused; }

            // A window that isn't shown, as for tests and pictures taken unattended, leaves the desktop alone.
            bool shown() const { return m_window && IsWindowVisible(m_window); }

            bool showMessage(const char* title, const char* text, bool question) override
            {
                if (!shown())
                {
                    return false;
                }
                wchar_t caption[256] = L"";
                wchar_t body[2048] = L"";
                MultiByteToWideChar(CP_UTF8, 0, title, -1, caption, 256);
                MultiByteToWideChar(CP_UTF8, 0, text, -1, body, 2048);
                const int answer = MessageBoxW(m_window, body, caption, question ? MB_YESNO | MB_ICONQUESTION : MB_OK | MB_ICONINFORMATION);
                return answer == IDYES || answer == IDOK;
            }

            bool clipboard(std::string& text) override
            {
                if (!shown())
                {
                    return false;
                }
                text = windows::clipboard();
                return true;
            }

            bool setClipboard(const char* text) override { return shown() && windows::setClipboard(text); }

        private:
            static MEMORYSTATUSEX memory()
            {
                MEMORYSTATUSEX status = {};
                status.dwLength = sizeof(status);
                GlobalMemoryStatusEx(&status);
                return status;
            }

            void readPads()
            {
                // Asking about an empty port is slow, so those are only looked at now and then.
                const double now = seconds();
                const bool look = now >= m_nextPadSearch;
                if (look)
                {
                    m_nextPadSearch = now + 1.0;
                }
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    if (!m_xinput[i] && !look)
                    {
                        continue;
                    }
                    Gamepad pad;
                    XINPUT_STATE state = {};
                    m_xinput[i] = false;
                    if (XInputGetState(i, &state) == ERROR_SUCCESS)
                    {
                        m_xinput[i] = true;
                        static const struct { WORD mask; Button button; } map[] = {
                            { XINPUT_GAMEPAD_DPAD_UP, Button::Up }, { XINPUT_GAMEPAD_DPAD_DOWN, Button::Down },
                            { XINPUT_GAMEPAD_DPAD_LEFT, Button::Left }, { XINPUT_GAMEPAD_DPAD_RIGHT, Button::Right },
                            { XINPUT_GAMEPAD_START, Button::Start }, { XINPUT_GAMEPAD_BACK, Button::Back },
                            { XINPUT_GAMEPAD_LEFT_THUMB, Button::LeftStick }, { XINPUT_GAMEPAD_RIGHT_THUMB, Button::RightStick },
                            { XINPUT_GAMEPAD_A, Button::A }, { XINPUT_GAMEPAD_B, Button::B },
                            { XINPUT_GAMEPAD_X, Button::X }, { XINPUT_GAMEPAD_Y, Button::Y },
                            { XINPUT_GAMEPAD_LEFT_SHOULDER, Button::LeftShoulder }, { XINPUT_GAMEPAD_RIGHT_SHOULDER, Button::RightShoulder },
                        };
                        pad.connected = true;
                        for (const auto& m : map)
                        {
                            if (state.Gamepad.wButtons & m.mask)
                            {
                                pad.buttons |= 1u << static_cast<u32>(m.button);
                            }
                        }
                        pad.leftX = removeDeadZone(state.Gamepad.sThumbLX / 32767.0f);
                        pad.leftY = removeDeadZone(state.Gamepad.sThumbLY / 32767.0f);
                        pad.rightX = removeDeadZone(state.Gamepad.sThumbRX / 32767.0f);
                        pad.rightY = removeDeadZone(state.Gamepad.sThumbRY / 32767.0f);
                        pad.leftTrigger = state.Gamepad.bLeftTrigger / 255.0f;
                        pad.rightTrigger = state.Gamepad.bRightTrigger / 255.0f;
                    }
                    // A pad works only while the window is in front.
                    if (!m_focused)
                    {
                        const bool connected = pad.connected;
                        pad = {};
                        pad.connected = connected;
                    }
                    m_input.pads[i] = pad;
                    m_input.namePad(i, pad.connected ? "Xbox controller" : "");
                }
                u32 slot = 0;
                for (HidPad& h : m_hidPads)
                {
                    while (slot < kMaxPads && m_xinput[slot])
                    {
                        slot++;
                    }
                    if (slot >= kMaxPads)
                    {
                        break;
                    }
                    Gamepad pad = mapPad(h.mapping ? *h.mapping : genericPadMapping(), h.raw);
                    if (!m_focused)
                    {
                        pad = {};
                        pad.connected = true;
                    }
                    m_input.namePad(slot, h.mapping ? h.mapping->name : "Gamepad");
                    m_input.pads[slot++] = pad;
                }
            }

            // A HID pad as it comes: what it is, whether XInput has it already, and how its reports are laid out.
            HidPad* hidPad(HANDLE device)
            {
                for (HidPad& h : m_hidPads)
                {
                    if (h.device == device)
                    {
                        return &h;
                    }
                }
                for (HANDLE seen : m_notPads)
                {
                    if (seen == device)
                    {
                        return nullptr;
                    }
                }
                m_notPads.push_back(device);   // until it proves to be one
                wchar_t name[512] = L"";
                UINT length = 512;
                RID_DEVICE_INFO info = {};
                info.cbSize = sizeof(info);
                UINT infoSize = sizeof(info);
                UINT parsedSize = 0;
                if (!m_hid.ready() || GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name, &length) == static_cast<UINT>(-1) || wcsstr(name, L"IG_") ||
                    GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &infoSize) == static_cast<UINT>(-1) || info.dwType != RIM_TYPEHID ||
                    GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, nullptr, &parsedSize) != 0 || parsedSize == 0)
                {
                    return nullptr;   // XInput's own (IG_ in its name), or not one that can be read
                }
                HidPad h;
                h.device = device;
                h.parsed.resize(parsedSize);
                if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, h.parsed.data(), &parsedSize) == static_cast<UINT>(-1))
                {
                    return nullptr;
                }
                HidCaps caps = {};
                if (m_hid.getCaps(h.parsed.data(), &caps) != kHidOk)
                {
                    return nullptr;
                }
                std::vector<HidValueCaps> values(caps.inputValueCaps);
                USHORT count = caps.inputValueCaps;
                if (count && m_hid.getValueCaps(0, values.data(), &count, h.parsed.data()) != kHidOk)
                {
                    return nullptr;
                }
                // Axes in the order of their usages, X, Y, Z, Rx, Ry, Rz, sliders and dials, as DirectInput has them;
                // the hat apart.
                for (USHORT usage = 0x30; usage <= 0x39; usage++)
                {
                    for (USHORT k = 0; k < count; k++)
                    {
                        const HidValueCaps& v = values[k];
                        const bool has = v.usagePage == 1 && (v.isRange ? usage >= v.usageMin && usage <= v.usageMax : usage == v.usageMin);
                        if (!has || usage == 0x38)
                        {
                            continue;
                        }
                        HidPad::Value value = { 1, usage, v.logicalMin, v.logicalMax, v.bitSize, -1, -1 };
                        int axes = 0, hats = 0;
                        for (const HidPad::Value& o : h.values)
                        {
                            axes += o.axis >= 0;
                            hats += o.hat >= 0;
                        }
                        if (usage == 0x39)
                        {
                            value.hat = hats < static_cast<int>(RawPad::kHats) ? hats : -1;
                        }
                        else
                        {
                            value.axis = axes < static_cast<int>(RawPad::kAxes) ? axes : -1;
                        }
                        h.values.push_back(value);
                        break;
                    }
                }
                char guid[33];
                padGuid(3, static_cast<u16>(info.hid.dwVendorId), static_cast<u16>(info.hid.dwProductId), 0, guid);
                h.mapping = findPadMapping(guid);
                NX_INFO("gamepad %s: %s", guid, h.mapping ? h.mapping->name : "not known, as a common one: a gamecontrollerdb.txt in the game's shared folder can say");
                m_notPads.pop_back();
                m_hidPads.push_back(h);
                return &m_hidPads.back();
            }

            void readHid(const RAWINPUT& raw)
            {
                HidPad* h = hidPad(raw.header.hDevice);
                if (h == nullptr)
                {
                    return;
                }
                const DWORD size = raw.data.hid.dwSizeHid;
                for (DWORD r = 0; r < raw.data.hid.dwCount; r++)
                {
                    char* report = const_cast<char*>(reinterpret_cast<const char*>(raw.data.hid.bRawData)) + r * size;
                    USHORT down[RawPad::kButtons];
                    ULONG downCount = RawPad::kButtons;
                    if (m_hid.getUsages(0, 9, 0, down, &downCount, h->parsed.data(), report, size) == kHidOk)
                    {
                        for (bool& b : h->raw.buttons)
                        {
                            b = false;
                        }
                        for (ULONG i = 0; i < downCount; i++)
                        {
                            if (down[i] >= 1 && down[i] <= RawPad::kButtons)
                            {
                                h->raw.buttons[down[i] - 1] = true;
                            }
                        }
                    }
                    for (const HidPad::Value& v : h->values)
                    {
                        ULONG value = 0;
                        if (m_hid.getUsageValue(0, v.page, 0, v.usage, &value, h->parsed.data(), report, size) != kHidOk)
                        {
                            continue;
                        }
                        // Read as unsigned; a range below 0 is taken as the bits give it.
                        LONG low = v.low, high = v.high;
                        if (high < low || (low < 0 && v.bits < 32))
                        {
                            const LONG top = v.bits >= 31 ? 0x7FFFFFFF : (1L << v.bits) - 1;
                            low = 0;
                            high = top;
                        }
                        if (v.hat >= 0)
                        {
                            // 0 up, then round clockwise in eighths; outside, nothing.
                            static const u8 kDirections[8] = { 1, 3, 2, 6, 4, 12, 8, 9 };
                            const LONG at = static_cast<LONG>(value) - low;
                            h->raw.hats[v.hat] = at >= 0 && at < 8 && high - low >= 7 ? kDirections[at] : 0;
                        }
                        else if (v.axis >= 0 && high > low)
                        {
                            h->raw.axes[v.axis] = (static_cast<float>(static_cast<LONG>(value) - low) / static_cast<float>(high - low)) * 2 - 1;
                        }
                    }
                }
            }

            void forgetHid(HANDLE device)
            {
                for (size_t i = 0; i < m_hidPads.size(); i++)
                {
                    if (m_hidPads[i].device == device)
                    {
                        m_hidPads.erase(m_hidPads.begin() + static_cast<long>(i));
                        break;
                    }
                }
                for (size_t i = 0; i < m_notPads.size(); i++)
                {
                    if (m_notPads[i] == device)
                    {
                        m_notPads.erase(m_notPads.begin() + static_cast<long>(i));
                        break;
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

            void lockMouse(bool on) override
            {
                m_wantLocked = on;
                keepMouse();
            }

            // Hidden and in the middle while it is locked and the window is in front.
            void keepMouse()
            {
                const bool locked = m_wantLocked && m_focused;
                if (locked != m_locked)
                {
                    m_locked = locked;
                    ShowCursor(locked ? FALSE : TRUE);
                    if (!locked)
                    {
                        ClipCursor(nullptr);
                    }
                }
                if (!locked)
                {
                    return;
                }
                RECT inside;
                GetClientRect(m_window, &inside);
                POINT corners[2] = { { inside.left, inside.top }, { inside.right, inside.bottom } };
                MapWindowPoints(m_window, nullptr, corners, 2);
                const RECT clip = { corners[0].x, corners[0].y, corners[1].x, corners[1].y };
                ClipCursor(&clip);
                SetCursorPos((clip.left + clip.right) / 2, (clip.top + clip.bottom) / 2);
            }

            void mouse(u32 button, bool down)
            {
                m_input.pressButton(button, down);
                if (down)
                {
                    SetCapture(m_window);
                    return;
                }
                // A button kept for the frame it was tapped in is already up.
                bool held = false;
                for (u32 b = 0; b < InputState::kMouseButtons; b++)
                {
                    held = held || (m_input.mouseButtons[b] && !m_input.buttonLetGo[b]);
                }
                if (!held)
                {
                    ReleaseCapture();
                }
            }

            LRESULT handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
            {
                switch (message)
                {
                case WM_GETMINMAXINFO:
                    if (m_hidden)
                    {
                        MINMAXINFO* sizes = reinterpret_cast<MINMAXINFO*>(lParam);
                        sizes->ptMaxTrackSize.x = sizes->ptMaxSize.x = 16384;
                        sizes->ptMaxTrackSize.y = sizes->ptMaxSize.y = 16384;
                        return 0;
                    }
                    if (m_minWidth || m_minHeight)
                    {
                        // The smallest asked for, inside: the frame round it added.
                        RECT rect = { 0, 0, static_cast<LONG>(m_minWidth), static_cast<LONG>(m_minHeight) };
                        AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(window));
                        MINMAXINFO* sizes = reinterpret_cast<MINMAXINFO*>(lParam);
                        sizes->ptMinTrackSize.x = m_minWidth ? rect.right - rect.left : sizes->ptMinTrackSize.x;
                        sizes->ptMinTrackSize.y = m_minHeight ? rect.bottom - rect.top : sizes->ptMinTrackSize.y;
                        return 0;
                    }
                    break;
                case WM_CLOSE:
                    m_close = true;  // asked of the screen; the window stays until the GPU has let go of it
                    return 0;
                case WM_SETTINGCHANGE:
                    // Apps were set to look dark or light: a frame that follows the system follows it.
                    if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0 && m_titleBar.dark < 0)
                    {
                        applyTitleBar();
                    }
                    break;
                case WM_SETFOCUS:
                    m_focused = true;
                    return 0;
                case WM_KILLFOCUS:
                    // Key-ups go elsewhere from here on, so nothing may stay held.
                    m_focused = false;
                    m_input.releaseAll();
                    return 0;
                case WM_SETCURSOR:
                    // Its own pointer over the inside of the window, as a script chose.
                    if (LOWORD(lParam) == HTCLIENT && m_pointer)
                    {
                        SetCursor(m_locked ? nullptr : m_pointer);
                        return TRUE;
                    }
                    break;
                case WM_SYSKEYDOWN:
                case WM_SYSKEYUP:
                    // Alt and Enter: full-screen, or back.
                    if (message == WM_SYSKEYDOWN && wParam == VK_RETURN && (HIWORD(lParam) & KF_ALTDOWN) && !(HIWORD(lParam) & KF_REPEAT))
                    {
                        setFullscreen(!m_fullscreen);
                        return 0;
                    }
                    // While Alt is held, keys come and go as these: a key let go then must not stay held.
                    m_input.press(translateKey(static_cast<u32>(wParam)), message == WM_SYSKEYDOWN);
                    // Alt or F10 alone would start the menu's keyboard mode, which eats the next key. Other keys go
                    // on to Windows, so Alt and F4 still closes and Alt and Space opens the window's menu.
                    if (wParam == VK_MENU || wParam == VK_F10)
                    {
                        return 0;
                    }
                    break;
                case WM_KEYDOWN:
                case WM_KEYUP:
                    m_input.press(translateKey(static_cast<u32>(wParam)), message == WM_KEYDOWN);
                    return 0;
                case WM_CHAR:
                    // In two halves outside the basic plane, which no font here has.
                    if (wParam < 0xD800 || wParam > 0xDFFF)
                    {
                        m_input.type(static_cast<u32>(wParam));
                    }
                    return 0;
                case WM_POINTERDOWN:
                case WM_POINTERUPDATE:
                case WM_POINTERUP:
                case WM_POINTERCAPTURECHANGED:
                {
                    const UINT32 id = GET_POINTERID_WPARAM(wParam);
                    POINTER_INPUT_TYPE kind = PT_POINTER;
                    if (GetPointerType(id, &kind) && kind == PT_TOUCH)
                    {
                        POINT at = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };   // on the screen
                        ScreenToClient(window, &at);
                        const bool down = message != WM_POINTERUP && message != WM_POINTERCAPTURECHANGED && IS_POINTER_INCONTACT_WPARAM(wParam);
                        m_input.touch(id, static_cast<float>(at.x), static_cast<float>(at.y), down);
                    }
                    break;
                }
                case WM_MOUSEMOVE:
                    m_input.hasMouse = true;
                    m_input.mouseX = static_cast<float>(static_cast<short>(LOWORD(lParam)));
                    m_input.mouseY = static_cast<float>(static_cast<short>(HIWORD(lParam)));
                    return 0;
                case WM_DROPFILES:
                {
                    const HDROP drop = reinterpret_cast<HDROP>(wParam);
                    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                    for (UINT i = 0; i < count && i < 64; i++)
                    {
                        wchar_t path[kMaxPath];
                        if (DragQueryFileW(drop, i, path, kMaxPath))
                        {
                            keepOwn(path);
                        }
                    }
                    DragFinish(drop);
                    return 0;
                }
                case WM_INPUT:
                {
                    // Room for a mouse's, or a gamepad's reports.
                    alignas(8) char buffer[1024];
                    RAWINPUT& raw = *reinterpret_cast<RAWINPUT*>(buffer);
                    UINT size = sizeof(buffer);
                    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1))
                    {
                        if (raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && m_focused)
                        {
                            m_input.turnX += static_cast<float>(raw.data.mouse.lLastX);
                            m_input.turnY += static_cast<float>(raw.data.mouse.lLastY);
                        }
                        else if (raw.header.dwType == RIM_TYPEHID)
                        {
                            readHid(raw);
                        }
                    }
                    return DefWindowProcW(window, message, wParam, lParam);
                }
                case WM_INPUT_DEVICE_CHANGE:
                    if (wParam == GIDC_REMOVAL)
                    {
                        forgetHid(reinterpret_cast<HANDLE>(lParam));
                    }
                    return 0;
                case WM_MOUSEWHEEL:
                    m_input.wheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
                    return 0;
                case WM_LBUTTONDOWN: mouse(0, true); return 0;
                case WM_LBUTTONUP: mouse(0, false); return 0;
                case WM_RBUTTONDOWN: mouse(1, true); return 0;
                case WM_RBUTTONUP: mouse(1, false); return 0;
                case WM_MBUTTONDOWN: mouse(2, true); return 0;
                case WM_MBUTTONUP: mouse(2, false); return 0;
                case WM_XBUTTONDOWN:
                case WM_XBUTTONUP:
                    mouse(GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? 3 : 4, message == WM_XBUTTONDOWN);
                    return TRUE;
                case WM_MOUSEHWHEEL:
                    m_input.wheelX += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
                    return 0;
                default:
                    break;
                }
                return DefWindowProcW(window, message, wParam, lParam);
            }

            static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
            {
                if (message == WM_NCCREATE)
                {
                    const CREATESTRUCTW* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
                }
                PlatformWin32* self = reinterpret_cast<PlatformWin32*>(GetWindowLongPtrW(window, GWLP_USERDATA));
                return self ? self->handle(window, message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
            }

            HWND m_window = nullptr;
            HICON m_icon = nullptr;           // a picture of the game's own, given by a script
            u32 m_minWidth = 0, m_minHeight = 0;
            HCURSOR m_pointer = nullptr;
            Hid m_hid;
            std::vector<HidPad> m_hidPads;
            std::vector<HANDLE> m_notPads;   // raw input devices that aren't pads to read
            bool m_xinput[kMaxPads] = {};   // the slots XInput's pads have
            std::wstring m_chosen;          // where the player last chose to save
            bool m_noticeIcon = false;
            ISpVoice* m_voice = nullptr;
            HCURSOR m_picture = nullptr;   // made of a script's picture
            PointerShape m_shape = PointerShape::Arrow;
            TitleBar m_titleBar;
            bool m_coloured = false, m_cornered = false, m_backed = false;   // set once, so put back when asked
            WINDOWPLACEMENT m_placement = {};
            bool m_fullscreen = false;
            InputState m_input;
            double m_nextPadSearch = 0;
            bool m_focused = false;
            bool m_wantLocked = false, m_locked = false;
            bool m_quit = false;
            bool m_close = false;
            bool m_hidden = false;
        };
    }

    Platform* createPlatform()
    {
        PlatformWin32* platform = create<PlatformWin32>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}
