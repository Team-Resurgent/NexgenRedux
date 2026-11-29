// {{TITLE}}: a garden at night. Walk the keeper about, push the mirrors, and turn the lanterns' light onto every lamp.
// The gardens are the rows of letters in shared/levels.txt. Keys, a gamepad, a mouse or a finger: arrows or the stick
// to walk (or click a square beside the keeper), Undo (X, Z or Backspace) to take a step back, R or Select to start
// again, Cancel to leave.

#include "shared:sfx.as"
#include "shared:garden.as"

class Play : Screen
{
    Font@ big = Assets::font("engine:freesans.sfn", 52);
    Font@ font = Assets::font("engine:freesans.sfn", 26);
    Font@ small = Assets::font("engine:freesans.sfn", 20);
    Sound@ tune = Assets::sound("shared:music/night.mod");

    int level = 0;
    array<string> ground;        // the garden without what moves: # . ~ o and the lanterns
    int width = 0, height = 0;
    int px = 0, py = 0;          // the keeper
    array<int> mirrorX, mirrorY; // the mirrors, which move
    array<string> mirrorKind;    // "/" or "\"
    array<string> undo;          // each step before, written as text
    int moves = 0;
    float t = 0;
    float walkX = 0, walkY = 0;  // where the keeper is drawn, catching up
    int facing = 1;              // -1 left, 1 right
    array<int> lit;              // which lamps are lit, as y * width + x
    array<array<Vec2>> beams;    // the light, as corners from each lantern
    bool won = false;
    float wonAt = 0;
    bool wasMouse = false;

    void onEnter()
    {
        Garden::load();
        Garden::music(tune);
        level = Garden::chosen();
        if (level < 0 || level >= int(Garden::levels.length()))
            level = 0;
        start();
    }

    // The garden as it begins.
    void start()
    {
        Garden::Level@ l = Garden::levels[level];
        ground.resize(0);
        mirrorX.resize(0);
        mirrorY.resize(0);
        mirrorKind.resize(0);
        undo.resize(0);
        height = int(l.rows.length());
        width = 0;
        for (int y = 0; y < height; y++)
            width = int(l.rows[y].length()) > width ? int(l.rows[y].length()) : width;
        for (int y = 0; y < height; y++)
        {
            string row = "";
            for (int x = 0; x < width; x++)
            {
                string c = x < int(l.rows[y].length()) ? l.rows[y].substr(x, 1) : "#";
                if (c == "@")
                {
                    px = x;
                    py = y;
                    c = ".";
                }
                else if (c == "/" || c == "\\")
                {
                    mirrorX.insertLast(x);
                    mirrorY.insertLast(y);
                    mirrorKind.insertLast(c);
                    c = ".";
                }
                row += c;
            }
            ground.insertLast(row);
        }
        moves = 0;
        won = false;
        walkX = px;
        walkY = py;
        shine();
    }

    string at(int x, int y) { return x < 0 || y < 0 || x >= width || y >= height ? "#" : ground[y].substr(x, 1); }

    int mirrorAt(int x, int y)
    {
        for (uint i = 0; i < mirrorX.length(); i++)
            if (mirrorX[i] == x && mirrorY[i] == y)
                return int(i);
        return -1;
    }

    bool isLantern(const string &in c) { return c == ">" || c == "<" || c == "^" || c == "v"; }

    // Where the light goes: from each lantern, turned by mirrors, across ponds, stopped by hedges and lamps.
    void shine()
    {
        lit.resize(0);
        beams.resize(0);
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
            {
                string c = at(x, y);
                if (!isLantern(c))
                    continue;
                int dx = c == ">" ? 1 : c == "<" ? -1 : 0, dy = c == "v" ? 1 : c == "^" ? -1 : 0;
                array<Vec2> path = { Vec2(x, y) };
                int bx = x, by = y;
                for (int steps = 0; steps < 400; steps++)
                {
                    bx += dx;
                    by += dy;
                    int m = mirrorAt(bx, by);
                    if (m >= 0)
                    {
                        path.insertLast(Vec2(bx, by));
                        int was = dx;
                        if (mirrorKind[m] == "/")
                        {
                            dx = -dy;
                            dy = -was;
                        }
                        else
                        {
                            dx = dy;
                            dy = was;
                        }
                        continue;
                    }
                    string here = at(bx, by);
                    if (here == "#" || isLantern(here))
                    {
                        path.insertLast(Vec2(float(bx) - float(dx) * 0.5f, float(by) - float(dy) * 0.5f));
                        break;
                    }
                    if (here == "o")
                    {
                        path.insertLast(Vec2(bx, by));
                        if (lit.find(by * width + bx) < 0)
                            lit.insertLast(by * width + bx);
                        break;
                    }
                }
                beams.insertLast(path);
            }
    }

    int lamps()
    {
        int n = 0;
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
                if (at(x, y) == "o")
                    n++;
        return n;
    }

    string state()
    {
        string s = formatInt(px) + "," + formatInt(py);
        for (uint i = 0; i < mirrorX.length(); i++)
            s += "," + formatInt(mirrorX[i]) + "," + formatInt(mirrorY[i]);
        return s;
    }

    void restore(const string &in s)
    {
        array<string>@ p = s.split(",");
        px = int(parseInt(p[0]));
        py = int(parseInt(p[1]));
        for (uint i = 0; i < mirrorX.length(); i++)
        {
            mirrorX[i] = int(parseInt(p[2 + i * 2]));
            mirrorY[i] = int(parseInt(p[3 + i * 2]));
        }
    }

    // A step: onto grass, or pushing a mirror ahead onto grass.
    void step(int dx, int dy)
    {
        if (won)
            return;
        if (dx != 0)
            facing = dx;
        int nx = px + dx, ny = py + dy;
        if (at(nx, ny) != ".")
        {
            Sfx::thud().play(0.4f, 0, 1.6f);
            return;
        }
        int m = mirrorAt(nx, ny);
        string before = state();
        if (m >= 0)
        {
            int bx = nx + dx, by = ny + dy;
            if (at(bx, by) != "." || mirrorAt(bx, by) >= 0)
            {
                Sfx::thud().play(0.4f, 0, 1.6f);
                return;
            }
            mirrorX[m] = bx;
            mirrorY[m] = by;
            Sfx::crunch().play(0.6f, 0, 0.8f);
        }
        else
            Sfx::step().play(0.7f);
        undo.insertLast(before);
        px = nx;
        py = ny;
        moves++;
        int wasLit = int(lit.length());
        shine();
        if (int(lit.length()) > wasLit)
            Sfx::open().play(0.7f);
        if (int(lit.length()) == lamps())
        {
            won = true;
            wonAt = t;
            Garden::done(level, moves);
            Garden::reach(level + 1);
            Sfx::win().play();
        }
    }

    void takeBack()
    {
        if (undo.length() == 0 || won)
            return;
        restore(undo[undo.length() - 1]);
        undo.removeLast();
        moves--;
        shine();
        Sfx::pop().play(0.5f);
    }

    void again()
    {
        start();
        Sfx::select().play();
    }

    // --- Where things are on the screen ---
    float cell = 48, left = 0, top = 0;

    void place(Canvas@ c)
    {
        cell = min((c.width - 80) / float(width), (720 - 170) / float(height));
        cell = min(cell, 72.0f);
        left = (c.width - cell * float(width)) / 2;
        top = 110 + (720 - 170 - cell * float(height)) / 2;
    }

    Vec2 middle(float x, float y) { return Vec2(left + (x + 0.5f) * cell, top + (y + 0.5f) * cell); }

    void update(float dt)
    {
        t += dt;
        walkX += (float(px) - walkX) * min(1.0f, dt * 18);
        walkY += (float(py) - walkY) * min(1.0f, dt * 18);
        if (won)
        {
            if (t - wonAt > 0.8f && (Input::pressed("accept") || Input::pressed("fire") || clicked()))
                next();
            if (Input::pressed("cancel"))
                Screens::pop();
            return;
        }
        if (Input::repeated("up")) step(0, -1);
        else if (Input::repeated("down")) step(0, 1);
        else if (Input::repeated("left")) step(-1, 0);
        else if (Input::repeated("right")) step(1, 0);
        if (Input::pressed("alternate") || Input::key("Z") && keyOnce("Z") || Input::key("Backspace") && keyOnce("Backspace"))
            takeBack();
        if (Input::key("R") && keyOnce("R") || Input::padButton(0, 5) && keyOnce("Back"))
            again();
        if (Input::pressed("cancel"))
            Screens::pop();
        // A click or a tap: on a square beside the keeper, a step there; on the buttons, what they say.
        if (clicked())
        {
            Vec2 m = Input::mouse;
            if (m.y > 660 && m.x > c_width - 380 && m.x < c_width - 200) takeBack();
            else if (m.y > 660 && m.x >= c_width - 200) again();
            else
            {
                float gx = (m.x - left) / cell - 0.5f - float(px), gy = (m.y - top) / cell - 0.5f - float(py);
                if (abs(gx) > abs(gy)) step(gx > 0 ? 1 : -1, 0);
                else if (abs(gy) > 0.5f) step(0, gy > 0 ? 1 : -1);
            }
        }
    }

    float c_width = 1280;
    array<string> heldKeys;

    // A key's first moment down, not every step it is held.
    bool keyOnce(const string &in name)
    {
        if (heldKeys.find(name) >= 0)
            return false;
        heldKeys.insertLast(name);
        return true;
    }

    void releaseKeys()
    {
        for (int i = int(heldKeys.length()) - 1; i >= 0; i--)
        {
            string k = heldKeys[i];
            bool down = k == "Back" ? Input::padButton(0, 5) : Input::key(k);
            if (!down)
                heldKeys.removeAt(i);
        }
    }

    bool clicked()
    {
        bool down = Input::mouseDown(0);
        bool now = down && !wasMouse;
        wasMouse = down;
        return now;
    }

    void next()
    {
        Sfx::select().play();
        if (level + 1 < int(Garden::levels.length()))
        {
            level++;
            Garden::choose(level);
            start();
        }
        else
            Screens::replace("credits");
    }

    // --- Drawing ---

    void draw(Canvas@ c)
    {
        releaseKeys();
        c.designHeight(720);
        c_width = c.width;
        Garden::sky(c, t);
        place(c);
        drawGround(c);
        drawBeams(c);
        drawThings(c);
        drawKeeper(c);
        drawTop(c);
        if (won)
            drawWon(c);
    }

    void drawGround(Canvas@ c)
    {
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
            {
                float sx = left + float(x) * cell, sy = top + float(y) * cell;
                string g = at(x, y);
                if (g == "#")
                {
                    // A hedge: dark leaves, rounded, a little lighter on top.
                    c.roundRect(sx + 1, sy + 1, cell - 2, cell - 2, cell * 0.22f, Color(0.06f, 0.18f, 0.1f));
                    c.roundRect(sx + 4, sy + 3, cell - 8, cell * 0.45f, cell * 0.18f, Color(0.09f, 0.25f, 0.13f));
                    for (int k = 0; k < 3; k++)
                        c.circle(sx + cell * (0.25f + 0.25f * float(k)), sy + cell * (0.3f + 0.12f * float((x + y + k) % 3)), cell * 0.06f, Color(0.13f, 0.32f, 0.17f));
                    continue;
                }
                bool shade = (x + y) % 2 == 0;
                c.rect(sx, sy, cell, cell, shade ? Color(0.1f, 0.2f, 0.13f) : Color(0.09f, 0.18f, 0.12f));
                if (g == "~")
                {
                    c.rect(sx, sy, cell, cell, Color(0.06f, 0.12f, 0.26f));
                    float r = sin(t * 1.5f + float(x) * 0.8f + float(y) * 1.3f);
                    c.line(sx + cell * 0.2f, sy + cell * (0.45f + 0.06f * r), sx + cell * 0.55f, sy + cell * (0.45f + 0.06f * r), 2, Color(0.3f, 0.45f, 0.75f, 0.4f));
                    c.line(sx + cell * 0.45f, sy + cell * (0.7f - 0.05f * r), sx + cell * 0.8f, sy + cell * (0.7f - 0.05f * r), 2, Color(0.3f, 0.45f, 0.75f, 0.3f));
                }
                else if ((x * 7 + y * 13) % 5 == 0)
                {
                    // A tuft of grass.
                    c.line(sx + cell * 0.3f, sy + cell * 0.7f, sx + cell * 0.27f, sy + cell * 0.55f, 2, Color(0.16f, 0.32f, 0.2f));
                    c.line(sx + cell * 0.35f, sy + cell * 0.7f, sx + cell * 0.38f, sy + cell * 0.52f, 2, Color(0.16f, 0.32f, 0.2f));
                }
            }
    }

    void drawBeams(Canvas@ c)
    {
        float flicker = 0.85f + 0.15f * sin(t * 9);
        for (uint b = 0; b < beams.length(); b++)
        {
            array<Vec2>@ path = beams[b];
            for (uint i = 0; i + 1 < path.length(); i++)
            {
                Vec2 a = middle(path[i].x, path[i].y), z = middle(path[i + 1].x, path[i + 1].y);
                c.line(a.x, a.y, z.x, z.y, cell * 0.42f, Color(1, 0.75f, 0.3f, 0.12f * flicker));
                c.line(a.x, a.y, z.x, z.y, cell * 0.18f, Color(1, 0.85f, 0.45f, 0.35f * flicker));
                c.line(a.x, a.y, z.x, z.y, cell * 0.06f, Color(1, 0.97f, 0.8f, 0.9f));
            }
        }
    }

    void drawThings(Canvas@ c)
    {
        for (int y = 0; y < height; y++)
            for (int x = 0; x < width; x++)
            {
                string g = at(x, y);
                Vec2 m = middle(x, y);
                if (isLantern(g))
                {
                    c.glow(m.x, m.y, cell * 0.9f, Color(1, 0.7f, 0.25f, 0.35f));
                    c.rect(m.x - cell * 0.05f, m.y, cell * 0.1f, cell * 0.42f, Color(0.15f, 0.12f, 0.1f));
                    c.roundRect(m.x - cell * 0.2f, m.y - cell * 0.28f, cell * 0.4f, cell * 0.4f, cell * 0.06f, Color(0.2f, 0.16f, 0.12f));
                    c.roundRect(m.x - cell * 0.14f, m.y - cell * 0.22f, cell * 0.28f, cell * 0.28f, cell * 0.04f, Color(1, 0.85f, 0.45f));
                    // Which way it shines.
                    int dx = g == ">" ? 1 : g == "<" ? -1 : 0, dy = g == "v" ? 1 : g == "^" ? -1 : 0;
                    c.circle(m.x + float(dx) * cell * 0.3f, m.y - cell * 0.08f + float(dy) * cell * 0.3f, cell * 0.06f, Color(1, 0.95f, 0.7f));
                }
                else if (g == "o")
                {
                    bool on = lit.find(y * width + x) >= 0;
                    if (on)
                    {
                        float pulse = 0.85f + 0.15f * sin(t * 3 + float(x));
                        c.glow(m.x, m.y - cell * 0.1f, cell * 1.4f * pulse, Color(1, 0.8f, 0.35f, 0.45f));
                    }
                    c.rect(m.x - cell * 0.04f, m.y - cell * 0.05f, cell * 0.08f, cell * 0.5f, Color(0.12f, 0.12f, 0.14f));
                    c.circle(m.x, m.y - cell * 0.12f, cell * 0.2f, on ? Color(1, 0.88f, 0.5f) : Color(0.22f, 0.25f, 0.32f));
                    c.ring(m.x, m.y - cell * 0.12f, cell * 0.2f, 2, Color(0.1f, 0.1f, 0.12f));
                }
            }
        for (uint i = 0; i < mirrorX.length(); i++)
        {
            Vec2 m = middle(mirrorX[i], mirrorY[i]);
            c.circle(m.x, m.y + cell * 0.05f, cell * 0.36f, Color(0.32f, 0.33f, 0.38f));
            c.circle(m.x, m.y, cell * 0.33f, Color(0.45f, 0.47f, 0.53f));
            float d = cell * 0.3f;
            bool slash = mirrorKind[i] == "/";
            float ax = m.x - d, ay = slash ? m.y + d : m.y - d, zx = m.x + d, zy = slash ? m.y - d : m.y + d;
            c.line(ax, ay, zx, zy, cell * 0.14f, Color(0.2f, 0.22f, 0.28f));
            c.line(ax, ay, zx, zy, cell * 0.08f, Color(0.85f, 0.92f, 1));
        }
    }

    void drawKeeper(Canvas@ c)
    {
        Vec2 m = middle(walkX, walkY);
        float bob = abs(sin(t * 6)) * cell * 0.03f * (abs(walkX - float(px)) + abs(walkY - float(py)) > 0.05f ? 3 : 1);
        c.ellipse(m.x, m.y + cell * 0.36f, cell * 0.24f, cell * 0.07f, Color(0, 0, 0, 0.35f));
        // A coat, a face, a hat with a brim.
        c.roundRect(m.x - cell * 0.18f, m.y - cell * 0.05f - bob, cell * 0.36f, cell * 0.4f, cell * 0.1f, Color(0.35f, 0.25f, 0.5f));
        c.circle(m.x, m.y - cell * 0.14f - bob, cell * 0.15f, Color(0.95f, 0.8f, 0.65f));
        c.circle(m.x + float(facing) * cell * 0.06f, m.y - cell * 0.15f - bob, cell * 0.025f, Color(0.1f, 0.1f, 0.15f));
        c.rect(m.x - cell * 0.22f, m.y - cell * 0.27f - bob, cell * 0.44f, cell * 0.05f, Color(0.15f, 0.12f, 0.2f));
        c.roundRect(m.x - cell * 0.12f, m.y - cell * 0.45f - bob, cell * 0.24f, cell * 0.2f, cell * 0.04f, Color(0.15f, 0.12f, 0.2f));
        // A small lantern of their own, swinging.
        float sx = m.x + float(facing) * cell * 0.24f, sy = m.y + cell * 0.12f - bob + sin(t * 4) * cell * 0.02f;
        c.glow(sx, sy, cell * 0.35f, Color(1, 0.8f, 0.4f, 0.25f));
        c.circle(sx, sy, cell * 0.06f, Color(1, 0.88f, 0.55f));
    }

    void drawTop(Canvas@ c)
    {
        c.text(font, "Garden " + formatInt(level + 1) + ": " + Garden::levels[level].name, 40, 30, Color(1, 0.88f, 0.6f));
        int best = Garden::best(level);
        string lamps = formatInt(lit.length()) + " of " + formatInt(this.lamps()) + " lamps lit";
        c.text(small, lamps + "      " + formatInt(moves) + (moves == 1 ? " move" : " moves") + (best > 0 ? "      best " + formatInt(best) : ""), 40, 70, Color(0.75f, 0.8f, 0.95f));
        // Buttons a mouse or a finger can use.
        button(c, "Undo", c.width - 380, 668);
        button(c, "Again", c.width - 200, 668);
        c.text(small, "Arrows or stick: walk     X or Z: undo     R: again", 40, 680, Color(0.55f, 0.6f, 0.75f));
    }

    void button(Canvas@ c, const string &in text, float x, float y)
    {
        c.roundRect(x, y, 160, 40, 10, Color(0.15f, 0.19f, 0.32f, 0.9f));
        c.text(small, text, x + 80, y + 9, White, AlignCenter);
    }

    void drawWon(Canvas@ c)
    {
        float k = min(1.0f, (t - wonAt) / 0.5f);
        c.rect(0, 0, c.width, 720, Color(0, 0, 0, 0.45f * k));
        float y = 260 - (1 - k) * 30;
        c.roundRect(c.width / 2 - 300, y, 600, 200, 18, Color(0.1f, 0.12f, 0.22f, 0.95f * k));
        c.text(big, "The garden is lit", c.width / 2, y + 30, Color(1, 0.85f, 0.45f, k), AlignCenter);
        int best = Garden::best(level);
        c.text(font, formatInt(moves) + " moves" + (best == moves ? ", the fewest yet" : ", the fewest " + formatInt(best)), c.width / 2, y + 100, Color(0.85f, 0.88f, 1, k), AlignCenter);
        bool last = level + 1 >= int(Garden::levels.length());
        c.text(small, last ? "Every garden is lit. A to see who made it" : "A or a click: the next garden", c.width / 2, y + 150, Color(0.6f, 0.65f, 0.8f, k), AlignCenter);
    }
}
