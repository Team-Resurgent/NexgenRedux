using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;

namespace NexgenCook;

// A pattern as a tracker shows it, as OpenMPT does: a row a line, each channel's note, instrument, volume column, effect
// and its value ("C-4 01 v64 A0F"). A cursor on one part of one cell, a box of cells chosen, and the row being heard.
public sealed class PatternView : Control
{
    public Song? Song;
    public int PatternIndex;
    public int Row, Channel;
    public int Part;              // 0 note, 1 and 2 the instrument's digits, 3 and 4 the volume's, 5 the effect, 6 and 7 its value's
    public const int Parts = 8;
    public int PlayRow = -1;      // the row heard now, or -1
    public bool Editing;          // keys write notes; otherwise they only play them
    public (int Row, int Channel)? Anchor;   // where a box being chosen began
    public event Action<int, int>? Clicked;
    public event Action<int, bool>? HeaderClicked;   // a channel's name: muted or heard; alone, with Ctrl or the right button
    public IReadOnlySet<int> Muted = new HashSet<int>();

    static readonly Typeface Mono = new(new FontFamily("Consolas, Menlo, DejaVu Sans Mono, monospace"));
    const double FontSize = 15, LineHeight = 20, RowNumbers = 34;
    static double CharWidth => FontSize * 0.55;
    static double CellWidth => CharWidth * 14 + 14;   // "C-4 01 v64 A0F" and room

    // An effect's letter, as XM writes them: 0 to 9, A to Z.
    public static char EffectLetter(int effect) => "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[Math.Clamp(effect, 0, 35)];

    // The volume column, as OpenMPT shows it: v and a loudness, or a letter for its effect and its value.
    public static string VolumeText(int v) => v switch
    {
        0 => "...",
        >= 0x10 and <= 0x50 => "v" + (v - 0x10).ToString("D2"),
        _ => (v >> 4) switch
        {
            0x6 => "d", 0x7 => "c", 0x8 => "b", 0x9 => "a", 0xA => "u", 0xB => "h", 0xC => "p", 0xD => "l", 0xE => "r", 0xF => "g", _ => "?",
        } + (v & 15).ToString("D2"),
    };

    public PatternView()
    {
        Focusable = true;
        ClipToBounds = true;
    }

    public int Top { get; private set; }   // the first row shown
    public int First { get; private set; } // the first channel shown, when there are more than fit

    // Rows to show: enough that the cursor is seen, a little way from the edge.
    void Follow()
    {
        int shown = Math.Max(1, (int)(Bounds.Height / LineHeight) - 1);
        int keep = PlayRow >= 0 ? PlayRow : Row;
        if (keep < Top + 3) Top = Math.Max(0, keep - 3);
        int rows = RowsShown;
        if (keep > Top + shown - 4) Top = Math.Min(rows - shown, keep - shown + 4);
        Top = Math.Clamp(Top, 0, Math.Max(0, rows - shown));
        // Channels across: as many as fit, the cursor's among them.
        int across = Math.Max(1, (int)((Bounds.Width - RowNumbers) / CellWidth));
        if (Channel < First) First = Channel;
        if (Channel >= First + across) First = Channel - across + 1;
        First = Math.Clamp(First, 0, Math.Max(0, (Song?.Channels ?? 1) - across));
    }

    public (int Row0, int Row1, int Ch0, int Ch1)? Box
    {
        get
        {
            if (Anchor is not { } a)
                return null;
            return (Math.Min(a.Row, Row), Math.Max(a.Row, Row), Math.Min(a.Channel, Channel), Math.Max(a.Channel, Channel));
        }
    }

    public override void Render(DrawingContext context)
    {
        context.FillRectangle(new SolidColorBrush(Color.Parse("#0C111B")), new Rect(Bounds.Size));
        if (Song is null)
            return;
        Follow();
        if (_shown != (First, Across, Song.Channels))
        {
            _shown = (First, Across, Song.Channels);
            Avalonia.Threading.Dispatcher.UIThread.Post(() => ChannelsShown?.Invoke());
        }
        SongCell[,] p = Song.Pattern(PatternIndex);
        int rowCount = p.GetLength(0);
        SongCell under = p[Math.Clamp(Row, 0, rowCount - 1), Math.Clamp(Channel, 0, Song.Channels - 1)];
        var cursorNow = (PatternIndex, Row, Channel, Part, under.Note, under.Instrument, under.Volume << 16 | under.Effect << 8, under.Param);
        if (cursorNow != _cursorWas)
        {
            _cursorWas = cursorNow;
            Avalonia.Threading.Dispatcher.UIThread.Post(() => CursorShown?.Invoke());
        }
        IBrush plain = new SolidColorBrush(Color.Parse("#C9D1E6")), dim = new SolidColorBrush(Color.Parse("#4A5672")),
               beat = new SolidColorBrush(Color.Parse("#141C2C")), note = new SolidColorBrush(Color.Parse("#F2D38A")),
               sample = new SolidColorBrush(Color.Parse("#8BD17C")), effect = new SolidColorBrush(Color.Parse("#7FB0FF")),
               volume = new SolidColorBrush(Color.Parse("#6FD3C6")),
               cursorRow = new SolidColorBrush(Color.Parse("#22304D")), cursor = new SolidColorBrush(Color.Parse("#B8741F")),
               playing = new SolidColorBrush(Color.Parse("#3A2E18")), chosen = new SolidColorBrush(Color.Parse("#2A4A7A"));
        int shown = (int)(Bounds.Height / LineHeight);
        // The channels' names across the top.
        IBrush muted = new SolidColorBrush(Color.Parse("#C0504D"));
        for (int c = First; c < Song.Channels; c++)
            Text(context, Muted.Contains(c) ? $"Ch {c + 1} muted" : $"Channel {c + 1}", RowNumbers + (c - First) * CellWidth + 4, 2, Muted.Contains(c) ? muted : dim);
        var box = Box;
        for (int i = 0; i < shown - 1 && Top + i < rowCount; i++)
        {
            int r = Top + i;
            double y = LineHeight * (i + 1);
            if (r % 4 == 0) context.FillRectangle(beat, new Rect(0, y, Bounds.Width, LineHeight));
            if (r == Row) context.FillRectangle(cursorRow, new Rect(0, y, Bounds.Width, LineHeight));
            if (r == PlayRow) context.FillRectangle(playing, new Rect(0, y, Bounds.Width, LineHeight));
            Text(context, rowCount > 100 ? r.ToString("D3") : r.ToString("D2"), 4, y, r % 4 == 0 ? plain : dim);
            for (int c = First; c < Song.Channels; c++)
            {
                double x = RowNumbers + (c - First) * CellWidth;
                if (box is { } b && r >= b.Row0 && r <= b.Row1 && c >= b.Ch0 && c <= b.Ch1)
                    context.FillRectangle(chosen, new Rect(x, y, CellWidth - 6, LineHeight));
                SongCell cell = p[r, c];
                string n = Song.NoteName(cell.Note), s = cell.Instrument == 0 ? ".." : cell.Instrument.ToString("X2"), v = VolumeText(cell.Volume),
                       e = cell.Effect == 0 && cell.Param == 0 ? "..." : EffectLetter(cell.Effect) + cell.Param.ToString("X2");
                if (r == Row && c == Channel && IsFocused)
                {
                    // The part the cursor is on.
                    (int at, int width) = Part switch { 0 => (0, 3), 1 => (4, 1), 2 => (5, 1), 3 => (8, 1), 4 => (9, 1), 5 => (11, 1), 6 => (12, 1), _ => (13, 1) };
                    context.FillRectangle(cursor, new Rect(x + 4 + at * CharWidth, y + 1, width * CharWidth, LineHeight - 2));
                }
                Text(context, n, x + 4, y, cell.Note == 0 ? dim : note);
                Text(context, s, x + 4 + 4 * CharWidth, y, cell.Instrument == 0 ? dim : sample);
                Text(context, v, x + 4 + 7 * CharWidth, y, cell.Volume == 0 ? dim : volume);
                Text(context, e, x + 4 + 11 * CharWidth, y, e == "..." ? dim : effect);
                context.DrawLine(new Pen(beat, 1), new Point(x + CellWidth - 3, y), new Point(x + CellWidth - 3, y + LineHeight));
            }
        }
        // Editing: an edge round it all, over the rows.
        if (Editing)
        {
            context.DrawRectangle(new Pen(new SolidColorBrush(Color.Parse("#E07A2E")), 2), new Rect(1, 1, Bounds.Width - 2, Bounds.Height - 2));
        }
    }

    static void Text(DrawingContext context, string text, double x, double y, IBrush brush) =>
        context.DrawText(new FormattedText(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight, Mono, FontSize, brush), new Point(x, y + 1));

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        Focus();
        if (Song is null)
            return;
        Point at = e.GetPosition(this);
        int r = Top + (int)(at.Y / LineHeight) - 1, c = First + (int)Math.Floor((at.X - RowNumbers) / CellWidth);
        if (at.Y < LineHeight && c >= 0 && c < Song.Channels)
        {
            bool alone = e.KeyModifiers.HasFlag(KeyModifiers.Control) || e.GetCurrentPoint(this).Properties.IsRightButtonPressed;
            HeaderClicked?.Invoke(c, alone);
            return;
        }
        if (r < 0 || r >= RowsShown || c < 0 || c >= Song.Channels)
            return;
        double inside = (at.X - RowNumbers - (c - First) * CellWidth - 4) / CharWidth;
        int part = inside < 3.5 ? 0 : inside < 5 ? 1 : inside < 6.5 ? 2 : inside < 9 ? 3 : inside < 10.5 ? 4 : inside < 12 ? 5 : inside < 13 ? 6 : 7;
        Anchor = e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? Anchor ?? (Row, Channel) : null;
        Row = r;
        Channel = c;
        Part = part;
        Clicked?.Invoke(r, c);
        InvalidateVisual();
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        // Across the channels: the wheel tilted, or turned with Shift.
        double across = e.Delta.X != 0 ? -e.Delta.X : e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? -e.Delta.Y : 0;
        if (across != 0)
        {
            ScrollChannels(First + Math.Sign(across));
            e.Handled = true;
            return;
        }
        Row = Math.Clamp(Row - (int)Math.Round(e.Delta.Y * 4), 0, RowsShown - 1);
        InvalidateVisual();
    }

    // The rows of the pattern shown.
    public int RowsShown => Song is null ? NexgenCook.Song.Rows : Song.Pattern(PatternIndex).GetLength(0);

    // How many channels fit across.
    public int Across => Math.Max(1, (int)((Bounds.Width - RowNumbers) / CellWidth));

    // Told when the channels shown, or how many fit, change: for a scroll bar.
    public event Action? ChannelsShown;
    public event Action? CursorShown;   // the cursor moved, or what is under it changed
    private (int, int, int, int, int, int, int, int) _cursorWas = (-1, 0, 0, 0, 0, 0, 0, 0);
    private (int First, int Across, int Of) _shown;

    // The channels from this one shown, the cursor brought among them.
    public void ScrollChannels(int first)
    {
        if (Song is null) return;
        First = Math.Clamp(first, 0, Math.Max(0, Song.Channels - Across));
        Channel = Math.Clamp(Channel, First, Math.Min(Song.Channels - 1, First + Across - 1));
        InvalidateVisual();
    }
}
