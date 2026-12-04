#include "platform/machines.h"
#include "base/log.h"
#include "platform/xbox360/natives.h"

#include <xtl.h>
#include <xmp.h>
#include <xonline.h>
#include <xcompress.h>
#include <nuiapi.h>
#include <xcam.h>
#include <xmedia2.h>
#include <xavatar.h>
#include <xhv2.h>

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

    // The kernel's own, which the XDK's headers leave out.
    long __stdcall ExGetXConfigSetting(unsigned short category, unsigned short setting, void* buffer, unsigned short size, unsigned short* needed);
    unsigned long __stdcall HalGetCurrentAVPack();
    unsigned long __stdcall VdGetGraphicsAsicID();
    extern unsigned long* VdGpuClockInMHz;
    struct HardwareInfo
    {
        unsigned long flags;
        unsigned char threads, pciBridge, reserved[6];
        unsigned short loaderMagic, loaderFlags;
    };
    extern HardwareInfo* XboxHardwareInfo;
    long __stdcall NtSetSystemTime(LARGE_INTEGER* when, LARGE_INTEGER* before);
    struct MemoryPart
    {
        unsigned long available, totalVirtual, reservedVirtual, physical, pool, stack, image, heap, virtualPages, pageTable, cache;
    };
    struct MemoryStatistics
    {
        unsigned long size, totalPhysical, kernel;
        MemoryPart title, system;
        unsigned long highestPhysical;
    };
    long __stdcall MmQueryStatistics(MemoryStatistics* statistics);
    struct ObjectAttributes
    {
        HANDLE root;
        AnsiString* name;
        unsigned long attributes;
    };
    struct DirectoryEntry
    {
        AnsiString name;
        unsigned long type;
    };
    long __stdcall NtOpenDirectoryObject(HANDLE* directory, ObjectAttributes* attributes);
    long __stdcall NtQueryDirectoryObject(HANDLE directory, void* buffer, unsigned long size, BOOLEAN restart, unsigned long* context, unsigned long* returned);
    long __stdcall NtOpenSymbolicLinkObject(HANDLE* link, ObjectAttributes* attributes);
    long __stdcall NtQuerySymbolicLinkObject(HANDLE link, AnsiString* target, unsigned long* returned);
    long __stdcall NtClose(HANDLE handle);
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
        // Two bytes for each, as a console sends them: the fraction of a degree, then the degrees.
        const u32 at = 1 + which * 2;
        const int degrees = answer[at + 1] + (answer[at] >= 128 ? 1 : 0);
        return degrees > 0 ? degrees : -1;
    }

    Tray tray()
    {
        u8 answer[16];
        smc(0x0A, 0, 0, answer);
        // 0x60 and the state: open, not known, closed, opening, closing.
        switch (answer[1])
        {
        case 0x60: return Tray::Open;
        case 0x62: return Tray::Closed;
        case 0x63:
        case 0x64: return Tray::Moving;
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
        case Text::Ethernet:
        {
            u8 mac[6] = {};
            unsigned short got = 0;
            if (ExGetXConfigSetting(2, 1, mac, sizeof(mac), &got) >= 0)
            {
                snprintf(out, sizeof(out), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
            }
            break;
        }
        case Text::Cable:
        {
            // Which plug is in, by the kernel's number for it.
            static const char* const cables[] = { "Component (SD)", "", "SCART", "Component (HD)", "HDMI and audio", "Composite or S-Video", "VGA", "TV", "HDMI" };
            const unsigned long pack = HalGetCurrentAVPack();
            snprintf(out, sizeof(out), "%s", pack < sizeof(cables) / sizeof(cables[0]) && cables[pack][0] ? cables[pack] : "Unknown");
            break;
        }
        case Text::Graphics:
            snprintf(out, sizeof(out), "chip 0x%lX, %lu MHz", VdGetGraphicsAsicID(), VdGpuClockInMHz ? *VdGpuClockInMHz : 0ul);
            break;
        case Text::Hardware:
            if (XboxHardwareInfo)
            {
                snprintf(out, sizeof(out), "flags 0x%08lX, %u threads, PCI bridge %u", XboxHardwareInfo->flags, XboxHardwareInfo->threads, XboxHardwareInfo->pciBridge);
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

    bool setting(u32 category, u32 index, std::string& bytes)
    {
        bytes.clear();
        // Secrets: the reset key; Live's credentials; the parental code and its hint's answer; the media centre's.
        if (category > 0xFFFF || index > 0xFFFF || (category == 2 && index == 5) || (category == 3 && (index == 0x12 || index == 0x17 || index == 0x1C)) ||
            (category == 6 && index >= 3 && index <= 6))
        {
            return false;
        }
        u8 buffer[0x1000];
        unsigned short got = 0;
        if (ExGetXConfigSetting(static_cast<unsigned short>(category), static_cast<unsigned short>(index), buffer, sizeof(buffer), &got) < 0 || got > sizeof(buffer))
        {
            return false;
        }
        bytes.assign(reinterpret_cast<const char*>(buffer), got);
        return true;
    }

    u64 clock()
    {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        return static_cast<u64>(now.dwHighDateTime) << 32 | now.dwLowDateTime;
    }

    bool setClock(u64 when)
    {
        LARGE_INTEGER to;
        to.QuadPart = static_cast<LONGLONG>(when);
        return NtSetSystemTime(&to, nullptr) >= 0;
    }

    bool memory(u64 (&bytes)[8])
    {
        for (u64& b : bytes)
        {
            b = 0;
        }
        MemoryStatistics s;
        memset(&s, 0, sizeof(s));
        s.size = sizeof(s);
        if (MmQueryStatistics(&s) < 0)
        {
            return false;
        }
        const u64 page = 4096;
        const u64 values[8] = { s.totalPhysical * page, s.title.available * page, s.title.physical * page, s.title.virtualPages * page,
                                s.title.pool * page, s.title.stack * page, s.title.image * page, s.title.cache * page };
        for (int i = 0; i < 8; i++)
        {
            bytes[i] = values[i];
        }
        return true;
    }

    u64 uptime() { return GetTickCount(); }

    std::string launchData()
    {
        DWORD size = 0;
        if (XGetLaunchDataSize(&size) != ERROR_SUCCESS || size == 0)
        {
            return {};
        }
        std::string data(size, '\0');
        return XGetLaunchData(&data[0], size) == ERROR_SUCCESS ? data : std::string();
    }

    bool launchWith(const char* path, const std::string& data)
    {
        if (GetFileAttributesA(path) == static_cast<DWORD>(-1) || data.size() > MAX_LAUNCH_DATA_SIZE)
        {
            return false;
        }
        if (XSetLaunchData(data.empty() ? nullptr : const_cast<char*>(data.data()), static_cast<DWORD>(data.size())) != ERROR_SUCCESS)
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

    namespace
    {
        // The names in one of the kernel's folders of objects, as "\Device" or "\??".
        void objects(const char* folder, std::vector<std::string>& out)
        {
            AnsiString name = ansi(folder);
            ObjectAttributes attributes = { nullptr, &name, 0x40 };   // case-insensitive
            HANDLE directory = nullptr;
            if (NtOpenDirectoryObject(&directory, &attributes) < 0)
            {
                return;
            }
            alignas(8) u8 buffer[512];
            unsigned long context = 0;
            for (bool first = true; out.size() < 256; first = false)
            {
                unsigned long returned = 0;
                const unsigned long before = context;
                if (NtQueryDirectoryObject(directory, buffer, sizeof(buffer), first ? TRUE : FALSE, &context, &returned) < 0 || returned == 0 || (!first && context == before))
                {
                    break;
                }
                const DirectoryEntry* entry = reinterpret_cast<const DirectoryEntry*>(buffer);
                if (entry->name.buffer && entry->name.length)
                {
                    out.emplace_back(entry->name.buffer, entry->name.length);
                }
            }
            NtClose(directory);
        }
    }

    void devices(std::vector<std::string>& out) { objects("\\Device", out); }

    void links(std::vector<std::string>& out)
    {
        std::vector<std::string> all;
        objects("\\??", all);
        for (std::string& name : all)
        {
            // Drives are named with a colon after them; take it away, as they are written in a path.
            if (name.size() > 1 && name.back() == ':')
            {
                name.pop_back();
                out.push_back(name);
            }
        }
    }

    std::string linkTarget(const char* name)
    {
        char path[64];
        if (strlen(name) > 40)
        {
            return {};
        }
        snprintf(path, sizeof(path), "\\??\\%s:", name);
        AnsiString from = ansi(path);
        ObjectAttributes attributes = { nullptr, &from, 0x40 };
        HANDLE link = nullptr;
        if (NtOpenSymbolicLinkObject(&link, &attributes) < 0)
        {
            return {};
        }
        char target[260];
        AnsiString to;
        to.length = 0;
        to.most = sizeof(target);
        to.buffer = target;
        unsigned long returned = 0;
        const bool got = NtQuerySymbolicLinkObject(link, &to, &returned) >= 0;
        NtClose(link);
        return got ? std::string(target, to.length) : std::string();
    }

    bool volume(const char* name, std::string& label, u32& serial, std::string& system)
    {
        char root[64], labelText[64] = "", systemText[32] = "";
        snprintf(root, sizeof(root), "%s:\\", name);
        DWORD number = 0, longest = 0, flags = 0;
        serial = 0;
        if (strlen(name) > 40 || !GetVolumeInformationA(root, labelText, sizeof(labelText), &number, &longest, &flags, systemText, sizeof(systemText)))
        {
            label.clear();
            system.clear();
            return false;
        }
        label = labelText;
        system = systemText;
        serial = number;
        return true;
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

    int padFlags(u32 pad)
    {
        XINPUT_CAPABILITIES caps;
        memset(&caps, 0, sizeof(caps));
        return pad < 4 && XInputGetCapabilities(pad, XINPUT_FLAG_GAMEPAD, &caps) == ERROR_SUCCESS ? static_cast<int>(caps.Flags) : -1;
    }

    namespace
    {
        u32 g_keyLocks = 0;
    }

    void noteKeystroke(u32 flags)
    {
        g_keyLocks = ((flags & XINPUT_KEYSTROKE_CAPSLOCK) ? 1u : 0u) | ((flags & XINPUT_KEYSTROKE_NUMLOCK) ? 2u : 0u);
    }

    u32 keyLocks() { return g_keyLocks; }

    void screenSaver(bool on) { XEnableScreenSaver(on ? TRUE : FALSE); }

    u32 speakerConfig()
    {
        XAUDIOSPEAKERCONFIG config = 0;
        return SUCCEEDED(XAudioGetSpeakerConfig(&config)) ? static_cast<u32>(config) : 0;
    }

    // --- The Xbox Live Vision camera ---

    namespace
    {
        // Frames come into three buffers in turn, two always asked for, as the SDK says; each is YUY2 (Y, U, Y, V).
        struct CameraBuffer
        {
            u8* bytes = nullptr;
            XOVERLAPPED wait;
            bool asked = false;
        };
        bool g_camera = false;
        PIXCAMVIDEO g_cameraVideo = nullptr;
        CameraBuffer g_cameraBuffers[3];
        u32 g_cameraWidth = 0, g_cameraHeight = 0;

        bool cameraUp()
        {
            if (!g_camera)
            {
                g_camera = XCamInitialize() == ERROR_SUCCESS;
            }
            return g_camera;
        }

        XCAMRESOLUTION resolution(u32 width, u32 height) { return static_cast<XCAMRESOLUTION>((width << 16) | height); }

        bool askFrame(CameraBuffer& buffer)
        {
            memset(&buffer.wait, 0, sizeof(buffer.wait));
            D3DLOCKED_RECT rect;
            rect.Pitch = static_cast<INT>(g_cameraWidth * 2);
            rect.pBits = buffer.bytes;
            buffer.asked = IXCamVideo_ReadFrame(g_cameraVideo, &rect, &buffer.wait) == ERROR_IO_PENDING;
            return buffer.asked;
        }

        void fromYuy2(const u8* in, u32 width, u32 height, std::string& rgba)
        {
            rgba.resize(static_cast<size_t>(width) * height * 4);
            u8* out = reinterpret_cast<u8*>(&rgba[0]);
            auto put = [&](int y, int u, int v)
            {
                const int c = (y - 16) * 298;
                const int r = (c + 409 * v + 128) >> 8, g = (c - 100 * u - 208 * v + 128) >> 8, b = (c + 516 * u + 128) >> 8;
                out[0] = static_cast<u8>(r < 0 ? 0 : r > 255 ? 255 : r);
                out[1] = static_cast<u8>(g < 0 ? 0 : g > 255 ? 255 : g);
                out[2] = static_cast<u8>(b < 0 ? 0 : b > 255 ? 255 : b);
                out[3] = 255;
                out += 4;
            };
            for (size_t i = 0, n = static_cast<size_t>(width) * height / 2; i < n; i++, in += 4)
            {
                put(in[0], in[1] - 128, in[3] - 128);
                put(in[2], in[1] - 128, in[3] - 128);
            }
        }
    }

    int cameraState() { return cameraUp() ? static_cast<int>(XCamGetStatus()) : -1; }

    void stopCamera()
    {
        if (g_cameraVideo != nullptr)
        {
            for (CameraBuffer& buffer : g_cameraBuffers)
            {
                while (buffer.asked && !XHasOverlappedIoCompleted(&buffer.wait))
                {
                    Sleep(1);
                }
                buffer.asked = false;
            }
            IXCamVideo_Release(g_cameraVideo);
            g_cameraVideo = nullptr;
        }
        for (CameraBuffer& buffer : g_cameraBuffers)
        {
            if (buffer.bytes != nullptr)
            {
                XPhysicalFree(buffer.bytes);
                buffer.bytes = nullptr;
            }
        }
        g_cameraWidth = g_cameraHeight = 0;
    }

    bool startCamera(u32 width, u32 height, u32 rate)
    {
        stopCamera();
        if (!cameraUp() || width == 0 || height == 0 || width > 640 || height > 480 || XCamCreateVideo(&g_cameraVideo) != ERROR_SUCCESS)
        {
            g_cameraVideo = nullptr;
            return false;
        }
        g_cameraWidth = width;
        g_cameraHeight = height;
        if (IXCamVideo_SetCaptureMode(g_cameraVideo, resolution(width, height), static_cast<XCAMFRAMERATE>(rate), nullptr) != ERROR_SUCCESS)
        {
            stopCamera();
            return false;
        }
        for (CameraBuffer& buffer : g_cameraBuffers)
        {
            buffer.bytes = static_cast<u8*>(XPhysicalAlloc(width * height * 2, MAXULONG_PTR, 4096, PAGE_READWRITE));
            if (buffer.bytes == nullptr)
            {
                stopCamera();
                return false;
            }
        }
        return askFrame(g_cameraBuffers[0]) && askFrame(g_cameraBuffers[1]);
    }

    bool cameraFrame(std::string& rgba, u32& width, u32& height)
    {
        width = height = 0;
        if (g_cameraVideo == nullptr)
        {
            return false;
        }
        // The newest that has come; the one it came into is asked for again, and so is any not asked for yet.
        bool got = false;
        for (CameraBuffer& buffer : g_cameraBuffers)
        {
            if (buffer.asked && XHasOverlappedIoCompleted(&buffer.wait))
            {
                DWORD done = 0;
                if (XGetOverlappedResult(&buffer.wait, &done, FALSE) == ERROR_SUCCESS)
                {
                    fromYuy2(buffer.bytes, g_cameraWidth, g_cameraHeight, rgba);
                    got = true;
                }
                buffer.asked = false;
            }
        }
        u32 asked = 0;
        for (CameraBuffer& buffer : g_cameraBuffers)
        {
            asked += buffer.asked ? 1 : 0;
        }
        for (CameraBuffer& buffer : g_cameraBuffers)
        {
            if (asked < 2 && !buffer.asked && askFrame(buffer))
            {
                asked++;
            }
        }
        if (got)
        {
            width = g_cameraWidth;
            height = g_cameraHeight;
        }
        return got;
    }

    bool cameraSnapshot(u32 width, u32 height, std::string& rgba)
    {
        if (!cameraUp() || width == 0 || height == 0 || width > 1280 || height > 960)
        {
            return false;
        }
        u8* bytes = static_cast<u8*>(XPhysicalAlloc(width * height * 2, MAXULONG_PTR, 4096, PAGE_READWRITE));
        if (bytes == nullptr)
        {
            return false;
        }
        D3DLOCKED_RECT rect;
        rect.Pitch = static_cast<INT>(width * 2);
        rect.pBits = bytes;
        XOVERLAPPED wait;
        memset(&wait, 0, sizeof(wait));
        bool fine = false;
        if (XCamSnapshot(resolution(width, height), &rect, &wait) == ERROR_IO_PENDING)
        {
            for (u32 waited = 0; waited < 5000 && !XHasOverlappedIoCompleted(&wait); waited++)
            {
                Sleep(1);
            }
            DWORD done = 0;
            if (XHasOverlappedIoCompleted(&wait) && XGetOverlappedResult(&wait, &done, FALSE) == ERROR_SUCCESS)
            {
                fromYuy2(bytes, width, height, rgba);
                fine = true;
            }
            else
            {
                XCancelOverlapped(&wait);
            }
        }
        XPhysicalFree(bytes);
        return fine;
    }

    bool cameraSetting(u32 id, int& value)
    {
        LONG got = 0;
        value = 0;
        if (!cameraUp() || XCamGetConfig(static_cast<XCAMCONFIGCONTROLID>(id), &got, nullptr) != ERROR_SUCCESS)
        {
            return false;
        }
        value = static_cast<int>(got);
        return true;
    }

    bool setCameraSetting(u32 id, int value)
    {
        return cameraUp() && XCamSetConfig(static_cast<XCAMCONFIGCONTROLID>(id), static_cast<LONG>(value), nullptr) == ERROR_SUCCESS;
    }

    bool cameraView(u32 zoom, int x, int y)
    {
        return cameraUp() && XCamSetView(static_cast<XCAMZOOMFACTOR>(zoom), static_cast<LONG>(x), static_cast<LONG>(y), nullptr) == ERROR_SUCCESS;
    }

    bool smc(const u8 (&request)[16], u8 (&answer)[16])
    {
        u8 sent[16];
        memcpy(sent, request, 16);
        memset(answer, 0, 16);
        HalSendSMCMessage(sent, answer);
        return true;
    }

    // --- Profile settings ---

    bool profileSetting(u32 player, u32 id, u32& kind, std::string& bytes)
    {
        kind = 0;
        bytes.clear();
        if (player >= 4)
        {
            return false;
        }
        const DWORD ids[1] = { id };
        DWORD size = 0;
        if (XUserReadProfileSettings(0, player, 1, ids, &size, nullptr, nullptr) != ERROR_INSUFFICIENT_BUFFER || size == 0)
        {
            return false;
        }
        std::string room(size, '\0');
        PXUSER_READ_PROFILE_SETTING_RESULT result = reinterpret_cast<PXUSER_READ_PROFILE_SETTING_RESULT>(&room[0]);
        if (XUserReadProfileSettings(0, player, 1, ids, &size, result, nullptr) != ERROR_SUCCESS || result->dwSettingsLen < 1)
        {
            return false;
        }
        const XUSER_DATA& data = result->pSettings[0].data;
        kind = data.type;
        switch (data.type)
        {
        case XUSER_DATA_TYPE_INT32: bytes.assign(reinterpret_cast<const char*>(&data.nData), 4); break;
        case XUSER_DATA_TYPE_INT64: bytes.assign(reinterpret_cast<const char*>(&data.i64Data), 8); break;
        case XUSER_DATA_TYPE_DOUBLE: bytes.assign(reinterpret_cast<const char*>(&data.dblData), 8); break;
        case XUSER_DATA_TYPE_FLOAT: bytes.assign(reinterpret_cast<const char*>(&data.fData), 4); break;
        case XUSER_DATA_TYPE_UNICODE: bytes = narrow(data.string.pwszData); break;
        case XUSER_DATA_TYPE_BINARY:
            if (data.binary.pbData)
            {
                bytes.assign(reinterpret_cast<const char*>(data.binary.pbData), data.binary.cbData);
            }
            break;
        default: break;
        }
        // The console keeps numbers with their high byte first: here, as everywhere else, the low byte first.
        if (data.type != XUSER_DATA_TYPE_UNICODE && data.type != XUSER_DATA_TYPE_BINARY)
        {
            std::string turned(bytes.rbegin(), bytes.rend());
            bytes = turned;
        }
        return true;
    }

    bool setProfileSetting(u32 player, u32 id, u32 kind, const std::string& bytes)
    {
        if (player >= 4 || bytes.size() > XPROFILE_SETTING_MAX_SIZE)
        {
            return false;
        }
        XUSER_PROFILE_SETTING setting;
        memset(&setting, 0, sizeof(setting));
        setting.dwSettingId = id;
        setting.data.type = static_cast<BYTE>(kind);
        std::string held(bytes.rbegin(), bytes.rend());   // numbers high byte first, as the console keeps them
        if (kind == XUSER_DATA_TYPE_INT32 && bytes.size() == 4)
        {
            memcpy(&setting.data.nData, held.data(), 4);
        }
        else if (kind == XUSER_DATA_TYPE_FLOAT && bytes.size() == 4)
        {
            memcpy(&setting.data.fData, held.data(), 4);
        }
        else if (kind == XUSER_DATA_TYPE_BINARY)
        {
            setting.data.binary.cbData = static_cast<DWORD>(bytes.size());
            setting.data.binary.pbData = reinterpret_cast<PBYTE>(const_cast<char*>(bytes.data()));
        }
        else
        {
            return false;
        }
        return XUserWriteProfileSettings(player, 1, &setting, nullptr) == ERROR_SUCCESS;
    }

    // --- LZX ---

    bool compress(const std::string& in, std::string& out)
    {
        XMEMCOMPRESSION_CONTEXT context = nullptr;
        if (FAILED(XMemCreateCompressionContext(XMEMCODEC_LZX, nullptr, 0, &context)))
        {
            return false;
        }
        SIZE_T size = in.size() + in.size() / 8 + 1024;
        out.resize(size);
        const bool fine = SUCCEEDED(XMemCompress(context, &out[0], &size, in.data(), in.size()));
        XMemDestroyCompressionContext(context);
        out.resize(fine ? size : 0);
        return fine;
    }

    bool decompress(const std::string& in, u32 size, std::string& out)
    {
        XMEMDECOMPRESSION_CONTEXT context = nullptr;
        if (size == 0 || size > 64u * 1024 * 1024 || FAILED(XMemCreateDecompressionContext(XMEMCODEC_LZX, nullptr, 0, &context)))
        {
            return false;
        }
        SIZE_T got = size;
        out.resize(size);
        const bool fine = SUCCEEDED(XMemDecompress(context, &out[0], &got, in.data(), in.size()));
        XMemDestroyDecompressionContext(context);
        out.resize(fine ? got : 0);
        return fine;
    }

    // --- The Kinect ---

    namespace
    {
        bool g_kinect = false;
    }

    bool startKinect()
    {
        if (!g_kinect)
        {
            g_kinect = SUCCEEDED(NuiInitialize(NUI_INITIALIZE_FLAG_USES_SKELETON, NUI_INITIALIZE_DEFAULT_HARDWARE_THREAD)) && SUCCEEDED(NuiSkeletonTrackingEnable(nullptr, 0));
        }
        return g_kinect;
    }

    void stopKinect()
    {
        if (g_kinect)
        {
            NuiSkeletonTrackingDisable();
            NuiShutdown();
            g_kinect = false;
        }
    }

    u32 readKinect(float (&joints)[6][20][4])
    {
        if (!g_kinect)
        {
            return 0;
        }
        static NUI_SKELETON_FRAME frame;
        if (FAILED(NuiSkeletonGetNextFrame(0, &frame)))
        {
            return 0;
        }
        u32 tracked = 0;
        for (u32 b = 0; b < NUI_SKELETON_COUNT && b < 6; b++)
        {
            const NUI_SKELETON_DATA& body = frame.SkeletonData[b];
            if (body.eTrackingState != NUI_SKELETON_TRACKED)
            {
                continue;
            }
            tracked |= 1u << b;
            for (u32 j = 0; j < NUI_SKELETON_POSITION_COUNT && j < 20; j++)
            {
                float v[4];
                memcpy(v, &body.SkeletonPositions[j], sizeof(v));
                joints[b][j][0] = v[0];
                joints[b][j][1] = v[1];
                joints[b][j][2] = v[2];
                joints[b][j][3] = static_cast<float>(body.eSkeletonPositionTrackingState[j]);
            }
        }
        return tracked;
    }

    // --- XMV films, the system's own player, handing each frame back ---

    namespace
    {
        struct Film
        {
            IXMedia2XmvPlayer* player = nullptr;
            bool ended = false;
        };
    }

    void* openXmv(const u8* bytes, size_t size, u32& width, u32& height)
    {
        width = height = 0;
        if (g_d3d == nullptr || g_xaudio2 == nullptr || bytes == nullptr || size < 16)
        {
            return nullptr;
        }
        XMEDIA_XMV_CREATE_PARAMETERS params;
        memset(&params, 0, sizeof(params));
        params.createType = XMEDIA_CREATE_FROM_MEMORY;
        params.createFromMemory.pvBuffer = const_cast<u8*>(bytes);
        params.createFromMemory.dwBufferSize = static_cast<DWORD>(size);
        params.dwAudioStreamId = XMEDIA_STREAM_ID_USE_DEFAULT;
        params.dwVideoStreamId = XMEDIA_STREAM_ID_USE_DEFAULT;
        IXMedia2XmvPlayer* player = nullptr;
        if (FAILED(XMedia2CreateXmvPlayer(static_cast<IDirect3DDevice9*>(g_d3d), static_cast<IXAudio2*>(g_xaudio2), &params, &player)) || player == nullptr)
        {
            return nullptr;
        }
        XMEDIA_VIDEO_DESCRIPTOR video;
        memset(&video, 0, sizeof(video));
        if (FAILED(player->GetVideoDescriptor(&video)) || video.dwWidth == 0 || video.dwHeight == 0)
        {
            player->Release();
            return nullptr;
        }
        width = video.dwWidth;
        height = video.dwHeight;
        player->Pause();   // it runs from when it is made: paused till it is played
        Film* film = new Film;
        film->player = player;
        return film;
    }

    void closeXmv(void* f)
    {
        Film* film = static_cast<Film*>(f);
        if (film)
        {
            film->player->Stop(XMEDIA_STOP_IMMEDIATE);
            film->player->Release();
            delete film;
        }
    }

    void playXmv(void* f, bool play)
    {
        // Not Play(), which plays the whole film itself, waiting till it ends: frames are taken one at a time, and it
        // runs from when it is made, so it is only paused and resumed.
        Film* film = static_cast<Film*>(f);
        if (film)
        {
            if (play)
            {
                film->player->Resume();
            }
            else
            {
                film->player->Pause();
            }
        }
    }

    bool drawXmv(void* f, u32 width, u32 height, float& next)
    {
        next = 0;
        Film* film = static_cast<Film*>(f);
        if (film == nullptr || film->ended)
        {
            return false;
        }
        // Filling what is being drawn into; without waiting for its sound, so the game goes on at its own pace, and
        // asked again when it says the next is due.
        RECT whole = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
        film->player->SetRectangle(&whole);
        LONG wait = 0;
        const HRESULT drawn = film->player->RenderNextFrame(XMEDIA_PLAY_DISABLE_AV_SYNC, &wait);
        if (drawn == static_cast<HRESULT>(XMEDIA_W_EOF) || FAILED(drawn))
        {
            film->ended = true;
            return false;
        }
        next = wait > 0 ? static_cast<float>(wait) / 1000.0f : 0;
        return drawn == S_OK;
    }

    bool xmvDone(void* f)
    {
        const Film* film = static_cast<const Film*>(f);
        return film == nullptr || film->ended;
    }

    float xmvDuration(void* f)
    {
        Film* film = static_cast<Film*>(f);
        XMEDIA_VIDEO_DESCRIPTOR video;
        memset(&video, 0, sizeof(video));
        return film && SUCCEEDED(film->player->GetVideoDescriptor(&video)) ? static_cast<float>(video.dwClipDuration) / 1000.0f : 0;
    }

    float xmvFramerate(void* f)
    {
        Film* film = static_cast<Film*>(f);
        XMEDIA_VIDEO_DESCRIPTOR video;
        memset(&video, 0, sizeof(video));
        return film && SUCCEEDED(film->player->GetVideoDescriptor(&video)) && video.fFrameRate > 0 ? video.fFrameRate : 0;
    }

    void setDrawFilms(void (*draw)())
    {
        g_drawBefore = draw;
    }

    // --- Avatars, drawn by the system's own renderer over the frame ---

    namespace
    {
        struct Avatar
        {
            IXAvatarRenderer* renderer = nullptr;
            IXAvatarAnimation* animation = nullptr;
            bool asked = false;            // its metadata fetched, or tried
            bool shown = false;            // wanted this frame
            float x = 0, y = 0, width = 0, height = 0;
            u32 view = 0;
        };
        Avatar g_avatars[4];
        bool g_avatarsReady = false;

        void drawAvatars()
        {
            IDirect3DDevice9* device = static_cast<IDirect3DDevice9*>(g_d3d);
            if (device == nullptr)
            {
                return;
            }
            D3DVIEWPORT9 before;
            device->GetViewport(&before);
            for (Avatar& a : g_avatars)
            {
                if (!a.shown || a.renderer == nullptr)
                {
                    continue;
                }
                a.shown = false;
                a.renderer->Update(1.0f / 60.0f);
                D3DVIEWPORT9 port = { static_cast<DWORD>(a.x), static_cast<DWORD>(a.y), static_cast<DWORD>(a.width), static_cast<DWORD>(a.height), 0.0f, 1.0f };
                device->SetViewport(&port);
                const D3DRECT area = { static_cast<LONG>(a.x), static_cast<LONG>(a.y), static_cast<LONG>(a.x + a.width), static_cast<LONG>(a.y + a.height) };
                device->Clear(1, &area, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
                const XAVATAR_RENDER_VIEW views[3] = { XAVATAR_RENDER_VIEW_FULL_BODY, XAVATAR_RENDER_VIEW_HEAD, XAVATAR_RENDER_VIEW_HEAD_AND_SHOULDERS };
                XMMATRIX model, view, projection;
                if (SUCCEEDED(a.renderer->GetMatrices(views[a.view < 3 ? a.view : 0], a.width / (a.height > 0 ? a.height : 1), &model, &view, &projection)))
                {
                    a.renderer->Render(device, model, view, projection);
                }
            }
            device->SetViewport(&before);
        }
    }

    bool showAvatar(u32 player, float x, float y, float width, float height, u32 view)
    {
        if (player >= 4 || g_d3d == nullptr || width < 1 || height < 1)
        {
            return false;
        }
        if (!g_avatarsReady)
        {
            if (FAILED(XAvatarInitialize(XAVATAR_COORDINATE_SYSTEM_LEFT_HANDED, XAVATAR_INITIALIZE_FLAGS_ENABLERENDERER, 1, 2, static_cast<IDirect3DDevice9*>(g_d3d))))
            {
                return false;
            }
            g_avatarsReady = true;
            g_drawOver = drawAvatars;
        }
        Avatar& a = g_avatars[player];
        if (!a.asked)
        {
            a.asked = true;
            XAVATAR_METADATA metadata;
            memset(&metadata, 0, sizeof(metadata));
            if (XAvatarGetMetadataLocalUser(player, &metadata, nullptr) != ERROR_SUCCESS ||
                FAILED(XAvatarCreateRenderer(&metadata, XAVATAR_COMPONENT_MASK_ALL, XAVATAR_SHADOW_SIZE_NONE, XAVATAR_MIPMAP_RECOMMENDED_BUFFER_SIZE, 0, &a.renderer)))
            {
                a.renderer = nullptr;
            }
        }
        if (a.renderer == nullptr)
        {
            return false;
        }
        a.shown = true;
        a.x = x;
        a.y = y;
        a.width = width;
        a.height = height;
        a.view = view;
        return a.renderer->GetStatus() == S_OK;
    }

    bool animateAvatar(u32 player, u32 stock)
    {
        static const XAVATAR_ASSET_ID* const kStock[] = { &XAVATAR_ANIMATION_GENERIC_STAND_0, &XAVATAR_ANIMATION_GENERIC_STAND_1, &XAVATAR_ANIMATION_GENERIC_STAND_2,
                                              &XAVATAR_ANIMATION_GENERIC_STAND_3, &XAVATAR_ANIMATION_GENERIC_STAND_4, &XAVATAR_ANIMATION_GENERIC_STAND_5,
                                              &XAVATAR_ANIMATION_GENERIC_STAND_6, &XAVATAR_ANIMATION_GENERIC_STAND_7, &XAVATAR_ANIMATION_GENERIC_WAVE,
                                              &XAVATAR_ANIMATION_GENERIC_CLAP, &XAVATAR_ANIMATION_GENERIC_CELEBRATE };
        if (player >= 4 || stock >= sizeof(kStock) / sizeof(kStock[0]) || g_avatars[player].renderer == nullptr)
        {
            return false;
        }
        Avatar& a = g_avatars[player];
        if (a.animation)
        {
            a.animation->Release();
            a.animation = nullptr;
        }
        if (FAILED(XAvatarLoadAnimation(kStock[stock], 0, &a.animation)) || a.animation == nullptr)
        {
            return false;
        }
        LPXAVATARANIMATION list[1] = { a.animation };
        return SUCCEEDED(a.renderer->PlayAnimations(1, list, XAVATAR_PLAYANIMATIONS_FLAGS_LOOP_LAST_ANIM));
    }

    // --- Chat voice, the system's own ---

    namespace
    {
        IXHV2Engine* g_voice = nullptr;
    }

    bool startVoice()
    {
        if (g_voice)
        {
            return true;
        }
        if (g_xaudio2 == nullptr)
        {
            return false;
        }
        static XHV_PROCESSING_MODE chat[1] = { XHV_VOICECHAT_MODE };
        XHV_INIT_PARAMS params;
        memset(&params, 0, sizeof(params));
        params.dwMaxLocalTalkers = 4;
        params.dwMaxRemoteTalkers = 16;
        params.localTalkerEnabledModes = chat;
        params.dwNumLocalTalkerEnabledModes = 1;
        params.remoteTalkerEnabledModes = chat;
        params.dwNumRemoteTalkerEnabledModes = 1;
        params.pXAudio2 = static_cast<IXAudio2*>(g_xaudio2);
        if (FAILED(XHV2CreateEngine(&params, nullptr, &g_voice)) || g_voice == nullptr)
        {
            g_voice = nullptr;
            return false;
        }
        for (DWORD player = 0; player < 4; player++)
        {
            if (XUserGetSigninState(player) != eXUserSigninState_NotSignedIn && SUCCEEDED(g_voice->RegisterLocalTalker(player)))
            {
                g_voice->StartLocalProcessingModes(player, chat, 1);
            }
        }
        return true;
    }

    void stopVoice()
    {
        if (g_voice)
        {
            g_voice->Release();
            g_voice = nullptr;
        }
    }

    bool headset(u32 player) { return g_voice && player < 4 && g_voice->IsHeadsetPresent(player); }
    bool talking(u32 player) { return g_voice && player < 4 && g_voice->IsLocalTalking(player); }

    std::string voiceData(u32 player)
    {
        std::string data;
        if (g_voice == nullptr || player >= 4 || !(g_voice->GetDataReadyFlags() & (1u << player)))
        {
            return data;
        }
        BYTE buffer[1024];
        DWORD size = sizeof(buffer), packets = 0;
        if (SUCCEEDED(g_voice->GetLocalChatData(player, buffer, &size, &packets)))
        {
            data.assign(reinterpret_cast<const char*>(buffer), size);
        }
        return data;
    }

    bool hearVoice(u64 xuid, const std::string& data)
    {
        if (g_voice == nullptr || data.empty())
        {
            return false;
        }
        // Someone not heard from before is listened to from now on.
        if (!g_voice->IsRemoteTalking(xuid))
        {
            DWORD count = 0;
            XUID known[16];
            bool there = false;
            if (SUCCEEDED(g_voice->GetRemoteTalkers(&count, known)))
            {
                for (DWORD i = 0; i < count && i < 16; i++)
                {
                    there = there || known[i] == xuid;
                }
            }
            if (!there)
            {
                static XHV_PROCESSING_MODE chat[1] = { XHV_VOICECHAT_MODE };
                if (FAILED(g_voice->RegisterRemoteTalker(xuid, nullptr, nullptr, nullptr)))
                {
                    return false;
                }
                g_voice->StartRemoteProcessingModes(xuid, chat, 1);
            }
        }
        DWORD size = static_cast<DWORD>(data.size());
        return SUCCEEDED(g_voice->SubmitIncomingChatData(xuid, reinterpret_cast<const BYTE*>(data.data()), &size));
    }

    bool remoteTalking(u64 xuid) { return g_voice && g_voice->IsRemoteTalking(xuid); }

    u64 playerXuid(u32 player)
    {
        XUID xuid = 0;
        return player < 4 && XUserGetXUID(player, &xuid) == ERROR_SUCCESS ? static_cast<u64>(xuid) : 0;
    }
}
