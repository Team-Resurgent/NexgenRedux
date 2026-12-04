#pragma once

#include "base/math.h"
#include "platform/platform.h"
#include "input/touch_pad.h"

#include <string>

namespace nx
{
    // Things a player can do, whatever device they do it with.
    enum class Action : u8
    {
        Up, Down, Left, Right,
        Accept,   // A, Enter, Space
        Cancel,   // B, Backspace
        Fire,     // A, right trigger, Space, left mouse button
        Alternate,  // X, left trigger, Shift
        Menu,     // Start, Escape, or holding Back: always opens the engine's menu
        Count
    };

    // The original Xbox's DVD remote: each button's name and the code it sends.
    struct RemoteButton
    {
        const char* name;
        u32 code;
    };
    inline constexpr RemoteButton kRemoteButtons[] = {
        { "up", 166 }, { "down", 167 }, { "left", 169 }, { "right", 168 }, { "select", 11 }, { "back", 216 },
        { "menu", 247 }, { "title", 229 }, { "info", 195 }, { "display", 213 },
        { "play", 234 }, { "pause", 230 }, { "stop", 224 }, { "reverse", 226 }, { "forward", 227 },
        { "skip back", 221 }, { "skip on", 223 },
        { "0", 207 }, { "1", 206 }, { "2", 205 }, { "3", 204 }, { "4", 203 }, { "5", 202 }, { "6", 201 }, { "7", 200 },
        { "8", 199 }, { "9", 198 },
    };

    // Turns raw devices into actions, with press and release edges and menu repeat. Every action but
    // Menu can be given other keys and buttons.
    class Input
    {
    public:
        Input() { resetBindings(); }

        // Once per update step.
        void update(const InputState& state, float dt);

        // A pointer the left stick moves, and A clicks with, as a mouse would: where the player chose it (it is
        // kept with the settings), on screens that want a pointer. The stick and A then do nothing else. A mouse
        // that moves takes it over.
        void setStickPointer(bool on) { m_stickPointer = on; }
        bool stickPointer() const { return m_stickPointer; }
        void setWantsPointer(bool on) { m_wantsPointer = on; }
        bool wantsPointer() const { return m_wantsPointer; }
        // Whether the stick is moving a pointer now.
        bool stickPointing() const { return m_stickPointing; }
        // The size of the screen in pixels, which the pointer stays on.
        void setScreen(float width, float height) { m_screenWidth = width; m_screenHeight = height; }

        bool held(Action a) const { return m_held[index(a)]; }
        bool pressed(Action a) const { return m_held[index(a)] && !m_before[index(a)]; }
        bool released(Action a) const { return !m_held[index(a)] && m_before[index(a)]; }
        // pressed(), and then again at intervals while held: for moving through a list.
        bool repeated(Action a) const { return m_repeat[index(a)]; }

        // Directions from keys, d-pad and left stick. x right, y down; never longer than 1.
        Vec2 move() const { return m_move; }

        const InputState& raw() const { return m_raw; }
        // Whether a finger came down in this step: it wasn't down in the last.
        bool touchStarted(u32 i) const
        {
            if (i >= m_raw.touchCount)
            {
                return false;
            }
            for (u32 k = 0; k < m_touchesWere; k++)
            {
                if (m_touchWas[k] == m_raw.touches[i].id)
                {
                    return false;
                }
            }
            return true;
        }

        // The last device used, so prompts can match it.
        bool usingPad() const { return m_usingPad; }
        // The pad on a touch screen, where there is no other.
        TouchPad& touchPad() { return m_touchPad; }
        const TouchPad& touchPad() const { return m_touchPad; }

        // Forgets what is held, so a button that opened a screen doesn't also act in it.
        // Each action counts again once it has been let go.
        void consume();
        // As above, but only one.
        void consume(Action a) { m_blocked[index(a)] = true; m_held[index(a)] = m_before[index(a)] = m_repeat[index(a)] = false; }

        // Characters from a keyboard in this step. Backspace is 8, Enter 13.
        u32 typedCount() const { return m_typedCount; }
        u32 typed(u32 i) const { return m_typed[i]; }
        // How far the wheel turned in this step, and how far it was tilted or a pad swiped across.
        float wheel() const { return m_wheel; }
        float wheelAcross() const { return m_wheelX; }

        // A key or mouse button that went down, or up, in this step. Keys don't count while someone is typing.
        bool keyPressed(Key k) const { return !m_typing && m_raw.keys[static_cast<size_t>(k)] && !m_keysWere[static_cast<size_t>(k)]; }
        bool keyReleased(Key k) const { return !m_typing && !m_raw.keys[static_cast<size_t>(k)] && m_keysWere[static_cast<size_t>(k)]; }
        bool mousePressed(u32 b) const { return b < InputState::kMouseButtons && m_raw.mouseButtons[b] && !m_buttonsWere[b]; }
        bool mouseReleased(u32 b) const { return b < InputState::kMouseButtons && !m_raw.mouseButtons[b] && m_buttonsWere[b]; }

        // --- Gestures on a touch screen, in this step, in pixels ---

        // A finger down and up again quickly where it went down: where. Twice in a moment there, a double tap.
        bool tapped() const { return m_tapped; }
        bool doubleTapped() const { return m_doubleTapped; }
        Vec2 tapPlace() const { return m_tapAt; }
        // A finger held still for a while, once: where.
        bool longPressed() const { return m_longPressed; }
        // A finger moved quickly a long way and let go: which way, and how far; nothing if not.
        Vec2 swiped() const { return m_swipe; }
        // Two fingers: how much further apart they are than they were (1 the same), how far they turned, in degrees,
        // and how far the point between them moved.
        float pinch() const { return m_pinch; }
        float twist() const { return m_twist; }
        Vec2 twoFingerMove() const { return m_pan; }

        // --- Recording and replaying ---

        // What every device does from now on, step by step, until it is stopped.
        void record() { m_recorded.clear(); m_recording = true; m_lastRecorded = {}; }
        bool recording() const { return m_recording; }
        // Stopped, as bytes to keep; replayed later as every device doing just that, step by step, whatever they do.
        std::string stopRecording();
        bool replay(const std::string& bytes);
        bool replaying() const { return m_replayAt < m_replay.size(); }
        void stopReplaying() { m_replay.clear(); m_replayAt = 0; }
        // How far the mouse moved in this step, in pixels.
        float turnX() const { return m_turnX; }
        float turnY() const { return m_turnY; }
        // While someone is typing, keys aren't actions, but for the way to the menu.
        void setTyping(bool typing) { m_typing = typing; }
        bool typing() const { return m_typing; }
        // For tests and unattended runs.
        void simulateTyping(u32 code) { m_raw.type(code); m_simulatedTyping = true; }

        // --- Bindings ---

        // The next key or button pressed becomes the action's first for that kind of device. Escape
        // or Start calls it off.
        void listen(Action a);
        bool listening() const { return m_listening != Action::Count; }
        void resetBindings();
        std::string describeKeys(Action a) const;
        std::string describeButtons(Action a) const;
        // As text, for saving. Anything unreadable in it is left as it was.
        std::string saveBindings() const;
        void loadBindings(const char* text);

        // For tests and unattended runs: holds an action for the next update.
        void simulate(Action a) { m_simulated[index(a)] = true; }

        // --- Rumble ---

        // A pad's two motors, 0 to 1, for so many seconds: the heavy one on the left, the light one on the right. A pad
        // of -1 is every pad. Each request for a pad replaces the last.
        void rumble(int pad, float heavy, float light, float seconds);
        void stopRumble();
        // The player's choice; nothing rumbles without it.
        void setRumbleOn(bool on) { m_rumbleOn = on; }
        bool rumbleOn() const { return m_rumbleOn; }
        // What a pad's motors should be doing now, for the platform to do: true when that has changed since it was
        // last asked.
        bool rumbleChanged(u32 pad, float& heavy, float& light);
        // The triggers' own motors, the same way: 0 to 1, left and right, for so many seconds; and what they should be now.
        void rumbleTriggers(int pad, float left, float right, float seconds);
        bool triggersChanged(u32 pad, float& left, float& right);

        static bool parse(const char* name, Action& out);
        static const char* keyName(Key key);
        static const char* buttonName(Button button);

    private:
        static constexpr size_t kCount = static_cast<size_t>(Action::Count);
        static size_t index(Action a) { return static_cast<size_t>(a); }

        struct Binding
        {
            Key keys[2] = { Key::None, Key::None };
            Button buttons[2] = { Button::Count, Button::Count };
        };

        void listenUpdate(const InputState& state);

        Binding m_bindings[kCount];
        Action m_listening = Action::Count;
        InputState m_listenBefore;
        bool m_held[kCount] = {};
        bool m_before[kCount] = {};
        bool m_repeat[kCount] = {};
        bool m_blocked[kCount] = {};
        bool m_simulated[kCount] = {};
        struct Rumble
        {
            float heavy = 0, light = 0, left = 0;
            float sentHeavy = 0, sentLight = 0;
            float triggerLeft = 0, triggerRight = 0, triggersFor = 0;
            float sentTriggerLeft = 0, sentTriggerRight = 0;
        };
        Rumble m_rumble[kMaxPads];
        bool m_rumbleOn = true;
        float m_heldFor[kCount] = {};
        float m_backHeldFor = 0;
        Vec2 m_move;
        InputState m_raw;
        u32 m_touchWas[InputState::kTouches] = {};   // the fingers down in the step before
        u32 m_touchesWere = 0;
        bool m_stickPointer = false, m_wantsPointer = false, m_stickPointing = false;
        float m_pointerX = -1, m_pointerY = -1, m_screenWidth = 1280, m_screenHeight = 720, m_mouseWasX = -1, m_mouseWasY = -1;
        bool m_usingPad = false;
        TouchPad m_touchPad;
        bool m_usedKeys = false;
        bool m_typing = false;
        bool m_simulatedTyping = false;
        u32 m_typed[InputState::kTyped] = {};
        u32 m_typedCount = 0;
        u32 m_typedSeen = 0;
        float m_wheelSeen = 0;
        float m_wheel = 0;
        float m_turnSeenX = 0, m_turnSeenY = 0, m_turnX = 0, m_turnY = 0;
        float m_wheelSeenX = 0, m_wheelX = 0;
        bool m_keysWere[static_cast<size_t>(Key::Count)] = {};
        bool m_buttonsWere[InputState::kMouseButtons] = {};

        // Gestures: each finger, where and when it went down, how far it has gone, and whether it has been long
        // pressed already; the last tap, for a double.
        void gestures(const InputState& now, float dt);
        struct Finger
        {
            u32 id = 0;
            float x = 0, y = 0, startX = 0, startY = 0, time = 0, far = 0;
            bool held = false;
            bool alone = true;   // no other finger came down while it was
        };
        Finger m_fingers[InputState::kTouches];
        u32 m_fingerCount = 0;
        float m_sinceTap = 1e6f;
        Vec2 m_lastTap;
        bool m_tapped = false, m_doubleTapped = false, m_longPressed = false;
        Vec2 m_tapAt, m_swipe, m_pan;
        float m_pinch = 1, m_twist = 0;

        // Recording: each step as what every device did. Wheel, turn and typing are what happened in the step, so a
        // replay can begin anywhere.
        struct Step
        {
            u32 keys[(static_cast<size_t>(Key::Count) + 31) / 32];
            float mouseX, mouseY, wheel, wheelX, turnX, turnY;
            u8 buttons, hasMouse, touchCount, typedCount;
            u32 remote;
            u32 typed[8];
            InputState::Touch touches[InputState::kTouches];
            struct Pad
            {
                u32 buttons;
                float leftX, leftY, rightX, rightY, leftTrigger, rightTrigger;
                u32 connected;
            } pads[kMaxPads];
        };
        // Each step as it is kept: its parts in order, little-endian whatever the machine, so that a recording made on
        // a PC replays on the Xbox 360 and the other way round.
        static constexpr size_t kStepBytes = sizeof(Step::keys) + 6 * 4 + 4 + 4 + 8 * 4 + InputState::kTouches * 3 * 4 + kMaxPads * 8 * 4;
        Step stepOf(const InputState& state) const;
        void play(const Step& step, InputState& into) const;
        std::string m_recorded;
        bool m_recording = false;
        InputState m_lastRecorded;
        std::string m_replay;
        size_t m_replayAt = 0;
        InputState m_replayed;
        InputState m_lastGiven;
    };
}
