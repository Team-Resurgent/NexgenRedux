#pragma once

#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"

#include <string>

namespace nx
{
    // Light probes: the light from all round at places in rows over a box of the world, each as six colours, the light
    // from +x, -x, +y, -y, +z and -z (an ambient cube). Things are lit by those near them in place of the sky's and the
    // ground's. A probe inside something solid has no light of its own, and those beside it stand in for it.
    class LightProbes
    {
    public:
        static constexpr u32 kMost = 32768;
        static constexpr u32 kFace = 16;   // pixels across each of a probe's six views

        // Probes every spacing metres over size round middle, all dark. False if there would be none, or too many.
        bool begin(const Vec3& middle, const Vec3& size, float spacing);
        void clear();
        // The same as another. False, and none, if there is no room.
        bool copyFrom(const LightProbes& other);

        bool has() const { return m_count != 0; }
        u32 count() const { return m_count; }
        Vec3 placeOf(u32 probe) const;
        float spacing() const { return m_spacing; }
        Vec3 low() const { return m_low; }
        Vec3 high() const;

        bool buried(u32 probe) const { return m_buried[probe] != 0; }
        void setBuried(u32 probe, bool buried) { m_buried[probe] = buried ? 1 : 0; }
        const float* lightOf(u32 probe) const { return &m_light[probe * 18]; }
        void setLight(u32 probe, const float (&light)[18]);

        // The light all round a place: the eight probes round it, each by how near, those buried left out; up to a step
        // outside them, the nearest at the edge. False further out, or where all eight are buried.
        bool at(const Vec3& place, gpu::Color (&out)[6]) const;

        // Six views from a probe, each kFace square, as one row of pixels kFace high and six views wide, RGBA, top row
        // first, in the order of the ways above; each view's right and up. What they see becomes its light, each way
        // the average of what is seen, by how much it faces that way, times scale.
        static void fold(const u8* row, u32 pitch, const Vec3 (&rights)[6], const Vec3 (&ups)[6], const Vec3 (&aheads)[6], float scale, float (&out)[18]);

        // Six views of size pixels square, side by side in a row of pitch bytes, as fold has them, as one picture all
        // round, width by width / 2, as the sky's picture is: across, the way round from -x; down, from straight up.
        static void unfold(const u8* row, u32 pitch, u32 size, const Vec3 (&rights)[6], const Vec3 (&ups)[6], const Vec3 (&aheads)[6], u8* out, u32 width);

        // As a volume for each pixel to find its light in: across[0] wide, across[1] high and six slabs of across[2] deep,
        // one a way, each light's square root over the brightest, most, in r, g and b. Those buried take their
        // neighbours' light, so that blending between them doesn't darken. False if there are none, or none is lit.
        bool volume(GrowArray<u8>& pixels, float& most) const;
        u32 across(u32 axis) const { return m_across[axis]; }

        // As JSON text, and back. False, and none, if it isn't theirs.
        std::string text() const;
        bool read(const std::string& text);

    private:
        Vec3 m_low;
        u32 m_across[3] = {};
        float m_spacing = 1;
        u32 m_count = 0;
        GrowArray<float> m_light;   // 18 a probe
        GrowArray<u8> m_buried;
    };
}
