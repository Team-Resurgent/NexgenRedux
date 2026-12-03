using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Avalonia.Media;

namespace NexgenCook;

// A theme's colours, as the engine reads them from a theme.json's "colors": named, and used by name ("$accent") in its
// styles. Saved back into the same text, so its comments, its styles and the way it is laid out stay as they were.
public sealed class ThemeFile
{
    // The engine's own (engine/ui/theme.cpp), which a theme changes: what each is for, and what it is until changed.
    public static readonly (string Name, string For, string Own)[] Names =
    [
        ("accent", "What is chosen: a focused button, a slider's fill, the line round a focused control", "#5296ff"),
        ("onAccent", "Text on what is chosen: a focused button's, a key's", "#0b1424"),
        ("strong", "Titles, headings, and text on what is chosen", "#ffffff"),
        ("text", "Text", "#e4eaf6"),
        ("dim", "Small text, and tabs not chosen", "#8f9db8"),
        ("panel", "Behind a page, a dialog or a menu", "#1a2032"),
        ("control", "Behind a button, a field or a toggle", "#27304a"),
        ("raised", "Behind a control the pointer is over, or that is focused", "#33405f"),
        ("track", "What a slider or a bar has yet to fill", "#39445f"),
        ("shade", "Over the game behind a dialog", "#000000b0"),
        ("warning", "Text that warns", "#ffaa9a"),
    ];

    public string Text { get; private set; } = "{\n}\n";
    public string? Path { get; private set; }
    // Only those the file names; the rest are the engine's own.
    public Dictionary<string, Color> Colors { get; } = new(StringComparer.Ordinal);

    public static ThemeFile Load(string path)
    {
        ThemeFile theme = new() { Path = path, Text = File.ReadAllText(path) };
        using JsonDocument doc = JsonDocument.Parse(theme.Text, new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
        if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("colors", out JsonElement colors) && colors.ValueKind == JsonValueKind.Object)
        {
            foreach (JsonProperty p in colors.EnumerateObject())
            {
                if (p.Value.ValueKind == JsonValueKind.String && TryParse(p.Value.GetString()!, out Color c))
                {
                    theme.Colors[p.Name] = c;
                }
            }
        }
        return theme;
    }

    public Color Get(string name) => Colors.TryGetValue(name, out Color c) ? c : Own(name);

    public static Color Own(string name)
    {
        foreach ((string n, _, string own) in Names)
        {
            if (n == name)
            {
                TryParse(own, out Color c);
                return c;
            }
        }
        return Avalonia.Media.Colors.Magenta;
    }

    // "#rgb", "#rrggbb" or "#rrggbbaa", as the engine reads them.
    public static bool TryParse(string text, out Color color)
    {
        color = default;
        text = text.Trim();
        if (!text.StartsWith('#'))
        {
            return false;
        }
        string hex = text[1..];
        if (hex.Length == 3)
        {
            hex = string.Concat(hex.Select(c => new string(c, 2)));
        }
        if ((hex.Length != 6 && hex.Length != 8) || !uint.TryParse(hex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out uint v))
        {
            return false;
        }
        color = hex.Length == 6 ? Color.FromArgb(255, (byte)(v >> 16), (byte)(v >> 8), (byte)v) : Color.FromArgb((byte)v, (byte)(v >> 24), (byte)(v >> 16), (byte)(v >> 8));
        return true;
    }

    public static string Hex(Color c) => c.A == 255 ? $"#{c.R:x2}{c.G:x2}{c.B:x2}" : $"#{c.R:x2}{c.G:x2}{c.B:x2}{c.A:x2}";

    // The colour changed in the text: where the file already names it, only its value; otherwise added to its "colors",
    // which is made if there is none.
    public void Set(string name, Color color)
    {
        Colors[name] = color;
        string value = Hex(color);
        if (FindObject(Text, "colors") is not (int open, int close))
        {
            int start = Text.IndexOf('{');
            if (start < 0)
            {
                Text = "{\n}\n";
                start = 0;
            }
            bool empty = Text.IndexOf('"', start) < 0 || Text.IndexOf('"', start) > Text.LastIndexOf('}');
            Text = Text.Insert(start + 1, $"\n  \"colors\": {{ \"{name}\": \"{value}\" }}{(empty ? "" : ",")}");
            return;
        }
        Regex named = new("\"" + Regex.Escape(name) + "\"\\s*:\\s*\"[^\"]*\"");
        Match m = named.Match(Text, open, close - open);
        if (m.Success)
        {
            Text = Text[..m.Index] + $"\"{name}\": \"{value}\"" + Text[(m.Index + m.Length)..];
            return;
        }
        // At the end of the others.
        int last = close - 1;
        while (last > open && char.IsWhiteSpace(Text[last]))
        {
            last--;
        }
        Text = Text.Insert(last + 1, last == open ? $" \"{name}\": \"{value}\" " : $", \"{name}\": \"{value}\"");
    }

    public void Save(string path)
    {
        File.WriteAllText(path, Text.EndsWith('\n') ? Text : Text + "\n", new UTF8Encoding(false));
        Path = path;
    }

    // Where a key at the top of the file opens its object and where it closes, passing over strings and comments.
    private static (int, int)? FindObject(string text, string key)
    {
        int depth = 0;
        for (int i = 0; i < text.Length; i++)
        {
            char c = text[i];
            if (c == '/' && i + 1 < text.Length && text[i + 1] == '/')
            {
                i = text.IndexOf('\n', i) is int n and >= 0 ? n : text.Length;
            }
            else if (c == '/' && i + 1 < text.Length && text[i + 1] == '*')
            {
                i = text.IndexOf("*/", i + 2, StringComparison.Ordinal) is int n and >= 0 ? n + 1 : text.Length;
            }
            else if (c == '"')
            {
                int end = i + 1;
                while (end < text.Length && text[end] != '"')
                {
                    end += text[end] == '\\' ? 2 : 1;
                }
                if (depth == 1 && text.AsSpan(i + 1, Math.Max(0, Math.Min(end, text.Length) - i - 1)).SequenceEqual(key))
                {
                    int open = text.IndexOf('{', end);
                    int close = open < 0 ? -1 : Matching(text, open);
                    return open >= 0 && close > open ? (open, close) : null;
                }
                i = end;
            }
            else if (c == '{' || c == '[')
            {
                depth++;
            }
            else if (c == '}' || c == ']')
            {
                depth--;
            }
        }
        return null;
    }

    private static int Matching(string text, int open)
    {
        int depth = 0;
        for (int i = open; i < text.Length; i++)
        {
            if (text[i] == '"')
            {
                for (i++; i < text.Length && text[i] != '"'; i += text[i] == '\\' ? 2 : 1)
                {
                }
            }
            else if (text[i] == '{')
            {
                depth++;
            }
            else if (text[i] == '}' && --depth == 0)
            {
                return i;
            }
        }
        return -1;
    }
}

// How colours are seen by eyes that see them differently, and how far apart two are, for the checks.
public static class Sight
{
    public sealed record Kind(string Name, string About, double[]? Matrix, bool Grey = false, bool Blurred = false, bool Cloudy = false);

    // Colour blindness after Machado, Oliveira and Fernandes (2009), in linear RGB: the full kinds, and the milder
    // ("-anomaly") ones at 0.6. Then no colour at all, and two that aren't of colour.
    public static readonly Kind[] Kinds =
    [
        new("Normal sight", "As the theme is", null),
        new("Protanopia", "No red cones: about 1 in 100 men. Reds look dark and close to greens", [0.152286, 1.052583, -0.204868, 0.114503, 0.786281, 0.099216, -0.003882, -0.048116, 1.051998]),
        new("Deuteranopia", "No green cones: about 1 in 100 men. Reds and greens look alike", [0.367322, 0.860646, -0.227968, 0.280085, 0.672501, 0.047413, -0.011820, 0.042940, 0.968881]),
        new("Tritanopia", "No blue cones: rare. Blues and greens, yellows and pinks look alike", [1.255528, -0.076749, -0.178779, -0.078411, 0.930809, 0.147602, 0.004733, 0.691367, 0.303900]),
        new("Protanomaly", "Weak red: about 1 in 100 men", [0.385450, 0.769005, -0.154455, 0.100526, 0.829802, 0.069673, -0.007345, -0.019340, 1.026685]),
        new("Deuteranomaly", "Weak green: the most common, about 5 in 100 men", [0.547494, 0.607765, -0.155259, 0.181692, 0.781742, 0.036566, -0.010410, 0.027275, 0.983136]),
        new("Tritanomaly", "Weak blue: rare", [1.104996, -0.046633, -0.058363, -0.032137, 0.971635, 0.060503, 0.001336, 0.317922, 0.680742]),
        new("Achromatopsia", "No colour at all, only how light or dark", null, Grey: true),
        new("Blurred sight", "Short sight, or a screen far away: small text first", null, Blurred: true),
        new("Cloudy sight", "As with cataracts: less contrast, and yellower", null, Cloudy: true),
    ];

    public static Color See(Kind kind, Color c)
    {
        if (kind.Matrix is null && !kind.Grey && !kind.Cloudy)
        {
            return c;
        }
        double r = Linear(c.R), g = Linear(c.G), b = Linear(c.B);
        double nr, ng, nb;
        if (kind.Grey)
        {
            nr = ng = nb = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        }
        else if (kind.Cloudy)
        {
            // Towards a dim yellow-grey: the lens scatters light and takes away blue.
            nr = 0.65 * r + 0.35 * 0.30;
            ng = 0.65 * g + 0.35 * 0.28;
            nb = 0.55 * b + 0.35 * 0.16;
        }
        else
        {
            double[] m = kind.Matrix!;
            nr = m[0] * r + m[1] * g + m[2] * b;
            ng = m[3] * r + m[4] * g + m[5] * b;
            nb = m[6] * r + m[7] * g + m[8] * b;
        }
        return Color.FromArgb(c.A, Encoded(nr), Encoded(ng), Encoded(nb));
    }

    // One colour over another, as it is drawn.
    public static Color Over(Color top, Color under)
    {
        double a = top.A / 255.0;
        return Color.FromArgb(255, (byte)Math.Round(top.R * a + under.R * (1 - a)), (byte)Math.Round(top.G * a + under.G * (1 - a)), (byte)Math.Round(top.B * a + under.B * (1 - a)));
    }

    // WCAG's contrast ratio, 1 to 21: 4.5 for text, 3 for large text and for what isn't text.
    public static double Contrast(Color a, Color b)
    {
        double la = Luminance(a), lb = Luminance(b);
        return (Math.Max(la, lb) + 0.05) / (Math.Min(la, lb) + 0.05);
    }

    // How different two colours look, in CIELAB (1976): under about 10 they are easily taken for each other.
    public static double Difference(Color a, Color b)
    {
        (double l1, double a1, double b1) = Lab(a);
        (double l2, double a2, double b2) = Lab(b);
        return Math.Sqrt((l1 - l2) * (l1 - l2) + (a1 - a2) * (a1 - a2) + (b1 - b2) * (b1 - b2));
    }

    private static double Luminance(Color c) => 0.2126 * Linear(c.R) + 0.7152 * Linear(c.G) + 0.0722 * Linear(c.B);

    private static (double, double, double) Lab(Color c)
    {
        double r = Linear(c.R), g = Linear(c.G), b = Linear(c.B);
        double x = (0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047, y = 0.2126 * r + 0.7152 * g + 0.0722 * b, z = (0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883;
        static double F(double t) => t > 0.008856 ? Math.Cbrt(t) : 7.787 * t + 16.0 / 116;
        double fx = F(x), fy = F(y), fz = F(z);
        return (116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz));
    }

    private static double Linear(byte v)
    {
        double s = v / 255.0;
        return s <= 0.04045 ? s / 12.92 : Math.Pow((s + 0.055) / 1.055, 2.4);
    }

    private static byte Encoded(double v)
    {
        v = Math.Clamp(v, 0, 1);
        double s = v <= 0.0031308 ? v * 12.92 : 1.055 * Math.Pow(v, 1 / 2.4) - 0.055;
        return (byte)Math.Round(s * 255);
    }
}
