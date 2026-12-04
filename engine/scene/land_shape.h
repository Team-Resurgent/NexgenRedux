#pragma once

#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"

namespace nx
{
    // What a Space's land is, before it is made into regions: how its corners are worked out from a seed or a picture,
    // where it was levelled, and its colours. The regions, and what was done to them by hand, are the Space's.
    struct LandShape
    {
        struct Flat
        {
            float x, z, radius, level;
        };

        u32 seed = 0;
        float spacing = 1, height = 0, rough = 0;
        u32 squares = 0;      // 0: endless
        bool island = false;
        GrowArray<float, MemTag::General> heightmap;   // from a picture, 0 to 1: how high each corner is
        u32 across = 0, down = 0;                       // 0: from noise
        GrowArray<Flat> flats;
        gpu::Color colors[4] = { { 0.76f, 0.7f, 0.5f, 1 }, { 0.33f, 0.5f, 0.22f, 1 }, { 0.9f, 0.92f, 0.95f, 1 }, { 0.42f, 0.38f, 0.34f, 1 } };
        float low = 0, high = 30;

        // Begun again: no picture, nothing levelled.
        void start(u32 seedIs, float spacingIs, float heightIs, float roughness);
        // How high a corner of a square is, before anything is sculpted. Squares are numbered from the middle.
        float generate(int x, int z) const;
        // Its colour there, by height and steepness.
        gpu::Color color(float heightThere, const Vec3& normal, float x, float z) const;

        // A height, flattened where the land was levelled.
        float levelled(float level, int x, int z) const;

    private:
        // How high the picture says a corner is, 0 to 1: between its pixels, its edge on beyond it.
        float pictureHeight(int x, int z) const;
    };
}
