// cook music: tracker music (MOD and XM) played as the engine plays it, by the engine's own player, into a WAV; and,
// for an editor, when each row of it is heard.
#include "audio/audio.h"
#include "audio/tracker.h"
#include "tools/cook/third_party.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

int musicImport(int argc, char** argv);
int musicImportSid(int argc, char** argv);
int musicExport(int argc, char** argv);
int musicPlay();
int musicInstruments();

using nx::i16;
using nx::u8;
using nx::u32;

namespace
{
    const char kMusicHelp[] =
        "Tracker music, MOD and XM, as the engine plays it.\n"
        "\n"
        "  cook music render <song> <out.wav> [options]   or out.ogg, as Ogg Vorbis\n"
        "      --from ORDER[,ROW]   from that part of the song: an order (from 0) and a row of its pattern\n"
        "      --pattern N          only pattern N, once\n"
        "      --seconds S          no longer than this (10 minutes at most)\n"
        "      --timeline FILE      when each row is heard: a line of JSON a row, {\"t\":seconds,\"order\":o,\"row\":r}\n"
        "  cook music import <song.mid> <out.mod> [options]\n"
        "                           a MIDI file made into a MOD: its notes on rows, each MIDI channel a sample of its\n"
        "                           own, and each drum key, in channels of their own\n"
        "      --channels N         of the MOD (8, up to 32)\n"
        "      --rows-per-beat N    (4)\n"
        "      --sound CH=SOUND     what MIDI channel CH sounds as: piano, epiano, bells, vibes, marimba, organ, guitar,\n"
        "                           pluck, harp, bass, sid bass, strings, brass, reed, flute, lead, sid lead, chip, pad,\n"
        "                           synth, steel, choir, trumpet, accordion, dist guitar, sitar, timpani, a drum's name,\n"
        "                           wav:FILE, line:LINE, or mod:SONG.mod:N\n"
        "      --drum KEY=SOUND     the same for a drum key: kick, snare, clap, closed hat, open hat, crash, ride, tom,\n"
        "                           cowbell, shaker, conga, rim, triangle, woodblock, timbale, splash, guiro\n"
        "      --transpose CH=N     a channel's notes up or down N semitones; dKEY=N a drum key's\n"
        "      --soundfont FILE     a SoundFont (.sf2): each channel its program's preset, the drums its kit (bank\n"
        "                           128), every channel and drum not given another sound; its notes let go with\n"
        "                           a key off, its release heard\n"
        "  cook music import --info <song.mid>   its channels and drum keys, a line of JSON each\n"
        "  cook music import <tune.sid> <out.mod> [options]\n"
        "                           a Commodore 64 SID tune (PSID or RSID) made into a MOD: its code run, and its three\n"
        "                           voices' notes, pitches and loudness written on rows, their waves as samples; made\n"
        "                           as far as it comes round, if it does, and jumping back there, or to its end\n"
        "      --tune N             which of its tunes (its main one if not said)\n"
        "      --seconds S          at most this much of it (up to 600; 180 for a tune that doesn't come round)\n"
        "      --speed N            frames a row (found from its notes if not said)\n"
        "  cook music import --info <tune.sid>   its name, author and tunes, a line of JSON each; --lengths each tune's\n"
        "                           seconds too, and where it comes round (followed up to 20 minutes to find out)\n"
        "  cook music export <song.xm> <out.mid> [options]   a MIDI file for a DAW, each channel a track and each\n"
        "                           instrument a program, with a SoundFont of the instruments beside it (out.sf2)\n"
        "      --soundfont FILE     where the SoundFont goes\n"
        "      --no-soundfont       the MIDI file alone\n"
        "  cook music info <song>   its name and channels\n"
        "  cook music instruments   the sounds made for instruments and drums, a line of JSON each: name, line, held,\n"
        "                           and General MIDI's instruments it is for\n"
        "  cook music play          a song played on this computer's sound, as an editor tells it, a line at a time:\n"
        "                           open FILE, update FILE (taken in as it plays), play ORDER ROW, stop,\n"
        "                           loop off|song|pattern|once, mute CHANNEL 0|1, time SPEED TEMPO (now, as it plays;\n"
        "                           0 leaves one), note CHANNEL INSTRUMENT NOTE (a note\n"
        "                           played now, 1 C-0, 49 C-4, 0 lets it go), quit; it says \"at ORDER ROW\" as\n"
        "                           each row is heard, and \"ended\"\n"
        "\n"
        "It ends where the song would go back to a part it has played already, or past its last.\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook music --help says what can be asked.\n", why.c_str());
        return 2;
    }

    bool readFile(const std::string& path, std::vector<u8>& out)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
        if (!in)
        {
            return false;
        }
        out.resize(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        return out.empty() || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())));
    }

    void put(std::string& b, u32 v, int bytes)
    {
        for (int k = 0; k < bytes; k++)
        {
            b += static_cast<char>((v >> (8 * k)) & 0xff);
        }
    }

    bool writeWav(const std::string& path, const std::vector<i16>& stereo)
    {
        std::string b = "RIFF";
        const u32 data = static_cast<u32>(stereo.size() * 2);
        put(b, 36 + data, 4);
        b += "WAVEfmt ";
        put(b, 16, 4);
        put(b, 1, 2);
        put(b, 2, 2);
        put(b, nx::kMixRate, 4);
        put(b, nx::kMixRate * 4, 4);
        put(b, 4, 2);
        put(b, 16, 2);
        b += "data";
        put(b, data, 4);
        b.append(reinterpret_cast<const char*>(stereo.data()), stereo.size() * 2);
        std::ofstream out(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        return out.write(b.data(), static_cast<std::streamsize>(b.size())) && out.flush();
    }

    bool isXm(const std::vector<u8>& f) { return f.size() > 80 && memcmp(f.data(), "Extended Module: ", 17) == 0; }

    // Only one pattern, once: the song's orders made that pattern alone.
    bool onlyPattern(std::vector<u8>& f, u32 pattern)
    {
        if (isXm(f))
        {
            f[64] = 1;
            f[65] = 0;
            f[66] = f[67] = 0;   // round again from the first
            f[80] = static_cast<u8>(pattern);
            return pattern < static_cast<u32>(f[70] | f[71] << 8);
        }
        if (f.size() < 1084)
        {
            return false;
        }
        // As many patterns as its orders reach, which is as many as it has.
        u32 patterns = 0;
        for (u32 o = 0; o < 128; o++)
        {
            patterns = f[952 + o] + 1u > patterns ? f[952 + o] + 1u : patterns;
        }
        if (pattern >= patterns)
        {
            return false;
        }
        f[950] = 1;
        f[951] = 0;
        f[952] = static_cast<u8>(pattern);
        return true;
    }

    int render(int argc, char** argv)
    {
        std::string from, to, timeline;
        u32 order = 0, row = 0, pattern = 0xFFFFFFFFu;
        double seconds = 600;
        for (int i = 0; i < argc; i++)
        {
            const std::string a = argv[i];
            if (a == "--from" && i + 1 < argc)
            {
                if (sscanf(argv[++i], "%u,%u", &order, &row) < 1)
                {
                    return wrong("--from wants an order, and a row if you like: 3 or 3,16");
                }
            }
            else if (a == "--pattern" && i + 1 < argc)
            {
                pattern = static_cast<u32>(strtoul(argv[++i], nullptr, 10));
            }
            else if (a == "--seconds" && i + 1 < argc)
            {
                seconds = atof(argv[++i]);
                if (seconds <= 0 || seconds > 600)
                {
                    return wrong("--seconds wants more than 0 and at most 600");
                }
            }
            else if (a == "--timeline" && i + 1 < argc)
            {
                timeline = argv[++i];
            }
            else if (a.size() > 1 && a[0] == '-')
            {
                return wrong(a + " isn't an option");
            }
            else if (from.empty())
            {
                from = a;
            }
            else if (to.empty())
            {
                to = a;
            }
            else
            {
                return wrong("\"" + a + "\" is one too many");
            }
        }
        if (from.empty() || to.empty())
        {
            return wrong("say the song, and the WAV to write");
        }
        std::vector<u8> file;
        if (!readFile(from, file))
        {
            fprintf(stderr, "can't read %s\n", from.c_str());
            return 1;
        }
        // A pattern alone: from where the song first plays it, at the speed it has there, until it is over; or, if
        // the song never plays it, on its own.
        bool alone = false;
        if (pattern != 0xFFFFFFFFu)
        {
            const bool xm = isXm(file);
            const u32 orders = xm ? static_cast<u32>(file[64] | file[65] << 8) : (file.size() > 950 ? file[950] : 0);
            const size_t at = xm ? 80 : 952;
            bool found = false;
            for (u32 o = 0; o < orders && at + o < file.size() && !found; o++)
            {
                if (file[at + o] == pattern)
                {
                    order = o;
                    row = 0;
                    found = true;
                }
            }
            if (!found)
            {
                if (!onlyPattern(file, pattern))
                {
                    return wrong("there is no pattern " + std::to_string(pattern));
                }
                pattern = 0xFFFFFFFFu;
            }
            alone = found;
        }
        nx::TrackerSong* song = nx::openTracker(file.data(), file.size());
        if (song == nullptr)
        {
            fprintf(stderr, "%s isn't a MOD or XM that can be read\n", from.c_str());
            return 1;
        }
        if (order || row || alone)
        {
            nx::seekTracker(*song, order, row);
        }
        // A sixtieth of a second at a time, the row noted each time it changes.
        std::vector<i16> stereo;
        std::string rows;
        const u32 step = nx::kMixRate / 60, most = static_cast<u32>(seconds * nx::kMixRate);
        i16 chunk[nx::kMixRate / 60 * 2];
        u32 lastOrder = 0xFFFFFFFFu, lastRow = 0xFFFFFFFFu, done = 0;
        while (done < most)
        {
            u32 o = 0, r = 0;
            nx::trackerPosition(*song, o, r);
            if (alone && o != order)
            {
                break;   // the pattern is over
            }
            const u32 got = nx::playTracker(*song, chunk, step < most - done ? step : most - done);
            // Where it was as this part began: what is heard first in it.
            if (o != lastOrder || r != lastRow)
            {
                char line[96];
                snprintf(line, sizeof(line), "{\"t\":%.4f,\"order\":%u,\"row\":%u}\n", static_cast<double>(done) / nx::kMixRate, o, r);
                rows += line;
                lastOrder = o;
                lastRow = r;
            }
            stereo.insert(stereo.end(), chunk, chunk + got * 2);
            done += got;
            if (got < step)
            {
                break;
            }
        }
        nx::closeTracker(song);
        // Ogg Vorbis, if that is what it is to be called; a WAV otherwise.
        std::string ending = to.size() >= 4 ? to.substr(to.size() - 4) : "";
        for (char& ch : ending)
        {
            ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        }
        if (ending == ".ogg")
        {
            size_t size = 0;
            unsigned char* ogg = cook_ogg(stereo.data(), stereo.size() / 2, 2, nx::kMixRate, 0.5f, &size);
            std::ofstream out(std::filesystem::path(std::u8string(to.begin(), to.end())), std::ios::binary);
            const bool written = ogg && out.write(reinterpret_cast<const char*>(ogg), static_cast<std::streamsize>(size)) && out.flush();
            cook_free(ogg);
            if (!written)
            {
                fprintf(stderr, "cannot write %s\n", to.c_str());
                return 1;
            }
        }
        else if (!writeWav(to, stereo))
        {
            fprintf(stderr, "cannot write %s\n", to.c_str());
            return 1;
        }
        if (!timeline.empty())
        {
            std::ofstream out(std::filesystem::path(std::u8string(timeline.begin(), timeline.end())), std::ios::binary);
            out.write(rows.data(), static_cast<std::streamsize>(rows.size()));
        }
        printf("%s: %.2f seconds\n", to.c_str(), static_cast<double>(done) / nx::kMixRate);
        return 0;
    }
}

int cookMusic(int argc, char** argv)
{
    if (argc == 0 || !strcmp(argv[0], "-h") || !strcmp(argv[0], "--help"))
    {
        fputs(kMusicHelp, argc == 0 ? stderr : stdout);
        return argc == 0 ? 2 : 0;
    }
    if (!strcmp(argv[0], "render"))
    {
        return render(argc - 1, argv + 1);
    }
    if (!strcmp(argv[0], "play") && argc == 1)
    {
        return musicPlay();
    }
    if (!strcmp(argv[0], "instruments") && argc == 1)
    {
        return musicInstruments();
    }
    if (!strcmp(argv[0], "import"))
    {
        // A SID tune, by its name's ending: its own import.
        for (int i = 1; i < argc; i++)
        {
            const size_t n = strlen(argv[i]);
            if (n > 4 && (!strcmp(argv[i] + n - 4, ".sid") || !strcmp(argv[i] + n - 4, ".SID")))
            {
                return musicImportSid(argc - 1, argv + 1);
            }
        }
        return musicImport(argc - 1, argv + 1);
    }
    if (!strcmp(argv[0], "export"))
    {
        return musicExport(argc - 1, argv + 1);
    }
    if (!strcmp(argv[0], "info") && argc == 2)
    {
        std::vector<u8> file;
        nx::TrackerSong* song = readFile(argv[1], file) ? nx::openTracker(file.data(), file.size()) : nullptr;
        if (song == nullptr)
        {
            fprintf(stderr, "%s isn't a MOD or XM that can be read\n", argv[1]);
            return 1;
        }
        printf("{\"name\":\"%s\",\"channels\":%u}\n", nx::trackerName(*song), nx::trackerChannels(*song));
        nx::closeTracker(song);
        return 0;
    }
    return wrong(std::string("\"") + argv[0] + "\" isn't something cook music does");
}
