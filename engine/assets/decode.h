#pragma once

#include "assets/assets.h"

typedef struct NxFont NxFont;

namespace nx
{
    // Reads only the header, so a huge image can be refused before anything is allocated for it.
    bool imageSize(const u8* data, size_t size, u32& width, u32& height);

    // RGBA8, top row first. nullptr if it can't be decoded. Free with freeImage.
    u8* decodeImage(const u8* data, size_t size, u32& width, u32& height);
    void freeImage(u8* pixels);

    // RGBA8, top row first, as a PNG file. Free it, and what the two below give, with freeImage.
    u8* encodePng(const u8* rgba, u32 width, u32 height, size_t& size);
    // zlib's format, as compress() and uncompress() in zlib itself: level 1 is quickest, 9 smallest.
    u8* compressBytes(const u8* data, size_t size, size_t& outSize, int level);
    // nullptr if it isn't zlib's format, or is broken.
    u8* uncompressBytes(const u8* data, size_t size, size_t& outSize);
    // Deflate on its own, with no zlib header or check after it: what gzip and zip files hold.
    u8* deflateBytes(const u8* data, size_t size, size_t& outSize, int level);
    u8* inflateBytes(const u8* data, size_t size, size_t& outSize);
    // The check that gzip, zip and PNG files use.
    u32 crc32Of(const u8* data, size_t size, u32 crc = 0);

    struct FontImage
    {
        u8* pixels = nullptr;  // RGBA8, white with the shape in alpha; free with memFree
        u32 width = 0, height = 0;
    };

    // Draws every glyph of Latin-1 of an SSFN font (gzipped or not) at a pixel size into one image. When false, the
    // image holds nothing to free.
    bool renderFont(const u8* data, size_t size, u32 pixels, FontData& font, FontImage& image);

    // One character drawn into scratch, a square of cell by cell RGBA pixels, and the part of it with ink. False if the
    // font hasn't it; width 0 if it has no ink, as a space.
    struct GlyphCut
    {
        u32 left = 0, top = 0, width = 0, height = 0;
        int penX = 0, penY = 0;
        float advance = 0;
    };
    bool cutGlyph(NxFont* source, u32 code, u8* scratch, u32 cell, GlyphCut& cut);
    // The inked part of a glyph cut, into an RGBA image at x, y: white with its shape in alpha, or in its own colours.
    void copyGlyph(const u8* scratch, u32 cell, const GlyphCut& cut, u8* image, u32 imageWidth, u32 x, u32 y, bool coloured);
    // The cell cutGlyph needs for a font made at a size.
    inline u32 glyphCell(u32 pixels) { return pixels * 2 + 4; }
}
