using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;

namespace NexgenCook;

// A question in a little window of its own, over another: the answer is the button chosen, or null if it was closed.
public static class Ask
{
    public static async Task<string?> Show(Window over, string question, params string[] answers)
    {
        string? chosen = null;
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, HorizontalAlignment = HorizontalAlignment.Right };
        var window = new Window
        {
            Title = over.Title,
            Icon = over.Icon,
            Background = new SolidColorBrush(Color.Parse("#10141F")),
            SizeToContent = SizeToContent.WidthAndHeight,
            CanResize = false,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ShowInTaskbar = false,
            Content = new StackPanel
            {
                Margin = new Thickness(22),
                Spacing = 18,
                MaxWidth = 460,
                Children =
                {
                    new TextBlock { Text = question, TextWrapping = TextWrapping.Wrap, FontSize = 15 },
                    buttons,
                },
            },
        };
        for (int i = 0; i < answers.Length; i++)
        {
            string answer = answers[i];
            var button = new Button { Content = answer, MinWidth = 90, HorizontalContentAlignment = HorizontalAlignment.Center };
            if (i == 0) button.Classes.Add("accent");
            button.Click += (_, _) =>
            {
                chosen = answer;
                window.Close();
            };
            buttons.Children.Add(button);
        }
        window.KeyDown += (_, e) =>
        {
            if (e.Key == Avalonia.Input.Key.Escape) window.Close();
        };
        await window.ShowDialog(over);
        return chosen;
    }
}
