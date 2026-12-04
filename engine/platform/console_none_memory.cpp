#include "platform/console.h"

// Memory as a console maps it, where there is none to look at. The original Xbox has all of console.h, and the
// Xbox 360 its own (platform/xbox360/console_xbox360.cpp).
namespace nx
{
    u32 consolePeek(u32, u32) { return 0; }
    void consolePoke(u32, u32, u32) {}
    bool consoleReadable(u32, u32) { return false; }
    bool consoleWritable(u32, u32) { return false; }
    u32 consoleMapPhysical(u32, u32) { return 0; }
    void consoleUnmapPhysical(u32, u32) {}
    u32 consolePhysicalOf(u32) { return 0; }
}
