using System.Globalization;
using System.Text;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;

namespace NexgenCook;

// A sample's wave, large: a part of it chosen by dragging, its loop shown and its ends dragged, the wheel zooming in
// and out, and with Shift, or tilted, along.
public sealed class SampleEditView : Control
{
    public short[] Data = [];
    public int From = -1, To = -1;           // chosen: [From, To), or -1
    public int LoopStart, LoopLength;    // as the sample has it, in samples; 0 long, no loop
    public double ViewFrom, ViewTo;          // the part shown, in samples

    public event Action? Chosen;
    public event Action<int, int>? LoopDragged;   // where the loop is now, as an end of it is let go

    private enum Dragging { None, Choosing, LoopStart, LoopEnd }
    private Dragging _dragging;
    private int _anchor;

    const double Edge = 8;   // a loop's end, this near, is taken hold of

    public SampleEditView()
    {
        Focusable = true;
        ClipToBounds = true;
    }

    public bool Loops => LoopLength > 0;

    public void Whole()
    {
        ViewFrom = 0;
        ViewTo = Math.Max(1, Data.Length);
        InvalidateVisual();
    }

    double XOf(double sample) => (sample - ViewFrom) / Math.Max(1e-9, ViewTo - ViewFrom) * Bounds.Width;
    int SampleAt(double x) => Even(ViewFrom + x / Math.Max(1, Bounds.Width) * (ViewTo - ViewFrom));
    int Even(double v) => Math.Clamp((int)Math.Round(v / 2) * 2, 0, Data.Length);

    public override void Render(DrawingContext context)
    {
        Rect r = Bounds;
        context.FillRectangle(new SolidColorBrush(Color.Parse("#0C111B")), new Rect(r.Size), 8);
        double middle = r.Height / 2;
        context.DrawLine(new Pen(new SolidColorBrush(Color.Parse("#2A3550")), 1), new Point(0, middle), new Point(r.Width, middle));
        if (Data.Length == 0)
        {
            return;
        }
        if (Loops)
        {
            double a = XOf(LoopStart), b = XOf(LoopStart + LoopLength);
            context.FillRectangle(new SolidColorBrush(Color.Parse("#E07A2E"), 0.14), new Rect(a, 0, Math.Max(1, b - a), r.Height));
            var edge = new Pen(new SolidColorBrush(Color.Parse("#E07A2E")), 2);
            context.DrawLine(edge, new Point(a, 0), new Point(a, r.Height));
            context.DrawLine(edge, new Point(b, 0), new Point(b, r.Height));
        }
        if (From >= 0 && To > From)
        {
            double a = XOf(From), b = XOf(To);
            context.FillRectangle(new SolidColorBrush(Color.Parse("#4A7FD0"), 0.30), new Rect(a, 0, Math.Max(1, b - a), r.Height));
        }
        IBrush wave = new SolidColorBrush(Color.Parse("#8BD17C"));
        int columns = Math.Max(1, (int)r.Width);
        double per = (ViewTo - ViewFrom) / columns;
        for (int x = 0; x < columns; x++)
        {
            int from = (int)Math.Floor(ViewFrom + x * per), to = Math.Max(from + 1, (int)Math.Floor(ViewFrom + (x + 1) * per));
            if (from >= Data.Length) break;
            float low = 0, high = 0;
            for (int i = Math.Max(0, from); i < to && i < Data.Length; i++)
            {
                low = Math.Min(low, Data[i] / 32768f);
                high = Math.Max(high, Data[i] / 32768f);
            }
            double top = middle - high * (middle - 6), bottom = middle - low * (middle - 6);
            context.FillRectangle(wave, new Rect(x, top, 1, Math.Max(1, bottom - top)));
        }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        Focus();
        if (Data.Length == 0) return;
        double x = e.GetPosition(this).X;
        if (e.ClickCount == 2)
        {
            From = 0;
            To = Data.Length;
            Chosen?.Invoke();
            InvalidateVisual();
            return;
        }
        if (Loops && Math.Abs(x - XOf(LoopStart)) <= Edge) _dragging = Dragging.LoopStart;
        else if (Loops && Math.Abs(x - XOf(LoopStart + LoopLength)) <= Edge) _dragging = Dragging.LoopEnd;
        else
        {
            _dragging = Dragging.Choosing;
            int at = SampleAt(x);
            // With Shift, the part chosen goes on from where it began.
            _anchor = e.KeyModifiers.HasFlag(KeyModifiers.Shift) && From >= 0 ? (Math.Abs(at - From) > Math.Abs(at - To) ? From : To) : at;
            From = Math.Min(_anchor, at);
            To = Math.Max(_anchor, at);
            Chosen?.Invoke();
        }
        e.Pointer.Capture(this);
        InvalidateVisual();
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        double x = e.GetPosition(this).X;
        Cursor = _dragging is Dragging.LoopStart or Dragging.LoopEnd || (_dragging == Dragging.None && Loops &&
                 (Math.Abs(x - XOf(LoopStart)) <= Edge || Math.Abs(x - XOf(LoopStart + LoopLength)) <= Edge))
            ? new Cursor(StandardCursorType.SizeWestEast) : Cursor.Default;
        if (_dragging == Dragging.None) return;
        int at = SampleAt(x);
        switch (_dragging)
        {
            case Dragging.Choosing:
                From = Math.Min(_anchor, at);
                To = Math.Max(_anchor, at);
                Chosen?.Invoke();
                break;
            case Dragging.LoopStart:
            {
                int end = LoopStart + LoopLength;
                LoopStart = Math.Clamp(at, 0, end - 4);
                LoopLength = end - LoopStart;
                break;
            }
            case Dragging.LoopEnd:
                LoopLength = Math.Clamp(at - LoopStart, 4, Data.Length - LoopStart);
                break;
        }
        InvalidateVisual();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_dragging is Dragging.LoopStart or Dragging.LoopEnd) LoopDragged?.Invoke(LoopStart, LoopLength);
        if (_dragging == Dragging.Choosing && To - From < 2)
        {
            From = To = -1;   // a click, not a part: nothing chosen
            Chosen?.Invoke();
        }
        _dragging = Dragging.None;
        e.Pointer.Capture(null);
        InvalidateVisual();
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        if (Data.Length == 0) return;
        double width = ViewTo - ViewFrom;
        double along = e.Delta.X != 0 ? -e.Delta.X : e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? -e.Delta.Y : 0;
        if (along != 0)
        {
            double move = width * 0.15 * Math.Sign(along);
            ViewFrom = Math.Clamp(ViewFrom + move, 0, Math.Max(0, Data.Length - width));
            ViewTo = ViewFrom + width;
        }
        else
        {
            // Zoomed about the pointer: in, as the wheel goes up, down to 64 samples across.
            double at = ViewFrom + e.GetPosition(this).X / Math.Max(1, Bounds.Width) * width;
            double next = Math.Clamp(width * (e.Delta.Y > 0 ? 0.8 : 1.25), 64, Data.Length);
            double share = (at - ViewFrom) / width;
            ViewFrom = Math.Clamp(at - share * next, 0, Math.Max(0, Data.Length - next));
            ViewTo = ViewFrom + next;
        }
        e.Handled = true;
        InvalidateVisual();
    }
}

// The sample editor: the sample chosen in the Music window, changed in place, every change one the song remembers, to
// undo, and heard at once if the song plays.
public sealed class SampleWindow : Window
{
    private readonly Func<int> _index;
    private readonly Func<SongSample> _sample;
    private readonly Action _before, _after;
    private readonly Action<bool> _undo;
    private readonly SampleEditView _view = new() { Height = 300 };
    private readonly TextBlock _heading = new() { FontSize = 20, FontWeight = FontWeight.SemiBold };
    private readonly TextBlock _says = new() { Foreground = new SolidColorBrush(Color.Parse("#A8B2CB")), TextWrapping = TextWrapping.Wrap };
    private readonly TempFiles _temp = new("sample");
    private int _shownIndex = -1;

    const int Rate = 8363;   // a sample's own speed with no tuning: how it sounds at C-4

    // How fast it is played at C-4: 8363 a second, moved by its tuning.
    static double RateOf(SongSample m) => Remaker.RateOf(m);
    private double SampleRate => RateOf(_sample());

    // As it was before it was last re-made, to hear it beside what it is now.
    private (short[] Data, int LoopStart, int LoopLength, double Rate, int Relative, int FineTune)? _old;
    private int _tweaks;   // each change to how it is re-made: only the last is made
    private bool _remaking;

    // The sample as it was when it came to be edited here: what Cancel puts back.
    private (short[] Data, int LoopStart, int LoopLength, bool PingPong, int Relative, int FineTune) _came;
    const int Longest = 4_000_000;
    const double Wide = 128;   // each of its buttons

    public SampleWindow(Func<int> index, Func<SongSample> sample, Action before, Action after, Action<bool> undo)
    {
        _index = index;
        _sample = sample;
        _before = before;
        _after = after;
        _undo = undo;
        Title = "Nexgen Cook: sample";
        Icon = new WindowIcon(Avalonia.Platform.AssetLoader.Open(new Uri("avares://nexgen-cook/cook.ico")));
        Width = 980;
        Height = 700;
        MinWidth = 700;
        MinHeight = 560;
        Background = new SolidColorBrush(Color.Parse("#10141F"));

        // The buttons in groups, each named, that wrap as wholes.
        WrapPanel buttons = new();
        StackPanel? row = null;
        void Group(string name)
        {
            row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
            buttons.Children.Add(new StackPanel
            {
                Margin = new Thickness(0, 0, 22, 10),
                Spacing = 4,
                Children = { new TextBlock { Text = name, FontSize = 12, Foreground = new SolidColorBrush(Color.Parse("#8A94AE")) }, row },
            });
        }
        void Add(string text, string tip, Action does)
        {
            var b = new Button { Content = text, MinWidth = Wide, HorizontalContentAlignment = HorizontalAlignment.Center };   // all one width, as the widest
            ToolTip.SetTip(b, tip);
            b.Click += (_, _) => { does(); _view.Focus(); };
            row!.Children.Add(b);
        }
        Group("Hear");
        Add("Hear", "Space, held: the part chosen; or all of it as a note plays it, round its loop", () => Hear());
        Group("Choose");
        Add("All", "Ctrl+A: choose all of it", () => Choose(0, _view.Data.Length));
        Add("Zoom to it", "The part chosen, across", () => { if (_view.From >= 0) { _view.ViewFrom = _view.From; _view.ViewTo = Math.Max(_view.From + 64, _view.To); _view.InvalidateVisual(); Say(); } });
        Add("Whole", "All of it, across", () => { _view.Whole(); Say(); });
        Group("Cut and shape");
        Add("Keep only this", "The part chosen, the rest gone", () => Change("Kept the part chosen", d => d[Part.From..Part.To], need: true));
        Add("Cut", "Delete: the part chosen taken out", () => Change("Cut", d => [.. d[..Part.From], .. d[Part.To..]], need: true));
        Add("Silence", "The part chosen, or all of it, made silent", () => Change("Silenced", d => Each(d, (v, _) => 0)));
        Add("Reverse", "Backwards", () => Change("Reversed", d => { short[] p = d[Part.From..Part.To]; Array.Reverse(p); return [.. d[..Part.From], .. p, .. d[Part.To..]]; }));
        Group("Loudness");
        Add("Fade in", "From nothing to as it is", () => Change("Faded in", d => Each(d, (v, t) => v * t)));
        Add("Fade out", "From as it is to nothing", () => Change("Faded out", d => Each(d, (v, t) => v * (1 - t))));
        Add("Normalise", "As loud as it can be without clipping", Normalise);
        Add("Louder", "Half again as loud, clipped at the most", () => Change("Louder", d => Each(d, (v, _) => v * 1.5)));
        Add("Quieter", "Two thirds as loud", () => Change("Quieter", d => Each(d, (v, _) => v / 1.5)));
        Group("Loop");
        Add("Loop this", "The loop made the part chosen", LoopChosen);
        Add("No loop", "Plays once", () => SetLoop(0, 2, "No loop"));

        // Re-making, a part of its own: its two buttons, and how it is re-made, lined up in two rows of three. Changed
        // after a Re-make here, it is made again from what it was, to be heard as it is.
        var how = new Grid { ColumnDefinitions = new ColumnDefinitions("Auto,160,Auto,160,Auto,160"), RowDefinitions = new RowDefinitions("Auto,Auto"), ColumnSpacing = 8, RowSpacing = 8 };
        void Setting(int r, int c, string label, Control control, string tip)
        {
            ToolTip.SetTip(control, tip);
            var name = new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center, Foreground = new SolidColorBrush(Color.Parse("#A8B2CB")), Margin = new Thickness(c == 0 ? 0 : 14, 0, 0, 0) };
            Grid.SetRow(name, r);
            Grid.SetColumn(name, c * 2);
            control.HorizontalAlignment = HorizontalAlignment.Stretch;
            control.VerticalAlignment = VerticalAlignment.Center;
            Grid.SetRow(control, r);
            Grid.SetColumn(control, c * 2 + 1);
            how.Children.Add(name);
            how.Children.Add(control);
        }
        ComboBox Choices(string[] names, int chosen, Action<int> chose)
        {
            var c = new ComboBox { ItemsSource = names, SelectedIndex = chosen, MinWidth = 0 };
            c.SelectionChanged += (_, _) => { if (c.SelectedIndex >= 0) { chose(c.SelectedIndex); Tweaked(); } };
            return c;
        }
        string[] asIs = ["auto", "note", "smooth"];
        Setting(0, 0, "As", Choices(["it seems", "a note", "only smoother"], Array.IndexOf(asIs, Remaker.As), i => Remaker.As = asIs[i]),
                "A note made again from its harmonics, or only made smoother; as it seems, unless it was taken wrongly");
        int[] times = [2, 4, 0];
        Setting(0, 1, "Rate", Choices(["×2", "×4", "44,100"], Math.Max(0, Array.IndexOf(times, Remaker.Times)), i => Remaker.Times = times[i]),
                "How much faster it is made: more holds higher harmonics, and takes more memory");
        var bright = new Slider { Minimum = 0, Maximum = 1, Value = Remaker.Bright, Margin = new Thickness(0, -8) };
        bright.ValueChanged += (_, _) => { Remaker.Bright = bright.Value; Tweaked(); };
        Setting(0, 2, "Bright", bright, "A note's harmonics above what its old rate could hold, falling away: none to the most");
        var attack = new NumericUpDown { Minimum = 0, Maximum = 500, Increment = 5, Value = (decimal)Remaker.AttackMs, FormatString = "0 ms" };
        attack.ValueChanged += (_, _) => { Remaker.AttackMs = (double)(attack.Value ?? 0); Tweaked(); };
        Setting(1, 0, "Attack", attack, "Its start faded in over so long, softening a hard or clicking start; 0 as it is");
        double[] decays = [0.5, 0.75, 1, 1.5, 2, 3, 4];
        Setting(1, 1, "Decay", Choices(["½ as fast", "¾ as fast", "as it is", "1½ times as fast", "twice as fast", "3 times as fast", "4 times as fast"], Math.Max(0, Array.IndexOf(decays, Remaker.Decay)), i => Remaker.Decay = decays[i]),
                "How fast it dies away after its loudest; where it loops, only up to the loop");
        string[] ends = ["keep", "fade", "trim"];
        Setting(1, 2, "End", Choices(["as it is", "faded out", "trimmed where quiet"], Array.IndexOf(ends, Remaker.End), i => Remaker.End = ends[i]),
                "Its end, where it doesn't loop: faded out, or cut where it is all but silent, its noisy tail gone");
        Button Across(string text, string tip, Action does)
        {
            var b = new Button { Content = text, HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Center };
            ToolTip.SetTip(b, tip);
            b.Click += (_, _) => { does(); _view.Focus(); };
            return b;
        }
        var remakeButtons = new StackPanel
        {
            Width = Wide,
            Spacing = 8,
            Children =
            {
                Across("Re-make", "Made again, cleaner, at a higher rate: a note held is heard for its pitch and harmonics and played again from them, its noise and graininess gone; a drum, a noise or a voice is only made smoother. Ctrl+Z undoes", () => _ = Remake()),
                Across("Hear before", "As it was before it was re-made, to compare", () => { if (_old is { } o && WavOf(o.Data, o.LoopStart, o.LoopLength, o.Rate, false) is { } p) Player.Play(p); else Say("Nothing re-made yet to compare with"); }),
            },
        };
        Grid.SetColumn(how, 1);
        var remaking = new StackPanel
        {
            Spacing = 4,
            Children =
            {
                new TextBlock { Text = "Re-make", FontSize = 12, Foreground = new SolidColorBrush(Color.Parse("#8A94AE")) },
                new Grid { ColumnDefinitions = new ColumnDefinitions("Auto,*"), ColumnSpacing = 22, Children = { remakeButtons, how } },
            },
        };

        // Kept as it is now, or put back as it came, and the window closed.
        var keep = new Button { Content = "Keep", MinWidth = 90, HorizontalContentAlignment = HorizontalAlignment.Center };
        keep.Classes.Add("accent");
        ToolTip.SetTip(keep, "The sample as it is now, and this closed");
        keep.Click += (_, _) => Close();
        var cancel = new Button { Content = "Cancel", MinWidth = 90, HorizontalContentAlignment = HorizontalAlignment.Center };
        ToolTip.SetTip(cancel, "The sample put back as it was when it came here, re-made or not, and this closed");
        cancel.Click += (_, _) => Cancel();
        Content = new Grid
        {
            Margin = new Thickness(18),
            RowDefinitions = new RowDefinitions("Auto,*,Auto,Auto,Auto,Auto"),
            RowSpacing = 10,
            Children =
            {
                _heading,
                new Border { [Grid.RowProperty] = 1, Child = _view },
                new Border { [Grid.RowProperty] = 2, Child = _says },
                new Border { [Grid.RowProperty] = 3, Child = buttons },
                new Border { [Grid.RowProperty] = 4, Child = remaking, Margin = new Thickness(0, 0, 0, 4) },
                new StackPanel { [Grid.RowProperty] = 5, Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Spacing = 8, Children = { cancel, keep } },
            },
        };
        _view.Height = double.NaN;
        _view.VerticalAlignment = VerticalAlignment.Stretch;
        _view.Chosen += () => Say();
        _view.LoopDragged += (start, length) => SetLoop(start, length, "Loop moved");
        AddHandler(KeyDownEvent, OnKey, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        AddHandler(KeyUpEvent, (_, e) =>
        {
            if (e.Key == Key.Space && _holding)
            {
                _holding = false;
                Player.Stop();
            }
        }, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        Closed += (_, _) => _temp.Dispose();
        Refresh();
        Opened += (_, _) => _view.Focus();
    }

    // The sample as it is now: after an undo, or another chosen in the Music window.
    public void Refresh()
    {
        SongSample m = _sample();
        bool another = _index() != _shownIndex;
        _shownIndex = _index();
        if (another)
        {
            _came = (m.Data, m.LoopStart, m.LoopLength, m.PingPong, m.Relative, m.FineTune);
            _old = null;
        }
        bool longer = m.Data.Length != _view.Data.Length;
        _view.Data = m.Data;
        _view.LoopStart = m.LoopStart;
        _view.LoopLength = m.LoopLength;
        if (another)
        {
            _view.From = _view.To = -1;
        }
        _view.From = Math.Min(_view.From, m.Data.Length);
        _view.To = Math.Min(_view.To, m.Data.Length);
        if (_view.To <= _view.From) _view.From = _view.To = -1;
        if (another || longer || _view.ViewTo > m.Data.Length || _view.ViewTo <= _view.ViewFrom) _view.Whole();
        _heading.Text = $"Sample {_index():X2}" + (m.Shown.Trim().Length > 0 ? $": {m.Shown.Trim()}" : "");
        _view.InvalidateVisual();
        Say();
    }

    // The part chosen, or all of it.
    private (int From, int To) Part => _view.From >= 0 && _view.To > _view.From ? (_view.From, _view.To) : (0, _view.Data.Length);

    private string Time(int samples) => (samples / SampleRate).ToString("0.000", CultureInfo.InvariantCulture) + " s";

    private void Say(string? done = null)
    {
        short[] d = _view.Data;
        if (d.Length == 0)
        {
            _says.Text = "No sound in it yet: WAV… or Make in the Music window, then shape it here.";
            return;
        }
        string chosen = _view.From >= 0 && _view.To > _view.From
            ? $"Chosen {_view.From:N0} to {_view.To:N0}: {_view.To - _view.From:N0} samples, {Time(_view.To - _view.From)}"
            : "Drag across it to choose a part (Shift to go on from it, a double click for all)";
        string loop = _view.Loops ? $"loop {_view.LoopStart:N0} for {_view.LoopLength:N0}, its ends dragged" : "no loop";
        double zoom = d.Length / Math.Max(1, _view.ViewTo - _view.ViewFrom);
        _says.Text = (done is null ? "" : done + ". ") + $"{chosen}. {d.Length:N0} samples, {Time(d.Length)} at C-4; {loop}; " +
                     (zoom > 1.01 ? $"zoomed ×{zoom:0.#}, " : "") + "the wheel zooms, with Shift it goes along. Ctrl+Z undoes.";
    }

    private void Choose(int from, int to)
    {
        _view.From = from;
        _view.To = to;
        _view.InvalidateVisual();
        Say();
    }

    // Each sample of the part, made anew from what it was and how far through the part it is (0 to 1).
    private short[] Each(short[] d, Func<double, double, double> make)
    {
        short[] o = (short[])d.Clone();
        (int from, int to) = Part;
        int n = Math.Max(1, to - from - 1);
        for (int i = from; i < to; i++)
            o[i] = (short)Math.Clamp(Math.Round(make(d[i], (i - from) / (double)n)), -32768, 32767);
        return o;
    }

    // A change to the samples: remembered, made, the loop kept inside.
    private void Change(string done, Func<short[], short[]> make, bool need = false)
    {
        if (_view.Data.Length == 0) return;
        if (need && !(_view.From >= 0 && _view.To > _view.From))
        {
            Say("Choose a part first, by dragging across the wave");
            return;
        }
        short[] made = make(_view.Data);
        if (made.Length > Longest) made = made[..Longest];
        _before();
        SongSample m = _sample();
        bool shorter = made.Length != m.Data.Length;
        m.Data = made;
        if (m.Loops && m.LoopStart + m.LoopLength > made.Length)
        {
            m.LoopStart = Math.Min(m.LoopStart, Math.Max(0, made.Length - 4));
            m.LoopLength = Math.Max(0, made.Length - m.LoopStart);
            if (m.LoopLength < 4) m.LoopLength = 0;
        }
        if (shorter) _view.From = _view.To = -1;
        _after();
        Refresh();
        Say(done);
    }

    private void Normalise()
    {
        (int from, int to) = Part;
        int most = 0;
        for (int i = from; i < to; i++) most = Math.Max(most, Math.Abs((int)_view.Data[i]));
        if (most == 0) return;
        double by = 32767.0 / most;
        Change($"Normalised, ×{by:0.00}", d => Each(d, (v, _) => v * by));
    }

    private void LoopChosen()
    {
        if (!(_view.From >= 0 && _view.To - _view.From >= 4))
        {
            Say("Choose the part to loop first, by dragging across the wave");
            return;
        }
        SetLoop(_view.From, _view.To - _view.From, "Looped the part chosen");
    }

    private void SetLoop(int start, int length, string done)
    {
        _before();
        SongSample m = _sample();
        m.LoopStart = start;
        m.LoopLength = length >= 4 ? Math.Min(length, m.Data.Length - m.LoopStart) : 0;
        if (m.LoopLength < 4) m.LoopLength = 0;
        _after();
        Refresh();
        Say(done);
    }

    // As it sounds at C-4: a part chosen (not the loop), once; otherwise all of it, as a note plays it, through to its
    // loop's end and round the loop for a while, dying away at the last.
    private void Hear()
    {
        if (HeardWav() is { } path) Player.Play(path);
    }

    private string? HeardWav() => WavOf(_view.Data, _view.LoopStart, _view.LoopLength, SampleRate, true);

    private string? WavOf(short[] d, int loopStart, int loopLength, double speed, bool chosen)
    {
        if (d.Length == 0) return null;
        bool loops = loopLength > 0;
        int rate = (int)Math.Round(speed);
        bool part = chosen && _view.From >= 0 && _view.To > _view.From && _view.To <= d.Length && !(loops && _view.From == loopStart && _view.To == loopStart + loopLength);
        List<short> heard = [];
        if (part)
        {
            heard.AddRange(d[_view.From.._view.To]);
        }
        else
        {
            int end = loops ? Math.Min(d.Length, loopStart + loopLength) : d.Length;
            heard.AddRange(d[..end]);
            if (loops)
            {
                short[] loop = d[loopStart..end];
                while (heard.Count < rate * 3) heard.AddRange(loop);
                // The last tenth of a second dying away, rather than stopping mid-wave.
                int fade = Math.Min(heard.Count, rate / 10);
                for (int i = 0; i < fade; i++)
                    heard[heard.Count - fade + i] = (short)(heard[heard.Count - fade + i] * (fade - i) / fade);
            }
        }
        string path = _temp.Next(".wav");
        int n = heard.Count;
        using (var w = new BinaryWriter(File.Create(path)))
        {
            w.Write("RIFF"u8);
            w.Write(36 + n * 2);
            w.Write("WAVEfmt "u8);
            w.Write(16);
            w.Write((short)1);
            w.Write((short)1);
            w.Write(rate);
            w.Write(rate * 2);
            w.Write((short)2);
            w.Write((short)16);
            w.Write("data"u8);
            w.Write(n * 2);
            foreach (short v in heard) w.Write(v);
        }
        return path;
    }

    // Made again by the cook, and put in it.
    private async Task Remake()
    {
        SongSample m = _sample();
        if (m.Data.Length == 0 || _remaking) return;
        _remaking = true;
        Say("Re-making it");
        try
        {
            double rate = RateOf(m);
            (Remaker.Made? made, string why) = await Remaker.Make(m, _temp, Longest);
            if (made is null)
            {
                Say("It couldn't be re-made: " + why);
                return;
            }
            _old = (m.Data, m.LoopStart, m.LoopLength, rate, m.Relative, m.FineTune);
            _before();
            Remaker.Apply(m, made);
            _view.From = _view.To = -1;
            _after();
            Refresh();
            Say(Remaker.Says(made) + "; Hear before to compare");
        }
        finally
        {
            _remaking = false;
        }
    }

    // How it is re-made changed: after a Re-make here, made again from what it was, a moment after the last change.
    private async void Tweaked()
    {
        if (_old is not { } o) return;
        int tweak = ++_tweaks;
        await Task.Delay(300);
        if (tweak != _tweaks || _remaking) return;
        _remaking = true;
        Say("Re-making it");
        try
        {
            var from = new SongSample { Data = o.Data, LoopStart = o.LoopStart, LoopLength = o.LoopLength, Relative = o.Relative, FineTune = o.FineTune };
            (Remaker.Made? made, string why) = await Remaker.Make(from, _temp, Longest);
            if (made is null)
            {
                Say("It couldn't be re-made: " + why);
                return;
            }
            _before();
            Remaker.Apply(_sample(), made);
            _view.From = _view.To = -1;
            _after();
            Refresh();
            Say(Remaker.Says(made) + "; Hear before to compare");
        }
        finally
        {
            _remaking = false;
            if (tweak != _tweaks) Tweaked();
        }
    }

    // Put back as it came, if it has changed since (Ctrl+Z in the Music window brings the changes back), and closed.
    private void Cancel()
    {
        SongSample m = _sample();
        bool changed = !ReferenceEquals(m.Data, _came.Data) || m.LoopStart != _came.LoopStart || m.LoopLength != _came.LoopLength ||
                       m.PingPong != _came.PingPong || m.Relative != _came.Relative || m.FineTune != _came.FineTune;
        if (changed)
        {
            _before();
            (m.Data, m.LoopStart, m.LoopLength, m.PingPong, m.Relative, m.FineTune) = _came;
            _after();
        }
        Close();
    }

    private bool _holding;   // Space held: heard until it is let go

    private void OnKey(object? sender, KeyEventArgs e)
    {
        bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control);
        switch (e.Key)
        {
            case Key.Space:
                if (!_holding) Hear();   // once, not again as the key repeats
                _holding = true;
                break;
            case Key.A when control: Choose(0, _view.Data.Length); break;
            case Key.Z when control: _undo(true); break;
            case Key.Y when control: _undo(false); break;
            case Key.Delete or Key.Back: Change("Cut", d => [.. d[..Part.From], .. d[Part.To..]], need: true); break;
            case Key.Escape: Choose(-1, -1); break;
            default: return;
        }
        e.Handled = true;
    }
}
