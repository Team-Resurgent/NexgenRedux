using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;

namespace NexgenCook;

// A pair of characters drawn nearer together or further apart than their advances say, in line units.
public sealed record KernPair(int Left, int Right, double Amount, bool Changed)
{
    private static string Shown(int code) => code >= 32 && (code < 0xD800 || code > 0xDFFF) ? char.ConvertFromUtf32(code) : $"U+{code:X4}";
    public override string ToString() =>
        $"{Shown(Left)} {Shown(Right)}     {Amount.ToString("+0.0000;-0.0000;0", CultureInfo.InvariantCulture)}{(Changed ? (Amount == 0 ? "   taken out" : "   changed") : "")}";
}

// A line of text drawn with the font being made: its glyphs, its advances and its kerning.
public sealed class KernPreview : Control
{
    public Func<int, GlyphData?>? Glyph;
    public Func<int, int, double>? Kern;
    public double Ascent = 0.8, Descent = -0.2;
    private string _text = "";
    public string Text { get => _text; set { _text = value; InvalidateVisual(); } }

    public override void Render(DrawingContext context)
    {
        context.FillRectangle(new SolidColorBrush(Color.Parse("#0E1320")), new Rect(Bounds.Size));
        if (Glyph is null)
        {
            return;
        }
        double scale = Bounds.Height * 0.72 / Math.Max(0.1, Ascent - Descent);
        double baseline = Bounds.Height * 0.14 + Ascent * scale;
        context.DrawLine(new Pen(new SolidColorBrush(Color.Parse("#26304A")), 1), new Point(0, baseline), new Point(Bounds.Width, baseline));
        double x = 12;
        int previous = -1;
        IBrush ink = new SolidColorBrush(Color.Parse("#E8ECF5"));
        for (int i = 0; i < _text.Length; i += char.IsSurrogatePair(_text, i) ? 2 : 1)
        {
            int code = char.ConvertToUtf32(_text, i);
            GlyphData? g = Glyph(code);
            if (previous >= 0 && Kern is not null)
            {
                x += Kern(previous, code) * scale;
            }
            if (g?.Shape is { } shape)
            {
                using (context.PushTransform(new Matrix(scale, 0, 0, -scale, x, baseline)))
                {
                    context.DrawGeometry(ink, null, shape);
                }
            }
            x += (g?.Advance ?? 0.3) * scale;
            previous = code;
        }
    }
}

// The kerning of the font being made: the pairs its fonts kern, and those changed here, to see and change.
public sealed class KerningWindow : Window
{
    private readonly Dictionary<(int, int), double> _fromFonts;
    private readonly Dictionary<(int, int), double> _changes;
    private readonly ListBox _list = new() { Background = Brushes.Transparent };
    private readonly TextBox _left = new() { Width = 60, PlaceholderText = "A" };
    private readonly TextBox _right = new() { Width = 60, PlaceholderText = "V" };
    private readonly TextBox _amount = new() { Width = 100, PlaceholderText = "-0.05" };
    private readonly TextBox _filter = new() { PlaceholderText = "Only pairs with these characters" };
    private readonly TextBox _sample = new() { Text = "AVATAR To Wa Yo LT VA Fe" };
    private readonly KernPreview _preview = new() { Height = 120 };
    private readonly TextBlock _status = new() { Foreground = new SolidColorBrush(Color.Parse("#A8B2CB")), VerticalAlignment = VerticalAlignment.Center };

    public KerningWindow() : this([], [], _ => null, 0.8, -0.2)
    {
    }

    // fromFonts: the pairs the fonts kern, among the characters kept; changes: those changed here, changed in place.
    public KerningWindow(Dictionary<(int, int), double> fromFonts, Dictionary<(int, int), double> changes, Func<int, GlyphData?> glyph, double ascent, double descent)
    {
        _fromFonts = fromFonts;
        _changes = changes;
        Title = "Nexgen Cook: kerning";
        Icon = new WindowIcon(Avalonia.Platform.AssetLoader.Open(new Uri("avares://nexgen-cook/cook.ico")));
        Width = 760;
        Height = 680;
        Background = new SolidColorBrush(Color.Parse("#10141F"));
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        _preview.Glyph = glyph;
        _preview.Kern = Amount;
        _preview.Ascent = ascent;
        _preview.Descent = descent;
        _preview.Text = _sample.Text ?? "";

        Button set = new() { Content = "Set" };
        Button takeOut = new() { Content = "Take out" };
        Button asFont = new() { Content = "As the font has it" };
        Button done = new() { Content = "Done", Classes = { "accent" }, Width = 90, HorizontalContentAlignment = HorizontalAlignment.Center };
        _list.FontFamily = new FontFamily("Consolas, Menlo, monospace");
        Content = new Grid
        {
            Margin = new Thickness(16),
            RowDefinitions = new RowDefinitions("Auto,Auto,*,Auto,Auto,Auto"),
            RowSpacing = 10,
            Children =
            {
                new TextBlock { Text = "Pairs drawn nearer together (less than 0) or further apart, in line units. Choose one to change it, or give two characters.", TextWrapping = TextWrapping.Wrap, Foreground = new SolidColorBrush(Color.Parse("#8A94AE")) },
                At(_filter, 1),
                At(new Border { CornerRadius = new CornerRadius(8), Background = new SolidColorBrush(Color.Parse("#182032")), Child = _list }, 2),
                At(new WrapPanel
                {
                    Orientation = Orientation.Horizontal,
                    Children = { Label("Left"), _left, Label("Right"), _right, Label("By"), _amount, set, takeOut, asFont },
                    ItemSpacing = 8,
                    LineSpacing = 8,
                }, 3),
                At(new StackPanel { Spacing = 6, Children = { _sample, new Border { CornerRadius = new CornerRadius(8), ClipToBounds = true, Child = _preview } } }, 4),
                At(new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto"), Children = { _status, At(done, 0, 1) } }, 5),
            },
        };
        _list.SelectionChanged += (_, _) =>
        {
            if (_list.SelectedItem is KernPair p)
            {
                _left.Text = char.ConvertFromUtf32(p.Left);
                _right.Text = char.ConvertFromUtf32(p.Right);
                _amount.Text = p.Amount.ToString("0.####", CultureInfo.InvariantCulture);
            }
        };
        _filter.TextChanged += (_, _) => Fill();
        _sample.TextChanged += (_, _) => _preview.Text = _sample.Text ?? "";
        set.Click += (_, _) => Change(false);
        takeOut.Click += (_, _) => Change(true);
        asFont.Click += (_, _) =>
        {
            if (Pair() is { } pair)
            {
                _changes.Remove(pair);
                Fill();
            }
        };
        done.Click += (_, _) => Close();
        Fill();
    }

    private static TextBlock Label(string text) => new() { Text = text, VerticalAlignment = VerticalAlignment.Center, Foreground = new SolidColorBrush(Color.Parse("#8A94AE")) };

    private static Control At(Control c, int row, int column = 0)
    {
        Grid.SetRow(c, row);
        Grid.SetColumn(c, column);
        return c;
    }

    public double Amount(int left, int right) =>
        _changes.TryGetValue((left, right), out double changed) ? changed : _fromFonts.GetValueOrDefault((left, right));

    // The pair typed: a character each, or U+ and a code point.
    private (int, int)? Pair()
    {
        static int Code(string? text)
        {
            string t = (text ?? "").Trim();
            if (t.StartsWith("U+", StringComparison.OrdinalIgnoreCase) && int.TryParse(t[2..], NumberStyles.HexNumber, null, out int hex)) return hex;
            return t.Length > 0 ? char.ConvertToUtf32(t, 0) : -1;
        }
        int l = Code(_left.Text), r = Code(_right.Text);
        return l >= 0 && r >= 0 ? (l, r) : null;
    }

    private void Change(bool takeOut)
    {
        if (Pair() is not { } pair)
        {
            _status.Text = "Give two characters.";
            return;
        }
        if (takeOut)
        {
            _changes[pair] = 0;
        }
        else if (double.TryParse(_amount.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double a))
        {
            _changes[pair] = a;
        }
        else
        {
            _status.Text = "Say by how much, as -0.05.";
            return;
        }
        Fill();
    }

    // Every pair, those changed first, as the filter asks.
    private void Fill()
    {
        string only = _filter.Text ?? "";
        List<KernPair> pairs = _fromFonts.Keys.Concat(_changes.Keys).Distinct()
            .Where(p => only.Length == 0 || only.Contains(char.ConvertFromUtf32(p.Item1)) || only.Contains(char.ConvertFromUtf32(p.Item2)))
            .Select(p => new KernPair(p.Item1, p.Item2, Amount(p.Item1, p.Item2), _changes.ContainsKey(p)))
            .OrderByDescending(p => p.Changed).ThenBy(p => p.Left).ThenBy(p => p.Right).ToList();
        _list.ItemsSource = pairs;
        _status.Text = $"{pairs.Count} pairs, {_changes.Count} changed here";
        _preview.InvalidateVisual();
    }
}
