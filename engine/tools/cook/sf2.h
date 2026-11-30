// SoundFont 2 (.sf2), read by cook: its samples, instruments and presets, and a preset made into an XM instrument, its
// samples across the keyboard, each tuned to play its keys, and its volume envelope. A MIDI file's instruments, as
// recorded ones.
#pragma once

#include <string>
#include <vector>

#include "xm.h"

namespace sf2
{
    // A zone, as a key and its loudness find it: what plays, and how.
    struct Zone
    {
        int keyLow = 0, keyHigh = 127, velocityLow = 0, velocityHigh = 127;
        int sample = -1;
        int rootKey = -1;                  // -1: the sample's own
        int coarse = 0, fine = 0;          // semitones; cents
        int modes = 0;                     // 1 or 3: looped
        int start = 0, end = 0, loopStart = 0, loopEnd = 0;   // offsets, in samples
        int attack = -12000, hold = -12000, decay = -12000, release = -12000;   // timecents
        int sustain = 0;                   // centibels down
        int attenuation = 0;               // centibels
        int pan = 0;                       // -500 left to 500 right
    };

    struct SampleHeader
    {
        std::string name;
        unsigned start = 0, end = 0, loopStart = 0, loopEnd = 0, rate = 44100;
        int originalPitch = 60, correction = 0;
    };

    struct Preset
    {
        std::string name;
        int bank = 0, program = 0;
        std::vector<Zone> zones;   // each the instrument's zone, within the preset's
    };

    struct Font
    {
        std::vector<short> data;
        std::vector<SampleHeader> samples;
        std::vector<Preset> presets;
    };

    // Read; false, with why, if it can't be.
    bool read(const std::string& path, Font& font, std::string& why);

    // A preset by its bank and program; the nearest there is (the same program in bank 0, then any) if it hasn't one.
    const Preset* find(const Font& font, int bank, int program);

    // A preset as an XM instrument: every key from C-0 to B-7 (MIDI's 12 to 107) played by its zone (at a loudness of
    // 100), 16 samples at most, its envelope in ticks of tickMs. Played at XM's note for a key (C-4 MIDI's 60).
    bool instrument(const Font& font, const Preset& preset, double tickMs, xm::Instrument& out);

    // One key of a preset (a drum kit's), as an XM instrument of one sample: played at XM's C-4, it sounds as the key.
    bool key(const Font& font, const Preset& preset, int key, double tickMs, xm::Instrument& out);

    // XM instruments as a SoundFont's bytes: each preset i of bank 0 (MIDI's program i), its samples across the keys as
    // the XM's map has them, tuned so that MIDI's 60 plays as the XM's C-4, its volume envelope as near as a SoundFont's
    // comes (up to its loudest point, down to where it holds, let go over its fadeout), with ticks tickSeconds long.
    std::string write(const std::string& name, const std::vector<xm::Instrument>& instruments, double tickSeconds);
}
