using System.Globalization;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// A MIDI file's channels and drums, each to be a sample: one the song has, a sound made by cook, or a line of one's own,
// which the Sounds window can change. What is chosen becomes cook music import's --sound and --drum.
public partial class MidiImportWindow : Window
{
    // A channel or a drum, and what it is to sound as.
    private sealed class Part
    {
        public int Channel;        // 1 to 16, or 0 for a drum
        public int Drum;           // its key, for a drum
        public string Made = "";   // the sound made here that it would be
        public string Track = "", Family = "";
        public ComboBox Choice = null!;
        public TextBox Line = null!;
        public Button Edit = null!;
        public NumericUpDown Shift = null!;
        public Button Hear = null!;
        public int Program, Low = 60, High = 60;
    }

    // The SoundFont's presets, to choose from for a part instead of the one it would have.
    private readonly List<(string Label, int Bank, int Program, bool Kit)> _fontPresets = [];
    private const string FontPick = "SoundFont: ";
    private const string MadePick = "Instrument: ";   // one of the instruments the Sounds window lists

    // An instrument as the list shows it: its name begun with a capital, as the SoundFont's are.
    private static string MadeChoice(string name) => MadePick + (name.Length > 0 ? char.ToUpperInvariant(name[0]) + name[1..] : name);
    private const string SongPick = "Song: ";         // one of the song's own samples

    // The preset a SoundFont gives a part, as cook music import finds it: the program in bank 0 (the drums, the kit in
    // bank 128), or the same program in bank 0, or the first there is.
    private (string Label, int Bank, int Program, bool Kit)? DefaultPreset(Part p)
    {
        int bank = p.Channel > 0 ? 0 : 128, program = p.Channel > 0 ? p.Program : 0;
        foreach (var f in _fontPresets) if (f.Bank == bank && f.Program == program) return f;
        foreach (var f in _fontPresets) if (f.Bank == 0 && f.Program == program) return f;
        return _fontPresets.Count > 0 ? _fontPresets[0] : null;
    }

    // What a part may be: one of the SoundFont's presets (kits for drums, instruments for channels), or the sounds made
    // here, the song's samples and a line of one's own.
    private List<string> ChoicesFor(Part p)
    {
        if (_font is null) return _choices;
        var list = _fontPresets.Where(f => f.Kit == (p.Channel == 0)).Select(f => FontPick + f.Label).ToList();
        if (DefaultPreset(p) is { } own && !list.Contains(FontPick + own.Label)) list.Insert(0, FontPick + own.Label);
        list.AddRange(_choices);
        return list;
    }

    // The preset the SoundFont gives it, as cook would choose it.
    private string FontDefault(Part p) => DefaultPreset(p) is { } own ? FontPick + own.Label : MadeChoice(p.Made);

    // The preset a choice means: the part's own from the SoundFont, or another chosen.
    private (string Label, int Bank, int Program, bool Kit)? PresetOf(Part p, string choice) =>
        choice.StartsWith(FromFont, StringComparison.Ordinal) ? DefaultPreset(p)
        : choice.StartsWith(FontPick, StringComparison.Ordinal) ? _fontPresets.FirstOrDefault(f => FontPick + f.Label == choice) is { Label: not null } found ? found : null
        : null;

    // A note of what a part would sound as: in the middle of what it plays, or its drum.
    private Task HearPart(Part p) => HearPart(p, p.Choice.SelectedItem as string ?? "");

    // What the pointer rests on, or the keys move to, in a part's list: heard a moment later, so passing over many
    // plays only the one stopped at.
    private CancellationTokenSource? _previewing;
    private ComboBoxItem? _hovered;   // the item the pointer is on, heard once as it comes there
    private async Task Preview(Part p, string? choice)
    {
        _previewing?.Cancel();
        if (string.IsNullOrEmpty(choice) || choice == OwnLine) return;
        CancellationTokenSource mine = _previewing = new CancellationTokenSource();
        try
        {
            await Task.Delay(220, mine.Token);
        }
        catch (TaskCanceledException)
        {
            return;
        }
        await HearPart(p, choice);
    }

    private async Task HearPart(Part p, string choice)
    {
        int shift = (int)(p.Shift.Value ?? 0);
        int key = p.Channel > 0 ? (p.Low + p.High) / 2 + shift : p.Drum;
        string? line = null;
        if (PresetOf(p, choice) is { } f && _font is not null)
        {
            line = $"soundfont \"{_font}\" {f.Bank}:{f.Program} key {Math.Clamp(key, 12, 107)}";
        }
        else if (choice.StartsWith(MadePick, StringComparison.Ordinal) && MadeLines.TryGetValue(choice[MadePick.Length..], out string? made))
        {
            line = made;
        }
        else if (choice == OwnLine)
        {
            line = (p.Line.Text ?? "").Trim();
        }
        if (string.IsNullOrEmpty(line))
        {
            Status.Text = "A sample of the song's: heard in it, with Hear";
            return;
        }
        string wav = Temp(".wav");
        (int code, _, string error) = await FontTool.Run(["sound", line, wav]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            return;
        }
        Player.Play(wav);
        Status.Text = PresetOf(p, choice) is { } heard ? $"{heard.Label}, at {Note(key)}" : "";
    }

    // Made sounds as lines, to begin a line of one's own from.
    private static readonly Dictionary<string, string> MadeLines = new(StringComparer.OrdinalIgnoreCase)
    {
        ["piano"] = "triangle 261.6 1.6s vol 0.45 grit 0.02 fade 2.2", ["bells"] = "sine 261.6 1.4s vol 0.45 fade 1.6",
        ["guitar"] = "saw 261.6 1.2s vol 0.35 soft 0.5 fade 2", ["bass"] = "saw 261.6 1.0s vol 0.45 soft 0.6 fade 1.4",
        ["organ"] = "sine 261.6 1s vol 0.4 fade 0", ["strings"] = "saw 261.6 1s vol 0.35 soft 0.4 fade 0", ["brass"] = "saw 261.6 1s vol 0.4 soft 0.2 fade 0",
        ["reed"] = "triangle 261.6 1s vol 0.45 fade 0", ["lead"] = "square 261.6 1s vol 0.35 fade 0", ["pad"] = "triangle 261.6 1s vol 0.4 vibrato 0.01 5 fade 0",
        ["synth"] = "square 261.6 1s vol 0.35 duty 0.25 fade 0",
        ["epiano"] = "sine 261.6 1.6s vol 0.45 fm 1 0.35 fade 2.2", ["marimba"] = "sine 261.6 0.6s vol 0.5 fm 4 0.25 fade 3.5",
        ["vibes"] = "sine 261.6 2s vol 0.4 fm 4 0.12 tremolo 0.35 5 fade 1.4", ["harp"] = "triangle 261.6 1.4s vol 0.45 soft 0.3 fade 2.5",
        ["pluck"] = "saw 261.6 0.7s vol 0.4 filter low 3000>300 0.3 fade 2", ["steel"] = "sine 261.6 1s vol 0.45 fm 1.5 0.5 fade 2.2",
        ["flute"] = "sine 261.6 1s vol 0.45 vibrato 0.006 5 fade 0", ["chip"] = "square 261.6 1s vol 0.3 duty 0.125 fade 0",
        ["sid bass"] = "saw 261.6 0.8s vol 0.35 filter low 2500>200 0.8 fade 1", ["sid lead"] = "square 261.6 2s vol 0.3 pwm 0.35 2 vibrato 0.008 6 fade 0.3",
        ["kick"] = "sine 160>45 0.3s vol 0.9 fade 1.5", ["snare"] = "noise 0 0.22s vol 0.7 soft 0.3 grit 0.3 fade 1.8", ["clap"] = "noise 0 0.16s vol 0.6 soft 0.15 fade 2.2",
        ["closed hat"] = "noise 0 0.07s vol 0.4 fade 2.5", ["open hat"] = "noise 0 0.35s vol 0.35 fade 1.2", ["crash"] = "noise 0 1.2s vol 0.45 soft 0.05 fade 1",
        ["ride"] = "noise 3200 0.6s vol 0.3 fade 1.4", ["tom"] = "sine 220>110 0.3s vol 0.8 fade 1.5",
        ["cowbell"] = "square 540 0.3s vol 0.35 fm 1.48 0.4 soft 0.3 fade 2.5", ["shaker"] = "noise 0 0.09s vol 0.3 attack 0.02 fade 1.5",
        ["conga"] = "sine 300>200 0.25s vol 0.7 fm 1.5 0.15 fade 2",
        ["choir"] = "triangle 261.6 1s vol 0.4 soft 0.3 vibrato 0.006 5 fade 0", ["trumpet"] = "saw 261.6 1s vol 0.4 vibrato 0.005 5 fade 0",
        ["accordion"] = "square 261.6 1s vol 0.35 duty 0.4 tremolo 0.2 6 fade 0", ["dist guitar"] = "saw 261.6 1.5s vol 1 filter low 2200 0.3 fade 0.7",
        ["sitar"] = "saw 261.6 1.3s vol 0.45 fm 2 0.3 filter band 2000>800 0.4 fade 2", ["timpani"] = "sine 261.6>250 1.2s vol 0.45 fm 1.5 0.12 fade 2.5",
        ["rim"] = "square 1800 0.03s vol 0.4 soft 0.4 fade 3", ["triangle"] = "sine 4200 1s vol 0.25 fm 2.76 0.3 fade 2",
        ["woodblock"] = "sine 900 0.06s vol 0.6 fm 2.3 0.3 fade 3", ["timbale"] = "triangle 420>380 0.35s vol 0.5 ring 1.6 fade 2.5",
        ["splash"] = "noise 0 0.5s vol 0.4 soft 0.02 fade 1.6", ["guiro"] = "noise 2500 0.25s vol 0.3 tremolo 1 40 fade 1",
    };

    private const string OwnLine = "A line of my own";
    private const string FromFont = "from the SoundFont";
    private string? _font;   // the SoundFont chosen, if one is
    private readonly List<Part> _parts = [];
    private readonly Song _song;
    private readonly string _songPath;
    private readonly string _midi;
    private readonly List<string> _choices = [];
    private readonly Dictionary<int, int> _most = [];   // notes at once, by MIDI channel; -1 the drums

    // What to ask cook for, once it is chosen; null if it wasn't.
    public List<string>? Arguments { get; private set; }

    public MidiImportWindow() : this("", Song.New(), "") { }

    public MidiImportWindow(string midi, Song song, string songPath)
    {
        InitializeComponent();
        _midi = midi;
        _song = song;
        _songPath = songPath;
        Heading.Text = "MIDI into an XM: " + Path.GetFileName(midi);
        _choices.AddRange(MadeLines.Keys.Select(MadeChoice));
        for (int i = 0; i < Song.MostInstruments; i++)
        {
            if (song.Samples[i].Data.Length > 0)
                _choices.Add($"{SongPick}{i + 1:X2} {song.Samples[i].Shown}");
        }
        _choices.Add(OwnLine);
        AutoAll.Click += (_, _) => Auto();
        MadeAll.Click += (_, _) => { foreach (Part p in _parts) p.Choice.SelectedItem = MadeChoice(p.Made); };
        Cancel.Click += (_, _) => { Stop(); Close(); };
        HearIt.Click += async (_, _) => await Hear();
        StopIt.Click += (_, _) => { Stop(); Status.Text = ""; };
        Closed += (_, _) => { Stop(); _live.Dispose(); _temp.Dispose(); };
        _live.Ended += () => Status.Text = "";
        _live.Failed += why => Status.Text = why;
        MakeIt.Click += (_, _) => Finish();
        ChooseFont.Click += async (_, _) => await PickFont();
        FontAll.Click += (_, _) => { foreach (Part p in _parts) p.Choice.SelectedItem = FontDefault(p); };
        NoFont.Click += async (_, _) => await SetFont(null);
        Opened += async (_, _) => await Read();
    }

    private async Task Read()
    {
        (int code, string output, string error) = await FontTool.Run(["music", "import", "--info", _midi]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            MakeIt.IsEnabled = false;
            return;
        }
        // What each column is.
        Rows.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
        string[] heads = ["MIDI", "Sample", "Semitones"];
        for (int c = 0; c < heads.Length; c++)
        {
            var head = new TextBlock { Text = heads[c], Classes = { "label" } };
            Grid.SetColumn(head, c);
            Rows.Children.Add(head);
        }
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            using JsonDocument d = JsonDocument.Parse(line);
            JsonElement j = d.RootElement;
            string Text(string k) => j.TryGetProperty(k, out JsonElement v) ? v.GetString() ?? "" : "";
            int Number(string k) => j.TryGetProperty(k, out JsonElement v) ? v.GetInt32() : 0;
            var part = new Part { Channel = Number("channel"), Drum = Number("drum"), Made = Text("sound"), Track = Text("track"), Family = Text("family"), Program = Number("program"), Low = Number("low"), High = Number("high") };
            int key = part.Channel > 0 ? part.Channel : -1;
            _most[key] = Math.Max(_most.GetValueOrDefault(key), Number("most"));
            string about = part.Channel > 0
                ? $"Channel {part.Channel}: {(part.Track.Length > 0 ? part.Track + ", " : "")}{part.Family}, {Number("notes")} notes, {Note(Number("low"))} to {Note(Number("high"))}"
                : $"Drum {part.Drum}: {part.Made}, {Number("notes")} hits";
            AddRow(part, about);
        }
        if (_parts.Count == 0)
        {
            Status.Text = "There are no notes in it.";
            MakeIt.IsEnabled = false;
            return;
        }
        // Channels: as many as each part plays at once, all of them, if an XM can have them.
        Channels.Value = Math.Clamp(_most.Values.Sum(), 4, 32);
        Auto();
    }

    private static string Note(int key) => new[] { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" }[key % 12] + (key / 12 - 1);

    private void AddRow(Part part, string about)
    {
        int row = Rows.RowDefinitions.Count;
        Rows.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
        var label = new TextBlock { Text = about, TextWrapping = Avalonia.Media.TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center };
        part.Choice = new ComboBox { ItemsSource = _choices, HorizontalAlignment = HorizontalAlignment.Stretch, SelectedItem = MadeChoice(part.Made) };
        part.Line = new TextBox { FontFamily = new Avalonia.Media.FontFamily("Consolas,Menlo,monospace"), IsVisible = false, PlaceholderText = "a sound's line" };
        part.Edit = new Button { Content = "Edit…", IsVisible = false };
        ToolTip.SetTip(part.Edit, "In the Sounds window, heard as it changes");
        part.Choice.SelectionChanged += (_, _) =>
        {
            bool own = part.Choice.SelectedItem as string == OwnLine;
            part.Line.IsVisible = part.Edit.IsVisible = own;
            if (own && string.IsNullOrWhiteSpace(part.Line.Text))
                part.Line.Text = MadeLines.GetValueOrDefault(part.Made, "square 261.6 1s vol 0.4 fade 0");
        };
        part.Shift = new NumericUpDown { Minimum = -48, Maximum = 48, Value = 0, FormatString = "+0;-0;0", Increment = 1 };
        ToolTip.SetTip(part.Shift, "Semitones up or down: for a sample tuned to another note than C, 12 an octave");
        part.Shift.ValueChanged += (_, _) => _ = Again();
        part.Hear = new Button { Content = "▶", Padding = new Avalonia.Thickness(12, 4) };
        ToolTip.SetTip(part.Hear, "A note of it: in the middle of what it plays, or its drum");
        part.Hear.Click += async (_, _) => await HearPart(part);
        part.Choice.SelectionChanged += (_, _) => _ = Again();
        // Each in the list heard as the pointer rests on it, or the keys move to it, while the song isn't playing.
        part.Choice.ContainerPrepared += (_, e) =>
        {
            if (e.Container is not ComboBoxItem item) return;
            // Coming onto an item, the one chosen too: entering may not be told of it, but moving over it is.
            void Over()
            {
                if (ReferenceEquals(_hovered, item)) return;
                _hovered = item;
                if (!_live.Playing) _ = Preview(part, item.Content as string);
            }
            item.PointerEntered += (_, _) => Over();
            item.PointerMoved += (_, _) => Over();
            item.PointerExited += (_, _) => { if (ReferenceEquals(_hovered, item)) _hovered = null; };
        };
        part.Choice.DropDownOpened += (_, _) => _hovered = null;
        part.Choice.SelectionChanged += (_, _) =>
        {
            if (!_live.Playing && (part.Choice.IsDropDownOpen || part.Choice.IsKeyboardFocusWithin))
                _ = Preview(part, part.Choice.SelectedItem as string);
        };
        part.Choice.DropDownClosed += (_, _) => _previewing?.Cancel();
        // Each change in the Sounds window heard at once, in the song as it plays.
        part.Edit.Click += (_, _) => new SoundWindow(part.Line.Text ?? "", line => { part.Line.Text = line; _ = Again(); }, line => { part.Line.Text = line; _ = Again(); }).Show(this);
        Grid.SetRow(label, row);
        Grid.SetRow(part.Choice, row);
        Grid.SetRow(part.Line, row);
        Grid.SetRow(part.Edit, row);
        Grid.SetRow(part.Shift, row);
        Grid.SetRow(part.Hear, row);
        Grid.SetColumn(part.Choice, 1);
        Grid.SetColumn(part.Shift, 2);
        Grid.SetColumn(part.Hear, 3);
        Grid.SetColumn(part.Line, 4);
        Grid.SetColumn(part.Edit, 5);
        Rows.Children.Add(part.Shift);
        Rows.Children.Add(part.Hear);
        Rows.Children.Add(label);
        Rows.Children.Add(part.Choice);
        Rows.Children.Add(part.Line);
        Rows.Children.Add(part.Edit);
        _parts.Add(part);
    }

    // The song's samples by their names: what each drum and instrument would be called.
    private static readonly (string Made, string[] Words)[] Names =
    [
        ("kick", ["kick", "bd", "bass drum", "bassdrum"]), ("snare", ["snare", "sd", "snr"]), ("clap", ["clap"]),
        ("closed hat", ["closed hat", "hh", "hihat", "hi-hat", "hat", "chh"]), ("open hat", ["open hat", "ohh", "open"]),
        ("crash", ["crash", "cymbal", "cym"]), ("ride", ["ride"]), ("tom", ["tom"]),
        ("cowbell", ["cowbell", "cow"]), ("shaker", ["shaker", "tambourine", "maracas", "shk"]), ("conga", ["conga", "bongo"]),
        ("rim", ["rim", "stick", "sidestick"]), ("triangle", ["triangle", "tri"]), ("woodblock", ["woodblock", "wood", "block", "clave"]),
        ("timbale", ["timbale", "timb"]), ("splash", ["splash", "china"]), ("guiro", ["guiro", "scrape"]),
        ("choir", ["choir", "voice", "vox", "aah", "ooh"]), ("trumpet", ["trumpet", "trombone", "tpt"]), ("accordion", ["accordion", "harmonica", "accord"]),
        ("dist guitar", ["dist", "distortion", "overdrive", "drive"]), ("sitar", ["sitar"]), ("timpani", ["timpani", "timp", "kettle"]),
        ("bass", ["bass"]), ("sid bass", ["sid bass", "synth bass", "acid", "303"]), ("lead", ["lead", "melody", "solo"]),
        ("sid lead", ["sid lead", "sid", "c64"]), ("piano", ["piano", "keys"]), ("epiano", ["epiano", "e-piano", "rhodes", "ep"]),
        ("strings", ["string", "violin", "cello"]), ("harp", ["harp"]), ("pad", ["pad", "choir", "chord"]), ("organ", ["organ"]),
        ("guitar", ["guitar", "gtr"]), ("pluck", ["pluck", "harpsichord", "pizz", "banjo"]), ("brass", ["brass", "trumpet", "horn"]),
        ("bells", ["bell", "chime", "glock"]), ("vibes", ["vibes", "vibraphone"]), ("marimba", ["marimba", "xylo", "kalimba"]),
        ("steel", ["steel"]), ("flute", ["flute", "pipe", "whistle"]), ("reed", ["sax", "reed", "clarinet", "oboe"]),
        ("chip", ["chip", "square", "8bit", "8-bit"]), ("synth", ["synth", "arp"]),
    ];

    private void Auto()
    {
        int matched = 0;
        foreach (Part p in _parts)
        {
            string[] words = Names.FirstOrDefault(n => n.Made == p.Made).Words ?? [p.Made];
            // A word on its own in the name, so that "bd" isn't found in "abduct", nor "hat" in "chat".
            int found = Enumerable.Range(0, Song.MostInstruments).FirstOrDefault(i => _song.Samples[i].Data.Length > 0 && Says(_song.Samples[i].Shown, words), -1);
            if (found >= 0)
            {
                p.Choice.SelectedItem = $"{SongPick}{found + 1:X2} {_song.Samples[found].Shown}";
                matched++;
            }
        }
        Status.Text = matched == 0 ? "None of the song's samples is named as one of these: each is made here."
                    : $"{matched} of {_parts.Count} given the song's samples by their names; the rest made here.";
    }

    private static bool Says(string name, string[] words)
    {
        string n = " " + new string(name.ToLowerInvariant().Select(c => char.IsLetterOrDigit(c) || c == '-' ? c : ' ').ToArray()) + " ";
        return words.Any(w => n.Contains(" " + w + " ", StringComparison.Ordinal) || (w.Length > 3 && n.Contains(w, StringComparison.Ordinal)));
    }

    // cook's options for what is chosen; null, with why, if something chosen can't be.
    private List<string>? Chosen()
    {
        var a = new List<string> { "--channels", ((int)(Channels.Value ?? 8)).ToString(CultureInfo.InvariantCulture) };
        if (_font is not null) a.AddRange(["--soundfont", _font]);
        foreach (Part p in _parts)
        {
            string choice = p.Choice.SelectedItem as string ?? "";
            if (choice.StartsWith(FontPick, StringComparison.Ordinal) && PresetOf(p, choice) is { } other)
            {
                // Another of the SoundFont's presets than it would choose.
                a.Add(p.Channel > 0 ? "--sound" : "--drum");
                a.Add($"{(p.Channel > 0 ? p.Channel : p.Drum)}={$"preset:{other.Bank}:{other.Program}"}");
                int moved = (int)(p.Shift.Value ?? 0);
                if (moved != 0) a.AddRange(["--transpose", p.Channel > 0 ? $"{p.Channel}={moved}" : $"d{p.Drum}={moved}"]);
                continue;
            }
            if (choice.StartsWith(FromFont, StringComparison.Ordinal))
            {
                // From the SoundFont: no sound said, its own; moved by semitones still.
                int by = (int)(p.Shift.Value ?? 0);
                if (by != 0) a.AddRange(["--transpose", p.Channel > 0 ? $"{p.Channel}={by}" : $"d{p.Drum}={by}"]);
                continue;
            }
            string sound = choice.StartsWith(MadePick, StringComparison.Ordinal) ? choice[MadePick.Length..].ToLowerInvariant()
                         : choice.StartsWith(SongPick, StringComparison.Ordinal) ? $"mod:{_songPath}:{int.Parse(choice[SongPick.Length..(SongPick.Length + 2)], NumberStyles.HexNumber, CultureInfo.InvariantCulture)}"
                         : "line:" + (p.Line.Text ?? "").Trim();
            if (sound == "line:")
            {
                Status.Text = "A line of one's own wants a line";
                return null;
            }
            a.Add(p.Channel > 0 ? "--sound" : "--drum");
            a.Add($"{(p.Channel > 0 ? p.Channel : p.Drum)}={sound}");
            int shift = (int)(p.Shift.Value ?? 0);
            if (shift != 0)
            {
                a.Add("--transpose");
                a.Add(p.Channel > 0 ? $"{p.Channel}={shift}" : $"d{p.Drum}={shift}");
            }
        }
        return a;
    }

    // A SoundFont: offered to every channel and drum, and chosen for each.
    private async Task PickFont()
    {
        IReadOnlyList<Avalonia.Platform.Storage.IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new Avalonia.Platform.Storage.FilePickerOpenOptions
        {
            Title = "A SoundFont", FileTypeFilter = [new Avalonia.Platform.Storage.FilePickerFileType("SoundFont") { Patterns = ["*.sf2", "*.SF2"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path) return;
        if (!await SetFont(path)) return;
        foreach (Part p in _parts) p.Choice.SelectedItem = FontDefault(p);
        _ = Again();
    }

    private async Task<bool> SetFont(string? path)
    {
        // Its presets, to name what each part would be and to choose another.
        var presets = new List<(string Label, int Bank, int Program, bool Kit)>();
        if (path is not null)
        {
            (int code, string output, string error) = await FontTool.Run(["music", "soundfont", path]);
            if (code != 0)
            {
                Status.Text = error.Trim();
                return false;
            }
            foreach (string row in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                using JsonDocument d = JsonDocument.Parse(row);
                JsonElement r = d.RootElement;
                int bank = r.GetProperty("bank").GetInt32(), program = r.GetProperty("program").GetInt32();
                presets.Add(($"{r.GetProperty("name").GetString()} ({bank}:{program})", bank, program, r.GetProperty("kit").GetBoolean()));
            }
        }
        var was = _parts.ToDictionary(p => p, p => p.Choice.SelectedItem as string);
        _font = path;
        _fontPresets.Clear();
        _fontPresets.AddRange(presets);
        foreach (Part p in _parts)
        {
            string? chose = was[p];
            p.Choice.ItemsSource = null;
            p.Choice.ItemsSource = ChoicesFor(p);
            // From the SoundFont, as it was; its own sounds, if there is none now.
            bool fromFont = chose is not null && (chose.StartsWith(FromFont, StringComparison.Ordinal) || chose.StartsWith(FontPick, StringComparison.Ordinal));
            p.Choice.SelectedItem = path is null && (fromFont || chose is null) ? MadeChoice(p.Made)
                                  : fromFont && chose!.StartsWith(FromFont, StringComparison.Ordinal) ? FontDefault(p) : chose;
        }
        FontName.Text = path is null ? "No SoundFont" : Path.GetFileName(path);
        FontAll.IsEnabled = NoFont.IsEnabled = path is not null;
        Status.Text = path is null ? "" : "Every channel and drum from the SoundFont, as it says: ▶ hears one, and another of its presets, or any sound, can be chosen";
        return true;
    }

    private void Finish()
    {
        if (Chosen() is not { } a) return;
        Stop();
        Arguments = a;
        Close();
    }

    // --- Hearing it as it would be made ---

    private readonly TempFiles _temp = new("midi");
    private readonly LivePlayer _live = new();
    private int _asked;   // each time it is asked to be made: only the latest is heard

    private string Temp(string ending) => _temp.Next(ending);

    // Made as chosen, and heard: from the start, or, as something is changed while it plays, taken in where it is.
    private async Task Hear(bool fromStart = true)
    {
        if (Chosen() is not { } chosen) return;
        int asked = ++_asked;
        string mod = Temp(".mod");
        if (fromStart) Status.Text = "Making it…";
        (int code, _, string error) = await FontTool.Run(["music", "import", _midi, mod, .. chosen]);
        if (asked != _asked) return;   // a later change is being made
        if (code != 0)
        {
            Status.Text = error.Trim();
            return;
        }
        byte[] song = await File.ReadAllBytesAsync(mod);
        if (asked != _asked) return;
        if (fromStart)
        {
            _live.Open(song);
            _live.Play(0, 0);
        }
        else
        {
            _live.Update(song);
        }
        Status.Text = "Playing it as it would be made: change a sound, and it is heard at once";
    }

    // After a change: made again, and heard where it is.
    private async Task Again()
    {
        if (_live.Playing) await Hear(fromStart: false);
    }

    private void Stop()
    {
        _asked++;
        _live.Stop();
    }
}
