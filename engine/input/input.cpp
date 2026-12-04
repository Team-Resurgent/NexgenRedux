#include "input/input.h"
#include "base/endian.h"

#include <math.h>
#include <string.h>

namespace nx
{
    namespace
    {
        constexpr float kRepeatDelay = 0.40f;
        constexpr float kRepeatEvery = 0.12f;
        constexpr float kBackHold = 0.6f;
        constexpr float kStickAsButton = 0.5f;
        constexpr float kTriggerAsButton = 0.3f;

        const char* const kNames[] = { "up", "down", "left", "right", "accept", "cancel", "fire", "alternate", "menu" };
        static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<size_t>(Action::Count));

        const char* const kKeyNames[] = {
            "None", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
            "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "Up", "Down", "Left", "Right", "Space", "Enter", "Escape", "Tab", "Backspace", "Shift", "Control"
        };
        static_assert(sizeof(kKeyNames) / sizeof(kKeyNames[0]) == static_cast<size_t>(Key::Count));

        const char* const kButtonNames[] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Start", "Back", "Left stick", "Right stick", "A", "B", "X", "Y", "Left shoulder", "Right shoulder", "None" };
        static_assert(sizeof(kButtonNames) / sizeof(kButtonNames[0]) == static_cast<size_t>(Button::Count) + 1);

        // A recorded step's parts, little-endian, one after another: written from a step, or read into one.
        struct StepWriter
        {
            u8* at;
            void word(u32 v) { writeU32(at, v); at += 4; }
            void real(float v) { u32 bits; memcpy(&bits, &v, 4); word(bits); }
            void byte(u8 v) { *at++ = v; }
        };

        struct StepReader
        {
            const u8* at;
            void word(u32& v) { v = readU32(at); at += 4; }
            void real(float& v) { u32 bits; word(bits); memcpy(&v, &bits, 4); }
            void byte(u8& v) { v = *at++; }
        };

        // In the order the parts lie in a step, so that recordings made before, on a little-endian machine, still play.
        template <typename S, typename Io>
        void walkStep(S& s, Io& io)
        {
            for (auto& bits : s.keys)
            {
                io.word(bits);
            }
            io.real(s.mouseX);
            io.real(s.mouseY);
            io.real(s.wheel);
            io.real(s.wheelX);
            io.real(s.turnX);
            io.real(s.turnY);
            io.byte(s.buttons);
            io.byte(s.hasMouse);
            io.byte(s.touchCount);
            io.byte(s.typedCount);
            io.word(s.remote);
            for (auto& letter : s.typed)
            {
                io.word(letter);
            }
            for (auto& finger : s.touches)
            {
                io.word(finger.id);
                io.real(finger.x);
                io.real(finger.y);
            }
            for (auto& pad : s.pads)
            {
                io.word(pad.buttons);
                io.real(pad.leftX);
                io.real(pad.leftY);
                io.real(pad.rightX);
                io.real(pad.rightY);
                io.real(pad.leftTrigger);
                io.real(pad.rightTrigger);
                io.word(pad.connected);
            }
        }
    }

    const char* Input::keyName(Key key)
    {
        return kKeyNames[static_cast<size_t>(key)];
    }

    const char* Input::buttonName(Button button)
    {
        return kButtonNames[static_cast<size_t>(button)];
    }

    bool Input::parse(const char* name, Action& out)
    {
        for (size_t i = 0; i < kCount; i++)
        {
            if (strcmp(name, kNames[i]) == 0)
            {
                out = static_cast<Action>(i);
                return true;
            }
        }
        return false;
    }

    // --- Bindings ---

    void Input::resetBindings()
    {
        const auto set = [&](Action a, Key k1, Key k2, Button b1, Button b2)
        {
            Binding& b = m_bindings[index(a)];
            b.keys[0] = k1;
            b.keys[1] = k2;
            b.buttons[0] = b1;
            b.buttons[1] = b2;
        };
        set(Action::Up, Key::Up, Key::W, Button::Up, Button::Count);
        set(Action::Down, Key::Down, Key::S, Button::Down, Button::Count);
        set(Action::Left, Key::Left, Key::A, Button::Left, Button::Count);
        set(Action::Right, Key::Right, Key::D, Button::Right, Button::Count);
        set(Action::Accept, Key::Enter, Key::Space, Button::A, Button::Count);
        set(Action::Cancel, Key::Backspace, Key::None, Button::B, Button::Count);
        set(Action::Fire, Key::Space, Key::None, Button::A, Button::Count);
        set(Action::Alternate, Key::Shift, Key::None, Button::X, Button::Count);
        // So that the way out can't be lost, this one is never changed.
        set(Action::Menu, Key::Escape, Key::None, Button::Start, Button::Count);
    }

    void Input::listen(Action a)
    {
        if (a < Action::Menu)
        {
            m_listening = a;
            m_listenBefore = m_raw;
        }
    }

    void Input::listenUpdate(const InputState& state)
    {
        Binding& b = m_bindings[index(m_listening)];
        bool done = false;
        for (size_t k = 1; k < static_cast<size_t>(Key::Count) && !done; k++)
        {
            if (state.keys[k] && !m_listenBefore.keys[k])
            {
                done = true;
                if (static_cast<Key>(k) != Key::Escape)
                {
                    b.keys[0] = static_cast<Key>(k);
                    b.keys[1] = b.keys[1] == b.keys[0] ? Key::None : b.keys[1];
                }
            }
        }
        for (u32 p = 0; p < kMaxPads && !done; p++)
        {
            const u32 fresh = state.pads[p].buttons & ~m_listenBefore.pads[p].buttons;
            for (u32 i = 0; i < static_cast<u32>(Button::Count) && !done; i++)
            {
                if (fresh & (1u << i))
                {
                    done = true;
                    if (static_cast<Button>(i) != Button::Start && static_cast<Button>(i) != Button::Back)
                    {
                        b.buttons[0] = static_cast<Button>(i);
                    }
                }
            }
        }
        m_listenBefore = state;
        if (done)
        {
            m_listening = Action::Count;
        }
    }

    std::string Input::describeKeys(Action a) const
    {
        std::string text;
        for (const Key k : m_bindings[index(a)].keys)
        {
            if (k != Key::None)
            {
                text += text.empty() ? "" : ", ";
                text += keyName(k);
            }
        }
        return text.empty() ? "None" : text;
    }

    std::string Input::describeButtons(Action a) const
    {
        std::string text;
        for (const Button b : m_bindings[index(a)].buttons)
        {
            if (b != Button::Count)
            {
                text += text.empty() ? "" : ", ";
                text += buttonName(b);
            }
        }
        return text.empty() ? "None" : text;
    }

    std::string Input::saveBindings() const
    {
        std::string text;
        for (size_t a = 0; a < index(Action::Menu); a++)
        {
            const Binding& b = m_bindings[a];
            text += std::string(kNames[a]) + "=" + keyName(b.keys[0]) + "," + keyName(b.keys[1]) + "," + buttonName(b.buttons[0]) + "," + buttonName(b.buttons[1]) + ";";
        }
        return text;
    }

    void Input::loadBindings(const char* text)
    {
        const std::string all = text;
        size_t at = 0;
        while (at < all.size())
        {
            size_t end = all.find(';', at);
            end = end == std::string::npos ? all.size() : end;
            const std::string item = all.substr(at, end - at);
            at = end + 1;
            const size_t equals = item.find('=');
            Action a = Action::Menu;
            if (equals == std::string::npos || !parse(item.substr(0, equals).c_str(), a) || a == Action::Menu)
            {
                continue;
            }
            std::string parts[4];
            size_t from = equals + 1;
            u32 count = 0;
            while (count < 4 && from <= item.size())
            {
                size_t comma = item.find(',', from);
                comma = comma == std::string::npos ? item.size() : comma;
                parts[count++] = item.substr(from, comma - from);
                from = comma + 1;
            }
            if (count != 4)
            {
                continue;
            }
            Binding& b = m_bindings[index(a)];
            for (u32 i = 0; i < 2; i++)
            {
                for (size_t k = 0; k < static_cast<size_t>(Key::Count); k++)
                {
                    b.keys[i] = parts[i] == kKeyNames[k] ? static_cast<Key>(k) : b.keys[i];
                }
                for (size_t k = 0; k <= static_cast<size_t>(Button::Count); k++)
                {
                    b.buttons[i] = parts[2 + i] == kButtonNames[k] ? static_cast<Button>(k) : b.buttons[i];
                }
            }
        }
    }

    // --- Actions ---

    void Input::rumble(int pad, float heavy, float light, float seconds)
    {
        for (u32 i = 0; i < kMaxPads; i++)
        {
            if (pad < 0 || static_cast<u32>(pad) == i)
            {
                Rumble& r = m_rumble[i];
                r.heavy = heavy < 0 ? 0 : heavy > 1 ? 1 : heavy;
                r.light = light < 0 ? 0 : light > 1 ? 1 : light;
                r.left = seconds > 0 ? seconds : 0;
            }
        }
    }

    void Input::stopRumble()
    {
        rumble(-1, 0, 0, 0);
        rumbleTriggers(-1, 0, 0, 0);
    }

    void Input::rumbleTriggers(int pad, float left, float right, float seconds)
    {
        for (u32 i = 0; i < kMaxPads; i++)
        {
            if (pad < 0 || static_cast<u32>(pad) == i)
            {
                Rumble& r = m_rumble[i];
                r.triggerLeft = left < 0 ? 0 : left > 1 ? 1 : left;
                r.triggerRight = right < 0 ? 0 : right > 1 ? 1 : right;
                r.triggersFor = seconds > 0 ? seconds : 0;
            }
        }
    }

    bool Input::triggersChanged(u32 pad, float& left, float& right)
    {
        if (pad >= kMaxPads)
        {
            return false;
        }
        Rumble& r = m_rumble[pad];
        const bool on = m_rumbleOn && r.triggersFor > 0 && m_raw.pads[pad].connected;
        left = on ? r.triggerLeft : 0;
        right = on ? r.triggerRight : 0;
        if (left == r.sentTriggerLeft && right == r.sentTriggerRight)
        {
            return false;
        }
        r.sentTriggerLeft = left;
        r.sentTriggerRight = right;
        return true;
    }

    bool Input::rumbleChanged(u32 pad, float& heavy, float& light)
    {
        if (pad >= kMaxPads)
        {
            return false;
        }
        Rumble& r = m_rumble[pad];
        // On a touch device the first player's is the device's own, with a pad drawn on it or not.
        const bool there = m_raw.pads[pad].connected || (pad == 0 && m_touchPad.touchDevice());
        const bool on = m_rumbleOn && r.left > 0 && there;
        heavy = on ? r.heavy : 0;
        light = on ? r.light : 0;
        if (heavy == r.sentHeavy && light == r.sentLight)
        {
            return false;
        }
        r.sentHeavy = heavy;
        r.sentLight = light;
        return true;
    }

    Input::Step Input::stepOf(const InputState& state) const
    {
        Step s = {};   // all of it nought, the gaps between its parts too
        for (size_t k = 0; k < static_cast<size_t>(Key::Count); k++)
        {
            s.keys[k / 32] |= state.keys[k] ? 1u << (k % 32) : 0;
        }
        s.mouseX = state.mouseX;
        s.mouseY = state.mouseY;
        s.wheel = state.wheel - m_lastRecorded.wheel;
        s.wheelX = state.wheelX - m_lastRecorded.wheelX;
        s.turnX = state.turnX - m_lastRecorded.turnX;
        s.turnY = state.turnY - m_lastRecorded.turnY;
        for (u32 b = 0; b < InputState::kMouseButtons; b++)
        {
            s.buttons |= state.mouseButtons[b] ? 1u << b : 0;
        }
        s.hasMouse = state.hasMouse ? 1 : 0;
        s.remote = state.remote;
        s.touchCount = static_cast<u8>(state.touchCount);
        memcpy(s.touches, state.touches, sizeof(s.touches));
        const u32 typed = state.typedCount - m_lastRecorded.typedCount;
        for (u32 i = typed > 8 ? typed - 8 : 0; i < typed; i++)
        {
            s.typed[s.typedCount++] = state.typed[(m_lastRecorded.typedCount + i) % InputState::kTyped];
        }
        for (u32 p = 0; p < kMaxPads; p++)
        {
            const Gamepad& g = state.pads[p];
            s.pads[p] = { g.buttons, g.leftX, g.leftY, g.rightX, g.rightY, g.leftTrigger, g.rightTrigger, g.connected ? 1u : 0u };
        }
        return s;
    }

    // A step played back into what the devices say: the wheel, turns and typing on from where they are now.
    void Input::play(const Step& s, InputState& into) const
    {
        for (size_t k = 0; k < static_cast<size_t>(Key::Count); k++)
        {
            into.keys[k] = (s.keys[k / 32] >> (k % 32)) & 1u;
        }
        into.mouseX = s.mouseX;
        into.mouseY = s.mouseY;
        into.wheel = m_wheelSeen + s.wheel;
        into.wheelX = m_wheelSeenX + s.wheelX;
        into.turnX = m_turnSeenX + s.turnX;
        into.turnY = m_turnSeenY + s.turnY;
        for (u32 b = 0; b < InputState::kMouseButtons; b++)
        {
            into.mouseButtons[b] = (s.buttons >> b) & 1u;
        }
        into.hasMouse = s.hasMouse != 0;
        into.remote = s.remote;
        into.touchCount = s.touchCount < InputState::kTouches ? s.touchCount : InputState::kTouches;
        memcpy(into.touches, s.touches, sizeof(into.touches));
        into.typedCount = m_typedSeen;
        for (u32 i = 0; i < s.typedCount && i < 8; i++)
        {
            into.type(s.typed[i]);
        }
        for (u32 p = 0; p < kMaxPads; p++)
        {
            Gamepad& g = into.pads[p];
            g.buttons = s.pads[p].buttons;
            g.leftX = s.pads[p].leftX;
            g.leftY = s.pads[p].leftY;
            g.rightX = s.pads[p].rightX;
            g.rightY = s.pads[p].rightY;
            g.leftTrigger = s.pads[p].leftTrigger;
            g.rightTrigger = s.pads[p].rightTrigger;
            g.connected = s.pads[p].connected != 0;
        }
    }

    static const char kRecording[8] = { 'N', 'X', 'I', 'N', 'P', 'U', 'T', '1' };

    std::string Input::stopRecording()
    {
        m_recording = false;
        std::string out(kRecording, sizeof(kRecording));
        u8 size[4];
        writeU32(size, static_cast<u32>(kStepBytes));
        out.append(reinterpret_cast<const char*>(size), sizeof(size));
        out += m_recorded;
        m_recorded.clear();
        return out;
    }

    bool Input::replay(const std::string& bytes)
    {
        if (bytes.size() < sizeof(kRecording) + 4 || memcmp(bytes.data(), kRecording, sizeof(kRecording)) != 0)
        {
            return false;
        }
        const u32 size = readU32(reinterpret_cast<const u8*>(bytes.data()) + sizeof(kRecording));
        if (size != kStepBytes || (bytes.size() - sizeof(kRecording) - 4) % size != 0)
        {
            return false;
        }
        m_replay = bytes.substr(sizeof(kRecording) + 4);
        m_replayAt = 0;
        m_recording = false;
        return true;
    }

    void Input::update(const InputState& live, float dt)
    {
        // A recording replayed: every device as it was then, whatever they do now. Pads' names stay as they are.
        const InputState* source = &live;
        if (m_replayAt + kStepBytes <= m_replay.size())
        {
            Step s = {};
            StepReader reader = { reinterpret_cast<const u8*>(m_replay.data()) + m_replayAt };
            walkStep(s, reader);
            m_replayAt += kStepBytes;
            m_replayed = live;
            play(s, m_replayed);
            source = &m_replayed;
        }
        else if (!m_replay.empty())
        {
            stopReplaying();
        }
        if (m_recording)
        {
            if (m_recorded.empty())
            {
                m_lastRecorded = m_lastGiven;
            }
            const Step s = stepOf(*source);
            u8 kept[kStepBytes];
            StepWriter writer = { kept };
            walkStep(s, writer);
            m_recorded.append(reinterpret_cast<const char*>(kept), kStepBytes);
            m_lastRecorded = *source;
        }
        m_lastGiven = *source;
        const InputState& given = *source;
        for (Rumble& r : m_rumble)
        {
            r.left = r.left > dt ? r.left - dt : 0;
            r.triggersFor = r.triggersFor > dt ? r.triggersFor - dt : 0;
        }
        m_touchesWere = m_raw.touchCount;
        for (u32 i = 0; i < m_raw.touchCount; i++)
        {
            m_touchWas[i] = m_raw.touches[i].id;
        }
        // The stick moves a pointer, if it is to: faster the further it is pushed. A mouse that moves takes over.
        InputState state = given;
        m_touchPad.apply(state, m_screenWidth, m_screenHeight);
        m_stickPointing = false;
        if (m_pointerX < 0)
        {
            m_pointerX = m_screenWidth * 0.5f;
            m_pointerY = m_screenHeight * 0.5f;
        }
        const bool mouseMoved = given.hasMouse && (given.mouseX != m_mouseWasX || given.mouseY != m_mouseWasY);
        m_mouseWasX = given.mouseX;
        m_mouseWasY = given.mouseY;
        if (mouseMoved)
        {
            m_pointerX = given.mouseX;
            m_pointerY = given.mouseY;
        }
        for (Gamepad& pad : state.pads)
        {
            if (!m_stickPointer || !m_wantsPointer || !pad.connected)
            {
                continue;
            }
            const float push = sqrtf(pad.leftX * pad.leftX + pad.leftY * pad.leftY);
            const float speed = m_screenHeight * (0.25f + 1.6f * push * push);
            m_pointerX = fminf(fmaxf(m_pointerX + pad.leftX * speed * dt, 0), m_screenWidth - 1);
            m_pointerY = fminf(fmaxf(m_pointerY - pad.leftY * speed * dt, 0), m_screenHeight - 1);
            state.mouseX = m_pointerX;
            state.mouseY = m_pointerY;
            state.mouseButtons[0] = state.mouseButtons[0] || pad.down(Button::A);
            state.hasMouse = true;
            pad.buttons &= ~(1u << static_cast<u32>(Button::A));
            pad.leftX = pad.leftY = 0;
            m_stickPointing = true;
        }
        m_typedCount = 0;
        const InputState& from = m_simulatedTyping ? m_raw : state;
        const u32 fresh = from.typedCount - m_typedSeen;
        for (u32 i = fresh > InputState::kTyped ? fresh - InputState::kTyped : 0; i < fresh; i++)
        {
            m_typed[m_typedCount++] = from.typed[(m_typedSeen + i) % InputState::kTyped];
        }
        m_typedSeen = state.typedCount;
        m_simulatedTyping = false;
        m_wheel = state.wheel - m_wheelSeen;
        m_wheelSeen = state.wheel;
        m_wheelX = state.wheelX - m_wheelSeenX;
        m_wheelSeenX = state.wheelX;
        m_turnX = state.turnX - m_turnSeenX;
        m_turnY = state.turnY - m_turnSeenY;
        m_turnSeenX = state.turnX;
        m_turnSeenY = state.turnY;
        memcpy(m_keysWere, m_raw.keys, sizeof(m_keysWere));
        memcpy(m_buttonsWere, m_raw.mouseButtons, sizeof(m_buttonsWere));
        m_raw = state;
        gestures(state, dt);
        if (listening())
        {
            listenUpdate(state);
            consume();
            // Whatever was pressed to choose the binding isn't also an action.
            for (size_t i = 0; i < kCount; i++)
            {
                m_blocked[i] = true;
            }
        }

        bool now[kCount] = {};
        const auto set = [&](Action a, bool down) { now[index(a)] = now[index(a)] || down; };
        bool keys[kCount] = {};
        for (size_t a = 0; a < kCount; a++)
        {
            for (const Key k : m_bindings[a].keys)
            {
                const bool counts = !m_typing || static_cast<Action>(a) == Action::Menu;
                keys[a] = keys[a] || (counts && k != Key::None && state.keys[static_cast<size_t>(k)]);
            }
            now[a] = keys[a];
        }
        set(Action::Fire, state.mouseButtons[0]);

        Vec2 move(static_cast<float>(keys[index(Action::Right)]) - static_cast<float>(keys[index(Action::Left)]),
            static_cast<float>(keys[index(Action::Down)]) - static_cast<float>(keys[index(Action::Up)]));

        bool anyKey = false;
        for (bool k : state.keys)
        {
            anyKey = anyKey || k;
        }
        bool anyPad = false;
        bool connected = false;
        bool back = false;
        for (const Gamepad& pad : state.pads)
        {
            if (!pad.connected)
            {
                continue;
            }
            connected = true;
            bool buttons[kCount] = {};
            for (size_t a = 0; a < kCount; a++)
            {
                for (const Button b : m_bindings[a].buttons)
                {
                    buttons[a] = buttons[a] || (b != Button::Count && pad.down(b));
                }
                now[a] = now[a] || buttons[a];
            }
            set(Action::Up, pad.leftY > kStickAsButton);
            set(Action::Down, pad.leftY < -kStickAsButton);
            set(Action::Left, pad.leftX < -kStickAsButton);
            set(Action::Right, pad.leftX > kStickAsButton);
            set(Action::Fire, pad.rightTrigger > kTriggerAsButton);
            set(Action::Alternate, pad.leftTrigger > kTriggerAsButton);
            back = back || pad.down(Button::Back);
            move.x += pad.leftX + static_cast<float>(buttons[index(Action::Right)]) - static_cast<float>(buttons[index(Action::Left)]);
            move.y += -pad.leftY + static_cast<float>(buttons[index(Action::Down)]) - static_cast<float>(buttons[index(Action::Up)]);
            anyPad = anyPad || pad.buttons != 0 || pad.leftX != 0 || pad.leftY != 0;
        }

        // The DVD remote: its arrows move, Select accepts, Back cancels, and Menu or Title is the menu.
        if (state.remote)
        {
            const u32 r = state.remote;
            set(Action::Up, r == 166);
            set(Action::Down, r == 167);
            set(Action::Left, r == 169);
            set(Action::Right, r == 168);
            set(Action::Accept, r == 11);
            set(Action::Cancel, r == 216);
            set(Action::Menu, r == 247 || r == 229);
            move.x += static_cast<float>(r == 168) - static_cast<float>(r == 169);
            move.y += static_cast<float>(r == 167) - static_cast<float>(r == 166);
            anyPad = true;
        }

        // A short press of Back belongs to the screen; holding it always reaches the menu.
        m_backHeldFor = back ? m_backHeldFor + dt : 0;
        set(Action::Menu, m_backHeldFor >= kBackHold);

        move.x += static_cast<float>(m_simulated[index(Action::Right)]) - static_cast<float>(m_simulated[index(Action::Left)]);
        move.y += static_cast<float>(m_simulated[index(Action::Down)]) - static_cast<float>(m_simulated[index(Action::Up)]);
        for (size_t i = 0; i < kCount; i++)
        {
            now[i] = now[i] || m_simulated[i];
            m_simulated[i] = false;

            m_blocked[i] = m_blocked[i] && (now[i] || listening());
            m_before[i] = m_held[i];
            m_held[i] = now[i] && !m_blocked[i];

            m_repeat[i] = m_held[i] && !m_before[i];
            if (m_held[i])
            {
                const float until = m_heldFor[i];
                m_heldFor[i] += dt;
                if (m_heldFor[i] >= kRepeatDelay && floorf((m_heldFor[i] - kRepeatDelay) / kRepeatEvery) != floorf((until - kRepeatDelay) / kRepeatEvery))
                {
                    m_repeat[i] = true;
                }
            }
            else
            {
                m_heldFor[i] = 0;
            }
        }

        const float length = sqrtf(move.dot(move));
        m_move = length > 1 ? move / length : move;
        // Until something is pressed, a gamepad is more likely than not.
        m_usedKeys = m_usedKeys || anyKey || state.mouseButtons[0];
        m_usingPad = anyPad || (!m_usedKeys && connected) || (m_usingPad && !anyKey && !state.mouseButtons[0]);
    }

    // Taps, swipes, long presses, and two fingers pinching, twisting and moving, from where fingers are now and were.
    void Input::gestures(const InputState& now, float dt)
    {
        m_tapped = m_doubleTapped = m_longPressed = false;
        m_swipe = m_pan = {};
        m_pinch = 1;
        m_twist = 0;
        m_sinceTap += dt;
        constexpr float kStill = 16, kQuick = 0.3f, kLong = 0.6f, kSwipe = 80, kAgain = 0.35f;
        const auto find = [&](u32 id) -> const InputState::Touch*
        {
            for (u32 i = 0; i < now.touchCount; i++)
            {
                if (now.touches[i].id == id)
                {
                    return &now.touches[i];
                }
            }
            return nullptr;
        };
        // Two fingers, both down then and now: how they moved apart, round and along.
        if (now.touchCount == 2 && m_fingerCount == 2)
        {
            const InputState::Touch* a = find(m_fingers[0].id);
            const InputState::Touch* b = find(m_fingers[1].id);
            if (a && b)
            {
                const float wasX = m_fingers[1].x - m_fingers[0].x, wasY = m_fingers[1].y - m_fingers[0].y;
                const float isX = b->x - a->x, isY = b->y - a->y;
                const float was = sqrtf(wasX * wasX + wasY * wasY), is = sqrtf(isX * isX + isY * isY);
                m_pinch = was > 1 ? is / was : 1;
                float turn = (atan2f(isY, isX) - atan2f(wasY, wasX)) * 57.2958f;
                turn = turn > 180 ? turn - 360 : turn < -180 ? turn + 360 : turn;
                m_twist = turn;
                m_pan = { (a->x + b->x - m_fingers[0].x - m_fingers[1].x) * 0.5f, (a->y + b->y - m_fingers[0].y - m_fingers[1].y) * 0.5f };
            }
        }
        // Fingers let go: a tap, or a swipe, of one that was alone.
        for (u32 k = 0; k < m_fingerCount;)
        {
            const Finger& f = m_fingers[k];
            if (find(f.id))
            {
                k++;
                continue;
            }
            const float dx = f.x - f.startX, dy = f.y - f.startY;
            const float far = sqrtf(dx * dx + dy * dy);
            if (f.alone && f.time < kQuick && f.far < kStill && !f.held)
            {
                const float ax = f.x - m_lastTap.x, ay = f.y - m_lastTap.y;
                m_doubleTapped = m_sinceTap < kAgain && ax * ax + ay * ay < 40 * 40;
                m_tapped = true;
                m_tapAt = { f.x, f.y };
                m_lastTap = m_tapAt;
                m_sinceTap = m_doubleTapped ? 1e6f : 0;
            }
            else if (f.alone && f.time < kLong && far > kSwipe)
            {
                m_swipe = { dx, dy };
            }
            m_fingers[k] = m_fingers[--m_fingerCount];
        }
        // Fingers down: on, or new; held still long enough, a long press, once.
        for (u32 i = 0; i < now.touchCount; i++)
        {
            const InputState::Touch& t = now.touches[i];
            Finger* f = nullptr;
            for (u32 k = 0; k < m_fingerCount; k++)
            {
                f = m_fingers[k].id == t.id ? &m_fingers[k] : f;
            }
            if (f == nullptr)
            {
                if (m_fingerCount == InputState::kTouches)
                {
                    continue;
                }
                for (u32 k = 0; k < m_fingerCount; k++)
                {
                    m_fingers[k].alone = false;
                }
                f = &m_fingers[m_fingerCount++];
                *f = {};
                f->id = t.id;
                f->startX = f->x = t.x;
                f->startY = f->y = t.y;
                f->alone = m_fingerCount == 1;
                continue;
            }
            f->x = t.x;
            f->y = t.y;
            f->time += dt;
            const float dx = t.x - f->startX, dy = t.y - f->startY;
            f->far = fmaxf(f->far, sqrtf(dx * dx + dy * dy));
            if (!f->held && f->alone && f->time >= kLong && f->far < kStill)
            {
                f->held = true;
                m_longPressed = true;
                m_tapAt = { t.x, t.y };
            }
        }
    }

    void Input::consume()
    {
        for (size_t i = 0; i < kCount; i++)
        {
            m_blocked[i] = m_blocked[i] || m_held[i];
            m_held[i] = m_before[i] = m_repeat[i] = false;
            m_heldFor[i] = 0;
        }
        m_backHeldFor = 0;
    }
}
