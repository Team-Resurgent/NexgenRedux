// cook music play: a song held playing on this computer's sound, for an editor, which tells it what to do a line at a
// time, and is told where it is. Changes to the song are taken in as it plays, its notes carrying on.
//
//   open FILE        the song, ready, not playing
//   update FILE      the song changed: taken in as it plays (or, if it has other channels, opened again where it was)
//   play ORDER ROW   from there
//   stop
//   loop off | song | pattern | once     once: the pattern, ending as it would go on to another
//   mute CHANNEL 0|1 from 0
//   note CHANNEL INSTRUMENT NOTE         a note played now, as typed (1 C-0, 49 C-4; 0 lets it go), playing or not
//   time SPEED TEMPO                     its speed and tempo now, as it plays (0 leaves one as it is)
//   quit             or the end of what is read
//
// It says "at ORDER ROW" as each row is heard, "ended" if the song ends by itself, "error WHY" if something can't be.
#include "audio/audio.h"
#include "audio/tracker.h"
#include "base/thread.h"

#include <stdio.h>
#include <string.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

extern "C"
{
    int nx_device_start(void (*mix)(short* stereo, unsigned int frames, void* user), void* user, unsigned int rate, int steady);
    void nx_device_stop(void);
}

namespace
{
    struct Live
    {
        nx::Mutex lock;   // the song, as the sound's own thread mixes it
        nx::TrackerSong* song = nullptr;
        bool playing = false;
        nx::TrackerLoop loop = nx::TrackerLoop::Off;
        nx::u32 muted = 0;
        std::atomic<bool> ended{ false };
        nx::Mutex out;   // what it says, a line at a time
    };

    void say(Live& live, const char* text)
    {
        nx::Lock hold(live.out);
        fputs(text, stdout);
        fputc('\n', stdout);
        fflush(stdout);
    }

    void mix(short* stereo, unsigned int frames, void* user)
    {
        Live& live = *static_cast<Live*>(user);
        unsigned int got = 0;
        {
            nx::Lock hold(live.lock);
            if (live.song && live.playing)
            {
                got = nx::playTracker(*live.song, stereo, frames);
                if (got < frames)
                {
                    live.playing = false;
                    live.ended = true;
                }
            }
            else if (live.song)
            {
                nx::mixTrackerNotes(*live.song, stereo, frames);   // notes played by themselves, if any are
                got = frames;
            }
        }
        memset(stereo + got * 2, 0, (frames - got) * 4);
    }

    nx::TrackerSong* read(const std::string& path, std::vector<nx::u8>& file)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
        if (!in)
        {
            return nullptr;
        }
        file.resize(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        if (!file.empty() && !in.read(reinterpret_cast<char*>(file.data()), static_cast<std::streamsize>(file.size())))
        {
            return nullptr;
        }
        return nx::openTracker(file.data(), file.size());
    }

    // What it has been told to be, given to a song newly opened.
    void keep(Live& live, nx::TrackerSong& song)
    {
        nx::loopTracker(song, live.loop);
        for (nx::u32 c = 0; c < 32; c++)
        {
            nx::muteTracker(song, c, live.muted >> c & 1);
        }
    }

    void obey(Live& live, const std::string& line, bool& quit)
    {
        char word[16] = {};
        int used = 0;
        if (sscanf(line.c_str(), "%15s %n", word, &used) < 1)
        {
            return;
        }
        const std::string rest = line.substr(static_cast<size_t>(used));
        const std::string what = word;
        if (what == "quit")
        {
            quit = true;
        }
        else if (what == "open" || what == "update")
        {
            std::vector<nx::u8> file;
            nx::TrackerSong* fresh = read(rest, file);
            if (fresh == nullptr)
            {
                say(live, ("error can't read " + rest).c_str());
                return;
            }
            keep(live, *fresh);
            nx::Lock hold(live.lock);
            if (what == "update" && live.song && nx::updateTracker(*live.song, *fresh))
            {
                nx::closeTracker(fresh);   // what was
                return;
            }
            // Opened, or opened again where the other was.
            nx::u32 order = 0, row = 0;
            if (what == "update" && live.song)
            {
                nx::trackerPosition(*live.song, order, row);
                nx::seekTracker(*fresh, order, row);
            }
            else
            {
                live.playing = false;
            }
            nx::closeTracker(live.song);
            live.song = fresh;
        }
        else if (what == "play")
        {
            unsigned order = 0, row = 0;
            sscanf(rest.c_str(), "%u %u", &order, &row);
            nx::Lock hold(live.lock);
            if (live.song)
            {
                nx::seekTracker(*live.song, order, row);
                live.ended = false;
                live.playing = true;
            }
        }
        else if (what == "stop")
        {
            nx::Lock hold(live.lock);
            live.playing = false;
            if (live.song)
            {
                nx::quietTracker(*live.song);
            }
        }
        else if (what == "time")
        {
            unsigned speed = 0, tempo = 0;
            if (sscanf(rest.c_str(), "%u %u", &speed, &tempo) == 2)
            {
                nx::Lock hold(live.lock);
                if (live.song)
                {
                    nx::timeTracker(*live.song, speed, tempo);
                }
            }
        }
        else if (what == "note")
        {
            unsigned channel = 0, instrument = 0, note = 0;
            if (sscanf(rest.c_str(), "%u %u %u", &channel, &instrument, &note) == 3)
            {
                nx::Lock hold(live.lock);
                if (live.song)
                {
                    nx::playTrackerNote(*live.song, channel, instrument, note);
                }
            }
        }
        else if (what == "loop")
        {
            live.loop = rest == "song" ? nx::TrackerLoop::Song : rest == "pattern" ? nx::TrackerLoop::Pattern
                      : rest == "once" ? nx::TrackerLoop::PatternOnce : nx::TrackerLoop::Off;
            nx::Lock hold(live.lock);
            if (live.song)
            {
                nx::loopTracker(*live.song, live.loop);
            }
        }
        else if (what == "mute")
        {
            unsigned channel = 0, on = 0;
            if (sscanf(rest.c_str(), "%u %u", &channel, &on) == 2 && channel < 32)
            {
                live.muted = on ? live.muted | 1u << channel : live.muted & ~(1u << channel);
                nx::Lock hold(live.lock);
                if (live.song)
                {
                    nx::muteTracker(*live.song, channel, on != 0);
                }
            }
        }
        else
        {
            say(live, ("error \"" + what + "\" isn't something it does").c_str());
        }
    }
}

namespace
{
    Live live;   // the sound's thread, and the one reading, have it until they are done
}

int musicPlay()
{
    // Held well ahead: Nexgen Cook drawing the song as it plays, and whatever else the computer is doing, keep it
    // busy, and a sound late is a gap heard.
    if (!nx_device_start(mix, &live, nx::kMixRate, 1))
    {
        say(live, "error there is no sound to play on");
        return 1;
    }
    say(live, "ready");
    // What it is told, as it comes; and, meanwhile, where it is.
    static std::atomic<bool> done{ false };
    nx::ThreadHandle reading = nx::startThread([](void*)
    {
        char buffer[4096];
        bool quit = false;
        while (!quit && fgets(buffer, sizeof(buffer), stdin))
        {
            std::string line = buffer;
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            {
                line.pop_back();
            }
            obey(live, line, quit);
        }
        done = true;
    }, nullptr, nx::ThreadPriority::Normal);
    nx::u32 lastOrder = 0xFFFFFFFFu, lastRow = 0xFFFFFFFFu;
    while (!done)
    {
        nx::sleepMilliseconds(5);
        nx::u32 order = 0, row = 0;
        bool playing = false;
        {
            nx::Lock hold(live.lock);
            playing = live.song && live.playing;
            if (playing)
            {
                nx::trackerPosition(*live.song, order, row);
            }
        }
        if (live.ended.exchange(false))
        {
            say(live, "ended");
            lastOrder = lastRow = 0xFFFFFFFFu;
        }
        if (playing && (order != lastOrder || row != lastRow))
        {
            char line[48];
            snprintf(line, sizeof(line), "at %u %u", order, row);
            say(live, line);
            lastOrder = order;
            lastRow = row;
        }
        if (!playing)
        {
            lastOrder = lastRow = 0xFFFFFFFFu;
        }
    }
    nx::joinThread(reading);
    nx_device_stop();
    nx::closeTracker(live.song);
    live.song = nullptr;
    return 0;
}
