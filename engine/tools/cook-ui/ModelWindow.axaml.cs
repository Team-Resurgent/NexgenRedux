using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Platform.Storage;

namespace NexgenCook;

// What cook model info says of a model, and a face take made into an animation of its shapes by cook model face.
public partial class ModelWindow : Window
{
    private static readonly string[] Kinds = ["*.glb", "*.gltf", "*.fbx", "*.obj", "*.stl", "*.ply"];

    public ModelWindow() : this("")
    {
    }

    public ModelWindow(string model)
    {
        InitializeComponent();
        ModelFile.Text = model;
        ModelPick.Click += async (_, _) => await ChooseModel();
        Again.Click += async (_, _) => await Look();
        AddTake.Click += async (_, _) => await AddFaceTake();
        ModelFile.KeyDown += async (_, e) =>
        {
            if (e.Key == Avalonia.Input.Key.Enter)
            {
                await Look();
            }
        };
        Opened += async (_, _) => await Look();
    }

    private string Model => (ModelFile.Text ?? "").Trim().Trim('"');

    private void Say(string text, bool wrong = false)
    {
        Status.Text = text;
        Status.Wrong = wrong;
    }

    private void Clear()
    {
        Summary.Text = "";
        Parts.ItemsSource = null;
        Shapes.ItemsSource = null;
        ShapesHead.Text = "Shapes";
        Animations.Text = "";
        Notes.Text = "";
    }

    private async Task Look()
    {
        Clear();
        if (Model.Length == 0)
        {
            Say("Choose a model.");
            return;
        }
        Say("Looking at it…");
        (int code, string output, string error) = await FontTool.Run(["model", "info", Path.GetFullPath(Model), "--json"]);
        if (code != 0)
        {
            Say(error.Length > 0 ? error.Split('\n')[0] : $"cook model info ended with {code}", true);
            return;
        }
        try
        {
            using JsonDocument d = JsonDocument.Parse(output);
            Show(d.RootElement);
            Say("Ready");
        }
        catch (JsonException)
        {
            Say("The cook tool said something that isn't JSON.", true);
        }
    }

    private void Show(JsonElement j)
    {
        JsonElement size = j.GetProperty("size");
        int bones = j.GetProperty("bones").GetInt32();
        string bends = bones > 0 ? $", {bones} bones" : "";
        Summary.Text = $"{j.GetProperty("vertices").GetInt32():N0} vertices, {j.GetProperty("triangles").GetInt32():N0} triangles{bends}; " +
                       $"{size[0].GetDouble():0.###} by {size[1].GetDouble():0.###} by {size[2].GetDouble():0.###} m";

        List<string> parts = [];
        foreach (JsonElement p in j.GetProperty("parts").EnumerateArray())
        {
            string name = p.GetProperty("name").GetString() is { Length: > 0 } n ? n : "(no name)";
            string lit = p.GetProperty("lit").GetString() is { Length: > 0 } l ? $"lit as {l}" : "lit plainly";
            List<string> has = [$"{p.GetProperty("triangles").GetInt32():N0} triangles", lit];
            if (p.GetProperty("picture").GetBoolean()) has.Add("a picture");
            if (p.GetProperty("normals").GetBoolean()) has.Add("a normal map");
            parts.Add($"{name}: {string.Join(", ", has)}");
        }
        Parts.ItemsSource = parts;

        List<string> shapes = j.GetProperty("shapes").EnumerateArray().Select(s => s.GetString() ?? "").ToList();
        Shapes.ItemsSource = shapes;
        ShapesHead.Text = shapes.Count == 0 ? "Shapes: none" : $"Shapes: {shapes.Count}";
        AddTake.IsEnabled = shapes.Count > 0 && Model.EndsWith(".glb", StringComparison.OrdinalIgnoreCase);
        ToolTip.SetTip(AddTake, shapes.Count == 0 ? "The model has no shapes for a take to move"
            : AddTake.IsEnabled ? "A Live Link Face (ARKit) CSV becomes an animation of the model's shapes, kept in a copy of the glb"
            : "Cook it to a .glb first: a take is added to a glb");

        List<string> animations = [];
        foreach (JsonElement a in j.GetProperty("animations").EnumerateArray())
        {
            string moves = a.GetProperty("shapes").GetBoolean() ? ", moving shapes" : "";
            animations.Add($"\"{a.GetProperty("name").GetString()}\": {a.GetProperty("seconds").GetDouble():0.##} s{moves}");
        }
        Animations.Text = animations.Count == 0 ? "None" : string.Join("\n", animations);

        List<string> notes = j.GetProperty("warnings").EnumerateArray().Select(w => w.GetString() ?? "").ToList();
        Notes.Text = notes.Count == 0 ? "None: it should look as it does elsewhere." : string.Join("\n", notes);
    }

    private async Task ChooseModel()
    {
        IReadOnlyList<IStorageFile> files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A model",
            FileTypeFilter = [new FilePickerFileType("Models") { Patterns = Kinds }, FilePickerFileTypes.All],
        });
        if (files.FirstOrDefault()?.TryGetLocalPath() is { } path)
        {
            ModelFile.Text = path;
            await Look();
        }
    }

    // The take, then where the model with it goes (itself, unless another file is chosen), then cook model face.
    private async Task AddFaceTake()
    {
        IReadOnlyList<IStorageFile> takes = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "A face take: Live Link Face's CSV",
            FileTypeFilter = [new FilePickerFileType("Face takes") { Patterns = ["*.csv"] }, FilePickerFileTypes.All],
        });
        if (takes.FirstOrDefault()?.TryGetLocalPath() is not { } take)
        {
            return;
        }
        string model = Path.GetFullPath(Model);
        IStorageFolder? folder = await StorageProvider.TryGetFolderFromPathAsync(Path.GetDirectoryName(model) ?? "");
        IStorageFile? saved = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "The model with the take in it",
            DefaultExtension = "glb",
            SuggestedFileName = Path.GetFileName(model),
            SuggestedStartLocation = folder,
            FileTypeChoices = [new FilePickerFileType("glb") { Patterns = ["*.glb"] }],
        });
        if (saved?.TryGetLocalPath() is not { } output)
        {
            return;
        }
        string name = Path.GetFileNameWithoutExtension(take);
        Say($"Adding \"{name}\"…");
        AddTake.IsEnabled = false;
        (int code, string said, string error) = await FontTool.Run(["model", "face", model, take, "--name", name, "--out", output]);
        AddTake.IsEnabled = true;
        if (code != 0)
        {
            Say(error.Length > 0 ? error.Split('\n')[0] : $"cook model face ended with {code}", true);
            return;
        }
        ModelFile.Text = output;
        await Look();
        // What it made, and what of the take had no shape to move.
        Say(said.Trim().Replace("\r", "").Replace("\n", "; "));
    }
}
