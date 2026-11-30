// cook music export: an XM made into a MIDI file and a SoundFont of its instruments, for another program to play and
// change: a DAW's tracks, each with a sampler. The song is walked as a tracker plays it (its speed and tempo, breaks,
// jumps, loops, delays and cuts), each channel a track and each instrument a program, its notes' loudness their
// velocity and changes to it while they sound the channel's expression. Slides and vibratos are a tracker's, and stay
// behind.
#include "sf2.h"
#include "xm.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
    struct Event
    {
        long time;      // in XM ticks: MIDI's, with 24 to a beat, so that the XM's tempo is its BPM
        int order;      // what comes first at the same time: offs, then programs and controls, then ons
        std::string bytes;
    };

    struct Channel
    {
        int key = -1;          // the MIDI key sounding, or -1
        int instrument = 0;    // the XM's, 1 to 128
        int program = -1;      // last sent
        int volume = 64;       // 0 to 64, as the tracker has it now
        int noteVolume = 64;   // as the note began: its velocity
        int expression = 127;  // last sent
        int pan = -1;          // last sent
        int slide = 0;         // Axy's memory
        int loopRow = 0, loopCount = 0;
        std::vector<Event> events;
    };

    std::string vlq(unsigned long v)
    {
        std::string o(1, static_cast<char>(v & 0x7F));
        while (v >>= 7) o.insert(o.begin(), static_cast<char>(0x80 | (v & 0x7F)));
        return o;
    }

    std::string be32(unsigned v)
    {
        return { static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8), static_cast<char>(v) };
    }

    std::string track(std::vector<Event> events)
    {
        std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.time != b.time ? a.time < b.time : a.order < b.order; });
        std::string body;
        long last = 0;
        for (const Event& e : events)
        {
            body += vlq(static_cast<unsigned long>(e.time - last));
            body += e.bytes;
            last = e.time;
        }
        body += vlq(0);
        body += std::string("\xFF\x2F\x00", 3);
        return "MTrk" + be32(static_cast<unsigned>(body.size())) + body;
    }

    std::string text(int kind, const std::string& t)
    {
        const std::string s = t.substr(0, 120);
        return std::string(1, '\xFF') + static_cast<char>(kind) + vlq(static_cast<unsigned long>(s.size())) + s;
    }

    bool readAll(const std::string& path, std::string& out)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    bool writeAll(const std::string& path, const std::string& bytes)
    {
        std::ofstream out(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(out);
    }

    int midiChannelOf(int c)
    {
        static const int kChannels[15] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15 };   // not 10, the drums
        return kChannels[c % 15];
    }

    // The loudness a sample begins at, for a note of an instrument.
    int sampleVolume(const xm::Song& song, int instrument, int note)
    {
        if (instrument < 1 || instrument > static_cast<int>(song.instruments.size())) return 64;
        const xm::Instrument& in = song.instruments[static_cast<size_t>(instrument - 1)];
        const int which = note >= 1 && note <= 96 ? in.map[note - 1] : 0;
        return which < static_cast<int>(in.samples.size()) ? in.samples[static_cast<size_t>(which)].volume : 64;
    }
}

int musicExport(int argc, char** argv)
{
    std::string from, to, fontPath;
    bool font = true;
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--soundfont" && i + 1 < argc) fontPath = argv[++i];
        else if (a == "--no-soundfont") font = false;
        else if (from.empty()) from = a;
        else if (to.empty()) to = a;
        else
        {
            fprintf(stderr, "cook music export SONG.xm OUT.mid [--soundfont OUT.sf2 | --no-soundfont]\n");
            return 2;
        }
    }
    if (from.empty() || to.empty())
    {
        fprintf(stderr, "cook music export SONG.xm OUT.mid [--soundfont OUT.sf2 | --no-soundfont]\n");
        return 2;
    }
    std::string bytes, why;
    xm::Song song;
    if (!readAll(from, bytes))
    {
        fprintf(stderr, "cannot read %s\n", from.c_str());
        return 1;
    }
    if (!xm::read(bytes, song, why))
    {
        fprintf(stderr, "%s: %s (a MOD or S3M can be opened in the Music window and saved as an XM)\n", from.c_str(), why.c_str());
        return 1;
    }
    if (fontPath.empty())
    {
        std::filesystem::path p(std::u8string(to.begin(), to.end()));
        p.replace_extension(".sf2");
        const std::u8string u = p.u8string();
        fontPath.assign(u.begin(), u.end());
    }

    // Walked as it plays, row by row, until it ends or goes back to somewhere it has been.
    std::vector<Channel> ch(static_cast<size_t>(song.channels));
    std::vector<Event> tempo;
    int speed = std::max(1, song.speed), bpm = std::max(32, song.tempo);
    const double firstTick = 2.5 / bpm;
    const auto setTempo = [&](long t, int b) {
        const unsigned us = static_cast<unsigned>(60000000.0 / b);
        // One at a time: a row's own replaces one said at the same moment.
        tempo.erase(std::remove_if(tempo.begin(), tempo.end(), [&](const Event& e) { return e.time == t && e.bytes.size() > 1 && e.bytes[1] == 'Q'; }), tempo.end());
        tempo.push_back({ t, 1, std::string("\xFF\x51\x03", 3) + be32(us).substr(1) });
    };
    setTempo(0, bpm);
    tempo.push_back({ 0, 0, text(3, song.name.empty() ? "Nexgen" : song.name) });
    const auto off = [&](Channel& c, int mc, long t) {
        if (c.key < 0) return;
        c.events.push_back({ t, 0, { static_cast<char>(0x80 | mc), static_cast<char>(c.key), 0 } });
        c.key = -1;
    };
    const auto control = [&](Channel& c, int mc, long t, int number, int value) {
        c.events.push_back({ t, 1, { static_cast<char>(0xB0 | mc), static_cast<char>(number), static_cast<char>(std::max(0, std::min(127, value))) } });
    };
    const auto express = [&](Channel& c, int mc, long t) {
        const int e = c.key < 0 ? 127 : std::min(127, c.volume * 127 / std::max(1, c.noteVolume));
        if (e != c.expression)
        {
            control(c, mc, t, 11, e);
            c.expression = e;
        }
    };

    std::set<std::pair<size_t, int>> been;
    size_t order = 0;
    int row = 0;
    long t = 0, notes = 0;
    double seconds = 0;
    const long longest = 60L * 60 * 50;   // an hour of ticks at the slowest likely
    while (order < song.orders.size() && t < longest)
    {
        const size_t p = static_cast<size_t>(song.orders[order]);
        if (p >= song.patterns.size())
        {
            order++;
            row = 0;
            continue;
        }
        const int rows = song.rows[p];
        if (row >= rows)
        {
            order++;
            row = 0;
            continue;
        }
        const bool looping = std::any_of(ch.begin(), ch.end(), [](const Channel& c) { return c.loopCount > 0; });
        if (!looping && !been.insert({ order, row }).second) break;   // round again: the song's end
        const xm::Cell* cells = &song.patterns[p][static_cast<size_t>(row * song.channels)];

        // What the row says for all: speed and tempo, a delay, where to go next.
        int delay = 0, breakRow = -1, loopTo = -1;
        long jumpOrder = -1;
        for (int k = 0; k < song.channels; k++)
        {
            const xm::Cell& c = cells[k];
            const int x = c.param >> 4, y = c.param & 15;
            if (c.effect == 0xF && c.param)
            {
                if (c.param < 32) speed = c.param;
                else
                {
                    bpm = c.param;
                    setTempo(t, bpm);
                }
            }
            else if (c.effect == 0xB) { jumpOrder = c.param; breakRow = breakRow < 0 ? 0 : breakRow; }
            else if (c.effect == 0xD) breakRow = x * 10 + y;
            else if (c.effect == 0xE && x == 0xE) delay = y;
            else if (c.effect == 0xE && x == 6)
            {
                Channel& h = ch[static_cast<size_t>(k)];
                if (y == 0) h.loopRow = row;
                else if (h.loopCount == 0) { h.loopCount = y; loopTo = h.loopRow; }
                else if (--h.loopCount > 0) loopTo = h.loopRow;
            }
        }

        // Each channel's notes, loudness and pan, at the tick it happens.
        for (int k = 0; k < song.channels; k++)
        {
            const xm::Cell& c = cells[k];
            Channel& h = ch[static_cast<size_t>(k)];
            const int mc = midiChannelOf(k);
            const int x = c.param >> 4, y = c.param & 15;
            const long at = t + (c.effect == 0xE && x == 0xD && y < speed ? y : 0);
            const bool porta = c.effect == 3 || c.effect == 5 || (c.volume >> 4) == 0xF;
            if (c.instrument) h.instrument = c.instrument;
            if (c.note == 97 || (c.effect == 20 && c.param < speed))
            {
                off(h, mc, c.note == 97 ? at : t + c.param);
                h.expression = 127;
            }
            else if (c.note >= 1 && c.note <= 96 && !(porta && h.key >= 0))
            {
                off(h, mc, at);
                if (h.instrument >= 1 && h.instrument != h.program + 1)
                {
                    h.program = h.instrument - 1;
                    h.events.push_back({ at, 1, { static_cast<char>(0xC0 | mc), static_cast<char>(h.program) } });
                }
                h.volume = sampleVolume(song, h.instrument, c.note);
                if (c.volume >= 0x10 && c.volume <= 0x50) h.volume = c.volume - 0x10;
                if (c.effect == 0xC) h.volume = std::min(64, static_cast<int>(c.param));
                if (h.expression != 127) control(h, mc, at, 11, 127);
                h.expression = 127;
                h.noteVolume = std::max(1, h.volume);
                h.key = std::max(0, std::min(127, c.note + 11));   // the XM's C-4 is MIDI's 60
                const int velocity = std::max(1, h.volume * 127 / 64);
                h.events.push_back({ at, 2, { static_cast<char>(0x90 | mc), static_cast<char>(h.key), static_cast<char>(velocity) } });
                notes++;
            }
            else
            {
                if (c.instrument && h.key >= 0) h.volume = sampleVolume(song, h.instrument, h.key - 11);
                if (c.volume >= 0x10 && c.volume <= 0x50) h.volume = c.volume - 0x10;
                if (c.effect == 0xC) h.volume = std::min(64, static_cast<int>(c.param));
                express(h, mc, at);
            }
            // Pans: 8xx, and the volume column's Px.
            int pan = -1;
            if (c.effect == 8) pan = c.param / 2;
            if ((c.volume >> 4) == 0xC) pan = (c.volume & 15) * 8;
            if (pan >= 0 && pan != h.pan)
            {
                control(h, mc, at, 10, pan);
                h.pan = pan;
            }
            // Loudness that moves: fine slides on the first tick, Axy and the volume column's on the others.
            if (c.effect == 0xE && x == 0xA) h.volume = std::min(64, h.volume + y);
            if (c.effect == 0xE && x == 0xB) h.volume = std::max(0, h.volume - y);
            if ((c.volume >> 4) == 8) h.volume = std::max(0, h.volume - (c.volume & 15));
            if ((c.volume >> 4) == 9) h.volume = std::min(64, h.volume + (c.volume & 15));
            if ((c.effect == 0xA || c.effect == 5 || c.effect == 6) && c.param) h.slide = c.param;
            express(h, mc, at);
            for (int tick = 1; tick < speed * (1 + delay); tick++)
            {
                if (c.effect == 0xA || c.effect == 5 || c.effect == 6) h.volume = std::max(0, std::min(64, h.volume + ((h.slide >> 4) ? (h.slide >> 4) : -(h.slide & 15))));
                if ((c.volume >> 4) == 6) h.volume = std::max(0, h.volume - (c.volume & 15));
                if ((c.volume >> 4) == 7) h.volume = std::min(64, h.volume + (c.volume & 15));
                if (c.effect == 0xA || c.effect == 5 || c.effect == 6 || (c.volume >> 4) == 6 || (c.volume >> 4) == 7) express(h, mc, t + tick);
            }
            // A cut: ECx.
            if (c.effect == 0xE && x == 0xC && y < speed) off(h, mc, t + y);
        }

        t += static_cast<long>(speed) * (1 + delay);
        seconds += speed * (1 + delay) * 2.5 / bpm;
        if (loopTo >= 0)
        {
            row = loopTo;
        }
        else if (jumpOrder >= 0 || breakRow >= 0)
        {
            order = jumpOrder >= 0 ? static_cast<size_t>(jumpOrder) : order + 1;
            row = std::max(0, breakRow);
        }
        else
        {
            row++;
        }
    }
    for (int k = 0; k < song.channels; k++) off(ch[static_cast<size_t>(k)], midiChannelOf(k), t);

    // Written: a track for the tempo, then one for each channel with notes in it.
    std::string mid;
    int tracks = 1;
    std::string body = track(tempo);
    for (int k = 0; k < song.channels; k++)
    {
        Channel& h = ch[static_cast<size_t>(k)];
        if (h.events.empty()) continue;
        h.events.push_back({ 0, 0, text(3, "Channel " + std::to_string(k + 1)) });
        body += track(h.events);
        tracks++;
    }
    mid = "MThd" + be32(6) + std::string("\x00\x01", 2) + static_cast<char>(tracks >> 8) + static_cast<char>(tracks) + std::string("\x00\x18", 2) + body;
    if (!writeAll(to, mid))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    if (font && !writeAll(fontPath, sf2::write(song.name, song.instruments, firstTick)))
    {
        fprintf(stderr, "cannot write %s\n", fontPath.c_str());
        return 1;
    }
    printf("%s: %ld notes, %d tracks, %.1f seconds%s%s\n", to.c_str(), notes, tracks - 1, seconds, font ? ", its instruments in " : "", font ? fontPath.c_str() : "");
    return 0;
}
