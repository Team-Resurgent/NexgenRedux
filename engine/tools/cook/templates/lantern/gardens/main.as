// {{TITLE}}: every garden, those reached to be played again, with the fewest moves each was lit in. Those not yet
// reached wait.

#include "shared:sfx.as"
#include "shared:garden.as"

class Gardens : Screen
{
    float t = 0;
    Widget@ wasFocused;

    void onEnter()
    {
        Garden::load();
        Widget@ page = Ui::root;
        page.pad(80, 60, 80, 50);
        page.gap = 24;
        page.label("Gardens", "title");
        Widget@ grid = page.grid(4, 20);
        int reached = Garden::reached();
        for (uint i = 0; i < Garden::levels.length(); i++)
        {
            int best = Garden::best(int(i));
            string text = formatInt(i + 1) + ". " + Garden::levels[i].name + (best > 0 ? "\n" + formatInt(best) + " moves" : "");
            Widget@ b = grid.button(text, WidgetEvent(this.onChoose));
            b.id = formatInt(i);
            b.width = 260;
            b.height = 96;   // room for the name and the moves, one above the other
            b.enabled = int(i) <= reached;
        }
        page.space();
        page.button("Back", WidgetEvent(this.onBack)).width = 200;
        grid.child(reached < int(Garden::levels.length()) ? reached : 0).focus();
    }

    void onChoose(Widget@ w)
    {
        Sfx::select().play();
        Garden::choose(int(parseInt(w.id)));
        Screens::replace("play");
    }

    void onBack(Widget@ w) { Sfx::select().play(); Screens::pop(); }

    void update(float dt)
    {
        t += dt;
        if (Ui::focused !is wasFocused)
        {
            if (wasFocused !is null) Sfx::blip().play();
            @wasFocused = Ui::focused;
        }
        if (!Ui::busy && Input::pressed("cancel"))
            Screens::pop();
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        Garden::sky(c, t);
        Ui::draw(c);
    }
}
