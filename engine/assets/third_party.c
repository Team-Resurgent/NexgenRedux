#include "assets/third_party.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void* nxDecodeRealloc(void* old, size_t oldSize, size_t size);
extern void nxDecodeFree(void* memory);

/* --- stb_image --- */

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 4096
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(size) nxDecodeRealloc(NULL, 0, size)
#define STBI_REALLOC_SIZED(p, old, size) nxDecodeRealloc(p, old, size)
#define STBI_FREE(p) nxDecodeFree(p)
#include "third_party/stb/stb_image.h"

int nx_stbi_info(const unsigned char* data, int size, int* width, int* height, int* channels)
{
    return stbi_info_from_memory(data, size, width, height, channels);
}

unsigned char* nx_stbi_load(const unsigned char* data, int size, int* width, int* height, int* channels, int wanted)
{
    return stbi_load_from_memory(data, size, width, height, channels, wanted);
}

/* --- stb_image_write: PNGs, and the deflate it makes them with --- */

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#define STBIW_ASSERT(x) ((void)0)
#define STBIW_MALLOC(size) nxDecodeRealloc(NULL, 0, size)
#define STBIW_REALLOC_SIZED(p, old, size) nxDecodeRealloc(p, old, size)
#define STBIW_FREE(p) nxDecodeFree(p)
#include "third_party/stb/stb_image_write.h"

unsigned char* nx_png_write(const unsigned char* rgba, int width, int height, int* size)
{
    return stbi_write_png_to_mem(rgba, width * 4, width, height, 4, size);
}

unsigned char* nx_zlib_compress(const unsigned char* data, int size, int* outSize, int level)
{
    return stbi_zlib_compress((unsigned char*)data, size, outSize, level);
}

unsigned char* nx_zlib_uncompress(const unsigned char* data, int size, int* outSize)
{
    return (unsigned char*)stbi_zlib_decode_malloc((const char*)data, size, outSize);
}

unsigned char* nx_inflate_raw(const unsigned char* data, int size, int* outSize)
{
    return (unsigned char*)stbi_zlib_decode_noheader_malloc((const char*)data, size, outSize);
}

/* --- SSFN --- */

/* SSFN resizes blocks without saying how big they were, so each remembers its own size. */
static void* fontRealloc(void* old, size_t size)
{
    size_t* block = old ? (size_t*)((char*)old - 16) : NULL;
    size_t* fresh = (size_t*)nxDecodeRealloc(block, block ? *block + 16 : 0, size + 16);
    if (fresh == NULL)
    {
        return NULL;
    }
    *fresh = size;
    return (char*)fresh + 16;
}

static void fontFree(void* memory)
{
    if (memory)
    {
        nxDecodeFree((char*)memory - 16);
    }
}

#define SSFN_IMPLEMENTATION
#define SSFN_memcmp memcmp
#define SSFN_memset memset
#define SSFN_realloc fontRealloc
#define SSFN_free fontFree
/* Tells it that the standard headers are already here, so it makes no types of its own. */
#ifndef _STDINT_H
#define _STDINT_H
#endif
#ifndef _STRING_H_
#define _STRING_H_
#endif
#define size_t size_t
#include "third_party/ssfn/ssfn.h"

struct NxFont
{
    ssfn_t context;
    unsigned char* data;   /* a gzipped font, as it was unpacked */
};

/* A gzipped font unpacked here, with its end known: ssfn's own reader would go on past it. */
static unsigned char* fontGunzip(const unsigned char* data, size_t size, size_t* outSize)
{
    size_t at = 10;
    unsigned char flags;
    int got = 0;
    unsigned char* out;
    if (size < 18 || data[2] != 8)
    {
        return NULL;
    }
    flags = data[3];
    if (flags & 4)
    {
        at = at + 2 > size ? size : at + 2 + (data[at] | (data[at + 1] << 8));
    }
    if (flags & 8)
    {
        while (at < size && data[at]) at++;
        at++;
    }
    if (flags & 16)
    {
        while (at < size && data[at]) at++;
        at++;
    }
    if (flags & 2)
    {
        at += 2;
    }
    if (at + 8 > size || size - at - 8 > 0x7FFFFFFF)
    {
        return NULL;
    }
    out = (unsigned char*)stbi_zlib_decode_noheader_malloc((const char*)data + at, (int)(size - at - 8), &got);
    if (out != NULL && got <= 0)
    {
        STBI_FREE(out);
        out = NULL;
    }
    *outSize = (size_t)got;
    return out;
}

/* A font, or each font of a collection, within the bytes there are: ssfn takes the sizes they give as true. */
static int fontFits(const unsigned char* data, size_t size)
{
    const ssfn_font_t* font = (const ssfn_font_t*)data;
    const size_t least = sizeof(ssfn_font_t) + 4;
    size_t at = 8, end;
    if (size < least || le32(font->size) > size)
    {
        return 0;
    }
    end = le32(font->size);
    if (memcmp(font->magic, SSFN_COLLECTION, 4) != 0)
    {
        return memcmp(font->magic, SSFN_MAGIC, 4) == 0 && end >= least;
    }
    while (at < end)
    {
        const ssfn_font_t* f = (const ssfn_font_t*)(data + at);
        size_t length;
        if (end - at < least)
        {
            return 0;
        }
        length = le32(f->size);
        if (memcmp(f->magic, SSFN_MAGIC, 4) != 0 || length < least || length > end - at)
        {
            return 0;
        }
        at += length;
    }
    return 1;
}

NxFont* nx_font_open(const unsigned char* data, size_t size, int pixels)
{
    NxFont* font = (NxFont*)fontRealloc(NULL, sizeof(NxFont));
    if (font == NULL)
    {
        return NULL;
    }
    memset(font, 0, sizeof(*font));
    if (size >= 2 && data[0] == 0x1f && data[1] == 0x8b)
    {
        font->data = fontGunzip(data, size, &size);
        if (font->data == NULL)
        {
            nx_font_close(font);
            return NULL;
        }
        data = font->data;
    }
    if (!fontFits(data, size) || ssfn_load(&font->context, data) != SSFN_OK ||
        ssfn_select(&font->context, SSFN_FAMILY_ANY, NULL, SSFN_STYLE_REGULAR | SSFN_STYLE_NOKERN | SSFN_STYLE_NOCACHE | SSFN_STYLE_NODEFGLYPH, pixels) != SSFN_OK)
    {
        nx_font_close(font);
        return NULL;
    }
    /* ssfn reads a colour map as the machine's own words, which it wrote little-endian: on a big-endian machine, as the
       Xbox 360, they are turned round once here. A font not gzipped is read where it is, so it must be the caller's
       own copy; a gzipped one is unpacked into font->data. */
    {
        const unsigned int one = 1;
        int family, i;
        if (*(const unsigned char*)&one == 0)
        {
            for (family = 0; family < 5; family++)
            {
                if (font->context.len[family] && font->context.fnt[family][0]->cmap_offs)
                {
                    ssfn_font_t* f = (ssfn_font_t*)font->context.fnt[family][0];
                    unsigned char* map = (unsigned char*)f + le32(f->cmap_offs);
                    const int count = (int)(le32(f->size) - 4 - le32(f->cmap_offs)) / 4;
                    for (i = 0; i < count; i++)
                    {
                        unsigned char* c = map + i * 4;
                        unsigned char t = c[0]; c[0] = c[3]; c[3] = t;
                        t = c[1]; c[1] = c[2]; c[2] = t;
                    }
                }
            }
        }
    }
    return font;
}

int nx_font_glyph(NxFont* font, const char* text, unsigned char* image, int side, int x, int y, int* advance)
{
    ssfn_buf_t buffer;
    memset(&buffer, 0, sizeof(buffer));
    buffer.ptr = image;
    buffer.w = side;
    buffer.h = side;
    buffer.p = (uint16_t)(side * 4);
    buffer.x = x;
    buffer.y = y;
    buffer.fg = 0xFFFFFFFF;
    if (ssfn_render(&font->context, &buffer, text) <= 0)
    {
        return 0;
    }
    *advance = buffer.x - x;
    return 1;
}

int nx_font_beyond(NxFont* font, unsigned last)
{
    int family, count = 0;
    for (family = 0; family < 5; family++)
    {
        const ssfn_font_t* f;
        const uint8_t* ptr;
        const uint8_t* end;
        uint32_t code;
        if (font->context.len[family] == 0)
        {
            continue;
        }
        f = font->context.fnt[family][0];
        ptr = (const uint8_t*)f + le32(f->characters_offs);
        end = (const uint8_t*)f + le32(f->size) - 4;
        for (code = 0; code < 0x110000 && ptr < end; code++)
        {
            if (ptr[0] == 0xFF) { code += 65535; ptr++; }
            else if ((ptr[0] & 0xC0) == 0xC0) { code += ((ptr[0] & 0x3F) << 8) | ptr[1]; ptr += 2; }
            else if ((ptr[0] & 0xC0) == 0x80) { code += ptr[0] & 0x3F; ptr++; }
            else
            {
                count += code > last;
                ptr += 6 + ptr[1] * (ptr[0] & 0x40 ? 6 : 5);
            }
        }
    }
    return count;
}

int nx_font_coloured(NxFont* font)
{
    int family;
    for (family = 0; family < 5; family++)
    {
        if (font->context.len[family] && font->context.fnt[family][0]->cmap_offs)
        {
            return 1;
        }
    }
    return 0;
}

int nx_font_kerning(NxFont* font, NxKern* out, int most)
{
    int family, count = 0;
    for (family = 0; family < 5; family++)
    {
        const ssfn_font_t* f;
        const uint8_t* base;
        const uint8_t* ptr;
        const uint8_t* end;
        uint32_t code, size, kerning, high;
        if (font->context.len[family] == 0)
        {
            continue;
        }
        f = font->context.fnt[family][0];
        base = (const uint8_t*)f;
        size = le32(f->size);
        kerning = le32(f->kerning_offs);
        if (kerning == 0 || f->height == 0 || f->baseline == 0)
        {
            continue;
        }
        /* As ssfn_render scales them: the size is the height above the baseline, or the whole of a monospaced font. */
        high = SSFN_TYPE_FAMILY(f->type) == SSFN_FAMILY_MONOSPACE ? (uint32_t)font->context.size : (uint32_t)font->context.size * f->height / f->baseline;
        ptr = base + le32(f->characters_offs);
        end = base + size - 4;
        for (code = 0; code < 0x110000 && ptr < end; code++)
        {
            int n, large;
            const uint8_t* d;
            if (ptr[0] == 0xFF) { code += 65535; ptr++; continue; }
            if ((ptr[0] & 0xC0) == 0xC0) { code += ((ptr[0] & 0x3F) << 8) | ptr[1]; ptr += 2; continue; }
            if ((ptr[0] & 0xC0) == 0x80) { code += ptr[0] & 0x3F; ptr++; continue; }
            large = (ptr[0] & 0x40) != 0;
            for (n = 0, d = ptr + 6; n < ptr[1]; n++, d += large ? 6 : 5)
            {
                uint32_t at = large ? ((uint32_t)d[5] << 24) | ((uint32_t)d[4] << 16) | ((uint32_t)d[3] << 8) | d[2] : ((uint32_t)d[4] << 16) | ((uint32_t)d[3] << 8) | d[2];
                const uint8_t* g;
                int groups;
                if ((d[0] == 255 && d[1] == 255) || d[0] == 0 || at >= size || (base[at] & 0xE0) != 0xC0)
                {
                    continue;   /* a colour, vertical kerning, or not kerning */
                }
                g = base + at;
                groups = (((g[0] & 0x1F) << 8) | g[1]) + 1;
                for (g += 2; groups-- > 0 && g + 8 <= end; g += 8)
                {
                    const uint32_t first = ((uint32_t)(g[2] & 0xF) << 16) | ((uint32_t)g[1] << 8) | g[0];
                    const uint32_t last = ((uint32_t)(g[5] & 0xF) << 16) | ((uint32_t)g[4] << 8) | g[3];
                    const uint8_t* run = base + kerning + ((((uint32_t)g[2] >> 4) << 24) | (((uint32_t)g[5] >> 4) << 16) | ((uint32_t)g[7] << 8) | g[6]);
                    uint32_t next = first;
                    while (next <= last && run + 1 < end)
                    {
                        const int length = (run[0] & 0x7F) + 1, repeated = (run[0] & 0x80) != 0;
                        int k;
                        for (k = 0; k < length && next <= last; k++, next++)
                        {
                            const int v = (signed char)run[1 + (repeated ? 0 : k)];
                            const int amount = v * (int)high / (int)f->height;
                            if (amount != 0 && next > 32)
                            {
                                if (count < most)
                                {
                                    out[count].left = code;
                                    out[count].right = next;
                                    out[count].amount = amount;
                                }
                                count++;
                            }
                        }
                        run += repeated ? 2 : 1 + length;
                    }
                }
            }
            ptr += 6 + ptr[1] * (large ? 6 : 5);
        }
    }
    return count;
}

void nx_font_close(NxFont* font)
{
    ssfn_free(&font->context);
    if (font->data)
    {
        STBI_FREE(font->data);
    }
    fontFree(font);
}

#define CGLTF_IMPLEMENTATION
#include "third_party/cgltf/cgltf.h"
