#pragma once

#include "gpu/gpu.h"
#include "gpu/effect_source.h"

#include <math.h>
#include <string.h>
#include <vector>

// What every backend works out alike on the CPU, before it says it in its own API: which draws are whole, clips, effects'
// and particles' values, blurs, how a texture is read, when what is drawn can be read back, and when what is thrown away
// can go. All inline, so that each is compiled into the backend's own code as if it were written there.
namespace nx::gpu
{
    // --- HDR10 ---

    // The most an HDR screen shows, as the screen's values have it (sRGB's curve, 1 for white), from its white and
    // brightest in nits: what light brighter than white rolls off towards, and where the screen is cut off.
    inline float hdrMost(float white, float peak)
    {
        const float times = white > 0 && peak > white ? peak / white : 1.0f;
        return 1.055f * powf(times, 1.0f / 2.4f) - 0.055f;
    }

    // A float screen's row, four halves to a pixel, as RGBA8: white and brighter, white. For capture on an HDR screen.
    inline void halvesToRgba8(const u16* from, u8* to, u32 count)
    {
        for (u32 i = 0; i < count; i++)
        {
            const u32 h = from[i], exponent = (h >> 10) & 31, mantissa = h & 1023;
            const float v = (h & 0x8000) ? 0.0f : exponent == 0 ? mantissa / 16777216.0f : exponent == 31 ? 1.0f : ldexpf(1.0f + mantissa / 1024.0f, static_cast<int>(exponent) - 15);
            to[i] = static_cast<u8>(v >= 1.0f ? 255 : v * 255.0f + 0.5f);
        }
    }

    // --- Draws ---

    // Whether a 2D draw's vertices, count of them from first, are all among those there are.
    inline bool drawFits(const Draw& d, u32 available)
    {
        return d.first <= available && d.count <= available - d.first;
    }

    // Whether a streamed 2D draw's are all among the streamed this frame (see streamPlace), and all in one chunk of them,
    // one this frame has written to.
    inline bool streamedFits(const Draw& d, u32 streamed, u32 chunkSize = kStreamVertices)
    {
        const u32 furthest = streamed == 0 ? 0 : (streamed - 1) / kStreamVertices;
        const u32 within = d.first % kStreamVertices;
        return drawFits(d, streamed) && d.first / kStreamVertices <= furthest && within <= chunkSize && d.count <= chunkSize - within;
    }

    // How many indices a mesh draw draws (count 0: all from first). False if they aren't all in the mesh, or it names more
    // lights than a mesh can have.
    inline bool meshDrawCount(const MeshDraw& d, u32 indexCount, u32& count)
    {
        if (d.first > indexCount || d.lightCount > kMeshLights)
        {
            return false;
        }
        count = d.count == 0 ? indexCount - d.first : d.count;
        return count <= indexCount - d.first;
    }

    // A clip within a target so big, in pixels from its top left: never before its edges or past them, and never less
    // than nothing across. Not enabled: all of it.
    struct ClipRect
    {
        i32 x, y, width, height;
    };

    inline ClipRect clampScissor(const Scissor& s, u32 targetWidth, u32 targetHeight)
    {
        i32 left = 0, top = 0, right = static_cast<i32>(targetWidth), bottom = static_cast<i32>(targetHeight);
        if (s.enabled)
        {
            const i32 r = s.x + (s.width > 0 ? s.width : 0);
            const i32 b = s.y + (s.height > 0 ? s.height : 0);
            left = s.x > 0 ? s.x : 0;
            top = s.y > 0 ? s.y : 0;
            right = r < right ? r : right;
            bottom = b < bottom ? b : bottom;
        }
        return { left, top, right > left ? right - left : 0, bottom > top ? bottom - top : 0 };
    }

    // --- Textures ---

    // How a texture is read past its edges: as it has asked, or as usual for how it is drawn (meshes asked to repeat
    // repeat, the rest stop at the edge).
    inline Wrap wrapOf(Wrap asked, bool repeat)
    {
        return asked != Wrap::Usual ? asked : repeat ? Wrap::Repeat : Wrap::Clamp;
    }

    // Which of the samplers made for reading at a slant reads one so many times (1 to 16): 0 for none, then 2, 4, 8 and
    // 16 times (1 << level).
    inline u32 slantLevel(u32 slant)
    {
        return slant >= 16 ? 4 : slant >= 8 ? 3 : slant >= 4 ? 2 : slant >= 2 ? 1 : 0;
    }

    // --- Effects ---

    // Whether what has been drawn so far can be read back now: by an effect, a blur, bloom, grading, a look, or the start
    // of light brighter than white. Only on the screen (not while a picture is drawn into), within a frame, and not while
    // shadows are drawn or edges are smoothed: smoothing's samples are on the screen only once endSmooth puts them there.
    // The same on every GPU.
    inline bool canReadBack(bool inFrame, bool intoPicture, bool smoothing, bool shadowing)
    {
        return inFrame && !intoPicture && !smoothing && !shadowing;
    }

    // An effect's block (see EffectUniforms): its kEffectValues values (none: all 0), the time, the part of a target so big that
    // it covers (not enabled: all of it), and what it is told of the last view drawn on it (scene, from fillScene). With no
    // view drawn, it sees no depth, and everything is as far as can be.
    inline void fillEffect(shaders::EffectUniforms& u, const float* values, float time, const Scissor& area, u32 width, u32 height,
                           const float (&scene)[12], bool viewDrawn)
    {
        memset(&u, 0, sizeof(u));
        if (values)
        {
            memcpy(u.values, values, sizeof(u.values));
        }
        const float w = static_cast<float>(width), h = static_cast<float>(height);
        u.area[2] = u.area[3] = 1;
        u.info[0] = w;
        u.info[1] = h;
        u.info[2] = time;
        if (area.enabled)
        {
            u.area[0] = static_cast<float>(area.x) / w;
            u.area[1] = static_cast<float>(area.y) / h;
            u.area[2] = static_cast<float>(area.width) / w;
            u.area[3] = static_cast<float>(area.height) / h;
            u.info[0] = static_cast<float>(area.width);
            u.info[1] = static_cast<float>(area.height);
        }
        memcpy(u.scene, scene, sizeof(u.scene));
        memcpy(u.up, scene + 4, sizeof(u.up));
        memcpy(u.sun, scene + 8, sizeof(u.sun));
        if (!viewDrawn)
        {
            u.scene[0] = 0;
            u.up[3] = 1e6f;
        }
    }

    // Pictures for blurs and bloom, each half the size of the one before.
    constexpr u32 kBlurs = 5;

    // How many of them a blur so many pixels across (at 720 high) goes down through, in a target so high: halved until a
    // pixel there is about as wide as the blur.
    inline u32 blurLevels(float pixels, u32 height)
    {
        u32 levels = 1;
        while (levels < kBlurs && static_cast<float>(1u << levels) < pixels * static_cast<float>(height) / 720.0f)
        {
            levels++;
        }
        return levels;
    }

    // --- Particles on the GPU ---

    // What their shaders are told: see Swarm in swarm.hlsl, and kSwarmCommon.
    struct SwarmUniforms
    {
        float viewProjection[16];
        float right[4], up[4], colorStart[4], colorEnd[4], light[4], sizes[4], move[4], more[4], fresh[4];
    };
    static_assert(sizeof(SwarmUniforms) % 16 == 0);

    // The side of the square pictures that hold a swarm of at least `most`: a power of two, 64 to 1024.
    inline u32 swarmSide(u32 most)
    {
        u32 side = 64;
        while (side * side < most && side < 1024)
        {
            side *= 2;
        }
        return side;
    }

    // As the view sees them (its viewProjection, and its right and up, of length 1), how they look, whether that has a
    // picture, how far they move this time, and the swarm's side and where its next new one goes.
    inline void fillSwarm(SwarmUniforms& u, const Mat4& viewProjection, const Vec3& right, const Vec3& up, const SwarmLook& look, bool pictured,
                          float seconds, float time, u32 side, u32 next)
    {
        memset(&u, 0, sizeof(u));
        memcpy(u.viewProjection, viewProjection.m, sizeof(u.viewProjection));
        const auto put3 = [](float (&to)[4], const Vec3& v, float w) { to[0] = v.x; to[1] = v.y; to[2] = v.z; to[3] = w; };
        const auto putColor = [](float (&to)[4], const Color& c) { to[0] = c.r; to[1] = c.g; to[2] = c.b; to[3] = c.a; };
        put3(u.right, right, 0);
        put3(u.up, up, 0);
        putColor(u.colorStart, look.colorStart);
        putColor(u.colorEnd, look.colorEnd);
        putColor(u.light, look.light);
        u.sizes[0] = look.sizeStart;
        u.sizes[1] = look.sizeEnd;
        u.sizes[2] = look.fadeIn;
        u.sizes[3] = pictured ? 1.0f : 0.0f;
        put3(u.move, look.gravity, look.drag);
        u.more[0] = look.turbulence;
        u.more[1] = seconds;
        u.more[2] = time;
        u.more[3] = static_cast<float>(side);
        u.fresh[0] = static_cast<float>(next);
        u.fresh[1] = static_cast<float>(side * side);
    }

    // --- Frames in flight ---

    // What is let go once no frame in flight can be using it, kept with the frame whose fence says when that is. Frames
    // is how many there can be in flight; frame, the slot of the one being drawn or (between frames) of the one to come.
    template <typename T, u32 Frames>
    class RetireQueue
    {
    public:
        // In a frame, kept until that frame is done. Between frames, the frame just ended may still use it, and the slot
        // to come was last given an older frame's fence: so it is kept with the one just ended.
        void add(const T& thing, u32 frame, bool inFrame)
        {
            m_lists[inFrame ? frame : (frame + Frames - 1) % Frames].push_back(thing);
        }

        // Once that slot's fence is done: each let go by letGo, and the list emptied (its room kept).
        template <typename Free>
        void collect(u32 slot, Free&& letGo)
        {
            for (T& thing : m_lists[slot])
            {
                letGo(thing);
            }
            m_lists[slot].clear();
        }

        // Once the GPU is idle: all of them.
        template <typename Free>
        void collectAll(Free&& letGo)
        {
            for (u32 i = 0; i < Frames; i++)
            {
                collect(i, letGo);
            }
        }

    private:
        std::vector<T> m_lists[Frames];
    };
}
