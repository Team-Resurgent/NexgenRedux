// FastTracker 2's XM, as cook writes songs: what MIDI files and SID tunes are made into. An instrument one sample of 16
// bits, or several across the keyboard with a volume envelope (as a SoundFont's); the Amiga's table of pitches (as a
// MOD's, so that slides and vibratos go as they do in one), notes C-0 to B-7.
#pragma once

#include <string>
#include <vector>

namespace xm
{
    struct Cell
    {
        int note = 0;         // 1 to 96, C-0 to B-7 (49 is C-4, what a MOD calls C-2); 97 lets a note go; 0 none
        int instrument = 0;   // 1 to 128, 0 none
        int volume = 0;       // the volume column: 0x10 to 0x50 a loudness, others its effects; 0 none
        int effect = 0, param = 0;
    };

    struct Sample
    {
        std::string name;
        std::vector<short> data;
        size_t loopStart = 0, loopLength = 0;   // in samples; a length of 0, no loop
        int volume = 64;
        int finetune = 0;     // -128 to 127, an eighth of a semitone a 16
        int relative = 0;     // semitones: the note its C-4 is heard as, from C-4
        int pan = 128;
    };

    // An instrument: its samples, which plays each note (0 to 95, C-0 to B-7), its volume envelope (ticks and loudness,
    // 0 to 64, at most 12 points; none, no envelope), the point it holds at while the key is (-1 none), and how fast it
    // fades after the key is let go (0 not at all, 65536 at once over the tick).
    struct Instrument
    {
        std::string name;
        std::vector<Sample> samples;
        unsigned char map[96] = {};
        std::vector<std::pair<int, int>> volume;
        int sustain = -1;
        int fadeout = 0;

        Instrument() = default;
        Instrument(const Sample& one) : name(one.name), samples{ one } {}   // one sample, every note
    };

    struct Song
    {
        std::string name;
        int channels = 4;
        int speed = 6, tempo = 125;
        int restart = 0;
        std::vector<int> orders;
        std::vector<std::vector<Cell>> patterns;   // each rows * channels, row by row
        std::vector<int> rows;                     // each pattern's, 1 to 256
        std::vector<Instrument> instruments;       // 128 at most
    };

    // The XM's bytes.
    std::string write(const Song& song);

    // An XM read back: any FastTracker 2 or OpenMPT made, 8 or 16 bits, its samples' ping-pong loops played out forwards.
    // Its pans, effects and pan envelopes are kept only as the cells have them. False, with why, if it can't be.
    bool read(const std::string& bytes, Song& song, std::string& why);

    // The note an Amiga period is nearest, 1 to 96 (428 is C-4, 49); 0 for none.
    int noteOfPeriod(int period);

    // A MOD's sample's finetune (0 to 15, 8 and up below) as an XM's.
    inline int finetuneOfMod(int nibble) { return ((nibble & 15) < 8 ? (nibble & 15) : (nibble & 15) - 16) * 16; }
}
