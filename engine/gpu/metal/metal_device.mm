// Metal, on macOS: a port of the Vulkan device, which is OpenGL's ported, its shaders OpenGL's GLSL compiled to SPIR-V by
// glslang and made Metal's shading language by SPIRV-Cross as it starts (gpu/spirv). It follows Direct3D's ways, which
// Metal shares: depth from 0 to 1, pictures top row first, y up in clip space with no viewport turned over.
//
// It draws what Vulkan does: the screen, 2D drawing (blending, scissor, stencil), textures and capture; space:
// meshes and their copies, lit as everywhere else, shadows (the sun's, a spotlight's, a light all round's), the sky and
// shapes by distance; many samples to a pixel; pictures drawn into; effects, blur, bloom, grading, light brighter than
// white, how a view in space is finished, particles on the GPU, and space traced by rays where the GPU can (macOS 13 and
// later: each mesh's triangles in an acceleration structure of their own, the scene's each frame). What is drawn goes
// into a picture of the engine's own, copied to the window's layer at the end of each frame, so that it can be read back
// and read by effects.
//
// Built without ARC, as the rest of the engine's Objective-C++: what is made with new is released by hand. A command
// buffer keeps what it uses until it is done, so nothing waits to be let go.

#include "gpu/gpu.h"
#include "gpu/common.h"
#include "gpu/effect_source.h"
#include "gpu/gl/mesh_shaders.h"
#include "gpu/gl/space_shaders.h"
#include "platform/gl_window.h"
#include "gpu/spirv/shader_compiler.h"
#include "gpu/mesh_uniforms.h"
#include "base/handle.h"
#include "base/log.h"
#include "base/memory.h"

#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <dispatch/dispatch.h>

#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

namespace nx::gpu
{
    namespace
    {
        using namespace spirv;

        constexpr u32 kFrames = 2;   // frames that may be in flight at once
        constexpr MTLPixelFormat kScreenFormat = MTLPixelFormatBGRA8Unorm;    // the screen's, as the layer's
        constexpr MTLPixelFormat kTargetFormat = MTLPixelFormatRGBA8Unorm;    // pictures drawn into, read back as they are
        constexpr MTLPixelFormat kBrightFormat = MTLPixelFormatRGBA16Float;   // light brighter than white
        constexpr MTLPixelFormat kDepthFormat = MTLPixelFormatDepth32Float_Stencil8;
        constexpr MTLPixelFormat kShadowFormat = MTLPixelFormatDepth32Float;
        constexpr MTLPixelFormat kStateFormat = MTLPixelFormatRGBA32Float;    // particles' places and speeds
        constexpr size_t kUniformBytes = 8u * 1024 * 1024;   // a frame's blocks of uniforms
        constexpr size_t kBlockBytes = 2048;                 // room for most blocks; a view's takes more
        constexpr u32 kNoBlock = 0xFFFFFFFFu;                // no room left in the frame's ring
        constexpr size_t kAlign = 256;                       // where each block may start
        constexpr size_t kCopyBytes = 4u * 1024 * 1024;      // a frame's copies, and particles' fresh
        constexpr size_t kFactorBytes = 1u * 1024 * 1024;    // a frame's tessellation factors: 8 bytes a triangle

        // A float as a half, for tessellation factors (1 to 64, so no subnormals, infinities or rounding to worry about).
        inline u16 toHalf(float f)
        {
            u32 bits;
            memcpy(&bits, &f, 4);
            const u32 sign = (bits >> 16) & 0x8000u;
            const i32 exponent = static_cast<i32>((bits >> 23) & 0xFF) - 127 + 15;
            if (exponent <= 0)
            {
                return static_cast<u16>(sign);
            }
            return static_cast<u16>(sign | (static_cast<u32>(exponent) << 10) | ((bits >> 13) & 0x3FFu));
        }
        constexpr u32 kShadowSlices = 6;   // the sun far, the sun near, a spotlight, a light all round in two, more lights' tiles
        constexpr u32 kSwarms = 16;
        constexpr u32 kFreshMost = 65536;
        constexpr u32 kImages = kSpaceBindings - kBlocks;   // pictures 4 to 18

        // The depth of what is drawn, as a float picture effects read: Metal's own, not by way of SPIR-V.
        const char kDepthCopy[] = R"(#include <metal_stdlib>
using namespace metal;
struct Out { float4 position [[position]]; };
vertex Out screenVertex(uint id [[vertex_id]])
{
    Out o;
    o.position = float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.0, 1.0);
    return o;
}
fragment float depthCopy(Out in [[stage_in]], depth2d<float> depth [[texture(0)]])
{
    return depth.read(uint2(in.position.xy));
}
)";

        struct BufferSlot
        {
            id<MTLBuffer> buffer = nil;
            u32 count = 0;
        };

        struct TextureSlot
        {
            id<MTLTexture> texture = nil;
            id<MTLTexture> depth = nil;   // a picture drawn into has depth and stencil of its own
            TextureInfo info;
            u32 fullWidth = 0, fullHeight = 0, mips = 1;
            PixelFormat format = PixelFormat::Rgba8;
            Wrap wrap = Wrap::Usual;
            u32 anisotropy = 0;
            bool dynamic = false;
            bool volume = false;
        };

        struct MeshSlot
        {
            id<MTLBuffer> vertices = nil, indices = nil;
            // A dynamic one's other vertices: each frame's changes go into the one the frame before isn't drawing from.
            id<MTLBuffer> spare = nil;
            u64 swapped = ~0ull;   // the frame they were last swapped in
            u32 vertexCount = 0, indexCount = 0;
            bool dynamic = false;
        };

        // A mesh's triangles as rays see them: some of its indices, in an acceleration structure of their own.
        struct Blas
        {
            Mesh mesh;
            u32 first = 0, count = 0;
            id<MTLAccelerationStructure> structure = nil;
            size_t size = 0;
            bool built = false;
        };

        // What a ray that hits one thing reads of it: see RayThing in mesh_shaders.h.
        struct RayRecord
        {
            float color[4];
            float material[4];
            float emissive[4];
            u32 where[4];   // its vertices' address, its indices'
        };
        static_assert(sizeof(RayRecord) == 64);
        constexpr u32 kRayThings = 16384;
        constexpr u32 kNone = 0xFFFFFFFFu;

        // A picture of the GPU's own, for passes: what effects read and write between.
        struct Work
        {
            id<MTLTexture> texture = nil;
            MTLPixelFormat format = MTLPixelFormatInvalid;
            u32 width = 0, height = 0;
        };

        // A vertex shader and a fragment shader, as Metal has them.
        struct Shaders
        {
            id<MTLFunction> vs = nil, fs = nil;
        };

        struct EffectSlot
        {
            EffectKind kind = EffectKind::Picture;
            Shaders shaders;
            Texture extras[2];
        };

        struct SwarmSlot
        {
            bool used = false;
            u32 side = 0, current = 0, next = 0;
            Work state[2][2];
        };

        struct Smooth
        {
            Work color, depth;
            u32 samples = 0;
        };

        struct Frame
        {
            // The frame's chunks of streamed vertices: chunk 0 made with the device, the others the first time this frame
            // needs them, and kept (see streamPlace).
            id<MTLBuffer> stream[kStreamChunks] = {};
            id<MTLBuffer> uniforms = nil, copies = nil, factors = nil;
            size_t used = 0, copied = 0, factored = 0;
            // The scene as rays see it: its acceleration structure, each thing's place in it and record, and what the
            // shaders reach only through it (meshes' structures and buffers).
            id<MTLAccelerationStructure> scene = nil;
            size_t sceneSize = 0;
            id<MTLBuffer> instances = nil, records = nil;
            std::vector<id<MTLResource>> reached;
            bool traced = false;
        };

        enum class Program : u8 { Mesh, MeshCopies, Shadow, ShadowCopies, Sky, Field, Count };
        constexpr u32 kPrograms = static_cast<u32>(Program::Count);
        enum class Pass : u8 { Blur, Tonemap, Grade, Copy, Occlusion, Occlude, Reflect, Focus, Meter, Expose, Scatter, Present, Count };
        constexpr u32 kPasses = static_cast<u32>(Pass::Count);

        // What a pipeline reads of each vertex.
        enum class Layout : u8 { None, Flat, Mesh, MeshCopies, Fresh };

        // How a pipeline blends: as a Blend, or as passes do.
        constexpr u32 kReplace = 0, kAdd = 100, kMix = 101;

        // What a pipeline is made of, all of it: compared whole to find one made before.
        struct PipelineKey
        {
            id<MTLFunction> vs = nil, fs = nil;
            Layout layout = Layout::None;
            u32 colors = 1;
            MTLPixelFormat formats[2] = { MTLPixelFormatInvalid, MTLPixelFormatInvalid };
            u32 blend = 0;            // a Blend, or kAdd / kMix
            bool write = true;        // colour written: not while marking a mask
            u32 samples = 1;
            MTLPixelFormat depth = MTLPixelFormatInvalid;   // with stencil, where it is kDepthFormat
            bool points = false;
            bool tess = false;        // vs is a post-tessellation vertex function, of triangles

            bool operator==(const PipelineKey& o) const
            {
                return vs == o.vs && fs == o.fs && layout == o.layout && colors == o.colors && formats[0] == o.formats[0] && formats[1] == o.formats[1] &&
                       blend == o.blend && write == o.write && samples == o.samples && depth == o.depth && points == o.points && tess == o.tess;
            }
        };

        struct Cached
        {
            PipelineKey key;
            id<MTLRenderPipelineState> state;
        };

        // The pictures a draw in space reads, 4 to 18, and how each is read.
        struct Images
        {
            id<MTLTexture> textures[kImages] = {};
            id<MTLSamplerState> samplers[kImages] = {};
            void set(u32 binding, id<MTLTexture> t, id<MTLSamplerState> s)
            {
                textures[binding - kBlocks] = t;
                samplers[binding - kBlocks] = s;
            }
        };

        MTLBlendFactor factor(BlendFactor f)
        {
            switch (f)
            {
            case BlendFactor::Zero: return MTLBlendFactorZero;
            case BlendFactor::One: return MTLBlendFactorOne;
            case BlendFactor::SrcAlpha: return MTLBlendFactorSourceAlpha;
            case BlendFactor::DestColor: return MTLBlendFactorDestinationColor;
            case BlendFactor::InvSrcColor: return MTLBlendFactorOneMinusSourceColor;
            default: return MTLBlendFactorOneMinusSourceAlpha;
            }
        }

        MTLBlendOperation operation(BlendOp o)
        {
            return o == BlendOp::ReverseSubtract ? MTLBlendOperationReverseSubtract : o == BlendOp::Min ? MTLBlendOperationMin : o == BlendOp::Max ? MTLBlendOperationMax : MTLBlendOperationAdd;
        }

        void blendInto(MTLRenderPipelineColorAttachmentDescriptor* a, u32 how, bool write)
        {
            a.writeMask = write ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
            if (how == kAdd || how == kMix)
            {
                a.blendingEnabled = YES;
                a.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                a.destinationRGBBlendFactor = how == kMix ? MTLBlendFactorOneMinusSourceAlpha : MTLBlendFactorOne;
                a.rgbBlendOperation = MTLBlendOperationAdd;
                a.sourceAlphaBlendFactor = MTLBlendFactorOne;
                a.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                a.alphaBlendOperation = MTLBlendOperationAdd;
                return;
            }
            const Blend blend = static_cast<Blend>(how);
            a.blendingEnabled = blend != Blend::None;
            const BlendSpec b = blendSpec(blend);
            a.sourceRGBBlendFactor = factor(b.src);
            a.destinationRGBBlendFactor = factor(b.dst);
            a.rgbBlendOperation = operation(b.op);
            a.sourceAlphaBlendFactor = factor(b.srcAlpha);
            a.destinationAlphaBlendFactor = factor(b.dstAlpha);
            a.alphaBlendOperation = operation(b.opAlpha);
        }

        class MetalDevice final : public Device
        {
        public:
            ~MetalDevice() override
            {
                @autoreleasepool
                {
                    if (m_lastCommands)
                    {
                        [m_lastCommands waitUntilCompleted];
                        [m_lastCommands release];
                    }
                    freeWorks();
                    for (u32 i = 0; i < kSwarms; i++)
                    {
                        destroySwarm(Swarm{ i + 1 });
                    }
                    m_buffers.forEach([](BufferSlot& b) { [b.buffer release]; });
                    m_meshes.forEach([](MeshSlot& m) { [m.vertices release]; [m.indices release]; [m.spare release]; });
                    m_textures.forEach([](TextureSlot& t) { [t.texture release]; [t.depth release]; });
                    m_effects.forEach([](EffectSlot& e) { freeShaders(e.shaders); });
                    for (Cached& c : m_cache)
                    {
                        [c.state release];
                    }
                    for (Shaders& s : m_space)
                    {
                        freeShaders(s);
                    }
                    for (Shaders& s : m_passes)
                    {
                        freeShaders(s);
                    }
                    for (Shaders& s : m_swarmShaders)
                    {
                        freeShaders(s);
                    }
                    freeShaders(m_flat);
                    freeShaders(m_depthCopyShaders);
                    [m_tessVs release];
                    for (Frame& f : m_frames)
                    {
                        for (id<MTLBuffer> chunk : f.stream)
                        {
                            [chunk release];
                        }
                        [f.uniforms release];
                        [f.copies release];
                        [f.factors release];
                        [f.scene release];
                        [f.instances release];
                        [f.records release];
                    }
                    for (Blas& b : m_blas)
                    {
                        [b.structure release];
                    }
                    [m_scratch release];
                    for (id<MTLSamplerState> s : m_samplers)
                    {
                        [s release];
                    }
                    for (id<MTLDepthStencilState> s : m_depthStates)
                    {
                        [s release];
                    }
                    [m_shadowSampler release];
                    [m_shadowMap release];
                    [m_volume release];
                    [m_screen release];
                    [m_depth release];
                    if (m_view)
                    {
                        // The view goes back to how it was, so that OpenGL can have it.
                        [m_view setLayer:nil];
                        [m_view setWantsLayer:NO];
                    }
                    [m_layer release];
                    [m_queue release];
                    [m_device release];
                    if (m_inflight)
                    {
                        dispatch_release(m_inflight);
                    }
                    if (m_spirv)
                    {
                        spirv::stop();
                    }
                }
            }

            bool init(void* nativeWindow)
            {
                MacWindow* window = static_cast<MacWindow*>(nativeWindow);
                if (window == nullptr || window->view == nullptr)
                {
                    return false;
                }
                @autoreleasepool
                {
                    m_window = window;
                    m_device = MTLCreateSystemDefaultDevice();
                    if (m_device == nil)
                    {
                        NX_INFO("metal: there is none on this machine");
                        return false;
                    }
                    m_queue = [m_device newCommandQueue];
                    m_spirv = spirv::start();
                    if (!m_spirv || !m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) ||
                        !m_meshes.init(4096, MemTag::Buffer) || !m_effects.init(128, MemTag::Buffer))
                    {
                        return false;
                    }
                    m_view = static_cast<NSView*>(window->view);
                    m_layer = [[CAMetalLayer layer] retain];
                    m_layer.device = m_device;
                    m_layer.pixelFormat = kScreenFormat;
                    m_layer.framebufferOnly = NO;   // copied into
                    m_layer.displaySyncEnabled = window->hidden ? NO : YES;
                    m_layer.contentsScale = window->hidden ? 1.0 : [[m_view window] backingScaleFactor];
                    // A layer of its own: set before it is wanted, so that the view hosts it as it is.
                    [m_view setLayer:m_layer];
                    [m_view setWantsLayer:YES];
                    m_inflight = dispatch_semaphore_create(kFrames);
                    m_bc = [m_device supportsBCTextureCompression];
                    // Rays where the GPU traces them from what draws, and macOS gives buffers' addresses (13 and later).
                    if (@available(macOS 13.0, *))
                    {
                        const char* noRays = getenv("NX_NO_RAYS");
                        m_rays = [m_device supportsRaytracing] && [m_device supportsRaytracingFromRender] && !(noRays && noRays[0] == '1');
                    }
                    NX_INFO("metal: %s%s", [[m_device name] UTF8String], m_rays ? ", rays" : "");
                    if (!createFrames() || !createFlat() || !createWhite() || !createSpace())
                    {
                        return false;
                    }
                    // Its size from the start, as OpenGL's: what is made before the first frame (fonts among it) is
                    // made for the screen's real pixels.
                    u32 w = 0, h = 0;
                    if (window->gl.size)
                    {
                        window->gl.size(window->gl.user, w, h);
                    }
                    return w == 0 || h == 0 || createScreen(w, h);
                }
            }

            const char* name() const override { return "metal"; }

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
                b.buffer = [m_device newBufferWithBytes:vertices length:count * sizeof(Vertex) options:MTLResourceStorageModeShared];
                if (b.buffer == nil)
                {
                    return {};
                }
                m_bufferBytes += count * sizeof(Vertex);
                const Buffer handle = m_buffers.add(b);
                if (!handle)
                {
                    [b.buffer release];
                }
                return handle;
            }

            void destroyBuffer(Buffer handle) override
            {
                if (BufferSlot* b = m_buffers.get(handle))
                {
                    m_bufferBytes -= b->count * sizeof(Vertex);
                    [b->buffer release];
                    m_buffers.remove(handle);
                }
            }

            Pipeline createPipeline(const PipelineDesc& desc) override { return m_pipelines.add(desc); }
            void destroyPipeline(Pipeline handle) override { m_pipelines.remove(handle); }

            Texture createTexture(const TextureData& data) override
            {
                if (!validTexture(data) || (data.dynamic && data.format != PixelFormat::Rgba8) || (data.format != PixelFormat::Rgba8 && !m_bc))
                {
                    return {};
                }
                @autoreleasepool
                {
                    TextureSlot t;
                    t.format = data.format;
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
                    const MTLPixelFormat format = data.format == PixelFormat::Bc1 ? MTLPixelFormatBC1_RGBA : data.format == PixelFormat::Bc3 ? MTLPixelFormatBC3_RGBA : MTLPixelFormatRGBA8Unorm;
                    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:t.fullWidth height:t.fullHeight mipmapped:t.mips > 1 ? YES : NO];
                    d.mipmapLevelCount = t.mips;
                    d.usage = MTLTextureUsageShaderRead;
                    d.storageMode = MTLStorageModePrivate;
                    t.texture = [m_device newTextureWithDescriptor:d];
                    if (t.texture == nil || !copyIn(t, data.pixels))
                    {
                        [t.texture release];
                        return {};
                    }
                    m_textureBytes += t.info.bytes;
                    const Texture handle = m_textures.add(t);
                    if (!handle)
                    {
                        [t.texture release];
                    }
                    return handle;
                }
            }

            Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth) override
            {
                if (pixels == nullptr || width == 0 || height == 0 || depth == 0 || width > 2048 || height > 2048 || depth > 2048)
                {
                    return {};
                }
                @autoreleasepool
                {
                    TextureSlot t;
                    t.volume = true;
                    t.fullWidth = t.info.width = width;
                    t.fullHeight = t.info.height = height;
                    t.info.bytes = static_cast<size_t>(width) * height * depth * 4;
                    t.texture = volume(pixels, width, height, depth);
                    const Texture handle = t.texture ? m_textures.add(t) : Texture();
                    if (!handle)
                    {
                        [t.texture release];
                        return {};
                    }
                    m_textureBytes += t.info.bytes;
                    return handle;
                }
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    [t->texture release];
                    [t->depth release];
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
                @autoreleasepool
                {
                    return copyIn(*t, rgba);
                }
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

            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                @autoreleasepool
                {
                    TextureSlot t;
                    t.fullWidth = width;
                    t.fullHeight = height;
                    t.info.width = width;
                    t.info.height = height;
                    t.info.bytes = static_cast<size_t>(width) * height * 8;
                    t.texture = picture(kTargetFormat, width, height, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                    t.depth = picture(kDepthFormat, width, height, MTLTextureUsageRenderTarget);
                    const bool fine = t.texture && t.depth && clearPicture(t.texture);
                    const Texture handle = fine ? m_textures.add(t) : Texture();
                    if (!handle)
                    {
                        [t.texture release];
                        [t.depth release];
                        return {};
                    }
                    m_textureBytes += t.info.bytes;
                    return handle;
                }
            }

            bool beginTarget(Texture handle, const Color& clear, bool keep) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!m_inFrame || m_drawing || m_shadowing || m_smoothing || t == nullptr || t->depth == nil)
                {
                    return false;
                }
                @autoreleasepool
                {
                    endScreen();
                    m_drawing = handle;
                    m_screenWidth = m_width;
                    m_screenHeight = m_height;
                    m_width = t->info.width;
                    m_height = t->info.height;
                    m_color = t->texture;
                    m_colorFormat = kTargetFormat;
                    m_drawDepth = t->depth;
                    beginScreen(keep ? nullptr : &clear, true);
                    return true;
                }
            }

            void endTarget() override
            {
                if (!m_drawing)
                {
                    return;
                }
                @autoreleasepool
                {
                    endSmooth({});
                    endScreen();
                    m_drawing = {};
                    m_width = m_screenWidth;
                    m_height = m_screenHeight;
                    drawToScreen();
                    beginScreen(nullptr, false);
                }
            }

            bool readTarget(Texture handle, u8* pixels, size_t bytes) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || t->depth == nil || pixels == nullptr || handle == m_drawing || m_shadowing || bytes < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                @autoreleasepool
                {
                    const size_t size = static_cast<size_t>(t->info.width) * t->info.height * 4;
                    id<MTLBuffer> read = [m_device newBufferWithLength:size options:MTLResourceStorageModeShared];
                    if (read == nil)
                    {
                        return false;
                    }
                    const auto copyOut = [&](id<MTLCommandBuffer> commands)
                    {
                        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
                        [blit copyFromTexture:t->texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(t->info.width, t->info.height, 1)
                                     toBuffer:read destinationOffset:0 destinationBytesPerRow:t->info.width * 4 destinationBytesPerImage:size];
                        [blit endEncoding];
                    };
                    if (m_inFrame)
                    {
                        endScreen();
                        copyOut(m_commands);
                        flush();
                        beginScreen(nullptr, false);
                    }
                    else
                    {
                        id<MTLCommandBuffer> once = [m_queue commandBuffer];
                        copyOut(once);
                        [once commit];
                        [once waitUntilCompleted];
                    }
                    memcpy(pixels, [read contents], size);
                    [read release];
                    return true;
                }
            }

            // --- Effects: OpenGL's, made Metal's as they compile ---

            Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize) override
            {
                using namespace shaders;
                char why[2048] = "";
                EffectSlot slot;
                slot.kind = kind;
                bool fine = false;
                @autoreleasepool
                {
                    if (source == nullptr)
                    {
                        snprintf(why, sizeof(why), "no source");
                    }
                    else if (kind == EffectKind::Drawing)
                    {
                        const char* vertex[1] = { kFlatVertex };
                        const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kDrawingStart, "\n#line 1\n", source, kDrawingMain };
                        fine = build(vertex, 1, fragment, 6, slot.shaders, why, sizeof(why));
                    }
                    else if (kind == EffectKind::Picture)
                    {
                        const char* vertex[2] = { kMeshCommon, kScreenVertex };
                        const char* fragment[6] = { "#version 330 core\n", kEffectGlslWords, kEffectPictureStart, "\n#line 1\n", source, kEffectPictureMain };
                        fine = build(vertex, 2, fragment, 6, slot.shaders, why, sizeof(why));
                    }
                    else
                    {
                        const char* vertex[6] = { kMeshCommon, kEffectGlslWords, kEffectVertexStart, "\n#line 1\n", source, kEffectVertexMain };
                        const char* fragment[8] = { kMeshCommon, kShade, kMeshFinish, kEffectGlslWords, kEffectSurfaceStart, "\n#line 1\n", source, kEffectSurfaceMain };
                        fine = build(vertex, 6, fragment, 8, slot.shaders, why, sizeof(why), m_rays);
                    }
                }
                if (error && errorSize)
                {
                    snprintf(error, errorSize, "%s", why);
                }
                const Effect handle = fine ? m_effects.add(slot) : Effect();
                if (!handle)
                {
                    freeShaders(slot.shaders);
                }
                return handle;
            }

            void destroyEffect(Effect handle) override
            {
                EffectSlot* slot = m_effects.get(handle);
                if (slot == nullptr)
                {
                    return;
                }
                for (size_t i = 0; i < m_cache.size();)
                {
                    if (m_cache[i].key.fs == slot->shaders.fs)
                    {
                        [m_cache[i].state release];
                        m_cache[i] = m_cache.back();
                        m_cache.pop_back();
                        continue;
                    }
                    i++;
                }
                m_bound = nil;
                m_raysBound = false;
                freeShaders(slot->shaders);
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
                if (!readable() || slot == nullptr || slot->kind != EffectKind::Picture)
                {
                    return false;   // for the screen only
                }
                @autoreleasepool
                {
                    if (!copyTargets())
                    {
                        return false;
                    }
                    copyPicture();
                    const u32 at = setValues(values, time, area);
                    seeDepth();
                    Images images = imagesOf(m_copy);
                    images.set(14, depthImage(), sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                    extras(images, *slot);
                    pass(slot->shaders, images, at, nullptr, area, kReplace);
                    return true;
                }
            }

            bool blur(float pixels, const Scissor& area) override
            {
                if (!readable() || pixels <= 0)
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!copyTargets())
                    {
                        return false;
                    }
                    copyPicture();
                    const u32 levels = blurLevels(pixels, m_height);
                    const Scissor all;
                    const auto step = [&](float what, u32 width, u32 height)
                    {
                        const float v[kEffectValues] = { what, 0, 1, 0, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height) };
                        return setValues(v, 0, all);
                    };
                    const Shaders& blurs = m_passes[static_cast<u32>(Pass::Blur)];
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
            }

            bool bloom(const Bloom& bloom, const Scissor& area) override
            {
                if (!readable() || bloom.strength <= 0)
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!copyTargets())
                    {
                        return false;
                    }
                    copyPicture();
                    spill(m_copy, nullptr, bloom.threshold, bloom.spread, bloom.strength, area);
                    return true;
                }
            }

            bool grade(Texture table, float strength, const Scissor& area) override
            {
                const TextureSlot* t = m_textures.get(table);
                if (!readable() || t == nullptr || !t->volume)
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!copyTargets() || !passShaders(Pass::Grade))
                    {
                        return false;
                    }
                    copyPicture();
                    const float values[kEffectValues] = { strength, static_cast<float>(t->info.width) };
                    Images images = imagesOf(m_copy);
                    images.set(6, t->texture, sampler(Filter::Linear, Wrap::Clamp, 0, false));
                    pass(m_passes[static_cast<u32>(Pass::Grade)], images, setValues(values, 0, {}), nullptr, {}, kReplace, area);
                    return true;
                }
            }

            bool seesDepth() const override { return true; }
            bool floatPictures() const override { return true; }

            bool spaceLook(const SpaceLook& look, const Scissor& area) override
            {
                if (!readable() || !m_viewDrawn)
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!copyTargets() || !workTargets())
                    {
                        return false;
                    }
                    const float scale = static_cast<float>(m_height) / 720.0f;
                    const auto shadersOf = [&](Pass which) -> const Shaders& { return m_passes[static_cast<u32>(which)]; };
                    const auto run = [&](Pass which, const float (&values)[kEffectValues], const Work* extra)
                    {
                        copyPicture();
                        const u32 at = setValues(values, 0, area);
                        seeDepth();
                        pass(shadersOf(which), spaceImages(extra), at, nullptr, area, kReplace);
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
                        pass(shadersOf(Pass::Occlusion), spaceImages(nullptr), at, &m_work, area, kReplace);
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
                        const float measure[kEffectValues] = { m_metered ? look.exposureAdapt : 1.0f };
                        copyPicture();
                        pass(shadersOf(Pass::Meter), spaceImages(nullptr), setValues(measure, 0, area), &m_meter, {}, kMix);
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
            }

            bool beginHdr() override
            {
                if (!readable() || m_hdrOn)
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!copyTargets() || !passShaders(Pass::Tonemap) || (m_hdr.texture == nil && !makeWork(m_hdr, kBrightFormat, m_width, m_height)))
                    {
                        return false;
                    }
                    // What the screen has so far, in float colour, drawn over.
                    endScreen();
                    copyInto(m_screen, &m_hdr);
                    m_hdrOn = true;
                    drawToScreen();
                    return true;
                }
            }

            void endHdr(const Hdr& hdr, const Scissor& area) override
            {
                if (!m_hdrOn || m_drawing)
                {
                    return;
                }
                @autoreleasepool
                {
                    endSmooth({});
                    endScreen();
                    m_hdrOn = false;
                    drawToScreen();
                    if (hdr.bloom > 0)
                    {
                        spill(m_hdr, &m_hdr, hdr.threshold, hdr.spread, hdr.bloom, area);
                    }
                    const float values[kEffectValues] = { hdr.exposure > 0 ? hdr.exposure : 1, m_hdr10 ? m_most : 1, hdr.plain ? 1.0f : 0.0f };
                    pass(m_passes[static_cast<u32>(Pass::Tonemap)], imagesOf(m_hdr), setValues(values, 0, {}), nullptr, {}, kReplace, area);
                }
            }

            // --- Many samples to a pixel ---

            bool beginSmooth(u32 samples) override
            {
                if (!m_inFrame || m_smoothing || m_shadowing || samples < 2 || samples > 64 || (samples & (samples - 1)) != 0 || ![m_device supportsTextureSampleCount:samples])
                {
                    return false;
                }
                @autoreleasepool
                {
                    if (!passShaders(Pass::Copy))
                    {
                        return false;
                    }
                    Smooth& m = m_smooths[m_drawing ? 1 : 0];
                    if (m.color.texture && (m.color.width != m_width || m.color.height != m_height || m.samples != samples || m.color.format != m_colorFormat))
                    {
                        freeWork(m.color);
                        freeWork(m.depth);
                    }
                    if (m.color.texture == nil && !makeSmooth(m, samples))
                    {
                        return false;
                    }
                    endScreen();
                    // What is there so far, under what is drawn now: drawn into its samples.
                    m_samples = samples;
                    Images images = defaults();
                    images.set(4, m_color, sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                    MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                    d.colorAttachments[0].texture = m.color.texture;
                    d.colorAttachments[0].loadAction = MTLLoadActionDontCare;
                    d.colorAttachments[0].storeAction = MTLStoreActionStore;
                    PipelineKey key;
                    key.vs = m_passes[static_cast<u32>(Pass::Copy)].vs;
                    key.fs = m_passes[static_cast<u32>(Pass::Copy)].fs;
                    key.formats[0] = m_colorFormat;
                    key.samples = samples;
                    if (id<MTLRenderPipelineState> seed = pipeline(key))
                    {
                        id<MTLRenderCommandEncoder> e = [m_commands renderCommandEncoderWithDescriptor:d];
                        [e setRenderPipelineState:seed];
                        [e setViewport:(MTLViewport){ 0, 0, static_cast<double>(m_width), static_cast<double>(m_height), 0, 1 }];
                        bindImages(e, images);
                        bindBlocks(e, 0, 0, 0, 0);
                        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                        [e endEncoding];
                    }
                    m_smoothWas = m_color;
                    m_smoothWasDepth = m_drawDepth;
                    m_color = m.color.texture;
                    m_drawDepth = m.depth.texture;
                    m_smoothing = &m;
                    beginScreen(nullptr, true);
                    return true;
                }
            }

            void endSmooth(const Scissor&) override
            {
                if (!m_smoothing)
                {
                    return;
                }
                @autoreleasepool
                {
                    const Smooth& m = *m_smoothing;
                    endScreen();
                    m_smoothing = nullptr;
                    m_samples = 1;
                    m_color = m_smoothWas;
                    m_drawDepth = m_smoothWasDepth;
                    // The samples come to one a pixel, as the pass ends.
                    MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                    d.colorAttachments[0].texture = m.color.texture;
                    d.colorAttachments[0].loadAction = MTLLoadActionLoad;
                    d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
                    d.colorAttachments[0].resolveTexture = m_color;
                    [[m_commands renderCommandEncoderWithDescriptor:d] endEncoding];
                }
            }

            // --- Particles on the GPU ---

            Swarm createSwarm(u32 most) override
            {
                u32 slot = 0;
                while (slot < kSwarms && m_swarmSlots[slot].used)
                {
                    slot++;
                }
                @autoreleasepool
                {
                    if (slot == kSwarms || !swarmShaders())
                    {
                        return {};
                    }
                    SwarmSlot& s = m_swarmSlots[slot];
                    s = SwarmSlot();
                    s.side = swarmSide(most);
                    s.used = true;
                    const Swarm handle{ slot + 1 };
                    for (u32 i = 0; i < 2; i++)
                    {
                        for (u32 k = 0; k < 2; k++)
                        {
                            if (!makeWork(s.state[i][k], kStateFormat, s.side, s.side))
                            {
                                destroySwarm(handle);
                                return {};
                            }
                        }
                    }
                    return handle;
                }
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
                        freeWork(s->state[i][k]);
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
                @autoreleasepool
                {
                    const u32 values = swarmValues(*s, look, seconds, time);
                    if (values == kNoBlock)
                    {
                        return;
                    }
                    const u32 other = 1 - s->current;
                    PipelineKey step;
                    step.vs = m_swarmShaders[0].vs;
                    step.fs = m_swarmShaders[0].fs;
                    step.colors = 2;
                    step.formats[0] = step.formats[1] = kStateFormat;
                    PipelineKey born = step;
                    born.vs = m_swarmShaders[1].vs;
                    born.fs = m_swarmShaders[1].fs;
                    born.layout = Layout::Fresh;
                    born.points = true;
                    id<MTLRenderPipelineState> stepping = pipeline(step), birth = pipeline(born);
                    if (stepping == nil || birth == nil)
                    {
                        return;
                    }
                    endScreen();
                    Images images = defaults();
                    id<MTLSamplerState> nearest = sampler(Filter::Nearest, Wrap::Clamp, 0, false);
                    images.set(16, s->state[s->current][0].texture, nearest);
                    images.set(17, s->state[s->current][1].texture, nearest);
                    MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                    for (u32 k = 0; k < 2; k++)
                    {
                        d.colorAttachments[k].texture = s->state[other][k].texture;
                        d.colorAttachments[k].loadAction = MTLLoadActionDontCare;   // every pixel is stepped
                        d.colorAttachments[k].storeAction = MTLStoreActionStore;
                    }
                    id<MTLRenderCommandEncoder> e = [m_commands renderCommandEncoderWithDescriptor:d];
                    // Rows go down here, as the pictures' do: the viewport is turned over, as Vulkan's isn't.
                    const double side = static_cast<double>(s->side);
                    [e setViewport:(MTLViewport){ 0, side, side, -side, 0, 1 }];
                    [e setRenderPipelineState:stepping];
                    bindImages(e, images);
                    bindBlocks(e, 0, 0, values, 0);
                    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                    // Those that are new, after the newest, in place of the oldest.
                    count = count < kFreshMost ? count : kFreshMost;
                    count = count < s->side * s->side ? count : s->side * s->side;
                    Frame& f = m_frames[m_frame];
                    const size_t bytes = static_cast<size_t>(count) * sizeof(SwarmStart);
                    if (fresh && count && f.copied + bytes <= kCopyBytes)
                    {
                        memcpy(static_cast<u8*>([f.copies contents]) + f.copied, fresh, bytes);
                        [e setRenderPipelineState:birth];
                        [e setVertexBuffer:f.copies offset:f.copied atIndex:kMetalVertices];
                        f.copied += (bytes + 15) / 16 * 16;
                        [e drawPrimitives:MTLPrimitiveTypePoint vertexStart:0 vertexCount:count];
                        s->next = (s->next + count) % (s->side * s->side);
                    }
                    [e endEncoding];
                    s->current = other;
                    m_current.draws += 2;
                }
            }

            void drawSwarm(Swarm handle, const SwarmLook& look) override
            {
                SwarmSlot* s = swarmOf(handle);
                if (s == nullptr || !m_inFrame || m_shadowing)
                {
                    return;
                }
                @autoreleasepool
                {
                    const u32 values = swarmValues(*s, look, 0, 0);
                    if (values == kNoBlock)
                    {
                        m_current.rejected++;
                        return;
                    }
                    PipelineKey key = screenKey(m_swarmShaders[2], Layout::None, static_cast<u32>(look.blend));
                    id<MTLRenderPipelineState> chosen = pipeline(key);
                    if (chosen == nil)
                    {
                        m_current.rejected++;
                        return;
                    }
                    Images images = defaults();
                    id<MTLSamplerState> nearest = sampler(Filter::Nearest, Wrap::Clamp, 0, false);
                    images.set(16, s->state[s->current][0].texture, nearest);
                    images.set(17, s->state[s->current][1].texture, nearest);
                    if (const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr)
                    {
                        if (!picture->volume && look.texture != m_drawing)
                        {
                            images.set(18, picture->texture, sampler(Filter::Linear, Wrap::Clamp, 0, picture->mips > 1));
                        }
                    }
                    resume();
                    bindSpace(chosen, Cull::None, false);
                    bindImages(m_encoder, images);
                    bindBlocks(m_encoder, 0, 0, values, 0);
                    [m_encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:s->side * s->side * 6];
                    m_current.draws++;
                }
            }

            // --- A frame ---

            bool beginFrame(const Color& clear) override
            {
                NX_ASSERT(!m_inFrame);
                u32 w = 0, h = 0;
                if (m_window->gl.size)
                {
                    m_window->gl.size(m_window->gl.user, w, h);
                }
                if (w == 0 || h == 0)
                {
                    return false;   // minimised
                }
                @autoreleasepool
                {
                    if (w != m_width || h != m_height || m_screen == nil || m_hdr10 != m_hdr10Wanted)
                    {
                        if (m_lastCommands)
                        {
                            [m_lastCommands waitUntilCompleted];
                        }
                        if (!createScreen(w, h))
                        {
                            return false;
                        }
                    }
                    dispatch_semaphore_wait(m_inflight, DISPATCH_TIME_FOREVER);
                    // A frame the GPU could not finish (it took too long, was out of memory, or the GPU was reset or
                    // taken away), said once, as the other GPUs say a lost device.
                    if (const int code = m_failed.exchange(0, std::memory_order_relaxed); code != 0 && !m_failedSaid)
                    {
                        m_failedSaid = true;
                        NX_ERROR("metal: the GPU could not finish a frame (MTLCommandBufferError %d); what is drawn may be wrong", code);
                    }
                    m_commands = [[m_queue commandBuffer] retain];
                    Frame& f = m_frames[m_frame];
                    f.used = 0;
                    f.copied = 0;
                    f.factored = 0;
                    f.traced = false;
                    m_inFrame = true;
                    m_viewDrawn = false;
                    drawToScreen();
                    beginScreen(&clear, true);
                    m_current = {};
                    m_streamed = 0;
                    return true;
                }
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
                id<MTLBuffer>& chunk = m_frames[m_frame].stream[first / kStreamVertices];
                if (chunk == nil)
                {
                    chunk = [m_device newBufferWithLength:kStreamVertices * sizeof(Vertex) options:MTLResourceStorageModeShared];
                    if (chunk == nil)
                    {
                        return kStreamFull;
                    }
                }
                memcpy(static_cast<Vertex*>([chunk contents]) + first % kStreamVertices, vertices, count * sizeof(Vertex));
                m_streamed = first + count;
                return first;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                const PipelineDesc* desc = m_pipelines.get(draw.pipeline);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const bool fits = draw.vertices ? (buffer != nullptr && drawFits(draw, buffer->count)) : streamedFits(draw, m_streamed);
                if ((draw.vertices && buffer == nullptr) || desc == nullptr || texture == nullptr || texture->volume || !fits)
                {
                    m_current.rejected++;
                    return;
                }
                @autoreleasepool
                {
                    const bool write = draw.stencil == Stencil::Write;
                    const EffectSlot* shading = draw.effect && !write ? m_effects.get(draw.effect) : nullptr;
                    shading = shading && shading->kind == EffectKind::Drawing ? shading : nullptr;
                    PipelineKey key = screenKey(shading ? shading->shaders : m_flat, Layout::Flat, static_cast<u32>(desc->blend));
                    key.write = !write;
                    id<MTLRenderPipelineState> chosen = pipeline(key);
                    if (chosen == nil)
                    {
                        m_current.rejected++;
                        return;
                    }
                    if (draw.clearStencil)
                    {
                        // Nothing clears in the middle of drawing: drawing begins again, the stencil cleared.
                        endScreen();
                        beginScreen(nullptr, false, true);
                    }
                    resume();
                    const MTLScissorRect rect = scissorOf(draw.scissor);
                    if (rect.width == 0 || rect.height == 0)
                    {
                        return;
                    }
                    const u32 values = shading ? setValues(draw.values, draw.time, {}) : 0;
                    if (values == kNoBlock)
                    {
                        m_current.rejected++;
                        return;
                    }
                    id<MTLRenderCommandEncoder> e = m_encoder;
                    setPipeline(chosen);
                    [e setViewport:(MTLViewport){ 0, 0, static_cast<double>(m_width), static_cast<double>(m_height), 0, 1 }];
                    [e setScissorRect:rect];
                    [e setCullMode:desc->cull == Cull::Back ? MTLCullModeBack : MTLCullModeNone];
                    [e setFrontFacingWinding:MTLWindingCounterClockwise];
                    [e setTriangleFillMode:MTLTriangleFillModeFill];
                    [e setDepthStencilState:depthState(desc->depthTest, desc->depthWrite, draw.stencil)];
                    [e setStencilReferenceValue:draw.stencilRef];
                    u8 push[kPushBytes] = {};
                    memcpy(push, draw.transform.m, 64);
                    const float cut = write ? 0.5f : 0.0f;
                    memcpy(push + 64, &cut, 4);
                    [e setVertexBytes:push length:kPushBytes atIndex:kMetalPush];
                    [e setFragmentBytes:push length:kPushBytes atIndex:kMetalPush];
                    id<MTLSamplerState> how = sampler(draw.filter, texture->wrap == Wrap::Usual ? Wrap::Clamp : texture->wrap, texture->anisotropy, texture->mips > 1);
                    if (shading)
                    {
                        Images images = defaults();
                        images.set(4, texture->texture, how);
                        extras(images, *shading);
                        bindImages(e, images);
                        bindBlocks(e, 0, 0, 0, values);
                    }
                    else
                    {
                        [e setFragmentTexture:texture->texture atIndex:0];
                        [e setFragmentSamplerState:how atIndex:0];
                    }
                    [e setVertexBuffer:buffer ? buffer->buffer : m_frames[m_frame].stream[draw.first / kStreamVertices] offset:0 atIndex:kMetalVertices];
                    [e drawPrimitives:desc->topology == Topology::Lines ? MTLPrimitiveTypeLine : MTLPrimitiveTypeTriangle vertexStart:buffer ? draw.first : draw.first % kStreamVertices vertexCount:draw.count];
                    m_current.draws++;
                    m_current.vertices += draw.count;
                }
            }

            void endFrame() override
            {
                NX_ASSERT(m_inFrame);
                @autoreleasepool
                {
                    endTarget();
                    endSmooth({});
                    if (m_hdrOn)
                    {
                        endScreen();   // left on: brought back as it is
                        m_hdrOn = false;
                        drawToScreen();
                    }
                    m_inFrame = false;
                    endScreen();
                    // Copied to the layer's picture, and shown.
                    id<CAMetalDrawable> drawable = [m_layer nextDrawable];
                    if (drawable)
                    {
                        id<MTLTexture> shown = [drawable texture];
                        const NSUInteger w = [shown width] < m_width ? [shown width] : m_width, h = [shown height] < m_height ? [shown height] : m_height;
                        if (m_hdr10 && [shown pixelFormat] == kBrightFormat && passShaders(Pass::Present))
                        {
                            // As light, 1 for white, up to the most the display shows.
                            Work into;
                            into.texture = shown;
                            into.format = kBrightFormat;
                            into.width = static_cast<u32>([shown width]);
                            into.height = static_cast<u32>([shown height]);
                            Images images = defaults();
                            images.set(4, m_screen, sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                            const float values[kEffectValues] = { m_paperWhite, m_most, 1 };
                            pass(m_passes[static_cast<u32>(Pass::Present)], images, setValues(values, 0, {}), &into, {}, kReplace);
                        }
                        else
                        {
                            id<MTLBlitCommandEncoder> blit = [m_commands blitCommandEncoder];
                            [blit copyFromTexture:m_screen sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
                                        toTexture:shown destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                            [blit endEncoding];
                        }
                        [m_commands presentDrawable:drawable];
                    }
                    dispatch_semaphore_t inflight = m_inflight;
                    std::atomic<int>* failed = &m_failed;
                    [m_commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
                        if (done.status == MTLCommandBufferStatusError)
                        {
                            failed->store(static_cast<int>(done.error.code), std::memory_order_relaxed);
                        }
                        dispatch_semaphore_signal(inflight);
                    }];
                    [m_commands commit];
                    [m_lastCommands release];
                    m_lastCommands = m_commands;
                    m_commands = nil;
                    m_last = m_current;
                    m_frame = (m_frame + 1) % kFrames;
                    m_frameCount++;
                }
            }

            // --- Three dimensions ---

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
                m.vertices = [m_device newBufferWithBytes:vertices length:vertexCount * sizeof(MeshVertex) options:MTLResourceStorageModeShared];
                m.indices = [m_device newBufferWithBytes:indices length:indexCount * sizeof(u16) options:MTLResourceStorageModeShared];
                if (dynamic)
                {
                    m.spare = [m_device newBufferWithBytes:vertices length:vertexCount * sizeof(MeshVertex) options:MTLResourceStorageModeShared];
                }
                if (m.vertices == nil || m.indices == nil || (dynamic && m.spare == nil))
                {
                    [m.vertices release];
                    [m.indices release];
                    [m.spare release];
                    return {};
                }
                m_bufferBytes += (dynamic ? 2 : 1) * vertexCount * sizeof(MeshVertex) + indexCount * sizeof(u16);
                const Mesh handle = m_meshes.add(m);
                if (!handle)
                {
                    [m.vertices release];
                    [m.indices release];
                    [m.spare release];
                }
                return handle;
            }

            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 vertexCount) override
            {
                MeshSlot* m = m_meshes.get(handle);
                if (m && m->dynamic && vertices && vertexCount <= m->vertexCount)
                {
                    // Not into what the frame still on the GPU draws from: Apple's GPUs tile, and read it late. Once a
                    // frame; again in the same frame, into the same. Between frames, the half swapped to may be the one the
                    // frame before last still reads, so the frames sent are waited for first (they finish in order), as
                    // D3D12 and Vulkan do.
                    if (m->spare && m->swapped != m_frameCount)
                    {
                        if (!m_inFrame && m_lastCommands)
                        {
                            [m_lastCommands waitUntilCompleted];
                        }
                        std::swap(m->vertices, m->spare);
                        m->swapped = m_frameCount;
                    }
                    memcpy([m->vertices contents], vertices, vertexCount * sizeof(MeshVertex));
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= (m->spare ? 2 : 1) * m->vertexCount * sizeof(MeshVertex) + m->indexCount * sizeof(u16);
                    for (size_t i = 0; i < m_blas.size();)
                    {
                        if (m_blas[i].mesh == handle)
                        {
                            [m_blas[i].structure release];
                            m_blas[i] = m_blas.back();
                            m_blas.pop_back();
                        }
                        else
                        {
                            i++;
                        }
                    }
                    [m->vertices release];
                    [m->indices release];
                    [m->spare release];
                    m_meshes.remove(handle);
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                @autoreleasepool
                {
                    ViewUniforms u;
                    fillView(u, view, false);   // the shadow map's rows go down, as Direct3D's do
                    m_eye = Vec3(u.eye[0], u.eye[1], u.eye[2]);
                    m_swarmViewProjection = u.viewProjection;
                    m_swarmRight = view.right.normalized();
                    m_swarmUp = view.up.normalized();
                    m_viewTime = view.time;
                    fillScene(view, m_scene);
                    m_viewDrawn = m_viewDrawn || !m_drawing;
                    const TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                    u.skyInfo[0] = sky ? 1.0f : 0.0f;
                    u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                    if (!m_frames[m_frame].traced)
                    {
                        u.rayInfo[0] = u.rayInfo[1] = 0;   // nothing to trace this frame
                    }
                    m_skyPicture = sky ? view.skyPicture : Texture();
                    const TextureSlot* clusters = view.clusters ? m_textures.get(view.clusters) : nullptr;
                    m_clusterMap = clusters && !clusters->volume ? view.clusters : Texture();
                    u.clusters[0] = m_clusterMap ? 1.0f : 0.0f;
                    m_viewOffset = uniforms(&u, sizeof(u));
                    // Nearer than all that was drawn before it: drawing begins again, its depth cleared.
                    endScreen();
                    beginScreen(nullptr, true, false);
                    m_area = view.area;
                }
            }

            void drawMesh(const MeshDraw& draw) override
            {
                NX_ASSERT(m_inFrame);
                const MeshSlot* m = m_meshes.get(draw.mesh);
                const TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                u32 count = 0;
                if (m == nullptr || texture == nullptr || texture->volume || !meshDrawCount(draw, m->indexCount, count))
                {
                    m_current.rejected++;
                    return;
                }
                @autoreleasepool
                {
                    const u32 copies = m_copies ? m_copyCount : 1;
                    const Program program = m_shadowing ? (m_copies ? Program::ShadowCopies : Program::Shadow) : (m_copies ? Program::MeshCopies : Program::Mesh);
                    const EffectSlot* effect = draw.effect && !m_shadowing && !m_copies ? m_effects.get(draw.effect) : nullptr;
                    effect = effect && effect->kind == EffectKind::Surface ? effect : nullptr;
                    const Layout layout = m_copies ? Layout::MeshCopies : Layout::Mesh;
                    const bool tess = draw.tessellate > 0 && m_tessVs && !m_shadowing && !effect && !m_copies && count >= 3;
                    PipelineKey key = m_shadowing ? shadowKey(m_space[static_cast<u32>(program)], layout)
                                                  : screenKey(effect ? effect->shaders : m_space[static_cast<u32>(program)], layout, static_cast<u32>(draw.blend));
                    if (tess)
                    {
                        key.vs = m_tessVs;
                        key.tess = true;
                    }
                    id<MTLRenderPipelineState> chosen = pipeline(key);
                    if (chosen == nil)
                    {
                        m_current.rejected++;
                        return;
                    }
                    resume();
                    bindSpace(chosen, !m_shadowing && draw.cull == Cull::Back && !draw.lines ? Cull::Back : Cull::None, m_shadowing || draw.depthWrite);
                    [m_encoder setTriangleFillMode:draw.lines && !m_shadowing ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
                    ObjectUniforms u;
                    fillObject(u, draw);
                    const u32 object = uniforms(&u, sizeof(u));
                    const u32 values = effect ? setValues(draw.values, m_viewTime, {}) : 0;
                    if (m_viewOffset == kNoBlock || object == kNoBlock || values == kNoBlock)
                    {
                        m_current.rejected++;
                        return;
                    }
                    const Texture maps[4] = { draw.normalMap, draw.materialMap, draw.emissiveMap, draw.occlusionMap };
                    // A reflection box's picture in the sky's place.
                    const Texture viewSky = m_skyPicture;
                    if (draw.reflection && m_textures.get(draw.reflection))
                    {
                        m_skyPicture = draw.reflection;
                    }
                    Images images = spaceImagesFor(*texture, draw.repeat, draw.physical ? maps : nullptr, draw.volume, effect);
                    m_skyPicture = viewSky;
                    if (tess)
                    {
                        // Tessellation's height map, where particles' places are in theirs.
                        const TextureSlot* h = draw.heightMap ? m_textures.get(draw.heightMap) : nullptr;
                        h = h && !h->volume ? h : m_textures.get(m_white);
                        images.set(16, h->texture, sampler(Filter::Linear, Wrap::Repeat, 0, [h->texture mipmapLevelCount] > 1));
                    }
                    bindImages(m_encoder, images);
                    bindBlocks(m_encoder, m_viewOffset, object, 0, values);
                    [m_encoder setVertexBuffer:m->vertices offset:0 atIndex:kMetalVertices];
                    if (!m_shadowing)
                    {
                        bindRays();
                    }
                    if (m_copies)
                    {
                        Frame& f = m_frames[m_frame];
                        const size_t bytes = static_cast<size_t>(m_copyCount) * sizeof(MeshCopy);
                        if (f.copied + bytes > kCopyBytes)
                        {
                            m_current.rejected++;
                            return;
                        }
                        memcpy(static_cast<u8*>([f.copies contents]) + f.copied, m_copies, bytes);
                        [m_encoder setVertexBuffer:f.copies offset:f.copied atIndex:kMetalCopies];
                        f.copied += (bytes + 15) / 16 * 16;
                    }
                    if (tess)
                    {
                        // Metal has no stage to choose how finely each triangle is cut: the CPU does, as the control
                        // shaders elsewhere do, from the mesh's own vertices (which it shares with the GPU).
                        Frame& f = m_frames[m_frame];
                        const u32 patches = count / 3;
                        const size_t bytes = static_cast<size_t>(patches) * 8;
                        if (f.factored + bytes > kFactorBytes)
                        {
                            m_current.rejected++;
                            return;
                        }
                        const MeshVertex* vertices = static_cast<const MeshVertex*>([m->vertices contents]);
                        const u16* indices = static_cast<const u16*>([m->indices contents]) + draw.first;
                        u16* out = reinterpret_cast<u16*>(static_cast<u8*>([f.factors contents]) + f.factored);
                        const float most = u.tessellation[0], nearest = u.tessellation[1], none = u.tessellation[2];
                        const auto factor = [&](const Vec3& a, const Vec3& b)
                        {
                            const float far = ((a + b) * 0.5f - m_eye).length();
                            float t = (none - far) / std::max(none - nearest, 0.001f);
                            t = t < 0 ? 0 : t > 1 ? 1 : t;
                            const float pieces = most * t;
                            return pieces < 1 ? 1.0f : pieces > 64 ? 64.0f : pieces;
                        };
                        for (u32 p = 0; p < patches; p++)
                        {
                            Vec3 at[3];
                            for (u32 k = 0; k < 3; k++)
                            {
                                const MeshVertex& v = vertices[indices[p * 3 + k]];
                                at[k] = u.world.transformPoint(Vec3(v.x, v.y, v.z));
                            }
                            const float e0 = factor(at[1], at[2]), e1 = factor(at[2], at[0]), e2 = factor(at[0], at[1]);
                            out[p * 4 + 0] = toHalf(e0);
                            out[p * 4 + 1] = toHalf(e1);
                            out[p * 4 + 2] = toHalf(e2);
                            out[p * 4 + 3] = toHalf((e0 + e1 + e2) / 3.0f);
                        }
                        [m_encoder setTessellationFactorBuffer:f.factors offset:f.factored instanceStride:0];
                        f.factored += (bytes + 15) / 16 * 16;
                        [m_encoder drawIndexedPatches:3 patchStart:0 patchCount:patches patchIndexBuffer:nil patchIndexBufferOffset:0
                              controlPointIndexBuffer:m->indices controlPointIndexBufferOffset:static_cast<NSUInteger>(draw.first) * sizeof(u16)
                                        instanceCount:1 baseInstance:0];
                    }
                    else
                    {
                        [m_encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:count indexType:MTLIndexTypeUInt16 indexBuffer:m->indices
                                       indexBufferOffset:static_cast<NSUInteger>(draw.first) * sizeof(u16) instanceCount:copies];
                    }
                    m_current.draws++;
                    m_current.triangles += count / 3 * copies;
                }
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
            bool tessellates() const override { return m_tessVs != nil; }

            // The scene as rays see it this frame: each thing's triangles in a structure of their own (made once, or
            // again each frame for a mesh that moves), and this frame's of them all, where each is.
            bool traceScene(const RayThing* things, u32 count) override
            {
                if (!m_rays || !m_inFrame || m_shadowing || things == nullptr || count > kRayThings)
                {
                    return false;
                }
                if (@available(macOS 13.0, *))
                {
                    @autoreleasepool
                    {
                        return trace(things, count);
                    }
                }
                return false;
            }

            // Into a layer of the shadow map, or (for the faces of a light all round, layers 3 to 8) a quarter of the
            // fourth or fifth.
            bool beginShadows(const Mat4& viewProjection, u32 layer) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                if (layer >= 9 + kShadowTiles || m_shadowMap == nil)
                {
                    return false;
                }
                @autoreleasepool
                {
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
                    MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                    d.depthAttachment.texture = m_shadowMap;
                    d.depthAttachment.slice = slice;
                    d.depthAttachment.loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
                    d.depthAttachment.storeAction = MTLStoreActionStore;
                    d.depthAttachment.clearDepth = 1.0;
                    m_encoder = [[m_commands renderCommandEncoderWithDescriptor:d] retain];
                    m_bound = nil;
                    m_raysBound = false;
                    const double size = tile < 0 ? kShadowSize : kShadowSize / split;
                    const double x = tile < 0 ? 0.0 : (tile % split) * (kShadowSize / split);
                    const double y = tile < 0 ? 0.0 : (tile / split) * (kShadowSize / split);
                    m_shadowViewport = (MTLViewport){ x, y, size, size, 0, 1 };
                    m_shadowing = true;
                    return true;
                }
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadowing);
                @autoreleasepool
                {
                    endScreen();
                    m_shadowing = false;
                    beginScreen(nullptr, false);
                }
            }

            bool capture(u8* pixels, size_t bytes) override
            {
                if (pixels == nullptr || m_screen == nil || bytes < static_cast<size_t>(m_width) * m_height * 4)
                {
                    return false;
                }
                @autoreleasepool
                {
                    const size_t pixel = m_hdr10 ? 8 : 4;   // halves, on a display with more than white
                    const size_t size = static_cast<size_t>(m_width) * m_height * pixel;
                    id<MTLBuffer> read = [m_device newBufferWithLength:size options:MTLResourceStorageModeShared];
                    if (read == nil)
                    {
                        return false;
                    }
                    id<MTLCommandBuffer> once = [m_queue commandBuffer];
                    id<MTLBlitCommandEncoder> blit = [once blitCommandEncoder];
                    [blit copyFromTexture:m_screen sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(m_width, m_height, 1)
                                 toBuffer:read destinationOffset:0 destinationBytesPerRow:m_width * pixel destinationBytesPerImage:size];
                    [blit endEncoding];
                    [once commit];
                    [once waitUntilCompleted];
                    const u8* from = static_cast<const u8*>([read contents]);
                    if (m_hdr10)
                    {
                        halvesToRgba8(static_cast<const u16*>([read contents]), pixels, m_width * m_height * 4);
                        for (size_t i = 0; i < static_cast<size_t>(m_width) * m_height; i++)
                        {
                            pixels[i * 4 + 3] = 255;
                        }
                    }
                    for (size_t i = 0; !m_hdr10 && i < static_cast<size_t>(m_width) * m_height; i++)
                    {
                        pixels[i * 4 + 0] = from[i * 4 + 2];   // b, g, r, a to r, g, b, a
                        pixels[i * 4 + 1] = from[i * 4 + 1];
                        pixels[i * 4 + 2] = from[i * 4 + 0];
                        pixels[i * 4 + 3] = 255;
                    }
                    [read release];
                    return true;
                }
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
                m_layer.displaySyncEnabled = wait && !m_window->hidden ? YES : NO;
            }

            // A display with more than white (EDR): how many times white it can show. Its nits aren't said: white is
            // counted as 200, the brightest as so many times that.
            float headroom() const
            {
                NSScreen* screen = [[m_view window] screen] ? [[m_view window] screen] : [NSScreen mainScreen];
                return screen ? static_cast<float>([screen maximumPotentialExtendedDynamicRangeColorComponentValue]) : 1.0f;
            }

            bool hdrDisplay(float& peak, float& white) override
            {
                const float times = headroom();
                white = 200;
                peak = times * white;
                return times > 1.0f;
            }

            bool setHdrOutput(bool on, float white, float peak) override
            {
                if (on && headroom() <= 1.0f)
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

        private:
            // --- Starting ---

            bool createFrames()
            {
                for (Frame& f : m_frames)
                {
                    f.stream[0] = [m_device newBufferWithLength:kStreamVertices * sizeof(Vertex) options:MTLResourceStorageModeShared];
                    f.uniforms = [m_device newBufferWithLength:kUniformBytes options:MTLResourceStorageModeShared];
                    f.copies = [m_device newBufferWithLength:kCopyBytes options:MTLResourceStorageModeShared];
                    f.factors = [m_device newBufferWithLength:kFactorBytes options:MTLResourceStorageModeShared];
                    if (f.stream[0] == nil || f.uniforms == nil || f.copies == nil || f.factors == nil)
                    {
                        return false;
                    }
                }
                return true;
            }

            bool createFlat()
            {
                char error[2048] = "";
                const char* vertex[1] = { kFlatVertex };
                const char* fragment[1] = { kFlatFragment };
                if (!build(vertex, 1, fragment, 1, m_flat, error, sizeof(error)))
                {
                    NX_ERROR("metal: a shader wouldn't compile: %s", error);
                    return false;
                }
                // Metal's own: the depth of what is drawn, as effects read it.
                NSError* why = nil;
                id<MTLLibrary> library = [m_device newLibraryWithSource:[NSString stringWithUTF8String:kDepthCopy] options:nil error:&why];
                if (library == nil)
                {
                    NX_ERROR("metal: a shader wouldn't compile: %s", why ? [[why localizedDescription] UTF8String] : "");
                    return false;
                }
                m_depthCopyShaders.vs = [library newFunctionWithName:@"screenVertex"];
                m_depthCopyShaders.fs = [library newFunctionWithName:@"depthCopy"];
                [library release];
                return m_depthCopyShaders.vs && m_depthCopyShaders.fs;
            }

            bool createWhite()
            {
                const u8 white[4] = { 255, 255, 255, 255 };
                m_white = createTexture(rgbaTexture(white, 1, 1));
                return static_cast<bool>(m_white);
            }

            bool createScreen(u32 w, u32 h)
            {
                freeWorks();
                [m_screen release];
                [m_depth release];
                // On a display with more than white, light as it is, as the layer is then.
                m_hdr10 = m_hdr10Wanted;
                m_layer.pixelFormat = m_hdr10 ? kBrightFormat : kScreenFormat;
                m_layer.wantsExtendedDynamicRangeContent = m_hdr10 ? YES : NO;
                CGColorSpaceRef linear = m_hdr10 ? CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB) : nullptr;
                m_layer.colorspace = linear;
                if (linear)
                {
                    CGColorSpaceRelease(linear);
                }
                m_screen = picture(screenFormat(), w, h, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                m_depth = picture(kDepthFormat, w, h, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                m_width = w;
                m_height = h;
                m_layer.drawableSize = CGSizeMake(w, h);
                return m_screen && m_depth;
            }

            // --- Rays ---

            bool trace(const RayThing* things, u32 count) API_AVAILABLE(macos(13.0))
            {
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
                    if ((!m_blas[at].built || m->dynamic) && std::find(building.begin(), building.end(), at) == building.end())
                    {
                        building.push_back(at);
                    }
                }
                if (!buildMeshes(building))
                {
                    return false;
                }
                // Each thing where it is, and what it is.
                if (f.instances == nil)
                {
                    f.instances = [m_device newBufferWithLength:kRayThings * sizeof(MTLAccelerationStructureUserIDInstanceDescriptor) options:MTLResourceStorageModeShared];
                    f.records = [m_device newBufferWithLength:kRayThings * sizeof(RayRecord) options:MTLResourceStorageModeShared];
                    if (f.instances == nil || f.records == nil)
                    {
                        return false;
                    }
                }
                MTLAccelerationStructureUserIDInstanceDescriptor* out = static_cast<MTLAccelerationStructureUserIDInstanceDescriptor*>([f.instances contents]);
                RayRecord* records = static_cast<RayRecord*>([f.records contents]);
                NSMutableArray* structures = [NSMutableArray array];
                std::vector<u32> slotOf(m_blas.size(), kNone);
                f.reached.clear();
                u32 placed = 0;
                for (u32 i = 0; i < count; i++)
                {
                    if (which[i] == kNone || !m_blas[which[i]].built)
                    {
                        continue;
                    }
                    const RayThing& t = things[i];
                    const MeshSlot& m = *m_meshes.get(t.mesh);
                    const u32 b = which[i];
                    if (slotOf[b] == kNone)
                    {
                        slotOf[b] = static_cast<u32>([structures count]);
                        [structures addObject:m_blas[b].structure];
                        f.reached.push_back(m_blas[b].structure);
                        f.reached.push_back(m.vertices);
                        f.reached.push_back(m.indices);
                    }
                    MTLAccelerationStructureUserIDInstanceDescriptor& one = out[placed];
                    memset(&one, 0, sizeof(one));
                    for (u32 col = 0; col < 4; col++)
                    {
                        for (u32 row = 0; row < 3; row++)
                        {
                            one.transformationMatrix.columns[col].elements[row] = t.world.m[col * 4 + row];
                        }
                    }
                    one.options = MTLAccelerationStructureInstanceOptionDisableTriangleCulling | MTLAccelerationStructureInstanceOptionOpaque;
                    one.mask = t.glows ? 0x02 : t.standIn ? 0x04 : 0x01;   // shadows are cast by the first, reflections show both
                    one.accelerationStructureIndex = slotOf[b];
                    one.userID = placed;
                    RayRecord& r = records[placed];
                    const float color[4] = { t.color.r, t.color.g, t.color.b, t.color.a };
                    const float emissive[4] = { t.emissive.r, t.emissive.g, t.emissive.b, 0 };
                    memcpy(r.color, color, sizeof(color));
                    memcpy(r.emissive, emissive, sizeof(emissive));
                    r.material[0] = t.metal;
                    r.material[1] = t.rough;
                    memcpy(&r.material[2], &t.first, 4);
                    r.material[3] = 0;
                    const u64 vertices = [m.vertices gpuAddress], indices = [m.indices gpuAddress];
                    r.where[0] = static_cast<u32>(vertices);
                    r.where[1] = static_cast<u32>(vertices >> 32);
                    r.where[2] = static_cast<u32>(indices);
                    r.where[3] = static_cast<u32>(indices >> 32);
                    placed++;
                }
                if (placed == 0)
                {
                    return false;
                }
                // This frame's scene, of them all.
                MTLInstanceAccelerationStructureDescriptor* top = [MTLInstanceAccelerationStructureDescriptor descriptor];
                top.instanceDescriptorBuffer = f.instances;
                top.instanceCount = placed;
                top.instancedAccelerationStructures = structures;
                top.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeUserID;
                const MTLAccelerationStructureSizes sizes = [m_device accelerationStructureSizesWithDescriptor:top];
                if (f.scene == nil || f.sceneSize < sizes.accelerationStructureSize)
                {
                    [f.scene release];
                    f.sceneSize = sizes.accelerationStructureSize + sizes.accelerationStructureSize / 2;
                    f.scene = [m_device newAccelerationStructureWithSize:f.sceneSize];
                }
                if (f.scene == nil || !scratchOf(sizes.buildScratchBufferSize))
                {
                    f.sceneSize = 0;
                    return false;
                }
                id<MTLAccelerationStructureCommandEncoder> e = [m_commands accelerationStructureCommandEncoder];
                [e buildAccelerationStructure:f.scene descriptor:top scratchBuffer:m_scratch scratchBufferOffset:0];
                [e endEncoding];
                f.traced = true;
                return true;
            }

            // Meshes' structures, built (again) in one go, each with scratch of its own.
            bool buildMeshes(const std::vector<u32>& building) API_AVAILABLE(macos(13.0))
            {
                if (building.empty())
                {
                    return true;
                }
                std::vector<MTLPrimitiveAccelerationStructureDescriptor*> made;
                std::vector<size_t> scratchAt;
                size_t scratch = 0;
                for (u32 at : building)
                {
                    Blas& b = m_blas[at];
                    const MeshSlot& m = *m_meshes.get(b.mesh);
                    MTLAccelerationStructureTriangleGeometryDescriptor* g = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
                    g.vertexBuffer = m.vertices;
                    g.vertexStride = sizeof(MeshVertex);
                    g.vertexFormat = MTLAttributeFormatFloat3;
                    g.indexBuffer = m.indices;
                    g.indexBufferOffset = static_cast<NSUInteger>(b.first) * sizeof(u16);
                    g.indexType = MTLIndexTypeUInt16;
                    g.triangleCount = b.count / 3;
                    g.opaque = YES;
                    MTLPrimitiveAccelerationStructureDescriptor* d = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
                    d.geometryDescriptors = @[ g ];
                    if (m.dynamic)
                    {
                        d.usage = MTLAccelerationStructureUsagePreferFastBuild;
                    }
                    const MTLAccelerationStructureSizes sizes = [m_device accelerationStructureSizesWithDescriptor:d];
                    if (b.structure == nil || b.size < sizes.accelerationStructureSize)
                    {
                        [b.structure release];
                        b.size = sizes.accelerationStructureSize;
                        b.structure = [m_device newAccelerationStructureWithSize:b.size];
                        b.built = false;
                        if (b.structure == nil)
                        {
                            b.size = 0;
                            return false;
                        }
                    }
                    made.push_back(d);
                    scratchAt.push_back(scratch);
                    scratch += (sizes.buildScratchBufferSize + 255) / 256 * 256;
                }
                if (!scratchOf(scratch))
                {
                    return false;
                }
                id<MTLAccelerationStructureCommandEncoder> e = [m_commands accelerationStructureCommandEncoder];
                for (size_t k = 0; k < building.size(); k++)
                {
                    [e buildAccelerationStructure:m_blas[building[k]].structure descriptor:made[k] scratchBuffer:m_scratch scratchBufferOffset:scratchAt[k]];
                    m_blas[building[k]].built = true;
                }
                [e endEncoding];
                return true;
            }

            bool scratchOf(size_t bytes)
            {
                if (m_scratch && [m_scratch length] >= bytes)
                {
                    return true;
                }
                [m_scratch release];
                m_scratch = [m_device newBufferWithLength:std::max<size_t>(bytes + bytes / 2, 65536) options:MTLResourceStorageModePrivate];
                return m_scratch != nil;
            }

            // The scene, each thing's record, and what they reach, for this encoder's draws: once each.
            void bindRays()
            {
                const Frame& f = m_frames[m_frame];
                if (!f.traced || m_raysBound || m_encoder == nil)
                {
                    return;
                }
                if (@available(macOS 13.0, *))
                {
                    [m_encoder setFragmentBuffer:f.records offset:0 atIndex:kMetalRecords];
                    [m_encoder setFragmentAccelerationStructure:f.scene atBufferIndex:kMetalScene];
                    [m_encoder useResources:f.reached.data() count:f.reached.size() usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
                    m_raysBound = true;
                }
            }

            // --- Shaders ---

            // Two shaders, OpenGL's GLSL made Metal's, compiled together.
            bool build(const char* const* vertex, u32 vertexCount, const char* const* fragment, u32 fragmentCount, Shaders& out, char* error, size_t errorSize,
                       bool rays = false)
            {
                const std::string vs = vulkanShader(vertex, vertexCount), fs = vulkanShader(fragment, fragmentCount, rays);
                std::vector<u32> v, f;
                std::string vm, fm;
                if (!compile(vs.c_str(), fs.c_str(), v, f, error, errorSize) || !toMetal(v, false, vm, error, errorSize) || !toMetal(f, true, fm, error, errorSize))
                {
                    return false;
                }
                out.vs = function(vm, error, errorSize);
                out.fs = out.vs ? function(fm, error, errorSize) : nil;
                if (out.vs == nil || out.fs == nil)
                {
                    freeShaders(out);
                    return false;
                }
                return true;
            }

            id<MTLFunction> function(const std::string& source, char* error, size_t errorSize)
            {
                NSError* why = nil;
                id<MTLLibrary> library = [m_device newLibraryWithSource:[NSString stringWithUTF8String:source.c_str()] options:nil error:&why];
                if (library == nil)
                {
                    snprintf(error, errorSize, "metal: %s", why ? [[why localizedDescription] UTF8String] : "no library");
                    return nil;
                }
                id<MTLFunction> f = [library newFunctionWithName:@"main0"];
                [library release];
                if (f == nil)
                {
                    snprintf(error, errorSize, "metal: no main0");
                }
                return f;
            }

            static void freeShaders(Shaders& s)
            {
                [s.vs release];
                [s.fs release];
                s = Shaders();
            }

            bool createSpace()
            {
                using namespace shaders;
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
                    if (!build(vertex, 3, fragment, 4, m_space[p], error, sizeof(error), m_rays))
                    {
                        if (m_rays)
                        {
                            // Without rays, then, as everywhere else.
                            NX_WARN("metal: space's shader %u wouldn't compile with rays: %.1500s", p, error);
                            for (Shaders& s : m_space)
                            {
                                freeShaders(s);
                            }
                            m_rays = false;
                            p = static_cast<u32>(-1);
                            continue;
                        }
                        NX_ERROR("metal: space's shader %u wouldn't compile: %.1500s", p, error);
                        return false;
                    }
                }
                // Tessellation: the mesh's evaluation shader as a post-tessellation vertex function. None is no fault.
                {
                    const char* parts[4] = { kMeshCommon, kMeshTessFactor, kMeshTessEvaluationMetalIn, kMeshTessEvaluation };
                    const std::string source = vulkanShader(parts, 4);
                    std::vector<u32> words;
                    std::string msl;
                    if (compileEvaluation(source.c_str(), words, error, sizeof(error)) && toMetalEvaluation(words, msl, error, sizeof(error)))
                    {
                        m_tessVs = function(msl, error, sizeof(error));
                    }
                    if (m_tessVs == nil)
                    {
                        NX_WARN("metal: tessellation's shader wouldn't compile, so it is off: %.1500s", error);
                    }
                }
                // The shadow map: the sun far and near, a spotlight, and a light all round's six faces in two more.
                MTLTextureDescriptor* map = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kShadowFormat width:kShadowSize height:kShadowSize mipmapped:NO];
                map.textureType = MTLTextureType2DArray;
                map.arrayLength = kShadowSlices;
                map.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
                map.storageMode = MTLStorageModePrivate;
                m_shadowMap = [m_device newTextureWithDescriptor:map];
                // Compared as it is read, softened between pixels.
                MTLSamplerDescriptor* compare = [[MTLSamplerDescriptor new] autorelease];
                compare.minFilter = compare.magFilter = MTLSamplerMinMagFilterLinear;
                compare.sAddressMode = compare.tAddressMode = compare.rAddressMode = MTLSamplerAddressModeClampToEdge;
                compare.compareFunction = MTLCompareFunctionLessEqual;
                m_shadowSampler = [m_device newSamplerStateWithDescriptor:compare];
                // A volume of one white pixel, for draws that have none.
                const u8 white[4] = { 255, 255, 255, 255 };
                m_volume = volume(white, 1, 1, 1);
                if (m_shadowMap == nil || m_shadowSampler == nil || m_volume == nil)
                {
                    return false;
                }
                // The shadow map's layers, ready to be read before anything is drawn into them: as far as can be.
                id<MTLCommandBuffer> once = [m_queue commandBuffer];
                for (u32 i = 0; i < kShadowSlices; i++)
                {
                    MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                    d.depthAttachment.texture = m_shadowMap;
                    d.depthAttachment.slice = i;
                    d.depthAttachment.loadAction = MTLLoadActionClear;
                    d.depthAttachment.storeAction = MTLStoreActionStore;
                    d.depthAttachment.clearDepth = 1.0;
                    [[once renderCommandEncoderWithDescriptor:d] endEncoding];
                }
                [once commit];
                return true;
            }

            // OpenGL's passes over the screen, compiled when first wanted.
            bool passShaders(Pass which)
            {
                using namespace shaders;
                const u32 p = static_cast<u32>(which);
                if (m_passes[p].fs)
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
                if (!build(vertex, 2, fragment, 4, m_passes[p], error, sizeof(error)))
                {
                    NX_ERROR("metal: pass %u wouldn't compile: %.1500s", p, error);
                    return false;
                }
                return true;
            }

            bool swarmShaders()
            {
                if (m_swarmTried)
                {
                    return m_swarmShaders[2].fs != nil;
                }
                m_swarmTried = true;
                using namespace shaders;
                // A point is as big as the shader says, in Metal: one pixel.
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
                    if (!build(parts[i][0], 2, parts[i][1], 2, m_swarmShaders[i], error, sizeof(error)))
                    {
                        NX_ERROR("metal: particles: %.1500s", error);
                        for (Shaders& s : m_swarmShaders)
                        {
                            freeShaders(s);
                        }
                        return false;
                    }
                }
                return true;
            }

            // --- Pipelines ---

            // Into what is being drawn into, with its depth and stencil, as many samples as it has.
            PipelineKey screenKey(const Shaders& shaders, Layout layout, u32 blend) const
            {
                PipelineKey key;
                key.vs = shaders.vs;
                key.fs = shaders.fs;
                key.layout = layout;
                key.formats[0] = m_colorFormat;
                key.blend = blend;
                key.samples = m_samples;
                key.depth = kDepthFormat;
                return key;
            }

            PipelineKey shadowKey(const Shaders& shaders, Layout layout) const
            {
                PipelineKey key;
                key.vs = shaders.vs;
                key.fs = shaders.fs;
                key.layout = layout;
                key.colors = 0;
                key.depth = kShadowFormat;
                return key;
            }

            static MTLVertexDescriptor* vertexLayout(Layout layout)
            {
                MTLVertexDescriptor* d = [MTLVertexDescriptor vertexDescriptor];
                const auto attribute = [&](u32 at, MTLVertexFormat format, u32 offset, u32 buffer)
                {
                    d.attributes[at].format = format;
                    d.attributes[at].offset = offset;
                    d.attributes[at].bufferIndex = buffer;
                };
                switch (layout)
                {
                case Layout::Flat:
                    attribute(0, MTLVertexFormatFloat3, 0, kMetalVertices);
                    attribute(1, MTLVertexFormatUChar4Normalized, 12, kMetalVertices);
                    attribute(2, MTLVertexFormatFloat2, 16, kMetalVertices);
                    d.layouts[kMetalVertices].stride = sizeof(Vertex);
                    break;
                case Layout::Mesh:
                case Layout::MeshCopies:
                    attribute(0, MTLVertexFormatFloat3, 0, kMetalVertices);
                    attribute(1, MTLVertexFormatFloat3, 12, kMetalVertices);
                    attribute(2, MTLVertexFormatUChar4Normalized, 24, kMetalVertices);
                    attribute(3, MTLVertexFormatFloat2, 28, kMetalVertices);
                    d.layouts[kMetalVertices].stride = sizeof(MeshVertex);
                    if (layout == Layout::MeshCopies)
                    {
                        for (u32 k = 0; k < 5; k++)
                        {
                            attribute(4 + k, MTLVertexFormatFloat4, k * 16, kMetalCopies);
                        }
                        d.layouts[kMetalCopies].stride = sizeof(MeshCopy);
                        d.layouts[kMetalCopies].stepFunction = MTLVertexStepFunctionPerInstance;
                    }
                    break;
                case Layout::Fresh:
                    attribute(0, MTLVertexFormatFloat4, 0, kMetalVertices);
                    attribute(1, MTLVertexFormatFloat4, 16, kMetalVertices);
                    d.layouts[kMetalVertices].stride = sizeof(SwarmStart);
                    break;
                default:
                    return nil;
                }
                return d;
            }

            // Made as it is first wanted, then kept.
            id<MTLRenderPipelineState> pipeline(const PipelineKey& key)
            {
                if (key.vs == nil || key.fs == nil)
                {
                    return nil;
                }
                for (const Cached& c : m_cache)
                {
                    if (c.key == key)
                    {
                        return c.state;
                    }
                }
                MTLRenderPipelineDescriptor* d = [[MTLRenderPipelineDescriptor new] autorelease];
                d.vertexFunction = key.vs;
                d.fragmentFunction = key.fs;
                d.vertexDescriptor = vertexLayout(key.layout);
                d.rasterSampleCount = key.samples;
                for (u32 i = 0; i < key.colors; i++)
                {
                    d.colorAttachments[i].pixelFormat = key.formats[i];
                    blendInto(d.colorAttachments[i], key.blend, key.write);
                }
                d.depthAttachmentPixelFormat = key.depth;
                d.stencilAttachmentPixelFormat = key.depth == kDepthFormat ? kDepthFormat : MTLPixelFormatInvalid;
                if (key.points)
                {
                    d.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
                }
                if (key.tess)
                {
                    // Each triangle a patch of three of the mesh's vertices, cut as the factors the CPU wrote say.
                    d.vertexDescriptor.layouts[kMetalVertices].stepFunction = MTLVertexStepFunctionPerPatchControlPoint;
                    d.tessellationPartitionMode = MTLTessellationPartitionModeFractionalOdd;
                    d.maxTessellationFactor = 64;
                    d.tessellationFactorFormat = MTLTessellationFactorFormatHalf;
                    d.tessellationFactorStepFunction = MTLTessellationFactorStepFunctionPerPatch;
                    d.tessellationControlPointIndexType = MTLTessellationControlPointIndexTypeUInt16;
                    d.tessellationOutputWindingOrder = MTLWindingCounterClockwise;
                }
                NSError* why = nil;
                id<MTLRenderPipelineState> state = [m_device newRenderPipelineStateWithDescriptor:d error:&why];
                if (state == nil)
                {
                    NX_ERROR("metal: a pipeline wouldn't be made: %s", why ? [[why localizedDescription] UTF8String] : "");
                    return nil;
                }
                m_cache.push_back({ key, state });
                return state;
            }

            // How depth and stencil are tested: kept, one for each way.
            id<MTLDepthStencilState> depthState(bool test, bool write, Stencil stencil)
            {
                const u32 key = ((test ? 1 : 0) * 2 + (write ? 1 : 0)) * 4 + static_cast<u32>(stencil);
                if (m_depthStates[key])
                {
                    return m_depthStates[key];
                }
                MTLDepthStencilDescriptor* d = [[MTLDepthStencilDescriptor new] autorelease];
                d.depthCompareFunction = test ? MTLCompareFunctionLessEqual : MTLCompareFunctionAlways;
                d.depthWriteEnabled = write ? YES : NO;
                if (stencil != Stencil::None)
                {
                    MTLStencilDescriptor* s = [[MTLStencilDescriptor new] autorelease];
                    s.stencilCompareFunction = stencil == Stencil::Write ? MTLCompareFunctionAlways : stencil == Stencil::Inside ? MTLCompareFunctionEqual : MTLCompareFunctionNotEqual;
                    s.depthStencilPassOperation = stencil == Stencil::Write ? MTLStencilOperationReplace : MTLStencilOperationKeep;
                    s.readMask = 0xFF;
                    s.writeMask = stencil == Stencil::Write ? 0xFF : 0;
                    d.frontFaceStencil = s;
                    d.backFaceStencil = s;
                }
                m_depthStates[key] = [m_device newDepthStencilStateWithDescriptor:d];
                return m_depthStates[key];
            }

            id<MTLSamplerState> sampler(Filter filter, Wrap wrap, u32 anisotropy, bool mips)
            {
                const u32 a = anisotropy > 16 ? 16 : anisotropy;
                const u32 key = ((static_cast<u32>(filter) * 4 + static_cast<u32>(wrap)) * 17 + a) * 2 + (mips ? 1 : 0);
                if (key < kSamplers && m_samplers[key])
                {
                    return m_samplers[key];
                }
                MTLSamplerDescriptor* d = [[MTLSamplerDescriptor new] autorelease];
                d.minFilter = d.magFilter = filter == Filter::Nearest ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
                d.mipFilter = !mips ? MTLSamplerMipFilterNotMipmapped : filter == Filter::Nearest ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
                const MTLSamplerAddressMode address = wrap == Wrap::Repeat ? MTLSamplerAddressModeRepeat : wrap == Wrap::Mirror ? MTLSamplerAddressModeMirrorRepeat : MTLSamplerAddressModeClampToEdge;
                d.sAddressMode = d.tAddressMode = d.rAddressMode = address;
                d.maxAnisotropy = a > 1 ? a : 1;
                id<MTLSamplerState> s = [m_device newSamplerStateWithDescriptor:d];
                if (key < kSamplers)
                {
                    m_samplers[key] = s;
                }
                else
                {
                    [s autorelease];
                }
                return s;
            }

            // --- Pictures ---

            id<MTLTexture> picture(MTLPixelFormat format, u32 width, u32 height, MTLTextureUsage usage, u32 samples = 1)
            {
                MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
                d.usage = usage;
                d.storageMode = MTLStorageModePrivate;
                if (samples > 1)
                {
                    d.textureType = MTLTextureType2DMultisample;
                    d.sampleCount = samples;
                }
                return [m_device newTextureWithDescriptor:d];
            }

            id<MTLTexture> volume(const u8* pixels, u32 width, u32 height, u32 depth)
            {
                MTLTextureDescriptor* d = [[MTLTextureDescriptor new] autorelease];
                d.textureType = MTLTextureType3D;
                d.pixelFormat = MTLPixelFormatRGBA8Unorm;
                d.width = width;
                d.height = height;
                d.depth = depth;
                d.usage = MTLTextureUsageShaderRead;
                d.storageMode = MTLStorageModePrivate;
                id<MTLTexture> t = [m_device newTextureWithDescriptor:d];
                const size_t bytes = static_cast<size_t>(width) * height * depth * 4;
                id<MTLBuffer> staging = t ? [m_device newBufferWithBytes:pixels length:bytes options:MTLResourceStorageModeShared] : nil;
                if (staging == nil)
                {
                    [t release];
                    return nil;
                }
                id<MTLCommandBuffer> once = [m_queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [once blitCommandEncoder];
                [blit copyFromBuffer:staging sourceOffset:0 sourceBytesPerRow:width * 4 sourceBytesPerImage:static_cast<size_t>(width) * height * 4 sourceSize:MTLSizeMake(width, height, depth)
                           toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                [blit endEncoding];
                [once commit];
                [staging release];
                return t;
            }

            // The pixels in, and the smaller copies made from them. Committed at once, so that it is done before what
            // the frame being drawn does; the command buffer keeps the pixels until then.
            bool copyIn(TextureSlot& t, const u8* pixels)
            {
                const size_t bytes = pixelBytes(t.format, t.fullWidth, t.fullHeight);
                id<MTLBuffer> staging = [m_device newBufferWithBytes:pixels length:bytes options:MTLResourceStorageModeShared];
                if (staging == nil)
                {
                    return false;
                }
                const u32 across = t.format == PixelFormat::Rgba8 ? t.fullWidth * 4 : (t.fullWidth + 3) / 4 * (t.format == PixelFormat::Bc1 ? 8 : 16);
                id<MTLCommandBuffer> once = [m_queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [once blitCommandEncoder];
                [blit copyFromBuffer:staging sourceOffset:0 sourceBytesPerRow:across sourceBytesPerImage:bytes sourceSize:MTLSizeMake(t.fullWidth, t.fullHeight, 1)
                           toTexture:t.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                if (t.mips > 1)
                {
                    [blit generateMipmapsForTexture:t.texture];
                }
                [blit endEncoding];
                [once commit];
                [staging release];
                return true;
            }

            // See-through black, at once.
            bool clearPicture(id<MTLTexture> t)
            {
                MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                d.colorAttachments[0].texture = t;
                d.colorAttachments[0].loadAction = MTLLoadActionClear;
                d.colorAttachments[0].storeAction = MTLStoreActionStore;
                d.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
                id<MTLCommandBuffer> once = [m_queue commandBuffer];
                [[once renderCommandEncoderWithDescriptor:d] endEncoding];
                [once commit];
                return true;
            }

            bool makeWork(Work& w, MTLPixelFormat format, u32 width, u32 height)
            {
                w.texture = picture(format, width, height, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                if (w.texture == nil)
                {
                    return false;
                }
                w.format = format;
                w.width = width;
                w.height = height;
                return clearPicture(w.texture);
            }

            static void freeWork(Work& w)
            {
                [w.texture release];
                w = Work();
            }

            bool makeSmooth(Smooth& m, u32 samples)
            {
                m.color.texture = picture(m_colorFormat, m_width, m_height, MTLTextureUsageRenderTarget, samples);
                m.depth.texture = picture(kDepthFormat, m_width, m_height, MTLTextureUsageRenderTarget, samples);
                if (m.color.texture == nil || m.depth.texture == nil)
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

            // Room for what effects read from, made when the first is used, the screen's size.
            bool copyTargets()
            {
                if (m_copyTried)
                {
                    return m_copyFine;
                }
                m_copyTried = true;
                m_copyFine = passShaders(Pass::Blur) && passShaders(Pass::Copy) && makeWork(m_copy, screenFormat(), m_width, m_height);
                u32 width = m_width, height = m_height;
                for (Work& b : m_blurs)
                {
                    width = width > 2 ? width / 2 : 1;
                    height = height > 2 ? height / 2 : 1;
                    m_copyFine = m_copyFine && makeWork(b, MTLPixelFormatRG11B10Float, width, height);
                }
                return m_copyFine;
            }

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
                    m_workFine = passShaders(static_cast<Pass>(p));
                }
                m_workFine = m_workFine && makeWork(m_work, kScreenFormat, m_width, m_height) && makeWork(m_meter, kBrightFormat, 1, 1) && depthCopy();
                return m_workFine;
            }

            bool depthCopy()
            {
                if (m_depthCopy.texture)
                {
                    return true;
                }
                if (m_depthCopyTried)
                {
                    return false;
                }
                m_depthCopyTried = true;
                // White, as far as can be, until a view is drawn.
                id<MTLTexture> t = picture(MTLPixelFormatR32Float, m_width, m_height, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                if (t == nil)
                {
                    return false;
                }
                m_depthCopy.texture = t;
                m_depthCopy.format = MTLPixelFormatR32Float;
                m_depthCopy.width = m_width;
                m_depthCopy.height = m_height;
                return true;
            }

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

            // --- The screen's drawing, stopped and begun again around what is drawn elsewhere ---

            // Into the screen, or the picture being drawn into. clear: the colour to clear it to; otherwise it goes on
            // from what it has. Depth and stencil are cleared too, or kept.
            void beginScreen(const Color* clear, bool clearDepth)
            {
                beginScreen(clear, clearDepth, clearDepth);
            }

            void beginScreen(const Color* clear, bool clearDepth, bool clearStencil)
            {
                MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                d.colorAttachments[0].texture = m_color;
                d.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
                d.colorAttachments[0].storeAction = MTLStoreActionStore;
                if (clear)
                {
                    d.colorAttachments[0].clearColor = MTLClearColorMake(clear->r, clear->g, clear->b, clear->a);
                }
                d.depthAttachment.texture = m_drawDepth;
                d.depthAttachment.loadAction = clearDepth ? MTLLoadActionClear : MTLLoadActionLoad;
                d.depthAttachment.storeAction = MTLStoreActionStore;
                d.depthAttachment.clearDepth = 1.0;
                d.stencilAttachment.texture = m_drawDepth;
                d.stencilAttachment.loadAction = clearStencil ? MTLLoadActionClear : MTLLoadActionLoad;
                d.stencilAttachment.storeAction = MTLStoreActionStore;
                d.stencilAttachment.clearStencil = 0;
                m_encoder = [[m_commands renderCommandEncoderWithDescriptor:d] retain];
                m_bound = nil;
                m_raysBound = false;
            }

            void endScreen()
            {
                if (m_encoder)
                {
                    [m_encoder endEncoding];
                    [m_encoder release];
                    m_encoder = nil;
                    m_bound = nil;
                    m_raysBound = false;
                }
            }

            void resume()
            {
                if (m_encoder == nil)
                {
                    beginScreen(nullptr, false);
                }
            }

            void drawToScreen()
            {
                m_color = m_hdrOn ? m_hdr.texture : m_screen;
                m_colorFormat = m_hdrOn ? kBrightFormat : screenFormat();
                m_drawDepth = m_depth;
            }

            // What the frame has drawn so far, run and waited for; the frame goes on in new commands.
            void flush()
            {
                [m_commands commit];
                [m_commands waitUntilCompleted];
                [m_commands release];
                m_commands = [[m_queue commandBuffer] retain];
            }

            void setPipeline(id<MTLRenderPipelineState> state)
            {
                if (m_bound != state)
                {
                    [m_encoder setRenderPipelineState:state];
                    m_bound = state;
                }
            }

            MTLScissorRect scissorOf(const Scissor& s) const
            {
                const ClipRect c = clampScissor(s, m_width, m_height);
                return { static_cast<NSUInteger>(c.x), static_cast<NSUInteger>(c.y), static_cast<NSUInteger>(c.width), static_cast<NSUInteger>(c.height) };
            }

            // What every draw in space has the same: its viewport (the view's area, or the shadow map's), and how
            // depth is tested.
            void bindSpace(id<MTLRenderPipelineState> chosen, Cull cull, bool depthWrite)
            {
                setPipeline(chosen);
                id<MTLRenderCommandEncoder> e = m_encoder;
                if (m_shadowing)
                {
                    [e setViewport:m_shadowViewport];
                    [e setScissorRect:(MTLScissorRect){ 0, 0, kShadowSize, kShadowSize }];
                    [e setDepthBias:4.0f slopeScale:2.0f clamp:0.0f];   // pushed away a little, so that a surface doesn't shade itself
                    [e setDepthClipMode:MTLDepthClipModeClamp];          // shadows from what is behind the light
                }
                else
                {
                    const Scissor a = m_area.enabled ? m_area : Scissor{ true, 0, 0, static_cast<i32>(m_width), static_cast<i32>(m_height) };
                    [e setViewport:(MTLViewport){ static_cast<double>(a.x), static_cast<double>(a.y), static_cast<double>(a.width), static_cast<double>(a.height), 0, 1 }];
                    MTLScissorRect rect = scissorOf(a);
                    if (rect.width == 0 || rect.height == 0)
                    {
                        rect = { 0, 0, 1, 1 };
                    }
                    [e setScissorRect:rect];
                    [e setDepthBias:0 slopeScale:0 clamp:0];
                    [e setDepthClipMode:MTLDepthClipModeClip];
                }
                [e setCullMode:cull == Cull::Back ? MTLCullModeBack : MTLCullModeNone];
                [e setFrontFacingWinding:MTLWindingCounterClockwise];
                [e setTriangleFillMode:MTLTriangleFillModeFill];
                [e setDepthStencilState:depthState(true, depthWrite, Stencil::None)];
                [e setStencilReferenceValue:0];
            }

            // A block for the shaders, in this frame's ring: its offset, or kNoBlock when the ring is full, and then what
            // would have used it is refused rather than reading another draw's block.
            u32 uniforms(const void* data, size_t size)
            {
                Frame& f = m_frames[m_frame];
                const size_t at = (f.used + kAlign - 1) / kAlign * kAlign;
                // Most blocks fit in kBlockBytes; a view's, with all its lights, takes more. Whatever is bound where the
                // view's block goes can be read as far as a view's, so that much is left free at the end.
                const size_t room = size > kBlockBytes ? (size + kAlign - 1) / kAlign * kAlign : kBlockBytes;
                if (at + room + sizeof(ViewUniforms) > kUniformBytes)
                {
                    if (f.used < kUniformBytes)
                    {
                        NX_WARN("metal: more blocks of uniforms in a frame than there is room for; the rest of the frame's are refused");
                        f.used = kUniformBytes;   // said once a frame
                    }
                    return kNoBlock;
                }
                u8* to = static_cast<u8*>([f.uniforms contents]) + at;
                memset(to, 0, room);
                memcpy(to, data, size);
                f.used = at + room;
                return static_cast<u32>(at);
            }

            void bindBlocks(id<MTLRenderCommandEncoder> e, u32 view, u32 object, u32 field, u32 values)
            {
                id<MTLBuffer> ring = m_frames[m_frame].uniforms;
                const u32 offsets[kBlocks] = { view, object, field, values };
                for (u32 b = 0; b < kBlocks; b++)
                {
                    [e setVertexBuffer:ring offset:offsets[b] atIndex:b];
                    [e setFragmentBuffer:ring offset:offsets[b] atIndex:b];
                }
            }

            void bindImages(id<MTLRenderCommandEncoder> e, const Images& images)
            {
                [e setVertexTextures:images.textures withRange:NSMakeRange(kBlocks, kImages)];
                [e setFragmentTextures:images.textures withRange:NSMakeRange(kBlocks, kImages)];
                [e setVertexSamplerStates:images.samplers withRange:NSMakeRange(0, kImages)];
                [e setFragmentSamplerStates:images.samplers withRange:NSMakeRange(0, kImages)];
            }

            // What every draw binds, from 4 on: white, the shadow map and a white volume, unless a draw says.
            Images defaults()
            {
                Images images;
                id<MTLTexture> white = m_textures.get(m_white)->texture;
                id<MTLSamplerState> usual = sampler(Filter::Linear, Wrap::Clamp, 0, false);
                for (u32 b = kBlocks; b < kSpaceBindings; b++)
                {
                    images.set(b, white, usual);
                }
                images.set(5, m_shadowMap, m_shadowSampler);
                images.set(6, m_volume, sampler(Filter::Linear, Wrap::Repeat, 0, false));
                return images;
            }

            void extras(Images& images, const EffectSlot& effect)
            {
                id<MTLSamplerState> repeat = sampler(Filter::Linear, Wrap::Repeat, 0, false);
                for (u32 i = 0; i < 2; i++)
                {
                    const TextureSlot* t = effect.extras[i] && effect.extras[i] != m_drawing ? m_textures.get(effect.extras[i]) : nullptr;
                    if (t && !t->volume)
                    {
                        images.set(12 + i, t->texture, repeat);
                    }
                }
            }

            Images spaceImagesFor(const TextureSlot& texture, bool repeat, const Texture* maps, Texture volumeOf, const EffectSlot* effect)
            {
                const TextureSlot* sky = m_skyPicture ? m_textures.get(m_skyPicture) : nullptr;
                id<MTLSamplerState> usual = sampler(Filter::Linear, repeat ? Wrap::Repeat : Wrap::Clamp, texture.anisotropy, texture.mips > 1);
                Images images = defaults();
                images.set(4, texture.texture, usual);
                for (u32 k = 0; k < 4; k++)
                {
                    const TextureSlot* t = maps && maps[k] && maps[k] != m_drawing ? m_textures.get(maps[k]) : nullptr;
                    if (t && !t->volume)
                    {
                        images.set(7 + k, t->texture, usual);
                    }
                }
                if (sky && !sky->volume)
                {
                    images.set(11, sky->texture, sampler(Filter::Linear, Wrap::Repeat, 0, sky->mips > 1));
                }
                if (const TextureSlot* v = volumeOf ? m_textures.get(volumeOf) : nullptr)
                {
                    if (v->volume)
                    {
                        images.set(6, v->texture, sampler(Filter::Linear, Wrap::Repeat, 0, false));
                    }
                }
                if (effect)
                {
                    extras(images, *effect);
                }
                // Each part of the view's lights, where particles' speeds are in theirs: read pixel by pixel.
                if (const TextureSlot* c = m_clusterMap ? m_textures.get(m_clusterMap) : nullptr)
                {
                    images.set(17, c->texture, sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                }
                return images;
            }

            // Over the whole view, for the sky and shapes by distance: OpenGL's screen pass.
            bool screen(Program program, const void* field, size_t size)
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                @autoreleasepool
                {
                    id<MTLRenderPipelineState> chosen = pipeline(screenKey(m_space[static_cast<u32>(program)], Layout::None, static_cast<u32>(Blend::None)));
                    if (chosen == nil)
                    {
                        return false;
                    }
                    resume();
                    bindSpace(chosen, Cull::None, program == Program::Field);
                    const u32 at = field ? uniforms(field, size) : 0;
                    if (m_viewOffset == kNoBlock || at == kNoBlock)
                    {
                        m_current.rejected++;
                        return false;
                    }
                    bindImages(m_encoder, spaceImagesFor(*m_textures.get(m_white), false, nullptr, {}, nullptr));
                    bindBlocks(m_encoder, m_viewOffset, 0, at, 0);
                    [m_encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                    m_current.draws++;
                    return true;
                }
            }

            // --- Effects' passes ---

            Images imagesOf(const Work& w)
            {
                Images images = defaults();
                images.set(4, w.texture, sampler(Filter::Linear, Wrap::Clamp, 0, false));
                return images;
            }

            id<MTLTexture> depthImage()
            {
                return m_viewDrawn && m_depthCopy.texture ? m_depthCopy.texture : m_textures.get(m_white)->texture;
            }

            Images spaceImages(const Work* extra)
            {
                Images images = imagesOf(m_copy);
                images.set(14, depthImage(), sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                if (extra)
                {
                    images.set(15, extra->texture, sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                }
                return images;
            }

            // A picture over a target, or (to none) over what is being drawn into: OpenGL's pass. Only the view's area,
            // if it has one; only part of that is changed, if there is a clip.
            void pass(const Shaders& shaders, const Images& images, u32 values, const Work* to, const Scissor& area, u32 how, const Scissor& clip = {})
            {
                const MTLPixelFormat format = to ? to->format : m_colorFormat;
                const u32 width = to ? to->width : m_width, height = to ? to->height : m_height;
                PipelineKey key;
                key.vs = shaders.vs;
                key.fs = shaders.fs;
                key.formats[0] = format;
                key.blend = how;
                id<MTLRenderPipelineState> chosen = pipeline(key);
                if (chosen == nil || values == kNoBlock)
                {
                    return;
                }
                i32 left = 0, top = 0, right = static_cast<i32>(width), bottom = static_cast<i32>(height);
                if (clip.enabled)
                {
                    left = clip.x > 0 ? clip.x : 0;
                    top = clip.y > 0 ? clip.y : 0;
                    right = clip.x + clip.width < right ? clip.x + clip.width : right;
                    bottom = clip.y + clip.height < bottom ? clip.y + clip.height : bottom;
                }
                if (right <= left || bottom <= top)
                {
                    return;
                }
                endScreen();
                MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                d.colorAttachments[0].texture = to ? to->texture : m_color;
                d.colorAttachments[0].loadAction = MTLLoadActionLoad;
                d.colorAttachments[0].storeAction = MTLStoreActionStore;
                id<MTLRenderCommandEncoder> e = [m_commands renderCommandEncoderWithDescriptor:d];
                const Scissor a = area.enabled ? area : Scissor{ true, 0, 0, static_cast<i32>(width), static_cast<i32>(height) };
                [e setViewport:(MTLViewport){ static_cast<double>(a.x), static_cast<double>(a.y), static_cast<double>(a.width), static_cast<double>(a.height), 0, 1 }];
                [e setScissorRect:(MTLScissorRect){ static_cast<NSUInteger>(left), static_cast<NSUInteger>(top), static_cast<NSUInteger>(right - left), static_cast<NSUInteger>(bottom - top) }];
                [e setRenderPipelineState:chosen];
                bindImages(e, images);
                bindBlocks(e, 0, 0, 0, values);
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
                m_current.draws++;
            }

            // One picture into another: copied where they are alike, else drawn.
            void copyInto(id<MTLTexture> from, const Work* to)
            {
                if ([from pixelFormat] == to->format && [from width] == to->width && [from height] == to->height && [from sampleCount] == 1)
                {
                    id<MTLBlitCommandEncoder> blit = [m_commands blitCommandEncoder];
                    [blit copyFromTexture:from toTexture:to->texture];
                    [blit endEncoding];
                    return;
                }
                Images images = defaults();
                images.set(4, from, sampler(Filter::Nearest, Wrap::Clamp, 0, false));
                pass(m_passes[static_cast<u32>(Pass::Copy)], images, 0, to, {}, kReplace);
            }

            // What has been drawn so far, into the copy that effects read.
            void copyPicture()
            {
                endScreen();
                copyInto(m_color, &m_copy);
            }

            bool keepPicture(Texture handle) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!readable() || t == nullptr || t->depth == nil || t->info.width != m_width || t->info.height != m_height)
                {
                    return false;
                }
                endScreen();
                Work kept;
                kept.texture = t->texture;
                kept.format = kTargetFormat;
                kept.width = t->info.width;
                kept.height = t->info.height;
                copyInto(m_color, &kept);
                return true;
            }

            // How far away each pixel is, copied where effects can read it.
            void seeDepth()
            {
                if (!m_viewDrawn || !depthCopy())
                {
                    return;
                }
                PipelineKey key;
                key.vs = m_depthCopyShaders.vs;
                key.fs = m_depthCopyShaders.fs;
                key.formats[0] = MTLPixelFormatR32Float;
                id<MTLRenderPipelineState> chosen = pipeline(key);
                if (chosen == nil)
                {
                    return;
                }
                endScreen();
                MTLRenderPassDescriptor* d = [MTLRenderPassDescriptor renderPassDescriptor];
                d.colorAttachments[0].texture = m_depthCopy.texture;
                d.colorAttachments[0].loadAction = MTLLoadActionDontCare;
                d.colorAttachments[0].storeAction = MTLStoreActionStore;
                id<MTLRenderCommandEncoder> e = [m_commands renderCommandEncoderWithDescriptor:d];
                [e setRenderPipelineState:chosen];
                [e setFragmentTexture:m_depth atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
            }

            u32 setValues(const float* values, float time, const Scissor& area)
            {
                shaders::EffectUniforms u;
                fillEffect(u, values, time, area, m_width, m_height, m_scene, m_viewDrawn);
                return uniforms(&u, sizeof(u));
            }

            // Whether what has been drawn can be read back now: see canReadBack.
            bool readable() const { return canReadBack(m_inFrame, static_cast<bool>(m_drawing), m_smoothing != nullptr, m_shadowing); }

            // Bloom: what is bright in from, smaller and smaller, then larger again and added up, and added onto to.
            void spill(const Work& from, const Work* to, float threshold, float spread, float strength, const Scissor& clip)
            {
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height, float amount)
                {
                    const float values[kEffectValues] = { what, threshold, amount, 0, spread / static_cast<float>(width), spread / static_cast<float>(height) };
                    return setValues(values, 0, all);
                };
                const Shaders& blurs = m_passes[static_cast<u32>(Pass::Blur)];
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

            // --- Particles ---

            SwarmSlot* swarmOf(Swarm handle)
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? &m_swarmSlots[handle.value - 1] : nullptr;
            }

            u32 swarmValues(const SwarmSlot& s, const SwarmLook& look, float seconds, float time)
            {
                const TextureSlot* pictureOf = look.texture ? m_textures.get(look.texture) : nullptr;
                SwarmUniforms u;
                fillSwarm(u, m_swarmViewProjection, m_swarmRight, m_swarmUp, look, pictureOf != nullptr, seconds, time, s.side, s.next);
                return uniforms(&u, sizeof(u));
            }

            static constexpr u32 kSamplers = 2 * 4 * 17 * 2;

            MacWindow* m_window = nullptr;
            NSView* m_view = nil;
            bool m_spirv = false;
            id<MTLDevice> m_device = nil;
            id<MTLCommandQueue> m_queue = nil;
            CAMetalLayer* m_layer = nil;
            dispatch_semaphore_t m_inflight = nullptr;
            bool m_bc = false;

            id<MTLTexture> m_screen = nil, m_depth = nil;
            // What is being drawn into: the screen's, a picture's, the float picture or many samples.
            id<MTLTexture> m_color = nil, m_drawDepth = nil;
            MTLPixelFormat m_colorFormat = kScreenFormat;
            bool m_hdr10 = false, m_hdr10Wanted = false;   // on a display with more than white, light as it is
            float m_paperWhite = 200, m_peak = 1000, m_most = 1;
            MTLPixelFormat screenFormat() const { return m_hdr10 ? kBrightFormat : kScreenFormat; }
            Texture m_drawing;
            u32 m_screenWidth = 0, m_screenHeight = 0;
            u32 m_width = 0, m_height = 0;

            Frame m_frames[kFrames];
            u32 m_frame = 0;
            u64 m_frameCount = 0;   // frames ended, all told
            id<MTLCommandBuffer> m_commands = nil, m_lastCommands = nil;
            std::atomic<int> m_failed { 0 };   // set by a frame's completion, on another thread: its error, 0 for none
            bool m_failedSaid = false;
            id<MTLRenderCommandEncoder> m_encoder = nil;
            id<MTLRenderPipelineState> m_bound = nil;
            bool m_rays = false;           // traced by rays, where the GPU can
            bool m_raysBound = false;      // the scene given to this encoder
            std::vector<Blas> m_blas;
            id<MTLBuffer> m_scratch = nil;   // what structures are built with
            bool m_inFrame = false;
            u32 m_streamed = 0;

            Shaders m_flat, m_depthCopyShaders;
            std::vector<Cached> m_cache;
            id<MTLSamplerState> m_samplers[kSamplers] = {};
            id<MTLDepthStencilState> m_depthStates[16] = {};

            HandlePool<BufferSlot, BufferTag> m_buffers;
            HandlePool<PipelineDesc, PipelineTag> m_pipelines;
            HandlePool<TextureSlot, TextureTag> m_textures;
            HandlePool<MeshSlot, MeshTag> m_meshes;
            Texture m_white;

            // Space.
            Shaders m_space[kPrograms];
            id<MTLFunction> m_tessVs = nil;   // the mesh's post-tessellation vertex function, with Mesh's fragment shader
            Vec3 m_eye;                       // the view's, for tessellation factors
            id<MTLTexture> m_shadowMap = nil, m_volume = nil;
            id<MTLSamplerState> m_shadowSampler = nil;
            MTLViewport m_shadowViewport = {};
            u32 m_viewOffset = 0;
            Texture m_skyPicture;
            Texture m_clusterMap;   // each part of the view's lights, where there are many
            Scissor m_area;
            bool m_shadowing = false;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            Stats m_current, m_last;
            size_t m_bufferBytes = 0, m_textureBytes = 0;

            // Effects.
            HandlePool<EffectSlot, EffectTag> m_effects;
            Shaders m_passes[kPasses];
            bool m_passTried[kPasses] = {};
            Work m_copy, m_blurs[kBlurs], m_work, m_meter, m_hdr, m_depthCopy;
            bool m_copyTried = false, m_copyFine = false, m_workTried = false, m_workFine = false, m_metered = false, m_depthCopyTried = false;
            bool m_hdrOn = false;
            Smooth m_smooths[2];
            Smooth* m_smoothing = nullptr;
            u32 m_samples = 1;
            id<MTLTexture> m_smoothWas = nil, m_smoothWasDepth = nil;
            bool m_viewDrawn = false;
            float m_scene[12] = {};
            float m_viewTime = 0;

            // Particles.
            SwarmSlot m_swarmSlots[kSwarms];
            Shaders m_swarmShaders[3];   // step, the newly born, drawn
            bool m_swarmTried = false;
            Mat4 m_swarmViewProjection;
            Vec3 m_swarmRight, m_swarmUp;
        };
    }

    Device* createMetalDevice(void* nativeWindow)
    {
        MetalDevice* device = create<MetalDevice>(MemTag::General);
        if (device && !device->init(nativeWindow))
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
