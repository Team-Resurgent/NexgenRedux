#include "platform/console.h"
#include "net/ftp.h"
#include "base/log.h"

#include <xtl.h>
#include <winsockx.h>
#include <xboxkrnl/xboxkrnl.h>

#include <conio.h>
#include <stdio.h>
#include <string.h>

namespace nx
{
    namespace
    {
        // Addresses on the bus.
        constexpr UCHAR kController = 0x20;   // which runs the fan, the light and the tray

        bool read(UCHAR address, UCHAR command, ULONG& value, bool word = false)
        {
            value = 0;
            // Busy now and then: more than one thing uses the bus.
            for (u32 i = 0; i < 3; i++)
            {
                if (NT_SUCCESS(HalReadSMBusValue(address, command, word ? TRUE : FALSE, &value)))
                {
                    return true;
                }
            }
            return false;
        }

        bool write(UCHAR address, UCHAR command, ULONG value, bool word = false)
        {
            for (u32 i = 0; i < 3; i++)
            {
                if (NT_SUCCESS(HalWriteSMBusValue(address, command, word ? TRUE : FALSE, value)))
                {
                    return true;
                }
            }
            return false;
        }

        // Where each drive is: these to begin with, and any that are mounted. Empty for a letter that isn't one.
        char g_devices[26][64];
        bool g_devicesSet = false;

        char upper(char letter) { return static_cast<char>(letter >= 'a' && letter <= 'z' ? letter - 32 : letter); }

        // Where a drive is, or nullptr for a letter that isn't one.
        const char* device(char letter)
        {
            if (!g_devicesSet)
            {
                g_devicesSet = true;
                memset(g_devices, 0, sizeof(g_devices));
                const struct { char letter; const char* where; } usual[] = {
                    { 'C', "\\Device\\Harddisk0\\Partition2" }, { 'D', "\\Device\\CdRom0" }, { 'E', "\\Device\\Harddisk0\\Partition1" },
                    { 'F', "\\Device\\Harddisk0\\Partition6" }, { 'G', "\\Device\\Harddisk0\\Partition7" }, { 'X', "\\Device\\Harddisk0\\Partition3" },
                    { 'Y', "\\Device\\Harddisk0\\Partition4" }, { 'Z', "\\Device\\Harddisk0\\Partition5" } };
                for (const auto& u : usual)
                {
                    snprintf(g_devices[u.letter - 'A'], sizeof(g_devices[0]), "%s", u.where);
                }
            }
            letter = upper(letter);
            return letter >= 'A' && letter <= 'Z' && g_devices[letter - 'A'][0] ? g_devices[letter - 'A'] : nullptr;
        }

        bool link(const char* name, const char* target)
        {
            OBJECT_STRING from, to;
            RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&from), name);
            RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&to), target);
            return NT_SUCCESS(IoCreateSymbolicLink(&from, &to));
        }

        void unlink(const char* name)
        {
            OBJECT_STRING from;
            RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&from), name);
            IoDeleteSymbolicLink(&from);
        }

        // A path as the system can open it. Titles are given only their own drives to begin with, and on a
        // development kit some letters are taken for something else: so each gets a name of ours. D is the title's.
        bool local(const char* path, char (&out)[280])
        {
            const char letter = static_cast<char>(path[0] >= 'a' ? path[0] - 32 : path[0]);
            const char* where = path[0] && path[1] == ':' ? device(letter) : nullptr;
            if (where == nullptr || strlen(path) > 240)
            {
                return false;
            }
            if (letter == 'D')
            {
                snprintf(out, sizeof(out), "%s", path);
                return true;
            }
            char name[24];
            snprintf(name, sizeof(name), "\\??\\Nexgen-%c:", letter);
            link(name, where);   // fails if it has been done, which is as good: mounting makes it again
            snprintf(out, sizeof(out), "Nexgen-%c:%s", letter, path + 2);
            return true;
        }

        bool setting(ULONG index, void* out, ULONG size)
        {
            ULONG type = 0, got = 0;
            return NT_SUCCESS(ExQueryNonVolatileSetting(index, &type, out, size, &got));
        }
    }

    bool consoleAvailable() { return true; }

    int consoleTemperature(bool processor)
    {
        ULONG value;
        return read(kController, processor ? 0x09 : 0x0A, value) && value > 0 && value < 128 ? static_cast<int>(value) : -1;
    }

    int consoleFan()
    {
        // In fiftieths.
        ULONG value;
        return read(kController, 0x10, value) && value <= 50 ? static_cast<int>(value) * 2 : -1;
    }

    bool consoleSetFan(int percent)
    {
        if (percent < 0)
        {
            return write(kController, 0x05, 0);
        }
        // Never so slow that it might as well be off.
        const int safe = percent < 20 ? 20 : percent > 100 ? 100 : percent;
        return write(kController, 0x06, static_cast<ULONG>(safe / 2)) && write(kController, 0x05, 1);
    }

    bool consoleSetLight(u8 pattern)
    {
        if (pattern == 0)
        {
            return write(kController, 0x07, 0);
        }
        return write(kController, 0x08, pattern) && write(kController, 0x07, 1);
    }

    Tray consoleTray()
    {
        ULONG state = 0;
        if (!NT_SUCCESS(HalReadSMCTrayState(&state, nullptr)))
        {
            return Tray::Unknown;
        }
        switch (state & 0x70)
        {
        case SMC_TRAY_STATE_OPEN: return Tray::Open;
        case SMC_TRAY_STATE_NO_MEDIA: return Tray::Empty;
        case SMC_TRAY_STATE_CLOSED:
        case SMC_TRAY_STATE_MEDIA_DETECT: return Tray::Closed;
        default: return Tray::Moving;
        }
    }

    bool consoleMoveTray(bool open)
    {
        return write(kController, 0x0C, open ? 0 : 1);
    }

    int consoleBusRead(u32 address, u32 command, bool word)
    {
        ULONG value;
        const UCHAR at = static_cast<UCHAR>(address & 0xFE);
        return address < 256 && command < 256 && read(at, static_cast<UCHAR>(command), value, word) ? static_cast<int>(value) : -1;
    }

    bool consoleBusWrite(u32 address, u32 command, u32 value, bool word)
    {
        const UCHAR at = static_cast<UCHAR>(address & 0xFE);
        return address < 256 && command < 256 && write(at, static_cast<UCHAR>(command), value, word);
    }

    std::string consoleText(ConsoleText what)
    {
        char text[64] = "";
        switch (what)
        {
        case ConsoleText::Kernel:
            snprintf(text, sizeof(text), "%u.%u.%u.%u", XboxKrnlVersion.Major, XboxKrnlVersion.Minor, XboxKrnlVersion.Build, XboxKrnlVersion.Qfe & 0x7FFF);
            break;
        case ConsoleText::Hardware:
            snprintf(text, sizeof(text), "GPU %02X, MCP %02X%s", XboxHardwareInfo.GpuRevision, XboxHardwareInfo.McpRevision, XboxHardwareInfo.Flags & XBOX_HW_FLAG_DEVKIT_KERNEL ? ", devkit" : "");
            break;
        case ConsoleText::Serial:
        {
            UCHAR serial[12] = {};
            if (setting(0x100, serial, sizeof(serial)))
            {
                memcpy(text, serial, sizeof(serial));
            }
            break;
        }
        case ConsoleText::Ethernet:
        {
            UCHAR a[6] = {};
            if (setting(0x101, a, sizeof(a)))
            {
                snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
            }
            break;
        }
        case ConsoleText::Region:
        {
            ULONG region = 0;
            if (setting(0x104, &region, sizeof(region)))
            {
                snprintf(text, sizeof(text), "%s", region & 0x80000000 ? "Any" : region == 1 ? "North America" : region == 2 ? "Japan" : region == 4 ? "Rest of world" : "Unknown");
            }
            break;
        }
        case ConsoleText::Video:
        {
            const DWORD standard = XGetVideoStandard();
            snprintf(text, sizeof(text), "%s", standard == XC_VIDEO_STANDARD_NTSC_M ? "NTSC" : standard == XC_VIDEO_STANDARD_NTSC_J ? "NTSC-J" : standard == XC_VIDEO_STANDARD_PAL_I ? "PAL" : "Unknown");
            break;
        }
        case ConsoleText::Cable:
        {
            static const char* const names[] = { "SCART", "Component", "VGA", "RF", "S-Video", "", "Composite" };
            const DWORD pack = XGetAVPack();
            snprintf(text, sizeof(text), "%s", pack < 7 ? names[pack] : "Unknown");
            break;
        }
        case ConsoleText::DiskModel:
        case ConsoleText::DiskSerial:
        {
            // As the system read them from the disk when it started, the spaces at the end taken away.
            const STRING& from = what == ConsoleText::DiskModel ? HalDiskModelNumber : HalDiskSerialNumber;
            size_t length = from.Buffer ? from.Length : 0;
            while (length && (from.Buffer[length - 1] == ' ' || from.Buffer[length - 1] == 0))
            {
                length--;
            }
            size_t start = 0;
            while (start < length && from.Buffer[start] == ' ')
            {
                start++;
            }
            snprintf(text, sizeof(text), "%.*s", static_cast<int>(length - start), from.Buffer + start);
            break;
        }
        default: break;
        }
        return text;
    }

    bool consoleDrive(char letter, u32& total, u32& free)
    {
        total = free = 0;
        const char drive[] = { letter, ':', '\\', 0 };
        char root[280];
        if (!local(drive, root))
        {
            return false;
        }
        ULARGE_INTEGER mine, all, left;
        if (!GetDiskFreeSpaceExA(root, &mine, &all, &left))
        {
            return false;
        }
        total = static_cast<u32>(all.QuadPart / (1024 * 1024));
        free = static_cast<u32>(left.QuadPart / (1024 * 1024));
        return true;
    }

    void consoleList(const char* path, bool folders, std::vector<std::string>& out)
    {
        char folder[280];
        if (!local(path, folder))
        {
            return;
        }
        char pattern[288];
        const size_t length = strlen(folder);
        snprintf(pattern, sizeof(pattern), "%s%s*", folder, folder[length - 1] == '\\' ? "" : "\\");
        WIN32_FIND_DATAA found;
        const HANDLE search = FindFirstFileA(pattern, &found);
        if (search == INVALID_HANDLE_VALUE)
        {
            return;
        }
        do
        {
            const bool folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (folder == folders && found.cFileName[0] != '.' && out.size() < 1000)
            {
                out.push_back(found.cFileName);
            }
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }

    void consoleExit(ConsoleExit how)
    {
        switch (how)
        {
        case ConsoleExit::Firmware: HalReturnToFirmware(HalRebootRoutine); break;
        case ConsoleExit::Restart: HalReturnToFirmware(HalQuickRebootRoutine); break;
        case ConsoleExit::Off: HalInitiateShutdown(); break;
        case ConsoleExit::Dashboard:
        {
            LD_LAUNCH_DASHBOARD launch;
            memset(&launch, 0, sizeof(launch));
            launch.dwReason = XLD_LAUNCH_DASHBOARD_MAIN_MENU;
            XLaunchNewImageA(nullptr, reinterpret_cast<PLAUNCH_DATA>(&launch));
            break;
        }
        }
    }

    bool launchImage(const char* path, PLAUNCH_DATA data);

    bool consoleLaunch(const char* path) { return launchImage(path, nullptr); }

    bool launchImage(const char* path, PLAUNCH_DATA data)
    {
        char here[280];
        const char* file = strrchr(path, '\\');
        if (file == nullptr || path[0] == 'D' || path[0] == 'd' || !local(path, here))
        {
            return false;
        }
        const DWORD attributes = GetFileAttributesA(here);
        if (attributes == 0xFFFFFFFF || (attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            return false;
        }
        // Its folder becomes D, as it will be for the title, and the launch finds it there.
        char folder[320], image[280], back[320];
        snprintf(folder, sizeof(folder), "%s%.*s", device(path[0]), static_cast<int>(file - path - 2), path + 2);
        snprintf(image, sizeof(image), "D:\\%s", file + 1);
        snprintf(back, sizeof(back), "%.*s", static_cast<int>(XeImageFileName->Length), XeImageFileName->Buffer);
        if (char* end = strrchr(back, '\\'))
        {
            *end = 0;
        }
        unlink("\\??\\D:");
        if (link("\\??\\D:", folder))
        {
            XLaunchNewImageA(image, data);
        }
        // Only if it didn't work: this title needs its own again.
        unlink("\\??\\D:");
        link("\\??\\D:", back);
        return false;
    }

    namespace
    {
        // The drives that are the player's: not the one with the dashboard, nor those that are cleared.
        class Drives final : public FtpFiles
        {
        public:
            bool list(const std::string& path, std::vector<FtpEntry>& out) override
            {
                if (path == "/")
                {
                    for (const char letter : { 'E', 'F', 'G' })
                    {
                        u32 total, free;
                        if (consoleDrive(letter, total, free) && total)
                        {
                            out.push_back({ std::string(1, letter), 0, true });
                        }
                    }
                    return true;
                }
                char here[280];
                if (!where(path, here))
                {
                    return false;
                }
                char pattern[288];
                snprintf(pattern, sizeof(pattern), "%s%s*", here, here[strlen(here) - 1] == '\\' ? "" : "\\");
                WIN32_FIND_DATAA found;
                const HANDLE search = FindFirstFileA(pattern, &found);
                if (search == INVALID_HANDLE_VALUE)
                {
                    FtpEntry entry;
                    return find(path, entry) && entry.folder;   // an empty one
                }
                do
                {
                    out.push_back({ found.cFileName, static_cast<u64>(found.nFileSizeHigh) << 32 | found.nFileSizeLow, (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 });
                } while (out.size() < 4000 && FindNextFileA(search, &found));
                FindClose(search);
                return true;
            }

            bool find(const std::string& path, FtpEntry& out) override
            {
                char here[280];
                if (!where(path, here))
                {
                    return false;
                }
                if (path.size() == 2)
                {
                    u32 total, free;
                    out.folder = true;
                    return consoleDrive(path[1], total, free) && total;
                }
                WIN32_FIND_DATAA found;
                const HANDLE search = FindFirstFileA(here, &found);
                if (search == INVALID_HANDLE_VALUE)
                {
                    return false;
                }
                FindClose(search);
                out.name = found.cFileName;
                out.size = static_cast<u64>(found.nFileSizeHigh) << 32 | found.nFileSizeLow;
                out.folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                return true;
            }

            void* open(const std::string& path, bool write) override
            {
                char here[280];
                if (!where(path, here) || path.size() < 4)
                {
                    return nullptr;
                }
                const HANDLE file = CreateFileA(here, write ? GENERIC_WRITE : GENERIC_READ, write ? 0 : FILE_SHARE_READ, nullptr, write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                return file == INVALID_HANDLE_VALUE ? nullptr : file;
            }

            bool seek(void* file, u64 at) override
            {
                LONG high = static_cast<LONG>(at >> 32);
                return SetFilePointer(file, static_cast<LONG>(at & 0xFFFFFFFF), &high, FILE_BEGIN) != 0xFFFFFFFF;
            }

            size_t read(void* file, void* data, size_t size) override
            {
                DWORD got = 0;
                return ReadFile(file, data, static_cast<DWORD>(size), &got, nullptr) ? got : 0;
            }

            size_t write(void* file, const void* data, size_t size) override
            {
                DWORD put = 0;
                return WriteFile(file, data, static_cast<DWORD>(size), &put, nullptr) ? put : 0;
            }

            void close(void* file) override { CloseHandle(file); }

            bool remove(const std::string& path, bool folder) override
            {
                char here[280];
                return where(path, here) && path.size() > 3 && (folder ? RemoveDirectoryA(here) : DeleteFileA(here));
            }

            bool makeFolder(const std::string& path) override
            {
                char here[280];
                return where(path, here) && CreateDirectoryA(here, nullptr);
            }

            bool rename(const std::string& from, const std::string& to) override
            {
                char a[280], b[280];
                return where(from, a) && where(to, b) && MoveFileA(a, b);
            }

        private:
            // "/E/Games" as "E:\Games", and then as the system has it.
            static bool where(const std::string& path, char (&out)[280])
            {
                if (path.size() < 2 || (path.size() > 2 && path[2] != '/') || (path[1] & ~32) < 'E' || (path[1] & ~32) > 'G')
                {
                    return false;
                }
                std::string plain = std::string(1, path[1]) + ":\\" + (path.size() > 3 ? path.substr(3) : "");
                for (char& c : plain)
                {
                    c = c == '/' ? '\\' : c;
                }
                return local(plain.c_str(), out);
            }
        };

        Drives g_drives;
    }

    FtpFiles* consoleFiles() { return &g_drives; }
}

namespace nx
{
    // --- Files on any drive ---

    void* consoleOpen(const char* path, bool write)
    {
        char here[280];
        if (!local(path, here))
        {
            return nullptr;
        }
        const HANDLE file = CreateFileA(here, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, write ? 0 : FILE_SHARE_READ, nullptr, write ? OPEN_ALWAYS : OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        return file == INVALID_HANDLE_VALUE ? nullptr : file;
    }

    u64 consoleFileSize(void* file)
    {
        DWORD high = 0;
        const DWORD low = GetFileSize(file, &high);
        return low == 0xFFFFFFFF && GetLastError() != NO_ERROR ? 0 : static_cast<u64>(high) << 32 | low;
    }

    bool consoleSeek(void* file, u64 at)
    {
        LONG high = static_cast<LONG>(at >> 32);
        return SetFilePointer(file, static_cast<LONG>(at & 0xFFFFFFFF), &high, FILE_BEGIN) != 0xFFFFFFFF || GetLastError() == NO_ERROR;
    }

    size_t consoleRead(void* file, void* data, size_t size)
    {
        DWORD got = 0;
        return ReadFile(file, data, static_cast<DWORD>(size), &got, nullptr) ? got : 0;
    }

    size_t consoleWrite(void* file, const void* data, size_t size)
    {
        DWORD put = 0;
        return WriteFile(file, data, static_cast<DWORD>(size), &put, nullptr) ? put : 0;
    }

    bool consoleCut(void* file) { return SetEndOfFile(file) != FALSE; }
    void consoleClose(void* file) { CloseHandle(file); }

    bool consoleRemove(const char* path, bool folder)
    {
        char here[280];
        return local(path, here) && strlen(path) > 3 && (folder ? RemoveDirectoryA(here) : DeleteFileA(here));
    }

    bool consoleMakeFolder(const char* path)
    {
        char here[280];
        return local(path, here) && CreateDirectoryA(here, nullptr);
    }

    bool consoleRename(const char* from, const char* to)
    {
        char a[280], b[280];
        return local(from, a) && local(to, b) && MoveFileA(a, b);
    }

    bool consoleInfo(const char* path, u64& size, bool& folder)
    {
        size = 0;
        folder = false;
        char here[280];
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!local(path, here) || !GetFileAttributesExA(here, GetFileExInfoStandard, &data))
        {
            return false;
        }
        size = static_cast<u64>(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
        folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        return true;
    }

    bool consoleAttributes(const char* path, u32& attributes, u64 (&times)[3])
    {
        char here[280];
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!local(path, here) || !GetFileAttributesExA(here, GetFileExInfoStandard, &data))
        {
            return false;
        }
        attributes = data.dwFileAttributes;
        const FILETIME* const each[3] = { &data.ftCreationTime, &data.ftLastWriteTime, &data.ftLastAccessTime };
        for (int i = 0; i < 3; i++)
        {
            times[i] = static_cast<u64>(each[i]->dwHighDateTime) << 32 | each[i]->dwLowDateTime;
        }
        return true;
    }

    bool consoleSetAttributes(const char* path, u32 attributes)
    {
        char here[280];
        return local(path, here) && SetFileAttributesA(here, attributes) != FALSE;
    }

    bool consoleSetTimes(const char* path, const u64 (&times)[3])
    {
        char here[280];
        if (!local(path, here))
        {
            return false;
        }
        // A folder opens only with backup semantics.
        const HANDLE file = CreateFileA(here, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        FILETIME each[3];
        for (int i = 0; i < 3; i++)
        {
            each[i].dwLowDateTime = static_cast<DWORD>(times[i]);
            each[i].dwHighDateTime = static_cast<DWORD>(times[i] >> 32);
        }
        const BOOL done = SetFileTime(file, times[0] ? &each[0] : nullptr, times[2] ? &each[2] : nullptr, times[1] ? &each[1] : nullptr);
        CloseHandle(file);
        return done != FALSE;
    }

    bool consoleFlush(void* file) { return FlushFileBuffers(file) != FALSE; }

    // --- Drives ---

    bool consoleMount(char letter, const char* where)
    {
        letter = upper(letter);
        device(letter);   // the usual ones first
        if (letter < 'A' || letter > 'Z' || where == nullptr || strncmp(where, "\\Device\\", 8) != 0 || strlen(where) >= sizeof(g_devices[0]))
        {
            return false;
        }
        // D is the system's own name for the title's drive, which its files are read from.
        char name[24];
        if (letter == 'D')
        {
            snprintf(name, sizeof(name), "%s", "\\??\\D:");
        }
        else
        {
            snprintf(name, sizeof(name), "\\??\\Nexgen-%c:", letter);
        }
        unlink(name);
        snprintf(g_devices[letter - 'A'], sizeof(g_devices[0]), "%s", where);
        return link(name, where);
    }

    bool consoleUnmount(char letter)
    {
        letter = upper(letter);
        if (letter < 'A' || letter > 'Z' || device(letter) == nullptr)
        {
            return false;
        }
        if (letter == 'D')
        {
            // Back to the title's own folder, which its files are read from.
            char back[320];
            snprintf(back, sizeof(back), "%.*s", static_cast<int>(XeImageFileName->Length), XeImageFileName->Buffer);
            if (char* end = strrchr(back, '\\'))
            {
                *end = 0;
            }
            unlink("\\??\\D:");
            snprintf(g_devices['D' - 'A'], sizeof(g_devices[0]), "%s", "\\Device\\CdRom0");
            return link("\\??\\D:", back);
        }
        char name[24];
        snprintf(name, sizeof(name), "\\??\\Nexgen-%c:", letter);
        unlink(name);
        g_devices[letter - 'A'][0] = 0;
        return true;
    }

    namespace
    {
        std::string linked(char letter);
    }

    std::string consoleMounted(char letter)
    {
        // What the kernel really links it to, whoever mounted it; then what this title set.
        const std::string link = linked(upper(letter));
        if (!link.empty())
        {
            return link;
        }
        const char* where = device(letter);
        return where ? where : "";
    }

    bool consoleDismount(const char* where)
    {
        OBJECT_STRING name;
        RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), where);
        return NT_SUCCESS(IoDismountVolumeByName(&name));
    }

    u32 consoleMemoryUnits()
    {
        // The top slots in the low bits, the bottom ones from bit 16.
        const DWORD in = XGetDevices(XDEVICE_TYPE_MEMORY_UNIT);
        u32 out = 0;
        for (u32 port = 0; port < 4; port++)
        {
            out |= (in & (1u << port)) ? 1u << (port * 2) : 0;
            out |= (in & (1u << (port + 16))) ? 1u << (port * 2 + 1) : 0;
        }
        return out;
    }

    char consoleMountMemoryUnit(u32 port, u32 slot)
    {
        CHAR letter = 0;
        if (port >= 4 || slot >= 2 || XMountMUA(port, slot == 0 ? XDEVICE_TOP_SLOT : XDEVICE_BOTTOM_SLOT, &letter) != ERROR_SUCCESS)
        {
            return 0;
        }
        return letter;
    }

    bool consoleUnmountMemoryUnit(u32 port, u32 slot)
    {
        return port < 4 && slot < 2 && XUnmountMU(port, slot == 0 ? XDEVICE_TOP_SLOT : XDEVICE_BOTTOM_SLOT) == ERROR_SUCCESS;
    }

    bool consoleFormat(const char* where, u32 clusterBytes)
    {
        if (where == nullptr || strncmp(where, "\\Device\\Harddisk", 16) != 0 || clusterBytes < 512 || (clusterBytes & (clusterBytes - 1)))
        {
            return false;
        }
        consoleDismount(where);
        OBJECT_STRING name;
        RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), where);
        return XapiFormatFATVolumeEx(&name, clusterBytes) != FALSE;
    }

    // --- A whole disk ---

    void* consoleOpenDisk(u32 which, bool write)
    {
        if (which > 1)
        {
            return nullptr;
        }
        char path[48];
        snprintf(path, sizeof(path), "\\Device\\Harddisk%u\\Partition0", static_cast<unsigned>(which));
        OBJECT_STRING name;
        RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), path);
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr);
        IO_STATUS_BLOCK status;
        HANDLE disk = nullptr;
        const ACCESS_MASK access = SYNCHRONIZE | GENERIC_READ | (write ? GENERIC_WRITE : 0);
        if (!NT_SUCCESS(NtOpenFile(&disk, access, &attributes, &status, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_ALERT | FILE_NO_INTERMEDIATE_BUFFERING)))
        {
            return nullptr;
        }
        return disk;
    }

    bool consoleDiskSize(void* disk, u64& sectors, u32& sectorBytes)
    {
        FILE_FS_SIZE_INFORMATION size;
        memset(&size, 0, sizeof(size));
        IO_STATUS_BLOCK status;
        if (!NT_SUCCESS(NtQueryVolumeInformationFile(disk, &status, &size, sizeof(size), FileFsSizeInformation)) || size.BytesPerSector == 0)
        {
            return false;
        }
        sectorBytes = size.BytesPerSector;
        sectors = static_cast<u64>(size.TotalAllocationUnits.QuadPart) * size.SectorsPerAllocationUnit;
        return true;
    }

    namespace
    {
        // Through memory the disk can be read into straight: whole pages, a sector at a time if it must be.
        bool sectors(void* disk, u64 sector, u32 count, u32 sectorBytes, void* data, bool write)
        {
            const ULONG bytes = count * sectorBytes;
            void* page = XPhysicalAlloc(bytes, MAXULONG_PTR, 4096, PAGE_READWRITE);
            if (page == nullptr)
            {
                return false;
            }
            if (write)
            {
                memcpy(page, data, bytes);
            }
            LARGE_INTEGER at;
            at.QuadPart = static_cast<LONGLONG>(sector * sectorBytes);
            IO_STATUS_BLOCK status;
            const NTSTATUS done = write ? NtWriteFile(disk, nullptr, nullptr, nullptr, &status, page, bytes, &at) : NtReadFile(disk, nullptr, nullptr, nullptr, &status, page, bytes, &at);
            if (NT_SUCCESS(done) && !write)
            {
                memcpy(data, page, bytes);
            }
            XPhysicalFree(page);
            return NT_SUCCESS(done) && status.Information == bytes;
        }
    }

    bool consoleReadSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, void* out)
    {
        return count && sectorBytes && static_cast<u64>(count) * sectorBytes <= 1024 * 1024 && sectors(disk, sector, count, sectorBytes, out, false);
    }
    bool consoleWriteSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, const void* data)
    {
        return count && sectorBytes && static_cast<u64>(count) * sectorBytes <= 1024 * 1024 && sectors(disk, sector, count, sectorBytes, const_cast<void*>(data), true);
    }
    void consoleCloseDisk(void* disk) { NtClose(disk); }

    bool consolePartition(u32 disk, u32 number, u64& start, u64& sectors)
    {
        start = sectors = 0;
        if (disk > 1 || number < 1 || number > 14)
        {
            return false;
        }
        // As the system's disk driver answers IOCTL_DISK_GET_PARTITION_INFO; not in the SDK's headers.
        struct PartitionInformation
        {
            LARGE_INTEGER StartingOffset;
            LARGE_INTEGER PartitionLength;
            ULONG HiddenSectors;
            ULONG PartitionNumber;
            UCHAR PartitionType;
            BOOLEAN BootIndicator;
            BOOLEAN RecognizedPartition;
            BOOLEAN RewritePartition;
        };
        constexpr ULONG kGetPartitionInfo = 0x00074004;
        char path[48];
        snprintf(path, sizeof(path), "\\Device\\Harddisk%u\\Partition%u", static_cast<unsigned>(disk), static_cast<unsigned>(number));
        OBJECT_STRING name;
        RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), path);
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr);
        IO_STATUS_BLOCK status;
        HANDLE handle = nullptr;
        if (!NT_SUCCESS(NtOpenFile(&handle, SYNCHRONIZE | GENERIC_READ, &attributes, &status, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_ALERT)))
        {
            return false;
        }
        PartitionInformation info;
        memset(&info, 0, sizeof(info));
        const bool fine = NT_SUCCESS(NtDeviceIoControlFile(handle, nullptr, nullptr, nullptr, &status, kGetPartitionInfo, nullptr, 0, &info, sizeof(info)));
        NtClose(handle);
        if (!fine || info.PartitionLength.QuadPart <= 0)
        {
            return false;
        }
        start = static_cast<u64>(info.StartingOffset.QuadPart) / 512;
        sectors = static_cast<u64>(info.PartitionLength.QuadPart) / 512;
        return true;
    }

    // --- Ports and memory ---

    u32 consoleIn(u32 port, u32 bytes)
    {
        const unsigned short p = static_cast<unsigned short>(port);
        return bytes == 1 ? static_cast<u32>(_inp(p)) : bytes == 2 ? static_cast<u32>(_inpw(p)) : static_cast<u32>(_inpd(p));
    }

    void consoleOut(u32 port, u32 value, u32 bytes)
    {
        const unsigned short p = static_cast<unsigned short>(port);
        if (bytes == 1) _outp(p, static_cast<int>(value & 0xFF));
        else if (bytes == 2) _outpw(p, static_cast<unsigned short>(value));
        else _outpd(p, static_cast<unsigned long>(value));
    }

    u32 consolePeek(u32 address, u32 bytes)
    {
        const volatile u8* at = reinterpret_cast<const volatile u8*>(static_cast<uintptr_t>(address));
        return bytes == 1 ? *at : bytes == 2 ? *reinterpret_cast<const volatile u16*>(at) : *reinterpret_cast<const volatile u32*>(at);
    }

    void consolePoke(u32 address, u32 value, u32 bytes)
    {
        volatile u8* at = reinterpret_cast<volatile u8*>(static_cast<uintptr_t>(address));
        if (bytes == 1) *at = static_cast<u8>(value);
        else if (bytes == 2) *reinterpret_cast<volatile u16*>(at) = static_cast<u16>(value);
        else *reinterpret_cast<volatile u32*>(at) = value;
    }

    // Page by page, as the kernel has them mapped. Its own large pages (memory at 0x80000000, the chips above
    // 0xFD000000, the flash) are answered as the small ones are.
    bool consoleReadable(u32 address, u32 bytes)
    {
        if (bytes == 0 || address + (bytes - 1) < address)
        {
            return false;
        }
        const u32 last = (address + bytes - 1) & ~0xFFFu;
        for (u32 page = address & ~0xFFFu;; page += 0x1000)
        {
            if (!MmIsAddressValid(reinterpret_cast<void*>(static_cast<uintptr_t>(page))))
            {
                return false;
            }
            if (page == last)
            {
                return true;
            }
        }
    }

    bool consoleWritable(u32 address, u32 bytes)
    {
        if (!consoleReadable(address, bytes))
        {
            return false;
        }
        const u32 last = (address + bytes - 1) & ~0xFFFu;
        for (u32 page = address & ~0xFFFu;; page += 0x1000)
        {
            const ULONG protect = MmQueryAddressProtect(reinterpret_cast<void*>(static_cast<uintptr_t>(page))) & 0xFF;
            if (!(protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            {
                return false;
            }
            if (page == last)
            {
                return true;
            }
        }
    }

    u32 consoleMapPhysical(u32 physical, u32 bytes)
    {
        if (bytes == 0 || physical + (bytes - 1) < physical)
        {
            return 0;
        }
        void* at = MmMapIoSpace(physical, bytes, PAGE_READWRITE | PAGE_NOCACHE);
        return static_cast<u32>(reinterpret_cast<uintptr_t>(at));
    }

    void consoleUnmapPhysical(u32 address, u32 bytes)
    {
        if (address != 0 && bytes != 0)
        {
            MmUnmapIoSpace(reinterpret_cast<void*>(static_cast<uintptr_t>(address)), bytes);
        }
    }

    u32 consolePhysicalOf(u32 address)
    {
        void* at = reinterpret_cast<void*>(static_cast<uintptr_t>(address));
        return MmIsAddressValid(at) ? static_cast<u32>(MmGetPhysicalAddress(at)) : 0;
    }

    bool consolePortSteps(const u32* steps, u32 count, std::vector<u32>& read, const u16* words, u32 wordCount)
    {
        // The disk's interrupt held off meanwhile, as the system's driver would answer it.
        KIRQL level = 0;
        HalGetInterruptVector(0x0E, &level);
        const KIRQL was = KfRaiseIrql(level);
        // Every step runs, even after a wait has run out of time: the last are often what puts things back.
        bool fine = true;
        u32 used = 0;
        for (u32 i = 0; i < count; i++)
        {
            const u32* s = steps + i * 4;
            const unsigned short port = static_cast<unsigned short>(s[1]);
            switch (static_cast<PortStep>(s[0]))
            {
            case PortStep::Out8: _outp(port, static_cast<int>(s[2] & 0xFF)); break;
            case PortStep::Out16: _outpw(port, static_cast<unsigned short>(s[2])); break;
            case PortStep::Out32: _outpd(port, static_cast<unsigned long>(s[2])); break;
            case PortStep::In8: read.push_back(static_cast<u32>(_inp(port))); break;
            case PortStep::In16: read.push_back(static_cast<u32>(_inpw(port))); break;
            case PortStep::In32: read.push_back(static_cast<u32>(_inpd(port))); break;
            case PortStep::WaitFor:
            {
                // Until (port & mask) == value, for up to two seconds.
                bool there = false;
                for (u32 tries = 0; tries < 200000 && !there; tries++)
                {
                    there = (static_cast<u32>(_inp(port)) & s[3]) == s[2];
                    if (!there)
                    {
                        KeStallExecutionProcessor(10);
                    }
                }
                fine = fine && there;
                break;
            }
            case PortStep::Stall: KeStallExecutionProcessor(s[2] < 100000 ? s[2] : 100000); break;
            case PortStep::ReadWords:
                for (u32 k = 0; k < s[2] && k < 65536; k++)
                {
                    read.push_back(static_cast<u32>(_inpw(port)));
                }
                break;
            case PortStep::WriteWords:
                for (u32 k = 0; k < s[2] && used < wordCount; k++)
                {
                    _outpw(port, words[used++]);
                }
                break;
            default: fine = false; break;
            }
        }
        KfLowerIrql(was);
        return fine;
    }
}

namespace nx
{
    // --- Settings ---

    bool consoleSetting(u32 index, std::string& bytes, u32& type)
    {
        u8 value[256];
        ULONG kind = 0, got = 0;
        if (!NT_SUCCESS(ExQueryNonVolatileSetting(index, &kind, value, sizeof(value), &got)) || got > sizeof(value))
        {
            return false;
        }
        bytes.assign(reinterpret_cast<const char*>(value), got);
        type = kind;
        return true;
    }

    bool consoleSetSetting(u32 index, u32 type, const std::string& bytes)
    {
        if (bytes.empty() || bytes.size() > 256)
        {
            return false;
        }
        u8 value[256];
        memcpy(value, bytes.data(), bytes.size());
        return NT_SUCCESS(ExSaveNonVolatileSetting(index, type, value, static_cast<ULONG>(bytes.size())));
    }

    bool consoleFormatMemoryUnit(u32 port, u32 slot)
    {
        if (port >= 4 || slot >= 2)
        {
            return false;
        }
        const DWORD at = slot == 0 ? XDEVICE_TOP_SLOT : XDEVICE_BOTTOM_SLOT;
        XUnmountMU(port, at);   // if it was mounted
        // A device for it, as the system names it, then the system's formatter over that.
        char buffer[64];
        OBJECT_STRING name;
        name.Length = 0;
        name.MaximumLength = sizeof(buffer) - 1;
        name.Buffer = buffer;
        if (!NT_SUCCESS(MU_CreateDeviceObject(port, at, &name)))
        {
            return false;
        }
        const BOOL done = XapiFormatFATVolumeEx(&name, 16384);
        MU_CloseDeviceObject(port, at);
        return done != FALSE;
    }

    // --- The clock, launching, the console ---

    void consoleClock(int (&parts)[7])
    {
        LARGE_INTEGER now;
        KeQuerySystemTime(&now);
        TIME_FIELDS fields;
        RtlTimeToTimeFields(&now, &fields);
        const int values[7] = { fields.Year, fields.Month, fields.Day, fields.Hour, fields.Minute, fields.Second, fields.Weekday };
        for (int i = 0; i < 7; i++)
        {
            parts[i] = values[i];
        }
    }

    bool consoleSetClock(int year, int month, int day, int hour, int minute, int second)
    {
        TIME_FIELDS fields;
        memset(&fields, 0, sizeof(fields));
        fields.Year = static_cast<CSHORT>(year);
        fields.Month = static_cast<CSHORT>(month);
        fields.Day = static_cast<CSHORT>(day);
        fields.Hour = static_cast<CSHORT>(hour);
        fields.Minute = static_cast<CSHORT>(minute);
        fields.Second = static_cast<CSHORT>(second);
        LARGE_INTEGER when;
        return RtlTimeFieldsToTime(&fields, &when) && NT_SUCCESS(NtSetSystemTime(&when, nullptr));
    }

    u32 consoleLaunchKind()
    {
        DWORD kind = 0;
        static LAUNCH_DATA data;
        return XGetLaunchInfo(&kind, &data) == ERROR_SUCCESS ? kind : 0xFFFFFFFF;
    }

    std::string consoleLaunchData()
    {
        DWORD kind = 0;
        static LAUNCH_DATA data;
        if (XGetLaunchInfo(&kind, &data) != ERROR_SUCCESS)
        {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(&data), sizeof(data));
    }

    bool consoleLaunchWith(const char* path, const std::string& data)
    {
        static LAUNCH_DATA given;
        memset(&given, 0, sizeof(given));
        memcpy(&given, data.data(), data.size() < sizeof(given) ? data.size() : sizeof(given));
        return launchImage(path, &given);
    }

    void consoleDashboardAt(u32 reason, u32 which)
    {
        LD_LAUNCH_DASHBOARD launch;
        memset(&launch, 0, sizeof(launch));
        launch.dwReason = reason;
        launch.dwParameter1 = which;
        XLaunchNewImageA(nullptr, reinterpret_cast<PLAUNCH_DATA>(&launch));
    }

    u32 consoleMemoryMegabytes()
    {
        MEMORYSTATUS status;
        memset(&status, 0, sizeof(status));
        GlobalMemoryStatus(&status);
        return static_cast<u32>((status.dwTotalPhys + 512 * 1024) / (1024 * 1024));
    }

    u32 consolePciRead(u32 bus, u32 device, u32 function, u32 offset)
    {
        if (bus > 255 || device > 31 || function > 7 || offset > 252 || (offset & 3))
        {
            return 0xFFFFFFFF;
        }
        // As the console's system numbers a slot: the device above, its function in the low three bits.
        const ULONG slot = (device << 5) | function;
        ULONG value = 0xFFFFFFFF;
        HalReadWritePCISpace(bus, slot, offset, &value, sizeof(value), FALSE);
        return value;
    }

    u64 consoleMsr(u32 index)
    {
        u32 low = 0, high = 0;
        __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(index));
        return static_cast<u64>(high) << 32 | low;
    }

    u32 consoleTvEncoderOption(u32 option, u32 parameter)
    {
        // The graphics chip's registers, as Direct3D gives them.
        ULONG result = 0;
        AvSendTVEncoderOption(reinterpret_cast<PVOID>(0xFD000000), option, parameter, &result);
        return result;
    }

    bool consoleRefurb(u32& powerOns, u64& firstSet)
    {
        XBOX_REFURB_INFO info;
        memset(&info, 0, sizeof(info));
        if (!NT_SUCCESS(ExReadWriteRefurbInfo(&info, sizeof(info), FALSE)))
        {
            return false;
        }
        powerOns = info.PowerCycleCount;
        firstSet = static_cast<u64>(info.FirstSetTime.QuadPart);
        return true;
    }

    bool consoleShuttingDown() { return HalIsResetOrShutdownPending() != FALSE; }

    int consolePowerDownMinutes()
    {
        // In milliseconds; all ones when it won't.
        const ULONG left = XAutoPowerDownTimeRemaining();
        return left == 0 || left == 0xFFFFFFFF ? -1 : static_cast<int>(left / 60000);
    }

    // --- The network ---

    u32 consoleLink() { return XNetGetEthernetLinkStatus(); }

    namespace
    {
        // The system's block, as large as it might be: what it is beyond 512 bytes isn't known, so it is kept as it was.
        struct NetBlock
        {
            u8 bytes[4096];
        };
        extern "C" NTSTATUS __attribute__((__stdcall__)) XNetLoadConfigParams(void* params);
        extern "C" NTSTATUS __attribute__((__stdcall__)) XNetSaveConfigParams(const void* params);
        extern "C" NTSTATUS __attribute__((__stdcall__)) XNetGetConfigStatus(void* status);
    }

    std::string consoleNetConfig()
    {
        static NetBlock block;
        memset(&block, 0, sizeof(block));
        if (!NT_SUCCESS(XNetLoadConfigParams(&block)))
        {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(block.bytes), 512);
    }

    bool consoleSetNetConfig(const std::string& bytes)
    {
        static NetBlock block;
        memset(&block, 0, sizeof(block));
        if (bytes.empty() || bytes.size() > 512 || !NT_SUCCESS(XNetLoadConfigParams(&block)))
        {
            return false;
        }
        memcpy(block.bytes, bytes.data(), bytes.size());
        return NT_SUCCESS(XNetSaveConfigParams(&block));
    }

    std::string consoleNetStatus()
    {
        // Its flags, then its address, mask, gateway, two name servers and the DHCP server: four bytes each.
        static u8 status[512];
        memset(status, 0, sizeof(status));
        XNetGetConfigStatus(status);
        return std::string(reinterpret_cast<const char*>(status), 28);
    }

    // --- What the kernel has, and keeps ---

    namespace
    {
        // The names in one of the kernel's folders of objects, as "\Device" or "\??".
        void objects(const char* folder, std::vector<std::string>& out)
        {
            OBJECT_STRING name;
            RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), folder);
            OBJECT_ATTRIBUTES attributes;
            InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr);
            HANDLE directory = nullptr;
            if (!NT_SUCCESS(NtOpenDirectoryObject(&directory, &attributes)))
            {
                return;
            }
            alignas(8) u8 buffer[512];
            ULONG context = 0;
            for (bool first = true; out.size() < 256; first = false)
            {
                ULONG returned = 0;
                const ULONG before = context;
                if (!NT_SUCCESS(NtQueryDirectoryObject(directory, buffer, sizeof(buffer), first ? TRUE : FALSE, &context, &returned)) || returned == 0 ||
                    (!first && context == before))
                {
                    break;
                }
                const OBJECT_DIRECTORY_INFORMATION* entry = reinterpret_cast<const OBJECT_DIRECTORY_INFORMATION*>(buffer);
                if (entry->Name.Buffer && entry->Name.Length)
                {
                    out.emplace_back(entry->Name.Buffer, entry->Name.Length);
                }
            }
            NtClose(directory);
        }

        // Where the kernel links a drive letter, or empty.
        std::string linked(char letter)
        {
            char path[8] = "\\??\\X:";
            path[4] = letter;
            OBJECT_STRING name;
            RtlInitAnsiString(reinterpret_cast<PANSI_STRING>(&name), path);
            OBJECT_ATTRIBUTES attributes;
            InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr);
            HANDLE link = nullptr;
            if (!NT_SUCCESS(NtOpenSymbolicLinkObject(&link, &attributes)))
            {
                return {};
            }
            char target[260];
            OBJECT_STRING to;
            to.Length = 0;
            to.MaximumLength = sizeof(target);
            to.Buffer = target;
            const bool got = NT_SUCCESS(NtQuerySymbolicLinkObject(link, &to, nullptr));
            NtClose(link);
            return got ? std::string(target, to.Length) : std::string();
        }
    }

    void consoleDevices(std::vector<std::string>& out) { objects("\\Device", out); }

    void consoleDriveLetters(std::vector<std::string>& out)
    {
        std::vector<std::string> all;
        objects("\\??", all);
        for (const std::string& name : all)
        {
            if (name.size() == 2 && name[1] == ':')
            {
                out.push_back(name.substr(0, 1));
            }
        }
    }

    bool consoleVolume(char letter, std::string& label, u32& serial, std::string& system)
    {
        label.clear();
        system.clear();
        serial = 0;
        char root[4] = "X:\\";
        root[0] = upper(letter);
        char labelText[64] = "", systemText[32] = "";
        DWORD number = 0, longest = 0, flags = 0;
        if (!GetVolumeInformationA(root, labelText, sizeof(labelText), &number, &longest, &flags, systemText, sizeof(systemText)))
        {
            return false;
        }
        label = labelText;
        system = systemText;
        serial = number;
        return true;
    }

    bool consoleMemoryStats(u64 (&bytes)[8])
    {
        for (u64& b : bytes)
        {
            b = 0;
        }
        MM_STATISTICS s;
        memset(&s, 0, sizeof(s));
        s.Length = sizeof(s);
        if (!NT_SUCCESS(MmQueryStatistics(&s)))
        {
            return false;
        }
        const u64 page = 4096;
        const u64 values[8] = { s.TotalPhysicalPages * page, s.AvailablePages * page, s.VirtualMemoryBytesCommitted, s.VirtualMemoryBytesReserved,
                                s.PoolPagesCommitted * page, s.StackPagesCommitted * page, s.ImagePagesCommitted * page, s.CachePagesCommitted * page };
        for (int i = 0; i < 8; i++)
        {
            bytes[i] = values[i];
        }
        return true;
    }

    u64 consoleUptime() { return KeTickCount; }

    bool consoleProcessStats(u32& threads, u32& handles)
    {
        PS_STATISTICS s;
        memset(&s, 0, sizeof(s));
        s.Length = sizeof(s);
        threads = handles = 0;
        if (!NT_SUCCESS(PsQueryStatistics(&s)))
        {
            return false;
        }
        threads = s.ThreadCount;
        handles = s.HandleCount;
        return true;
    }

    bool consoleSetScratch(u32 bits) { return NT_SUCCESS(HalWriteSMCScratchRegister(bits)); }
    void consoleSecureTrayEject() { HalEnableSecureTrayEject(); }

    u32 consoleKeepMemory(u32 bytes)
    {
        if (bytes == 0 || bytes > 32 * 1024 * 1024)
        {
            return 0;
        }
        void* kept = MmAllocateContiguousMemoryEx(bytes, 0, 0xFFFFFFFF, 4096, PAGE_READWRITE);
        if (kept == nullptr)
        {
            return 0;
        }
        MmPersistContiguousMemory(kept, bytes, TRUE);
        return static_cast<u32>(reinterpret_cast<uintptr_t>(kept));
    }

    void consoleReleaseMemory(u32 address)
    {
        void* kept = reinterpret_cast<void*>(static_cast<uintptr_t>(address));
        if (kept && MmIsAddressValid(kept))
        {
            MmPersistContiguousMemory(kept, MmQueryAllocationSize(kept), FALSE);
            MmFreeContiguousMemory(kept);
        }
    }

    u32 consoleFileCache() { return FscGetCacheSize(); }
    bool consoleSetFileCache(u32 pages) { return pages > 0 && pages <= 8192 && NT_SUCCESS(FscSetCacheSize(pages)); }
}
