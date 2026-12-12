#include "test.h"

#include <math.h>
#include "rig.h"

#include "assets/bitmap_font.h"
#include "assets/decode.h"
#include "input/pad_mapping.h"
#include "base/json_tree.h"

using namespace nx;
using namespace nx::test;

NX_TEST(assetsAreSharedAndKeptWarm)
{
    Rig w;
    const int before = w.platform.reads;
    Asset* a = w.assets.texture(kShip);
    Asset* b = w.assets.texture("showcase\\Parallax/./x/../asset//Ship.png");
    NX_EXPECT(a == b && a->refs == 2 && !a->ready && w.assets.pending() == 1);
    w.assets.finish();
    NX_EXPECT(a->ready && !a->failed && w.assets.pending() == 0);
    NX_EXPECT(a->width == 110 && a->height == 95);
    NX_EXPECT(w.platform.reads == before + 1);
    w.assets.release(a);
    w.assets.release(b);
    NX_EXPECT(w.assets.stats().inUse == 0 && w.assets.stats().warm == 1);
    Asset* again = w.assets.texture(kShip);
    NX_EXPECT(again == a && w.platform.reads == before + 1);
    w.assets.release(again);
    w.assets.trim();
    NX_EXPECT(w.assets.stats().warm == 0);
    NX_EXPECT(w.device->stats().textureBytes == 16 * 16 * 4 + 4 + 32 * 32 * 4);  // only the placeholders and the canvas's dot are left
}

NX_TEST(assetsStayWithinBudget)
{
    Rig w(5 * 1024 * 1024);
    Asset* stars = w.assets.texture(kStars);  // 4 MB
    w.assets.finish();
    w.assets.release(stars);
    NX_EXPECT(w.assets.stats().warm == 1);
    Asset* other = w.assets.texture("showcase/parallax/asset/stars2.png");  // another 4 MB
    w.assets.finish();
    NX_EXPECT(w.assets.stats().evictions == 1 && w.assets.stats().warm == 0);
    // Both in use is over budget, but neither may be taken away.
    Asset* back = w.assets.texture(kStars);
    w.assets.finish();
    NX_EXPECT(!back->failed && !other->failed && w.assets.stats().inUse == 2);
    NX_EXPECT(w.assets.stats().thrash == 1);
    w.assets.release(back);
    w.assets.release(other);
    NX_EXPECT(w.assets.stats().inUseBytes + w.assets.stats().warmBytes <= w.assets.budget(AssetType::Texture));
}

NX_TEST(badAssetsBecomePlaceholders)
{
    Rig w;
    for (const char* path : { "missing.png", "../../secret.png", "c:/windows/win.ini", "", "showcase/main/main.as" })
    {
        Asset* a = w.assets.texture(path);
        w.assets.finish();
        NX_EXPECT(a->failed && a->texture);
        const int reads = w.platform.reads;
        Asset* again = w.assets.texture(path);
        NX_EXPECT(again == a && w.platform.reads == reads);  // remembered, not looked for again
        w.assets.release(again);
        w.assets.release(a);
    }
    Asset* font = w.assets.font("showcase/main/main.as", 20);
    NX_EXPECT(font->failed);
    w.device->beginFrame({});
    w.canvas.begin();
    NX_EXPECT(w.canvas.text(*font, "nothing", 0, 0, {}) == 0);
    w.canvas.end();
    w.device->endFrame();
    w.assets.release(font);
}

NX_TEST(damagedFilesDontCrash)
{
    TestPlatform platform;
    for (const char* path : { kShip, "engine/freesans.sfn" })
    {
        FileData file;
        NX_EXPECT(platform.readFile(path, file, MemTag::General));
        u32 random = 12345;
        for (int round = 0; round < 60; round++)
        {
            u8* copy = static_cast<u8*>(memAlloc(file.size + 1, MemTag::General));
            memcpy(copy, file.data, file.size + 1);
            for (int i = 0; i < 8; i++)
            {
                random = random * 1664525 + 1013904223;
                // Image damage only: SSFN trusts its file, so fonts are cut short and no more.
                if (path == kShip)
                {
                    copy[random % file.size] = static_cast<u8>(random >> 24);
                }
            }
            const size_t size = round % 3 == 0 ? random % file.size : file.size;
            if (path == kShip)
            {
                u32 width, height;
                if (imageSize(copy, size, width, height) && gpu::validTextureSize(width, height))
                {
                    if (u8* pixels = decodeImage(copy, size, width, height))
                    {
                        freeImage(pixels);
                    }
                }
            }
            memFree(copy);
        }
    }
}

NX_TEST(fontsRender)
{
    Rig w;
    Asset* font = w.assets.font("engine/freesans.sfn", 32);
    NX_EXPECT(!font->failed && font->font != nullptr);
    if (font->font)
    {
        const Vec2 one = w.canvas.measure(*font, "i");
        const Vec2 wide = w.canvas.measure(*font, "W");
        const Vec2 two = w.canvas.measure(*font, "WW\nW");
        NX_EXPECT(one.x > 2 && wide.x > one.x * 2);
        NX_EXPECT(two.x == wide.x * 2 && two.y == wide.y * 2);
        NX_EXPECT(w.canvas.measure(*font, "\xC3\xA9").x > 5);          // an accented letter
        NX_EXPECT(w.canvas.measure(*font, "\xC3").x > 0);              // cut short
        NX_EXPECT(w.canvas.measure(*font, "\xF0\x9F\x98").x > 0);      // cut short
        NX_EXPECT(w.canvas.measure(*font, "\xFF\xFE\x80").x > 0);      // nonsense
        const Glyph& g = font->font->glyphs['A' - kFirstGlyph];
        NX_EXPECT(g.height > 10 && g.height < 32 && g.y < 0 && g.u1 > g.u0 && g.v1 > g.v0);
    }
    w.assets.release(font);
}

NX_TEST(kerningMovesLettersCloser)
{
    // FreeSans kerns only some Greek: Ό then Ή (U+038C, U+0389) are nearer than their advances say.
    Rig w;
    Asset* font = w.assets.font("engine/freesans.sfn", 48);
    if (font->font)
    {
        const FontData& f = *font->font;
        NX_EXPECT(f.kernings > 0 && kerningOf(f, 0x38C, 0x389) < 0 && kerningOf(f, 'A', 'V') == 0);
        const float a = w.canvas.measure(*font, "\xCE\x8C").x, b = w.canvas.measure(*font, "\xCE\x89").x;
        const float both = w.canvas.measure(*font, "\xCE\x8C\xCE\x89").x;
        NX_EXPECT(fabsf(both - (a + b + kerningOf(f, 0x38C, 0x389) * f.scale)) < 0.01f && both < a + b);
    }
    w.assets.release(font);

    // A BMFont's kerning lines.
    const char fnt[] =
        "common lineHeight=20 base=16 scaleW=64 scaleH=64 pages=1\n"
        "page id=0 file=\"x.png\"\n"
        "char id=65 x=0 y=0 width=8 height=10 xoffset=0 yoffset=6 xadvance=9 page=0\n"
        "char id=86 x=8 y=0 width=8 height=10 xoffset=0 yoffset=6 xadvance=9 page=0\n"
        "kernings count=1\n"
        "kerning first=65 second=86 amount=-2\n";
    FontData* parsed = create<FontData>(MemTag::UI);
    char page[64];
    u32 width = 0, height = 0;
    NX_EXPECT(parseBitmapFont(fnt, sizeof(fnt) - 1, *parsed, page, sizeof(page), width, height));
    NX_EXPECT(parsed->kernings == 1 && kerningOf(*parsed, 'A', 'V') == -2 && kerningOf(*parsed, 'V', 'A') == 0);
    freeExtras(*parsed, *w.device);
    destroy(parsed);
}

NX_TEST(pixelMapsKeepTheirAlpha)
{
    // cook font --edits of an A of 4 by 4 pixels, alone: its top half red, its bottom half red half see-through.
    static const u8 soft[] = {
        0x53, 0x46, 0x4e, 0x32, 0x61, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x04, 0x04, 0x03, 0x26, 0x00, 0x2e, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x55, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x03,
        0x03, 0x03, 0x87, 0x01, 0x87, 0x00, 0xc0, 0x40, 0x00, 0x01, 0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0x26, 0x00, 0x00, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe, 0xff, 0xfe, 0xff, 0xfe,
        0xff, 0xfe, 0xff, 0xc3, 0xbd, 0x00, 0x00, 0xff, 0x80, 0x00, 0x00, 0xff, 0xff, 0x32, 0x4e, 0x46, 0x53,
    };
    FontData* font = create<FontData>(MemTag::UI);
    FontImage image;
    NX_EXPECT(renderFont(soft, sizeof(soft), 8, *font, image));   // 8 the least ssfn draws: each of its pixels two by two
    NX_EXPECT(font->coloured);
    if (image.pixels)
    {
        const Glyph& a = font->glyphs['A' - kFirstGlyph];
        const u32 x = static_cast<u32>(a.u0 * static_cast<float>(image.width) + 0.5f), y = static_cast<u32>(a.v0 * static_cast<float>(image.height) + 0.5f);
        // Its 8 by 8 pixels, with a clear one round them in the atlas.
        const u8* top = image.pixels + (static_cast<size_t>(y + 1) * image.width + x + 1) * 4;
        const u8* bottom = image.pixels + (static_cast<size_t>(y + 8) * image.width + x + 1) * 4;
        NX_EXPECT(a.width == 10 && a.height == 10);
        NX_EXPECT(top[3] == 255 && top[0] == 255 && top[1] == 0 && top[2] == 0);
        NX_EXPECT(bottom[3] > 112 && bottom[3] < 144 && bottom[0] > 240 && bottom[1] < 16 && bottom[2] < 16);
        memFree(image.pixels);
    }
    destroy(font);
}

NX_TEST(charactersBeyondLatin1AreMadeWhenFirstUsed)
{
    Rig w;
    Asset* font = w.assets.font("engine/freesans.sfn", 24);
    NX_EXPECT(font->font && font->font->more && font->font->extras == nullptr);
    if (font->font)
    {
        // Nothing beyond Latin-1 is made until a text has it.
        w.canvas.measure(*font, "Hello, Wörld");
        NX_EXPECT(font->font->extras == nullptr);
        const float unknown = w.canvas.measure(*font, "?").x;
        const float omega = w.canvas.measure(*font, "\xCE\xA9").x;          // Ω
        NX_EXPECT(omega > 5 && omega != unknown && extraGlyph(*font->font, 0x3A9) != nullptr);
        NX_EXPECT(extraGlyph(*font->font, 0x3A9)->page == 1 && extraTexture(*font->font));
        // One the font hasn't is a '?', and isn't tried again.
        NX_EXPECT(w.canvas.measure(*font, "\xE6\x97\xA5").x == unknown);   // 日
        NX_EXPECT(extraGlyph(*font->font, 0x65E5) == nullptr);
        // Many, so the texture grows: those made before are still where they were.
        std::string many;
        for (u32 c = 0x410; c < 0x450; c++)   // Cyrillic capitals and small letters
        {
            many += static_cast<char>(0xC0 | (c >> 6));
            many += static_cast<char>(0x80 | (c & 0x3F));
        }
        for (u32 c = 0x391; c < 0x3CA; c++)   // Greek
        {
            many += static_cast<char>(0xC0 | (c >> 6));
            many += static_cast<char>(0x80 | (c & 0x3F));
        }
        const Glyph before = *extraGlyph(*font->font, 0x3A9);
        w.canvas.measure(*font, many.c_str());
        const Glyph* after = extraGlyph(*font->font, 0x3A9);
        NX_EXPECT(after && after->u0 == before.u0 && after->v1 > after->v0 && after->v1 <= before.v1);
        NX_EXPECT(extraGlyph(*font->font, 0x44F) && extraGlyph(*font->font, 0x3C9));
        w.assets.update();   // the texture it grew out of is let go
    }
    w.assets.release(font);
}

NX_TEST(richTextWrapsAsItsWordsDo)
{
    Rig w;
    Asset* font = w.assets.font("engine/freesans.sfn", 24);
    if (font->font)
    {
        const char* plain = "Some words, some of them bold and some of them coloured, wrapped to a narrow width.";
        const char* marked = "Some words, [b]some of them bold[/b] and [color=#ff8000]some of [u]them[/u] coloured[/color], wrapped to a [s]narrow[/s] width.";
        for (const float width : { 120.0f, 260.0f, 2000.0f })
        {
            NX_EXPECT(w.canvas.richHeight(*font, marked, width) == w.canvas.paragraphHeight(*font, plain, width));
        }
        // [[ is a bracket; tags it doesn't know, and a colour it can't read, stay as they were.
        NX_EXPECT(w.canvas.richHeight(*font, "[[b]", 2000) == w.canvas.paragraphHeight(*font, "[b]", 2000));
        NX_EXPECT(w.canvas.richHeight(*font, "[x] [color=nope]", 50) == w.canvas.paragraphHeight(*font, "[x] [color=nope]", 50));
        w.device->beginFrame({});
        w.canvas.begin();
        // Drawn, the height is the end less the start, which may round a little differently.
        NX_EXPECT(fabsf(w.canvas.rich(*font, marked, 10, 10, 200, { 1, 1, 1, 1 }) - w.canvas.paragraphHeight(*font, plain, 200)) < 0.01f);
        w.canvas.rich(*font, "[b][u][color=red]unclosed", 10, 10, 200, { 1, 1, 1, 1 });
        w.canvas.end();
        w.device->endFrame();
    }
    w.assets.release(font);
}

NX_TEST(picturesAreDrawnInto)
{
    Rig w;
    const size_t before = w.device->stats().textureBytes;
    Asset* picture = w.assets.target(64, 32);
    NX_EXPECT(picture && picture->ready && picture->width == 64 && w.device->stats().textureBytes > before);
    if (picture)
    {
        w.device->beginFrame({});
        w.canvas.begin();
        w.canvas.design(1280, 720);
        w.canvas.push();
        w.canvas.translate(100, 50);
        const Vec2 at = w.canvas.toDesign(500, 300);
        NX_EXPECT(w.canvas.beginTarget(*picture, { 0, 0, 0, 0 }));
        // Its own pixels, and nothing of the screen's.
        NX_EXPECT(w.canvas.width() == 64 && w.canvas.height() == 32 && w.canvas.inTarget());
        u32 width = 0, height = 0;
        w.device->size(width, height);
        NX_EXPECT(width == 64 && height == 32);
        w.canvas.rect(0, 0, 64, 32, { 1, 0, 0, 1 });
        NX_EXPECT(!w.canvas.beginTarget(*picture, { 0, 0, 0, 0 }));   // one at a time
        NX_EXPECT(!w.canvas.bloom(1, 0.5f, 1));                          // the screen's only
        w.canvas.endTarget();
        // Back as it was.
        const Vec2 again = w.canvas.toDesign(500, 300);
        NX_EXPECT(!w.canvas.inTarget() && w.canvas.width() == 1280 && w.canvas.height() == 720 && again.x == at.x && again.y == at.y);
        w.device->size(width, height);
        NX_EXPECT(width == 1280 && height == 720);
        w.canvas.image(*picture, 10, 10, 64, 32, { 1, 1, 1, 1 });
        w.canvas.pop();
        // One left open is closed at the end.
        NX_EXPECT(w.canvas.beginTarget(*picture, { 0, 0, 0, 1 }));
        w.canvas.end();
        NX_EXPECT(!w.canvas.inTarget());
        w.device->endFrame();
        w.assets.release(picture);
        NX_EXPECT(w.device->stats().textureBytes == before);           // gone when let go: nobody else can ask for it
    }
    NX_EXPECT(w.assets.target(0, 10) == nullptr);
}

NX_TEST(thinLettersAreNeverLost)
{
    // Drawn smaller than it was made, anything narrower than a pixel could fall between two.
    Rig w;
    for (const float scale : { 2.0f / 3, 1.0f, 1.5f })
    {
        w.assets.setFontScale(scale);
        for (const u32 size : { 16u, 18u, 22u, 24u })
        {
            Asset* font = w.assets.font("engine/freesans.sfn", size);
            NX_EXPECT(font->font != nullptr);
            for (const char c : { 'i', 'l', 'I', '.', '|' })
            {
                NX_EXPECT(font->font->glyphs[c - kFirstGlyph].width * font->font->scale * scale > 1);
            }
            w.assets.release(font);
        }
    }
}

NX_TEST(canvasBatches)
{
    Rig w;
    Asset* ship = w.assets.texture(kShip);
    Asset* stars = w.assets.texture(kStars);
    w.assets.finish();
    w.device->beginFrame({});
    w.canvas.begin();
    w.canvas.design(1280, 720);
    for (int i = 0; i < 500; i++)
    {
        w.canvas.push();
        w.canvas.rotate(static_cast<float>(i));
        w.canvas.image(*ship, 0, 0, 10, 10, { 1, 0, 0, 1 });
        w.canvas.pop();
    }
    w.canvas.end();
    NX_EXPECT(w.canvas.draws() == 1);
    w.device->endFrame();
    NX_EXPECT(w.device->stats().vertices == 3000);

    w.device->beginFrame({});
    w.canvas.begin();
    w.canvas.image(*ship, 0, 0, 10, 10, {});
    w.canvas.image(*stars, 0, 0, 10, 10, {});
    w.canvas.image(*ship, 0, 0, 10, 10, {});
    w.canvas.setBlend(gpu::Blend::Additive);
    w.canvas.image(*ship, 0, 0, 10, 10, {});
    w.canvas.clip(0, 0, 5, 5);
    w.canvas.image(*ship, 0, 0, 10, 10, {});
    w.canvas.end();
    w.device->endFrame();
    NX_EXPECT(w.canvas.draws() == 5 && w.device->stats().rejected == 0);

    // Far too much in one frame is left out, not written past the end.
    w.device->beginFrame({});
    w.canvas.begin();
    for (int i = 0; i < 200000; i++)
    {
        w.canvas.rect(0, 0, 1, 1, {});
    }
    for (int i = 0; i < 1000; i++)
    {
        w.canvas.push();
    }
    for (int i = 0; i < 1100; i++)
    {
        w.canvas.pop();
    }
    w.canvas.end();
    w.device->endFrame();
    NX_EXPECT(w.device->stats().vertices > gpu::kStreamVertices && w.device->stats().vertices <= gpu::kStreamVertices * gpu::kStreamChunks &&
              w.device->stats().rejected == 0);
    w.assets.release(ship);
    w.assets.release(stars);
}

NX_TEST(designFitsAnyScreen)
{
    Rig w;
    w.canvas.design(640, 480);  // on 1280 by 720: scale 1.5, with bars at the sides
    const Vec2 middle = w.canvas.toDesign(640, 360);
    NX_EXPECT(middle.x == 320 && middle.y == 240);
    const Vec2 corner = w.canvas.toDesign(160, 0);
    NX_EXPECT(corner.x == 0 && corner.y == 0);
}

NX_TEST(onScreenPadIsPadZero)
{
    Input input;
    input.setScreen(1600, 720);
    input.touchPad().setLayout(TouchLayout::Full);
    InputState s;
    // Not unless it is played on a touch device, touched or not.
    const TouchPad& pad = input.touchPad();
    s.touch(1, 800, 100, true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!pad.shown() && !pad.menuShown() && !input.raw().pads[0].connected && input.raw().touchCount == 1);
    // On one: drawn at once. A, low on the right: pad 0's A, and not a touch the game sees, nor the mouse's click a first
    // finger makes.
    input.touchPad().setTouchDevice(true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(pad.shown() && input.raw().touchCount == 1);
    const TouchPad::Control* a = nullptr;
    const TouchPad::Control* dpad = nullptr;
    for (u32 i = 0; i < pad.count(); i++)
    {
        a = pad.controls()[i].button == Button::A ? &pad.controls()[i] : a;
        dpad = pad.controls()[i].kind == TouchPad::Kind::Dpad ? &pad.controls()[i] : dpad;
    }
    NX_EXPECT(a && dpad && a->x > 800 && dpad->x < 800);
    s.touch(1, 800, 100, false);
    s.touch(2, a->x, a->y, true);
    s.mouseX = a->x;
    s.mouseY = a->y;
    s.mouseButtons[0] = true;
    s.hasMouse = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().pads[0].connected && input.raw().pads[0].down(Button::A) && input.raw().touchCount == 0 && !input.raw().mouseButtons[0]);
    NX_EXPECT(input.held(Action::Accept) && input.usingPad());
    // The d-pad, held above its middle and slid off it: still up, as the thumb keeps it.
    s.touch(2, a->x, a->y, false);
    s.touch(3, dpad->x, dpad->y - dpad->radius * 0.8f, true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().pads[0].down(Button::Up) && !input.raw().pads[0].down(Button::A));
    s.touch(3, dpad->x, dpad->y - dpad->radius * 3, true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().pads[0].down(Button::Up) && input.raw().touchCount == 0);
    // A key hides it; a real pad does too, and is pad 0 itself.
    s.touch(3, 0, 0, false);
    s.keys[static_cast<size_t>(Key::Space)] = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!pad.shown());
    s.keys[static_cast<size_t>(Key::Space)] = false;
    s.touch(4, 10, 10, true);
    s.pads[1].connected = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!pad.shown() && !input.raw().pads[0].connected && input.raw().touchCount == 1);
    // Off: no pad, but a button for the engine's menu, top right, which is Escape; and none if the game has its own.
    s.pads[1].connected = false;
    input.touchPad().setLayout(TouchLayout::Off);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!pad.shown() && pad.menuShown() && pad.count() == 1 && !input.raw().pads[0].connected);
    const TouchPad::Control& menu = pad.controls()[0];
    NX_EXPECT(menu.kind == TouchPad::Kind::Menu && menu.x > 1400 && menu.y < 100);
    s.touch(4, menu.x, menu.y, true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().keys[static_cast<size_t>(Key::Escape)] && input.raw().touchCount == 0 && pad.menuShown());
    s.touch(4, 0, 0, false);
    input.touchPad().setMenuButton(false);
    s.touch(5, 10, 10, true);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!pad.menuShown() && !input.raw().keys[static_cast<size_t>(Key::Escape)] && input.raw().touchCount == 1);
}

NX_TEST(stickMovesAPointer)
{
    Input input;
    input.setScreen(640, 480);
    InputState s;
    s.pads[0].connected = true;
    s.pads[0].leftX = 1;
    // Not unless the player chose it and the screen wants one: until then the stick moves.
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!input.stickPointing() && input.move().x > 0.9f);
    input.setStickPointer(true);
    input.setWantsPointer(true);
    for (int i = 0; i < 30; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
    }
    NX_EXPECT(input.stickPointing() && input.raw().hasMouse && input.raw().mouseX > 400 && input.raw().mouseX < 640 && input.move().x == 0);
    // A clicks, and is not also Accept.
    s.pads[0].leftX = 0;
    s.pads[0].buttons = 1u << static_cast<u32>(Button::A);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().mouseButtons[0] && !input.held(Action::Accept));
    // Kept on the screen.
    s.pads[0].leftX = 1;
    for (int i = 0; i < 300; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
    }
    NX_EXPECT(input.raw().mouseX <= 639);
    // A mouse that moves takes over.
    s.pads[0].leftX = 0;
    s.hasMouse = true;
    s.mouseX = 100;
    s.mouseY = 50;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.raw().mouseX == 100 && input.raw().mouseY == 50);
    input.setWantsPointer(false);
    s.pads[0].leftX = 1;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!input.stickPointing() && input.move().x > 0.9f);
}

NX_TEST(inputRumble)
{
    Input input;
    InputState s;
    s.pads[0].connected = s.pads[1].connected = true;
    input.update(s, 1.0f / 60);
    s.settle();
    float heavy = -1, light = -1;
    NX_EXPECT(!input.rumbleChanged(0, heavy, light));   // still, and the platform already knows
    input.rumble(-1, 0.8f, 0.3f, 0.5f);
    NX_EXPECT(input.rumbleChanged(0, heavy, light) && heavy == 0.8f && light == 0.3f);
    NX_EXPECT(!input.rumbleChanged(0, heavy, light));   // told once
    NX_EXPECT(input.rumbleChanged(1, heavy, light) && heavy == 0.8f);
    NX_EXPECT(!input.rumbleChanged(2, heavy, light));   // nothing there
    input.rumble(1, 2, -1, 1);                          // kept within 0 to 1
    NX_EXPECT(input.rumbleChanged(1, heavy, light) && heavy == 1 && light == 0);
    for (int i = 0; i < 40; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
    }
    NX_EXPECT(input.rumbleChanged(0, heavy, light) && heavy == 0 && light == 0);   // its half second is over
    NX_EXPECT(!input.rumbleChanged(1, heavy, light));                              // a second, not over yet
    input.setRumbleOn(false);
    NX_EXPECT(input.rumbleChanged(1, heavy, light) && heavy == 0);                 // the player said no
    input.setRumbleOn(true);
    input.stopRumble();
    NX_EXPECT(!input.rumbleChanged(1, heavy, light));

    // On a touch device the first player's rumbles with no pad there: the phone's own.
    Input phone;
    phone.touchPad().setTouchDevice(true);
    phone.update(InputState(), 1.0f / 60);
    phone.rumble(-1, 0.6f, 0, 0.5f);
    NX_EXPECT(phone.rumbleChanged(0, heavy, light) && heavy == 0.6f);
    NX_EXPECT(!phone.rumbleChanged(1, heavy, light));   // the others still need a pad
}

NX_TEST(inputActions)
{
    Input input;
    InputState s;
    s.keys[static_cast<size_t>(Key::Up)] = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.pressed(Action::Up) && input.held(Action::Up) && input.repeated(Action::Up) && input.move().y == -1);
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!input.pressed(Action::Up) && input.held(Action::Up) && !input.repeated(Action::Up));
    int repeats = 0;
    for (int i = 0; i < 60; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
        repeats += input.repeated(Action::Up);
    }
    NX_EXPECT(repeats >= 4 && repeats <= 6);
    input.consume();
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(!input.held(Action::Up));  // still down, so still ignored
    s = {};
    input.update(s, 1.0f / 60);
    s.settle();
    s.keys[static_cast<size_t>(Key::Up)] = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.pressed(Action::Up));

    // Holding Back reaches the menu; tapping it doesn't.
    s = {};
    s.pads[2].connected = true;
    s.pads[2].buttons = 1u << static_cast<u32>(Button::Back);
    for (int i = 0; i < 20; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
    }
    NX_EXPECT(!input.held(Action::Menu));
    for (int i = 0; i < 20; i++)
    {
        input.update(s, 1.0f / 60);
    s.settle();
    }
    NX_EXPECT(input.held(Action::Menu) && input.usingPad());

    s = {};
    s.keys[static_cast<size_t>(Key::Right)] = s.keys[static_cast<size_t>(Key::Down)] = true;
    input.update(s, 1.0f / 60);
    s.settle();
    NX_EXPECT(input.move().dot(input.move()) < 1.0001f);  // diagonals are no faster
    Action a;
    NX_EXPECT(Input::parse("fire", a) && a == Action::Fire && !Input::parse("nonsense", a));
}

NX_TEST(jsonReadsWhatItShouldAndNothingElse)
{
    // As game.json and screen.json are read: names at the top, with what is inside things passed over.
    const char* text = "{ \"skip\": { \"title\": [1, {\"x\": \"}\"}, true] }, \"title\": \"A \\\"b\\\" \\u00e9\\n\", \"order\": -12.5 }";
    JsonTree tree;
    NX_EXPECT(tree.parse(text, strlen(text)));
    const JsonTree::Value top = tree.root();
    NX_EXPECT(strcmp(top["title"].text(), "A \"b\" \xC3\xA9\n") == 0);
    NX_EXPECT(top["order"].isNumber() && top["order"].exact() == -12.5);
    NX_EXPECT(!top["order"].isString() && !top["title"].isNumber() && !top["none"].exists());
    for (const char* bad : { "", "{", "{\"a\"", "{\"a\":", "{\"a\":\"", "{\"a\":\"\\", "{\"a\":\"\\u12", "{\"b\":[[[[,\"a\":\"x\"}", "{\"b\":tru,\"a\":\"x\"}" })
    {
        JsonTree broken;
        NX_EXPECT(!broken.parse(bad, strlen(bad)) && !broken.root()["a"].isString());
    }
    std::string deep = "{\"b\":";
    deep.append(100000, '[');
    JsonTree tooDeep;
    NX_EXPECT(!tooDeep.parse(deep.c_str(), deep.size()) && !tooDeep.root()["a"].isString());
}

NX_TEST(everyScriptCallIsDescribed)
{
    Rig w;
    NX_EXPECT(w.ok && w.documented > 100);
}

NX_TEST(menuIsChosenWithAMouseOrFinger)
{
    Rig w;
    NX_EXPECT(w.screens.init(w.services, "showcase", "main"));
    w.step(5);
    w.press(Action::Accept);
    w.step(5);
    w.press(Action::Menu);
    NX_EXPECT(w.screens.menuOpen() && w.screens.depth() == 2);
    InputState& s = w.platform.state;
    s.hasMouse = true;
    // Off the items: nothing.
    s.mouseX = 640;
    s.mouseY = 100;
    s.mouseButtons[0] = true;
    w.step(2);
    s.mouseButtons[0] = false;
    w.step(2);
    NX_EXPECT(w.screens.menuOpen() && w.screens.depth() == 2);
    // Pressed and let go on Main menu, the third of three, drawn 720 high as engine/menu.as lays them out.
    s.mouseY = (720 - (110 + 3 * 62)) * 0.5f + 76 + 2 * 62 + 26;
    s.mouseButtons[0] = true;
    w.step(2);
    s.mouseButtons[0] = false;
    w.step(2);
    NX_EXPECT(!w.screens.menuOpen() && w.screens.depth() == 1 && strcmp(w.screens.current(), "main") == 0);
    s.hasMouse = false;
}

NX_TEST(screensOpenAndComeBack)
{
    Rig w;
    NX_EXPECT(w.screens.init(w.services, "showcase", "main"));
    w.step(5);
    NX_EXPECT(w.screens.depth() == 1 && !w.screens.failed());

    // As a player would: open the chosen tile, then come back through the menu.
    w.press(Action::Accept);
    NX_EXPECT(w.screens.depth() == 2 && strcmp(w.screens.current(), "shapes") == 0 && !w.screens.failed());
    w.step(5);
    w.press(Action::Menu);
    NX_EXPECT(w.screens.menuOpen());
    w.press(Action::Down);
    w.press(Action::Down);
    w.press(Action::Accept);
    NX_EXPECT(w.screens.depth() == 1 && !w.screens.menuOpen() && strcmp(w.screens.current(), "main") == 0);

    // Resume goes back to where it was.
    w.press(Action::Accept);
    w.press(Action::Menu);
    w.press(Action::Accept);
    NX_EXPECT(w.screens.depth() == 2 && !w.screens.menuOpen());

    // From home, the menu's last item quits.
    w.screens.home();
    w.step();
    w.press(Action::Menu);
    w.press(Action::Up);
    w.press(Action::Accept);
    NX_EXPECT(w.screens.quitRequested());
}

NX_TEST(brokenScreensDontStopTheApp)
{
    Rig w;
    NX_EXPECT(w.screens.init(w.services, "showcase", "main"));
    for (int fault = 0; fault < 4; fault++)
    {
        w.screens.push("faulty");
        w.step(2);
        for (int i = 0; i < fault; i++)
        {
            w.press(Action::Down);
        }
        NX_EXPECT(!w.screens.failed());
        w.press(Action::Accept);
        NX_EXPECT(w.screens.failed() && strstr(w.screens.error(), "faulty/main.as:") != nullptr);
        if (fault == 0)
        {
            w.press(Action::Accept);  // Try again
            NX_EXPECT(!w.screens.failed() && w.screens.depth() == 2);
            w.screens.home();
        }
        else
        {
            w.press(Action::Down);
            w.press(Action::Accept);  // Main menu
        }
        w.step(2);
        NX_EXPECT(w.screens.depth() == 1 && !w.screens.failed());
    }

    const struct { const char* code; const char* error; } cases[] = {
        { "class A : Screen { void update(float dt) { }", "main.as (1, 45): Expected '}'" },  // the first error, and where
        { "void nothing() {}", "implements Screen" },
        { "class A : Screen { A() { int z = 0; z = 1 / z; } }", "Divide by zero" },
        { "int z = 0; int bad = 1 / z; class A : Screen {}", "Divide by zero" },
        { "int forever() { while (true) {} return 0; } int bad = forever(); class A : Screen {}", "global variable" },
        { "class A : Screen { void onEnter() { while (true) {} } }", "endless loop" },
        { "class A : Screen { void onEnter() { Assets::texture(\"../x.png\"); } }", "asset:" },
        { "class A : Screen { void update(float dt) { Input::held(\"jump\"); } }", "no action called jump" },
        { "class A : Screen { void draw(Canvas@ c) { Texture@ t; c.image(t, 0, 0); } }", "null texture" },
    };
    for (const auto& c : cases)
    {
        w.platform.extraPath = "showcase/test/main.as";
        w.platform.extraText = c.code;
        const u32 known = w.screens.count();
        NX_EXPECT(known == 4);  // "test" has no screen.json, so it isn't offered
        w.screens.push("shapes");
        w.platform.extraPath = "showcase/shapes/main.as";
        w.step(3);
        NX_EXPECT(w.screens.failed() && strstr(w.screens.error(), c.error) != nullptr);
        if (!w.screens.failed() || strstr(w.screens.error(), c.error) == nullptr)
        {
            NX_ERROR("wanted '%s', got '%s'", c.error, w.screens.error());
        }
        w.screens.home();
        w.step(2);
        NX_EXPECT(w.screens.depth() == 1);
    }
}

NX_TEST(screensLeaveNothingBehind)
{
    Rig w;
    NX_EXPECT(w.screens.init(w.services, "showcase", "main"));
    w.step(5);
    size_t settled = 0;
    u32 loads = 0;
    for (int i = 0; i < 200; i++)
    {
        w.screens.push(i % 2 ? "shapes" : "blend");
        w.step(4);
        NX_EXPECT(!w.screens.failed());
        w.screens.home();
        w.step(2);
        if (i == 100)
        {
            settled = memStats(MemTag::Script).bytes;
            loads = w.assets.stats().loads;
        }
    }
    NX_EXPECT(memStats(MemTag::Script).bytes <= settled + 1024);
    NX_EXPECT(w.assets.stats().loads == loads);  // nothing read twice
}

NX_TEST(everythingIsGivenBack)
{
    const size_t before = memStatsTotal().count;
    {
        Rig w;
        w.screens.init(w.services, "showcase", "main");
        w.step(10);
        w.screens.push("blend");
        w.step(10);
    }
    NX_EXPECT(memStatsTotal().count == before);
}

NX_TEST(fingersComeAndGo)
{
    Input input;
    InputState s;
    s.touch(7, 10, 20, true);
    input.update(s, 0.016f);
    s.settle();
    NX_EXPECT(input.raw().touchCount == 1 && input.touchStarted(0));
    s.touch(9, 30, 40, true);
    s.touch(7, 12, 22, true);   // moved
    input.update(s, 0.016f);
    s.settle();
    NX_EXPECT(input.raw().touchCount == 2 && !input.touchStarted(0) && input.touchStarted(1));
    NX_EXPECT(input.raw().touches[0].x == 12 && input.raw().touches[1].id == 9);
    s.touch(7, 0, 0, false);    // the first lifted: the second is first now
    input.update(s, 0.016f);
    s.settle();
    NX_EXPECT(input.raw().touchCount == 1 && input.raw().touches[0].id == 9 && !input.touchStarted(0));
    for (u32 id = 100; id < 120; id++)
    {
        s.touch(id, 1, 1, true);
    }
    NX_EXPECT(s.touchCount == InputState::kTouches);
}
NX_TEST(quickTapSeenOnce)
{
    // Down and up between two frames: the frame sees it, as it does a quick key press, and the next doesn't.
    Input input;
    InputState s;
    s.touch(3, 5, 6, true);
    s.touch(3, 0, 0, false);
    input.update(s, 0.016f);
    NX_EXPECT(input.raw().touchCount == 1 && input.touchStarted(0) && input.raw().touches[0].x == 5);
    s.settle();
    input.update(s, 0.016f);
    NX_EXPECT(input.raw().touchCount == 0);
}

NX_TEST(padMappingsReadAndMap)
{
    PadMapping m;
    // A line for this system, and one for another, which is left out.
    char line[300];
    snprintf(line, sizeof(line), "03000000aaaa0000bbbb000001000000,Test Pad,a:b2,b:b0,start:b9,leftx:a0,lefty:a1~,righttrigger:a5,lefttrigger:+a4,dpup:h0.1,dpleft:-a2,platform:%s", padPlatform());
    NX_EXPECT(parsePadMapping(line, m) && !strcmp(m.name, "Test Pad"));
    NX_EXPECT(!parsePadMapping("03000000aaaa0000bbbb000001000000,Elsewhere,a:b0,platform:Nowhere", m));
    NX_EXPECT(!parsePadMapping("# a comment", m) && !parsePadMapping("short,Pad,a:b0", m));
    NX_EXPECT(addPadMappings(line) == 1);
    char guid[33];
    padGuid(3, 0xaaaa, 0xbbbb, 1, guid);
    NX_EXPECT(!strcmp(guid, "03000000aaaa0000bbbb000001000000"));
    padGuid(3, 0xaaaa, 0xbbbb, 7, guid);   // another version: found all the same
    const PadMapping* found = findPadMapping(guid);
    NX_EXPECT(found && !strcmp(found->name, "Test Pad"));
    RawPad raw;
    raw.buttons[2] = true;     // A
    raw.axes[0] = 1;           // right
    raw.axes[1] = 1;           // turned over: up, which is down to SDL, so down to the engine
    raw.axes[5] = 1;           // a whole axis: all the way
    raw.axes[4] = -1;          // half of one: none
    raw.axes[2] = -0.9f;       // the d-pad's left, from an axis
    raw.hats[0] = 1;
    const Gamepad pad = mapPad(*found, raw);
    NX_EXPECT(pad.down(Button::A) && !pad.down(Button::B) && pad.down(Button::Up) && pad.down(Button::Left) && !pad.down(Button::Start));
    NX_EXPECT(pad.leftX > 0.99f && pad.leftY > 0.99f && pad.rightTrigger > 0.99f && pad.leftTrigger == 0);
    // The engine's own: a PS4 pad's cross is A, its triangle Y.
    padGuid(3, 0x054c, 0x09cc, 0, guid);
    const PadMapping* ps4 = findPadMapping(guid);
#if defined(_WIN32)
    NX_EXPECT(ps4 && ps4->from[PadMapping::A].kind == 1 && ps4->from[PadMapping::A].index == 1 && ps4->from[PadMapping::Y].index == 3);
#else
    (void)ps4;
#endif
}
