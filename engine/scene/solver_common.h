#pragma once

#include "base/math.h"
#include "base/types.h"

#include <math.h>

// What the 2D and 3D solvers share, though they stay two solvers: the tests that say a body has gone where it can't
// be brought back from, and how four contacts are chosen from more. Each solver still decides what to do with a body
// that fails: in 2D it is taken away, in 3D it is kept where it last was.
namespace nx
{
    namespace solver
    {
        // Beyond this a place or an angle has blown up: nothing in a game is so far away or has turned so much.
        constexpr float kFarthest = 1e7f;
        // Beyond this a speed or a spin has blown up.
        constexpr float kFastest = 1e6f;

        // Finite and within reason. NaN fails every comparison, so it is never within reason.
        inline bool sane(float v, float most)
        {
            return fabsf(v) < most;
        }

        inline bool sane(const Vec2& v, float most)
        {
            return fabsf(v.x) < most && fabsf(v.y) < most;
        }

        inline bool sane(const Vec3& v, float most)
        {
            return fabsf(v.x) < most && fabsf(v.y) < most && fabsf(v.z) < most;
        }

        // Whether a body's place and turn can be kept: a 2D one's angle is in degrees, a 3D one's turn is of length 1.
        inline bool keepable(const Vec2& place, float angle)
        {
            return sane(place, kFarthest) && sane(angle, kFarthest);
        }

        inline bool keepable(const Vec3& place, const Quat& turn)
        {
            return sane(place, kFarthest) && sane(Vec3(turn.x, turn.y, turn.z), 2) && sane(turn.w, 2);
        }

        // Adds a contact to at most four, keeping the deepest: when there are four already, the new one takes the
        // place of the shallowest, if it goes deeper.
        template <typename C>
        inline void keepDeepest(C (&contacts)[4], u32& count, const C& c)
        {
            if (count < 4)
            {
                contacts[count++] = c;
                return;
            }
            u32 least = 0;
            for (u32 i = 1; i < 4; i++)
            {
                least = contacts[i].depth < contacts[least].depth ? i : least;
            }
            if (contacts[least].depth < c.depth)
            {
                contacts[least] = c;
            }
        }
    }
}
