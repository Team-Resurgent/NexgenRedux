<h1 align="center">Nexgen Redux</h1>

<p align="center"><b>A cross-platform 2D and 3D engine for games and dashboards, scripted in AngelScript: original Xbox, Windows, Linux and macOS</b></p>

<p align="center">
  <a href="https://github.com/Team-Resurgent/NexgenRedux/actions/workflows/engine.yml"><img src="https://github.com/Team-Resurgent/NexgenRedux/actions/workflows/engine.yml/badge.svg" alt="Engine"></a>
  <a href="https://team-resurgent.github.io/NexgenRedux-Docs/"><img src="https://img.shields.io/badge/docs-online-brightgreen.svg" alt="Documentation"></a>
  <a href="https://discord.gg/VcdSfajQGK"><img src="https://img.shields.io/badge/chat-on%20discord-7289da.svg?logo=discord" alt="Discord"></a>
</p>

<p align="center">
  <a href="https://ko-fi.com/J3J7L5UMN"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="ko-fi"></a>
  <a href="https://www.patreon.com/teamresurgent"><img src="https://img.shields.io/badge/Patreon-F96854?style=for-the-badge&logo=patreon&logoColor=white" alt="Patreon"></a>
</p>

<p align="center">
  <a href="https://github.com/Team-Resurgent/NexgenRedux/releases/latest"><img src="https://img.shields.io/badge/download-latest-brightgreen.svg?style=for-the-badge&logo=github" alt="Download"></a>
</p>

<p align="center">
  <img src="docs/screenshots/main.png" alt="The showcase's main menu" width="80%">
</p>

The same scripts run everywhere, 3D and all: every one of the 58 demos runs at 53 to 60 frames a second on a real 64 MB original Xbox. The engine is self-contained: it needs
a compiler and the platform's SDK, downloads nothing, and uses no SDL or GLFW.

## Screenshots

<p align="center">
  <img src="docs/screenshots/explore.png" alt="Island" width="49%">
  <img src="docs/screenshots/dashboard.png" alt="Dashboard" width="49%">
</p>
<p align="center">
  <img src="docs/screenshots/endless.png" alt="Endless land" width="32%">
  <img src="docs/screenshots/melt.png" alt="Ray marching" width="32%">
  <img src="docs/screenshots/tumble.png" alt="Tumble" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/cases.png" alt="Cover flow" width="32%">
  <img src="docs/screenshots/skim.png" alt="Skimmer" width="32%">
  <img src="docs/screenshots/shaders.png" alt="Shaders" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/widgets.png" alt="Widgets" width="32%">
  <img src="docs/screenshots/form.png" alt="Form" width="32%">
  <img src="docs/screenshots/inventory.png" alt="Inventory" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/editor.png" alt="Scene editor" width="32%">
  <img src="docs/screenshots/lights.png" alt="Night lights" width="32%">
  <img src="docs/screenshots/blades.png" alt="Blades" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/spire.png" alt="Spire" width="32%">
  <img src="docs/screenshots/rebound.png" alt="Rebound" width="32%">
  <img src="docs/screenshots/split.png" alt="Split screen" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/music.png" alt="Music" width="32%">
  <img src="docs/screenshots/runes.png" alt="Rune shift" width="32%">
  <img src="docs/screenshots/rally.png" alt="Comet rally" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/shooter.png" alt="Shooter" width="32%">
  <img src="docs/screenshots/platformer.png" alt="Platformer" width="32%">
  <img src="docs/screenshots/physics.png" alt="Physics" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/cracktro.png" alt="Cracktro" width="32%">
  <img src="docs/screenshots/parallax.png" alt="Parallax" width="32%">
  <img src="docs/screenshots/coroutines.png" alt="Coroutines" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/shapes.png" alt="Shapes" width="32%">
  <img src="docs/screenshots/blend.png" alt="Blending" width="32%">
  <img src="docs/screenshots/gauges.png" alt="Gauges" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/sounds.png" alt="Sounds" width="32%">
  <img src="docs/screenshots/loading.png" alt="Background loading" width="32%">
  <img src="docs/screenshots/settings.png" alt="Settings" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/xbox-explore.png" alt="Island on the original Xbox" width="32%">
  <img src="docs/screenshots/xbox-cases.png" alt="Cover flow on the original Xbox" width="32%">
  <img src="docs/screenshots/xbox-skim.png" alt="Skimmer on the original Xbox" width="32%">
</p>
<p align="center">
  <img src="docs/screenshots/xbox360-solids.png" alt="Solids on the Xbox 360" width="32%">
  <img src="docs/screenshots/xbox360-explore.png" alt="Island on the Xbox 360" width="32%">
  <img src="docs/screenshots/xbox360-shaders.png" alt="Shaders on the Xbox 360" width="32%">
</p>
<p align="center"><sub>The last two rows are a real original Xbox, and the Xbox 360 in Xenia</sub></p>

## Features

- **Scripts** — AngelScript 2.39.0. Each screen is one folder with one script; a mistake in it shows its file and line, and
  never takes the app down. Coroutines, tweens, threads with channels, live reload while you edit, and a debugger for VS Code that shows the entities as they run and changes them.
- **2D drawing** — shapes, polygons, paths, Bezier curves, ellipses, meshes of pictures, masks, images, sprite sheets and
  batches of thousands, nine-slice, tiling, scalable text and fonts drawn in pixels (BMFont and image fonts), justified,
  clipping and blending, batched, on any shape of screen; pixels that scripts read and write, kept as PNGs, and screenshots.
- **Scenes** — entities with behaviours, prefabs, tile maps, particles, collision and 2D physics (circles, boxes, polygons,
  hills of chains, platforms solid from above, and hinges with motors, welds, ropes, springs, rails, sprung wheels, pulleys,
  gears, friction from above, following and dragging), described in plain text files.
- **3D** — glTF, FBX, OBJ, STL and PLY models, with animation (crossfades, blends by speed and which way, layers, root motion, heads that look, limbs that reach, a graph of states that changes by itself with marks for footsteps, made and saved in the Animation editor showcase, animations borrowed from another rig, and ragdolls), cutscenes on a timeline, lights (up to 128 in a view, each part of it lit by its own), shadows (from as many as eight lights at once), light probes for light that bounces, found again as it changes, reflection boxes, fog, sky, water and mist; hills and endless land that streams as you go; worlds of blocks to dig and build in; rigid
  bodies and characters that walk, and ways for them over and under floors; culling and levels of detail; ray-marched shapes; particles; split screen.
- **Shaders** — light brighter than white, shown brighter still on an HDR10 display (or a Mac's with extended range), bloom, blur, decals, ambient occlusion, screen-space reflections, depth of field with bokeh and auto exposure where the GPU can, colour grading with looks and .cube tables (on the original Xbox too), and effects of your own over the picture (with depth and the sun, for god rays) or on things: one file for every GPU that has shaders.
- **Interfaces** — widgets with layout, gamepad focus, themes, lists of any length, dialogs and a keyboard on the screen; from
  scripts or from files, in any of several languages.
- **Networking** — rooms to play in on the local network or over the internet, by way of a meeting place that any build runs with `--meeting`; entities shared in a room, kept alike in every player's game and followed smoothly; TCP, UDP, WebSockets, and HTTPS and WSS with certificates that are checked.
- **Console calls** — on the original Xbox: temperatures, fan, light, tray, drives, launching titles, and back to the dashboard.
- **Sound** — 32 voices with volume, pan, pitch and fades, or from a place in space with Doppler; playlists that crossfade; WAV and Ogg Vorbis; effects on each bus (filters, reverb, echo, distortion, chorus, flanger, compressor and equaliser); sound that scripts make, all at once or as it plays; spectrum and waveform for visualisers.
- **Video** — MPEG-1 films with their sound, decoded as they play, shown as an image like any other.
- **Assets** — loaded in the background, shared, kept warm and unloaded only when a budget needs the room.
- **Input** — keyboard, mouse and four gamepads as actions that players can rebind.
- **Window and system** — full-screen, size, title, vsync and the pointer on a computer, and a frame that follows Windows' dark
  mode, coloured, squared or with Mica on Windows 11; the clipboard (on consoles too), the system's own message boxes, opening links, the language and region, processors and battery.
- **Saving** — settings and scores, kept between runs; JSON, zip files read and made, zlib, gzip and deflate, numbers packed
  into bytes as file formats want, MD5, SHA-1, SHA-256 and CRC-32, base64, and random numbers from a seed that are the same on
  every machine.
- **Cook tool** — turns images into compressed textures, sounds into ADPCM, Ogg or WAV (MP3 and FLAC too) and every kind of model into one, under the same names, and `cook font` makes SSFN fonts from TrueType, OpenType, WOFF,
  SSFN and bitmap fonts (BDF, PSF, BMFont, Windows .fon): chosen characters, several merged, glyphs drawn by hand in its window's
  editor, as outlines or a bitmap; a
  command and a window, for Windows, Linux and macOS on x64 and arm64.

## Platforms

| Platform | State | Graphics | Sound |
|---|---|---|---|
| Windows 10 and 11 | Working | Direct3D 11 | miniaudio |
| Original Xbox | Working on a console, and in xemu (64 and 128 MB) | Direct3D 8 | DirectSound |
| Linux | Working (X11) | OpenGL 3.3 | miniaudio |
| macOS 11 and later | Builds and passes its tests in CI (Intel and Apple silicon); run on an M4 Pro | Metal, or OpenGL 3.3 | miniaudio |
| Xbox 360 | Working in Xenia, built with RXDK-360's clang; not yet tried on a console | Direct3D 9 | XAudio2 |
| UWP: Xbox One, Series and Windows | Working on Windows; not yet tried on a console | Direct3D 11 | miniaudio |
| Android 10 and later (arm64) | Runs on a phone (Galaxy S22 Ultra) | Vulkan 1.3, or 1.1 with render passes | miniaudio |
| Web (WebAssembly) | Runs in Chromium: every demo opens | WebGL 2 | Web Audio, through miniaudio |

## Download

The [latest release](https://github.com/Team-Resurgent/NexgenRedux/releases/latest) has a package for each platform, built from
`main`, with all the demo scripts in it:

| Package | What to do |
|---|---|
| `Nexgen-windows-x64`, `-windows-arm64` | Unzip and run `nexgen.exe` |
| `Nexgen-linux-x64` | Unpack and run `./nexgen` |
| `Nexgen-macos-arm64`, `-macos-x64` | Unzip and open the app. It isn't notarised: the first time, right-click it and choose Open |
| `Nexgen-uwp-x64` | Xbox One, Xbox Series or Windows, in Developer Mode: install the `.cer` and then the package, or upload the package in the Xbox Device Portal |
| `Nexgen-xbox-og` | Copy the folder to the console, or run the `.iso` in xemu or from an ODE |
| `Nexgen-android-arm64.apk` | An arm64 phone or tablet with Vulkan 1.1 or later: allow installing unknown apps and open it, or `adb install` it. Saves are in `Android/data/com.teamresurgent.nexgen/files`, reached from a computer over USB; a game of your own goes there as `media` |
| `Nexgen-web` | A browser with WebGL 2: serve the folder from a web server (`python3 -m http.server` in it will do) and open `nexgen.html`; a browser won't run it from the file itself |
| `Nexgen-vscode.vsix` | Debugs scripts in VS Code: `code --install-extension Nexgen-vscode.vsix` |

To change a demo, edit its `main.as` in `media/showcase` (inside the app on macOS, under `Contents/Resources`). Started with
`--dev`, the showcase reloads scripts and images as they are saved.

To step through a script, install the VS Code extension in [engine/tools/vscode](engine/tools/vscode): breakpoints, stepping,
the call stack and what each script holds, on a PC, or on a console from a computer. Started with `--debug`, the showcase
listens for it on port 4711.

## A screen

```cpp
class Hello : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 48);
    Sound@ pop = Assets::sound("shared:sound/pop.wav");
    Tween size(0, 1, 0.6f, EaseOvershoot);

    void update(float dt)
    {
        if (Input::pressed("accept")) pop.play();
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.circle(640, 360, 200 * size.value, Blue);
        c.text(font, "Hello", 640, 330, White, AlignCenter);
    }
}
```

Put that in `media/showcase/hello/main.as`, beside a `screen.json` with a title, and it appears in the menu. Everything that
scripts can call, a guide and every demo's script are in the
[documentation](https://team-resurgent.github.io/NexgenRedux-Docs/).

## Building

See [engine/README.md](engine/README.md). In short, from `engine/`:

```powershell
cmake --preset windows
cmake --build --preset windows
ctest --preset windows
```

```powershell
cmake --preset xboxog-release
cmake --build --preset xboxog-release
```

The Xbox build needs [RXDK](https://github.com/Team-Resurgent/RXDK-VSCode).

## What is where

| Folder | What it is |
|---|---|
| `engine/` | The engine |
| `docs/` | [The guide](docs/Guide.md) and [the script reference](docs/ScriptReference.md) |
| `NexgenRedux-Docs` | The [documentation site](https://team-resurgent.github.io/NexgenRedux-Docs/) (submodule) |
| `NexgenRedux-Media` | The demos: their scripts, pictures and sounds (submodule; needed to build) |
| `engine/third_party` | [The libraries the engine is built with](https://github.com/Team-Resurgent/NexgenRedux-ThirdParty) (submodule; needed to build) |

Clone with the submodules:

```bash
git clone --recurse-submodules https://github.com/Team-Resurgent/NexgenRedux.git
```

## Credits

Nexgen Redux is by Team Resurgent: EqUiNoX, HoRnEyDvL and RetroMura.

The engine includes unmodified copies of [AngelScript](https://www.angelcode.com/angelscript/),
[SSFN](https://gitlab.com/bztsrc/scalable-font2), [cgltf](https://github.com/jkuhlmann/cgltf), [ufbx](https://github.com/ufbx/ufbx), [stb](https://github.com/nothings/stb),
[miniaudio](https://miniaud.io), [dr_libs](https://github.com/mackron/dr_libs), [pl_mpeg](https://github.com/phoboslab/pl_mpeg),
[Mbed TLS](https://github.com/Mbed-TLS/mbedtls), [glslang](https://github.com/KhronosGroup/glslang), [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross),
[Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers), [volk](https://github.com/zeux/volk), and [libogg](https://github.com/xiph/ogg), [libvorbis](https://github.com/xiph/vorbis) and [Brotli](https://github.com/google/brotli)'s decoder for the cook tool, under their own licences in
`engine/third_party`, a submodule of its own ([NexgenRedux-ThirdParty](https://github.com/Team-Resurgent/NexgenRedux-ThirdParty)).

The Face screen's head is Female_Adult_07 from Microsoft's [Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox)
avatar library (MIT License, Copyright (c) 2020 Microsoft), with its ARKit face shapes by Fang Ma and Matias Volonte.
