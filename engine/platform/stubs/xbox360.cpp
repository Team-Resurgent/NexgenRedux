#include "platform/machines.h"

// Not an Xbox 360.
namespace nx::xbox360
{
    bool available() { return false; }
    int temperature(u32) { return -1; }
    Tray tray() { return Tray::Unknown; }
    bool moveTray(bool) { return false; }
    bool setLights(u8) { return false; }
    std::string text(Text) { return {}; }
    bool setting(u32, u32, std::string&) { return false; }
    u64 clock() { return 0; }
    bool setClock(u64) { return false; }
    bool memory(u64 (&bytes)[8])
    {
        for (u64& b : bytes) b = 0;
        return false;
    }
    u64 uptime() { return 0; }
    std::string launchData() { return {}; }
    bool launchWith(const char*, const std::string&) { return false; }
    void devices(std::vector<std::string>&) {}
    void links(std::vector<std::string>&) {}
    std::string linkTarget(const char*) { return {}; }
    bool volume(const char*, std::string&, u32& serial, std::string&)
    {
        serial = 0;
        return false;
    }
    bool launch(const char*) { return false; }
    void toDashboard() {}
    void restart() {}
    void powerOff() {}
    bool mount(const char*, const char*) { return false; }
    bool unmount(const char*) { return false; }
    bool driveSpace(const char*, u64& total, u64& free)
    {
        total = free = 0;
        return false;
    }
    bool guideOpen() { return false; }
    u32 storageChanges() { return 0; }
    u32 signInChanges() { return 0; }
    bool askText(const char*, const char*, const char*, u32, bool) { return false; }
    bool askChoice(const char*, const char*, const std::string*, u32) { return false; }
    bool askStorage(u64) { return false; }
    bool showSignIn(u32) { return false; }
    int asked() { return -1; }
    std::string answerText() { return {}; }
    int answerChoice() { return -1; }
    u32 answerStorage() { return 0; }
    bool signedIn(u32) { return false; }
    std::string playerName(u32) { return {}; }
    std::string playerId(u32) { return {}; }
    bool playerPicture(u32, bool, std::string&, u32& side)
    {
        side = 0;
        return false;
    }
    int padKind(u32) { return -1; }
    int padFlags(u32) { return -1; }
    u32 keyLocks() { return 0; }
    void noteKeystroke(u32) {}
    void screenSaver(bool) {}
    u32 speakerConfig() { return 0; }
    int cameraState() { return -1; }
    bool startCamera(u32, u32, u32) { return false; }
    void stopCamera() {}
    bool cameraFrame(std::string&, u32& width, u32& height)
    {
        width = height = 0;
        return false;
    }
    bool cameraSnapshot(u32, u32, std::string&) { return false; }
    bool cameraSetting(u32, int& value)
    {
        value = 0;
        return false;
    }
    bool setCameraSetting(u32, int) { return false; }
    bool cameraView(u32, int, int) { return false; }
    bool playerMusic() { return false; }
    bool smc(const u8 (&)[16], u8 (&answer)[16])
    {
        for (u8& a : answer) a = 0;
        return false;
    }
    bool profileSetting(u32, u32, u32& kind, std::string&)
    {
        kind = 0;
        return false;
    }
    bool setProfileSetting(u32, u32, u32, const std::string&) { return false; }
    bool compress(const std::string&, std::string&) { return false; }
    bool decompress(const std::string&, u32, std::string&) { return false; }
    bool startKinect() { return false; }
    void stopKinect() {}
    u32 readKinect(float (&)[6][20][4]) { return 0; }
    void* openXmv(const u8*, size_t, u32& width, u32& height)
    {
        width = height = 0;
        return nullptr;
    }
    void closeXmv(void*) {}
    void playXmv(void*, bool) {}
    bool drawXmv(void*, u32, u32, float& next)
    {
        next = 0;
        return false;
    }
    bool xmvDone(void*) { return true; }
    float xmvDuration(void*) { return 0; }
    float xmvFramerate(void*) { return 0; }
    void setDrawFilms(void (*)()) {}
    bool showAvatar(u32, float, float, float, float, u32) { return false; }
    bool animateAvatar(u32, u32) { return false; }
    bool startVoice() { return false; }
    void stopVoice() {}
    bool headset(u32) { return false; }
    bool talking(u32) { return false; }
    std::string voiceData(u32) { return {}; }
    bool hearVoice(u64, const std::string&) { return false; }
    bool remoteTalking(u64) { return false; }
    u64 playerXuid(u32) { return 0; }
}
