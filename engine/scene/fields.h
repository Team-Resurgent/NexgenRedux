#pragma once

#include "assets/geometry.h"
#include "base/math.h"
#include "gpu/gpu.h"

namespace nx
{
    // Shapes by their distance, as a Space has them: the GPU draws them itself where it can; elsewhere they are made
    // into triangles here.
    class Fields
    {
    public:
        gpu::Field& field() { return m_field; }
        const gpu::Field& field() const { return m_field; }

        // Their distance, as the GPU works it out.
        static float distance(const gpu::Field& field, const Vec3& at, gpu::Color* color);
        struct Turns
        {
            float cosine[gpu::kFieldShapes], sine[gpu::kFieldShapes];
        };
        static void turn(const gpu::Field& field, Turns& turns);
        static float distance(const gpu::Field& field, const Turns& turns, const Vec3& at, gpu::Color* color);
        // The same as triangles, for a GPU that can't, and for tests. Cells along each side of a cube.
        static void mesh(const gpu::Field& field, const Vec3& middle, float half, u32 cells, MeshData& out);

        // The shapes as triangles, but planes that join, which go on for ever: made again when they have changed (no
        // more than about twenty times a second, by time).
        gpu::Mesh triangles(gpu::Device& device, float time);
        // The newest of them.
        gpu::Mesh latest() const { return m_meshes[m_latest]; }
        // No shapes, and the triangles back to the device, if there is one.
        void clear(gpu::Device* device);

    private:
        gpu::Field m_field;
        gpu::Mesh m_meshes[4];   // those that the GPU may still be drawing, and the latest
        u32 m_latest = 0;
        MeshData m_data;
        float m_made = -1;
        gpu::Field m_madeFrom;   // what the latest triangles are of
    };
}
