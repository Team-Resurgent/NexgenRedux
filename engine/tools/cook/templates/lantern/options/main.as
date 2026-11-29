// {{TITLE}}: options. The volumes, and whether pads rumble, are the engine's settings, kept between runs by it; the
// gardens reached can be forgotten, to begin again. Cancel goes back.

#include "shared:sfx.as"
#include "shared:garden.as"

class Options : Screen
{
    float t = 0;

    void onEnter()
    {
        Widget@ page = Ui::root;
        page.pad(80, 60, 80, 50);
        page.gap = 16;
        page.label("Options", "title");
        Widget@ panel = page.panel();
        panel.width = 640;
        row(panel, "Volume").slider(Audio::masterVolume, 0, 1, WidgetEvent(this.onVolume)).step = 0.05f;
        row(panel, "Music").slider(Audio::volume(BusMusic), 0, 1, WidgetEvent(this.onMusic)).step = 0.05f;
        row(panel, "Rumble").toggle("", Input::rumbleOn, WidgetEvent(this.onRumble));
        row(panel, "Gardens").button("Forget those reached", WidgetEvent(this.onForget));
        page.button("Back", WidgetEvent(this.onBack)).width = 200;
        panel.focus();
    }

    // A row of the panel: what it is, and room for the control.
    Widget@ row(Widget@ panel, const string &in name)
    {
        Widget@ r = panel.row(20);
        r.label(name).width = 200;
        Widget@ rest = r.row();
        rest.grow = 1;
        return rest;
    }

    void onVolume(Widget@ w) { Sfx::select().play(); Audio::masterVolume = w.value; }
    void onMusic(Widget@ w) { Sfx::select().play(); Audio::setVolume(BusMusic, w.value); }
    void onRumble(Widget@ w)
    {
        Sfx::select().play();
        Input::rumbleOn = w.checked;
        Input::rumble(0.5f, 0.2f);   // so that it can be felt
    }
    void onForget(Widget@ w)
    {
        if (!Window::ask("{{TITLE}}", "Forget every garden reached, and the fewest moves?") && Window::available)
            return;
        Sfx::lose().play();
        Save::remove("reached");
        Save::remove("chosen");
        for (uint i = 0; i < 100; i++)
            Save::remove("best" + formatInt(i));
        w.text = "Forgotten";
        w.enabled = false;
    }
    void onBack(Widget@ w) { Sfx::select().play(); Screens::pop(); }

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

    void update(float dt)
    {
        t += dt;
        blip();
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
