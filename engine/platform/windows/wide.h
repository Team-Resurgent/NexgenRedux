#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

// Text as the engine has it (UTF-8) and as Windows' own calls take it (UTF-16), for the desktop's platform and machine.
namespace nx::windows
{
    inline std::wstring wide(const char* text)
    {
        const char* from = text ? text : "";
        const int length = MultiByteToWideChar(CP_UTF8, 0, from, -1, nullptr, 0);
        if (length <= 0)
        {
            return std::wstring();
        }
        std::wstring out(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, from, -1, &out[0], length);
        out.resize(static_cast<size_t>(length) - 1);   // without the 0 at the end
        return out;
    }

    inline std::string narrow(const wchar_t* text)
    {
        const wchar_t* from = text ? text : L"";
        const int length = WideCharToMultiByte(CP_UTF8, 0, from, -1, nullptr, 0, nullptr, nullptr);
        if (length <= 0)
        {
            return std::string();
        }
        std::string out(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, from, -1, &out[0], length, nullptr, nullptr);
        out.resize(static_cast<size_t>(length) - 1);
        return out;
    }
}
