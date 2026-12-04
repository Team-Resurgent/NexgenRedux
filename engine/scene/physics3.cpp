#include "scene/space.h"
#include "base/math.h"
#include "scene/hulls.h"
#include "scene/solver_common.h"
#include "scene/world.h"

#include <algorithm>
#include <math.h>
#include <string.h>

// What moves in space: rigid bodies, which push, turn and stack, and walkers, which slide along things.
namespace nx
{
    namespace
    {
        constexpr u32 kSubsteps = 2;
        constexpr u32 kIterations = 8;
        constexpr float kSlop = 0.005f;
        constexpr float kMargin = 0.01f;    // contacts are made a little before touching
        constexpr float kStep = 0.45f;      // a walker steps up this much
        constexpr float kSteepest = 0.65f;  // the cosine of the steepest slope that can be stood on
        constexpr float kStillSpeed = 0.12f;
        constexpr float kStillTime = 0.6f;

        float axis(const Vec3& v, u32 i)
        {
            return i == 0 ? v.x : i == 1 ? v.y : v.z;
        }

        Vec3 absolute(const Vec3& v)
        {
            return { fabsf(v.x), fabsf(v.y), fabsf(v.z) };
        }

        Vec3 times(const Vec3& a, const Vec3& b)
        {
            return { a.x * b.x, a.y * b.y, a.z * b.z };
        }

        // One over something, or nothing for nothing: a body of no size doesn't turn, rather than turning infinitely.
        float oneOver(float v)
        {
            return v > 1e-12f ? 1 / v : 0;
        }

        Vec3 alongSegment(const Vec3& a, const Vec3& b, const Vec3& p)
        {
            const Vec3 d = b - a;
            const float length = d.dot(d);
            return a + d * (length > 1e-9f ? clampFloat((p - a).dot(d) / length, 0, 1) : 0);
        }

        // Two directions across one.
        void across(const Vec3& n, Vec3& a, Vec3& b)
        {
            a = (fabsf(n.x) > 0.7f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).cross(n).normalized();
            b = n.cross(a);
        }
    }

    // Where a collider is, with what it is part of.
    void Space::place(const Collider3& c, Vec3& middle, Quat& turn, Vec3& half) const
    {
        u32 at = c.owner;
        Vec3 size(1, 1, 1);
        turn = Quat();
        while (at != kNone)
        {
            const World::Entity& e = m_world.m_entities[at];
            if (e.parts3[0] != kNone)
            {
                const Spatial& s = m_spatials[e.parts3[0]];
                turn = s.turn * turn;
                size = times(size, s.size);
            }
            at = e.parent;
        }
        size = absolute(size);
        half = times(c.half, size);
        if (c.shape == Shape3::Sphere)
        {
            half.x = c.half.x * fmaxf(size.x, fmaxf(size.y, size.z));
        }
        else if (c.shape == Shape3::Capsule)
        {
            half.x = c.half.x * fmaxf(size.x, size.z);
            half.y = fmaxf(half.y, half.x);
        }
        Vec3 from = c.middle;
        if (c.shape == Shape3::Shell && c.model)
        {
            half = times((c.model->high - c.model->low) * 0.5f, size);
            from = (c.model->low + c.model->high) * 0.5f;
        }
        else if (c.shape == Shape3::Hull && c.hulls)
        {
            half = times((c.hulls->high - c.hulls->low) * 0.5f, size);
            from = (c.hulls->low + c.hulls->high) * 0.5f;
        }
        // Never quite nothing, even shrunk to nothing: what has no size can't be touched or turned.
        half = Vec3(fmaxf(half.x, 1e-4f), fmaxf(half.y, 1e-4f), fmaxf(half.z, 1e-4f));
        middle = m_spatials[m_world.m_entities[c.owner].parts3[0]].world.transformPoint(from);
    }

    void Space::makeRigid(const Collider3& c, Rigid& r) const
    {
        refresh(c);
        r = {};
        r.entity = c.owner;
        r.body = kNone;
        r.shape = c.shape;
        r.place = c.at;
        r.turn = c.turn;
        r.half = c.halves;
        r.friction = 0.6f;
        r.axes[0] = c.axes[0];
        r.axes[1] = c.axes[1];
        r.axes[2] = c.axes[2];
        r.model = c.model;
        r.hulls = c.hulls;
        r.size = c.size;
        r.together = c.together;
        r.low = c.at - c.reach;
        r.high = c.at + c.reach;
    }

    // What it looks like, if that has arrived and doesn't bend.
    const ModelData* Space::shellModel(u32 owner) const
    {
        const u32 part = m_world.m_entities[owner].parts3[1];
        const Asset* model = part != kNone ? m_appearances[part].model : nullptr;
        const ModelData* data = model ? model->model : nullptr;
        return data && data->weights.count() == 0 ? data : nullptr;
    }

    // Works out where a collider is, if it isn't known already.
    void Space::refresh(const Collider3& collider) const
    {
        Collider3& c = const_cast<Collider3&>(collider);
        const u32 version = m_spatials[m_world.m_entities[c.owner].parts3[0]].version;
        const ModelData* model = c.shape == Shape3::Shell ? shellModel(c.owner) : nullptr;
        const HullSet* hulls = nullptr;
        if (c.shape == Shape3::Hull)
        {
            // Made again when what it looks like changes: another model, mesh or shape, or its mesh made again (or, if
            // they follow it, its vertices moved: each step they do, which costs).
            const void* source = nullptr;
            u32 edition = 0;
            hullSource(c.owner, c.hullFollows, source, edition);
            hulls = c.hulls && c.hullSource == source && c.hullEdition == edition ? c.hulls : hullsFor(c.owner, c.hullPoints, c.hullPieces, c.hullFollows);
            c.hullSource = source;
            c.hullEdition = edition;
        }
        if (c.version == version && c.model == model && c.hulls == hulls)
        {
            return;
        }
        c.model = model;
        c.hulls = hulls;
        Rigid r = {};
        r.shape = c.shape;
        place(c, r.place, r.turn, r.half);
        shapeRigid(r);
        c.version = version;
        c.at = r.place;
        c.turn = r.turn;
        c.halves = r.half;
        c.reach = r.high - r.place;
        c.axes[0] = r.axes[0];
        c.axes[1] = r.axes[1];
        c.axes[2] = r.axes[2];
        c.size = { 1, 1, 1 };
        if (model)
        {
            const Vec3 half = (model->high - model->low) * 0.5f;
            c.size = { half.x > 1e-5f ? r.half.x / half.x : 1, half.y > 1e-5f ? r.half.y / half.y : 1, half.z > 1e-5f ? r.half.z / half.z : 1 };
        }
        else if (hulls)
        {
            const Vec3 half = (hulls->high - hulls->low) * 0.5f;
            c.size = { half.x > 1e-5f ? r.half.x / half.x : 1, half.y > 1e-5f ? r.half.y / half.y : 1, half.z > 1e-5f ? r.half.z / half.z : 1 };
        }
    }

    void Space::shapeRigid(Rigid& r)
    {
        r.axes[0] = r.turn.rotate({ 1, 0, 0 });
        r.axes[1] = r.turn.rotate({ 0, 1, 0 });
        r.axes[2] = r.turn.rotate({ 0, 0, 1 });
        Vec3 reach;
        if (r.shape == Shape3::Sphere)
        {
            reach = Vec3(1, 1, 1) * r.half.x;
        }
        else if (r.shape == Shape3::Box || r.shape == Shape3::Shell || r.shape == Shape3::Hull)
        {
            reach = absolute(r.axes[0]) * r.half.x + absolute(r.axes[1]) * r.half.y + absolute(r.axes[2]) * r.half.z;
        }
        else
        {
            reach = absolute(r.axes[1]) * (r.half.y - r.half.x) + Vec3(1, 1, 1) * r.half.x;
        }
        reach = reach + Vec3(kMargin, kMargin, kMargin);
        r.low = r.place - reach;
        r.high = r.place + reach;
    }

    void Space::addRigid(const Collider3& c, u32 body)
    {
        Rigid r;
        makeRigid(c, r);
        if (body != kNone)
        {
            const Body3& b = m_bodies[body];
            r.body = body;
            r.velocity = b.velocity;
            r.spin = b.spin;
            r.friction = b.friction;
            r.bounce = b.bounce;
            // What moves is solid.
            r.shape = r.shape == Shape3::Shell ? Shape3::Box : r.shape;
            if (b.walker)
            {
                r.inverseMass = 1 / (b.mass > 0 ? b.mass : 80);
                r.friction = 0;
            }
            else if (b.mass > 0)
            {
                r.inverseMass = 1 / b.mass;
                Vec3 square(r.half.x, r.half.x, r.half.x);
                if (r.shape == Shape3::Sphere)
                {
                    square = square * r.half.x;
                    r.inverseInertia = Vec3(1, 1, 1) * oneOver(0.4f * b.mass * square.x);
                }
                else
                {
                    square = r.shape == Shape3::Box || r.shape == Shape3::Hull ? times(r.half, r.half) : Vec3(r.half.x * r.half.x * 0.8f, r.half.y * r.half.y * 0.8f, r.half.x * r.half.x * 0.8f);
                    const float third = b.mass / 3;
                    r.inverseInertia = { oneOver(third * (square.y + square.z)), oneOver(third * (square.x + square.z)), oneOver(third * (square.x + square.y)) };
                }
            }
        }
        m_rigid.push(r);
    }

    Vec3 Space::inertia(const Rigid& r, const Vec3& v)
    {
        return r.axes[0] * (r.inverseInertia.x * r.axes[0].dot(v)) + r.axes[1] * (r.inverseInertia.y * r.axes[1].dot(v)) + r.axes[2] * (r.inverseInertia.z * r.axes[2].dot(v));
    }

    // --- Touching: normals point from the first to the second ---

    u32 Space::touchBall(const Vec3& at, float radius, const Rigid& box, Contact& contact)
    {
        const Vec3 d = at - box.place;
        const Vec3 local(d.dot(box.axes[0]), d.dot(box.axes[1]), d.dot(box.axes[2]));
        const Vec3 near(clampFloat(local.x, -box.half.x, box.half.x), clampFloat(local.y, -box.half.y, box.half.y), clampFloat(local.z, -box.half.z, box.half.z));
        const Vec3 off = local - near;
        const float far = off.dot(off);
        Vec3 out;
        float depth = 0;
        Vec3 surface = near;
        if (far > 1e-10f)
        {
            const float length = squareRoot(far);
            depth = radius - length;
            if (depth < -kMargin)
            {
                return 0;
            }
            out = off / length;
        }
        else
        {
            // Inside: out through the nearest face.
            float least = 1e9f;
            u32 face = 0;
            for (u32 i = 0; i < 3; i++)
            {
                const float gap = axis(box.half, i) - fabsf(axis(local, i));
                if (gap < least)
                {
                    least = gap;
                    face = i;
                }
            }
            const float sign = axis(local, face) < 0 ? -1.0f : 1.0f;
            out = face == 0 ? Vec3(sign, 0, 0) : face == 1 ? Vec3(0, sign, 0) : Vec3(0, 0, sign);
            surface = near + out * least;
            depth = radius + least;
        }
        contact = {};
        contact.place = box.place + box.axes[0] * surface.x + box.axes[1] * surface.y + box.axes[2] * surface.z;
        contact.normal = -(box.axes[0] * out.x + box.axes[1] * out.y + box.axes[2] * out.z);
        contact.depth = depth;
        // On the edge of a face that could be stood on.
        u32 up = 0;
        for (u32 i = 1; i < 3; i++)
        {
            up = fabsf(box.axes[i].y) > fabsf(box.axes[up].y) ? i : up;
        }
        const float over = axis(local, up) * (box.axes[up].y < 0 ? -1.0f : 1.0f) - axis(box.half, up);
        contact.edge = fabsf(box.axes[up].y) > kSteepest && over > 0 && far > over * over * 1.0001f;
        return 1;
    }

    u32 Space::touchBalls(const Vec3& a, float ra, const Vec3& b, float rb, Contact& contact)
    {
        const Vec3 d = b - a;
        const float far = d.length();
        const float depth = ra + rb - far;
        if (depth < -kMargin)
        {
            return 0;
        }
        contact = {};
        contact.normal = far > 1e-6f ? d / far : Vec3(0, 1, 0);
        contact.place = a + contact.normal * (ra - depth * 0.5f);
        contact.depth = depth;
        return 1;
    }

    u32 Space::touchPair(const Rigid& a, const Rigid& b, Contact (&contacts)[4])
    {
        if (a.shape == Shape3::Hull || b.shape == Shape3::Hull)
        {
            const bool first = a.shape == Shape3::Hull;
            const Rigid& hull = first ? a : b;
            const Rigid& other = first ? b : a;
            u32 count;
            if (hull.hulls == nullptr && other.shape != Shape3::Hull && other.shape != Shape3::Shell)
            {
                // Until what it looks like has come, a box.
                Rigid box = hull;
                box.shape = Shape3::Box;
                return first ? touchPair(box, b, contacts) : touchPair(a, box, contacts);
            }
            count = other.shape == Shape3::Shell ? touchHullTriangles(hull, other, contacts) : touchHull(hull, other, contacts);
            if (!first)
            {
                for (u32 i = 0; i < count; i++)
                {
                    contacts[i].normal = -contacts[i].normal;
                }
            }
            return count;
        }
        if (a.shape == Shape3::Shell || b.shape == Shape3::Shell)
        {
            if (a.shape == b.shape)
            {
                return 0;
            }
            if (b.shape == Shape3::Shell)
            {
                return touchShell(a, b, contacts);
            }
            const u32 count = touchShell(b, a, contacts);
            for (u32 i = 0; i < count; i++)
            {
                contacts[i].normal = -contacts[i].normal;
            }
            return count;
        }
        if (a.shape == Shape3::Box && b.shape == Shape3::Box)
        {
            return touchBoxes(a, b, contacts);
        }
        if (a.shape == Shape3::Box || (a.shape == Shape3::Capsule && b.shape == Shape3::Sphere))
        {
            const u32 count = touchPair(b, a, contacts);
            for (u32 i = 0; i < count; i++)
            {
                contacts[i].normal = -contacts[i].normal;
            }
            return count;
        }
        if (a.shape == Shape3::Sphere)
        {
            if (b.shape == Shape3::Sphere)
            {
                return touchBalls(a.place, a.half.x, b.place, b.half.x, contacts[0]);
            }
            if (b.shape == Shape3::Box)
            {
                return touchBall(a.place, a.half.x, b, contacts[0]);
            }
            const Vec3 reach = b.axes[1] * (b.half.y - b.half.x);
            return touchBalls(a.place, a.half.x, alongSegment(b.place - reach, b.place + reach, a.place), b.half.x, contacts[0]);
        }
        // A capsule, with a box or another.
        const Vec3 reach = a.axes[1] * (a.half.y - a.half.x);
        const Vec3 ends[2] = { a.place - reach, a.place + reach };
        u32 count = 0;
        const auto add = [&](const Vec3& at)
        {
            Contact c;
            u32 found = 0;
            if (b.shape == Shape3::Box)
            {
                found = touchBall(at, a.half.x, b, c);
            }
            else
            {
                const Vec3 other = b.axes[1] * (b.half.y - b.half.x);
                found = touchBalls(at, a.half.x, alongSegment(b.place - other, b.place + other, at), b.half.x, c);
            }
            if (found && count < 4)
            {
                contacts[count++] = c;
            }
        };
        add(ends[0]);
        add(ends[1]);
        // Where between its ends it comes nearest.
        Vec3 at = a.place;
        for (u32 i = 0; i < 6; i++)
        {
            Vec3 near;
            if (b.shape == Shape3::Box)
            {
                const Vec3 d = at - b.place;
                near = b.place;
                for (u32 k = 0; k < 3; k++)
                {
                    near = near + b.axes[k] * clampFloat(d.dot(b.axes[k]), -axis(b.half, k), axis(b.half, k));
                }
            }
            else
            {
                const Vec3 other = b.axes[1] * (b.half.y - b.half.x);
                near = alongSegment(b.place - other, b.place + other, at);
            }
            at = alongSegment(ends[0], ends[1], near);
        }
        if ((at - ends[0]).length() > 0.1f * a.half.x && (at - ends[1]).length() > 0.1f * a.half.x)
        {
            add(at);
        }
        return count;
    }

    // Separating axes, then the face of one clipped by the sides of the other.
    u32 Space::touchBoxes(const Rigid& a, const Rigid& b, Contact (&contacts)[4])
    {
        const Vec3 d = b.place - a.place;
        float best = 1e9f;
        Vec3 normal;
        u32 kind = 0;
        const auto half = [](const Rigid& r, const Vec3& n) { return fabsf(r.axes[0].dot(n)) * r.half.x + fabsf(r.axes[1].dot(n)) * r.half.y + fabsf(r.axes[2].dot(n)) * r.half.z; };
        const auto test = [&](const Vec3& n, u32 which, float favour)
        {
            const float overlap = half(a, n) + half(b, n) - fabsf(d.dot(n));
            if (overlap < -kMargin)
            {
                return false;
            }
            if (overlap < best - favour)
            {
                best = overlap;
                normal = d.dot(n) < 0 ? -n : n;
                kind = which;
            }
            return true;
        };
        for (u32 i = 0; i < 3; i++)
        {
            if (!test(a.axes[i], i, 0))
            {
                return 0;
            }
        }
        for (u32 i = 0; i < 3; i++)
        {
            if (!test(b.axes[i], 3 + i, 0.002f))
            {
                return 0;
            }
        }
        for (u32 i = 0; i < 3; i++)
        {
            for (u32 k = 0; k < 3; k++)
            {
                const Vec3 cross = a.axes[i].cross(b.axes[k]);
                const float length = cross.length();
                // A face is steadier than an edge when there is little in it.
                if (length > 0.05f && !test(cross / length, 6 + i * 3 + k, 0.01f))
                {
                    return 0;
                }
            }
        }
        if (kind >= 6)
        {
            // Edge against edge: the nearest points of the two.
            const u32 i = (kind - 6) / 3, k = (kind - 6) % 3;
            Vec3 pa = a.place, pb = b.place;
            for (u32 n = 0; n < 3; n++)
            {
                if (n != i)
                {
                    pa = pa + a.axes[n] * (a.axes[n].dot(normal) > 0 ? axis(a.half, n) : -axis(a.half, n));
                }
                if (n != k)
                {
                    pb = pb + b.axes[n] * (b.axes[n].dot(normal) > 0 ? -axis(b.half, n) : axis(b.half, n));
                }
            }
            const Vec3 &u = a.axes[i], &v = b.axes[k], w = pa - pb;
            const float uv = u.dot(v), bottom = 1 - uv * uv;
            const float s = bottom > 1e-6f ? clampFloat((uv * v.dot(w) - u.dot(w)) / bottom, -axis(a.half, i), axis(a.half, i)) : 0;
            const float t = clampFloat(v.dot(w) + uv * s, -axis(b.half, k), axis(b.half, k));
            contacts[0] = {};
            contacts[0].place = (pa + u * s + pb + v * t) * 0.5f;
            contacts[0].normal = normal;
            contacts[0].depth = best;
            return 1;
        }
        // The face of one, and the face of the other that is most against it.
        const bool fromA = kind < 3;
        const Rigid& reference = fromA ? a : b;
        const Rigid& incident = fromA ? b : a;
        const u32 face = kind % 3;
        const Vec3 out = fromA ? normal : -normal;
        u32 other = 0;
        float most = 0;
        for (u32 i = 0; i < 3; i++)
        {
            const float n = fabsf(incident.axes[i].dot(out));
            if (n > most)
            {
                most = n;
                other = i;
            }
        }
        const float sign = incident.axes[other].dot(out) > 0 ? -1.0f : 1.0f;
        const u32 o1 = (other + 1) % 3, o2 = (other + 2) % 3;
        const Vec3 middle = incident.place + incident.axes[other] * (sign * axis(incident.half, other));
        const Vec3 e1 = incident.axes[o1] * axis(incident.half, o1), e2 = incident.axes[o2] * axis(incident.half, o2);
        Vec3 points[2][12];
        u32 count = 4, current = 0;
        points[0][0] = middle + e1 + e2;
        points[0][1] = middle - e1 + e2;
        points[0][2] = middle - e1 - e2;
        points[0][3] = middle + e1 - e2;
        for (u32 side = 0; side < 4; side++)
        {
            const u32 along = (face + 1 + side / 2) % 3;
            const Vec3 n = reference.axes[along] * (side % 2 ? -1.0f : 1.0f);
            const float limit = axis(reference.half, along);
            u32 kept = 0;
            for (u32 i = 0; i < count; i++)
            {
                const Vec3 &p = points[current][i], &q = points[current][(i + 1) % count];
                const float dp = (p - reference.place).dot(n) - limit, dq = (q - reference.place).dot(n) - limit;
                if (dp <= 0 && kept < 12)
                {
                    points[1 - current][kept++] = p;
                }
                if ((dp < 0) != (dq < 0) && dp != dq && kept < 12)
                {
                    points[1 - current][kept++] = p + (q - p) * (dp / (dp - dq));
                }
            }
            count = kept;
            current = 1 - current;
            if (count == 0)
            {
                return 0;
            }
        }
        Contact found[12];
        u32 total = 0;
        for (u32 i = 0; i < count; i++)
        {
            const Vec3& p = points[current][i];
            const float depth = axis(reference.half, face) - (p - reference.place).dot(out);
            if (depth > -kMargin)
            {
                found[total] = {};
                found[total].place = p + out * (depth * 0.5f);
                found[total].normal = normal;
                found[total++].depth = depth;
            }
        }
        // The deepest, and then those farthest from what has been taken.
        u32 taken = 0;
        while (taken < 4 && total)
        {
            u32 pick = 0;
            float score = -1;
            for (u32 i = 0; i < total; i++)
            {
                float s = found[i].depth + 1;
                if (taken)
                {
                    s = 1e9f;
                    for (u32 k = 0; k < taken; k++)
                    {
                        const Vec3 gap = found[i].place - contacts[k].place;
                        s = fminf(s, gap.dot(gap));
                    }
                }
                if (s > score)
                {
                    score = s;
                    pick = i;
                }
            }
            if (taken && score < 1e-5f)
            {
                break;
            }
            contacts[taken++] = found[pick];
            found[pick] = found[--total];
        }
        return taken;
    }

    u32 Space::touchHeights(const Rigid& a, Contact (&contacts)[4]) const
    {
        u32 count = 0;
        const auto add = [&](const Vec3& at, float radius)
        {
            const float height = heightAt(at.x, at.z);
            // With holes there is somewhere under the land, and it is no thicker than this.
            if (height < -9e5f || at.y - radius * 1.5f > height + 1 || (m_landEdits.anyHoles() && at.y < height - radius - 0.8f))
            {
                return;
            }
            const Vec3 n = normalAt(at.x, at.z);
            const float depth = radius - (at.y - height) * n.y;
            if (depth < -kMargin)
            {
                return;
            }
            Contact c = {};
            c.place = at - n * (radius - depth * 0.5f);
            c.normal = -n;
            c.depth = depth;
            solver::keepDeepest(contacts, count, c);
        };
        if (a.low.y > (hasLand() ? 1e5f : m_ground + 0.1f))
        {
            return 0;
        }
        if (a.shape == Shape3::Sphere)
        {
            add(a.place, a.half.x);
        }
        else if (a.shape == Shape3::Capsule)
        {
            const Vec3 reach = a.axes[1] * (a.half.y - a.half.x);
            add(a.place - reach, a.half.x);
            add(a.place + reach, a.half.x);
        }
        else if (a.shape == Shape3::Hull && a.hulls)
        {
            Vec3 corners[256];
            const u32 found = hullCorners(a, corners, 256);
            for (u32 i = 0; i < found; i++)
            {
                add(corners[i], 0);
            }
        }
        else
        {
            for (u32 i = 0; i < 8; i++)
            {
                add(a.place + a.axes[0] * (i & 1 ? a.half.x : -a.half.x) + a.axes[1] * (i & 2 ? a.half.y : -a.half.y) + a.axes[2] * (i & 4 ? a.half.z : -a.half.z), 0);
            }
        }
        return count;
    }

    bool Space::overlap(const Collider3& a, const Collider3& b) const
    {
        Rigid ra, rb;
        makeRigid(a, ra);
        makeRigid(b, rb);
        Contact contacts[4];
        const u32 count = touchPair(ra, rb, contacts);
        // Walls and what they stop rest exactly against each other: that is touching too.
        return count > 0;
    }

    bool Space::touching(u32 a, u32 b) const
    {
        Space& self = const_cast<Space&>(*this);
        const Collider3* ca = self.getCollider(a);
        const Collider3* cb = self.getCollider(b);
        return ca && cb && overlap(*ca, *cb);
    }

    bool Space::touchesSphere(const Collider3& c, const Vec3& at, float radius) const
    {
        Rigid ball = {}, r;
        makeRigid(c, r);
        ball.shape = Shape3::Sphere;
        ball.place = at;
        ball.half.x = radius;
        Contact contacts[4];
        return touchPair(ball, r, contacts) > 0;
    }

    bool Space::visibleCollider(const Collider3& c) const
    {
        const World::Entity& e = m_world.m_entities[c.owner];
        return e.live && !e.dying && e.parts3[0] != kNone && !c.off;
    }

    u32 Space::idOf(u32 index) const
    {
        return m_world.idOf(index);
    }

    void Space::collectPairs(GrowArray<u64>& pairs)
    {
        m_hitters.clear();
        for (u32 i = 0; i < m_colliders.count(); i++)
        {
            if (m_colliders[i].hits && visibleCollider(m_colliders[i]))
            {
                m_hitters.push(i);
            }
        }
        if (m_hitters.count() == 0)
        {
            return;
        }
        if (m_hitters.count() < 48)
        {
            // A few that want to know, among any number that don't.
            for (const u32 h : m_hitters)
            {
                const Collider3& ca = m_colliders[h];
                refresh(ca);
                const Vec3 low = ca.at - ca.reach, high = ca.at + ca.reach;
                for (u32 k = 0; k < m_colliders.count(); k++)
                {
                    const Collider3& cb = m_colliders[k];
                    // Two that both want to know are one pair.
                    if (k == h || !((ca.hits >> cb.group) & 1 || (cb.hits >> ca.group) & 1) || (cb.hits && k < h) || !visibleCollider(cb))
                    {
                        continue;
                    }
                    refresh(cb);
                    if (cb.at.x - cb.reach.x > high.x || cb.at.x + cb.reach.x < low.x || cb.at.y - cb.reach.y > high.y || cb.at.y + cb.reach.y < low.y || cb.at.z - cb.reach.z > high.z || cb.at.z + cb.reach.z < low.z || !overlap(ca, cb))
                    {
                        continue;
                    }
                    const u32 x = idOf(ca.owner), y = idOf(cb.owner);
                    pairs.push((static_cast<u64>(x < y ? x : y) << 32) | (x < y ? y : x));
                }
            }
            return;
        }
        m_boxes.clear();
        m_rigidOrder.clear();
        for (const Collider3& c : m_colliders)
        {
            Rigid r;
            makeRigid(c, r);
            m_rigidOrder.push(m_boxes.count());
            m_boxes.push({ r.low, r.high });
        }
        std::sort(m_rigidOrder.begin(), m_rigidOrder.end(), [this](u32 a, u32 b) { return m_boxes[a].low.x < m_boxes[b].low.x; });
        for (u32 i = 0; i < m_rigidOrder.count(); i++)
        {
            const Collider3& ca = m_colliders[m_rigidOrder[i]];
            const Box3& a = m_boxes[m_rigidOrder[i]];
            for (u32 k = i + 1; k < m_rigidOrder.count() && m_boxes[m_rigidOrder[k]].low.x <= a.high.x; k++)
            {
                const Collider3& cb = m_colliders[m_rigidOrder[k]];
                const Box3& b = m_boxes[m_rigidOrder[k]];
                if (b.low.y > a.high.y || b.high.y < a.low.y || b.low.z > a.high.z || b.high.z < a.low.z || !((ca.hits >> cb.group) & 1 || (cb.hits >> ca.group) & 1))
                {
                    continue;
                }
                if (visibleCollider(ca) && visibleCollider(cb) && overlap(ca, cb))
                {
                    const u32 x = idOf(ca.owner), y = idOf(cb.owner);
                    pairs.push((static_cast<u64>(x < y ? x : y) << 32) | (x < y ? y : x));
                }
            }
        }
    }

    // --- Walkers ---

    // Moves it out of whatever it is in. Returns what it met: 1 ground, 2 a wall, 4 a ceiling.
    u32 Space::pushOut(Rigid& r, Body3* b)
    {
        u32 met = 0;
        for (u32 round = 0; round < 4; round++)
        {
            float deepest = 0.0005f;
            Vec3 out;
            u32 against = kNone;
            bool edge = false;
            shapeRigid(r);
            const auto consider = [&](const Contact& c, u32 other)
            {
                if (c.depth > deepest)
                {
                    deepest = c.depth;
                    out = -c.normal;
                    against = other;
                    edge = c.edge && c.place.y < r.place.y - r.half.y + kStep;
                }
            };
            Contact contacts[4];
            for (u32 i = 0, count = touchLand(r, contacts); i < count; i++)
            {
                consider(contacts[i], kLand);
            }
            for (u32 i = 0; i < m_rigid.count(); i++)
            {
                const Rigid& o = m_rigid[i];
                if (o.entity == r.entity || o.low.x > r.high.x || o.high.x < r.low.x || o.low.y > r.high.y || o.high.y < r.low.y || o.low.z > r.high.z || o.high.z < r.low.z)
                {
                    continue;
                }
                for (u32 k = 0, count = touchPair(r, o, contacts); k < count; k++)
                {
                    consider(contacts[k], i);
                }
            }
            if (against == kNone)
            {
                break;
            }
            if (out.y > kSteepest || (edge && out.y > 0.12f))
            {
                // Straight up, so that standing on a slope isn't sliding down it.
                met |= 1;
                r.place.y += deepest / out.y;
                if (b)
                {
                    b->standsOn = against == kLand ? 0 : idOf(m_rigid[against].entity);
                    b->ground = out.y > kSteepest ? out : Vec3(0, 1, 0);
                    b->velocity.y = fmaxf(b->velocity.y, 0);
                }
                continue;
            }
            met |= out.y < -0.5f ? 4u : 2u;
            Vec3 way = out;
            if (out.y >= -0.5f && out.y < kSteepest)
            {
                // Too steep to climb: along the level, or it would be carried up.
                const Vec3 level(out.x, 0, out.z);
                const float length = level.length();
                way = length > 0.2f ? level / length : out;
                deepest = length > 0.2f ? fminf(deepest / length, deepest * 2) : deepest;
            }
            r.place = r.place + way * deepest;
            if (b)
            {
                const float into = b->velocity.dot(way);
                if (into < 0)
                {
                    b->velocity = b->velocity - way * into;
                }
            }
        }
        return met;
    }

    void Space::walkOne(u32 index, float dt)
    {
        Body3& b = m_bodies[index];
        const World::Entity& e = m_world.m_entities[b.owner];
        if (e.dying || e.parts3[0] == kNone || e.parts3[3] == kNone || e.parent != kNone || m_colliders[e.parts3[3]].off)
        {
            return;
        }
        Rigid r;
        makeRigid(m_colliders[e.parts3[3]], r);
        // Always upright, whichever way it faces.
        r.turn = Quat();
        shapeRigid(r);
        const Vec3 offset = r.place - m_spatials[e.parts3[0]].place;
        const bool stood = b.onGround && b.velocity.y < 0.5f;
        // What it stands on takes it along.
        const Body3* under = stood && b.standsOn ? getBody(b.standsOn) : nullptr;
        if (under && under->pathSeconds > 0)
        {
            r.place = r.place + under->velocity * dt;
        }
        b.velocity = b.velocity + m_gravity * (b.gravity * dt);
        if (b.drag > 0)
        {
            b.velocity = b.velocity * fmaxf(0, 1 - b.drag * dt);
        }
        const Vec3 wanted = b.velocity;
        // Where its animation carries it, it walks, against walls like the rest.
        const Vec3 carried = b.carried;
        b.carried = {};
        const float far = wanted.length() * dt + carried.length();
        const u32 steps = far > 0 ? static_cast<u32>(clampFloat(far / (r.half.x * 0.4f), 0, 15)) + 1 : 1;
        u32 met = 0;
        for (u32 s = 0; s < steps; s++)
        {
            r.place = r.place + (b.velocity * dt + carried) * (1 / static_cast<float>(steps));
            met |= pushOut(r, &b);
        }
        if (stood && !(met & 1) && b.velocity.y <= 0.5f)
        {
            // Down a slope or a step, rather than into the air.
            Rigid lower = r;
            for (float down = 0; down < kStep; down += 0.05f)
            {
                lower.place.y -= 0.05f;
                if (pushOut(lower, nullptr) & 1)
                {
                    r = lower;
                    met |= 1;
                    b.velocity.y = 0;
                    break;
                }
            }
        }
        keepIn(r.place, b.velocity, r.high - r.place, 0);
        b.onGround = met & 1;
        b.standsOn = b.onGround ? b.standsOn : 0;
        if (!b.onGround)
        {
            b.ground = { 0, 1, 0 };
        }
        m_spatials[e.parts3[0]].place = r.place - offset;
        // What it walks into feels how it wanted to move.
        for (Rigid& other : m_rigid)
        {
            if (other.entity == b.owner)
            {
                other.place = r.place;
                other.turn = r.turn;
                other.velocity = { wanted.x, b.velocity.y, wanted.z };
                shapeRigid(other);
            }
        }
    }

    // Those that go to and fro.
    void Space::follow(float dt)
    {
        for (Body3& b : m_bodies)
        {
            const World::Entity& e = m_world.m_entities[b.owner];
            if (b.pathSeconds <= 0 || e.parts3[0] == kNone)
            {
                continue;
            }
            b.pathTime = fmodf(b.pathTime + dt, b.pathSeconds);
            Spatial& s = m_spatials[e.parts3[0]];
            const Vec3 at = b.pathFrom + b.pathBy * (0.5f - 0.5f * cosf(b.pathTime / b.pathSeconds * 6.2831853f));
            b.velocity = dt > 0 ? (at - s.place) / dt : Vec3();
            s.place = at;
            transform(b.owner);
            // What lies on it is awake.
            for (Body3& other : m_bodies)
            {
                other.still = 0;
            }
        }
    }

    void Space::walk(float dt)
    {
        m_rigid.clear();
        pruneHulls();
        bool moves = false;
        for (const Body3& b : m_bodies)
        {
            moves = moves || b.walker || b.mass > 0;
        }
        if (moves)
        {
            for (const Collider3& c : m_colliders)
            {
                if (!visibleCollider(c))
                {
                    continue;
                }
                const u32 body = m_world.m_entities[c.owner].parts3[4];
                if (body != kNone && (m_bodies[body].mass > 0 || m_bodies[body].walker))
                {
                    addRigid(c, body);
                }
            }
            const u32 movers = m_rigid.count();
            for (const Collider3& c : m_colliders)
            {
                const u32 body = m_world.m_entities[c.owner].parts3[4];
                if (!c.wall || !visibleCollider(c) || (body != kNone && (m_bodies[body].mass > 0 || m_bodies[body].walker)))
                {
                    continue;
                }
                refresh(c);
                for (u32 i = 0; i < movers; i++)
                {
                    const Rigid& r = m_rigid[i];
                    const float reach = kStep + 0.5f + (fabsf(r.velocity.x) + fabsf(r.velocity.y) + fabsf(r.velocity.z)) * dt * 2;
                    if (fabsf(r.place.x - c.at.x) < r.high.x - r.place.x + c.reach.x + reach && fabsf(r.place.z - c.at.z) < r.high.z - r.place.z + c.reach.z + reach && fabsf(r.place.y - c.at.y) < r.high.y - r.place.y + c.reach.y + reach)
                    {
                        addRigid(c, body);
                        break;
                    }
                }
            }
        }
        for (u32 i = 0; i < m_bodies.count(); i++)
        {
            Body3& b = m_bodies[i];
            const World::Entity& e = m_world.m_entities[b.owner];
            if (b.walker)
            {
                walkOne(i, dt);
            }
            else if (b.pathSeconds <= 0 && (b.mass <= 0 || e.parts3[3] == kNone) && e.parts3[0] != kNone)
            {
                // Nothing stops it.
                Spatial& s = m_spatials[e.parts3[0]];
                b.velocity = (b.velocity + m_gravity * (b.gravity * dt)) * fmaxf(0, 1 - b.drag * dt);
                s.place = s.place + b.velocity * dt;
                const float spin = b.spin.length();
                if (spin > 1e-5f)
                {
                    s.turn = (Quat::axisAngle(b.spin / spin, spin * dt) * s.turn).normalized();
                }
            }
        }
    }

    // --- Rigid bodies ---

    void Space::physics(float dt)
    {
        m_stats.contacts = 0;
        bool any = false;
        for (Rigid& r : m_rigid)
        {
            any = any || (r.body != kNone && m_bodies[r.body].mass > 0 && !m_bodies[r.body].walker);
        }
        if (!any)
        {
            m_touches.clear();
            return;
        }
        for (u32 i = 0; i < kSubsteps; i++)
        {
            solve(dt / static_cast<float>(kSubsteps));
        }
        for (const Rigid& r : m_rigid)
        {
            if (r.body == kNone || m_bodies[r.body].walker || m_bodies[r.body].mass <= 0)
            {
                continue;
            }
            Body3& b = m_bodies[r.body];
            // Nothing that can't be recovered from, as in 2D: whatever it was given, it is kept where it was, at rest.
            if (!solver::keepable(r.place, r.turn))
            {
                b.velocity = b.spin = {};
                b.still = 0;
                continue;
            }
            b.velocity = r.velocity;
            b.spin = r.spin;
            b.onGround = r.onGround;
            const bool still = r.velocity.dot(r.velocity) < kStillSpeed * kStillSpeed && r.spin.dot(r.spin) < kStillSpeed * kStillSpeed * 9;
            b.still = still && r.onGround ? b.still + dt : 0;
            const World::Entity& e = m_world.m_entities[r.entity];
            if (e.parent == kNone)
            {
                Spatial& s = m_spatials[e.parts3[0]];
                s.turn = r.turn;
                s.place = r.place - r.turn.rotate(times(m_colliders[e.parts3[3]].middle, s.size));
            }
        }
        m_stats.contacts = 0;
        for (const Touch& t : m_touches)
        {
            m_stats.contacts += t.count;
        }
    }

    void Space::solve(float dt)
    {
        const auto moves = [this](const Rigid& r) { return r.body != kNone && m_bodies[r.body].mass > 0 && !m_bodies[r.body].walker; };
        for (Rigid& r : m_rigid)
        {
            r.onGround = false;
            if (!moves(r))
            {
                continue;
            }
            const Body3& b = m_bodies[r.body];
            r.still = b.still > kStillTime;
            if (!r.still)
            {
                r.velocity = (r.velocity + m_gravity * (b.gravity * dt)) * fmaxf(0, 1 - b.drag * dt);
                r.spin = r.spin * fmaxf(0, 1 - (0.4f + b.drag) * dt);
            }
            shapeRigid(r);
        }

        // Who touches whom.
        m_touchesBefore.swap(m_touches);
        m_touches.clear();
        m_rigidOrder.clear();
        for (u32 i = 0; i < m_rigid.count(); i++)
        {
            m_rigidOrder.push(i);
        }
        std::sort(m_rigidOrder.begin(), m_rigidOrder.end(), [this](u32 a, u32 b) { return m_rigid[a].low.x < m_rigid[b].low.x; });
        const auto add = [&](u32 a, u32 b, u32 count, const Contact (&contacts)[4])
        {
            if (count == 0)
            {
                return;
            }
            Touch t = {};
            t.key = (static_cast<u64>(m_rigid[a].entity) << 32) | (b == kLand ? kLand : m_rigid[b].entity);
            t.a = a;
            t.b = b;
            t.count = count;
            t.friction = b == kLand ? m_rigid[a].friction : squareRoot(m_rigid[a].friction * m_rigid[b].friction);
            t.bounce = b == kLand ? m_rigid[a].bounce : fmaxf(m_rigid[a].bounce, m_rigid[b].bounce);
            for (u32 i = 0; i < count; i++)
            {
                t.contacts[i] = contacts[i];
            }
            // The same contacts as last time push as hard to begin with.
            u32 low = 0, high = m_touchesBefore.count();
            while (low < high)
            {
                const u32 middle = (low + high) / 2;
                (m_touchesBefore[middle].key < t.key ? low : high) = m_touchesBefore[middle].key < t.key ? middle + 1 : middle;
            }
            if (low < m_touchesBefore.count() && m_touchesBefore[low].key == t.key)
            {
                const Touch& before = m_touchesBefore[low];
                for (u32 i = 0; i < count; i++)
                {
                    float nearest = 0.04f * 0.04f;
                    for (u32 k = 0; k < before.count; k++)
                    {
                        const Vec3 d = before.contacts[k].place - t.contacts[i].place;
                        if (d.dot(d) < nearest)
                        {
                            nearest = d.dot(d);
                            t.contacts[i].normalImpulse = before.contacts[k].normalImpulse;
                            t.contacts[i].tangentImpulse[0] = before.contacts[k].tangentImpulse[0];
                            t.contacts[i].tangentImpulse[1] = before.contacts[k].tangentImpulse[1];
                        }
                    }
                }
            }
            m_touches.push(t);
        };
        Contact contacts[4];
        for (u32 i = 0; i < m_rigidOrder.count(); i++)
        {
            const u32 ia = m_rigidOrder[i];
            Rigid& a = m_rigid[ia];
            if (moves(a))
            {
                add(ia, kLand, touchLand(a, contacts), contacts);
            }
            for (u32 k = i + 1; k < m_rigidOrder.count() && m_rigid[m_rigidOrder[k]].low.x <= a.high.x; k++)
            {
                const u32 ib = m_rigidOrder[k];
                Rigid& b = m_rigid[ib];
                if (b.low.y > a.high.y || b.high.y < a.low.y || b.low.z > a.high.z || b.high.z < a.low.z || (!moves(a) && !moves(b)) || (a.together && a.together == b.together))
                {
                    continue;
                }
                const u32 count = touchPair(a, b, contacts);
                // In the order of who they are, so the keys match next time.
                if (a.entity < b.entity)
                {
                    add(ia, ib, count, contacts);
                }
                else
                {
                    for (u32 n = 0; n < count; n++)
                    {
                        contacts[n].normal = -contacts[n].normal;
                    }
                    add(ib, ia, count, contacts);
                }
            }
        }
        std::sort(m_touches.begin(), m_touches.end(), [](const Touch& a, const Touch& b) { return a.key < b.key; });

        // What is still is woken by what moves, or by losing what it rested on.
        for (Rigid& r : m_rigid)
        {
            r.touching = 0;
        }
        for (const Touch& t : m_touches)
        {
            m_rigid[t.a].touching++;
            if (t.b != kLand)
            {
                m_rigid[t.b].touching++;
            }
        }
        for (Rigid& r : m_rigid)
        {
            if (moves(r))
            {
                Body3& b = m_bodies[r.body];
                if (r.still && b.touched != r.touching)
                {
                    r.still = false;
                    b.still = 0;
                }
                b.touched = r.touching;
            }
        }
        for (u32 round = 0; round < 2; round++)
        {
            for (const Touch& t : m_touches)
            {
                if (t.b == kLand)
                {
                    continue;
                }
                Rigid &a = m_rigid[t.a], &b = m_rigid[t.b];
                const auto wakes = [&](const Rigid& r) { return !r.still && (r.velocity.dot(r.velocity) > 0.25f || r.spin.dot(r.spin) > 1); };
                if (a.still && wakes(b))
                {
                    a.still = false;
                    m_bodies[a.body].still = 0;
                }
                if (b.still && wakes(a))
                {
                    b.still = false;
                    m_bodies[b.body].still = 0;
                }
            }
        }

        // How hard it is to move them at each contact.
        Rigid ground = {};
        const auto mass = [](const Rigid& r) { return r.still ? 0.0f : r.inverseMass; };
        const auto turns = [](const Rigid& r, const Vec3& v) { return r.still ? Vec3() : inertia(r, v); };
        const auto speedAt = [](const Rigid& r, const Vec3& from) { return r.velocity + r.spin.cross(from); };
        const auto push = [&](Rigid& a, Rigid& b, const Contact& c, const Vec3& impulse)
        {
            a.velocity = a.velocity - impulse * mass(a);
            a.spin = a.spin - turns(a, c.fromA.cross(impulse));
            b.velocity = b.velocity + impulse * mass(b);
            b.spin = b.spin + turns(b, c.fromB.cross(impulse));
        };
        for (Touch& t : m_touches)
        {
            Rigid &a = m_rigid[t.a], &b = t.b == kLand ? ground : m_rigid[t.b];
            for (u32 i = 0; i < t.count; i++)
            {
                Contact& c = t.contacts[i];
                c.fromA = c.place - a.place;
                c.fromB = c.place - b.place;
                across(c.normal, c.tangents[0], c.tangents[1]);
                const auto resist = [&](const Vec3& n)
                {
                    const float k = mass(a) + mass(b) + turns(a, c.fromA.cross(n)).cross(c.fromA).dot(n) + turns(b, c.fromB.cross(n)).cross(c.fromB).dot(n);
                    return k > 0 ? 1 / k : 0.0f;
                };
                c.normalMass = resist(c.normal);
                c.tangentMass[0] = resist(c.tangents[0]);
                c.tangentMass[1] = resist(c.tangents[1]);
                const float speed = (speedAt(b, c.fromB) - speedAt(a, c.fromA)).dot(c.normal);
                c.bias = c.depth > kSlop ? fminf(0.2f / dt * (c.depth - kSlop), 3) : c.depth < 0 ? c.depth / dt : 0;
                if (speed < -1)
                {
                    c.bias = fmaxf(c.bias, -speed * t.bounce);
                }
                push(a, b, c, c.normal * c.normalImpulse + c.tangents[0] * c.tangentImpulse[0] + c.tangents[1] * c.tangentImpulse[1]);
                // Something under it.
                if (c.normal.y < -0.5f)
                {
                    a.onGround = true;
                }
                else if (c.normal.y > 0.5f)
                {
                    b.onGround = true;
                }
            }
        }
        prepareJoints(dt);
        for (u32 iteration = 0; iteration < kIterations; iteration++)
        {
            solveJoints();
            for (Touch& t : m_touches)
            {
                Rigid &a = m_rigid[t.a], &b = t.b == kLand ? ground : m_rigid[t.b];
                for (u32 i = 0; i < t.count; i++)
                {
                    Contact& c = t.contacts[i];
                    for (u32 k = 0; k < 2; k++)
                    {
                        const float speed = (speedAt(b, c.fromB) - speedAt(a, c.fromA)).dot(c.tangents[k]);
                        const float limit = t.friction * c.normalImpulse;
                        const float before = c.tangentImpulse[k];
                        c.tangentImpulse[k] = clampFloat(before - speed * c.tangentMass[k], -limit, limit);
                        push(a, b, c, c.tangents[k] * (c.tangentImpulse[k] - before));
                    }
                    const float speed = (speedAt(b, c.fromB) - speedAt(a, c.fromA)).dot(c.normal);
                    const float before = c.normalImpulse;
                    c.normalImpulse = fmaxf(0, before + (c.bias - speed) * c.normalMass);
                    push(a, b, c, c.normal * (c.normalImpulse - before));
                }
            }
        }
        for (Rigid& r : m_rigid)
        {
            if (!moves(r) || r.still)
            {
                if (r.still)
                {
                    r.velocity = r.spin = {};
                    r.onGround = true;
                }
                continue;
            }
            // Nothing that can't be recovered from: what can't be worked out stops it where it is, rather than spreading
            // to all it touches.
            if (!solver::sane(r.velocity, solver::kFastest) || !solver::sane(r.spin, solver::kFastest))
            {
                r.velocity = r.spin = {};
            }
            const float spin = r.spin.length();
            if (spin > 40)
            {
                r.spin = r.spin * (40 / spin);
            }
            r.place = r.place + r.velocity * dt;
            const Quat w(r.spin.x * 0.5f * dt, r.spin.y * 0.5f * dt, r.spin.z * 0.5f * dt, 0);
            const Quat d = w * r.turn;
            r.turn = Quat(r.turn.x + d.x, r.turn.y + d.y, r.turn.z + d.z, r.turn.w + d.w).normalized();
            keepIn(r.place, r.velocity, (r.high - r.low) * 0.5f, r.bounce);
        }
    }

    // --- Along a line ---

    bool Space::raycast(const Vec3& from, const Vec3& to, u32 groups, u32 except, u32& id, Vec3& hit, Vec3& normal) const
    {
        const Vec3 way = to - from;
        float best = 2;
        id = 0;
        const auto ball = [&](const Vec3& at, float radius, float& t)
        {
            const Vec3 d = from - at;
            const float a = way.dot(way), b = d.dot(way), k = d.dot(d) - radius * radius;
            const float root = b * b - a * k;
            if (k <= 0)
            {
                t = 0;
                return true;
            }
            if (a <= 0 || root < 0)
            {
                return false;
            }
            t = (-b - squareRoot(root)) / a;
            return t >= 0;
        };
        for (const Collider3& c : m_colliders)
        {
            if (!(groups & (1u << c.group)) || !visibleCollider(c) || idOf(c.owner) == except || (c.together && c.together == except))
            {
                continue;
            }
            Rigid r;
            makeRigid(c, r);
            float t = 2;
            Vec3 n(0, 1, 0);
            if (r.shape == Shape3::Sphere)
            {
                if (ball(r.place, r.half.x, t))
                {
                    n = (from + way * t - r.place).normalized();
                }
            }
            else if (r.shape == Shape3::Capsule)
            {
                const Vec3 reach = r.axes[1] * (r.half.y - r.half.x);
                float s = 2;
                for (const Vec3& end : { r.place - reach, r.place + reach })
                {
                    if (ball(end, r.half.x, s) && s < t)
                    {
                        t = s;
                        n = (from + way * t - end).normalized();
                    }
                }
                // Its side.
                const Vec3 d = from - r.place;
                const Vec3 flat = way - r.axes[1] * way.dot(r.axes[1]), off = d - r.axes[1] * d.dot(r.axes[1]);
                const float a = flat.dot(flat), b = off.dot(flat), k = off.dot(off) - r.half.x * r.half.x, root = b * b - a * k;
                if (a > 1e-9f && root >= 0)
                {
                    s = (-b - squareRoot(root)) / a;
                    const Vec3 p = d + way * s;
                    if (s >= 0 && s < t && fabsf(p.dot(r.axes[1])) <= r.half.y - r.half.x)
                    {
                        t = s;
                        n = (p - r.axes[1] * p.dot(r.axes[1])).normalized();
                    }
                }
            }
            else if (r.shape == Shape3::Shell)
            {
                t = rayShell(r, from, way, best, n);
            }
            else if (r.shape == Shape3::Hull && r.hulls)
            {
                t = rayHull(r, from, way, best, n);
            }
            else
            {
                const Vec3 d = from - r.place;
                float low = 0, high = 1;
                for (u32 i = 0; i < 3; i++)
                {
                    const float start = d.dot(r.axes[i]), speed = way.dot(r.axes[i]), half = axis(r.half, i);
                    if (fabsf(speed) < 1e-7f)
                    {
                        low = fabsf(start) > half ? 3 : low;
                        continue;
                    }
                    const float enter = (speed > 0 ? -half - start : half - start) / speed, leave = (speed > 0 ? half - start : -half - start) / speed;
                    if (enter > low)
                    {
                        low = enter;
                        n = r.axes[i] * (speed > 0 ? -1.0f : 1.0f);
                    }
                    high = fminf(high, leave);
                }
                t = low <= high ? low : 2;
            }
            if (t <= 1 && t < best)
            {
                best = t;
                id = c.together ? c.together : idOf(c.owner);
                normal = n;
            }
        }
        // The land, a little at a time.
        if ((hasLand() || m_hasGround) && (groups & 1))
        {
            const float length = way.length(), step = hasLand() ? m_shape.spacing * 0.5f : 1;
            const u32 count = static_cast<u32>(clampFloat(length / step, 0, 2000)) + 1;
            // From under it, nothing is met until the line has come out.
            bool above = !m_landEdits.anyHoles() || from.y >= heightAt(from.x, from.z);
            for (u32 i = 1; i <= count; i++)
            {
                float t = static_cast<float>(i) / static_cast<float>(count);
                Vec3 p = from + way * t;
                if (static_cast<float>(i - 1) / static_cast<float>(count) > best)
                {
                    break;
                }
                if (!above)
                {
                    above = p.y >= heightAt(p.x, p.z);
                    continue;
                }
                if (p.y < heightAt(p.x, p.z))
                {
                    float low = static_cast<float>(i - 1) / static_cast<float>(count), high = t;
                    for (u32 k = 0; k < 12; k++)
                    {
                        t = (low + high) * 0.5f;
                        p = from + way * t;
                        (p.y < heightAt(p.x, p.z) ? high : low) = t;
                    }
                    if (t < best)
                    {
                        best = t;
                        id = 0;
                        normal = normalAt(p.x, p.z);
                    }
                    break;
                }
            }
        }
        // The blocks.
        if (hasVoxels() && (groups & 1))
        {
            int cell[3];
            Vec3 n;
            const float t = rayVoxels(from, way, cell, n);
            if (t < best)
            {
                best = t;
                id = 0;
                normal = n;
            }
        }
        hit = from + way * fminf(best, 1);
        return best <= 1;
    }

    bool Space::sweep(const Vec3& from, const Vec3& to, float radius, u32 groups, u32 except, u32& id, Vec3& at, Vec3& normal) const
    {
        radius = radius > 0.001f ? radius : 0.001f;
        // Whether a ball there touches anything, what, and which way that faces.
        const auto touches = [&](const Vec3& p, u32& who, Vec3& n)
        {
            for (const Collider3& c : m_colliders)
            {
                if (!(groups & (1u << c.group)) || !visibleCollider(c) || idOf(c.owner) == except || (c.together && c.together == except))
                {
                    continue;
                }
                Rigid ball = {}, r;
                makeRigid(c, r);
                ball.shape = Shape3::Sphere;
                ball.place = p;
                ball.half.x = radius;
                Contact contacts[4];
                if (touchPair(ball, r, contacts) > 0)
                {
                    who = c.together ? c.together : idOf(c.owner);
                    n = -contacts[0].normal;
                    return true;
                }
            }
            if (groups & 1)
            {
                if (m_landOn && p.y - radius < heightAt(p.x, p.z))
                {
                    const float e = 0.25f;
                    who = 0;
                    n = Vec3(heightAt(p.x - e, p.z) - heightAt(p.x + e, p.z), 2 * e, heightAt(p.x, p.z - e) - heightAt(p.x, p.z + e)).normalized();
                    return true;
                }
                if (m_hasGround && p.y - radius < m_ground)
                {
                    who = 0;
                    n = { 0, 1, 0 };
                    return true;
                }
            }
            return false;
        };
        id = 0;
        u32 who = 0;
        Vec3 n;
        if (touches(from, who, n))
        {
            id = who;
            at = from;
            normal = n.dot(n) > 1e-8f ? n.normalized() : Vec3(0, 1, 0);
            return true;
        }
        // Along it a half radius at a time, then closer between the last step that was clear and the first that wasn't.
        const Vec3 way = to - from;
        const float length = way.length();
        const u32 steps = length > 0 ? static_cast<u32>(fminf(ceilf(length / (radius * 0.5f)), 512)) : 0;
        float clear = 0;
        for (u32 i = 1; i <= steps; i++)
        {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            if (!touches(from + way * t, who, n))
            {
                clear = t;
                continue;
            }
            float low = clear, high = t;
            for (u32 k = 0; k < 10; k++)
            {
                const float middle = (low + high) * 0.5f;
                u32 w;
                Vec3 m;
                if (touches(from + way * middle, w, m))
                {
                    high = middle;
                    who = w;
                    n = m;
                }
                else
                {
                    low = middle;
                }
            }
            id = who;
            at = from + way * low;
            n = n.dot(n) > 1e-8f ? n.normalized() : -way.normalized();
            normal = n.dot(way) > 0 ? -n : n;
            return true;
        }
        at = to;
        return false;
    }

    void Space::push(u32 id, const Vec3& impulse, const Vec3* at)
    {
        const Appearance* look = getAppearance(id);
        if (look && look->moves && look->moves->ragdoll && look->moves->ragdoll->on && look->model && look->model->model)
        {
            // Limp: a blow at a place moves the body nearest it; one without, all of them.
            const Ragdoll& r = *look->moves->ragdoll;
            const u32 count = look->model->model->bones.count();
            u32 nearest = 0;
            float best = 1e30f;
            for (u32 b = 0; b < count && at; b++)
            {
                if (const Spatial* s = r.parts[b] ? getSpatial(r.parts[b]) : nullptr)
                {
                    const Vec3 d = s->place - *at;
                    nearest = d.dot(d) < best ? r.parts[b] : nearest;
                    best = fminf(best, d.dot(d));
                }
            }
            if (nearest)
            {
                push(nearest, impulse, at);
                return;
            }
            for (u32 b = 0; b < count; b++)
            {
                if (const Body3* part = r.parts[b] ? getBody(r.parts[b]) : nullptr)
                {
                    push(r.parts[b], impulse * (part->mass / r.mass), nullptr);
                }
            }
            return;
        }
        Body3* b = getBody(id);
        if (b == nullptr)
        {
            return;
        }
        b->still = 0;
        b->velocity = b->velocity + impulse * (b->mass > 0 ? 1 / b->mass : 1);
        const Collider3* c = getCollider(id);
        if (at && c && b->mass > 0)
        {
            Rigid r;
            makeRigid(*c, r);
            const float reach = r.shape == Shape3::Box || r.shape == Shape3::Hull ? (r.half.x + r.half.y + r.half.z) / 3 : r.half.x;
            b->spin = b->spin + (*at - r.place).cross(impulse) * (1 / (0.5f * b->mass * reach * reach));
        }
    }
    // --- Ragdolls ---

    namespace
    {
        // Each bone after those above it.
        template <typename Fn>
        void downward(const ModelData& model, Fn fn)
        {
            bool done[kModelBones] = {};
            for (u32 i = 0; i < model.bones.count(); i++)
            {
                u32 waiting[kModelBones];
                u32 count = 0;
                for (int at = static_cast<int>(i); at >= 0 && !done[at] && count < kModelBones; at = model.bones[static_cast<u32>(at)].parent)
                {
                    waiting[count++] = static_cast<u32>(at);
                }
                while (count)
                {
                    const u32 b = waiting[--count];
                    fn(b, model.bones[b].parent);
                    done[b] = true;
                }
            }
        }
    }

    bool Space::ragdoll(u32 id, bool on, float mass, const Vec3& push, float change)
    {
        Appearance* a = getAppearance(id);
        if (a == nullptr || m_world.find(id) == nullptr || a->model == nullptr || a->model->model == nullptr || a->model->model->weights.count() == 0)
        {
            return false;
        }
        Moves* m = moves(id);
        if (m == nullptr)
        {
            return false;
        }
        if (m->ragdoll == nullptr && !on)
        {
            return true;
        }
        if (m->ragdoll == nullptr)
        {
            m->ragdoll = static_cast<Ragdoll*>(memAlloc(sizeof(Ragdoll), MemTag::General));
            if (m->ragdoll == nullptr)
            {
                return false;
            }
            Ragdoll& fresh = *m->ragdoll;
            for (u32 b = 0; b < kModelBones; b++)
            {
                fresh.parts[b] = 0;
            }
            fresh.on = false;
            fresh.leaving = fresh.leaveFor = 0;
        }
        Ragdoll& r = *m->ragdoll;
        const ModelData& model = *a->model->model;
        if (!on)
        {
            if (r.on)
            {
                // Gets up from where it lies.
                posed(*a, r.last);
                dropRagdoll(*a);
                r.leaving = r.leaveFor = change > 0 ? change : 0;
            }
            return true;
        }
        if (r.on)
        {
            // Already limp: sent off again.
            for (u32 b = 0; b < model.bones.count(); b++)
            {
                if (Body3* body = r.parts[b] ? getBody(r.parts[b]) : nullptr)
                {
                    body->velocity = body->velocity + push;
                    body->still = 0;
                }
            }
            return true;
        }

        const u32 index = id & ((1u << World::kIndexBits) - 1);
        transform(index);
        const Spatial owner = *getSpatial(id);
        const float scale = (fabsf(owner.size.x) + fabsf(owner.size.y) + fabsf(owner.size.z)) / 3;
        // Where each bone is now, and was at rest.
        BonePose locals[kModelBones], rest[kModelBones];
        posed(*a, locals);
        model.sample(-1, 0, rest);
        Mat4 worlds[kModelBones];
        model.place(locals, worlds);
        Quat turns[kModelBones], restTurns[kModelBones];
        downward(model, [&](u32 b, int p) {
            turns[b] = p >= 0 ? turns[p] * locals[b].turn : locals[b].turn;
            restTurns[b] = p >= 0 ? restTurns[p] * rest[b].turn : rest[b].turn;
        });

        // How far each bone's own skin reaches, in that bone's own space.
        Vec3 low[kModelBones], high[kModelBones];
        u32 points[kModelBones] = {};
        for (u32 i = 0; i < model.weights.count() && i < model.mesh.vertices.count(); i++)
        {
            const ModelWeight& w = model.weights[i];
            u32 most = 0;
            for (u32 k = 1; k < 4; k++)
            {
                most = w.weights[k] > w.weights[most] ? k : most;
            }
            const u32 b = w.bones[most];
            if (w.weights[most] < 128 || b >= model.bones.count())
            {
                continue;
            }
            const gpu::MeshVertex& v = model.mesh.vertices[i];
            const Vec3 q = model.bones[b].inverseBind.transformPoint({ v.x, v.y, v.z });
            low[b] = points[b] ? Vec3(fminf(low[b].x, q.x), fminf(low[b].y, q.y), fminf(low[b].z, q.z)) : q;
            high[b] = points[b] ? Vec3(fmaxf(high[b].x, q.x), fmaxf(high[b].y, q.y), fmaxf(high[b].z, q.z)) : q;
            points[b]++;
        }

        // A capsule round each, along its longest side.
        Vec3 halves[kModelBones];
        float volume[kModelBones] = {}, total = 0;
        for (u32 b = 0; b < model.bones.count(); b++)
        {
            r.parts[b] = 0;
            if (points[b] < 4)
            {
                continue;
            }
            const Vec3 half = (high[b] - low[b]) * 0.5f;
            const float sides[3] = { half.x, half.y, half.z };
            u32 along = 1;
            for (u32 k = 0; k < 3; k++)
            {
                along = sides[k] > sides[along] ? k : along;
            }
            float radius = 0;
            for (u32 k = 0; k < 3; k++)
            {
                radius += k == along ? 0 : sides[k] * 0.45f;
            }
            radius = fmaxf(radius, 0.02f);
            const float length = fmaxf(sides[along], radius);
            r.middle[b] = (low[b] + high[b]) * 0.5f;
            r.frame[b] = along == 1 ? Quat() : along == 0 ? Quat::axisAngle({ 0, 0, 1 }, -1.5707963f) : Quat::axisAngle({ 1, 0, 0 }, 1.5707963f);
            r.low[b] = radius * scale;
            halves[b] = Vec3(radius, length, radius) * scale;
            volume[b] = radius * radius * length;
            total += volume[b];
        }
        if (total <= 0)
        {
            return false;
        }
        r.mass = mass > 0 ? mass : 60;
        r.scale = scale;
        const Collider3* own = getCollider(id);
        const u8 group = own ? own->group : 0;
        const Body3* ownBody = getBody(id);
        const Vec3 moving = (ownBody ? ownBody->velocity : Vec3()) + push;

        // Bodies where the bones are, moving as the whole was.
        for (u32 b = 0; b < model.bones.count(); b++)
        {
            if (volume[b] <= 0)
            {
                continue;
            }
            const u32 part = m_world.spawn({});
            Spatial* s = spatial(part);
            Collider3* c = collider(part);
            Body3* bd = body(part);
            if (s == nullptr || c == nullptr || bd == nullptr)
            {
                m_world.destroyEntity(part);
                continue;
            }
            s->place = owner.world.transformPoint(worlds[b].transformPoint(r.middle[b]));
            s->turn = (owner.turn * turns[b] * r.frame[b]).normalized();
            c->shape = Shape3::Capsule;
            c->half = halves[b];
            c->middle = {};
            c->wall = false;
            c->group = group;
            c->together = id;
            bd->mass = r.mass * volume[b] / total;
            bd->gravity = 1;
            bd->drag = 0.15f;
            bd->friction = 0.8f;
            bd->velocity = moving;
            transform(part & ((1u << World::kIndexBits) - 1));
            r.parts[b] = part;
        }

        // Each pinned where its bone meets the one above, swinging only so far from how it sits there at rest.
        for (u32 b = 0; b < model.bones.count(); b++)
        {
            if (r.parts[b] == 0)
            {
                continue;
            }
            int above = model.bones[b].parent;
            while (above >= 0 && r.parts[above] == 0)
            {
                above = model.bones[static_cast<u32>(above)].parent;
            }
            if (above < 0)
            {
                continue;
            }
            const u32 p = static_cast<u32>(above);
            const Vec3 at = owner.world.transformPoint(Vec3(worlds[b].m[12], worlds[b].m[13], worlds[b].m[14]));
            // Its length as it lies now, and as it would lie on the one above were both at rest.
            const Vec3 now = (owner.turn * turns[b] * r.frame[b]).rotate({ 0, 1, 0 });
            const Quat parentNow = owner.turn * turns[p] * r.frame[p];
            const Quat parentRest = restTurns[p] * r.frame[p];
            const Vec3 atRest = (parentNow * parentRest.conjugate()).rotate((restTurns[b] * r.frame[b]).rotate({ 0, 1, 0 }));
            Joint3 j = {};
            j.kind = JointKind::Pin;
            j.a = r.parts[b];
            j.b = r.parts[p];
            j.axisA = now;
            j.axisB = atRest;
            j.cone = 1.0f;   // about 57 degrees
            addJoint(j, at, at);
        }

        // Itself, not there until it gets up.
        if (Collider3* c = getCollider(id))
        {
            c->off = true;
        }
        if (Body3* body = getBody(id))
        {
            body->velocity = {};
        }
        r.on = true;
        r.leaving = 0;
        return true;
    }

    bool Space::ragdolled(u32 id) const
    {
        const Appearance* a = const_cast<Space*>(this)->getAppearance(id);
        return a && a->moves && a->moves->ragdoll && a->moves->ragdoll->on;
    }

    void Space::ragdollPose(const Appearance& a, BonePose* bones) const
    {
        const Ragdoll& r = *a.moves->ragdoll;
        const ModelData& model = *a.model->model;
        const World::Entity& e = m_world.m_entities[a.owner];
        if (e.parts3[0] == kNone)
        {
            return;
        }
        const Spatial& owner = m_spatials[e.parts3[0]];
        const Mat4 into = owner.world.inverse();
        const Quat back = owner.turn.conjugate();
        Mat4 worlds[kModelBones];
        Quat turns[kModelBones];
        bool held[kModelBones] = {};   // a body above it
        Space& self = const_cast<Space&>(*this);
        downward(model, [&](u32 b, int p) {
            const Spatial* part = r.parts[b] ? self.getSpatial(r.parts[b]) : nullptr;
            if (part)
            {
                const Quat bone = part->turn * r.frame[b].conjugate();
                const Quat turn = (back * bone).normalized();
                bones[b].turn = p >= 0 ? (turns[p].conjugate() * turn).normalized() : turn;
                if (p < 0 || !held[p])
                {
                    // The highest: where it is, as well as how it is turned.
                    const Vec3 origin = part->place - bone.rotate(r.middle[b] * r.scale);
                    const Vec3 inModel = into.transformPoint(origin);
                    bones[b].place = p >= 0 ? worlds[p].inverse().transformPoint(inModel) : inModel;
                }
            }
            held[b] = part != nullptr || (p >= 0 && held[p]);
            turns[b] = p >= 0 ? turns[p] * bones[b].turn : bones[b].turn;
            const Mat4 local = compose(bones[b].place, bones[b].turn, bones[b].size);
            worlds[b] = p >= 0 ? worlds[p] * local : local;
        });
    }

    void Space::followRagdoll(Appearance& a)
    {
        // Where it lies, for whoever asks where it is: under its highest body, on the lowest.
        const Ragdoll& r = *a.moves->ragdoll;
        const ModelData& model = *a.model->model;
        const World::Entity& e = m_world.m_entities[a.owner];
        if (e.parts3[0] == kNone)
        {
            return;
        }
        const Spatial* top = nullptr;
        float lowest = 1e30f;
        downward(model, [&](u32 b, int) {
            if (const Spatial* part = r.parts[b] ? getSpatial(r.parts[b]) : nullptr)
            {
                top = top ? top : part;
                lowest = fminf(lowest, part->place.y - r.low[b]);
            }
        });
        if (top)
        {
            Spatial& s = m_spatials[e.parts3[0]];
            s.place = { top->place.x, lowest, top->place.z };
        }
    }

    void Space::dropRagdoll(Appearance& a)
    {
        Ragdoll& r = *a.moves->ragdoll;
        for (u32 b = 0; b < kModelBones; b++)
        {
            if (r.parts[b])
            {
                m_world.destroyEntity(r.parts[b]);
                r.parts[b] = 0;
            }
        }
        r.on = false;
        const World::Entity& e = m_world.m_entities[a.owner];
        if (e.parts3[3] != kNone)
        {
            m_colliders[e.parts3[3]].off = false;
        }
    }

    // --- Joints ---

    bool Space::addJoint(Joint3& j, const Vec3& atA, const Vec3& atB)
    {
        const World::Entity* ea = m_world.find(j.a);
        const World::Entity* eb = j.b ? m_world.find(j.b) : nullptr;
        if (ea == nullptr || ea->parts3[0] == kNone || (j.b && (eb == nullptr || eb->parts3[0] == kNone)) || j.a == j.b)
        {
            return false;
        }
        // Kept in each one's own space, so that they turn and move with it.
        const Spatial& sa = m_spatials[ea->parts3[0]];
        j.localA = sa.world.inverse().transformPoint(atA);
        j.axisA = sa.turn.conjugate().rotate(j.axisA);
        j.refA = sa.turn.conjugate().rotate(j.refA);
        if (eb)
        {
            const Spatial& sb = m_spatials[eb->parts3[0]];
            j.localB = sb.world.inverse().transformPoint(atB);
            j.axisB = sb.turn.conjugate().rotate(j.axisB);
            j.refB = sb.turn.conjugate().rotate(j.refB);
        }
        else
        {
            j.localB = atB;
        }
        if (j.length < 0)
        {
            j.length = (atB - atA).length();
        }
        return m_joints3.push(j);
    }

    bool Space::pin(u32 a, u32 b, const Vec3& at, float swing)
    {
        Joint3 j = {};
        j.kind = JointKind::Pin;
        j.a = a;
        j.b = b;
        if (swing > 0)
        {
            // Measured along the way from the pin to a's middle, as it is now.
            const Spatial* s = getSpatial(a);
            Vec3 arm = s ? s->place - at : Vec3();
            arm = arm.dot(arm) > 1e-8f ? arm.normalized() : Vec3(0, -1, 0);
            j.axisA = j.axisB = arm;
            j.cone = swing;
        }
        return addJoint(j, at, at);
    }

    bool Space::hinge(u32 a, u32 b, const Vec3& at, const Vec3& axis, float low, float high)
    {
        if (axis.dot(axis) < 1e-8f)
        {
            return false;
        }
        Joint3 j = {};
        j.kind = JointKind::Hinge;
        j.a = a;
        j.b = b;
        j.axisA = j.axisB = axis.normalized();
        if (low < high)
        {
            j.low = low;
            j.high = high;
            j.refA = j.refB = (fabsf(j.axisA.x) > 0.7f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).cross(j.axisA).normalized();
        }
        return addJoint(j, at, at);
    }

    bool Space::rope(u32 a, u32 b, const Vec3& atA, const Vec3& atB, float length)
    {
        Joint3 j = {};
        j.kind = JointKind::Rope;
        j.a = a;
        j.b = b;
        j.length = length;
        return addJoint(j, atA, atB);
    }

    bool Space::spring(u32 a, u32 b, const Vec3& atA, const Vec3& atB, float stiffness, float damping, float length)
    {
        Joint3 j = {};
        j.kind = JointKind::Spring;
        j.a = a;
        j.b = b;
        j.length = length;
        j.stiffness = stiffness > 0 ? stiffness : 0;
        j.damping = damping > 0 ? damping : 0;
        return addJoint(j, atA, atB);
    }

    void Space::unjoin(u32 id)
    {
        for (u32 i = 0; i < m_joints3.count();)
        {
            if (id == 0 || m_joints3[i].a == id || m_joints3[i].b == id)
            {
                m_joints3.swapRemove(i);
                continue;
            }
            i++;
        }
    }

    // Where each end is, how hard it is to move, and how far out it is, for this step. Sequential impulses, as for
    // contacts; a spring is a soft constraint (Erin Catto's), the others are pushed back by a fifth of their error.
    void Space::prepareJoints(float dt)
    {
        if (m_joints3.count() == 0)
        {
            return;
        }
        if (!m_rigidOf.reserve(m_world.m_entities.count()))
        {
            return;
        }
        m_rigidOf.resize(m_world.m_entities.count());
        for (u32& r : m_rigidOf)
        {
            r = kNone;
        }
        for (u32 i = 0; i < m_rigid.count(); i++)
        {
            if (m_rigid[i].entity != kNone && m_rigid[i].entity < m_rigidOf.count())
            {
                m_rigidOf[m_rigid[i].entity] = i;
            }
        }
        for (u32 i = 0; i < m_joints3.count();)
        {
            Joint3& j = m_joints3[i];
            const World::Entity* ea = m_world.find(j.a);
            const World::Entity* eb = j.b ? m_world.find(j.b) : nullptr;
            // Gone with what it held.
            if (ea == nullptr || ea->parts3[0] == kNone || (j.b && (eb == nullptr || eb->parts3[0] == kNone)))
            {
                m_joints3.swapRemove(i);
                continue;
            }
            i++;
            const u32 indexA = j.a & ((1u << World::kIndexBits) - 1), indexB = j.b & ((1u << World::kIndexBits) - 1);
            j.rigidA = m_rigidOf[indexA];
            j.rigidB = j.b ? m_rigidOf[indexB] : kNone;
            j.active = j.rigidA != kNone && (j.b == 0 || j.rigidB != kNone);
            if (!j.active)
            {
                continue;
            }
            Rigid& a = m_rigid[j.rigidA];
            Rigid none = {};
            Rigid& b = eb ? m_rigid[j.rigidB] : none;
            if (!j.known)
            {
                const Spatial& sa = m_spatials[ea->parts3[0]];
                j.bodyA = a.turn.conjugate().rotate(sa.world.transformPoint(j.localA) - a.place);
                j.bodyAxisA = a.turn.conjugate().rotate(sa.turn.rotate(j.axisA));
                j.bodyRefA = a.turn.conjugate().rotate(sa.turn.rotate(j.refA));
                if (eb)
                {
                    const Spatial& sb = m_spatials[eb->parts3[0]];
                    j.bodyB = b.turn.conjugate().rotate(sb.world.transformPoint(j.localB) - b.place);
                    j.bodyAxisB = b.turn.conjugate().rotate(sb.turn.rotate(j.axisB));
                    j.bodyRefB = b.turn.conjugate().rotate(sb.turn.rotate(j.refB));
                }
                else
                {
                    j.bodyB = j.localB;
                    j.bodyAxisB = j.axisB;
                    j.bodyRefB = j.refB;
                }
                j.known = true;
            }
            const Vec3 worldA = a.place + a.turn.rotate(j.bodyA);
            const Vec3 worldB = eb ? b.place + b.turn.rotate(j.bodyB) : j.bodyB;
            j.fromA = worldA - a.place;
            j.fromB = eb ? worldB - b.place : Vec3();
            // Nothing that is jointed sleeps: what it hangs from may move.
            const auto wake = [&](Rigid& r)
            {
                if (r.body != kNone)
                {
                    r.still = false;
                    m_bodies[r.body].still = 0;
                }
            };
            wake(a);
            if (eb)
            {
                wake(m_rigid[j.rigidB]);
            }
            const float beta = 0.2f / dt;
            const Vec3 gap = worldB - worldA;
            j.softness = 0;
            if (j.kind == JointKind::Pin || j.kind == JointKind::Hinge)
            {
                for (u32 k = 0; k < 3; k++)
                {
                    j.bias[k] = (k == 0 ? gap.x : k == 1 ? gap.y : gap.z) * beta;
                }
            }
            else
            {
                const float far = gap.length();
                j.axis = far > 1e-5f ? gap * (1 / far) : Vec3(0, 1, 0);
                const float error = far - j.length;
                if (j.kind == JointKind::Spring && j.stiffness > 0)
                {
                    // gamma and beta of a soft constraint: as if a spring and a damper were between them.
                    const float softer = dt * (j.damping + dt * j.stiffness);
                    j.softness = softer > 0 ? 1 / softer : 0;
                    j.bias[0] = softer > 0 ? error * dt * j.stiffness / softer : 0;
                }
                else
                {
                    j.bias[0] = error > 0 ? error * beta : error / dt;   // a slack rope lets them come closer
                }
            }
            if (j.kind == JointKind::Pin && j.cone > 0)
            {
                // Swung further than it may: turned back about the way across both axes, never pulled further.
                const Vec3 axisA = a.turn.rotate(j.bodyAxisA).normalized();
                const Vec3 axisB = eb ? b.turn.rotate(j.bodyAxisB).normalized() : j.bodyAxisB.normalized();
                const Vec3 across = axisA.cross(axisB);
                const float sine = across.length();
                const float angle = atan2f(sine, axisA.dot(axisB));
                j.turnMass[0] = 0;
                j.turnImpulse[0] = 0;
                j.stopMass = 0;
                j.stopImpulse = 0;
                const Vec3 arm = a.place - worldA;
                const float reach = arm.length();
                const float along = reach > 0.05f ? axisA.dot(arm) / reach : 0;
                if (angle > j.cone && sine > 1e-5f && fabsf(along) > 0.5f)
                {
                    // Its middle, moving on away from where it may be, is stopped by its own weight: better than
                    // turning it back alone when it is small and far from the pin. The axis may point either way along it.
                    j.stopWay = (axisA - axisB * axisA.dot(axisB)).normalized() * (along > 0 ? 1.0f : -1.0f);
                    j.stopFromB = eb ? a.place - b.place : Vec3();
                    const auto moving = [](const Rigid& r) { return r.still ? 0.0f : r.inverseMass; };
                    const Vec3 turnB = j.stopFromB.cross(j.stopWay);
                    const float k = moving(a) + moving(b) + inertia(b, turnB).dot(turnB);
                    j.stopMass = k > 0 ? 1 / k : 0;
                    j.stopBias = (angle - j.cone) * reach * beta;
                }
                else if (angle > j.cone && sine > 1e-5f)
                {
                    j.across[0] = across * (1 / sine);
                    j.turnBias[0] = (angle - j.cone) * beta;
                    const float turn = inertia(a, j.across[0]).dot(j.across[0]) + inertia(b, j.across[0]).dot(j.across[0]);
                    j.turnMass[0] = turn > 0 ? 1 / turn : 0;
                }
            }
            if (j.kind == JointKind::Hinge)
            {
                // The axis as each sees it: what turns B's onto A's is put right, about the two ways across it.
                const Vec3 axisA = a.turn.rotate(j.bodyAxisA).normalized();
                const Vec3 axisB = eb ? b.turn.rotate(j.bodyAxisB).normalized() : j.bodyAxisB;
                j.axis = axisA;
                Vec3 across0, across1;
                const Vec3 n = axisA;
                across0 = (fabsf(n.x) > 0.7f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).cross(n).normalized();
                across1 = n.cross(across0);
                j.across[0] = across0;
                j.across[1] = across1;
                const Vec3 wrong = axisA.cross(axisB);
                j.turnBias[0] = -wrong.dot(across0) * beta;
                j.turnBias[1] = -wrong.dot(across1) * beta;
                // How far A has turned about it from where it began on B, and whether that is too far.
                j.limitSide = 0;
                if (j.low < j.high)
                {
                    const Vec3 ra = a.turn.rotate(j.bodyRefA);
                    const Vec3 rb = eb ? b.turn.rotate(j.bodyRefB) : j.bodyRefB;
                    const float angle = atan2f(rb.cross(ra).dot(axisA), rb.dot(ra));
                    j.limitSide = angle < j.low ? 1.0f : angle > j.high ? -1.0f : 0.0f;
                    j.limitBias = (angle < j.low ? j.low - angle : angle - j.high) * beta;
                    const float turn = inertia(a, axisA).dot(axisA) + inertia(b, axisA).dot(axisA);
                    j.limitMass = turn > 0 ? 1 / turn : 0;
                }
                j.limitImpulse = 0;
            }

            // How hard each way is to move, and last step's pushes again to begin with.
            const auto moving = [](const Rigid& r) { return r.still ? 0.0f : r.inverseMass; };
            const auto resist = [&](const Vec3& n)
            {
                const float k = moving(a) + moving(b) + inertia(a, j.fromA.cross(n)).cross(j.fromA).dot(n) + inertia(b, j.fromB.cross(n)).cross(j.fromB).dot(n);
                return k + j.softness > 0 ? 1 / (k + j.softness) : 0.0f;
            };
            if (j.kind == JointKind::Pin || j.kind == JointKind::Hinge)
            {
                j.mass[0] = resist(Vec3(1, 0, 0));
                j.mass[1] = resist(Vec3(0, 1, 0));
                j.mass[2] = resist(Vec3(0, 0, 1));
                pushJoint(a, b, j, Vec3(j.impulse[0], j.impulse[1], j.impulse[2]));
            }
            else
            {
                j.mass[0] = resist(j.axis);
                pushJoint(a, b, j, j.axis * j.impulse[0]);
            }
            if (j.kind == JointKind::Hinge)
            {
                for (u32 k = 0; k < 2; k++)
                {
                    const Vec3& t = j.across[k];
                    const float turn = inertia(a, t).dot(t) + inertia(b, t).dot(t);
                    j.turnMass[k] = turn > 0 ? 1 / turn : 0;
                    turnJoint(a, b, t * j.turnImpulse[k]);
                }
            }
        }
    }

    void Space::pushJoint(Rigid& a, Rigid& b, const Joint3& j, const Vec3& impulse)
    {
        if (!a.still)
        {
            a.velocity = a.velocity - impulse * a.inverseMass;
            a.spin = a.spin - inertia(a, j.fromA.cross(impulse));
        }
        if (!b.still)
        {
            b.velocity = b.velocity + impulse * b.inverseMass;
            b.spin = b.spin + inertia(b, j.fromB.cross(impulse));
        }
    }

    void Space::turnJoint(Rigid& a, Rigid& b, const Vec3& angular)
    {
        if (!a.still)
        {
            a.spin = a.spin - inertia(a, angular);
        }
        if (!b.still)
        {
            b.spin = b.spin + inertia(b, angular);
        }
    }

    void Space::solveJoints()
    {
        Rigid none = {};
        for (Joint3& j : m_joints3)
        {
            if (!j.active)
            {
                continue;
            }
            Rigid& a = m_rigid[j.rigidA];
            Rigid& b = j.rigidB != kNone ? m_rigid[j.rigidB] : none;
            const Vec3 apart = (b.velocity + b.spin.cross(j.fromB)) - (a.velocity + a.spin.cross(j.fromA));
            if (j.kind == JointKind::Pin || j.kind == JointKind::Hinge)
            {
                const Vec3 ways[3] = { Vec3(1, 0, 0), Vec3(0, 1, 0), Vec3(0, 0, 1) };
                for (u32 k = 0; k < 3; k++)
                {
                    const Vec3 now = (b.velocity + b.spin.cross(j.fromB)) - (a.velocity + a.spin.cross(j.fromA));
                    const float more = (-j.bias[k] - now.dot(ways[k])) * j.mass[k];
                    j.impulse[k] += more;
                    pushJoint(a, b, j, ways[k] * more);
                }
            }
            else if (j.kind == JointKind::Rope)
            {
                const float before = j.impulse[0];
                j.impulse[0] = fminf(0.0f, before + (-j.bias[0] - apart.dot(j.axis)) * j.mass[0]);
                pushJoint(a, b, j, j.axis * (j.impulse[0] - before));
            }
            else
            {
                const float more = -(apart.dot(j.axis) + j.bias[0] + j.softness * j.impulse[0]) * j.mass[0];
                j.impulse[0] += more;
                pushJoint(a, b, j, j.axis * more);
            }
            if (j.kind == JointKind::Pin && j.stopMass > 0)
            {
                const Vec3 b2 = b.velocity + b.spin.cross(j.stopFromB);
                const float along = (a.velocity - b2).dot(j.stopWay);
                const float before = j.stopImpulse;
                j.stopImpulse = fminf(0.0f, before + (-j.stopBias - along) * j.stopMass);
                const Vec3 push = j.stopWay * (j.stopImpulse - before);
                if (!a.still)
                {
                    a.velocity = a.velocity + push * a.inverseMass;
                }
                if (!b.still)
                {
                    b.velocity = b.velocity - push * b.inverseMass;
                    b.spin = b.spin - inertia(b, j.stopFromB.cross(push));
                }
            }
            if (j.kind == JointKind::Pin && j.turnMass[0] > 0)
            {
                // A turning toward B about the way across closes the angle; it may close, never open.
                const Vec3& t = j.across[0];
                const float before = j.turnImpulse[0];
                j.turnImpulse[0] = fminf(0.0f, before + (-j.turnBias[0] - (b.spin - a.spin).dot(t)) * j.turnMass[0]);
                turnJoint(a, b, t * (j.turnImpulse[0] - before));
            }
            if (j.kind == JointKind::Hinge && j.limitSide != 0)
            {
                // Turned too far: turned back, never held further.
                const float s = j.limitSide;
                const float now = (a.spin - b.spin).dot(j.axis) * s;
                const float before = j.limitImpulse;
                j.limitImpulse = fmaxf(0.0f, before + (j.limitBias - now) * j.limitMass);
                turnJoint(a, b, j.axis * (-s * (j.limitImpulse - before)));
            }
            if (j.kind == JointKind::Hinge)
            {
                for (u32 k = 0; k < 2; k++)
                {
                    const Vec3& t = j.across[k];
                    const float more = (j.turnBias[k] - (b.spin - a.spin).dot(t)) * j.turnMass[k];
                    j.turnImpulse[k] += more;
                    turnJoint(a, b, t * more);
                }
            }
        }
    }
}
