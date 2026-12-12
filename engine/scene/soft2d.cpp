#include "scene/world.h"
#include "base/math.h"
#include "scene/solver_common.h"

#include <math.h>

// Soft bodies on the plane: a skin of points round an outline, moved as they were moving (Verlet), each kept so far from
// the next and the one after by springs, the whole kept as full as it was (its area, times its pressure) and pulled back
// toward its own shape as it now turns (shape matching), as soft.cpp does in space. They are kept out of every collider
// the rigid bodies meet, walls, chains and solid tiles among them, and out of each other; what moves is pushed as hard as
// it was hit, so a jelly knocks a tower of crates down. Its entity is moved to its middle and turned as it turns, and its
// look is drawn over the skin, bent as the skin is.
namespace nx
{
    namespace
    {
#if defined(NX_GPU_D3D8)
        constexpr u32 kSubsteps = 4;   // the original Xbox
#else
        constexpr u32 kSubsteps = 8;
#endif
        constexpr float kPi = 3.14159265f;

        float cross(Vec2 a, Vec2 b)
        {
            return a.x * b.y - a.y * b.x;
        }

        Vec2 turned(Vec2 v, float c, float s)
        {
            return { v.x * c - v.y * s, v.x * s + v.y * c };
        }

        // Twice the area inside points, with its sign: which way round they go.
        float twiceArea(const Vec2* p, u32 n)
        {
            float a = 0;
            for (u32 i = 0; i < n; i++)
            {
                a += cross(p[i], p[(i + 1) % n]);
            }
            return a;
        }

        bool inside(const Vec2* p, u32 n, Vec2 q)
        {
            bool in = false;
            for (u32 i = 0, j = n - 1; i < n; j = i++)
            {
                if ((p[i].y > q.y) != (p[j].y > q.y) && q.x < (p[j].x - p[i].x) * (q.y - p[i].y) / (p[j].y - p[i].y) + p[i].x)
                {
                    in = !in;
                }
            }
            return in;
        }

        // Where a ray from inside a shape, from a middle through a place, comes out of the skin: past the place, the
        // nearest. Where it can't be found, the place itself.
        Vec2 exitFrom(const Vec2* p, u32 n, Vec2 middle, Vec2 place)
        {
            const Vec2 d = place - middle;
            float best = 1e30f;
            for (u32 i = 0; i < n; i++)
            {
                const Vec2 a = p[i], e = p[(i + 1) % n] - a;
                const float denom = cross(d, e);
                if (fabsf(denom) < 1e-12f)
                {
                    continue;
                }
                const Vec2 w = a - middle;
                const float t = cross(w, e) / denom, u = cross(w, d) / denom;
                if (u >= 0 && u <= 1 && t >= 1 && t < best)
                {
                    best = t;
                }
            }
            return best < 1e29f ? middle + d * best : place;
        }

        // The nearest place on a line from a to b.
        Vec2 nearestOn(Vec2 a, Vec2 b, Vec2 q)
        {
            const Vec2 ab = b - a;
            const float length = ab.dot(ab);
            const float t = length > 1e-12f ? clampFloat((q - a).dot(ab) / length, 0, 1) : 0;
            return a + ab * t;
        }
    }

    struct World::SoftBody2
    {
        // Who it pressed on in the last step, for contact(): the sums of where and which way, and how hard.
        struct Pressed
        {
            u32 other;
            Vec2 at, normal;
            float impulse;
            u32 count;
        };

        u32 owner = 0;               // id
        u8 group = 0;                // its collider's, if it has one, for what goes through what
        u16 passes = 0;              // groups it goes through
        float mass = 1, pointMass = 1, stiffness = 0.5f, pressure = 1, area = 0, thick = 2, reach = 0;
        float angle = 0;             // radians, as it is turned now from how it was made
        Vec2 middle;
        Vec2 placed;                 // where it put its entity, and how it turned it, in degrees
        float turnedTo = 0;
        Vec2 written;                // the velocity it gave its body, so a change from the game is seen
        float step = 1 / 480.0f;
        float low[2], high[2];       // its bounds this step, with room to move
        GrowArray<Vec2> places, befores, rests, origins;   // rests about its middle; origins about its entity, as made
        GrowArray<float> lengths;    // to the next point, then to the one after
        GrowArray<Pressed> pressed;
    };

    World::SoftBody2* World::findSoft(u32 id) const
    {
        for (SoftBody2* s : m_softs)
        {
            if (s->owner == id)
            {
                return s;
            }
        }
        return nullptr;
    }

    bool World::isSoft(u32 id) const { return id && findSoft(id) != nullptr; }

    void World::removeSoft(u32 index)
    {
        SoftBody2* s = m_softs[index];
        if (Body* b = getBody(s->owner))
        {
            b->soft = false;
        }
        destroy(s);
        m_softs.swapRemove(index);
    }

    void World::forgetSoft(u32 entityIndex)
    {
        for (u32 i = m_softs.count(); i-- > 0;)
        {
            if ((m_softs[i]->owner & ((1u << kIndexBits) - 1)) == entityIndex)
            {
                destroy(m_softs[i]);
                m_softs.swapRemove(i);
            }
        }
    }

    bool World::softBody(u32 id, const Vec2* outline, u32 count, float mass, float stiffness, float pressure)
    {
        Entity* e = find(id);
        if (e == nullptr || outline == nullptr || count < 3 || count > kMostSkin)
        {
            return false;
        }
        u32 used = 0;
        for (const SoftBody2* other : m_softs)
        {
            used += other->owner == id ? 0 : other->places.count();
        }
        if (used + count > kMostSoftPoints)
        {
            return false;
        }
        if (findSoft(id))
        {
            for (u32 i = 0; i < m_softs.count(); i++)
            {
                if (m_softs[i]->owner == id)
                {
                    removeSoft(i);
                    break;
                }
            }
        }
        Body* body = this->body(id);
        SoftBody2* s = create<SoftBody2>(MemTag::Scene);
        if (s == nullptr || body == nullptr || !m_softs.reserve(m_softs.count() + 1))
        {
            destroy(s);
            return false;
        }
        s->owner = id;
        s->mass = mass > 0.001f ? mass : 0.001f;
        s->stiffness = clampFloat(stiffness, 0, 1);
        s->pressure = clampFloat(pressure, 0.2f, 4);
        s->pointMass = s->mass / static_cast<float>(count);
        const float* m = e->world;
        const Vec2 origin(m[4], m[5]);
        float around = 0;
        for (u32 i = 0; i < count; i++)
        {
            // As it is scaled and turned now, without its parent: a soft body moves alone.
            const Vec2 o = outline[i];
            const Vec2 p = origin + Vec2(m[0] * o.x + m[2] * o.y, m[1] * o.x + m[3] * o.y);
            s->places.push(p);
            s->befores.push(p);
            s->origins.push(o);
        }
        Vec2 middle;
        for (const Vec2& p : s->places)
        {
            middle = middle + p;
        }
        middle = middle / static_cast<float>(count);
        for (u32 i = 0; i < count; i++)
        {
            const Vec2 r = s->places[i] - middle;
            s->rests.push(r);
            s->reach = fmaxf(s->reach, squareRoot(r.dot(r)));
            const Vec2 next = s->places[(i + 1) % count] - s->places[i];
            around += squareRoot(next.dot(next));
        }
        for (u32 i = 0; i < count; i++)
        {
            const Vec2 a = s->places[(i + 1) % count] - s->places[i];
            s->lengths.push(squareRoot(a.dot(a)));
        }
        for (u32 i = 0; i < count; i++)
        {
            const Vec2 b = s->places[(i + 2) % count] - s->places[i];
            s->lengths.push(squareRoot(b.dot(b)));
        }
        s->area = twiceArea(s->places.begin(), count) * 0.5f;
        // As thick as a third of the way between points, so that little gets between them.
        s->thick = clampFloat(around / static_cast<float>(count) * 0.35f, 1, 8);
        s->middle = middle;
        // Its entity is at its middle from now on, its look about that, and moves alone.
        if (e->parent != kNone)
        {
            setParent(id, 0);
            e = find(id);
        }
        e->position = middle;
        e->rotation = 0;
        s->placed = middle;
        s->turnedTo = 0;
        body->soft = true;
        body->mass = 0;
        body->gravity = body->gravity != 0 ? body->gravity : 1;
        s->written = body->velocity;
        if (body->velocity.dot(body->velocity) > 0)
        {
            for (u32 i = 0; i < count; i++)
            {
                s->befores[i] = s->places[i] - body->velocity * s->step;
            }
        }
        m_softs.push(s);
        m_orderDirty = true;
        return true;
    }

    bool World::pushSoft(u32 id, Vec2 place, Vec2 velocity, float reach)
    {
        SoftBody2* s = findSoft(id);
        if (s == nullptr)
        {
            return false;
        }
        for (u32 i = 0; i < s->places.count(); i++)
        {
            float amount = 1;
            if (reach > 0)
            {
                const Vec2 d = s->places[i] - place;
                const float distance = squareRoot(d.dot(d));
                amount = distance >= reach ? 0 : 1 - distance / reach;
            }
            s->befores[i] = s->befores[i] - velocity * (amount * s->step);
        }
        return true;
    }

    u32 World::softPoints(u32 id, Vec2* out, u32 most) const
    {
        const SoftBody2* s = findSoft(id);
        if (s == nullptr)
        {
            return 0;
        }
        const u32 n = s->places.count() < most ? s->places.count() : most;
        for (u32 i = 0; i < n; i++)
        {
            out[i] = s->places[i];
        }
        return n;
    }

    void World::moveSofts(float dt)
    {
        for (u32 i = m_softs.count(); i-- > 0;)
        {
            const Entity* e = find(m_softs[i]->owner);
            if (e == nullptr || e->dying || getBody(m_softs[i]->owner) == nullptr)
            {
                removeSoft(i);
            }
            else
            {
                const Collider* own = getCollider(m_softs[i]->owner);
                m_softs[i]->group = own ? own->group : 0;
                m_softs[i]->passes = e->passes;
            }
        }
        if (m_softs.count() == 0 || dt <= 0)
        {
            return;
        }
        dt = fminf(dt, 1 / 30.0f);
        const float step = dt / static_cast<float>(kSubsteps);

        for (SoftBody2* s : m_softs)
        {
            Entity& e = *find(s->owner);
            Body& b = *getBody(s->owner);
            const u32 count = s->places.count();
            Vec2* places = s->places.begin();
            Vec2* befores = s->befores.begin();
            // Moved, turned or set going by the game since: all of it, as it was.
            const Vec2 by = e.position - s->placed;
            const float turn = (e.rotation - s->turnedTo) * (kPi / 180);
            const Vec2 sped = b.velocity - s->written;
            const float c = cosf(turn), sn = sinf(turn);
            const bool turning = fabsf(turn) > 1e-6f;
            for (u32 i = 0; i < count; i++)
            {
                // Rescaled to this step's length, so it goes on as fast.
                Vec2 v = (places[i] - befores[i]) * (step / s->step);
                if (turning)
                {
                    places[i] = s->middle + turned(places[i] - s->middle, c, sn);
                    v = turned(v, c, sn);
                }
                places[i] = places[i] + by;
                befores[i] = places[i] - v - sped * step;
            }
            s->middle = s->middle + by;
            s->angle += turning ? turn : 0;
            s->step = step;
            s->pressed.clear();
            // Where it could get to this step, for what it may touch.
            float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
            for (u32 i = 0; i < count; i++)
            {
                x0 = fminf(x0, places[i].x);
                x1 = fmaxf(x1, places[i].x);
                y0 = fminf(y0, places[i].y);
                y1 = fmaxf(y1, places[i].y);
            }
            const Vec2 v = (places[0] - befores[0]) / step;
            const float room = s->thick + 4 + (fabsf(v.x) + fabsf(v.y)) * dt;
            s->low[0] = x0 - room;
            s->high[0] = x1 + room;
            s->low[1] = y0 - room;
            s->high[1] = y1 + room;
        }

        // How a point leaves something it has gone into: out along n by depth; met as a wall would meet it, or as a body
        // with mass, which is pushed back as hard as it was pressed.
        const auto meet = [&](SoftBody2& s, u32 i, Rigid& r, Vec2 n, float depth, Vec2 at)
        {
            Vec2& p = s.places[i];
            Vec2& before = s.befores[i];
            const Vec2 v = (p - before) / step;
            const Vec2 from = at - r.position;
            const Vec2 surface = r.body != kNone ? r.velocity + Vec2(-r.turning * from.y, r.turning * from.x) : Vec2();
            const Vec2 relative = v - surface;
            const float into = relative.dot(n);
            Vec2 after = v;
            float impulse = 0;
            if (into < 0)
            {
                const float massR = r.body != kNone && r.inverseMass > 0 ? 1 / r.inverseMass : 0;
                // How much of the meeting the point takes: all of it against a wall.
                const float effective = massR > 0 ? s.pointMass * massR / (s.pointMass + massR) : s.pointMass;
                impulse = -into * effective;
                after = v + n * (impulse / s.pointMass);
                // Rubbing along it.
                const Vec2 along = relative - n * into;
                after = after - along * clampFloat(0.35f + r.friction * 0.4f, 0, 0.95f) * (1 - s.stiffness * 0.3f);
                if (massR > 0)
                {
                    // A skin springing back after what is already going away gives it less: it soaks up a blow more than
                    // it gives it back.
                    const Vec2 j = n * -(impulse * (surface.dot(n) < 0 ? 0.35f : 1.0f));
                    r.velocity = r.velocity + j * r.inverseMass;
                    r.turning += cross(from, j) * r.inverseInertia;
                }
            }
            p = p + n * depth;
            before = p - after * step;
            // Kept for contact(): which way from the soft body to what it met.
            const u32 other = r.body == kNone && r.shape == Shape::Box && r.count == 0 && (r.id >> kIndexBits) == 0 ? 0 : idOf(r.entity);
            for (SoftBody2::Pressed& k : s.pressed)
            {
                if (k.other == other)
                {
                    k.at = k.at + at;
                    k.normal = k.normal - n;
                    k.impulse += impulse;
                    k.count++;
                    return;
                }
            }
            s.pressed.push({ other, at, -n, impulse, 1 });
        };

        // What moves goes on moving through the steps, as it is pushed, so that a skin pressed against it doesn't
        // press on and on where it was and throw it away; it is put back after, for the solver to move.
        const auto shift = [&](Rigid& r, Vec2 by)
        {
            r.position = r.position + by;
            for (u32 k = 0; k < r.count; k++)
            {
                r.points[k] = r.points[k] + by;
            }
            r.minX += by.x;
            r.maxX += by.x;
            r.minY += by.y;
            r.maxY += by.y;
        };
        m_softScratch.clear();
        for (const Rigid& r : m_rigid)
        {
            m_softScratch.push(r.position);
        }
        const bool saved = m_softScratch.count() == m_rigid.count();

        for (u32 sub = 0; sub < kSubsteps; sub++)
        {
            if (saved)
            {
                for (Rigid& r : m_rigid)
                {
                    if (r.body != kNone && r.inverseMass > 0)
                    {
                        shift(r, r.velocity * step);
                    }
                }
            }
            for (SoftBody2* s : m_softs)
            {
                const Body& b = *getBody(s->owner);
                Vec2* places = s->places.begin();
                Vec2* befores = s->befores.begin();
                const u32 count = s->places.count();

                // On as it was moving, and down.
                const float kept = clampFloat(1 - b.drag * step, 0, 1) * 0.9995f;
                const Vec2 fall = m_gravity * (b.gravity * step * step);
                for (u32 i = 0; i < count; i++)
                {
                    const Vec2 moved = (places[i] - befores[i]) * kept + fall;
                    befores[i] = places[i];
                    places[i] = places[i] + moved;
                }

                // The springs, as stiff as it is: to the next point, and to the one after, which keeps it from folding.
                // Weak when soft: a skin that keeps every length and all it holds can only be round, so a soft one has to
                // stretch to flatten.
                const float springy = 0.008f + 0.6f * s->stiffness * s->stiffness;
                for (u32 k = 0; k < count * 2; k++)
                {
                    const u32 i = k % count, j = (i + (k < count ? 1 : 2)) % count;
                    const Vec2 d = places[j] - places[i];
                    const float length = squareRoot(d.dot(d));
                    if (length < 1e-6f)
                    {
                        continue;
                    }
                    const Vec2 by = d * ((length - s->lengths[k]) / length * 0.5f * (k < count ? springy : springy * 0.3f));
                    places[i] = places[i] + by;
                    places[j] = places[j] - by;
                }

                // As full as it should be: each point moved along the way that grows it most.
                float sum = 0;
                const float area = twiceArea(places, count) * 0.5f;
                for (u32 i = 0; i < count; i++)
                {
                    const Vec2 before = places[(i + count - 1) % count], after = places[(i + 1) % count];
                    const Vec2 g(0.5f * (after.y - before.y), 0.5f * (before.x - after.x));
                    sum += g.dot(g);
                }
                if (sum > 1e-12f)
                {
                    // A part of the way each step, so a dent comes back out over a few, not all at once.
                    const float lambda = (s->area * s->pressure - area) / sum * (0.03f + 0.17f * s->stiffness * s->stiffness);
                    // The gradient of each point from where they all were, so each moves as the others do.
                    // Each from where its neighbours were before this, so all move as one.
                    const Vec2 first = places[0], last = places[count - 1];
                    Vec2 previous = last;
                    for (u32 i = 0; i < count; i++)
                    {
                        const Vec2 after = i + 1 < count ? places[i + 1] : first;
                        const Vec2 here = places[i];
                        places[i] = here + Vec2(0.5f * (after.y - previous.y), 0.5f * (previous.x - after.x)) * lambda;
                        previous = here;
                    }
                }

                // Its wobble dies away: each point's motion apart from how the whole goes and turns is lost a little,
                // more as it is stiffer, so a jelly quivers and a rubber ball doesn't ring.
                {
                    Vec2 centre, going;
                    for (u32 i = 0; i < count; i++)
                    {
                        centre = centre + places[i];
                        going = going + (places[i] - befores[i]);
                    }
                    centre = centre / static_cast<float>(count);
                    going = going / static_cast<float>(count);
                    float spin = 0, inertia = 0;
                    for (u32 i = 0; i < count; i++)
                    {
                        const Vec2 r = places[i] - centre;
                        spin += cross(r, places[i] - befores[i]);
                        inertia += r.dot(r);
                    }
                    const float turning = inertia > 1e-9f ? spin / inertia : 0;
                    const float lose = 0.02f + 0.1f * s->stiffness;
                    for (u32 i = 0; i < count; i++)
                    {
                        const Vec2 r = places[i] - centre;
                        const Vec2 whole = going + Vec2(-turning * r.y, turning * r.x);
                        const Vec2 own = (places[i] - befores[i]) - whole;
                        befores[i] = befores[i] + own * lose;
                    }
                }

                // Back toward its own shape, as it is turned now.
                Vec2 middle;
                for (u32 i = 0; i < count; i++)
                {
                    middle = middle + places[i];
                }
                middle = middle / static_cast<float>(count);
                float across = 0, along = 0;
                for (u32 i = 0; i < count; i++)
                {
                    const Vec2 d = places[i] - middle;
                    across += cross(s->rests[i], d);
                    along += s->rests[i].dot(d);
                }
                s->angle = atan2f(across, along);
                s->middle = middle;
                const float c = cosf(s->angle), sn = sinf(s->angle);
                const float shaped = s->stiffness * s->stiffness * s->stiffness * 0.3f + 0.002f;
                for (u32 i = 0; i < count; i++)
                {
                    const Vec2 goal = middle + turned(s->rests[i], c, sn);
                    places[i] = places[i] + (goal - places[i]) * shaped;
                }
            }

            // Out of what is solid, each point as a little ball.
            for (SoftBody2* s : m_softs)
            {
                const u32 count = s->places.count();
                const float t = s->thick;
                for (u32 o = 0; o < m_rigidOrder.count(); o++)
                {
                    Rigid& r = m_rigid[m_rigidOrder[o]];
                    if (r.minX > s->high[0])
                    {
                        break;
                    }
                    if (r.maxX < s->low[0] || r.minY > s->high[1] || r.maxY < s->low[1] || ((s->passes >> r.group) & 1) ||
                        ((r.passes >> s->group) & 1))
                    {
                        continue;
                    }
                    for (u32 i = 0; i < count; i++)
                    {
                        const Vec2 p = s->places[i];
                        if (p.x < r.minX - t || p.x > r.maxX + t || p.y < r.minY - t || p.y > r.maxY + t)
                        {
                            continue;
                        }
                        if (r.shape == Shape::Circle)
                        {
                            const Vec2 d = p - r.position;
                            const float length = squareRoot(d.dot(d)), most = r.halfWidth + t;
                            if (length < most)
                            {
                                const Vec2 n = length > 1e-6f ? d / length : Vec2(0, -1);
                                meet(*s, i, r, n, most - length, r.position + n * r.halfWidth);
                            }
                        }
                        else if (r.shape == Shape::Box)
                        {
                            const Vec2 l = turned(p - r.position, r.c, -r.s);
                            const float ox = r.halfWidth + t - fabsf(l.x), oy = r.halfHeight + t - fabsf(l.y);
                            if (ox <= 0 || oy <= 0)
                            {
                                continue;
                            }
                            Vec2 n = ox < oy ? Vec2(l.x < 0 ? -1.0f : 1.0f, 0) : Vec2(0, l.y < 0 ? -1.0f : 1.0f);
                            if (r.oneWay)
                            {
                                // Held up only when it was above the top before.
                                const Vec2 was = turned(s->befores[i] - r.position, r.c, -r.s);
                                if (was.y > -r.halfHeight - t + 1)
                                {
                                    continue;
                                }
                                n = { 0, -1 };
                            }
                            const float depth = n.x != 0 ? ox : oy;
                            const Vec2 world = turned(n, r.c, r.s);
                            meet(*s, i, r, world, depth, p - world * t);
                        }
                        else if (r.count == 2)
                        {
                            // A piece of a chain: a line, met from either side.
                            const Vec2 q = nearestOn(r.points[0], r.points[1], p);
                            const Vec2 d = p - q;
                            const float length = squareRoot(d.dot(d));
                            if (length < t)
                            {
                                Vec2 n = length > 1e-6f ? d / length : r.normals[0];
                                if (r.oneWay && (n.dot(r.normals[0]) < 0.5f || r.normals[0].y > -0.3f))
                                {
                                    continue;
                                }
                                meet(*s, i, r, n, t - length, q);
                            }
                        }
                        else if (r.count >= 3)
                        {
                            // A convex polygon: out through the face it is nearest.
                            float best = -1e30f;
                            u32 face = 0;
                            for (u32 k = 0; k < r.count; k++)
                            {
                                const float apart = r.normals[k].dot(p - r.points[k]);
                                if (apart > best)
                                {
                                    best = apart;
                                    face = k;
                                }
                            }
                            if (best < t)
                            {
                                meet(*s, i, r, r.normals[face], t - best, p - r.normals[face] * best);
                            }
                        }
                    }
                }
            }

            // Out of each other: a point of one inside another goes out along the line from the other's middle, and the
            // side it went through the other way, as their weights say; and stops going in.
            for (SoftBody2* s : m_softs)
            {
                for (SoftBody2* o : m_softs)
                {
                    if (o == s || o->low[0] > s->high[0] || o->high[0] < s->low[0] || o->low[1] > s->high[1] || o->high[1] < s->low[1] ||
                        ((s->passes >> o->group) & 1) || ((o->passes >> s->group) & 1))
                    {
                        continue;
                    }
                    const u32 n = o->places.count();
                    Vec2 middle;
                    for (u32 k = 0; k < n; k++)
                    {
                        middle = middle + o->places[k];
                    }
                    middle = middle / static_cast<float>(n);
                    for (u32 i = 0; i < s->places.count(); i++)
                    {
                        Vec2& p = s->places[i];
                        if (!inside(o->places.begin(), n, p))
                        {
                            continue;
                        }
                        // The side it came in by: where a line from the other's middle through it comes out, so that
                        // one deep in goes back the way it came and not through the far side. Out of that straight.
                        const Vec2 exit = exitFrom(o->places.begin(), n, middle, p);
                        u32 side = 0;
                        float nearest = 1e30f;
                        for (u32 k = 0; k < n; k++)
                        {
                            const Vec2 q = nearestOn(o->places[k], o->places[(k + 1) % n], exit) - exit;
                            if (q.dot(q) < nearest)
                            {
                                nearest = q.dot(q);
                                side = k;
                            }
                        }
                        const Vec2 out = nearestOn(o->places[side], o->places[(side + 1) % n], p);
                        const Vec2 d = out - p;
                        const float length = squareRoot(d.dot(d));
                        if (length < 1e-6f)
                        {
                            continue;
                        }
                        const Vec2 normal = d / length;   // out of o
                        const u32 a = side, b = (side + 1) % n;
                        const float mine = s->pointMass, theirs = o->pointMass * 2;
                        const float share = theirs / (mine + theirs);
                        // Moved out without being set going by it: only what they were doing toward each other is lost.
                        const Vec2 mine_by = normal * (length * share), theirs_by = normal * -(length * (1 - share));
                        p = p + mine_by;
                        s->befores[i] = s->befores[i] + mine_by;
                        o->places[a] = o->places[a] + theirs_by;
                        o->befores[a] = o->befores[a] + theirs_by;
                        o->places[b] = o->places[b] + theirs_by;
                        o->befores[b] = o->befores[b] + theirs_by;
                        // Neither goes on into the other.
                        const Vec2 vp = (p - s->befores[i]) / step;
                        const Vec2 vo = ((o->places[a] - o->befores[a]) + (o->places[b] - o->befores[b])) / (2 * step);
                        const float into = (vp - vo).dot(normal);
                        float hard = 0;
                        if (into < 0)
                        {
                            hard = -into * mine * theirs / (mine + theirs);
                            s->befores[i] = s->befores[i] - normal * (hard / mine * step);
                            o->befores[a] = o->befores[a] + normal * (hard / theirs * step);
                            o->befores[b] = o->befores[b] + normal * (hard / theirs * step);
                        }
                        bool known = false;
                        for (SoftBody2::Pressed& k : s->pressed)
                        {
                            if (k.other == o->owner)
                            {
                                k.at = k.at + out;
                                k.normal = k.normal - normal;
                                k.impulse += hard;
                                k.count++;
                                known = true;
                                break;
                            }
                        }
                        if (!known)
                        {
                            s->pressed.push({ o->owner, out, -normal, hard, 1 });
                        }
                    }
                }
            }
        }

        if (saved)
        {
            for (u32 k = 0; k < m_rigid.count(); k++)
            {
                shift(m_rigid[k], m_softScratch[k] - m_rigid[k].position);
            }
        }

        // What moves doesn't go through: a body whose middle is inside the skin goes back out the way it is nearest,
        // as fast as it is sunk in, and the skin is pushed the other way as their weights say.
        for (SoftBody2* s : m_softs)
        {
            const u32 count = s->places.count();
            for (u32 o = 0; o < m_rigidOrder.count(); o++)
            {
                Rigid& r = m_rigid[m_rigidOrder[o]];
                if (r.minX > s->high[0])
                {
                    break;
                }
                if (r.body == kNone || r.position.x < s->low[0] || r.position.y < s->low[1] || r.position.y > s->high[1] ||
                    ((s->passes >> r.group) & 1) || ((r.passes >> s->group) & 1) || !inside(s->places.begin(), count, r.position))
                {
                    continue;
                }
                const Vec2 on = exitFrom(s->places.begin(), count, s->middle, r.position);
                const Vec2 d = on - r.position;
                const float nearest = d.dot(d);
                const float depth = squareRoot(nearest) + fmaxf(r.halfWidth, 1) * 0.5f;
                const Vec2 n = nearest > 1e-12f ? d / squareRoot(nearest) : Vec2(0, -1);
                const float into = r.velocity.dot(n), wanted = depth / dt * 0.4f;
                if (into >= wanted)
                {
                    continue;
                }
                const float change = wanted - into;
                r.velocity = r.velocity + n * change;
                const float massR = r.inverseMass > 0 ? 1 / r.inverseMass : 0;
                const Vec2 given = n * (change * massR / s->mass * step);
                for (Vec2& before : s->befores)
                {
                    before = before + given;
                }
            }
        }

        // Its entity to its middle, turned as it is, going as fast as it goes.
        for (SoftBody2* s : m_softs)
        {
            Entity& e = *find(s->owner);
            Body& b = *getBody(s->owner);
            const u32 count = s->places.count();
            Vec2 velocity;
            for (u32 i = 0; i < count; i++)
            {
                velocity = velocity + (s->places[i] - s->befores[i]);
            }
            velocity = velocity / (static_cast<float>(count) * step);
            float degrees = s->angle * (180 / kPi);
            if (!solver::keepable(s->middle, degrees) || !(velocity.dot(velocity) < 1e20f))
            {
                markDying(s->owner & ((1u << kIndexBits) - 1));
                continue;
            }
            e.position = s->placed = s->middle;
            e.rotation = s->turnedTo = degrees;
            b.velocity = s->written = velocity;
            b.onGround = false;
            for (const SoftBody2::Pressed& k : s->pressed)
            {
                b.onGround = b.onGround || (k.normal.y > 0.6f * static_cast<float>(k.count) && k.other != s->owner);
            }
        }
    }

    bool World::softContact(u32 a, u32 b, Vec2& at, Vec2& normal, float& impulse) const
    {
        for (u32 side = 0; side < 2; side++)
        {
            const SoftBody2* s = findSoft(side ? b : a);
            const u32 other = side ? a : b;
            if (s == nullptr)
            {
                continue;
            }
            for (const SoftBody2::Pressed& k : s->pressed)
            {
                if (k.other != other || k.count == 0)
                {
                    continue;
                }
                at = k.at / static_cast<float>(k.count);
                const float length = squareRoot(k.normal.dot(k.normal));
                normal = length > 1e-9f ? k.normal / length : Vec2(0, 1);
                normal = side ? -normal : normal;
                impulse = k.impulse;
                return true;
            }
        }
        return false;
    }

    // Its look over its skin: a picture laid over the shape it was made in and bent with it, or a colour filling it.
    bool World::drawSoft(Canvas& canvas, const Visual& v, float w, float h)
    {
        const SoftBody2* s = findSoft(idOf(v.owner));
        if (s == nullptr || v.look == Look::Text)
        {
            return false;
        }
        const u32 count = s->places.count();
        if (v.look != Look::Image)
        {
            canvas.polygon(s->places.begin(), count, v.color);
            return true;
        }
        const u32 frame = v.frame % (static_cast<u32>(v.columns) * v.rows);
        const float du = 1.0f / v.columns, dv = 1.0f / v.rows;
        const float u0 = static_cast<float>(frame % v.columns) * du, v0 = static_cast<float>(frame / v.columns) * dv;
        // A fan from its middle: the first point, then the skin round it.
        m_softScratch.clear();
        Vec2 centre, centreUv;
        for (u32 i = 0; i < count; i++)
        {
            centre = centre + s->places[i];
            const Vec2 o = s->origins[i];
            float u = clampFloat(o.x / (w > 0 ? w : 1) + 0.5f, 0, 1), t = clampFloat(o.y / (h > 0 ? h : 1) + 0.5f, 0, 1);
            u = v.flipX ? 1 - u : u;
            centreUv = centreUv + Vec2(u0 + u * du, v0 + t * dv);
        }
        m_softScratch.push(centre / static_cast<float>(count));
        for (u32 i = 0; i < count; i++)
        {
            m_softScratch.push(s->places[i]);
        }
        m_softScratch.push(centreUv / static_cast<float>(count));
        for (u32 i = 0; i < count; i++)
        {
            const Vec2 o = s->origins[i];
            float u = clampFloat(o.x / (w > 0 ? w : 1) + 0.5f, 0, 1), t = clampFloat(o.y / (h > 0 ? h : 1) + 0.5f, 0, 1);
            u = v.flipX ? 1 - u : u;
            m_softScratch.push(Vec2(u0 + u * du, v0 + t * dv));
        }
        if (m_softScratch.count() != (count + 1) * 2)
        {
            return true;
        }
        m_softIndices.clear();
        for (u32 i = 0; i < count; i++)
        {
            m_softIndices.push(0);
            m_softIndices.push(1 + i);
            m_softIndices.push(1 + (i + 1) % count);
        }
        if (m_softIndices.count() == count * 3)
        {
            canvas.mesh(v.asset, m_softScratch.begin(), m_softScratch.begin() + count + 1, nullptr, count + 1, m_softIndices.begin(), count * 3, v.color);
        }
        return true;
    }
}
