using System.Text;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;

namespace NexgenCook;

// The fonts this computer has: each face of each TrueType and OpenType file in the system's font folders, by the name
// the font gives itself, and its family's, to show it in.
public sealed record InstalledFont(string Name, string Family, string Path, int Face);

public static class InstalledFonts
{
    // Where this system keeps its fonts.
    static IEnumerable<string> Folders()
    {
        string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        if (OperatingSystem.IsWindows())
        {
            yield return Environment.GetFolderPath(Environment.SpecialFolder.Fonts);
            yield return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Microsoft", "Windows", "Fonts");
        }
        else if (OperatingSystem.IsMacOS())
        {
            yield return "/System/Library/Fonts";
            yield return "/Library/Fonts";
            yield return Path.Combine(home, "Library", "Fonts");
        }
        else
        {
            yield return "/usr/share/fonts";
            yield return "/usr/local/share/fonts";
            yield return Path.Combine(home, ".local", "share", "fonts");
            yield return Path.Combine(home, ".fonts");
        }
    }

    public static List<InstalledFont> All()
    {
        var found = new List<InstalledFont>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string folder in Folders().Where(Directory.Exists))
        {
            IEnumerable<string> files;
            try
            {
                files = Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).ToList();
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                continue;
            }
            foreach (string file in files)
            {
                string ending = Path.GetExtension(file).ToLowerInvariant();
                if (ending is not (".ttf" or ".otf" or ".ttc" or ".otc") || !seen.Add(file)) continue;
                try
                {
                    found.AddRange(Faces(file));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or EndOfStreamException)
                {
                    // Not a font that can be read: left out.
                }
            }
        }
        return [.. found.GroupBy(f => f.Name).Select(g => g.First()).OrderBy(f => f.Name, StringComparer.OrdinalIgnoreCase)];
    }

    // Each face in a file, by its names: one, or a collection's.
    static IEnumerable<InstalledFont> Faces(string path)
    {
        using var s = File.OpenRead(path);
        using var r = new BinaryReader(s);
        uint U32() => (uint)(r.ReadByte() << 24 | r.ReadByte() << 16 | r.ReadByte() << 8 | r.ReadByte());
        ushort U16() => (ushort)(r.ReadByte() << 8 | r.ReadByte());
        if (s.Length < 12) yield break;
        uint tag = U32();
        List<uint> starts = [0];
        if (tag == 0x74746366)   // "ttcf": a collection
        {
            U32();
            uint count = Math.Min(U32(), 64);
            starts = [.. Enumerable.Range(0, (int)count).Select(_ => U32())];
        }
        for (int face = 0; face < starts.Count; face++)
        {
            (string full, string family) = Names(s, r, starts[face], U16, U32);
            if (full.Length > 0)
                yield return new InstalledFont(full, family.Length > 0 ? family : full, path, face);
        }
    }

    // A face's full name (name 4) and family (1), Windows' English first, then any Unicode or the Mac's.
    static (string Full, string Family) Names(Stream s, BinaryReader r, uint start, Func<ushort> U16, Func<uint> U32)
    {
        s.Position = start + 4;
        int tables = U16();
        s.Position = start + 12;
        uint nameAt = 0;
        for (int t = 0; t < tables; t++)
        {
            uint tag = U32();
            U32();
            uint offset = U32();
            U32();
            if (tag == 0x6E616D65) nameAt = offset;   // "name"
        }
        if (nameAt == 0) return ("", "");
        s.Position = nameAt;
        U16();
        int count = U16(), strings = U16();
        string full = "", family = "";
        int fullRank = 0, familyRank = 0;
        for (int k = 0; k < count; k++)
        {
            s.Position = nameAt + 6 + k * 12;
            int platform = U16(), encoding = U16(), language = U16(), id = U16(), length = U16(), offset = U16();
            if (id is not (1 or 4)) continue;
            int rank = platform == 3 && language == 0x409 ? 3 : platform is 0 or 3 ? 2 : platform == 1 && language == 0 ? 1 : 0;
            if (rank == 0 || rank <= (id == 4 ? fullRank : familyRank)) continue;
            s.Position = nameAt + strings + offset;
            byte[] bytes = r.ReadBytes(length);
            string text = (platform is 0 or 3 ? Encoding.BigEndianUnicode.GetString(bytes) : Encoding.Latin1.GetString(bytes)).Trim('\0', ' ');
            if (text.Length == 0) continue;
            if (id == 4) (full, fullRank) = (text, rank);
            else (family, familyRank) = (text, rank);
        }
        return (full, family);
    }
}

// A window listing them, each name in its own font, found by what is typed; those chosen given back.
public sealed class InstalledFontWindow : Window
{
    public List<InstalledFont> Chosen { get; } = [];
    private List<InstalledFont> _all = [];
    private readonly TextBox _find = new() { PlaceholderText = "Find by name", Margin = new Thickness(0, 0, 0, 8) };
    private readonly ListBox _list = new() { SelectionMode = SelectionMode.Multiple, Background = Brushes.Transparent };
    private readonly TextBlock _says = new() { Foreground = new SolidColorBrush(Color.Parse("#A8B2CB")), VerticalAlignment = VerticalAlignment.Center, TextWrapping = TextWrapping.Wrap };

    public InstalledFontWindow()
    {
        Title = "Nexgen Cook: fonts on this computer";
        Icon = new WindowIcon(Avalonia.Platform.AssetLoader.Open(new Uri("avares://nexgen-cook/cook.ico")));
        Width = 620;
        Height = 640;
        MinWidth = 420;
        MinHeight = 360;
        Background = new SolidColorBrush(Color.Parse("#10141F"));
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        var add = new Button { Content = "Add", Classes = { "accent" }, MinWidth = 100, HorizontalContentAlignment = HorizontalAlignment.Center };
        var cancel = new Button { Content = "Cancel", MinWidth = 90, HorizontalContentAlignment = HorizontalAlignment.Center };
        var bottom = new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto,Auto"), ColumnSpacing = 8, Margin = new Thickness(0, 10, 0, 0) };
        Grid.SetColumn(cancel, 1);
        Grid.SetColumn(add, 2);
        bottom.Children.Add(_says);
        bottom.Children.Add(cancel);
        bottom.Children.Add(add);
        var page = new Grid { RowDefinitions = new RowDefinitions("Auto,*,Auto"), Margin = new Thickness(18) };
        Grid.SetRow(_list, 1);
        Grid.SetRow(bottom, 2);
        page.Children.Add(_find);
        page.Children.Add(new Border { [Grid.RowProperty] = 1, Background = new SolidColorBrush(Color.Parse("#182032")), CornerRadius = new CornerRadius(8), Padding = new Thickness(4), Child = _list });
        page.Children.Add(bottom);
        Content = page;
        _says.Text = "Looking for them…";
        _find.TextChanged += (_, _) => ShowList();
        _find.KeyDown += (_, e) =>
        {
            if (e.Key is Key.Down or Key.Enter && _list.ItemCount > 0)
            {
                _list.SelectedIndex = Math.Max(0, _list.SelectedIndex);
                _list.Focus();
                e.Handled = true;
            }
        };
        _list.SelectionChanged += (_, _) => _says.Text = _list.SelectedItems?.Count is > 0 and var n ? $"{n} chosen" : $"{_list.ItemCount} of {_all.Count}";
        _list.DoubleTapped += (_, _) => Finish();
        _list.KeyDown += (_, e) => { if (e.Key == Key.Enter) Finish(); };
        add.Click += (_, _) => Finish();
        cancel.Click += (_, _) => Close();
        KeyDown += (_, e) => { if (e.Key == Key.Escape) Close(); };
        Opened += async (_, _) =>
        {
            _all = await Task.Run(InstalledFonts.All);
            ShowList();
            _find.Focus();
        };
    }

    private void ShowList()
    {
        string find = (_find.Text ?? "").Trim();
        _list.ItemsSource = _all.Where(f => find.Length == 0 || f.Name.Contains(find, StringComparison.OrdinalIgnoreCase))
            .Select(f =>
            {
                var item = new ListBoxItem { Tag = f, Padding = new Thickness(10, 4) };
                var name = new TextBlock { Text = f.Name, FontSize = 17 };
                // In itself, where the system can show it; its name plain beside it, in case it is all symbols.
                try { name.FontFamily = new FontFamily(f.Family); } catch (ArgumentException) { }
                item.Content = new StackPanel
                {
                    Children = { name, new TextBlock { Text = $"{f.Name} · {Path.GetFileName(f.Path)}" + (f.Face > 0 ? $", face {f.Face}" : ""), FontSize = 11, Foreground = new SolidColorBrush(Color.Parse("#8A94AE")) } },
                };
                ToolTip.SetTip(item, f.Path);
                return item;
            }).ToList();
        _says.Text = $"{_list.ItemCount} of {_all.Count}: double-click one, or choose several and Add";
    }

    private void Finish()
    {
        Chosen.AddRange((_list.SelectedItems?.OfType<ListBoxItem>() ?? []).Select(i => (InstalledFont)i.Tag!));
        Close();
    }
}
