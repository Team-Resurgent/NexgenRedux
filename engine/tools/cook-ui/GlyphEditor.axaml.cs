using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;

namespace NexgenCook;

// One glyph's outline, changed by hand, as sfnedit does. What it gives back is the outline as cook font --edits reads.
public partial class GlyphEditor : Window
{
    private readonly List<string> _undo = [];
    private readonly List<string> _redo = [];
    private bool _settingAdvance;

    // After Done: the outline and advance; Reverted if the font's own is wanted again.
    public string? ResultPath { get; private set; }
    public double ResultAdvance { get; private set; }
    public bool Reverted { get; private set; }

    public GlyphEditor() : this(65, "", 0.5, 0.8, -0.2, false)
    {
    }

    public GlyphEditor(int code, string path, double advance, double ascent, double descent, bool edited)
    {
        InitializeComponent();
        Heading.Text = $"U+{code:X4}";
        Sample.Text = code >= 32 && (code < 0xD800 || code > 0xDFFF) ? char.ConvertFromUtf32(code) : "";
        Title = $"Nexgen Cook: U+{code:X4}";
        View.Shapes = OutlineText.Parse(path);
        View.Advance = advance;
        View.Ascent = ascent;
        View.Descent = descent;
        Revert.IsVisible = edited;
        View.Changing += Remember;
        View.Changed += ShowState;
        MakeLine.Click += (_, _) => Change(() => View.SetKind(1));
        MakeCurve.Click += (_, _) => Change(() => View.SetKind(2));
        MakeCubic.Click += (_, _) => Change(() => View.SetKind(3));
        DeletePoint.Click += (_, _) => Change(View.DeleteChosen);
        DeleteShape.Click += (_, _) => Change(View.DeleteShape);
        ReverseShape.Click += (_, _) => Change(View.Reverse);
        NewShape.Click += (_, _) => Change(() =>
        {
            View.Shapes.Add([]);
            View.Drawing = true;
            View.Shape = View.Index = -1;
        });
        Undo.Click += (_, _) => Step(_undo, _redo);
        Redo.Click += (_, _) => Step(_redo, _undo);
        AdvanceBox.TextChanged += (_, _) =>
        {
            if (!_settingAdvance && double.TryParse(AdvanceBox.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double a) && a >= 0)
            {
                View.Advance = a;
                View.InvalidateVisual();
            }
        };
        Done.Click += (_, _) =>
        {
            View.Drawing = false;
            ResultPath = OutlineText.Write(View.Shapes);
            ResultAdvance = View.Advance;
            Close(true);
        };
        Revert.Click += (_, _) =>
        {
            Reverted = true;
            Close(true);
        };
        Cancel.Click += (_, _) => Close(false);
        KeyDown += (_, e) => Key(e);
        ShowState();
    }

    private string Snapshot() => $"{View.Advance.ToString(CultureInfo.InvariantCulture)}|{OutlineText.Write(View.Shapes)}";

    private void Restore(string snapshot)
    {
        int bar = snapshot.IndexOf('|');
        View.Advance = double.Parse(snapshot[..bar], CultureInfo.InvariantCulture);
        View.Shapes = OutlineText.Parse(snapshot[(bar + 1)..]);
        View.Shape = View.Index = -1;
        View.Drawing = false;
        View.InvalidateVisual();
        ShowState();
    }

    private void Remember()
    {
        string now = Snapshot();
        if (_undo.Count == 0 || _undo[^1] != now)
        {
            _undo.Add(now);
        }
        _redo.Clear();
    }

    private void Change(Action action)
    {
        Remember();
        action();
        View.InvalidateVisual();
        ShowState();
    }

    private void Step(List<string> from, List<string> to)
    {
        if (from.Count == 0)
        {
            return;
        }
        to.Add(Snapshot());
        string back = from[^1];
        from.RemoveAt(from.Count - 1);
        Restore(back);
    }

    private void ShowState()
    {
        _settingAdvance = true;
        AdvanceBox.Text = View.Advance.ToString("0.####", CultureInfo.InvariantCulture);
        _settingAdvance = false;
        int points = View.Shapes.Sum(s => s.Count);
        string chosen = View.Chosen is { } n ? $", point at {n.P.X:0.###}, {n.P.Y:0.###} ending a {(n.Kind switch { 0 => "shape's start", 1 => "line", 2 => "curve", _ => "cubic curve" })}" : "";
        Status.Text = View.Drawing ? "Click to add points; click the first again to close the shape" : $"{View.Shapes.Count} shapes, {points} points{chosen}";
        Undo.IsEnabled = _undo.Count > 0;
        Redo.IsEnabled = _redo.Count > 0;
    }

    private void Key(KeyEventArgs e)
    {
        bool control = e.KeyModifiers.HasFlag(KeyModifiers.Control) || e.KeyModifiers.HasFlag(KeyModifiers.Meta);
        if (e.Source is TextBox)
        {
            return;
        }
        if (e.Key is Avalonia.Input.Key.Delete or Avalonia.Input.Key.Back)
        {
            Change(View.DeleteChosen);
        }
        else if (control && e.Key == Avalonia.Input.Key.Z)
        {
            Step(_undo, _redo);
        }
        else if (control && e.Key == Avalonia.Input.Key.Y)
        {
            Step(_redo, _undo);
        }
        else if (e.Key == Avalonia.Input.Key.Escape && View.Drawing)
        {
            View.Drawing = false;
            View.InvalidateVisual();
            ShowState();
        }
        else
        {
            return;
        }
        e.Handled = true;
    }
}
