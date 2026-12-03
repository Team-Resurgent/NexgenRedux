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
    void consoleExit(ConsoleExit) {}
    bool consoleLaunch(const char*) { return false; }
    FtpFiles* consoleFiles() { return nullptr; }
    bool consoleMount(char, const char*) { return false; }
    bool consoleUnmount(char) { return false; }
    std::string consoleMounted(char) { return {}; }
    bool consoleDismount(const char*) { return false; }
    u32 consoleMemoryUnits() { return 0; }
    char consoleMountMemoryUnit(u32, u32) { return 0; }
    bool consoleUnmountMemoryUnit(u32, u32) { return false; }
    bool consoleFormat(const char*, u32) { return false; }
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
    u32 consoleTvEncoderOption(u32, u32) { return 0; }
    bool consoleRefurb(u32&, u64&) { return false; }
    bool consoleShuttingDown() { return false; }
    void consoleDevices(std::vector<std::string>&) {}
    void consoleDriveLetters(std::vector<std::string>&) {}
    bool consoleVolume(char, std::string&, u32& serial, std::string&)
    {
        serial = 0;
        return false;
    }
    bool consoleMemoryStats(u64 (&bytes)[8])
    {
        for (u64& b : bytes) b = 0;
        return false;
    }
    u64 consoleUptime() { return 0; }
    bool consoleProcessStats(u32& threads, u32& handles)
    {
        threads = handles = 0;
        return false;
    }
    bool consoleSetScratch(u32) { return false; }
    void consoleSecureTrayEject() {}
    u32 consoleKeepMemory(u32) { return 0; }
    void consoleReleaseMemory(u32) {}
    u32 consoleFileCache() { return 0; }
    bool consoleSetFileCache(u32) { return false; }
    int consolePowerDownMinutes() { return -1; }
    u32 consoleLink() { return 0; }
    std::string consoleNetConfig() { return {}; }
    bool consoleSetNetConfig(const std::string&) { return false; }
    std::string consoleNetStatus() { return {}; }
    u32 consoleIn(u32, u32) { return 0; }
    void consoleOut(u32, u32, u32) {}
    bool consolePortSteps(const u32*, u32, std::vector<u32>&, const u16*, u32) { return false; }
}
