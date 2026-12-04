#pragma once

#include "base/math.h"

namespace nx
{
    // What a camera sees, as six planes facing in: what the parts of a Space draw is tested against it.
    struct Frustum
    {
        float planes[6][4];

        bool sees(const Vec3& m, float radius) const
        {
            for (const auto& p : planes)
            {
                if (p[0] * m.x + p[1] * m.y + p[2] * m.z + p[3] < -radius)
                {
                    return false;
                }
            }
            return true;
        }
    };
}
