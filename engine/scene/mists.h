#pragma once

#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"
#include "scene/frustum.h"

namespace nx
{
    // Mist that can be walked into, in boxes, as a Space has it. Drawn as slices that face the camera, from far to
    // near, each a little see-through and coloured by noise in three dimensions that drifts with the wind.
    class Mists
    {
    public:
        // Its colour's alpha is how thick, swirl how fast it drifts, and grain how many metres its billows are. An id
        // for moving or taking it away; 0 if there is no room.
        u32 add(const Vec3& middle, const Vec3& size, const gpu::Color& color, float thickness, float swirl, float grain);
        bool move(u32 id, const Vec3& middle);
        // Meshes go back to the device, if there is one.
        void remove(u32 id, gpu::Device* device);
        // And the noise and the corners kept for drawing.
        void clear(gpu::Device* device);
        u32 count() const { return m_mists.count(); }
        // Those the camera sees, drifting with the wind as time goes on.
        void draw(gpu::Device& device, const gpu::View& view, const Frustum& frustum, const Vec3& wind, float time);

    private:
        struct Mist
        {
            u32 id;
            Vec3 middle, size;
            gpu::Color color;
            float thickness, swirl, grain;
            gpu::Mesh mesh;
        };
        gpu::Texture noiseVolume(gpu::Device& device);

        GrowArray<Mist> m_mists;
        GrowArray<gpu::MeshVertex> m_vertices;   // draw's corners of the slices, each frame
        u32 m_next = 0;
        gpu::Texture m_noiseVolume;
    };
}
