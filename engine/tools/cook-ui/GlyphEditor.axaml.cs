using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Input.Platform;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// One glyph changed by hand: its outline, as sfnedit does, or its pixels, as a paint program does. What it gives back
// is the outline or the pixels as cook font --edits reads them.
public partial class GlyphEditor : Window
{
    private readonly List<string> _undo = [];
    private readonly List<string> _redo = [];
    private bool _settingAdvance, _settingMode;
    private readonly double _fontPixel;   // the font's own pixels' size, if it has any; 0 if not
    private string? _outline;               // the outline the pixels were drawn from, to draw again
    private bool _fresh;                    // the pixels as drawn from it, unchanged since

    // How big a pixel is, from how many a line is high.
    private double PixelSize => (View.Ascent - View.Descent) / (double)(RowsBox.Value ?? 16);

    // After Done: the outline (or the pixels) and the advance; Reverted if the font's own is wanted again.
    public string? ResultPath { get; private set; }
    public PixelGlyph? ResultPixels { get; private set; }
    public double ResultAdvance { get; private set; }
    public bool Reverted { get; private set; }

    public bool InPixels => Paint.IsVisible;

    public GlyphEditor() : this(65, "", 0.5, 0.8, -0.2, false)
    {
    }

    // pixels: the glyph's own, if it is a bitmap; pixel: how big one of the font's pixels is, for one drawn here.
    public GlyphEditor(int code, string path, double advance, double ascent, double descent, bool edited, PixelGlyph? pixels = null, double pixel = 0)
    {
        InitializeComponent();
        Heading.Text = $"U+{code:X4}";
        Sample.Text = code >= 32 && (code < 0xD800 || code > 0xDFFF) ? char.ConvertFromUtf32(code) : "";
        Title = $"Nexgen Cook: U+{code:X4}";
        _fontPixel = pixel > 0 ? pixel : pixels?.Pixel ?? 0;
        double own = pixels?.Pixel ?? (_fontPixel > 0 ? _fontPixel : (ascent - descent) / 16);
        RowsBox.Value = Math.Clamp((decimal)Math.Round((ascent - descent) / own), 4, 255);
        View.Shapes = OutlineText.Parse(path);
        View.Advance = Paint.Advance = advance;
        View.Ascent = Paint.Ascent = ascent;
        View.Descent = Paint.Descent = descent;
        Revert.IsVisible = edited;
        View.Changing += Remember;
        View.Changed += ShowState;
        Paint.Changing += () =>
        {
            Remember();
            _fresh = false;
        };
        RowsBox.ValueChanged += (_, _) => Redraw(false);
        FitBox.IsCheckedChanged += (_, _) => Redraw(false);
        SoftEdges.IsCheckedChanged += (_, _) => Redraw(false);
        DrawAgain.Click += (_, _) => Redraw(true);
        Paint.Changed += ShowState;
        Paint.Picked += c => ColourBox.Text = $"#{c & 0xFFFFFF:X6}";
        MakeLine.Click += (_, _) => Change(() => View.SetKind(1));
        MakeCurve.Click += (_, _) => Change(() => View.SetKind(2));
        MakeCubic.Click += (_, _) => Change(() => View.SetKind(3));
        DeletePoint.Click += (_, _) => Change(View.DeleteChosen);
        DeleteShape.Click += (_, _) => Change(View.DeleteShape);
        ReverseShape.Click += (_, _) => Change(View.Reverse);
        NewShape.Click += (_, _) => Change(() =>
        {
            View.Shapes.Add([]);
            View.Drawing = true;
            View.Shape = View.Index = -1;
        });
        Undo.Click += (_, _) => Step(_undo, _redo);
        Redo.Click += (_, _) => Step(_redo, _undo);
        Undo2.Click += (_, _) => Step(_undo, _redo);
        Redo2.Click += (_, _) => Step(_redo, _undo);

        // The pixels' tools.
        foreach ((RadioButton button, PixelView.Tool tool) in new[] { (UsePen, PixelView.Tool.Pen), (UseEraser, PixelView.Tool.Eraser), (UseFill, PixelView.Tool.Fill),
                                                                       (UsePick, PixelView.Tool.Pick), (UseWand, PixelView.Tool.Wand), (UseBox, PixelView.Tool.Box) })
        {
            button.IsCheckedChanged += (_, _) =>
            {
                if (button.IsChecked == true) Paint.Using = tool;
            };
        }
        CloseBox.ValueChanged += (_, _) => Paint.Closeness = (double)(CloseBox.Value ?? 10);
        TouchingBox.IsCheckedChanged += (_, _) => Paint.Touching = TouchingBox.IsChecked == true;
        ColourBox.TextChanged += (_, _) => ShowColours();
        ColourBox2.TextChanged += (_, _) => ShowColours();
        SwapColours.Click += (_, _) => (ColourBox.Text, ColourBox2.Text) = (ColourBox2.Text, ColourBox.Text);
        DoGradient.Click += (_, _) => ApplyEffect(g => g.Gradient(First, Second, false, Paint.Chosen));
        DoGradientAcross.Click += (_, _) => ApplyEffect(g => g.Gradient(First, Second, true, Paint.Chosen));
        DoColour.Click += (_, _) => ApplyEffect(g => g.Colour(First, Paint.Chosen));
        DoOutline.Click += (_, _) => ApplyEffect(g => g.Outline(Second, Paint.Chosen));
        DoShadow.Click += (_, _) => ApplyEffect(g => g.Shadow(Second, 1, 1, Paint.Chosen));
        DoThicker.Click += (_, _) => ApplyEffect(g => g.Thicker(Paint.Chosen));
        DoFlipAcross.Click += (_, _) => ApplyEffect(g => g.Flip(true));
        DoFlipDown.Click += (_, _) => ApplyEffect(g => g.Flip(false));
        DoFewer.Click += (_, _) => ApplyEffect(g => g.Reduce(16));
        ClearPixels.Click += (_, _) => ApplyEffect(g => g.Clear(Paint.Chosen));
        ChooseNone.Click += (_, _) => ChooseNothing();
        PasteImage.Click += async (_, _) => await PastePicture();
        OpenImage.Click += async (_, _) => await OpenPicture();

        AsOutline.IsCheckedChanged += (_, _) => SwitchMode();
        AdvanceBox.TextChanged += (_, _) =>
        {
            if (!_settingAdvance && double.TryParse(AdvanceBox.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double a) && a >= 0)
            {
                View.Advance = Paint.Advance = a;
                View.InvalidateVisual();
                Paint.InvalidateVisual();
            }
        };
        Done.Click += (_, _) =>
        {
            View.Drawing = false;
            if (InPixels)
            {
                ResultPixels = Paint.Pixels.Copy();
                ResultPath = ResultPixels.ToPath();
                ResultAdvance = Paint.Advance;
            }
            else
            {
                ResultPath = OutlineText.Write(View.Shapes);
                ResultAdvance = View.Advance;
            }
            Close(true);
        };
        Revert.Click += (_, _) =>
        {
            Reverted = true;
            Close(true);
        };
        Cancel.Click += (_, _) => Close(false);
        KeyDown += (_, e) => Key(e);

        _settingMode = true;
        if (pixels is not null)
        {
            Paint.Pixels = pixels.Copy();
            AsPixels.IsChecked = true;
        }
        else
        {
            AsOutline.IsChecked = true;
        }
        _settingMode = false;
        ShowMode();
        ShowColours();
    }

    private uint First => PixelGlyph.TryColour(ColourBox.Text, out uint c) ? c : 0xFFFFFFFFu;
    private uint Second => PixelGlyph.TryColour(ColourBox2.Text, out uint c) ? c : 0xFFF2A65Au;

    private void ShowColours()
    {
        Paint.Colour = First;
        Swatch.Background = new SolidColorBrush(Color.FromUInt32(First));
        Swatch2.Background = new SolidColorBrush(Color.FromUInt32(Second));
    }

    // Outline to pixels, drawn in them; pixels to outline, a square for each.
    private void SwitchMode()
    {
        if (_settingMode || (AsPixels.IsChecked == true) == InPixels)
        {
            return;
        }
        Remember();
        if (AsPixels.IsChecked == true)
        {
            _outline = OutlineText.Write(View.Shapes);
            Draw();
            Paint.Advance = View.Advance;
        }
        else
        {
            View.Shapes = OutlineText.Parse(Paint.Pixels.ToPath());
            View.Advance = Paint.Advance;
            View.Shape = View.Index = -1;
        }
        ShowMode();
    }

    // The outline the pixels came from, drawn into them again as the choices say.
    private void Draw()
    {
        Paint.Pixels = PixelGlyph.FromOutline(OutlineText.Parse(_outline ?? ""), PixelSize, View.Ascent, View.Descent, View.Advance, First,
                                              SoftEdges.IsChecked == true, FitBox.IsChecked == true);
        Paint.Chosen = null;
        _fresh = true;
    }

    // Again, when a choice changes: by itself only if nothing has been drawn on them since.
    private void Redraw(bool asked)
    {
        if (_settingMode || !InPixels || _outline is null || (!asked && !_fresh))
        {
            ShowState();
            return;
        }
        Remember();
        Draw();
        Paint.InvalidateVisual();
        ShowState();
    }

    private void ShowMode()
    {
        bool pixels = AsPixels.IsChecked == true;
        Paint.IsVisible = PixelTools.IsVisible = pixels;
        DrawAgain.IsVisible = pixels && _outline is not null;
        View.IsVisible = OutlineTools.IsVisible = !pixels;
        Help.Text = pixels
            ? "Left button draws, right rubs out; drawing outside the glyph makes it larger. The wand and fill take colours as alike as the closeness. Effects change what is chosen, or all of it. The orange line is the advance: drag it. The wheel zooms; the middle button moves the view."
            : "Drag points (squares) and controls (circles). Click a segment to choose it, double-click it to add a point. The orange line is the advance: drag it. The wheel zooms; the right button moves the view.";
        View.InvalidateVisual();
        Paint.InvalidateVisual();
        ShowState();
    }

    // An effect on the pixels, undone as one change. What was chosen goes if the glyph changes size.
    public void ApplyEffect(Action<PixelGlyph> effect)
    {
        Remember();
        _fresh = false;
        int size = Paint.Pixels.Data.Length;
        effect(Paint.Pixels);
        if (Paint.Pixels.Data.Length != size)
        {
            Paint.Chosen = null;
        }
        Paint.InvalidateVisual();
        ShowState();
    }

    private void ChooseNothing()
    {
        Paint.Chosen = null;
        Paint.InvalidateVisual();
        ShowState();
    }

    // A picture as the glyph's pixels: as high as a line, in proportion, sitting on the font's descent.
    public void UsePicture(Bitmap bitmap)
    {
        (uint[] image, int w, int h) = PixelGlyph.Read(bitmap);
        double pixel = PixelSize;
        int rows = (int)(RowsBox.Value ?? 16);
        double top = Math.Round(View.Ascent / pixel) * pixel;
        Remember();
        _outline = null;
        _fresh = false;
        DrawAgain.IsVisible = false;
        Paint.Pixels = PixelGlyph.FromImage(image, w, h, rows, pixel, top, 32);
        Paint.Advance = Math.Round(Paint.Pixels.Width * pixel + pixel, 4);
        Paint.Chosen = null;
        Paint.InvalidateVisual();
        ShowState();
    }

    private async Task PastePicture()
    {
        if (Clipboard is not { } clipboard)
        {
            return;
        }
        try
        {
            if (await clipboard.TryGetBitmapAsync() is { } bitmap)
            {
                UsePicture(bitmap);
                return;
            }
            if (await clipboard.TryGetFileAsync() is { } file && file.TryGetLocalPath() is { } local)
            {
                UsePicture(new Bitmap(local));
                return;
            }
            Status.Text = "What was copied isn't a picture";
        }
        catch (Exception e) when (e is IOException or ArgumentException or NotSupportedException or InvalidOperationException)
        {
            Status.Text = $"That picture can't be read: {e.Message}";
        }
    }

    private async Task OpenPicture()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A picture for the glyph",
            FileTypeFilter = [new FilePickerFileType("Pictures") { Patterns = ["*.png", "*.jpg", "*.jpeg", "*.bmp", "*.gif", "*.webp"] }],
        });
        if (files.Count == 0 || files[0].TryGetLocalPath() is not { } path)
        {
            return;
        }
        try
        {
            UsePicture(new Bitmap(path));
        }
        catch (Exception e) when (e is IOException or ArgumentException or NotSupportedException or InvalidOperationException)
        {
            Status.Text = $"That picture can't be read: {e.Message}";
        }
    }

    private string Snapshot() => InPixels
        ? $"P{Paint.Advance.ToString(CultureInfo.InvariantCulture)}|{Paint.Pixels.Write()}"
        : $"O{View.Advance.ToString(CultureInfo.InvariantCulture)}|{OutlineText.Write(View.Shapes)}";

    private void Restore(string snapshot)
    {
        int bar = snapshot.IndexOf('|');
        double advance = double.Parse(snapshot[1..bar], CultureInfo.InvariantCulture);
        string rest = snapshot[(bar + 1)..];
        _settingMode = true;
        if (snapshot[0] == 'P')
        {
            Paint.Pixels = PixelGlyph.Parse(rest) ?? Paint.Pixels;
            Paint.Advance = advance;
            Paint.Chosen = null;
            AsPixels.IsChecked = true;
        }
        else
        {
            View.Advance = advance;
            View.Shapes = OutlineText.Parse(rest);
            View.Shape = View.Index = -1;
            View.Drawing = false;
            AsOutline.IsChecked = true;
        }
        _settingMode = false;
        _fresh = false;
        ShowMode();
    }

    private void Remember()
    {
        string now = Snapshot();
        if (_undo.Count == 0 || _undo[^1] != now)
        {
            _undo.Add(now);
        }
        _redo.Clear();
    }

    private void Change(Action action)
    {
        Remember();
        action();
        View.InvalidateVisual();
        ShowState();
    }

    private void Step(List<string> from, List<string> to)
    {
        if (from.Count == 0)
        {
            return;
        }
        to.Add(Snapshot());
        string back = from[^1];
        from.RemoveAt(from.Count - 1);
        Restore(back);
    }

    private void ShowState()
    {
        _settingAdvance = true;
        AdvanceBox.Text = (InPixels ? Paint.Advance : View.Advance).ToString("0.####", CultureInfo.InvariantCulture);
        _settingAdvance = false;
        if (InPixels)
        {
            PixelGlyph g = Paint.Pixels;
            int inks = g.Data.Where(PixelGlyph.Ink).Distinct().Count();
            int chosen = Paint.Chosen?.Count(c => c) ?? 0;
            string other = _fontPixel > 0 && Math.Abs(g.Pixel - _fontPixel) > _fontPixel * 0.01
                ? $"; the font's are {Math.Round((View.Ascent - View.Descent) / _fontPixel)} high, and will scale these" : "";
            Status.Text = $"{g.Width} by {g.Height} pixels, {inks} colour{(inks == 1 ? "" : "s")}{(chosen > 0 ? $", {chosen} chosen" : "")}{other}";
        }
        else
        {
            int points = View.Shapes.Sum(s => s.Count);
            string chosen = View.Chosen is { } n ? $", point at {n.P.X:0.###}, {n.P.Y:0.###} ending a {(n.Kind switch { 0 => "shape's start", 1 => "line", 2 => "curve", _ => "cubic curve" })}" : "";
            Status.Text = View.Drawing ? "Click to add points; click the first again to close the shape" : $"{View.Shapes.Count} shapes, {points} points{chosen}";
        }
        Undo.IsEnabled = Undo2.IsEnabled = _undo.Count > 0;
        Redo.IsEnabled = Redo2.IsEnabled = _redo.Count > 0;
    }

    private async void Key(KeyEventArgs e)
    {
        bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control) || e.KeyModifiers.HasFlag(KeyModifiers.Meta);
        if (e.Source is TextBox or NumericUpDown)
        {
            return;
        }
        if (e.Key is Avalonia.Input.Key.Delete or Avalonia.Input.Key.Back)
        {
            if (InPixels) ApplyEffect(g => g.Clear(Paint.Chosen));
            else Change(View.DeleteChosen);
        }
        else if (control && e.Key == Avalonia.Input.Key.Z)
        {
            Step(_undo, _redo);
        }
        else if (control && e.Key == Avalonia.Input.Key.Y)
        {
            Step(_redo, _undo);
        }
        else if (control && e.Key == Avalonia.Input.Key.V && InPixels)
        {
            e.Handled = true;
            await PastePicture();
            return;
        }
        else if (control && e.Key == Avalonia.Input.Key.D && InPixels)
        {
            ChooseNothing();
        }
        else if (!control && InPixels && e.Key is Avalonia.Input.Key.P or Avalonia.Input.Key.E or Avalonia.Input.Key.F or Avalonia.Input.Key.I or Avalonia.Input.Key.W or Avalonia.Input.Key.M)
        {
            (e.Key switch { Avalonia.Input.Key.P => UsePen, Avalonia.Input.Key.E => UseEraser, Avalonia.Input.Key.F => UseFill, Avalonia.Input.Key.I => UsePick, Avalonia.Input.Key.W => UseWand, _ => UseBox }).IsChecked = true;
        }
        else if (e.Key == Avalonia.Input.Key.Escape && View.Drawing)
        {
            View.Drawing = false;
            View.InvalidateVisual();
            ShowState();
        }
        else
        {
            return;
        }
        e.Handled = true;
    }
}
