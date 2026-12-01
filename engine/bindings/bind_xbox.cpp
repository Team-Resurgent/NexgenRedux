#include "bindings/script_refs.h"
#include "net/net.h"
#include "net/socket.h"
#include "platform/console.h"

#include <scriptarray/scriptarray.h>

namespace nx
{
    namespace
    {
        // As a whole int, as scripts' enums are.
        int trayOfConsole() { return static_cast<int>(consoleTray()); }
    }

    namespace
    {
        int cpuTemperature() { return consoleTemperature(true); }
        int boardTemperature() { return consoleTemperature(false); }
        void setFan(int percent) { consoleSetFan(percent); }
        void setLight(u32 pattern) { consoleSetLight(static_cast<u8>(pattern)); }
        bool openTray() { return consoleMoveTray(true); }
        bool closeTray() { return consoleMoveTray(false); }
        std::string text(ConsoleText what) { return what < ConsoleText::Count ? consoleText(what) : ""; }
        u32 driveSize(const std::string& letter)
        {
            u32 total, free;
            return !letter.empty() && consoleDrive(letter[0], total, free) ? total : 0;
        }
        u32 driveFree(const std::string& letter)
        {
            u32 total, free;
            return !letter.empty() && consoleDrive(letter[0], total, free) ? free : 0;
        }
        CScriptArray* list(const std::string& path, bool folders)
        {
            std::vector<std::string> names;
            consoleList(path.c_str(), folders, names);
            asIScriptEngine* engine = asGetActiveContext()->GetEngine();
            CScriptArray* out = CScriptArray::Create(engine->GetTypeInfoByDecl("array<string>"), static_cast<asUINT>(names.size()));
            for (size_t i = 0; i < names.size(); i++)
            {
                out->SetValue(static_cast<asUINT>(i), &names[i]);
            }
            return out;
        }
        CScriptArray* folders(const std::string& path) { return list(path, true); }
        CScriptArray* files(const std::string& path) { return list(path, false); }
        void toFirmware() { consoleExit(ConsoleExit::Firmware); }
        void restart() { consoleExit(ConsoleExit::Restart); }
        void toDashboard() { consoleExit(ConsoleExit::Dashboard); }
        void powerOff() { consoleExit(ConsoleExit::Off); }
        bool launch(const std::string& path) { return consoleLaunch(path.c_str()); }
        bool startFtp(const std::string& user, const std::string& password, bool mayWrite, u32 port)
        {
            Net& net = *services().net;
            FtpFiles* files = consoleFiles();
            return files && port < 65536 && net.start() && net.ftp().start(*files, user, password, mayWrite, static_cast<u16>(port), net.onlyHere());
        }
        void stopFtp() { services().net->ftp().stop(); }
        bool ftpRunning() { return services().net->ftp().running(); }
        u32 ftpClients() { return services().net->ftp().clients(); }
        std::string ftpLast() { return services().net->ftp().running() ? services().net->ftp().last() : ""; }
        u32 ftpKilobytes() { return static_cast<u32>((services().net->ftp().sent() + services().net->ftp().received()) / 1024); }

        // --- Files on any drive ---

        struct XboxFileRef
        {
            int refs = 1;
            void* file = nullptr;
            u64 at = 0;
            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    if (file)
                    {
                        consoleClose(file);
                    }
                    destroy(this);
                }
            }
        };

        XboxFileRef* openFile(const std::string& path, bool write)
        {
            void* file = consoleOpen(path.c_str(), write);
            if (file == nullptr)
            {
                return nullptr;
            }
            XboxFileRef* f = create<XboxFileRef>(MemTag::Script);
            if (f == nullptr)
            {
                consoleClose(file);
                return nullptr;
            }
            f->file = file;
            return f;
        }
        std::string fileRead(u32 bytes, XboxFileRef* f)
        {
            std::string out;
            if (f->file == nullptr || bytes == 0)
            {
                return out;
            }
            out.resize(bytes < 16u * 1024 * 1024 ? bytes : 16u * 1024 * 1024);
            const size_t got = consoleRead(f->file, &out[0], out.size());
            out.resize(got);
            f->at += got;
            return out;
        }
        u32 fileWrite(const std::string& bytes, XboxFileRef* f)
        {
            const size_t put = f->file && !bytes.empty() ? consoleWrite(f->file, bytes.data(), bytes.size()) : 0;
            f->at += put;
            return static_cast<u32>(put);
        }
        bool fileSeek(u64 at, XboxFileRef* f)
        {
            if (f->file && consoleSeek(f->file, at))
            {
                f->at = at;
                return true;
            }
            return false;
        }
        u64 fileSize(const XboxFileRef* f) { return f->file ? consoleFileSize(f->file) : 0; }
        u64 fileAt(const XboxFileRef* f) { return f->at; }
        bool fileCut(XboxFileRef* f) { return f->file && consoleCut(f->file); }
        void fileClose(XboxFileRef* f)
        {
            if (f->file)
            {
                consoleClose(f->file);
                f->file = nullptr;
            }
        }
        bool fileOpen(const XboxFileRef* f) { return f->file != nullptr; }

        bool removeFile(const std::string& path) { return consoleRemove(path.c_str(), false); }
        bool removeFolder(const std::string& path) { return consoleRemove(path.c_str(), true); }
        bool makeFolder(const std::string& path) { return consoleMakeFolder(path.c_str()); }
        bool renamePath(const std::string& from, const std::string& to) { return consoleRename(from.c_str(), to.c_str()); }
        bool pathExists(const std::string& path)
        {
            u64 size;
            bool folder;
            return consoleInfo(path.c_str(), size, folder);
        }
        bool pathIsFolder(const std::string& path)
        {
            u64 size;
            bool folder;
            return consoleInfo(path.c_str(), size, folder) && folder;
        }
        u64 pathSize(const std::string& path)
        {
            u64 size;
            bool folder;
            return consoleInfo(path.c_str(), size, folder) ? size : 0;
        }

        // --- Drives ---

        bool mountDrive(const std::string& letter, const std::string& where) { return letter.size() == 1 && consoleMount(letter[0], where.c_str()); }
        bool unmountDrive(const std::string& letter) { return letter.size() == 1 && consoleUnmount(letter[0]); }
        std::string mountedDrive(const std::string& letter) { return letter.size() == 1 ? consoleMounted(letter[0]) : ""; }
        bool dismountDevice(const std::string& where) { return consoleDismount(where.c_str()); }
        std::string mountUnit(u32 port, u32 slot)
        {
            const char letter = consoleMountMemoryUnit(port, slot);
            return letter ? std::string(1, letter) : "";
        }
        bool formatDevice(const std::string& where, u32 clusterBytes) { return consoleFormat(where.c_str(), clusterBytes); }

        // --- A whole disk as sectors: the console's, or a picture of one in memory ---

        struct XboxDiskRef
        {
            int refs = 1;
            u32 which = 0;
            void* disk = nullptr;     // the console's, open to read
            void* writing = nullptr;  // and to write, once something is written
            u64 sectors = 0;
            u32 sectorBytes = 512;    // 512 for a hard disk, 2048 for a disc: up to 64 KB
            std::string image;        // a picture of one: these bytes are the disk
            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    if (disk)
                    {
                        consoleCloseDisk(disk);
                    }
                    if (writing)
                    {
                        consoleCloseDisk(writing);
                    }
                    destroy(this);
                }
            }
        };

        XboxDiskRef* openDisk(u32 which)
        {
            void* disk = consoleOpenDisk(which, false);
            u64 sectors = 0;
            u32 bytes = 0;
            if (disk == nullptr || !consoleDiskSize(disk, sectors, bytes) || bytes < 512 || bytes > 65536 || (bytes & (bytes - 1)))
            {
                if (disk)
                {
                    consoleCloseDisk(disk);
                }
                return nullptr;
            }
            XboxDiskRef* d = create<XboxDiskRef>(MemTag::Script);
            if (d == nullptr)
            {
                consoleCloseDisk(disk);
                return nullptr;
            }
            d->which = which;
            d->disk = disk;
            d->sectors = sectors;
            d->sectorBytes = bytes;
            return d;
        }
        XboxDiskRef* diskImage(const std::string& bytes, u32 sectorBytes)
        {
            if (sectorBytes < 512 || sectorBytes > 65536 || (sectorBytes & (sectorBytes - 1)) || bytes.size() % sectorBytes || bytes.size() > 256u * 1024 * 1024)
            {
                scriptError("a picture of a disk is whole sectors, 512 bytes to 64 KB, up to 256 MB in all");
                return nullptr;
            }
            XboxDiskRef* d = create<XboxDiskRef>(MemTag::Script);
            if (d)
            {
                d->image = bytes;
                d->sectorBytes = sectorBytes;
                d->sectors = bytes.size() / sectorBytes;
            }
            return d;
        }
        u64 diskSectors(const XboxDiskRef* d) { return d->sectors; }
        u32 diskNumber(const XboxDiskRef* d) { return d->which; }
        bool partitionOf(u32 disk, u32 number, u64& start, u64& sectors) { return consolePartition(disk, number, start, sectors); }
        u32 diskSectorBytes(const XboxDiskRef* d) { return d->sectorBytes; }
        // Up to 1 MB at once, of whole sectors that are all there.
        bool diskFits(const XboxDiskRef* d, u64 sector, u64 count) { return count && count * d->sectorBytes <= 1024 * 1024 && sector < d->sectors && count <= d->sectors - sector; }
        std::string diskRead(u64 sector, u32 count, const XboxDiskRef* d)
        {
            if (!diskFits(d, sector, count))
            {
                return "";
            }
            const size_t bytes = static_cast<size_t>(count) * d->sectorBytes;
            if (d->disk == nullptr)
            {
                return d->image.substr(static_cast<size_t>(sector * d->sectorBytes), bytes);
            }
            std::string out(bytes, '\0');
            return consoleReadSectors(d->disk, sector, count, d->sectorBytes, &out[0]) ? out : "";
        }
        bool diskWrite(u64 sector, const std::string& data, XboxDiskRef* d)
        {
            const u64 count = data.size() / d->sectorBytes;
            if (data.size() % d->sectorBytes || !diskFits(d, sector, count))
            {
                return false;
            }
            if (d->disk == nullptr)
            {
                memcpy(&d->image[static_cast<size_t>(sector * d->sectorBytes)], data.data(), data.size());
                return true;
            }
            if (d->writing == nullptr)
            {
                d->writing = consoleOpenDisk(d->which, true);
            }
            return d->writing && consoleWriteSectors(d->writing, sector, static_cast<u32>(count), d->sectorBytes, data.data());
        }
        std::string diskBytes(const XboxDiskRef* d) { return d->image; }
        bool diskIsImage(const XboxDiskRef* d) { return d->disk == nullptr; }

        // --- Settings, the clock, launching, the console, the network ---

        std::string setting(u32 index)
        {
            std::string bytes;
            u32 type = 0;
            return consoleSetting(index, bytes, type) ? bytes : "";
        }
        u32 settingType(u32 index)
        {
            std::string bytes;
            u32 type = 0;
            return consoleSetting(index, bytes, type) ? type : 0;
        }
        bool setSetting(u32 index, const std::string& bytes, u32 type) { return consoleSetSetting(index, type, bytes); }
        CScriptArray* universalTime()
        {
            int parts[7];
            consoleClock(parts);
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<int>"), 7);
            for (asUINT i = 0; i < 7; i++)
            {
                *static_cast<int*>(out->At(i)) = parts[i];
            }
            return out;
        }
        bool launchData(const std::string& path, const std::string& data) { return consoleLaunchWith(path.c_str(), data); }
        void dashboardAt(u32 page, u32 which) { consoleDashboardAt(page, which); }
        bool restartNetwork() { return netRestart(); }
        bool refurb(u32& powerOns, u64& firstSet) { return consoleRefurb(powerOns, firstSet); }

        // --- The picture, and pads ---

        bool setGamma(CScriptArray* red, CScriptArray* green, CScriptArray* blue)
        {
            if (red == nullptr || green == nullptr || blue == nullptr || red->GetSize() != 256 || green->GetSize() != 256 || blue->GetSize() != 256)
            {
                scriptError("gamma is three tables of 256, 0 to 255");
                return false;
            }
            u8 r[256], g[256], b[256];
            for (asUINT i = 0; i < 256; i++)
            {
                const auto byte = [&](CScriptArray* a) { const u32 v = *static_cast<const u32*>(a->At(i)); return static_cast<u8>(v > 255 ? 255 : v); };
                r[i] = byte(red);
                g[i] = byte(green);
                b[i] = byte(blue);
            }
            return services().device->setGamma(r, g, b);
        }
        bool setFilters(u32 flicker, bool soft) { return services().device->setTelevisionFilters(flicker, soft); }
        bool setVideoMode(u32 width, u32 height, bool progressive, bool widescreen) { return services().device->setVideoMode(width, height, progressive, widescreen); }
        int padKind(u32 pad) { return services().platform->padKind(pad); }
        bool calibrateGun(u32 pad, int middleX, int middleY, int cornerX, int cornerY) { return services().platform->calibrateLightGun(pad, middleX, middleY, cornerX, cornerY); }

        // --- Ports and memory ---

        u32 bytesOf(u32 bytes) { return bytes == 1 || bytes == 2 ? bytes : 4; }
        u32 portIn(u32 port, u32 bytes) { return consoleIn(port, bytesOf(bytes)); }
        void portOut(u32 port, u32 value, u32 bytes) { consoleOut(port, value, bytesOf(bytes)); }
        u32 peek(u32 address, u32 bytes) { return consoleAvailable() ? consolePeek(address, bytesOf(bytes)) : 0; }
        void poke(u32 address, u32 value, u32 bytes)
        {
            if (consoleAvailable())
            {
                consolePoke(address, value, bytesOf(bytes));
            }
        }
        std::string peekBytes(u32 address, u32 count)
        {
            std::string out;
            if (!consoleAvailable() || count > 16u * 1024 * 1024)
            {
                return out;
            }
            out.resize(count);
            for (u32 i = 0; i < count; i++)
            {
                out[i] = static_cast<char>(consolePeek(address + i, 1));
            }
            return out;
        }
        bool portSteps(CScriptArray* steps, CScriptArray* read, CScriptArray* words)
        {
            if (steps == nullptr || steps->GetSize() % 4 || steps->GetSize() > 4096)
            {
                return false;
            }
            std::vector<u32> got;
            std::vector<u16> out;
            for (asUINT i = 0; words && i < words->GetSize(); i++)
            {
                out.push_back(static_cast<u16>(*static_cast<const u32*>(words->At(i))));
            }
            const bool fine = consolePortSteps(static_cast<const u32*>(steps->At(0)), steps->GetSize() / 4, got, out.empty() ? nullptr : out.data(), static_cast<u32>(out.size()));
            if (read)
            {
                read->Resize(static_cast<asUINT>(got.size()));
                for (size_t i = 0; i < got.size(); i++)
                {
                    *static_cast<u32*>(read->At(static_cast<asUINT>(i))) = got[i];
                }
            }
            return fine;
        }
    }

    void bindXbox(Binder& b)
    {
        b.enumType("Tray", "What the disc tray is doing.");
        b.enumValue("TrayClosed", static_cast<int>(Tray::Closed), "Closed, with a disc in it.");
        b.enumValue("TrayOpen", static_cast<int>(Tray::Open), "Open.");
        b.enumValue("TrayMoving", static_cast<int>(Tray::Moving), "On its way.");
        b.enumValue("TrayEmpty", static_cast<int>(Tray::Empty), "Closed, with nothing in it.");
        b.enumValue("TrayUnknown", static_cast<int>(Tray::Unknown), "It can't be told.");

        b.enumType("XboxText", "Things a console can say about itself.");
        b.enumValue("XboxKernel", static_cast<int>(ConsoleText::Kernel), "The version of its kernel.");
        b.enumValue("XboxHardware", static_cast<int>(ConsoleText::Hardware), "Which chips it has.");
        b.enumValue("XboxSerial", static_cast<int>(ConsoleText::Serial), "Its serial number.");
        b.enumValue("XboxEthernet", static_cast<int>(ConsoleText::Ethernet), "Its network hardware address.");
        b.enumValue("XboxRegion", static_cast<int>(ConsoleText::Region), "Where it was sold.");
        b.enumValue("XboxVideo", static_cast<int>(ConsoleText::Video), "Its kind of picture.");
        b.enumValue("XboxCable", static_cast<int>(ConsoleText::Cable), "The cable to the television.");
        b.enumValue("XboxDiskModel", static_cast<int>(ConsoleText::DiskModel), "The hard disk's model, as the system read it when it started.");
        b.enumValue("XboxDiskSerial", static_cast<int>(ConsoleText::DiskSerial), "The hard disk's serial number.");

        b.enumType("PortStep", "One step of Xbox::portSteps.");
        b.enumValue("PortOut8", static_cast<int>(PortStep::Out8), "Writes the value, a byte.");
        b.enumValue("PortOut16", static_cast<int>(PortStep::Out16), "Writes the value, two bytes.");
        b.enumValue("PortOut32", static_cast<int>(PortStep::Out32), "Writes the value, four bytes.");
        b.enumValue("PortIn8", static_cast<int>(PortStep::In8), "Reads a byte into `read`.");
        b.enumValue("PortIn16", static_cast<int>(PortStep::In16), "Reads two bytes.");
        b.enumValue("PortIn32", static_cast<int>(PortStep::In32), "Reads four bytes.");
        b.enumValue("PortWaitFor", static_cast<int>(PortStep::WaitFor), "Waits until the byte read, and the mask, is the value: up to two seconds, then all of it is false.");
        b.enumValue("PortStall", static_cast<int>(PortStep::Stall), "Waits the value in microseconds, up to 100,000.");
        b.enumValue("PortReadWords", static_cast<int>(PortStep::ReadWords), "Reads the value's number of two-byte words into `read`: a sector is 256.");
        b.enumValue("PortWriteWords", static_cast<int>(PortStep::WriteWords), "Writes the value's number of words from `words`.");

        b.refType("XboxFile", 0, "A file on any drive, open: see Xbox::open. It is closed when it is let go.");
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(XboxFileRef, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(XboxFileRef, release));
        b.method("string read(uint bytes)", NX_OBJ_LAST(fileRead), "Up to so many bytes, from where it is: fewer at the end. Up to 16 MB at once.");
        b.method("uint write(const string &in bytes)", NX_OBJ_LAST(fileWrite), "Bytes where it is, over what is there, then beyond. How many went.");
        b.method("bool seek(uint64 at)", NX_OBJ_LAST(fileSeek), "Goes to a byte.");
        b.method("uint64 get_at() const property", NX_OBJ_LAST(fileAt), "Which byte it is at.");
        b.method("uint64 get_size() const property", NX_OBJ_LAST(fileSize), "How many bytes it has.");
        b.method("bool cut()", NX_OBJ_LAST(fileCut), "Ends it where it is.");
        b.method("void close()", NX_OBJ_LAST(fileClose), "Closes it now.");
        b.method("bool get_open() const property", NX_OBJ_LAST(fileOpen), "Whether it is still open.");

        b.refType("XboxDisk", 0, "A whole disk as sectors: the console's, from Xbox::disk, or a picture of one in memory, on any machine, for tools and tests. engine:disk.as reads its partitions and FATX.");
        b.behaviour(asBEHAVE_FACTORY, "XboxDisk@ f(const string &in image, uint sectorSize = 512)", NX_FN(diskImage));
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(XboxDiskRef, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(XboxDiskRef, release));
        b.method("uint64 get_sectors() const property", NX_OBJ_LAST(diskSectors), "How many it has.");
        b.method("uint get_sectorSize() const property", NX_OBJ_LAST(diskSectorBytes), "Bytes in each, as the disk says: 512 for a hard disk, up to 64 KB.");
        b.method("string read(uint64 sector, uint count = 1) const", NX_OBJ_LAST(diskRead), "So many sectors from one, up to 1 MB: empty if they aren't all there.");
        b.method("bool write(uint64 sector, const string &in data)", NX_OBJ_LAST(diskWrite), "Whole sectors from one, up to 1 MB, as they are given: nothing is checked. Afterwards, dismount what is on them, so the system reads them again.");
        b.method("bool get_isImage() const property", NX_OBJ_LAST(diskIsImage), "Whether it is a picture in memory.");
        b.method("uint get_number() const property", NX_OBJ_LAST(diskNumber), "Which of the console's it is, 0 or 1.");
        b.method("string get_image() const property", NX_OBJ_LAST(diskBytes), "A picture's bytes, as it is now. Empty for the console's.");

        b.section("Xbox", "What only the original Xbox has. Elsewhere `available` is false, readings are -1 or empty, and the rest do nothing.");
        b.names("Xbox");
        b.function("bool get_available() property", NX_FN(consoleAvailable), "Whether this is one.");
        b.function("int get_cpuTemperature() property", NX_FN(cpuTemperature), "Degrees Celsius, or -1.");
        b.function("int get_boardTemperature() property", NX_FN(boardTemperature), "The same, of the board.");
        b.function("int get_fan() property", NX_FN(consoleFan), "How fast it is turning, 0 to 100, or -1.");
        b.function("void set_fan(int) property", NX_FN(setFan), "Sets its speed, to no less than 20; -1 lets the console decide again.");
        b.function("void set_light(uint) property", NX_FN(setLight), "The light on the front: four moments, with a bit for each, red in the high four and green in the low four. 0x0F is green, 0xF0 red, 0xFF orange and 0xA5 blinks between two. 0 lets the console decide.");
        b.function("Tray get_tray() property", NX_FN(trayOfConsole), "What it is doing.");
        b.function("bool openTray()", NX_FN(openTray), "Opens it.");
        b.function("bool closeTray()", NX_FN(closeTray), "Closes it.");
        b.function("string text(XboxText what)", NX_FN(text), "Something about the console.");
        b.function("uint driveSize(const string &in letter)", NX_FN(driveSize), "Megabytes on a drive: C, E, F, G, X, Y, Z or any that is mounted. 0 if it isn't there.");
        b.function("uint driveFree(const string &in letter)", NX_FN(driveFree), "Megabytes free.");
        b.function("array<string>@ folders(const string &in path)", NX_FN(folders), "The folders in one, such as \"E:\\\\Games\".");
        b.function("array<string>@ files(const string &in path)", NX_FN(files), "The files in one.");
        b.function("bool launch(const string &in path)", NX_FN(launch), "Runs another title, such as \"E:\\\\Games\\\\Thing\\\\default.xbe\". False if it isn't there; otherwise this one ends.");
        b.function("bool startFtp(const string &in user, const string &in password, bool mayWrite = false, uint port = 21)", NX_FN(startFtp), "Serves drives E, F and G to FTP programs on the same network, until it is stopped. The password must be four characters or more. Nothing can be changed unless it may write. Whoever has the password, and whoever can listen on the network, sees everything: FTP hides nothing.");
        b.function("void stopFtp()", NX_FN(stopFtp), "Ends it.");
        b.function("bool get_ftpRunning() property", NX_FN(ftpRunning), "Whether it is going.");
        b.function("uint get_ftpClients() property", NX_FN(ftpClients), "How many are connected.");
        b.function("string get_ftpLast() property", NX_FN(ftpLast), "The latest thing that happened.");
        b.function("uint get_ftpKilobytes() property", NX_FN(ftpKilobytes), "How much has gone either way.");
        b.function("void toDashboard()", NX_FN(toDashboard), "Leaves for the dashboard.");
        b.function("void toFirmware()", NX_FN(toFirmware), "Leaves for the firmware, as if it had just been turned on.");
        b.function("void restart()", NX_FN(restart), "Restarts, without the start-up animation.");
        b.function("void powerOff()", NX_FN(powerOff), "Turns the console off.");
        b.function("XboxFile@ open(const string &in path, bool write = false)", NX_FN(openFile), "A file on any drive that is mounted, to read; or to write, made if it isn't there and kept as it is if it is. Null if it can't be.");
        b.function("bool remove(const string &in path)", NX_FN(removeFile), "Deletes a file.");
        b.function("bool removeFolder(const string &in path)", NX_FN(removeFolder), "Deletes a folder that is empty.");
        b.function("bool makeFolder(const string &in path)", NX_FN(makeFolder), "Makes a folder, in one that is there.");
        b.function("bool rename(const string &in from, const string &in to)", NX_FN(renamePath), "Moves or renames a file or folder, on the same drive.");
        b.function("bool exists(const string &in path)", NX_FN(pathExists), "Whether a file or folder is there.");
        b.function("bool isFolder(const string &in path)", NX_FN(pathIsFolder), "Whether it is a folder.");
        b.function("uint64 fileSize(const string &in path)", NX_FN(pathSize), "How many bytes a file has.");
        b.function("bool mount(const string &in letter, const string &in device)", NX_FN(mountDrive), "Gives a device a letter, as \"H\" for \"\\\\Device\\\\Harddisk0\\\\Partition8\" or \"\\\\Device\\\\Harddisk1\\\\Partition1\": then it is a drive like any other. D is the title's own drive, which its files are read from: what it loads after another is mounted there comes from that, until unmount(\"D\") puts its own back.");
        b.function("bool unmount(const string &in letter)", NX_FN(unmountDrive), "Takes the letter away; for D, puts back the title's own.");
        b.function("string mounted(const string &in letter)", NX_FN(mountedDrive), "The device a letter is, or empty.");
        b.function("bool dismount(const string &in device)", NX_FN(dismountDevice), "Lets the system forget what it knew of a device's files, after its sectors have been written, or a disc changed: it reads them again.");
        b.function("uint get_memoryUnits() property", NX_FN(consoleMemoryUnits), "The memory units that are in: a bit for each, port * 2 + slot, the top slot 0.");
        b.function("string mountMemoryUnit(uint port, uint slot)", NX_FN(mountUnit), "Gives one a letter, which this says; empty if it can't be.");
        b.function("bool unmountMemoryUnit(uint port, uint slot)", NX_FN(consoleUnmountMemoryUnit), "Lets it go, before it is taken out.");
        b.function("bool format(const string &in device, uint clusterBytes = 16384)", NX_FN(formatDevice), "Formats a partition as the system does, everything on it lost: 16 KB clusters, and twice as many for each 256 GB beyond the first. Nothing is checked: drive C too.");
        b.function("XboxDisk@ disk(uint which = 0)", NX_FN(openDisk), "A whole disk, 0 or 1, as sectors of the size it says. Null if there is none.");
        b.function("bool partition(uint disk, uint number, uint64 &out start, uint64 &out sectors)", NX_FN(partitionOf), "Where the system has a partition, 1 to 14, in sectors of 512 bytes: as the firmware set it up, whether or not a table on the disk says so. False if there is none.");
        b.function("uint portIn(uint port, uint bytes = 1)", NX_FN(portIn), "Reads a port: 1, 2 or 4 bytes.");
        b.function("void portOut(uint port, uint value, uint bytes = 1)", NX_FN(portOut), "Writes a port.");
        b.function("uint peek(uint address, uint bytes = 4)", NX_FN(peek), "Reads memory as the console maps it: 0xFF000000 on is the flash, 0xFD000000 the graphics chip, 0x80000000 on all the memory. An address that is nothing stops the console.");
        b.function("void poke(uint address, uint value, uint bytes = 4)", NX_FN(poke), "Writes memory.");
        b.function("string peekBytes(uint address, uint count)", NX_FN(peekBytes), "Many bytes of memory, as a flash's are read. Up to 16 MB.");
        b.function("bool portSteps(const array<uint> &in steps, array<uint>@+ read, const array<uint>@+ words = null)", NX_FN(portSteps), "Steps over ports run as one, with the disk's interrupt held off so that the system's own driver doesn't come between them: four numbers each, a PortStep, a port, a value and a mask. What is read goes into `read`, in order; what WriteWords writes comes from `words`. False if a wait ran out of time, though the steps after it run all the same, so that the last can put things back.");
        b.function("string setting(uint index)", NX_FN(setting), "One of the console's settings, as the dashboard keeps them, raw: 7 the language, 8 video, 9 audio, 0 to 6 the time zone, 10 to 12 parental control, 13 to 16 the network's addresses, 17 more flags, 18 the DVD region; 0x100 on what the factory set; 0xFFFF all 256 bytes, 0xFFFE the part that is enciphered. Empty if there is none. engine:settings.as reads them.");
        b.function("uint settingType(uint index)", NX_FN(settingType), "How the system keeps one: 3 bytes, 4 a number.");
        b.function("bool setSetting(uint index, const string &in bytes, uint type = 3)", NX_FN(setSetting), "Saves one, as it is given, checking nothing: a wrong one can stop the console starting.");
        b.function("bool formatMemoryUnit(uint port, uint slot)", NX_FN(consoleFormatMemoryUnit), "Formats a memory unit as the dashboard does, everything on it lost: one that won't mount too.");
        b.function("array<int>@ universalTime()", NX_FN(universalTime), "The console's clock in universal time: year, month, day, hour, minute, second, and the day of the week, 0 Sunday.");
        b.function("bool setClock(int year, int month, int day, int hour, int minute, int second)", NX_FN(consoleSetClock), "Sets it, in universal time.");
        b.function("uint get_launchKind() property", NX_FN(consoleLaunchKind), "How this title was started: 0 by another title, 2 from the dashboard, 3 from a debugger, 4 from an update.");
        b.function("string get_launchData() property", NX_FN(consoleLaunchData), "What it was given when it was started: 3072 bytes, which another title put there.");
        b.function("bool launch(const string &in path, const string &in data)", NX_FN(launchData), "Runs another title and gives it up to 3072 bytes, which it finds in its own launchData.");
        b.function("void toDashboard(uint page, uint which = 0)", NX_FN(dashboardAt), "Leaves for the dashboard at a page: 2 memory, 3 settings, 4 music, 6 the network. For settings, which: 1 the clock, 2 the time zone, 4 the language, 8 video, 16 audio.");
        b.function("uint get_memoryMegabytes() property", NX_FN(consoleMemoryMegabytes), "64, or 128 for one with more.");
        b.function("uint pciRead(uint bus, uint device, uint function, uint offset)", NX_FN(consolePciRead), "Four bytes of a PCI device's configuration, as the chips' own clocks are read.");
        b.function("uint64 msr(uint index)", NX_FN(consoleMsr), "One of the processor's own registers, read: 0x2A says its multiplier, as engine:settings.as works out its speed.");
        b.function("uint tvEncoderOption(uint option, uint parameter = 0)", NX_FN(consoleTvEncoderOption), "Sends an option to the chip that makes the television's picture, as the kernel does, and gives back what it answers. Nothing is checked.");
        b.function("bool refurb(uint &out powerOns, uint64 &out firstSet)", NX_FN(refurb), "How many times the console has been turned on, and when it was first set up: the system's time, in 100 ns from 1601.");
        b.function("bool get_shuttingDown() property", NX_FN(consoleShuttingDown), "Whether the power button has been pressed: there is a moment to save.");
        b.function("int get_powerDownIn() property", NX_FN(consolePowerDownMinutes), "Minutes until it turns itself off, as the dashboard's auto off says; -1 if it won't.");
        b.function("uint get_link() property", NX_FN(consoleLink), "The network cable: 1 in, 2 at 10 Mbit, 4 at 100, 8 half duplex, 16 full.");
        b.function("string get_netConfig() property", NX_FN(consoleNetConfig), "The system's network settings, raw: 512 bytes, which engine:settings.as reads.");
        b.function("bool setNetConfig(const string &in bytes)", NX_FN(consoleSetNetConfig), "Saves them, as they are given: up to 512 bytes over the first of them. They are used once the network starts again.");
        b.function("string get_netStatus() property", NX_FN(consoleNetStatus), "What the network is using now: its flags, then its address, mask, gateway, two name servers and the DHCP server, four bytes each.");
        b.function("bool restartNetwork()", NX_FN(restartNetwork), "Stops the network and starts it again, with what is saved now. What was connected is lost.");
        b.function("bool setGamma(const array<uint> &in red, const array<uint> &in green, const array<uint> &in blue)", NX_FN(setGamma), "What each colour becomes on the television: three tables of 256, 0 to 255. engine:settings.as makes them from brightness and contrast.");
        b.function("bool setTelevisionFilters(uint flicker, bool soft = true)", NX_FN(setFilters), "How much the picture is smoothed down the screen against flicker, 0 to 5, and whether it is softened across.");
        b.function("bool setVideoMode(uint width, uint height, bool progressive = false, bool widescreen = false)", NX_FN(setVideoMode), "Changes the picture sent to the television, the screen's size with it: 640 by 480, 720 by 480 progressive, 1280 by 720 progressive, 1920 by 1080 interlaced, or 640 by 576 at 50 Hz. Nothing checks that the dashboard allows it, nor that the cable can carry it: the wrong one shows nothing until another is chosen. Between frames.");
        b.function("int padKind(uint pad)", NX_FN(padKind), "What a pad is, as the system says: 1 a controller, 0x10 a wheel, 0x20 an arcade stick, 0x30 a flight stick, 0x40 a snowboard, 0x50 a light gun, 0x70 a fishing rod, 0x80 a dance pad. -1 if none is there.");
        b.function("bool calibrateLightGun(uint pad, int middleX, int middleY, int cornerX, int cornerY)", NX_FN(calibrateGun), "Where a light gun's shots fall, put right: what it said aimed at the middle of the screen, and at its top left.");
        b.function("int busRead(uint address, uint command, bool word = false)", NX_FN(consoleBusRead), "Reads from something on the SMBus, at any address, or -1. 0x20 is the system controller, 0xA8 the console's settings.");
        b.function("bool busWrite(uint address, uint command, uint value, bool word = false)", NX_FN(consoleBusWrite), "Writes to something on the SMBus, at any address. Nothing is checked: a wrong write to the console's settings at 0xA8 can stop it starting.");
        b.names("");

        // The Xbox 360's drives, by the names they are mounted as (Xbox360::mount): the same files as the original's.
        b.names("Xbox360");
        b.function("XboxFile@ open(const string &in path, bool write = false)", NX_FN(openFile), "A file on a drive that is mounted, as \"hdd:\\Folder\\File\", to read; or to write, made if it isn't there. Null if it can't be.");
        b.function("array<string>@ folders(const string &in path)", NX_FN(folders), "The folders in one.");
        b.function("array<string>@ files(const string &in path)", NX_FN(files), "The files in one.");
        b.function("bool remove(const string &in path)", NX_FN(removeFile), "Deletes a file.");
        b.function("bool removeFolder(const string &in path)", NX_FN(removeFolder), "Deletes a folder that is empty.");
        b.function("bool makeFolder(const string &in path)", NX_FN(makeFolder), "Makes a folder.");
        b.function("bool rename(const string &in from, const string &in to)", NX_FN(renamePath), "Moves or renames a file or folder, on the same drive.");
        b.function("bool exists(const string &in path)", NX_FN(pathExists), "Whether a file or folder is there.");
        b.function("bool isFolder(const string &in path)", NX_FN(pathIsFolder), "Whether it is a folder.");
        b.function("uint64 fileSize(const string &in path)", NX_FN(pathSize), "How many bytes a file has.");
        b.names("");
    }
}
