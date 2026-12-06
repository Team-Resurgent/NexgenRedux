#include "scene/space.h"
#include "scene/hulls.h"
#include "scene/world.h"

#include <math.h>
#include <string.h>

// Where things can walk, as squares over a part of the world, and the shortest way between two places: for those
// that the game moves about by itself. Each square has the height of what is under it; a step between two squares
// is allowed if it is no higher than a climb.
namespace nx
{
    void Space::drawOverlays()
    {
        gpu::Device& device = *m_solids->device();
        gpu::MeshDraw d;
        d.lines = true;
        d.lit = d.fogged = d.depthWrite = false;
        d.cull = gpu::Cull::None;
        if (m_showNavigation && m_nav.side())
        {
            if (m_navMeshVersion != m_nav.version() || !m_navMesh)
            {
                // A square for each place that can be walked on; every second or more of them, if there are very many.
                device.destroyMesh(m_navMesh);
                m_navMesh = {};
                m_navMeshVersion = m_nav.version();
                u32 walkable = 0;
                for (u32 i = 0; i < m_nav.side() * m_nav.side() * m_nav.floors(); i++)
                {
                    walkable += m_nav.walkableAt(i) ? 1 : 0;
                }
                u32 stride = 1;
                while (walkable / (stride * stride) > 16000)
                {
                    stride++;
                }
                MeshData mesh;
                const gpu::Color green(0.3f, 1, 0.5f, 1);
                const float c = m_nav.cellSize() * 0.45f;
                for (u32 z = 0; z < m_nav.side(); z += stride)
                {
                    for (u32 x = 0; x < m_nav.side(); x += stride)
                    {
                        for (u32 f = 0; f < m_nav.floors(); f++)
                        {
                            const u32 i = (z * m_nav.side() + x) * m_nav.floors() + f;
                            if (!m_nav.walkableAt(i))
                            {
                                continue;
                            }
                            const Vec3 middle = m_nav.middleOf(x, z);
                            const Vec3 m(middle.x, m_nav.height(i) + 0.04f, middle.z);
                            mesh.quad(m + Vec3(-c, 0, c), m + Vec3(c, 0, c), m + Vec3(c, 0, -c), m + Vec3(-c, 0, -c), f == 0 ? green : gpu::Color(0.3f, 0.75f, 1, 1));
                        }
                    }
                }
                if (mesh.indices.count())
                {
                    m_navMesh = device.createMesh(mesh.vertices.begin(), mesh.vertices.count(), mesh.indices.begin(), mesh.indices.count(), false);
                }
            }
            if (m_navMesh)
            {
                d.mesh = m_navMesh;
                d.world = Mat4();
                d.color = { 1, 1, 1, 0.8f };
                d.blend = gpu::Blend::Alpha;
                device.drawMesh(d);
            }
        }
        // A script's own lines: made again each time, as they change every frame.
        device.destroyMesh(m_debugMesh);
        m_debugMesh = {};
        if (m_debug.vertices.count())
        {
            m_debugMesh = device.createMesh(m_debug.vertices.begin(), m_debug.vertices.count(), m_debug.indices.begin(), m_debug.indices.count(), false);
            if (m_debugMesh)
            {
                d.mesh = m_debugMesh;
                d.first = d.count = 0;
                d.world = Mat4();
                d.color = { 1, 1, 1, 1 };
                d.blend = gpu::Blend::None;
                device.drawMesh(d);
            }
        }
        if (!m_showShapes)
        {
            return;
        }
        d.blend = gpu::Blend::None;
        for (const Collider3& c : m_colliders)
        {
            if (!visibleCollider(c))
            {
                continue;
            }
            const World::Entity& e = m_world.m_entities[c.owner];
            const Body3* body = e.parts3[4] != kNone ? &m_bodies[e.parts3[4]] : nullptr;
            d.color = c.together ? gpu::Color(1, 0.6f, 0.2f, 1) : c.wall ? gpu::Color(0.75f, 0.75f, 0.75f, 1)
                    : body && body->walker ? gpu::Color(0.35f, 0.7f, 1, 1) : body && body->mass > 0 ? (body->still > 0.5f ? gpu::Color(0.2f, 0.55f, 0.3f, 1) : gpu::Color(0.35f, 1, 0.45f, 1))
                    : gpu::Color(1, 0.85f, 0.3f, 1);
            Rigid r;
            makeRigid(c, r);
            const auto shape = [&](Solid solid, const Vec3& place, const Vec3& size)
            {
                d.mesh = m_solids->get(solid, 1);
                d.first = d.count = 0;
                d.world = compose(place, r.turn, size);
                device.drawMesh(d);
            };
            if (r.shape == Shape3::Sphere)
            {
                shape(Solid::Sphere, r.place, Vec3(1, 1, 1) * (r.half.x * 2));
            }
            else if (r.shape == Shape3::Capsule)
            {
                // Its round ends and its straight middle.
                const float straight = fmaxf(0, r.half.y - r.half.x);
                const Vec3 reach = r.axes[1] * straight;
                shape(Solid::Sphere, r.place + reach, Vec3(1, 1, 1) * (r.half.x * 2));
                shape(Solid::Sphere, r.place - reach, Vec3(1, 1, 1) * (r.half.x * 2));
                if (straight > 0)
                {
                    shape(Solid::Cylinder, r.place, Vec3(r.half.x * 2, straight * 2, r.half.x * 2));
                }
            }
            else if (r.shape == Shape3::Shell && r.model && r.model->gpuMesh)
            {
                // Its own triangles, of the first level.
                u32 first = 0xFFFFFFFFu, end = 0;
                for (const ModelPart& part : r.model->parts)
                {
                    first = part.first[0] < first ? part.first[0] : first;
                    end = part.first[0] + part.count[0] > end ? part.first[0] + part.count[0] : end;
                }
                d.mesh = r.model->gpuMesh;
                d.first = first;
                d.count = end > first ? end - first : 0;
                d.world = m_spatials[e.parts3[0]].world;
                device.drawMesh(d);
                d.first = d.count = 0;
            }
            else if (r.shape == Shape3::Hull && r.hulls && (d.mesh = hullMesh(r.hulls)))
            {
                // Its hulls, each piece of it.
                const Vec3 mid = (r.hulls->low + r.hulls->high) * 0.5f;
                const Vec3 from(mid.x * r.size.x, mid.y * r.size.y, mid.z * r.size.z);
                d.first = d.count = 0;
                d.world = compose(r.place - r.turn.rotate(from), r.turn, r.size);
                device.drawMesh(d);
            }
            else
            {
                shape(Solid::Box, r.place, r.half * 2);
            }
        }
    }

    bool Space::navigate(const Vec3& middle, float size, float cell, float climb, u32 groups, u32 floors, float headroom)
    {
        if (!m_nav.begin(middle, size, cell, climb, floors))
        {
            return false;
        }
        floors = m_nav.floors();
        const float steep = 0.64f;   // about 50 degrees
        const u32 side = m_nav.side();
        for (u32 z = 0; z < side; z++)
        {
            for (u32 x = 0; x < side; x++)
            {
                const Vec3 at = m_nav.middleOf(x, z);
                const float wx = at.x, wz = at.z;
                const float land = heightAt(wx, wz);
                const bool any = land > -9e5f;
                const float top = (any ? fmaxf(land, middle.y) : middle.y) + 30, bottom = any ? land - 2 : middle.y - 30;
                u32 id = 0;
                Vec3 hit, normal;
                if (floors == 1)
                {
                    if (raycast({ wx, top, wz }, { wx, bottom, wz }, groups | 1, 0, id, hit, normal))
                    {
                        const bool wet = m_waters.under(hit.y, 0.5f);
                        m_nav.set(z * side + x, hit.y, normal.y >= steep && !wet);
                    }
                    continue;
                }
                // Down through each floor in turn: what is under the square, then on from beneath it. A floor has room
                // over it to stand, up to what was met above it.
                u32 found = 0;
                float from = top, ceiling = 1e9f;
                for (u32 tries = 0; tries < 64 && found < floors && from > bottom; tries++)
                {
                    if (!raycast({ wx, from, wz }, { wx, bottom, wz }, groups | 1, 0, id, hit, normal))
                    {
                        break;
                    }
                    if (hit.y > from - 0.005f)
                    {
                        // Begun inside something: on down until out of it.
                        ceiling = from;
                        from -= 0.1f;
                        continue;
                    }
                    const bool wet = m_waters.under(hit.y, 0.5f);
                    if (normal.y >= steep && !wet && ceiling - hit.y >= headroom)
                    {
                        m_nav.set(z * side + x, hit.y, true, found++);
                    }
                    ceiling = hit.y;
                    from = hit.y - 0.02f;
                }
            }
        }
        m_nav.finish();
        return true;
    }
}
