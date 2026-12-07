#include "scene/planet.h"

#include "assets/geometry.h"
#include "base/log.h"
#include "base/memory.h"

#include <atomic>
#include <math.h>


namespace nx
{
    namespace
    {
        constexpr u32 kSquares = 32;                  // each piece, each way
        constexpr u32 kRow = kSquares + 3;            // and one more all round, for its normals
        constexpr u32 kMostBuilding = 48;
        constexpr float kQuarter = 1.5707963f;        // of a turn: a face across, at the radius

        // Each face of the cube: which way it faces, and its two sides, so that their cross is the first.
        const Vec3 kFaces[6][3] = {
            { { 1, 0, 0 }, { 0, 0, -1 }, { 0, 1, 0 } }, { { -1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },
            { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } }, { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
            { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } }, { { 0, 0, -1 }, { -1, 0, 0 }, { 0, 1, 0 } },
        };

        // A place on a face, -1 to 1 each way, onto the ball: so that the squares near the corners of the cube are
        // not much smaller than those in the middle. In doubles, so that pieces meet exactly.
        void onBall(u32 face, double a, double b, double (&out)[3])
        {
            const Vec3* f = kFaces[face];
            const double x = f[0].x + a * f[1].x + b * f[2].x, y = f[0].y + a * f[1].y + b * f[2].y, z = f[0].z + a * f[1].z + b * f[2].z;
            const double xx = x * x, yy = y * y, zz = z * z;
            out[0] = x * sqrt(1 - yy / 2 - zz / 2 + yy * zz / 3);
            out[1] = y * sqrt(1 - zz / 2 - xx / 2 + zz * xx / 3);
            out[2] = z * sqrt(1 - xx / 2 - yy / 2 + xx * yy / 3);
        }

        Vec3 toVec(const double (&d)[3]) { return { static_cast<float>(d[0]), static_cast<float>(d[1]), static_cast<float>(d[2]) }; }

        // Gradient noise of its own, so that nothing else's seed changes the planet: -1 to 1, a unit between hills.
        u32 hashOf(int x, int y, int z, u32 seed)
        {
            u32 h = seed * 0x9E3779B9u ^ static_cast<u32>(x) * 0x85EBCA6Bu ^ static_cast<u32>(y) * 0xC2B2AE35u ^ static_cast<u32>(z) * 0x27D4EB2Fu;
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            h *= 0x297A2D39u;
            h ^= h >> 15;
            return h;
        }

        float slope(u32 h, float x, float y, float z)
        {
            static const float g[12][3] = { { 1, 1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { -1, -1, 0 }, { 1, 0, 1 }, { -1, 0, 1 },
                                            { 1, 0, -1 }, { -1, 0, -1 }, { 0, 1, 1 }, { 0, -1, 1 }, { 0, 1, -1 }, { 0, -1, -1 } };
            const float* v = g[h % 12];
            return v[0] * x + v[1] * y + v[2] * z;
        }

        float fade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
        float blend(float a, float b, float t) { return a + (b - a) * t; }

        float gradient(float px, float py, float pz, u32 seed)
        {
            const float fx = floorf(px), fy = floorf(py), fz = floorf(pz);
            const int x = static_cast<int>(fx), y = static_cast<int>(fy), z = static_cast<int>(fz);
            const float dx = px - fx, dy = py - fy, dz = pz - fz;
            const float u = fade(dx), v = fade(dy), w = fade(dz);
            const float a = blend(slope(hashOf(x, y, z, seed), dx, dy, dz), slope(hashOf(x + 1, y, z, seed), dx - 1, dy, dz), u);
            const float b = blend(slope(hashOf(x, y + 1, z, seed), dx, dy - 1, dz), slope(hashOf(x + 1, y + 1, z, seed), dx - 1, dy - 1, dz), u);
            const float c = blend(slope(hashOf(x, y, z + 1, seed), dx, dy, dz - 1), slope(hashOf(x + 1, y, z + 1, seed), dx - 1, dy, dz - 1), u);
            const float d = blend(slope(hashOf(x, y + 1, z + 1, seed), dx, dy - 1, dz - 1), slope(hashOf(x + 1, y + 1, z + 1, seed), dx - 1, dy - 1, dz - 1), u);
            return blend(blend(a, b, v), blend(c, d, v), w);
        }

        // How high the land is toward a direction, using only the layers of noise wider than twice the spacing: the
        // finer ones couldn't be seen between the corners anyway.
        float heightOf(const Planet::Shape& s, const Vec3& d, float spacing)
        {
            const float unit = s.radius / 1.6f;   // metres to a unit of noise at its widest
            const float px = d.x * 1.6f + s.offset.x, py = d.y * 1.6f + s.offset.y, pz = d.z * 1.6f + s.offset.z;
            // Continents and oceans.
            float continents = 0, amp = 1, f = 1;
            for (u32 o = 0; o < 5; o++)
            {
                continents += gradient(px * f, py * f, pz * f, s.seed + o) * amp;
                amp *= 0.5f;
                f *= 2.03f;
            }
            const float land = continents * 0.9f + 0.05f;
            // Mountains in ridges, on the land.
            const float rise = land * 2.5f < 0 ? 0 : land * 2.5f > 1 ? 1 : land * 2.5f;
            float ridges = 0;
            amp = 0.5f;
            f = 5;
            for (u32 o = 0; o < 10 && unit / f > spacing * 2; o++)
            {
                const float n = 1 - fabsf(gradient(px * f, py * f, pz * f, s.seed + 100 + o));
                ridges += n * n * amp;
                amp *= 0.5f;
                f *= 2.1f;
            }
            // And roughness everywhere, down to the stones.
            float rough = 0;
            amp = 0.05f;
            f = 40;
            for (u32 o = 0; o < 14 && unit / f > spacing * 2; o++)
            {
                rough += gradient(px * f, py * f, pz * f, s.seed + 200 + o) * amp;
                amp *= 0.5f;
                f *= 2.0f;
            }
            const float h = 0.5f * land + 0.55f * rise * ridges + rough;
            return s.height * (h < -1 ? -1 : h > 1 ? 1 : h);
        }

        gpu::Color mixed(const gpu::Color& a, const gpu::Color& b, float t)
        {
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1 };
        }

        gpu::Color scaled(const gpu::Color& a, float r, float g, float b) { return { a.r * r, a.g * g, a.b * b, 1 }; }

        // Noise over the planet for its colours' variety, in layers no finer than twice the spacing between corners
        // (finer couldn't be seen, and would shimmer as pieces are made finer): about -0.5 to 0.5.
        float patches(const Planet::Shape& s, const Vec3& d, float widest, u32 layers, u32 seed, float spacing)
        {
            const float unit = s.radius / 1.6f;
            const float px = d.x * 1.6f + s.offset.x, py = d.y * 1.6f + s.offset.y, pz = d.z * 1.6f + s.offset.z;
            float sum = 0, amp = 1, f = unit / widest;
            for (u32 o = 0; o < layers && unit / f > spacing * 2; o++)
            {
                sum += gradient(px * f, py * f, pz * f, s.seed + seed + o) * amp;
                amp *= 0.5f;
                f *= 2.1f;
            }
            return sum;
        }

        // Its colour: the sea by how deep it is; sand by it, then grass, rock on high and where it is steep, and snow on
        // the tops, lower toward the poles. With variety: grass lusher where it is wet and yellower where dry, darker
        // woods in patches on low gentle land, rock in bands, the sand a narrower beach and the snow's edge ragged.
        gpu::Color colorOf(const Planet::Shape& s, float h, float upright, const Vec3& d, float spacing)
        {
            const gpu::Color* c = s.colors;
            if (h < s.sea && s.underSea)
            {
                // The sea's floor, the water over it drawn for each pixel where depth can tell it is in front: sand in
                // the first metres, then the sea's own colours, as seen from far off, where depth can't.
                return mixed(mixed(c[0], c[4], (s.sea - h) / 3), c[5], (s.sea - h) / 80);   // as the water drawn over it
            }
            if (h < s.sea)
            {
                return mixed(c[4], c[5], (s.sea - h) / (s.height * 0.25f + 1));
            }
            const float above = (h - s.sea) / (s.height - s.sea + 1);
            const float pole = fabsf(d.y);
            if (!s.variety)
            {
                gpu::Color color = mixed(c[0], c[1], above * 60);
                color = mixed(color, c[2], (above - 0.35f) * 4);
                color = mixed(color, c[2], (0.93f - upright) * 8);
                const float snowLine = 0.7f - pole * pole * 0.75f;
                return mixed(color, c[3], (above - snowLine) * 10 + (upright - 0.85f) * 4);
            }
            const float wet = patches(s, d, 40000, 5, 300, spacing) * 1.6f;          // -0.8 to 0.8, in tens of kilometres
            const float woods = patches(s, d, 6000, 6, 320, spacing) * 1.8f;
            const float bands = patches(s, d, 3000, 4, 340, spacing);
            const float edge = patches(s, d, 2000, 6, 360, spacing);
            const gpu::Color lush = scaled(c[1], 0.8f, 1.06f, 0.85f), dry = scaled(c[1], 1.45f, 1.15f, 0.75f);
            gpu::Color grass = mixed(dry, lush, 0.5f + wet);
            // Woods: dark, where it is wet enough, low and gentle.
            const float wooded = (woods + wet * 0.5f - 0.05f) * 4 * (upright > 0.9f ? 1 : 0) * (above < 0.3f ? 1 : 0);
            grass = mixed(grass, scaled(c[1], 0.42f, 0.62f, 0.48f), wooded);
            gpu::Color color = mixed(c[0], grass, above * 200 + edge * 2);
            const gpu::Color rock = mixed(c[2], scaled(c[2], 1.18f, 1.0f, 0.82f), 0.5f + 0.5f * sinf(h * 0.03f + bands * 12));
            color = mixed(color, rock, (above - 0.35f + edge * 0.1f) * 4);
            color = mixed(color, rock, (0.93f - upright) * 8);
            const float snowLine = 0.7f - pole * pole * 0.75f + edge * 0.12f;
            return mixed(color, c[3], (above - snowLine) * 10 + (upright - 0.85f) * 4);
        }
    }

    // A piece being made, on the other thread or this one: all it needs is copied in.
    struct Planet::Build
    {
        Shape shape;
        u32 version = 0, node = 0, serial = 0;
        u32 i = 0, j = 0;
        u8 face = 0, level = 0;
        Vec3 origin;
        bool started = false;
        std::atomic<int> done{ 0 };
        MeshData data;
        float low = 0, high = 0;
        Vec3 places[kRow * kRow], ways[kRow * kRow];
        float heights[kRow * kRow];
    };

    void Planet::run(void* user)
    {
        Build& b = *static_cast<Build*>(user);
        const Shape& s = b.shape;
        const double scale = 2.0 / static_cast<double>(1u << b.level);
        const float spacing = s.radius * kQuarter / static_cast<float>(kSquares << b.level);
        Vec3* places = b.places;
        Vec3* ways = b.ways;
        float* heights = b.heights;
        b.low = 1e30f;
        b.high = 0;
        for (u32 y = 0; y < kRow; y++)
        {
            for (u32 x = 0; x < kRow; x++)
            {
                const double a = -1 + (static_cast<double>(b.i) + (static_cast<double>(x) - 1) / kSquares) * scale;
                const double c = -1 + (static_cast<double>(b.j) + (static_cast<double>(y) - 1) / kSquares) * scale;
                double d[3];
                onBall(b.face, a, c, d);
                const Vec3 way = toVec(d);
                const float h = heightOf(s, way, spacing);
                const double r = static_cast<double>(s.radius) + (h > s.sea || s.underSea ? h : s.sea);
                const u32 k = y * kRow + x;
                places[k] = { static_cast<float>(d[0] * r - b.origin.x), static_cast<float>(d[1] * r - b.origin.y), static_cast<float>(d[2] * r - b.origin.z) };
                ways[k] = way;
                heights[k] = h;
                if (x > 0 && y > 0 && x < kRow - 1 && y < kRow - 1)
                {
                    b.low = fminf(b.low, static_cast<float>(r));
                    b.high = fmaxf(b.high, static_cast<float>(r));
                }
            }
        }
        MeshData& m = b.data;
        m.clear();
        const u32 row = kSquares + 1;
        for (u32 y = 1; y <= kSquares + 1; y++)
        {
            for (u32 x = 1; x <= kSquares + 1; x++)
            {
                const u32 k = y * kRow + x;
                const Vec3 normal = (places[k + 1] - places[k - 1]).cross(places[k + kRow] - places[k - kRow]).normalized();
                m.vertex(places[k], normal, colorOf(s, heights[k], normal.dot(ways[k]), ways[k], spacing), 0, 0);
            }
        }
        // A skirt all round, hanging in toward the middle, hides the gaps between pieces of different detail.
        u32 rim[4 * kSquares];
        for (u32 i = 0; i < kSquares; i++)
        {
            rim[i] = i;
            rim[kSquares + i] = i * row + kSquares;
            rim[kSquares * 2 + i] = kSquares * row + kSquares - i;
            rim[kSquares * 3 + i] = (kSquares - i) * row;
        }
        const u32 skirt = m.vertices.count();
        const float hang = spacing * 3 + s.height * 0.02f;
        for (const u32 i : rim)
        {
            gpu::MeshVertex v = m.vertices[i];
            const Vec3 way = ways[(i / row + 1) * kRow + i % row + 1];
            v.x -= way.x * hang;
            v.y -= way.y * hang;
            v.z -= way.z * hang;
            m.vertices.push(v);
        }
        for (u32 y = 0; y < kSquares; y++)
        {
            for (u32 x = 0; x < kSquares; x++)
            {
                const u32 a = y * row + x, c = a + row;
                m.triangle(a, a + 1, c + 1);
                m.triangle(a, c + 1, c);
            }
        }
        for (u32 i = 0; i < 4 * kSquares; i++)
        {
            const u32 next = (i + 1) % (4 * kSquares);
            m.triangle(rim[i], skirt + i, rim[next]);
            m.triangle(rim[next], skirt + i, skirt + next);
        }
        b.done.store(1, std::memory_order_release);
    }

    void Planet::make(gpu::Device* device, u32 seed, float radius, float height, float sea)
    {
        clear(device);
        m_shape.seed = seed;
        m_shape.radius = radius < 100 ? 100 : radius;
        m_shape.height = height < 0 ? 0 : height > m_shape.radius * 0.2f ? m_shape.radius * 0.2f : height;
        m_shape.sea = sea < -m_shape.height ? -m_shape.height : sea > m_shape.height ? m_shape.height : sea;
        m_shape.offset = { static_cast<float>(hashOf(1, 2, 3, seed) % 1000) * 0.37f, static_cast<float>(hashOf(4, 5, 6, seed) % 1000) * 0.37f,
                           static_cast<float>(hashOf(7, 8, 9, seed) % 1000) * 0.37f };
        // As fine as about a metre and a half between corners.
        m_levels = 1;
        for (float spacing = m_shape.radius * kQuarter / kSquares; spacing > 3 && m_levels < 20; spacing *= 0.5f)
        {
            m_levels++;
        }
        m_version++;
        for (u32 f = 0; f < 6; f++)
        {
            m_nodes.push(Node());
        }
        for (u32 f = 0; f < 6 && m_nodes.count() == 6; f++)
        {
            Node& n = m_nodes[f];
            n.face = static_cast<u8>(f);
            n.origin = kFaces[f][0] * m_shape.radius;
            n.middle = n.origin;
            n.size = m_shape.radius * kQuarter;
            n.radius = n.size + m_shape.height;
            n.high = m_shape.radius + m_shape.height;
            n.used = true;
            n.serial = 1;
            ask(f);
        }
        if (!m_queueTried)
        {
            m_queueTried = true;
            m_threaded = m_queue.start();
        }
    }

    void Planet::clear(gpu::Device* device)
    {
        // What is being made is waited for: it may be using what it was given.
        for (Build* b : m_builds)
        {
            while (b->started && b->done.load(std::memory_order_acquire) == 0)
            {
                sleepMilliseconds(1);
            }
            destroy(b);
        }
        m_builds.clear();
        for (Node& n : m_nodes)
        {
            if (device && n.mesh)
            {
                device->destroyMesh(n.mesh);
            }
        }
        m_nodes.clear();
        m_free.clear();
        if (device && m_effect)
        {
            device->destroyEffect(m_effect);
        }
        m_effect = {};
        m_effectTried = false;
        m_shape.radius = 0;
        m_air = m_cover = m_cloudDepth = 0;
        m_fineAir = m_seaReflects = false;
        m_drawn = 0;
        m_version++;
    }

    float Planet::height(const Vec3& direction) const
    {
        return has() ? heightOf(m_shape, direction.normalized(), 0.5f) : 0;
    }

    float Planet::altitude(const Vec3& at) const
    {
        if (!has())
        {
            return 0;
        }
        const Vec3 e = m_turn.conjugate().rotate(at - m_place);
        const float d = e.length();
        if (d < 1)
        {
            return -m_shape.radius;
        }
        const float h = heightOf(m_shape, e / d, 0.5f);
        return d - m_shape.radius - (h > m_shape.sea ? h : m_shape.sea);
    }

    void Planet::setColors(const gpu::Color (&colors)[6])
    {
        for (u32 i = 0; i < 6; i++)
        {
            m_shape.colors[i] = colors[i];
        }
        // Each piece seen is made again, and drawn as it was until it is.
        m_version++;
    }

    void Planet::setAir(float thickness, const gpu::Color& scatter, float haze)
    {
        m_air = thickness < 0 ? 0 : thickness;
        m_scatter = scatter;
        m_haze = haze < 0 ? 0 : haze;
    }

    void Planet::setClouds(float cover, float height, float speed)
    {
        m_cover = cover < 0 ? 0 : cover > 1 ? 1 : cover;
        m_cloudHeight = height < 0 ? 0 : height;
        m_cloudSpeed = speed;
    }

    void Planet::range(const Vec3& eye, float& nearest, float& farthest) const
    {
        if (!has())
        {
            return;
        }
        const Vec3 e = m_turn.conjugate().rotate(eye - m_place);
        const float d = e.length();
        const float low = m_shape.radius + m_shape.sea, top = m_shape.radius + m_shape.height;
        const float up = d - low;
        const float near = up * 0.005f < 0.1f ? 0.1f : up * 0.005f > 50 ? 50 : up * 0.005f;
        nearest = fmaxf(nearest, near);
        const float over = (d > low ? squareRoot(d * d - low * low) : 0) + squareRoot(top * top - low * low);
        farthest = fmaxf(farthest, over * 1.05f);
    }

    u32 Planet::addChildren(u32 parent)
    {
        u32 first;
        if (m_free.count())
        {
            first = m_free[m_free.count() - 1];
            m_free.resize(m_free.count() - 1);
        }
        else
        {
            first = m_nodes.count();
            for (u32 k = 0; k < 4; k++)
            {
                if (!m_nodes.push(Node()))
                {
                    m_nodes.resize(first);
                    return 0xFFFFFFFF;
                }
            }
        }
        const Node p = m_nodes[parent];
        const double scale = 2.0 / static_cast<double>(1u << (p.level + 1));
        for (u32 k = 0; k < 4; k++)
        {
            Node& n = m_nodes[first + k];
            const u32 serial = n.serial + 1;
            n = Node();
            n.serial = serial;
            n.used = true;
            n.face = p.face;
            n.level = static_cast<u8>(p.level + 1);
            n.i = p.i * 2 + (k & 1);
            n.j = p.j * 2 + (k >> 1);
            double d[3];
            onBall(n.face, -1 + (n.i + 0.5) * scale, -1 + (n.j + 0.5) * scale, d);
            n.origin = toVec(d) * m_shape.radius;
            n.size = p.size * 0.5f;
            n.middle = n.origin;
            n.radius = n.size + m_shape.height;
            n.high = p.high;
        }
        m_nodes[parent].children = first;
        return first;
    }

    void Planet::freeChildren(gpu::Device& device, u32 parent)
    {
        const u32 first = m_nodes[parent].children;
        if (first == 0xFFFFFFFF)
        {
            return;
        }
        for (u32 k = 0; k < 4; k++)
        {
            freeChildren(device, first + k);
            Node& n = m_nodes[first + k];
            device.destroyMesh(n.mesh);
            n.mesh = {};
            n.used = false;
            n.asked = false;
            n.serial++;
        }
        m_nodes[parent].children = 0xFFFFFFFF;
        m_free.push(first);
    }

    void Planet::ask(u32 index)
    {
        Node& n = m_nodes[index];
        if (n.asked || m_builds.count() >= kMostBuilding)
        {
            return;
        }
        Build* b = create<Build>(MemTag::Scene);
        if (b == nullptr)
        {
            return;
        }
        n.asked = true;
        b->shape = m_shape;
        b->version = m_version;
        b->node = index;
        b->serial = n.serial;
        b->face = n.face;
        b->level = n.level;
        b->i = n.i;
        b->j = n.j;
        b->origin = n.origin;
        m_builds.push(b);
        if (m_threaded && m_queue.add(&Planet::run, b))
        {
            b->started = true;
        }
    }

    void Planet::finish(gpu::Device& device)
    {
        // Where there is no other thread, or it was full: a few here.
        u32 here = 0;
        for (Build* b : m_builds)
        {
            if (!b->started && here < 2)
            {
                if (m_threaded && m_queue.add(&Planet::run, b))
                {
                    b->started = true;
                    continue;
                }
                b->started = true;
                run(b);
                here++;
            }
        }
        for (u32 i = 0; i < m_builds.count();)
        {
            Build* b = m_builds[i];
            if (!b->started || b->done.load(std::memory_order_acquire) == 0)
            {
                i++;
                continue;
            }
            if (b->version == m_version && b->node < m_nodes.count() && m_nodes[b->node].serial == b->serial && m_nodes[b->node].used)
            {
                Node& n = m_nodes[b->node];
                device.destroyMesh(n.mesh);
                n.mesh = device.createMesh(b->data.vertices.begin(), b->data.vertices.count(), b->data.indices.begin(), b->data.indices.count(), false);
                const float mid = (b->low + b->high) * 0.5f, tall = (b->high - b->low) * 0.5f;
                n.middle = n.origin * (mid / m_shape.radius);
                n.radius = squareRoot(n.size * n.size * 0.8f + tall * tall);
                n.high = b->high;
                n.version = b->version;
                n.asked = false;
            }
            else if (b->node < m_nodes.count() && m_nodes[b->node].serial == b->serial)
            {
                m_nodes[b->node].asked = false;   // made for colours that have changed: again
            }
            destroy(b);
            m_builds.swapRemove(i);
        }
    }

    void Planet::visit(gpu::Device& device, u32 index, const Vec3& eye, const gpu::View& view, const Frustum& frustum)
    {
        const Node n = m_nodes[index];
        const Vec3 toward = eye - n.middle;
        const float distance = fmaxf(0, toward.length() - n.radius);
        const bool split = n.level + 1u < m_levels && distance < n.size * 1.6f * m_detail;
        if (!split && n.children != 0xFFFFFFFF)
        {
            freeChildren(device, index);
        }
        // Not if it is outside the view, or round the far side of the planet.
        if (!frustum.sees(m_place + m_turn.rotate(n.middle), n.radius))
        {
            return;
        }
        const float low = m_shape.radius + m_shape.sea, far = eye.length();
        if (far > low)
        {
            const float middleFar = n.middle.length();
            const float apart = acosf(fmaxf(-1, fminf(1, eye.dot(n.middle) / (far * middleFar + 1e-6f))));
            const float wide = middleFar > 1 ? asinf(fminf(1, n.radius / middleFar)) : 3.2f;
            const float over = acosf(fminf(1, low / far)) + acosf(fminf(1, low / fmaxf(n.high, low)));
            if (apart - wide > over)
            {
                return;
            }
        }
        if (split)
        {
            u32 first = m_nodes[index].children;
            if (first == 0xFFFFFFFF)
            {
                first = addChildren(index);
            }
            bool ready = first != 0xFFFFFFFF;
            for (u32 k = 0; k < 4 && first != 0xFFFFFFFF; k++)
            {
                if (!m_nodes[first + k].mesh)
                {
                    ready = false;
                    ask(first + k);
                }
            }
            if (ready)
            {
                for (u32 k = 0; k < 4; k++)
                {
                    visit(device, first + k, eye, view, frustum);
                }
                return;
            }
        }
        if (n.mesh)
        {
            if (n.version != m_version)
            {
                ask(index);
            }
            gpu::MeshDraw d;
            d.mesh = n.mesh;
            d.world = compose(m_place + m_turn.rotate(n.origin), m_turn, { 1, 1, 1 });
            d.fogged = false;
            device.drawMesh(d);
            m_drawn++;
        }
        else
        {
            ask(index);
        }
    }

    void Planet::draw(gpu::Device& device, const gpu::View& view, const Frustum& frustum)
    {
        m_drawn = 0;
        if (!has())
        {
            return;
        }
        // The land on down under the sea, where the air's pass draws the sea over it for each pixel: each piece seen
        // is made again when that changes.
        const bool underSea = m_sharpShore && airy(device);
        if (underSea != m_shape.underSea)
        {
            m_shape.underSea = underSea;
            m_version++;
        }
        finish(device);
        const Vec3 eye = m_turn.conjugate().rotate(view.eye - m_place);
        for (u32 f = 0; f < 6; f++)
        {
            visit(device, f, eye, view, frustum);
        }
    }

    namespace
    {
    // The air, worked out along the way to each pixel: light from the sun scattered toward the camera by the air (blue
    // first, so the sky is blue and sunsets red) and by haze (white, toward the sun), and what is behind dimmed by it;
    // a layer of clouds lit by the sun through the air, and their shadows on the land. Everything as the camera sees it,
    // the camera at 0, 0, 0. values[0]: the planet's middle and its radius at the sea; values[1]: toward the sun, and
    // the top of the air; values[2]: the air's scattering a metre for each colour, and how high before it is a third
    // as thick; values[3]: the haze's the same, the sun's strength and how much the clouds cover; values[4]: the sun's
    // light and the radius of the clouds; values[5..7]: what turns the camera's way of seeing into the planet's own,
    // with how fast the clouds go and how big they are (below 0 where the sea is drawn here), and how bright its lights
    // are (0 for none), read as extra1. values[2].w and values[3].y: the shallow and deep sea's colours, packed.
    const char kAir[] = R"(
float2 hitBall(float3 o, float3 d, float3 c, float r)
{
    float3 oc = c - o;
    float b = dot(d, oc);
    float l = length(oc);
    float h = b * b - (l - r) * (l + r);
    float s = sqrt(max(h, 0.0));
    return h < 0.0 ? float2(1e30, -1e30) : float2(b - s, b + s);
}

// How high the air, and the haze, are before each is a third as thick.
float airLow() { return (values[1].w - values[0].w) * 0.08; }
float hazeLow() { return (values[1].w - values[0].w) * 0.012; }

// A colour of 8 bits each, packed into a value.
float3 unpacked(float v)
{
    float r = floor(v / 65536.0);
    float g = floor((v - r * 65536.0) / 256.0);
    return float3(r, g, v - r * 65536.0 - g * 256.0) / 255.0;
}

float2 towardSun(float3 p)
{
    float3 c = values[0].xyz;
    float3 s = values[1].xyz;
    float2 ball = hitBall(p, s, c, values[0].w);
    float2 air = hitBall(p, s, c, values[1].w);
    float ds = max(air.y, 0.0) / 4.0;
    float2 depth = float2(0.0, 0.0);
    for (int i = 0; i < 4; i++)
    {
        float3 q = p + s * (ds * (float(i) + 0.5));
        float h = max(length(q - c) - values[0].w, 0.0);
        depth += float2(exp(-h / airLow()), exp(-h / hazeLow())) * ds;
    }
    bool shaded = ball.x > 0.0 && ball.x < 1e29;
    return shaded ? float2(1e9, 1e9) : depth;
}

// What else the air does, asked for: grain over the land (0 to 1), and above that, 2 for finer air, 4 for a sea that
// reflects.
float grainOf() { float v = values[3].z; return v - floor(v * 0.5) * 2.0; }
bool fineAir() { return fmod(floor(values[3].z * 0.5), 2.0) >= 1.0; }
bool seaReflects() { return floor(values[3].z * 0.5) >= 2.0; }

// Finer: toward the sun in steps closer together near the place, where the air is thickest.
float2 towardSunFine(float3 p)
{
    float3 c = values[0].xyz;
    float3 s = values[1].xyz;
    float2 ball = hitBall(p, s, c, values[0].w);
    float2 air = hitBall(p, s, c, values[1].w);
    float far = max(air.y, 0.0);
    float2 depth = float2(0.0, 0.0);
    for (int i = 0; i < 8; i++)
    {
        float u0 = float(i) / 8.0;
        float u1 = float(i + 1) / 8.0;
        float ds = far * (u1 * u1 - u0 * u0);
        float3 q = p + s * (far * (u0 * u0 + u1 * u1) * 0.5);
        float h = max(length(q - c) - values[0].w, 0.0);
        depth += float2(exp(-h / airLow()), exp(-h / hazeLow())) * ds;
    }
    bool shaded = ball.x > 0.0 && ball.x < 1e29;
    return shaded ? float2(1e9, 1e9) : depth;
}

// Finer: from o along d, in steps closest together where the way is lowest, so that the air along the horizon, thin
// only a few kilometres up and a thousand across, is all counted: the bright band round the planet's edge.
float3 scatterFine(float3 o, float3 d, float tA, float tB, out float3 through)
{
    float3 c = values[0].xyz;
    float3 betaR = values[2].xyz;
    float betaM = values[3].x;
    float tm = clamp(dot(d, c - o), tA, tB);
    float2 depth = float2(0.0, 0.0);
    float3 sumR = float3(0.0, 0.0, 0.0);
    float3 sumM = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 24; i++)
    {
        float ta;
        float tb;
        if (i < 12)
        {
            float u0 = float(11 - i) / 12.0;
            float u1 = float(12 - i) / 12.0;
            ta = tm - (tm - tA) * u1 * u1;
            tb = tm - (tm - tA) * u0 * u0;
        }
        else
        {
            float u0 = float(i - 12) / 12.0;
            float u1 = float(i - 11) / 12.0;
            ta = tm + (tB - tm) * u0 * u0;
            tb = tm + (tB - tm) * u1 * u1;
        }
        float ds = max(tb - ta, 0.0);
        float3 p = o + d * ((ta + tb) * 0.5);
        float h = max(length(p - c) - values[0].w, 0.0);
        float2 here = float2(exp(-h / airLow()), exp(-h / hazeLow())) * ds;
        float2 before = depth + here * 0.5;
        depth += here;
        float2 lit = towardSunFine(p);
        float3 a = exp(-(betaR * (before.x + lit.x) + betaM * 1.1 * (before.y + lit.y)));
        sumR += a * here.x;
        sumM += a * here.y;
    }
    through = exp(-(betaR * depth.x + betaM * 1.1 * depth.y));
    float mu = dot(d, values[1].xyz);
    float g = 0.76;
    float phaseR = 0.0597 * (1.0 + mu * mu);
    float phaseM = 0.1194 * ((1.0 - g * g) * (1.0 + mu * mu)) / ((2.0 + g * g) * pow(max(1.0 + g * g - 2.0 * g * mu, 0.0001), 1.5));
    return values[4].xyz * (sumR * betaR * phaseR + sumM * betaM * phaseM);
}

float3 scatterEven(float3 d, float tA, float tB, out float3 through);

float3 scatter(float3 d, float tA, float tB, out float3 through)
{
    if (fineAir())
    {
        return scatterFine(float3(0.0, 0.0, 0.0), d, tA, tB, through);
    }
    return scatterEven(d, tA, tB, through);
}

float3 scatterEven(float3 d, float tA, float tB, out float3 through)
{
    float3 c = values[0].xyz;
    float3 betaR = values[2].xyz;
    float betaM = values[3].x;
    float ds = max(tB - tA, 0.0) / 10.0;
    float2 depth = float2(0.0, 0.0);
    float3 sumR = float3(0.0, 0.0, 0.0);
    float3 sumM = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 10; i++)
    {
        float3 p = d * (tA + ds * (float(i) + 0.5));
        float h = max(length(p - c) - values[0].w, 0.0);
        float2 here = float2(exp(-h / airLow()), exp(-h / hazeLow())) * ds;
        depth += here;
        float2 lit = towardSun(p);
        float3 a = exp(-(betaR * (depth.x + lit.x) + betaM * 1.1 * (depth.y + lit.y)));
        sumR += a * here.x;
        sumM += a * here.y;
    }
    through = exp(-(betaR * depth.x + betaM * 1.1 * depth.y));
    float mu = dot(d, values[1].xyz);
    float g = 0.76;
    float phaseR = 0.0597 * (1.0 + mu * mu);
    float phaseM = 0.1194 * ((1.0 - g * g) * (1.0 + mu * mu)) / ((2.0 + g * g) * pow(max(1.0 + g * g - 2.0 * g * mu, 0.0001), 1.5));
    return values[4].xyz * (sumR * betaR * phaseR + sumM * betaM * phaseM);
}

float3 shown(float3 light) { return float3(1.0, 1.0, 1.0) - exp(-light); }

// The angle of x, y from the x axis, -pi to pi, near enough, in the words every GPU's effects have.
float angleOf(float y, float x)
{
    float ax = abs(x);
    float ay = abs(y);
    float a = min(ax, ay) / max(max(ax, ay), 1e-8);
    float s = a * a;
    float r = ((-0.0464964749 * s + 0.15931422) * s - 0.327622764) * s * a + a;
    r = ay > ax ? 1.57079637 - r : r;
    r = x < 0.0 ? 3.14159274 - r : r;
    return y < 0.0 ? -r : r;
}

float hashOf(float3 p)
{
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float smoothNoise(float3 x)
{
    float3 i = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    float a = lerp(lerp(hashOf(i), hashOf(i + float3(1.0, 0.0, 0.0)), f.x), lerp(hashOf(i + float3(0.0, 1.0, 0.0)), hashOf(i + float3(1.0, 1.0, 0.0)), f.x), f.y);
    float b = lerp(lerp(hashOf(i + float3(0.0, 0.0, 1.0)), hashOf(i + float3(1.0, 0.0, 1.0)), f.x), lerp(hashOf(i + float3(0.0, 1.0, 1.0)), hashOf(i + float3(1.0, 1.0, 1.0)), f.x), f.y);
    return lerp(a, b, f.z);
}

)"
                          // In two, each within what one string can be.
                          R"(
// How much the clouds cover, and how deep they are: 0 for a layer as thin as a sheet. Deep, they are packed in one
// value as minus the depth's whole metres and the cover.
float cloudCover() { float v = values[3].w; return v < 0.0 ? -v - floor(-v) : v; }
float cloudDepth() { float v = values[3].w; return v < 0.0 ? floor(-v) : 0.0; }

float cloudAt(float3 p)
{
    float3 q = (p - values[0].xyz) / values[0].w;
    float3 w = values[5].xyz * q.x + values[6].xyz * q.y + values[7].xyz * q.z;
    w = w * abs(values[6].w) + float3(time * values[5].w, 0.0, 0.0);
    float n = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; i++)
    {
        n += smoothNoise(w) * a;
        w = w * 2.03 + float3(1.7, 9.2, 3.1);
        a *= 0.5;
    }
    return saturate((n - lerp(0.72, 0.22, cloudCover())) * 6.0);
}

// Deep clouds: how thick they are at a place, 0 to 1. The same billows as the thin layer's, rounder at the base and
// thinning to the top, their edges worn away finer, by how much detail (0 to 1, fading out far off).
float cloudThick(float3 p, float detail)
{
    float3 c = values[0].xyz;
    float deep = cloudDepth();
    float h = (length(p - c) - values[4].w) / deep;
    if (h <= 0.0 || h >= 1.0)
    {
        return 0.0;
    }
    float3 q = (p - c) / values[0].w;
    float3 w = values[5].xyz * q.x + values[6].xyz * q.y + values[7].xyz * q.z;
    w = w * abs(values[6].w) + float3(time * values[5].w, 0.0, 0.0);
    float n = 0.0;
    float a = 0.5;
    for (int i = 0; i < 4; i++)
    {
        n += smoothNoise(w) * a;
        w = w * 2.03 + float3(1.7, 9.2, 3.1);
        a *= 0.5;
    }
    float shape = saturate(h * 5.0) * saturate((1.0 - h) * 1.5);
    float thick = saturate((n - lerp(0.68, 0.2, cloudCover()) - (1.0 - shape) * 0.22) * 3.5);
    if (thick > 0.0 && detail > 0.0)
    {
        // Worn by billows a third as wide as the clouds are deep.
        float3 f = w * (values[0].w / (abs(values[6].w) * 16.0)) / (deep * 0.35);
        float wear = smoothNoise(f) * 0.65 + smoothNoise(f * 2.7 + float3(4.1, 0.0, 2.3)) * 0.35;
        thick = saturate((thick - wear * 0.45 * detail) / (1.0 - 0.45 * detail));
    }
    return thick;
}

// Through deep clouds from t0 to t1 along d: the light they scatter toward the camera, and how much of what is behind
// them still shows. The sun's light at each place dimmed by the clouds toward it and the air, scattered most just
// past the sun (their edges glow round it), with light again from the sky round them, more at their tops.
float3 throughClouds(float3 d, float t0, float t1, float2 uv, out float through)
{
    through = 1.0;
    float3 light = float3(0.0, 0.0, 0.0);
    float3 c = values[0].xyz;
    float3 s = values[1].xyz;
    float deep = cloudDepth();
    float sigma = 0.012;   // how much a metre of the thickest cloud hides, near enough as clouds do
    float ds = (t1 - t0) / 40.0;
    float jitter = hashOf(float3(floor(uv * size), 0.37));
    float mu = dot(d, s);
    float g = 0.6;
    float forward = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 0.0001), 1.5);
    float phase = 0.7 + 0.3 * min(forward, 8.0);
    float3 sun = values[4].xyz / 20.0;
    for (int i = 0; i < 40; i++)
    {
        float t = t0 + ds * (float(i) + jitter);
        float3 p = d * t;
        float rho = cloudThick(p, saturate(1.5 - t / (deep * 25.0)));
        if (rho > 0.002)
        {
            // Toward the sun through the clouds, in longer steps.
            float toward = 0.0;
            float step = deep * 0.08;
            float along = 0.0;
            for (int j = 0; j < 4; j++)
            {
                along += step;
                toward += cloudThick(p + s * along, 0.0) * step;
                step *= 1.9;
            }
            float3 up = normalize(p - c);
            float2 lit = towardSun(p);
            float3 reach = exp(-(values[2].xyz * lit.x + values[3].x * 1.1 * lit.y));
            // Light scattered again inside, as clouds are: the first term alone would leave their middles black.
            float sunThrough = exp(-sigma * toward) + 0.25 * exp(-sigma * toward * 0.04) + 0.12 * exp(-sigma * toward * 0.01);
            float height = saturate((length(p - c) - values[4].w) / deep);
            float day = saturate(dot(up, s) * 3.0 + 0.4);
            // The sky's light from round them, and the land's from under them.
            float3 sky = sun * day * (float3(0.32, 0.38, 0.48) * lerp(0.7, 1.0, height) + float3(0.1, 0.1, 0.08) * (1.0 - height)) + float3(0.02, 0.025, 0.035);
            float3 here = sun * reach * sunThrough * phase * 0.6 + sky;
            float a = exp(-sigma * rho * ds);
            light += through * here * (1.0 - a);
            through *= a;
            if (through < 0.01)
            {
                break;
            }
        }
    }
    return light;
}

float3 cloudLight(float3 p)
{
    float3 c = values[0].xyz;
    float3 up = normalize(p - c);
    float2 lit = towardSun(p);
    float3 sun = values[4].xyz / 20.0;
    float3 reach = exp(-(values[2].xyz * lit.x + values[3].x * 1.1 * lit.y));
    return sun * reach * saturate(dot(up, values[1].xyz) * 0.7 + 0.45) * 0.9 + float3(0.03, 0.035, 0.045);
}

// What a still sea reflects from a place on it, looking along r: the sky, and the clouds in it, lit as from afar.
float3 reflected(float3 p, float3 r)
{
    float3 c = values[0].xyz;
    float3 s = values[1].xyz;
    float2 air = hitBall(p, r, c, values[1].w);
    float3 through;
    float3 skyLight = scatterFine(p, r, 0.0, max(air.y, 0.0), through);
    float3 seen = shown(skyLight);
    float cover = cloudCover();
    float deep = cloudDepth();
    if (cover > 0.0)
    {
        float3 sun = values[4].xyz / 20.0;
        float2 base = hitBall(p, r, c, values[4].w);
        float a = 0.0;
        float3 at = p + r * base.y;
        if (deep > 0.0)
        {
            float2 top = hitBall(p, r, c, values[4].w + deep);
            float thick = 0.0;
            for (int k = 0; k < 4; k++)
            {
                thick += cloudThick(p + r * lerp(base.y, top.y, (float(k) + 0.5) / 4.0), 0.0);
            }
            a = 1.0 - exp(-thick * min(top.y - base.y, deep * 8.0) * 0.003);
        }
        else
        {
            a = cloudAt(at) * 0.95;
        }
        float day = saturate(dot(normalize(at - c), s) * 3.0 + 0.4);
        float3 cloud = shown(sun * day * 0.8 + sun * float3(0.3, 0.36, 0.45) * day * 0.5);
        seen = lerp(seen, cloud * through + seen * (1.0 - through) * 0.5, a);
    }
    return seen;
}

float4 effect(float2 uv, float4 color)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 ray = float3(ndc.x / effectScene.x, ndc.y / effectScene.y, 1.0);
    float3 d = normalize(ray);
    float away = depthAt(uv);
    bool sky = away >= farthest * 0.999;
    float tScene = away * length(ray);
    float3 c = values[0].xyz;
    float3 s = values[1].xyz;
    float2 ball = hitBall(float3(0.0, 0.0, 0.0), d, c, values[0].w);
    bool ground = ball.x > 0.0 && ball.x < 1e29;
    float3 result = color.rgb;
    float3 sun = values[4].xyz / 20.0;
    // The sea, for each pixel where the land goes on down under it: its surface in front of the land, so that the
    // shore is exactly where the land comes out of it however coarse the land is there, and the water clear where
    // it is shallow.
    // Only where depth can tell how far the land is behind it: by more than depth's steps there, which grow with the
    // square of the distance (24 bits of it, from the near plane). Where it can't (far off, over shallows) the land's
    // own colours under the sea are the water's, by the same depth, and the two fade into each other there, so that
    // nothing jumps from one frame to the next.
    bool wet = false;
    if (values[6].w < 0.0 && !sky && ground && ball.x < tScene)
    {
        float nearest = abs(effectScene.w / effectScene.z);
        float step = tScene * tScene / max(nearest, 0.01) * 1.2e-7 + tScene * 1e-5;
        float gap = tScene - ball.x;
        float sure = saturate((gap - step * 2.0) / (step * 2.0 + 0.001));
        if (sure > 0.0)
        {
            float3 p = d * ball.x;
            float3 n = normalize(p - c);
            float deep = gap * max(dot(-d, n), 0.05);
            float3 water = lerp(unpacked(values[2].w), unpacked(values[3].y), saturate(deep / 80.0));
            float3 lit = water * (sun * saturate(dot(n, s)) + float3(0.12, 0.14, 0.18));
            // The sun off it: a small bright glint in a wider sheen.
            float facing = saturate(dot(n, normalize(s - d)));
            float3 shown = lerp(result, lit, 1.0 - exp(-deep / 5.0)) + sun * (pow(facing, 30000.0) * 3.0 + pow(facing, 800.0) * 0.3);
            if (seaReflects())
            {
                // The sky and the clouds in it, more the flatter it is seen.
                float3 r = reflect(d, n);
                r = normalize(r + n * max(-dot(r, n), 0.0) * 1.01);
                float fresnel = 0.02 + 0.98 * pow(1.0 - saturate(dot(-d, n)), 5.0);
                shown = lerp(shown, reflected(p, r), fresnel);
            }
            result = lerp(result, shown, sure);
            tScene = lerp(tScene, ball.x, sure);
            wet = sure > 0.5;
        }
    }
    // Grain over the land: bumps lit by the sun and a little colour, in layers as fine as a few pixels wherever it
    // is seen, so finer nearer, the finest fading in and the widest out as the camera comes down.
    if (grainOf() > 0.0 && !sky && !wet && tScene > 8.0)
    {
        float3 here3 = d * tScene;
        float3 q = (here3 - c) / values[0].w;
        // Only on what faces up, as the land does, from how depth changes beside it: not the walls on it.
        float3 facing = normalize(cross(ddx(here3), ddy(here3)));
        float flat = saturate((abs(dot(facing, normalize(q))) - 0.6) * 4.0);
        float3 w = (values[5].xyz * q.x + values[6].xyz * q.y + values[7].xyz * q.z) * values[0].w;
        float3 toSun = values[5].xyz * s.x + values[6].xyz * s.y + values[7].xyz * s.z;
        float level = log2(max(tScene * 0.004, 1.0));
        float base = floor(level);
        float fade = level - base;
        float bumps = 0.0;
        float tone = 0.0;
        for (int i = 0; i < 4; i++)
        {
            float wide = exp2(base + float(i));
            float weight = i == 0 ? 1.0 - fade : (i == 3 ? fade : 1.0);
            float3 at = w / wide + float3(float(i) * 17.0, float(i) * 5.0, 0.0);
            float here = smoothNoise(at);
            bumps += (here - smoothNoise(at + toSun * 0.3)) * weight;
            tone += (here - 0.5) * weight;
        }
        float lit = saturate(dot(normalize(q), s) * 3.0 + 0.3);
        result *= 1.0 + grainOf() * (bumps * 0.9 * lit + tone * 0.3) * saturate((tScene - 8.0) / 24.0) * flat;
    }
    if (sky && !ground)
    {
        result += sun * 6.0 * smoothstep(0.99985, 0.99996, dot(d, s));
    }
    float clouds = cloudCover();
    float cloudR = values[4].w;
    float deep = cloudDepth();
    // The clouds' shadows on the land under them.
    if (!sky && clouds > 0.0)
    {
        float3 p = d * tScene;
        if (length(p - c) < cloudR)
        {
            if (deep > 0.0)
            {
                // Through them toward the sun, at three heights.
                float2 low = hitBall(p, s, c, cloudR);
                float toward = 0.0;
                for (int k = 0; k < 3; k++)
                {
                    float2 at = hitBall(p, s, c, cloudR + deep * (float(k) + 0.5) / 3.0);
                    toward += cloudThick(p + s * at.y, 0.0);
                }
                result *= lerp(0.35, 1.0, exp(-toward * deep * 0.004));
            }
            else
            {
                float2 up = hitBall(p, s, c, cloudR);
                result *= 1.0 - 0.6 * cloudAt(p + s * up.y);
            }
        }
    }
    // Its lights, where it is night: from the picture of the whole planet, by where the land is in its own frame.
    if (!sky && values[7].w > 0.0)
    {
        float3 p = d * tScene;
        float3 q = (p - c) / values[0].w;
        if (length(q) < 1.1)
        {
            float3 w = normalize(values[5].xyz * q.x + values[6].xyz * q.y + values[7].xyz * q.z);
            float2 at = float2(angleOf(w.z, w.x) * 0.15915494 + 0.5, acos(clamp(w.y, -1.0, 1.0)) * 0.31830989);
            float night = saturate((0.05 - dot(normalize(q), s)) * 5.0);
            result += extra1(at).rgb * values[7].w * night;
        }
    }
    float2 air = hitBall(float3(0.0, 0.0, 0.0), d, c, values[1].w);
    if (air.y > 0.0 && air.x < 1e29)
    {
        float tA = max(air.x, 0.0);
        float tEnd = air.y;
        if (ground)
        {
            tEnd = min(tEnd, ball.x);
        }
        if (!sky)
        {
            tEnd = min(tEnd, tScene);
        }
        float2 shell = hitBall(float3(0.0, 0.0, 0.0), d, c, cloudR);
        float tc = length(c) > cloudR ? shell.x : shell.y;
        // Deep clouds: where the way goes through their layer, from its top down to its base, no further than so many
        // times as deep, nor past what is there.
        float t0 = 0.0;
        float t1 = 0.0;
        if (clouds > 0.0 && deep > 0.0)
        {
            float2 top = hitBall(float3(0.0, 0.0, 0.0), d, c, cloudR + deep);
            float2 base = hitBall(float3(0.0, 0.0, 0.0), d, c, cloudR);
            t0 = max(top.x, 0.0);
            t1 = top.y;
            if (length(c) > cloudR)
            {
                t1 = base.x > 0.0 && base.x < 1e29 ? min(t1, base.x) : t1;
            }
            else
            {
                t0 = max(t0, base.y);
            }
            t1 = min(min(t1, t0 + deep * 60.0), tEnd);
            t0 = max(t0, tA);
        }
        if (tEnd > tA && t1 > t0)
        {
            float cleared;
            float3 inClouds = throughClouds(d, t0, t1, uv, cleared);
            float3 before;
            float3 lightBefore = scatter(d, tA, t0, before);
            float3 after;
            float3 lightAfter = scatter(d, t0, tEnd, after);
            float3 behind = shown(lightAfter) + after * result;
            result = shown(lightBefore) + before * (inClouds + cleared * behind);
        }
        else if (tEnd > tA)
        {
            if (clouds > 0.0 && deep == 0.0 && tc > tA && tc < tEnd && tc < 1e29)
            {
                float a = cloudAt(d * tc) * 0.95;
                float3 before;
                float3 lightBefore = scatter(d, tA, tc, before);
                float3 after;
                float3 lightAfter = scatter(d, tc, tEnd, after);
                float3 behind = shown(lightAfter) + after * result;
                result = shown(lightBefore) + before * lerp(behind, cloudLight(d * tc), a);
            }
            else
            {
                float3 through;
                float3 light = scatter(d, tA, tEnd, through);
                result = shown(light) + through * result;
            }
        }
    }
    return float4(result, color.a);
}
)";
    }

    void Planet::drawAir(gpu::Device& device, const gpu::View& view, float time, const gpu::Scissor& area, gpu::Texture lights, float brightness)
    {
        if (!airy(device))
        {
            return;
        }
        if (!m_effectTried)
        {
            m_effectTried = true;
            char error[256] = "";
            m_effect = device.createEffect(gpu::EffectKind::Picture, kAir, error, sizeof(error));
            if (!m_effect && error[0])
            {
                NX_WARN("the planet's air: %s", error);
            }
        }
        if (!m_effect)
        {
            return;
        }
        // As the camera sees it: right, up and away.
        const float* v = view.view.m;
        auto seen = [v](const Vec3& p, float w) {
            return Vec3(v[0] * p.x + v[4] * p.y + v[8] * p.z + v[12] * w, v[1] * p.x + v[5] * p.y + v[9] * p.z + v[13] * w,
                        -(v[2] * p.x + v[6] * p.y + v[10] * p.z + v[14] * w));
        };
        const float ground = m_shape.radius + m_shape.sea, top = ground + m_air;
        const Vec3 middle = seen(m_place, 1);
        const Vec3 sun = seen(view.sunDirection.normalized(), 0);
        // As thick as Earth's a hundred kilometres is, however thick: as far through it, as much light scattered.
        const float thin = 100000 / m_air;
        const float strength = 20;
        float values[gpu::kEffectValues] = {};
        values[0] = middle.x;
        values[1] = middle.y;
        values[2] = middle.z;
        values[3] = ground;
        values[4] = sun.x;
        values[5] = sun.y;
        values[6] = sun.z;
        values[7] = top;
        const float most = fmaxf(m_scatter.r, fmaxf(m_scatter.g, fmaxf(m_scatter.b, 0.0001f)));
        values[8] = m_scatter.r / most * 33.1e-6f * thin;
        values[9] = m_scatter.g / most * 33.1e-6f * thin;
        values[10] = m_scatter.b / most * 33.1e-6f * thin;
        const auto packed = [](const gpu::Color& c) {
            const auto byte = [](float v) { return floorf((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + 0.5f); };
            return byte(c.r) * 65536 + byte(c.g) * 256 + byte(c.b);
        };
        values[11] = packed(m_shape.colors[4]);
        values[12] = 21e-6f * thin * m_haze;
        values[13] = packed(m_shape.colors[5]);
        // Grain, with what else is asked for above it: 2 finer air, 4 a sea that reflects. The sun's strength is the
        // shader's own 20.
        values[14] = m_grain + (m_fineAir ? 2.0f : 0.0f) + (m_seaReflects && m_shape.underSea ? 4.0f : 0.0f);
        // Deep clouds packed with how much they cover: minus the depth's whole metres and the cover.
        values[15] = m_cloudDepth >= 1 && m_cover > 0 ? -(floorf(m_cloudDepth) + fminf(m_cover, 0.999f)) : m_cover;
        values[16] = view.sunColor.r * strength;
        values[17] = view.sunColor.g * strength;
        values[18] = view.sunColor.b * strength;
        values[19] = m_cover > 0 ? ground + m_cloudHeight : 0;
        // The camera's right, up and away, in the planet's own frame.
        const Quat back = m_turn.conjugate();
        const float scale = 12;
        for (u32 k = 0; k < 3; k++)
        {
            const float sign = k == 2 ? -1.0f : 1.0f;
            const Vec3 axis = back.rotate(Vec3(v[k], v[4 + k], v[8 + k]) * sign);
            values[20 + k * 4] = axis.x;
            values[21 + k * 4] = axis.y;
            values[22 + k * 4] = axis.z;
        }
        values[23] = m_cloudSpeed * scale / m_shape.radius;
        values[27] = m_shape.underSea ? -scale : scale;
        values[31] = lights ? brightness : 0;
        device.setEffectTextures(m_effect, lights, {});
        device.applyEffect(m_effect, values, time, area);
    }
}
