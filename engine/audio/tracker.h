#pragma once

// Tracker music: MOD (ProTracker and the like, 4 to 32 channels) and XM (FastTracker 2), played as the trackers play
// them, into stereo at the mix rate. Small, for every platform; S3M and IT are not read.
#include "base/types.h"

namespace nx
{
    struct TrackerSong;

    // Whether these bytes are a song this reads.
    bool isTracker(const u8* file, size_t size);

    // Reads a song and makes it ready to play from its start. nullptr if it can't be read. Allocates; playing doesn't.
    TrackerSong* openTracker(const u8* file, size_t size);
    void closeTracker(TrackerSong* song);

    // Stereo frames at kMixRate, interleaved. Fewer than asked for once the song has ended: where it would go back to
    // a part it has played already, or past its last.
    u32 playTracker(TrackerSong& song, i16* stereo, u32 frames);
    void rewindTracker(TrackerSong& song);

    // How many channels it has, and its name, for those who ask.
    u32 trackerChannels(const TrackerSong& song);
    const char* trackerName(const TrackerSong& song);
}
