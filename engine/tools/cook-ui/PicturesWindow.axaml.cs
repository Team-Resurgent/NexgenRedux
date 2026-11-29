using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Platform.Storage;
using Avalonia.VisualTree;

namespace NexgenCook;

// Pictures made ready for a game. The sheet, the atlas and the colours are cook picture's own work, shown as it makes
// them; the pixels are drawn here, with the pixel editor fonts use.
public partial class PicturesWindow : Window
{
    private readonly List<string> _frames = [];
    private string? _colourSource, _palette;
    private readonly string _folder = Path.Combine(Path.GetTempPath(), "nexgen-cook-pictures");
    private int _made;
    private CancellationTokenSource? _making;
    private readonly List<(uint[] Data, int W, int H)> _undo = [], _redo = [];   // each step with its size: a turn changes it
    private string _pixelsName = "picture";

    private static readonly FilePickerFileType PictureFiles = new("Pictures") { Patterns = ["*.png", "*.jpg", "*.jpeg", "*.tga", "*.bmp", "*.gif"] };

    public PicturesWindow()
    {
        InitializeComponent();
        Directory.CreateDirectory(_folder);
        AddFrames.Click += async (_, _) => await AddPictures();
        AddFolder.Click += async (_, _) => await AddAFolder();
        RemoveFrame.Click += (_, _) =>
        {
            foreach (string f in Frames.SelectedItems?.Cast<string>().ToList() ?? [])
            {
                _frames.RemoveAll(p => Path.GetFileName(p) == f);
            }
            FramesChanged();
        };
        ClearFrames.Click += (_, _) => { _frames.Clear(); FramesChanged(); };
        OpenAtlas.Click += async (_, _) => await OpenAnAtlas();
        AsSheet.IsCheckedChanged += (_, _) => { Gap.Value = AsAtlas.IsChecked == true ? 2 : 0; Repack(); };
        Columns.ValueChanged += (_, _) => Repack();
        Gap.ValueChanged += (_, _) => Repack();
        Trim.IsCheckedChanged += (_, _) => Repack();
        FramesChanged();   // the list, empty, says so; and what columns and gap mean, from the start

        OpenForColours.Click += async (_, _) =>
        {
            if (await Pick("A picture to bring to fewer colours") is { } p)
            {
                _colourSource = p;
                Before.Source = Load(p);
                Recolour();
            }
        };
        ColourCount.ValueChanged += (_, _) => { ColourCountText.Text = ((int)ColourCount.Value).ToString(); Recolour(); };
        Dither.IsCheckedChanged += (_, _) => Recolour();
        // Colours from the picture itself, as few as said; or from a palette, made and changed here.
        ColourFrom.SelectionChanged += async (_, _) =>
        {
            bool palette = ColourFrom.SelectedIndex == 1;
            CountPanel.IsVisible = !palette;
            PalettePanel.IsVisible = palette;
            if (palette && _colours.Count == 0 && _colourSource is not null) await PaletteFromThisPicture();
            PaletteChanged();
        };
        PaletteFromThis.Click += async (_, _) => await PaletteFromThisPicture();
        PaletteFromPicture.Click += async (_, _) =>
        {
            if (await Pick("A picture whose colours are the palette") is not { } p || Load(p) is not { } bitmap) return;
            List<uint> found = Distinct(PixelGlyph.Read(bitmap).Pixels);
            if (found.Count > 256)
            {
                Status.Text = $"{Path.GetFileName(p)} has {found.Count} colours: a palette has 256 at most";
                return;
            }
            _colours.Clear();
            _colours.AddRange(found);
            _swatch = _colours.Count > 0 ? 0 : -1;
            PaletteChanged();
        };
        PaletteAdd.Click += (_, _) =>
        {
            if (_colours.Count >= 256) return;
            _colours.Insert(_swatch + 1, _swatch >= 0 ? _colours[_swatch] : 0xFFFFFFFF);
            _swatch++;
            PaletteChanged();
            PaletteHex.Focus();
            PaletteHex.SelectAll();
        };
        PaletteRemove.Click += (_, _) => RemoveSwatch();
        PaletteHex.KeyDown += (_, e) => { if (e.Key == Key.Enter) TakeHex(); };
        // The wheels: each colour as it is moved, the hex beside them in step.
        PaletteWheel.ColorChanged += (_, e) =>
        {
            if (_wheeling || _swatch < 0 || _swatch >= _colours.Count) return;
            uint c = e.NewColor.ToUInt32() | 0xFF000000;
            if (c == _colours[_swatch]) return;
            _colours[_swatch] = c;
            PaletteChanged();
        };
        PxWheel.ColorChanged += (_, e) =>
        {
            if (_wheeling) return;
            PxColour.Text = $"#{e.NewColor.ToUInt32():X8}";
        };
        PaletteHex.LostFocus += (_, _) => TakeHex();
        PaletteSave.Click += async (_, _) =>
        {
            if (_colours.Count == 0) return;
            IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
            {
                Title = "Save the palette", DefaultExtension = "png", SuggestedFileName = "palette.png",
                FileTypeChoices = [new FilePickerFileType("PNG picture") { Patterns = ["*.png"] }],
            });
            if (file?.TryGetLocalPath() is not { } path) return;
            WritePng([.. _colours], _colours.Count, 1, 1, path);
            Status.Text = $"Saved {Path.GetFileName(path)}: {_colours.Count} colours, a pixel each";
        };
        AddHandler(KeyDownEvent, (_, e) =>
        {
            if (PalettePanel.IsVisible && e.Key == Key.Delete && e.Source is not TextBox) { RemoveSwatch(); e.Handled = true; }
        }, Avalonia.Interactivity.RoutingStrategies.Tunnel);

        OpenForPixels.Click += async (_, _) =>
        {
            if (await Pick("A picture to draw on") is { } p)
            {
                OpenPixels(p);
            }
        };
        NewPicture.Click += (_, _) => StartPixels(new uint[(int)NewWidth.Value! * (int)NewHeight.Value!], (int)NewWidth.Value!, (int)NewHeight.Value!, "picture");
        // The tools: one at a time, by its button or its letter.
        foreach ((ToggleButton b, PixelView.Tool t, Key k) in Tools)
        {
            b.Click += (_, _) => UseTool(t);
        }
        AddHandler(KeyDownEvent, (_, e) =>
        {
            if (Tabs.SelectedIndex != 2 || e.Source is TextBox || (e.Source as Control)?.FindAncestorOfType<NumericUpDown>() is not null) return;
            bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control);
            if (control && e.Key == Key.Z) { Step(_undo, _redo); e.Handled = true; return; }
            if (control && e.Key == Key.Y) { Step(_redo, _undo); e.Handled = true; return; }
            if (control) return;
            foreach ((ToggleButton _, PixelView.Tool t, Key k) in Tools)
            {
                if (e.Key == k)
                {
                    UseTool(t);
                    e.Handled = true;
                }
            }
        }, Avalonia.Interactivity.RoutingStrategies.Tunnel);
        Paint.AddHandler(PointerReleasedEvent, (_, _) => ShowPictureColours(), Avalonia.Interactivity.RoutingStrategies.Bubble, handledEventsToo: true);
        PxColour.TextChanged += (_, _) =>
        {
            if (PixelGlyph.TryColour(PxColour.Text, out uint c))
            {
                Paint.Colour = c;
                if (PxWheel.Color.ToUInt32() != c)
                {
                    _wheeling = true;
                    PxWheel.Color = Avalonia.Media.Color.FromUInt32(c);
                    _wheeling = false;
                }
            }
        };
        Paint.Picked += c => { PxColour.Text = $"#{c:X8}"; UseTool(PixelView.Tool.Pen); };
        Paint.Changing += () =>
        {
            _undo.Add(AsItIs());
            _redo.Clear();
        };
        PxUndo.Click += (_, _) => Step(_undo, _redo);
        PxRedo.Click += (_, _) => Step(_redo, _undo);
        PxFlip.Click += (_, _) => { Remember(); Paint.Pixels.Flip(true); Paint.InvalidateVisual(); };
        PxFlipV.Click += (_, _) => { Remember(); Paint.Pixels.Flip(false); Paint.InvalidateVisual(); };
        PxTurnLeft.Click += (_, _) => Turn(false);
        PxTurnRight.Click += (_, _) => Turn(true);
        PxOutline.Click += (_, _) => { Remember(); Paint.Pixels.Outline(Paint.Colour, Paint.Chosen); FitPixels(); };

        Tabs.SelectionChanged += (_, _) => SaveTimes.IsEnabled = Tabs.SelectedIndex != 0;
        SaveIt.Click += async (_, _) => await Save();
        AddHandler(DragDrop.DropEvent, (_, e) =>
        {
            foreach (string p in e.DataTransfer.TryGetFiles()?.Select(f => f.TryGetLocalPath()).OfType<string>() ?? [])
            {
                if (Directory.Exists(p))
                {
                    _frames.AddRange(PicturesIn(p));
                }
                else if (IsPicture(p))
                {
                    _frames.Add(p);
                }
            }
            Tabs.SelectedIndex = 0;
            FramesChanged();
        });
        Closed += (_, _) =>
        {
            try
            {
                Directory.Delete(_folder, true);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                // Still shown: the next time.
            }
        };
        StartPixels(new uint[32 * 32], 32, 32, "picture");
        SaveTimes.IsEnabled = false;
        Status.Text = "";
    }

    private static bool IsPicture(string p) => Path.GetExtension(p).ToLowerInvariant() is ".png" or ".jpg" or ".jpeg" or ".tga" or ".bmp" or ".gif";

    private static IEnumerable<string> PicturesIn(string folder) => Directory.GetFiles(folder).Where(IsPicture).Order(StringComparer.OrdinalIgnoreCase);

    private static Bitmap? Load(string path)
    {
        try
        {
            using FileStream s = File.OpenRead(path);
            return new Bitmap(s);
        }
        catch (Exception e) when (e is IOException or ArgumentException or NotSupportedException or InvalidOperationException)
        {
            return null;
        }
    }

    private async Task<string?> Pick(string title)
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = title, FileTypeFilter = [PictureFiles] });
        return files.FirstOrDefault()?.TryGetLocalPath();
    }

    private async Task AddPictures()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = "Pictures to put in", AllowMultiple = true, FileTypeFilter = [PictureFiles] });
        _frames.AddRange(files.Select(f => f.TryGetLocalPath()).OfType<string>());
        FramesChanged();
    }

    private async Task AddAFolder()
    {
        IReadOnlyList<IStorageFolder> folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions { Title = "A folder of pictures" });
        if (folders.FirstOrDefault()?.TryGetLocalPath() is { } folder)
        {
            _frames.AddRange(PicturesIn(folder));
            FramesChanged();
        }
    }

    // An atlas cook made, its pictures cut out again by its .json: each as big as it was, its trimmed edges clear, named
    // as it was, so that more can be added and the atlas made again, drawn by the same names.
    private async Task OpenAnAtlas()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "An atlas, or its .json",
            FileTypeFilter = [new FilePickerFileType("Atlas") { Patterns = ["*.png", "*.json"] }],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is { } picked) await OpenAtlasFile(picked);
    }

    private async Task OpenAtlasFile(string picked)
    {
        string json = Path.ChangeExtension(picked, ".json");
        if (!File.Exists(json))
        {
            Status.Text = $"{Path.GetFileName(json)} isn't beside it: an atlas cook made has one, saying where each picture is";
            return;
        }
        try
        {
            using var d = System.Text.Json.JsonDocument.Parse(await File.ReadAllTextAsync(json));
            string image = Path.Combine(Path.GetDirectoryName(json)!, d.RootElement.GetProperty("image").GetString() ?? "");
            if (Load(image) is not { } bitmap)
            {
                Status.Text = $"Can't read {Path.GetFileName(image)}, the atlas its .json names";
                return;
            }
            (uint[] atlas, int aw, int ah) = PixelGlyph.Read(bitmap);
            string into = Path.Combine(_folder, "atlas-" + _made++);
            Directory.CreateDirectory(into);
            int count = 0;
            foreach (var p in d.RootElement.GetProperty("pictures").EnumerateObject())
            {
                int[] v = p.Value.EnumerateArray().Select(e => e.GetInt32()).ToArray();
                if (v.Length < 8) continue;
                (int x, int y, int w, int h, int ox, int oy, int pw, int ph) = (v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
                if (pw <= 0 || ph <= 0 || x + w > aw || y + h > ah) continue;
                uint[] picture = new uint[pw * ph];
                for (int r = 0; r < h && oy + r < ph; r++)
                    for (int c = 0; c < w && ox + c < pw; c++)
                        picture[(oy + r) * pw + ox + c] = atlas[(y + r) * aw + x + c];
                string path = Path.Combine(into, p.Name + ".png");
                WritePng(picture, pw, ph, 1, path);
                // One of the same name already here is this one now.
                _frames.RemoveAll(f => Path.GetFileNameWithoutExtension(f) == p.Name);
                _frames.Add(path);
                count++;
            }
            AsAtlas.IsChecked = true;
            FramesChanged();
            Status.Text = $"{count} pictures from {Path.GetFileName(image)}: add more, and save it again";
        }
        catch (Exception e) when (e is System.Text.Json.JsonException or KeyNotFoundException or InvalidOperationException or IOException)
        {
            Status.Text = $"{Path.GetFileName(json)} isn't an atlas's .json as cook writes it";
        }
    }

    private void FramesChanged()
    {
        Frames.ItemsSource = _frames.Select(Path.GetFileName).ToList();
        FramesEmpty.IsVisible = _frames.Count == 0;
        RemoveFrame.IsEnabled = ClearFrames.IsEnabled = _frames.Count > 0;
        Repack();
    }

    private string Temp(string ending = ".png") => Path.Combine(_folder, $"{_made++ % 16}{ending}");

    // cook picture makes it, a little after the last change.
    private async Task<(int Code, string Output, string Error)?> Cook(List<string> arguments)
    {
        _making?.Cancel();
        CancellationTokenSource making = _making = new CancellationTokenSource();
        try
        {
            await Task.Delay(120, making.Token);
        }
        catch (TaskCanceledException)
        {
            return null;
        }
        var result = await FontTool.Run(arguments);
        return making.IsCancellationRequested ? null : result;
    }

    private List<string> PackArguments(string to)
    {
        bool atlas = AsAtlas.IsChecked == true;
        List<string> a = ["picture", atlas ? "atlas" : "sheet", to, .. _frames];
        if (!atlas && (int)(Columns.Value ?? 0) > 0)
        {
            a.AddRange(["--columns", ((int)Columns.Value!).ToString()]);
        }
        a.AddRange(["--gap", ((int)(Gap.Value ?? 0)).ToString()]);
        if (Trim.IsChecked == true)
        {
            a.Add("--trim");
        }
        return a;
    }

    private async void Repack()
    {
        bool sheet = AsSheet.IsChecked == true;
        Columns.IsVisible = ColumnsLabel.IsVisible = sheet;
        PackHint.Text = sheet
            ? "A sheet: every frame as big as the biggest, in rows. Columns is how many frames across a row; 0, as square as it can be. Gap is clear pixels between frames."
            : "An atlas: pictures of any size packed close, by size, so there are no columns. Gap is pixels between them, filled with each one's edge so that drawn smaller it doesn't take in its neighbours.";
        if (_frames.Count == 0)
        {
            PackPreview.Source = null;
            PackAbout.Text = "Add pictures, or drop them here.";
            return;
        }
        string to = Temp();
        if (await Cook(PackArguments(to)) is not { } r)
        {
            return;
        }
        if (r.Code != 0)
        {
            PackAbout.Text = r.Error.Trim();
            return;
        }
        PackPreview.Source = Load(to);
        // What cook said, without where it wrote it.
        string said = r.Output.Trim();
        said = said.Contains(".png: ") ? said[(said.IndexOf(".png: ", StringComparison.Ordinal) + 6)..] : said;
        int json = said.IndexOf("where each is in ", StringComparison.Ordinal);
        PackAbout.Text = json >= 0 ? said[..json] + "where each is in a .json beside it, of the same name" : said;
    }

    // --- The palette ---

    private readonly List<uint> _colours = [];   // ARGB, opaque
    private bool _wheeling;                      // a wheel being set to show a colour, not a colour chosen on it
    private int _swatch = -1;                    // the one chosen

    private static List<uint> Distinct(uint[] pixels) => pixels.Where(c => c >> 24 != 0).Select(c => c | 0xFF000000).Distinct().ToList();

    private async Task PaletteFromThisPicture()
    {
        if (_colourSource is null)
        {
            Status.Text = "Open a picture first: Picture…";
            return;
        }
        string to = Temp();
        if (await Cook(["picture", "colours", _colourSource, to, "--colours", ((int)ColourCount.Value).ToString()]) is not { Code: 0 } || Load(to) is not { } bitmap) return;
        _colours.Clear();
        _colours.AddRange(Distinct(PixelGlyph.Read(bitmap).Pixels).OrderBy(c => Brightness(c)));
        _swatch = _colours.Count > 0 ? 0 : -1;
        PaletteChanged();
    }

    static double Brightness(uint c) => 0.3 * (c >> 16 & 255) + 0.59 * (c >> 8 & 255) + 0.11 * (c & 255);

    private void RemoveSwatch()
    {
        if (_swatch < 0 || _swatch >= _colours.Count || _colours.Count <= 1) return;
        _colours.RemoveAt(_swatch);
        _swatch = Math.Min(_swatch, _colours.Count - 1);
        PaletteChanged();
    }

    private void TakeHex()
    {
        if (_swatch < 0 || _swatch >= _colours.Count || !PixelGlyph.TryColour(PaletteHex.Text, out uint c)) return;
        c |= 0xFF000000;
        if (c == _colours[_swatch]) return;
        _colours[_swatch] = c;
        PaletteChanged();
    }

    // The swatches shown again, the palette written for cook, and the picture brought down to it.
    private void PaletteChanged()
    {
        PaletteSwatches.Children.Clear();
        for (int i = 0; i < _colours.Count; i++)
        {
            int at = i;
            var swatch = new Button
            {
                Width = 30, Height = 30, Padding = new Thickness(0), Margin = new Thickness(0, 0, 4, 4),
                Background = new Avalonia.Media.SolidColorBrush(Avalonia.Media.Color.FromUInt32(_colours[i])),
                BorderBrush = Avalonia.Media.Brush.Parse(i == _swatch ? "#FFFFFF" : "#3A4560"),
                BorderThickness = new Thickness(i == _swatch ? 3 : 1),
            };
            ToolTip.SetTip(swatch, $"#{_colours[i] & 0xFFFFFF:X6}");
            swatch.Click += (_, _) => { _swatch = at; PaletteChanged(); };
            PaletteSwatches.Children.Add(swatch);
        }
        PaletteHex.Text = _swatch >= 0 && _swatch < _colours.Count ? $"#{_colours[_swatch] & 0xFFFFFF:X6}" : "";
        PaletteWheel.IsEnabled = _swatch >= 0 && _swatch < _colours.Count;
        if (PaletteWheel.IsEnabled && PaletteWheel.Color.ToUInt32() != _colours[_swatch])
        {
            _wheeling = true;
            PaletteWheel.Color = Avalonia.Media.Color.FromUInt32(_colours[_swatch]);
            _wheeling = false;
        }
        PaletteSays.Text = _colours.Count == 0 ? "No colours yet: start from this picture's best, or from a picture" : $"{_colours.Count} colour{(_colours.Count == 1 ? "" : "s")}; click one to change it";
        PaletteRemove.IsEnabled = _colours.Count > 1 && _swatch >= 0;
        if (ColourFrom.SelectedIndex == 1 && _colours.Count > 0)
        {
            _palette = Temp();
            WritePng([.. _colours], _colours.Count, 1, 1, _palette);
        }
        else
        {
            _palette = null;
        }
        Recolour();
    }

    private async void Recolour()
    {
        if (_colourSource is null)
        {
            return;
        }
        string to = Temp();
        List<string> a = ["picture", "colours", _colourSource, to, "--colours", ((int)ColourCount.Value).ToString()];
        if (Dither.IsChecked == true) a.Add("--dither");
        if (_palette is not null) a.AddRange(["--palette", _palette]);
        if (await Cook(a) is not { } r)
        {
            return;
        }
        Status.Text = r.Code == 0 ? r.Output.Trim()[(r.Output.Trim().LastIndexOf(": ", StringComparison.Ordinal) + 2)..] : r.Error.Trim();
        if (r.Code == 0)
        {
            After.Source = Load(to);
        }
    }

    private void OpenPixels(string path)
    {
        if (Load(path) is not { } bitmap)
        {
            Status.Text = "That isn't a picture that can be read";
            return;
        }
        if (bitmap.PixelSize.Width > 256 || bitmap.PixelSize.Height > 256)
        {
            Status.Text = "Up to 256 pixels a side: bring it down first";
            return;
        }
        (uint[] pixels, int w, int h) = PixelGlyph.Read(bitmap);
        StartPixels(pixels, w, h, Path.GetFileNameWithoutExtension(path));
    }

    private void StartPixels(uint[] pixels, int w, int h, string name)
    {
        double pixel = 1.0 / Math.Max(w, h);
        Paint.Pixels = new PixelGlyph(w, h, 0, h * pixel, pixel) { Data = pixels };
        _pixelsName = name;
        _undo.Clear();
        _redo.Clear();
        FitPixels();
        Status.Text = $"{w} by {h}";
    }

    // The view's frame of the picture: its top at the top, its width the advance.
    private void Turn(bool right)
    {
        Remember();
        Paint.Pixels = Paint.Pixels.Rotated(right);
        FitPixels();
        Status.Text = $"{Paint.Pixels.Width} by {Paint.Pixels.Height}";
    }

    private (ToggleButton Button, PixelView.Tool Tool, Key Key)[] Tools =>
    [
        (PxPen, PixelView.Tool.Pen, Key.P), (PxEraser, PixelView.Tool.Eraser, Key.E), (PxFill, PixelView.Tool.Fill, Key.F),
        (PxPick, PixelView.Tool.Pick, Key.I), (PxWand, PixelView.Tool.Wand, Key.W), (PxBox, PixelView.Tool.Box, Key.B),
    ];

    private void UseTool(PixelView.Tool tool)
    {
        Paint.Using = tool;
        foreach ((ToggleButton b, PixelView.Tool t, Key _) in Tools) b.IsChecked = t == tool;
    }

    // The colours the picture has, as swatches to draw with: the most used first.
    private void ShowPictureColours()
    {
        PxPalette.Children.Clear();
        foreach (uint c in Paint.Pixels.Data.Where(c => c >> 24 != 0).GroupBy(c => c).OrderByDescending(g => g.Count()).Select(g => g.Key).Take(40))
        {
            var swatch = new Button
            {
                Width = 24, Height = 24, Padding = new Thickness(0), Margin = new Thickness(0, 0, 4, 4),
                Background = new Avalonia.Media.SolidColorBrush(Avalonia.Media.Color.FromUInt32(c)),
                BorderBrush = Avalonia.Media.Brush.Parse(c == Paint.Colour ? "#FFFFFF" : "#3A4560"), BorderThickness = new Thickness(c == Paint.Colour ? 2 : 1),
            };
            ToolTip.SetTip(swatch, $"#{c:X8}");
            swatch.Click += (_, _) => { PxColour.Text = $"#{c:X8}"; ShowPictureColours(); };
            PxPalette.Children.Add(swatch);
        }
        if (PxPalette.Children.Count == 0)
            PxPalette.Children.Add(new TextBlock { Text = "None drawn yet", Classes = { "label" } });
    }

    private void FitPixels()
    {
        ShowPictureColours();
        PixelGlyph g = Paint.Pixels;
        Paint.Ascent = g.Top;
        Paint.Descent = g.Top - g.Height * g.Pixel;
        Paint.Advance = g.Width * g.Pixel;
        Paint.InvalidateVisual();
    }

    private void Remember()
    {
        _undo.Add(AsItIs());
        _redo.Clear();
    }

    private (uint[] Data, int W, int H) AsItIs() => ((uint[])Paint.Pixels.Data.Clone(), Paint.Pixels.Width, Paint.Pixels.Height);

    private void Step(List<(uint[] Data, int W, int H)> from, List<(uint[] Data, int W, int H)> to)
    {
        if (from.Count == 0)
        {
            return;
        }
        to.Add(AsItIs());
        (uint[] back, int w, int h) = from[^1];
        from.RemoveAt(from.Count - 1);
        PixelGlyph g = Paint.Pixels;
        if (w != g.Width || h != g.Height)
        {
            Paint.Pixels = new PixelGlyph(w, h, g.Left, h * g.Pixel, g.Pixel) { Data = back };   // turned, or outlined bigger
        }
        else
        {
            g.Data = back;
        }
        FitPixels();
    }

    private static void WritePng(uint[] pixels, int w, int h, int times, string path)
    {
        using WriteableBitmap b = new(new PixelSize(w * times, h * times), new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Unpremul);
        using (ILockedFramebuffer frame = b.Lock())
        {
            int[] row = new int[w * times];
            for (int y = 0; y < h * times; y++)
            {
                for (int x = 0; x < w * times; x++)
                {
                    row[x] = (int)pixels[y / times * w + x / times];
                }
                Marshal.Copy(row, 0, frame.Address + y * frame.RowBytes, row.Length);
            }
        }
        b.Save(path, new PngBitmapEncoderOptions());
    }

    private async Task Save()
    {
        int tab = Tabs.SelectedIndex;
        bool atlas = AsAtlas.IsChecked == true;
        string suggested = tab == 0 ? (atlas ? "atlas.png" : "sheet.png") : tab == 1 ? Path.GetFileNameWithoutExtension(_colourSource ?? "picture") + "-colours.png" : _pixelsName + ".png";
        if (tab == 0 && _frames.Count == 0 || tab == 1 && _colourSource is null)
        {
            Status.Text = "There is nothing to save yet";
            return;
        }
        IStorageFile? file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "Save the picture",
            DefaultExtension = "png",
            SuggestedFileName = suggested,
            FileTypeChoices = [new FilePickerFileType("PNG picture") { Patterns = ["*.png"] }],
        });
        if (file?.TryGetLocalPath() is not { } path)
        {
            return;
        }
        int times = (int)(SaveTimes.Value ?? 1);
        if (tab == 2)
        {
            PixelGlyph g = Paint.Pixels;
            WritePng(g.Data, g.Width, g.Height, times, path);
            Status.Text = $"Saved {Path.GetFileName(path)}, {g.Width * times} by {g.Height * times}";
            return;
        }
        List<string> a = tab == 0 ? PackArguments(path) : ["picture", "colours", _colourSource!, path, "--colours", ((int)ColourCount.Value).ToString()];
        if (tab == 1)
        {
            if (Dither.IsChecked == true) a.Add("--dither");
            if (_palette is not null) a.AddRange(["--palette", _palette]);
        }
        (int code, string output, string error) = await FontTool.Run(a);
        if (code == 0 && tab == 1 && times > 1)
        {
            (code, output, error) = await FontTool.Run(["picture", "scale", path, path, "--times", times.ToString()]);
        }
        Status.Text = code == 0 ? output.Trim() : error.Trim();
    }
}
