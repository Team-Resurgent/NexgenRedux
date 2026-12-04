// Bitmap fonts for cook font: BDF, PSF 1 and 2 (console fonts), GNU Unifont .hex, BMFont (.fnt beside its pictures),
// Windows .fnt and .fon, and the engine's own image fonts (a strip of glyphs in a picture). Each becomes glyphs of
// pixels, in line units like outlines, so they merge with outline fonts and are written as SSFN bitmaps, or as pixel
// maps where they have colour.
#include "tools/cook/font.h"
#include "base/endian.h"
#include "base/utf8.h"

#include "assets/decode.h"

#include <algorithm>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace fs = std::filesystem;

using nx::readU16;
using nx::readU32;
using nx::utf8Next;

namespace cookfont
{
    namespace
    {
        constexpr u32 kWhite = 0xFFFFFFFFu;

        bool hasExtension(const fs::path& path, const char* extension)
        {
            std::string e = path.extension().string();
            for (char& c : e) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            return e == extension;
        }

        int hexDigit(char c)
        {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        }

        std::vector<std::string> linesOf(const Bytes& file)
        {
            std::vector<std::string> lines;
            std::string line;
            for (const u8 c : file)
            {
                if (c == '\n')
                {
                    lines.push_back(line);
                    line.clear();
                }
                else if (c != '\r')
                {
                    line += static_cast<char>(c);
                }
            }
            if (!line.empty()) lines.push_back(line);
            return lines;
        }

        bool startsWith(const std::string& line, const char* word)
        {
            const size_t n = strlen(word);
            return line.compare(0, n, word) == 0 && (line.size() == n || line[n] == ' ' || line[n] == '\t');
        }

        // The numbers after a keyword, as "BBX 8 16 0 -4".
        std::vector<int> numbers(const std::string& line)
        {
            std::vector<int> out;
            const char* p = line.c_str();
            while (*p && *p != ' ' && *p != '\t') p++;
            while (*p)
            {
                char* end = nullptr;
                const long v = strtol(p, &end, 10);
                if (end == p) { p++; continue; }
                out.push_back(static_cast<int>(v));
                p = end;
            }
            return out;
        }

        // key=value in a BMFont line; a value in quotes is a string.
        std::string field(const std::string& line, const char* key)
        {
            const std::string k = std::string(" ") + key + "=";
            const size_t at = line.find(k);
            if (at == std::string::npos) return "";
            size_t from = at + k.size(), to = from;
            if (from < line.size() && line[from] == '"')
            {
                to = line.find('"', ++from);
                return line.substr(from, to == std::string::npos ? std::string::npos : to - from);
            }
            while (to < line.size() && line[to] != ' ' && line[to] != '\t') to++;
            return line.substr(from, to - from);
        }

        int number(const std::string& line, const char* key, int otherwise = 0)
        {
            const std::string v = field(line, key);
            return v.empty() ? otherwise : atoi(v.c_str());
        }

        // A glyph for the font, if it is wanted and no font before has it.
        void give(Font& font, const Choice& choice, u32 code, Glyph&& glyph, u32& added)
        {
            if (code == 0 || code >= 0x110000 || (code < 32) || !choice.wants(code) || (font.glyphs.count(code) && !g_replace))
            {
                return;
            }
            font.glyphs[code] = std::move(glyph);
            added++;
        }

        // A font's lines: ascent and descent in its pixels, and how many pixels a line is.
        float lineUnit(Font& font, const Choice& choice, float ascent, float descent)
        {
            const float line = ascent + descent > 0 ? ascent + descent : 1;
            const float unit = choice.scale / line;
            font.ascent = std::max(font.ascent, ascent * unit);
            font.descent = std::min(font.descent, -descent * unit);
            if (font.type < 0) font.type = 1;
            return unit;
        }

        // Rows of bits, the leftmost the highest, as BDF, PSF and Unifont have them.
        Bitmap bitsToBitmap(const u8* bits, u32 width, u32 height, u32 pitch, float unit, float left, float top)
        {
            Bitmap b;
            b.width = width;
            b.height = height;
            b.pixels.assign(static_cast<size_t>(width) * height, 0);
            for (u32 y = 0; y < height; y++)
                for (u32 x = 0; x < width; x++)
                    if (bits[y * pitch + x / 8] & (0x80 >> (x & 7))) b.pixels[y * width + x] = kWhite;
            b.pixel = unit;
            b.left = left;
            b.top = top;
            return b;
        }

        bool empty(const Bitmap& b)
        {
            for (const u32 p : b.pixels) if (p >> 24) return false;
            return true;
        }

        // --- BDF ---

        bool readBdf(const Bytes& file, const Choice& choice, Font& font, u32& added, std::string& why)
        {
            const std::vector<std::string> lines = linesOf(file);
            int ascent = -1, descent = -1, boxHigh = 0, boxBottom = 0;
            for (const std::string& l : lines)
            {
                if (startsWith(l, "FONT_ASCENT")) ascent = numbers(l).empty() ? -1 : numbers(l)[0];
                else if (startsWith(l, "FONT_DESCENT")) descent = numbers(l).empty() ? -1 : numbers(l)[0];
                else if (startsWith(l, "FONTBOUNDINGBOX") && numbers(l).size() == 4) { boxHigh = numbers(l)[1]; boxBottom = numbers(l)[3]; }
                else if (startsWith(l, "FAMILY_NAME") && font.names[1].empty())
                {
                    const size_t q = l.find('"');
                    if (q != std::string::npos) font.names[1] = l.substr(q + 1, l.find('"', q + 1) - q - 1);
                }
                else if (startsWith(l, "FONT") && font.names[0].empty() && l.size() > 5) font.names[0] = l.substr(5);
                else if (startsWith(l, "COPYRIGHT") && font.names[5].empty())
                {
                    const size_t q = l.find('"');
                    if (q != std::string::npos) font.names[5] = l.substr(q + 1, l.find('"', q + 1) - q - 1);
                }
                else if (startsWith(l, "CHARS")) break;
            }
            if (ascent < 0) ascent = boxHigh + boxBottom;
            if (descent < 0) descent = -boxBottom;
            if (ascent + descent <= 0)
            {
                why = "a BDF font without its height";
                return false;
            }
            const float unit = lineUnit(font, choice, static_cast<float>(ascent), static_cast<float>(descent));
            for (size_t i = 0; i < lines.size(); i++)
            {
                if (!startsWith(lines[i], "STARTCHAR")) continue;
                int code = -1, advance = 0;
                std::vector<int> box;
                size_t j = i + 1;
                for (; j < lines.size() && !startsWith(lines[j], "BITMAP"); j++)
                {
                    if (startsWith(lines[j], "ENCODING") && !numbers(lines[j]).empty()) code = numbers(lines[j])[0];
                    else if (startsWith(lines[j], "DWIDTH") && !numbers(lines[j]).empty()) advance = numbers(lines[j])[0];
                    else if (startsWith(lines[j], "BBX")) box = numbers(lines[j]);
                }
                if (code < 0 || box.size() != 4 || box[0] < 0 || box[1] < 0)
                {
                    i = j;
                    continue;
                }
                const u32 w = static_cast<u32>(box[0]), h = static_cast<u32>(box[1]), pitch = (w + 7) / 8;
                Bytes bits(static_cast<size_t>(pitch) * h, 0);
                for (u32 row = 0; row < h && j + 1 + row < lines.size(); row++)
                {
                    const std::string& hex = lines[j + 1 + row];
                    for (u32 k = 0; k < pitch && k * 2 + 1 < hex.size(); k++)
                    {
                        const int a = hexDigit(hex[k * 2]), b = hexDigit(hex[k * 2 + 1]);
                        if (a >= 0 && b >= 0) bits[row * pitch + k] = static_cast<u8>(a * 16 + b);
                    }
                }
                Glyph g;
                g.advance = static_cast<float>(advance) * unit;
                if (w && h)
                {
                    Bitmap b = bitsToBitmap(bits.data(), w, h, pitch, unit, static_cast<float>(box[2]) * unit, static_cast<float>(box[3] + box[1]) * unit);
                    if (!empty(b)) g.bitmaps.push_back(std::move(b));
                }
                give(font, choice, static_cast<u32>(code), std::move(g), added);
                i = j + h;
            }
            return true;
        }

        // --- PSF (Linux console fonts) ---

        bool readPsf(const Bytes& file, const Choice& choice, Font& font, u32& added, std::string& why)
        {
            u32 count, size, width, height, start;
            bool table;
            const bool two = file[0] == 0x72;
            if (two)
            {
                if (file.size() < 32)
                {
                    why = "a broken PSF font";
                    return false;
                }
                start = readU32(&file[8]);
                table = (readU32(&file[12]) & 1) != 0;
                count = readU32(&file[16]);
                size = readU32(&file[20]);
                height = readU32(&file[24]);
                width = readU32(&file[28]);
            }
            else
            {
                start = 4;
                table = (file[2] & 0x06) != 0;
                count = (file[2] & 1) ? 512 : 256;
                size = height = file[3];
                width = 8;
            }
            // In 64 bits: a width or height near 4 billion must not wrap round to something that looks small.
            const u64 pitch = (static_cast<u64>(width) + 7) / 8;
            if (width == 0 || height == 0 || size < pitch * height || static_cast<u64>(start) + static_cast<u64>(count) * size > file.size())
            {
                why = "a broken PSF font";
                return false;
            }
            // No baseline is kept: a quarter of the height below it, as console fonts are drawn.
            const float below = floorf(static_cast<float>(height) / 4.0f), above = static_cast<float>(height) - below;
            const float unit = lineUnit(font, choice, above, below);
            std::vector<std::vector<u32>> codes(count);
            size_t at = start + static_cast<size_t>(count) * size;
            for (u32 i = 0; i < count; i++)
            {
                if (!table)
                {
                    codes[i].push_back(i);
                    continue;
                }
                bool sequence = false;
                if (two)
                {
                    while (at < file.size() && file[at] != 0xFF)
                    {
                        if (file[at] == 0xFE) { sequence = true; at++; continue; }
                        // The last few bytes are read from a copy, so that a character cut short at the end reads no further.
                        char tail[4] = {};
                        const size_t left = file.size() - at;
                        if (left < sizeof(tail)) memcpy(tail, &file[at], left);
                        const char* p = left < sizeof(tail) ? tail : reinterpret_cast<const char*>(&file[at]);
                        const char* q = p;
                        const u32 c = utf8Next(q);
                        at += static_cast<size_t>(q - p);
                        if (!sequence) codes[i].push_back(c);
                    }
                    at++;
                }
                else
                {
                    while (at + 1 < file.size() && readU16(&file[at]) != 0xFFFF)
                    {
                        const u16 c = readU16(&file[at]);
                        at += 2;
                        if (c == 0xFFFE) sequence = true;
                        else if (!sequence) codes[i].push_back(c);
                    }
                    at += 2;
                }
            }
            for (u32 i = 0; i < count; i++)
            {
                for (const u32 code : codes[i])
                {
                    Glyph g;
                    g.advance = static_cast<float>(width) * unit;
                    Bitmap b = bitsToBitmap(&file[start + static_cast<size_t>(i) * size], width, height, static_cast<u32>(pitch), unit, 0, above * unit);
                    if (!empty(b)) g.bitmaps.push_back(std::move(b));
                    give(font, choice, code, std::move(g), added);
                }
            }
            return true;
        }

        // --- GNU Unifont .hex: "0041:00000000182424427E42424200000000" ---

        bool readHex(const Bytes& file, const Choice& choice, Font& font, u32& added, std::string&)
        {
            const float unit = lineUnit(font, choice, 14, 2);
            if (font.names[1].empty()) font.names[1] = "Unifont";
            for (const std::string& l : linesOf(file))
            {
                const size_t colon = l.find(':');
                if (colon == std::string::npos || colon == 0) continue;
                const u32 code = static_cast<u32>(strtoul(l.substr(0, colon).c_str(), nullptr, 16));
                const std::string hex = l.substr(colon + 1);
                const u32 width = hex.size() >= 64 ? 16 : 8, pitch = width / 8;
                Bytes bits(pitch * 16, 0);
                for (size_t k = 0; k < bits.size() && k * 2 + 1 < hex.size(); k++)
                {
                    const int a = hexDigit(hex[k * 2]), b = hexDigit(hex[k * 2 + 1]);
                    if (a >= 0 && b >= 0) bits[k] = static_cast<u8>(a * 16 + b);
                }
                Glyph g;
                g.advance = static_cast<float>(width) * unit;
                Bitmap b = bitsToBitmap(bits.data(), width, 16, pitch, unit, 0, 14 * unit);
                if (!empty(b)) g.bitmaps.push_back(std::move(b));
                give(font, choice, code, std::move(g), added);
            }
            return true;
        }

        // --- Pictures ---

        struct Picture
        {
            u32 width = 0, height = 0;
            std::vector<u32> pixels;   // 0xAARRGGBB
        };

        bool loadPicture(const fs::path& path, Picture& out)
        {
            Bytes data;
            {
                FILE* f = nullptr;
#ifdef _WIN32
                f = _wfopen(path.wstring().c_str(), L"rb");
#else
                f = fopen(path.string().c_str(), "rb");
#endif
                if (f == nullptr) return false;
                u8 chunk[65536];
                size_t n;
                while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) data.insert(data.end(), chunk, chunk + n);
                fclose(f);
            }
            u32 w = 0, h = 0;
            u8* rgba = nx::decodeImage(data.data(), data.size(), w, h);
            if (rgba == nullptr) return false;
            out.width = w;
            out.height = h;
            out.pixels.resize(static_cast<size_t>(w) * h);
            for (size_t i = 0; i < out.pixels.size(); i++)
            {
                const u8* p = rgba + i * 4;
                out.pixels[i] = (static_cast<u32>(p[3]) << 24) | (static_cast<u32>(p[0]) << 16) | (static_cast<u32>(p[1]) << 8) | p[2];
            }
            nx::freeImage(rgba);
            return true;
        }

        Bitmap crop(const Picture& picture, int x, int y, int w, int h, float unit, float left, float top)
        {
            Bitmap b;
            b.width = static_cast<u32>(std::max(0, w));
            b.height = static_cast<u32>(std::max(0, h));
            b.pixels.assign(static_cast<size_t>(b.width) * b.height, 0);
            for (int py = 0; py < h; py++)
                for (int px = 0; px < w; px++)
                {
                    const int sx = x + px, sy = y + py;
                    if (sx >= 0 && sy >= 0 && sx < static_cast<int>(picture.width) && sy < static_cast<int>(picture.height))
                        b.pixels[static_cast<size_t>(py) * b.width + px] = picture.pixels[static_cast<size_t>(sy) * picture.width + sx];
                }
            b.pixel = unit;
            b.left = left;
            b.top = top;
            return b;
        }

        // --- BMFont: a .fnt of text beside its pictures ---

        bool readBmFont(const Bytes& file, const fs::path& path, const Choice& choice, Font& font, u32& added, std::string& why)
        {
            const std::vector<std::string> lines = linesOf(file);
            int lineHeight = 0, base = 0;
            std::map<int, Picture> pages;
            for (const std::string& l : lines)
            {
                if (startsWith(l, "info") && font.names[1].empty()) font.names[1] = font.names[0] = field(l, "face");
                else if (startsWith(l, "common")) { lineHeight = number(l, "lineHeight"); base = number(l, "base"); }
                else if (startsWith(l, "page"))
                {
                    Picture p;
                    const std::string name = field(l, "file");
                    if (!loadPicture(path.parent_path() / fs::path(std::u8string(name.begin(), name.end())), p))
                    {
                        why = "its picture " + name + " can't be read";
                        return false;
                    }
                    pages[number(l, "id")] = std::move(p);
                }
            }
            if (lineHeight <= 0 || pages.empty())
            {
                why = "a BMFont without its line height or pictures (only the text kind is read)";
                return false;
            }
            const float unit = lineUnit(font, choice, static_cast<float>(base), static_cast<float>(lineHeight - base));
            for (const std::string& l : lines)
            {
                if (startsWith(l, "char"))
                {
                    const int id = number(l, "id", -1);
                    const auto page = pages.find(number(l, "page"));
                    if (id < 0 || page == pages.end()) continue;
                    Glyph g;
                    g.advance = static_cast<float>(number(l, "xadvance")) * unit;
                    Bitmap b = crop(page->second, number(l, "x"), number(l, "y"), number(l, "width"), number(l, "height"), unit,
                                    static_cast<float>(number(l, "xoffset")) * unit, static_cast<float>(base - number(l, "yoffset")) * unit);
                    if (b.width && b.height && !empty(b)) g.bitmaps.push_back(std::move(b));
                    give(font, choice, static_cast<u32>(id), std::move(g), added);
                }
                else if (startsWith(l, "kerning"))
                {
                    const int a = number(l, "first", -1), b = number(l, "second", -1), amount = number(l, "amount");
                    if (a > 0 && b > 0 && amount) font.kerning[{ static_cast<u32>(a), static_cast<u32>(b) }] = static_cast<float>(amount) * unit;
                }
            }
            return true;
        }

        // --- The engine's image fonts: a strip of glyphs, columns of the top left pixel's colour between them ---

        bool readImageFont(const fs::path& path, const Choice& choice, Font& font, u32& added, std::string& why)
        {
            Picture p;
            if (!loadPicture(path, p) || p.width == 0)
            {
                why = "a picture that can't be read";
                return false;
            }
            // A glyph is a run of columns that aren't all of what lies between, which is then see-through. Cut by the colour
            // first: a space is a glyph of see-through pixels, not of what lies between.
            const u32 between = p.pixels[0];
            const auto clear = [&](u32 x) {
                for (u32 y = 0; y < p.height; y++) if (p.pixels[static_cast<size_t>(y) * p.width + x] != between) return false;
                return true;
            };
            std::vector<std::pair<u32, u32>> spans;
            for (u32 x = 0; x < p.width;)
            {
                while (x < p.width && clear(x)) x++;
                const u32 start = x;
                while (x < p.width && !clear(x)) x++;
                if (x > start) spans.push_back({ start, x });
            }
            for (u32& c : p.pixels) if (c == between) c = 0;
            const float unit = lineUnit(font, choice, static_cast<float>(p.height), 0);
            size_t next = 0;
            for (const char* c = choice.glyphs.c_str(); *c && next < spans.size(); next++)
            {
                const u32 code = utf8Next(c);
                const auto [start, end] = spans[next];
                Glyph g;
                g.advance = static_cast<float>(end - start + 1) * unit;
                Bitmap b = crop(p, static_cast<int>(start), 0, static_cast<int>(end - start), static_cast<int>(p.height), unit, 0, static_cast<float>(p.height) * unit);
                if (!empty(b)) g.bitmaps.push_back(std::move(b));
                give(font, choice, code, std::move(g), added);
            }
            return true;
        }

        // --- Windows .fnt, and .fon, which holds them ---

        // Windows-1252's characters 0x80 to 0x9F; the rest of its upper half is Latin-1's.
        const u16 kCp1252[32] = { 0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
                                  0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };

        bool readWindowsFnt(const u8* f, size_t size, const Choice& choice, Font& font, u32& added, std::string& why)
        {
            if (size < 118)
            {
                why = "a broken Windows font";
                return false;
            }
            const u16 version = readU16(f);
            if ((version != 0x200 && version != 0x300) || (readU16(f + 66) & 1))
            {
                why = "a Windows font of vectors, or of a kind that isn't read";
                return false;
            }
            const u32 ascent = readU16(f + 74), height = readU16(f + 88), first = f[95], last = f[96], charset = f[85];
            if (const u32 face = readU32(f + 105); face && face < size && font.names[1].empty())
            {
                font.names[1] = font.names[0] = std::string(reinterpret_cast<const char*>(f + face), strnlen(reinterpret_cast<const char*>(f + face), size - face));
            }
            if (font.names[5].empty()) font.names[5] = std::string(reinterpret_cast<const char*>(f + 6), strnlen(reinterpret_cast<const char*>(f + 6), 60));
            const float unit = lineUnit(font, choice, static_cast<float>(ascent), static_cast<float>(height > ascent ? height - ascent : 0));
            const size_t table = version == 0x300 ? 148 : 118, entry = version == 0x300 ? 6 : 4;
            for (u32 c = first; c <= last; c++)
            {
                const size_t at = table + (c - first) * entry;
                if (at + entry > size) break;
                const u32 width = readU16(f + at), offset = version == 0x300 ? readU32(f + at + 2) : readU16(f + at + 2);
                const u32 columns = (width + 7) / 8;
                if (offset + static_cast<size_t>(columns) * height > size) continue;
                // Stored a column of eight pixels' width at a time, each row of it a byte.
                Bytes bits(static_cast<size_t>(columns) * height);
                for (u32 col = 0; col < columns; col++)
                    for (u32 row = 0; row < height; row++)
                        bits[row * columns + col] = f[offset + col * height + row];
                u32 code = c;
                if (charset == 0 && c >= 0x80 && c < 0xA0) code = kCp1252[c - 0x80];
                else if (charset != 0 && c >= 0x80) code = 0;   // not Windows' Western characters: only ASCII is sure
                Glyph g;
                g.advance = static_cast<float>(width) * unit;
                Bitmap b = bitsToBitmap(bits.data(), width, height, columns, unit, 0, static_cast<float>(ascent) * unit);
                if (!empty(b)) g.bitmaps.push_back(std::move(b));
                give(font, choice, code, std::move(g), added);
            }
            return true;
        }

        // The fonts in a .fon: an NE program's font resources.
        std::vector<std::pair<size_t, size_t>> fonFonts(const Bytes& file)
        {
            std::vector<std::pair<size_t, size_t>> out;
            if (file.size() < 64 || file[0] != 'M' || file[1] != 'Z') return out;
            const size_t ne = readU32(&file[0x3C]);
            if (ne + 0x40 > file.size() || file[ne] != 'N' || file[ne + 1] != 'E') return out;
            size_t at = ne + readU16(&file[ne + 0x24]);
            if (at + 2 > file.size()) return out;
            const u32 shift = readU16(&file[at]);
            at += 2;
            while (at + 8 <= file.size())
            {
                const u16 type = readU16(&file[at]), count = readU16(&file[at + 2]);
                if (type == 0) break;
                at += 8;
                for (u32 i = 0; i < count && at + 12 <= file.size(); i++, at += 12)
                {
                    const size_t offset = static_cast<size_t>(readU16(&file[at])) << shift, length = static_cast<size_t>(readU16(&file[at + 2])) << shift;
                    if (type == 0x8008 && offset + length <= file.size()) out.push_back({ offset, length });
                }
            }
            return out;
        }

        bool isWindowsFnt(const Bytes& file)
        {
            return file.size() >= 118 && (readU16(file.data()) == 0x200 || readU16(file.data()) == 0x300) && readU32(&file[2]) <= file.size() + 16;
        }
    }

    bool isBitmapFont(const Bytes& file, const fs::path& path, const Choice& choice)
    {
        if (file.size() < 4) return false;
        if (memcmp(file.data(), "STARTFONT", 9) == 0) return true;                          // BDF
        if ((file[0] == 0x36 && file[1] == 0x04) || (file[0] == 0x72 && file[1] == 0xB5 && file[2] == 0x4A && file[3] == 0x86)) return true;   // PSF
        if (hasExtension(path, ".hex") && file.size() > 5) return true;                      // Unifont
        if (memcmp(file.data(), "info ", 5) == 0 || memcmp(file.data(), "common ", 7) == 0) return true;   // BMFont
        if (!fonFonts(file).empty() || (hasExtension(path, ".fnt") && isWindowsFnt(file))) return true;
        return !choice.glyphs.empty();                                                         // an image font
    }

    int bitmapFaces(const Bytes& file)
    {
        const size_t n = fonFonts(file).size();
        return n > 1 ? static_cast<int>(n) : 1;
    }

    bool readBitmapFont(const Bytes& file, const fs::path& path, const Choice& choice, Font& font, u32& added, std::string& why)
    {
        if (memcmp(file.data(), "STARTFONT", 9) == 0) return readBdf(file, choice, font, added, why);
        if (file[0] == 0x36 || file[0] == 0x72) return readPsf(file, choice, font, added, why);
        if (hasExtension(path, ".hex")) return readHex(file, choice, font, added, why);
        if (memcmp(file.data(), "info ", 5) == 0 || memcmp(file.data(), "common ", 7) == 0) return readBmFont(file, path, choice, font, added, why);
        const std::vector<std::pair<size_t, size_t>> fonts = fonFonts(file);
        if (!fonts.empty())
        {
            if (choice.face >= static_cast<int>(fonts.size()))
            {
                why = "has " + std::to_string(fonts.size()) + " fonts: --face is 0 to " + std::to_string(fonts.size() - 1);
                return false;
            }
            const auto& [at, length] = fonts[static_cast<size_t>(choice.face)];
            return readWindowsFnt(&file[at], length, choice, font, added, why);
        }
        if (isWindowsFnt(file)) return readWindowsFnt(file.data(), file.size(), choice, font, added, why);
        return readImageFont(path, choice, font, added, why);
    }
}
