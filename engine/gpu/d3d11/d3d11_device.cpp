#include "gpu/gpu.h"
#include "gpu/d3d11/shaders/basic_shaders.h"
#include "gpu/d3d11/shaders/mesh_shaders.h"
#include "gpu/d3d11/shaders/mesh_source.h"
#include "gpu/d3d11/shaders/post_shaders.h"
#include "gpu/d3d11/shaders/swarm_shaders.h"
#include "gpu/common.h"
#include "gpu/effect_source.h"
#include "gpu/mesh_uniforms.h"
#include "gpu/windows_display.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#if defined(NX_UWP)
#include "gpu/d3d11/uwp_window.h"
#endif

#include <stdio.h>
#include <string.h>
#include <string>

// Direct3D 11, for Windows and later Xbox One / Series. Frames are drawn to our own target and then
// copied to the window, so they can be captured and later scaled.
namespace nx::gpu
{
    namespace
    {
#if defined(NX_UWP)
        using NativeWindow = const UwpWindow*;
#else
        using NativeWindow = HWND;
#endif

        template <typename T>
        void release(T*& object)
        {
            if (object)
            {
                object->Release();
                object = nullptr;
            }
        }

        struct BufferSlot
        {
            ID3D11Buffer* buffer;
            u32 count;
        };

        struct PipelineSlot
        {
            ID3D11BlendState* blend;
            ID3D11DepthStencilState* depth;
            ID3D11RasterizerState* raster;
            Topology topology;
        };

        struct EffectSlot
        {
            EffectKind kind;
            ID3D11VertexShader* vertex;
            ID3D11PixelShader* pixel;
            Texture extras[2];
        };

        // Half the size each time (kBlurs of them).
        struct Blur
        {
            ID3D11Texture2D* texture;
            ID3D11RenderTargetView* target;
            ID3D11ShaderResourceView* view;
            u32 width, height;
        };

        struct MeshSlot
        {
            ID3D11Buffer* vertices;
            ID3D11Buffer* indices;
            u32 vertexCount, indexCount;
            bool dynamic;
        };

        struct TextureSlot
        {
            ID3D11Texture2D* texture;
            ID3D11Texture3D* volume;
            ID3D11ShaderResourceView* view;
            TextureInfo info;
            // A picture to draw into: where to, and its own depth.
            ID3D11RenderTargetView* target;
            ID3D11Texture2D* depth;
            ID3D11DepthStencilView* depthView;
            bool dynamic;    // changed by updateTexture
            Wrap wrap;       // as asked for, past its edges
            u8 anisotropy;   // and at a slant; 0: as usual
        };

        // Many samples to a pixel, drawn into and then put back.
        struct Smooth
        {
            ID3D11Texture2D* color;
            ID3D11RenderTargetView* view;
            ID3D11Texture2D* depth;
            ID3D11DepthStencilView* depthView;
            u32 width, height, samples;
            bool bright;   // in light brighter than white
        };

        // Particles on the GPU: places and ages, then speeds and lives, twice over, one read as the other is written.
        struct SwarmSlot
        {
            ID3D11Texture2D* texture[2][2];
            ID3D11RenderTargetView* target[2][2];
            ID3D11ShaderResourceView* view[2][2];
            u32 side, current, next;
            bool used;
        };

        constexpr u32 kSwarms = 16;
        constexpr u32 kFreshMost = 65536;   // new ones in a frame, for each swarm

        void releasePipeline(PipelineSlot& p)
        {
            release(p.blend);
            release(p.depth);
            release(p.raster);
        }

        void releaseMesh(MeshSlot& m)
        {
            release(m.vertices);
            release(m.indices);
        }

        void releaseTexture(TextureSlot& t)
        {
            release(t.target);
            release(t.depthView);
            release(t.depth);
            release(t.view);
            release(t.texture);
            release(t.volume);
        }

        class D3D11Device final : public Device
        {
        public:
            explicit D3D11Device(NativeWindow window) : m_window(window) {}

            ~D3D11Device() override
            {
                m_buffers.forEach([](BufferSlot& b) { release(b.buffer); });
                m_pipelines.forEach([](PipelineSlot& p) { releasePipeline(p); });
                m_textures.forEach([](TextureSlot& t) { releaseTexture(t); });
                m_meshes.forEach([](MeshSlot& m) { releaseMesh(m); });
                m_effects.forEach([](EffectSlot& e)
                {
                    release(e.vertex);
                    release(e.pixel);
                });
                for (ID3D11BlendState*& state : m_meshBlend)
                {
                    release(state);
                }
                for (ID3D11DepthStencilState*& state : m_meshDepth)
                {
                    release(state);
                }
                for (ID3D11DepthStencilState*& state : m_stencil)
                {
                    release(state);
                }
                release(m_noColor);
                for (ID3D11RasterizerState*& state : m_meshRaster)
                {
                    release(state);
                }
                release(m_skyDepth);
                release(m_shadowRaster);
                release(m_shadowView);
                for (ID3D11DepthStencilView*& target : m_shadowTargets)
                {
                    release(target);
                }
                release(m_shadowMap);
                release(m_shadowSampler);
                release(m_wrap);
                for (auto& filters : m_sampling)
                {
                    for (auto& wraps : filters)
                    {
                        for (ID3D11SamplerState*& s : wraps)
                        {
                            release(s);
                        }
                    }
                }
                release(m_viewUniforms);
                release(m_objectUniforms);
                release(m_fieldUniforms);
                release(m_meshLayout);
                release(m_copiesLayout);
                release(m_meshCopiesVs);
                release(m_shadowCopiesVs);
                release(m_copyBuffer);
                release(m_effectUniforms);
                release(m_clipRaster);
                release(m_noDepth);
                release(m_blurPs);
                release(m_copyPs);
                release(m_gradePs);
                release(m_occlusionPs);
                release(m_occludePs);
                release(m_reflectPs);
                release(m_focusPs);
                release(m_scatterPs);
                release(m_meterPs);
                release(m_exposePs);
                release(m_tonemapPs);
                release(m_presentPs);
                release(m_swarmStepPs);
                release(m_swarmFreshPs);
                release(m_swarmPs);
                release(m_swarmFreshVs);
                release(m_swarmVs);
                release(m_swarmLayout);
                release(m_swarmUniforms);
                release(m_swarmFresh);
                for (u32 i = 0; i < kSwarms; i++)
                {
                    Swarm h;
                    h.value = i + 1;
                    destroySwarm(h);
                }
                release(m_meter.view);
                release(m_meter.target);
                release(m_meter.texture);
                release(m_meshVs);
                release(m_meshPs);
                release(m_meshTessVs);
                release(m_meshHs);
                release(m_meshDs);
                release(m_shadowVs);
                release(m_screenVs);
                release(m_skyPs);
                release(m_fieldPs);
                releaseTargets();
                release(m_linear);
                release(m_nearest);
                for (ID3D11Buffer*& chunk : m_stream)
                {
                    release(chunk);
                }
                release(m_uniforms);
                release(m_layout);
                release(m_vertexShader);
                release(m_pixelShader);
                release(m_maskShader);
                release(m_swapchain);
                if (m_context)
                {
                    m_context->ClearState();
                    m_context->Flush();
                }
                release(m_context);
                release(m_device);
            }

            bool init()
            {
                if (!m_buffers.init(4096, MemTag::Buffer) || !m_pipelines.init(256, MemTag::Buffer) || !m_textures.init(4096, MemTag::Texture) || !m_meshes.init(4096, MemTag::Buffer) || !m_effects.init(128, MemTag::Buffer))
                {
                    return false;
                }
                if (!createDevice() || !createSwapchain() || !createShaders() || !createMeshState() || !resize())
                {
                    return false;
                }
                const u8 white[4] = { 255, 255, 255, 255 };
                m_white = createTexture(rgbaTexture(white, 1, 1));
                return static_cast<bool>(m_white);
            }

            const char* name() const override { return m_warp ? "d3d11/warp" : "d3d11"; }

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
                D3D11_BUFFER_DESC desc = {};
                desc.ByteWidth = count * static_cast<UINT>(sizeof(Vertex));
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                const D3D11_SUBRESOURCE_DATA data = { vertices, 0, 0 };
                ID3D11Buffer* buffer = nullptr;
                if (!ok(m_device->CreateBuffer(&desc, &data, &buffer), "vertex buffer"))
                {
                    return {};
                }
                const Buffer handle = m_buffers.add({ buffer, count });
                if (!handle)
                {
                    release(buffer);
                    return {};
                }
                m_bufferBytes += desc.ByteWidth;
                return handle;
            }

            void destroyBuffer(Buffer handle) override
            {
                if (BufferSlot* b = m_buffers.get(handle))
                {
                    m_bufferBytes -= b->count * sizeof(Vertex);
                    release(b->buffer);
                    m_buffers.remove(handle);
                }
            }

            static D3D11_BLEND factor(BlendFactor f)
            {
                switch (f)
                {
                case BlendFactor::Zero: return D3D11_BLEND_ZERO;
                case BlendFactor::One: return D3D11_BLEND_ONE;
                case BlendFactor::SrcAlpha: return D3D11_BLEND_SRC_ALPHA;
                case BlendFactor::DestColor: return D3D11_BLEND_DEST_COLOR;
                case BlendFactor::InvSrcColor: return D3D11_BLEND_INV_SRC_COLOR;
                default: return D3D11_BLEND_INV_SRC_ALPHA;
                }
            }
            static D3D11_BLEND_OP operation(BlendOp o)
            {
                return o == BlendOp::ReverseSubtract ? D3D11_BLEND_OP_REV_SUBTRACT : o == BlendOp::Min ? D3D11_BLEND_OP_MIN : o == BlendOp::Max ? D3D11_BLEND_OP_MAX : D3D11_BLEND_OP_ADD;
            }
            static void describe(Blend blend, D3D11_RENDER_TARGET_BLEND_DESC& rt)
            {
                const BlendSpec b = blendSpec(blend);
                rt.BlendEnable = blend != Blend::None;
                rt.SrcBlend = factor(b.src);
                rt.DestBlend = factor(b.dst);
                rt.BlendOp = operation(b.op);
                rt.SrcBlendAlpha = factor(b.srcAlpha);
                rt.DestBlendAlpha = factor(b.dstAlpha);
                rt.BlendOpAlpha = operation(b.opAlpha);
                rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            }

            Pipeline createPipeline(const PipelineDesc& desc) override
            {
                PipelineSlot p = {};
                p.topology = desc.topology;

                D3D11_BLEND_DESC blend = {};
                D3D11_RENDER_TARGET_BLEND_DESC& rt = blend.RenderTarget[0];
                describe(desc.blend, rt);

                D3D11_DEPTH_STENCIL_DESC depth = {};
                // With the test off, D3D11 also stops writing depth, so writes keep it on and always pass.
                depth.DepthEnable = desc.depthTest || desc.depthWrite;
                depth.DepthWriteMask = desc.depthWrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
                depth.DepthFunc = desc.depthTest ? D3D11_COMPARISON_LESS_EQUAL : D3D11_COMPARISON_ALWAYS;

                D3D11_RASTERIZER_DESC raster = {};
                raster.FillMode = D3D11_FILL_SOLID;
                raster.CullMode = desc.cull == Cull::Back ? D3D11_CULL_BACK : D3D11_CULL_NONE;
                raster.FrontCounterClockwise = TRUE;
                raster.DepthClipEnable = TRUE;
                raster.ScissorEnable = TRUE;

                if (!ok(m_device->CreateBlendState(&blend, &p.blend), "blend state") ||
                    !ok(m_device->CreateDepthStencilState(&depth, &p.depth), "depth state") ||
                    !ok(m_device->CreateRasterizerState(&raster, &p.raster), "raster state"))
                {
                    releasePipeline(p);
                    return {};
                }
                const Pipeline handle = m_pipelines.add(p);
                if (!handle)
                {
                    releasePipeline(p);
                }
                return handle;
            }

            void destroyPipeline(Pipeline handle) override
            {
                if (PipelineSlot* p = m_pipelines.get(handle))
                {
                    releasePipeline(*p);
                    m_pipelines.remove(handle);
                }
            }

            Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth) override
            {
                if (pixels == nullptr || width == 0 || height == 0 || depth == 0 || width > 2048 || height > 2048 || depth > 2048)
                {
                    return {};
                }
                D3D11_TEXTURE3D_DESC desc = {};
                desc.Width = width;
                desc.Height = height;
                desc.Depth = depth;
                desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                const D3D11_SUBRESOURCE_DATA data = { pixels, width * 4, width * height * 4 };
                TextureSlot t = {};
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * depth * 4;
                if (!ok(m_device->CreateTexture3D(&desc, &data, &t.volume), "volume") || !ok(m_device->CreateShaderResourceView(t.volume, nullptr, &t.view), "volume view"))
                {
                    releaseTexture(t);
                    return {};
                }
                const Texture handle = m_textures.add(t);
                if (!handle)
                {
                    releaseTexture(t);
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
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = source.fullWidth;
                desc.Height = source.fullHeight;
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.Format = source.format == PixelFormat::Bc1 ? DXGI_FORMAT_BC1_UNORM : source.format == PixelFormat::Bc3 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                const UINT pitch = source.format == PixelFormat::Rgba8 ? source.fullWidth * 4 : source.fullWidth / 4 * (source.format == PixelFormat::Bc1 ? 8 : 16);
                const D3D11_SUBRESOURCE_DATA data = { source.pixels, pitch, 0 };
                const bool mips = source.mips && source.format == PixelFormat::Rgba8 && !source.dynamic;
                if (source.dynamic)
                {
                    desc.Usage = D3D11_USAGE_DEFAULT;
                }
                if (mips)
                {
                    desc.MipLevels = 0;
                    desc.Usage = D3D11_USAGE_DEFAULT;
                    desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
                    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                }
                TextureSlot t = {};
                t.info.width = source.width;
                t.info.height = source.height;
                t.info.uMax = static_cast<float>(source.width) / static_cast<float>(source.fullWidth);
                t.info.vMax = static_cast<float>(source.height) / static_cast<float>(source.fullHeight);
                t.info.bytes = pixelBytes(source.format, source.fullWidth, source.fullHeight);
                if (!ok(m_device->CreateTexture2D(&desc, mips ? nullptr : &data, &t.texture), "texture") ||
                    !ok(m_device->CreateShaderResourceView(t.texture, nullptr, &t.view), "texture view"))
                {
                    releaseTexture(t);
                    return {};
                }
                if (mips)
                {
                    m_context->UpdateSubresource(t.texture, 0, nullptr, source.pixels, pitch, 0);
                    m_context->GenerateMips(t.view);
                    t.info.bytes += t.info.bytes / 3;
                }
                t.dynamic = source.dynamic && source.format == PixelFormat::Rgba8;
                const Texture handle = m_textures.add(t);
                if (!handle)
                {
                    releaseTexture(t);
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
                D3D11_TEXTURE2D_DESC desc;
                t->texture->GetDesc(&desc);
                m_context->UpdateSubresource(t->texture, 0, nullptr, rgba, desc.Width * 4, 0);
                return true;
            }

            void destroyTexture(Texture handle) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    m_textureBytes -= t->info.bytes;
                    releaseTexture(*t);  // Direct3D keeps it until the GPU has finished with it
                    m_textures.remove(handle);
                    m_boundTexture = {};
                }
            }

            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = width;
                desc.Height = height;
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                D3D11_TEXTURE2D_DESC depth = desc;
                depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                depth.BindFlags = D3D11_BIND_DEPTH_STENCIL;
                TextureSlot t = {};
                t.info.width = width;
                t.info.height = height;
                t.info.bytes = static_cast<size_t>(width) * height * 8;
                if (!ok(m_device->CreateTexture2D(&desc, nullptr, &t.texture), "target") || !ok(m_device->CreateShaderResourceView(t.texture, nullptr, &t.view), "target view") ||
                    !ok(m_device->CreateRenderTargetView(t.texture, nullptr, &t.target), "target colour") || !ok(m_device->CreateTexture2D(&depth, nullptr, &t.depth), "target depth") ||
                    !ok(m_device->CreateDepthStencilView(t.depth, nullptr, &t.depthView), "target depth view"))
                {
                    releaseTexture(t);
                    return {};
                }
                const float clear[4] = {};
                m_context->ClearRenderTargetView(t.target, clear);
                const Texture handle = m_textures.add(t);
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
                if (!m_inFrame || m_screen.colorView || t == nullptr || t->target == nullptr)
                {
                    return false;
                }
                m_screen = { m_colorView, m_depthView, m_width, m_height };
                m_picture = handle;
                m_colorView = t->target;
                m_depthView = t->depthView;
                m_width = t->info.width;
                m_height = t->info.height;
                // It can't be read from while it is drawn into.
                ID3D11ShaderResourceView* none[2] = {};
                m_context->PSSetShaderResources(0, 2, none);
                const float color[4] = { clear.r, clear.g, clear.b, clear.a };
                if (!keep)
                {
                    m_context->ClearRenderTargetView(m_colorView, color);
                }
                m_context->ClearDepthStencilView(m_depthView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                return true;
            }

            bool keepPicture(Texture handle) override
            {
                TextureSlot* t = m_textures.get(handle);
                if (!readable() || t == nullptr || t->target == nullptr || t->info.width != m_width || t->info.height != m_height || !copyTargets())
                {
                    return false;
                }
                m_context->CopyResource(m_copy, m_color);
                pass(m_copyPs, m_copyView, t->target, {}, m_width, m_height, false);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            void endTarget() override
            {
                if (m_screen.colorView == nullptr)
                {
                    return;
                }
                endSmooth({});
                m_colorView = m_screen.colorView;
                m_depthView = m_screen.depthView;
                m_width = m_screen.width;
                m_height = m_screen.height;
                m_screen = {};
                m_picture = {};
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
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
                // A removed or reset device draws nothing again: every frame is skipped, and the log says why.
                if (m_lost || !resize())
                {
                    return false;
                }
                m_inFrame = true;
                m_current = {};
                m_bound = {};
                m_boundTexture = {};
                m_streamed = 0;
                m_mode = Mode::None;

                const float color[4] = { clear.r, clear.g, clear.b, clear.a };
                m_context->ClearRenderTargetView(m_colorView, color);
                m_context->ClearDepthStencilView(m_depthView, D3D11_CLEAR_DEPTH, 1.0f, 0);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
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
                ID3D11Buffer* chunk = streamChunk(first / kStreamVertices);
                const u32 within = first % kStreamVertices;
                // Thrown away at a chunk's first write in a frame, so the GPU can go on drawing from what it had.
                D3D11_MAPPED_SUBRESOURCE mapped;
                const D3D11_MAP mode = within == 0 ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE;
                if (chunk == nullptr || FAILED(m_context->Map(chunk, 0, mode, 0, &mapped)))
                {
                    return kStreamFull;
                }
                memcpy(static_cast<Vertex*>(mapped.pData) + within, vertices, static_cast<size_t>(count) * sizeof(Vertex));
                m_context->Unmap(chunk, 0);
                m_streamed = first + count;
                return first;
            }

            // A chunk of the stream, made the first time a frame needs it and then kept; nullptr if it can't be.
            ID3D11Buffer* streamChunk(u32 chunk)
            {
                if (m_stream[chunk] == nullptr)
                {
                    D3D11_BUFFER_DESC desc = {};
                    desc.ByteWidth = kStreamVertices * static_cast<UINT>(sizeof(Vertex));
                    desc.Usage = D3D11_USAGE_DYNAMIC;
                    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    if (FAILED(m_device->CreateBuffer(&desc, nullptr, &m_stream[chunk])))
                    {
                        m_stream[chunk] = nullptr;
                    }
                }
                return m_stream[chunk];
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                BufferSlot* buffer = m_buffers.get(draw.vertices);
                PipelineSlot* pipeline = m_pipelines.get(draw.pipeline);
                TextureSlot* texture = m_textures.get(draw.texture ? draw.texture : m_white);
                const bool fits = draw.vertices ? (buffer != nullptr && drawFits(draw, buffer->count)) : streamedFits(draw, m_streamed);
                if ((draw.vertices && buffer == nullptr) || pipeline == nullptr || texture == nullptr || !fits)
                {
                    m_current.rejected++;
                    return;
                }

                use(Mode::Flat);
                if (m_bound != draw.pipeline)
                {
                    m_context->OMSetBlendState(pipeline->blend, nullptr, 0xFFFFFFFF);
                    m_context->OMSetDepthStencilState(pipeline->depth, 0);
                    m_context->RSSetState(pipeline->raster);
                    m_context->IASetPrimitiveTopology(pipeline->topology == Topology::Lines ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    m_bound = draw.pipeline;
                }
                const Texture handle = draw.texture ? draw.texture : m_white;
                if (m_boundTexture != handle)
                {
                    m_context->PSSetShaderResources(0, 1, &texture->view);
                    m_boundTexture = handle;
                }
                ID3D11SamplerState* sampler = sampling(*texture, draw.filter == Filter::Nearest, false, draw.filter == Filter::Nearest ? m_nearest : m_linear);
                m_context->PSSetSamplers(0, 1, &sampler);
                setScissor(draw.scissor);
                if (draw.clearStencil)
                {
                    m_context->ClearDepthStencilView(m_depthView, D3D11_CLEAR_STENCIL, 1.0f, 0);
                }
                if (draw.stencil != Stencil::None)
                {
                    if (!stencilStates())
                    {
                        m_current.rejected++;
                        return;
                    }
                    m_context->OMSetDepthStencilState(m_stencil[static_cast<u32>(draw.stencil) - 1], draw.stencilRef);
                    if (draw.stencil == Stencil::Write)
                    {
                        m_context->OMSetBlendState(m_noColor, nullptr, 0xFFFFFFFF);
                        m_context->PSSetShader(m_maskShader, nullptr, 0);
                    }
                    m_bound = {};  // the pipeline's own states again next time
                }

                D3D11_MAPPED_SUBRESOURCE mapped;
                if (SUCCEEDED(m_context->Map(m_uniforms, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                {
                    memcpy(mapped.pData, draw.transform.m, sizeof(draw.transform.m));
                    m_context->Unmap(m_uniforms, 0);
                }
                ID3D11Buffer* source = buffer ? buffer->buffer : m_stream[draw.first / kStreamVertices];
                const UINT stride = sizeof(Vertex);
                const UINT offset = 0;
                m_context->IASetVertexBuffers(0, 1, &source, &stride, &offset);
                const EffectSlot* shading = draw.effect && draw.stencil != Stencil::Write ? m_effects.get(draw.effect) : nullptr;
                if (shading && shading->kind == EffectKind::Drawing)
                {
                    setValues(draw.values, draw.time, {});
                    bindExtras(*shading);
                    m_context->PSSetShader(shading->pixel, nullptr, 0);
                }
                m_context->Draw(draw.count, buffer ? draw.first : draw.first % kStreamVertices);
                if (draw.stencil == Stencil::Write || (shading && shading->kind == EffectKind::Drawing))
                {
                    m_context->PSSetShader(m_pixelShader, nullptr, 0);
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
                D3D11_BUFFER_DESC desc = {};
                desc.ByteWidth = vertexCount * static_cast<UINT>(sizeof(MeshVertex));
                desc.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
                desc.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
                desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                D3D11_BUFFER_DESC indexDesc = {};
                indexDesc.ByteWidth = indexCount * static_cast<UINT>(sizeof(u16));
                indexDesc.Usage = D3D11_USAGE_IMMUTABLE;
                indexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
                const D3D11_SUBRESOURCE_DATA vertexData = { vertices, 0, 0 };
                const D3D11_SUBRESOURCE_DATA indexData = { indices, 0, 0 };
                MeshSlot m = {};
                m.vertexCount = vertexCount;
                m.indexCount = indexCount;
                m.dynamic = dynamic;
                Mesh handle;
                if (ok(m_device->CreateBuffer(&desc, &vertexData, &m.vertices), "mesh vertices") && ok(m_device->CreateBuffer(&indexDesc, &indexData, &m.indices), "mesh indices"))
                {
                    handle = m_meshes.add(m);
                }
                if (!handle)
                {
                    releaseMesh(m);
                    return {};
                }
                m_bufferBytes += desc.ByteWidth + indexDesc.ByteWidth;
                return handle;
            }

            void updateMesh(Mesh handle, const MeshVertex* vertices, u32 count) override
            {
                MeshSlot* m = m_meshes.get(handle);
                if (m == nullptr || !m->dynamic || vertices == nullptr || count > m->vertexCount)
                {
                    return;
                }
                D3D11_MAPPED_SUBRESOURCE mapped;
                if (SUCCEEDED(m_context->Map(m->vertices, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                {
                    memcpy(mapped.pData, vertices, count * sizeof(MeshVertex));
                    m_context->Unmap(m->vertices, 0);
                }
            }

            void destroyMesh(Mesh handle) override
            {
                if (MeshSlot* m = m_meshes.get(handle))
                {
                    m_bufferBytes -= m->vertexCount * sizeof(MeshVertex) + m->indexCount * sizeof(u16);
                    releaseMesh(*m);
                    m_meshes.remove(handle);
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadowing);
                ViewUniforms u;
                fillView(u, view, false);
                // The sky shown in what shines: its picture, on 9, repeated round.
                const TextureSlot* sky = view.skyPicture ? m_textures.get(view.skyPicture) : nullptr;
                u.skyInfo[0] = sky ? 1.0f : 0.0f;
                u.skyInfo[1] = sky ? mipsOf(sky->info.width, sky->info.height) : 0.0f;
                if (sky)
                {
                    m_context->PSSetShaderResources(9, 1, &sky->view);
                    m_context->PSSetSamplers(6, 1, &m_wrap);
                }
                m_viewSky = sky ? view.skyPicture : Texture();
                m_skyAside = false;
                // Each part of the view's lights, on 13, where there are many.
                const TextureSlot* clusters = view.clusters ? m_textures.get(view.clusters) : nullptr;
                ID3D11ShaderResourceView* clusterView = clusters ? clusters->view : nullptr;
                m_context->PSSetShaderResources(13, 1, &clusterView);
                u.clusters[0] = clusters ? 1.0f : 0.0f;
                upload(m_viewUniforms, &u, sizeof(u));
                m_viewTime = view.time;
                fillScene(view, m_scene);
                m_swarmViewProjection = view.projection * view.view;
                m_swarmRight = view.right.normalized();
                m_swarmUp = view.up.normalized();
                m_viewDrawn = m_viewDrawn || !m_screen.colorView;
                m_context->ClearDepthStencilView(m_depthView, D3D11_CLEAR_DEPTH, 1.0f, 0);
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
                upload(m_objectUniforms, &u, sizeof(u));
                const EffectSlot* effect = draw.effect && !m_shadowing ? m_effects.get(draw.effect) : nullptr;
                effect = effect && effect->kind == EffectKind::Surface ? effect : nullptr;
                if (effect)
                {
                    const Scissor all;
                    setValues(draw.values, m_viewTime, all);
                    bindExtras(*effect);
                    m_context->VSSetShader(effect->vertex, nullptr, 0);
                    m_context->PSSetShader(effect->pixel, nullptr, 0);
                    m_context->VSSetConstantBuffers(3, 1, &m_effectUniforms);
                }
                if (!m_shadowing)
                {
                    m_context->OMSetBlendState(m_meshBlend[static_cast<u32>(draw.blend)], nullptr, 0xFFFFFFFF);
                    m_context->OMSetDepthStencilState(m_meshDepth[draw.depthWrite], 0);
                    m_context->RSSetState(m_meshRaster[draw.lines ? 2 : static_cast<u32>(draw.cull)]);
                    ID3D11SamplerState* sampler = sampling(*texture, false, draw.repeat, draw.repeat ? m_wrap : m_linear);
                    m_context->PSSetSamplers(0, 1, &sampler);
                    if (m_boundTexture != handle)
                    {
                        m_context->PSSetShaderResources(0, 1, &texture->view);
                        m_boundTexture = handle;
                    }
                    if (const TextureSlot* volume = draw.volume ? m_textures.get(draw.volume) : nullptr)
                    {
                        m_context->PSSetShaderResources(2, 1, &volume->view);
                        m_context->PSSetSamplers(2, 1, &m_wrap);
                    }
                    // A reflection box's picture in the sky's place, and the sky's again after it.
                    if (draw.reflection || m_skyAside)
                    {
                        if (const TextureSlot* sky = m_textures.get(draw.reflection ? draw.reflection : m_viewSky))
                        {
                            m_context->PSSetShaderResources(9, 1, &sky->view);
                            m_context->PSSetSamplers(6, 1, &m_wrap);
                        }
                        m_skyAside = static_cast<bool>(draw.reflection);
                    }
                    // Its material's maps, lit physically: normals on 3, metal and roughness on 4, its own light on
                    // 7 and occlusion on 8; white where it hasn't one, though the shader doesn't look.
                    if (draw.physical)
                    {
                        const TextureSlot* white = m_textures.get(m_white);
                        auto view = [&](Texture t)
                        {
                            const TextureSlot* s = t && t != m_picture ? m_textures.get(t) : nullptr;
                            return s ? s->view : white->view;
                        };
                        ID3D11ShaderResourceView* maps[2] = { view(draw.normalMap), view(draw.materialMap) };
                        ID3D11ShaderResourceView* more[2] = { view(draw.emissiveMap), view(draw.occlusionMap) };
                        m_context->PSSetShaderResources(3, 2, maps);
                        m_context->PSSetShaderResources(7, 2, more);
                    }
                }
                const UINT stride = sizeof(MeshVertex);
                const UINT offset = 0;
                m_context->IASetIndexBuffer(m->indices, DXGI_FORMAT_R16_UINT, 0);
                if (m_copies && !effect && copyRoom(m_copyCount))
                {
                    // Many at once: each copy's world and tint from a buffer of their own, a step for each.
                    D3D11_MAPPED_SUBRESOURCE mapped;
                    if (SUCCEEDED(m_context->Map(m_copyBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                    {
                        memcpy(mapped.pData, m_copies, m_copyCount * sizeof(MeshCopy));
                        m_context->Unmap(m_copyBuffer, 0);
                        ID3D11Buffer* buffers[2] = { m->vertices, m_copyBuffer };
                        const UINT strides[2] = { sizeof(MeshVertex), sizeof(MeshCopy) };
                        const UINT offsets[2] = { 0, 0 };
                        m_context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
                        m_context->IASetInputLayout(m_copiesLayout);
                        m_context->VSSetShader(m_shadowing ? m_shadowCopiesVs : m_meshCopiesVs, nullptr, 0);
                        m_context->DrawIndexedInstanced(count, m_copyCount, draw.first, 0, 0);
                        m_context->IASetInputLayout(m_meshLayout);
                        m_context->VSSetShader(m_shadowing ? m_shadowVs : m_meshVs, nullptr, 0);
                        m_current.draws++;
                        m_current.triangles += count / 3 * m_copyCount;
                    }
                    return;
                }
                m_context->IASetVertexBuffers(0, 1, &m->vertices, &stride, &offset);
                if (draw.tessellate > 0 && m_meshDs && !m_shadowing && !effect)
                {
                    // Cut into more as it is drawn: each triangle a patch of three, through the hull and domain.
                    ID3D11Buffer* blocks[2] = { m_viewUniforms, m_objectUniforms };
                    m_context->HSSetConstantBuffers(0, 2, blocks);
                    m_context->DSSetConstantBuffers(0, 2, blocks);
                    const TextureSlot* heights = draw.heightMap ? m_textures.get(draw.heightMap) : nullptr;
                    heights = heights ? heights : m_textures.get(m_white);
                    m_context->DSSetShaderResources(12, 1, &heights->view);
                    m_context->DSSetSamplers(7, 1, &m_wrap);
                    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
                    m_context->VSSetShader(m_meshTessVs, nullptr, 0);
                    m_context->HSSetShader(m_meshHs, nullptr, 0);
                    m_context->DSSetShader(m_meshDs, nullptr, 0);
                    m_context->DrawIndexed(count, draw.first, 0);
                    m_context->HSSetShader(nullptr, nullptr, 0);
                    m_context->DSSetShader(nullptr, nullptr, 0);
                    m_context->VSSetShader(m_meshVs, nullptr, 0);
                    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                }
                else
                {
                    m_context->DrawIndexed(count, draw.first, 0);
                }
                if (effect)
                {
                    m_context->VSSetShader(m_meshVs, nullptr, 0);
                    m_context->PSSetShader(m_meshPs, nullptr, 0);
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
                if (effect || m_meshCopiesVs == nullptr || m_copiesLayout == nullptr)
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

            bool copiesAtOnce() const override { return m_meshCopiesVs != nullptr && m_copiesLayout != nullptr; }
            bool hazes() const override { return true; }
            bool reflectionBoxes() const override { return true; }
            u32 lightsPerMesh() const override { return 8; }

            // Room in the copies' buffer for so many, made larger if it must be.
            bool copyRoom(u32 count)
            {
                if (count <= m_copyCapacity && m_copyBuffer)
                {
                    return true;
                }
                release(m_copyBuffer);
                m_copyCapacity = 0;
                u32 room = 256;
                while (room < count)
                {
                    room *= 2;
                }
                D3D11_BUFFER_DESC desc = {};
                desc.ByteWidth = room * static_cast<UINT>(sizeof(MeshCopy));
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (!ok(m_device->CreateBuffer(&desc, nullptr, &m_copyBuffer), "copies"))
                {
                    m_copyBuffer = nullptr;
                    return false;
                }
                m_copyCapacity = room;
                return true;
            }

            bool drawSky() override
            {
                use(Mode::Screen);
                m_context->PSSetShader(m_skyPs, nullptr, 0);
                m_context->OMSetBlendState(m_meshBlend[0], nullptr, 0xFFFFFFFF);
                m_context->OMSetDepthStencilState(m_skyDepth, 0);
                m_context->Draw(3, 0);
                m_current.draws++;
                return true;
            }

            bool drawField(const Field& field) override
            {
                use(Mode::Screen);
                FieldUniforms u;
                fillField(u, field);
                upload(m_fieldUniforms, &u, sizeof(u));
                m_context->PSSetConstantBuffers(2, 1, &m_fieldUniforms);
                m_context->PSSetShader(m_fieldPs, nullptr, 0);
                m_context->OMSetBlendState(m_meshBlend[0], nullptr, 0xFFFFFFFF);
                m_context->OMSetDepthStencilState(m_meshDepth[1], 0);
                m_context->Draw(3, 0);
                m_current.draws++;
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
                upload(m_viewUniforms, &u, sizeof(u));
                // It can't be read while it is being drawn.
                ID3D11ShaderResourceView* none = nullptr;
                m_context->PSSetShaderResources(1, 1, &none);
                m_context->OMSetRenderTargets(0, nullptr, m_shadowTargets[layer]);
                if (clear)
                {
                    m_context->ClearDepthStencilView(m_shadowTargets[layer], D3D11_CLEAR_DEPTH, 1.0f, 0);
                }
                return true;
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadowing);
                m_shadowing = false;
                m_mode = Mode::None;
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
            }

            Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize) override
            {
                using namespace shaders;
                EffectSlot slot = {};
                slot.kind = kind;
                const std::string pixel = hlslEffect(kind, source, kMeshSource, false);
                const std::string vertex = kind == EffectKind::Surface ? hlslEffect(kind, source, kMeshSource, true) : std::string();
                ID3DBlob* code = compile(pixel, "ps_4_0", error, errorSize);
                bool fine = code && ok(m_device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &slot.pixel), "effect");
                release(code);
                if (fine && kind == EffectKind::Surface)
                {
                    code = compile(vertex, "vs_4_0", error, errorSize);
                    fine = code && ok(m_device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &slot.vertex), "effect");
                    release(code);
                }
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

            // An effect's two pictures more, repeated, for its corners and its pixels; white where it has none.
            void bindExtras(const EffectSlot& slot)
            {
                ID3D11ShaderResourceView* views[2];
                for (u32 i = 0; i < 2; i++)
                {
                    const TextureSlot* t = m_textures.get(slot.extras[i]);
                    const TextureSlot* white = m_textures.get(m_white);
                    views[i] = t && t->view && slot.extras[i] != m_picture ? t->view : white ? white->view : nullptr;
                }
                m_context->PSSetShaderResources(5, 2, views);
                m_context->VSSetShaderResources(5, 2, views);
                m_context->PSSetSamplers(5, 1, &m_wrap);
                m_context->VSSetSamplers(5, 1, &m_wrap);
            }

            void setTextureSampling(Texture handle, Wrap wrap, u32 anisotropy) override
            {
                if (TextureSlot* t = m_textures.get(handle))
                {
                    t->wrap = wrap;
                    t->anisotropy = static_cast<u8>(anisotropy > 16 ? 16 : anisotropy);
                }
            }

            // How a texture is read: as usual, unless it has asked otherwise.
            ID3D11SamplerState* sampling(const TextureSlot& t, bool nearest, bool repeat, ID3D11SamplerState* usual)
            {
                if (t.wrap == Wrap::Usual && t.anisotropy == 0)
                {
                    return usual;
                }
                const Wrap wrap = wrapOf(t.wrap, repeat);
                const u32 level = nearest ? 0 : slantLevel(t.anisotropy ? t.anisotropy : repeat ? 8 : 1);
                ID3D11SamplerState*& made = m_sampling[nearest][static_cast<u32>(wrap) - 1][level];
                if (made == nullptr)
                {
                    D3D11_SAMPLER_DESC desc = {};
                    desc.Filter = nearest ? D3D11_FILTER_MIN_MAG_MIP_POINT : level ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                    desc.MaxAnisotropy = 1u << level;
                    const D3D11_TEXTURE_ADDRESS_MODE address = wrap == Wrap::Repeat ? D3D11_TEXTURE_ADDRESS_WRAP : wrap == Wrap::Mirror ? D3D11_TEXTURE_ADDRESS_MIRROR : D3D11_TEXTURE_ADDRESS_CLAMP;
                    desc.AddressU = desc.AddressV = desc.AddressW = address;
                    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
                    desc.MaxLOD = D3D11_FLOAT32_MAX;
                    if (FAILED(m_device->CreateSamplerState(&desc, &made)))
                    {
                        made = nullptr;
                        return usual;
                    }
                }
                return made;
            }

            void destroyEffect(Effect handle) override
            {
                if (EffectSlot* slot = m_effects.get(handle))
                {
                    release(slot->pixel);
                    release(slot->vertex);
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
                m_context->CopyResource(m_copy, m_color);
                setValues(values, time, area);
                seeDepth(nullptr);
                bindExtras(*slot);
                pass(slot->pixel, m_copyView, m_colorView, area, m_width, m_height, false);
                unseeDepth();
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            bool floatPictures() const override { return m_tonemapPs != nullptr && m_swarmsWork; }

            bool beginHdr() override
            {
                if (!readable() || m_hdrOn || m_tonemapPs == nullptr || !copyTargets())
                {
                    return false;
                }
                if (m_hdr.view == nullptr)
                {
                    D3D11_TEXTURE2D_DESC desc = {};
                    desc.Width = m_width;
                    desc.Height = m_height;
                    desc.MipLevels = desc.ArraySize = 1;
                    desc.SampleDesc.Count = 1;
                    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                    m_hdr.width = m_width;
                    m_hdr.height = m_height;
                    if (!ok(m_device->CreateTexture2D(&desc, nullptr, &m_hdr.texture), "bright picture") || !ok(m_device->CreateRenderTargetView(m_hdr.texture, nullptr, &m_hdr.target), "bright picture") ||
                        !ok(m_device->CreateShaderResourceView(m_hdr.texture, nullptr, &m_hdr.view), "bright picture"))
                    {
                        release(m_hdr.view);
                        release(m_hdr.target);
                        release(m_hdr.texture);
                        return false;
                    }
                }
                // What the screen has so far, under what is drawn now.
                m_context->CopyResource(m_copy, m_color);
                pass(m_copyPs, m_copyView, m_hdr.target, {}, m_width, m_height, false);
                m_hdrWas = m_colorView;
                m_colorView = m_hdr.target;
                D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1 };
                m_context->RSSetViewports(1, &viewport);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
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
                    const auto step = [&](float what, u32 width, u32 height, float strength)
                    {
                        float values[kEffectValues] = { what, hdr.threshold, strength, 0, hdr.spread / static_cast<float>(width), hdr.spread / static_cast<float>(height) };
                        setValues(values, 0, all);
                    };
                    for (u32 i = 0; i < kBlurs; i++)
                    {
                        step(i == 0 ? 0.0f : 1.0f, i == 0 ? m_width : m_blurs[i - 1].width, i == 0 ? m_height : m_blurs[i - 1].height, 1);
                        pass(m_blurPs, i == 0 ? m_hdr.view : m_blurs[i - 1].view, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                    }
                    for (u32 i = kBlurs - 1; i > 0; i--)
                    {
                        step(2, m_blurs[i].width, m_blurs[i].height, 0.8f);
                        pass(m_blurPs, m_blurs[i].view, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, true);
                    }
                    step(2, m_blurs[0].width, m_blurs[0].height, hdr.bloom * 0.5f);
                    pass(m_blurPs, m_blurs[0].view, m_hdr.target, all, m_width, m_height, true, area);
                }
                // Brought back for the screen, within the area: what is outside it was copied in, and is as it was.
                m_colorView = m_hdrWas;
                const float values[kEffectValues] = { hdr.exposure > 0 ? hdr.exposure : 1, m_hdr10 ? m_most : 1, hdr.plain ? 1.0f : 0.0f };
                setValues(values, 0, all);
                pass(m_tonemapPs, m_hdr.view, m_colorView, all, m_width, m_height, false, area);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
            }

            // --- Particles on the GPU ---

            SwarmSlot* swarmOf(Swarm handle)
            {
                return handle.value >= 1 && handle.value <= kSwarms && m_swarmSlots[handle.value - 1].used ? &m_swarmSlots[handle.value - 1] : nullptr;
            }

            Swarm createSwarm(u32 most) override
            {
                Swarm handle;
                if (!m_swarmsWork)
                {
                    return handle;
                }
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
                s = {};
                s.side = swarmSide(most);
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = desc.Height = s.side;
                desc.MipLevels = desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                bool fine = true;
                const float clear[4] = {};
                for (u32 i = 0; i < 2; i++)
                {
                    for (u32 k = 0; k < 2; k++)
                    {
                        fine = fine && ok(m_device->CreateTexture2D(&desc, nullptr, &s.texture[i][k]), "particles") && ok(m_device->CreateRenderTargetView(s.texture[i][k], nullptr, &s.target[i][k]), "particles") &&
                               ok(m_device->CreateShaderResourceView(s.texture[i][k], nullptr, &s.view[i][k]), "particles");
                        if (fine)
                        {
                            m_context->ClearRenderTargetView(s.target[i][k], clear);   // none alive: no age, no life
                        }
                    }
                }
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
                for (u32 i = 0; i < 2; i++)
                {
                    for (u32 k = 0; k < 2; k++)
                    {
                        release(s->view[i][k]);
                        release(s->target[i][k]);
                        release(s->texture[i][k]);
                    }
                }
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
                fillSwarm(u, m_swarmViewProjection, m_swarmRight, m_swarmUp, look, picture && picture->view, seconds, time, s.side, s.next);
                upload(m_swarmUniforms, &u, sizeof(u));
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
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                ID3D11ShaderResourceView* none[2] = {};
                m_context->PSSetShaderResources(0, 2, none);
                m_context->VSSetShaderResources(0, 2, none);
                m_context->OMSetRenderTargets(2, s->target[other], nullptr);
                const D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(s->side), static_cast<float>(s->side), 0, 1 };
                m_context->RSSetViewports(1, &viewport);
                m_context->RSSetState(m_meshRaster[1]);
                m_context->OMSetDepthStencilState(m_noDepth, 0);
                m_context->OMSetBlendState(m_meshBlend[0], nullptr, 0xFFFFFFFF);
                m_context->VSSetConstantBuffers(4, 1, &m_swarmUniforms);
                m_context->PSSetConstantBuffers(4, 1, &m_swarmUniforms);
                // On, from the one to the other.
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->IASetInputLayout(nullptr);
                m_context->VSSetShader(m_screenVs, nullptr, 0);
                m_context->PSSetShader(m_swarmStepPs, nullptr, 0);
                m_context->PSSetShaderResources(0, 2, s->view[s->current]);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 2, none);
                // Those that are new, after the newest, in place of the oldest.
                count = count < kFreshMost ? count : kFreshMost;
                count = count < s->side * s->side ? count : s->side * s->side;
                if (fresh && count)
                {
                    if (m_swarmFresh == nullptr)
                    {
                        D3D11_BUFFER_DESC desc = {};
                        desc.ByteWidth = kFreshMost * sizeof(SwarmStart);
                        desc.Usage = D3D11_USAGE_DYNAMIC;
                        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                        ok(m_device->CreateBuffer(&desc, nullptr, &m_swarmFresh), "new particles");
                    }
                    D3D11_MAPPED_SUBRESOURCE mapped = {};
                    if (m_swarmFresh && SUCCEEDED(m_context->Map(m_swarmFresh, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                    {
                        memcpy(mapped.pData, fresh, count * sizeof(SwarmStart));
                        m_context->Unmap(m_swarmFresh, 0);
                        const UINT stride = sizeof(SwarmStart), offset = 0;
                        m_context->IASetVertexBuffers(0, 1, &m_swarmFresh, &stride, &offset);
                        m_context->IASetInputLayout(m_swarmLayout);
                        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
                        m_context->VSSetShader(m_swarmFreshVs, nullptr, 0);
                        m_context->PSSetShader(m_swarmFreshPs, nullptr, 0);
                        m_context->Draw(count, 0);
                        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        s->next = (s->next + count) % (s->side * s->side);
                    }
                }
                s->current = other;
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                const D3D11_VIEWPORT screen = { 0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1 };
                m_context->RSSetViewports(1, &screen);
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
                m_context->IASetInputLayout(nullptr);
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->VSSetShader(m_swarmVs, nullptr, 0);
                m_context->PSSetShader(m_swarmPs, nullptr, 0);
                m_context->VSSetConstantBuffers(4, 1, &m_swarmUniforms);
                m_context->PSSetConstantBuffers(4, 1, &m_swarmUniforms);
                m_context->VSSetShaderResources(0, 2, s->view[s->current]);
                const TextureSlot* picture = look.texture ? m_textures.get(look.texture) : nullptr;
                if (picture && picture->view)
                {
                    m_context->PSSetShaderResources(5, 1, &picture->view);
                    m_context->PSSetSamplers(0, 1, &m_linear);
                }
                m_context->RSSetState(m_meshRaster[1]);
                m_context->OMSetBlendState(m_meshBlend[static_cast<u32>(look.blend)], nullptr, 0xFFFFFFFF);
                m_context->OMSetDepthStencilState(m_meshDepth[0], 0);
                m_context->Draw(s->side * s->side * 6, 0);
                ID3D11ShaderResourceView* none[2] = {};
                m_context->VSSetShaderResources(0, 2, none);
                m_context->PSSetShaderResources(5, 1, none);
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
                m_context->CopyResource(m_copy, m_color);
                const Scissor all;
                const auto step = [&](float what, u32 width, u32 height, float strength)
                {
                    float values[kEffectValues] = { what, bloom.threshold, strength, 0, bloom.spread / static_cast<float>(width), bloom.spread / static_cast<float>(height) };
                    setValues(values, 0, all);
                };
                for (u32 i = 0; i < kBlurs; i++)
                {
                    step(i == 0 ? 0.0f : 1.0f, i == 0 ? m_width : m_blurs[i - 1].width, i == 0 ? m_height : m_blurs[i - 1].height, 1);
                    pass(m_blurPs, i == 0 ? m_copyView : m_blurs[i - 1].view, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                }
                for (u32 i = kBlurs - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height, 0.8f);
                    pass(m_blurPs, m_blurs[i].view, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, true);
                }
                step(2, m_blurs[0].width, m_blurs[0].height, bloom.strength * 0.5f);
                pass(m_blurPs, m_blurs[0].view, m_colorView, all, m_width, m_height, true, area);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            bool grade(Texture table, float strength, const Scissor& area) override
            {
                const TextureSlot* t = m_textures.get(table);
                if (!readable() || t == nullptr || t->volume == nullptr || m_gradePs == nullptr || !copyTargets())
                {
                    return false;
                }
                m_context->CopyResource(m_copy, m_color);
                const float values[kEffectValues] = { strength, static_cast<float>(t->info.width) };
                setValues(values, 0, {});
                m_context->PSSetShaderResources(1, 1, &t->view);
                pass(m_gradePs, m_copyView, m_colorView, {}, m_width, m_height, false, area);
                ID3D11ShaderResourceView* none = nullptr;
                m_context->PSSetShaderResources(1, 1, &none);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            bool blur(float pixels, const Scissor& area) override
            {
                if (!readable() || pixels <= 0 || !copyTargets())
                {
                    return false;
                }
                m_context->CopyResource(m_copy, m_color);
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
                    pass(m_blurPs, i == 0 ? m_copyView : m_blurs[i - 1].view, m_blurs[i].target, all, m_blurs[i].width, m_blurs[i].height, false);
                }
                for (u32 i = levels - 1; i > 0; i--)
                {
                    step(2, m_blurs[i].width, m_blurs[i].height);
                    pass(m_blurPs, m_blurs[i].view, m_blurs[i - 1].target, all, m_blurs[i - 1].width, m_blurs[i - 1].height, false);
                }
                step(2, m_blurs[0].width, m_blurs[0].height);
                pass(m_blurPs, m_blurs[0].view, m_colorView, all, m_width, m_height, false, area);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            bool seesDepth() const override { return m_depthRead != nullptr && m_occlusionPs != nullptr; }
            bool tessellates() const override { return m_meshDs != nullptr; }

            bool spaceLook(const SpaceLook& look, const Scissor& area) override
            {
                if (!readable() || !m_viewDrawn || !seesDepth() || !copyTargets() || !workTargets())
                {
                    return false;
                }
                const float scale = static_cast<float>(m_height) / 720.0f;
                const auto run = [&](ID3D11PixelShader* shader, const float (&values)[kEffectValues], ID3D11ShaderResourceView* extra)
                {
                    m_context->CopyResource(m_copy, m_color);
                    setValues(values, 0, area);
                    seeDepth(extra);
                    pass(shader, m_copyView, m_colorView, area, m_width, m_height, false);
                    unseeDepth();
                };
                // Light under skin, across and then up: the second gives skin its alpha back.
                if (look.scatter > 0)
                {
                    const float across[kEffectValues] = { look.scatter, look.scatterWidth, 1, 0, 0 };
                    const float up[kEffectValues] = { look.scatter, look.scatterWidth, 0, 1, 1 };
                    run(m_scatterPs, across, nullptr);
                    run(m_scatterPs, up, nullptr);
                }
                if (look.occlusion > 0)
                {
                    const float values[kEffectValues] = { look.occlusion, look.occlusionRadius };
                    m_context->CopyResource(m_copy, m_color);
                    setValues(values, 0, area);
                    seeDepth(nullptr);
                    pass(m_occlusionPs, m_copyView, m_work.target, area, m_width, m_height, false);
                    unseeDepth();
                    run(m_occludePs, values, m_work.view);
                }
                if (look.reflections > 0)
                {
                    float values[kEffectValues];
                    look.reflectValues(values);
                    run(m_reflectPs, values, nullptr);
                }
                if (look.focus > 0 && look.focusBlur > 0)
                {
                    const float values[kEffectValues] = { look.focus, look.focusDepth, look.focusFalloff, look.focusBlur * scale, look.bokeh };
                    run(m_focusPs, values, nullptr);
                }
                if (look.exposure > 0)
                {
                    // How bright it is, a little of the way there each frame; all of the way the first.
                    const float measure[kEffectValues] = { m_metered ? look.exposureAdapt : 1.0f };
                    m_context->CopyResource(m_copy, m_color);
                    setValues(measure, 0, area);
                    pass(m_meterPs, m_copyView, m_meter.target, {}, 1, 1, false, {}, m_meshBlend[1]);
                    m_metered = true;
                    const float values[kEffectValues] = { 0, look.exposure, look.exposureRange > 1 ? look.exposureRange : 1 };
                    run(m_exposePs, values, m_meter.view);
                }
                else
                {
                    m_metered = false;
                }
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                return true;
            }

            // A picture as big as the screen for occlusion, and one pixel for how bright it is.
            bool workTargets()
            {
                if (m_work.view && m_meter.view)
                {
                    return true;
                }
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = m_width;
                desc.Height = m_height;
                desc.MipLevels = desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                const auto make = [&](Blur& b, const char* what)
                {
                    b.width = desc.Width;
                    b.height = desc.Height;
                    return b.view || (ok(m_device->CreateTexture2D(&desc, nullptr, &b.texture), what) && ok(m_device->CreateRenderTargetView(b.texture, nullptr, &b.target), what) &&
                                      ok(m_device->CreateShaderResourceView(b.texture, nullptr, &b.view), what));
                };
                bool fine = make(m_work, "occlusion picture");
                desc.Width = desc.Height = 1;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                fine = fine && make(m_meter, "exposure meter");
                return fine;
            }

            // Effects see how far away each pixel is, and perhaps a picture of their own; nothing may be drawn into either
            // meanwhile.
            void seeDepth(ID3D11ShaderResourceView* extra)
            {
                m_context->OMSetRenderTargets(0, nullptr, nullptr);
                ID3D11ShaderResourceView* views[2] = { m_viewDrawn ? m_depthRead : nullptr, extra };
                m_context->PSSetShaderResources(2, 2, views);
                m_context->PSSetSamplers(1, 1, &m_nearest);
            }

            void unseeDepth()
            {
                ID3D11ShaderResourceView* none[2] = {};
                m_context->PSSetShaderResources(2, 2, none);
            }

            bool beginSmooth(u32 samples) override
            {
                // On the screen, over what it has so far; in a picture, over what that has, with buffers of its size.
                const bool inPicture = m_screen.colorView != nullptr;
                TextureSlot* picture = inPicture ? m_textures.get(m_picture) : nullptr;
                if (!m_inFrame || m_smoothing || (inPicture ? picture == nullptr : !copyTargets()))
                {
                    return false;
                }
                Smooth& m = m_smooths[inPicture ? 1 : 0];
                const bool bright = !inPicture && (m_hdrOn || m_hdr10);
                const DXGI_FORMAT format = bright ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
                if (m.color && (m.width != m_width || m.height != m_height || m.samples != samples || m.bright != bright))
                {
                    releaseSmooth(m);
                }
                if (m.color == nullptr)
                {
                    UINT levels = 0;
                    if (FAILED(m_device->CheckMultisampleQualityLevels(format, samples, &levels)) || levels == 0)
                    {
                        return false;
                    }
                    D3D11_TEXTURE2D_DESC desc = {};
                    desc.Width = m_width;
                    desc.Height = m_height;
                    desc.MipLevels = desc.ArraySize = 1;
                    desc.SampleDesc.Count = samples;
                    desc.Format = format;
                    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
                    D3D11_TEXTURE2D_DESC depth = desc;
                    depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                    depth.BindFlags = D3D11_BIND_DEPTH_STENCIL;
                    if (!ok(m_device->CreateTexture2D(&desc, nullptr, &m.color), "smooth colour") || !ok(m_device->CreateRenderTargetView(m.color, nullptr, &m.view), "smooth colour") ||
                        !ok(m_device->CreateTexture2D(&depth, nullptr, &m.depth), "smooth depth") || !ok(m_device->CreateDepthStencilView(m.depth, nullptr, &m.depthView), "smooth depth"))
                    {
                        releaseSmooth(m);
                        return false;
                    }
                    m.width = m_width;
                    m.height = m_height;
                    m.samples = samples;
                    m.bright = bright;
                }
                // What is there so far, under what is drawn now.
                const u32 width = m_width, height = m_height;
                if (inPicture)
                {
                    pass(m_copyPs, picture->view, m.view, {}, width, height, false);
                }
                else if (m_hdrOn)
                {
                    pass(m_copyPs, m_hdr.view, m.view, {}, width, height, false);
                }
                else
                {
                    m_context->CopyResource(m_copy, m_color);
                    pass(m_copyPs, m_copyView, m.view, {}, width, height, false);
                }
                m_context->ClearDepthStencilView(m.depthView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                m_smoothWas = m_colorView;
                m_smoothDepthWas = m_depthView;
                m_colorView = m.view;
                m_depthView = m.depthView;
                D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
                m_context->RSSetViewports(1, &viewport);
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                m_smoothing = &m;
                m_smoothInto = inPicture ? picture->texture : m_hdrOn ? m_hdr.texture : m_color;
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
                m_context->ResolveSubresource(m_smoothInto, 0, m_smoothing->color, 0, m_smoothing->bright ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM);
                m_smoothing = nullptr;
                m_colorView = m_smoothWas;
                m_depthView = m_smoothDepthWas;
                m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
            }

            void releaseSmooth(Smooth& m)
            {
                release(m.depthView);
                release(m.depth);
                release(m.view);
                release(m.color);
                m = {};
            }

            void endFrame() override
            {
                endSmooth({});
                endHdr({}, {});
                endTarget();
                NX_ASSERT(m_inFrame);
                m_inFrame = false;
                ID3D11Texture2D* backBuffer = nullptr;
                if (SUCCEEDED(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
                {
                    ID3D11RenderTargetView* shown = nullptr;
                    if (!m_hdr10)
                    {
                        m_context->CopyResource(backBuffer, m_color);
                    }
                    else if (copyTargets() && ok(m_device->CreateRenderTargetView(backBuffer, nullptr, &shown), "screen"))
                    {
                        // As the HDR display wants it.
                        m_context->CopyResource(m_copy, m_color);
                        const float values[kEffectValues] = { m_paperWhite, m_most, 0 };
                        setValues(values, 0, {});
                        pass(m_presentPs, m_copyView, shown, {}, m_width, m_height, false);
                        release(shown);
                    }
                    release(backBuffer);
                }
                const HRESULT shown = m_swapchain->Present(m_wait ? 1 : 0, 0);
                if (shown == DXGI_ERROR_DEVICE_REMOVED || shown == DXGI_ERROR_DEVICE_RESET)
                {
                    m_lost = true;
                    NX_ERROR("d3d11: the device was lost (0x%08lx, reason 0x%08lx); nothing more is drawn",
                             static_cast<unsigned long>(shown), static_cast<unsigned long>(m_device->GetDeviceRemovedReason()));
                }
                m_last = m_current;
            }

            bool readTarget(Texture handle, u8* pixels, size_t bytes) override
            {
                const TextureSlot* t = m_textures.get(handle);
                if (t == nullptr || t->target == nullptr || pixels == nullptr || handle == m_picture || bytes < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                D3D11_TEXTURE2D_DESC desc;
                t->texture->GetDesc(&desc);
                desc.Usage = D3D11_USAGE_STAGING;
                desc.BindFlags = 0;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                desc.MiscFlags = 0;
                ID3D11Texture2D* staging = nullptr;
                if (!ok(m_device->CreateTexture2D(&desc, nullptr, &staging), "picture read back"))
                {
                    return false;
                }
                m_context->CopyResource(staging, t->texture);
                D3D11_MAPPED_SUBRESOURCE mapped;
                const bool read = SUCCEEDED(m_context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
                if (read)
                {
                    const size_t row = static_cast<size_t>(t->info.width) * 4;
                    for (u32 y = 0; y < t->info.height; y++)
                    {
                        memcpy(pixels + y * row, static_cast<const u8*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, row);
                    }
                    m_context->Unmap(staging, 0);
                }
                release(staging);
                return read;
            }

            bool capture(u8* pixels, size_t bytes) override
            {
                const size_t row = static_cast<size_t>(m_width) * 4;
                if (pixels == nullptr || bytes < row * m_height || m_inFrame || m_color == nullptr)
                {
                    return false;
                }
                // On an HDR screen, as it would be without: white and what is brighter, white.
                ID3D11Texture2D* from = m_color;
                if (m_hdr10)
                {
                    if (!copyTargets() || !workTargets())
                    {
                        return false;
                    }
                    m_context->CopyResource(m_copy, m_color);
                    pass(m_copyPs, m_copyView, m_work.target, {}, m_width, m_height, false);
                    m_context->OMSetRenderTargets(1, &m_colorView, m_depthView);
                    from = m_work.texture;
                }
                D3D11_TEXTURE2D_DESC desc;
                from->GetDesc(&desc);
                desc.Usage = D3D11_USAGE_STAGING;
                desc.BindFlags = 0;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                desc.MiscFlags = 0;
                ID3D11Texture2D* staging = nullptr;
                if (!ok(m_device->CreateTexture2D(&desc, nullptr, &staging), "capture texture"))
                {
                    return false;
                }
                m_context->CopyResource(staging, from);
                D3D11_MAPPED_SUBRESOURCE mapped;
                const bool read = SUCCEEDED(m_context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
                if (read)
                {
                    for (u32 y = 0; y < m_height; y++)
                    {
                        memcpy(pixels + y * row, static_cast<const u8*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, row);
                    }
                    m_context->Unmap(staging, 0);
                }
                release(staging);
                return read;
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
                IDXGISwapChain3* three = nullptr;
                const bool can = m_presentPs && SUCCEEDED(m_swapchain->QueryInterface(IID_PPV_ARGS(&three))) &&
                                 SUCCEEDED(three->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support)) && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT);
                release(three);
                if (on && !can)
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
            static bool ok(HRESULT result, const char* what)
            {
                if (FAILED(result))
                {
                    NX_ERROR("d3d11: %s failed (0x%08lx)", what, static_cast<unsigned long>(result));
                }
                return SUCCEEDED(result);
            }

            enum class Mode : u8 { None, Flat, Mesh, Shadow, Screen };

            void upload(ID3D11Buffer* buffer, const void* data, size_t size)
            {
                D3D11_MAPPED_SUBRESOURCE mapped;
                if (SUCCEEDED(m_context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                {
                    memcpy(mapped.pData, data, size);
                    m_context->Unmap(buffer, 0);
                }
            }

            // Whatever a kind of drawing needs that isn't set for each draw.
            ID3DBlob* compile(const std::string& source, const char* profile, char* error, size_t errorSize)
            {
                ID3DBlob* code = nullptr;
                ID3DBlob* why = nullptr;
                D3DCompile(source.data(), source.size(), "effect", nullptr, nullptr, "effectMain", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_PACK_MATRIX_COLUMN_MAJOR, 0, &code, &why);
                if (code == nullptr && errorSize)
                {
                    snprintf(error, errorSize, "%s", why ? static_cast<const char*>(why->GetBufferPointer()) : "it can't be compiled");
                }
                release(why);
                return code;
            }

            // Whether what has been drawn can be read back now: see canReadBack.
            bool readable() const { return canReadBack(m_inFrame, m_screen.colorView != nullptr, m_smoothing != nullptr, m_shadowing); }

            void setValues(const float* values, float time, const Scissor& area)
            {
                shaders::EffectUniforms u;
                fillEffect(u, values, time, area, m_width, m_height, m_scene, m_viewDrawn);
                upload(m_effectUniforms, &u, sizeof(u));
                m_context->PSSetConstantBuffers(3, 1, &m_effectUniforms);
            }

            // Covers a target with a picture. Only part of it is changed, if there is a clip.
            void pass(ID3D11PixelShader* shader, ID3D11ShaderResourceView* from, ID3D11RenderTargetView* to, const Scissor& area, u32 width, u32 height, bool adds, const Scissor& clip = {},
                      ID3D11BlendState* blend = nullptr)
            {
                m_mode = Mode::None;
                m_bound = {};
                m_boundTexture = {};
                ID3D11ShaderResourceView* none = nullptr;
                m_context->PSSetShaderResources(0, 1, &none);
                m_context->OMSetRenderTargets(1, &to, nullptr);
                D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
                if (area.enabled)
                {
                    viewport = { static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.width), static_cast<float>(area.height), 0, 1 };
                }
                m_context->RSSetViewports(1, &viewport);
                m_context->RSSetState(clip.enabled ? m_clipRaster : m_meshRaster[0]);
                if (clip.enabled)
                {
                    const D3D11_RECT rect = { clip.x, clip.y, clip.x + clip.width, clip.y + clip.height };
                    m_context->RSSetScissorRects(1, &rect);
                }
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->IASetInputLayout(nullptr);
                m_context->VSSetShader(m_screenVs, nullptr, 0);
                m_context->PSSetShader(shader, nullptr, 0);
                m_context->PSSetShaderResources(0, 1, &from);
                m_context->PSSetSamplers(0, 1, &m_linear);
                m_context->OMSetBlendState(blend ? blend : m_meshBlend[adds ? 2 : 0], nullptr, 0xFFFFFFFF);
                m_context->OMSetDepthStencilState(m_noDepth, 0);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, &none);
                m_current.draws++;
            }

            // Room for what effects read from, made when the first is used.
            bool copyTargets()
            {
                if (m_copyView)
                {
                    return true;
                }
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = m_width;
                desc.Height = m_height;
                desc.MipLevels = desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                desc.Format = m_hdr10 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                bool fine = ok(m_device->CreateTexture2D(&desc, nullptr, &m_copy), "effect picture") && ok(m_device->CreateShaderResourceView(m_copy, nullptr, &m_copyView), "effect picture");
                desc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                for (Blur& b : m_blurs)
                {
                    desc.Width = desc.Width > 2 ? desc.Width / 2 : 1;
                    desc.Height = desc.Height > 2 ? desc.Height / 2 : 1;
                    b.width = desc.Width;
                    b.height = desc.Height;
                    fine = fine && ok(m_device->CreateTexture2D(&desc, nullptr, &b.texture), "blur") && ok(m_device->CreateRenderTargetView(b.texture, nullptr, &b.target), "blur") &&
                           ok(m_device->CreateShaderResourceView(b.texture, nullptr, &b.view), "blur");
                }
                return fine;
            }

            void use(Mode mode)
            {
                if (m_mode == mode)
                {
                    return;
                }
                m_mode = mode;
                m_bound = {};
                m_boundTexture = {};
                D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1 };
                if (mode == Mode::Shadow)
                {
                    const int split = m_shadowTile < 0 ? 1 : m_shadowSplit;
                    viewport.Width = viewport.Height = static_cast<float>(kShadowSize / split);
                    viewport.TopLeftX = static_cast<float>((m_shadowTile < 0 ? 0 : m_shadowTile % split) * (kShadowSize / split));
                    viewport.TopLeftY = static_cast<float>((m_shadowTile < 0 ? 0 : m_shadowTile / split) * (kShadowSize / split));
                }
                else if (mode != Mode::Flat && m_area.enabled)
                {
                    viewport = { static_cast<float>(m_area.x), static_cast<float>(m_area.y), static_cast<float>(m_area.width), static_cast<float>(m_area.height), 0, 1 };
                }
                m_context->RSSetViewports(1, &viewport);
                if (mode == Mode::Flat)
                {
                    m_context->IASetInputLayout(m_layout);
                    m_context->VSSetShader(m_vertexShader, nullptr, 0);
                    m_context->VSSetConstantBuffers(0, 1, &m_uniforms);
                    m_context->PSSetShader(m_pixelShader, nullptr, 0);
                    return;
                }
                ID3D11Buffer* blocks[2] = { m_viewUniforms, m_objectUniforms };
                m_context->VSSetConstantBuffers(0, 2, blocks);
                m_context->PSSetConstantBuffers(0, 2, blocks);
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->IASetInputLayout(mode == Mode::Screen ? nullptr : m_meshLayout);
                m_context->VSSetShader(mode == Mode::Shadow ? m_shadowVs : mode == Mode::Screen ? m_screenVs : m_meshVs, nullptr, 0);
                m_context->PSSetShader(mode == Mode::Mesh ? m_meshPs : nullptr, nullptr, 0);
                if (mode == Mode::Shadow)
                {
                    m_context->RSSetState(m_shadowRaster);
                    m_context->OMSetDepthStencilState(m_meshDepth[1], 0);
                    m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                }
                else
                {
                    m_context->RSSetState(m_meshRaster[0]);
                    m_context->PSSetShaderResources(1, 1, &m_shadowView);
                    m_context->PSSetSamplers(1, 1, &m_shadowSampler);
                }
            }

            bool createMeshState()
            {
                using namespace shaders;
                const D3D11_INPUT_ELEMENT_DESC layout[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, x), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, nx), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(MeshVertex, r), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshVertex, u), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                };
                bool fine = ok(m_device->CreateVertexShader(meshVs, sizeof(meshVs), nullptr, &m_meshVs), "mesh shader") &&
                            ok(m_device->CreatePixelShader(meshPs, sizeof(meshPs), nullptr, &m_meshPs), "mesh shader") &&
                            ok(m_device->CreateVertexShader(shadowVs, sizeof(shadowVs), nullptr, &m_shadowVs), "shadow shader") &&
                            ok(m_device->CreateVertexShader(screenVs, sizeof(screenVs), nullptr, &m_screenVs), "screen shader") &&
                            ok(m_device->CreatePixelShader(skyPs, sizeof(skyPs), nullptr, &m_skyPs), "sky shader") &&
                            ok(m_device->CreatePixelShader(fieldPs, sizeof(fieldPs), nullptr, &m_fieldPs), "field shader") &&
                            ok(m_device->CreateInputLayout(layout, ARRAYSIZE(layout), meshVs, sizeof(meshVs), &m_meshLayout), "mesh layout");
                // Tessellation, where there are hull and domain shaders: without them, meshes are drawn as they are.
                if (fine && m_device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0 &&
                    !(SUCCEEDED(m_device->CreateVertexShader(meshTessVs, sizeof(meshTessVs), nullptr, &m_meshTessVs)) &&
                      SUCCEEDED(m_device->CreateHullShader(meshHs, sizeof(meshHs), nullptr, &m_meshHs)) &&
                      SUCCEEDED(m_device->CreateDomainShader(meshDs, sizeof(meshDs), nullptr, &m_meshDs))))
                {
                    release(m_meshTessVs);
                    release(m_meshHs);
                    release(m_meshDs);
                }
                // Copies: the same, and each one's world, as four columns, and tint, a step for each copy. Without
                // them, each is drawn on its own.
                const D3D11_INPUT_ELEMENT_DESC copies[] = {
                    layout[0], layout[1], layout[2], layout[3],
                    { "WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
                    { "WORLD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
                    { "TINT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
                };
                if (fine && !(ok(m_device->CreateVertexShader(meshCopiesVs, sizeof(meshCopiesVs), nullptr, &m_meshCopiesVs), "copies shader") &&
                              ok(m_device->CreateVertexShader(shadowCopiesVs, sizeof(shadowCopiesVs), nullptr, &m_shadowCopiesVs), "copies shader") &&
                              ok(m_device->CreateInputLayout(copies, ARRAYSIZE(copies), meshCopiesVs, sizeof(meshCopiesVs), &m_copiesLayout), "copies layout")))
                {
                    release(m_meshCopiesVs);
                    release(m_shadowCopiesVs);
                    release(m_copiesLayout);
                }
                const auto uniforms = [&](UINT size, ID3D11Buffer** buffer)
                {
                    D3D11_BUFFER_DESC desc = {};
                    desc.ByteWidth = size;
                    desc.Usage = D3D11_USAGE_DYNAMIC;
                    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    fine = fine && ok(m_device->CreateBuffer(&desc, nullptr, buffer), "uniform buffer");
                };
                uniforms(sizeof(ViewUniforms), &m_viewUniforms);
                uniforms(sizeof(ObjectUniforms), &m_objectUniforms);
                uniforms(sizeof(FieldUniforms), &m_fieldUniforms);
                uniforms(sizeof(EffectUniforms), &m_effectUniforms);
                fine = fine && ok(m_device->CreatePixelShader(blurPs, sizeof(blurPs), nullptr, &m_blurPs), "blur shader") &&
                       ok(m_device->CreatePixelShader(copyPs, sizeof(copyPs), nullptr, &m_copyPs), "copy shader") &&
                       ok(m_device->CreatePixelShader(gradePs, sizeof(gradePs), nullptr, &m_gradePs), "grade shader") &&
                       ok(m_device->CreatePixelShader(occlusionPs, sizeof(occlusionPs), nullptr, &m_occlusionPs), "occlusion shader") &&
                       ok(m_device->CreatePixelShader(occludePs, sizeof(occludePs), nullptr, &m_occludePs), "occlusion shader") &&
                       ok(m_device->CreatePixelShader(reflectPs, sizeof(reflectPs), nullptr, &m_reflectPs), "reflection shader") &&
                       ok(m_device->CreatePixelShader(focusPs, sizeof(focusPs), nullptr, &m_focusPs), "focus shader") &&
                       ok(m_device->CreatePixelShader(scatterPs, sizeof(scatterPs), nullptr, &m_scatterPs), "skin shader") &&
                       ok(m_device->CreatePixelShader(meterPs, sizeof(meterPs), nullptr, &m_meterPs), "exposure shader") &&
                       ok(m_device->CreatePixelShader(exposePs, sizeof(exposePs), nullptr, &m_exposePs), "exposure shader") &&
                       ok(m_device->CreatePixelShader(tonemapPs, sizeof(tonemapPs), nullptr, &m_tonemapPs), "tone shader") &&
                       ok(m_device->CreatePixelShader(presentPs, sizeof(presentPs), nullptr, &m_presentPs), "HDR shader");
                // Particles on the GPU: where they can't be made, there are none, and the CPU's are used.
                const D3D11_INPUT_ELEMENT_DESC freshLayout[] = {
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                };
                uniforms(sizeof(SwarmUniforms), &m_swarmUniforms);
                m_swarmsWork = fine && SUCCEEDED(m_device->CreatePixelShader(swarmStepPs, sizeof(swarmStepPs), nullptr, &m_swarmStepPs)) &&
                               SUCCEEDED(m_device->CreatePixelShader(swarmFreshPs, sizeof(swarmFreshPs), nullptr, &m_swarmFreshPs)) &&
                               SUCCEEDED(m_device->CreatePixelShader(swarmPs, sizeof(swarmPs), nullptr, &m_swarmPs)) &&
                               SUCCEEDED(m_device->CreateVertexShader(swarmFreshVs, sizeof(swarmFreshVs), nullptr, &m_swarmFreshVs)) &&
                               SUCCEEDED(m_device->CreateVertexShader(swarmVs, sizeof(swarmVs), nullptr, &m_swarmVs)) &&
                               SUCCEEDED(m_device->CreateInputLayout(freshLayout, 2, swarmFreshVs, sizeof(swarmFreshVs), &m_swarmLayout));
                for (u32 i = 0; i < static_cast<u32>(Blend::Count); i++)
                {
                    const Blend b = static_cast<Blend>(i);
                    D3D11_BLEND_DESC desc = {};
                    describe(b, desc.RenderTarget[0]);
                    fine = fine && ok(m_device->CreateBlendState(&desc, &m_meshBlend[i]), "blend state");
                }
                D3D11_DEPTH_STENCIL_DESC depth = {};
                depth.DepthEnable = TRUE;
                depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
                for (u32 i = 0; i < 2; i++)
                {
                    depth.DepthWriteMask = i ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
                    fine = fine && ok(m_device->CreateDepthStencilState(&depth, &m_meshDepth[i]), "depth state");
                }
                depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
                fine = fine && ok(m_device->CreateDepthStencilState(&depth, &m_skyDepth), "depth state");
                D3D11_DEPTH_STENCIL_DESC none = {};
                none.DepthFunc = D3D11_COMPARISON_ALWAYS;
                fine = fine && ok(m_device->CreateDepthStencilState(&none, &m_noDepth), "depth state");
                D3D11_RASTERIZER_DESC raster = {};
                raster.FillMode = D3D11_FILL_SOLID;
                raster.FrontCounterClockwise = TRUE;
                raster.DepthClipEnable = TRUE;
                for (u32 i = 0; i < 2; i++)
                {
                    raster.CullMode = static_cast<Cull>(i) == Cull::Back ? D3D11_CULL_BACK : D3D11_CULL_NONE;
                    fine = fine && ok(m_device->CreateRasterizerState(&raster, &m_meshRaster[i]), "raster state");
                }
                raster.CullMode = D3D11_CULL_NONE;
                raster.FillMode = D3D11_FILL_WIREFRAME;
                fine = fine && ok(m_device->CreateRasterizerState(&raster, &m_meshRaster[2]), "raster state");
                raster.FillMode = D3D11_FILL_SOLID;
                raster.ScissorEnable = TRUE;
                fine = fine && ok(m_device->CreateRasterizerState(&raster, &m_clipRaster), "raster state");
                raster.ScissorEnable = FALSE;
                // Pushed away a little, so that a surface doesn't shade itself.
                raster.DepthBias = 60;
                raster.SlopeScaledDepthBias = 2.0f;
                raster.DepthClipEnable = FALSE;
                fine = fine && ok(m_device->CreateRasterizerState(&raster, &m_shadowRaster), "raster state");

                D3D11_TEXTURE2D_DESC map = {};
                map.Width = map.Height = kShadowSize;
                map.MipLevels = 1;
                map.ArraySize = kShadowLayers;
                map.Format = DXGI_FORMAT_R32_TYPELESS;
                map.SampleDesc.Count = 1;
                map.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
                D3D11_DEPTH_STENCIL_VIEW_DESC target = {};
                target.Format = DXGI_FORMAT_D32_FLOAT;
                target.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                target.Texture2DArray.ArraySize = 1;
                D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
                view.Format = DXGI_FORMAT_R32_FLOAT;
                view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                view.Texture2DArray.MipLevels = 1;
                view.Texture2DArray.ArraySize = kShadowLayers;
                // Read as it is, and compared in the shader.
                D3D11_SAMPLER_DESC sampler = {};
                sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
                D3D11_SAMPLER_DESC wrap = {};
                wrap.Filter = D3D11_FILTER_ANISOTROPIC;
                wrap.MaxAnisotropy = 8;
                wrap.AddressU = wrap.AddressV = wrap.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
                wrap.ComparisonFunc = D3D11_COMPARISON_NEVER;
                wrap.MaxLOD = D3D11_FLOAT32_MAX;
                fine = fine && ok(m_device->CreateTexture2D(&map, nullptr, &m_shadowMap), "shadow map");
                for (u32 i = 0; i < kShadowLayers && fine; i++)
                {
                    target.Texture2DArray.FirstArraySlice = i;
                    fine = ok(m_device->CreateDepthStencilView(m_shadowMap, &target, &m_shadowTargets[i]), "shadow target");
                }
                return fine &&
                       ok(m_device->CreateShaderResourceView(m_shadowMap, &view, &m_shadowView), "shadow view") &&
                       ok(m_device->CreateSamplerState(&sampler, &m_shadowSampler), "shadow sampler") &&
                       ok(m_device->CreateSamplerState(&wrap, &m_wrap), "sampler");
            }

            void setScissor(const Scissor& s)
            {
                const ClipRect c = clampScissor(s, m_width, m_height);
                const D3D11_RECT rect = { c.x, c.y, c.x + c.width, c.y + c.height };
                m_context->RSSetScissorRects(1, &rect);
            }

            bool createDevice()
            {
                const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
                HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
                if (FAILED(result))
                {
                    // Software rendering, for machines without a GPU such as build servers.
                    m_warp = true;
                    result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
                }
                return ok(result, "device");
            }

            bool createSwapchain()
            {
                IDXGIDevice* dxgiDevice = nullptr;
                IDXGIAdapter* adapter = nullptr;
                IDXGIFactory2* factory = nullptr;
                bool created = ok(m_device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)), "dxgi device") &&
                               ok(dxgiDevice->GetAdapter(&adapter), "adapter") &&
                               ok(adapter->GetParent(IID_PPV_ARGS(&factory)), "factory");
                if (created)
                {
                    DXGI_SWAP_CHAIN_DESC1 desc = {};
                    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    desc.SampleDesc.Count = 1;
                    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                    desc.BufferCount = 2;
                    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
#if defined(NX_UWP)
                    created = ok(factory->CreateSwapChainForCoreWindow(m_device, m_window->window, &desc, nullptr, &m_swapchain), "swap chain");
#else
                    created = ok(factory->CreateSwapChainForHwnd(m_device, m_window, &desc, nullptr, nullptr, &m_swapchain), "swap chain");
                    factory->MakeWindowAssociation(m_window, DXGI_MWA_NO_ALT_ENTER);
#endif
                }
                release(factory);
                release(adapter);
                release(dxgiDevice);
                return created;
            }

            bool createShaders()
            {
                using namespace shaders;
                const D3D11_INPUT_ELEMENT_DESC layout[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, x), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, r), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, u), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                };
                D3D11_BUFFER_DESC uniforms = {};
                uniforms.ByteWidth = sizeof(Mat4);
                uniforms.Usage = D3D11_USAGE_DYNAMIC;
                uniforms.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                uniforms.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                D3D11_BUFFER_DESC stream = uniforms;
                stream.ByteWidth = kStreamVertices * static_cast<UINT>(sizeof(Vertex));
                stream.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                D3D11_SAMPLER_DESC sampler = {};
                sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
                sampler.MaxLOD = D3D11_FLOAT32_MAX;
                D3D11_SAMPLER_DESC nearest = sampler;
                nearest.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                return ok(m_device->CreateVertexShader(basicVs, sizeof(basicVs), nullptr, &m_vertexShader), "vertex shader") &&
                       ok(m_device->CreatePixelShader(basicPs, sizeof(basicPs), nullptr, &m_pixelShader), "pixel shader") &&
                       ok(m_device->CreatePixelShader(maskPs, sizeof(maskPs), nullptr, &m_maskShader), "pixel shader") &&
                       ok(m_device->CreateInputLayout(layout, ARRAYSIZE(layout), basicVs, sizeof(basicVs), &m_layout), "input layout") &&
                       ok(m_device->CreateBuffer(&uniforms, nullptr, &m_uniforms), "uniform buffer") &&
                       ok(m_device->CreateBuffer(&stream, nullptr, &m_stream[0]), "stream buffer") &&
                       ok(m_device->CreateSamplerState(&sampler, &m_linear), "sampler") &&
                       ok(m_device->CreateSamplerState(&nearest, &m_nearest), "sampler");
            }

            void releaseTargets()
            {
                releaseSmooth(m_smooths[0]);
                releaseSmooth(m_smooths[1]);
                release(m_copyView);
                release(m_copy);
                for (Blur& b : m_blurs)
                {
                    release(b.view);
                    release(b.target);
                    release(b.texture);
                }
                release(m_work.view);
                release(m_work.target);
                release(m_work.texture);
                release(m_hdr.view);
                release(m_hdr.target);
                release(m_hdr.texture);
                release(m_colorView);
                release(m_depthView);
                release(m_depthRead);
                release(m_color);
                release(m_depth);
            }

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
                if (width == m_width && height == m_height && m_depthView && m_hdr10 == m_hdr10Wanted)
                {
                    return true;
                }
                m_context->OMSetRenderTargets(0, nullptr, nullptr);
                releaseTargets();
                m_hdr10 = m_hdr10Wanted;
                m_width = width;
                m_height = height;

                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = width;
                desc.Height = height;
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET;
                D3D11_TEXTURE2D_DESC depth = desc;
                // Read by effects too.
                depth.Format = DXGI_FORMAT_R24G8_TYPELESS;
                depth.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
                D3D11_DEPTH_STENCIL_VIEW_DESC write = {};
                write.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                write.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                D3D11_SHADER_RESOURCE_VIEW_DESC read = {};
                read.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                read.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                read.Texture2D.MipLevels = 1;
                desc.Format = m_hdr10 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
                return ok(m_swapchain->ResizeBuffers(0, width, height, m_hdr10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, 0), "resize") && screenColours() &&
                       ok(m_device->CreateTexture2D(&desc, nullptr, &m_color), "colour target") &&
                       ok(m_device->CreateRenderTargetView(m_color, nullptr, &m_colorView), "colour view") &&
                       ok(m_device->CreateTexture2D(&depth, nullptr, &m_depth), "depth target") &&
                       ok(m_device->CreateDepthStencilView(m_depth, &write, &m_depthView), "depth view") &&
                       ok(m_device->CreateShaderResourceView(m_depth, &read, &m_depthRead), "depth read");
            }

            NativeWindow m_window;
            ID3D11Device* m_device = nullptr;
            ID3D11DeviceContext* m_context = nullptr;
            IDXGISwapChain1* m_swapchain = nullptr;
            ID3D11VertexShader* m_vertexShader = nullptr;
            ID3D11PixelShader* m_pixelShader = nullptr;
            ID3D11PixelShader* m_maskShader = nullptr;
            ID3D11InputLayout* m_layout = nullptr;
            ID3D11Buffer* m_uniforms = nullptr;
            // Chunk 0 made with the device, the others when a frame first needs them (see streamPlace).
            ID3D11Buffer* m_stream[kStreamChunks] = {};
            ID3D11SamplerState* m_linear = nullptr;
            ID3D11SamplerState* m_nearest = nullptr;
            // Made as textures ask for them: sharp or not, clamped, repeated or mirrored, and 1, 2, 4, 8 or 16 at a slant.
            ID3D11SamplerState* m_sampling[2][3][5] = {};
            ID3D11Texture2D* m_color = nullptr;
            ID3D11Texture2D* m_depth = nullptr;
            ID3D11RenderTargetView* m_colorView = nullptr;
            ID3D11DepthStencilView* m_depthView = nullptr;
            HandlePool<BufferSlot, BufferTag> m_buffers;
            HandlePool<PipelineSlot, PipelineTag> m_pipelines;
            HandlePool<TextureSlot, TextureTag> m_textures;
            HandlePool<MeshSlot, MeshTag> m_meshes;
            HandlePool<EffectSlot, EffectTag> m_effects;
            ID3D11Buffer* m_effectUniforms = nullptr;
            ID3D11PixelShader* m_blurPs = nullptr;
            ID3D11PixelShader* m_copyPs = nullptr;
            ID3D11PixelShader* m_gradePs = nullptr;
            ID3D11PixelShader* m_occlusionPs = nullptr;
            ID3D11PixelShader* m_occludePs = nullptr;
            ID3D11PixelShader* m_reflectPs = nullptr;
            ID3D11PixelShader* m_focusPs = nullptr;
            ID3D11PixelShader* m_scatterPs = nullptr;
            ID3D11PixelShader* m_meterPs = nullptr;
            ID3D11PixelShader* m_exposePs = nullptr;
            ID3D11PixelShader* m_tonemapPs = nullptr;
            ID3D11PixelShader* m_presentPs = nullptr;
            // Light brighter than white: the screen as it is drawn meanwhile, and what it was.
            Blur m_hdr = {};
            ID3D11RenderTargetView* m_hdrWas = nullptr;
            bool m_hdrOn = false;
            // Particles on the GPU.
            SwarmSlot m_swarmSlots[kSwarms] = {};
            ID3D11PixelShader* m_swarmStepPs = nullptr;
            ID3D11PixelShader* m_swarmFreshPs = nullptr;
            ID3D11PixelShader* m_swarmPs = nullptr;
            ID3D11VertexShader* m_swarmFreshVs = nullptr;
            ID3D11VertexShader* m_swarmVs = nullptr;
            ID3D11InputLayout* m_swarmLayout = nullptr;
            ID3D11Buffer* m_swarmUniforms = nullptr;
            ID3D11Buffer* m_swarmFresh = nullptr;
            bool m_swarmsWork = false;
            Mat4 m_swarmViewProjection;
            Vec3 m_swarmRight, m_swarmUp;
            ID3D11ShaderResourceView* m_depthRead = nullptr;
            // The last view in space this frame: what effects need to see it. See EffectUniforms.
            float m_scene[12] = {};
            bool m_viewDrawn = false;
            Blur m_work = {}, m_meter = {};
            bool m_metered = false;
            ID3D11DepthStencilState* m_noDepth = nullptr;
            ID3D11RasterizerState* m_clipRaster = nullptr;
            ID3D11Texture2D* m_copy = nullptr;
            // Many samples to a pixel, for smooth edges, and what they come to.
            // Many samples to a pixel: the screen's, and a picture's.
            Smooth m_smooths[2] = {};
            Smooth* m_smoothing = nullptr;
            ID3D11Texture2D* m_smoothInto = nullptr;
            ID3D11RenderTargetView* m_smoothWas = nullptr;
            ID3D11DepthStencilView* m_smoothDepthWas = nullptr;
            Texture m_picture;   // drawn into now
            ID3D11ShaderResourceView* m_copyView = nullptr;
            Blur m_blurs[kBlurs] = {};
            float m_viewTime = 0;
            ID3D11VertexShader* m_meshVs = nullptr;
            ID3D11PixelShader* m_meshPs = nullptr;
            ID3D11VertexShader* m_meshTessVs = nullptr;   // tessellation's, on feature level 11
            ID3D11HullShader* m_meshHs = nullptr;
            ID3D11DomainShader* m_meshDs = nullptr;
            ID3D11VertexShader* m_shadowVs = nullptr;
            ID3D11VertexShader* m_screenVs = nullptr;
            ID3D11PixelShader* m_skyPs = nullptr;
            ID3D11PixelShader* m_fieldPs = nullptr;
            ID3D11InputLayout* m_meshLayout = nullptr;
            // Many copies of a mesh at once: their shaders, what they read, and a buffer of their worlds and tints.
            ID3D11InputLayout* m_copiesLayout = nullptr;
            ID3D11VertexShader* m_meshCopiesVs = nullptr;
            ID3D11VertexShader* m_shadowCopiesVs = nullptr;
            ID3D11Buffer* m_copyBuffer = nullptr;
            u32 m_copyCapacity = 0;
            const MeshCopy* m_copies = nullptr;
            u32 m_copyCount = 0;
            ID3D11Buffer* m_viewUniforms = nullptr;
            ID3D11Buffer* m_objectUniforms = nullptr;
            ID3D11Buffer* m_fieldUniforms = nullptr;
            ID3D11BlendState* m_meshBlend[static_cast<u32>(Blend::Count)] = {};
            ID3D11DepthStencilState* m_meshDepth[2] = {};
            ID3D11DepthStencilState* m_stencil[3] = {};  // write, inside, outside
            ID3D11BlendState* m_noColor = nullptr;

            bool stencilStates()
            {
                if (m_noColor)
                {
                    return true;
                }
                bool fine = true;
                for (u32 i = 0; i < 3; i++)
                {
                    D3D11_DEPTH_STENCIL_DESC d = {};
                    d.DepthFunc = D3D11_COMPARISON_ALWAYS;
                    d.StencilEnable = TRUE;
                    d.StencilReadMask = d.StencilWriteMask = 0xFF;
                    D3D11_DEPTH_STENCILOP_DESC& f = d.FrontFace;
                    f.StencilFailOp = f.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
                    f.StencilPassOp = i == 0 ? D3D11_STENCIL_OP_REPLACE : D3D11_STENCIL_OP_KEEP;
                    f.StencilFunc = i == 0 ? D3D11_COMPARISON_ALWAYS : i == 1 ? D3D11_COMPARISON_EQUAL : D3D11_COMPARISON_NOT_EQUAL;
                    d.BackFace = f;
                    fine = fine && ok(m_device->CreateDepthStencilState(&d, &m_stencil[i]), "stencil state");
                }
                D3D11_BLEND_DESC b = {};
                b.RenderTarget[0].RenderTargetWriteMask = 0;
                fine = fine && ok(m_device->CreateBlendState(&b, &m_noColor), "blend state");
                return fine;
            }
            ID3D11DepthStencilState* m_skyDepth = nullptr;
            ID3D11RasterizerState* m_meshRaster[3] = {};  // the last, of lines
            ID3D11RasterizerState* m_shadowRaster = nullptr;
            ID3D11Texture2D* m_shadowMap = nullptr;
            static constexpr u32 kShadowLayers = 6;   // the sun far, the sun near, a spotlight, a light all round in two, more lights' tiles
            int m_shadowSplit = 2;                    // tiles across a layer: 2 for a light all round's, 4 for more lights'
            int m_shadowTile = -1;                    // the quarter of a layer a face of the cube is drawn in, or -1
            ID3D11DepthStencilView* m_shadowTargets[kShadowLayers] = {};
            ID3D11ShaderResourceView* m_shadowView = nullptr;
            ID3D11SamplerState* m_shadowSampler = nullptr;
            ID3D11SamplerState* m_wrap = nullptr;
            Scissor m_area;
            // The screen's, while a picture is drawn into instead.
            struct Screen
            {
                ID3D11RenderTargetView* colorView;
                ID3D11DepthStencilView* depthView;
                u32 width, height;
            };
            Screen m_screen = {};
            Mode m_mode = Mode::None;
            bool m_shadowing = false;
            Texture m_white;
            Pipeline m_bound;
            Texture m_boundTexture;
            Texture m_viewSky;        // the view's sky picture, on 9 unless a reflection box's is
            bool m_skyAside = false;
            Stats m_current;
            Stats m_last;
            size_t m_bufferBytes = 0;
            size_t m_textureBytes = 0;
            u32 m_streamed = 0;
            u32 m_width = 0;
            u32 m_height = 0;
            bool m_wait = true;
            bool m_inFrame = false;
            bool m_warp = false;
            bool m_lost = false;
            bool m_hdr10 = false, m_hdr10Wanted = false;   // the screen sent as HDR10: as it is, and from the next frame
            float m_paperWhite = 200, m_peak = 1000, m_most = 1;    // removed or reset: Present said so, once
        };
    }

    Device* createD3D11Device(void* nativeWindow)
    {
        D3D11Device* device = create<D3D11Device>(MemTag::General, static_cast<NativeWindow>(nativeWindow));
        if (device && !device->init())
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
