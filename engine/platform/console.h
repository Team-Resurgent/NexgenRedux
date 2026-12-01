#pragma once

#include "base/types.h"

#include <string>
#include <vector>

// What only the original Xbox has. Elsewhere consoleAvailable() is false, and the rest do nothing.
namespace nx
{
    bool consoleAvailable();

    // Degrees Celsius, or -1.
    int consoleTemperature(bool processor);
    // 0 to 100, or -1.
    int consoleFan();
    // -1 lets the console decide.
    bool consoleSetFan(int percent);
    // Four moments, red in the high bits and green in the low; 0 lets the console decide.
    bool consoleSetLight(u8 pattern);

    enum class Tray : u8 { Closed, Open, Moving, Empty, Unknown };
    Tray consoleTray();
    bool consoleMoveTray(bool open);

    // Anything on the bus that the sensors are on. -1 if it couldn't be read. Not the memory that holds the
    // console's keys and settings: a mistake there can't be undone.
    int consoleBusRead(u32 address, u32 command, bool word);
    bool consoleBusWrite(u32 address, u32 command, u32 value, bool word);

    enum class ConsoleText : u8 { Kernel, Hardware, Serial, Ethernet, Region, Video, Cable, DiskModel, DiskSerial, Count };
    std::string consoleText(ConsoleText what);

    // Megabytes. False if there is no such drive.
    bool consoleDrive(char letter, u32& total, u32& free);
    // Names in a folder such as "E:\Games".
    void consoleList(const char* path, bool folders, std::vector<std::string>& out);

    enum class ConsoleExit : u8 { Firmware, Restart, Dashboard, Off };
    // Don't come back, if they work.
    void consoleExit(ConsoleExit how);
    // "E:\Games\Thing\default.xbe". False if it isn't there.
    bool consoleLaunch(const char* path);

    // --- Files on any drive that is mounted, through the system's own handles ---

    // Kept as it is to read; to write, made if it isn't there and kept as it is if it is. nullptr if it can't be.
    void* consoleOpen(const char* path, bool write);
    u64 consoleFileSize(void* file);
    bool consoleSeek(void* file, u64 at);
    size_t consoleRead(void* file, void* data, size_t size);
    size_t consoleWrite(void* file, const void* data, size_t size);
    // Ends it where it is.
    bool consoleCut(void* file);
    void consoleClose(void* file);
    bool consoleRemove(const char* path, bool folder);
    bool consoleMakeFolder(const char* path);
    bool consoleRename(const char* from, const char* to);
    bool consoleInfo(const char* path, u64& size, bool& folder);

    // --- Drives: a letter for a device, as "\Device\Harddisk0\Partition8" ---

    bool consoleMount(char letter, const char* device);
    bool consoleUnmount(char letter);
    std::string consoleMounted(char letter);
    // Lets the system forget what it knew of a device's files, after its sectors have been written, or a disc changed.
    bool consoleDismount(const char* device);
    // A bit for each that is in, port * 2 + slot.
    u32 consoleMemoryUnits();
    // The letter it was given, or 0.
    char consoleMountMemoryUnit(u32 port, u32 slot);
    bool consoleUnmountMemoryUnit(u32 port, u32 slot);
    // The system's own, of so many bytes a cluster: everything on it is lost.
    bool consoleFormat(const char* device, u32 clusterBytes);

    // --- A whole disk, 0 or 1, as sectors, through the system's disk driver ---

    void* consoleOpenDisk(u32 which, bool write);
    bool consoleDiskSize(void* disk, u64& sectors, u32& sectorBytes);
    // Sectors of the size the disk said, up to 1 MB at once.
    bool consoleReadSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, void* out);
    bool consoleWriteSectors(void* disk, u64 sector, u32 count, u32 sectorBytes, const void* data);
    void consoleCloseDisk(void* disk);
    // Where the system has a partition, 1 on, in sectors of 512 bytes: as the firmware set it up, whether or not a table on
    // the disk says so. False if there is no such partition.
    bool consolePartition(u32 disk, u32 number, u64& start, u64& sectors);

    // --- Ports and memory, as the console maps them: nothing checks what they are ---

    u32 consoleIn(u32 port, u32 bytes);
    void consoleOut(u32 port, u32 value, u32 bytes);
    u32 consolePeek(u32 address, u32 bytes);
    void consolePoke(u32 address, u32 value, u32 bytes);
    // Steps over ports run as one, with the disk's interrupt held off, so that the system's own driver doesn't
    // come between them: four numbers each, as PortStep says. What is read goes in order into `read`; what a block
    // writes comes from `words`. False if a wait ran out of time; the steps after it run all the same.
    enum class PortStep : u32 { Out8 = 1, Out16, Out32, In8, In16, In32, WaitFor, Stall, ReadWords, WriteWords };
    bool consolePortSteps(const u32* steps, u32 count, std::vector<u32>& read, const u16* words, u32 wordCount);
}
