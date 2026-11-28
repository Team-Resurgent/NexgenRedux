#pragma once

// What cook font works with: glyphs as outlines and as bitmaps, in "line" units: x to the right from where the pen is,
// y up from the baseline, 1 the height of a line. font.cpp reads TrueType, OpenType, WOFF and SSFN fonts and writes
// SSFN; font_bitmaps.cpp reads bitmap fonts.
#include "base/types.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cookfont
{
    using nx::u8;
    using nx::u16;
    using nx::u32;
    using nx::u64;
    using Bytes = std::vector<u8>;

    struct Point
    {
        float x, y;
    };

    struct Command
    {
        u8 kind;   // SSFN_CONTOUR_MOVE, LINE, QUAD or CUBIC
        Point to, c1, c2;
    };

    // Pixels of a glyph, as a bitmap font has them.
    struct Bitmap
    {
        u32 width = 0, height = 0;
        std::vector<u32> pixels;   // 0xAARRGGBB, top row first; alpha 0 is see-through
        float left = 0, top = 0;   // its top left corner, from the pen on the baseline
        float pixel = 0;           // how wide and high one of its pixels is
    };

    struct Glyph
    {
        std::vector<std::vector<Command>> contours;
        std::vector<Bitmap> bitmaps;
        float advance = 0;
    };

    struct Font
    {
        std::map<u32, Glyph> glyphs;
        std::map<std::pair<u32, u32>, float> kerning;
        std::string names[6];   // unique name, family, subfamily, version, maker, licence
        int type = -1;          // family and style, from the first font that says
        float underline = 0;    // below the baseline, in line units; 0 if not known
        float ascent = 0, descent = 0;   // the most of any font given: the grid is at least this high
    };

    struct Choice
    {
        std::vector<std::pair<u32, u32>> ranges;
        std::set<u32> sample;
        bool hasSample = false;
        float scale = 1;
        int face = 0;          // of a collection (.ttc), or a .fon of several sizes
        std::string glyphs;    // for an image font: the characters of its picture, in order
        bool wants(u32 code) const
        {
            if (hasSample && sample.count(code) == 0)
            {
                return false;
            }
            if (ranges.empty())
            {
                return true;
            }
            for (const auto& r : ranges)
            {
                if (code >= r.first && code <= r.second)
                {
                    return true;
                }
            }
            return false;
        }
    };

    // A later font's glyph replaces an earlier one's.
    extern bool g_replace;

    // Whether a file is a bitmap font cook reads: BDF, PSF, Unifont .hex, BMFont, Windows .fon and .fnt, or a picture
    // with Choice::glyphs.
    bool isBitmapFont(const Bytes& file, const std::filesystem::path& path, const Choice& choice);
    bool readBitmapFont(const Bytes& file, const std::filesystem::path& path, const Choice& choice, Font& font, u32& added, std::string& why);
    // How many fonts a file of them has: a .fon may have several sizes.
    int bitmapFaces(const Bytes& file);

    // A TrueType or OpenType font made from its tables, by their tags.
    Bytes sfnt(u32 flavor, const std::vector<std::pair<u32, Bytes>>& tables);
    // A WOFF 2 font, as the font it was packed from (woff2.cpp).
    bool unpackWoff2(const Bytes& data, Bytes& out, std::string& why);
}
