// {{TITLE}}: what every screen shares. The gardens, read from shared/levels.txt; which have been reached and the
// fewest moves each was done in, kept with Save; and the music, which plays on from screen to screen.

namespace Garden
{
    class Level
    {
        string name;
        array<string> rows;
    }

    array<Level@> levels;

    // The gardens, read once: each begins with a line of ; and its name; lines of // are notes.
    void load()
    {
        if (levels.length() > 0)
            return;
        array<string>@ lines = Assets::read("shared:levels.txt").split("\n");
        Level@ now = null;
        for (uint i = 0; i < lines.length(); i++)
        {
            string line = lines[i];
            if (line.length() > 0 && line.substr(line.length() - 1) == "\r")
                line = line.substr(0, line.length() - 1);
            if (line.findFirst("//") == 0)
                continue;
            if (line.findFirst(";") == 0)
            {
                @now = Level();
                now.name = line.substr(1);
                while (now.name.length() > 0 && now.name.substr(0, 1) == " ")
                    now.name = now.name.substr(1);
                levels.insertLast(now);
            }
            else if (now !is null && line.length() > 0)
                now.rows.insertLast(line);
        }
    }

    // How far the player has come: the gardens up to this one can be played.
    int reached() { return int(parseInt(Save::get("reached", "0"))); }
    void reach(int level)
    {
        if (level > reached())
            Save::set("reached", formatInt(level));
    }

    // The fewest moves a garden was done in, or 0 if it hasn't been.
    int best(int level) { return int(parseInt(Save::get("best" + formatInt(level), "0"))); }
    void done(int level, int moves)
    {
        if (best(level) == 0 || moves < best(level))
            Save::set("best" + formatInt(level), formatInt(moves));
    }

    // The garden to play, chosen in one screen and played in another.
    int chosen() { return int(parseInt(Save::get("chosen", "0"))); }
    void choose(int level) { Save::set("chosen", formatInt(level)); }

    // The music: started once, and kept playing as screens open and close.
    void music(Sound@ tune)
    {
        if (!Audio::kept.playing && tune !is null)
            tune.playMusic(0.75f, 2).keep();
    }

    // A night sky, the same behind every screen: deep blue, stars, and fireflies drifting.
    void sky(Canvas@ c, float t)
    {
        c.gradient(0, 0, c.width, 720, Color(0.05f, 0.07f, 0.16f), Color(0.02f, 0.03f, 0.06f));
        for (int i = 0; i < 60; i++)
        {
            float x = float((i * 7919) % 1280) / 1280 * c.width, y = float((i * 104729) % 420);
            float twinkle = 0.4f + 0.3f * sin(t * (0.7f + float(i % 5) * 0.3f) + float(i));
            c.circle(x, y, i % 7 == 0 ? 1.6f : 1.0f, Color(0.8f, 0.85f, 1, twinkle));
        }
        for (int i = 0; i < 14; i++)
        {
            float a = t * (0.13f + float(i % 4) * 0.05f) + float(i) * 1.7f;
            float x = c.width * (0.5f + 0.45f * sin(a * 1.3f + float(i))), y = 420 + 220 * sin(a * 0.9f + float(i) * 0.5f);
            float on = 0.5f + 0.5f * sin(t * 2.3f + float(i) * 2.1f);
            c.glow(x, y, 14, Color(1, 0.85f, 0.35f, 0.25f * on));
            c.circle(x, y, 2, Color(1, 0.95f, 0.6f, 0.8f * on));
        }
    }
}
