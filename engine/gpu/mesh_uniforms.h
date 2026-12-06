#pragma once

#include "gpu/gpu.h"

#include <math.h>
#include <string.h>

// The layout of the uniform blocks in mesh.hlsl and in the OpenGL shaders. Only vectors of four and
// matrices, so that both languages lay them out the same.
namespace nx::gpu
{
    struct ViewUniforms
    {
        Mat4 viewProjection, shadowMatrix;
        float eye[4], sunDirection[4], sunColor[4], ambientSky[4], ambientGround[4], fogColor[4], fogRange[4];
        float cameraRight[4], cameraUp[4], cameraForward[4], skyTop[4], skyHorizon[4];
        float lightPlace[kLights][4], lightColor[kLights][4];   // color w: a spotlight's inner cosine
        float lightAim[kLights][4];  // a spotlight's way, and its outer cosine; -2, all round
        float skyInfo[4];  // a sky picture, its mips, the sky's colours drawn
        Mat4 shadowNear, spotShadow;
        float shadowMore[4];  // a map nearer the camera; the light whose shadow is the third layer, -1 none; the light
                              // all round whose six faces are in the fourth and fifth, -1 none
        Mat4 pointShadow[6];
        float rayInfo[4];   // traced by rays; with reflections; rays to each light; as far as rays go
        float rayMore[4];   // how wide the sun is (its radius at a distance of 1); a light's radius; how far occlusion reaches
        float haze[4];      // how thick, a metre, at its height and below (0: none); that height; how fast it thins above;
                            // how much goes on ahead
        float hazeColor[4]; // its colour; steps
        float hazeMore[4];  // how far it is marched over the sky; 1 when skin is marked in alpha to scatter
        float lightSide[kLights][4];  // a panel's: half its width along its side, and half its height; 0, not a panel
        float clusters[4];  // 1 when each pixel is lit by the lights of its part of the view; its near; its scale; how many
        float lightTile[kLights][4];  // the first tile of its shadows, -1 none; 1 a spotlight's, 6 all round
        Mat4 tileShadow[kShadowTiles];
    };

    struct ObjectUniforms
    {
        Mat4 world;
        float tint[4], surface[4];
        i32 lights[kMeshLights];
        float wind[4];   // bend along x and z, cutout
        float volume[4]; // offset, and scale; 0 for none
        float material[4];  // metal, rough, normal strength, physical
        float emissive[4];  // its own light; occlusion strength
        float maps[4];      // a normal map, metal and roughness, emissive, occlusion: 1 for each it has
        float tessellation[4];  // most pieces an edge, metres at which it is most, and at which none; depth
        float tessMore[4];      // how much it is rounded; 1 with a height map
        float materialMore[4];  // an eye's iris: its middle in its picture, how wide, how deep; skin's: 1 if its metal and
                                // roughness map's red says where it is hair, then how deep its three areas of wrinkles
        float probeLight[6][4]; // light probes: the light from all round, +x, -x, +y, -y, +z, -z; [0][3] 1 if there are
        float probeBox[2][4];   // light probes in the volume, for each pixel: their low corner, and 1 / their spacing; how
                                // many each way, and the brightest; [1][3] 0 for none
        float reflectBox[3][4]; // a reflection box it is in: its low corner, and its picture's mips; its high corner, and 1
                                // if there is one; where the picture was seen from
    };

    struct FieldUniforms
    {
        float place[kFieldShapes][4], size[kFieldShapes][4], color[kFieldShapes][4], more[kFieldShapes][4];
        float info[4], info2[4];
    };

    inline void put(float (&out)[4], const Vec3& v, float w)
    {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
        out[3] = w;
    }

    inline void put(float (&out)[4], const Color& c, float w)
    {
        out[0] = c.r;
        out[1] = c.g;
        out[2] = c.b;
        out[3] = w;
    }

    // Where a place falls in the shadow map: from clip space to 0 to 1. Rows go down in D3D and up in
    // OpenGL, whose depth also starts at -1 until the shader's end.
    inline void fillView(ViewUniforms& u, const View& v, bool rowsGoUp)
    {
        memset(static_cast<void*>(&u), 0, sizeof(u));
        u.viewProjection = v.projection * v.view;
        Mat4 half;
        half.m[0] = 0.5f;
        half.m[5] = rowsGoUp ? 0.5f : -0.5f;
        half.m[12] = half.m[13] = 0.5f;
        u.shadowMatrix = half * v.shadows;
        put(u.eye, v.eye, v.time);
        put(u.sunDirection, v.sunDirection, v.shadowStrength);
        put(u.sunColor, v.sunColor, 1);
        put(u.ambientSky, v.ambientSky, 1);
        put(u.ambientGround, v.ambientGround, 1);
        put(u.fogColor, v.fogColor, 1);
        u.fogRange[0] = v.fogStart;
        u.fogRange[1] = v.fogEnd > v.fogStart ? 1 / (v.fogEnd - v.fogStart) : 0;
        put(u.cameraRight, v.right, 0);
        put(u.cameraUp, v.up, 0);
        put(u.cameraForward, v.forward, 0);
        put(u.skyTop, v.skyTop, 1);
        put(u.skyHorizon, v.skyHorizon, 1);
        for (u32 i = 0; i < v.lightCount && i < kLights; i++)
        {
            put(u.lightPlace[i], v.lights[i].place, v.lights[i].range > 0 ? 1 / v.lights[i].range : 1);
            put(u.lightColor[i], v.lights[i].color, v.lights[i].inner);
            put(u.lightAim[i], v.lights[i].aim, v.lights[i].outer);
            if (v.lights[i].width > 0 && v.lights[i].height > 0)
            {
                put(u.lightSide[i], v.lights[i].side * (v.lights[i].width * 0.5f), v.lights[i].height * 0.5f);
            }
        }
        u.shadowNear = half * v.shadowsNear;
        u.spotShadow = half * v.spotShadows;
        u.shadowMore[0] = v.cascaded ? 1.0f : 0.0f;
        u.shadowMore[1] = static_cast<float>(v.spotShadowLight);
        u.shadowMore[2] = static_cast<float>(v.pointShadowLight);
        for (u32 f = 0; f < 6; f++)
        {
            u.pointShadow[f] = half * v.pointShadows[f];
        }
        u.skyInfo[0] = v.skyPicture ? 1.0f : 0.0f;
        u.skyInfo[2] = v.skyDrawn ? 1.0f : 0.0f;
        u.rayInfo[0] = v.rays ? 1.0f : 0.0f;
        u.rayInfo[1] = v.rays && v.rayReflections ? 1.0f : 0.0f;
        u.rayInfo[2] = static_cast<float>(v.raySamples);
        u.rayInfo[3] = v.rayReach;
        u.rayMore[0] = tanf(v.raySunSize * 0.5f * 3.14159265f / 180);
        u.rayMore[1] = v.rayLightSize * 0.5f;
        u.rayMore[2] = v.rayOcclusion;
        if (v.haze > 0)
        {
            u.haze[0] = v.haze;
            u.haze[1] = v.hazeHeight;
            u.haze[2] = v.hazeThinning;
            u.haze[3] = v.hazeAhead < 0 ? 0 : v.hazeAhead > 0.95f ? 0.95f : v.hazeAhead;
            put(u.hazeColor, v.hazeColor, static_cast<float>(v.hazeSteps < 4 ? 4 : v.hazeSteps > 64 ? 64 : v.hazeSteps));
            u.hazeMore[0] = v.hazeReach;
        }
        u.hazeMore[1] = v.skinMarked ? 1.0f : 0.0f;
        u.clusters[0] = v.clusters ? 1.0f : 0.0f;
        u.clusters[1] = v.clusterNear;
        u.clusters[2] = v.clusterScale;
        u.clusters[3] = static_cast<float>(v.lightCount);
        for (u32 i = 0; i < kLights; i++)
        {
            u.lightTile[i][0] = i < v.lightCount ? static_cast<float>(v.lights[i].tile) : -1.0f;
            u.lightTile[i][1] = i < v.lightCount && v.lights[i].outer < -1.5f ? 6.0f : 1.0f;
        }
        for (u32 t = 0; t < kShadowTiles; t++)
        {
            u.tileShadow[t] = half * v.tileShadows[t];
        }
    }

    // What effects are told of a view (see EffectUniforms): the projection's scales across and up, and what turns depth
    // into distance; which way is up as the camera sees it, and how far it sees; where the sun is, 0 to 1 across the
    // view, and 1 if it is in front of the camera.
    inline void fillScene(const View& view, float (&out)[12])
    {
        const Mat4& p = view.projection;
        out[0] = p.m[0];
        out[1] = p.m[5];
        out[2] = p.m[10];
        out[3] = p.m[14];
        // Up and the sun, as the camera sees them: right, up and away.
        const Vec3 up = view.view.transformDirection({ 0, 1, 0 });
        out[4] = up.x;
        out[5] = up.y;
        out[6] = -up.z;
        out[7] = p.m[10] + 1 != 0 ? p.m[14] / (1 + p.m[10]) : 1e6f;
        const Vec3 sun = view.view.transformDirection(view.sunDirection);
        const float ahead = -sun.z;
        out[8] = ahead > 1e-4f ? 0.5f + 0.5f * sun.x * p.m[0] / ahead : 0.5f;
        out[9] = ahead > 1e-4f ? 0.5f - 0.5f * sun.y * p.m[5] / ahead : 0.5f;
        out[10] = ahead > 1e-4f ? 1.0f : 0.0f;
        out[11] = 0;
    }

    // The mips of a sky picture so big, for how rough a reflection of it is.
    inline float mipsOf(u32 width, u32 height)
    {
        float mips = 0;
        for (u32 size = width > height ? width : height; size > 1; size >>= 1)
        {
            mips += 1;
        }
        return mips;
    }

    inline void fillObject(ObjectUniforms& u, const MeshDraw& d)
    {
        u.world = d.world;
        put(u.tint, d.color, d.color.a);
        u.surface[0] = d.glow;
        u.surface[1] = d.shine;
        u.surface[2] = d.lit ? d.indoors ? 2.0f : 1.0f : 0.0f;
        u.surface[3] = d.fogged ? 1.0f : 0.0f;
        u.wind[0] = d.bendX;
        u.wind[1] = d.bendZ;
        u.wind[2] = d.cutout;
        u.wind[3] = 0;
        u.volume[0] = d.volumeOffset.x;
        u.volume[1] = d.volumeOffset.y;
        u.volume[2] = d.volumeOffset.z;
        u.volume[3] = d.volume ? d.volumeScale : 0.0f;
        for (u32 i = 0; i < kMeshLights; i++)
        {
            u.lights[i] = i < d.lightCount ? d.lights[i] : -1;
        }
        u.material[0] = d.metal;
        u.material[1] = d.rough;
        u.material[2] = d.normalStrength;
        u.material[3] = !d.physical ? 0.0f : d.skin ? 2.0f : d.eye ? 3.0f : d.hair ? 4.0f : 1.0f;
        put(u.emissive, d.emissive, d.occlusionStrength);
        u.maps[0] = d.normalMap ? 1.0f : 0.0f;
        u.maps[1] = d.materialMap ? 1.0f : 0.0f;
        u.maps[2] = d.emissiveMap ? 1.0f : 0.0f;
        u.maps[3] = d.occlusionMap ? 1.0f : 0.0f;
        u.tessellation[0] = d.tessellate;
        u.tessellation[1] = d.tessNear;
        u.tessellation[2] = d.tessFar > d.tessNear ? d.tessFar : d.tessNear + 0.001f;
        u.tessellation[3] = d.tessDepth;
        u.tessMore[0] = d.tessRound;
        u.tessMore[1] = d.heightMap ? 1.0f : 0.0f;
        if (d.eye)
        {
            u.materialMore[0] = d.iris[0];
            u.materialMore[1] = d.iris[1];
            u.materialMore[2] = d.iris[2];
            u.materialMore[3] = d.iris[2] * 0.35f;
        }
        else
        {
            u.materialMore[0] = d.hairInRed ? 1.0f : 0.0f;
            u.materialMore[1] = d.wrinkles[0];
            u.materialMore[2] = d.wrinkles[1];
            u.materialMore[3] = d.wrinkles[2];
        }
        for (u32 i = 0; i < 6; i++)
        {
            put(u.probeLight[i], d.probeLight[i], i == 0 && d.probed ? 1.0f : 0.0f);
        }
        const bool volume = d.probed && d.probeMost > 0;
        put(u.probeBox[0], volume ? d.probeLow : Vec3(), volume ? d.probeStep : 0.0f);
        put(u.probeBox[1], volume ? Vec3(static_cast<float>(d.probeAcross[0]), static_cast<float>(d.probeAcross[1]), static_cast<float>(d.probeAcross[2])) : Vec3(),
            volume ? d.probeMost : 0.0f);
        const bool box = static_cast<bool>(d.reflection);
        put(u.reflectBox[0], box ? d.reflectLow : Vec3(), box ? d.reflectMips : 0.0f);
        put(u.reflectBox[1], box ? d.reflectHigh : Vec3(), box ? 1.0f : 0.0f);
        put(u.reflectBox[2], box ? d.reflectFrom : Vec3(), 0.0f);
    }

    inline void fillField(FieldUniforms& u, const Field& f)
    {
        memset(&u, 0, sizeof(u));
        const u32 count = f.count < kFieldShapes ? f.count : kFieldShapes;
        for (u32 i = 0; i < count; i++)
        {
            const FieldShape& s = f.shapes[i];
            put(u.place[i], s.place, static_cast<float>(static_cast<u32>(s.kind) + 8 * static_cast<u32>(s.operation)));
            put(u.size[i], s.size, s.soft);
            put(u.color[i], s.color, 1);
            u.more[i][0] = cosf(s.turn);
            u.more[i][1] = sinf(s.turn);
            // Of a ball around it, and around where it melts.
            float radius = s.size.x;
            switch (s.kind)
            {
            case FieldKind::Box: radius = s.size.length() + 0.03f; break;
            case FieldKind::Torus:
            case FieldKind::Capsule: radius = s.size.x + s.size.y; break;
            case FieldKind::Cylinder: radius = sqrtf(s.size.x * s.size.x + s.size.y * s.size.y); break;
            default: break;
            }
            u.more[i][2] = radius + s.soft + 0.02f;
        }
        u.info[0] = static_cast<float>(count);
        u.info[1] = static_cast<float>(f.steps < 1 ? 1 : f.steps > 160 ? 160 : f.steps);
        u.info[2] = f.farthest;
        u.info[3] = f.repeat;
        u.info2[0] = f.shine;
        u.info2[1] = f.reflection;
    }
}
