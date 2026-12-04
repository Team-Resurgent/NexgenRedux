#pragma once

#include "gpu/gpu.h"

#include <string>

// How effects are written: in HLSL's words, using only what GLSL has too, which is given the same words
// here. Around them goes what differs.
//
// A picture effect has:
//     float4 effect(float2 uv, float4 color)
// and may use picture(uv), which is what was drawn there, size (in pixels), time (seconds) and values[0]
// to values[7]. After Space::draw, where the GPU can, depthAt(uv) is how far away what is there is, in metres
// (farthest for the sky), sunPlace where the sun is (0 to 1 across), sunInFront 1 if it is ahead, and upward which
// way is up as the camera sees it: enough for god rays, fog by distance and the like. Elsewhere depthAt is farthest.
//
// A drawing effect, for what the canvas draws next (pictures, shapes, text), has:
//     float4 shade(float4 tint, float2 uv)
// and picture(uv) is the image being drawn (white for shapes); tint is its colour, with alpha; place is the pixel
// it colours, from the top left of what is drawn on (size across). Plainly, return picture(uv) * tint.
//
// Any effect may read two pictures more, given it by Effect::texture: extra1(uv) and extra2(uv), repeated beyond 0 to 1;
// white where there is none (and in move() on the Xbox 360, whose corners can't read them).
//
// A surface effect has:
//     float4 paint(float4 color, float2 uv, float3 place, float3 normal, inout float glow)
// which is lit afterwards; glow 1 is as bright as its colour. picture(uv) is its image. With
// #define MOVES it also has, to move each corner before anything else:
//     float3 move(float3 place, float3 normal, float2 uv)
namespace nx::gpu::shaders
{
    struct EffectUniforms
    {
        float values[kEffectValues];
        float area[4];   // of the picture: from and size, 0 to 1
        float info[4];   // size, time
        // Of the last view in space drawn on it: the projection's scales across and up, and what turns depth into
        // distance; which way is up as the camera sees it, and how far it sees; where the sun is, 0 to 1 across the
        // view, and 1 if it is in front of the camera.
        float scene[4];
        float up[4];
        float sun[4];
    };

    inline const char kEffectGlslWords[] = R"(
#define float2 vec2
#define float3 vec3
#define float4 vec4
#define float2x2 mat2
#define float3x3 mat3
#define int2 ivec2
#define lerp mix
#define frac fract
#define fmod mod
#define ddx dFdx
#define ddy dFdy
#define saturate(x) clamp(x, 0.0, 1.0)
// GLSL's old noise functions, which Apple's still has: an effect's own of those names are its own.
#define noise1 nx_noise1
#define noise2 nx_noise2
#define noise3 nx_noise3
#define noise4 nx_noise4
uniform sampler2D effectExtra1;
uniform sampler2D effectExtra2;
vec4 extra1(vec2 uv) { return texture(effectExtra1, uv); }
vec4 extra2(vec2 uv) { return texture(effectExtra2, uv); }
layout(std140) uniform EffectValues
{
    vec4 values[8];
    vec4 effectArea;
    vec4 effectInfo;
    vec4 effectScene;
    vec4 effectUp;
    vec4 effectSun;
};
#define size effectInfo.xy
#define time effectInfo.z
#define sunPlace effectSun.xy
#define sunInFront effectSun.z
#define upward effectUp.xyz
#define farthest effectUp.w
)";

    inline const char kEffectHlslWords[] = R"(
Texture2D effectExtra1 : register(t5);
Texture2D effectExtra2 : register(t6);
SamplerState effectRepeat : register(s5);
float4 extra1(float2 uv) { return effectExtra1.SampleLevel(effectRepeat, uv, 0); }
float4 extra2(float2 uv) { return effectExtra2.SampleLevel(effectRepeat, uv, 0); }
cbuffer EffectValues : register(b3)
{
    float4 values[8];
    float4 effectArea;
    float4 effectInfo;
    float4 effectScene;
    float4 effectUp;
    float4 effectSun;
};
#define size effectInfo.xy
#define time effectInfo.z
#define sunPlace effectSun.xy
#define sunInFront effectSun.z
#define upward effectUp.xyz
#define farthest effectUp.w
)";

    // An effect's whole HLSL, the same for Direct3D 11 and 12 (each compiles it with its own profile): its pixel shader,
    // or with vertex its vertex shader (a surface effect's only). meshSource is mesh.hlsl's, which a surface effect is
    // lit by.
    inline std::string hlslEffect(EffectKind kind, const char* source, const char* meshSource, bool vertex)
    {
        if (kind == EffectKind::Picture)
        {
            return std::string(kEffectHlslWords) +
                   "Texture2D image : register(t0);\nSamplerState imageSampler : register(s0);\n"
                   "Texture2D effectDepth : register(t2);\nSamplerState effectPoint : register(s1);\n"
                   "float4 picture(float2 uv) { return image.SampleLevel(imageSampler, effectArea.xy + saturate(uv) * effectArea.zw, 0); }\n"
                   "float depthAt(float2 uv) { if (effectScene.x == 0.0) return farthest; float d = effectDepth.SampleLevel(effectPoint, effectArea.xy + saturate(uv) * effectArea.zw, 0).r; "
                   "return d > 0.99995 ? farthest : min(effectScene.w / (d + effectScene.z), farthest); }\n#line 1\n" +
                   source +
                   "\nfloat4 effectMain(float2 at : TEXCOORD0) : SV_Target { float2 uv = float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5); return float4(effect(uv, picture(uv)).rgb, 1.0); }\n";
        }
        if (kind == EffectKind::Drawing)
        {
            return std::string(kEffectHlslWords) +
                   "Texture2D image : register(t0);\nSamplerState imageSampler : register(s0);\n"
                   "struct VertexOut { float4 color : COLOR; float2 uv : TEXCOORD; float4 position : SV_Position; };\n"
                   "static float2 place;\nfloat4 picture(float2 uv) { return image.Sample(imageSampler, uv); }\n#line 1\n" +
                   source + "\nfloat4 effectMain(VertexOut input) : SV_Target { place = input.position.xy; return shade(input.color, input.uv); }\n";
        }
        const std::string start = std::string(meshSource) + kEffectHlslWords;
        if (vertex)
        {
            // Corners have no image to look at.
            return start + "float4 picture(float2 uv) { return float4(1.0, 1.0, 1.0, 1.0); }\n#line 1\n" + source +
                   "\nMeshOut effectMain(MeshIn input) {\n#ifdef MOVES\ninput.position = move(input.position, input.normal, input.uv);\n#endif\nreturn meshVs(input); }\n";
        }
        return start + "float4 picture(float2 uv) { return image.Sample(imageSampler, uv); }\n#line 1\n" + source +
               "\nfloat4 effectMain(MeshOut input) : SV_Target { float glow = surface.x; float4 base = paint(image.Sample(imageSampler, input.uv) * input.color, input.uv, input.place, normalize(input.normal), glow); "
               "if (base.a < 0.004) discard; return finish(input, base, glow); }\n";
    }
}
