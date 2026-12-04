#pragma once

#include "base/endian.h"
#include "base/types.h"

// The cooked sound format, as the cook tool writes it and audio and assets read it. Below both, and apart from
// formats.h, so audio needs nothing of the GPU's.
namespace nx
{
    // "NXA1", rate (u32), frames (u32), channels (u8), three zeros, blocks. IMA ADPCM: each block has a
    // 4-byte start (sample, step index) per channel, then 4 bits a sample, channels one after the other.
    constexpr u32 kAdpcmMagic = 0x3141584E;
    constexpr size_t kAdpcmHeader = 16;
    constexpr u32 kAdpcmFrames = 505;                                          // in a block
    constexpr u32 kAdpcmChannelBytes = 4 + (kAdpcmFrames - 1) / 2;             // in a block, per channel

    inline size_t adpcmBlockBytes(u32 channels)
    {
        return static_cast<size_t>(kAdpcmChannelBytes) * channels;
    }

    // The header the engine's loadSound reads, into kAdpcmHeader bytes at out: written by the cook tool, the blocks after it.
    inline void writeAdpcmHeader(u8* out, u32 rate, u32 frames, u32 channels)
    {
        writeU32(out, kAdpcmMagic);
        writeU32(out + 4, rate);
        writeU32(out + 8, frames);
        writeU32(out + 12, static_cast<u8>(channels));   // and three zeros
    }

    // frames is how many of the block's 505 are real; the rest of the input is taken as silence.
    void adpcmEncodeBlock(const i16* samples, u32 frames, u32 channels, int* stepIndex, u8* out);
    // Writes interleaved samples for a whole block.
    void adpcmDecodeBlock(const u8* block, u32 channels, i16* samples);
}
