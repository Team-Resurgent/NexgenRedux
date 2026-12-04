#include "scene/water.h"

#include <math.h>

namespace nx
{
    void Water::forgetMesh(gpu::Device* device)
    {
        if (device)
        {
            device->destroyMesh(m_mesh);
        }
        m_mesh = {};
    }

    bool Water::prepare(gpu::Device& device, const gpu::View& view, float reach, float time, const gpu::Color& sky, u32 landChanges,
                        GroundAt groundAt, const void* user, gpu::MeshDraw& draw)
    {
        constexpr u32 squares = 64;
        MeshData& d = m_data;
        if (d.vertices.count() == 0)
        {
            d.plane(1, 1, squares, { 1, 1, 1, 1 });
        }
        // Four trains of waves, each its own way, length and speed: together they don't look like a pattern.
        struct Train
        {
            float dx, dz, k, speed, height, length;
        };
        static const float ways[4][3] = { { 1.0f, 0.2f, 1.0f }, { -0.45f, 1.0f, 0.62f }, { 0.75f, -0.8f, 0.41f }, { -0.9f, -0.35f, 0.27f } };
        Train trains[4];
        for (u32 n = 0; n < 4; n++)
        {
            const float len = sqrtf(ways[n][0] * ways[n][0] + ways[n][1] * ways[n][1]);
            const float length = m_waveLength * (1.6f - ways[n][2]);
            trains[n].dx = ways[n][0] / len;
            trains[n].dz = ways[n][1] / len;
            trains[n].k = 6.2832f / length;
            trains[n].speed = sqrtf(9.8f / trains[n].k) * m_waveSpeed;   // as fast as waves that long go
            trains[n].height = m_waveHeight * ways[n][2] * 0.5f;
            trains[n].length = length;
        }
        float most = 0;
        for (const Train& t : trains)
        {
            most += t.height;
        }
        // Where each column and row is, and how far apart: evenly near the camera, where waves are seen; then further
        // and further apart, out to the horizon.
        constexpr u32 side = squares + 1;
        const float near = fminf(40.0f, reach * 0.3f), inner = 0.6f, step = 2.0f / static_cast<float>(squares);
        float at[side], apartAt[side];
        for (u32 n = 0; n < side; n++)
        {
            const float u = static_cast<float>(n) / static_cast<float>(squares) * 2 - 1, a = fabsf(u);
            const float f = a <= inner ? a / inner * near : near + ((a - inner) / (1 - inner)) * ((a - inner) / (1 - inner)) * (reach - near);
            at[n] = u < 0 ? -f : f;
            apartAt[n] = a <= inner ? near / inner * step : 2 * (a - inner) / ((1 - inner) * (1 - inner)) * (reach - near) * step + near / inner * step;
        }
        const float ox = floorf(view.eye.x), oz = floorf(view.eye.z);
        // A wave's phase is part across and part along: their sines and cosines are worked out once a column and once a
        // row, and only put together for each point.
        // Kept by each Space's water, so two Spaces don't share them and they go with it.
        if (!m_waves.reserve(4 * 4 * side))
        {
            return false;
        }
        m_waves.resize(4 * 4 * side);
        float (*acrossSin)[side] = reinterpret_cast<float (*)[side]>(m_waves.begin());
        float (*acrossCos)[side] = acrossSin + 4;
        float (*alongSin)[side] = acrossSin + 8;
        float (*alongCos)[side] = acrossSin + 12;
        for (u32 n = 0; n < 4; n++)
        {
            const Train& t = trains[n];
            for (u32 c = 0; c < side; c++)
            {
                const float p = t.k * t.dx * (ox + at[c]), q = t.k * t.dz * (oz + at[c]) - t.speed * t.k * time;
                acrossSin[n][c] = sinf(p);
                acrossCos[n][c] = cosf(p);
                alongSin[n][c] = sinf(q);
                alongCos[n][c] = cosf(q);
            }
        }
        // How deep it is at each point, kept until the squares move to another whole metre or the land changes.
        const u32 count = d.vertices.count();
        if (m_depth.count() != count || ox != m_depthX || oz != m_depthZ || reach != m_depthReach || landChanges != m_depthChanges || m_level != m_depthLevel)
        {
            if (!m_depth.reserve(count))
            {
                return false;
            }
            m_depth.resize(count);
            for (u32 i = 0; i < count; i++)
            {
                const float ground = groundAt(user, ox + at[i % side], oz + at[i / side]);
                m_depth[i] = ground < -9e5f ? 100.0f : m_level - ground;
            }
            m_depthX = ox;
            m_depthZ = oz;
            m_depthReach = reach;
            m_depthChanges = landChanges;
            m_depthLevel = m_level;
        }
        for (u32 i = 0; i < count; i++)
        {
            gpu::MeshVertex& v = d.vertices[i];
            const u32 cx = i % side, cz = i / side;
            const float fx = at[cx], fz = at[cz];
            // How far apart the squares are here: a wave shorter than two of them can't be drawn, and goes.
            const float apart = fmaxf(apartAt[cx], apartAt[cz]);
            const float wx = ox + fx, wz = oz + fz;
            // Smaller far off, where they would only shimmer.
            const float calm = clampFloat(1 - (fabsf(fx) + fabsf(fz)) / (reach * 0.4f), 0, 1);
            // Shallow water has smaller waves; on land, none.
            const float depth = m_depth[i];
            const float shoal = clampFloat(depth / (m_waveLength * 0.25f), 0, 1);
            float px = 0, pz = 0, py = 0, nx = 0, nz = 0, crest = 0;
            for (u32 n = 0; n < 4; n++)
            {
                const Train& t = trains[n];
                const float drawn = clampFloat(2 - apart * 2 / t.length, 0, 1);
                const float a = t.height * calm * drawn * (0.35f + 0.65f * shoal);
                if (a <= 0)
                {
                    continue;
                }
                // sin(p + q) and cos(p + q).
                const float sn = acrossSin[n][cx] * alongCos[n][cz] + acrossCos[n][cx] * alongSin[n][cz];
                const float c = acrossCos[n][cx] * alongCos[n][cz] - acrossSin[n][cx] * alongSin[n][cz];
                // Gerstner: the surface also moves along, which sharpens the crests as choppy grows.
                const float q = m_waveChop / (t.k * fmaxf(t.height, 0.0001f) * 4);
                px += q * a * t.dx * c;
                pz += q * a * t.dz * c;
                py += a * sn;
                nx -= t.dx * t.k * a * c;
                nz -= t.dz * t.k * a * c;
            }
            // Near the highest the waves together can be.
            crest = most > 0 ? py / most : 0;
            v.x = wx + px;
            v.z = wz + pz;
            v.y = m_level + py;
            Vec3 n = Vec3(nx, 1, nz).normalized();
            // From the camera: steeply, the water's own colour; along it, the sky's.
            Vec3 toEye = view.eye - Vec3(v.x, v.y, v.z);
            const float far = sqrtf(toEye.dot(toEye));
            toEye = far > 0 ? toEye * (1 / far) : Vec3(0, 1, 0);
            const float facing = clampFloat(toEye.dot(n), 0, 1);
            float sheen = powf(1 - facing, 4) * 0.85f;
            float deep = clampFloat(depth / 6, 0, 1);
            float foam = 0;
            if (m_foamShore > 0 && depth < 1.4f && depth > -0.5f)
            {
                // A line along the shore, coming and going.
                const float wash = 0.5f + 0.5f * sinf(time * 1.7f - depth * 5 + (wx + wz) * 0.15f);
                foam = clampFloat((1.4f - depth) / 1.4f, 0, 1) * (0.55f + 0.45f * wash) * m_foamShore;
            }
            if (m_foamCrests > 0 && m_waveHeight > 0)
            {
                foam = fmaxf(foam, clampFloat((crest - 0.5f) / 0.3f, 0, 1) * m_foamCrests);
            }
            if (m_cartoon)
            {
                // One hard line of foam, and flat light.
                foam = foam > 0.45f ? 1.0f : 0.0f;
                sheen = sheen > 0.35f ? 0.4f : 0.0f;
                n = Vec3(0, 1, 0);
            }
            const gpu::Color& a = m_shallow;
            const gpu::Color& b = m_deep;
            float r = a.r + (b.r - a.r) * deep, g = a.g + (b.g - a.g) * deep, bl = a.b + (b.b - a.b) * deep, al = a.a + (b.a - a.a) * deep;
            r += (sky.r - r) * sheen;
            g += (sky.g - g) * sheen;
            bl += (sky.b - bl) * sheen;
            al = al + (1 - al) * sheen * 0.6f;
            r += (0.95f - r) * foam;
            g += (0.97f - g) * foam;
            bl += (1.0f - bl) * foam;
            al += (1 - al) * foam;
            const auto byte = [](float x) { return static_cast<u8>(clampFloat(x, 0, 1) * 255 + 0.5f); };
            v.r = byte(r);
            v.g = byte(g);
            v.b = byte(bl);
            v.a = byte(al);
            v.nx = n.x;
            v.ny = n.y;
            v.nz = n.z;
        }
        if (m_mesh)
        {
            device.updateMesh(m_mesh, d.vertices.begin(), d.vertices.count());
        }
        else
        {
            m_mesh = device.createMesh(d.vertices.begin(), d.vertices.count(), d.indices.begin(), d.indices.count(), true);
        }
        draw.mesh = m_mesh;
        draw.color = { 1, 1, 1, 1 };
        bool clear = false;
        for (u32 i = 0; i < d.vertices.count() && !clear; i++)
        {
            clear = d.vertices[i].a < 255;
        }
        draw.blend = clear ? gpu::Blend::Alpha : gpu::Blend::None;
        draw.depthWrite = !clear;
        draw.shine = m_cartoon ? 0.2f : 0.8f;
        draw.cull = gpu::Cull::None;
        return true;
    }
}
