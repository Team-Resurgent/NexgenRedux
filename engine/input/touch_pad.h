#pragma once

// A pad on a touch screen, for games played with one where there is none: what is touched on it becomes pad 0's buttons
// and sticks, as a real pad's would be, and is taken from the touches (and the mouse a first finger makes) that the game
// sees. It shows once the screen is touched while no pad is connected; a pad connected, or a key pressed, hides it.

#include "base/types.h"
#include "platform/platform.h"

namespace nx
{
    // Which controls it has. Back and Start are in every layout but Off. Off at first, but Full on a phone, where there
    // is seldom a pad.
    enum class TouchLayout : u8
    {
        Off,
        Dpad,         // a d-pad, A and B
        Stick,        // the left stick, A, B, X and Y
        TwinSticks,   // both sticks and the shoulders
        Full,         // a d-pad, A, B, X, Y and the shoulders
        Count
    };

    class TouchPad
    {
    public:
        enum class Kind : u8 { Button, Dpad, Stick };
        struct Control
        {
            Kind kind = Kind::Button;
            Button button = Button::A;    // a stick: LeftStick or RightStick
            float x = 0, y = 0, radius = 0;
            float knobX = 0, knobY = 0;   // a stick: how far it is pushed, -1 to 1, y down; a d-pad: which way
            bool held = false;
            u32 finger = ~0u;             // a stick's or d-pad's, while it holds it
        };
        static constexpr u32 kMostControls = 12;

        void setLayout(TouchLayout layout);
        TouchLayout layout() const { return m_layout; }
        bool shown() const { return m_shown; }

        // Before the game sees it: pad 0 from the touches on the pad, and those touches taken away.
        void apply(InputState& state, float width, float height);

        const Control* controls() const { return m_controls; }
        u32 count() const { return m_count; }
        // The size everything is drawn at: the screen's shorter side.
        float unit() const { return m_unit; }

    private:
        void place(float width, float height);
        Control& add(Kind kind, Button button, float x, float y, float radius);

        TouchLayout m_layout = TouchLayout::Off;   // Full where the platform is a phone's
        Control m_controls[kMostControls];
        u32 m_count = 0;
        float m_width = 0, m_height = 0, m_unit = 0;
        bool m_touched = false, m_keyed = false, m_shown = false;
    };

    const char* touchPadLabel(Button b);
}
