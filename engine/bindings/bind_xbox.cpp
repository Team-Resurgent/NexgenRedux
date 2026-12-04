#include "bindings/script_refs.h"
#include "net/net.h"
#include "net/socket.h"
#include "platform/console.h"
#include "platform/machines.h"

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
        bool fileFlush(XboxFileRef* f) { return f->file && consoleFlush(f->file); }
        u32 pathAttributes(const std::string& path)
        {
            u32 attributes = 0;
            u64 times[3];
            return consoleAttributes(path.c_str(), attributes, times) ? attributes : 0;
        }
        bool setPathAttributes(const std::string& path, u32 attributes) { return consoleSetAttributes(path.c_str(), attributes); }

        // A file's times are 100-nanosecond steps since 1601, universal time; script has them as the clock is:
        // year, month, day, hour, minute, second, and the day of the week, 0 Sunday.
        constexpr i64 kSecondsTo1970 = 11644473600;
        void partsOfTime(u64 ticks, int (&parts)[7])
        {
            const i64 seconds = static_cast<i64>(ticks / 10000000) - kSecondsTo1970;
            i64 days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
            const i64 inDay = seconds - days * 86400;
            parts[6] = static_cast<int>(((days % 7) + 11) % 7);   // 1970-01-01 was a Thursday
            // Howard Hinnant's days to a civil date.
            days += 719468;
            const i64 era = (days >= 0 ? days : days - 146096) / 146097;
            const i64 ofEra = days - era * 146097;
            const i64 yearOfEra = (ofEra - ofEra / 1460 + ofEra / 36524 - ofEra / 146096) / 365;
            const i64 dayOfYear = ofEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
            const i64 mp = (5 * dayOfYear + 2) / 153;
            const i64 month = mp < 10 ? mp + 3 : mp - 9;
            parts[0] = static_cast<int>(yearOfEra + era * 400 + (month <= 2 ? 1 : 0));
            parts[1] = static_cast<int>(month);
            parts[2] = static_cast<int>(dayOfYear - (153 * mp + 2) / 5 + 1);
            parts[3] = static_cast<int>(inDay / 3600);
            parts[4] = static_cast<int>(inDay / 60 % 60);
            parts[5] = static_cast<int>(inDay % 60);
        }
        u64 timeOfParts(int year, int month, int day, int hour, int minute, int second)
        {
            const i64 y = year - (month <= 2 ? 1 : 0);
            const i64 era = (y >= 0 ? y : y - 399) / 400;
            const i64 yearOfEra = y - era * 400;
            const i64 dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
            const i64 ofEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
            const i64 days = era * 146097 + ofEra - 719468;
            const i64 seconds = days * 86400 + hour * 3600 + minute * 60 + second + kSecondsTo1970;
            return seconds > 0 ? static_cast<u64>(seconds) * 10000000 : 0;
        }
        CScriptArray* pathTime(const std::string& path, u32 which)
        {
            asITypeInfo* type = asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<int>");
            u32 attributes = 0;
            u64 times[3];
            if (which > 2 || !consoleAttributes(path.c_str(), attributes, times) || times[which] == 0)
            {
                return CScriptArray::Create(type, 0u);
            }
            int parts[7];
            partsOfTime(times[which], parts);
            CScriptArray* out = CScriptArray::Create(type, 7u);
            for (asUINT i = 0; i < 7; i++)
            {
                *static_cast<int*>(out->At(i)) = parts[i];
            }
            return out;
        }
        bool setPathTime(const std::string& path, u32 which, int year, int month, int day, int hour, int minute, int second)
        {
            if (which > 2 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
                second < 0 || second > 59 || year < 1601)
            {
                return false;
            }
            u64 times[3] = { 0, 0, 0 };
            times[which] = timeOfParts(year, month, day, hour, minute, second);
            return times[which] != 0 && consoleSetTimes(path.c_str(), times);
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

        bool onOriginal() { return consoleAvailable(); }
        bool on360() { return xbox360::available(); }

        // Only on the console it is for: each has its own disks, by its own numbers.
        template <bool (*On)()>
        XboxDiskRef* openDisk(u32 which)
        {
            void* disk = On() ? consoleOpenDisk(which, false) : nullptr;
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
        // Memory, on the console these are for: Xbox:: on the original, Xbox360:: on the 360, and nothing elsewhere.

        // An address that isn't mapped is refused, not read: reading it would stop the console.
        template <bool (*On)()>
        u32 peek(u32 address, u32 bytes)
        {
            bytes = bytesOf(bytes);
            return On() && consoleReadable(address, bytes) ? consolePeek(address, bytes) : 0;
        }
        template <bool (*On)()>
        bool poke(u32 address, u32 value, u32 bytes)
        {
            bytes = bytesOf(bytes);
            if (!On() || !consoleWritable(address, bytes))
            {
                return false;
            }
            consolePoke(address, value, bytes);
            return true;
        }
        template <bool (*On)()>
        bool readable(u32 address, u32 bytes) { return On() && consoleReadable(address, bytes); }
        template <bool (*On)()>
        bool writable(u32 address, u32 bytes) { return On() && consoleWritable(address, bytes); }
        // As far as it is mapped: shorter, then, than was asked.
        template <bool (*On)()>
        std::string peekBytes(u32 address, u32 count)
        {
            std::string out;
            if (!On() || count > 16u * 1024 * 1024)
            {
                return out;
            }
            out.reserve(count);
            u32 i = 0;
            while (i < count)
            {
                const u32 inPage = 0x1000 - ((address + i) & 0xFFF);
                const u32 here = inPage < count - i ? inPage : count - i;
                if (!consoleReadable(address + i, here))
                {
                    break;
                }
                for (u32 j = 0; j < here; j++)
                {
                    out.push_back(static_cast<char>(consolePeek(address + i + j, 1)));
                }
                i += here;
            }
            return out;
        }
        template <bool (*On)()>
        u32 physicalOf(u32 address) { return On() ? consolePhysicalOf(address) : 0; }
        u32 mapPhysical(u32 physical, u32 bytes) { return consoleAvailable() ? consoleMapPhysical(physical, bytes) : 0; }
        void unmapPhysical(u32 address, u32 bytes)
        {
            if (consoleAvailable())
            {
                consoleUnmapPhysical(address, bytes);
            }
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

    namespace
    {
        // --- The Xbox 360's own ---

        CScriptArray* strings(const std::vector<std::string>& names)
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>"), static_cast<asUINT>(names.size()));
            for (size_t i = 0; i < names.size(); i++)
            {
                out->SetValue(static_cast<asUINT>(i), const_cast<std::string*>(&names[i]));
            }
            return out;
        }
        // --- What the original's kernel has, and keeps ---

        u64 ogMemory(u32 what)
        {
            u64 bytes[8];
            return what < 8 && consoleMemoryStats(bytes) ? bytes[what] : 0;
        }
        u64 ogUptime() { return consoleUptime(); }
        u32 ogThreads()
        {
            u32 threads = 0, handles = 0;
            consoleProcessStats(threads, handles);
            return threads;
        }
        u32 ogHandles()
        {
            u32 threads = 0, handles = 0;
            consoleProcessStats(threads, handles);
            return handles;
        }
        CScriptArray* ogDevices()
        {
            std::vector<std::string> names;
            consoleDevices(names);
            return strings(names);
        }
        CScriptArray* ogDrives()
        {
            std::vector<std::string> names;
            consoleDriveLetters(names);
            return strings(names);
        }
        bool ogVolume(const std::string& letter, std::string& label, u32& serial, std::string& system)
        {
            serial = 0;
            return !letter.empty() && consoleVolume(letter[0], label, serial, system);
        }
        u32 ogKeepMemory(u32 bytes) { return consoleKeepMemory(bytes); }
        void ogReleaseMemory(u32 address) { consoleReleaseMemory(address); }
        u32 ogFileCache() { return consoleFileCache() * 4; }
        bool ogSetFileCache(u32 kilobytes) { return consoleSetFileCache((kilobytes + 3) / 4); }

        std::string x360Text(xbox360::Text what) { return what < xbox360::Text::Count ? xbox360::text(what) : ""; }
        std::string x360Setting(u32 category, u32 index)
        {
            std::string bytes;
            return xbox360::setting(category, index, bytes) ? bytes : "";
        }
        CScriptArray* x360Time()
        {
            int parts[7] = {};
            const u64 now = xbox360::clock();
            if (now)
            {
                partsOfTime(now, parts);
            }
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<int>"), 7);
            for (asUINT i = 0; i < 7; i++)
            {
                *static_cast<int*>(out->At(i)) = parts[i];
            }
            return out;
        }
        bool x360SetClock(int year, int month, int day, int hour, int minute, int second)
        {
            if (year < 1601 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
            {
                return false;
            }
            return xbox360::setClock(timeOfParts(year, month, day, hour, minute, second));
        }
        u64 x360Memory(u32 what)
        {
            u64 bytes[8];
            return what < 8 && xbox360::memory(bytes) ? bytes[what] : 0;
        }
        u64 x360Uptime() { return xbox360::uptime(); }
        std::string x360LaunchData() { return xbox360::launchData(); }
        bool x360LaunchWith(const std::string& path, const std::string& data) { return xbox360::launchWith(path.c_str(), data); }
        CScriptArray* x360Devices()
        {
            std::vector<std::string> names;
            xbox360::devices(names);
            return strings(names);
        }
        CScriptArray* x360Drives()
        {
            std::vector<std::string> names;
            xbox360::links(names);
            return strings(names);
        }
        std::string x360Mounted(const std::string& name) { return xbox360::linkTarget(name.c_str()); }
        bool x360Volume(const std::string& name, std::string& label, u32& serial, std::string& system) { return xbox360::volume(name.c_str(), label, serial, system); }
    }

    void bindXbox(Binder& b)
    {
        // Each console's own types are in its own namespace, as Xbox::File and Xbox360::File: what both have is
        // given to each of them, and what only the original has is in Xbox alone.
        const auto tray = [&](const char* name)
        {
            b.enumType(name, "What the disc tray is doing.");
            b.enumValue("Closed", static_cast<int>(Tray::Closed), "Closed, with a disc in it.");
            b.enumValue("Open", static_cast<int>(Tray::Open), "Open.");
            b.enumValue("Moving", static_cast<int>(Tray::Moving), "On its way.");
            b.enumValue("Empty", static_cast<int>(Tray::Empty), "Closed, with nothing in it.");
            b.enumValue("Unknown", static_cast<int>(Tray::Unknown), "It can't be told.");
        };
        const auto file = [&](const char* name, const char* doc)
        {
            b.refType(name, 0, doc);
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(XboxFileRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(XboxFileRef, release));
            b.method("string read(uint bytes)", NX_OBJ_LAST(fileRead), "Up to so many bytes, from where it is: fewer at the end. Up to 16 MB at once.");
            b.method("uint write(const string &in bytes)", NX_OBJ_LAST(fileWrite), "Bytes where it is, over what is there, then beyond. How many went.");
            b.method("bool seek(uint64 at)", NX_OBJ_LAST(fileSeek), "Goes to a byte.");
            b.method("uint64 get_at() const property", NX_OBJ_LAST(fileAt), "Which byte it is at.");
            b.method("uint64 get_size() const property", NX_OBJ_LAST(fileSize), "How many bytes it has.");
            b.method("bool cut()", NX_OBJ_LAST(fileCut), "Ends it where it is.");
            b.method("bool flush()", NX_OBJ_LAST(fileFlush), "What has been written to it goes to the disk now, not when the system gets to it: before a save is said to be done, or the power may go.");
            b.method("void close()", NX_OBJ_LAST(fileClose), "Closes it now.");
            b.method("bool get_open() const property", NX_OBJ_LAST(fileOpen), "Whether it is still open.");
        };

        tray("Xbox::Tray");

        b.enumType("Xbox::Text", "Things the original Xbox can say about itself: Xbox::text.");
        b.enumValue("Kernel", static_cast<int>(ConsoleText::Kernel), "The version of its kernel.");
        b.enumValue("Hardware", static_cast<int>(ConsoleText::Hardware), "Which chips it has.");
        b.enumValue("Serial", static_cast<int>(ConsoleText::Serial), "Its serial number.");
        b.enumValue("Ethernet", static_cast<int>(ConsoleText::Ethernet), "Its network hardware address.");
        b.enumValue("Region", static_cast<int>(ConsoleText::Region), "Where it was sold.");
        b.enumValue("Video", static_cast<int>(ConsoleText::Video), "Its kind of picture.");
        b.enumValue("Cable", static_cast<int>(ConsoleText::Cable), "The cable to the television.");
        b.enumValue("DiskModel", static_cast<int>(ConsoleText::DiskModel), "The hard disk's model, as the system read it when it started.");
        b.enumValue("DiskSerial", static_cast<int>(ConsoleText::DiskSerial), "The hard disk's serial number.");

        b.enumType("Xbox::Memory", "Some of the memory: Xbox::memory.");
        const char* const ogMemoryNames[8][2] = { { "Total", "All of it." }, { "Free", "What is free." }, { "Committed", "What has been given out." },
                                                  { "Reserved", "What has been set aside, given out or not." }, { "Pool", "The kernel's pool." },
                                                  { "Stacks", "Threads' stacks." }, { "Images", "Code." }, { "Cache", "The file cache's." } };
        for (int i = 0; i < 8; i++)
        {
            b.enumValue(ogMemoryNames[i][0], i, ogMemoryNames[i][1]);
        }
        b.enumType("Xbox::PortStep", "One step of Xbox::portSteps.");
        b.enumValue("Out8", static_cast<int>(PortStep::Out8), "Writes the value, a byte.");
        b.enumValue("Out16", static_cast<int>(PortStep::Out16), "Writes the value, two bytes.");
        b.enumValue("Out32", static_cast<int>(PortStep::Out32), "Writes the value, four bytes.");
        b.enumValue("In8", static_cast<int>(PortStep::In8), "Reads a byte into `read`.");
        b.enumValue("In16", static_cast<int>(PortStep::In16), "Reads two bytes.");
        b.enumValue("In32", static_cast<int>(PortStep::In32), "Reads four bytes.");
        b.enumValue("WaitFor", static_cast<int>(PortStep::WaitFor), "Waits until the byte read, and the mask, is the value: up to two seconds, then all of it is false.");
        b.enumValue("Stall", static_cast<int>(PortStep::Stall), "Waits the value in microseconds, up to 100,000.");
        b.enumValue("ReadWords", static_cast<int>(PortStep::ReadWords), "Reads the value's number of two-byte words into `read`: a sector is 256.");
        b.enumValue("WriteWords", static_cast<int>(PortStep::WriteWords), "Writes the value's number of words from `words`.");

        file("Xbox::File", "A file on any of the original Xbox's drives, open: see Xbox::open. It is closed when it is let go.");

        auto disk = [&b](const char* name, const char* doc, const char* numbers) {
            b.refType(name, 0, doc);
            b.behaviour(asBEHAVE_FACTORY, "Disk@ f(const string &in image, uint sectorSize = 512)", NX_FN(diskImage));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(XboxDiskRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(XboxDiskRef, release));
            b.method("uint64 get_sectors() const property", NX_OBJ_LAST(diskSectors), "How many it has.");
            b.method("uint get_sectorSize() const property", NX_OBJ_LAST(diskSectorBytes), "Bytes in each, as the disk says: 512 for a hard disk, up to 64 KB.");
            b.method("string read(uint64 sector, uint count = 1) const", NX_OBJ_LAST(diskRead), "So many sectors from one, up to 1 MB: empty if they aren't all there.");
            b.method("bool write(uint64 sector, const string &in data)", NX_OBJ_LAST(diskWrite), "Whole sectors from one, up to 1 MB, as they are given: nothing is checked. Afterwards, dismount what is on them, so the system reads them again.");
            b.method("bool get_isImage() const property", NX_OBJ_LAST(diskIsImage), "Whether it is a picture in memory.");
            b.method("uint get_number() const property", NX_OBJ_LAST(diskNumber), numbers);
            b.method("string get_image() const property", NX_OBJ_LAST(diskBytes), "A picture's bytes, as it is now. Empty for the console's.");
        };
        disk("Xbox::Disk", "A whole disk as sectors: the original Xbox's, from Xbox::disk, or a picture of one in memory, on any machine, for tools and tests. engine:disk.as reads its partitions and FATX.", "Which of the console's it is, 0 or 1.");

        tray("Xbox360::Tray");
        file("Xbox360::File", "A file on any of the Xbox 360's drives that is mounted, open: see Xbox360::open. It is closed when it is let go.");
        disk("Xbox360::Disk", "A whole disk as sectors: the Xbox 360's, from Xbox360::disk, or a picture of one in memory, on any machine.", "Which of the console's it is: 0 the hard disk, 1 to 3 USB storage.");
        b.enumType("Xbox360::Text", "Things the Xbox 360 can say about itself: Xbox360::text.");
        b.enumValue("Kernel", static_cast<int>(xbox360::Text::Kernel), "The kernel's version, such as \"2.0.17559.0\".");
        b.enumValue("Region", static_cast<int>(xbox360::Text::Region), "Where it is from: North America, Asia, Europe, the rest of the world, or a development kit.");
        b.enumValue("Language", static_cast<int>(xbox360::Text::Language), "The language it is set to.");
        b.enumValue("Video", static_cast<int>(xbox360::Text::Video), "What it sends to the screen, such as \"1280x720p, 60 Hz, widescreen\".");
        b.enumValue("Player", static_cast<int>(xbox360::Text::Player), "The first player's gamertag, or empty if no one is signed in.");
        b.enumValue("Ethernet", static_cast<int>(xbox360::Text::Ethernet), "Its network hardware address.");
        b.enumValue("Cable", static_cast<int>(xbox360::Text::Cable), "The cable to the television.");
        b.enumValue("Graphics", static_cast<int>(xbox360::Text::Graphics), "The graphics chip's number and its clock, which tell the boards apart.");
        b.enumValue("Hardware", static_cast<int>(xbox360::Text::Hardware), "What the kernel says of the hardware: its flags, threads and PCI bridge.");
        b.enumType("Xbox360::Memory", "Some of the memory: Xbox360::memory.");
        const char* const memoryNames[8][2] = { { "Total", "All of it." }, { "Free", "What is free for the title." }, { "Physical", "The title's physical memory." },
                                                { "Virtual", "The title's virtual memory." }, { "Pool", "The title's pool." }, { "Stacks", "Its threads' stacks." },
                                                { "Images", "Its code." }, { "Cache", "The file cache's." } };
        for (int i = 0; i < 8; i++)
        {
            b.enumValue(memoryNames[i][0], i, memoryNames[i][1]);
        }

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
        b.function("string text(Text what)", NX_FN(text), "Something about the console.");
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
        b.function("File@ open(const string &in path, bool write = false)", NX_FN(openFile), "A file on any drive that is mounted, to read; or to write, made if it isn't there and kept as it is if it is. Null if it can't be.");
        b.function("bool remove(const string &in path)", NX_FN(removeFile), "Deletes a file.");
        b.function("bool removeFolder(const string &in path)", NX_FN(removeFolder), "Deletes a folder that is empty.");
        b.function("bool makeFolder(const string &in path)", NX_FN(makeFolder), "Makes a folder, in one that is there.");
        b.function("bool rename(const string &in from, const string &in to)", NX_FN(renamePath), "Moves or renames a file or folder, on the same drive.");
        b.function("bool exists(const string &in path)", NX_FN(pathExists), "Whether a file or folder is there.");
        b.function("bool isFolder(const string &in path)", NX_FN(pathIsFolder), "Whether it is a folder.");
        b.function("uint64 fileSize(const string &in path)", NX_FN(pathSize), "How many bytes a file has.");
        b.function("uint attributes(const string &in path)", NX_FN(pathAttributes), "A file's or folder's attributes, added together: 1 read-only, 2 hidden, 4 system, 16 a folder, 32 archive. 0 if it isn't there.");
        b.function("bool setAttributes(const string &in path, uint attributes)", NX_FN(setPathAttributes), "Sets them: read-only, hidden, system, archive.");
        b.function("array<int>@ fileTime(const string &in path, uint which = 1)", NX_FN(pathTime), "When a file or folder was made (0), last written (1) or last read (2), in universal time: year, month, day, hour, minute, second, and the day of the week, 0 Sunday. Empty if it isn't there or the drive doesn't keep that time.");
        b.function("bool setFileTime(const string &in path, uint which, int year, int month, int day, int hour, int minute, int second)", NX_FN(setPathTime), "Sets one of them, in universal time: 0 made, 1 written, 2 read.");
        b.function("bool mount(const string &in letter, const string &in device)", NX_FN(mountDrive), "Gives a device a letter, as \"H\" for \"\\\\Device\\\\Harddisk0\\\\Partition8\" or \"\\\\Device\\\\Harddisk1\\\\Partition1\": then it is a drive like any other. D is the title's own drive, which its files are read from: what it loads after another is mounted there comes from that, until unmount(\"D\") puts its own back.");
        b.function("bool unmount(const string &in letter)", NX_FN(unmountDrive), "Takes the letter away; for D, puts back the title's own.");
        b.function("string mounted(const string &in letter)", NX_FN(mountedDrive), "The device a letter is, or empty.");
        b.function("bool dismount(const string &in device)", NX_FN(dismountDevice), "Lets the system forget what it knew of a device's files, after its sectors have been written, or a disc changed: it reads them again.");
        b.function("uint get_memoryUnits() property", NX_FN(consoleMemoryUnits), "The memory units that are in: a bit for each, port * 2 + slot, the top slot 0.");
        b.function("string mountMemoryUnit(uint port, uint slot)", NX_FN(mountUnit), "Gives one a letter, which this says; empty if it can't be.");
        b.function("bool unmountMemoryUnit(uint port, uint slot)", NX_FN(consoleUnmountMemoryUnit), "Lets it go, before it is taken out.");
        b.function("bool format(const string &in device, uint clusterBytes = 16384)", NX_FN(formatDevice), "Formats a partition as the system does, everything on it lost: 16 KB clusters, and twice as many for each 256 GB beyond the first. Nothing is checked: drive C too.");
        b.function("Disk@ disk(uint which = 0)", NX_FN(openDisk<onOriginal>), "A whole disk, 0 or 1, as sectors of the size it says. Null if there is none.");
        b.function("bool partition(uint disk, uint number, uint64 &out start, uint64 &out sectors)", NX_FN(partitionOf), "Where the system has a partition, 1 to 14, in sectors of 512 bytes: as the firmware set it up, whether or not a table on the disk says so. False if there is none.");
        b.function("uint portIn(uint port, uint bytes = 1)", NX_FN(portIn), "Reads a port: 1, 2 or 4 bytes.");
        b.function("void portOut(uint port, uint value, uint bytes = 1)", NX_FN(portOut), "Writes a port.");
        b.function("uint peek(uint address, uint bytes = 4)", NX_FN(peek<onOriginal>), "Reads memory as the console maps it: 0xFF000000 on is the flash, 0xFD000000 the graphics chip, 0x80000000 on all the memory. An address that isn't mapped gives 0, rather than stopping the console: see readable.");
        b.function("bool poke(uint address, uint value, uint bytes = 4)", NX_FN(poke<onOriginal>), "Writes memory. False, and nothing written, if the address isn't mapped to be written.");
        b.function("string peekBytes(uint address, uint count)", NX_FN(peekBytes<onOriginal>), "Many bytes of memory, as a flash's are read. Up to 16 MB, and only as far as it is mapped.");
        b.function("bool readable(uint address, uint bytes = 1)", NX_FN(readable<onOriginal>), "Whether all those bytes are mapped, so that they can be read.");
        b.function("bool writable(uint address, uint bytes = 1)", NX_FN(writable<onOriginal>), "Whether all those bytes are mapped to be written. It says nothing of what writing them would do.");
        b.function("uint mapPhysical(uint physical, uint bytes)", NX_FN(mapPhysical), "Maps physical memory, or a chip's registers, uncached, to an address peek and poke use: 0 if it can't be. Unmap it when done.");
        b.function("void unmapPhysical(uint address, uint bytes)", NX_FN(unmapPhysical), "Unmaps what mapPhysical mapped, with the same size.");
        b.function("uint physicalOf(uint address)", NX_FN(physicalOf<onOriginal>), "The physical address that an address is mapped to: 0 if it isn't mapped.");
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
        b.function("array<string>@ devices()", NX_FN(ogDevices), "The devices the kernel has, as \"Harddisk0\", \"CdRom0\" or \"MU_0\".");
        b.function("array<string>@ drives()", NX_FN(ogDrives), "The drive letters the kernel links, whoever mounted them: mounted(letter) says where each goes.");
        b.function("bool volume(const string &in letter, string &out label, uint &out serial, string &out system)", NX_FN(ogVolume), "A drive's label, serial number and file system, such as \"FATX\".");
        b.function("uint64 memory(Memory what)", NX_FN(ogMemory), "Bytes of memory, as the kernel counts them.");
        b.function("uint64 get_uptime() property", NX_FN(ogUptime), "Milliseconds since the console was turned on.");
        b.function("uint get_threads() property", NX_FN(ogThreads), "How many threads there are.");
        b.function("uint get_handles() property", NX_FN(ogHandles), "How many handles are open.");
        b.function("bool setScratch(uint bits)", NX_FN(consoleSetScratch), "Sets the system controller's scratch bits, as the kernel does, raw: the firmware reads them when it starts again.");
        b.function("void secureTrayEject()", NX_FN(consoleSecureTrayEject), "From now on, opening the tray restarts the console, as it does for a game from a disc.");
        b.function("uint keepMemory(uint bytes)", NX_FN(ogKeepMemory), "Memory that stays when another title is launched, up to 32 MB, at an address peek and poke use: 0 if it can't be. Give the title physicalOf it, in its launch data; it reads it with mapPhysical.");
        b.function("void releaseMemory(uint address)", NX_FN(ogReleaseMemory), "Lets go of what keepMemory kept.");
        b.function("uint get_fileCache() property", NX_FN(ogFileCache), "Kilobytes the system keeps of files it has read.");
        b.function("bool setFileCache(uint kilobytes)", NX_FN(ogSetFileCache), "Sets it, up to 32 MB: more for a game that reads its files again and again, less for more memory.");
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
        b.function("File@ open(const string &in path, bool write = false)", NX_FN(openFile), "A file on a drive that is mounted, as \"hdd:\\Folder\\File\", to read; or to write, made if it isn't there. Null if it can't be.");
        b.function("array<string>@ folders(const string &in path)", NX_FN(folders), "The folders in one.");
        b.function("array<string>@ files(const string &in path)", NX_FN(files), "The files in one.");
        b.function("bool remove(const string &in path)", NX_FN(removeFile), "Deletes a file.");
        b.function("bool removeFolder(const string &in path)", NX_FN(removeFolder), "Deletes a folder that is empty.");
        b.function("bool makeFolder(const string &in path)", NX_FN(makeFolder), "Makes a folder.");
        b.function("bool rename(const string &in from, const string &in to)", NX_FN(renamePath), "Moves or renames a file or folder, on the same drive.");
        b.function("bool exists(const string &in path)", NX_FN(pathExists), "Whether a file or folder is there.");
        b.function("bool isFolder(const string &in path)", NX_FN(pathIsFolder), "Whether it is a folder.");
        b.function("uint64 fileSize(const string &in path)", NX_FN(pathSize), "How many bytes a file has.");
        b.function("uint attributes(const string &in path)", NX_FN(pathAttributes), "A file's or folder's attributes, added together: 1 read-only, 2 hidden, 4 system, 16 a folder, 32 archive. 0 if it isn't there.");
        b.function("bool setAttributes(const string &in path, uint attributes)", NX_FN(setPathAttributes), "Sets them: read-only, hidden, system, archive. The 360's FATX keeps only hidden.");
        b.function("array<int>@ fileTime(const string &in path, uint which = 1)", NX_FN(pathTime), "When a file or folder was made (0), last written (1) or last read (2), in universal time: year, month, day, hour, minute, second, and the day of the week, 0 Sunday. Empty if it isn't there or the drive doesn't keep that time.");
        b.function("bool setFileTime(const string &in path, uint which, int year, int month, int day, int hour, int minute, int second)", NX_FN(setPathTime), "Sets one of them, in universal time: 0 made, 1 written, 2 read.");
        b.function("uint peek(uint address, uint bytes = 4)", NX_FN(peek<on360>), "Reads the title's memory as the 360 maps it for a title. An address that isn't mapped gives 0, rather than stopping the console: see readable.");
        b.function("bool poke(uint address, uint value, uint bytes = 4)", NX_FN(poke<on360>), "Writes memory. False, and nothing written, if the address isn't mapped to be written.");
        b.function("string peekBytes(uint address, uint count)", NX_FN(peekBytes<on360>), "Many bytes of memory. Up to 16 MB, and only as far as it is mapped.");
        b.function("bool readable(uint address, uint bytes = 1)", NX_FN(readable<on360>), "Whether all those bytes are mapped, so that they can be read.");
        b.function("bool writable(uint address, uint bytes = 1)", NX_FN(writable<on360>), "Whether all those bytes are mapped to be written. It says nothing of what writing them would do.");
        b.function("uint physicalOf(uint address)", NX_FN(physicalOf<on360>), "The physical address that an address is mapped to: 0 if it isn't mapped. Physical memory can't be mapped on the 360: the hypervisor keeps it.");
        b.function("string text(Text what)", NX_FN(x360Text), "Something about the console.");
        b.function("string setting(uint category, uint index)", NX_FN(x360Setting), "One of the console's settings, raw, by the kernel's category and number: 3, 9 the language; 2, 1 the network address; 3, 1 the time zone's bias. Empty if it isn't there, or is a secret (the reset key, Live's credentials, the parental code).");
        b.function("array<int>@ universalTime()", NX_FN(x360Time), "The console's clock in universal time: year, month, day, hour, minute, second, and the day of the week, 0 Sunday.");
        b.function("bool setClock(int year, int month, int day, int hour, int minute, int second)", NX_FN(x360SetClock), "Sets it, in universal time.");
        b.function("uint64 memory(Memory what)", NX_FN(x360Memory), "Bytes of memory, as the kernel counts them.");
        b.function("uint64 get_uptime() property", NX_FN(x360Uptime), "Milliseconds since the console was turned on.");
        b.function("string get_launchData() property", NX_FN(x360LaunchData), "What it was given when it was started, by another title.");
        b.function("bool launch(const string &in path, const string &in data)", NX_FN(x360LaunchWith), "Runs another title and gives it bytes, which it finds in its own launchData.");
        b.function("array<string>@ devices()", NX_FN(x360Devices), "The devices the system has, as \"Harddisk0\", \"Mass0\" or \"Cdrom0\": \"\\\\Device\\\\\" and one is what Xbox360::mount takes.");
        b.function("array<string>@ drives()", NX_FN(x360Drives), "The drives that are mounted, by name, as \"hdd\" or \"game\": the system's and the title's.");
        b.function("string mounted(const string &in name)", NX_FN(x360Mounted), "The device a drive is, or empty.");
        b.function("bool volume(const string &in name, string &out label, uint &out serial, string &out system)", NX_FN(x360Volume), "A drive's label, serial number and file system, such as \"FATX\".");
        b.function("Disk@ disk(uint which = 0)", NX_FN(openDisk<on360>), "A whole disk as sectors: 0 the hard disk, 1 to 3 USB storage. Null if there is none.");
        b.names("");
    }
}
