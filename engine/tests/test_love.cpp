#include "test.h"

#include "rig.h"

#include <string.h>

using namespace nx;
using namespace nx::test;

// What LÖVE has that scripts here needed too: events, transforms, blend modes and files.

namespace
{
    void open(Rig& r, const char* code)
    {
        r.platform.extraPath = "showcase/shapes/main.as";
        r.platform.extraText = code;
        r.screens.init(r.services, "showcase", "main");
        r.step(2);
        r.screens.push("shapes");
        r.step(2);
        if (r.screens.failed())
        {
            NX_ERROR("%s", r.screens.error());
        }
    }

    bool saved(Rig& r, const char* key, const char* value)
    {
        const char* got = r.save.get(key, "(nothing)");
        if (strcmp(got, value) != 0)
        {
            NX_ERROR("%s is '%s', not '%s'", key, got, value);
            return false;
        }
        return true;
    }
}

NX_TEST(screensAreToldWhatHappens)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            string log;
            bool keep = true;
            void note(const string &in s) { log += s + ";"; Save::set("log", log); }
            void onResize(uint w, uint h) { note("size " + w + "x" + h); }
            void onFocus(bool f) { note(f ? "back" : "away"); }
            void onKey(const string &in k, bool down) { note(k + (down ? " down" : " up")); }
            void onText(const string &in t) { note("typed " + t); }
            void onEvent(const string &in n, const string &in v) { note(n + "=" + v); if (n == "first") Screens::post("later"); }
            bool onQuit() { note("quit?"); bool was = keep; keep = false; return was; }
            void update(float) {}
        }
    )");
    NX_EXPECT(!r.screens.failed());
    // Nothing yet: what was there when it opened isn't news.
    NX_EXPECT(saved(r, "log", "(nothing)"));

    r.platform.state.keys[static_cast<size_t>(Key::A)] = true;
    r.platform.state.type('a');
    r.platform.state.type(0xE9);   // é
    r.platform.state.type(8);      // Backspace is a key, not text
    r.step();
    NX_EXPECT(saved(r, "log", "A down;typed a\xC3\xA9;"));
    r.platform.state.keys[static_cast<size_t>(Key::A)] = false;
    r.platform.focus = false;
    r.step();
    NX_EXPECT(saved(r, "log", "A down;typed a\xC3\xA9;away;A up;"));
    r.platform.focus = true;

    gpu::Device* bigger = gpu::createNullDevice(1920, 1080);
    r.services.device = bigger;
    r.step();
    r.services.device = r.device;
    destroy(bigger);
    NX_EXPECT(saved(r, "log", "A down;typed a\xC3\xA9;away;A up;size 1920x1080;back;"));

    // Posted in order; one posted while they are told waits for the next update.
    r.screens.post("first", "1");
    r.screens.post("second", "2");
    r.step();
    NX_EXPECT(saved(r, "log", "A down;typed a\xC3\xA9;away;A up;size 1920x1080;back;size 1280x720;first=1;second=2;"));
    r.step();
    NX_EXPECT(saved(r, "log", "A down;typed a\xC3\xA9;away;A up;size 1920x1080;back;size 1280x720;first=1;second=2;later=;"));

    // The window's close button: kept open once, then let go.
    NX_EXPECT(!r.screens.closeAsked());
    NX_EXPECT(r.screens.closeAsked());
    NX_EXPECT(!r.screens.quitRequested());
}

NX_TEST(scriptsQuitAndPostEvents)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter() { Screens::post("go", "now"); }
            void onEvent(const string &in n, const string &in v) { Save::set(n, v); App::quit(); }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "go", "now"));
    NX_EXPECT(r.screens.quitRequested());
    // A screen with no onQuit() lets the window close.
    NX_EXPECT(r.screens.closeAsked());
}

NX_TEST(transformsAreKeptAndUndone)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        float near(float v) { return int(v * 100 + (v < 0 ? -0.5f : 0.5f)) / 100.0f; }
        string at(Vec2 p) { return "" + near(p.x) + "," + near(p.y); }
        class A : Screen
        {
            void onEnter()
            {
                Transform t;
                t.translate(10, 20).rotate(90).scale(2, 3);
                Save::set("point", at(t.transformPoint(Vec2(1, 1))));
                Save::set("back", at(t.inverseTransformPoint(t.transformPoint(Vec2(5, -7)))));
                Transform placed(100, 50, 0, 2, 2, 8, 8);
                Save::set("placed", at(placed.transformPoint(Vec2(8, 8))) + " " + at(placed.transformPoint(Vec2(9, 8))));
                Transform s;
                s.shear(1, 0);
                Save::set("shear", at(s.transformPoint(Vec2(0, 2))));
                Transform both = t * t.inverse();
                Save::set("both", "" + near(both[0]) + " " + near(both[1]) + " " + near(both[4]));
            }
            void draw(Canvas@ c)
            {
                c.push();
                Transform t(30, 40, 0, 2, 2);
                c.applyTransform(t);
                c.translate(1, 0);
                Save::set("canvas", at(c.transformPoint(Vec2(0, 0))) + " " + at(c.inverseTransformPoint(Vec2(32, 40))));
                Transform kept = c.transform;
                c.origin();
                Save::set("origin", at(c.transformPoint(Vec2(3, 4))));
                c.transform = kept;
                Save::set("again", at(c.transformPoint(Vec2(0, 0))));
                c.pop();
            }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    // Turned 90 clockwise (y down): x goes down the screen, y to the left.
    NX_EXPECT(saved(r, "point", "7,22"));
    NX_EXPECT(saved(r, "back", "5,-7"));
    NX_EXPECT(saved(r, "placed", "100,50 102,50"));
    NX_EXPECT(saved(r, "shear", "2,2"));
    NX_EXPECT(saved(r, "both", "1 0 0"));
    NX_EXPECT(saved(r, "canvas", "32,40 0,0"));
    NX_EXPECT(saved(r, "origin", "3,4"));
    NX_EXPECT(saved(r, "again", "32,40"));
}

NX_TEST(everyBlendDraws)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void draw(Canvas@ c)
            {
                string seen;
                for (int i = 0; i <= int(BlendPremultiplied); i++)
                {
                    c.blend = Blend(i);
                    c.rect(i * 10, 0, 8, 8, Color(1, 0.5f, 0.25f, 0.5f));
                    seen += int(c.blend) + " ";
                }
                c.blend = BlendAlpha;
                Save::set("seen", seen);
            }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "seen", "0 1 2 3 4 5 6 7 8 "));
}

NX_TEST(gamesKeepTheirOwnFiles)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                Files::write("log.txt", "one\r\n");
                Files::append("log.txt", "two\n");
                Files::append("new.txt", "three");
                array<string>@ lines = Files::lines("log.txt");
                Save::set("lines", "" + lines.length() + ":" + lines[0] + "," + lines[1]);
                Save::set("read", Files::read("new.txt"));
                Save::set("size", "" + Files::size("log.txt"));
                Save::set("there", "" + Files::exists("log.txt") + Files::exists("none.txt"));
                Save::set("when", "" + (Files::modified("log.txt") > 0));
                string all;
                array<string>@ names = Files::list();
                for (uint i = 0; i < names.length(); i++) all += names[i] + " ";
                Save::set("list", all);
                Save::set("gone", "" + Files::remove("new.txt") + Files::remove("new.txt") + Files::list().length());
            }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "lines", "2:one,two"));
    NX_EXPECT(saved(r, "read", "three"));
    NX_EXPECT(saved(r, "size", "9"));
    NX_EXPECT(saved(r, "there", "truefalse"));
    NX_EXPECT(saved(r, "when", "true"));
    NX_EXPECT(saved(r, "list", "log.txt new.txt "));
    NX_EXPECT(saved(r, "gone", "truefalse1"));
    NX_EXPECT(r.platform.kept.count("test~log.txt") == 1);

    // Names that would reach outside, or be too long for the original Xbox, are refused.
    Rig bad;
    open(bad, "class A : Screen { void onEnter() { Files::write(\"../x\", \"\"); } }");
    NX_EXPECT(bad.screens.failed());
}

NX_TEST(screensAreToldOfGamepads)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            string log;
            void onPad(uint pad, bool connected) { log += "" + pad + (connected ? " in " + Input::padName(pad) : " out " + Input::padName(pad)) + ";"; Save::set("log", log); }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    r.platform.state.pads[1].connected = true;
    r.platform.state.namePad(1, "PS4 Controller");
    r.step();
    r.platform.state.pads[2].connected = true;   // one the system has no name for
    r.step();
    r.platform.state.pads[1].connected = false;
    r.step();
    NX_EXPECT(saved(r, "log", "1 in PS4 Controller;2 in Gamepad;1 out ;"));
}

NX_TEST(scriptsAskAboutDisplays)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                Save::set("displays", "" + Window::displays + " " + Window::display + " " + Window::displaySize().x + "x" + Window::displaySize().y + " " + Window::displaySize(3).x + " " + Window::dpiScale);
            }
        }
    )");
    // Where there is one screen and nothing else known: what is drawn.
    NX_EXPECT(saved(r, "displays", "1 0 1280x720 0 1"));
}

NX_TEST(drawingEffectsAreAskedFor)
{
    Rig r;
    NX_EXPECT(r.ok);
    r.platform.files["showcase/shapes/asset/sheen.fx"] = "float4 shade(float4 tint, float2 uv) { return picture(uv) * tint; }";
    open(r, R"(
        class A : Screen
        {
            Effect@ fx = Assets::effect("asset:sheen.fx");
            int frames = 0;
            void draw(Canvas@ c)
            {
                // The null GPU has no shaders: drawn plainly, and said so.
                fx.set(0, float(frames));
                c.push();
                bool works = c.useEffect(fx);
                c.rect(0, 0, 10, 10, White);
                c.pop();
                Save::set("drawn", "" + works + " " + c.useEffect(null) + " " + fx.failed + " " + (++frames > 2));
            }
        }
    )");
    r.step(3);
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "drawn", "false true false true"));
    // Closing the screen lets go of what the canvas was given.
    r.screens.home();
    r.step(2);
    NX_EXPECT(r.screens.depth() == 1);
}
