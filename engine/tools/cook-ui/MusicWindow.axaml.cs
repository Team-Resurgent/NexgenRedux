using System.Diagnostics;
using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Platform.Storage;
using Avalonia.Threading;
using Avalonia.VisualTree;

namespace NexgenCook;

// Tracker music, ProTracker's MOD: patterns of notes typed the way trackers have them, the order they play in, and
// samples from recordings or from the Sounds window's lines. What is heard is the engine's own player, through
// cook music render, so a song sounds here as it will in the game.
public partial class MusicWindow : Window
{
    private ModSong _song = MakeNew();
    private string? _path;
    private byte[]? _clean;   // the song as last saved or opened; null, made here and never saved
    private bool _closing;    // asked already, and closing
    private int _order;                 // which order is shown
    private int _sample = 1;            // the sample notes are typed with, 1 to 31
    private bool _setting;
    private readonly List<byte[]> _undo = [], _redo = [];
    private List<ModCell[,]>? _copied;  // [one pattern-sized box] copied
    private readonly TempFiles _temp = new("music");
    // While it plays: changes sent to it, a few times a second.
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromMilliseconds(60) };

    // Keys as a piano: the lower row from Z, the upper from Q, an octave higher.
    internal static readonly Dictionary<Key, int> Piano = new()
    {
        [Key.Z] = 0, [Key.S] = 1, [Key.X] = 2, [Key.D] = 3, [Key.C] = 4, [Key.V] = 5, [Key.G] = 6, [Key.B] = 7, [Key.H] = 8, [Key.N] = 9, [Key.J] = 10, [Key.M] = 11,
        [Key.Q] = 12, [Key.D2] = 13, [Key.W] = 14, [Key.D3] = 15, [Key.E] = 16, [Key.R] = 17, [Key.D5] = 18, [Key.T] = 19, [Key.D6] = 20, [Key.Y] = 21, [Key.D7] = 22, [Key.U] = 23, [Key.I] = 24,
    };

    public MusicWindow()
    {
        InitializeComponent();
        Grid.Song = _song;
        NewSong.Click += async (_, _) =>
        {
            if (!await MayReplace("starting another")) return;
            Stop();
            Unmute();
            Remember();
            _song = MakeNew();
            _path = null;
            _clean = _song.Write();   // nothing in it to lose
            Shown();
        };
        _clean = _song.Write();
        // Changes not saved: asked about before the window goes.
        Closing += async (_, e) =>
        {
            if (_closing || !Unsaved) return;
            e.Cancel = true;
            if (await MayReplace("closing"))
            {
                _closing = true;
                Close();
            }
        };
        OpenSong.Click += async (_, _) => await Open();
        SaveSong.Click += async (_, _) => await Save(false);
        SaveSongAs.Click += async (_, _) => await Save(true);
        ImportMidi.Click += async (_, _) => await Import();
        ImportSid.Click += async (_, _) => await ImportFromSid();
        // An edit, not the window showing it (which comes later, as text boxes tell): only then are the bytes changed.
        SongTitle.TextChanged += (_, _) => { if (!_setting && SongTitle.Text != _song.ShownTitle) _song.Title = SongTitle.Text ?? ""; };
        Orders.SelectionChanged += (_, _) =>
        {
            if (_setting || Orders.SelectedIndex < 0) return;
            _order = Orders.SelectedIndex;
            ShowOrder();
            // A pattern playing by itself: the one chosen now, from the row it was on, so the beat goes on.
            if (IsPlaying && LoopHow() is "pattern" or "once")
            {
                _live.Play(_order, Math.Max(0, Grid.PlayRow));
                ShowPlaying();
            }
        };
        OrderPattern.ValueChanged += (_, _) =>
        {
            if (_setting || OrderPattern.Value is null) return;
            Remember();
            _song.Orders[_order] = (byte)(int)OrderPattern.Value;
            _song.Pattern(_song.Orders[_order]);
            ShowOrders();
            ShowOrder();
        };
        OrderAdd.Click += (_, _) => AddOrder(fresh: true);
        OrderCopy.Click += (_, _) => AddOrder(fresh: false);
        OrderRemove.Click += (_, _) => RemoveOrder();
        SampleList.SelectionChanged += (_, _) =>
        {
            if (_setting || SampleList.SelectedIndex < 0) return;
            _sample = SampleList.SelectedIndex + 1;
            ShowSample();
        };
        SampleName.TextChanged += (_, _) => { if (!_setting && SampleName.Text != Current.Shown) { Current.Title = SampleName.Text ?? ""; ShowSampleNames(); } };
        SampleVolume.ValueChanged += (_, _) => { if (!_setting) { Current.Volume = (int)SampleVolume.Value; SampleVolumeText.Text = Current.Volume.ToString(); } };
        LoopStart.ValueChanged += (_, _) => { if (!_setting) { Current.LoopStart = (int)(LoopStart.Value ?? 0) & ~1; } };
        LoopLength.ValueChanged += (_, _) => { if (!_setting) { Current.LoopLength = Math.Max(2, (int)(LoopLength.Value ?? 0) & ~1); } };
        FineTune.ValueChanged += (_, _) => { if (!_setting) { Current.FineTune = (int)(FineTune.Value ?? 0) & 15; } };
        SampleWav.Click += async (_, _) => await LoadWav();
        SampleClear.Click += (_, _) => { Remember(); _song.Samples[_sample - 1] = new ModSample(); ShowSample(); ShowSampleNames(); };
        SampleHear.Click += async (_, _) => await Preview(new ModCell { Period = ModSong.PeriodOf((int)(Octave.Value ?? 2) * 12 + 12), Sample = _sample });
        SampleFromLine.Click += async (_, _) => await FromLine();
        SampleEdit.Click += (_, _) => EditSound();
        PlaySong.Click += (_, _) => Play(Playing.Song);
        PlayPattern.Click += (_, _) => Play(Playing.Pattern);
        PlayHere.Click += (_, _) => Play(Playing.Here);
        StopIt.Click += (_, _) => Stop();
        LoopIt.IsCheckedChanged += (_, _) => { if (IsPlaying) _live.Loop(LoopHow()); ShowPlaying(); Grid.Focus(); };
        Grid.HeaderClicked += Mute;
        Grid.CursorShown += () => { SayCell(); ShowTiming(); };   // an F or D typed is seen in the boxes
        SongSpeed.ValueChanged += (_, _) => { if (!_setting && SongSpeed.Value is { } v) SetStart(false, (int)v); };
        SongTempo.ValueChanged += (_, _) => { if (!_setting && SongTempo.Value is { } v) SetStart(true, (int)v); };
        PatternRows.ValueChanged += (_, _) => { if (!_setting && PatternRows.Value is { } v) SetRows((int)v); };
        SongChannels.ValueChanged += async (_, _) => { if (!_setting && SongChannels.Value is { } v) await SetChannels((int)v); };
        EffectsKey.Click += (_, _) => ShowEffects();
        SampleWaveEdit.Click += (_, _) => EditWave();
        // The channels across, when there are more than fit.
        Grid.ChannelsShown += () =>
        {
            int of = _song.Channels, across = Grid.Across;
            _setting = true;
            ChannelBar.IsVisible = of > across;
            ChannelBar.Maximum = Math.Max(0, of - across);
            ChannelBar.ViewportSize = across;
            ChannelBar.SmallChange = 1;
            ChannelBar.LargeChange = across;
            ChannelBar.Value = Grid.First;
            _setting = false;
        };
        ChannelBar.ValueChanged += (_, _) => { if (!_setting && (int)Math.Round(ChannelBar.Value) != Grid.First) Grid.ScrollChannels((int)Math.Round(ChannelBar.Value)); };
        _live.At += Heard;
        _live.Ended += Stop;
        _live.Failed += why => Status.Text = why;
        EditMode.IsCheckedChanged += (_, _) => { if (EditMode.IsChecked != Grid.Editing) SetEditing(EditMode.IsChecked == true); Grid.Focus(); };
        Grid.Clicked += (_, _) => Grid.InvalidateVisual();
        _timer.Tick += (_, _) => Tick();
        AddHandler(KeyDownEvent, OnKey, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        // A note held while its key is.
        AddHandler(KeyUpEvent, (_, e) => { if (_jamKey == e.Key) LetGo(); }, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        Closed += (_, _) =>
        {
            _effects?.Close();
            _sampleWindow?.Close();
            Stop();
            _live.Dispose();
            _temp.Dispose();
        };
        Shown();
        Opened += (_, _) => Grid.Focus();
    }

    private static ModSong MakeNew()
    {
        ModSong s = ModSong.New();
        s.Title = "new song";
        return s;
    }

    private ModSample Current => _song.Samples[_sample - 1];

    private ModCell[,] Pattern => _song.Pattern(_song.Orders[_order]);

    // --- Showing what there is ---

    private void Shown()
    {
        _order = Math.Clamp(_order, 0, Math.Max(0, _song.SongLength - 1));
        Grid.Song = _song;
        _setting = true;
        SongTitle.Text = _song.ShownTitle;
        _setting = false;
        ShowOrders();
        ShowOrder();
        ShowSampleNames();
        ShowSample();
        Status.Text = $"{_song.Channels} channels, {_song.SongLength} orders, {_song.PatternCount} patterns" + (_path is null ? "" : $": {Path.GetFileName(_path)}");
    }

    private void ShowOrders()
    {
        _setting = true;
        Orders.ItemsSource = Enumerable.Range(0, _song.SongLength).Select(i => $"{i:D2}  {_song.Orders[i]:D2}").ToList();
        Orders.SelectedIndex = _order;
        _setting = false;
    }

    private void ShowOrder()
    {
        _setting = true;
        OrderPattern.Value = _song.Orders[_order];
        _setting = false;
        Grid.PatternIndex = _song.Orders[_order];
        ShowTiming();
        Grid.InvalidateVisual();
    }

    // --- Speed, tempo and rows: as trackers have them, F effects on the first row and a break ending a pattern ---

    // The F effects of a kind in the song's first pattern, row by row: speed (1 to 31) or tempo (32 and up). The first is
    // where the song sets it, wherever in its first rows that is.
    private static IEnumerable<(int Row, int Channel)> Fs(ModCell[,] p, bool tempo, int channels)
    {
        for (int r = 0; r < ModSong.Rows; r++)
            for (int c = 0; c < channels; c++)
                if (p[r, c].Effect == 0xF && p[r, c].Param > 0 && p[r, c].Param >= 32 == tempo)
                    yield return (r, c);
    }

    // Rows a pattern plays: to its first break, or all 64.
    private int RowsOf(ModCell[,] p)
    {
        for (int r = 0; r < ModSong.Rows; r++)
            for (int c = 0; c < _song.Channels; c++)
                if (p[r, c].Effect == 0xD || p[r, c].Effect == 0xB)
                    return r + 1;
        return ModSong.Rows;
    }

    // Channels added at the right, empty; or taken from the right, asked first if they have notes or effects in them.
    private async Task SetChannels(int channels)
    {
        if (channels == _song.Channels) return;
        if (channels < _song.Channels)
        {
            int used = 0;
            foreach (ModCell[,] p in _song.Patterns)
                for (int r = 0; r < ModSong.Rows; r++)
                    for (int c = channels; c < _song.Channels; c++)
                        if (p[r, c].Period != 0 || p[r, c].Sample != 0 || p[r, c].Effect != 0 || p[r, c].Param != 0)
                            used++;
            if (used > 0 && await Ask.Show(this, $"Channels {channels + 1} to {_song.Channels} have {used} notes and effects in them. Take them away?", "Take them away", "Keep them") != "Take them away")
            {
                _setting = true;
                SongChannels.Value = _song.Channels;
                _setting = false;
                return;
            }
        }
        Stop();
        Unmute();
        Remember();
        int lost = _song.SetChannels(channels);
        Grid.Channel = Math.Min(Grid.Channel, channels - 1);
        Shown();
        Status.Text = $"{channels} channels" + (lost > 0 ? $"; {lost} of the song's own effects (speed, tempo, jumps, breaks) in those taken away had no room to move to, and are gone" : "");
    }

    private void ShowTiming()
    {
        ModCell[,] first = _song.Pattern(_song.Orders[0]), here = _song.Pattern(_song.Orders[_order]);
        int speed = Fs(first, false, _song.Channels).Select(x => first[x.Row, x.Channel].Param).DefaultIfEmpty(6).First();
        int tempo = Fs(first, true, _song.Channels).Select(x => first[x.Row, x.Channel].Param).DefaultIfEmpty(125).First();
        _setting = true;
        SongChannels.Value = _song.Channels;
        SongSpeed.Value = speed;
        SongTempo.Value = tempo;
        PatternRows.Value = RowsOf(here);
        _setting = false;
        Grid.Length = RowsOf(here);
    }

    // The song's starting speed or tempo: the first F effect of its kind in its first pattern changed, or, if it has
    // none, one put on the first row where there is room; changes later in the song are its own.
    private void SetStart(bool tempo, int value)
    {
        ModCell[,] first = _song.Pattern(_song.Orders[0]);
        var have = Fs(first, tempo, _song.Channels).Take(1).ToList();
        int plain = tempo ? 125 : 6;
        int was = have.Count > 0 ? first[have[0].Row, have[0].Channel].Param : plain;
        if (was == value) return;
        Remember();
        if (tempo)
        {
            // The whole song faster or slower, as a tracker's tempo is: every tempo it has, by as much, so that its own
            // changes (a slowing at the end) keep their places in it.
            double by = (double)value / was;
            foreach (ModCell[,] p in _song.Patterns)
                for (int r = 0; r < ModSong.Rows; r++)
                    for (int c = 0; c < _song.Channels; c++)
                        if (p[r, c].Effect == 0xF && p[r, c].Param >= 32)
                            p[r, c].Param = Math.Clamp((int)Math.Round(p[r, c].Param * by), 32, 255);
            if (have.Count > 0) first[have[0].Row, have[0].Channel].Param = value;   // just as asked, not rounded
        }
        else if (have.Count > 0)
        {
            // Every one of the song's that says the same: a MIDI made into a MOD says its speed again at each
            // pattern's top. Those that say another are the song's own, and kept.
            foreach (ModCell[,] p in _song.Patterns)
                for (int r = 0; r < ModSong.Rows; r++)
                    for (int c = 0; c < _song.Channels; c++)
                        if (p[r, c].Effect == 0xF && p[r, c].Param == was)
                            p[r, c].Param = value;
        }
        int placed = 0;
        if (have.Count == 0 && value != plain)
        {
            // On the first row with room for it: the first, if a channel there has no effect; else as soon after as one
            // has, the rows before it at what every song begins with.
            (int Row, int Channel) room = (-1, -1);
            for (int r = 0; r < ModSong.Rows && room.Row < 0; r++)
                for (int c = 0; c < _song.Channels && room.Row < 0; c++)
                    if (first[r, c].Effect == 0 && first[r, c].Param == 0)
                        room = (r, c);
            if (room.Row < 0)
            {
                Step(_undo, _redo);   // nothing changed after all
                _redo.RemoveAt(_redo.Count - 1);
                Status.Text = $"Every channel has an effect on every row of the first pattern: there is no room for the {(tempo ? "tempo" : "speed")}. Clear one, and try again";
                ShowTiming();
                return;
            }
            first[room.Row, room.Channel].Effect = 0xF;
            first[room.Row, room.Channel].Param = value;
            placed = room.Row;
        }
        Status.Text = (tempo ? $"Tempo {value}: the whole song {(value > was ? "faster" : "slower")}, by {Math.Abs(value * 100 / was - 100)}%"
                             : $"Speed {value}" + (have.Count > 0 ? ", wherever the song said what it was" : ""))
                      + (placed > 0 ? $"; the first row had no room, so it is on row {placed:D2} of the first pattern" : "");
        // Heard now, not only when the song comes round to its first row: what is in force where it plays.
        if (IsPlaying && TimingAt(_live.Order, _live.Row) is (int speedNow, int tempoNow)) _live.Time(speedNow, tempoNow);
        ShowTiming();
        Grid.InvalidateVisual();
    }

    // The speed and tempo in force at a place in the song: the last of each said before it, playing it from the start.
    private (int Speed, int Tempo)? TimingAt(int order, int row)
    {
        int speed = 6, tempo = 125;
        for (int o = 0; o <= order && o < _song.SongLength; o++)
        {
            ModCell[,] p = _song.Pattern(_song.Orders[o]);
            for (int r = 0; r < (o < order ? ModSong.Rows : Math.Min(row + 1, ModSong.Rows)); r++)
                for (int c = 0; c < _song.Channels; c++)
                    if (p[r, c].Effect == 0xF && p[r, c].Param > 0)
                    {
                        if (p[r, c].Param < 32) speed = p[r, c].Param;
                        else tempo = p[r, c].Param;
                    }
        }
        return (speed, tempo);
    }

    // This pattern's rows: its breaks taken out, and one put on the last row, unless it is all 64.
    private void SetRows(int rows)
    {
        ModCell[,] p = Pattern;
        if (rows == RowsOf(p)) return;
        Remember();
        for (int r = 0; r < ModSong.Rows; r++)
            for (int c = 0; c < _song.Channels; c++)
                if (p[r, c].Effect == 0xD)
                    p[r, c].Effect = p[r, c].Param = 0;
        if (rows < ModSong.Rows)
        {
            int free = Enumerable.Range(0, _song.Channels).FirstOrDefault(c => p[rows - 1, c].Effect == 0 && p[rows - 1, c].Param == 0, -1);
            if (free < 0)
            {
                Status.Text = $"Every channel has an effect on row {rows - 1:D2}: there is no room for the break";
                ShowTiming();
                return;
            }
            p[rows - 1, free].Effect = 0xD;
            p[rows - 1, free].Param = 0;
        }
        Status.Text = $"Pattern {_song.Orders[_order]}: {rows} rows";
        ShowTiming();
        Grid.InvalidateVisual();
    }

    private void ShowSampleNames()
    {
        _setting = true;
        int keep = _sample - 1;
        SampleList.ItemsSource = _song.Samples.Select((m, i) => $"{i + 1:X2} {(m.Shown.Length > 0 ? m.Shown : m.Data.Length > 0 ? "(sample)" : "")}").ToList();
        SampleList.SelectedIndex = keep;
        _setting = false;
    }

    private void ShowSample()
    {
        _setting = true;
        ModSample m = Current;
        SampleName.Text = m.Shown;
        SampleVolume.Value = m.Volume;
        SampleVolumeText.Text = m.Volume.ToString();
        LoopStart.Value = m.LoopStart;
        LoopLength.Value = m.Loops ? m.LoopLength : 0;
        FineTune.Value = m.FineTune > 7 ? m.FineTune - 16 : m.FineTune;
        SampleWave.Samples = m.Data.Select(v => v / 128f).ToArray();
        _setting = false;
        _sampleWindow?.Refresh();
    }

    // --- The sample, large, to shape; and the cell under the cursor, said ---

    private SampleWindow? _sampleWindow;

    private void EditWave()
    {
        if (_sampleWindow is not null)
        {
            _sampleWindow.Activate();
            return;
        }
        _sampleWindow = new SampleWindow(() => _sample, () => Current, Remember, () => { ShowSample(); ShowSampleNames(); },
            back => { if (back) Step(_undo, _redo); else Step(_redo, _undo); });
        _sampleWindow.Closed += (_, _) => _sampleWindow = null;
        _sampleWindow.Show(this);
    }

    private void SayCell()
    {
        if (Grid.Row < 0 || Grid.Channel >= _song.Channels) return;
        ModCell c = Pattern[Grid.Row, Grid.Channel];
        var said = new List<string>();
        if (c.Period != 0) said.Add(ModSong.NoteName(c.Period));
        if (c.Sample != 0)
        {
            string name = _song.Samples[c.Sample - 1].Shown.Trim();
            said.Add($"sample {c.Sample:X2}" + (name.Length > 0 ? $" ({name})" : ""));
        }
        string effect = Effects.Say(c.Effect, c.Param);
        if (effect.Length > 0) said.Add(effect);
        string where = $"Row {Grid.Row:D2}, channel {Grid.Channel + 1}";
        CellSays.Text = said.Count > 0 ? $"{where}: {string.Join(", ", said)}"
            : Grid.Part >= 3 ? $"{where}: an effect is a digit or letter, 0 to F, and two more for its value; Effects says what each does"
            : $"{where}: empty";
    }

    private Window? _effects;

    // The key to the effects, in a window of its own, to keep open beside the pattern.
    private void ShowEffects()
    {
        if (_effects is not null)
        {
            _effects.Activate();
            return;
        }
        _effects = new Window
        {
            Title = "Nexgen Cook: effects", Icon = Icon, Width = 720, Height = 640, MinWidth = 480, MinHeight = 300,
            Background = Avalonia.Media.Brush.Parse("#10141F"), WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Content = new Border { Padding = new Avalonia.Thickness(18), Child = EffectsKeyContent() },
        };
        _effects.Closed += (_, _) => _effects = null;
        _effects.Show(this);
    }

    private static Control EffectsKeyContent()
    {
        var table = new Grid { ColumnDefinitions = new ColumnDefinitions("Auto,Auto,*"), ColumnSpacing = 14, RowSpacing = 6, Margin = new Avalonia.Thickness(4) };
        for (int i = 0; i < Effects.All.Length; i++)
        {
            (string written, string name, string does) = Effects.All[i];
            table.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
            var cells = new Control[]
            {
                new TextBlock { Text = written, FontFamily = new Avalonia.Media.FontFamily("Consolas,Menlo,monospace"), Foreground = Avalonia.Media.Brush.Parse("#7FB0FF") },
                new TextBlock { Text = name, FontWeight = Avalonia.Media.FontWeight.SemiBold },
                new TextBlock { Text = does, TextWrapping = Avalonia.Media.TextWrapping.Wrap, Foreground = Avalonia.Media.Brush.Parse("#A8B2CB") },
            };
            for (int k = 0; k < cells.Length; k++)
            {
                Avalonia.Controls.Grid.SetRow(cells[k], i);
                Avalonia.Controls.Grid.SetColumn(cells[k], k);
                table.Children.Add(cells[k]);
            }
        }
        var heading = new TextBlock { Text = "An effect is a digit or letter, then its value: two hex digits, x and y each one of them. Below the pattern, the cell under the cursor is said in words.", TextWrapping = Avalonia.Media.TextWrapping.Wrap, FontWeight = Avalonia.Media.FontWeight.SemiBold };
        var key = new Grid { RowDefinitions = new RowDefinitions("Auto,*"), RowSpacing = 12 };
        var scroll = new ScrollViewer { Content = table };
        Avalonia.Controls.Grid.SetRow(scroll, 1);
        key.Children.Add(heading);
        key.Children.Add(scroll);
        return key;
    }

    // --- Undo: the whole song before each change ---

    private void Remember()
    {
        _undo.Add(Snapshot(_song));
        if (_undo.Count > 200) _undo.RemoveAt(0);
        _redo.Clear();
    }

    private static byte[] Snapshot(ModSong s)
    {
        // The song as written, then every pattern, those not yet in its orders too.
        using var o = new MemoryStream();
        byte[] body = s.Write();
        o.Write(BitConverter.GetBytes(body.Length));
        o.Write(body);
        // The patterns themselves, all of them, after it.
        o.Write(BitConverter.GetBytes(s.Patterns.Count));
        foreach (ModCell[,] p in s.Patterns)
            foreach (ModCell c in p)
                o.Write([(byte)(c.Period >> 8), (byte)c.Period, (byte)c.Sample, (byte)c.Effect, (byte)c.Param]);
        return o.ToArray();
    }

    private static ModSong FromSnapshot(byte[] b)
    {
        int length = BitConverter.ToInt32(b, 0);
        ModSong s = ModSong.Read(b[4..(4 + length)]);
        int at = 4 + length;
        int count = BitConverter.ToInt32(b, at);
        at += 4;
        s.Patterns.Clear();
        for (int p = 0; p < count; p++)
        {
            var cells = ModSong.EmptyPattern(s.Channels);
            for (int r = 0; r < ModSong.Rows; r++)
                for (int c = 0; c < s.Channels; c++, at += 5)
                    cells[r, c] = new ModCell { Period = b[at] << 8 | b[at + 1], Sample = b[at + 2], Effect = b[at + 3], Param = b[at + 4] };
            s.Patterns.Add(cells);
        }
        return s;
    }

    private void Step(List<byte[]> from, List<byte[]> to)
    {
        if (from.Count == 0) return;
        to.Add(Snapshot(_song));
        _song = FromSnapshot(from[^1]);
        from.RemoveAt(from.Count - 1);
        Shown();
    }

    // --- Orders ---

    private void AddOrder(bool fresh)
    {
        if (_song.SongLength >= 128) return;
        Remember();
        int pattern = fresh ? _song.PatternCount : _song.Orders[_order];
        if (pattern > 63)
        {
            Status.Text = "64 patterns at most";
            return;
        }
        for (int i = _song.SongLength; i > _order + 1; i--)
            _song.Orders[i] = _song.Orders[i - 1];
        _song.Orders[_order + 1] = (byte)pattern;
        _song.Pattern(pattern);
        _song.SongLength++;
        _order++;
        ShowOrders();
        ShowOrder();
    }

    private void RemoveOrder()
    {
        if (_song.SongLength <= 1) return;
        Remember();
        for (int i = _order; i < 127; i++)
            _song.Orders[i] = _song.Orders[i + 1];
        _song.Orders[127] = 0;
        _song.SongLength--;
        _order = Math.Min(_order, _song.SongLength - 1);
        ShowOrders();
        ShowOrder();
    }

    // --- Typing ---

    private void OnKey(object? sender, KeyEventArgs e)
    {
        // Keys in the text boxes are theirs.
        if (e.Source is TextBox || e.Source is NumericUpDown || (e.Source as Control)?.FindAncestorOfType<NumericUpDown>() is not null)
            return;
        bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control), shift = e.KeyModifiers.HasFlag(KeyModifiers.Shift);
        switch (e.Key)
        {
            case Key.F5: Play(Playing.Song); e.Handled = true; return;
            case Key.F6: Play(Playing.Pattern); e.Handled = true; return;
            case Key.F7: Play(Playing.Here); e.Handled = true; return;
            case Key.F8: Stop(); e.Handled = true; return;
            case Key.F9: LoopIt.IsChecked = LoopIt.IsChecked != true; e.Handled = true; return;
            // Space: stops what plays; otherwise into edit mode, or out of it.
            case Key.Space: if (IsPlaying) Stop(); else SetEditing(!Grid.Editing); e.Handled = true; return;
        }
        if (control)
        {
            switch (e.Key)
            {
                case Key.S: _ = Save(false); break;
                case Key.Z: Step(_undo, _redo); break;
                case Key.Y: Step(_redo, _undo); break;
                case Key.C: CopyBox(false); break;
                case Key.X: CopyBox(true); break;
                case Key.V: PasteBox(); break;
                case Key.Up: Transpose(shift ? 12 : 1); break;
                case Key.Down: Transpose(shift ? -12 : -1); break;
                default: return;
            }
            e.Handled = true;
            Grid.InvalidateVisual();
            return;
        }
        // Moving, and choosing a box with Shift.
        int row = Grid.Row, channel = Grid.Channel, part = Grid.Part;
        switch (e.Key)
        {
            case Key.Up: row--; break;
            case Key.Down: row++; break;
            case Key.PageUp: row -= 16; break;
            case Key.PageDown: row += 16; break;
            case Key.Home: row = 0; break;
            case Key.End: row = ModSong.Rows - 1; break;
            case Key.Left: part--; if (part < 0) { part = 5; channel--; } break;
            case Key.Right: part++; if (part > 5) { part = 0; channel++; } break;
            case Key.Tab: channel += shift ? -1 : 1; part = 0; break;
            default: row = -100; break;
        }
        if (row != -100)
        {
            Grid.Anchor = shift && e.Key != Key.Tab ? Grid.Anchor ?? (Grid.Row, Grid.Channel) : null;
            Grid.Row = Math.Clamp(row, 0, ModSong.Rows - 1);
            Grid.Channel = Math.Clamp(channel, 0, _song.Channels - 1);
            Grid.Part = part;
            Grid.InvalidateVisual();
            e.Handled = true;
            return;
        }
        // Out of edit mode the keys are a piano to play the sample chosen, and nothing is written.
        if (!Grid.Editing)
        {
            if (Piano.TryGetValue(e.Key, out int played))
            {
                if (!e.KeyModifiers.HasFlag(KeyModifiers.Control) && _jamKey != e.Key)
                    _ = Preview(new ModCell { Period = ModSong.PeriodOf(Math.Clamp((int)(Octave.Value ?? 2) * 12 + played, 0, 59)), Sample = _sample }, e.Key);
                e.Handled = true;
            }
            return;
        }
        // While it plays, a note is written where it is heard: recorded, as it is played in.
        bool recording = IsPlaying && Grid.PlayRow >= 0;
        ModCell cell = Pattern[recording ? Grid.PlayRow : Grid.Row, Grid.Channel];
        if (e.Key is Key.Delete or Key.Back or Key.OemPeriod)
        {
            Remember();
            if (Grid.Box is { } b)
            {
                for (int r = b.Row0; r <= b.Row1; r++)
                    for (int c = b.Ch0; c <= b.Ch1; c++)
                        Pattern[r, c] = new ModCell();
                Grid.Anchor = null;
            }
            else if (Grid.Part == 0) { cell.Period = 0; cell.Sample = 0; }
            else if (Grid.Part <= 2) cell.Sample = 0;
            else { cell.Effect = 0; cell.Param = 0; }
            Down();
            e.Handled = true;
            return;
        }
        if (Grid.Part == 0 && Piano.TryGetValue(e.Key, out int key))
        {
            Remember();
            int note = Math.Clamp((int)(Octave.Value ?? 2) * 12 + key, 0, 59);
            cell.Period = ModSong.PeriodOf(note);
            cell.Sample = _sample;
            // Heard as it is typed, on its channel, the song playing or not; recorded, where it is heard.
            _ = Preview(cell.Copy(), e.Key);
            if (recording)
            {
                Grid.InvalidateVisual();
            }
            else
            {
                Down();
            }
            e.Handled = true;
            return;
        }
        int digit = Hex(e.Key);
        if (Grid.Part > 0 && digit >= 0)
        {
            Remember();
            switch (Grid.Part)
            {
                case 1: cell.Sample = Math.Min(31, digit << 4 | (cell.Sample & 15)); break;
                case 2: cell.Sample = Math.Min(31, (cell.Sample & 0xF0) | digit); break;
                case 3: cell.Effect = digit; break;
                case 4: cell.Param = digit << 4 | (cell.Param & 15); break;
                case 5: cell.Param = (cell.Param & 0xF0) | digit; break;
            }
            // Along the field, digit by digit; down a row after its last, back to its first.
            if (Grid.Part is 1 or 3 or 4)
            {
                Grid.Part++;
                Grid.InvalidateVisual();
            }
            else
            {
                Grid.Part = Grid.Part == 2 ? 1 : 3;
                Down();
            }
            e.Handled = true;
        }
    }

    private void SetEditing(bool on)
    {
        Grid.Editing = on;
        EditMode.IsChecked = on;
        Grid.InvalidateVisual();
        Status.Text = on ? "Editing: keys write notes, and record them while it plays. Space to stop editing" : "Not editing: keys play the sample chosen. Space to edit";
    }

    private static int Hex(Key k) => k switch
    {
        >= Key.D0 and <= Key.D9 => k - Key.D0,
        >= Key.NumPad0 and <= Key.NumPad9 => k - Key.NumPad0,
        >= Key.A and <= Key.F => 10 + (k - Key.A),
        _ => -1,
    };

    private void Down()
    {
        Grid.Row = Math.Min(ModSong.Rows - 1, Grid.Row + (int)(EditStep.Value ?? 1));
        Grid.InvalidateVisual();
    }

    private void CopyBox(bool cut)
    {
        var b = Grid.Box ?? (Grid.Row, Grid.Row, Grid.Channel, Grid.Channel);
        var box = new ModCell[b.Row1 - b.Row0 + 1, b.Ch1 - b.Ch0 + 1];
        if (cut) Remember();
        for (int r = b.Row0; r <= b.Row1; r++)
            for (int c = b.Ch0; c <= b.Ch1; c++)
            {
                box[r - b.Row0, c - b.Ch0] = Pattern[r, c].Copy();
                if (cut) Pattern[r, c] = new ModCell();
            }
        _copied = [box];
        Status.Text = $"{box.GetLength(0)} rows of {box.GetLength(1)} channels copied";
    }

    private void PasteBox()
    {
        if (_copied is null) return;
        Remember();
        ModCell[,] box = _copied[0];
        for (int r = 0; r < box.GetLength(0) && Grid.Row + r < ModSong.Rows; r++)
            for (int c = 0; c < box.GetLength(1) && Grid.Channel + c < _song.Channels; c++)
                Pattern[Grid.Row + r, Grid.Channel + c] = box[r, c].Copy();
    }

    // The notes in the box, or the cell, up or down by semitones.
    private void Transpose(int by)
    {
        Remember();
        var b = Grid.Box ?? (Grid.Row, Grid.Row, Grid.Channel, Grid.Channel);
        for (int r = b.Row0; r <= b.Row1; r++)
            for (int c = b.Ch0; c <= b.Ch1; c++)
                if (Pattern[r, c].Period > 0)
                    Pattern[r, c].Period = ModSong.PeriodOf(Math.Clamp(ModSong.NoteOf(Pattern[r, c].Period) + by, 0, 59));
    }

    // --- Hearing it: the engine's player, held playing by cook music play ---

    private enum Playing { Song, Pattern, Here }

    private string Temp(string ending) => _temp.Next(ending);

    private readonly LivePlayer _live = new();
    private Playing _playing;
    private readonly HashSet<int> _muted = [];

    private bool IsPlaying => _live.Playing;

    // How it goes on, as what plays and Loop say.
    private string LoopHow() => (_playing, LoopIt.IsChecked == true) switch
    {
        (Playing.Song, true) => "song",
        (Playing.Song, false) => "off",
        (Playing.Pattern, false) => "once",
        (Playing.Here, false) => "off",
        _ => "pattern",
    };

    // From the start, the pattern, or the cursor.
    private void Play(Playing what)
    {
        _playing = what;
        int order = what == Playing.Song ? 0 : _order, row = what == Playing.Here ? Grid.Row : 0;
        _live.Open(_song.Write());
        _live.Loop(LoopHow());
        _live.Play(order, row);
        _timer.Start();
        ShowPlaying();
    }

    // The buttons as what plays is.
    private void ShowPlaying()
    {
        bool on = IsPlaying;
        PlaySong.Classes.Set("accent", on && _playing == Playing.Song);
        PlayPattern.Classes.Set("accent", on && _playing == Playing.Pattern);
        PlayHere.Classes.Set("accent", on && _playing == Playing.Here);
        StopIt.IsEnabled = on;
        string looped = LoopIt.IsChecked == true ? ", round and round" : "";
        Status.Text = !on ? "" : _playing switch
        {
            Playing.Song => "Playing the song" + (LoopIt.IsChecked == true ? ", round again as it ends" : ""),
            Playing.Pattern => $"Playing pattern {_song.Orders[Math.Min(_live.Order, _song.SongLength - 1)]}" + looped,
            _ => LoopIt.IsChecked == true ? "Playing the pattern from the cursor" + looped : "Playing from the cursor",
        } + (_muted.Count > 0 ? $"; {_muted.Count} channel{(_muted.Count == 1 ? "" : "s")} muted" : "");
    }

    // After a change to what is heard: taken in as it plays.
    private Task Again()
    {
        if (IsPlaying) _live.Update(_song.Write());
        return Task.CompletedTask;
    }

    // As it plays: each change sent, as it is made.
    private void Tick()
    {
        if (!IsPlaying)
        {
            Stop();
            return;
        }
        _live.Update(_song.Write());
    }

    private void Heard(int order, int row)
    {
        // The song followed through its orders; a pattern alone, kept to.
        if (_playing != Playing.Pattern && LoopHow() != "pattern" && order != _order && order < _song.SongLength)
        {
            _order = order;
            _setting = true;
            Orders.SelectedIndex = order;
            _setting = false;
            ShowOrder();
        }
        Grid.PlayRow = row;
        Grid.InvalidateVisual();
    }

    private void Stop()
    {
        _timer.Stop();
        _live.Stop();
        Player.Stop();
        Grid.PlayRow = -1;
        Grid.InvalidateVisual();
        ShowPlaying();
    }

    // Every channel heard: for another song.
    private void Unmute()
    {
        if (_muted.Count == 0) return;
        foreach (int c in _muted) _live.Mute(c, false);
        _muted.Clear();
        Grid.InvalidateVisual();
    }

    // A channel heard, or not; alone, every other not, and alone again, all heard.
    private void Mute(int channel, bool alone)
    {
        if (alone)
        {
            bool already = _muted.Count == _song.Channels - 1 && !_muted.Contains(channel);
            _muted.Clear();
            if (!already)
                for (int c = 0; c < _song.Channels; c++)
                    if (c != channel) _muted.Add(c);
        }
        else if (!_muted.Remove(channel))
        {
            _muted.Add(channel);
        }
        for (int c = 0; c < 32; c++)
            _live.Mute(c, _muted.Contains(c));
        Grid.Muted = _muted;
        Grid.InvalidateVisual();
        ShowPlaying();
    }

    // A note as it is typed: that sample at that pitch, as the engine plays it.
    // By the live player, at once, on the cursor's channel: held while its key is, as a tracker has it; with no key,
    // let go after a little while.
    private Key? _jamKey;
    private int _jamChannel = -1;
    private int _jams;   // each note played: a later one isn't let go by an earlier one's timer

    private async Task Preview(ModCell cell, Key? key = null)
    {
        if (cell.Sample < 1 || cell.Sample > _song.Samples.Length || _song.Samples[cell.Sample - 1].Data.Length == 0 || cell.Period == 0)
            return;
        _live.Update(_song.Write());   // the samples as they are now
        _jamChannel = Grid.Channel;
        _jamKey = key;
        _live.Note(_jamChannel, cell.Sample, cell.Period);
        int jam = ++_jams;
        if (key is null)
        {
            await Task.Delay(1200);
            if (jam == _jams) LetGo();
        }
    }

    private void LetGo()
    {
        if (_jamChannel >= 0) _live.Note(_jamChannel, 0, 0);
        _jamChannel = -1;
        _jamKey = null;
    }

    // --- Files ---

    private static readonly FilePickerFileType ModFiles = new("ProTracker MOD") { Patterns = ["*.mod"] };

    // Whether the song has changes not saved.
    private bool Unsaved => _clean is null || !_song.Write().AsSpan().SequenceEqual(_clean);

    // Before the song is replaced: if it has changes not saved, whether to save them first, or not, or not go on.
    private async Task<bool> MayReplace(string doing)
    {
        if (!Unsaved) return true;
        string name = _path is not null ? Path.GetFileName(_path) : _song.Title.Trim().Length > 0 ? _song.ShownTitle.Trim() : "This song";
        string? answer = await Ask.Show(this, $"{name} has changes that aren't saved. Save them before {doing}?", "Save", "Don't save", "Cancel");
        if (answer == "Save")
        {
            await Save(false);
            return !Unsaved;   // not if the saving was given up
        }
        return answer == "Don't save";
    }

    private async Task Open()
    {
        if (!await MayReplace("opening another")) return;
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = "A song", FileTypeFilter = [ModFiles] });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        OpenPath(path);
    }

    public void OpenPath(string path)
    {
        Stop();   // the song playing is the one going
        Unmute();
        try
        {
            ModSong s = ModSong.Read(File.ReadAllBytes(path));
            Remember();
            _song = s;
            _path = path;
            _clean = _song.Write();
            _order = 0;
            Shown();
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException)
        {
            Status.Text = e.Message;
        }
    }

    private static readonly FilePickerFileType WavFiles = new("WAV, the song heard, once through") { Patterns = ["*.wav"] };
    private static readonly FilePickerFileType OggFiles = new("Ogg Vorbis, the song heard, once through") { Patterns = ["*.ogg"] };

    // As a MOD; or, asked where, as it sounds, a WAV or Ogg, from its start, once through: the MOD still the one
    // being changed.
    private async Task Save(bool asked)
    {
        string? path = _path;
        if (asked || path is null)
        {
            IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
            {
                Title = "Save the song", DefaultExtension = "mod", SuggestedFileName = (_song.Title.Length > 0 ? _song.ShownTitle.Trim() : "song").Replace(' ', '-') + ".mod",
                FileTypeChoices = asked ? [ModFiles, WavFiles, OggFiles] : [ModFiles],
            });
            path = file?.TryGetLocalPath();
        }
        if (path is null) return;
        string ending = Path.GetExtension(path).ToLowerInvariant();
        if (ending is ".wav" or ".ogg")
        {
            string song = Temp(".mod");
            await File.WriteAllBytesAsync(song, _song.Write());
            Status.Text = $"Making {Path.GetFileName(path)}…";
            (int code, string output, string error) = await FontTool.Run(["music", "render", song, path]);
            Status.Text = code == 0 ? $"Saved {Path.GetFileName(path)}, {output.Trim()[(output.Trim().LastIndexOf(": ", StringComparison.Ordinal) + 2)..]}" : error.Trim();
            return;
        }
        await File.WriteAllBytesAsync(path, _song.Write());
        _path = path;
        _clean = _song.Write();
        Status.Text = $"Saved {Path.GetFileName(path)}";
    }

    private async Task Import()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A MIDI file", FileTypeFilter = [new FilePickerFileType("MIDI") { Patterns = ["*.mid", "*.midi"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } midi) return;
        Stop();
        // Which sample each channel and drum is to be: the song's own, if it has them, or sounds made here.
        string mine = Temp(".mod");
        await File.WriteAllBytesAsync(mine, _song.Write());
        var choose = new MidiImportWindow(midi, _song, mine);
        await choose.ShowDialog(this);
        if (choose.Arguments is not { } chosen) return;
        if (!await MayReplace("the MIDI replaces it")) return;
        await Imported(midi, chosen);
    }

    private async Task ImportFromSid()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A SID tune", FileTypeFilter = [new FilePickerFileType("SID") { Patterns = ["*.sid", "*.SID"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } sid) return;
        Stop();
        var choose = new SidImportWindow(sid);
        await choose.ShowDialog(this);
        if (choose.Arguments is not { } chosen) return;
        if (!await MayReplace("the SID tune replaces it")) return;
        await Imported(sid, chosen);
    }

    // A MIDI or SID file made into a MOD, with what was chosen, and opened.
    private async Task Imported(string from, List<string> chosen)
    {
        string to = Temp(".mod");
        Status.Text = "Making it into a MOD…";
        (int code, string output, string error) = await FontTool.Run(["music", "import", from, to, .. chosen]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            return;
        }
        OpenPath(to);
        _path = null;   // saved where the user says, not the made one
        _clean = null;  // and not saved yet
        Status.Text = output.Trim()[(output.Trim().LastIndexOf(": ", StringComparison.Ordinal) + 2)..];
    }

    // --- Samples ---

    private const int MostSample = 131070;   // ProTracker's longest
    private const int SampleRate = 8363;     // heard at its own pitch at C-2

    private void UseSamples(float[] mono, int rate, string name, bool loop, bool quietly = false)
    {
        // Brought to the rate a MOD's C-2 plays at, and to 8 bits.
        int n = Math.Min(MostSample, (int)((long)mono.Length * SampleRate / rate)) & ~1;
        var data = new sbyte[n];
        for (int i = 0; i < n; i++)
        {
            double at = (double)i * rate / SampleRate;
            int k = (int)at;
            float a = mono[Math.Min(k, mono.Length - 1)], b = mono[Math.Min(k + 1, mono.Length - 1)];
            data[i] = (sbyte)Math.Clamp(Math.Round((a + (b - a) * (float)(at - k)) * 127), -128, 127);
        }
        if (!quietly) Remember();   // a live change is one change, not one for each slider's step
        ModSample m = Current;
        m.Data = data;
        m.Title = name.Length > 22 ? name[..22] : name;
        m.Volume = 64;
        m.LoopStart = 0;
        m.LoopLength = loop ? n : 2;
        ShowSample();
        ShowSampleNames();
        Status.Text = $"Sample {_sample:X2}: {n} samples" + (mono.Length * SampleRate / rate > MostSample ? ", cut to ProTracker's longest" : "");
    }

    private async Task LoadWav()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A recording", FileTypeFilter = [new FilePickerFileType("WAV") { Patterns = ["*.wav"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        if (Wav.ReadAny(path, out int rate) is not { } mono)
        {
            Status.Text = "That WAV can't be read: 8, 16, 24 or 32-bit PCM, or float";
            return;
        }
        UseSamples(mono, rate, Path.GetFileNameWithoutExtension(path), false);
    }

    private async Task FromLine(bool quietly = false)
    {
        string line = (SoundLine.Text ?? "").Trim();
        if (line.Length == 0) return;
        string wav = Temp(".wav");
        (int code, _, string error) = await FontTool.Run(["sound", line, wav]);
        if (code != 0 || Wav.ReadAny(wav, out int rate) is not { } mono)
        {
            Status.Text = error.Trim();
            return;
        }
        UseSamples(mono, rate, line, LoopMade.IsChecked == true, quietly);
        _lines[_sample] = line;
    }

    // The lines samples were made from here, so that they can be changed again.
    private readonly Dictionary<int, string> _lines = [];

    private void EditSound()
    {
        int sample = _sample;
        string line = _lines.GetValueOrDefault(sample, (SoundLine.Text ?? "").Trim());
        if (line.Length == 0) line = "square 261.6 0.5s vol 0.5 fade 0";
        async Task Remake(string made)
        {
            int was = _sample;
            _sample = sample;
            SoundLine.Text = made;
            await FromLine(quietly: true);
            _sample = was;
            ShowSample();
            await Again();
        }
        new SoundWindow(line, made => _ = Remake(made), made => _ = Remake(made)).Show(this);
        // Opening it changes nothing: the sample is made again only as something is changed there.
        Status.Text = _lines.ContainsKey(sample)
            ? "Changes in the Sounds window are heard in the song as they are made: play it, and move the sliders"
            : "This sample wasn't made from a line here, so the Sounds window starts from another sound: the sample is it only once you change something there, or Use in the song";
    }
}
