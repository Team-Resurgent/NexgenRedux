using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;

namespace NexgenCook;

// A sound as a line says it: the words cook sound and Sfx::sound read. Only what differs from how a sound is if not
// said is written back.
public sealed class SoundLine
{
    public static readonly string[] Waves = ["square", "sine", "triangle", "saw", "noise"];

    public int Wave;
    public List<float> Notes = [440];
    public bool Slide;
    public float Seconds = 0.2f, Volume = 0.4f, Grit, Soft, Attack = 0.004f, Fade = 2, Depth, Rate, Duty = 0.5f;
    public uint Seed = 1234567;
    // As the SID chip's voices have them: the loudness wobbling, another wave shaking the phase, a square's width
    // swinging, multiplied by a sine, a chord in one voice, and a resonant filter.
    public float Tremolo, TremoloRate, FmRatio, FmDepth, Pwm, PwmRate, Ring, ArpRate;
    public List<float> Arp = [];
    public int Filter;   // 0 none, 1 low, 2 band, 3 high pass
    public float Cutoff = 1000, CutoffTo = 1000, Resonance;
    public static readonly string[] Filters = ["", "low", "band", "high"];

    private static string N(float v) => v.ToString("0.###", CultureInfo.InvariantCulture);

    static readonly string[] NoteNames = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

    // A pitch's note, if it is one (within a hundredth of a semitone), as "G4"; else null.
    public static string? NoteOf(float hz)
    {
        if (hz <= 0) return null;
        double midi = 69 + 12 * Math.Log2(hz / 440.0);
        int near = (int)Math.Round(midi);
        // Only a note's own pitch, as a name gives it (to a float's rounding): 988 stays 988, not B5's 987.77.
        double exact = 440 * Math.Pow(2, (near - 69) / 12.0);
        if (Math.Abs(hz - exact) > exact * 1e-6 || near < 12 || near > 131) return null;
        return NoteNames[near % 12] + (near / 12 - 1);
    }

    // The pitch of the note nearest, exactly, in hertz.
    public static float Snapped(float hz)
    {
        if (hz <= 0) return hz;
        int near = (int)Math.Round(69 + 12 * Math.Log2(hz / 440.0));
        return (float)(440 * Math.Pow(2, (near - 69) / 12.0));
    }

    // The nearest note, always, for showing beside hertz.
    public static string NearestNote(float hz)
    {
        if (hz <= 0) return "";
        int near = (int)Math.Round(69 + 12 * Math.Log2(hz / 440.0));
        return near < 0 ? "" : NoteNames[near % 12] + (near / 12 - 1);
    }

    // Hertz, or a note's name: C4 middle C, A4 440, with # or b.
    public static bool PitchOf(string text, out float hz)
    {
        hz = 0;
        text = text.Trim();
        if (text.Length >= 2 && text[0] is >= 'A' and <= 'G')
        {
            int[] steps = [9, 11, 0, 2, 4, 5, 7];
            int semitone = steps[text[0] - 'A'], at = 1;
            if (text[at] == '#') { semitone++; at++; }
            else if (text[at] == 'b') { semitone--; at++; }
            if (!int.TryParse(text[at..], NumberStyles.None, CultureInfo.InvariantCulture, out int octave) || octave > 9) return false;
            hz = (float)(440 * Math.Pow(2, ((octave + 1) * 12 + semitone - 69) / 12.0));
            return true;
        }
        return Number(text, out hz);
    }

    // A pitch as the line has it: its note's name if it is one.
    public static string P(float hz) => NoteOf(hz) ?? N(hz);

    private static bool Number(string text, out float v) => float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out v);

    public SoundLine Copy() => new()
    {
        Wave = Wave, Notes = [.. Notes], Slide = Slide, Seconds = Seconds, Volume = Volume, Grit = Grit, Soft = Soft,
        Attack = Attack, Fade = Fade, Depth = Depth, Rate = Rate, Duty = Duty, Seed = Seed,
        Tremolo = Tremolo, TremoloRate = TremoloRate, FmRatio = FmRatio, FmDepth = FmDepth, Pwm = Pwm, PwmRate = PwmRate, Ring = Ring,
        Arp = [.. Arp], ArpRate = ArpRate, Filter = Filter, Cutoff = Cutoff, CutoffTo = CutoffTo, Resonance = Resonance,
    };

    public override string ToString()
    {
        List<string> w = [Waves[Wave], Slide ? $"{P(Notes[0])}>{P(Notes[1])}" : string.Join(",", Notes.Select(P)), N(Seconds) + "s", "vol " + N(Volume)];
        if (Grit > 0) w.Add("grit " + N(Grit));
        if (Soft > 0) w.Add("soft " + N(Soft));
        if (Math.Abs(Attack - 0.004f) > 0.0001f) w.Add("attack " + N(Attack));
        if (Math.Abs(Fade - 2) > 0.001f) w.Add("fade " + N(Fade));
        if (Depth > 0) w.Add($"vibrato {N(Depth)} {N(Rate)}");
        if (Wave == 0 && Math.Abs(Duty - 0.5f) > 0.001f) w.Add("duty " + N(Duty));
        if (Seed != 1234567 && (Wave == 4 || Grit > 0)) w.Add("seed " + Seed);
        if (Tremolo > 0) w.Add($"tremolo {N(Tremolo)} {N(TremoloRate)}");
        if (FmDepth > 0) w.Add($"fm {N(FmRatio)} {N(FmDepth)}");
        if (Wave == 0 && Pwm > 0) w.Add($"pwm {N(Pwm)} {N(PwmRate)}");
        if (Ring > 0) w.Add("ring " + N(Ring));
        if (Arp.Count > 0) w.Add($"arp {string.Join(",", Arp.Select(N))} {N(ArpRate)}");
        if (Filter > 0) w.Add($"filter {Filters[Filter]} {(Math.Abs(Cutoff - CutoffTo) < 0.5f ? N(Cutoff) : $"{N(Cutoff)}>{N(CutoffTo)}")} {N(Resonance)}");
        return string.Join(' ', w);
    }

    // The line read, or why not: as cook sound reads it.
    public static (SoundLine? Sound, string Error) Parse(string line)
    {
        SoundLine s = new();
        string[] words = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        for (int i = 0; i < words.Length; i++)
        {
            string w = words[i];
            int wave = Array.IndexOf(Waves, w);
            if (wave >= 0)
            {
                s.Wave = wave;
                continue;
            }
            bool Value(out float v)
            {
                v = 0;
                return i + 1 < words.Length && Number(words[++i], out v);
            }
            if (w is "vol" or "grit" or "soft" or "attack" or "fade" or "duty" or "seed")
            {
                if (!Value(out float v))
                {
                    return (null, $"\"{w}\" wants a number after it");
                }
                switch (w)
                {
                    case "vol": s.Volume = v; break;
                    case "grit": s.Grit = v; break;
                    case "soft": s.Soft = v; break;
                    case "attack": s.Attack = v; break;
                    case "fade": s.Fade = v; break;
                    case "duty": s.Duty = v; break;
                    default: s.Seed = (uint)v; break;
                }
                continue;
            }
            if (w == "vibrato")
            {
                if (!Value(out s.Depth) || !Value(out s.Rate))
                {
                    return (null, "\"vibrato\" wants how much and how fast");
                }
                continue;
            }
            if (w is "tremolo" or "pwm" or "fm")
            {
                if (!Value(out float a) || !Value(out float b))
                {
                    return (null, $"\"{w}\" wants " + (w == "fm" ? "a ratio and how much" : "how much and how fast"));
                }
                if (w == "tremolo") (s.Tremolo, s.TremoloRate) = (a, b);
                else if (w == "pwm") (s.Pwm, s.PwmRate) = (a, b);
                else (s.FmRatio, s.FmDepth) = (a, b);
                continue;
            }
            if (w == "ring")
            {
                if (!Value(out s.Ring))
                {
                    return (null, "\"ring\" wants a ratio of the pitch");
                }
                continue;
            }
            if (w == "arp")
            {
                s.Arp = [];
                if (i + 1 < words.Length)
                {
                    foreach (string part in words[++i].Split(','))
                    {
                        if (!Number(part, out float v)) return (null, "\"arp\" wants semitones, as 0,4,7, and how fast");
                        s.Arp.Add(v);
                    }
                }
                if (s.Arp.Count == 0 || !Value(out s.ArpRate))
                {
                    return (null, "\"arp\" wants semitones, as 0,4,7, and how fast");
                }
                continue;
            }
            if (w == "filter")
            {
                s.Filter = i + 1 < words.Length ? Array.IndexOf(Filters, words[i + 1]) : -1;
                if (s.Filter <= 0)
                {
                    return (null, "\"filter\" wants low, band or high, a cutoff and a resonance");
                }
                i++;
                string[] cut = i + 1 < words.Length ? words[++i].Split('>') : [];
                if (cut.Length is 0 or > 2 || !Number(cut[0], out s.Cutoff) || !Number(cut[^1], out s.CutoffTo) || !Value(out s.Resonance))
                {
                    return (null, "\"filter\" wants low, band or high, a cutoff and a resonance");
                }
                continue;
            }
            if (w.Length > 1 && w.EndsWith('s'))
            {
                if (!Number(w[..^1], out s.Seconds) || s.Seconds <= 0)
                {
                    return (null, $"\"{w}\" isn't a length");
                }
                continue;
            }
            bool slide = w.Contains('>');
            List<float> notes = [];
            foreach (string part in w.Split(slide ? '>' : ','))
            {
                if (!PitchOf(part, out float hz) || hz < 0)
                {
                    return (null, $"\"{w}\" isn't a word a sound has");
                }
                notes.Add(hz);
            }
            if (notes.Count == 0 || (slide && notes.Count != 2))
            {
                return (null, $"\"{w}\" isn't a pitch");
            }
            s.Notes = notes;
            s.Slide = slide;
        }
        return s.Seconds > 30 ? (null, "30 seconds at most") : (s, "");
    }
}

// The samples of a WAV: Read, as cook sound writes them, 16-bit and one channel; ReadAny, any PCM or float WAV, its
// channels mixed to one.
public static class Wav
{
    public static float[]? ReadAny(string path, out int rate)
    {
        rate = 0;
        byte[] b;
        try
        {
            b = File.ReadAllBytes(path);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
        if (b.Length < 12 || b[0] != 'R' || b[8] != 'W')
        {
            return null;
        }
        int channels = 0, bits = 0, format = 0;
        // Chunk sizes are read unsigned and in 64 bits, and each step goes on by at least the chunk's head, so a damaged
        // size ends the walk instead of going back or round for ever.
        long at = 12;
        while (at + 8 <= b.Length)
        {
            int here = (int)at;
            long size = BitConverter.ToUInt32(b, here + 4);
            long body = Math.Min(size, b.Length - at - 8);   // a chunk cut short by the end of the file: what there is of it
            string id = System.Text.Encoding.ASCII.GetString(b, here, 4);
            if (id == "fmt " && body >= 16)
            {
                format = BitConverter.ToUInt16(b, here + 8);
                channels = BitConverter.ToUInt16(b, here + 10);
                rate = BitConverter.ToInt32(b, here + 12);
                bits = BitConverter.ToUInt16(b, here + 22);
                if (format == 0xFFFE && body >= 26)
                {
                    format = BitConverter.ToUInt16(b, here + 32);   // the sub-format's first two bytes
                }
            }
            else if (id == "data" && channels > 0)
            {
                // 8, 16, 24 or 32-bit PCM, or 32-bit float. ADPCM and the rest aren't read.
                bool pcm = (format == 1 || format == 0xFFFE) && bits is 8 or 16 or 24 or 32;
                if (!(pcm || (format == 3 && bits == 32)) || rate <= 0)
                {
                    return null;
                }
                int bytes = bits / 8, frames = (int)(body / ((long)bytes * channels));
                var mono = new float[frames];
                for (int f = 0; f < frames; f++)
                {
                    float sum = 0;
                    for (int c = 0; c < channels; c++)
                    {
                        int p = here + 8 + (f * channels + c) * bytes;
                        sum += (format, bits) switch
                        {
                            (3, 32) => BitConverter.ToSingle(b, p),
                            (_, 8) => (b[p] - 128) / 128f,
                            (_, 16) => BitConverter.ToInt16(b, p) / 32768f,
                            (_, 24) => (b[p] | b[p + 1] << 8 | (sbyte)b[p + 2] << 16) / 8388608f,
                            (_, 32) => BitConverter.ToInt32(b, p) / 2147483648f,
                            _ => 0,
                        };
                    }
                    mono[f] = sum / channels;
                }
                return mono;
            }
            at += 8 + size + (size & 1);
        }
        return null;
    }

    public static float[] Read(string path)
    {
        byte[] b = File.ReadAllBytes(path);
        long at = 12;
        while (at + 8 <= b.Length)
        {
            int here = (int)at;
            long size = BitConverter.ToUInt32(b, here + 4);
            if (b[here] == 'd' && b[here + 1] == 'a' && b[here + 2] == 't' && b[here + 3] == 'a')
            {
                int count = (int)(Math.Min(size, b.Length - at - 8) / 2);
                float[] s = new float[count];
                for (int i = 0; i < count; i++)
                {
                    s[i] = BitConverter.ToInt16(b, here + 8 + i * 2) / 32768f;
                }
                return s;
            }
            at += 8 + size + (size & 1);
        }
        return [];
    }
}

// Plays a WAV file as it is, on each system in its own way.
public static partial class Player
{
    [LibraryImport("winmm.dll", EntryPoint = "PlaySoundW", StringMarshalling = StringMarshalling.Utf16)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool PlaySound(string? sound, IntPtr module, uint flags);

    private static Process? _playing;

    // Whatever is playing, stopped.
    public static void Stop()
    {
        if (OperatingSystem.IsWindows())
        {
            PlaySound(null, IntPtr.Zero, 0);
            return;
        }
        try
        {
            if (_playing is { HasExited: false })
            {
                _playing.Kill();
            }
        }
        catch (InvalidOperationException)
        {
            // It had ended.
        }
    }

    // Played; and, asked to loop, true if it goes round by itself, with no gap (else it is played once, and whoever
    // asked plays it again as it ends).
    public static bool Play(string path, bool loop = false)
    {
        if (OperatingSystem.IsWindows())
        {
            const uint async = 0x1, nodefault = 0x2, looping = 0x8, filename = 0x20000;
            PlaySound(path, IntPtr.Zero, async | nodefault | filename | (loop ? looping : 0));
            return loop;
        }
        try
        {
            if (_playing is { HasExited: false })
            {
                _playing.Kill();
            }
        }
        catch (InvalidOperationException)
        {
            // It had ended.
        }
        foreach (string with in OperatingSystem.IsMacOS() ? ["afplay"] : new[] { "paplay", "aplay" })
        {
            try
            {
                _playing = Process.Start(new ProcessStartInfo(with) { ArgumentList = { path }, UseShellExecute = false, CreateNoWindow = true });
                return false;
            }
            catch (System.ComponentModel.Win32Exception)
            {
                // Not on this system: the next.
            }
        }
        return false;
    }
}

// The wave of a sound, drawn across: the top of it and the bottom of it at each step.
public sealed class WaveView : Control
{
    private float[] _samples = [];

    public float[] Samples
    {
        get => _samples;
        set
        {
            _samples = value;
            InvalidateVisual();
        }
    }

    public override void Render(DrawingContext context)
    {
        Rect r = Bounds;
        context.FillRectangle(new SolidColorBrush(Color.Parse("#0C111B")), new Rect(r.Size), 8);
        double middle = r.Height / 2;
        context.DrawLine(new Pen(new SolidColorBrush(Color.Parse("#2A3550")), 1), new Point(0, middle), new Point(r.Width, middle));
        if (_samples.Length == 0)
        {
            return;
        }
        IBrush wave = new SolidColorBrush(Color.Parse("#8BD17C"));
        int columns = Math.Max(1, (int)r.Width);
        for (int x = 0; x < columns; x++)
        {
            int from = (int)((long)x * _samples.Length / columns), to = Math.Max(from + 1, (int)((long)(x + 1) * _samples.Length / columns));
            float low = 0, high = 0;
            for (int i = from; i < to && i < _samples.Length; i++)
            {
                low = Math.Min(low, _samples[i]);
                high = Math.Max(high, _samples[i]);
            }
            double top = middle - high * (middle - 6), bottom = middle - low * (middle - 6);
            context.FillRectangle(wave, new Rect(x, top, 1, Math.Max(1, bottom - top)));
        }
    }
}
