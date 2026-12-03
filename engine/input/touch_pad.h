#pragma once

// A pad on a touch screen, for games played with one where there is none: what is touched on it becomes pad 0's buttons
// and sticks, as a real pad's would be, and is taken from the touches (and the mouse a first finger makes) that the game
// sees. Drawn on a touch device (a phone, or where code says so) on a screen that turns it on, while no pad is connected
// and keys aren't being used. On a touch device where a screen has no pad, a button for the engine's menu is drawn
// instead, so a screen played by touch can always be left.

#include "base/types.h"
#include "platform/platform.h"

namespace nx
{
    // Which controls it has. Back and Start are in every layout but Off. Off until a screen chooses.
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
        enum class Kind : u8 { Button, Dpad, Stick, Menu };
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
        // What each screen opened from now on starts with: Off until a game says otherwise.
        void setStartLayout(TouchLayout layout) { m_start = layout < TouchLayout::Count ? layout : TouchLayout::Off; }
        TouchLayout startLayout() const { return m_start; }
        bool shown() const { return m_shown; }
        // Whether the game is played on a touch screen: on a phone at first, elsewhere if code says so.
        void setTouchDevice(bool on) { m_touchDevice = on; }
        bool touchDevice() const { return m_touchDevice; }
        // With no pad drawn, a button in the top right corner that is Escape, to the engine's menu: a way out by touch.
        // A game with its own turns it off.
        void setMenuButton(bool on) { if (on != m_menuButton) { m_menuButton = on; m_width = 0; m_count = 0; } }
        bool menuButton() const { return m_menuButton; }
        bool menuShown() const { return m_menuShown; }
        // The player's choices, kept with the settings: how big it is (0.75 to 1.5 of how it starts), how much of it
        // shows (0.2 to 1), and whether the phone clicks under a thumb as a control is pressed or something is tapped.
        void setSize(float size);
        float size() const { return m_size; }
        void setOpacity(float opacity) { m_opacity = opacity < 0.2f ? 0.2f : opacity > 1 ? 1 : opacity; }
        float opacity() const { return m_opacity; }
        void setClicks(bool on) { m_clicks = on; }
        bool clicks() const { return m_clicks; }
        // A tap that should be felt: a control pressed, or (from elsewhere) something on the screen chosen by touch.
        void click() { m_clicked = m_clicked || (m_clicks && m_touchDevice && !m_padConnected && !m_keyed); }
        bool takeClick() { const bool was = m_clicked; m_clicked = false; return was; }

        // Before the game sees it: pad 0 from the touches on the pad, and those touches taken away.
        void apply(InputState& state, float width, float height);

        const Control* controls() const { return m_controls; }
        u32 count() const { return m_count; }
        // The size everything is drawn at: the screen's shorter side.
        float unit() const { return m_unit; }

    private:
        void place(float width, float height);
        Control& add(Kind kind, Button button, float x, float y, float radius);

        TouchLayout m_layout = TouchLayout::Off;
        TouchLayout m_start = TouchLayout::Off;
        Control m_controls[kMostControls];
        u32 m_count = 0;
        float m_width = 0, m_height = 0, m_unit = 0;
        float m_size = 1, m_opacity = 1;
        bool m_clicks = true, m_clicked = false, m_padConnected = false;
        bool m_touchDevice = false, m_keyed = false, m_shown = false, m_menuButton = true, m_menuShown = false;
    };

    const char* touchPadLabel(Button b);
}
