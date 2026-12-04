// cook new: a game to start from. It writes a media folder: game.json, which names the game for the engine; engine,
// the engine's own files that every game has (its scripts for menus, scenes, animation states and those the game
// moves, the font its menus are drawn in, the certificates it reaches secure sites with); and the game's folder, its
// screens from a template and a shared folder for what they share. All of it is built into cook. Given an engine, it copies the program too, and the game runs as it is.
#include <stdio.h>
#include <string.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace cooknew
{
    struct TemplateFile
    {
        const char* path;
        const unsigned char* data;
        size_t size;
    };
    extern const TemplateFile kTemplateFiles[];
    extern const size_t kTemplateFileCount;
}

namespace
{
    const char kNewHelp[] =
        "Makes a game to start from: a media folder with the engine's own files and the game's first screens.\n"
        "\n"
        "  cook new [options] <template> <new folder>\n"
        "  cook new --list                              the templates\n"
        "\n"
        "  -t, --title TITLE     what the game is called (the folder's name if not said)\n"
        "  -e, --engine FOLDER   an engine download (Nexgen-Windows and so on): its program is copied, so that the game\n"
        "                        runs; without it, put nexgen beside the media folder yourself\n"
        "  -f, --force           into a folder that has a game already, replacing what the template has\n"
        "\n"
        "The game opens on its screen called main. Start it with --dev and it reloads each script as it is saved.\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    struct Template
    {
        const char* name;
        const char* about;
    };
    const Template kTemplates[] = {
        { "blank", "one screen, with a ball to move: the least to start from" },
        { "2d", "a title screen, and a game drawn on the canvas: gather stars, keep away from the red; a best score kept" },
        { "3d", "a title screen, and a game in space: a capsule that walks a yard of crates and gathers gems; a best time kept" },
        { "platformer", "a title screen, and a level of a scene file: run, jump, wall-jump, squash crawlers, gather gems, light the beacon" },
        { "topdown", "a title screen, and a dungeon seen from above, of a scene file: coins, slimes, a key for locked doors, stairs down" },
        { "digger", "a title screen, and a mine of rows of letters: dig, gather gems, keep from under falling rocks, get out" },
        { "menus", "a game's shell of the engine's widgets: a title menu, options kept between runs, credits, and a screen for the game" },
        { "lantern", "a whole small game to learn from: a garden puzzle of mirrors and lanterns, eight gardens, a title, garden list, options and credits, saves, sounds and its own tracker music" },
    };

    fs::path pathOf(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

    std::string utf8(const fs::path& path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook new --help says what can be asked.\n", why.c_str());
        return 2;
    }

    // The game's name as a folder: small letters, digits and dashes.
    std::string folderName(const std::string& title)
    {
        std::string out;
        for (const char c : title)
        {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += c;
            else if (c >= 'A' && c <= 'Z') out += static_cast<char>(c - 'A' + 'a');
            else if (!out.empty() && out.back() != '-') out += '-';
        }
        while (!out.empty() && out.back() == '-') out.pop_back();
        return out.empty() ? "game" : out;
    }

    // Inside a JSON string.
    std::string jsonInside(const std::string& text)
    {
        std::string out;
        for (const char c : text)
        {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
        }
        return out;
    }

    // On one line, for a comment.
    std::string oneLine(const std::string& text)
    {
        std::string out;
        for (const char c : text) out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
        return out;
    }

    bool writeFile(const fs::path& path, const std::string& text)
    {
        std::error_code e;
        fs::create_directories(path.parent_path(), e);
        std::ofstream out(path, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(out);
    }

    std::string replaced(std::string text, const std::string& what, const std::string& with)
    {
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size()))
        {
            text.replace(at, what.size(), with);
        }
        return text;
    }
}

int cookNew(int argc, char** argv)
{
    std::string title, kind;
    fs::path to, engine;
    bool force = false;
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        const auto is = [&](const char* small, const char* full) { return a == small || a == full; };
        const auto value = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (is("-h", "--help"))
        {
            fputs(kNewHelp, stdout);
            return 0;
        }
        if (a == "--list")
        {
            for (const Template& t : kTemplates) printf("%-10s %s\n", t.name, t.about);
            return 0;
        }
        if (is("-t", "--title")) title = value();
        else if (is("-e", "--engine")) engine = pathOf(value());
        else if (is("-f", "--force")) force = true;
        else if (a.size() > 1 && a[0] == '-') return wrong(a + " isn't an option");
        else if (kind.empty()) kind = a;
        else if (to.empty()) to = pathOf(a);
        else return wrong("one template and one folder");
    }
    if (kind.empty() || to.empty())
    {
        return wrong("a template and the folder to make the game in must be given");
    }
    bool known = false;
    for (const Template& t : kTemplates) known = known || kind == t.name;
    if (!known)
    {
        return wrong("there is no template called \"" + kind + "\": cook new --list lists them");
    }

    // The engine's program, if one was given.
    std::error_code e;
    fs::path program;
    if (!engine.empty())
    {
        for (const char* name : { "nexgen.exe", "nexgen", "Nexgen.app" })
        {
            if (fs::exists(engine / name, e))
            {
                program = engine / name;
                break;
            }
        }
        if (program.empty())
        {
            fprintf(stderr, "%s: there is no nexgen program in it\n", utf8(engine).c_str());
            return 1;
        }
    }

    if (title.empty())
    {
        title = utf8(fs::absolute(to, e).filename());
    }
    const std::string folder = folderName(title);
    const fs::path media = to / "media";
    if (fs::exists(media / "game.json", e) && !force)
    {
        fprintf(stderr, "%s already has a game: --force to make it again over it\n", utf8(to).c_str());
        return 1;
    }

    // The template's screens, named for the game, and the engine's own files.
    const std::string prefix = kind + "/";
    unsigned count = 0;
    bool failed = false;
    for (size_t i = 0; i < cooknew::kTemplateFileCount; i++)
    {
        const cooknew::TemplateFile& f = cooknew::kTemplateFiles[i];
        std::string text(reinterpret_cast<const char*>(f.data), f.size);
        fs::path where;
        if (strncmp(f.path, "engine/", 7) == 0)
        {
            where = media / pathOf(f.path);
        }
        else if (strncmp(f.path, "common/", 7) == 0)
        {
            // What every template's game has: its shared sounds, made by script.
            where = media / folder / pathOf(f.path + 7);
            count++;
        }
        else if (strncmp(f.path, prefix.c_str(), prefix.size()) == 0)
        {
            // Inside quotes (JSON, and AngelScript's strings, which escape the same way) a " or \ is escaped;
            // what is left, the scripts' first-line comments, has the title as it is, on one line.
            const std::string inside = jsonInside(title);
            const bool json = pathOf(f.path).extension() == ".json";
            text = replaced(text, "\"{{TITLE}}\"", "\"" + inside + "\"");
            text = replaced(text, "{{TITLE}}", json ? inside : oneLine(title));
            where = media / folder / pathOf(f.path + prefix.size());
            count++;
        }
        else
        {
            continue;
        }
        if (!writeFile(where, text))
        {
            fprintf(stderr, "%s: can't be written\n", utf8(where).c_str());
            failed = true;
        }
    }
    failed = !writeFile(media / folder / "shared" / "README.md",
        "What the screens of " + title + " share: pictures, sounds, music and models, as `shared:sound/coin.wav`.\n"
        "A `theme.json` here is the look of every screen's widgets, and the sounds they make, under a screen's own.\n") || failed;
    failed = !writeFile(media / "game.json", "{\n  \"title\": \"" + jsonInside(title) + "\",\n  \"folder\": \"" + folder + "\",\n  \"home\": \"main\"\n}\n") || failed;
    failed = !writeFile(to / "README.md",
        "# " + title + "\n\n"
        "Made with `cook new " + kind + "`. The game is `media/" + folder + "`: a folder for each screen, each with its `main.as`\n"
        "and `screen.json`, and an `asset` folder for what only it has (`asset:...`). It opens on `main`. What the\n"
        "screens share (pictures, sounds, music, models, and `theme.json`, the look of every screen's widgets and the\n"
        "sounds they make) goes in `media/" + folder + "/shared`, as `shared:...`.\n\n"
        "`media/engine` is the engine's own, `engine:...`, and holds nothing of the game's: `menu.as` draws the\n"
        "engine's menus (change it to restyle them); `scene.as`, `states.as` and `ai.as` are to `#include` for scenes\n"
        "made in the editor, animation states and those the game moves; `freesans.sfn` is a font, and\n"
        "`certificates.pem` lets the game reach secure sites.\n\n"
        "`media/game.json` names the game: the window's title, and its saves are kept by its folder's name.\n\n"
        "To run it, put the engine's program (`nexgen.exe`, `nexgen` or `Nexgen.app`, from an engine download) beside\n"
        "`media`, and start it with `--dev`: each script is loaded again as it is saved. For the original Xbox,\n"
        "`cook --platform xboxog media <folder>` makes its media, to put beside the Xbox's `default.xbe`.\n") || failed;
    if (!program.empty())
    {
        fs::copy(program, to / program.filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, e);
        if (e)
        {
            fprintf(stderr, "%s: can't be copied: %s\n", utf8(program).c_str(), e.message().c_str());
            failed = true;
        }
    }
    if (failed)
    {
        return 1;
    }
    printf("%s: \"%s\" from the %s template, %u files of its own in media/%s%s\n", utf8(to).c_str(), title.c_str(), kind.c_str(), count,
           folder.c_str(), program.empty() ? "; put nexgen beside its media folder to run it" : "");
    return 0;
}
