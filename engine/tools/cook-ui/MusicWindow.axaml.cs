using System.Diagnostics;
using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Platform.Storage;
using Avalonia.Threading;
using Avalonia.VisualTree;

namespace NexgenCook;

// Tracker music, FastTracker 2's XM (a MOD or S3M opened becomes one): patterns of notes typed the way trackers have
// them, as OpenMPT shows them, the order they play in, and instruments from recordings or from the Sounds window's
// lines. What is heard is the engine's own player, through cook music, so a song sounds here as it will in the game.
public partial class MusicWindow : Window
{
    private Song _song = MakeNew();
    private string? _path;
    private byte[]? _clean;   // the song as last saved or opened; null, made here and never saved
    private bool _closing;    // asked already, and closing
    private int _order;                 // which order is shown
    private int _sample = 1;            // the instrument notes are typed with, 1 to 128
    private bool _setting;
    private readonly List<byte[]> _undo = [], _redo = [];
    private List<SongCell[,]>? _copied;  // [one pattern-sized box] copied
    private bool _changed;              // since it was last sent to what plays it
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
            Settled(blank: true);
        };
        _clean = _song.Write();
        Settled(blank: true);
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
        // An edit, not the window showing it (which comes later, as text boxes tell): only then are the bytes changed.
        SongTitle.TextChanged += (_, _) =>
        {
            if (!_setting && SongTitle.Text != _song.ShownTitle)
            {
                _song.Title = SongTitle.Text ?? "";
                Touched();
            }
        };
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
            // The song playing: on from the start of the order chosen.
            else if (IsPlaying)
            {
                _live.Play(_order, 0);
                ShowPlaying();
            }
        };
        OrderPattern.ValueChanged += (_, _) =>
        {
            if (_setting || OrderPattern.Value is null) return;
            Remember();
            _song.Orders[_order] = (byte)Math.Min(Song.MostPatterns - 1, (int)OrderPattern.Value);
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
        // An instrument clicked is heard, at the octave's C; clicked again, heard again.
        SampleList.Tapped += async (_, _) =>
        {
            if (SampleList.SelectedIndex >= 0)
                await Preview(new SongCell { Note = Math.Clamp((int)(Octave.Value ?? 4) * 12 + 1, 1, 96), Instrument = _sample });
        };
        SampleName.TextChanged += (_, _) => { if (!_setting && SampleName.Text != Current.Shown) { Current.Title = SampleName.Text ?? ""; ShowSampleNames(); } };
        SampleVolume.ValueChanged += (_, _) => { if (!_setting) { Current.Volume = (int)SampleVolume.Value; SampleVolumeText.Text = Current.Volume.ToString(); Touched(); } };
        LoopStart.ValueChanged += (_, _) => { if (!_setting) { Current.LoopStart = Math.Min(Current.Data.Length, (int)(LoopStart.Value ?? 0)); Touched(); } };
        LoopLength.ValueChanged += (_, _) => { if (!_setting) { Current.LoopLength = Math.Max(0, Math.Min(Current.Data.Length - Current.LoopStart, (int)(LoopLength.Value ?? 0))); Touched(); } };
        FineTune.ValueChanged += (_, _) => { if (!_setting) { Current.FineTune = Math.Clamp((int)(FineTune.Value ?? 0), -128, 127); Touched(); } };
        Relative.ValueChanged += (_, _) => { if (!_setting) { Current.Relative = Math.Clamp((int)(Relative.Value ?? 0), -96, 95); Touched(); } };
        SampleWav.Click += async (_, _) => await LoadWav();
        SampleClear.Click += (_, _) => { Remember(); _song.Samples[_sample - 1] = new SongSample(); ShowSample(); ShowSampleNames(); };
        SampleHear.Click += async (_, _) => await Preview(new SongCell { Note = Math.Clamp((int)(Octave.Value ?? 4) * 12 + 1, 1, 96), Instrument = _sample });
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
        PatternRows.ValueChanged += async (_, _) => { if (!_setting && PatternRows.Value is { } v) await SetRows((int)v); };
        SongChannels.ValueChanged += async (_, _) => { if (!_setting && SongChannels.Value is { } v) await SetChannels((int)v); };
        EffectsKey.Click += (_, _) => ShowEffects();
        SampleWaveEdit.Click += (_, _) => EditWave();
        SampleRemake.Click += async (_, _) => await Remake([_sample]);
        SampleRemakeAll.Click += async (_, _) => await Remake(Enumerable.Range(1, _song.Samples.Length).ToList());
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

    private static Song MakeNew()
    {
        Song s = Song.New();
        s.Title = "new song";
        return s;
    }

    private SongSample Current => _song.Samples[_sample - 1];

    private SongCell[,] Pattern => _song.Pattern(_song.Orders[_order]);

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

    // --- Speed, tempo and rows: the song's own speed and tempo, as an XM begins it, and each pattern's own rows ---

    // Channels added at the right, empty; or taken from the right, asked first if they have notes or effects in them.
    private async Task SetChannels(int channels)
    {
        if (channels == _song.Channels) return;
        if (channels < _song.Channels)
        {
            int used = 0;
            foreach (SongCell[,] p in _song.Patterns)
                for (int r = 0; r < p.GetLength(0); r++)
                    for (int c = channels; c < _song.Channels; c++)
                        if (!p[r, c].Empty)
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
        SongCell[,] here = _song.Pattern(_song.Orders[_order]);
        _setting = true;
        SongChannels.Value = _song.Channels;
        SongSpeed.Value = _song.Speed;
        SongTempo.Value = _song.Tempo;
        PatternRows.Value = here.GetLength(0);
        _setting = false;
    }

    // The song's starting speed or tempo, as an XM keeps them. Tempo is the whole song faster or slower, as a tracker's
    // is: every tempo it sets later, by as much, so that its own changes keep their places in it. Speeds it sets later
    // that say the same as it began are changed with it; those that say another are the song's own, and kept.
    private void SetStart(bool tempo, int value)
    {
        int was = tempo ? _song.Tempo : _song.Speed;
        if (was == value) return;
        Remember();
        double by = (double)value / was;
        foreach (SongCell[,] p in _song.Patterns)
            for (int r = 0; r < p.GetLength(0); r++)
                for (int c = 0; c < _song.Channels; c++)
                    if (p[r, c].Effect == 0xF && p[r, c].Param > 0)
                    {
                        if (tempo && p[r, c].Param >= 32) p[r, c].Param = Math.Clamp((int)Math.Round(p[r, c].Param * by), 32, 255);
                        else if (!tempo && p[r, c].Param == was) p[r, c].Param = value;
                    }
        if (tempo) _song.Tempo = value;
        else _song.Speed = value;
        Status.Text = tempo ? $"Tempo {value}: the whole song {(value > was ? "faster" : "slower")}, by {Math.Abs(value * 100 / was - 100)}%" : $"Speed {value}";
        // Heard now, not only when the song comes round to its first row: what is in force where it plays.
        if (IsPlaying && TimingAt(_live.Order, _live.Row) is (int speedNow, int tempoNow)) _live.Time(speedNow, tempoNow);
        ShowTiming();
        Grid.InvalidateVisual();
    }

    // The speed and tempo in force at a place in the song: the last of each said before it, playing it from the start.
    private (int Speed, int Tempo)? TimingAt(int order, int row)
    {
        int speed = _song.Speed, tempo = _song.Tempo;
        for (int o = 0; o <= order && o < _song.SongLength; o++)
        {
            SongCell[,] p = _song.Pattern(_song.Orders[o]);
            int rows = p.GetLength(0);
            for (int r = 0; r < (o < order ? rows : Math.Min(row + 1, rows)); r++)
                for (int c = 0; c < _song.Channels; c++)
                    if (p[r, c].Effect == 0xF && p[r, c].Param > 0)
                    {
                        if (p[r, c].Param < 32) speed = p[r, c].Param;
                        else tempo = p[r, c].Param;
                    }
        }
        return (speed, tempo);
    }

    // This pattern's rows, 1 to 256: those past the end taken away, asked first if they have anything in them.
    private async Task SetRows(int rows)
    {
        SongCell[,] p = Pattern;
        if (rows == p.GetLength(0)) return;
        int used = 0;
        for (int r = rows; r < p.GetLength(0); r++)
            for (int c = 0; c < _song.Channels; c++)
                if (!p[r, c].Empty) used++;
        if (used > 0 && await Ask.Show(this, $"Rows {rows} to {p.GetLength(0) - 1} have {used} notes and effects in them. Take them away?", "Take them away", "Keep them") != "Take them away")
        {
            ShowTiming();
            return;
        }
        Remember();
        _song.SetRows(_song.Orders[_order], rows);
        Grid.Row = Math.Min(Grid.Row, rows - 1);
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
        SongSample m = Current;
        SampleName.Text = m.Shown;
        SampleVolume.Value = m.Volume;
        SampleVolumeText.Text = m.Volume.ToString();
        LoopStart.Value = m.LoopStart;
        LoopLength.Value = m.Loops ? m.LoopLength : 0;
        FineTune.Value = m.FineTune;
        Relative.Value = m.Relative;
        SampleWave.Samples = m.Data.Select(v => v / 32768f).ToArray();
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
        if (Grid.Row >= Pattern.GetLength(0)) return;
        SongCell c = Pattern[Grid.Row, Grid.Channel];
        var said = new List<string>();
        if (c.Note == SongCell.Off) said.Add("the note let go");
        else if (c.Note != 0) said.Add(Song.NoteName(c.Note));
        if (c.Instrument != 0)
        {
            string name = c.Instrument <= _song.Samples.Length ? _song.Samples[c.Instrument - 1].Shown.Trim() : "";
            said.Add($"instrument {c.Instrument:X2}" + (name.Length > 0 ? $" ({name})" : ""));
        }
        string volume = Effects.SayVolume(c.Volume);
        if (volume.Length > 0) said.Add(volume);
        string effect = Effects.Say(c.Effect, c.Param);
        if (effect.Length > 0) said.Add(effect);
        string where = $"Row {Grid.Row:D2}, channel {Grid.Channel + 1}";
        // The cell under the cursor, said in words, in the status bar.
        Status.Text = said.Count > 0 ? $"{where}: {string.Join(", ", said)}"
            : Grid.Part >= 5 ? $"{where}: an effect is a digit or letter, 0 to 9 or A to Z, and two hex digits for its value; Effects says what each does"
            : Grid.Part >= 3 ? $"{where}: the volume, 00 to 64, typed in tens and ones"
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
        var heading = new TextBlock { Text = "An effect is a digit or letter, then its value: two hex digits, x and y each one of them. The volume column, before it, is v and a loudness (v00 to v64) or a letter for its own effects. Below the pattern, the cell under the cursor is said in words.", TextWrapping = Avalonia.Media.TextWrapping.Wrap, FontWeight = Avalonia.Media.FontWeight.SemiBold };
        var key = new Grid { RowDefinitions = new RowDefinitions("Auto,*"), RowSpacing = 12 };
        var scroll = new ScrollViewer { Content = table };
        Avalonia.Controls.Grid.SetRow(scroll, 1);
        key.Children.Add(heading);
        key.Children.Add(scroll);
        return key;
    }

    // --- Samples re-made by the cook: one, or all, as one change ---

    private bool _remaking;

    private async Task Remake(List<int> which)
    {
        if (_remaking) return;
        which = which.Where(i => i >= 1 && i <= _song.Samples.Length && _song.Samples[i - 1].Data.Length >= 64).ToList();
        if (which.Count == 0)
        {
            Status.Text = "Nothing to re-make: no sample with sound in it";
            return;
        }
        _remaking = true;
        SampleRemake.IsEnabled = SampleRemakeAll.IsEnabled = false;
        Status.Progress.IsVisible = true;
        Status.Progress.IsIndeterminate = false;
        Status.Progress.Maximum = which.Count;
        Status.Progress.Value = 0;
        Song song = _song;
        try
        {
            // Made a few at a time, then put in together: one change, undone at once.
            var made = new Remaker.Made?[which.Count];
            var why = new string[which.Count];
            int done = 0;
            using var gate = new SemaphoreSlim(Math.Max(1, Environment.ProcessorCount / 2));
            await Task.WhenAll(which.Select(async (n, k) =>
            {
                await gate.WaitAsync();
                try
                {
                    (made[k], why[k]) = await Remaker.Make(song.Samples[n - 1], _temp, 4_000_000);
                }
                finally
                {
                    gate.Release();
                }
                Status.Progress.Value = ++done;
                Status.Text = $"Re-making: {done} of {which.Count}";
            }));
            if (!ReferenceEquals(song, _song))
            {
                Status.Text = "Not re-made: the song changed meanwhile";
                return;
            }
            if (made.All(m => m is null))
            {
                Status.Text = "It couldn't be re-made: " + why.FirstOrDefault(w => w.Length > 0);
                return;
            }
            Remember();
            for (int k = 0; k < which.Count; k++)
                if (made[k] is { } m) Remaker.Apply(_song.Samples[which[k] - 1], m);
            ShowSample();
            ShowSampleNames();
            _sampleWindow?.Refresh();
            if (which.Count == 1)
            {
                Status.Text = made[0] is { } one ? $"Sample {which[0]:X2}: " + Remaker.Says(one) : "It couldn't be re-made: " + why[0];
            }
            else
            {
                int notes = made.Count(m => m?.Kind == "pitched"), smoother = made.Count(m => m is not null && m.Kind != "pitched"), failed = made.Count(m => m is null);
                Status.Text = $"Re-made {notes} as notes from their harmonics, {smoother} only made smoother (drums, noises, voices, chords)" +
                              (failed > 0 ? $"; {failed} couldn't be" : "") + "; Ctrl+Z undoes them all";
            }
            await Again();
        }
        finally
        {
            _remaking = false;
            SampleRemake.IsEnabled = SampleRemakeAll.IsEnabled = true;
            Status.Progress.IsVisible = false;
        }
    }

    // --- Undo: the whole song before each change ---

    private void Remember()
    {
        _undo.Add(_song.Write());
        if (_undo.Count > 200) _undo.RemoveAt(0);
        _redo.Clear();
        Touched();
    }

    private void Step(List<byte[]> from, List<byte[]> to)
    {
        if (from.Count == 0) return;
        to.Add(_song.Write());
        _song = Song.Read(from[^1]);
        Touched();
        from.RemoveAt(from.Count - 1);
        Shown();
    }

    // --- Orders ---

    private void AddOrder(bool fresh)
    {
        if (_song.SongLength >= 256) return;
        int pattern = fresh ? _song.PatternCount : _song.Orders[_order];
        if (pattern >= Song.MostPatterns)
        {
            Status.Text = "256 patterns at most";
            return;
        }
        Remember();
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
        for (int i = _order; i < 255; i++)
            _song.Orders[i] = _song.Orders[i + 1];
        _song.Orders[255] = 0;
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
            case Key.End: row = Pattern.GetLength(0) - 1; break;
            case Key.Left: part--; if (part < 0) { part = PatternView.Parts - 1; channel--; } break;
            case Key.Right: part++; if (part >= PatternView.Parts) { part = 0; channel++; } break;
            case Key.Tab: channel += shift ? -1 : 1; part = 0; break;
            default: row = -100; break;
        }
        if (row != -100)
        {
            Grid.Anchor = shift && e.Key != Key.Tab ? Grid.Anchor ?? (Grid.Row, Grid.Channel) : null;
            Grid.Row = Math.Clamp(row, 0, Pattern.GetLength(0) - 1);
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
                    _ = Preview(new SongCell { Note = Math.Clamp((int)(Octave.Value ?? 4) * 12 + played + 1, 1, 96), Instrument = _sample }, e.Key);
                e.Handled = true;
            }
            return;
        }
        // While it plays, a note is written where it is heard: recorded, as it is played in.
        bool recording = IsPlaying && Grid.PlayRow >= 0 && Grid.PlayRow < Pattern.GetLength(0);
        SongCell cell = Pattern[recording ? Grid.PlayRow : Grid.Row, Grid.Channel];
        if (e.Key is Key.Delete or Key.Back or Key.OemPeriod)
        {
            Remember();
            if (Grid.Box is { } b)
            {
                for (int r = b.Row0; r <= b.Row1; r++)
                    for (int c = b.Ch0; c <= b.Ch1; c++)
                        Pattern[r, c] = new SongCell();
                Grid.Anchor = null;
            }
            else if (Grid.Part == 0) { cell.Note = 0; cell.Instrument = 0; }
            else if (Grid.Part <= 2) cell.Instrument = 0;
            else if (Grid.Part <= 4) cell.Volume = 0;
            else { cell.Effect = 0; cell.Param = 0; }
            Down();
            e.Handled = true;
            return;
        }
        // A note let go: the key left of 1, or =, as trackers have it.
        if (Grid.Part == 0 && e.Key is Key.OemTilde or Key.OemPlus or Key.Oem8)
        {
            Remember();
            cell.Note = SongCell.Off;
            cell.Instrument = 0;
            Down();
            e.Handled = true;
            return;
        }
        if (Grid.Part == 0 && Piano.TryGetValue(e.Key, out int key))
        {
            Remember();
            cell.Note = Math.Clamp((int)(Octave.Value ?? 4) * 12 + key + 1, 1, 96);
            cell.Instrument = _sample;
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
        // The effect: a digit or a letter, 0 to 9 and A to Z. The rest: hex digits; the volume, decimal, 00 to 64.
        int digit = Grid.Part == 5 ? Letter(e.Key) : Grid.Part is 3 or 4 ? (Hex(e.Key) is var d && d <= 9 ? d : -1) : Hex(e.Key);
        if (Grid.Part > 0 && digit >= 0)
        {
            Remember();
            int loud = cell.Volume is >= 0x10 and <= 0x50 ? cell.Volume - 0x10 : 0;
            switch (Grid.Part)
            {
                case 1: cell.Instrument = Math.Min(Song.MostInstruments, digit << 4 | (cell.Instrument & 15)); break;
                case 2: cell.Instrument = Math.Min(Song.MostInstruments, (cell.Instrument & 0xF0) | digit); break;
                case 3: cell.Volume = 0x10 + Math.Min(64, digit * 10 + loud % 10); break;
                case 4: cell.Volume = 0x10 + Math.Min(64, loud / 10 * 10 + digit); break;
                case 5: cell.Effect = digit; break;
                case 6: cell.Param = digit << 4 | (cell.Param & 15); break;
                case 7: cell.Param = (cell.Param & 0xF0) | digit; break;
            }
            // Along the field, digit by digit; down a row after its last, back to its first.
            if (Grid.Part is 1 or 3 or 5 or 6)
            {
                Grid.Part++;
                Grid.InvalidateVisual();
            }
            else
            {
                Grid.Part = Grid.Part switch { 2 => 1, 4 => 3, _ => 5 };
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

    // An effect's: 0 to 9, then A to Z as 10 to 35.
    private static int Letter(Key k) => k switch
    {
        >= Key.D0 and <= Key.D9 => k - Key.D0,
        >= Key.NumPad0 and <= Key.NumPad9 => k - Key.NumPad0,
        >= Key.A and <= Key.Z => 10 + (k - Key.A),
        _ => -1,
    };

    private static int Hex(Key k) => k switch
    {
        >= Key.D0 and <= Key.D9 => k - Key.D0,
        >= Key.NumPad0 and <= Key.NumPad9 => k - Key.NumPad0,
        >= Key.A and <= Key.F => 10 + (k - Key.A),
        _ => -1,
    };

    private void Down()
    {
        Grid.Row = Math.Min(Pattern.GetLength(0) - 1, Grid.Row + (int)(EditStep.Value ?? 1));
        Grid.InvalidateVisual();
    }

    private void CopyBox(bool cut)
    {
        var b = Grid.Box ?? (Grid.Row, Grid.Row, Grid.Channel, Grid.Channel);
        var box = new SongCell[b.Row1 - b.Row0 + 1, b.Ch1 - b.Ch0 + 1];
        if (cut) Remember();
        for (int r = b.Row0; r <= b.Row1; r++)
            for (int c = b.Ch0; c <= b.Ch1; c++)
            {
                box[r - b.Row0, c - b.Ch0] = Pattern[r, c].Copy();
                if (cut) Pattern[r, c] = new SongCell();
            }
        _copied = [box];
        Status.Text = $"{box.GetLength(0)} rows of {box.GetLength(1)} channels copied";
    }

    private void PasteBox()
    {
        if (_copied is null) return;
        Remember();
        SongCell[,] box = _copied[0];
        for (int r = 0; r < box.GetLength(0) && Grid.Row + r < Pattern.GetLength(0); r++)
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
                if (Pattern[r, c].Note is > 0 and < SongCell.Off)
                    Pattern[r, c].Note = Math.Clamp(Pattern[r, c].Note + by, 1, 96);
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
        _changed = false;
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
        _changed = false;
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
        // Sent only when something has changed: a song of large samples is a lot to send.
        if (!_changed) return;
        _changed = false;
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

    private async Task Preview(SongCell cell, Key? key = null)
    {
        if (cell.Instrument < 1 || cell.Instrument > _song.Samples.Length || _song.Samples[cell.Instrument - 1].Data.Length == 0 || cell.Note is 0 or >= SongCell.Off)
            return;
        if (_changed || !IsPlaying)
        {
            _live.Update(_song.Write());   // the samples as they are now
            _changed = false;
        }
        _jamChannel = Grid.Channel;
        _jamKey = key;
        _live.Note(_jamChannel, cell.Instrument, cell.Note);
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

    private static readonly FilePickerFileType XmFiles = new("FastTracker 2 XM") { Patterns = ["*.xm"] };
    private static readonly FilePickerFileType SongFiles = new("A song: XM, MOD, S3M, MIDI or SID") { Patterns = ["*.xm", "*.mod", "*.s3m", "*.mid", "*.midi", "*.sid", "*.XM", "*.MOD", "*.S3M", "*.MID", "*.SID"] };
    private static readonly FilePickerFileType TrackerFiles = new("Tracker music: XM, MOD or S3M") { Patterns = ["*.xm", "*.mod", "*.s3m"] };
    private static readonly FilePickerFileType MidiFiles2 = new("MIDI") { Patterns = ["*.mid", "*.midi"] };
    private static readonly FilePickerFileType SidFiles = new("Commodore 64 SID tune") { Patterns = ["*.sid", "*.SID"] };

    // Whether the song has changes not saved.
    private bool Unsaved => _clean is null || !_song.Write().AsSpan().SequenceEqual(_clean);

    // Whether the song is a new one with nothing done to it yet, and whether it has changed since it was saved or
    // opened: New, Save and Save as only when they would do something.
    private bool _blank = true, _dirty;

    private void Touched()
    {
        _changed = true;
        _dirty = true;
        _blank = false;
        ShowFileButtons();
    }

    private void Settled(bool blank)
    {
        _blank = blank;
        _dirty = false;
        ShowFileButtons();
    }

    private void ShowFileButtons()
    {
        NewSong.IsEnabled = !_blank;
        SaveSong.IsEnabled = !_blank && (_dirty || _clean is null);
        SaveSongAs.IsEnabled = !_blank;
    }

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
        // Whether to save what there is first, before choosing what is to replace it; the song stopped, as it is going.
        if (!await MayReplace("opening another")) return;
        Stop();
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = "A song", FileTypeFilter = [SongFiles, TrackerFiles, MidiFiles2, SidFiles] });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        // A MIDI file or a SID tune is made into an XM, its sounds or tune chosen first; the others are opened as they are.
        string ending = Path.GetExtension(path).ToLowerInvariant();
        if (ending is ".mid" or ".midi")
        {
            await Import(path);
            return;
        }
        if (ending == ".sid")
        {
            await ImportFromSid(path);
            return;
        }
        OpenPath(path);
    }

    public void OpenPath(string path)
    {
        Stop();   // the song playing is the one going
        Unmute();
        try
        {
            Song s = Song.Read(File.ReadAllBytes(path));
            Remember();
            _song = s;
            // An XM is saved where it was; a MOD or S3M, made one, is saved as an XM beside it, asked where.
            bool xm = Path.GetExtension(path).Equals(".xm", StringComparison.OrdinalIgnoreCase);
            _path = xm ? path : null;
            _clean = xm ? _song.Write() : null;
            Settled(blank: false);
            _order = 0;
            Shown();
        }
        // A damaged song the readers didn't foresee is told of too, rather than taking the app and every song open with it.
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or IndexOutOfRangeException or ArgumentException or OverflowException)
        {
            Status.Text = e is IOException or InvalidDataException or UnauthorizedAccessException ? e.Message : $"It can't be read: it looks damaged ({e.Message})";
        }
    }

    private static readonly FilePickerFileType WavFiles = new("WAV, the song heard, once through") { Patterns = ["*.wav"] };
    private static readonly FilePickerFileType OggFiles = new("Ogg Vorbis, the song heard, once through") { Patterns = ["*.ogg"] };
    private static readonly FilePickerFileType MidiFiles = new("MIDI, for a DAW, with its instruments as a SoundFont (.sf2) beside it") { Patterns = ["*.mid"] };

    // As an XM; or, asked where, as it sounds, a WAV or Ogg, from its start, once through; or as MIDI with a SoundFont:
    // the XM still the one being changed.
    private async Task Save(bool asked)
    {
        string? path = _path;
        if (asked || path is null)
        {
            IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
            {
                Title = "Save the song", DefaultExtension = "xm", SuggestedFileName = (_song.Title.Length > 0 ? _song.ShownTitle.Trim() : "song").Replace(' ', '-') + ".xm",
                FileTypeChoices = asked ? [XmFiles, WavFiles, OggFiles, MidiFiles] : [XmFiles],
            });
            path = file?.TryGetLocalPath();
        }
        if (path is null) return;
        string ending = Path.GetExtension(path).ToLowerInvariant();
        if (ending is ".wav" or ".ogg" or ".mid" or ".midi")
        {
            string song = Temp(".xm");
            await File.WriteAllBytesAsync(song, _song.Write());
            Status.Text = $"Making {Path.GetFileName(path)}…";
            (int code, string output, string error) = await FontTool.Run(["music", ending is ".wav" or ".ogg" ? "render" : "export", song, path]);
            Status.Text = code == 0 ? $"Saved {Path.GetFileName(path)}, {output.Trim()[(output.Trim().LastIndexOf(": ", StringComparison.Ordinal) + 2)..]}" : error.Trim();
            return;
        }
        await File.WriteAllBytesAsync(path, _song.Write());
        _path = path;
        _clean = _song.Write();
        Settled(blank: false);
        Status.Text = $"Saved {Path.GetFileName(path)}";
    }

    private async Task Import(string midi)
    {
        Stop();
        // Which sample each channel and drum is to be: the song's own, if it has them, or sounds made here.
        string mine = Temp(".xm");
        await File.WriteAllBytesAsync(mine, _song.Write());
        var choose = new MidiImportWindow(midi, _song, mine);
        await choose.ShowDialog(this);
        if (choose.Arguments is not { } chosen) return;
        await Imported(midi, chosen);
    }

    private async Task ImportFromSid(string sid)
    {
        Stop();
        var choose = new SidImportWindow(sid);
        await choose.ShowDialog(this);
        if (choose.Arguments is not { } chosen) return;
        await Imported(sid, chosen);
    }

    // A MIDI or SID file made into an XM, with what was chosen, and opened.
    private async Task Imported(string from, List<string> chosen)
    {
        string to = Temp(".xm");
        Status.Text = "Making it into an XM…";
        (int code, string output, string error) = await FontTool.Run(["music", "import", from, to, .. chosen]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            return;
        }
        OpenPath(to);
        _path = null;   // saved where the user says, not the made one
        _clean = null;  // and not saved yet
        Settled(blank: false);
        _lines.Clear();
        int fontAt = chosen.IndexOf("--soundfont");
        if (fontAt >= 0 && fontAt + 1 < chosen.Count)
        {
            string font = chosen[fontAt + 1];
            SoundWindow.KnowFont(font);
            foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(output, "^instrument (\\d+) soundfont (\\d+:\\d+)( key \\d+)?\\s*$", System.Text.RegularExpressions.RegexOptions.Multiline))
            {
                _lines[int.Parse(m.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture)] = $"soundfont \"{font}\" {m.Groups[2].Value}{m.Groups[3].Value}";
            }
        }
        Status.Text = output.Trim()[(output.Trim().LastIndexOf(": ", StringComparison.Ordinal) + 2)..];
    }

    // --- Samples ---

    private const int MostSample = 4_000_000;   // samples: longer than any instrument wants
    private const int SampleRate = 8363;       // heard at its own pitch at C-4

    private void UseSamples(float[] mono, int rate, string name, bool loop, bool quietly = false)
    {
        // Brought to the rate an XM's C-4 plays at, 16 bits.
        int n = Math.Min(MostSample, (int)((long)mono.Length * SampleRate / rate));
        var data = new short[n];
        for (int i = 0; i < n; i++)
        {
            double at = (double)i * rate / SampleRate;
            int k = (int)at;
            float a = mono[Math.Min(k, mono.Length - 1)], b = mono[Math.Min(k + 1, mono.Length - 1)];
            data[i] = (short)Math.Clamp(Math.Round((a + (b - a) * (float)(at - k)) * 32767), -32768, 32767);
        }
        if (!quietly) Remember();   // a live change is one change, not one for each slider's step
        SongSample m = Current;
        m.Data = data;
        m.Title = name.Length > 22 ? name[..22] : name;
        m.Volume = 64;
        m.LoopStart = 0;
        m.LoopLength = loop ? n : 0;
        Touched();
        ShowSample();
        ShowSampleNames();
        Status.Text = $"Instrument {_sample:X2}: {n} samples" + ((long)mono.Length * SampleRate / rate > MostSample ? ", cut to four million" : "");
    }

    private async Task LoadWav()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A recording", FileTypeFilter = [new FilePickerFileType("WAV") { Patterns = ["*.wav"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        // Called from a click with nothing to catch what goes wrong: a damaged file is told of, not the end of the app.
        try
        {
            if (Wav.ReadAny(path, out int rate) is not { } mono)
            {
                Status.Text = "That WAV can't be read: 8, 16, 24 or 32-bit PCM, or float";
                return;
            }
            UseSamples(mono, rate, Path.GetFileNameWithoutExtension(path), false);
        }
        catch (Exception e)
        {
            Status.Text = $"That WAV can't be read: {e.Message}";
        }
    }

    private async Task FromLine(bool quietly = false)
    {
        string line = (SoundLine.Text ?? "").Trim();
        if (line.Length == 0) return;
        if (System.Text.RegularExpressions.Regex.Match(line, "^soundfont\\s+\"([^\"]+)\"\\s+(\\d+:\\d+)(?:\\s+key\\s+(\\d+))?") is { Success: true } font)
        {
            List<string> keyed = font.Groups[3].Success ? ["--key", font.Groups[3].Value] : [];
            // A SoundFont's preset: the cook makes it an instrument of its own, all its samples across the keys, tuned, with
            // its envelope, at the song's tempo; that fills this slot as it is.
            string made = Temp(".xm");
            (int done, _, string why) = await FontTool.Run(["music", "soundfont", font.Groups[1].Value, font.Groups[2].Value, made, "--tempo", _song.Tempo.ToString(System.Globalization.CultureInfo.InvariantCulture), .. keyed]);
            if (done != 0 || !File.Exists(made))
            {
                Status.Text = why.Trim();
                return;
            }
            SongSample from = Song.Read(await File.ReadAllBytesAsync(made)).Samples[0];
            if (!quietly) Remember();
            SongSample m = Current;
            m.Name = from.Name;
            m.SampleName = from.SampleName;
            m.Data = from.Data;
            m.LoopStart = from.LoopStart;
            m.LoopLength = from.LoopLength;
            m.PingPong = from.PingPong;
            m.Volume = from.Volume;
            m.FineTune = from.FineTune;
            m.Relative = from.Relative;
            m.Pan = from.Pan;
            m.Header = from.Header;
            m.More = from.More;
            Touched();
            _lines[_sample] = line;
            ShowSample();
            ShowSampleNames();
            Status.Text = $"Instrument {_sample:X2}: {from.Shown}, {1 + from.More.Count} samples across the keys";
            return;
        }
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
