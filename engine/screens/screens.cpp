#include "screens/screens.h"
#include "ui/ui.h"
#include "base/json.h"
#include "base/log.h"
#include "bindings/bindings.h"
#include "screens/playlist.h"
#include "video/video.h"
#include "script/script_host.h"

#include <stdio.h>
#include <string.h>

namespace nx
{
    namespace
    {
        const char kResume[] = "Resume";
        const char kRestart[] = "Restart";
        const char kRetry[] = "Try again";
        const char kHome[] = "Main menu";
        const char kQuit[] = "Quit";
    }

    // Whether a list of machines, as a screen.json gives it, has this one: windows, linux, macos, uwp, xboxone, xbox360, web,
    // xboxog, or desktop for the first three.
    bool Screens::madeFor(const char* list, const char* platform)
    {
        const char* mine = strcmp(platform, "Windows") == 0 ? "windows" : strcmp(platform, "Linux") == 0 ? "linux" : strcmp(platform, "macOS") == 0 ? "macos"
                         : strcmp(platform, "Original Xbox") == 0 ? "xboxog" : strcmp(platform, "Xbox 360") == 0 ? "xbox360" : strcmp(platform, "Xbox") == 0 ? "xboxone"
                         : strcmp(platform, "Windows UWP") == 0 ? "uwp" : strcmp(platform, "Web") == 0 ? "web" : platform;
        const bool desktop = strcmp(mine, "windows") == 0 || strcmp(mine, "linux") == 0 || strcmp(mine, "macos") == 0;
        char word[24];
        for (const char* c = list; *c;)
        {
            while (*c == ',' || *c == ' ')
            {
                c++;
            }
            size_t n = 0;
            while (*c && *c != ',' && *c != ' ' && n + 1 < sizeof(word))
            {
                word[n++] = *c++;
            }
            word[n] = 0;
            if (n && (strcmp(word, mine) == 0 || (desktop && strcmp(word, "desktop") == 0)))
            {
                return true;
            }
            while (*c && *c != ',' && *c != ' ')
            {
                c++;
            }
        }
        return false;
    }

    bool Screens::init(Services& services, const char* folder, const char* home)
    {
        m_services = &services;
        services.screens = this;
        snprintf(m_folder, sizeof(m_folder), "%s", folder);
        services.platform->listFolders(folder, [](const char* name, void* self) { static_cast<Screens*>(self)->addInfo(name); }, this);

        // Insertion sort: the order in screen.json, then by title.
        for (u32 i = 1; i < m_count; i++)
        {
            const ScreenInfo info = m_infos[i];
            u32 j = i;
            while (j > 0 && (m_infos[j - 1].order > info.order || (m_infos[j - 1].order == info.order && strcmp(m_infos[j - 1].title, info.title) > 0)))
            {
                m_infos[j] = m_infos[j - 1];
                j--;
            }
            m_infos[j] = info;
        }

        services.canvas->design(1280, 720);
        m_font = services.assets->font("engine/freesans.sfn", 24);
        loadMenu();

        const ScreenInfo* first = findInfo(home);
        if (first == nullptr)
        {
            NX_ERROR("no screen called %s in %s", home, folder);
            return false;
        }
        return open(*first);
    }

    Screens::~Screens()
    {
        shutdown();
        for (char*& demo : m_demos)
        {
            memFree(demo);
            demo = nullptr;
        }
    }

    void Screens::shutdown()
    {
        if (m_services == nullptr)
        {
            return;
        }
        while (m_depth)
        {
            close(true);
        }
        m_services->host->discard("menu");
        m_services->assets->release(m_font);
        m_menuOpen = false;
        m_menuChoice = 0;
        m_services = nullptr;
    }

    void Screens::addInfo(const char* folderName)
    {
        // What the game's screens share, as shared:..., is not a screen.
        if (strcmp(folderName, "shared") == 0)
        {
            return;
        }
        if (m_count == kMaxScreens || strlen(folderName) >= sizeof(ScreenInfo::id))
        {
            NX_WARN("screen left out: %s", folderName);
            return;
        }
        char path[192];
        snprintf(path, sizeof(path), "%s/%s/screen.json", m_folder, folderName);
        FileData file;
        ScreenInfo info;
        if (!m_services->platform->readFile(path, file, MemTag::General) || !jsonString(reinterpret_cast<const char*>(file.data), "title", info.title, sizeof(info.title)))
        {
            NX_WARN("%s needs a title", path);
            return;
        }
        const char* text = reinterpret_cast<const char*>(file.data);
        // Made only for some machines, as "xboxog" or "windows, linux, macos": elsewhere it isn't offered, unless every
        // screen is wanted, as a tour that tests them all does.
        char platforms[96] = "";
        if (jsonString(text, "platforms", platforms, sizeof(platforms)) && platforms[0] && !m_services->everyScreen && !madeFor(platforms, m_services->platform->name()))
        {
            return;
        }
        snprintf(info.id, sizeof(info.id), "%s", folderName);
        jsonString(text, "description", info.description, sizeof(info.description));
        jsonString(text, "category", info.category, sizeof(info.category));
        jsonString(text, "needs", info.needs, sizeof(info.needs));
        char demo[kMostDemo];
        if (jsonString(text, "demo", demo, sizeof(demo)) && demo[0])
        {
            const size_t length = strlen(demo) + 1;
            m_demos[m_count] = static_cast<char*>(memAlloc(length, MemTag::General));
            if (m_demos[m_count])
            {
                memcpy(m_demos[m_count], demo, length);
                info.demo = m_demos[m_count];
            }
        }
        double seconds = 0;
        jsonNumber(text, "seconds", seconds);
        info.seconds = static_cast<float>(seconds);
        double order = 1000;
        jsonNumber(text, "order", order);
        info.order = static_cast<int>(order);
        m_infos[m_count++] = info;
    }

    const ScreenInfo* Screens::findInfo(const char* id) const
    {
        for (u32 i = 0; i < m_count; i++)
        {
            if (strcmp(m_infos[i].id, id) == 0)
            {
                return &m_infos[i];
            }
        }
        return nullptr;
    }

    // --- Requests ---

    void Screens::request(Change change, const char* id)
    {
        m_change = change;
        snprintf(m_changeId, sizeof(m_changeId), "%s", id);
    }

    void Screens::push(const char* id) { request(Change::Push, id); }
    void Screens::pop() { request(Change::Pop, ""); }
    void Screens::replace(const char* id) { request(Change::Replace, id); }
    void Screens::home() { request(Change::Home, ""); }
    void Screens::restart() { request(Change::Restart, ""); }

    void Screens::applyChanges()
    {
        const Change change = m_change;
        if (change == Change::None)
        {
            return;
        }
        m_change = Change::None;
        setMenu(false);
        m_services->input->consume();

        const ScreenInfo* next = nullptr;
        if (change == Change::Push || change == Change::Replace)
        {
            next = findInfo(m_changeId);
            if (next == nullptr)
            {
                NX_ERROR("no screen called %s", m_changeId);
                return;
            }
        }
        switch (change)
        {
        case Change::Push:
            if (m_depth == kMaxDepth)
            {
                NX_ERROR("too many screens open");
                return;
            }
            callOptional(m_stack[m_depth - 1], "void onSuspend()");
            m_services->audio->pauseGroup(m_stack[m_depth - 1].group, true);
            open(*next);
            break;
        case Change::Pop:
            if (m_depth > 1)
            {
                close(true);
                m_services->audio->pauseGroup(m_stack[m_depth - 1].group, false);
                callOptional(m_stack[m_depth - 1], "void onResume()");
            }
            break;
        case Change::Replace:
            close(true);
            open(*next);
            break;
        case Change::Home:
            if (m_depth > 1)
            {
                while (m_depth > 1)
                {
                    close(true);
                }
                m_services->audio->pauseGroup(m_stack[0].group, false);
                callOptional(m_stack[0], "void onResume()");
            }
            break;
        case Change::Restart:
            if (m_depth)
            {
                Entry& entry = m_stack[m_depth - 1];
                unload(entry, true);
                load(entry);
            }
            break;
        case Change::None:
            break;
        }
        saveSettings(*m_services);
        m_services->save->flush();
        // Anything asked for while closing was meant for a screen that is gone.
        m_change = change == Change::Push || change == Change::Replace || change == Change::Restart ? m_change : Change::None;
    }

    bool Screens::open(const ScreenInfo& info)
    {
        // The on-screen pad as it starts, for the new screen; the one under it keeps its own choice for its return.
        TouchPad& pad = m_services->input->touchPad();
        if (m_depth)
        {
            m_stack[m_depth - 1].touchPad = pad.layout();
        }
        pad.setLayout(pad.startLayout());
        m_services->input->stopRumble();
        m_services->audio->clearEffects(0);
        Entry& entry = m_stack[m_depth++];
        entry = Entry();
        entry.info = info;
        return load(entry);
    }

    void Screens::close(bool callExit)
    {
        m_services->input->stopRumble();
        m_services->audio->clearEffects(0);
        unload(m_stack[m_depth - 1], callExit);
        m_depth--;
        TouchPad& pad = m_services->input->touchPad();
        pad.setLayout(m_depth ? m_stack[m_depth - 1].touchPad : pad.startLayout());
    }

    bool Screens::load(Entry& entry)
    {
        ScriptHost& host = *m_services->host;
        entry.failed = false;
        entry.error[0] = 0;
        entry.loading = false;
        entry.loadingFor = 0;
        entry.group = ++m_nextModule;
        snprintf(entry.module, sizeof(entry.module), "screen%u", static_cast<unsigned>(entry.group));
        const bool small = m_services->platform->totalMemory() && m_services->platform->totalMemory() <= 128u * 1024 * 1024;
        entry.world = create<World>(MemTag::Scene, *m_services->assets, *m_services->host, entry.module, small ? 4096u : 16384u, small ? 1500u : 8000u);
        if (entry.world)
        {
            entry.world->space().init(m_services->solids, m_services->audio);
        }
        char folder[160];
        snprintf(folder, sizeof(folder), "%s/%s", m_folder, entry.info.id);
        entry.ui = create<Ui>(MemTag::UI, *m_services->canvas, *m_services->assets, *m_services->audio, *m_services->input, host, *m_services->platform, folder);
        enter(entry);

        char path[192];
        snprintf(path, sizeof(path), "%s/main.as", m_services->folder);
        FileData source;
        entry.scriptTime = m_services->platform->fileTime(path);
        if (!m_services->platform->readFile(path, source, MemTag::Script))
        {
            entry.failed = true;
            snprintf(entry.error, sizeof(entry.error), "cannot read %s", path);
            return false;
        }
        // `#include "engine:scene.as"`: other files, which the screen shares. The line itself is made blank.
        std::string included;
        m_included.clear();
        if (!include(source, shown(entry), included, 0))
        {
            entry.failed = true;
            snprintf(entry.error, sizeof(entry.error), "%s", included.c_str());
            return false;
        }
        // Its path is in every error message, so leave out the part that is always the same.
        char shown[96];
        snprintf(shown, sizeof(shown), "%s/main.as", entry.info.id);
        host.setSource(shown, path);
        if (!host.compile(entry.module, shown, reinterpret_cast<const char*>(source.data), source.size))
        {
            entry.failed = true;
            snprintf(entry.error, sizeof(entry.error), "%s", host.lastError());
            return false;
        }
        asITypeInfo* type = host.findClass(entry.module, "Screen");
        if (type == nullptr)
        {
            entry.failed = true;
            snprintf(entry.error, sizeof(entry.error), "%s needs a class that implements Screen", shown);
            return false;
        }
        entry.object = host.create(type);
        if (entry.object == nullptr)
        {
            fail(entry);
            return false;
        }
        entry.update = type->GetMethodByDecl("void update(float)");
        entry.draw = type->GetMethodByDecl("void draw(Canvas@)");
        // Its fields have asked for its assets by now: it enters when they are all here.
        entry.loading = true;
        arrive(entry);
        return !entry.failed;
    }

    const char* Screens::shown(const Entry& entry)
    {
        static char text[96];
        snprintf(text, sizeof(text), "%s/main.as", entry.info.id);
        return text;
    }

    bool Screens::include(FileData& source, const char* file, std::string& error, u32 depth)
    {
        char* text = reinterpret_cast<char*>(source.data);
        for (size_t at = 0; at < source.size;)
        {
            size_t end = at;
            while (end < source.size && text[end] != '\n')
            {
                end++;
            }
            size_t i = at;
            while (i < end && (text[i] == ' ' || text[i] == '\t'))
            {
                i++;
            }
            if (end - i > 10 && strncmp(text + i, "#include", 8) == 0)
            {
                const char* open = static_cast<const char*>(memchr(text + i, '"', end - i));
                const char* close = open ? static_cast<const char*>(memchr(open + 1, '"', static_cast<size_t>(text + end - open - 1))) : nullptr;
                const std::string name = close ? std::string(open + 1, close) : std::string();
                char path[192];
                FileData other;
                const bool known = !name.empty() && name.find("..") == std::string::npos && name.compare(0, 4, "http") != 0 && resolveAsset(*m_services, name.c_str(), path, sizeof(path));
                if (depth > 4 || !known || !m_services->platform->readFile(path, other, MemTag::Script))
                {
                    error = std::string(file) + ": cannot include \"" + name + "\"";
                    return false;
                }
                // The same file twice is once.
                bool had = false;
                for (const std::string& h : m_included)
                {
                    had = had || h == path;
                }
                if (!had)
                {
                    m_included.push_back(path);
                    if (!include(other, path, error, depth + 1))
                    {
                        return false;
                    }
                    m_services->host->addSection(path, reinterpret_cast<const char*>(other.data), other.size);
                }
                memset(text + at, ' ', end - at);
            }
            at = end + 1;
        }
        return true;
    }

    void Screens::arrive(Entry& entry)
    {
        if (entry.loading && m_services->assets->pending() == 0)
        {
            entry.loading = false;
            callOptional(entry, "void onEnter()");
        }
    }

    void Screens::setMenu(bool open)
    {
        if (open != m_menuOpen && m_depth)
        {
            if (open)
            {
                m_services->input->stopRumble();
            }
            m_services->audio->pauseGroup(m_stack[m_depth - 1].group, open);
        }
        m_menuOpen = open;
        m_menuPressed = -1;
    }

    void Screens::reloadChanged()
    {
        char menuPath[192];
        const u64 menuTime = resolveAsset(*m_services, "engine:menu.as", menuPath, sizeof(menuPath)) ? m_services->platform->fileTime(menuPath) : 0;
        if (menuTime && menuTime != m_menuTime)
        {
            NX_INFO("reloading engine/menu.as");
            loadMenu();
        }
        if (m_depth == 0 || m_stack[m_depth - 1].loading)
        {
            return;
        }
        Entry& entry = m_stack[m_depth - 1];
        char path[192];
        snprintf(path, sizeof(path), "%s/%s/main.as", m_folder, entry.info.id);
        const u64 time = m_services->platform->fileTime(path);
        if ((time && time != entry.scriptTime) || (entry.world && entry.world->changed()) || (entry.ui && entry.ui->changed()))
        {
            NX_INFO("reloading %s", path);
            m_services->reloads++;
            restart();
            applyChanges();
        }
    }

    void Screens::unload(Entry& entry, bool callExit)
    {
        if (callExit && !entry.loading)
        {
            callOptional(entry, "void onExit()");
        }
        m_services->coroutines->stop(entry.group);
        m_services->canvas->setEffect({}, nullptr, 0);
        forgetDrawingEffects();
        m_services->platform->lockMouse(false);
        m_services->input->setWantsPointer(false);
        m_services->audio->stopGroup(entry.group, 0.15f);
        // Before its module goes: the behaviours are from there.
        destroy(entry.world);
        entry.world = nullptr;
        destroy(entry.ui);
        entry.ui = nullptr;
        ScriptHost& host = *m_services->host;
        host.release(entry.object);
        entry.object = nullptr;
        entry.update = entry.draw = nullptr;
        host.discard(entry.module);
        // Frees reference cycles too, and with them whatever assets they held.
        host.collectAll();
    }

    void Screens::enter(const Entry& entry)
    {
        snprintf(m_services->folder, sizeof(m_services->folder), "%s/%s", m_folder, entry.info.id);
        m_services->world = entry.world;
        m_services->ui = entry.ui;
        m_services->audio->setGroup(entry.group);
        m_services->coroutines->setGroup(entry.group);
    }

    void Screens::callOptional(Entry& entry, const char* declaration)
    {
        if (entry.failed || entry.object == nullptr)
        {
            return;
        }
        if (asIScriptFunction* method = entry.object->GetObjectType()->GetMethodByDecl(declaration))
        {
            enter(entry);
            if (!m_services->host->callMethod(entry.object, method))
            {
                fail(entry);
            }
        }
    }

    bool Screens::callWith(Entry& entry, const char* declaration, const ScriptHost::Argument* arguments, u32 count, bool* answer)
    {
        if (entry.failed || entry.object == nullptr)
        {
            return false;
        }
        asIScriptFunction* method = entry.object->GetObjectType()->GetMethodByDecl(declaration);
        if (method == nullptr)
        {
            return false;
        }
        enter(entry);
        if (!m_services->host->callMethodWith(entry.object, method, arguments, count, answer))
        {
            fail(entry);
            return false;
        }
        return true;
    }

    void Screens::deliver(Entry& entry)
    {
        using Arg = ScriptHost::Argument;
        u32 width = 0, height = 0;
        if (m_services->device)
        {
            m_services->device->size(width, height);
        }
        if ((width != m_width || height != m_height) && m_width != 0)
        {
            const Arg size[] = { Arg(static_cast<int>(width)), Arg(static_cast<int>(height)) };
            callWith(entry, "void onResize(uint, uint)", size, 2);
        }
        m_width = width;
        m_height = height;
        const bool focused = m_services->platform ? m_services->platform->focused() : true;
        if (focused != m_focused)
        {
            const Arg now[] = { Arg(focused) };
            callWith(entry, "void onFocus(bool)", now, 1);
            m_focused = focused;
        }
        Input& input = *m_services->input;
        // Gamepads plugged in and taken out.
        for (u32 p = 0; p < kMaxPads && !entry.failed; p++)
        {
            const bool connected = input.raw().pads[p].connected;
            if (connected != m_pads[p])
            {
                m_pads[p] = connected;
                const Arg pad[] = { Arg(static_cast<int>(p)), Arg(connected) };
                callWith(entry, "void onPad(uint, bool)", pad, 2);
            }
        }
        // Keys, by name: down only while nobody is typing, up whenever a key told of as down is let go.
        const InputState& raw = input.raw();
        for (u32 k = 0; k < static_cast<u32>(Key::Count) && !entry.failed; k++)
        {
            const bool down = raw.keys[k] && (m_keys[k] || !input.typing());
            if (down != m_keys[k])
            {
                m_keys[k] = down;
                std::string name = Input::keyName(static_cast<Key>(k));
                const Arg key[] = { Arg(static_cast<void*>(&name)), Arg(down) };
                callWith(entry, "void onKey(const string &in, bool)", key, 2);
            }
        }
        // What was typed, as UTF-8, without Backspace, Enter and the like.
        std::string text;
        for (u32 i = 0; i < input.typedCount(); i++)
        {
            const u32 c = input.typed(i);
            if (c < 32 || c == 127 || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF)
            {
                continue;
            }
            if (c < 0x80)
            {
                text += static_cast<char>(c);
            }
            else if (c < 0x800)
            {
                text += static_cast<char>(0xC0 | (c >> 6));
                text += static_cast<char>(0x80 | (c & 63));
            }
            else if (c < 0x10000)
            {
                text += static_cast<char>(0xE0 | (c >> 12));
                text += static_cast<char>(0x80 | ((c >> 6) & 63));
                text += static_cast<char>(0x80 | (c & 63));
            }
            else
            {
                text += static_cast<char>(0xF0 | (c >> 18));
                text += static_cast<char>(0x80 | ((c >> 12) & 63));
                text += static_cast<char>(0x80 | ((c >> 6) & 63));
                text += static_cast<char>(0x80 | (c & 63));
            }
        }
        if (!text.empty() && !entry.failed)
        {
            const Arg typed[] = { Arg(static_cast<void*>(&text)) };
            callWith(entry, "void onText(const string &in)", typed, 1);
        }
        // Posted events: those posted while these run wait for the next update.
        std::vector<std::pair<std::string, std::string>> events;
        events.swap(m_events);
        for (auto& e : events)
        {
            if (entry.failed)
            {
                break;
            }
            const Arg both[] = { Arg(static_cast<void*>(&e.first)), Arg(static_cast<void*>(&e.second)) };
            callWith(entry, "void onEvent(const string &in, const string &in)", both, 2);
        }
    }

    void Screens::post(const char* name, const char* value)
    {
        if (m_events.size() < 256)
        {
            m_events.emplace_back(name, value);
        }
    }

    bool Screens::quit()
    {
        if (!m_canQuit)
        {
            return false;
        }
        m_quit = true;
        return true;
    }

    bool Screens::closeAsked()
    {
        if (m_depth == 0)
        {
            return true;
        }
        Entry& entry = m_stack[m_depth - 1];
        if (entry.loading || m_menuOpen)
        {
            return true;
        }
        bool keep = false;
        callWith(entry, "bool onQuit()", nullptr, 0, &keep);
        return !keep || entry.failed;
    }

    void Screens::fail(Entry& entry)
    {
        entry.failed = true;
        snprintf(entry.error, sizeof(entry.error), "%s", m_services->host->lastError());
        m_services->input->consume();
        m_menuChoice = 0;
        m_services->coroutines->stop(entry.group);
        m_services->audio->stopGroup(entry.group, 0.1f);
    }

    // --- Running ---

    void Screens::sleep(bool asleep)
    {
        if (m_depth > 0 && !m_stack[m_depth - 1].failed)
        {
            callOptional(m_stack[m_depth - 1], asleep ? "void onSleep()" : "void onWake()");
        }
    }

    void Screens::update(float dt)
    {
        if (m_depth == 0)
        {
            return;
        }
        Entry& entry = m_stack[m_depth - 1];
        Input& input = *m_services->input;
        if (m_menuOpen || entry.failed)
        {
            updateMenu();
        }
        else if (input.pressed(Action::Menu))
        {
            setMenu(true);
            m_menuChoice = 0;
            input.consume();
        }
        else if (entry.loading)
        {
            entry.loadingFor += dt;
            arrive(entry);
        }
        else
        {
            deliver(entry);
            enter(entry);
            // First, so that what it does with a press isn't done again by the screen.
            if (!entry.failed && entry.ui && !entry.ui->update(dt))
            {
                fail(entry);
            }
            if (!entry.failed && entry.update && !m_services->host->callMethod(entry.object, entry.update, dt))
            {
                fail(entry);
            }
            entry.updated = true;
            if (!entry.failed && entry.world && !entry.world->update(dt))
            {
                fail(entry);
            }
            if (!entry.failed && !m_services->coroutines->update(entry.group, dt))
            {
                fail(entry);
            }
            Video::updateGroup(entry.group, dt);
            Playlist::updateGroup(entry.group, dt);
        }
        applyChanges();
    }

    void Screens::draw()
    {
        if (m_depth == 0)
        {
            return;
        }
        Entry& entry = m_stack[m_depth - 1];
        Canvas& canvas = *m_services->canvas;
        if ((entry.loading || !entry.updated) && !entry.failed)
        {
            // Not until it has been updated once: before then a 3D screen's camera is wherever it began.
            drawMenu(entry, 1);
        }
        else if (!entry.failed && entry.draw)
        {
            enter(entry);
            if (!m_services->host->callMethod(entry.object, entry.draw, static_cast<void*>(&canvas)))
            {
                fail(entry);
            }
        }
        if (entry.failed)
        {
            drawMenu(entry, 2);
        }
        else if (m_menuOpen)
        {
            drawMenu(entry, 0);
        }
    }

    // --- The engine's own menu ---

    u32 Screens::menuItems(const char** items) const
    {
        u32 count = 0;
        const bool broken = m_stack[m_depth - 1].failed;
        if (!broken)
        {
            items[count++] = kResume;
        }
        items[count++] = broken ? kRetry : kRestart;
        if (m_depth > 1)
        {
            items[count++] = kHome;
        }
        if (m_canQuit && m_depth == 1)
        {
            items[count++] = kQuit;
        }
        return count;
    }

    void Screens::updateMenu()
    {
        Input& input = *m_services->input;
        const char* items[4];
        const u32 count = menuItems(items);
        m_menuChoice = m_menuChoice < count ? m_menuChoice : 0;
        if (input.repeated(Action::Down))
        {
            m_menuChoice = (m_menuChoice + 1) % count;
        }
        if (input.repeated(Action::Up))
        {
            m_menuChoice = (m_menuChoice + count - 1) % count;
        }
        const bool broken = m_stack[m_depth - 1].failed;
        // A mouse that moves over an item lights it; one pressed and let go on the same item, or a finger, chooses it.
        bool picked = false;
        const InputState& raw = input.raw();
        if (raw.hasMouse)
        {
            const int under = menuItemAt(broken, count, raw.mouseX, raw.mouseY);
            if (under >= 0 && (raw.mouseX != m_menuMouseX || raw.mouseY != m_menuMouseY))
            {
                m_menuChoice = static_cast<u32>(under);
            }
            m_menuMouseX = raw.mouseX;
            m_menuMouseY = raw.mouseY;
            if (input.mousePressed(0))
            {
                m_menuPressed = under;
            }
            else if (input.mouseReleased(0))
            {
                picked = under >= 0 && under == m_menuPressed;
                m_menuChoice = picked ? static_cast<u32>(under) : m_menuChoice;
                if (picked)
                {
                    input.touchPad().click();
                }
                m_menuPressed = -1;
            }
        }
        if (!broken && (input.pressed(Action::Menu) || input.pressed(Action::Cancel)))
        {
            setMenu(false);
            input.consume();
        }
        else if (picked || input.pressed(Action::Accept))
        {
            const char* item = items[m_menuChoice];
            setMenu(false);
            input.consume();
            if (item == kRestart || item == kRetry)
            {
                restart();
            }
            else if (item == kHome)
            {
                home();
            }
            else if (item == kQuit)
            {
                m_quit = true;
            }
        }
    }

    int Screens::menuItemAt(bool broken, u32 count, float x, float y)
    {
        // The menus are drawn 720 high, as wide as the screen's shape.
        const Canvas& canvas = *m_services->canvas;
        const float scale = 720 / canvas.pixelHeight(), width = canvas.pixelWidth() * scale;
        x *= scale;
        y *= scale;
        asIScriptFunction* function = broken ? m_errorItemAt : m_pauseItemAt;
        if (function)
        {
            int at = -1;
            const ScriptHost::Argument arguments[] = { width, static_cast<int>(count), x, y };
            if (m_services->host->callWith(function, arguments, 4, &at))
            {
                return at >= 0 && static_cast<u32>(at) < count ? at : -1;
            }
        }
        // As drawPlain draws them.
        for (u32 i = 0; i < count; i++)
        {
            const float top = 440 + static_cast<float>(i) * 44;
            if (x >= 60 && x < 460 && y >= top - 6 && y < top + 38)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void Screens::loadMenu()
    {
        ScriptHost& host = *m_services->host;
        host.discard("menu");
        m_drawPause = m_drawLoading = m_drawError = m_pauseItemAt = m_errorItemAt = nullptr;
        char path[192];
        FileData source;
        std::string error;
        m_included.clear();
        if (!resolveAsset(*m_services, "engine:menu.as", path, sizeof(path)) || !m_services->platform->readFile(path, source, MemTag::Script))
        {
            NX_WARN("no engine/menu.as: the menus are plain text");
            return;
        }
        m_menuTime = m_services->platform->fileTime(path);
        if (!include(source, "engine/menu.as", error, 0))
        {
            NX_ERROR("%s. The menus are plain text", error.c_str());
            return;
        }
        host.setSource("engine/menu.as", path);
        if (!host.compile("menu", "engine/menu.as", reinterpret_cast<const char*>(source.data), source.size))
        {
            NX_ERROR("%s. The menus are plain text", host.lastError());
            return;
        }
        m_drawPause = host.find("menu", "void drawPause(Canvas@, const string &in, const array<string> &in, int)");
        m_drawLoading = host.find("menu", "void drawLoading(Canvas@, const string &in, float)");
        m_drawError = host.find("menu", "void drawError(Canvas@, const string &in, const string &in, const array<string> &in, int)");
        m_pauseItemAt = host.find("menu", "int pauseItemAt(float, uint, float, float)");
        m_errorItemAt = host.find("menu", "int errorItemAt(float, uint, float, float)");
    }

    // kind: 0 the menu, 1 loading, 2 the error screen.
    void Screens::drawMenu(const Entry& entry, u32 kind)
    {
        const char* items[4];
        const u32 count = kind == 1 ? 0 : menuItems(items);
        asIScriptFunction*& function = kind == 0 ? m_drawPause : kind == 1 ? m_drawLoading : m_drawError;
        if (function == nullptr)
        {
            drawPlain(entry, kind, items, count);
            return;
        }
        ScriptHost& host = *m_services->host;
        void* canvas = m_services->canvas;
        std::string title = entry.info.title;
        std::string error = entry.error;
        void* list = makeStringArray(host.engine(), items, count);
        const int chosen = static_cast<int>(m_menuChoice);
        const ScriptHost::Argument pause[] = { canvas, &title, list, chosen };
        const ScriptHost::Argument loading[] = { canvas, &title, entry.loadingFor };
        const ScriptHost::Argument failed[] = { canvas, &title, &error, list, chosen };
        const bool ok = kind == 0 ? host.callWith(function, pause, 4) : kind == 1 ? host.callWith(function, loading, 3) : host.callWith(function, failed, 5);
        releaseArray(list);
        if (!ok)
        {
            // Once: a broken menu must not leave anyone stuck, so from now on it is plain text.
            NX_ERROR("%s. The menus are plain text", host.lastError());
            function = nullptr;
            drawPlain(entry, kind, items, count);
        }
    }

    // Without engine/menu.as: words only, on a dark ground.
    void Screens::drawPlain(const Entry& entry, u32 kind, const char** items, u32 count)
    {
        Canvas& c = *m_services->canvas;
        c.designHeight(720);
        if (kind == 1)
        {
            return;
        }
        c.rect(0, 0, c.width(), 720, kind == 2 ? Color{ 0.16f, 0.04f, 0.06f, 1 } : Color{ 0, 0, 0, 0.75f });
        c.text(*m_font, kind == 2 ? "This screen stopped" : entry.info.title, 80, 130, { 1, 1, 1, 1 });
        if (kind == 2)
        {
            c.paragraph(*m_font, entry.error, 80, 180, c.width() - 160, { 1, 0.9f, 0.85f, 1 });
        }
        for (u32 i = 0; i < count; i++)
        {
            c.text(*m_font, items[i], 80, 440 + static_cast<float>(i) * 44, i == m_menuChoice ? Color{ 1, 0.85f, 0.3f, 1 } : Color{ 0.7f, 0.7f, 0.7f, 1 });
        }
    }
}
