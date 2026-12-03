#pragma once

#include "bindings/bindings.h"
#include "input/touch_pad.h"
#include "script/script_host.h"

class asIScriptObject;
class asIScriptFunction;

#include <string>
#include <vector>

namespace nx
{
    // A screen that can be opened: a folder with a screen.json and a main.as.
    struct ScreenInfo
    {
        char id[48] = {};
        char title[64] = {};
        char description[160] = {};
        char category[32] = {};
        char needs[32] = {};   // what it is made to show off, which some machines lack: "rays"
        const char* demo = "";  // what to press when it is shown off by itself, kept apart: a puzzle's way through can be long
        float seconds = 0;    // and for how long, if it needs more than the others
        int order = 0;
    };

    // The stack of open screens. Each has its own script module and its own hold on assets, and closing
    // one lets go of everything it had. The engine's menu can always be reached, and a script error
    // stops only the screen it happened in.
    class Screens : NonCopyable
    {
    public:
        static constexpr size_t kMostDemo = 2000;
        ~Screens();

        // Folder holds one folder per screen. The first screen opened is the home screen.
        bool init(Services& services, const char* folder, const char* home);
        void shutdown();

        // Requests; carried out by applyChanges().
        void push(const char* id);
        void pop();
        void replace(const char* id);
        void home();
        void restart();

        // Restarts the current screen if its script file has changed. For development.
        void reloadChanged();

        // One fixed step, then any changes it asked for.
        void update(float dt);
        // The system is putting the app to sleep, or has woken it: told to the screen in front, as onSleep or onWake.
        void sleep(bool asleep);
        void draw();

        u32 depth() const { return m_depth; }
        const char* current() const { return m_depth ? m_stack[m_depth - 1].info.id : ""; }
        bool menuOpen() const { return m_menuOpen; }
        bool loading() const { return m_depth && m_stack[m_depth - 1].loading; }
        bool failed() const { return m_depth && m_stack[m_depth - 1].failed; }
        const char* error() const { return m_depth ? m_stack[m_depth - 1].error : ""; }
        // The script's object of the screen on top, or nullptr.
        asIScriptObject* object() const { return m_depth ? m_stack[m_depth - 1].object : nullptr; }
        bool quitRequested() const { return m_quit; }
        // A script's own wish to quit; false where it can't.
        bool quit();
        // The player closed the window: true to quit, unless the screen on top keeps it open.
        bool closeAsked();
        // An event of a script's own, for the screen on top at the start of the next update.
        void post(const char* name, const char* value);
        // Off where closing the app makes no sense.
        void setCanQuit(bool can) { m_canQuit = can; }

        u32 count() const { return m_count; }
        // Whether a list of machines, as a screen.json's "platforms" gives it, has this one.
        static bool madeFor(const char* list, const char* platform);
        const ScreenInfo* info(u32 index) const { return index < m_count ? &m_infos[index] : nullptr; }

    private:
        static constexpr u32 kMaxDepth = 8;
        static constexpr u32 kMaxScreens = 128;

        enum class Change : u8 { None, Push, Pop, Replace, Home, Restart };

        struct Entry
        {
            ScreenInfo info;
            char module[32] = {};
            asIScriptObject* object = nullptr;
            asIScriptFunction* update = nullptr;
            asIScriptFunction* draw = nullptr;
            bool failed = false;
            bool loading = false;  // waiting for its assets
            bool updated = false;  // once, before it is drawn: where its camera is may be set there
            float loadingFor = 0;
            u32 group = 0;         // of its sounds and coroutines
            u64 scriptTime = 0;
            World* world = nullptr;
            Ui* ui = nullptr;
            char error[256] = {};
            TouchLayout touchPad = TouchLayout::Off;   // its choice, kept while another screen is over it
        };

        void request(Change change, const char* id);
        void applyChanges();
        bool open(const ScreenInfo& info);
        void close(bool callExit);
        bool load(Entry& entry);
        void unload(Entry& entry, bool callExit);
        void callOptional(Entry& entry, const char* declaration);
        bool callWith(Entry& entry, const char* declaration, const ScriptHost::Argument* arguments, u32 count, bool* answer = nullptr);
        // What has happened since the last update: the window's size and focus, keys, typing, posted events.
        void deliver(Entry& entry);
        void fail(Entry& entry);
        void enter(const Entry& entry);
        void setMenu(bool open);
        void arrive(Entry& entry);
        bool include(FileData& source, const char* file, std::string& error, u32 depth);
        static const char* shown(const Entry& entry);
        void addInfo(const char* folderName);
        const ScreenInfo* findInfo(const char* id) const;
        u32 menuItems(const char** items) const;
        void updateMenu();
        // Which item a mouse or finger is on, at x, y in pixels, or -1: as engine/menu.as places them, or the plain menu.
        int menuItemAt(bool broken, u32 count, float x, float y);
        // engine/menu.as draws the menu, the loading screen and the error screen; a game may give its own.
        void loadMenu();
        void drawMenu(const Entry& entry, u32 kind);
        void drawPlain(const Entry& entry, u32 kind, const char** items, u32 count);

        Services* m_services = nullptr;
        char m_folder[64] = {};
        ScreenInfo m_infos[kMaxScreens];
        char* m_demos[kMaxScreens] = {};   // the demos' text, made only for those that have one
        u32 m_count = 0;

        Entry m_stack[kMaxDepth];
        u32 m_depth = 0;
        u32 m_nextModule = 0;

        Change m_change = Change::None;
        char m_changeId[48] = {};

        Asset* m_font = nullptr;  // for when engine/menu.as is missing or broken
        asIScriptFunction* m_drawPause = nullptr;
        asIScriptFunction* m_drawLoading = nullptr;
        asIScriptFunction* m_drawError = nullptr;
        asIScriptFunction* m_pauseItemAt = nullptr;
        asIScriptFunction* m_errorItemAt = nullptr;
        u64 m_menuTime = 0;
        bool m_menuOpen = false;
        u32 m_menuChoice = 0;
        int m_menuPressed = -1;   // the item a mouse or finger went down on
        float m_menuMouseX = -1, m_menuMouseY = -1;
        bool m_canQuit = true;
        bool m_quit = false;
        u32 m_width = 0, m_height = 0;
        bool m_focused = true;
        bool m_pads[kMaxPads] = {};   // connected, as the screen was told
        bool m_keys[static_cast<size_t>(Key::Count)] = {};   // as the screen was told
        std::vector<std::pair<std::string, std::string>> m_events;
        std::vector<std::string> m_included;
    };
}
