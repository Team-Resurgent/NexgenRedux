// {{TITLE}}: the screen it opens on. Change it, save, and with --dev it reloads as you work.

class Home : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 64);
    Font@ font = Assets::font("engine:freesans.sfn", 26);
    Vec2 place(640, 400);

    void update(float dt)
    {
        place += Input::move * 400 * dt;
        place.x = clamp(place.x, 60, 1220);
        place.y = clamp(place.y, 200, 660);
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.rect(0, 0, 1280, 720, Color(0.1f, 0.12f, 0.18f));
        c.text(big, "{{TITLE}}", 640, 70, White, AlignCenter);
        c.text(font, "Move with the arrows or a stick. Escape or Start opens the menu.", 640, 150, Color(0.7f, 0.75f, 0.85f), AlignCenter);
        c.circle(place.x, place.y, 50, Color(0.35f, 0.6f, 1));
    }
}
