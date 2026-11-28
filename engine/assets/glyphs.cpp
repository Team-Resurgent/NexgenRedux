// Characters beyond Latin-1. A font's own texture has Latin-1, made when it loads; the rest of an SSFN font's characters
// are made the first time a text has them, onto a second texture of the font's that grows as it fills. So a font of
// thousands of characters costs only what is drawn, and nothing more where no text goes beyond Latin-1.
#include "assets/assets.h"
#include "assets/decode.h"
#include "assets/third_party.h"
#include "base/log.h"

#include <algorithm>
#include <string.h>

namespace nx
{
    struct FontExtras
    {
        // Open addressing by code point; code 0 is an empty slot, as only those after Latin-1 are kept here.
        struct Entry
        {
            u32 code;
            bool made;    // false: the font hasn't it, or there was no room, and '?' is drawn
            Glyph glyph;
        };
        Entry* table = nullptr;
        u32 capacity = 0;
        u32 count = 0;

        // The font again, opened when first needed.
        NxFont* source = nullptr;
        u8* file = nullptr;
        bool unreadable = false;
        u8* scratch = nullptr;
        u32 cell = 0;

        // The texture they are drawn on, and its pixels, kept to give it again when it changes.
        gpu::Texture texture;
        u8* pixels = nullptr;
        u32 width = 0, height = 0;
        u32 x = 2, y = 2, rowHeight = 0;
        bool dirty = false;
        bool full = false;
    };

    namespace
    {
        u32 slotOf(u32 code, u32 capacity)
        {
            return (code * 2654435761u) & (capacity - 1);
        }

        FontExtras::Entry* findEntry(const FontExtras& e, u32 code)
        {
            if (e.capacity == 0)
            {
                return nullptr;
            }
            for (u32 i = slotOf(code, e.capacity);; i = (i + 1) & (e.capacity - 1))
            {
                if (e.table[i].code == code)
                {
                    return &e.table[i];
                }
                if (e.table[i].code == 0)
                {
                    return nullptr;
                }
            }
        }

        FontExtras::Entry* addEntry(FontExtras& e, u32 code)
        {
            if ((e.count + 1) * 4 > e.capacity * 3)
            {
                const u32 capacity = e.capacity ? e.capacity * 2 : 64;
                FontExtras::Entry* table = static_cast<FontExtras::Entry*>(memAlloc(sizeof(FontExtras::Entry) * capacity, MemTag::UI));
                if (table == nullptr)
                {
                    return nullptr;
                }
                memset(table, 0, sizeof(FontExtras::Entry) * capacity);
                for (u32 i = 0; i < e.capacity; i++)
                {
                    if (e.table[i].code)
                    {
                        u32 at = slotOf(e.table[i].code, capacity);
                        while (table[at].code)
                        {
                            at = (at + 1) & (capacity - 1);
                        }
                        table[at] = e.table[i];
                    }
                }
                memFree(e.table);
                e.table = table;
                e.capacity = capacity;
            }
            u32 at = slotOf(code, e.capacity);
            while (e.table[at].code && e.table[at].code != code)
            {
                at = (at + 1) & (e.capacity - 1);
            }
            if (e.table[at].code == 0)
            {
                e.count++;
            }
            e.table[at] = FontExtras::Entry{ code, false, Glyph() };
            return &e.table[at];
        }

        FontExtras* extrasOf(FontData& font)
        {
            if (font.extras == nullptr)
            {
                font.extras = create<FontExtras>(MemTag::UI);
            }
            return font.extras;
        }

        u32 nextCode(const char*& p, const char* end)
        {
            const u8 first = static_cast<u8>(*p++);
            if (first < 0x80)
            {
                return first;
            }
            const u32 extra = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
            u32 code = first & (0x3F >> extra);
            for (u32 i = 0; i < extra; i++)
            {
                if (p >= end || (static_cast<u8>(*p) & 0xC0) != 0x80)
                {
                    return '?';
                }
                code = (code << 6) | (static_cast<u8>(*p++) & 0x3F);
            }
            return extra ? code : '?';
        }

        u32 powerOfTwo(u32 v)
        {
            u32 p = 1;
            while (p < v)
            {
                p *= 2;
            }
            return p;
        }

        void clearPixels(u8* pixels, size_t count)
        {
            for (size_t i = 0; i < count; i++)
            {
                pixels[i * 4 + 0] = pixels[i * 4 + 1] = pixels[i * 4 + 2] = 255;
                pixels[i * 4 + 3] = 0;
            }
        }
    }

    const Glyph* extraGlyph(const FontData& font, u32 code)
    {
        const FontExtras::Entry* e = font.extras ? findEntry(*font.extras, code) : nullptr;
        return e && e->made ? &e->glyph : nullptr;
    }

    gpu::Texture extraTexture(const FontData& font)
    {
        return font.extras ? font.extras->texture : gpu::Texture();
    }

    bool addExtraGlyph(FontData& font, u32 code, const Glyph& glyph)
    {
        FontExtras* e = extrasOf(font);
        FontExtras::Entry* entry = e && code > kLastGlyph ? addEntry(*e, code) : nullptr;
        if (entry == nullptr)
        {
            return false;
        }
        entry->made = true;
        entry->glyph = glyph;
        entry->glyph.page = 0;
        return true;
    }

    bool setKerning(FontData& font, const KernPair* pairs, u32 count)
    {
        memFree(font.kerning);
        font.kerning = nullptr;
        font.kernings = 0;
        if (count == 0)
        {
            return true;
        }
        font.kerning = static_cast<KernPair*>(memAlloc(sizeof(KernPair) * count, MemTag::UI));
        if (font.kerning == nullptr)
        {
            return false;
        }
        memcpy(font.kerning, pairs, sizeof(KernPair) * count);
        std::sort(font.kerning, font.kerning + count, [](const KernPair& a, const KernPair& b) { return a.left != b.left ? a.left < b.left : a.right < b.right; });
        font.kernings = count;
        return true;
    }

    float kerningOf(const FontData& font, u32 left, u32 right)
    {
        u32 low = 0, high = font.kernings;
        while (low < high)
        {
            const u32 middle = (low + high) / 2;
            const KernPair& k = font.kerning[middle];
            if (k.left == left && k.right == right)
            {
                return k.amount;
            }
            if (k.left < left || (k.left == left && k.right < right))
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        return 0;
    }

    void freeExtras(FontData& font, gpu::Device& device)
    {
        memFree(font.kerning);
        font.kerning = nullptr;
        font.kernings = 0;
        FontExtras* e = font.extras;
        if (e == nullptr)
        {
            return;
        }
        if (e->texture)
        {
            device.destroyTexture(e->texture);
        }
        if (e->source)
        {
            nx_font_close(e->source);
        }
        memFree(e->file);
        memFree(e->scratch);
        memFree(e->pixels);
        memFree(e->table);
        destroy(e);
        font.extras = nullptr;
    }

    void Assets::prepareText(const Asset& asset, const char* text, const char* end)
    {
        FontData* font = asset.font;
        if (font == nullptr || !font->more || text == nullptr)
        {
            return;
        }
        end = end ? end : text + strlen(text);
        FontExtras* e = nullptr;
        for (const char* p = text; p < end;)
        {
            if (static_cast<u8>(*p) < 0x80)
            {
                p++;
                continue;
            }
            const u32 code = nextCode(p, end);
            if (code <= kLastGlyph || (font->extras && findEntry(*font->extras, code)))
            {
                continue;
            }
            e = e ? e : extrasOf(*font);
            FontExtras::Entry* entry = e ? addEntry(*e, code) : nullptr;
            if (entry == nullptr)
            {
                return;
            }

            // The font, read again the first time.
            if (e->source == nullptr && !e->unreadable)
            {
                FileData file;
                e->cell = glyphCell(font->pixels);
                e->scratch = static_cast<u8*>(memAlloc(static_cast<size_t>(e->cell) * e->cell * 4, MemTag::UI));
                if (e->scratch && m_platform->readFile(font->path, file, MemTag::UI))
                {
                    // An SSFN font that isn't gzipped is read where it is, so it is kept.
                    e->file = file.data;
                    e->source = nx_font_open(file.data, file.size, static_cast<int>(font->pixels));
                    file.data = nullptr;
                    file.size = 0;
                }
                e->unreadable = e->source == nullptr;
                if (e->unreadable)
                {
                    NX_ERROR("%s: its characters beyond Latin-1 can't be made", font->path);
                }
            }
            GlyphCut cut;
            if (e->source == nullptr || !cutGlyph(e->source, code, e->scratch, e->cell, cut))
            {
                continue;   // not in the font: '?'
            }
            Glyph g = Glyph();
            g.advance = cut.advance;
            g.page = 1;
            if (cut.width > 0)
            {
                const u32 w = cut.width, h = cut.height;
                if (e->pixels == nullptr)
                {
                    e->width = powerOfTwo(e->cell * 4 > 256 ? e->cell * 4 : 256);
                    e->width = e->width > gpu::kMaxTextureSize ? gpu::kMaxTextureSize : e->width;
                    e->height = powerOfTwo(e->cell * 2);
                    e->pixels = static_cast<u8*>(memAlloc(static_cast<size_t>(e->width) * e->height * 4, MemTag::UI));
                    if (e->pixels == nullptr)
                    {
                        return;
                    }
                    clearPixels(e->pixels, static_cast<size_t>(e->width) * e->height);
                }
                if (e->x + w + 2 > e->width)
                {
                    e->x = 2;
                    e->y += e->rowHeight + 2;
                    e->rowHeight = 0;
                }
                // Full: twice as high, if it may be. The texture it was on is still drawn this frame.
                while (e->y + h + 2 > e->height && !e->full)
                {
                    const u32 height = e->height * 2;
                    u8* pixels = height <= gpu::kMaxTextureSize ? static_cast<u8*>(memAlloc(static_cast<size_t>(e->width) * height * 4, MemTag::UI)) : nullptr;
                    if (pixels == nullptr)
                    {
                        e->full = true;
                        NX_WARN("%s: no room for more of its characters beyond Latin-1", font->path);
                        break;
                    }
                    memcpy(pixels, e->pixels, static_cast<size_t>(e->width) * e->height * 4);
                    clearPixels(pixels + static_cast<size_t>(e->width) * e->height * 4, static_cast<size_t>(e->width) * (height - e->height));
                    const float shrink = static_cast<float>(e->height) / static_cast<float>(height);
                    for (u32 i = 0; i < e->capacity; i++)
                    {
                        if (e->table[i].code && e->table[i].made && e->table[i].glyph.page == 1)
                        {
                            e->table[i].glyph.v0 *= shrink;
                            e->table[i].glyph.v1 *= shrink;
                        }
                    }
                    memFree(e->pixels);
                    e->pixels = pixels;
                    e->height = height;
                    if (e->texture)
                    {
                        m_retired.push_back(e->texture);
                        e->texture = {};
                    }
                }
                if (e->full)
                {
                    continue;
                }
                for (u32 py = 0; py < h; py++)
                {
                    for (u32 px = 0; px < w; px++)
                    {
                        e->pixels[(static_cast<size_t>(e->y + py) * e->width + e->x + px) * 4 + 3] =
                            e->scratch[(static_cast<size_t>(cut.top + py) * e->cell + cut.left + px) * 4 + 3];
                    }
                }
                // As Latin-1's are: a clear pixel all round.
                g.x = static_cast<float>(static_cast<int>(cut.left) - cut.penX - 1);
                g.y = static_cast<float>(static_cast<int>(cut.top) - cut.penY - 1);
                g.width = static_cast<float>(w + 2);
                g.height = static_cast<float>(h + 2);
                g.u0 = static_cast<float>(e->x - 1) / static_cast<float>(e->width);
                g.v0 = static_cast<float>(e->y - 1) / static_cast<float>(e->height);
                g.u1 = static_cast<float>(e->x + w + 1) / static_cast<float>(e->width);
                g.v1 = static_cast<float>(e->y + h + 1) / static_cast<float>(e->height);
                e->x += w + 2;
                e->rowHeight = h > e->rowHeight ? h : e->rowHeight;
                e->dirty = true;
            }
            // The entry may have moved as the table grew.
            entry = findEntry(*e, code);
            entry->made = true;
            entry->glyph = g;
        }

        // Once for the whole text.
        if (e && e->dirty && e->pixels)
        {
            if (!e->texture)
            {
                gpu::TextureData data = gpu::rgbaTexture(e->pixels, e->width, e->height);
                data.dynamic = true;
                e->texture = m_device->createTexture(data);
            }
            else if (!m_device->updateTexture(e->texture, e->pixels))
            {
                NX_WARN("%s: its characters beyond Latin-1 can't be shown", font->path);
            }
            e->dirty = false;
        }
    }
}
