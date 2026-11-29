// {{TITLE}}: the game. Run about a yard and gather every gem; the time it takes is kept if it is the best.
// Cancel gives up. It is all built of simple shapes: put models of your own in an asset folder
// beside this file and give the player one with player.model(Assets::model("asset:hero.glb")).

#include "shared:sfx.as"   // sounds made by script, until the game has its own

class Play : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 30);
    Font@ big = Assets::font("engine:freesans.sfn", 72);
    Entity@ player;
    array<Entity@> gems;
    int left = 0;
    float time = 0, best = 0, done = -1, t = 0;

    void onEnter()
    {
        best = float(parseFloat(Save::get("bestTime", "0")));

        // A floor of tiles, and the ground the engine stands things on.
        Mesh@ floor = Mesh();
        for (int z = -10; z < 10; z++)
            for (int x = -10; x < 10; x++)
            {
                float a = float(x) * 2, b = float(z) * 2;
                floor.quad(Vec3(a, 0, b + 2), Vec3(a + 2, 0, b + 2), Vec3(a + 2, 0, b), Vec3(a, 0, b),
                           (x + z) % 2 == 0 ? Color(0.4f, 0.52f, 0.42f) : Color(0.34f, 0.46f, 0.36f));
            }
        Space::spawn(Vec3(0, 0, 0)).mesh(floor);
        Space::ground(0);
        Space::sky(Color(0.3f, 0.5f, 0.8f), Color(0.8f, 0.86f, 0.9f));
        Space::fog(Color(0.8f, 0.86f, 0.9f), 30, 70);
        Space::sun(Vec3(0.4f, 0.9f, 0.3f), Color(1, 0.95f, 0.85f));
        Space::shadows(0.6f, 25);

        // Walls round the yard, and crates to push about.
        block(Vec3(0, 1, -20.5f), Vec3(42, 2, 1), Color(0.6f, 0.55f, 0.5f), 0);
        block(Vec3(0, 1, 20.5f), Vec3(42, 2, 1), Color(0.6f, 0.55f, 0.5f), 0);
        block(Vec3(-20.5f, 1, 0), Vec3(1, 2, 40), Color(0.6f, 0.55f, 0.5f), 0);
        block(Vec3(20.5f, 1, 0), Vec3(1, 2, 40), Color(0.6f, 0.55f, 0.5f), 0);
        for (int i = 0; i < 8; i++)
            block(Vec3(random(-15, 15), 0.5f, random(-15, 15)), Vec3(1, 1, 1), Color(0.8f, 0.6f, 0.35f), 10);

        // The player: a capsule that walks, standing on the ground and pushing what it meets.
        @player = Space::spawn(Vec3(0, 0.8f, 0));
        player.shape(SolidCapsule, Color(0.35f, 0.65f, 1));
        player.size = Vec3(0.8f, 1.6f, 0.8f);
        player.capsule(0.4f, 1.6f);
        player.walker = true;
        player.mass = 60;
        player.shine = 0.5f;

        for (int i = 0; i < 10; i++)
        {
            Entity@ g = Space::spawn(Vec3(random(-17, 17), 0.9f, random(-17, 17)));
            g.shape(SolidTorus, Color(1, 0.8f, 0.25f));
            g.size = Vec3(0.7f, 0.7f, 0.7f);
            g.glowing = 0.6f;
            g.shine = 1;
            gems.insertLast(g);
        }
        left = int(gems.length());
    }

    Entity@ block(const Vec3 &in at, const Vec3 &in size, const Color &in color, float mass)
    {
        Entity@ e = Space::spawn(at);
        e.shape(SolidBox, color);
        e.size = size;
        e.cube(Vec3(1, 1, 1));
        e.mass = mass;
        e.gravity = mass > 0 ? 1 : 0;
        e.wall = mass <= 0;   // what walkers stand on and can't go through
        e.friction = 0.6f;
        return e;
    }

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("cancel") || (done >= 0 && t - done > 1.5f && (Input::pressed("accept") || Input::pressed("fire"))))
        {
            Screens::pop();
            return;
        }
        Vec2 move = Input::move;
        Vec3 going(move.x * 6, 0, move.y * 6);
        player.motion = Vec3(going.x, player.motion.y, going.z);
        if (move.length() > 0.1f)
            player.face(going, min(1.0f, dt * 12));

        if (done < 0)
        {
            time += dt;
            for (uint i = 0; i < gems.length(); i++)
            {
                Entity@ g = gems[i];
                if (g is null)
                    continue;
                g.turn(Vec3(0, 1, 0), 120 * dt);
                Vec3 apart = g.place - player.place;
                apart.y = 0;
                if (apart.length() < 1.1f)
                {
                    g.destroy();
                    @gems[i] = null;
                    left--;
                    Sfx::coin().play();
                    Input::rumble(0.3f, 0.1f);
                }
            }
            if (left == 0)
            {
                done = t;
                Sfx::win().play();
                if (best == 0 || time < best)
                {
                    best = time;
                    Save::set("bestTime", formatFloat(best, "", 0, 2));
                }
            }
        }
        // The camera follows from behind and above.
        Vec3 at = player.place;
        Space::camera(at + Vec3(0, 7, 9), at + Vec3(0, 0.8f, 0), 55);
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        Space::draw(c);
        c.text(font, "Gems left " + left, 40, 30, White);
        c.text(font, "Time " + formatFloat(time, "", 0, 1), c.width - 40, 30, White, AlignRight);
        if (done >= 0)
        {
            c.rect(0, 0, c.width, c.height, Color(0, 0, 0, 0.45f));
            c.text(big, "All gathered!", c.width / 2, 250, White, AlignCenter);
            c.text(font, "In " + formatFloat(time, "", 0, 2) + " seconds" + (time <= best ? ", the best yet" : ""), c.width / 2, 350, Color(1, 0.85f, 0.3f), AlignCenter);
            if (t - done > 1.5f)
                c.text(font, Input::usingPad ? "A: back to the title" : "Enter: back to the title", c.width / 2, 420, Color(0.8f, 0.85f, 0.95f), AlignCenter);
        }
    }
}
