#include "platform/console.h"

// Files on a console's drives, where there are none. The Xbox 360 has its own (platform/xbox360/console_xbox360.cpp),
// and the original Xbox all of console.h.
namespace nx
{
    void consoleList(const char*, bool, std::vector<std::string>&) {}
    void* consoleOpen(const char*, bool) { return nullptr; }
    u64 consoleFileSize(void*) { return 0; }
    bool consoleSeek(void*, u64) { return false; }
    size_t consoleRead(void*, void*, size_t) { return 0; }
    size_t consoleWrite(void*, const void*, size_t) { return 0; }
    bool consoleCut(void*) { return false; }
    void consoleClose(void*) {}
    bool consoleRemove(const char*, bool) { return false; }
    bool consoleMakeFolder(const char*) { return false; }
    bool consoleRename(const char*, const char*) { return false; }
    bool consoleInfo(const char*, u64&, bool&) { return false; }
}
