using System.Diagnostics;
using Avalonia.Controls;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// A game to start from, as cook new makes it: a template, a title, where, and an engine to copy if one is given.
public partial class NewGameWindow : Window
{
    private readonly List<(string Name, string About)> _templates = [];
    private string _made = "";

    public NewGameWindow()
    {
        InitializeComponent();
        Kind.SelectionChanged += (_, _) => ShowAbout();
        WhereFolder.Click += async (_, _) => await Choose("Where to make the game", path => Where.Text = path);
        EngineFolder.Click += async (_, _) => await Choose("An engine download, with nexgen in it", path => Engine.Text = path);
        Make.Click += async (_, _) => await MakeIt();
        OpenIt.Click += (_, _) => ShowFolder(_made);
        Opened += async (_, _) => await ListTemplates();
    }

    private async Task ListTemplates()
    {
        (int code, string output, string error) = await FontTool.Run(["new", "--list"]);
        if (code != 0)
        {
            Status.Text = error.Length > 0 ? error : "The cook tool can't say what templates it has.";
            Make.IsEnabled = false;
            return;
        }
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            // "2d     a title screen, and ..."
            string trimmed = line.TrimEnd('\r');
            int gap = trimmed.IndexOf(' ');
            if (gap > 0)
            {
                _templates.Add((trimmed[..gap], trimmed[gap..].Trim()));
            }
        }
        Kind.ItemsSource = _templates.Select(t => t.Name).ToList();
        Kind.SelectedIndex = Math.Max(0, _templates.FindIndex(t => t.Name == "2d"));
    }

    // What the template chosen makes.
    private void ShowAbout()
    {
        int i = Kind.SelectedIndex;
        About.Text = i >= 0 && i < _templates.Count ? char.ToUpper(_templates[i].About[0]) + _templates[i].About[1..] + "." : "";
    }

    // The arguments cook new is given: the template, the folder, the title and the engine.
    public List<string> Arguments()
    {
        List<string> args = ["new", _templates.ElementAtOrDefault(Kind.SelectedIndex).Name ?? "blank", (Where.Text ?? "").Trim()];
        if ((GameTitle.Text ?? "").Trim() is { Length: > 0 } title)
        {
            args.AddRange(["--title", title]);
        }
        if ((Engine.Text ?? "").Trim() is { Length: > 0 } engine)
        {
            args.AddRange(["--engine", engine]);
        }
        return args;
    }

    private async Task MakeIt()
    {
        string where = (Where.Text ?? "").Trim();
        if (where.Length == 0)
        {
            Status.Text = "Say which folder to make it in.";
            return;
        }
        Make.IsEnabled = false;
        Status.Text = "Making it…";
        (int code, string output, string error) = await FontTool.Run(Arguments());
        Make.IsEnabled = true;
        if (code != 0)
        {
            Status.Text = error.Length > 0 ? error : $"cook new ended with {code}";
            OpenIt.IsVisible = false;
            return;
        }
        _made = where;
        Status.Text = output.Trim();
        OpenIt.IsVisible = true;
    }

    private async Task Choose(string title, Action<string> chosen)
    {
        IReadOnlyList<IStorageFolder> folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions { Title = title });
        if (folders.FirstOrDefault()?.TryGetLocalPath() is { } path)
        {
            chosen(path);
        }
    }

    private void ShowFolder(string folder)
    {
        if (!Directory.Exists(folder))
        {
            return;
        }
        string with = OperatingSystem.IsWindows() ? "explorer.exe" : OperatingSystem.IsMacOS() ? "open" : "xdg-open";
        try
        {
            Process.Start(new ProcessStartInfo(with) { ArgumentList = { Path.GetFullPath(folder) } })?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            Status.Text = $"It is in {folder}";
        }
    }
}
