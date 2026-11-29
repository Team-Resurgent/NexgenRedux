using System.Diagnostics;
using System.Text;
using Avalonia.Threading;

namespace NexgenCook;

// A song held playing by cook music play, on this computer's sound, as the engine plays it: told what to do, and
// telling where it is. A song changed is sent again and taken in as it plays, nothing started again.
public sealed class LivePlayer : IDisposable
{
    private Process? _cook;
    // Its own, for each player: another window's, closing, takes its folder with it, not this one's.
    private readonly string _folder = Path.Combine(Path.GetTempPath(), $"nexgen-cook-live-{Environment.ProcessId}-{Guid.NewGuid():N}");
    private int _made;
    private byte[]? _sent;   // the song as it was last sent

    public event Action<int, int>? At;      // the order and row heard, as each row is
    public event Action? Ended;             // the song ended by itself
    public event Action<string>? Failed;

    public bool Playing { get; private set; }
    public int Order { get; private set; }
    public int Row { get; private set; }

    private bool Started()
    {
        if (_cook is { HasExited: false }) return true;
        if (Cooker.Find() is not { } tool)
        {
            Failed?.Invoke("The cook tool isn't beside this program.");
            return false;
        }
        Directory.CreateDirectory(_folder);
        ProcessStartInfo start = new(tool)
        {
            RedirectStandardInput = true, RedirectStandardOutput = true, UseShellExecute = false, CreateNoWindow = true,
            StandardOutputEncoding = new UTF8Encoding(false), StandardInputEncoding = new UTF8Encoding(false),
        };
        start.ArgumentList.Add("music");
        start.ArgumentList.Add("play");
        try
        {
            _cook = Process.Start(start)!;
        }
        catch (System.ComponentModel.Win32Exception e)
        {
            Failed?.Invoke(e.Message);
            return false;
        }
        Process cook = _cook;
        _ = Task.Run(async () =>
        {
            while (await cook.StandardOutput.ReadLineAsync() is { } line)
                Dispatcher.UIThread.Post(() => Heard(line));
        });
        return true;
    }

    private void Heard(string line)
    {
        if (line.StartsWith("at ", StringComparison.Ordinal))
        {
            string[] w = line.Split(' ');
            if (!Playing || w.Length < 3 || !int.TryParse(w[1], out int order) || !int.TryParse(w[2], out int row)) return;
            Order = order;
            Row = row;
            At?.Invoke(order, row);
        }
        else if (line == "ended")
        {
            Playing = false;
            Ended?.Invoke();
        }
        else if (line.StartsWith("error ", StringComparison.Ordinal))
        {
            Failed?.Invoke(line[6..]);
        }
    }

    private void Send(string line)
    {
        if (!Started()) return;
        try
        {
            _cook!.StandardInput.WriteLine(line);
            _cook.StandardInput.Flush();
        }
        catch (IOException)
        {
            // It has gone: started again next time.
        }
    }

    // The song, as bytes: written to a file of its own (the last one may still be being read) and sent.
    private void SendSong(string how, byte[] song)
    {
        string path = Path.Combine(_folder, $"{_made++ % 8}.mod");
        try
        {
            Directory.CreateDirectory(_folder);
            File.WriteAllBytes(path, song);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Failed?.Invoke($"Can't write the song to play it: {e.Message}");
            return;
        }
        _sent = song;
        Send($"{how} {path}");
    }

    public void Open(byte[] song) => SendSong("open", song);

    // Sent again if it has changed since: heard at once, where it is.
    public void Update(byte[] song)
    {
        if (_sent is null || !song.AsSpan().SequenceEqual(_sent))
            SendSong("update", song);
    }

    public void Play(int order, int row)
    {
        Order = order;
        Row = row;
        Playing = true;
        Send($"play {order} {row}");
    }

    public void Stop()
    {
        if (!Playing) return;
        Playing = false;
        Send("stop");
    }

    // off, song, pattern or once.
    public void Loop(string how) => Send("loop " + how);

    public void Mute(int channel, bool muted) => Send($"mute {channel} {(muted ? 1 : 0)}");

    // Its speed and tempo now, as it plays; 0 leaves one as it is.
    public void Time(int speed, int tempo)
    {
        if (Playing) Send($"time {speed} {tempo}");
    }

    // A note played now on a channel, playing or not: a sample (from 1) at a MOD's period; period 0 lets it go.
    public void Note(int channel, int sample, int period)
    {
        int note = period > 0 ? 49 + (int)Math.Round(12 * Math.Log2(428.0 / period)) : 0;
        Send($"note {channel} {sample} {Math.Clamp(note, 0, 96)}");
    }

    public void Dispose()
    {
        if (_cook is { HasExited: false } cook)
        {
            try
            {
                cook.StandardInput.WriteLine("quit");
                cook.StandardInput.Flush();
                if (!cook.WaitForExit(800)) cook.Kill();
            }
            catch (Exception e) when (e is IOException or InvalidOperationException)
            {
                // It had gone.
            }
        }
        try
        {
            Directory.Delete(_folder, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // Left for the system's cleaning.
        }
    }
}
