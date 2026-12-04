#pragma once

#include "platform/platform.h"
#include "platform/save_files.h"

#include <vector>

namespace nx
{
    // Time and files, which the desktop and UWP share. Windows and input are in the classes made from it.
    class PlatformWindows : public Platform, private SaveFiles
    {
    public:
        double seconds() override;
        void sleep(double seconds) override;
        bool readFile(const char* path, FileData& out, MemTag tag) override;
        u64 fileTime(const char* path) override;
        bool loadSave(const char* name, FileData& out) override;
        bool writeSave(const char* name, const void* data, size_t size) override;
        void removeSave(const char* name) override;
        bool setSaveFolder(const char* path) override;
        void listSaves(const char* prefix, FolderCallback callback, void* user) override;
        u64 saveTime(const char* name) override;
        bool writeFile(const char* path, const void* data, size_t size) override;
        void list(const char* path, bool folders, FolderCallback callback, void* user) override;

        // By virtual key code, which both use.
        static Key translateKey(u32 code);

        bool takeDropped(std::string& name) override;
        std::string locale() override;
        u32 processors() override;
        bool localTime(u32& hour, u32& minute, u32& second) override;

    protected:
        static constexpr int kMaxPath = 1024;

        // Copies a file to the player's own.
        // Brings a file in as the player's own, and gives its name there; told of as dropped if it was.
        std::string keepOwn(const wchar_t* from, bool dropped = true);
        // Each file directly in a folder, kept as keepOwn keeps one: their names, as "own:name".
        std::vector<std::string> keepFolder(const wchar_t* folder);

        // The folders that hold "media" and the saves, without a slash at the end.
        bool setFolders(const wchar_t* base, const wchar_t* saves);

    private:
        bool mediaPath(const char* path, const wchar_t* suffix, wchar_t (&full)[kMaxPath]) const;
        bool savePath(const char* name, const wchar_t* suffix, wchar_t (&full)[kMaxPath]) const;

        // The saves' own files, as SaveFiles keeps them: name.sav, and name.sav.new written beside it.
        bool readCopy(const char* name, Copy copy, FileData& out) override;
        bool hasData(const char* name, Copy copy) override;
        bool writeFresh(const char* name, const void* data, size_t size) override;
        bool putInPlace(const char* name) override;

        wchar_t m_base[kMaxPath] = {};
        wchar_t m_saves[kMaxPath] = {};
        std::vector<std::string> m_dropped;
        long long m_frequency = 1;
        long long m_start = 0;
    };
}
