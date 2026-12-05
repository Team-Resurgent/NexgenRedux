#include "scene/water.h"

#include <math.h>

namespace nx
{
    namespace
    {
        // Four trains of waves, each its own way, length and speed: together they don't look like a pattern.
        struct Train
        {
            float dx, dz, k, speed, height, length;
        };

        void makeTrains(float waveHeight, float waveLength, float waveSpeed, Train (&trains)[4])
        {
            static const float ways[4][3] = { { 1.0f, 0.2f, 1.0f }, { -0.45f, 1.0f, 0.62f }, { 0.75f, -0.8f, 0.41f }, { -0.9f, -0.35f, 0.27f } };
            for (u32 n = 0; n < 4; n++)
            {
                const float len = squareRoot(ways[n][0] * ways[n][0] + ways[n][1] * ways[n][1]);
                const float length = waveLength * (1.6f - ways[n][2]);
                trains[n].dx = ways[n][0] / len;
                trains[n].dz = ways[n][1] / len;
                trains[n].k = 6.2832f / length;
                trains[n].speed = squareRoot(9.8f / trains[n].k) * waveSpeed;   // as fast as waves that long go
                trains[n].height = waveHeight * ways[n][2] * 0.5f;
                trains[n].length = length;
            }
        }

        // n complex numbers (real, imaginary), each stride pairs apart, put through an inverse FFT in place:
        // out[m] = the sum of in[j] e^(2 pi i j m / n). n a power of two.
        void inverseFft(float* data, u32 n, u32 stride)
        {
            for (u32 i = 1, j = 0; i < n; i++)
            {
                u32 bit = n >> 1;
                for (; j & bit; bit >>= 1)
                {
                    j ^= bit;
                }
                j |= bit;
                if (i < j)
                {
                    float* a = data + i * stride * 2;
                    float* b = data + j * stride * 2;
                    const float re = a[0], im = a[1];
                    a[0] = b[0];
                    a[1] = b[1];
                    b[0] = re;
                    b[1] = im;
                }
            }
            for (u32 size = 2; size <= n; size <<= 1)
            {
                const float angle = 6.2831853f / static_cast<float>(size);
                const float stepRe = cosf(angle), stepIm = sinf(angle);
                for (u32 start = 0; start < n; start += size)
                {
                    float wRe = 1, wIm = 0;
                    for (u32 k = 0; k < size / 2; k++)
                    {
                        float* a = data + (start + k) * stride * 2;
                        float* b = data + (start + k + size / 2) * stride * 2;
                        const float tRe = b[0] * wRe - b[1] * wIm, tIm = b[0] * wIm + b[1] * wRe;
                        b[0] = a[0] - tRe;
                        b[1] = a[1] - tIm;
                        a[0] += tRe;
                        a[1] += tIm;
                        const float nextRe = wRe * stepRe - wIm * stepIm;
                        wIm = wRe * stepIm + wIm * stepRe;
                        wRe = nextRe;
                    }
                }
            }
        }

        void inverseFft2(float* data, u32 n)
        {
            for (u32 row = 0; row < n; row++)
            {
                inverseFft(data + row * n * 2, n, 1);
            }
            for (u32 column = 0; column < n; column++)
            {
                inverseFft(data + column * 2, n, n);
            }
        }

        // What the sea keeps for each point of its tile.
        enum : u32
        {
            kHeight, kAcross, kAlong, kSlopeX, kSlopeZ, kFoam, kSea
        };
    }

    void Water::forgetMesh(gpu::Device* device)
    {
        if (device)
        {
            device->destroyMesh(m_mesh);
        }
        m_mesh = {};
    }

    void Water::setOcean(float wind, float direction, float choppy)
    {
        wind = wind < 0 ? 0 : wind;
        choppy = choppy < 0 ? 0 : choppy;
        const Sea& was = m_seas[m_now];
        if (wind == was.wind && direction == was.way && choppy == was.chop)
        {
            return;
        }
        // The sea there was stays, fading out, while the new one comes in; to calm water or from it, at once.
        const bool fade = was.wind > 0 && was.n && wind > 0;
        m_now ^= fade ? 1 : 0;
        m_fade = fade ? 0.0f : 1.0f;
        m_changed = -1;
        Sea& s = m_seas[m_now];
        s.wind = wind;
        s.way = direction;
        s.chop = choppy;
        s.spectrum.clear();
        s.time = -1;
    }

    void Water::oceanAt(float time)
    {
        constexpr float kFade = 1.0f;   // seconds
        seaOf(m_seas[m_now], time);
        if (m_fade < 1)
        {
            m_changed = m_changed < 0 || time < m_changed ? time : m_changed;
            m_fade = clampFloat((time - m_changed) / kFade, 0, 1);
            if (m_fade < 1)
            {
                seaOf(m_seas[m_now ^ 1], time);
            }
        }
    }

    void Water::seaOf(Sea& s, float time)
    {
#if defined(NX_GPU_D3D8)
        constexpr u32 n = 32;   // the original Xbox's processor
#else
        constexpr u32 n = 64;
#endif
        constexpr u32 cells = n * n;
        if (s.spectrum.count() == 0)
        {
            if (!s.spectrum.reserve(cells * 4) || !s.turns.reserve(cells * 2) || !s.sea.reserve(cells * kSea * 2) || !m_work.reserve(cells * 6))
            {
                return;
            }
            s.spectrum.resize(cells * 4);
            s.turns.resize(cells * 2);
            s.sea.resize(cells * kSea * 2);
            m_work.resize(cells * 6);
            s.n = n;
            // Phillips' spectrum: the longest waves a wind this strong makes are its speed squared over g long; the
            // large tile holds the longest of them a few times, so it doesn't show as it repeats. The small tile has
            // the waves too short for the large one's points.
            const float g = 9.81f, longest = s.wind * s.wind / g;
            s.tile[0] = clampFloat(longest * 6.2832f * 1.8f, 24, 600);
            s.tile[1] = s.tile[0] / 6.73f;
            const float split = 3.14159f * static_cast<float>(n) / s.tile[0] * 0.5f;
            const float wx = sinf(s.way * 0.0174533f), wz = cosf(s.way * 0.0174533f);
            u32 seed = 0x2545F491u;
            const auto random = [&seed]() {
                seed = seed * 1664525u + 1013904223u;
                return (static_cast<float>(seed >> 8) + 0.5f) / 16777216.0f;
            };
            for (u32 c = 0; c < 2; c++)
            {
                for (u32 i = 0; i < cells; i++)
                {
                    const int column = static_cast<int>(i % n), row = static_cast<int>(i / n);
                    const float kx = 6.2832f * static_cast<float>(column < static_cast<int>(n / 2) ? column : column - static_cast<int>(n)) / s.tile[c];
                    const float kz = 6.2832f * static_cast<float>(row < static_cast<int>(n / 2) ? row : row - static_cast<int>(n)) / s.tile[c];
                    const float k = squareRoot(kx * kx + kz * kz);
                    // Two numbers from a bell curve (Box and Muller), whatever the wave, so the sea is always the same one.
                    const float r = squareRoot(-2 * logf(random())), a = 6.2832f * random();
                    float power = 0;
                    if (k > 1e-6f && (c == 0 ? k < split : k >= split))
                    {
                        const float along = (kx * wx + kz * wz) / k;
                        power = expf(-1 / (k * longest * k * longest)) / (k * k * k * k) * along * along;
                        power *= along < 0 ? 0.07f : 1.0f;                                  // few run against the wind
                        power *= expf(-k * k * 0.0004f);                                   // and the smallest go
                        // A wave's power is by its length; the tiles' sizes count its share of each.
                        power *= (6.2832f / s.tile[c]) * (6.2832f / s.tile[c]);
                    }
                    const float amount = squareRoot(power * 0.5f);
                    s.spectrum[(c * cells + i) * 2] = r * cosf(a) * amount;
                    s.spectrum[(c * cells + i) * 2 + 1] = r * sinf(a) * amount;
                    s.turns[c * cells + i] = squareRoot(g * k);
                }
            }
            // As high as a sea that wind has made over open water: the highest third of its waves about 0.22 times
            // its speed squared over g, from trough to crest.
            s.time = -1;
            seaOf(s, 0);
            float sum = 0;
            for (u32 c = 0; c < 2; c++)
            {
                for (u32 i = 0; i < cells; i++)
                {
                    const float h = s.sea[(c * cells + i) * kSea + kHeight];
                    sum += h * h;
                }
            }
            const float rms = squareRoot(sum / static_cast<float>(cells));
            const float scale = rms > 0 ? 0.22f * longest / (4 * rms) : 0;
            for (u32 i = 0; i < cells * 4; i++)
            {
                s.spectrum[i] *= scale;
            }
            for (u32 i = 0; i < cells * 2; i++)
            {
                s.sea[i * kSea + kFoam] = 0;
            }
            s.time = -1;
        }
        if (time == s.time || s.n == 0)
        {
            return;
        }
        const float fade = s.time < 0 ? 0 : expf(-clampFloat(time - s.time, 0, 0.5f) * 0.7f);
        for (u32 tile = 0; tile < 2; tile++)
        {
            // Each wave at this time, and from it what moves the surface: up, across and along, and its slopes. Each
            // is real once back from the FFT, so two go in one: the first as the real part, the second as the imaginary.
            const float* spectrum = &s.spectrum[tile * cells * 2];
            const float* turns = &s.turns[tile * cells];
            float* sea = &s.sea[tile * cells * kSea];
            float* a = m_work.begin();
            float* b = a + cells * 2;
            float* c = b + cells * 2;
            for (u32 i = 0; i < cells; i++)
            {
                const u32 column = i % n, row = i / n;
                const u32 opposite = ((n - row) % n) * n + (n - column) % n;
                const float turn = turns[i] * time, cs = cosf(turn), sn = sinf(turn);
                const float h0Re = spectrum[i * 2], h0Im = spectrum[i * 2 + 1];
                const float mRe = spectrum[opposite * 2], mIm = -spectrum[opposite * 2 + 1];   // its opposite's, conjugated
                const float hRe = h0Re * cs - h0Im * sn + mRe * cs + mIm * sn;
                const float hIm = h0Re * sn + h0Im * cs - mRe * sn + mIm * cs;
                const int ci = static_cast<int>(column), ri = static_cast<int>(row);
                const float kx = 6.2832f * static_cast<float>(ci < static_cast<int>(n / 2) ? ci : ci - static_cast<int>(n)) / s.tile[tile];
                const float kz = 6.2832f * static_cast<float>(ri < static_cast<int>(n / 2) ? ri : ri - static_cast<int>(n)) / s.tile[tile];
                const float k = squareRoot(kx * kx + kz * kz), ux = k > 0 ? kx / k : 0, uz = k > 0 ? kz / k : 0;
                // Across: -i kx/k h. Along: -i kz/k h. Slopes: i kx h and i kz h.
                const float acrossRe = ux * hIm, acrossIm = -ux * hRe;
                const float alongRe = uz * hIm, alongIm = -uz * hRe;
                const float slopeXRe = -kx * hIm, slopeXIm = kx * hRe;
                const float slopeZRe = -kz * hIm, slopeZIm = kz * hRe;
                a[i * 2] = hRe - acrossIm;
                a[i * 2 + 1] = hIm + acrossRe;
                b[i * 2] = alongRe - slopeXIm;
                b[i * 2 + 1] = alongIm + slopeXRe;
                c[i * 2] = slopeZRe;
                c[i * 2 + 1] = slopeZIm;
            }
            inverseFft2(a, n);
            inverseFft2(b, n);
            inverseFft2(c, n);
            for (u32 i = 0; i < cells; i++)
            {
                float* point = &sea[i * kSea];
                point[kHeight] = a[i * 2];
                point[kAcross] = a[i * 2 + 1] * s.chop;
                point[kAlong] = b[i * 2] * s.chop;
                point[kSlopeX] = b[i * 2 + 1];
                point[kSlopeZ] = c[i * 2];
            }
            // Foam where the surface folds over itself (where its Jacobian falls): it stays a while and fades.
            const float cell = s.tile[tile] / static_cast<float>(n);
            for (u32 i = 0; i < cells; i++)
            {
                const u32 column = i % n, row = i / n;
                const float* right = &sea[(row * n + (column + 1) % n) * kSea];
                const float* left = &sea[(row * n + (column + n - 1) % n) * kSea];
                const float* up = &sea[(((row + 1) % n) * n + column) * kSea];
                const float* down = &sea[(((row + n - 1) % n) * n + column) * kSea];
                const float dxx = (right[kAcross] - left[kAcross]) / (2 * cell), dzz = (up[kAlong] - down[kAlong]) / (2 * cell);
                const float dxz = (up[kAcross] - down[kAcross]) / (2 * cell), dzx = (right[kAlong] - left[kAlong]) / (2 * cell);
                const float jacobian = (1 + dxx) * (1 + dzz) - dxz * dzx;
                const float fresh = clampFloat((0.9f - jacobian) * 2.5f, 0, 1);
                float& foam = sea[i * kSea + kFoam];
                foam = fmaxf(fresh, foam * fade);
            }
        }
        s.time = time;
    }

    void Water::seaIn(const Sea& s, float x, float z, float* out, float apart) const
    {
        const u32 n = s.n;
        // Waves too short for squares this far apart to show go (each sea by its own sizes, so a gale fading out
        // keeps its long waves while a breeze comes in).
        const float large = clampFloat(2 - apart / (s.tile[0] / static_cast<float>(n) * 2), 0, 1);
        const float small = clampFloat(2 - apart / (s.tile[1] / static_cast<float>(n) * 2), 0, 1);
        for (u32 k = 0; k < kSea; k++)
        {
            out[k] = 0;
        }
        for (u32 tile = 0; tile < 2; tile++)
        {
            const float share = tile ? small : large;
            if (share <= 0)
            {
                continue;
            }
            const float* sea = &s.sea[tile * n * n * kSea];
            const float u = x / s.tile[tile] * static_cast<float>(n), w = z / s.tile[tile] * static_cast<float>(n);
            const float fu = floorf(u), fw = floorf(w), tu = u - fu, tw = w - fw;
            const u32 c0 = static_cast<u32>(static_cast<int>(fu) & static_cast<int>(n - 1)), r0 = static_cast<u32>(static_cast<int>(fw) & static_cast<int>(n - 1));
            const u32 c1 = (c0 + 1) & (n - 1), r1 = (r0 + 1) & (n - 1);
            const float* s00 = &sea[(r0 * n + c0) * kSea];
            const float* s01 = &sea[(r0 * n + c1) * kSea];
            const float* s10 = &sea[(r1 * n + c0) * kSea];
            const float* s11 = &sea[(r1 * n + c1) * kSea];
            for (u32 k = 0; k < kSea; k++)
            {
                const float top = s00[k] + (s01[k] - s00[k]) * tu, bottom = s10[k] + (s11[k] - s10[k]) * tu;
                out[k] += (top + (bottom - top) * tw) * share;
            }
        }
        out[kFoam] = clampFloat(out[kFoam], 0, 1);
    }

    void Water::seaAt(float x, float z, float* out, float apart) const
    {
        seaIn(m_seas[m_now], x, z, out, apart);
        const Sea& was = m_seas[m_now ^ 1];
        if (m_fade < 1 && was.n)
        {
            float before[kSea];
            seaIn(was, x, z, before, apart);
            const float f = m_fade * m_fade * (3 - 2 * m_fade);
            for (u32 k = 0; k < kSea; k++)
            {
                out[k] = before[k] + (out[k] - before[k]) * f;
            }
        }
    }

    void Water::trains(float time, float x, float z, float& y, float& slopeX, float& slopeZ) const
    {
        Train t[4];
        makeTrains(m_waveHeight, m_waveLength, m_waveSpeed, t);
        y = slopeX = slopeZ = 0;
        for (const Train& w : t)
        {
            const float p = w.k * (w.dx * x + w.dz * z) - w.speed * w.k * time;
            const float a = w.height;
            y += a * sinf(p);
            slopeX += w.dx * w.k * a * cosf(p);
            slopeZ += w.dz * w.k * a * cosf(p);
        }
    }

    float Water::heightAt(float x, float z, Vec3* normal) const
    {
        if (!m_on)
        {
            return -1e6f;
        }
        float y = 0, sx = 0, sz = 0;
        if (ocean() && m_seas[m_now].n)
        {
            // The point pushed here: found by going back by what pushes it, twice.
            float sea[kSea], px = x, pz = z;
            for (u32 i = 0; i < 2; i++)
            {
                seaAt(px, pz, sea);
                px = x - sea[kAcross];
                pz = z - sea[kAlong];
            }
            seaAt(px, pz, sea);
            y = sea[kHeight];
            sx = sea[kSlopeX];
            sz = sea[kSlopeZ];
        }
        else
        {
            trains(m_time, x, z, y, sx, sz);
        }
        // Smaller far off, as they are drawn.
        const float calm = clampFloat(1 - (fabsf(x - m_eyeX) + fabsf(z - m_eyeZ)) / (m_reach * 0.4f), 0, 1);
        if (normal)
        {
            *normal = Vec3(-sx * calm, 1, -sz * calm).normalized();
        }
        return m_level + y * calm;
    }

    bool Water::prepare(gpu::Device& device, const gpu::View& view, float reach, float time, const gpu::Color& sky, u32 landChanges,
                        GroundAt groundAt, const void* user, gpu::MeshDraw& draw)
    {
        // Finer for the ocean, whose waves are many and small near the camera.
        constexpr u32 kMost = 128;
#if defined(NX_GPU_D3D8)
        const u32 squares = 64;
#else
        const u32 squares = ocean() ? kMost : 64;
#endif
        m_time = time;
        m_reach = reach;
        MeshData& d = m_data;
        if (m_squares != squares)
        {
            forgetMesh(&device);
            d.clear();
            d.plane(1, 1, squares, { 1, 1, 1, 1 });
            m_squares = squares;
            m_depth.clear();
        }
        Train trains[4];
        makeTrains(m_waveHeight, m_waveLength, m_waveSpeed, trains);
        float most = 0;
        for (const Train& t : trains)
        {
            most += t.height;
        }
        if (ocean())
        {
            oceanAt(time);
        }
        // Where each column and row is, and how far apart: evenly near the camera, where waves are seen; then further
        // and further apart, out to the horizon.
        const u32 side = squares + 1;
        const float near = fminf(40.0f, reach * 0.3f), inner = 0.6f, step = 2.0f / static_cast<float>(squares);
        float at[kMost + 1], apartAt[kMost + 1];
        for (u32 n = 0; n < side; n++)
        {
            const float u = static_cast<float>(n) / static_cast<float>(squares) * 2 - 1, a = fabsf(u);
            const float f = a <= inner ? a / inner * near : near + ((a - inner) / (1 - inner)) * ((a - inner) / (1 - inner)) * (reach - near);
            at[n] = u < 0 ? -f : f;
            apartAt[n] = a <= inner ? near / inner * step : 2 * (a - inner) / ((1 - inner) * (1 - inner)) * (reach - near) * step + near / inner * step;
        }
        // The squares follow the camera a whole square at a time near it, so their points stay on the same places in
        // the world and the waves under them don't jump as it moves.
        const float grid = near / inner * step;
        const float ox = floorf(view.eye.x / grid) * grid, oz = floorf(view.eye.z / grid) * grid;
        m_eyeX = ox;
        m_eyeZ = oz;
        // A wave's phase is part across and part along: their sines and cosines are worked out once a column and once a
        // row, and only put together for each point.
        // Kept by each Space's water, so two Spaces don't share them and they go with it.
        if (!m_waves.reserve(4 * 4 * side))
        {
            return false;
        }
        m_waves.resize(4 * 4 * side);
        float* table = m_waves.begin();
        const auto acrossSin = [&](u32 n, u32 c) -> float& { return table[(n * 4 + 0) * side + c]; };
        const auto acrossCos = [&](u32 n, u32 c) -> float& { return table[(n * 4 + 1) * side + c]; };
        const auto alongSin = [&](u32 n, u32 c) -> float& { return table[(n * 4 + 2) * side + c]; };
        const auto alongCos = [&](u32 n, u32 c) -> float& { return table[(n * 4 + 3) * side + c]; };
        if (!ocean())
        {
            for (u32 n = 0; n < 4; n++)
            {
                const Train& t = trains[n];
                for (u32 c = 0; c < side; c++)
                {
                    const float p = t.k * t.dx * (ox + at[c]), q = t.k * t.dz * (oz + at[c]) - t.speed * t.k * time;
                    acrossSin(n, c) = sinf(p);
                    acrossCos(n, c) = cosf(p);
                    alongSin(n, c) = sinf(q);
                    alongCos(n, c) = cosf(q);
                }
            }
        }
        // How deep it is at each point, kept until the squares move on a square or the land changes.
        const u32 count = d.vertices.count();
        if (m_depth.count() != count || ox != m_depthX || oz != m_depthZ || reach != m_depthReach || landChanges != m_depthChanges || m_level != m_depthLevel)
        {
            if (!m_depth.reserve(count))
            {
                return false;
            }
            m_depth.resize(count);
            for (u32 i = 0; i < count; i++)
            {
                const float ground = groundAt(user, ox + at[i % side], oz + at[i / side]);
                m_depth[i] = ground < -9e5f ? 100.0f : m_level - ground;
            }
            m_depthX = ox;
            m_depthZ = oz;
            m_depthReach = reach;
            m_depthChanges = landChanges;
            m_depthLevel = m_level;
        }
        const Sea& sea = m_seas[m_now];
        const float shoalLength = ocean() ? sea.tile[0] * 0.06f : m_waveLength * 0.25f;
        for (u32 i = 0; i < count; i++)
        {
            gpu::MeshVertex& v = d.vertices[i];
            const u32 cx = i % side, cz = i / side;
            const float fx = at[cx], fz = at[cz];
            // How far apart the squares are here: a wave shorter than two of them can't be drawn, and goes.
            const float apart = fmaxf(apartAt[cx], apartAt[cz]);
            const float wx = ox + fx, wz = oz + fz;
            // Smaller far off, where they would only shimmer.
            const float calm = clampFloat(1 - (fabsf(fx) + fabsf(fz)) / (reach * 0.4f), 0, 1);
            // Shallow water has smaller waves; on land, none.
            const float depth = m_depth[i];
            const float shoal = clampFloat(depth / shoalLength, 0, 1);
            float px = 0, pz = 0, py = 0, nx = 0, nz = 0, crest = 0;
            if (ocean())
            {
                if (sea.n)
                {
                    // Far waves go too, as they would only shimmer.
                    const float amount = calm * (0.35f + 0.65f * shoal);
                    float s[kSea];
                    seaAt(wx, wz, s, apart);
                    px = s[kAcross] * amount;
                    pz = s[kAlong] * amount;
                    py = s[kHeight] * amount;
                    nx = -s[kSlopeX] * amount;
                    nz = -s[kSlopeZ] * amount;
                    crest = clampFloat(s[kFoam], 0, 1) * amount;
                }
            }
            else
            {
                for (u32 t = 0; t < 4; t++)
                {
                    const Train& w = trains[t];
                    const float drawn = clampFloat(2 - apart * 2 / w.length, 0, 1);
                    const float a = w.height * calm * drawn * (0.35f + 0.65f * shoal);
                    if (a <= 0)
                    {
                        continue;
                    }
                    // sin(p + q) and cos(p + q).
                    const float sn = acrossSin(t, cx) * alongCos(t, cz) + acrossCos(t, cx) * alongSin(t, cz);
                    const float c = acrossCos(t, cx) * alongCos(t, cz) - acrossSin(t, cx) * alongSin(t, cz);
                    // Gerstner: the surface also moves along, which sharpens the crests as choppy grows.
                    const float q = m_waveChop / (w.k * fmaxf(w.height, 0.0001f) * 4);
                    px += q * a * w.dx * c;
                    pz += q * a * w.dz * c;
                    py += a * sn;
                    nx -= w.dx * w.k * a * c;
                    nz -= w.dz * w.k * a * c;
                }
                // Near the highest the waves together can be.
                crest = most > 0 ? clampFloat((py / most - 0.5f) / 0.3f, 0, 1) : 0;
            }
            v.x = wx + px;
            v.z = wz + pz;
            v.y = m_level + py;
            Vec3 normal = Vec3(nx, 1, nz).normalized();
            // From the camera: steeply, the water's own colour; along it, the sky's.
            Vec3 toEye = view.eye - Vec3(v.x, v.y, v.z);
            const float far = squareRoot(toEye.dot(toEye));
            toEye = far > 0 ? toEye * (1 / far) : Vec3(0, 1, 0);
            const float facing = clampFloat(toEye.dot(normal), 0, 1);
            float sheen = powf(1 - facing, 4) * 0.85f;
            float deep = clampFloat(depth / 6, 0, 1);
            float foam = 0;
            if (m_foamShore > 0 && depth < 1.4f && depth > -0.5f)
            {
                // A line along the shore, coming and going.
                const float wash = 0.5f + 0.5f * sinf(time * 1.7f - depth * 5 + (wx + wz) * 0.15f);
                foam = clampFloat((1.4f - depth) / 1.4f, 0, 1) * (0.55f + 0.45f * wash) * m_foamShore;
            }
            if (m_foamCrests > 0 && (m_waveHeight > 0 || ocean()))
            {
                foam = fminf(1.0f, fmaxf(foam, crest * m_foamCrests));
            }
            if (m_cartoon)
            {
                // One hard line of foam, and flat light.
                foam = foam > 0.45f ? 1.0f : 0.0f;
                sheen = sheen > 0.35f ? 0.4f : 0.0f;
                normal = Vec3(0, 1, 0);
            }
            const gpu::Color& a = m_shallow;
            const gpu::Color& b = m_deep;
            float r = a.r + (b.r - a.r) * deep, g = a.g + (b.g - a.g) * deep, bl = a.b + (b.b - a.b) * deep, al = a.a + (b.a - a.a) * deep;
            r += (sky.r - r) * sheen;
            g += (sky.g - g) * sheen;
            bl += (sky.b - bl) * sheen;
            al = al + (1 - al) * sheen * 0.6f;
            r += (0.95f - r) * foam;
            g += (0.97f - g) * foam;
            bl += (1.0f - bl) * foam;
            al += (1 - al) * foam;
            const auto byte = [](float x) { return static_cast<u8>(clampFloat(x, 0, 1) * 255 + 0.5f); };
            v.r = byte(r);
            v.g = byte(g);
            v.b = byte(bl);
            v.a = byte(al);
            v.nx = normal.x;
            v.ny = normal.y;
            v.nz = normal.z;
        }
        if (m_mesh)
        {
            device.updateMesh(m_mesh, d.vertices.begin(), d.vertices.count());
        }
        else
        {
            m_mesh = device.createMesh(d.vertices.begin(), d.vertices.count(), d.indices.begin(), d.indices.count(), true);
        }
        draw.mesh = m_mesh;
        draw.color = { 1, 1, 1, 1 };
        bool clear = false;
        for (u32 i = 0; i < d.vertices.count() && !clear; i++)
        {
            clear = d.vertices[i].a < 255;
        }
        draw.blend = clear ? gpu::Blend::Alpha : gpu::Blend::None;
        draw.depthWrite = !clear;
        draw.shine = m_cartoon ? 0.2f : 0.8f;
        draw.cull = gpu::Cull::None;
        return true;
    }
}
