#pragma once

#include "base/types.h"

namespace nx
{
    // The next character of UTF-8 text, moving past it. Anything malformed is one '?'. With an end it never reads
    // past it; without one the text must end in a zero, which is never taken as part of a character.
    inline u32 utf8Next(const char*& p, const char* end = nullptr)
    {
        const u8 first = static_cast<u8>(*p++);
        if (first < 0x80)
        {
            return first;
        }
        // 0x80 to 0xBF only follow; 0xC0 and 0xC1 could only start what is shorter written shorter; past 0xF4 is past
        // the last character.
        if (first < 0xC2 || first > 0xF4)
        {
            return '?';
        }
        const u32 extra = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : 1;
        u32 code = first & (0x3F >> extra);
        for (u32 i = 0; i < extra; i++)
        {
            if ((end && p >= end) || (static_cast<u8>(*p) & 0xC0) != 0x80)
            {
                return '?';
            }
            code = (code << 6) | (static_cast<u8>(*p++) & 0x3F);
        }
        // Not written longer than it needs, not half of a UTF-16 pair, and not past the last character.
        const u32 least = extra == 3 ? 0x10000 : extra == 2 ? 0x800 : 0x80;
        if (code < least || (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF)
        {
            return '?';
        }
        return code;
    }

    // A character as UTF-8 into out, which has room for 4. Gives how many bytes it took; no zero is added.
    inline u32 utf8Put(char* out, u32 code)
    {
        if (code < 0x80)
        {
            out[0] = static_cast<char>(code);
            return 1;
        }
        if (code < 0x800)
        {
            out[0] = static_cast<char>(0xC0 | (code >> 6));
            out[1] = static_cast<char>(0x80 | (code & 0x3F));
            return 2;
        }
        if (code < 0x10000)
        {
            out[0] = static_cast<char>(0xE0 | (code >> 12));
            out[1] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out[2] = static_cast<char>(0x80 | (code & 0x3F));
            return 3;
        }
        out[0] = static_cast<char>(0xF0 | (code >> 18));
        out[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out[3] = static_cast<char>(0x80 | (code & 0x3F));
        return 4;
    }
}
