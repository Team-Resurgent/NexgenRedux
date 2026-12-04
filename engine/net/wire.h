#pragma once

#include "base/endian.h"
#include "base/types.h"

// What rooms and the meeting place say to each other: every packet begins with these, then its kind.
namespace nx
{
    namespace wire
    {
        constexpr u32 kMagic = 0x3252584E;   // "NXR2"
        constexpr size_t kPacket = 1200;     // what a room sends at most; passed on, a little more
        constexpr size_t kRelayHeader = 9 + 6;
        // Everything sent to the meeting place carries, after its kind, the cookie the meeting place gave the sender's
        // address (0 before it has one). Only one who can hear at that address has it, so the meeting place answers
        // and passes things on only to addresses that are really there; to any other it sends a cookie, no larger than
        // what was sent to it.
        constexpr size_t kCookieBytes = 4;

        enum Kind : u8
        {
            // Between rooms.
            kFind = 1, kHere, kJoin, kWelcome, kFull, kData, kLeave,
            // To and from the meeting place.
            kList = 20,    // a host: here I am, and who is in it
            kUnlist,       // a host: gone
            kAsk,          // a finder: what rooms are there?
            kListed,       // the answer
            kMeet,         // a joiner: introduce me to this host; and, passed on, to the host: someone wants in
            kPunch,        // a host to a joiner, through its own router, so the joiner's packets are let in
            kRelay,        // to the meeting place: pass this on
            kRelayed,      // from it: this came from someone
            kCookie,       // from it: the cookie for the address this came to, to send with everything after
        };

        // Packets are little endian, as files are.
        inline void put16(u8* p, u16 v) { writeU16(p, v); }
        inline void put32(u8* p, u32 v) { writeU32(p, v); }
        inline u16 get16(const u8* p) { return readU16(p); }
        inline u32 get32(const u8* p) { return readU32(p); }
    }
}
