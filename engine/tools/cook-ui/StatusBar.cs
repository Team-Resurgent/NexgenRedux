using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;

namespace NexgenCook;

// Along the bottom of a window, edge to edge: "Status" on the left, then what is going on, or Ready when nothing is.
// A problem turns the left of it red.
public sealed class StatusBar : Border
{
    public static readonly StyledProperty<string?> TextProperty = AvaloniaProperty.Register<StatusBar, string?>(nameof(Text));
    public static readonly StyledProperty<bool> WrongProperty = AvaloniaProperty.Register<StatusBar, bool>(nameof(Wrong));

    private static readonly IBrush Bar = SolidColorBrush.Parse("#2A5BB8");
    private static readonly IBrush Caption = SolidColorBrush.Parse("#1D4590");
    private static readonly IBrush Problem = SolidColorBrush.Parse("#C2413C");

    // How far along something is, along the top of the bar: shown while it goes.
    public ProgressBar Progress { get; } = new() { Height = 3, MinHeight = 3, MinWidth = 0, VerticalAlignment = VerticalAlignment.Top, IsVisible = false, Background = Brushes.Transparent, Foreground = Brushes.White };

    private readonly Border _left;
    private readonly TextBlock _caption;
    private readonly TextBlock _message;

    public string? Text
    {
        get => GetValue(TextProperty);
        set => SetValue(TextProperty, value);
    }

    public bool Wrong
    {
        get => GetValue(WrongProperty);
        set => SetValue(WrongProperty, value);
    }

    public StatusBar()
    {
        Background = Bar;
        MinHeight = 26;
        _caption = new TextBlock { Text = "Status", Foreground = Brushes.White, FontWeight = FontWeight.SemiBold, VerticalAlignment = VerticalAlignment.Center };
        _left = new Border { Background = Caption, Padding = new Thickness(14, 3), Child = _caption };
        _message = new TextBlock { Text = "Ready", Foreground = Brushes.White, TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(12, 3) };
        var grid = new Grid { ColumnDefinitions = new ColumnDefinitions("Auto,*") };
        Grid.SetColumn(_message, 1);
        Grid.SetColumnSpan(Progress, 2);
        grid.Children.Add(_left);
        grid.Children.Add(_message);
        grid.Children.Add(Progress);
        Child = grid;
    }

    protected override void OnPropertyChanged(AvaloniaPropertyChangedEventArgs change)
    {
        base.OnPropertyChanged(change);
        if (change.Property == TextProperty)
        {
            _message.Text = string.IsNullOrWhiteSpace(Text) ? "Ready" : Text;
        }
        else if (change.Property == WrongProperty)
        {
            _left.Background = Wrong ? Problem : Caption;
            _caption.Text = Wrong ? "Problem" : "Status";
        }
    }
}
