using System.Globalization;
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
    public sbyte[] Data = [];
    public int From = -1, To = -1;           // chosen: [From, To), or -1
    public int LoopStart, LoopLength = 2;    // as the sample has it; looping if longer than 2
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

    public bool Loops => LoopLength > 2;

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
                low = Math.Min(low, Data[i] / 128f);
                high = Math.Max(high, Data[i] / 128f);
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
    private readonly Func<ModSample> _sample;
    private readonly Action _before, _after;
    private readonly Action<bool> _undo;
    private readonly SampleEditView _view = new() { Height = 300 };
    private readonly TextBlock _heading = new() { FontSize = 20, FontWeight = FontWeight.SemiBold };
    private readonly TextBlock _says = new() { Foreground = new SolidColorBrush(Color.Parse("#A8B2CB")), TextWrapping = TextWrapping.Wrap };
    private readonly string _folder = Path.Combine(Path.GetTempPath(), $"nexgen-cook-sample-{Environment.ProcessId}");
    private int _made;
    private int _shownIndex = -1;

    const int Rate = 8363;   // a sample's own speed: how it sounds at C-2
    const int Longest = 131070;

    public SampleWindow(Func<int> index, Func<ModSample> sample, Action before, Action after, Action<bool> undo)
    {
        _index = index;
        _sample = sample;
        _before = before;
        _after = after;
        _undo = undo;
        Title = "Nexgen Cook: sample";
        Icon = new WindowIcon(Avalonia.Platform.AssetLoader.Open(new Uri("avares://nexgen-cook/cook.ico")));
        Width = 980;
        Height = 560;
        MinWidth = 700;
        MinHeight = 440;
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
            var b = new Button { Content = text };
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
        Add("Reverse", "Backwards", () => Change("Reversed", d => { sbyte[] p = d[Part.From..Part.To]; Array.Reverse(p); return [.. d[..Part.From], .. p, .. d[Part.To..]]; }));
        Group("Loudness");
        Add("Fade in", "From nothing to as it is", () => Change("Faded in", d => Each(d, (v, t) => v * t)));
        Add("Fade out", "From as it is to nothing", () => Change("Faded out", d => Each(d, (v, t) => v * (1 - t))));
        Add("Normalise", "As loud as it can be without clipping", Normalise);
        Add("Louder", "Half again as loud, clipped at the most", () => Change("Louder", d => Each(d, (v, _) => v * 1.5)));
        Add("Quieter", "Two thirds as loud", () => Change("Quieter", d => Each(d, (v, _) => v / 1.5)));
        Group("Loop");
        Add("Loop this", "The loop made the part chosen", LoopChosen);
        Add("No loop", "Plays once", () => SetLoop(0, 2, "No loop"));

        Content = new Grid
        {
            Margin = new Thickness(18),
            RowDefinitions = new RowDefinitions("Auto,*,Auto,Auto"),
            RowSpacing = 10,
            Children =
            {
                _heading,
                new Border { [Grid.RowProperty] = 1, Child = _view },
                new Border { [Grid.RowProperty] = 2, Child = _says },
                new Border { [Grid.RowProperty] = 3, Child = buttons },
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
        Closed += (_, _) =>
        {
            try { Directory.Delete(_folder, true); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { /* playing still */ }
        };
        Refresh();
        Opened += (_, _) => _view.Focus();
    }

    // The sample as it is now: after an undo, or another chosen in the Music window.
    public void Refresh()
    {
        ModSample m = _sample();
        bool another = _index() != _shownIndex;
        _shownIndex = _index();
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

    static string Time(int samples) => (samples / (double)Rate).ToString("0.000", CultureInfo.InvariantCulture) + " s";

    private void Say(string? done = null)
    {
        sbyte[] d = _view.Data;
        if (d.Length == 0)
        {
            _says.Text = "No sound in it yet: WAV… or Make in the Music window, then shape it here.";
            return;
        }
        string chosen = _view.From >= 0 && _view.To > _view.From
            ? $"Chosen {_view.From:N0} to {_view.To:N0}: {_view.To - _view.From:N0} bytes, {Time(_view.To - _view.From)}"
            : "Drag across it to choose a part (Shift to go on from it, a double click for all)";
        string loop = _view.Loops ? $"loop {_view.LoopStart:N0} for {_view.LoopLength:N0}, its ends dragged" : "no loop";
        double zoom = d.Length / Math.Max(1, _view.ViewTo - _view.ViewFrom);
        _says.Text = (done is null ? "" : done + ". ") + $"{chosen}. {d.Length:N0} bytes, {Time(d.Length)} at C-2; {loop}; " +
                     (zoom > 1.01 ? $"zoomed ×{zoom:0.#}, " : "") + "the wheel zooms, with Shift it goes along. Ctrl+Z undoes.";
    }

    private void Choose(int from, int to)
    {
        _view.From = from;
        _view.To = to;
        _view.InvalidateVisual();
        Say();
    }

    // Each byte of the part, made anew from what it was and how far through the part it is (0 to 1).
    private sbyte[] Each(sbyte[] d, Func<double, double, double> make)
    {
        sbyte[] o = (sbyte[])d.Clone();
        (int from, int to) = Part;
        int n = Math.Max(1, to - from - 1);
        for (int i = from; i < to; i++)
            o[i] = (sbyte)Math.Clamp(Math.Round(make(d[i], (i - from) / (double)n)), -128, 127);
        return o;
    }

    // A change to the bytes: remembered, made, the loop kept inside, and the sample even, as a MOD's are.
    private void Change(string done, Func<sbyte[], sbyte[]> make, bool need = false)
    {
        if (_view.Data.Length == 0) return;
        if (need && !(_view.From >= 0 && _view.To > _view.From))
        {
            Say("Choose a part first, by dragging across the wave");
            return;
        }
        sbyte[] made = make(_view.Data);
        if (made.Length % 2 == 1) made = [.. made, 0];
        if (made.Length > Longest) made = made[..Longest];
        _before();
        ModSample m = _sample();
        bool shorter = made.Length != m.Data.Length;
        m.Data = made;
        if (m.Loops && m.LoopStart + m.LoopLength > made.Length)
        {
            m.LoopStart = Math.Min(m.LoopStart, Math.Max(0, made.Length - 4)) & ~1;
            m.LoopLength = Math.Max(2, (made.Length - m.LoopStart) & ~1);
            if (m.LoopLength < 4) m.LoopLength = 2;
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
        double by = 127.0 / most;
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
        ModSample m = _sample();
        m.LoopStart = start & ~1;
        m.LoopLength = length > 2 ? Math.Min(length & ~1, m.Data.Length - m.LoopStart) : 2;
        if (m.LoopLength < 4) m.LoopLength = 2;
        _after();
        Refresh();
        Say(done);
    }

    // As it sounds at C-2: a part chosen (not the loop), once; otherwise all of it, as a note plays it, through to its
    // loop's end and round the loop for a while, dying away at the last.
    private void Hear()
    {
        if (HeardWav() is { } path) Player.Play(path);
    }

    private string? HeardWav()
    {
        sbyte[] d = _view.Data;
        if (d.Length == 0) return null;
        bool part = _view.From >= 0 && _view.To > _view.From && !(_view.Loops && _view.From == _view.LoopStart && _view.To == _view.LoopStart + _view.LoopLength);
        List<sbyte> heard = [];
        if (part)
        {
            heard.AddRange(d[_view.From.._view.To]);
        }
        else
        {
            int end = _view.Loops ? Math.Min(d.Length, _view.LoopStart + _view.LoopLength) : d.Length;
            heard.AddRange(d[..end]);
            if (_view.Loops)
            {
                sbyte[] loop = d[_view.LoopStart..end];
                while (heard.Count < Rate * 3) heard.AddRange(loop);
                // The last tenth of a second dying away, rather than stopping mid-wave.
                int fade = Math.Min(heard.Count, Rate / 10);
                for (int i = 0; i < fade; i++)
                    heard[heard.Count - fade + i] = (sbyte)(heard[heard.Count - fade + i] * (fade - i) / fade);
            }
        }
        Directory.CreateDirectory(_folder);
        string path = Path.Combine(_folder, $"{_made++ % 8}.wav");
        int n = heard.Count;
        using (var w = new BinaryWriter(File.Create(path)))
        {
            w.Write("RIFF"u8);
            w.Write(36 + n);
            w.Write("WAVEfmt "u8);
            w.Write(16);
            w.Write((short)1);
            w.Write((short)1);
            w.Write(Rate);
            w.Write(Rate);
            w.Write((short)1);
            w.Write((short)8);
            w.Write("data"u8);
            w.Write(n);
            foreach (sbyte v in heard) w.Write((byte)(v + 128));   // 8-bit WAVs are unsigned
        }
        return path;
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
