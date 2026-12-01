#include "platform/machines.h"

#include <xtl.h>
#include <xmp.h>

#include <stdio.h>

// The Xbox 360's own: its system controller (SMC) for temperatures, the tray and the ring of light, and the
// kernel's ways to leave.
extern "C"
{
    void __stdcall HalSendSMCMessage(void* request, void* response);
    void __stdcall HalReturnToFirmware(unsigned long routine);

    struct AnsiString
    {
        unsigned short length, most;
        char* buffer;
    };
    long __stdcall ObCreateSymbolicLink(AnsiString* name, AnsiString* target);
    long __stdcall ObDeleteSymbolicLink(AnsiString* name);

    struct KernelVersion
    {
        unsigned short major, minor, build, qfe;
    };
    extern KernelVersion* XboxKrnlVersion;
}

namespace nx::xbox360
{
    namespace
    {
        // A message of sixteen bytes to the system controller, and its answer.
        void smc(u8 command, u8 a, u8 b, u8 (&answer)[16])
        {
            u8 request[16] = { command, a, b };
            for (u8& c : answer)
            {
                c = 0;
            }
            HalSendSMCMessage(request, answer);
        }

        constexpr u32 kPowerDown = 5, kRebootQuiesce = 6;
    }

    bool available() { return true; }

    int temperature(u32 which)
    {
        if (which > 3)
        {
            return -1;
        }
        u8 answer[16];
        smc(0x07, 0, 0, answer);
        // Eight bits of degrees and eight of their fraction, for each.
        const u32 at = 1 + which * 2;
        const int degrees = answer[at] + (answer[at + 1] >= 128 ? 1 : 0);
        return degrees > 0 ? degrees : -1;
    }

    Tray tray()
    {
        u8 answer[16];
        smc(0x0A, 0, 0, answer);
        switch (answer[1])
        {
        case 0x60: return Tray::Open;
        case 0x61: return Tray::Closed;
        case 0x62:
        case 0x63: return Tray::Moving;
        default: return Tray::Unknown;
        }
    }

    bool moveTray(bool open)
    {
        u8 answer[16];
        smc(0x8B, open ? 0x60 : 0x62, 0, answer);
        return true;
    }

    bool setLights(u8 pattern)
    {
        u8 answer[16];
        smc(0x99, pattern ? 1 : 0, pattern, answer);
        return true;
    }

    std::string text(Text what)
    {
        char out[96] = "";
        switch (what)
        {
        case Text::Kernel:
            if (XboxKrnlVersion)
            {
                snprintf(out, sizeof(out), "%u.%u.%u.%u", XboxKrnlVersion->major, XboxKrnlVersion->minor, XboxKrnlVersion->build, XboxKrnlVersion->qfe);
            }
            break;
        case Text::Region:
        {
            static const char* const regions[] = { "North America", "Asia", "Europe", "Rest of the world" };
            const DWORD region = XGetGameRegion() >> 8;
            snprintf(out, sizeof(out), "%s", region < 4 ? regions[region] : region == 0x7F ? "Development kit" : "Unknown");
            break;
        }
        case Text::Language:
        {
            static const char* const languages[] = { "", "English", "Japanese", "German", "French", "Spanish", "Italian", "Korean", "Chinese (traditional)", "Portuguese",
                                                      "Chinese (simplified)", "Polish", "Russian" };
            const DWORD language = XGetLanguage();
            snprintf(out, sizeof(out), "%s", language < sizeof(languages) / sizeof(languages[0]) ? languages[language] : "");
            break;
        }
        case Text::Video:
        {
            XVIDEO_MODE mode = {};
            XGetVideoMode(&mode);
            snprintf(out, sizeof(out), "%lux%lu%s, %d Hz%s", static_cast<unsigned long>(mode.dwDisplayWidth), static_cast<unsigned long>(mode.dwDisplayHeight),
                     mode.fIsInterlaced ? "i" : "p", static_cast<int>(mode.RefreshRate + 0.5f), mode.fIsWideScreen ? ", widescreen" : "");
            break;
        }
        case Text::Player:
            if (XUserGetName(0, out, sizeof(out)) != ERROR_SUCCESS)
            {
                out[0] = 0;
            }
            break;
        default:
            break;
        }
        return out;
    }

    bool launch(const char* path)
    {
        if (GetFileAttributesA(path) == static_cast<DWORD>(-1))  // not there
        {
            return false;
        }
        XLaunchNewImage(path, 0);
        return true;
    }

    void toDashboard() { XLaunchNewImage(XLAUNCH_KEYWORD_DASH, 0); }
    void restart() { HalReturnToFirmware(kRebootQuiesce); }
    void powerOff() { HalReturnToFirmware(kPowerDown); }

    // --- Drives ---

    namespace
    {
        AnsiString ansi(const char* text)
        {
            AnsiString s;
            s.length = static_cast<unsigned short>(strlen(text));
            s.most = static_cast<unsigned short>(s.length + 1);
            s.buffer = const_cast<char*>(text);
            return s;
        }
    }

    bool mount(const char* name, const char* device)
    {
        char link[64];
        if (strlen(name) > 40 || strncmp(device, "\\Device\\", 8) != 0)
        {
            return false;
        }
        snprintf(link, sizeof(link), "\\??\\%s:", name);
        AnsiString from = ansi(link), to = ansi(device);
        ObDeleteSymbolicLink(&from);
        return ObCreateSymbolicLink(&from, &to) >= 0;
    }

    bool unmount(const char* name)
    {
        char link[64];
        if (strlen(name) > 40)
        {
            return false;
        }
        snprintf(link, sizeof(link), "\\??\\%s:", name);
        AnsiString from = ansi(link);
        return ObDeleteSymbolicLink(&from) >= 0;
    }

    bool driveSpace(const char* name, u64& total, u64& free)
    {
        char root[64];
        snprintf(root, sizeof(root), "%s:\\", name);
        ULARGE_INTEGER mine, all, left;
        if (!GetDiskFreeSpaceEx(root, &mine, &all, &left))
        {
            total = free = 0;
            return false;
        }
        total = all.QuadPart;
        free = left.QuadPart;
        return true;
    }

    // --- What the system says ---

    namespace
    {
        HANDLE g_listener = nullptr;
        bool g_guide = false;
        u32 g_storage = 0, g_signIn = 0;

        void listen()
        {
            if (g_listener == nullptr)
            {
                g_listener = XNotifyCreateListener(XNOTIFY_SYSTEM);
            }
            DWORD id = 0;
            ULONG_PTR param = 0;
            while (g_listener && XNotifyGetNext(g_listener, 0, &id, &param))
            {
                if (id == XN_SYS_UI)
                {
                    g_guide = param != 0;
                }
                else if (id == XN_SYS_STORAGEDEVICESCHANGED)
                {
                    g_storage++;
                }
                else if (id == XN_SYS_SIGNINCHANGED)
                {
                    g_signIn++;
                }
            }
        }

        // Text as the system's boxes want it, and back: UTF-8 one way, UTF-16 the other.
        void wide(const char* in, wchar_t* out, u32 most)
        {
            u32 n = 0;
            const unsigned char* s = reinterpret_cast<const unsigned char*>(in ? in : "");
            while (*s && n + 1 < most)
            {
                u32 c = *s++;
                if (c >= 0xE0 && s[0] && s[1])
                {
                    c = ((c & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F);
                    s += 2;
                }
                else if (c >= 0xC0 && s[0])
                {
                    c = ((c & 0x1F) << 6) | (s[0] & 0x3F);
                    s += 1;
                }
                out[n++] = static_cast<wchar_t>(c);
            }
            out[n] = 0;
        }

        std::string narrow(const wchar_t* in)
        {
            std::string out;
            for (; in && *in; in++)
            {
                const u32 c = static_cast<u32>(*in);
                if (c < 0x80)
                {
                    out += static_cast<char>(c);
                }
                else if (c < 0x800)
                {
                    out += static_cast<char>(0xC0 | (c >> 6));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                }
                else
                {
                    out += static_cast<char>(0xE0 | (c >> 12));
                    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                }
            }
            return out;
        }

        // The one box that may be up, and what it gives back.
        enum class Box { None, Text, Choice, Storage };
        Box g_box = Box::None;
        XOVERLAPPED g_overlapped;
        wchar_t g_title[128], g_description[256], g_given[256], g_result[257];
        wchar_t g_buttons[3][64];
        const wchar_t* g_buttonList[3];
        MESSAGEBOX_RESULT g_choice;
        XCONTENTDEVICEID g_device = 0;

        bool start()
        {
            if (g_box != Box::None && !XHasOverlappedIoCompleted(&g_overlapped))
            {
                return false;   // one is up already
            }
            memset(&g_overlapped, 0, sizeof(g_overlapped));
            return true;
        }
    }

    bool guideOpen()
    {
        listen();
        return g_guide;
    }

    u32 storageChanges()
    {
        listen();
        return g_storage;
    }

    u32 signInChanges()
    {
        listen();
        return g_signIn;
    }

    bool askText(const char* title, const char* description, const char* given, u32 most, bool password)
    {
        if (!start())
        {
            return false;
        }
        wide(title, g_title, 128);
        wide(description, g_description, 256);
        wide(given, g_given, 256);
        memset(g_result, 0, sizeof(g_result));
        const DWORD length = most < 1 ? 1 : most > 256 ? 256 : most;
        const DWORD done = XShowKeyboardUI(0, password ? VKBD_LATIN_PASSWORD : VKBD_DEFAULT, g_given, g_title, g_description, g_result, length + 1, &g_overlapped);
        g_box = done == ERROR_IO_PENDING || done == ERROR_SUCCESS ? Box::Text : Box::None;
        return g_box == Box::Text;
    }

    bool askChoice(const char* title, const char* text, const std::string* buttons, u32 count)
    {
        if (!start() || count < 1 || count > 3)
        {
            return false;
        }
        wide(title, g_title, 128);
        wide(text, g_description, 256);
        for (u32 i = 0; i < count; i++)
        {
            wide(buttons[i].c_str(), g_buttons[i], 64);
            g_buttonList[i] = g_buttons[i];
        }
        memset(&g_choice, 0, sizeof(g_choice));
        const DWORD done = XShowMessageBoxUI(0, g_title, g_description, count, g_buttonList, 0, XMB_NOICON, &g_choice, &g_overlapped);
        g_box = done == ERROR_IO_PENDING || done == ERROR_SUCCESS ? Box::Choice : Box::None;
        return g_box == Box::Choice;
    }

    bool askStorage(u64 bytes)
    {
        if (!start())
        {
            return false;
        }
        ULARGE_INTEGER wanted;
        wanted.QuadPart = bytes;
        g_device = 0;
        const DWORD done = XShowDeviceSelectorUI(0, XCONTENTTYPE_SAVEDGAME, 0, wanted, &g_device, &g_overlapped);
        g_box = done == ERROR_IO_PENDING || done == ERROR_SUCCESS ? Box::Storage : Box::None;
        return g_box == Box::Storage;
    }

    bool showSignIn(u32 panes) { return XShowSigninUI(panes < 1 ? 1 : panes > 4 ? 4 : panes, 0) == ERROR_SUCCESS; }

    int asked()
    {
        if (g_box == Box::None)
        {
            return -1;
        }
        if (!XHasOverlappedIoCompleted(&g_overlapped))
        {
            return 0;
        }
        return XGetOverlappedExtendedError(&g_overlapped) == ERROR_SUCCESS ? 1 : 2;
    }

    std::string answerText() { return g_box == Box::Text && asked() == 1 ? narrow(g_result) : std::string(); }
    int answerChoice() { return g_box == Box::Choice && asked() == 1 ? static_cast<int>(g_choice.dwButtonPressed) : -1; }
    u32 answerStorage() { return g_box == Box::Storage && asked() == 1 ? g_device : 0; }

    // --- Players ---

    bool signedIn(u32 player) { return player < 4 && XUserGetSigninState(player) != eXUserSigninState_NotSignedIn; }

    std::string playerName(u32 player)
    {
        char name[32] = "";
        return player < 4 && XUserGetName(player, name, sizeof(name)) == ERROR_SUCCESS ? name : "";
    }

    std::string playerId(u32 player)
    {
        XUID id = 0;
        if (player >= 4 || XUserGetXUID(player, &id) != ERROR_SUCCESS)
        {
            return {};
        }
        char text[24];
        snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(id));
        return text;
    }

    bool playerPicture(u32 player, bool small, std::string& rgba, u32& side)
    {
        side = small ? 32 : 64;
        std::string argb(static_cast<size_t>(side) * side * 4, '\0');
        if (player >= 4 || XUserReadGamerPicture(player, small, reinterpret_cast<PBYTE>(&argb[0]), side * 4, side, nullptr) != ERROR_SUCCESS)
        {
            side = 0;
            return false;
        }
        // A, R, G, B as the system has them, to R, G, B, A.
        rgba.resize(argb.size());
        for (size_t i = 0; i < argb.size(); i += 4)
        {
            rgba[i] = argb[i + 1];
            rgba[i + 1] = argb[i + 2];
            rgba[i + 2] = argb[i + 3];
            rgba[i + 3] = argb[i];
        }
        return true;
    }

    int padKind(u32 pad)
    {
        XINPUT_CAPABILITIES caps;
        memset(&caps, 0, sizeof(caps));
        return pad < 4 && XInputGetCapabilities(pad, XINPUT_FLAG_GAMEPAD, &caps) == ERROR_SUCCESS ? static_cast<int>(caps.SubType) : -1;
    }

    bool playerMusic()
    {
        BOOL title = TRUE;
        return XMPTitleHasPlaybackControl(&title) == ERROR_SUCCESS && !title;
    }

    bool smc(const u8 (&request)[16], u8 (&answer)[16])
    {
        u8 sent[16];
        memcpy(sent, request, 16);
        memset(answer, 0, 16);
        HalSendSMCMessage(sent, answer);
        return true;
    }
}
