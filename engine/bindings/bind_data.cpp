#include "assets/decode.h"
#include "bindings/script_refs.h"
#include "net/digest.h"
#include "platform/platform.h"
#include "save/save.h"

#include <atomic>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

// Pixels that scripts read and write, kept as PNGs; bytes squeezed, fingerprinted and written as text; and
// random numbers of their own, from a seed.
namespace nx
{
    struct Pixels
    {
        int refs = 1;
        u32 width = 0, height = 0;
        u8* rgba = nullptr;  // top row first
        Assets* assets = nullptr;
        Asset* texture = nullptr;  // made when it is first drawn
        bool changed = true;

        void addRef() { refs++; }
        void release()
        {
            if (--refs == 0)
            {
                memFree(rgba);
                if (texture)
                {
                    assets->release(texture);
                }
                destroy(this);
            }
        }
    };

    namespace
    {
        constexpr u32 kMostPixels = 2048;

        float clampFloat(float v, float low, float high) { return v < low ? low : v > high ? high : v; }
        u8 toByte(float v) { return static_cast<u8>(v <= 0 ? 0 : v >= 1 ? 255 : v * 255.0f + 0.5f); }

        Pixels* adopt(u8* rgba, u32 width, u32 height)
        {
            Pixels* p = create<Pixels>(MemTag::Script);
            if (p == nullptr)
            {
                memFree(rgba);
                return nullptr;
            }
            p->rgba = rgba;
            p->width = width;
            p->height = height;
            p->assets = services().assets;
            return p;
        }

        Pixels* makePixels(u32 width, u32 height, const Color& fill)
        {
            if (width == 0 || height == 0 || width > kMostPixels || height > kMostPixels)
            {
                scriptError("pixels are 1 to 2048 a side");
                return nullptr;
            }
            const size_t count = static_cast<size_t>(width) * height;
            u8* rgba = static_cast<u8*>(memAlloc(count * 4, MemTag::Script));
            if (rgba == nullptr)
            {
                scriptError("there isn't the memory for so many pixels");
                return nullptr;
            }
            const u8 c[4] = { toByte(fill.r), toByte(fill.g), toByte(fill.b), toByte(fill.a) };
            for (size_t i = 0; i < count; i++)
            {
                memcpy(rgba + i * 4, c, 4);
            }
            return adopt(rgba, width, height);
        }
        Pixels* makeClear(u32 width, u32 height) { return makePixels(width, height, Color{ 0, 0, 0, 0 }); }

        // "saved:shot.png" is a PNG kept with the saves, under the running screen's name.
        bool savedName(const Services& s, const std::string& name, std::string& out, const char* ending = ".png")
        {
            if (name.size() < 11 || name.compare(0, 6, "saved:") != 0 || name.compare(name.size() - 4, 4, ending) != 0)
            {
                return false;
            }
            const char* slash = strrchr(s.folder, '/');
            out = std::string(slash ? slash + 1 : s.folder) + ".";
            for (size_t i = 6; i < name.size(); i++)
            {
                const char c = name[i];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
                {
                    return false;
                }
                out += c;
            }
            return out.size() <= 40;
        }

        Pixels* loadPixels(const std::string& name)
        {
            Services& s = services();
            FileData file;
            std::string kept;
            const bool saved = name.compare(0, 6, "saved:") == 0;
            if (saved && !savedName(s, name, kept))
            {
                scriptError("saved pictures have short, plain names that end in .png (" + name + ")");
                return nullptr;
            }
            if (saved ? !s.platform->loadSave(kept.c_str(), file) : !readOwn(s, name.c_str(), file))
            {
                return nullptr;  // not there: the script can tell
            }
            u32 w = 0, h = 0;
            if (!imageSize(file.data, file.size, w, h) || w > kMostPixels || h > kMostPixels)
            {
                scriptError(name + " isn't a picture of up to 2048 pixels a side");
                return nullptr;
            }
            u8* rgba = decodeImage(file.data, file.size, w, h);
            if (rgba == nullptr)
            {
                scriptError(name + " can't be read as a picture");
                return nullptr;
            }
            return adopt(rgba, w, h);
        }

        Pixels* decodePixels(const std::string& file)
        {
            const u8* data = reinterpret_cast<const u8*>(file.data());
            u32 w = 0, h = 0;
            if (file.empty() || !imageSize(data, file.size(), w, h) || w > kMostPixels || h > kMostPixels)
            {
                return nullptr;
            }
            u8* rgba = decodeImage(data, file.size(), w, h);
            return rgba ? adopt(rgba, w, h) : nullptr;
        }

        u32 pixelWidth(const Pixels* p) { return p->width; }
        u32 pixelHeight(const Pixels* p) { return p->height; }
        bool inside(const Pixels* p, u32 x, u32 y) { return x < p->width && y < p->height; }

        Color pixelGet(u32 x, u32 y, const Pixels* p)
        {
            if (!inside(p, x, y))
            {
                return Color{ 0, 0, 0, 0 };
            }
            const u8* c = p->rgba + (static_cast<size_t>(y) * p->width + x) * 4;
            return Color{ c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f };
        }

        void pixelSet(u32 x, u32 y, const Color& color, Pixels* p)
        {
            if (inside(p, x, y))
            {
                u8* c = p->rgba + (static_cast<size_t>(y) * p->width + x) * 4;
                c[0] = toByte(color.r);
                c[1] = toByte(color.g);
                c[2] = toByte(color.b);
                c[3] = toByte(color.a);
                p->changed = true;
            }
        }

        void pixelFill(const Color& color, Pixels* p)
        {
            const u8 c[4] = { toByte(color.r), toByte(color.g), toByte(color.b), toByte(color.a) };
            const size_t count = static_cast<size_t>(p->width) * p->height;
            for (size_t i = 0; i < count; i++)
            {
                memcpy(p->rgba + i * 4, c, 4);
            }
            p->changed = true;
        }

        void pixelPaste(const Pixels* from, int x, int y, Pixels* p)
        {
            if (from == nullptr)
            {
                return;
            }
            for (u32 row = 0; row < from->height; row++)
            {
                const int ty = y + static_cast<int>(row);
                if (ty < 0 || ty >= static_cast<int>(p->height))
                {
                    continue;
                }
                const int x0 = x < 0 ? -x : 0;
                const int x1 = static_cast<int>(from->width) < static_cast<int>(p->width) - x ? static_cast<int>(from->width) : static_cast<int>(p->width) - x;
                if (x1 > x0)
                {
                    memmove(p->rgba + (static_cast<size_t>(ty) * p->width + x + x0) * 4, from->rgba + (static_cast<size_t>(row) * from->width + x0) * 4, static_cast<size_t>(x1 - x0) * 4);
                }
            }
            p->changed = true;
        }

        // --- Changed: made bigger or smaller, a part of it, turned, mirrored, blurred, drawn on ---

        // A blank one, of its own; null, and said why, if it can't be.
        Pixels* blankPixels(u32 width, u32 height)
        {
            if (width == 0 || height == 0 || width > 2048 || height > 2048)
            {
                scriptError("pixels are 1 to 2048 a side");
                return nullptr;
            }
            const size_t bytes = static_cast<size_t>(width) * height * 4;
            u8* rgba = static_cast<u8*>(memAlloc(bytes, MemTag::Script));
            if (rgba == nullptr)
            {
                scriptError("there isn't the memory for so many pixels");
                return nullptr;
            }
            memset(rgba, 0, bytes);
            return adopt(rgba, width, height);
        }

        // Smoothly between the four nearest, its edge on beyond it.
        void sample(const Pixels* p, float x, float y, float (&out)[4])
        {
            x = x < 0 ? 0 : x > static_cast<float>(p->width - 1) ? static_cast<float>(p->width - 1) : x;
            y = y < 0 ? 0 : y > static_cast<float>(p->height - 1) ? static_cast<float>(p->height - 1) : y;
            const u32 x0 = static_cast<u32>(x), y0 = static_cast<u32>(y);
            const u32 x1 = x0 + 1 < p->width ? x0 + 1 : x0, y1 = y0 + 1 < p->height ? y0 + 1 : y0;
            const float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
            for (u32 c = 0; c < 4; c++)
            {
                const auto at = [&](u32 px, u32 py) { return static_cast<float>(p->rgba[(static_cast<size_t>(py) * p->width + px) * 4 + c]); };
                const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
                const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
                out[c] = top + (bottom - top) * ty;
            }
        }

        Pixels* pixelResized(u32 width, u32 height, const Pixels* p)
        {
            Pixels* out = blankPixels(width, height);
            if (out == nullptr)
            {
                return nullptr;
            }
            // Each new pixel from where its middle falls; made much smaller, from a few of the old ones each.
            const float sx = static_cast<float>(p->width) / static_cast<float>(width), sy = static_cast<float>(p->height) / static_cast<float>(height);
            const u32 taps = sx > 2 || sy > 2 ? 3 : 1;
            for (u32 y = 0; y < height; y++)
            {
                for (u32 x = 0; x < width; x++)
                {
                    float sum[4] = {};
                    for (u32 j = 0; j < taps; j++)
                    {
                        for (u32 i = 0; i < taps; i++)
                        {
                            float c[4];
                            sample(p, (static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / static_cast<float>(taps)) * sx - 0.5f,
                                   (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / static_cast<float>(taps)) * sy - 0.5f, c);
                            for (u32 k = 0; k < 4; k++) sum[k] += c[k];
                        }
                    }
                    u8* to = out->rgba + (static_cast<size_t>(y) * width + x) * 4;
                    for (u32 k = 0; k < 4; k++) to[k] = static_cast<u8>(sum[k] / static_cast<float>(taps * taps) + 0.5f);
                }
            }
            return out;
        }

        Pixels* pixelPart(int x, int y, u32 width, u32 height, const Pixels* p)
        {
            Pixels* out = blankPixels(width, height);
            if (out == nullptr)
            {
                return nullptr;
            }
            for (u32 row = 0; row < height; row++)
            {
                for (u32 col = 0; col < width; col++)
                {
                    const int sx = x + static_cast<int>(col), sy = y + static_cast<int>(row);
                    if (sx >= 0 && sy >= 0 && sx < static_cast<int>(p->width) && sy < static_cast<int>(p->height))
                    {
                        memcpy(out->rgba + (static_cast<size_t>(row) * width + col) * 4, p->rgba + (static_cast<size_t>(sy) * p->width + static_cast<u32>(sx)) * 4, 4);
                    }
                }
            }
            return out;
        }

        Pixels* pixelTurned(int quarters, const Pixels* p)
        {
            const int q = ((quarters % 4) + 4) % 4;
            const u32 width = q % 2 ? p->height : p->width, height = q % 2 ? p->width : p->height;
            Pixels* out = blankPixels(width, height);
            if (out == nullptr)
            {
                return nullptr;
            }
            for (u32 y = 0; y < p->height; y++)
            {
                for (u32 x = 0; x < p->width; x++)
                {
                    // Clockwise, a quarter at a time.
                    u32 tx = x, ty = y;
                    if (q == 1) { tx = p->height - 1 - y; ty = x; }
                    else if (q == 2) { tx = p->width - 1 - x; ty = p->height - 1 - y; }
                    else if (q == 3) { tx = y; ty = p->width - 1 - x; }
                    memcpy(out->rgba + (static_cast<size_t>(ty) * width + tx) * 4, p->rgba + (static_cast<size_t>(y) * p->width + x) * 4, 4);
                }
            }
            return out;
        }

        void pixelFlip(bool across, Pixels* p)
        {
            for (u32 y = 0; y < (across ? p->height : p->height / 2); y++)
            {
                for (u32 x = 0; x < (across ? p->width / 2 : p->width); x++)
                {
                    u8* a = p->rgba + (static_cast<size_t>(y) * p->width + x) * 4;
                    u8* b = across ? p->rgba + (static_cast<size_t>(y) * p->width + (p->width - 1 - x)) * 4 : p->rgba + (static_cast<size_t>(p->height - 1 - y) * p->width + x) * 4;
                    u8 t[4];
                    memcpy(t, a, 4);
                    memcpy(a, b, 4);
                    memcpy(b, t, 4);
                }
            }
            p->changed = true;
        }

        // Three boxes across, then down: as a Gaussian blur so wide.
        void pixelBlur(float radius, Pixels* p)
        {
            const int r = static_cast<int>(radius / 1.7f + 0.5f);
            if (r < 1)
            {
                return;
            }
            const size_t count = static_cast<size_t>(p->width) * p->height;
            float* a = static_cast<float*>(memAlloc(count * 4 * sizeof(float), MemTag::Script));
            float* b = static_cast<float*>(memAlloc(count * 4 * sizeof(float), MemTag::Script));
            if (a == nullptr || b == nullptr)
            {
                memFree(a);
                memFree(b);
                scriptError("there isn't the memory to blur so many pixels");
                return;
            }
            for (size_t i = 0; i < count * 4; i++)
            {
                a[i] = static_cast<float>(p->rgba[i]);
            }
            const int w = static_cast<int>(p->width), h = static_cast<int>(p->height);
            for (int pass = 0; pass < 6; pass++)
            {
                const bool down = pass % 2 == 1;
                const int length = down ? h : w, lines = down ? w : h;
                for (int line = 0; line < lines; line++)
                {
                    const auto at = [&](int i) -> size_t
                    {
                        i = i < 0 ? 0 : i >= length ? length - 1 : i;
                        return (down ? static_cast<size_t>(i) * static_cast<size_t>(w) + static_cast<size_t>(line) : static_cast<size_t>(line) * static_cast<size_t>(w) + static_cast<size_t>(i)) * 4;
                    };
                    for (int c = 0; c < 4; c++)
                    {
                        float sum = 0;
                        for (int i = -r; i <= r; i++) sum += a[at(i) + static_cast<size_t>(c)];
                        for (int i = 0; i < length; i++)
                        {
                            b[at(i) + static_cast<size_t>(c)] = sum / static_cast<float>(2 * r + 1);
                            sum += a[at(i + r + 1) + static_cast<size_t>(c)] - a[at(i - r) + static_cast<size_t>(c)];
                        }
                    }
                }
                float* t = a;
                a = b;
                b = t;
            }
            for (size_t i = 0; i < count * 4; i++)
            {
                p->rgba[i] = static_cast<u8>(a[i] + 0.5f);
            }
            memFree(a);
            memFree(b);
            p->changed = true;
        }

        // A colour over a pixel, as much as its alpha and how much of the pixel it covers say.
        void blend(Pixels* p, int x, int y, const Color& color, float cover)
        {
            if (x < 0 || y < 0 || x >= static_cast<int>(p->width) || y >= static_cast<int>(p->height))
            {
                return;
            }
            u8* to = p->rgba + (static_cast<size_t>(y) * p->width + static_cast<u32>(x)) * 4;
            const float a = clampFloat(color.a * cover, 0, 1);
            const float was = static_cast<float>(to[3]) / 255.0f;
            const float out = a + was * (1 - a);
            const float c[3] = { color.r, color.g, color.b };
            for (u32 k = 0; k < 3; k++)
            {
                const float under = static_cast<float>(to[k]) / 255.0f;
                to[k] = toByte(out > 0 ? (c[k] * a + under * was * (1 - a)) / out : 0);
            }
            to[3] = toByte(out);
        }

        void pixelRect(float x, float y, float w, float h, const Color& color, Pixels* p)
        {
            for (int py = static_cast<int>(floorf(y)); py < static_cast<int>(ceilf(y + h)); py++)
            {
                for (int px = static_cast<int>(floorf(x)); px < static_cast<int>(ceilf(x + w)); px++)
                {
                    // How much of the pixel is inside, at the edges.
                    const float cx = fminf(static_cast<float>(px + 1), x + w) - fmaxf(static_cast<float>(px), x);
                    const float cy = fminf(static_cast<float>(py + 1), y + h) - fmaxf(static_cast<float>(py), y);
                    if (cx > 0 && cy > 0) blend(p, px, py, color, cx * cy);
                }
            }
            p->changed = true;
        }

        void pixelCircle(float x, float y, float radius, const Color& color, Pixels* p)
        {
            for (int py = static_cast<int>(floorf(y - radius)); py <= static_cast<int>(ceilf(y + radius)); py++)
            {
                for (int px = static_cast<int>(floorf(x - radius)); px <= static_cast<int>(ceilf(x + radius)); px++)
                {
                    const float dx = static_cast<float>(px) + 0.5f - x, dy = static_cast<float>(py) + 0.5f - y;
                    const float cover = clampFloat(radius - sqrtf(dx * dx + dy * dy) + 0.5f, 0, 1);
                    if (cover > 0) blend(p, px, py, color, cover);
                }
            }
            p->changed = true;
        }

        void pixelLine(float x0, float y0, float x1, float y1, const Color& color, float width, Pixels* p)
        {
            // Each pixel near it, by how far it is from the line, its ends round.
            const float half = fmaxf(width, 0.5f) * 0.5f;
            const float dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
            for (int py = static_cast<int>(floorf(fminf(y0, y1) - half - 1)); py <= static_cast<int>(ceilf(fmaxf(y0, y1) + half + 1)); py++)
            {
                for (int px = static_cast<int>(floorf(fminf(x0, x1) - half - 1)); px <= static_cast<int>(ceilf(fmaxf(x0, x1) + half + 1)); px++)
                {
                    const float cx = static_cast<float>(px) + 0.5f, cy = static_cast<float>(py) + 0.5f;
                    const float t = length2 > 0 ? clampFloat(((cx - x0) * dx + (cy - y0) * dy) / length2, 0, 1) : 0;
                    const float ex = x0 + dx * t - cx, ey = y0 + dy * t - cy;
                    const float cover = clampFloat(half - sqrtf(ex * ex + ey * ey) + 0.5f, 0, 1);
                    if (cover > 0) blend(p, px, py, color, cover);
                }
            }
            p->changed = true;
        }

        Pixels* pixelCopy(const Pixels* p)
        {
            const size_t bytes = static_cast<size_t>(p->width) * p->height * 4;
            u8* rgba = static_cast<u8*>(memAlloc(bytes, MemTag::Script));
            if (rgba == nullptr)
            {
                scriptError("there isn't the memory for so many pixels");
                return nullptr;
            }
            memcpy(rgba, p->rgba, bytes);
            return adopt(rgba, p->width, p->height);
        }

        // Their texture, sent again to the GPU when they have changed since it was last asked for. False where the GPU can't.
        bool uploadPixels(Pixels* p)
        {
            Assets& assets = *p->assets;
            if (p->texture == nullptr && (p->texture = assets.dynamicTexture(p->width, p->height)) == nullptr)
            {
                return false;
            }
            gpu::Device& device = assets.device();
            if (p->changed)
            {
                u32 pitch = 0;
                if (u8* memory = device.lockTexture(p->texture->texture, pitch))
                {
                    for (u32 y = 0; y < p->height; y++)
                    {
                        const u8* from = p->rgba + static_cast<size_t>(y) * p->width * 4;
                        u8* to = memory + static_cast<size_t>(y) * pitch;
                        for (u32 x = 0; x < p->width; x++)
                        {
                            to[x * 4 + 0] = from[x * 4 + 2];
                            to[x * 4 + 1] = from[x * 4 + 1];
                            to[x * 4 + 2] = from[x * 4 + 0];
                            to[x * 4 + 3] = from[x * 4 + 3];
                        }
                    }
                    device.unlockTexture(p->texture->texture);
                }
                else
                {
                    device.updateTexture(p->texture->texture, p->rgba);
                }
                p->changed = false;
            }
            return true;
        }

        // The picture a script made the pointer: the system's own where it can, else drawn by the engine.
        Pixels* g_pointerPixels = nullptr;
        i32 g_pointerHotX = 0, g_pointerHotY = 0;
        bool g_pointerNative = false;

        bool windowIcon(Pixels* p)
        {
            return p && p->width && p->height && p->width <= 256 && p->height <= 256 && services().platform->setIcon(p->rgba, p->width, p->height);
        }
        void windowPointerPicture(Pixels* p, int hotX, int hotY)
        {
            forgetPointerPicture();
            if (p == nullptr || p->width == 0 || p->height == 0 || p->width > 256 || p->height > 256)
            {
                return;
            }
            p->addRef();
            g_pointerPixels = p;
            g_pointerHotX = hotX < 0 ? 0 : hotX >= static_cast<int>(p->width) ? static_cast<int>(p->width) - 1 : hotX;
            g_pointerHotY = hotY < 0 ? 0 : hotY >= static_cast<int>(p->height) ? static_cast<int>(p->height) - 1 : hotY;
            g_pointerNative = services().platform->setPointerPicture(p->rgba, p->width, p->height, static_cast<u32>(g_pointerHotX), static_cast<u32>(g_pointerHotY));
            if (!g_pointerNative)
            {
                services().platform->hidePointer(true);
            }
        }

        // A texture of them, to draw.
        TextureRef* pixelTexture(Pixels* p)
        {
            if (!uploadPixels(p))
            {
                return nullptr;
            }
            Assets& assets = *p->assets;
            assets.addRef(p->texture);
            TextureRef* handle = create<TextureRef>(MemTag::Script);
            if (handle == nullptr)
            {
                assets.release(p->texture);
                return nullptr;
            }
            handle->asset = p->texture;
            handle->owner = &assets;
            handle->refs = 1;
            return handle;
        }

        std::string pixelPng(const Pixels* p)
        {
            size_t size = 0;
            u8* png = encodePng(p->rgba, p->width, p->height, size);
            std::string out(reinterpret_cast<const char*>(png), png ? size : 0);
            freeImage(png);
            return out;
        }

        bool pixelSave(const std::string& name, const Pixels* p)
        {
            Services& s = services();
            std::string kept;
            if (!savedName(s, name, kept))
            {
                scriptError("pictures are saved as saved:, then a short, plain name that ends in .png (" + name + ")");
                return false;
            }
            if (s.save->readOnly())
            {
                return true;
            }
            const std::string png = pixelPng(p);
            return !png.empty() && s.platform->writeSave(kept.c_str(), png.data(), png.size());
        }

        // --- Bytes ---

        std::string compressText(const std::string& text, int level)
        {
            size_t size = 0;
            u8* out = compressBytes(reinterpret_cast<const u8*>(text.data()), text.size(), size, level);
            std::string result(reinterpret_cast<const char*>(out), out ? size : 0);
            freeImage(out);
            return result;
        }

        std::string uncompressText(const std::string& text)
        {
            size_t size = 0;
            u8* out = uncompressBytes(reinterpret_cast<const u8*>(text.data()), text.size(), size);
            if (out == nullptr)
            {
                scriptError("that isn't what compress() makes");
                return std::string();
            }
            std::string result(reinterpret_cast<const char*>(out), size);
            freeImage(out);
            return result;
        }

        std::string hexOf(const u8* bytes, size_t count)
        {
            static const char kDigits[] = "0123456789abcdef";
            std::string out(count * 2, '0');
            for (size_t i = 0; i < count; i++)
            {
                out[i * 2] = kDigits[bytes[i] >> 4];
                out[i * 2 + 1] = kDigits[bytes[i] & 15];
            }
            return out;
        }

        std::string md5Text(const std::string& text) { u8 d[16]; md5(text.data(), text.size(), d); return hexOf(d, 16); }
        std::string sha1Text(const std::string& text) { u8 d[20]; sha1(text.data(), text.size(), d); return hexOf(d, 20); }
        std::string sha256Text(const std::string& text) { u8 d[32]; sha256(text.data(), text.size(), d); return hexOf(d, 32); }
        std::string hexText(const std::string& text) { return hexOf(reinterpret_cast<const u8*>(text.data()), text.size()); }

        int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

        std::string unhexText(const std::string& text)
        {
            std::string out;
            if (text.size() % 2 == 0)
            {
                out.resize(text.size() / 2);
                for (size_t i = 0; i < out.size(); i++)
                {
                    const int high = digit(text[i * 2]), low = digit(text[i * 2 + 1]);
                    if (high < 0 || low < 0)
                    {
                        out.clear();
                        break;
                    }
                    out[i] = static_cast<char>(high * 16 + low);
                }
                if (!out.empty() || text.empty())
                {
                    return out;
                }
            }
            scriptError("that isn't hex: pairs of 0 to 9 and a to f");
            return std::string();
        }

        const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        std::string base64Text(const std::string& text)
        {
            std::string out;
            out.reserve((text.size() + 2) / 3 * 4);
            const u8* b = reinterpret_cast<const u8*>(text.data());
            for (size_t i = 0; i < text.size(); i += 3)
            {
                const u32 n = (static_cast<u32>(b[i]) << 16) | (i + 1 < text.size() ? static_cast<u32>(b[i + 1]) << 8 : 0) | (i + 2 < text.size() ? b[i + 2] : 0);
                out += kBase64[(n >> 18) & 63];
                out += kBase64[(n >> 12) & 63];
                out += i + 1 < text.size() ? kBase64[(n >> 6) & 63] : '=';
                out += i + 2 < text.size() ? kBase64[n & 63] : '=';
            }
            return out;
        }

        std::string unbase64Text(const std::string& text)
        {
            std::string out;
            u32 bits = 0;
            int have = 0;
            bool padded = false;
            for (const char c : text)
            {
                if (c == '\r' || c == '\n' || c == ' ')
                {
                    continue;
                }
                if (c == '=')
                {
                    padded = true;
                    continue;
                }
                const char* at = c ? strchr(kBase64, c) : nullptr;
                // The web's kind, with - and _, too.
                const int value = at ? static_cast<int>(at - kBase64) : c == '-' ? 62 : c == '_' ? 63 : -1;
                if (value < 0 || padded)
                {
                    scriptError("that isn't base64");
                    return std::string();
                }
                bits = (bits << 6) | static_cast<u32>(value);
                have += 6;
                if (have >= 8)
                {
                    have -= 8;
                    out += static_cast<char>((bits >> have) & 255);
                }
            }
            return out;
        }

        // --- Random numbers of a script's own ---

        // xoshiro128**, seeded through splitmix: the same seed gives the same numbers on every machine.
        struct RandomRef
        {
            int refs = 1;
            u32 seed = 0;
            u32 s[4] = {};
            bool hasSpare = false;
            float spare = 0;

            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    destroy(this);
                }
            }

            void reseed(u32 value)
            {
                seed = value;
                u64 x = value;
                for (u32& part : s)
                {
                    x += 0x9E3779B97F4A7C15ull;
                    u64 z = x;
                    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
                    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
                    part = static_cast<u32>((z ^ (z >> 31)) >> 16);
                }
                hasSpare = false;
            }

            u32 next()
            {
                const u32 result = rotate(s[1] * 5, 7) * 9;
                const u32 t = s[1] << 9;
                s[2] ^= s[0];
                s[3] ^= s[1];
                s[1] ^= s[2];
                s[0] ^= s[3];
                s[2] ^= t;
                s[3] = rotate(s[3], 11);
                return result;
            }
            static u32 rotate(u32 x, int k) { return (x << k) | (x >> (32 - k)); }

            float unit() { return static_cast<float>(next() >> 8) / 16777216.0f; }
        };

        RandomRef* makeRandom(u32 seed)
        {
            RandomRef* r = create<RandomRef>(MemTag::Script);
            if (r)
            {
                r->reseed(seed);
            }
            return r;
        }
        // In a thread, which has no shared generator: from the clock and a count.
        RandomRef* makeRandomOwn()
        {
            static std::atomic<u32> made{ 0 };
            return makeRandom(static_cast<u32>(reinterpret_cast<uintptr_t>(&made)) ^ (++made * 2654435761u) ^ static_cast<u32>(clock()));
        }

        RandomRef* makeRandomAny()
        {
            u32& g = services().random;
            g ^= g << 13;
            g ^= g >> 17;
            g ^= g << 5;
            return makeRandom(g);
        }

        float randomUnit(RandomRef* r) { return r->unit(); }
        float randomBetween(float low, float high, RandomRef* r) { return low + (high - low) * r->unit(); }
        int randomWhole(int low, int high, RandomRef* r)
        {
            if (high <= low)
            {
                return low;
            }
            const u64 span = static_cast<u64>(static_cast<i64>(high) - low) + 1;
            return static_cast<int>(low + static_cast<i64>(r->next() % span));
        }

        // Box and Muller's way: two at a time, the second kept for next time.
        float normalOf(float (*unit)(void*), void* from, bool& hasSpare, float& spare, float mean, float deviation)
        {
            if (hasSpare)
            {
                hasSpare = false;
                return mean + spare * deviation;
            }
            float u = 0;
            while (u <= 1e-7f)
            {
                u = unit(from);
            }
            const float v = unit(from);
            const float radius = sqrtf(-2.0f * logf(u));
            spare = radius * sinf(6.2831853f * v);
            hasSpare = true;
            return mean + radius * cosf(6.2831853f * v) * deviation;
        }

        float randomNormal(float mean, float deviation, RandomRef* r)
        {
            return normalOf([](void* p) { return static_cast<RandomRef*>(p)->unit(); }, r, r->hasSpare, r->spare, mean, deviation);
        }
        u32 randomSeed(const RandomRef* r) { return r->seed; }
        void randomSetSeed(u32 seed, RandomRef* r) { r->reseed(seed); }

        std::string randomState(const RandomRef* r) { return hexOf(reinterpret_cast<const u8*>(r->s), sizeof(r->s)); }
        void randomSetState(const std::string& text, RandomRef* r)
        {
            const std::string bytes = text.size() == sizeof(r->s) * 2 ? unhexText(text) : std::string();
            if (bytes.size() != sizeof(r->s))
            {
                scriptError("that isn't the state of a Random");
                return;
            }
            memcpy(r->s, bytes.data(), sizeof(r->s));
            r->hasSpare = false;
        }

        // The shared one's.
        bool g_hasSpare = false;
        float g_spare = 0;
        float sharedUnit(void*)
        {
            u32& g = services().random;
            g ^= g << 13;
            g ^= g >> 17;
            g ^= g << 5;
            return static_cast<float>(g >> 8) / 16777216.0f;
        }
        float sharedNormal(float mean, float deviation) { return normalOf(sharedUnit, nullptr, g_hasSpare, g_spare, mean, deviation); }
    }

    Pixels* takeScreenshot()
    {
        gpu::Device& device = *services().device;
        u32 w = 0, h = 0;
        device.size(w, h);
        const size_t bytes = static_cast<size_t>(w) * h * 4;
        u8* rgba = bytes ? static_cast<u8*>(memAlloc(bytes, MemTag::Script)) : nullptr;
        if (rgba == nullptr || !device.capture(rgba, bytes))
        {
            memFree(rgba);
            return nullptr;
        }
        return adopt(rgba, w, h);
    }


    bool savedFileName(const std::string& name, const char* ending, std::string& kept)
    {
        return savedName(services(), name, kept, ending);
    }

    Pixels* pixelsFromRgba(const u8* rgba, u32 width, u32 height)
    {
        const size_t bytes = static_cast<size_t>(width) * height * 4;
        u8* copy = static_cast<u8*>(memAlloc(bytes, MemTag::Script));
        if (copy == nullptr)
        {
            return nullptr;
        }
        memcpy(copy, rgba, bytes);
        return adopt(copy, width, height);
    }

    bool pixelsOf(const Pixels* p, const u8*& rgba, u32& width, u32& height)
    {
        if (p == nullptr || p->rgba == nullptr)
        {
            return false;
        }
        rgba = p->rgba;
        width = p->width;
        height = p->height;
        return true;
    }

    Pixels* readPicture(const TextureRef* picture)
    {
        gpu::Device& device = *services().device;
        if (picture == nullptr || picture->asset == nullptr || !picture->asset->texture)
        {
            return nullptr;
        }
        const gpu::TextureInfo info = device.textureInfo(picture->asset->texture);
        const size_t bytes = static_cast<size_t>(info.width) * info.height * 4;
        u8* rgba = bytes ? static_cast<u8*>(memAlloc(bytes, MemTag::Script)) : nullptr;
        if (rgba == nullptr || !device.readTarget(picture->asset->texture, rgba, bytes))
        {
            memFree(rgba);
            return nullptr;
        }
        return adopt(rgba, info.width, info.height);
    }

    void forgetPointerPicture()
    {
        if (g_pointerPixels)
        {
            if (g_pointerNative)
            {
                services().platform->setPointerPicture(nullptr, 0, 0, 0, 0);
            }
            else
            {
                services().platform->hidePointer(false);
            }
            g_pointerPixels->release();
            g_pointerPixels = nullptr;
        }
    }

    const Asset* drawnPointer(i32& hotX, i32& hotY)
    {
        if (g_pointerPixels == nullptr || g_pointerNative || !uploadPixels(g_pointerPixels))
        {
            return nullptr;
        }
        hotX = g_pointerHotX;
        hotY = g_pointerHotY;
        return g_pointerPixels->texture;
    }

    void bindData(Binder& b)
    {
        b.section("Pixels", "Pictures as colours that a script reads and writes, one pixel at a time: made, loaded, drawn and saved.");
        b.refType("Pixels", 0, "A picture held as its pixels, from the top left, up to 2048 a side.");
        b.behaviour(asBEHAVE_FACTORY, "Pixels@ f(uint width, uint height)", NX_FN(makeClear));
        b.behaviour(asBEHAVE_FACTORY, "Pixels@ f(uint width, uint height, const Color &in fill)", NX_FN(makePixels));
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(Pixels, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(Pixels, release));
        b.method("uint get_width() const property", NX_OBJ_LAST(pixelWidth), "Across.");
        b.method("uint get_height() const property", NX_OBJ_LAST(pixelHeight), "Down.");
        b.method("Color get(uint x, uint y) const", NX_OBJ_LAST(pixelGet), "One pixel's colour; see-through black outside.");
        b.method("void set(uint x, uint y, const Color &in color)", NX_OBJ_LAST(pixelSet), "Changes one; nothing outside.");
        b.method("void fill(const Color &in color)", NX_OBJ_LAST(pixelFill), "Every one the same.");
        b.method("void paste(const Pixels@+ from, int x, int y)", NX_OBJ_LAST(pixelPaste), "Another's pixels over these, its top left at x, y, as they are: what is see-through in it is see-through here.");
        b.method("Pixels@ copy() const", NX_OBJ_LAST(pixelCopy), "Another the same, of its own.");
        b.method("Pixels@ resized(uint width, uint height) const", NX_OBJ_LAST(pixelResized), "Another, bigger or smaller, smoothly: up to 2048 a side.");
        b.method("Pixels@ part(int x, int y, uint width, uint height) const", NX_OBJ_LAST(pixelPart), "Another of a part of it, its top left at x, y; what is outside it clear.");
        b.method("Pixels@ turned(int quarters) const", NX_OBJ_LAST(pixelTurned), "Another, turned a quarter clockwise so many times: -1 is a quarter the other way.");
        b.method("void flip(bool across = true)", NX_OBJ_LAST(pixelFlip), "Mirrored, left for right; or top for bottom.");
        b.method("void blur(float radius)", NX_OBJ_LAST(pixelBlur), "Softened, about so many pixels each way.");
        b.method("void rect(float x, float y, float width, float height, const Color &in color)", NX_OBJ_LAST(pixelRect), "A rectangle drawn over it, by the colour's alpha, its edges smooth.");
        b.method("void circle(float x, float y, float radius, const Color &in color)", NX_OBJ_LAST(pixelCircle), "A filled circle drawn over it, its edge smooth.");
        b.method("void line(float x0, float y0, float x1, float y1, const Color &in color, float width = 1)", NX_OBJ_LAST(pixelLine), "A line drawn over it, so wide, its ends round.");
        b.method("Texture@ get_texture() property", NX_OBJ_LAST(pixelTexture), "To draw them: the same texture each time, sent to the GPU again if a pixel has changed since it was last asked for. Change many, then draw. Null where the GPU can't.");
        b.method("string png() const", NX_OBJ_LAST(pixelPng), "As a PNG file, in a string: to send, or to keep in a save.");
        b.method("bool save(const string &in name)", NX_OBJ_LAST(pixelSave), "Keeps them as a PNG with the saves: `saved:` and a short, plain name that ends in .png. Assets::pixels reads it back. On a computer it is a file in the saves' folder. False if it couldn't be.");
        b.names("Window");
        b.function("bool icon(Pixels@+ picture)", NX_FN(windowIcon), "The game's own picture for its window, on its title and in the task bar, or the Dock on macOS: 256 pixels a side at most. False where it can't be.");
        b.function("void pointerPicture(Pixels@+ picture, int hotX = 0, int hotY = 0)", NX_FN(windowPointerPicture), "A picture as the pointer, up to 256 pixels a side, the point it points with at hotX, hotY from its top left: the system's own pointer on Windows and macOS, drawn by the engine elsewhere and on a console. Null, or choosing a pointer, goes back to the shapes.");
        b.names("Assets");
        b.function("Pixels@ pixelsFrom(const string &in file)", NX_FN(decodePixels), "A picture's pixels from the bytes of a PNG, JPEG, TGA, BMP or GIF: from a Zip, the web or a save. Null if they aren't one, of up to 2048 pixels a side.");
        b.function("Pixels@ readPicture(Texture@+ picture)", NX_FN(readPicture), "A picture drawn into, as pixels: to look at, change, draw elsewhere or save. Not while it is being drawn into. Null where the GPU can't read one back (the Xbox 360), or for a picture that isn't one to draw into.");
        b.function("Pixels@ pixels(const string &in name)", NX_FN(loadPixels), "A picture's pixels, read now: `asset:`, `shared:`, `engine:` or `own:`, or `saved:` for one that Pixels.save kept. Null if there is none.");
        b.names("");

        bindBytes(b, false);
    }

    void bindBytes(Binder& b, bool thread)
    {
        b.section("Data", "Bytes in strings: squeezed, fingerprinted, and written as text. A string can hold any bytes.");
        b.names("Data");
        b.function("string compress(const string &in bytes, int level = 6)", NX_FN(compressText), "Smaller, in zlib's format, which most languages can read: level 1 is quickest, 9 smallest.");
        b.function("string uncompress(const string &in bytes)", NX_FN(uncompressText), "As it was before compress(), or what zlib made.");
        b.function("string md5(const string &in bytes)", NX_FN(md5Text), "A fingerprint, as 32 hex digits: the same bytes give the same one. For telling whether a file has changed, not for secrets.");
        b.function("string sha1(const string &in bytes)", NX_FN(sha1Text), "The same, 40 digits.");
        b.function("string sha256(const string &in bytes)", NX_FN(sha256Text), "The same, 64 digits, and hard to forge.");
        b.function("string base64(const string &in bytes)", NX_FN(base64Text), "Any bytes as letters, digits, + and /: for JSON, the web, or copying by hand.");
        b.function("string unbase64(const string &in text)", NX_FN(unbase64Text), "The bytes again; the web's kind, with - and _, too.");
        b.function("string hex(const string &in bytes)", NX_FN(hexText), "Each byte as two hex digits.");
        b.function("string unhex(const string &in text)", NX_FN(unhexText), "The bytes again.");
        b.names("");
        bindPacking(b);

        b.section("Random", "Random numbers of a script's own, from a seed: the same seed gives the same numbers, in the same order, on every machine. For worlds made from a number, replays, and dealing the same cards twice.");
        b.refType("Random", 0, "A generator of its own.");
        if (thread)
        {
            b.behaviour(asBEHAVE_FACTORY, "Random@ f()", NX_FN(makeRandomOwn));
        }
        else
        {
            b.behaviour(asBEHAVE_FACTORY, "Random@ f()", NX_FN(makeRandomAny));
        }
        b.behaviour(asBEHAVE_FACTORY, "Random@ f(uint seed)", NX_FN(makeRandom));
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(RandomRef, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(RandomRef, release));
        b.method("float random()", NX_OBJ_LAST(randomUnit), "From 0 up to 1.");
        b.method("float random(float low, float high)", NX_OBJ_LAST(randomBetween), "Between two numbers.");
        b.method("int randomInt(int low, int high)", NX_OBJ_LAST(randomWhole), "A whole number from low to high, including both.");
        b.method("float normal(float mean = 0, float deviation = 1)", NX_OBJ_LAST(randomNormal), "Mostly near the mean and seldom far from it, in a bell curve: about two in three within one deviation. For heights, aim, damage that varies.");
        b.method("uint get_seed() const property", NX_OBJ_LAST(randomSeed), "What it started from.");
        b.method("void set_seed(uint) property", NX_OBJ_LAST(randomSetSeed), "Starts again from a seed.");
        b.method("string get_state() const property", NX_OBJ_LAST(randomState), "Where it has got to, as text, to keep in a save.");
        b.method("void set_state(const string &in) property", NX_OBJ_LAST(randomSetState), "Goes on from where it had got to.");
        if (!thread)
        {
            b.function("float randomNormal(float mean = 0, float deviation = 1)", NX_FN(sharedNormal), "From the shared generator, as Random.normal.");
        }
    }
}
