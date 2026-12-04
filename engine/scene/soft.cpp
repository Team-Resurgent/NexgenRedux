#include "scene/space.h"
#include "base/math.h"
#include "scene/touch.h"
#include "scene/world.h"

#include <algorithm>
#include <math.h>

// Soft bodies: a skin of points over a ball or a box, moved as they were moving (Verlet), each kept so far from those
// beside it by springs, the whole kept as full as it was (its volume, times its pressure) and pulled back toward its own
// shape as it now turns (shape matching), so that a jelly wobbles and settles and a ball squashes and springs back.
// Every soft body takes a small step together, so that they rest on one another.
namespace nx
{
    namespace
    {
#if defined(NX_GPU_D3D8)
        constexpr u32 kSubsteps = 3;   // the original Xbox
        constexpr u32 kMostPoints = 1024;
#else
        constexpr u32 kSubsteps = 6;
        constexpr u32 kMostPoints = 8192;
#endif
        constexpr float kThick = 0.01f;   // how far it keeps from what it touches

        // A point on a cube from -1 to 1 taken out to a ball, its squares kept about as big as each other.
        Vec3 spherify(const Vec3& q)
        {
            const float x2 = q.x * q.x, y2 = q.y * q.y, z2 = q.z * q.z;
            return { q.x * sqrtf(fmaxf(0, 1 - y2 * 0.5f - z2 * 0.5f + y2 * z2 / 3)), q.y * sqrtf(fmaxf(0, 1 - z2 * 0.5f - x2 * 0.5f + z2 * x2 / 3)),
                     q.z * sqrtf(fmaxf(0, 1 - x2 * 0.5f - y2 * 0.5f + x2 * y2 / 3)) };
        }

        // The turn nearest a stretch (its columns), from where it was last (Müller, Bender, Chentanez and Macklin 2016).
        void nearestTurn(const Vec3 (&stretch)[3], Quat& q)
        {
            for (u32 k = 0; k < 6; k++)
            {
                const Vec3 r0 = q.rotate({ 1, 0, 0 }), r1 = q.rotate({ 0, 1, 0 }), r2 = q.rotate({ 0, 0, 1 });
                const Vec3 omega = r0.cross(stretch[0]) + r1.cross(stretch[1]) + r2.cross(stretch[2]);
                const float along = fabsf(r0.dot(stretch[0]) + r1.dot(stretch[1]) + r2.dot(stretch[2])) + 1e-9f;
                const Vec3 by = omega * (1 / along);
                const float angle = by.length();
                if (angle < 1e-6f)
                {
                    break;
                }
                q = (Quat::axisAngle(by * (1 / angle), angle) * q).normalized();
            }
        }
    }

    struct SoftBody
    {
        u32 owner = 0;
        bool ball = true;
        bool moves = true;         // its entity is placed by it: not held by a parent
        bool ground = false;       // there is land or ground under it
        Vec3 half;                 // of its shape as it was made, for others to touch
        float reach = 0;           // of its farthest point from its middle, as it was made
        float pointMass = 0, mass = 0, stiffness = 0, pressure = 1, volume = 0, step = 1 / 360.0f;
        Vec3 middle;
        Quat turn;
        Vec3 placed;               // where it put its entity, and how it turned it: moved by the game, it goes too
        Quat turned;
        GrowArray<Vec3, MemTag::General> places, befores, rests, normals, pulls;
        GrowArray<u16, MemTag::General> springs;    // two points each
        GrowArray<float, MemTag::General> lengths;
        GrowArray<u16, MemTag::General> triangles;  // three points each, facing out
        GrowArray<u16, MemTag::General> points;     // the point each vertex of its mesh is
        GrowArray<touch::Touchable, MemTag::General> solids;
        CustomMesh* mesh = nullptr;   // held

        float volumeNow() const
        {
            float v = 0;
            for (u32 t = 0; t + 2 < triangles.count(); t += 3)
            {
                v += places[triangles[t]].dot(places[triangles[t + 1]].cross(places[triangles[t + 2]]));
            }
            return v / 6;
        }
    };

    SoftBody* Space::findSoft(u32 id) const
    {
        for (SoftBody* s : m_softs)
        {
            if (s->owner == id)
            {
                return s;
            }
        }
        return nullptr;
    }

    bool Space::isSoft(u32 id) const { return findSoft(id) != nullptr; }

    void Space::removeSoft(u32 index)
    {
        SoftBody* s = m_softs[index];
        if (s->mesh)
        {
            s->mesh->release();
        }
        destroy(s);
        m_softs.swapRemove(index);
    }

    bool Space::softBody(u32 id, bool ball, const Vec3& size, float mass, float stiffness, float pressure, u32 detail)
    {
        const u32 n = detail < 2 ? 2 : detail > 12 ? 12 : detail;
        const u32 count = 6 * n * n + 2;
        u32 used = 0;
        for (SoftBody* other : m_softs)
        {
            used += other->owner == id ? 0 : other->places.count();
        }
        Mat4 world;
        if (!clothFrame(id, world) || m_solids == nullptr || used + count > kMostPoints)
        {
            return false;
        }
        if (SoftBody* was = findSoft(id))
        {
            for (u32 i = 0; i < m_softs.count(); i++)
            {
                if (m_softs[i] == was)
                {
                    removeSoft(i);
                    break;
                }
            }
        }
        SoftBody* s = create<SoftBody>(MemTag::Scene);
        CustomMesh* mesh = create<CustomMesh>(MemTag::General);
        const u32 side = n + 1;
        GrowArray<u16, MemTag::General> lattice;
        if (s == nullptr || mesh == nullptr || !lattice.reserve(side * side * side) || !m_softs.reserve(m_softs.count() + 1))
        {
            if (mesh)
            {
                mesh->release();
            }
            if (s)
            {
                destroy(s);
            }
            return false;
        }
        mesh->device = m_solids->device();
        s->mesh = mesh;
        s->owner = id;
        s->ball = ball;
        s->stiffness = stiffness < 0 ? 0 : stiffness > 1 ? 1 : stiffness;
        s->pressure = pressure < 0.2f ? 0.2f : pressure > 4 ? 4 : pressure;
        s->mass = mass > 0.01f ? mass : 0.01f;
        const Vec3 half(fmaxf(size.x, 0.02f) * 0.5f, fmaxf(size.y, 0.02f) * 0.5f, fmaxf(size.z, 0.02f) * 0.5f);
        for (u32 i = 0; i < side * side * side; i++)
        {
            lattice.push(0xFFFF);
        }

        // Each face of a cube, cut into n by n squares; where faces meet, their points are the same.
        const gpu::Color white = { 1, 1, 1, 1 };
        GrowArray<u32, MemTag::General> pairs;
        for (u32 face = 0; face < 6; face++)
        {
            const u32 axis = face >> 1, u = (axis + 1) % 3, v = (axis + 2) % 3;
            const bool outward = (face & 1) == 0;
            const u32 firstVertex = mesh->data.vertices.count();
            for (u32 j = 0; j <= n; j++)
            {
                for (u32 i = 0; i <= n; i++)
                {
                    u32 at[3];
                    at[axis] = outward ? n : 0;
                    at[u] = i;
                    at[v] = j;
                    const Vec3 q(static_cast<float>(at[0]) / static_cast<float>(n) * 2 - 1, static_cast<float>(at[1]) / static_cast<float>(n) * 2 - 1,
                                 static_cast<float>(at[2]) / static_cast<float>(n) * 2 - 1);
                    const Vec3 round = ball ? spherify(q) : q;
                    const Vec3 local(round.x * half.x, round.y * half.y, round.z * half.z);
                    u16& point = lattice[(at[0] * side + at[1]) * side + at[2]];
                    if (point == 0xFFFF)
                    {
                        point = static_cast<u16>(s->places.count());
                        const Vec3 p = world.transformPoint(local);
                        s->places.push(p);
                        s->befores.push(p);
                    }
                    s->points.push(point);
                    Vec3 facing;
                    (&facing.x)[axis] = outward ? 1.0f : -1.0f;
                    mesh->data.vertex(local, ball ? round.normalized() : facing, white, static_cast<float>(i) / static_cast<float>(n),
                                      1 - static_cast<float>(j) / static_cast<float>(n));
                }
            }
            for (u32 j = 0; j < n; j++)
            {
                for (u32 i = 0; i < n; i++)
                {
                    // Seen from outside, u then v goes counter-clockwise on a face toward +axis, and the other way on one away.
                    const u32 a = firstVertex + j * side + i, b = a + 1, c = a + side + 1, d = a + side;
                    if (outward)
                    {
                        mesh->data.triangle(a, b, c);
                        mesh->data.triangle(a, c, d);
                    }
                    else
                    {
                        mesh->data.triangle(a, c, b);
                        mesh->data.triangle(a, d, c);
                    }
                    const u32 pa = s->points[a], pb = s->points[b], pc = s->points[c], pd = s->points[d];
                    const u32 edges[6][2] = { { pa, pb }, { pb, pc }, { pc, pd }, { pd, pa }, { pa, pc }, { pb, pd } };
                    for (const auto& e : edges)
                    {
                        pairs.push(e[0] < e[1] ? (e[0] << 16) | e[1] : (e[1] << 16) | e[0]);
                    }
                }
            }
        }
        for (u32 t = 0; t < mesh->data.indices.count(); t++)
        {
            s->triangles.push(s->points[mesh->data.indices[t]]);
        }
        // Each pair once: those along edges where faces meet are made by both.
        std::sort(pairs.begin(), pairs.end());
        for (u32 k = 0; k < pairs.count(); k++)
        {
            if (k && pairs[k] == pairs[k - 1])
            {
                continue;
            }
            const u16 a = static_cast<u16>(pairs[k] >> 16), b = static_cast<u16>(pairs[k] & 0xFFFF);
            s->springs.push(a);
            s->springs.push(b);
            s->lengths.push((s->places[b] - s->places[a]).length());
        }

        // Its shape about its middle, as it is turned now.
        const u32 points = s->places.count();
        Vec3 middle;
        for (const Vec3& p : s->places)
        {
            middle = middle + p;
        }
        middle = middle * (1 / static_cast<float>(points));
        const World::Entity* e = m_world.find(id);
        const Spatial* spatial = getSpatial(id);
        s->moves = e->parent == kNone;
        s->turn = s->moves && spatial ? spatial->turn : Quat();
        s->middle = middle;
        const Quat back = s->turn.conjugate();
        for (const Vec3& p : s->places)
        {
            const Vec3 r = back.rotate(p - middle);
            s->rests.push(r);
            s->half = Vec3(fmaxf(s->half.x, fabsf(r.x)), fmaxf(s->half.y, fabsf(r.y)), fmaxf(s->half.z, fabsf(r.z)));
            s->reach = fmaxf(s->reach, r.length());
            s->normals.push({});
            s->pulls.push({});
        }
        s->volume = s->volumeNow();
        s->pointMass = s->mass / static_cast<float>(points);
        if (s->moves && spatial)
        {
            // Its entity is at its middle from now on, its mesh about that.
            s->placed = spatial->place + (middle - world.transformPoint({}));
            s->turned = spatial->turn;
            Spatial* writable = this->spatial(id);
            writable->place = s->placed;
            if (clothFrame(id, world))
            {
                const Mat4 inverse = world.inverse();
                for (u32 i = 0; i < mesh->data.vertices.count(); i++)
                {
                    gpu::MeshVertex& m = mesh->data.vertices[i];
                    const Vec3 v = inverse.transformPoint(s->places[s->points[i]]);
                    m.x = v.x;
                    m.y = v.y;
                    m.z = v.z;
                }
            }
        }
        m_softs.push(s);
        setCustom(id, mesh);
        return true;
    }

    bool Space::pushSoft(u32 id, const Vec3& place, const Vec3& velocity, float reach)
    {
        SoftBody* s = findSoft(id);
        if (s == nullptr)
        {
            return false;
        }
        for (u32 i = 0; i < s->places.count(); i++)
        {
            float amount = 1;
            if (reach > 0)
            {
                const float distance = (s->places[i] - place).length();
                amount = distance >= reach ? 0 : 1 - distance / reach;
            }
            s->befores[i] = s->befores[i] - velocity * (amount * s->step);
        }
        return true;
    }

    void Space::moveSofts(float dt)
    {
        if (dt <= 0)
        {
            return;
        }
        dt = fminf(dt, 1 / 30.0f);
        const float step = dt / static_cast<float>(kSubsteps);
        for (u32 i = m_softs.count(); i-- > 0;)
        {
            const World::Entity* e = m_world.find(m_softs[i]->owner);
            if (e == nullptr || !e->live || e->dying)
            {
                removeSoft(i);
            }
        }

        // Moved or turned by the game since, it goes there as a whole, moving as it was.
        for (SoftBody* s : m_softs)
        {
            s->step = step;
            const Spatial* spatial = s->moves ? getSpatial(s->owner) : nullptr;
            if (spatial == nullptr)
            {
                continue;
            }
            const Vec3 by = spatial->place - s->placed;
            const Quat turn = spatial->turn * s->turned.conjugate();
            const bool turned = fabsf(turn.w) < 0.99999f;
            if (by.dot(by) < 1e-10f && !turned)
            {
                continue;
            }
            for (u32 i = 0; i < s->places.count(); i++)
            {
                if (turned)
                {
                    s->places[i] = s->middle + turn.rotate(s->places[i] - s->middle);
                    s->befores[i] = s->middle + turn.rotate(s->befores[i] - s->middle);
                }
                s->places[i] = s->places[i] + by;
                s->befores[i] = s->befores[i] + by;
            }
            s->middle = s->middle + by;
            s->turn = (turn * s->turn).normalized();
        }

        // What each may touch, this step.
        for (SoftBody* s : m_softs)
        {
            const World::Entity* own = m_world.find(s->owner);
            const Vec3 margin = Vec3(1, 1, 1) * (s->reach * 2 + 0.5f), low = s->middle - margin, high = s->middle + margin;
            touchables(low, high, own ? static_cast<u32>(own - m_world.m_entities.begin()) : kNone, s->solids);
            s->ground = m_landOn || heightAt(low.x, low.z) > -9e5f || heightAt(high.x, high.z) > -9e5f;
        }

        for (u32 sub = 0; sub < kSubsteps; sub++)
        {
            for (SoftBody* s : m_softs)
            {
                Vec3* places = s->places.begin();
                Vec3* befores = s->befores.begin();
                const u32 count = s->places.count();

                // On as it was moving, and down.
                const Vec3 fall = m_gravity * (step * step);
                for (u32 i = 0; i < count; i++)
                {
                    const Vec3 moved = (places[i] - befores[i]) * 0.998f + fall;
                    befores[i] = places[i];
                    places[i] = places[i] + moved;
                }

                // The springs, as stiff as it is.
                const float springy = 0.03f + 0.7f * s->stiffness;
                for (u32 k = 0; k < s->lengths.count(); k++)
                {
                    touch::stick(places[s->springs[k * 2]], places[s->springs[k * 2 + 1]], 1, 1, s->lengths[k], springy);
                }

                // As full as it should be: each point moved along the way that grows it most.
                Vec3* pulls = s->pulls.begin();
                for (u32 i = 0; i < count; i++)
                {
                    pulls[i] = {};
                }
                float volume = 0;
                for (u32 t = 0; t + 2 < s->triangles.count(); t += 3)
                {
                    const u16 a = s->triangles[t], b = s->triangles[t + 1], c = s->triangles[t + 2];
                    volume += places[a].dot(places[b].cross(places[c]));
                    pulls[a] = pulls[a] + places[b].cross(places[c]);
                    pulls[b] = pulls[b] + places[c].cross(places[a]);
                    pulls[c] = pulls[c] + places[a].cross(places[b]);
                }
                volume /= 6;
                float sum = 0;
                for (u32 i = 0; i < count; i++)
                {
                    pulls[i] = pulls[i] * (1 / 6.0f);
                    sum += pulls[i].dot(pulls[i]);
                }
                if (sum > 1e-12f)
                {
                    const float lambda = (s->volume * s->pressure - volume) / sum;
                    for (u32 i = 0; i < count; i++)
                    {
                        places[i] = places[i] + pulls[i] * lambda;
                    }
                }

                // Back toward its own shape, as it is turned now.
                Vec3 middle;
                for (u32 i = 0; i < count; i++)
                {
                    middle = middle + places[i];
                }
                middle = middle * (1 / static_cast<float>(count));
                Vec3 stretch[3] = {};
                for (u32 i = 0; i < count; i++)
                {
                    const Vec3 d = places[i] - middle;
                    const Vec3& r = s->rests[i];
                    stretch[0] = stretch[0] + d * r.x;
                    stretch[1] = stretch[1] + d * r.y;
                    stretch[2] = stretch[2] + d * r.z;
                }
                nearestTurn(stretch, s->turn);
                s->middle = middle;
                const float shaped = s->stiffness * s->stiffness * 0.3f + 0.004f;
                for (u32 i = 0; i < count; i++)
                {
                    const Vec3 goal = middle + s->turn.rotate(s->rests[i]);
                    places[i] = places[i] + (goal - places[i]) * shaped;
                }
            }

            // Out of what is solid, the land and each other, sliding less along it; what moves is pushed back.
            for (SoftBody* s : m_softs)
            {
                Vec3* places = s->places.begin();
                Vec3* befores = s->befores.begin();
                const u32 count = s->places.count();
                const auto rub = [&](u32 i, const Vec3& n)
                {
                    const Vec3 v = places[i] - befores[i];
                    befores[i] = befores[i] + (v - n * n.dot(v)) * 0.5f;
                };
                for (u32 i = 0; i < count; i++)
                {
                    for (const touch::Touchable& solid : s->solids)
                    {
                        Vec3 n;
                        float depth;
                        if (touch::outOf(solid, places[i], kThick, n, depth))
                        {
                            float share = 1;
                            if (solid.body != kNone)
                            {
                                Body3& b = m_bodies[solid.body];
                                share = b.mass / (b.mass + s->pointMass);
                                b.velocity = b.velocity - n * (depth * (1 - share) / step);
                                b.still = 0;
                            }
                            places[i] = places[i] + n * (depth * share);
                            rub(i, n);
                        }
                    }
                    if (s->ground)
                    {
                        const float h = heightAt(places[i].x, places[i].z);
                        if (h > -9e5f && places[i].y < h + kThick && places[i].y > h - 1)
                        {
                            places[i].y = h + kThick;
                            rub(i, normalAt(places[i].x, places[i].z));
                        }
                    }
                }
                // Other soft things, each as its own shape turned as it is now.
                for (SoftBody* o : m_softs)
                {
                    const Vec3 apart = o->middle - s->middle;
                    const float near = o->reach * 1.3f + s->reach * 1.3f;
                    if (o == s || apart.dot(apart) > near * near)
                    {
                        continue;
                    }
                    const Quat back = o->turn.conjugate();
                    const float share = o->mass / (o->mass + s->pointMass);
                    Vec3 shift;
                    for (u32 i = 0; i < count; i++)
                    {
                        const Vec3 l = back.rotate(places[i] - o->middle);
                        Vec3 n;
                        float depth = 0;
                        if (o->ball)
                        {
                            const Vec3 e(l.x / o->half.x, l.y / o->half.y, l.z / o->half.z);
                            const float d = e.length();
                            if (d >= 1 || d < 1e-5f)
                            {
                                continue;
                            }
                            const Vec3 g(e.x / o->half.x, e.y / o->half.y, e.z / o->half.z);
                            n = o->turn.rotate(g.normalized());
                            depth = l.length() * (1 / d - 1);
                        }
                        else
                        {
                            const touch::Touchable box = { Shape3::Box, o->middle, { o->turn.rotate({ 1, 0, 0 }), o->turn.rotate({ 0, 1, 0 }), o->turn.rotate({ 0, 0, 1 }) }, o->half, kNone };
                            if (!touch::outOf(box, places[i], 0, n, depth))
                            {
                                continue;
                            }
                        }
                        // Halfway: the other does the same for its points in this.
                        depth *= 0.5f;
                        places[i] = places[i] + n * (depth * share);
                        shift = shift - n * (depth * (1 - share));
                        rub(i, n);
                    }
                    if (shift.dot(shift) > 0)
                    {
                        for (Vec3& p : o->places)
                        {
                            p = p + shift;
                        }
                    }
                }
            }
        }

        // What moves doesn't go through: its points alone are too light to stop it, and slide apart round it. A body
        // whose middle has sunk into the shape, as it is turned now, by more than half its own size is sent back out,
        // and the soft body the other way, as much as their masses say.
        for (SoftBody* s : m_softs)
        {
            const Quat back = s->turn.conjugate();
            for (const touch::Touchable& solid : s->solids)
            {
                if (solid.body == kNone)
                {
                    continue;
                }
                Body3& b = m_bodies[solid.body];
                const bool round = solid.shape == Shape3::Sphere || solid.shape == Shape3::Capsule;
                const float margin = (round ? solid.half.x : fminf(fminf(solid.half.x, solid.half.y), solid.half.z)) * 0.5f;
                const Vec3 l = back.rotate(solid.place - s->middle);
                Vec3 n;
                float depth = 0;
                if (s->ball)
                {
                    const Vec3 e(l.x / s->half.x, l.y / s->half.y, l.z / s->half.z);
                    const float d = e.length(), length = l.length();
                    if (d < 1e-5f)
                    {
                        n = { 0, 1, 0 };
                        depth = s->half.y + margin;
                    }
                    else
                    {
                        depth = length / d + margin - length;
                        n = Vec3(e.x / s->half.x, e.y / s->half.y, e.z / s->half.z).normalized();
                    }
                }
                else
                {
                    const touch::Touchable box = { Shape3::Box, {}, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }, s->half, kNone };
                    if (!touch::outOf(box, l, margin, n, depth))
                    {
                        continue;
                    }
                }
                if (depth <= 0)
                {
                    continue;
                }
                n = s->turn.rotate(n);
                // Out over a few frames, stopped going in.
                const float into = b.velocity.dot(n), wanted = depth / dt * 0.4f;
                if (into >= wanted)
                {
                    continue;
                }
                const float change = wanted - into;
                b.velocity = b.velocity + n * change;
                b.still = 0;
                const Vec3 given = n * (change * b.mass / s->mass * s->step);
                for (Vec3& before : s->befores)
                {
                    before = before + given;
                }
            }
        }

        // Into each mesh, about its entity, which it moves to its middle and turns as it is turned.
        for (SoftBody* s : m_softs)
        {
            if (s->moves)
            {
                if (Spatial* spatial = getSpatial(s->owner))
                {
                    spatial->place = s->placed = s->middle;
                    spatial->turn = s->turned = s->turn;
                }
            }
            Mat4 world;
            if (!clothFrame(s->owner, world) || s->mesh->data.vertices.count() != s->points.count())
            {
                continue;
            }
            const Mat4 back = world.inverse();
            const u32 count = s->places.count();
            Vec3* normals = s->normals.begin();
            for (u32 i = 0; i < count; i++)
            {
                normals[i] = {};
            }
            for (u32 t = 0; t + 2 < s->triangles.count(); t += 3)
            {
                const u16 a = s->triangles[t], b = s->triangles[t + 1], c = s->triangles[t + 2];
                const Vec3 n = (s->places[b] - s->places[a]).cross(s->places[c] - s->places[a]);
                normals[a] = normals[a] + n;
                normals[b] = normals[b] + n;
                normals[c] = normals[c] + n;
            }
            for (u32 i = 0; i < count; i++)
            {
                const Vec3 n = back.transformDirection(normals[i]);
                const float length = n.length();
                normals[i] = length > 1e-12f ? n * (1 / length) : Vec3(0, 1, 0);
            }
            for (u32 i = 0; i < s->points.count(); i++)
            {
                const u16 p = s->points[i];
                const Vec3 v = back.transformPoint(s->places[p]);
                gpu::MeshVertex& m = s->mesh->data.vertices[i];
                m.x = v.x;
                m.y = v.y;
                m.z = v.z;
                m.nx = normals[p].x;
                m.ny = normals[p].y;
                m.nz = normals[p].z;
            }
            s->mesh->moved = true;
        }
    }
}
