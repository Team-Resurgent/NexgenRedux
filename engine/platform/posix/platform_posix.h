#pragma once

#include "platform/platform.h"
#include "platform/save_files.h"

#include <string>
#include <vector>

namespace nx
{
    // Time and files, which Linux and macOS share. Windows and input are in the classes made from it.
    class PlatformPosix : public Platform, private SaveFiles
    {
    public:
        double seconds() override;
        void sleep(double seconds) override;
        bool readFile(const char* path, FileData& out, MemTag tag) override;
        u64 fileTime(const char* path) override;
        bool loadSave(const char* name, FileData& out) override;
        bool writeSave(const char* name, const void* data, size_t size) override;
        void removeSave(const char* name) override;
        void listSaves(const char* prefix, FolderCallback callback, void* user) override;
        u64 saveTime(const char* name) override;
        bool setSaveFolder(const char* path) override;
        bool writeFile(const char* path, const void* data, size_t size) override;
        void list(const char* path, bool folders, FolderCallback callback, void* user) override;
        bool takeDropped(std::string& name) override;
        u64 totalMemory() override;
        u64 freeMemory() override;
        std::string locale() override;
        u32 processors() override;
        bool localTime(u32& hour, u32& minute, u32& second) override;

    protected:
        static constexpr size_t kMaxPath = 1024;

        // Copies a file to the player's own.
        // Brings a file in as the player's own, and gives its name there; told of as dropped if it was.
        std::string keepOwn(const char* from, bool dropped = true);
        // Each file directly in a folder, kept as keepOwn keeps one: their names, as "own:name".
        std::vector<std::string> keepFolder(const std::string& folder);
        // Runs a program by its name, with its arguments, and doesn't wait for it. False if it couldn't be started.
        static bool runAway(const std::vector<std::string>& words);
        // Runs one and gives back what it printed, its last line ending taken off: for the system's dialogs.
        static std::string runForText(const std::vector<std::string>& words);

        // Where the media and the saves are.
        bool setFolders(const char* media, const char* saves);

    private:
        bool mediaPath(const char* path, char (&full)[kMaxPath]) const;
        bool savePath(const char* name, const char* suffix, char (&full)[kMaxPath]) const;

        // The saves' own files, as SaveFiles keeps them: name.sav, and name.sav.new written beside it.
        bool readCopy(const char* name, Copy copy, FileData& out) override;
        bool hasData(const char* name, Copy copy) override;
        bool writeFresh(const char* name, const void* data, size_t size) override;
        bool putInPlace(const char* name) override;

        char m_media[kMaxPath] = {};
        char m_saves[kMaxPath] = {};
        std::vector<std::string> m_dropped;
        double m_start = 0;
    };
}
