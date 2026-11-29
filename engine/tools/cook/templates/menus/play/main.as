// {{TITLE}}: where the game goes. For now it only says the difficulty chosen in the options, which a game would use;
// make it the game. Cancel goes back to the title.

class Play : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 56);
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    array<string> difficulties = { "Gentle", "Fair", "Fierce" };
    int difficulty = 1;
    float t = 0;

    void onEnter()
    {
        difficulty = int(parseInt(Save::get("difficulty", "1")));
        if (difficulty < 0 || difficulty > 2) difficulty = 1;
    }

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("cancel"))
            Screens::pop();
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        c.rect(0, 0, c.width, 720, Color(0.08f, 0.1f, 0.16f));
        float w = c.width;
        c.text(big, "The game goes here", w / 2, 260, White, AlignCenter);
        c.text(font, "Difficulty: " + difficulties[difficulty], w / 2, 350, Color(1, 0.85f, 0.4f), AlignCenter);
        c.text(font, Input::buttons("cancel") + ": back", w / 2, 420, Color(0.7f, 0.75f, 0.85f), AlignCenter);
        c.circle(w / 2 + cos(t * 2) * 200, 540, 20, Color(0.35f, 0.6f, 1));
    }
}
