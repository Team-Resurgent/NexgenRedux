using Avalonia.VisualTree;
using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Input.Platform;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// Sounds made from a line that says how they go. cook sound makes each one, as the game's script would, so what is
// heard here is what the game makes.
public partial class SoundWindow : Window
{
    // One of the parts of a sound, as a slider.
    private sealed class Knob
    {
        public required string Name;
        public required Func<SoundLine, float> Get;
        public required Action<SoundLine, float> Set;
        public float Min, Max;
        public bool Log;                    // hertz and seconds: more room for the small ones
        public Func<SoundLine, bool> Shown = _ => true;
        public Func<float, string> Say = v => v.ToString("0.00");
        public Slider Slider = null!;
        public TextBlock Value = null!, Label = null!;

        // The slider runs 0 to 1000.
        public double ToSlider(float v) => Log ? (v <= 0 ? 0 : 1000 * Math.Log(v / Min) / Math.Log(Max / Min)) : 1000 * (v - Min) / (Max - Min);
        public float FromSlider(double s) => Log ? (s <= 0.5 ? 0 : (float)(Min * Math.Pow(Max / Min, s / 1000))) : (float)(Min + (Max - Min) * s / 1000);
    }

    private readonly List<Knob> _knobs;
    private readonly List<(string Name, string Line, string About)> _presets = [], _effects = [], _instruments = [];
    private SoundLine _sound = SoundLine.Parse("square 660>990 0.09s vol 0.25").Sound!;
    private string _name = "sound";
    private bool _setting;
    private string _lineShown = "", _notesShown = "";   // TextChanged comes later than the change: what was set here isn't the user's
    private CancellationTokenSource? _making;
    private string? _wav;   // the last one made

    // SoundFonts loaded, for every window while Nexgen Cook is open: each listed as "SoundFont: name" to start from, its
    // presets as lines: soundfont "FILE" BANK:PROGRAM.
    private sealed class FontEntry
    {
        public required string Path;
        public required string Name;
        public List<(string Name, string Line, string About)> Presets = [];
    }
    private static readonly List<FontEntry> s_fonts = [];
    private static readonly List<string> s_known = [];   // told of by other windows, read as this one opens

    // A SoundFont used elsewhere (a MIDI file made into a song with it), to be listed here too.
    public static void KnowFont(string path)
    {
        if (!s_known.Contains(path, StringComparer.OrdinalIgnoreCase)) s_known.Add(path);
    }
    private string? _fontLine;   // a SoundFont's preset chosen: the sound is it, not the line's

    private const int Effects = 0, Instruments = 1, FirstFont = 2;

    // The kinds to start from: the two of every game, and each SoundFont loaded.
    private void ShowKinds(int chosen)
    {
        _setting = true;
        var items = new List<string> { "Sound effects", "Instruments" };
        items.AddRange(s_fonts.Select(f => "SoundFont: " + f.Name));
        StartKind.ItemsSource = items;
        StartKind.SelectedIndex = Math.Clamp(chosen, 0, items.Count - 1);
        _setting = false;
    }

    private List<(string Name, string Line, string About)> PresetsOf(int kind) =>
        kind == Effects ? _effects : kind == Instruments ? _instruments : kind - FirstFont < s_fonts.Count ? s_fonts[kind - FirstFont].Presets : [];

    // A SoundFont read, its presets listed; the one already loaded, if it is.
    private async Task<int> LoadFont(string path)
    {
        int at = s_fonts.FindIndex(f => string.Equals(f.Path, path, StringComparison.OrdinalIgnoreCase));
        if (at >= 0) return FirstFont + at;
        Status.Text = "Reading " + System.IO.Path.GetFileName(path) + "…";
        (int code, string output, string error) = await FontTool.Run(["music", "soundfont", path]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            return -1;
        }
        var font = new FontEntry { Path = path, Name = System.IO.Path.GetFileNameWithoutExtension(path) };
        foreach (string row in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            using System.Text.Json.JsonDocument d = System.Text.Json.JsonDocument.Parse(row);
            var r = d.RootElement;
            int bank = r.GetProperty("bank").GetInt32(), program = r.GetProperty("program").GetInt32();
            bool kit = r.GetProperty("kit").GetBoolean();
            string name = r.GetProperty("name").GetString() ?? "";
            font.Presets.Add(((kit ? "Kit: " : "") + name, $"soundfont \"{path}\" {bank}:{program}",
                (kit ? "Drums, a sound for each key" : "A recorded instrument") + $", bank {bank} program {program}"));
        }
        s_fonts.Add(font);
        Status.Text = $"{font.Name}: {font.Presets.Count} presets";
        return FirstFont + s_fonts.Count - 1;
    }

    private async Task PickFont()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A SoundFont", FileTypeFilter = [new FilePickerFileType("SoundFont") { Patterns = ["*.sf2", "*.SF2"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        int kind = await LoadFont(path);
        ShowKinds(kind >= 0 ? kind : StartKind.SelectedIndex);
        _presets.Clear();
        _presets.AddRange(PresetsOf(StartKind.SelectedIndex));
        ShowPresets();
    }

    // A SoundFont's preset chosen: heard at middle C, the keys playing it as a piano.
    private void UseFont(string name, string line, bool play)
    {
        _fontLine = line;
        _name = name;
        _setting = true;
        Line.Text = _lineShown = line;
        _setting = false;
        Hint.Text = "A SoundFont's recorded instrument: its own samples across the keys, as it is. The sliders are for sounds made here.";
        Hint.IsVisible = true;
        Knobs.IsEnabled = false;
        _ = Make(play && PlayOnChange.IsChecked == true, tell: !_opening);
    }
    private readonly TempFiles _temp = new("sounds");
    private readonly Random _chance = new();

    private bool _seeded;   // opened on a line of another window's, which the presets don't replace

    // Opened to change a sound another window has, as a line: Use in the song hands it back.
    private Action<string>? _live;   // told of each sound as it is made, for another window to hear it at once
    private bool _opening;           // the sound shown as it opens: made, but not told, as nothing has been changed

    public SoundWindow(string line, Action<string> use, Action<string>? live = null) : this()
    {
        _live = live;
        if (live is not null)
        {
            PlayOnChange.IsChecked = false;   // what is heard is the other window's: the song, with this sound in it
        }
        Title = "Nexgen Cook: a sound for the song";
        ShowKinds(Instruments);   // for a song: its instruments to start from
        if (line.StartsWith("soundfont ", StringComparison.Ordinal))
        {
            _seeded = true;
            _opening = true;
            UseFont("sound", line, false);
            _opening = false;
        }
        else if (SoundLine.Parse(line).Sound is { } s)
        {
            _sound = s;
            _seeded = true;
            _opening = true;
            Changed(false);
            _opening = false;
        }
        UseIt.IsVisible = true;
        UseIt.Click += (_, _) =>
        {
            use(_fontLine ?? _sound.ToString());
            Close();
        };
    }

    public SoundWindow()
    {
        AddHandler(KeyDownEvent, OnKey, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        InitializeComponent();
        static string Hz(float v) => v <= 0 ? "white" : (v < 1000 ? $"{v:0} Hz" : $"{v / 1000:0.00} kHz") + ", " + SoundLine.NearestNote(v);
        static string Sec(float v) => v < 1 ? $"{v * 1000:0} ms" : $"{v:0.00} s";
        _knobs =
        [
            new Knob { Name = "Pitch", Min = 20, Max = 8000, Log = true, Say = Hz, Get = s => s.Notes[0], Set = (s, v) => s.Notes[0] = v, Shown = s => s.Notes.Count <= 2 || s.Slide },
            new Knob { Name = "To", Min = 20, Max = 8000, Log = true, Say = Hz, Get = s => s.Slide ? s.Notes[1] : 0, Set = (s, v) => { if (s.Slide) s.Notes[1] = v; }, Shown = s => s.Slide },
            new Knob { Name = "Length", Min = 0.01f, Max = 3, Log = true, Say = Sec, Get = s => s.Seconds, Set = (s, v) => s.Seconds = Math.Max(v, 0.01f) },
            new Knob { Name = "Loudness", Min = 0, Max = 1, Get = s => s.Volume, Set = (s, v) => s.Volume = v },
            new Knob { Name = "Grit", Min = 0, Max = 1, Get = s => s.Grit, Set = (s, v) => s.Grit = v },
            new Knob { Name = "Softness", Min = 0, Max = 0.99f, Get = s => s.Soft, Set = (s, v) => s.Soft = v },
            new Knob { Name = "Coming in", Min = 0.001f, Max = 1, Log = true, Say = Sec, Get = s => s.Attack, Set = (s, v) => s.Attack = Math.Max(v, 0.001f) },
            new Knob { Name = "Dying away", Min = 0, Max = 6, Say = v => v < 0.05f ? "not at all" : v.ToString("0.0"), Get = s => s.Fade, Set = (s, v) => s.Fade = v },
            new Knob { Name = "Wobble", Min = 0, Max = 0.5f, Get = s => s.Depth, Set = (s, v) => { s.Depth = v; if (v > 0 && s.Rate <= 0) s.Rate = 8; } },
            new Knob { Name = "Wobble speed", Min = 0, Max = 40, Say = v => $"{v:0.0} Hz", Get = s => s.Rate, Set = (s, v) => s.Rate = v, Shown = s => s.Depth > 0 },
            new Knob { Name = "Width", Min = 0.05f, Max = 0.95f, Get = s => s.Duty, Set = (s, v) => s.Duty = v, Shown = s => s.Wave == 0 },
            new Knob { Name = "Width swing", Min = 0, Max = 0.45f, Say = v => v < 0.005f ? "none" : v.ToString("0.00"), Get = s => s.Pwm, Set = (s, v) => { s.Pwm = v < 0.005f ? 0 : v; if (s.Pwm > 0 && s.PwmRate <= 0) s.PwmRate = 3; }, Shown = s => s.Wave == 0 },
            new Knob { Name = "Swing speed", Min = 0.1f, Max = 20, Log = true, Say = v => $"{v:0.0} Hz", Get = s => s.PwmRate, Set = (s, v) => s.PwmRate = v, Shown = s => s.Wave == 0 && s.Pwm > 0 },
            new Knob { Name = "Tremolo", Min = 0, Max = 1, Say = v => v < 0.005f ? "none" : v.ToString("0.00"), Get = s => s.Tremolo, Set = (s, v) => { s.Tremolo = v < 0.005f ? 0 : v; if (s.Tremolo > 0 && s.TremoloRate <= 0) s.TremoloRate = 8; } },
            new Knob { Name = "Tremolo speed", Min = 0.1f, Max = 40, Log = true, Say = v => $"{v:0.0} Hz", Get = s => s.TremoloRate, Set = (s, v) => s.TremoloRate = v, Shown = s => s.Tremolo > 0 },
            new Knob { Name = "FM", Min = 0, Max = 3, Say = v => v < 0.005f ? "none" : v.ToString("0.00"), Get = s => s.FmDepth, Set = (s, v) => { s.FmDepth = v < 0.005f ? 0 : v; if (s.FmDepth > 0 && s.FmRatio <= 0) s.FmRatio = 2; }, Shown = s => s.Wave != 4 },
            new Knob { Name = "FM ratio", Min = 0.25f, Max = 8, Log = true, Say = v => $"× {v:0.00}", Get = s => s.FmRatio, Set = (s, v) => s.FmRatio = Math.Max(v, 0.25f), Shown = s => s.Wave != 4 && s.FmDepth > 0 },
            new Knob { Name = "Ring", Min = 0, Max = 8, Say = v => v < 0.01f ? "none" : $"× {v:0.00}", Get = s => s.Ring, Set = (s, v) => s.Ring = v < 0.01f ? 0 : v },
            new Knob { Name = "Chord speed", Min = 2, Max = 100, Log = true, Say = v => $"{v:0} a second", Get = s => s.ArpRate, Set = (s, v) => s.ArpRate = Math.Max(v, 2), Shown = s => s.Arp.Count > 0 },
            new Knob { Name = "Cutoff", Min = 20, Max = 8000, Log = true, Say = Hz, Get = s => s.Cutoff, Set = (s, v) => { bool steady = Math.Abs(s.Cutoff - s.CutoffTo) < 0.5f; s.Cutoff = Math.Max(v, 20); if (steady) s.CutoffTo = s.Cutoff; }, Shown = s => s.Filter > 0 },
            new Knob { Name = "Cutoff to", Min = 20, Max = 8000, Log = true, Say = Hz, Get = s => s.CutoffTo, Set = (s, v) => s.CutoffTo = Math.Max(v, 20), Shown = s => s.Filter > 0 },
            new Knob { Name = "Resonance", Min = 0, Max = 0.98f, Get = s => s.Resonance, Set = (s, v) => s.Resonance = v, Shown = s => s.Filter > 0 },
        ];
        for (int i = 0; i < _knobs.Count; i++)
        {
            Knob k = _knobs[i];
            Knobs.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
            k.Label = new TextBlock { Text = k.Name, Classes = { "label" } };
            k.Slider = new Slider { Minimum = 0, Maximum = 1000, Margin = new Avalonia.Thickness(0, -4) };
            k.Value = new TextBlock { Classes = { "label" }, HorizontalAlignment = Avalonia.Layout.HorizontalAlignment.Right };
            Grid.SetRow(k.Label, i);
            Grid.SetRow(k.Slider, i);
            Grid.SetRow(k.Value, i);
            Grid.SetColumn(k.Slider, 1);
            Grid.SetColumn(k.Value, 2);
            Knobs.Children.Add(k.Label);
            Knobs.Children.Add(k.Slider);
            Knobs.Children.Add(k.Value);
            k.Slider.ValueChanged += (_, e) =>
            {
                if (_setting)
                {
                    return;
                }
                k.Set(_sound, k.FromSlider(e.NewValue));
                Changed(true);
            };
        }
        WaveKind.ItemsSource = new[] { "Square", "Sine", "Triangle", "Saw", "Noise" };
        WaveKind.SelectionChanged += (_, _) =>
        {
            if (!_setting && WaveKind.SelectedIndex >= 0)
            {
                _sound.Wave = WaveKind.SelectedIndex;
                Changed(true);
            }
        };
        PitchKind.SelectionChanged += (_, _) => { if (!_setting) PitchChosen(); };
        FilterKind.SelectionChanged += (_, _) =>
        {
            if (_setting || FilterKind.SelectedIndex < 0) return;
            if (_sound.Filter == 0 && FilterKind.SelectedIndex > 0)
            {
                // A start that is heard: a sweep down, singing a little.
                (_sound.Cutoff, _sound.CutoffTo, _sound.Resonance) = FilterKind.SelectedIndex == 3 ? (200f, 2000f, 0.5f) : (2500f, 300f, 0.6f);
            }
            _sound.Filter = FilterKind.SelectedIndex;
            Changed(true);
        };
        ArpText.TextChanged += (_, _) =>
        {
            if (_setting) return;
            string text = (ArpText.Text ?? "").Trim();
            List<float> steps = [];
            foreach (string part in text.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                if (!float.TryParse(part, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out float v)) return;
                steps.Add(v);
            }
            _sound.Arp = steps;
            if (steps.Count > 0 && _sound.ArpRate <= 0) _sound.ArpRate = 50;
            Changed(true, lineToo: true, notesToo: false);
        };
        NotesText.TextChanged += (_, _) =>
        {
            if (_setting || NotesText.Text == _notesShown || PitchKind.SelectedIndex != 2)
            {
                return;
            }
            List<float> notes = [];
            foreach (string part in (NotesText.Text ?? "").Split(',', ' ', StringSplitOptions.RemoveEmptyEntries))
            {
                if (SoundLine.PitchOf(part, out float hz) && hz >= 0)
                {
                    notes.Add(hz);
                }
            }
            if (notes.Count > 0)
            {
                _sound.Notes = notes;
                _sound.Slide = false;
                Changed(true, notesToo: false);
            }
        };
        Line.TextChanged += (_, _) =>
        {
            if (_setting || Line.Text == _lineShown)
            {
                return;
            }
            (SoundLine? s, string error) = SoundLine.Parse(Line.Text ?? "");
            if (s is null)
            {
                Status.Text = error;
                return;
            }
            _sound = s;
            Changed(false, lineToo: false);
        };
        Presets.SelectionChanged += (_, _) =>
        {
            if (_setting) return;   // the list narrowed, not a sound chosen
            // By its name, as the list may be only some of them.
            int at = (Presets.SelectedItem as ListBoxItem)?.Tag is string chosen ? _presets.FindIndex(p => p.Name == chosen) : -1;
            if (at >= 0 && _presets[at].Line.StartsWith("soundfont ", StringComparison.Ordinal))
            {
                UseFont(_presets[at].Name, _presets[at].Line, true);
            }
            else if (at >= 0 && SoundLine.Parse(_presets[at].Line).Sound is { } s)
            {
                _sound = s;
                _name = _presets[at].Name;
                Changed(true);
            }
        };
        PlayIt.Click += (_, _) => Play();
        // The one chosen clicked again: heard again. (Another clicked is chosen, and heard as it is.)
        Presets.AddHandler(PointerPressedEvent, (_, _) => _chosenBefore = Presets.SelectedItem, Avalonia.Interactivity.RoutingStrategies.Tunnel, handledEventsToo: true);
        Presets.AddHandler(PointerReleasedEvent, (_, e) =>
        {
            var item = (e.Source as Avalonia.Visual)?.FindAncestorOfType<ListBoxItem>(includeSelf: true);
            if (item is not null && ReferenceEquals(item, _chosenBefore) && item.IsSelected) Play();
            _chosenBefore = null;
        }, Avalonia.Interactivity.RoutingStrategies.Bubble, handledEventsToo: true);
        Shake.Click += (_, _) => { _sound = Shaken(_sound); Changed(true); };
        Surprise.Click += (_, _) => { _sound = Chance(); _name = "sound"; Presets.SelectedIndex = -1; Changed(true); };
        CopyScript.Click += async (_, _) => await Copy();
        SaveWav.Click += async (_, _) => await Save();
        Opened += async (_, _) => await LoadPresets();
        PresetFilter.TextChanged += (_, _) => ShowPresets();
        StartKind.SelectionChanged += (_, _) =>
        {
            if (_setting) return;
            _presets.Clear();
            _presets.AddRange(PresetsOf(StartKind.SelectedIndex));
            ShowPresets();
        };
        ShowKinds(Effects);
        FontButton.Click += async (_, _) => await PickFont();
        PresetFilter.KeyDown += (_, e) =>
        {
            if (e.Key == Avalonia.Input.Key.Escape) PresetFilter.Text = "";
            // Enter or Down: into the list, at the first found.
            if (e.Key is Avalonia.Input.Key.Enter or Avalonia.Input.Key.Down && Presets.ItemCount > 0)
            {
                Presets.SelectedIndex = Math.Max(0, Presets.SelectedIndex);
                Presets.Focus();
                e.Handled = true;
            }
        };
        Closed += (_, _) => _temp.Dispose();
        Changed(false);
    }

    private async Task LoadPresets()
    {
        (int code, string output, string error) = await FontTool.Run(["sound", "--list"]);
        if (code != 0)
        {
            Status.Text = error.Length > 0 ? error : "The cook tool isn't beside this program.";
            return;
        }
        foreach (string row in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            int gap = row.IndexOf(' ');
            if (gap > 0)
            {
                _effects.Add((row[..gap], row[gap..].Trim(), ""));
            }
        }
        // The instruments MIDI is played by, each with General MIDI's instruments it is for.
        (code, output, _) = await FontTool.Run(["music", "instruments"]);
        if (code == 0)
        {
            foreach (string row in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                using System.Text.Json.JsonDocument d = System.Text.Json.JsonDocument.Parse(row);
                var r = d.RootElement;
                string[] programs = [.. r.GetProperty("programs").EnumerateArray().Select(p => p.GetString() ?? "")];
                bool held = r.GetProperty("held").GetBoolean(), drum = r.GetProperty("drum").GetBoolean();
                string about = (drum ? "A drum" : held ? "Held: in a song, a loop that moves as it is held; this line is near it" : "Struck, dying away")
                               + (programs.Length > 0 ? ". For " + string.Join(", ", programs) : "");
                _instruments.Add((r.GetProperty("name").GetString() ?? "", r.GetProperty("line").GetString() ?? "", about));
            }
        }
        // SoundFonts other windows used, listed too.
        foreach (string known in s_known.ToList())
        {
            await LoadFont(known);
        }
        ShowKinds(StartKind.SelectedIndex);
        // Opened on a SoundFont's line: that SoundFont, and its preset chosen.
        if (_fontLine is { } seededFont && System.Text.RegularExpressions.Regex.Match(seededFont, "^soundfont\\s+\"([^\"]+)\"") is { Success: true } m)
        {
            int kind = await LoadFont(m.Groups[1].Value);
            ShowKinds(kind >= 0 ? kind : Instruments);
            _name = PresetsOf(StartKind.SelectedIndex).FirstOrDefault(p => p.Line == seededFont || seededFont.StartsWith(p.Line + " ", StringComparison.Ordinal)).Name ?? _name;
        }
        _presets.Clear();
        _presets.AddRange(PresetsOf(StartKind.SelectedIndex));
        ShowPresets();
        if (!_seeded)
        {
            _name = _presets.Any(p => p.Name == "select") ? "select" : _presets.FirstOrDefault().Name;
            ShowPresets();
            int at = _presets.FindIndex(p => p.Name == _name);
            if (at >= 0 && SoundLine.Parse(_presets[at].Line).Sound is { } s)
            {
                _sound = s;
                Changed(false);
            }
        }
    }

    // The sounds to start from whose names have what is typed in them; the one chosen kept if it is among them.
    private void ShowPresets()
    {
        string find = (PresetFilter.Text ?? "").Trim();
        _setting = true;
        var shown = _presets.Where(p => find.Length == 0 || p.Name.Contains(find, StringComparison.OrdinalIgnoreCase) || p.About.Contains(find, StringComparison.OrdinalIgnoreCase))
            .Select(p =>
            {
                // Shown begun with a capital, as a SoundFont's presets are; known by its own name.
                var item = new ListBoxItem { Content = p.Name.Length > 0 ? char.ToUpperInvariant(p.Name[0]) + p.Name[1..] : p.Name, Tag = p.Name };
                if (p.About.Length > 0) ToolTip.SetTip(item, p.About);
                return item;
            }).ToList();
        Presets.ItemsSource = shown;
        Presets.SelectedItem = shown.FirstOrDefault(i => (string?)i.Tag == _name);   // the one the sound began from, when it is shown
        _setting = false;
    }

    private void PitchChosen()
    {
        switch (PitchKind.SelectedIndex)
        {
            case 0:
                _sound.Notes = [_sound.Notes[0]];
                _sound.Slide = false;
                break;
            case 1:
                _sound.Notes = [_sound.Notes[0], _sound.Notes.Count > 1 ? _sound.Notes[^1] : _sound.Notes[0] * 2];
                _sound.Slide = true;
                break;
            default:
                if (_sound.Slide || _sound.Notes.Count < 2)
                {
                    // A major chord, in turn, from the note nearest the pitch: on notes, so they are named.
                    float a = SoundLine.Snapped(_sound.Notes[0]);
                    _sound.Notes = [a, SoundLine.Snapped(a * MathF.Pow(2, 4 / 12f)), SoundLine.Snapped(a * MathF.Pow(2, 7 / 12f))];
                }
                _sound.Slide = false;
                break;
        }
        Changed(true);
    }

    // The window shows the sound as it is now, and makes it.
    private void Changed(bool play, bool lineToo = true, bool notesToo = true)
    {
        _fontLine = null;
        Knobs.IsEnabled = true;
        _setting = true;
        WaveKind.SelectedIndex = _sound.Wave;
        FilterKind.SelectedIndex = _sound.Filter;
        string chord = string.Join(",", _sound.Arp.Select(v => v.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture)));
        if (!ArpText.IsFocused && ArpText.Text != chord) ArpText.Text = chord;
        PitchKind.SelectedIndex = _sound.Slide ? 1 : _sound.Notes.Count > 1 ? 2 : 0;
        NotesText.IsVisible = PitchKind.SelectedIndex == 2;
        if (notesToo)
        {
            NotesText.Text = _notesShown = string.Join(",", _sound.Notes.Select(SoundLine.P));
        }
        foreach (Knob k in _knobs)
        {
            bool shown = k.Shown(_sound) && !(k.Name == "Pitch" && PitchKind.SelectedIndex == 2);
            k.Label.IsVisible = k.Slider.IsVisible = k.Value.IsVisible = shown;
            float v = k.Get(_sound);
            k.Slider.Value = Math.Clamp(k.ToSlider(v), 0, 1000);
            k.Value.Text = k.Say(v);
        }
        _knobs[0].Label.Text = _sound.Slide ? "From" : "Pitch";
        Hint.Text = _sound.Wave == 4 ? "Noise at a pitch changes that often; slide the pitch all the way down for white noise." : "";
        Hint.IsVisible = Hint.Text.Length > 0;
        if (lineToo)
        {
            Line.Text = _lineShown = _sound.ToString();
        }
        _setting = false;
        _ = Make(play && PlayOnChange.IsChecked == true, tell: !_opening);
    }

    // cook sound makes it, a little after the last change, so that a slider dragged doesn't make every step of it.
    // The keys as a piano: Z is the sound as it is, the keys along from it a semitone each, Q to I an octave up. Not
    // while the line is being typed.
    private void OnKey(object? sender, KeyEventArgs e)
    {
        if (e.Source is TextBox || e.KeyModifiers != KeyModifiers.None || !MusicWindow.Piano.TryGetValue(e.Key, out int semitones))
            return;
        e.Handled = true;
        _ = PlayAt(semitones);
    }

    private async Task PlayAt(int semitones)
    {
        string line;
        if (_fontLine is not null)
        {
            line = $"{_fontLine} key {60 + semitones}";   // the SoundFont's own sample for that key
        }
        else
        {
            SoundLine s = _sound.Copy();
            double ratio = Math.Pow(2, semitones / 12.0);
            s.Notes = s.Notes.Select(n => (float)(n * ratio)).ToList();
            line = s.ToString();
        }
        string path = _temp.Next(".wav", "key");
        if ((await FontTool.Run(["sound", line, path])).Code == 0)
            Player.Play(path);
    }

    private async Task Make(bool play, bool tell = true)
    {
        _making?.Cancel();
        CancellationTokenSource making = _making = new CancellationTokenSource();
        try
        {
            await Task.Delay(80, making.Token);
        }
        catch (TaskCanceledException)
        {
            return;
        }
        string line = _fontLine ?? _sound.ToString();
        string path = _temp.Next(".wav");
        (int code, _, string error) = await FontTool.Run(["sound", line, path]);
        if (making.IsCancellationRequested)
        {
            return;
        }
        if (code != 0)
        {
            Status.Text = error.Length > 0 ? error.Split('\n')[0] : $"cook sound ended with {code}";
            return;
        }
        _wav = path;
        Wave.Samples = Wav.Read(path);
        if (tell) _live?.Invoke(line);
        Status.Text = _fontLine is not null ? $"{_name}, at middle C: the keys play it" : $"{_sound.Seconds:0.00} seconds";
        if (play)
        {
            Player.Play(path);
        }
    }

    private object? _chosenBefore;   // what was chosen as the button went down

    private void Play()
    {
        if (_wav is not null)
        {
            Player.Play(_wav);
        }
    }

    private float Near(float v, float by, float min, float max) => Math.Clamp(v * (1 + by * (float)(_chance.NextDouble() * 2 - 1)), min, max);

    private SoundLine Shaken(SoundLine was)
    {
        SoundLine s = was.Copy();
        s.Notes = s.Notes.Select(n => Near(n, 0.15f, 0, 8000)).ToList();
        s.Seconds = Near(s.Seconds, 0.2f, 0.01f, 3);
        s.Volume = Near(s.Volume, 0.1f, 0.05f, 1);
        s.Grit = s.Grit > 0 ? Near(s.Grit, 0.3f, 0, 1) : 0;
        s.Soft = s.Soft > 0 ? Near(s.Soft, 0.2f, 0, 0.99f) : 0;
        s.Fade = Near(s.Fade, 0.25f, 0, 6);
        s.Depth = s.Depth > 0 ? Near(s.Depth, 0.3f, 0, 0.5f) : 0;
        s.Rate = s.Rate > 0 ? Near(s.Rate, 0.3f, 0, 40) : 0;
        s.Seed = (uint)_chance.Next(1, 1 << 30);
        return s;
    }

    private SoundLine Chance()
    {
        float R(float a, float b) => a + (b - a) * (float)_chance.NextDouble();
        float Hz() => (float)(60 * Math.Pow(30, _chance.NextDouble()));
        SoundLine s = new() { Wave = _chance.Next(5) };
        switch (_chance.Next(3))
        {
            case 0: s.Notes = [Hz()]; break;
            case 1: s.Notes = [Hz(), Hz()]; s.Slide = true; break;
            default:
                float a = Hz();
                s.Notes = Enumerable.Range(0, _chance.Next(2, 5)).Select(_ => a * (float)Math.Pow(2, _chance.Next(0, 13) / 12.0)).ToList();
                break;
        }
        if (s.Wave == 4 && _chance.Next(2) == 0)
        {
            s.Notes = [0];
            s.Slide = false;
        }
        s.Seconds = R(0.05f, 0.6f);
        s.Volume = R(0.25f, 0.45f);
        s.Grit = _chance.Next(4) == 0 ? R(0, 0.6f) : 0;
        s.Soft = _chance.Next(3) == 0 ? R(0, 0.9f) : 0;
        s.Fade = R(0.3f, 3);
        if (_chance.Next(4) == 0)
        {
            s.Depth = R(0.01f, 0.2f);
            s.Rate = R(3, 25);
        }
        s.Duty = _chance.Next(2) == 0 ? 0.5f : R(0.1f, 0.5f);
        s.Seed = (uint)_chance.Next(1, 1 << 30);
        return s;
    }

    private async Task Copy()
    {
        if (Clipboard is not { } clipboard)
        {
            return;
        }
        if (_fontLine is not null)
        {
            Status.Text = "A SoundFont's instrument isn't made by script: Save as WAV, or use it in a song";
            return;
        }
        await clipboard.SetTextAsync($"Sfx::sound(\"{_sound}\")");
        Status.Text = "Copied: paste it into a script that has #include \"shared:sfx.as\"";
    }

    private async Task Save()
    {
        IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "The sound to save",
            DefaultExtension = "wav",
            SuggestedFileName = _name + ".wav",
            FileTypeChoices = [new FilePickerFileType("WAV sound") { Patterns = ["*.wav"] }],
        });
        if (file?.TryGetLocalPath() is not { } path)
        {
            return;
        }
        (int code, _, string error) = await FontTool.Run(["sound", _fontLine ?? _sound.ToString(), path]);
        Status.Text = code == 0 ? $"Saved {Path.GetFileName(path)}: Assets::sound(\"shared:sound/{Path.GetFileName(path)}\") if it is in the game's shared/sound" : error;
    }
}
