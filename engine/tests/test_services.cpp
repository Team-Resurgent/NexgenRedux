#include "test.h"
#include "rig.h"
#include "bindings/script_refs.h"

#include "formats/formats.h"
#include <vector>
#include "canvas/look.h"

#include <math.h>
#include <atomic>
#include <string.h>

#include <stdlib.h>

using namespace nx;
using namespace nx::test;

namespace
{
    // Runs a script as the "shapes" screen.
    void openCode(Rig& w, const char* code)
    {
        w.platform.extraPath = "showcase/shapes/main.as";
        w.platform.extraText = code;
        w.screens.init(w.services, "showcase", "main");
        w.step(2);
        w.screens.push("shapes");
        w.step(2);
        if (w.screens.failed())
        {
            NX_ERROR("%s", w.screens.error());
        }
    }

    bool saved(Rig& w, const char* key, const char* value)
    {
        const char* got = w.save.get(key, "(nothing)");
        if (strcmp(got, value) != 0)
        {
            NX_ERROR("%s is '%s', not '%s'", key, got, value);
            return false;
        }
        return true;
    }
}

NX_TEST(cookedTexturesAreChecked)
{
    // 5 by 3 in an 8 by 4 BC1 texture: two blocks of eight bytes.
    u8 file[kTextureHeader + 16] = { 'N', 'X', 'T', '1', 5, 0, 3, 0, 8, 0, 4, 0, 1 };
    gpu::TextureData data;
    NX_EXPECT(readCookedTexture(file, sizeof(file), data) && data.width == 5 && data.fullWidth == 8 && data.format == gpu::PixelFormat::Bc1);
    NX_EXPECT(!readCookedTexture(file, sizeof(file) - 1, data));
    const struct { u32 at; u8 value; } damage[] = { { 5, 200 }, { 8, 200 }, { 9, 200 }, { 12, 200 }, { 4, 9 }, { 4, 0 } };
    for (const auto& d : damage)
    {
        u8 bad[sizeof(file)];
        memcpy(bad, file, sizeof(file));
        bad[d.at] = d.value;
        NX_EXPECT(!readCookedTexture(bad, sizeof(bad), data));
    }

    Rig w;
    w.platform.extraPath = "cooked.png";
    w.platform.extraText.assign(reinterpret_cast<const char*>(file), sizeof(file));
    Asset* a = w.assets.texture("cooked.png");
    w.assets.finish();
    NX_EXPECT(a->ready && !a->failed && a->width == 5 && a->bytes == 16);
    w.assets.release(a);
}

NX_TEST(changedFilesAreReloaded)
{
    Rig w;
    Asset* ship = w.assets.texture(kShip);
    w.assets.finish();
    const u32 loads = w.assets.stats().loads;
    w.assets.reloadChanged();
    NX_EXPECT(w.assets.pending() == 0);
    w.platform.time++;
    w.assets.reloadChanged();
    NX_EXPECT(w.assets.pending() == 1 && ship->ready);  // the old one is used until the new one is here
    w.assets.finish();
    NX_EXPECT(w.assets.stats().loads == loads + 1 && ship->ready && ship->width == 110);
    NX_EXPECT(w.assets.stats().inUseBytes == ship->bytes);

    // Half saved: what there was stays.
    w.platform.extraPath = kShip;
    w.platform.extraText = "not an image";
    w.platform.time++;
    w.assets.reloadChanged();
    w.assets.finish();
    NX_EXPECT(ship->ready && !ship->failed && ship->width == 110);
    w.assets.release(ship);

    openCode(w, "class A : Screen {}");
    NX_EXPECT(!w.screens.failed() && w.services.reloads == 0);
    w.screens.reloadChanged();
    NX_EXPECT(w.services.reloads == 0);
    w.platform.time++;
    w.platform.extraText = "class A : Screen { void onEnter() { Save::set(\"new\", \"yes\"); } }";
    w.screens.reloadChanged();
    w.step(2);
    NX_EXPECT(w.services.reloads == 1 && !w.screens.failed() && saved(w, "new", "yes"));
    // A broken one shows its error, and mending it carries on.
    w.platform.time++;
    w.platform.extraText = "class A : Screen {";
    w.screens.reloadChanged();
    w.step(2);
    NX_EXPECT(w.screens.failed());
    w.platform.time++;
    w.platform.extraText = "class A : Screen {}";
    w.screens.reloadChanged();
    w.step(2);
    NX_EXPECT(!w.screens.failed());
}

NX_TEST(screensWaitForTheirAssets)
{
    Rig w;
    openCode(w, R"(
        class A : Screen
        {
            Texture@ t = Assets::texture("engine:missing.png");
            bool entered;
            void onEnter() { entered = true; Save::set("ready", "" + t.ready); }
            void update(float dt) { if (!entered) Save::set("early", "yes"); }
        }
    )");
    NX_EXPECT(!w.screens.loading() && !w.screens.failed());
    NX_EXPECT(saved(w, "ready", "true") && saved(w, "early", "(nothing)"));
}

NX_TEST(coroutinesWaitAndEnd)
{
    Rig w;
    openCode(w, R"(
        class A : Screen
        {
            void onEnter() { start(Coroutine(this.run)); start(forever); }
            void run()
            {
                Save::set("step", "1");
                wait(0.5f);
                Save::set("step", "2");
                for (int i = 0; i < 3; i++) nextUpdate();
                Save::set("step", "3");
            }
        }
        void forever() { while (true) wait(0.01f); }
    )");
    w.step(2);
    NX_EXPECT(saved(w, "step", "1") && w.coroutines.count() == 2);
    w.step(20);
    NX_EXPECT(saved(w, "step", "1"));
    w.step(9);
    // The menu holds them still.
    w.press(Action::Menu);
    w.step(60);
    const std::string before = w.save.get("step", "");
    w.step(60);
    NX_EXPECT(saved(w, "step", before.c_str()));
    w.press(Action::Menu);
    w.step(10);
    NX_EXPECT(saved(w, "step", "3") && w.coroutines.count() == 1);
    w.screens.home();
    w.step(2);
    NX_EXPECT(w.coroutines.count() == 0);

    const struct { const char* code; const char* error; } cases[] = {
        { "class A : Screen { void onEnter() { wait(1); } }", "only inside a coroutine" },
        { "class A : Screen { void onEnter() { start(bad); } } void bad() { nextUpdate(); int z = 0; z = 1 / z; }", "Divide by zero" },
        { "class A : Screen { void onEnter() { start(bad); } } void bad() { while (true) {} }", "endless loop" },
        { "class A : Screen { void onEnter() { for (int i = 0; i < 1000; i++) start(more); } } void more() { wait(1); }", "another coroutine" },
        { "class A : Screen { void onEnter() { Coroutine@ c; start(c); } }", "coroutine" },
    };
    for (const auto& c : cases)
    {
        w.platform.extraText = c.code;
        w.screens.push("shapes");
        w.step(5);
        NX_EXPECT(w.screens.failed() && strstr(w.screens.error(), c.error) != nullptr);
        if (!w.screens.failed() || strstr(w.screens.error(), c.error) == nullptr)
        {
            NX_ERROR("wanted '%s', got '%s'", c.error, w.screens.error());
        }
        w.screens.home();
        w.step(2);
        NX_EXPECT(w.coroutines.count() == 0);
    }
}

NX_TEST(tweensMoveByThemselves)
{
    Rig w;
    openCode(w, R"(
        class A : Screen
        {
            Tween t;
            void onEnter()
            {
                Tween rest(5);
                Save::set("rest", "" + rest.value + rest.done);
                t = Tween(10, 20, 1, EaseLinear);
            }
            void update(float dt)
            {
                Save::set("now", "" + int(t.value + 0.001f));
                Save::set("done", t.done ? "yes" : "no");
                if (t.done && t.value == 20) t.go(0, 0.5f, EaseBounce);
            }
        }
    )");
    NX_EXPECT(saved(w, "rest", "5true") && saved(w, "done", "no"));
    w.step(30);
    const int half = atoi(w.save.get("now", "0"));
    NX_EXPECT(half >= 14 && half <= 16);
    w.step(70);
    NX_EXPECT(saved(w, "done", "yes") && saved(w, "now", "0"));
    NX_EXPECT(!w.screens.failed());
}

NX_TEST(savesComeBack)
{
    TestPlatform platform;
    {
        Save save;
        save.init(platform, "t");
        NX_EXPECT(strcmp(save.get("x", "none"), "none") == 0);
        NX_EXPECT(save.set("name", "a \"quoted\" \\ line\nand \xC3\xA9") && save.set("score", "12") && save.set("gone", "1"));
        save.remove("gone");
        NX_EXPECT(save.flush());
        const std::string before = platform.saved;
        platform.saved = "x";
        NX_EXPECT(save.flush() && platform.saved == "x");  // nothing has changed: nothing is written
        save.set("score", "12");
        NX_EXPECT(save.flush() && platform.saved == "x");
        platform.saved = before;
        NX_EXPECT(!save.set(std::string(100, 'k').c_str(), "") && !save.set("k", std::string(5000, 'v').c_str()));
        for (int i = 0; i < 300; i++)
        {
            save.set(("key" + std::to_string(i)).c_str(), "v");
        }
        NX_EXPECT(!save.set("one more", "v"));
    }
    Save save;
    save.init(platform, "t");
    NX_EXPECT(strcmp(save.get("name", ""), "a \"quoted\" \\ line\nand \xC3\xA9") == 0 && strcmp(save.get("score", ""), "12") == 0);
    NX_EXPECT(strcmp(save.get("gone", "none"), "none") == 0);
    const char* const damaged[] = { "", "{", "{\"a\"", "{\"a\":\"b", "nonsense", "{\"a\":\"b\",}", "{\"a\":{\"b\":[1,2" };
    for (const char* bad : damaged)
    {
        platform.saved = bad;
        Save other;
        other.init(platform, "t");
        NX_EXPECT(other.flush());
    }
    // Cut short: what came whole before is kept, and what isn't a string is passed over.
    platform.saved = "{\"a\": \"b\", \"n\": 3, \"deep\": [[{\"x\": \"y\"}]], \"c\": \"d\", \"e\": \"cut";
    Save cut;
    cut.init(platform, "t");
    NX_EXPECT(strcmp(cut.get("a", ""), "b") == 0 && strcmp(cut.get("c", ""), "d") == 0 && strcmp(cut.get("e", "none"), "none") == 0 && strcmp(cut.get("n", "none"), "none") == 0);
}

NX_TEST(soundsFromScripts)
{
    Rig w;
    openCode(w, R"(
        class A : Screen
        {
            Sound@ s = Assets::sound("engine:missing.wav");
            void onEnter()
            {
                Voice v = s.play(1, 0, 1, true);
                Voice none;
                none.stop();
                v.fade(0.5f, 1);
                Save::set("r", "" + s.ready + s.failed + v.playing + none.playing + Audio::voices);
            }
        }
    )");
    NX_EXPECT(!w.screens.failed() && saved(w, "r", "truetruefalsefalse0"));
}

NX_TEST(bindingsChange)
{
    Input input;
    InputState state;
    const auto step = [&] { input.update(state, 1.0f / 60); };
    const auto key = [&](Key k, bool down) { state.keys[static_cast<size_t>(k)] = down; };
    NX_EXPECT(input.describeKeys(Action::Accept) == "Enter, Space");
    input.listen(Action::Accept);
    step();
    NX_EXPECT(input.listening());
    key(Key::K, true);
    step();
    NX_EXPECT(!input.listening() && input.describeKeys(Action::Accept) == "K, Space");
    NX_EXPECT(!input.held(Action::Accept));  // choosing it doesn't also do it
    key(Key::K, false);
    step();
    key(Key::K, true);
    step();
    NX_EXPECT(input.pressed(Action::Accept));
    key(Key::K, false);
    key(Key::Enter, true);
    step();
    NX_EXPECT(!input.held(Action::Accept));
    key(Key::Enter, false);
    step();

    // Escape calls it off, and the menu can't be taken away.
    input.listen(Action::Fire);
    key(Key::Escape, true);
    step();
    NX_EXPECT(!input.listening() && input.describeKeys(Action::Fire) == "Space");
    key(Key::Escape, false);
    step();
    input.listen(Action::Menu);
    NX_EXPECT(!input.listening());

    input.listen(Action::Fire);
    state.pads[0].connected = true;
    state.pads[0].buttons = 1u << static_cast<u32>(Button::Y);
    step();
    NX_EXPECT(!input.listening() && input.describeButtons(Action::Fire) == "Y");
    state.pads[0].buttons = 0;
    step();

    const std::string text = input.saveBindings();
    Input other;
    other.loadBindings(text.c_str());
    NX_EXPECT(other.describeKeys(Action::Accept) == "K, Space" && other.describeButtons(Action::Fire) == "Y");
    other.loadBindings("accept=;fire=Space;=;;menu=K,K,A,A;what=K,K,A,A;up=Nothing,None,A,Wrong");
    NX_EXPECT(other.describeKeys(Action::Accept) == "K, Space" && other.describeKeys(Action::Menu) == "Escape" && other.describeKeys(Action::Up) == "Up");
    other.resetBindings();
    NX_EXPECT(other.saveBindings() == Input().saveBindings());
}

namespace
{
    std::atomic<u32> g_fetched{ 0 };   // counted by the loading threads, several at once

    // Anything from the web is this one picture, but for what isn't there.
    bool pretendWeb(const char* url, FileData& out)
    {
        g_fetched++;
        if (strstr(url, "missing"))
        {
            return false;
        }
        const u8 file[kTextureHeader + 16] = { 'N', 'X', 'T', '1', 5, 0, 3, 0, 8, 0, 4, 0, 1 };
        u8* data = static_cast<u8*>(memAlloc(sizeof(file), MemTag::Texture));
        memcpy(data, file, sizeof(file));
        out.take(data, sizeof(file));
        return true;
    }
}

NX_TEST(picturesComeFromTheWeb)
{
    g_fetched = 0;
    Rig w;
    w.assets.setWeb(pretendWeb);
    Asset* a = w.assets.texture("https://example.com/A.png");
    Asset* same = w.assets.texture("https://example.com/A.png");
    Asset* other = w.assets.texture("https://example.com/a.png");   // names there mind their case
    Asset* missing = w.assets.texture("https://example.com/missing.png");
    w.assets.finish();
    NX_EXPECT(a == same && a != other && g_fetched == 3);
    NX_EXPECT(a->ready && !a->failed && a->width == 5);
    NX_EXPECT(missing->failed);
    char longest[300];
    memset(longest, 'x', sizeof(longest));
    memcpy(longest, "https://", 8);
    longest[sizeof(longest) - 1] = 0;
    Asset* tooLong = w.assets.texture(longest);
    Asset* sound = w.assets.sound("https://example.com/a.wav");
    w.assets.finish();
    NX_EXPECT(tooLong->failed && sound->failed);
    for (Asset* each : { a, same, other, missing, tooLong, sound })
    {
        w.assets.release(each);
    }
}

NX_TEST(effectsAreLeftOutWhereThereAreNone)
{
    Rig w;
    openCode(w, "class S : Screen { Effect@ e = Assets::effect(\"shared:effect/tube.fx\"); Effect@ none = Assets::effect(\"shared:effect/nothing.fx\"); Entity@ box;"
                "void onEnter() { e.set(0, 1); @box = Space::spawn(Vec3()); box.shape(SolidBox, Red); box.effect(e);"
                "  Save::set(\"works\", e.works ? \"yes\" : \"no\"); Save::set(\"failed\", none.failed ? \"yes\" : \"no\"); }"
                "void draw(Canvas@ c) { c.design(1280, 720); Space::draw(c); Save::set(\"bloom\", c.bloom() ? \"yes\" : \"no\"); Save::set(\"effect\", c.effect(e) ? \"yes\" : \"no\"); } }");
    w.step(3);
    NX_EXPECT(!w.screens.failed());
    NX_EXPECT(saved(w, "works", "no") && saved(w, "failed", "yes") && saved(w, "bloom", "no") && saved(w, "effect", "no"));
}

NX_TEST(looksTurnColoursIntoOthers)
{
    ColorLook look;
    float c[3] = { 0.2f, 0.5f, 0.8f };
    look.apply(c);
    NX_EXPECT(fabsf(c[0] - 0.2f) < 1e-4f && fabsf(c[1] - 0.5f) < 1e-4f && fabsf(c[2] - 0.8f) < 1e-4f);
    NX_EXPECT(look.preset("noir") && !look.preset("nowhere"));
    float grey[3] = { 0.9f, 0.2f, 0.1f };
    look.apply(grey);
    NX_EXPECT(fabsf(grey[0] - grey[1]) < 1e-4f && fabsf(grey[1] - grey[2]) < 1e-4f);
    NX_EXPECT(look.preset("warm"));
    float warm[3] = { 0.5f, 0.5f, 0.5f };
    look.apply(warm);
    NX_EXPECT(warm[0] > warm[2]);

    // A table that swaps red and blue, two a side, with comments and a title.
    const char* cube = "# made by hand\nTITLE \"swap\"\nLUT_3D_SIZE 2\n\n0 0 0\n0 0 1\n0 1 0\n0 1 1\n1 0 0\n1 0 1\n1 1 0\n1 1 1\n";
    look.preset("none");
    NX_EXPECT(look.readCube(cube, strlen(cube)) && look.hasCube());
    float swapped[3] = { 0.75f, 0.5f, 0.25f };
    look.apply(swapped);
    NX_EXPECT(fabsf(swapped[0] - 0.25f) < 1e-4f && fabsf(swapped[1] - 0.5f) < 1e-4f && fabsf(swapped[2] - 0.75f) < 1e-4f);
    const char* broken = "LUT_3D_SIZE 2\n0 0 0\n1 1 1\n";
    NX_EXPECT(!look.readCube(broken, strlen(broken)) && look.hasCube());
    const char* flat = "LUT_1D_SIZE 2\n0 0 0\n1 1 1\n";
    NX_EXPECT(!look.readCube(flat, strlen(flat)));
    look.forgetCube();
    NX_EXPECT(!look.hasCube());
}

NX_TEST(looksAreLeftOutWhereColoursCantBeGraded)
{
    Rig w;
    openCode(w, "class S : Screen { Look@ look = Look(); Look@ dusk = Look(\"dusk\");"
                "void onEnter() { look.saturation = 0; Color c = look.apply(Color(1, 0, 0)); Save::set(\"grey\", abs(c.r - c.g) < 0.001 ? \"yes\" : \"no\");"
                "  Save::set(\"known\", look.preset(\"cold\") && !look.preset(\"nowhere\") ? \"yes\" : \"no\"); Save::set(\"loaded\", look.loaded ? \"yes\" : \"no\"); }"
                "void draw(Canvas@ c) { c.design(1280, 720); Save::set(\"graded\", c.grade(look, 0.5) ? \"yes\" : \"no\"); } }");
    w.step(3);
    NX_EXPECT(!w.screens.failed());
    NX_EXPECT(saved(w, "grey", "yes") && saved(w, "known", "yes") && saved(w, "loaded", "no") && saved(w, "graded", "no"));
}

NX_TEST(eachMachineSaysWhatItHas)
{
    Rig w;
    openCode(w, "class S : Screen { void onEnter() {"
                "  int here = (Xbox::available ? 1 : 0) + (Xbox360::available ? 1 : 0) + (XboxOne::available ? 1 : 0) + (Windows::available ? 1 : 0) + (Mac::available ? 1 : 0) + (Linux::available ? 1 : 0);"
                "  Save::set(\"here\", formatInt(here));"
                "  Save::set(\"named\", (Windows::available ? Windows::version + Windows::computer : Mac::available ? Mac::version : Linux::available ? Linux::distribution + Linux::kernel : \"x\") != \"\" ? \"yes\" : \"no\");"
                "  Save::set(\"elsewhere\", Xbox360::cpuTemperature == -1 && Xbox360::text(Xbox360::Text::Kernel) == \"\" && XboxOne::model == \"\" && !Xbox360::launch(\"nowhere\") ? \"yes\" : \"no\");"
                "  int battery = Windows::battery + Mac::battery + Linux::battery;"
                "  Save::set(\"battery\", battery >= -3 && battery <= 100 ? \"yes\" : \"no\"); }"
                "void draw(Canvas@ c) {} }");
    w.step(2);
    NX_EXPECT(!w.screens.failed());
    // Exactly one desktop, here.
    NX_EXPECT(saved(w, "here", "1") && saved(w, "named", "yes") && saved(w, "elsewhere", "yes") && saved(w, "battery", "yes"));
}

NX_TEST(menusAreDrawnByScript)
{
    // engine/menu.as draws the pause menu; the engine keeps what it does.
    Rig w;
    w.platform.extraPath = "engine/menu.as";
    w.platform.extraText = R"(
        void drawPause(Canvas@ c, const string &in title, const array<string> &in items, int chosen) { Save::set("menu", items[chosen] + " of " + items.length()); }
        void drawLoading(Canvas@ c, const string &in title, float seconds) {}
        void drawError(Canvas@ c, const string &in title, const string &in error, const array<string> &in items, int chosen) {}
    )";
    w.screens.init(w.services, "showcase", "main");
    w.step(5);
    w.press(Action::Menu);
    NX_EXPECT(w.screens.menuOpen());
    w.press(Action::Down);
    NX_EXPECT(saved(w, "menu", "Restart of 3"));  // Resume, Restart, Quit

    // One that breaks while drawing: from then on the menu is plain text, and it still works.
    w.screens.shutdown();
    w.platform.extraText = R"(
        void drawPause(Canvas@ c, const string &in title, const array<string> &in items, int chosen) { array<int> a; a[5] = 1; }
    )";
    w.screens.init(w.services, "showcase", "main");
    w.step(5);
    w.press(Action::Menu);
    w.press(Action::Menu);
    NX_EXPECT(!w.screens.menuOpen() && !w.screens.failed());

    // One that does not compile: plain text too.
    w.screens.shutdown();
    w.platform.extraText = "void drawPause(";
    w.screens.init(w.services, "showcase", "main");
    w.step(5);
    w.press(Action::Menu);
    NX_EXPECT(w.screens.menuOpen() && !w.screens.failed());
}

NX_TEST(ddsTexturesAreRead)
{
    // 6 by 5 in DXT5: 8 by 8 of blocks, four of sixteen bytes; then the same as a DX10 file's BC1, and refused kinds.
    std::vector<u8> file(128 + 64);
    memcpy(file.data(), "DDS ", 4);
    file[4] = 124;
    file[12] = 5;
    file[16] = 6;
    memcpy(file.data() + 84, "DXT5", 4);
    gpu::TextureData data;
    NX_EXPECT(isDdsTexture(file.data(), file.size()));
    NX_EXPECT(readDdsTexture(file.data(), file.size(), data) && data.width == 6 && data.height == 5 && data.fullWidth == 8 && data.fullHeight == 8 &&
              data.format == gpu::PixelFormat::Bc3 && data.pixels == file.data() + 128);
    NX_EXPECT(!readDdsTexture(file.data(), file.size() - 1, data));
    std::vector<u8> ten(148 + 32);
    memcpy(ten.data(), file.data(), 128);
    memcpy(ten.data() + 84, "DX10", 4);
    ten[128] = 71;
    NX_EXPECT(readDdsTexture(ten.data(), ten.size(), data) && data.format == gpu::PixelFormat::Bc1 && data.pixels == ten.data() + 148);
    ten[128] = 98;   // BC7: not here
    NX_EXPECT(!readDdsTexture(ten.data(), ten.size(), data));
    memcpy(file.data() + 84, "DXT3", 4);
    NX_EXPECT(!readDdsTexture(file.data(), file.size(), data));

    // As an asset, from its first bytes.
    Rig w;
    memcpy(file.data() + 84, "DXT5", 4);
    w.platform.extraPath = "showcase/x.dds";
    w.platform.extraText.assign(reinterpret_cast<const char*>(file.data()), file.size());
    Asset* t = w.assets.texture("showcase/x.dds");
    w.assets.finish();
    NX_EXPECT(t && t->ready && !t->failed && t->width == 6 && t->height == 5);
    w.assets.release(t);
}

NX_TEST(keysButtonsAndGestures)
{
    Input input;
    InputState state;
    const float dt = 1.0f / 60;
    const auto step = [&] { input.update(state, dt); state.settle(); };   // a frame, then the next one starts
    // A key and the side buttons: down and up, once each.
    state.keys[static_cast<size_t>(Key::K)] = true;
    state.mouseButtons[3] = true;
    step();
    NX_EXPECT(input.keyPressed(Key::K) && input.mousePressed(3) && !input.keyReleased(Key::K));
    step();
    NX_EXPECT(!input.keyPressed(Key::K) && !input.mousePressed(3));
    state.keys[static_cast<size_t>(Key::K)] = false;
    state.mouseButtons[3] = false;
    state.wheelX += 2;
    step();
    NX_EXPECT(input.keyReleased(Key::K) && input.mouseReleased(3) && input.wheelAcross() == 2);
    // A tap, then another there at once: a double.
    const auto tap = [&](float x, float y)
    {
        state.touch(1, x, y, true);
        step();
        step();
        state.touch(1, x, y, false);
        step();
    };
    tap(100, 100);
    NX_EXPECT(input.tapped() && !input.doubleTapped() && input.tapPlace().x == 100);
    tap(104, 102);
    NX_EXPECT(input.tapped() && input.doubleTapped());
    // A swipe: quickly a long way, to the right.
    state.touch(2, 100, 300, true);
    step();
    state.touch(2, 200, 305, true);
    step();
    state.touch(2, 300, 310, true);
    step();
    state.touch(2, 300, 310, false);
    step();
    NX_EXPECT(!input.tapped() && input.swiped().x == 200 && input.swiped().y == 10);
    // Held still: a long press, once.
    state.touch(3, 50, 50, true);
    bool pressed = false;
    int times = 0;
    for (int i = 0; i < 60; i++)
    {
        step();
        times += input.longPressed() ? 1 : 0;
        pressed = pressed || input.longPressed();
    }
    state.touch(3, 50, 50, false);
    step();
    NX_EXPECT(pressed && times == 1 && !input.tapped());
    // Two fingers: twice as far apart, and turned a quarter round.
    state.touch(4, 0, 0, true);
    state.touch(5, 100, 0, true);
    step();
    state.touch(4, 0, 0, true);
    state.touch(5, 0, 200, true);
    step();
    NX_EXPECT(fabsf(input.pinch() - 2) < 0.001f && fabsf(input.twist() - 90) < 0.01f && fabsf(input.twoFingerMove().x + 50) < 0.001f);
    state.touch(4, 0, 0, false);
    state.touch(5, 0, 0, false);
    step();
}

NX_TEST(inputIsRecordedAndReplayed)
{
    Input input;
    InputState state;
    const float dt = 1.0f / 60;
    input.update(state, dt);
    input.record();
    // Right held for two steps, a word typed, the wheel turned, a pad's stick pushed.
    state.keys[static_cast<size_t>(Key::Right)] = true;
    input.update(state, dt);
    state.type('h');
    state.type('i');
    state.wheel += 3;
    state.pads[0].connected = true;
    state.pads[0].leftX = 0.5f;
    input.update(state, dt);
    state.keys[static_cast<size_t>(Key::Right)] = false;
    input.update(state, dt);
    const std::string kept = input.stopRecording();
    NX_EXPECT(!input.recording() && kept.size() > 12);
    // Little-endian whatever made it, so it plays the same on the Xbox 360: a step's size, then three steps, the
    // first's keys first, Right held.
    const u32 stepBytes = static_cast<u32>(static_cast<u8>(kept[8])) | static_cast<u32>(static_cast<u8>(kept[9])) << 8 |
                          static_cast<u32>(static_cast<u8>(kept[10])) << 16 | static_cast<u32>(static_cast<u8>(kept[11])) << 24;
    const size_t right = static_cast<size_t>(Key::Right);
    NX_EXPECT(stepBytes > 0 && kept.size() == 12 + 3 * static_cast<size_t>(stepBytes) && ((static_cast<u8>(kept[12 + right / 8]) >> (right % 8)) & 1) == 1);
    // Played back while nothing is touched: the same, step by step.
    InputState idle;
    idle.wheel = 50;   // what the devices say now doesn't matter
    NX_EXPECT(input.replay(kept) && input.replaying());
    input.update(idle, dt);
    NX_EXPECT(input.held(Action::Right) && input.pressed(Action::Right));
    input.update(idle, dt);
    NX_EXPECT(input.held(Action::Right) && input.typedCount() == 2 && input.typed(0) == 'h' && input.wheel() == 3 && input.raw().pads[0].leftX == 0.5f);
    input.update(idle, dt);
    NX_EXPECT(input.released(Action::Right));
    input.update(idle, dt);
    NX_EXPECT(!input.replaying() && !input.held(Action::Right));
    NX_EXPECT(!input.replay("not one"));
}

NX_TEST(theEngineKeepsTheWindowAndTheGameTheRest)
{
    Rig r;
    r.platform.platformName = "Windows";
    r.net.setMeetingPlace("games.example.com");
    saveSettings(r.services, true);
    NX_EXPECT(strcmp(r.save.get("window.size", ""), "1280 720") == 0 && strcmp(r.save.get("window.place", ""), "100 80") == 0);
    NX_EXPECT(strcmp(r.save.get("window.fullscreen", ""), "0") == 0 && strcmp(r.save.get("window.vsync", ""), "1") == 0);
    NX_EXPECT(strcmp(r.save.get("meeting", ""), "") == 0);   // the game's to keep
    // Maximised: its size and place as they were before.
    r.platform.big = true;
    r.platform.x = 0;
    saveSettings(r.services, true);
    NX_EXPECT(strcmp(r.save.get("window.place", ""), "100 80") == 0 && strcmp(r.save.get("window.maximised", ""), "1") == 0);
    // Opened again as it was left.
    r.save.set("window.size", "800 600");
    r.save.set("window.place", "50 60");
    r.save.set("window.fullscreen", "1");
    r.save.set("window.vsync", "0");
    r.platform.big = false;
    loadSettings(r.services, true);
    NX_EXPECT(r.platform.width == 800 && r.platform.height == 600 && r.platform.x == 50 && r.platform.y == 60);
    NX_EXPECT(r.platform.big && r.platform.isFull && !windowWaits());
    // Not where no display is any more; nor in a run to repeat, nor on a console.
    r.platform.x = r.platform.y = 0;
    r.platform.seen = false;
    loadSettings(r.services, true);
    NX_EXPECT(r.platform.x == 0 && r.platform.y == 0);
    r.platform.seen = true;
    r.platform.isFull = false;
    loadSettings(r.services, false);
    NX_EXPECT(!r.platform.isFull);
    r.platform.platformName = "Xbox";
    loadSettings(r.services, true);
    NX_EXPECT(!r.platform.isFull);
    setWindowWaits(true);
}

NX_TEST(theSettingsFileHasEverySettingFromTheFirstRun)
{
    Rig r;
    r.platform.platformName = "Windows";
    r.save.set("volume", "0.50");
    loadSettings(r.services, true);
    // What was there stays; what wasn't is there now, as it starts.
    NX_EXPECT(strcmp(r.save.get("volume", ""), "0.50") == 0);
    NX_EXPECT(strcmp(r.save.get("gpu", "?"), "") == 0 && strcmp(r.save.get("rumble", ""), "1") == 0 && strcmp(r.save.get("stickPointer", ""), "0") == 0);
    NX_EXPECT(strcmp(r.save.get("window.vsync", ""), "1") == 0 && strcmp(r.save.get("window.fullscreen", ""), "0") == 0 && strcmp(r.save.get("volume2", ""), "1.00") == 0);
    NX_EXPECT(*r.save.get("bindings", "") != 0);
    setWindowWaits(true);
}

NX_TEST(screensForOtherMachinesAreLeftOut)
{
    NX_EXPECT(Screens::madeFor("xboxog", "Original Xbox") && !Screens::madeFor("xboxog", "Windows"));
    NX_EXPECT(Screens::madeFor("desktop", "Linux") && Screens::madeFor("desktop", "macOS") && !Screens::madeFor("desktop", "Xbox 360"));
    NX_EXPECT(Screens::madeFor("windows, xbox360", "Xbox 360") && Screens::madeFor("uwp,xboxone", "Xbox") && !Screens::madeFor("xboxone", "Windows UWP"));
    NX_EXPECT(!Screens::madeFor("", "Windows") && !Screens::madeFor("windowsx", "Windows"));
}
