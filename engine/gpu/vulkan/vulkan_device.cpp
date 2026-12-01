// Vulkan, on Windows for now: a port of the OpenGL device, its shaders GLSL compiled to SPIR-V by glslang as it
// starts. It follows Direct3D's ways, which Vulkan shares: depth from 0 to 1, pictures top row first; the viewport is
// turned over so that y goes up in clip space, as everywhere else. Vulkan 1.3 is asked for: drawing without render
// passes, and nearly all state set as it is drawn, so pipelines differ only in how they blend.
//
// Done so far: the screen, 2D drawing (blending, scissor, stencil), textures and capture; space: meshes and their copies,
// lit as everywhere else, shadows (the sun's, a spotlight's, a light all round's), the sky and shapes by distance.
// Space uses OpenGL's own shaders (gpu/gl/mesh_shaders.h), made Vulkan's as they are compiled (vulkanShader below), so
// that the two keep one source. Effects, pictures drawn into and the rest come after.

#include "gpu/gpu.h"
#include "gpu/effect_source.h"
#include "gpu/gl/mesh_shaders.h"
#include "gpu/mesh_uniforms.h"
#include "base/handle.h"
#include "base/log.h"
#include "base/memory.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#if !defined(VK_USE_PLATFORM_WIN32_KHR)
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#endif
#include "volk.h"

#include "glslang/Public/ResourceLimits.h"
#include "glslang/Public/ShaderLang.h"
#include "SPIRV/GlslangToSpv.h"

#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

namespace nx::gpu
{
    namespace
    {
        constexpr u32 kFrames = 2;             // frames that may be in flight at once
        constexpr u32 kSetsPerPool = 4096;     // pictures bound in one pool of a frame's
        constexpr u32 kPushBytes = 80;         // the transform, and how opaque a mask's pixels must be

        const char kFlatVertex[] = R"(#version 450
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

        const char kFlatFragment[] = R"(#version 450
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

        // A buffer and its own memory, mapped where the CPU writes it.
        struct Block
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void* mapped = nullptr;
            VkDeviceSize size = 0;
        };

        struct BufferSlot
        {
            Block block;
            u32 count = 0;
        };

        struct TextureSlot
        {
            VkImage image = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VkFormat format = VK_FORMAT_UNDEFINED;
            TextureInfo info;
            u32 fullWidth = 0, fullHeight = 0, mips = 1;
            Wrap wrap = Wrap::Usual;
            u32 anisotropy = 0;
            bool dynamic = false;
            Block staging;   // a dynamic one's next pixels
        };

        struct MeshSlot
        {
            Block vertices, indices;
            u32 vertexCount = 0, indexCount = 0;
            bool dynamic = false;
        };

        // What is let go once no frame in flight can still be using it.
        struct Garbage
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkImage image = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
        };

        struct Frame
        {
            VkCommandBuffer commands = VK_NULL_HANDLE;
            VkFence done = VK_NULL_HANDLE;
            VkSemaphore acquired = VK_NULL_HANDLE;
            Block stream;
            Block uniforms;         // the blocks space's shaders read, each at an offset of its own
            VkDeviceSize used = 0;
            Block copies;           // copies' worlds and tints
            VkDeviceSize copied = 0;
            std::vector<VkDescriptorPool> pools;
            u32 pool = 0;
            std::vector<Garbage> garbage;
        };

        // Where each of OpenGL's uniforms is, in the one set every shader in space shares: the blocks, then the pictures.
        struct Bound
        {
            const char* name;
            u32 binding;
        };
        const Bound kBindings[] = {
            { "View", 0 }, { "Object", 1 }, { "Field", 2 }, { "EffectValues", 3 },
            { "image", 4 }, { "shadowMap", 5 }, { "volumeImage", 6 }, { "normalMap", 7 }, { "materialMap", 8 },
            { "emissiveMap", 9 }, { "occlusionMap", 10 }, { "skyPicture", 11 }, { "effectExtra1", 12 }, { "effectExtra2", 13 },
            { "effectDepth", 14 },
        };
        constexpr u32 kBlocks = 4;      // bindings 0 to 3 are uniform blocks, each at an offset of its own
        enum class Program : u8 { Mesh, MeshCopies, Shadow, ShadowCopies, Sky, Field, Count };
        constexpr u32 kPrograms = static_cast<u32>(Program::Count);
        constexpr u32 kSpaceBindings = 15;

        void replaceAll(std::string& s, const char* from, const char* to)
        {
            const size_t n = strlen(from);
            for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + strlen(to)))
            {
                s.replace(at, n, to);
            }
        }

        // OpenGL's shader, as Vulkan takes it: GLSL 4.50; depth already 0 to 1 (OpenGL's shaders move it to -1 to 1);
        // gl_VertexIndex; and every uniform where kBindings puts it. What passes between the stages is placed by glslang.
        std::string vulkanShader(const char* const* parts, u32 count)
        {
            std::string s;
            for (u32 i = 0; i < count; i++)
            {
                s += parts[i];
            }
            replaceAll(s, "#version 330 core", "#version 450");
            replaceAll(s, "gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;", "");
            replaceAll(s, "gl_VertexID", "gl_VertexIndex");
            for (const Bound& b : kBindings)
            {
                char from[64], to[96];
                if (b.binding < kBlocks)
                {
                    snprintf(from, sizeof(from), "layout(std140) uniform %s\n", b.name);
                    snprintf(to, sizeof(to), "layout(std140, set = 0, binding = %u) uniform %s\n", b.binding, b.name);
                    replaceAll(s, from, to);
                    continue;
                }
                // "uniform sampler2D image;" and the like: whichever kind of sampler it is.
                snprintf(from, sizeof(from), " %s;", b.name);
                for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + 1))
                {
                    const size_t line = s.rfind('\n', at) + 1;
                    if (s.compare(line, 15, "uniform sampler") == 0)
                    {
                        snprintf(to, sizeof(to), "layout(set = 0, binding = %u) ", b.binding);
                        s.insert(line, to);
                        at += strlen(to);
                    }
                }
            }
            return s;
        }

        // A vertex shader and a fragment shader, GLSL, to SPIR-V by glslang: linked together, so that what passes between
        // them is placed alike. False, with why, if they can't be.
        bool compile(const char* vertexSource, const char* fragmentSource, std::vector<u32>& vertex, std::vector<u32>& fragment, char* error, size_t errorSize)
        {
            glslang::TShader vs(EShLangVertex), fs(EShLangFragment);
            glslang::TShader* both[2] = { &vs, &fs };
            const char* sources[2] = { vertexSource, fragmentSource };
            glslang::TProgram program;
            for (u32 i = 0; i < 2; i++)
            {
                const EShLanguage stage = i ? EShLangFragment : EShLangVertex;
                both[i]->setStrings(&sources[i], 1);
                both[i]->setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
                both[i]->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_3);
                both[i]->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);
                both[i]->setAutoMapLocations(true);
                if (!both[i]->parse(GetDefaultResources(), 450, false, EShMsgDefault))
                {
                    snprintf(error, errorSize, "%s: %s", i ? "fragment" : "vertex", both[i]->getInfoLog());
                    return false;
                }
                program.addShader(both[i]);
            }
            if (!program.link(EShMsgDefault) || !program.mapIO())
            {
                snprintf(error, errorSize, "%s", program.getInfoLog());
                return false;
            }
            std::vector<unsigned int> words;
            glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex), words);
            vertex.assign(words.begin(), words.end());
            words.clear();
            glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), words);
            fragment.assign(words.begin(), words.end());
            return !vertex.empty() && !fragment.empty();
        }

        VKAPI_ATTR VkBool32 VKAPI_CALL complain(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
        {
            if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
            {
                NX_WARN("vulkan: %s", data->pMessage);
            }
            return VK_FALSE;
        }

        class VulkanDevice final : public Device
        {
        public:
            ~VulkanDevice() override
            {
                if (m_device)
                {
                    vkDeviceWaitIdle(m_device);
                    for (Frame& f : m_frames)
                    {
                        collect(f);
                        freeBlock(f.stream);
                        freeBlock(f.uniforms);
                        freeBlock(f.copies);
                        for (VkDescriptorPool p : f.pools)
                        {
                            vkDestroyDescriptorPool(m_device, p, nullptr);
                        }
                        vkDestroyFence(m_device, f.done, nullptr);
                        vkDestroySemaphore(m_device, f.acquired, nullptr);
                    }
                    m_buffers.forEach([this](BufferSlot& b) { freeBlock(b.block); });
                    m_meshes.forEach([this](MeshSlot& m) { freeBlock(m.vertices); freeBlock(m.indices); });
                    m_textures.forEach([this](TextureSlot& t) { freeTexture(t); });
                    for (VkSampler s : m_samplers)
                    {
                        vkDestroySampler(m_device, s, nullptr);
                    }
                    for (VkPipeline p : m_flat)
                    {
                        vkDestroyPipeline(m_device, p, nullptr);
                    }
                    for (VkPipeline p : m_spacePipelines)
                    {
                        vkDestroyPipeline(m_device, p, nullptr);
                    }
                    for (VkShaderModule m : m_spaceModules)
                    {
                        vkDestroyShaderModule(m_device, m, nullptr);
                    }
                    vkDestroyPipelineLayout(m_device, m_spaceLayout, nullptr);
                    vkDestroyDescriptorSetLayout(m_device, m_spaceSetLayout, nullptr);
                    for (VkImageView v : m_shadowLayers)
                    {
                        vkDestroyImageView(m_device, v, nullptr);
                    }
                    vkDestroyImageView(m_device, m_shadowView, nullptr);
                    vkDestroyImage(m_device, m_shadowImage, nullptr);
                    vkFreeMemory(m_device, m_shadowMemory, nullptr);
                    vkDestroySampler(m_device, m_shadowSampler, nullptr);
                    vkDestroyImageView(m_device, m_volumeView, nullptr);
                    vkDestroyImage(m_device, m_volumeImage, nullptr);
                    vkFreeMemory(m_device, m_volumeMemory, nullptr);
                    vkDestroyPipelineLayout(m_device, m_layout, nullptr);
                    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
                    vkDestroyShaderModule(m_device, m_flatVs, nullptr);
                    vkDestroyShaderModule(m_device, m_flatFs, nullptr);
                    freeSwapchain();
                    vkDestroyCommandPool(m_device, m_commandPool, nullptr);
                    vkDestroyDevice(m_device, nullptr);
                }
                if (m_surface)
                {
                    vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
                }
                if (m_messenger)
                {
                    vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
                }
                if (m_instance)
                {
                    vkDestroyInstance(m_instance, nullptr);
                }
                if (m_glslang)
                {
                    glslang::FinalizeProcess();
                }
            }

            bool init(void* nativeWindow)
            {
#if defined(_WIN32)
                m_window = static_cast<HWND>(nativeWindow);
#endif
                if (nativeWindow == nullptr)
                {
                    return false;
                }
                if (volkInitialize() != VK_SUCCESS)
                {
                    NX_INFO("vulkan: there is none on this machine");
                    return false;
                }
                if (volkGetInstanceVersion() < VK_API_VERSION_1_3)
                {
                    NX_INFO("vulkan: 1.3 is needed");
                    return false;
                }
                m_glslang = glslang::InitializeProcess();
                if (!m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) || !m_meshes.init(4096, MemTag::Buffer))
                {
                    return false;
                }
                return createInstance() && createSurface() && chooseGpu() && createDevice() && createSwapchain() && createFrames() && createFlat() && createWhite() && createSpace();
            }

            const char* name() const override { return "vulkan"; }

            void size(u32& width, u32& height) const override
            {
                width = m_width;
                height = m_height;
            }

            // --- Buffers, pipelines, textures ---

            Buffer createVertexBuffer(const Vertex* vertices, u32 count) override
            {
                if (vertices == nullptr || count == 0)
                {
                    return {};
                }
                BufferSlot b;
                b.count = count;
                if (!makeBlock(b.block, count * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
                {
                    return {};
                }
                memcpy(b.block.mapped, vertices, count * sizeof(Vertex));
                m_bufferBytes += b.block.size;
                const Buffer handle = m_buffers.add(b);
                if (!handle)
                {
                    freeBlock(b.block);
                }
                return handle;
            }

            void destroyBuffer(Buffer handle) override
            {
                if (BufferSlot* b = m_buffers.get(handle))
                {
                    m_bufferBytes -= b->block.size;
                    throwAway(b->block);
                    m_buffers.remove(handle);
                }
            }

            Pipeline createPipeline(const PipelineDesc& desc) override { return m_pipelines.add(desc); }
            void destroyPipeline(Pipeline handle) override { m_pipelines.remove(handle); }

            Texture createTexture(const TextureData& data) override
            {
                if (!validTexture(data) || (data.dynamic && data.format != PixelFormat::Rgba8))
                {
                    return {};
                }
                TextureSlot t;
                t.format = data.format == PixelFormat::Bc1 ? VK_FORMAT_BC1_RGB_UNORM_BLOCK : data.format == PixelFormat::Bc3 ? VK_FORMAT_BC3_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
                t.fullWidth = data.fullWidth;
                t.fullHeight = data.fullHeight;
                t.dynamic = data.dynamic;
                if (data.mips && data.format == PixelFormat::Rgba8 && !data.dynamic)
                {
                    for (u32 side = data.fullWidth > data.fullHeight ? data.fullWidth : data.fullHeight; side > 1; side >>= 1)
                    {
                        t.mips++;
                    }
                }
                t.info.width = data.width;
                t.info.height = data.height;
                t.info.uMax = static_cast<float>(data.width) / static_cast<float>(data.fullWidth);
                t.info.vMax = static_cast<float>(data.height) / static_cast<float>(data.fullHeight);
                t.info.bytes = pixelBytes(data.format, data.fullWidth, data.fullHeight) * (t.mips > 1 ? 4 : 3) / 3;
                if (!makeImage(t) || !upload(t, data.pixels, pixelBytes(data.format, data.fullWidth, data.fullHeight)))
                {
                    freeTexture(t);
                    return {};
                }
                if (t.dynamic && !makeBlock(t.staging, static_cast<VkDeviceSize>(t.fullWidth) * t.fullHeight * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
                {
                    freeTexture(t);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                const Texture handle = m_textures.add(t);
                if (!handle)
                {
                    freeTexture(t);
                }
                return handle;
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    Garbage g;
                    g.image = t->image;
                    g.view = t->view;
                    g.memory = t->memory;
                    m_frames[m_frame].garbage.push_back(g);
                    throwAway(t->staging);
                    m_textures.remove(handle);
                }
            }

            bool updateTexture(Texture handle, const u8* rgba) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || !t->dynamic || rgba == nullptr)
                {
                    return false;
                }
                // Copied in at once and waited for: what the frames in flight drew from it is done by then.
                memcpy(t->staging.mapped, rgba, static_cast<size_t>(t->fullWidth) * t->fullHeight * 4);
                return copyIn(*t, t->staging.buffer);
            }

            void setTextureSampling(Texture handle, Wrap wrap, u32 anisotropy) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    t->wrap = wrap;
                    t->anisotropy = anisotropy > 16 ? 16 : anisotropy;
                }
            }

            TextureInfo textureInfo(Texture handle) override
            {
                const TextureSlot* t = m_textures.get(handle);
                return t ? t->info : TextureInfo();
            }

            // --- A frame ---

            bool beginFrame(const Color& clear) override
            {
                NX_ASSERT(!m_inFrame);
                u32 w = 0, h = 0;
                windowSize(w, h);
                if (w == 0 || h == 0)
                {
                    return false;   // minimised
                }
                if (w != m_width || h != m_height || m_stale)
                {
                    vkDeviceWaitIdle(m_device);
                    freeSwapchain();
                    if (!createSwapchain())
                    {
                        return false;
                    }
                }
                Frame& f = m_frames[m_frame];
                vkWaitForFences(m_device, 1, &f.done, VK_TRUE, UINT64_MAX);
                collect(f);
                for (VkDescriptorPool p : f.pools)
                {
                    vkResetDescriptorPool(m_device, p, 0);
                }
                f.pool = 0;
                const VkResult got = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &m_image);
                if (got == VK_ERROR_OUT_OF_DATE_KHR)
                {
                    m_stale = true;
                    return false;
                }
                if (got != VK_SUCCESS && got != VK_SUBOPTIMAL_KHR)
                {
                    NX_ERROR("vulkan: no picture to draw into (%d)", static_cast<int>(got));
                    return false;
                }
                vkResetFences(m_device, 1, &f.done);
                vkResetCommandBuffer(f.commands, 0);
                VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
                begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(f.commands, &begin);
                m_commands = f.commands;
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                barrier(m_depthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

                Frame& now = m_frames[m_frame];
                now.used = 0;
                now.copied = 0;
                m_inFrame = true;
                beginScreen(&clear);
                m_current = {};
                m_streamed = 0;
                return true;
            }

            u32 stream(const Vertex* vertices, u32 count) override
            {
                NX_ASSERT(m_inFrame && vertices != nullptr);
                if (count > kStreamVertices - m_streamed)
                {
                    return kStreamFull;
                }
                const u32 first = m_streamed;
                memcpy(static_cast<Vertex*>(m_frames[m_frame].stream.mapped) + first, vertices, count * sizeof(Vertex));
                m_streamed += count;
                return first;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                const PipelineDesc* pipeline = m_pipelines.get(draw.pipeline);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const u32 available = draw.vertices ? (buffer ? buffer->count : 0) : m_streamed;
                if ((draw.vertices && buffer == nullptr) || pipeline == nullptr || texture == nullptr || draw.first > available || draw.count > available - draw.first)
                {
                    m_current.rejected++;
                    return;
                }
                const bool write = draw.stencil == Stencil::Write;
                leaveSpace();
                VkPipeline chosen = flat(pipeline->blend, pipeline->topology == Topology::Lines, !write);
                if (chosen == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                if (m_bound != chosen)
                {
                    vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, chosen);
                    m_bound = chosen;
                }
                vkCmdSetPrimitiveTopology(m_commands, pipeline->topology == Topology::Lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                vkCmdSetCullMode(m_commands, pipeline->cull == Cull::Back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
                vkCmdSetFrontFace(m_commands, VK_FRONT_FACE_COUNTER_CLOCKWISE);
                vkCmdSetDepthTestEnable(m_commands, pipeline->depthTest || pipeline->depthWrite);
                vkCmdSetDepthWriteEnable(m_commands, pipeline->depthWrite);
                vkCmdSetDepthCompareOp(m_commands, pipeline->depthTest ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS);
                if (draw.clearStencil)
                {
                    VkClearAttachment all = {};
                    all.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
                    all.clearValue.depthStencil = { 1.0f, 0 };
                    VkClearRect whole = { { { 0, 0 }, { m_width, m_height } }, 0, 1 };
                    vkCmdClearAttachments(m_commands, 1, &all, 1, &whole);
                }
                vkCmdSetStencilTestEnable(m_commands, draw.stencil != Stencil::None);
                if (draw.stencil != Stencil::None)
                {
                    const VkCompareOp compare = write ? VK_COMPARE_OP_ALWAYS : draw.stencil == Stencil::Inside ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_NOT_EQUAL;
                    vkCmdSetStencilOp(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, write ? VK_STENCIL_OP_REPLACE : VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, compare);
                    vkCmdSetStencilCompareMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0xFF);
                    vkCmdSetStencilWriteMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, write ? 0xFF : 0);
                    vkCmdSetStencilReference(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, draw.stencilRef);
                }
                else
                {
                    vkCmdSetStencilOp(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);
                    vkCmdSetStencilCompareMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0xFF);
                    vkCmdSetStencilWriteMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
                    vkCmdSetStencilReference(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
                }
                setScissor(draw.scissor);

                u8 push[kPushBytes] = {};
                memcpy(push, draw.transform.m, 64);
                const float cut = write ? 0.5f : 0.0f;
                memcpy(push + 64, &cut, 4);
                vkCmdPushConstants(m_commands, m_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes, push);
                VkDescriptorSet set = picture(*texture, draw.filter);
                if (set == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
                const VkBuffer vertices = buffer ? buffer->block.buffer : m_frames[m_frame].stream.buffer;
                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(m_commands, 0, 1, &vertices, &offset);
                vkCmdDraw(m_commands, draw.count, 1, draw.first, 0);
                m_current.draws++;
                m_current.vertices += draw.count;
            }

            void endFrame() override
            {
                NX_ASSERT(m_inFrame);
                m_inFrame = false;
                Frame& f = m_frames[m_frame];
                endScreen();
                // Copied to the picture that is shown, which converts it to that one's order of colours too.
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(m_swapImages[m_image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageBlit whole = {};
                whole.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                whole.srcOffsets[1] = { static_cast<i32>(m_width), static_cast<i32>(m_height), 1 };
                whole.dstSubresource = whole.srcSubresource;
                whole.dstOffsets[1] = whole.srcOffsets[1];
                vkCmdBlitImage(m_commands, m_screenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_swapImages[m_image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole, VK_FILTER_NEAREST);
                barrier(m_swapImages[m_image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                vkEndCommandBuffer(m_commands);
                const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
                submit.waitSemaphoreCount = 1;
                submit.pWaitSemaphores = &f.acquired;
                submit.pWaitDstStageMask = &waitAt;
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &m_commands;
                submit.signalSemaphoreCount = 1;
                submit.pSignalSemaphores = &m_drawn[m_image];
                vkQueueSubmit(m_queue, 1, &submit, f.done);
                VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
                present.waitSemaphoreCount = 1;
                present.pWaitSemaphores = &m_drawn[m_image];
                present.swapchainCount = 1;
                present.pSwapchains = &m_swapchain;
                present.pImageIndices = &m_image;
                const VkResult shown = vkQueuePresentKHR(m_queue, &present);
                m_stale = m_stale || shown == VK_ERROR_OUT_OF_DATE_KHR || shown == VK_SUBOPTIMAL_KHR;
                m_last = m_current;
                m_frame = (m_frame + 1) % kFrames;
            }

            // --- Three dimensions: meshes are kept, and drawn once space is ported ---

            Mesh createMesh(const MeshVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount, bool dynamic) override
            {
                if (vertices == nullptr || indices == nullptr || vertexCount == 0 || vertexCount > 65536 || indexCount == 0)
                {
                    return {};
                }
                MeshSlot m;
                m.vertexCount = vertexCount;
                m.indexCount = indexCount;
                m.dynamic = dynamic;
                if (!makeBlock(m.vertices, vertexCount * sizeof(MeshVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) || !makeBlock(m.indices, indexCount * sizeof(u16), VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
                {
                    freeBlock(m.vertices);
                    freeBlock(m.indices);
                    return {};
                }
                memcpy(m.vertices.mapped, vertices, vertexCount * sizeof(MeshVertex));
                memcpy(m.indices.mapped, indices, indexCount * sizeof(u16));
                m_bufferBytes += m.vertices.size + m.indices.size;
                const Mesh handle = m_meshes.add(m);
                if (!handle)
                {
                    freeBlock(m.vertices);
                    freeBlock(m.indices);
                }
                return handle;
            }

            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 vertexCount) override
            {
                MeshSlot* m = m_meshes.get(handle);
                if (m && m->dynamic && vertices && vertexCount <= m->vertexCount)
                {
                    memcpy(m->vertices.mapped, vertices, vertexCount * sizeof(MeshVertex));
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= m->vertices.size + m->indices.size;
                    throwAway(m->vertices);
                    throwAway(m->indices);
                    m_meshes.remove(handle);
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                ViewUniforms u;
                fillView(u, view, false);   // the shadow map's rows go down, as Direct3D's do: the viewport turns over
                const TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                u.skyInfo[0] = sky ? 1.0f : 0.0f;
                u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                m_skyPicture = sky ? view.skyPicture : Texture();
                m_viewOffset = uniforms(&u, sizeof(u));
                // Nearer than all that was drawn before it.
                VkClearAttachment all = {};
                all.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                all.clearValue.depthStencil = { 1.0f, 0 };
                VkClearRect whole = { { { 0, 0 }, { m_width, m_height } }, 0, 1 };
                vkCmdClearAttachments(m_commands, 1, &all, 1, &whole);
                m_area = view.area;
                m_space = false;
            }

            void drawMesh(const MeshDraw& draw) override
            {
                NX_ASSERT(m_inFrame);
                const MeshSlot* m = m_meshes.get(draw.mesh);
                const TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const u32 count = m && draw.count == 0 && draw.first <= m->indexCount ? m->indexCount - draw.first : draw.count;
                if (m == nullptr || texture == nullptr || draw.first > m->indexCount || count > m->indexCount - draw.first || draw.lightCount > kMeshLights)
                {
                    m_current.rejected++;
                    return;
                }
                const u32 copies = m_copies ? m_copyCount : 1;
                const Program program = m_shadowing ? (m_copies ? Program::ShadowCopies : Program::Shadow) : (m_copies ? Program::MeshCopies : Program::Mesh);
                const bool lines = draw.lines && !m_shadowing && m_lines;
                VkPipeline chosen = space(program, m_shadowing ? Blend::None : draw.blend, lines);
                if (chosen == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                enterSpace();
                bindSpace(chosen);
                vkCmdSetCullMode(m_commands, !m_shadowing && draw.cull == Cull::Back && !draw.lines ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
                vkCmdSetDepthWriteEnable(m_commands, m_shadowing || draw.depthWrite);
                ObjectUniforms u;
                fillObject(u, draw);
                const u32 object = uniforms(&u, sizeof(u));
                const Texture maps[4] = { draw.normalMap, draw.materialMap, draw.emissiveMap, draw.occlusionMap };
                VkDescriptorSet set = spaceSet(*texture, draw.repeat, draw.physical ? maps : nullptr);
                if (set == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                const u32 offsets[kBlocks] = { m_viewOffset, object, 0, 0 };
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                const VkDeviceSize zero = 0;
                vkCmdBindVertexBuffers(m_commands, 0, 1, &m->vertices.buffer, &zero);
                if (m_copies)
                {
                    // Each copy's world and tint, a step for each.
                    Frame& f = m_frames[m_frame];
                    const VkDeviceSize bytes = static_cast<VkDeviceSize>(m_copyCount) * sizeof(MeshCopy);
                    if (f.copied + bytes > f.copies.size)
                    {
                        m_current.rejected++;
                        return;
                    }
                    memcpy(static_cast<u8*>(f.copies.mapped) + f.copied, m_copies, static_cast<size_t>(bytes));
                    const VkDeviceSize at = f.copied;
                    vkCmdBindVertexBuffers(m_commands, 1, 1, &f.copies.buffer, &at);
                    f.copied += bytes;
                }
                vkCmdBindIndexBuffer(m_commands, m->indices.buffer, 0, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(m_commands, count, copies, draw.first, 0, 0);
                m_current.draws++;
                m_current.triangles += count / 3 * copies;
            }

            void drawCopies(const MeshDraw& draw, const MeshCopy* copies, u32 count) override
            {
                if (count == 0)
                {
                    return;
                }
                if (draw.effect || count * sizeof(MeshCopy) > kCopyBytes)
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

            bool copiesAtOnce() const override { return true; }
            u32 lightsPerMesh() const override { return 8; }

            bool drawSky() override
            {
                return screen(Program::Sky, nullptr, 0);
            }

            bool drawField(const Field& field) override
            {
                FieldUniforms u;
                fillField(u, field);
                return screen(Program::Field, &u, sizeof(u));
            }

            u32 shadowLayers() const override { return 3; }
            bool pointShadows() const override { return true; }

            // Into a layer of the shadow map, or (for the faces of a light all round, layers 3 to 8) a quarter of the
            // fourth or fifth. What was being drawn on the screen goes on after endShadows.
            bool beginShadows(const Mat4& viewProjection, u32 layer) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                if (layer >= 9 || m_shadowImage == VK_NULL_HANDLE)
                {
                    return false;
                }
                const u32 face = layer >= 3 ? layer - 3 : 0;
                const int tile = layer >= 3 ? static_cast<int>(face % 4) : -1;
                const bool clear = layer < 3 || face % 4 == 0;
                const u32 slice = layer >= 3 ? 3 + face / 4 : layer;
                ViewUniforms u;
                memset(static_cast<void*>(&u), 0, sizeof(u));
                u.viewProjection = viewProjection;
                m_viewOffset = uniforms(&u, sizeof(u));
                endScreen();
                layerBarrier(slice, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
                VkRenderingAttachmentInfo depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                depth.imageView = m_shadowLayers[slice];
                depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                depth.clearValue.depthStencil = { 1.0f, 0 };
                VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, { kShadowSize, kShadowSize } };
                rendering.layerCount = 1;
                rendering.pDepthAttachment = &depth;
                vkCmdBeginRendering(m_commands, &rendering);
                const float size = static_cast<float>(tile < 0 ? kShadowSize : kShadowSize / 2);
                const float x = tile < 0 ? 0.0f : static_cast<float>((tile % 2) * (kShadowSize / 2));
                const float y = tile < 0 ? 0.0f : static_cast<float>((tile / 2) * (kShadowSize / 2));
                const VkViewport viewport = { x, y + size, size, -size, 0, 1 };
                vkCmdSetViewport(m_commands, 0, 1, &viewport);
                const VkRect2D all = { { 0, 0 }, { kShadowSize, kShadowSize } };
                vkCmdSetScissor(m_commands, 0, 1, &all);
                m_shadowing = true;
                m_shadowSlice = slice;
                m_bound = VK_NULL_HANDLE;
                m_space = true;   // its own viewport: nothing in space resets it meanwhile
                return true;
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadowing);
                vkCmdEndRendering(m_commands);
                layerBarrier(m_shadowSlice, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_shadowing = false;
                beginScreen(nullptr);
            }

            // The last picture drawn, read back from the engine's own, which is left ready to be copied from.
            bool capture(u8* pixels, size_t bytes) override
            {
                if (pixels == nullptr || m_screenImage == VK_NULL_HANDLE || bytes < static_cast<size_t>(m_width) * m_height * 4)
                {
                    return false;
                }
                vkDeviceWaitIdle(m_device);
                Block read;
                if (!makeBlock(read, static_cast<VkDeviceSize>(m_width) * m_height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT))
                {
                    return false;
                }
                VkCommandBuffer once = beginOnce();
                VkBufferImageCopy copy = {};
                copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                copy.imageExtent = { m_width, m_height, 1 };
                vkCmdCopyImageToBuffer(once, m_screenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read.buffer, 1, &copy);
                endOnce(once);
                memcpy(pixels, read.mapped, static_cast<size_t>(m_width) * m_height * 4);
                for (size_t i = 0; i < static_cast<size_t>(m_width) * m_height; i++)
                {
                    pixels[i * 4 + 3] = 255;
                }
                freeBlock(read);
                return true;
            }

            Stats stats() const override
            {
                Stats s = m_last;
                s.bufferBytes = m_bufferBytes;
                s.textureBytes = m_textureBytes;
                return s;
            }

            void setWait(bool wait) override
            {
                if (wait != m_wait)
                {
                    m_wait = wait;
                    m_stale = true;
                }
            }

        private:
            // --- Starting ---

            bool createInstance()
            {
                VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
                app.pApplicationName = "Nexgen Redux";
                app.pEngineName = "Nexgen Redux";
                app.apiVersion = VK_API_VERSION_1_3;
                std::vector<const char*> extensions = { VK_KHR_SURFACE_EXTENSION_NAME };
#if defined(_WIN32)
                extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif
                // NX_VULKAN_CHECK=1 turns on Khronos' checks, where they are installed, and says what they find.
                const char* check = getenv("NX_VULKAN_CHECK");
                const bool checking = check && check[0] == '1' && hasLayer("VK_LAYER_KHRONOS_validation");
                const char* layer = "VK_LAYER_KHRONOS_validation";
                if (checking)
                {
                    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
                VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
                info.pApplicationInfo = &app;
                info.enabledExtensionCount = static_cast<u32>(extensions.size());
                info.ppEnabledExtensionNames = extensions.data();
                info.enabledLayerCount = checking ? 1 : 0;
                info.ppEnabledLayerNames = &layer;
                if (vkCreateInstance(&info, nullptr, &m_instance) != VK_SUCCESS)
                {
                    NX_INFO("vulkan: no instance");
                    return false;
                }
                volkLoadInstance(m_instance);
                if (checking)
                {
                    VkDebugUtilsMessengerCreateInfoEXT messenger = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
                    messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                    messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                    messenger.pfnUserCallback = complain;
                    vkCreateDebugUtilsMessengerEXT(m_instance, &messenger, nullptr, &m_messenger);
                    NX_INFO("vulkan: checked by Khronos' validation");
                }
                return true;
            }

            static bool hasLayer(const char* name)
            {
                u32 count = 0;
                vkEnumerateInstanceLayerProperties(&count, nullptr);
                std::vector<VkLayerProperties> layers(count);
                vkEnumerateInstanceLayerProperties(&count, layers.data());
                for (const VkLayerProperties& l : layers)
                {
                    if (strcmp(l.layerName, name) == 0)
                    {
                        return true;
                    }
                }
                return false;
            }

            bool createSurface()
            {
#if defined(_WIN32)
                VkWin32SurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
                info.hinstance = GetModuleHandleW(nullptr);
                info.hwnd = m_window;
                if (vkCreateWin32SurfaceKHR(m_instance, &info, nullptr, &m_surface) == VK_SUCCESS)
                {
                    return true;
                }
#endif
                NX_INFO("vulkan: can't draw into this window");
                return false;
            }

            // The GPU that can show in the window, a card of its own before one built in.
            bool chooseGpu()
            {
                u32 count = 0;
                vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
                std::vector<VkPhysicalDevice> gpus(count);
                vkEnumeratePhysicalDevices(m_instance, &count, gpus.data());
                int best = -1;
                for (VkPhysicalDevice gpu : gpus)
                {
                    VkPhysicalDeviceProperties p;
                    vkGetPhysicalDeviceProperties(gpu, &p);
                    if (p.apiVersion < VK_API_VERSION_1_3)
                    {
                        continue;
                    }
                    u32 families = 0;
                    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, nullptr);
                    std::vector<VkQueueFamilyProperties> family(families);
                    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, family.data());
                    for (u32 i = 0; i < families; i++)
                    {
                        VkBool32 shows = VK_FALSE;
                        vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, m_surface, &shows);
                        if (!(family[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !shows)
                        {
                            continue;
                        }
                        const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
                        if (score > best)
                        {
                            best = score;
                            m_gpu = gpu;
                            m_family = i;
                            m_properties = p;
                        }
                        break;
                    }
                }
                if (m_gpu == VK_NULL_HANDLE)
                {
                    NX_INFO("vulkan: no GPU with 1.3 that can show in the window");
                    return false;
                }
                vkGetPhysicalDeviceMemoryProperties(m_gpu, &m_memory);
                NX_INFO("vulkan: %s, %u.%u", m_properties.deviceName, VK_API_VERSION_MAJOR(m_properties.apiVersion), VK_API_VERSION_MINOR(m_properties.apiVersion));
                return true;
            }

            bool createDevice()
            {
                VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
                features.pNext = &v13;
                vkGetPhysicalDeviceFeatures2(m_gpu, &features);
                if (!v13.dynamicRendering || !v13.synchronization2)
                {
                    NX_INFO("vulkan: the GPU can't draw without render passes");
                    return false;
                }
                VkPhysicalDeviceFeatures2 wanted = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                VkPhysicalDeviceVulkan13Features want13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
                want13.dynamicRendering = VK_TRUE;
                want13.synchronization2 = VK_TRUE;
                want13.shaderDemoteToHelperInvocation = v13.shaderDemoteToHelperInvocation;   // what discard becomes
                wanted.pNext = &want13;
                wanted.features.samplerAnisotropy = features.features.samplerAnisotropy;
                wanted.features.textureCompressionBC = features.features.textureCompressionBC;
                wanted.features.fillModeNonSolid = features.features.fillModeNonSolid;   // meshes drawn as lines
                wanted.features.depthClamp = features.features.depthClamp;               // shadows from what is behind the light
                m_lines = features.features.fillModeNonSolid == VK_TRUE;
                m_clamp = features.features.depthClamp == VK_TRUE;
                m_anisotropy = features.features.samplerAnisotropy == VK_TRUE;
                const float priority = 1;
                VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
                queue.queueFamilyIndex = m_family;
                queue.queueCount = 1;
                queue.pQueuePriorities = &priority;
                const char* swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
                VkDeviceCreateInfo info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
                info.pNext = &wanted;
                info.queueCreateInfoCount = 1;
                info.pQueueCreateInfos = &queue;
                info.enabledExtensionCount = 1;
                info.ppEnabledExtensionNames = &swapchain;
                if (vkCreateDevice(m_gpu, &info, nullptr, &m_device) != VK_SUCCESS)
                {
                    NX_INFO("vulkan: no device");
                    return false;
                }
                volkLoadDevice(m_device);
                vkGetDeviceQueue(m_device, m_family, 0, &m_queue);
                VkCommandPoolCreateInfo pool = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
                pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                pool.queueFamilyIndex = m_family;
                if (vkCreateCommandPool(m_device, &pool, nullptr, &m_commandPool) != VK_SUCCESS)
                {
                    return false;
                }
                // Depth and stencil together: 24 and 8 where the GPU has it, else 32 and 8.
                VkFormatProperties p;
                vkGetPhysicalDeviceFormatProperties(m_gpu, VK_FORMAT_D24_UNORM_S8_UINT, &p);
                m_depthFormat = (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
                return true;
            }

            void windowSize(u32& width, u32& height) const
            {
                width = height = 0;
#if defined(_WIN32)
                RECT r;
                if (GetClientRect(m_window, &r))
                {
                    width = static_cast<u32>(r.right - r.left);
                    height = static_cast<u32>(r.bottom - r.top);
                }
#endif
            }

            bool createSwapchain()
            {
                m_stale = false;
                VkSurfaceCapabilitiesKHR caps;
                vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_gpu, m_surface, &caps);
                u32 w = 0, h = 0;
                windowSize(w, h);
                if (caps.currentExtent.width != 0xFFFFFFFFu)
                {
                    w = caps.currentExtent.width;
                    h = caps.currentExtent.height;
                }
                if (w == 0 || h == 0)
                {
                    return false;
                }
                u32 count = 0;
                vkGetPhysicalDeviceSurfaceFormatsKHR(m_gpu, m_surface, &count, nullptr);
                std::vector<VkSurfaceFormatKHR> formats(count);
                vkGetPhysicalDeviceSurfaceFormatsKHR(m_gpu, m_surface, &count, formats.data());
                VkSurfaceFormatKHR format = formats.empty() ? VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } : formats[0];
                for (const VkSurfaceFormatKHR& f : formats)
                {
                    if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                    {
                        format = f;
                        break;
                    }
                }
                // Waiting for the display, unless asked not to: then as soon as it's ready, where it can be.
                VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
                if (!m_wait)
                {
                    vkGetPhysicalDeviceSurfacePresentModesKHR(m_gpu, m_surface, &count, nullptr);
                    std::vector<VkPresentModeKHR> modes(count);
                    vkGetPhysicalDeviceSurfacePresentModesKHR(m_gpu, m_surface, &count, modes.data());
                    for (VkPresentModeKHR m : modes)
                    {
                        mode = m == VK_PRESENT_MODE_IMMEDIATE_KHR || (m == VK_PRESENT_MODE_MAILBOX_KHR && mode != VK_PRESENT_MODE_IMMEDIATE_KHR) ? m : mode;
                    }
                }
                VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
                info.surface = m_surface;
                info.minImageCount = caps.minImageCount + 1 > caps.maxImageCount && caps.maxImageCount ? caps.maxImageCount : caps.minImageCount + 1;
                info.imageFormat = format.format;
                info.imageColorSpace = format.colorSpace;
                info.imageExtent = { w, h };
                info.imageArrayLayers = 1;
                info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
                info.preTransform = caps.currentTransform;
                info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
                info.presentMode = mode;
                info.clipped = VK_TRUE;
                if (vkCreateSwapchainKHR(m_device, &info, nullptr, &m_swapchain) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: no swapchain");
                    return false;
                }
                m_swapFormat = format.format;
                m_width = w;
                m_height = h;
                vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, nullptr);
                m_swapImages.resize(count);
                vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, m_swapImages.data());
                m_swapViews.resize(count);
                m_drawn.resize(count);
                for (u32 i = 0; i < count; i++)
                {
                    m_swapViews[i] = view(m_swapImages[i], m_swapFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1);
                    VkSemaphoreCreateInfo semaphore = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
                    vkCreateSemaphore(m_device, &semaphore, nullptr, &m_drawn[i]);
                }
                // Depth and stencil the screen's size.
                VkImageCreateInfo depth = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                depth.imageType = VK_IMAGE_TYPE_2D;
                depth.format = m_depthFormat;
                depth.extent = { w, h, 1 };
                depth.mipLevels = 1;
                depth.arrayLayers = 1;
                depth.samples = VK_SAMPLE_COUNT_1_BIT;
                depth.tiling = VK_IMAGE_TILING_OPTIMAL;
                depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
                if (vkCreateImage(m_device, &depth, nullptr, &m_depthImage) != VK_SUCCESS || !bindImage(m_depthImage, m_depthMemory))
                {
                    return false;
                }
                m_depthView = view(m_depthImage, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1);
                VkImageCreateInfo screen = depth;
                screen.format = kScreenFormat;
                screen.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                if (vkCreateImage(m_device, &screen, nullptr, &m_screenImage) != VK_SUCCESS || !bindImage(m_screenImage, m_screenMemory))
                {
                    return false;
                }
                m_screenView = view(m_screenImage, kScreenFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1);
                return true;
            }

            void freeSwapchain()
            {
                for (VkImageView v : m_swapViews)
                {
                    vkDestroyImageView(m_device, v, nullptr);
                }
                for (VkSemaphore s : m_drawn)
                {
                    vkDestroySemaphore(m_device, s, nullptr);
                }
                m_swapViews.clear();
                m_drawn.clear();
                m_swapImages.clear();
                vkDestroyImageView(m_device, m_screenView, nullptr);
                vkDestroyImage(m_device, m_screenImage, nullptr);
                vkFreeMemory(m_device, m_screenMemory, nullptr);
                m_screenView = VK_NULL_HANDLE;
                m_screenImage = VK_NULL_HANDLE;
                m_screenMemory = VK_NULL_HANDLE;
                vkDestroyImageView(m_device, m_depthView, nullptr);
                vkDestroyImage(m_device, m_depthImage, nullptr);
                vkFreeMemory(m_device, m_depthMemory, nullptr);
                m_depthView = VK_NULL_HANDLE;
                m_depthImage = VK_NULL_HANDLE;
                m_depthMemory = VK_NULL_HANDLE;
                vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
                m_swapchain = VK_NULL_HANDLE;
            }

            bool createFrames()
            {
                for (Frame& f : m_frames)
                {
                    VkCommandBufferAllocateInfo info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
                    info.commandPool = m_commandPool;
                    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                    info.commandBufferCount = 1;
                    VkFenceCreateInfo fence = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
                    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
                    VkSemaphoreCreateInfo semaphore = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
                    if (vkAllocateCommandBuffers(m_device, &info, &f.commands) != VK_SUCCESS || vkCreateFence(m_device, &fence, nullptr, &f.done) != VK_SUCCESS ||
                        vkCreateSemaphore(m_device, &semaphore, nullptr, &f.acquired) != VK_SUCCESS || !makeBlock(f.stream, kStreamVertices * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
                        !makeBlock(f.uniforms, kUniformBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) || !makeBlock(f.copies, kCopyBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
                    {
                        return false;
                    }
                }
                return true;
            }

            bool createFlat()
            {
                char error[2048] = "";
                std::vector<u32> vs, fs;
                if (!compile(kFlatVertex, kFlatFragment, vs, fs, error, sizeof(error)))
                {
                    NX_ERROR("vulkan: a shader wouldn't compile: %s", error);
                    return false;
                }
                m_flatVs = module(vs);
                m_flatFs = module(fs);
                VkDescriptorSetLayoutBinding binding = {};
                binding.binding = 0;
                binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                binding.descriptorCount = 1;
                binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                VkDescriptorSetLayoutCreateInfo set = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
                set.bindingCount = 1;
                set.pBindings = &binding;
                VkPushConstantRange push = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes };
                VkPipelineLayoutCreateInfo layout = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
                layout.setLayoutCount = 1;
                layout.pSetLayouts = &m_setLayout;
                layout.pushConstantRangeCount = 1;
                layout.pPushConstantRanges = &push;
                return m_flatVs && m_flatFs && vkCreateDescriptorSetLayout(m_device, &set, nullptr, &m_setLayout) == VK_SUCCESS &&
                       vkCreatePipelineLayout(m_device, &layout, nullptr, &m_layout) == VK_SUCCESS;
            }

            bool createWhite()
            {
                const u8 white[4] = { 255, 255, 255, 255 };
                m_white = createTexture(rgbaTexture(white, 1, 1));
                return static_cast<bool>(m_white);
            }

            VkShaderModule module(const std::vector<u32>& spirv)
            {
                VkShaderModuleCreateInfo info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
                info.codeSize = spirv.size() * 4;
                info.pCode = spirv.data();
                VkShaderModule m = VK_NULL_HANDLE;
                vkCreateShaderModule(m_device, &info, nullptr, &m);
                return m;
            }

            // The 2D pipeline for a blend, lines or triangles, and whether colour is written (not while marking a mask).
            // Everything else is set as each draw is made.
            VkPipeline flat(Blend blend, bool lines, bool colour)
            {
                const u32 key = (static_cast<u32>(blend) * 2 + (lines ? 1 : 0)) * 2 + (colour ? 1 : 0);
                if (key >= kFlatPipelines)
                {
                    return VK_NULL_HANDLE;
                }
                if (m_flat[key])
                {
                    return m_flat[key];
                }
                VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
                stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                stages[0].module = m_flatVs;
                stages[0].pName = "main";
                stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[1].module = m_flatFs;
                stages[1].pName = "main";
                const VkVertexInputBindingDescription binding = { 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
                const VkVertexInputAttributeDescription attributes[3] = {
                    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12 },
                    { 2, 0, VK_FORMAT_R32G32_SFLOAT, 16 },
                };
                VkPipelineVertexInputStateCreateInfo input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
                input.vertexBindingDescriptionCount = 1;
                input.pVertexBindingDescriptions = &binding;
                input.vertexAttributeDescriptionCount = 3;
                input.pVertexAttributeDescriptions = attributes;
                VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
                assembly.topology = lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
                viewport.viewportCount = 1;
                viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
                raster.polygonMode = VK_POLYGON_MODE_FILL;
                raster.lineWidth = 1;
                VkPipelineMultisampleStateCreateInfo samples = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
                samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo depth = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
                const BlendSpec b = blendSpec(blend);
                VkPipelineColorBlendAttachmentState attachment = {};
                attachment.blendEnable = blend != Blend::None;
                attachment.srcColorBlendFactor = factor(b.src);
                attachment.dstColorBlendFactor = factor(b.dst);
                attachment.colorBlendOp = operation(b.op);
                attachment.srcAlphaBlendFactor = factor(b.srcAlpha);
                attachment.dstAlphaBlendFactor = factor(b.dstAlpha);
                attachment.alphaBlendOp = operation(b.opAlpha);
                attachment.colorWriteMask = colour ? VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT : 0;
                VkPipelineColorBlendStateCreateInfo blending = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
                blending.attachmentCount = 1;
                blending.pAttachments = &attachment;
                const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                                   VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                                   VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
                                                   VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE };
                VkPipelineDynamicStateCreateInfo dynamics = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
                dynamics.dynamicStateCount = static_cast<u32>(sizeof(dynamic) / sizeof(dynamic[0]));
                dynamics.pDynamicStates = dynamic;
                VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachmentFormats = &kScreenFormat;
                rendering.depthAttachmentFormat = m_depthFormat;
                rendering.stencilAttachmentFormat = m_depthFormat;
                VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
                info.pNext = &rendering;
                info.stageCount = 2;
                info.pStages = stages;
                info.pVertexInputState = &input;
                info.pInputAssemblyState = &assembly;
                info.pViewportState = &viewport;
                info.pRasterizationState = &raster;
                info.pMultisampleState = &samples;
                info.pDepthStencilState = &depth;
                info.pColorBlendState = &blending;
                info.pDynamicState = &dynamics;
                info.layout = m_layout;
                if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &m_flat[key]) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: a pipeline wouldn't be made");
                    m_flat[key] = VK_NULL_HANDLE;
                }
                return m_flat[key];
            }

            static VkBlendFactor factor(BlendFactor f)
            {
                switch (f)
                {
                case BlendFactor::Zero: return VK_BLEND_FACTOR_ZERO;
                case BlendFactor::One: return VK_BLEND_FACTOR_ONE;
                case BlendFactor::SrcAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
                case BlendFactor::DestColor: return VK_BLEND_FACTOR_DST_COLOR;
                case BlendFactor::InvSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
                default: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                }
            }

            static VkBlendOp operation(BlendOp o)
            {
                return o == BlendOp::ReverseSubtract ? VK_BLEND_OP_REVERSE_SUBTRACT : o == BlendOp::Min ? VK_BLEND_OP_MIN : o == BlendOp::Max ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD;
            }

            // --- Drawing ---

            void setScissor(const Scissor& s)
            {
                i32 left = 0, top = 0, right = static_cast<i32>(m_width), bottom = static_cast<i32>(m_height);
                if (s.enabled)
                {
                    const i32 r = s.x + (s.width > 0 ? s.width : 0);
                    const i32 b = s.y + (s.height > 0 ? s.height : 0);
                    left = s.x > 0 ? s.x : 0;
                    top = s.y > 0 ? s.y : 0;
                    right = r < right ? r : right;
                    bottom = b < bottom ? b : bottom;
                }
                const VkRect2D rect = { { left, top }, { static_cast<u32>(right > left ? right - left : 0), static_cast<u32>(bottom > top ? bottom - top : 0) } };
                vkCmdSetScissor(m_commands, 0, 1, &rect);
            }

            // A picture to draw with, as this frame binds it.
            VkDescriptorSet picture(const TextureSlot& t, Filter filter)
            {
                VkDescriptorSet set = allocate(m_setLayout);
                if (set == VK_NULL_HANDLE)
                {
                    return set;
                }
                VkDescriptorImageInfo image = {};
                image.sampler = sampler(filter, t.wrap == Wrap::Usual ? Wrap::Clamp : t.wrap, t.anisotropy, t.mips > 1);
                image.imageView = t.view;
                image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                write.dstSet = set;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &image;
                vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
                return set;
            }

            // A set for this frame, from its pools: another pool when they are full.
            VkDescriptorSet allocate(VkDescriptorSetLayout layout)
            {
                Frame& f = m_frames[m_frame];
                VkDescriptorSet set = VK_NULL_HANDLE;
                for (;;)
                {
                    if (f.pool == f.pools.size())
                    {
                        const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * 4 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool } };
                        VkDescriptorPoolCreateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
                        info.maxSets = kSetsPerPool;
                        info.poolSizeCount = 2;
                        info.pPoolSizes = sizes;
                        VkDescriptorPool pool = VK_NULL_HANDLE;
                        if (vkCreateDescriptorPool(m_device, &info, nullptr, &pool) != VK_SUCCESS)
                        {
                            return VK_NULL_HANDLE;
                        }
                        f.pools.push_back(pool);
                    }
                    VkDescriptorSetAllocateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
                    info.descriptorPool = f.pools[f.pool];
                    info.descriptorSetCount = 1;
                    info.pSetLayouts = &layout;
                    if (vkAllocateDescriptorSets(m_device, &info, &set) == VK_SUCCESS)
                    {
                        return set;
                    }
                    f.pool++;   // full: the next, or a new one
                }
            }

            VkSampler sampler(Filter filter, Wrap wrap, u32 anisotropy, bool mips)
            {
                const u32 a = m_anisotropy ? (anisotropy > 16 ? 16 : anisotropy) : 0;
                const u32 key = ((static_cast<u32>(filter) * 4 + static_cast<u32>(wrap)) * 17 + a) * 2 + (mips ? 1 : 0);
                if (key < kSamplers && m_samplers[key])
                {
                    return m_samplers[key];
                }
                VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
                info.magFilter = info.minFilter = filter == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                info.mipmapMode = filter == Filter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
                const VkSamplerAddressMode address = wrap == Wrap::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : wrap == Wrap::Mirror ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                info.addressModeU = info.addressModeV = info.addressModeW = address;
                info.anisotropyEnable = a > 1 ? VK_TRUE : VK_FALSE;
                info.maxAnisotropy = static_cast<float>(a > 1 ? a : 1);
                info.maxLod = mips ? VK_LOD_CLAMP_NONE : 0;
                VkSampler s = VK_NULL_HANDLE;
                vkCreateSampler(m_device, &info, nullptr, &s);
                if (key < kSamplers)
                {
                    m_samplers[key] = s;
                }
                return s;
            }

            void barrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to, u32 mips = VK_REMAINING_MIP_LEVELS)
            {
                VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
                b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
                b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                b.oldLayout = from;
                b.newLayout = to;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = image;
                b.subresourceRange = { aspect, 0, mips, 0, VK_REMAINING_ARRAY_LAYERS };
                VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers = &b;
                vkCmdPipelineBarrier2(m_commands, &dependency);
            }

            // --- Memory ---

            int memoryType(u32 bits, VkMemoryPropertyFlags wanted) const
            {
                for (u32 i = 0; i < m_memory.memoryTypeCount; i++)
                {
                    if ((bits & (1u << i)) && (m_memory.memoryTypes[i].propertyFlags & wanted) == wanted)
                    {
                        return static_cast<int>(i);
                    }
                }
                return -1;
            }

            // Kept where the CPU can write it and the GPU read it: simple, and quick enough for what is streamed.
            bool makeBlock(Block& b, VkDeviceSize size, VkBufferUsageFlags usage)
            {
                VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
                info.size = size;
                info.usage = usage;
                info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                if (vkCreateBuffer(m_device, &info, nullptr, &b.buffer) != VK_SUCCESS)
                {
                    return false;
                }
                VkMemoryRequirements need;
                vkGetBufferMemoryRequirements(m_device, b.buffer, &need);
                const int type = memoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
                VkMemoryAllocateInfo allocate = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
                allocate.allocationSize = need.size;
                allocate.memoryTypeIndex = static_cast<u32>(type);
                if (type < 0 || vkAllocateMemory(m_device, &allocate, nullptr, &b.memory) != VK_SUCCESS)
                {
                    freeBlock(b);
                    return false;
                }
                vkBindBufferMemory(m_device, b.buffer, b.memory, 0);
                vkMapMemory(m_device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped);
                b.size = size;
                return true;
            }

            void freeBlock(Block& b)
            {
                if (b.buffer)
                {
                    vkDestroyBuffer(m_device, b.buffer, nullptr);
                }
                if (b.memory)
                {
                    vkFreeMemory(m_device, b.memory, nullptr);
                }
                b = Block();
            }

            void throwAway(Block& b)
            {
                if (b.buffer || b.memory)
                {
                    Garbage g;
                    g.buffer = b.buffer;
                    g.memory = b.memory;
                    m_frames[m_frame].garbage.push_back(g);
                }
                b = Block();
            }

            // What a frame threw away, now that the frames before it are done too.
            void collect(Frame& f)
            {
                for (const Garbage& g : f.garbage)
                {
                    vkDestroyImageView(m_device, g.view, nullptr);
                    vkDestroyImage(m_device, g.image, nullptr);
                    vkDestroyBuffer(m_device, g.buffer, nullptr);
                    vkFreeMemory(m_device, g.memory, nullptr);
                }
                f.garbage.clear();
            }

            bool bindImage(VkImage image, VkDeviceMemory& memory)
            {
                VkMemoryRequirements need;
                vkGetImageMemoryRequirements(m_device, image, &need);
                const int type = memoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
                VkMemoryAllocateInfo allocate = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
                allocate.allocationSize = need.size;
                allocate.memoryTypeIndex = static_cast<u32>(type);
                return type >= 0 && vkAllocateMemory(m_device, &allocate, nullptr, &memory) == VK_SUCCESS && vkBindImageMemory(m_device, image, memory, 0) == VK_SUCCESS;
            }

            VkImageView view(VkImage image, VkFormat format, VkImageAspectFlags aspect, u32 mips)
            {
                VkImageViewCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                info.image = image;
                info.viewType = VK_IMAGE_VIEW_TYPE_2D;
                info.format = format;
                info.subresourceRange = { aspect, 0, mips, 0, 1 };
                VkImageView v = VK_NULL_HANDLE;
                vkCreateImageView(m_device, &info, nullptr, &v);
                return v;
            }

            bool makeImage(TextureSlot& t)
            {
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = t.format;
                info.extent = { t.fullWidth, t.fullHeight, 1 };
                info.mipLevels = t.mips;
                info.arrayLayers = 1;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                if (vkCreateImage(m_device, &info, nullptr, &t.image) != VK_SUCCESS || !bindImage(t.image, t.memory))
                {
                    return false;
                }
                t.view = view(t.image, t.format, VK_IMAGE_ASPECT_COLOR_BIT, t.mips);
                return t.view != VK_NULL_HANDLE;
            }

            void freeTexture(TextureSlot& t)
            {
                vkDestroyImageView(m_device, t.view, nullptr);
                vkDestroyImage(m_device, t.image, nullptr);
                vkFreeMemory(m_device, t.memory, nullptr);
                freeBlock(t.staging);
                t = TextureSlot();
            }

            // The pixels in, through a buffer of their own, and the smaller copies made from them.
            bool upload(TextureSlot& t, const u8* pixels, size_t bytes)
            {
                Block staging;
                if (!makeBlock(staging, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
                {
                    return false;
                }
                memcpy(staging.mapped, pixels, bytes);
                const bool fine = copyIn(t, staging.buffer);
                freeBlock(staging);
                return fine;
            }

            bool copyIn(TextureSlot& t, VkBuffer from)
            {
                VkCommandBuffer once = beginOnce();
                if (once == VK_NULL_HANDLE)
                {
                    return false;
                }
                VkCommandBuffer drawing = m_commands;
                m_commands = once;
                barrier(t.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkBufferImageCopy copy = {};
                copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                copy.imageExtent = { t.fullWidth, t.fullHeight, 1 };
                vkCmdCopyBufferToImage(once, from, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                // Each smaller copy from the one before.
                i32 w = static_cast<i32>(t.fullWidth), h = static_cast<i32>(t.fullHeight);
                for (u32 level = 1; level < t.mips; level++)
                {
                    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
                    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                    b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                    b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    b.image = t.image;
                    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 1, 0, 1 };
                    VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                    dependency.imageMemoryBarrierCount = 1;
                    dependency.pImageMemoryBarriers = &b;
                    vkCmdPipelineBarrier2(once, &dependency);
                    const i32 nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
                    VkImageBlit blit = {};
                    blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1 };
                    blit.srcOffsets[1] = { w, h, 1 };
                    blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
                    blit.dstOffsets[1] = { nw, nh, 1 };
                    vkCmdBlitImage(once, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
                    b.subresourceRange.baseMipLevel = level - 1;
                    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    b.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                    b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                    b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                    vkCmdPipelineBarrier2(once, &dependency);
                    w = nw;
                    h = nh;
                }
                // The last (or only) level, ready to be read.
                VkImageMemoryBarrier2 last = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
                last.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                last.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                last.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                last.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                last.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                last.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                last.srcQueueFamilyIndex = last.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                last.image = t.image;
                last.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, t.mips - 1, 1, 0, 1 };
                VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers = &last;
                vkCmdPipelineBarrier2(once, &dependency);
                const bool fine = endOnce(once);
                m_commands = drawing;
                return fine;
            }

            // Commands made and run at once, and waited for: for what is loaded, not for each frame.
            VkCommandBuffer beginOnce()
            {
                VkCommandBufferAllocateInfo info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
                info.commandPool = m_commandPool;
                info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                info.commandBufferCount = 1;
                VkCommandBuffer once = VK_NULL_HANDLE;
                if (vkAllocateCommandBuffers(m_device, &info, &once) != VK_SUCCESS)
                {
                    return VK_NULL_HANDLE;
                }
                VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
                begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(once, &begin);
                return once;
            }

            bool endOnce(VkCommandBuffer once)
            {
                vkEndCommandBuffer(once);
                VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &once;
                const bool fine = vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(m_queue) == VK_SUCCESS;
                vkFreeCommandBuffers(m_device, m_commandPool, 1, &once);
                return fine;
            }

            // --- The screen's drawing, stopped and begun again around what is drawn elsewhere ---

            // clear: the colour to clear it to, at the start of a frame; otherwise it goes on from what it has.
            void beginScreen(const Color* clear)
            {
                VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                color.imageView = m_screenView;
                color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                if (clear)
                {
                    color.clearValue.color = { { clear->r, clear->g, clear->b, clear->a } };
                }
                VkRenderingAttachmentInfo depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                depth.imageView = m_depthView;
                depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                depth.clearValue.depthStencil = { 1.0f, 0 };
                VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, { m_width, m_height } };
                rendering.layerCount = 1;
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachments = &color;
                rendering.pDepthAttachment = &depth;
                rendering.pStencilAttachment = &depth;
                vkCmdBeginRendering(m_commands, &rendering);
                m_bound = VK_NULL_HANDLE;
                m_space = true;   // so that the next 2D draw sets the whole screen's viewport
                leaveSpace();
            }

            void endScreen() { vkCmdEndRendering(m_commands); }

            // The viewport for space: the view's area, or all of it; and back for 2D.
            void enterSpace()
            {
                if (m_space || m_shadowing)
                {
                    return;
                }
                const Scissor a = m_area.enabled ? m_area : Scissor{ true, 0, 0, static_cast<i32>(m_width), static_cast<i32>(m_height) };
                const VkViewport viewport = { static_cast<float>(a.x), static_cast<float>(a.y + a.height), static_cast<float>(a.width), -static_cast<float>(a.height), 0, 1 };
                vkCmdSetViewport(m_commands, 0, 1, &viewport);
                setScissor(a);
                m_space = true;
            }

            void leaveSpace()
            {
                if (!m_space || m_shadowing)
                {
                    return;
                }
                const VkViewport viewport = { 0, static_cast<float>(m_height), static_cast<float>(m_width), -static_cast<float>(m_height), 0, 1 };
                vkCmdSetViewport(m_commands, 0, 1, &viewport);
                m_space = false;
            }

            // What every draw in space has the same: set as its pipeline is bound.
            void bindSpace(VkPipeline chosen)
            {
                if (m_bound != chosen)
                {
                    vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, chosen);
                    m_bound = chosen;
                }
                vkCmdSetPrimitiveTopology(m_commands, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                vkCmdSetFrontFace(m_commands, VK_FRONT_FACE_COUNTER_CLOCKWISE);
                vkCmdSetDepthTestEnable(m_commands, VK_TRUE);
                vkCmdSetDepthCompareOp(m_commands, VK_COMPARE_OP_LESS_OR_EQUAL);
                vkCmdSetStencilTestEnable(m_commands, VK_FALSE);
                vkCmdSetStencilOp(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);
                vkCmdSetStencilCompareMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0xFF);
                vkCmdSetStencilWriteMask(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
                vkCmdSetStencilReference(m_commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
                if (m_shadowing)
                {
                    vkCmdSetDepthBias(m_commands, 4.0f, 0.0f, 2.0f);   // pushed away a little, so that a surface doesn't shade itself
                }
            }

            // A block for the shaders in space, in this frame's ring: its offset.
            u32 uniforms(const void* data, size_t size)
            {
                Frame& f = m_frames[m_frame];
                const VkDeviceSize align = m_properties.limits.minUniformBufferOffsetAlignment ? m_properties.limits.minUniformBufferOffsetAlignment : 256;
                const VkDeviceSize at = (f.used + align - 1) / align * align;
                if (at + kBlockBytes > f.uniforms.size)
                {
                    NX_WARN("vulkan: more blocks of uniforms in a frame than there is room for");
                    return 0;
                }
                memset(static_cast<u8*>(f.uniforms.mapped) + at, 0, kBlockBytes);
                memcpy(static_cast<u8*>(f.uniforms.mapped) + at, data, size);
                f.used = at + kBlockBytes;
                return static_cast<u32>(at);
            }

            // The set a draw in space reads: the blocks, its picture, the shadow map, a volume, its material's maps and
            // the sky's picture. White, or nothing, for those it hasn't.
            VkDescriptorSet spaceSet(const TextureSlot& texture, bool repeat, const Texture* maps)
            {
                VkDescriptorSet set = allocate(m_spaceSetLayout);
                if (set == VK_NULL_HANDLE)
                {
                    return set;
                }
                const TextureSlot* white = m_textures.get(m_white);
                const TextureSlot* sky = m_skyPicture ? m_textures.get(m_skyPicture) : nullptr;
                VkDescriptorBufferInfo blocks[kBlocks];
                for (u32 b = 0; b < kBlocks; b++)
                {
                    blocks[b] = { m_frames[m_frame].uniforms.buffer, 0, kBlockBytes };
                }
                VkDescriptorImageInfo images[kSpaceBindings - kBlocks] = {};
                const VkSampler usual = sampler(Filter::Linear, repeat ? Wrap::Repeat : Wrap::Clamp, texture.anisotropy, texture.mips > 1);
                const auto put = [&](u32 binding, const TextureSlot* t, VkSampler s)
                {
                    const TextureSlot* use = t ? t : white;
                    images[binding - kBlocks] = { s, use->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                };
                put(4, &texture, usual);
                images[5 - kBlocks] = { m_shadowSampler, m_shadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                images[6 - kBlocks] = { sampler(Filter::Linear, Wrap::Repeat, 0, false), m_volumeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                for (u32 k = 0; k < 4; k++)
                {
                    put(7 + k, maps && maps[k] ? m_textures.get(maps[k]) : nullptr, usual);
                }
                put(11, sky, sampler(Filter::Linear, Wrap::Repeat, 0, sky && sky->mips > 1));
                put(12, nullptr, usual);
                put(13, nullptr, usual);
                put(14, nullptr, usual);
                VkWriteDescriptorSet writes[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
                writes[0].dstSet = set;
                writes[0].dstBinding = 0;
                writes[0].descriptorCount = kBlocks;
                writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                writes[0].pBufferInfo = blocks;
                writes[1].dstSet = set;
                writes[1].dstBinding = kBlocks;
                writes[1].descriptorCount = kSpaceBindings - kBlocks;
                writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[1].pImageInfo = images;
                vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
                return set;
            }

            // Over the whole view, for the sky and shapes by distance: OpenGL's screen pass.
            bool screen(Program program, const void* field, size_t size)
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                VkPipeline chosen = space(program, Blend::None, false);
                const TextureSlot* white = m_textures.get(m_white);
                VkDescriptorSet set = chosen ? spaceSet(*white, false, nullptr) : VK_NULL_HANDLE;
                if (set == VK_NULL_HANDLE)
                {
                    return false;
                }
                enterSpace();
                bindSpace(chosen);
                vkCmdSetCullMode(m_commands, VK_CULL_MODE_NONE);
                vkCmdSetDepthWriteEnable(m_commands, program == Program::Field);
                const u32 offsets[kBlocks] = { m_viewOffset, 0, field ? uniforms(field, size) : 0, 0 };
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                vkCmdDraw(m_commands, 3, 1, 0, 0);
                m_current.draws++;
                return true;
            }

            void layerBarrier(u32 slice, VkImageLayout from, VkImageLayout to)
            {
                VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
                b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
                b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                b.oldLayout = from;
                b.newLayout = to;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = m_shadowImage;
                b.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, slice, 1 };
                VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers = &b;
                vkCmdPipelineBarrier2(m_commands, &dependency);
            }

            // --- Space's shaders, pipelines and shadow map ---

            bool createSpace()
            {
                using namespace shaders;
                // OpenGL's programs: its vertex shader after kMeshCommon; its shading and fragment shader after it too.
                struct Source
                {
                    const char* vertex[2];
                    const char* shading[2];
                    const char* fragment;
                };
                const Source sources[kPrograms] = {
                    { { kMeshVertex, "" }, { kShade, kMeshFinish }, kMeshFragment },
                    { { kCopies, kMeshVertex }, { kShade, kMeshFinish }, kMeshFragment },
                    { { kShadowVertex, "" }, { "", "" }, kShadowFragment },
                    { { kCopies, kShadowVertex }, { "", "" }, kShadowFragment },
                    { { kScreenVertex, "" }, { kShade, "" }, kSkyFragment },
                    { { kScreenVertex, "" }, { kShade, "" }, kFieldFragment },
                };
                char error[4096] = "";
                for (u32 p = 0; p < kPrograms; p++)
                {
                    const char* vertex[3] = { kMeshCommon, sources[p].vertex[0], sources[p].vertex[1] };
                    const char* fragment[4] = { kMeshCommon, sources[p].shading[0], sources[p].shading[1], sources[p].fragment };
                    const std::string vs = vulkanShader(vertex, 3), fs = vulkanShader(fragment, 4);
                    std::vector<u32> v, f;
                    if (!compile(vs.c_str(), fs.c_str(), v, f, error, sizeof(error)))
                    {
                        NX_ERROR("vulkan: space's shader %u wouldn't compile: %.1500s", p, error);
                        return false;
                    }
                    m_spaceModules[p * 2] = module(v);
                    m_spaceModules[p * 2 + 1] = module(f);
                }
                // One set for them all: the blocks, each at an offset given as it is bound; then the pictures.
                VkDescriptorSetLayoutBinding bindings[kSpaceBindings] = {};
                for (u32 b = 0; b < kSpaceBindings; b++)
                {
                    bindings[b].binding = b;
                    bindings[b].descriptorType = b < kBlocks ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    bindings[b].descriptorCount = 1;
                    bindings[b].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
                }
                VkDescriptorSetLayoutCreateInfo set = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
                set.bindingCount = kSpaceBindings;
                set.pBindings = bindings;
                if (vkCreateDescriptorSetLayout(m_device, &set, nullptr, &m_spaceSetLayout) != VK_SUCCESS)
                {
                    return false;
                }
                VkPipelineLayoutCreateInfo layout = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
                layout.setLayoutCount = 1;
                layout.pSetLayouts = &m_spaceSetLayout;
                if (vkCreatePipelineLayout(m_device, &layout, nullptr, &m_spaceLayout) != VK_SUCCESS)
                {
                    return false;
                }
                // The shadow map: the sun far and near, a spotlight, and a light all round's six faces in two more.
                VkImageCreateInfo map = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                map.imageType = VK_IMAGE_TYPE_2D;
                map.format = VK_FORMAT_D32_SFLOAT;
                map.extent = { kShadowSize, kShadowSize, 1 };
                map.mipLevels = 1;
                map.arrayLayers = kShadowSlices;
                map.samples = VK_SAMPLE_COUNT_1_BIT;
                map.tiling = VK_IMAGE_TILING_OPTIMAL;
                map.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                if (vkCreateImage(m_device, &map, nullptr, &m_shadowImage) != VK_SUCCESS || !bindImage(m_shadowImage, m_shadowMemory))
                {
                    return false;
                }
                VkImageViewCreateInfo all = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                all.image = m_shadowImage;
                all.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
                all.format = VK_FORMAT_D32_SFLOAT;
                all.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, kShadowSlices };
                vkCreateImageView(m_device, &all, nullptr, &m_shadowView);
                for (u32 i = 0; i < kShadowSlices; i++)
                {
                    VkImageViewCreateInfo one = all;
                    one.viewType = VK_IMAGE_VIEW_TYPE_2D;
                    one.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1 };
                    vkCreateImageView(m_device, &one, nullptr, &m_shadowLayers[i]);
                }
                // Compared as it is read, softened between pixels.
                VkSamplerCreateInfo compare = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
                compare.magFilter = compare.minFilter = VK_FILTER_LINEAR;
                compare.addressModeU = compare.addressModeV = compare.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                compare.compareEnable = VK_TRUE;
                compare.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
                vkCreateSampler(m_device, &compare, nullptr, &m_shadowSampler);
                // A volume of one white pixel, for draws that have none.
                VkImageCreateInfo volume = map;
                volume.imageType = VK_IMAGE_TYPE_3D;
                volume.format = VK_FORMAT_R8G8B8A8_UNORM;
                volume.extent = { 1, 1, 1 };
                volume.arrayLayers = 1;
                volume.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if (vkCreateImage(m_device, &volume, nullptr, &m_volumeImage) != VK_SUCCESS || !bindImage(m_volumeImage, m_volumeMemory))
                {
                    return false;
                }
                VkImageViewCreateInfo volumeView = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                volumeView.image = m_volumeImage;
                volumeView.viewType = VK_IMAGE_VIEW_TYPE_3D;
                volumeView.format = VK_FORMAT_R8G8B8A8_UNORM;
                volumeView.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vkCreateImageView(m_device, &volumeView, nullptr, &m_volumeView);
                // Both ready to be read: the shadow map's layers before anything is drawn into them, the volume white.
                VkCommandBuffer once = beginOnce();
                VkCommandBuffer drawing = m_commands;
                m_commands = once;
                barrier(m_shadowImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                barrier(m_volumeImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                const VkClearColorValue white = { { 1, 1, 1, 1 } };
                const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vkCmdClearColorImage(once, m_volumeImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &white, 1, &range);
                barrier(m_volumeImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_commands = drawing;
                return endOnce(once);
            }

            // A pipeline in space: a program, how it blends, and whether as lines. Into the screen, or (shadows) only
            // the shadow map's depth.
            VkPipeline space(Program program, Blend blend, bool lines)
            {
                const u32 key = (static_cast<u32>(program) * static_cast<u32>(Blend::Count) + static_cast<u32>(blend)) * 2 + (lines ? 1 : 0);
                if (key >= kSpacePipelines)
                {
                    return VK_NULL_HANDLE;
                }
                if (m_spacePipelines[key])
                {
                    return m_spacePipelines[key];
                }
                const u32 p = static_cast<u32>(program);
                const bool shadow = program == Program::Shadow || program == Program::ShadowCopies;
                const bool copies = program == Program::MeshCopies || program == Program::ShadowCopies;
                const bool screenPass = program == Program::Sky || program == Program::Field;
                VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
                stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                stages[0].module = m_spaceModules[p * 2];
                stages[0].pName = "main";
                stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[1].module = m_spaceModules[p * 2 + 1];
                stages[1].pName = "main";
                const VkVertexInputBindingDescription vertexBindings[2] = { { 0, sizeof(MeshVertex), VK_VERTEX_INPUT_RATE_VERTEX }, { 1, sizeof(MeshCopy), VK_VERTEX_INPUT_RATE_INSTANCE } };
                VkVertexInputAttributeDescription attributes[9] = {
                    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 },
                    { 2, 0, VK_FORMAT_R8G8B8A8_UNORM, 24 },
                    { 3, 0, VK_FORMAT_R32G32_SFLOAT, 28 },
                    { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
                    { 5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
                    { 6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32 },
                    { 7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48 },
                    { 8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64 },
                };
                // Shadows read only where each vertex is (and, for copies, each copy's world); the screen pass nothing.
                u32 attributeCount = screenPass ? 0 : shadow ? 1 : 4;
                if (copies)
                {
                    if (shadow)
                    {
                        for (u32 k = 0; k < 5; k++)
                        {
                            attributes[1 + k] = attributes[4 + k];   // each copy's world, and its tint, which the shader declares
                        }
                        attributeCount = 6;
                    }
                    else
                    {
                        attributeCount = 9;
                    }
                }
                VkPipelineVertexInputStateCreateInfo input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
                input.vertexBindingDescriptionCount = screenPass ? 0 : copies ? 2 : 1;
                input.pVertexBindingDescriptions = vertexBindings;
                input.vertexAttributeDescriptionCount = attributeCount;
                input.pVertexAttributeDescriptions = attributes;
                VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
                assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
                viewport.viewportCount = 1;
                viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
                raster.polygonMode = lines ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
                raster.lineWidth = 1;
                raster.depthBiasEnable = shadow ? VK_TRUE : VK_FALSE;
                raster.depthClampEnable = shadow && m_clamp ? VK_TRUE : VK_FALSE;
                VkPipelineMultisampleStateCreateInfo samples = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
                samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo depth = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
                const BlendSpec b = blendSpec(blend);
                VkPipelineColorBlendAttachmentState attachment = {};
                attachment.blendEnable = blend != Blend::None;
                attachment.srcColorBlendFactor = factor(b.src);
                attachment.dstColorBlendFactor = factor(b.dst);
                attachment.colorBlendOp = operation(b.op);
                attachment.srcAlphaBlendFactor = factor(b.srcAlpha);
                attachment.dstAlphaBlendFactor = factor(b.dstAlpha);
                attachment.alphaBlendOp = operation(b.opAlpha);
                attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                VkPipelineColorBlendStateCreateInfo blending = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
                blending.attachmentCount = shadow ? 0 : 1;
                blending.pAttachments = &attachment;
                const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                                   VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                                   VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
                                                   VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
                                                   VK_DYNAMIC_STATE_DEPTH_BIAS };
                VkPipelineDynamicStateCreateInfo dynamics = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
                dynamics.dynamicStateCount = static_cast<u32>(sizeof(dynamic) / sizeof(dynamic[0])) - (shadow ? 0 : 1);
                dynamics.pDynamicStates = dynamic;
                const VkFormat shadowFormat = VK_FORMAT_D32_SFLOAT;
                VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
                rendering.colorAttachmentCount = shadow ? 0 : 1;
                rendering.pColorAttachmentFormats = &kScreenFormat;
                rendering.depthAttachmentFormat = shadow ? shadowFormat : m_depthFormat;
                rendering.stencilAttachmentFormat = shadow ? VK_FORMAT_UNDEFINED : m_depthFormat;
                VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
                info.pNext = &rendering;
                info.stageCount = 2;
                info.pStages = stages;
                info.pVertexInputState = &input;
                info.pInputAssemblyState = &assembly;
                info.pViewportState = &viewport;
                info.pRasterizationState = &raster;
                info.pMultisampleState = &samples;
                info.pDepthStencilState = &depth;
                info.pColorBlendState = &blending;
                info.pDynamicState = &dynamics;
                info.layout = m_spaceLayout;
                if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &m_spacePipelines[key]) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: a pipeline in space wouldn't be made");
                    m_spacePipelines[key] = VK_NULL_HANDLE;
                }
                return m_spacePipelines[key];
            }

            static constexpr u32 kFlatPipelines = static_cast<u32>(Blend::Count) * 4;
            static constexpr u32 kSamplers = 2 * 4 * 17 * 2;

#if defined(_WIN32)
            HWND m_window = nullptr;
#endif
            bool m_glslang = false;
            VkInstance m_instance = VK_NULL_HANDLE;
            VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
            VkSurfaceKHR m_surface = VK_NULL_HANDLE;
            VkPhysicalDevice m_gpu = VK_NULL_HANDLE;
            VkPhysicalDeviceProperties m_properties = {};
            VkPhysicalDeviceMemoryProperties m_memory = {};
            u32 m_family = 0;
            VkDevice m_device = VK_NULL_HANDLE;
            VkQueue m_queue = VK_NULL_HANDLE;
            VkCommandPool m_commandPool = VK_NULL_HANDLE;
            bool m_anisotropy = false;

            VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
            VkFormat m_swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
            std::vector<VkImage> m_swapImages;
            std::vector<VkImageView> m_swapViews;
            std::vector<VkSemaphore> m_drawn;   // a picture drawn, to be shown: one each
            // What is drawn into, the screen's size: copied to the swapchain's at the end of each frame, read back by
            // capture, and (later) read by effects.
            VkImage m_screenImage = VK_NULL_HANDLE;
            VkDeviceMemory m_screenMemory = VK_NULL_HANDLE;
            VkImageView m_screenView = VK_NULL_HANDLE;
            static constexpr VkFormat kScreenFormat = VK_FORMAT_R8G8B8A8_UNORM;
            VkFormat m_depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
            VkImage m_depthImage = VK_NULL_HANDLE;
            VkDeviceMemory m_depthMemory = VK_NULL_HANDLE;
            VkImageView m_depthView = VK_NULL_HANDLE;
            u32 m_width = 0, m_height = 0;
            bool m_stale = false;   // the swapchain no longer fits
            bool m_wait = true;

            Frame m_frames[kFrames];
            u32 m_frame = 0;
            u32 m_image = 0;
            VkCommandBuffer m_commands = VK_NULL_HANDLE;
            bool m_inFrame = false;
            u32 m_streamed = 0;
            VkPipeline m_bound = VK_NULL_HANDLE;

            VkShaderModule m_flatVs = VK_NULL_HANDLE, m_flatFs = VK_NULL_HANDLE;
            VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
            VkPipelineLayout m_layout = VK_NULL_HANDLE;
            VkPipeline m_flat[kFlatPipelines] = {};
            VkSampler m_samplers[kSamplers] = {};

            HandlePool<BufferSlot, BufferTag> m_buffers;
            HandlePool<PipelineDesc, PipelineTag> m_pipelines;
            HandlePool<TextureSlot, TextureTag> m_textures;
            HandlePool<MeshSlot, MeshTag> m_meshes;
            Texture m_white;

            // Space.
            static constexpr VkDeviceSize kUniformBytes = 8u * 1024 * 1024;   // a frame's blocks of uniforms
            static constexpr VkDeviceSize kBlockBytes = 2048;                  // room for the largest block
            static constexpr VkDeviceSize kCopyBytes = 4u * 1024 * 1024;       // a frame's copies
            static constexpr u32 kShadowSlices = 5;
            static constexpr u32 kSpacePipelines = static_cast<u32>(Program::Count) * static_cast<u32>(Blend::Count) * 2;
            VkShaderModule m_spaceModules[kPrograms * 2] = {};
            VkDescriptorSetLayout m_spaceSetLayout = VK_NULL_HANDLE;
            VkPipelineLayout m_spaceLayout = VK_NULL_HANDLE;
            VkPipeline m_spacePipelines[kSpacePipelines] = {};
            VkImage m_shadowImage = VK_NULL_HANDLE;
            VkDeviceMemory m_shadowMemory = VK_NULL_HANDLE;
            VkImageView m_shadowView = VK_NULL_HANDLE;
            VkImageView m_shadowLayers[kShadowSlices] = {};
            VkSampler m_shadowSampler = VK_NULL_HANDLE;
            VkImage m_volumeImage = VK_NULL_HANDLE;
            VkDeviceMemory m_volumeMemory = VK_NULL_HANDLE;
            VkImageView m_volumeView = VK_NULL_HANDLE;
            u32 m_viewOffset = 0;
            Texture m_skyPicture;
            Scissor m_area;
            bool m_space = false;       // the viewport is space's, not the whole screen's
            bool m_shadowing = false;
            u32 m_shadowSlice = 0;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            bool m_lines = false, m_clamp = false;
            Stats m_current, m_last;
            size_t m_bufferBytes = 0, m_textureBytes = 0;
        };
    }

    Device* createVulkanDevice(void* nativeWindow)
    {
        VulkanDevice* device = create<VulkanDevice>(MemTag::General);
        if (device && !device->init(nativeWindow))
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
