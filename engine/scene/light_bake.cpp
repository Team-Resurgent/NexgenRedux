#include "canvas/canvas.h"
#include "gpu/mesh_uniforms.h"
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

    namespace
    {
        // Each view's right and up, as the camera looking that way has them.
        void viewAxes(Vec3 (&rights)[6], Vec3 (&ups)[6])
        {
            for (u32 f = 0; f < 6; f++)
            {
                const Mat4 look = Mat4::lookAt({}, kWays[f], kUps[f]);
                rights[f] = Vec3(look.m[0], look.m[4], look.m[8]);
                ups[f] = Vec3(look.m[1], look.m[5], look.m[9]);
            }
        }
    }

    bool Space::drawAround(Canvas& canvas, gpu::Texture target, u32 face, u32 high, const Vec3* places, u32 count, bool dark)
    {
        // As it is, to be put back.
        const Vec3 from = m_from, to = m_to, cameraUp = m_cameraUp;
        const float angle = m_angle, ortho = m_ortho, roll = m_roll;
        const bool hdr = m_hdr, rays = m_rays;
        const gpu::Color ambientSky = m_ambientSky, ambientGround = m_ambientGround;
        Asset picture;
        picture.texture = target;
        picture.ready = true;
        picture.width = face * 6;
        picture.height = high;
        // Where nothing is drawn, not even sky, the light all round as it was.
        const gpu::Color clear = { (m_ambientSky.r + m_ambientGround.r) * 0.5f, (m_ambientSky.g + m_ambientGround.g) * 0.5f, (m_ambientSky.b + m_ambientGround.b) * 0.5f, 1 };
        bool drawn = false;
        if (canvas.beginTarget(picture, clear))
        {
            m_baking = true;
            m_hdr = m_rays = false;
            m_ortho = m_roll = 0;
            m_angle = 90;
            if (dark)
            {
                m_ambientSky = m_ambientGround = { 0, 0, 0, 1 };
            }
            for (u32 k = 0; k < count; k++)
            {
                for (u32 f = 0; f < 6; f++)
                {
                    m_from = places[k];
                    m_to = places[k] + kWays[f];
                    m_cameraUp = kUps[f];
                    m_bakeShadowsKept = f > 0;
                    draw(canvas, static_cast<float>(f * face), static_cast<float>(k * face), static_cast<float>(face), static_cast<float>(face));
                }
            }
            canvas.endTarget();
            m_baking = m_bakeShadowsKept = false;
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
        return drawn;
    }

    bool Space::bakeLight(const Vec3& middle, const Vec3& size, float spacing)
    {
        m_bakePass = 0;
        m_relightDrawn = 0;   // the target is the bake's now
        m_relightRound = false;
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
        m_relightSeconds = m_relightOwed = 0;
        m_relightNext = m_relightDrawn = 0;
        m_relightRound = false;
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

    bool Space::findLight(Canvas& canvas, LightProbes& into, const u32* probes, u32 count, bool dark)
    {
        return drawLight(canvas, into, probes, count, dark) && readLight(into, probes, count);
    }

    bool Space::drawLight(Canvas& canvas, LightProbes& into, const u32* probes, u32 count, bool dark)
    {
        gpu::Device& device = *m_solids->device();
        constexpr u32 face = LightProbes::kFace, wide = face * 6, high = face * kBakeRows;
        if (!m_bakeTarget)
        {
            m_bakeTarget = device.createTarget(wide, high);
        }
        if (!m_bakeTarget)
        {
            return false;
        }
        Vec3 places[kBakeRows];
        for (u32 k = 0; k < count; k++)
        {
            places[k] = into.placeOf(probes[k]);
        }
        (void)wide;
        return drawAround(canvas, m_bakeTarget, face, high, places, count, dark);
    }

    bool Space::readLight(LightProbes& into, const u32* probes, u32 count)
    {
        gpu::Device& device = *m_solids->device();
        constexpr u32 face = LightProbes::kFace, wide = face * 6, high = face * kBakeRows;
        const size_t bytes = static_cast<size_t>(wide) * high * 4;
        u8* pixels = m_bakeTarget ? static_cast<u8*>(memAlloc(bytes, MemTag::Frame)) : nullptr;
        if (pixels == nullptr || !device.readTarget(m_bakeTarget, pixels, bytes))
        {
            memFree(pixels);
            return false;   // this GPU can't
        }
        Vec3 rights[6], ups[6];
        viewAxes(rights, ups);
        for (u32 k = 0; k < count; k++)
        {
            float light[18];
            LightProbes::fold(pixels + static_cast<size_t>(k) * face * wide * 4, wide * 4, rights, ups, kWays, 1.0f, light);
            into.setLight(probes[k], light);
        }
        memFree(pixels);
        return true;
    }

    void Space::bakeStep(Canvas& canvas)
    {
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
        // The first time, only what the sun, the lights and the sky light: no light from all round, as that is what is
        // being found. The second, the probes' from the first.
        if (count && !findLight(canvas, m_probesNext, probes, count, m_bakePass == 1))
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

    bool Space::relight(float seconds, u32 perFrame)
    {
        m_relightOwed = 0;
        if (!(seconds > 0) || !m_probes.has())
        {
            m_relightSeconds = 0;
            return seconds <= 0;
        }
        m_relightSeconds = seconds;
        m_relightMost = perFrame < 1 ? 1 : perFrame > kBakeRows ? kBakeRows : perFrame;
        if (m_relightNext >= m_probes.count())
        {
            m_relightNext = 0;
        }
        return true;
    }

    void Space::relightStep(Canvas& canvas)
    {
        // Those drawn last frame read back now, when the GPU has finished them, so that it isn't waited for.
        if (m_relightDrawn)
        {
            const u32 drawn = m_relightDrawn;
            m_relightDrawn = 0;
            if (!readLight(m_probes, m_relightProbes, drawn))
            {
                m_relightSeconds = 0;   // this GPU can't
                return;
            }
            if (m_relightRound)
            {
                // Round once: each pixel's volume made again, and each box's picture taken again.
                m_relightRound = false;
                m_probeVolumeStale = true;
                retakeReflections();
            }
        }
        // As many as are owed by now, a few at most, each found where it is, lit by those found before.
        u32 probes[kBakeRows];
        u32 count = 0;
        const u32 owed = static_cast<u32>(m_relightOwed);
        while (count < owed && count < m_relightMost && m_relightNext < m_probes.count())
        {
            if (!m_probes.buried(m_relightNext))
            {
                probes[count++] = m_relightNext;
            }
            m_relightNext++;
        }
        m_relightOwed -= static_cast<float>(count);
        if (count && !drawLight(canvas, m_probes, probes, count, false))
        {
            m_relightSeconds = 0;   // this GPU can't
            return;
        }
        memcpy(m_relightProbes, probes, sizeof(u32) * count);
        m_relightDrawn = count;
        if (m_relightNext >= m_probes.count())
        {
            m_relightNext = 0;
            m_relightRound = true;
            if (count == 0)
            {
                m_relightRound = false;
                m_probeVolumeStale = true;
                retakeReflections();
            }
        }
    }
}

namespace nx
{
    namespace
    {
        // Pixels across each of a reflection box's six views as it is taken.
        constexpr u32 kReflectFace = 128;
    }

    int Space::addReflectionBox(const Vec3& low, const Vec3& high, const Vec3& from, const u8* rgba, u32 width, u32 height)
    {
        const Vec3 lo(fminf(low.x, high.x), fminf(low.y, high.y), fminf(low.z, high.z));
        const Vec3 hi(fmaxf(low.x, high.x), fmaxf(low.y, high.y), fmaxf(low.z, high.z));
        if (m_reflectionCount >= kReflectionBoxes || !(hi.x > lo.x && hi.y > lo.y && hi.z > lo.z))
        {
            return -1;
        }
        ReflectionBox& b = m_reflections[m_reflectionCount];
        b.rgba.resize(0);
        b.width = b.height = 0;
        if (rgba)
        {
            const u32 bytes = width * height * 4;
            if (width == 0 || height == 0 || width > 4096 || height > 4096 || !b.rgba.reserve(bytes))
            {
                return -1;
            }
            b.rgba.resize(bytes);
            memcpy(b.rgba.begin(), rgba, bytes);
            b.width = width;
            b.height = height;
        }
        b.low = lo;
        b.high = hi;
        b.from = from;
        b.mips = 0;
        b.given = rgba != nullptr;
        b.wanted = !b.given;
        b.stale = b.given;
        return static_cast<int>(m_reflectionCount++);
    }

    void Space::retakeReflections()
    {
        for (u32 i = 0; i < m_reflectionCount; i++)
        {
            m_reflections[i].wanted = !m_reflections[i].given;
        }
    }

    bool Space::reflectionsTaking() const
    {
        for (u32 i = 0; i < m_reflectionCount; i++)
        {
            if (m_reflections[i].wanted)
            {
                return true;
            }
        }
        return false;
    }

    void Space::forgetReflections()
    {
        gpu::Device* device = m_solids ? m_solids->device() : nullptr;
        for (u32 i = 0; i < kReflectionBoxes; i++)
        {
            ReflectionBox& b = m_reflections[i];
            if (b.picture && device)
            {
                device->destroyTexture(b.picture);
            }
            b.picture = {};
            b.rgba.resize(0);
            b.width = b.height = 0;
            b.wanted = b.stale = b.given = false;
        }
        m_reflectionCount = 0;
        if (m_reflectTarget && device)
        {
            device->destroyTexture(m_reflectTarget);
        }
        m_reflectTarget = {};
    }

    bool Space::reflectionPixels(u32 box, const u8*& rgba, u32& width, u32& height) const
    {
        if (box >= m_reflectionCount || m_reflections[box].width == 0)
        {
            return false;
        }
        const ReflectionBox& b = m_reflections[box];
        rgba = b.rgba.begin();
        width = b.width;
        height = b.height;
        return true;
    }

    void Space::reflectStep(Canvas& canvas)
    {
        ReflectionBox* b = nullptr;
        for (u32 i = 0; i < m_reflectionCount && b == nullptr; i++)
        {
            b = m_reflections[i].wanted ? &m_reflections[i] : nullptr;
        }
        if (b == nullptr)
        {
            return;
        }
        gpu::Device& device = *m_solids->device();
        constexpr u32 wide = kReflectFace * 6, high = kReflectFace;
        if (!m_reflectTarget)
        {
            m_reflectTarget = device.createTarget(wide, high);
        }
        const size_t bytes = static_cast<size_t>(wide) * high * 4;
        constexpr u32 width = kReflectionWidth, height = kReflectionWidth / 2;
        u8* pixels = m_reflectTarget && drawAround(canvas, m_reflectTarget, kReflectFace, high, &b->from, 1, false) ? static_cast<u8*>(memAlloc(bytes, MemTag::Frame)) : nullptr;
        if (pixels == nullptr || !device.readTarget(m_reflectTarget, pixels, bytes) || !b->rgba.reserve(width * height * 4))
        {
            // This GPU can't: none are taken.
            memFree(pixels);
            for (u32 i = 0; i < m_reflectionCount; i++)
            {
                m_reflections[i].wanted = false;
            }
            return;
        }
        Vec3 rights[6], ups[6];
        viewAxes(rights, ups);
        b->rgba.resize(width * height * 4);
        LightProbes::unfold(pixels, wide * 4, kReflectFace, rights, ups, kWays, b->rgba.begin(), width);
        memFree(pixels);
        b->width = width;
        b->height = height;
        b->wanted = false;
        b->stale = true;
    }

    void Space::makeReflections(gpu::Device& device)
    {
        for (u32 i = 0; i < m_reflectionCount; i++)
        {
            ReflectionBox& b = m_reflections[i];
            if (!b.stale)
            {
                continue;
            }
            b.stale = false;
            if (b.picture)
            {
                device.destroyTexture(b.picture);
                b.picture = {};
            }
            // Smaller copies, for rougher things to show it blurred, where it is a power of two each way.
            const bool square = (b.width & (b.width - 1)) == 0 && (b.height & (b.height - 1)) == 0;
            gpu::TextureData data;
            data.width = data.fullWidth = b.width;
            data.height = data.fullHeight = b.height;
            data.pixels = b.rgba.begin();
            data.mips = square;
            b.picture = device.createTexture(data);
            b.mips = square ? gpu::mipsOf(b.width, b.height) : 0;
        }
    }

    void Space::pickReflection(const Vec3& middle, gpu::MeshDraw& draw) const
    {
        if (!m_reflectionsOn || m_baking)
        {
            return;
        }
        const ReflectionBox* best = nullptr;
        float least = 0;
        for (u32 i = 0; i < m_reflectionCount; i++)
        {
            const ReflectionBox& b = m_reflections[i];
            if (!b.picture || middle.x < b.low.x || middle.y < b.low.y || middle.z < b.low.z || middle.x > b.high.x || middle.y > b.high.y || middle.z > b.high.z)
            {
                continue;
            }
            const Vec3 size = b.high - b.low;
            const float room = size.x * size.y * size.z;
            if (best == nullptr || room < least)
            {
                best = &b;
                least = room;
            }
        }
        if (best)
        {
            draw.reflection = best->picture;
            draw.reflectLow = best->low;
            draw.reflectHigh = best->high;
            draw.reflectFrom = best->from;
            draw.reflectMips = best->mips;
        }
    }
}
