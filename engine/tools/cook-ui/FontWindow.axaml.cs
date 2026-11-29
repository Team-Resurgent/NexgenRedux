using System.Collections.ObjectModel;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// Choosing the characters of a new SSFN font from other fonts, as sfnedit does: each glyph in a grid, kept or left out,
// taken from one font or another, and copied to other code points. The cook tool reads the fonts and makes the new one.
public partial class FontWindow : Window
{
    private const int MostShown = 4096;
    private static readonly string[] Tints = ["#5AA9F2", "#F2A65A", "#8BD17C", "#B08BD9", "#F0625D", "#5AD1C8"];
    private static readonly int[] Bitmaps = [0, 8, 12, 16, 24, 32];

    private readonly ObservableCollection<SourceFont> _sources = [];
    private readonly ObservableCollection<Cell> _cells = [];
    // What the new font has: each code point kept from one font, and copies of glyphs at other code points.
    private readonly Dictionary<int, SourceFont> _taken = [];
    private readonly Dictionary<int, (SourceFont Font, int From)> _copies = [];
    // Outlines drawn here, which replace whatever the fonts give.
    private readonly Dictionary<int, (string Path, double Advance, PixelGlyph? Pixels)> _edits = [];
    private (SourceFont Font, int From)? _clipboard;
    // Kerning changed here, over what the fonts have: 0 takes a pair out.
    private readonly Dictionary<(int, int), double> _kerning = [];
    private List<Block> _blocks = [];

    public FontWindow()
    {
        InitializeComponent();
        Sources.ItemsSource = _sources;
        Cells.ItemsSource = _cells;
        AddFont.Click += async (_, _) => await ChooseFonts();
        AddInstalled.Click += async (_, _) =>
        {
            var pick = new InstalledFontWindow();
            await pick.ShowDialog(this);
            foreach (InstalledFont f in pick.Chosen) await Add(f.Path, f.Face);
        };
        RemoveFont.Click += (_, _) => Remove();
        View.SelectionChanged += (_, _) => ShowCells();
        Keep.Click += (_, _) => SetKept(Chosen(), true);
        Drop.Click += (_, _) => SetKept(Chosen(), false);
        KeepShown.Click += (_, _) => SetAllKept(true);
        DropShown.Click += (_, _) => SetAllKept(false);
        OnlyText.Click += async (_, _) => await OnlyTextOf();
        SaveFont.Click += async (_, _) => await Make();
        MenuKeep.Click += (_, _) => SetKept(Chosen(), true);
        MenuDrop.Click += (_, _) => SetKept(Chosen(), false);
        MenuCopy.Click += (_, _) => Copy();
        MenuPaste.Click += (_, _) => Paste();
        CellMenu.Opening += (_, _) => FillFromMenu();
        Cells.KeyDown += (_, e) => Key(e);
        Cells.DoubleTapped += async (_, _) => await EditChosen();
        MenuEdit.Click += async (_, _) => await EditChosen();
        MakePixels.Click += (_, _) => Pixelate(null);
        KerningButton.Click += async (_, _) => await ShowKerning();
        FxGradient.Click += (_, _) => Pixelate(Gradient);
        FxColour.Click += (_, _) => Pixelate(g => g.Colour(First, null));
        FxOutline.Click += (_, _) => Pixelate(g => g.Outline(Second, null));
        FxShadow.Click += (_, _) => Pixelate(g => g.Shadow(Second, 1, 1, null));
        FxThicker.Click += (_, _) => Pixelate(g => g.Thicker(null));
        ColourBox.TextChanged += (_, _) => ShowColours();
        ColourBox2.TextChanged += (_, _) => ShowColours();
        ShowColours();
        AddHandler(DragDrop.DragOverEvent, (_, e) => e.DragEffects = e.DataTransfer.Contains(DataFormat.File) ? DragDropEffects.Copy : DragDropEffects.None);
        AddHandler(DragDrop.DropEvent, async (_, e) =>
        {
            foreach (IStorageItem item in e.DataTransfer.TryGetFiles() ?? [])
            {
                if (item.TryGetLocalPath() is { } path)
                {
                    await Add(path);
                }
            }
        });
        Opened += async (_, _) =>
        {
            _blocks = await FontTool.Blocks();
            FillViews();
        };
    }

    // --- Fonts ---

    private async Task ChooseFonts()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Fonts to take glyphs from",
            AllowMultiple = true,
            FileTypeFilter = [new FilePickerFileType("Fonts") { Patterns = ["*.ttf", "*.otf", "*.ttc", "*.otc", "*.woff", "*.woff2", "*.sfn", "*.bdf", "*.psf", "*.psfu", "*.gz", "*.hex", "*.fnt", "*.fon", "*.png", "*.bmp", "*.gif", "*.tga"] }, FilePickerFileTypes.All],
        });
        foreach (IStorageFile file in files)
        {
            if (file.TryGetLocalPath() is { } path)
            {
                await Add(path);
            }
        }
    }

    public async Task Add(string path, int face = 0, string? characters = null)
    {
        // A picture of letters: which they are, in order, left to right and down.
        if (characters is null && FontTool.IsImage(path))
        {
            characters = await AskCharacters(Path.GetFileName(path));
            if (characters is null)
            {
                return;
            }
        }
        Say($"Reading {Path.GetFileName(path)}…");
        Busy(+1, $"Reading {Path.GetFileName(path)}…");
        try
        {
            await AddRead(path, face, characters);
        }
        finally
        {
            Busy(-1);
        }
    }

    // While fonts are read, and their glyphs drawn: the spinner over the grid, for as long as any is.
    private int _busy;

    private void Busy(int by, string? what = null)
    {
        _busy = Math.Max(0, _busy + by);
        if (what is not null) LoadingText.Text = what;
        Loading.IsVisible = _busy > 0;
    }

    private async Task AddRead(string path, int face, string? characters)
    {
        (SourceFont? font, string error) = await FontTool.List(path, face, characters ?? "");
        if (font is null)
        {
            Say($"{Path.GetFileName(path)}: {error}", true);
            return;
        }
        LoadingText.Text = $"Drawing {font.Name}'s {font.Glyphs.Count} glyphs…";
        await Avalonia.Threading.Dispatcher.UIThread.InvokeAsync(() => { }, Avalonia.Threading.DispatcherPriority.Render);   // the words above seen before the drawing
        font.Tint = SolidColorBrush.Parse(Tints[_sources.Count % Tints.Length]);
        _sources.Add(font);
        // All of it, where no font before has a character.
        foreach (int code in font.Glyphs.Keys)
        {
            _taken.TryAdd(code, font);
        }
        Say($"{font.Name}: {font.Glyphs.Count} glyphs");
        FillViews();
        ShowCells();
        // A collection: each of its fonts, after the first.
        if (face == 0)
        {
            for (int next = 1; next < font.Faces; next++)
            {
                await Add(path, next, characters);
            }
        }
    }

    // An image font's characters, as the picture has them.
    public Func<string, Task<string?>>? CharactersAsked;   // for a test, instead of the dialog

    private async Task<string?> AskCharacters(string name)
    {
        if (CharactersAsked is not null)
        {
            return await CharactersAsked(name);
        }
        TextBox box = new() { Text = " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~", AcceptsReturn = false };
        Button ok = new() { Content = "Read it", Classes = { "accent" } };
        Button cancel = new() { Content = "Cancel" };
        Window ask = new()
        {
            Title = "An image font", Width = 620, Height = 230, CanResize = false, WindowStartupLocation = WindowStartupLocation.CenterOwner, Background = Background,
            Content = new StackPanel
            {
                Margin = new Avalonia.Thickness(20), Spacing = 12,
                Children =
                {
                    new TextBlock { Text = $"{name} is a picture of letters. Which characters are in it, in order, left to right and down? (They are cut where its gap colour is.)", TextWrapping = Avalonia.Media.TextWrapping.Wrap },
                    box,
                    new StackPanel { Orientation = Avalonia.Layout.Orientation.Horizontal, Spacing = 10, HorizontalAlignment = Avalonia.Layout.HorizontalAlignment.Right, Children = { cancel, ok } },
                },
            },
        };
        string? answer = null;
        ok.Click += (_, _) => { answer = box.Text; ask.Close(); };
        cancel.Click += (_, _) => ask.Close();
        await ask.ShowDialog(this);
        return string.IsNullOrEmpty(answer) ? null : answer;
    }

    private void Remove()
    {
        if (Sources.SelectedItem is not SourceFont font)
        {
            return;
        }
        _sources.Remove(font);
        foreach (int code in _taken.Where(t => t.Value == font).Select(t => t.Key).ToList())
        {
            _taken.Remove(code);
            // Another font may have it.
            if (_sources.FirstOrDefault(s => s.Glyphs.ContainsKey(code)) is { } other)
            {
                _taken[code] = other;
            }
        }
        foreach (int code in _copies.Where(c => c.Value.Font == font).Select(c => c.Key).ToList())
        {
            _copies.Remove(code);
        }
        FillViews();
        ShowCells();
    }

    // --- What is shown ---

    private void FillViews()
    {
        int chosen = Math.Max(0, View.SelectedIndex);
        List<string> views = ["What the font keeps", "All the fonts have"];
        // Only the blocks some font has something in.
        views.AddRange(_blocks.Where(b => _sources.Any(s => s.Glyphs.Keys.Any(c => c >= b.From && c <= b.To))).Select(b => b.Name));
        View.ItemsSource = views;
        View.SelectedIndex = Math.Min(chosen, views.Count - 1);
        SaveFont.IsEnabled = _sources.Count > 0;
        Empty.IsVisible = _sources.Count == 0;
    }

    private IEnumerable<int> Shown()
    {
        string view = View.SelectedItem as string ?? "";
        if (View.SelectedIndex <= 0)
        {
            return _taken.Keys.Concat(_copies.Keys).Concat(_edits.Keys).Distinct().Order();
        }
        if (View.SelectedIndex == 1)
        {
            return _sources.SelectMany(s => s.Glyphs.Keys).Distinct().Order();
        }
        Block? block = _blocks.FirstOrDefault(b => b.Name == view);
        return block is null ? [] : Enumerable.Range(block.From, block.To - block.From + 1);
    }

    private void ShowCells()
    {
        List<int> codes = Shown().ToList();
        _cells.Clear();
        foreach (int code in codes.Take(MostShown))
        {
            Cell cell = new() { Code = code };
            Refresh(cell);
            _cells.Add(cell);
        }
        // Each view from its top, once the squares are laid out.
        Avalonia.Threading.Dispatcher.UIThread.Post(() =>
        {
            if (_cells.Count > 0)
            {
                Cells.ScrollIntoView(_cells[0]);
            }
        }, Avalonia.Threading.DispatcherPriority.Background);
        Counted(codes.Count > MostShown ? $"the first {MostShown} of {codes.Count} shown" : "");
    }

    private void Counted(string more = "")
    {
        int kept = _taken.Keys.Concat(_copies.Keys).Concat(_edits.Keys).Distinct().Count();
        Count.Text = $"{kept} characters kept{(more.Length > 0 ? ", " + more : "")}";
    }

    // What a square shows: the glyph kept there, or the one that could be.
    private void Refresh(Cell cell)
    {
        if (_edits.TryGetValue(cell.Code, out (string Path, double Advance, PixelGlyph? Pixels) drawn))
        {
            cell.Source = _taken.GetValueOrDefault(cell.Code) ?? _sources.FirstOrDefault(s => s.Glyphs.ContainsKey(cell.Code)) ?? _sources.FirstOrDefault();
            cell.Glyph = new GlyphData { Code = cell.Code, Advance = drawn.Advance, PathText = drawn.Path, Pixels = drawn.Pixels };
            cell.CopyOf = -1;
            cell.Edited = true;
            cell.Kept = true;
            return;
        }
        cell.Edited = false;
        if (_copies.TryGetValue(cell.Code, out (SourceFont Font, int From) copy))
        {
            cell.Source = copy.Font;
            cell.Glyph = copy.Font.Glyphs.GetValueOrDefault(copy.From);
            cell.CopyOf = copy.From;
            cell.Kept = true;
            return;
        }
        cell.CopyOf = -1;
        SourceFont? font = _taken.GetValueOrDefault(cell.Code) ?? _sources.FirstOrDefault(s => s.Glyphs.ContainsKey(cell.Code));
        cell.Source = font;
        cell.Glyph = font?.Glyphs.GetValueOrDefault(cell.Code);
        cell.Kept = _taken.ContainsKey(cell.Code);
    }

    // --- Kerning ---

    // The pairs the fonts kern among the characters kept, each from the font that gives its left character, if it gives
    // the right one too: as cook font keeps them.
    private Dictionary<(int, int), double> KerningKept()
    {
        Dictionary<(int, int), double> pairs = [];
        foreach (SourceFont font in _sources)
        {
            foreach (((int left, int right), double amount) in font.Kerning)
            {
                if (_taken.GetValueOrDefault(left) == font && _taken.GetValueOrDefault(right) == font)
                {
                    pairs.TryAdd((left, right), amount);
                }
            }
        }
        return pairs;
    }

    public KerningWindow KerningEditor()
    {
        SourceFont? first = _sources.FirstOrDefault();
        return new KerningWindow(KerningKept(), _kerning, code => GlyphAt(code).Glyph, first?.Ascent ?? 0.8, first?.Descent ?? -0.2);
    }

    private async Task ShowKerning()
    {
        if (_sources.Count == 0)
        {
            Say("Add a font first.", true);
            return;
        }
        await KerningEditor().ShowDialog(this);
        Counted();
    }

    // The pairs changed here, for cook font --kerning: a line each of left, right and amount.
    public void WriteKerning(string file)
    {
        File.WriteAllLines(file, _kerning.Select(k => $"{k.Key.Item1} {k.Key.Item2} {k.Value.ToString("0.####", System.Globalization.CultureInfo.InvariantCulture)}"));
    }

    // --- Pixels, and effects on many glyphs ---

    private uint First => PixelGlyph.TryColour(ColourBox.Text, out uint c) ? c : 0xFFFFE45Cu;
    private uint Second => PixelGlyph.TryColour(ColourBox2.Text, out uint c) ? c : 0xFFF2652Au;
    private (double Top, double Bottom) _band;   // where a gradient over the line runs, among the glyphs it is on

    private void ShowColours()
    {
        Swatch.Background = new SolidColorBrush(Color.FromUInt32(First));
        Swatch2.Background = new SolidColorBrush(Color.FromUInt32(Second));
    }

    // The glyph the new font has at a code point, and the font it is from, or nothing.
    private (GlyphData? Glyph, SourceFont? Font) GlyphAt(int code)
    {
        if (_edits.TryGetValue(code, out (string Path, double Advance, PixelGlyph? Pixels) drawn))
        {
            return (new GlyphData { Code = code, Advance = drawn.Advance, PathText = drawn.Path, Pixels = drawn.Pixels }, _taken.GetValueOrDefault(code));
        }
        if (_copies.TryGetValue(code, out (SourceFont Font, int From) copy))
        {
            return (copy.Font.Glyphs.GetValueOrDefault(copy.From), copy.Font);
        }
        return _taken.TryGetValue(code, out SourceFont? font) ? (font.Glyphs.GetValueOrDefault(code), font) : (null, null);
    }

    // The glyphs chosen, or every glyph kept if none are.
    private List<int> Targets()
    {
        List<int> chosen = Chosen().Select(c => c.Code).ToList();
        return chosen.Count > 0 ? chosen : _taken.Keys.Concat(_copies.Keys).Concat(_edits.Keys).Distinct().Order().ToList();
    }

    // Each of the glyphs chosen (or kept) as pixels of the size asked, all of one size: a glyph already of pixels that
    // size is kept as it is, one of another size drawn again from its outline. Then an effect on them, if one is asked.
    private void Pixelate(Action<PixelGlyph>? effect)
    {
        List<int> codes = Targets();
        SourceFont? first = _sources.FirstOrDefault();
        if (codes.Count == 0 || first is null)
        {
            Status.Text = "Keep some glyphs first.";
            return;
        }
        // One size of pixel for the whole font, from its first font's line.
        double ascent = first.Ascent, descent = first.Descent;
        int rows = (int)(RowsBox.Value ?? 16);
        double pixel = (ascent - descent) / rows;
        Dictionary<int, (PixelGlyph Pixels, double Advance)> made = [];
        foreach (int code in codes)
        {
            (GlyphData? glyph, SourceFont? font) = GlyphAt(code);
            if (glyph is null)
            {
                continue;
            }
            PixelGlyph pixels = glyph.Pixels is { } had && Math.Abs(had.Pixel - pixel) < pixel * 0.01 ? had.Copy()
                : PixelGlyph.FromOutline(OutlineText.Parse(glyph.PathText), pixel, ascent, descent, glyph.Advance, 0xFFFFFFFFu, SoftBox.IsChecked == true, FitBox.IsChecked == true);
            made[code] = (pixels, glyph.Advance);
        }
        // A gradient goes from the top of the highest glyph to the bottom of the lowest above the baseline: every
        // letter has the same bands.
        _band = (made.Values.Select(m => m.Pixels.Top).DefaultIfEmpty(ascent).Max(), 0);
        foreach ((int code, (PixelGlyph pixels, double advance)) in made)
        {
            effect?.Invoke(pixels);
            _edits[code] = (pixels.ToPath(), advance, pixels);
        }
        foreach (Cell cell in _cells.Where(c => made.ContainsKey(c.Code)))
        {
            Refresh(cell);
        }
        Counted();
        Status.Text = $"{made.Count} glyphs as pixels {rows} high{(effect is null ? "" : ", with the effect")}";
    }

    private void Gradient(PixelGlyph g) => g.GradientBetween(First, Second, _band.Top, _band.Bottom, null);

    // --- Changing it ---

    private List<Cell> Chosen() => Cells.SelectedItems?.OfType<Cell>().ToList() ?? [];

    private void SetKept(IEnumerable<Cell> cells, bool keep)
    {
        foreach (Cell cell in cells.ToList())
        {
            if (keep && cell.Glyph is not null && cell.Source is not null && cell.CopyOf < 0)
            {
                _taken[cell.Code] = cell.Source;
            }
            else if (!keep)
            {
                _taken.Remove(cell.Code);
                _copies.Remove(cell.Code);
                _edits.Remove(cell.Code);
            }
            Refresh(cell);
        }
        Counted();
    }

    // All that the view has, not only the squares there is room to show.
    private void SetAllKept(bool keep)
    {
        foreach (int code in Shown().ToList())
        {
            if (!keep)
            {
                _taken.Remove(code);
                _copies.Remove(code);
                _edits.Remove(code);
            }
            else if (!_taken.ContainsKey(code) && !_copies.ContainsKey(code) && _sources.FirstOrDefault(s => s.Glyphs.ContainsKey(code)) is { } font)
            {
                _taken[code] = font;
            }
        }
        foreach (Cell cell in _cells)
        {
            Refresh(cell);
        }
        Counted();
    }

    private void Copy()
    {
        if (Cells.SelectedItem is Cell { Glyph: not null, Source: not null } cell)
        {
            _clipboard = (cell.Source, cell.CopyOf >= 0 ? cell.CopyOf : cell.Code);
            Say($"U+{_clipboard.Value.From:X4} copied: choose where it goes and paste");
        }
    }

    private void Paste()
    {
        if (_clipboard is not { } clip)
        {
            Say("Copy a glyph first", true);
            return;
        }
        foreach (Cell cell in Chosen())
        {
            if (cell.Code == clip.From && clip.Font == _taken.GetValueOrDefault(cell.Code))
            {
                continue;
            }
            _copies[cell.Code] = clip;
            _taken.Remove(cell.Code);
            Refresh(cell);
        }
        Counted();
    }

    private void FillFromMenu()
    {
        Cell? cell = Cells.SelectedItem as Cell;
        List<MenuItem> items = [];
        foreach (SourceFont font in _sources.Where(s => cell is not null && s.Glyphs.ContainsKey(cell.Code)))
        {
            MenuItem item = new() { Header = font.Name, Icon = new Avalonia.Controls.Shapes.Ellipse { Width = 8, Height = 8, Fill = font.Tint } };
            item.Click += (_, _) =>
            {
                foreach (Cell c in Chosen().Where(c => font.Glyphs.ContainsKey(c.Code)))
                {
                    _copies.Remove(c.Code);
                    _taken[c.Code] = font;
                    Refresh(c);
                }
                Counted();
            };
            items.Add(item);
        }
        MenuFrom.ItemsSource = items;
        MenuFrom.IsEnabled = items.Count > 0;
        MenuPaste.IsEnabled = _clipboard is not null;
    }

    private void Key(KeyEventArgs e)
    {
        bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control) || e.KeyModifiers.HasFlag(KeyModifiers.Meta);
        if (e.Key == Avalonia.Input.Key.Delete || e.Key == Avalonia.Input.Key.Back)
        {
            SetKept(Chosen(), false);
        }
        else if (e.Key == Avalonia.Input.Key.Enter || e.Key == Avalonia.Input.Key.Insert)
        {
            SetKept(Chosen(), true);
        }
        else if (control && e.Key == Avalonia.Input.Key.C)
        {
            Copy();
        }
        else if (control && e.Key == Avalonia.Input.Key.V)
        {
            Paste();
        }
        else
        {
            return;
        }
        e.Handled = true;
    }

    private async Task OnlyTextOf()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A text whose characters are kept, and no others",
            FileTypeFilter = [new FilePickerFileType("Text") { Patterns = ["*.txt", "*.json", "*.csv", "*.as", "*.md"] }, FilePickerFileTypes.All],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is not { } path)
        {
            return;
        }
        string text = await File.ReadAllTextAsync(path);
        HashSet<int> wanted = [' '];
        for (int i = 0; i < text.Length; i += char.IsSurrogatePair(text, i) ? 2 : 1)
        {
            wanted.Add(char.ConvertToUtf32(text, i) is var c && c >= 32 ? c : ' ');
        }
        foreach (int code in _taken.Keys.Where(c => !wanted.Contains(c)).ToList())
        {
            _taken.Remove(code);
        }
        foreach (int code in wanted.Where(c => !_taken.ContainsKey(c) && !_copies.ContainsKey(c)))
        {
            if (_sources.FirstOrDefault(s => s.Glyphs.ContainsKey(code)) is { } font)
            {
                _taken[code] = font;
            }
        }
        int missing = wanted.Count(c => !_taken.ContainsKey(c) && !_copies.ContainsKey(c));
        Say($"The characters of {Path.GetFileName(path)} are kept{(missing > 0 ? $"; {missing} of them no font has" : "")}", missing > 0);
        View.SelectedIndex = 0;
        ShowCells();
    }

    // Its outline or its pixels, changed by hand.
    private async Task EditChosen()
    {
        if (Cells.SelectedItem is not Cell cell)
        {
            return;
        }
        bool edited = _edits.TryGetValue(cell.Code, out (string Path, double Advance, PixelGlyph? Pixels) drawn);
        SourceFont? font = cell.Source ?? _sources.FirstOrDefault();
        double pixel = font?.Pixel > 0 ? font.Pixel : _sources.Select(s => s.Pixel).FirstOrDefault(p => p > 0);
        GlyphEditor editor = new(cell.Code, edited ? drawn.Path : cell.Glyph?.PathText ?? "", edited ? drawn.Advance : cell.Glyph?.Advance ?? 0.5,
                                 font?.Ascent ?? 0.8, font?.Descent ?? -0.2, edited, edited ? drawn.Pixels : cell.Glyph?.Pixels, pixel);
        if (!await editor.ShowDialog<bool>(this))
        {
            return;
        }
        if (editor.Reverted)
        {
            _edits.Remove(cell.Code);
        }
        else if (editor.ResultPath is { } path)
        {
            _edits[cell.Code] = (path, editor.ResultAdvance, editor.ResultPixels);
        }
        Refresh(cell);
        Counted();
    }

    // The glyphs drawn here, for cook font --edits: a line each of code point, advance and outline, or of code point,
    // advance and pixels.
    public void WriteEdits(string file)
    {
        File.WriteAllLines(file, _edits.Select(e => $"{e.Key} {e.Value.Advance.ToString("0.####", System.Globalization.CultureInfo.InvariantCulture)} " +
                                                   (e.Value.Pixels is { } p ? "bitmap " + p.Write() : e.Value.Path)));
    }

    // --- Making it ---

    // What cook font is asked: each font with the code points taken from it, the copies, and what is left out after.
    public List<string> Arguments(string to, string? edits = null, string? kerning = null)
    {
        List<string> args = ["font", "-q"];
        HashSet<int> given = [];
        HashSet<int> onlyForCopies = [];
        foreach (SourceFont font in _sources)
        {
            List<int> codes = _taken.Where(t => t.Value == font).Select(t => t.Key).ToList();
            foreach ((SourceFont from, int code) in _copies.Values)
            {
                if (from == font && !_taken.ContainsKey(code) && !codes.Contains(code))
                {
                    codes.Add(code);
                    onlyForCopies.Add(code);
                }
            }
            codes.RemoveAll(c => given.Contains(c));
            if (codes.Count == 0)
            {
                continue;
            }
            given.UnionWith(codes);
            if (font.Face > 0)
            {
                args.AddRange(["--face", font.Face.ToString()]);
            }
            if (font.Characters.Length > 0)
            {
                args.AddRange(["--glyphs", font.Characters]);
            }
            args.AddRange(["--codes", FontTool.Ranges(codes), font.Path]);
        }
        foreach ((int code, (SourceFont _, int from)) in _copies)
        {
            args.AddRange(["--copy", $"{from}={code}"]);
        }
        foreach (int code in onlyForCopies.Where(c => !_copies.ContainsKey(c)))
        {
            args.AddRange(["--skip", code.ToString()]);
        }
        int bitmap = Bitmaps[Math.Clamp(Kind.SelectedIndex, 0, Bitmaps.Length - 1)];
        if (bitmap > 0)
        {
            args.AddRange(["--bitmap", bitmap.ToString()]);
        }
        if (Lines.IsChecked == true)
        {
            args.Add("--lines");
        }
        if (edits is not null && _edits.Count > 0)
        {
            args.AddRange(["--edits", edits]);
        }
        if (kerning is not null && _kerning.Count > 0)
        {
            args.AddRange(["--kerning", kerning]);
        }
        if ((FontName.Text ?? "").Trim() is { Length: > 0 } name)
        {
            args.AddRange(["--name", name, "--family", name]);
        }
        args.Add(to);
        return args;
    }

    private async Task Make()
    {
        if (_taken.Count == 0 && _copies.Count == 0 && _edits.Count == 0)
        {
            Say("Nothing is kept", true);
            return;
        }
        IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "The font to make",
            DefaultExtension = "sfn",
            SuggestedFileName = (FontName.Text is { Length: > 0 } n ? n : _sources[0].Name).ToLowerInvariant().Replace(' ', '-') + ".sfn",
            FileTypeChoices = [new FilePickerFileType("SSFN font") { Patterns = ["*.sfn"] }],
        });
        if (file?.TryGetLocalPath() is not { } path)
        {
            return;
        }
        SaveFont.IsEnabled = false;
        Say("Making it…");
        string edits = Path.GetTempFileName(), kerning = Path.GetTempFileName();
        WriteEdits(edits);
        WriteKerning(kerning);
        (int code, _, string error) = await FontTool.Run(Arguments(path, edits, kerning));
        File.Delete(edits);
        File.Delete(kerning);
        SaveFont.IsEnabled = true;
        if (code != 0)
        {
            Say(error.Length > 0 ? error.Split('\n')[0] : $"cook font ended with {code}", true);
            return;
        }
        (int _, string info, string _) = await FontTool.Run(["font", "--info", path]);
        string[] lines = info.Split('\n', StringSplitOptions.RemoveEmptyEntries);
        Say($"{Path.GetFileName(path)}: {lines.FirstOrDefault(l => l.Contains("characters"))?.Trim()}, {new FileInfo(path).Length / 1024 + 1} KB");
    }

    private void Say(string text, bool wrong = false)
    {
        Status.Text = text;
        Status.Foreground = SolidColorBrush.Parse(wrong ? "#F0625D" : "#E8ECF5");
    }
}
