#pragma once

#include "base/types.h"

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
}
