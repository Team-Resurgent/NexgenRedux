#include "gpu/gpu.h"
#include "base/log.h"

#include <string.h>

// The GPUs this build can draw with, the best first, and the one asked for made: any that won't start is passed over
// for the next.
namespace nx::gpu
{
#if defined(NX_GPU_HAS_D3D11)
    Device* createD3D11Device(void* nativeWindow);
#endif
#if defined(NX_GPU_HAS_D3D12)
    Device* createD3D12Device(void* nativeWindow);
#endif
#if defined(NX_GPU_HAS_VULKAN)
    Device* createVulkanDevice(void* nativeWindow);
#endif
#if defined(NX_GPU_HAS_METAL)
    Device* createMetalDevice(void* nativeWindow);
#endif
#if defined(NX_GPU_HAS_GL)
    Device* createGlDevice(void* nativeWindow);
#endif
#if defined(NX_GPU_D3D9)
    Device* createD3D9Device(void* nativeWindow);
#endif
#if defined(NX_GPU_D3D8)
    Device* createD3D8Device(void* nativeWindow);
#endif

    namespace
    {
        struct Backend
        {
            const char* name;
            Device* (*make)(void* nativeWindow);
        };

        const Backend kBackends[] = {
#if defined(NX_GPU_HAS_D3D11)
            { "d3d11", createD3D11Device },
#endif
#if defined(NX_GPU_HAS_D3D12)
            { "d3d12", createD3D12Device },
#endif
#if defined(NX_GPU_HAS_VULKAN)
            { "vulkan", createVulkanDevice },
#endif
#if defined(NX_GPU_HAS_METAL)
            { "metal", createMetalDevice },
#endif
#if defined(NX_GPU_HAS_GL)
            { "opengl", createGlDevice },
#endif
#if defined(NX_GPU_D3D9)
            { "d3d9", createD3D9Device },
#endif
#if defined(NX_GPU_D3D8)
            { "d3d8", createD3D8Device },
#endif
            { nullptr, nullptr },
        };
        constexpr u32 kCount = static_cast<u32>(sizeof(kBackends) / sizeof(kBackends[0])) - 1;
        bool g_asked = false;
    }

    bool backendAsked() { return g_asked; }

    u32 backendCount() { return kCount; }

    const char* backendName(u32 index) { return index < kCount ? kBackends[index].name : nullptr; }

    Device* createDevice(void* nativeWindow, const char* backend)
    {
        // The one asked for first, then the rest in their order.
        const bool asked = backend && *backend;
        for (u32 i = 0; asked && i < kCount; i++)
        {
            if (strcmp(kBackends[i].name, backend) == 0)
            {
                g_asked = true;
                Device* device = kBackends[i].make(nativeWindow);
                g_asked = false;
                if (device)
                {
                    return device;
                }
                NX_WARN("gpu: %s wouldn't start; trying the others", backend);
            }
        }
        if (asked && !isBackend(backend))
        {
            NX_WARN("gpu: no %s here; trying the others", backend);
        }
        for (u32 i = 0; i < kCount; i++)
        {
            if (asked && strcmp(kBackends[i].name, backend) == 0)
            {
                continue;
            }
            if (Device* device = kBackends[i].make(nativeWindow))
            {
                return device;
            }
            NX_WARN("gpu: %s wouldn't start", kBackends[i].name);
        }
        return nullptr;
    }

    bool isBackend(const char* backend)
    {
        for (u32 i = 0; backend && i < kCount; i++)
        {
            if (strcmp(kBackends[i].name, backend) == 0)
            {
                return true;
            }
        }
        return false;
    }
}
