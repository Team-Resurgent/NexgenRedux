#include "platform/console.h"

#include <xtl.h>

#include <stdio.h>
#include <string.h>

// Files on the Xbox 360's drives, by the names they are mounted as ("hdd:\Folder\File"): the same calls as the original
// Xbox's, so that XboxFile and the listings work on both.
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
}
