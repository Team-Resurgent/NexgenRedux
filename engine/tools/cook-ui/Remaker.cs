using System.Text;
using System.Text.Json;

namespace NexgenCook;

// A sample made again by the cook (cook music remake): a note held, from its pitch and harmonics; anything else only
// smoother; at a higher rate, its tuning moved to match so it plays at the same pitch.
public static class Remaker
{
    const int Rate = 8363;   // a sample's speed at C-4 with no tuning

    // How fast it is played at C-4: 8363 a second, moved by its tuning.
    public static double RateOf(SongSample m) => Rate * Math.Pow(2, (m.Relative + m.FineTune / 128.0) / 12);

    // How it is re-made, as last chosen: made as (auto, note, smooth), how bright above the old rate, and how much
    // faster (2 or 4 times, or 0 for 44,100 a second).
    public static string As = "auto";
    public static double Bright = 0.3;
    public static int Times = 4;
    // Its shape: faded in over so many milliseconds, dying away so many times as fast, and its end kept, faded or trimmed.
    public static double AttackMs = 0;
    public static double Decay = 1;
    public static string End = "keep";

    public sealed record Made(string Kind, double Hz, int Rate, int Harmonic, short[] Data, int LoopStart, int LoopLength);

    // What the cook makes of it, not yet put in it; or why not.
    public static async Task<(Made? Made, string Why)> Make(SongSample m, TempFiles temp, int longest)
    {
        if (m.Data.Length < 64) return (null, "it is too short");
        double rate = RateOf(m);
        string from = temp.Own(".wav"), to = temp.Own(".wav");   // its own: other jobs' files never take them
        try
        {
            using (var w = new BinaryWriter(File.Create(from)))
            {
                int r = (int)Math.Round(rate), n = m.Data.Length;
                w.Write("RIFF"u8); w.Write(36 + n * 2); w.Write("WAVEfmt "u8); w.Write(16); w.Write((short)1); w.Write((short)1);
                w.Write(r); w.Write(r * 2); w.Write((short)2); w.Write((short)16); w.Write("data"u8); w.Write(n * 2);
                foreach (short v in m.Data) w.Write(v);
            }
            int made = Times == 0 ? 44100 : (int)Math.Round(Math.Clamp(rate * Times, 4000, 96000));
            List<string> args = ["music", "remake", from, to, "--as", As, "--bright", Bright.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture), "--rate", made.ToString(System.Globalization.CultureInfo.InvariantCulture),
                                 "--attack", AttackMs.ToString("0", System.Globalization.CultureInfo.InvariantCulture),
                                 "--decay", Decay.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture), "--end", End];
            if (m.Loops) args.AddRange(["--loop", $"{m.LoopStart},{m.LoopLength}"]);
            (int code, string output, string error) = await FontTool.Run(args);
            if (code != 0) return (null, error.Length > 0 ? error : $"the cook ended with {code}");
            using JsonDocument j = JsonDocument.Parse(output.Trim().Split('\n')[^1]);
            JsonElement o = j.RootElement;
            byte[] wav = File.ReadAllBytes(to);
            int at = 12;
            while (at + 8 <= wav.Length && Encoding.ASCII.GetString(wav, at, 4) != "data") at += 8 + BitConverter.ToInt32(wav, at + 4);
            if (at + 8 > wav.Length) return (null, "what the cook made can't be read");
            int bytes = Math.Min(BitConverter.ToInt32(wav, at + 4), wav.Length - at - 8);
            var data = new short[bytes / 2];
            Buffer.BlockCopy(wav, at + 8, data, 0, data.Length * 2);
            if (data.Length > longest) return (null, "it would be too long to keep");
            string kind = o.GetProperty("kind").GetString() ?? "";
            return (new Made(kind, kind == "pitched" ? o.GetProperty("hz").GetDouble() : 0, o.GetProperty("rate").GetInt32(),
                             (int)Math.Round(o.GetProperty("harmonic").GetDouble() * 100), data,
                             o.GetProperty("loopStart").GetInt32(), o.GetProperty("loopLength").GetInt32()), "");
        }
        catch (Exception e) when (e is IOException or JsonException or KeyNotFoundException or InvalidOperationException or UnauthorizedAccessException)
        {
            return (null, e.Message);
        }
        finally
        {
            try { File.Delete(from); File.Delete(to); } catch (IOException) { }
        }
    }

    // Put in the sample: its sound, its loop, and its tuning for the rate it was made at.
    public static void Apply(SongSample m, Made made)
    {
        m.Data = made.Data;
        m.LoopStart = made.LoopStart;
        m.LoopLength = made.LoopLength;
        double semitones = 12 * Math.Log2(made.Rate / (double)Rate);
        m.Relative = (int)Math.Floor(semitones);
        m.FineTune = (int)Math.Round((semitones - m.Relative) * 128);
        if (m.FineTune > 127) { m.Relative++; m.FineTune -= 128; }
    }

    public static string Says(Made made) => made.Kind switch
    {
        "pitched" => $"Re-made as a note of {made.Hz:0.#} Hz, {made.Harmonic}% of it its harmonics, at {made.Rate:N0} a second",
        "changing" => $"Its pitch moves, as a voice's or a slide's does, so it was only made smoother, at {made.Rate:N0} a second",
        _ => $"It isn't a note held (a drum, a noise, a voice, a chord), so it was only made smoother, at {made.Rate:N0} a second",
    };
}
