// {{TITLE}}: the dungeon, seen from above. It is rows of letters in asset/scene.json: # is wall, . floor, D a locked
// door, o a coin, s a slime, k a key, H where the hero starts and E the stairs down. Walk into a door with a key and it
// opens; slimes hurt; the stairs end it. Change the rows and the dungeon changes.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

const int Floor = 2, Door = 3;   // the map's tiles, as its legend has them

PlayScreen@ game;

class Hero : Behaviour
{
    Vec2 facing(0, 1);
    float hurtFor = 0;

    void update(float dt)
    {
        if (game.done)
        {
            entity.velocity = Vec2();
            return;
        }
        Vec2 move = Input::move;
        entity.velocity = move * 220;
        if (move.length() > 0.2f)
        {
            facing = move.normalized();
            // A locked door in the way opens to a key.
            Vec2 ahead = entity.position + facing * 24;
            if (Scene::tile(ahead) == Door && game.keys > 0)
            {
                Scene::setTile(ahead, Floor);
                game.keys--;
                Sfx::open().play();
                Scene::burst("glint", ahead, 20);
                Ui::toast("The door opens");
            }
        }
        hurtFor = max(0.0f, hurtFor - dt);
        // Blinks while it can't be hurt again.
        entity.color = Color(0.35f, 0.66f, 0.95f, hurtFor > 0 && int(hurtFor * 12) % 2 == 0 ? 0.3f : 1);
    }

    void onHit(Entity@ other)
    {
        if (game.done) return;
        if (other.name == "coin")
        {
            game.coins++;
            Sfx::coin().play();
            Scene::burst("glint", other.position, 8);
            other.destroy();
        }
        else if (other.name == "key")
        {
            game.keys++;
            Sfx::select().play();
            Scene::burst("glint", other.position, 16);
            other.destroy();
            Ui::toast("A key");
        }
        else if (other.name == "stairs") game.finish(true);
        else if (cast<Slime>(other.behaviour) !is null && hurtFor == 0)
        {
            game.health--;
            Sfx::hurt().play();
            hurtFor = 1.2f;
            Input::rumble(0.5f, 0.2f);
            entity.position = entity.position + (entity.position - other.position).normalized() * 20;
            if (game.health <= 0) game.finish(false);
        }
    }
}

// Wanders, now and then choosing another way, and turns back from walls.
class Slime : Behaviour
{
    Vec2 way;
    float next = 0, t = random(0, 6);
    void update(float dt)
    {
        t += dt;
        next -= dt;
        if (next <= 0 || entity.onWall != 0)
        {
            float a = random(0, 6.283f);
            way = Vec2(cos(a), sin(a)) * random(40, 80);
            next = random(1, 3);
        }
        entity.velocity = way;
        entity.scale = Vec2(1 + sin(t * 8) * 0.1f, 1 - sin(t * 8) * 0.1f);
    }
}

class PlayScreen : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 26);
    Font@ big = Assets::font("engine:freesans.sfn", 72);
    int coins = 0, keys = 0, health = 3;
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

    void finish(bool down)
    {
        if (done) return;
        done = true;
        won = down;
        ended = t;
        (won ? Sfx::win() : Sfx::lose()).play();
        if (won && coins > int(parseInt(Save::get("best", "0"))))
            Save::set("best", formatInt(coins));
    }

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("cancel") || (done && t - ended > 1 && Input::pressed("accept")))
        {
            Screens::pop();
            return;
        }
        Entity@ hero = Scene::find("hero");
        Vec2 size = Scene::mapSize;
        float zoom = 1.6f;
        Vec2 want(clamp(hero.x, 640 / zoom, max(640 / zoom, size.x - 640 / zoom)), clamp(hero.y, 360 / zoom, max(360 / zoom, size.y - 360 / zoom)));
        camera = camera + (want - camera) * 0.1f;
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.rect(0, 0, 1280, 720, Color(0.165f, 0.18f, 0.235f));   // the floor's colour, under what stands on it
        Scene::camera(camera, 1.6f);
        Scene::draw(c);
        c.roundRect(20, 16, 470, 46, 10, Color(0, 0, 0, 0.45f));
        string hearts = "";
        for (int i = 0; i < health; i++) hearts += "♥";
        c.text(font, "Coins " + coins + "    Keys " + keys + "    " + hearts, 40, 22);
        if (done)
        {
            c.rect(0, 250, 1280, 200, Color(0, 0, 0, 0.55f));
            c.text(big, won ? "Down the stairs!" : "Worn out", 640, 270, White, AlignCenter);
            if (t - ended > 1)
                c.text(font, (won ? "Coins: " + coins + ".  " : "") + (Input::usingPad ? "A: back to the title" : "Enter: back to the title"), 640, 380, Color(1, 0.9f, 0.4f), AlignCenter);
        }
        Ui::draw(c);   // the toasts
    }
}
