#pragma once

#include "platform/platform.h"
#include "platform/save_files.h"
#include "base/log.h"

#include <xtl.h>

#include <stdio.h>
#include <string.h>

// What the two Xboxes do alike, through the Win32-style calls that both their XDKs have (RXDK for the original, RXDK-360
// for the 360): the clock, the media, the saves and memory. Each console's own file includes it, once; what only one
// XDK has stays in that file.
namespace nx
{
    class PlatformXdk : public Platform, private SaveFiles
    {
    public:
        double seconds() override
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            return static_cast<double>(now.QuadPart - m_start.QuadPart) / static_cast<double>(m_frequency.QuadPart);
        }

        void sleep(double seconds) override { Sleep(static_cast<DWORD>(seconds * 1000.0)); }

        bool readFile(const char* path, FileData& out, MemTag tag) override
        {
            char full[kMaxPath];
            return mediaPath(path, "", full) && readWhole(full, out, tag, true, kAnySize);
        }

        // When it was last written, so that live reload sees a script copied over the network.
        u64 fileTime(const char* path) override
        {
            char full[kMaxPath];
            WIN32_FILE_ATTRIBUTE_DATA data;
            if (!mediaPath(path, "", full) || !GetFileAttributesExA(full, GetFileExInfoStandard, &data))
            {
                return 0;
            }
            return (static_cast<u64>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
        }

        bool loadSave(const char* name, FileData& out) override { return loadSafely(name, out); }

        bool writeSave(const char* name, const void* data, size_t size) override
        {
            const bool ok = writeSafely(name, data, size);
            savesChanged();
            return ok;
        }

        void removeSave(const char* name) override
        {
            // The fresh copy first, so that it is never read in place of one that is gone.
            char full[kMaxPath];
            if (savePath(name, "new", full))
            {
                DeleteFileA(full);
            }
            if (savePath(name, "sav", full))
            {
                DeleteFileA(full);
            }
            savesChanged();
        }

        void listSaves(const char* prefix, FolderCallback callback, void* user) override
        {
            char full[kMaxPath];
            const int length = snprintf(full, sizeof(full), "%s\\%s*", m_saves, prefix);
            if (length < 0 || length >= static_cast<int>(sizeof(full)))
            {
                return;
            }
            WIN32_FIND_DATAA found;
            const HANDLE search = FindFirstFileA(full, &found);
            if (search == INVALID_HANDLE_VALUE)
            {
                return;
            }
            do
            {
                std::string name;
                if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && isSave(found.cFileName, prefix, name))
                {
                    callback(name.c_str(), user);
                }
            } while (FindNextFileA(search, &found));
            FindClose(search);
        }

        u64 saveTime(const char* name) override
        {
            char full[kMaxPath];
            WIN32_FILE_ATTRIBUTE_DATA data;
            if (!savePath(name, "sav", full) || !GetFileAttributesExA(full, GetFileExInfoStandard, &data))
            {
                return 0;
            }
            return secondsOfFileTime((static_cast<u64>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime);
        }

        bool setSaveFolder(const char* path) override
        {
            m_saves = path;
            return true;
        }

        void list(const char* path, bool folders, FolderCallback callback, void* user) override
        {
            char full[kMaxPath];
            if (!mediaPath(path, "\\*", full))
            {
                return;
            }
            WIN32_FIND_DATAA found;
            const HANDLE search = FindFirstFileA(full, &found);
            if (search == INVALID_HANDLE_VALUE)
            {
                return;
            }
            do
            {
                if (((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == folders && found.cFileName[0] != '.')
                {
                    callback(found.cFileName, user);
                }
            } while (FindNextFileA(search, &found));
            FindClose(search);
        }

        u64 totalMemory() override { return memory().dwTotalPhys; }
        u64 freeMemory() override { return memory().dwAvailPhys; }

        bool localTime(u32& hour, u32& minute, u32& second) override
        {
            // As the dashboard's clock and time zone are set.
            SYSTEMTIME t;
            GetLocalTime(&t);
            hour = t.wHour;
            minute = t.wMinute;
            second = t.wSecond;
            return true;
        }

    protected:
        static constexpr DWORD kAnySize = 0xFFFFFFFE;

        // media: the folder the media is in, as "D:\\media". saves: where the saves go at first. saveSize: the largest
        // save that is read.
        PlatformXdk(const char* media, const char* saves, DWORD saveSize) : m_saves(saves), m_media(media), m_saveSize(saveSize)
        {
            QueryPerformanceFrequency(&m_frequency);
            QueryPerformanceCounter(&m_start);
        }

        // After a save is written or removed: where it must be kept by hand, as the 360's package is, it is kept here.
        virtual void savesChanged() {}

        const char* m_saves;

    private:
        static constexpr size_t kMaxPath = 260;

        // Logs nothing if it isn't there and complain is false: for a save, not being there is normal.
        static bool readWhole(const char* full, FileData& out, MemTag tag, bool complain, DWORD most)
        {
            const HANDLE file = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                if (complain)
                {
                    NX_ERROR("cannot open %s (%lu)", full, static_cast<unsigned long>(GetLastError()));
                }
                return false;
            }
            const DWORD size = GetFileSize(file, nullptr);
            u8* data = size <= most ? static_cast<u8*>(memAlloc(static_cast<size_t>(size) + 1, tag)) : nullptr;
            DWORD read = 0;
            const bool ok = data && ReadFile(file, data, size, &read, nullptr) && read == size;
            CloseHandle(file);
            if (!ok)
            {
                NX_ERROR("cannot read %s", full);
                memFree(data);
                return false;
            }
            out.take(data, size);
            return true;
        }

        // A save's own files, as SaveFiles keeps them: name.sav, and name.new written beside it.
        bool savePath(const char* name, const char* ending, char (&full)[kMaxPath]) const
        {
            const int length = snprintf(full, sizeof(full), "%s\\%s.%s", m_saves, name, ending);
            return length > 0 && length < static_cast<int>(sizeof(full));
        }

        bool readCopy(const char* name, Copy copy, FileData& out) override
        {
            char full[kMaxPath];
            return savePath(name, copy == Copy::Fresh ? "new" : "sav", full) && readWhole(full, out, MemTag::General, false, m_saveSize);
        }

        bool hasData(const char* name, Copy copy) override
        {
            char full[kMaxPath];
            WIN32_FILE_ATTRIBUTE_DATA data;
            return savePath(name, copy == Copy::Fresh ? "new" : "sav", full) && GetFileAttributesExA(full, GetFileExInfoStandard, &data) &&
                   (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && (data.nFileSizeHigh != 0 || data.nFileSizeLow != 0);
        }

        bool writeFresh(const char* name, const void* data, size_t size) override
        {
            char fresh[kMaxPath];
            if (!savePath(name, "new", fresh))
            {
                return false;
            }
            const HANDLE file = CreateFileA(fresh, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                NX_ERROR("cannot save %s (%lu)", name, static_cast<unsigned long>(GetLastError()));
                return false;
            }
            DWORD written = 0;
            const bool ok = WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) && written == size && FlushFileBuffers(file);
            CloseHandle(file);
            return ok;
        }

        // Not in one step here: the old one is deleted, then the fresh one, already whole on the disk, takes its name. If
        // the power goes in between, the fresh one is what is read.
        bool putInPlace(const char* name) override
        {
            char full[kMaxPath];
            char fresh[kMaxPath];
            if (!savePath(name, "sav", full) || !savePath(name, "new", fresh))
            {
                return false;
            }
            DeleteFileA(full);
            return MoveFileA(fresh, full) != 0;
        }

        bool mediaPath(const char* path, const char* suffix, char (&full)[kMaxPath]) const
        {
            const int length = snprintf(full, sizeof(full), "%s\\%s%s", m_media, path, suffix);
            if (length < 0 || length >= static_cast<int>(sizeof(full)))
            {
                NX_ERROR("path too long: %s", path);
                return false;
            }
            for (char* c = full; *c; c++)
            {
                *c = *c == '/' ? '\\' : *c;
            }
            return true;
        }

        static MEMORYSTATUS memory()
        {
            MEMORYSTATUS status = {};
            status.dwLength = sizeof(status);
            GlobalMemoryStatus(&status);
            return status;
        }

        const char* m_media;
        DWORD m_saveSize;
        LARGE_INTEGER m_frequency = {};
        LARGE_INTEGER m_start = {};
    };
}
