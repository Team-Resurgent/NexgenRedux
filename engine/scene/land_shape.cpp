#include "scene/land_shape.h"

#include <math.h>

namespace nx
{
    namespace
    {
        gpu::Color mix(const gpu::Color& a, const gpu::Color& b, float t)
        {
            return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
        }

        float hash(int x, int z, u32 seed)
        {
            u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(z) * 668265263u + seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<float>((h ^ (h >> 16)) >> 8) / 16777216.0f;
        }

        // Smooth between random values at whole numbers.
        float noise(float x, float z, u32 seed)
        {
            const float fx = floorf(x), fz = floorf(z);
            const int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
            float tx = x - fx, tz = z - fz;
            tx = tx * tx * tx * (tx * (tx * 6 - 15) + 10);
            tz = tz * tz * tz * (tz * (tz * 6 - 15) + 10);
            const float a = hash(ix, iz, seed), b = hash(ix + 1, iz, seed), c = hash(ix, iz + 1, seed), d = hash(ix + 1, iz + 1, seed);
            return a + (b - a) * tx + (c - a) * tz + (a - b - c + d) * tx * tz;
        }
    }

    void LandShape::start(u32 seedIs, float spacingIs, float heightIs, float roughness)
    {
        seed = seedIs;
        spacing = spacingIs > 0.1f ? spacingIs : 0.1f;
        height = heightIs;
        rough = clampFloat(roughness, 0, 1);
        squares = 0;
        island = false;
        heightmap.clear();
        across = down = 0;
        flats.clear();
    }

    // Flat in the middle of each levelled place, and gently back to what it was.
    float LandShape::levelled(float level, int x, int z) const
    {
        const float wx = static_cast<float>(x) * spacing, wz = static_cast<float>(z) * spacing;
        for (const Flat& f : flats)
        {
            const float ox = wx - f.x, oz = wz - f.z;
            const float far = squareRoot(ox * ox + oz * oz) / f.radius;
            if (far < 1)
            {
                const float t = clampFloat((1 - far) * 2, 0, 1);
                level += (f.level - level) * t * t * (3 - 2 * t);
            }
        }
        return level;
    }

    // How high the picture says a corner is, 0 to 1: between its pixels, its edge on beyond it.
    float LandShape::pictureHeight(int x, int z) const
    {
        const float fx = clampFloat(static_cast<float>(x) + static_cast<float>(across) * 0.5f, 0, static_cast<float>(across - 1));
        const float fz = clampFloat(static_cast<float>(z) + static_cast<float>(down) * 0.5f, 0, static_cast<float>(down - 1));
        const u32 ix = static_cast<u32>(fx), iz = static_cast<u32>(fz);
        const u32 nx = ix + 1 < across ? ix + 1 : ix, nz = iz + 1 < down ? iz + 1 : iz;
        const float tx = fx - static_cast<float>(ix), tz = fz - static_cast<float>(iz);
        const float a = heightmap[iz * across + ix], b = heightmap[iz * across + nx];
        const float c = heightmap[nz * across + ix], d = heightmap[nz * across + nx];
        return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * tz;
    }

    // How high a corner of a square is, before anything is levelled. Squares are numbered from the middle.
    float LandShape::generate(int x, int z) const
    {
        if (across)
        {
            // From a picture: its brightness, from nothing to the height asked for, then flattened and sculpted.
            const float level = pictureHeight(x, z) * height;
            return levelled(level, x, z);
        }
        const float px = static_cast<float>(x) * spacing * 0.011f, pz = static_cast<float>(z) * spacing * 0.011f;
        float sum = 0, size = 1, total = 0, scale = 1;
        for (u32 octave = 0; octave < 6; octave++)
        {
            float n = noise(px * scale + 173.3f, pz * scale + 91.7f, seed + octave);
            // Ridges among the larger shapes, softness among the smaller.
            n = octave < 3 ? 1 - fabsf(n * 2 - 1) * (0.35f + rough * 0.65f) : n;
            sum += n * size;
            total += size;
            size *= 0.42f + rough * 0.12f;
            scale *= 2.07f;
        }
        const float h = sum / total;
        float level = (h * h * 1.4f - 0.25f) * height;
        if (island)
        {
            const float half = static_cast<float>(squares) * 0.5f;
            const float dx = static_cast<float>(x) / half, dz = static_cast<float>(z) / half;
            const float t = clampFloat((squareRoot(dx * dx + dz * dz) + (noise(px * 2 + 50, pz * 2 + 50, seed + 50) - 0.5f) * 0.2f - 0.55f) / 0.4f, 0, 1);
            level += (-height * 0.3f - level) * t * t * (3 - 2 * t);
        }
        return levelled(level, x, z);
    }

    gpu::Color LandShape::color(float heightThere, const Vec3& normal, float x, float z) const
    {
        const float wander = (noise(x * 0.13f, z * 0.13f, 99) - 0.5f) * (high - low) * 0.16f;
        const float span = fmaxf(0.01f, (high - low) * 0.14f);
        gpu::Color c = mix(colors[0], colors[1], clampFloat((heightThere + wander - low) / span, 0, 1));
        c = mix(c, colors[2], clampFloat((heightThere + wander - high) / span, 0, 1));
        c = mix(c, colors[3], clampFloat((0.86f - normal.y) * 6, 0, 1));
        const float shade = 0.9f + noise(x * 1.7f, z * 1.7f, 7) * 0.2f;
        return { clampFloat(c.r * shade, 0, 1), clampFloat(c.g * shade, 0, 1), clampFloat(c.b * shade, 0, 1), 1 };
    }
}
