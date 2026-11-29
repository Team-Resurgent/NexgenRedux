// {{TITLE}}: who made it, rolling up the screen, over the night sky. Any button goes back.

#include "shared:garden.as"

class Credits : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 44);
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    array<string> lines = { "{{TITLE}}", "", "Made by", "You", "", "Its gardens, its lamps and its music", "made by script, in", "Nexgen", "",
                            "Change the gardens in shared/levels.txt", "and the tune with engine/tools/make_lantern_music.py", "", "Thanks for playing" };
    float t = 0;

    void update(float dt)
    {
        t += dt;
        if (t > 0.5f && (Input::pressed("accept") || Input::pressed("cancel") || Input::pressed("fire")))
            Screens::pop();
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        Garden::sky(c, t);
        // From the bottom up, and round again.
        float top = 760 - (t * 50) % (760 + float(lines.length()) * 56);
        for (uint i = 0; i < lines.length(); i++)
            c.text(i == 0 ? big : font, lines[i], c.width / 2, top + float(i) * 56, i == 0 ? Color(1, 0.85f, 0.4f) : White, AlignCenter);
    }
}
