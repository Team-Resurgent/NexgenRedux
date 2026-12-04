#include "scene/particles3.h"
#include "scene/world.h"

#include <algorithm>
#include <math.h>

namespace nx
{
    namespace
    {
        constexpr float kDegrees = 3.14159265f / 180.0f;
        constexpr gpu::Color kWhite = { 1, 1, 1, 1 };
    }

    void Particles3::forgetMeshes(gpu::Device* device)
    {
        for (gpu::Mesh& m : m_meshes)
        {
            if (device)
            {
                device->destroyMesh(m);
            }
            m = {};
        }
    }

    void Particles3::burst(World& world, u32 index, const Vec3& place, u32 count, const Vec3& aim, gpu::Device* device)
    {
        const ParticleStyle& s = world.style(index);
        const Vec3 up = aim.length() > 0.0001f ? aim.normalized() : Vec3(0, 1, 0);
        const Vec3 side = (fabsf(up.x) > 0.7f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).cross(up).normalized();
        const Vec3 along = up.cross(side);
        const float widest = cosf(fminf(s.spread, 360) * 0.5f * kDegrees);
        if (onGpu(world, index, device))
        {
            // As many as there is room for this frame; the newest take the place of the oldest.
            GrowArray<gpu::SwarmStart, MemTag::General>& fresh = m_fresh[index];
            for (u32 i = 0; i < count && fresh.count() < 65536; i++)
            {
                const float height = world.random(widest, 1), angle = world.random(0, 6.2831853f);
                const float out = squareRoot(fmaxf(0, 1 - height * height));
                const Vec3 velocity = (up * height + side * (out * cosf(angle)) + along * (out * sinf(angle))) * world.random(s.speedMin, s.speedMax);
                Vec3 at = place;
                if (s.radius > 0)
                {
                    const float a = world.random(0, 6.2831853f), away = squareRoot(world.random(0, 1)) * s.radius;
                    at = at + side * (cosf(a) * away) + along * (sinf(a) * away);
                }
                if (!fresh.push({ at.x, at.y, at.z, 0, velocity.x, velocity.y, velocity.z, world.random(s.lifeMin, s.lifeMax) }))
                {
                    break;
                }
            }
            return;
        }
        for (u32 i = 0; i < count && m_count + world.m_particleCount < world.m_maxParticles; i++)
        {
            Particle3 p;
            // Evenly over the cap of a ball.
            const float height = world.random(widest, 1), angle = world.random(0, 6.2831853f);
            const float out = squareRoot(fmaxf(0, 1 - height * height));
            p.velocity = (up * height + side * (out * cosf(angle)) + along * (out * sinf(angle))) * world.random(s.speedMin, s.speedMax);
            p.place = place;
            if (s.radius > 0)
            {
                const float a = world.random(0, 6.2831853f), away = squareRoot(world.random(0, 1)) * s.radius;
                p.place = p.place + side * (cosf(a) * away) + along * (sinf(a) * away);
            }
            p.age = 0;
            p.life = world.random(s.lifeMin, s.lifeMax);
            p.turn = s.spin != 0 ? world.random(0, 6.2831853f) : 0;
            p.spin = world.random(-s.spin, s.spin) * kDegrees;
            if (!m_particles[index].push(p))
            {
                break;
            }
            m_count++;
        }
    }

    void Particles3::clear(gpu::Device* device)
    {
        for (auto& particles : m_particles)
        {
            particles.clear();
        }
        m_count = 0;
        for (u32 i = 0; i < 16; i++)
        {
            if (m_swarms[i] && device)
            {
                device->destroySwarm(m_swarms[i]);
            }
            m_swarms[i] = {};
            m_swarmFailed[i] = false;
            m_fresh[i].clear();
        }
    }

    bool Particles3::onGpu(const World& world, u32 style, gpu::Device* device)
    {
        if (style >= 16 || m_swarmFailed[style] || !world.style(style).gpu || device == nullptr)
        {
            return false;
        }
        if (!m_swarms[style])
        {
            const u32 most = world.style(style).most;
            m_swarms[style] = device->createSwarm(most ? most : 65536);
            m_swarmFailed[style] = !m_swarms[style];
        }
        return static_cast<bool>(m_swarms[style]);
    }

    gpu::SwarmLook Particles3::swarmLook(const World& world, u32 index, const Vec3& gravity, const gpu::Color& day) const
    {
        const ParticleStyle& style = world.style(index);
        gpu::SwarmLook look;
        look.gravity = gravity * style.gravity;
        look.drag = style.drag;
        look.turbulence = style.turbulence;
        look.sizeStart = style.sizeStart;
        look.sizeEnd = style.sizeEnd;
        look.fadeIn = style.fadeIn;
        look.colorStart = { style.colorStart.r, style.colorStart.g, style.colorStart.b, style.colorStart.a };
        look.colorEnd = { style.colorEnd.r, style.colorEnd.g, style.colorEnd.b, style.colorEnd.a };
        look.blend = style.blend;
        look.texture = style.texture && style.texture->ready ? style.texture->texture : gpu::Texture();
        if (style.blend != gpu::Blend::Additive)
        {
            // Smoke is lit by the day, all over, as on the CPU.
            look.light = day;
        }
        return look;
    }

    // Each frame, before the view: what is new joins them, and all move on.
    void Particles3::stepSwarms(gpu::Device& device, const World& world, const Vec3& gravity, const gpu::Color& day, float time)
    {
        const float seconds = m_swarmSeconds < 0.1f ? m_swarmSeconds : 0.1f;
        m_swarmSeconds = 0;
        for (u32 i = 0; i < 16; i++)
        {
            if (m_swarms[i])
            {
                device.stepSwarm(m_swarms[i], swarmLook(world, i, gravity, day), m_fresh[i].begin(), m_fresh[i].count(), seconds, time);
                m_fresh[i].clear();
            }
        }
    }

    void Particles3::drawSwarms(gpu::Device& device, const World& world, const Vec3& gravity, const gpu::Color& day)
    {
        // Those that cover first, then those that add light.
        for (u32 pass = 0; pass < 2; pass++)
        {
            for (u32 i = 0; i < 16; i++)
            {
                if (m_swarms[i] && (world.style(i).blend == gpu::Blend::Additive) == (pass == 1))
                {
                    device.drawSwarm(m_swarms[i], swarmLook(world, i, gravity, day));
                }
            }
        }
    }

    void Particles3::move(const World& world, const Vec3& gravity, float dt)
    {
        m_swarmSeconds += dt;
        for (u32 s = 0; s < 16; s++)
        {
            GrowArray<Particle3>& particles = m_particles[s];
            if (particles.count() == 0)
            {
                continue;
            }
            const ParticleStyle& style = world.style(s);
            const Vec3 pull = gravity * (style.gravity * dt);
            const float kept = fmaxf(0, 1 - style.drag * dt);
            for (u32 i = 0; i < particles.count();)
            {
                Particle3& p = particles[i];
                p.age += dt;
                if (p.age >= p.life)
                {
                    particles.swapRemove(i);
                    m_count--;
                    continue;
                }
                p.velocity = (p.velocity + pull) * kept;
                p.place = p.place + p.velocity * dt;
                p.turn += p.spin * dt;
                i++;
            }
        }
    }

    // Squares that face the camera: those that cover, from far to near, and then those that add light.
    void Particles3::draw(gpu::Device& device, const World& world, const gpu::View& view, float reach, const gpu::Color& day, gpu::Texture soft)
    {
        if (m_count == 0)
        {
            return;
        }
        constexpr u32 kMost = 4096;
        MeshData& data = m_data;
        if (data.indices.count() == 0)
        {
            // The corners never change which is joined to which.
            for (u32 i = 0; i < kMost; i++)
            {
                for (u32 k = 0; k < 4; k++)
                {
                    data.vertex({}, { 0, 1, 0 }, kWhite, k == 1 || k == 2 ? 1.0f : 0.0f, k >= 2 ? 0.0f : 1.0f);
                }
                data.triangle(i * 4, i * 4 + 1, i * 4 + 2);
                data.triangle(i * 4, i * 4 + 2, i * 4 + 3);
            }
        }
        const Vec3 right = view.right.normalized(), up = view.up.normalized(), ahead = view.forward;
        struct Run
        {
            u32 style, first, count;
        };
        Run runs[16];
        u32 runCount = 0, used = 0;
        for (u32 pass = 0; pass < 2; pass++)
        {
            for (u32 s = 0; s < 16; s++)
            {
                const GrowArray<Particle3>& particles = m_particles[s];
                if (particles.count() == 0)
                {
                    continue;
                }
                const ParticleStyle& style = world.style(s);
                const bool adds = style.blend == gpu::Blend::Additive;
                if (adds != (pass == 1) || (style.texture && !style.texture->ready))
                {
                    continue;
                }
                m_items.clear();
                for (u32 i = 0; i < particles.count(); i++)
                {
                    const float far = (particles[i].place - view.eye).dot(ahead);
                    if (far > 0.1f && far < reach)
                    {
                        m_items.push({ far, i });
                    }
                }
                if (!adds)
                {
                    std::sort(m_items.begin(), m_items.end(), [](const Item& a, const Item& b) { return a.key > b.key; });
                }
                runs[runCount] = { s, used, 0 };
                for (const Item& item : m_items)
                {
                    if (used == kMost)
                    {
                        break;
                    }
                    const Particle3& p = particles[item.index];
                    const float t = p.age / p.life;
                    const float size = (style.sizeStart + (style.sizeEnd - style.sizeStart) * t) * 0.5f;
                    gpu::Color c = { style.colorStart.r + (style.colorEnd.r - style.colorStart.r) * t, style.colorStart.g + (style.colorEnd.g - style.colorStart.g) * t,
                        style.colorStart.b + (style.colorEnd.b - style.colorStart.b) * t, style.colorStart.a + (style.colorEnd.a - style.colorStart.a) * t };
                    c.a *= style.fadeIn > 0 && t < style.fadeIn ? t / style.fadeIn : 1;
                    if (!adds)
                    {
                        // Smoke is lit by the day, all over.
                        c.r *= day.r;
                        c.g *= day.g;
                        c.b *= day.b;
                    }
                    const gpu::MeshVertex shade = meshVertex({}, {}, { fminf(1, c.r), fminf(1, c.g), fminf(1, c.b), fminf(1, fmaxf(0, c.a)) }, 0, 0);
                    Vec3 x = right * size, y = up * size;
                    if (p.turn != 0)
                    {
                        const float cs = cosf(p.turn), sn = sinf(p.turn);
                        const Vec3 rx = x * cs + y * sn;
                        y = y * cs - x * sn;
                        x = rx;
                    }
                    const Vec3 corners[4] = { p.place - x - y, p.place + x - y, p.place + x + y, p.place - x + y };
                    for (u32 k = 0; k < 4; k++)
                    {
                        gpu::MeshVertex& v = data.vertices[used * 4 + k];
                        v.x = corners[k].x;
                        v.y = corners[k].y;
                        v.z = corners[k].z;
                        v.r = shade.r;
                        v.g = shade.g;
                        v.b = shade.b;
                        v.a = shade.a;
                    }
                    used++;
                }
                runs[runCount].count = used - runs[runCount].first;
                runCount += runs[runCount].count ? 1 : 0;
            }
        }
        if (used == 0)
        {
            return;
        }
        m_mesh = (m_mesh + 1) % 6;
        gpu::Mesh& mesh = m_meshes[m_mesh];
        if (mesh)
        {
            device.updateMesh(mesh, data.vertices.begin(), used * 4);
        }
        else
        {
            mesh = device.createMesh(data.vertices.begin(), data.vertices.count(), data.indices.begin(), data.indices.count(), true);
        }
        for (u32 i = 0; mesh && i < runCount; i++)
        {
            const ParticleStyle& style = world.style(runs[i].style);
            gpu::MeshDraw d;
            d.mesh = mesh;
            d.first = runs[i].first * 6;
            d.count = runs[i].count * 6;
            d.texture = style.texture ? style.texture->texture : soft;
            d.blend = style.blend == gpu::Blend::None ? gpu::Blend::Alpha : style.blend;
            d.cull = gpu::Cull::None;
            d.depthWrite = d.lit = false;
            d.fogged = style.blend != gpu::Blend::Additive;
            device.drawMesh(d);
        }
    }
}
