#include "platform/console.h"
#include "net/ftp.h"
#include "base/log.h"

#include <xtl.h>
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
        constexpr UCHAR kSettings = 0xA8;     // the memory of keys and settings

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
        return address < 256 && command < 256 && at != kSettings && read(at, static_cast<UCHAR>(command), value, word) ? static_cast<int>(value) : -1;
    }

    bool consoleBusWrite(u32 address, u32 command, u32 value, bool word)
    {
        const UCHAR at = static_cast<UCHAR>(address & 0xFE);
        return address < 256 && command < 256 && at != kSettings && write(at, static_cast<UCHAR>(command), value, word);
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

    bool consoleLaunch(const char* path)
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
            XLaunchNewImageA(image, nullptr);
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

    // --- Drives ---

    bool consoleMount(char letter, const char* where)
    {
        letter = upper(letter);
        device(letter);   // the usual ones first
        if (letter < 'A' || letter > 'Z' || letter == 'D' || where == nullptr || strncmp(where, "\\Device\\", 8) != 0 || strlen(where) >= sizeof(g_devices[0]))
        {
            return false;
        }
        char name[24];
        snprintf(name, sizeof(name), "\\??\\Nexgen-%c:", letter);
        unlink(name);
        snprintf(g_devices[letter - 'A'], sizeof(g_devices[0]), "%s", where);
        return link(name, where);
    }

    bool consoleUnmount(char letter)
    {
        letter = upper(letter);
        if (letter < 'A' || letter > 'Z' || letter == 'D' || device(letter) == nullptr)
        {
            return false;
        }
        char name[24];
        snprintf(name, sizeof(name), "\\??\\Nexgen-%c:", letter);
        unlink(name);
        g_devices[letter - 'A'][0] = 0;
        return true;
    }

    std::string consoleMounted(char letter)
    {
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
