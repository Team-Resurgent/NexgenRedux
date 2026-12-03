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

    private ThemeStyles _styles = ThemeStyles.Read(null);

    // A part of a style in some states; a fade for what the engine draws fainter (an empty field's hint).
    private sealed record Paint(string Style, string Part, string[] States, double Fade = 1)
    {
        public static Paint Of(string style, string part, params string[] states) => new(style, part, states);
    }

    // What must be read on what, on the surface it sits on (a page, or a dialog, a menu or the keyboard over the shade),
    // and how much contrast it needs. Edge: a line, checked against the surface outside it as well as the back inside.
    private sealed record Check(string What, double Need, Paint Front, Paint? Back, string Surface = "panel", bool Edge = false);

    private static readonly Check[] Reading =
    [
        new("Text on a page", 4.5, Paint.Of("plain", "text"), null),
        new("Titles", 3, Paint.Of("title", "text"), null),
        new("Headings", 3, Paint.Of("heading", "text"), null),
        new("Small text", 4.5, Paint.Of("small", "text"), null),
        new("Warnings", 4.5, Paint.Of("warning", "text"), null),
        new("Text on a control", 4.5, Paint.Of("control", "text"), Paint.Of("control", "back")),
        new("A hint in an empty field", 4.5, new Paint("field", "text", [], 0.6), Paint.Of("field", "back")),
        new("Text on a focused control", 4.5, Paint.Of("control", "text", "focused"), Paint.Of("control", "back", "focused")),
        new("Text on a chosen button", 4.5, Paint.Of("button", "text", "focused"), Paint.Of("button", "back", "focused")),
        new("Text on a button pointed at", 4.5, Paint.Of("button", "text", "hovered"), Paint.Of("button", "back", "hovered")),
        new("Tabs not chosen", 4.5, Paint.Of("tab", "text"), Paint.Of("tab", "back")),
        new("The chosen tab", 4.5, Paint.Of("tab", "text", "checked"), Paint.Of("tab", "back", "checked")),
        new("A focused row of a list", 4.5, Paint.Of("row", "text", "focused"), Paint.Of("row", "back", "focused")),
        new("Text in a dialog", 4.5, Paint.Of("plain", "text"), null, "dialog"),
        new("A chosen key", 4.5, Paint.Of("key", "text", "focused"), Paint.Of("key", "back", "focused"), "keyboard"),
        new("Line round a focused control", 3, Paint.Of("control", "line", "focused"), Paint.Of("control", "back", "focused"), Edge: true),
        new("A slider's fill on its track", 3, Paint.Of("slider", "line", "focused"), Paint.Of("slider", "track", "focused")),
        new("A toggle that is on", 3, Paint.Of("toggle", "line"), Paint.Of("toggle", "back")),
    ];

    // What means different things, which must not look alike, each on the page.
    private static readonly (string What, Paint A, Paint B)[] Apart =
    [
        ("Chosen and warning", Paint.Of("button", "back", "focused"), Paint.Of("warning", "text")),
        ("Chosen button and plain one", Paint.Of("button", "back", "focused"), Paint.Of("button", "back")),
        ("Slider's fill and track", Paint.Of("slider", "line", "focused"), Paint.Of("slider", "track", "focused")),
        ("Chosen tab and the rest", Paint.Of("tab", "text", "checked"), Paint.Of("tab", "text")),
        ("Warning and text", Paint.Of("warning", "text"), Paint.Of("plain", "text")),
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
        _styles = ThemeStyles.Read(theme.Text);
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

    private Color Seen(Color c) => Sight.See(_sight, c);
    private IBrush Brush(Color c) => new SolidColorBrush(Seen(c));

    // A style's look in some states, by the theme's colours now.
    private sealed record Look(Color Back, Color Text, Color Line, Color Track, double LineWidth);

    private Look L(string style, params string[] states) => new(
        _styles.Color(_theme, style, "back", states), _styles.Color(_theme, style, "text", states), _styles.Color(_theme, style, "line", states),
        _styles.Color(_theme, style, "track", states), _styles.Number(style, "lineWidth", states));

    private static Color Faded(Color c, double fade) => Color.FromArgb((byte)Math.Round(c.A * fade), c.R, c.G, c.B);

    // As the engine's styles draw them (engine/ui/draw.cpp), the file's over its own, in its 720-high design, smaller: a
    // page of every kind of widget, and beside it what comes in front of a page, over the shade.
    private void MakePage()
    {
        const double k = 0.62;
        IBrush White(Color ink) => new SolidColorBrush(Color.FromArgb(Seen(ink).A, 255, 255, 255));   // knobs are white, as see-through as the text
        TextBlock Words(string text, string style, double size, FontWeight? weight = null) =>
            new() { Text = text, Foreground = Brush(L(style).Text), FontSize = size * k, FontWeight = weight ?? FontWeight.Normal, TextWrapping = TextWrapping.Wrap };
        TextBlock Label(string text, Color color, double size = 24) =>
            new() { Text = text, Foreground = Brush(color), FontSize = size * k, VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
        Border Box(Control inside, Look look, double scale = 1, double radius = 12, double width = double.NaN, Thickness? padding = null, double minHeight = 50) => new()
        {
            Background = look.Back.A == 0 ? null : Brush(look.Back),
            BorderBrush = look.LineWidth > 0.2 ? Brush(look.Line) : null,
            BorderThickness = new Thickness(look.LineWidth > 0.2 ? look.LineWidth * k : 0),
            CornerRadius = new CornerRadius(radius * k),
            Padding = padding ?? new Thickness(20 * k, 11 * k),
            MinHeight = minHeight * k,
            Width = width,
            Child = inside,
            RenderTransform = scale == 1 ? null : new ScaleTransform(scale, scale),
            BoxShadow = scale == 1 ? default : BoxShadows.Parse("0 4 14 0 #59000000"),
        };
        // A widget of a style, its words in the style's text.
        Border Widget(string text, string style, string[] states, double scale = 1, double width = double.NaN, double size = 24, Thickness? padding = null, double minHeight = 50)
        {
            Look look = L(style, states);
            return Box(Label(text, look.Text, size), look, scale, 12, width, padding, minHeight);
        }
        Grid Track(Look look, double width, double fill, double thick)
        {
            Grid g = new() { Height = thick * k, VerticalAlignment = VerticalAlignment.Center, Width = width };
            g.Children.Add(new Border { Background = Brush(look.Track), CornerRadius = new CornerRadius(thick * 0.5 * k) });
            g.Children.Add(new Border { Background = Brush(look.Line), CornerRadius = new CornerRadius(thick * 0.5 * k), HorizontalAlignment = HorizontalAlignment.Left, Width = fill * k });
            return g;
        }
        Border Toggle(string text, bool on)
        {
            Look look = L("toggle");
            Grid g = new() { ColumnDefinitions = new ColumnDefinitions("*,Auto") };
            g.Children.Add(new TextBlock { Text = text, Foreground = Brush(look.Text), FontSize = 24 * k, VerticalAlignment = VerticalAlignment.Center });
            Border sw = new()
            {
                Width = 54 * k, Height = 28 * k, CornerRadius = new CornerRadius(14 * k), Background = Brush(on ? look.Line : look.Track),
                Child = new Border { Width = 20 * k, Height = 20 * k, CornerRadius = new CornerRadius(10 * k), Background = White(look.Text), HorizontalAlignment = on ? HorizontalAlignment.Right : HorizontalAlignment.Left, Margin = new Thickness(4 * k) },
            };
            Grid.SetColumn(sw, 1);
            g.Children.Add(sw);
            return Box(g, look);
        }
        Border Choice(string item)
        {
            Look look = L("choice");
            Grid g = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*,Auto") };
            g.Children.Add(new TextBlock { Text = "◀", Foreground = Brush(look.Text), Opacity = 0.5, FontSize = 18 * k, VerticalAlignment = VerticalAlignment.Center });
            TextBlock t = Label(item, look.Text);
            Grid.SetColumn(t, 1);
            g.Children.Add(t);
            TextBlock right = new() { Text = "▶", Foreground = Brush(look.Text), Opacity = 0.5, FontSize = 18 * k, VerticalAlignment = VerticalAlignment.Center };
            Grid.SetColumn(right, 2);
            g.Children.Add(right);
            return Box(g, look);
        }
        Border Field(string text, string[] states, double fade = 1)
        {
            Look look = L("field", states);
            return Box(new TextBlock { Text = text, FontSize = 24 * k, Foreground = Brush(Faded(look.Text, fade)) }, look);
        }

        // --- The page ---
        StackPanel page = new() { Spacing = 14 * k };
        page.Children.Add(Words("Options", "title", 44));
        page.Children.Add(Words("Sound and screen", "heading", 30));
        page.Children.Add(Words("Text on a page reads like this, at the size most of it is drawn.", "plain", 24));
        page.Children.Add(Words("Small text, for what matters less", "small", 19));
        page.Children.Add(Words("A warning: this can't be undone", "warning", 24));

        // Tabs: the one chosen, and the rest.
        StackPanel tabs = new() { Orientation = Orientation.Horizontal, Spacing = 8 };
        tabs.Children.Add(Widget("Sound", "tab", ["checked"]));
        tabs.Children.Add(Widget("Screen", "tab", []));
        tabs.Children.Add(Widget("Controls", "tab", []));
        page.Children.Add(tabs);
        page.Children.Add(new Border { Height = 2 * k, Background = Brush(L("line").Line) });

        // A slider, focused: its fill on its track, a white knob, and the line round it.
        Look sliding = L("slider", "focused");
        Grid slider = new() { ColumnDefinitions = new ColumnDefinitions("Auto,*"), ColumnSpacing = 20 * k };
        slider.Children.Add(Label("Music", sliding.Text));
        Grid track = Track(sliding, double.NaN, 230, 8);
        track.Children.Add(new Border { Width = 22 * k, Height = 22 * k, CornerRadius = new CornerRadius(11 * k), Background = White(sliding.Text), HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(219 * k, -7 * k, 0, -7 * k) });
        Grid.SetColumn(track, 1);
        slider.Children.Add(track);
        page.Children.Add(Box(slider, sliding));

        // Toggles, on and off; a choice; a field being typed into.
        Grid two = new() { ColumnDefinitions = new ColumnDefinitions("*,*"), ColumnSpacing = 12 * k };
        two.Children.Add(Toggle("Subtitles", true));
        Border off = Toggle("Vibration", false);
        Grid.SetColumn(off, 1);
        two.Children.Add(off);
        page.Children.Add(two);
        page.Children.Add(Choice("Normal"));
        page.Children.Add(Field("Player one|", ["focused"]));
        // An empty field shows its hint, faded; a secret one dots.
        Grid fields = new() { ColumnDefinitions = new ColumnDefinitions("*,*"), ColumnSpacing = 12 * k };
        fields.Children.Add(Field("Your name", [], 0.6));
        Border secret = Field("••••••", []);
        Grid.SetColumn(secret, 1);
        fields.Children.Add(secret);
        page.Children.Add(fields);

        // Rows of a list, one focused, with the scroll bar beside them.
        Grid list = new() { ColumnDefinitions = new ColumnDefinitions("*,Auto"), ColumnSpacing = 5 * k };
        StackPanel rows = new() { Spacing = 6 * k };
        foreach ((string name, bool focused) in new[] { ("Easy", false), ("Normal", true), ("Hard", false) })
        {
            Look look = focused ? L("row", "focused") : L("row");
            rows.Children.Add(Box(new TextBlock { Text = name, Foreground = Brush(look.Text), FontSize = 24 * k }, look, radius: 10, padding: new Thickness(18 * k, 8 * k), minHeight: 0));
        }
        list.Children.Add(rows);
        Look bar = L("bar");
        Grid scroll = new() { Width = 5 * k };
        scroll.Children.Add(new Border { Background = Brush(bar.Track), CornerRadius = new CornerRadius(2.5 * k) });
        scroll.Children.Add(new Border { Background = Brush(bar.Line), CornerRadius = new CornerRadius(2.5 * k), VerticalAlignment = VerticalAlignment.Top, Height = 40 * k });
        Grid.SetColumn(scroll, 1);
        list.Children.Add(scroll);
        page.Children.Add(list);

        // Buttons: the focused one, a little larger; one the pointer is over; one plain; one disabled.
        StackPanel buttons = new() { Orientation = Orientation.Horizontal, Spacing = 12 * k, Margin = new Thickness(0, 6 * k, 0, 0) };
        buttons.Children.Add(Widget("Play", "button", ["focused"], scale: 1.03, width: 160 * k));
        buttons.Children.Add(Widget("Options", "button", ["hovered"], width: 160 * k));
        buttons.Children.Add(Widget("Quit", "button", [], width: 160 * k));
        buttons.Children.Add(Widget("Online", "button", ["disabled"], width: 160 * k));
        page.Children.Add(buttons);
        page.Children.Add(Track(L("progress"), double.NaN, 420, 14));

        // --- In front of a page: the shade over it, a dialog, a menu of quiet buttons, the keyboard's keys, a toast ---
        StackPanel front = new() { Spacing = 18 * k };
        StackPanel dialog = new() { Spacing = 20 * k };
        dialog.Children.Add(Words("Quit the game?", "heading", 30));
        dialog.Children.Add(Words("What isn't saved will be lost.", "plain", 24));
        StackPanel answers = new() { Orientation = Orientation.Horizontal, Spacing = 12 * k, HorizontalAlignment = HorizontalAlignment.Right };
        answers.Children.Add(Widget("Quit", "button", ["focused"], scale: 1.03, width: 130 * k));
        answers.Children.Add(Widget("Stay", "button", [], width: 130 * k));
        dialog.Children.Add(answers);
        front.Children.Add(Box(dialog, L("dialog"), radius: 18, padding: new Thickness(32 * k), minHeight: 0));

        StackPanel menu = new() { Spacing = 4 * k };
        foreach ((string item, bool focused) in new[] { ("Copy", false), ("Paste", true), ("Delete", false) })
        {
            menu.Children.Add(Widget(item, "quiet", focused ? ["focused"] : []));
        }
        front.Children.Add(Box(menu, L("menu"), radius: 14, padding: new Thickness(8 * k), minHeight: 0, width: 260 * k));

        StackPanel keys = new() { Spacing = 8 * k };
        foreach (string line in new[] { "QWERTY", "ASDFG" })
        {
            StackPanel row = new() { Orientation = Orientation.Horizontal, Spacing = 8 * k };
            foreach (char key in line)
            {
                bool focused = key == 'E';
                row.Children.Add(Widget(key.ToString(), "key", focused ? ["focused"] : [], scale: focused ? 1.03 : 1, width: 48 * k, size: 26, padding: new Thickness(4 * k, 8 * k), minHeight: 48));
            }
            keys.Children.Add(row);
        }
        front.Children.Add(Box(keys, L("keyboard"), radius: 22, padding: new Thickness(20 * k), minHeight: 0));
        Look toastLook = L("toast");
        Border toast = Box(Label("Saved", toastLook.Text), toastLook, radius: 30, padding: new Thickness(28 * k, 14 * k), minHeight: 0);
        toast.HorizontalAlignment = HorizontalAlignment.Center;
        front.Children.Add(toast);

        Look panel = L("panel");
        _pagePart = new Border { Background = Brush(panel.Back), BorderBrush = panel.LineWidth > 0.2 ? Brush(panel.Line) : null, BorderThickness = new Thickness(panel.LineWidth * k), CornerRadius = new CornerRadius(18 * k), Padding = new Thickness(24 * k * 1.4), Child = page, Width = 760 };
        _frontPart = new Border { Background = Brush(L("shade").Back), CornerRadius = new CornerRadius(18 * k), Padding = new Thickness(24), Child = front, Width = 420 };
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

    // --- The checks ---

    private Color Of(Paint p) => Faded(_styles.Color(_theme, p.Style, p.Part, p.States), p.Fade);

    // What a check's widget sits on: a page over the game (taken as dark), or over the shade over a page.
    private Color Surface(string style)
    {
        Color page = Sight.Over(Of(Paint.Of("panel", "back")), Color.FromRgb(13, 18, 32));
        return style == "panel" ? page : Sight.Over(Of(Paint.Of(style, "back")), Sight.Over(Of(Paint.Of("shade", "back")), page));
    }

    private double Ratio(Check c, Sight.Kind sight)
    {
        Color under = Surface(c.Surface);
        Color back = c.Back is null ? under : Sight.Over(Of(c.Back), under);
        Color front = Of(c.Front);
        double ratio = Sight.Contrast(Sight.See(sight, Sight.Over(front, back)), Sight.See(sight, back));
        return c.Edge ? Math.Min(ratio, Sight.Contrast(Sight.See(sight, Sight.Over(front, under)), Sight.See(sight, under))) : ratio;
    }

    // The colour by name a check could be fixed with: its front's, or else its back's; none when the style writes both out.
    private string? Fixes(Check c)
    {
        foreach (Paint? p in new[] { c.Front, c.Back })
        {
            if (p is not null && _styles.Raw(p.Style, p.Part, p.States) is ['$', .. string name] && Array.Exists(ThemeFile.Names, n => n.Name == name))
            {
                return name;
            }
        }
        return null;
    }

    private string Written(Check c)
    {
        string Part(Paint p) => $"{p.Style}{(p.States.Length > 0 ? " " + string.Join("+", p.States) : "")} {p.Part} {_styles.Raw(p.Style, p.Part, p.States) ?? "none"}{(p.Fade < 1 ? $" at {p.Fade:0%}" : "")}";
        return Part(c.Front) + " on " + (c.Back is null ? (c.Surface == "panel" ? "the page" : "the " + c.Surface) : Part(c.Back));
    }

    private void ShowContrast()
    {
        ContrastRows.Children.Clear();
        foreach (Check c in Reading)
        {
            double ratio = Ratio(c, _sight);
            bool good = ratio >= c.Need;
            string? name = good ? null : Fixes(c);
            string detail = $"Needs {c.Need:0.#}: {Written(c)}" + (good || name is not null ? "" : ". Both are written out in the file's styles: change them there");
            Border row = CheckRow(c.What, $"{ratio:0.0} : 1", good, detail);
            if (name is not null)
            {
                Button fix = new() { Content = $"Fix {name}", FontSize = 11, Padding = new Thickness(8, 2), Margin = new Thickness(22, 2, 0, 2) };
                ToolTip.SetTip(fix, $"{name} made lighter or darker, its hue kept, until this passes as {_sight.Name.ToLowerInvariant()} sees it");
                fix.Click += (_, _) => Fix(c, name);
                ((StackPanel)row.Child!).Children.Add(fix);
            }
            ContrastRows.Children.Add(row);
        }
    }

    // The named colour taken lighter or darker, whichever is the smaller step, until the check passes with the sight chosen.
    private void Fix(Check c, string name)
    {
        Color was = _theme.Get(name);
        bool named = _theme.Colors.ContainsKey(name);
        HslColor hsl = was.ToHsl();
        Color? found = null;
        for (int step = 1; step <= 100 && found is null; step++)
        {
            foreach (int way in new[] { 1, -1 })
            {
                double l = hsl.L + way * step * 0.01;
                if (l < 0 || l > 1)
                {
                    continue;
                }
                Color tried = new HslColor(hsl.A, hsl.H, hsl.S, l).ToRgb();
                _theme.Colors[name] = tried;
                if (Ratio(c, _sight) >= c.Need + 0.05)
                {
                    found = tried;
                    break;
                }
            }
        }
        if (named)
        {
            _theme.Colors[name] = was;
        }
        else
        {
            _theme.Colors.Remove(name);
        }
        if (found is { } fixedColor)
        {
            Change(name, fixedColor);
            Say($"{c.What}: {name} is {ThemeFile.Hex(fixedColor)}, was {ThemeFile.Hex(was)}. It is used elsewhere too: look at the other checks", false);
        }
        else
        {
            Say($"{c.What}: no lightness of {name} is enough. Change what it is on instead", true);
        }
    }

    private void ShowSights()
    {
        SightRows.Children.Clear();
        Color OnPage(Paint p) => Sight.Over(Of(p), Surface("panel"));
        for (int i = 1; i < Sight.Kinds.Length; i++)
        {
            Sight.Kind kind = Sight.Kinds[i];
            List<string> wrong = [];
            foreach ((string what, Paint a, Paint b) in Apart)
            {
                double apart = Sight.Difference(Sight.See(kind, OnPage(a)), Sight.See(kind, OnPage(b)));
                if (apart < 12 && Sight.Difference(OnPage(a), OnPage(b)) >= 12)
                {
                    wrong.Add($"{what}: {apart:0} apart");
                }
            }
            foreach (Check c in Reading)
            {
                double ratio = Ratio(c, kind);
                if (ratio < c.Need && Ratio(c, Sight.Kinds[0]) >= c.Need)
                {
                    wrong.Add($"{c.What}: {ratio:0.0} : 1");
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
