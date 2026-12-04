#include "input/pad_mapping.h"
#include "base/memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

namespace nx
{
    namespace
    {
        // Pads the engine knows itself, as they show themselves to DirectInput and raw input on Windows: axes in the
        // order X, Y, Z, Rx, Ry, Rz, buttons from 0. More are added from a game's gamecontrollerdb.txt.
        const char* const kOwn[] = {
            "030000004c050000c405000000000000,PS4 Controller,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,leftstick:b10,"
            "lefttrigger:a3,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:a4,rightx:a2,righty:a5,start:b9,x:b0,y:b3,platform:Windows",
            "030000004c050000cc09000000000000,PS4 Controller,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,leftstick:b10,"
            "lefttrigger:a3,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:a4,rightx:a2,righty:a5,start:b9,x:b0,y:b3,platform:Windows",
            "030000004c050000a00b000000000000,PS4 Controller,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,leftstick:b10,"
            "lefttrigger:a3,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:a4,rightx:a2,righty:a5,start:b9,x:b0,y:b3,platform:Windows",
            "030000004c050000e60c000000000000,PS5 Controller,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,leftstick:b10,"
            "lefttrigger:a3,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:a4,rightx:a2,righty:a5,start:b9,x:b0,y:b3,platform:Windows",
        };

        // Each on its own: a pad keeps a pointer to its mapping (findPadMapping), which adding more mustn't move. Let go
        // of when the program ends.
        struct Kept
        {
            std::vector<PadMapping*> all;
            ~Kept()
            {
                for (PadMapping* m : all)
                {
                    destroy(m);
                }
            }
        };

        std::vector<PadMapping*>& mappings()
        {
            static Kept held;
            std::vector<PadMapping*>& all = held.all;
            static bool filled = false;
            if (!filled)
            {
                filled = true;
                for (const char* line : kOwn)
                {
                    PadMapping m;
                    PadMapping* kept = parsePadMapping(line, m) ? create<PadMapping>(MemTag::General, m) : nullptr;
                    if (kept)
                    {
                        all.push_back(kept);
                    }
                }
            }
            return all;
        }

        struct Name
        {
            const char* word;
            u8 target;
        };
        const Name kNames[] = {
            { "a", PadMapping::A }, { "b", PadMapping::B }, { "x", PadMapping::X }, { "y", PadMapping::Y },
            { "back", PadMapping::Back }, { "start", PadMapping::Start }, { "leftstick", PadMapping::LeftStick }, { "rightstick", PadMapping::RightStick },
            { "leftshoulder", PadMapping::LeftShoulder }, { "rightshoulder", PadMapping::RightShoulder },
            { "dpup", PadMapping::Up }, { "dpdown", PadMapping::Down }, { "dpleft", PadMapping::Left }, { "dpright", PadMapping::Right },
            { "leftx", PadMapping::LeftX }, { "lefty", PadMapping::LeftY }, { "rightx", PadMapping::RightX }, { "righty", PadMapping::RightY },
            { "lefttrigger", PadMapping::LeftTrigger }, { "righttrigger", PadMapping::RightTrigger },
        };

        // "b3", "a2", "+a4", "a1~", "h0.4"
        bool parseSource(const char* text, size_t length, PadMapping::Source& s)
        {
            char part[16];
            if (length == 0 || length >= sizeof(part))
            {
                return false;
            }
            memcpy(part, text, length);
            part[length] = 0;
            const char* p = part;
            if (*p == '+' || *p == '-')
            {
                s.half = *p == '+' ? 1 : -1;
                p++;
            }
            if (length > 1 && part[length - 1] == '~')
            {
                s.invert = true;
                part[length - 1] = 0;
            }
            char* end = nullptr;
            if (*p == 'b' || *p == 'a')
            {
                const long n = strtol(p + 1, &end, 10);
                if (end == p + 1 || *end || n < 0 || n >= static_cast<long>(*p == 'b' ? RawPad::kButtons : RawPad::kAxes))
                {
                    return false;
                }
                s.kind = *p == 'b' ? 1 : 2;
                s.index = static_cast<u8>(n);
                return true;
            }
            if (*p == 'h')
            {
                const long hat = strtol(p + 1, &end, 10);
                if (end == p + 1 || *end != '.' || hat < 0 || hat >= static_cast<long>(RawPad::kHats))
                {
                    return false;
                }
                const long bits = strtol(end + 1, &end, 10);
                if (*end || bits <= 0 || bits > 15)
                {
                    return false;
                }
                s.kind = 3;
                s.index = static_cast<u8>(hat);
                s.hatBits = static_cast<u8>(bits);
                return true;
            }
            return false;
        }

        float axisOf(const PadMapping::Source& s, const RawPad& raw)
        {
            if (s.kind == 1)
            {
                return raw.buttons[s.index] ? 1.0f : 0.0f;
            }
            if (s.kind == 3)
            {
                return (raw.hats[s.index] & s.hatBits) ? 1.0f : 0.0f;
            }
            if (s.kind != 2)
            {
                return 0;
            }
            float v = raw.axes[s.index];
            if (s.invert)
            {
                v = -v;
            }
            if (s.half > 0)
            {
                return v > 0 ? v : 0;
            }
            if (s.half < 0)
            {
                return v < 0 ? -v : 0;
            }
            return v;
        }

        bool down(const PadMapping::Source& s, const RawPad& raw)
        {
            if (s.kind == 2 && s.half == 0)
            {
                return axisOf(s, raw) > 0.5f;   // as a trigger, from -1
            }
            return axisOf(s, raw) > 0.5f;
        }

        // A trigger, 0 to 1: a whole axis runs from -1, half of one from 0.
        float trigger(const PadMapping::Source& s, const RawPad& raw)
        {
            const float v = axisOf(s, raw);
            return s.kind == 2 && s.half == 0 ? (v + 1) * 0.5f : v;
        }
    }

    const char* padPlatform()
    {
#if defined(_WIN32)
        return "Windows";
#elif defined(__APPLE__)
        return "Mac OS X";
#else
        return "Linux";
#endif
    }

    bool parsePadMapping(const char* line, PadMapping& out)
    {
        out = PadMapping();
        while (*line == ' ' || *line == '\t')
        {
            line++;
        }
        if (*line == '#' || *line == 0)
        {
            return false;
        }
        // The guid, then the name.
        const char* comma = strchr(line, ',');
        if (comma == nullptr || comma - line != 32)
        {
            return false;
        }
        for (int i = 0; i < 32; i++)
        {
            const char c = line[i];
            const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex)
            {
                return false;
            }
            out.guid[i] = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        const char* name = comma + 1;
        const char* nameEnd = strchr(name, ',');
        if (nameEnd == nullptr)
        {
            return false;
        }
        const size_t nameLength = static_cast<size_t>(nameEnd - name) < sizeof(out.name) - 1 ? static_cast<size_t>(nameEnd - name) : sizeof(out.name) - 1;
        memcpy(out.name, name, nameLength);
        bool any = false;
        const char* p = nameEnd + 1;
        while (*p && *p != '\r' && *p != '\n')
        {
            const char* end = p;
            while (*end && *end != ',' && *end != '\r' && *end != '\n')
            {
                end++;
            }
            const char* colon = static_cast<const char*>(memchr(p, ':', static_cast<size_t>(end - p)));
            if (colon)
            {
                const size_t key = static_cast<size_t>(colon - p);
                if (key == 8 && !strncmp(p, "platform", 8))
                {
                    const size_t want = strlen(padPlatform());
                    if (static_cast<size_t>(end - colon - 1) != want || strncmp(colon + 1, padPlatform(), want) != 0)
                    {
                        return false;   // for another system
                    }
                }
                for (const Name& n : kNames)
                {
                    if (strlen(n.word) == key && !strncmp(p, n.word, key))
                    {
                        PadMapping::Source s;
                        if (parseSource(colon + 1, static_cast<size_t>(end - colon - 1), s))
                        {
                            out.from[n.target] = s;
                            any = true;
                        }
                    }
                }
            }
            p = *end == ',' ? end + 1 : end;
        }
        return any;
    }

    u32 addPadMappings(const char* text)
    {
        std::vector<PadMapping*>& all = mappings();
        u32 taken = 0;
        for (const char* line = text; line && *line;)
        {
            PadMapping m;
            if (parsePadMapping(line, m))
            {
                bool replaced = false;
                for (PadMapping* old : all)
                {
                    if (!strcmp(old->guid, m.guid))
                    {
                        *old = m;
                        replaced = true;
                    }
                }
                PadMapping* kept = replaced ? nullptr : create<PadMapping>(MemTag::General, m);
                if (kept)
                {
                    all.push_back(kept);
                }
                taken += replaced || kept ? 1 : 0;
            }
            line = strchr(line, '\n');
            line = line ? line + 1 : nullptr;
        }
        return taken;
    }

    const PadMapping* findPadMapping(const char* guid)
    {
        const std::vector<PadMapping*>& all = mappings();
        for (const PadMapping* m : all)
        {
            if (!strcmp(m->guid, guid))
            {
                return m;
            }
        }
        // The same pad, whatever its version: the last four bytes left out.
        for (const PadMapping* m : all)
        {
            if (!strncmp(m->guid, guid, 24))
            {
                return m;
            }
        }
        return nullptr;
    }

    void padGuid(u16 bus, u16 vendor, u16 product, u16 version, char (&out)[33])
    {
        const u16 words[8] = { bus, 0, vendor, 0, product, 0, version, 0 };
        for (int i = 0; i < 8; i++)
        {
            snprintf(out + i * 4, 5, "%02x%02x", words[i] & 0xFF, words[i] >> 8);
        }
    }

    Gamepad mapPad(const PadMapping& m, const RawPad& raw)
    {
        Gamepad pad;
        pad.connected = true;
        static const struct { u8 target; Button button; } kButtons[] = {
            { PadMapping::A, Button::A }, { PadMapping::B, Button::B }, { PadMapping::X, Button::X }, { PadMapping::Y, Button::Y },
            { PadMapping::Back, Button::Back }, { PadMapping::Start, Button::Start }, { PadMapping::LeftStick, Button::LeftStick },
            { PadMapping::RightStick, Button::RightStick }, { PadMapping::LeftShoulder, Button::LeftShoulder }, { PadMapping::RightShoulder, Button::RightShoulder },
            { PadMapping::Up, Button::Up }, { PadMapping::Down, Button::Down }, { PadMapping::Left, Button::Left }, { PadMapping::Right, Button::Right },
        };
        for (const auto& b : kButtons)
        {
            if (m.from[b.target].kind && down(m.from[b.target], raw))
            {
                pad.buttons |= 1u << static_cast<u32>(b.button);
            }
        }
        // Its y is down, as SDL has it; the engine's is up.
        pad.leftX = removeDeadZone(axisOf(m.from[PadMapping::LeftX], raw));
        pad.leftY = removeDeadZone(-axisOf(m.from[PadMapping::LeftY], raw));
        pad.rightX = removeDeadZone(axisOf(m.from[PadMapping::RightX], raw));
        pad.rightY = removeDeadZone(-axisOf(m.from[PadMapping::RightY], raw));
        pad.leftTrigger = m.from[PadMapping::LeftTrigger].kind ? trigger(m.from[PadMapping::LeftTrigger], raw) : 0;
        pad.rightTrigger = m.from[PadMapping::RightTrigger].kind ? trigger(m.from[PadMapping::RightTrigger], raw) : 0;
        pad.leftTrigger = pad.leftTrigger < 0 ? 0 : pad.leftTrigger > 1 ? 1 : pad.leftTrigger;
        pad.rightTrigger = pad.rightTrigger < 0 ? 0 : pad.rightTrigger > 1 ? 1 : pad.rightTrigger;
        return pad;
    }

    const PadMapping& genericPadMapping()
    {
        static PadMapping generic;
        static bool made = false;
        if (!made)
        {
            made = true;
            char line[400];
            snprintf(line, sizeof(line), "00000000000000000000000000000000,Gamepad,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,leftstick:b8,rightstick:b9,"
                                         "leftx:a0,lefty:a1,rightx:a2,righty:a3,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,platform:%s", padPlatform());
            parsePadMapping(line, generic);
        }
        return generic;
    }
}
