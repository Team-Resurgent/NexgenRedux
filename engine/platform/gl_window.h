#pragma once

#include "base/types.h"

// The windows a platform makes for the GPU to draw into. They are the platform layer's, which the GPU includes, so that a
// platform needn't include the GPU's own headers.
namespace nx
{
    // What Platform::nativeWindow() points to where the GPU may be OpenGL. The platform makes the window and its 3.3
    // core context, which is current on the calling thread: at once, or (where start is given) when OpenGL starts.
    struct GlWindow
    {
        void* user = nullptr;
        bool (*start)(void* user) = nullptr;  // makes the context, where it isn't made with the window; may be missing
        void* (*load)(const char* function) = nullptr;
        void (*size)(void* user, u32& width, u32& height) = nullptr;  // in pixels; 0 when minimised
        void (*swap)(void* user) = nullptr;
        void (*wait)(void* user, bool on) = nullptr;  // for the screen's refresh before swapping, or not; may be missing
    };

    // What it points to on Linux: X11's window too, which Vulkan draws into instead. OpenGL's context is made only if
    // OpenGL starts, as a window that has one can't be Vulkan's.
    struct X11Window
    {
        GlWindow gl;                 // first, so that OpenGL reads it as a GlWindow
        void* display = nullptr;     // Display*
        unsigned long window = 0;    // Window
    };

    // What it points to on Android: the activity's window (an ANativeWindow), which Vulkan draws into. Android takes it
    // away when the app goes behind another and gives a new one back: generation counts them, so that the surface is
    // made again; window is null meanwhile.
    struct AndroidWindow
    {
        GlWindow gl;                 // first, as on the others; only size is given
        void* window = nullptr;
        u32 generation = 0;
    };

    // What it points to on macOS: the window's view too (an NSView), which Metal draws into through a layer of its own.
    // OpenGL's context is made only if OpenGL starts, so that the view's layer is Metal's otherwise.
    struct MacWindow
    {
        GlWindow gl;                 // first, so that OpenGL reads it as a GlWindow
        void* view = nullptr;
        bool hidden = false;         // not shown: its size is exact, not the screen's pixels
    };
}
