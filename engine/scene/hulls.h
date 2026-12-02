#pragma once

#include "base/grow_array.h"
#include "base/math.h"

// Convex hulls of a mesh, for colliders: one round all of it, with no more corners than asked for; or, where the mesh
// bends inward, several, each round a piece of it, so that what is hollow or hooked can be gone into or hung from.
namespace nx
{
    constexpr u32 kHullPointsMost = 64;   // corners of one hull, at most
    constexpr u32 kHullPiecesMost = 32;

    struct HullFace
    {
        Vec3 normal;      // out
        float distance;   // of its plane: dot(normal, a point on it)
        u16 first, count; // its corners in HullSet::loops, round its normal
    };

    // Between two faces: for the separating-axis test, which edges against which make a face of the two together.
    struct HullEdge
    {
        u16 a, b;         // its ends
        u16 faces[2];
    };

    struct HullPiece
    {
        u32 firstPoint, points;
        u32 firstFace, faces;
        u32 firstEdge, edges;
        Vec3 low, high, middle;
        float volume;
    };

    // Several hulls, in the mesh's own space. Indices in faces, loops and edges are into points, from 0 for the set.
    struct HullSet : NonCopyable
    {
        GrowArray<Vec3> points;
        GrowArray<HullFace> faces;
        GrowArray<u16> loops;
        GrowArray<HullEdge> edges;
        GrowArray<HullPiece> pieces;
        Vec3 low, high;

        void clear()
        {
            points.clear();
            faces.clear();
            loops.clear();
            edges.clear();
            pieces.clear();
            low = high = Vec3();
        }
    };

    // Hulls of triangles (three indices each into places): with points corners at most each (4 to kHullPointsMost), and
    // pieces of them at most (1: one round all of it). Split only where splitting makes them fit much more closely.
    // False if there is nothing to make one of.
    bool makeHulls(const Vec3* places, u32 placeCount, const u32* triangles, u32 triangleCount, u32 points, u32 pieces, HullSet& out);
}
