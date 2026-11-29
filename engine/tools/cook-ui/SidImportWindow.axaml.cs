using System.Globalization;
using System.Text.Json;
using Avalonia.Controls;

namespace NexgenCook;

// A SID file's tunes, one to be made into a MOD: each heard first, as cook music import would make it. What is chosen
// becomes its --tune and --seconds.
public partial class SidImportWindow : Window
{
    private readonly string _sid;
    private readonly List<int> _numbers = [];   // each row's tune
    private readonly List<string> _rows = [];

    // What to ask cook for, once it is chosen; null if it wasn't.
    public List<string>? Arguments { get; private set; }

    public SidImportWindow() : this("") { }

    public SidImportWindow(string sid)
    {
        InitializeComponent();
        _sid = sid;
        Heading.Text = "SID into a MOD: " + Path.GetFileName(sid);
        Cancel.Click += (_, _) => { Stop(); Close(); };
        HearIt.Click += async (_, _) => await Hear();
        StopIt.Click += (_, _) => { Stop(); Status.Text = ""; };
        Tunes.SelectionChanged += async (_, _) => { if (_live.Playing) await Hear(); };
        Tunes.DoubleTapped += async (_, _) => await Hear();
        Closed += (_, _) => { Stop(); _live.Dispose(); _temp.Dispose(); };
        _live.Ended += () => Status.Text = "";
        _live.Failed += why => Status.Text = why;
        MakeIt.Click += (_, _) => Finish();
        Whole.IsCheckedChanged += (_, _) => Seconds.IsEnabled = Whole.IsChecked != true;
        Opened += async (_, _) => await Read();
    }

    private async Task Read()
    {
        (int code, string output, string error) = await FontTool.Run(["music", "import", "--info", _sid]);
        if (code != 0)
        {
            Status.Text = error.Trim();
            MakeIt.IsEnabled = HearIt.IsEnabled = false;
            return;
        }
        List<string> rows = _rows;
        int main = 0;
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            using JsonDocument d = JsonDocument.Parse(line);
            JsonElement j = d.RootElement;
            string Text(string k) => j.TryGetProperty(k, out JsonElement v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";
            if (j.TryGetProperty("tune", out JsonElement t))
            {
                bool isMain = j.TryGetProperty("main", out JsonElement m) && m.GetBoolean();
                if (isMain) main = rows.Count;
                _numbers.Add(t.GetInt32());
                string timing = Text("timing") == "screen" ? "played each screen" : "played by its own timer";
                rows.Add($"Tune {t.GetInt32()}{(isMain ? ", its main one" : "")}: {timing}");
            }
            else
            {
                string[] said = [Text("name"), Text("author"), Text("released"), Text("clock"), Text("kind")];
                About.Text = string.Join(" · ", said.Where(s => s.Length > 0));
            }
        }
        if (rows.Count == 0)
        {
            Status.Text = "There are no tunes in it.";
            MakeIt.IsEnabled = HearIt.IsEnabled = false;
            return;
        }
        Tunes.ItemsSource = rows.ToList();
        Tunes.SelectedIndex = main;
        Status.Text = rows.Count == 1 ? "One tune." : $"{rows.Count} tunes: double-click one to hear it.";
        await Lengths();
    }

    // How long each is: cook follows each tune a while to find where it comes round, so they come after the list.
    private async Task Lengths()
    {
        Lengthening.IsVisible = true;
        (int code, string output, _) = await FontTool.Run(["music", "import", "--info", "--lengths", _sid]);
        Lengthening.IsVisible = false;
        if (code != 0) return;
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            using JsonDocument d = JsonDocument.Parse(line);
            JsonElement j = d.RootElement;
            if (!j.TryGetProperty("tune", out JsonElement t) || _numbers.IndexOf(t.GetInt32()) is var k && k < 0) continue;
            string said = !j.TryGetProperty("seconds", out JsonElement sec) || sec.ValueKind != JsonValueKind.Number ? "plays on, changing"
                        : j.TryGetProperty("round", out JsonElement round) ? $"{Clock(sec.GetDouble())}, then round again from {Clock(round.GetDouble())}"
                        : $"{Clock(sec.GetDouble())}, to its end";
            _rows[k] += " · " + said;
        }
        int chosen = Tunes.SelectedIndex;
        Tunes.ItemsSource = _rows.ToList();
        Tunes.SelectedIndex = chosen;
    }

    private static string Clock(double seconds) => $"{(int)seconds / 60}:{(int)seconds % 60:00}";

    private List<string>? Chosen()
    {
        if (Tunes.SelectedIndex < 0 || Tunes.SelectedIndex >= _numbers.Count)
        {
            Status.Text = "Choose a tune";
            return null;
        }
        List<string> a = ["--tune", _numbers[Tunes.SelectedIndex].ToString(CultureInfo.InvariantCulture)];
        if (Whole.IsChecked != true) a.AddRange(["--seconds", ((int)(Seconds.Value ?? 180)).ToString(CultureInfo.InvariantCulture)]);
        return a;
    }

    private void Finish()
    {
        if (Chosen() is not { } a) return;
        Stop();
        Arguments = a;
        Close();
    }

    // --- Hearing it as it would be made ---

    private readonly TempFiles _temp = new("sid");
    private readonly LivePlayer _live = new();
    private int _asked;   // each time it is asked to be made: only the latest is heard

    private async Task Hear()
    {
        if (Chosen() is not { } chosen) return;
        int asked = ++_asked;
        string mod = _temp.Next(".mod");
        Status.Text = "Making it…";
        (int code, string output, string error) = await FontTool.Run(["music", "import", _sid, mod, .. chosen]);
        if (asked != _asked) return;   // another was asked for since
        if (code != 0)
        {
            Status.Text = error.Trim();
            return;
        }
        byte[] song = await File.ReadAllBytesAsync(mod);
        if (asked != _asked) return;
        _live.Open(song);
        _live.Play(0, 0);
        string said = output.Trim();
        Status.Text = "Playing " + said[(said.LastIndexOf(": ", StringComparison.Ordinal) + 2)..];
    }

    private void Stop()
    {
        _asked++;
        _live.Stop();
    }
}
