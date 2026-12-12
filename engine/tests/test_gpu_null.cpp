#include "test.h"

#include "gpu/gpu.h"

using namespace nx;

NX_TEST(nullDeviceValidatesDraws)
{
    const size_t before = memStatsTotal().count;
    gpu::Device* device = gpu::createNullDevice(640, 480);
    NX_EXPECT(device != nullptr);
    const gpu::Vertex vertices[3] = {};
    const gpu::Buffer buffer = device->createVertexBuffer(vertices, 3);
    const gpu::Pipeline pipeline = device->createPipeline({});
    NX_EXPECT(buffer && pipeline);
    NX_EXPECT(!device->createVertexBuffer(nullptr, 3));

    gpu::Draw good;
    good.pipeline = pipeline;
    good.vertices = buffer;
    good.count = 3;
    gpu::Draw outOfRange = good;
    outOfRange.first = 1;
    gpu::Draw overflow = good;
    overflow.first = 0xFFFFFFFFu;
    overflow.count = 4;

    device->beginFrame({});
    device->draw(good);
    device->draw(outOfRange);
    device->draw(overflow);
    device->destroyBuffer(buffer);
    device->draw(good);  // stale handle
    device->endFrame();

    const gpu::Stats stats = device->stats();
    NX_EXPECT(stats.draws == 1 && stats.vertices == 3 && stats.rejected == 3 && stats.bufferBytes == 0);
    destroy(device);
    NX_EXPECT(memStatsTotal().count == before);
}

NX_TEST(streamGrowsInChunks)
{
    // Placement: never across two chunks, and full past the last.
    NX_EXPECT(gpu::streamPlace(0, 100) == 0);
    NX_EXPECT(gpu::streamPlace(100, gpu::kStreamVertices - 100) == 100);
    NX_EXPECT(gpu::streamPlace(gpu::kStreamVertices - 10, 11) == gpu::kStreamVertices);
    NX_EXPECT(gpu::streamPlace(gpu::kStreamVertices, 5) == gpu::kStreamVertices);
    NX_EXPECT(gpu::streamPlace(0, gpu::kStreamVertices + 1) == gpu::kStreamFull);
    NX_EXPECT(gpu::streamPlace((gpu::kStreamChunks - 1) * gpu::kStreamVertices + 1, gpu::kStreamVertices) == gpu::kStreamFull);
    NX_EXPECT(gpu::streamPlace(10, 16384, 16384) == gpu::kStreamVertices);  // smaller chunks, still numbered apart

    gpu::Device* device = gpu::createNullDevice(640, 480);
    const gpu::Pipeline pipeline = device->createPipeline({});
    static gpu::Vertex vertices[6000] = {};
    device->beginFrame({});
    u32 drawn = 0, chunks = 0, last = 0;
    bool straddled = false;
    for (u32 i = 0;; i++)
    {
        const u32 first = device->stream(vertices, 6000);
        if (first == gpu::kStreamFull)
        {
            break;
        }
        straddled |= first % gpu::kStreamVertices + 6000 > gpu::kStreamVertices;
        if (i == 0 || first / gpu::kStreamVertices != last / gpu::kStreamVertices)
        {
            chunks++;
        }
        last = first;
        gpu::Draw draw;
        draw.pipeline = pipeline;
        draw.first = first;
        draw.count = 6000;
        device->draw(draw);
        drawn += 6000;
    }
    // Ten of 6000 fit in each chunk.
    NX_EXPECT(!straddled && chunks == gpu::kStreamChunks && drawn == gpu::kStreamChunks * 10 * 6000);
    // A draw from before the frame streamed there, or across two chunks, is not drawn.
    gpu::Draw across;
    across.pipeline = pipeline;
    across.first = gpu::kStreamVertices - 10;
    across.count = 20;
    device->draw(across);
    device->endFrame();
    NX_EXPECT(device->stats().vertices == drawn && device->stats().rejected == 1);

    // The next frame starts again at chunk 0.
    device->beginFrame({});
    NX_EXPECT(device->stream(vertices, 3) == 0);
    gpu::Draw ahead;
    ahead.pipeline = pipeline;
    ahead.first = gpu::kStreamVertices;
    ahead.count = 0;
    device->draw(ahead);  // a chunk not streamed into this frame
    device->endFrame();
    NX_EXPECT(device->stats().rejected == 1);
    destroy(device);
}
