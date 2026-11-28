using System.Globalization;
using System.Text;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;

namespace NexgenCook;

// A point of an outline, and the segment that ends at it: a line, a curve with one control (quadratic, as TrueType's) or
// with two (cubic, as OpenType's). The first of a shape only starts it; each shape closes back to its first point.
public sealed class Node
{
    public int Kind;   // 0 the start, 1 a line, 2 a curve, 3 a cubic curve
    public Point P, C1, C2;
    public Node Copy() => new() { Kind = Kind, P = P, C1 = C1, C2 = C2 };
}

// A glyph's outline as cook font --list writes it, in line units with y up from the baseline, and back.
public static class OutlineText
{
    public static List<List<Node>> Parse(string text)
    {
        List<List<Node>> shapes = [];
        int at = 0;
        bool Number(out double v)
        {
            while (at < text.Length && (text[at] == ' ' || text[at] == ',')) at++;
            int start = at;
            while (at < text.Length && (char.IsDigit(text[at]) || text[at] is '-' or '+' or '.' or 'e' or 'E')) at++;
            return double.TryParse(text.AsSpan(start, at - start), NumberStyles.Float, CultureInfo.InvariantCulture, out v);
        }
        while (at < text.Length)
        {
            char c = text[at++];
            if (c is ' ' or 'Z' or 'z')
            {
                continue;
            }
            Node n = new();
            double x, y, a, b, d, e;
            switch (c)
            {
                case 'M' when Number(out x) && Number(out y):
                    shapes.Add([]);
                    n.Kind = 0; n.P = new Point(x, y);
                    break;
                case 'L' when Number(out x) && Number(out y):
                    n.Kind = 1; n.P = new Point(x, y);
                    break;
                case 'Q' when Number(out a) && Number(out b) && Number(out x) && Number(out y):
                    n.Kind = 2; n.C1 = new Point(a, b); n.P = new Point(x, y);
                    break;
                case 'C' when Number(out a) && Number(out b) && Number(out d) && Number(out e) && Number(out x) && Number(out y):
                    n.Kind = 3; n.C1 = new Point(a, b); n.C2 = new Point(d, e); n.P = new Point(x, y);
                    break;
                default:
                    return shapes;
            }
            if (shapes.Count > 0)
            {
                shapes[^1].Add(n);
            }
        }
        // A last point on the first, as TrueType's often are, is the closing itself.
        foreach (List<Node> s in shapes)
        {
            if (s.Count > 2 && s[^1].Kind == 1 && s[^1].P == s[0].P)
            {
                s.RemoveAt(s.Count - 1);
            }
        }
        return shapes;
    }

    public static string Write(IEnumerable<List<Node>> shapes)
    {
        StringBuilder t = new();
        string N(double v) => Math.Round(v, 4).ToString("0.####", CultureInfo.InvariantCulture);
        foreach (List<Node> s in shapes.Where(s => s.Count > 1))
        {
            foreach (Node n in s)
            {
                t.Append(n.Kind switch
                {
                    0 => $"M{N(n.P.X)} {N(n.P.Y)}",
                    1 => $"L{N(n.P.X)} {N(n.P.Y)}",
                    2 => $"Q{N(n.C1.X)} {N(n.C1.Y)} {N(n.P.X)} {N(n.P.Y)}",
                    _ => $"C{N(n.C1.X)} {N(n.C1.Y)} {N(n.C2.X)} {N(n.C2.Y)} {N(n.P.X)} {N(n.P.Y)}",
                });
            }
            t.Append('Z');
        }
        return t.ToString();
    }
}

// The outline, large, to change by hand: points and controls dragged, segments chosen, split and changed in kind,
// shapes drawn point by point, and the advance moved.
public sealed class OutlineView : Control
{
    public List<List<Node>> Shapes = [];
    public double Advance = 0.5, Ascent = 0.8, Descent = -0.2;
    // What is chosen: a shape, its point, and which part of it (0 the point, 1 and 2 its controls).
    public int Shape = -1, Index = -1, Part;
    public bool Drawing;          // adding points to a new shape, the last of Shapes
    public event Action? Changing;   // before a change, to be undone
    public event Action? Changed;

    private double _zoom = 1;
    private Vector _pan;
    private bool _dragging, _draggingAdvance, _panning;
    private Point _panFrom;

    public OutlineView()
    {
        Focusable = true;
        ClipToBounds = true;
    }

    // Line units to the view and back.
    private double Scale
    {
        get
        {
            double high = (Ascent - Descent) * 1.5, wide = Math.Max(Advance, 0.4) * 1.6;
            return Math.Min(Bounds.Width / wide, Bounds.Height / high) * _zoom;
        }
    }
    private Point Origin => new Point(Bounds.Width / 2 - Advance / 2 * Scale, Bounds.Height / 2 + (Ascent + Descent) / 2 * Scale) + _pan;
    public Point ToView(Point p) => new(Origin.X + p.X * Scale, Origin.Y - p.Y * Scale);
    public Point ToGlyph(Point v) => new(Math.Round((v.X - Origin.X) / Scale, 4), Math.Round((Origin.Y - v.Y) / Scale, 4));

    public Node? Chosen => Shape >= 0 && Shape < Shapes.Count && Index >= 0 && Index < Shapes[Shape].Count ? Shapes[Shape][Index] : null;

    private static readonly IBrush Fill = new SolidColorBrush(Color.Parse("#3A4E78"));
    private static readonly IPen Edge = new Pen(new SolidColorBrush(Color.Parse("#E8ECF5")), 1.5);
    private static readonly IPen Guide = new Pen(new SolidColorBrush(Color.Parse("#2A3550")), 1);
    private static readonly IPen Base = new Pen(new SolidColorBrush(Color.Parse("#4A5A80")), 1);
    private static readonly IPen AdvancePen = new Pen(new SolidColorBrush(Color.Parse("#F2A65A")), 1.5);
    private static readonly IPen Handle = new Pen(new SolidColorBrush(Color.Parse("#77809A")), 1);
    private static readonly IBrush OnCurve = new SolidColorBrush(Color.Parse("#E8ECF5"));
    private static readonly IBrush Control = new SolidColorBrush(Color.Parse("#8BD17C"));
    private static readonly IBrush Picked = new SolidColorBrush(Color.Parse("#458CF5"));

    public Geometry Geometry()
    {
        StreamGeometry g = new();
        using StreamGeometryContext c = g.Open();
        c.SetFillRule(FillRule.NonZero);
        foreach (List<Node> s in Shapes.Where(s => s.Count > 0))
        {
            c.BeginFigure(ToView(s[0].P), true);
            for (int i = 1; i <= s.Count; i++)
            {
                Node n = s[i % s.Count];
                if (i == s.Count)
                {
                    break;   // closed by EndFigure, a straight line back
                }
                if (n.Kind == 2) c.QuadraticBezierTo(ToView(n.C1), ToView(n.P));
                else if (n.Kind == 3) c.CubicBezierTo(ToView(n.C1), ToView(n.C2), ToView(n.P));
                else c.LineTo(ToView(n.P));
            }
            c.EndFigure(true);
        }
        return g;
    }

    public override void Render(DrawingContext context)
    {
        context.FillRectangle(new SolidColorBrush(Color.Parse("#0E1320")), new Rect(Bounds.Size));
        foreach (double y in new[] { Ascent, Descent })
        {
            context.DrawLine(Guide, new Point(0, ToView(new Point(0, y)).Y), new Point(Bounds.Width, ToView(new Point(0, y)).Y));
        }
        context.DrawLine(Base, new Point(0, ToView(default).Y), new Point(Bounds.Width, ToView(default).Y));
        context.DrawLine(Guide, new Point(ToView(default).X, 0), new Point(ToView(default).X, Bounds.Height));
        double ax = ToView(new Point(Advance, 0)).X;
        context.DrawLine(AdvancePen, new Point(ax, 0), new Point(ax, Bounds.Height));
        if (Drawing)
        {
            // A shape being drawn is only its lines until it is closed.
            List<Node> s = Shapes[^1];
            for (int i = 1; i < s.Count; i++) context.DrawLine(Edge, ToView(s[i - 1].P), ToView(s[i].P));
        }
        Geometry g = Geometry();
        context.DrawGeometry(Fill, Edge, g);
        for (int si = 0; si < Shapes.Count; si++)
        {
            List<Node> s = Shapes[si];
            for (int i = 0; i < s.Count; i++)
            {
                Node n = s[i];
                Point before = ToView(s[(i - 1 + s.Count) % s.Count].P);
                if (i > 0 || !Drawing)
                {
                    if (n.Kind == 2) { context.DrawLine(Handle, before, ToView(n.C1)); context.DrawLine(Handle, ToView(n.C1), ToView(n.P)); }
                    if (n.Kind == 3) { context.DrawLine(Handle, before, ToView(n.C1)); context.DrawLine(Handle, ToView(n.C2), ToView(n.P)); }
                }
                bool chosen = si == Shape && i == Index;
                if (n.Kind >= 2) context.DrawEllipse(chosen && Part == 1 ? Picked : Control, null, ToView(n.C1), 4, 4);
                if (n.Kind == 3) context.DrawEllipse(chosen && Part == 2 ? Picked : Control, null, ToView(n.C2), 4, 4);
                Point p = ToView(n.P);
                double r = i == 0 ? 5 : 4;
                context.FillRectangle(chosen && Part == 0 ? Picked : OnCurve, new Rect(p.X - r, p.Y - r, r * 2, r * 2));
            }
        }
    }

    // The point or control under the pointer.
    private bool HitNode(Point v, out int shape, out int index, out int part)
    {
        shape = index = -1;
        part = 0;
        double best = 9;
        for (int si = 0; si < Shapes.Count; si++)
        {
            for (int i = 0; i < Shapes[si].Count; i++)
            {
                Node n = Shapes[si][i];
                foreach ((Point p, int which) in new[] { (n.P, 0), (n.C1, 1), (n.C2, 2) })
                {
                    if (which == 1 && n.Kind < 2 || which == 2 && n.Kind < 3) continue;
                    double d = Point.Distance(ToView(p), v);
                    if (d < best) { best = d; shape = si; index = i; part = which; }
                }
            }
        }
        return shape >= 0;
    }

    // The segment under the pointer: the shape, the point it ends at, and how far along it.
    private bool HitSegment(Point v, out int shape, out int index, out double t)
    {
        shape = index = -1;
        t = 0;
        double best = 7;
        for (int si = 0; si < Shapes.Count; si++)
        {
            List<Node> s = Shapes[si];
            for (int i = 0; i < s.Count; i++)
            {
                Node end = s[(i + 1) % s.Count];
                Point from = s[i].P;
                for (int k = 0; k <= 40; k++)
                {
                    double u = k / 40.0;
                    double d = Point.Distance(ToView(At(from, end, u)), v);
                    if (d < best) { best = d; shape = si; index = (i + 1) % s.Count; t = u; }
                }
            }
        }
        return shape >= 0;
    }

    public static Point At(Point from, Node n, double t)
    {
        double u = 1 - t;
        Point to = n.P;
        return n.Kind switch
        {
            2 => new Point(u * u * from.X + 2 * u * t * n.C1.X + t * t * to.X, u * u * from.Y + 2 * u * t * n.C1.Y + t * t * to.Y),
            3 => new Point(u * u * u * from.X + 3 * u * u * t * n.C1.X + 3 * u * t * t * n.C2.X + t * t * t * to.X,
                           u * u * u * from.Y + 3 * u * u * t * n.C1.Y + 3 * u * t * t * n.C2.Y + t * t * t * to.Y),
            _ => new Point(from.X + (to.X - from.X) * t, from.Y + (to.Y - from.Y) * t),
        };
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        Focus();
        Point v = e.GetPosition(this);
        PointerPointProperties props = e.GetCurrentPoint(this).Properties;
        if (props.IsRightButtonPressed || props.IsMiddleButtonPressed)
        {
            _panning = true;
            _panFrom = v;
            return;
        }
        if (Drawing)
        {
            List<Node> s = Shapes[^1];
            if (s.Count >= 3 && Point.Distance(ToView(s[0].P), v) < 9)
            {
                Drawing = false;   // closed on its first point
                Changed?.Invoke();
            }
            else
            {
                Changing?.Invoke();
                s.Add(new Node { Kind = s.Count == 0 ? 0 : 1, P = ToGlyph(v) });
                Shape = Shapes.Count - 1;
                Index = s.Count - 1;
                Part = 0;
                Changed?.Invoke();
            }
            InvalidateVisual();
            return;
        }
        if (HitNode(v, out int si, out int ni, out int part))
        {
            Shape = si; Index = ni; Part = part;
            Changing?.Invoke();
            _dragging = true;
        }
        else if (Math.Abs(v.X - ToView(new Point(Advance, 0)).X) < 6)
        {
            Changing?.Invoke();
            _draggingAdvance = true;
        }
        else if (HitSegment(v, out si, out ni, out _))
        {
            Shape = si; Index = ni; Part = 0;
        }
        else
        {
            Shape = Index = -1;
        }
        Changed?.Invoke();
        InvalidateVisual();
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
            return;
        }
        if (_draggingAdvance)
        {
            Advance = Math.Max(0, ToGlyph(v).X);
            InvalidateVisual();
            Changed?.Invoke();
            return;
        }
        if (!_dragging || Chosen is not { } n)
        {
            return;
        }
        Point g = ToGlyph(v);
        if (Part == 1) n.C1 = g;
        else if (Part == 2) n.C2 = g;
        else
        {
            // A point takes its cubic controls with it, as they belong to it.
            Vector by = g - n.P;
            n.P = g;
            if (n.Kind == 3) n.C2 += by;
            List<Node> s = Shapes[Shape];
            Node next = s[(Index + 1) % s.Count];
            if (next.Kind == 3 && s.Count > 1) next.C1 += by;
        }
        InvalidateVisual();
        Changed?.Invoke();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        _dragging = _draggingAdvance = _panning = false;
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        Point v = e.GetPosition(this);
        Point before = ToGlyph(v);
        _zoom = Math.Clamp(_zoom * (e.Delta.Y > 0 ? 1.15 : 1 / 1.15), 0.3, 12);
        // Zoomed about the pointer.
        Point after = ToView(before);
        _pan += v - after;
        InvalidateVisual();
        e.Handled = true;
    }

    protected override void OnDoubleTapped(TappedEventArgs e)
    {
        base.OnDoubleTapped(e);
        if (!Drawing && HitSegment(e.GetPosition(this), out int si, out int ni, out double t) && !HitNode(e.GetPosition(this), out _, out _, out _))
        {
            Changing?.Invoke();
            Split(si, ni, t);
            Changed?.Invoke();
            InvalidateVisual();
        }
    }

    // A segment in two at t: a point where it was, and the curve kept as it was.
    public void Split(int shape, int index, double t)
    {
        List<Node> s = Shapes[shape];
        Node end = s[index];
        Point from = s[(index - 1 + s.Count) % s.Count].P;
        Node first = new() { Kind = end.Kind == 0 ? 1 : end.Kind, P = At(from, end, t) };
        Point L(Point a, Point b, double u) => new(a.X + (b.X - a.X) * u, a.Y + (b.Y - a.Y) * u);
        if (end.Kind == 2)
        {
            first.C1 = L(from, end.C1, t);
            end.C1 = L(end.C1, end.P, t);
        }
        else if (end.Kind == 3)
        {
            Point ab = L(from, end.C1, t), bc = L(end.C1, end.C2, t), cd = L(end.C2, end.P, t);
            Point abc = L(ab, bc, t), bcd = L(bc, cd, t);
            first.C1 = ab; first.C2 = abc;
            end.C1 = bcd; end.C2 = cd;
        }
        s.Insert(index == 0 ? s.Count : index, first);
        Shape = shape;
        Index = index == 0 ? s.Count - 1 : index;
        Part = 0;
    }

    // The segment ending at the chosen point, made a line, a curve or a cubic curve, as near its shape as may be.
    public void SetKind(int kind)
    {
        if (Chosen is not { } n || Index == 0 && Shapes[Shape].Count < 2)
        {
            return;
        }
        List<Node> s = Shapes[Shape];
        Point from = s[(Index - 1 + s.Count) % s.Count].P;
        if (Index == 0)
        {
            return;   // the start: its segment is the closing line
        }
        Point L(Point a, Point b, double u) => new(a.X + (b.X - a.X) * u, a.Y + (b.Y - a.Y) * u);
        if (kind == 2)
        {
            // From a cubic, the quadratic nearest it; from a line, a control halfway, to be dragged.
            n.C1 = n.Kind == 3 ? new Point((3 * (n.C1.X + n.C2.X) - from.X - n.P.X) / 4, (3 * (n.C1.Y + n.C2.Y) - from.Y - n.P.Y) / 4)
                 : n.Kind == 2 ? n.C1 : L(from, n.P, 0.5);
        }
        else if (kind == 3)
        {
            if (n.Kind == 2) { Point q = n.C1; n.C1 = L(from, q, 2.0 / 3); n.C2 = L(n.P, q, 2.0 / 3); }
            else if (n.Kind != 3) { n.C1 = L(from, n.P, 1.0 / 3); n.C2 = L(from, n.P, 2.0 / 3); }
        }
        n.Kind = kind;
        Part = 0;
        InvalidateVisual();
    }

    public void DeleteChosen()
    {
        if (Chosen is null)
        {
            return;
        }
        List<Node> s = Shapes[Shape];
        s.RemoveAt(Index);
        if (s.Count < 2)
        {
            Shapes.RemoveAt(Shape);
            Shape = Index = -1;
        }
        else
        {
            s[0].Kind = 0;   // what is first now starts it
            Index = Math.Min(Index, s.Count - 1);
        }
        InvalidateVisual();
    }

    public void DeleteShape()
    {
        if (Shape >= 0 && Shape < Shapes.Count)
        {
            Shapes.RemoveAt(Shape);
            Shape = Index = -1;
            Drawing = false;
            InvalidateVisual();
        }
    }

    public void Reverse()
    {
        // Which way a shape goes says whether it fills or cuts a hole.
        if (Shape < 0 || Shape >= Shapes.Count) return;
        List<Node> s = Shapes[Shape];
        int k = s.Count;
        // From the start, first the closing line run the other way, then each segment back to the start.
        List<Node> back = [new Node { Kind = 0, P = s[0].P }];
        if (s[k - 1].P != s[0].P)
        {
            back.Add(new Node { Kind = 1, P = s[k - 1].P });
        }
        for (int i = k - 1; i >= 1; i--)
        {
            Node seg = s[i];   // from s[i - 1] to s[i], now from s[i] to s[i - 1]
            back.Add(new Node { Kind = seg.Kind == 0 ? 1 : seg.Kind, P = s[i - 1].P, C1 = seg.Kind == 3 ? seg.C2 : seg.C1, C2 = seg.C1 });
        }
        Shapes[Shape] = back;
        Index = -1;
        InvalidateVisual();
    }
}
