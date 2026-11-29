using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace NexgenCook;

// A glyph's pixels, as cook font --list and --edits have them: its top left corner from the pen on the baseline and
// the size of a pixel, in line units, and its pixels, 0xAARRGGBB, top row first. Alpha 0 is see-through.
public sealed class PixelGlyph
{
    public double Left, Top, Pixel = 1.0 / 16;
    public int Width, Height;
    public uint[] Data = [];

    public const int Most = 255;   // SSFN's largest

    public PixelGlyph()
    {
    }

    public PixelGlyph(int width, int height, double left, double top, double pixel)
    {
        Width = width;
        Height = height;
        Left = left;
        Top = top;
        Pixel = pixel;
        Data = new uint[width * height];
    }

    public uint this[int x, int y]
    {
        get => x >= 0 && y >= 0 && x < Width && y < Height ? Data[y * Width + x] : 0;
        set
        {
            if (x >= 0 && y >= 0 && x < Width && y < Height)
            {
                Data[y * Width + x] = value;
            }
        }
    }

    public static bool Ink(uint c) => c >> 24 != 0;

    public PixelGlyph Copy() => new(Width, Height, Left, Top, Pixel) { Data = (uint[])Data.Clone() };

    public static PixelGlyph? Parse(string text)
    {
        string[] p = text.Trim().Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (p.Length < 6 || !double.TryParse(p[0], NumberStyles.Float, CultureInfo.InvariantCulture, out double left) ||
            !double.TryParse(p[1], NumberStyles.Float, CultureInfo.InvariantCulture, out double top) ||
            !double.TryParse(p[2], NumberStyles.Float, CultureInfo.InvariantCulture, out double pixel) ||
            !int.TryParse(p[3], out int w) || !int.TryParse(p[4], out int h) || w < 1 || h < 1 || pixel <= 0 || p[5].Length < w * h * 8)
        {
            return null;
        }
        PixelGlyph g = new(w, h, left, top, pixel);
        for (int i = 0; i < w * h; i++)
        {
            if (!uint.TryParse(p[5].AsSpan(i * 8, 8), NumberStyles.HexNumber, null, out g.Data[i]))
            {
                return null;
            }
        }
        return g;
    }

    public string Write()
    {
        StringBuilder s = new(FormattableString.Invariant($"{Left:0.######} {Top:0.######} {Pixel:0.######} {Width} {Height} "));
        foreach (uint c in Data)
        {
            s.Append(c.ToString("X8"));
        }
        return s.ToString();
    }

    // Several bitmaps of a glyph as one, of the first's pixel size.
    public static PixelGlyph? Merge(IReadOnlyList<PixelGlyph> parts)
    {
        if (parts.Count <= 1)
        {
            return parts.Count == 1 ? parts[0].Copy() : null;
        }
        double pixel = parts[0].Pixel;
        double left = parts.Min(b => b.Left), top = parts.Max(b => b.Top);
        int w = (int)Math.Ceiling(parts.Max(b => (b.Left - left) / pixel + b.Width) - 0.01);
        int h = (int)Math.Ceiling(parts.Max(b => (top - b.Top) / pixel + b.Height) - 0.01);
        PixelGlyph g = new(Math.Min(Most, w), Math.Min(Most, h), left, top, pixel);
        foreach (PixelGlyph b in parts)
        {
            int dx = (int)Math.Round((b.Left - left) / pixel), dy = (int)Math.Round((top - b.Top) / pixel);
            for (int y = 0; y < b.Height; y++)
                for (int x = 0; x < b.Width; x++)
                    if (Ink(b[x, y])) g[x + dx, y + dy] = b[x, y];
        }
        return g;
    }

    // Its ink as squares, an outline as --list gives it: what the font window draws.
    public string ToPath()
    {
        StringBuilder s = new();
        for (int y = 0; y < Height; y++)
        {
            for (int x = 0; x < Width;)
            {
                if (!Ink(this[x, y]))
                {
                    x++;
                    continue;
                }
                int to = x;
                while (to < Width && Ink(this[to, y])) to++;
                double l = Left + x * Pixel, r = Left + to * Pixel, t = Top - y * Pixel, u = t - Pixel;
                s.Append(FormattableString.Invariant($"M{l:0.####} {t:0.####}L{r:0.####} {t:0.####}L{r:0.####} {u:0.####}L{l:0.####} {u:0.####}Z"));
                x = to;
            }
        }
        return s.ToString();
    }

    // Larger by so many pixels on each side (or smaller, if less than 0), its pixels staying where they are.
    public void Grow(int left, int top, int right, int bottom)
    {
        int w = Math.Clamp(Width + left + right, 1, Most), h = Math.Clamp(Height + top + bottom, 1, Most);
        uint[] data = new uint[w * h];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                data[y * w + x] = this[x - left, y - top];
        Data = data;
        Width = w;
        Height = h;
        Left -= left * Pixel;
        Top += top * Pixel;
    }

    // Grown to have (x, y), if it can be; where that is afterwards.
    public (int X, int Y) Reach(int x, int y)
    {
        int l = Math.Max(0, -x), t = Math.Max(0, -y), r = Math.Max(0, x - Width + 1), b = Math.Max(0, y - Height + 1);
        l = Math.Min(l, Most - Width);
        r = Math.Min(r, Most - Width - l);
        t = Math.Min(t, Most - Height);
        b = Math.Min(b, Most - Height - t);
        if (l + t + r + b > 0)
        {
            Grow(l, t, r, b);
        }
        return (x + l, y + t);
    }

    // An outline drawn in pixels, by how much of each it covers (16 places in each): those at least half covered, or,
    // soft, each as see-through as it is uncovered, in AlphaSteps. Fitted, it is first moved and stretched a little so
    // that its straight edges and its tops and bottoms are on the pixels' edges, as a font's hinting does: stems as
    // wide as each other, corners square, nothing half a pixel thick.
    public static PixelGlyph FromOutline(IReadOnlyList<List<Node>> shapes, double pixel, double ascent, double descent, double advance, uint colour,
                                         bool soft = false, bool fit = false)
    {
        // Each shape as a line round it, its curves in short straight pieces.
        List<List<Point>> rounds = [];
        foreach (List<Node> s in shapes.Where(s => s.Count > 1))
        {
            List<Point> round = [];
            for (int i = 0; i < s.Count; i++)
            {
                Node end = s[(i + 1) % s.Count];
                int steps = end.Kind >= 2 ? 16 : 1;
                for (int k = 0; k < steps; k++)
                {
                    round.Add(OutlineView.At(s[i].P, end, (double)k / steps));
                }
            }
            rounds.Add(round);
        }
        if (fit)
        {
            Func<double, double> fx = Fitting(rounds, pixel, true), fy = Fitting(rounds, pixel, false);
            rounds = rounds.Select(r => r.Select(p => new Point(fx(p.X), fy(p.Y))).ToList()).ToList();
        }
        List<(Point A, Point B)> edges = [];
        foreach (List<Point> r in rounds)
        {
            for (int i = 0; i < r.Count; i++) edges.Add((r[i], r[(i + 1) % r.Count]));
        }
        double top = ascent, bottom = descent, left = 0, right = Math.Max(advance, pixel);
        foreach ((Point a, _) in edges)
        {
            top = Math.Max(top, a.Y);
            bottom = Math.Min(bottom, a.Y);
            left = Math.Min(left, a.X);
            right = Math.Max(right, a.X);
        }
        left = Math.Floor(left / pixel) * pixel;
        top = Math.Ceiling(top / pixel - 0.001) * pixel;
        int w = Math.Clamp((int)Math.Ceiling((right - left) / pixel - 0.001), 1, Most);
        int h = Math.Clamp((int)Math.Ceiling((top - bottom) / pixel - 0.001), 1, Most);
        PixelGlyph g = new(w, h, left, top, pixel);
        const int Across = 4;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                int inside = 0;
                for (int sy = 0; sy < Across; sy++)
                {
                    double py = top - (y + (sy + 0.5) / Across) * pixel;
                    for (int sx = 0; sx < Across; sx++)
                    {
                        if (Inside(edges, left + (x + (sx + 0.5) / Across) * pixel, py)) inside++;
                    }
                }
                double covered = (double)inside / (Across * Across);
                if (soft)
                {
                    uint alpha = (uint)Math.Round(Math.Round(covered * AlphaSteps) * 255 / AlphaSteps);
                    if (alpha > 0) g[x, y] = (colour & 0xFFFFFF) | (alpha * (colour >> 24) / 255) << 24;
                }
                else if (covered >= 0.5)
                {
                    g[x, y] = colour;
                }
            }
        }
        return g;
    }

    // Where an outline is moved to across (or up), to fit the pixels: the places that matter are those of its straight
    // edges along the other way (a stem's sides, a bar's top and bottom) and where it turns back (the top of an O), with
    // the baseline and the pen; each goes to the nearest pixel's edge, and what is between them is stretched to fit.
    // Two places a pixel or more apart stay at least a pixel apart, so no stroke is lost.
    private static Func<double, double> Fitting(List<List<Point>> rounds, double pixel, bool across)
    {
        double Along(Point p) => across ? p.X : p.Y;
        double Other(Point p) => across ? p.Y : p.X;
        List<double> stops = across ? [] : [0];   // the baseline, up and down; across, the glyph is placed by its own edges
        foreach (List<Point> r in rounds)
        {
            int n = r.Count;
            for (int i = 0; i < n; i++)
            {
                Point before = r[(i - 1 + n) % n], here = r[i], next = r[(i + 1) % n];
                // A straight edge the other way, at least a third of a pixel long.
                if (Math.Abs(Along(next) - Along(here)) < pixel * 0.02 && Math.Abs(Other(next) - Other(here)) > pixel / 3)
                {
                    stops.Add((Along(here) + Along(next)) / 2);
                }
                // Turning back.
                double d0 = Along(here) - Along(before), d1 = Along(next) - Along(here);
                if (d0 * d1 < 0)
                {
                    stops.Add(Along(here));
                }
            }
        }
        stops.Sort();
        List<double> from = [];
        foreach (double s in stops)
        {
            if (from.Count == 0 || s - from[^1] > pixel * 0.05) from.Add(s);
        }
        // Up and down, each place to the nearest pixel's edge from the baseline, so that letters' heights agree. Across,
        // the glyph's width is made whole pixels, and each place rounded from the side of it nearer: an O's two sides
        // alike.
        if (from.Count == 0) return v => v;
        double first = from[0], last = from[^1];
        double left = Math.Round(first / pixel) * pixel, right = left + Math.Max(pixel, Math.Round((last - first) / pixel) * pixel);
        double[] to = new double[from.Count];
        for (int i = 0; i < from.Count; i++)
        {
            to[i] = !across ? Math.Round(from[i] / pixel) * pixel
                  : from[i] - first <= last - from[i] ? left + Math.Round((from[i] - first) / pixel) * pixel
                  : right - Math.Round((last - from[i]) / pixel) * pixel;
        }
        // A stroke, two places half a pixel to two and a half apart, keeps its width rounded once, not its two sides
        // each: its outer side where it was put, its inner as far from it as the stroke is wide.
        double middle = (first + last) / 2;
        for (int i = 0; i + 1 < from.Count; i++)
        {
            double gap = from[i + 1] - from[i];
            if (gap < pixel * 0.5 || gap >= pixel * 2.5) continue;
            double wide = Math.Max(1, Math.Round(gap / pixel)) * pixel;
            if (Math.Abs(from[i + 1] - middle) > Math.Abs(from[i] - middle)) to[i] = to[i + 1] - wide;
            else to[i + 1] = to[i] + wide;
            i++;
        }
        for (int i = 0; i < from.Count; i++)
        {
            if (i > 0)
            {
                if (from[i] - from[i - 1] >= pixel * 0.75 && to[i] < to[i - 1] + pixel) to[i] = to[i - 1] + pixel;
                else if (to[i] < to[i - 1]) to[i] = to[i - 1];
            }
        }
        return v =>
        {
            if (from.Count == 1) return v + to[0] - from[0];
            if (v <= from[0]) return v - from[0] + to[0];
            if (v >= from[^1]) return v - from[^1] + to[^1];
            int i = from.BinarySearch(v);
            if (i >= 0) return to[i];
            i = ~i;
            double t = (v - from[i - 1]) / (from[i] - from[i - 1]);
            return to[i - 1] + (to[i] - to[i - 1]) * t;
        };
    }

    // Whether a place is inside an outline: its edges going round it, any number of times either way.
    private static bool Inside(List<(Point A, Point B)> edges, double px, double py)
    {
        int winding = 0;
        foreach ((Point a, Point b) in edges)
        {
            if (a.Y <= py && b.Y > py && Cross(a, b, px, py) > 0) winding++;
            else if (a.Y > py && b.Y <= py && Cross(a, b, px, py) < 0) winding--;
        }
        return winding != 0;
    }

    private static double Cross(Point a, Point b, double x, double y) => (b.X - a.X) * (y - a.Y) - (x - a.X) * (b.Y - a.Y);

    public const int AlphaSteps = 4;   // a picture's alpha, kept as clear, a quarter, a half, three quarters and solid

    // A picture as pixels, so many rows high, kept in proportion; at most so many colours, alpha among them. SSFN's
    // colour map has an alpha for each colour, which ssfn blends with.
    public static PixelGlyph FromImage(uint[] image, int iw, int ih, int rows, double pixel, double top, int colours)
    {
        rows = Math.Clamp(rows, 1, Math.Min(Most, ih));
        int w = Math.Clamp((int)Math.Round((double)iw * rows / ih), 1, Most);
        PixelGlyph g = new(w, rows, 0, top, pixel);
        // Each pixel is the picture's under it, each of those weighed by how much of it is under: the same on both
        // sides, however many of the picture's make one of the glyph's.
        double sx = (double)iw / w, sy = (double)ih / rows;
        for (int y = 0; y < rows; y++)
        {
            double top0 = y * sy, top1 = (y + 1) * sy;
            for (int x = 0; x < w; x++)
            {
                double left0 = x * sx, left1 = (x + 1) * sx;
                double a = 0, r = 0, gr = 0, b = 0, n = 0;
                for (int py = (int)top0; py < Math.Min(ih, (int)Math.Ceiling(top1)); py++)
                {
                    double wy = Math.Min(py + 1, top1) - Math.Max(py, top0);
                    for (int px = (int)left0; px < Math.Min(iw, (int)Math.Ceiling(left1)); px++)
                    {
                        double weight = wy * (Math.Min(px + 1, left1) - Math.Max(px, left0));
                        if (weight <= 0) continue;
                        uint c = image[py * iw + px];
                        double alpha = (c >> 24) / 255.0 * weight;
                        a += alpha;
                        r += (c >> 16 & 255) * alpha;
                        gr += (c >> 8 & 255) * alpha;
                        b += (c & 255) * alpha;
                        n += weight;
                    }
                }
                // Its alpha in so many steps, so that soft edges cost few of the font's 254 colours.
                uint kept = n > 0 ? (uint)Math.Round(Math.Round(a / n * AlphaSteps) * 255 / AlphaSteps) : 0;
                if (kept > 0)
                {
                    g[x, y] = kept << 24 | (uint)Math.Round(r / a) << 16 | (uint)Math.Round(gr / a) << 8 | (uint)Math.Round(b / a);
                }
            }
        }
        g.Reduce(colours);
        return g;
    }

    // At most so many colours: the closest of a median cut's.
    public void Reduce(int colours)
    {
        List<uint> inks = Data.Where(Ink).Distinct().ToList();
        if (colours < 1 || inks.Count <= colours)
        {
            return;
        }
        List<List<uint>> boxes = [inks];
        while (boxes.Count < colours)
        {
            // The box spread widest, cut at its middle along that channel.
            int best = -1, channel = 0, spread = 0;
            for (int i = 0; i < boxes.Count; i++)
            {
                if (boxes[i].Count < 2) continue;
                for (int k = 0; k < 32; k += 8)
                {
                    int lo = boxes[i].Min(c => (int)(c >> k & 255)), hi = boxes[i].Max(c => (int)(c >> k & 255));
                    if (hi - lo > spread) { spread = hi - lo; best = i; channel = k; }
                }
            }
            if (best < 0) break;
            List<uint> box = boxes[best].OrderBy(c => c >> channel & 255).ToList();
            boxes[best] = box[..(box.Count / 2)];
            boxes.Add(box[(box.Count / 2)..]);
        }
        Dictionary<uint, uint> to = [];
        foreach (List<uint> box in boxes)
        {
            uint mean = 0;   // alpha too, so a soft edge stays soft
            for (int k = 0; k < 32; k += 8) mean |= (uint)Math.Round(box.Average(c => (double)(c >> k & 255))) << k;
            foreach (uint c in box) to[c] = mean;
        }
        for (int i = 0; i < Data.Length; i++)
        {
            if (Ink(Data[i])) Data[i] = to[Data[i]];
        }
    }

    // How alike two colours are, 0 to 100: 100 the same. See-through is alike only to see-through.
    public static double Likeness(uint a, uint b)
    {
        if (!Ink(a) || !Ink(b)) return Ink(a) == Ink(b) ? 100 : 0;
        int most = 0;
        for (int k = 0; k < 32; k += 8) most = Math.Max(most, Math.Abs((int)(a >> k & 255) - (int)(b >> k & 255)));
        return 100 - most * 100.0 / 255;
    }

    // The pixels like the one at (x, y), within so much closeness (as a percentage, 0 only the same colour): those
    // touching it, or all of them.
    public bool[] Like(int x, int y, double closeness, bool touching)
    {
        bool[] chosen = new bool[Data.Length];
        uint at = this[x, y];
        double want = 100 - closeness;
        if (!touching)
        {
            for (int i = 0; i < Data.Length; i++) chosen[i] = Likeness(Data[i], at) >= want;
            return chosen;
        }
        Stack<(int, int)> next = new();
        next.Push((x, y));
        while (next.Count > 0)
        {
            (int px, int py) = next.Pop();
            if (px < 0 || py < 0 || px >= Width || py >= Height || chosen[py * Width + px] || Likeness(this[px, py], at) < want) continue;
            chosen[py * Width + px] = true;
            next.Push((px + 1, py));
            next.Push((px - 1, py));
            next.Push((px, py + 1));
            next.Push((px, py - 1));
        }
        return chosen;
    }

    // --- Effects. Each changes the pixels chosen, or all of them if none are. ---

    private bool In(bool[]? chosen, int i) => chosen is null || chosen.Length != Data.Length || chosen[i];

    public static uint Mix(uint a, uint b, double t)
    {
        uint c = 0;
        for (int k = 0; k < 32; k += 8)
        {
            c |= (uint)Math.Round((a >> k & 255) * (1 - t) + (b >> k & 255) * t) << k;
        }
        return c;
    }

    // From one colour to another, over the ink from its top to its bottom (or left to right), keeping its alpha.
    public void Gradient(uint from, uint to, bool across, bool[]? chosen)
    {
        int lo = int.MaxValue, hi = int.MinValue;
        for (int i = 0; i < Data.Length; i++)
        {
            if (!Ink(Data[i]) || !In(chosen, i)) continue;
            int v = across ? i % Width : i / Width;
            lo = Math.Min(lo, v);
            hi = Math.Max(hi, v);
        }
        for (int i = 0; i < Data.Length; i++)
        {
            if (!Ink(Data[i]) || !In(chosen, i)) continue;
            int v = across ? i % Width : i / Width;
            uint c = Mix(from, to, hi > lo ? (double)(v - lo) / (hi - lo) : 0);
            Data[i] = (Data[i] & 0xFF000000u) | (c & 0xFFFFFF);
        }
    }

    // From one colour at a height of the line to another at a lower one, above and below kept at the ends: the same
    // bands on every glyph of a font.
    public void GradientBetween(uint from, uint to, double top, double bottom, bool[]? chosen)
    {
        for (int i = 0; i < Data.Length; i++)
        {
            if (!Ink(Data[i]) || !In(chosen, i)) continue;
            double y = Top - (i / Width + 0.5) * Pixel;
            double t = top > bottom ? Math.Clamp((top - y) / (top - bottom), 0, 1) : 0;
            uint c = Mix(from, to, t);
            Data[i] = (Data[i] & 0xFF000000u) | (c & 0xFFFFFF);
        }
    }

    public void Colour(uint colour, bool[]? chosen)
    {
        for (int i = 0; i < Data.Length; i++)
        {
            if (Ink(Data[i]) && In(chosen, i)) Data[i] = colour;
        }
    }

    public void Clear(bool[]? chosen)
    {
        for (int i = 0; i < Data.Length; i++)
        {
            if (In(chosen, i)) Data[i] = 0;
        }
    }

    // A pixel's worth of a colour round the ink, the glyph grown to have room.
    public void Outline(uint colour, bool[]? chosen)
    {
        PixelGlyph before = Copy();
        bool[]? was = chosen;
        Grow(1, 1, 1, 1);
        for (int y = 0; y < Height; y++)
            for (int x = 0; x < Width; x++)
            {
                if (Ink(this[x, y])) continue;
                bool near = false;
                for (int dy = -1; dy <= 1 && !near; dy++)
                    for (int dx = -1; dx <= 1 && !near; dx++)
                    {
                        int bx = x + dx - 1, by = y + dy - 1;
                        near = Ink(before[bx, by]) && (was is null || was.Length != before.Data.Length || bx >= 0 && by >= 0 && bx < before.Width && by < before.Height && was[by * before.Width + bx]);
                    }
                if (near) this[x, y] = colour;
            }
    }

    // A copy of the ink in a colour, behind it, so far down and right.
    public void Shadow(uint colour, int dx, int dy, bool[]? chosen)
    {
        PixelGlyph before = Copy();
        Grow(Math.Max(0, -dx), Math.Max(0, -dy), Math.Max(0, dx), Math.Max(0, dy));
        int ox = Math.Max(0, -dx), oy = Math.Max(0, -dy);
        for (int y = 0; y < before.Height; y++)
            for (int x = 0; x < before.Width; x++)
            {
                int i = y * before.Width + x;
                if (Ink(before.Data[i]) && (chosen is null || chosen.Length != before.Data.Length || chosen[i]) && !Ink(this[x + ox + dx, y + oy + dy]))
                {
                    this[x + ox + dx, y + oy + dy] = colour;
                }
            }
    }

    // Each stroke a pixel wider, to the right.
    public void Thicker(bool[]? chosen)
    {
        PixelGlyph before = Copy();
        Grow(0, 0, 1, 0);
        for (int y = 0; y < before.Height; y++)
            for (int x = 0; x < before.Width; x++)
            {
                int i = y * before.Width + x;
                if (Ink(before.Data[i]) && (chosen is null || chosen.Length != before.Data.Length || chosen[i]) && !Ink(this[x + 1, y]))
                {
                    this[x + 1, y] = before.Data[i];
                }
            }
    }

    public void Flip(bool across)
    {
        uint[] data = new uint[Data.Length];
        for (int y = 0; y < Height; y++)
            for (int x = 0; x < Width; x++)
                data[y * Width + x] = across ? this[Width - 1 - x, y] : this[x, Height - 1 - y];
        Data = data;
    }

    // Turned a quarter, right (clockwise) or left: as wide as it was high.
    public PixelGlyph Rotated(bool right)
    {
        int w = Height, h = Width;
        uint[] data = new uint[Data.Length];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                data[y * w + x] = right ? this[y, Height - 1 - x] : this[Width - 1 - y, x];
        return new PixelGlyph(w, h, Left, h * Pixel, Pixel) { Data = data };
    }

    // The pixels of a picture, unpremultiplied 0xAARRGGBB.
    public static (uint[] Pixels, int Width, int Height) Read(Bitmap bitmap)
    {
        PixelSize size = bitmap.PixelSize;
        using WriteableBitmap copy = new(size, new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Unpremul);
        uint[] pixels = new uint[size.Width * size.Height];
        using (ILockedFramebuffer frame = copy.Lock())
        {
            bitmap.CopyPixels(frame);
            int[] row = new int[size.Width];
            for (int y = 0; y < size.Height; y++)
            {
                Marshal.Copy(frame.Address + y * frame.RowBytes, row, 0, size.Width);
                for (int x = 0; x < size.Width; x++) pixels[y * size.Width + x] = (uint)row[x];
            }
        }
        return (pixels, size.Width, size.Height);
    }

    public static bool TryColour(string? text, out uint colour)
    {
        colour = 0;
        string t = (text ?? "").Trim().TrimStart('#');
        if (t.Length == 6 && uint.TryParse(t, NumberStyles.HexNumber, null, out uint rgb))
        {
            colour = 0xFF000000u | rgb;
            return true;
        }
        return t.Length == 8 && uint.TryParse(t, NumberStyles.HexNumber, null, out colour);
    }
}

// A glyph's pixels, to draw on: the tools of a paint program, in a font's terms.
public sealed class PixelView : Control
{
    public enum Tool { Pen, Eraser, Fill, Pick, Wand, Box }

    public PixelGlyph Pixels = new(8, 16, 0, 0.75, 1.0 / 16);
    public double Advance = 0.5, Ascent = 0.8, Descent = -0.2;
    public bool Glyph { get; set; } = true;   // a glyph's lines and advance, and growing as it is drawn beyond; not for a picture
    public Tool Using = Tool.Pen;
    public uint Colour = 0xFFFFFFFFu;
    public double Closeness = 10;      // the wand's and fill's, a percentage
    public bool Touching = true;       // the wand's: only pixels touching, or all alike
    public bool[]? Chosen;             // pixels chosen, or null for none
    public event Action? Changing;     // before a change, to be undone
    public event Action? Changed;
    public event Action<uint>? Picked; // a colour taken by the picker

    private double _zoom = 1;
    private Vector _pan;
    private bool _drawing, _draggingAdvance, _panning, _erasing;
    private Point _panFrom;
    private (int X, int Y) _boxFrom, _boxTo;
    private bool _boxing;

    public PixelView()
    {
        Focusable = true;
        ClipToBounds = true;
    }

    private double Scale
    {
        get
        {
            // A glyph has room about it, for its lines and advance; a picture fills the view, but for a little edge.
            double high = Math.Max(Ascent - Descent, Pixels.Height * Pixels.Pixel) * (Glyph ? 1.3 : 1.04);
            double wide = Math.Max(Math.Max(Advance, 0.4), Pixels.Left + Pixels.Width * Pixels.Pixel) * (Glyph ? 1.5 : 1.04);
            return Math.Min(Bounds.Width / wide, Bounds.Height / high) * _zoom;
        }
    }
    private Point Origin => new Point(Bounds.Width / 2 - Advance / 2 * Scale, Bounds.Height / 2 + (Ascent + Descent) / 2 * Scale) + _pan;
    private Point ToView(double x, double y) => new(Origin.X + x * Scale, Origin.Y - y * Scale);

    // The pixel under a point of the view, which may be outside the glyph.
    public (int X, int Y) PixelAt(Point v)
    {
        double x = (v.X - Origin.X) / Scale, y = (Origin.Y - v.Y) / Scale;
        return ((int)Math.Floor((x - Pixels.Left) / Pixels.Pixel), (int)Math.Floor((Pixels.Top - y) / Pixels.Pixel));
    }

    private Rect CellRect(int x, int y)
    {
        Point a = ToView(Pixels.Left + x * Pixels.Pixel, Pixels.Top - y * Pixels.Pixel);
        double s = Pixels.Pixel * Scale;
        return new Rect(a.X, a.Y, s, s);
    }

    private static readonly IBrush Back = new SolidColorBrush(Color.Parse("#0E1320"));
    private static readonly IBrush Canvas = new SolidColorBrush(Color.Parse("#161D2E"));
    private static readonly IBrush Canvas2 = new SolidColorBrush(Color.Parse("#1B2336"));
    private static readonly IPen Grid = new Pen(new SolidColorBrush(Color.Parse("#232C42")), 1);
    private static readonly IPen Guide = new Pen(new SolidColorBrush(Color.Parse("#2A3550")), 1);
    private static readonly IPen Base = new Pen(new SolidColorBrush(Color.Parse("#4A5A80")), 1);
    private static readonly IPen AdvancePen = new Pen(new SolidColorBrush(Color.Parse("#F2A65A")), 1.5);
    private static readonly IBrush ChosenFill = new SolidColorBrush(Color.Parse("#40458CF5"));
    private static readonly IPen ChosenEdge = new Pen(new SolidColorBrush(Color.Parse("#7FB0FF")), 1.5, new DashStyle([3, 2], 0));

    public override void Render(DrawingContext context)
    {
        context.FillRectangle(Back, new Rect(Bounds.Size));
        PixelGlyph g = Pixels;
        double s = g.Pixel * Scale;
        for (int y = 0; y < g.Height; y++)
            for (int x = 0; x < g.Width; x++)
            {
                uint c = g[x, y];
                Rect r = CellRect(x, y);
                context.FillRectangle((x + y) % 2 == 0 ? Canvas : Canvas2, r);
                if (PixelGlyph.Ink(c))
                {
                    context.FillRectangle(new SolidColorBrush(Color.FromUInt32(c)), r);
                }
            }
        if (s >= 6)
        {
            for (int x = 0; x <= g.Width; x++) context.DrawLine(Grid, CellRect(x, 0).TopLeft, CellRect(x, g.Height).TopLeft);
            for (int y = 0; y <= g.Height; y++) context.DrawLine(Grid, CellRect(0, y).TopLeft, CellRect(g.Width, y).TopLeft);
        }
        if (Glyph)
        {
            foreach (double y in new[] { Ascent, Descent })
            {
                context.DrawLine(Guide, new Point(0, ToView(0, y).Y), new Point(Bounds.Width, ToView(0, y).Y));
            }
            context.DrawLine(Base, new Point(0, ToView(0, 0).Y), new Point(Bounds.Width, ToView(0, 0).Y));
            context.DrawLine(Guide, new Point(ToView(0, 0).X, 0), new Point(ToView(0, 0).X, Bounds.Height));
            double ax = ToView(Advance, 0).X;
            context.DrawLine(AdvancePen, new Point(ax, 0), new Point(ax, Bounds.Height));
        }
        if (Chosen is { } chosen && chosen.Length == g.Data.Length)
        {
            for (int y = 0; y < g.Height; y++)
                for (int x = 0; x < g.Width; x++)
                {
                    if (!chosen[y * g.Width + x]) continue;
                    Rect r = CellRect(x, y);
                    context.FillRectangle(ChosenFill, r);
                    // Its edge, where a chosen pixel meets one that isn't.
                    bool Out(int px, int py) => px < 0 || py < 0 || px >= g.Width || py >= g.Height || !chosen[py * g.Width + px];
                    if (Out(x, y - 1)) context.DrawLine(ChosenEdge, r.TopLeft, r.TopRight);
                    if (Out(x, y + 1)) context.DrawLine(ChosenEdge, r.BottomLeft, r.BottomRight);
                    if (Out(x - 1, y)) context.DrawLine(ChosenEdge, r.TopLeft, r.BottomLeft);
                    if (Out(x + 1, y)) context.DrawLine(ChosenEdge, r.TopRight, r.BottomRight);
                }
        }
        if (_boxing)
        {
            Rect a = CellRect(Math.Min(_boxFrom.X, _boxTo.X), Math.Min(_boxFrom.Y, _boxTo.Y));
            Rect b = CellRect(Math.Max(_boxFrom.X, _boxTo.X), Math.Max(_boxFrom.Y, _boxTo.Y));
            context.DrawRectangle(ChosenFill, ChosenEdge, a.Union(b));
        }
    }

    private bool Allowed(int x, int y) => Chosen is not { } c || c.Length != Pixels.Data.Length || x >= 0 && y >= 0 && x < Pixels.Width && y < Pixels.Height && c[y * Pixels.Width + x];

    // A pixel painted or rubbed out; painting outside grows the glyph, as long as nothing is chosen.
    private void Paint(Point v, bool erase)
    {
        (int x, int y) = PixelAt(v);
        if (!erase && Chosen is null && Glyph)
        {
            (x, y) = Pixels.Reach(x, y);
        }
        if (x < 0 || y < 0 || x >= Pixels.Width || y >= Pixels.Height) return;
        if (!Allowed(x, y)) return;
        uint want = erase ? 0 : Colour;
        if (Pixels[x, y] != want)
        {
            Pixels[x, y] = want;
            InvalidateVisual();
            Changed?.Invoke();
        }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        Focus();
        PointerPoint point = e.GetCurrentPoint(this);
        Point v = point.Position;
        if (point.Properties.IsMiddleButtonPressed)
        {
            _panning = true;
            _panFrom = v;
            e.Pointer.Capture(this);
            return;
        }
        if (Glyph && point.Properties.IsLeftButtonPressed && Math.Abs(v.X - ToView(Advance, 0).X) < 5)
        {
            Changing?.Invoke();
            _draggingAdvance = true;
            e.Pointer.Capture(this);
            return;
        }
        (int x, int y) = PixelAt(v);
        bool right = point.Properties.IsRightButtonPressed;
        bool adding = e.KeyModifiers.HasFlag(KeyModifiers.Shift);
        switch (right && Using is Tool.Pen or Tool.Fill ? Tool.Eraser : Using)
        {
            case Tool.Pen:
            case Tool.Eraser:
                Changing?.Invoke();
                _drawing = true;
                _erasing = right || Using == Tool.Eraser;
                Paint(v, _erasing);
                e.Pointer.Capture(this);
                break;
            case Tool.Fill:
                if (x < 0 || y < 0 || x >= Pixels.Width || y >= Pixels.Height) break;
                Changing?.Invoke();
                bool[] like = Pixels.Like(x, y, Closeness, true);
                for (int i = 0; i < like.Length; i++)
                {
                    if (like[i] && Allowed(i % Pixels.Width, i / Pixels.Width)) Pixels.Data[i] = Colour;
                }
                InvalidateVisual();
                Changed?.Invoke();
                break;
            case Tool.Pick:
                if (PixelGlyph.Ink(Pixels[x, y]))
                {
                    Colour = Pixels[x, y];
                    Picked?.Invoke(Colour);
                }
                break;
            case Tool.Wand:
                if (x < 0 || y < 0 || x >= Pixels.Width || y >= Pixels.Height)
                {
                    Chosen = null;
                }
                else
                {
                    bool[] chosen = Pixels.Like(x, y, Closeness, Touching);
                    if (adding && Chosen is { } had && had.Length == chosen.Length)
                    {
                        for (int i = 0; i < chosen.Length; i++) chosen[i] |= had[i];
                    }
                    Chosen = chosen;
                }
                InvalidateVisual();
                Changed?.Invoke();
                break;
            case Tool.Box:
                _boxing = true;
                _boxFrom = _boxTo = (x, y);
                if (!adding) Chosen = null;
                e.Pointer.Capture(this);
                InvalidateVisual();
                break;
        }
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        Point v = e.GetPosition(this);
        if (_panning)
        {
            _pan += v - _panFrom;
            _panFrom = v;
            InvalidateVisual();
        }
        else if (_draggingAdvance)
        {
            double a = Math.Max(0, Math.Round((v.X - Origin.X) / Scale / Pixels.Pixel) * Pixels.Pixel);
            if (a != Advance)
            {
                Advance = Math.Round(a, 4);
                InvalidateVisual();
                Changed?.Invoke();
            }
        }
        else if (_drawing)
        {
            Paint(v, _erasing);
        }
        else if (_boxing)
        {
            _boxTo = PixelAt(v);
            InvalidateVisual();
        }
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_boxing)
        {
            ChooseBox(_boxFrom, _boxTo);
            _boxing = false;
            InvalidateVisual();
            Changed?.Invoke();
        }
        _drawing = _draggingAdvance = _panning = false;
        e.Pointer.Capture(null);
    }

    public void ChooseBox((int X, int Y) from, (int X, int Y) to)
    {
        bool[] chosen = Chosen is { } had && had.Length == Pixels.Data.Length ? had : new bool[Pixels.Data.Length];
        for (int y = Math.Max(0, Math.Min(from.Y, to.Y)); y <= Math.Min(Pixels.Height - 1, Math.Max(from.Y, to.Y)); y++)
            for (int x = Math.Max(0, Math.Min(from.X, to.X)); x <= Math.Min(Pixels.Width - 1, Math.Max(from.X, to.X)); x++)
                chosen[y * Pixels.Width + x] = true;
        Chosen = chosen.Any(c => c) ? chosen : null;
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        _zoom = Math.Clamp(_zoom * (e.Delta.Y > 0 ? 1.15 : 1 / 1.15), 0.3, 12);
        InvalidateVisual();
        e.Handled = true;
    }
}
