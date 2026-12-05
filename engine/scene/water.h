#pragma once

#include "assets/geometry.h"
#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"

namespace nx
{
    // A sea, as a Space has it: flat at one height, with waves, foam and the sky in it, out to the horizon around the
    // camera. What lies under it comes from the Space, which has the land.
    class Water
    {
    public:
        // The land's height at a place, or below -9e5 where there is none.
        using GroundAt = float (*)(const void* user, float x, float z);

        // The shallow colour is the one given, and the deep one a darker, clearer-less copy of it, until setColors.
        void set(float height, const gpu::Color& color)
        {
            m_on = true;
            m_level = height;
            m_shallow = { color.r * 1.25f + 0.05f, color.g * 1.25f + 0.08f, color.b * 1.15f + 0.05f, color.a * 0.75f };
            m_deep = { color.r * 0.55f, color.g * 0.6f, color.b * 0.75f, color.a < 1 ? 0.92f : 1.0f };
        }
        // How it moves: how high the waves are, how long, how fast, and how sharp their crests (0 round, 1 pointed).
        void setWaves(float height, float length, float speed, float choppy)
        {
            m_waveHeight = height < 0 ? 0 : height;
            m_waveLength = length < 0.5f ? 0.5f : length;
            m_waveSpeed = speed;
            m_waveChop = choppy < 0 ? 0 : choppy > 1 ? 1 : choppy;
        }
        void setColors(const gpu::Color& shallow, const gpu::Color& deep) { m_shallow = shallow; m_deep = deep; }
        // White where it meets the land, and on the tops of waves.
        void setFoam(float shore, float crests) { m_foamShore = shore; m_foamCrests = crests; }
        // Flat colours in bands, and a hard line of foam, for a drawn look.
        void setCartoon(bool on) { m_cartoon = on; }
        // An open ocean instead of the four trains: waves of every length the wind makes, worked out together (a
        // Tessendorf spectrum, turned into a sea by FFT each frame), sharp-crested by choppy, with foam where they
        // fold. Wind in metres a second, its direction in degrees about y (0 blows toward +z). A wind of 0: the trains.
        // A new wind's sea comes in over a second, as the one before fades out still moving.
        void setOcean(float wind, float direction, float choppy);
        bool ocean() const { return m_seas[m_now].wind > 0; }

        // The surface's height at a place, as it was last drawn (in the open, where nothing makes it shallow), and
        // which way it faces there. Below -9e5 if there is no water.
        float heightAt(float x, float z, Vec3* normal = nullptr) const;

        bool on() const { return m_on; }
        float level() const { return m_level; }
        // Under the water there, by some way.
        bool under(float y, float by) const { return m_on && y < m_level - by; }

        // The surface around the eye, as far as reach, made into its mesh: draw is filled in, but for its lights.
        // landChanges says when what ground gives has changed. False if there is no room.
        bool prepare(gpu::Device& device, const gpu::View& view, float reach, float time, const gpu::Color& sky, u32 landChanges,
                     GroundAt ground, const void* user, gpu::MeshDraw& draw);
        // Its mesh back to the device, if there is one.
        void forgetMesh(gpu::Device* device);

    private:
        bool m_on = false;
        float m_level = 0;
        gpu::Color m_shallow = { 0.25f, 0.52f, 0.62f, 0.55f }, m_deep = { 0.08f, 0.21f, 0.37f, 0.92f };
        float m_waveHeight = 0.18f, m_waveLength = 9, m_waveSpeed = 1, m_waveChop = 0.2f, m_foamShore = 1, m_foamCrests = 0;
        bool m_cartoon = false;
        GrowArray<float> m_depth;
        GrowArray<float> m_waves;   // prepare's sines and cosines of each wave, across and along
        float m_depthX = 0, m_depthZ = 0, m_depthReach = 0, m_depthLevel = 0;
        u32 m_depthChanges = 0;
        float m_time = 0;           // as last drawn
        float m_eyeX = 0, m_eyeZ = 0, m_reach = 1;
        u32 m_squares = 0;

        // The ocean: its spectrum at rest (two numbers a wave), how fast each turns, and each frame's sea, a tile
        // so many metres a side that repeats: height, how far each point is pushed across and along, slopes, foam.
        // Two tiles: a large one for the long waves and a small one, a little under a seventh as wide, for the short.
        struct Sea
        {
            float wind = 0, way = 0, chop = 1, tile[2] = { 100, 15 }, time = -1;
            u32 n = 0;
            GrowArray<float> spectrum, turns, sea;
        };
        void oceanAt(float time);
        void seaOf(Sea& s, float time);
        // What the sea does at a place: both tiles' height, push across and along, slopes and foam, added, each by
        // so much (where the squares are too far apart for a tile's waves, they go). While a new wind's sea comes in,
        // the one before is mixed in, less and less.
        void seaAt(float x, float z, float* out, float large = 1, float small = 1) const;
        void seaIn(const Sea& s, float x, float z, float* out, float large, float small) const;
        void trains(float time, float x, float z, float& y, float& slopeX, float& slopeZ) const;
        Sea m_seas[2];
        u32 m_now = 0;                       // which of m_seas the wind makes now; the other fades out after a change
        float m_changed = -1, m_fade = 1;    // when the wind changed, by oceanAt's time, and how far its sea is in
        GrowArray<float> m_work;
        gpu::Mesh m_mesh;
        MeshData m_data;
    };
}
