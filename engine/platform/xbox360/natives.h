#pragma once

// What the engine made on the Xbox 360 that the system's own libraries want handed to them: its Direct3D device and
// its XAudio2. The GPU and the audio put them here as they start; and what is drawn last each frame, over everything,
// before it is shown (the avatars), is called from here; and what is drawn first, into pictures of its own (the films).
namespace nx::xbox360
{
    inline void* g_d3d = nullptr;       // IDirect3DDevice9*
    inline void* g_xaudio2 = nullptr;   // IXAudio2*
    inline void (*g_drawOver)() = nullptr;
    inline void (*g_drawBefore)() = nullptr;   // at the start of each frame, before anything else: films into their pictures (setDrawFilms)
}
