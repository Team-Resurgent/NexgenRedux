#include "platform/console.h"
#include "net/ftp.h"

namespace nx
{
    bool consoleAvailable() { return false; }
    int consoleTemperature(bool) { return -1; }
    int consoleFan() { return -1; }
    bool consoleSetFan(int) { return false; }
    bool consoleSetLight(u8) { return false; }
    Tray consoleTray() { return Tray::Unknown; }
    bool consoleMoveTray(bool) { return false; }
    int consoleBusRead(u32, u32, bool) { return -1; }
    bool consoleBusWrite(u32, u32, u32, bool) { return false; }
    std::string consoleText(ConsoleText) { return {}; }
    bool consoleDrive(char, u32&, u32&) { return false; }
    void consoleList(const char*, bool, std::vector<std::string>&) {}
    void consoleExit(ConsoleExit) {}
    bool consoleLaunch(const char*) { return false; }
    FtpFiles* consoleFiles() { return nullptr; }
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
    bool consoleMount(char, const char*) { return false; }
    bool consoleUnmount(char) { return false; }
    std::string consoleMounted(char) { return {}; }
    bool consoleDismount(const char*) { return false; }
    u32 consoleMemoryUnits() { return 0; }
    char consoleMountMemoryUnit(u32, u32) { return 0; }
    bool consoleUnmountMemoryUnit(u32, u32) { return false; }
    bool consoleFormat(const char*, u32) { return false; }
    void* consoleOpenDisk(u32, bool) { return nullptr; }
    bool consoleDiskSize(void*, u64&, u32&) { return false; }
    bool consoleReadSectors(void*, u64, u32, u32, void*) { return false; }
    bool consoleWriteSectors(void*, u64, u32, u32, const void*) { return false; }
    void consoleCloseDisk(void*) {}
    bool consolePartition(u32, u32, u64&, u64&) { return false; }
    bool consoleSetting(u32, std::string&, u32&) { return false; }
    bool consoleSetSetting(u32, u32, const std::string&) { return false; }
    bool consoleFormatMemoryUnit(u32, u32) { return false; }
    void consoleClock(int (&parts)[7]) { for (int& p : parts) p = 0; }
    bool consoleSetClock(int, int, int, int, int, int) { return false; }
    u32 consoleLaunchKind() { return 0; }
    std::string consoleLaunchData() { return {}; }
    bool consoleLaunchWith(const char*, const std::string&) { return false; }
    void consoleDashboardAt(u32, u32) {}
    u32 consoleMemoryMegabytes() { return 0; }
    u32 consolePciRead(u32, u32, u32, u32) { return 0xFFFFFFFF; }
    u64 consoleMsr(u32) { return 0; }
    bool consoleRefurb(u32&, u64&) { return false; }
    bool consoleShuttingDown() { return false; }
    int consolePowerDownMinutes() { return -1; }
    u32 consoleLink() { return 0; }
    std::string consoleNetConfig() { return {}; }
    bool consoleSetNetConfig(const std::string&) { return false; }
    std::string consoleNetStatus() { return {}; }
    u32 consoleIn(u32, u32) { return 0; }
    void consoleOut(u32, u32, u32) {}
    u32 consolePeek(u32, u32) { return 0; }
    void consolePoke(u32, u32, u32) {}
    bool consolePortSteps(const u32*, u32, std::vector<u32>&, const u16*, u32) { return false; }
}
