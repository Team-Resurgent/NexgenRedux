#pragma once

#include "base/grow_array.h"
#include "base/math.h"
#include "base/thread.h"
#include "gpu/gpu.h"
#include "scene/frustum.h"

namespace nx
{
    // A whole world, round: land and sea over a ball, from orbit to a few metres up, and the air around it. The ball
    // is a cube blown round, each face cut in four again and again where the camera is near, each piece the same 32
    // squares, made on another thread; the land's height is the same function at every distance, so what is seen from
    // orbit is what is flown down to. As a Space has it: its place and turn are the game's, so that a game can keep the
    // camera near 0, 0, 0 and move the planet instead, as far-away places need.
    class Planet : NonCopyable
    {
    public:
        ~Planet() { clear(nullptr); }
        // A ball of so many metres, its land up to about height above and below that, and the sea at sea metres (from
        // -height to height). Anything there was is gone, and the device is given what it had.
        void make(gpu::Device* device, u32 seed, float radius, float height, float sea);
        void clear(gpu::Device* device);
        bool has() const { return m_shape.radius > 0; }

        // How high the land is toward a direction, in the planet's own frame (before its turn): metres from the radius,
        // the sea not taken in. At its finest, as near the ground.
        float height(const Vec3& direction) const;
        // How high a place in the world is above the land or the sea under it.
        float altitude(const Vec3& at) const;
        float radius() const { return m_shape.radius; }
        float sea() const { return m_shape.sea; }

        Vec3 place() const { return m_place; }
        void setPlace(const Vec3& place) { m_place = place; }
        Quat turn() const { return m_turn; }
        void setTurn(const Quat& turn) { m_turn = turn; }
        // Sand, grass, rock, snow, shallow sea and deep sea. Made again.
        void setColors(const gpu::Color (&colors)[6]);
        // How fine the pieces are near the camera: 1 at first, 2 twice as fine (four times as many).
        void setDetail(float detail) { m_detail = detail < 0.25f ? 0.25f : detail > 4 ? 4 : detail; }
        float detail() const { return m_detail; }
        // The air: so many metres thick (0 for none), scattering light of a colour as the sky's does (blue first), and
        // haze, the dust that whitens it toward the sun. Drawn after everything else, where the GPU sees depth.
        void setAir(float thickness, const gpu::Color& scatter, float haze);
        // Clouds in the air: how much of the sky they cover, 0 to 1, how high they are, and how fast they go.
        void setClouds(float cover, float height, float speed);
        // How deep the clouds are, in metres, from their base at the clouds' height up: 0 (at first) for a layer as
        // thin as a sheet; deep, they are worked out through, lit through themselves by the sun and the sky.
        void setCloudDepth(float metres) { m_cloudDepth = metres < 1 ? 0 : metres > 20000 ? 20000 : metres; }
        float cloudDepth() const { return m_cloudDepth; }
        // The air worked out in finer steps, closest together where each way through it is lowest: the bright band
        // round the planet's edge, curving with it, and sunsets redder. Off at first.
        void setFineAir(bool fine) { m_fineAir = fine; }
        bool fineAir() const { return m_fineAir; }
        // With the sharp shore, the sea reflects the sky and the clouds, more the flatter it is seen. Off at first.
        void setSeaReflects(bool reflects) { m_seaReflects = reflects; }
        bool seaReflects() const { return m_seaReflects; }
        bool airy(const gpu::Device& device) const { return has() && m_air > 0 && device.seesDepth(); }
        // The sea worked out for each pixel, in the air's pass, the land going on down under it: so that the shore is
        // sharp however coarse the land is there, and shallow water clear. Off at first; only where it is airy.
        void setSharpShore(bool sharp) { m_sharpShore = sharp; }
        bool sharpShore() const { return m_sharpShore; }
        // Its colours varied as each piece is made: grass lusher where wet and yellower where dry, darker woods in
        // patches, rock in bands, a narrower beach and ragged snow. Off at first; pieces seen are made again.
        void setVariety(bool variety)
        {
            if (variety != m_shape.variety)
            {
                m_shape.variety = variety;
                m_version++;
            }
        }
        bool variety() const { return m_shape.variety; }
        // Grain over its land, worked out for each pixel in the air's pass: bumps lit by the sun, and colour, finer
        // nearer, from 0 (none, at first) to 1. Where it is airy.
        void setGrain(float grain) { m_grain = grain < 0 ? 0 : grain > 1 ? 1 : grain; }
        float grain() const { return m_grain; }

        // How near and far the camera has to see from a place: nearer is cut off higher up, so that depth is exact
        // enough to the horizon. Only ever widens what it is given.
        void range(const Vec3& eye, float& nearest, float& farthest) const;
        // Pieces split and joined for the camera, those made on the other thread given to the GPU, and those seen drawn.
        void draw(gpu::Device& device, const gpu::View& view, const Frustum& frustum);
        // The air over everything drawn: light scattered on the way to each pixel, the clouds and their shadows; and
        // lights, a picture of the whole planet (longitude across, latitude down) glowing on the night side, if given.
        void drawAir(gpu::Device& device, const gpu::View& view, float time, const gpu::Scissor& area, gpu::Texture lights = {}, float brightness = 1);
        // Pieces drawn last frame, and how many are being made.
        u32 drawn() const { return m_drawn; }
        u32 waiting() const { return m_builds.count(); }

        // What the land is made from: copied to each piece made, so the other thread never shares it.
        struct Shape
        {
            u32 seed = 0;
            float radius = 0, height = 0, sea = 0;
            Vec3 offset;
            bool underSea = false;   // the land goes on down under the sea, which the air's pass draws
            bool variety = false;    // its colours varied: wet and dry, woods, rock in bands, ragged snow
            gpu::Color colors[6] = { { 0.78f, 0.72f, 0.52f, 1 }, { 0.3f, 0.48f, 0.2f, 1 }, { 0.45f, 0.41f, 0.37f, 1 },
                                     { 0.93f, 0.94f, 0.96f, 1 }, { 0.16f, 0.42f, 0.5f, 1 }, { 0.03f, 0.1f, 0.24f, 1 } };
        };

    private:
        struct Node
        {
            Vec3 origin;        // where its corners are measured from, in the planet's frame
            Vec3 middle;        // of what it covers, for seeing it
            float radius = 0;   // about the middle
            float size = 0;     // metres across
            float high = 0;     // its highest, from the planet's middle
            gpu::Mesh mesh;
            u32 children = 0xFFFFFFFF;   // the first of four, one after another
            u32 serial = 0;              // which use of this place in the list
            u32 version = 0;             // of the shape its mesh was made from
            u32 i = 0, j = 0;
            u8 face = 0, level = 0;
            bool asked = false, used = false;
        };
        struct Build;

        u32 addChildren(u32 parent);
        void freeChildren(gpu::Device& device, u32 parent);
        void ask(u32 node);
        void finish(gpu::Device& device);
        void visit(gpu::Device& device, u32 index, const Vec3& eye, const gpu::View& view, const Frustum& frustum);
        static void run(void* build);

        Shape m_shape;
        u32 m_version = 0;
        Vec3 m_place;
        Quat m_turn;
        float m_detail = 1;
        bool m_sharpShore = false;
        float m_grain = 0;
        float m_cloudDepth = 0;
        bool m_fineAir = false, m_seaReflects = false;
        u32 m_levels = 0;
        GrowArray<Node> m_nodes;
        GrowArray<u32> m_free;      // the first of four not in use
        GrowArray<Build*> m_builds;
        JobQueue m_queue;
        bool m_threaded = false, m_queueTried = false;
        u32 m_drawn = 0;
        float m_air = 0, m_haze = 1;
        gpu::Color m_scatter = { 0.175f, 0.41f, 1, 1 };
        float m_cover = 0, m_cloudHeight = 0, m_cloudSpeed = 0;
        gpu::Effect m_effect;
        bool m_effectTried = false;
    };
}
