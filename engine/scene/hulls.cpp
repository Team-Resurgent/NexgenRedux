#include "scene/hulls.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <unordered_map>
#include <vector>

// The hull of points is made a point at a time: those faces that a point is outside of go, and new ones join it to the
// edge round them. Triangles that lie in one plane are then joined into one face, as a box has six, so that what rests
// on one touches all of it. Fewer corners: the extremes first, then each time the corner furthest from all those chosen,
// and the hull of those. Pieces: the triangles are cut by the plane, or the two planes either side of a slab, across one of
// three ways, whose pieces (each bit that is not joined to the rest its own) have hulls that hold the least room between
// them, again and again where that helps most, until it no longer helps enough. A slab is what empties a ring's hole: any
// one cut leaves each half's hull over it.
namespace nx
{
    namespace
    {
        struct Tri
        {
            u32 v[3];
            Vec3 n;
            float d;
            bool alive;
        };

        float extentOf(const std::vector<Vec3>& p, Vec3& low, Vec3& high)
        {
            low = high = p[0];
            for (const Vec3& q : p)
            {
                low = { std::min(low.x, q.x), std::min(low.y, q.y), std::min(low.z, q.z) };
                high = { std::max(high.x, q.x), std::max(high.y, q.y), std::max(high.z, q.z) };
            }
            const Vec3 size = high - low;
            return std::max(size.x, std::max(size.y, size.z));
        }

        bool makeTri(const std::vector<Vec3>& p, u32 a, u32 b, u32 c, Tri& t)
        {
            t.v[0] = a;
            t.v[1] = b;
            t.v[2] = c;
            const Vec3 n = (p[b] - p[a]).cross(p[c] - p[a]);
            const float length = n.length();
            t.n = length > 1e-20f ? n / length : Vec3(0, 1, 0);
            t.d = t.n.dot(p[a]);
            t.alive = true;
            return length > 1e-20f;
        }

        // The triangles of the hull of points, each round its outward normal. False where they are flat or fewer than four.
        bool triangulate(const std::vector<Vec3>& p, std::vector<Tri>& tris, float eps, Vec3* flatNormal = nullptr)
        {
            tris.clear();
            const u32 n = static_cast<u32>(p.size());
            if (n < 4)
            {
                return false;
            }
            // A first tetrahedron, from the furthest apart.
            u32 i0 = 0;
            for (u32 i = 1; i < n; i++)
            {
                i0 = p[i].x < p[i0].x ? i : i0;
            }
            u32 i1 = i0;
            float best = 0;
            for (u32 i = 0; i < n; i++)
            {
                const float d = (p[i] - p[i0]).dot(p[i] - p[i0]);
                if (d > best)
                {
                    best = d;
                    i1 = i;
                }
            }
            if (best < eps * eps)
            {
                return false;
            }
            const Vec3 line = (p[i1] - p[i0]).normalized();
            u32 i2 = i0;
            best = 0;
            for (u32 i = 0; i < n; i++)
            {
                const Vec3 off = p[i] - p[i0];
                const Vec3 across = off - line * off.dot(line);
                const float d = across.dot(across);
                if (d > best)
                {
                    best = d;
                    i2 = i;
                }
            }
            if (best < eps * eps)
            {
                return false;
            }
            const Vec3 normal = (p[i1] - p[i0]).cross(p[i2] - p[i0]).normalized();
            u32 i3 = i0;
            best = 0;
            for (u32 i = 0; i < n; i++)
            {
                const float d = fabsf((p[i] - p[i0]).dot(normal));
                if (d > best)
                {
                    best = d;
                    i3 = i;
                }
            }
            if (best < eps)
            {
                if (flatNormal)
                {
                    *flatNormal = normal;
                }
                return false;
            }
            const Vec3 inside = (p[i0] + p[i1] + p[i2] + p[i3]) * 0.25f;
            const u32 faces[4][3] = { { i0, i1, i2 }, { i0, i3, i1 }, { i1, i3, i2 }, { i2, i3, i0 } };
            for (const auto& f : faces)
            {
                Tri t;
                makeTri(p, f[0], f[1], f[2], t);
                if (t.n.dot(inside) - t.d > 0)
                {
                    makeTri(p, f[0], f[2], f[1], t);
                }
                tris.push_back(t);
            }
            std::vector<u32> visible;
            std::vector<std::pair<u32, u32>> rim, horizon;
            u32 dead = 0;
            for (u32 i = 0; i < n; i++)
            {
                if (i == i0 || i == i1 || i == i2 || i == i3)
                {
                    continue;
                }
                visible.clear();
                for (u32 k = 0; k < tris.size(); k++)
                {
                    if (tris[k].alive && tris[k].n.dot(p[i]) - tris[k].d > eps)
                    {
                        visible.push_back(k);
                    }
                }
                if (visible.empty())
                {
                    continue;
                }
                // The edges round what it sees: those of seen faces whose other side isn't seen.
                rim.clear();
                for (u32 k : visible)
                {
                    const Tri& t = tris[k];
                    for (u32 e = 0; e < 3; e++)
                    {
                        rim.push_back({ t.v[e], t.v[(e + 1) % 3] });
                    }
                }
                horizon.clear();
                for (const auto& e : rim)
                {
                    bool inner = false;
                    for (const auto& f : rim)
                    {
                        if (f.first == e.second && f.second == e.first)
                        {
                            inner = true;
                            break;
                        }
                    }
                    if (!inner)
                    {
                        horizon.push_back(e);
                    }
                }
                for (u32 k : visible)
                {
                    tris[k].alive = false;
                }
                dead += static_cast<u32>(visible.size());
                for (const auto& e : horizon)
                {
                    Tri t;
                    makeTri(p, e.first, e.second, i, t);
                    tris.push_back(t);
                }
                if (dead > 64 && dead * 2 > tris.size())
                {
                    tris.erase(std::remove_if(tris.begin(), tris.end(), [](const Tri& t) { return !t.alive; }), tris.end());
                    dead = 0;
                }
            }
            tris.erase(std::remove_if(tris.begin(), tris.end(), [](const Tri& t) { return !t.alive; }), tris.end());
            return !tris.empty();
        }

        // Points that make a hull: as they are, or, where they lie in a plane or a line, given a little thickness.
        bool solidHull(std::vector<Vec3>& p, std::vector<Tri>& tris)
        {
            if (p.empty())
            {
                return false;
            }
            Vec3 low, high;
            const float extent = extentOf(p, low, high);
            const float eps = std::max(extent * 1e-5f, 1e-7f);
            Vec3 flat;
            if (triangulate(p, tris, eps, &flat))
            {
                return true;
            }
            // Flat, a line or a point: a slab or a box round it, as thin as can be felt.
            const float thick = std::max(extent * 0.01f, 0.005f);
            std::vector<Vec3> more;
            if (flat.dot(flat) > 0.5f)
            {
                for (const Vec3& q : p)
                {
                    more.push_back(q + flat * thick);
                    more.push_back(q - flat * thick);
                }
            }
            else
            {
                for (u32 c = 0; c < 8; c++)
                {
                    more.push_back({ c & 1 ? high.x + thick : low.x - thick, c & 2 ? high.y + thick : low.y - thick, c & 4 ? high.z + thick : low.z - thick });
                }
            }
            p.swap(more);
            return triangulate(p, tris, eps);
        }

        float volumeOf(const std::vector<Vec3>& p, const std::vector<Tri>& tris)
        {
            float v = 0;
            for (const Tri& t : tris)
            {
                v += p[t.v[0]].dot(p[t.v[1]].cross(p[t.v[2]]));
            }
            return fabsf(v) / 6;
        }

        // Each corner of a triangle is in two or three more: once each.
        void once(std::vector<Vec3>& p)
        {
            std::sort(p.begin(), p.end(), [](const Vec3& a, const Vec3& b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z; });
            p.erase(std::unique(p.begin(), p.end(), [](const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }), p.end());
        }

        float hullVolume(std::vector<Vec3> p)
        {
            once(p);
            std::vector<Tri> tris;
            return solidHull(p, tris) ? volumeOf(p, tris) : 0;
        }

        // The corners of a hull, no more than most: the extremes each way, then each the furthest from those chosen.
        void fewer(std::vector<Vec3>& corners, u32 most)
        {
            if (corners.size() <= most)
            {
                return;
            }
            std::vector<Vec3> chosen;
            std::vector<float> nearest(corners.size(), 1e30f);
            const auto take = [&](u32 i)
            {
                chosen.push_back(corners[i]);
                for (u32 k = 0; k < corners.size(); k++)
                {
                    const Vec3 d = corners[k] - corners[i];
                    nearest[k] = std::min(nearest[k], d.dot(d));
                }
            };
            static const Vec3 ways[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
            for (const Vec3& w : ways)
            {
                u32 at = 0;
                for (u32 k = 1; k < corners.size(); k++)
                {
                    at = corners[k].dot(w) > corners[at].dot(w) ? k : at;
                }
                if (nearest[at] > 0)
                {
                    take(at);
                }
            }
            while (chosen.size() < most)
            {
                u32 at = 0;
                for (u32 k = 1; k < corners.size(); k++)
                {
                    at = nearest[k] > nearest[at] ? k : at;
                }
                if (nearest[at] <= 0)
                {
                    break;
                }
                take(at);
            }
            corners.swap(chosen);
        }

        // One hull of points, into the set: its corners, its faces (triangles in a plane joined), its edges.
        bool addPiece(std::vector<Vec3> p, u32 most, HullSet& out)
        {
            once(p);
            std::vector<Tri> tris;
            if (!solidHull(p, tris))
            {
                return false;
            }
            // Its corners, no more than asked for.
            std::vector<u8> used(p.size(), 0);
            for (const Tri& t : tris)
            {
                used[t.v[0]] = used[t.v[1]] = used[t.v[2]] = 1;
            }
            std::vector<Vec3> corners;
            for (u32 i = 0; i < p.size(); i++)
            {
                if (used[i])
                {
                    corners.push_back(p[i]);
                }
            }
            if (corners.size() > most)
            {
                fewer(corners, most);
                if (!solidHull(corners, tris))
                {
                    return false;
                }
                p = corners;
            }
            Vec3 low, high;
            const float extent = extentOf(p, low, high);
            const float eps = std::max(extent * 1e-4f, 1e-6f);
            // Triangles in one plane, joined: each group's outline is a face.
            std::vector<int> group(tris.size(), -1);
            std::vector<std::vector<u32>> groups;
            for (u32 s = 0; s < tris.size(); s++)
            {
                if (group[s] >= 0)
                {
                    continue;
                }
                const int g = static_cast<int>(groups.size());
                groups.push_back({ s });
                group[s] = g;
                for (u32 at = 0; at < groups[g].size(); at++)
                {
                    const Tri& t = tris[groups[g][at]];
                    for (u32 k = 0; k < tris.size(); k++)
                    {
                        if (group[k] >= 0 || tris[k].n.dot(tris[s].n) < 0.9995f || fabsf(tris[k].d - tris[s].d) > eps)
                        {
                            continue;
                        }
                        // Next to it: sharing an edge, the other way round.
                        bool next = false;
                        for (u32 e = 0; e < 3 && !next; e++)
                        {
                            for (u32 f = 0; f < 3 && !next; f++)
                            {
                                next = t.v[e] == tris[k].v[(f + 1) % 3] && t.v[(e + 1) % 3] == tris[k].v[f];
                            }
                        }
                        if (next)
                        {
                            group[k] = g;
                            groups[g].push_back(k);
                        }
                    }
                }
            }
            // The corners used, numbered from the set's.
            std::vector<int> index(p.size(), -1);
            HullPiece piece = {};
            piece.firstPoint = out.points.count();
            piece.firstFace = out.faces.count();
            piece.firstEdge = out.edges.count();
            for (const Tri& t : tris)
            {
                for (u32 e = 0; e < 3; e++)
                {
                    if (index[t.v[e]] < 0)
                    {
                        index[t.v[e]] = static_cast<int>(out.points.count());
                        out.points.push(p[t.v[e]]);
                    }
                }
            }
            for (const std::vector<u32>& g : groups)
            {
                // Its outline: edges of its triangles that no other of them shares, end to start.
                std::vector<std::pair<u32, u32>> outline;
                for (u32 k : g)
                {
                    for (u32 e = 0; e < 3; e++)
                    {
                        const u32 a = tris[k].v[e], b = tris[k].v[(e + 1) % 3];
                        bool shared = false;
                        for (u32 j : g)
                        {
                            for (u32 f = 0; f < 3 && !shared; f++)
                            {
                                shared = tris[j].v[f] == b && tris[j].v[(f + 1) % 3] == a;
                            }
                        }
                        if (!shared)
                        {
                            outline.push_back({ a, b });
                        }
                    }
                }
                if (outline.size() < 3)
                {
                    continue;
                }
                std::vector<u32> loop = { outline[0].first };
                u32 at = outline[0].second;
                while (at != loop[0] && loop.size() <= outline.size())
                {
                    loop.push_back(at);
                    u32 next = at;
                    for (const auto& e : outline)
                    {
                        if (e.first == at)
                        {
                            next = e.second;
                            break;
                        }
                    }
                    if (next == at)
                    {
                        break;
                    }
                    at = next;
                }
                // Its normal round its outline (Newell's), its plane through all of it.
                Vec3 normal;
                Vec3 middle;
                for (u32 i = 0; i < loop.size(); i++)
                {
                    const Vec3& a = p[loop[i]];
                    const Vec3& b = p[loop[(i + 1) % loop.size()]];
                    normal = normal + Vec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
                    middle = middle + a;
                }
                const float length = normal.length();
                if (length < 1e-20f)
                {
                    continue;
                }
                HullFace face;
                face.normal = normal / length;
                face.distance = face.normal.dot(middle * (1.0f / static_cast<float>(loop.size())));
                face.first = static_cast<u16>(out.loops.count());
                face.count = static_cast<u16>(loop.size());
                for (u32 v : loop)
                {
                    out.loops.push(static_cast<u16>(index[v]));
                }
                const u16 faceIndex = static_cast<u16>(out.faces.count());
                out.faces.push(face);
                // Its edges: each once, with the faces either side.
                for (u32 i = 0; i < loop.size(); i++)
                {
                    const u16 a = static_cast<u16>(index[loop[i]]), b = static_cast<u16>(index[loop[(i + 1) % loop.size()]]);
                    bool found = false;
                    for (u32 e = piece.firstEdge; e < out.edges.count(); e++)
                    {
                        HullEdge& edge = out.edges[e];
                        if (edge.a == b && edge.b == a)
                        {
                            edge.faces[1] = faceIndex;
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        out.edges.push({ a, b, { faceIndex, faceIndex } });
                    }
                }
            }
            piece.points = out.points.count() - piece.firstPoint;
            piece.faces = out.faces.count() - piece.firstFace;
            piece.edges = out.edges.count() - piece.firstEdge;
            if (piece.faces < 4)
            {
                return false;
            }
            piece.low = low;
            piece.high = high;
            piece.volume = volumeOf(p, tris);
            Vec3 middle;
            for (u32 i = piece.firstPoint; i < out.points.count(); i++)
            {
                middle = middle + out.points[i];
            }
            piece.middle = middle * (1.0f / static_cast<float>(piece.points));
            out.pieces.push(piece);
            return true;
        }

        // Triangles, three places each.
        struct Part
        {
            std::vector<Vec3> triangles;
            float volume = 0;          // of its hull
            u32 room = 0;              // how many pieces it might become when its best cut was worked out; 0 not yet
            int axis = -1;             // that cut: -1 none
            float from = 0, to = 0;    // a plane, or a slab from one to the other
            bool slab = false;
            float better = 0;          // how much less room the hulls of its pieces hold than its own
        };

        // A polygon's corners either side of a plane across one axis.
        void clip(const Vec3* corners, u32 count, int axis, float at, std::vector<Vec3>& below, std::vector<Vec3>& above)
        {
            below.clear();
            above.clear();
            for (u32 i = 0; i < count; i++)
            {
                const Vec3& a = corners[i];
                const Vec3& b = corners[(i + 1) % count];
                const float da = (&a.x)[axis] - at, db = (&b.x)[axis] - at;
                if (da <= 0)
                {
                    below.push_back(a);
                }
                if (da >= 0)
                {
                    above.push_back(a);
                }
                if ((da < 0 && db > 0) || (da > 0 && db < 0))
                {
                    const Vec3 cross = a + (b - a) * (da / (da - db));
                    below.push_back(cross);
                    above.push_back(cross);
                }
            }
        }

        void fan(const std::vector<Vec3>& polygon, std::vector<Vec3>& to)
        {
            for (u32 i = 1; i + 1 < polygon.size(); i++)
            {
                to.push_back(polygon[0]);
                to.push_back(polygon[i]);
                to.push_back(polygon[i + 1]);
            }
        }

        // Triangles in bits that don't touch each other, by corners in the same place.
        void apart(const std::vector<Vec3>& triangles, std::vector<Part>& out)
        {
            const u32 count = static_cast<u32>(triangles.size() / 3);
            if (count == 0)
            {
                return;
            }
            Vec3 low, high;
            const float extent = extentOf(triangles, low, high);
            const float step = std::max(extent, 1e-6f) * 1e-4f;
            std::vector<u32> leader(count);
            for (u32 i = 0; i < count; i++)
            {
                leader[i] = i;
            }
            const auto find = [&](u32 i) {
                while (leader[i] != i)
                {
                    leader[i] = leader[leader[i]];
                    i = leader[i];
                }
                return i;
            };
            std::unordered_map<u64, u32> seen;
            seen.reserve(triangles.size());
            for (u32 i = 0; i < triangles.size(); i++)
            {
                const Vec3 q = (triangles[i] - low) * (1 / step);
                const u64 key = (static_cast<u64>(lroundf(q.x)) & 0x1FFFFF) | ((static_cast<u64>(lroundf(q.y)) & 0x1FFFFF) << 21) |
                                ((static_cast<u64>(lroundf(q.z)) & 0x1FFFFF) << 42);
                const auto found = seen.emplace(key, i / 3);
                if (!found.second)
                {
                    leader[find(i / 3)] = find(found.first->second);
                }
            }
            std::unordered_map<u32, u32> which;
            const size_t first = out.size();
            for (u32 t = 0; t < count; t++)
            {
                const u32 group = find(t);
                auto at = which.find(group);
                if (at == which.end())
                {
                    at = which.emplace(group, static_cast<u32>(out.size())).first;
                    out.emplace_back();
                }
                std::vector<Vec3>& to = out[at->second].triangles;
                to.insert(to.end(), triangles.begin() + t * 3, triangles.begin() + t * 3 + 3);
            }
            for (size_t i = first; i < out.size(); i++)
            {
                out[i].volume = hullVolume(out[i].triangles);
            }
        }

        // A part cut by a plane, or by two either side of a slab, and its bits apart.
        void cutPart(const Part& part, int axis, float from, float to, bool slab, std::vector<Part>& out)
        {
            std::vector<Vec3> pieces[3], below, above, middle, last;
            for (u32 i = 0; i + 2 < part.triangles.size(); i += 3)
            {
                clip(&part.triangles[i], 3, axis, from, below, above);
                fan(below, pieces[0]);
                if (!slab)
                {
                    fan(above, pieces[1]);
                    continue;
                }
                if (above.size() >= 3)
                {
                    clip(above.data(), static_cast<u32>(above.size()), axis, to, middle, last);
                    fan(middle, pieces[1]);
                    fan(last, pieces[2]);
                }
            }
            for (const std::vector<Vec3>& p : pieces)
            {
                apart(p, out);
            }
        }

        // How best to cut a part into no more than room pieces: across each way, at several places, by a plane or by a
        // slab between two of them, the cut whose pieces' hulls hold the least room.
        void bestCut(Part& part, u32 room)
        {
            part.room = room;
            part.axis = -1;
            part.better = 0;
            if (part.triangles.size() < 6 || part.volume <= 0 || room < 2)
            {
                return;
            }
            Vec3 low, high;
            extentOf(part.triangles, low, high);
            std::vector<Part> pieces;
            const auto tryCut = [&](int axis, float from, float to, bool slab) {
                pieces.clear();
                cutPart(part, axis, from, to, slab, pieces);
                if (pieces.size() < 2 || pieces.size() > room)
                {
                    return;
                }
                float both = 0;
                for (const Part& p : pieces)
                {
                    both += p.volume;
                }
                const float better = 1 - both / part.volume;
                if (better > part.better)
                {
                    part.better = better;
                    part.axis = axis;
                    part.from = from;
                    part.to = to;
                    part.slab = slab;
                }
            };
            for (int axis = 0; axis < 3; axis++)
            {
                const float start = (&low.x)[axis], end = (&high.x)[axis];
                if (end - start < 1e-4f)
                {
                    continue;
                }
                float at[7];
                for (int k = 0; k < 7; k++)
                {
                    at[k] = start + (end - start) * static_cast<float>(k + 1) / 8;
                }
                for (int k = 0; k < 7; k++)
                {
                    tryCut(axis, at[k], at[k], false);
                    for (int j = k + 1; j < 7 && room >= 3; j++)
                    {
                        tryCut(axis, at[k], at[j], true);
                    }
                }
            }
        }
    }

    bool makeHulls(const Vec3* places, u32 placeCount, const u32* triangles, u32 triangleCount, u32 points, u32 pieces, HullSet& out)
    {
        out.clear();
        points = std::min(std::max(points, 4u), kHullPointsMost);
        pieces = std::min(std::max(pieces, 1u), kHullPiecesMost);
        Part whole;
        for (u32 i = 0; i < triangleCount; i++)
        {
            const u32 a = triangles[i * 3], b = triangles[i * 3 + 1], c = triangles[i * 3 + 2];
            if (a < placeCount && b < placeCount && c < placeCount)
            {
                whole.triangles.push_back(places[a]);
                whole.triangles.push_back(places[b]);
                whole.triangles.push_back(places[c]);
            }
        }
        if (whole.triangles.empty())
        {
            // Points without triangles: one hull round them.
            whole.triangles.assign(places, places + placeCount);
        }
        if (whole.triangles.empty())
        {
            return false;
        }
        std::vector<Part> parts;
        // Only needed to choose where to cut.
        whole.volume = pieces > 1 ? hullVolume(whole.triangles) : 0;
        const float total = whole.volume;
        parts.push_back(std::move(whole));
        // Cut where it helps most, while it helps enough: a closer fit, of a piece not too small to matter.
        while (parts.size() < pieces)
        {
            const u32 room = pieces - static_cast<u32>(parts.size()) + 1;
            int pick = -1;
            float gain = 0;
            for (u32 i = 0; i < parts.size(); i++)
            {
                if (parts[i].volume < total * 0.01f)
                {
                    continue;
                }
                if (parts[i].room == 0 || parts[i].room > room)
                {
                    bestCut(parts[i], room);
                }
                const float g = parts[i].better * parts[i].volume;
                if (parts[i].axis >= 0 && parts[i].better > 0.05f && g > gain)
                {
                    gain = g;
                    pick = static_cast<int>(i);
                }
            }
            if (pick < 0)
            {
                break;
            }
            std::vector<Part> made;
            const Part& cut = parts[pick];
            cutPart(cut, cut.axis, cut.from, cut.to, cut.slab, made);
            parts.erase(parts.begin() + pick);
            for (Part& p : made)
            {
                parts.push_back(std::move(p));
            }
        }
        for (const Part& part : parts)
        {
            addPiece(part.triangles, points, out);
        }
        if (out.pieces.count() == 0)
        {
            return false;
        }
        out.low = out.pieces[0].low;
        out.high = out.pieces[0].high;
        for (const HullPiece& p : out.pieces)
        {
            out.low = { std::min(out.low.x, p.low.x), std::min(out.low.y, p.low.y), std::min(out.low.z, p.low.z) };
            out.high = { std::max(out.high.x, p.high.x), std::max(out.high.y, p.high.y), std::max(out.high.z, p.high.z) };
        }
        return true;
    }
}
