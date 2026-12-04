#pragma once

#include "assets/geometry.h"
#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"

namespace nx
{
    class World;

    struct Particle3
    {
        Vec3 place, velocity;
        float age, life;
        float turn, spin;   // radians
    };

    // A Space's particles, in the world's styles and in metres: on the CPU, drawn as squares that face the camera, or
    // for a style that asks and a GPU that can, a swarm the GPU moves and draws itself. Where they come from (the
    // emitters on entities) is the Space's.
    class Particles3
    {
    public:
        static constexpr u32 kStyles = 16;

        // Thrown along a direction, as widely as the style spreads them.
        void burst(World& world, u32 style, const Vec3& place, u32 count, const Vec3& aim, gpu::Device* device);
        u32 count() const { return m_count; }
        // The particles and the swarms; the swarms go back to the device, if there is one.
        void clear(gpu::Device* device);
        // The squares' meshes back to the device, if there is one.
        void forgetMeshes(gpu::Device* device);
        // Whether a style's particles are on the GPU: asked for, and the GPU can.
        bool onGpu(const World& world, u32 style, gpu::Device* device);

        // Those on the CPU, pulled by gravity, as time goes on.
        void move(const World& world, const Vec3& gravity, float dt);
        // Each frame, before the view: what is new joins the swarms, and all move on. Smoke is lit by day.
        void stepSwarms(gpu::Device& device, const World& world, const Vec3& gravity, const gpu::Color& day, float time);
        void drawSwarms(gpu::Device& device, const World& world, const Vec3& gravity, const gpu::Color& day);
        // The squares, out to reach: those that cover, from far to near, then those that add light.
        void draw(gpu::Device& device, const World& world, const gpu::View& view, float reach, const gpu::Color& day, gpu::Texture soft);

    private:
        struct Item
        {
            float key;
            u32 index;
        };
        gpu::SwarmLook swarmLook(const World& world, u32 style, const Vec3& gravity, const gpu::Color& day) const;

        GrowArray<Particle3> m_particles[kStyles];
        u32 m_count = 0;
        // Styles on the GPU: each its own swarm, and those that are new this frame.
        gpu::Swarm m_swarms[kStyles];
        bool m_swarmFailed[kStyles] = {};
        GrowArray<gpu::SwarmStart, MemTag::General> m_fresh[kStyles];
        float m_swarmSeconds = 0;
        gpu::Mesh m_meshes[6];      // used in turn, as each can be filled once a frame
        u32 m_mesh = 0;
        MeshData m_data;
        GrowArray<Item> m_items;    // draw's, sorted
    };
}
