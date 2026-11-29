// {{TITLE}}: the title screen, over a slowly turning view. Accept (Enter, A or a click) plays; the best time is kept.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

class Title : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 80);
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    float t = 0;

    void onEnter()
    {
        Entity@ ground = Space::spawn(Vec3(0, -0.5f, 0));
        ground.shape(SolidBox, Color(0.36f, 0.48f, 0.38f));
        ground.size = Vec3(14, 1, 14);
        Space::sky(Color(0.3f, 0.5f, 0.8f), Color(0.8f, 0.86f, 0.9f));
        Space::sun(Vec3(0.4f, 0.9f, 0.3f), Color(1, 0.95f, 0.85f));
        Space::shadows(0.6f, 20);
        for (int i = 0; i < 6; i++)
        {
            float a = float(i) * 1.047f;
            Entity@ e = Space::spawn(Vec3(sin(a) * 3, 0.8f, cos(a) * 3));
            e.shape(i % 2 == 0 ? SolidTorus : SolidBox, hsv(float(i) / 6.0f, 0.6f, 0.95f));
            e.shine = 0.6f;
        }
    }

    void update(float dt)
    {
        t += dt;
        Space::camera(Vec3(sin(t * 0.2f) * 9, 4, cos(t * 0.2f) * 9), Vec3(0, 0.5f, 0), 55);
        if (Input::pressed("accept") || Input::pressed("fire"))
        {
            Sfx::select().play();
            Screens::push("play");
        }
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        Space::draw(c);
        float w = c.width;
        c.text(big, "{{TITLE}}", w / 2, 150, White, AlignCenter);
        float blink = 0.6f + 0.4f * sin(t * 4);
        c.text(font, Input::usingPad ? "Press A to play" : "Press Enter to play", w / 2, 520, Color(1, 1, 1, blink), AlignCenter);
        string best = Save::get("bestTime", "");
        if (best != "")
            c.text(font, "Best time: " + best + " seconds", w / 2, 580, Color(0.9f, 0.92f, 1), AlignCenter);
    }
}
