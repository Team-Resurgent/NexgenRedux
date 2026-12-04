#pragma once

#include "base/grow_array.h"
#include "base/types.h"

#include <string>

namespace nx
{
    // What was done to the land by hand, as a Space keeps it: by region of 32 squares, whether the land there is now or
    // not, how much each corner was raised, what it was painted, and which squares are open. The brushes, and moving
    // the land to match, are the Space's (sculpt.cpp).
    class LandEdits
    {
    public:
        static constexpr u32 kMost = 1024;   // regions

        struct Edit
        {
            int x, z;
            float raised[32 * 32];
            u8 paint[32 * 32 * 4];
            u8 holes[32 * 32];
        };

        // A region's, made if asked and there is room; or null.
        Edit* at(int rx, int rz, bool make);
        const Edit* at(int rx, int rz) const { return const_cast<LandEdits*>(this)->at(rx, rz, false); }
        // All given back.
        void clear();
        const GrowArray<Edit*>& all() const { return m_edits; }

        // Corners and squares are numbered from the middle; each region has the 32 from its least one.
        float sculpted(int x, int z) const;
        // Null where it isn't painted.
        const u8* painted(int x, int z) const;
        bool hole(int x, int z) const
        {
            const Edit* e = at(x >> 5, z >> 5);
            return e && e->holes[(z & 31) * 32 + (x & 31)];
        }
        // Whether any square was ever opened since they were cleared: if not, there are none to look for.
        bool anyHoles() const { return m_anyHoles; }
        void opened(bool open) { m_anyHoles = m_anyHoles || open; }

        // All of it as text, to keep, by region. Empty if there is none.
        std::string text() const;

    private:
        GrowArray<Edit*> m_edits;
        Edit* m_lastEdit = nullptr;
        bool m_anyHoles = false;
    };
}
