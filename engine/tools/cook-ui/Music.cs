using System.Text;

namespace NexgenCook;

// Tracker music as FastTracker 2's XM keeps it, what the Music window changes: patterns of 1 to 256 rows, a cell a
// note, instrument, volume column and effect, up to 128 instruments each a 16-bit sample. A MOD or S3M is read into
// one, as trackers do. What an XM has that the window doesn't change (an instrument's envelopes, its other samples) is
// kept as it was, written back as read.
public sealed class SongCell
{
    public int Note;         // 1 to 96, C-0 to B-7 (49 is C-4); 97 lets the note go; 0 none
    public int Instrument;   // 1 to 128, 0 none
    public int Volume;       // the volume column as XM writes it: 0x10 to 0x50 a loudness of 0 to 64, others its effects; 0 none
    public int Effect;       // 0 to 35: 0 to 9, A to Z
    public int Param;        // 00 to FF

    public const int Off = 97;

    public bool Empty => Note == 0 && Instrument == 0 && Volume == 0 && Effect == 0 && Param == 0;
    public SongCell Copy() => new() { Note = Note, Instrument = Instrument, Volume = Volume, Effect = Effect, Param = Param };
}

// An instrument and its sample, as the window sees one: the sample's sound, loop, loudness and tuning; an XM's own
// instrument header and other samples kept as read.
public sealed class SongSample
{
    public byte[] Name = new byte[22];
    public short[] Data = [];
    public int LoopStart, LoopLength;   // in samples; a length of 0, no loop
    public bool PingPong;               // the loop back and forth
    public int Volume = 64;             // 0 to 64
    public int FineTune;                // -128 to 127, 128 a semitone
    public int Relative;                // semitones: the note its C-4 is heard as
    public int Pan = 128;
    public byte[] SampleName = new byte[22];
    public byte[]? Header;              // an XM instrument's, after its count of samples: its map, envelopes, fading
    public List<(byte[] Header, byte[] Data)> More = [];   // its other samples, as read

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

    public bool Loops => LoopLength > 0;

    // The name as it can be shown: bytes that aren't letters as spaces. Only an edit changes the bytes themselves.
    public string Shown => Song.Printable(Name);
}

public sealed class Song
{
    public byte[] TitleBytes = new byte[20];
    public SongSample[] Samples = Enumerable.Range(0, 128).Select(_ => new SongSample()).ToArray();
    public int SongLength = 1;
    public int Restart;
    public byte[] Orders = new byte[256];
    public int Channels = 4;
    public bool Linear;               // XM's linear table of pitches; otherwise the Amiga's, as a MOD's
    public int Speed = 6, Tempo = 125;
    public List<SongCell[,]> Patterns = [];   // [row, channel]

    public const int Rows = 64;       // a new pattern's
    public const int MostRows = 256, MostPatterns = 256, MostInstruments = 128, MostChannels = 32;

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

    public static SongCell[,] EmptyPattern(int channels, int rows = Rows)
    {
        var p = new SongCell[rows, channels];
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < channels; c++)
                p[r, c] = new SongCell();
        return p;
    }

    public static Song New(int channels = 4)
    {
        var s = new Song { Channels = channels };
        s.Patterns.Add(EmptyPattern(channels));
        return s;
    }

    // Whether an effect is the song's, not its channel's: speed and tempo, a jump, a break, a pattern's loop or delay,
    // the global volume.
    public static bool SongWide(SongCell c) => c.Effect is 0xB or 0xD or 0xF or 16 or 17 || (c.Effect == 0xE && (c.Param >> 4) is 0x6 or 0xE);

    // So many channels: those taken away gone from every pattern, those added empty. The song's own effects in those
    // taken away moved to a channel kept, on the same row, where one has room: how many had none is given back.
    public int SetChannels(int channels)
    {
        channels = Math.Clamp(channels, 1, MostChannels);
        int lost = 0;
        for (int i = 0; i < Patterns.Count; i++)
        {
            SongCell[,] was = Patterns[i];
            int rows = was.GetLength(0);
            SongCell[,] now = EmptyPattern(channels, rows);
            for (int r = 0; r < rows; r++)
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
        return lost;
    }

    // A pattern so many rows long: those past its end gone, those added empty.
    public void SetRows(int index, int rows)
    {
        SongCell[,] was = Pattern(index);
        rows = Math.Clamp(rows, 1, MostRows);
        SongCell[,] now = EmptyPattern(Channels, rows);
        for (int r = 0; r < Math.Min(rows, was.GetLength(0)); r++)
            for (int c = 0; c < Channels; c++)
                now[r, c] = was[r, c];
        Patterns[index] = now;
    }

    // --- Reading: an XM, a MOD or an S3M ---

    public static Song Read(byte[] f)
    {
        if (f.Length >= 60 && Encoding.ASCII.GetString(f, 0, 17) == "Extended Module: ") return ReadXm(f);
        if (f.Length >= 0x60 && Encoding.ASCII.GetString(f, 0x2C, 4) == "SCRM") return ReadS3m(f);
        return ReadMod(f);
    }

    static int Le16(byte[] f, int at) => at + 2 <= f.Length ? f[at] | f[at + 1] << 8 : 0;
    static int Le32(byte[] f, int at) => at + 4 <= f.Length ? f[at] | f[at + 1] << 8 | f[at + 2] << 16 | f[at + 3] << 24 : 0;
    // A length or place: read unsigned, so never below 0, and no more than `most`, past which it would only run off the end.
    static int Size32(byte[] f, int at, int most) => (int)Math.Min((uint)Le32(f, at), (uint)Math.Max(0, most));

    static Song ReadXm(byte[] f)
    {
        var s = new Song();
        Array.Copy(f, 17, s.TitleBytes, 0, 20);
        int header = Size32(f, 60, f.Length);
        s.SongLength = Math.Clamp(Le16(f, 64), 1, 256);
        s.Restart = Le16(f, 66);
        s.Channels = Le16(f, 68);
        int patterns = Le16(f, 70), instruments = Le16(f, 72);
        s.Linear = (Le16(f, 74) & 1) != 0;
        s.Speed = Math.Max(1, Le16(f, 76));
        s.Tempo = Math.Max(32, Le16(f, 78));
        if (s.Channels is < 1 or > MostChannels || patterns > MostPatterns || instruments > MostInstruments)
            throw new InvalidDataException("It isn't an XM that can be read: 1 to 32 channels, 256 patterns and 128 instruments at most.");
        Array.Copy(f, 80, s.Orders, 0, Math.Min(256, Math.Max(0, f.Length - 80)));
        int at = 60 + header;
        for (int p = 0; p < patterns; p++)
        {
            if (at + 9 > f.Length) throw new InvalidDataException("Its patterns are cut short.");
            int length = Size32(f, at, f.Length), rows = Math.Clamp(Le16(f, at + 5), 1, MostRows), packed = Le16(f, at + 7);
            at = Math.Min(f.Length, at + length);
            var cells = EmptyPattern(s.Channels, rows);
            int end = Math.Min(f.Length, at + packed);
            for (int i = 0; i < rows * s.Channels && at < end; i++)
            {
                SongCell c = cells[i / s.Channels, i % s.Channels];
                int b = f[at], has = 0x1F;
                if ((b & 0x80) != 0)
                {
                    has = b;
                    at++;
                }
                int Next() => at < end ? f[at++] : 0;
                if ((has & 1) != 0) c.Note = Next();
                if ((has & 2) != 0) c.Instrument = Next();
                if ((has & 4) != 0) c.Volume = Next();
                if ((has & 8) != 0) c.Effect = Next();
                if ((has & 16) != 0) c.Param = Next();
            }
            at = end;
            s.Patterns.Add(cells);
        }
        for (int i = 0; i < instruments; i++)
        {
            if (at + 29 > f.Length) break;
            SongSample m = s.Samples[i];
            int size = Size32(f, at, f.Length), count = Le16(f, at + 27);
            Array.Copy(f, at + 4, m.Name, 0, 22);
            int sampleHeader = 40;
            if (count > 0)
            {
                sampleHeader = Size32(f, at + 29, f.Length);
                m.Header = f[(at + 29)..Math.Max(at + 29, Math.Min(f.Length, at + size))];
            }
            at = Math.Min(f.Length, at + size);
            var heads = new List<byte[]>();
            for (int k = 0; k < count; k++, at = Math.Min(f.Length, at + sampleHeader))
                heads.Add(f[Math.Min(f.Length, at)..Math.Min(f.Length, at + sampleHeader)]);
            for (int k = 0; k < count; k++)
            {
                byte[] h = heads[k];
                int bytes = Size32(h, 0, f.Length);
                byte[] raw = f[Math.Min(f.Length, at)..Math.Min(f.Length, at + bytes)];
                at = Math.Min(f.Length, at + bytes);
                if (k > 0)
                {
                    m.More.Add((h, raw));
                    continue;
                }
                bool wide = h.Length > 14 && (h[14] & 0x10) != 0;
                int unit = wide ? 2 : 1;
                var data = new short[raw.Length / unit];
                int v = 0;
                for (int n = 0; n < data.Length; n++)
                {
                    if (wide)
                    {
                        v = (short)(v + (short)(raw[n * 2] | raw[n * 2 + 1] << 8));
                        data[n] = (short)v;
                    }
                    else
                    {
                        v = (sbyte)(v + (sbyte)raw[n]);
                        data[n] = (short)(v * 256);
                    }
                }
                m.Data = data;
                int type = h.Length > 14 ? h[14] & 3 : 0;
                m.LoopStart = Math.Min(data.Length, Size32(h, 4, int.MaxValue) / unit);
                m.LoopLength = type == 0 ? 0 : Math.Min(data.Length - m.LoopStart, Size32(h, 8, int.MaxValue) / unit);
                m.PingPong = type == 2;
                m.Volume = h.Length > 12 ? Math.Min(64, (int)h[12]) : 64;
                m.FineTune = h.Length > 13 ? (sbyte)h[13] : 0;
                m.Pan = h.Length > 15 ? h[15] : 128;
                m.Relative = h.Length > 16 ? (sbyte)h[16] : 0;
                if (h.Length >= 40) Array.Copy(h, 18, m.SampleName, 0, 22);
            }
        }
        return s;
    }

    // ProTracker's periods for C-1 to B-3, finetune 0, as a MOD's notes are read: the nearest note to each.
    static readonly int[] Middle = [856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453, 428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226, 214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113];

    public static int NoteOfPeriod(int period)
    {
        if (period <= 0) return 0;
        return Math.Clamp((int)Math.Round(49 + 12 * Math.Log2(428.0 / period)), 1, 96);
    }

    static int ModChannels(string t)
    {
        if (t is "M.K." or "M!K!" or "FLT4" or "4CHN") return 4;
        if (t is "FLT8" or "CD81" or "OKTA") return 8;
        if (t.Length == 4 && char.IsDigit(t[0]) && t[1..] == "CHN") return t[0] - '0';
        if (t.Length == 4 && char.IsDigit(t[0]) && char.IsDigit(t[1]) && (t[2..] == "CH" || t[2..] == "CN")) return int.Parse(t[..2]);
        return 0;
    }

    static Song ReadMod(byte[] f)
    {
        if (f.Length < 1084)
            throw new InvalidDataException("It is too short to be a MOD, an XM or an S3M.");
        int channels = ModChannels(Encoding.ASCII.GetString(f, 1080, 4));
        if (channels is < 1 or > MostChannels)
            throw new InvalidDataException("It isn't a MOD, an XM or an S3M that can be read.");
        var s = new Song { Channels = channels };
        Array.Copy(f, 0, s.TitleBytes, 0, 20);
        var lengths = new int[31];
        for (int i = 0; i < 31; i++)
        {
            int h = 20 + i * 30;
            SongSample m = s.Samples[i];
            Array.Copy(f, h, m.Name, 0, 22);
            lengths[i] = (f[h + 22] << 8 | f[h + 23]) * 2;
            int tune = f[h + 24] & 15;
            m.FineTune = (tune < 8 ? tune : tune - 16) * 16;
            m.Volume = Math.Min(64, (int)f[h + 25]);
            m.LoopStart = (f[h + 26] << 8 | f[h + 27]) * 2;
            int loop = (f[h + 28] << 8 | f[h + 29]) * 2;
            m.LoopLength = loop > 2 ? loop : 0;
        }
        s.SongLength = Math.Clamp((int)f[950], 1, 128);
        int restart = f[951];
        s.Restart = restart < s.SongLength ? restart : 0;
        Array.Copy(f, 952, s.Orders, 0, 128);
        int patterns = f[952..1080].Max() + 1;
        int at = 1084;
        for (int p = 0; p < patterns; p++)
        {
            var pattern = EmptyPattern(channels);
            for (int r = 0; r < Rows; r++)
                for (int c = 0; c < channels; c++, at += 4)
                {
                    if (at + 4 > f.Length)
                        throw new InvalidDataException("Its patterns are cut short.");
                    pattern[r, c] = new SongCell
                    {
                        Note = NoteOfPeriod((f[at] & 0x0F) << 8 | f[at + 1]),
                        Instrument = (f[at] & 0xF0) | f[at + 2] >> 4,
                        Effect = f[at + 2] & 0x0F,
                        Param = f[at + 3],
                    };
                    // A MOD's channels left, right, right, left, as the Amiga had them and the engine plays a MOD; an
                    // XM's notes take their sample's pan, so each note its channel's, in the volume column.
                    if (pattern[r, c].Note != 0)
                        pattern[r, c].Volume = (c & 3) is 0 or 3 ? 0xC4 : 0xCB;
                }
            s.Patterns.Add(pattern);
        }
        for (int i = 0; i < 31; i++)
        {
            SongSample m = s.Samples[i];
            int n = Math.Max(0, Math.Min(lengths[i], f.Length - at));
            m.Data = new short[n];
            for (int k = 0; k < n; k++) m.Data[k] = (short)((sbyte)f[at + k] * 256);
            at += n;
            m.LoopStart = Math.Min(m.LoopStart, n);
            m.LoopLength = Math.Min(m.LoopLength, n - m.LoopStart);
        }
        return s;
    }

    // Scream Tracker 3's S3M: its channels in use, in turn; its notes, its instruments (their C-4 rates as each one's
    // tuning), and its effects as XM's that do the same.
    static Song ReadS3m(byte[] f)
    {
        var s = new Song();
        string title = Encoding.Latin1.GetString(f, 0, 28).Split('\0')[0];
        s.Title = title;
        int orders = Le16(f, 0x20), instruments = Le16(f, 0x22), patterns = Le16(f, 0x24);
        bool unsigned = Le16(f, 0x2A) == 2;
        s.Speed = f[0x31] > 0 ? f[0x31] : 6;
        s.Tempo = f[0x32] >= 32 ? f[0x32] : 125;
        // Channels: those on, in turn.
        var map = new int[32];
        int used = 0;
        for (int c = 0; c < 32; c++)
            map[c] = f[0x40 + c] < 16 ? used++ : -1;
        s.Channels = Math.Clamp(used, 1, MostChannels);
        int at = 0x60;
        var order = new List<byte>();
        for (int i = 0; i < orders; i++)
        {
            byte o = f[at + i];
            if (o == 255) break;
            if (o != 254) order.Add(o);
        }
        at += orders;
        s.SongLength = Math.Clamp(order.Count, 1, 256);
        for (int i = 0; i < order.Count && i < 256; i++) s.Orders[i] = order[i];
        var instrumentAt = new int[instruments];
        for (int i = 0; i < instruments; i++) instrumentAt[i] = Le16(f, at + i * 2) * 16;
        at += instruments * 2;
        var patternAt = new int[patterns];
        for (int i = 0; i < patterns; i++) patternAt[i] = Le16(f, at + i * 2) * 16;

        for (int i = 0; i < Math.Min(instruments, MostInstruments); i++)
        {
            int h = instrumentAt[i];
            if (h + 0x50 > f.Length) continue;
            SongSample m = s.Samples[i];
            Array.Copy(f, h + 0x30, m.Name, 0, 22);
            if (f[h] != 1) continue;   // not a sample (an AdLib instrument): none
            int data = ((f[h + 0x0D] << 16) | Le16(f, h + 0x0E)) * 16, length = Le32(f, h + 0x10);
            int flags = f[h + 0x1F];
            bool wide = (flags & 4) != 0;   // a stereo one: its left, first
            length = Math.Max(0, Math.Min(length, (f.Length - data) / Math.Max(1, wide ? 2 : 1)));
            m.Data = new short[length];
            for (int n = 0; n < length; n++)
            {
                int k = data + n * (wide ? 2 : 1);
                int v = wide ? (short)(f[k] | f[k + 1] << 8) : (sbyte)f[k] * 256;
                if (unsigned) v = wide ? (f[k] | f[k + 1] << 8) - 32768 : (f[k] - 128) * 256;
                m.Data[n] = (short)v;
            }
            if ((flags & 1) != 0)
            {
                m.LoopStart = Math.Min(length, Le32(f, h + 0x14));
                m.LoopLength = Math.Max(0, Math.Min(length, Le32(f, h + 0x18)) - m.LoopStart);
            }
            m.Volume = Math.Min(64, (int)f[h + 0x1C]);
            // Its C-4's rate as a tuning: semitones from 8363, and the rest in 128ths.
            double rate = Math.Max(1, Le32(f, h + 0x20));
            double semitones = 12 * Math.Log2(rate / 8363.0);
            m.Relative = (int)Math.Floor(semitones);
            m.FineTune = (int)Math.Round((semitones - m.Relative) * 128);
            if (m.FineTune > 127)
            {
                m.Relative++;
                m.FineTune -= 128;
            }
        }

        for (int p = 0; p < Math.Min(patterns, MostPatterns); p++)
        {
            var cells = EmptyPattern(s.Channels);
            s.Patterns.Add(cells);
            int a = patternAt[p];
            if (a == 0 || a + 2 > f.Length) continue;
            int end = Math.Min(f.Length, a + 2 + Le16(f, a));
            a += 2;
            for (int r = 0; r < Rows && a < end;)
            {
                int what = f[a++];
                if (what == 0)
                {
                    r++;
                    continue;
                }
                int ch = map[what & 31];
                var c = new SongCell();
                if ((what & 32) != 0 && a + 2 <= end)
                {
                    int note = f[a++], instrument = f[a++];
                    c.Note = note == 255 ? 0 : note == 254 ? SongCell.Off : Math.Clamp((note >> 4) * 12 + (note & 15) + 1, 1, 96);
                    c.Instrument = instrument;
                }
                if ((what & 64) != 0 && a < end)
                    c.Volume = 0x10 + Math.Min(64, (int)f[a++]);
                if ((what & 128) != 0 && a + 2 <= end)
                {
                    (c.Effect, c.Param) = FromS3m(f[a], f[a + 1]);
                    a += 2;
                }
                if (ch >= 0 && ch < s.Channels) cells[r, ch] = c;
            }
        }
        if (s.Patterns.Count == 0) s.Patterns.Add(EmptyPattern(s.Channels));
        return s;
    }

    // An S3M's effect (A to Z, 1 to 26) as the XM effect that does the same.
    static (int Effect, int Param) FromS3m(int command, int p)
    {
        int x = p >> 4, y = p & 15;
        return command switch
        {
            1 => p > 0 ? (0xF, Math.Min(31, p)) : (0, 0),                                  // A: speed
            2 => (0xB, p),                                                                   // B: jump
            3 => (0xD, p),                                                                   // C: break
            4 => y == 0xF && x > 0 ? (0xE, 0xA0 | x) : x == 0xF && y > 0 ? (0xE, 0xB0 | y) : (0xA, p),   // D: volume slide
            5 => x == 0xF ? (0xE, 0x20 | y) : x == 0xE ? (33, 0x20 | y) : (0x2, p),         // E: slide down
            6 => x == 0xF ? (0xE, 0x10 | y) : x == 0xE ? (33, 0x10 | y) : (0x1, p),         // F: slide up
            7 => (0x3, p),                                                                   // G: slide to note
            8 => (0x4, p),                                                                   // H: vibrato
            9 => (29, p),                                                                    // I: tremor
            10 => (0x0, p),                                                                  // J: arpeggio
            11 => (0x6, p),                                                                  // K
            12 => (0x5, p),                                                                  // L
            15 => (0x9, p),                                                                  // O: offset
            17 => (27, p),                                                                   // Q: retrigger
            18 => (0x7, p),                                                                  // R: tremolo
            19 => x switch                                                                   // S: its own
            {
                1 => (0xE, 0x30 | y),
                2 => (0xE, 0x50 | y),
                3 => (0xE, 0x40 | y),
                4 => (0xE, 0x70 | y),
                8 => (0x8, y * 17),
                0xB => (0xE, 0x60 | y),
                0xC => (0xE, 0xC0 | y),
                0xD => (0xE, 0xD0 | y),
                0xE => (0xE, 0xE0 | y),
                _ => (0, 0),
            },
            20 => p >= 32 ? (0xF, p) : (0, 0),                                               // T: tempo
            21 => (0x4, (x << 4) | Math.Max(1, y / 4)),                                      // U: fine vibrato
            22 => (16, Math.Min(64, p)),                                                     // V: global volume
            24 => (0x8, Math.Min(255, p * 2)),                                               // X: pan
            _ => (0, 0),
        };
    }

    // --- Writing, as an XM ---

    public byte[] Write()
    {
        using var o = new MemoryStream();
        void W16(int v) { o.WriteByte((byte)v); o.WriteByte((byte)(v >> 8)); }
        void W32(int v) { W16(v & 0xFFFF); W16(v >> 16 & 0xFFFF); }
        void Text(byte[] b, int size) { var t = new byte[size]; Array.Copy(b, t, Math.Min(size, b.Length)); o.Write(t); }
        o.Write(Encoding.ASCII.GetBytes("Extended Module: "));
        Text(TitleBytes, 20);
        o.WriteByte(0x1A);
        Text(Encoding.ASCII.GetBytes("Nexgen Cook".PadRight(20)), 20);
        W16(0x0104);
        W32(276);
        W16(Math.Clamp(SongLength, 1, 256));
        W16(Restart < SongLength ? Restart : 0);
        W16(Channels);
        int patterns = Math.Max(Patterns.Count, Orders.Take(SongLength).Max() + 1);
        W16(patterns);
        int instruments = 0;
        for (int i = 0; i < MostInstruments; i++)
            if (Samples[i].Data.Length > 0 || Samples[i].More.Count > 0 || Samples[i].Name.Any(b => b != 0)) instruments = i + 1;
        W16(instruments);
        W16(Linear ? 1 : 0);
        W16(Speed);
        W16(Tempo);
        o.Write(Orders, 0, 256);
        for (int p = 0; p < patterns; p++)
        {
            SongCell[,] cells = p < Patterns.Count ? Patterns[p] : EmptyPattern(Channels);
            int rows = cells.GetLength(0);
            using var packed = new MemoryStream();
            for (int r = 0; r < rows; r++)
                for (int c = 0; c < Channels; c++)
                {
                    SongCell x = c < cells.GetLength(1) ? cells[r, c] : new SongCell();
                    int[] parts = [x.Note, x.Instrument, x.Volume, x.Effect, x.Param];
                    int has = 0;
                    for (int k = 0; k < 5; k++)
                        if (parts[k] != 0) has |= 1 << k;
                    packed.WriteByte((byte)(0x80 | has));
                    for (int k = 0; k < 5; k++)
                        if ((has & (1 << k)) != 0) packed.WriteByte((byte)parts[k]);
                }
            W32(9);
            o.WriteByte(0);
            W16(rows);
            W16((int)packed.Length);
            packed.WriteTo(o);
        }
        for (int i = 0; i < instruments; i++)
        {
            SongSample m = Samples[i];
            bool has = m.Data.Length > 0 || m.More.Count > 0;
            byte[] header = m.Header ?? DefaultHeader();
            W32(has ? 29 + header.Length : 29);
            Text(m.Name, 22);
            o.WriteByte(0);
            W16(has ? 1 + m.More.Count : 0);
            if (!has) continue;
            o.Write(header);
            int sampleHeader = Le32(header, 0);
            // Its sample's header, then its others' as read; then their sounds, each a difference from the one before.
            bool loops = m.LoopLength > 0 && m.LoopStart < m.Data.Length;
            using var h = new MemoryStream();
            void H32(int v) { for (int k = 0; k < 4; k++) h.WriteByte((byte)(v >> (8 * k))); }
            H32(m.Data.Length * 2);
            H32(loops ? m.LoopStart * 2 : 0);
            H32(loops ? Math.Min(m.LoopLength, m.Data.Length - m.LoopStart) * 2 : 0);
            h.WriteByte((byte)Math.Clamp(m.Volume, 0, 64));
            h.WriteByte((byte)(sbyte)Math.Clamp(m.FineTune, -128, 127));
            h.WriteByte((byte)(0x10 | (loops ? (m.PingPong ? 2 : 1) : 0)));
            h.WriteByte((byte)Math.Clamp(m.Pan, 0, 255));
            h.WriteByte((byte)(sbyte)Math.Clamp(m.Relative, -96, 95));
            h.WriteByte(0);
            h.Write(m.SampleName, 0, 22);
            byte[] first = h.ToArray();
            var padded = new byte[Math.Max(first.Length, sampleHeader)];
            Array.Copy(first, padded, first.Length);
            o.Write(padded);
            foreach ((byte[] mh, _) in m.More) o.Write(mh);
            short was = 0;
            foreach (short v in m.Data)
            {
                W16((short)(v - was));
                was = v;
            }
            foreach ((_, byte[] md) in m.More) o.Write(md);
        }
        return o.ToArray();
    }

    // An instrument header for a sample made here: every note its one sample, no envelopes, no fading.
    static byte[] DefaultHeader()
    {
        var h = new byte[234];
        h[0] = 40;   // a sample's header, 40 bytes
        return h;
    }

    // --- Notes ---

    static readonly string[] Names = ["C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"];

    public static string NoteName(int note) => note == 0 ? "---" : note == SongCell.Off ? "===" : note > SongCell.Off ? "???" : Names[(note - 1) % 12] + ((note - 1) / 12);

    public static string NoteText(int note) => NoteName(note);

    // The patterns used, and those that aren't yet, up to the last there is.
    public int PatternCount => Math.Max(Patterns.Count, Orders.Take(Math.Max(1, SongLength)).Max() + 1);

    public SongCell[,] Pattern(int index)
    {
        while (Patterns.Count <= index)
            Patterns.Add(EmptyPattern(Channels));
        return Patterns[index];
    }
}
