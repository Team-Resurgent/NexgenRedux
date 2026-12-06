#pragma once

// What the display a window is on shows, on Windows: whether it is in HDR, how bright it can be, and how bright the
// system draws white on it, for Direct3D 11 and 12 and Vulkan alike.
#if defined(_WIN32) && !defined(NX_UWP)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_6.h>
#include <string.h>

namespace nx::gpu
{
    struct WindowsDisplay
    {
        bool hdr = false;         // in HDR, as Windows' "Use HDR" has it
        float peak = 0;           // its brightest, in nits: 0 where it doesn't say
        float white = 0;          // what the system draws white as, in nits: 0 where it doesn't say
    };

    inline WindowsDisplay windowsDisplay(HWND window)
    {
        WindowsDisplay d;
        HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        IDXGIFactory1* factory = nullptr;
        if (monitor == nullptr || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        {
            return d;
        }
        IDXGIAdapter1* adapter = nullptr;
        bool found = false;
        for (UINT a = 0; !found && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++)
        {
            IDXGIOutput* output = nullptr;
            for (UINT o = 0; !found && adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++)
            {
                IDXGIOutput6* six = nullptr;
                DXGI_OUTPUT_DESC1 desc = {};
                if (SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&six))) && SUCCEEDED(six->GetDesc1(&desc)) && desc.Monitor == monitor)
                {
                    found = true;
                    d.hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    d.peak = desc.MaxLuminance;
                }
                if (six)
                {
                    six->Release();
                }
                output->Release();
            }
            adapter->Release();
        }
        factory->Release();
        // White as the system draws it, while in HDR: the display's path whose source is this monitor.
        MONITORINFOEXW info = {};
        info.cbSize = sizeof(info);
        UINT32 paths = 0, modes = 0;
        if (!d.hdr || !GetMonitorInfoW(monitor, &info) || GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS || paths == 0 || paths > 64 || modes > 128)
        {
            return d;
        }
        DISPLAYCONFIG_PATH_INFO pathInfo[64];
        DISPLAYCONFIG_MODE_INFO modeInfo[128];
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, pathInfo, &modes, modeInfo, nullptr) != ERROR_SUCCESS)
        {
            return d;
        }
        for (UINT32 i = 0; i < paths; i++)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = pathInfo[i].sourceInfo.adapterId;
            source.header.id = pathInfo[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, info.szDevice) != 0)
            {
                continue;
            }
            DISPLAYCONFIG_SDR_WHITE_LEVEL level = {};
            level.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            level.header.size = sizeof(level);
            level.header.adapterId = pathInfo[i].targetInfo.adapterId;
            level.header.id = pathInfo[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&level.header) == ERROR_SUCCESS)
            {
                d.white = static_cast<float>(level.SDRWhiteLevel) / 1000.0f * 80.0f;
            }
            break;
        }
        return d;
    }
}

#endif
