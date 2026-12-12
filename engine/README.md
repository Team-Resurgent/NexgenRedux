# Nexgen engine

The engine. Scripts are described in [docs/Guide.md](../docs/Guide.md) and [docs/ScriptReference.md](../docs/ScriptReference.md).

## Build

From this folder:

| Target | Commands |
|---|---|
| Windows | `cmake --preset windows`, `cmake --build --preset windows`, `ctest --preset windows` |
| Linux | `cmake --preset linux`, `cmake --build --preset linux`, `ctest --preset linux` |
| macOS | `cmake --preset macos`, `cmake --build --preset macos`, `ctest --preset macos`. Tested in CI only, without a screen |
| Original Xbox | `cmake --preset xboxog-release`, `cmake --build --preset xboxog-release`, then run `build/xboxog-release/XISO/showcase.iso` |
| Xbox 360 | `cmake --preset xbox360 -DRXDK360_CC=<RXDK-360 source tree>/build/llvm/bin/clang.exe`, `cmake --build --preset xbox360`, then run `build/xbox360/nexgen/default.xex` in Xenia |
| UWP: Xbox One, Series and Windows | `cmake --preset uwp`, `cmake --build --preset uwp`; the package is in `build/uwp/AppPackages` |
| Web | `cmake --preset web`, `cmake --build --preset web --target showcase`, then serve `build/web/showcase` (`python -m http.server -d build/web/showcase`) and open `nexgen.html` |
| Android (arm64) | `cmake --preset android`, `cmake --build --preset android --target showcase`, then `python tools/make_apk.py build/android/libnexgen.so ../NexgenRedux-Media/media build/android/nexgen.apk --install` |

Needs CMake 3.21 and, for the Xbox targets, Ninja on the path (it comes with Visual Studio).

- **Linux:** the X11 and OpenGL headers (`libx11-dev libgl-dev`).
- **Original Xbox:** RXDK 1.3.15 or later; `tools/stage-rxdk.ps1` installs it on a build machine. To ship compressed textures
  and sounds, build `cook` for Windows first and add `-DNX_COOK=<path to cook.exe>`. On a debug kernel or devkit the log goes
  to the debug output; in xemu add `-device lpc47m157 -serial stdio`.
- **A game's name and picture on the consoles:** `-DNX_TITLE_NAME="My Game"` names the title, in the original Xbox's
  `default.xbe` and, through a small SPA, in the Xbox 360's `default.xex`; `-DNX_TITLE_ICON=<square picture>` with `NX_COOK`
  set gives it the picture the dashboards show (the XBE's title and save images, the 360's game image). Left out, it is
  "Nexgen" with none.
- **UWP:** Visual Studio with the Universal Windows Platform tools. Windows installs only signed packages, so sign it, or unpack it
  with `makeappx unpack` and run `Add-AppxPackage -Register AppxManifest.xml` in Developer Mode. Its log is `nexgen.log` in the
  app's LocalState folder.
- **Xbox 360:** RXDK-360 from November 2026 or later, built from its source, and Visual Studio 2022 or later with its Xbox 360
  platform: the libraries are compiled with its clang, and the title is linked by its MSBuild toolset into `default.xex`, with
  the media beside it. Rebuild its `libcpp.a` (`tools/build_libcpp.py`) whenever its LLVM is: an old one leaves `std::stringstream`
  empty. The log is in Xenia's `xenia.log`, or a dev kit's debug output.
- **Android:** the Android SDK (build tools and a platform) with its NDK, `ANDROID_NDK_HOME` set to the NDK, Ninja, and Java.
  No Gradle: the package is Android's own NativeActivity running `libnexgen.so`, made by `tools/make_apk.py` with `aapt2`,
  `zipalign` and `apksigner` and signed with the debug key. It needs Android 10 or later and Vulkan 1.3, or 1.1 with
  `VK_EXT_extended_dynamic_state` and `VK_KHR_synchronization2` (most phones' drivers), where it draws with render passes;
  `NX_VULKAN_OLD=1` draws so on a desktop GPU too, to try it with Khronos' checks. It draws with Vulkan only. Its log is in `adb logcat -s nexgen`. To start it with options: `adb shell am start -n
  com.teamresurgent.nexgen/android.app.NativeActivity -e args "--screen space"`.

- **Web:** Emscripten 7.0.1 (the version the `web` preset and CI name), from [emsdk](https://github.com/emscripten-core/emsdk):
  `emsdk install 7.0.1`, `emsdk activate 7.0.1`, then its `emsdk_env` in the shell, and Ninja. It is a page: `nexgen.html`,
  `.js`, `.wasm`, and `.data`, the media. It must be served, as a browser won't run WebAssembly from a file. The command line comes
  from the address: `nexgen.html?--screen&space`. Its log is the browser's console. It needs WebGL 2. It runs on one thread, so
  no special headers are needed from the server. The canvas fills the window; in `platform/web/shell.html`,
  `data-aspect="16/9"` on it keeps that shape, as large as fits, with bars round it, and `data-size="1280x720"` keeps that
  size, smaller where the window is.

`.github/workflows/engine.yml` builds, tests and packages Windows, Linux, macOS, UWP, Android, the web and the original Xbox, and
publishes the packages from `main` in the `latest` release.

## Run

The showcase is in the [NexgenRedux-Media](../NexgenRedux-Media) submodule (`git submodule update --init`). `nexgen` opens its
main menu. Each folder in `media/showcase` is a screen: a `screen.json` and a `main.as`. Add a folder and
it appears in the menu.

| Option | |
|---|---|
| `--saves FOLDER` | Keep saves there, with `--demo` too. On the original Xbox, an empty folder `media/trial` is where they go |
| `--dev` | Reload scripts and images when their files change |
| `--screen ID` | Start with a screen open |
| `--demo SECONDS` | Show every screen, or the one given with `--screen`, for a while, playing it, then stop |
| `--bench --frames 400` | Don't wait for the display, and say how long frames took (Direct3D 11) |
| `--tour N` | Open every screen N times, unattended, and check that nothing leaks |
| `--hidden --frames 100 --capture out.bmp` | Save a picture without showing a window or making a sound |
| `--docs FILE` | Write the script reference |
| `--budget MB` | How much memory images and fonts may take |

For an OG Xbox self-test, configure with `-DNX_TOUR=ON`: that disc shows each screen for a moment, then opens them all rapidly
twice more to check that nothing leaks, and stops.

Saves are in `%LOCALAPPDATA%\Nexgen` (Windows), `~/.local/share/nexgen` (Linux), `~/Library/Application Support/Nexgen`
(macOS), the app's LocalState (UWP), the app's own storage (Android) and the title's own folder (Xbox).

## Record a video

On Windows, with ffmpeg. The app hands over each frame and its sound, so none is missed, and nothing is shown or heard meanwhile.

```powershell
python tools/record/record.py build/windows/showcase/Release/nexgen.exe demos.mp4 8
```

A game whose home screen is the game itself, with no tiles for the demos to go round, is recorded as it plays with `--play`:
from its home screen for so many seconds, or until it stops itself. Anything after `--` goes to the game (`System::arguments`).

```powershell
python tools/record/record.py <game>/nexgen.exe flight.mp4 40 --play -- flythrough
```

## Cook

`cook --platform xboxog|desktop <media folder> <new folder>` makes a copy of a media folder in which images are BC1 or BC3
textures, sounds are ADPCM and models of every kind are `.glb`, under the same names. Small images and long music stay as they are. Only what has changed is
done again. `cook house.fbx` makes one model, and `cook --help` has the rest.

`tools/cook-ui` is a window for it, made with Avalonia on .NET 10: `dotnet run --project tools/cook-ui`, with `NEXGEN_COOK` set to the
cook tool that was built. Both are a download of their own, for Windows, Linux and macOS on x64 and arm64.

## Layout

| Folder | What | May use |
|---|---|---|
| `base/` | Memory, handles, maths, logging, JSON, threads | nothing |
| `gpu/` | GPU interface; `d3d11` (Windows, UWP), `d3d8` (original Xbox), `gl` (Linux, macOS), `vulkan` (Windows, Linux, Android), `null` (tests) | base |
| `platform/` | Window, input devices, time, files; `win32`, `uwp`, `xboxog`, `linux`, `macos`, `android`, and what some share in `windows` and `posix` | base |
| `input/` | Actions, from any device, and their bindings | base |
| `audio/` | Decoding, mixing and output | base |
| `assets/` | Cache of images, fonts, sounds and models; meshes being made | gpu, audio |
| `canvas/` | 2D drawing | assets |
| `scene/` | Entities, behaviours, collision, physics, particles, prefabs and maps; in space, with land, walkers and shapes that melt | canvas, script |
| `ui/` | Widgets: layout, focus, themes, lists, dialogs, typing, pages from files | canvas, script, input |
| `save/` | What players keep | platform |
| `script/` | AngelScript host, coroutines, bindings and the reference writer | base |
| `bindings/`, `screens/` | What scripts can call; the screen stack and the engine's menu | all above |
| `app/` | The program that runs the showcase | all |
| `tools/` | `cook`, and `cook-ui`, a window for it; `record`; `make_media.py`, `make_models.py` and `make_pieces.py`, which make the showcase's sounds, music and models; `make_docs.py`, which makes the web site; `stage-rxdk.ps1` | all |
| `third_party/` | A submodule, [NexgenRedux-ThirdParty](https://github.com/Team-Resurgent/NexgenRedux-ThirdParty): AngelScript, SSFN, stb, cgltf, ufbx, miniaudio, dr_libs, pl_mpeg, Mbed TLS, Vulkan's headers, volk, glslang and SPIRV-Cross, and libogg, libvorbis and Brotli (only the cook tool), unmodified but for cgltf, which reads its numbers the same way on a big-endian machine | |
| `tests/` | The tests | all |

Platform `#if`s belong only in `platform/`, `gpu/`, `base/thread_*`, `audio/output_*` and `net/`.

The engine is self-contained: it needs a compiler and the platform's SDK, and nothing is downloaded. The
small libraries in `third_party` are unmodified copies. The `self_contained` test enforces this.
