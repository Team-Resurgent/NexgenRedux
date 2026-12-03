using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// A theme's colours, changed while a page drawn in them is seen, as everyone sees it or as eyes that see colour
// differently do, with whether its text can be read and whether what is chosen stands out.
public partial class ThemeWindow : Window
{
    private ThemeFile _theme = new();
    private Sight.Kind _sight = Sight.Kinds[0];
    private bool _changed;
    private readonly Dictionary<string, (Border Swatch, TextBox Hex, TextBlock Note, Border Row)> _rows = new();

    // What must be read on what (with what it is drawn over), and how much contrast it needs.
    private static readonly (string What, string Front, string Back, double Need)[] Reading =
    [
        ("Text on a page", "text", "panel", 4.5),
        ("Titles and headings", "strong", "panel", 3),
        ("Small text", "dim", "panel", 4.5),
        ("Warnings", "warning", "panel", 4.5),
        ("Text on a control", "text", "control", 4.5),
        ("A hint in an empty field", "hint", "control", 4.5),
        ("Text on a focused control", "strong", "raised", 4.5),
        ("Text on a chosen button", "onAccent", "accent", 4.5),
        ("Line round a focused control", "accent", "control", 3),
        ("A slider's fill on its track", "accent", "track", 3),
    ];

    // Colours that mean different things, which must not look alike.
    private static readonly (string What, string A, string B)[] Apart =
    [
        ("Chosen and warning", "accent", "warning"),
        ("Chosen button and plain one", "accent", "control"),
        ("Slider's fill and track", "accent", "track"),
        ("Warning and text", "warning", "text"),
    ];

    public ThemeWindow()
    {
        InitializeComponent();
        foreach (Sight.Kind kind in Sight.Kinds)
        {
            ComboBoxItem item = new() { Content = kind.Name };
            ToolTip.SetTip(item, kind.About);
            SightBox.Items.Add(item);
        }
        SightBox.SelectedIndex = 0;
        SightBox.SelectionChanged += (_, _) =>
        {
            _sight = Sight.Kinds[Math.Max(0, SightBox.SelectedIndex)];
            Refresh();
        };
        OpenButton.Click += async (_, _) => await Open();
        NewButton.Click += (_, _) => Use(new ThemeFile(), "A new theme: the engine's own colours");
        SaveButton.Click += async (_, _) => await Save(false);
        SaveAsButton.Click += async (_, _) => await Save(true);
        MakeSwatches();
        Scroller.SizeChanged += (_, _) => Place();
        Scroller.AddHandler(PointerWheelChangedEvent, (_, e) =>
        {
            if (e.KeyModifiers.HasFlag(KeyModifiers.Control))
            {
                _zoom = Math.Clamp((_zoom > 0 ? _zoom : _fitted) * Math.Pow(1.15, e.Delta.Y), 0.2, 4);
                Place();
                e.Handled = true;
            }
        }, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        Scroller.DoubleTapped += (_, _) =>
        {
            _zoom = 0;
            Place();
        };
        Use(new ThemeFile(), "The engine's own colours: open a theme to change it");
    }

    public void Open(string path)
    {
        try
        {
            ThemeFile theme = ThemeFile.Load(path);
            Use(theme, $"{Path.GetFileName(path)}: {theme.Colors.Count} of the {ThemeFile.Names.Length} colours named in it, the rest the engine's own");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException)
        {
            Say($"{Path.GetFileName(path)}: {e.Message}", true);
        }
    }

    private async Task Open()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A theme",
            FileTypeFilter = [new FilePickerFileType("Themes") { Patterns = ["*.json"] }, FilePickerFileTypes.All],
        });
        if (files.Count > 0 && files[0].TryGetLocalPath() is { } path)
        {
            Open(path);
        }
    }

    private async Task Save(bool elsewhere)
    {
        string? path = elsewhere ? null : _theme.Path;
        if (path is null)
        {
            IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
            {
                Title = "Save the theme",
                SuggestedFileName = "theme.json",
                DefaultExtension = "json",
                FileTypeChoices = [new FilePickerFileType("Themes") { Patterns = ["*.json"] }],
            });
            path = file?.TryGetLocalPath();
            if (path is null)
            {
                return;
            }
        }
        try
        {
            _theme.Save(path);
            _changed = false;
            ShowFile();
            Say($"Saved {Path.GetFileName(path)}", false);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Say(e.Message, true);
        }
    }

    private void Use(ThemeFile theme, string said)
    {
        _theme = theme;
        _changed = false;
        foreach ((string name, _, _) in ThemeFile.Names)
        {
            ShowSwatch(name);
        }
        ShowPicker();
        ShowFile();
        Refresh();
        Say(said, false);
    }

    private void ShowFile()
    {
        FileText.Text = (_theme.Path ?? "Not saved yet") + (_changed ? "  (changed)" : "");
        Title = "Nexgen Cook: theme" + (_theme.Path is null ? "" : " - " + Path.GetFileName(_theme.Path)) + (_changed ? " *" : "");
    }

    private void Say(string text, bool wrong)
    {
        Status.Text = text;
        Status.Wrong = wrong;
    }

    // --- The colours: a swatch to choose from, its value, and what it is for ---

    private string _chosen = "accent";
    private bool _showing;   // the picker being set, not changed

    private void MakeSwatches()
    {
        foreach ((string name, string usedFor, _) in ThemeFile.Names)
        {
            Border swatch = new() { Width = 40, Height = 30, CornerRadius = new CornerRadius(6), BorderBrush = new SolidColorBrush(Color.FromArgb(0x40, 255, 255, 255)), BorderThickness = new Thickness(1), VerticalAlignment = VerticalAlignment.Center };
            TextBox hex = new() { Width = 100, VerticalAlignment = VerticalAlignment.Center, FontFamily = new FontFamily("Consolas,Menlo,monospace") };
            ToolTip.SetTip(hex, "#rrggbb, or #rrggbbaa to see through it");
            hex.LostFocus += (_, _) => TakeHex(name, hex);
            hex.KeyDown += (_, e) =>
            {
                if (e.Key == Key.Enter)
                {
                    TakeHex(name, hex);
                }
            };
            hex.GotFocus += (_, _) => Choose(name);
            TextBlock note = new() { Classes = { "label" }, FontSize = 11, TextWrapping = TextWrapping.Wrap };
            StackPanel words = new() { Spacing = 1, VerticalAlignment = VerticalAlignment.Center };
            words.Children.Add(new TextBlock { Text = name, FontWeight = FontWeight.SemiBold });
            words.Children.Add(note);
            Grid grid = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*,Auto"), ColumnSpacing = 10 };
            grid.Children.Add(swatch);
            Grid.SetColumn(words, 1);
            grid.Children.Add(words);
            Grid.SetColumn(hex, 2);
            grid.Children.Add(hex);
            Border row = new() { Child = grid, Padding = new Thickness(6, 5), CornerRadius = new CornerRadius(8), Background = Brushes.Transparent, Cursor = new Cursor(StandardCursorType.Hand) };
            ToolTip.SetTip(row, usedFor + ": choose it to change it below");
            row.PointerPressed += (_, _) => Choose(name);
            Swatches.Children.Add(row);
            _rows[name] = (swatch, hex, note, row);
        }
        Picker.ColorChanged += (_, e) =>
        {
            if (!_showing && e.NewColor != _theme.Get(_chosen))
            {
                Change(_chosen, e.NewColor);
            }
        };
        Choose(_chosen);
    }

    private void Choose(string name)
    {
        _chosen = name;
        foreach ((string n, var r) in _rows)
        {
            r.Row.Background = n == name ? new SolidColorBrush(Color.FromRgb(0x24, 0x30, 0x4a)) : Brushes.Transparent;
        }
        ShowPicker();
    }

    private void ShowPicker()
    {
        _showing = true;
        Picker.Color = _theme.Get(_chosen);
        _showing = false;
    }

    private void TakeHex(string name, TextBox box)
    {
        if (ThemeFile.TryParse(box.Text ?? "", out Color c))
        {
            if (c != _theme.Get(name))
            {
                Change(name, c);
            }
        }
        else
        {
            Say($"{name}: \"{box.Text}\" isn't a colour: #rrggbb or #rrggbbaa", true);
            ShowSwatch(name);
        }
    }

    private void Change(string name, Color c)
    {
        _theme.Set(name, c);
        _changed = true;
        ShowSwatch(name);
        if (name == _chosen && Picker.Color != c)
        {
            ShowPicker();
        }
        ShowFile();
        Refresh();
        Say($"{name} is {ThemeFile.Hex(c)}", false);
    }

    private void ShowSwatch(string name)
    {
        (Border swatch, TextBox hex, TextBlock note, _) = _rows[name];
        Color c = _theme.Get(name);
        swatch.Background = new SolidColorBrush(c);
        hex.Text = ThemeFile.Hex(c);
        string usedFor = Array.Find(ThemeFile.Names, n => n.Name == name).For;
        note.Text = _theme.Colors.ContainsKey(name) ? usedFor : usedFor + " (the engine's own)";
    }

    // --- The page, and the checks, as the sight chosen sees them ---

    private void Refresh()
    {
        SightAbout.Text = _sight.Name + ": " + _sight.About;
        Page.Child = null;
        Page.Effect = _sight.Blurred ? new BlurEffect { Radius = 4 } : null;
        MakePage();
        ShowContrast();
        ShowSights();
    }

    // As a theme writes them, its alpha last: Avalonia's own Color.Parse puts it first.
    private static Color Rgba(string hex) => ThemeFile.TryParse(hex, out Color c) ? c : Colors.Magenta;

    // By name; "hint" is an empty field's, the text faded to 60% as the engine draws it.
    private Color Named(string name)
    {
        if (name != "hint")
        {
            return _theme.Get(name);
        }
        Color t = _theme.Get("text");
        return Color.FromArgb((byte)Math.Round(t.A * 0.6), t.R, t.G, t.B);
    }

    private Color Seen(string name) => Sight.See(_sight, Named(name));
    private Color Seen(Color c) => Sight.See(_sight, c);
    private IBrush Brush(string name) => new SolidColorBrush(Seen(name));
    private IBrush Brush(Color c) => new SolidColorBrush(Seen(c));

    // As the engine's own styles draw them (engine/ui/draw.cpp, engine/ui/theme.cpp), in its 720-high design, smaller: a
    // page of every kind of widget, and beside it what comes in front of a page, over the shade.
    private void MakePage()
    {
        const double k = 0.62;
        IBrush White(string ink) => new SolidColorBrush(Color.FromArgb(Seen(ink).A, 255, 255, 255));   // knobs are white, as see-through as the text
        TextBlock Words(string text, string color, double size, FontWeight? weight = null) =>
            new() { Text = text, Foreground = Brush(color), FontSize = size * k, FontWeight = weight ?? FontWeight.Normal, TextWrapping = TextWrapping.Wrap };
        TextBlock Label(string text, string color = "text", double size = 24) =>
            new() { Text = text, Foreground = Brush(color), FontSize = size * k, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        Border Box(Control inside, IBrush? back, string? line = null, double lineWidth = 0, double scale = 1, double radius = 12, double width = double.NaN, Thickness? padding = null, double minHeight = 50) => new()
        {
            Background = back,
            BorderBrush = line is null ? null : Brush(line),
            BorderThickness = new Thickness(lineWidth * k),
            CornerRadius = new CornerRadius(radius * k),
            Padding = padding ?? new Thickness(20 * k, 11 * k),
            MinHeight = minHeight * k,
            Width = width,
            Child = inside,
            RenderTransform = scale == 1 ? null : new ScaleTransform(scale, scale),
            BoxShadow = scale == 1 ? default : BoxShadows.Parse("0 4 14 0 #59000000"),
        };
        Border Control(Control inside, string back, string? line = null, double lineWidth = 0, double scale = 1, double width = double.NaN) =>
            Box(inside, Brush(back), line, lineWidth, scale, 12, width);
        Grid Track(double width, double fill, double thick)
        {
            Grid g = new() { Height = thick * k, VerticalAlignment = VerticalAlignment.Center, Width = width };
            g.Children.Add(new Border { Background = Brush("track"), CornerRadius = new CornerRadius(thick * 0.5 * k) });
            g.Children.Add(new Border { Background = Brush("accent"), CornerRadius = new CornerRadius(thick * 0.5 * k), HorizontalAlignment = HorizontalAlignment.Left, Width = fill * k });
            return g;
        }
        Grid Toggle(string text, bool on, string back)
        {
            Grid g = new() { ColumnDefinitions = new ColumnDefinitions("*,Auto") };
            g.Children.Add(new TextBlock { Text = text, Foreground = Brush("text"), FontSize = 24 * k, VerticalAlignment = VerticalAlignment.Center });
            Border sw = new()
            {
                Width = 54 * k, Height = 28 * k, CornerRadius = new CornerRadius(14 * k), Background = Brush(on ? "accent" : "track"),
                Child = new Border { Width = 20 * k, Height = 20 * k, CornerRadius = new CornerRadius(10 * k), Background = White("text"), HorizontalAlignment = on ? HorizontalAlignment.Right : HorizontalAlignment.Left, Margin = new Thickness(4 * k) },
            };
            Grid.SetColumn(sw, 1);
            g.Children.Add(sw);
            return g;
        }
        Grid Choice(string item, bool focused)
        {
            Grid g = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*,Auto") };
            double fade = focused ? 1 : 0.5;
            g.Children.Add(new TextBlock { Text = "◀", Foreground = Brush(focused ? "strong" : "text"), Opacity = fade, FontSize = 18 * k, VerticalAlignment = VerticalAlignment.Center });
            TextBlock t = Label(item, focused ? "strong" : "text");
            Grid.SetColumn(t, 1);
            g.Children.Add(t);
            TextBlock right = new() { Text = "▶", Foreground = Brush(focused ? "strong" : "text"), Opacity = fade, FontSize = 18 * k, VerticalAlignment = VerticalAlignment.Center };
            Grid.SetColumn(right, 2);
            g.Children.Add(right);
            return g;
        }

        // --- The page ---
        StackPanel page = new() { Spacing = 14 * k };
        page.Children.Add(Words("Options", "strong", 44));
        page.Children.Add(Words("Sound and screen", "strong", 30));
        page.Children.Add(Words("Text on a page reads like this, at the size most of it is drawn.", "text", 24));
        page.Children.Add(Words("Small text, for what matters less", "dim", 19));
        page.Children.Add(Words("A warning: this can't be undone", "warning", 24));

        // Tabs ("tab"): the one chosen on a control's colour, the rest dim.
        StackPanel tabs = new() { Orientation = Orientation.Horizontal, Spacing = 8 };
        tabs.Children.Add(Control(Label("Sound", "strong"), "control"));
        tabs.Children.Add(Box(Label("Screen", "dim"), null));
        tabs.Children.Add(Box(Label("Controls", "dim"), null));
        page.Children.Add(tabs);
        page.Children.Add(new Border { Height = 2 * k, Background = Brush(Rgba("#ffffff24")) });   // "line"

        // A slider, focused: its fill on its track, a white knob, and the line round it.
        Grid slider = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*"), ColumnSpacing = 20 * k };
        slider.Children.Add(Label("Music", "strong"));
        Grid track = Track(double.NaN, 230, 8);
        track.Children.Add(new Border { Width = 22 * k, Height = 22 * k, CornerRadius = new CornerRadius(11 * k), Background = White("strong"), HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(219 * k, -7 * k, 0, -7 * k) });
        Grid.SetColumn(track, 1);
        slider.Children.Add(track);
        page.Children.Add(Control(slider, "raised", "accent", 3));

        // Toggles, on and off; a choice ("choice"); a field being typed into.
        Grid two = new() { ColumnDefinitions = new ColumnDefinitions("*,*"), ColumnSpacing = 12 * k };
        two.Children.Add(Control(Toggle("Subtitles", true, "control"), "control"));
        Border off = Control(Toggle("Vibration", false, "control"), "control");
        Grid.SetColumn(off, 1);
        two.Children.Add(off);
        page.Children.Add(two);
        page.Children.Add(Control(Choice("Normal", false), "control"));
        page.Children.Add(Control(new TextBlock { Text = "Player one|", FontSize = 24 * k, Foreground = Brush("strong") }, "raised", "accent", 3));
        // An empty field shows its hint, faded; a secret one dots.
        Grid fields = new() { ColumnDefinitions = new ColumnDefinitions("*,*"), ColumnSpacing = 12 * k };
        fields.Children.Add(Control(new TextBlock { Text = "Your name", FontSize = 24 * k, Foreground = Brush("hint") }, "control"));
        Border secret = Control(new TextBlock { Text = "••••••", FontSize = 24 * k, Foreground = Brush("text") }, "control");
        Grid.SetColumn(secret, 1);
        fields.Children.Add(secret);
        page.Children.Add(fields);

        // Rows of a list ("row"), one focused, with the scroll bar ("bar") beside them.
        Grid list = new() { ColumnDefinitions = new ColumnDefinitions("*,Auto"), ColumnSpacing = 5 * k };
        StackPanel rows = new() { Spacing = 6 * k };
        foreach ((string name, bool focused) in new[] { ("Easy", false), ("Normal", true), ("Hard", false) })
        {
            rows.Children.Add(Box(new TextBlock { Text = name, Foreground = Brush(focused ? "strong" : "text"), FontSize = 24 * k }, focused ? Brush("raised") : Brush(Rgba("#ffffff0c")),
                focused ? "accent" : null, focused ? 3 : 0, radius: 10, padding: new Thickness(18 * k, 8 * k), minHeight: 0));
        }
        list.Children.Add(rows);
        Grid scroll = new() { Width = 5 * k };
        scroll.Children.Add(new Border { Background = Brush(Rgba("#ffffff10")), CornerRadius = new CornerRadius(2.5 * k) });
        scroll.Children.Add(new Border { Background = Brush(Rgba("#ffffff50")), CornerRadius = new CornerRadius(2.5 * k), VerticalAlignment = VerticalAlignment.Top, Height = 40 * k });
        Grid.SetColumn(scroll, 1);
        list.Children.Add(scroll);
        page.Children.Add(list);

        // Buttons: the focused one in the accent, a little larger; one the pointer is over; one plain; one disabled.
        StackPanel buttons = new() { Orientation = Orientation.Horizontal, Spacing = 12 * k, Margin = new Thickness(0, 6 * k, 0, 0) };
        buttons.Children.Add(Control(Label("Play", "onAccent"), "accent", scale: 1.03, width: 160 * k));
        buttons.Children.Add(Control(Label("Options"), "raised", width: 160 * k));
        buttons.Children.Add(Control(Label("Quit"), "control", width: 160 * k));
        buttons.Children.Add(Box(new TextBlock { Text = "Online", FontSize = 24 * k, HorizontalAlignment = HorizontalAlignment.Center, Foreground = Brush(Rgba("#8f9db870")) }, Brush(Rgba("#27304a70")), width: 160 * k));
        page.Children.Add(buttons);
        page.Children.Add(Track(double.NaN, 420, 14));   // "progress"

        // --- In front of a page: the shade over it, a dialog, a menu of quiet buttons, the keyboard's keys, a toast ---
        StackPanel front = new() { Spacing = 18 * k };
        StackPanel dialog = new() { Spacing = 20 * k };
        dialog.Children.Add(Words("Quit the game?", "strong", 30));
        dialog.Children.Add(Words("What isn't saved will be lost.", "text", 24));
        StackPanel answers = new() { Orientation = Orientation.Horizontal, Spacing = 12 * k, HorizontalAlignment = HorizontalAlignment.Right };
        answers.Children.Add(Control(Label("Quit", "onAccent"), "accent", scale: 1.03, width: 130 * k));
        answers.Children.Add(Control(Label("Stay"), "control", width: 130 * k));
        dialog.Children.Add(answers);
        front.Children.Add(Box(dialog, Brush("panel"), radius: 18, padding: new Thickness(32 * k), minHeight: 0));

        StackPanel menu = new() { Spacing = 4 * k };
        foreach ((string item, bool focused) in new[] { ("Copy", false), ("Paste", true), ("Delete", false) })
        {
            menu.Children.Add(Box(Label(item, focused ? "strong" : "text"), focused ? Brush("raised") : null, focused ? "accent" : null, focused ? 3 : 0));
        }
        front.Children.Add(Box(menu, Brush("panel"), radius: 14, padding: new Thickness(8 * k), minHeight: 0, width: 260 * k));

        StackPanel keys = new() { Spacing = 8 * k };
        foreach (string line in new[] { "QWERTY", "ASDFG" })
        {
            StackPanel row = new() { Orientation = Orientation.Horizontal, Spacing = 8 * k };
            foreach (char key in line)
            {
                bool focused = key == 'E';
                row.Children.Add(Box(Label(key.ToString(), focused ? "onAccent" : "text", 26), Brush(focused ? "accent" : "control"), scale: focused ? 1.03 : 1, width: 48 * k, padding: new Thickness(4 * k, 8 * k), minHeight: 48));
            }
            keys.Children.Add(row);
        }
        front.Children.Add(Box(keys, Brush("panel"), radius: 22, padding: new Thickness(20 * k), minHeight: 0, width: double.NaN));
        Border toast = Box(Label("Saved"), Brush("panel"), radius: 30, padding: new Thickness(28 * k, 14 * k), minHeight: 0);
        toast.HorizontalAlignment = HorizontalAlignment.Center;
        front.Children.Add(toast);

        _pagePart = new Border { Background = Brush("panel"), CornerRadius = new CornerRadius(18 * k), Padding = new Thickness(24 * k * 1.4), Child = page, Width = 760 };
        _frontPart = new Border { Background = Brush("shade"), CornerRadius = new CornerRadius(18 * k), Padding = new Thickness(24), Child = front, Width = 420 };
        Place();
    }

    private Border? _pagePart, _frontPart;
    private double _zoom;   // 0: fitted

    // The page and what is in front of it side by side, or one over the other, whichever fits the room larger.
    private void Place()
    {
        if (_pagePart is null || _frontPart is null)
        {
            return;
        }
        Size room = new(Math.Max(100, Scroller.Bounds.Width - 40), Math.Max(100, Scroller.Bounds.Height - 40));
        double best = 0;
        bool stacked = false;
        foreach (bool s in new[] { false, true })
        {
            Size size = Arranged(s);
            double fit = Math.Min(room.Width / size.Width, room.Height / size.Height);
            if (fit > best)
            {
                best = fit;
                stacked = s;
            }
        }
        StackPanel parts = new() { Orientation = stacked ? Orientation.Vertical : Orientation.Horizontal, Spacing = 24 };
        Detach();
        parts.Children.Add(_pagePart);
        parts.Children.Add(_frontPart);
        Page.Child = parts;
        double z = _zoom > 0 ? _zoom : best;
        Zoomer.LayoutTransform = new ScaleTransform(z, z);
        _fitted = best;
    }

    private double _fitted = 1;

    private Size Arranged(bool stacked)
    {
        Detach();
        StackPanel parts = new() { Orientation = stacked ? Orientation.Vertical : Orientation.Horizontal, Spacing = 24 };
        parts.Children.Add(_pagePart!);
        parts.Children.Add(_frontPart!);
        parts.Measure(Size.Infinity);
        Size size = parts.DesiredSize;
        parts.Children.Clear();
        return size;
    }

    private void Detach()
    {
        foreach (Control c in new Control[] { _pagePart!, _frontPart! })
        {
            if (c.Parent is Panel p)
            {
                p.Children.Remove(c);
            }
        }
        Page.Child = null;
    }

    // Each colour as it is drawn: a page over the game (taken as dark), a control over its page.
    private Color Drawn(string name, Sight.Kind sight)
    {
        Color behind = Color.FromRgb(13, 18, 32);
        Color panel = Sight.Over(Sight.See(sight, _theme.Get("panel")), behind);
        Color c = Sight.See(sight, Named(name));
        return name == "panel" ? panel : Sight.Over(c, panel);
    }

    private void ShowContrast()
    {
        ContrastRows.Children.Clear();
        foreach ((string what, string front, string back, double need) in Reading)
        {
            Color b = Drawn(back, _sight);
            double ratio = Sight.Contrast(Sight.Over(Sight.See(_sight, Named(front)), b), b);
            ContrastRows.Children.Add(CheckRow(what, $"{ratio:0.0} : 1", ratio >= need, ratio >= need ? $"Needs {need:0.#}" : $"Needs {need:0.#}: {front} on {back}"));
        }
    }

    private void ShowSights()
    {
        SightRows.Children.Clear();
        for (int i = 1; i < Sight.Kinds.Length; i++)
        {
            Sight.Kind kind = Sight.Kinds[i];
            List<string> wrong = [];
            foreach ((string what, string a, string b) in Apart)
            {
                double apart = Sight.Difference(Drawn(a, kind), Drawn(b, kind));
                if (apart < 12 && Sight.Difference(Drawn(a, Sight.Kinds[0]), Drawn(b, Sight.Kinds[0])) >= 12)
                {
                    wrong.Add($"{what}: {apart:0} apart");
                }
            }
            foreach ((string what, string front, string back, double need) in Reading)
            {
                Color under = Drawn(back, kind);
                double ratio = Sight.Contrast(Sight.Over(Sight.See(kind, Named(front)), under), under);
                if (ratio < need && Sight.Contrast(Sight.Over(Named(front), Drawn(back, Sight.Kinds[0])), Drawn(back, Sight.Kinds[0])) >= need)
                {
                    wrong.Add($"{what}: {ratio:0.0} : 1");
                }
            }
            int index = i;
            Border row = CheckRow(kind.Name, wrong.Count == 0 ? "Clear" : wrong.Count == 1 ? "1 to look at" : $"{wrong.Count} to look at", wrong.Count == 0,
                wrong.Count == 0 ? kind.About : string.Join("\n", wrong));
            row.Cursor = new Cursor(StandardCursorType.Hand);
            row.PointerPressed += (_, _) => SightBox.SelectedIndex = index;
            if (index == SightBox.SelectedIndex)
            {
                row.Background = Avalonia.Media.Brush.Parse("#24304a");
            }
            SightRows.Children.Add(row);
        }
    }

    private static Border CheckRow(string what, string value, bool good, string detail)
    {
        Grid g = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*,Auto"), ColumnSpacing = 8 };
        g.Children.Add(new TextBlock { Text = good ? "✓" : "!", Foreground = Avalonia.Media.Brush.Parse(good ? "#5fd38d" : "#f0a04a"), FontWeight = FontWeight.Bold, Width = 14 });
        TextBlock name = new() { Text = what };
        Grid.SetColumn(name, 1);
        g.Children.Add(name);
        TextBlock v = new() { Text = value, Foreground = Avalonia.Media.Brush.Parse(good ? "#A8B2CB" : "#f0a04a") };
        Grid.SetColumn(v, 2);
        g.Children.Add(v);
        StackPanel both = new() { Spacing = 1 };
        both.Children.Add(g);
        if (!good)
        {
            both.Children.Add(new TextBlock { Text = detail, Classes = { "label" }, FontSize = 11, Margin = new Thickness(22, 0, 0, 2), TextWrapping = TextWrapping.Wrap });
        }
        Border row = new() { Child = both, Padding = new Thickness(6, 4), CornerRadius = new CornerRadius(6), Background = Brushes.Transparent };
        ToolTip.SetTip(row, detail);
        return row;
    }
}
