#pragma once

#include "audio/audio.h"

namespace nx
{
    // Decodes a compressed sound bit by bit. Opening may allocate; decoding doesn't.
    struct SoundDecoder;

    SoundDecoder* openDecoder(const SoundData& sound);
    void closeDecoder(SoundDecoder* decoder);
    // Interleaved samples, in the sound's own channels. Returns the frames written; 0 at the end.
    u32 decode(SoundDecoder& decoder, i16* samples, u32 frames);
    bool rewindDecoder(SoundDecoder& decoder);
    // To a frame: false where it can't (a stream, or a tracker's song but to its start).
    bool seekDecoder(SoundDecoder& decoder, u32 frame);

    // All of a sound as samples, for tools. Free with memFree. nullptr (and frames 0) if it would be more than most
    // frames: decoding stops as soon as it passes them, or doesn't begin when the sound says how long it is.
    i16* decodeAll(const SoundData& sound, u32& frames, u32 most = 0xFFFFFFFFu);
}
