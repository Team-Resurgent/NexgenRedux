#pragma once

#include "base/grow_array.h"
#include "base/math.h"

namespace nx
{
    // Where things can walk, as squares over a part of the world, and the shortest way between two places. Each square
    // has the height of what is under it; a step between two squares is allowed if it is no higher than a climb. What
    // is under each square, and whether it can be walked on, the Space finds out and sets.
    class NavGrid
    {
    public:
        // Squares over size metres round middle, each cell across: none walkable until set. False if there is no room.
        bool begin(const Vec3& middle, float size, float cell, float climb);
        // Then each square, by its place in rows of side.
        void set(u32 square, float height, bool walk) { m_height[square] = height; m_flags[square] = walk ? kWalk : 0; }
        // And last: squares beside where it can't go cost more, so that ways keep off walls.
        void finish();
        void clear();

        bool has() const { return m_side != 0; }
        u32 side() const { return m_side; }
        float cellSize() const { return m_cell; }
        // The middle of a square, at the height it was made round.
        Vec3 middleOf(u32 x, u32 z) const { return { m_low.x + (static_cast<float>(x) + 0.5f) * m_cell, m_low.y, m_low.z + (static_cast<float>(z) + 0.5f) * m_cell }; }
        bool walkableAt(u32 square) const { return (m_flags[square] & kWalk) != 0; }
        float height(u32 square) const { return m_height[square]; }
        // Changes each time it is made again or cleared.
        u32 version() const { return m_version; }

        bool walkable(const Vec3& at) const;
        bool nearestWalkable(const Vec3& at, Vec3& out) const;
        // As near as it can get, if the end can't be reached: then false.
        bool findPath(const Vec3& from, const Vec3& to, GrowArray<Vec3>& out);

    private:
        static constexpr u8 kWalk = 1, kEdge = 2;

        bool step(u32 a, u32 b) const;
        bool cellOf(const Vec3& at, u32& cell) const;
        bool nearest(const Vec3& at, u32& cell) const;
        Vec3 place(u32 cell) const;
        bool straight(u32 from, u32 to) const;

        u32 m_side = 0, m_visit = 0, m_version = 0;
        float m_cell = 1, m_climb = 0.6f;
        Vec3 m_low;
        GrowArray<float> m_height, m_cost;
        GrowArray<u8> m_flags;
        GrowArray<u32> m_from, m_seen;
    };
}
