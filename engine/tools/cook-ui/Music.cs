using System.Text;

namespace NexgenCook;

// A ProTracker MOD, read and written so that every byte of one that isn't changed comes back the same: names,
// finetunes, the periods as they were written (not only the notes they are nearest), and anything after the samples.
public sealed class ModCell
{
    public int Period;   // 0 for none: ProTracker's, 428 is C-2
    public int Sample;   // 1 to 31, 0 for none
    public int Effect;   // 0 to F
    public int Param;    // 00 to FF

    public bool Empty => Period == 0 && Sample == 0 && Effect == 0 && Param == 0;
    public ModCell Copy() => new() { Period = Period, Sample = Sample, Effect = Effect, Param = Param };
}

public sealed class ModSample
{
    public byte[] Name = new byte[22];
    public int FineTune;           // the low four bits, as written
    public int Volume = 64;        // 0 to 64
    public int LoopStart, LoopLength = 2;   // in bytes, as ProTracker counts them in words
    public sbyte[] Data = [];

    public string Title
    {
        get => Encoding.Latin1.GetString(Name).TrimEnd('\0');
        set
        {
            Name = new byte[22];
            byte[] b = Encoding.Latin1.GetBytes(value);
            Array.Copy(b, Name, Math.Min(22, b.Length));
        }
    }

    public bool Loops => LoopLength > 2;

    // The name as it can be shown: bytes that aren't letters (returns, line breaks, zeros a tracker left) as spaces.
    // Only an edit changes the bytes themselves.
    public string Shown => ModSong.Printable(Name);
}

public sealed class ModSong
{
    public byte[] TitleBytes = new byte[20];
    public ModSample[] Samples = Enumerable.Range(0, 31).Select(_ => new ModSample()).ToArray();
    public int SongLength = 1;
    public int Restart = 127;
    public byte[] Orders = new byte[128];
    public byte[] Tag = Encoding.ASCII.GetBytes("M.K.");
    public int Channels = 4;
    public List<ModCell[,]> Patterns = [];   // [row, channel], 64 rows
    public byte[] After = [];                // anything after the samples, kept

    public const int Rows = 64;

    public string Title
    {
        get => Encoding.Latin1.GetString(TitleBytes).TrimEnd('\0');
        set
        {
            TitleBytes = new byte[20];
            byte[] b = Encoding.Latin1.GetBytes(value);
            Array.Copy(b, TitleBytes, Math.Min(20, b.Length));
        }
    }

    public string ShownTitle => Printable(TitleBytes);

    public static string Printable(byte[] bytes)
    {
        int end = bytes.Length;
        while (end > 0 && (bytes[end - 1] == 0 || bytes[end - 1] == ' ')) end--;
        var text = new StringBuilder(end);
        for (int i = 0; i < end; i++)
            text.Append(bytes[i] < 32 || bytes[i] is >= 127 and < 160 ? ' ' : (char)bytes[i]);
        return text.ToString().TrimEnd();
    }

    public static ModCell[,] EmptyPattern(int channels)
    {
        var p = new ModCell[Rows, channels];
        for (int r = 0; r < Rows; r++)
            for (int c = 0; c < channels; c++)
                p[r, c] = new ModCell();
        return p;
    }

    public static ModSong New(int channels = 4)
    {
        var s = new ModSong { Channels = channels, Tag = Encoding.ASCII.GetBytes(TagFor(channels)) };
        s.Patterns.Add(EmptyPattern(channels));
        return s;
    }

    // Whether an effect is the song's, not its channel's: speed and tempo, a jump, a break, a pattern's loop or delay.
    public static bool SongWide(ModCell c) => c.Effect is 0xB or 0xD or 0xF || (c.Effect == 0xE && (c.Param >> 4) is 0x6 or 0xE);

    // So many channels: those taken away gone from every pattern, those added empty; the tag a MOD's players know. The
    // song's own effects in those taken away (its speed, tempo, jumps and breaks) moved to a channel kept, on the same
    // row, where one has room: how many had none is given back.
    public int SetChannels(int channels)
    {
        channels = Math.Clamp(channels, 1, 32);
        int lost = 0;
        for (int i = 0; i < Patterns.Count; i++)
        {
            ModCell[,] was = Patterns[i], now = EmptyPattern(channels);
            for (int r = 0; r < Rows; r++)
            {
                for (int c = 0; c < Math.Min(channels, Channels); c++)
                    now[r, c] = was[r, c];
                for (int c = channels; c < Channels; c++)
                {
                    if (!SongWide(was[r, c])) continue;
                    int free = Enumerable.Range(0, channels).FirstOrDefault(k => now[r, k].Effect == 0 && now[r, k].Param == 0, -1);
                    if (free < 0)
                    {
                        lost++;
                        continue;
                    }
                    now[r, free].Effect = was[r, c].Effect;
                    now[r, free].Param = was[r, c].Param;
                }
            }
            Patterns[i] = now;
        }
        Channels = channels;
        Tag = Encoding.ASCII.GetBytes(TagFor(channels));
        return lost;
    }

    static string TagFor(int channels) => channels == 4 ? "M.K." : channels < 10 ? $"{channels}CHN" : $"{channels}CH";

    static int ChannelsOf(byte[] tag)
    {
        string t = Encoding.ASCII.GetString(tag);
        if (t is "M.K." or "M!K!" or "FLT4" or "4CHN") return 4;
        if (t is "FLT8" or "CD81" or "OKTA") return 8;
        if (t.Length == 4 && char.IsDigit(t[0]) && t[1..] == "CHN") return t[0] - '0';
        if (t.Length == 4 && char.IsDigit(t[0]) && char.IsDigit(t[1]) && (t[2..] == "CH" || t[2..] == "CN")) return int.Parse(t[..2]);
        return 0;
    }

    public static ModSong Read(byte[] f)
    {
        if (f.Length < 1084)
            throw new InvalidDataException("It is too short to be a MOD.");
        var s = new ModSong { Tag = f[1080..1084] };
        s.Channels = ChannelsOf(s.Tag);
        if (s.Channels is < 1 or > 32)
            throw new InvalidDataException("It isn't a MOD of 4 to 32 channels (an XM can be saved as one by a tracker).");
        Array.Copy(f, 0, s.TitleBytes, 0, 20);
        for (int i = 0; i < 31; i++)
        {
            int h = 20 + i * 30;
            ModSample m = s.Samples[i];
            Array.Copy(f, h, m.Name, 0, 22);
            int length = (f[h + 22] << 8 | f[h + 23]) * 2;
            m.FineTune = f[h + 24];
            m.Volume = f[h + 25];
            m.LoopStart = (f[h + 26] << 8 | f[h + 27]) * 2;
            m.LoopLength = (f[h + 28] << 8 | f[h + 29]) * 2;
            m.Data = new sbyte[length];
        }
        s.SongLength = f[950];
        s.Restart = f[951];
        Array.Copy(f, 952, s.Orders, 0, 128);
        int patterns = s.Orders.Max() + 1;
        int at = 1084;
        for (int p = 0; p < patterns; p++)
        {
            var pattern = EmptyPattern(s.Channels);
            for (int r = 0; r < Rows; r++)
                for (int c = 0; c < s.Channels; c++, at += 4)
                {
                    if (at + 4 > f.Length)
                        throw new InvalidDataException("Its patterns are cut short.");
                    pattern[r, c] = new ModCell
                    {
                        Period = (f[at] & 0x0F) << 8 | f[at + 1],
                        Sample = (f[at] & 0xF0) | f[at + 2] >> 4,
                        Effect = f[at + 2] & 0x0F,
                        Param = f[at + 3],
                    };
                }
            s.Patterns.Add(pattern);
        }
        foreach (ModSample m in s.Samples)
        {
            int n = Math.Max(0, Math.Min(m.Data.Length, f.Length - at));
            m.Data = new sbyte[n];
            Buffer.BlockCopy(f, at, m.Data, 0, n);
            at += n;
        }
        s.After = at < f.Length ? f[at..] : [];
        return s;
    }

    public byte[] Write()
    {
        using var o = new MemoryStream();
        o.Write(TitleBytes, 0, 20);
        foreach (ModSample m in Samples)
        {
            int length = m.Data.Length / 2;
            o.Write(m.Name, 0, 22);
            o.Write([(byte)(length >> 8), (byte)length, (byte)m.FineTune, (byte)Math.Clamp(m.Volume, 0, 64),
                     (byte)(m.LoopStart / 2 >> 8), (byte)(m.LoopStart / 2), (byte)(m.LoopLength / 2 >> 8), (byte)(m.LoopLength / 2)]);
        }
        o.WriteByte((byte)SongLength);
        o.WriteByte((byte)Restart);
        o.Write(Orders, 0, 128);
        o.Write(Tag, 0, 4);
        // As many patterns as the orders reach.
        int patterns = Orders.Max() + 1;
        for (int p = 0; p < patterns; p++)
        {
            ModCell[,] pattern = p < Patterns.Count ? Patterns[p] : EmptyPattern(Channels);
            for (int r = 0; r < Rows; r++)
                for (int c = 0; c < Channels; c++)
                {
                    ModCell x = pattern[r, c];
                    o.Write([(byte)((x.Sample & 0xF0) | (x.Period >> 8 & 0x0F)), (byte)x.Period, (byte)((x.Sample & 0x0F) << 4 | (x.Effect & 0x0F)), (byte)x.Param]);
                }
        }
        foreach (ModSample m in Samples)
        {
            byte[] bytes = new byte[m.Data.Length & ~1];
            Buffer.BlockCopy(m.Data, 0, bytes, 0, bytes.Length);
            o.Write(bytes);
        }
        o.Write(After);
        return o.ToArray();
    }

    // --- Notes ---

    // ProTracker's periods for C-1 to B-3, finetune 0; an octave either side by doubling and halving.
    static readonly int[] Middle = [856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453, 428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226, 214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113];
    static readonly string[] Names = ["C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"];

    // A note from 0 (C-0) to 59 (B-4).
    public static int PeriodOf(int note)
    {
        note = Math.Clamp(note, 0, 59);
        if (note < 12) return Middle[note] * 2;
        if (note >= 48) return (Middle[note - 24] + 1) / 2;
        return Middle[note - 12];
    }

    public static int NoteOf(int period)
    {
        int best = 0;
        for (int n = 1; n < 60; n++)
            if (Math.Abs(PeriodOf(n) - period) < Math.Abs(PeriodOf(best) - period))
                best = n;
        return best;
    }

    public static string NoteName(int period) => period == 0 ? "---" : NoteText(NoteOf(period));

    public static string NoteText(int note) => Names[note % 12] + (note / 12);

    // The patterns used, and those that aren't yet, up to the last there is.
    public int PatternCount => Math.Max(Patterns.Count, Orders.Take(Math.Max(1, SongLength)).Max() + 1);

    public ModCell[,] Pattern(int index)
    {
        while (Patterns.Count <= index)
            Patterns.Add(EmptyPattern(Channels));
        return Patterns[index];
    }
}
