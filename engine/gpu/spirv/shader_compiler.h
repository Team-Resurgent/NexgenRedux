#pragma once

// OpenGL's GLSL, as Vulkan and Metal take it: made GLSL 4.50 with every uniform bound where kBindings puts it, compiled
// to SPIR-V by glslang, and for Metal turned into its shading language by SPIRV-Cross. Vulkan (Windows, Linux) and Metal
// (macOS) share it, so that space, effects and particles keep OpenGL's one source everywhere.

#include "base/types.h"

#include <string>
#include <vector>

namespace nx::gpu::spirv
{
    // 2D drawing: where each vertex is by the transform, its colour times the picture's; a mask's pixels only where they
    // are more opaque than cut. The transform and cut are pushed, kPushBytes of them.
    inline constexpr u32 kPushBytes = 80;

    inline const char kFlatVertex[] = R"(#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec2 uv;
layout(push_constant) uniform Push { mat4 transform; float cut; } push;
layout(location = 0) out vec4 vertexColor;
layout(location = 1) out vec2 vertexUv;
void main()
{
    gl_Position = push.transform * vec4(position, 1.0);
    vertexColor = color;
    vertexUv = uv;
}
)";

    inline const char kFlatFragment[] = R"(#version 450
layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 vertexUv;
layout(set = 0, binding = 0) uniform sampler2D image;
layout(push_constant) uniform Push { mat4 transform; float cut; } push;
layout(location = 0) out vec4 result;
void main()
{
    result = texture(image, vertexUv) * vertexColor;
    if (result.a < push.cut)
    {
        discard;  // marking a mask: only where it is more opaque than not
    }
}
)";

    // A drawing effect, after kFlatVertex: the image being drawn, its colour, and shade() of the two. Place is from the
    // top left, as Vulkan's and Metal's own pixels are.
    inline const char kDrawingStart[] = R"(
uniform sampler2D image;
layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 vertexUv;
layout(location = 0) out vec4 result;
vec4 picture(vec2 uv) { return texture(image, uv); }
vec2 place;
)";
    inline const char kDrawingMain[] = R"(
void main()
{
    place = gl_FragCoord.xy;
    result = shade(vertexColor, vertexUv);
}
)";

    // Where each of OpenGL's uniforms is, in the one set every shader in space shares: the blocks (0 to 3), then the
    // pictures (4 to 18). With rays, the scene (19) and what each thing is (20).
    inline constexpr u32 kBlocks = 4;
    inline constexpr u32 kSpaceBindings = 19;
    inline constexpr u32 kRayScene = 19, kRayRecords = 20;

    void replaceAll(std::string& s, const char* from, const char* to);

    // OpenGL's shader, of so many parts, as Vulkan takes it: GLSL 4.50; depth already 0 to 1; gl_VertexIndex; passes over
    // the screen reading pictures top row first; every uniform where kBindings puts it. Rays: GLSL 4.60 with NX_RAYS.
    std::string vulkanShader(const char* const* parts, u32 count, bool rays = false);

    // glslang, once for all: started before the first compile, stopped after the last.
    bool start();
    void stop();

    // A vertex shader and a fragment shader to SPIR-V, linked together so that what passes between them is placed alike.
    // False, with why, if they can't be. SPIR-V 1.6 for Vulkan 1.3, or 1.3 for Vulkan 1.1 (old).
    bool compile(const char* vertexSource, const char* fragmentSource, std::vector<u32>& vertex, std::vector<u32>& fragment, char* error, size_t errorSize, bool old = false);

    // The same with tessellation's control and evaluation stages between them: SPIR-V for each of the four, in that order
    // (vertex, control, evaluation, fragment).
    bool compileTessellated(const char* const sources[4], std::vector<u32> words[4], char* error, size_t errorSize, bool old = false);

    // A tessellation evaluation shader on its own: Metal's, which has no control stage before it. What it passes on is
    // placed by the order it is declared in, as the fragment shader's are.
    bool compileEvaluation(const char* source, std::vector<u32>& words, char* error, size_t errorSize);

    // Metal's buffers: the blocks at their bindings (0 to 3), what is pushed at 4, the rays' records at 5; vertices at
    // kMetalVertices, copies (one each) at kMetalCopies, particles' fresh at kMetalVertices too. Pictures are textures at
    // their bindings, each with a sampler numbered 4 less (Metal has 16 to a stage; space's pictures are 4 to 18), or
    // the same where it is below 4 (2D's one picture, at 0).
    inline constexpr u32 kMetalPush = 4, kMetalRecords = 5, kMetalScene = 6, kMetalVertices = 30, kMetalCopies = 29;
    inline u32 metalSampler(u32 binding) { return binding >= kBlocks ? binding - kBlocks : binding; }

    // SPIR-V to Metal's shading language, for the vertex or the fragment stage; its function is "main0".
#if defined(NX_GPU_SPIRV_MSL)
    bool toMetal(const std::vector<u32>& words, bool fragment, std::string& source, char* error, size_t errorSize);
    // A tessellation evaluation shader as Metal's post-tessellation vertex function, of triangles, its corners from the
    // vertex buffer (as attributes 0 to 3, one for each control point).
    bool toMetalEvaluation(const std::vector<u32>& words, std::string& source, char* error, size_t errorSize);
#endif
}
