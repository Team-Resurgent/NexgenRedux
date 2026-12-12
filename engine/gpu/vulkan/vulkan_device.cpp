// Vulkan, on Windows, Linux (X11) and Android: a port of the OpenGL device, its shaders GLSL compiled to SPIR-V by glslang as it
// starts. It follows Direct3D's ways, which Vulkan shares: depth from 0 to 1, pictures top row first; the viewport is
// turned over so that y goes up in clip space, as everywhere else. Vulkan 1.3 is asked for: drawing without render
// passes, and nearly all state set as it is drawn, so pipelines differ only in how they blend.
//
// It draws all that Direct3D 11 does: the screen, 2D drawing (blending, scissor, stencil), textures and capture; space:
// meshes and their copies, lit as everywhere else, shadows (the sun's, a spotlight's, a light all round's), the sky and
// shapes by distance; many samples to a pixel. Space uses OpenGL's own shaders (gpu/gl/mesh_shaders.h), made Vulkan's as they are compiled (vulkanShader below), so
// that the two keep one source. Pictures drawn into: one image each, top row first, with depth and stencil of its own.
// Effects, blur, bloom, grading, light brighter than white, how a view in space is finished and particles on the GPU
// are OpenGL's too: passes over the screen as OpenGL makes them, read top row first (see vulkanShader). Where the GPU
// has ray queries, space is traced by rays too: each mesh's triangles in an acceleration structure of their own, the
// scene's built each frame from them (traceScene), read by the shaders under NX_RAYS.

#include "gpu/gpu.h"
#include "gpu/common.h"
#include "gpu/effect_source.h"
#include "gpu/gl/mesh_shaders.h"
#include "gpu/gl/space_shaders.h"
#include "platform/gl_window.h"
#include "gpu/spirv/shader_compiler.h"
#include "gpu/mesh_uniforms.h"
#include "gpu/windows_display.h"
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


#include <stdlib.h>
#include <string.h>

#if defined(__ANDROID__)
#include <android/native_window.h>
#elif defined(__linux__)
// X11's surface, without X11's headers (whose None and Always would undo the engine's): Window is an XID, an unsigned
// long, and the struct is VkXlibSurfaceCreateInfoKHR's.
namespace
{
    struct XlibSurfaceInfo
    {
        VkStructureType sType;
        const void* pNext;
        VkFlags flags;
        void* dpy;
        unsigned long window;
    };
    using CreateXlibSurface = VkResult(VKAPI_PTR*)(VkInstance, const XlibSurfaceInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);
    constexpr VkStructureType kXlibSurfaceInfo = static_cast<VkStructureType>(1000004000);   // VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR
}
#endif

#include <algorithm>
#include <string>
#include <vector>

namespace nx::gpu
{
    namespace
    {
        using namespace spirv;
        constexpr u32 kFrames = 2;             // frames that may be in flight at once
        constexpr u32 kSetsPerPool = 4096;     // pictures bound in one pool of a frame's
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
            Block staging;   // a dynamic one's next pixels, a whole picture's room for each frame in flight
            u64 uploaded = ~0ull;   // the frame whose uploads copy it in, once
            // A picture drawn into (Assets::target) has depth and stencil of its own too.
            VkImage depthImage = VK_NULL_HANDLE;
            VkDeviceMemory depthMemory = VK_NULL_HANDLE;
            VkImageView depthView = VK_NULL_HANDLE;
            bool volume = false;   // three dimensions: createVolume's
        };

        // A picture of the GPU's own, for passes: what effects read and write between.
        struct Work
        {
            VkImage image = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VkFormat format = VK_FORMAT_UNDEFINED;
            u32 width = 0, height = 0;
            bool drawnOnly = false;   // a swapchain's picture: kept ready to draw into, never read
        };

        struct EffectSlot
        {
            EffectKind kind = EffectKind::Picture;
            VkShaderModule modules[2] = {};   // vertex, fragment
            Texture extras[2];
        };

        // Particles: places and speeds (age and life in w) in two pictures, and the two they become each step.
        struct SwarmSlot
        {
            bool used = false;
            u32 side = 0, current = 0, next = 0;
            Work state[2][2];
        };

        constexpr u32 kSwarms = 16;
        constexpr u32 kFreshMost = 65536;

        // Many samples to a pixel: colour and depth, brought to one a pixel at endSmooth.
        struct Smooth
        {
            Work color, depth;
            u32 samples = 0;
        };

        struct MeshSlot
        {
            Block vertices, indices;
            // A dynamic one's other vertices: each frame's changes go into the one the frame before isn't drawing from.
            Block spare;
            u64 swapped = ~0ull;   // the frame they were last swapped in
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
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkShaderModule module = VK_NULL_HANDLE;
            VkAccelerationStructureKHR structure = VK_NULL_HANDLE;
            VkFramebuffer framebuffer = VK_NULL_HANDLE;
        };

        // Before 1.3, a render pass for what is drawn into, by its formats, samples and each attachment's load and store.
        constexpr u32 kMostColors = 2;
        struct PassKey
        {
            u32 colors;
            VkFormat formats[kMostColors];
            VkFormat depth;
            u32 samples;
            VkAttachmentLoadOp loads[kMostColors + 1];
            VkAttachmentStoreOp stores[kMostColors + 1];
        };
        struct RenderPass
        {
            PassKey key;
            VkRenderPass pass;
        };

        // A mesh's triangles as rays see them: some of its indices, in an acceleration structure of their own.
        struct Blas
        {
            Mesh mesh;
            u32 first = 0, count = 0;
            VkAccelerationStructureKHR structure = VK_NULL_HANDLE;
            Block storage;
            VkDeviceAddress address = 0;
            bool built = false;
        };

        // What a ray that hits one thing reads of it: see RayThing in mesh_shaders.h.
        struct RayRecord
        {
            float color[4];
            float material[4];
            float emissive[4];
            u32 where[4];
        };
        static_assert(sizeof(RayRecord) == 64);
        constexpr u32 kRayThings = 16384;
        constexpr u32 kNone = 0xFFFFFFFFu;

        struct Frame
        {
            VkCommandBuffer commands = VK_NULL_HANDLE;
            VkCommandBuffer uploads = VK_NULL_HANDLE;   // dynamic pictures' new pixels, run just before the frame
            bool uploading = false;                      // begun, and not yet run
            VkFence done = VK_NULL_HANDLE;
            VkSemaphore acquired = VK_NULL_HANDLE;
            // The frame's chunks of streamed vertices: chunk 0 made with the device, the others the first time this frame
            // needs them, and kept (see streamPlace).
            Block stream[kStreamChunks];
            Block uniforms;         // the blocks space's shaders read, each at an offset of its own
            VkDeviceSize used = 0;
            Block copies;           // copies' worlds and tints
            VkDeviceSize copied = 0;
            std::vector<VkDescriptorPool> pools;
            u32 pool = 0;
            // The scene as rays see it: its acceleration structure, and each thing's record.
            VkAccelerationStructureKHR scene = VK_NULL_HANDLE;
            Block sceneStorage, instances, records;
            bool traced = false;
        };

        enum class Program : u8 { Mesh, MeshCopies, Shadow, ShadowCopies, Sky, Field, Count };
        constexpr u32 kPrograms = static_cast<u32>(Program::Count);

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
                    collectAll();
                    for (Frame& f : m_frames)
                    {
                        for (Block& chunk : f.stream)
                        {
                            freeBlock(chunk);
                        }
                        freeBlock(f.uniforms);
                        freeBlock(f.copies);
                        for (VkDescriptorPool p : f.pools)
                        {
                            vkDestroyDescriptorPool(m_device, p, nullptr);
                        }
                        vkDestroyFence(m_device, f.done, nullptr);
                        vkDestroySemaphore(m_device, f.acquired, nullptr);
                    }
                    freeWorks();
                    for (Blas& b : m_blas)
                    {
                        freeStructure(b.structure, b.storage);
                    }
                    for (Frame& f : m_frames)
                    {
                        freeStructure(f.scene, f.sceneStorage);
                        freeBlock(f.instances);
                        freeBlock(f.records);
                    }
                    freeStructure(m_emptyScene, m_emptyStorage);
                    freeBlock(m_scratch);
                    freeBlock(m_emptyInstances);
                    for (u32 i = 0; i < kSwarms; i++)
                    {
                        destroySwarm(Swarm{ i + 1 });
                    }
                    collectAll();
                    m_effects.forEach([this](EffectSlot& e) { freeModules(e.modules); });
                    for (const Cached& c : m_cache)
                    {
                        vkDestroyPipeline(m_device, c.pipeline, nullptr);
                    }
                    for (VkShaderModule (&m)[2] : m_passModules)
                    {
                        freeModules(m);
                    }
                    for (VkShaderModule (&m)[2] : m_swarmModules)
                    {
                        freeModules(m);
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
                    for (VkPipeline p : m_tessPipelines)
                    {
                        vkDestroyPipeline(m_device, p, nullptr);
                    }
                    for (VkShaderModule m : m_spaceModules)
                    {
                        vkDestroyShaderModule(m_device, m, nullptr);
                    }
                    for (VkShaderModule m : m_tessModules)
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
                    for (const RenderPass& p : m_renderPasses)
                    {
                        vkDestroyRenderPass(m_device, p.pass, nullptr);
                    }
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
                    spirv::stop();
                }
            }

            bool init(void* nativeWindow)
            {
#if defined(_WIN32)
                m_window = static_cast<HWND>(nativeWindow);
#elif defined(__ANDROID__)
                m_window = static_cast<AndroidWindow*>(nativeWindow);
                m_generation = m_window ? m_window->generation : 0;
#elif defined(__linux__)
                m_window = static_cast<X11Window*>(nativeWindow);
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
                if (volkGetInstanceVersion() < VK_API_VERSION_1_1)
                {
                    NX_INFO("vulkan: 1.1 at least is needed");
                    return false;
                }
                m_glslang = spirv::start();
                if (!m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) || !m_meshes.init(4096, MemTag::Buffer) || !m_effects.init(128, MemTag::Buffer))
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
                // Compressed pictures the GPU can't read (Android's can't) are made RGBA here, as they are loaded.
                PixelFormat format = data.format;
                const u8* pixels = data.pixels;
                u8* decoded = nullptr;
                if (format != PixelFormat::Rgba8 && !m_bc)
                {
                    decoded = static_cast<u8*>(memAlloc(pixelBytes(PixelFormat::Rgba8, data.fullWidth, data.fullHeight), MemTag::Texture));
                    if (decoded == nullptr)
                    {
                        return {};
                    }
                    decodeBc(data, decoded);
                    format = PixelFormat::Rgba8;
                    pixels = decoded;
                }
                TextureSlot t;
                t.format = format == PixelFormat::Bc1 ? VK_FORMAT_BC1_RGB_UNORM_BLOCK : format == PixelFormat::Bc3 ? VK_FORMAT_BC3_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
                t.fullWidth = data.fullWidth;
                t.fullHeight = data.fullHeight;
                t.dynamic = data.dynamic;
                if (data.mips && format == PixelFormat::Rgba8 && !data.dynamic)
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
                t.info.bytes = pixelBytes(format, data.fullWidth, data.fullHeight) * (t.mips > 1 ? 4 : 3) / 3;
                const bool made = makeImage(t) && upload(t, pixels, pixelBytes(format, data.fullWidth, data.fullHeight));
                memFree(decoded);
                if (!made)
                {
                    freeTexture(t);
                    return {};
                }
                if (t.dynamic && !makeBlock(t.staging, static_cast<VkDeviceSize>(t.fullWidth) * t.fullHeight * 4 * kFrames, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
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

            // A volume of colour, size on each side: RGBA, a slice at a time, its rows top first.
            Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth) override
            {
                if (pixels == nullptr || width == 0 || height == 0 || depth == 0 || width > 2048 || height > 2048 || depth > 2048)
                {
                    return {};
                }
                TextureSlot t;
                t.format = VK_FORMAT_R8G8B8A8_UNORM;
                t.volume = true;
                t.fullWidth = t.info.width = width;
                t.fullHeight = t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * depth * 4;
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_3D;
                info.format = t.format;
                info.extent = { width, height, depth };
                info.mipLevels = 1;
                info.arrayLayers = 1;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                Block staging;
                bool fine = vkCreateImage(m_device, &info, nullptr, &t.image) == VK_SUCCESS && bindImage(t.image, t.memory) && makeBlock(staging, t.info.bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                if (fine)
                {
                    VkImageViewCreateInfo v = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                    v.image = t.image;
                    v.viewType = VK_IMAGE_VIEW_TYPE_3D;
                    v.format = t.format;
                    v.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                    fine = vkCreateImageView(m_device, &v, nullptr, &t.view) == VK_SUCCESS;
                }
                VkCommandBuffer once = fine ? beginOnce() : VK_NULL_HANDLE;
                if (once)
                {
                    memcpy(staging.mapped, pixels, t.info.bytes);
                    VkCommandBuffer drawing = m_commands;
                    m_commands = once;
                    barrier(t.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    VkBufferImageCopy copy = {};
                    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    copy.imageExtent = { width, height, depth };
                    vkCmdCopyBufferToImage(once, staging.buffer, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                    barrier(t.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    m_commands = drawing;
                    fine = endOnce(once);
                }
                freeBlock(staging);
                const Texture handle = fine && once ? m_textures.add(t) : Texture();
                if (!handle)
                {
                    freeTexture(t);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    if (t->uploaded == m_frameCount)
                    {
                        flushUploads();   // they copy from it
                    }
                    Garbage g;
                    g.image = t->image;
                    g.view = t->view;
                    g.memory = t->memory;
                    retire(g);
                    if (t->depthImage)
                    {
                        g.image = t->depthImage;
                        g.view = t->depthView;
                        g.memory = t->depthMemory;
                        retire(g);
                    }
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
                // Copied in just before the frame is drawn, from this frame's own part of its staging, so nothing waits:
                // what the frame in flight draws from it is done before the copy starts, as the copy comes after it.
                Frame& f = m_frames[m_frame];
                if (!m_inFrame)
                {
                    // Between frames, this frame's part may still be read by the frame before last.
                    waitDone(f);
                }
                const VkDeviceSize bytes = static_cast<VkDeviceSize>(t->fullWidth) * t->fullHeight * 4;
                const VkDeviceSize at = bytes * m_frame;
                memcpy(static_cast<u8*>(t->staging.mapped) + at, rgba, static_cast<size_t>(bytes));
                if (t->uploaded == m_frameCount)
                {
                    return true;   // again in the same frame: the copy already made reads the newer pixels
                }
                if (!f.uploading)
                {
                    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
                    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    if (vkResetCommandBuffer(f.uploads, 0) != VK_SUCCESS || vkBeginCommandBuffer(f.uploads, &begin) != VK_SUCCESS)
                    {
                        return false;
                    }
                    f.uploading = true;
                }
                VkCommandBuffer drawing = m_commands;
                m_commands = f.uploads;
                barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkBufferImageCopy copy = {};
                copy.bufferOffset = at;
                copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                copy.imageExtent = { t->fullWidth, t->fullHeight, 1 };
                vkCmdCopyBufferToImage(f.uploads, t->staging.buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_commands = drawing;
                t->uploaded = m_frameCount;
                return true;
            }

            // The uploads waiting for the next frame, run now and waited for: before a picture they copy into goes.
            void flushUploads()
            {
                Frame& f = m_frames[m_frame];
                if (!f.uploading)
                {
                    return;
                }
                f.uploading = false;
                vkEndCommandBuffer(f.uploads);
                VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &f.uploads;
                vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE);
                vkQueueWaitIdle(m_queue);
                m_textures.forEach([&](TextureSlot& t) { t.uploaded = ~0ull; });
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

            // --- Pictures drawn into ---

            // Its top row first, as the screen's: one picture, with depth and stencil of its own. See-through until
            // something is drawn; kept ready to be read between times.
            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                TextureSlot t;
                t.format = kScreenFormat;
                t.fullWidth = width;
                t.fullHeight = height;
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * 8;
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = kScreenFormat;
                info.extent = { width, height, 1 };
                info.mipLevels = 1;
                info.arrayLayers = 1;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                VkImageCreateInfo depth = info;
                depth.format = m_depthFormat;
                depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
                bool fine = vkCreateImage(m_device, &info, nullptr, &t.image) == VK_SUCCESS && bindImage(t.image, t.memory) &&
                            vkCreateImage(m_device, &depth, nullptr, &t.depthImage) == VK_SUCCESS && bindImage(t.depthImage, t.depthMemory);
                if (fine)
                {
                    t.view = view(t.image, kScreenFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1);
                    t.depthView = view(t.depthImage, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1);
                    fine = t.view && t.depthView;
                }
                VkCommandBuffer once = fine ? beginOnce() : VK_NULL_HANDLE;
                if (once)
                {
                    VkCommandBuffer drawing = m_commands;
                    m_commands = once;
                    barrier(t.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    const VkClearColorValue none = { { 0, 0, 0, 0 } };
                    const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                    vkCmdClearColorImage(once, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &range);
                    barrier(t.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    m_commands = drawing;
                    fine = endOnce(once);
                }
                const Texture handle = fine && once ? m_textures.add(t) : Texture();
                if (!handle)
                {
                    freeTexture(t);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            bool beginTarget(Texture handle, const Color& clear, bool keep) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!m_inFrame || m_drawing || m_shadowing || m_smoothing || t == nullptr || t->depthImage == VK_NULL_HANDLE)
                {
                    return false;
                }
                endScreen();
                m_colorFormat = kScreenFormat;
                barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                barrier(t->depthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
                m_drawing = handle;
                m_screenWidth = m_width;
                m_screenHeight = m_height;
                m_width = t->info.width;
                m_height = t->info.height;
                m_colorImage = t->image;
                m_colorView = t->view;
                m_drawDepthView = t->depthView;
                beginScreen(keep ? nullptr : &clear, true);
                return true;
            }

            bool keepPicture(Texture handle) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!readable() || t == nullptr || t->depthImage == VK_NULL_HANDLE || t->info.width != m_width || t->info.height != m_height)
                {
                    return false;
                }
                endScreen();
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                blit(m_colorImage, t->image, m_width, m_height);
                barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                return true;
            }

            void endTarget() override
            {
                if (!m_drawing)
                {
                    return;
                }
                endSmooth({});
                endScreen();
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_drawing = {};
                m_width = m_screenWidth;
                m_height = m_screenHeight;
                drawToScreen();
                beginScreen(nullptr, false);
            }

            // Its pixels, top row first. In a frame, what has been drawn so far is finished first, and the frame goes on.
            bool readTarget(Texture handle, u8* pixels, size_t bytes) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || t->depthImage == VK_NULL_HANDLE || pixels == nullptr || handle == m_drawing || m_shadowing || bytes < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                const size_t size = static_cast<size_t>(t->info.width) * t->info.height * 4;
                Block read;
                if (!makeBlock(read, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT))
                {
                    return false;
                }
                const auto copyOut = [&]()
                {
                    barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                    VkBufferImageCopy copy = {};
                    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    copy.imageExtent = { t->info.width, t->info.height, 1 };
                    vkCmdCopyImageToBuffer(m_commands, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read.buffer, 1, &copy);
                    barrier(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                };
                bool fine = false;
                if (m_inFrame)
                {
                    endScreen();
                    copyOut();
                    fine = flush();
                    beginScreen(nullptr, false);
                }
                else if (VkCommandBuffer once = beginOnce())
                {
                    VkCommandBuffer drawing = m_commands;
                    m_commands = once;
                    copyOut();
                    m_commands = drawing;
                    fine = endOnce(once);
                }
                if (fine)
                {
                    memcpy(pixels, read.mapped, size);
                }
                freeBlock(read);
                return fine;
            }

            // --- Effects: OpenGL's, made Vulkan's as they compile ---

            Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize) override
            {
                using namespace shaders;
                char why[2048] = "";
                EffectSlot slot;
                slot.kind = kind;
                bool fine = false;
                if (source == nullptr)
                {
                    snprintf(why, sizeof(why), "no source");
                }
                else if (kind == EffectKind::Drawing)
                {
                    const char* vertex[1] = { kFlatVertex };
                    const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kDrawingStart, "\n#line 1\n", source, kDrawingMain };
                    fine = build(vertex, 1, fragment, 6, slot.modules, why, sizeof(why));
                }
                else if (kind == EffectKind::Picture)
                {
                    const char* vertex[2] = { kMeshCommon, kScreenVertex };
                    const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kEffectPictureStart, "\n#line 1\n", source, kEffectPictureMain };
                    fine = build(vertex, 2, fragment, 6, slot.modules, why, sizeof(why));
                }
                else
                {
                    const char* vertex[6] = { kMeshCommon, kEffectGlslWords, kEffectVertexStart, "\n#line 1\n", source, kEffectVertexMain };
                    const char* fragment[8] = { kMeshCommon, kShade, kMeshFinish, kEffectGlslWords, kEffectSurfaceStart, "\n#line 1\n", source, kEffectSurfaceMain };
                    fine = build(vertex, 6, fragment, 8, slot.modules, why, sizeof(why), m_rays);
                }
                if (error && errorSize)
                {
                    snprintf(error, errorSize, "%s", why);
                }
                const Effect handle = fine ? m_effects.add(slot) : Effect();
                if (!handle)
                {
                    freeModules(slot.modules);
                }
                return handle;
            }

            // Its shaders and pipelines go once no frame in flight is using them.
            void destroyEffect(Effect handle) override
            {
                EffectSlot* slot = m_effects.get(handle);
                if (slot == nullptr)
                {
                    return;
                }
                for (size_t i = 0; i < m_cache.size();)
                {
                    if (m_cache[i].fs == slot->modules[1])
                    {
                        Garbage g;
                        g.pipeline = m_cache[i].pipeline;
                        retire(g);
                        m_cache[i] = m_cache.back();
                        m_cache.pop_back();
                        continue;
                    }
                    i++;
                }
                for (VkShaderModule m : slot->modules)
                {
                    Garbage g;
                    g.module = m;
                    retire(g);
                }
                m_effects.remove(handle);
            }

            void setEffectTextures(Effect handle, Texture first, Texture second) override
            {
                if (EffectSlot* slot = m_effects.get(handle))
                {
                    slot->extras[0] = first;
                    slot->extras[1] = second;
                }
            }

            bool applyEffect(Effect handle, const float (&values)[kEffectValues], float time, const Scissor& area) override
            {
                const EffectSlot* slot = m_effects.get(handle);
                if (!readable() || slot == nullptr || slot->kind != EffectKind::Picture || !copyTargets())
                {
                    return false;   // for the screen only
                }
                copyPicture();
                const u32 at = setValues(values, time, area);
                seeDepth();
                Images images = imagesOf(m_copy);
                images[14] = depthImage();
                extras(images, *slot);
                pass(slot->modules, images, at, nullptr, area, kReplace);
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
                    const float values[kEffectValues] = { what, 0, 1, 0, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height) };
                    return setValues(values, 0, all);
                };
                const VkShaderModule (&blurs)[2] = m_passModules[static_cast<u32>(Pass::Blur)];
                for (u32 i = 0; i < levels; i++)
                {
                    const Work& from = i == 0 ? m_copy : m_blurs[i - 1];
                    pass(blurs, imagesOf(from), step(1, from.width, from.height), &m_blurs[i], all, kReplace);
                }
                for (u32 i = levels - 1; i > 0; i--)
                {
                    pass(blurs, imagesOf(m_blurs[i]), step(2, m_blurs[i].width, m_blurs[i].height), &m_blurs[i - 1], all, kReplace);
                }
                pass(blurs, imagesOf(m_blurs[0]), step(2, m_blurs[0].width, m_blurs[0].height), nullptr, all, kReplace, area);
                return true;
            }

            bool bloom(const Bloom& bloom, const Scissor& area) override
            {
                if (!readable() || bloom.strength <= 0 || !copyTargets())
                {
                    return false;
                }
                copyPicture();
                spill(m_copy, nullptr, bloom.threshold, bloom.spread, bloom.strength, area);
                return true;
            }

            bool grade(Texture table, float strength, const Scissor& area) override
            {
                const TextureSlot* t = m_textures.get(table);
                if (!readable() || t == nullptr || !t->volume || !copyTargets() || !passModules(Pass::Grade))
                {
                    return false;
                }
                copyPicture();
                const float values[kEffectValues] = { strength, static_cast<float>(t->info.width) };
                Images images = imagesOf(m_copy);
                images[6] = { sampler(Filter::Linear, Wrap::Clamp, 0, false), t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                pass(m_passModules[static_cast<u32>(Pass::Grade)], images, setValues(values, 0, {}), nullptr, {}, kReplace, area);
                return true;
            }

            bool seesDepth() const override { return true; }
            bool floatPictures() const override { return true; }

            bool spaceLook(const SpaceLook& look, const Scissor& area) override
            {
                if (!readable() || !m_viewDrawn || !copyTargets() || !workTargets())
                {
                    return false;
                }
                const float scale = static_cast<float>(m_height) / 720.0f;
                const auto modules = [&](Pass which) -> const VkShaderModule (&)[2] { return m_passModules[static_cast<u32>(which)]; };
                const auto run = [&](Pass which, const float (&values)[kEffectValues], const Work* extra)
                {
                    copyPicture();
                    const u32 at = setValues(values, 0, area);
                    seeDepth();
                    pass(modules(which), spaceImages(extra), at, nullptr, area, kReplace);
                };
                // Light under skin, across and then up: the second gives skin its alpha back.
                if (look.scatter > 0)
                {
                    const float across[kEffectValues] = { look.scatter, look.scatterWidth, 1, 0, 0 };
                    const float up[kEffectValues] = { look.scatter, look.scatterWidth, 0, 1, 1 };
                    run(Pass::Scatter, across, nullptr);
                    run(Pass::Scatter, up, nullptr);
                }
                if (look.occlusion > 0)
                {
                    const float values[kEffectValues] = { look.occlusion, look.occlusionRadius };
                    copyPicture();
                    const u32 at = setValues(values, 0, area);
                    seeDepth();
                    pass(modules(Pass::Occlusion), spaceImages(nullptr), at, &m_work, area, kReplace);
                    run(Pass::Occlude, values, &m_work);
                }
                if (look.reflections > 0)
                {
                    float values[kEffectValues];
                    look.reflectValues(values);
                    run(Pass::Reflect, values, nullptr);
                }
                if (look.focus > 0 && look.focusBlur > 0)
                {
                    const float values[kEffectValues] = { look.focus, look.focusDepth, look.focusFalloff, look.focusBlur * scale, look.bokeh };
                    run(Pass::Focus, values, nullptr);
                }
                if (look.exposure > 0)
                {
                    // How bright it is, a little of the way there each frame; all of the way the first.
                    const float measure[kEffectValues] = { m_metered ? look.exposureAdapt : 1.0f };
                    copyPicture();
                    pass(modules(Pass::Meter), spaceImages(nullptr), setValues(measure, 0, area), &m_meter, {}, kMix);
                    m_metered = true;
                    const float values[kEffectValues] = { 0, look.exposure, look.exposureRange > 1 ? look.exposureRange : 1 };
                    run(Pass::Expose, values, &m_meter);
                }
                else
                {
                    m_metered = false;
                }
                return true;
            }

            // Drawn in float colour, from what the screen has so far, over the screen's own depth.
            bool beginHdr() override
            {
                if (!readable() || m_hdrOn || !copyTargets() || !passModules(Pass::Tonemap))
                {
                    return false;
                }
                if (m_hdr.image == VK_NULL_HANDLE && !makeWork(m_hdr, kBrightFormat, m_width, m_height))
                {
                    return false;
                }
                endScreen();
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(m_hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                blit(m_screenImage, m_hdr.image, m_width, m_height);
                barrier(m_hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                m_hdrOn = true;
                drawToScreen();
                return true;
            }

            void endHdr(const Hdr& hdr, const Scissor& area) override
            {
                if (!m_hdrOn || m_drawing)
                {
                    return;
                }
                endSmooth({});
                endScreen();
                barrier(m_hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_hdrOn = false;
                drawToScreen();
                if (hdr.bloom > 0)
                {
                    spill(m_hdr, &m_hdr, hdr.threshold, hdr.spread, hdr.bloom, area);
                }
                const float values[kEffectValues] = { hdr.exposure > 0 ? hdr.exposure : 1, m_hdr10 ? m_most : 1, hdr.plain ? 1.0f : 0.0f };
                pass(m_passModules[static_cast<u32>(Pass::Tonemap)], imagesOf(m_hdr), setValues(values, 0, {}), nullptr, {}, kReplace, area);
            }

            // --- Many samples to a pixel ---

            // On the screen, over what it has so far; in a picture, over what that has, with buffers of its size.
            bool beginSmooth(u32 samples) override
            {
                const VkSampleCountFlags can = m_properties.limits.framebufferColorSampleCounts & m_properties.limits.framebufferDepthSampleCounts & m_properties.limits.framebufferStencilSampleCounts;
                if (!m_inFrame || m_smoothing || m_shadowing || samples < 2 || samples > 64 || (samples & (samples - 1)) != 0 || (can & samples) == 0 || !passModules(Pass::Copy))
                {
                    return false;
                }
                Smooth& m = m_smooths[m_drawing ? 1 : 0];
                if (m.color.image && (m.color.width != m_width || m.color.height != m_height || m.samples != samples || m.color.format != m_colorFormat))
                {
                    throwAway(m.color);
                    throwAway(m.depth);
                }
                if (m.color.image == VK_NULL_HANDLE && !makeSmooth(m, samples))
                {
                    return false;
                }
                endScreen();
                // What is there so far, under what is drawn now: drawn into its samples, as nothing copies into many.
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                barrier(m.color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                barrier(m.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
                m_samples = samples;
                const VkShaderModule (&copy)[2] = m_passModules[static_cast<u32>(Pass::Copy)];
                VkPipeline seed = cached(copy[1], m_colorFormat, kSmoothSeed, [&]()
                {
                    PipelineShape shape;
                    shape.vs = copy[0];
                    shape.fs = copy[1];
                    shape.blends[0] = passBlend(kReplace);
                    shape.formats[0] = m_colorFormat;
                    return shape;
                });
                Images images = defaults();
                images[4] = { sampler(Filter::Nearest, Wrap::Clamp, 0, false), m_colorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                VkDescriptorSet set = seed ? setOf(images) : VK_NULL_HANDLE;
                if (set)
                {
                    VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                    color.imageView = m.color.view;
                    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                    rendering.renderArea = { { 0, 0 }, { m_width, m_height } };
                    rendering.layerCount = 1;
                    rendering.colorAttachmentCount = 1;
                    rendering.pColorAttachments = &color;
                    beginRendering(rendering, &m_colorFormat, VK_FORMAT_UNDEFINED, m_samples);
                    const VkViewport viewport = { 0, static_cast<float>(m_height), static_cast<float>(m_width), -static_cast<float>(m_height), 0, 1 };
                    vkCmdSetViewport(m_commands, 0, 1, &viewport);
                    const VkRect2D all = { { 0, 0 }, { m_width, m_height } };
                    vkCmdSetScissor(m_commands, 0, 1, &all);
                    vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, seed);
                    const u32 offsets[kBlocks] = {};
                    vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                    vkCmdDraw(m_commands, 3, 1, 0, 0);
                    endRendering();
                }
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                m_smoothWasImage = m_colorImage;
                m_smoothWasView = m_colorView;
                m_smoothWasDepth = m_drawDepthView;
                m_colorImage = m.color.image;
                m_colorView = m.color.view;
                m_drawDepthView = m.depth.view;
                m_smoothing = &m;
                beginScreen(nullptr, true);
                return true;
            }

            // The samples come to one a pixel: what is outside the view was drawn in, and comes back the same.
            void endSmooth(const Scissor&) override
            {
                if (!m_smoothing)
                {
                    return;
                }
                const Smooth& m = *m_smoothing;
                endScreen();
                m_smoothing = nullptr;
                m_samples = 1;
                m_colorImage = m_smoothWasImage;
                m_colorView = m_smoothWasView;
                m_drawDepthView = m_smoothWasDepth;
                barrier(m.color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageResolve whole = {};
                whole.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                whole.dstSubresource = whole.srcSubresource;
                whole.extent = { m.color.width, m.color.height, 1 };
                vkCmdResolveImage(m_commands, m.color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_colorImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }

            // --- Particles on the GPU ---

            Swarm createSwarm(u32 most) override
            {
                u32 slot = 0;
                while (slot < kSwarms && m_swarmSlots[slot].used)
                {
                    slot++;
                }
                if (slot == kSwarms || !swarmPrograms())
                {
                    return {};
                }
                SwarmSlot& s = m_swarmSlots[slot];
                s = SwarmSlot();
                s.side = swarmSide(most);
                s.used = true;
                const Swarm handle{ slot + 1 };
                // None alive: no age, no life.
                for (u32 i = 0; i < 2; i++)
                {
                    for (u32 k = 0; k < 2; k++)
                    {
                        if (!makeWork(s.state[i][k], VK_FORMAT_R32G32B32A32_SFLOAT, s.side, s.side))
                        {
                            destroySwarm(handle);
                            return {};
                        }
                    }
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
                for (u32 i = 0; i < 2; i++)
                {
                    for (u32 k = 0; k < 2; k++)
                    {
                        throwAway(s->state[i][k]);
                    }
                }
                *s = SwarmSlot();
            }

            u32 swarmSize(Swarm handle) const override
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? m_swarmSlots[handle.value - 1].side * m_swarmSlots[handle.value - 1].side : 0;
            }

            void stepSwarm(Swarm handle, const SwarmLook& look, const SwarmStart* fresh, u32 count, float seconds, float time) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr || !m_inFrame || m_shadowing || m_smoothing)
                {
                    return;
                }
                const u32 values = swarmValues(*s, look, seconds, time);
                if (values == kNoBlock)
                {
                    return;
                }
                const u32 other = 1 - s->current;
                const VkFormat formats[2] = { VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
                VkPipeline step = cached(m_swarmModules[0][1], formats[0], kSwarmStep, [&]()
                {
                    PipelineShape shape;
                    shape.vs = m_swarmModules[0][0];
                    shape.fs = m_swarmModules[0][1];
                    shape.colors = 2;
                    shape.formats[0] = shape.formats[1] = formats[0];
                    shape.blends[0] = shape.blends[1] = blendOf(Blend::None);
                    return shape;
                });
                const VkVertexInputBindingDescription binding = { 0, sizeof(SwarmStart), VK_VERTEX_INPUT_RATE_VERTEX };
                const VkVertexInputAttributeDescription attributes[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
                VkPipeline born = cached(m_swarmModules[1][1], formats[0], kSwarmFresh, [&]()
                {
                    PipelineShape shape;
                    shape.vs = m_swarmModules[1][0];
                    shape.fs = m_swarmModules[1][1];
                    shape.bindings = &binding;
                    shape.bindingCount = 1;
                    shape.attributes = attributes;
                    shape.attributeCount = 2;
                    shape.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
                    shape.colors = 2;
                    shape.formats[0] = shape.formats[1] = formats[0];
                    shape.blends[0] = shape.blends[1] = blendOf(Blend::None);
                    return shape;
                });
                Images images = defaults();
                const VkSampler nearest = sampler(Filter::Nearest, Wrap::Clamp, 0, false);
                images[16] = { nearest, s->state[s->current][0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                images[17] = { nearest, s->state[s->current][1].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                VkDescriptorSet set = step && born ? setOf(images) : VK_NULL_HANDLE;
                if (set == VK_NULL_HANDLE)
                {
                    return;
                }
                endScreen();
                VkRenderingAttachmentInfo colors[2] = { { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO }, { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO } };
                for (u32 k = 0; k < 2; k++)
                {
                    barrier(s->state[other][k].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                    colors[k].imageView = s->state[other][k].view;
                    colors[k].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    colors[k].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;   // every pixel is stepped
                    colors[k].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                }
                VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, { s->side, s->side } };
                rendering.layerCount = 1;
                rendering.colorAttachmentCount = 2;
                rendering.pColorAttachments = colors;
                const VkFormat states[2] = { VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
                beginRendering(rendering, states, VK_FORMAT_UNDEFINED, 1);
                // Rows go down here, as the pictures' do, and stay so throughout: the viewport isn't turned over.
                const VkViewport viewport = { 0, 0, static_cast<float>(s->side), static_cast<float>(s->side), 0, 1 };
                vkCmdSetViewport(m_commands, 0, 1, &viewport);
                const VkRect2D all = { { 0, 0 }, { s->side, s->side } };
                vkCmdSetScissor(m_commands, 0, 1, &all);
                const u32 offsets[kBlocks] = { 0, 0, values, 0 };
                vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, step);
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                vkCmdDraw(m_commands, 3, 1, 0, 0);
                // Those that are new, after the newest, in place of the oldest.
                count = count < kFreshMost ? count : kFreshMost;
                count = count < s->side * s->side ? count : s->side * s->side;
                Frame& f = m_frames[m_frame];
                const VkDeviceSize bytes = static_cast<VkDeviceSize>(count) * sizeof(SwarmStart);
                if (fresh && count && f.copied + bytes <= f.copies.size)
                {
                    memcpy(static_cast<u8*>(f.copies.mapped) + f.copied, fresh, static_cast<size_t>(bytes));
                    const VkDeviceSize at = f.copied;
                    f.copied += bytes;
                    vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, born);
                    vkCmdBindVertexBuffers(m_commands, 0, 1, &f.copies.buffer, &at);
                    vkCmdDraw(m_commands, count, 1, 0, 0);
                    s->next = (s->next + count) % (s->side * s->side);
                }
                endRendering();
                for (u32 k = 0; k < 2; k++)
                {
                    barrier(s->state[other][k].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
                s->current = other;
                m_bound = VK_NULL_HANDLE;
                m_current.draws += 2;
            }

            void drawSwarm(Swarm handle, const SwarmLook& look) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr || !m_inFrame || m_shadowing)
                {
                    return;
                }
                const u32 values = swarmValues(*s, look, 0, 0);
                if (values == kNoBlock)
                {
                    m_current.rejected++;
                    return;
                }
                const u32 blend = static_cast<u32>(look.blend);
                VkPipeline chosen = cached(m_swarmModules[2][1], m_colorFormat, kSwarmDraw + blend, [&]()
                {
                    PipelineShape shape;
                    shape.vs = m_swarmModules[2][0];
                    shape.fs = m_swarmModules[2][1];
                    shape.formats[0] = m_colorFormat;
                    shape.blends[0] = blendOf(look.blend);
                    shape.depth = true;
                    return shape;
                });
                Images images = defaults();
                const VkSampler nearest = sampler(Filter::Nearest, Wrap::Clamp, 0, false);
                images[16] = { nearest, s->state[s->current][0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                images[17] = { nearest, s->state[s->current][1].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                if (const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr)
                {
                    if (!picture->volume && look.texture != m_drawing)
                    {
                        images[18] = { sampler(Filter::Linear, Wrap::Clamp, 0, picture->mips > 1), picture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    }
                }
                VkDescriptorSet set = chosen ? setOf(images) : VK_NULL_HANDLE;
                if (set == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                resume();
                enterSpace();
                bindSpace(chosen);
                vkCmdSetCullMode(m_commands, VK_CULL_MODE_NONE);
                vkCmdSetDepthWriteEnable(m_commands, VK_FALSE);
                const u32 offsets[kBlocks] = { 0, 0, values, 0 };
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                vkCmdDraw(m_commands, s->side * s->side * 6, 1, 0, 0);
                m_current.draws++;
            }

            // --- A frame ---

            bool beginFrame(const Color& clear) override
            {
                NX_ASSERT(!m_inFrame);
                if (m_lost)
                {
                    return false;
                }
                u32 w = 0, h = 0;
                windowSize(w, h);
                if (w == 0 || h == 0)
                {
                    return false;   // minimised
                }
#if defined(__ANDROID__)
                // A new window from Android, after the app was behind another: a new surface for it.
                if (m_window->generation != m_generation)
                {
                    vkDeviceWaitIdle(m_device);
                    freeSwapchain();
                    vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
                    m_surface = VK_NULL_HANDLE;
                    m_generation = m_window->generation;
                    if (!createSurface())
                    {
                        return false;
                    }
                    m_stale = true;
                }
#endif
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
                if (!waitDone(f))
                {
                    return false;
                }
                collect(m_frame);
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
                if (got == VK_ERROR_DEVICE_LOST)
                {
                    noteLost(got, "acquire");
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
                const VkResult begun = vkBeginCommandBuffer(f.commands, &begin);
                if (begun != VK_SUCCESS)
                {
                    // The image acquired is never drawn, and its semaphore is left signalled: the frame can't go on.
                    noteLost(begun, "begin");
                    return false;
                }
                m_commands = f.commands;
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                barrier(m_depthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

                f.used = 0;
                f.copied = 0;
                f.traced = false;
                m_inFrame = true;
                m_viewDrawn = false;
                drawToScreen();
                beginScreen(&clear, true);
                m_current = {};
                m_streamed = 0;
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
                Block& chunk = m_frames[m_frame].stream[first / kStreamVertices];
                if (chunk.buffer == VK_NULL_HANDLE && !makeBlock(chunk, kStreamVertices * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
                {
                    chunk = Block();
                    return kStreamFull;
                }
                memcpy(static_cast<Vertex*>(chunk.mapped) + first % kStreamVertices, vertices, count * sizeof(Vertex));
                m_streamed = first + count;
                return first;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                const PipelineDesc* pipeline = m_pipelines.get(draw.pipeline);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const bool fits = draw.vertices ? (buffer != nullptr && drawFits(draw, buffer->count)) : streamedFits(draw, m_streamed);
                if ((draw.vertices && buffer == nullptr) || pipeline == nullptr || texture == nullptr || !fits)
                {
                    m_current.rejected++;
                    return;
                }
                const bool write = draw.stencil == Stencil::Write;
                const EffectSlot* shading = draw.effect && !write ? m_effects.get(draw.effect) : nullptr;
                shading = shading && shading->kind == EffectKind::Drawing ? shading : nullptr;
                resume();
                leaveSpace();
                const bool lines = pipeline->topology == Topology::Lines;
                VkPipeline chosen = shading ? drawingPipeline(*shading, pipeline->blend, lines) : flat(pipeline->blend, lines, !write, bright());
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
                vkCmdPushConstants(m_commands, shading ? m_spaceLayout : m_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes, push);
                if (shading)
                {
                    // Its picture, its own two more, and its values.
                    Images images = defaults();
                    images[4] = { sampler(draw.filter, texture->wrap == Wrap::Usual ? Wrap::Clamp : texture->wrap, texture->anisotropy, texture->mips > 1), texture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    extras(images, *shading);
                    VkDescriptorSet set = setOf(images);
                    if (set == VK_NULL_HANDLE)
                    {
                        m_current.rejected++;
                        return;
                    }
                    const u32 offsets[kBlocks] = { 0, 0, 0, setValues(draw.values, draw.time, {}) };
                    if (offsets[3] == kNoBlock)
                    {
                        m_current.rejected++;
                        return;
                    }
                    vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                }
                else
                {
                    VkDescriptorSet set = picture(*texture, draw.filter);
                    if (set == VK_NULL_HANDLE)
                    {
                        m_current.rejected++;
                        return;
                    }
                    vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &set, 0, nullptr);
                }
                const VkBuffer vertices = buffer ? buffer->block.buffer : m_frames[m_frame].stream[draw.first / kStreamVertices].buffer;
                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(m_commands, 0, 1, &vertices, &offset);
                vkCmdDraw(m_commands, draw.count, 1, buffer ? draw.first : draw.first % kStreamVertices, 0);
                m_current.draws++;
                m_current.vertices += draw.count;
            }

            void endFrame() override
            {
                NX_ASSERT(m_inFrame);
                endTarget();
                endSmooth({});
                if (m_hdrOn)
                {
                    // Left on: brought back as it is.
                    endScreen();
                    barrier(m_hdr.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    m_hdrOn = false;
                    drawToScreen();
                }
                m_inFrame = false;
                Frame& f = m_frames[m_frame];
                endScreen();
                // Copied to the picture that is shown, which converts it to that one's order of colours too.
                barrier(m_screenImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                if (m_hdr10 && m_image < m_swapViews.size() && copyTargets() && passModules(Pass::Present))
                {
                    // Or drawn into it as the HDR display wants it, from a copy.
                    barrier(m_copy.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    blit(m_screenImage, m_copy.image, m_width, m_height);
                    barrier(m_copy.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    Work shown;
                    shown.image = m_swapImages[m_image];
                    shown.view = m_swapViews[m_image];
                    shown.format = m_swapFormat;
                    shown.width = m_width;
                    shown.height = m_height;
                    shown.drawnOnly = true;
                    barrier(shown.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                    const float values[kEffectValues] = { m_paperWhite, m_most, 0 };
                    pass(m_passModules[static_cast<u32>(Pass::Present)], imagesOf(m_copy), setValues(values, 0, {}), &shown, {}, kReplace);
                    barrier(shown.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                }
                else
                {
                    barrier(m_swapImages[m_image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                    blit(m_screenImage, m_swapImages[m_image], m_width, m_height);
                    barrier(m_swapImages[m_image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                }
                vkEndCommandBuffer(m_commands);
                // Dynamic pictures' new pixels first, then the frame.
                VkCommandBuffer commands[2] = { f.uploads, m_commands };
                const u32 first = f.uploading ? 0 : 1;
                if (f.uploading)
                {
                    vkEndCommandBuffer(f.uploads);
                    f.uploading = false;
                }
                const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
                submit.waitSemaphoreCount = 1;
                submit.pWaitSemaphores = &f.acquired;
                submit.pWaitDstStageMask = &waitAt;
                submit.commandBufferCount = 2 - first;
                submit.pCommandBuffers = commands + first;
                submit.signalSemaphoreCount = 1;
                submit.pSignalSemaphores = &m_drawn[m_image];
                const VkResult submitted = vkQueueSubmit(m_queue, 1, &submit, f.done);
                if (submitted != VK_SUCCESS)
                {
                    // Nothing will signal the frame's fence, so nothing more is begun that would wait on it for good.
                    noteLost(submitted, "submit");
                    m_last = m_current;
                    m_frame = (m_frame + 1) % kFrames;
                    m_frameCount++;
                    return;
                }
                VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
                present.waitSemaphoreCount = 1;
                present.pWaitSemaphores = &m_drawn[m_image];
                present.swapchainCount = 1;
                present.pSwapchains = &m_swapchain;
                present.pImageIndices = &m_image;
                const VkResult shown = vkQueuePresentKHR(m_queue, &present);
                if (shown == VK_ERROR_DEVICE_LOST)
                {
                    noteLost(shown, "present");
                }
                // Suboptimal only as it is turned by Android, as asked, isn't made again: a new size is seen by the window's.
                m_stale = m_stale || shown == VK_ERROR_OUT_OF_DATE_KHR || (shown == VK_SUBOPTIMAL_KHR && !m_turned);
                m_last = m_current;
                m_frame = (m_frame + 1) % kFrames;
                m_frameCount++;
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
                if (!makeBlock(m.vertices, vertexCount * sizeof(MeshVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) || !makeBlock(m.indices, indexCount * sizeof(u16), VK_BUFFER_USAGE_INDEX_BUFFER_BIT) ||
                    (dynamic && !makeBlock(m.spare, vertexCount * sizeof(MeshVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)))
                {
                    freeBlock(m.vertices);
                    freeBlock(m.indices);
                    freeBlock(m.spare);
                    return {};
                }
                memcpy(m.vertices.mapped, vertices, vertexCount * sizeof(MeshVertex));
                memcpy(m.indices.mapped, indices, indexCount * sizeof(u16));
                if (dynamic)
                {
                    memcpy(m.spare.mapped, vertices, vertexCount * sizeof(MeshVertex));
                }
                m_bufferBytes += m.vertices.size + m.indices.size + m.spare.size;
                const Mesh handle = m_meshes.add(m);
                if (!handle)
                {
                    freeBlock(m.vertices);
                    freeBlock(m.indices);
                    freeBlock(m.spare);
                }
                return handle;
            }

            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 vertexCount) override
            {
                MeshSlot* m = m_meshes.get(handle);
                if (m && m->dynamic && vertices && vertexCount <= m->vertexCount)
                {
                    // Not into what the frame still on the GPU draws from: a tiling GPU (a phone's) reads it late, and
                    // would draw some of the next frame's. Once a frame; again in the same frame, into the same.
                    if (m->swapped != m_frameCount)
                    {
                        // Between frames, the spare may still be read by the frame before last.
                        if (!m_inFrame)
                        {
                            waitDone(m_frames[m_frame]);
                        }
                        std::swap(m->vertices, m->spare);
                        m->swapped = m_frameCount;
                    }
                    memcpy(m->vertices.mapped, vertices, vertexCount * sizeof(MeshVertex));
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= m->vertices.size + m->indices.size + m->spare.size;
                    throwAway(m->vertices);
                    throwAway(m->indices);
                    throwAway(m->spare);
                    m_meshes.remove(handle);
                    for (size_t i = 0; i < m_blas.size();)
                    {
                        if (m_blas[i].mesh == handle)
                        {
                            throwAway(m_blas[i].structure, m_blas[i].storage);
                            m_blas[i] = m_blas.back();
                            m_blas.pop_back();
                            continue;
                        }
                        i++;
                    }
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                resume();
                ViewUniforms u;
                fillView(u, view, false);   // the shadow map's rows go down, as Direct3D's do: the viewport turns over
                m_swarmViewProjection = u.viewProjection;
                m_swarmRight = view.right.normalized();
                m_swarmUp = view.up.normalized();
                m_viewTime = view.time;
                fillScene(view, m_scene);
                m_viewDrawn = m_viewDrawn || !m_drawing;
                const TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                u.skyInfo[0] = sky ? 1.0f : 0.0f;
                u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                m_skyPicture = sky ? view.skyPicture : Texture();
                const TextureSlot* clusters = view.clusters ? m_textures.get(view.clusters) : nullptr;
                m_clusterMap = clusters && !clusters->volume ? view.clusters : Texture();
                u.clusters[0] = m_clusterMap ? 1.0f : 0.0f;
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
                u32 count = 0;
                if (m == nullptr || texture == nullptr || !meshDrawCount(draw, m->indexCount, count))
                {
                    m_current.rejected++;
                    return;
                }
                const u32 copies = m_copies ? m_copyCount : 1;
                const Program program = m_shadowing ? (m_copies ? Program::ShadowCopies : Program::Shadow) : (m_copies ? Program::MeshCopies : Program::Mesh);
                const bool lines = draw.lines && !m_shadowing && m_lines;
                const EffectSlot* effect = draw.effect && !m_shadowing && !m_copies ? m_effects.get(draw.effect) : nullptr;
                effect = effect && effect->kind == EffectKind::Surface ? effect : nullptr;
                const bool tess = draw.tessellate > 0 && m_tess && !m_shadowing && !m_copies && !effect;
                VkPipeline chosen = effect ? surfacePipeline(*effect, draw.blend, lines) : space(program, m_shadowing ? Blend::None : draw.blend, lines, !m_shadowing && bright(), tess);
                if (chosen == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                resume();
                enterSpace();
                bindSpace(chosen);
                if (tess)
                {
                    vkCmdSetPrimitiveTopology(m_commands, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST);   // each triangle a patch of three
                }
                vkCmdSetCullMode(m_commands, !m_shadowing && draw.cull == Cull::Back && !draw.lines ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
                vkCmdSetDepthWriteEnable(m_commands, m_shadowing || draw.depthWrite);
                ObjectUniforms u;
                fillObject(u, draw);
                const u32 object = uniforms(&u, sizeof(u));
                const Texture maps[4] = { draw.normalMap, draw.materialMap, draw.emissiveMap, draw.occlusionMap };
                // A reflection box's picture in the sky's place.
                const Texture viewSky = m_skyPicture;
                if (draw.reflection && m_textures.get(draw.reflection))
                {
                    m_skyPicture = draw.reflection;
                }
                VkDescriptorSet set = spaceSet(*texture, draw.repeat, draw.physical ? maps : nullptr, draw.volume, effect, tess ? (draw.heightMap ? draw.heightMap : m_white) : Texture{});
                m_skyPicture = viewSky;
                if (set == VK_NULL_HANDLE)
                {
                    m_current.rejected++;
                    return;
                }
                const u32 offsets[kBlocks] = { m_viewOffset, object, 0, effect ? setValues(draw.values, m_viewTime, {}) : 0 };
                if (offsets[0] == kNoBlock || offsets[1] == kNoBlock || offsets[3] == kNoBlock)
                {
                    m_current.rejected++;
                    return;
                }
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
            bool hazes() const override { return true; }
            bool reflectionBoxes() const override { return true; }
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
            u32 viewLights() const override { return kLights; }
            u32 shadowTiles() const override { return kShadowTiles; }
            bool rayTracing() const override { return m_rays; }
            bool tessellates() const override { return m_tess; }

            // The scene as rays see it this frame: each thing's triangles in a structure of their own (made once, or
            // again each frame for a mesh that moves), and this frame's of them all, where each is.
            bool traceScene(const RayThing* things, u32 count) override
            {
                if (!m_rays || !m_inFrame || m_shadowing || things == nullptr || count > kRayThings)
                {
                    return false;
                }
                Frame& f = m_frames[m_frame];
                endScreen();
                // Each thing's: found, or made.
                std::vector<u32> which(count, kNone);
                std::vector<u32> building;
                for (u32 i = 0; i < count; i++)
                {
                    const RayThing& t = things[i];
                    const MeshSlot* m = m_meshes.get(t.mesh);
                    if (m == nullptr || t.first >= m->indexCount)
                    {
                        continue;
                    }
                    const u32 n = t.count ? std::min(t.count, m->indexCount - t.first) : m->indexCount - t.first;
                    if (n < 3)
                    {
                        continue;
                    }
                    u32 at = kNone;
                    for (u32 b = 0; b < m_blas.size() && at == kNone; b++)
                    {
                        at = m_blas[b].mesh == t.mesh && m_blas[b].first == t.first && m_blas[b].count == n ? b : kNone;
                    }
                    if (at == kNone)
                    {
                        Blas made;
                        made.mesh = t.mesh;
                        made.first = t.first;
                        made.count = n;
                        m_blas.push_back(made);
                        at = static_cast<u32>(m_blas.size() - 1);
                    }
                    which[i] = at;
                    // Made once; a mesh that moves, again each frame it is traced.
                    Blas& b = m_blas[at];
                    if ((!b.built || m->dynamic) && std::find(building.begin(), building.end(), at) == building.end())
                    {
                        building.push_back(at);
                    }
                }
                if (!buildMeshes(building))
                {
                    return false;
                }
                // Each thing where it is, and what it is.
                const VkDeviceSize instanceBytes = static_cast<VkDeviceSize>(kRayThings) * sizeof(VkAccelerationStructureInstanceKHR);
                if (f.instances.buffer == VK_NULL_HANDLE && (!makeBlock(f.instances, instanceBytes, 0) || !makeBlock(f.records, static_cast<VkDeviceSize>(kRayThings) * sizeof(RayRecord), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)))
                {
                    return false;
                }
                VkAccelerationStructureInstanceKHR* out = static_cast<VkAccelerationStructureInstanceKHR*>(f.instances.mapped);
                RayRecord* records = static_cast<RayRecord*>(f.records.mapped);
                u32 placed = 0;
                for (u32 i = 0; i < count; i++)
                {
                    if (which[i] == kNone || !m_blas[which[i]].built)
                    {
                        continue;
                    }
                    const RayThing& t = things[i];
                    const MeshSlot& m = *m_meshes.get(t.mesh);
                    VkAccelerationStructureInstanceKHR& one = out[placed];
                    memset(&one, 0, sizeof(one));
                    for (u32 row = 0; row < 3; row++)
                    {
                        for (u32 col = 0; col < 4; col++)
                        {
                            one.transform.matrix[row][col] = t.world.m[col * 4 + row];
                        }
                    }
                    one.instanceCustomIndex = placed;
                    one.mask = t.glows ? 0x02 : t.standIn ? 0x04 : 0x01;   // shadows are cast by the first, reflections show both
                    one.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
                    one.accelerationStructureReference = m_blas[which[i]].address;
                    RayRecord& r = records[placed];
                    const float color[4] = { t.color.r, t.color.g, t.color.b, t.color.a };
                    const float emissive[4] = { t.emissive.r, t.emissive.g, t.emissive.b, 0 };
                    memcpy(r.color, color, sizeof(color));
                    memcpy(r.emissive, emissive, sizeof(emissive));
                    r.material[0] = t.metal;
                    r.material[1] = t.rough;
                    memcpy(&r.material[2], &t.first, 4);
                    r.material[3] = 0;
                    const VkDeviceAddress vertices = addressOf(m.vertices.buffer), indices = addressOf(m.indices.buffer);
                    r.where[0] = static_cast<u32>(vertices);
                    r.where[1] = static_cast<u32>(vertices >> 32);
                    r.where[2] = static_cast<u32>(indices);
                    r.where[3] = static_cast<u32>(indices >> 32);
                    placed++;
                }
                if (!buildScene(f, placed))
                {
                    return false;
                }
                f.traced = true;
                return true;
            }

            // Into a layer of the shadow map, or (for the faces of a light all round, layers 3 to 8) a quarter of the
            // fourth or fifth. What was being drawn on the screen goes on after endShadows.
            bool beginShadows(const Mat4& viewProjection, u32 layer) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                if (layer >= 9 + kShadowTiles || m_shadowImage == VK_NULL_HANDLE)
                {
                    return false;
                }
                // From 9, more lights' tiles, each a sixteenth of the sixth.
                const u32 face = layer >= 3 && layer < 9 ? layer - 3 : 0;
                const int tile = layer >= 9 ? static_cast<int>(layer - 9) : layer >= 3 ? static_cast<int>(face % 4) : -1;
                const int split = layer >= 9 ? 4 : 2;
                const bool clear = layer < 3 || (layer < 9 && face % 4 == 0) || (layer >= 9 && tile == 0);
                const u32 slice = layer >= 9 ? 5 : layer >= 3 ? 3 + face / 4 : layer;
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
                beginRendering(rendering, nullptr, VK_FORMAT_D32_SFLOAT, 1);
                m_rendering = true;
                const float size = static_cast<float>(tile < 0 ? kShadowSize : kShadowSize / split);
                const float x = tile < 0 ? 0.0f : static_cast<float>((tile % split) * (kShadowSize / split));
                const float y = tile < 0 ? 0.0f : static_cast<float>((tile / split) * (kShadowSize / split));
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
                endScreen();
                layerBarrier(m_shadowSlice, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_shadowing = false;
                beginScreen(nullptr, false);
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
                const size_t size = m_hdr10 ? 8 : 4;   // halves, on an HDR screen
                if (!makeBlock(read, static_cast<VkDeviceSize>(m_width) * m_height * size, VK_BUFFER_USAGE_TRANSFER_DST_BIT))
                {
                    return false;
                }
                VkCommandBuffer once = beginOnce();
                if (once == VK_NULL_HANDLE)
                {
                    freeBlock(read);
                    return false;
                }
                VkBufferImageCopy copy = {};
                copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                copy.imageExtent = { m_width, m_height, 1 };
                vkCmdCopyImageToBuffer(once, m_screenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read.buffer, 1, &copy);
                if (!endOnce(once))
                {
                    freeBlock(read);
                    return false;
                }
                if (m_hdr10)
                {
                    halvesToRgba8(static_cast<const u16*>(read.mapped), pixels, m_width * m_height * 4);
                }
                else
                {
                    memcpy(pixels, read.mapped, static_cast<size_t>(m_width) * m_height * 4);
                }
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

            static bool isHdr10(const VkSurfaceFormatKHR& f)
            {
                return f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT && (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
            }

            // Whether the surface can be sent as HDR10: Vulkan lists it where the display is in HDR.
            bool surfaceHasHdr10()
            {
                if (!m_colorSpaces || m_surface == VK_NULL_HANDLE)
                {
                    return false;
                }
                u32 count = 0;
                vkGetPhysicalDeviceSurfaceFormatsKHR(m_gpu, m_surface, &count, nullptr);
                std::vector<VkSurfaceFormatKHR> formats(count);
                vkGetPhysicalDeviceSurfaceFormatsKHR(m_gpu, m_surface, &count, formats.data());
                for (const VkSurfaceFormatKHR& f : formats)
                {
                    if (isHdr10(f))
                    {
                        return true;
                    }
                }
                return false;
            }

            bool hdrDisplay(float& peak, float& white) override
            {
                peak = white = 0;
#if defined(_WIN32)
                const WindowsDisplay d = windowsDisplay(m_window);
                peak = d.peak;
                white = d.white;
                return d.hdr && surfaceHasHdr10();
#else
                return surfaceHasHdr10();
#endif
            }

            bool setHdrOutput(bool on, float white, float peak) override
            {
                if (on && !surfaceHasHdr10())
                {
                    return false;
                }
                m_stale = m_stale || on != m_hdr10Wanted;
                m_hdr10Wanted = on;
                m_paperWhite = white > 0 ? white : 200;
                m_peak = peak > m_paperWhite ? peak : m_paperWhite;
                m_most = hdrMost(m_paperWhite, m_peak);
                return true;
            }

            bool hdrOutput() const override { return m_hdr10Wanted; }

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
#elif defined(__ANDROID__)
                extensions.push_back("VK_KHR_android_surface");
#elif defined(__linux__)
                extensions.push_back("VK_KHR_xlib_surface");
#endif
                // NX_VULKAN_CHECK=1 turns on Khronos' checks, where they are installed, and says what they find.
                const char* check = getenv("NX_VULKAN_CHECK");
                const bool checking = check && check[0] == '1' && hasLayer("VK_LAYER_KHRONOS_validation");
                const char* layer = "VK_LAYER_KHRONOS_validation";
                if (checking)
                {
                    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
                // Colours other than sRGB's for the screen: HDR10.
                m_colorSpaces = hasInstanceExtension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
                if (m_colorSpaces)
                {
                    extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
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

            static bool hasInstanceExtension(const char* name)
            {
                u32 count = 0;
                vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
                std::vector<VkExtensionProperties> all(count);
                vkEnumerateInstanceExtensionProperties(nullptr, &count, all.data());
                for (const VkExtensionProperties& e : all)
                {
                    if (strcmp(e.extensionName, name) == 0)
                    {
                        return true;
                    }
                }
                return false;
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
#elif defined(__ANDROID__)
                VkAndroidSurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR };
                info.window = static_cast<ANativeWindow*>(m_window->window);
                if (info.window && vkCreateAndroidSurfaceKHR(m_instance, &info, nullptr, &m_surface) == VK_SUCCESS)
                {
                    return true;
                }
#elif defined(__linux__)
                const CreateXlibSurface create = reinterpret_cast<CreateXlibSurface>(vkGetInstanceProcAddr(m_instance, "vkCreateXlibSurfaceKHR"));
                XlibSurfaceInfo info = { kXlibSurfaceInfo, nullptr, 0, m_window->display, m_window->window };
                if (create && create(m_instance, &info, nullptr, &m_surface) == VK_SUCCESS)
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
                    if (p.apiVersion < VK_API_VERSION_1_3 && !(p.apiVersion >= VK_API_VERSION_1_1 && hasDeviceExtension(gpu, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME) &&
                                                               hasDeviceExtension(gpu, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)))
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
                        const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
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
                    NX_INFO("vulkan: no GPU with 1.3, or 1.1 with what 1.3 added, that can show in the window");
                    return false;
                }
                if (best == 0 && !backendAsked())
                {
                    NX_INFO("vulkan: only %s, drawing on the CPU: used when asked for with --gpu vulkan", m_properties.deviceName);
                    return false;
                }
                vkGetPhysicalDeviceMemoryProperties(m_gpu, &m_memory);
                NX_INFO("vulkan: %s, %u.%u", m_properties.deviceName, VK_API_VERSION_MAJOR(m_properties.apiVersion), VK_API_VERSION_MINOR(m_properties.apiVersion));
                return true;
            }

            bool createDevice()
            {
                // Before 1.3 (phones, mostly): what 1.3 made its own, from the extensions that came first, and render
                // passes in place of dynamic rendering; the shaders are SPIR-V 1.3, as 1.1 takes.
                // NX_VULKAN_OLD=1 draws so on a GPU with 1.3 too, to try it where Khronos' checks are.
                const char* old = getenv("NX_VULKAN_OLD");
                m_old = m_properties.apiVersion < VK_API_VERSION_1_3 || (old && old[0] == '1' && hasDeviceExtension(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME) &&
                                                                        hasDeviceExtension(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME));
                VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
                VkPhysicalDeviceExtendedDynamicStateFeaturesEXT hasDynamic = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT };
                VkPhysicalDeviceSynchronization2FeaturesKHR hasSync = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR };
                if (m_old)
                {
                    features.pNext = &hasDynamic;
                    hasDynamic.pNext = &hasSync;
                }
                else
                {
                    features.pNext = &v13;
                }
                vkGetPhysicalDeviceFeatures2(m_gpu, &features);
                if (m_old ? !hasDynamic.extendedDynamicState || !hasSync.synchronization2 : !v13.dynamicRendering || !v13.synchronization2)
                {
                    NX_INFO("vulkan: the GPU lacks dynamic state or synchronization2");
                    return false;
                }
                VkPhysicalDeviceFeatures2 wanted = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                VkPhysicalDeviceVulkan13Features want13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
                VkPhysicalDeviceExtendedDynamicStateFeaturesEXT wantDynamic = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT };
                VkPhysicalDeviceSynchronization2FeaturesKHR wantSync = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR };
                if (m_old)
                {
                    wantDynamic.extendedDynamicState = VK_TRUE;
                    wantSync.synchronization2 = VK_TRUE;
                    wantDynamic.pNext = &wantSync;
                    wanted.pNext = &wantDynamic;
                }
                else
                {
                    want13.dynamicRendering = VK_TRUE;
                    want13.synchronization2 = VK_TRUE;
                    want13.shaderDemoteToHelperInvocation = v13.shaderDemoteToHelperInvocation;   // what discard becomes
                    wanted.pNext = &want13;
                }
                wanted.features.samplerAnisotropy = features.features.samplerAnisotropy;
                wanted.features.textureCompressionBC = features.features.textureCompressionBC;
                wanted.features.fillModeNonSolid = features.features.fillModeNonSolid;   // meshes drawn as lines
                wanted.features.depthClamp = features.features.depthClamp;               // shadows from what is behind the light
                wanted.features.tessellationShader = features.features.tessellationShader;   // Entity.tessellate
                // Rays: acceleration structures and ray queries, and buffers read by their address, where it has them all.
                VkPhysicalDeviceVulkan12Features want12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                VkPhysicalDeviceAccelerationStructureFeaturesKHR wantStructures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
                VkPhysicalDeviceRayQueryFeaturesKHR wantQueries = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
                std::vector<const char*> extensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
                if (m_old)
                {
                    extensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
                    extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
                }
                else   // rays only with 1.3
                {
                    VkPhysicalDeviceVulkan12Features has12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                    VkPhysicalDeviceAccelerationStructureFeaturesKHR hasStructures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
                    VkPhysicalDeviceRayQueryFeaturesKHR hasQueries = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
                    VkPhysicalDeviceFeatures2 has = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                    has.pNext = &has12;
                    has12.pNext = &hasStructures;
                    hasStructures.pNext = &hasQueries;
                    vkGetPhysicalDeviceFeatures2(m_gpu, &has);
                    const char* noRays = getenv("NX_NO_RAYS");
                    m_rays = hasDeviceExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && hasDeviceExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                             hasDeviceExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) && has12.bufferDeviceAddress && hasStructures.accelerationStructure &&
                             hasQueries.rayQuery && !(noRays && noRays[0] == '1');
                }
                if (m_rays)
                {
                    want12.bufferDeviceAddress = VK_TRUE;
                    wantStructures.accelerationStructure = VK_TRUE;
                    wantQueries.rayQuery = VK_TRUE;
                    want13.pNext = &want12;
                    want12.pNext = &wantStructures;
                    wantStructures.pNext = &wantQueries;
                    extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
                    extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
                    extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
                    VkPhysicalDeviceAccelerationStructurePropertiesKHR structures = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
                    VkPhysicalDeviceProperties2 properties = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
                    properties.pNext = &structures;
                    vkGetPhysicalDeviceProperties2(m_gpu, &properties);
                    m_scratchAlign = structures.minAccelerationStructureScratchOffsetAlignment ? structures.minAccelerationStructureScratchOffsetAlignment : 256;
                    NX_INFO("vulkan: rays can be traced");
                }
                m_lines = features.features.fillModeNonSolid == VK_TRUE;
                m_clamp = features.features.depthClamp == VK_TRUE;
                m_tess = features.features.tessellationShader == VK_TRUE;
                m_anisotropy = features.features.samplerAnisotropy == VK_TRUE;
                const float priority = 1;
                VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
                queue.queueFamilyIndex = m_family;
                queue.queueCount = 1;
                queue.pQueuePriorities = &priority;
                VkDeviceCreateInfo info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
                info.pNext = &wanted;
                info.queueCreateInfoCount = 1;
                info.pQueueCreateInfos = &queue;
                info.enabledExtensionCount = static_cast<u32>(extensions.size());
                info.ppEnabledExtensionNames = extensions.data();
                if (vkCreateDevice(m_gpu, &info, nullptr, &m_device) != VK_SUCCESS)
                {
                    NX_INFO("vulkan: no device");
                    return false;
                }
                volkLoadDevice(m_device);
                if (m_old)
                {
                    // 1.3's own calls, by the extensions' names for them.
                    vkCmdPipelineBarrier2 = vkCmdPipelineBarrier2KHR;
                    vkCmdSetCullMode = vkCmdSetCullModeEXT;
                    vkCmdSetFrontFace = vkCmdSetFrontFaceEXT;
                    vkCmdSetPrimitiveTopology = vkCmdSetPrimitiveTopologyEXT;
                    vkCmdSetDepthTestEnable = vkCmdSetDepthTestEnableEXT;
                    vkCmdSetDepthWriteEnable = vkCmdSetDepthWriteEnableEXT;
                    vkCmdSetDepthCompareOp = vkCmdSetDepthCompareOpEXT;
                    vkCmdSetStencilTestEnable = vkCmdSetStencilTestEnableEXT;
                    vkCmdSetStencilOp = vkCmdSetStencilOpEXT;
                    NX_INFO("vulkan: before 1.3, so drawing with render passes");
                }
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
                // Compressed pictures (BC1 and BC3) as they are, where the GPU reads them; else they are made RGBA.
                VkFormatProperties bc1, bc3;
                vkGetPhysicalDeviceFormatProperties(m_gpu, VK_FORMAT_BC1_RGB_UNORM_BLOCK, &bc1);
                vkGetPhysicalDeviceFormatProperties(m_gpu, VK_FORMAT_BC3_UNORM_BLOCK, &bc3);
                const VkFormatFeatureFlags reads = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
                m_bc = wanted.features.textureCompressionBC && (bc1.optimalTilingFeatures & reads) == reads && (bc3.optimalTilingFeatures & reads) == reads;
                if (!m_bc)
                {
                    NX_INFO("vulkan: the GPU can't read BC1 and BC3, so compressed pictures are made RGBA as they are loaded");
                }
                return true;
            }

            bool hasDeviceExtension(const char* name) const { return hasDeviceExtension(m_gpu, name); }

            static bool hasDeviceExtension(VkPhysicalDevice gpu, const char* name)
            {
                u32 count = 0;
                vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
                std::vector<VkExtensionProperties> all(count);
                vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, all.data());
                for (const VkExtensionProperties& e : all)
                {
                    if (strcmp(e.extensionName, name) == 0)
                    {
                        return true;
                    }
                }
                return false;
            }

            void windowSize(u32& width, u32& height) const
            {
                width = height = 0;
#if defined(__linux__) || defined(__ANDROID__)
                if (m_window && m_window->gl.size)
                {
                    m_window->gl.size(m_window->gl.user, width, height);
                }
#endif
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
                VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;
                m_turned = false;
                if (caps.currentExtent.width != 0xFFFFFFFFu)
                {
                    w = caps.currentExtent.width;
                    h = caps.currentExtent.height;
                }
                // A phone turned on its side: a hint to turn its surface, which some say the size it is upright and some
                // the window's. Drawn the window's size and way round instead, and turned by Android as it shows it.
                if ((transform & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)) &&
                    (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR))
                {
                    u32 ww = 0, wh = 0;
                    windowSize(ww, wh);
                    if ((ww > wh) != (w > h))
                    {
                        const u32 t = w;
                        w = h;
                        h = t;
                    }
                    transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
                    m_turned = true;
                }
                else if (transform & VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR && (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR))
                {
                    transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
                    m_turned = true;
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
                // HDR10, where it is wanted and the surface has it.
                m_hdr10 = false;
                for (const VkSurfaceFormatKHR& f : formats)
                {
                    if (m_hdr10Wanted && isHdr10(f))
                    {
                        format = f;
                        m_hdr10 = true;
                        break;
                    }
                }
                m_screenFormat = m_hdr10 ? kBrightFormat : kScreenFormat;
                m_colorFormat = m_screenFormat;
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
                info.preTransform = transform;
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
                m_drawn.resize(count);
                for (u32 i = 0; i < count; i++)
                {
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
                depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                if (vkCreateImage(m_device, &depth, nullptr, &m_depthImage) != VK_SUCCESS || !bindImage(m_depthImage, m_depthMemory))
                {
                    return false;
                }
                m_depthView = view(m_depthImage, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1);
                VkImageCreateInfo screen = depth;
                screen.format = m_screenFormat;
                screen.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                if (vkCreateImage(m_device, &screen, nullptr, &m_screenImage) != VK_SUCCESS || !bindImage(m_screenImage, m_screenMemory))
                {
                    return false;
                }
                m_screenView = view(m_screenImage, m_screenFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1);
                // Drawn into as the HDR display wants it.
                for (u32 i = 0; m_hdr10 && i < count; i++)
                {
                    m_swapViews.push_back(view(m_swapImages[i], m_swapFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1));
                }
                return true;
            }

            void freeSwapchain()
            {
                freeWorks();   // the screen's size
                for (VkSemaphore s : m_drawn)
                {
                    vkDestroySemaphore(m_device, s, nullptr);
                }
                m_drawn.clear();
                for (VkImageView v : m_swapViews)
                {
                    vkDestroyImageView(m_device, v, nullptr);
                }
                m_swapViews.clear();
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
                    if (vkAllocateCommandBuffers(m_device, &info, &f.commands) != VK_SUCCESS || vkAllocateCommandBuffers(m_device, &info, &f.uploads) != VK_SUCCESS || vkCreateFence(m_device, &fence, nullptr, &f.done) != VK_SUCCESS ||
                        vkCreateSemaphore(m_device, &semaphore, nullptr, &f.acquired) != VK_SUCCESS || !makeBlock(f.stream[0], kStreamVertices * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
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
                if (!compile(kFlatVertex, kFlatFragment, vs, fs, error, sizeof(error), m_old))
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

            // A sample count as it goes in a pipeline's key: its power of two, 0 for one sample up to 6 for 64.
            static u32 samplesKey(u32 samples)
            {
                u32 k = 0;
                while (k < 7 && (1u << k) < samples)
                {
                    k++;
                }
                return k;
            }

            // The 2D pipeline for a blend, lines or triangles, and whether colour is written (not while marking a mask).
            // Keyed on the sample count, as a pipeline made for one count can't draw into another. Everything else is set
            // as each draw is made.
            VkPipeline flat(Blend blend, bool lines, bool colour, bool bright)
            {
                const u32 key = (((static_cast<u32>(blend) * 2 + (lines ? 1 : 0)) * 2 + (colour ? 1 : 0)) * 2 + (bright ? 1 : 0)) * 8 + samplesKey(m_samples);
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
                samples.rasterizationSamples = static_cast<VkSampleCountFlagBits>(m_samples);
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
                rendering.pColorAttachmentFormats = bright ? &kBrightFormat : &kScreenFormat;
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
                forRenderPass(info);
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
                const ClipRect c = clampScissor(s, m_width, m_height);
                const VkRect2D rect = { { c.x, c.y }, { static_cast<u32>(c.width), static_cast<u32>(c.height) } };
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
                        const VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * 16 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool * 4 },
                                                                { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kSetsPerPool }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool } };
                        VkDescriptorPoolCreateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
                        info.maxSets = kSetsPerPool;
                        info.poolSizeCount = m_rays ? 4 : 2;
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
            bool makeBlock(Block& b, VkDeviceSize size, VkBufferUsageFlags usage, bool local = false)
            {
                VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
                info.size = size;
                info.usage = usage;
                if (m_rays)
                {
                    // Any may be read by its address: a mesh's by acceleration structures and by rays that hit it.
                    info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
                }
                info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                if (vkCreateBuffer(m_device, &info, nullptr, &b.buffer) != VK_SUCCESS)
                {
                    return false;
                }
                VkMemoryRequirements need;
                vkGetBufferMemoryRequirements(m_device, b.buffer, &need);
                const int type = memoryType(need.memoryTypeBits, local ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
                VkMemoryAllocateInfo allocate = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
                allocate.allocationSize = need.size;
                allocate.memoryTypeIndex = static_cast<u32>(type);
                VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };
                flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
                if (m_rays)
                {
                    allocate.pNext = &flags;
                }
                if (type < 0 || vkAllocateMemory(m_device, &allocate, nullptr, &b.memory) != VK_SUCCESS)
                {
                    freeBlock(b);
                    return false;
                }
                vkBindBufferMemory(m_device, b.buffer, b.memory, 0);
                if (!local)
                {
                    vkMapMemory(m_device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped);
                }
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
                    retire(g);
                }
                b = Block();
            }

            // Kept until the frames that may use it are done: see RetireQueue.
            void retire(const Garbage& g) { m_garbage.add(g, m_frame, m_inFrame); }

            void letGo(const Garbage& g)
            {
                vkDestroyImageView(m_device, g.view, nullptr);
                vkDestroyImage(m_device, g.image, nullptr);
                if (g.structure)
                {
                    vkDestroyAccelerationStructureKHR(m_device, g.structure, nullptr);
                }
                vkDestroyBuffer(m_device, g.buffer, nullptr);
                vkFreeMemory(m_device, g.memory, nullptr);
                vkDestroyPipeline(m_device, g.pipeline, nullptr);
                vkDestroyShaderModule(m_device, g.module, nullptr);
                vkDestroyFramebuffer(m_device, g.framebuffer, nullptr);
            }

            // What the frame in that slot threw away, now that its fence is done.
            void collect(u32 slot)
            {
                m_garbage.collect(slot, [this](const Garbage& g) { letGo(g); });
            }

            void collectAll()
            {
                m_garbage.collectAll([this](const Garbage& g) { letGo(g); });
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

            // BC1 or BC3 as RGBA, rows top first as they were, for a GPU that can't read them. BC1's four colours, or three
            // and black, have no alpha, as VK_FORMAT_BC1_RGB_UNORM_BLOCK's don't.
            static void decodeBc(const TextureData& data, u8* rgba)
            {
                const bool bc3 = data.format == PixelFormat::Bc3;
                const u32 across = (data.fullWidth + 3) / 4, down = (data.fullHeight + 3) / 4;
                const u8* block = data.pixels;
                for (u32 by = 0; by < down; by++)
                {
                    for (u32 bx = 0; bx < across; bx++, block += bc3 ? 16 : 8)
                    {
                        u8 alphas[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
                        u64 alphaBits = 0;
                        const u8* colour = block;
                        if (bc3)
                        {
                            const u32 a0 = block[0], a1 = block[1];
                            for (u32 i = 0; i < 8; i++)
                            {
                                const u32 a = i == 0 ? a0 : i == 1 ? a1 : a0 > a1 ? ((8 - i) * a0 + (i - 1) * a1) / 7 : i < 6 ? ((6 - i) * a0 + (i - 1) * a1) / 5 : i == 6 ? 0u : 255u;
                                alphas[i] = static_cast<u8>(a);
                            }
                            for (u32 i = 0; i < 6; i++)
                            {
                                alphaBits |= static_cast<u64>(block[2 + i]) << (8 * i);
                            }
                            colour = block + 8;
                        }
                        const u32 c0 = static_cast<u32>(colour[0] | (colour[1] << 8)), c1 = static_cast<u32>(colour[2] | (colour[3] << 8));
                        const u32 bits = static_cast<u32>(colour[4] | (colour[5] << 8) | (colour[6] << 16)) | (static_cast<u32>(colour[7]) << 24);
                        u32 palette[4][3];
                        const u32 ends[2] = { c0, c1 };
                        for (u32 e = 0; e < 2; e++)
                        {
                            palette[e][0] = (((ends[e] >> 11) & 31) * 255 + 15) / 31;
                            palette[e][1] = (((ends[e] >> 5) & 63) * 255 + 31) / 63;
                            palette[e][2] = ((ends[e] & 31) * 255 + 15) / 31;
                        }
                        for (u32 k = 0; k < 3; k++)
                        {
                            if (c0 > c1 || bc3)
                            {
                                palette[2][k] = (2 * palette[0][k] + palette[1][k]) / 3;
                                palette[3][k] = (palette[0][k] + 2 * palette[1][k]) / 3;
                            }
                            else
                            {
                                palette[2][k] = (palette[0][k] + palette[1][k]) / 2;
                                palette[3][k] = 0;
                            }
                        }
                        for (u32 i = 0; i < 16; i++)
                        {
                            const u32 x = bx * 4 + i % 4, y = by * 4 + i / 4;
                            if (x >= data.fullWidth || y >= data.fullHeight)
                            {
                                continue;
                            }
                            const u32 c = (bits >> (2 * i)) & 3;
                            u8* to = rgba + (static_cast<size_t>(y) * data.fullWidth + x) * 4;
                            to[0] = static_cast<u8>(palette[c][0]);
                            to[1] = static_cast<u8>(palette[c][1]);
                            to[2] = static_cast<u8>(palette[c][2]);
                            to[3] = alphas[(alphaBits >> (3 * i)) & 7];
                        }
                    }
                }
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
                vkDestroyImageView(m_device, t.depthView, nullptr);
                vkDestroyImage(m_device, t.depthImage, nullptr);
                vkFreeMemory(m_device, t.depthMemory, nullptr);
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

            // A frame's fence waited for. Once lost, not waited for at all: a frame whose submit failed never signals it.
            bool waitDone(Frame& f)
            {
                if (m_lost)
                {
                    return false;
                }
                const VkResult waited = vkWaitForFences(m_device, 1, &f.done, VK_TRUE, UINT64_MAX);
                if (waited != VK_SUCCESS)
                {
                    noteLost(waited, "wait");
                    return false;
                }
                return true;
            }

            // The device lost (a reset, a driver update), or a frame not submitted: said once, with where and why, and no
            // frame is begun again.
            void noteLost(VkResult result, const char* where)
            {
                if (!m_lost)
                {
                    m_lost = true;
                    NX_ERROR("vulkan: the device was lost at %s (%d); nothing more is drawn", where, static_cast<int>(result));
                }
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
                if (vkBeginCommandBuffer(once, &begin) != VK_SUCCESS)
                {
                    vkFreeCommandBuffers(m_device, m_commandPool, 1, &once);
                    return VK_NULL_HANDLE;
                }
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

            // --- Render passes, before 1.3 ---

            // Made once for each set of formats, samples and what is done with each attachment at the start and end, and
            // kept while the device is. Layouts don't change in them: the barriers around them do that, as with
            // dynamic rendering. Writes before one are waited for, as one drawing often goes on from another.
            VkRenderPass renderPass(u32 colors, const VkFormat* formats, VkFormat depth, u32 samples, const VkAttachmentLoadOp* loads, const VkAttachmentStoreOp* stores)
            {
                PassKey key = {};
                key.colors = colors;
                key.depth = depth;
                key.samples = samples;
                for (u32 i = 0; i < colors + (depth ? 1 : 0); i++)
                {
                    if (i < colors)
                    {
                        key.formats[i] = formats[i];
                    }
                    key.loads[i] = loads[i];
                    key.stores[i] = stores[i];
                }
                for (const RenderPass& p : m_renderPasses)
                {
                    if (memcmp(&p.key, &key, sizeof(key)) == 0)
                    {
                        return p.pass;
                    }
                }
                VkAttachmentDescription a[kMostColors + 1] = {};
                VkAttachmentReference refs[kMostColors] = {};
                VkAttachmentReference depthRef = {};
                const VkSampleCountFlagBits count = static_cast<VkSampleCountFlagBits>(samples);
                for (u32 i = 0; i < colors; i++)
                {
                    a[i] = { 0, formats[i], count, loads[i], stores[i], VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                    refs[i] = { i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                }
                VkSubpassDescription subpass = {};
                subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                subpass.colorAttachmentCount = colors;
                subpass.pColorAttachments = refs;
                if (depth)
                {
                    const bool stencil = depth != VK_FORMAT_D32_SFLOAT && depth != VK_FORMAT_D16_UNORM;
                    a[colors] = { 0, depth, count, loads[colors], stores[colors], stencil ? loads[colors] : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  stencil ? stores[colors] : VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                    depthRef = { colors, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                    subpass.pDepthStencilAttachment = &depthRef;
                }
                VkSubpassDependency before = {};
                before.srcSubpass = VK_SUBPASS_EXTERNAL;
                before.dstSubpass = 0;
                before.srcStageMask = before.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                before.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                before.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                VkRenderPassCreateInfo info = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
                info.attachmentCount = colors + (depth ? 1 : 0);
                info.pAttachments = a;
                info.subpassCount = 1;
                info.pSubpasses = &subpass;
                info.dependencyCount = 1;
                info.pDependencies = &before;
                RenderPass made = { key, VK_NULL_HANDLE };
                if (vkCreateRenderPass(m_device, &info, nullptr, &made.pass) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: no render pass");
                    return VK_NULL_HANDLE;
                }
                m_renderPasses.push_back(made);
                return made.pass;
            }

            // A pipeline, before 1.3, for a render pass like those it is drawn in: only formats and samples matter.
            void forRenderPass(VkGraphicsPipelineCreateInfo& info)
            {
                if (!m_old)
                {
                    return;
                }
                const VkPipelineRenderingCreateInfo* r = static_cast<const VkPipelineRenderingCreateInfo*>(info.pNext);
                const VkAttachmentLoadOp loads[kMostColors + 1] = { VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD };
                const VkAttachmentStoreOp stores[kMostColors + 1] = { VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE };
                info.renderPass = renderPass(r->colorAttachmentCount, r->pColorAttachmentFormats, r->depthAttachmentFormat, info.pMultisampleState->rasterizationSamples, loads, stores);
                info.subpass = 0;
                info.pNext = r->pNext;
            }

            // Drawing into what rendering says begins: dynamic rendering, or before 1.3 a render pass and a framebuffer
            // for this once, thrown away when the frame is done. The formats are the attachments' own.
            void beginRendering(const VkRenderingInfo& rendering, const VkFormat* formats, VkFormat depth, u32 samples)
            {
                if (!m_old)
                {
                    vkCmdBeginRendering(m_commands, &rendering);
                    return;
                }
                VkAttachmentLoadOp loads[kMostColors + 1];
                VkAttachmentStoreOp stores[kMostColors + 1];
                VkImageView views[kMostColors + 1];
                VkClearValue clears[kMostColors + 1];
                u32 n = 0;
                for (u32 i = 0; i < rendering.colorAttachmentCount; i++, n++)
                {
                    const VkRenderingAttachmentInfo& c = rendering.pColorAttachments[i];
                    loads[n] = c.loadOp;
                    stores[n] = c.storeOp;
                    views[n] = c.imageView;
                    clears[n] = c.clearValue;
                }
                if (rendering.pDepthAttachment)
                {
                    const VkRenderingAttachmentInfo& d = *rendering.pDepthAttachment;
                    loads[n] = d.loadOp;
                    stores[n] = d.storeOp;
                    views[n] = d.imageView;
                    clears[n] = d.clearValue;
                    n++;
                }
                VkFramebufferCreateInfo frame = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
                frame.renderPass = renderPass(rendering.colorAttachmentCount, formats, rendering.pDepthAttachment ? depth : VK_FORMAT_UNDEFINED, samples, loads, stores);
                frame.attachmentCount = n;
                frame.pAttachments = views;
                frame.width = rendering.renderArea.offset.x + rendering.renderArea.extent.width;
                frame.height = rendering.renderArea.offset.y + rendering.renderArea.extent.height;
                frame.layers = 1;
                Garbage g;
                if (frame.renderPass == VK_NULL_HANDLE || vkCreateFramebuffer(m_device, &frame, nullptr, &g.framebuffer) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: no framebuffer");
                    return;
                }
                retire(g);
                VkRenderPassBeginInfo begin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
                begin.renderPass = frame.renderPass;
                begin.framebuffer = g.framebuffer;
                begin.renderArea = rendering.renderArea;
                begin.clearValueCount = n;
                begin.pClearValues = clears;
                vkCmdBeginRenderPass(m_commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
            }

            void endRendering()
            {
                if (m_old)
                {
                    vkCmdEndRenderPass(m_commands);
                }
                else
                {
                    vkCmdEndRendering(m_commands);
                }
            }

            // --- The screen's drawing, stopped and begun again around what is drawn elsewhere ---

            // Into the screen, or the picture being drawn into. clear: the colour to clear it to; otherwise it goes on
            // from what it has. Depth and stencil are cleared too, or kept.
            void beginScreen(const Color* clear, bool clearDepth)
            {
                VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                color.imageView = m_colorView;
                color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                if (clear)
                {
                    color.clearValue.color = { { clear->r, clear->g, clear->b, clear->a } };
                }
                VkRenderingAttachmentInfo depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                depth.imageView = m_drawDepthView;
                depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                depth.clearValue.depthStencil = { 1.0f, 0 };
                VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, { m_width, m_height } };
                rendering.layerCount = 1;
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachments = &color;
                rendering.pDepthAttachment = &depth;
                rendering.pStencilAttachment = &depth;
                beginRendering(rendering, &m_colorFormat, m_depthFormat, m_samples);
                m_rendering = true;
                m_bound = VK_NULL_HANDLE;
                m_space = true;   // so that the next 2D draw sets the whole screen's viewport
                leaveSpace();
            }

            void endScreen()
            {
                if (m_rendering)
                {
                    endRendering();
                    m_rendering = false;
                }
            }

            // Drawing goes on into what it was, after a pass or a copy stopped it.
            void resume()
            {
                if (!m_rendering)
                {
                    beginScreen(nullptr, false);
                }
            }

            // The screen, or while light brighter than white is on, the float picture in its place.
            void drawToScreen()
            {
                m_colorImage = m_hdrOn ? m_hdr.image : m_screenImage;
                m_colorView = m_hdrOn ? m_hdr.view : m_screenView;
                m_colorFormat = m_hdrOn ? kBrightFormat : m_screenFormat;
                m_drawDepthView = m_depthView;
            }

            bool bright() const { return m_colorFormat == kBrightFormat; }

            // What the frame has drawn so far, run and waited for; the frame goes on in the same commands. Outside
            // drawing: endScreen first, beginScreen after.
            bool flush()
            {
                vkEndCommandBuffer(m_commands);
                VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &m_commands;
                const bool fine = vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(m_queue) == VK_SUCCESS;
                VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
                begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(m_commands, &begin);
                return fine;
            }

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

            // A block for the shaders in space, in this frame's ring: its offset, or kNoBlock when the ring is full, and
            // then what would have used it is refused rather than reading another draw's block.
            u32 uniforms(const void* data, size_t size)
            {
                Frame& f = m_frames[m_frame];
                const VkDeviceSize align = m_properties.limits.minUniformBufferOffsetAlignment ? m_properties.limits.minUniformBufferOffsetAlignment : 256;
                const VkDeviceSize at = (f.used + align - 1) / align * align;
                // Most blocks fit in kBlockBytes; a view's, with all its lights, takes more. Whatever is bound where the
                // view's block goes can be read as far as a view's, so that much is left free at the end.
                const VkDeviceSize room = size > kBlockBytes ? (size + align - 1) / align * align : kBlockBytes;
                if (at + room + sizeof(ViewUniforms) > f.uniforms.size)
                {
                    if (f.used < f.uniforms.size)
                    {
                        NX_WARN("vulkan: more blocks of uniforms in a frame than there is room for; the rest of the frame's are refused");
                        f.used = f.uniforms.size;   // said once a frame
                    }
                    return kNoBlock;
                }
                memset(static_cast<u8*>(f.uniforms.mapped) + at, 0, static_cast<size_t>(room));
                memcpy(static_cast<u8*>(f.uniforms.mapped) + at, data, size);
                f.used = at + room;
                return static_cast<u32>(at);
            }

            // What every set binds, from 4 on, by binding: white, the shadow map and a white volume, unless a draw says.
            struct Images
            {
                VkDescriptorImageInfo at[kSpaceBindings - kBlocks];
                VkDescriptorImageInfo& operator[](u32 binding) { return at[binding - kBlocks]; }
            };

            Images defaults()
            {
                Images images;
                const TextureSlot* white = m_textures.get(m_white);
                const VkSampler usual = sampler(Filter::Linear, Wrap::Clamp, 0, false);
                for (VkDescriptorImageInfo& i : images.at)
                {
                    i = { usual, white->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                }
                images[5] = { m_shadowSampler, m_shadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                images[6] = { sampler(Filter::Linear, Wrap::Repeat, 0, false), m_volumeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                return images;
            }

            // A set for this frame: the blocks, each at an offset given as it is bound, and the pictures.
            VkDescriptorSet setOf(const Images& images)
            {
                VkDescriptorSet set = allocate(m_spaceSetLayout);
                if (set == VK_NULL_HANDLE)
                {
                    return set;
                }
                VkDescriptorBufferInfo blocks[kBlocks];
                for (u32 b = 0; b < kBlocks; b++)
                {
                    blocks[b] = { m_frames[m_frame].uniforms.buffer, 0, b == 0 ? sizeof(ViewUniforms) : kBlockBytes };
                }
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
                writes[1].pImageInfo = images.at;
                if (!m_rays)
                {
                    vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
                    return set;
                }
                // The scene as rays see it this frame, if it was given; else one with nothing in it.
                const Frame& f = m_frames[m_frame];
                VkWriteDescriptorSet more[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
                VkWriteDescriptorSetAccelerationStructureKHR scene = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
                scene.accelerationStructureCount = 1;
                scene.pAccelerationStructures = f.traced ? &f.scene : &m_emptyScene;
                more[0].pNext = &scene;
                more[0].dstSet = set;
                more[0].dstBinding = kSpaceBindings;
                more[0].descriptorCount = 1;
                more[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
                const VkDescriptorBufferInfo records = { f.records.buffer, 0, VK_WHOLE_SIZE };
                more[1].dstSet = set;
                more[1].dstBinding = kSpaceBindings + 1;
                more[1].descriptorCount = 1;
                more[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                more[1].pBufferInfo = &records;
                const VkWriteDescriptorSet all[4] = { writes[0], writes[1], more[0], more[1] };
                vkUpdateDescriptorSets(m_device, 4, all, 0, nullptr);
                return set;
            }

            // An effect's two pictures more, repeated: white where it has none, or is reading what is being drawn into.
            void extras(Images& images, const EffectSlot& effect)
            {
                const VkSampler repeat = sampler(Filter::Linear, Wrap::Repeat, 0, false);
                for (u32 i = 0; i < 2; i++)
                {
                    const TextureSlot* t = effect.extras[i] && effect.extras[i] != m_drawing ? m_textures.get(effect.extras[i]) : nullptr;
                    if (t && !t->volume)
                    {
                        images[12 + i] = { repeat, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    }
                }
            }

            // The set a draw in space reads: the blocks, its picture, the shadow map, a volume, its material's maps,
            // the sky's picture and an effect's own. White, or nothing, for those it hasn't.
            VkDescriptorSet spaceSet(const TextureSlot& texture, bool repeat, const Texture* maps, Texture volume = {}, const EffectSlot* effect = nullptr, Texture heights = {})
            {
                const TextureSlot* sky = m_skyPicture ? m_textures.get(m_skyPicture) : nullptr;
                const VkSampler usual = sampler(Filter::Linear, repeat ? Wrap::Repeat : Wrap::Clamp, texture.anisotropy, texture.mips > 1);
                Images images = defaults();
                images[4] = { usual, texture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                for (u32 k = 0; k < 4; k++)
                {
                    const TextureSlot* t = maps && maps[k] && maps[k] != m_drawing ? m_textures.get(maps[k]) : nullptr;
                    if (t && !t->volume)
                    {
                        images[7 + k] = { usual, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    }
                }
                if (sky)
                {
                    images[11] = { sampler(Filter::Linear, Wrap::Repeat, 0, sky->mips > 1), sky->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                }
                if (const TextureSlot* v = volume ? m_textures.get(volume) : nullptr)
                {
                    if (v->volume)
                    {
                        images[6] = { sampler(Filter::Linear, Wrap::Repeat, 0, false), v->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    }
                }
                if (effect)
                {
                    extras(images, *effect);
                }
                // Each part of the view's lights, where particles' speeds are in theirs: read pixel by pixel.
                if (const TextureSlot* c = m_clusterMap ? m_textures.get(m_clusterMap) : nullptr)
                {
                    images[17] = { sampler(Filter::Nearest, Wrap::Clamp, 0, false), c->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                }
                // Tessellation's height map, where particles' places are in theirs.
                if (const TextureSlot* h = heights ? m_textures.get(heights) : nullptr)
                {
                    if (!h->volume)
                    {
                        images[16] = { sampler(Filter::Linear, Wrap::Repeat, 0, h->mips > 1), h->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    }
                }
                return setOf(images);
            }

            // Over the whole view, for the sky and shapes by distance: OpenGL's screen pass.
            bool screen(Program program, const void* field, size_t size)
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                VkPipeline chosen = space(program, Blend::None, false, bright());
                const TextureSlot* white = m_textures.get(m_white);
                VkDescriptorSet set = chosen ? spaceSet(*white, false, nullptr) : VK_NULL_HANDLE;
                if (set == VK_NULL_HANDLE)
                {
                    return false;
                }
                resume();
                enterSpace();
                bindSpace(chosen);
                vkCmdSetCullMode(m_commands, VK_CULL_MODE_NONE);
                vkCmdSetDepthWriteEnable(m_commands, program == Program::Field);
                const u32 offsets[kBlocks] = { m_viewOffset, 0, field ? uniforms(field, size) : 0, 0 };
                if (offsets[0] == kNoBlock || offsets[2] == kNoBlock)
                {
                    m_current.rejected++;
                    return false;
                }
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
                    const std::string vs = vulkanShader(vertex, 3), fs = vulkanShader(fragment, 4, m_rays);
                    std::vector<u32> v, f;
                    if (!compile(vs.c_str(), fs.c_str(), v, f, error, sizeof(error), m_old))
                    {
                        NX_ERROR("vulkan: space's shader %u wouldn't compile: %.1500s", p, error);
                        return false;
                    }
                    m_spaceModules[p * 2] = module(v);
                    m_spaceModules[p * 2 + 1] = module(f);
                }
                // The mesh's, cut into more as it is drawn, where the GPU can: none is no fault.
                if (m_tess)
                {
                    const char* vertex[2] = { kMeshCommon, kMeshVertex };
                    const char* control[3] = { kMeshCommon, kMeshTessFactor, kMeshTessControl };
                    const char* evaluation[3] = { kMeshCommon, kMeshTessEvaluationIn, kMeshTessEvaluation };
                    const char* fragment[4] = { kMeshCommon, kShade, kMeshFinish, kMeshFragment };
                    const std::string parts[4] = { vulkanShader(vertex, 2), vulkanShader(control, 3), vulkanShader(evaluation, 3), vulkanShader(fragment, 4, m_rays) };
                    const char* stageSources[4] = { parts[0].c_str(), parts[1].c_str(), parts[2].c_str(), parts[3].c_str() };
                    std::vector<u32> words[4];
                    if (compileTessellated(stageSources, words, error, sizeof(error), m_old))
                    {
                        for (u32 k = 0; k < 4; k++)
                        {
                            m_tessModules[k] = module(words[k]);
                        }
                    }
                    else
                    {
                        NX_WARN("vulkan: tessellation's shaders wouldn't compile, so it is off: %.1500s", error);
                        m_tess = false;
                    }
                }
                // One set for them all: the blocks, each at an offset given as it is bound; then the pictures.
                VkDescriptorSetLayoutBinding bindings[kSpaceBindings + 2] = {};
                for (u32 b = 0; b < kSpaceBindings + 2; b++)
                {
                    bindings[b].binding = b;
                    bindings[b].descriptorType = b < kBlocks ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    bindings[b].descriptorCount = 1;
                    bindings[b].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
                                             (m_tess ? VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT : 0);
                }
                // Rays: the scene, and what each thing in it is, for space's fragment shaders.
                bindings[kSpaceBindings].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
                bindings[kSpaceBindings].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                bindings[kSpaceBindings + 1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bindings[kSpaceBindings + 1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                if (m_rays && !createRays())
                {
                    NX_WARN("vulkan: rays can't be traced after all");
                    m_rays = false;
                }
                VkDescriptorSetLayoutCreateInfo set = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
                set.bindingCount = kSpaceBindings + (m_rays ? 2 : 0);
                set.pBindings = bindings;
                if (vkCreateDescriptorSetLayout(m_device, &set, nullptr, &m_spaceSetLayout) != VK_SUCCESS)
                {
                    return false;
                }
                VkPipelineLayoutCreateInfo layout = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
                const VkPushConstantRange push = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes };
                layout.setLayoutCount = 1;
                layout.pSetLayouts = &m_spaceSetLayout;
                layout.pushConstantRangeCount = 1;
                layout.pPushConstantRanges = &push;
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
            VkPipeline space(Program program, Blend blend, bool lines, bool bright, bool tess = false)
            {
                const bool shadowing = program == Program::Shadow || program == Program::ShadowCopies;
                const u32 sampleCount = shadowing ? 1 : m_samples;
                tess = tess && program == Program::Mesh && m_tess;
                const u32 key = (((static_cast<u32>(tess ? Program::Mesh : program) * static_cast<u32>(Blend::Count) + static_cast<u32>(blend)) * 2 + (lines ? 1 : 0)) * 2 + (bright ? 1 : 0)) * 8 + samplesKey(sampleCount);
                if (key >= kSpacePipelines)
                {
                    return VK_NULL_HANDLE;
                }
                VkPipeline* cached = tess ? &m_tessPipelines[key] : &m_spacePipelines[key];
                if (*cached)
                {
                    return *cached;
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
                // Cut into more as it is drawn: its own vertex and fragment shaders, with control and evaluation between.
                VkPipelineShaderStageCreateInfo tessStages[4] = {};
                const VkShaderStageFlagBits tessKinds[4] = { VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_FRAGMENT_BIT };
                for (u32 k = 0; k < 4; k++)
                {
                    tessStages[k].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                    tessStages[k].stage = tessKinds[k];
                    tessStages[k].module = m_tessModules[k];
                    tessStages[k].pName = "main";
                }
                VkPipelineTessellationStateCreateInfo patches = { VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO };
                patches.patchControlPoints = 3;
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
                assembly.topology = tess ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
                viewport.viewportCount = 1;
                viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
                raster.polygonMode = lines ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
                raster.lineWidth = 1;
                raster.depthBiasEnable = shadow ? VK_TRUE : VK_FALSE;
                raster.depthClampEnable = shadow && m_clamp ? VK_TRUE : VK_FALSE;
                VkPipelineMultisampleStateCreateInfo samples = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
                samples.rasterizationSamples = static_cast<VkSampleCountFlagBits>(sampleCount);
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
                rendering.pColorAttachmentFormats = bright ? &kBrightFormat : &kScreenFormat;
                rendering.depthAttachmentFormat = shadow ? shadowFormat : m_depthFormat;
                rendering.stencilAttachmentFormat = shadow ? VK_FORMAT_UNDEFINED : m_depthFormat;
                VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
                info.pNext = &rendering;
                info.stageCount = tess ? 4 : 2;
                info.pStages = tess ? tessStages : stages;
                info.pTessellationState = tess ? &patches : nullptr;
                info.pVertexInputState = &input;
                info.pInputAssemblyState = &assembly;
                info.pViewportState = &viewport;
                info.pRasterizationState = &raster;
                info.pMultisampleState = &samples;
                info.pDepthStencilState = &depth;
                info.pColorBlendState = &blending;
                info.pDynamicState = &dynamics;
                info.layout = m_spaceLayout;
                forRenderPass(info);
                if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, cached) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: a pipeline in space wouldn't be made");
                    *cached = VK_NULL_HANDLE;
                }
                return *cached;
            }

            // --- Rays ---

            VkDeviceAddress addressOf(VkBuffer buffer) const
            {
                VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
                info.buffer = buffer;
                return vkGetBufferDeviceAddress(m_device, &info);
            }

            void freeStructure(VkAccelerationStructureKHR& structure, Block& storage)
            {
                if (structure)
                {
                    vkDestroyAccelerationStructureKHR(m_device, structure, nullptr);
                }
                structure = VK_NULL_HANDLE;
                freeBlock(storage);
            }

            void throwAway(VkAccelerationStructureKHR& structure, Block& storage)
            {
                Garbage g;
                g.structure = structure;
                g.buffer = storage.buffer;
                g.memory = storage.memory;
                retire(g);
                structure = VK_NULL_HANDLE;
                storage = Block();
            }

            // Room to build in, at least so much: made larger, and the smaller thrown away, as it must.
            bool scratch(VkDeviceSize bytes)
            {
                if (m_scratch.size >= bytes)
                {
                    return true;
                }
                throwAway(m_scratch);
                VkDeviceSize size = 1u << 20;
                while (size < bytes)
                {
                    size *= 2;
                }
                return makeBlock(m_scratch, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
            }

            // A structure of its kind, at least so big, in storage of its own.
            bool makeStructure(VkAccelerationStructureTypeKHR type, VkDeviceSize bytes, VkAccelerationStructureKHR& structure, Block& storage)
            {
                if (!makeBlock(storage, bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, true))
                {
                    return false;
                }
                VkAccelerationStructureCreateInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
                info.buffer = storage.buffer;
                info.size = bytes;
                info.type = type;
                if (vkCreateAccelerationStructureKHR(m_device, &info, nullptr, &structure) != VK_SUCCESS)
                {
                    freeBlock(storage);
                    return false;
                }
                return true;
            }

            void structureBarrier(VkPipelineStageFlags2 then)
            {
                VkMemoryBarrier2 b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
                b.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                b.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
                b.dstStageMask = then;
                b.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
                VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                dependency.memoryBarrierCount = 1;
                dependency.pMemoryBarriers = &b;
                vkCmdPipelineBarrier2(m_commands, &dependency);
            }

            // Meshes' triangles, each in a structure of its own: all at once, each with room of its own to build in.
            bool buildMeshes(const std::vector<u32>& which)
            {
                if (which.empty())
                {
                    return true;
                }
                const size_t n = which.size();
                std::vector<VkAccelerationStructureGeometryKHR> geometries(n);
                std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(n);
                std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(n);
                std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangeOf(n);
                std::vector<VkDeviceSize> scratchAt(n);
                VkDeviceSize scratchBytes = 0;
                for (size_t k = 0; k < n; k++)
                {
                    Blas& b = m_blas[which[k]];
                    const MeshSlot& m = *m_meshes.get(b.mesh);
                    VkAccelerationStructureGeometryKHR& g = geometries[k];
                    g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
                    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
                    VkAccelerationStructureGeometryTrianglesDataKHR& t = g.geometry.triangles;
                    t = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR };
                    t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
                    t.vertexData.deviceAddress = addressOf(m.vertices.buffer);
                    t.vertexStride = sizeof(MeshVertex);
                    t.maxVertex = m.vertexCount - 1;
                    t.indexType = VK_INDEX_TYPE_UINT16;
                    t.indexData.deviceAddress = addressOf(m.indices.buffer) + static_cast<VkDeviceAddress>(b.first) * sizeof(u16);
                    VkAccelerationStructureBuildGeometryInfoKHR& info = infos[k];
                    info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
                    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                    info.flags = m.dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
                    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
                    info.geometryCount = 1;
                    info.pGeometries = &g;
                    const u32 triangles = b.count / 3;
                    VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
                    vkGetAccelerationStructureBuildSizesKHR(m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &triangles, &sizes);
                    if (b.structure == VK_NULL_HANDLE || b.storage.size < sizes.accelerationStructureSize)
                    {
                        if (b.structure)
                        {
                            throwAway(b.structure, b.storage);
                        }
                        if (!makeStructure(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize, b.structure, b.storage))
                        {
                            return false;
                        }
                        VkAccelerationStructureDeviceAddressInfoKHR address = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
                        address.accelerationStructure = b.structure;
                        b.address = vkGetAccelerationStructureDeviceAddressKHR(m_device, &address);
                    }
                    info.dstAccelerationStructure = b.structure;
                    scratchAt[k] = scratchBytes;
                    scratchBytes += (sizes.buildScratchSize + m_scratchAlign - 1) / m_scratchAlign * m_scratchAlign;
                    ranges[k] = { triangles, 0, 0, 0 };
                    rangeOf[k] = &ranges[k];
                }
                if (!scratch(scratchBytes + m_scratchAlign))
                {
                    return false;
                }
                const VkDeviceAddress base = (addressOf(m_scratch.buffer) + m_scratchAlign - 1) / m_scratchAlign * m_scratchAlign;
                for (size_t k = 0; k < n; k++)
                {
                    infos[k].pGeometries = &geometries[k];
                    infos[k].scratchData.deviceAddress = base + scratchAt[k];
                }
                vkCmdBuildAccelerationStructuresKHR(m_commands, static_cast<u32>(n), infos.data(), rangeOf.data());
                structureBarrier(VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR);
                for (u32 w : which)
                {
                    m_blas[w].built = true;
                }
                return true;
            }

            // This frame's scene: so many things placed, from the frame's instances.
            bool buildScene(Frame& f, u32 placed)
            {
                return buildTop(f.instances, placed, f.scene, f.sceneStorage, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
            }

            bool buildTop(const Block& instances, u32 placed, VkAccelerationStructureKHR& structure, Block& storage, VkPipelineStageFlags2 then)
            {
                VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
                g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
                g.geometry.instances = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR };
                g.geometry.instances.data.deviceAddress = addressOf(instances.buffer);
                VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
                info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
                info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
                info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
                info.geometryCount = 1;
                info.pGeometries = &g;
                // Room for as many as there can be, so that it is made once.
                const u32 most = kRayThings;
                VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
                vkGetAccelerationStructureBuildSizesKHR(m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &most, &sizes);
                if (structure == VK_NULL_HANDLE && !makeStructure(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, sizes.accelerationStructureSize, structure, storage))
                {
                    return false;
                }
                if (!scratch(sizes.buildScratchSize + m_scratchAlign))
                {
                    return false;
                }
                info.dstAccelerationStructure = structure;
                info.scratchData.deviceAddress = (addressOf(m_scratch.buffer) + m_scratchAlign - 1) / m_scratchAlign * m_scratchAlign;
                const VkAccelerationStructureBuildRangeInfoKHR range = { placed, 0, 0, 0 };
                const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
                vkCmdBuildAccelerationStructuresKHR(m_commands, 1, &info, &ranges);
                structureBarrier(then);
                return true;
            }

            // A scene with nothing in it, for views drawn without one; and each frame's records, empty.
            bool createRays()
            {
                if (!makeBlock(m_emptyInstances, sizeof(VkAccelerationStructureInstanceKHR), 0))
                {
                    return false;
                }
                for (Frame& f : m_frames)
                {
                    if (!makeBlock(f.records, static_cast<VkDeviceSize>(kRayThings) * sizeof(RayRecord), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
                        !makeBlock(f.instances, static_cast<VkDeviceSize>(kRayThings) * sizeof(VkAccelerationStructureInstanceKHR), 0))
                    {
                        return false;
                    }
                }
                VkCommandBuffer once = beginOnce();
                if (once == VK_NULL_HANDLE)
                {
                    return false;
                }
                VkCommandBuffer drawing = m_commands;
                m_commands = once;
                const bool fine = buildTop(m_emptyInstances, 0, m_emptyScene, m_emptyStorage, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
                m_commands = drawing;
                return endOnce(once) && fine;
            }

            // --- Effects' passes ---

            // Two shaders, OpenGL's GLSL made Vulkan's, compiled together.
            bool build(const char* const* vertex, u32 vertexCount, const char* const* fragment, u32 fragmentCount, VkShaderModule (&modules)[2], char* error, size_t errorSize, bool rays = false)
            {
                const std::string vs = vulkanShader(vertex, vertexCount), fs = vulkanShader(fragment, fragmentCount, rays);
                std::vector<u32> v, f;
                if (!compile(vs.c_str(), fs.c_str(), v, f, error, errorSize, m_old))
                {
                    return false;
                }
                modules[0] = module(v);
                modules[1] = module(f);
                if (!modules[0] || !modules[1])
                {
                    freeModules(modules);
                    snprintf(error, errorSize, "no shader module");
                    return false;
                }
                return true;
            }

            void freeModules(VkShaderModule (&modules)[2])
            {
                for (VkShaderModule& m : modules)
                {
                    vkDestroyShaderModule(m_device, m, nullptr);
                    m = VK_NULL_HANDLE;
                }
            }

            static VkPipelineColorBlendAttachmentState blendOf(Blend blend)
            {
                const BlendSpec b = blendSpec(blend);
                VkPipelineColorBlendAttachmentState a = {};
                a.blendEnable = blend != Blend::None;
                a.srcColorBlendFactor = factor(b.src);
                a.dstColorBlendFactor = factor(b.dst);
                a.colorBlendOp = operation(b.op);
                a.srcAlphaBlendFactor = factor(b.srcAlpha);
                a.dstAlphaBlendFactor = factor(b.dstAlpha);
                a.alphaBlendOp = operation(b.opAlpha);
                a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                return a;
            }

            // A pass's blending: over it, added, or mixed by its alpha.
            static constexpr u32 kReplace = 0, kAdd = 1, kMix = 2;
            static VkPipelineColorBlendAttachmentState passBlend(u32 how)
            {
                VkPipelineColorBlendAttachmentState a = {};
                a.blendEnable = how != kReplace;
                a.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                a.dstColorBlendFactor = how == kMix ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
                a.colorBlendOp = VK_BLEND_OP_ADD;
                a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                a.alphaBlendOp = VK_BLEND_OP_ADD;
                a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                return a;
            }

            // What a pipeline is made of, beyond what every one has: its shaders, what it reads of each vertex, the
            // colours it writes, and whether it has the screen's depth and stencil (then all of that is set as it is drawn).
            struct PipelineShape
            {
                VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
                const VkVertexInputBindingDescription* bindings = nullptr;
                u32 bindingCount = 0;
                const VkVertexInputAttributeDescription* attributes = nullptr;
                u32 attributeCount = 0;
                VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                bool lines = false;
                VkPipelineColorBlendAttachmentState blends[2] = {};
                VkFormat formats[2] = { VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM };
                u32 colors = 1;
                bool depth = false;
            };

            VkPipeline makePipeline(const PipelineShape& shape)
            {
                VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
                stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                stages[0].module = shape.vs;
                stages[0].pName = "main";
                stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[1].module = shape.fs;
                stages[1].pName = "main";
                VkPipelineVertexInputStateCreateInfo input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
                input.vertexBindingDescriptionCount = shape.bindingCount;
                input.pVertexBindingDescriptions = shape.bindings;
                input.vertexAttributeDescriptionCount = shape.attributeCount;
                input.pVertexAttributeDescriptions = shape.attributes;
                VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
                assembly.topology = shape.topology;
                VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
                viewport.viewportCount = 1;
                viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
                raster.polygonMode = shape.lines && m_lines ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
                raster.lineWidth = 1;
                VkPipelineMultisampleStateCreateInfo samples = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
                samples.rasterizationSamples = static_cast<VkSampleCountFlagBits>(m_samples);
                VkPipelineDepthStencilStateCreateInfo depth = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
                VkPipelineColorBlendStateCreateInfo blending = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
                blending.attachmentCount = shape.colors;
                blending.pAttachments = shape.blends;
                const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                                   VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                                   VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
                                                   VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE };
                VkPipelineDynamicStateCreateInfo dynamics = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
                dynamics.dynamicStateCount = shape.depth ? static_cast<u32>(sizeof(dynamic) / sizeof(dynamic[0])) : 2;
                dynamics.pDynamicStates = dynamic;
                VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
                rendering.colorAttachmentCount = shape.colors;
                rendering.pColorAttachmentFormats = shape.formats;
                rendering.depthAttachmentFormat = shape.depth ? m_depthFormat : VK_FORMAT_UNDEFINED;
                rendering.stencilAttachmentFormat = shape.depth ? m_depthFormat : VK_FORMAT_UNDEFINED;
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
                VkPipeline p = VK_NULL_HANDLE;
                forRenderPass(info);
                if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &p) != VK_SUCCESS)
                {
                    NX_ERROR("vulkan: an effect's pipeline wouldn't be made");
                    return VK_NULL_HANDLE;
                }
                return p;
            }

            // Pipelines made as they are first wanted: by fragment shader, the colour's format, and a variant of each.
            struct Cached
            {
                VkShaderModule fs;
                VkFormat format;
                u32 variant;
                VkPipeline pipeline;
            };
            static constexpr u32 kDrawingVariant = 1u << 16, kSurfaceVariant = 2u << 16, kSwarmStep = 3u << 16, kSwarmFresh = 4u << 16, kSwarmDraw = 5u << 16, kSmoothSeed = 6u << 16;

            template <typename Make>
            VkPipeline cached(VkShaderModule fs, VkFormat format, u32 variant, Make make)
            {
                if (fs == VK_NULL_HANDLE)
                {
                    return VK_NULL_HANDLE;
                }
                variant |= m_samples << 24;
                for (const Cached& c : m_cache)
                {
                    if (c.fs == fs && c.format == format && c.variant == variant)
                    {
                        return c.pipeline;
                    }
                }
                const VkPipeline p = makePipeline(make());
                if (p)
                {
                    m_cache.push_back({ fs, format, variant, p });
                }
                return p;
            }

            VkPipeline drawingPipeline(const EffectSlot& effect, Blend blend, bool lines)
            {
                return cached(effect.modules[1], m_colorFormat, kDrawingVariant + static_cast<u32>(blend) * 2 + (lines ? 1 : 0), [&]()
                {
                    static const VkVertexInputBindingDescription binding = { 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
                    static const VkVertexInputAttributeDescription attributes[3] = {
                        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                        { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12 },
                        { 2, 0, VK_FORMAT_R32G32_SFLOAT, 16 },
                    };
                    PipelineShape shape;
                    shape.vs = effect.modules[0];
                    shape.fs = effect.modules[1];
                    shape.bindings = &binding;
                    shape.bindingCount = 1;
                    shape.attributes = attributes;
                    shape.attributeCount = 3;
                    shape.topology = lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                    shape.blends[0] = blendOf(blend);
                    shape.formats[0] = m_colorFormat;
                    shape.depth = true;
                    return shape;
                });
            }

            VkPipeline surfacePipeline(const EffectSlot& effect, Blend blend, bool lines)
            {
                return cached(effect.modules[1], m_colorFormat, kSurfaceVariant + static_cast<u32>(blend) * 2 + (lines ? 1 : 0), [&]()
                {
                    static const VkVertexInputBindingDescription binding = { 0, sizeof(MeshVertex), VK_VERTEX_INPUT_RATE_VERTEX };
                    static const VkVertexInputAttributeDescription attributes[4] = {
                        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 },
                        { 2, 0, VK_FORMAT_R8G8B8A8_UNORM, 24 },
                        { 3, 0, VK_FORMAT_R32G32_SFLOAT, 28 },
                    };
                    PipelineShape shape;
                    shape.vs = effect.modules[0];
                    shape.fs = effect.modules[1];
                    shape.bindings = &binding;
                    shape.bindingCount = 1;
                    shape.attributes = attributes;
                    shape.attributeCount = 4;
                    shape.lines = lines;
                    shape.blends[0] = blendOf(blend);
                    shape.formats[0] = m_colorFormat;
                    shape.depth = true;
                    return shape;
                });
            }

            // OpenGL's passes over the screen, compiled when first wanted.
            enum class Pass : u8 { Blur, Tonemap, Grade, Copy, Occlusion, Occlude, Reflect, Focus, Meter, Expose, Scatter, Present, Count };
            static constexpr u32 kPasses = static_cast<u32>(Pass::Count);

            bool passModules(Pass which)
            {
                using namespace shaders;
                const u32 p = static_cast<u32>(which);
                if (m_passModules[p][1])
                {
                    return true;
                }
                if (m_passTried[p])
                {
                    return false;
                }
                m_passTried[p] = true;
                static const char* const kEntries[] = { "occlusionPs", "occludePs", "reflectPs", "focusPs", "meterPs", "exposePs", "scatterPs" };
                const char* vertex[2] = { kMeshCommon, kScreenVertex };
                const char* fragment[4] = { "#version 330 core\n", "", "", "" };
                std::string main;
                switch (which)
                {
                case Pass::Blur: fragment[1] = kBlurFragment; break;
                case Pass::Tonemap: fragment[1] = kTonemapFragment; break;
                case Pass::Grade: fragment[1] = kGradeFragment; break;
                case Pass::Copy: fragment[1] = kCopyFragment; break;
                case Pass::Present: fragment[1] = kPresentFragment; break;
                default:
                    main = std::string("\nvoid main() { result = ") + kEntries[p - static_cast<u32>(Pass::Occlusion)] + "(at); }\n";
                    fragment[1] = kEffectGlslWords;
                    fragment[2] = kSpaceGlsl;
                    fragment[3] = main.c_str();
                    break;
                }
                char error[4096] = "";
                if (!build(vertex, 2, fragment, 4, m_passModules[p], error, sizeof(error)))
                {
                    NX_ERROR("vulkan: pass %u wouldn't compile: %.1500s", p, error);
                    return false;
                }
                return true;
            }

            // A picture over a target, or (to none) over what is being drawn into: OpenGL's pass. Only the view's area,
            // if it has one; only part of that is changed, if there is a clip.
            void pass(const VkShaderModule (&modules)[2], const Images& images, u32 values, const Work* to, const Scissor& area, u32 how, const Scissor& clip = {})
            {
                const VkFormat format = to ? to->format : m_colorFormat;
                const u32 width = to ? to->width : m_width, height = to ? to->height : m_height;
                VkPipeline chosen = cached(modules[1], format, how, [&]()
                {
                    PipelineShape shape;
                    shape.vs = modules[0];
                    shape.fs = modules[1];
                    shape.blends[0] = passBlend(how);
                    shape.formats[0] = format;
                    return shape;
                });
                VkDescriptorSet set = chosen && values != kNoBlock ? setOf(images) : VK_NULL_HANDLE;
                if (set == VK_NULL_HANDLE)
                {
                    return;
                }
                endScreen();
                if (to && !to->drawnOnly)
                {
                    barrier(to->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                }
                VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                color.imageView = to ? to->view : m_colorView;
                color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                VkRenderingInfo rendering = { VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, { width, height } };
                rendering.layerCount = 1;
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachments = &color;
                beginRendering(rendering, &format, VK_FORMAT_UNDEFINED, m_samples);
                const Scissor a = area.enabled ? area : Scissor{ true, 0, 0, static_cast<i32>(width), static_cast<i32>(height) };
                const VkViewport viewport = { static_cast<float>(a.x), static_cast<float>(a.y + a.height), static_cast<float>(a.width), -static_cast<float>(a.height), 0, 1 };
                vkCmdSetViewport(m_commands, 0, 1, &viewport);
                i32 left = 0, top = 0, right = static_cast<i32>(width), bottom = static_cast<i32>(height);
                if (clip.enabled)
                {
                    left = clip.x > 0 ? clip.x : 0;
                    top = clip.y > 0 ? clip.y : 0;
                    right = clip.x + clip.width < right ? clip.x + clip.width : right;
                    bottom = clip.y + clip.height < bottom ? clip.y + clip.height : bottom;
                }
                const VkRect2D rect = { { left, top }, { static_cast<u32>(right > left ? right - left : 0), static_cast<u32>(bottom > top ? bottom - top : 0) } };
                vkCmdSetScissor(m_commands, 0, 1, &rect);
                vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, chosen);
                const u32 offsets[kBlocks] = { 0, 0, 0, values };
                vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spaceLayout, 0, 1, &set, kBlocks, offsets);
                vkCmdDraw(m_commands, 3, 1, 0, 0);
                endRendering();
                if (to && !to->drawnOnly)
                {
                    barrier(to->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
                m_bound = VK_NULL_HANDLE;
                m_current.draws++;
            }

            Images imagesOf(const Work& w)
            {
                Images images = defaults();
                images[4] = { sampler(Filter::Linear, Wrap::Clamp, 0, false), w.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                return images;
            }

            // How far away each pixel is, as effects see it; white (as far as can be) before a view is drawn.
            VkDescriptorImageInfo depthImage()
            {
                const VkSampler nearest = sampler(Filter::Nearest, Wrap::Clamp, 0, false);
                if (m_viewDrawn && m_depthCopy.view)
                {
                    return { nearest, m_depthCopy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                }
                return { nearest, m_textures.get(m_white)->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            }

            // For spaceLook's passes: the copy, how far away, and a picture of their own.
            Images spaceImages(const Work* extra)
            {
                Images images = imagesOf(m_copy);
                images[14] = depthImage();
                if (extra)
                {
                    images[15] = { sampler(Filter::Nearest, Wrap::Clamp, 0, false), extra->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                }
                return images;
            }

            // Effects' block: see EffectUniforms. Its offset in this frame's ring.
            u32 setValues(const float* values, float time, const Scissor& area)
            {
                shaders::EffectUniforms u;
                fillEffect(u, values, time, area, m_width, m_height, m_scene, m_viewDrawn);
                return uniforms(&u, sizeof(u));
            }

            // Whether what has been drawn can be read back now: see canReadBack.
            bool readable() const { return canReadBack(m_inFrame, static_cast<bool>(m_drawing), m_smoothing != nullptr, m_shadowing); }

            // Bloom: what is bright in from, smaller and smaller, then larger again and added up, and added onto to
            // (none: what is being drawn into), only within clip.
            void spill(const Work& from, const Work* to, float threshold, float spread, float strength, const Scissor& clip)
            {
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height, float amount)
                {
                    const float values[kEffectValues] = { what, threshold, amount, 0, spread / static_cast<float>(width), spread / static_cast<float>(height) };
                    return setValues(values, 0, all);
                };
                const VkShaderModule (&blurs)[2] = m_passModules[static_cast<u32>(Pass::Blur)];
                for (u32 i = 0; i < kBlurs; i++)
                {
                    const Work& source = i == 0 ? from : m_blurs[i - 1];
                    pass(blurs, imagesOf(source), step(i == 0 ? 0.0f : 1.0f, source.width, source.height, 1), &m_blurs[i], all, kReplace);
                }
                for (u32 i = kBlurs - 1; i > 0; i--)
                {
                    pass(blurs, imagesOf(m_blurs[i]), step(2, m_blurs[i].width, m_blurs[i].height, 0.8f), &m_blurs[i - 1], all, kAdd);
                }
                pass(blurs, imagesOf(m_blurs[0]), step(2, m_blurs[0].width, m_blurs[0].height, strength * 0.5f), to, all, kAdd, clip);
            }

            void blit(VkImage from, VkImage to, u32 width, u32 height)
            {
                VkImageBlit whole = {};
                whole.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                whole.srcOffsets[1] = { static_cast<i32>(width), static_cast<i32>(height), 1 };
                whole.dstSubresource = whole.srcSubresource;
                whole.dstOffsets[1] = whole.srcOffsets[1];
                vkCmdBlitImage(m_commands, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole, VK_FILTER_NEAREST);
            }

            // What has been drawn so far, into the copy that effects read: what is drawn into can't be read too.
            void copyPicture()
            {
                endScreen();
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(m_copy.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                blit(m_colorImage, m_copy.image, m_width, m_height);
                barrier(m_copy.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                barrier(m_colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }

            // How far away each pixel is, copied where effects can read it.
            void seeDepth()
            {
                if (!m_viewDrawn || !depthCopy())
                {
                    return;
                }
                endScreen();
                const VkImageAspectFlags both = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
                barrier(m_depthImage, both, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                barrier(m_depthCopy.image, both, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageCopy copy = {};
                copy.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
                copy.dstSubresource = copy.srcSubresource;
                copy.extent = { m_width, m_height, 1 };
                vkCmdCopyImage(m_commands, m_depthImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_depthCopy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                barrier(m_depthCopy.image, both, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                barrier(m_depthImage, both, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            }

            bool depthCopy()
            {
                if (m_depthCopy.image)
                {
                    return true;
                }
                if (m_depthCopyTried)
                {
                    return false;
                }
                m_depthCopyTried = true;
                Work& w = m_depthCopy;
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = m_depthFormat;
                info.extent = { m_width, m_height, 1 };
                info.mipLevels = 1;
                info.arrayLayers = 1;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if (vkCreateImage(m_device, &info, nullptr, &w.image) != VK_SUCCESS || !bindImage(w.image, w.memory))
                {
                    freeWork(w);
                    return false;
                }
                w.view = view(w.image, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT, 1);   // depth alone is read
                w.format = m_depthFormat;
                w.width = m_width;
                w.height = m_height;
                VkCommandBuffer once = w.view ? beginOnce() : VK_NULL_HANDLE;
                if (once == VK_NULL_HANDLE)
                {
                    freeWork(w);
                    return false;
                }
                VkCommandBuffer drawing = m_commands;
                m_commands = once;
                barrier(w.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_commands = drawing;
                return endOnce(once);
            }

            // A picture for passes, see-through black, ready to be read.
            bool makeWork(Work& w, VkFormat format, u32 width, u32 height)
            {
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = format;
                info.extent = { width, height, 1 };
                info.mipLevels = 1;
                info.arrayLayers = 1;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if (vkCreateImage(m_device, &info, nullptr, &w.image) != VK_SUCCESS || !bindImage(w.image, w.memory))
                {
                    freeWork(w);
                    return false;
                }
                w.view = view(w.image, format, VK_IMAGE_ASPECT_COLOR_BIT, 1);
                w.format = format;
                w.width = width;
                w.height = height;
                VkCommandBuffer once = w.view ? beginOnce() : VK_NULL_HANDLE;
                if (once == VK_NULL_HANDLE)
                {
                    freeWork(w);
                    return false;
                }
                VkCommandBuffer drawing = m_commands;
                m_commands = once;
                barrier(w.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                const VkClearColorValue none = { { 0, 0, 0, 0 } };
                const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vkCmdClearColorImage(once, w.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &range);
                barrier(w.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                m_commands = drawing;
                if (!endOnce(once))
                {
                    freeWork(w);
                    return false;
                }
                return true;
            }

            void freeWork(Work& w)
            {
                vkDestroyImageView(m_device, w.view, nullptr);
                vkDestroyImage(m_device, w.image, nullptr);
                vkFreeMemory(m_device, w.memory, nullptr);
                w = Work();
            }

            bool makeSmooth(Smooth& m, u32 samples)
            {
                VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = m_colorFormat;
                info.extent = { m_width, m_height, 1 };
                info.mipLevels = 1;
                info.arrayLayers = 1;
                info.samples = static_cast<VkSampleCountFlagBits>(samples);
                info.tiling = VK_IMAGE_TILING_OPTIMAL;
                info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                VkImageCreateInfo depth = info;
                depth.format = m_depthFormat;
                depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
                const bool fine = vkCreateImage(m_device, &info, nullptr, &m.color.image) == VK_SUCCESS && bindImage(m.color.image, m.color.memory) &&
                                  vkCreateImage(m_device, &depth, nullptr, &m.depth.image) == VK_SUCCESS && bindImage(m.depth.image, m.depth.memory) &&
                                  (m.color.view = view(m.color.image, m_colorFormat, VK_IMAGE_ASPECT_COLOR_BIT, 1)) != VK_NULL_HANDLE &&
                                  (m.depth.view = view(m.depth.image, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1)) != VK_NULL_HANDLE;
                if (!fine)
                {
                    freeWork(m.color);
                    freeWork(m.depth);
                    return false;
                }
                m.color.format = m_colorFormat;
                m.color.width = m.depth.width = m_width;
                m.color.height = m.depth.height = m_height;
                m.samples = samples;
                return true;
            }

            void throwAway(Work& w)
            {
                Garbage g;
                g.image = w.image;
                g.view = w.view;
                g.memory = w.memory;
                retire(g);
                w = Work();
            }

            // Room for what effects read from, made when the first is used, the screen's size.
            bool copyTargets()
            {
                if (m_copyTried)
                {
                    return m_copyFine;
                }
                m_copyTried = true;
                m_copyFine = passModules(Pass::Blur) && makeWork(m_copy, m_screenFormat, m_width, m_height);
                u32 width = m_width, height = m_height;
                for (Work& b : m_blurs)
                {
                    width = width > 2 ? width / 2 : 1;
                    height = height > 2 ? height / 2 : 1;
                    m_copyFine = m_copyFine && makeWork(b, VK_FORMAT_B10G11R11_UFLOAT_PACK32, width, height);
                }
                return m_copyFine;
            }

            // spaceLook's: its passes, a picture as big as the screen for occlusion, one pixel for how bright it is,
            // and how far away each pixel is.
            bool workTargets()
            {
                if (m_workTried)
                {
                    return m_workFine;
                }
                m_workTried = true;
                m_workFine = true;
                for (u32 p = static_cast<u32>(Pass::Occlusion); p <= static_cast<u32>(Pass::Scatter) && m_workFine; p++)
                {
                    m_workFine = passModules(static_cast<Pass>(p));
                }
                m_workFine = m_workFine && makeWork(m_work, kScreenFormat, m_width, m_height) && makeWork(m_meter, kBrightFormat, 1, 1) && depthCopy();
                return m_workFine;
            }

            // What is the screen's size goes with it: made again at the new size when next wanted.
            void freeWorks()
            {
                freeWork(m_copy);
                for (Work& b : m_blurs)
                {
                    freeWork(b);
                }
                freeWork(m_work);
                freeWork(m_meter);
                freeWork(m_hdr);
                freeWork(m_depthCopy);
                for (Smooth& m : m_smooths)
                {
                    freeWork(m.color);
                    freeWork(m.depth);
                    m.samples = 0;
                }
                m_copyTried = m_copyFine = m_workTried = m_workFine = m_metered = m_depthCopyTried = false;
            }

            // --- Particles ---

            SwarmSlot* swarmOf(Swarm handle)
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? &m_swarmSlots[handle.value - 1] : nullptr;
            }

            bool swarmPrograms()
            {
                if (m_swarmTried)
                {
                    return m_swarmModules[2][1] != VK_NULL_HANDLE;
                }
                m_swarmTried = true;
                using namespace shaders;
                // A point is as big as the shader says, in Vulkan: one pixel.
                std::string fresh = kSwarmFreshVertex;
                replaceAll(fresh, "gl_Position = vec4(pixel / more.w * 2.0 - 1.0, 0.0, 1.0);", "gl_Position = vec4(pixel / more.w * 2.0 - 1.0, 0.0, 1.0);\n    gl_PointSize = 1.0;");
                const char* stepVertex[2] = { kSwarmCommon, kScreenVertex };
                const char* stepFragment[2] = { kSwarmCommon, kSwarmStepFragment };
                const char* freshVertex[2] = { kSwarmCommon, fresh.c_str() };
                const char* freshFragment[2] = { kSwarmCommon, kSwarmFreshFragment };
                const char* drawVertex[2] = { kSwarmCommon, kSwarmVertex };
                const char* drawFragment[2] = { kSwarmCommon, kSwarmFragment };
                const char* const* parts[3][2] = { { stepVertex, stepFragment }, { freshVertex, freshFragment }, { drawVertex, drawFragment } };
                for (u32 i = 0; i < 3; i++)
                {
                    char error[2048] = "";
                    if (!build(parts[i][0], 2, parts[i][1], 2, m_swarmModules[i], error, sizeof(error)))
                    {
                        NX_ERROR("vulkan: particles: %.1500s", error);
                        for (VkShaderModule (&m)[2] : m_swarmModules)
                        {
                            freeModules(m);
                        }
                        return false;
                    }
                }
                return true;
            }

            u32 swarmValues(const SwarmSlot& s, const SwarmLook& look, float seconds, float time)
            {
                const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                SwarmUniforms u;
                fillSwarm(u, m_swarmViewProjection, m_swarmRight, m_swarmUp, look, picture != nullptr, seconds, time, s.side, s.next);
                return uniforms(&u, sizeof(u));
            }

            static constexpr u32 kFlatPipelines = static_cast<u32>(Blend::Count) * 8 * 8;
            static constexpr u32 kSamplers = 2 * 4 * 17 * 2;

#if defined(_WIN32)
            HWND m_window = nullptr;
#elif defined(__ANDROID__)
            AndroidWindow* m_window = nullptr;
            u32 m_generation = 0;
#elif defined(__linux__)
            X11Window* m_window = nullptr;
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
            std::vector<VkImageView> m_swapViews;   // on an HDR screen, drawn into
            bool m_colorSpaces = false;             // VK_EXT_swapchain_colorspace
            bool m_hdr10 = false, m_hdr10Wanted = false;   // the screen sent as HDR10: as it is, and from the next swapchain
            float m_paperWhite = 200, m_peak = 1000, m_most = 1;
            VkFormat m_screenFormat = kScreenFormat;
            std::vector<VkImage> m_swapImages;
            std::vector<VkSemaphore> m_drawn;   // a picture drawn, to be shown: one each
            // What is drawn into, the screen's size: copied to the swapchain's at the end of each frame, read back by
            // capture, and (later) read by effects.
            VkImage m_screenImage = VK_NULL_HANDLE;
            VkDeviceMemory m_screenMemory = VK_NULL_HANDLE;
            VkImageView m_screenView = VK_NULL_HANDLE;
            static constexpr VkFormat kScreenFormat = VK_FORMAT_R8G8B8A8_UNORM;
            static constexpr VkFormat kBrightFormat = VK_FORMAT_R16G16B16A16_SFLOAT;   // light brighter than white
            VkFormat m_depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
            bool m_bc = false;          // the GPU reads BC1 and BC3 pictures as they are
            VkImage m_depthImage = VK_NULL_HANDLE;
            VkDeviceMemory m_depthMemory = VK_NULL_HANDLE;
            VkImageView m_depthView = VK_NULL_HANDLE;
            // What is being drawn into: the screen's, or a picture's (m_drawing) at that one's size.
            VkImage m_colorImage = VK_NULL_HANDLE;
            VkImageView m_colorView = VK_NULL_HANDLE;
            VkImageView m_drawDepthView = VK_NULL_HANDLE;
            VkFormat m_colorFormat = kScreenFormat;
            bool m_rendering = false;   // between vkCmdBeginRendering and its end
            bool m_turned = false;      // shown turned by Android, its surface being the other way round
            bool m_old = false;         // before 1.3: render passes, and SPIR-V 1.3
            std::vector<RenderPass> m_renderPasses;
            Texture m_drawing;
            u32 m_screenWidth = 0, m_screenHeight = 0;
            u32 m_width = 0, m_height = 0;
            bool m_stale = false;   // the swapchain no longer fits
            bool m_wait = true;
            bool m_lost = false;    // lost, or a frame's submit failed: said once, and no frame is begun again

            Frame m_frames[kFrames];
            u32 m_frame = 0;
            RetireQueue<Garbage, kFrames> m_garbage;
            u64 m_frameCount = 0;   // frames ended, all told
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
            static constexpr VkDeviceSize kBlockBytes = 2048;                  // room for most blocks; a view's takes more
            static constexpr u32 kNoBlock = 0xFFFFFFFFu;                       // no room left in the frame's ring
            static constexpr VkDeviceSize kCopyBytes = 4u * 1024 * 1024;       // a frame's copies
            static constexpr u32 kShadowSlices = 6;   // the sun far, the sun near, a spotlight, a light all round in two, more lights' tiles
            static constexpr u32 kSpacePipelines = static_cast<u32>(Program::Count) * static_cast<u32>(Blend::Count) * 4 * 8;
            VkShaderModule m_spaceModules[kPrograms * 2] = {};
            VkDescriptorSetLayout m_spaceSetLayout = VK_NULL_HANDLE;
            VkPipelineLayout m_spaceLayout = VK_NULL_HANDLE;
            VkPipeline m_spacePipelines[kSpacePipelines] = {};
            VkPipeline m_tessPipelines[kSpacePipelines] = {};   // the mesh's, cut into more as it is drawn (only Mesh's are made)
            VkShaderModule m_tessModules[4] = {};               // vertex, control, evaluation, fragment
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
            Texture m_clusterMap;   // each part of the view's lights, where there are many
            Scissor m_area;
            bool m_space = false;       // the viewport is space's, not the whole screen's
            bool m_shadowing = false;
            u32 m_shadowSlice = 0;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            bool m_lines = false, m_clamp = false;
            bool m_tess = false;   // cuts triangles into more as it draws them (tessellationShader), with its shaders made
            Stats m_current, m_last;
            size_t m_bufferBytes = 0, m_textureBytes = 0;

            // Effects.
            HandlePool<EffectSlot, EffectTag> m_effects;
            std::vector<Cached> m_cache;
            VkShaderModule m_passModules[kPasses][2] = {};
            bool m_passTried[kPasses] = {};
            Work m_copy, m_blurs[kBlurs], m_work, m_meter, m_hdr, m_depthCopy;
            bool m_copyTried = false, m_copyFine = false, m_workTried = false, m_workFine = false, m_metered = false, m_depthCopyTried = false;
            bool m_hdrOn = false;
            Smooth m_smooths[2];          // the screen's, a picture's
            Smooth* m_smoothing = nullptr;
            u32 m_samples = 1;            // of what is being drawn into
            VkImage m_smoothWasImage = VK_NULL_HANDLE;
            VkImageView m_smoothWasView = VK_NULL_HANDLE, m_smoothWasDepth = VK_NULL_HANDLE;
            bool m_viewDrawn = false;   // a view in space was drawn on the screen this frame
            float m_scene[12] = {};
            float m_viewTime = 0;

            // Particles.
            SwarmSlot m_swarmSlots[kSwarms];
            VkShaderModule m_swarmModules[3][2] = {};   // step, the newly born, drawn
            bool m_swarmTried = false;
            Mat4 m_swarmViewProjection;
            Vec3 m_swarmRight, m_swarmUp;

            // Rays.
            bool m_rays = false;
            VkDeviceSize m_scratchAlign = 256;
            std::vector<Blas> m_blas;
            Block m_scratch;
            VkAccelerationStructureKHR m_emptyScene = VK_NULL_HANDLE;
            Block m_emptyStorage, m_emptyInstances;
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
