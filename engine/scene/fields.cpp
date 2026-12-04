#include "scene/fields.h"
#include "base/grow_array.h"

#include <math.h>

namespace nx
{
    namespace
    {
        gpu::Color mix(const gpu::Color& a, const gpu::Color& b, float t)
        {
            return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
        }

        float largest(const Vec3& v)
        {
            return fmaxf(fabsf(v.x), fmaxf(fabsf(v.y), fabsf(v.z)));
        }
    }

    void Fields::clear(gpu::Device* device)
    {
        for (gpu::Mesh& m : m_meshes)
        {
            if (device)
            {
                device->destroyMesh(m);
            }
            m = {};
        }
        m_field.count = 0;
        m_made = -1;
        m_madeFrom = {};
    }

    float Fields::distance(const gpu::Field& field, const Vec3& at, gpu::Color* color)
    {
        Turns turns;
        turn(field, turns);
        return distance(field, turns, at, color);
    }

    void Fields::turn(const gpu::Field& field, Turns& turns)
    {
        for (u32 i = 0; i < field.count && i < gpu::kFieldShapes; i++)
        {
            turns.cosine[i] = cosf(field.shapes[i].turn);
            turns.sine[i] = sinf(field.shapes[i].turn);
        }
    }

    float Fields::distance(const gpu::Field& field, const Turns& turns, const Vec3& at, gpu::Color* color)
    {
        Vec3 p = at;
        if (field.repeat > 0)
        {
            p.x -= field.repeat * floorf(p.x / field.repeat + 0.5f);
            p.z -= field.repeat * floorf(p.z / field.repeat + 0.5f);
        }
        float found = 500;
        gpu::Color mixed = { 0, 0, 0, 1 };
        for (u32 i = 0; i < field.count && i < gpu::kFieldShapes; i++)
        {
            const gpu::FieldShape& s = field.shapes[i];
            Vec3 d = p - s.place;
            float far = 0;
            if (s.kind == gpu::FieldKind::Sphere)
            {
                // Too far away to make any difference: the usual answer, and found without a square root.
                const float reach = found + s.size.x + s.soft;
                const float square = d.dot(d);
                if (s.operation == gpu::FieldOperation::Join && reach > 0 && square > reach * reach)
                {
                    continue;
                }
                far = squareRoot(square) - s.size.x;
            }
            else
            {
                const float c = turns.cosine[i], n = turns.sine[i];
                d = { d.x * c - d.z * n, d.y, d.x * n + d.z * c };
                switch (s.kind)
                {
                case gpu::FieldKind::Box:
                {
                    const Vec3 q(fabsf(d.x) - s.size.x, fabsf(d.y) - s.size.y, fabsf(d.z) - s.size.z);
                    far = Vec3(fmaxf(q.x, 0), fmaxf(q.y, 0), fmaxf(q.z, 0)).length() + fminf(fmaxf(q.x, fmaxf(q.y, q.z)), 0) - 0.03f;
                    break;
                }
                case gpu::FieldKind::Torus:
                {
                    const float ring = squareRoot(d.x * d.x + d.z * d.z) - s.size.x;
                    far = squareRoot(ring * ring + d.y * d.y) - s.size.y;
                    break;
                }
                case gpu::FieldKind::Capsule:
                    d.y -= clampFloat(d.y, -s.size.y, s.size.y);
                    far = d.length() - s.size.x;
                    break;
                case gpu::FieldKind::Cylinder:
                {
                    const float wx = squareRoot(d.x * d.x + d.z * d.z) - s.size.x, wy = fabsf(d.y) - s.size.y;
                    far = fminf(fmaxf(wx, wy), 0) + squareRoot(fmaxf(wx, 0) * fmaxf(wx, 0) + fmaxf(wy, 0) * fmaxf(wy, 0));
                    break;
                }
                default: far = d.y; break;
                }
            }
            const float soft = s.soft > 0.0001f ? s.soft : 0.0001f;
            // Joined is the nearest of the two; cut and kept are the farthest.
            const float sign = s.operation == gpu::FieldOperation::Join ? 1.0f : -1.0f;
            far = s.operation == gpu::FieldOperation::Cut ? -far : far;
            const float h = clampFloat(0.5f + 0.5f * sign * (found - far) / soft, 0, 1);
            found = found + (far - found) * h - sign * soft * h * (1 - h);
            if (color && s.operation != gpu::FieldOperation::Keep)
            {
                mixed = mix(mixed, s.color, h);
            }
        }
        if (color)
        {
            *color = mixed;
        }
        return found;
    }

    // Surface nets: a vertex in each cell that the surface passes through, joined to its neighbours'.
    void Fields::mesh(const gpu::Field& field, const Vec3& middle, float half, u32 cells, MeshData& out)
    {
        out.clear();
        if (cells < 2 || cells > 60 || !(half > 0))
        {
            return;
        }
        const u32 points = cells + 1;
        GrowArray<float, MemTag::Frame> values;
        GrowArray<int, MemTag::Frame> made;
        if (!values.reserve(points * points * points) || !made.reserve(cells * cells * cells))
        {
            return;
        }
        const float step = 2 * half / static_cast<float>(cells);
        const Vec3 corner = middle - Vec3(half, half, half);
        const auto placeOf = [&](u32 x, u32 y, u32 z) { return corner + Vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) * step; };
        // In blocks: where the middle of one is farther from everything than its corners are from its
        // middle, there is no surface in it, and only the sign matters.
        constexpr u32 kBlock = 4;
        Turns turns;
        turn(field, turns);
        values.resize(points * points * points);
        const float reach = step * static_cast<float>(kBlock) * 0.8661f;
        for (u32 bz = 0; bz < points; bz += kBlock)
        {
            for (u32 by = 0; by < points; by += kBlock)
            {
                for (u32 bx = 0; bx < points; bx += kBlock)
                {
                    const float inside = static_cast<float>(kBlock - 1) * 0.5f;
                    const float here = distance(field, turns, placeOf(bx, by, bz) + Vec3(inside, inside, inside) * step, nullptr);
                    const bool empty = fabsf(here) > reach;
                    for (u32 z = bz; z < bz + kBlock && z < points; z++)
                    {
                        for (u32 y = by; y < by + kBlock && y < points; y++)
                        {
                            for (u32 x = bx; x < bx + kBlock && x < points; x++)
                            {
                                values[(z * points + y) * points + x] = empty ? here : distance(field, turns, placeOf(x, y, z), nullptr);
                            }
                        }
                    }
                }
            }
        }
        const auto valueAt = [&](u32 x, u32 y, u32 z) { return values[(z * points + y) * points + x]; };
        for (u32 z = 0; z < cells; z++)
        {
            for (u32 y = 0; y < cells; y++)
            {
                for (u32 x = 0; x < cells; x++)
                {
                    u32 inside = 0;
                    float v[8];
                    for (u32 k = 0; k < 8; k++)
                    {
                        v[k] = valueAt(x + (k & 1), y + ((k >> 1) & 1), z + (k >> 2));
                        inside += v[k] < 0;
                    }
                    if (inside == 0 || inside == 8)
                    {
                        made.push(-1);
                        continue;
                    }
                    // The middle of where the edges are crossed.
                    Vec3 sum;
                    float count = 0;
                    static const u8 edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
                    for (const auto& e : edges)
                    {
                        const float a = v[e[0]], b = v[e[1]];
                        if ((a < 0) != (b < 0))
                        {
                            const float t = a / (a - b);
                            const Vec3 pa(static_cast<float>(e[0] & 1), static_cast<float>((e[0] >> 1) & 1), static_cast<float>(e[0] >> 2));
                            const Vec3 pb(static_cast<float>(e[1] & 1), static_cast<float>((e[1] >> 1) & 1), static_cast<float>(e[1] >> 2));
                            sum = sum + pa + (pb - pa) * t;
                            count += 1;
                        }
                    }
                    const Vec3 at = placeOf(x, y, z) + sum / count * step;
                    gpu::Color color;
                    distance(field, turns, at, &color);
                    // Which way it goes up, from the corners.
                    const Vec3 normal = Vec3(v[1] + v[3] + v[5] + v[7] - v[0] - v[2] - v[4] - v[6], v[2] + v[3] + v[6] + v[7] - v[0] - v[1] - v[4] - v[5], v[4] + v[5] + v[6] + v[7] - v[0] - v[1] - v[2] - v[3]).normalized();
                    made.push(out.vertex(at, normal, color, 0, 0) ? static_cast<int>(out.vertices.count() - 1) : -1);
                }
            }
        }
        const auto madeAt = [&](u32 x, u32 y, u32 z) { return made[(z * cells + y) * cells + x]; };
        // Across each edge of the grid that the surface crosses go four vertices.
        for (u32 z = 1; z < cells; z++)
        {
            for (u32 y = 1; y < cells; y++)
            {
                for (u32 x = 1; x < cells; x++)
                {
                    const float here = valueAt(x, y, z);
                    const auto join = [&](float there, int a, int b, int c, int d)
                    {
                        if ((here < 0) != (there < 0) && a >= 0 && b >= 0 && c >= 0 && d >= 0)
                        {
                            const u32 q[4] = { static_cast<u32>(a), static_cast<u32>(here < 0 ? b : d), static_cast<u32>(c), static_cast<u32>(here < 0 ? d : b) };
                            out.triangle(q[0], q[1], q[2]);
                            out.triangle(q[0], q[2], q[3]);
                        }
                    };
                    join(valueAt(x + 1, y, z), madeAt(x, y - 1, z - 1), madeAt(x, y, z - 1), madeAt(x, y, z), madeAt(x, y - 1, z));
                    join(valueAt(x, y + 1, z), madeAt(x - 1, y, z - 1), madeAt(x - 1, y, z), madeAt(x, y, z), madeAt(x, y, z - 1));
                    join(valueAt(x, y, z + 1), madeAt(x - 1, y - 1, z), madeAt(x, y - 1, z), madeAt(x, y, z), madeAt(x - 1, y, z));
                }
            }
        }
    }

    gpu::Mesh Fields::triangles(gpu::Device& device, float time)
    {
        gpu::Field solid;
        solid.repeat = m_field.repeat;
        for (u32 i = 0; i < m_field.count; i++)
        {
            const gpu::FieldShape& s = m_field.shapes[i];
            if (s.kind != gpu::FieldKind::Plane || s.operation != gpu::FieldOperation::Join)
            {
                solid.shapes[solid.count++] = s;
            }
        }
        const auto same = [](const gpu::Field& a, const gpu::Field& b)
        {
            if (a.count != b.count || a.repeat != b.repeat)
            {
                return false;
            }
            for (u32 i = 0; i < a.count; i++)
            {
                const gpu::FieldShape &x = a.shapes[i], &y = b.shapes[i];
                if (x.kind != y.kind || x.operation != y.operation || x.place.x != y.place.x || x.place.y != y.place.y || x.place.z != y.place.z ||
                    x.size.x != y.size.x || x.size.y != y.size.y || x.size.z != y.size.z || x.soft != y.soft || x.turn != y.turn ||
                    x.color.r != y.color.r || x.color.g != y.color.g || x.color.b != y.color.b || x.color.a != y.color.a)
                {
                    return false;
                }
            }
            return true;
        };
        if (solid.count == 0 || (m_made >= 0 && same(solid, m_madeFrom)) || (time - m_made <= 0.045f && m_made >= 0))
        {
            return solid.count ? m_meshes[m_latest] : gpu::Mesh();
        }
        m_made = time;
        m_madeFrom = solid;
        Vec3 low(1e6f, 1e6f, 1e6f), high(-1e6f, -1e6f, -1e6f);
        for (u32 i = 0; i < solid.count; i++)
        {
            const gpu::FieldShape& s = solid.shapes[i];
            if (s.operation != gpu::FieldOperation::Join)
            {
                continue;
            }
            Vec3 reach = Vec3(1, 1, 1) * s.size.x;
            if (s.kind == gpu::FieldKind::Box)
            {
                const float across = squareRoot(s.size.x * s.size.x + s.size.z * s.size.z);
                reach = { across, s.size.y, across };
            }
            else if (s.kind == gpu::FieldKind::Torus)
            {
                reach = { s.size.x + s.size.y, s.size.y, s.size.x + s.size.y };
            }
            else if (s.kind != gpu::FieldKind::Sphere)
            {
                reach.y = s.kind == gpu::FieldKind::Capsule ? s.size.x + s.size.y : s.size.y;
            }
            reach = reach + Vec3(1, 1, 1) * (s.soft * 0.3f + 0.08f);
            low = { fminf(low.x, s.place.x - reach.x), fminf(low.y, s.place.y - reach.y), fminf(low.z, s.place.z - reach.z) };
            high = { fmaxf(high.x, s.place.x + reach.x), fmaxf(high.y, s.place.y + reach.y), fmaxf(high.z, s.place.z + reach.z) };
        }
        MeshData& made = m_data;
        mesh(solid, (low + high) * 0.5f, largest(high - low) * 0.5f, 24, made);
        m_latest = (m_latest + 1) % 4;
        device.destroyMesh(m_meshes[m_latest]);
        m_meshes[m_latest] = made.indices.count() ? device.createMesh(made.vertices.begin(), made.vertices.count(), made.indices.begin(), made.indices.count(), false) : gpu::Mesh();
        return m_meshes[m_latest];
    }
}
