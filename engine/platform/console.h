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

    // Anything on the bus that the sensors are on, at any address: the console's settings at 0xA8 too, where a
    // mistake can stop it starting. -1 if it couldn't be read.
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
    // Its attributes (1 read-only, 2 hidden, 4 system, 16 a folder, 32 archive) and its times, in 100-nanosecond
    // steps since 1601, universal time: made, written, read.
    bool consoleAttributes(const char* path, u32& attributes, u64 (&times)[3]);
    bool consoleSetAttributes(const char* path, u32 attributes);
    // Each time that isn't 0; the others are kept.
    bool consoleSetTimes(const char* path, const u64 (&times)[3]);
    // What has been written to it goes to the disk now, not when the system gets to it.
    bool consoleFlush(void* file);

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

    // --- Settings, as the dashboard keeps them in the EEPROM: by the system's index, raw ---

    // Its bytes and kind; 0xFFFF is all 256 bytes of it, 0xFFFE the part that is enciphered. False if there's none.
    bool consoleSetting(u32 index, std::string& bytes, u32& type);
    bool consoleSetSetting(u32 index, u32 type, const std::string& bytes);
    // Everything on a memory unit is lost: the system's own formatter, as the dashboard uses.
    bool consoleFormatMemoryUnit(u32 port, u32 slot);

    // --- The clock, launching, the console ---

    // As the system keeps it: universal time. Year, month, day, hour, minute, second, day of the week (0 Sunday).
    void consoleClock(int (&parts)[7]);
    bool consoleSetClock(int year, int month, int day, int hour, int minute, int second);
    // How the title was started (0 by another title, 2 from the dashboard, 3 from a debugger), and what it was given.
    u32 consoleLaunchKind();
    std::string consoleLaunchData();
    bool consoleLaunchWith(const char* path, const std::string& data);
    // The dashboard at a page: memory 2, settings 3, music 4, network 6; for settings, which, a bit each.
    void consoleDashboardAt(u32 reason, u32 which);
    u32 consoleMemoryMegabytes();
    u32 consolePciRead(u32 bus, u32 device, u32 function, u32 offset);
    // A model-specific register of the processor, read: 0x2A says its multiplier.
    u64 consoleMsr(u32 index);
    // An option to the chip that makes the television's picture, as the kernel sends it, and what it answers.
    u32 consoleTvEncoderOption(u32 option, u32 parameter);
    // How many times it has been turned on, and when it was first set up (the system's time, in 100 ns from 1601).
    bool consoleRefurb(u32& powerOns, u64& firstSet);
    // Whether the power button has been pressed, and minutes until the console turns itself off (-1 if it won't).
    bool consoleShuttingDown();

    // The kernel's own: the devices it has (as "Harddisk0"), the drive letters it links, and a drive's label, serial number
    // and file system.
    void consoleDevices(std::vector<std::string>& out);
    void consoleDriveLetters(std::vector<std::string>& out);
    bool consoleVolume(char letter, std::string& label, u32& serial, std::string& system);
    // Memory in bytes: all of it, free, then committed, reserved, pool, stacks, code and the file cache. Milliseconds
    // since it was turned on; threads and handles.
    bool consoleMemoryStats(u64 (&bytes)[8]);
    u64 consoleUptime();
    bool consoleProcessStats(u32& threads, u32& handles);
    // The system controller's scratch bits, which the firmware reads when it starts again; and the tray, so that opening
    // it restarts the console.
    bool consoleSetScratch(u32 bits);
    void consoleSecureTrayEject();
    // Memory kept when another title is launched: its address (0 if it can't be), and let go. The file cache, in pages.
    u32 consoleKeepMemory(u32 bytes);
    void consoleReleaseMemory(u32 address);
    u32 consoleFileCache();
    bool consoleSetFileCache(u32 pages);
    int consolePowerDownMinutes();

    // --- The network as the system keeps it ---

    // The cable: 1 in, 2 at 10 Mbit, 4 at 100, 8 half duplex, 16 full.
    u32 consoleLink();
    // The system's own block of settings, raw (the first 512 bytes), and saved back over it; and what it is using now.
    std::string consoleNetConfig();
    bool consoleSetNetConfig(const std::string& bytes);
    std::string consoleNetStatus();

    // --- Ports and memory, as the console maps them: nothing checks what they are ---

    u32 consoleIn(u32 port, u32 bytes);
    void consoleOut(u32 port, u32 value, u32 bytes);
    u32 consolePeek(u32 address, u32 bytes);
    void consolePoke(u32 address, u32 value, u32 bytes);
    // Whether every byte from the address is mapped, and may be written: so that a wrong address can be refused
    // rather than stop the console. They say nothing of what is there.
    bool consoleReadable(u32 address, u32 bytes);
    bool consoleWritable(u32 address, u32 bytes);
    // Maps bytes of physical memory, or a chip's, uncached, to an address peek and poke can use; 0 if it can't.
    u32 consoleMapPhysical(u32 physical, u32 bytes);
    void consoleUnmapPhysical(u32 address, u32 bytes);
    // The physical address an address is mapped to; 0 if it isn't.
    u32 consolePhysicalOf(u32 address);
    // Steps over ports run as one, with the disk's interrupt held off, so that the system's own driver doesn't
    // come between them: four numbers each, as PortStep says. What is read goes in order into `read`; what a block
    // writes comes from `words`. False if a wait ran out of time; the steps after it run all the same.
    enum class PortStep : u32 { Out8 = 1, Out16, Out32, In8, In16, In32, WaitFor, Stall, ReadWords, WriteWords };
    bool consolePortSteps(const u32* steps, u32 count, std::vector<u32>& read, const u16* words, u32 wordCount);
}
