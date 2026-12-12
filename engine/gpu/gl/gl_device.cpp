#include "platform/gl_window.h"
#include "gpu/common.h"
#include "gpu/effect_source.h"
#include "gpu/gl/mesh_shaders.h"
#include "gpu/gl/space_shaders.h"
#include "gpu/mesh_uniforms.h"
#include "gpu/gpu.h"
#include "base/log.h"

#include <stddef.h>
#include <string>

// OpenGL 3.3 core, for Linux and macOS. Only what is used is declared here and loaded at start-up, so
// there are no GL headers to find. Frames are drawn to our own target and then copied to the window.
namespace nx::gpu
{
    namespace
    {
        using GLenum = unsigned int;
        using GLuint = unsigned int;
        using GLint = int;
        using GLsizei = int;
        using GLbitfield = unsigned int;
        using GLboolean = unsigned char;
        using GLfloat = float;
        using GLsizeiptr = ptrdiff_t;
        using GLubyte = unsigned char;

        enum : GLenum
        {
            GL_ONE = 1, GL_LINES = 0x0001, GL_TRIANGLES = 0x0004, GL_LEQUAL = 0x0203, GL_SRC_ALPHA = 0x0302, GL_ONE_MINUS_SRC_ALPHA = 0x0303, GL_ZERO = 0, GL_DST_COLOR = 0x0306, GL_ONE_MINUS_SRC_COLOR = 0x0301,
            GL_FUNC_ADD = 0x8006, GL_MIN = 0x8007, GL_MAX = 0x8008, GL_FUNC_REVERSE_SUBTRACT = 0x800B,
            GL_ALWAYS = 0x0207, GL_BACK = 0x0405, GL_CCW = 0x0901, GL_CULL_FACE = 0x0B44, GL_FRONT_AND_BACK = 0x0408, GL_LINE = 0x1B01, GL_FILL = 0x1B02, GL_DEPTH_TEST = 0x0B71, GL_BLEND = 0x0BE2,
            GL_SCISSOR_TEST = 0x0C11, GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PACK_ALIGNMENT = 0x0D05, GL_TEXTURE_2D = 0x0DE1, GL_UNSIGNED_BYTE = 0x1401,
            GL_FLOAT_ = 0x1406, GL_RGBA = 0x1908, GL_RGB = 0x1907, GL_R11F_G11F_B10F = 0x8C3A, GL_VERSION = 0x1F02, GL_NEAREST = 0x2600, GL_LINEAR = 0x2601, GL_TEXTURE_MAG_FILTER = 0x2800,
            GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803, GL_CLAMP_TO_EDGE = 0x812F,
            GL_TEXTURE_MAX_LEVEL = 0x813D, GL_RGBA8 = 0x8058, GL_TEXTURE0 = 0x84C0, GL_DEPTH24_STENCIL8 = 0x88F0, GL_ARRAY_BUFFER = 0x8892,
            GL_STREAM_DRAW = 0x88E0, GL_STATIC_DRAW = 0x88E4, GL_FRAGMENT_SHADER = 0x8B30, GL_VERTEX_SHADER = 0x8B31, GL_COMPILE_STATUS = 0x8B81,
            GL_LINK_STATUS = 0x8B82, GL_READ_FRAMEBUFFER = 0x8CA8, GL_DRAW_FRAMEBUFFER = 0x8CA9, GL_FRAMEBUFFER_COMPLETE = 0x8CD5,
            GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER = 0x8D40, GL_RENDERBUFFER = 0x8D41, GL_DEPTH_STENCIL_ATTACHMENT = 0x821A, GL_RGBA16F = 0x881A, GL_RGBA32F = 0x8814, GL_POINTS = 0x0000, GL_COLOR_ATTACHMENT1 = 0x8CE1, GL_DEPTH_STENCIL = 0x84F9, GL_UNSIGNED_INT_24_8 = 0x84FA,
            GL_CULL_NONE = 0, GL_UNSIGNED_SHORT = 0x1403, GL_REPEAT = 0x2901, GL_MIRRORED_REPEAT = 0x8370, GL_NO_ERROR = 0, GL_LINEAR_MIPMAP_LINEAR = 0x2703, GL_POLYGON_OFFSET_FILL = 0x8037,
            GL_DEPTH_CLAMP = 0x864F, GL_TEXTURE1 = 0x84C1, GL_TEXTURE2 = 0x84C2, GL_TEXTURE_3D = 0x806F, GL_TEXTURE_2D_ARRAY = 0x8C1A, GL_TEXTURE_WRAP_R = 0x8072, GL_DEPTH_COMPONENT = 0x1902, GL_DEPTH_COMPONENT32F = 0x8CAC, GL_DEPTH_ATTACHMENT = 0x8D00,
            GL_TEXTURE_COMPARE_MODE = 0x884C, GL_TEXTURE_COMPARE_FUNC = 0x884D, GL_COMPARE_REF_TO_TEXTURE = 0x884E, GL_ELEMENT_ARRAY_BUFFER = 0x8893,
            GL_UNIFORM_BUFFER = 0x8A11, GL_DYNAMIC_DRAW = 0x88E8,
            GL_STENCIL_TEST = 0x0B90, GL_EQUAL = 0x0202, GL_NOTEQUAL = 0x0205, GL_KEEP = 0x1E00, GL_REPLACE = 0x1E01,
            GL_BC1 = 0x83F0, GL_BC3 = 0x83F3,  // EXT_texture_compression_s3tc, which every desktop driver has
            GL_PATCHES = 0x000E, GL_PATCH_VERTICES = 0x8E72, GL_TESS_CONTROL_SHADER = 0x8E88, GL_TESS_EVALUATION_SHADER = 0x8E87   // OpenGL 4
        };
        enum : GLbitfield
        {
            GL_DEPTH_BUFFER_BIT = 0x0100,
            GL_STENCIL_BUFFER_BIT = 0x0400,
            GL_COLOR_BUFFER_BIT = 0x4000
        };

        // Return type, name, arguments.
#define NX_GL_FUNCTIONS(F) \
        F(void, ActiveTexture, (GLenum)) \
        F(void, AttachShader, (GLuint, GLuint)) \
        F(void, BindBuffer, (GLenum, GLuint)) \
        F(void, BindBufferBase, (GLenum, GLuint, GLuint)) \
        F(void, BindFramebuffer, (GLenum, GLuint)) \
        F(void, BindRenderbuffer, (GLenum, GLuint)) \
        F(void, BindSampler, (GLuint, GLuint)) \
        F(void, BindTexture, (GLenum, GLuint)) \
        F(void, BindVertexArray, (GLuint)) \
        F(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
        F(void, BlendEquationSeparate, (GLenum, GLenum)) \
        F(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
        F(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum)) \
        F(void, BufferSubData, (GLenum, GLsizeiptr, GLsizeiptr, const void*)) \
        F(GLenum, CheckFramebufferStatus, (GLenum)) \
        F(void, Clear, (GLbitfield)) \
        F(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
        F(void, CompileShader, (GLuint)) \
        F(void, CompressedTexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*)) \
        F(GLuint, CreateProgram, ()) \
        F(GLuint, CreateShader, (GLenum)) \
        F(void, CullFace, (GLenum)) \
        F(void, ClearStencil, (GLint)) \
        F(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
        F(void, StencilFunc, (GLenum, GLint, GLuint)) \
        F(void, StencilMask, (GLuint)) \
        F(void, StencilOp, (GLenum, GLenum, GLenum)) \
        F(void, PolygonMode, (GLenum, GLenum)) \
        F(void, DeleteBuffers, (GLsizei, const GLuint*)) \
        F(void, DeleteFramebuffers, (GLsizei, const GLuint*)) \
        F(void, DeleteProgram, (GLuint)) \
        F(void, DeleteRenderbuffers, (GLsizei, const GLuint*)) \
        F(void, DeleteSamplers, (GLsizei, const GLuint*)) \
        F(void, DeleteShader, (GLuint)) \
        F(void, DeleteTextures, (GLsizei, const GLuint*)) \
        F(void, DeleteVertexArrays, (GLsizei, const GLuint*)) \
        F(void, DepthFunc, (GLenum)) \
        F(void, DepthMask, (GLboolean)) \
        F(void, Disable, (GLenum)) \
        F(void, DisableVertexAttribArray, (GLuint)) \
        F(void, DrawArrays, (GLenum, GLint, GLsizei)) \
        F(void, DrawBuffer, (GLenum)) \
        F(void, DrawBuffers, (GLsizei, const GLenum*)) \
        F(void, DrawElements, (GLenum, GLsizei, GLenum, const void*)) \
        F(void, DrawElementsInstanced, (GLenum, GLsizei, GLenum, const void*, GLsizei)) \
        F(void, Enable, (GLenum)) \
        F(void, EnableVertexAttribArray, (GLuint)) \
        F(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
        F(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
        F(void, FramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint)) \
        F(void, FrontFace, (GLenum)) \
        F(void, GenBuffers, (GLsizei, GLuint*)) \
        F(void, GenFramebuffers, (GLsizei, GLuint*)) \
        F(void, GenRenderbuffers, (GLsizei, GLuint*)) \
        F(void, GenSamplers, (GLsizei, GLuint*)) \
        F(void, GenTextures, (GLsizei, GLuint*)) \
        F(void, GenVertexArrays, (GLsizei, GLuint*)) \
        F(void, GenerateMipmap, (GLenum)) \
        F(GLenum, GetError, ()) \
        F(void, GetFloatv, (GLenum, GLfloat*)) \
        F(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, char*)) \
        F(void, GetProgramiv, (GLuint, GLenum, GLint*)) \
        F(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, char*)) \
        F(void, GetShaderiv, (GLuint, GLenum, GLint*)) \
        F(const GLubyte*, GetString, (GLenum)) \
        F(GLuint, GetUniformBlockIndex, (GLuint, const char*)) \
        F(GLint, GetUniformLocation, (GLuint, const char*)) \
        F(void, LinkProgram, (GLuint)) \
        F(void, PixelStorei, (GLenum, GLint)) \
        F(void, PolygonOffset, (GLfloat, GLfloat)) \
        F(void, ReadBuffer, (GLenum)) \
        F(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) \
        F(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
        F(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
        F(void, SamplerParameterf, (GLuint, GLenum, GLfloat)) \
        F(void, SamplerParameteri, (GLuint, GLenum, GLint)) \
        F(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
        F(void, ShaderSource, (GLuint, GLsizei, const char* const*, const GLint*)) \
        F(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
        F(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
        F(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
        F(void, TexParameteri, (GLenum, GLenum, GLint)) \
        F(void, Uniform1i, (GLint, GLint)) \
        F(void, Uniform1f, (GLint, GLfloat)) \
        F(void, UniformBlockBinding, (GLuint, GLuint, GLuint)) \
        F(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*)) \
        F(void, UseProgram, (GLuint)) \
        F(void, VertexAttribDivisor, (GLuint, GLuint)) \
        F(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
        F(void, Viewport, (GLint, GLint, GLsizei, GLsizei))

        struct Gl
        {
#define NX_GL_DECLARE(result, name, arguments) result (*name) arguments = nullptr;
            NX_GL_FUNCTIONS(NX_GL_DECLARE)
#undef NX_GL_DECLARE
            void (*PatchParameteri)(GLenum, GLint) = nullptr;   // OpenGL 4's tessellation, where it is: none is no fault

            bool load(void* (*get)(const char*))
            {
                bool ok = true;
#define NX_GL_LOAD(result, name, arguments) \
                name = reinterpret_cast<result (*) arguments>(get("gl" #name)); \
                if (name == nullptr) \
                { \
                    NX_ERROR("OpenGL has no gl" #name); \
                    ok = false; \
                }
                NX_GL_FUNCTIONS(NX_GL_LOAD)
#undef NX_GL_LOAD
                PatchParameteri = reinterpret_cast<void (*)(GLenum, GLint)>(get("glPatchParameteri"));
#ifdef __EMSCRIPTEN__
                realShaderSource() = ShaderSource;
                ShaderSource = esShaderSource;
#endif
                return ok;
            }

#ifdef __EMSCRIPTEN__
            // WebGL 2 is OpenGL ES 3.0: the same GLSL, but its own version line, and how precise each kind is said first.
            using ShaderSourceFunction = void (*)(GLuint, GLsizei, const char* const*, const GLint*);
            static ShaderSourceFunction& realShaderSource()
            {
                static ShaderSourceFunction real = nullptr;
                return real;
            }

            static void esShaderSource(GLuint shader, GLsizei count, const char* const* source, const GLint* lengths)
            {
                static const char kDesktop[] = "#version 330 core";
                static const char kEs[] = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
                    "precision highp sampler3D;\nprecision highp sampler2DArray;\nprecision highp sampler2DShadow;\nprecision highp sampler2DArrayShadow;\n";
                if (count < 1 || lengths != nullptr || strncmp(source[0], kDesktop, sizeof(kDesktop) - 1) != 0 || count > 15)
                {
                    realShaderSource()(shader, count, source, lengths);
                    return;
                }
                const char* parts[16] = { kEs, source[0] + sizeof(kDesktop) - 1 };
                for (GLsizei i = 1; i < count; i++)
                {
                    parts[i + 1] = source[i];
                }
                realShaderSource()(shader, count + 1, parts, nullptr);
            }
#endif
        };

        // Depth runs from 0 to 1 in our clip space, and from -1 to 1 in OpenGL's.
        const char kVertexShader[] = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec2 uv;
uniform mat4 transform;
out vec4 vertexColor;
out vec2 vertexUv;
void main()
{
    gl_Position = transform * vec4(position, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vertexColor = color;
    vertexUv = uv;
}
)";

        const char kFragmentShader[] = R"(#version 330 core
in vec4 vertexColor;
in vec2 vertexUv;
uniform sampler2D image;
uniform float cut;
layout(location = 0) out vec4 result;
void main()
{
    result = texture(image, vertexUv) * vertexColor;
    if (result.a < cut)
    {
        discard;  // marking a mask: only where it is more opaque than not
    }
}
)";

        struct BufferSlot
        {
            GLuint array;
            GLuint buffer;
            u32 count;
        };

        struct EffectSlot
        {
            EffectKind kind;
            GLuint program;
            GLint transform;   // a drawing effect's
            Texture extras[2];
        };

        // A drawing effect: the image being drawn, its colour, and shade() of the two.
        const char kDrawingStart[] = R"(
uniform sampler2D image;
in vec4 vertexColor;
in vec2 vertexUv;
layout(location = 0) out vec4 result;
vec4 picture(vec2 uv) { return texture(image, uv); }
vec2 place;
)";
        const char kDrawingMain[] = R"(
void main()
{
    place = vec2(gl_FragCoord.x, size.y - gl_FragCoord.y);
    result = shade(vertexColor, vertexUv);
}
)";

        // Half the size each time (kBlurs of them).
        struct Blur
        {
            GLuint texture, target;
            u32 width, height;
        };

        struct MeshSlot
        {
            GLuint array, vertices, indices;
            u32 vertexCount, indexCount;
            bool dynamic;
        };

        // Particles on the GPU: places and ages, then speeds and lives, twice over, one read as the other is written.
        struct SwarmSlot
        {
            GLuint texture[2][2];
            GLuint target[2];
            u32 side, current, next;
            bool used;
        };

        constexpr u32 kSwarms = 16;
        constexpr u32 kFreshMost = 65536;

        struct TextureSlot
        {
            GLuint texture;
            TextureInfo info;
            // A picture to draw into: drawn into one of its own, then copied upside down into the texture, as what a
            // framebuffer holds is bottom row first and pictures here are top row first.
            GLuint drawn, depth, drawTarget, finalTarget;
            bool dynamic;    // changed by updateTexture
            Wrap wrap;       // as asked for, past its edges
            u8 anisotropy;   // and at a slant; 0: as usual
        };

        // Many samples to a pixel, drawn into and then put back.
        struct Smooth
        {
            GLuint target, color, depth;
            u32 width, height, samples;
            bool tried;
            bool bright;   // in light brighter than white
        };

        class GlDevice final : public Device
        {
        public:
            explicit GlDevice(GlWindow* window) : m_window(window) {}

            ~GlDevice() override
            {
                if (!m_loaded)
                {
                    return;
                }
                m_buffers.forEach([&](BufferSlot& b) { releaseBuffer(b); });
                m_textures.forEach([&](TextureSlot& t) { releaseTexture(t); });
                releaseTargets();
                for (BufferSlot& chunk : m_stream)
                {
                    if (chunk.array || chunk.buffer)
                    {
                        releaseBuffer(chunk);
                    }
                }
                gl.DeleteBuffers(1, &m_copyBuffer);
                gl.DeleteSamplers(3, m_samplers);
                gl.DeleteSamplers(static_cast<GLsizei>(sizeof(m_sampling) / sizeof(GLuint)), &m_sampling[0][0][0]);
                gl.DeleteSamplers(1, &m_volumeSampler);
                gl.DeleteProgram(m_program);
                m_meshes.forEach([&](MeshSlot& m) { releaseMesh(m); });
                m_effects.forEach([&](EffectSlot& e) { gl.DeleteProgram(e.program); });
                gl.DeleteProgram(m_blurProgram);
                gl.DeleteProgram(m_copyProgram);
                gl.DeleteProgram(m_tonemapProgram);
                for (u32 i = 0; i < kSwarms; i++)
                {
                    Swarm h;
                    h.value = i + 1;
                    destroySwarm(h);
                }
                for (GLuint& program : m_swarmPrograms)
                {
                    gl.DeleteProgram(program);
                }
                gl.DeleteBuffers(1, &m_swarmBlock);
                gl.DeleteBuffers(1, &m_swarmFresh);
                gl.DeleteVertexArrays(1, &m_swarmArray);
                for (GLuint& program : m_spacePrograms)
                {
                    gl.DeleteProgram(program);
                    program = 0;
                }
                gl.DeleteProgram(m_gradeProgram);
                for (const GLuint program : m_programs)
                {
                    gl.DeleteProgram(program);
                }
                gl.DeleteProgram(m_tessProgram);
                gl.DeleteBuffers(4, m_blocks);
                gl.DeleteFramebuffers(1, &m_shadowTarget);
                gl.DeleteTextures(1, &m_shadowMap);
                gl.DeleteVertexArrays(1, &m_empty);
            }

            bool init()
            {
                if (m_window == nullptr || (m_window->start && !m_window->start(m_window->user)) || !gl.load(m_window->load))
                {
                    return false;
                }
                m_loaded = true;
                if (!m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) || !m_meshes.init(4096, MemTag::Buffer) || !m_effects.init(128, MemTag::Buffer))
                {
                    return false;
                }
                NX_INFO("OpenGL %s", reinterpret_cast<const char*>(gl.GetString(GL_VERSION)));
                if (!createProgram() || !createMeshState() || !resize())
                {
                    return false;
                }
                // How sharp at a slant textures can be read, where the driver can at all.
                while (gl.GetError() != GL_NO_ERROR)
                {
                }
                gl.GetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &m_slantMost);
                if (gl.GetError() != GL_NO_ERROR || m_slantMost < 1)
                {
                    m_slantMost = 1;
                }
                gl.GenSamplers(3, m_samplers);
                for (u32 i = 0; i < 3; i++)
                {
                    // The third is for meshes: repeated, with smaller copies further away.
                    const GLint filter = i == static_cast<u32>(Filter::Nearest) ? GL_NEAREST : GL_LINEAR;
                    const GLint wrap = i == 2 ? GL_REPEAT : GL_CLAMP_TO_EDGE;
                    gl.SamplerParameteri(m_samplers[i], GL_TEXTURE_MIN_FILTER, i == 2 ? static_cast<GLint>(GL_LINEAR_MIPMAP_LINEAR) : filter);
                    gl.SamplerParameteri(m_samplers[i], GL_TEXTURE_MAG_FILTER, filter);
                    gl.SamplerParameteri(m_samplers[i], GL_TEXTURE_WRAP_S, wrap);
                    gl.SamplerParameteri(m_samplers[i], GL_TEXTURE_WRAP_T, wrap);
                    gl.SamplerParameteri(m_samplers[i], GL_TEXTURE_WRAP_R, wrap);
                }
                // For volumes: repeated every way.
                gl.GenSamplers(1, &m_volumeSampler);
                gl.SamplerParameteri(m_volumeSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                gl.SamplerParameteri(m_volumeSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                gl.SamplerParameteri(m_volumeSampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
                gl.SamplerParameteri(m_volumeSampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
                gl.SamplerParameteri(m_volumeSampler, GL_TEXTURE_WRAP_R, GL_REPEAT);
                m_stream[0] = makeBuffer(nullptr, kStreamVertices, GL_STREAM_DRAW);
                const u8 white[4] = { 255, 255, 255, 255 };
                m_white = createTexture(rgbaTexture(white, 1, 1));
                return static_cast<bool>(m_white) && ok("start");
            }

            const char* name() const override { return "opengl"; }

            void size(u32& width, u32& height) const override
            {
                width = m_width;
                height = m_height;
            }

            Buffer createVertexBuffer(const Vertex* vertices, u32 count) override
            {
                if (vertices == nullptr || count == 0)
                {
                    return {};
                }
                BufferSlot b = makeBuffer(vertices, count, GL_STATIC_DRAW);
                const Buffer handle = ok("vertex buffer") ? m_buffers.add(b) : Buffer();
                if (!handle)
                {
                    releaseBuffer(b);
                    return {};
                }
                m_bufferBytes += count * sizeof(Vertex);
                return handle;
            }

            void destroyBuffer(Buffer handle) override
            {
                if (BufferSlot* b = m_buffers.get(handle))
                {
                    m_bufferBytes -= b->count * sizeof(Vertex);
                    releaseBuffer(*b);
                    m_buffers.remove(handle);
                    m_boundArray = 0;
                }
            }

            Pipeline createPipeline(const PipelineDesc& desc) override { return m_pipelines.add(desc); }

            void destroyPipeline(Pipeline handle) override
            {
                if (m_pipelines.get(handle))
                {
                    m_pipelines.remove(handle);
                    m_bound = {};
                }
            }

            Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth) override
            {
                if (pixels == nullptr || width == 0 || height == 0 || depth == 0 || width > 2048 || height > 2048 || depth > 2048)
                {
                    return {};
                }
                TextureSlot t = {};
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * depth * 4;
                gl.GenTextures(1, &t.texture);
                gl.ActiveTexture(GL_TEXTURE2);
                gl.BindTexture(GL_TEXTURE_3D, t.texture);
                gl.TexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                gl.TexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), static_cast<GLsizei>(depth), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                gl.ActiveTexture(GL_TEXTURE0);
                const Texture handle = ok("volume") ? m_textures.add(t) : Texture();
                if (!handle)
                {
                    gl.DeleteTextures(1, &t.texture);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            Texture createTexture(const TextureData& source) override
            {
                if (!validTexture(source))
                {
                    return {};
                }
                TextureSlot t = {};
                t.info.width = source.width;
                t.info.height = source.height;
                t.info.uMax = static_cast<float>(source.width) / static_cast<float>(source.fullWidth);
                t.info.vMax = static_cast<float>(source.height) / static_cast<float>(source.fullHeight);
                t.info.bytes = pixelBytes(source.format, source.fullWidth, source.fullHeight);
                const GLsizei width = static_cast<GLsizei>(source.fullWidth);
                const GLsizei height = static_cast<GLsizei>(source.fullHeight);
                gl.GenTextures(1, &t.texture);
                gl.BindTexture(GL_TEXTURE_2D, t.texture);
                const bool mips = source.mips && source.format == PixelFormat::Rgba8 && !source.dynamic;
                t.dynamic = source.dynamic && source.format == PixelFormat::Rgba8;
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips ? 12 : 0);
                if (source.format == PixelFormat::Rgba8)
                {
                    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, source.pixels);
                    if (mips)
                    {
                        gl.GenerateMipmap(GL_TEXTURE_2D);
                        t.info.bytes += t.info.bytes / 3;
                    }
                }
                else
                {
                    gl.CompressedTexImage2D(GL_TEXTURE_2D, 0, source.format == PixelFormat::Bc1 ? GL_BC1 : GL_BC3, width, height, 0, static_cast<GLsizei>(t.info.bytes), source.pixels);
                }
                m_boundTexture = {};
                const Texture handle = ok("texture") ? m_textures.add(t) : Texture();
                if (!handle)
                {
                    gl.DeleteTextures(1, &t.texture);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            bool updateTexture(Texture handle, const u8* rgba) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || !t->dynamic || rgba == nullptr)
                {
                    return false;
                }
                gl.BindTexture(GL_TEXTURE_2D, t->texture);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(t->info.width), static_cast<GLsizei>(t->info.height), GL_RGBA, GL_UNSIGNED_BYTE, rgba);
                m_boundTexture = {};
                return ok("texture update");
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    releaseTexture(*t);  // the driver keeps it until the GPU has finished with it
                    m_textures.remove(handle);
                    m_boundTexture = {};
                }
            }

            void releaseTexture(TextureSlot& t)
            {
                gl.DeleteTextures(1, &t.texture);
                if (t.drawTarget)
                {
                    gl.DeleteTextures(1, &t.drawn);
                    gl.DeleteRenderbuffers(1, &t.depth);
                    gl.DeleteFramebuffers(1, &t.drawTarget);
                    gl.DeleteFramebuffers(1, &t.finalTarget);
                }
            }

            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                const GLsizei w = static_cast<GLsizei>(width), h = static_cast<GLsizei>(height);
                TextureSlot t = {};
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * 12;
                const auto colour = [&](GLuint& texture)
                {
                    gl.GenTextures(1, &texture);
                    gl.BindTexture(GL_TEXTURE_2D, texture);
                    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                };
                colour(t.texture);
                colour(t.drawn);
                gl.GenRenderbuffers(1, &t.depth);
                gl.BindRenderbuffer(GL_RENDERBUFFER, t.depth);
                gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
                gl.GenFramebuffers(1, &t.drawTarget);
                gl.BindFramebuffer(GL_FRAMEBUFFER, t.drawTarget);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.drawn, 0);
                gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t.depth);
                bool fine = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                gl.GenFramebuffers(1, &t.finalTarget);
                gl.BindFramebuffer(GL_FRAMEBUFFER, t.finalTarget);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
                fine = fine && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                if (fine)
                {
                    // See-through until something is drawn.
                    gl.Disable(GL_SCISSOR_TEST);
                    gl.ClearColor(0, 0, 0, 0);
                    gl.Clear(GL_COLOR_BUFFER_BIT);
                }
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_boundTexture = {};
                const Texture handle = fine && ok("target") ? m_textures.add(t) : Texture();
                if (!handle)
                {
                    releaseTexture(t);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            bool beginTarget(Texture handle, const Color& clear, bool keep) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!m_inFrame || m_screenTarget || t == nullptr || t->drawTarget == 0)
                {
                    return false;
                }
                m_screenTarget = m_target;
                m_screenWidth = m_width;
                m_screenHeight = m_height;
                m_drawing = handle;
                m_target = t->drawTarget;
                m_width = t->info.width;
                m_height = t->info.height;
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                gl.Disable(GL_SCISSOR_TEST);
                gl.DepthMask(1);
                if (keep)
                {
                    // What it has, back where it is drawn: the picture is kept the right way up, what is drawn upside down.
                    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t->finalTarget);
                    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_target);
                    const GLint w = static_cast<GLint>(m_width), h = static_cast<GLint>(m_height);
                    gl.BlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                    gl.Clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                }
                else
                {
                    gl.ClearColor(clear.r, clear.g, clear.b, clear.a);
                    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                }
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                return true;
            }

            bool readTarget(Texture handle, u8* pixels, size_t bytes) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || t->finalTarget == 0 || pixels == nullptr || handle == m_drawing || bytes < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                // The picture itself holds its top row first.
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t->finalTarget);
                gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
                gl.ReadPixels(0, 0, static_cast<GLsizei>(t->info.width), static_cast<GLsizei>(t->info.height), GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                return ok("picture read back");
            }

            bool keepPicture(Texture handle) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (!readable() || t == nullptr || t->finalTarget == 0 || t->info.width != m_width || t->info.height != m_height)
                {
                    return false;
                }
                // Turned the right way up, as a picture is kept.
                const GLint w = static_cast<GLint>(m_width), h = static_cast<GLint>(m_height);
                gl.Disable(GL_SCISSOR_TEST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, t->finalTarget);
                gl.BlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                return ok("picture kept");
            }

            void endTarget() override
            {
                if (m_screenTarget == 0)
                {
                    return;
                }
                endSmooth({});
                if (TextureSlot* t = m_textures.get(m_drawing))
                {
                    const GLint w = static_cast<GLint>(t->info.width), h = static_cast<GLint>(t->info.height);
                    gl.Disable(GL_SCISSOR_TEST);
                    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t->drawTarget);
                    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, t->finalTarget);
                    gl.BlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                }
                m_target = m_screenTarget;
                m_width = m_screenWidth;
                m_height = m_screenHeight;
                m_screenTarget = 0;
                m_drawing = {};
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
            }

            static GLenum factor(BlendFactor f)
            {
                switch (f)
                {
                case BlendFactor::Zero: return GL_ZERO;
                case BlendFactor::One: return GL_ONE;
                case BlendFactor::SrcAlpha: return GL_SRC_ALPHA;
                case BlendFactor::DestColor: return GL_DST_COLOR;
                case BlendFactor::InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
                default: return GL_ONE_MINUS_SRC_ALPHA;
                }
            }
            static GLenum operation(BlendOp o)
            {
                return o == BlendOp::ReverseSubtract ? GL_FUNC_REVERSE_SUBTRACT : o == BlendOp::Min ? GL_MIN : o == BlendOp::Max ? GL_MAX : GL_FUNC_ADD;
            }

            void blendFor(Blend blend)
            {
                const BlendSpec b = blendSpec(blend);
                gl.BlendFuncSeparate(factor(b.src), factor(b.dst), factor(b.srcAlpha), factor(b.dstAlpha));
                gl.BlendEquationSeparate(operation(b.op), operation(b.opAlpha));
            }

            TextureInfo textureInfo(Texture handle) override
            {
                const TextureSlot* t = m_textures.get(handle);
                return t ? t->info : TextureInfo();
            }

            bool beginFrame(const Color& clear) override
            {
                NX_ASSERT(!m_inFrame);
                m_viewDrawn = false;
                if (!resize())
                {
                    return false;
                }
                m_inFrame = true;
                m_current = {};
                m_bound = {};
                m_boundTexture = {};
                m_boundArray = 0;
                m_streamed = 0;
                m_mode = Mode::None;

                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                gl.Disable(GL_SCISSOR_TEST);
                gl.DepthMask(1);
                gl.ClearColor(clear.r, clear.g, clear.b, clear.a);
                gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                gl.FrontFace(GL_CCW);
                gl.CullFace(GL_BACK);
                gl.UseProgram(m_program);
                gl.ActiveTexture(GL_TEXTURE0);
                // Last frame's vertices may still be in use: the driver is given a new store.
                gl.BindBuffer(GL_ARRAY_BUFFER, m_stream[0].buffer);
                gl.BufferData(GL_ARRAY_BUFFER, kStreamVertices * sizeof(Vertex), nullptr, GL_STREAM_DRAW);
                return true;
            }

            u32 stream(const Vertex* vertices, u32 count) override
            {
                NX_ASSERT(m_inFrame && vertices != nullptr);
                const u32 first = streamPlace(m_streamed, count);
                if (first == kStreamFull)
                {
                    return kStreamFull;
                }
                if (count == 0)
                {
                    return first;
                }
                const u32 chunk = first / kStreamVertices, within = first % kStreamVertices;
                BufferSlot& slot = m_stream[chunk];
                if (slot.buffer == 0)
                {
                    // Made the first time a frame needs it, and kept (see streamPlace).
                    slot = makeBuffer(nullptr, kStreamVertices, GL_STREAM_DRAW);
                }
                gl.BindBuffer(GL_ARRAY_BUFFER, slot.buffer);
                if (chunk != 0 && within == 0)
                {
                    // As chunk 0 at the frame's start: last frame's vertices may still be in use, so a new store.
                    gl.BufferData(GL_ARRAY_BUFFER, kStreamVertices * sizeof(Vertex), nullptr, GL_STREAM_DRAW);
                }
                gl.BufferSubData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(within * sizeof(Vertex)), static_cast<GLsizeiptr>(count * sizeof(Vertex)), vertices);
                m_streamed = first + count;
                return first;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                const PipelineDesc* pipeline = m_pipelines.get(draw.pipeline);
                const Texture handle = draw.texture ? draw.texture : m_white;
                TextureSlot* texture = m_textures.get(handle);
                const bool fits = draw.vertices ? (buffer != nullptr && drawFits(draw, buffer->count)) : streamedFits(draw, m_streamed);
                if ((draw.vertices && buffer == nullptr) || pipeline == nullptr || texture == nullptr || !fits)
                {
                    m_current.rejected++;
                    return;
                }

                use(Mode::Flat);
                if (m_bound != draw.pipeline)
                {
                    set(GL_BLEND, pipeline->blend != Blend::None);
                    blendFor(pipeline->blend);
                    // With the test off, OpenGL also stops writing depth, so writes keep it on and always pass.
                    set(GL_DEPTH_TEST, pipeline->depthTest || pipeline->depthWrite);
                    gl.DepthFunc(pipeline->depthTest ? GL_LEQUAL : GL_ALWAYS);
                    gl.DepthMask(pipeline->depthWrite);
                    set(GL_CULL_FACE, pipeline->cull == Cull::Back);
                    m_bound = draw.pipeline;
                }
                if (m_boundTexture != handle)
                {
                    gl.BindTexture(GL_TEXTURE_2D, texture->texture);
                    m_boundTexture = handle;
                }
                gl.BindSampler(0, sampling(*texture, static_cast<u32>(draw.filter), false));
                if (draw.clearStencil)
                {
                    set(GL_SCISSOR_TEST, false);
                    gl.StencilMask(0xFF);
                    gl.ClearStencil(0);
                    gl.Clear(GL_STENCIL_BUFFER_BIT);
                    set(GL_SCISSOR_TEST, true);
                }
                setScissor(draw.scissor);
                if (draw.stencil != Stencil::None)
                {
                    const bool write = draw.stencil == Stencil::Write;
                    set(GL_STENCIL_TEST, true);
                    gl.StencilMask(write ? 0xFF : 0);
                    gl.StencilFunc(write ? GL_ALWAYS : draw.stencil == Stencil::Inside ? GL_EQUAL : GL_NOTEQUAL, draw.stencilRef, 0xFF);
                    gl.StencilOp(GL_KEEP, GL_KEEP, write ? GL_REPLACE : GL_KEEP);
                    if (write)
                    {
                        gl.ColorMask(0, 0, 0, 0);
                        gl.Uniform1f(m_cut, 0.5f);
                    }
                }
                gl.UniformMatrix4fv(m_transform, 1, 0, draw.transform.m);
                const GLuint array = buffer ? buffer->array : m_stream[draw.first / kStreamVertices].array;
                if (m_boundArray != array)
                {
                    gl.BindVertexArray(array);
                    m_boundArray = array;
                }
                const EffectSlot* shading = draw.effect && draw.stencil != Stencil::Write ? m_effects.get(draw.effect) : nullptr;
                shading = shading && shading->kind == EffectKind::Drawing ? shading : nullptr;
                if (shading)
                {
                    setValues(draw.values, draw.time, {});
                    bindExtras(*shading);
                    gl.UseProgram(shading->program);
                    gl.UniformMatrix4fv(shading->transform, 1, 0, draw.transform.m);
                }
                gl.DrawArrays(pipeline->topology == Topology::Lines ? GL_LINES : GL_TRIANGLES, static_cast<GLint>(buffer ? draw.first : draw.first % kStreamVertices), static_cast<GLsizei>(draw.count));
                if (shading)
                {
                    gl.UseProgram(m_program);
                }
                if (draw.stencil != Stencil::None)
                {
                    set(GL_STENCIL_TEST, false);
                    gl.ColorMask(1, 1, 1, 1);
                    gl.Uniform1f(m_cut, 0);
                }

                m_current.draws++;
                m_current.vertices += draw.count;
            }

            // --- Meshes ---

            Mesh createMesh(const MeshVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount, bool dynamic) override
            {
                if (vertices == nullptr || indices == nullptr || vertexCount == 0 || vertexCount > 65536 || indexCount < 3)
                {
                    return {};
                }
                MeshSlot m = {};
                m.vertexCount = vertexCount;
                m.indexCount = indexCount;
                m.dynamic = dynamic;
                gl.GenVertexArrays(1, &m.array);
                gl.BindVertexArray(m.array);
                m_boundArray = m.array;
                gl.GenBuffers(1, &m.vertices);
                gl.BindBuffer(GL_ARRAY_BUFFER, m.vertices);
                gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertexCount * sizeof(MeshVertex)), vertices, dynamic ? GL_STREAM_DRAW : GL_STATIC_DRAW);
                gl.GenBuffers(1, &m.indices);
                gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.indices);
                gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indexCount * sizeof(u16)), indices, GL_STATIC_DRAW);
                const auto attribute = [&](GLuint index, GLint size, GLenum type, GLboolean normalised, size_t offset)
                {
                    gl.EnableVertexAttribArray(index);
                    gl.VertexAttribPointer(index, size, type, normalised, sizeof(MeshVertex), reinterpret_cast<const void*>(offset));
                };
                attribute(0, 3, GL_FLOAT_, 0, offsetof(MeshVertex, x));
                attribute(1, 3, GL_FLOAT_, 0, offsetof(MeshVertex, nx));
                attribute(2, 4, GL_UNSIGNED_BYTE, 1, offsetof(MeshVertex, r));
                attribute(3, 2, GL_FLOAT_, 0, offsetof(MeshVertex, u));
                const Mesh handle = ok("mesh") ? m_meshes.add(m) : Mesh();
                if (!handle)
                {
                    releaseMesh(m);
                    return {};
                }
                m_bufferBytes += vertexCount * sizeof(MeshVertex) + indexCount * sizeof(u16);
                return handle;
            }

            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 count) override
            {
                const MeshSlot* m = m_meshes.get(handle);
                if (m && m->dynamic && count <= m->vertexCount)
                {
                    gl.BindBuffer(GL_ARRAY_BUFFER, m->vertices);
                    // A new store, so as not to wait for what still draws from the old.
                    gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m->vertexCount * sizeof(MeshVertex)), nullptr, GL_STREAM_DRAW);
                    gl.BufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(count * sizeof(MeshVertex)), vertices);
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= m->vertexCount * sizeof(MeshVertex) + m->indexCount * sizeof(u16);
                    releaseMesh(*m);
                    m_meshes.remove(handle);
                    m_boundArray = 0;
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                ViewUniforms u;
                fillView(u, view, true);
                m_swarmViewProjection = u.viewProjection;
                m_swarmRight = view.right.normalized();
                m_swarmUp = view.up.normalized();
                // The sky shown in what shines: its picture, on 14, repeated round, its smaller copies for the rough.
                const TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                u.skyInfo[0] = sky ? 1.0f : 0.0f;
                u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                if (sky)
                {
                    gl.ActiveTexture(GL_TEXTURE0 + 14);
                    gl.BindTexture(GL_TEXTURE_2D, sky->texture);
                    gl.BindSampler(14, m_samplers[2]);
                    gl.ActiveTexture(GL_TEXTURE0);
                }
                m_viewSky = sky ? view.skyPicture : Texture();
                m_skyAside = false;
                // Each part of the view's lights, on 7, where there are many: read pixel by pixel.
                const TextureSlot* clusters = view.clusters ? m_textures.get(view.clusters) : nullptr;
                gl.ActiveTexture(GL_TEXTURE0 + 7);
                gl.BindTexture(GL_TEXTURE_2D, clusters ? clusters->texture : 0);
                gl.ActiveTexture(GL_TEXTURE0);
                u.clusters[0] = clusters ? 1.0f : 0.0f;
                upload(0, &u, sizeof(u));
                m_viewTime = view.time;
                fillScene(view, m_scene);
                m_viewDrawn = m_viewDrawn || m_screenTarget == 0;
                gl.Disable(GL_SCISSOR_TEST);
                gl.DepthMask(1);
                gl.Clear(GL_DEPTH_BUFFER_BIT);
                m_area = view.area;
                m_mode = Mode::None;
            }

            void drawMesh(const MeshDraw& draw) override
            {
                NX_ASSERT(m_inFrame);
                const MeshSlot* m = m_meshes.get(draw.mesh);
                const Texture handle = draw.texture ? draw.texture : m_white;
                const TextureSlot* texture = m_textures.get(handle);
                u32 count = 0;
                if (m == nullptr || texture == nullptr || !meshDrawCount(draw, m->indexCount, count))
                {
                    m_current.rejected++;
                    return;
                }
                use(m_shadowing ? Mode::Shadow : Mode::Mesh);
                ObjectUniforms u;
                fillObject(u, draw);
                upload(1, &u, sizeof(u));
                const EffectSlot* effect = draw.effect && !m_shadowing ? m_effects.get(draw.effect) : nullptr;
                effect = effect && effect->kind == EffectKind::Surface ? effect : nullptr;
                if (effect)
                {
                    const Scissor all;
                    setValues(draw.values, m_viewTime, all);
                    bindExtras(*effect);
                    gl.UseProgram(effect->program);
                }
                if (!m_shadowing)
                {
                    set(GL_BLEND, draw.blend != Blend::None);
                    blendFor(draw.blend);
                    gl.DepthMask(draw.depthWrite);
                    set(GL_CULL_FACE, draw.cull == Cull::Back && !draw.lines);
                    if (draw.lines)
                    {
                        gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE);
                    }
                    gl.BindSampler(0, sampling(*texture, draw.repeat ? 2 : 0, draw.repeat));
                    // Its material's maps, lit physically: white where it hasn't one, though the shader doesn't look.
                    if (draw.physical)
                    {
                        const Texture maps[4] = { draw.normalMap, draw.materialMap, draw.emissiveMap, draw.occlusionMap };
                        for (u32 k = 0; k < 4; k++)
                        {
                            const TextureSlot* t = maps[k] && maps[k] != m_drawing ? m_textures.get(maps[k]) : nullptr;
                            const TextureSlot* use = t ? t : m_textures.get(m_white);
                            gl.ActiveTexture(GL_TEXTURE0 + 10 + k);
                            gl.BindTexture(GL_TEXTURE_2D, use ? use->texture : 0);
                            gl.BindSampler(10 + k, sampling(*texture, draw.repeat ? 2 : 0, draw.repeat));
                        }
                        gl.ActiveTexture(GL_TEXTURE0);
                    }
                    if (m_boundTexture != handle)
                    {
                        gl.BindTexture(GL_TEXTURE_2D, texture->texture);
                        m_boundTexture = handle;
                    }
                    if (const TextureSlot* volume = draw.volume ? m_textures.get(draw.volume) : nullptr)
                    {
                        gl.ActiveTexture(GL_TEXTURE2);
                        gl.BindTexture(GL_TEXTURE_3D, volume->texture);
                        gl.BindSampler(2, m_volumeSampler);
                        gl.ActiveTexture(GL_TEXTURE0);
                    }
                    // A reflection box's picture in the sky's place, and the sky's again after it.
                    if (draw.reflection || m_skyAside)
                    {
                        if (const TextureSlot* sky = m_textures.get(draw.reflection ? draw.reflection : m_viewSky))
                        {
                            gl.ActiveTexture(GL_TEXTURE0 + 14);
                            gl.BindTexture(GL_TEXTURE_2D, sky->texture);
                            gl.BindSampler(14, m_samplers[2]);
                            gl.ActiveTexture(GL_TEXTURE0);
                        }
                        m_skyAside = static_cast<bool>(draw.reflection);
                    }
                }
                if (m_boundArray != m->array)
                {
                    gl.BindVertexArray(m->array);
                    m_boundArray = m->array;
                }
                if (m_copies && !effect)
                {
                    // Many at once: each copy's world and tint from a buffer of their own, a step for each.
                    gl.BindBuffer(GL_ARRAY_BUFFER, m_copyBuffer);
                    gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_copyCount * sizeof(MeshCopy)), m_copies, GL_STREAM_DRAW);
                    for (GLuint k = 0; k < 5; k++)
                    {
                        gl.EnableVertexAttribArray(4 + k);
                        gl.VertexAttribPointer(4 + k, 4, GL_FLOAT_, 0, sizeof(MeshCopy), reinterpret_cast<const void*>(static_cast<size_t>(k) * 16));
                        gl.VertexAttribDivisor(4 + k, 1);
                    }
                    gl.UseProgram(m_programs[m_shadowing ? kShadowCopies : kMeshCopies]);
                    gl.DrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(count), GL_UNSIGNED_SHORT, reinterpret_cast<const void*>(static_cast<size_t>(draw.first) * sizeof(u16)), static_cast<GLsizei>(m_copyCount));
                    for (GLuint k = 0; k < 5; k++)
                    {
                        gl.DisableVertexAttribArray(4 + k);
                    }
                    gl.UseProgram(m_programs[m_shadowing ? kShadow : kMesh]);
                    if (draw.lines && !m_shadowing)
                    {
                        gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
                    }
                    m_current.draws++;
                    m_current.triangles += count / 3 * m_copyCount;
                    return;
                }
                if (draw.tessellate > 0 && m_tessProgram && !m_shadowing && !effect)
                {
                    // Cut into more as it is drawn: each triangle a patch of three, with its height map on unit 15.
                    const TextureSlot* heights = draw.heightMap ? m_textures.get(draw.heightMap) : nullptr;
                    heights = heights ? heights : m_textures.get(m_white);
                    gl.ActiveTexture(GL_TEXTURE0 + 15);
                    gl.BindTexture(GL_TEXTURE_2D, heights ? heights->texture : 0);
                    gl.BindSampler(15, m_samplers[2]);
                    gl.ActiveTexture(GL_TEXTURE0);
                    gl.UseProgram(m_tessProgram);
                    gl.PatchParameteri(GL_PATCH_VERTICES, 3);
                    gl.DrawElements(GL_PATCHES, static_cast<GLsizei>(count), GL_UNSIGNED_SHORT, reinterpret_cast<const void*>(static_cast<size_t>(draw.first) * sizeof(u16)));
                    gl.UseProgram(m_programs[kMesh]);
                }
                else
                {
                    gl.DrawElements(GL_TRIANGLES, static_cast<GLsizei>(count), GL_UNSIGNED_SHORT, reinterpret_cast<const void*>(static_cast<size_t>(draw.first) * sizeof(u16)));
                }
                if (draw.lines && !m_shadowing)
                {
                    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
                }
                if (effect)
                {
                    gl.UseProgram(m_programs[kMesh]);
                }
                m_current.draws++;
                m_current.triangles += count / 3;
            }

            void drawCopies(const MeshDraw& draw, const MeshCopy* copies, u32 count) override
            {
                const EffectSlot* effect = draw.effect ? m_effects.get(draw.effect) : nullptr;
                if (count == 0)
                {
                    return;
                }
                if (effect || m_programs[kMeshCopies] == 0)
                {
                    Device::drawCopies(draw, copies, count);
                    return;
                }
                m_copies = copies;
                m_copyCount = count;
                drawMesh(draw);
                m_copies = nullptr;
                m_copyCount = 0;
            }

            bool copiesAtOnce() const override { return m_programs[kMeshCopies] != 0; }
            bool hazes() const override { return true; }
            bool reflectionBoxes() const override { return true; }
            bool tessellates() const override { return m_tessProgram != 0; }
            u32 lightsPerMesh() const override { return 8; }

            bool drawSky() override
            {
                screen(m_programs[kSky], false);
                return true;
            }

            bool drawField(const Field& field) override
            {
                FieldUniforms u;
                fillField(u, field);
                upload(2, &u, sizeof(u));
                screen(m_programs[kField], true);
                return true;
            }

            u32 shadowLayers() const override { return 3; }
            bool pointShadows() const override { return true; }
            u32 viewLights() const override { return kLights; }
            u32 shadowTiles() const override { return kShadowTiles; }

            bool beginShadows(const Mat4& sunViewProjection, u32 layer) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                if (layer >= 9 + kShadowTiles)
                {
                    return false;
                }
                // Layers 3 to 8 are the faces of a light all round, each a quarter of the fourth and fifth; from 9, more
                // lights' tiles, each a sixteenth of the sixth.
                const u32 face = layer >= 3 && layer < 9 ? layer - 3 : 0;
                const u32 tile = layer >= 9 ? layer - 9 : 0;
                m_shadowTile = layer >= 9 ? static_cast<int>(tile) : layer >= 3 ? static_cast<int>(face % 4) : -1;
                m_shadowSplit = layer >= 9 ? 4 : 2;
                const bool clear = layer < 3 || (layer < 9 && face % 4 == 0) || (layer >= 9 && tile == 0);
                layer = layer >= 9 ? 5 : layer >= 3 ? 3 + face / 4 : layer;
                m_shadowing = true;
                m_mode = Mode::None;
                ViewUniforms u;
                memset(static_cast<void*>(&u), 0, sizeof(u));
                u.viewProjection = sunViewProjection;
                upload(0, &u, sizeof(u));
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_shadowTarget);
                gl.FramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_shadowMap, 0, static_cast<GLint>(layer));
                gl.Disable(GL_SCISSOR_TEST);
                gl.DepthMask(1);
                if (clear)
                {
                    gl.Clear(GL_DEPTH_BUFFER_BIT);
                }
                return true;
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadowing);
                m_shadowing = false;
                m_mode = Mode::None;
                gl.Disable(GL_POLYGON_OFFSET_FILL);
                if (kDepthClamp)
                {
                    gl.Disable(GL_DEPTH_CLAMP);
                }
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
            }

            Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize) override
            {
                using namespace shaders;
                EffectSlot slot = {};
                slot.kind = kind;
                if (kind == EffectKind::Drawing)
                {
                    const char* vertex[1] = { kVertexShader };
                    const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kDrawingStart, "\n#line 1\n", source, kDrawingMain };
                    slot.program = effectProgram(vertex, 1, fragment, 6, error, errorSize);
                    slot.transform = slot.program ? gl.GetUniformLocation(slot.program, "transform") : -1;
                }
                else if (kind == EffectKind::Picture)
                {
                    const char* vertex[2] = { kMeshCommon, kScreenVertex };
                    const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kEffectPictureStart, "\n#line 1\n", source, kEffectPictureMain };
                    slot.program = effectProgram(vertex, 2, fragment, 6, error, errorSize);
                }
                else
                {
                    const char* vertex[6] = { kMeshCommon, kEffectGlslWords, kEffectVertexStart, "\n#line 1\n", source, kEffectVertexMain };
                    const char* fragment[8] = { kMeshCommon, kShade, kMeshFinish, kEffectGlslWords, kEffectSurfaceStart, "\n#line 1\n", source, kEffectSurfaceMain };
                    slot.program = effectProgram(vertex, 6, fragment, 8, error, errorSize);
                }
                const Effect effect = slot.program ? m_effects.add(slot) : Effect();
                if (!effect && slot.program)
                {
                    gl.DeleteProgram(slot.program);
                }
                m_mode = Mode::None;
                return effect;
            }

            void setEffectTextures(Effect handle, Texture first, Texture second) override
            {
                if (EffectSlot* slot = m_effects.get(handle))
                {
                    slot->extras[0] = first;
                    slot->extras[1] = second;
                }
            }

            // An effect's two pictures more, on units 5 and 6, repeated; white where it has none.
            void bindExtras(const EffectSlot& slot)
            {
                if (m_extraSampler == 0)
                {
                    gl.GenSamplers(1, &m_extraSampler);
                    gl.SamplerParameteri(m_extraSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    gl.SamplerParameteri(m_extraSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    gl.SamplerParameteri(m_extraSampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
                    gl.SamplerParameteri(m_extraSampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
                }
                for (u32 i = 0; i < 2; i++)
                {
                    const TextureSlot* t = m_textures.get(slot.extras[i]);
                    const TextureSlot* white = m_textures.get(m_white);
                    gl.ActiveTexture(GL_TEXTURE0 + 5 + i);
                    gl.BindTexture(GL_TEXTURE_2D, t && slot.extras[i] != m_drawing ? t->texture : white ? white->texture : 0);
                    gl.BindSampler(5 + i, m_extraSampler);
                }
                gl.ActiveTexture(GL_TEXTURE0);
            }

            void setTextureSampling(Texture handle, Wrap wrap, u32 anisotropy) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    t->wrap = wrap;
                    t->anisotropy = static_cast<u8>(anisotropy > 16 ? 16 : anisotropy);
                }
            }

            // How a texture is read: as one of the usual three (2 is for meshes, with smaller copies further away),
            // unless it has asked otherwise.
            GLuint sampling(const TextureSlot& t, u32 kind, bool repeat)
            {
                if (t.wrap == Wrap::Usual && t.anisotropy == 0)
                {
                    return m_samplers[kind];
                }
                const Wrap wrap = wrapOf(t.wrap, repeat);
                const u32 level = kind == static_cast<u32>(Filter::Nearest) ? 0 : slantLevel(t.anisotropy ? t.anisotropy : 1);
                GLuint& made = m_sampling[kind][static_cast<u32>(wrap) - 1][level];
                if (made == 0)
                {
                    gl.GenSamplers(1, &made);
                    const GLint filter = kind == static_cast<u32>(Filter::Nearest) ? GL_NEAREST : GL_LINEAR;
                    const GLint address = wrap == Wrap::Repeat ? GL_REPEAT : wrap == Wrap::Mirror ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
                    gl.SamplerParameteri(made, GL_TEXTURE_MIN_FILTER, kind == 2 ? static_cast<GLint>(GL_LINEAR_MIPMAP_LINEAR) : filter);
                    gl.SamplerParameteri(made, GL_TEXTURE_MAG_FILTER, filter);
                    gl.SamplerParameteri(made, GL_TEXTURE_WRAP_S, address);
                    gl.SamplerParameteri(made, GL_TEXTURE_WRAP_T, address);
                    gl.SamplerParameteri(made, GL_TEXTURE_WRAP_R, address);
                    if (level && m_slantMost > 1)
                    {
                        const GLfloat most = static_cast<GLfloat>(1u << level);
                        gl.SamplerParameterf(made, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, most < m_slantMost ? most : m_slantMost);
                    }
                }
                return made;
            }

            void destroyEffect(Effect handle) override
            {
                if (EffectSlot* slot = m_effects.get(handle))
                {
                    gl.DeleteProgram(slot->program);
                    m_effects.remove(handle);
                }
            }

            bool applyEffect(Effect handle, const float (&values)[kEffectValues], float time, const Scissor& area) override
            {
                const EffectSlot* slot = m_effects.get(handle);
                if (!readable() || slot == nullptr || slot->kind != EffectKind::Picture || !copyTargets())
                {
                    return false;
                }
                copyPicture();
                setValues(values, time, area);
                seeDepth(0);
                bindExtras(*slot);
                pass(slot->program, m_copy, m_target, area, m_width, m_height, false);
                return true;
            }

            bool blur(float pixels, const Scissor& area) override
            {
                if (!readable() || pixels <= 0 || !copyTargets())
                {
                    return false;
                }
                copyPicture();
                // Halved until a pixel there is about as wide as the blur, then back.
                const u32 levels = blurLevels(pixels, m_height);
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height)
                {
                    float values[kEffectValues] = { what, 0, 1, 0, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height) };
                    setValues(values, 0, all);
                };
                for (u32 i = 0; i < levels; i++)
                {
                    step(1, i == 0 ? m_width : m_blurs[i - 1].width, i == 0 ? m_height : m_blurs[i - 1].height);
                    pass(m_blurProgram, i == 0 ? m_copy : m_blurs[i - 1].texture, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                }
                for (u32 i = levels - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height);
                    pass(m_blurProgram, m_blurs[i].texture, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, false);
                }
                step(2, m_blurs[0].width, m_blurs[0].height);
                pass(m_blurProgram, m_blurs[0].texture, m_target, all, m_width, m_height, false, area);
                return true;
            }

            bool seesDepth() const override { return true; }

            bool spaceLook(const SpaceLook& look, const Scissor& area) override
            {
                if (!readable() || !m_viewDrawn || !copyTargets() || !workTargets())
                {
                    return false;
                }
                const float scale = static_cast<float>(m_height) / 720.0f;
                const auto run = [&](u32 which, const float (&values)[kEffectValues], GLuint extra)
                {
                    copyPicture();
                    setValues(values, 0, area);
                    seeDepth(extra);
                    pass(m_spacePrograms[which], m_copy, m_target, area, m_width, m_height, false);
                };
                // Light under skin, across and then up: the second gives skin its alpha back.
                if (look.scatter > 0)
                {
                    const float across[kEffectValues] = { look.scatter, look.scatterWidth, 1, 0, 0 };
                    const float up[kEffectValues] = { look.scatter, look.scatterWidth, 0, 1, 1 };
                    run(6, across, 0);
                    run(6, up, 0);
                }
                if (look.occlusion > 0)
                {
                    const float values[kEffectValues] = { look.occlusion, look.occlusionRadius };
                    copyPicture();
                    setValues(values, 0, area);
                    seeDepth(0);
                    pass(m_spacePrograms[0], m_copy, m_work.target, area, m_width, m_height, false);
                    run(1, values, m_work.texture);
                }
                if (look.reflections > 0)
                {
                    float values[kEffectValues];
                    look.reflectValues(values);
                    run(2, values, 0);
                }
                if (look.focus > 0 && look.focusBlur > 0)
                {
                    const float values[kEffectValues] = { look.focus, look.focusDepth, look.focusFalloff, look.focusBlur * scale, look.bokeh };
                    run(3, values, 0);
                }
                if (look.exposure > 0)
                {
                    // How bright it is, a little of the way there each frame; all of the way the first.
                    const float measure[kEffectValues] = { m_metered ? look.exposureAdapt : 1.0f };
                    copyPicture();
                    setValues(measure, 0, area);
                    pass(m_spacePrograms[4], m_copy, m_meter.target, {}, 1, 1, false, {}, true);
                    m_metered = true;
                    const float values[kEffectValues] = { 0, look.exposure, look.exposureRange > 1 ? look.exposureRange : 1 };
                    run(5, values, m_meter.texture);
                }
                else
                {
                    m_metered = false;
                }
                return true;
            }

            // The programs for spaceLook, a picture as big as the screen for occlusion, one pixel for how bright it is, and
            // a copy of how far away each pixel is: what is drawn into can't be read too.
            bool workTargets()
            {
                if (m_workFine || m_workTried)
                {
                    return m_workFine;
                }
                m_workTried = true;
                static const char* const kEntries[] = { "occlusionPs", "occludePs", "reflectPs", "focusPs", "meterPs", "exposePs", "scatterPs" };
                for (u32 i = 0; i < 7 && m_spacePrograms[6] == 0; i++)
                {
                    if (m_spacePrograms[i])
                    {
                        continue;
                    }
                    char error[512];
                    std::string main = std::string("\nvoid main() { result = ") + kEntries[i] + "(at); }\n";
                    const char* vertex[2] = { shaders::kMeshCommon, shaders::kScreenVertex };
                    const char* fragment[4] = { "#version 330 core\n", shaders::kEffectGlslWords, shaders::kSpaceGlsl, main.c_str() };
                    m_spacePrograms[i] = effectProgram(vertex, 2, fragment, 4, error, sizeof(error));
                    if (m_spacePrograms[i] == 0)
                    {
                        NX_ERROR("opengl: %s: %s", kEntries[i], error);
                        return false;
                    }
                }
                m_workFine = makeTarget(m_work.texture, m_work.target, GL_RGBA8, GL_UNSIGNED_BYTE, m_width, m_height) &&
                             makeTarget(m_meter.texture, m_meter.target, GL_RGBA16F, GL_FLOAT_, 1, 1) && depthCopy();
                return m_workFine;
            }

            bool depthCopy()
            {
                if (m_depthCopy)
                {
                    return true;
                }
                gl.GenTextures(1, &m_depthCopy);
                gl.BindTexture(GL_TEXTURE_2D, m_depthCopy);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height), 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
                gl.GenFramebuffers(1, &m_depthCopyTarget);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_depthCopyTarget);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, m_depthCopy, 0);
                const bool fine = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_boundTexture = {};
                return fine;
            }

            // Effects see how far away each pixel is, from a copy, and perhaps a picture of their own.
            void seeDepth(GLuint extra)
            {
                if (m_viewDrawn && (m_depthCopy || depthCopy()))
                {
                    gl.Disable(GL_SCISSOR_TEST);
                    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_depthCopyTarget);
                    const GLint width = static_cast<GLint>(m_width), height = static_cast<GLint>(m_height);
                    gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                }
                const GLuint nearest = m_samplers[static_cast<u32>(Filter::Nearest)];
                gl.ActiveTexture(GL_TEXTURE0 + 3);
                gl.BindTexture(GL_TEXTURE_2D, m_viewDrawn ? m_depthCopy : 0);
                gl.BindSampler(3, nearest);
                gl.ActiveTexture(GL_TEXTURE0 + 4);
                gl.BindTexture(GL_TEXTURE_2D, extra);
                gl.BindSampler(4, nearest);
                gl.ActiveTexture(GL_TEXTURE0);
                m_boundTexture = {};
            }

            bool floatPictures() const override { return true; }

            bool beginHdr() override
            {
                if (!readable() || m_hdrOn || !copyTargets())
                {
                    return false;
                }
                if (m_tonemapProgram == 0)
                {
                    char error[256];
                    const char* vertex[2] = { shaders::kMeshCommon, shaders::kScreenVertex };
                    const char* fragment[2] = { "#version 330 core\n", shaders::kTonemapFragment };
                    m_tonemapProgram = effectProgram(vertex, 2, fragment, 2, error, sizeof(error));
                    if (m_tonemapProgram == 0)
                    {
                        NX_ERROR("opengl: tone: %s", error);
                        return false;
                    }
                }
                if (m_hdrTarget == 0)
                {
                    // Float colour, and the screen's own depth.
                    const bool fine = makeTarget(m_hdrColor, m_hdrTarget, GL_RGBA16F, GL_FLOAT_, m_width, m_height);
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m_hdrTarget);
                    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_depth);
                    const bool complete = fine && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                    if (!complete)
                    {
                        gl.DeleteFramebuffers(1, &m_hdrTarget);
                        gl.DeleteTextures(1, &m_hdrColor);
                        m_hdrTarget = m_hdrColor = 0;
                        return false;
                    }
                }
                // What the screen has so far, under what is drawn now.
                gl.Disable(GL_SCISSOR_TEST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_hdrTarget);
                const GLint w = static_cast<GLint>(m_width), h = static_cast<GLint>(m_height);
                gl.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                m_hdrWas = m_target;
                m_target = m_hdrTarget;
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_hdrOn = true;
                return true;
            }

            void endHdr(const Hdr& hdr, const Scissor& area) override
            {
                if (!m_hdrOn)
                {
                    return;
                }
                endSmooth({});
                m_hdrOn = false;
                const Scissor all;
                if (hdr.bloom > 0)
                {
                    const auto step = [&](float what, u32 width, u32 height, float strength)
                    {
                        float values[kEffectValues] = { what, hdr.threshold, strength, 0, hdr.spread / static_cast<float>(width), hdr.spread / static_cast<float>(height) };
                        setValues(values, 0, all);
                    };
                    for (u32 i = 0; i < kBlurs; i++)
                    {
                        step(i == 0 ? 0.0f : 1.0f, i == 0 ? m_width : m_blurs[i - 1].width, i == 0 ? m_height : m_blurs[i - 1].height, 1);
                        pass(m_blurProgram, i == 0 ? m_hdrColor : m_blurs[i - 1].texture, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                    }
                    for (u32 i = kBlurs - 1; i > 0; i--)
                    {
                        step(2, m_blurs[i].width, m_blurs[i].height, 0.8f);
                        pass(m_blurProgram, m_blurs[i].texture, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, true);
                    }
                    step(2, m_blurs[0].width, m_blurs[0].height, hdr.bloom * 0.5f);
                    pass(m_blurProgram, m_blurs[0].texture, m_hdrTarget, all, m_width, m_height, true, area);
                }
                m_target = m_hdrWas;
                const float values[kEffectValues] = { hdr.exposure > 0 ? hdr.exposure : 1 };
                setValues(values, 0, all);
                pass(m_tonemapProgram, m_hdrColor, m_target, all, m_width, m_height, false, area);
            }

            // --- Particles on the GPU ---

            SwarmSlot* swarmOf(Swarm handle)
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? &m_swarmSlots[handle.value - 1] : nullptr;
            }

            bool swarmPrograms()
            {
                if (m_swarmTried)
                {
                    return m_swarmPrograms[2] != 0;
                }
                m_swarmTried = true;
                char error[256];
                const char* stepVertex[2] = { shaders::kSwarmCommon, shaders::kScreenVertex };
                const char* stepFragment[2] = { shaders::kSwarmCommon, shaders::kSwarmStepFragment };
                const char* freshVertex[2] = { shaders::kSwarmCommon, shaders::kSwarmFreshVertex };
                const char* freshFragment[2] = { shaders::kSwarmCommon, shaders::kSwarmFreshFragment };
                const char* drawVertex[2] = { shaders::kSwarmCommon, shaders::kSwarmVertex };
                const char* drawFragment[2] = { shaders::kSwarmCommon, shaders::kSwarmFragment };
                const char* const* parts[3][2] = { { stepVertex, stepFragment }, { freshVertex, freshFragment }, { drawVertex, drawFragment } };
                for (u32 i = 0; i < 3; i++)
                {
                    m_swarmPrograms[i] = effectProgram(parts[i][0], 2, parts[i][1], 2, error, sizeof(error));
                    if (m_swarmPrograms[i] == 0)
                    {
                        NX_ERROR("opengl: particles: %s", error);
                        return false;
                    }
                    const GLuint block = gl.GetUniformBlockIndex(m_swarmPrograms[i], "Swarm");
                    if (block != 0xFFFFFFFFu)
                    {
                        gl.UniformBlockBinding(m_swarmPrograms[i], block, 4);
                    }
                    gl.UseProgram(m_swarmPrograms[i]);
                    const char* const names[3] = { "places", "speeds", "picture" };
                    for (int k = 0; k < 3; k++)
                    {
                        const GLint at = gl.GetUniformLocation(m_swarmPrograms[i], names[k]);
                        if (at >= 0)
                        {
                            gl.Uniform1i(at, k == 2 ? 5 : k);
                        }
                    }
                }
                gl.GenBuffers(1, &m_swarmBlock);
                gl.BindBuffer(GL_UNIFORM_BUFFER, m_swarmBlock);
                gl.BufferData(GL_UNIFORM_BUFFER, sizeof(SwarmUniforms), nullptr, GL_DYNAMIC_DRAW);
                gl.GenBuffers(1, &m_swarmFresh);
                gl.BindBuffer(GL_ARRAY_BUFFER, m_swarmFresh);
                gl.BufferData(GL_ARRAY_BUFFER, kFreshMost * sizeof(SwarmStart), nullptr, GL_STREAM_DRAW);
                gl.GenVertexArrays(1, &m_swarmArray);
                gl.BindVertexArray(m_swarmArray);
                gl.EnableVertexAttribArray(0);
                gl.EnableVertexAttribArray(1);
                gl.VertexAttribPointer(0, 4, GL_FLOAT_, 0, sizeof(SwarmStart), nullptr);
                gl.VertexAttribPointer(1, 4, GL_FLOAT_, 0, sizeof(SwarmStart), reinterpret_cast<const void*>(16));
                gl.BindVertexArray(m_empty);
                m_boundArray = m_empty;
                return true;
            }

            Swarm createSwarm(u32 most) override
            {
                Swarm handle;
                u32 slot = 0;
                while (slot < kSwarms && m_swarmSlots[slot].used)
                {
                    slot++;
                }
                if (slot == kSwarms || !swarmPrograms())
                {
                    return handle;
                }
                SwarmSlot& s = m_swarmSlots[slot];
                s = {};
                s.side = swarmSide(most);
                bool fine = true;
                const GLenum both[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
                for (u32 i = 0; i < 2 && fine; i++)
                {
                    gl.GenFramebuffers(1, &s.target[i]);
                    gl.BindFramebuffer(GL_FRAMEBUFFER, s.target[i]);
                    for (u32 k = 0; k < 2; k++)
                    {
                        gl.GenTextures(1, &s.texture[i][k]);
                        gl.BindTexture(GL_TEXTURE_2D, s.texture[i][k]);
                        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, static_cast<GLsizei>(s.side), static_cast<GLsizei>(s.side), 0, GL_RGBA, GL_FLOAT_, nullptr);
                        gl.FramebufferTexture2D(GL_FRAMEBUFFER, both[k], GL_TEXTURE_2D, s.texture[i][k], 0);
                    }
                    gl.DrawBuffers(2, both);
                    fine = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                    if (fine)
                    {
                        // None alive: no age, no life.
                        gl.Disable(GL_SCISSOR_TEST);
                        gl.ClearColor(0, 0, 0, 0);
                        gl.Clear(GL_COLOR_BUFFER_BIT);
                    }
                }
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_boundTexture = {};
                s.used = true;
                handle.value = slot + 1;
                if (!fine)
                {
                    destroySwarm(handle);
                    return {};
                }
                return handle;
            }

            void destroySwarm(Swarm handle) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr)
                {
                    return;
                }
                gl.DeleteFramebuffers(2, s->target);
                gl.DeleteTextures(4, &s->texture[0][0]);
                *s = {};
            }

            u32 swarmSize(Swarm handle) const override
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? m_swarmSlots[handle.value - 1].side * m_swarmSlots[handle.value - 1].side : 0;
            }

            void swarmValues(const SwarmSlot& s, const SwarmLook& look, float seconds, float time)
            {
                const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                SwarmUniforms u;
                fillSwarm(u, m_swarmViewProjection, m_swarmRight, m_swarmUp, look, picture != nullptr, seconds, time, s.side, s.next);
                gl.BindBuffer(GL_UNIFORM_BUFFER, m_swarmBlock);
                gl.BufferData(GL_UNIFORM_BUFFER, sizeof(u), &u, GL_DYNAMIC_DRAW);
                gl.BindBufferBase(GL_UNIFORM_BUFFER, 4, m_swarmBlock);
            }

            void bindState(const SwarmSlot& s, u32 which)
            {
                for (u32 k = 0; k < 2; k++)
                {
                    gl.ActiveTexture(GL_TEXTURE0 + k);
                    gl.BindTexture(GL_TEXTURE_2D, s.texture[which][k]);
                    gl.BindSampler(k, 0);
                }
                gl.ActiveTexture(GL_TEXTURE0);
            }

            void stepSwarm(Swarm handle, const SwarmLook& look, const SwarmStart* fresh, u32 count, float seconds, float time) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr || !m_inFrame || m_shadowing)
                {
                    return;
                }
                swarmValues(*s, look, seconds, time);
                const u32 other = 1 - s->current;
                use(Mode::None);
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                gl.BindFramebuffer(GL_FRAMEBUFFER, s->target[other]);
                gl.Viewport(0, 0, static_cast<GLsizei>(s->side), static_cast<GLsizei>(s->side));
                gl.Disable(GL_SCISSOR_TEST);
                gl.Disable(GL_DEPTH_TEST);
                gl.Disable(GL_CULL_FACE);
                gl.Disable(GL_BLEND);
                gl.DepthMask(0);
                // On, from the one to the other.
                gl.UseProgram(m_swarmPrograms[0]);
                bindState(*s, s->current);
                gl.BindVertexArray(m_empty);
                gl.DrawArrays(GL_TRIANGLES, 0, 3);
                // Those that are new, after the newest, in place of the oldest.
                count = count < kFreshMost ? count : kFreshMost;
                count = count < s->side * s->side ? count : s->side * s->side;
                if (fresh && count)
                {
                    gl.BindBuffer(GL_ARRAY_BUFFER, m_swarmFresh);
                    gl.BufferData(GL_ARRAY_BUFFER, kFreshMost * sizeof(SwarmStart), nullptr, GL_STREAM_DRAW);
                    gl.BufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(count * sizeof(SwarmStart)), fresh);
                    gl.UseProgram(m_swarmPrograms[1]);
                    gl.BindVertexArray(m_swarmArray);
                    gl.DrawArrays(GL_POINTS, 0, static_cast<GLsizei>(count));
                    s->next = (s->next + count) % (s->side * s->side);
                }
                for (u32 k = 0; k < 2; k++)
                {
                    gl.ActiveTexture(GL_TEXTURE0 + k);
                    gl.BindTexture(GL_TEXTURE_2D, 0);
                }
                gl.ActiveTexture(GL_TEXTURE0);
                gl.BindVertexArray(m_empty);
                m_boundArray = m_empty;
                s->current = other;
                gl.DepthMask(1);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                m_current.draws += 2;
            }

            void drawSwarm(Swarm handle, const SwarmLook& look) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr || !m_inFrame)
                {
                    return;
                }
                use(Mode::Mesh);
                swarmValues(*s, look, 0, 0);
                gl.UseProgram(m_swarmPrograms[2]);
                bindState(*s, s->current);
                const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                if (picture)
                {
                    gl.ActiveTexture(GL_TEXTURE0 + 5);
                    gl.BindTexture(GL_TEXTURE_2D, picture->texture);
                    gl.BindSampler(5, m_samplers[0]);
                    gl.ActiveTexture(GL_TEXTURE0);
                }
                set(GL_BLEND, look.blend != Blend::None);
                blendFor(look.blend);
                gl.Enable(GL_DEPTH_TEST);
                gl.DepthFunc(GL_LEQUAL);
                gl.DepthMask(0);
                gl.Disable(GL_CULL_FACE);
                gl.BindVertexArray(m_empty);
                m_boundArray = m_empty;
                gl.DrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(s->side * s->side * 6));
                gl.DepthMask(1);
                for (u32 k = 0; k < 2; k++)
                {
                    gl.ActiveTexture(GL_TEXTURE0 + k);
                    gl.BindTexture(GL_TEXTURE_2D, 0);
                }
                gl.ActiveTexture(GL_TEXTURE0);
                // Whatever is drawn next sets itself up again.
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                m_current.draws++;
            }

            bool bloom(const Bloom& bloom, const Scissor& area) override
            {
                if (!readable() || bloom.strength <= 0 || !copyTargets())
                {
                    return false;
                }
                copyPicture();
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height, float strength)
                {
                    float values[kEffectValues] = { what, bloom.threshold, strength, 0, bloom.spread / static_cast<float>(width), bloom.spread / static_cast<float>(height) };
                    setValues(values, 0, all);
                };
                for (u32 i = 0; i < kBlurs; i++)
                {
                    step(i == 0 ? 0.0f : 1.0f, i == 0 ? m_width : m_blurs[i - 1].width, i == 0 ? m_height : m_blurs[i - 1].height, 1);
                    pass(m_blurProgram, i == 0 ? m_copy : m_blurs[i - 1].texture, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                }
                for (u32 i = kBlurs - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height, 0.8f);
                    pass(m_blurProgram, m_blurs[i].texture, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, true);
                }
                step(2, m_blurs[0].width, m_blurs[0].height, bloom.strength * 0.5f);
                pass(m_blurProgram, m_blurs[0].texture, m_target, all, m_width, m_height, true, area);
                return true;
            }

            bool grade(Texture table, float strength, const Scissor& area) override
            {
                const TextureSlot* t = m_textures.get(table);
                if (!readable() || t == nullptr || !copyTargets())
                {
                    return false;
                }
                if (m_gradeProgram == 0)
                {
                    char error[256];
                    const char* vertex[2] = { shaders::kMeshCommon, shaders::kScreenVertex };
                    const char* fragment[2] = { "#version 330 core\n", shaders::kGradeFragment };
                    m_gradeProgram = effectProgram(vertex, 2, fragment, 2, error, sizeof(error));
                    if (m_gradeProgram == 0)
                    {
                        NX_ERROR("opengl: grade: %s", error);
                        return false;
                    }
                }
                copyPicture();
                const float values[kEffectValues] = { strength, static_cast<float>(t->info.width) };
                setValues(values, 0, {});
                gl.ActiveTexture(GL_TEXTURE2);
                gl.BindTexture(GL_TEXTURE_3D, t->texture);
                gl.BindSampler(2, m_samplers[0]);
                gl.ActiveTexture(GL_TEXTURE0);
                pass(m_gradeProgram, m_copy, m_target, {}, m_width, m_height, false, area);
                return true;
            }

            bool beginSmooth(u32 samples) override
            {
                // On the screen, over what it has so far; in a picture, over what that has, with buffers of its size.
                const bool inPicture = m_screenTarget != 0;
                TextureSlot* picture = inPicture ? m_textures.get(m_drawing) : nullptr;
                if (!m_inFrame || m_smoothing || (inPicture ? picture == nullptr : !copyTargets()))
                {
                    return false;
                }
                Smooth& m = m_smooths[inPicture ? 1 : 0];
                const bool bright = !inPicture && m_hdrOn;
                if (m.tried && (m.width != m_width || m.height != m_height || m.samples != samples || m.bright != bright))
                {
                    releaseSmooth(m);
                }
                if (m.target == 0)
                {
                    if (m.tried)
                    {
                        return false;
                    }
                    m.tried = true;
                    m.width = m_width;
                    m.height = m_height;
                    m.samples = samples;
                    m.bright = bright;
                    if (m_copyProgram == 0)
                    {
                        char error[256];
                        const char* vertex[2] = { shaders::kMeshCommon, shaders::kScreenVertex };
                        const char* fragment[2] = { "#version 330 core\n", shaders::kCopyFragment };
                        m_copyProgram = effectProgram(vertex, 2, fragment, 2, error, sizeof(error));
                        if (m_copyProgram == 0)
                        {
                            NX_ERROR("opengl: copy: %s", error);
                            return false;
                        }
                    }
                    const GLsizei w = static_cast<GLsizei>(m_width), h = static_cast<GLsizei>(m_height), n = static_cast<GLsizei>(samples);
                    gl.GenRenderbuffers(1, &m.color);
                    gl.BindRenderbuffer(GL_RENDERBUFFER, m.color);
                    gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, n, bright ? GL_RGBA16F : GL_RGBA8, w, h);
                    gl.GenRenderbuffers(1, &m.depth);
                    gl.BindRenderbuffer(GL_RENDERBUFFER, m.depth);
                    gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, n, GL_DEPTH24_STENCIL8, w, h);
                    gl.GenFramebuffers(1, &m.target);
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m.target);
                    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m.color);
                    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m.depth);
                    const bool fine = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                    gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                    if (!fine)
                    {
                        releaseSmooth(m);
                        m.tried = true;   // not again at this size
                        m.width = m_width;
                        m.height = m_height;
                        m.samples = samples;
                        m.bright = bright;
                        return false;
                    }
                }
                // What is there so far, under what is drawn now: drawn, as a blit can't go into many samples.
                if (inPicture)
                {
                    pass(m_copyProgram, picture->drawn, m.target, {}, m_width, m_height, false);
                }
                else if (bright)
                {
                    pass(m_copyProgram, m_hdrColor, m.target, {}, m_width, m_height, false);
                }
                else
                {
                    copyPicture();
                    pass(m_copyProgram, m_copy, m.target, {}, m_width, m_height, false);
                }
                gl.BindFramebuffer(GL_FRAMEBUFFER, m.target);
                gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                gl.Disable(GL_SCISSOR_TEST);
                gl.DepthMask(1);
                gl.Clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                m_smoothWas = m_target;
                m_target = m.target;
                m_smoothing = &m;
                return true;
            }

            void endSmooth(const Scissor&) override
            {
                if (!m_smoothing)
                {
                    return;
                }
                const GLuint from = m_smoothing->target;
                m_smoothing = nullptr;
                m_target = m_smoothWas;
                // The samples come to one a pixel: what is outside the view was copied in, and comes back the same.
                gl.Disable(GL_SCISSOR_TEST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, from);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_target);
                const GLint w = static_cast<GLint>(m_width), h = static_cast<GLint>(m_height);
                gl.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                use(Mode::None);
                m_mode = Mode::None;
            }

            void endFrame() override
            {
                NX_ASSERT(m_inFrame);
                endSmooth({});
                endHdr({}, {});
                endTarget();
                m_inFrame = false;
                gl.Disable(GL_SCISSOR_TEST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                const GLint width = static_cast<GLint>(m_width);
                const GLint height = static_cast<GLint>(m_height);
                gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                m_window->swap(m_window->user);
                m_last = m_current;
                ok("frame");
            }

            bool capture(u8* pixels, size_t bytes) override
            {
                const size_t row = static_cast<size_t>(m_width) * 4;
                if (pixels == nullptr || bytes < row * m_height || m_inFrame || m_target == 0)
                {
                    return false;
                }
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
                // OpenGL's first row is the bottom one.
                for (u32 y = 0; y < m_height; y++)
                {
                    gl.ReadPixels(0, static_cast<GLint>(m_height - 1 - y), static_cast<GLsizei>(m_width), 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels + y * row);
                }
                return ok("capture");
            }

            Stats stats() const override
            {
                Stats s = m_last;
                s.bufferBytes = m_bufferBytes;
                s.textureBytes = m_textureBytes;
                return s;
            }

        private:
            // Whether what was just done went well: every error waiting is taken, so that none is left for the next, and
            // only the first hundred are written to the log.
            bool ok(const char* what)
            {
                bool fine = true;
                for (GLenum error = gl.GetError(); error; error = gl.GetError())
                {
                    if (m_errors < 100)
                    {
                        NX_ERROR("opengl: %s failed (0x%04x)", what, error);
                        m_errors++;
                    }
                    fine = false;
                }
                return fine;
            }

            void set(GLenum what, bool on)
            {
                if (on)
                {
                    gl.Enable(what);
                }
                else
                {
                    gl.Disable(what);
                }
            }

            enum class Mode : u8 { None, Flat, Mesh, Shadow, Screen };
            enum { kMesh, kShadow, kSky, kField, kMeshCopies, kShadowCopies, kPrograms };

            void upload(u32 block, const void* data, size_t size)
            {
                gl.BindBuffer(GL_UNIFORM_BUFFER, m_blocks[block]);
                gl.BufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(size), data, GL_DYNAMIC_DRAW);
            }

            // Whatever a kind of drawing needs that isn't set for each draw.
            void use(Mode mode)
            {
                if (m_mode == mode)
                {
                    return;
                }
                m_mode = mode;
                m_bound = {};
                m_boundTexture = {};
                gl.ActiveTexture(GL_TEXTURE0);
                set(GL_SCISSOR_TEST, mode == Mode::Flat);
                if (mode == Mode::Shadow)
                {
                    if (m_shadowTile < 0)
                    {
                        gl.Viewport(0, 0, kShadowSize, kShadowSize);
                    }
                    else
                    {
                        const int split = m_shadowSplit, size = static_cast<int>(kShadowSize) / split;
                        gl.Viewport((m_shadowTile % split) * size, (m_shadowTile / split) * size, size, size);
                    }
                    gl.UseProgram(m_programs[kShadow]);
                    gl.Enable(GL_DEPTH_TEST);
                    gl.DepthFunc(GL_LEQUAL);
                    gl.DepthMask(1);
                    gl.Disable(GL_BLEND);
                    gl.Disable(GL_CULL_FACE);
                    // Pushed away a little, so that a surface doesn't shade itself.
                    gl.Enable(GL_POLYGON_OFFSET_FILL);
                    gl.PolygonOffset(2.0f, 4.0f);
                    if (kDepthClamp)
                    {
                        gl.Enable(GL_DEPTH_CLAMP);
                    }
                    return;
                }
                if (mode != Mode::Flat && m_area.enabled)
                {
                    gl.Viewport(m_area.x, static_cast<GLint>(m_height) - m_area.y - m_area.height, m_area.width, m_area.height);
                }
                else
                {
                    gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
                }
                if (mode == Mode::Flat)
                {
                    gl.UseProgram(m_program);
                    return;
                }
                gl.Enable(GL_DEPTH_TEST);
                gl.DepthFunc(GL_LEQUAL);
                gl.ActiveTexture(GL_TEXTURE1);
                gl.BindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap);
                gl.BindSampler(1, 0);
                gl.ActiveTexture(GL_TEXTURE0);
                if (mode == Mode::Mesh)
                {
                    gl.UseProgram(m_programs[kMesh]);
                }
            }

            GLuint effectProgram(const char* const* vertex, GLsizei vertexCount, const char* const* fragment, GLsizei fragmentCount, char* error, size_t errorSize)
            {
                if (errorSize)
                {
                    error[0] = 0;
                }
                const GLuint program = gl.CreateProgram();
                const GLenum kinds[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
                bool fine = true;
                for (u32 i = 0; i < 2; i++)
                {
                    const GLuint shader = gl.CreateShader(kinds[i]);
                    gl.ShaderSource(shader, i ? fragmentCount : vertexCount, i ? fragment : vertex, nullptr);
                    gl.CompileShader(shader);
                    GLint compiled = 0;
                    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
                    if (!compiled && fine)
                    {
                        gl.GetShaderInfoLog(shader, static_cast<GLsizei>(errorSize), nullptr, error);
                        fine = false;
                    }
                    gl.AttachShader(program, shader);
                    gl.DeleteShader(shader);
                }
                gl.LinkProgram(program);
                GLint linked = 0;
                gl.GetProgramiv(program, GL_LINK_STATUS, &linked);
                if (!linked || !fine)
                {
                    if (fine)
                    {
                        gl.GetProgramInfoLog(program, static_cast<GLsizei>(errorSize), nullptr, error);
                    }
                    gl.DeleteProgram(program);
                    return 0;
                }
                static const char* const blocks[] = { "View", "Object", "Field", "EffectValues" };
                for (u32 i = 0; i < 4; i++)
                {
                    const GLuint index = gl.GetUniformBlockIndex(program, blocks[i]);
                    if (index != 0xFFFFFFFFu)
                    {
                        gl.UniformBlockBinding(program, index, i);
                    }
                }
                gl.UseProgram(program);
                const GLint image = gl.GetUniformLocation(program, "image");
                const GLint shadow = gl.GetUniformLocation(program, "shadowMap");
                const GLint volume = gl.GetUniformLocation(program, "volumeImage");
                // A material's maps, and the sky shown in what shines: units 10 to 14.
                const char* const materials[] = { "normalMap", "materialMap", "emissiveMap", "occlusionMap", "skyPicture" };
                for (int k = 0; k < 5; k++)
                {
                    const GLint at = gl.GetUniformLocation(program, materials[k]);
                    if (at >= 0)
                    {
                        gl.Uniform1i(at, 10 + k);
                    }
                }
                // Each part of the view's lights, where there are many: unit 7.
                const GLint clusterMap = gl.GetUniformLocation(program, "clusterMap");
                if (clusterMap >= 0)
                {
                    gl.Uniform1i(clusterMap, 7);
                }
                // Effects' own pictures: how far away each pixel is, and one more.
                const GLint depth = gl.GetUniformLocation(program, "depthImage") >= 0 ? gl.GetUniformLocation(program, "depthImage") : gl.GetUniformLocation(program, "effectDepth");
                const GLint extra = gl.GetUniformLocation(program, "extraImage");
                for (int k = 0; k < 2; k++)
                {
                    const GLint more = gl.GetUniformLocation(program, k == 0 ? "effectExtra1" : "effectExtra2");
                    if (more >= 0)
                    {
                        gl.Uniform1i(more, 5 + k);
                    }
                }
                if (depth >= 0)
                {
                    gl.Uniform1i(depth, 3);
                }
                if (extra >= 0)
                {
                    gl.Uniform1i(extra, 4);
                }
                if (image >= 0)
                {
                    gl.Uniform1i(image, 0);
                }
                if (shadow >= 0)
                {
                    gl.Uniform1i(shadow, 1);
                }
                if (volume >= 0)
                {
                    gl.Uniform1i(volume, 2);
                }
                return program;
            }

            // Whether what has been drawn can be read back now: see canReadBack.
            bool readable() const { return canReadBack(m_inFrame, m_screenTarget != 0, m_smoothing != nullptr, m_shadowing); }

            void setValues(const float* values, float time, const Scissor& area)
            {
                shaders::EffectUniforms u;
                fillEffect(u, values, time, area, m_width, m_height, m_scene, m_viewDrawn);
                upload(3, &u, sizeof(u));
            }

            // Covers a target with a picture. Only part of it is changed, if there is a clip.
            void pass(GLuint program, GLuint from, GLuint to, const Scissor& area, u32 width, u32 height, bool adds, const Scissor& clip = {}, bool mixes = false)
            {
                use(Mode::None);
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                gl.BindFramebuffer(GL_FRAMEBUFFER, to);
                if (area.enabled)
                {
                    gl.Viewport(area.x, static_cast<GLint>(height) - area.y - area.height, area.width, area.height);
                }
                else
                {
                    gl.Viewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
                }
                set(GL_SCISSOR_TEST, clip.enabled);
                if (clip.enabled)
                {
                    gl.Scissor(clip.x, static_cast<GLint>(height) - clip.y - clip.height, clip.width, clip.height);
                }
                gl.UseProgram(program);
                gl.Disable(GL_DEPTH_TEST);
                gl.Disable(GL_CULL_FACE);
                gl.DepthMask(0);
                set(GL_BLEND, adds || mixes);
                gl.BlendFuncSeparate(GL_SRC_ALPHA, mixes ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                gl.ActiveTexture(GL_TEXTURE0);
                gl.BindTexture(GL_TEXTURE_2D, from);
                gl.BindSampler(0, m_samplers[0]);
                gl.BindVertexArray(m_empty);
                m_boundArray = m_empty;
                gl.DrawArrays(GL_TRIANGLES, 0, 3);
                gl.DepthMask(1);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_current.draws++;
            }

            void copyPicture()
            {
                gl.Disable(GL_SCISSOR_TEST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, m_target);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_copyTarget);
                const GLint width = static_cast<GLint>(m_width), height = static_cast<GLint>(m_height);
                gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
            }

            bool makeTarget(GLuint& texture, GLuint& target, GLint format, GLenum type, u32 width, u32 height)
            {
                gl.GenTextures(1, &texture);
                gl.BindTexture(GL_TEXTURE_2D, texture);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                gl.TexImage2D(GL_TEXTURE_2D, 0, format, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, format == GL_R11F_G11F_B10F ? GL_RGB : GL_RGBA, type, nullptr);
                gl.GenFramebuffers(1, &target);
                gl.BindFramebuffer(GL_FRAMEBUFFER, target);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
                const bool fine = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                m_boundTexture = {};
                return fine;
            }

            // Room for what effects read from, made when the first is used.
            bool copyTargets()
            {
                if (m_copy)
                {
                    return m_copyFine;
                }
                if (m_blurProgram == 0)
                {
                    char error[256];
                    const char* vertex[2] = { shaders::kMeshCommon, shaders::kScreenVertex };
                    const char* fragment[2] = { "#version 330 core\n", shaders::kBlurFragment };
                    m_blurProgram = effectProgram(vertex, 2, fragment, 2, error, sizeof(error));
                    if (m_blurProgram == 0)
                    {
                        NX_ERROR("opengl: blur: %s", error);
                    }
                }
                m_copyFine = m_blurProgram && makeTarget(m_copy, m_copyTarget, GL_RGBA8, GL_UNSIGNED_BYTE, m_width, m_height);
                u32 width = m_width, height = m_height;
                for (Blur& b : m_blurs)
                {
                    width = width > 2 ? width / 2 : 1;
                    height = height > 2 ? height / 2 : 1;
                    b.width = width;
                    b.height = height;
                    m_copyFine = m_copyFine && makeTarget(b.texture, b.target, GL_R11F_G11F_B10F, GL_FLOAT_, width, height);
                }
                return m_copyFine;
            }

            void screen(GLuint program, bool depthWrite)
            {
                use(Mode::Screen);
                gl.UseProgram(program);
                gl.Disable(GL_BLEND);
                gl.Disable(GL_CULL_FACE);
                gl.DepthMask(depthWrite);
                gl.BindVertexArray(m_empty);
                m_boundArray = m_empty;
                gl.DrawArrays(GL_TRIANGLES, 0, 3);
                m_current.draws++;
            }

            // A program of a vertex and a fragment shader, each after kMeshCommon; with tessellation's two stages between them
            // when it is given them, all made GLSL 4.00.
            GLuint link(const char* vertex, const char* shading, const char* fragment, const char* control = nullptr, const char* evaluation = nullptr)
            {
                const GLuint program = gl.CreateProgram();
                std::string common = shaders::kMeshCommon;
                if (control)
                {
                    common.replace(common.find("330"), 3, "400");
                }
                const char* vertexParts[2] = { common.c_str(), vertex };
                const char* fragmentParts[3] = { common.c_str(), shading, fragment };
                const char* controlParts[2] = { common.c_str(), control };
                const char* evaluationParts[2] = { common.c_str(), evaluation };
                GLuint parts[4] = { compile(GL_VERTEX_SHADER, vertexParts, 2), compile(GL_FRAGMENT_SHADER, fragmentParts, 3) };
                const u32 partCount = control ? 4 : 2;
                if (control)
                {
                    parts[2] = compile(GL_TESS_CONTROL_SHADER, controlParts, 2);
                    parts[3] = compile(GL_TESS_EVALUATION_SHADER, evaluationParts, 2);
                }
                for (u32 k = 0; k < partCount; k++)
                {
                    gl.AttachShader(program, parts[k]);
                }
                gl.LinkProgram(program);
                for (u32 k = 0; k < partCount; k++)
                {
                    gl.DeleteShader(parts[k]);
                }
                GLint linked = 0;
                gl.GetProgramiv(program, GL_LINK_STATUS, &linked);
                if (!linked)
                {
                    char text[512] = {};
                    gl.GetProgramInfoLog(program, sizeof(text), nullptr, text);
                    NX_ERROR("opengl: program: %s", text);
                    gl.DeleteProgram(program);
                    return 0;
                }
                static const char* const blocks[] = { "View", "Object", "Field" };
                for (u32 i = 0; i < 3; i++)
                {
                    const GLuint index = gl.GetUniformBlockIndex(program, blocks[i]);
                    if (index != 0xFFFFFFFFu)
                    {
                        gl.UniformBlockBinding(program, index, i);
                    }
                }
                gl.UseProgram(program);
                const GLint image = gl.GetUniformLocation(program, "image");
                const GLint shadow = gl.GetUniformLocation(program, "shadowMap");
                const GLint volume = gl.GetUniformLocation(program, "volumeImage");
                // A material's maps, and the sky shown in what shines: units 10 to 14.
                const char* const materials[] = { "normalMap", "materialMap", "emissiveMap", "occlusionMap", "skyPicture" };
                for (int k = 0; k < 5; k++)
                {
                    const GLint at = gl.GetUniformLocation(program, materials[k]);
                    if (at >= 0)
                    {
                        gl.Uniform1i(at, 10 + k);
                    }
                }
                // Each part of the view's lights, where there are many: unit 7.
                const GLint clusterMap = gl.GetUniformLocation(program, "clusterMap");
                if (clusterMap >= 0)
                {
                    gl.Uniform1i(clusterMap, 7);
                }
                // Effects' own pictures: how far away each pixel is, and one more.
                const GLint depth = gl.GetUniformLocation(program, "depthImage") >= 0 ? gl.GetUniformLocation(program, "depthImage") : gl.GetUniformLocation(program, "effectDepth");
                const GLint extra = gl.GetUniformLocation(program, "extraImage");
                if (depth >= 0)
                {
                    gl.Uniform1i(depth, 3);
                }
                if (extra >= 0)
                {
                    gl.Uniform1i(extra, 4);
                }
                if (image >= 0)
                {
                    gl.Uniform1i(image, 0);
                }
                if (shadow >= 0)
                {
                    gl.Uniform1i(shadow, 1);
                }
                if (volume >= 0)
                {
                    gl.Uniform1i(volume, 2);
                }
                const GLint heights = gl.GetUniformLocation(program, "heightMap");
                if (heights >= 0)
                {
                    gl.Uniform1i(heights, 15);   // tessellation's height map
                }
                return program;
            }

            GLuint linkMesh()
            {
                const std::string shading = std::string(shaders::kShade) + shaders::kMeshFinish;
                return link(shaders::kMeshVertex, shading.c_str(), shaders::kMeshFragment);
            }

            bool createMeshState()
            {
                using namespace shaders;
                gl.GenBuffers(4, m_blocks);
                const size_t sizes[4] = { sizeof(ViewUniforms), sizeof(ObjectUniforms), sizeof(FieldUniforms), sizeof(EffectUniforms) };
                for (GLuint i = 0; i < 4; i++)
                {
                    gl.BindBuffer(GL_UNIFORM_BUFFER, m_blocks[i]);
                    gl.BufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(sizes[i]), nullptr, GL_DYNAMIC_DRAW);
                    gl.BindBufferBase(GL_UNIFORM_BUFFER, i, m_blocks[i]);
                }
                gl.GenVertexArrays(1, &m_empty);
                m_programs[kMesh] = linkMesh();
                m_programs[kShadow] = link(kShadowVertex, "", kShadowFragment);
                m_programs[kSky] = link(kScreenVertex, kShade, kSkyFragment);
                m_programs[kField] = link(kScreenVertex, kShade, kFieldFragment);
                // Many copies at once: the same, each copy's world and tint read as the object's are.
                const std::string copies = std::string(kCopies) + kMeshVertex;
                const std::string copiesShadow = std::string(kCopies) + kShadowVertex;
                const std::string shading = std::string(kShade) + kMeshFinish;
                m_programs[kMeshCopies] = link(copies.c_str(), shading.c_str(), kMeshFragment);
                m_programs[kShadowCopies] = link(copiesShadow.c_str(), "", kShadowFragment);
#ifndef __EMSCRIPTEN__
                // Cut into more as it is drawn, where the driver is OpenGL 4 (not WebGL): none is no fault.
                const char* version = reinterpret_cast<const char*>(gl.GetString(GL_VERSION));
                if (gl.PatchParameteri && version && version[0] >= '4' && version[0] <= '9' && version[1] == '.')
                {
                    const std::string control = std::string(kMeshTessFactor) + kMeshTessControl;
                    const std::string evaluation = std::string(kMeshTessEvaluationIn) + kMeshTessEvaluation;
                    m_tessProgram = link(kMeshVertex, shading.c_str(), kMeshFragment, control.c_str(), evaluation.c_str());
                }
#endif
                gl.GenBuffers(1, &m_copyBuffer);
                for (const GLuint program : m_programs)
                {
                    if (program == 0)
                    {
                        return false;
                    }
                }
                // The sun far, the sun near, a spotlight: layers of one.
                gl.GenTextures(1, &m_shadowMap);
                gl.BindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap);
                gl.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT32F, kShadowSize, kShadowSize, kShadowLayers, 0, GL_DEPTH_COMPONENT, GL_FLOAT_, nullptr);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
                gl.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
                gl.GenFramebuffers(1, &m_shadowTarget);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_shadowTarget);
                gl.FramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_shadowMap, 0, 0);
                gl.DrawBuffer(0);
                gl.ReadBuffer(0);
                if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                {
                    NX_ERROR("opengl: no shadow map");
                    return false;
                }
                return ok("mesh state");
            }

            void releaseMesh(MeshSlot& m)
            {
                gl.DeleteVertexArrays(1, &m.array);
                gl.DeleteBuffers(1, &m.vertices);
                gl.DeleteBuffers(1, &m.indices);
                m = {};
            }

            void setScissor(const Scissor& s)
            {
                const ClipRect c = clampScissor(s, m_width, m_height);
                gl.Scissor(c.x, static_cast<GLint>(m_height) - c.y - c.height, c.width, c.height);
            }

            BufferSlot makeBuffer(const Vertex* vertices, u32 count, GLenum use)
            {
                BufferSlot b = {};
                b.count = count;
                gl.GenVertexArrays(1, &b.array);
                gl.BindVertexArray(b.array);
                m_boundArray = b.array;
                gl.GenBuffers(1, &b.buffer);
                gl.BindBuffer(GL_ARRAY_BUFFER, b.buffer);
                gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count * sizeof(Vertex)), vertices, use);
                const auto attribute = [&](GLuint index, GLint size, GLenum type, GLboolean normalised, size_t offset)
                {
                    gl.EnableVertexAttribArray(index);
                    gl.VertexAttribPointer(index, size, type, normalised, sizeof(Vertex), reinterpret_cast<const void*>(offset));
                };
                attribute(0, 3, GL_FLOAT_, 0, offsetof(Vertex, x));
                attribute(1, 4, GL_UNSIGNED_BYTE, 1, offsetof(Vertex, r));
                attribute(2, 2, GL_FLOAT_, 0, offsetof(Vertex, u));
                return b;
            }

            void releaseBuffer(BufferSlot& b)
            {
                gl.DeleteVertexArrays(1, &b.array);
                gl.DeleteBuffers(1, &b.buffer);
                b = {};
            }

            GLuint compile(GLenum kind, const char* const* source, GLsizei count)
            {
                const GLuint shader = gl.CreateShader(kind);
                gl.ShaderSource(shader, count, source, nullptr);
                gl.CompileShader(shader);
                GLint compiled = 0;
                gl.GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
                if (!compiled)
                {
                    char text[512] = {};
                    gl.GetShaderInfoLog(shader, sizeof(text), nullptr, text);
                    NX_ERROR("opengl: shader: %s", text);
                }
                return shader;
            }

            bool createProgram()
            {
                const char* vertexSource = kVertexShader;
                const char* fragmentSource = kFragmentShader;
                const GLuint vertex = compile(GL_VERTEX_SHADER, &vertexSource, 1);
                const GLuint fragment = compile(GL_FRAGMENT_SHADER, &fragmentSource, 1);
                m_program = gl.CreateProgram();
                gl.AttachShader(m_program, vertex);
                gl.AttachShader(m_program, fragment);
                gl.LinkProgram(m_program);
                gl.DeleteShader(vertex);
                gl.DeleteShader(fragment);
                GLint linked = 0;
                gl.GetProgramiv(m_program, GL_LINK_STATUS, &linked);
                if (!linked)
                {
                    char text[512] = {};
                    gl.GetProgramInfoLog(m_program, sizeof(text), nullptr, text);
                    NX_ERROR("opengl: program: %s", text);
                    return false;
                }
                m_transform = gl.GetUniformLocation(m_program, "transform");
                m_cut = gl.GetUniformLocation(m_program, "cut");
                gl.UseProgram(m_program);
                gl.Uniform1i(gl.GetUniformLocation(m_program, "image"), 0);
                return true;
            }

            void releaseSmooth(Smooth& m)
            {
                gl.DeleteFramebuffers(1, &m.target);
                gl.DeleteRenderbuffers(1, &m.color);
                gl.DeleteRenderbuffers(1, &m.depth);
                m = {};
            }

            void releaseTargets()
            {
                releaseSmooth(m_smooths[0]);
                releaseSmooth(m_smooths[1]);
                gl.DeleteFramebuffers(1, &m_target);
                gl.DeleteTextures(1, &m_color);
                gl.DeleteRenderbuffers(1, &m_depth);
                m_target = m_color = m_depth = 0;
                gl.DeleteFramebuffers(1, &m_copyTarget);
                gl.DeleteTextures(1, &m_copy);
                m_copy = m_copyTarget = 0;
                gl.DeleteFramebuffers(1, &m_hdrTarget);
                gl.DeleteTextures(1, &m_hdrColor);
                m_hdrTarget = m_hdrColor = 0;
                for (Blur* b : { &m_work, &m_meter })
                {
                    gl.DeleteFramebuffers(1, &b->target);
                    gl.DeleteTextures(1, &b->texture);
                    *b = {};
                }
                gl.DeleteFramebuffers(1, &m_depthCopyTarget);
                gl.DeleteTextures(1, &m_depthCopy);
                m_depthCopy = m_depthCopyTarget = 0;
                m_workFine = m_workTried = false;
                for (Blur& b : m_blurs)
                {
                    gl.DeleteFramebuffers(1, &b.target);
                    gl.DeleteTextures(1, &b.texture);
                    b = {};
                }
            }

            // False when the window has no area.
            bool resize()
            {
                u32 width = 0, height = 0;
                m_window->size(m_window->user, width, height);
                if (width == 0 || height == 0)
                {
                    return false;
                }
                if (width == m_width && height == m_height && m_target)
                {
                    return true;
                }
                releaseTargets();
                m_width = width;
                m_height = height;
                gl.GenTextures(1, &m_color);
                gl.BindTexture(GL_TEXTURE_2D, m_color);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                gl.GenRenderbuffers(1, &m_depth);
                gl.BindRenderbuffer(GL_RENDERBUFFER, m_depth);
                gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
                gl.GenFramebuffers(1, &m_target);
                gl.BindFramebuffer(GL_FRAMEBUFFER, m_target);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_color, 0);
                gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_depth);
                if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                {
                    NX_ERROR("opengl: cannot make a %ux%u target", static_cast<unsigned>(width), static_cast<unsigned>(height));
                    releaseTargets();
                    return false;
                }
                return ok("resize");
            }

            void setWait(bool wait) override
            {
                if (m_window && m_window->wait)
                {
                    m_window->wait(m_window->user, wait);
                }
            }

            Gl gl;
            GlWindow* m_window;
            GLuint m_program = 0;
            GLint m_transform = -1;
            GLint m_cut = -1;
            GLuint m_samplers[3] = {};
            // Made as textures ask for them: as m_samplers' three, clamped, repeated or mirrored, 1 to 16 at a slant.
            GLuint m_sampling[3][3][5] = {};
            GLfloat m_slantMost = 1;
            GLuint m_volumeSampler = 0;
            GLuint m_extraSampler = 0;   // an effect's pictures more: repeated
            // Chunk 0 made with the device, the others the first time a frame needs them (see streamPlace).
            BufferSlot m_stream[kStreamChunks] = {};
            GLuint m_target = 0, m_color = 0, m_depth = 0;
            GLuint m_boundArray = 0;
            HandlePool<BufferSlot, BufferTag> m_buffers;
            HandlePool<PipelineDesc, PipelineTag> m_pipelines;
            HandlePool<TextureSlot, TextureTag> m_textures;
            HandlePool<EffectSlot, EffectTag> m_effects;
            GLuint m_copy = 0, m_copyTarget = 0, m_blurProgram = 0, m_gradeProgram = 0;
            // Many samples to a pixel, for smooth edges.
            GLuint m_copyProgram = 0, m_smoothWas = 0;
            // Light brighter than white: drawn into this meanwhile, then brought back to what was.
            GLuint m_hdrTarget = 0, m_hdrColor = 0, m_hdrWas = 0, m_tonemapProgram = 0;
            bool m_hdrOn = false;
            // Particles on the GPU: stepped, made, drawn.
            SwarmSlot m_swarmSlots[kSwarms] = {};
            GLuint m_swarmPrograms[3] = {};
            GLuint m_swarmBlock = 0, m_swarmFresh = 0, m_swarmArray = 0;
            bool m_swarmTried = false;
            Mat4 m_swarmViewProjection;
            Vec3 m_swarmRight, m_swarmUp;
            Smooth m_smooths[2] = {};   // the screen's, and a picture's
            Smooth* m_smoothing = nullptr;
            GLuint m_spacePrograms[7] = {};
            GLuint m_depthCopy = 0, m_depthCopyTarget = 0;
            Blur m_work = {}, m_meter = {};
            bool m_workFine = false, m_workTried = false, m_metered = false, m_viewDrawn = false;
            // The last view in space this frame: what effects need to see it. See EffectUniforms.
            float m_scene[12] = {};
            Blur m_blurs[kBlurs] = {};
            bool m_copyFine = false;
            float m_viewTime = 0;
            HandlePool<MeshSlot, MeshTag> m_meshes;
            GLuint m_programs[kPrograms] = {};
            GLuint m_tessProgram = 0;   // the mesh's, cut into more as it is drawn (OpenGL 4)
            // Many copies of a mesh at once: a buffer of their worlds and tints, and those being drawn.
            GLuint m_copyBuffer = 0;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            GLuint m_blocks[4] = {};
            GLuint m_empty = 0;
            static constexpr u32 kShadowLayers = 6;   // the sun far, the sun near, a spotlight, a light all round in two, more lights' tiles
            int m_shadowSplit = 2;                    // tiles across a layer: 2 for a light all round's, 4 for more lights'
            int m_shadowTile = -1;                    // the quarter of a layer a face of the cube is drawn in, or -1
#ifdef __EMSCRIPTEN__
            static constexpr bool kDepthClamp = false;   // WebGL 2 has none: asking for it is an error every shadow pass
#else
            static constexpr bool kDepthClamp = true;    // casters nearer than the light's near plane still cast
#endif
            GLuint m_shadowMap = 0, m_shadowTarget = 0;
            Scissor m_area;
            // The screen's, while a picture is drawn into.
            GLuint m_screenTarget = 0;
            u32 m_screenWidth = 0, m_screenHeight = 0;
            Texture m_drawing;
            Mode m_mode = Mode::None;
            bool m_shadowing = false;
            Texture m_white;
            Pipeline m_bound;
            Texture m_boundTexture;
            Texture m_viewSky;        // the view's sky picture, on 14 unless a reflection box's is
            bool m_skyAside = false;
            Stats m_current;
            Stats m_last;
            size_t m_bufferBytes = 0;
            size_t m_textureBytes = 0;
            u32 m_streamed = 0;
            u32 m_width = 0;
            u32 m_height = 0;
            u32 m_errors = 0;
            bool m_inFrame = false;
            bool m_loaded = false;
        };
    }

    Device* createGlDevice(void* nativeWindow)
    {
        GlDevice* device = create<GlDevice>(MemTag::General, static_cast<GlWindow*>(nativeWindow));
        if (device && !device->init())
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
