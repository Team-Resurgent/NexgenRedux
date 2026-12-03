#include "platform/posix/platform_posix.h"
#include "gpu/gl/gl_window.h"
#include "base/log.h"

#include <emscripten.h>
#include <emscripten/heap.h>
#include <emscripten/html5.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// The engine in a browser, built by Emscripten as WebAssembly: one canvas, drawn by WebGL 2 as OpenGL ES 3.0. The game's
// loop runs as it does elsewhere, handing the browser back its turn each frame (Asyncify), so nothing in it changes. The
// media is packed with it in /media; the saves are kept in the browser's IndexedDB, in /saves.

// Waits for the browser's next frame: it draws the canvas, and its events come in, meanwhile.
EM_ASYNC_JS(void, nxNextFrame, (), {
    await new Promise(function(done) { requestAnimationFrame(function() { done(); }); });
});

// The saves' folder, kept in IndexedDB: read in before anything starts.
EM_ASYNC_JS(void, nxMountSaves, (), {
    try { FS.mkdir('/saves'); } catch (e) {}
    FS.mount(IDBFS, {}, '/saves');
    await new Promise(function(done) { FS.syncfs(true, function() { done(); }); });
});

// One copy to IndexedDB at a time: saves changed while one is going are copied again once it is done.
EM_JS(void, nxStoreSaves, (), {
    if (!Module.nxStore) {
        Module.nxStore = function() {
            if (Module.nxStoring) { Module.nxStoreAgain = true; return; }
            Module.nxStoring = true;
            FS.syncfs(false, function(error) {
                Module.nxStoring = false;
                // A file gone before it was read, as a save's temporary file is once renamed: copied again, as it is now.
                Module.nxTries = error ? (Module.nxTries || 0) + 1 : 0;
                if (error && error.errno === 44 && Module.nxTries < 3) Module.nxStoreAgain = true;
                else if (error) console.warn('saves not kept', error);
                if (Module.nxStoreAgain) { Module.nxStoreAgain = false; Module.nxStore(); }
            });
        };
    }
    Module.nxStore();
});

EM_JS(void, nxSetCursor, (const char* shape), {
    Module['canvas'].style.cursor = UTF8ToString(shape);
});

EM_JS(void, nxKeepAwake, (int on), {
    if (!('wakeLock' in navigator)) return;
    if (on && !Module.nxLock) {
        navigator.wakeLock.request('screen').then(function(lock) { Module.nxLock = lock; }).catch(function() {});
    } else if (!on && Module.nxLock) {
        Module.nxLock.release();
        Module.nxLock = null;
    }
});

EM_JS(int, nxSay, (const char* text), {
    if (!('speechSynthesis' in window)) return 0;
    speechSynthesis.cancel();
    speechSynthesis.speak(new SpeechSynthesisUtterance(UTF8ToString(text)));
    return 1;
});

EM_JS(void, nxStopSaying, (), {
    if ('speechSynthesis' in window) speechSynthesis.cancel();
});

EM_JS(void, nxRumble, (int pad, double heavy, double light), {
    var p = navigator.getGamepads ? navigator.getGamepads()[pad] : null;
    if (p && p.vibrationActuator) {
        p.vibrationActuator.playEffect('dual-rumble', { duration: heavy > 0 || light > 0 ? 5000 : 0, strongMagnitude: heavy, weakMagnitude: light }).catch(function() {});
    }
});

EM_JS(int, nxLocale, (char* out, int size), {
    var l = navigator.language || "";
    stringToUTF8(l, out, size);
    return l.length;
});

EM_JS(int, nxTouchFirst, (), {
    return (navigator.maxTouchPoints > 0 && window.matchMedia && !window.matchMedia('(pointer: fine)').matches) ? 1 : 0;
});

EM_JS(void, nxTitle, (const char* text), {
    document.title = UTF8ToString(text);
});

// The browser's Back, as a phone's back gesture or the browser's own button: Escape, as Android's Back is, with the page
// kept where it is by a step of its own history put back each time.
EM_JS(void, nxCatchBack, (), {
    history.pushState({ nexgen: 1 }, "");
    addEventListener('popstate', function() {
        Module._nxBack();
        history.pushState({ nexgen: 1 }, "");
    });
});

// The browser's own dialog for files, or for a folder, waited for: what is chosen is copied into /tmp/picked. The number
// chosen; 0 if the player closed it.
EM_ASYNC_JS(int, nxPick, (const char* kinds, int folder), {
    var accept = UTF8ToString(kinds).split(';').filter(function(k) { return k.length; }).map(function(k) { return '.' + k; }).join(',');
    var input = document.createElement('input');
    input.type = 'file';
    if (accept) input.accept = accept;
    if (folder) input.webkitdirectory = true;
    var files = await new Promise(function(done) {
        input.addEventListener('change', function() { done(input.files); });
        input.addEventListener('cancel', function() { done(null); });
        input.click();
    });
    try { FS.mkdirTree('/tmp/picked'); } catch (e) {}
    FS.readdir('/tmp/picked').forEach(function(n) { if (n !== '.' && n !== '..') FS.unlink('/tmp/picked/' + n); });
    var count = 0;
    for (var i = 0; files && i < files.length; i++) {
        var data = new Uint8Array(await files[i].arrayBuffer());
        FS.writeFile('/tmp/picked/' + files[i].name.split('/').join('_'), data);
        count++;
    }
    return count;
});

// Saving a file: the browser downloads it, under the name chosen.
EM_JS(void, nxDownload, (const char* name, const void* data, int size), {
    var blob = new Blob([HEAPU8.slice(data, data + size)]);
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = UTF8ToString(name);
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(function() { URL.revokeObjectURL(a.href); }, 10000);
});

// A notice from the system, once the player has let the page send them.
EM_ASYNC_JS(int, nxNotify, (const char* title, const char* text), {
    if (!('Notification' in window)) return 0;
    var allowed = Notification.permission;
    if (allowed === 'default') allowed = await Notification.requestPermission();
    if (allowed !== 'granted') return 0;
    new Notification(UTF8ToString(title), { body: UTF8ToString(text) });
    return 1;
});

// The system's clipboard, where the browser lets the page read it.
EM_ASYNC_JS(char*, nxReadClipboard, (), {
    try {
        var text = await navigator.clipboard.readText();
        return stringToNewUTF8(text);
    } catch (e) {
        return 0;
    }
});

EM_JS(int, nxWriteClipboard, (const char* text), {
    if (!navigator.clipboard) return 0;
    navigator.clipboard.writeText(UTF8ToString(text)).catch(function() {});
    return 1;
});

// Files dropped on the page: copied into /tmp/dropped, each told of.
EM_JS(void, nxCatchDrops, (), {
    var canvas = Module['canvas'];
    canvas.addEventListener('dragover', function(e) { e.preventDefault(); });
    canvas.addEventListener('drop', function(e) {
        e.preventDefault();
        try { FS.mkdirTree('/tmp/dropped'); } catch (x) {}
        Array.prototype.forEach.call(e.dataTransfer.files, function(file) {
            file.arrayBuffer().then(function(buffer) {
                var path = '/tmp/dropped/' + file.name.split('/').join('_');
                FS.writeFile(path, new Uint8Array(buffer));
                var at = stringToNewUTF8(path);
                Module._nxDropped(at);
                _free(at);
            });
        });
    });
});

// Whether the page gives the canvas a shape of its own (data-aspect or data-size), which full-screen keeps.
EM_JS(int, nxShaped, (), {
    var d = Module['canvas'].dataset;
    return d.aspect || d.size ? 1 : 0;
});

EM_JS(int, nxProcessors, (), {
    return navigator.hardwareConcurrency || 1;
});

EM_JS(void, nxVibrate, (), {
    if (navigator.vibrate) navigator.vibrate(12);
});

// Typing on a phone: an input of its own, kept out of sight, which brings up the system's keyboard while it has focus.
EM_JS(void, nxSoftKeyboard, (int on), {
    var input = Module.nxInput;
    if (!input) {
        input = Module.nxInput = document.createElement('input');
        input.setAttribute('autocapitalize', 'off');
        input.setAttribute('autocomplete', 'off');
        input.style.cssText = 'position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0;border:0;padding:0';
        document.body.appendChild(input);
        input.addEventListener('input', function() {
            var text = input.value;
            input.value = "";
            for (var i = 0; i < text.length; ) {
                var code = text.codePointAt(i);
                Module._nxTyped(code);
                i += code > 0xFFFF ? 2 : 1;
            }
        });
        input.addEventListener('keydown', function(e) {
            if (e.key === 'Backspace') Module._nxTyped(8);
            if (e.key === 'Enter') Module._nxTyped(13);
        });
    }
    if (on) input.focus(); else input.blur();
});

namespace nx
{
    namespace
    {
        InputState* g_input = nullptr;
        bool g_back = false;   // Back pressed in the browser, for the next frame
        std::vector<std::string> g_dropped;   // files dropped on the page, to be kept as the player's own

        Key keyOf(const char* code)
        {
            if (strncmp(code, "Key", 3) == 0 && code[3] >= 'A' && code[3] <= 'Z' && code[4] == 0)
            {
                return static_cast<Key>(static_cast<u32>(Key::A) + static_cast<u32>(code[3] - 'A'));
            }
            if (strncmp(code, "Digit", 5) == 0 && code[5] >= '0' && code[5] <= '9' && code[6] == 0)
            {
                return static_cast<Key>(static_cast<u32>(Key::Num0) + static_cast<u32>(code[5] - '0'));
            }
            static const struct { const char* code; Key key; } named[] = {
                { "ArrowUp", Key::Up }, { "ArrowDown", Key::Down }, { "ArrowLeft", Key::Left }, { "ArrowRight", Key::Right },
                { "Space", Key::Space }, { "Enter", Key::Enter }, { "NumpadEnter", Key::Enter }, { "Escape", Key::Escape }, { "Tab", Key::Tab },
                { "Backspace", Key::Backspace }, { "ShiftLeft", Key::Shift }, { "ShiftRight", Key::Shift }, { "ControlLeft", Key::Control },
                { "ControlRight", Key::Control },
            };
            for (const auto& n : named)
            {
                if (strcmp(code, n.code) == 0)
                {
                    return n.key;
                }
            }
            return Key::None;
        }

        // The one character a key types, if it types one: its UTF-8 read back as a code point.
        u32 typedBy(const char* key)
        {
            const u8* s = reinterpret_cast<const u8*>(key);
            u32 code = 0, more = 0;
            if (s[0] < 0x80) { code = s[0]; more = 0; }
            else if ((s[0] & 0xE0) == 0xC0) { code = s[0] & 0x1F; more = 1; }
            else if ((s[0] & 0xF0) == 0xE0) { code = s[0] & 0x0F; more = 2; }
            else if ((s[0] & 0xF8) == 0xF0) { code = s[0] & 0x07; more = 3; }
            else return 0;
            for (u32 i = 1; i <= more; i++)
            {
                if ((s[i] & 0xC0) != 0x80)
                {
                    return 0;
                }
                code = (code << 6) | (s[i] & 0x3F);
            }
            return s[0] && s[more + 1] == 0 && code >= 32 ? code : 0;
        }

        class PlatformWeb final : public PlatformPosix
        {
        public:
            bool init()
            {
                nxMountSaves();
                g_input = &m_input;
                return setFolders("/media", "/saves");
            }

            bool openWindow(const WindowDesc& desc) override
            {
                EmscriptenWebGLContextAttributes attributes;
                emscripten_webgl_init_context_attributes(&attributes);
                attributes.majorVersion = 2;
                attributes.minorVersion = 0;
                attributes.alpha = false;
                attributes.depth = true;
                attributes.stencil = true;
                attributes.antialias = false;
                attributes.premultipliedAlpha = false;
                attributes.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
                m_context = emscripten_webgl_create_context(kCanvas, &attributes);
                if (m_context <= 0 || emscripten_webgl_make_context_current(m_context) != EMSCRIPTEN_RESULT_SUCCESS)
                {
                    NX_ERROR("the browser has no WebGL 2");
                    return false;
                }
                // Colour drawn brighter than white, and the compressed textures a desktop's GPU reads.
                for (const char* extension : { "EXT_color_buffer_float", "EXT_color_buffer_half_float", "EXT_float_blend", "OES_texture_float_linear",
                         "WEBGL_compressed_texture_s3tc", "EXT_texture_filter_anisotropic" })
                {
                    emscripten_webgl_enable_extension(m_context, extension);
                }
                setTitle(desc.title);
                fitCanvas();
                listen();
                m_native.user = this;
                m_native.load = [](const char* function) -> void*
                {
                    // What OpenGL ES hasn't, which the engine can do without: lines for triangles, and one buffer drawn to.
                    if (strcmp(function, "glPolygonMode") == 0)
                    {
                        return reinterpret_cast<void*>(+[](unsigned, unsigned) {});
                    }
                    if (strcmp(function, "glDrawBuffer") == 0)
                    {
                        return reinterpret_cast<void*>(+[](unsigned) {});
                    }
                    return emscripten_webgl_get_proc_address(function);
                };
                m_native.size = [](void* self, u32& width, u32& height)
                {
                    width = static_cast<PlatformWeb*>(self)->m_width;
                    height = static_cast<PlatformWeb*>(self)->m_height;
                };
                // The browser shows what was drawn once the frame is handed back.
                m_native.swap = [](void*) {};
                return true;
            }

            void* nativeWindow() override { return m_context > 0 ? &m_native : nullptr; }

            bool pumpEvents() override
            {
                // What was let go in the frame it was pressed in has now been seen held, once.
                for (size_t k = 0; k < static_cast<size_t>(Key::Count); k++)
                {
                    m_input.keys[k] = m_input.keys[k] && !m_keyLetGo[k];
                }
                for (u32 b = 0; b < InputState::kMouseButtons; b++)
                {
                    m_input.mouseButtons[b] = m_input.mouseButtons[b] && !m_buttonLetGo[b];
                }
                for (u32 i = 0; i < m_liftedCount; i++)
                {
                    m_input.touch(m_lifted[i], 0, 0, false);
                }
                if (g_back)
                {
                    // Held for the one frame, as a key tapped quicker than a frame is.
                    g_back = false;
                    m_input.keys[static_cast<size_t>(Key::Escape)] = true;
                    m_keyLetGo[static_cast<size_t>(Key::Escape)] = true;
                    memset(m_keyFresh, 0, sizeof(m_keyFresh));
                    m_keyFresh[static_cast<size_t>(Key::Escape)] = true;
                }
                else
                {
                    memset(m_keyFresh, 0, sizeof(m_keyFresh));
                }
                if (!m_keyFresh[static_cast<size_t>(Key::Escape)])
                {
                    memset(m_keyLetGo, 0, sizeof(m_keyLetGo));
                }
                memset(m_buttonFresh, 0, sizeof(m_buttonFresh));
                memset(m_buttonLetGo, 0, sizeof(m_buttonLetGo));
                m_freshCount = m_liftedCount = 0;
                nxNextFrame();
                for (const std::string& path : g_dropped)
                {
                    keepOwn(path.c_str());
                    remove(path.c_str());
                }
                g_dropped.clear();
                fitCanvas();
                readPads();
                return true;
            }

            const InputState& input() const override { return m_input; }
            const char* name() const override { return "Web"; }

            bool writeSave(const char* name, const void* data, size_t size) override
            {
                const bool ok = PlatformPosix::writeSave(name, data, size);
                nxStoreSaves();
                return ok;
            }

            void removeSave(const char* name) override
            {
                PlatformPosix::removeSave(name);
                nxStoreSaves();
            }

            bool setFullscreen(bool on) override
            {
                if (on)
                {
                    EmscriptenFullscreenStrategy strategy = {};
                    // Filling the screen, or the page's shape as large as it fits, with bars round it.
                    strategy.scaleMode = nxShaped() ? EMSCRIPTEN_FULLSCREEN_SCALE_ASPECT : EMSCRIPTEN_FULLSCREEN_SCALE_STRETCH;
                    strategy.canvasResolutionScaleMode = EMSCRIPTEN_FULLSCREEN_CANVAS_SCALE_HIDEF;
                    strategy.filteringMode = EMSCRIPTEN_FULLSCREEN_FILTERING_DEFAULT;
                    // Browsers let a page go full-screen only from what the player did: from the next press, if not now.
                    const EMSCRIPTEN_RESULT r = emscripten_request_fullscreen_strategy(kCanvas, 1, &strategy);
                    return r == EMSCRIPTEN_RESULT_SUCCESS || r == EMSCRIPTEN_RESULT_DEFERRED;
                }
                return emscripten_exit_fullscreen() == EMSCRIPTEN_RESULT_SUCCESS;
            }

            bool fullscreen() const override
            {
                EmscriptenFullscreenChangeEvent state = {};
                return emscripten_get_fullscreen_status(&state) == EMSCRIPTEN_RESULT_SUCCESS && state.isFullscreen;
            }

            void setTitle(const char* title) override { nxTitle(title ? title : ""); }

            void setPointer(PointerShape shape) override
            {
                static const char* const css[] = { "default", "pointer", "text", "crosshair", "wait", "move", "ew-resize", "ns-resize", "not-allowed" };
                m_shape = static_cast<u32>(shape) < static_cast<u32>(PointerShape::Count) ? css[static_cast<u32>(shape)] : "default";
                nxSetCursor(m_hidden ? "none" : m_shape);
            }

            void hidePointer(bool hide) override
            {
                m_hidden = hide;
                nxSetCursor(hide ? "none" : m_shape);
            }

            void lockMouse(bool on) override
            {
                if (on)
                {
                    emscripten_request_pointerlock(kCanvas, 1);
                }
                else
                {
                    emscripten_exit_pointerlock();
                }
            }

            bool focused() const override { return m_focused; }
            bool visible() const override { return m_visible; }
            float dpiScale() override { return static_cast<float>(emscripten_get_device_pixel_ratio()); }
            float refreshRate() override { return 0; }

            bool displaySize(u32 index, u32& width, u32& height) override
            {
                if (index > 0)
                {
                    return false;
                }
                int w = 0, h = 0;
                emscripten_get_screen_size(&w, &h);
                const double ratio = emscripten_get_device_pixel_ratio();
                width = static_cast<u32>(w * ratio);
                height = static_cast<u32>(h * ratio);
                return w > 0 && h > 0;
            }

            std::string chooseFile(const char*, const char* kinds, bool save, const char* suggested) override
            {
                if (save)
                {
                    // Downloaded when written, under the name it was to have.
                    m_chosen = suggested && *suggested ? suggested : "file";
                    return m_chosen;
                }
                const std::vector<std::string> names = picked(kinds, false);
                return names.empty() ? std::string() : names[0];
            }

            std::vector<std::string> chooseFolder(const char*) override { return picked("", true); }

            bool writeChosen(const void* data, size_t size) override
            {
                if (m_chosen.empty())
                {
                    return false;
                }
                nxDownload(m_chosen.c_str(), data, static_cast<int>(size));
                return true;
            }

            bool notify(const char* title, const char* text) override { return nxNotify(title ? title : "", text ? text : "") != 0; }

            bool clipboard(std::string& text) override
            {
                char* read = nxReadClipboard();
                if (read == nullptr)
                {
                    return false;
                }
                text = read;
                free(read);
                return true;
            }

            bool setClipboard(const char* text) override { return nxWriteClipboard(text ? text : "") != 0; }

            void keepAwake(bool on) override { nxKeepAwake(on ? 1 : 0); }
            bool say(const char* text) override { return nxSay(text ? text : "") != 0; }
            void stopSaying() override { nxStopSaying(); }
            void rumble(u32 pad, float heavy, float light) override { nxRumble(static_cast<int>(pad), heavy, light); }
            void showKeyboard(bool on) override { nxSoftKeyboard(on && m_touchFirst ? 1 : 0); }
            void click() override { nxVibrate(); }
            bool handheld() const override { return m_touchFirst; }
            bool drawsPointer() const override { return false; }
            u32 processors() override { return static_cast<u32>(nxProcessors()); }

            std::string locale() override
            {
                char text[64] = {};
                nxLocale(text, sizeof(text));
                return text;
            }

            // What the page may use: WebAssembly's memory as it can grow.
            u64 totalMemory() override { return 2048ull * 1024 * 1024; }
            u64 freeMemory() override { return totalMemory() - static_cast<u64>(emscripten_get_heap_size()); }

        private:
            static constexpr const char* kCanvas = "#canvas";

            // What the player picked in the browser's dialog, kept as their own: "own:name" each.
            std::vector<std::string> picked(const char* kinds, bool folder)
            {
                if (nxPick(kinds ? kinds : "", folder ? 1 : 0) <= 0)
                {
                    return {};
                }
                return keepFolder("/tmp/picked");
            }

            std::string m_chosen;   // where a file is saved: its name, downloaded

            // The canvas's pixels as the page lays it out, on the screen's own pixels.
            void fitCanvas()
            {
                double cssWidth = 0, cssHeight = 0;
                emscripten_get_element_css_size(kCanvas, &cssWidth, &cssHeight);
                const double ratio = emscripten_get_device_pixel_ratio();
                const u32 width = static_cast<u32>(cssWidth * ratio + 0.5), height = static_cast<u32>(cssHeight * ratio + 0.5);
                if (width && height && (width != m_width || height != m_height))
                {
                    m_width = width;
                    m_height = height;
                    emscripten_set_canvas_element_size(kCanvas, static_cast<int>(width), static_cast<int>(height));
                }
                m_ratio = static_cast<float>(ratio);
            }

            void listen()
            {
                m_touchFirst = nxTouchFirst() != 0;
                nxCatchBack();
                nxCatchDrops();
                emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, key);
                emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, key);
                emscripten_set_mousedown_callback(kCanvas, this, 1, mouse);
                emscripten_set_mouseup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, mouse);
                emscripten_set_mousemove_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, mouse);
                emscripten_set_wheel_callback(kCanvas, this, 1, wheel);
                emscripten_set_touchstart_callback(kCanvas, this, 1, touch);
                emscripten_set_touchmove_callback(kCanvas, this, 1, touch);
                emscripten_set_touchend_callback(kCanvas, this, 1, touch);
                emscripten_set_touchcancel_callback(kCanvas, this, 1, touch);
                emscripten_set_focus_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, focus);
                emscripten_set_blur_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, 1, focus);
                emscripten_set_visibilitychange_callback(this, 1, seen);
                emscripten_set_gamepadconnected_callback(this, 1, padChanged);
                emscripten_set_gamepaddisconnected_callback(this, 1, padChanged);
            }

            static bool key(int type, const EmscriptenKeyboardEvent* e, void* user)
            {
                PlatformWeb& p = *static_cast<PlatformWeb*>(user);
                const bool down = type == EMSCRIPTEN_EVENT_KEYDOWN;
                const Key k = keyOf(e->code);
                if (k != Key::None)
                {
                    const size_t i = static_cast<size_t>(k);
                    if (down)
                    {
                        p.m_keyFresh[i] = !p.m_input.keys[i] || p.m_keyFresh[i];
                        p.m_keyLetGo[i] = false;
                        p.m_input.keys[i] = true;
                    }
                    else if (p.m_keyFresh[i])
                    {
                        p.m_keyLetGo[i] = true;   // held for the one frame
                    }
                    else
                    {
                        p.m_input.keys[i] = false;
                    }
                }
                if (down)
                {
                    if (k == Key::Backspace)
                    {
                        p.m_input.type(8);
                    }
                    else if (k == Key::Enter)
                    {
                        p.m_input.type(13);
                    }
                    else if (!e->ctrlKey && !e->metaKey)
                    {
                        if (const u32 code = typedBy(e->key))
                        {
                            p.m_input.type(code);
                        }
                    }
                }
                // The browser's own use of a key is left alone where the game has none for it, and always with Ctrl or
                // the command key (copying, the browser's own shortcuts); F keys too.
                return !e->ctrlKey && !e->metaKey && !(e->code[0] == 'F' && e->code[1] >= '1' && e->code[1] <= '9');
            }

            static bool mouse(int type, const EmscriptenMouseEvent* e, void* user)
            {
                PlatformWeb& p = *static_cast<PlatformWeb*>(user);
                p.m_input.hasMouse = true;
                if (type == EMSCRIPTEN_EVENT_MOUSEMOVE)
                {
                    p.m_input.mouseX = static_cast<float>(e->targetX) * p.m_ratio;
                    p.m_input.mouseY = static_cast<float>(e->targetY) * p.m_ratio;
                    p.m_input.turnX += static_cast<float>(e->movementX) * p.m_ratio;
                    p.m_input.turnY += static_cast<float>(e->movementY) * p.m_ratio;
                    return false;
                }
                // The browser numbers them left, middle, right, back, forward.
                static const u32 order[] = { 0, 2, 1, 3, 4 };
                if (e->button >= 0 && e->button < 5)
                {
                    const u32 b = order[e->button];
                    if (type == EMSCRIPTEN_EVENT_MOUSEDOWN)
                    {
                        p.m_buttonFresh[b] = true;
                        p.m_buttonLetGo[b] = false;
                        p.m_input.mouseButtons[b] = true;
                    }
                    else if (p.m_buttonFresh[b])
                    {
                        p.m_buttonLetGo[b] = true;
                    }
                    else
                    {
                        p.m_input.mouseButtons[b] = false;
                    }
                }
                p.m_input.mouseX = static_cast<float>(e->targetX) * p.m_ratio;
                p.m_input.mouseY = static_cast<float>(e->targetY) * p.m_ratio;
                return type == EMSCRIPTEN_EVENT_MOUSEDOWN;
            }

            static bool wheel(int, const EmscriptenWheelEvent* e, void* user)
            {
                PlatformWeb& p = *static_cast<PlatformWeb*>(user);
                // In notches, as a wheel turns: lines are about three to one, pixels about a hundred.
                const double scale = e->deltaMode == DOM_DELTA_LINE ? 1.0 / 3 : e->deltaMode == DOM_DELTA_PAGE ? 1 : 1.0 / 100;
                p.m_input.wheel -= static_cast<float>(e->deltaY * scale);
                p.m_input.wheelX += static_cast<float>(e->deltaX * scale);
                return true;
            }

            static bool touch(int type, const EmscriptenTouchEvent* e, void* user)
            {
                PlatformWeb& p = *static_cast<PlatformWeb*>(user);
                const bool down = type == EMSCRIPTEN_EVENT_TOUCHSTART || type == EMSCRIPTEN_EVENT_TOUCHMOVE;
                for (int i = 0; i < e->numTouches; i++)
                {
                    const EmscriptenTouchPoint& t = e->touches[i];
                    if (!t.isChanged)
                    {
                        continue;
                    }
                    const u32 id = static_cast<u32>(t.identifier);
                    bool fresh = false;
                    for (u32 f = 0; f < p.m_freshCount; f++)
                    {
                        fresh = fresh || p.m_fresh[f] == id;
                    }
                    if (type == EMSCRIPTEN_EVENT_TOUCHSTART && p.m_freshCount < InputState::kTouches)
                    {
                        p.m_fresh[p.m_freshCount++] = id;
                    }
                    if (!down && fresh)
                    {
                        // A tap quicker than a frame: kept down until the frame has seen it.
                        if (p.m_liftedCount < InputState::kTouches)
                        {
                            p.m_lifted[p.m_liftedCount++] = id;
                        }
                        continue;
                    }
                    p.m_input.touch(id, static_cast<float>(t.targetX) * p.m_ratio, static_cast<float>(t.targetY) * p.m_ratio, down);
                }
                return true;
            }

            static bool focus(int type, const EmscriptenFocusEvent*, void* user)
            {
                PlatformWeb& p = *static_cast<PlatformWeb*>(user);
                p.m_focused = type == EMSCRIPTEN_EVENT_FOCUS;
                if (!p.m_focused)
                {
                    // Key-ups go elsewhere from here on, so nothing may stay held.
                    memset(p.m_input.keys, 0, sizeof(p.m_input.keys));
                    memset(p.m_input.mouseButtons, 0, sizeof(p.m_input.mouseButtons));
                }
                return false;
            }

            static bool seen(int, const EmscriptenVisibilityChangeEvent* e, void* user)
            {
                static_cast<PlatformWeb*>(user)->m_visible = !e->hidden;
                return false;
            }

            static bool padChanged(int, const EmscriptenGamepadEvent*, void*) { return false; }

            // Pads with the standard mapping, as the browser has them: Xbox's layout.
            void readPads()
            {
                if (emscripten_sample_gamepad_data() != EMSCRIPTEN_RESULT_SUCCESS)
                {
                    return;
                }
                const int count = emscripten_get_num_gamepads();
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    Gamepad& pad = m_input.pads[i];
                    EmscriptenGamepadEvent g = {};
                    if (static_cast<int>(i) >= count || emscripten_get_gamepad_status(static_cast<int>(i), &g) != EMSCRIPTEN_RESULT_SUCCESS || !g.connected)
                    {
                        pad = Gamepad();
                        continue;
                    }
                    pad.connected = true;
                    if (strcmp(m_input.padNames[i], g.id) != 0)
                    {
                        m_input.namePad(i, g.id);
                    }
                    static const Button buttons[] = { Button::A, Button::B, Button::X, Button::Y, Button::LeftShoulder, Button::RightShoulder, Button::Count, Button::Count,
                        Button::Back, Button::Start, Button::LeftStick, Button::RightStick, Button::Up, Button::Down, Button::Left, Button::Right };
                    pad.buttons = 0;
                    for (int b = 0; b < g.numButtons && b < 16; b++)
                    {
                        if (buttons[b] != Button::Count && g.digitalButton[b])
                        {
                            pad.buttons |= 1u << static_cast<u32>(buttons[b]);
                        }
                    }
                    pad.leftTrigger = g.numButtons > 6 ? static_cast<float>(g.analogButton[6]) : 0;
                    pad.rightTrigger = g.numButtons > 7 ? static_cast<float>(g.analogButton[7]) : 0;
                    pad.leftX = g.numAxes > 0 ? removeDeadZone(static_cast<float>(g.axis[0])) : 0;
                    pad.leftY = g.numAxes > 1 ? -removeDeadZone(static_cast<float>(g.axis[1])) : 0;
                    pad.rightX = g.numAxes > 2 ? removeDeadZone(static_cast<float>(g.axis[2])) : 0;
                    pad.rightY = g.numAxes > 3 ? -removeDeadZone(static_cast<float>(g.axis[3])) : 0;
                }
            }

            EMSCRIPTEN_WEBGL_CONTEXT_HANDLE m_context = 0;
            GlWindow m_native;
            InputState m_input;
            u32 m_width = 0, m_height = 0;
            float m_ratio = 1;
            const char* m_shape = "default";
            bool m_hidden = false;
            bool m_focused = true;
            bool m_visible = true;
            bool m_touchFirst = false;
            // Pressed since the last frame began, and let go before it was seen: held for one frame, then let go.
            bool m_keyFresh[static_cast<size_t>(Key::Count)] = {}, m_keyLetGo[static_cast<size_t>(Key::Count)] = {};
            bool m_buttonFresh[InputState::kMouseButtons] = {}, m_buttonLetGo[InputState::kMouseButtons] = {};
            u32 m_fresh[InputState::kTouches] = {}, m_freshCount = 0;
            u32 m_lifted[InputState::kTouches] = {}, m_liftedCount = 0;
        };
    }

    Platform* createPlatform()
    {
        PlatformWeb* platform = create<PlatformWeb>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}

extern "C" EMSCRIPTEN_KEEPALIVE void nxDropped(const char* path)
{
    nx::g_dropped.push_back(path);
}

extern "C" EMSCRIPTEN_KEEPALIVE void nxBack()
{
    nx::g_back = true;
}

// What the phone's keyboard types, from the page.
extern "C" EMSCRIPTEN_KEEPALIVE void nxTyped(unsigned code)
{
    if (nx::g_input)
    {
        nx::g_input->type(code);
    }
}
