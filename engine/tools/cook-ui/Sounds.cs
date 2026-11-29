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

    private static string N(float v) => v.ToString("0.###", CultureInfo.InvariantCulture);

    private static bool Number(string text, out float v) => float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out v);

    public SoundLine Copy() => new()
    {
        Wave = Wave, Notes = [.. Notes], Slide = Slide, Seconds = Seconds, Volume = Volume, Grit = Grit, Soft = Soft,
        Attack = Attack, Fade = Fade, Depth = Depth, Rate = Rate, Duty = Duty, Seed = Seed,
    };

    public override string ToString()
    {
        List<string> w = [Waves[Wave], Slide ? $"{N(Notes[0])}>{N(Notes[1])}" : string.Join(",", Notes.Select(N)), N(Seconds) + "s", "vol " + N(Volume)];
        if (Grit > 0) w.Add("grit " + N(Grit));
        if (Soft > 0) w.Add("soft " + N(Soft));
        if (Math.Abs(Attack - 0.004f) > 0.0001f) w.Add("attack " + N(Attack));
        if (Math.Abs(Fade - 2) > 0.001f) w.Add("fade " + N(Fade));
        if (Depth > 0) w.Add($"vibrato {N(Depth)} {N(Rate)}");
        if (Wave == 0 && Math.Abs(Duty - 0.5f) > 0.001f) w.Add("duty " + N(Duty));
        if (Seed != 1234567 && (Wave == 4 || Grit > 0)) w.Add("seed " + Seed);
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
                if (!Number(part, out float hz) || hz < 0)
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

// The samples of a WAV that cook sound wrote: 16-bit, one channel.
public static class Wav
{
    public static float[] Read(string path)
    {
        byte[] b = File.ReadAllBytes(path);
        int at = 12;
        while (at + 8 <= b.Length)
        {
            int size = BitConverter.ToInt32(b, at + 4);
            if (b[at] == 'd' && b[at + 1] == 'a' && b[at + 2] == 't' && b[at + 3] == 'a')
            {
                int count = Math.Min(size, b.Length - at - 8) / 2;
                float[] s = new float[count];
                for (int i = 0; i < count; i++)
                {
                    s[i] = BitConverter.ToInt16(b, at + 8 + i * 2) / 32768f;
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

    public static void Play(string path)
    {
        if (OperatingSystem.IsWindows())
        {
            const uint async = 0x1, nodefault = 0x2, filename = 0x20000;
            PlaySound(path, IntPtr.Zero, async | nodefault | filename);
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
        foreach (string with in OperatingSystem.IsMacOS() ? ["afplay"] : new[] { "paplay", "aplay" })
        {
            try
            {
                _playing = Process.Start(new ProcessStartInfo(with) { ArgumentList = { path }, UseShellExecute = false, CreateNoWindow = true });
                return;
            }
            catch (System.ComponentModel.Win32Exception)
            {
                // Not on this system: the next.
            }
        }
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
