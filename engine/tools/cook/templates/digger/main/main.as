// {{TITLE}}: the title screen. Accept (Enter, A or a click) plays; the best time is kept.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

class Title : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 80);
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    float t = 0;

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("accept") || Input::pressed("fire"))
        {
            Sfx::select().play();
            Screens::push("play");
        }
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.rect(0, 0, 1280, 720, Color(0.08f, 0.1f, 0.16f));
        // Something moving behind the words.
        for (int i = 0; i < 12; i++)
        {
            float a = t * 0.4f + float(i) * 0.52f;
            c.circle(640 + cos(a) * (260 + float(i) * 14), 360 + sin(a * 1.3f) * 180, 18 + float(i % 4) * 6, Color(1, 0.8f, 0.3f, 0.25f));
        }
        c.text(big, "{{TITLE}}", 640, 200, White, AlignCenter);
        float blink = 0.6f + 0.4f * sin(t * 4);
        c.text(font, Input::usingPad ? "Press A to play" : "Press Enter to play", 640, 380, Color(1, 1, 1, blink), AlignCenter);
        c.text(font, "Best time: " + Save::get("bestTime", "none yet"), 640, 450, Color(0.7f, 0.75f, 0.85f), AlignCenter);
    }
}
