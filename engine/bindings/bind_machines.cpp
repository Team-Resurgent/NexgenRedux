#include "bindings/script_refs.h"
#include "gpu/gpu.h"
#include "platform/machines.h"

#include <scriptarray/scriptarray.h>
#include "scene/space.h"

// What each kind of machine can do that others can't, beside the original Xbox's in bind_xbox.cpp. Each is a
// namespace of its own, there everywhere so that scripts run anywhere: elsewhere `available` is false.
namespace nx
{
    namespace
    {
        // --- Xbox 360 ---
        bool x360Available() { return xbox360::available(); }
        int x360Cpu() { return xbox360::temperature(0); }
        int x360Gpu() { return xbox360::temperature(1); }
        int x360Memory() { return xbox360::temperature(2); }
        int x360Board() { return xbox360::temperature(3); }
        int x360Tray() { return static_cast<int>(xbox360::tray()); }
        bool x360OpenTray() { return xbox360::moveTray(true); }
        bool x360CloseTray() { return xbox360::moveTray(false); }
        void x360Lights(u32 pattern) { xbox360::setLights(static_cast<u8>(pattern)); }
        bool x360Launch(const std::string& path) { return xbox360::launch(path.c_str()); }
        void x360Dashboard() { xbox360::toDashboard(); }
        void x360Restart() { xbox360::restart(); }
        void x360PowerOff() { xbox360::powerOff(); }
        bool x360Mount(const std::string& name, const std::string& device) { return xbox360::mount(name.c_str(), device.c_str()); }
        bool x360Unmount(const std::string& name) { return xbox360::unmount(name.c_str()); }
        u32 x360DriveSize(const std::string& name)
        {
            u64 total = 0, free = 0;
            return xbox360::driveSpace(name.c_str(), total, free) ? static_cast<u32>(total / (1024 * 1024)) : 0;
        }
        u32 x360DriveFree(const std::string& name)
        {
            u64 total = 0, free = 0;
            return xbox360::driveSpace(name.c_str(), total, free) ? static_cast<u32>(free / (1024 * 1024)) : 0;
        }
        bool x360Guide() { return xbox360::guideOpen(); }
        u32 x360StorageChanges() { return xbox360::storageChanges(); }
        u32 x360SignInChanges() { return xbox360::signInChanges(); }
        bool x360AskText(const std::string& title, const std::string& description, const std::string& given, u32 most, bool password)
        {
            return xbox360::askText(title.c_str(), description.c_str(), given.c_str(), most, password);
        }
        bool x360AskChoice(const std::string& title, const std::string& text, CScriptArray* buttons)
        {
            std::string list[3];
            const u32 count = buttons ? (buttons->GetSize() < 3 ? buttons->GetSize() : 3) : 0;
            for (u32 i = 0; i < count; i++)
            {
                list[i] = *static_cast<const std::string*>(buttons->At(i));
            }
            return xbox360::askChoice(title.c_str(), text.c_str(), list, count);
        }
        bool x360AskStorage(u32 megabytes) { return xbox360::askStorage(static_cast<u64>(megabytes) * 1024 * 1024); }
        bool x360UseStorage(u32 device) { return services().platform->moveSaves(device); }
        Pixels* x360Picture(u32 player, bool small)
        {
            std::string rgba;
            u32 side = 0;
            return xbox360::playerPicture(player, small, rgba, side) ? pixelsFromRgba(reinterpret_cast<const u8*>(rgba.data()), side, side) : nullptr;
        }
        std::string x360Profile(u32 player, u32 id, u32& kind)
        {
            std::string bytes;
            return xbox360::profileSetting(player, id, kind, bytes) ? bytes : "";
        }
        bool x360SetProfile(u32 player, u32 id, const std::string& bytes, u32 kind) { return xbox360::setProfileSetting(player, id, kind, bytes); }
        std::string x360Compress(const std::string& bytes)
        {
            std::string out;
            return xbox360::compress(bytes, out) ? out : "";
        }
        std::string x360Decompress(const std::string& bytes, u32 size)
        {
            std::string out;
            return xbox360::decompress(bytes, size, out) ? out : "";
        }
        float g_joints[6][20][4];
        u32 g_bodies = 0;
        bool x360ShowAvatar(u32 player, float x, float y, float width, float height, u32 view) { return xbox360::showAvatar(player, x, y, width, height, view); }
        bool x360HearVoice(u64 xuid, const std::string& data) { return xbox360::hearVoice(xuid, data); }
        u32 x360ReadKinect()
        {
            g_bodies = xbox360::readKinect(g_joints);
            return g_bodies;
        }
        CScriptArray* x360Joints(u32 body)
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<Vec3>"), body < 6 && (g_bodies & (1u << body)) ? 20 : 0);
            for (asUINT j = 0; j < out->GetSize(); j++)
            {
                *static_cast<Vec3*>(out->At(j)) = Vec3(g_joints[body][j][0], g_joints[body][j][1], g_joints[body][j][2]);
            }
            return out;
        }
        CScriptArray* x360JointsSure(u32 body)
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<uint>"), body < 6 && (g_bodies & (1u << body)) ? 20 : 0);
            for (asUINT j = 0; j < out->GetSize(); j++)
            {
                *static_cast<u32*>(out->At(j)) = static_cast<u32>(g_joints[body][j][3]);
            }
            return out;
        }
        Pixels* x360CameraFrame()
        {
            std::string rgba;
            u32 width = 0, height = 0;
            return xbox360::cameraFrame(rgba, width, height) ? pixelsFromRgba(reinterpret_cast<const u8*>(rgba.data()), width, height) : nullptr;
        }
        Pixels* x360CameraSnapshot(u32 width, u32 height)
        {
            std::string rgba;
            return xbox360::cameraSnapshot(width, height, rgba) ? pixelsFromRgba(reinterpret_cast<const u8*>(rgba.data()), width, height) : nullptr;
        }
        int x360CameraSetting(u32 id)
        {
            int value = 0;
            return xbox360::cameraSetting(id, value) ? value : -1;
        }
        void x360ScreenSaver(bool on) { xbox360::screenSaver(on); }
        std::string x360Smc(CScriptArray* request)
        {
            u8 sent[16] = {}, answer[16] = {};
            for (asUINT i = 0; request && i < request->GetSize() && i < 16; i++)
            {
                sent[i] = static_cast<u8>(*static_cast<const u32*>(request->At(i)));
            }
            return xbox360::smc(sent, answer) ? std::string(reinterpret_cast<const char*>(answer), 16) : std::string();
        }

        // --- Xbox One and Series ---
        bool oneAvailable() { return xboxone::available(); }
        std::string oneModel() { return xboxone::text(xboxone::Text::Model); }
        std::string oneSystem() { return xboxone::text(xboxone::Text::System); }
        u32 oneMemory() { return xboxone::memoryLimit(); }
        bool oneOpen(const std::string& uri) { return xboxone::openUri(uri.c_str()); }

        // --- Windows ---
        bool winAvailable() { return windows::available(); }
        std::string winVersion() { return windows::text(windows::Text::Version); }
        std::string winComputer() { return windows::text(windows::Text::Computer); }
        std::string winUser() { return windows::text(windows::Text::User); }
        bool winOpen(const std::string& what) { return windows::open(what.c_str()); }
        bool winReveal(const std::string& path) { return windows::reveal(path.c_str()); }
        bool winRun(const std::string& program, const std::string& arguments) { return windows::run(program.c_str(), arguments.c_str()); }
        int winBattery() { return windows::battery(); }
        bool winCharging() { return windows::charging(); }
        bool winDark() { return windows::darkMode(); }
        std::string winClipboard() { return windows::clipboard(); }
        void winSetClipboard(const std::string& text) { windows::setClipboard(text.c_str()); }

        // --- macOS ---
        bool macAvailable() { return mac::available(); }
        std::string macVersion() { return mac::text(mac::Text::Version); }
        std::string macComputer() { return mac::text(mac::Text::Computer); }
        std::string macUser() { return mac::text(mac::Text::User); }
        bool macOpen(const std::string& what) { return mac::open(what.c_str()); }
        bool macReveal(const std::string& path) { return mac::reveal(path.c_str()); }
        bool macRun(const std::string& application, const std::string& arguments) { return mac::run(application.c_str(), arguments.c_str()); }
        int macBattery() { return mac::battery(); }
        bool macCharging() { return mac::charging(); }
        bool macDark() { return mac::darkMode(); }
        std::string macClipboard() { return mac::clipboard(); }
        void macSetClipboard(const std::string& text) { mac::setClipboard(text.c_str()); }

        // --- Linux ---
        bool linuxAvailable() { return linux_::available(); }
        std::string linuxDistribution() { return linux_::text(linux_::Text::Distribution); }
        std::string linuxKernel() { return linux_::text(linux_::Text::Kernel); }
        std::string linuxDesktop() { return linux_::text(linux_::Text::Desktop); }
        std::string linuxComputer() { return linux_::text(linux_::Text::Computer); }
        std::string linuxUser() { return linux_::text(linux_::Text::User); }
        bool linuxOpen(const std::string& what) { return linux_::open(what.c_str()); }
        bool linuxRun(const std::string& program, const std::string& arguments) { return linux_::run(program.c_str(), arguments.c_str()); }
        int linuxBattery() { return linux_::battery(); }
        bool linuxCharging() { return linux_::charging(); }
    }

    namespace
    {
        // --- The window and the system, the same on every machine ---
        Platform& platform() { return *services().platform; }
        bool windowAvailable() { const std::string n = platform().name(); return n == "Windows" || n == "Linux" || n == "macOS"; }
        bool windowFullscreen() { return platform().fullscreen(); }
        void windowSetFullscreen(bool on) { platform().setFullscreen(on); }
        std::string g_title = "Nexgen";
        std::string windowTitle() { return g_title; }
        void windowSetTitle(const std::string& title) { g_title = title; platform().setTitle(title.c_str()); }
        u32 windowWidth() { u32 w = 0, h = 0; services().device->size(w, h); return w; }
        u32 windowHeight() { u32 w = 0, h = 0; services().device->size(w, h); return h; }
        bool windowResize(u32 width, u32 height) { return platform().setWindowSize(width, height); }
        Vec2 windowPlace()
        {
            int x = 0, y = 0;
            platform().windowPlace(x, y);
            return { static_cast<float>(x), static_cast<float>(y) };
        }
        void windowSetPlace(const Vec2& at) { platform().setWindowPlace(static_cast<int>(at.x), static_cast<int>(at.y)); }
        bool windowMinimumSize(u32 width, u32 height) { return platform().setMinimumSize(width, height); }
        bool windowMaximised() { return platform().maximised(); }
        void windowSetMaximised(bool on) { platform().setMaximised(on); }
        float windowRefreshRate() { return platform().refreshRate(); }
        bool g_vsync = true;
        bool windowVsync() { return g_vsync; }
        void windowSetVsync(bool on) { g_vsync = on; services().device->setWait(on); }
        // HDR10: how bright white and the brightest are, in nits; 0 for the display's own.
        float g_paperWhite = 0, g_peakBrightness = 0;
        bool windowCanHdr10()
        {
            float peak = 0, white = 0;
            return services().device && services().device->hdrDisplay(peak, white);
        }
        float windowPaperWhite()
        {
            float peak = 0, white = 0;
            if (g_paperWhite <= 0 && services().device)
            {
                services().device->hdrDisplay(peak, white);
            }
            return g_paperWhite > 0 ? g_paperWhite : white > 0 ? white : 200;
        }
        float windowPeakBrightness()
        {
            float peak = 0, white = 0;
            if (g_peakBrightness <= 0 && services().device)
            {
                services().device->hdrDisplay(peak, white);
            }
            return g_peakBrightness > 0 ? g_peakBrightness : peak > 0 ? peak : 1000;
        }
        bool windowHdr10() { return services().device && services().device->hdrOutput(); }
        void windowSetHdr10(bool on)
        {
            if (services().device && !services().device->setHdrOutput(on, windowPaperWhite(), windowPeakBrightness()))
            {
                NX_WARN("Window::hdr10: this GPU or screen can't send HDR10");
            }
        }
        void windowSetPaperWhite(float nits)
        {
            g_paperWhite = nits > 0 ? (nits < 80 ? 80 : nits > 10000 ? 10000 : nits) : 0;
            if (windowHdr10())
            {
                windowSetHdr10(true);
            }
        }
        void windowSetPeakBrightness(float nits)
        {
            g_peakBrightness = nits > 0 ? (nits < 80 ? 80 : nits > 10000 ? 10000 : nits) : 0;
            if (windowHdr10())
            {
                windowSetHdr10(true);
            }
        }
        PointerShape g_pointer = PointerShape::Arrow;
        // Enums go to and from scripts as whole ints: a smaller one leaves the rest of the register as it was.
        int windowPointer() { return static_cast<int>(g_pointer); }
        void windowSetPointer(int value)
        {
            const PointerShape shape = static_cast<PointerShape>(value);
            if (value >= 0 && value < static_cast<int>(PointerShape::Count))
            {
                forgetPointerPicture();
                g_pointer = shape;
                platform().setPointer(shape);
            }
        }
        bool windowFocused() { return platform().focused(); }
        u32 windowDisplays() { return platform().displayCount(); }
        u32 windowDisplay() { return platform().currentDisplay(); }
        Vec2 windowDisplaySize(int index)
        {
            u32 w = 0, h = 0;
            const u32 which = index < 0 ? platform().currentDisplay() : static_cast<u32>(index);
            if (!platform().displaySize(which, w, h) && which == 0)
            {
                services().device->size(w, h);   // a console's screen: what is drawn
            }
            return Vec2(static_cast<float>(w), static_cast<float>(h));
        }
        float windowDpiScale() { return platform().dpiScale(); }
        int windowAntialias() { return services().solids ? static_cast<int>(services().solids->antialias()) : 0; }
        void windowSetAntialias(int value)
        {
            if (services().solids && value >= 0 && value <= static_cast<int>(Antialias::Taa))
            {
                services().solids->setAntialias(static_cast<Antialias>(value));
            }
        }

        // The time of day; -1, or nothing, where it can't be told.
        int timePart(int which)
        {
            u32 parts[3] = {};
            return platform().localTime(parts[0], parts[1], parts[2]) ? static_cast<int>(parts[which]) : -1;
        }
        int systemHour() { return timePart(0); }
        int systemMinute() { return timePart(1); }
        int systemSecond() { return timePart(2); }
        std::string systemClock(bool twelve)
        {
            u32 h = 0, m = 0, s = 0;
            if (!platform().localTime(h, m, s))
            {
                return std::string();
            }
            char out[16];
            if (twelve)
            {
                snprintf(out, sizeof(out), "%u:%02u %s", static_cast<unsigned>(h % 12 ? h % 12 : 12), static_cast<unsigned>(m), h < 12 ? "am" : "pm");
            }
            else
            {
                snprintf(out, sizeof(out), "%02u:%02u", static_cast<unsigned>(h), static_cast<unsigned>(m));
            }
            return out;
        }

        // Windows 11's frame, kept here and given to the window whole each time a part of it changes.
        enum class TitleLook : u8 { System, Light, Dark };
        TitleBar g_titleBar;
        void titleBarChanged() { platform().setTitleBar(g_titleBar); }
        int titleLook() { return g_titleBar.dark + 1; }
        void setTitleLook(int value)
        {
            const TitleLook look = static_cast<TitleLook>(value);
            g_titleBar.dark = look == TitleLook::Light ? 0 : look == TitleLook::Dark ? 1 : -1;
            titleBarChanged();
        }
        u32 rgbOf(const Color& c)
        {
            const auto byte = [](float v) { return static_cast<u32>(v <= 0 ? 0 : v >= 1 ? 255 : v * 255.0f + 0.5f); };
            return c.a <= 0 ? TitleBar::kSystem : (byte(c.r) << 16) | (byte(c.g) << 8) | byte(c.b);
        }
        Color colorOf(u32 rgb)
        {
            if (rgb >= TitleBar::kNone)
            {
                return Color{ 0, 0, 0, 0 };
            }
            return Color{ static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f, static_cast<float>(rgb & 0xFF) / 255.0f, 1 };
        }
        Color titleColor() { return colorOf(g_titleBar.back); }
        void setTitleColor(const Color& c) { g_titleBar.back = rgbOf(c); titleBarChanged(); }
        Color titleTextColor() { return colorOf(g_titleBar.text); }
        void setTitleTextColor(const Color& c) { g_titleBar.text = rgbOf(c); titleBarChanged(); }
        Color borderColor() { return colorOf(g_titleBar.border); }
        void setBorderColor(const Color& c) { g_titleBar.border = rgbOf(c); titleBarChanged(); }
        bool noBorder() { return g_titleBar.border == TitleBar::kNone; }
        void setNoBorder(bool none)
        {
            g_titleBar.border = none ? TitleBar::kNone : TitleBar::kSystem;
            titleBarChanged();
        }
        // What this Windows can do with its frame: colours, borders and corners from Windows 11 on, backdrops from its
        // 2022 update (build 22621). The frame's own window, where there is one.
        bool titleColors() { return windows::build() >= 22000 && platform().nativeWindow() != nullptr; }
        bool backdrops() { return windows::build() >= 22621 && platform().nativeWindow() != nullptr; }
        int corners() { return static_cast<int>(g_titleBar.corners); }
        void setCorners(int value)
        {
            const TitleBar::Corners c = static_cast<TitleBar::Corners>(value);
            if (value >= 0 && value <= static_cast<int>(TitleBar::Corners::SmallRound))
            {
                g_titleBar.corners = c;
                titleBarChanged();
            }
        }
        int backdrop() { return static_cast<int>(g_titleBar.backdrop); }
        void setBackdrop(int value)
        {
            const TitleBar::Backdrop d = static_cast<TitleBar::Backdrop>(value);
            if (value >= 0 && value <= static_cast<int>(TitleBar::Backdrop::Tabbed))
            {
                g_titleBar.backdrop = d;
                titleBarChanged();
            }
        }
        bool windowMessage(const std::string& title, const std::string& text) { return platform().showMessage(title.c_str(), text.c_str(), false); }
        bool windowAsk(const std::string& title, const std::string& text) { return platform().showMessage(title.c_str(), text.c_str(), true); }

        // Where the system has no clipboard, or it can't be reached, the engine keeps one of its own, so copying and
        // pasting still works within the game.
        std::string g_clipboard;
        std::string systemClipboard()
        {
            std::string text;
            return platform().clipboard(text) ? text : g_clipboard;
        }
        void systemSetClipboard(const std::string& text)
        {
            g_clipboard = text.size() > (1u << 20) ? text.substr(0, 1u << 20) : text;
            platform().setClipboard(g_clipboard.c_str());
        }
        std::string systemLocale()
        {
            const std::string l = platform().locale();
            return l.empty() ? "en" : l;
        }
        std::string systemLanguage()
        {
            const std::string l = systemLocale();
            const size_t dash = l.find('-');
            return dash == std::string::npos ? l : l.substr(0, dash);
        }
        u32 systemProcessors() { return platform().processors(); }
        bool systemOpen(const std::string& what)
        {
            if (what.empty())
            {
                return false;
            }
            return windows::available() ? windows::open(what.c_str()) : mac::available() ? mac::open(what.c_str()) : linux_::available() ? linux_::open(what.c_str())
                                                                                     : xboxone::available() ? xboxone::openUri(what.c_str())
                                                                                                             : platform().openOutside(what.c_str());
        }
        int systemBattery()
        {
            bool charging = false;
            return windows::available() ? windows::battery() : mac::available() ? mac::battery() : linux_::available() ? linux_::battery() : platform().battery(charging);
        }
        bool systemCharging()
        {
            bool charging = false;
            return windows::available() ? windows::charging() : mac::available() ? mac::charging() : linux_::available() ? linux_::charging() : platform().battery(charging) >= 0 && charging;
        }
    }

    bool windowWaits() { return windowVsync(); }
    void setWindowWaits(bool on) { g_vsync = on; }

    namespace
    {
        std::vector<std::string> g_arguments;

        CScriptArray* systemArguments()
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>"), static_cast<asUINT>(g_arguments.size()));
            for (size_t i = 0; i < g_arguments.size(); i++)
            {
                out->SetValue(static_cast<asUINT>(i), &g_arguments[i]);
            }
            return out;
        }
        std::string systemChooseFile(const std::string& title, const std::string& kinds, bool save, const std::string& suggested)
        {
            return services().platform->chooseFile(title.c_str(), kinds.c_str(), save, suggested.c_str());
        }
        bool systemWriteChosen(const std::string& bytes) { return services().platform->writeChosen(bytes.data(), bytes.size()); }
        CScriptArray* systemChooseFolder(const std::string& title)
        {
            const std::vector<std::string> names = services().platform->chooseFolder(title.c_str());
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>"), static_cast<asUINT>(names.size()));
            for (asUINT i = 0; i < names.size(); i++)
            {
                *static_cast<std::string*>(out->At(i)) = names[i];
            }
            return out;
        }
        bool systemNotify(const std::string& title, const std::string& text) { return services().platform->notify(title.c_str(), text.c_str()); }
        bool systemAwake() { return services().keepAwake; }
        void systemSetAwake(bool on) { services().keepAwake = on; }   // given to the system by the app, each frame
        int g_orientation = 1;   // as the Android package starts: on its side
        int systemOrientation() { return g_orientation; }
        void systemSetOrientation(int way)
        {
            if (way >= 0 && way <= 2)
            {
                g_orientation = way;
                services().platform->setOrientation(way);
            }
        }
        bool systemSay(const std::string& text) { return services().platform->say(text.c_str()); }
        void systemStopSaying() { services().platform->stopSaying(); }
    }

    void setGameArguments(const std::vector<std::string>& arguments) { g_arguments = arguments; }

    void bindMachines(Binder& b)
    {
        b.enumType("Pointer", "How the mouse pointer looks over the window.");
        const char* const shapes[] = { "PointerArrow", "PointerHand", "PointerText", "PointerCrosshair", "PointerWait", "PointerMove", "PointerResizeAcross", "PointerResizeUpDown",
                                       "PointerNotAllowed" };
        const char* const meanings[] = { "The usual arrow.", "A hand, over what can be clicked.", "A bar, over text to type in.", "A cross, for aiming or picking a point.",
                                         "Busy.", "Arrows four ways, for dragging something about.", "Left and right, for resizing across.", "Up and down.", "Can't be done here." };
        for (u32 i = 0; i < 9; i++)
        {
            b.enumValue(shapes[i], static_cast<int>(i), meanings[i]);
        }

        b.enumType("Antialias", "How the edges of things in space are smoothed.");
        b.enumValue("AntialiasOff", 0, "Not at all: the sharpest, and the quickest.");
        b.enumValue("AntialiasFxaa", 1, "By a pass over each view once it is drawn: cheap, on every GPU with effects, and with every look. A little softer.");
        b.enumValue("AntialiasMsaa", 2, "With four samples to a pixel, on Windows, Linux and macOS: the cleanest. Where a view's look reads its depth (occlusion, reflections, focus, exposure), or the GPU can't, that view is smoothed as by AntialiasFxaa instead. A screen effect after it that asks depthAt sees the sky.");
        b.enumValue("AntialiasTaa", 3, "Over time: each frame nudged by part of a pixel, and what each pixel showed last frame taken in, on Windows, Linux and macOS. As clean as AntialiasMsaa and works with every look, but what moves fast is a little soft. For a view of the whole screen in perspective; elsewhere, and where the GPU can't, as AntialiasFxaa.");

        b.enumType("Orientation", "Which way round a phone or tablet is held for the game.");
        b.enumValue("OrientationAny", 0, "Either, turning as the player turns it, where their phone lets it turn.");
        b.enumValue("OrientationLandscape", 1, "On its side, either way up: as it starts.");
        b.enumValue("OrientationPortrait", 2, "Upright, either way up.");

        b.section("Window", "The window, on a computer: full-screen or not, its size, title and pointer, and messages. On a console there is only the screen: `available` is false, and changing it does nothing.");
        b.names("Window");
        b.function("bool get_available() property", NX_FN(windowAvailable), "Whether there is a window to change: on Windows, Linux and macOS.");
        b.function("bool get_fullscreen() property", NX_FN(windowFullscreen), "Whether it fills the screen.");
        b.function("void set_fullscreen(bool) property", NX_FN(windowSetFullscreen), "Fills the screen without a border, or goes back to a window. Alt and Enter does the same on Windows.");
        b.function("string get_title() property", NX_FN(windowTitle), "What its title bar says.");
        b.function("void set_title(const string &in) property", NX_FN(windowSetTitle), "Changes it.");
        b.function("uint get_width() property", NX_FN(windowWidth), "Pixels across what is drawn: the window's inside, or the screen.");
        b.function("uint get_height() property", NX_FN(windowHeight), "Pixels down.");
        b.function("bool resize(uint width, uint height)", NX_FN(windowResize), "Makes its inside so many pixels, while it isn't full-screen. False where it can't be.");
        b.function("Vec2 get_place() property", NX_FN(windowPlace), "Where its top left is on the desktop: pixels, or points on macOS.");
        b.function("void set_place(const Vec2 &in) property", NX_FN(windowSetPlace), "Moves it there, while it isn't full-screen.");
        b.function("bool smallest(uint width, uint height)", NX_FN(windowMinimumSize), "The smallest the player may make its inside, in pixels: 0 for no less than the system's own. False where it can't be.");
        b.function("bool get_maximised() property", NX_FN(windowMaximised), "Whether it fills the desktop, its frame still round it.");
        b.function("void set_maximised(bool) property", NX_FN(windowSetMaximised), "Fills the desktop, or goes back to its size.");
        b.function("float get_refreshRate() property", NX_FN(windowRefreshRate), "How many times a second the display it is on is drawn: 60, 144... 0 where it can't be said, as on Linux without XRandR.");
        b.function("bool get_vsync() property", NX_FN(windowVsync), "Whether each frame waits for the screen's refresh: true to begin with.");
        b.function("void set_vsync(bool) property", NX_FN(windowSetVsync), "Waits for the refresh, smooth and without tearing, or doesn't, for as many frames as it can make. Consoles always wait.");
        b.function("Antialias get_antialias() property", NX_FN(windowAntialias), "How the edges of things in space are smoothed. Off at first: a game that lets the player choose keeps the choice itself.");
        b.function("void set_antialias(Antialias) property", NX_FN(windowSetAntialias), "How the edges of things in space are smoothed, for every view. Text and the interface stay sharp.");
        b.function("bool get_canHdr10() property", NX_FN(windowCanHdr10), "Whether the display the window is on is in HDR now (Windows' \"Use HDR\", or a Mac's display that shows more than white): a game offers `hdr10` where it is.");
        b.function("bool get_hdr10() property", NX_FN(windowHdr10), "Whether the screen is sent as HDR10. Off at first: a game that lets the player choose keeps the choice itself.");
        b.function("void set_hdr10(bool) property", NX_FN(windowSetHdr10), "Sends the screen as HDR10, from the next frame, so a space with `Space::hdr` shows what is brighter than white brighter, up to `peakBrightness`; the interface and the rest are as bright as `paperWhite`. With Direct3D 11 and 12 and Vulkan, and Metal on macOS (as its extended range); elsewhere it stays off.");
        b.function("float get_paperWhite() property", NX_FN(windowPaperWhite), "How bright white is shown with `hdr10`, in nits: the system's own for things that aren't HDR at first, or 200.");
        b.function("void set_paperWhite(float) property", NX_FN(windowSetPaperWhite), "Makes white so bright, 80 to 10000 nits, for a player's slider; 0 for the system's again.");
        b.function("float get_peakBrightness() property", NX_FN(windowPeakBrightness), "The brightest anything is shown with `hdr10`, in nits: what the display says it reaches at first, or 1000.");
        b.function("void set_peakBrightness(float) property", NX_FN(windowSetPeakBrightness), "Makes the brightest so bright, 80 to 10000 nits, for a player's slider; 0 for the display's again.");
        b.function("Pointer get_pointer() property", NX_FN(windowPointer), "How the pointer looks.");
        b.function("void set_pointer(Pointer) property", NX_FN(windowSetPointer), "Changes how it looks over the window, until changed again: a hand over a button, a bar over a field.");
        b.function("bool get_focused() property", NX_FN(windowFocused), "Whether it is the window being used: false while the player is in another, which is a time to pause.");
        b.function("uint get_displays() property", NX_FN(windowDisplays), "How many displays there are: 1 on a console. Linux counts all of X's monitors as one.");
        b.function("uint get_display() property", NX_FN(windowDisplay), "Which the window is most on, from 0.");
        b.function("Vec2 displaySize(int display = -1)", NX_FN(windowDisplaySize), "A display's size in pixels, the window's own if -1: for choosing a window's size, or a full screen's. 0, 0 if there is no such display.");
        b.function("float get_dpiScale() property", NX_FN(windowDpiScale), "How many pixels the system draws where a plain display draws one: 1 at 96 dots an inch, 1.5 or 2 on a sharp laptop's or a Retina display. 1 on a console.");
        b.function("bool message(const string &in title, const string &in text)", NX_FN(windowMessage), "The system's own box with a message and OK, waited for. False where there is none: on a console, or Linux with no zenity, kdialog or xmessage.");
        b.function("bool ask(const string &in title, const string &in question)", NX_FN(windowAsk), "The same with Yes and No: true for yes.");
        b.names("");

        b.section("System", "What every machine can say about itself, and do, in the same way.");
        b.names("System");
        b.function("array<string>@ get_arguments() property", NX_FN(systemArguments), "What was given on the command line after \"--\", for the game itself: `nexgen -- level3 easy`.");
        b.function("string chooseFile(const string &in title, const string &in kinds = \"\", bool save = false, const string &in suggested = \"\")", NX_FN(systemChooseFile), "The system's own dialog for a file, waited for; kinds are its endings, as \"png;jpg\". To open, the file is brought in as the player's own and its name given back, as \"own:level.json\", for Assets and the rest to read. To save, its name is given back and writeChosen writes it. Empty if nothing was chosen. On Windows, Linux (with zenity or kdialog) and macOS.");
        b.function("array<string>@ chooseFolder(const string &in title)", NX_FN(systemChooseFolder), "The system's own dialog for a folder, waited for: each file directly in it is brought in as the player's own, as chooseFile brings one, and their names given back, as \"own:level1.json\". None if nothing was chosen. On Windows, Linux (with zenity or kdialog) and macOS.");
        b.function("bool writeChosen(const string &in bytes)", NX_FN(systemWriteChosen), "Writes the whole of the file where the player last chose to save one: there, and nowhere else.");
        b.function("bool notify(const string &in title, const string &in text)", NX_FN(systemNotify), "A notice from the system, outside the window, as when something long has finished. On Linux it needs notify-send. Android 13 and later ask the player the first time: false until they have let it.");
        b.function("bool get_keepAwake() property", NX_FN(systemAwake), "Whether the screen is kept on.");
        b.function("void set_keepAwake(bool) property", NX_FN(systemSetAwake), "Keeps the screen on and the machine awake meanwhile, for a film or a long wait.");
        b.function("Orientation get_orientation() property", NX_FN(systemOrientation), "Which way round the screen is held for the game, on Android: OrientationLandscape until changed.");
        b.function("void set_orientation(Orientation) property", NX_FN(systemSetOrientation), "Turns it so, and keeps it so; elsewhere nothing happens. The window's width and height follow once it has turned.");
        b.function("bool say(const string &in text)", NX_FN(systemSay), "Says words aloud in the system's own voice, over any it was saying. On Linux it needs spd-say or espeak-ng. On Android the voice may take a moment to be ready the first time.");
        b.function("void stopSaying()", NX_FN(systemStopSaying), "Stops it.");
        b.function("string get_clipboard() property", NX_FN(systemClipboard), "The text that was copied. Where the system has no clipboard, as on a console, the game keeps its own.");
        b.function("void set_clipboard(const string &in) property", NX_FN(systemSetClipboard), "Copies text, to paste elsewhere or here. On Linux it needs wl-copy, xclip or xsel.");
        b.function("string get_locale() property", NX_FN(systemLocale), "The language and region it is set to, as \"en-GB\" or \"pt-BR\"; a console says the language only, as \"ja\". \"en\" if it can't be told.");
        b.function("string get_language() property", NX_FN(systemLanguage), "The language alone, as \"en\": for choosing which words to show.");
        b.function("int get_hour() property", NX_FN(systemHour), "The hour where the machine is, as its clock is set, 0 to 23; -1 if it can't be told.");
        b.function("int get_minute() property", NX_FN(systemMinute), "The minute, 0 to 59.");
        b.function("int get_second() property", NX_FN(systemSecond), "The second, 0 to 59.");
        b.function("string clock(bool twelveHour = false)", NX_FN(systemClock), "The time as a clock shows it: \"16:55\", or \"4:55 pm\". Empty if it can't be told.");
        b.function("uint get_processors() property", NX_FN(systemProcessors), "Threads it can run at once: 1 on the original Xbox, 6 on the 360.");
        b.function("bool open(const string &in address)", NX_FN(systemOpen), "A web page, file or folder, in what the system opens it with. False where it can't: the consoles but the Xbox One. In a browser, a new tab, which it may refuse unless the player has just clicked or pressed something.");
        b.function("int get_battery() property", NX_FN(systemBattery), "How full the battery is, 0 to 100, or -1 without one.");
        b.function("bool get_charging() property", NX_FN(systemCharging), "Whether it is plugged in.");
        b.names("");

        b.section("Xbox360", "What only the Xbox 360 has. Elsewhere `available` is false, readings are -1 or empty, and the rest do nothing.");
        b.names("Xbox360");
        b.function("bool get_available() property", NX_FN(x360Available), "Whether this is one.");
        b.function("int get_cpuTemperature() property", NX_FN(x360Cpu), "Degrees Celsius, from the system controller, or -1.");
        b.function("int get_gpuTemperature() property", NX_FN(x360Gpu), "The same, of the graphics.");
        b.function("int get_memoryTemperature() property", NX_FN(x360Memory), "The same, of the memory.");
        b.function("int get_boardTemperature() property", NX_FN(x360Board), "The same, of the board.");
        b.function("Tray get_tray() property", NX_FN(x360Tray), "What the disc tray is doing.");
        b.function("bool openTray()", NX_FN(x360OpenTray), "Opens it.");
        b.function("bool closeTray()", NX_FN(x360CloseTray), "Closes it.");
        b.function("void set_lights(uint) property", NX_FN(x360Lights), "The ring of light round the power button: a bit for each quarter, green in the low four and red in the high, so 0x0F is all green, 0xF0 all red and 0xFF orange. 0 lets the console decide again.");
        b.function("bool launch(const string &in path)", NX_FN(x360Launch), "Runs another title, such as \"game:\\\\Other\\\\default.xex\". False if it isn't there; otherwise this one ends.");
        b.function("void toDashboard()", NX_FN(x360Dashboard), "Leaves for the dashboard.");
        b.function("void restart()", NX_FN(x360Restart), "Restarts the console.");
        b.function("void powerOff()", NX_FN(x360PowerOff), "Turns it off.");
        b.function("bool mount(const string &in name, const string &in device)", NX_FN(x360Mount), "Gives a device a name, so that \"name:\\\\Folder\" is a path: \"hdd\" for \"\\\\Device\\\\Harddisk0\\\\Partition1\", \"usb0\" for \"\\\\Device\\\\Mass0\", \"dvd\" for \"\\\\Device\\\\Cdrom0\". Then Xbox360::open, files and folders reach it.");
        b.function("bool unmount(const string &in name)", NX_FN(x360Unmount), "Takes the name away.");
        b.function("uint driveSize(const string &in name)", NX_FN(x360DriveSize), "Megabytes on a drive by its name, as \"hdd\", or 0 if it isn't there.");
        b.function("uint driveFree(const string &in name)", NX_FN(x360DriveFree), "Megabytes free.");
        b.function("bool get_guideOpen() property", NX_FN(x360Guide), "Whether the system's guide is over the game: pause it meanwhile.");
        b.function("uint get_storageChanges() property", NX_FN(x360StorageChanges), "How many times a memory unit or USB stick has gone in or out since the title started.");
        b.function("uint get_signInChanges() property", NX_FN(x360SignInChanges), "How many times someone has signed in or out.");
        b.function("bool askText(const string &in title, const string &in description, const string &in given = \"\", uint most = 64, bool password = false)", NX_FN(x360AskText), "Shows the system's keyboard, for a name or an address: `asked` says when it is done, and `answer` what was typed. One box at a time.");
        b.function("bool askChoice(const string &in title, const string &in text, const array<string> &in buttons)", NX_FN(x360AskChoice), "Shows the system's message, with up to three buttons: `choice` says which was pressed.");
        b.function("bool askStorage(uint megabytes = 1)", NX_FN(x360AskStorage), "Asks the player where to keep saves, among the devices with so much room: `storage` says which. useStorage moves the saves there.");
        b.function("bool showSignIn(uint panes = 1)", NX_FN(xbox360::showSignIn), "Shows the system's sign-in, for as many players as panes.");
        b.function("int get_asked() property", NX_FN(xbox360::asked), "0 while a box is up, 1 when it was answered, 2 when it was cancelled, -1 if none was asked.");
        b.function("string get_answer() property", NX_FN(xbox360::answerText), "What was typed on the keyboard.");
        b.function("int get_choice() property", NX_FN(xbox360::answerChoice), "Which button was pressed, from 0; -1 if none.");
        b.function("uint get_storage() property", NX_FN(xbox360::answerStorage), "The device chosen, or 0.");
        b.function("bool useStorage(uint device)", NX_FN(x360UseStorage), "Keeps saves on that device from now on: those already there are kept with it. The game asks again each time it starts, as 360 games do.");
        b.function("bool signedIn(uint player)", NX_FN(xbox360::signedIn), "Whether someone is signed in as that player, 0 to 3.");
        b.function("string playerName(uint player)", NX_FN(xbox360::playerName), "Their gamertag, or empty.");
        b.function("string playerId(uint player)", NX_FN(xbox360::playerId), "A number the system knows them by, in hex: to tell their saves apart, kept on the console.");
        b.function("Pixels@ playerPicture(uint player, bool small = false)", NX_FN(x360Picture), "Their gamer picture, 64 a side (32 small), or null.");
        b.function("int padKind(uint pad)", NX_FN(xbox360::padKind), "What a pad is: 1 a controller, 2 a wheel, 3 an arcade stick, 4 a flight stick, 5 a dance pad, 6 a guitar, 8 drums. -1 if none is there.");
        b.function("int padFlags(uint pad)", NX_FN(xbox360::padFlags), "A pad's flags as the system gives them (XINPUT_CAPS_...), raw: 0x1 force feedback, 0x2 wireless, 0x4 a headset port, 0x8 a port for an add-on such as a chatpad, 0x10 no navigation buttons. -1 if none is there.");
        b.function("uint get_keyLocks() property", NX_FN(xbox360::keyLocks), "The lock keys on a chatpad or keyboard, as the last key typed had them: 1 caps lock, 2 num lock.");
        b.function("void set_screenSaver(bool) property", NX_FN(x360ScreenSaver), "The system's screen saver, which dims the picture after a while with nothing pressed: on unless turned off, as for a film or a dance game.");
        b.function("uint get_speakers() property", NX_FN(xbox360::speakerConfig), "How the speakers are set up, as the system has it (XAUDIOSPEAKERCONFIG): the low 16 bits analogue, 1 surround, 2 mono, 3 stereo; the high ones digital, 0x10000 Dolby Digital, 0x20000 WMA Pro. 0 if not known.");
        b.function("int get_cameraState() property", NX_FN(xbox360::cameraState), "The Xbox Live Vision camera: -1 if its library won't start (and elsewhere), 0 not there, 1 plugged in, 2 ready, 3 failed, 4 on a port too slow for it.");
        b.function("bool startCamera(uint width = 320, uint height = 240, uint rate = 0)", NX_FN(xbox360::startCamera), "Starts it sending frames, at 160x120, 176x144, 320x240, 352x288 or 640x480, so many a second (5 to 60, or 0 as fast as it can).");
        b.function("void stopCamera()", NX_FN(xbox360::stopCamera), "Stops it.");
        b.function("Pixels@ cameraFrame()", NX_FN(x360CameraFrame), "The newest frame since this was last asked, or null if none has come: ask each update.");
        b.function("Pixels@ cameraSnapshot(uint width = 640, uint height = 480)", NX_FN(x360CameraSnapshot), "One still, up to 1280x960, waited for (up to five seconds). Null if it couldn't be taken.");
        b.function("int cameraSetting(uint id)", NX_FN(x360CameraSetting), "One of its settings by the SDK's id (XCAMCONFIGID_...: 102 brightness, 103 contrast, 104 gain, 107 saturation, 110 white balance...), raw. -1 if it can't be read.");
        b.function("bool setCameraSetting(uint id, int value)", NX_FN(xbox360::setCameraSetting), "Sets one, raw.");
        b.function("bool cameraView(uint zoom, int x = 0, int y = 0)", NX_FN(xbox360::cameraView), "Zooms in 1, 2 or 4 times, looking so far from the middle (up to 480 across and 360 down at 4 times).");
        b.function("bool get_playerMusic() property", NX_FN(xbox360::playerMusic), "Whether the player's own music is playing, from the guide: the game's own music would go under it.");
        b.function("string smc(const array<uint> &in request)", NX_FN(x360Smc), "Sixteen bytes to the system controller, and the sixteen it answers. Nothing is checked.");
        b.function("string profileSetting(uint player, uint id, uint &out kind)", NX_FN(x360Profile), "A player's profile setting by the SDK's own id (XPROFILE_...), raw: its bytes, numbers low byte first and text as UTF-8, and its kind: 1 a 32-bit number, 2 a 64-bit one, 3 a double, 4 text, 5 a float, 6 bytes. Empty if there is none.");
        b.function("bool setProfileSetting(uint player, uint id, const string &in bytes, uint kind = 6)", NX_FN(x360SetProfile), "Writes one, as it is given: the system lets a title write only its own (XPROFILE_TITLE_SPECIFIC1 to 3), about 1 KB each, which go with the profile.");
        b.function("string compress(const string &in bytes)", NX_FN(x360Compress), "Squeezed with LZX, as the system's own packages are. Empty if it couldn't be.");
        b.function("string decompress(const string &in bytes, uint size)", NX_FN(x360Decompress), "Back again, to so many bytes as it was.");
        b.function("bool startKinect()", NX_FN(xbox360::startKinect), "Starts the Kinect looking for bodies. False if there is none.");
        b.function("void stopKinect()", NX_FN(xbox360::stopKinect), "Stops it.");
        b.function("uint readKinect()", NX_FN(x360ReadKinect), "What it sees now, each update: a bit for each of six bodies it is following.");
        b.function("array<Vec3>@ joints(uint body)", NX_FN(x360Joints), "A body's twenty joints, as readKinect last saw them, in metres from the sensor, in the SDK's order (NUI_SKELETON_POSITION_...). Empty if it isn't followed.");
        b.function("array<uint>@ jointsSure(uint body)", NX_FN(x360JointsSure), "How sure it is of each: 0 not at all, 1 guessed, 2 seen.");
        b.function("bool showAvatar(uint player, float x, float y, float width, float height, uint view = 0)", NX_FN(x360ShowAvatar), "A signed-in player's avatar, drawn by the system's own renderer over the whole picture this frame, in a rectangle of the screen in pixels: its whole body (0), head (1), or head and shoulders (2). Asked for each frame it is to be seen. False until it has come: it is fetched the first time.");
        b.function("bool animateAvatar(uint player, uint stock)", NX_FN(xbox360::animateAvatar), "One of the system's own animations, over and over: 0 to 7 ways of standing, 8 waving, 9 clapping, 10 celebrating.");
        b.function("bool startVoice()", NX_FN(xbox360::startVoice), "Starts chat voice, the system's own, through headsets, for the players signed in.");
        b.function("void stopVoice()", NX_FN(xbox360::stopVoice), "Stops it.");
        b.function("bool headset(uint player)", NX_FN(xbox360::headset), "Whether a player has a headset in.");
        b.function("bool talking(uint player)", NX_FN(xbox360::talking), "Whether a player is talking into it now.");
        b.function("string voiceData(uint player)", NX_FN(xbox360::voiceData), "What a player has said since this was last asked, squeezed, as packets to send to the other consoles, with their XUID. Empty if nothing.");
        b.function("bool hearVoice(uint64 xuid, const string &in data)", NX_FN(x360HearVoice), "What another console's player said, as their voiceData came: heard through the headsets here. Someone new is listened to from then on.");
        b.function("bool remoteTalking(uint64 xuid)", NX_FN(xbox360::remoteTalking), "Whether that player is heard talking now.");
        b.function("uint64 xuid(uint player)", NX_FN(xbox360::playerXuid), "A signed-in player's XUID: how another console knows whose voice it hears. 0 if nobody is.");
        b.names("");

        b.section("XboxOne", "What only an Xbox One or Series has, running the engine as an app. Elsewhere `available` is false and readings are empty.");
        b.names("XboxOne");
        b.function("bool get_available() property", NX_FN(oneAvailable), "Whether this is one.");
        b.function("string get_model() property", NX_FN(oneModel), "Which: Xbox One, One S, One X, Series S or Series X.");
        b.function("string get_system() property", NX_FN(oneSystem), "Its system's version.");
        b.function("uint get_memoryLimit() property", NX_FN(oneMemory), "Megabytes the app may use, which a game is given more of than an app.");
        b.function("bool open(const string &in address)", NX_FN(oneOpen), "Opens a web page, a page of the Store (`ms-windows-store://pdp/?productid=...`) or a setting (`ms-settings:`).");
        b.names("");

        b.section("Windows", "What only Windows on a desktop has. Elsewhere `available` is false, readings are -1 or empty, and the rest do nothing.");
        b.names("Windows");
        b.function("bool get_available() property", NX_FN(winAvailable), "Whether this is it.");
        b.function("string get_version() property", NX_FN(winVersion), "Such as \"Windows 11 (build 26100)\".");
        b.function("string get_computer() property", NX_FN(winComputer), "The computer's name.");
        b.function("string get_user() property", NX_FN(winUser), "Who is signed in.");
        b.function("bool open(const string &in what)", NX_FN(winOpen), "A file, folder or web address, in what Windows opens it with.");
        b.function("bool reveal(const string &in path)", NX_FN(winReveal), "A file, selected in Explorer.");
        b.function("bool run(const string &in program, const string &in arguments = \"\")", NX_FN(winRun), "Starts another program.");
        b.function("int get_battery() property", NX_FN(winBattery), "How full the battery is, 0 to 100, or -1 without one.");
        b.function("bool get_charging() property", NX_FN(winCharging), "Whether it is plugged in.");
        b.function("bool get_darkMode() property", NX_FN(winDark), "Whether apps are set to look dark.");
        b.function("string get_clipboard() property", NX_FN(winClipboard), "The text that was copied.");
        b.function("void set_clipboard(const string &in) property", NX_FN(winSetClipboard), "Copies text, to paste elsewhere.");
        b.names("");

        b.enumType("TitleLook", "Whether the window's frame is light or dark, on Windows.");
        b.enumValue("TitleSystem", static_cast<int>(TitleLook::System), "As the system's apps are set to look, and changing when they do. As it starts.");
        b.enumValue("TitleLight", static_cast<int>(TitleLook::Light), "Light.");
        b.enumValue("TitleDark", static_cast<int>(TitleLook::Dark), "Dark.");
        b.enumType("Corners", "How the window's corners are drawn, on Windows 11.");
        b.enumValue("CornersSystem", static_cast<int>(TitleBar::Corners::System), "As Windows draws them: round. As it starts.");
        b.enumValue("CornersSquare", static_cast<int>(TitleBar::Corners::Square), "Square.");
        b.enumValue("CornersRound", static_cast<int>(TitleBar::Corners::Round), "Round.");
        b.enumValue("CornersSmall", static_cast<int>(TitleBar::Corners::SmallRound), "A little round.");
        b.enumType("Backdrop", "What shows through the window's frame, on Windows 11.");
        b.enumValue("BackdropSystem", static_cast<int>(TitleBar::Backdrop::System), "As Windows chooses. As it starts.");
        b.enumValue("BackdropNone", static_cast<int>(TitleBar::Backdrop::None), "Plain.");
        b.enumValue("BackdropMica", static_cast<int>(TitleBar::Backdrop::Mica), "Mica: the desktop behind it, blurred far into a tint, as Windows' own apps have.");
        b.enumValue("BackdropAcrylic", static_cast<int>(TitleBar::Backdrop::Acrylic), "Acrylic: what is behind it, frosted.");
        b.enumValue("BackdropTabbed", static_cast<int>(TitleBar::Backdrop::Tabbed), "Mica, more strongly tinted, as behind tabs.");
        b.names("Windows");
        b.function("bool get_titleColors() property", NX_FN(titleColors), "Whether the frame's colours, border and corners can be changed: on Windows 11. Elsewhere setting them does nothing.");
        b.function("bool get_backdrops() property", NX_FN(backdrops), "Whether a backdrop can be chosen: on Windows 11 from its 2022 update on.");
        b.function("TitleLook get_titleLook() property", NX_FN(titleLook), "Whether the window's frame is light or dark.");
        b.function("void set_titleLook(TitleLook) property", NX_FN(setTitleLook), "Changes it: on Windows 10 too.");
        b.function("Color get_titleColor() property", NX_FN(titleColor), "The colour of the title bar; see-through where it is the system's.");
        b.function("void set_titleColor(const Color &in) property", NX_FN(setTitleColor), "Colours the title bar, on Windows 11, to suit the game. Anything see-through puts back the system's.");
        b.function("Color get_titleTextColor() property", NX_FN(titleTextColor), "The colour of the title's words.");
        b.function("void set_titleTextColor(const Color &in) property", NX_FN(setTitleTextColor), "Colours them, on Windows 11.");
        b.function("Color get_borderColor() property", NX_FN(borderColor), "The colour of the line round the window.");
        b.function("void set_borderColor(const Color &in) property", NX_FN(setBorderColor), "Colours it, on Windows 11.");
        b.function("bool get_noBorder() property", NX_FN(noBorder), "Whether the line round the window is left out.");
        b.function("void set_noBorder(bool) property", NX_FN(setNoBorder), "Leaves it out, on Windows 11, or puts back the system's.");
        b.function("Corners get_corners() property", NX_FN(corners), "How the window's corners are drawn.");
        b.function("void set_corners(Corners) property", NX_FN(setCorners), "Changes them, on Windows 11.");
        b.function("Backdrop get_backdrop() property", NX_FN(backdrop), "What shows through the frame.");
        b.function("void set_backdrop(Backdrop) property", NX_FN(setBackdrop), "Changes it, on Windows 11 from its 2022 update on: it shows in the title bar, the game covering the rest.");
        b.names("");

        b.section("Mac", "What only macOS has. Elsewhere `available` is false, readings are -1 or empty, and the rest do nothing.");
        b.names("Mac");
        b.function("bool get_available() property", NX_FN(macAvailable), "Whether this is one.");
        b.function("string get_version() property", NX_FN(macVersion), "Such as \"macOS Version 15.1 (Build 24B83)\".");
        b.function("string get_computer() property", NX_FN(macComputer), "The computer's name.");
        b.function("string get_user() property", NX_FN(macUser), "Who is signed in.");
        b.function("bool open(const string &in what)", NX_FN(macOpen), "A file, folder or web address, in what the Mac opens it with.");
        b.function("bool reveal(const string &in path)", NX_FN(macReveal), "A file, selected in the Finder.");
        b.function("bool run(const string &in application, const string &in arguments = \"\")", NX_FN(macRun), "Starts an application, by its name (\"Safari\") or its path.");
        b.function("int get_battery() property", NX_FN(macBattery), "How full the battery is, 0 to 100, or -1 without one.");
        b.function("bool get_charging() property", NX_FN(macCharging), "Whether it is plugged in.");
        b.function("bool get_darkMode() property", NX_FN(macDark), "Whether it is set to look dark.");
        b.function("string get_clipboard() property", NX_FN(macClipboard), "The text that was copied.");
        b.function("void set_clipboard(const string &in) property", NX_FN(macSetClipboard), "Copies text, to paste elsewhere.");
        b.names("");

        b.section("Linux", "What only Linux has. Elsewhere `available` is false, readings are -1 or empty, and the rest do nothing.");
        b.names("Linux");
        b.function("bool get_available() property", NX_FN(linuxAvailable), "Whether this is it.");
        b.function("string get_distribution() property", NX_FN(linuxDistribution), "Such as \"Ubuntu 24.04.1 LTS\".");
        b.function("string get_kernel() property", NX_FN(linuxKernel), "Such as \"Linux 6.8.0\".");
        b.function("string get_desktop() property", NX_FN(linuxDesktop), "Such as \"GNOME\" or \"KDE\", or empty.");
        b.function("string get_computer() property", NX_FN(linuxComputer), "The computer's name.");
        b.function("string get_user() property", NX_FN(linuxUser), "Who is signed in.");
        b.function("bool open(const string &in what)", NX_FN(linuxOpen), "A file, folder or web address, with xdg-open.");
        b.function("bool run(const string &in program, const string &in arguments = \"\")", NX_FN(linuxRun), "Starts another program; arguments are separated by spaces.");
        b.function("int get_battery() property", NX_FN(linuxBattery), "How full the battery is, 0 to 100, or -1 without one.");
        b.function("bool get_charging() property", NX_FN(linuxCharging), "Whether it is plugged in.");
        b.names("");
    }
}
