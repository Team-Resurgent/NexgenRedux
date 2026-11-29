// {{TITLE}}: the level. It is rows of letters in asset/scene.json: # is rock, g grass, = a ledge that can be jumped
// up through, * a gem, c a crawler, ^ a thorn, H where the hero starts and B the beacon at the end. Change the rows
// and the level changes. Accept jumps (again off a wall); landing on a crawler squashes it.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

PlayScreen@ game;

class Hero : Behaviour
{
    float grace = 0, early = 0, squash = 0;
    bool wasDown = true;
    Vec2 home;

    void start()
    {
        home = entity.position;
    }

    void update(float dt)
    {
        if (game.done)
        {
            entity.velocity = Vec2(0, entity.velocity.y);
            return;
        }
        float move = Input::move.x;
        Vec2 v = entity.velocity;
        v.x = lerp(v.x, move * 300, entity.onGround ? 0.22f : 0.1f);
        // A jump still works a moment after running off a ledge, and when pressed a moment before landing.
        grace = entity.onGround ? 0.1f : grace - dt;
        early = Input::pressed("accept") || Input::pressed("up") ? 0.12f : early - dt;
        if (early > 0 && grace > 0)
        {
            v.y = -660;
            Sfx::jump().play();
            grace = early = 0;
            squash = -0.3f;
        }
        else if (early > 0 && entity.onWall != 0 && !entity.onGround)
        {
            v = Vec2(-float(entity.onWall) * 380, -580);
            Sfx::jump().play(1, 0, 1.15f);
            early = 0;
        }
        if (!Input::held("accept") && !Input::held("up") && v.y < -240) v.y = -240;   // a short press is a short jump
        if (entity.onWall != 0 && v.y > 140) v.y = 140;                                // sliding down a wall
        entity.velocity = v;

        if (entity.onGround && !wasDown)
        {
            squash = 0.3f;
            Sfx::step().play();
            Scene::burst("dust", entity.position + Vec2(0, 17), 8);
        }
        wasDown = entity.onGround;
        squash = lerp(squash, 0, 0.18f);
        entity.scale = Vec2(1 + squash, 1 - squash);
        if (entity.y > Scene::mapSize.y + 100) hurt();
    }

    void hurt()
    {
        game.lives--;
        Sfx::hurt().play();
        Input::rumble(0.5f, 0.25f);
        Scene::burst("pop", entity.position, 30);
        entity.position = home;
        entity.velocity = Vec2();
        if (game.lives <= 0) game.finish(false);
    }

    void onHit(Entity@ other)
    {
        if (game.done) return;
        if (other.name == "gem")
        {
            game.gems++;
            Sfx::coin().play(1, 0, 1 + float(game.gems % 8) * 0.04f);
            Scene::burst("sparkle", other.position, 12);
            other.destroy();
        }
        else if (other.name == "beacon") game.finish(true);
        else if (cast<Crawler>(other.behaviour) !is null)
        {
            // From above it is squashed; from the side it hurts.
            if (entity.velocity.y > 60 && entity.y < other.y - 8)
            {
                Scene::burst("pop", other.position, 20);
                Sfx::thud().play();
                other.destroy();
                entity.velocity = Vec2(entity.velocity.x, -440);
                game.gems += 2;
            }
            else hurt();
        }
        else hurt();   // a thorn
    }
}

// Walks along, turning at walls and at the edges of what it walks on.
class Crawler : Behaviour
{
    float way = -80;
    void update(float dt)
    {
        if (entity.onWall != 0) way = entity.onWall > 0 ? -80.0f : 80.0f;
        if (entity.onGround && Scene::tile(entity.position + Vec2(way > 0 ? 18.0f : -18.0f, 24)) == 0) way = -way;
        entity.velocity = Vec2(way, entity.velocity.y);
    }
}

// Bobs up and down where it is.
class Bob : Behaviour
{
    float t = random(0, 6);
    Vec2 home;
    void start() { home = entity.position; }
    void update(float dt)
    {
        t += dt;
        entity.position = home + Vec2(0, sin(t * 3) * 4);
    }
}

class PlayScreen : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    Font@ big = Assets::font("engine:freesans.sfn", 72);
    int gems = 0, lives = 3;
    bool done = false, won = false;
    float t = 0, ended = 0;
    Vec2 camera;

    void onEnter()
    {
        @game = this;
        Scene::load("asset:scene.json");
        camera = Scene::find("hero").position;
    }

    void onExit() { @game = null; }

    void finish(bool reached)
    {
        if (done) return;
        done = true;
        won = reached;
        ended = t;
        (won ? Sfx::win() : Sfx::lose()).play();
        if (won)
        {
            Scene::burst("sparkle", Scene::find("hero").position, 80);
            if (gems > int(parseInt(Save::get("best", "0"))))
                Save::set("best", formatInt(gems));
        }
    }

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("cancel") || (done && t - ended > 1 && Input::pressed("accept")))
        {
            Screens::pop();
            return;
        }
        // The camera leads the hero a little, and stays inside the level.
        Entity@ hero = Scene::find("hero");
        Vec2 size = Scene::mapSize;
        Vec2 want(clamp(hero.x + hero.velocity.x * 0.35f, 640 / 1.4f, size.x - 640 / 1.4f), clamp(hero.y - 30, -1000, size.y - 360 / 1.4f));
        camera = camera + (want - camera) * 0.08f;
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.gradient(0, 0, 1280, 720, Color(0.16f, 0.2f, 0.38f), Color(0.55f, 0.45f, 0.65f));
        // Far-off hills that move slower than the level.
        for (int i = -1; i < 9; i++)
        {
            float x = float(i) * 260 - camera.x * 0.15f % 260;
            c.circle(x, 600, 190, Color(0.22f, 0.26f, 0.42f));
        }
        Scene::camera(camera, 1.4f);
        Scene::draw(c);
        c.roundRect(20, 16, 360, 46, 10, Color(0, 0, 0, 0.35f));
        c.text(font, "Gems " + gems + "    Lives " + lives, 40, 22);
        if (done)
        {
            c.rect(0, 250, 1280, 200, Color(0, 0, 0, 0.5f));
            c.text(big, won ? "The beacon is lit!" : "Out of lives", 640, 270, White, AlignCenter);
            if (t - ended > 1)
                c.text(font, (won ? "Gems: " + gems + ".  " : "") + (Input::usingPad ? "A: back to the title" : "Enter: back to the title"), 640, 380, Color(1, 0.9f, 0.4f), AlignCenter);
        }
    }
}
