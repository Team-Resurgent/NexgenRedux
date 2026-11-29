// {{TITLE}}: the title menu, made of the engine's widgets: a gamepad, the keys and a mouse all work it. Each button
// opens another screen; change what they say or add more. How the widgets look and sound is the game's theme:
// shared/theme.json.

#include "shared:sfx.as"   // sounds made by script, until the game has its own

class Title : Screen
{
    float t = 0;

    void onEnter()
    {
        Widget@ page = Ui::root;
        page.pad(80, 70, 80, 50);
        page.gap = 14;
        page.label("{{TITLE}}", "title");
        page.label("A game to start from", "small");
        page.space();
        Widget@ menu = page.column(12);
        menu.width = 360;
        menu.button("Play", WidgetEvent(this.onPlay));
        menu.button("Options", WidgetEvent(this.onOptions));
        menu.button("Credits", WidgetEvent(this.onCredits));
        page.space();
        page.label("Escape or Start opens the engine's menu, which can quit.", "small");
        menu.child(0).focus();
    }

    void onPlay(Widget@ w) { Sfx::select().play(); Screens::push("play"); }
    void onOptions(Widget@ w) { Sfx::select().play(); Screens::push("options"); }
    void onCredits(Widget@ w) { Sfx::select().play(); Screens::push("credits"); }

    Widget@ wasFocused;

    // A blip as the focus moves to another widget.
    void blip()
    {
        if (Ui::focused !is wasFocused)
        {
            if (wasFocused !is null) Sfx::blip().play();
            @wasFocused = Ui::focused;
        }
    }

    void update(float dt) { blip(); t += dt; }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        c.gradient(0, 0, c.width, 720, Color(0.1f, 0.14f, 0.26f), Color(0.04f, 0.05f, 0.09f));
        // Something slow behind the menu.
        for (int i = 0; i < 7; i++)
        {
            float a = t * 0.15f + float(i) * 0.9f;
            c.circle(c.width * 0.72f + cos(a) * 220, 360 + sin(a * 1.4f) * 200, 70 + float(i) * 12, Color(0.35f, 0.55f, 1, 0.07f));
        }
        Ui::draw(c);
    }
}
