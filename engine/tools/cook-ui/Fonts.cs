using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;

namespace NexgenCook;

// A glyph of a font, as cook font --list gives it: an outline in line units, y up from the baseline.
public sealed class GlyphData
{
    public int Code { get; init; }
    public double Advance { get; init; }
    public string PathText { get; init; } = "";
    public PixelGlyph? Pixels { get; init; }   // its bitmaps, as one, if it has any
    private Geometry? _shape;
    private bool _parsed;

    public Geometry? Shape
    {
        get
        {
            if (!_parsed)
            {
                _parsed = true;
                try
                {
                    _shape = PathText.Length > 0 ? Geometry.Parse(PathText) : null;
                }
                catch (FormatException)
                {
                    _shape = null;
                }
            }
            return _shape;
        }
    }
}

// A font that glyphs are taken from.
public sealed class SourceFont
{
    public string Path { get; init; } = "";
    public int Face { get; init; }      // of a collection
    public string Characters { get; init; } = "";   // of an image font: its picture's characters, in order
    public int Faces { get; set; } = 1;
    public string Name { get; set; } = "";
    public double Ascent { get; set; } = 0.8;
    public double Descent { get; set; } = -0.2;
    public Dictionary<int, GlyphData> Glyphs { get; } = [];
    public Dictionary<(int, int), double> Kerning { get; } = [];   // the pairs it kerns, in line units
    public double Pixel { get; set; }   // how big its bitmaps' pixels are, if it has any
    public IBrush Tint { get; set; } = Brushes.White;
    public string Shown => $"{FileName}{(Faces > 1 ? $" ({Face + 1} of {Faces})" : "")}  ·  {Glyphs.Count} glyphs";
    public string FileName => System.IO.Path.GetFileName(Path);
}

// A Unicode block, as cook font --blocks lists them.
public sealed record Block(string Name, int From, int To)
{
    public override string ToString() => Name;
}

// One square of the grid: a code point, and what the new font has there.
public sealed class Cell : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;

    public int Code { get; init; }
    public string Label => $"U+{Code:X4}";
    public string Character => Code >= 32 && (Code < 0xD800 || Code > 0xDFFF) ? char.ConvertFromUtf32(Code) : "";

    private GlyphData? _glyph;
    private SourceFont? _source;
    private bool _kept;
    private int _copyOf = -1;
    private bool _edited;

    // What is drawn: the glyph kept, or the one that could be.
    public GlyphData? Glyph { get => _glyph; set { _glyph = value; Changed(nameof(Glyph)); Changed(nameof(Shape)); Changed(nameof(Pixels)); Changed(nameof(Advance)); } }
    public SourceFont? Source { get => _source; set { _source = value; Changed(nameof(Source)); Changed(nameof(Ascent)); Changed(nameof(Descent)); Changed(nameof(SourceTint)); Changed(nameof(Tip)); } }
    public bool Kept { get => _kept; set { _kept = value; Changed(nameof(Kept)); Changed(nameof(Ink)); Changed(nameof(Edge)); Changed(nameof(Tip)); } }
    public int CopyOf { get => _copyOf; set { _copyOf = value; Changed(nameof(CopyOf)); Changed(nameof(Edge)); Changed(nameof(Tip)); } }
    public bool Edited { get => _edited; set { _edited = value; Changed(nameof(Edited)); Changed(nameof(Edge)); Changed(nameof(Tip)); } }

    public Geometry? Shape => _glyph?.Shape;
    public PixelGlyph? Pixels => _glyph?.Pixels;
    public double Advance => _glyph?.Advance ?? 0;
    public double Ascent => _source?.Ascent ?? 0.8;
    public double Descent => _source?.Descent ?? -0.2;
    public IBrush Ink => SolidColorBrush.Parse(_kept ? "#E8ECF5" : "#3A4258");
    public IBrush Edge => SolidColorBrush.Parse(_edited ? "#8BD17C" : _copyOf >= 0 ? "#F2A65A" : _kept ? "#2E3A55" : "#1A2130");
    public IBrush SourceTint => _source?.Tint ?? Brushes.Transparent;
    public string Tip => _edited ? $"{Label} {Character}: drawn here. Double-click to change it."
        : _glyph is null ? $"{Label}: no font has it. Paste a glyph here, or double-click to draw one."
        : $"{Label} {Character}: {(_kept ? "kept" : "left out")}, from {_source?.FileName}{(_copyOf >= 0 ? $", a copy of U+{_copyOf:X4}" : "")}. Double-click to change it.";

    private void Changed(string name) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
}

// Draws a glyph's outline in its square, on its baseline.
public sealed class GlyphView : Control
{
    public static readonly StyledProperty<Geometry?> ShapeProperty = AvaloniaProperty.Register<GlyphView, Geometry?>(nameof(Shape));
    public static readonly StyledProperty<double> AdvanceProperty = AvaloniaProperty.Register<GlyphView, double>(nameof(Advance));
    public static readonly StyledProperty<double> AscentProperty = AvaloniaProperty.Register<GlyphView, double>(nameof(Ascent), 0.8);
    public static readonly StyledProperty<double> DescentProperty = AvaloniaProperty.Register<GlyphView, double>(nameof(Descent), -0.2);
    public static readonly StyledProperty<IBrush?> InkProperty = AvaloniaProperty.Register<GlyphView, IBrush?>(nameof(Ink), Brushes.White);
    public static readonly StyledProperty<PixelGlyph?> PixelsProperty = AvaloniaProperty.Register<GlyphView, PixelGlyph?>(nameof(Pixels));
    public static readonly StyledProperty<bool> KeptProperty = AvaloniaProperty.Register<GlyphView, bool>(nameof(Kept), true);

    static GlyphView()
    {
        AffectsRender<GlyphView>(ShapeProperty, AdvanceProperty, AscentProperty, DescentProperty, InkProperty, PixelsProperty, KeptProperty);
    }

    public Geometry? Shape { get => GetValue(ShapeProperty); set => SetValue(ShapeProperty, value); }
    public double Advance { get => GetValue(AdvanceProperty); set => SetValue(AdvanceProperty, value); }
    public double Ascent { get => GetValue(AscentProperty); set => SetValue(AscentProperty, value); }
    public double Descent { get => GetValue(DescentProperty); set => SetValue(DescentProperty, value); }
    public IBrush? Ink { get => GetValue(InkProperty); set => SetValue(InkProperty, value); }
    public PixelGlyph? Pixels { get => GetValue(PixelsProperty); set => SetValue(PixelsProperty, value); }
    public bool Kept { get => GetValue(KeptProperty); set => SetValue(KeptProperty, value); }

    private static readonly IPen Baseline = new Pen(new SolidColorBrush(Color.Parse("#26304A")), 1);

    public override void Render(DrawingContext context)
    {
        double high = Math.Max(0.1, Ascent - Descent);
        double scale = Bounds.Height * 0.86 / high;
        double baseline = Bounds.Height * 0.07 + Ascent * scale;
        context.DrawLine(Baseline, new Point(2, baseline), new Point(Bounds.Width - 2, baseline));
        if (Shape is null)
        {
            return;
        }
        double wide = Advance > 0 ? Advance : Shape.Bounds.Right;
        double left = (Bounds.Width - wide * scale) / 2;
        // Pixels of colours are drawn in them, dimmer if left out; those of one colour, as outlines are.
        if (Pixels is { } g && g.Data.Any(c => PixelGlyph.Ink(c) && c != 0xFFFFFFFFu))
        {
            double s = g.Pixel * scale;
            using (context.PushOpacity(Kept ? 1 : 0.35))
            {
                for (int y = 0; y < g.Height; y++)
                    for (int x = 0; x < g.Width; x++)
                    {
                        uint c = g[x, y];
                        if (PixelGlyph.Ink(c))
                        {
                            context.FillRectangle(new SolidColorBrush(Color.FromUInt32(c)),
                                new Rect(left + (g.Left + x * g.Pixel) * scale, baseline - (g.Top - y * g.Pixel) * scale, s + 0.3, s + 0.3));
                        }
                    }
            }
            return;
        }
        using (context.PushTransform(new Matrix(scale, 0, 0, -scale, left, baseline)))
        {
            context.DrawGeometry(Ink, null, Shape);
        }
    }
}

// Asks the cook tool about fonts, and has it make them.
public static class FontTool
{
    // Pictures that are fonts: their characters, in order, are asked for.
    public static bool IsImage(string path) => System.IO.Path.GetExtension(path).ToLowerInvariant() is ".png" or ".jpg" or ".jpeg" or ".bmp" or ".gif" or ".tga";

    public static async Task<(SourceFont? Font, string Error)> List(string path, int face = 0, string characters = "")
    {
        List<string> args = ["font", "--face", face.ToString()];
        if (characters.Length > 0)
        {
            args.AddRange(["--glyphs", characters]);
        }
        args.AddRange(["--list", path]);
        (int code, string output, string error) = await Run(args);
        if (code != 0)
        {
            return (null, error.Length > 0 ? error : $"cook font ended with {code}");
        }
        SourceFont font = new() { Path = path, Face = face, Characters = characters, Name = System.IO.Path.GetFileNameWithoutExtension(path) };
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            try
            {
                using JsonDocument d = JsonDocument.Parse(line);
                JsonElement j = d.RootElement;
                if (j.TryGetProperty("kern", out JsonElement k) && k.GetArrayLength() == 3)
                {
                    font.Kerning[(k[0].GetInt32(), k[1].GetInt32())] = k[2].GetDouble();
                }
                else if (j.TryGetProperty("code", out JsonElement c))
                {
                    int glyph = c.GetInt32();
                    List<PixelGlyph> bitmaps = [];
                    if (j.TryGetProperty("bitmaps", out JsonElement b))
                    {
                        foreach (JsonElement one in b.EnumerateArray())
                        {
                            if (PixelGlyph.Parse(one.GetString() ?? "") is { } p) bitmaps.Add(p);
                        }
                    }
                    PixelGlyph? pixels = PixelGlyph.Merge(bitmaps);
                    if (pixels is not null && font.Pixel == 0) font.Pixel = pixels.Pixel;
                    font.Glyphs[glyph] = new GlyphData { Code = glyph, Advance = j.GetProperty("advance").GetDouble(), PathText = j.GetProperty("path").GetString() ?? "", Pixels = pixels };
                }
                else
                {
                    string name = j.TryGetProperty("name", out JsonElement n) ? n.GetString() ?? "" : "";
                    font.Name = name.Length > 0 ? name : font.Name;
                    font.Ascent = j.GetProperty("ascent").GetDouble();
                    font.Descent = j.GetProperty("descent").GetDouble();
                    font.Faces = j.TryGetProperty("faces", out JsonElement f) ? f.GetInt32() : 1;
                }
            }
            catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException)
            {
                // Something else that it said.
            }
        }
        return (font, "");
    }

    public static async Task<List<Block>> Blocks()
    {
        List<Block> blocks = [];
        (int code, string output, _) = await Run(["font", "--blocks"]);
        if (code != 0)
        {
            return blocks;
        }
        foreach (string line in output.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            // U+0000-007F  Basic Latin
            string[] parts = line.Trim().Split("  ", 2);
            string[] range = parts[0].Replace("U+", "").Split('-');
            if (parts.Length == 2 && range.Length == 2 &&
                int.TryParse(range[0], NumberStyles.HexNumber, null, out int from) && int.TryParse(range[1], NumberStyles.HexNumber, null, out int to))
            {
                blocks.Add(new Block(parts[1].Trim(), from, to));
            }
        }
        return blocks;
    }

    // Code points as ranges: 65-90,97,0xC0-0xFF.
    public static string Ranges(IEnumerable<int> codes)
    {
        StringBuilder text = new();
        int[] sorted = codes.Distinct().Order().ToArray();
        for (int i = 0; i < sorted.Length;)
        {
            int j = i;
            while (j + 1 < sorted.Length && sorted[j + 1] == sorted[j] + 1)
            {
                j++;
            }
            text.Append(text.Length > 0 ? "," : "").Append(sorted[i]);
            if (j > i)
            {
                text.Append('-').Append(sorted[j]);
            }
            i = j + 1;
        }
        return text.ToString();
    }

    public static async Task<(int Code, string Output, string Error)> Run(IEnumerable<string> arguments)
    {
        string? tool = Cooker.Find();
        if (tool is null)
        {
            return (-1, "", "The cook tool isn't beside this program.");
        }
        ProcessStartInfo start = new(tool)
        {
            RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true,
            StandardOutputEncoding = new UTF8Encoding(false), StandardErrorEncoding = new UTF8Encoding(false),
        };
        foreach (string a in arguments)
        {
            start.ArgumentList.Add(a);
        }
        try
        {
            using Process process = Process.Start(start)!;
            Task<string> output = process.StandardOutput.ReadToEndAsync();
            Task<string> error = process.StandardError.ReadToEndAsync();
            await process.WaitForExitAsync();
            return (process.ExitCode, await output, (await error).Trim());
        }
        catch (System.ComponentModel.Win32Exception e)
        {
            return (-1, "", e.Message);
        }
    }
}
