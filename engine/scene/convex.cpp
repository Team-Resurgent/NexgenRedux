#include "scene/space.h"
#include "scene/hulls.h"
#include "scene/world.h"
#include "assets/geometry.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <vector>

// Colliders that are convex hulls of what something looks like (see hulls.cpp): against each other and boxes, the
// separating-axis test over their faces and their edges, and, touching face to face, the one's face clipped by the
// other's, so that what rests on one rests on all of it; against balls, the nearest place on them; against capsules,
// their ends and middle; against triangles of a shell, as hulls of three corners. Where something is made of several
// hulls, each against what it meets, and the four that matter most of all they found.
namespace nx
{
    namespace
    {
        constexpr float kMargin = 0.01f;   // contacts are made a little before touching, as everywhere in physics3.cpp

        // A hull where it is now: its corners, its faces' planes, in the world.
        struct Placed
        {
            u32 count = 0, faces = 0, edges = 0;
            Vec3 points[kHullPointsMost];
            Vec3 normals[2 * kHullPointsMost];
            float distances[2 * kHullPointsMost];
            u16 first[2 * kHullPointsMost], corners[2 * kHullPointsMost];
            const u16* loops = nullptr;     // corners of faces, less pointBase
            const HullEdge* edgeList = nullptr;
            u32 pointBase = 0, faceBase = 0;
            Vec3 middle;
        };

        // Where a set is: its middle placed, turned, and each way stretched.
        struct Frame
        {
            Vec3 place, from, size, axes[3];
        };

        Vec3 toWorld(const Frame& f, const Vec3& p)
        {
            const Vec3 d = p - f.from;
            return f.place + f.axes[0] * (d.x * f.size.x) + f.axes[1] * (d.y * f.size.y) + f.axes[2] * (d.z * f.size.z);
        }

        void placeHull(const HullSet& set, const HullPiece& piece, const Frame& f, Placed& out)
        {
            out.count = piece.points;
            out.faces = piece.faces;
            out.edges = piece.edges;
            out.pointBase = piece.firstPoint;
            out.faceBase = piece.firstFace;
            out.loops = set.loops.begin();
            out.edgeList = set.edges.begin() + piece.firstEdge;
            Vec3 middle;
            for (u32 i = 0; i < piece.points; i++)
            {
                out.points[i] = toWorld(f, set.points[piece.firstPoint + i]);
                middle = middle + out.points[i];
            }
            out.middle = middle * (1.0f / static_cast<float>(piece.points));
            for (u32 i = 0; i < piece.faces; i++)
            {
                const HullFace& face = set.faces[piece.firstFace + i];
                // Stretched, a normal goes the other way to the stretch.
                const Vec3 n = face.normal;
                Vec3 w = f.axes[0] * (n.x / f.size.x) + f.axes[1] * (n.y / f.size.y) + f.axes[2] * (n.z / f.size.z);
                w = w.normalized();
                out.normals[i] = w;
                out.first[i] = face.first;
                out.corners[i] = face.count;
                out.distances[i] = w.dot(out.points[set.loops[face.first] - piece.firstPoint]);
            }
        }

        // A box as a hull: its eight corners (bit 0 x, 1 y, 2 z) and six faces, each round its normal.
        struct BoxShape
        {
            u16 loops[24];
            HullEdge edges[12];
            Vec3 normals[6];

            BoxShape()
            {
                for (u32 f = 0; f < 6; f++)
                {
                    const u32 a = f / 2, b = (a + 1) % 3, c = (a + 2) % 3;
                    const u32 side = f % 2 ? 1u << a : 0;
                    const u32 round[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
                    for (u32 k = 0; k < 4; k++)
                    {
                        const u32 at = f % 2 ? k : 3 - k;   // the other way round on the far side
                        loops[f * 4 + k] = static_cast<u16>(side | (round[at][0] << b) | (round[at][1] << c));
                    }
                    normals[f] = {};
                    (&normals[f].x)[a] = f % 2 ? 1.0f : -1.0f;
                }
                u32 count = 0;
                for (u32 f = 0; f < 6; f++)
                {
                    for (u32 k = 0; k < 4; k++)
                    {
                        const u16 p = loops[f * 4 + k], q = loops[f * 4 + (k + 1) % 4];
                        if (p > q)
                        {
                            continue;
                        }
                        for (u32 g = 0; g < 6; g++)
                        {
                            for (u32 j = 0; j < 4 && g != f; j++)
                            {
                                if (loops[g * 4 + j] == q && loops[g * 4 + (j + 1) % 4] == p)
                                {
                                    edges[count++] = { p, q, { static_cast<u16>(f), static_cast<u16>(g) } };
                                }
                            }
                        }
                    }
                }
            }
        };

        template <typename R>
        void placeBox(const R& r, Placed& out)
        {
            static const BoxShape box;
            out.count = 8;
            out.faces = 6;
            out.edges = 12;
            out.pointBase = out.faceBase = 0;
            out.loops = box.loops;
            out.edgeList = box.edges;
            for (u32 i = 0; i < 8; i++)
            {
                out.points[i] = r.place + r.axes[0] * (i & 1 ? r.half.x : -r.half.x) + r.axes[1] * (i & 2 ? r.half.y : -r.half.y) +
                                r.axes[2] * (i & 4 ? r.half.z : -r.half.z);
            }
            for (u32 f = 0; f < 6; f++)
            {
                const Vec3& n = box.normals[f];
                out.normals[f] = r.axes[0] * n.x + r.axes[1] * n.y + r.axes[2] * n.z;
                out.first[f] = static_cast<u16>(f * 4);
                out.corners[f] = 4;
                out.distances[f] = out.normals[f].dot(out.points[box.loops[f * 4]]);
            }
            out.middle = r.place;
        }

        // A triangle as a hull, flat, its two sides its faces.
        void placeTriangle(const Vec3 (&p)[3], Placed& out)
        {
            static const u16 loops[6] = { 0, 1, 2, 0, 2, 1 };
            static const HullEdge edges[3] = { { 0, 1, { 0, 1 } }, { 1, 2, { 0, 1 } }, { 2, 0, { 0, 1 } } };
            out.count = 3;
            out.faces = 2;
            out.edges = 3;
            out.pointBase = out.faceBase = 0;
            out.loops = loops;
            out.edgeList = edges;
            out.points[0] = p[0];
            out.points[1] = p[1];
            out.points[2] = p[2];
            const Vec3 n = (p[1] - p[0]).cross(p[2] - p[0]).normalized();
            out.normals[0] = n;
            out.normals[1] = -n;
            out.distances[0] = n.dot(p[0]);
            out.distances[1] = -n.dot(p[0]);
            out.first[0] = 0;
            out.first[1] = 3;
            out.corners[0] = out.corners[1] = 3;
            out.middle = (p[0] + p[1] + p[2]) * (1.0f / 3);
        }

        // Of four normals, whether the edges they meet at, one of each hull, make a face of the two together.
        bool minkowskiFace(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d)
        {
            const Vec3 ba = b.cross(a), dc = d.cross(c);
            const float cba = c.dot(ba), dba = d.dot(ba), adc = a.dot(dc), bdc = b.dot(dc);
            return cba * dba < 0 && adc * bdc < 0 && cba * bdc > 0;
        }

        void closestOnSegments(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2, Vec3& c1, Vec3& c2)
        {
            const Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
            const float a = d1.dot(d1), e = d2.dot(d2), f = d2.dot(r);
            float s = 0, t = 0;
            if (a > 1e-12f && e > 1e-12f)
            {
                const float c = d1.dot(r), b = d1.dot(d2), denom = a * e - b * b;
                s = denom > 1e-12f ? std::min(std::max((b * f - c * e) / denom, 0.0f), 1.0f) : 0;
                t = (b * s + f) / e;
                if (t < 0)
                {
                    t = 0;
                    s = std::min(std::max(-c / a, 0.0f), 1.0f);
                }
                else if (t > 1)
                {
                    t = 1;
                    s = std::min(std::max((b - c) / a, 0.0f), 1.0f);
                }
            }
            c1 = p1 + d1 * s;
            c2 = p2 + d2 * t;
        }

        // Normals from a to b; up to room of them into out.
        template <typename C>
        u32 touchConvex(const Placed& a, const Placed& b, C* out, u32 room)
        {
            const auto least = [](const Placed& h, const Vec3& n) {
                float most = 1e30f;
                for (u32 i = 0; i < h.count; i++)
                {
                    most = std::min(most, n.dot(h.points[i]));
                }
                return most;
            };
            float bestA = -1e30f, bestB = -1e30f;
            u32 faceA = 0, faceB = 0;
            for (u32 i = 0; i < a.faces; i++)
            {
                const float s = least(b, a.normals[i]) - a.distances[i];
                if (s > kMargin)
                {
                    return 0;
                }
                if (s > bestA)
                {
                    bestA = s;
                    faceA = i;
                }
            }
            for (u32 i = 0; i < b.faces; i++)
            {
                const float s = least(a, b.normals[i]) - b.distances[i];
                if (s > kMargin)
                {
                    return 0;
                }
                if (s > bestB)
                {
                    bestB = s;
                    faceB = i;
                }
            }
            float bestE = -1e30f;
            Vec3 edgeAxis, edgeA[2], edgeB[2];
            for (u32 i = 0; i < a.edges; i++)
            {
                const HullEdge& ea = a.edgeList[i];
                const Vec3& pa = a.points[ea.a - a.pointBase];
                const Vec3& qa = a.points[ea.b - a.pointBase];
                const Vec3 na1 = a.normals[ea.faces[0] - a.faceBase], na2 = a.normals[ea.faces[1] - a.faceBase];
                for (u32 j = 0; j < b.edges; j++)
                {
                    const HullEdge& eb = b.edgeList[j];
                    const Vec3 nb1 = b.normals[eb.faces[0] - b.faceBase], nb2 = b.normals[eb.faces[1] - b.faceBase];
                    if (!minkowskiFace(na1, na2, -nb1, -nb2))
                    {
                        continue;
                    }
                    const Vec3& pb = b.points[eb.a - b.pointBase];
                    const Vec3& qb = b.points[eb.b - b.pointBase];
                    Vec3 axis = (qa - pa).cross(qb - pb);
                    const float length = axis.length();
                    if (length < 1e-6f * (qa - pa).length() * (qb - pb).length())
                    {
                        continue;
                    }
                    axis = axis / length;
                    if (axis.dot(pa - a.middle) < 0)
                    {
                        axis = -axis;
                    }
                    const float s = axis.dot(pb - pa);
                    if (s > kMargin)
                    {
                        return 0;
                    }
                    if (s > bestE)
                    {
                        bestE = s;
                        edgeAxis = axis;
                        edgeA[0] = pa;
                        edgeA[1] = qa;
                        edgeB[0] = pb;
                        edgeB[1] = qb;
                    }
                }
            }
            if (room == 0)
            {
                return 0;
            }
            // Edge against edge, where that is well apart from either's faces: one place.
            if (bestE > std::max(bestA, bestB) + 0.004f)
            {
                Vec3 ca, cb;
                closestOnSegments(edgeA[0], edgeA[1], edgeB[0], edgeB[1], ca, cb);
                auto& c = out[0];
                c = {};
                c.normal = edgeAxis;
                c.depth = -bestE;
                c.place = (ca + cb) * 0.5f;
                return 1;
            }
            // Face against face: the other's face most against the one's, clipped to it, what is under it.
            const bool onB = bestB > bestA + 0.001f;
            const Placed& ref = onB ? b : a;
            const Placed& inc = onB ? a : b;
            const u32 rf = onB ? faceB : faceA;
            const Vec3 n = ref.normals[rf];
            const float d = ref.distances[rf];
            u32 incident = 0;
            float against = 1e30f;
            for (u32 i = 0; i < inc.faces; i++)
            {
                const float k = inc.normals[i].dot(n);
                if (k < against)
                {
                    against = k;
                    incident = i;
                }
            }
            std::vector<Vec3> polygon, clipped;
            for (u32 k = 0; k < inc.corners[incident]; k++)
            {
                polygon.push_back(inc.points[inc.loops[inc.first[incident] + k] - inc.pointBase]);
            }
            const u32 sides = ref.corners[rf];
            Vec3 refMiddle;
            for (u32 k = 0; k < sides; k++)
            {
                refMiddle = refMiddle + ref.points[ref.loops[ref.first[rf] + k] - ref.pointBase];
            }
            refMiddle = refMiddle * (1.0f / static_cast<float>(sides));
            for (u32 k = 0; k < sides && !polygon.empty(); k++)
            {
                const Vec3& v0 = ref.points[ref.loops[ref.first[rf] + k] - ref.pointBase];
                const Vec3& v1 = ref.points[ref.loops[ref.first[rf] + (k + 1) % sides] - ref.pointBase];
                Vec3 side = (v1 - v0).cross(n);
                const float length = side.length();
                if (length < 1e-9f)
                {
                    continue;
                }
                side = side / length;
                if (side.dot(refMiddle - v0) > 0)
                {
                    side = -side;
                }
                clipped.clear();
                for (u32 i = 0; i < polygon.size(); i++)
                {
                    const Vec3& p = polygon[i];
                    const Vec3& q = polygon[(i + 1) % polygon.size()];
                    const float dp = side.dot(p - v0), dq = side.dot(q - v0);
                    if (dp <= 0)
                    {
                        clipped.push_back(p);
                    }
                    if ((dp < 0 && dq > 0) || (dp > 0 && dq < 0))
                    {
                        clipped.push_back(p + (q - p) * (dp / (dp - dq)));
                    }
                }
                polygon.swap(clipped);
            }
            u32 made = 0;
            for (const Vec3& p : polygon)
            {
                const float under = n.dot(p) - d;
                if (under > kMargin || made == room)
                {
                    continue;
                }
                auto& c = out[made++];
                c = {};
                c.normal = onB ? -n : n;
                c.depth = -under;
                c.place = p - n * (under * 0.5f);
            }
            return made;
        }

        // The nearest place on a face to a place.
        Vec3 nearestOnFace(const Placed& h, u32 face, const Vec3& at)
        {
            const Vec3 n = h.normals[face];
            const Vec3 flat = at - n * (n.dot(at) - h.distances[face]);
            const u32 sides = h.corners[face];
            bool inside = true;
            Vec3 best = flat;
            float nearest = 1e30f;
            for (u32 k = 0; k < sides; k++)
            {
                const Vec3& v0 = h.points[h.loops[h.first[face] + k] - h.pointBase];
                const Vec3& v1 = h.points[h.loops[h.first[face] + (k + 1) % sides] - h.pointBase];
                if ((v1 - v0).cross(n).dot(flat - v0) > 0)
                {
                    inside = false;
                }
                const Vec3 e = v1 - v0;
                const float length = e.dot(e);
                const float t = length > 1e-12f ? std::min(std::max((flat - v0).dot(e) / length, 0.0f), 1.0f) : 0;
                const Vec3 q = v0 + e * t;
                const float d = (q - flat).dot(q - flat);
                if (d < nearest)
                {
                    nearest = d;
                    best = q;
                }
            }
            return inside ? flat : best;
        }

        // A ball against a hull: normal from the hull to the ball.
        template <typename C>
        bool touchBallHull(const Placed& h, const Vec3& at, float radius, C& c)
        {
            float most = -1e30f;
            u32 face = 0;
            for (u32 i = 0; i < h.faces; i++)
            {
                const float s = h.normals[i].dot(at) - h.distances[i];
                if (s > most)
                {
                    most = s;
                    face = i;
                }
            }
            if (most > radius + kMargin)
            {
                return false;
            }
            c = {};
            if (most <= 0)
            {
                // Inside: out through the nearest face.
                c.normal = h.normals[face];
                c.depth = radius - most;
                c.place = at - c.normal * most;
                return true;
            }
            Vec3 best = at;
            float nearest = 1e30f;
            for (u32 i = 0; i < h.faces; i++)
            {
                if (h.normals[i].dot(at) - h.distances[i] < -1e-6f)
                {
                    continue;
                }
                const Vec3 q = nearestOnFace(h, i, at);
                const float d = (at - q).dot(at - q);
                if (d < nearest)
                {
                    nearest = d;
                    best = q;
                }
            }
            const float far = squareRoot(nearest);
            if (far > radius + kMargin)
            {
                return false;
            }
            c.normal = far > 1e-6f ? (at - best) / far : h.normals[face];
            c.depth = radius - far;
            c.place = best;
            return true;
        }

        // The deepest, then those furthest from those taken: four at most.
        template <typename C>
        u32 keep(C* found, u32 count, C (&contacts)[4])
        {
            u32 taken = 0;
            while (taken < 4)
            {
                int pick = -1;
                float score = -0.5f;
                for (u32 i = 0; i < count; i++)
                {
                    const auto& c = found[i];
                    if (c.depth < -kMargin)
                    {
                        continue;
                    }
                    float s = c.depth + 1;
                    for (u32 k = 0; k < taken; k++)
                    {
                        const Vec3 gap = c.place - contacts[k].place;
                        const float apart = gap.dot(gap) + (1 - c.normal.dot(contacts[k].normal)) * 0.5f;
                        s = apart < 1e-4f ? -1 : std::min(s, apart);
                    }
                    if (s > score)
                    {
                        score = s;
                        pick = static_cast<int>(i);
                    }
                }
                if (pick < 0 || (taken && score < 1e-4f))
                {
                    break;
                }
                contacts[taken++] = found[pick];
                found[pick].depth = -1;
            }
            return taken;
        }
    }

    // --- Space's ---

    namespace
    {
        template <typename R>
        Frame frameOf(const R& r)
        {
            Frame f;
            f.place = r.place;
            f.from = (r.hulls->low + r.hulls->high) * 0.5f;
            f.size = r.size;
            f.axes[0] = r.axes[0];
            f.axes[1] = r.axes[1];
            f.axes[2] = r.axes[2];
            return f;
        }

        // Whether a piece, placed, may reach what is between low and high.
        bool near(const HullPiece& piece, const Frame& f, const Vec3& low, const Vec3& high)
        {
            const Vec3 middle = toWorld(f, (piece.low + piece.high) * 0.5f);
            const Vec3 half = (piece.high - piece.low) * 0.5f;
            const Vec3 reach(fabsf(f.axes[0].x) * half.x * f.size.x + fabsf(f.axes[1].x) * half.y * f.size.y + fabsf(f.axes[2].x) * half.z * f.size.z,
                             fabsf(f.axes[0].y) * half.x * f.size.x + fabsf(f.axes[1].y) * half.y * f.size.y + fabsf(f.axes[2].y) * half.z * f.size.z,
                             fabsf(f.axes[0].z) * half.x * f.size.x + fabsf(f.axes[1].z) * half.y * f.size.y + fabsf(f.axes[2].z) * half.z * f.size.z);
            return middle.x + reach.x + kMargin >= low.x && middle.x - reach.x - kMargin <= high.x && middle.y + reach.y + kMargin >= low.y &&
                   middle.y - reach.y - kMargin <= high.y && middle.z + reach.z + kMargin >= low.z && middle.z - reach.z - kMargin <= high.z;
        }
    }

    u32 Space::touchHull(const Rigid& a, const Rigid& b, Contact (&contacts)[4])
    {
        if (a.hulls == nullptr || a.hulls->pieces.count() == 0)
        {
            return 0;
        }
        constexpr u32 kFound = 64;
        Contact found[kFound];
        u32 count = 0;
        const Frame fa = frameOf(a);
        Placed pa, pb;
        for (const HullPiece& piece : a.hulls->pieces)
        {
            if (count == kFound || !near(piece, fa, b.low, b.high))
            {
                continue;
            }
            placeHull(*a.hulls, piece, fa, pa);
            if (b.shape == Shape3::Hull && b.hulls)
            {
                const Frame fb = frameOf(b);
                for (const HullPiece& other : b.hulls->pieces)
                {
                    if (count < kFound && near(other, fb, a.low, a.high))
                    {
                        placeHull(*b.hulls, other, fb, pb);
                        count += touchConvex(pa, pb, found + count, kFound - count);
                    }
                }
            }
            else if (b.shape == Shape3::Box || b.shape == Shape3::Shell || (b.shape == Shape3::Hull && b.hulls == nullptr))
            {
                placeBox(b, pb);
                count += touchConvex(pa, pb, found + count, kFound - count);
            }
            else if (b.shape == Shape3::Sphere)
            {
                count += touchBallHull(pa, b.place, b.half.x, found[count]) ? 1 : 0;
            }
            else
            {
                // A capsule: its two ends and its middle, as balls.
                const Vec3 reach = b.axes[1] * (b.half.y - b.half.x);
                for (const Vec3& at : { b.place - reach, b.place, b.place + reach })
                {
                    if (count < kFound)
                    {
                        count += touchBallHull(pa, at, b.half.x, found[count]) ? 1 : 0;
                    }
                }
            }
        }
        return keep(found, count, contacts);
    }

    u32 Space::touchHullTriangles(const Rigid& a, const Rigid& shell, Contact (&contacts)[4])
    {
        if (a.hulls == nullptr || shell.model == nullptr)
        {
            return 0;
        }
        constexpr u32 kFound = 64;
        Contact found[kFound];
        u32 count = 0;
        const Frame fa = frameOf(a);
        Placed pa, tri;
        for (const HullPiece& piece : a.hulls->pieces)
        {
            placeHull(*a.hulls, piece, fa, pa);
            const Vec3 margin(kMargin, kMargin, kMargin);
            Vec3 low = pa.points[0], high = pa.points[0];
            for (u32 i = 1; i < pa.count; i++)
            {
                low = { std::min(low.x, pa.points[i].x), std::min(low.y, pa.points[i].y), std::min(low.z, pa.points[i].z) };
                high = { std::max(high.x, pa.points[i].x), std::max(high.y, pa.points[i].y), std::max(high.z, pa.points[i].z) };
            }
            struct Walk
            {
                const Placed* hull;
                Placed* tri;
                Contact* found;
                u32* count;
            } walk = { &pa, &tri, found, &count };
            shellTriangles(shell, low - margin, high + margin, [](const Vec3 (&p)[3], void* data)
            {
                Walk& w = *static_cast<Walk*>(data);
                const Vec3 n = (p[1] - p[0]).cross(p[2] - p[0]);
                if (*w.count >= kFound || n.dot(n) < 1e-12f)
                {
                    return;
                }
                placeTriangle(p, *w.tri);
                *w.count += touchConvex(*w.hull, *w.tri, w.found + *w.count, kFound - *w.count);
            }, &walk);
        }
        return keep(found, count, contacts);
    }

    float Space::rayHull(const Rigid& r, const Vec3& from, const Vec3& way, float most, Vec3& normal)
    {
        if (r.hulls == nullptr)
        {
            return 2;
        }
        const Frame f = frameOf(r);
        Placed h;
        float best = 2;
        for (const HullPiece& piece : r.hulls->pieces)
        {
            placeHull(*r.hulls, piece, f, h);
            float enter = 0, leave = most;
            Vec3 n;
            bool hit = true;
            for (u32 i = 0; i < h.faces && hit; i++)
            {
                const float speed = h.normals[i].dot(way), start = h.normals[i].dot(from) - h.distances[i];
                if (fabsf(speed) < 1e-9f)
                {
                    hit = start <= 0;
                    continue;
                }
                const float t = -start / speed;
                if (speed < 0)
                {
                    if (t > enter)
                    {
                        enter = t;
                        n = h.normals[i];
                    }
                }
                else
                {
                    leave = std::min(leave, t);
                }
                hit = enter <= leave;
            }
            if (hit && enter < best)
            {
                best = enter;
                normal = n;
            }
        }
        return best;
    }

    u32 Space::hullCorners(const Rigid& r, Vec3* out, u32 room)
    {
        if (r.hulls == nullptr)
        {
            return 0;
        }
        const Frame f = frameOf(r);
        u32 count = 0;
        for (const HullPiece& piece : r.hulls->pieces)
        {
            for (u32 i = 0; i < piece.points && count < room; i++)
            {
                out[count++] = toWorld(f, r.hulls->points[piece.firstPoint + i]);
            }
        }
        return count;
    }

    // What a collider's hulls are made of: its model, mesh or shape, and for a mesh which edition of it: its latest, if
    // they follow its vertices as they move, or the one it was last made again at.
    void Space::hullSource(u32 owner, bool follows, const void*& source, u32& edition) const
    {
        source = nullptr;
        edition = 0;
        const u32 part = m_world.m_entities[owner].parts3[1];
        if (part == kNone)
        {
            return;
        }
        const Appearance& a = m_appearances[part];
        if (a.model)
        {
            source = a.model->model;   // not there until it has come
        }
        else if (a.custom)
        {
            source = a.custom;
            edition = follows ? a.custom->edition : a.custom->made;
        }
        else if (a.solid != Solid::None)
        {
            source = reinterpret_cast<const void*>(static_cast<uintptr_t>(a.solid));
        }
    }

    // A collider's hulls: of what it looks like, made once for each model, mesh (each edition of it) or shape, and each
    // count of corners and pieces, and kept while something uses them (see pruneHulls).
    const HullSet* Space::hullsFor(u32 owner, u32 points, u32 pieces, bool follows) const
    {
        const void* source = nullptr;
        u32 edition = 0;
        hullSource(owner, follows, source, edition);
        if (source == nullptr)
        {
            return nullptr;
        }
        const Appearance& a = m_appearances[m_world.m_entities[owner].parts3[1]];
        for (const HullCache& c : m_hullCache)
        {
            if (c.source == source && c.edition == edition && c.points == points && c.pieces == pieces)
            {
                return c.set;
            }
        }
        const MeshData* mesh = nullptr;
        MeshData shape;
        std::vector<u32> chosen;   // a model's triangles: its first level's
        if (a.model)
        {
            const ModelData* model = a.model->model;
            mesh = &model->mesh;
            for (const ModelPart& p : model->parts)
            {
                for (u32 i = 0; i < p.count[0]; i++)
                {
                    chosen.push_back(model->mesh.indices[p.first[0] + i]);
                }
            }
        }
        else if (a.custom)
        {
            mesh = &a.custom->data;
        }
        else
        {
            const gpu::Color white = { 1, 1, 1, 1 };
            switch (a.solid)
            {
            case Solid::Box: shape.box({}, { 0.5f, 0.5f, 0.5f }, white); break;
            case Solid::Sphere: shape.sphere({}, 0.5f, 14, white); break;
            case Solid::Cylinder: shape.cylinder({ 0, -0.5f, 0 }, 1, 0.5f, 0.5f, 14, white); break;
            case Solid::Cone: shape.cylinder({ 0, -0.5f, 0 }, 1, 0.5f, 0, 14, white); break;
            case Solid::Torus: shape.torus(0.35f, 0.15f, 14, white); break;
            case Solid::Capsule: shape.capsule(0.5f, 0.5f, 14, white); break;
            default: shape.plane(0.5f, 0.5f, 1, white); break;
            }
            mesh = &shape;
        }
        if (mesh->vertices.count() == 0)
        {
            return nullptr;
        }
        std::vector<Vec3> places(mesh->vertices.count());
        for (u32 i = 0; i < mesh->vertices.count(); i++)
        {
            const gpu::MeshVertex& v = mesh->vertices[i];
            places[i] = { v.x, v.y, v.z };
        }
        if (chosen.empty())
        {
            for (u32 i = 0; i < mesh->indices.count(); i++)
            {
                chosen.push_back(mesh->indices[i]);
            }
        }
        HullSet* set = create<HullSet>(MemTag::General);
        if (set == nullptr)
        {
            return nullptr;
        }
        // Many triangles cut in pieces: first fewer, as near the same shape, so that it is quick to work out.
        bool made = false;
        if (pieces > 1 && chosen.size() > 4500)
        {
            MeshData fewer;
            std::vector<u16> shorter(chosen.begin(), chosen.end());
            simplify(mesh->vertices.begin(), mesh->vertices.count(), shorter.data(), static_cast<u32>(shorter.size()), 32, fewer);
            std::vector<Vec3> few(fewer.vertices.count());
            for (u32 i = 0; i < fewer.vertices.count(); i++)
            {
                few[i] = { fewer.vertices[i].x, fewer.vertices[i].y, fewer.vertices[i].z };
            }
            std::vector<u32> tris(fewer.indices.begin(), fewer.indices.end());
            made = !tris.empty() && makeHulls(few.data(), static_cast<u32>(few.size()), tris.data(), static_cast<u32>(tris.size() / 3), points, pieces, *set);
        }
        if (!made)
        {
            made = makeHulls(places.data(), static_cast<u32>(places.size()), chosen.data(), static_cast<u32>(chosen.size() / 3), points, pieces, *set);
        }
        if (!made)
        {
            destroy(set);
            return nullptr;
        }
        HullCache c = {};
        c.source = source;
        c.edition = edition;
        c.points = points;
        c.pieces = pieces;
        c.set = set;
        const_cast<Space*>(this)->m_hullCache.push(c);
        return set;
    }

    // Its hulls' outlines, for showShapes: a mesh of them, made once.
    gpu::Mesh Space::hullMesh(const HullSet* set) const
    {
        for (HullCache& c : const_cast<Space*>(this)->m_hullCache)
        {
            if (c.set != set)
            {
                continue;
            }
            if (!c.mesh && m_solids)
            {
                MeshData d;
                for (const HullFace& f : set->faces)
                {
                    const u16 first = static_cast<u16>(d.vertices.count());
                    for (u32 k = 0; k < f.count; k++)
                    {
                        const Vec3& p = set->points[set->loops[f.first + k]];
                        gpu::MeshVertex v = {};
                        v.x = p.x;
                        v.y = p.y;
                        v.z = p.z;
                        v.nx = f.normal.x;
                        v.ny = f.normal.y;
                        v.nz = f.normal.z;
                        v.r = v.g = v.b = v.a = 255;
                        d.vertices.push(v);
                    }
                    for (u32 k = 1; k + 1 < f.count; k++)
                    {
                        d.indices.push(first);
                        d.indices.push(static_cast<u16>(first + k));
                        d.indices.push(static_cast<u16>(first + k + 1));
                    }
                }
                if (d.indices.count())
                {
                    c.mesh = m_solids->device()->createMesh(d.vertices.begin(), d.vertices.count(), d.indices.begin(), d.indices.count(), false);
                }
            }
            return c.mesh;
        }
        return {};
    }

    // Hulls no collider holds any more: of a mesh let go of or made again, of a model given up, or of entities gone. Only
    // at the start of a step, when no Rigid is left holding them; otherwise they would build up while the world lasts.
    void Space::pruneHulls()
    {
        // Now and then, not every step: it looks at every collider.
        if (m_hullCache.count() == 0 || ++m_pruneSteps < 64)
        {
            return;
        }
        m_pruneSteps = 0;
        for (HullCache& h : m_hullCache)
        {
            h.used = false;
        }
        for (const Collider3& c : m_colliders)
        {
            if (c.hulls == nullptr)
            {
                continue;
            }
            for (HullCache& h : m_hullCache)
            {
                if (h.set == c.hulls)
                {
                    h.used = true;
                    break;
                }
            }
        }
        for (u32 i = 0; i < m_hullCache.count();)
        {
            HullCache& h = m_hullCache[i];
            if (h.used)
            {
                i++;
                continue;
            }
            if (h.mesh && m_solids)
            {
                m_solids->device()->destroyMesh(h.mesh);
            }
            destroy(h.set);
            m_hullCache.swapRemove(i);
        }
    }

    void Space::freeHulls()
    {
        for (HullCache& c : m_hullCache)
        {
            if (c.mesh && m_solids)
            {
                m_solids->device()->destroyMesh(c.mesh);
            }
            destroy(c.set);
        }
        m_hullCache.clear();
        for (Collider3& c : m_colliders)
        {
            c.hulls = nullptr;
        }
    }
}
