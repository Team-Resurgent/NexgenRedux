#pragma once

#include "base/types.h"
#include "platform/console.h"

#include <string>
#include <vector>

// What one kind of machine can do that others can't, beside the original Xbox's in console.h. Every function is
// there on every platform, so scripts that use them run anywhere: elsewhere available() is false, readings are -1
// or empty, and the rest do nothing.
namespace nx
{
    namespace xbox360
    {
        bool available();
        // Degrees Celsius, or -1. 0 the processor, 1 the graphics, 2 the memory, 3 the board.
        int temperature(u32 which);
        Tray tray();
        bool moveTray(bool open);
        // The ring of light: a bit for each quarter, green in the low four and red in the high; 0 lets the console
        // decide again.
        bool setLights(u8 pattern);
        enum class Text : u8 { Kernel, Region, Language, Video, Player, Ethernet, Cable, Graphics, Hardware, Count };
        std::string text(Text what);
        // One of the console's settings, by the kernel's category and number, raw: false for the few that are secrets
        // (the reset key, Live's credentials, the parental code and its hint, the media centre's keys).
        bool setting(u32 category, u32 index, std::string& bytes);
        // The clock, in 100 ns steps since 1601, universal time; and set.
        u64 clock();
        bool setClock(u64 when);
        // Memory in bytes: all of it, free, then the title's own physical, virtual, pool, stack, image and cache.
        bool memory(u64 (&bytes)[8]);
        // Milliseconds since the console was turned on.
        u64 uptime();
        // What this title was given when it was started, and running another with something given to it.
        std::string launchData();
        bool launchWith(const char* path, const std::string& data);
        // Devices the system has (\Device\...), the names it links to them (as "hdd", "game") and where each goes, and
        // a mounted drive's label, serial number and file system.
        void devices(std::vector<std::string>& out);
        void links(std::vector<std::string>& out);
        std::string linkTarget(const char* name);
        bool volume(const char* name, std::string& label, u32& serial, std::string& system);
        // "game:\\Other\\default.xex". False if it isn't there; otherwise this one ends.
        bool launch(const char* path);
        void toDashboard();
        void restart();
        void powerOff();

        // Drives by name, as "hdd" for "\Device\Harddisk0\Partition1" or "usb0" for "\Device\Mass0": then
        // "hdd:\Folder" is a path. Megabytes on one, and free; 0 if it isn't there.
        bool mount(const char* name, const char* device);
        bool unmount(const char* name);
        bool driveSpace(const char* name, u64& total, u64& free);

        // The system: whether its guide is over the game, and how many times the storage and who is signed in have
        // changed since the title started. Asked, they take what the system has said since.
        bool guideOpen();
        u32 storageChanges();
        u32 signInChanges();

        // The system's own boxes, one at a time: started here, and then asked, as they go on while the game does.
        bool askText(const char* title, const char* description, const char* given, u32 most, bool password);
        bool askChoice(const char* title, const char* text, const std::string* buttons, u32 count);
        bool askStorage(u64 bytes);
        bool showSignIn(u32 panes);
        // 0 while one is up, 1 answered, 2 cancelled, -1 none asked.
        int asked();
        std::string answerText();
        int answerChoice();
        u32 answerStorage();

        // Players 0 to 3.
        bool signedIn(u32 player);
        std::string playerName(u32 player);
        // A number the system knows them by, in hex: to tell saves apart, not to send anywhere.
        std::string playerId(u32 player);
        // Their gamer picture, RGBA, 64 a side (32 small). False if there is none.
        bool playerPicture(u32 player, bool small, std::string& rgba, u32& side);
        // What a pad is: 1 a controller, 2 a wheel, 3 an arcade stick, 4 a flight stick, 5 a dance pad, 6 a guitar...
        int padKind(u32 pad);
        // A pad's flags as the system gives them (XINPUT_CAPS_...: 0x1 force feedback, 0x2 wireless, 0x4 a headset port,
        // 0x8 a port for an add-on such as a chatpad, 0x10 no navigation buttons), raw; -1 if none is there.
        int padFlags(u32 pad);
        // The lock keys on a chatpad or keyboard, as the last key typed had them: 1 caps lock, 2 num lock. The
        // platform's keyboard reading passes each stroke's flags on.
        u32 keyLocks();
        void noteKeystroke(u32 flags);
        // The system's screen saver, which dims the picture after a while with no input; on by default.
        void screenSaver(bool on);
        // How the speakers are set up, as the system has it (XAUDIOSPEAKERCONFIG): the low 16 bits analogue (1
        // surround, 2 mono, 3 stereo), the high ones digital (0x10000 Dolby Digital, 0x20000 WMA Pro). 0 if not known.
        u32 speakerConfig();

        // The Xbox Live Vision camera. Its state (-1 if the camera library won't start, 0 not there, 1 in, 2 ready, 3 failed, 4 on a full-speed port).
        int cameraState();
        // Frames at a size the camera has (160x120, 176x144, 320x240, 352x288, 640x480) and so many a second (0 as
        // fast as it can); the newest as RGBA once one has come, false meanwhile.
        bool startCamera(u32 width, u32 height, u32 rate);
        void stopCamera();
        bool cameraFrame(std::string& rgba, u32& width, u32& height);
        // One still, waited for: up to 1280x960.
        bool cameraSnapshot(u32 width, u32 height, std::string& rgba);
        // Its settings by the SDK's id (XCAMCONFIGID_...: 102 brightness, 103 contrast...), raw; and its zoom (1, 2 or
        // 4) and where it looks, from the middle.
        bool cameraSetting(u32 id, int& value);
        bool setCameraSetting(u32 id, int value);
        bool cameraView(u32 zoom, int x, int y);
        // Whether the player's own music is playing, from the guide, over the game's.
        bool playerMusic();
        // Sixteen bytes to the system controller, and its sixteen back. Nothing is checked.
        bool smc(const u8 (&request)[16], u8 (&answer)[16]);

        // A player's profile setting by the SDK's own id (XPROFILE_...), raw: its kind (1 a 32-bit number, 4 text, 5 a
        // float, 6 bytes...) and its bytes, text as UTF-8. Writing is for the title's own (XPROFILE_TITLE_SPECIFIC1 to 3).
        bool profileSetting(u32 player, u32 id, u32& kind, std::string& bytes);
        bool setProfileSetting(u32 player, u32 id, u32 kind, const std::string& bytes);
        // LZX, as the system's packages are squeezed: in, and back to so many bytes.
        bool compress(const std::string& in, std::string& out);
        bool decompress(const std::string& in, u32 size, std::string& out);
        // The Kinect's bodies: started, then read each frame. A bit for each of six that is tracked, and for each, twenty
        // joints: x, y and z in metres from the sensor, and how sure it is (0 not, 1 guessed, 2 seen).
        bool startKinect();
        void stopKinect();
        u32 readKinect(float (&joints)[6][20][4]);

        // An XMV (or WMV) film, played by the system's own player from bytes that are kept while it is open; its sound
        // goes out through XAudio2 by itself. Its size; nullptr if it isn't one. Its next frame is drawn by the player
        // into whatever is being drawn into, so big, once it is due: false while none is, and seconds till the next.
        void* openXmv(const u8* bytes, size_t size, u32& width, u32& height);
        void closeXmv(void* film);
        void playXmv(void* film, bool play);   // or pause
        bool drawXmv(void* film, u32 width, u32 height, float& next);
        bool xmvDone(void* film);
        float xmvDuration(void* film);
        float xmvFramerate(void* film);   // frames a second, as the film says
        // What draws the films that are open into their pictures: called at the start of each frame, before anything
        // else is drawn. Set once, as the first film opens.
        void setDrawFilms(void (*draw)());

        // A player's avatar, drawn by the system's own renderer over the whole picture this frame, in a rectangle of the
        // screen in pixels: its whole body (0), head (1), or head and shoulders (2). Asked for each frame it is to be
        // seen. False while it isn't there to draw (it is fetched the first time, and drawn once it has come).
        bool showAvatar(u32 player, float x, float y, float width, float height, u32 view);
        // An animation the system has, by its number in the SDK's list of stock ones (0 standing, 8 waving...), played
        // by a player's avatar, over and over.
        bool animateAvatar(u32 player, u32 stock);

        // Chat voice, the system's own, through a headset: started for the players signed in. What a player has said
        // since it was last asked, as packets to send to the others; what another console's player said (by their
        // XUID), to be heard; and who is talking.
        bool startVoice();
        void stopVoice();
        bool headset(u32 player);
        bool talking(u32 player);
        std::string voiceData(u32 player);
        bool hearVoice(u64 xuid, const std::string& data);
        bool remoteTalking(u64 xuid);
        // A signed-in player's XUID, which is how another console knows whose voice it hears; 0 if nobody is.
        u64 playerXuid(u32 player);
    }

    namespace xboxone
    {
        // Running on an Xbox One or Series, as a UWP app.
        bool available();
        enum class Text : u8 { Model, System, Count };
        std::string text(Text what);
        // Megabytes the app may use, or 0.
        u32 memoryLimit();
        // Opens something by its address: a web page, the Store, a setting.
        bool openUri(const char* uri);
    }

    // The desktops, each with what it has.
    namespace windows
    {
        bool available();
        enum class Text : u8 { Version, Computer, User, Count };
        std::string text(Text what);
        // Its build: 22000 and on is Windows 11. 0 if it can't be told, or this isn't Windows.
        u32 build();
        // A file, folder or address, in what Windows opens it with.
        bool open(const char* what);
        // A file, selected in Explorer.
        bool reveal(const char* path);
        bool run(const char* program, const char* arguments);
        // 0 to 100, or -1 without a battery.
        int battery();
        bool charging();
        bool darkMode();
        std::string clipboard();
        bool setClipboard(const char* text);
    }

    namespace mac
    {
        bool available();
        enum class Text : u8 { Version, Computer, User, Count };
        std::string text(Text what);
        bool open(const char* what);
        // A file, selected in the Finder.
        bool reveal(const char* path);
        // An application, by its name or path, with arguments.
        bool run(const char* application, const char* arguments);
        int battery();
        bool charging();
        bool darkMode();
        std::string clipboard();
        bool setClipboard(const char* text);
    }

    namespace linux_
    {
        bool available();
        enum class Text : u8 { Distribution, Kernel, Desktop, Computer, User, Count };
        std::string text(Text what);
        // With xdg-open.
        bool open(const char* what);
        bool run(const char* program, const char* arguments);
        int battery();
        bool charging();
    }
}
