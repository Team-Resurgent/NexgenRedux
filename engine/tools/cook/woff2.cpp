// WOFF 2 fonts, made into the TrueType or OpenType font they were, or the collection (www.w3.org/TR/WOFF2). Their tables are packed
// together with Brotli, and glyf, loca and hmtx are usually changed besides: glyf's outlines split into streams of
// numbers, loca left out to be worked out again, and hmtx without the left side bearings that the outlines give.
#include "tools/cook/font.h"

#include "third_party/brotli/c/include/brotli/decode.h"

#include <algorithm>
#include <string.h>

namespace cookfont
{
    namespace
    {
        constexpr u32 tag(const char t[5]) { return (static_cast<u32>(static_cast<u8>(t[0])) << 24) | (static_cast<u32>(static_cast<u8>(t[1])) << 16) | (static_cast<u32>(static_cast<u8>(t[2])) << 8) | static_cast<u8>(t[3]); }

        // The tables WOFF 2 names by number.
        const char* const kKnown[63] = { "cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "cvt ", "fpgm", "glyf", "loca", "prep", "CFF ", "VORG",
                                         "EBDT", "EBLC", "gasp", "hdmx", "kern", "LTSH", "PCLT", "VDMX", "vhea", "vmtx", "BASE", "GDEF", "GPOS", "GSUB", "EBSC",
                                         "JSTF", "MATH", "CBDT", "CBLC", "COLR", "CPAL", "SVG ", "sbix", "acnt", "avar", "bdat", "bloc", "bsln", "cvar", "fdsc",
                                         "feat", "fmtx", "fvar", "gvar", "hsty", "just", "lcar", "mort", "morx", "opbd", "prop", "trak", "Zapf", "Silf", "Glat",
                                         "Gloc", "Feat", "Sill" };

        struct Reader
        {
            const u8* p;
            const u8* end;
            bool ok = true;

            bool need(size_t n)
            {
                ok = ok && static_cast<size_t>(end - p) >= n;
                return ok;
            }
            u8 byte() { return need(1) ? *p++ : 0; }
            u16 u16be() { if (!need(2)) return 0; const u16 v = static_cast<u16>((p[0] << 8) | p[1]); p += 2; return v; }
            u32 u32be() { if (!need(4)) return 0; const u32 v = (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3]; p += 4; return v; }
            // UIntBase128: seven bits a byte, the highest first.
            u32 base128()
            {
                u32 v = 0;
                for (int i = 0; i < 5; i++)
                {
                    const u8 b = byte();
                    if (i == 0 && b == 0x80) { ok = false; return 0; }
                    v = (v << 7) | (b & 0x7F);
                    if (!(b & 0x80)) return v;
                }
                ok = false;
                return 0;
            }
            // 255UInt16.
            u16 u255()
            {
                const u8 code = byte();
                if (code == 253) return u16be();
                if (code == 255) return static_cast<u16>(byte() + 253);
                if (code == 254) return static_cast<u16>(byte() + 506);
                return code;
            }
        };

        void putBe16(Bytes& out, u32 v) { out.push_back(static_cast<u8>(v >> 8)); out.push_back(static_cast<u8>(v)); }
        void putBe32(Bytes& out, u32 v) { putBe16(out, v >> 16); putBe16(out, v & 0xFFFF); }

        struct Rebuilt
        {
            Bytes glyf, loca;
            std::vector<short> xMin;   // of each glyph, for hmtx's left side bearings
        };

        // The glyf table of streams, made into glyf and loca again.
        bool rebuildGlyf(const Bytes& t, Rebuilt& out)
        {
            Reader r{ t.data(), t.data() + t.size() };
            r.u16be();                                  // reserved
            const u16 options = r.u16be();
            const u32 glyphs = r.u16be();
            r.u16be();                                  // indexFormat: loca is made long, and head says so
            u32 sizes[7];
            for (u32& s : sizes) s = r.u32be();
            if (!r.ok) return false;
            Reader streams[7];
            const u8* at = r.p;
            for (u32 i = 0; i < 7; i++)
            {
                if (static_cast<size_t>(t.data() + t.size() - at) < sizes[i]) return false;
                streams[i] = Reader{ at, at + sizes[i] };
                at += sizes[i];
            }
            Reader& contours = streams[0];
            Reader& points = streams[1];
            Reader& flags = streams[2];
            Reader& coords = streams[3];
            Reader& composites = streams[4];
            Reader& boxes = streams[5];
            Reader& instructions = streams[6];
            // Which glyphs give their box rather than have it worked out.
            const u32 bitmapBytes = ((glyphs + 31) / 32) * 4;
            if (!boxes.need(bitmapBytes)) return false;
            const u8* boxBitmap = boxes.p;
            boxes.p += bitmapBytes;
            (void)options;   // bit 0: an overlap bitmap follows; nothing here needs it

            out.xMin.assign(glyphs, 0);
            for (u32 g = 0; g < glyphs; g++)
            {
                putBe32(out.loca, static_cast<u32>(out.glyf.size()));
                const short count = static_cast<short>(contours.u16be());
                const bool hasBox = (boxBitmap[g >> 3] & (0x80 >> (g & 7))) != 0;
                Bytes glyph;
                if (count == 0)
                {
                    if (hasBox) return false;
                }
                else if (count < 0)
                {
                    // Composite: its components as they were, its box given.
                    if (!hasBox) return false;
                    putBe16(glyph, 0xFFFF);
                    short box[4];
                    for (short& b : box) b = static_cast<short>(boxes.u16be());
                    for (const short b : box) putBe16(glyph, static_cast<u16>(b));
                    out.xMin[g] = box[0];
                    bool more = true, instructed = false;
                    while (more && composites.ok)
                    {
                        const u16 f = composites.u16be();
                        more = (f & 0x20) != 0;
                        instructed = instructed || (f & 0x100);
                        const size_t length = 2 + ((f & 1) ? 4 : 2) + ((f & 8) ? 2 : (f & 0x40) ? 4 : (f & 0x80) ? 8 : 0);
                        putBe16(glyph, f);
                        if (!composites.need(length)) return false;
                        glyph.insert(glyph.end(), composites.p, composites.p + length);
                        composites.p += length;
                    }
                    if (instructed)
                    {
                        const u16 n = coords.u255();
                        putBe16(glyph, n);
                        if (!instructions.need(n)) return false;
                        glyph.insert(glyph.end(), instructions.p, instructions.p + n);
                        instructions.p += n;
                    }
                }
                else
                {
                    // Simple: points as triplets, which give how far each is from the one before.
                    std::vector<u16> ends;
                    u32 total = 0;
                    for (short c = 0; c < count; c++)
                    {
                        total += points.u255();
                        ends.push_back(static_cast<u16>(total - 1));
                    }
                    std::vector<int> xs(total), ys(total);
                    std::vector<u8> on(total);
                    int x = 0, y = 0;
                    for (u32 i = 0; i < total; i++)
                    {
                        const u8 f = flags.byte();
                        const u32 index = f & 0x7F;
                        on[i] = (f & 0x80) ? 0 : 1;
                        const auto sign = [&](u32 flag, int v) { return (flag & 1) ? v : -v; };
                        int dx = 0, dy = 0;
                        if (index < 10)
                        {
                            dy = sign(index, static_cast<int>(((index & 14) << 7) + coords.byte()));
                        }
                        else if (index < 20)
                        {
                            dx = sign(index, static_cast<int>((((index - 10) & 14) << 7) + coords.byte()));
                        }
                        else if (index < 84)
                        {
                            const u32 b0 = index - 20, b1 = coords.byte();
                            dx = sign(index, static_cast<int>(1 + (b0 & 0x30) + (b1 >> 4)));
                            dy = sign(index >> 1, static_cast<int>(1 + ((b0 & 0x0C) << 2) + (b1 & 0x0F)));
                        }
                        else if (index < 120)
                        {
                            const u32 b0 = index - 84, b1 = coords.byte(), b2 = coords.byte();
                            dx = sign(index, static_cast<int>(1 + ((b0 / 12) << 8) + b1));
                            dy = sign(index >> 1, static_cast<int>(1 + (((b0 % 12) >> 2) << 8) + b2));
                        }
                        else if (index < 124)
                        {
                            const u32 b1 = coords.byte(), b2 = coords.byte(), b3 = coords.byte();
                            dx = sign(index, static_cast<int>((b1 << 4) + (b2 >> 4)));
                            dy = sign(index >> 1, static_cast<int>(((b2 & 0x0F) << 8) + b3));
                        }
                        else
                        {
                            const u32 b1 = coords.byte(), b2 = coords.byte(), b3 = coords.byte(), b4 = coords.byte();
                            dx = sign(index, static_cast<int>((b1 << 8) + b2));
                            dy = sign(index >> 1, static_cast<int>((b3 << 8) + b4));
                        }
                        x += dx;
                        y += dy;
                        xs[i] = x;
                        ys[i] = y;
                    }
                    const u16 n = coords.u255();
                    short box[4] = { 0, 0, 0, 0 };
                    if (hasBox)
                    {
                        for (short& b : box) b = static_cast<short>(boxes.u16be());
                    }
                    else if (total)
                    {
                        box[0] = static_cast<short>(*std::min_element(xs.begin(), xs.end()));
                        box[1] = static_cast<short>(*std::min_element(ys.begin(), ys.end()));
                        box[2] = static_cast<short>(*std::max_element(xs.begin(), xs.end()));
                        box[3] = static_cast<short>(*std::max_element(ys.begin(), ys.end()));
                    }
                    out.xMin[g] = box[0];
                    putBe16(glyph, static_cast<u16>(count));
                    for (const short b : box) putBe16(glyph, static_cast<u16>(b));
                    for (const u16 e : ends) putBe16(glyph, e);
                    putBe16(glyph, n);
                    if (!instructions.need(n)) return false;
                    glyph.insert(glyph.end(), instructions.p, instructions.p + n);
                    instructions.p += n;
                    // Plainly: a flag for each point, and every coordinate as two bytes from the one before.
                    for (u32 i = 0; i < total; i++) glyph.push_back(on[i]);
                    int last = 0;
                    for (u32 i = 0; i < total; i++) { putBe16(glyph, static_cast<u16>(static_cast<short>(xs[i] - last))); last = xs[i]; }
                    last = 0;
                    for (u32 i = 0; i < total; i++) { putBe16(glyph, static_cast<u16>(static_cast<short>(ys[i] - last))); last = ys[i]; }
                }
                while (glyph.size() % 4) glyph.push_back(0);
                out.glyf.insert(out.glyf.end(), glyph.begin(), glyph.end());
                if (!contours.ok || !points.ok || !flags.ok || !coords.ok || !composites.ok || !boxes.ok || !instructions.ok) return false;
            }
            putBe32(out.loca, static_cast<u32>(out.glyf.size()));
            return true;
        }

        // hmtx without left side bearings, which are each glyph's xMin.
        bool rebuildHmtx(const Bytes& t, u32 longMetrics, const std::vector<short>& xMin, Bytes& out)
        {
            Reader r{ t.data(), t.data() + t.size() };
            const u8 flags = r.byte();
            const u32 glyphs = static_cast<u32>(xMin.size());
            if (longMetrics == 0 || longMetrics > glyphs) return false;
            std::vector<u16> advances(longMetrics);
            for (u16& a : advances) a = r.u16be();
            std::vector<short> bearings(glyphs);
            for (u32 g = 0; g < glyphs; g++)
            {
                const bool absent = g < longMetrics ? (flags & 1) != 0 : (flags & 2) != 0;
                bearings[g] = absent ? xMin[g] : static_cast<short>(r.u16be());
            }
            if (!r.ok) return false;
            for (u32 g = 0; g < glyphs; g++)
            {
                if (g < longMetrics) putBe16(out, advances[g]);
                putBe16(out, static_cast<u16>(bearings[g]));
            }
            return true;
        }
    }

    namespace
    {
        u32 checksum(const Bytes& bytes)
        {
            u32 sum = 0;
            for (size_t i = 0; i < bytes.size(); i += 4)
            {
                u32 word = 0;
                for (size_t k = 0; k < 4; k++) word = (word << 8) | (i + k < bytes.size() ? bytes[i + k] : 0);
                sum += word;
            }
            return sum;
        }

        // A collection (.ttc): each font's table directory, then the tables, each once however many fonts have it.
        // fonts: each font's flavor and the indices of its tables in tables.
        Bytes collection(const std::vector<std::pair<u32, std::vector<u32>>>& fonts, const std::vector<std::pair<u32, Bytes>>& tables)
        {
            Bytes out;
            putBe32(out, tag("ttcf"));
            putBe32(out, 0x00010000);
            putBe32(out, static_cast<u32>(fonts.size()));
            u32 at = 12 + static_cast<u32>(fonts.size()) * 4;
            for (const auto& f : fonts)
            {
                putBe32(out, at);
                at += 12 + static_cast<u32>(f.second.size()) * 16;
            }
            // Where each table will be.
            std::vector<u32> place(tables.size());
            for (size_t i = 0; i < tables.size(); i++)
            {
                place[i] = at;
                at += (static_cast<u32>(tables[i].second.size()) + 3) & ~3u;
            }
            for (const auto& [flavor, indices] : fonts)
            {
                const u32 count = static_cast<u32>(indices.size());
                u32 power = 1, log = 0;
                while (power * 2 <= count) { power *= 2; log++; }
                putBe32(out, flavor);
                putBe16(out, count);
                putBe16(out, power * 16);
                putBe16(out, log);
                putBe16(out, count * 16 - power * 16);
                std::vector<u32> sorted = indices;
                std::sort(sorted.begin(), sorted.end(), [&](u32 a, u32 b) { return tables[a].first < tables[b].first; });
                for (const u32 i : sorted)
                {
                    putBe32(out, tables[i].first);
                    putBe32(out, checksum(tables[i].second));
                    putBe32(out, place[i]);
                    putBe32(out, static_cast<u32>(tables[i].second.size()));
                }
            }
            for (const auto& t : tables)
            {
                out.insert(out.end(), t.second.begin(), t.second.end());
                while (out.size() % 4) out.push_back(0);
            }
            return out;
        }
    }

    Bytes sfnt(u32 flavor, const std::vector<std::pair<u32, Bytes>>& tables)
    {
        const u32 count = static_cast<u32>(tables.size());
        u32 power = 1, log = 0;
        while (power * 2 <= count) { power *= 2; log++; }
        Bytes out;
        putBe32(out, flavor);
        putBe16(out, count);
        putBe16(out, power * 16);
        putBe16(out, log);
        putBe16(out, count * 16 - power * 16);
        // In order of tag, as fonts must be.
        std::vector<std::pair<u32, Bytes>> sorted = tables;
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        u32 at = 12 + count * 16;
        for (const auto& [name, bytes] : sorted)
        {
            putBe32(out, name);
            putBe32(out, checksum(bytes));
            putBe32(out, at);
            putBe32(out, static_cast<u32>(bytes.size()));
            at += (static_cast<u32>(bytes.size()) + 3) & ~3u;
        }
        for (const auto& t : sorted)
        {
            out.insert(out.end(), t.second.begin(), t.second.end());
            while (out.size() % 4) out.push_back(0);
        }
        return out;
    }

    bool unpackWoff2(const Bytes& data, Bytes& out, std::string& why)
    {
        why = "a broken WOFF 2 font";
        Reader r{ data.data(), data.data() + data.size() };
        r.u32be();                                   // wOF2
        const u32 flavor = r.u32be();
        r.u32be();                                   // length
        const u32 count = r.u16be();
        r.u16be();                                   // reserved
        r.u32be();                                   // the size of the font it was
        const u32 packedSize = r.u32be();
        if (!r.need(24)) return false;               // a header cut short: skipping on would leave the end behind
        r.p += 24;                                   // versions, metadata and private data
        if (!r.ok || count == 0) return false;
        struct Entry { u32 name; u32 length; u32 stored; bool changed; };
        std::vector<Entry> entries;
        for (u32 i = 0; i < count; i++)
        {
            const u8 flags = r.byte();
            Entry e{};
            e.name = (flags & 0x3F) == 63 ? r.u32be() : tag(kKnown[flags & 0x3F]);
            const u32 version = flags >> 6;
            e.length = r.base128();
            // glyf and loca are changed unless their version is 3; the others only if it isn't 0.
            const bool glyfOrLoca = e.name == tag("glyf") || e.name == tag("loca");
            e.changed = glyfOrLoca ? version != 3 : version != 0;
            e.stored = e.changed ? r.base128() : e.length;
            entries.push_back(e);
        }
        // A collection: which of the tables each of its fonts has.
        std::vector<std::pair<u32, std::vector<u32>>> fonts;
        if (flavor == tag("ttcf"))
        {
            r.u32be();                               // its version
            const u32 numFonts = r.u255();
            for (u32 f = 0; f < numFonts && r.ok; f++)
            {
                const u32 numTables = r.u255();
                std::pair<u32, std::vector<u32>> font{ r.u32be(), {} };
                for (u32 t = 0; t < numTables && r.ok; t++)
                {
                    const u32 index = r.u255();
                    if (index >= count) r.ok = false;
                    font.second.push_back(index);
                }
                fonts.push_back(std::move(font));
            }
            if (fonts.empty()) r.ok = false;
        }
        if (!r.ok || static_cast<size_t>(r.end - r.p) < packedSize) return false;

        // All of them, one after another, packed together.
        size_t total = 0;
        for (const Entry& e : entries) total += e.stored;
        Bytes all(total);
        size_t made = total;
        if (BrotliDecoderDecompress(packedSize, r.p, &made, all.data()) != BROTLI_DECODER_RESULT_SUCCESS || made != total)
        {
            why = "a WOFF 2 font whose tables can't be unpacked";
            return false;
        }

        if (!fonts.empty())
        {
            // Each table's bytes as stored; glyf (with its loca) and hmtx made again for the font they are in.
            std::vector<Bytes> stored;
            size_t from = 0;
            for (const Entry& e : entries)
            {
                stored.emplace_back(all.begin() + static_cast<long>(from), all.begin() + static_cast<long>(from + e.stored));
                from += e.stored;
            }
            std::vector<std::pair<u32, Bytes>> tables(entries.size());
            std::vector<bool> done(entries.size(), false);
            for (const auto& [fontFlavor, indices] : fonts)
            {
                (void)fontFlavor;
                int glyf = -1, loca = -1, hmtx = -1, hhea = -1, head = -1;
                for (const u32 i : indices)
                {
                    const u32 n = entries[i].name;
                    if (n == tag("glyf")) glyf = static_cast<int>(i);
                    else if (n == tag("loca")) loca = static_cast<int>(i);
                    else if (n == tag("hmtx")) hmtx = static_cast<int>(i);
                    else if (n == tag("hhea")) hhea = static_cast<int>(i);
                    else if (n == tag("head")) head = static_cast<int>(i);
                }
                Rebuilt again;
                const bool changed = glyf >= 0 && entries[static_cast<size_t>(glyf)].changed;
                if (changed && !rebuildGlyf(stored[static_cast<size_t>(glyf)], again))
                {
                    why = "a WOFF 2 collection whose outlines can't be made again";
                    return false;
                }
                for (const u32 i : indices)
                {
                    if (done[i]) continue;
                    const Entry& e = entries[i];
                    Bytes t = stored[i];
                    if (changed && static_cast<int>(i) == glyf) t = again.glyf;
                    else if (changed && static_cast<int>(i) == loca) t = again.loca;
                    else if (static_cast<int>(i) == hmtx && e.changed)
                    {
                        u32 longMetrics = 0;
                        if (hhea >= 0 && stored[static_cast<size_t>(hhea)].size() >= 36)
                            longMetrics = (static_cast<u32>(stored[static_cast<size_t>(hhea)][34]) << 8) | stored[static_cast<size_t>(hhea)][35];
                        Bytes rebuiltHmtx;
                        if (!changed || !rebuildHmtx(stored[i], longMetrics, again.xMin, rebuiltHmtx))
                        {
                            why = "a WOFF 2 collection whose metrics can't be made again";
                            return false;
                        }
                        t = rebuiltHmtx;
                    }
                    else if (static_cast<int>(i) == head && changed && t.size() >= 52)
                    {
                        t[50] = 0;   // loca is long now
                        t[51] = 1;
                    }
                    tables[i] = { e.name, std::move(t) };
                    done[i] = true;
                }
            }
            out = collection(fonts, tables);
            return true;
        }

        std::vector<std::pair<u32, Bytes>> tables;
        Rebuilt rebuilt;
        bool glyfChanged = false;
        size_t at = 0;
        Bytes changedHmtx;
        for (const Entry& e : entries)
        {
            Bytes t(all.begin() + static_cast<long>(at), all.begin() + static_cast<long>(at + e.stored));
            at += e.stored;
            if (e.name == tag("glyf") && e.changed)
            {
                if (!rebuildGlyf(t, rebuilt))
                {
                    why = "a WOFF 2 font whose outlines can't be made again";
                    return false;
                }
                glyfChanged = true;
                tables.push_back({ e.name, rebuilt.glyf });
            }
            else if (e.name == tag("loca") && e.changed)
            {
                continue;   // made with glyf
            }
            else if (e.name == tag("hmtx") && e.changed)
            {
                changedHmtx = t;
            }
            else
            {
                tables.push_back({ e.name, std::move(t) });
            }
        }
        if (glyfChanged)
        {
            tables.push_back({ tag("loca"), rebuilt.loca });
        }
        for (auto& [name, bytes] : tables)
        {
            // loca is long now; head must say so.
            if (name == tag("head") && glyfChanged && bytes.size() >= 52)
            {
                bytes[50] = 0;
                bytes[51] = 1;
            }
        }
        if (!changedHmtx.empty())
        {
            u32 longMetrics = 0;
            for (const auto& [name, bytes] : tables)
                if (name == tag("hhea") && bytes.size() >= 36) longMetrics = (static_cast<u32>(bytes[34]) << 8) | bytes[35];
            Bytes hmtx;
            if (!glyfChanged || !rebuildHmtx(changedHmtx, longMetrics, rebuilt.xMin, hmtx))
            {
                why = "a WOFF 2 font whose metrics can't be made again";
                return false;
            }
            tables.push_back({ tag("hmtx"), hmtx });
        }
        out = sfnt(flavor, tables);
        return true;
    }
}
