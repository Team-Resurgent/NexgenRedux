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

NX_TEST(mathsAndCamerasFromOtherEngines)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        #include "engine:camera.as"
        float near(float v) { return int(v * 100 + (v < 0 ? -0.5f : 0.5f)) / 100.0f; }
        string at(Vec3 p) { return "" + near(p.x) + "," + near(p.y) + "," + near(p.z); }
        class A : Screen
        {
            CameraRig orbit(CameraOrbit);
            Entity@ hero;
            void onEnter()
            {
                // Vectors, turns and the plane's tests.
                Save::set("vec", at(Vec3(0, 0, 0).moveTowards(Vec3(10, 0, 0), 3)) + " " + at(Vec3(1, -1, 0).reflect(Vec3(0, 1, 0))) + " " + near(Vec3(1, 0, 0).angleTo(Vec3(0, 1, 0))) + " " +
                    near(Vec2(0, 0).lerp(Vec2(4, 8), 0.25f).y) + " " + near(wrap(370, -180, 180)) + " " + near(deltaAngle(350, 10)) + " " + near(remap(5, 0, 10, 100, 200)));
                Quat q(Vec3(0, 1, 0), 90);
                Quat half = Quat().slerp(q, 0.5f);
                Quat facing = lookRotation(Vec3(1, 0, 0));
                Save::set("quat", at(q * Vec3(0, 0, 1)) + " " + near(half.angleTo(q)) + " " + at(facing.forward()) + " " + at((q * q.inverse()) * Vec3(1, 2, 3)) + " " + at(Quat(Vec3(0, 45, 0)).angles()));
                Rect a(0, 0, 10, 10), b(5, 5, 10, 10);
                Vec2 cross;
                bool crossed = linesCross(Vec2(0, 0), Vec2(10, 10), Vec2(0, 10), Vec2(10, 0), cross);
                array<Vec2> tri = { Vec2(0, 0), Vec2(10, 0), Vec2(0, 10) };
                Vec2 shot;
                Save::set("rect", "" + a.overlaps(b) + " " + a.intersection(b).width + " " + a.contains(Vec2(10, 5)) + " " + a.touchesCircle(Vec2(12, 5), 2.5f) + " " + crossed + " " + cross.x + " " +
                    insidePolygon(Vec2(2, 2), tri) + insidePolygon(Vec2(8, 8), tri) + " " + lineHitsCircle(Vec2(-10, 0), Vec2(10, 0), Vec2(0, 0), 2, shot) + " " + shot.x);

                // Cameras: round a place, and behind an entity.
                orbit.target = Vec3(0, 1, 0);
                orbit.pitch = 0;
                orbit.distance = 5;
                @hero = Space::spawn(Vec3(3, 0, 0));
                hero.orientation = Quat(Vec3(0, 1, 0), 30);
                Save::set("turned", at(hero.orientation.forward()));
            }
            void update(float dt)
            {
                orbit.update(dt);
                Save::set("orbit", at(Space::eye) + " " + at(orbit.flatRight()));
                Space::orthographic = 10;
                Space::roll = 5;
                Space::debugLine(Vec3(0, 0, 0), Vec3(1, 1, 1));
                Space::debugSphere(Vec3(0, 0, 0), 1);
            }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "vec", "3,0,0 1,1,0 90 2 10 20 150"));
    NX_EXPECT(saved(r, "quat", "1,0,0 45 1,0,0 1,2,3 0,45,0"));
    NX_EXPECT(saved(r, "rect", "true 5 false true true 5 truefalse true -2"));
    NX_EXPECT(saved(r, "turned", "0.5,0,0.87"));
    NX_EXPECT(saved(r, "orbit", "0,1,5 1,0,0"));
}

NX_TEST(picturesAndEffectsFromOtherEngines)
{
    Rig r;
    NX_EXPECT(r.ok);
    r.platform.files["showcase/shapes/asset/mixed.fx"] = "float4 shade(float4 tint, float2 uv) { return picture(uv) * extra1(uv) * extra2(uv * 2.0) * tint; }";
    open(r, R"(
        class A : Screen
        {
            Texture@ trail = Assets::picture(32, 16);
            Texture@ noise = Assets::picture(8, 8);
            Effect@ fx = Assets::effect("asset:mixed.fx");
            int frames = 0;
            void onEnter()
            {
                // How a picture is read past its edges, and at a slant: kept with it.
                noise.wrap = WrapMirror;
                noise.anisotropy = 40;
                Save::set("sampling", "" + (noise.wrap == WrapMirror) + " " + noise.anisotropy + " " + (trail.wrap == WrapUsual) + " " + trail.anisotropy);
                // An effect's pictures more: 1 and 2, null for none; another refused.
                fx.texture(1, noise);
                fx.texture(2, trail);
                fx.texture(2, null);
                fx.texture(2, noise);
            }
            void draw(Canvas@ c)
            {
                // Drawn on, over what it has; read back, which the null GPU gives as clear.
                bool kept = c.drawOnPicture(trail);
                if (kept)
                {
                    c.rect(0, 0, 4, 4, White);
                    c.endPicture();
                }
                c.push();
                c.useEffect(fx);
                c.image(trail, 0, 0);
                c.pop();
                Pixels@ p = Assets::readPicture(trail);
                Save::set("read", "" + kept + " " + (p is null ? "none" : "" + p.width + "x" + p.height + " " + p.get(0, 0).a) + " " + (Assets::readPicture(noise) is null ? "" : "") + (++frames > 1));
            }
        }
    )");
    r.step(3);
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "sampling", "true 16 true 0"));
    NX_EXPECT(saved(r, "read", "true 32x16 0 true"));
}

NX_TEST(effectPicturesMoreAreOneOrTwo)
{
    Rig r;
    NX_EXPECT(r.ok);
    r.platform.files["showcase/shapes/asset/plain.fx"] = "float4 shade(float4 tint, float2 uv) { return picture(uv) * tint; }";
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                Effect@ fx = Assets::effect("asset:plain.fx");
                fx.texture(2, null);
                Save::set("two", "fine");
                fx.texture(3, Assets::picture(4, 4));   // there are two: a script error, and no further
                Save::set("three", "reached");
            }
        }
    )");
    NX_EXPECT(saved(r, "two", "fine"));
    NX_EXPECT(!saved(r, "three", "reached"));
}


NX_TEST(copiesOfAnEntity)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                Entity@ rocks = Space::spawn(Vec3(0, 0, 0));
                rocks.shape(SolidBox, White);
                int first = rocks.addCopy(Vec3(1, 0, 0));
                int second = rocks.addCopy(Vec3(5, 0, 0), Quat(Vec3(0, 1, 0), 90), Vec3(2, 2, 2), Red);
                rocks.setCopy(0, Vec3(-3, 0, 0));
                Save::set("copies", "" + first + " " + second + " " + rocks.copies + " " + Space::copiesAtOnce);
                rocks.clearCopies();
                Save::set("cleared", "" + rocks.copies);
                rocks.setCopy(4, Vec3(0, 0, 0));   // there is none: a script error, and no further
                Save::set("after", "reached");
            }
            void draw(Canvas@ c) { Space::draw(c); }
        }
    )");
    r.step(2);
    NX_EXPECT(saved(r, "copies", "0 1 2 false"));
    NX_EXPECT(saved(r, "cleared", "0"));
    NX_EXPECT(!saved(r, "after", "reached"));
}

NX_TEST(spotlightsAndManyLights)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                Space::shadows(0.6f, 20);
                Entity@ floor = Space::spawn(Vec3(0, 0, 0));
                floor.shape(SolidBox, White);
                Entity@ spot = Space::spawn(Vec3(0, 5, 0));
                spot.orientation = lookRotation(Vec3(0, -1, 0));
                spot.spotlight(Red, 12, 40, 0.3f, true);
                for (int i = 0; i < 10; i++)
                {
                    Space::spawn(Vec3(float(i) - 5, 1, 0)).light(White, 4);
                }
                spot.light(White, 6);   // all round again
                spot.spotlight(Blue, 12);
                Save::set("lit", "yes");
            }
            void draw(Canvas@ c) { Space::draw(c); }
        }
    )");
    r.step(3);
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "lit", "yes"));
}

NX_TEST(aMicrophoneWhereThereIsNone)
{
    Rig r;
    NX_EXPECT(r.ok);
    open(r, R"(
        class A : Screen
        {
            void onEnter()
            {
                // Tests have no sound: nothing to listen to, nothing heard, and nothing to choose.
                bool on = Microphone::listen();
                Samples@ heard = Microphone::heard();
                Save::set("mic", "" + on + " " + Microphone::listening + " " + (heard is null) + " " + Microphone::level + " " + Microphone::devices().length() + " " + Audio::devices().length() + " '" + Audio::device + "'");
                Audio::device = "Speakers";
                Microphone::device = "";
                Microphone::stop();
            }
        }
    )");
    NX_EXPECT(!r.screens.failed());
    NX_EXPECT(saved(r, "mic", "false false true 0 0 0 ''"));
}
