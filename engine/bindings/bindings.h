#pragma once

#include "assets/assets.h"
#include "audio/audio.h"
#include "canvas/canvas.h"
#include "input/input.h"
#include "platform/platform.h"
#include "save/save.h"
#include "scene/world.h"
#include "script/binder.h"
#include "script/coroutines.h"

namespace nx
{
    class Screens;
    class ScriptDebugger;
    class Net;
    class Ui;

    // What scripts can reach. Found through the script engine, so nothing is global.
    struct Services
    {
        Platform* platform = nullptr;
        gpu::Device* device = nullptr;
        Assets* assets = nullptr;
        Canvas* canvas = nullptr;
        Input* input = nullptr;
        ScriptHost* host = nullptr;
        Audio* audio = nullptr;
        Save* save = nullptr;
        Coroutines* coroutines = nullptr;
        Screens* screens = nullptr;
        Net* net = nullptr;
        SolidMeshes* solids = nullptr;
        World* world = nullptr;         // of the screen whose script is running
        Ui* ui = nullptr;               // the same
        asITypeInfo* entityArray = nullptr;
        char folder[96] = {};  // of the screen whose script is running
        double time = 0;
        float fps = 0;
        bool keepAwake = false;        // the game's wish (System::keepAwake); a film playing keeps it awake too
        u32 draws = 0;
        u32 reloads = 0;
        bool development = false;      // reloading what changes, and writing to the media: --dev, a dev folder, or a script
        bool everyScreen = false;      // screens made for other machines too, as a tour that tests them all has them
        ScriptDebugger* debugger = nullptr;
        u32 random = 2463534242u;
    };

    // Volumes and bindings, to and from the save.
    // What the player chose that the engine keeps: volumes, bindings, rumble, the stick pointer, and with `window`, the
    // window as it was left on a computer: its size, place, maximised, full-screen and vsync.
    void loadSettings(Services& services, bool window = false);
    // What was given on the command line after "--", for the game: System::arguments.
    void setGameArguments(const std::vector<std::string>& arguments);
    // With `missing`, only those not in the save yet: as loadSettings does, so that the file has them all to change.
    void saveSettings(Services& services, bool window = false, bool missing = false);
    // The engine's settings back to how they start (the GPU, the window, the volume, bindings, rumble and the stick
    // pointer), as --reset asks; the game's own saves are left alone.
    void resetSettings(Services& services);

    // Registers everything. The services must outlive the script host.
    bool bindEngine(Binder& binder, Services& services);

    // Code that every script module is given.
    const char* behaviourPrelude();

    // "asset:ship.png" is in the running screen's asset folder, "shared:x" in its game's shared folder (beside its
    // screens), and "engine:x" among the engine's own files.
    bool resolveAsset(const Services& services, const char* name, char* out, size_t size);

    // The picture a script made the pointer, where the engine draws it itself: null if there is none, or the system shows
    // it. Its hot spot, the point it points with, in its own pixels.
    const Asset* drawnPointer(i32& hotX, i32& hotY);
    // Back to the shapes, and the picture let go: before the assets are.
    void forgetPointerPicture();
    // Lets go of the drawing effects a canvas was given: when a screen closes.
    void forgetDrawingEffects();
    // A script array<string> of these, for passing to a script; let go of it with releaseArray.
    void* makeStringArray(asIScriptEngine* engine, const char** items, u32 count);
    void releaseArray(void* array);
}
