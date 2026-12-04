#include "scene/space.h"
#include "base/math.h"
#include "scene/world.h"

#include <math.h>
#include <string.h>

// Hills, in regions that come and go; water; and shapes by their distance.
namespace nx
{
    namespace
    {
        gpu::Color mix(const gpu::Color& a, const gpu::Color& b, float t)
        {
            return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
        }

    }

    // --- Regions ---

    void Space::startLand(u32 seed, float spacing, float height, float roughness)
    {
        while (m_chunks.count())
        {
            removeChunk(m_chunks.count() - 1);
        }
        letGoOfSource();
        m_shape.start(seed, spacing, height, roughness);
        clearEdits();
        m_regionEvents.clear();
        m_regionNext = 0;
        m_started = false;
        m_landOn = true;
    }

    bool Space::makeLandFrom(const u8* rgba, u32 width, u32 height, float spacing, float tall)
    {
        if (m_solids == nullptr || rgba == nullptr || width < 2 || height < 2)
        {
            return false;
        }
        startLand(0, spacing, tall, 0);
        // How bright each pixel is, as how high, 0 to 1.
        if (!m_shape.heightmap.reserve(width * height))
        {
            m_landOn = false;
            return false;
        }
        for (u32 i = 0; i < width * height; i++)
        {
            const u8* p = rgba + static_cast<size_t>(i) * 4;
            m_shape.heightmap.push((0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f);
        }
        m_shape.across = width;
        m_shape.down = height;
        // A square for each pixel, as many whole chunks as cover it, up to 256 each way: an even number of chunks, so
        // that the land's middle is at 0, 0 as its heights, holes and edges take it to be.
        const u32 most = width > height ? width : height;
        u32 squares = (most + 2 * kChunk - 1) / (2 * kChunk) * (2 * kChunk);
        m_shape.squares = squares < 2 * kChunk ? 2 * kChunk : squares > 256 ? 256 : squares;
        const int half = static_cast<int>(m_shape.squares / kChunk) / 2, more = static_cast<int>(m_shape.squares / kChunk) - half;
        for (int z = -half; z < more; z++)
        {
            for (int x = -half; x < more; x++)
            {
                if (!addChunk(x, z))
                {
                    m_landOn = false;
                    return false;
                }
            }
        }
        return true;
    }

    bool Space::makeLand(u32 seed, u32 squares, float spacing, float height, float roughness, bool island)
    {
        if (m_solids == nullptr)
        {
            return false;
        }
        startLand(seed, spacing, height, roughness);
        // An even number of chunks, so that the land's middle is at 0, 0 as its heights, holes and edges take it to be;
        // rounded up, so that nothing placed on the size asked for falls off.
        squares = (squares + 2 * kChunk - 1) / (2 * kChunk) * (2 * kChunk);
        m_shape.squares = squares < 2 * kChunk ? 2 * kChunk : squares > 256 ? 256 : squares;
        m_shape.island = island;
        const int half = static_cast<int>(m_shape.squares / kChunk) / 2, more = static_cast<int>(m_shape.squares / kChunk) - half;
        for (int z = -half; z < more; z++)
        {
            for (int x = -half; x < more; x++)
            {
                if (!addChunk(x, z))
                {
                    m_landOn = false;
                    return false;
                }
            }
        }
        return true;
    }

    bool Space::makeEndlessLand(u32 seed, float spacing, float height, float roughness, u32 reach)
    {
        if (m_solids == nullptr)
        {
            return false;
        }
        startLand(seed, spacing, height, roughness);
        m_reach = reach < 1 ? 1 : reach > 12 ? 12 : reach;
        return true;
    }

    bool Space::makeSourcedLand(LandSource source, void* user, void (*letGo)(void*), float spacing, u32 reach)
    {
        if (m_solids == nullptr || source == nullptr || !(spacing > 0))
        {
            if (letGo)
            {
                letGo(user);
            }
            return false;
        }
        startLand(0, spacing, 0, 0);
        m_source = source;
        m_sourceUser = user;
        m_sourceLetGo = letGo;
        m_reach = reach < 1 ? 1 : reach > 12 ? 12 : reach;
        return true;
    }

    void Space::letGoOfSource()
    {
        void (*letGo)(void*) = m_sourceLetGo;
        void* user = m_sourceUser;
        m_source = nullptr;
        m_sourceUser = nullptr;
        m_sourceLetGo = nullptr;
        if (letGo)
        {
            letGo(user);
        }
    }

    float Space::generate(int x, int z) const
    {
        if (m_source == nullptr)
        {
            return m_shape.generate(x, z) + sculpted(x, z);
        }
        // A corner outside every region, which is seldom asked: the source for it alone.
        float h = 0;
        gpu::Color unused;
        bool colored = false;
        const float spacing = m_shape.spacing;
        if (!m_source(m_sourceUser, static_cast<float>(x) * spacing, static_cast<float>(z) * spacing, spacing, 1, &h, &unused, colored) || !(h == h))
        {
            h = 0;
        }
        return m_shape.levelled(h, x, z) + sculpted(x, z);
    }

    const Space::Chunk* Space::chunkAt(int x, int z) const
    {
        const u32 slot = m_table[static_cast<u32>(z & 31) * 32 + static_cast<u32>(x & 31)];
        const Chunk* c = slot ? &m_chunks[slot - 1] : nullptr;
        return c && c->x == x && c->z == z ? c : nullptr;
    }

    float Space::corner(int x, int z) const
    {
        const int cx = x >> 5, cz = z >> 5;
        const Chunk* c = chunkAt(cx, cz);
        return c ? c->heights[static_cast<u32>(z - cz * 32 + 1) * kRow + static_cast<u32>(x - cx * 32 + 1)] : generate(x, z);
    }

    void Space::fillChunk(Chunk& c)
    {
        c.changed = true;
        grassChanged(static_cast<float>(c.x) * regionSize(), static_cast<float>(c.z) * regionSize(), static_cast<float>(c.x + 1) * regionSize(), static_cast<float>(c.z + 1) * regionSize());
        c.low = 1e9f;
        c.high = -1e9f;
        if (m_source)
        {
            // The whole region from the source at once, then levelled and sculpted as any land.
            static gpu::Color colors[kRow * kRow];
            bool colored = false;
            const float spacing = m_shape.spacing;
            const int firstX = c.x * 32 - 1, firstZ = c.z * 32 - 1;
            if (!m_source(m_sourceUser, static_cast<float>(firstX) * spacing, static_cast<float>(firstZ) * spacing, spacing, kRow, c.heights, colors, colored))
            {
                memset(c.heights, 0, kRow * kRow * sizeof(float));
                colored = false;
            }
            if (colored && c.colors == nullptr)
            {
                c.colors = static_cast<gpu::Color*>(memAlloc(kRow * kRow * sizeof(gpu::Color), MemTag::Scene));
            }
            if (c.colors && colored)
            {
                memcpy(c.colors, colors, sizeof(colors));
            }
            else if (c.colors)
            {
                memFree(c.colors);
                c.colors = nullptr;
            }
            for (u32 z = 0; z < kRow; z++)
            {
                for (u32 x = 0; x < kRow; x++)
                {
                    float& h = c.heights[z * kRow + x];
                    const int ix = firstX + static_cast<int>(x), iz = firstZ + static_cast<int>(z);
                    h = m_shape.levelled(h == h ? h : 0, ix, iz) + sculpted(ix, iz);
                    c.low = fminf(c.low, h);
                    c.high = fmaxf(c.high, h);
                }
            }
            return;
        }
        for (u32 z = 0; z < kRow; z++)
        {
            for (u32 x = 0; x < kRow; x++)
            {
                const float h = generate(c.x * 32 + static_cast<int>(x) - 1, c.z * 32 + static_cast<int>(z) - 1);
                c.heights[z * kRow + x] = h;
                c.low = fminf(c.low, h);
                c.high = fmaxf(c.high, h);
            }
        }
    }

    bool Space::addChunk(int x, int z)
    {
        u16& slot = m_table[static_cast<u32>(z & 31) * 32 + static_cast<u32>(x & 31)];
        if (slot)
        {
            return false;  // another, from very far away, that hasn't gone yet
        }
        Chunk c = {};
        c.x = x;
        c.z = z;
        c.heights = static_cast<float*>(memAlloc(kRow * kRow * sizeof(float), MemTag::Scene));
        if (c.heights == nullptr || !m_chunks.push(c))
        {
            memFree(c.heights);
            return false;
        }
        slot = static_cast<u16>(m_chunks.count());
        fillChunk(m_chunks[m_chunks.count() - 1]);
        return true;
    }

    void Space::removeChunk(u32 index)
    {
        Chunk& c = m_chunks[index];
        m_table[static_cast<u32>(c.z & 31) * 32 + static_cast<u32>(c.x & 31)] = 0;
        if (m_solids && m_solids->device())
        {
            m_solids->device()->destroyMesh(c.mesh);
        }
        memFree(c.heights);
        memFree(c.colors);
        m_chunks.swapRemove(index);
        if (index < m_chunks.count())
        {
            const Chunk& moved = m_chunks[index];
            m_table[static_cast<u32>(moved.z & 31) * 32 + static_cast<u32>(moved.x & 31)] = static_cast<u16>(index + 1);
        }
    }

    // What has come near, a little each step, and what has been left behind.
    void Space::stream()
    {
        m_regionsWaiting = 0;
        if (!m_landOn || m_shape.squares || m_focusCount == 0)
        {
            m_focusCount = 0;
            return;
        }
        const float size = regionSize();
        const u32 allowed = m_started ? 1 : 400;
        const float reach = m_started ? static_cast<float>(m_reach) + 0.5f : fminf(static_cast<float>(m_reach), 2) + 0.5f;
        for (u32 added = 0; added < allowed; added++)
        {
            float nearest = reach;
            int bx = 0, bz = 0;
            bool found = false;
            m_regionsWaiting = 0;
            for (u32 f = 0; f < m_focusCount; f++)
            {
                const float fx = m_focus[f].x / size - 0.5f, fz = m_focus[f].z / size - 0.5f;
                const int mx = static_cast<int>(floorf(fx + 0.5f)), mz = static_cast<int>(floorf(fz + 0.5f));
                const int r = static_cast<int>(reach) + 1;
                for (int z = mz - r; z <= mz + r; z++)
                {
                    for (int x = mx - r; x <= mx + r; x++)
                    {
                        const float dx = static_cast<float>(x) - fx, dz = static_cast<float>(z) - fz;
                        const float far = squareRoot(dx * dx + dz * dz);
                        if (far < reach && !chunkAt(x, z))
                        {
                            m_regionsWaiting++;
                            // Its place in the table may be another's, from very far away, for another camera: then
                            // the next nearest, until that one has gone, rather than none at all.
                            if (far < nearest && m_table[static_cast<u32>(z & 31) * 32 + static_cast<u32>(x & 31)] == 0)
                            {
                                nearest = far;
                                bx = x;
                                bz = z;
                                found = true;
                            }
                        }
                    }
                }
            }
            if (!found || !addChunk(bx, bz))
            {
                break;
            }
            if (m_regionEvents.count() < 2048)
            {
                m_regionEvents.push({ bx, bz, true });
            }
        }
        m_started = true;
        // A little farther than they come, so that they don't come and go at the edge.
        for (u32 i = 0; i < m_chunks.count();)
        {
            const Chunk& c = m_chunks[i];
            bool near = false;
            for (u32 f = 0; f < m_focusCount; f++)
            {
                const float dx = static_cast<float>(c.x) + 0.5f - m_focus[f].x / size, dz = static_cast<float>(c.z) + 0.5f - m_focus[f].z / size;
                near = near || squareRoot(dx * dx + dz * dz) < static_cast<float>(m_reach) + 1.7f;
            }
            if (near)
            {
                i++;
                continue;
            }
            if (m_regionEvents.count() < 2048)
            {
                m_regionEvents.push({ c.x, c.z, false });
            }
            for (const Spatial& s : m_spatials)
            {
                if (s.streamed && m_world.m_entities[s.owner].parent == kNone && static_cast<int>(floorf(s.place.x / size)) == c.x && static_cast<int>(floorf(s.place.z / size)) == c.z)
                {
                    m_world.destroyEntity(idOf(s.owner));
                }
            }
            removeChunk(i);
        }
        m_focusCount = 0;
    }

    bool Space::nextRegion(int& x, int& z, bool& arrived)
    {
        if (m_regionNext >= m_regionEvents.count())
        {
            m_regionEvents.clear();
            m_regionNext = 0;
            return false;
        }
        const RegionEvent& e = m_regionEvents[m_regionNext++];
        x = e.x;
        z = e.z;
        arrived = e.arrived;
        return true;
    }

    void Space::setStreamed(u32 id, bool streamed)
    {
        if (Spatial* s = spatial(id))
        {
            s->streamed = streamed;
        }
    }

    void Space::flatten(float x, float z, float radius, float level)
    {
        if (!m_landOn || !(radius > 0) || m_shape.flats.count() >= 256)
        {
            return;
        }
        m_shape.flats.push({ x, z, radius, level });
        const float size = regionSize(), reach = radius + m_shape.spacing * 2;
        for (Chunk& c : m_chunks)
        {
            const float lx = static_cast<float>(c.x) * size, lz = static_cast<float>(c.z) * size;
            if (x + reach > lx && x - reach < lx + size && z + reach > lz && z - reach < lz + size)
            {
                fillChunk(c);
            }
        }
    }

    void Space::setLandColors(const gpu::Color& low, const gpu::Color& middle, const gpu::Color& high, const gpu::Color& steep, float lowHeight, float highHeight)
    {
        m_shape.colors[0] = low;
        m_shape.colors[1] = middle;
        m_shape.colors[2] = high;
        m_shape.colors[3] = steep;
        m_shape.low = lowHeight;
        m_shape.high = highHeight;
        for (Chunk& c : m_chunks)
        {
            c.changed = true;
        }
        grassChanged(-1e9f, -1e9f, 1e9f, 1e9f);
    }

    float Space::heightAt(float x, float z) const
    {
        const float flat = m_hasGround ? m_ground : -1e6f;
        if (!m_landOn)
        {
            return flat;
        }
        const float gx = x / m_shape.spacing, gz = z / m_shape.spacing;
        const float half = m_shape.squares ? static_cast<float>(m_shape.squares) * 0.5f : 1e6f;
        if (!(gx >= -half && gz >= -half && gx <= half && gz <= half))
        {
            return flat;
        }
        int ix = static_cast<int>(floorf(gx)), iz = static_cast<int>(floorf(gz));
        if (m_shape.squares)
        {
            // The far edge belongs to the last square.
            ix = ix >= static_cast<int>(half) ? ix - 1 : ix;
            iz = iz >= static_cast<int>(half) ? iz - 1 : iz;
        }
        if (isHole(ix, iz))
        {
            return flat;
        }
        const float tx = gx - static_cast<float>(ix), tz = gz - static_cast<float>(iz);
        float a, b, c, d;
        const int cx = ix >> 5, cz = iz >> 5;
        if (const Chunk* chunk = chunkAt(cx, cz))
        {
            const float* row = chunk->heights + static_cast<u32>(iz - cz * 32 + 1) * kRow + static_cast<u32>(ix - cx * 32 + 1);
            a = row[0];
            b = row[1];
            c = row[kRow];
            d = row[kRow + 1];
        }
        else
        {
            a = corner(ix, iz);
            b = corner(ix + 1, iz);
            c = corner(ix, iz + 1);
            d = corner(ix + 1, iz + 1);
        }
        // On the same two triangles that are drawn.
        const float h = tx > tz ? a + (b - a) * tx + (d - b) * tz : a + (c - a) * tz + (d - c) * tx;
        return fmaxf(h, flat);
    }

    Vec3 Space::normalAt(float x, float z) const
    {
        if (!m_landOn)
        {
            return { 0, 1, 0 };
        }
        const float e = m_shape.spacing * 0.5f;
        const float l = heightAt(x - e, z), r = heightAt(x + e, z), n = heightAt(x, z - e), f = heightAt(x, z + e);
        if (l < -9e5f || r < -9e5f || n < -9e5f || f < -9e5f)
        {
            return { 0, 1, 0 };
        }
        return Vec3((l - r) / (2 * e), 1, (n - f) / (2 * e)).normalized();
    }

    void Space::buildChunk(Chunk& chunk)
    {
        chunk.changed = false;
        MeshData d;
        const u32 row = kChunk + 1;
        for (u32 z = 0; z <= kChunk; z++)
        {
            for (u32 x = 0; x <= kChunk; x++)
            {
                const float* at = chunk.heights + (z + 1) * kRow + x + 1;
                const Vec3 normal = Vec3((at[-1] - at[1]) / (2 * m_shape.spacing), 1, (at[-static_cast<int>(kRow)] - at[kRow]) / (2 * m_shape.spacing)).normalized();
                const float px = static_cast<float>(chunk.x * 32 + static_cast<int>(x)) * m_shape.spacing, pz = static_cast<float>(chunk.z * 32 + static_cast<int>(z)) * m_shape.spacing;
                gpu::Color color = chunk.colors ? chunk.colors[(z + 1) * kRow + x + 1] : landColor(*at, normal, px, pz);
                if (const u8* paint = painted(chunk.x * 32 + static_cast<int>(x), chunk.z * 32 + static_cast<int>(z)))
                {
                    color = mix(color, { static_cast<float>(paint[0]) / 255, static_cast<float>(paint[1]) / 255, static_cast<float>(paint[2]) / 255, 1 }, static_cast<float>(paint[3]) / 255);
                }
                // Within the region, so that they stay exact far from the middle; the grain repeats anyway.
                d.vertex({ px, *at, pz }, normal, color, static_cast<float>(x) * m_shape.spacing * 0.25f, static_cast<float>(z) * m_shape.spacing * 0.25f);
            }
        }
        // A skirt all round, hanging down, hides the gaps between chunks of different detail.
        u32 rim[4 * kChunk];
        for (u32 i = 0; i < kChunk; i++)
        {
            rim[i] = i;
            rim[kChunk + i] = i * row + kChunk;
            rim[kChunk * 2 + i] = kChunk * row + kChunk - i;
            rim[kChunk * 3 + i] = (kChunk - i) * row;
        }
        const u32 skirt = d.vertices.count();
        for (const u32 i : rim)
        {
            gpu::MeshVertex v = d.vertices[i];
            v.y -= m_shape.spacing * 3;
            d.vertices.push(v);
        }
        // Every level from the same vertices: the triangles of all three, one after another.
        for (u32 detail = 0; detail < kChunkDetails; detail++)
        {
            const u32 step = 1u << (detail * 2 > 3 ? 3 : detail * 2);
            for (u32 z = 0; z < kChunk; z += step)
            {
                for (u32 x = 0; x < kChunk; x += step)
                {
                    const u32 a = z * row + x, b = a + step, c = a + step * row, e = c + step;
                    // A hole has triangles too, with nothing in them, as each level has as many everywhere.
                    const bool hole = isHole(chunk.x * 32 + static_cast<int>(x + step / 2), chunk.z * 32 + static_cast<int>(z + step / 2));
                    d.triangle(a, hole ? a : e, hole ? a : b);
                    d.triangle(a, hole ? a : c, hole ? a : e);
                }
            }
            for (u32 i = 0; i < 4 * kChunk; i += step)
            {
                const u32 next = (i + step) % (4 * kChunk);
                d.triangle(rim[i], rim[next], skirt + i);
                d.triangle(rim[next], skirt + next, skirt + i);
            }
        }
        gpu::Device& device = *m_solids->device();
        device.destroyMesh(chunk.mesh);
        chunk.mesh = device.createMesh(d.vertices.begin(), d.vertices.count(), d.indices.begin(), d.indices.count(), false);
    }

    void Space::drawLand(const gpu::View& view, const Frustum& frustum, bool shadow)
    {
        if (!m_landOn)
        {
            return;
        }
        const float size = regionSize();
        u32 first[kChunkDetails + 1] = {};
        for (u32 detail = 0; detail < kChunkDetails; detail++)
        {
            const u32 step = 1u << (detail * 2 > 3 ? 3 : detail * 2);
            const u32 squares = kChunk / step;
            first[detail + 1] = first[detail] + squares * squares * 6 + 4 * squares * 6;
        }
        // Meshes are made a few at a time, nearest first, while the land is streaming.
        u32 made = 0;
        for (Chunk& c : m_chunks)
        {
            const Vec3 middle((static_cast<float>(c.x) + 0.5f) * size, (c.low + c.high) * 0.5f, (static_cast<float>(c.z) + 0.5f) * size);
            const float tall = (c.high - c.low) * 0.5f;
            const float radius = squareRoot(size * size * 0.5f + tall * tall);
            const Vec3 d = middle - view.eye;
            const float far = fmaxf(0, squareRoot(d.dot(d)) - radius);
            if (shadow ? far > m_shadowDistance * 2 : !frustum.sees(middle, radius))
            {
                continue;
            }
            if (c.changed)
            {
                if (m_shape.squares == 0 && !c.mesh && made >= 2 && far > size)
                {
                    continue;
                }
                buildChunk(c);
                made++;
            }
            const u32 detail = far < size * 1.2f ? 0 : far < size * 3 ? 1 : 2;
            gpu::MeshDraw draw;
            draw.mesh = c.mesh;
            draw.texture = m_solids->grain();
            draw.repeat = true;
            draw.lines = m_lines && !shadow;
            draw.first = first[detail];
            draw.count = first[detail + 1] - first[detail];
            if (draw.lines || (detail == 0 && m_landEdits.anyHoles()))
            {
                // Without the skirt, which comes last: from under the land it would be a curtain.
                const u32 step = 1u << (detail * 2 > 3 ? 3 : detail * 2);
                draw.count -= 4 * kChunk / step * 6;
            }
            pickLights(view, middle, radius, draw);
            m_solids->device()->drawMesh(draw);
        }
    }

    // The land as rays see it: each square made, at its finest, without its skirt.
    void Space::traceLand()
    {
        if (!m_landOn)
        {
            return;
        }
        for (const Chunk& c : m_chunks)
        {
            if (c.mesh && !c.changed)
            {
                gpu::RayThing t;
                t.mesh = c.mesh;
                t.count = kChunk * kChunk * 6;
                m_rayThings.push(t);
            }
        }
    }

    void Space::drawWater(const gpu::View& view)
    {
        if (!m_waters.on() || m_lines)
        {
            return;
        }
        gpu::Device& device = *m_solids->device();
        const auto ground = [](const void* user, float x, float z) { return static_cast<const Space*>(user)->heightAt(x, z); };
        gpu::MeshDraw draw;
        // Reaching as far as can be seen.
        if (!m_waters.prepare(device, view, m_far * 0.9f, m_time, m_skyHorizon, m_landChanges, ground, this, draw))
        {
            return;
        }
        pickLights(view, { view.eye.x, m_waters.level(), view.eye.z }, 30, draw);
        device.drawMesh(draw);
    }
}
