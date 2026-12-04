#include "platform/console.h"

#include <xtl.h>

#include <stdio.h>
#include <string.h>

// Files on the Xbox 360's drives, by the names they are mounted as ("hdd:\Folder\File"): the same calls as the original
// Xbox's, so that Xbox::File and Xbox360::File and the listings work on both.
namespace nx
{
    void consoleList(const char* path, bool folders, std::vector<std::string>& out)
    {
        char pattern[300];
        const size_t length = strlen(path);
        snprintf(pattern, sizeof(pattern), "%s%s*", path, length && path[length - 1] == '\\' ? "" : "\\");
        WIN32_FIND_DATA found;
        const HANDLE search = FindFirstFile(pattern, &found);
        if (search == INVALID_HANDLE_VALUE)
        {
            return;
        }
        do
        {
            const bool folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (folder == folders && found.cFileName[0] != '.' && out.size() < 4000)
            {
                out.push_back(found.cFileName);
            }
        } while (FindNextFile(search, &found));
        FindClose(search);
    }

    void* consoleOpen(const char* path, bool write)
    {
        const HANDLE file = CreateFile(path, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, write ? 0 : FILE_SHARE_READ, nullptr, write ? OPEN_ALWAYS : OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        return file == INVALID_HANDLE_VALUE ? nullptr : file;
    }

    u64 consoleFileSize(void* file)
    {
        LARGE_INTEGER size;
        return GetFileSizeEx(file, &size) ? static_cast<u64>(size.QuadPart) : 0;
    }

    bool consoleSeek(void* file, u64 at)
    {
        LARGE_INTEGER to;
        to.QuadPart = static_cast<LONGLONG>(at);
        return SetFilePointerEx(file, to, nullptr, FILE_BEGIN) != FALSE;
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
    bool consoleRemove(const char* path, bool folder) { return (folder ? RemoveDirectory(path) : DeleteFile(path)) != FALSE; }
    bool consoleMakeFolder(const char* path) { return CreateDirectory(path, nullptr) != FALSE; }
    bool consoleRename(const char* from, const char* to) { return MoveFile(from, to) != FALSE; }

    bool consoleInfo(const char* path, u64& size, bool& folder)
    {
        size = 0;
        folder = false;
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!GetFileAttributesEx(path, GetFileExInfoStandard, &data))
        {
            return false;
        }
        size = static_cast<u64>(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
        folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        return true;
    }

    bool consoleAttributes(const char* path, u32& attributes, u64 (&times)[3])
    {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!GetFileAttributesEx(path, GetFileExInfoStandard, &data))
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

    bool consoleSetAttributes(const char* path, u32 attributes) { return SetFileAttributes(path, attributes) != FALSE; }

    bool consoleSetTimes(const char* path, const u64 (&times)[3])
    {
        // A folder opens only with backup semantics.
        const HANDLE file = CreateFile(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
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

    // --- Whole disks, as sectors: the hard disk, and USB storage 0 to 2. ---

    namespace
    {
        extern "C"
        {
            struct DiskString
            {
                unsigned short length, most;
                char* buffer;
            };
            struct DiskAttributes
            {
                HANDLE root;
                DiskString* name;
                unsigned long attributes;
            };
            struct DiskStatus
            {
                long status;
                unsigned long information;
            };
            struct DiskSizeInformation
            {
                LARGE_INTEGER units, free;
                unsigned long sectorsPerUnit, bytesPerSector;
            };
            long __stdcall NtOpenFile(HANDLE* file, unsigned long access, DiskAttributes* attributes, DiskStatus* status, unsigned long share, unsigned long options);
            long __stdcall NtReadFile(HANDLE file, HANDLE event, void* apc, void* context, DiskStatus* status, void* buffer, unsigned long bytes, LARGE_INTEGER* at);
            long __stdcall NtWriteFile(HANDLE file, HANDLE event, void* apc, void* context, DiskStatus* status, const void* buffer, unsigned long bytes, LARGE_INTEGER* at);
            long __stdcall NtQueryVolumeInformationFile(HANDLE file, DiskStatus* status, void* information, unsigned long bytes, unsigned long kind);
            long __stdcall NtClose(HANDLE handle);
        }
    }

    void* consoleOpenDisk(u32 which, bool write)
    {
        if (which > 3)
        {
            return nullptr;
        }
        char path[48];
        if (which == 0)
        {
            snprintf(path, sizeof(path), "\\Device\\Harddisk0\\Partition0");
        }
        else
        {
            snprintf(path, sizeof(path), "\\Device\\Mass%u", static_cast<unsigned>(which - 1));
        }
        DiskString name = { static_cast<unsigned short>(strlen(path)), static_cast<unsigned short>(strlen(path) + 1), path };
        DiskAttributes attributes = { nullptr, &name, 0x40 };   // case-insensitive
        DiskStatus status = {};
        HANDLE disk = nullptr;
        // Synchronous, alertable, without the system's own buffering, as the original Xbox opens its disk.
        const unsigned long access = SYNCHRONIZE | GENERIC_READ | (write ? GENERIC_WRITE : 0);
        if (NtOpenFile(&disk, access, &attributes, &status, FILE_SHARE_READ | FILE_SHARE_WRITE, 0x10 | 0x08) < 0)
        {
            return nullptr;
        }
        return disk;
    }

    bool consoleDiskSize(void* disk, u64& sectors, u32& sectorBytes)
    {
        DiskSizeInformation size = {};
        DiskStatus status = {};
        if (NtQueryVolumeInformationFile(disk, &status, &size, sizeof(size), 3) < 0 || size.bytesPerSector == 0)   // the volume's size
        {
            return false;
        }
        sectorBytes = size.bytesPerSector;
        sectors = static_cast<u64>(size.units.QuadPart) * size.sectorsPerUnit;
        return true;
    }

    namespace
    {
        // Through memory the disk can be read into straight: whole pages.
        bool diskSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, void* data, bool write)
        {
            const unsigned long bytes = count * sectorBytes;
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
            DiskStatus status = {};
            const long done = write ? NtWriteFile(disk, nullptr, nullptr, nullptr, &status, page, bytes, &at) : NtReadFile(disk, nullptr, nullptr, nullptr, &status, page, bytes, &at);
            if (done >= 0 && !write)
            {
                memcpy(data, page, bytes);
            }
            XPhysicalFree(page);
            return done >= 0 && status.information == bytes;
        }
    }

    bool consoleReadSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, void* out)
    {
        return count && sectorBytes && static_cast<u64>(count) * sectorBytes <= 1024 * 1024 && diskSectors(disk, sector, count, sectorBytes, out, false);
    }
    bool consoleWriteSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, const void* data)
    {
        return count && sectorBytes && static_cast<u64>(count) * sectorBytes <= 1024 * 1024 && diskSectors(disk, sector, count, sectorBytes, const_cast<void*>(data), true);
    }
    void consoleCloseDisk(void* disk) { NtClose(disk); }

    // --- Memory, as the title sees it. The hypervisor keeps the rest, so there is no mapping of physical memory. ---

    // Exported by the kernel, though the XDK's headers don't say so.
    extern "C"
    {
        BOOL NTAPI MmIsAddressValid(PVOID address);
        DWORD NTAPI MmQueryAddressProtect(PVOID address);
        DWORD NTAPI MmGetPhysicalAddress(PVOID address);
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

    // Page by page: 4 KB is the smallest the 360 has, so a bigger page is asked about more than once.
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
            const DWORD protect = MmQueryAddressProtect(reinterpret_cast<void*>(static_cast<uintptr_t>(page))) & 0xFF;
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

    u32 consoleMapPhysical(u32, u32) { return 0; }
    void consoleUnmapPhysical(u32, u32) {}

    u32 consolePhysicalOf(u32 address)
    {
        void* at = reinterpret_cast<void*>(static_cast<uintptr_t>(address));
        return MmIsAddressValid(at) ? static_cast<u32>(MmGetPhysicalAddress(at)) : 0;
    }
}
