// {{TITLE}}: the game. Gather the stars and keep away from the red; there are more of them with every ten stars.
// Cancel gives up. Everything is drawn with the canvas, so there is nothing to load: put pictures in
// an asset folder beside this file and draw them with Assets::texture("asset:player.png") when you have them.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

class Hazard
{
    Vec2 place, speed;
}

class Play : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 30);
    Font@ big = Assets::font("engine:freesans.sfn", 72);
    Vec2 player(640, 400);
    Vec2 star;
    array<Hazard> hazards;
    int score = 0, lives = 3, best = 0;
    float hurt = 0;   // seconds left of not being hurt again, after being hurt
    float over = 0;   // seconds since the game ended
    float t = 0;

    void onEnter()
    {
        best = int(parseInt(Save::get("best", "0")));
        placeStar();
        addHazard();
    }

    void placeStar()
    {
        // Somewhere not too near the player.
        do
            star = Vec2(random(80, 1200), random(160, 660));
        while (star.distance(player) < 200);
    }

    void addHazard()
    {
        Hazard h;
        h.place = Vec2(random() < 0.5f ? 80 : 1200, random(160, 660));
        float a = random(0, 6.283f);
        h.speed = Vec2(cos(a), sin(a)) * random(180, 260);
        hazards.insertLast(h);
    }

    void update(float dt)
    {
        t += dt;
        if (lives <= 0)
        {
            over += dt;
            if (over > 1 && (Input::pressed("accept") || Input::pressed("fire") || Input::pressed("cancel")))
                Screens::pop();
            return;
        }
        if (Input::pressed("cancel"))
        {
            Screens::pop();
            return;
        }
        player += Input::move * 420 * dt;
        player.x = clamp(player.x, 30, 1250);
        player.y = clamp(player.y, 130, 690);
        hurt = max(0.0f, hurt - dt);

        if (player.distance(star) < 50)
        {
            score++;
            Sfx::coin().play();
            placeStar();
            if (score % 10 == 0)
                addHazard();
        }
        for (uint i = 0; i < hazards.length(); i++)
        {
            Hazard@ h = hazards[i];
            h.place += h.speed * dt;
            // Off the edges.
            if (h.place.x < 24 || h.place.x > 1256) h.speed.x = -h.speed.x;
            if (h.place.y < 124 || h.place.y > 696) h.speed.y = -h.speed.y;
            h.place.x = clamp(h.place.x, 24, 1256);
            h.place.y = clamp(h.place.y, 124, 696);
            if (hurt == 0 && h.place.distance(player) < 50)
            {
                lives--;
                hurt = 1.5f;
                Sfx::hurt().play();
                if (lives <= 0) Sfx::lose().play();
                Input::rumble(0.6f, 0.3f);
            }
        }
        if (lives <= 0 && score > best)
        {
            best = score;
            Save::set("best", formatInt(best));
        }
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.rect(0, 0, 1280, 720, Color(0.07f, 0.09f, 0.14f));
        c.rect(0, 100, 1280, 4, Color(0.25f, 0.3f, 0.45f));
        c.text(font, "Stars " + score, 40, 40, White);
        c.text(font, "Lives " + lives, 640, 40, White, AlignCenter);
        c.text(font, "Best " + max(best, score), 1240, 40, Color(0.7f, 0.75f, 0.85f), AlignRight);

        // The star turns and shines.
        float s = 22 + 4 * sin(t * 6);
        c.circle(star.x, star.y, s + 10, Color(1, 0.85f, 0.3f, 0.25f));
        c.circle(star.x, star.y, s, Color(1, 0.85f, 0.3f));
        for (uint i = 0; i < hazards.length(); i++)
            c.circle(hazards[i].place.x, hazards[i].place.y, 24, Color(0.95f, 0.3f, 0.3f));
        // The player blinks while it can't be hurt.
        if (hurt == 0 || int(t * 12) % 2 == 0)
            c.rect(player.x - 26, player.y - 26, 52, 52, Color(0.35f, 0.7f, 1));

        if (lives <= 0)
        {
            c.rect(0, 0, 1280, 720, Color(0, 0, 0, 0.55f));
            c.text(big, "Game over", 640, 260, White, AlignCenter);
            c.text(font, score > 0 && score == best ? "A new best: " + score : "Stars: " + score, 640, 360, Color(1, 0.85f, 0.3f), AlignCenter);
            if (over > 1)
                c.text(font, Input::usingPad ? "A: back to the title" : "Enter: back to the title", 640, 430, Color(0.8f, 0.85f, 0.95f), AlignCenter);
        }
    }
}
