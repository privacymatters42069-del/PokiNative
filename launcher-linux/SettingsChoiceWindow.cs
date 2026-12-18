using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;

namespace PokiNativeLinux;

sealed class SettingsChoiceWindow : Window
{
    readonly TextBlock status = new()
    {
        FontSize = 13, Foreground = Brush.Parse("#F0ECFF"), TextWrapping = TextWrapping.Wrap,
    };

    public event Action<bool>? ChoiceMade;

    public SettingsChoiceWindow(string legacyPath, string localPath)
    {
        Title = "Launcher settings";
        Width = 620;
        Height = 350;
        MinWidth = 540;
        MinHeight = 310;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Background = Brush.Parse("#14121F");
        var no = new Button { Content = "No, start fresh", Padding = new Thickness(18, 12),
            Background = Brush.Parse("#9C75F4"), Foreground = Brushes.White };
        var yes = new Button { Content = "Yes, use existing settings", Padding = new Thickness(18, 12),
            Background = Brush.Parse("#302A46"), Foreground = Brushes.White };
        no.Click += (_, _) => ChoiceMade?.Invoke(false);
        yes.Click += (_, _) => ChoiceMade?.Invoke(true);
        var buttons = new StackPanel
        {
            Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Spacing = 12,
        };
        buttons.Children.Add(yes);
        buttons.Children.Add(no);
        var content = new StackPanel { Spacing = 18 };
        content.Children.Add(new TextBlock
        {
            Text = "Existing PokiNative launcher settings were found.",
            FontSize = 20, Foreground = Brushes.White, TextWrapping = TextWrapping.Wrap,
        });
        content.Children.Add(new TextBlock
        {
            Text = $"Yes uses the existing shared settings:\n{legacyPath}\n\n" +
                $"No starts fresh and saves settings in this per-launcher profile:\n{localPath}\n\n" +
                "Choose a separate installation folder for a separate game build.",
            FontSize = 14, Foreground = Brush.Parse("#C1B7D1"), TextWrapping = TextWrapping.Wrap,
        });
        content.Children.Add(status);
        content.Children.Add(buttons);
        Content = new Border
        {
            Background = Brush.Parse("#211E32"), Padding = new Thickness(28),
            Child = content,
        };
    }

    public void ShowError(string message)
    {
        status.Text = "Could not save this choice: " + message;
        status.Foreground = Brush.Parse("#FFA9B4");
    }
}
