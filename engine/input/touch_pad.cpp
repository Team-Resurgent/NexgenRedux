#include "input/touch_pad.h"

#include <math.h>

namespace nx
{
    void TouchPad::setLayout(TouchLayout layout)
    {
        if (layout < TouchLayout::Count && layout != m_layout)
        {
            m_layout = layout;
            m_width = 0;   // placed again
            m_count = 0;
        }
    }

    void TouchPad::setSize(float size)
    {
        size = size < 0.75f ? 0.75f : size > 1.5f ? 1.5f : size;
        if (size != m_size)
        {
            m_size = size;
            m_width = 0;   // placed again
            m_count = 0;
        }
    }

    TouchPad::Control& TouchPad::add(Kind kind, Button button, float x, float y, float radius)
    {
        Control& c = m_controls[m_count++];
        c = Control();
        c.kind = kind;
        c.button = button;
        c.x = x;
        c.y = y;
        c.radius = radius;
        return c;
    }

    // Thumbs' places: a cluster low on each side, the shoulders over them, Back and Start low in the middle. All in
    // parts of the shorter side, so they are the same size to a thumb on any screen held either way.
    void TouchPad::place(float width, float height)
    {
        m_width = width;
        m_height = height;
        m_unit = (width < height ? width : height) * m_size;
        m_count = 0;
        if (m_layout == TouchLayout::Off)
        {
            if (m_menuButton)
            {
                add(Kind::Menu, Button::Start, width - 0.075f * m_unit, 0.075f * m_unit, 0.045f * m_unit);
            }
            return;
        }
        const float u = m_unit;
        const float big = 0.14f * u, button = 0.058f * u, gap = 0.092f * u;
        const float leftX = 0.25f * u, rightX = width - 0.25f * u, y = height - 0.27f * u;
        const bool dpad = m_layout == TouchLayout::Dpad || m_layout == TouchLayout::Full;
        add(dpad ? Kind::Dpad : Kind::Stick, Button::LeftStick, leftX, y, big);
        if (m_layout == TouchLayout::TwinSticks)
        {
            add(Kind::Stick, Button::RightStick, rightX, y, big);
        }
        else if (m_layout == TouchLayout::Dpad)
        {
            add(Kind::Button, Button::A, rightX - 0.06f * u, y + 0.04f * u, 0.07f * u);
            add(Kind::Button, Button::B, rightX + 0.08f * u, y - 0.06f * u, 0.07f * u);
        }
        else
        {
            add(Kind::Button, Button::A, rightX, y + gap, button);
            add(Kind::Button, Button::B, rightX + gap, y, button);
            add(Kind::Button, Button::X, rightX - gap, y, button);
            add(Kind::Button, Button::Y, rightX, y - gap, button);
        }
        if (m_layout == TouchLayout::TwinSticks || m_layout == TouchLayout::Full)
        {
            add(Kind::Button, Button::LeftShoulder, leftX, y - big - 0.12f * u, 0.055f * u);
            add(Kind::Button, Button::RightShoulder, rightX, y - big - 0.12f * u, 0.055f * u);
        }
        add(Kind::Button, Button::Back, width * 0.5f - 0.09f * u, height - 0.07f * u, 0.042f * u);
        add(Kind::Button, Button::Start, width * 0.5f + 0.09f * u, height - 0.07f * u, 0.042f * u);
    }

    void TouchPad::apply(InputState& state, float width, float height)
    {
        // Shown only where it is wanted: a touch device, with no pad there and no keys in use (until touched again).
        // Escape is the phone's Back.
        bool pad = false;
        for (const Gamepad& p : state.pads)
        {
            pad = pad || p.connected;
        }
        m_padConnected = pad;
        bool keys = false;
        for (size_t k = 0; k < static_cast<size_t>(Key::Count); k++)
        {
            keys = keys || (state.keys[k] && k != static_cast<size_t>(Key::Escape));
        }
        if (state.touchCount)
        {
            m_keyed = false;
        }
        else if (keys)
        {
            m_keyed = true;
        }
        const bool wanted = m_touchDevice && !m_keyed && !pad && width > 0 && height > 0;
        m_shown = wanted && m_layout != TouchLayout::Off;
        m_menuShown = wanted && m_layout == TouchLayout::Off && m_menuButton;
        if (!m_shown && !m_menuShown)
        {
            return;
        }
        if (width != m_width || height != m_height || m_count == 0)
        {
            place(width, height);
        }

        // Pad 0, only where a pad is drawn: the menu button alone is Escape.
        Gamepad none;
        Gamepad& out = m_shown ? state.pads[0] : none;
        if (m_shown)
        {
            out = Gamepad();
            out.connected = true;
            state.namePad(0, "On-screen pad");
        }
        bool taken[InputState::kTouches] = {};
        for (u32 c = 0; c < m_count; c++)
        {
            Control& control = m_controls[c];
            const bool was = control.held;
            const float wasX = control.knobX, wasY = control.knobY;
            control.held = false;
            control.knobX = control.knobY = 0;
            if (control.kind == Kind::Button)
            {
                // Held by any finger on it, or near it: a thumb rolls from one to the next.
                for (u32 t = 0; t < state.touchCount; t++)
                {
                    const float dx = state.touches[t].x - control.x, dy = state.touches[t].y - control.y;
                    const float reach = control.radius * 1.25f;
                    if (dx * dx + dy * dy <= reach * reach)
                    {
                        control.held = true;
                        taken[t] = true;
                    }
                }
                if (control.held)
                {
                    out.buttons |= 1u << static_cast<u32>(control.button);
                    if (!was)
                    {
                        click();
                    }
                }
                continue;
            }
            if (control.kind == Kind::Menu)
            {
                for (u32 t = 0; t < state.touchCount; t++)
                {
                    const float dx = state.touches[t].x - control.x, dy = state.touches[t].y - control.y;
                    const float reach = control.radius * 1.4f;
                    if (dx * dx + dy * dy <= reach * reach)
                    {
                        control.held = true;
                        taken[t] = true;
                    }
                }
                state.keys[static_cast<size_t>(Key::Escape)] = state.keys[static_cast<size_t>(Key::Escape)] || control.held;
                if (control.held && !was)
                {
                    click();
                }
                continue;
            }
            // A stick or d-pad: the finger that came down on it keeps it, wherever it goes, until it is lifted.
            int at = -1;
            for (u32 t = 0; t < state.touchCount; t++)
            {
                if (state.touches[t].id == control.finger)
                {
                    at = static_cast<int>(t);
                }
            }
            if (at < 0)
            {
                control.finger = ~0u;
                for (u32 t = 0; t < state.touchCount && at < 0; t++)
                {
                    const float dx = state.touches[t].x - control.x, dy = state.touches[t].y - control.y;
                    const float reach = control.radius * 1.4f;
                    if (!taken[t] && dx * dx + dy * dy <= reach * reach)
                    {
                        at = static_cast<int>(t);
                        control.finger = state.touches[t].id;
                    }
                }
            }
            if (at < 0)
            {
                continue;
            }
            taken[at] = true;
            control.held = true;
            float x = (state.touches[at].x - control.x) / control.radius, y = (state.touches[at].y - control.y) / control.radius;
            const float length = sqrtf(x * x + y * y);
            if (length > 1)
            {
                x /= length;
                y /= length;
            }
            if (control.kind == Kind::Stick)
            {
                const float rest = length < 0.12f ? 0.0f : 1.0f;   // a thumb never rests at the very middle
                control.knobX = x * rest;
                control.knobY = y * rest;
                if (control.button == Button::LeftStick)
                {
                    out.leftX = control.knobX;
                    out.leftY = -control.knobY;
                }
                else
                {
                    out.rightX = control.knobX;
                    out.rightY = -control.knobY;
                }
            }
            else if (length > 0.3f)
            {
                // Eight ways: a diagonal holds two.
                const float k = 0.38f * (length < 1 ? length : 1);
                control.knobX = x > k ? 1.0f : x < -k ? -1.0f : 0.0f;
                control.knobY = y > k ? 1.0f : y < -k ? -1.0f : 0.0f;
                if ((control.knobX != 0 || control.knobY != 0) && (control.knobX != wasX || control.knobY != wasY))
                {
                    click();   // each new way the d-pad is pushed, as a real one clicks
                }
                out.buttons |= (control.knobX > 0 ? 1u << static_cast<u32>(Button::Right) : 0) | (control.knobX < 0 ? 1u << static_cast<u32>(Button::Left) : 0) |
                               (control.knobY > 0 ? 1u << static_cast<u32>(Button::Down) : 0) | (control.knobY < 0 ? 1u << static_cast<u32>(Button::Up) : 0);
            }
        }

        // The touches it took are its own, and so is the mouse a finger on it makes.
        u32 kept = 0;
        for (u32 t = 0; t < state.touchCount; t++)
        {
            if (!taken[t])
            {
                state.touches[kept++] = state.touches[t];
                continue;
            }
            if (fabsf(state.touches[t].x - state.mouseX) < 1 && fabsf(state.touches[t].y - state.mouseY) < 1)
            {
                state.mouseButtons[0] = false;
            }
        }
        state.touchCount = kept;
    }

    const char* touchPadLabel(Button b)
    {
        switch (b)
        {
        case Button::A: return "A";
        case Button::B: return "B";
        case Button::X: return "X";
        case Button::Y: return "Y";
        case Button::LeftShoulder: return "LB";
        case Button::RightShoulder: return "RB";
        case Button::Back: return "Back";
        case Button::Start: return "Start";
        default: return "";
        }
    }
}
