#include "audio/decoder.h"
#include "audio/third_party.h"
#include "audio/tracker.h"
#include "base/log.h"
#include "base/memory.h"
#include "formats/adpcm.h"

#include <string.h>

extern "C" void* nxAudioRealloc(void* old, size_t size)
{
    // Each block remembers its size, because the libraries don't say.
    size_t* block = old ? reinterpret_cast<size_t*>(static_cast<char*>(old) - 16) : nullptr;
    if (size == 0)
    {
        nx::memFree(block);
        return nullptr;
    }
    size_t* fresh = static_cast<size_t*>(nx::memAlloc(size + 16, nx::MemTag::Audio));
    if (fresh == nullptr)
    {
        return nullptr;
    }
    *fresh = size;
    if (block)
    {
        memcpy(reinterpret_cast<char*>(fresh) + 16, old, *block < size ? *block : size);
        nx::memFree(block);
    }
    return reinterpret_cast<char*>(fresh) + 16;
}

namespace nx
{
    namespace
    {
        constexpr u32 kMaxRate = 192000;

        bool sane(u32 channels, u32 rate)
        {
            return (channels == 1 || channels == 2) && rate >= 4000 && rate <= kMaxRate;
        }

        SoundData* keep(SoundKind kind, u32 channels, u32 rate, u32 frames, const u8* data, size_t size)
        {
            SoundData* sound = create<SoundData>(MemTag::Audio);
            u8* copy = sound ? static_cast<u8*>(memAlloc(size, MemTag::Audio)) : nullptr;
            if (copy == nullptr)
            {
                destroy(sound);
                return nullptr;
            }
            memcpy(copy, data, size);
            *sound = { kind, channels, rate, frames, copy, size };
            return sound;
        }
    }

    struct SoundDecoder
    {
        const SoundData* sound = nullptr;
        NxOgg* ogg = nullptr;
        TrackerSong* song = nullptr;
        // ADPCM
        u32 frame = 0;
        u32 block = 0xFFFFFFFF;
        i16 samples[kAdpcmFrames * 2];
    };

    SoundData* loadSound(const u8* file, size_t size)
    {
        if (size < 16 || size > 0x7FFFFFFF)
        {
            return nullptr;
        }
        if (readU32(file) == kAdpcmMagic)
        {
            const u32 rate = readU32(file + 4);
            const u32 frames = readU32(file + 8);
            const u32 channels = file[12];
            if (!sane(channels, rate) || frames == 0)
            {
                return nullptr;
            }
            const u64 blocks = (static_cast<u64>(frames) + kAdpcmFrames - 1) / kAdpcmFrames;
            if (blocks * adpcmBlockBytes(channels) > size - kAdpcmHeader)
            {
                return nullptr;
            }
            return keep(SoundKind::Adpcm, channels, rate, frames, file + kAdpcmHeader, static_cast<size_t>(blocks) * adpcmBlockBytes(channels));
        }
        if (memcmp(file, "OggS", 4) == 0)
        {
            unsigned int channels = 0, rate = 0, frames = 0;
            NxOgg* ogg = nx_ogg_open(file, static_cast<int>(size), &channels, &rate, &frames);
            if (ogg == nullptr)
            {
                return nullptr;
            }
            nx_ogg_close(ogg);
            return sane(channels, rate) ? keep(SoundKind::Ogg, channels, rate, frames, file, size) : nullptr;
        }
        if (isTracker(file, size))
        {
            // Read once to know it can be; each voice plays its own.
            TrackerSong* song = openTracker(file, size);
            if (song == nullptr)
            {
                return nullptr;
            }
            closeTracker(song);
            return keep(SoundKind::Tracker, 2, kMixRate, 0, file, size);
        }
        if (memcmp(file, "RIFF", 4) == 0)
        {
            unsigned int channels = 0, rate = 0, frames = 0;
            short* samples = nx_wav_load(file, size, &channels, &rate, &frames);
            SoundData* sound = samples && sane(channels, rate) && frames ? keep(SoundKind::Pcm, channels, rate, frames, reinterpret_cast<const u8*>(samples), static_cast<size_t>(frames) * channels * 2) : nullptr;
            nx_wav_free(samples);
            return sound;
        }
        return nullptr;
    }

    void freeSound(SoundData* sound)
    {
        if (sound)
        {
            memFree(sound->data);
            destroy(sound);
        }
    }

    u32 SoundStream::write(const i16* frames, u32 count)
    {
        const u32 space = room();
        count = count < space ? count : space;
        const u32 at = written.load(std::memory_order_relaxed);
        for (u32 i = 0; i < count; i++)
        {
            memcpy(samples + static_cast<size_t>((at + i) % capacity) * channels, frames + static_cast<size_t>(i) * channels, channels * sizeof(i16));
        }
        written.store(at + count, std::memory_order_release);
        return count;
    }

    SoundDecoder* openDecoder(const SoundData& sound)
    {
        SoundDecoder* d = create<SoundDecoder>(MemTag::Audio);
        if (d == nullptr)
        {
            return nullptr;
        }
        d->sound = &sound;
        unsigned int channels, rate, frames;
        if (sound.kind == SoundKind::Ogg)
        {
            d->ogg = nx_ogg_open(sound.data, static_cast<int>(sound.bytes), &channels, &rate, &frames);
        }
        if (sound.kind == SoundKind::Tracker)
        {
            d->song = openTracker(sound.data, sound.bytes);
        }
        if ((sound.kind == SoundKind::Ogg && d->ogg == nullptr) || (sound.kind == SoundKind::Tracker && d->song == nullptr))
        {
            destroy(d);
            return nullptr;
        }
        return d;
    }

    void closeDecoder(SoundDecoder* d)
    {
        if (d)
        {
            nx_ogg_close(d->ogg);
            closeTracker(d->song);
            destroy(d);
        }
    }

    u32 decode(SoundDecoder& d, i16* samples, u32 frames)
    {
        const SoundData& sound = *d.sound;
        switch (sound.kind)
        {
        case SoundKind::Ogg:
        {
            u32 got = 0;
            while (got < frames)
            {
                const int n = nx_ogg_read(d.ogg, sound.channels, samples + static_cast<size_t>(got) * sound.channels, frames - got);
                if (n <= 0)
                {
                    break;
                }
                got += static_cast<u32>(n);
            }
            return got;
        }
        case SoundKind::Tracker:
            return playTracker(*d.song, samples, frames);
        case SoundKind::Adpcm:
        {
            u32 got = 0;
            while (got < frames && d.frame < sound.frames)
            {
                const u32 block = d.frame / kAdpcmFrames;
                const u32 inside = d.frame % kAdpcmFrames;
                if (block != d.block)
                {
                    adpcmDecodeBlock(sound.data + block * adpcmBlockBytes(sound.channels), sound.channels, d.samples);
                    d.block = block;
                }
                u32 count = kAdpcmFrames - inside;
                count = count < frames - got ? count : frames - got;
                count = count < sound.frames - d.frame ? count : sound.frames - d.frame;
                memcpy(samples + static_cast<size_t>(got) * sound.channels, d.samples + static_cast<size_t>(inside) * sound.channels, static_cast<size_t>(count) * sound.channels * sizeof(i16));
                got += count;
                d.frame += count;
            }
            return got;
        }
        case SoundKind::Stream:
        {
            SoundStream& s = *reinterpret_cast<SoundStream*>(sound.data);
            u32 at = s.read.load(std::memory_order_relaxed);
            const u32 skip = s.skip.load(std::memory_order_acquire);
            if (static_cast<i32>(skip - at) > 0)
            {
                at = skip;
            }
            const u32 have = s.written.load(std::memory_order_acquire) - at;
            const u32 count = have < frames ? have : frames;
            for (u32 i = 0; i < count; i++)
            {
                memcpy(samples + static_cast<size_t>(i) * sound.channels, s.samples + static_cast<size_t>((at + i) % s.capacity) * s.channels, sound.channels * sizeof(i16));
            }
            s.read.store(at + count, std::memory_order_release);
            if (count < frames && !(count == 0 && s.over.load(std::memory_order_acquire)))
            {
                // Waiting for more: silence, so it goes on.
                memset(samples + static_cast<size_t>(count) * sound.channels, 0, static_cast<size_t>(frames - count) * sound.channels * sizeof(i16));
                return frames;
            }
            return count;
        }
        case SoundKind::Pcm:
        {
            const u32 left = sound.frames - d.frame;
            const u32 count = left < frames ? left : frames;
            memcpy(samples, reinterpret_cast<const i16*>(sound.data) + static_cast<size_t>(d.frame) * sound.channels, static_cast<size_t>(count) * sound.channels * sizeof(i16));
            d.frame += count;
            return count;
        }
        }
        return 0;
    }

    bool rewindDecoder(SoundDecoder& d)
    {
        if (d.sound->kind == SoundKind::Stream)
        {
            return false;
        }
        d.frame = 0;
        d.block = 0xFFFFFFFF;
        if (d.ogg)
        {
            nx_ogg_rewind(d.ogg);
        }
        if (d.song)
        {
            rewindTracker(*d.song);
        }
        return true;
    }

    bool seekDecoder(SoundDecoder& d, u32 frame)
    {
        if (frame == 0)
        {
            return rewindDecoder(d);
        }
        switch (d.sound->kind)
        {
        case SoundKind::Pcm:
        case SoundKind::Adpcm:
            d.frame = frame < d.sound->frames ? frame : d.sound->frames;
            return true;
        case SoundKind::Ogg:
            return d.ogg && nx_ogg_seek(d.ogg, frame) != 0;
        default:
            return false;
        }
    }

    i16* decodeAll(const SoundData& sound, u32& frames, u32 most)
    {
        frames = 0;
        // A sound that says how long it is, and is longer than most, isn't decoded at all; one that doesn't say is
        // given up as soon as it passes most, so a long one never takes more than most's worth of memory.
        if (sound.frames > most)
        {
            return nullptr;
        }
        SoundDecoder* d = openDecoder(sound);
        if (d == nullptr)
        {
            return nullptr;
        }
        // The most frames, and one more piece to see past them (not wrapping round where a size_t is 32 bits).
        const size_t biggest = static_cast<size_t>(-1);
        const size_t enough = static_cast<size_t>(most) < biggest - 4096 ? static_cast<size_t>(most) + 4096 : biggest;
        size_t room = sound.frames ? static_cast<size_t>(sound.frames) + 4096 : sound.rate;
        room = room < enough ? room : enough;
        i16* samples = static_cast<i16*>(memAlloc(room * sound.channels * sizeof(i16), MemTag::Audio));
        while (samples)
        {
            if (static_cast<size_t>(frames) + 4096 > room)
            {
                const size_t more = room * 2 < enough ? room * 2 : enough;
                i16* bigger = static_cast<i16*>(memAlloc(more * sound.channels * sizeof(i16), MemTag::Audio));
                if (bigger)
                {
                    memcpy(bigger, samples, static_cast<size_t>(frames) * sound.channels * sizeof(i16));
                }
                memFree(samples);
                samples = bigger;
                room = more;
                continue;
            }
            const u32 got = decode(*d, samples + static_cast<size_t>(frames) * sound.channels, 4096);
            if (got == 0)
            {
                break;
            }
            frames += got;
            if (frames > most)
            {
                memFree(samples);
                samples = nullptr;
                frames = 0;
            }
        }
        closeDecoder(d);
        return samples;
    }
}
