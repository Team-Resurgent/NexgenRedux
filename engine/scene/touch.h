#pragma once

#include "base/math.h"
#include "scene/space.h"

#include <math.h>

// What cloth and soft bodies touch: a collider as it is this step, and how to get a point out of it.
namespace nx::touch
{
    struct Touchable
    {
        Shape3 shape;
        Vec3 place, axes[3], half;
        u32 body;          // that moves, or kNone
    };

    // Two points made so far apart, each by as much as it can move.
    inline void stick(Vec3& a, Vec3& b, float freeA, float freeB, float length, float stiffness)
    {
        const Vec3 d = b - a;
        const float now = d.dot(d);
        const float both = freeA + freeB;
        if (both <= 0 || now < 1e-12f)
        {
            return;
        }
        const float distance = squareRoot(now);
        const Vec3 by = d * ((distance - length) / (distance * both) * stiffness);
        a = a + by * freeA;
        b = b - by * freeB;
    }

    // Out of a shape, keeping thick away from it, if it is in it: which way, and by how much. False if it isn't.
    inline bool outOf(const Touchable& s, const Vec3& p, float thick, Vec3& normal, float& depth)
    {
        if (s.shape == Shape3::Sphere || s.shape == Shape3::Capsule)
        {
            Vec3 centre = s.place;
            if (s.shape == Shape3::Capsule)
            {
                const float reach = fmaxf(0, s.half.y - s.half.x);
                const float along = fmaxf(-reach, fminf(reach, (p - s.place).dot(s.axes[1])));
                centre = s.place + s.axes[1] * along;
            }
            const Vec3 d = p - centre;
            const float radius = s.half.x + thick, square = d.dot(d);
            if (square >= radius * radius)
            {
                return false;
            }
            const float distance = squareRoot(square);
            normal = distance > 1e-6f ? d * (1 / distance) : Vec3(0, 1, 0);
            depth = radius - distance;
            return true;
        }
        // Boxes, and what is drawn or made of hulls, as the box around it.
        const Vec3 d = p - s.place;
        float least = 1e9f;
        for (u32 i = 0; i < 3; i++)
        {
            const float along = d.dot(s.axes[i]);
            const float half = (i == 0 ? s.half.x : i == 1 ? s.half.y : s.half.z) + thick;
            const float in = half - (along < 0 ? -along : along);
            if (in <= 0)
            {
                return false;
            }
            if (in < least)
            {
                least = in;
                normal = along >= 0 ? s.axes[i] : -s.axes[i];
            }
        }
        depth = least;
        return true;
    }
}
