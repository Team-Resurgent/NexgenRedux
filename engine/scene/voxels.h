#pragma once

#include "base/grow_array.h"
#include "base/math.h"
#include "gpu/gpu.h"

namespace nx
{
    // A world of blocks, as a Space has it: in chunks of 16 on each side that are only kept where there is something.
    // What it is made of, what it looks like and how a line goes through it are here; how it is drawn, and how bodies
    // touch it, are the Space's, which has the view and the solver.
    class Voxels
    {
    public:
        // So many each way from a corner (up to 1024 across and 256 high), each so many metres. Empty until filled.
        // False if there is no room, or it is too big. Clear first.
        bool make(const Vec3& origin, u32 sizeX, u32 sizeY, u32 sizeZ, float cell);
        // All of it given back; the meshes to the device, if there is one.
        void clear(gpu::Device* device);
        bool has() const { return m_size[0] != 0; }
        // 0 is nothing; 1 to 255 are kinds.
        u8 voxel(int x, int y, int z) const;
        // Whether it changed.
        bool set(int x, int y, int z, u32 type);
        // Corners included. How many changed.
        u32 fill(int x0, int y0, int z0, int x1, int y1, int z1, u32 type);
        // Those whose middles are within, in metres. How many changed.
        u32 ball(const Vec3& middle, float radius, u32 type);
        // Hills of grass and earth on stone, sand by the sea and snow on the tops, and hollows under them.
        void hills(u32 seed, float height, float roughness, int sea, float caves);
        void setColor(u32 type, const gpu::Color& top, const gpu::Color& side);
        // The highest block there, or -1.
        int highest(int x, int z) const;
        Vec3 cellOf(const Vec3& at) const;
        Vec3 place(int x, int y, int z) const;
        float cellSize() const { return m_cell; }
        // Chunks with something in them, and those of them still to be made into triangles.
        u32 chunks() const;
        u32 waiting() const;
        // From cell to cell along a line, to the first face of a block it goes into. 2 if it meets none.
        float ray(const Vec3& from, const Vec3& way, int (&cell)[3], Vec3& normal) const;
        // The same from one place to another: the block, which way the face it meets looks, and where.
        bool line(const Vec3& from, const Vec3& to, Vec3& cell, Vec3& face, Vec3& hit) const;

    private:
        struct Chunk;
        void defaultColors();
        bool put(int x, int y, int z, u8 type);
        // A change at the side of a chunk changes what can be seen of the one beside it too.
        void markChanged(int fromX, int fromY, int fromZ, int toX, int toY, int toZ);
        // One chunk into triangles, or given back if it has been dug out.
        void build(u32 index, gpu::Device& device);

        GrowArray<Chunk*> m_chunks;
        GrowArray<u8> m_pad;         // build's chunk and one more all round
        GrowArray<u32> m_mask;       // and which faces of a layer are seen
        Vec3 m_origin;
        int m_size[3] = {};
        u32 m_chunkSide[3] = {};
        float m_cell = 1;
        bool m_colorsSet = false;
        gpu::Color m_top[256], m_side[256];

        // Drawing, tracing and touching, which need the Space's view and solver.
        friend class Space;
    };
}
