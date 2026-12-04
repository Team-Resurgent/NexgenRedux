#include "scene/space.h"
#include "base/math.h"
#include "scene/world.h"

#include <math.h>
#include <string.h>

// Cloth: a sheet of points, each kept so far from those beside it, falling, blown by the wind, held by pins and pushed out
// of what is solid. Points and sticks, moved as they were moving (Verlet), the sticks made right a few times a step.
namespace nx
{
    namespace
    {
#if defined(NX_GPU_D3D8)
        constexpr u32 kSubsteps = 1;   // the original Xbox
        constexpr u32 kIterations = 4;
#else
        constexpr u32 kSubsteps = 2;
        constexpr u32 kIterations = 5;
#endif
        constexpr float kThick = 0.045f;   // how far it keeps from what it touches
        constexpr u32 kMostPoints = 64 * 64;

        // What it may touch, this step.
        struct Touchable
        {
            Shape3 shape;
            Vec3 place, axes[3], half;
            u32 body;          // that moves, or kNone
        };

        // Two points made so far apart, each by as much as it can move.
        inline void stick(Vec3& a, Vec3& b, float freeA, float freeB, float length, float stiffness)
        {
            const Vec3 d = b - a;
            const float now = d.dot(d);
            const float both = freeA + freeB;
            if (both <= 0 || now < 1e-12f)
            {
                return;
            }
            const float distance = squareRoot(now);
            const Vec3 by = d * ((distance - length) / (distance * both) * stiffness);
            a = a + by * freeA;
            b = b - by * freeB;
        }

        // Out of a shape, if it is in it: which way, and by how much. False if it isn't.
        bool outOf(const Touchable& s, const Vec3& p, Vec3& normal, float& depth)
        {
            if (s.shape == Shape3::Sphere || s.shape == Shape3::Capsule)
            {
                Vec3 centre = s.place;
                if (s.shape == Shape3::Capsule)
                {
                    const float reach = fmaxf(0, s.half.y - s.half.x);
                    const float along = fmaxf(-reach, fminf(reach, (p - s.place).dot(s.axes[1])));
                    centre = s.place + s.axes[1] * along;
                }
                const Vec3 d = p - centre;
                const float radius = s.half.x + kThick, square = d.dot(d);
                if (square >= radius * radius)
                {
                    return false;
                }
                const float distance = squareRoot(square);
                normal = distance > 1e-6f ? d * (1 / distance) : Vec3(0, 1, 0);
                depth = radius - distance;
                return true;
            }
            // Boxes, and what is drawn or made of hulls, as the box around it.
            const Vec3 d = p - s.place;
            float least = 1e9f;
            for (u32 i = 0; i < 3; i++)
            {
                const float along = d.dot(s.axes[i]);
                const float half = (i == 0 ? s.half.x : i == 1 ? s.half.y : s.half.z) + kThick;
                const float in = half - (along < 0 ? -along : along);
                if (in <= 0)
                {
                    return false;
                }
                if (in < least)
                {
                    least = in;
                    normal = along >= 0 ? s.axes[i] : -s.axes[i];
                }
            }
            depth = least;
            return true;
        }
    }

    Space::Cloth* Space::findCloth(u32 id)
    {
        for (Cloth& c : m_cloths)
        {
            if (c.owner == id)
            {
                return &c;
            }
        }
        return nullptr;
    }

    bool Space::isCloth(u32 id) const { return const_cast<Space*>(this)->findCloth(id) != nullptr; }

    // Where an entity is in the world, worked out now.
    bool Space::clothFrame(u32 id, Mat4& world)
    {
        const World::Entity* e = m_world.find(id);
        if (e == nullptr || !e->live || e->parts3[0] == kNone)
        {
            return false;
        }
        u32 chain[16], count = 0;
        for (u32 at = static_cast<u32>(e - m_world.m_entities.begin()); at != kNone && count < 16; at = m_world.m_entities[at].parent)
        {
            chain[count++] = at;
        }
        while (count)
        {
            transform(chain[--count]);
        }
        world = m_spatials[e->parts3[0]].world;
        return true;
    }

    void Space::removeCloth(u32 index)
    {
        Cloth& c = m_cloths[index];
        const u32 first = c.first, count = c.columns * c.rows, owner = c.owner;
        if (c.mesh)
        {
            c.mesh->release();
        }
        // Its points go, and those after them close up.
        const u32 after = m_clothPoints.count() - first - count;
        if (after)
        {
            memmove(static_cast<void*>(&m_clothPoints[first]), &m_clothPoints[first + count], sizeof(ClothPoint) * after);
        }
        m_clothPoints.resize(m_clothPoints.count() - count);
        for (Cloth& other : m_cloths)
        {
            other.first -= other.first > first ? count : 0;
        }
        for (u32 i = m_clothPins.count(); i-- > 0;)
        {
            if (m_clothPins[i].cloth == owner)
            {
                m_clothPins.swapRemove(i);
            }
        }
        m_cloths.swapRemove(index);
    }

    bool Space::cloth(u32 id, u32 columns, u32 rows, float width, float height, const char* pins, float weight)
    {
        columns = columns < 2 ? 2 : columns > 64 ? 64 : columns;
        rows = rows < 2 ? 2 : rows > 64 ? 64 : rows;
        Mat4 world;
        if (!clothFrame(id, world) || m_solids == nullptr || m_clothPoints.count() + columns * rows > kMostPoints)
        {
            return false;
        }
        if (Cloth* was = findCloth(id))
        {
            removeCloth(static_cast<u32>(was - m_cloths.begin()));
        }
        CustomMesh* mesh = create<CustomMesh>(MemTag::General);
        if (mesh == nullptr || !m_clothPoints.reserve(m_clothPoints.count() + columns * rows))
        {
            if (mesh)
            {
                mesh->release();
            }
            return false;
        }
        mesh->device = m_solids->device();
        Cloth c = {};
        c.owner = id;
        c.columns = columns;
        c.rows = rows;
        c.first = m_clothPoints.count();
        c.across = fmaxf(width, 0.01f) / static_cast<float>(columns - 1);
        c.down = fmaxf(height, 0.01f) / static_cast<float>(rows - 1);
        c.weight = weight > 0.01f ? weight : 0.01f;
        c.mesh = mesh;
        // Hanging from where the entity is, across its x and down its y, the sheet's front facing its +z.
        const gpu::Color white = { 1, 1, 1, 1 };
        for (u32 r = 0; r < rows; r++)
        {
            for (u32 k = 0; k < columns; k++)
            {
                const Vec3 local(static_cast<float>(k) * c.across - width * 0.5f, -static_cast<float>(r) * c.down, 0);
                const Vec3 p = world.transformPoint(local);
                m_clothPoints.push({ p, p, false });
                mesh->data.vertex(local, { 0, 0, 1 }, white, static_cast<float>(k) / static_cast<float>(columns - 1), static_cast<float>(r) / static_cast<float>(rows - 1));
            }
        }
        for (u32 r = 0; r + 1 < rows; r++)
        {
            for (u32 k = 0; k + 1 < columns; k++)
            {
                const u32 a = r * columns + k, b = a + 1, d = a + columns, e = d + 1;
                mesh->data.triangle(a, d, b);
                mesh->data.triangle(b, d, e);
            }
        }
        m_cloths.push(c);
        setCustom(id, mesh);
        if (Appearance* a = appearance(id))
        {
            a->twoSided = true;
        }
        const bool top = strcmp(pins, "top") == 0, left = strcmp(pins, "left") == 0, corners = strcmp(pins, "corners") == 0;
        for (u32 r = 0; r < rows; r++)
        {
            for (u32 k = 0; k < columns; k++)
            {
                if ((top && r == 0) || (left && k == 0) || (corners && r == 0 && (k == 0 || k == columns - 1)))
                {
                    pinCloth(id, k, r, 0, true);
                }
            }
        }
        return true;
    }

    bool Space::pinCloth(u32 id, u32 column, u32 row, u32 to, bool on)
    {
        Cloth* c = findCloth(id);
        if (c == nullptr || column >= c->columns || row >= c->rows)
        {
            return false;
        }
        const u32 point = row * c->columns + column;
        for (u32 i = m_clothPins.count(); i-- > 0;)
        {
            if (m_clothPins[i].cloth == id && m_clothPins[i].point == point)
            {
                m_clothPins.swapRemove(i);
            }
        }
        ClothPoint& p = m_clothPoints[c->first + point];
        p.pinned = false;
        if (!on)
        {
            return true;
        }
        to = to ? to : id;
        Mat4 world;
        if (!clothFrame(to, world))
        {
            return false;
        }
        p.pinned = true;
        m_clothPins.push({ id, point, to, world.inverse().transformPoint(p.place) });
        return true;
    }

    void Space::moveCloths(float dt)
    {
        if (dt <= 0)
        {
            return;
        }
        dt = fminf(dt, 1 / 30.0f);
        // Those whose entity has gone, go.
        for (u32 i = m_cloths.count(); i-- > 0;)
        {
            const World::Entity* e = m_world.find(m_cloths[i].owner);
            if (e == nullptr || !e->live || e->dying)
            {
                removeCloth(i);
            }
        }
        // Pins hold their points where their entities have taken them; those whose entity has gone let go.
        for (u32 i = m_clothPins.count(); i-- > 0;)
        {
            ClothPin& pin = m_clothPins[i];
            Cloth* c = findCloth(pin.cloth);
            Mat4 world;
            if (c == nullptr)
            {
                m_clothPins.swapRemove(i);
                continue;
            }
            ClothPoint& p = m_clothPoints[c->first + pin.point];
            if (!clothFrame(pin.to, world))
            {
                p.pinned = false;
                m_clothPins.swapRemove(i);
                continue;
            }
            p.place = p.before = world.transformPoint(pin.local);
        }

        // The wind, as it gusts: 1 is a breeze, some metres a second.
        const float gust = 0.75f + 0.25f * sinf(m_time * 1.7f) + 0.15f * sinf(m_time * 4.3f + 1);
        const Vec3 wind = m_wind * (5 * gust);
        const float step = dt / static_cast<float>(kSubsteps);
        GrowArray<Touchable, MemTag::General> solids;
        GrowArray<Vec3, MemTag::General> normals;

        for (Cloth& c : m_cloths)
        {
            ClothPoint* points = &m_clothPoints[c.first];
            const u32 columns = c.columns, rows = c.rows, count = columns * rows;
            const float diagonal = squareRoot(c.across * c.across + c.down * c.down);
            const float pointMass = c.weight * c.across * c.down;
            // Air pushes on it as it faces the wind, more the lighter it is.
            const float air = 0.4f / c.weight;

            // What is near enough to touch.
            Vec3 low = points[0].place, high = low;
            for (u32 i = 1; i < count; i++)
            {
                const Vec3& q = points[i].place;
                low = Vec3(q.x < low.x ? q.x : low.x, q.y < low.y ? q.y : low.y, q.z < low.z ? q.z : low.z);
                high = Vec3(q.x > high.x ? q.x : high.x, q.y > high.y ? q.y : high.y, q.z > high.z ? q.z : high.z);
            }
            const Vec3 margin = Vec3(1, 1, 1) * (0.5f + kThick);
            low = low - margin;
            high = high + margin;
            solids.clear();
            const World::Entity* own = m_world.find(c.owner);
            const u32 ownIndex = own ? static_cast<u32>(own - m_world.m_entities.begin()) : kNone;
            for (const Collider3& k : m_colliders)
            {
                const u32 body = m_world.m_entities[k.owner].parts3[4];
                const bool moves = body != kNone && (m_bodies[body].mass > 0 || m_bodies[body].walker);
                if (k.owner == ownIndex || (!k.wall && !moves) || !visibleCollider(k))
                {
                    continue;
                }
                refresh(k);
                if (k.at.x + k.reach.x < low.x || k.at.x - k.reach.x > high.x || k.at.y + k.reach.y < low.y || k.at.y - k.reach.y > high.y ||
                    k.at.z + k.reach.z < low.z || k.at.z - k.reach.z > high.z)
                {
                    continue;
                }
                const Shape3 shape = k.shape == Shape3::Sphere || k.shape == Shape3::Capsule ? k.shape : Shape3::Box;
                solids.push({ shape, k.at, { k.axes[0], k.axes[1], k.axes[2] }, k.halves, moves && m_bodies[body].mass > 0 ? body : kNone });
            }
            const bool ground = heightAt(low.x, low.z) > -9e5f || heightAt(high.x, high.z) > -9e5f || m_landOn;

            // Which way each point faces, for the wind.
            normals.clear();
            normals.reserve(count);
            for (u32 r = 0; r < rows; r++)
            {
                for (u32 k = 0; k < columns; k++)
                {
                    const Vec3 across = points[r * columns + (k + 1 < columns ? k + 1 : k)].place - points[r * columns + (k ? k - 1 : k)].place;
                    const Vec3 down = points[(r + 1 < rows ? r + 1 : r) * columns + k].place - points[(r ? r - 1 : r) * columns + k].place;
                    const Vec3 n = down.cross(across);
                    const float length = n.length();
                    normals.push(length > 1e-8f ? n * (1 / length) : Vec3(0, 0, 1));
                }
            }

            for (u32 s = 0; s < kSubsteps; s++)
            {
                // Moved on as each was moving, pulled down and blown.
                for (u32 i = 0; i < count; i++)
                {
                    ClothPoint& p = points[i];
                    if (p.pinned)
                    {
                        continue;
                    }
                    const Vec3 velocity = (p.place - p.before) * (1 / step);
                    const Vec3 rel = wind - velocity;
                    const Vec3 push = normals[i] * (normals[i].dot(rel) * air) + rel * (air * 0.1f);
                    const Vec3 moved = (p.place - p.before) * 0.995f + (m_gravity + push) * (step * step);
                    p.before = p.place;
                    p.place = p.place + moved;
                }
                // The sticks: beside, across the squares and two along, more and more loosely.
                for (u32 it = 0; it < kIterations; it++)
                {
                    for (u32 r = 0; r < rows; r++)
                    {
                        for (u32 k = 0; k < columns; k++)
                        {
                            ClothPoint& a = points[r * columns + k];
                            const float fa = a.pinned ? 0.0f : 1.0f;
                            const auto with = [&](u32 r2, u32 k2, float length, float stiffness)
                            {
                                ClothPoint& b = points[r2 * columns + k2];
                                stick(a.place, b.place, fa, b.pinned ? 0.0f : 1.0f, length, stiffness);
                            };
                            if (k + 1 < columns)
                            {
                                with(r, k + 1, c.across, 1);
                            }
                            if (r + 1 < rows)
                            {
                                with(r + 1, k, c.down, 1);
                                if (k + 1 < columns)
                                {
                                    with(r + 1, k + 1, diagonal, 0.5f);
                                }
                                if (k > 0)
                                {
                                    with(r + 1, k - 1, diagonal, 0.5f);
                                }
                            }
                            if (k + 2 < columns)
                            {
                                with(r, k + 2, c.across * 2, 0.15f);
                            }
                            if (r + 2 < rows)
                            {
                                with(r + 2, k, c.down * 2, 0.15f);
                            }
                        }
                    }
                }
                // Out of what is solid, sliding a little less along it; what moves is pushed back.
                for (u32 i = 0; i < count; i++)
                {
                    ClothPoint& p = points[i];
                    if (p.pinned)
                    {
                        continue;
                    }
                    const auto rub = [&](const Vec3& n)
                    {
                        const Vec3 v = p.place - p.before;
                        p.before = p.before + (v - n * n.dot(v)) * 0.4f;
                    };
                    for (const Touchable& solid : solids)
                    {
                        Vec3 n;
                        float depth;
                        if (outOf(solid, p.place, n, depth))
                        {
                            p.place = p.place + n * depth;
                            rub(n);
                            if (solid.body != kNone)
                            {
                                Body3& b = m_bodies[solid.body];
                                b.velocity = b.velocity - n * (depth / step * pointMass / b.mass);
                                b.still = 0;
                            }
                        }
                    }
                    if (ground)
                    {
                        const float h = heightAt(p.place.x, p.place.z);
                        if (h > -9e5f && p.place.y < h + kThick && p.place.y > h - 1)
                        {
                            p.place.y = h + kThick;
                            rub(normalAt(p.place.x, p.place.z));
                        }
                    }
                }
                // The middle of each square as well, so that an edge or a ball doesn't come through between the points:
                // if it is in something, its four corners are pushed out together.
                if (solids.count())
                {
                    for (u32 r = 0; r + 1 < rows; r++)
                    {
                        for (u32 k = 0; k + 1 < columns; k++)
                        {
                            ClothPoint* corner[4] = { &points[r * columns + k], &points[r * columns + k + 1], &points[(r + 1) * columns + k], &points[(r + 1) * columns + k + 1] };
                            const Vec3 middle = (corner[0]->place + corner[1]->place + corner[2]->place + corner[3]->place) * 0.25f;
                            for (const Touchable& solid : solids)
                            {
                                Vec3 n;
                                float depth;
                                if (!outOf(solid, middle, n, depth))
                                {
                                    continue;
                                }
                                for (ClothPoint* q : corner)
                                {
                                    if (!q->pinned)
                                    {
                                        q->place = q->place + n * depth;
                                    }
                                }
                                if (solid.body != kNone)
                                {
                                    Body3& b = m_bodies[solid.body];
                                    b.velocity = b.velocity - n * (depth / step * pointMass * 4 / b.mass);
                                    b.still = 0;
                                }
                            }
                        }
                    }
                }
            }

            // Into its mesh, in its entity's own space.
            Mat4 world;
            if (!clothFrame(c.owner, world) || c.mesh->data.vertices.count() != count)
            {
                continue;
            }
            const Mat4 back = world.inverse();
            for (u32 i = 0; i < count; i++)
            {
                const Vec3 v = back.transformPoint(points[i].place);
                gpu::MeshVertex& m = c.mesh->data.vertices[i];
                m.x = v.x;
                m.y = v.y;
                m.z = v.z;
            }
            c.mesh->data.computeNormals();
            c.mesh->moved = true;
        }
    }
}
