// {{TITLE}}: options. The volumes, and whether pads rumble, are the engine's settings, kept between runs by it; the
// difficulty is the game's own, kept with Save. Cancel goes back.

class Options : Screen
{
    array<string> difficulties = { "Gentle", "Fair", "Fierce" };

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
        int difficulty = int(parseInt(Save::get("difficulty", "1")));
        row(panel, "Difficulty").choice(difficulties, difficulty, WidgetEvent(this.onDifficulty));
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

    void onVolume(Widget@ w) { Audio::masterVolume = w.value; }
    void onMusic(Widget@ w) { Audio::setVolume(BusMusic, w.value); }
    void onRumble(Widget@ w)
    {
        Input::rumbleOn = w.checked;
        Input::rumble(0.5f, 0.2f);   // so that it can be felt
    }
    void onDifficulty(Widget@ w) { Save::set("difficulty", formatInt(w.chosen)); }
    void onBack(Widget@ w) { Screens::pop(); }

    void update(float dt)
    {
        if (!Ui::busy && Input::pressed("cancel"))
            Screens::pop();
    }

    void draw(Canvas@ c)
    {
        c.designHeight(720);
        c.gradient(0, 0, c.width, 720, Color(0.1f, 0.14f, 0.26f), Color(0.04f, 0.05f, 0.09f));
        Ui::draw(c);
    }
}
