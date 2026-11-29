// {{TITLE}}: who made it, rolling up the screen. Any button goes back.

class Credits : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 44);
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    array<string> lines = { "{{TITLE}}", "", "Made by", "You", "", "With", "Nexgen", "", "Thanks for playing" };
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
        c.rect(0, 0, c.width, 720, Color(0.04f, 0.05f, 0.09f));
        // From the bottom up, and round again.
        float top = 760 - (t * 50) % (760 + float(lines.length()) * 56);
        for (uint i = 0; i < lines.length(); i++)
            c.text(i == 0 ? big : font, lines[i], c.width / 2, top + float(i) * 56, i == 0 ? Color(1, 0.85f, 0.4f) : White, AlignCenter);
    }
}
