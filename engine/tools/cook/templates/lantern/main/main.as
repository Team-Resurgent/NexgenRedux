// {{TITLE}}: the title. Play goes on from the last garden reached; Gardens lists them all; Options and Credits. The
// music starts here and plays on through every screen.

#include "shared:sfx.as"
#include "shared:garden.as"

class Title : Screen
{
    Font@ huge = Assets::font("engine:freesans.sfn", 84);
    Font@ font = Assets::font("engine:freesans.sfn", 26);
    Sound@ tune = Assets::sound("shared:music/night.mod");
    float t = 0;
    Widget@ wasFocused;

    void onEnter()
    {
        Garden::load();
        Garden::music(tune);
        Widget@ page = Ui::root;
        page.pad(80, 300, 80, 50);
        page.gap = 12;
        Widget@ menu = page.column(12);
        menu.width = 360;
        int reached = Garden::reached();
        bool begun = reached > 0 || Garden::best(0) > 0;
        menu.button(begun ? "Carry on" : "Play", WidgetEvent(this.onPlay));
        menu.button("Gardens", WidgetEvent(this.onGardens));
        menu.button("Options", WidgetEvent(this.onOptions));
        menu.button("Credits", WidgetEvent(this.onCredits));
        page.space();
        page.label("Escape or Start opens the engine's menu, which can quit.", "small");
        menu.child(0).focus();
    }

    void onPlay(Widget@ w)
    {
        Sfx::select().play();
        int reached = Garden::reached();
        Garden::choose(reached < int(Garden::levels.length()) ? reached : 0);
        Screens::push("play");
    }

    void onGardens(Widget@ w) { Sfx::select().play(); Screens::push("gardens"); }
    void onOptions(Widget@ w) { Sfx::select().play(); Screens::push("options"); }
    void onCredits(Widget@ w) { Sfx::select().play(); Screens::push("credits"); }

    void update(float dt)
    {
        t += dt;
        if (Ui::focused !is wasFocused)
        {
            if (wasFocused !is null) Sfx::blip().play();
            @wasFocused = Ui::focused;
        }
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        Garden::sky(c, t);
        // A lantern on a post, and its light.
        float x = c.width * 0.72f, y = 330 + sin(t * 1.1f) * 4;
        c.glow(x, y, 260, Color(1, 0.7f, 0.3f, 0.22f));
        c.glow(x, y, 90, Color(1, 0.8f, 0.4f, 0.5f));
        c.rect(x - 5, y + 30, 10, 300, Color(0.08f, 0.07f, 0.09f));
        c.roundRect(x - 34, y - 40, 68, 76, 8, Color(0.12f, 0.1f, 0.09f));
        c.roundRect(x - 24, y - 30, 48, 56, 6, Color(1, 0.86f, 0.5f));
        c.rect(x - 44, y - 50, 88, 12, Color(0.12f, 0.1f, 0.09f));
        // The hedge at the foot of the screen.
        for (int i = 0; i < 30; i++)
            c.circle(float(i) * c.width / 28, 700 + sin(float(i) * 1.7f) * 12, 60, Color(0.05f, 0.14f, 0.08f));
        c.text(huge, "{{TITLE}}", 80, 110, Color(1, 0.88f, 0.6f));
        c.text(font, "Light every lamp in the garden", 84, 210, Color(0.7f, 0.76f, 0.95f));
        Ui::draw(c);
    }
}
