#include "assets/assets.h"
#include "base/thread.h"
#include "base/endian.h"
#include "base/json_tree.h"
#include "base/version.h"
#include "base/log.h"
#include "bindings/bindings.h"
#include "audio/audio.h"
#include "canvas/canvas.h"
#include "net/net.h"
#include "net/secure.h"
#include "gpu/gpu.h"
#include "input/input.h"
#include "input/pad_mapping.h"
#include "platform/platform.h"
#include "screens/screens.h"
#include "script/debugger.h"
#include "video/video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The showcase: a main screen that opens the others.
//
//   --screen ID     start with a screen open
//   --frames N      stop after N frames of a fixed 60th of a second, so runs can be repeated
//   --capture FILE  save the last frame as a BMP
//   --tour N        open every screen N times over, unattended, then stop
//   --bench         with --frames: don't wait for the display, and say how long frames took
//   --demo SECONDS  show every screen, or the one given, for a while, playing it, then stop
//   --record FILE --record-sound FILE   with --demo: write each frame (RGBA), and the sound (16-bit, stereo, 48 kHz)
//   --docs FILE     write the script reference and stop
//   --budget MB     how much images and fonts may take
//   --dev           reload scripts and images when their files change
//   --debug [PORT]  let a script debugger on this machine connect (port 4711 unless given); --debug-wait waits for
//                   it first, and --debug-remote lets one on another machine connect
//   --saves FOLDER  keep saves there, and keep them with --demo too
//   --size W H      window size
//   --reset         the engine's settings back to how they start: the GPU, window, volume, bindings and the rest
//   --gpu NAME      draw with that GPU (d3d11, vulkan, opengl): the best there is, or the one chosen with App::gpu,
//                   otherwise
//   --hidden (and silent), --null, --menu (open the engine's menu for a capture)
//   --clean         with --demo: no captions over the demos, for footage
//   --meeting PORT  be a meeting place for rooms on the internet, with no window, until stopped
namespace
{
    using namespace nx;

    constexpr float kStep = 1.0f / 60.0f;

    // The touch pad's two fonts, kept from frame to frame: each holds a reference, given back when the pad's size
    // changes and when the program ends.
    struct TouchPadFont
    {
        Asset* asset = nullptr;
        u32 size = 0;
    };
    TouchPadFont g_touchPadFonts[2];

    const Asset* touchPadFont(Assets& assets, u32 which, u32 size)
    {
        TouchPadFont& f = g_touchPadFonts[which];
        if (f.asset == nullptr || f.size != size)
        {
            Asset* asset = assets.font("engine/freesans.sfn", size);
            if (f.asset)
            {
                assets.release(f.asset);
            }
            f.asset = asset;
            f.size = size;
        }
        return f.asset;
    }

    void forgetTouchPadFonts(Assets& assets)
    {
        for (TouchPadFont& f : g_touchPadFonts)
        {
            if (f.asset)
            {
                assets.release(f.asset);
            }
            f = TouchPadFont();
        }
    }

    // The pad on a touch screen, over everything the game draws: faint, and brighter where it is held. A, B, X and Y in
    // their usual colours.
    void drawTouchPad(Canvas& canvas, Assets& assets, const TouchPad& pad, float width, float height)
    {
        canvas.design(width, height);
        canvas.push();
        canvas.setAlpha(canvas.alpha() * pad.opacity());
        const float u = pad.unit(), line = 0.006f * u;
        const Asset* font = touchPadFont(assets, 0, static_cast<u32>(0.04f * u));
        const Asset* small = touchPadFont(assets, 1, static_cast<u32>(0.026f * u));
        const gpu::Color edge = { 1, 1, 1, 0.4f }, fill = { 1, 1, 1, 0.1f }, held = { 1, 1, 1, 0.35f };
        for (u32 i = 0; i < pad.count(); i++)
        {
            const TouchPad::Control& c = pad.controls()[i];
            if (c.kind == TouchPad::Kind::Stick)
            {
                canvas.circle(c.x, c.y, c.radius, fill);
                canvas.ring(c.x, c.y, c.radius, line, edge);
                canvas.circle(c.x + c.knobX * c.radius * 0.55f, c.y + c.knobY * c.radius * 0.55f, c.radius * 0.45f, c.held ? held : edge);
                continue;
            }
            if (c.kind == TouchPad::Kind::Menu)
            {
                // Three lines: the engine's menu.
                canvas.circle(c.x, c.y, c.radius, c.held ? held : gpu::Color{ 0, 0, 0, 0.35f });
                canvas.ring(c.x, c.y, c.radius, line, edge);
                const float w = c.radius * 0.95f, t = c.radius * 0.13f;
                for (int k = -1; k <= 1; k++)
                {
                    canvas.rect(c.x - w * 0.5f, c.y + static_cast<float>(k) * c.radius * 0.32f - t * 0.5f, w, t, { 1, 1, 1, 0.85f });
                }
                continue;
            }
            if (c.kind == TouchPad::Kind::Dpad)
            {
                canvas.circle(c.x, c.y, c.radius, fill);
                canvas.ring(c.x, c.y, c.radius, line, edge);
                // An arrow each way, lit while that way is held.
                const float dirs[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };
                for (const float (&d)[2] : dirs)
                {
                    const bool on = (d[0] != 0 && d[0] == c.knobX) || (d[1] != 0 && d[1] == c.knobY);
                    const gpu::Color color = on ? gpu::Color{ 1, 1, 1, 0.85f } : edge;
                    const float tipX = c.x + d[0] * c.radius * 0.8f, tipY = c.y + d[1] * c.radius * 0.8f;
                    const float baseX = c.x + d[0] * c.radius * 0.45f, baseY = c.y + d[1] * c.radius * 0.45f, w = c.radius * 0.28f;
                    canvas.triangle({ tipX, tipY }, { baseX - d[1] * w, baseY + d[0] * w }, { baseX + d[1] * w, baseY - d[0] * w }, color, color, color);
                }
                continue;
            }
            gpu::Color tint = { 1, 1, 1, 1 };
            switch (c.button)
            {
            case Button::A: tint = { 0.35f, 0.85f, 0.35f, 1 }; break;
            case Button::B: tint = { 0.95f, 0.35f, 0.3f, 1 }; break;
            case Button::X: tint = { 0.3f, 0.55f, 1, 1 }; break;
            case Button::Y: tint = { 1, 0.85f, 0.25f, 1 }; break;
            default: break;
            }
            canvas.circle(c.x, c.y, c.radius, { tint.r, tint.g, tint.b, c.held ? 0.55f : 0.14f });
            canvas.ring(c.x, c.y, c.radius, line, { tint.r, tint.g, tint.b, 0.6f });
            const char* label = touchPadLabel(c.button);
            const Asset* f = label[1] && label[2] ? small : font;
            if (f && f->ready)
            {
                // From the top of the line, which has room above the capitals: these put them in the middle.
                const float size = label[1] && label[2] ? 0.026f * u : 0.04f * u;
                canvas.text(*f, label, c.x, c.y - size * 0.41f, { 1, 1, 1, c.held ? 1.0f : 0.7f }, Align::Center);
            }
        }
        canvas.pop();
    }

    struct Options
    {
        const char* screen = nullptr;
        const char* gpu = nullptr;     // --gpu: which GPU to draw with
        bool reset = false;            // --reset: the engine's settings back to how they start
        const char* capture = nullptr;
        const char* docs = nullptr;
        const char* saves = nullptr;
        const char* record = nullptr;
        const char* recordSound = "";
        int meeting = 0;
        int frames = 0;
        int tour = 0;
        float demo = 0;
        bool bench = false;
        size_t budget = 0;
        u32 width = 1280, height = 720;
        bool sized = false;        // the size was given: not the one the window was left at
        bool hidden = false;
        bool clean = false;        // demos without their captions, for footage
        bool null = false;
        bool menu = false;
        bool dev = false;
        int debug = 0;             // the port a script debugger connects to, if one may
        bool debugWait = false;
        bool debugRemote = false;
    };

    // A 32-bit BMP, stored top row first.
    bool writeBmp(const char* path, const u8* pixels, u32 width, u32 height)
    {
        u8 header[54] = { 'B', 'M' };
        const u32 bytes = width * height * 4;
        writeU32(header + 2, static_cast<u32>(sizeof(header)) + bytes);
        writeU32(header + 10, sizeof(header));
        writeU32(header + 14, 40);
        writeU32(header + 18, width);
        writeU32(header + 22, 0u - height);
        writeU16(header + 26, 1);
        writeU16(header + 28, 32);
        writeU32(header + 34, bytes);
        FILE* file = fopen(path, "wb");
        if (file == nullptr)
        {
            return false;
        }
        bool ok = fwrite(header, sizeof(header), 1, file) == 1;
        for (u32 i = 0; ok && i < width * height; i++)
        {
            const u8* p = pixels + static_cast<size_t>(i) * 4;
            const u8 bgra[4] = { p[2], p[1], p[0], p[3] };
            ok = fwrite(bgra, 4, 1, file) == 1;
        }
        fclose(file);
        return ok;
    }

    bool saveCapture(gpu::Device& device, const char* path)
    {
        u32 w, h;
        device.size(w, h);
        const size_t bytes = static_cast<size_t>(w) * h * 4;
        u8* pixels = static_cast<u8*>(memAlloc(bytes, MemTag::General));
        const bool ok = pixels && device.capture(pixels, bytes) && writeBmp(path, pixels, w, h);
        memFree(pixels);
        return ok;
    }

    // Every frame and all that is heard, whatever the machine can keep up with showing.
    class Recording
    {
    public:
        bool open(const char* path, const char* sound, gpu::Device& device)
        {
            device.size(m_width, m_height);
            m_pixels = static_cast<u8*>(memAlloc(bytes(), MemTag::General));
            m_video = fopen(path, "wb");
            m_sound = fopen(sound, "wb");
            return m_pixels && m_video && m_sound;
        }

        ~Recording()
        {
            for (FILE* file : { m_video, m_sound })
            {
                if (file)
                {
                    fclose(file);
                }
            }
            memFree(m_pixels);
        }

        bool frame(gpu::Device& device, Audio& audio)
        {
            constexpr u32 heard = kMixRate / 60;
            i16 sound[heard * 2];
            audio.mix(sound, heard);
            return device.capture(m_pixels, bytes()) && fwrite(m_pixels, 1, bytes(), m_video) == bytes() && fwrite(sound, 1, sizeof(sound), m_sound) == sizeof(sound);
        }

    private:
        size_t bytes() const { return static_cast<size_t>(m_width) * m_height * 4; }

        u32 m_width = 0, m_height = 0;
        u8* m_pixels = nullptr;
        FILE* m_video = nullptr;
        FILE* m_sound = nullptr;
    };

    bool writeText(const char* path, const std::string& text)
    {
        FILE* file = fopen(path, "wb");
        const bool ok = file && fwrite(text.data(), 1, text.size(), file) == text.size();
        if (file)
        {
            fclose(file);
        }
        return ok;
    }

    // Shows every screen to someone, pressing what its screen.json says over and over: "right:0.5" holds
    // right for half a second, "accept" presses it, "right+fire:1" holds both and "wait:1" does nothing.
    class Demo
    {
    public:
        // Only one screen, if it is named.
        Demo(float seconds, const char* only) : m_seconds(seconds), m_only(only) {}

        // True once finished.
        bool step(Services& s, float dt)
        {
            Screens& screens = *s.screens;
            m_steps++;
            if (screens.loading())
            {
                s.time = screens.depth() > 1 && m_clock > 0 ? m_clock : s.time;
                return false;
            }
            m_left -= dt;
            if (screens.depth() > 1 && m_left <= 0)
            {
                screens.home();
                m_left = kAtHome;
                // Along to the next tile, over any that are skipped.
                m_moves = skip(screens, m_next) - m_next + 1;
                return false;
            }
            if (screens.depth() > 1)
            {
                play(s, dt);
                return false;
            }
            if (m_left > 0)
            {
                // On and off, as each press counts once.
                m_beat++;
                if (m_moves && m_beat % 8 == 0)
                {
                    m_moves--;
                    s.input->simulate(Action::Right);
                }
                return false;
            }
            m_next = skip(screens, m_next);
            while (m_only && m_next < screens.count() && strcmp(screens.info(m_next)->id, m_only) != 0)
            {
                m_next++;
            }
            if (m_next >= screens.count())
            {
                return true;
            }
            const ScreenInfo& info = *screens.info(m_next++);
            NX_INFO("demo: %s frame %u", info.id, static_cast<unsigned>(m_steps));
            snprintf(m_script, sizeof(m_script), "%s", info.demo);
            m_at = m_script;
            m_hold = kBeforePlaying;
            m_pressed = 0;
            m_length = info.seconds > m_seconds ? info.seconds : m_seconds;
            m_left = m_length;
            // Each begins alike, on every machine and however long the others took to load. The time never goes back.
            s.random = 2463534242u;
            m_clock = m_next * 60.0 > s.time ? m_next * 60.0 : s.time;
            s.time = m_clock;
            screens.push(info.id);
            return false;
        }

        // The screen's name, for its first few seconds.
        void caption(Services& s)
        {
            if (s.screens->depth() < 2 || s.screens->loading())
            {
                return;
            }
            const float shown = m_length - m_left;
            const float alpha = shown < 0.4f ? shown / 0.4f : shown > 2.6f ? (3.2f - shown) / 0.6f : 1;
            const ScreenInfo* info = m_next ? s.screens->info(m_next - 1) : nullptr;
            if (alpha <= 0 || info == nullptr)
            {
                return;
            }
            if (m_title == nullptr)
            {
                m_title = s.assets->font("engine/freesans.sfn", 44);
                m_text = s.assets->font("engine/freesans.sfn", 24);
            }
            Canvas& c = *s.canvas;
            c.designHeight(720);
            c.setAlpha(alpha);
            c.gradient(0, 520, c.width(), 200, { 0, 0, 0, 0 }, { 0, 0, 0, 0.85f });
            c.rect(48, 610, 6, 78, { 0.27f, 0.55f, 0.96f, 1 });
            c.text(*m_title, info->title, 72, 602, { 1, 1, 1, 1 });
            c.text(*m_text, info->description, 74, 658, { 0.8f, 0.85f, 0.95f, 1 });
            c.setAlpha(1);
        }

        void finish(Services& s)
        {
            if (m_title)
            {
                s.assets->release(m_title);
                s.assets->release(m_text);
                m_title = m_text = nullptr;
            }
        }

    private:
        static constexpr float kAtHome = 0.8f;
        static constexpr float kBeforePlaying = 0.8f;

        // Broken on purpose, or nothing to look at.
        static u32 skip(const Screens& screens, u32 next)
        {
            while (next < screens.count() && (strcmp(screens.info(next)->id, "main") == 0 || strcmp(screens.info(next)->id, "faulty") == 0))
            {
                next++;
            }
            return next;
        }

        void play(Services& s, float dt)
        {
            if (m_script[0] == 0)
            {
                return;
            }
            m_hold -= dt;
            if (m_hold <= 0)
            {
                next();
            }
            for (u32 i = 0; i < static_cast<u32>(Action::Count); i++)
            {
                if (m_pressed & (1u << i))
                {
                    s.input->simulate(static_cast<Action>(i));
                }
            }
        }

        void next()
        {
            m_at = *m_at ? m_at : m_script;
            char word[64];
            size_t length = 0;
            while (*m_at == ' ')
            {
                m_at++;
            }
            while (*m_at && *m_at != ' ')
            {
                if (length + 1 < sizeof(word))
                {
                    word[length++] = *m_at;
                }
                m_at++;
            }
            word[length] = 0;
            m_pressed = 0;
            m_hold = 1.5f / 60;
            char* seconds = strchr(word, ':');
            if (seconds)
            {
                *seconds = 0;
                m_hold = static_cast<float>(atof(seconds + 1));
            }
            for (char* name = word; name;)
            {
                char* plus = strchr(name, '+');
                if (plus)
                {
                    *plus = 0;
                }
                Action action;
                if (Input::parse(name, action) && action != Action::Menu)
                {
                    m_pressed |= 1u << static_cast<u32>(action);
                }
                name = plus ? plus + 1 : nullptr;
            }
        }

        float m_seconds;
        const char* m_only;
        float m_left = kAtHome;
        u32 m_next = 0;
        char m_script[Screens::kMostDemo] = {};
        float m_length = 0;
        const char* m_at = m_script;
        float m_hold = 0;
        u32 m_pressed = 0;
        u32 m_moves = 0, m_beat = 0, m_steps = 0;
        double m_clock = 0;
        Asset* m_title = nullptr;
        Asset* m_text = nullptr;
    };

    // Opens every screen in turn, a few times over, and watches what is left behind.
    class Tour
    {
    public:
        explicit Tour(int rounds) : m_rounds(rounds) {}

        // True once finished.
        bool step(Services& s, bool& ok)
        {
            if (m_wait > 0)
            {
                m_wait--;
                return false;
            }
            Screens& screens = *s.screens;
            if (screens.loading())
            {
                return false;
            }
            if (screens.depth() > 1)
            {
                if (screens.failed())
                {
                    NX_ERROR("tour: %s failed: %s", screens.current(), screens.error());
                    ok = false;
                }
                NX_INFO("tour: %-12s %5.1f fps, %3u draws, %2u voices, script %u KB, assets %u KB, free %u KB", screens.current(), static_cast<double>(s.fps), static_cast<unsigned>(s.draws),
                    static_cast<unsigned>(s.audio->voicesInUse()), static_cast<unsigned>(memStats(MemTag::Script).bytes / 1024), static_cast<unsigned>((s.assets->stats().inUseBytes + s.assets->stats().warmBytes) / 1024),
                    static_cast<unsigned>(s.platform->freeMemory() / 1024));
                // The way back has to work from anywhere: through the engine's menu, as a player would.
                screens.home();
                m_wait = 3;
                return false;
            }
            while (m_next < screens.count() && strcmp(screens.info(m_next)->id, screens.current()) == 0)
            {
                m_next++;
            }
            if (m_next < screens.count())
            {
                screens.push(screens.info(m_next++)->id);
                m_wait = m_round == 0 ? 90 : 5;
                return false;
            }
            m_next = 0;
            m_round++;
            const size_t script = memStats(MemTag::Script).bytes;
            const u32 loads = s.assets->stats().loads;
            NX_INFO("tour: round %d done, script %u bytes, %u files read, %u hits, %u evictions", m_round, static_cast<unsigned>(script), static_cast<unsigned>(loads),
                static_cast<unsigned>(s.assets->stats().hits), static_cast<unsigned>(s.assets->stats().evictions));
            if (m_round == 2)
            {
                m_script = script;
            }
            if (m_round > 1 && loads != m_loads && s.assets->stats().evictions == 0 && s.assets->stats().trims == m_trimsBefore)
            {
                NX_ERROR("tour: screens read files again although nothing was evicted");
                ok = false;
            }
            if (m_round == 1)
            {
                // Saving, which screens may not do on an unattended run.
                FileData back;
                static const char text[] = "{ \"self\": \"test\" }";
                if (!s.platform->writeSave("selftest", text, sizeof(text) - 1) || !s.platform->loadSave("selftest", back) || back.size != sizeof(text) - 1 || memcmp(back.data, text, back.size) != 0)
                {
                    NX_ERROR("tour: a save did not come back");
                    ok = false;
                }
                s.platform->removeSave("selftest");
                FileData gone;
                if (s.platform->loadSave("selftest", gone))
                {
                    NX_ERROR("tour: a save did not go");
                    ok = false;
                }
            }
            // What a screen unloads on purpose in one round is read again in the next.
            m_trimsBefore = m_trims;
            m_trims = s.assets->stats().trims;
            m_loads = loads;
            if (m_round >= m_rounds)
            {
                // AngelScript keeps half a kilobyte for each array initialiser of a type that has gone, until it
                // ends or another lands on the same address. With a sanitizer, which never reuses one, that is all of them.
                if (m_round > 2 && script > m_script + 128 * 1024)
                {
                    NX_ERROR("tour: script memory grew from %u to %u", static_cast<unsigned>(m_script), static_cast<unsigned>(script));
                    ok = false;
                }
                return true;
            }
            return false;
        }

    private:
        int m_rounds;
        int m_round = 0;
        int m_wait = 60;
        u32 m_next = 0;
        u32 m_loads = 0;
        u32 m_trims = 0, m_trimsBefore = 0;
        size_t m_script = 0;
    };

    // A meeting place: no window, no screens, only the network, until it is stopped (or for --frames 60ths).
    bool meet(Platform& platform, const Options& options)
    {
        MeetingPlace place;
        if (options.meeting <= 0 || options.meeting > 65535 || !place.open(static_cast<u16>(options.meeting), false))
        {
            NX_ERROR("meeting: can't listen on port %d", options.meeting);
            return false;
        }
        NX_INFO("meeting: listening on port %u", place.port());
        double said = platform.seconds();
        for (int frame = 0; options.frames == 0 || frame < options.frames; frame++)
        {
            const double now = platform.seconds();
            place.update(now);
            if (now - said > 60)
            {
                said = now;
                NX_INFO("meeting: %u rooms, %u pairs, %llu bytes passed on", place.rooms(), place.pairs(), static_cast<unsigned long long>(place.passedOn()));
            }
            platform.sleep(0.002);
        }
        return true;
    }

    // Which game the media is: game.json beside its folders names it, its folder of screens (which its saves are
    // kept by too) and the screen it opens on. Without one, the showcase.
    struct Game
    {
        char title[64] = "Nexgen Redux";
        char folder[64] = "showcase";
        char home[64] = "main";
    };

    Game readGame(Platform& platform)
    {
        Game game;
        FileData file;
        // Looked for first, so that its being absent, as for the showcase, says nothing.
        bool there = false;
        platform.list("", false, [](const char* name, void* user) { *static_cast<bool*>(user) = *static_cast<bool*>(user) || strcmp(name, "game.json") == 0; }, &there);
        if (!there || !platform.readFile("game.json", file, MemTag::General))
        {
            return game;
        }
        // What was read whole is kept even if the file goes wrong further on.
        JsonTree tree;
        tree.parse(reinterpret_cast<const char*>(file.data), file.size);
        const JsonTree::Value top = tree.root();
        if (top["title"].isString())
        {
            snprintf(game.title, sizeof(game.title), "%s", top["title"].text());
        }
        // A folder's name alone: nothing above the media, nor in another folder.
        const auto plain = [](const char* name) { return name[0] && name[0] != '.' && !strpbrk(name, "/\\:"); };
        const char* folder = top["folder"].text();
        if (plain(folder) && strlen(folder) < sizeof(game.folder))
        {
            snprintf(game.folder, sizeof(game.folder), "%s", folder);
        }
        const char* home = top["home"].text();
        if (plain(home) && strlen(home) < sizeof(game.home))
        {
            snprintf(game.home, sizeof(game.home), "%s", home);
        }
        NX_INFO("%s, in %s", game.title, game.folder);
        return game;
    }

    // Gamepads the engine doesn't know, from SDL's gamecontrollerdb.txt: the engine's own folder's, then the game's
    // shared folder's, which wins. Looked for first, so that none says nothing.
    void readPadMappings(Platform& platform, const char* folder)
    {
        char shared[96];
        snprintf(shared, sizeof(shared), "%s/shared", folder);
        for (const char* where : { "engine", static_cast<const char*>(shared) })
        {
            bool there = false;
            platform.list(where, false, [](const char* name, void* user) { *static_cast<bool*>(user) = *static_cast<bool*>(user) || strcmp(name, "gamecontrollerdb.txt") == 0; }, &there);
            char path[128];
            snprintf(path, sizeof(path), "%s/gamecontrollerdb.txt", where);
            FileData file;
            if (there && platform.readFile(path, file, MemTag::General))
            {
                NX_INFO("%s: %u gamepads", path, addPadMappings(reinterpret_cast<const char*>(file.data)));
            }
        }
    }

    bool run(Platform& platform, const Options& options)
    {
        const Game game = readGame(platform);
        readPadMappings(platform, game.folder);
        // Which GPU: --gpu, else the one chosen last time (kept with the engine's settings), else the best that starts.
        char chosenGpu[32] = "";
        if (options.gpu)
        {
            snprintf(chosenGpu, sizeof(chosenGpu), "%s", options.gpu);
        }
        else if (!options.null && !options.reset && gpu::backendCount() > 1)
        {
            Save settings;
            settings.setReadOnly();
            settings.init(platform, game.folder);
            snprintf(chosenGpu, sizeof(chosenGpu), "%s", settings.get("gpu", ""));
        }
        WindowDesc window;
        window.title = game.title;
        window.width = options.width;
        window.height = options.height;
        window.hidden = options.hidden;
        if (!options.null && !platform.openWindow(window))
        {
            return false;
        }
        gpu::Device* device = options.null ? gpu::createNullDevice(options.width, options.height) : gpu::createDevice(platform.nativeWindow(), chosenGpu);
        if (device == nullptr)
        {
            return false;
        }

        bool ok = true;
        {
            // Destroyed in reverse: the scripts let go of their assets before the cache goes.
            Assets assets;
            Canvas canvas;
            SolidMeshes solids;
            Input input;
            if (platform.handheld())
            {
                input.touchPad().setTouchDevice(true);
            }
            Audio audio;
            Save save;
            Net net;
            ScriptHost host;
            ScriptDebugger debugger;
            Coroutines coroutines;
            Services services;
            Screens screens;
            services.platform = &platform;
            services.device = device;
            services.assets = &assets;
            services.canvas = &canvas;
            services.solids = &solids;
            services.net = &net;
            secureSetPlatform(&platform);
            assets.setWeb(webRead);
            solids.init(*device);
            services.input = &input;
            services.host = &host;
            services.audio = &audio;
            services.save = &save;
            services.coroutines = &coroutines;

            const bool small = platform.totalMemory() && platform.totalMemory() <= 128u * 1024 * 1024;
            const size_t textures = options.budget ? options.budget : (small ? 20u : 256u) * 1024 * 1024;
            ok = assets.init(*device, platform, textures, (small ? 6u : 64u) * 1024 * 1024) && canvas.init(*device, assets) && host.init();
            ok = ok && audio.init(options.null || options.docs || options.hidden || options.record ? createNullAudioOutput(options.record == nullptr) : createAudioOutput());
            audio.onFinished([](void* asset, void* cache) { static_cast<Assets*>(cache)->release(static_cast<Asset*>(asset)); }, &assets);
            coroutines.init(host);
            save.init(platform, game.folder);
            if (options.frames || options.tour || (options.demo > 0 && !options.saves) || options.docs)
            {
                save.setReadOnly();
            }
            // The window as it was left, unless this is a run to repeat: a capture, a tour, a demo, a size given.
            const bool ownWindow = !(options.frames || options.tour || options.demo > 0 || options.docs || options.hidden || options.null || options.sized);
            if (options.reset)
            {
                resetSettings(services);
            }
            loadSettings(services, ownWindow);
            services.development = options.dev;
            services.everyScreen = options.tour > 0;
            services.debugger = &debugger;
            // While scripts are stopped the window still answers, though nothing in it moves.
            debugger.setIdle([](void* user) { static_cast<Platform*>(user)->pumpEvents(); }, &platform);
            debugger.setClock([](void* user) { return static_cast<Platform*>(user)->seconds(); }, &platform);
            host.setStatementLimit(5000000);
            if (ok)
            {
                Binder binder(host);
                ok = bindEngine(binder, services);
                NX_INFO("Nexgen %s%s%s on %s, %s, %s, AngelScript %s, %u documented script calls", NX_VERSION, NX_COMMIT[0] ? " " : "", NX_COMMIT, platform.name(),
                        device->name(), audio.outputName(), ScriptHost::version(), static_cast<unsigned>(binder.count()));
                if (ok && options.docs)
                {
                    ok = writeText(options.docs, "# Script reference\n\nGenerated by `showcase --docs`. Do not edit.\n" + binder.reference());
                    screens.setCanQuit(false);
                }
            }
            if (ok && options.debug && debugger.start(host, static_cast<u16>(options.debug), !options.debugRemote) && options.debugWait)
            {
                debugger.waitForReady();
            }
            ok = ok && (options.docs || screens.init(services, game.folder, game.home));

            if (ok && !options.docs)
            {
                if (options.screen && options.demo <= 0)
                {
                    screens.push(options.screen);
                }
                bool done = false;
                Tour tour(options.tour);
                device->setWait(!options.bench && !options.record);
                Recording recording;
                if (options.record && !recording.open(options.record, options.recordSound, *device))
                {
                    NX_ERROR("cannot write %s", options.record);
                    ok = false;
                    done = true;
                }
                const double recordingBegan = platform.seconds();
                double updating = 0, drawing = 0, began = 0;
                Demo demo(options.demo, options.screen);
                double last = platform.seconds();
                double nextLook = 0;
                float unspent = 0, between = 0;
                // Put to sleep: the screen writes what it must, and then the engine, before the system freezes it.
                struct Sleeper
                {
                    Screens* screens;
                    Services* services;
                    Save* save;
                    bool ownWindow;
                } sleeper = { &screens, &services, &save, ownWindow };
                platform.onSleep([](void* user, bool asleep)
                {
                    Sleeper& s = *static_cast<Sleeper*>(user);
                    NX_INFO(asleep ? "put to sleep" : "woken");
                    s.screens->sleep(asleep);
                    s.services->audio->suspend(asleep);   // no sound, and no listening, while away
                    if (asleep)
                    {
                        saveSettings(*s.services, s.ownWindow);
                        s.save->flush();
                    }
                }, &sleeper);
                bool keyboardShown = false, awake = false;
                int frame = 0;
                while (!done && platform.pumpEvents() && !screens.quitRequested())
                {
                    if (platform.takeClose() && screens.closeAsked())
                    {
                        break;
                    }
                    const double now = platform.seconds();
                    if (frame == 30)
                    {
                        began = now;  // once it has settled
                        updating = drawing = 0;
                    }
                    const float elapsed = static_cast<float>(now - last);
                    last = now;
                    // The time is what is averaged: a short frame after a long one mustn't look like speed.
                    between = frame < 10 ? elapsed : between * 0.95f + elapsed * 0.05f;
                    services.fps = 1.0f / (between > 0.0005f ? between : 0.0005f);

                    if (options.frames)
                    {
                        assets.finish();  // loading times would make two runs differ
                    }
                    else
                    {
                        assets.update();
                    }
                    audio.update();
                    net.update(now);
                    debugger.update();
                    if (services.development && now >= nextLook)
                    {
                        nextLook = now + 0.5;
                        assets.reloadChanged();
                        screens.reloadChanged();
                    }

                    // Whole steps of a fixed length, so every machine runs the same. After a long stall
                    // the time is dropped rather than caught up on.
                    const bool fixed = options.frames > 0 || options.tour > 0 || options.record;
                    unspent = fixed ? kStep : unspent + (elapsed > 0.1f ? 0.1f : elapsed);
                    // Half a frame early is close enough, and avoids a stutter when the display is 60 Hz.
                    while (unspent >= kStep * 0.5f && !screens.quitRequested())
                    {
                        if (options.menu && frame == options.frames - 5)
                        {
                            input.simulate(Action::Menu);
                        }
                        if (options.demo > 0)
                        {
                            done = demo.step(services, kStep) || done;
                        }
                        u32 screenWidth = 0, screenHeight = 0;
                        device->size(screenWidth, screenHeight);
                        input.setScreen(static_cast<float>(screenWidth), static_cast<float>(screenHeight));
                        input.update(platform.input(), kStep);
                        services.time += kStep;
                        screens.update(kStep);
                        unspent -= kStep;
                        if (options.tour)
                        {
                            done = tour.step(services, ok) || done;
                        }
                    }
                    for (u32 i = 0; i < kMaxPads; i++)
                    {
                        float heavy, light;
                        if (input.rumbleChanged(i, heavy, light))
                        {
                            platform.rumble(i, heavy, light);
                        }
                        if (input.triggersChanged(i, heavy, light))
                        {
                            platform.rumbleTriggers(i, heavy, light);
                        }
                    }
                    // Script threads taking turns with the frame, where there are no threads (the web): a few milliseconds.
                    takeTurns(0.006);
                    if (input.touchPad().takeClick())
                    {
                        platform.click();
                    }
                    // The system's keyboard while something is typed into without a pad.
                    if (input.typing() != keyboardShown)
                    {
                        keyboardShown = input.typing();
                        platform.showKeyboard(keyboardShown);
                    }
                    // The screen kept on while the game asks, or a film plays: the system's own sleep otherwise.
                    if ((services.keepAwake || Video::anyPlaying()) != awake)
                    {
                        awake = !awake;
                        platform.keepAwake(awake);
                    }

                    const double updated = platform.seconds();
                    updating += updated - now;
                    // Hidden, nothing is drawn: presenting to a window that can't be seen waits until it can, and on UWP
                    // that is never, as it is hidden before it is put to sleep.
                    const bool seen = platform.visible();
                    if (!seen)
                    {
                        platform.sleep(0.03);
                    }
                    if (seen && device->beginFrame({ 0, 0, 0, 1 }))
                    {
                        canvas.begin();
                        screens.draw();
                        // What is drawn over it is laid out in pixels; the screen's own size is put back after, as a
                        // press is read in it until the next frame.
                        const float designWidth = canvas.width(), designHeight = canvas.height();
                        if (input.touchPad().shown() || input.touchPad().menuShown())
                        {
                            u32 w = 0, h = 0;
                            device->size(w, h);
                            drawTouchPad(canvas, assets, input.touchPad(), static_cast<float>(w), static_cast<float>(h));
                        }
                        // Where nothing else shows the pointer, it is drawn here: a script's picture, or an arrow, outlined.
                        i32 hotX = 0, hotY = 0;
                        const Asset* picture = drawnPointer(hotX, hotY);
                        if (picture && (input.raw().hasMouse || input.stickPointing()))
                        {
                            u32 w = 0, h = 0;
                            device->size(w, h);
                            canvas.design(static_cast<float>(w), static_cast<float>(h));
                            // Its own pixels on a computer; a console's screen is seen from further away.
                            const float k = platform.drawsPointer() && h > 480 ? static_cast<float>(h) / 480 : 1;
                            canvas.image(*picture, input.raw().mouseX - static_cast<float>(hotX) * k, input.raw().mouseY - static_cast<float>(hotY) * k,
                                         static_cast<float>(picture->width) * k, static_cast<float>(picture->height) * k, { 1, 1, 1, 1 });
                        }
                        else if ((platform.drawsPointer() && input.raw().hasMouse) || input.stickPointing())
                        {
                            u32 w = 0, h = 0;
                            device->size(w, h);
                            canvas.design(static_cast<float>(w), static_cast<float>(h));
                            const float x = input.raw().mouseX, y = input.raw().mouseY, k = static_cast<float>(h) / 480;
                            const gpu::Color dark = { 0, 0, 0, 0.85f }, light = { 1, 1, 1, 1 };
                            canvas.triangle({ x - 1.5f * k, y - 2.5f * k }, { x - 1.5f * k, y + 20 * k }, { x + 15 * k, y + 15 * k }, dark, dark, dark);
                            canvas.triangle({ x, y }, { x, y + 16 * k }, { x + 11.5f * k, y + 12.5f * k }, light, light, light);
                        }
                        if (options.demo > 0 && !options.clean)
                        {
                            demo.caption(services);
                        }
                        canvas.design(designWidth, designHeight);
                        canvas.end();
                        drawing += platform.seconds() - updated;
                        device->endFrame();
                        services.draws = canvas.draws();
                        if (options.record && !recording.frame(*device, audio))
                        {
                            NX_ERROR("the recording stopped");
                            done = true;
                        }
                    }
                    else if (seen)
                    {
                        // No frame could be begun (a lost device, a window of no size): not at full speed meanwhile.
                        platform.sleep(0.03);
                    }
                    host.collectStep();
                    frame++;
                    // No faster than it is seen, as some of it waits for a disk or a network.
                    if (const double ahead = options.record ? recordingBegan + frame / 60.0 - platform.seconds() : 0; ahead > 0.002)
                    {
                        platform.sleep(ahead);
                    }
                    done = done || (options.frames > 0 && frame >= options.frames);
                }
                if (screens.failed())
                {
                    NX_ERROR("%s: %s", screens.current(), screens.error());
                    ok = false;
                }
                demo.finish(services);
                if (options.bench && frame > 30)
                {
                    const double frames = frame - 30;
                    NX_INFO("%s: %.2f ms a frame: %.2f updating, %.2f drawing, %u draws", screens.current(), (platform.seconds() - began) * 1000 / frames, updating * 1000 / frames, drawing * 1000 / frames, static_cast<unsigned>(device->stats().draws));
                }
                if (device->stats().rejected)
                {
                    NX_ERROR("%u draws were rejected", static_cast<unsigned>(device->stats().rejected));
                    ok = false;
                }
                if (options.capture)
                {
                    ok = saveCapture(*device, options.capture) && ok;
                }
            }
            platform.onSleep(nullptr, nullptr);   // the sleeper it was given is gone
            screens.shutdown();
            forgetPointerPicture();
            forgetTouchPadFonts(assets);
            // No pad goes on shaking after the program has gone.
            for (u32 i = 0; i < kMaxPads; i++)
            {
                platform.rumble(i, 0, 0);
                platform.rumbleTriggers(i, 0, 0);
            }
            coroutines.shutdown();
            host.shutdown();
            audio.shutdown();
            saveSettings(services, ownWindow);
            save.flush();
            // Web reads are called off first, so trim doesn't sit waiting for a slow server.
            webStop();
            assets.trim();
            if (ok && assets.stats().inUse)
            {
                NX_ERROR("%u assets were still held", static_cast<unsigned>(assets.stats().inUse));
                ok = false;
            }
            net.shutdown();
            solids.shutdown();
            canvas.shutdown();
            assets.shutdown();
            secureShutdown();
        }
        destroy(device);
        return ok;
    }

    void findTour(const char* name, void* user)
    {
        Options& options = *static_cast<Options*>(user);
        if (strcmp(name, "tour") == 0 && options.tour == 0)
        {
            options.tour = 3;
        }
        else if (strcmp(name, "demo") == 0 && options.demo <= 0)
        {
            options.demo = 8;
        }
        else if (strcmp(name, "null") == 0)
        {
            options.null = true;
        }
        else if (strcmp(name, "clean") == 0)
        {
            options.clean = true;
        }
        else if (strncmp(name, "screen-", 7) == 0 && name[7] && options.screen == nullptr)
        {
            // Opens that screen first, as --screen does.
            static char screen[64];
            snprintf(screen, sizeof(screen), "%s", name + 7);
            options.screen = screen;
        }
        else if (strcmp(name, "dev") == 0)
        {
            options.dev = true;   // as --dev: scripts copied over the network are reloaded
        }
        else if (strcmp(name, "debug") == 0 && options.debug == 0)
        {
            options.debug = 4711;  // a script debugger may connect from a computer
            options.debugRemote = true;
        }
#if defined(NX_GPU_D3D8)
        else if (strcmp(name, "trial") == 0)
        {
            options.saves = "D:\\media\\trial";
        }
#endif
    }
}

#if defined(NX_GPU_D3D8) || defined(NX_GPU_D3D9)
int main()
{
    const int argc = 0;  // a title has no command line
    char** argv = nullptr;
#else
int main(int argc, char** argv)
{
#endif
    Options options;
    const auto value = [&](int& i) { return i + 1 < argc ? argv[++i] : ""; };
    std::vector<std::string> forGame;
    for (int i = 1; i < argc; i++)
    {
        const char* a = argv[i];
        if (strcmp(a, "--") == 0)
        {
            // The rest is the game's own.
            for (int k = i + 1; k < argc; k++)
            {
                forGame.push_back(argv[k]);
            }
            break;
        }
        if (strcmp(a, "--version") == 0)
        {
            printf("Nexgen %s%s%s\n", NX_VERSION, NX_COMMIT[0] ? " " : "", NX_COMMIT);
            return 0;
        }
        if (strcmp(a, "--screen") == 0) options.screen = value(i);
        else if (strcmp(a, "--capture") == 0) options.capture = value(i);
        else if (strcmp(a, "--record") == 0) options.record = value(i);
        else if (strcmp(a, "--record-sound") == 0) options.recordSound = value(i);
        else if (strcmp(a, "--saves") == 0) options.saves = value(i);
        else if (strcmp(a, "--docs") == 0) options.docs = value(i);
        else if (strcmp(a, "--frames") == 0) options.frames = atoi(value(i));
        else if (strcmp(a, "--tour") == 0) options.tour = atoi(value(i));
        else if (strcmp(a, "--demo") == 0) options.demo = static_cast<float>(atof(value(i)));
        else if (strcmp(a, "--budget") == 0) options.budget = static_cast<size_t>(atof(value(i)) * 1024 * 1024);
        else if (strcmp(a, "--gpu") == 0) options.gpu = value(i);
        else if (strcmp(a, "--reset") == 0) options.reset = true;
        else if (strcmp(a, "--size") == 0) { options.width = static_cast<u32>(atoi(value(i))); options.height = static_cast<u32>(atoi(value(i))); options.sized = true; }
        else if (strcmp(a, "--hidden") == 0) options.hidden = true;
        else if (strcmp(a, "--clean") == 0) options.clean = true;
        else if (strcmp(a, "--null") == 0) options.null = true;
        else if (strcmp(a, "--menu") == 0) options.menu = true;
        else if (strcmp(a, "--bench") == 0) options.bench = true;
        else if (strcmp(a, "--dev") == 0) options.dev = true;
        else if (strcmp(a, "--debug") == 0) options.debug = i + 1 < argc && atoi(argv[i + 1]) > 0 ? atoi(argv[++i]) : 4711;
        else if (strcmp(a, "--debug-wait") == 0) options.debugWait = true;
        else if (strcmp(a, "--debug-remote") == 0) options.debugRemote = true;
        else if (strcmp(a, "--meeting") == 0) options.meeting = atoi(value(i));
    }

    nx::setGameArguments(forGame);
    nx::Platform* platform = nx::createPlatform();
    bool ok = platform != nullptr;
    if (platform)
    {
        // Consoles have no command line: a folder called tour, or demo, on the disc asks for one, and clean for the demos
        // without their captions. One called trial has the saves, debug lets a script debugger connect, dev reloads what
        // changes, and screen-ID opens that screen first.
        platform->listFolders("", findTour, &options);
        if (options.saves && !platform->setSaveFolder(options.saves))
        {
            NX_ERROR("cannot keep saves in %s", options.saves);
            ok = false;
        }
        ok = ok && (options.meeting ? meet(*platform, options) : run(*platform, options));
    }
    nx::destroy(platform);

    const nx::MemStats left = nx::memStatsTotal();
    if (left.count)
    {
        NX_ERROR("at exit: %u bytes in %u allocations still held", static_cast<unsigned>(left.bytes), static_cast<unsigned>(left.count));
        ok = false;
    }
    NX_INFO("%s", ok ? "EXIT OK" : "EXIT FAILED");
    return ok ? 0 : 1;
}
