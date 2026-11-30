// FastTracker 2's XM written: a header, the orders, the patterns packed, then each instrument and its one sample, the
// sample's 16 bits written as each one's difference from the one before.
#include "xm.h"

#include <math.h>

#include <algorithm>

namespace xm
{
    namespace
    {
        void put16(std::string& o, int v)
        {
            o += static_cast<char>(v & 0xFF);
            o += static_cast<char>((v >> 8) & 0xFF);
        }

        void put32(std::string& o, unsigned v)
        {
            put16(o, static_cast<int>(v & 0xFFFF));
            put16(o, static_cast<int>(v >> 16));
        }

        void putText(std::string& o, const std::string& text, size_t size, char fill)
        {
            std::string t = text.substr(0, size);
            t.resize(size, fill);
            o += t;
        }
    }

    int noteOfPeriod(int period)
    {
        if (period <= 0) return 0;
        const int note = static_cast<int>(lround(49 + 12 * log2(428.0 / period)));
        return std::max(1, std::min(96, note));
    }

    std::string write(const Song& song)
    {
        std::string o;
        o += "Extended Module: ";
        putText(o, song.name, 20, '\0');
        o += static_cast<char>(0x1A);
        putText(o, "Nexgen cook", 20, ' ');
        put16(o, 0x0104);
        put32(o, 276);   // the header from here: what follows, and the orders
        const int orders = std::max(1, std::min(256, static_cast<int>(song.orders.size())));
        put16(o, orders);
        put16(o, std::max(0, std::min(orders - 1, song.restart)));
        put16(o, std::max(1, std::min(32, song.channels)));
        put16(o, static_cast<int>(song.patterns.size()));
        put16(o, std::min(128, static_cast<int>(song.instruments.size())));
        put16(o, 0);   // the Amiga's table of pitches
        put16(o, song.speed);
        put16(o, song.tempo);
        for (int k = 0; k < 256; k++) o += static_cast<char>(k < static_cast<int>(song.orders.size()) ? song.orders[static_cast<size_t>(k)] : 0);

        // The patterns: each cell as many of its five as it has, after a byte saying which.
        for (size_t p = 0; p < song.patterns.size(); p++)
        {
            const std::vector<Cell>& cells = song.patterns[p];
            const int rows = p < song.rows.size() ? std::max(1, std::min(256, song.rows[p])) : 64;
            std::string packed;
            for (int i = 0; i < rows * song.channels; i++)
            {
                const Cell c = static_cast<size_t>(i) < cells.size() ? cells[static_cast<size_t>(i)] : Cell{};
                const int parts[5] = { c.note, c.instrument, c.volume, c.effect, c.param };
                int has = 0;
                for (int k = 0; k < 5; k++)
                    if (parts[k]) has |= 1 << k;
                packed += static_cast<char>(0x80 | has);
                for (int k = 0; k < 5; k++)
                    if (has & (1 << k)) packed += static_cast<char>(parts[k]);
            }
            put32(o, 9);
            o += '\0';
            put16(o, rows);
            put16(o, static_cast<int>(packed.size()));
            o += packed;
        }

        // The instruments, each with its samples: their headers, then their sounds, each a difference from the one
        // before.
        for (size_t i = 0; i < song.instruments.size() && i < 128; i++)
        {
            const Instrument& in = song.instruments[i];
            const size_t count = std::min<size_t>(16, in.samples.size());
            put32(o, count ? 263 : 29);
            putText(o, in.name, 22, '\0');
            o += '\0';
            put16(o, static_cast<int>(count));
            if (count == 0) continue;
            put32(o, 40);
            for (int k = 0; k < 96; k++) o += static_cast<char>(std::min<int>(in.map[k], static_cast<int>(count) - 1));
            const size_t points = std::min<size_t>(12, in.volume.size());
            for (size_t k = 0; k < 12; k++)
            {
                put16(o, k < points ? in.volume[k].first : 0);
                put16(o, k < points ? std::max(0, std::min(64, in.volume[k].second)) : 0);
            }
            o.append(48, '\0');   // the pan envelope: none
            o += static_cast<char>(points);
            o += '\0';
            o += static_cast<char>(in.sustain >= 0 ? in.sustain : 0);
            o += '\0';            // its loop: none
            o += '\0';
            o += '\0';            // the pan envelope's sustain and loop
            o += '\0';
            o += '\0';
            o += static_cast<char>(points ? 1 | (in.sustain >= 0 ? 2 : 0) : 0);
            o += '\0';
            o.append(4, '\0');    // its own vibrato: none
            put16(o, std::max(0, std::min(0xFFF, in.fadeout)));
            o.append(22, '\0');
            for (size_t k = 0; k < count; k++)
            {
                const Sample& s = in.samples[k];
                const size_t length = s.data.size();
                const bool loops = s.loopLength > 0 && s.loopStart < length;
                const size_t loopLength = loops ? std::min(s.loopLength, length - s.loopStart) : 0;
                put32(o, static_cast<unsigned>(length * 2));
                put32(o, static_cast<unsigned>((loops ? s.loopStart : 0) * 2));
                put32(o, static_cast<unsigned>(loopLength * 2));
                o += static_cast<char>(std::max(0, std::min(64, s.volume)));
                o += static_cast<char>(std::max(-128, std::min(127, s.finetune)));
                o += static_cast<char>(0x10 | (loops ? 1 : 0));   // 16 bits; looped forwards
                o += static_cast<char>(std::max(0, std::min(255, s.pan)));
                o += static_cast<char>(std::max(-96, std::min(95, s.relative)));
                o += '\0';
                putText(o, s.name, 22, '\0');
            }
            for (size_t k = 0; k < count; k++)
            {
                short was = 0;
                for (short v : in.samples[k].data)
                {
                    put16(o, static_cast<short>(v - was));
                    was = v;
                }
            }
        }
        return o;
    }
}

namespace xm
{
    bool read(const std::string& f, Song& song, std::string& why)
    {
        const auto byte = [&](size_t at) { return at < f.size() ? static_cast<unsigned char>(f[at]) : 0; };
        const auto le16 = [&](size_t at) { return static_cast<unsigned>(byte(at) | byte(at + 1) << 8); };
        const auto le32 = [&](size_t at) { return le16(at) | le16(at + 2) << 16; };
        const auto text = [&](size_t at, size_t size) {
            std::string t = at + size <= f.size() ? f.substr(at, size) : std::string();
            t = t.substr(0, t.find('\0'));
            for (char& c : t) c = static_cast<unsigned char>(c) < 32 ? ' ' : c;
            while (!t.empty() && t.back() == ' ') t.pop_back();
            return t;
        };
        if (f.size() < 80 || f.compare(0, 17, "Extended Module: ") != 0)
        {
            why = "it isn't an XM";
            return false;
        }
        song = Song();
        song.name = text(17, 20);
        const size_t header = le32(60);
        const unsigned orders = std::min(256u, le16(64)), patterns = le16(70), instruments = std::min(128u, le16(72));
        song.restart = static_cast<int>(le16(66));
        song.channels = static_cast<int>(std::max(1u, std::min(32u, le16(68))));
        song.speed = static_cast<int>(le16(76));
        song.tempo = static_cast<int>(le16(78));
        for (unsigned k = 0; k < orders; k++) song.orders.push_back(byte(80 + k));

        // The patterns, unpacked.
        size_t at = 60 + header;
        for (unsigned p = 0; p < patterns; p++)
        {
            const size_t length = le32(at);
            const int rows = static_cast<int>(le16(at + 5));
            const size_t packed = le16(at + 7);
            size_t k = at + length;
            const size_t end = k + packed;
            at = end;
            if (end > f.size())
            {
                why = "it ends in a pattern";
                return false;
            }
            std::vector<Cell> cells(static_cast<size_t>(rows * song.channels));
            for (Cell& c : cells)
            {
                if (packed == 0 || k >= end) break;
                const unsigned first = byte(k++);
                int* parts[5] = { &c.note, &c.instrument, &c.volume, &c.effect, &c.param };
                if (first & 0x80)
                {
                    for (int b = 0; b < 5; b++)
                        if (first & (1u << b)) *parts[b] = byte(k++);
                }
                else
                {
                    *parts[0] = static_cast<int>(first);
                    for (int b = 1; b < 5; b++) *parts[b] = byte(k++);
                }
            }
            song.rows.push_back(rows);
            song.patterns.push_back(cells);
        }

        // The instruments: their headers, then their samples' headers and sounds.
        for (unsigned i = 0; i < instruments && at + 29 <= f.size(); i++)
        {
            Instrument in;
            const size_t size = le32(at);
            in.name = text(at + 4, 22);
            const unsigned count = le16(at + 27);
            const size_t sampleHeader = count ? le32(at + 29) : 40;
            if (count)
            {
                for (int k = 0; k < 96; k++) in.map[k] = static_cast<unsigned char>(byte(at + 33 + static_cast<size_t>(k)));
                const unsigned points = std::min(12u, static_cast<unsigned>(byte(at + 225)));
                const unsigned flags = byte(at + 233);
                if (flags & 1)
                {
                    for (unsigned k = 0; k < points; k++) in.volume.push_back({ static_cast<int>(le16(at + 129 + k * 4)), static_cast<int>(le16(at + 131 + k * 4)) });
                    in.sustain = (flags & 2) ? byte(at + 227) : -1;
                }
                in.fadeout = static_cast<int>(le16(at + 239));
            }
            at += size;
            size_t data = at + count * sampleHeader;
            for (unsigned s = 0; s < count; s++)
            {
                const size_t h = at + s * sampleHeader;
                Sample x;
                const size_t bytes = le32(h);
                const unsigned type = byte(h + 14);
                const bool wide = type & 0x10;
                const size_t unit = wide ? 2 : 1;
                x.volume = std::min(64, static_cast<int>(byte(h + 12)));
                x.finetune = static_cast<signed char>(byte(h + 13));
                x.pan = byte(h + 15);
                x.relative = static_cast<signed char>(byte(h + 16));
                x.name = text(h + 18, 22);
                const size_t length = std::min(bytes, f.size() > data ? f.size() - data : 0) / unit;
                x.data.resize(length);
                int v = 0;
                for (size_t n = 0; n < length; n++)
                {
                    v = wide ? static_cast<short>(v + static_cast<short>(le16(data + n * 2))) : static_cast<signed char>(v + static_cast<signed char>(byte(data + n)));
                    x.data[n] = static_cast<short>(wide ? v : v * 256);
                }
                data += bytes;
                if (type & 3)
                {
                    x.loopStart = std::min<size_t>(le32(h + 4) / unit, length);
                    x.loopLength = std::min<size_t>(le32(h + 8) / unit, length - x.loopStart);
                    if ((type & 3) == 2 && x.loopLength > 1)
                    {
                        // Ping-pong: the loop and then it backwards, looped forwards.
                        const size_t end = x.loopStart + x.loopLength;
                        x.data.resize(end);
                        for (size_t n = end - 1; n > x.loopStart + 1; n--) x.data.push_back(x.data[n - 1]);
                        x.loopLength = x.data.size() - x.loopStart;
                    }
                }
                in.samples.push_back(x);
            }
            at = data;
            song.instruments.push_back(in);
        }
        return true;
    }
}
