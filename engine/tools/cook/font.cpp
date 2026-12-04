// cook font: makes an SSFN 2 font (.sfn), the kind the engine draws text with, from TrueType and OpenType fonts and
// other SSFN fonts. Several fonts can be merged, each giving only the characters asked of it; characters can be left
// out or copied to other code points; and the result can be outlines, which scale, or a bitmap of one size.
//
// The format is scalable-font2's (docs/sfn_format.md there): a grid of at most 255 by 255 that every glyph fits in,
// contours made of fragments that glyphs share, and kerning in groups. What sfnconv makes with FreeType, this makes
// with stb_truetype, so that nothing else has to be brought in.
#include "assets/decode.h"
#include "base/endian.h"
#include "base/types.h"
#include "tools/cook/font.h"

#include "third_party/stb/stb_truetype.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <math.h>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using nx::crc32Of;
using nx::deflateBytes;
using nx::freeImage;
using nx::i16;
using nx::inflateBytes;
using nx::readU32;
using nx::uncompressBytes;
using namespace cookfont;

bool cookfont::g_replace = false;

namespace
{

    const char kFontHelp[] =
        "Makes an SSFN font (.sfn), which the engine draws text with, from TrueType, OpenType, WOFF and SSFN fonts, and\n"
        "from bitmap fonts: BDF, PSF, Unifont .hex, BMFont .fnt, Windows .fon and .fnt, and image fonts.\n"
        "\n"
        "  cook font [options] [<choice>...] <font> [[<choice>...] <font>...] <new.sfn>\n"
        "  cook font [options] --edits <file> <new.sfn> a font of glyphs drawn by hand alone\n"
        "  cook font --info <font.sfn>                  what an SSFN font is, and which characters it has\n"
        "  cook font --list <font>                      its glyphs as lines of JSON, with SVG paths, for other programs\n"
        "\n"
        "Choosing characters, for the font after them (all of it if none are given):\n"
        "  -r, --range FROM TO   code points, as 65, 0x41 or U+0041\n"
        "  -r, --range NAME      a Unicode block, as \"Basic Latin\" or latin-1; --blocks lists them\n"
        "      --codes LIST      code points and ranges, as 65,0x41-0x5A,U+00C0-U+00FF\n"
        "      --sample FILE     only the characters in a text file (UTF-8), as the words of a game\n"
        "      --scale N         make its glyphs N times as large, to match another font's\n"
        "      --face N          which font of a collection (.ttc) or of a .fon's sizes, from 0\n"
        "      --glyphs TEXT     a picture is an image font: these characters side by side, as the engine's imageFont\n"
        "Then, for the whole font:\n"
        "  -S, --skip CODE       leave a code point out; can be given again\n"
        "  -c, --copy FROM=TO    a glyph again at another code point, as U+0041=U+E000; can be given again\n"
        "      --edits FILE      glyphs drawn by hand, one a line: code point, advance and outline as --list gives them,\n"
        "                        or code point, advance, \"bitmap\" and pixels as --list's \"bitmaps\" gives them\n"
        "      --kerning FILE    pairs kerned by hand, one a line: left and right code points and an amount, in line\n"
        "                        units, as --list's \"kern\" gives them (less than 0 is nearer; 0 takes a pair out)\n"
        "  -R, --replace         a later font's glyph replaces an earlier one's (otherwise the first is kept)\n"
        "  -B, --bitmap PIXELS   a bitmap of that height, not outlines: sharp at that size, blocky at others. Bitmap fonts\n"
        "                        alone keep their own pixels unless this is given; with outlines, they are scaled\n"
        "  -L, --lines           curves as straight lines: smaller, and rougher when large\n"
        "      --fit             with --bitmap: each glyph's straight edges, tops and bottoms moved onto the pixels'\n"
        "                        edges first, as hinting does: stems as wide as each other, corners square\n"
        "  -M, --monospace N     advances rounded up to a multiple of N (of the grid's 255)\n"
        "  -K, --no-kerning      leave out how pairs of letters sit closer\n"
        "  -b, --baseline N      where the baseline is, from the top of the grid\n"
        "  -u, --underline N     where an underline goes, from the top of the grid\n"
        "  -t, --type TYPE       what it is: serif, sans, decor, mono or hand, and bold and italic, as \"sans bold\"\n"
        "  -n, --name TEXT       its unique name;  -f, --family TEXT;  -s, --subfamily TEXT;  -v, --version TEXT\n"
        "  -m, --maker TEXT      who made it;  -l, --license TEXT\n"
        "  -U, --uncompressed    not gzipped (the engine reads either)\n"
        "  -q, --quiet           only errors\n"
        "\n"
        "Bitmaps of one colour are kept as SSFN bitmaps; those with colours, as pixel maps with a colour map. A font that\n"
        "gives none of the characters asked for, or a glyph too big for the grid, is said; 0 if all went well, 1 if\n"
        "something failed, 2 if asked wrongly.\n";

    // Unicode blocks that are asked for by name.
    struct Block { const char* name; u32 from, to; };
    const Block kBlocks[] = {
        { "Basic Latin", 0x0000, 0x007F }, { "Latin-1 Supplement", 0x0080, 0x00FF }, { "Latin Extended-A", 0x0100, 0x017F },
        { "Latin Extended-B", 0x0180, 0x024F }, { "IPA Extensions", 0x0250, 0x02AF }, { "Spacing Modifier Letters", 0x02B0, 0x02FF },
        { "Combining Diacritical Marks", 0x0300, 0x036F }, { "Greek and Coptic", 0x0370, 0x03FF }, { "Cyrillic", 0x0400, 0x04FF },
        { "Cyrillic Supplement", 0x0500, 0x052F }, { "Armenian", 0x0530, 0x058F }, { "Hebrew", 0x0590, 0x05FF }, { "Arabic", 0x0600, 0x06FF },
        { "Devanagari", 0x0900, 0x097F }, { "Thai", 0x0E00, 0x0E7F }, { "Georgian", 0x10A0, 0x10FF }, { "Hangul Jamo", 0x1100, 0x11FF },
        { "Latin Extended Additional", 0x1E00, 0x1EFF }, { "Greek Extended", 0x1F00, 0x1FFF }, { "General Punctuation", 0x2000, 0x206F },
        { "Superscripts and Subscripts", 0x2070, 0x209F }, { "Currency Symbols", 0x20A0, 0x20CF }, { "Letterlike Symbols", 0x2100, 0x214F },
        { "Number Forms", 0x2150, 0x218F }, { "Arrows", 0x2190, 0x21FF }, { "Mathematical Operators", 0x2200, 0x22FF },
        { "Miscellaneous Technical", 0x2300, 0x23FF }, { "Control Pictures", 0x2400, 0x243F }, { "Enclosed Alphanumerics", 0x2460, 0x24FF },
        { "Box Drawing", 0x2500, 0x257F }, { "Block Elements", 0x2580, 0x259F }, { "Geometric Shapes", 0x25A0, 0x25FF },
        { "Miscellaneous Symbols", 0x2600, 0x26FF }, { "Dingbats", 0x2700, 0x27BF }, { "Braille Patterns", 0x2800, 0x28FF },
        { "CJK Symbols and Punctuation", 0x3000, 0x303F }, { "Hiragana", 0x3040, 0x309F }, { "Katakana", 0x30A0, 0x30FF },
        { "CJK Unified Ideographs", 0x4E00, 0x9FFF }, { "Hangul Syllables", 0xAC00, 0xD7AF }, { "Private Use Area", 0xE000, 0xF8FF },
        { "Alphabetic Presentation Forms", 0xFB00, 0xFB4F }, { "Halfwidth and Fullwidth Forms", 0xFF00, 0xFFEF }, { "Specials", 0xFFF0, 0xFFFF },
        { "Miscellaneous Symbols and Pictographs", 0x1F300, 0x1F5FF }, { "Emoticons", 0x1F600, 0x1F64F },
    };

    bool g_quiet = false;
    std::set<u32> g_skip;

    bool readAll(const fs::path& path, Bytes& out)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return true;
    }

    // 65, 0x41, U+0041 or a single character.
    bool parseCode(const std::string& text, u32& code)
    {
        if (text.empty())
        {
            return false;
        }
        char* end = nullptr;
        if ((text[0] == 'U' || text[0] == 'u') && text.size() > 2 && text[1] == '+')
        {
            code = static_cast<u32>(strtoul(text.c_str() + 2, &end, 16));
        }
        else if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        {
            code = static_cast<u32>(strtoul(text.c_str() + 2, &end, 16));
        }
        else if (text[0] >= '0' && text[0] <= '9')
        {
            code = static_cast<u32>(strtoul(text.c_str(), &end, 10));
        }
        else
        {
            return false;
        }
        return end && *end == 0 && code < 0x110000;
    }

    // The code points of UTF-8 text; what isn't UTF-8 is passed over.
    void codesOf(const Bytes& text, std::set<u32>& out)
    {
        for (size_t i = 0; i < text.size();)
        {
            const u8 c = text[i];
            const u32 length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
            if (length == 0 || i + length > text.size())
            {
                i++;
                continue;
            }
            u32 code = length == 1 ? c : c & (0x7F >> length);
            for (u32 k = 1; k < length; k++)
            {
                code = (code << 6) | (text[i + k] & 0x3F);
            }
            if (code >= 32)
            {
                out.insert(code);
            }
            i += length;
        }
    }

    void put(Bytes& out, const std::string& text)
    {
        out.insert(out.end(), text.begin(), text.end());
    }

    // --- Reading TrueType and OpenType, through stb_truetype ---

    u32 be32(const u8* p) { return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3]; }
    u16 be16(const u8* p) { return static_cast<u16>((p[0] << 8) | p[1]); }

    // A table of the font that starts at an offset, or nullptr.
    const u8* table(const Bytes& data, u32 start, const char* tag, u32* length = nullptr)
    {
        if (start + 12 > data.size())
        {
            return nullptr;
        }
        const u32 count = be16(&data[start + 4]);
        for (u32 i = 0; i < count; i++)
        {
            const u32 at = start + 12 + i * 16;
            if (at + 16 > data.size())
            {
                return nullptr;
            }
            if (memcmp(&data[at], tag, 4) == 0)
            {
                const u32 offset = be32(&data[at + 8]), size = be32(&data[at + 12]);
                if (static_cast<u64>(offset) + size > data.size())
                {
                    return nullptr;
                }
                if (length)
                {
                    *length = size;
                }
                return &data[offset];
            }
        }
        return nullptr;
    }

    std::string nameOf(const stbtt_fontinfo& info, int id)
    {
        int length = 0;
        // Windows' names are UTF-16, big-endian; the Mac's are Roman, much as ASCII.
        if (const char* text = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MICROSOFT, STBTT_MS_EID_UNICODE_BMP, STBTT_MS_LANG_ENGLISH, id))
        {
            std::string out;
            for (int i = 0; i + 1 < length; i += 2)
            {
                const u32 c = (static_cast<u8>(text[i]) << 8) | static_cast<u8>(text[i + 1]);
                if (c < 32 || (c >= 0xD800 && c < 0xE000)) continue;
                if (c < 0x80) out += static_cast<char>(c);
                else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
                else { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
            }
            return out;
        }
        if (const char* text = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MAC, STBTT_MAC_EID_ROMAN, STBTT_MAC_LANG_ENGLISH, id))
        {
            std::string out;
            for (int i = 0; i < length; i++)
            {
                if (static_cast<u8>(text[i]) >= 32 && static_cast<u8>(text[i]) < 128) out += text[i];
            }
            return out;
        }
        return "";
    }

    // WOFF 1: each table on its own, compressed with zlib if that made it smaller.
    bool unpackWoff(const Bytes& data, Bytes& out, std::string& why)
    {
        why = "a broken WOFF font";
        if (data.size() < 44)
        {
            return false;
        }
        const u32 flavor = be32(&data[4]), count = be16(&data[12]);
        if (44 + static_cast<size_t>(count) * 20 > data.size())
        {
            return false;
        }
        std::vector<std::pair<u32, Bytes>> tables;
        for (u32 i = 0; i < count; i++)
        {
            const u8* entry = &data[44 + i * 20];
            const u32 tag = be32(entry), offset = be32(entry + 4), packed = be32(entry + 8), length = be32(entry + 12);
            if (static_cast<u64>(offset) + packed > data.size() || packed > length)
            {
                return false;
            }
            Bytes table;
            if (packed < length)
            {
                size_t size = 0;
                u8* raw = uncompressBytes(&data[offset], packed, size);
                if (raw == nullptr || size != length)
                {
                    freeImage(raw);
                    return false;
                }
                table.assign(raw, raw + size);
                freeImage(raw);
            }
            else
            {
                table.assign(&data[offset], &data[offset] + length);
            }
            tables.push_back({ tag, std::move(table) });
        }
        out = sfnt(flavor, tables);
        return true;
    }

    bool readTrueType(const Bytes& data, const Choice& choice, bool kerning, Font& font, u32& added, std::string& why)
    {
        const int faces = stbtt_GetNumberOfFonts(data.data());
        if (faces > 0 && choice.face >= faces)
        {
            why = "has " + std::to_string(faces) + (faces == 1 ? " font" : " fonts") + ": --face is 0 to " + std::to_string(faces - 1);
            return false;
        }
        const int start = stbtt_GetFontOffsetForIndex(data.data(), choice.face);
        stbtt_fontinfo info;
        if (start < 0 || !stbtt_InitFont(&info, data.data(), start))
        {
            why = "not a TrueType, OpenType or WOFF font that can be read";
            return false;
        }
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
        if (ascent - descent <= 0)
        {
            why = "its ascent and descent make no sense";
            return false;
        }
        const float unit = choice.scale / static_cast<float>(ascent - descent);
        font.ascent = std::max(font.ascent, static_cast<float>(ascent) * unit);
        font.descent = std::min(font.descent, static_cast<float>(descent) * unit);

        const int ids[6] = { 4, 1, 2, 5, 8, 0 };
        for (u32 i = 0; i < 6; i++)
        {
            if (font.names[i].empty())
            {
                font.names[i] = nameOf(info, ids[i]);
            }
        }
        if (font.names[4].empty()) font.names[4] = nameOf(info, 9);   // the designer, if no maker
        if (font.type < 0)
        {
            u32 headSize = 0, postSize = 0;
            const u8* head = table(data, static_cast<u32>(start), "head", &headSize);
            const u8* post = table(data, static_cast<u32>(start), "post", &postSize);
            post = postSize >= 10 ? post : nullptr;
            const u16 style = head && headSize >= 46 ? be16(head + 44) : 0;
            // Sans, even when every glyph is as wide: a monospaced SSFN font is sized by its whole grid, not by its
            // height above the baseline, and would come out smaller than others at the same size. --type mono asks for it.
            font.type = 1 | ((style & 1) ? 0x10 : 0) | ((style & 2) ? 0x20 : 0);
            if (post)
            {
                font.underline = -static_cast<float>(static_cast<i16>(be16(post + 8))) * unit;
            }
        }

        std::vector<std::pair<u32, int>> chosen;
        for (u32 code = 0; code < 0x110000; code++)
        {
            if (!choice.wants(code))
            {
                continue;
            }
            const int index = stbtt_FindGlyphIndex(&info, static_cast<int>(code));
            // Glyph 0 is the one shown for what a font hasn't; only U+0000 itself may have it. Control characters
            // are left out: the engine draws none of them.
            if ((index == 0 && code != 0) || (code > 0 && code < 32))
            {
                continue;
            }
            if (font.glyphs.count(code) && !g_replace)
            {
                continue;
            }
            Glyph g;
            int advance = 0, bearing = 0;
            stbtt_GetGlyphHMetrics(&info, index, &advance, &bearing);
            g.advance = static_cast<float>(advance) * unit;
            stbtt_vertex* v = nullptr;
            const int count = stbtt_GetGlyphShape(&info, index, &v);
            for (int i = 0; i < count; i++)
            {
                // Only the control points a command has: TrueType's leave the second one unset.
                const u8 kind = v[i].type == STBTT_vmove ? 0 : v[i].type == STBTT_vline ? 1 : v[i].type == STBTT_vcurve ? 2 : 3;
                const Point to = { v[i].x * unit, v[i].y * unit };
                const Point c1 = kind >= 2 ? Point{ v[i].cx * unit, v[i].cy * unit } : to;
                const Point c2 = kind == 3 ? Point{ v[i].cx1 * unit, v[i].cy1 * unit } : c1;
                if (kind == 0)
                {
                    g.contours.emplace_back();
                }
                if (!g.contours.empty())
                {
                    g.contours.back().push_back({ kind, to, c1, c2 });
                }
            }
            stbtt_FreeShape(&info, v);
            font.glyphs[code] = g;
            chosen.push_back({ code, index });
            added++;
        }

        // Every pair is asked, as sfnconv does: TrueType's kern table and OpenType's GPOS both answer.
        if (kerning && (info.kern || info.gpos))
        {
            std::vector<std::pair<u32, int>> letters;
            for (const auto& c : chosen)
            {
                if (c.first > 32 && (chosen.size() <= 1500 || c.first < 0x0530))
                {
                    letters.push_back(c);
                }
            }
            for (const auto& a : letters)
            {
                for (const auto& b : letters)
                {
                    const int k = stbtt_GetGlyphKernAdvance(&info, a.second, b.second);
                    if (k != 0)
                    {
                        font.kerning[{ a.first, b.first }] = static_cast<float>(k) * unit;
                    }
                }
            }
        }
        return true;
    }

    // --- Reading SSFN ---

    // The font itself, unpacked from gzip if it was.
    bool unpackSsfn(const Bytes& file, Bytes& out)
    {
        if (file.size() > 18 && file[0] == 0x1F && file[1] == 0x8B)
        {
            size_t at = 10;
            const u8 flags = file[3];
            if (flags & 4) at += 2 + (file[10] | (file[11] << 8));
            if (flags & 8) while (at < file.size() && file[at++]) {}
            if (flags & 16) while (at < file.size() && file[at++]) {}
            if (flags & 2) at += 2;
            size_t size = 0;
            u8* raw = at < file.size() ? inflateBytes(file.data() + at, file.size() - at, size) : nullptr;
            if (raw == nullptr)
            {
                return false;
            }
            out.assign(raw, raw + size);
            freeImage(raw);
        }
        else
        {
            out = file;
        }
        // The size it says it is must be in the file, and hold at least its header.
        return out.size() >= 36 && memcmp(out.data(), "SFN2", 4) == 0 && readU32(&out[4]) >= 36 && readU32(&out[4]) <= out.size();
    }

    bool readSsfn(const Bytes& file, const Choice& choice, Font& font, u32& added, u32& bitmaps, std::string& why)
    {
        Bytes data;
        if (!unpackSsfn(file, data))
        {
            why = memcmp(file.data(), "SFNC", 4) == 0 ? "a collection of SSFN fonts: give one at a time" : "not an SSFN 2 font";
            return false;
        }
        const u32 size = readU32(&data[4]);
        const u8 height = data[11], baseline = data[12];
        if (height == 0)
        {
            why = "its grid has no height";
            return false;
        }
        const float unit = choice.scale / static_cast<float>(height);
        font.ascent = std::max(font.ascent, static_cast<float>(baseline) * unit);
        font.descent = std::min(font.descent, -static_cast<float>(height - baseline) * unit);
        if (font.type < 0)
        {
            font.type = data[8];
            font.underline = (static_cast<float>(data[13]) - baseline) * unit;
        }
        // Its names, each ending in a zero inside the font.
        u32 at = 32;
        for (u32 i = 0; i < 6 && at < size; i++)
        {
            const u8* zero = std::find(&data[at], &data[0] + size, 0);
            const std::string name(reinterpret_cast<const char*>(&data[at]), reinterpret_cast<const char*>(zero));
            at += static_cast<u32>(name.size()) + 1;
            if (font.names[i].empty()) font.names[i] = name;
        }
        // Everything below is read only as far as `end`: a damaged or cut-short font stops there rather than reading on.
        const u32 characters = readU32(&data[16]);
        if (characters < 32 || characters > size - 4)
        {
            why = "damaged: its characters aren't inside it";
            return false;
        }
        const u8* p = &data[characters];
        const u8* end = &data[size - 4];
        const u32 map = readU32(&data[28]);
        const auto colourOf = [&](u32 k, u32 otherwise) { return map && static_cast<u64>(map) + k * 4u + 4 <= size ? readU32(&data[map + k * 4u]) : otherwise; };
        for (u32 code = 0; code < 0x110000 && p < end;)
        {
            if (p[0] == 0xFF) { code += 65536; p++; continue; }
            if ((p[0] & 0xC0) == 0xC0)
            {
                if (p + 2 > end) break;
                code += (((p[0] & 0x3F) << 8) | p[1]) + 1;
                p += 2;
                continue;
            }
            if ((p[0] & 0xC0) == 0x80) { code += (p[0] & 0x3F) + 1; p++; continue; }
            if (p + 6 > end) break;
            const bool large = (p[0] & 0x40) != 0;
            const u32 overlap = p[0] & 0x3F, count = p[1], advance = p[4];
            const u8* d = p + 6;
            if (static_cast<size_t>(end - d) < static_cast<size_t>(count) * (large ? 6 : 5)) break;
            p += 6 + count * (large ? 6 : 5);
            const bool wanted = choice.wants(code) && (g_replace || !font.glyphs.count(code));
            if (!wanted)
            {
                code++;
                continue;
            }
            Glyph g;
            // The advance it keeps has the overlap in it, which the renderer takes off.
            g.advance = (static_cast<float>(advance) - static_cast<float>(overlap)) * unit;
            u32 colour = 0xFFFFFFFFu;   // for the fragment after a colour
            const auto place = [&](u32 x, u32 y, u32 dx, u32 dy) { return Point{ (static_cast<float>(x + dx) - overlap) * unit, (static_cast<float>(baseline) - static_cast<float>(y + dy)) * unit }; };
            for (u32 n = 0; n < count; n++, d += large ? 6 : 5)
            {
                if (d[0] == 255 && d[1] == 255)
                {
                    // A colour for what follows. Outlines here are one colour; bitmaps keep theirs.
                    colour = d[2] < 254 ? colourOf(d[2], 0xFFFFFFFFu) : 0xFFFFFFFFu;
                    continue;
                }
                const u32 offset = large ? readU32(d + 2) : (d[2] | (d[3] << 8) | (d[4] << 16));
                if (offset >= characters)
                {
                    continue;
                }
                const u8* f = &data[offset];
                if ((f[0] & 0xE0) == 0xC0 && d[0] && readU32(&data[24]))
                {
                    // Kerning: groups of the characters after this one, each with its run of distances.
                    const u32 table = readU32(&data[24]);
                    u32 groups = (((f[0] & 0x1F) << 8) | f[1]) + 1;
                    for (const u8* k = f + 2; groups-- > 0 && k + 8 <= end; k += 8)
                    {
                        const u32 first = ((k[2] & 0xFu) << 16) | (k[1] << 8) | k[0];
                        const u32 last = ((k[5] & 0xFu) << 16) | (k[4] << 8) | k[3];
                        const u64 runAt = static_cast<u64>(table) + (((k[2] >> 4) << 24) | ((k[5] >> 4) << 16) | (k[7] << 8) | k[6]);
                        if (runAt >= size - 4) continue;
                        const u8* run = &data[0] + runAt;
                        for (u32 next = first; next <= last && run + 1 < end;)
                        {
                            const u32 length = (run[0] & 0x7Fu) + 1;
                            const bool repeated = (run[0] & 0x80) != 0;
                            if (static_cast<size_t>(end - run) < (repeated ? 2u : 1u + length)) break;
                            for (u32 i = 0; i < length && next <= last; i++, next++)
                            {
                                const int v = static_cast<int8_t>(run[1 + (repeated ? 0 : i)]);
                                if (v != 0)
                                {
                                    font.kerning[{ code, next }] = static_cast<float>(v) * unit;
                                }
                            }
                            run += repeated ? 2 : 1 + length;
                        }
                    }
                    continue;
                }
                if ((f[0] & 0xE0) == 0x80 || (f[0] & 0xE0) == 0xA0)
                {
                    // A bitmap, or a pixel map of colours.
                    Bitmap b;
                    b.pixel = unit;
                    b.left = (static_cast<float>(d[0]) - static_cast<float>(overlap)) * unit;
                    b.top = (static_cast<float>(baseline) - static_cast<float>(d[1])) * unit;
                    if ((f[0] & 0xE0) == 0x80)
                    {
                        const u32 pitch = (f[0] & 0x1Fu) + 1;
                        b.width = pitch * 8;
                        b.height = f[1] + 1u;
                        b.pixels.assign(static_cast<size_t>(b.width) * b.height, 0);
                        for (u32 y = 0; y < b.height; y++)
                            for (u32 x = 0; x < b.width; x++)
                                if (f + 2 + y * pitch + x / 8 < end && (f[2 + y * pitch + x / 8] & (1 << (x & 7)))) b.pixels[y * b.width + x] = colour;
                    }
                    else
                    {
                        const u32 packed = ((f[0] & 0x1Fu) << 8 | f[1]) + 1;
                        b.width = f[2] + 1u;
                        b.height = f[3] + 1u;
                        Bytes indices;
                        for (const u8* q = f + 4; q < f + 4 + packed && q < end && indices.size() < static_cast<size_t>(b.width) * b.height;)
                        {
                            const u32 run = (q[0] & 0x7Fu) + 1;
                            if (static_cast<size_t>(end - q) < ((q[0] & 0x80) ? 2u : 1u + run)) break;
                            if (q[0] & 0x80) { indices.insert(indices.end(), run, q[1]); q += 2; }
                            else { indices.insert(indices.end(), q + 1, q + 1 + run); q += 1 + run; }
                        }
                        indices.resize(static_cast<size_t>(b.width) * b.height, 0xFF);
                        b.pixels.resize(indices.size());
                        for (size_t i = 0; i < indices.size(); i++)
                        {
                            const u8 k = indices[i];
                            b.pixels[i] = k == 0xFF ? 0 : k == 0xFE ? colour : colourOf(k, colour);
                        }
                    }
                    g.bitmaps.push_back(std::move(b));
                    bitmaps++;
                    colour = 0xFFFFFFFFu;
                    continue;
                }
                if (f[0] & 0x80)
                {
                    continue;   // hinting is made again
                }
                u32 j = f[0] & 0x3F;
                if (f[0] & 0x40) { j = (j << 8) | f[1]; f++; }
                j++;
                f++;
                const u8* kinds = f;
                if (f > end || static_cast<size_t>(end - f) < (j + 3) / 4)
                {
                    continue;   // cut short
                }
                f += (j + 3) / 4;
                g.contours.emplace_back();
                for (u32 i = 0; i < j; i++)
                {
                    const u8 kind = (kinds[i >> 2] >> ((i & 3) << 1)) & 3;
                    if (i > 0 && kind == 0)
                    {
                        break;   // padding
                    }
                    if (f + (kind == 3 ? 6 : kind == 2 ? 4 : 2) > end)
                    {
                        break;   // cut short
                    }
                    Command c;
                    c.kind = kind;
                    c.to = place(f[0], f[1], d[0], d[1]);
                    c.c1 = kind >= 2 ? place(f[2], f[3], d[0], d[1]) : c.to;
                    c.c2 = kind == 3 ? place(f[4], f[5], d[0], d[1]) : c.c1;
                    f += kind == 3 ? 6 : kind == 2 ? 4 : 2;
                    g.contours.back().push_back(c);
                }
            }
            font.glyphs[code] = g;
            added++;
            code++;
        }
        return true;
    }

    // Any font cook reads: SSFN, TrueType, OpenType, a collection of them, or WOFF.
    bool readFont(const Bytes& file, const fs::path& path, const Choice& choice, bool kerning, Font& font, u32& added, u32& bitmaps, std::string& why)
    {
        if (file.size() < 12)
        {
            why = "too short to be a font";
            return false;
        }
        if (file[0] == 0x1F && file[1] == 0x8B)
        {
            // Gzipped: an SSFN font, or another kind, as Linux keeps its console fonts (.psf.gz).
            Bytes unpacked;
            if (unpackSsfn(file, unpacked) || unpacked.empty())
            {
                return readSsfn(file, choice, font, added, bitmaps, why);
            }
            const fs::path inner = path.extension() == ".gz" ? path.parent_path() / path.stem() : path;
            return readFont(unpacked, inner, choice, kerning, font, added, bitmaps, why);
        }
        if (memcmp(file.data(), "SFN", 3) == 0)
        {
            return readSsfn(file, choice, font, added, bitmaps, why);
        }
        if (isBitmapFont(file, path, choice))
        {
            return readBitmapFont(file, path, choice, font, added, why);
        }
        if (memcmp(file.data(), "wOFF", 4) == 0)
        {
            Bytes unpacked;
            return unpackWoff(file, unpacked, why) && readTrueType(unpacked, choice, kerning, font, added, why);
        }
        if (memcmp(file.data(), "wOF2", 4) == 0)
        {
            Bytes unpacked;
            return unpackWoff2(file, unpacked, why) && readTrueType(unpacked, choice, kerning, font, added, why);
        }
        return readTrueType(file, choice, kerning, font, added, why);
    }

    // How many fonts a file has: more than one only for a collection.
    int facesOf(const Bytes& file)
    {
        Bytes unpacked;
        std::string why;
        if (file.size() >= 8 && memcmp(file.data(), "wOF2", 4) == 0 && memcmp(file.data() + 4, "ttcf", 4) == 0 && unpackWoff2(file, unpacked, why))
        {
            return std::max(1, stbtt_GetNumberOfFonts(unpacked.data()));
        }
        const int faces = file.size() >= 12 && memcmp(file.data(), "ttcf", 4) == 0 ? stbtt_GetNumberOfFonts(file.data()) : bitmapFaces(file);
        return faces > 0 ? faces : 1;
    }

    // --- Writing SSFN ---

    // Fragments and kerning runs by their bytes: the shortest first, then as memcmp says. (std::less on vectors makes
    // GCC 13 at -O3 warn wrongly of reading past them.)
    struct ByBytes
    {
        bool operator()(const Bytes& a, const Bytes& b) const
        {
            return a.size() != b.size() ? a.size() < b.size() : !a.empty() && memcmp(a.data(), b.data(), a.size()) < 0;
        }
    };

    struct Writer
    {
        Bytes fragments;                        // from the start of the fragments table
        std::map<Bytes, u32, ByBytes> known;             // a fragment's bytes, and where it is
        Bytes kerningTable;
        std::map<Bytes, u32, ByBytes> knownKerning;

        u32 fragment(const Bytes& bytes)
        {
            auto it = known.find(bytes);
            if (it != known.end())
            {
                return it->second;
            }
            const u32 at = static_cast<u32>(fragments.size());
            fragments.insert(fragments.end(), bytes.begin(), bytes.end());
            known[bytes] = at;
            return at;
        }

        // Signed bytes, packed as TGA's run lengths.
        u32 kerningRun(const std::vector<int8_t>& values)
        {
            Bytes packed;
            for (size_t i = 0; i < values.size();)
            {
                size_t same = 1;
                while (i + same < values.size() && same < 128 && values[i + same] == values[i]) same++;
                if (same >= 3)
                {
                    packed.push_back(static_cast<u8>(0x80 | (same - 1)));
                    packed.push_back(static_cast<u8>(values[i]));
                    i += same;
                    continue;
                }
                size_t n = 0;
                while (i + n < values.size() && n < 128)
                {
                    size_t s = 1;
                    while (i + n + s < values.size() && s < 3 && values[i + n + s] == values[i + n]) s++;
                    if (s >= 3) break;
                    n++;
                }
                packed.push_back(static_cast<u8>(n - 1));
                for (size_t k = 0; k < n; k++) packed.push_back(static_cast<u8>(values[i + k]));
                i += n;
            }
            auto it = knownKerning.find(packed);
            if (it != knownKerning.end())
            {
                return it->second;
            }
            const u32 at = static_cast<u32>(kerningTable.size());
            kerningTable.insert(kerningTable.end(), packed.begin(), packed.end());
            knownKerning[packed] = at;
            return at;
        }
    };

    struct Settings
    {
        u32 bitmap = 0;
        bool lines = false, kerning = true, compress = true;
        bool fit = false;   // a bitmap's outlines moved onto the pixels' edges first, as hinting does
        u32 monospace = 0;
        int baseline = -1, underline = -1, type = -1;
        std::string names[6];
    };

    u8 clampByte(float v) { return static_cast<u8>(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f); }

    // Curves as lines: each in a few straight steps.
    void flatten(std::vector<Command>& contour)
    {
        std::vector<Command> out;
        Point last = { 0, 0 };
        for (const Command& c : contour)
        {
            if (c.kind <= 1)
            {
                out.push_back(c);
            }
            else
            {
                for (u32 s = 1; s <= 6; s++)
                {
                    const float t = static_cast<float>(s) / 6, u = 1 - t;
                    Point p;
                    if (c.kind == 2)
                    {
                        p = { u * u * last.x + 2 * u * t * c.c1.x + t * t * c.to.x, u * u * last.y + 2 * u * t * c.c1.y + t * t * c.to.y };
                    }
                    else
                    {
                        p = { u * u * u * last.x + 3 * u * u * t * c.c1.x + 3 * u * t * t * c.c2.x + t * t * t * c.to.x,
                              u * u * u * last.y + 3 * u * u * t * c.c1.y + 3 * u * t * t * c.c2.y + t * t * t * c.to.y };
                    }
                    out.push_back({ 1, p, p, p });
                }
            }
            last = c.to;
        }
        contour = out;
    }

    // Where an outline is moved to across (or down), to fit the pixels, as Nexgen Cook's pixel editor does it: the places
    // that matter are those of its straight edges along the other way (a stem's sides, a bar's top and bottom) and where
    // it turns back (the top of an O); each goes to a pixel's edge, and what is between is stretched to fit. Down, from
    // the baseline, so that letters' heights agree; across, the glyph's width made whole pixels and each place rounded
    // from the nearer side, so that an O's sides are alike. A stroke keeps its width rounded once, and places a pixel or
    // more apart stay a pixel apart. In the grid's pixels.
    struct Fitting
    {
        std::vector<float> from, to;

        float operator()(float v) const
        {
            if (from.empty()) return v;
            if (from.size() == 1 || v <= from.front()) return v - from.front() + to.front();
            if (v >= from.back()) return v - from.back() + to.back();
            const size_t i = static_cast<size_t>(std::upper_bound(from.begin(), from.end(), v) - from.begin());
            const float t = (v - from[i - 1]) / (from[i] - from[i - 1]);
            return to[i - 1] + (to[i] - to[i - 1]) * t;
        }
    };

    Fitting fitting(const std::vector<std::vector<Point>>& rounds, bool across, float baseline)
    {
        const auto along = [&](const Point& p) { return across ? p.x : p.y; };
        const auto other = [&](const Point& p) { return across ? p.y : p.x; };
        std::vector<float> stops;
        if (!across) stops.push_back(baseline);
        for (const auto& r : rounds)
        {
            const size_t n = r.size();
            for (size_t i = 0; i < n; i++)
            {
                const Point& before = r[(i + n - 1) % n];
                const Point& here = r[i];
                const Point& next = r[(i + 1) % n];
                if (fabsf(along(next) - along(here)) < 0.02f && fabsf(other(next) - other(here)) > 1.0f / 3) stops.push_back((along(here) + along(next)) / 2);
                const float d0 = along(here) - along(before), d1 = along(next) - along(here);
                if (d0 * d1 < 0) stops.push_back(along(here));
            }
        }
        std::sort(stops.begin(), stops.end());
        Fitting f;
        for (const float v : stops)
        {
            if (f.from.empty() || v - f.from.back() > 0.05f) f.from.push_back(v);
        }
        if (f.from.empty()) return f;
        const float first = f.from.front(), last = f.from.back();
        const float left = roundf(first), right = left + std::max(1.0f, roundf(last - first));
        f.to.resize(f.from.size());
        for (size_t i = 0; i < f.from.size(); i++)
        {
            const float v = f.from[i];
            f.to[i] = !across ? roundf(v) : v - first <= last - v ? left + roundf(v - first) : right - roundf(last - v);
        }
        const float middle = (first + last) / 2;
        for (size_t i = 0; i + 1 < f.from.size(); i++)
        {
            const float gap = f.from[i + 1] - f.from[i];
            if (gap < 0.5f || gap >= 2.5f) continue;
            const float wide = std::max(1.0f, roundf(gap));
            if (fabsf(f.from[i + 1] - middle) > fabsf(f.from[i] - middle)) f.to[i] = f.to[i + 1] - wide;
            else f.to[i + 1] = f.to[i] + wide;
            i++;
        }
        for (size_t i = 1; i < f.from.size(); i++)
        {
            if (f.from[i] - f.from[i - 1] >= 0.75f && f.to[i] < f.to[i - 1] + 1) f.to[i] = f.to[i - 1] + 1;
            else if (f.to[i] < f.to[i - 1]) f.to[i] = f.to[i - 1];
        }
        return f;
    }

    // A contour's points, its curves in short straight pieces.
    std::vector<Point> flattened(const std::vector<Command>& contour)
    {
        std::vector<Point> out;
        Point at = {};
        for (const Command& c : contour)
        {
            if (c.kind <= 1)
            {
                out.push_back(c.to);
            }
            else
            {
                for (int k = 1; k <= 16; k++)
                {
                    const float t = static_cast<float>(k) / 16, u = 1 - t;
                    Point p;
                    if (c.kind == 2)
                    {
                        p = { u * u * at.x + 2 * u * t * c.c1.x + t * t * c.to.x, u * u * at.y + 2 * u * t * c.c1.y + t * t * c.to.y };
                    }
                    else
                    {
                        p = { u * u * u * at.x + 3 * u * u * t * c.c1.x + 3 * u * t * t * c.c2.x + t * t * t * c.to.x,
                              u * u * u * at.y + 3 * u * u * t * c.c1.y + 3 * u * t * t * c.c2.y + t * t * t * c.to.y };
                    }
                    out.push_back(p);
                }
            }
            at = c.to;
        }
        // The last point is the first again, as a contour closes.
        if (out.size() > 1 && fabsf(out.back().x - out.front().x) < 1e-5f && fabsf(out.back().y - out.front().y) < 1e-5f) out.pop_back();
        return out;
    }

    bool writeSsfn(Font& font, const Settings& s, Bytes& out, std::string& why, u32& tooBig)
    {
        if (font.glyphs.empty())
        {
            why = "no characters were given";
            return false;
        }
        if (s.lines)
        {
            for (auto& g : font.glyphs) for (auto& c : g.second.contours) flatten(c);
        }
        // How big everything is, in line units, to fit it all in the grid: at least a line of the font, so that a
        // few of its characters are drawn as large as all of them would be.
        float top = font.ascent, bottom = font.descent, wide = 0;
        bool outlines = false;
        float nativePixel = 0;   // of a font of bitmaps only: one of its pixels is one of the grid's
        for (const auto& [code, g] : font.glyphs)
        {
            float left = 0, right = g.advance;
            outlines = outlines || !g.contours.empty();
            for (const Bitmap& b : g.bitmaps)
            {
                nativePixel = nativePixel > 0 ? nativePixel : b.pixel;
                top = std::max(top, b.top);
                bottom = std::min(bottom, b.top - static_cast<float>(b.height) * b.pixel);
                left = std::min(left, b.left);
                right = std::max(right, b.left + static_cast<float>(b.width) * b.pixel);
            }
            for (const auto& contour : g.contours)
            {
                for (const Command& c : contour)
                {
                    for (const Point& p : { c.to, c.c1, c.c2 })
                    {
                        top = std::max(top, p.y);
                        bottom = std::min(bottom, p.y);
                        left = std::min(left, p.x);
                        right = std::max(right, p.x);
                    }
                }
            }
            wide = std::max(wide, right - left);
        }
        const float tall = top - bottom;
        // Outlines fill the grid (its larger side is 255); a bitmap is as many pixels high as asked; a font of bitmaps
        // alone keeps its own pixels, if they fit.
        const bool native = !s.bitmap && !outlines && nativePixel > 0 && std::max(tall, wide) / nativePixel <= 255.5f;
        const float scale = s.bitmap ? static_cast<float>(s.bitmap) / tall : native ? 1.0f / nativePixel : 254.0f / std::max(tall, wide);
        if (s.bitmap && wide * scale > 255)
        {
            why = "a glyph would be wider than 255 pixels: ask for a smaller bitmap";
            return false;
        }
        const u8 gridHigh = static_cast<u8>(std::min(255.0f, ceilf(tall * scale)));
        const u8 baseline = s.baseline >= 0 ? static_cast<u8>(s.baseline) : clampByte(top * scale);
        const u8 underline = s.underline >= 0 ? static_cast<u8>(s.underline)
                                              : std::min<u8>(clampByte(baseline + (font.underline > 0 ? font.underline : tall * 0.08f) * scale), static_cast<u8>(gridHigh > 0 ? gridHigh - 1 : 0));
        const auto gx = [&](float x, float origin) { return (x - origin) * scale; };
        const auto gy = [&](float y) { return (top - y) * scale; };

        Writer w;
        const auto plain = [](const Bitmap& b) {
            for (const u32 c : b.pixels) if ((c >> 24) != 0 && c != 0xFFFFFFFFu) return false;
            return true;
        };
        std::set<u32> colours;
        for (const auto& [code, g] : font.glyphs)
            for (const Bitmap& b : g.bitmaps)
                if (!plain(b))
                    for (const u32 c : b.pixels) if ((c >> 24) != 0 && c != 0xFFFFFFFFu) colours.insert(c);
        // Fewer bits of each channel until there are no more than 254: index 254 is the text's own colour, 255 none.
        u32 drop = 0;
        const auto reduce = [&](u32 c, u32 bits) {
            if (bits == 0) return c;
            const u32 keep = (0xFFu << bits) & 0xFFu, half = 1u << (bits - 1);
            u32 out = 0;
            for (u32 k = 0; k < 32; k += 8) out |= std::min(255u, (((c >> k) & 0xFFu) & keep) + half) << k;
            return out;
        };
        for (; drop < 8; drop++)
        {
            std::set<u32> fewer;
            for (const u32 c : colours) fewer.insert(reduce(c, drop));
            if (fewer.size() <= 254) { colours = fewer; break; }
        }
        std::map<u32, u8> palette;
        for (const u32 c : colours) palette[c] = static_cast<u8>(palette.size());
        u32 tooColourful = 0;

        struct Record { u32 code; Bytes header; std::vector<std::pair<std::pair<u8, u8>, u32>> parts; };
        std::vector<Record> records;
        u8 gridWide = 0;
        for (const auto& [code, g] : font.glyphs)
        {
            float left = 0;
            for (const auto& contour : g.contours) for (const Command& c : contour) for (const Point& p : { c.to, c.c1, c.c2 }) left = std::min(left, p.x);
            const u32 overlap = static_cast<u32>(std::min(63.0f, ceilf(-left * scale - 0.01f)));
            const float origin = -static_cast<float>(overlap) / scale;
            for (const Bitmap& b : g.bitmaps) left = std::min(left, b.left);
            Record r;
            r.code = code;
            u32 glyphWide = 0, glyphHigh = 0;
            const auto emitBitmap = [&](const Bitmap& b, float originX) {
                const u32 tw = static_cast<u32>(std::max(1L, lroundf(static_cast<float>(b.width) * b.pixel * scale)));
                const u32 th = static_cast<u32>(std::max(1L, lroundf(static_cast<float>(b.height) * b.pixel * scale)));
                const long x0 = std::max(0L, lroundf(gx(b.left, originX))), y0 = std::max(0L, lroundf(gy(b.top)));
                if (tw > 256 || th > 256 || x0 > 255 || y0 > 255)
                {
                    tooBig++;
                    return;
                }
                // Nearest pixel: bitmaps made larger or smaller stay sharp.
                std::vector<u32> px(static_cast<size_t>(tw) * th);
                for (u32 y = 0; y < th; y++)
                    for (u32 x = 0; x < tw; x++)
                        px[y * tw + x] = b.pixels[static_cast<size_t>(std::min(b.height - 1, y * b.height / th)) * b.width + std::min(b.width - 1, x * b.width / tw)];
                Bytes bytes;
                if (!plain(b))
                {
                    Bytes indices(px.size());
                    for (size_t i = 0; i < px.size(); i++)
                    {
                        const u32 c = px[i];
                        indices[i] = (c >> 24) == 0 ? 0xFF : c == 0xFFFFFFFFu ? 0xFE : palette[reduce(c, drop)];
                    }
                    Bytes packed;
                    for (size_t i = 0; i < indices.size();)
                    {
                        size_t same = 1;
                        while (i + same < indices.size() && same < 128 && indices[i + same] == indices[i]) same++;
                        if (same >= 2) { packed.push_back(static_cast<u8>(0x80 | (same - 1))); packed.push_back(indices[i]); i += same; continue; }
                        size_t n = 1;
                        while (i + n < indices.size() && n < 128 && !(i + n + 1 < indices.size() && indices[i + n] == indices[i + n + 1])) n++;
                        packed.push_back(static_cast<u8>(n - 1));
                        packed.insert(packed.end(), indices.begin() + static_cast<long>(i), indices.begin() + static_cast<long>(i + n));
                        i += n;
                    }
                    if (packed.size() <= 8192 && tw <= 256 && th <= 256)
                    {
                        bytes = { static_cast<u8>(0xA0 | ((packed.size() - 1) >> 8)), static_cast<u8>((packed.size() - 1) & 0xFF), static_cast<u8>(tw - 1), static_cast<u8>(th - 1) };
                        bytes.insert(bytes.end(), packed.begin(), packed.end());
                    }
                    else
                    {
                        tooColourful++;   // too much for a pixel map: one colour
                    }
                }
                if (bytes.empty())
                {
                    const u32 pitch = (tw + 7) / 8;
                    bytes = { static_cast<u8>(0x80 | (pitch - 1)), static_cast<u8>(th - 1) };
                    for (u32 y = 0; y < th; y++)
                        for (u32 x = 0; x < pitch; x++)
                        {
                            u8 byte = 0;
                            for (u32 k = 0; k < 8 && x * 8 + k < tw; k++) if ((px[y * tw + x * 8 + k] >> 24) >= 128) byte |= static_cast<u8>(1 << k);
                            bytes.push_back(byte);
                        }
                }
                r.parts.push_back({ { static_cast<u8>(x0), static_cast<u8>(y0) }, w.fragment(bytes) });
                glyphWide = std::max<u32>(glyphWide, std::min(255u, static_cast<u32>(x0) + tw));
                glyphHigh = std::max<u32>(glyphHigh, std::min(255u, static_cast<u32>(y0) + th));
            };
            if (s.bitmap)
            {
                // Drawn by stb_truetype's rasteriser, and cut at half: SSFN bitmaps have one bit a pixel.
                std::vector<stbtt_vertex> v;
                if (s.fit)
                {
                    // In the grid's pixels, fitted to them, as lines.
                    std::vector<std::vector<Point>> rounds;
                    for (const auto& contour : g.contours)
                    {
                        std::vector<Point> line = flattened(contour);
                        for (Point& p : line) p = { gx(p.x, origin), gy(p.y) };
                        if (line.size() > 1) rounds.push_back(std::move(line));
                    }
                    const Fitting fx = fitting(rounds, true, 0), fy = fitting(rounds, false, gy(0));
                    for (const auto& ring : rounds)
                    {
                        for (size_t i = 0; i <= ring.size(); i++)
                        {
                            const Point& p = ring[i % ring.size()];
                            stbtt_vertex x = {};
                            x.type = static_cast<unsigned char>(i == 0 ? STBTT_vmove : STBTT_vline);
                            x.x = static_cast<short>(lroundf(fx(p.x) * 16));
                            x.y = static_cast<short>(lroundf(-fy(p.y) * 16));
                            v.push_back(x);
                        }
                    }
                }
                for (const auto& contour : s.fit ? std::vector<std::vector<Command>>() : g.contours)
                {
                    for (const Command& c : contour)
                    {
                        stbtt_vertex x = {};
                        x.type = static_cast<unsigned char>(c.kind == 0 ? STBTT_vmove : c.kind == 1 ? STBTT_vline : c.kind == 2 ? STBTT_vcurve : STBTT_vcubic);
                        const auto set = [&](short& vx, short& vy, const Point& p) { vx = static_cast<short>(lroundf(gx(p.x, origin) * 16)); vy = static_cast<short>(lroundf(-gy(p.y) * 16)); };
                        set(x.x, x.y, c.to);
                        set(x.cx, x.cy, c.c1);
                        set(x.cx1, x.cy1, c.c2);
                        v.push_back(x);
                    }
                }
                u32 right = 0;
                for (const stbtt_vertex& x : v) right = std::max(right, static_cast<u32>(std::max(0, (x.x + 15) / 16)));
                const u32 pixelsWide = std::min(256u, std::max(1u, right + 1)), pitch = (pixelsWide + 7) / 8;
                for (const Bitmap& b : g.bitmaps)
                {
                    emitBitmap(b, origin);
                }
                if (!v.empty())
                {
                    Bytes pixels(pitch * 8 * gridHigh);
                    stbtt__bitmap b = { static_cast<int>(pitch * 8), static_cast<int>(gridHigh), static_cast<int>(pitch * 8), pixels.data() };
                    stbtt_Rasterize(&b, 0.35f, v.data(), static_cast<int>(v.size()), 1.0f / 16, 1.0f / 16, 0, 0, 0, 0, 1, nullptr);
                    Bytes bits = { static_cast<u8>(0x80 | (pitch - 1)), static_cast<u8>(gridHigh - 1) };
                    for (u32 y = 0; y < gridHigh; y++)
                    {
                        for (u32 x = 0; x < pitch; x++)
                        {
                            u8 byte = 0;
                            for (u32 k = 0; k < 8; k++) if (pixels[y * pitch * 8 + x * 8 + k] >= 128) byte |= static_cast<u8>(1 << k);
                            bits.push_back(byte);
                        }
                    }
                    r.parts.push_back({ { u8(0), u8(0) }, w.fragment(bits) });
                    glyphWide = std::max(glyphWide, pixelsWide);
                    glyphHigh = std::max<u32>(glyphHigh, gridHigh);
                }
            }
            else
            {
                for (const auto& contour : g.contours)
                {
                    if (contour.size() < 2)
                    {
                        continue;
                    }
                    // Each contour is moved to the corner of its own box, so that the same shape elsewhere is shared.
                    u32 minX = 255, minY = 255;
                    struct Six { u8 v[6]; };
                    std::vector<Six> points;
                    for (const Command& c : contour)
                    {
                        Six p = { { clampByte(gx(c.to.x, origin)), clampByte(gy(c.to.y)), clampByte(gx(c.c1.x, origin)), clampByte(gy(c.c1.y)), clampByte(gx(c.c2.x, origin)), clampByte(gy(c.c2.y)) } };
                        if (gx(c.to.x, origin) > 255.5f || gy(c.to.y) > 255.5f) tooBig++;
                        const u32 used = c.kind == 3 ? 6 : c.kind == 2 ? 4 : 2;
                        for (u32 k = 0; k < used; k += 2)
                        {
                            minX = std::min<u32>(minX, p.v[k]);
                            minY = std::min<u32>(minY, p.v[k + 1]);
                            glyphWide = std::max<u32>(glyphWide, p.v[k] + 1u);
                            glyphHigh = std::max<u32>(glyphHigh, p.v[k + 1] + 1u);
                        }
                        points.push_back(p);
                    }
                    const u32 n = static_cast<u32>(contour.size()) - 1;
                    if (n >= 16384)
                    {
                        continue;
                    }
                    Bytes bytes;
                    if (n < 64) bytes.push_back(static_cast<u8>(n));
                    else { bytes.push_back(static_cast<u8>(0x40 | (n >> 8))); bytes.push_back(static_cast<u8>(n & 0xFF)); }
                    Bytes kinds((contour.size() + 3) / 4, 0);
                    for (size_t i = 0; i < contour.size(); i++)
                    {
                        kinds[i >> 2] |= static_cast<u8>((i == 0 ? 0 : contour[i].kind) << ((i & 3) << 1));
                    }
                    bytes.insert(bytes.end(), kinds.begin(), kinds.end());
                    for (size_t i = 0; i < contour.size(); i++)
                    {
                        const u32 used = i == 0 ? 2 : contour[i].kind == 3 ? 6 : contour[i].kind == 2 ? 4 : 2;
                        for (u32 k = 0; k < used; k++)
                        {
                            bytes.push_back(static_cast<u8>(points[i].v[k] - (k & 1 ? minY : minX)));
                        }
                    }
                    r.parts.push_back({ { static_cast<u8>(minX), static_cast<u8>(minY) }, w.fragment(bytes) });
                }
                for (const Bitmap& b : g.bitmaps)
                {
                    emitBitmap(b, origin);
                }
            }
            // The renderer takes the overlap off the advance, as it draws the glyph that much to the left.
            u32 advance = static_cast<u32>(std::max(0L, lroundf(g.advance * scale))) + overlap;
            if (s.monospace)
            {
                advance = (advance + s.monospace - 1) / s.monospace * s.monospace;
            }
            r.header = { static_cast<u8>(overlap), 0, static_cast<u8>(std::min(255u, glyphWide)), static_cast<u8>(std::min(255u, glyphHigh)), static_cast<u8>(std::min(255u, advance)), 0 };
            gridWide = std::max(gridWide, r.header[2]);
            records.push_back(std::move(r));
        }

        // Kerning: for each first letter, groups of the letters after it, each pointing into the kerning table.
        std::map<u32, u32> kerningOf;   // a first letter, and its kerning group fragment
        if (s.kerning && !font.kerning.empty())
        {
            std::map<u32, std::vector<std::pair<u32, int8_t>>> byFirst;
            for (const auto& [pair, value] : font.kerning)
            {
                const long v = lroundf(value * scale);
                if (v < -1 || v > 1)
                {
                    byFirst[pair.first].push_back({ pair.second, static_cast<int8_t>(std::max(-128L, std::min(127L, v))) });
                }
            }
            for (auto& [first, list] : byFirst)
            {
                Bytes groups;
                u32 count = 0;
                for (size_t i = 0; i < list.size() && count < 1024;)
                {
                    // Close together, they share a group, with zeros between.
                    size_t j = i + 1;
                    while (j < list.size() && list[j].first - list[j - 1].first <= 8) j++;
                    const u32 from = list[i].first, to = list[j - 1].first;
                    std::vector<int8_t> values(to - from + 1, 0);
                    for (size_t k = i; k < j; k++) values[list[k].first - from] = list[k].second;
                    const u32 offset = w.kerningRun(values);
                    if (offset >= (1u << 20))
                    {
                        why = "too much kerning";
                        return false;
                    }
                    groups.push_back(static_cast<u8>(from & 0xFF));
                    groups.push_back(static_cast<u8>((from >> 8) & 0xFF));
                    groups.push_back(static_cast<u8>((from >> 16) & 0xF));
                    groups.push_back(static_cast<u8>(to & 0xFF));
                    groups.push_back(static_cast<u8>((to >> 8) & 0xFF));
                    groups.push_back(static_cast<u8>(((to >> 16) & 0xF) | (((offset >> 16) & 0xF) << 4)));
                    groups.push_back(static_cast<u8>(offset & 0xFF));
                    groups.push_back(static_cast<u8>((offset >> 8) & 0xFF));
                    count++;
                    i = j;
                }
                Bytes fragment = { static_cast<u8>(0xC0 | ((count - 1) >> 8)), static_cast<u8>((count - 1) & 0xFF) };
                fragment.insert(fragment.end(), groups.begin(), groups.end());
                kerningOf[first] = w.fragment(fragment);
            }
        }

        // The header, its names, the fragments, the characters, the kerning, and the end.
        Bytes head(32, 0);
        memcpy(head.data(), "SFN2", 4);
        head[8] = static_cast<u8>(s.type >= 0 ? s.type : font.type >= 0 ? font.type : 1);
        head[10] = gridWide;
        head[11] = gridHigh;
        head[12] = baseline;
        head[13] = underline;
        for (u32 i = 0; i < 6; i++)
        {
            std::string name = !s.names[i].empty() ? s.names[i] : font.names[i];
            if (name.size() > 255) name.resize(255);
            put(head, name);
            head.push_back(0);
        }
        const u32 fragmentsAt = static_cast<u32>(head.size());
        const u32 charactersAt = fragmentsAt + static_cast<u32>(w.fragments.size());
        Bytes characters;
        u32 next = 0;
        const auto skip = [&](u32 gap) {
            while (gap)
            {
                if (gap >= 65536) { characters.push_back(0xFF); gap -= 65536; }
                else if (gap > 64) { const u32 n = std::min(gap, 16128u); characters.push_back(static_cast<u8>(0xC0 | ((n - 1) >> 8))); characters.push_back(static_cast<u8>((n - 1) & 0xFF)); gap -= n; }
                else { characters.push_back(static_cast<u8>(0x80 | (gap - 1))); gap = 0; }
            }
        };
        for (Record& r : records)
        {
            skip(r.code - next);
            next = r.code + 1;
            std::vector<std::pair<std::pair<u8, u8>, u32>> parts;
            if (kerningOf.count(r.code)) parts.push_back({ { u8(1), u8(0) }, kerningOf[r.code] });
            parts.insert(parts.end(), r.parts.begin(), r.parts.end());
            if (parts.size() > 255) parts.resize(255);
            bool large = false;
            for (const auto& p : parts) large = large || fragmentsAt + p.second >= (1u << 24);
            r.header[0] = static_cast<u8>(r.header[0] | (large ? 0x40 : 0));
            r.header[1] = static_cast<u8>(parts.size());
            characters.insert(characters.end(), r.header.begin(), r.header.end());
            for (const auto& p : parts)
            {
                const u32 at = fragmentsAt + p.second;
                characters.push_back(p.first.first);
                characters.push_back(p.first.second);
                for (u32 k = 0; k < (large ? 4u : 3u); k++) characters.push_back(static_cast<u8>(at >> (k * 8)));
            }
        }
        skip(0x110000 - next);

        out = head;
        out.insert(out.end(), w.fragments.begin(), w.fragments.end());
        out.insert(out.end(), characters.begin(), characters.end());
        const u32 kerningAt = w.kerningTable.empty() ? 0 : static_cast<u32>(out.size());
        out.insert(out.end(), w.kerningTable.begin(), w.kerningTable.end());
        const u32 coloursAt = palette.empty() ? 0 : static_cast<u32>(out.size());
        for (const auto& [c, index] : palette)
        {
            (void)index;   // in the order the map gives them, which is their index
            for (u32 k = 0; k < 4; k++) out.push_back(static_cast<u8>(c >> (k * 8)));
        }
        put(out, "2NFS");
        const auto set32 = [&](u32 at, u32 v) { for (u32 k = 0; k < 4; k++) out[at + k] = static_cast<u8>(v >> (k * 8)); };
        set32(4, static_cast<u32>(out.size()));
        out[14] = static_cast<u8>(fragmentsAt & 0xFF);
        out[15] = static_cast<u8>(fragmentsAt >> 8);
        set32(16, charactersAt);
        set32(24, kerningAt);
        set32(28, coloursAt);
        if (tooColourful)
        {
            fprintf(stderr, "%u bitmaps had too much colour for a pixel map, and are one colour\n", tooColourful);
        }
        return true;
    }

    Bytes gzip(const Bytes& data)
    {
        size_t size = 0;
        u8* packed = deflateBytes(data.data(), data.size(), size, 9);
        Bytes out = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 2, 0xFF };
        out.insert(out.end(), packed, packed + size);
        freeImage(packed);
        const u32 crc = crc32Of(data.data(), data.size()), length = static_cast<u32>(data.size());
        for (u32 k = 0; k < 4; k++) out.push_back(static_cast<u8>(crc >> (k * 8)));
        for (u32 k = 0; k < 4; k++) out.push_back(static_cast<u8>(length >> (k * 8)));
        return out;
    }

    // An outline as --list writes it: M, L, Q (control, point), C (two controls, point) and Z, in line units.
    bool parsePath(const std::string& text, std::vector<std::vector<Command>>& contours)
    {
        contours.clear();
        const char* p = text.c_str();
        const auto number = [&](float& v) {
            while (*p == ' ' || *p == ',') p++;
            char* end = nullptr;
            v = strtof(p, &end);
            if (end == p) return false;
            p = end;
            return true;
        };
        while (*p)
        {
            while (*p == ' ' || *p == ',') p++;
            const char c = *p;
            if (c == 0) break;
            p++;
            Command cmd = {};
            if (c == 'Z' || c == 'z')
            {
                continue;
            }
            if (c == 'M')
            {
                cmd.kind = 0;
                if (!number(cmd.to.x) || !number(cmd.to.y)) return false;
                cmd.c1 = cmd.c2 = cmd.to;
                contours.emplace_back();
            }
            else if (c == 'L')
            {
                cmd.kind = 1;
                if (!number(cmd.to.x) || !number(cmd.to.y)) return false;
                cmd.c1 = cmd.c2 = cmd.to;
            }
            else if (c == 'Q')
            {
                cmd.kind = 2;
                if (!number(cmd.c1.x) || !number(cmd.c1.y) || !number(cmd.to.x) || !number(cmd.to.y)) return false;
                cmd.c2 = cmd.c1;
            }
            else if (c == 'C')
            {
                cmd.kind = 3;
                if (!number(cmd.c1.x) || !number(cmd.c1.y) || !number(cmd.c2.x) || !number(cmd.c2.y) || !number(cmd.to.x) || !number(cmd.to.y)) return false;
            }
            else
            {
                return false;
            }
            if (contours.empty()) return false;
            contours.back().push_back(cmd);
        }
        return true;
    }

    // Pixels as --edits and --list give them: its top left corner, the size of a pixel, its width and height, then
    // each pixel as 8 hex digits, AARRGGBB, top row first.
    bool parseBitmap(const char* p, Bitmap& b)
    {
        char* end = nullptr;
        b.left = strtof(p, &end);
        b.top = strtof(end, &end);
        b.pixel = strtof(end, &end);
        b.width = static_cast<u32>(strtoul(end, &end, 10));
        b.height = static_cast<u32>(strtoul(end, &end, 10));
        if (!(b.pixel > 0) || b.width == 0 || b.height == 0 || b.width > 255 || b.height > 255) return false;
        p = end;
        while (*p == ' ') p++;
        const size_t count = static_cast<size_t>(b.width) * b.height;
        if (strlen(p) < count * 8) return false;
        b.pixels.resize(count);
        for (size_t i = 0; i < count; i++)
        {
            u32 v = 0;
            for (int k = 0; k < 8; k++)
            {
                const char c = *p++;
                const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) return false;
                v = v << 4 | static_cast<u32>(d);
            }
            b.pixels[i] = v;
        }
        return true;
    }

    std::string bitmapText(const Bitmap& b)
    {
        char head[96];
        snprintf(head, sizeof(head), "%.6g %.6g %.6g %u %u ", b.left, b.top, b.pixel, b.width, b.height);
        std::string out = head;
        out.reserve(out.size() + b.pixels.size() * 8);
        static const char digits[] = "0123456789ABCDEF";
        for (const u32 v : b.pixels)
        {
            for (int k = 28; k >= 0; k -= 4) out += digits[(v >> k) & 15];
        }
        return out;
    }

    // Glyphs made by hand, one a line: its code point, its advance and its outline, as --list gives them; or its
    // code point, its advance, "bitmap" and its pixels, as --list's "bitmaps" gives them.
    bool readEdits(const fs::path& path, Font& font, std::string& why)
    {
        Bytes text;
        if (!readAll(path, text))
        {
            why = "can't be read";
            return false;
        }
        std::string line;
        u32 number = 0;
        text.push_back('\n');
        for (const u8 c : text)
        {
            if (c != '\n')
            {
                if (c != '\r') line += static_cast<char>(c);
                continue;
            }
            number++;
            if (line.empty() || line[0] == '#')
            {
                line.clear();
                continue;
            }
            char* end = nullptr;
            const u32 code = static_cast<u32>(strtoul(line.c_str(), &end, 0));
            const float advance = strtof(end, &end);
            Glyph g;
            g.advance = advance;
            while (*end == ' ') end++;
            bool good = code < 0x110000;
            if (good && strncmp(end, "bitmap", 6) == 0)
            {
                Bitmap b;
                good = parseBitmap(end + 6, b);
                g.bitmaps.push_back(std::move(b));
            }
            else
            {
                good = good && parsePath(end, g.contours);
            }
            if (!good)
            {
                why = "line " + std::to_string(number) + " isn't a code point, an advance and an outline or a bitmap";
                return false;
            }
            font.glyphs[code] = std::move(g);
            line.clear();
        }
        return true;
    }

    // Kerning given by hand, a pair a line: the left character's code point, the right one's, and how much nearer (less
    // than 0) or further apart they are, in line units, as --list gives them. 0 takes a pair out.
    bool readKerning(const fs::path& path, Font& font, std::string& why)
    {
        Bytes text;
        if (!readAll(path, text))
        {
            why = "can't be read";
            return false;
        }
        text.push_back(0);
        const char* p = reinterpret_cast<const char*>(text.data());
        u32 number = 0;
        while (*p)
        {
            number++;
            const char* end = strchr(p, '\n');
            const std::string line(p, end ? static_cast<size_t>(end - p) : strlen(p));
            p = end ? end + 1 : p + strlen(p);
            const size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] == '#') continue;
            char* at = nullptr;
            const u32 left = static_cast<u32>(strtoul(line.c_str(), &at, 0));
            char* after = nullptr;
            const u32 right = static_cast<u32>(strtoul(at, &after, 0));
            char* last = nullptr;
            const float amount = strtof(after, &last);
            if (after == at || last == after || left >= 0x110000 || right >= 0x110000)
            {
                why = "line " + std::to_string(number) + " isn't two code points and an amount";
                return false;
            }
            if (amount == 0) font.kerning.erase({ left, right });
            else font.kerning[{ left, right }] = amount;
        }
        return true;
    }

    std::string jsonText(const std::string& text)
    {
        std::string out = "\"";
        for (const char c : text)
        {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<u8>(c) < 32 ? ' ' : c;
        }
        return out + "\"";
    }

    // A font's glyphs, a line of JSON each, for a program that shows them: their outlines as SVG paths, in line units
    // with y up from the baseline. The first line says what the font is.
    int list(const fs::path& path, const Choice& asked)
    {
        Bytes data;
        if (!readAll(path, data) || data.size() < 12)
        {
            fprintf(stderr, "%s: can't be read\n", path.string().c_str());
            return 1;
        }
        Font font;
        Choice all;
        all.face = asked.face;
        all.glyphs = asked.glyphs;   // an image font's characters
        std::string why;
        u32 added = 0, bitmaps = 0;
        if (!readFont(data, path, all, true, font, added, bitmaps, why))
        {
            fprintf(stderr, "%s: %s\n", path.string().c_str(), why.c_str());
            return 1;
        }
        printf("{\"name\":%s,\"family\":%s,\"subfamily\":%s,\"ascent\":%.4f,\"descent\":%.4f,\"glyphs\":%zu,\"face\":%d,\"faces\":%d,\"bitmaps\":%u}\n",
               jsonText(font.names[0]).c_str(), jsonText(font.names[1]).c_str(), jsonText(font.names[2]).c_str(), font.ascent, font.descent,
               font.glyphs.size(), asked.face, facesOf(data), bitmaps);
        std::string line;
        char number[64];
        for (const auto& [code, g] : font.glyphs)
        {
            line.clear();
            for (const auto& contour : g.contours)
            {
                for (const Command& c : contour)
                {
                    if (c.kind == 0) snprintf(number, sizeof(number), "M%.4g %.4g", c.to.x, c.to.y);
                    else if (c.kind == 1) snprintf(number, sizeof(number), "L%.4g %.4g", c.to.x, c.to.y);
                    else if (c.kind == 2) snprintf(number, sizeof(number), "Q%.4g %.4g %.4g %.4g", c.c1.x, c.c1.y, c.to.x, c.to.y);
                    else snprintf(number, sizeof(number), "C%.4g %.4g %.4g %.4g %.4g %.4g", c.c1.x, c.c1.y, c.c2.x, c.c2.y, c.to.x, c.to.y);
                    line += number;
                }
                line += "Z";
            }
            for (const Bitmap& b : g.bitmaps)
            {
                for (u32 y = 0; y < b.height; y++)
                {
                    for (u32 x = 0; x < b.width;)
                    {
                        if ((b.pixels[y * b.width + x] >> 24) < 128) { x++; continue; }
                        u32 to = x;
                        while (to < b.width && (b.pixels[y * b.width + to] >> 24) >= 128) to++;
                        const float l = b.left + static_cast<float>(x) * b.pixel, r = b.left + static_cast<float>(to) * b.pixel;
                        const float t = b.top - static_cast<float>(y) * b.pixel, u = t - b.pixel;
                        snprintf(number, sizeof(number), "M%.4g %.4gL%.4g %.4gL%.4g %.4gL%.4g %.4gZ", l, t, r, t, r, u, l, u);
                        line += number;
                        x = to;
                    }
                }
            }
            std::string pixels;
            for (const Bitmap& b : g.bitmaps)
            {
                pixels += pixels.empty() ? ",\"bitmaps\":[\"" : ",\"";
                pixels += bitmapText(b) + "\"";
            }
            if (!pixels.empty()) pixels += "]";
            printf("{\"code\":%u,\"advance\":%.4f,\"path\":\"%s\"%s}\n", code, g.advance, line.c_str(), pixels.c_str());
        }
        // Then its kerning: each pair, and how much nearer (less than 0) or further apart, in line units.
        for (const auto& [pair, value] : font.kerning)
        {
            if (font.glyphs.count(pair.first) && font.glyphs.count(pair.second))
            {
                printf("{\"kern\":[%u,%u,%.4f]}\n", pair.first, pair.second, value);
            }
        }
        return 0;
    }

    int info(const fs::path& path)
    {
        Bytes file, data;
        if (!readAll(path, file) || !unpackSsfn(file, data))
        {
            fprintf(stderr, "%s: not an SSFN 2 font\n", path.string().c_str());
            return 1;
        }
        static const char* families[] = { "serif", "sans", "decor", "mono", "hand" };
        printf("%s\n  %s, grid %u by %u, baseline %u, underline %u, %u bytes%s\n", path.string().c_str(),
               (data[8] & 15) < 5 ? families[data[8] & 15] : "?", data[10], data[11], data[12], data[13], readU32(&data[4]), file[0] == 0x1F ? " (gzipped)" : "");
        const u32 style = data[8] >> 4;
        if (style & 3) printf("  %s%s\n", style & 1 ? "bold " : "", style & 2 ? "italic" : "");
        static const char* labels[] = { "name", "family", "subfamily", "version", "maker", "license" };
        u32 at = 32;
        for (u32 i = 0; i < 6; i++)
        {
            const std::string name(reinterpret_cast<const char*>(&data[at]));
            at += static_cast<u32>(name.size()) + 1;
            if (!name.empty()) printf("  %-9s %s\n", labels[i], name.c_str());
        }
        // The characters it has, as ranges.
        const u8* p = &data[readU32(&data[16])];
        const u8* end = &data[readU32(&data[4]) - 4];
        u32 count = 0, kerned = 0, runFrom = 0, runTo = 0;
        bool inRun = false;
        std::string ranges;
        const auto close = [&] {
            if (!inRun) return;
            char text[40];
            snprintf(text, sizeof(text), runFrom == runTo ? "U+%04X " : "U+%04X-%04X ", runFrom, runTo);
            ranges += text;
            inRun = false;
        };
        for (u32 code = 0; code < 0x110000 && p < end;)
        {
            if (p[0] == 0xFF) { close(); code += 65536; p++; continue; }
            if ((p[0] & 0xC0) == 0xC0) { close(); code += (((p[0] & 0x3F) << 8) | p[1]) + 1; p += 2; continue; }
            if ((p[0] & 0xC0) == 0x80) { close(); code += (p[0] & 0x3F) + 1; p++; continue; }
            const bool large = (p[0] & 0x40) != 0;
            for (u32 n = 0; n < p[1]; n++)
            {
                const u8* d = p + 6 + n * (large ? 6 : 5);
                const u32 offset = large ? readU32(d + 2) : (d[2] | (d[3] << 8) | (d[4] << 16));
                if (!(d[0] == 255 && d[1] == 255) && offset < data.size() && (data[offset] & 0xE0) == 0xC0) { kerned++; break; }
            }
            if (!inRun) { inRun = true; runFrom = code; }
            runTo = code;
            count++;
            p += 6 + p[1] * (large ? 6 : 5);
            code++;
        }
        close();
        printf("  %u characters, %u with kerning\n  %s\n", count, kerned, ranges.c_str());
        return 0;
    }
}

int cookFont(int argc, char** argv)
{
    Settings s;
    Choice choice;
    std::vector<std::pair<fs::path, Choice>> inputs;
    std::vector<std::pair<u32, u32>> copies;
    std::vector<fs::path> edits, kernings;
    std::vector<std::string> paths;
    const auto path = [](const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); };
    const auto wrong = [](const std::string& why) { fprintf(stderr, "%s\ncook font --help says what can be asked.\n", why.c_str()); return 2; };
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        const auto is = [&](const char* small, const char* full) { return a == small || a == full; };
        const auto value = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (is("-h", "--help")) { fputs(kFontHelp, stdout); return 0; }
        if (a == "--blocks") { for (const Block& b : kBlocks) printf("U+%04X-%04X  %s\n", b.from, b.to, b.name); return 0; }
        if (a == "--list") { return i + 1 < argc ? list(path(argv[i + 1]), choice) : wrong("--list needs a font"); }
        if (a == "--info") { return i + 1 < argc ? info(path(argv[i + 1])) : wrong("--info needs a font"); }
        if (is("-r", "--range"))
        {
            const std::string from = value();
            u32 a1 = 0, a2 = 0;
            if (parseCode(from, a1))
            {
                if (!parseCode(value(), a2) || a2 < a1) return wrong("a range is two code points, the first not after the second");
                choice.ranges.push_back({ a1, a2 });
                continue;
            }
            // Its name, with spaces or dashes, in any case; or the start of only one name, as latin-1.
            const auto simple = [](std::string t) {
                for (char& c : t) c = static_cast<char>(c == ' ' ? '-' : c >= 'A' && c <= 'Z' ? c + 32 : c);
                return t;
            };
            const std::string asked = simple(from);
            const Block* exact = nullptr;
            std::vector<const Block*> starting;
            for (const Block& b : kBlocks)
            {
                const std::string name = simple(b.name);
                if (name == asked) exact = &b;
                else if (name.compare(0, asked.size(), asked) == 0) starting.push_back(&b);
            }
            const Block* block = exact ? exact : starting.size() == 1 ? starting[0] : nullptr;
            if (block == nullptr)
            {
                return wrong(starting.size() > 1 ? "\"" + from + "\" begins the names of several Unicode blocks: cook font --blocks lists them"
                                                 : "no Unicode block is called \"" + from + "\": cook font --blocks lists them");
            }
            choice.ranges.push_back({ block->from, block->to });
        }
        else if (a == "--codes")
        {
            // 65,0x41-0x5A,U+00C0-U+00FF: what a program chose, one by one.
            std::string list = value() + ",";
            for (size_t at = 0, comma; (comma = list.find(',', at)) != std::string::npos; at = comma + 1)
            {
                const std::string item = list.substr(at, comma - at);
                if (item.empty()) continue;
                const size_t dash = item.find('-', 1);
                u32 c1 = 0, c2 = 0;
                if (!parseCode(item.substr(0, dash), c1) || !parseCode(dash == std::string::npos ? item.substr(0, dash) : item.substr(dash + 1), c2) || c2 < c1)
                {
                    return wrong("--codes is a list of code points and ranges, as 65,0x41-0x5A,U+00C0-U+00FF, not \"" + item + "\"");
                }
                choice.ranges.push_back({ c1, c2 });
            }
            if (choice.ranges.empty()) choice.ranges.push_back({ 0x110000, 0x110000 });   // none at all
        }
        else if (a == "--sample")
        {
            Bytes text;
            const std::string name = value();
            if (!readAll(path(name), text)) return wrong(name + " can't be read");
            codesOf(text, choice.sample);
            choice.hasSample = true;
        }
        else if (a == "--glyphs") { choice.glyphs = value(); if (choice.glyphs.empty()) return wrong("--glyphs needs the characters of the picture"); }
        else if (a == "--face") { choice.face = atoi(value().c_str()); if (choice.face < 0) return wrong("--face is 0 or more"); }
        else if (a == "--scale") { choice.scale = static_cast<float>(atof(value().c_str())); if (choice.scale <= 0) return wrong("--scale is more than 0"); }
        else if (is("-S", "--skip")) { u32 c; if (!parseCode(value(), c)) return wrong("--skip needs a code point"); g_skip.insert(c); }
        else if (a == "--kerning") { const std::string v = value(); if (v.empty()) return wrong("--kerning needs a file"); kernings.push_back(path(v)); }
        else if (a == "--edits") { const std::string v = value(); if (v.empty()) return wrong("--edits needs a file"); edits.push_back(path(v)); }
        else if (is("-c", "--copy"))
        {
            const std::string v = value();
            const size_t eq = v.find('=');
            u32 from, to;
            if (eq == std::string::npos || !parseCode(v.substr(0, eq), from) || !parseCode(v.substr(eq + 1), to)) return wrong("--copy is FROM=TO, as U+0041=U+E000");
            copies.push_back({ from, to });
        }
        else if (is("-R", "--replace")) g_replace = true;
        else if (is("-B", "--bitmap")) { s.bitmap = static_cast<u32>(atoi(value().c_str())); if (s.bitmap < 4 || s.bitmap > 255) return wrong("a bitmap is 4 to 255 pixels high"); }
        else if (is("-L", "--lines")) s.lines = true;
        else if (a == "--fit") s.fit = true;
        else if (is("-M", "--monospace")) { s.monospace = static_cast<u32>(atoi(value().c_str())); if (s.monospace < 1 || s.monospace > 255) return wrong("--monospace is 1 to 255"); }
        else if (is("-K", "--no-kerning")) s.kerning = false;
        else if (is("-b", "--baseline")) { s.baseline = atoi(value().c_str()); if (s.baseline < 0 || s.baseline > 255) return wrong("--baseline is 0 to 255"); }
        else if (is("-u", "--underline")) { s.underline = atoi(value().c_str()); if (s.underline < 0 || s.underline > 255) return wrong("--underline is 0 to 255"); }
        else if (is("-t", "--type"))
        {
            const std::string v = value();
            static const char* families[] = { "serif", "sans", "decor", "mono", "hand" };
            int type = -1;
            for (int k = 0; k < 5; k++) if (v.find(families[k]) != std::string::npos) type = k;
            if (type < 0) return wrong("--type names serif, sans, decor, mono or hand");
            if (v.find("bold") != std::string::npos) type |= 0x10;
            if (v.find("italic") != std::string::npos) type |= 0x20;
            s.type = type;
        }
        else if (is("-n", "--name")) s.names[0] = value();
        else if (is("-f", "--family")) s.names[1] = value();
        else if (is("-s", "--subfamily")) s.names[2] = value();
        else if (is("-v", "--version")) s.names[3] = value();
        else if (is("-m", "--maker")) s.names[4] = value();
        else if (is("-l", "--license")) s.names[5] = value();
        else if (is("-U", "--uncompressed")) s.compress = false;
        else if (is("-q", "--quiet")) g_quiet = true;
        else if (a.size() > 1 && a[0] == '-') return wrong(a + " isn't an option");
        else
        {
            paths.push_back(a);
            inputs.push_back({ path(a), choice });
            choice = Choice();
        }
    }
    if (s.fit && s.bitmap == 0)
    {
        return wrong("--fit is for a bitmap: give --bitmap PIXELS too");
    }
    if (inputs.empty() || (inputs.size() < 2 && edits.empty()))
    {
        return wrong("a font, or more (or --edits alone), and the font to make must be given");
    }
    const fs::path to = inputs.back().first;
    inputs.pop_back();

    Font font;
    bool failed = false;
    for (const auto& [from, which] : inputs)
    {
        Bytes data;
        std::string why;
        u32 added = 0, bitmaps = 0;
        const std::string name = from.string();
        if (!readAll(from, data) || data.size() < 12)
        {
            fprintf(stderr, "%s: can't be read\n", name.c_str());
            failed = true;
            continue;
        }
        if (!readFont(data, from, which, s.kerning, font, added, bitmaps, why))
        {
            fprintf(stderr, "%s: %s\n", name.c_str(), why.c_str());
            failed = true;
            continue;
        }
        if (added == 0)
        {
            fprintf(stderr, "%s: has none of the characters asked for\n", name.c_str());
            failed = true;
        }
        else if (!g_quiet)
        {
            if (bitmaps) printf("%s: %u characters, %u of them bitmaps\n", name.c_str(), added, bitmaps);
            else printf("%s: %u characters\n", name.c_str(), added);
        }
    }
    for (const auto& [from, code] : copies)
    {
        auto it = font.glyphs.find(from);
        if (it == font.glyphs.end())
        {
            fprintf(stderr, "U+%04X can't be copied: no font gave it\n", from);
            failed = true;
            continue;
        }
        font.glyphs[code] = it->second;
    }
    for (const fs::path& file : edits)
    {
        std::string why;
        if (!readEdits(file, font, why))
        {
            fprintf(stderr, "%s: %s\n", file.string().c_str(), why.c_str());
            failed = true;
        }
    }
    for (const fs::path& file : kernings)
    {
        std::string why;
        if (!readKerning(file, font, why))
        {
            fprintf(stderr, "%s: %s\n", file.string().c_str(), why.c_str());
            failed = true;
        }
    }
    for (const u32 code : g_skip)
    {
        font.glyphs.erase(code);
    }

    Bytes out;
    std::string why;
    u32 tooBig = 0;
    if (!writeSsfn(font, s, out, why, tooBig))
    {
        fprintf(stderr, "%s: %s\n", to.string().c_str(), why.c_str());
        return 1;
    }
    if (tooBig)
    {
        fprintf(stderr, "%s: %u points fell outside the grid and were moved to its edge\n", to.string().c_str(), tooBig);
    }
    const Bytes file = s.compress ? gzip(out) : out;
    std::ofstream write(to, std::ios::binary);
    write.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!write)
    {
        fprintf(stderr, "%s: can't be written\n", to.string().c_str());
        return 1;
    }
    if (!g_quiet)
    {
        printf("%s: %zu characters, %zu bytes%s\n", to.string().c_str(), font.glyphs.size(), file.size(), s.compress ? " gzipped" : "");
    }
    return failed ? 1 : 0;
}
