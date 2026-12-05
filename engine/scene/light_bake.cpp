#include "canvas/canvas.h"
#include "scene/space.h"

#include <math.h>
#include <string.h>

namespace nx
{
    namespace
    {
        // Rows of probes drawn a frame, each six views across.
        constexpr u32 kBakeRows = 16;
        // The ways a probe looks, as LightProbes keeps its light: +x, -x, +y, -y, +z, -z; and up for each.
        const Vec3 kWays[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const Vec3 kUps[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };
    }

    bool Space::bakeLight(const Vec3& middle, const Vec3& size, float spacing)
    {
        m_bakePass = 0;
        if (!m_probesNext.begin(middle, size, spacing))
        {
            return false;
        }
        // Those inside the land, or inside something solid, have no light of their own.
        for (u32 p = 0; p < m_probesNext.count(); p++)
        {
            const Vec3 at = m_probesNext.placeOf(p);
            u32 id = 0;
            Vec3 hit, normal;
            const bool inside = raycast(at, at + Vec3(0, 0.001f, 0), ~0u, 0, id, hit, normal) && (hit - at).dot(hit - at) < 1e-8f;
            m_probesNext.setBuried(p, inside || heightAt(at.x, at.z) > at.y);
        }
        m_bakePass = 1;
        m_bakeNext = 0;
        return true;
    }

    float Space::lightBaked() const
    {
        if (m_bakePass == 0 || m_probesNext.count() == 0)
        {
            return 1;
        }
        return (static_cast<float>(m_bakePass - 1) + static_cast<float>(m_bakeNext) / static_cast<float>(m_probesNext.count())) * 0.5f;
    }

    bool Space::setLightProbes(const std::string& text)
    {
        m_bakePass = 0;
        m_probeVolumeStale = true;
        return m_probes.read(text);
    }

    void Space::makeProbeVolume(gpu::Device& device)
    {
        m_probeVolumeStale = false;
        if (m_probeVolume)
        {
            device.destroyTexture(m_probeVolume);
            m_probeVolume = {};
        }
        m_probeMost = 0;
        GrowArray<u8> pixels;
        if (m_probes.has() && m_probes.across(2) * 6 <= 2048 && m_probes.volume(pixels, m_probeMost))
        {
            m_probeVolume = device.createVolume(pixels.begin(), m_probes.across(0), m_probes.across(1), m_probes.across(2) * 6);
        }
    }

    void Space::forgetLight()
    {
        m_bakePass = 0;
        m_probes.clear();
        m_probesNext.clear();
        if (m_bakeTarget && m_solids)
        {
            m_solids->device()->destroyTexture(m_bakeTarget);
        }
        m_bakeTarget = {};
        if (m_probeVolume && m_solids)
        {
            m_solids->device()->destroyTexture(m_probeVolume);
        }
        m_probeVolume = {};
        m_probeVolumeStale = false;
    }

    void Space::bakeStep(Canvas& canvas)
    {
        gpu::Device& device = *m_solids->device();
        constexpr u32 face = LightProbes::kFace, wide = face * 6, high = face * kBakeRows;
        if (!m_bakeTarget)
        {
            m_bakeTarget = device.createTarget(wide, high);
        }
        // The next that aren't buried.
        u32 probes[kBakeRows];
        u32 count = 0;
        while (m_bakeNext < m_probesNext.count() && count < kBakeRows)
        {
            if (!m_probesNext.buried(m_bakeNext))
            {
                probes[count++] = m_bakeNext;
            }
            m_bakeNext++;
        }
        if (count && m_bakeTarget)
        {
            // As it is, to be put back.
            const Vec3 from = m_from, to = m_to, cameraUp = m_cameraUp;
            const float angle = m_angle, ortho = m_ortho, roll = m_roll;
            const bool hdr = m_hdr, rays = m_rays;
            const gpu::Color ambientSky = m_ambientSky, ambientGround = m_ambientGround;
            Asset target;
            target.texture = m_bakeTarget;
            target.ready = true;
            target.width = wide;
            target.height = high;
            // Where nothing is drawn, not even sky, the light all round as it was.
            const gpu::Color clear = { (m_ambientSky.r + m_ambientGround.r) * 0.5f, (m_ambientSky.g + m_ambientGround.g) * 0.5f, (m_ambientSky.b + m_ambientGround.b) * 0.5f, 1 };
            bool drawn = false;
            if (canvas.beginTarget(target, clear))
            {
                m_baking = true;
                m_hdr = m_rays = false;
                m_ortho = m_roll = 0;
                m_angle = 90;
                // The first time, only what the sun, the lights and the sky light: no light from all round, as that is
                // what is being found. The second, the probes' from the first.
                if (m_bakePass == 1)
                {
                    m_ambientSky = m_ambientGround = { 0, 0, 0, 1 };
                }
                for (u32 k = 0; k < count; k++)
                {
                    const Vec3 at = m_probesNext.placeOf(probes[k]);
                    for (u32 f = 0; f < 6; f++)
                    {
                        m_from = at;
                        m_to = at + kWays[f];
                        m_cameraUp = kUps[f];
                        draw(canvas, static_cast<float>(f * face), static_cast<float>(k * face), static_cast<float>(face), static_cast<float>(face));
                    }
                }
                canvas.endTarget();
                m_baking = false;
                drawn = true;
            }
            m_from = from;
            m_to = to;
            m_cameraUp = cameraUp;
            m_angle = angle;
            m_ortho = ortho;
            m_roll = roll;
            m_hdr = hdr;
            m_rays = rays;
            m_ambientSky = ambientSky;
            m_ambientGround = ambientGround;
            const size_t bytes = static_cast<size_t>(wide) * high * 4;
            u8* pixels = drawn ? static_cast<u8*>(memAlloc(bytes, MemTag::Frame)) : nullptr;
            if (pixels == nullptr || !device.readTarget(m_bakeTarget, pixels, bytes))
            {
                memFree(pixels);
                m_bakePass = 0;   // this GPU can't
                return;
            }
            // Each view's right and up, as the camera looking that way has them.
            Vec3 rights[6], ups[6];
            for (u32 f = 0; f < 6; f++)
            {
                const Mat4 look = Mat4::lookAt({}, kWays[f], kUps[f]);
                rights[f] = Vec3(look.m[0], look.m[4], look.m[8]);
                ups[f] = Vec3(look.m[1], look.m[5], look.m[9]);
            }
            for (u32 k = 0; k < count; k++)
            {
                float light[18];
                LightProbes::fold(pixels + static_cast<size_t>(k) * face * wide * 4, wide * 4, rights, ups, kWays, 1.0f, light);
                m_probesNext.setLight(probes[k], light);
            }
            memFree(pixels);
        }
        else if (!m_bakeTarget)
        {
            m_bakePass = 0;
            return;
        }
        if (m_bakeNext >= m_probesNext.count())
        {
            // A pass done: what it found lights the next, and then the game.
            m_probes.copyFrom(m_probesNext);
            m_probeVolumeStale = true;
            m_bakeNext = 0;
            m_bakePass = m_bakePass == 1 ? 2 : 0;
        }
    }
}
