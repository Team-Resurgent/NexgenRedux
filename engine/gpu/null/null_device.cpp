#include "gpu/gpu.h"

#include <string.h>

namespace nx::gpu
{
    namespace
    {
        struct NullBuffer
        {
            u32 count;
        };

        struct NullMesh
        {
            u32 vertices, indices;
            bool dynamic;
        };

        struct NullPipeline
        {
            PipelineDesc desc;
        };

        struct NullTexture
        {
            TextureInfo info;
            bool target;
            bool dynamic;
        };

        // Draws nothing but checks everything, so logic can be tested on any machine.
        class NullDevice final : public Device
        {
        public:
            NullDevice(u32 width, u32 height) : m_width(width), m_height(height)
            {
                m_ready = m_buffers.init(1024, MemTag::Buffer) && m_pipelines.init(64, MemTag::Buffer) && m_textures.init(1024, MemTag::Texture) && m_meshes.init(1024, MemTag::Buffer);
            }

            bool ready() const { return m_ready; }
            const char* name() const override { return "null"; }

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
                const Buffer buffer = m_buffers.add({ count });
                if (buffer)
                {
                    m_bufferBytes += count * sizeof(Vertex);
                }
                return buffer;
            }

            void destroyBuffer(Buffer buffer) override
            {
                if (const NullBuffer* b = m_buffers.get(buffer))
                {
                    m_bufferBytes -= b->count * sizeof(Vertex);
                    m_buffers.remove(buffer);
                }
            }

            Pipeline createPipeline(const PipelineDesc& desc) override { return m_pipelines.add({ desc }); }
            void destroyPipeline(Pipeline pipeline) override { m_pipelines.remove(pipeline); }

            Texture createTexture(const TextureData& data) override
            {
                if (!validTexture(data))
                {
                    return {};
                }
                TextureInfo info;
                info.width = data.width;
                info.height = data.height;
                info.uMax = static_cast<float>(data.width) / static_cast<float>(data.fullWidth);
                info.vMax = static_cast<float>(data.height) / static_cast<float>(data.fullHeight);
                info.bytes = pixelBytes(data.format, data.fullWidth, data.fullHeight);
                const Texture texture = m_textures.add({ info, false, data.dynamic && data.format == PixelFormat::Rgba8 && !data.mips });
                if (texture)
                {
                    m_textureBytes += info.bytes;
                }
                return texture;
            }

            bool updateTexture(Texture texture, const u8* rgba) override
            {
                const NullTexture* t = m_textures.get(texture);
                return t && t->dynamic && rgba;
            }

            // Pictures to draw into, which hold nothing, so that what draws into them can be tried.
            Texture createTarget(u32 width, u32 height) override
            {
                if (width == 0 || height == 0 || width > 4096 || height > 4096)
                {
                    return {};
                }
                TextureInfo info;
                info.width = width;
                info.height = height;
                info.bytes = static_cast<size_t>(width) * height * 4;
                const Texture texture = m_textures.add({ info, true, false });
                if (texture)
                {
                    m_textureBytes += info.bytes;
                }
                return texture;
            }

            bool beginTarget(Texture texture, const Color&, bool) override
            {
                const NullTexture* t = m_textures.get(texture);
                if (!m_inFrame || m_screenWidth || t == nullptr || !t->target)
                {
                    return false;
                }
                m_screenWidth = m_width;
                m_screenHeight = m_height;
                m_width = t->info.width;
                m_height = t->info.height;
                return true;
            }

            // Nothing is drawn here: a picture to draw into reads back as clear, as it began.
            bool readTarget(Texture texture, u8* pixels, size_t size) override
            {
                const NullTexture* t = m_textures.get(texture);
                if (t == nullptr || !t->target || m_screenWidth || size < static_cast<size_t>(t->info.width) * t->info.height * 4)
                {
                    return false;
                }
                memset(pixels, 0, static_cast<size_t>(t->info.width) * t->info.height * 4);
                return true;
            }

            void endTarget() override
            {
                if (m_screenWidth)
                {
                    m_width = m_screenWidth;
                    m_height = m_screenHeight;
                    m_screenWidth = m_screenHeight = 0;
                }
            }

            void destroyTexture(Texture texture) override
            {
                if (const NullTexture* t = m_textures.get(texture))
                {
                    m_textureBytes -= t->info.bytes;
                    m_textures.remove(texture);
                }
            }

            TextureInfo textureInfo(Texture texture) override
            {
                const NullTexture* t = m_textures.get(texture);
                return t ? t->info : TextureInfo();
            }

            bool beginFrame(const Color&) override
            {
                NX_ASSERT(!m_inFrame);
                m_inFrame = true;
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
                m_streamed += count;
                return first;
            }

            void draw(const Draw& draw) override
            {
                NX_ASSERT(m_inFrame);
                const NullBuffer* buffer = m_buffers.get(draw.vertices);
                const u32 available = draw.vertices ? (buffer ? buffer->count : 0) : m_streamed;
                if ((draw.vertices && buffer == nullptr) || m_pipelines.get(draw.pipeline) == nullptr ||
                    (draw.texture && m_textures.get(draw.texture) == nullptr) || draw.first > available || draw.count > available - draw.first)
                {
                    m_current.rejected++;
                    return;
                }
                m_current.draws++;
                m_current.vertices += draw.count;
            }

            Mesh createMesh(const MeshVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount, bool dynamic) override
            {
                if (vertices == nullptr || indices == nullptr || vertexCount == 0 || vertexCount > 65536 || indexCount < 3)
                {
                    return {};
                }
                for (u32 i = 0; i < indexCount; i++)
                {
                    NX_ASSERT(indices[i] < vertexCount);
                }
                m_bufferBytes += vertexCount * sizeof(MeshVertex) + indexCount * sizeof(u16);
                return m_meshes.add({ vertexCount, indexCount, dynamic });
            }

            void updateMesh(Mesh mesh, const MeshVertex* vertices, u32 count) override
            {
                const NullMesh* m = m_meshes.get(mesh);
                NX_ASSERT(m == nullptr || (m->dynamic && vertices && count <= m->vertices));
                (void)m;
                (void)vertices;
                (void)count;
            }

            void destroyMesh(Mesh mesh) override
            {
                if (const NullMesh* m = m_meshes.get(mesh))
                {
                    m_bufferBytes -= m->vertices * sizeof(MeshVertex) + m->indices * sizeof(u16);
                    m_meshes.remove(mesh);
                }
            }

            void beginView(const View& view) override
            {
                NX_ASSERT(m_inFrame && !m_shadows && view.lightCount <= kLights);
                m_viewing = true;
            }

            void drawMesh(const MeshDraw& draw) override
            {
                NX_ASSERT(m_inFrame && (m_viewing || m_shadows));
                const NullMesh* m = m_meshes.get(draw.mesh);
                const u32 count = m && draw.count == 0 && draw.first <= m->indices ? m->indices - draw.first : draw.count;
                if (m == nullptr || draw.first > m->indices || count > m->indices - draw.first || draw.lightCount > kMeshLights || (draw.texture && m_textures.get(draw.texture) == nullptr))
                {
                    m_current.rejected++;
                    return;
                }
                m_current.draws++;
                m_current.triangles += count / 3;
            }

            // As on the simplest GPU, so that what is used instead is tested too.
            bool drawSky() override { return false; }
            bool drawField(const Field&) override { return false; }

            bool beginShadows(const Mat4&, u32 layer) override
            {
                NX_ASSERT(m_inFrame && !m_shadows);
                if (layer != 0)
                {
                    return false;
                }
                m_shadows = true;
                return true;
            }

            void endShadows() override
            {
                NX_ASSERT(m_shadows);
                m_shadows = false;
            }

            // Light brighter than white and particles on the GPU, only checked: begun and ended in turn, swarms that are there.
            bool floatPictures() const override { return true; }
            bool beginHdr() override
            {
                if (!m_inFrame || m_hdr || m_screenWidth)
                {
                    return false;
                }
                m_hdr = true;
                return true;
            }
            void endHdr(const Hdr&, const Scissor&) override
            {
                if (m_hdr)
                {
                    m_hdr = false;
                    m_current.draws++;
                }
            }
            Swarm createSwarm(u32 most) override
            {
                Swarm handle;
                for (u32 i = 0; i < 16; i++)
                {
                    if (m_swarmSides[i] == 0)
                    {
                        u32 side = 64;
                        while (side * side < most && side < 1024)
                        {
                            side *= 2;
                        }
                        m_swarmSides[i] = side;
                        handle.value = i + 1;
                        break;
                    }
                }
                return handle;
            }
            bool swarmThere(Swarm s) const { return s.value >= 1 && s.value <= 16 && m_swarmSides[s.value - 1]; }
            void destroySwarm(Swarm s) override
            {
                if (swarmThere(s))
                {
                    m_swarmSides[s.value - 1] = 0;
                }
            }
            u32 swarmSize(Swarm s) const override { return swarmThere(s) ? m_swarmSides[s.value - 1] * m_swarmSides[s.value - 1] : 0; }
            void stepSwarm(Swarm s, const SwarmLook&, const SwarmStart* fresh, u32 count, float seconds, float) override
            {
                if (!swarmThere(s) || !m_inFrame || m_shadows || seconds < 0 || (count && fresh == nullptr))
                {
                    m_current.rejected++;
                    return;
                }
                m_swarmFresh += count;
                m_current.draws += count ? 2 : 1;
            }
            void drawSwarm(Swarm s, const SwarmLook&) override
            {
                if (!swarmThere(s) || !m_viewing)
                {
                    m_current.rejected++;
                    return;
                }
                m_current.draws++;
                m_current.triangles += swarmSize(s) * 2;
            }
            // How many have been made new, all told.
            u32 swarmFresh() const { return m_swarmFresh; }

            void endFrame() override
            {
                endTarget();
                NX_ASSERT(m_inFrame && !m_hdr);
                m_inFrame = m_viewing = false;
                m_last = m_current;
            }

            bool capture(u8*, size_t) override { return false; }

            Stats stats() const override
            {
                Stats s = m_last;
                s.bufferBytes = m_bufferBytes;
                s.textureBytes = m_textureBytes;
                return s;
            }

        private:
            HandlePool<NullBuffer, BufferTag> m_buffers;
            HandlePool<NullPipeline, PipelineTag> m_pipelines;
            HandlePool<NullTexture, TextureTag> m_textures;
            HandlePool<NullMesh, MeshTag> m_meshes;
            Stats m_current;
            Stats m_last;
            size_t m_bufferBytes = 0;
            size_t m_textureBytes = 0;
            u32 m_streamed = 0;
            u32 m_width;
            u32 m_height;
            bool m_inFrame = false;
            u32 m_screenWidth = 0, m_screenHeight = 0;
            bool m_ready = false;
            bool m_viewing = false;
            bool m_shadows = false;
            bool m_hdr = false;
            u32 m_swarmSides[16] = {};
            u32 m_swarmFresh = 0;
        };
    }

    Device* createNullDevice(u32 width, u32 height)
    {
        NullDevice* device = create<NullDevice>(MemTag::General, width, height);
        if (device && !device->ready())
        {
            destroy(device);
            return nullptr;
        }
        return device;
    }
}
