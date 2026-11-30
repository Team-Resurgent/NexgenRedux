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
