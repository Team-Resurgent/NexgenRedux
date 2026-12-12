// Direct3D 12, for Windows and UWP (and so the Xbox in Developer Mode, at feature level 11_0): a port of the Direct3D 11 device. Its shaders are
// the same HLSL, compiled for shader model 5.0 (d3d12_shaders.h, by tools/build_shaders.py), and games' effects are
// compiled as Direct3D 11's are. Direct3D 11's way of binding is kept underneath: what is bound to each register, the
// states and the targets are remembered, and made into descriptor tables, barriers and pipeline objects as each draw is
// made, so that the port reads as Direct3D 11 does and draws the same picture.
//
// One root signature for every shader: constant buffers b0 to b4 as root views, pictures t0 to t9 and samplers s0 to
// s6 as two tables; and for rays, the scene (t10) and what each thing in it is (t11) as root views, and meshes' buffers
// as a table in space 1. Frames are drawn to our own picture, then copied to the swapchain's, as Direct3D 11's are.
//
// Rays, where the GPU has DXR 1.1 and shader model 6.5: as Vulkan's, each mesh's triangles in an acceleration structure
// of their own, the scene's built each frame (traceScene), read by mesh.hlsl's NX_RAYS code compiled by dxc.

#include "gpu/gpu.h"
#include "gpu/d3d12/d3d12_shaders.h"
#include "gpu/d3d11/shaders/mesh_source.h"
#include "gpu/common.h"
#include "gpu/effect_source.h"
#include "gpu/mesh_uniforms.h"
#include "gpu/windows_display.h"
#include "base/log.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

#if defined(NX_UWP)
#include "gpu/d3d11/uwp_window.h"
#endif

namespace nx::gpu
{
    namespace
    {
#if defined(NX_UWP)
        using NativeWindow = const UwpWindow*;
#else
        using NativeWindow = HWND;
#endif

        constexpr u32 kFrames = 2;
        constexpr u32 kSrvs = 10, kSamplers = 7, kCbs = 5;
        constexpr u32 kHeights = kCbs + 2, kClusters = kCbs + 3, kRays = kCbs + 4;   // root parameters after the tables of pictures and samplers
        constexpr u32 kNone = 0xFFFFFFFFu;
        constexpr size_t kUploadBytes = 32u * 1024 * 1024;   // a frame's constants, copies and new particles
        constexpr u32 kRingDescriptors = 200000;             // pictures bound in a frame, ten a draw
        constexpr u32 kSwarms = 16;
        constexpr u32 kFreshMost = 65536;
        constexpr u32 kShadowLayers = 6;   // the sun far, the sun near, a spotlight, a light all round in two, more lights' tiles
        constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr D3D12_RESOURCE_STATES kDepthRead = kRead | D3D12_RESOURCE_STATE_DEPTH_READ;

        template <typename T>
        void release(T*& object)
        {
            if (object)
            {
                object->Release();
                object = nullptr;
            }
        }

        // A resource and the state it is in now: barriers are made as it is wanted otherwise.
        struct Image
        {
            ID3D12Resource* resource = nullptr;
            D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        };

        struct BufferSlot
        {
            ID3D12Resource* buffer = nullptr;
            u32 count = 0;
        };

        // What Direct3D 11's states were: kept as numbers, and made into pipeline objects when drawn.
        enum Depth : u8 { DepthNone, DepthTest, DepthWrite, DepthAlways, StencilWrite, StencilInside, StencilOutside };
        enum Raster : u8 { RasterNone, RasterBack, RasterLines, RasterShadow };
        enum Layout : u8 { LayoutNone, LayoutFlat, LayoutMesh, LayoutCopies, LayoutFresh };
        constexpr u8 kNoColor = static_cast<u8>(Blend::Count);

        struct PipelineSlot
        {
            Blend blend = Blend::None;
            u8 depth = DepthNone;
            u8 raster = RasterNone;
            Topology topology = Topology::Triangles;
        };

        struct EffectSlot
        {
            EffectKind kind = EffectKind::Picture;
            ID3DBlob* vertex = nullptr;
            ID3DBlob* pixel = nullptr;
            Texture extras[2];
        };

        // A picture of the GPU's own: drawn into and read.
        struct Target
        {
            Image image;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            u32 srv = kNone, rtv = kNone;
            u32 width = 0, height = 0;
        };

        struct MeshSlot
        {
            ID3D12Resource* vertices = nullptr;   // a dynamic one's, once for each frame in flight
            ID3D12Resource* indices = nullptr;
            u32 vertexCount = 0, indexCount = 0;
            bool dynamic = false;
            u32 current = 0;   // a dynamic one's part last written
            u64 written = 0;   // the frame it was last written in
        };

        struct TextureSlot
        {
            Image image;
            Image depth;   // a picture drawn into: its own depth
            u32 srv = kNone, rtv = kNone, dsv = kNone;
            TextureInfo info;
            DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
            u32 fullWidth = 0, fullHeight = 0, mips = 1;
            bool dynamic = false, volume = false;
            Wrap wrap = Wrap::Usual;
            u8 anisotropy = 0;
        };

        struct Smooth
        {
            Image color, depth;
            u32 rtv = kNone, dsv = kNone;
            u32 width = 0, height = 0, samples = 0;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        };

        struct SwarmSlot
        {
            Target state[2][2];
            u32 side = 0, current = 0, next = 0;
            bool used = false;
        };

        // A heap of descriptors, handed out one at a time.
        struct Heap
        {
            ID3D12DescriptorHeap* heap = nullptr;
            u32 size = 0, step = 0, next = 0;
            std::vector<u32> free;

            bool init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 count, bool shaderVisible)
            {
                D3D12_DESCRIPTOR_HEAP_DESC desc = {};
                desc.Type = type;
                desc.NumDescriptors = count;
                desc.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
                size = count;
                step = device->GetDescriptorHandleIncrementSize(type);
                return SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)));
            }
            u32 take()
            {
                if (!free.empty())
                {
                    const u32 i = free.back();
                    free.pop_back();
                    return i;
                }
                return next < size ? next++ : kNone;
            }
            void give(u32 i)
            {
                if (i != kNone)
                {
                    free.push_back(i);
                }
            }
            D3D12_CPU_DESCRIPTOR_HANDLE cpu(u32 i) const
            {
                D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
                h.ptr += static_cast<SIZE_T>(i) * step;
                return h;
            }
            D3D12_GPU_DESCRIPTOR_HANDLE gpu(u32 i) const
            {
                D3D12_GPU_DESCRIPTOR_HANDLE h = heap->GetGPUDescriptorHandleForHeapStart();
                h.ptr += static_cast<UINT64>(i) * step;
                return h;
            }
        };

        // What a draw is made with, beyond what is bound to registers: a pipeline object each, made as first wanted.
        struct State
        {
            const void* vs;
            const void* ps;
            const void* hs;   // hull and domain, where it is cut into more as it is drawn; else none
            const void* ds;
            u32 vsSize, psSize, hsSize, dsSize;
            u8 layout, blend, depth, raster, topology, targets, samples, pad;
            DXGI_FORMAT formats[2];
            DXGI_FORMAT depthFormat;
            u32 pad2;   // none of it left unset: it is compared and hashed as bytes
        };

        struct Cached
        {
            u64 key;
            State state;
            ID3D12PipelineState* pipeline;
        };

        // A mesh's triangles as rays see them: some of its indices, in an acceleration structure of their own.
        struct Blas
        {
            Mesh mesh;
            u32 first = 0, count = 0;
            ID3D12Resource* structure = nullptr;
            UINT64 size = 0;
            bool built = false;
        };

        // What a ray that hits one thing reads of it: see RayThing in mesh.hlsl.
        struct RayRecord
        {
            float color[4];
            float material[4];
            float emissive[4];
            u32 where[4];
        };
        static_assert(sizeof(RayRecord) == 64);
        constexpr u32 kRayThings = 16384;
        constexpr u32 kRayBuffers = 4096;   // meshes' buffers bound for rays in a frame, two to a mesh

        struct Frame
        {
            ID3D12CommandAllocator* allocator = nullptr;
            UINT64 fence = 0;
            ID3D12Resource* upload = nullptr;
            u8* mapped = nullptr;
            size_t used = 0;
            // The frame's chunks of the stream, kept mapped: chunk 0 made with the device, the others the first time this
            // frame needs them (see streamPlace).
            ID3D12Resource* stream[kStreamChunks] = {};
            Vertex* streamed[kStreamChunks] = {};
            // The scene as rays see it this frame, if it was given: its structure, what each thing is, its meshes' buffers.
            ID3D12Resource* scene = nullptr;
            bool traced = false;
            D3D12_GPU_VIRTUAL_ADDRESS records = 0;
            u32 buffers = 0;   // where in the ring of descriptors
        };

        void complain(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR text, void*)
        {
            // Not wrong: clearing without a clear value named when made, and a clip with nothing in it (as Direct3D 11).
            (void)id;
            const bool fine = strstr(text, "did not pass any clear value") || strstr(text, "scissor rectangle is empty");
            if (severity <= D3D12_MESSAGE_SEVERITY_WARNING && !fine)
            {
                NX_WARN("d3d12: %s", text);
            }
        }

        class D3D12Device final : public Device
        {
        public:
            explicit D3D12Device(NativeWindow window) : m_window(window) {}

            ~D3D12Device() override
            {
                if (m_device == nullptr)
                {
                    release(m_factory);   // made before no device was found
                    return;
                }
                waitIdle();
                for (u32 i = 0; i < kSwarms; i++)
                {
                    Swarm h;
                    h.value = i + 1;
                    destroySwarm(h);
                }
                releaseTargets();
                for (Blas& b : m_blas)
                {
                    release(b.structure);
                }
                release(m_scratch);
                release(m_list4);
                release(m_device5);
                collectAll();
                for (Frame& f : m_frames)
                {
                    release(f.scene);
                    release(f.allocator);
                    if (f.upload)
                    {
                        f.upload->Unmap(0, nullptr);
                    }
                    release(f.upload);
                    for (ID3D12Resource*& chunk : f.stream)
                    {
                        if (chunk)
                        {
                            chunk->Unmap(0, nullptr);
                        }
                        release(chunk);
                    }
                }
                for (Filling& b : m_filling)
                {
                    release(b.staging);
                }
                m_buffers.forEach([](BufferSlot& b) { release(b.buffer); });
                m_meshes.forEach([](MeshSlot& m) { release(m.vertices); release(m.indices); });
                m_textures.forEach([](TextureSlot& t) { release(t.image.resource); release(t.depth.resource); });
                m_effects.forEach([](EffectSlot& e) { release(e.vertex); release(e.pixel); });
                for (Cached& c : m_cache)
                {
                    release(c.pipeline);
                }
                release(m_shadowMap.resource);
                for (ID3D12Resource*& b : m_backBuffers)
                {
                    release(b);
                }
                release(m_swapchain);
                release(m_list);
                release(m_onceList);
                release(m_onceAllocator);
                release(m_fence);
                if (m_event)
                {
                    CloseHandle(m_event);
                }
                release(m_root);
                release(m_rtvHeap.heap);
                release(m_dsvHeap.heap);
                release(m_srvHeap.heap);
                release(m_samplerHeap.heap);
                release(m_ring.heap);
                release(m_samplerTables.heap);
                release(m_queue);
                release(m_device);
                release(m_factory);
            }

            bool init()
            {
                if (!m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) || !m_meshes.init(4096, MemTag::Buffer) || !m_effects.init(128, MemTag::Buffer))
                {
                    return false;
                }
                if (!createDevice() || !createHeaps() || !createRoot() || !createFrames() || !createSwapchain() || !createState() || !resize())
                {
                    return false;
                }
                const u8 white[4] = { 255, 255, 255, 255 };
                m_white = createTexture(rgbaTexture(white, 1, 1));
                return static_cast<bool>(m_white);
            }

            const char* name() const override { return m_warp ? "d3d12/warp" : "d3d12"; }

            void size(u32& width, u32& height) const override
            {
                width = m_width;
                height = m_height;
            }

            // --- Buffers and pipelines ---

            Buffer createVertexBuffer(const Vertex* vertices, u32 count) override
            {
                if (vertices == nullptr || count == 0)
                {
                    return {};
                }
                BufferSlot b;
                b.count = count;
                b.buffer = staticBuffer(static_cast<size_t>(count) * sizeof(Vertex), vertices, static_cast<size_t>(count) * sizeof(Vertex));
                const Buffer handle = b.buffer ? m_buffers.add(b) : Buffer();
                if (!handle)
                {
                    unfill(b.buffer);
                    throwAway(b.buffer);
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
                    unfill(b->buffer);
                    throwAway(b->buffer);
                    m_buffers.remove(handle);
                }
            }

            Pipeline createPipeline(const PipelineDesc& desc) override
            {
                PipelineSlot p;
                p.blend = desc.blend;
                // With the test off, Direct3D stops writing depth too, so writes keep it on and always pass.
                p.depth = desc.depthTest ? (desc.depthWrite ? DepthWrite : DepthTest) : (desc.depthWrite ? DepthAlways : DepthNone);
                p.raster = desc.cull == Cull::Back ? RasterBack : RasterNone;
                p.topology = desc.topology;
                return m_pipelines.add(p);
            }

            void destroyPipeline(Pipeline handle) override { m_pipelines.remove(handle); }

            // --- Textures ---

            Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth) override
            {
                if (pixels == nullptr || width == 0 || height == 0 || depth == 0 || width > 2048 || height > 2048 || depth > 2048)
                {
                    return {};
                }
                TextureSlot t;
                t.volume = true;
                t.fullWidth = t.info.width = width;
                t.fullHeight = t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * depth * 4;
                D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE3D, DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1);
                desc.DepthOrArraySize = static_cast<UINT16>(depth);
                const u8* levels[1] = { pixels };
                if (!makeImage(t.image, desc, D3D12_RESOURCE_STATE_COPY_DEST) || !fill(t.image, levels, 1) || !makeSrv(t))
                {
                    freeTexture(t);
                    return {};
                }
                return addTexture(t);
            }

            Texture createTexture(const TextureData& source) override
            {
                if (!validTexture(source))
                {
                    return {};
                }
                TextureSlot t;
                t.format = source.format == PixelFormat::Bc1 ? DXGI_FORMAT_BC1_UNORM : source.format == PixelFormat::Bc3 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
                t.fullWidth = source.fullWidth;
                t.fullHeight = source.fullHeight;
                t.info.width = source.width;
                t.info.height = source.height;
                t.info.uMax = static_cast<float>(source.width) / static_cast<float>(source.fullWidth);
                t.info.vMax = static_cast<float>(source.height) / static_cast<float>(source.fullHeight);
                t.info.bytes = pixelBytes(source.format, source.fullWidth, source.fullHeight);
                t.dynamic = source.dynamic && source.format == PixelFormat::Rgba8;
                const bool mips = source.mips && source.format == PixelFormat::Rgba8 && !source.dynamic;
                // The smaller copies made here, each from the one before, two by two.
                std::vector<std::vector<u8>> made;
                std::vector<const u8*> levels(1, source.pixels);
                if (mips)
                {
                    u32 w = source.fullWidth, h = source.fullHeight;
                    const u8* from = source.pixels;
                    while (w > 1 || h > 1)
                    {
                        const u32 nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
                        made.emplace_back(static_cast<size_t>(nw) * nh * 4);
                        u8* to = made.back().data();
                        for (u32 y = 0; y < nh; y++)
                        {
                            for (u32 x = 0; x < nw; x++)
                            {
                                const u32 x0 = x * 2 < w ? x * 2 : w - 1, x1 = x * 2 + 1 < w ? x * 2 + 1 : w - 1;
                                const u32 y0 = y * 2 < h ? y * 2 : h - 1, y1 = y * 2 + 1 < h ? y * 2 + 1 : h - 1;
                                for (u32 c = 0; c < 4; c++)
                                {
                                    const u32 sum = from[(y0 * w + x0) * 4 + c] + from[(y0 * w + x1) * 4 + c] + from[(y1 * w + x0) * 4 + c] + from[(y1 * w + x1) * 4 + c];
                                    to[(y * nw + x) * 4 + c] = static_cast<u8>((sum + 2) / 4);
                                }
                            }
                        }
                        levels.push_back(to);
                        from = to;
                        w = nw;
                        h = nh;
                    }
                    t.mips = static_cast<u32>(levels.size());
                    t.info.bytes += t.info.bytes / 3;
                }
                const D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, t.format, t.fullWidth, t.fullHeight, t.mips);
                if (!makeImage(t.image, desc, D3D12_RESOURCE_STATE_COPY_DEST) || !fill(t.image, levels.data(), t.mips) || !makeSrv(t))
                {
                    freeTexture(t);
                    return {};
                }
                return addTexture(t);
            }

            bool updateTexture(Texture handle, const u8* rgba) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || !t->dynamic || rgba == nullptr)
                {
                    return false;
                }
                if (!m_inFrame)
                {
                    // Between frames (a video's next picture, say): kept, and copied in the next frame's commands, rather
                    // than by a buffer and commands of its own, waited for at once. The same texture again replaces it.
                    const size_t bytes = static_cast<size_t>(t->fullWidth) * t->fullHeight * 4;
                    Waiting* to = nullptr;
                    for (Waiting& w : m_waiting)
                    {
                        if (w.texture == handle)
                        {
                            to = &w;
                            break;
                        }
                    }
                    for (size_t i = 0; to == nullptr && i < m_waiting.size(); i++)
                    {
                        if (!m_waiting[i].texture)
                        {
                            to = &m_waiting[i];
                        }
                    }
                    if (to == nullptr)
                    {
                        m_waiting.emplace_back();
                        to = &m_waiting.back();
                    }
                    to->texture = handle;
                    to->rgba.assign(rgba, rgba + bytes);
                    return true;
                }
                const u8* levels[1] = { rgba };
                return fill(t->image, levels, 1);
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    // A picture it was given between frames, and the room kept for the next (a film's), go with it.
                    for (Waiting& w : m_waiting)
                    {
                        if (w.texture == handle)
                        {
                            w.texture = {};
                            std::vector<u8>().swap(w.rgba);
                        }
                    }
                    // No longer bound, where it was.
                    for (u32 i = 0; i < kSrvs; i++)
                    {
                        if (m_srv[i].image == &t->image || m_srv[i].image == &t->depth)
                        {
                            unbind(i);
                        }
                    }
                    if (m_clusters.image == &t->image)
                    {
                        m_clusters.handle = m_srvHeap.cpu(m_nothing[0]);
                        m_clusters.image = nullptr;
                        m_clustersDirty = true;
                    }
                    throwAway(t->image.resource);
                    throwAway(t->depth.resource);
                    srvGiven(t->srv);
                    m_rtvHeap.give(t->rtv);
                    m_dsvHeap.give(t->dsv);
                    m_textures.remove(handle);
                }
            }

            void setTextureSampling(Texture handle, Wrap wrap, u32 anisotropy) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    t->wrap = wrap;
                    t->anisotropy = static_cast<u8>(anisotropy > 16 ? 16 : anisotropy);
                }
            }

            TextureInfo textureInfo(Texture handle) override
            {
                const TextureSlot* t = m_textures.get(handle);
                return t ? t->info : TextureInfo();
            }

            // --- Pictures drawn into ---

            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                TextureSlot t;
                t.fullWidth = width;
                t.fullHeight = height;
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * 8;
                D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1);
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_RESOURCE_DESC depth = desc;
                depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                if (!makeImage(t.image, desc, D3D12_RESOURCE_STATE_RENDER_TARGET) || !makeImage(t.depth, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE) || !makeSrv(t))
                {
                    freeTexture(t);
                    return {};
                }
                t.rtv = m_rtvHeap.take();
                t.dsv = m_dsvHeap.take();
                if (t.rtv == kNone || t.dsv == kNone)
                {
                    freeTexture(t);
                    return {};
                }
                m_device->CreateRenderTargetView(t.image.resource, nullptr, m_rtvHeap.cpu(t.rtv));
                m_device->CreateDepthStencilView(t.depth.resource, nullptr, m_dsvHeap.cpu(t.dsv));
                // See-through until something is drawn.
                const bool once = open();
                transition(t.image, D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers();
                const float none[4] = {};
                m_cmd->ClearRenderTargetView(m_rtvHeap.cpu(t.rtv), none, 0, nullptr);
                if (once && !closeOnce())
                {
                    freeTexture(t);
                    return {};
                }
                return addTexture(t);
            }

            bool beginTarget(Texture handle, const Color& clear, bool keep) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!m_inFrame || m_screen.active || t == nullptr || t->rtv == kNone)
                {
                    return false;
                }
                m_screen = { true, m_out, m_width, m_height };
                m_picture = handle;
                // It can't be read from while it is drawn into.
                unbind(0);
                unbind(1);
                m_width = t->info.width;
                m_height = t->info.height;
                setTarget(&t->image, m_rtvHeap.cpu(t->rtv), DXGI_FORMAT_R8G8B8A8_UNORM, 1, &t->depth, m_dsvHeap.cpu(t->dsv));
                prepareTargets();
                const float color[4] = { clear.r, clear.g, clear.b, clear.a };
                if (!keep)
                {
                    m_cmd->ClearRenderTargetView(m_out.rtv[0], color, 0, nullptr);
                }
                m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);
                m_mode = Mode::None;
                return true;
            }

            bool keepPicture(Texture handle) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!readable() || t == nullptr || t->rtv == kNone || t->info.width != m_width || t->info.height != m_height)
                {
                    return false;
                }
                copyScreen();
                Out into = {};
                into.count = 1;
                into.rt[0] = &t->image;
                into.rtv[0] = m_rtvHeap.cpu(t->rtv);
                into.formats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                into.samples = 1;
                pass(shaders12::copyPs, sizeof(shaders12::copyPs), m_copy, into, {}, false);
                return true;
            }

            void endTarget() override
            {
                if (!m_screen.active)
                {
                    return;
                }
                endSmooth({});
                m_out = m_screen.out;
                m_outDirty = true;
                m_width = m_screen.width;
                m_height = m_screen.height;
                m_screen = {};
                m_picture = {};
                m_mode = Mode::None;
            }

            bool readTarget(Texture handle, u8* pixels, size_t bytes) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || t->rtv == kNone || pixels == nullptr || handle == m_picture || bytes < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                // A picture given it between frames, not yet copied in, is what it holds.
                for (const Waiting& w : m_waiting)
                {
                    if (w.texture == handle && w.rgba.size() == static_cast<size_t>(t->info.width) * t->info.height * 4)
                    {
                        memcpy(pixels, w.rgba.data(), w.rgba.size());
                        return true;
                    }
                }
                return readBack(t->image, t->info.width, t->info.height, pixels);
            }

            // --- A frame ---

            bool beginFrame(const Color& clear) override
            {
                NX_ASSERT(!m_inFrame);
                m_viewDrawn = false;
                // A removed or reset device draws nothing again: every frame is skipped, and the log says why.
                if (m_lost || !resize())
                {
                    return false;
                }
                Frame& f = m_frames[m_frame];
                wait(f.fence);
                collect(m_frame);
                f.used = 0;
                f.traced = false;
                m_ringUsed = 0;
                m_streamed = 0;
                HRESULT reset = f.allocator->Reset();
                if (SUCCEEDED(reset))
                {
                    reset = m_list->Reset(f.allocator, nullptr);
                }
                if (FAILED(reset))
                {
                    noteLost(reset);
                    return false;
                }
                m_cmd = m_list;
                m_inFrame = true;
                m_current = {};
                startList();
                // Nothing yet, in each constant buffer.
                const u8 zero[4096] = {};
                const D3D12_GPU_VIRTUAL_ADDRESS none = constants(zero, sizeof(zero));
                m_flatCb = m_viewCb = m_objectCb = m_fieldCb = m_effectCb = m_swarmCb = none;
                m_mode = Mode::None;
                // Buffers made between frames, filled before anything is drawn from them.
                for (const Filling& b : m_filling)
                {
                    ID3D12Resource* staging = b.staging;
                    copyBuffer(b.buffer, staging, b.bytes);
                    throwAway(staging);
                }
                m_filling.clear();
                // Pictures given between frames, copied in before anything is drawn with them.
                for (Waiting& w : m_waiting)
                {
                    if (TextureSlot* t = w.texture ? m_textures.get(w.texture) : nullptr)
                    {
                        const u8* levels[1] = { w.rgba.data() };
                        fill(t->image, levels, 1);
                    }
                    w.texture = {};
                }
                setTarget(&m_color, m_rtvHeap.cpu(m_colorRtv), screenFormat(), 1, &m_depth, m_dsvHeap.cpu(m_depthDsv));
                prepareTargets();
                const float color[4] = { clear.r, clear.g, clear.b, clear.a };
                m_cmd->ClearRenderTargetView(m_out.rtv[0], color, 0, nullptr);
                m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);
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
                Frame& f = m_frames[m_frame];
                const u32 chunk = first / kStreamVertices;
                if (f.stream[chunk] == nullptr && !makeStreamChunk(f, chunk))
                {
                    return kStreamFull;
                }
                memcpy(f.streamed[chunk] + first % kStreamVertices, vertices, static_cast<size_t>(count) * sizeof(Vertex));
                m_streamed = first + count;
                return first;
            }

            // A frame's chunk of the stream, made and mapped; kept until the device goes. False if it can't be.
            bool makeStreamChunk(Frame& f, u32 chunk)
            {
                f.stream[chunk] = uploadBuffer(static_cast<size_t>(kStreamVertices) * sizeof(Vertex), nullptr);
                if (f.stream[chunk] == nullptr || FAILED(f.stream[chunk]->Map(0, nullptr, reinterpret_cast<void**>(&f.streamed[chunk]))))
                {
                    release(f.stream[chunk]);
                    f.streamed[chunk] = nullptr;
                    return false;
                }
                return true;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                const PipelineSlot* pipeline = m_pipelines.get(draw.pipeline);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const bool fits = draw.vertices ? (buffer != nullptr && drawFits(draw, buffer->count)) : streamedFits(draw, m_streamed);
                if ((draw.vertices && buffer == nullptr) || pipeline == nullptr || texture == nullptr || !fits)
                {
                    m_current.rejected++;
                    return;
                }
                use(Mode::Flat);
                m_state.blend = static_cast<u8>(pipeline->blend);
                m_state.depth = pipeline->depth;
                m_state.raster = pipeline->raster;
                m_topology = pipeline->topology == Topology::Lines ? D3D_PRIMITIVE_TOPOLOGY_LINELIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                bind(0, *texture);
                m_sampler[0] = sampling(*texture, draw.filter == Filter::Nearest, false, draw.filter == Filter::Nearest ? m_nearest : m_linear);
                m_samplerDirty = true;
                setScissor(draw.scissor);
                if (draw.clearStencil)
                {
                    prepareTargets();
                    m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);
                }
                setShaders(shaders12::basicVs, sizeof(shaders12::basicVs), shaders12::basicPs, sizeof(shaders12::basicPs));
                if (draw.stencil != Stencil::None)
                {
                    m_state.depth = static_cast<u8>(StencilWrite + static_cast<u32>(draw.stencil) - 1);
                    m_stencilRef = draw.stencilRef;
                    if (draw.stencil == Stencil::Write)
                    {
                        m_state.blend = kNoColor;
                        setShaders(shaders12::basicVs, sizeof(shaders12::basicVs), shaders12::maskPs, sizeof(shaders12::maskPs));
                    }
                }
                m_flatCb = constants(draw.transform.m, sizeof(draw.transform.m));
                m_cbDirty = true;
                const EffectSlot* shading = draw.effect && draw.stencil != Stencil::Write ? m_effects.get(draw.effect) : nullptr;
                if (shading && shading->kind == EffectKind::Drawing)
                {
                    setValues(draw.values, draw.time, {});
                    bindExtras(*shading);
                    m_state.ps = shading->pixel->GetBufferPointer();
                    m_state.psSize = static_cast<u32>(shading->pixel->GetBufferSize());
                }
                if (!prepare())
                {
                    m_current.rejected++;
                    return;
                }
                D3D12_VERTEX_BUFFER_VIEW view = {};
                if (buffer)
                {
                    view.BufferLocation = buffer->buffer->GetGPUVirtualAddress();
                    view.SizeInBytes = buffer->count * static_cast<UINT>(sizeof(Vertex));
                }
                else
                {
                    view.BufferLocation = m_frames[m_frame].stream[draw.first / kStreamVertices]->GetGPUVirtualAddress();
                    view.SizeInBytes = kStreamVertices * static_cast<UINT>(sizeof(Vertex));
                }
                view.StrideInBytes = sizeof(Vertex);
                m_cmd->IASetVertexBuffers(0, 1, &view);
                m_cmd->DrawInstanced(draw.count, 1, buffer ? draw.first : draw.first % kStreamVertices, 0);
                m_current.draws++;
                m_current.vertices += draw.count;
            }

            void endFrame() override
            {
                endSmooth({});
                endHdr({}, {});
                endTarget();
                NX_ASSERT(m_inFrame);
                m_inFrame = false;
                Frame& f = m_frames[m_frame];
                Image back;
                back.resource = m_backBuffers[m_swapchain->GetCurrentBackBufferIndex()];
                back.state = D3D12_RESOURCE_STATE_PRESENT;
                if (m_hdr10 && copyTargets())
                {
                    // As the HDR display wants it.
                    copyScreen();
                    Out shown;
                    shown.count = 1;
                    shown.rt[0] = &back;
                    shown.rtv[0] = m_rtvHeap.cpu(m_backRtv[m_swapchain->GetCurrentBackBufferIndex()]);
                    shown.formats[0] = DXGI_FORMAT_R10G10B10A2_UNORM;
                    shown.samples = 1;
                    const float values[kEffectValues] = { m_paperWhite, m_most, 0 };
                    setValues(values, 0, {});
                    pass(shaders12::presentPs, sizeof(shaders12::presentPs), m_copy, shown, {}, false);
                }
                else
                {
                    transition(m_color, D3D12_RESOURCE_STATE_COPY_SOURCE);
                    transition(back, D3D12_RESOURCE_STATE_COPY_DEST);
                    barriers();
                    m_cmd->CopyResource(back.resource, m_color.resource);
                }
                transition(back, D3D12_RESOURCE_STATE_PRESENT);
                barriers();
                // Commands that could not be closed are not run: run, they would take the device down.
                const HRESULT closed = m_list->Close();
                if (SUCCEEDED(closed))
                {
                    ID3D12CommandList* lists[1] = { m_list };
                    m_queue->ExecuteCommandLists(1, lists);
                }
                const HRESULT shown = m_swapchain->Present(m_wait ? 1 : 0, 0);
                if (FAILED(closed) || FAILED(shown))
                {
                    noteLost(FAILED(shown) ? shown : closed);
                }
                f.fence = signal();
                m_frame = (m_frame + 1) % kFrames;
                m_frameNumber++;
                m_last = m_current;
            }

            // --- Meshes ---

            Mesh createMesh(const MeshVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount, bool dynamic) override
            {
                if (vertices == nullptr || indices == nullptr || vertexCount == 0 || vertexCount > 65536 || indexCount < 3)
                {
                    return {};
                }
                MeshSlot m;
                m.vertexCount = vertexCount;
                m.indexCount = indexCount;
                m.dynamic = dynamic;
                const size_t bytes = static_cast<size_t>(vertexCount) * sizeof(MeshVertex);
                // A dynamic one's vertices where the CPU writes them, once for each frame in flight; what doesn't change,
                // in the GPU's own memory.
                if (dynamic)
                {
                    m.vertices = uploadBuffer(bytes * kFrames, nullptr);
                    for (u32 i = 0; m.vertices && i < kFrames; i++)
                    {
                        write(m.vertices, i * bytes, vertices, bytes);
                    }
                }
                else
                {
                    m.vertices = staticBuffer(bytes, vertices, bytes);
                }
                // In whole words, as rays read them.
                m.indices = staticBuffer((static_cast<size_t>(indexCount) * sizeof(u16) + 3) & ~static_cast<size_t>(3), indices, static_cast<size_t>(indexCount) * sizeof(u16));
                const Mesh handle = m.vertices && m.indices ? m_meshes.add(m) : Mesh();
                if (!handle)
                {
                    unfill(m.vertices);
                    unfill(m.indices);
                    throwAway(m.vertices);
                    throwAway(m.indices);
                    return {};
                }
                m_bufferBytes += bytes + indexCount * sizeof(u16);
                return handle;
            }

            // Into the part of its own the frames in flight aren't reading.
            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 count) override
            {
                MeshSlot* m = m_meshes.get(handle);
                if (m && m->dynamic && vertices && count <= m->vertexCount)
                {
                    // Once a frame, into the part not drawn last: the frame in flight may read that one. The other was
                    // last read by the frame before, which is waited for at the start of a frame; between frames it
                    // may still be running.
                    const size_t part = static_cast<size_t>(m->vertexCount) * sizeof(MeshVertex);
                    if (m->written != m_frameNumber)
                    {
                        if (!m_inFrame)
                        {
                            wait(m_frames[m_frame].fence);
                        }
                        m->current = (m->current + 1) % kFrames;
                        m->written = m_frameNumber;
                    }
                    write(m->vertices, static_cast<size_t>(m->current) * part, vertices, count * sizeof(MeshVertex));
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= m->vertexCount * sizeof(MeshVertex) + m->indexCount * sizeof(u16);
                    unfill(m->vertices);
                    unfill(m->indices);
                    throwAway(m->vertices);
                    throwAway(m->indices);
                    m_meshes.remove(handle);
                    for (size_t i = 0; i < m_blas.size();)
                    {
                        if (m_blas[i].mesh == handle)
                        {
                            throwAway(m_blas[i].structure);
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
                ViewUniforms u;
                fillView(u, view, false);
                // The sky shown in what shines: its picture, on 9, repeated round.
                TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                u.skyInfo[0] = sky ? 1.0f : 0.0f;
                u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                if (sky)
                {
                    bind(9, *sky);
                    m_sampler[6] = m_wrap;
                    m_samplerDirty = true;
                }
                m_viewSky = sky ? view.skyPicture : Texture();
                m_skyAside = false;
                // Each part of the view's lights, on 13, where there are many.
                TextureSlot* clusters = view.clusters ? m_textures.get(view.clusters) : nullptr;
                u.clusters[0] = clusters ? 1.0f : 0.0f;
                m_clusters.handle = m_srvHeap.cpu(clusters ? clusters->srv : m_nothing[0]);
                m_clusters.image = clusters ? &clusters->image : nullptr;
                m_clustersDirty = true;
                m_viewCb = constants(&u, sizeof(u));
                m_cbDirty = true;
                m_viewTime = view.time;
                fillScene(view, m_scene);
                m_swarmViewProjection = view.projection * view.view;
                m_swarmRight = view.right.normalized();
                m_swarmUp = view.up.normalized();
                m_viewDrawn = m_viewDrawn || !m_screen.active;
                prepareTargets();
                m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
                m_area = view.area;
                m_mode = Mode::None;
            }

            void drawMesh(const MeshDraw& draw) override
            {
                NX_ASSERT(m_inFrame);
                const MeshSlot* m = m_meshes.get(draw.mesh);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                u32 count = 0;
                if (m == nullptr || texture == nullptr || !meshDrawCount(draw, m->indexCount, count))
                {
                    m_current.rejected++;
                    return;
                }
                use(m_shadowing ? Mode::Shadow : Mode::Mesh);
                ObjectUniforms u;
                fillObject(u, draw);
                m_objectCb = constants(&u, sizeof(u));
                m_cbDirty = true;
                const EffectSlot* effect = draw.effect && !m_shadowing ? m_effects.get(draw.effect) : nullptr;
                effect = effect && effect->kind == EffectKind::Surface ? effect : nullptr;
                const bool copies = m_copies && !effect;
                if (m_shadowing)
                {
                    setShaders(copies ? shaders12::shadowCopiesVs : shaders12::shadowVs, copies ? sizeof(shaders12::shadowCopiesVs) : sizeof(shaders12::shadowVs), nullptr, 0);
                }
                else
                {
                    if (m_frames[m_frame].traced)
                    {
                        setShaders(copies ? shaders12::meshCopiesRaysVs : shaders12::meshRaysVs, copies ? sizeof(shaders12::meshCopiesRaysVs) : sizeof(shaders12::meshRaysVs), shaders12::meshRaysPs, sizeof(shaders12::meshRaysPs));
                    }
                    else
                    {
                        setShaders(copies ? shaders12::meshCopiesVs : shaders12::meshVs, copies ? sizeof(shaders12::meshCopiesVs) : sizeof(shaders12::meshVs), shaders12::meshPs, sizeof(shaders12::meshPs));
                    }
                }
                m_state.layout = copies ? LayoutCopies : LayoutMesh;
                if (effect)
                {
                    setValues(draw.values, m_viewTime, {});
                    bindExtras(*effect);
                    setShaders(effect->vertex->GetBufferPointer(), effect->vertex->GetBufferSize(), effect->pixel->GetBufferPointer(), effect->pixel->GetBufferSize());
                }
                if (!m_shadowing)
                {
                    m_state.blend = static_cast<u8>(draw.blend);
                    m_state.depth = draw.depthWrite ? DepthWrite : DepthTest;
                    m_state.raster = draw.lines ? RasterLines : draw.cull == Cull::Back ? RasterBack : RasterNone;
                    m_sampler[0] = sampling(*texture, false, draw.repeat, draw.repeat ? m_wrap : m_linear);
                    m_samplerDirty = true;
                    bind(0, *texture);
                    if (TextureSlot* volume = draw.volume ? m_textures.get(draw.volume) : nullptr)
                    {
                        bind(2, *volume);
                        m_sampler[2] = m_wrap;
                    }
                    // A reflection box's picture in the sky's place, and the sky's again after it.
                    if (draw.reflection || m_skyAside)
                    {
                        if (TextureSlot* sky = m_textures.get(draw.reflection ? draw.reflection : m_viewSky))
                        {
                            bind(9, *sky);
                            m_sampler[6] = m_wrap;
                        }
                        m_skyAside = static_cast<bool>(draw.reflection);
                    }
                    // Its material's maps, lit physically: normals on 3, metal and roughness on 4, its own light on
                    // 7 and occlusion on 8; white where it hasn't one, though the shader doesn't look.
                    if (draw.physical)
                    {
                        const Texture maps[4] = { draw.normalMap, draw.materialMap, draw.emissiveMap, draw.occlusionMap };
                        const u32 slots[4] = { 3, 4, 7, 8 };
                        for (u32 k = 0; k < 4; k++)
                        {
                            TextureSlot* s = maps[k] && maps[k] != m_picture ? m_textures.get(maps[k]) : nullptr;
                            bind(slots[k], s ? *s : *m_textures.get(m_white));
                        }
                    }
                }
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                // Cut into more as it is drawn: each triangle a patch of three, through the hull and domain.
                const bool tessellated = draw.tessellate > 0 && !m_shadowing && !effect && !copies && !m_frames[m_frame].traced;
                if (tessellated)
                {
                    m_state.vs = shaders12::meshTessVs;
                    m_state.vsSize = sizeof(shaders12::meshTessVs);
                    m_state.hs = shaders12::meshHs;
                    m_state.hsSize = sizeof(shaders12::meshHs);
                    m_state.ds = shaders12::meshDs;
                    m_state.dsSize = sizeof(shaders12::meshDs);
                    m_topology = D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
                }
                D3D12_GPU_VIRTUAL_ADDRESS copiesAt = 0;
                if (copies)
                {
                    const size_t bytes = static_cast<size_t>(m_copyCount) * sizeof(MeshCopy);
                    u8* room = ring(bytes, 16, copiesAt);
                    if (room == nullptr)
                    {
                        m_current.rejected++;
                        return;
                    }
                    memcpy(room, m_copies, bytes);
                }
                if (!prepare())
                {
                    m_current.rejected++;
                    return;
                }
                D3D12_VERTEX_BUFFER_VIEW views[2] = {};
                views[0].BufferLocation = m->vertices->GetGPUVirtualAddress() + (m->dynamic ? static_cast<UINT64>(m->current) * m->vertexCount * sizeof(MeshVertex) : 0);
                views[0].SizeInBytes = m->vertexCount * static_cast<UINT>(sizeof(MeshVertex));
                views[0].StrideInBytes = sizeof(MeshVertex);
                views[1].BufferLocation = copiesAt;
                views[1].SizeInBytes = m_copyCount * static_cast<UINT>(sizeof(MeshCopy));
                views[1].StrideInBytes = sizeof(MeshCopy);
                m_cmd->IASetVertexBuffers(0, copies ? 2 : 1, views);
                D3D12_INDEX_BUFFER_VIEW indices = { m->indices->GetGPUVirtualAddress(), m->indexCount * static_cast<UINT>(sizeof(u16)), DXGI_FORMAT_R16_UINT };
                m_cmd->IASetIndexBuffer(&indices);
                if (tessellated)
                {
                    // Its height map, in a table of one only the domain shader sees.
                    const TextureSlot* heights = draw.heightMap ? m_textures.get(draw.heightMap) : nullptr;
                    heights = heights ? heights : m_textures.get(m_white);
                    if (m_ringUsed + 1 > kRingDescriptors)
                    {
                        m_current.rejected++;
                        return;
                    }
                    const u32 at = m_frame * kRingDescriptors + m_ringUsed++;
                    m_device->CopyDescriptorsSimple(1, m_ring.cpu(at), m_srvHeap.cpu(heights->srv), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    m_cmd->SetGraphicsRootDescriptorTable(kHeights, m_ring.gpu(at));
                }
                m_cmd->DrawIndexedInstanced(count, copies ? m_copyCount : 1, draw.first, 0, 0);
                if (tessellated)
                {
                    m_state.hs = m_state.ds = nullptr;
                    m_state.hsSize = m_state.dsSize = 0;
                    m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                }
                m_current.draws++;
                m_current.triangles += count / 3 * (copies ? m_copyCount : 1);
            }

            void drawCopies(const MeshDraw& draw, const MeshCopy* copies, u32 count) override
            {
                if (count == 0)
                {
                    return;
                }
                if (draw.effect || count * sizeof(MeshCopy) > kUploadBytes / 4)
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
                use(Mode::Screen);
                setShaders(shaders12::screenVs, sizeof(shaders12::screenVs), shaders12::skyPs, sizeof(shaders12::skyPs));
                m_state.blend = static_cast<u8>(Blend::None);
                m_state.depth = DepthTest;
                return screenDraw();
            }

            bool drawField(const Field& field) override
            {
                use(Mode::Screen);
                FieldUniforms u;
                fillField(u, field);
                m_fieldCb = constants(&u, sizeof(u));
                m_cbDirty = true;
                if (m_frames[m_frame].traced)
                {
                    // DXIL both: a pipeline can't have one of each.
                    setShaders(shaders12::screenRaysVs, sizeof(shaders12::screenRaysVs), shaders12::fieldRaysPs, sizeof(shaders12::fieldRaysPs));
                }
                else
                {
                    setShaders(shaders12::screenVs, sizeof(shaders12::screenVs), shaders12::fieldPs, sizeof(shaders12::fieldPs));
                }
                m_state.blend = static_cast<u8>(Blend::None);
                m_state.depth = DepthWrite;
                return screenDraw();
            }

            u32 shadowLayers() const override { return 3; }
            bool pointShadows() const override { return true; }
            u32 viewLights() const override { return kLights; }
            u32 shadowTiles() const override { return kShadowTiles; }
            bool rayTracing() const override { return m_rays; }
            bool tessellates() const override { return true; }   // every feature level 11 GPU cuts triangles

            // The scene as rays see it this frame, as Vulkan's: each thing's triangles in a structure of their own (made
            // once, or again each frame for a mesh that moves), and this frame's of them all, where each is.
            bool traceScene(const RayThing* things, u32 count) override
            {
                if (!m_rays || !m_inFrame || m_shadowing || things == nullptr || count > kRayThings)
                {
                    return false;
                }
                Frame& f = m_frames[m_frame];
                barriers();
                // Each thing's structure: found, or made; and each mesh's two buffers, once, in this frame's table.
                std::vector<u32> which(count, kNone), building;
                std::vector<Mesh> meshes;
                std::vector<u32> slotOf(count, kNone);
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
                    u32 slot = kNone;
                    for (u32 k = 0; k < meshes.size() && slot == kNone; k++)
                    {
                        slot = meshes[k] == t.mesh ? k : kNone;
                    }
                    if (slot == kNone)
                    {
                        if ((meshes.size() + 1) * 2 > kRayBuffers)
                        {
                            continue;
                        }
                        meshes.push_back(t.mesh);
                        slot = static_cast<u32>(meshes.size() - 1);
                    }
                    slotOf[i] = slot;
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
                    if ((!m_blas[at].built || m->dynamic) && std::find(building.begin(), building.end(), at) == building.end())
                    {
                        building.push_back(at);
                    }
                }
                if (!buildMeshes(building))
                {
                    return false;
                }
                // Meshes' buffers, raw, two to each: its vertices, its indices.
                if (m_ringUsed + kRayBuffers > kRingDescriptors)
                {
                    return false;
                }
                f.buffers = m_frame * kRingDescriptors + m_ringUsed;
                m_ringUsed += kRayBuffers;
                for (u32 k = 0; k < meshes.size(); k++)
                {
                    const MeshSlot& m = *m_meshes.get(meshes[k]);
                    rawView(m.vertices, m_ring.cpu(f.buffers + k * 2));
                    rawView(m.indices, m_ring.cpu(f.buffers + k * 2 + 1));
                }
                // Each thing where it is, and what it is.
                D3D12_GPU_VIRTUAL_ADDRESS instancesAt = 0, recordsAt = 0;
                D3D12_RAYTRACING_INSTANCE_DESC* out = reinterpret_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(ring(static_cast<size_t>(count) * sizeof(D3D12_RAYTRACING_INSTANCE_DESC) + 16, 16, instancesAt));
                RayRecord* records = reinterpret_cast<RayRecord*>(ring(static_cast<size_t>(count) * sizeof(RayRecord) + 16, 16, recordsAt));
                if (out == nullptr || records == nullptr)
                {
                    return false;
                }
                u32 placed = 0;
                for (u32 i = 0; i < count; i++)
                {
                    if (which[i] == kNone || !m_blas[which[i]].built)
                    {
                        continue;
                    }
                    const RayThing& t = things[i];
                    const MeshSlot& m = *m_meshes.get(t.mesh);
                    D3D12_RAYTRACING_INSTANCE_DESC& one = out[placed];
                    memset(&one, 0, sizeof(one));
                    for (u32 row = 0; row < 3; row++)
                    {
                        for (u32 col = 0; col < 4; col++)
                        {
                            one.Transform[row][col] = t.world.m[col * 4 + row];
                        }
                    }
                    one.InstanceID = placed;
                    one.InstanceMask = t.glows ? 0x02 : t.standIn ? 0x04 : 0x01;   // shadows are cast by the first, reflections show both
                    one.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
                    one.AccelerationStructure = m_blas[which[i]].structure->GetGPUVirtualAddress();
                    RayRecord& rec = records[placed];
                    const float color[4] = { t.color.r, t.color.g, t.color.b, t.color.a };
                    const float emissive[4] = { t.emissive.r, t.emissive.g, t.emissive.b, 0 };
                    memcpy(rec.color, color, sizeof(color));
                    memcpy(rec.emissive, emissive, sizeof(emissive));
                    rec.material[0] = t.metal;
                    rec.material[1] = t.rough;
                    memcpy(&rec.material[2], &t.first, 4);
                    rec.material[3] = 0;
                    rec.where[0] = slotOf[i] * 2;
                    rec.where[1] = slotOf[i] * 2 + 1;
                    rec.where[2] = m.dynamic ? m.current * m.vertexCount * static_cast<u32>(sizeof(MeshVertex)) : 0;
                    rec.where[3] = 0;
                    placed++;
                }
                if (!buildScene(f, instancesAt, placed))
                {
                    return false;
                }
                f.records = recordsAt;
                f.traced = true;
                m_rayRootDirty = true;
                return true;
            }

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
                m_viewCb = constants(&u, sizeof(u));
                m_cbDirty = true;
                // It can't be read while it is being drawn.
                unbind(1);
                m_shadowWas = m_out;
                m_out = {};
                m_out.ds = &m_shadowMap;
                m_out.dsv = m_dsvHeap.cpu(m_shadowDsv[layer]);
                m_out.depthFormat = DXGI_FORMAT_D32_FLOAT;
                m_out.samples = 1;
                m_outDirty = true;
                if (clear)
                {
                    prepareTargets();
                    m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
                }
                return true;
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadowing);
                m_shadowing = false;
                m_mode = Mode::None;
                m_out = m_shadowWas;
                m_outDirty = true;
            }

            // --- Effects ---

            Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize) override
            {
                using namespace shaders;
                EffectSlot slot;
                slot.kind = kind;
                if (source == nullptr)
                {
                    return {};
                }
                const std::string pixel = hlslEffect(kind, source, kMeshSource, false);
                const std::string vertex = kind == EffectKind::Surface ? hlslEffect(kind, source, kMeshSource, true) : std::string();
                slot.pixel = compile(pixel, "ps_5_0", error, errorSize);
                if (slot.pixel && kind == EffectKind::Surface)
                {
                    slot.vertex = compile(vertex, "vs_5_0", error, errorSize);
                }
                const bool fine = slot.pixel && (kind != EffectKind::Surface || slot.vertex);
                const Effect effect = fine ? m_effects.add(slot) : Effect();
                if (!effect)
                {
                    release(slot.pixel);
                    release(slot.vertex);
                }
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

            // Its pipelines go, and its shaders, once no frame in flight is using them.
            void destroyEffect(Effect handle) override
            {
                EffectSlot* slot = m_effects.get(handle);
                if (slot == nullptr)
                {
                    return;
                }
                for (size_t i = 0; i < m_cache.size();)
                {
                    const Cached& c = m_cache[i];
                    const bool uses = (slot->pixel && c.state.ps == slot->pixel->GetBufferPointer()) || (slot->vertex && c.state.vs == slot->vertex->GetBufferPointer());
                    if (uses)
                    {
                        if (m_boundPipeline == c.pipeline)
                        {
                            m_boundPipeline = nullptr;
                        }
                        throwAway(m_cache[i].pipeline);
                        m_cache[i] = m_cache.back();
                        m_cache.pop_back();
                        continue;
                    }
                    i++;
                }
                if (m_state.ps == (slot->pixel ? slot->pixel->GetBufferPointer() : nullptr) || (slot->vertex && m_state.vs == slot->vertex->GetBufferPointer()))
                {
                    m_mode = Mode::None;
                }
                throwAway(slot->pixel);
                throwAway(slot->vertex);
                m_effects.remove(handle);
            }

            bool applyEffect(Effect handle, const float (&values)[kEffectValues], float time, const Scissor& area) override
            {
                const EffectSlot* slot = m_effects.get(handle);
                if (!readable() || slot == nullptr || slot->kind != EffectKind::Picture || !copyTargets())
                {
                    return false;
                }
                copyScreen();
                setValues(values, time, area);
                seeDepth(nullptr);
                bindExtras(*slot);
                pass(slot->pixel->GetBufferPointer(), slot->pixel->GetBufferSize(), m_copy, screenOut(), area, false);
                unseeDepth();
                return true;
            }

            bool floatPictures() const override { return true; }

            bool beginHdr() override
            {
                if (!readable() || m_hdrOn || !copyTargets())
                {
                    return false;
                }
                if (m_hdr.image.resource == nullptr && !makeTarget(m_hdr, DXGI_FORMAT_R16G16B16A16_FLOAT, m_width, m_height))
                {
                    return false;
                }
                // What the screen has so far, under what is drawn now.
                copyScreen();
                pass(shaders12::copyPs, sizeof(shaders12::copyPs), m_copy, outOf(m_hdr), {}, false);
                m_hdrWas = m_out;
                m_out = outOf(m_hdr);
                m_out.ds = m_hdrWas.ds;
                m_out.dsv = m_hdrWas.dsv;
                m_out.depthFormat = m_hdrWas.depthFormat;
                m_outDirty = true;
                m_mode = Mode::None;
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
                // Light spilled from what is brighter than the threshold, into the bright picture itself.
                if (hdr.bloom > 0)
                {
                    spill(m_hdr, outOf(m_hdr), hdr.threshold, hdr.spread, hdr.bloom, area);
                }
                // Brought back for the screen, within the area: what is outside it was copied in, and is as it was.
                m_out = m_hdrWas;
                m_outDirty = true;
                const float values[kEffectValues] = { hdr.exposure > 0 ? hdr.exposure : 1, m_hdr10 ? m_most : 1, hdr.plain ? 1.0f : 0.0f };
                setValues(values, 0, all);
                pass(shaders12::tonemapPs, sizeof(shaders12::tonemapPs), m_hdr, screenOut(), all, false, area);
            }

            bool bloom(const Bloom& bloom, const Scissor& area) override
            {
                if (!readable() || bloom.strength <= 0 || !copyTargets())
                {
                    return false;
                }
                copyScreen();
                spill(m_copy, screenOut(), bloom.threshold, bloom.spread, bloom.strength, area);
                return true;
            }

            bool grade(Texture table, float strength, const Scissor& area) override
            {
                TextureSlot* t = m_textures.get(table);
                if (!readable() || t == nullptr || !t->volume || !copyTargets())
                {
                    return false;
                }
                copyScreen();
                const float values[kEffectValues] = { strength, static_cast<float>(t->info.width) };
                setValues(values, 0, {});
                bind(1, *t);
                pass(shaders12::gradePs, sizeof(shaders12::gradePs), m_copy, screenOut(), {}, false, area);
                unbind(1);
                return true;
            }

            bool blur(float pixels, const Scissor& area) override
            {
                if (!readable() || pixels <= 0 || !copyTargets())
                {
                    return false;
                }
                copyScreen();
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
                    Target& from = i == 0 ? m_copy : m_blurs[i - 1];
                    step(1, from.width, from.height);
                    pass(shaders12::blurPs, sizeof(shaders12::blurPs), from, outOf(m_blurs[i]), all, false);
                }
                for (u32 i = levels - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height);
                    pass(shaders12::blurPs, sizeof(shaders12::blurPs), m_blurs[i], outOf(m_blurs[i - 1]), all, false);
                }
                step(2, m_blurs[0].width, m_blurs[0].height);
                pass(shaders12::blurPs, sizeof(shaders12::blurPs), m_blurs[0], screenOut(), all, false, area);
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
                const auto run = [&](const void* shader, size_t size, const float (&values)[kEffectValues], Target* extra)
                {
                    copyScreen();
                    setValues(values, 0, area);
                    seeDepth(extra);
                    pass(shader, size, m_copy, screenOut(), area, false);
                    unseeDepth();
                };
                // Light under skin, across and then up: the second gives skin its alpha back.
                if (look.scatter > 0)
                {
                    const float across[kEffectValues] = { look.scatter, look.scatterWidth, 1, 0, 0 };
                    const float up[kEffectValues] = { look.scatter, look.scatterWidth, 0, 1, 1 };
                    run(shaders12::scatterPs, sizeof(shaders12::scatterPs), across, nullptr);
                    run(shaders12::scatterPs, sizeof(shaders12::scatterPs), up, nullptr);
                }
                if (look.occlusion > 0)
                {
                    const float values[kEffectValues] = { look.occlusion, look.occlusionRadius };
                    copyScreen();
                    setValues(values, 0, area);
                    seeDepth(nullptr);
                    pass(shaders12::occlusionPs, sizeof(shaders12::occlusionPs), m_copy, outOf(m_work), area, false);
                    unseeDepth();
                    run(shaders12::occludePs, sizeof(shaders12::occludePs), values, &m_work);
                }
                if (look.reflections > 0)
                {
                    float values[kEffectValues];
                    look.reflectValues(values);
                    run(shaders12::reflectPs, sizeof(shaders12::reflectPs), values, nullptr);
                }
                if (look.focus > 0 && look.focusBlur > 0)
                {
                    const float values[kEffectValues] = { look.focus, look.focusDepth, look.focusFalloff, look.focusBlur * scale, look.bokeh };
                    run(shaders12::focusPs, sizeof(shaders12::focusPs), values, nullptr);
                }
                if (look.exposure > 0)
                {
                    // How bright it is, a little of the way there each frame; all of the way the first.
                    const float measure[kEffectValues] = { m_metered ? look.exposureAdapt : 1.0f };
                    copyScreen();
                    setValues(measure, 0, area);
                    pass(shaders12::meterPs, sizeof(shaders12::meterPs), m_copy, outOf(m_meter), {}, false, {}, Blend::Alpha);
                    m_metered = true;
                    const float values[kEffectValues] = { 0, look.exposure, look.exposureRange > 1 ? look.exposureRange : 1 };
                    run(shaders12::exposePs, sizeof(shaders12::exposePs), values, &m_meter);
                }
                else
                {
                    m_metered = false;
                }
                return true;
            }

            // --- Many samples to a pixel ---

            bool beginSmooth(u32 samples) override
            {
                // On the screen, over what it has so far; in a picture, over what that has, with buffers of its size.
                const bool inPicture = m_screen.active;
                TextureSlot* picture = inPicture ? m_textures.get(m_picture) : nullptr;
                if (!m_inFrame || m_smoothing || m_shadowing || (inPicture ? picture == nullptr : !copyTargets()))
                {
                    return false;
                }
                Smooth& m = m_smooths[inPicture ? 1 : 0];
                const DXGI_FORMAT format = !inPicture && (m_hdrOn || m_hdr10) ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
                if (m.color.resource && (m.width != m_width || m.height != m_height || m.samples != samples || m.format != format))
                {
                    freeSmooth(m, true);
                }
                if (m.color.resource == nullptr)
                {
                    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels = {};
                    levels.Format = format;
                    levels.SampleCount = samples;
                    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS depthLevels = levels;
                    depthLevels.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                    if (FAILED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) || levels.NumQualityLevels == 0 ||
                        FAILED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &depthLevels, sizeof(depthLevels))) || depthLevels.NumQualityLevels == 0)
                    {
                        return false;
                    }
                    D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, format, m_width, m_height, 1);
                    desc.SampleDesc.Count = samples;
                    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                    D3D12_RESOURCE_DESC depth = desc;
                    depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                    depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                    m.rtv = m_rtvHeap.take();
                    m.dsv = m_dsvHeap.take();
                    if (m.rtv == kNone || m.dsv == kNone || !makeImage(m.color, desc, D3D12_RESOURCE_STATE_RENDER_TARGET) || !makeImage(m.depth, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE))
                    {
                        freeSmooth(m, false);
                        return false;
                    }
                    m_device->CreateRenderTargetView(m.color.resource, nullptr, m_rtvHeap.cpu(m.rtv));
                    m_device->CreateDepthStencilView(m.depth.resource, nullptr, m_dsvHeap.cpu(m.dsv));
                    m.width = m_width;
                    m.height = m_height;
                    m.samples = samples;
                    m.format = format;
                }
                // What is there so far, under what is drawn now.
                Out into = {};
                into.count = 1;
                into.rt[0] = &m.color;
                into.rtv[0] = m_rtvHeap.cpu(m.rtv);
                into.formats[0] = format;
                into.samples = samples;
                if (inPicture)
                {
                    Target view = { picture->image, DXGI_FORMAT_R8G8B8A8_UNORM, picture->srv, kNone, m_width, m_height };
                    pass(shaders12::copyPs, sizeof(shaders12::copyPs), view, into, {}, false);
                    picture->image = view.image;
                }
                else if (m_hdrOn)
                {
                    pass(shaders12::copyPs, sizeof(shaders12::copyPs), m_hdr, into, {}, false);
                }
                else
                {
                    copyScreen();
                    pass(shaders12::copyPs, sizeof(shaders12::copyPs), m_copy, into, {}, false);
                }
                m_smoothWas = m_out;
                m_out = into;
                m_out.ds = &m.depth;
                m_out.dsv = m_dsvHeap.cpu(m.dsv);
                m_out.depthFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
                m_outDirty = true;
                prepareTargets();
                m_cmd->ClearDepthStencilView(m_out.dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);
                m_mode = Mode::None;
                m_smoothing = &m;
                return true;
            }

            void endSmooth(const Scissor& area) override
            {
                if (!m_smoothing)
                {
                    return;
                }
                // Straight back where it came from: what is outside the area was copied in, and comes back the same.
                (void)area;
                Image& into = *m_smoothWas.rt[0];
                transition(m_smoothing->color, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
                transition(into, D3D12_RESOURCE_STATE_RESOLVE_DEST);
                barriers();
                m_cmd->ResolveSubresource(into.resource, 0, m_smoothing->color.resource, 0, m_smoothing->format);
                m_smoothing = nullptr;
                m_out = m_smoothWas;
                m_outDirty = true;
                m_mode = Mode::None;
            }

            // --- Particles on the GPU ---

            Swarm createSwarm(u32 most) override
            {
                Swarm handle;
                u32 slot = 0;
                while (slot < kSwarms && m_swarmSlots[slot].used)
                {
                    slot++;
                }
                if (slot == kSwarms)
                {
                    return handle;
                }
                SwarmSlot& s = m_swarmSlots[slot];
                s = SwarmSlot();
                s.side = swarmSide(most);
                s.used = true;
                handle.value = slot + 1;
                for (u32 i = 0; i < 2; i++)
                {
                    for (u32 k = 0; k < 2; k++)
                    {
                        if (!makeTarget(s.state[i][k], DXGI_FORMAT_R32G32B32A32_FLOAT, s.side, s.side))   // none alive: no age, no life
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
                        for (u32 b = 0; b < kSrvs; b++)
                        {
                            if (m_srv[b].image == &s->state[i][k].image)
                            {
                                unbind(b);
                            }
                        }
                        freeTarget(s->state[i][k]);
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
                swarmValues(*s, look, seconds, time);
                const u32 other = 1 - s->current;
                m_mode = Mode::None;
                unbind(0);
                unbind(1);
                const Out was = m_out;
                m_out = {};
                m_out.count = 2;
                for (u32 k = 0; k < 2; k++)
                {
                    m_out.rt[k] = &s->state[other][k].image;
                    m_out.rtv[k] = m_rtvHeap.cpu(s->state[other][k].rtv);
                    m_out.formats[k] = DXGI_FORMAT_R32G32B32A32_FLOAT;
                }
                m_out.samples = 1;
                m_outDirty = true;
                setViewport(0, 0, static_cast<float>(s->side), static_cast<float>(s->side));
                setFullScissor(s->side, s->side);
                m_state.raster = RasterBack;
                m_state.depth = DepthNone;
                m_state.blend = static_cast<u8>(Blend::None);
                m_state.layout = LayoutNone;
                // On, from the one to the other.
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                setShaders(shaders12::screenVs, sizeof(shaders12::screenVs), shaders12::swarmStepPs, sizeof(shaders12::swarmStepPs));
                bindTarget(0, s->state[s->current][0]);
                bindTarget(1, s->state[s->current][1]);
                if (prepare())
                {
                    m_cmd->DrawInstanced(3, 1, 0, 0);
                }
                unbind(0);
                unbind(1);
                // Those that are new, after the newest, in place of the oldest.
                count = count < kFreshMost ? count : kFreshMost;
                count = count < s->side * s->side ? count : s->side * s->side;
                D3D12_GPU_VIRTUAL_ADDRESS at = 0;
                u8* room = fresh && count ? ring(static_cast<size_t>(count) * sizeof(SwarmStart), 16, at) : nullptr;
                if (room)
                {
                    memcpy(room, fresh, static_cast<size_t>(count) * sizeof(SwarmStart));
                    m_state.layout = LayoutFresh;
                    m_topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
                    setShaders(shaders12::swarmFreshVs, sizeof(shaders12::swarmFreshVs), shaders12::swarmFreshPs, sizeof(shaders12::swarmFreshPs));
                    if (prepare())
                    {
                        const D3D12_VERTEX_BUFFER_VIEW view = { at, count * static_cast<UINT>(sizeof(SwarmStart)), sizeof(SwarmStart) };
                        m_cmd->IASetVertexBuffers(0, 1, &view);
                        m_cmd->DrawInstanced(count, 1, 0, 0);
                        s->next = (s->next + count) % (s->side * s->side);
                    }
                }
                s->current = other;
                m_out = was;
                m_outDirty = true;
                m_mode = Mode::None;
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
                m_state.layout = LayoutNone;
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                setShaders(shaders12::swarmVs, sizeof(shaders12::swarmVs), shaders12::swarmPs, sizeof(shaders12::swarmPs));
                bindTarget(0, s->state[s->current][0]);
                bindTarget(1, s->state[s->current][1]);
                TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                if (picture && picture->srv != kNone)
                {
                    bind(5, *picture);
                    m_sampler[0] = m_linear;
                    m_samplerDirty = true;
                }
                m_state.raster = RasterBack;
                m_state.blend = static_cast<u8>(look.blend);
                m_state.depth = DepthTest;
                if (prepare())
                {
                    m_cmd->DrawInstanced(s->side * s->side * 6, 1, 0, 0);
                }
                unbind(0);
                unbind(1);
                unbind(5);
                m_mode = Mode::None;
                m_current.draws++;
            }

            // --- Reading back, and the rest ---

            bool capture(u8* pixels, size_t bytes) override
            {
                if (pixels == nullptr || bytes < static_cast<size_t>(m_width) * m_height * 4 || m_inFrame || m_color.resource == nullptr)
                {
                    return false;
                }
                return readBack(m_color, m_width, m_height, pixels);
            }

            void setWait(bool wait) override { m_wait = wait; }

            bool hdrDisplay(float& peak, float& white) override
            {
                peak = white = 0;
#if defined(NX_UWP)
                return false;
#else
                const WindowsDisplay d = windowsDisplay(m_window);
                peak = d.peak;
                white = d.white;
                return d.hdr;
#endif
            }

            bool setHdrOutput(bool on, float white, float peak) override
            {
                UINT support = 0;
                if (on && (FAILED(m_swapchain->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support)) || !(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)))
                {
                    return false;
                }
                m_hdr10Wanted = on;
                m_paperWhite = white > 0 ? white : 200;
                m_peak = peak > m_paperWhite ? peak : m_paperWhite;
                m_most = hdrMost(m_paperWhite, m_peak);
                return true;
            }

            bool hdrOutput() const override { return m_hdr10Wanted; }

            Stats stats() const override
            {
                Stats s = m_last;
                s.bufferBytes = m_bufferBytes;
                s.textureBytes = m_textureBytes;
                return s;
            }

        private:
            enum class Mode : u8 { None, Flat, Mesh, Shadow, Screen };

            // Where drawing goes: up to two colours, and depth and stencil.
            struct Out
            {
                u32 count = 0;
                Image* rt[2] = {};
                D3D12_CPU_DESCRIPTOR_HANDLE rtv[2] = {};
                DXGI_FORMAT formats[2] = {};
                Image* ds = nullptr;
                D3D12_CPU_DESCRIPTOR_HANDLE dsv = {};
                DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
                u32 samples = 1;
            };

            // What is bound to a picture's register.
            struct Bound
            {
                D3D12_CPU_DESCRIPTOR_HANDLE handle = {};
                Image* image = nullptr;
                bool depth = false;
            };

            static bool ok(HRESULT result, const char* what)
            {
                if (FAILED(result))
                {
                    NX_ERROR("d3d12: %s failed (0x%08lx)", what, static_cast<unsigned long>(result));
                }
                return SUCCEEDED(result);
            }

            // --- Starting ---

            bool createDevice()
            {
                const char* check = getenv("NX_D3D12_CHECK");
                const bool checking = check && check[0] == '1';
                if (checking)
                {
                    ID3D12Debug* debug = nullptr;
                    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
                    {
                        debug->EnableDebugLayer();
                        release(debug);
                    }
                }
                if (!ok(CreateDXGIFactory2(checking ? DXGI_CREATE_FACTORY_DEBUG : 0, IID_PPV_ARGS(&m_factory)), "factory"))
                {
                    return false;
                }
                // The first GPU of its own that has 11_0, else Microsoft's in software.
                IDXGIAdapter1* adapter = nullptr;
                for (UINT i = 0; m_device == nullptr && m_factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++)
                {
                    DXGI_ADAPTER_DESC1 desc;
                    adapter->GetDesc1(&desc);
                    if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
                    {
                        char name[128];
                        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                        NX_INFO("d3d12: %s", name);
                    }
                    release(adapter);
                }
                if (m_device == nullptr)
                {
                    IDXGIAdapter* warp = nullptr;
                    if (FAILED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) || FAILED(D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
                    {
                        release(warp);
                        NX_INFO("d3d12: none here");
                        return false;
                    }
                    release(warp);
                    m_warp = true;
                }
                if (checking)
                {
                    ID3D12InfoQueue1* queue = nullptr;
                    if (SUCCEEDED(m_device->QueryInterface(IID_PPV_ARGS(&queue))))
                    {
                        DWORD cookie = 0;
                        queue->RegisterMessageCallback(complain, D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &cookie);
                        release(queue);
                        NX_INFO("d3d12: checked by its debug layer");
                    }
                }
                // Rays: DXR 1.1's ray queries, in shader model 6.5. Their table of meshes' buffers is more than resource
                // binding tier 1 lets a table hold, so a tier 1 GPU has none (and the root signature leaves it out).
                D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
                const bool bindsMany = SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))) &&
                                       options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_2;
                D3D12_FEATURE_DATA_D3D12_OPTIONS5 five = {};
                D3D12_FEATURE_DATA_SHADER_MODEL model = { D3D_SHADER_MODEL_6_5 };
                const char* noRays = getenv("NX_NO_RAYS");
                m_rays = bindsMany && SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &five, sizeof(five))) && five.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 &&
                         SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) && model.HighestShaderModel >= D3D_SHADER_MODEL_6_5 &&
                         SUCCEEDED(m_device->QueryInterface(IID_PPV_ARGS(&m_device5))) && !(noRays && noRays[0] == '1');
                if (m_rays)
                {
                    NX_INFO("d3d12: rays can be traced");
                }
                D3D12_COMMAND_QUEUE_DESC queue = {};
                queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
                m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                return ok(m_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)), "queue") && ok(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "fence") &&
                       ok(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_onceAllocator)), "allocator") && m_event != nullptr;
            }

            bool createHeaps()
            {
                // Views to draw into, a few bytes each on the CPU: one of each for every picture the pool of textures can
                // hold (each picture drawn into has its depth), and more for the engine's own (shadows, the screen,
                // smoothing, blurs, swarms).
                if (!m_srvHeap.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16384, false) || !m_rtvHeap.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4096 + 1024, false) ||
                    !m_dsvHeap.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4096 + 256, false) ||!m_samplerHeap.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 256, false) ||
                    !m_ring.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kRingDescriptors * kFrames, true) || !m_samplerTables.init(m_device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 2048, true))
                {
                    NX_ERROR("d3d12: no descriptor heaps");
                    return false;
                }
                // Nothing, on each register: what Direct3D 11 reads where nothing is bound, of the kind each declares.
                for (u32 i = 0; i < kSrvs; i++)
                {
                    m_nothing[i] = m_srvHeap.take();
                    D3D12_SHADER_RESOURCE_VIEW_DESC none = {};
                    none.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    if (i == 1)
                    {
                        none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                        none.Texture2DArray.MipLevels = 1;
                        none.Texture2DArray.ArraySize = 1;
                    }
                    else if (i == 2)
                    {
                        none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                        none.Texture3D.MipLevels = 1;
                    }
                    else
                    {
                        none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                        none.Texture2D.MipLevels = 1;
                    }
                    m_device->CreateShaderResourceView(nullptr, &none, m_srvHeap.cpu(m_nothing[i]));
                    unbind(i);
                }
                return true;
            }

            bool createRoot()
            {
                D3D12_ROOT_PARAMETER params[kCbs + 7] = {};
                for (u32 i = 0; i < kCbs; i++)
                {
                    params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                    params[i].Descriptor.ShaderRegister = i;
                    params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                }
                const D3D12_DESCRIPTOR_RANGE pictures = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kSrvs, 0, 0, 0 };
                const D3D12_DESCRIPTOR_RANGE samplers = { D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, kSamplers, 0, 0, 0 };
                params[kCbs].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[kCbs].DescriptorTable = { 1, &pictures };
                params[kCbs].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                params[kCbs + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[kCbs + 1].DescriptorTable = { 1, &samplers };
                params[kCbs + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                // The height map a domain shader pushes triangles out by (t12), with a sampler that repeats (s7): only the
                // domain shader sees them, so they overlap nothing the others bind.
                const D3D12_DESCRIPTOR_RANGE heights = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 12, 0, 0 };
                params[kHeights].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[kHeights].DescriptorTable = { 1, &heights };
                params[kHeights].ShaderVisibility = D3D12_SHADER_VISIBILITY_DOMAIN;
                // Each part of the view's lights (t13), where there are many: a table of one of its own, bound with the view.
                const D3D12_DESCRIPTOR_RANGE clusters = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 13, 0, 0 };
                params[kClusters].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[kClusters].DescriptorTable = { 1, &clusters };
                params[kClusters].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                D3D12_STATIC_SAMPLER_DESC heightSampler = {};
                heightSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                heightSampler.AddressU = heightSampler.AddressV = heightSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                heightSampler.MaxLOD = D3D12_FLOAT32_MAX;
                heightSampler.ShaderRegister = 7;
                heightSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_DOMAIN;
                // Rays': unread by the other shaders, and only there when rays are (they are bound only for rays' shaders).
                for (u32 i = 0; i < 2; i++)
                {
                    params[kRays + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                    params[kRays + i].Descriptor.ShaderRegister = 10 + i;
                    params[kRays + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                }
                const D3D12_DESCRIPTOR_RANGE buffers = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kRayBuffers, 0, 1, 0 };
                params[kRays + 2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[kRays + 2].DescriptorTable = { 1, &buffers };
                params[kRays + 2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                D3D12_ROOT_SIGNATURE_DESC desc = {};
                desc.NumParameters = m_rays ? kRays + 3 : kRays;
                desc.pParameters = params;
                desc.NumStaticSamplers = 1;
                desc.pStaticSamplers = &heightSampler;
                desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
                ID3DBlob* blob = nullptr;
                ID3DBlob* why = nullptr;
                const bool fine = ok(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &why), "root signature") &&
                                  ok(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "root signature");
                release(blob);
                release(why);
                return fine;
            }

            bool createFrames()
            {
                for (Frame& f : m_frames)
                {
                    if (!ok(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator)), "allocator"))
                    {
                        return false;
                    }
                    f.upload = uploadBuffer(kUploadBytes, nullptr);
                    if (f.upload == nullptr || FAILED(f.upload->Map(0, nullptr, reinterpret_cast<void**>(&f.mapped))) || !makeStreamChunk(f, 0))
                    {
                        return false;
                    }
                }
                if (!ok(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator, nullptr, IID_PPV_ARGS(&m_list)), "command list") ||
                    !ok(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_onceAllocator, nullptr, IID_PPV_ARGS(&m_onceList)), "command list"))
                {
                    return false;
                }
                m_list->Close();
                m_onceList->Close();
                if (m_rays && FAILED(m_list->QueryInterface(IID_PPV_ARGS(&m_list4))))
                {
                    m_rays = false;
                }
                return true;
            }

            bool createSwapchain()
            {
                DXGI_SWAP_CHAIN_DESC1 desc = {};
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                desc.BufferCount = kFrames;
                desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                IDXGISwapChain1* chain = nullptr;
#if defined(NX_UWP)
                const bool made = ok(m_factory->CreateSwapChainForCoreWindow(m_queue, m_window->window, &desc, nullptr, &chain), "swap chain");
#else
                const bool made = ok(m_factory->CreateSwapChainForHwnd(m_queue, m_window, &desc, nullptr, nullptr, &chain), "swap chain");
                m_factory->MakeWindowAssociation(m_window, DXGI_MWA_NO_ALT_ENTER);
#endif
                const bool fine = made && ok(chain->QueryInterface(IID_PPV_ARGS(&m_swapchain)), "swap chain");
                release(chain);
                return fine;
            }

            // The samplers Direct3D 11's device has, and the shadow map.
            bool createState()
            {
                D3D12_SAMPLER_DESC sampler = {};
                sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
                sampler.MaxLOD = D3D12_FLOAT32_MAX;
                m_linear = samplerOf(sampler);
                sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
                m_nearest = samplerOf(sampler);
                // Read as it is, and compared in the shader.
                sampler.MaxLOD = 0;
                m_shadowSampler = samplerOf(sampler);
                D3D12_SAMPLER_DESC wrap = {};
                wrap.Filter = D3D12_FILTER_ANISOTROPIC;
                wrap.MaxAnisotropy = 8;
                wrap.AddressU = wrap.AddressV = wrap.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                wrap.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
                wrap.MaxLOD = D3D12_FLOAT32_MAX;
                m_wrap = samplerOf(wrap);
                for (u32& s : m_sampler)
                {
                    s = m_linear;
                }
                if (m_wrap == kNone || m_shadowSampler == kNone)
                {
                    return false;
                }
                D3D12_RESOURCE_DESC map = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_TYPELESS, kShadowSize, kShadowSize, 1);
                map.DepthOrArraySize = kShadowLayers;
                map.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                if (!makeImage(m_shadowMap, map, D3D12_RESOURCE_STATE_DEPTH_WRITE))
                {
                    return false;
                }
                for (u32 i = 0; i < kShadowLayers; i++)
                {
                    D3D12_DEPTH_STENCIL_VIEW_DESC target = {};
                    target.Format = DXGI_FORMAT_D32_FLOAT;
                    target.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
                    target.Texture2DArray.FirstArraySlice = i;
                    target.Texture2DArray.ArraySize = 1;
                    m_shadowDsv[i] = m_dsvHeap.take();
                    m_device->CreateDepthStencilView(m_shadowMap.resource, &target, m_dsvHeap.cpu(m_shadowDsv[i]));
                }
                D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
                view.Format = DXGI_FORMAT_R32_FLOAT;
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                view.Texture2DArray.MipLevels = 1;
                view.Texture2DArray.ArraySize = kShadowLayers;
                m_shadowSrv = m_srvHeap.take();
                m_device->CreateShaderResourceView(m_shadowMap.resource, &view, m_srvHeap.cpu(m_shadowSrv));
                return true;
            }

            void windowSize(u32& width, u32& height)
            {
#if defined(NX_UWP)
                m_window->size(m_window->user, width, height);
#else
                RECT rect = {};
                GetClientRect(m_window, &rect);
                width = static_cast<u32>(rect.right);
                height = static_cast<u32>(rect.bottom);
#endif
            }

            // False when the window has no area.
            bool resize()
            {
                u32 width = 0, height = 0;
                windowSize(width, height);
                if (width == 0 || height == 0)
                {
                    return false;
                }
                if (width == m_width && height == m_height && m_color.resource && m_hdr10 == m_hdr10Wanted)
                {
                    return true;
                }
                waitIdle();
                collectAll();
                releaseTargets();
                for (ID3D12Resource*& b : m_backBuffers)
                {
                    release(b);
                }
                m_hdr10 = m_hdr10Wanted;
                if (!ok(m_swapchain->ResizeBuffers(kFrames, width, height, m_hdr10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, 0), "resize") || !screenColours())
                {
                    return false;
                }
                for (u32 i = 0; i < kFrames; i++)
                {
                    if (!ok(m_swapchain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])), "back buffer"))
                    {
                        return false;
                    }
                    // Drawn into as the HDR display wants it.
                    m_backRtv[i] = m_backRtv[i] == kNone ? m_rtvHeap.take() : m_backRtv[i];
                    if (m_hdr10 && m_backRtv[i] != kNone)
                    {
                        m_device->CreateRenderTargetView(m_backBuffers[i], nullptr, m_rtvHeap.cpu(m_backRtv[i]));
                    }
                }
                m_width = width;
                m_height = height;
                D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, screenFormat(), width, height, 1);
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                // Read by effects too.
                D3D12_RESOURCE_DESC depth = desc;
                depth.Format = DXGI_FORMAT_R24G8_TYPELESS;
                depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                if (!makeImage(m_color, desc, D3D12_RESOURCE_STATE_RENDER_TARGET) || !makeImage(m_depth, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE))
                {
                    return false;
                }
                m_colorRtv = m_rtvHeap.take();
                m_depthDsv = m_dsvHeap.take();
                m_depthSrv = m_srvHeap.take();
                m_device->CreateRenderTargetView(m_color.resource, nullptr, m_rtvHeap.cpu(m_colorRtv));
                D3D12_DEPTH_STENCIL_VIEW_DESC write = {};
                write.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                write.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                m_device->CreateDepthStencilView(m_depth.resource, &write, m_dsvHeap.cpu(m_depthDsv));
                D3D12_SHADER_RESOURCE_VIEW_DESC read = {};
                read.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                read.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                read.Texture2D.MipLevels = 1;
                m_device->CreateShaderResourceView(m_depth.resource, &read, m_srvHeap.cpu(m_depthSrv));
                return true;
            }

            void releaseTargets()
            {
                freeSmooth(m_smooths[0], false);
                freeSmooth(m_smooths[1], false);
                freeTarget(m_copy);
                for (Target& b : m_blurs)
                {
                    freeTarget(b);
                }
                freeTarget(m_work);
                freeTarget(m_meter);
                freeTarget(m_hdr);
                m_copyTried = m_workTried = m_metered = false;
                release(m_color.resource);
                release(m_depth.resource);
                m_rtvHeap.give(m_colorRtv);
                m_dsvHeap.give(m_depthDsv);
                srvGiven(m_depthSrv);
                m_colorRtv = m_depthDsv = m_depthSrv = kNone;
            }

            // --- Resources ---

            static D3D12_RESOURCE_DESC textureDesc(D3D12_RESOURCE_DIMENSION dimension, DXGI_FORMAT format, u32 width, u32 height, u32 mips)
            {
                D3D12_RESOURCE_DESC desc = {};
                desc.Dimension = dimension;
                desc.Width = width;
                desc.Height = height;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = static_cast<UINT16>(mips);
                desc.Format = format;
                desc.SampleDesc.Count = 1;
                return desc;
            }

            bool makeImage(Image& image, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state)
            {
                D3D12_HEAP_PROPERTIES heap = {};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                image.state = state;
                return ok(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&image.resource)), "picture");
            }

            // A buffer the CPU writes and the GPU reads, across the bus: for what changes, and to fill others from.
            ID3D12Resource* uploadBuffer(size_t bytes, const void* data)
            {
                D3D12_HEAP_PROPERTIES heap = {};
                heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                D3D12_RESOURCE_DESC desc = {};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = bytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                ID3D12Resource* buffer = nullptr;
                if (!ok(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer)), "buffer"))
                {
                    return nullptr;
                }
                if (data)
                {
                    write(buffer, 0, data, bytes);
                }
                return buffer;
            }

            // A buffer in the GPU's own memory, for what doesn't change: drawn from without crossing the bus each time, as an
            // upload buffer is. Filled once: in a frame, from that frame's upload buffer while it keeps half its room for the
            // rest of the frame (as textures are), so that meshes made every frame cost no more than one buffer each;
            // otherwise from an upload buffer of its own, let go when the copy is done: in this frame's commands, or
            // (between frames) in the next frame's, before anything is drawn.
            ID3D12Resource* staticBuffer(size_t bytes, const void* data, size_t dataBytes)
            {
                D3D12_HEAP_PROPERTIES heap = {};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC desc = {};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = bytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                // Made in the common state, as buffers always are, whatever is asked.
                ID3D12Resource* buffer = nullptr;
                if (!ok(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffer)), "buffer"))
                {
                    return nullptr;
                }
                if (m_inFrame)
                {
                    Frame& f = m_frames[m_frame];
                    const size_t start = (f.used + 15) / 16 * 16;
                    D3D12_GPU_VIRTUAL_ADDRESS at = 0;
                    u8* room = nullptr;
                    if (bytes <= kUploadBytes / 2 && start + bytes <= kUploadBytes / 2 && (room = ring(bytes, 16, at)) != nullptr)
                    {
                        memcpy(room, data, dataBytes);
                        copyBuffer(buffer, f.upload, bytes, start);
                        return buffer;
                    }
                }
                ID3D12Resource* staging = uploadBuffer(bytes, nullptr);
                if (staging == nullptr)
                {
                    release(buffer);
                    return nullptr;
                }
                write(staging, 0, data, dataBytes);
                if (m_inFrame)
                {
                    copyBuffer(buffer, staging, bytes);
                    throwAway(staging);
                }
                else
                {
                    m_filling.push_back({ buffer, staging, bytes });
                }
                return buffer;
            }

            // A buffer filled, and then read as anything is: vertices, indices, rays' structures and views. In the lists
            // after this one it is common again, as buffers always are, and goes to whichever of those it is read as.
            void copyBuffer(ID3D12Resource* buffer, ID3D12Resource* staging, size_t bytes, size_t from = 0)
            {
                barriers();
                m_cmd->CopyBufferRegion(buffer, 0, staging, from, bytes);   // from common, it becomes a copy's destination
                Image image;
                image.resource = buffer;
                image.state = D3D12_RESOURCE_STATE_COPY_DEST;
                transition(image, D3D12_RESOURCE_STATE_GENERIC_READ);
                barriers();
            }

            // One thrown away before the frame that would fill it: it never is, and its upload buffer goes now.
            void unfill(ID3D12Resource* buffer)
            {
                for (size_t i = 0; buffer && i < m_filling.size(); i++)
                {
                    if (m_filling[i].buffer == buffer)
                    {
                        release(m_filling[i].staging);
                        m_filling[i] = m_filling.back();
                        m_filling.pop_back();
                        return;
                    }
                }
            }

            static void write(ID3D12Resource* buffer, size_t at, const void* data, size_t bytes)
            {
                u8* mapped = nullptr;
                const D3D12_RANGE none = { 0, 0 };
                if (SUCCEEDED(buffer->Map(0, &none, reinterpret_cast<void**>(&mapped))))
                {
                    memcpy(mapped + at, data, bytes);
                    buffer->Unmap(0, nullptr);
                }
            }

            bool makeSrv(TextureSlot& t)
            {
                t.srv = m_srvHeap.take();
                if (t.srv == kNone)
                {
                    return false;
                }
                m_device->CreateShaderResourceView(t.image.resource, nullptr, m_srvHeap.cpu(t.srv));
                return true;
            }

            Texture addTexture(TextureSlot& t)
            {
                const Texture handle = m_textures.add(t);
                if (!handle)
                {
                    freeTexture(t);
                    return {};
                }
                m_textureBytes += t.info.bytes;
                return handle;
            }

            void freeTexture(TextureSlot& t)
            {
                throwAway(t.image.resource);
                throwAway(t.depth.resource);
                srvGiven(t.srv);
                m_rtvHeap.give(t.rtv);
                m_dsvHeap.give(t.dsv);
                t = TextureSlot();
            }

            // Each level's (or slice's) pixels, packed, into a picture: by way of a buffer, in this frame's commands or
            // in commands of their own, run at once.
            bool fill(Image& image, const u8* const* levels, u32 count)
            {
                const D3D12_RESOURCE_DESC desc = image.resource->GetDesc();
                std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> places(count);
                std::vector<UINT> rows(count);
                std::vector<UINT64> rowBytes(count);
                UINT64 total = 0;
                m_device->GetCopyableFootprints(&desc, 0, count, 0, places.data(), rows.data(), rowBytes.data(), &total);
                // In a frame, by way of its upload buffer, while that keeps half its room for the rest of the frame;
                // otherwise a buffer of its own.
                ID3D12Resource* staging = nullptr;
                ID3D12Resource* source = nullptr;
                UINT64 base = 0;
                u8* mapped = nullptr;
                if (m_inFrame)
                {
                    Frame& f = m_frames[m_frame];
                    const size_t align = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
                    const size_t start = (f.used + align - 1) / align * align;
                    D3D12_GPU_VIRTUAL_ADDRESS at = 0;
                    if (total <= kUploadBytes / 2 && start + static_cast<size_t>(total) <= kUploadBytes / 2 &&
                        (mapped = ring(static_cast<size_t>(total), align, at)) != nullptr)
                    {
                        source = f.upload;
                        base = start;
                    }
                }
                if (mapped == nullptr)
                {
                    staging = uploadBuffer(static_cast<size_t>(total), nullptr);
                    if (staging == nullptr)
                    {
                        return false;
                    }
                    if (FAILED(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped))))
                    {
                        release(staging);
                        return false;
                    }
                    source = staging;
                }
                for (u32 i = 0; i < count; i++)
                {
                    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& p = places[i];
                    const size_t row = static_cast<size_t>(rowBytes[i]);
                    for (u32 z = 0; z < p.Footprint.Depth; z++)
                    {
                        for (u32 y = 0; y < rows[i]; y++)
                        {
                            memcpy(mapped + p.Offset + (static_cast<size_t>(z) * rows[i] + y) * p.Footprint.RowPitch, levels[i] + (static_cast<size_t>(z) * rows[i] + y) * row, row);
                        }
                    }
                }
                if (staging)
                {
                    staging->Unmap(0, nullptr);
                }
                const bool once = open();
                transition(image, D3D12_RESOURCE_STATE_COPY_DEST);
                barriers();
                for (u32 i = 0; i < count; i++)
                {
                    D3D12_TEXTURE_COPY_LOCATION to = {};
                    to.pResource = image.resource;
                    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    to.SubresourceIndex = i;
                    D3D12_TEXTURE_COPY_LOCATION from = {};
                    from.pResource = source;
                    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    from.PlacedFootprint = places[i];
                    from.PlacedFootprint.Offset += base;
                    m_cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                }
                transition(image, kRead);
                barriers();
                if (once)
                {
                    const bool fine = closeOnce();
                    release(staging);
                    return fine;
                }
                throwAway(staging);
                return true;
            }

            // A picture's pixels, top row first, read back after what has been drawn so far.
            bool readBack(Image& image, u32 width, u32 height, u8* pixels)
            {
                const D3D12_RESOURCE_DESC desc = image.resource->GetDesc();
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT place = {};
                UINT64 total = 0;
                m_device->GetCopyableFootprints(&desc, 0, 1, 0, &place, nullptr, nullptr, &total);
                D3D12_HEAP_PROPERTIES heap = {};
                heap.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC buffer = {};
                buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                buffer.Width = total;
                buffer.Height = 1;
                buffer.DepthOrArraySize = 1;
                buffer.MipLevels = 1;
                buffer.SampleDesc.Count = 1;
                buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                ID3D12Resource* read = nullptr;
                if (!ok(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&read)), "read back"))
                {
                    return false;
                }
                const bool once = open();
                const D3D12_RESOURCE_STATES was = image.state;
                transition(image, D3D12_RESOURCE_STATE_COPY_SOURCE);
                barriers();
                D3D12_TEXTURE_COPY_LOCATION to = {};
                to.pResource = read;
                to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint = place;
                D3D12_TEXTURE_COPY_LOCATION from = {};
                from.pResource = image.resource;
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                m_cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                transition(image, was);
                barriers();
                const bool fine = once ? closeOnce() : flush();
                u8* mapped = nullptr;
                if (fine && SUCCEEDED(read->Map(0, nullptr, reinterpret_cast<void**>(&mapped))))
                {
                    for (u32 y = 0; y < height; y++)
                    {
                        const u8* row = mapped + place.Offset + static_cast<size_t>(y) * place.Footprint.RowPitch;
                        if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
                        {
                            halvesToRgba8(reinterpret_cast<const u16*>(row), pixels + static_cast<size_t>(y) * width * 4, width * 4);
                        }
                        else
                        {
                            memcpy(pixels + static_cast<size_t>(y) * width * 4, row, static_cast<size_t>(width) * 4);
                        }
                    }
                    read->Unmap(0, nullptr);
                }
                release(read);
                return fine && mapped;
            }

            // A picture for passes, see-through black.
            bool makeTarget(Target& t, DXGI_FORMAT format, u32 width, u32 height)
            {
                D3D12_RESOURCE_DESC desc = textureDesc(D3D12_RESOURCE_DIMENSION_TEXTURE2D, format, width, height, 1);
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                if (!makeImage(t.image, desc, D3D12_RESOURCE_STATE_RENDER_TARGET))
                {
                    return false;
                }
                t.format = format;
                t.width = width;
                t.height = height;
                t.srv = m_srvHeap.take();
                t.rtv = m_rtvHeap.take();
                if (t.srv == kNone || t.rtv == kNone)
                {
                    freeTarget(t);
                    return false;
                }
                m_device->CreateShaderResourceView(t.image.resource, nullptr, m_srvHeap.cpu(t.srv));
                m_device->CreateRenderTargetView(t.image.resource, nullptr, m_rtvHeap.cpu(t.rtv));
                const bool once = open();
                transition(t.image, D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers();
                const float none[4] = {};
                m_cmd->ClearRenderTargetView(m_rtvHeap.cpu(t.rtv), none, 0, nullptr);
                return !once || closeOnce();
            }

            void freeTarget(Target& t)
            {
                throwAway(t.image.resource);
                srvGiven(t.srv);
                m_rtvHeap.give(t.rtv);
                t = Target();
            }

            void freeSmooth(Smooth& m, bool later)
            {
                if (later)
                {
                    throwAway(m.color.resource);
                    throwAway(m.depth.resource);
                }
                else
                {
                    release(m.color.resource);
                    release(m.depth.resource);
                }
                m_rtvHeap.give(m.rtv);
                m_dsvHeap.give(m.dsv);
                m = Smooth();
            }

            template <typename T>
            void throwAway(T*& object)
            {
                if (object)
                {
                    // Kept until the frames that may use it are done: see RetireQueue.
                    m_garbage.add(object, m_frame, m_inFrame);
                    object = nullptr;
                }
            }

            // What the frame in that slot threw away, now that its fence is done.
            void collect(u32 slot)
            {
                m_garbage.collect(slot, [](IUnknown* o) { o->Release(); });
            }

            void collectAll()
            {
                m_garbage.collectAll([](IUnknown* o) { o->Release(); });
            }

            // --- Rays ---

            void rawView(ID3D12Resource* buffer, D3D12_CPU_DESCRIPTOR_HANDLE at)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
                view.Format = DXGI_FORMAT_R32_TYPELESS;
                view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                view.Buffer.NumElements = static_cast<UINT>(buffer->GetDesc().Width / 4);
                view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
                m_device->CreateShaderResourceView(buffer, &view, at);
            }

            // A buffer on the GPU for structures and for building them, read and written there.
            ID3D12Resource* gpuBuffer(UINT64 bytes, D3D12_RESOURCE_STATES state)
            {
                D3D12_HEAP_PROPERTIES heap = {};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC desc = {};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = bytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                ID3D12Resource* buffer = nullptr;
                return ok(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer)), "rays' buffer") ? buffer : nullptr;
            }

            // Room to build in, at least so much.
            bool scratch(UINT64 bytes)
            {
                if (m_scratchSize >= bytes)
                {
                    return true;
                }
                throwAway(m_scratch);
                UINT64 size = 1u << 20;
                while (size < bytes)
                {
                    size *= 2;
                }
                m_scratch = gpuBuffer(size, D3D12_RESOURCE_STATE_COMMON);   // used as unordered access from there, as buffers are
                m_scratchSize = m_scratch ? size : 0;
                return m_scratch != nullptr;
            }

            void builtBarrier()
            {
                D3D12_RESOURCE_BARRIER b = {};
                b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                m_list4->ResourceBarrier(1, &b);
            }

            // Meshes' triangles, each in a structure of its own, each with room of its own to build in.
            bool buildMeshes(const std::vector<u32>& which)
            {
                if (which.empty())
                {
                    return true;
                }
                const UINT64 align = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
                std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometries(which.size());
                std::vector<D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC> builds(which.size());
                UINT64 scratchBytes = 0;
                for (size_t k = 0; k < which.size(); k++)
                {
                    Blas& b = m_blas[which[k]];
                    const MeshSlot& m = *m_meshes.get(b.mesh);
                    D3D12_RAYTRACING_GEOMETRY_DESC& g = geometries[k];
                    g = {};
                    g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                    g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                    g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                    g.Triangles.VertexCount = m.vertexCount;
                    g.Triangles.VertexBuffer.StartAddress = m.vertices->GetGPUVirtualAddress() + (m.dynamic ? static_cast<UINT64>(m.current) * m.vertexCount * sizeof(MeshVertex) : 0);
                    g.Triangles.VertexBuffer.StrideInBytes = sizeof(MeshVertex);
                    g.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
                    g.Triangles.IndexCount = b.count;
                    g.Triangles.IndexBuffer = m.indices->GetGPUVirtualAddress() + static_cast<UINT64>(b.first) * sizeof(u16);
                    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& in = builds[k].Inputs;
                    in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                    in.Flags = m.dynamic ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
                    in.NumDescs = 1;
                    in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                    in.pGeometryDescs = &g;
                    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
                    m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &sizes);
                    if (b.structure == nullptr || b.size < sizes.ResultDataMaxSizeInBytes)
                    {
                        throwAway(b.structure);
                        b.structure = gpuBuffer(sizes.ResultDataMaxSizeInBytes, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
                        b.size = b.structure ? sizes.ResultDataMaxSizeInBytes : 0;
                        if (b.structure == nullptr)
                        {
                            return false;
                        }
                    }
                    builds[k].DestAccelerationStructureData = b.structure->GetGPUVirtualAddress();
                    builds[k].ScratchAccelerationStructureData = scratchBytes;   // made an address below
                    scratchBytes += (sizes.ScratchDataSizeInBytes + align - 1) / align * align;
                }
                if (!scratch(scratchBytes))
                {
                    return false;
                }
                for (size_t k = 0; k < which.size(); k++)
                {
                    builds[k].Inputs.pGeometryDescs = &geometries[k];
                    builds[k].ScratchAccelerationStructureData += m_scratch->GetGPUVirtualAddress();
                    m_list4->BuildRaytracingAccelerationStructure(&builds[k], 0, nullptr);
                }
                builtBarrier();
                for (u32 w : which)
                {
                    m_blas[w].built = true;
                }
                return true;
            }

            // This frame's scene: so many things placed, from instances in its upload buffer.
            bool buildScene(Frame& f, D3D12_GPU_VIRTUAL_ADDRESS instances, u32 placed)
            {
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build = {};
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& in = build.Inputs;
                in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
                in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
                in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                // Room for as many as there can be, so that it is made once.
                in.NumDescs = kRayThings;
                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
                m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &sizes);
                if (f.scene == nullptr)
                {
                    f.scene = gpuBuffer(sizes.ResultDataMaxSizeInBytes, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
                }
                if (f.scene == nullptr || !scratch(sizes.ScratchDataSizeInBytes))
                {
                    return false;
                }
                in.NumDescs = placed;
                in.InstanceDescs = instances;
                build.DestAccelerationStructureData = f.scene->GetGPUVirtualAddress();
                build.ScratchAccelerationStructureData = m_scratch->GetGPUVirtualAddress();
                m_list4->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
                builtBarrier();
                return true;
            }

            // --- Commands ---

            UINT64 signal()
            {
                m_queue->Signal(m_fence, ++m_fenceValue);
                return m_fenceValue;
            }

            void wait(UINT64 value)
            {
                if (value && m_fence->GetCompletedValue() < value)
                {
                    m_fence->SetEventOnCompletion(value, m_event);
                    WaitForSingleObject(m_event, INFINITE);
                }
            }

            void waitIdle()
            {
                // Not when the queue or fence couldn't be made: there is nothing to wait for, and the device is given up.
                if (m_queue && m_fence)
                {
                    wait(signal());
                }
            }

            // A failure that may be the device going (a reset, a driver update, the GPU switched): if it has, it is said
            // once, with why, and no frame is begun again.
            void noteLost(HRESULT result)
            {
                if (m_lost)
                {
                    return;
                }
                const HRESULT reason = m_device->GetDeviceRemovedReason();
                if (result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET || FAILED(reason))
                {
                    m_lost = true;
                    NX_ERROR("d3d12: the device was lost (0x%08lx, reason 0x%08lx); nothing more is drawn",
                             static_cast<unsigned long>(result), static_cast<unsigned long>(reason));
                }
            }

            // Commands to record into: this frame's, or (outside one) commands of their own, run by closeOnce. True for
            // the latter.
            bool open()
            {
                if (m_inFrame)
                {
                    return false;
                }
                m_onceAllocator->Reset();
                m_onceList->Reset(m_onceAllocator, nullptr);
                m_cmd = m_onceList;
                return true;
            }

            bool closeOnce()
            {
                barriers();
                const bool fine = SUCCEEDED(m_onceList->Close());
                ID3D12CommandList* lists[1] = { m_onceList };
                m_queue->ExecuteCommandLists(1, lists);
                waitIdle();
                m_cmd = nullptr;
                return fine;
            }

            // What this frame has drawn so far, run and waited for; then it goes on.
            bool flush()
            {
                barriers();
                const bool fine = SUCCEEDED(m_list->Close());
                ID3D12CommandList* lists[1] = { m_list };
                m_queue->ExecuteCommandLists(1, lists);
                waitIdle();
                Frame& f = m_frames[m_frame];
                const bool again = SUCCEEDED(f.allocator->Reset()) && SUCCEEDED(m_list->Reset(f.allocator, nullptr));
                m_cmd = m_list;
                startList();
                return fine && again;
            }

            // Fresh commands know nothing: the heaps, the root signature, and everything bound, again.
            void startList()
            {
                ID3D12DescriptorHeap* heaps[2] = { m_ring.heap, m_samplerTables.heap };
                m_cmd->SetDescriptorHeaps(2, heaps);
                m_cmd->SetGraphicsRootSignature(m_root);
                m_boundPipeline = nullptr;
                m_srvDirty = m_samplerDirty = m_cbDirty = m_outDirty = m_viewportDirty = m_clustersDirty = true;
                m_boundTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
                m_boundStencilRef = kNone;
                m_rayRootDirty = true;
            }

            void transition(Image& image, D3D12_RESOURCE_STATES to)
            {
                if (image.resource == nullptr || image.state == to)
                {
                    return;
                }
                // One not yet made for it goes straight to where it is wanted now, or (back where it was) goes.
                for (size_t i = 0; i < m_barriers.size(); i++)
                {
                    D3D12_RESOURCE_TRANSITION_BARRIER& t = m_barriers[i].Transition;
                    if (t.pResource == image.resource)
                    {
                        t.StateAfter = to;
                        image.state = to;
                        if (t.StateBefore == to)
                        {
                            m_barriers.erase(m_barriers.begin() + static_cast<std::ptrdiff_t>(i));
                        }
                        return;
                    }
                }
                D3D12_RESOURCE_BARRIER b = {};
                b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                b.Transition.pResource = image.resource;
                b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                b.Transition.StateBefore = image.state;
                b.Transition.StateAfter = to;
                m_barriers.push_back(b);
                image.state = to;
            }

            void barriers()
            {
                if (!m_barriers.empty())
                {
                    m_cmd->ResourceBarrier(static_cast<UINT>(m_barriers.size()), m_barriers.data());
                    m_barriers.clear();
                }
            }

            // Room in this frame's upload buffer: where the CPU writes it, and its address for the GPU.
            u8* ring(size_t bytes, size_t align, D3D12_GPU_VIRTUAL_ADDRESS& at)
            {
                Frame& f = m_frames[m_frame];
                const size_t start = (f.used + align - 1) / align * align;
                if (start + bytes > kUploadBytes)
                {
                    NX_WARN("d3d12: more drawn in a frame than there is room for");
                    return nullptr;
                }
                f.used = start + bytes;
                at = f.upload->GetGPUVirtualAddress() + start;
                return f.mapped + start;
            }

            D3D12_GPU_VIRTUAL_ADDRESS constants(const void* data, size_t bytes)
            {
                D3D12_GPU_VIRTUAL_ADDRESS at = 0;
                if (u8* room = ring((bytes + 255) & ~static_cast<size_t>(255), 256, at))
                {
                    memcpy(room, data, bytes);
                    return at;
                }
                // No room left in the frame's ring: 0, and what would be drawn with it is not, as on Vulkan and Metal.
                return 0;
            }

            // --- What is bound, as Direct3D 11 has it ---

            // Only a change makes the table be copied again for the next draw. A view given back to the heap and made again
            // in the same place changes nothing here, so whatever gives one back marks the table as changed (srvGiven).
            void bindView(u32 slot, D3D12_CPU_DESCRIPTOR_HANDLE handle, Image* image, bool depth)
            {
                Bound& b = m_srv[slot];
                if (b.handle.ptr != handle.ptr || b.image != image || b.depth != depth)
                {
                    b.handle = handle;
                    b.image = image;
                    b.depth = depth;
                    m_srvDirty = true;
                }
            }

            void bind(u32 slot, TextureSlot& t) { bindView(slot, m_srvHeap.cpu(t.srv), &t.image, false); }
            void bindTarget(u32 slot, Target& t) { bindView(slot, m_srvHeap.cpu(t.srv), &t.image, false); }
            void unbind(u32 slot) { bindView(slot, m_srvHeap.cpu(m_nothing[slot]), nullptr, false); }

            void srvGiven(u32 srv)
            {
                m_srvHeap.give(srv);
                m_srvDirty = true;
            }

            u32 samplerOf(const D3D12_SAMPLER_DESC& desc)
            {
                for (u32 i = 0; i < m_samplerDescs.size(); i++)
                {
                    if (memcmp(&m_samplerDescs[i], &desc, sizeof(desc)) == 0)
                    {
                        return i;
                    }
                }
                const u32 i = m_samplerHeap.take();
                if (i == kNone)
                {
                    return m_linear;
                }
                m_device->CreateSampler(&desc, m_samplerHeap.cpu(i));
                if (m_samplerDescs.size() <= i)
                {
                    m_samplerDescs.resize(i + 1);
                }
                m_samplerDescs[i] = desc;
                return i;
            }

            // How a texture is read: as usual, unless it has asked otherwise.
            u32 sampling(const TextureSlot& t, bool nearest, bool repeat, u32 usual)
            {
                if (t.wrap == Wrap::Usual && t.anisotropy == 0)
                {
                    return usual;
                }
                const Wrap wrap = wrapOf(t.wrap, repeat);
                const u32 level = nearest ? 0 : slantLevel(t.anisotropy ? t.anisotropy : repeat ? 8 : 1);
                D3D12_SAMPLER_DESC desc = {};
                desc.Filter = nearest ? D3D12_FILTER_MIN_MAG_MIP_POINT : level ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                desc.MaxAnisotropy = 1u << level;
                const D3D12_TEXTURE_ADDRESS_MODE address = wrap == Wrap::Repeat ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : wrap == Wrap::Mirror ? D3D12_TEXTURE_ADDRESS_MODE_MIRROR : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                desc.AddressU = desc.AddressV = desc.AddressW = address;
                desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
                desc.MaxLOD = D3D12_FLOAT32_MAX;
                return samplerOf(desc);
            }

            void setShaders(const void* vs, size_t vsSize, const void* ps, size_t psSize)
            {
                m_state.vs = vs;
                m_state.vsSize = static_cast<u32>(vsSize);
                m_state.ps = ps;
                m_state.psSize = static_cast<u32>(psSize);
                m_state.hs = m_state.ds = nullptr;
                m_state.hsSize = m_state.dsSize = 0;
            }

            void setTarget(Image* color, D3D12_CPU_DESCRIPTOR_HANDLE rtv, DXGI_FORMAT format, u32 samples, Image* depth, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
            {
                m_out = {};
                m_out.count = 1;
                m_out.rt[0] = color;
                m_out.rtv[0] = rtv;
                m_out.formats[0] = format;
                m_out.samples = samples;
                m_out.ds = depth;
                m_out.dsv = dsv;
                m_out.depthFormat = depth ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
                m_outDirty = true;
            }

            void setViewport(float x, float y, float width, float height)
            {
                m_viewport = { x, y, width, height, 0, 1 };
                m_viewportDirty = true;
            }

            void setFullScissor(u32 width, u32 height)
            {
                m_scissor = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
                m_viewportDirty = true;
            }

            void setScissor(const Scissor& s)
            {
                const ClipRect c = clampScissor(s, m_width, m_height);
                m_scissor = { c.x, c.y, c.x + c.width, c.y + c.height };
                m_viewportDirty = true;
            }

            // What drawing goes into, in the state for it.
            void prepareTargets()
            {
                for (u32 i = 0; i < m_out.count; i++)
                {
                    transition(*m_out.rt[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
                }
                if (m_out.ds)
                {
                    transition(*m_out.ds, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                }
                barriers();
                if (m_outDirty)
                {
                    m_cmd->OMSetRenderTargets(m_out.count, m_out.rtv, FALSE, m_out.ds ? &m_out.dsv : nullptr);
                    m_outDirty = false;
                }
            }

            // Everything for a draw: barriers, the pipeline object, the targets, the tables. False if it can't be made.
            bool prepare()
            {
                if (m_samplerDirty && m_inFrame && m_tablesUsed + kSamplers > m_samplerTables.size && tableOf(samplerKey()) == kNone)
                {
                    // Every table of samplers is taken, and this set has none: what is drawn so far is run and waited for,
                    // so no table is read any more, and they are made again from the start. Before anything is bound for
                    // this draw, as fresh commands know nothing.
                    const bool fine = flush();
                    m_tables.clear();
                    m_tablesUsed = 0;
                    if (!fine)
                    {
                        NX_ERROR("d3d12: running what was drawn, to make room for samplers, failed");
                        return false;
                    }
                }
                for (Bound& b : m_srv)
                {
                    if (b.image)
                    {
                        transition(*b.image, b.depth ? kDepthRead : kRead);
                    }
                }
                if (m_clusters.image)
                {
                    transition(*m_clusters.image, kRead);
                }
                prepareTargets();
                // The pipeline object.
                m_state.targets = static_cast<u8>(m_out.count);
                m_state.formats[0] = m_out.formats[0];
                m_state.formats[1] = m_out.formats[1];
                m_state.depthFormat = m_out.ds ? m_out.depthFormat : DXGI_FORMAT_UNKNOWN;
                m_state.samples = static_cast<u8>(m_out.samples);
                m_state.topology = static_cast<u8>(m_topology == D3D_PRIMITIVE_TOPOLOGY_LINELIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : m_topology == D3D_PRIMITIVE_TOPOLOGY_POINTLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT :
                                                   m_topology == D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
                ID3D12PipelineState* pipeline = pipelineFor(m_state);
                if (pipeline == nullptr)
                {
                    return false;
                }
                if (pipeline != m_boundPipeline)
                {
                    m_cmd->SetPipelineState(pipeline);
                    m_boundPipeline = pipeline;
                }
                if (m_viewportDirty)
                {
                    m_cmd->RSSetViewports(1, &m_viewport);
                    m_cmd->RSSetScissorRects(1, &m_scissor);
                    m_viewportDirty = false;
                }
                if (m_topology != m_boundTopology)
                {
                    m_cmd->IASetPrimitiveTopology(m_topology);
                    m_boundTopology = m_topology;
                }
                if (m_stencilRef != m_boundStencilRef)
                {
                    m_cmd->OMSetStencilRef(m_stencilRef);
                    m_boundStencilRef = m_stencilRef;
                }
                if (m_cbDirty)
                {
                    const D3D12_GPU_VIRTUAL_ADDRESS blocks[kCbs] = { m_mode == Mode::Flat ? m_flatCb : m_viewCb, m_objectCb, m_fieldCb, m_effectCb, m_swarmCb };
                    for (u32 i = 0; i < kCbs; i++)
                    {
                        if (blocks[i] == 0)
                        {
                            return false;   // its values didn't fit in the frame's ring
                        }
                    }
                    for (u32 i = 0; i < kCbs; i++)
                    {
                        m_cmd->SetGraphicsRootConstantBufferView(i, blocks[i]);
                    }
                    m_cbDirty = false;
                }
                if (m_srvDirty)
                {
                    if (m_ringUsed + kSrvs > kRingDescriptors)
                    {
                        NX_WARN("d3d12: more pictures bound in a frame than there is room for");
                        return false;
                    }
                    const u32 at = m_frame * kRingDescriptors + m_ringUsed;
                    m_ringUsed += kSrvs;
                    for (u32 i = 0; i < kSrvs; i++)
                    {
                        m_device->CopyDescriptorsSimple(1, m_ring.cpu(at + i), m_srv[i].handle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    }
                    m_cmd->SetGraphicsRootDescriptorTable(kCbs, m_ring.gpu(at));
                    m_srvDirty = false;
                }
                if (m_clustersDirty)
                {
                    if (m_ringUsed + 1 > kRingDescriptors)
                    {
                        return false;
                    }
                    const u32 at = m_frame * kRingDescriptors + m_ringUsed++;
                    m_device->CopyDescriptorsSimple(1, m_ring.cpu(at), m_clusters.handle.ptr ? m_clusters.handle : m_srvHeap.cpu(m_nothing[0]), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    m_cmd->SetGraphicsRootDescriptorTable(kClusters, m_ring.gpu(at));
                    m_clustersDirty = false;
                }
                if (m_samplerDirty)
                {
                    const u32 at = samplerTable();
                    if (at == kNone)
                    {
                        return false;
                    }
                    m_cmd->SetGraphicsRootDescriptorTable(kCbs + 1, m_samplerTables.gpu(at));
                    m_samplerDirty = false;
                }
                const Frame& f = m_frames[m_frame];
                if (m_rayRootDirty && f.traced && (m_state.ps == shaders12::meshRaysPs || m_state.ps == shaders12::fieldRaysPs))
                {
                    m_cmd->SetGraphicsRootShaderResourceView(kRays, f.scene->GetGPUVirtualAddress());
                    m_cmd->SetGraphicsRootShaderResourceView(kRays + 1, f.records);
                    m_cmd->SetGraphicsRootDescriptorTable(kRays + 2, m_ring.gpu(f.buffers));
                    m_rayRootDirty = false;
                }
                return true;
            }

            // The seven samplers bound now, as one number.
            u64 samplerKey() const
            {
                u64 key = 0;
                for (u32 s : m_sampler)
                {
                    key = key * 257 + s + 1;
                }
                return key;
            }

            // Where the table for a set of samplers is, if it has been made.
            u32 tableOf(u64 key) const
            {
                for (const auto& t : m_tables)
                {
                    if (t.first == key)
                    {
                        return t.second;
                    }
                }
                return kNone;
            }

            // The seven samplers bound now, as a table: made once for each set of them, until all are taken (then
            // prepare starts them again).
            u32 samplerTable()
            {
                const u64 key = samplerKey();
                const u32 made = tableOf(key);
                if (made != kNone)
                {
                    return made;
                }
                if (m_tablesUsed + kSamplers > m_samplerTables.size)
                {
                    NX_ERROR("d3d12: too many sets of samplers");
                    return kNone;
                }
                const u32 at = m_tablesUsed;
                m_tablesUsed += kSamplers;
                for (u32 i = 0; i < kSamplers; i++)
                {
                    m_device->CopyDescriptorsSimple(1, m_samplerTables.cpu(at + i), m_samplerHeap.cpu(m_sampler[i]), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                }
                m_tables.push_back({ key, at });
                return at;
            }

            static u64 hashOf(const State& s)
            {
                const u8* bytes = reinterpret_cast<const u8*>(&s);
                u64 h = 1469598103934665603ull;
                for (size_t i = 0; i < sizeof(State); i++)
                {
                    h = (h ^ bytes[i]) * 1099511628211ull;
                }
                return h;
            }

            ID3D12PipelineState* pipelineFor(const State& s)
            {
                const u64 key = hashOf(s);
                for (const Cached& c : m_cache)
                {
                    if (c.key == key && memcmp(&c.state, &s, sizeof(State)) == 0)
                    {
                        return c.pipeline;
                    }
                }
                ID3D12PipelineState* made = makePipeline(s);
                if (made)
                {
                    m_cache.push_back({ key, s, made });
                }
                return made;
            }

            static D3D12_BLEND factor(BlendFactor f)
            {
                switch (f)
                {
                case BlendFactor::Zero: return D3D12_BLEND_ZERO;
                case BlendFactor::One: return D3D12_BLEND_ONE;
                case BlendFactor::SrcAlpha: return D3D12_BLEND_SRC_ALPHA;
                case BlendFactor::DestColor: return D3D12_BLEND_DEST_COLOR;
                case BlendFactor::InvSrcColor: return D3D12_BLEND_INV_SRC_COLOR;
                default: return D3D12_BLEND_INV_SRC_ALPHA;
                }
            }

            static D3D12_BLEND_OP operation(BlendOp o)
            {
                return o == BlendOp::ReverseSubtract ? D3D12_BLEND_OP_REV_SUBTRACT : o == BlendOp::Min ? D3D12_BLEND_OP_MIN : o == BlendOp::Max ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
            }

            ID3D12PipelineState* makePipeline(const State& s)
            {
                static const D3D12_INPUT_ELEMENT_DESC flat[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, x), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, r), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, u), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                };
                static const D3D12_INPUT_ELEMENT_DESC mesh[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, x), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, nx), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(MeshVertex, r), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshVertex, u), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
                    { "TINT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
                };
                static const D3D12_INPUT_ELEMENT_DESC fresh[] = {
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                };
                D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
                d.pRootSignature = m_root;
                d.VS = { s.vs, s.vsSize };
                d.PS = { s.ps, s.ps ? s.psSize : 0 };
                d.HS = { s.hs, s.hs ? s.hsSize : 0 };
                d.DS = { s.ds, s.ds ? s.dsSize : 0 };
                // Blending: Direct3D 11's for each Blend, or no colour at all (marking a mask).
                for (u32 i = 0; i < 2; i++)
                {
                    D3D12_RENDER_TARGET_BLEND_DESC& rt = d.BlendState.RenderTarget[i];
                    if (s.blend == kNoColor)
                    {
                        rt.RenderTargetWriteMask = 0;
                        rt.SrcBlend = rt.SrcBlendAlpha = D3D12_BLEND_ONE;
                        rt.DestBlend = rt.DestBlendAlpha = D3D12_BLEND_ZERO;
                        rt.BlendOp = rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                        rt.LogicOp = D3D12_LOGIC_OP_NOOP;
                        continue;
                    }
                    const Blend blend = static_cast<Blend>(s.blend);
                    const BlendSpec b = blendSpec(blend);
                    rt.BlendEnable = blend != Blend::None;
                    rt.SrcBlend = factor(b.src);
                    rt.DestBlend = factor(b.dst);
                    rt.BlendOp = operation(b.op);
                    rt.SrcBlendAlpha = factor(b.srcAlpha);
                    rt.DestBlendAlpha = factor(b.dstAlpha);
                    rt.BlendOpAlpha = operation(b.opAlpha);
                    rt.LogicOp = D3D12_LOGIC_OP_NOOP;
                    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                }
                d.SampleMask = 0xFFFFFFFFu;
                D3D12_RASTERIZER_DESC& r = d.RasterizerState;
                r.FillMode = s.raster == RasterLines ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
                r.CullMode = s.raster == RasterBack ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
                r.FrontCounterClockwise = TRUE;
                r.DepthClipEnable = s.raster == RasterShadow ? FALSE : TRUE;
                if (s.raster == RasterShadow)
                {
                    // Pushed away a little, so that a surface doesn't shade itself.
                    r.DepthBias = 60;
                    r.SlopeScaledDepthBias = 2.0f;
                }
                D3D12_DEPTH_STENCIL_DESC& z = d.DepthStencilState;
                z.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                z.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                z.FrontFace = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
                z.BackFace = z.FrontFace;
                switch (s.depth)
                {
                case DepthTest:
                    z.DepthEnable = TRUE;
                    z.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                    break;
                case DepthWrite:
                    z.DepthEnable = TRUE;
                    z.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                    z.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    break;
                case DepthAlways:
                    z.DepthEnable = TRUE;
                    z.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    break;
                case StencilWrite:
                case StencilInside:
                case StencilOutside:
                    z.StencilEnable = TRUE;
                    z.StencilReadMask = z.StencilWriteMask = 0xFF;
                    z.FrontFace.StencilPassOp = s.depth == StencilWrite ? D3D12_STENCIL_OP_REPLACE : D3D12_STENCIL_OP_KEEP;
                    z.FrontFace.StencilFunc = s.depth == StencilWrite ? D3D12_COMPARISON_FUNC_ALWAYS : s.depth == StencilInside ? D3D12_COMPARISON_FUNC_EQUAL : D3D12_COMPARISON_FUNC_NOT_EQUAL;
                    z.BackFace = z.FrontFace;
                    break;
                default:
                    break;
                }
                if (s.depthFormat == DXGI_FORMAT_UNKNOWN)
                {
                    z.DepthEnable = FALSE;
                    z.StencilEnable = FALSE;
                }
                switch (s.layout)
                {
                case LayoutFlat: d.InputLayout = { flat, 3 }; break;
                case LayoutMesh: d.InputLayout = { mesh, 4 }; break;
                case LayoutCopies: d.InputLayout = { mesh, 9 }; break;
                case LayoutFresh: d.InputLayout = { fresh, 2 }; break;
                default: break;
                }
                d.PrimitiveTopologyType = static_cast<D3D12_PRIMITIVE_TOPOLOGY_TYPE>(s.topology);
                d.NumRenderTargets = s.targets;
                d.RTVFormats[0] = s.formats[0];
                d.RTVFormats[1] = s.formats[1];
                d.DSVFormat = s.depthFormat;
                d.SampleDesc.Count = s.samples ? s.samples : 1;
                ID3D12PipelineState* p = nullptr;
                if (!ok(m_device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&p)), "pipeline"))
                {
                    return nullptr;
                }
                return p;
            }

            // Whatever a kind of drawing needs that isn't set for each draw.
            void use(Mode mode)
            {
                if (m_mode == mode)
                {
                    return;
                }
                m_mode = mode;
                m_cbDirty = true;
                if (mode == Mode::Shadow)
                {
                    const int split = m_shadowTile < 0 ? 1 : m_shadowSplit;
                    const float size = static_cast<float>(kShadowSize / split);
                    const float x = static_cast<float>((m_shadowTile < 0 ? 0 : m_shadowTile % split) * (kShadowSize / split));
                    const float y = static_cast<float>((m_shadowTile < 0 ? 0 : m_shadowTile / split) * (kShadowSize / split));
                    setViewport(x, y, size, size);
                    setFullScissor(kShadowSize, kShadowSize);
                }
                else if (mode != Mode::Flat && m_area.enabled)
                {
                    setViewport(static_cast<float>(m_area.x), static_cast<float>(m_area.y), static_cast<float>(m_area.width), static_cast<float>(m_area.height));
                    setFullScissor(m_width, m_height);
                }
                else
                {
                    setViewport(0, 0, static_cast<float>(m_width), static_cast<float>(m_height));
                    setFullScissor(m_width, m_height);
                }
                if (mode == Mode::Flat)
                {
                    m_state.layout = LayoutFlat;
                    return;
                }
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                m_state.layout = mode == Mode::Screen ? LayoutNone : LayoutMesh;
                if (mode == Mode::Shadow)
                {
                    m_state.raster = RasterShadow;
                    m_state.depth = DepthWrite;
                    m_state.blend = static_cast<u8>(Blend::None);
                }
                else
                {
                    m_state.raster = RasterNone;
                    bindView(1, m_srvHeap.cpu(m_shadowSrv), &m_shadowMap, false);
                    m_sampler[1] = m_shadowSampler;
                    m_samplerDirty = true;
                }
            }

            bool screenDraw()
            {
                m_state.layout = LayoutNone;
                m_state.raster = RasterNone;
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                if (!prepare())
                {
                    return false;
                }
                m_cmd->DrawInstanced(3, 1, 0, 0);
                m_current.draws++;
                return true;
            }

            ID3DBlob* compile(const std::string& source, const char* profile, char* error, size_t errorSize)
            {
                ID3DBlob* code = nullptr;
                ID3DBlob* why = nullptr;
                D3DCompile(source.data(), source.size(), "effect", nullptr, nullptr, "effectMain", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_PACK_MATRIX_COLUMN_MAJOR, 0, &code, &why);
                if (code == nullptr && error && errorSize)
                {
                    snprintf(error, errorSize, "%s", why ? static_cast<const char*>(why->GetBufferPointer()) : "it can't be compiled");
                }
                release(why);
                return code;
            }

            // An effect's two pictures more, repeated, for its corners and its pixels; white where it has none.
            void bindExtras(const EffectSlot& slot)
            {
                for (u32 i = 0; i < 2; i++)
                {
                    TextureSlot* t = m_textures.get(slot.extras[i]);
                    bind(5 + i, t && t->srv != kNone && !t->volume && slot.extras[i] != m_picture ? *t : *m_textures.get(m_white));
                }
                m_sampler[5] = m_wrap;
                m_samplerDirty = true;
            }

            // Whether what has been drawn can be read back now: see canReadBack.
            bool readable() const { return canReadBack(m_inFrame, m_screen.active, m_smoothing != nullptr, m_shadowing); }

            void setValues(const float* values, float time, const Scissor& area)
            {
                shaders::EffectUniforms u;
                fillEffect(u, values, time, area, m_width, m_height, m_scene, m_viewDrawn);
                m_effectCb = constants(&u, sizeof(u));
                m_cbDirty = true;
            }

            Out outOf(Target& t)
            {
                Out o;
                o.count = 1;
                o.rt[0] = &t.image;
                o.rtv[0] = m_rtvHeap.cpu(t.rtv);
                o.formats[0] = t.format;
                o.samples = 1;
                return o;
            }

            // The screen's: float on an HDR screen.
            DXGI_FORMAT screenFormat() const { return m_hdr10 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM; }

            // The swap chain's colours: HDR10's, with how bright the game is, or sRGB's.
            bool screenColours()
            {
                IDXGISwapChain4* four = nullptr;
                if (FAILED(m_swapchain->QueryInterface(IID_PPV_ARGS(&four))))
                {
                    return !m_hdr10;
                }
                const bool fine = ok(four->SetColorSpace1(m_hdr10 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709), "screen colours");
                if (fine && m_hdr10)
                {
                    // BT.2020's primaries and D65's white, in 50000ths; light in nits, the least in 10000ths.
                    DXGI_HDR_METADATA_HDR10 meta = {};
                    meta.RedPrimary[0] = 35400;
                    meta.RedPrimary[1] = 14600;
                    meta.GreenPrimary[0] = 8500;
                    meta.GreenPrimary[1] = 39850;
                    meta.BluePrimary[0] = 6550;
                    meta.BluePrimary[1] = 2300;
                    meta.WhitePoint[0] = 15635;
                    meta.WhitePoint[1] = 16450;
                    meta.MaxMasteringLuminance = static_cast<UINT>(m_peak);
                    meta.MinMasteringLuminance = 10;
                    meta.MaxContentLightLevel = static_cast<UINT16>(m_peak);
                    meta.MaxFrameAverageLightLevel = static_cast<UINT16>(m_paperWhite);
                    four->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(meta), &meta);
                }
                else if (fine)
                {
                    four->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE, 0, nullptr);
                }
                release(four);
                return fine;
            }

            // The screen's colour, or while light brighter than white is on, the float picture: without depth, for passes.
            Out screenOut()
            {
                Out o = m_out;
                o.ds = nullptr;
                o.depthFormat = DXGI_FORMAT_UNKNOWN;
                return o;
            }

            // What the screen has so far, into the copy that effects read.
            void copyScreen()
            {
                Image& from = m_color;   // as Direct3D 11's device does, even in light brighter than white
                transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE);
                transition(m_copy.image, D3D12_RESOURCE_STATE_COPY_DEST);
                barriers();
                m_cmd->CopyResource(m_copy.image.resource, from.resource);
            }

            // Covers a target with a picture. Only part of it is changed, if there is a clip.
            void pass(const void* shader, size_t size, Target& from, const Out& to, const Scissor& area, bool adds, const Scissor& clip = {}, Blend blend = Blend::None)
            {
                const Out was = m_out;
                m_mode = Mode::None;
                m_out = to;
                m_outDirty = true;
                const float w = static_cast<float>(targetWidth(to)), h = static_cast<float>(targetHeight(to));
                if (area.enabled)
                {
                    setViewport(static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.width), static_cast<float>(area.height));
                }
                else
                {
                    setViewport(0, 0, w, h);
                }
                if (clip.enabled)
                {
                    m_scissor = { clip.x, clip.y, clip.x + clip.width, clip.y + clip.height };
                }
                else
                {
                    m_scissor = { 0, 0, static_cast<LONG>(w), static_cast<LONG>(h) };
                }
                m_viewportDirty = true;
                m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                m_state.layout = LayoutNone;
                m_state.raster = RasterNone;
                m_state.depth = DepthNone;
                m_state.blend = static_cast<u8>(blend != Blend::None ? blend : adds ? Blend::Additive : Blend::None);
                setShaders(shaders12::screenVs, sizeof(shaders12::screenVs), shader, size);
                bindView(0, m_srvHeap.cpu(from.srv), &from.image, false);
                m_sampler[0] = m_linear;
                m_samplerDirty = true;
                if (prepare())
                {
                    m_cmd->DrawInstanced(3, 1, 0, 0);
                }
                unbind(0);
                m_out = was;
                m_outDirty = true;
                m_current.draws++;
            }

            u32 targetWidth(const Out& o)
            {
                const D3D12_RESOURCE_DESC d = o.rt[0]->resource->GetDesc();
                return static_cast<u32>(d.Width);
            }

            u32 targetHeight(const Out& o)
            {
                const D3D12_RESOURCE_DESC d = o.rt[0]->resource->GetDesc();
                return d.Height;
            }

            // Bloom: what is bright in from, smaller and smaller, then larger again and added up, and added onto to,
            // only within clip.
            void spill(Target& from, const Out& to, float threshold, float spread, float strength, const Scissor& clip)
            {
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height, float amount)
                {
                    float values[kEffectValues] = { what, threshold, amount, 0, spread / static_cast<float>(width), spread / static_cast<float>(height) };
                    setValues(values, 0, all);
                };
                for (u32 i = 0; i < kBlurs; i++)
                {
                    Target& source = i == 0 ? from : m_blurs[i - 1];
                    step(i == 0 ? 0.0f : 1.0f, i == 0 ? m_width : source.width, i == 0 ? m_height : source.height, 1);
                    pass(shaders12::blurPs, sizeof(shaders12::blurPs), source, outOf(m_blurs[i]), all, false);
                }
                for (u32 i = kBlurs - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height, 0.8f);
                    pass(shaders12::blurPs, sizeof(shaders12::blurPs), m_blurs[i], outOf(m_blurs[i - 1]), all, true);
                }
                step(2, m_blurs[0].width, m_blurs[0].height, strength * 0.5f);
                pass(shaders12::blurPs, sizeof(shaders12::blurPs), m_blurs[0], to, all, true, clip);
            }

            // Effects see how far away each pixel is, and perhaps a picture of their own.
            void seeDepth(Target* extra)
            {
                if (m_viewDrawn)
                {
                    bindView(2, m_srvHeap.cpu(m_depthSrv), &m_depth, true);
                }
                else
                {
                    unbind(2);
                }
                if (extra)
                {
                    bindTarget(3, *extra);
                }
                else
                {
                    unbind(3);
                }
                m_sampler[1] = m_nearest;
                m_samplerDirty = true;
            }

            void unseeDepth()
            {
                unbind(2);
                unbind(3);
            }

            // Room for what effects read from, made when the first is used.
            bool copyTargets()
            {
                if (m_copyTried)
                {
                    return m_copy.image.resource != nullptr;
                }
                m_copyTried = true;
                bool fine = makeTarget(m_copy, screenFormat(), m_width, m_height);
                u32 width = m_width, height = m_height;
                for (Target& b : m_blurs)
                {
                    width = width > 2 ? width / 2 : 1;
                    height = height > 2 ? height / 2 : 1;
                    fine = fine && makeTarget(b, DXGI_FORMAT_R11G11B10_FLOAT, width, height);
                }
                if (!fine)
                {
                    freeTarget(m_copy);
                }
                return fine;
            }

            // A picture as big as the screen for occlusion, and one pixel for how bright it is.
            bool workTargets()
            {
                if (m_workTried)
                {
                    return m_work.image.resource && m_meter.image.resource;
                }
                m_workTried = true;
                return makeTarget(m_work, DXGI_FORMAT_R8G8B8A8_UNORM, m_width, m_height) && makeTarget(m_meter, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1);
            }

            SwarmSlot* swarmOf(Swarm handle)
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? &m_swarmSlots[handle.value - 1] : nullptr;
            }

            void swarmValues(const SwarmSlot& s, const SwarmLook& look, float seconds, float time)
            {
                const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                SwarmUniforms u;
                fillSwarm(u, m_swarmViewProjection, m_swarmRight, m_swarmUp, look, picture && picture->srv != kNone, seconds, time, s.side, s.next);
                m_swarmCb = constants(&u, sizeof(u));
                m_cbDirty = true;
            }

            NativeWindow m_window;
            IDXGIFactory4* m_factory = nullptr;
            ID3D12Device* m_device = nullptr;
            ID3D12CommandQueue* m_queue = nullptr;
            ID3D12Fence* m_fence = nullptr;
            UINT64 m_fenceValue = 0;
            HANDLE m_event = nullptr;
            IDXGISwapChain3* m_swapchain = nullptr;
            ID3D12Resource* m_backBuffers[kFrames] = {};
            ID3D12RootSignature* m_root = nullptr;
            ID3D12GraphicsCommandList* m_list = nullptr;
            ID3D12GraphicsCommandList* m_cmd = nullptr;   // being recorded into: this frame's, or m_onceList
            ID3D12CommandAllocator* m_onceAllocator = nullptr;
            ID3D12GraphicsCommandList* m_onceList = nullptr;
            Frame m_frames[kFrames];
            u32 m_frame = 0;
            RetireQueue<IUnknown*, kFrames> m_garbage;
            u64 m_frameNumber = 1;   // counted as frames end: between frames, the one to come
            bool m_warp = false;

            Heap m_srvHeap, m_rtvHeap, m_dsvHeap, m_samplerHeap;   // where each view is made, for the CPU
            Heap m_ring;                                          // the shader's tables of pictures, two frames' worth
            Heap m_samplerTables;                                 // the shader's tables of samplers, kept
            u32 m_ringUsed = 0;
            u32 m_tablesUsed = 0;
            std::vector<std::pair<u64, u32>> m_tables;
            std::vector<D3D12_SAMPLER_DESC> m_samplerDescs;
            u32 m_nothing[kSrvs] = {};
            std::vector<D3D12_RESOURCE_BARRIER> m_barriers;
            std::vector<Cached> m_cache;

            // What is bound, as Direct3D 11 has it.
            Bound m_srv[kSrvs];
            u32 m_sampler[kSamplers] = {};
            D3D12_GPU_VIRTUAL_ADDRESS m_flatCb = 0, m_viewCb = 0, m_objectCb = 0, m_fieldCb = 0, m_effectCb = 0, m_swarmCb = 0;
            State m_state = {};
            Out m_out;
            D3D12_VIEWPORT m_viewport = {};
            D3D12_RECT m_scissor = {};
            D3D_PRIMITIVE_TOPOLOGY m_topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            u32 m_stencilRef = 0;
            bool m_srvDirty = true, m_samplerDirty = true, m_cbDirty = true, m_outDirty = true, m_viewportDirty = true;
            ID3D12PipelineState* m_boundPipeline = nullptr;
            D3D_PRIMITIVE_TOPOLOGY m_boundTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
            u32 m_boundStencilRef = kNone;
            Mode m_mode = Mode::None;
            u32 m_linear = 0, m_nearest = 0, m_wrap = 0, m_shadowSampler = 0;

            // The screen: what is drawn into, its depth (read by effects too).
            Image m_color, m_depth;
            u32 m_colorRtv = kNone, m_depthDsv = kNone, m_depthSrv = kNone;
            u32 m_width = 0, m_height = 0;

            HandlePool<BufferSlot, BufferTag> m_buffers;
            HandlePool<PipelineSlot, PipelineTag> m_pipelines;
            HandlePool<TextureSlot, TextureTag> m_textures;
            HandlePool<MeshSlot, MeshTag> m_meshes;
            HandlePool<EffectSlot, EffectTag> m_effects;
            Texture m_white;
            Texture m_viewSky;        // the view's sky picture, on 9 unless a reflection box's is
            bool m_skyAside = false;

            // Space.
            Image m_shadowMap;
            u32 m_shadowDsv[kShadowLayers] = {};
            u32 m_shadowSrv = kNone;
            int m_shadowSplit = 2;                    // tiles across a layer: 2 for a light all round's, 4 for more lights'
            int m_shadowTile = -1;
            bool m_shadowing = false;
            Out m_shadowWas;
            Scissor m_area;
            float m_viewTime = 0;
            float m_scene[12] = {};
            bool m_viewDrawn = false;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            u32 m_streamed = 0;

            // Effects, light brighter than white, and many samples to a pixel.
            Target m_copy, m_blurs[kBlurs], m_work, m_meter, m_hdr;
            bool m_copyTried = false, m_workTried = false, m_metered = false;
            bool m_hdrOn = false;
            Out m_hdrWas;
            Smooth m_smooths[2];
            Smooth* m_smoothing = nullptr;
            Out m_smoothWas;

            // Pictures drawn into: the screen's, meanwhile.
            struct Screen
            {
                bool active = false;
                Out out;
                u32 width = 0, height = 0;
            };
            Screen m_screen;
            Texture m_picture;

            // Particles.
            SwarmSlot m_swarmSlots[kSwarms];
            Mat4 m_swarmViewProjection;
            Vec3 m_swarmRight, m_swarmUp;

            Stats m_current, m_last;
            size_t m_bufferBytes = 0, m_textureBytes = 0;
            bool m_wait = true;
            bool m_hdr10 = false, m_hdr10Wanted = false;   // the screen sent as HDR10: as it is, and from the next frame
            float m_paperWhite = 200, m_peak = 1000, m_most = 1;
            u32 m_backRtv[kFrames] = { kNone, kNone };

            // Rays.
            bool m_rays = false;
            bool m_rayRootDirty = true;
            Bound m_clusters;                         // each part of the view's lights, on 13
            bool m_clustersDirty = true;
            ID3D12Device5* m_device5 = nullptr;
            ID3D12GraphicsCommandList4* m_list4 = nullptr;
            std::vector<Blas> m_blas;
            ID3D12Resource* m_scratch = nullptr;
            UINT64 m_scratchSize = 0;
            bool m_inFrame = false;
            bool m_lost = false;   // removed or reset, and said so

            // Pictures given between frames, copied in when the next begins. Kept for reuse once copied (texture none).
            struct Waiting
            {
                Texture texture;
                std::vector<u8> rgba;
            };
            std::vector<Waiting> m_waiting;

            // Buffers made between frames for what doesn't change, and what they are filled from by the next frame.
            struct Filling
            {
                ID3D12Resource* buffer;
                ID3D12Resource* staging;
                size_t bytes;
            };
            std::vector<Filling> m_filling;
        };
    }

    Device* createD3D12Device(void* nativeWindow)
    {
        D3D12Device* device = create<D3D12Device>(MemTag::General, static_cast<NativeWindow>(nativeWindow));
        if (device && !device->init())
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
