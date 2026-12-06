#include "scene/nav_grid.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace nx
{
    namespace
    {
        constexpr u32 kMostSide = 256;
        constexpr u32 kMostFloors = 8;

        struct Open
        {
            float f;
            u32 cell;
        };
    }

    void NavGrid::clear()
    {
        m_version++;
        m_side = 0;
        m_height.clear();
        m_flags.clear();
        m_cost.clear();
        m_from.clear();
        m_seen.clear();
    }

    bool NavGrid::begin(const Vec3& middle, float size, float cell, float climb, u32 floors)
    {
        clear();
        cell = cell < 0.25f ? 0.25f : cell;
        u32 side = static_cast<u32>(ceilf(size / cell));
        side = side < 2 ? 2 : side > kMostSide ? kMostSide : side;
        floors = floors < 1 ? 1 : floors > kMostFloors ? kMostFloors : floors;
        const u32 count = side * side * floors;
        if (!m_height.reserve(count) || !m_flags.reserve(count) || !m_cost.reserve(count) || !m_from.reserve(count) || !m_seen.reserve(count))
        {
            clear();
            return false;
        }
        m_height.resize(count);
        m_flags.resize(count);
        m_cost.resize(count);
        m_from.resize(count);
        m_seen.resize(count);
        memset(m_seen.begin(), 0, count * sizeof(u32));
        memset(m_flags.begin(), 0, count);
        for (float& h : m_height)
        {
            h = -1e9f;
        }
        m_visit = 0;
        m_version++;
        m_side = side;
        m_floors = floors;
        m_cell = cell;
        m_climb = climb;
        m_low = { middle.x - static_cast<float>(side) * cell * 0.5f, middle.y, middle.z - static_cast<float>(side) * cell * 0.5f };
        return true;
    }

    void NavGrid::finish()
    {
        const u32 side = m_side;
        // Squares beside where it can't go cost more, so that ways keep off walls.
        for (u32 z = 0; z < side; z++)
        {
            for (u32 x = 0; x < side; x++)
            {
                for (u32 f = 0; f < m_floors; f++)
                {
                    const u32 i = (z * side + x) * m_floors + f;
                    if (!(m_flags[i] & kWalk))
                    {
                        continue;
                    }
                    static const int around[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
                    for (const auto& o : around)
                    {
                        const int nx = static_cast<int>(x) + o[0], nz = static_cast<int>(z) + o[1];
                        u32 next;
                        if (nx < 0 || nz < 0 || nx >= static_cast<int>(side) || nz >= static_cast<int>(side) || !stepInto(i, static_cast<u32>(nz) * side + static_cast<u32>(nx), next))
                        {
                            m_flags[i] |= kEdge;
                        }
                    }
                }
            }
        }
    }

    bool NavGrid::step(u32 a, u32 b) const
    {
        // A hair over, for heights a climb apart that rounding has put just past it.
        return (m_flags[a] & kWalk) && (m_flags[b] & kWalk) && fabsf(m_height[a] - m_height[b]) <= m_climb + 1e-3f;
    }

    bool NavGrid::stepInto(u32 from, u32 square, u32& node) const
    {
        float best = 1e30f;
        for (u32 f = 0; f < m_floors; f++)
        {
            const u32 n = square * m_floors + f;
            const float rise = fabsf(m_height[n] - m_height[from]);
            if (rise < best && step(from, n))
            {
                best = rise;
                node = n;
            }
        }
        return best < 1e30f;
    }

    // The node under a place: of its square, the floor nearest its height that can be walked on, or the top.
    bool NavGrid::cellOf(const Vec3& at, u32& cell) const
    {
        if (m_side == 0)
        {
            return false;
        }
        const int x = static_cast<int>(floorf((at.x - m_low.x) / m_cell)), z = static_cast<int>(floorf((at.z - m_low.z) / m_cell));
        if (x < 0 || z < 0 || x >= static_cast<int>(m_side) || z >= static_cast<int>(m_side))
        {
            return false;
        }
        const u32 square = static_cast<u32>(z) * m_side + static_cast<u32>(x);
        cell = square * m_floors;
        float best = 1e30f;
        for (u32 f = 0; f < m_floors; f++)
        {
            const u32 n = square * m_floors + f;
            const float off = fabsf(m_height[n] - at.y);
            if ((m_flags[n] & kWalk) && off < best)
            {
                best = off;
                cell = n;
            }
        }
        return true;
    }

    Vec3 NavGrid::place(u32 cell) const
    {
        const u32 square = cell / m_floors;
        const u32 x = square % m_side, z = square / m_side;
        return { m_low.x + (static_cast<float>(x) + 0.5f) * m_cell, m_height[cell], m_low.z + (static_cast<float>(z) + 0.5f) * m_cell };
    }

    bool NavGrid::walkable(const Vec3& at) const
    {
        u32 cell;
        return cellOf(at, cell) && (m_flags[cell] & kWalk) && fabsf(m_height[cell] - at.y) < 2.5f;
    }

    // The walkable square nearest a place, looking in rings round it; the one at its height if there are several.
    bool NavGrid::nearest(const Vec3& at, u32& cell) const
    {
        if (m_side == 0)
        {
            return false;
        }
        const int cx = static_cast<int>(floorf((at.x - m_low.x) / m_cell)), cz = static_cast<int>(floorf((at.z - m_low.z) / m_cell));
        float best = 1e30f;
        bool found = false;
        for (int ring = 0; ring <= 8 && !found; ring++)
        {
            for (int z = cz - ring; z <= cz + ring; z++)
            {
                for (int x = cx - ring; x <= cx + ring; x++)
                {
                    if ((abs(x - cx) != ring && abs(z - cz) != ring) || x < 0 || z < 0 || x >= static_cast<int>(m_side) || z >= static_cast<int>(m_side))
                    {
                        continue;
                    }
                    for (u32 f = 0; f < m_floors; f++)
                    {
                        const u32 i = (static_cast<u32>(z) * m_side + static_cast<u32>(x)) * m_floors + f;
                        if (!(m_flags[i] & kWalk))
                        {
                            continue;
                        }
                        const Vec3 d = place(i) - at;
                        const float far = d.x * d.x + d.z * d.z + d.y * d.y * 4;
                        if (far < best)
                        {
                            best = far;
                            cell = i;
                            found = true;
                        }
                    }
                }
            }
        }
        return found;
    }

    bool NavGrid::nearestWalkable(const Vec3& at, Vec3& out) const
    {
        u32 cell;
        if (!nearest(at, cell))
        {
            return false;
        }
        out = place(cell);
        return true;
    }

    // Whether one can go straight from one square to another, square by square along the line.
    bool NavGrid::straight(u32 from, u32 to) const
    {
        int x = static_cast<int>(from / m_floors % m_side), z = static_cast<int>(from / m_floors / m_side);
        const int x1 = static_cast<int>(to / m_floors % m_side), z1 = static_cast<int>(to / m_floors / m_side);
        const int sx = x1 > x ? 1 : -1, sz = z1 > z ? 1 : -1;
        const float dx = fabsf(static_cast<float>(x1 - x)), dz = fabsf(static_cast<float>(z1 - z));
        // From the middle of one square to the middle of the other, through each square the line crosses.
        float nextX = dx > 0 ? 0.5f / dx : 1e30f, nextZ = dz > 0 ? 0.5f / dz : 1e30f;
        const float stepX = dx > 0 ? 1 / dx : 1e30f, stepZ = dz > 0 ? 1 / dz : 1e30f;
        u32 at = from;
        const auto go = [&](int nx, int nz) {
            u32 next;
            if (!stepInto(at, static_cast<u32>(nz) * m_side + static_cast<u32>(nx), next))
            {
                return false;
            }
            at = next;
            return true;
        };
        while (x != x1 || z != z1)
        {
            if (fabsf(nextX - nextZ) < 1e-5f)
            {
                // Through a corner: both squares beside it must be open.
                const u32 here = at;
                if (!go(x + sx, z))
                {
                    return false;
                }
                at = here;
                if (!go(x, z + sz))
                {
                    return false;
                }
                at = here;
                x += sx;
                z += sz;
                nextX += stepX;
                nextZ += stepZ;
                if (!go(x, z))
                {
                    return false;
                }
            }
            else if (nextX < nextZ)
            {
                x += sx;
                nextX += stepX;
                if (!go(x, z))
                {
                    return false;
                }
            }
            else
            {
                z += sz;
                nextZ += stepZ;
                if (!go(x, z))
                {
                    return false;
                }
            }
        }
        return at == to;
    }

    bool NavGrid::findPath(const Vec3& from, const Vec3& to, GrowArray<Vec3>& out)
    {
        out.clear();
        u32 start, goal;
        if (!nearest(from, start) || !nearest(to, goal))
        {
            return false;
        }
        const u32 side = m_side, floors = m_floors;
        // A* over the squares, eight ways round, with no cutting of corners. A number for this search marks the
        // squares it has seen, so nothing needs clearing.
        if (++m_visit == 0)
        {
            memset(m_seen.begin(), 0, m_seen.count() * sizeof(u32));
            m_visit = 1;
        }
        const u32 visit = m_visit;
        const u32 goalSquare = goal / floors;
        const auto guess = [&](u32 c) {
            const u32 square = c / floors;
            const float dx = fabsf(static_cast<float>(square % side) - static_cast<float>(goalSquare % side)), dz = fabsf(static_cast<float>(square / side) - static_cast<float>(goalSquare / side));
            return (dx + dz) + (1.4142f - 2) * fminf(dx, dz);
        };
        GrowArray<Open> heap;
        const auto push = [&](float f, u32 c) {
            if (!heap.push({ f, c }))
            {
                return;
            }
            u32 i = heap.count() - 1;
            while (i > 0 && heap[(i - 1) / 2].f > heap[i].f)
            {
                const Open t = heap[i];
                heap[i] = heap[(i - 1) / 2];
                heap[(i - 1) / 2] = t;
                i = (i - 1) / 2;
            }
        };
        const auto pop = [&]() {
            const Open top = heap[0];
            heap[0] = heap[heap.count() - 1];
            heap.resize(heap.count() - 1);
            u32 i = 0;
            for (;;)
            {
                const u32 l = i * 2 + 1, r = l + 1;
                u32 least = i;
                least = l < heap.count() && heap[l].f < heap[least].f ? l : least;
                least = r < heap.count() && heap[r].f < heap[least].f ? r : least;
                if (least == i)
                {
                    break;
                }
                const Open t = heap[i];
                heap[i] = heap[least];
                heap[least] = t;
                i = least;
            }
            return top;
        };
        m_seen[start] = visit;
        m_cost[start] = 0;
        m_from[start] = start;
        push(guess(start), start);
        u32 closest = start;
        float closestGuess = guess(start);
        bool reached = false;
        u32 steps = 0;
        while (heap.count() && steps++ < side * side * floors * 2)
        {
            const Open o = pop();
            if (o.cell == goal)
            {
                reached = true;
                break;
            }
            const float g = m_cost[o.cell];
            if (o.f - guess(o.cell) > g + 1e-3f)
            {
                continue;   // a worse way to it, seen before a better one
            }
            const int cx = static_cast<int>(o.cell / floors % side), cz = static_cast<int>(o.cell / floors / side);
            for (int dz = -1; dz <= 1; dz++)
            {
                for (int dx = -1; dx <= 1; dx++)
                {
                    const int nx = cx + dx, nz = cz + dz;
                    if ((dx == 0 && dz == 0) || nx < 0 || nz < 0 || nx >= static_cast<int>(side) || nz >= static_cast<int>(side))
                    {
                        continue;
                    }
                    u32 next, beside;
                    if (!stepInto(o.cell, static_cast<u32>(nz) * side + static_cast<u32>(nx), next))
                    {
                        continue;
                    }
                    if (dx && dz && (!stepInto(o.cell, static_cast<u32>(cz) * side + static_cast<u32>(nx), beside) || !stepInto(o.cell, static_cast<u32>(nz) * side + static_cast<u32>(cx), beside)))
                    {
                        continue;
                    }
                    const float cost = g + (dx && dz ? 1.4142f : 1.0f) * ((m_flags[next] & kEdge) ? 3.0f : 1.0f) + fabsf(m_height[next] - m_height[o.cell]) * 0.5f;
                    if (m_seen[next] != visit || cost < m_cost[next])
                    {
                        m_seen[next] = visit;
                        m_cost[next] = cost;
                        m_from[next] = o.cell;
                        const float h = guess(next);
                        push(cost + h, next);
                        if (h < closestGuess)
                        {
                            closestGuess = h;
                            closest = next;
                        }
                    }
                }
            }
        }
        // Back from the end, then straightened: each point the furthest that can be gone to straight from the last.
        GrowArray<u32> cells;
        for (u32 c = reached ? goal : closest;; c = m_from[c])
        {
            cells.push(c);
            if (c == start)
            {
                break;
            }
        }
        u32 at = cells.count() - 1;
        out.push(from);
        while (at > 0)
        {
            u32 far = at - 1;
            for (u32 k = 0; k < at; k++)
            {
                if (straight(cells[at], cells[k]))
                {
                    far = k;
                    break;
                }
            }
            out.push(far == 0 && reached ? Vec3(to.x, m_height[goal], to.z) : place(cells[far]));
            at = far;
        }
        if (out.count() == 1)
        {
            out.push(reached ? Vec3(to.x, m_height[goal], to.z) : place(start));
        }
        return reached;
    }
}
