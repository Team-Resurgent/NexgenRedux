#include "assets/decode.h"
#include "assets/third_party.h"
#include "base/endian.h"
#include "base/log.h"

#include <string.h>

// The third-party libraries allocate through these, so their memory is counted too.
extern "C" void* nxDecodeRealloc(void* old, size_t oldSize, size_t size)
{
    void* memory = size ? nx::memAlloc(size, nx::MemTag::Texture) : nullptr;
    if (old && memory)
    {
        memcpy(memory, old, oldSize < size ? oldSize : size);
    }
    if (old && (memory || size == 0))
    {
        nx::memFree(old);
    }
    return memory;
}

extern "C" void nxDecodeFree(void* memory)
{
    nx::memFree(memory);
}

namespace nx
{
    bool imageSize(const u8* data, size_t size, u32& width, u32& height)
    {
        int w = 0, h = 0, channels = 0;
        if (size == 0 || size > 0x7FFFFFFF || !nx_stbi_info(data, static_cast<int>(size), &w, &h, &channels) || w <= 0 || h <= 0)
        {
            return false;
        }
        width = static_cast<u32>(w);
        height = static_cast<u32>(h);
        return true;
    }

    u8* decodeImage(const u8* data, size_t size, u32& width, u32& height)
    {
        int w = 0, h = 0, channels = 0;
        u8* pixels = size <= 0x7FFFFFFF ? nx_stbi_load(data, static_cast<int>(size), &w, &h, &channels, 4) : nullptr;
        width = static_cast<u32>(w);
        height = static_cast<u32>(h);
        return pixels;
    }

    void freeImage(u8* pixels)
    {
        nxDecodeFree(pixels);
    }

    u8* encodePng(const u8* rgba, u32 width, u32 height, size_t& size)
    {
        int written = 0;
        u8* png = rgba && width && height && width <= 8192 && height <= 8192 ? nx_png_write(rgba, static_cast<int>(width), static_cast<int>(height), &written) : nullptr;
        size = png ? static_cast<size_t>(written) : 0;
        return png;
    }

    u8* compressBytes(const u8* data, size_t size, size_t& outSize, int level)
    {
        int written = 0;
        u8* out = size <= 0x3FFFFFFF ? nx_zlib_compress(data, static_cast<int>(size), &written, level < 1 ? 1 : level > 9 ? 9 : level) : nullptr;
        outSize = out ? static_cast<size_t>(written) : 0;
        return out;
    }

    u8* uncompressBytes(const u8* data, size_t size, size_t& outSize)
    {
        int written = 0;
        u8* out = data && size && size <= 0x3FFFFFFF ? nx_zlib_uncompress(data, static_cast<int>(size), &written) : nullptr;
        outSize = out ? static_cast<size_t>(written) : 0;
        return out;
    }

    u8* deflateBytes(const u8* data, size_t size, size_t& outSize, int level)
    {
        // zlib's format is two bytes, the deflate, and four of its check after.
        size_t zlib = 0;
        u8* out = compressBytes(data, size, zlib, level);
        if (out == nullptr || zlib < 6)
        {
            freeImage(out);
            outSize = 0;
            return nullptr;
        }
        memmove(out, out + 2, zlib - 6);
        outSize = zlib - 6;
        return out;
    }

    u8* inflateBytes(const u8* data, size_t size, size_t& outSize)
    {
        int written = 0;
        u8* out = data && size && size <= 0x3FFFFFFF ? nx_inflate_raw(data, static_cast<int>(size), &written) : nullptr;
        outSize = out ? static_cast<size_t>(written) : 0;
        return out;
    }

    u32 crc32Of(const u8* data, size_t size, u32 crc)
    {
        struct Table
        {
            u32 entries[256];
            Table()
            {
                for (u32 i = 0; i < 256; i++)
                {
                    u32 c = i;
                    for (int k = 0; k < 8; k++)
                    {
                        c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    }
                    entries[i] = c;
                }
            }
        };
        static const Table table;  // made once, safely, by whichever thread is first
        crc = ~crc;
        for (size_t i = 0; i < size; i++)
        {
            crc = table.entries[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        }
        return ~crc;
    }

    bool cutGlyph(NxFont* source, u32 code, u8* scratch, u32 cell, GlyphCut& cut)
    {
        // As UTF-8.
        char text[5] = {};
        if (code < 0x80)
        {
            text[0] = static_cast<char>(code);
        }
        else if (code < 0x800)
        {
            text[0] = static_cast<char>(0xC0 | (code >> 6));
            text[1] = static_cast<char>(0x80 | (code & 0x3F));
        }
        else if (code < 0x10000)
        {
            text[0] = static_cast<char>(0xE0 | (code >> 12));
            text[1] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            text[2] = static_cast<char>(0x80 | (code & 0x3F));
        }
        else
        {
            text[0] = static_cast<char>(0xF0 | (code >> 18));
            text[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            text[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            text[3] = static_cast<char>(0x80 | (code & 0x3F));
        }
        memset(scratch, 0, static_cast<size_t>(cell) * cell * 4);
        cut = GlyphCut();
        cut.penX = static_cast<int>(cell / 4);
        cut.penY = static_cast<int>(cell * 5 / 8);
        int advance = 0;
        if (!nx_font_glyph(source, text, scratch, static_cast<int>(cell), cut.penX, cut.penY, &advance))
        {
            return false;
        }
        cut.advance = static_cast<float>(advance);
        // Only the part that has ink.
        u32 left = cell, top = cell, right = 0, bottom = 0;
        for (u32 py = 0; py < cell; py++)
        {
            for (u32 px = 0; px < cell; px++)
            {
                if (scratch[(static_cast<size_t>(py) * cell + px) * 4 + 3])
                {
                    left = px < left ? px : left;
                    right = px + 1 > right ? px + 1 : right;
                    top = py < top ? py : top;
                    bottom = py + 1 > bottom ? py + 1 : bottom;
                }
            }
        }
        if (right > left && bottom > top)
        {
            cut.left = left;
            cut.top = top;
            cut.width = right - left;
            cut.height = bottom - top;
        }
        return true;
    }

    void copyGlyph(const u8* scratch, u32 cell, const GlyphCut& cut, u8* image, u32 imageWidth, u32 x, u32 y, bool coloured)
    {
        for (u32 py = 0; py < cut.height; py++)
        {
            for (u32 px = 0; px < cut.width; px++)
            {
                const u8* in = scratch + (static_cast<size_t>(cut.top + py) * cell + cut.left + px) * 4;
                u8* out = image + (static_cast<size_t>(y + py) * imageWidth + x + px) * 4;
                if (!coloured)
                {
                    out[3] = in[3];
                    continue;
                }
                // The renderer's pixels are words of 0xAARRGGBB, the colour multiplied by the alpha.
                u32 p;
                memcpy(&p, in, 4);
                const u32 a = p >> 24;
                out[3] = static_cast<u8>(a);
                for (u32 k = 0; a && k < 3; k++)
                {
                    const u32 c = ((p >> (16 - k * 8)) & 0xFF) * 255 / a;
                    out[k] = static_cast<u8>(c > 255 ? 255 : c);
                }
            }
        }
    }

    bool renderFont(const u8* data, size_t size, u32 pixels, FontData& font, FontImage& image)
    {
        NxFont* source = nx_font_open(data, size, static_cast<int>(pixels));
        if (source == nullptr)
        {
            return false;
        }
        font.pixels = pixels;
        font.more = nx_font_beyond(source, kLastGlyph) > 0;
        font.coloured = nx_font_coloured(source) != 0;
        // Its kerning, at this size.
        if (const int pairs = nx_font_kerning(source, nullptr, 0); pairs > 0)
        {
            NxKern* found = static_cast<NxKern*>(memAlloc(sizeof(NxKern) * static_cast<size_t>(pairs), MemTag::UI));
            KernPair* kept = static_cast<KernPair*>(memAlloc(sizeof(KernPair) * static_cast<size_t>(pairs), MemTag::UI));
            if (found && kept)
            {
                nx_font_kerning(source, found, pairs);
                for (int i = 0; i < pairs; i++)
                {
                    kept[i] = KernPair{ found[i].left, found[i].right, static_cast<float>(found[i].amount) };
                }
                setKerning(font, kept, static_cast<u32>(pairs));
            }
            memFree(found);
            memFree(kept);
        }

        // Every glyph gets the same cell, big enough for the largest.
        const u32 cell = glyphCell(pixels);
        u8* scratch = static_cast<u8*>(memAlloc(static_cast<size_t>(cell) * cell * 4, MemTag::UI));
        bool ok = scratch != nullptr;

        // Glyphs go in rows, left to right. Start small and grow until they fit.
        u32 width = 128;
        u32 height = 128;
        while (ok && image.pixels == nullptr)
        {
            u8* atlas = static_cast<u8*>(memAlloc(static_cast<size_t>(width) * height * 4, MemTag::UI));
            if (atlas == nullptr)
            {
                ok = false;
                break;
            }
            // White everywhere, so filtering at the edges never picks up another colour.
            for (size_t i = 0; i < static_cast<size_t>(width) * height; i++)
            {
                atlas[i * 4 + 0] = atlas[i * 4 + 1] = atlas[i * 4 + 2] = 255;
                atlas[i * 4 + 3] = 0;
            }

            u32 x = 2, y = 2, rowHeight = 0;
            float ascent = 0, descent = 0;
            bool fits = true;
            for (u32 i = 0; i < kGlyphCount && fits; i++)
            {
                const u32 code = kFirstGlyph + i;
                Glyph& g = font.glyphs[i];
                g = Glyph();
                GlyphCut cut;
                if (!cutGlyph(source, code, scratch, cell, cut))
                {
                    continue;
                }
                g.advance = cut.advance;
                if (cut.width == 0)
                {
                    continue;
                }
                const u32 w = cut.width;
                const u32 h = cut.height;
                if (x + w + 2 > width)
                {
                    x = 2;
                    y += rowHeight + 2;
                    rowHeight = 0;
                }
                if (x + w + 2 > width || y + h + 2 > height)
                {
                    fits = false;
                    break;
                }
                copyGlyph(scratch, cell, cut, atlas, width, x, y, font.coloured);
                // With a clear pixel all round: drawn smaller, an i or an l could otherwise fall between two of
                // the screen's pixels and not be seen at all.
                g.x = static_cast<float>(static_cast<int>(cut.left) - cut.penX - 1);
                g.y = static_cast<float>(static_cast<int>(cut.top) - cut.penY - 1);
                g.width = static_cast<float>(w + 2);
                g.height = static_cast<float>(h + 2);
                g.u0 = static_cast<float>(x - 1) / static_cast<float>(width);
                g.v0 = static_cast<float>(y - 1) / static_cast<float>(height);
                g.u1 = static_cast<float>(x + w + 1) / static_cast<float>(width);
                g.v1 = static_cast<float>(y + h + 1) / static_cast<float>(height);
                if (code < 0x80)
                {
                    const float up = static_cast<float>(cut.penY) - static_cast<float>(cut.top);
                    const float down = static_cast<float>(cut.top + h) - static_cast<float>(cut.penY);
                    ascent = up > ascent ? up : ascent;
                    descent = down > descent ? down : descent;
                }
                x += w + 2;
                rowHeight = h > rowHeight ? h : rowHeight;
            }

            if (fits)
            {
                image.pixels = atlas;
                image.width = width;
                image.height = height;
                font.ascent = ascent;
                font.lineHeight = (ascent + descent) * 1.15f;
            }
            else
            {
                memFree(atlas);
                (width <= height ? width : height) *= 2;
                ok = width <= gpu::kMaxTextureSize && height <= gpu::kMaxTextureSize;
            }
        }
        memFree(scratch);
        nx_font_close(source);
        return ok && image.pixels != nullptr && font.lineHeight > 0;
    }
}
