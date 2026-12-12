// cook picture: pictures made ready for a game. Frames put into a sheet of equal frames, as Canvas.sprite and a scene's
// "sheet" draw them; pictures of any size packed into an atlas, with where each is in a .json beside it, as the engine's
// Atlas draws them by name; a picture brought down to so many colours, or to a palette; scaled by whole pixels; and a
// sheet cut back into its frames.
#include "assets/decode.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using nx::u8;
using nx::u32;
namespace fs = std::filesystem;

namespace
{
    const char kPictureHelp[] =
        "Pictures made ready for a game.\n"
        "\n"
        "  cook picture sheet <out.png> <frames or folders...>    frames into a sheet of equal frames, in the order\n"
        "        [--columns N] [--trim] [--gap N]                  of their names; --trim cuts the space all of them\n"
        "                                                          leave, so they stay lined up\n"
        "  cook picture atlas <out.png> <pictures or folders...>  pictures of any size packed into one, with out.json\n"
        "        [--trim] [--gap N] [--most N]                     saying where each is, by name; --most is the\n"
        "                                                          largest it may be (2048)\n"
        "  cook picture colours <in> <out.png> [--colours N]      brought down to N colours (16), or to those of a\n"
        "        [--palette PICTURE] [--dither]                    palette picture; --dither mixes them\n"
        "  cook picture scale <in> <out.png> --times N            bigger by whole pixels, each a square of N\n"
        "  cook picture cut <sheet> <folder> --frame WxH          a sheet cut into its frames, frame_000.png on\n"
        "  cook picture normals <in> <out.png> [--strength S]     a normal map, as glTF's, from how bright it is as\n"
        "        [--invert]                                        how high (2); --invert: dark is high. Its edges\n"
        "                                                          meet, for pictures that repeat\n"
        "  cook picture occlusion <in> <out.png> [--strength S]   how much light reaches it, from how bright it is\n"
        "        [--invert]                                        as how high: what is lower than around it darker\n"
        "  cook picture icon <in> <out.png or .bmp> --size N      a square N by N, cut from the middle and made\n"
        "                                                          smaller smoothly; a .bmp is 24-bit, over black,\n"
        "                                                          for the consoles' title image tools\n"
        "\n"
        "Pictures are PNG, JPEG, TGA, BMP or GIF; what is written is PNG, but for icon's .bmp. A sheet is drawn with\n"
        "Canvas.sprite(sheet, columns, rows, frame, ...); an atlas with Atlas, from engine:atlas.as.\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    struct Picture
    {
        std::string name;
        u32 width = 0, height = 0;
        std::vector<u32> pixels;   // 0xAABBGGRR, as RGBA bytes read little-endian
        u32 at(u32 x, u32 y) const { return pixels[static_cast<size_t>(y) * width + x]; }
    };

    bool digit(char c) { return c >= '0' && c <= '9'; }

    fs::path pathOf(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

    std::string utf8(const fs::path& path)
    {
        const std::u8string s = path.u8string();
        return std::string(s.begin(), s.end());
    }

    bool isPicture(const fs::path& p)
    {
        std::string e = utf8(p.extension());
        for (char& c : e)
        {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" || e == ".bmp" || e == ".gif";
    }

    bool read(const fs::path& path, Picture& out)
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        std::vector<u8> bytes(in ? static_cast<size_t>(in.tellg()) : 0);
        in.seekg(0);
        if (!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        {
            return false;
        }
        u32 w = 0, h = 0;
        u8* rgba = bytes.empty() ? nullptr : nx::decodeImage(bytes.data(), bytes.size(), w, h);
        if (rgba == nullptr)
        {
            return false;
        }
        out.width = w;
        out.height = h;
        out.pixels.resize(static_cast<size_t>(w) * h);
        memcpy(out.pixels.data(), rgba, out.pixels.size() * 4);
        nx::freeImage(rgba);
        out.name = utf8(path.stem());
        return true;
    }

    bool write(const fs::path& path, const Picture& p)
    {
        size_t size = 0;
        u8* png = nx::encodePng(reinterpret_cast<const u8*>(p.pixels.data()), p.width, p.height, size);
        if (png == nullptr)
        {
            return false;
        }
        std::ofstream out(path, std::ios::binary);
        const bool ok = static_cast<bool>(out.write(reinterpret_cast<const char*>(png), static_cast<std::streamsize>(size)));
        nx::freeImage(png);
        return ok;
    }

    // The pictures named, and those in the folders named, in the order of their names: walk_2 before walk_10.
    bool gather(const std::vector<std::string>& names, std::vector<Picture>& out, std::string& why)
    {
        std::vector<fs::path> paths;
        for (const std::string& n : names)
        {
            const fs::path p = pathOf(n);
            std::error_code e;
            if (fs::is_directory(p, e))
            {
                std::vector<fs::path> inside;
                for (const fs::directory_entry& f : fs::directory_iterator(p, e))
                {
                    if (f.is_regular_file() && isPicture(f.path()))
                    {
                        inside.push_back(f.path());
                    }
                }
                const auto natural = [](const fs::path& a, const fs::path& b) {
                    const std::string x = utf8(a.filename()), y = utf8(b.filename());
                    size_t i = 0, j = 0;
                    while (i < x.size() && j < y.size())
                    {
                        if (digit(x[i]) && digit(y[j]))
                        {
                            size_t ei = i, ej = j;
                            while (ei < x.size() && digit(x[ei])) ei++;
                            while (ej < y.size() && digit(y[ej])) ej++;
                            const unsigned long long a1 = strtoull(x.substr(i, ei - i).c_str(), nullptr, 10), b1 = strtoull(y.substr(j, ej - j).c_str(), nullptr, 10);
                            if (a1 != b1) return a1 < b1;
                            i = ei;
                            j = ej;
                            continue;
                        }
                        if (x[i] != y[j]) return x[i] < y[j];
                        i++;
                        j++;
                    }
                    return x.size() - i < y.size() - j;
                };
                std::sort(inside.begin(), inside.end(), natural);
                paths.insert(paths.end(), inside.begin(), inside.end());
            }
            else
            {
                paths.push_back(p);
            }
        }
        for (const fs::path& p : paths)
        {
            Picture picture;
            if (!read(p, picture))
            {
                why = "can't read " + utf8(p);
                return false;
            }
            out.push_back(std::move(picture));
        }
        if (out.empty())
        {
            why = "there are no pictures in what was named";
            return false;
        }
        return true;
    }

    // The part of a picture with anything in it: x, y, w, h. All 0 if it is clear.
    void inked(const Picture& p, u32& x0, u32& y0, u32& x1, u32& y1)
    {
        x0 = p.width;
        y0 = p.height;
        x1 = y1 = 0;
        for (u32 y = 0; y < p.height; y++)
        {
            for (u32 x = 0; x < p.width; x++)
            {
                if (p.at(x, y) >> 24)
                {
                    x0 = std::min(x0, x);
                    y0 = std::min(y0, y);
                    x1 = std::max(x1, x + 1);
                    y1 = std::max(y1, y + 1);
                }
            }
        }
        if (x1 == 0)
        {
            x0 = y0 = 0;
        }
    }

    void copy(const Picture& from, u32 sx, u32 sy, u32 w, u32 h, Picture& to, u32 dx, u32 dy)
    {
        for (u32 y = 0; y < h; y++)
        {
            for (u32 x = 0; x < w; x++)
            {
                if (sx + x < from.width && sy + y < from.height && dx + x < to.width && dy + y < to.height)
                {
                    to.pixels[static_cast<size_t>(dy + y) * to.width + dx + x] = from.at(sx + x, sy + y);
                }
            }
        }
    }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook picture --help says what can be asked.\n", why.c_str());
        return 2;
    }

    int failed(const std::string& why)
    {
        fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }

    std::string jsonText(const std::string& s)
    {
        std::string out;
        for (char c : s)
        {
            if (c == '"' || c == '\\')
            {
                out += '\\';
            }
            out += c;
        }
        return out;
    }

    int sheet(const std::string& to, const std::vector<std::string>& from, u32 columns, bool trim, u32 gap)
    {
        std::vector<Picture> frames;
        std::string why;
        if (!gather(from, frames, why))
        {
            return failed(why);
        }
        // Every frame as big as the biggest; trimmed, by what all of them leave clear, so they stay lined up.
        u32 w = 0, h = 0;
        for (const Picture& f : frames)
        {
            w = std::max(w, f.width);
            h = std::max(h, f.height);
        }
        u32 left = 0, top = 0, right = w, bottom = h;
        if (trim)
        {
            left = w;
            top = h;
            right = bottom = 0;
            for (const Picture& f : frames)
            {
                u32 x0, y0, x1, y1;
                inked(f, x0, y0, x1, y1);
                if (x1 > 0)
                {
                    left = std::min(left, x0);
                    top = std::min(top, y0);
                    right = std::max(right, x1);
                    bottom = std::max(bottom, y1);
                }
            }
            if (right <= left)
            {
                left = top = 0;
                right = bottom = 1;
            }
        }
        const u32 fw = right - left, fh = bottom - top, count = static_cast<u32>(frames.size());
        if (columns == 0)
        {
            columns = static_cast<u32>(ceil(sqrt(static_cast<double>(count))));
        }
        columns = std::min(columns, count);
        const u32 rows = (count + columns - 1) / columns;
        Picture out;
        out.width = columns * fw + (columns - 1) * gap;
        out.height = rows * fh + (rows - 1) * gap;
        if (out.width > 8192 || out.height > 8192)
        {
            return failed("the sheet would be " + std::to_string(out.width) + "x" + std::to_string(out.height) + ", bigger than 8192");
        }
        out.pixels.assign(static_cast<size_t>(out.width) * out.height, 0);
        for (u32 i = 0; i < count; i++)
        {
            copy(frames[i], left, top, fw, fh, out, (i % columns) * (fw + gap), (i / columns) * (fh + gap));
        }
        if (!write(pathOf(to), out))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %u frames of %ux%u, %u columns and %u rows: Canvas.sprite(sheet, %u, %u, frame, ...)\n", to.c_str(), count, fw, fh, columns, rows, columns, rows);
        return 0;
    }

    int atlas(const std::string& to, const std::vector<std::string>& from, bool trim, u32 gap, u32 most)
    {
        std::vector<Picture> pictures;
        std::string why;
        if (!gather(from, pictures, why))
        {
            return failed(why);
        }
        struct Place
        {
            u32 index, x = 0, y = 0, w, h, ox, oy;   // where it goes, its size there, and where that was in it
        };
        std::vector<Place> places;
        for (u32 i = 0; i < pictures.size(); i++)
        {
            const Picture& p = pictures[i];
            u32 x0 = 0, y0 = 0, x1 = p.width, y1 = p.height;
            if (trim)
            {
                inked(p, x0, y0, x1, y1);
                if (x1 == 0)
                {
                    x1 = y1 = 1;
                }
            }
            places.push_back({ i, 0, 0, x1 - x0, y1 - y0, x0, y0 });
        }
        // Tallest first, along shelves, in the narrowest power of two they fit in.
        std::vector<Place> order = places;
        std::stable_sort(order.begin(), order.end(), [](const Place& a, const Place& b) { return a.h > b.h; });
        u32 width = 16, height = 0;
        for (;;)
        {
            u32 x = gap, y = gap, shelf = 0;
            bool fits = true;
            for (Place& p : order)
            {
                if (p.w + 2 * gap > width)
                {
                    fits = false;
                    break;
                }
                if (x + p.w + gap > width)
                {
                    x = gap;
                    y += shelf + gap;
                    shelf = 0;
                }
                p.x = x;
                p.y = y;
                x += p.w + gap;
                shelf = std::max(shelf, p.h);
            }
            height = y + shelf + gap;
            if (fits && height <= width)
            {
                break;
            }
            if (width >= most)
            {
                if (!fits || height > most)
                {
                    return failed("the pictures don't fit in " + std::to_string(most) + "x" + std::to_string(most) + ": --most says how big it may be");
                }
                break;
            }
            width *= 2;
        }
        u32 tall = 16;
        while (tall < height)
        {
            tall *= 2;
        }
        Picture out;
        out.width = width;
        out.height = tall;
        out.pixels.assign(static_cast<size_t>(width) * tall, 0);
        for (const Place& p : order)
        {
            const Picture& source = pictures[p.index];
            copy(source, p.ox, p.oy, p.w, p.h, out, p.x, p.y);
            // Its edges once more into the gap, so drawing it smaller doesn't take in its neighbours.
            if (gap > 0)
            {
                for (u32 k = 0; k < p.w; k++)
                {
                    out.pixels[static_cast<size_t>(p.y - 1) * width + p.x + k] = out.pixels[static_cast<size_t>(p.y) * width + p.x + k];
                    out.pixels[static_cast<size_t>(p.y + p.h) * width + p.x + k] = out.pixels[static_cast<size_t>(p.y + p.h - 1) * width + p.x + k];
                }
                for (u32 k = 0; k < p.h; k++)
                {
                    out.pixels[static_cast<size_t>(p.y + k) * width + p.x - 1] = out.pixels[static_cast<size_t>(p.y + k) * width + p.x];
                    out.pixels[static_cast<size_t>(p.y + k) * width + p.x + p.w] = out.pixels[static_cast<size_t>(p.y + k) * width + p.x + p.w - 1];
                }
            }
        }
        const fs::path png = pathOf(to);
        if (!write(png, out))
        {
            return failed("cannot write " + to);
        }
        // Where each is: x, y, w, h in the atlas, then where that part was in the picture and the picture's own size.
        std::string json = "{\n  \"image\": \"" + jsonText(utf8(png.filename())) + "\",\n  \"pictures\": {";
        for (size_t i = 0; i < places.size(); i++)
        {
            const Place& p = *std::find_if(order.begin(), order.end(), [&](const Place& o) { return o.index == places[i].index; });
            const Picture& source = pictures[p.index];
            char row[160];
            snprintf(row, sizeof(row), "[%u, %u, %u, %u, %u, %u, %u, %u]", p.x, p.y, p.w, p.h, p.ox, p.oy, source.width, source.height);
            json += (i ? ",\n    \"" : "\n    \"") + jsonText(source.name) + "\": " + row;
        }
        json += "\n  }\n}\n";
        fs::path jsonPath = png;
        jsonPath.replace_extension(".json");
        std::ofstream j(jsonPath, std::ios::binary);
        if (!j.write(json.data(), static_cast<std::streamsize>(json.size())))
        {
            return failed("cannot write " + utf8(jsonPath));
        }
        printf("%s: %zu pictures in %ux%u, where each is in %s\n", to.c_str(), places.size(), width, tall, utf8(jsonPath.filename()).c_str());
        return 0;
    }

    // --- Colours: median cut, then the nearest of them for each pixel, dithered if asked. ---
    struct Rgb
    {
        int r, g, b;
    };

    Rgb rgbOf(u32 c) { return { static_cast<int>(c & 0xFF), static_cast<int>(c >> 8 & 0xFF), static_cast<int>(c >> 16 & 0xFF) }; }

    std::vector<Rgb> medianCut(std::vector<Rgb> colours, u32 count)
    {
        struct Box
        {
            size_t from, to;
        };
        std::vector<Box> boxes = { { 0, colours.size() } };
        while (boxes.size() < count)
        {
            // The box with the widest spread splits at its middle, along that colour.
            int best = -1, bestSpread = 0, bestAxis = 0;
            for (size_t b = 0; b < boxes.size(); b++)
            {
                if (boxes[b].to - boxes[b].from < 2)
                {
                    continue;
                }
                int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
                for (size_t i = boxes[b].from; i < boxes[b].to; i++)
                {
                    const int v[3] = { colours[i].r, colours[i].g, colours[i].b };
                    for (int a = 0; a < 3; a++)
                    {
                        lo[a] = std::min(lo[a], v[a]);
                        hi[a] = std::max(hi[a], v[a]);
                    }
                }
                for (int a = 0; a < 3; a++)
                {
                    if (hi[a] - lo[a] > bestSpread)
                    {
                        bestSpread = hi[a] - lo[a];
                        best = static_cast<int>(b);
                        bestAxis = a;
                    }
                }
            }
            if (best < 0)
            {
                break;
            }
            Box& box = boxes[static_cast<size_t>(best)];
            const int axis = bestAxis;
            std::sort(colours.begin() + static_cast<long>(box.from), colours.begin() + static_cast<long>(box.to), [axis](const Rgb& a, const Rgb& b) {
                return axis == 0 ? a.r < b.r : axis == 1 ? a.g < b.g : a.b < b.b;
            });
            const size_t middle = (box.from + box.to) / 2;
            const Box second = { middle, box.to };
            box.to = middle;
            boxes.push_back(second);
        }
        std::vector<Rgb> out;
        for (const Box& b : boxes)
        {
            long r = 0, g = 0, bl = 0;
            for (size_t i = b.from; i < b.to; i++)
            {
                r += colours[i].r;
                g += colours[i].g;
                bl += colours[i].b;
            }
            const long n = static_cast<long>(b.to - b.from);
            if (n > 0)
            {
                out.push_back({ static_cast<int>(r / n), static_cast<int>(g / n), static_cast<int>(bl / n) });
            }
        }
        return out;
    }

    size_t nearest(const std::vector<Rgb>& palette, int r, int g, int b)
    {
        size_t best = 0;
        long bestD = -1;
        for (size_t i = 0; i < palette.size(); i++)
        {
            // Weighted as the eye sees: green most, blue least.
            const long dr = r - palette[i].r, dg = g - palette[i].g, db = b - palette[i].b;
            const long d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
            if (bestD < 0 || d < bestD)
            {
                bestD = d;
                best = i;
            }
        }
        return best;
    }

    int colours(const std::string& from, const std::string& to, u32 count, const std::string& paletteFrom, bool dither)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        std::vector<Rgb> palette;
        if (!paletteFrom.empty())
        {
            Picture pal;
            if (!read(pathOf(paletteFrom), pal))
            {
                return failed("can't read " + paletteFrom);
            }
            for (u32 c : pal.pixels)
            {
                const Rgb v = rgbOf(c);
                if ((c >> 24) && std::none_of(palette.begin(), palette.end(), [&](const Rgb& o) { return o.r == v.r && o.g == v.g && o.b == v.b; }))
                {
                    palette.push_back(v);
                }
                if (palette.size() > 256)
                {
                    return failed(paletteFrom + " has more than 256 colours");
                }
            }
        }
        else
        {
            std::vector<Rgb> seen;
            for (u32 c : p.pixels)
            {
                if (c >> 24)
                {
                    seen.push_back(rgbOf(c));
                }
            }
            if (seen.empty())
            {
                return failed(from + " is all clear");
            }
            palette = medianCut(seen, count);
        }
        if (palette.empty())
        {
            return failed("there are no colours to bring it to");
        }
        // Floyd and Steinberg: what each pixel misses by goes on to those not done yet.
        std::vector<float> error(static_cast<size_t>(p.width + 2) * 2 * 3, 0);
        for (u32 y = 0; y < p.height; y++)
        {
            float* now = &error[static_cast<size_t>(y % 2) * (p.width + 2) * 3];
            float* next = &error[static_cast<size_t>((y + 1) % 2) * (p.width + 2) * 3];
            memset(next, 0, sizeof(float) * (p.width + 2) * 3);
            for (u32 x = 0; x < p.width; x++)
            {
                u32& c = p.pixels[static_cast<size_t>(y) * p.width + x];
                if (!(c >> 24))
                {
                    continue;
                }
                const Rgb v = rgbOf(c);
                float want[3] = { static_cast<float>(v.r), static_cast<float>(v.g), static_cast<float>(v.b) };
                if (dither)
                {
                    for (int a = 0; a < 3; a++)
                    {
                        want[a] = std::min(255.0f, std::max(0.0f, want[a] + now[(x + 1) * 3 + a]));
                    }
                }
                const Rgb& got = palette[nearest(palette, static_cast<int>(want[0]), static_cast<int>(want[1]), static_cast<int>(want[2]))];
                if (dither)
                {
                    const float miss[3] = { want[0] - got.r, want[1] - got.g, want[2] - got.b };
                    for (int a = 0; a < 3; a++)
                    {
                        now[(x + 2) * 3 + a] += miss[a] * 7 / 16;
                        next[x * 3 + a] += miss[a] * 3 / 16;
                        next[(x + 1) * 3 + a] += miss[a] * 5 / 16;
                        next[(x + 2) * 3 + a] += miss[a] * 1 / 16;
                    }
                }
                c = (c & 0xFF000000u) | static_cast<u32>(got.b) << 16 | static_cast<u32>(got.g) << 8 | static_cast<u32>(got.r);
            }
        }
        if (!write(pathOf(to), p))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %zu colours\n", to.c_str(), palette.size());
        return 0;
    }

    // A square of size by size from the middle of the picture, each pixel the average of what it covers.
    int icon(const std::string& from, const std::string& to, u32 size)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        if (size == 0 || size > 4096)
        {
            return wrong("--size wants 1 to 4096");
        }
        const u32 side = p.width < p.height ? p.width : p.height;
        const u32 left = (p.width - side) / 2, top = (p.height - side) / 2;
        Picture out;
        out.width = out.height = size;
        out.pixels.resize(static_cast<size_t>(size) * size);
        for (u32 y = 0; y < size; y++)
        {
            for (u32 x = 0; x < size; x++)
            {
                // The source square this pixel covers, at least one pixel across.
                const u32 x0 = left + x * side / size, y0 = top + y * side / size;
                const u32 x1 = left + ((x + 1) * side / size > x * side / size ? (x + 1) * side / size : x * side / size + 1);
                const u32 y1 = top + ((y + 1) * side / size > y * side / size ? (y + 1) * side / size : y * side / size + 1);
                double r = 0, g = 0, b = 0, a = 0;
                u32 n = 0;
                for (u32 sy = y0; sy < y1 && sy < p.height; sy++)
                {
                    for (u32 sx = x0; sx < x1 && sx < p.width; sx++)
                    {
                        const u32 c = p.at(sx, sy);
                        const double alpha = (c >> 24) / 255.0;
                        r += (c & 0xFF) * alpha;
                        g += ((c >> 8) & 0xFF) * alpha;
                        b += ((c >> 16) & 0xFF) * alpha;
                        a += alpha;
                        n++;
                    }
                }
                const auto channel = [](double v) { return static_cast<u32>(v < 0 ? 0 : v > 255 ? 255 : v + 0.5); };
                const double cover = n ? a / n : 0;
                const double un = a > 0 ? 1 / a : 0;
                out.pixels[static_cast<size_t>(y) * size + x] =
                    channel(r * un) | channel(g * un) << 8 | channel(b * un) << 16 | channel(cover * 255) << 24;
            }
        }
        std::string ext = utf8(pathOf(to).extension());
        for (char& c : ext)
        {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        if (ext == ".bmp")
        {
            // 24-bit, bottom row first, each row padded to four bytes, laid over black.
            const u32 row = (size * 3 + 3) & ~3u, data = row * size;
            std::vector<u8> bmp(54 + data, 0);
            const auto put = [&](size_t at, u32 v, int bytes) { for (int i = 0; i < bytes; i++) bmp[at + i] = static_cast<u8>(v >> (8 * i)); };
            bmp[0] = 'B';
            bmp[1] = 'M';
            put(2, 54 + data, 4);
            put(10, 54, 4);
            put(14, 40, 4);
            put(18, size, 4);
            put(22, size, 4);
            put(26, 1, 2);
            put(28, 24, 2);
            put(34, data, 4);
            for (u32 y = 0; y < size; y++)
            {
                for (u32 x = 0; x < size; x++)
                {
                    const u32 c = out.at(x, size - 1 - y), alpha = c >> 24;
                    u8* at = &bmp[54 + static_cast<size_t>(y) * row + x * 3];
                    at[0] = static_cast<u8>(((c >> 16) & 0xFF) * alpha / 255);
                    at[1] = static_cast<u8>(((c >> 8) & 0xFF) * alpha / 255);
                    at[2] = static_cast<u8>((c & 0xFF) * alpha / 255);
                }
            }
            std::ofstream file(pathOf(to), std::ios::binary);
            if (!file.write(reinterpret_cast<const char*>(bmp.data()), static_cast<std::streamsize>(bmp.size())))
            {
                return failed("cannot write " + to);
            }
        }
        else if (!write(pathOf(to), out))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %ux%u\n", to.c_str(), size, size);
        return 0;
    }

    int scale(const std::string& from, const std::string& to, u32 times)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        if (times == 0 || p.width * times > 8192 || p.height * times > 8192)
        {
            return wrong("--times must make it no bigger than 8192");
        }
        Picture out;
        out.width = p.width * times;
        out.height = p.height * times;
        out.pixels.resize(static_cast<size_t>(out.width) * out.height);
        for (u32 y = 0; y < out.height; y++)
        {
            for (u32 x = 0; x < out.width; x++)
            {
                out.pixels[static_cast<size_t>(y) * out.width + x] = p.at(x / times, y / times);
            }
        }
        if (!write(pathOf(to), out))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %ux%u\n", to.c_str(), out.width, out.height);
        return 0;
    }

    // How high each pixel is, 0 to 1, from how bright it is: read round its edges, as a picture that repeats.
    struct Heights
    {
        u32 width = 0, height = 0;
        std::vector<float> h;
        float at(int x, int y) const
        {
            const int w = static_cast<int>(width), t = static_cast<int>(height);
            return h[static_cast<size_t>(((y % t) + t) % t) * width + static_cast<size_t>(((x % w) + w) % w)];
        }
    };

    Heights heightsOf(const Picture& p, bool invert)
    {
        Heights out;
        out.width = p.width;
        out.height = p.height;
        out.h.resize(p.pixels.size());
        for (size_t i = 0; i < p.pixels.size(); i++)
        {
            const u32 c = p.pixels[i];
            const float v = (0.299f * (c & 0xff) + 0.587f * ((c >> 8) & 0xff) + 0.114f * ((c >> 16) & 0xff)) / 255.0f;
            out.h[i] = invert ? 1 - v : v;
        }
        return out;
    }

    int normals(const std::string& from, const std::string& to, float strength, bool invert)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        const Heights h = heightsOf(p, invert);
        Picture out;
        out.width = p.width;
        out.height = p.height;
        out.pixels.resize(p.pixels.size());
        for (int y = 0; y < static_cast<int>(p.height); y++)
        {
            for (int x = 0; x < static_cast<int>(p.width); x++)
            {
                // How it slopes across and down, by Sobel; the normal leans away from what is higher. Up the picture
                // is +y, as glTF has it.
                const float dx = (h.at(x + 1, y - 1) + 2 * h.at(x + 1, y) + h.at(x + 1, y + 1)) - (h.at(x - 1, y - 1) + 2 * h.at(x - 1, y) + h.at(x - 1, y + 1));
                const float dy = (h.at(x - 1, y + 1) + 2 * h.at(x, y + 1) + h.at(x + 1, y + 1)) - (h.at(x - 1, y - 1) + 2 * h.at(x, y - 1) + h.at(x + 1, y - 1));
                float nx = -dx * strength * 0.25f, ny = dy * strength * 0.25f, nz = 1;
                const float l = sqrtf(nx * nx + ny * ny + nz * nz);
                nx /= l;
                ny /= l;
                nz /= l;
                const auto byte = [](float v) { return static_cast<u32>(lroundf((v * 0.5f + 0.5f) * 255)); };
                out.pixels[static_cast<size_t>(y) * p.width + static_cast<size_t>(x)] = byte(nx) | byte(ny) << 8 | byte(nz) << 16 | 0xff000000u;
            }
        }
        if (!write(pathOf(to), out))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %ux%u normals\n", to.c_str(), out.width, out.height);
        return 0;
    }

    int occlusion(const std::string& from, const std::string& to, float strength, bool invert)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        const Heights h = heightsOf(p, invert);
        // How high it is around each pixel: a box blur across, then down, a twenty-fifth of its size wide.
        const int r = std::max(1, static_cast<int>(std::max(p.width, p.height) / 50));
        const int w = static_cast<int>(p.width), t = static_cast<int>(p.height);
        std::vector<float> across(h.h.size()), around(h.h.size());
        for (int y = 0; y < t; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float s = 0;
                for (int k = -r; k <= r; k++) s += h.at(x + k, y);
                across[static_cast<size_t>(y) * p.width + static_cast<size_t>(x)] = s / (2 * r + 1);
            }
        }
        for (int y = 0; y < t; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float s = 0;
                for (int k = -r; k <= r; k++) s += across[static_cast<size_t>(((y + k) % t + t) % t) * p.width + static_cast<size_t>(x)];
                around[static_cast<size_t>(y) * p.width + static_cast<size_t>(x)] = s / (2 * r + 1);
            }
        }
        Picture out;
        out.width = p.width;
        out.height = p.height;
        out.pixels.resize(p.pixels.size());
        for (size_t i = 0; i < out.pixels.size(); i++)
        {
            const float lower = around[i] - h.h[i];
            const float light = std::min(1.0f, std::max(0.0f, 1 - lower * strength * 2));
            const u32 v = static_cast<u32>(lroundf(light * 255));
            out.pixels[i] = v | v << 8 | v << 16 | 0xff000000u;
        }
        if (!write(pathOf(to), out))
        {
            return failed("cannot write " + to);
        }
        printf("%s: %ux%u occlusion\n", to.c_str(), out.width, out.height);
        return 0;
    }

    int cut(const std::string& from, const std::string& folder, u32 fw, u32 fh)
    {
        Picture p;
        if (!read(pathOf(from), p))
        {
            return failed("can't read " + from);
        }
        if (fw == 0 || fh == 0 || fw > p.width || fh > p.height)
        {
            return wrong("--frame must be a size inside the sheet, as 32x32");
        }
        std::error_code e;
        fs::create_directories(pathOf(folder), e);
        const u32 columns = p.width / fw, rows = p.height / fh;
        u32 n = 0;
        for (u32 r = 0; r < rows; r++)
        {
            for (u32 c = 0; c < columns; c++, n++)
            {
                Picture f;
                f.width = fw;
                f.height = fh;
                f.pixels.assign(static_cast<size_t>(fw) * fh, 0);
                copy(p, c * fw, r * fh, fw, fh, f, 0, 0);
                char name[32];
                snprintf(name, sizeof(name), "frame_%03u.png", n);
                if (!write(pathOf(folder) / name, f))
                {
                    return failed("cannot write in " + folder);
                }
            }
        }
        printf("%s: %u frames of %ux%u, %u columns and %u rows\n", folder.c_str(), n, fw, fh, columns, rows);
        return 0;
    }

    bool count(const char* text, u32& out)
    {
        char* end = nullptr;
        const unsigned long v = strtoul(text, &end, 10);
        out = static_cast<u32>(v);
        return end && *end == 0 && end != text;
    }
}

int cookPicture(int argc, char** argv)
{
    if (argc == 0 || !strcmp(argv[0], "-h") || !strcmp(argv[0], "--help"))
    {
        fputs(kPictureHelp, argc == 0 ? stderr : stdout);
        return argc == 0 ? 2 : 0;
    }
    const std::string what = argv[0];
    std::vector<std::string> names;
    u32 columns = 0, gap = what == "atlas" ? 2 : 0, most = 2048, colourCount = 16, times = 0, fw = 0, fh = 0, size = 0;
    bool trim = false, dither = false, invert = false;
    float strength = what == "occlusion" ? 1.0f : 2.0f;
    std::string palette;
    for (int i = 1; i < argc; i++)
    {
        const std::string a = argv[i];
        const auto value = [&](u32& to) -> bool { return i + 1 < argc && count(argv[++i], to); };
        if (a == "--columns") { if (!value(columns)) return wrong("--columns wants a number"); }
        else if (a == "--gap") { if (!value(gap)) return wrong("--gap wants a number"); }
        else if (a == "--most") { if (!value(most)) return wrong("--most wants a number"); }
        else if (a == "--colours" || a == "--colors") { if (!value(colourCount) || colourCount < 2 || colourCount > 256) return wrong("--colours wants 2 to 256"); }
        else if (a == "--times") { if (!value(times)) return wrong("--times wants a number"); }
        else if (a == "--size") { if (!value(size)) return wrong("--size wants a number"); }
        else if (a == "--trim") trim = true;
        else if (a == "--dither") dither = true;
        else if (a == "--invert") invert = true;
        else if (a == "--strength")
        {
            if (i + 1 >= argc || (strength = static_cast<float>(atof(argv[++i]))) <= 0 || strength > 100) return wrong("--strength wants more than 0, up to 100");
        }
        else if (a == "--palette") { if (i + 1 >= argc) return wrong("--palette wants a picture"); palette = argv[++i]; }
        else if (a == "--frame")
        {
            if (i + 1 >= argc || sscanf(argv[++i], "%ux%u", &fw, &fh) != 2)
            {
                return wrong("--frame wants a size, as 32x32");
            }
        }
        else if (a.size() > 1 && a[0] == '-') return wrong(a + " isn't an option");
        else names.push_back(a);
    }
    if (what == "sheet" || what == "atlas")
    {
        if (names.size() < 2)
        {
            return wrong("say the picture to write, then the pictures or folders to put in it");
        }
        const std::string to = names[0];
        names.erase(names.begin());
        return what == "sheet" ? sheet(to, names, columns, trim, gap) : atlas(to, names, trim, gap, most);
    }
    if (names.size() != 2)
    {
        return wrong("say the picture to read and what to write");
    }
    if (what == "colours" || what == "colors") return colours(names[0], names[1], colourCount, palette, dither);
    if (what == "scale") return times ? scale(names[0], names[1], times) : wrong("scale wants --times N");
    if (what == "cut") return cut(names[0], names[1], fw, fh);
    if (what == "icon") return size ? icon(names[0], names[1], size) : wrong("icon wants --size N");
    if (what == "normals") return normals(names[0], names[1], strength, invert);
    if (what == "occlusion") return occlusion(names[0], names[1], strength, invert);
    return wrong("\"" + what + "\" isn't something cook picture does");
}
