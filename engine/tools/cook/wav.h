#pragma once

// The 44 bytes before a 16-bit PCM WAV's samples, little endian: every sound cook makes is written as one, by
// cook.cpp, music.cpp, remake.cpp and sound.cpp. WAVs are read by the engine's own reader (audio/decoder.h), but for
// remake.cpp's, which keeps 24-bit and float samples whole and takes rates the engine wouldn't play.
#include <stddef.h>
#include <string>

inline std::string wavHeader(unsigned channels, unsigned rate, size_t frames)
{
    std::string b;
    const auto put = [&](unsigned v, int bytes) {
        for (int k = 0; k < bytes; k++)
        {
            b += static_cast<char>((v >> (8 * k)) & 0xff);
        }
    };
    const unsigned data = static_cast<unsigned>(frames * channels * 2);
    b += "RIFF";
    put(36 + data, 4);
    b += "WAVEfmt ";
    put(16, 4);
    put(1, 2);   // PCM
    put(channels, 2);
    put(rate, 4);
    put(rate * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    b += "data";
    put(data, 4);
    return b;
}
