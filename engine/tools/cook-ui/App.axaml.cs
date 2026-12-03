using Avalonia;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Markup.Xaml;

namespace NexgenCook;

public class App : Application
{
    public override void Initialize() => AvaloniaXamlLoader.Load(this);

    public override void OnFrameworkInitializationCompleted()
    {
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            MainWindow main = new();
            desktop.MainWindow = main;
            // --theme, with a theme.json or without: the Theme window open as it starts.
            string[] args = desktop.Args ?? [];
            int at = Array.IndexOf(args, "--theme");
            if (at >= 0)
            {
                main.Opened += (_, _) =>
                {
                    ThemeWindow theme = new();
                    if (at + 1 < args.Length)
                    {
                        theme.Open(args[at + 1]);
                    }
                    theme.Show(main);
                };
            }
        }
        base.OnFrameworkInitializationCompleted();
    }
}
