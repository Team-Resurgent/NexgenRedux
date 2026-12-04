namespace NexgenCook;

// Files a window makes for a moment (sounds to hear, songs to play, pictures to show), in a folder of its own in the
// system's temporary one: another window closing takes only its own folder with it. Each file a name never used
// before, so one still playing is never written over; the oldest taken away once nothing holds them.
public sealed class TempFiles(string what) : IDisposable
{
    private int _made;
    private readonly Queue<string> _old = new();

    public string Folder { get; } = Path.Combine(Path.GetTempPath(), $"nexgen-cook-{what}-{Environment.ProcessId}-{Guid.NewGuid():N}");

    const int Kept = 24;   // enough that whatever is still playing or being read is among them

    // A new file's path, its folder made if it isn't there.
    public string Next(string ending, string name = "")
    {
        Directory.CreateDirectory(Folder);
        string path = Path.Combine(Folder, $"{name}{_made++}{ending}");
        _old.Enqueue(path);
        while (_old.Count > Kept)
        {
            try
            {
                File.Delete(_old.Peek());
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                break;   // still in use: another time
            }
            _old.Dequeue();
        }
        return path;
    }

    // A new file's path that the turning over above never takes away: for work that may run alongside many others
    // (Re-make All runs one per two processors), its caller deleting it when done.
    public string Own(string ending)
    {
        Directory.CreateDirectory(Folder);
        return Path.Combine(Folder, $"own-{Guid.NewGuid():N}{ending}");
    }

    public void Dispose()
    {
        try
        {
            Directory.Delete(Folder, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // One is still playing: left for the system's cleaning.
        }
    }
}
