#include "scene/light_probes.h"

#include "base/json_value.h"

#include <math.h>
#include <string.h>
#include <stdio.h>

namespace nx
{
    namespace
    {
        // A colour in four bytes: three that share the fourth, a power of two, as Radiance's RGBE pictures keep light.
        void packColor(const float* c, u8* out)
        {
            const float most = fmaxf(fmaxf(c[0], c[1]), c[2]);
            if (!(most > 1e-6f))
            {
                out[0] = out[1] = out[2] = out[3] = 0;
                return;
            }
            int power = 0;
            const float scale = frexpf(most, &power) * 255.0f / most;
            for (u32 i = 0; i < 3; i++)
            {
                const float v = fmaxf(c[i], 0.0f) * scale;
                out[i] = static_cast<u8>(v > 255 ? 255 : v);
            }
            out[3] = static_cast<u8>(power + 128 < 1 ? 1 : power + 128 > 255 ? 255 : power + 128);
        }

        void unpackColor(const u8* in, float* c)
        {
            const float scale = in[3] ? ldexpf(1.0f, static_cast<int>(in[3]) - 128) / 255.0f : 0.0f;
            for (u32 i = 0; i < 3; i++)
            {
                c[i] = (static_cast<float>(in[i]) + (in[3] ? 0.5f : 0.0f)) * scale;
            }
        }

        int hexDigit(char c)
        {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        }
    }

    bool LightProbes::begin(const Vec3& middle, const Vec3& size, float spacing)
    {
        clear();
        if (!(spacing > 0.01f))
        {
            return false;
        }
        const float sizes[3] = { fmaxf(size.x, 0.0f), fmaxf(size.y, 0.0f), fmaxf(size.z, 0.0f) };
        u64 total = 1;
        for (u32 i = 0; i < 3; i++)
        {
            // From one side to the other, the ends included: at least one.
            const float steps = floorf(sizes[i] / spacing + 0.001f);
            m_across[i] = steps > 4096 ? 4097 : static_cast<u32>(steps) + 1;
            total *= m_across[i];
        }
        if (total > kMost || !m_light.reserve(static_cast<u32>(total) * 18) || !m_buried.reserve(static_cast<u32>(total)))
        {
            m_across[0] = m_across[1] = m_across[2] = 0;
            return false;
        }
        m_spacing = spacing;
        m_count = static_cast<u32>(total);
        m_low = middle - Vec3(static_cast<float>(m_across[0] - 1), static_cast<float>(m_across[1] - 1), static_cast<float>(m_across[2] - 1)) * (spacing * 0.5f);
        m_light.resize(m_count * 18);
        m_buried.resize(m_count);
        memset(m_light.begin(), 0, sizeof(float) * m_count * 18);
        memset(m_buried.begin(), 0, m_count);
        return true;
    }

    void LightProbes::clear()
    {
        m_count = 0;
        m_across[0] = m_across[1] = m_across[2] = 0;
        m_light.resize(0);
        m_buried.resize(0);
    }

    bool LightProbes::copyFrom(const LightProbes& other)
    {
        if (&other == this)
        {
            return true;
        }
        clear();
        if (other.m_count == 0)
        {
            return true;
        }
        if (!m_light.reserve(other.m_count * 18) || !m_buried.reserve(other.m_count))
        {
            return false;
        }
        m_low = other.m_low;
        memcpy(m_across, other.m_across, sizeof(m_across));
        m_spacing = other.m_spacing;
        m_count = other.m_count;
        m_light.resize(m_count * 18);
        m_buried.resize(m_count);
        memcpy(m_light.begin(), other.m_light.begin(), sizeof(float) * m_count * 18);
        memcpy(m_buried.begin(), other.m_buried.begin(), m_count);
        return true;
    }

    Vec3 LightProbes::placeOf(u32 probe) const
    {
        const u32 x = probe % m_across[0], y = probe / m_across[0] % m_across[1], z = probe / (m_across[0] * m_across[1]);
        return m_low + Vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) * m_spacing;
    }

    Vec3 LightProbes::high() const
    {
        return m_low + Vec3(static_cast<float>(m_across[0] ? m_across[0] - 1 : 0), static_cast<float>(m_across[1] ? m_across[1] - 1 : 0),
                            static_cast<float>(m_across[2] ? m_across[2] - 1 : 0)) * m_spacing;
    }

    void LightProbes::setLight(u32 probe, const float (&light)[18])
    {
        memcpy(&m_light[probe * 18], light, sizeof(light));
    }

    bool LightProbes::at(const Vec3& place, gpu::Color (&out)[6]) const
    {
        if (m_count == 0)
        {
            return false;
        }
        // Where it is among them, in steps; up to a step past the edge is the edge's, as the middle of a wall beside them.
        const float at[3] = { (place.x - m_low.x) / m_spacing, (place.y - m_low.y) / m_spacing, (place.z - m_low.z) / m_spacing };
        u32 cell[3];
        float t[3];
        for (u32 i = 0; i < 3; i++)
        {
            const float last = static_cast<float>(m_across[i] - 1);
            if (at[i] < -1.0f || at[i] > last + 1.0f)
            {
                return false;
            }
            const float v = fminf(fmaxf(at[i], 0.0f), last);
            const float whole = fminf(floorf(v), fmaxf(last - 1, 0.0f));
            cell[i] = static_cast<u32>(whole);
            t[i] = m_across[i] > 1 ? v - whole : 0.0f;
        }
        float sum[18] = {};
        float weights = 0;
        for (u32 corner = 0; corner < 8; corner++)
        {
            u32 index[3];
            float w = 1;
            bool inside = true;
            for (u32 i = 0; i < 3; i++)
            {
                const u32 up = (corner >> i) & 1;
                index[i] = cell[i] + up;
                inside = inside && index[i] < m_across[i];
                w *= up ? t[i] : 1 - t[i];
            }
            if (!inside || w <= 0)
            {
                continue;
            }
            const u32 probe = index[0] + m_across[0] * (index[1] + m_across[1] * index[2]);
            if (m_buried[probe])
            {
                continue;
            }
            const float* light = &m_light[probe * 18];
            for (u32 k = 0; k < 18; k++)
            {
                sum[k] += light[k] * w;
            }
            weights += w;
        }
        if (weights < 1e-4f)
        {
            return false;
        }
        for (u32 way = 0; way < 6; way++)
        {
            out[way] = { sum[way * 3] / weights, sum[way * 3 + 1] / weights, sum[way * 3 + 2] / weights, 1 };
        }
        return true;
    }

    void LightProbes::fold(const u8* row, u32 pitch, const Vec3 (&rights)[6], const Vec3 (&ups)[6], const Vec3 (&aheads)[6], float scale, float (&out)[18])
    {
        double sum[18] = {}, weights[6] = {};
        const float half = static_cast<float>(kFace) * 0.5f;
        for (u32 face = 0; face < 6; face++)
        {
            for (u32 py = 0; py < kFace; py++)
            {
                const u8* line = row + py * pitch + face * kFace * 4;
                for (u32 px = 0; px < kFace; px++)
                {
                    const float x = (static_cast<float>(px) + 0.5f) / half - 1, y = 1 - (static_cast<float>(py) + 0.5f) / half;
                    const Vec3 d = aheads[face] + rights[face] * x + ups[face] * y;
                    const float length2 = d.dot(d);
                    const float length = squareRoot(length2);
                    // How much of all round a pixel of a view is: less towards its corners.
                    const float solid = 1 / (length2 * length);
                    const Vec3 way = d * (1 / length);
                    const float c[3] = { line[px * 4] * (scale / 255.0f), line[px * 4 + 1] * (scale / 255.0f), line[px * 4 + 2] * (scale / 255.0f) };
                    const float along[3] = { way.x, way.y, way.z };
                    for (u32 axis = 0; axis < 3; axis++)
                    {
                        const float facing = along[axis];
                        const u32 slot = axis * 2 + (facing >= 0 ? 0 : 1);
                        const float w = fabsf(facing) * solid;
                        for (u32 k = 0; k < 3; k++)
                        {
                            sum[slot * 3 + k] += c[k] * w;
                        }
                        weights[slot] += w;
                    }
                }
            }
        }
        for (u32 slot = 0; slot < 6; slot++)
        {
            for (u32 k = 0; k < 3; k++)
            {
                out[slot * 3 + k] = weights[slot] > 0 ? static_cast<float>(sum[slot * 3 + k] / weights[slot]) : 0.0f;
            }
        }
    }

    std::string LightProbes::text() const
    {
        if (m_count == 0)
        {
            return "";
        }
        char head[256];
        snprintf(head, sizeof(head), "{\"lightProbes\":1,\"low\":[%.4f,%.4f,%.4f],\"across\":[%u,%u,%u],\"spacing\":%.4f,\"light\":\"", m_low.x, m_low.y, m_low.z, m_across[0],
                 m_across[1], m_across[2], m_spacing);
        std::string out = head;
        out.reserve(out.size() + static_cast<size_t>(m_count) * 48 + 8);
        static const char digits[] = "0123456789abcdef";
        // Each probe 48 hex digits, its six colours; or a dot, buried.
        for (u32 p = 0; p < m_count; p++)
        {
            if (m_buried[p])
            {
                out += '.';
                continue;
            }
            for (u32 way = 0; way < 6; way++)
            {
                u8 bytes[4];
                packColor(&m_light[p * 18 + way * 3], bytes);
                for (u8 b : bytes)
                {
                    out += digits[b >> 4];
                    out += digits[b & 15];
                }
            }
        }
        out += "\"}";
        return out;
    }

    bool LightProbes::read(const std::string& text)
    {
        clear();
        JsonValue json;
        std::string error;
        if (!json.parse(text.data(), text.size(), error) || json.find("lightProbes") == nullptr)
        {
            return false;
        }
        const JsonValue* low = json.find("low");
        const JsonValue* across = json.find("across");
        const JsonValue* spacing = json.find("spacing");
        const JsonValue* light = json.find("light");
        if (!low || !across || !spacing || !light || low->count() != 3 || across->count() != 3)
        {
            return false;
        }
        Vec3 size;
        float* sizes[3] = { &size.x, &size.y, &size.z };
        for (u32 i = 0; i < 3; i++)
        {
            const double n = across->at(i)->number();
            if (!(n >= 1 && n <= 4096))
            {
                return false;
            }
            *sizes[i] = static_cast<float>(n - 1) * static_cast<float>(spacing->number());
        }
        const Vec3 from(static_cast<float>(low->at(0)->number()), static_cast<float>(low->at(1)->number()), static_cast<float>(low->at(2)->number()));
        if (!begin(from + size * 0.5f, size, static_cast<float>(spacing->number())))
        {
            return false;
        }
        m_low = from;
        const std::string& s = light->text();
        size_t at = 0;
        for (u32 p = 0; p < m_count; p++)
        {
            if (at < s.size() && s[at] == '.')
            {
                m_buried[p] = 1;
                at++;
                continue;
            }
            if (at + 48 > s.size())
            {
                clear();
                return false;
            }
            for (u32 way = 0; way < 6; way++)
            {
                u8 bytes[4];
                for (u32 b = 0; b < 4; b++)
                {
                    const int hi = hexDigit(s[at++]), lo = hexDigit(s[at++]);
                    if (hi < 0 || lo < 0)
                    {
                        clear();
                        return false;
                    }
                    bytes[b] = static_cast<u8>(hi * 16 + lo);
                }
                unpackColor(bytes, &m_light[p * 18 + way * 3]);
            }
        }
        if (at != s.size())
        {
            clear();
            return false;
        }
        return true;
    }
}
