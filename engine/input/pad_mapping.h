#pragma once

// Which of a gamepad's own buttons and axes is which: for pads that a system doesn't know as gamepads (a PlayStation
// pad on Windows, a joystick on Linux), as SDL's gamecontrollerdb.txt says, a line a pad:
//     030000004c050000c405000000000000,PS4 Controller,a:b1,b:b2,...,leftx:a0,lefty:a1,dpup:h0.1,...,platform:Windows
// Its first part names the pad (its bus, maker, product and version, as hex), its second what it is called; then each
// of the engine's buttons and sticks and where it comes from: bN a button, aN an axis (+aN or -aN half of one, aN~ turned
// over), hN.M a hat's direction (1 up, 2 right, 4 down, 8 left).
#include "base/types.h"
#include "platform/platform.h"

namespace nx
{
    // What a pad says, as it says it.
    struct RawPad
    {
        static constexpr u32 kButtons = 64, kAxes = 16, kHats = 4;
        bool buttons[kButtons] = {};
        float axes[kAxes] = {};   // -1 to 1
        u8 hats[kHats] = {};      // 1 up, 2 right, 4 down, 8 left
    };

    struct PadMapping
    {
        // Where each of the engine's comes from: kind 0 none, 1 button, 2 axis, 3 hat.
        struct Source
        {
            u8 kind = 0;
            u8 index = 0;
            u8 hatBits = 0;
            signed char half = 0;        // +1 or -1: only that half of the axis
            bool invert = false;
        };
        enum Target : u8
        {
            A, B, X, Y, Back, Start, LeftStick, RightStick, LeftShoulder, RightShoulder, Up, Down, Left, Right,
            LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger, Count
        };
        char guid[33] = {};
        char name[64] = {};
        Source from[Count];
    };

    // The name of the system these lines are for: "Windows", "Linux" or "Mac OS X"; lines for others are left out.
    const char* padPlatform();

    // One line of the database; false if it isn't one, or is for another system.
    bool parsePadMapping(const char* line, PadMapping& out);
    // Every line of a database; how many were taken. Later ones replace earlier ones for the same pad.
    u32 addPadMappings(const char* text);
    // The mapping for a pad, by its guid, or the same with its version left out; nullptr if there is none. The
    // engine's own are always there.
    const PadMapping* findPadMapping(const char* guid);
    // SDL's guid of a pad from its bus (3 for USB, 5 for Bluetooth), maker, product and version: 32 hex digits.
    void padGuid(u16 bus, u16 vendor, u16 product, u16 version, char (&out)[33]);
    // The pad as the engine knows it.
    Gamepad mapPad(const PadMapping& mapping, const RawPad& raw);
    // For a gamepad that nothing knows: the common layout, buttons 0 to 3 the four on the face.
    const PadMapping& genericPadMapping();
}
