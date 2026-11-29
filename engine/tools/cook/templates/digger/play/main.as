// {{TITLE}}: the mine. Dig through the earth, gather enough gems to open the way out, and get there; rocks and gems
// fall when nothing holds them up, and roll off each other's tops. One falling on the digger ends the try. A rock can
// be pushed along, if there is room beyond. Beetles crawl through the open ground, keeping a wall on their left:
// touching one ends the try, and a rock dropped on one crushes it. The level is the rows below: change them and the
// mine changes.
//     #  wall        .  earth        (space)  nothing        b  a beetle, in open ground
//     o  rock        *  gem          D  the digger, where it starts        X  the way out

#include "shared:sfx.as"   // sounds made by script, until the game has its own

const array<string> level = {
    "########################################",
    "#D..o...*...#......o.o..........*......#",
    "#...........#....o.......o.......o.....#",
    "#..ooo..*...#......*.......########....#",
    "#.......o......o...    b   ....*.......#",
    "#.###########..........##########......#",
    "#......*......o..*..o.....o....o..o....#",
    "#..o.....o.......####.........*........#",
    "#..*..o.....*.....o.....*.......o...*..#",
    "#.....o..#######...b      .o......o....#",
    "#..o..........*...o...........#####....#",
    "#....*...o.........o..*..o..  b    *..X#",
    "########################################" };

enum Thing { Nothing, Earth, Wall, Rock, Gem, Way }

class Beetle
{
    int x, y;
    int way = 1;   // 0 up, 1 right, 2 down, 3 left
}

const array<int> wayX = { 0, 1, 0, -1 };
const array<int> wayY = { -1, 0, 1, 0 };

class Play : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 28);
    Font@ big = Assets::font("engine:freesans.sfn", 72);
    array<array<Thing>> map;
    array<array<bool>> falling;   // whether each rock or gem is falling now, which is what crushes
    array<array<bool>> moved;     // whether each has moved in this step already
    array<Beetle@> beetles;
    float crawl = 0;
    int width, height, px, py;    // the digger, in cells
    int gems = 0, need = 12;
    float step = 0, moveWait = 0, t = 0, ended = 0, time = 0;
    bool alive = true, won = false;
    Vec2 camera;
    float Cell = 48;   // how big a cell is drawn

    void onEnter()
    {
        height = int(level.length());
        width = int(level[0].length());
        map.resize(height);
        falling.resize(height);
        moved.resize(height);
        for (int y = 0; y < height; y++)
        {
            map[y].resize(width);
            falling[y].resize(width);
            moved[y].resize(width);
            for (int x = 0; x < width; x++)
            {
                string c = level[y].substr(x, 1);
                Thing thing = c == "#" ? Wall : c == "." ? Earth : c == "o" ? Rock : c == "*" ? Gem : c == "X" ? Way : Nothing;
                map[y][x] = thing;
                if (c == "D") { px = x; py = y; }
                if (c == "b")
                {
                    Beetle b;
                    b.x = x;
                    b.y = y;
                    beetles.insertLast(b);
                }
            }
        }
        camera = Vec2(float(px) * Cell, float(py) * Cell);
    }

    bool solidRound(Thing thing) { return thing == Rock || thing == Gem || thing == Wall; }

    // The rocks and gems, a step: each falls if there is nothing under it, or rolls off something round beside.
    void settle()
    {
        bool landed = false;
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
                moved[y][x] = false;
        for (int y = height - 2; y >= 0; y--)
            for (int x = 0; x < width; x++)
            {
                Thing thing = map[y][x];
                if ((thing != Rock && thing != Gem) || moved[y][x])
                    continue;
                bool wasFalling = falling[y][x];
                falling[y][x] = false;
                Thing below = map[y + 1][x];
                if (wasFalling && below != Nothing && !(px == x && py == y + 1))
                    landed = true;
                if (below == Nothing && !(px == x && py == y + 1))
                {
                    fall(x, y, x, y + 1);
                }
                else if (px == x && py == y + 1)
                {
                    if (wasFalling) crush();
                }
                else if (solidRound(below))
                {
                    // Off the side, where there is room beside and below.
                    for (int side = -1; side <= 1; side += 2)
                    {
                        int nx = x + side;
                        if (map[y][nx] == Nothing && map[y + 1][nx] == Nothing && !(px == nx && (py == y || py == y + 1)))
                        {
                            fall(x, y, nx, y);
                            break;
                        }
                    }
                }
            }
        if (landed)
            Sfx::thud().play(0.7f);
    }

    void fall(int x, int y, int nx, int ny)
    {
        map[ny][nx] = map[y][x];
        map[y][x] = Nothing;
        falling[ny][nx] = true;
        moved[ny][nx] = true;
        // A beetle under it is crushed.
        for (uint i = 0; i < beetles.length(); i++)
        {
            if (beetles[i].x == nx && beetles[i].y == ny)
            {
                beetles.removeAt(i);
                Sfx::hurt().play(0.6f, 0, 1.4f);
                Input::rumble(0.3f, 0.15f);
                break;
            }
        }
    }

    // Open ground a beetle can go into: nothing there, and no rock or gem.
    bool open(int x, int y) { return x >= 0 && y >= 0 && x < width && y < height && map[y][x] == Nothing; }

    // Each beetle a cell along, keeping a wall on its left: left if it can, else on, else right, else back.
    void crawlBeetles()
    {
        for (uint i = 0; i < beetles.length(); i++)
        {
            Beetle@ b = beetles[i];
            for (int turn = 0; turn < 4; turn++)
            {
                int way = (b.way + 3 + turn) % 4;
                int nx = b.x + wayX[way], ny = b.y + wayY[way];
                if (open(nx, ny))
                {
                    b.x = nx;
                    b.y = ny;
                    b.way = way;
                    break;
                }
            }
        }
    }

    // A beetle beside the digger, or on it, ends the try.
    void touch()
    {
        for (uint i = 0; i < beetles.length(); i++)
        {
            int dx = beetles[i].x - px, dy = beetles[i].y - py;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (dx + dy <= 1)
                crush();
        }
    }

    void crush()
    {
        if (!alive) return;
        alive = false;
        ended = t;
        Sfx::lose().play();
        Input::rumble(0.8f, 0.4f);
    }

    void tryMove(int dx, int dy)
    {
        int nx = px + dx, ny = py + dy;
        Thing there = map[ny][nx];
        if (there == Wall || (there == Way && gems < need))
            return;
        if (there == Rock)
        {
            // Pushed along, if there is nothing beyond and it is not falling.
            if (dy != 0 || map[ny][nx + dx] != Nothing || falling[ny][nx])
                return;
            map[ny][nx + dx] = Rock;
            map[ny][nx] = Nothing;
        }
        if (there == Earth)
            Sfx::crunch().play(0.7f, 0, 0.9f + float(nx % 3) * 0.1f);
        if (there == Gem)
        {
            gems++;
            Sfx::coin().play();
            if (gems == need)
                Sfx::open().play();
        }
        if (there == Way)
        {
            won = true;
            ended = t;
            Sfx::win().play();
            if (best() == 0 || time < best())
                Save::set("bestTime", formatFloat(time, "", 0, 1));
        }
        map[ny][nx] = Nothing;
        px = nx;
        py = ny;
    }

    float best() { return float(parseFloat(Save::get("bestTime", "0"))); }

    void update(float dt)
    {
        t += dt;
        if (Input::pressed("cancel") || ((!alive || won) && t - ended > 1 && Input::pressed("accept")))
        {
            Screens::pop();
            return;
        }
        if (alive && !won)
        {
            time += dt;
            moveWait -= dt;
            Vec2 m = Input::move;
            if (moveWait <= 0 && m.length() > 0.5f)
            {
                if (abs(m.x) > abs(m.y)) tryMove(m.x > 0 ? 1 : -1, 0);
                else tryMove(0, m.y > 0 ? 1 : -1);
                moveWait = 0.14f;
            }
            step += dt;
            if (step >= 0.12f)
            {
                step = 0;
                settle();
            }
            crawl += dt;
            if (crawl >= 0.22f)
            {
                crawl = 0;
                crawlBeetles();
            }
            touch();
        }
        Vec2 want(float(px) * Cell, float(py) * Cell);
        camera = camera + (want - camera) * 0.12f;
    }

    // A cut gem: a flat top, a crown of facets, and a point below, light from the top left; a glint now and then.
    void gem(Canvas@ c, float cx, float cy, float seed)
    {
        float s = Cell;
        float top = cy - 0.27f * s, girdle = cy - 0.07f * s, tip = cy + 0.36f * s;
        Vec2 tl(cx - 0.19f * s, top), tr(cx + 0.19f * s, top), gl(cx - 0.38f * s, girdle), gr(cx + 0.38f * s, girdle);
        Vec2 gm(cx, girdle), gml(cx - 0.13f * s, girdle), gmr(cx + 0.13f * s, girdle), p(cx, tip);
        Color pale(0.75f, 0.97f, 1), light(0.35f, 0.85f, 1), mid(0.15f, 0.6f, 0.95f), deep(0.06f, 0.3f, 0.7f);
        // The crown: the table, and a facet each side.
        c.triangle(tl, tr, gm, pale, pale, light);
        c.triangle(tl, gm, gml, pale, light, light);
        c.triangle(tr, gmr, gm, light, mid, light);
        c.triangle(gl, tl, gml, light, pale, light);
        c.triangle(tr, gr, gmr, mid, mid, mid);
        // The pavilion, down to the point: lit on the left, in shadow on the right.
        c.triangle(gl, gml, p, light, mid, mid);
        c.triangle(gml, gm, p, mid, light, mid);
        c.triangle(gm, gmr, p, mid, mid, deep);
        c.triangle(gmr, gr, p, deep, deep, deep);
        c.polygonLine({ tl, tr, gr, p, gl }, 1.5f, Color(0.85f, 1, 1, 0.7f));
        // Now and then a glint on the table.
        float glint = max(0.0f, sin(t * 2.3f + seed) * 3 - 2);
        if (glint > 0)
        {
            Color shine(1, 1, 1, glint);
            c.line(cx - 0.12f * s, top + 3, cx - 0.12f * s, top + 3 + 0.18f * s * glint, 2, shine);
            c.line(cx - 0.12f * s - 0.09f * s * glint, top + 3 + 0.09f * s, cx - 0.12f * s + 0.09f * s * glint, top + 3 + 0.09f * s, 2, shine);
        }
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.rect(0, 0, 1280, 720, Color(0.05f, 0.04f, 0.06f));
        float ox = clamp(640 - camera.x - Cell / 2, 1280 - float(width) * Cell, 0);
        float oy = clamp(390 - camera.y - Cell / 2, 720 - float(height) * Cell, 80);
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
            {
                float sx = ox + float(x) * Cell, sy = oy + float(y) * Cell;
                if (sx < -Cell || sx > 1280 || sy < -Cell || sy > 720) continue;
                Thing thing = map[y][x];
                // Soil under everything but the walls: earth where it is, darker where it has been dug away.
                if (thing == Nothing || thing == Way)
                {
                    c.rect(sx, sy, Cell, Cell, Color(0.17f, 0.11f, 0.07f));
                }
                else if (thing != Wall)
                {
                    c.rect(sx, sy, Cell, Cell, Color(0.42f, 0.27f, 0.16f));
                    c.rect(sx + 8, sy + 10, 6, 6, Color(0.5f, 0.34f, 0.2f));
                    c.rect(sx + 30, sy + 28, 6, 6, Color(0.36f, 0.22f, 0.13f));
                }
                if (thing == Wall)
                {
                    c.rect(sx, sy, Cell, Cell, Color(0.3f, 0.33f, 0.4f));
                    c.rect(sx + 2, sy + 2, Cell / 2 - 3, Cell / 2 - 3, Color(0.38f, 0.41f, 0.5f));
                    c.rect(sx + Cell / 2 + 1, sy + Cell / 2 + 1, Cell / 2 - 3, Cell / 2 - 3, Color(0.38f, 0.41f, 0.5f));
                }
                else if (thing == Rock)
                {
                    c.circle(sx + Cell / 2, sy + Cell / 2, Cell * 0.44f, Color(0.55f, 0.52f, 0.5f));
                    c.circle(sx + Cell / 2 - 6, sy + Cell / 2 - 7, Cell * 0.14f, Color(0.68f, 0.66f, 0.64f));
                }
                else if (thing == Gem)
                {
                    gem(c, sx + Cell / 2, sy + Cell / 2, float(x * 7 + y * 3));
                }
                else if (thing == Way)
                {
                    bool open = gems >= need;
                    c.rect(sx + 4, sy + 4, Cell - 8, Cell - 8, open ? Color(0.3f, 0.95f, 0.5f, 0.6f + 0.4f * sin(t * 8)) : Color(0.25f, 0.27f, 0.32f));
                }
            }
        // The beetles: a shell, legs that move, and eyes.
        for (uint i = 0; i < beetles.length(); i++)
        {
            float bx = ox + float(beetles[i].x) * Cell + Cell / 2, by = oy + float(beetles[i].y) * Cell + Cell / 2;
            float leg = sin(t * 18 + float(i)) * 3;
            for (int side = -1; side <= 1; side += 2)
            {
                c.rect(bx + float(side) * 16 - 3, by - 10 + leg, 6, 4, Color(0.25f, 0.08f, 0.2f));
                c.rect(bx + float(side) * 16 - 3, by + 6 - leg, 6, 4, Color(0.25f, 0.08f, 0.2f));
            }
            c.circle(bx, by, Cell * 0.32f, Color(0.75f, 0.2f, 0.55f));
            c.circle(bx - 5, by - 6, Cell * 0.09f, Color(1, 0.6f, 0.85f));
            c.rect(bx - 8, by - 2, 4, 4, White);
            c.rect(bx + 4, by - 2, 4, 4, White);
        }
        // The digger.
        float dx = ox + float(px) * Cell, dy = oy + float(py) * Cell;
        if (alive)
        {
            c.rect(dx + 10, dy + 8, Cell - 20, Cell - 14, Color(1, 0.72f, 0.28f));
            c.rect(dx + 8, dy + 4, Cell - 16, 8, Color(0.9f, 0.25f, 0.25f));
            c.rect(dx + 16, dy + 18, 5, 5, Color(0.1f, 0.1f, 0.12f));
            c.rect(dx + 27, dy + 18, 5, 5, Color(0.1f, 0.1f, 0.12f));
        }
        c.rect(0, 0, 1280, 64, Color(0, 0, 0, 0.7f));
        c.text(font, "Gems " + gems + " / " + need, 30, 16, gems >= need ? Color(0.4f, 1, 0.6f) : White);
        c.text(font, "Time " + formatFloat(time, "", 0, 1), 1250, 16, White, AlignRight);
        if (!alive || won)
        {
            c.rect(0, 250, 1280, 200, Color(0, 0, 0, 0.6f));
            c.text(big, won ? "Out of the mine!" : "Crushed", 640, 270, White, AlignCenter);
            if (t - ended > 1)
                c.text(font, (won ? "In " + formatFloat(time, "", 0, 1) + " seconds.  " : "") + (Input::usingPad ? "A: back to the title" : "Enter: back to the title"),
                       640, 380, Color(1, 0.9f, 0.4f), AlignCenter);
        }
    }
}
