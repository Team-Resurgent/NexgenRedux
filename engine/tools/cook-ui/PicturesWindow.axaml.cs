using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Platform.Storage;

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
    private readonly List<uint[]> _undo = [], _redo = [];
    private (int W, int H) _undoSize;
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
        AsSheet.IsCheckedChanged += (_, _) => { Gap.Value = AsAtlas.IsChecked == true ? 2 : 0; Repack(); };
        Columns.ValueChanged += (_, _) => Repack();
        Gap.ValueChanged += (_, _) => Repack();
        Trim.IsCheckedChanged += (_, _) => Repack();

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
        UsePalette.Click += async (_, _) =>
        {
            if (await Pick("A picture whose colours are the palette") is { } p)
            {
                _palette = p;
                PaletteName.Text = "Palette: " + Path.GetFileName(p);
                Recolour();
            }
        };
        NoPalette.Click += (_, _) => { _palette = null; PaletteName.Text = ""; Recolour(); };

        OpenForPixels.Click += async (_, _) =>
        {
            if (await Pick("A picture to draw on") is { } p)
            {
                OpenPixels(p);
            }
        };
        NewPicture.Click += (_, _) => StartPixels(new uint[(int)NewWidth.Value! * (int)NewHeight.Value!], (int)NewWidth.Value!, (int)NewHeight.Value!, "picture");
        foreach ((RadioButton b, PixelView.Tool t) in new[] { (PxPen, PixelView.Tool.Pen), (PxEraser, PixelView.Tool.Eraser), (PxFill, PixelView.Tool.Fill), (PxPick, PixelView.Tool.Pick), (PxWand, PixelView.Tool.Wand), (PxBox, PixelView.Tool.Box) })
        {
            b.IsCheckedChanged += (_, _) => { if (b.IsChecked == true) Paint.Using = t; };
        }
        PxColour.TextChanged += (_, _) =>
        {
            if (PixelGlyph.TryColour(PxColour.Text, out uint c))
            {
                Paint.Colour = c;
                PxSwatch.Background = new Avalonia.Media.SolidColorBrush(Avalonia.Media.Color.FromUInt32(c));
            }
        };
        Paint.Picked += c => PxColour.Text = $"#{c:X8}";
        Paint.Changing += () =>
        {
            _undo.Add((uint[])Paint.Pixels.Data.Clone());
            _undoSize = (Paint.Pixels.Width, Paint.Pixels.Height);
            _redo.Clear();
        };
        PxUndo.Click += (_, _) => Step(_undo, _redo);
        PxRedo.Click += (_, _) => Step(_redo, _undo);
        PxFlip.Click += (_, _) => { Remember(); Paint.Pixels.Flip(true); Paint.InvalidateVisual(); };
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

    private void FramesChanged()
    {
        Frames.ItemsSource = _frames.Select(Path.GetFileName).ToList();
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
        Columns.IsEnabled = ColumnsLabel.IsEnabled = AsSheet.IsChecked == true;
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
    private void FitPixels()
    {
        PixelGlyph g = Paint.Pixels;
        Paint.Ascent = g.Top;
        Paint.Descent = g.Top - g.Height * g.Pixel;
        Paint.Advance = g.Width * g.Pixel;
        Paint.InvalidateVisual();
    }

    private void Remember()
    {
        _undo.Add((uint[])Paint.Pixels.Data.Clone());
        _undoSize = (Paint.Pixels.Width, Paint.Pixels.Height);
        _redo.Clear();
    }

    private void Step(List<uint[]> from, List<uint[]> to)
    {
        if (from.Count == 0)
        {
            return;
        }
        to.Add((uint[])Paint.Pixels.Data.Clone());
        uint[] back = from[^1];
        from.RemoveAt(from.Count - 1);
        if (back.Length != Paint.Pixels.Data.Length)
        {
            // An outline made it bigger: as it was before.
            PixelGlyph g = Paint.Pixels;
            Paint.Pixels = new PixelGlyph(_undoSize.W, _undoSize.H, g.Left, g.Top, g.Pixel) { Data = back };
        }
        else
        {
            Paint.Pixels.Data = back;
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
