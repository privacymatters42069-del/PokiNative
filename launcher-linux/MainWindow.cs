using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Threading;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using System.Diagnostics;
using System.Text.RegularExpressions;
using System.Text.Json;
using PokiNativeLauncher;

namespace PokiNativeLinux;

sealed partial class MainWindow : Window
{
    internal const string RequirementsUrl = "https://github.com/privacymatters42069-del/PokiNative#requirements";
    internal const string TroubleshootingUrl = "https://github.com/privacymatters42069-del/PokiNative#troubleshooting";
    internal const string IssuesListUrl = "https://github.com/privacymatters42069-del/PokiNative/issues";
    internal const string PullRequestsUrl = "https://github.com/privacymatters42069-del/PokiNative/pulls";

    readonly UserState state;
    readonly ContentControl page = new();
    readonly ScrollViewer contentScroll = new();
    readonly TextBlock status = Text("Ready", 13, "#AFA9C9");
    readonly TextBlock elapsedStatus = Text("", 13, "#AFA9C9");
    readonly TextBox details = new() { IsReadOnly = true, AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, MinHeight = 280 };
    readonly TextBox packLog = new() { IsReadOnly = true, AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, MinHeight = 200 };
    readonly ProgressBar progress = new() { Height = 4, Minimum = 0, Maximum = 100 };
    readonly List<Button> navigation = [];
    readonly List<Action> navigationPages = [];
    readonly List<string> log = [];
    readonly List<Control> operations = [];
    readonly List<Control> packFields = [];
    readonly Canvas padLayer = new() { IsHitTestVisible = false };
    readonly Border sidebarSurface = new();
    readonly Grid root = new();
    // The ring that marks the control the pad (or the keyboard) is on: keyboard focus alone is invisible on the
    // page's custom-styled controls, so pad users could not see which row the stick had reached (the Windows
    // launcher draws a ring on every selectable control). An overlay over the content column, placed from the
    // focused control's window position every pad tick - an adorner cached a pre-layout position and sat in the
    // window's corner instead of over the control, and did not follow scrolling.
    readonly Border padCursor = new() { IsHitTestVisible = false, BorderThickness = new Thickness(2), CornerRadius = new CornerRadius(11), IsVisible = false };
    Control? padCursorTarget;
    readonly Dictionary<string, TextBox> inputs = [];
    readonly Image sidebarLogo = new() { Height = 78, Stretch = Stretch.Uniform, HorizontalAlignment = HorizontalAlignment.Left };
    readonly TextBlock brandTitle = Text("PokiNative", 17);
    readonly Button cancel = new() { Content = "Cancel", IsVisible = false };
    CancellationTokenSource? buildCancellation;
    readonly DispatcherTimer padTimer = new() { Interval = TimeSpan.FromMilliseconds(30) };
    readonly DispatcherTimer teamRefreshTimer = new() { Interval = TimeSpan.FromMilliseconds(350) };
    FileSystemWatcher? teamWatcher;
    ContentControl? homeTeam;
    LinuxGamepad? gamepad;
    readonly Button openGameFolder;
    int padIndex;
    uint padHeld;
    bool padArmed;
    bool padInPage;
    long padRepeatAt;
    bool busy;
    bool buildComplete;
    bool packing;
    bool defaultSettingsSelected;
    bool packInitialized;
    string packBase = "", packUpdate = "", packDlc = "", packOutput = "";
    bool packCompress;

    string Accent => Scarlet() ? "#FF806F" : "#B49AFF";
    string AccentBright => Scarlet() ? "#FFC0B5" : "#D3C4FF";
    string SidebarBackground => Scarlet() ? "#1D0B10" : "#15121F";
    string CardBackground => Scarlet() ? "#281116" : "#211B30";
    string CardRaised => Scarlet() ? "#33141A" : "#282139";
    string MutedText => Scarlet() ? "#B4A1A1" : "#A7A0B7";
    IBrush PageSurface => Brush.Parse(Scarlet() ? "#FF17090C" : "#FF100E19");

    static TextBlock Text(string text, double size = 15, string color = "#F0ECFF") => new()
    {
        Text = text, FontSize = size > 10 && size < 24 ? Math.Max(10, size * 0.85) : size,
        Foreground = Brush.Parse(color), TextWrapping = TextWrapping.Wrap,
    };
    static StackPanel Stack(params Control[] controls) => new StackPanel { Spacing = 12 }.With(controls);
    IBrush CardSurface => new LinearGradientBrush
    {
        StartPoint = new RelativePoint(0, 0, RelativeUnit.Relative),
        EndPoint = new RelativePoint(1, 1, RelativeUnit.Relative),
        GradientStops = new GradientStops
        {
            new(Color.Parse(Scarlet() ? "#F033161D" : "#EB221D30"), 0),
            new(Color.Parse(Scarlet() ? "#F01F0D11" : "#EB181522"), 1),
        },
    };
    Border Card(Control child, string? background = null)
    {
        if (child is StackPanel stack && stack.Children.FirstOrDefault() is TextBlock heading &&
            heading.FontSize is >= 14 and <= 22)
        {
            heading.FontSize = 13;
            heading.FontWeight = FontWeight.SemiBold;
        }
        return new Border
        {
            Child = child, Background = background == null ? CardSurface : Brush.Parse(background),
            BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"),
            BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(15), Padding = new Thickness(17),
        };
    }
    void StyleInput(TextBox input)
    {
        input.Background = Brush.Parse(Scarlet() ? "#28150D11" : "#28110E19");
        input.Foreground = Brush.Parse("#DED7E6");
        input.BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF");
        input.BorderThickness = new Thickness(1);
        input.Padding = new Thickness(10, 8);
        input.FontSize = 10;
    }
    void StyleOption(CheckBox option)
    {
        option.Foreground = Brush.Parse("#E6DFEC");
        option.FontSize = 10;
    }
    ComboBox ChoiceBox(IEnumerable<string> items, string? selected = null)
    {
        string[] options = items.ToArray();
        var choice = new ComboBox
        {
            ItemsSource = options, SelectedItem = MatchChoice(options, selected) ?? options.FirstOrDefault(),
            HorizontalAlignment = HorizontalAlignment.Stretch,
            Background = Brush.Parse(Scarlet() ? "#28150D11" : "#28110E19"),
            Foreground = Brush.Parse("#DED7E6"),
            BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"),
            BorderThickness = new Thickness(1), FontSize = 10,
        };
        return choice;
    }
    static Bitmap Art(string name) => new(AssetLoader.Open(new Uri("avares://PokiNative-Launcher-Linux/Assets/" + name)));
    Button Action(string title, Func<Task> action, bool primary = false)
    {
        var button = new Button { Content = title, Padding = new Thickness(12, 8), CornerRadius = new CornerRadius(9),
            Background = Brush.Parse(primary ? (Scarlet() ? "#FFD0C3" : "#D5C2FF") : (Scarlet() ? "#9C311117" : "#7520172D")),
            Foreground = Brush.Parse(primary ? (Scarlet() ? "#3B1A18" : "#251A39") : "#F4EDFF"),
            BorderBrush = Brush.Parse(primary ? (Scarlet() ? "#FFD0C3" : "#D5C2FF") : (Scarlet() ? "#1AFFB8AB" : "#17E0D6FF")),
            BorderThickness = new Thickness(1), FontSize = 10, FontWeight = FontWeight.SemiBold, MinHeight = 34,
            HorizontalContentAlignment = HorizontalAlignment.Center };
        operations.Add(button);
        button.IsEnabled = !busy;
        button.Click += async (_, _) => { try { await action(); } catch (Exception e) { Report(e.Message); } };
        return button;
    }

    public MainWindow(bool smoke)
    {
        try { state = smoke ? new UserState { Colour = Environment.GetEnvironmentVariable("POKINATIVE_SMOKE_COLOUR") ?? "auto" } : UserState.Load(); }
        catch { state = new UserState(); }
        Title = "PokiNative Launcher";
        Icon = new WindowIcon(AssetLoader.Open(new Uri("avares://PokiNative-Launcher-Linux/Assets/icon-" + (Scarlet() ? "scarlet" : "violet") + ".png")));
        Width = 1280; Height = 800; MinWidth = 780; MinHeight = 650;
        Background = PageSurface;
        status.MaxHeight = 52;
        FontFamily = new FontFamily("DejaVu Sans, sans-serif");
        var sidebar = new StackPanel { Spacing = 7, Margin = new Thickness(14, 18, 14, 0), Width = 162 };
        sidebarLogo.Source = Art("icon-" + (Scarlet() ? "scarlet" : "violet") + ".png");
        sidebarLogo.Width = 40; sidebarLogo.Height = 40;
        var brand = new Grid { ColumnDefinitions = new ColumnDefinitions("44,*"), ColumnSpacing = 6 };
        brand.Children.Add(sidebarLogo);
        brandTitle.Foreground = Brush.Parse(AccentBright);
        var brandText = Stack(brandTitle,
            Text("Linux · " + Program.DisplayVersion, 10, "#B1A6C8"));
        brandText.Spacing = 2;
        Grid.SetColumn(brandText, 1); brand.Children.Add(brandText);
        sidebar.Children.Add(brand);
        sidebar.Children.Add(new Border { Height = 13 });
        sidebar.Children.Add(Text("LIBRARY", 10, MutedText));
        sidebar.Children.Add(new Border { Height = 2 });
        foreach (var (title, glyph, render) in new (string, string, Action)[] {
            ("Home", "⌂", Home), ("Setup", "⇣", Setup), ("Settings", "⚙", Settings), ("Controls", "⊞", Controls),
            ("Saves", "▣", Saves), ("Mods", "▦", Mods), ("Update", "↻", UpdatePage),
            ("Logs", "≡", Logs), ("Tools", "⚒", Tools) })
        {
            int index = navigation.Count;
            var navContent = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12,
                VerticalAlignment = VerticalAlignment.Center };
            navContent.Children.Add(Text(glyph, 17, MutedText));
            navContent.Children.Add(Text(title, 15, MutedText));
            var button = new Button { Content = navContent, HorizontalAlignment = HorizontalAlignment.Stretch,
                HorizontalContentAlignment = HorizontalAlignment.Left, VerticalContentAlignment = VerticalAlignment.Center,
                Padding = new Thickness(11, 8), Background = Brushes.Transparent, Foreground = Brush.Parse(MutedText),
                BorderThickness = new Thickness(1), BorderBrush = Brushes.Transparent, CornerRadius = new CornerRadius(11),
                MinHeight = 43 };
            navigationPages.Add(render);
            button.Click += (_, _) =>
            {
                padIndex = index;
                padInPage = false;
                SelectNavigation(index);
                render();
            };
            navigation.Add(button); sidebar.Children.Add(button);
        }
        openGameFolder = Action("Open game folder", () =>
        {
            if (!File.Exists(Install.Game(state.Target)) || !Directory.Exists(state.Target))
                throw new IOException("Set up the game first.");
            Install.Open(state.Target); return Task.CompletedTask;
        });
        openGameFolder.FontSize = 10;
        openGameFolder.GotFocus += (_, _) => openGameFolder.BorderBrush = Brush.Parse(AccentBright);
        openGameFolder.LostFocus += (_, _) =>
            openGameFolder.BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF");
        var installationCard = new Border
        {
            Background = Brush.Parse("#14FFFFFF"),
            BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(13),
            Padding = new Thickness(10),
            Child = Stack(Text("Linux AppImage", 11), Text("x86-64 · " + Program.DisplayVersion, 9, MutedText), openGameFolder),
        };
        ((StackPanel)installationCard.Child).Spacing = 6;
        var sidebarFooter = new StackPanel { Spacing = 10, Margin = new Thickness(14, 0, 14, 14), Width = 162 };
        sidebarFooter.Children.Add(installationCard);
        sidebarFooter.Children.Add(Text("Help & support", 10, MutedText));
        padTimer.Tick += (_, _) => PollGamepad();
        padCursor.BorderBrush = Brush.Parse(Scarlet() ? "#E26077" : "#9C75F4");
        AddHandler(Control.GotFocusEvent, (_, e) => TrackPadCursor(e.Source as Control));
        root.ColumnDefinitions = new ColumnDefinitions("190,*");
        root.RowDefinitions = new RowDefinitions("*,Auto");
        root.Background = PageSurface;
        sidebarSurface.Background = Brush.Parse(SidebarBackground);
        sidebarSurface.BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF");
        sidebarSurface.BorderThickness = new Thickness(0, 0, 1, 0);
        var sidebarGrid = new Grid { RowDefinitions = new RowDefinitions("*,Auto") };
        sidebarGrid.Children.Add(new ScrollViewer
        {
            Content = sidebar, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
        });
        Grid.SetRow(sidebarFooter, 1);
        sidebarGrid.Children.Add(sidebarFooter);
        sidebarSurface.Child = sidebarGrid;
        root.Children.Add(sidebarSurface);
        contentScroll.Content = page;
        contentScroll.Margin = new Thickness(26, 18, 26, 16);
        contentScroll.HorizontalScrollBarVisibility = Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled;
        Grid.SetColumn(contentScroll, 1); root.Children.Add(contentScroll);
        Grid.SetColumn(padLayer, 1); root.Children.Add(padLayer);   // above the content, not hit-testable
        padLayer.Children.Add(padCursor);
        cancel.Click += (_, _) => buildCancellation?.Cancel();
        teamRefreshTimer.Tick += (_, _) =>
        {
            teamRefreshTimer.Stop();
            if (homeTeam != null) homeTeam.Content = TeamCards();
        };
        var statusRow = new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto"), ColumnSpacing = 8 };
        statusRow.Children.Add(status);
        elapsedStatus.HorizontalAlignment = HorizontalAlignment.Right;
        statusRow.Children.Add(elapsedStatus);
        Grid.SetColumn(elapsedStatus, 1);
        var footer = Stack(progress, statusRow, cancel);
        footer.Margin = new Thickness(218, 12, 32, 20);
        Grid.SetRow(footer, 1); Grid.SetColumnSpan(footer, 2); root.Children.Add(footer);
        Content = root;
        Closing += (_, e) => { if (busy) { e.Cancel = true; Report(packing
            ? "Wait for NUP packing to finish before closing the launcher."
            : "Cancel the build and wait for it to stop before closing the launcher."); } };
        Closing += (_, e) =>
        {
            if (e.Cancel) return;
            padTimer.Stop();
            teamRefreshTimer.Stop();
            teamWatcher?.Dispose();
            gamepad?.Dispose();
            gamepad = null;
        };
        Opened += (_, _) =>
        {
            if (smoke) return;
            gamepad = new LinuxGamepad();
            if (!gamepad.Initialize(out string error))
            {
                gamepad.Dispose();
                gamepad = null;
                Report("Controller input unavailable: " + error);
                return;
            }
            padTimer.Start();
        };
        SelectNavigation(0);
        Home();
        if (!smoke) Opened += async (_, _) =>
        {
            string iniPath = Path.Combine(state.Target, "build", "game", "pokinative.ini");
            try
            {
                // Deleted before the message so closing the box cannot keep the old file.
                if (!Ini.DeleteIfUnversioned(iniPath)) return;
            }
            catch (Exception e)
            {
                Report("Could not remove the old pokinative.ini file: " + e.Message);
                return;
            }
            var ok = new Button { Content = "OK" };
            var notice = new Window
            {
                Title = "Configuration out of date",
                Width = 520,
                Height = 220,
                WindowStartupLocation = WindowStartupLocation.CenterOwner,
                Content = Card(Stack(Text(Ini.UnversionedConfigurationMessage), ok)),
            };
            ok.Click += (_, _) => notice.Close();
            await notice.ShowDialog(this);
        };
        if (!smoke) Opened += async (_, _) =>
        {
            if (!File.Exists(Install.Game(state.Target))) return;
            try
            {
                byte[] icon = EditionIcon();
                await Task.Run(() => Install.PinLauncher(state.Target, icon));
            }
            catch (Exception e) { Report("Could not create the launcher shortcut: " + e.Message); }
        };
        if (!smoke) Opened += async (_, _) =>
        {
            if (!File.Exists(Install.Game(state.Target)) ||
                Install.BuiltWith(state.Target) == Program.GameBuildRevision) return;
            string extension = Path.GetExtension(state.Base);
            bool nup = extension.Equals(".nup", StringComparison.OrdinalIgnoreCase);
            if (!File.Exists(state.Base) || (!nup && !File.Exists(state.Update)) ||
                ((state.Keys.Length > 0 || Install.KeysNeeded(state.Base, state.Dlc, state.Firmware)) && !File.Exists(state.Keys)) ||
                (state.Firmware.Length > 0 && !Install.FirmwareFound(state.Firmware)))
            {
                Setup();
                Report("This launcher has updated game files. Select your game files in Setup and choose Install / update / repair.");
                return;
            }
            try
            {
                Report("Updated game files detected. Rebuilding the local game …");
                await Build(fromSavedState: true);
            }
            catch (Exception e) { Report("Could not rebuild the game for this launcher revision: " + e.Message); }
        };
        if (smoke) Opened += async (_, _) =>
        {
            await CheckHomeActions();
            foreach (var (name, show) in new (string, Action)[] { ("home", Home), ("setup", Setup),
                ("settings", Settings), ("controls", Controls), ("update", UpdatePage), ("saves", Saves),
                ("mods", Mods), ("tools", Tools),
                ("complete", () => { buildComplete = true; progress.IsVisible = false; Logs(); }) })
            {
                show();
                await Task.Delay(250);
                using var image = new RenderTargetBitmap(new PixelSize((int)Bounds.Width, (int)Bounds.Height), new Vector(96, 96));
                image.Render(this);
                image.Save(Path.Combine(Environment.CurrentDirectory, "linux-launcher-" + name + ".png"));
            }
            Close();
        };
    }

    async Task CheckHomeActions()
    {
        string previousTarget = state.Target;
        string testRoot = Path.Combine(Path.GetTempPath(), "pokinative-home-check-" + Guid.NewGuid().ToString("N"));
        string gameDirectory = Path.Combine(testRoot, "build", "game");
        string game = Install.Game(testRoot);
        try
        {
            state.Target = testRoot;
            Home();
            await Task.Delay(250);
            Button setup = page.GetVisualDescendants().OfType<Button>().Single(b => Equals(b.Content, "Set up now"));
            if (!setup.IsEffectivelyVisible || setup.Bounds.Height <= 0) throw new InvalidOperationException("Home setup action is not visible.");
            setup.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            if (!inputs.ContainsKey("target")) throw new InvalidOperationException("Home setup action did not open Setup.");

            Directory.CreateDirectory(gameDirectory);
            File.WriteAllText(game, "");
            Home();
            await Task.Delay(250);
            Button play = page.GetVisualDescendants().OfType<Button>().Single(b => Equals(b.Content, "Play"));
            if (!play.IsEffectivelyVisible || play.Bounds.Height <= 0) throw new InvalidOperationException("Home Play action is not visible.");
            modsBusy = true;
            play.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            if (status.Text != "Wait for mod changes to finish before starting the game.")
                throw new InvalidOperationException("Home Play action did not use the game start checks.");
            modsBusy = false;
            File.Delete(game);
            play.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            if (status.Text != "Set up the game or select its installation folder first.")
                throw new InvalidOperationException("Home Play action did not handle a missing game.");
            Console.WriteLine("PASS Home setup and Play actions");
        }
        finally
        {
            modsBusy = false;
            if (File.Exists(game)) File.Delete(game);
            if (Directory.Exists(gameDirectory)) Directory.Delete(gameDirectory);
            string buildDirectory = Path.Combine(testRoot, "build");
            if (Directory.Exists(buildDirectory)) Directory.Delete(buildDirectory);
            if (Directory.Exists(testRoot)) Directory.Delete(testRoot);
            state.Target = previousTarget;
            Home();
        }
    }

    void Page(string eyebrow, string title, params Control[] children)
    {
        var titleText = Text(title, 34);
        titleText.FontWeight = FontWeight.Bold;
        var body = Stack(titleText);
        body.Spacing = 8;
        foreach (Control control in children) body.Children.Add(control);
        padCursorTarget = null;
        padCursor.IsVisible = false;
        page.Content = PageShell(eyebrow, body);
    }

    Control PageShell(string pageName, Control body)
    {
        var shell = new StackPanel
        {
            Spacing = 14, MaxWidth = 1220, HorizontalAlignment = HorizontalAlignment.Stretch,
        };
        body.HorizontalAlignment = HorizontalAlignment.Stretch;
        shell.Children.Add(body);
        return shell;
    }
    void SelectNavigation(int index)
    {
        foreach (var button in navigation)
        {
            button.Background = Brushes.Transparent;
            button.BorderBrush = Brushes.Transparent;
            button.Foreground = Brush.Parse(MutedText);
            button.FontWeight = FontWeight.Normal;
            if (button.Content is StackPanel row)
                foreach (var child in row.Children.OfType<TextBlock>()) child.Foreground = Brush.Parse(MutedText);
        }
        if (index >= 0 && index < navigation.Count)
        {
            navigation[index].Background = new LinearGradientBrush
            {
                StartPoint = new RelativePoint(0, 0, RelativeUnit.Relative),
                EndPoint = new RelativePoint(1, 0, RelativeUnit.Relative),
                GradientStops = new GradientStops
                {
                    new(Color.Parse(Scarlet() ? "#3DD33631" : "#3D976EE7"), 0),
                    new(Color.Parse(Scarlet() ? "#14FF806F" : "#14B49AFF"), 1),
                },
            };
            navigation[index].BorderBrush = Brush.Parse(Scarlet() ? "#26FF806F" : "#26B49AFF");
            navigation[index].Foreground = Brush.Parse(AccentBright);
            navigation[index].FontWeight = FontWeight.SemiBold;
            if (navigation[index].Content is StackPanel row)
                foreach (var child in row.Children.OfType<TextBlock>()) child.Foreground = Brush.Parse(AccentBright);
        }
    }

    void PollGamepad()
    {
        if (gamepad == null) return;
        MovePadCursor();   // the ring follows scrolling and late layout without waiting for input
        if (!IsActive || !gamepad.TryRead(out uint now))
        {
            padHeld = 0;
            padArmed = false;
            return;
        }
        if (!padArmed)
        {
            padHeld = now;
            padArmed = now == 0;
            return;
        }

        uint pressed = LinuxGamepad.NewlyPressed(now, padHeld);
        long time = Environment.TickCount64;
        const uint directionMask = LinuxGamepad.UpButton | LinuxGamepad.DownButton |
            LinuxGamepad.LeftButton | LinuxGamepad.RightButton;
        uint directions = now & directionMask;
        if (directions != 0 && (directions & padHeld) == directions && time >= padRepeatAt)
        {
            pressed |= directions;
            padRepeatAt = time + 130;
        }
        else if ((pressed & directionMask) != 0)
            padRepeatAt = time + 400;
        padHeld = now;
        if (pressed == 0) return;

        if ((pressed & LinuxGamepad.MenuButton) != 0)
        {
            RunControllerAction(StartGame);
            return;
        }
        if ((pressed & (LinuxGamepad.PreviousButton | LinuxGamepad.NextButton)) != 0)
        {
            int step = (pressed & LinuxGamepad.NextButton) != 0 ? 1 : -1;
            padIndex = (padIndex + step + navigation.Count) % navigation.Count;
            ShowControllerSelection();
            return;
        }

        if (padInPage) PadInPage(pressed);
        else PadInSidebar(pressed);
    }

    void PadInSidebar(uint pressed)
    {
        int count = navigation.Count + 2;
        if ((pressed & LinuxGamepad.UpButton) != 0) padIndex = (padIndex + count - 1) % count;
        if ((pressed & LinuxGamepad.DownButton) != 0) padIndex = (padIndex + 1) % count;
        if ((pressed & (LinuxGamepad.UpButton | LinuxGamepad.DownButton)) != 0)
            ShowControllerSelection();

        if ((pressed & LinuxGamepad.ConfirmButton) == 0) return;
        if (padIndex == navigation.Count)
        {
            RunControllerAction(StartGame);
            return;
        }
        if (padIndex == navigation.Count + 1)
        {
            if (openGameFolder.IsEffectivelyEnabled) openGameFolder.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            return;
        }
        padInPage = true;
        navigationPages[padIndex]();
        List<Control> targets = ControllerTargets();
        if (targets.Count > 0) FocusController(targets[0]);
    }

    void ShowControllerSelection()
    {
        padInPage = false;
        if (padIndex == navigation.Count)
        {
            SelectNavigation(0);
            navigationPages[0]();
            navigation[0].Focus();
            return;
        }
        if (padIndex == navigation.Count + 1)
        {
            openGameFolder.Focus();
            return;
        }
        SelectNavigation(padIndex);
        navigationPages[padIndex]();
        navigation[padIndex].Focus();
    }

    List<Control> ControllerTargets()
    {
        var targets = new List<(Control Control, Point Position)>();
        foreach (Control control in page.GetVisualDescendants().OfType<Control>())
        {
            if (!control.IsVisible || !control.IsEffectivelyEnabled || !control.Focusable ||
                control is not (Button or CheckBox or ComboBox or Slider)) continue;
            Point? position = control.TranslatePoint(new Point(0, 0), page);
            if (position.HasValue) targets.Add((control, position.Value));
        }
        return targets.OrderBy(x => x.Position.Y).ThenBy(x => x.Position.X).Select(x => x.Control).ToList();
    }

    void FocusController(Control control)
    {
        control.Focus();
        Point? position = control.TranslatePoint(new Point(0, 0), page);
        if (!position.HasValue) return;
        double top = contentScroll.Offset.Y, bottom = top + contentScroll.Viewport.Height;
        if (position.Value.Y < top)
            contentScroll.Offset = new Vector(contentScroll.Offset.X, Math.Max(0, position.Value.Y));
        else if (position.Value.Y + control.Bounds.Height > bottom)
            contentScroll.Offset = new Vector(contentScroll.Offset.X,
                Math.Max(0, position.Value.Y + control.Bounds.Height - contentScroll.Viewport.Height));
    }

    // Places the ring over the focused control: the overlay canvas covers the scroll viewport, so the control's
    // position translated into the canvas is where the ring must sit, wherever the page is scrolled to. Called
    // when focus moves and on every pad tick, so the ring follows scrolling and late layout.
    void MovePadCursor()
    {
        if (padCursorTarget is not Control control) { padCursor.IsVisible = false; return; }
        Point? p = control.TranslatePoint(new Point(0, 0), padLayer);
        if (p is not Point pos) { padCursor.IsVisible = false; return; }
        Canvas.SetLeft(padCursor, pos.X - 4);
        Canvas.SetTop(padCursor, pos.Y - 4);
        padCursor.Width = control.Bounds.Width + 8;
        padCursor.Height = control.Bounds.Height + 8;
        padCursor.IsVisible = true;
    }

    // Moves the pad cursor ring to the newly focused control of the page. Controls outside the page (the
    // sidebar's own highlight) clear the ring.
    void TrackPadCursor(Control? control)
    {
        padCursorTarget = null;
        padCursor.IsVisible = false;
        if (control is not (Button or CheckBox or ComboBox or Slider)) return;
        bool inPage = false;
        for (Visual? v = control; v is not null; v = v.GetVisualParent())
            if (v == page) { inPage = true; break; }
        if (!inPage) return;
        padCursorTarget = control;
        MovePadCursor();
        // focus fires before the fresh page's layout pass; without this the ring would size and place itself
        // from the pre-layout bounds (it rendered as a small circle near the page's top-left corner)
        Dispatcher.UIThread.Post(MovePadCursor, DispatcherPriority.Loaded);
    }

    void PadInPage(uint pressed)
    {
        Control? focus = page.GetVisualDescendants().OfType<Control>().FirstOrDefault(c => c.IsFocused);
        if (focus is ComboBox open && open.IsDropDownOpen)
        {
            if ((pressed & LinuxGamepad.UpButton) != 0 && open.SelectedIndex > 0) open.SelectedIndex--;
            if ((pressed & LinuxGamepad.DownButton) != 0 && open.SelectedIndex < open.Items.Count - 1) open.SelectedIndex++;
            if ((pressed & (LinuxGamepad.ConfirmButton | LinuxGamepad.BackButton)) != 0) open.IsDropDownOpen = false;
            return;
        }
        if ((pressed & LinuxGamepad.BackButton) != 0)
        {
            padInPage = false;
            if (padIndex < navigation.Count) navigation[padIndex].Focus();
            return;
        }

        uint directions = pressed & (LinuxGamepad.UpButton | LinuxGamepad.DownButton |
            LinuxGamepad.LeftButton | LinuxGamepad.RightButton);
        if (directions != 0)
        {
            int dx = (directions & LinuxGamepad.RightButton) != 0 ? 1 :
                (directions & LinuxGamepad.LeftButton) != 0 ? -1 : 0;
            int dy = (directions & LinuxGamepad.DownButton) != 0 ? 1 :
                (directions & LinuxGamepad.UpButton) != 0 ? -1 : 0;
            if (dx != 0 && focus is Slider slider)
                slider.Value = Math.Clamp(slider.Value + dx * Math.Max(1, (slider.Maximum - slider.Minimum) / 20),
                    slider.Minimum, slider.Maximum);
            else if (dx != 0 && focus is ComboBox combo && combo.Items.Count > 0)
                combo.SelectedIndex = Math.Clamp(combo.SelectedIndex + dx, 0, combo.Items.Count - 1);
            else MoveControllerFocus(focus, dx, dy);
            return;
        }

        if ((pressed & LinuxGamepad.ConfirmButton) == 0 || focus == null) return;
        switch (focus)
        {
            // CheckBox derives from Button, so its own case must stand first: a Click event alone toggles nothing.
            case CheckBox check when check.IsEffectivelyEnabled:
                check.IsChecked = check.IsChecked != true;
                break;
            case Button button when button.IsEffectivelyEnabled:
                button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                break;
            case ComboBox combo when combo.IsEffectivelyEnabled:
                combo.IsDropDownOpen = true;
                break;
        }
    }

    void MoveControllerFocus(Control? current, int dx, int dy)
    {
        List<Control> targets = ControllerTargets();
        if (targets.Count == 0) return;
        if (current == null || !targets.Contains(current))
        {
            FocusController(targets[0]);
            return;
        }
        Point? from = current.TranslatePoint(new Point(0, 0), page);
        if (!from.HasValue) return;
        Rect here = new(from.Value, current.Bounds.Size);
        double hx = here.Left + here.Width / 2, hy = here.Top + here.Height / 2;
        var next = targets.Where(c => c != current).Select(c =>
        {
            Point? point = c.TranslatePoint(new Point(0, 0), page);
            if (!point.HasValue) return (Control: c, Valid: false, Score: double.MaxValue);
            Rect rect = new(point.Value, c.Bounds.Size);
            double x = rect.Left + rect.Width / 2 - hx, y = rect.Top + rect.Height / 2 - hy;
            double along = dx != 0 ? x * dx : y * dy, across = dx != 0 ? Math.Abs(y) : Math.Abs(x);
            bool lane = dx != 0 ? rect.Top < here.Bottom && rect.Bottom > here.Top :
                rect.Left < here.Right && rect.Right > here.Left;
            return (Control: c, Valid: along > 4 && (dx == 0 || lane),
                Score: dx == 0 ? along * 10000 + across : along + across * 2);
        }).Where(x => x.Valid).OrderBy(x => x.Score).FirstOrDefault();
        if (next.Control != null) FocusController(next.Control);
        else if (dx < 0)
        {
            padInPage = false;
            if (padIndex < navigation.Count) navigation[padIndex].Focus();
        }
    }

    void RunControllerAction(Action action)
    {
        try { action(); }
        catch (Exception e) { Report(e.Message); }
    }
    bool Scarlet()
    {
        if (state.Colour == "scarlet") return true;
        if (state.Colour == "violet") return false;
        try { return File.ReadAllText(Path.Combine(state.Target, "build", "setup_info.json")).Contains("scarlet"); }
        catch { return false; }
    }
    byte[] EditionIcon()
    {
        using var stream = AssetLoader.Open(new Uri("avares://PokiNative-Launcher-Linux/Assets/icon-" +
            (Scarlet() ? "scarlet" : "violet") + ".png"));
        using var bytes = new MemoryStream();
        stream.CopyTo(bytes);
        return bytes.ToArray();
    }
    void ApplyEdition()
    {
        string name = Scarlet() ? "scarlet" : "violet";
        Background = PageSurface;
        root.Background = PageSurface;
        sidebarSurface.Background = Brush.Parse(SidebarBackground);
        Icon = new WindowIcon(AssetLoader.Open(new Uri("avares://PokiNative-Launcher-Linux/Assets/icon-" + name + ".png")));
        sidebarLogo.Source = Art("icon-" + name + ".png");
        brandTitle.Foreground = Brush.Parse(AccentBright);
        padCursor.BorderBrush = Brush.Parse(Accent);
        SelectNavigation(padIndex);
    }
    void Home()
    {
        bool installed = File.Exists(Install.Game(state.Target));
        var heroBody = new Grid { ColumnDefinitions = new ColumnDefinitions("*,*") };
        var banner = new Border
        {
            CornerRadius = new CornerRadius(22), ClipToBounds = true,
            Child = new Image { Source = Art("banner-" + (Scarlet() ? "scarlet" : "violet") + ".jpg"),
                Height = 620, Stretch = Stretch.UniformToFill, VerticalAlignment = VerticalAlignment.Top },
        };
        Grid.SetColumnSpan(banner, 2);
        heroBody.Children.Add(banner);
        var logo = new Image { Source = Art("logo-" + (Scarlet() ? "scarlet" : "violet") + ".png"),
            Width = 180, Height = 64, Stretch = Stretch.Uniform,
            HorizontalAlignment = HorizontalAlignment.Left };
        var heroCopy = Stack(
            Text(installed ? "READY TO PLAY  ·  LOCAL BUILD" : "GET STARTED", 9, AccentBright),
            logo,
            Text(installed ? "Your next adventure\nstarts here." : "Build your PC version\nand play.", 22),
            Text(installed ? "Your game is built and ready. Jump back in, or manage your installation." : "Choose your own game files to get started.", 11, MutedText));
        var homeAction = Action(installed ? "Play" : "Set up now", () => { StartGame(); return Task.CompletedTask; }, true);
        homeAction.HorizontalAlignment = HorizontalAlignment.Left;
        homeAction.Margin = new Thickness(0, 0, 8, 8);
        heroCopy.Children.Add(homeAction);
        heroCopy.Spacing = 6;
        heroCopy.VerticalAlignment = VerticalAlignment.Center;
        var heroPanel = new Border
        {
            VerticalAlignment = VerticalAlignment.Stretch,
            Padding = Scarlet() ? new Thickness(28, 12, 10, 12) : new Thickness(10, 12, 28, 12),
            Background = new LinearGradientBrush
            {
                StartPoint = new RelativePoint(0, 0, RelativeUnit.Relative),
                EndPoint = new RelativePoint(1, 0, RelativeUnit.Relative),
                GradientStops = Scarlet()
                    ? new GradientStops { new(Color.Parse("#E51D0B10"), 0), new(Color.Parse("#CF361116"), .55),
                        new(Color.Parse("#08360E13"), 1) }
                    : new GradientStops { new(Color.Parse("#08110E19"), 0), new(Color.Parse("#CF110E19"), .55),
                        new(Color.Parse("#E5110E19"), 1) },
            },
            Child = heroCopy,
        };
        Grid.SetColumn(heroPanel, Scarlet() ? 0 : 1);
        heroBody.Children.Add(heroPanel);
        var hero = new Border
        {
            Height = 274, CornerRadius = new CornerRadius(22), ClipToBounds = true,
            BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"), BorderThickness = new Thickness(1),
            Child = heroBody,
        };
        var content = Stack(hero);
        var hasDlc = installed && Directory.Exists(Path.Combine(state.Target, "game", "dlc")) &&
            Directory.EnumerateDirectories(Path.Combine(state.Target, "game", "dlc")).Any();
        var facts = new Grid { ColumnDefinitions = new ColumnDefinitions("*,*,*"), ColumnSpacing = 14 };
        Border Fact(string glyph, string label, string value, string sub)
        {
            var icon = new Border
            {
                Width = 32, Height = 32, CornerRadius = new CornerRadius(9),
                Background = Brush.Parse(Scarlet() ? "#20FF806F" : "#20B49AFF"),
                BorderBrush = Brush.Parse(Scarlet() ? "#38FF806F" : "#38B49AFF"),
                BorderThickness = new Thickness(1),
                Child = Text(glyph, 13, AccentBright),
            };
            icon.Child.HorizontalAlignment = HorizontalAlignment.Center;
            icon.Child.VerticalAlignment = VerticalAlignment.Center;
            var copy = Stack(Text(label, 9, MutedText), Text(value, 11), Text(sub, 8, "#8F889D"));
            copy.Spacing = 2;
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("32,*"), ColumnSpacing = 10,
                VerticalAlignment = VerticalAlignment.Center };
            row.Children.Add(icon);
            Grid.SetColumn(copy, 1);
            row.Children.Add(copy);
            var fact = new Border
            {
                MinHeight = 66, Background = CardSurface, BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"),
                BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(14), Padding = new Thickness(11, 8),
                Child = row,
            };
            return fact;
        }
        facts.Children.Add(Fact("▤", "Game version", installed ? "4.0.0" : "Not installed",
            installed ? "Pokémon " + (Scarlet() ? "Scarlet" : "Violet") + " · Latest installed build"
                : "Pokémon " + (Scarlet() ? "Scarlet" : "Violet")));
        var updateFact = Fact("✦", "Additional content", installed ? (hasDlc ? "DLC detected" : "No DLC found") : "Optional",
            installed ? (hasDlc ? "Included in this installation" : "Not included in this installation") : "Additional content");
        Grid.SetColumn(updateFact, 1); facts.Children.Add(updateFact);
        var dlcFact = Fact("◷", "Game update", installed ? "Version 4.0.0" : "Selected during setup",
            installed ? "Latest installed update" : "Select your own game files");
        Grid.SetColumn(dlcFact, 2); facts.Children.Add(dlcFact);
        content.Children.Add(facts);
        homeTeam = new ContentControl { Content = TeamCards() };
        content.Children.Add(homeTeam);
        WatchTeam();
        var helpLinks = new WrapPanel { HorizontalAlignment = HorizontalAlignment.Center };
        foreach (var (label, url) in new (string Label, string Url)[]
        {
            ("Requirements", RequirementsUrl),
            ("Troubleshooting", TroubleshootingUrl),
            ("Open GitHub issues", IssuesListUrl),
            ("Contribute on GitHub", PullRequestsUrl),
        })
        {
            var link = Action(label, () => { Install.Open(url); return Task.CompletedTask; });
            link.Padding = new Thickness(12, 8);
            link.Margin = new Thickness(0, 0, 8, 0);
            helpLinks.Children.Add(link);
        }
        var help = Stack(Text("Linux quick help", 13, AccentBright),
            Text("Experimental · x86-64 · glibc 2.38+ · current Vulkan 1.3 · 16 GB RAM recommended · ~30 GB free. " +
                "prod.keys required except for .nup-only installs.", 11, MutedText),
            helpLinks);
        help.Spacing = 6;
        content.Children.Add(Card(help));
        page.Content = new Border
        {
            Background = Brush.Parse(Scarlet() ? "#FF17090C" : "#FF100E19"),
            Child = PageShell("Home", content),
        };
    }
    Control? TeamCards()
    {
        string file = Path.Combine(Install.Profile(state.Target), "team.json");
        if (!File.Exists(file)) return null;
        try
        {
            var icons = new Dictionary<(int, int), string>();
            string directory = Path.Combine(state.Target, "build", "game", "icons");
            string catalog = Path.Combine(directory, "catalog.txt");
            if (File.Exists(catalog)) foreach (string line in File.ReadLines(catalog))
            {
                string[] parts = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
                if (parts.Length == 3 && int.TryParse(parts[0], out int species) && int.TryParse(parts[1], out int form))
                    icons.TryAdd((species, form), Path.Combine(directory, parts[2] + ".png"));
            }
            using var json = JsonDocument.Parse(File.ReadAllText(file));
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("*,*,*,*,*,*"),
                ColumnSpacing = 14, Margin = new Thickness(0, 8, 0, 0) };
            int column = 0;
            foreach (var member in json.RootElement.GetProperty("team").EnumerateArray().Take(6))
            {
                int species = member.GetProperty("species").GetInt32();
                int form = member.TryGetProperty("form", out var f) ? f.GetInt32() : 0;
                string nick = member.GetProperty("nickname").GetString() ?? "?";
                int level = member.GetProperty("level").GetInt32();
                bool shiny = member.TryGetProperty("shiny", out var shine) && shine.GetBoolean();
                var box = new StackPanel { Spacing = 3, HorizontalAlignment = HorizontalAlignment.Stretch };
                if ((icons.TryGetValue((species, form), out string? path) || icons.TryGetValue((species, 0), out path)) && File.Exists(path))
                    box.Children.Add(new Image { Source = new Bitmap(path), Width = 54, Height = 54,
                        Stretch = Stretch.Uniform, HorizontalAlignment = HorizontalAlignment.Left });
                else box.Children.Add(Text(nick.Length > 0 ? nick[..1].ToUpperInvariant() : "?", 26,
                    Scarlet() ? "#FFA9B4" : "#C9ADFF"));
                var name = Text((shiny ? "★  " : "") + nick, 13);
                name.TextWrapping = TextWrapping.NoWrap;
                name.TextTrimming = TextTrimming.CharacterEllipsis;
                name.FontSize = 10;
                box.Children.Add(name);
                box.Children.Add(Text("Lv. " + level, 9, MutedText));
                var card = new Border { MinWidth = 0, MinHeight = 112, Padding = new Thickness(10),
                    Background = CardSurface, BorderBrush = Brush.Parse(Scarlet() ? "#1AFFB8AB" : "#17E0D6FF"),
                    BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(15), Child = box };
                Grid.SetColumn(card, column++);
                row.Children.Add(card);
            }
            return row.Children.Count == 0 ? null : Stack(Text("Your current team", 14),
                Text("Party from your latest in-game save", 9, MutedText), row);
        }
        catch (Exception e)
        {
            Report("Could not load saved team data: " + e.Message);
            return null;
        }
    }
    void ScheduleTeamRefresh() => Dispatcher.UIThread.Post(() =>
    {
        teamRefreshTimer.Stop();
        teamRefreshTimer.Start();
    });

    void WatchTeam()
    {
        if (string.IsNullOrWhiteSpace(state.Target)) return;
        string profile = Install.Profile(state.Target);
        if (teamWatcher?.Path == profile) return;
        teamWatcher?.Dispose();
        teamWatcher = null;
        if (!Directory.Exists(profile)) return;
        teamWatcher = new FileSystemWatcher(profile, "team.json")
        {
            NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.FileName,
        };
        FileSystemEventHandler changed = (_, _) => ScheduleTeamRefresh();
        teamWatcher.Changed += changed;
        teamWatcher.Created += changed;
        teamWatcher.Renamed += (_, _) => ScheduleTeamRefresh();
        teamWatcher.EnableRaisingEvents = true;
    }
    void ProcessGame()
    {
        Directory.CreateDirectory(Install.Profile(state.Target));
        WatchTeam();
        var process = System.Diagnostics.Process.Start(Install.StartInfo(state.Target, state.DeckControls)) ?? throw new IOException("Could not start the game.");
        Report("PokiNative started.");
        process.EnableRaisingEvents = true;
        process.Exited += (_, _) => Dispatcher.UIThread.Post(() =>
        {
            Report($"PokiNative exited (code {process.ExitCode}).");
            if (homeTeam != null) homeTeam.Content = TeamCards();
        });
    }

    void StartGame()
    {
        if (busy) return;
        if (modsBusy) throw new IOException("Wait for mod changes to finish before starting the game.");
        if (!File.Exists(Install.Game(state.Target)))
        {
            Setup();
            Report("Set up the game or select its installation folder first.");
            return;
        }
        if (Install.GameRunning) throw new IOException("PokiNative is already running.");
        ProcessGame();
    }

    Control Pick(string key, string title, string value, bool folder, Action<string> save, params string[] extensions)
    {
        var box = new TextBox { Text = value, Watermark = title, IsEnabled = !busy, MinWidth = 100 };
        StyleInput(box);
        inputs[key] = box;
        box.LostFocus += (_, _) =>
        {
            try { save(box.Text?.Trim() ?? ""); state.Save(); }
            catch (IOException e) { Report(e.Message); }
            catch (UnauthorizedAccessException e) { Report(e.Message); }
        };
        async Task Browse(bool chooseFolder)
        {
            string? path;
            if (chooseFolder)
            {
                var selected = await StorageProvider.OpenFolderPickerAsync(new() { Title = title, AllowMultiple = false });
                path = selected.FirstOrDefault()?.Path.LocalPath;
            }
            else
            {
                var selected = await StorageProvider.OpenFilePickerAsync(new() { Title = title, AllowMultiple = false,
                    FileTypeFilter = [new(title) { Patterns = extensions.Select(e => "*." + e).ToArray() }] });
                path = selected.FirstOrDefault()?.Path.LocalPath;
            }
            if (path != null) { box.Text = path; save(path); state.Save(); }
        }
        bool folderAndZip = folder && extensions.Length > 0;
        var browse = Action(folderAndZip ? "Folder…" : "Browse …", () => Browse(folder));
        var row = new Grid { ColumnDefinitions = new ColumnDefinitions(folderAndZip ? "*,Auto,Auto" : "*,Auto"), ColumnSpacing = 10 };
        row.Children.Add(box);
        Grid.SetColumn(browse, 1);
        row.Children.Add(browse);
        if (folderAndZip)
        {
            var zip = Action("ZIP…", () => Browse(false));
            Grid.SetColumn(zip, 2);
            row.Children.Add(zip);
        }
        return Stack(Text(title, 13, "#C1B7D1"), row);
    }
    void Setup()
    {
        SelectNavigation(1);
        inputs.Clear();
        var sections = new List<Control>
        {
            Card(Stack(Text("Installation folder", 20), Pick("target", "Folder for PokiNative", state.Target, true, v => state.Target = v))),
            Card(Stack(Text("Your game files", 20),
                Pick("base", "Base game (.xci, .nsp, or .nup)", state.Base, false, v => state.Base = v, "xci", "nsp", "nup"),
                Pick("update", "Update (.nsp; required unless using .nup)", state.Update, false, v => state.Update = v, "nsp"),
                Pick("keys", "Your console's prod.keys (not needed for a .nup alone)", state.Keys, false, v => state.Keys = v, "keys"),
                Pick("firmware", "Firmware folder or .zip (optional; without it NSP or NUP use free fonts, no button icons)", state.Firmware, true, v => state.Firmware = v, "zip"),
                Pick("dlc", "DLC (.nsp, optional)", state.Dlc, false, v => state.Dlc = v, "nsp"))),
            Card(Stack(Text("Ready to build", 20),
                Text("The AppImage includes the compiler, Python, and required development files. Select your own game files and allow at least 30 GB of free disk space. The first build can take a while.", 14, "#C1B7D1"))),
            Action("Install / update / repair", Build, true),
        };
        if (File.Exists(Install.Game(state.Target)))
            sections.Add(Card(Stack(Text("Free disk space", 20),
                Text("Remove generated code, compiler files, and build-only source files. The game, game data, settings, saves, and shader caches stay.", 14, "#C1B7D1"),
                Action("Clean setup files", ConfirmCleanupBuildFiles))));
        sections.Add(Card(Stack(Text("Steam", 20),
            Text("Add this launcher as a non-Steam game with its PokiNative library artwork, or fill in the artwork of the PokiNative shortcut that already exists. Close Steam first: it rewrites the shortcut list when it exits. The game itself keeps running as before.", 14, "#C1B7D1"),
            Action("Set up Steam shortcut and artwork", SteamSetup))));
        Page("Setup", "Build your game on Linux", sections.ToArray());
    }

    void Tools()
    {
        SelectNavigation(8);
        packFields.Clear();
        if (!packInitialized)
        {
            packBase = state.Base;
            packUpdate = state.Update;
            packDlc = state.Dlc;
            packInitialized = true;
        }
        Control FileRow(string title, string initial, bool output, Action<string> save, out TextBox box, params string[] extensions)
        {
            var input = new TextBox { Text = initial, Watermark = title, IsEnabled = !busy, MinWidth = 100 };
            StyleInput(input);
            box = input;
            packFields.Add(input);
            input.TextChanged += (_, _) => save(input.Text ?? "");
            var browse = Action("Browse …", async () =>
            {
                string? path;
                if (output)
                {
                    var selected = await StorageProvider.SaveFilePickerAsync(new()
                    {
                        Title = title, SuggestedFileName = "game.nup", DefaultExtension = "nup",
                        FileTypeChoices = [new(title) { Patterns = ["*.nup"] }],
                    });
                    path = selected?.Path.LocalPath;
                }
                else
                {
                    var selected = await StorageProvider.OpenFilePickerAsync(new()
                    {
                        Title = title, AllowMultiple = false,
                        FileTypeFilter = [new(title) { Patterns = extensions.Select(e => "*." + e).ToArray() }],
                    });
                    path = selected.FirstOrDefault()?.Path.LocalPath;
                }
                if (path != null) input.Text = path;
            });
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto"), ColumnSpacing = 10 };
            row.Children.Add(input);
            Grid.SetColumn(browse, 1);
            row.Children.Add(browse);
            return Stack(Text(title, 13, "#C1B7D1"), row);
        }

        var baseRow = FileRow("Base game (.xci or .nsp)", packBase, false, value => packBase = value, out var baseBox, "xci", "nsp");
        var updateRow = FileRow("Update (.nsp)", packUpdate, false, value => packUpdate = value, out var updateBox, "nsp");
        var dlcRow = FileRow("DLC (.nsp, optional)", packDlc, false, value => packDlc = value, out var dlcBox, "nsp");
        var outputRow = FileRow("Output NUP", packOutput, true, value => packOutput = value, out var outputBox, "nup");
        var compress = new CheckBox { Content = "Compress with zstd", IsChecked = packCompress, IsEnabled = !busy };
        StyleOption(compress);
        compress.IsCheckedChanged += (_, _) => packCompress = compress.IsChecked == true;
        packFields.Add(compress);
        if (packLog.Parent is Border old) old.Child = null;
        Page("Tools", "Pack a standard NUP archive",
            Card(Stack(Text("Pack NUP", 20),
                Text("Uses the installation folder and prod.keys selected in Setup. Packing needs substantial free space and can take a long time.", 14, "#C1B7D1"),
                baseRow, updateRow, dlcRow, outputRow, compress,
                Action("Pack NUP", () => PackNup(baseBox.Text?.Trim() ?? "", updateBox.Text?.Trim() ?? "",
                    dlcBox.Text?.Trim() ?? "", outputBox.Text?.Trim() ?? "", compress.IsChecked == true), true))),
            Card(packLog));
    }

    async Task PackNup(string basePath, string update, string dlc, string output, bool compress)
    {
        if (busy) return;
        string? problem = NupPacking.Validate(state.Target, basePath, update, dlc, state.Keys, output);
        if (problem != null) throw new IOException(problem);
        string root = Path.GetFullPath(state.Target);
        basePath = Path.GetFullPath(basePath);
        update = Path.GetFullPath(update);
        if (dlc.Length > 0) dlc = Path.GetFullPath(dlc);
        output = Path.GetFullPath(output);
        string keys = Path.GetFullPath(state.Keys);
        var args = NupPacking.Arguments(output, basePath, update, dlc, keys, compress);
        var elapsedWatch = Stopwatch.StartNew();
        var elapsedTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        void UpdateElapsed() => elapsedStatus.Text = $"Elapsed {FormatElapsed(elapsedWatch.Elapsed)}";
        elapsedTimer.Tick += (_, _) => UpdateElapsed();
        UpdateElapsed();
        elapsedTimer.Start();
        busy = true;
        packing = true;
        foreach (Control c in operations) c.IsEnabled = false;
        foreach (Control c in packFields) c.IsEnabled = false;
        foreach (TextBox c in inputs.Values) c.IsEnabled = false;
        progress.IsVisible = true;
        progress.IsIndeterminate = true;
        packLog.Text = "";
        void PackLine(string line)
        {
            packLog.Text += line + Environment.NewLine;
            packLog.CaretIndex = packLog.Text.Length;
            AppendLog(line);
            if (NupPacking.Stage(line) is string stage) status.Text = stage;
        }
        status.Text = "Starting NUP packing...";
        PackLine("Starting NUP packing...");
        try
        {
            await Install.Run(Install.Python(root), args, root,
                line => Dispatcher.UIThread.Invoke(() => PackLine(line)), CancellationToken.None);
            PackLine("NUP packing completed successfully.");
            status.Text = "NUP packed successfully.";
            string logPath = Path.ChangeExtension(output, ".log");
            try
            {
                using var file = new FileStream(logPath, FileMode.CreateNew, FileAccess.Write, FileShare.Read);
                using var writer = new StreamWriter(file);
                await writer.WriteAsync(packLog.Text);
                PackLine("Log saved to: " + logPath);
            }
            catch (IOException e) { PackLine("NUP created, but the log could not be saved: " + e.Message); }
            catch (UnauthorizedAccessException e) { PackLine("NUP created, but the log could not be saved: " + e.Message); }
        }
        catch (Exception e)
        {
            PackLine("NUP packing failed: " + e.Message);
            status.Text = "NUP packing failed. See the packing log for details.";
        }
        finally
        {
            elapsedTimer.Stop();
            elapsedWatch.Stop();
            UpdateElapsed();
            busy = false;
            packing = false;
            foreach (Control c in operations) c.IsEnabled = true;
            foreach (Control c in packFields) c.IsEnabled = true;
            foreach (TextBox c in inputs.Values) c.IsEnabled = true;
            progress.IsVisible = false;
            progress.IsIndeterminate = false;
        }
    }

    async Task ConfirmCleanupBuildFiles()
    {
        var yes = new Button { Content = "Clean setup files" };
        var no = new Button { Content = "Cancel" };
        var dialog = new Window
        {
            Title = "Free disk space?",
            Width = 560,
            Height = 300,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Content = Card(Stack(
                Text("This removes generated C, intermediate objects, copied compiler/tool files, and build source files. The game executable, required game data, settings, saves, and shader caches are preserved."),
                Text("A later rebuild will take longer because those files must be unpacked and generated again. The launcher package contains the build tools, so rebuilding can work offline while that launcher is available. If you no longer have it, download it again (Internet required).", 13, "#C1B7D1"),
                yes, no)),
        };
        yes.Click += (_, _) => dialog.Close(true);
        no.Click += (_, _) => dialog.Close(false);
        if (!await dialog.ShowDialog<bool>(this)) return;
        if (busy || modsBusy) return;
        busy = true;
        foreach (Control c in operations) c.IsEnabled = false;
        try
        {
            await Task.Run(() => Install.CleanupBuildFiles(state.Target));
            Report("Build-only files removed. The game, saves, and settings were kept.");
        }
        finally
        {
            busy = false;
            foreach (Control c in operations) c.IsEnabled = true;
        }
    }
    Task Build() => Build(fromSavedState: false);

    // The Steam button runs without a build: finding Steam, reading shortcuts.vdf, and drawing the artwork are
    // all local work, so one Report line names what was done for each Steam profile.
    async Task SteamSetup()
    {
        if (busy) return;
        busy = true;
        foreach (Control c in operations) c.IsEnabled = false;
        try
        {
            // The shortcut has to keep working after this launcher copy is gone (a test copy from Downloads,
            // an updated AppImage): point it at the pinned launcher beside the game when one is installed,
            // which is also where the desktop shortcuts lead.
            string pinned = Path.Combine(state.Target, "PokiNative-Linux-Launcher.AppImage");
            string launcher = File.Exists(pinned) ? pinned : UserState.LauncherPath;
            Report("Steam: " + await Task.Run(() => Steam.Setup(launcher, Scarlet)));
        }
        finally
        {
            busy = false;
            foreach (Control c in operations) c.IsEnabled = true;
        }
    }

    async Task Build(bool fromSavedState)
    {
        if (busy) return;
        if (modsBusy) throw new IOException("Wait for mod changes to finish before building or repairing.");
        buildComplete = false;
        if (!fromSavedState)
        {
            state.Target = inputs["target"].Text?.Trim() ?? "";
            state.Base = inputs["base"].Text?.Trim() ?? "";
            state.Update = inputs["update"].Text?.Trim() ?? "";
            state.Keys = inputs["keys"].Text?.Trim() ?? "";
            state.Firmware = inputs["firmware"].Text?.Trim() ?? "";
            state.Dlc = inputs["dlc"].Text?.Trim() ?? "";
        }
        string baseExtension = Path.GetExtension(state.Base);
        bool nup = baseExtension.Equals(".nup", StringComparison.OrdinalIgnoreCase);
        // A NUP alone is unencrypted and needs no prod.keys; a typed path must still exist.
        if (!File.Exists(state.Base) || (!nup && !File.Exists(state.Update)) ||
            ((state.Keys.Length > 0 || Install.KeysNeeded(state.Base, state.Dlc, state.Firmware)) && !File.Exists(state.Keys)))
            throw new IOException("Select the base game, its update unless it is a NUP package, and prod.keys " +
                                  "(a .nup needs them only with a DLC or a firmware).");
        if (nup && state.Update.Length > 0)
            throw new IOException("The NUP package already supplies the game update. Clear the separate update field.");
        if (state.Firmware.Length > 0 && !Install.FirmwareFound(state.Firmware))
            throw new IOException("The firmware folder or .zip was not found. Leave it empty to use the free fallback fonts.");
        if (string.IsNullOrWhiteSpace(state.Target)) throw new IOException("Choose an installation folder.");
        state.Save();
        var elapsedWatch = Stopwatch.StartNew();
        var elapsedTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        void UpdateElapsed() => elapsedStatus.Text = $"Elapsed {FormatElapsed(elapsedWatch.Elapsed)}";
        elapsedTimer.Tick += (_, _) => UpdateElapsed();
        UpdateElapsed();
        elapsedTimer.Start();
        busy = true;
        foreach (Control c in operations) c.IsEnabled = false;
        foreach (TextBox c in inputs.Values) c.IsEnabled = false;
        buildCancellation = new CancellationTokenSource();
        cancel.IsVisible = true;
        progress.IsVisible = true;
        progress.IsIndeterminate = true;
        Logs();
        string runOutcome = "failed";
        try
        {
            await Task.Run(() => Install.Build(state, s => Dispatcher.UIThread.Post(() => Report(s)), buildCancellation.Token));
            await Dispatcher.UIThread.InvokeAsync(() => { }); // drain queued build messages before showing the final state
            var installWatch = Stopwatch.StartNew();
            string installOutcome = "completed";
            try
            {
                byte[] icon = EditionIcon();
                string? installed = await Task.Run(() => Install.PinLauncher(state.Target, icon));
                if (installed != null) Report("Launcher and direct game shortcuts created: " + installed);
            }
            catch (Exception e)
            {
                installOutcome = "failed";
                Report("Game built, but launcher shortcut could not be created: " + e.Message);
            }
            finally
            {
                installWatch.Stop();
                Install.WriteTiming(state.Target, "launcher_install", installWatch.ElapsedMilliseconds, installOutcome, Report);
            }
            buildComplete = true;
            runOutcome = "completed";
            ApplyEdition();
            Report("Build complete. PokiNative is ready to play.");
            progress.Value = 100;
            progress.IsVisible = false;
            Logs();
        }
        catch (OperationCanceledException) { Report("Build cancelled. The next run resumes after completed steps."); }
        finally
        {
            elapsedTimer.Stop();
            elapsedWatch.Stop();
            UpdateElapsed();
            string outcome = buildCancellation.IsCancellationRequested ? "cancelled" : runOutcome;
            Install.WriteTiming(state.Target, "launcher_total", elapsedWatch.ElapsedMilliseconds, outcome, Report);
            busy = false;
            foreach (Control c in operations) c.IsEnabled = true;
            cancel.IsVisible = false;
            progress.IsIndeterminate = false;
            if (buildComplete) progress.IsVisible = false;
            buildCancellation.Dispose(); buildCancellation = null;
        }
    }

    internal static string? MatchChoice(IEnumerable<string> choices, string? value)
    {
        if (string.IsNullOrWhiteSpace(value)) return null;
        string normalized = NormalizeOptionValue(value);
        return choices.FirstOrDefault(choice => NormalizeOptionValue(choice) == normalized);
    }

    static string NormalizeOptionValue(string value) =>
        string.Concat(value.Where(c => !char.IsWhiteSpace(c))).Replace('×', 'x').ToLowerInvariant();

    internal static string FormatElapsed(TimeSpan elapsed)
    {
        var hours = ((long)elapsed.TotalHours).ToString("00");
        var minutes = elapsed.Minutes.ToString("00");
        var seconds = elapsed.Seconds.ToString("00");
        return hours + ":" + minutes + ":" + seconds;
    }

    void Settings()
    {
        defaultSettingsSelected = false;
        var ini = new Ini(Path.Combine(state.Target, "build", "game", "pokinative.ini"));
        var fps = ChoiceBox(["30", "40", "45", "60", "90", "120", "144", "display"], ini.Get("fps_limit") ?? "60");
        var size = ChoiceBox(["800x450", "854x480", "960x720", "1080x1920", "1200x800", "1280x720", "1280x800",
            "1440x1080", "1600x900", "1620x1080", "1920x1080", "1920x1200", "2560x1080", "2560x1440",
            "3440x1440", "3840x2160", "5120x1440"], ini.Get("window_size") ?? "1280x800");
        bool renderScaleAvailable = File.Exists(Path.Combine(state.Target, "build", "svhost_supported.txt")) &&
            File.ReadAllText(Path.Combine(state.Target, "build", "svhost_supported.txt")).Trim() == "1";
        // The game renders only these sizes when svhost is on (runtime/resolution.c sv_host_decide): other saved
        // sizes fall back to the game's own 1080p.
        string[] renderChoices = ["800x450", "854x480", "1280x720", "1920x1080", "2560x1440", "3840x2160",
            "2560x1080", "3440x1440", "5120x1440", "1440x1080", "1620x1080", "1280x800", "1920x1200", "1080x1920"];
        string savedOutput = ini.Get("output_res") ?? "1920x1080";
        var renderScale = ChoiceBox(renderChoices, renderChoices.Contains(savedOutput) ? savedOutput : "1920x1080");
        renderScale.IsEnabled = renderScaleAvailable;
        var scale = ChoiceBox(["fsr", "bilinear"], ini.Get("upscaler") ?? "fsr");
        var shadow = ChoiceBox(["0", "2048", "3072", "4096", "off"], ini.Get("shadow_res") ?? "0");
        var ao = ChoiceBox(["0", "1", "2", "3"], ini.Get("ao") ?? "0");
        var indirectLight = ChoiceBox(["0", "1", "2", "3"], ini.Get("indirect_light") ?? "0");
        string[] detailLevels = ["1", "1.5", "2", "2.5", "3"];
        string[] detailNames = ["Original game", "1.5x", "2x", "2.5x", "3x"];
        string[] objectViewLevels = ["0", "1", "2"];
        string[] peopleViewLevels = ["48", "70", "100"];
        string[] pokemonViewLevels = ["auto", "40", "60", "100", "150"];
        int Saved(string[] levels, string key, int fallback)
        {
            int index = Array.IndexOf(levels, ini.Get(key));
            return index < 0 ? fallback : index;
        }
        var terrainDetail = ChoiceBox(["Original game", "1.5x", "2x (default)", "2.5x", "3x"], "2x (default)");
        string[] clodLevels = ["1", "1.25", "1.5", "2", "3"];
        var clodDetail = ChoiceBox(["Original game", "1.25x", "1.5x", "2x", "3x"], "Original game");
        clodDetail.SelectedIndex = Saved(clodLevels, "clod_detail", 2);
        var cliffDetail = ChoiceBox(detailNames, detailNames[2]);
        var objectDetail = ChoiceBox(detailNames, detailNames[2]);
        var treeDetail = ChoiceBox(detailNames, detailNames[4]);
        var treeView = ChoiceBox(detailNames, detailNames[0]);
        var itemView = ChoiceBox(detailNames, detailNames[2]);
        treeDetail.SelectedIndex = Saved(detailLevels, "tree_detail", 4);
        treeView.SelectedIndex = Saved(detailLevels, "tree_view", 0);
        itemView.SelectedIndex = Saved(detailLevels, "item_view", 2);
        var objectView = ChoiceBox(["Original game", "Larger objects earlier (default)", "Even earlier"], "Larger objects earlier (default)");
        var peopleView = ChoiceBox(["Game (48 m)", "70 m", "100 m"], "Game (48 m)");
        var pokemonView = ChoiceBox(["Automatic (40 m, 60 m from switch2 up)", "40 m", "60 m", "100 m", "150 m"],
            "Automatic (40 m, 60 m from switch2 up)");
        terrainDetail.SelectedIndex = Saved(detailLevels, "terrain_detail", 2);
        cliffDetail.SelectedIndex = Saved(detailLevels, "cliff_detail", 2);
        objectDetail.SelectedIndex = Saved(detailLevels, "object_detail", 2);
        objectView.SelectedIndex = Saved(objectViewLevels, "field_promotion", 1);
        peopleView.SelectedIndex = Saved(peopleViewLevels, "people_view", 0);
        pokemonView.SelectedIndex = Saved(pokemonViewLevels, "pokemon_view", 0);
        var population = ChoiceBox(["0", "switch", "switch2", "enhanced", "extreme"], ini.Get("population") ?? "switch");
        string Capped(string key, int maximum, string fallback) =>
            int.TryParse(ini.Get(key), out int saved) && saved > maximum ? maximum.ToString() : ini.Get(key) ?? fallback;
        var peopleShown = ChoiceBox(["12", "24", "36", "48"], Capped("people_shown", 48, "12"));
        string[] peopleLevels = ["1", "2", "4", "6", "8", "10"];
        string[] pokemonLevels = ["1", "2", "4", "6", "8"];
        var peopleDetail = ChoiceBox(["Game (8 m)", "16 m", "32 m", "48 m", "64 m", "80 m"], "Game (8 m)");
        var pokemonDetail = ChoiceBox(["Game (10 m)", "20 m", "40 m", "60 m", "80 m"], "Game (10 m)");
        peopleDetail.SelectedIndex = Math.Max(0, Array.IndexOf(peopleLevels, Capped("people_detail", 10, "1")));
        pokemonDetail.SelectedIndex = Math.Max(0, Array.IndexOf(pokemonLevels, Capped("pokemon_detail", 8, "1")));
        var performancePreset = ChoiceBox(PerformancePresets.Names, "Balanced");
        string lazy = ini.Get("core_lazy") ?? "1";
        string ahead = ini.Get("acquire_ahead") ?? "1";
        var stutter = ChoiceBox(["off", "standard", "aggressive"],
            lazy != "0" ? "aggressive" : ahead != "0" ? "standard" : "off");
        var runAhead = ChoiceBox(["0", "1", "2", "3"], ini.Get("run_ahead") ?? "1");
        void ApplyPerformancePreset()
        {
            PerformancePresetSettings values = PerformancePresets.Get((string)performancePreset.SelectedItem!);
            shadow.SelectedItem = values.ShadowResolution;
            ao.SelectedItem = values.AmbientOcclusion;
            indirectLight.SelectedItem = values.IndirectLight;
            stutter.SelectedItem = values.StutterReduction;
            runAhead.SelectedItem = values.RunAhead;
            Report((string)performancePreset.SelectedItem! + " preset selected. Click Save settings to apply it.");
        }
        bool gameInstalled = File.Exists(Install.Game(state.Target));
        performancePreset.IsEnabled = gameInstalled;
        var applyPresetButton = Action("Apply preset", () => { ApplyPerformancePreset(); return Task.CompletedTask; });
        applyPresetButton.IsEnabled = gameInstalled;
        var replayAsync = new CheckBox { Content = "Replay command buffers on a second thread",
            IsChecked = (ini.Get("replay_async") ?? "0") == "1" };
        StyleOption(replayAsync);
        var present = ChoiceBox(["mailbox", "fifo", "immediate"], ini.Get("vk_present") ?? "mailbox");
        var overlay = ChoiceBox(["off", "fps", "full"], ini.Get("perf_overlay") ?? "off");
        var gpu = ChoiceBox([""], ini.Get("gpu_name") ?? "");
        var colour = ChoiceBox(["auto", "violet", "scarlet"], state.Colour);
        colour.SelectionChanged += (_, _) =>
        {
            if (colour.SelectedItem is not string selected) return;
            state.Colour = selected;
            state.Save();
            ApplyEdition();
        };
        var sharpness = new Slider { Minimum = 0, Maximum = 100, Value = int.TryParse(ini.Get("sharpness"), out int value) ? Math.Clamp(value, 0, 100) : 80,
            Foreground = Brush.Parse(Accent) };
        var handheld = new CheckBox { Content = "Handheld mode (720p, lower GPU load)", IsChecked = ini.Get("operation_mode") == "handheld" };
        var fullscreen = new CheckBox { Content = "Fullscreen", IsChecked = ini.Get("fullscreen") == "1" };
        size.IsEnabled = fullscreen.IsChecked != true;
        fullscreen.IsCheckedChanged += (_, _) => size.IsEnabled = fullscreen.IsChecked != true;
        var noExclusives = new CheckBox { Content = "All version-exclusive Pokémon", IsChecked = ini.Get("no_exclusives") == "1" };
        var noTradeEvo = new CheckBox { Content = "Trade evolutions without trading", IsChecked = ini.Get("no_trade_evo") == "1" };
        var safeSubmit = new CheckBox { Content = "Submit GPU work immediately (compatibility)", IsChecked = ini.Get("submit_defer") == "0" };
        var keepHotMemory = new CheckBox { Content = "Keep hot memory active (compatibility)", IsChecked = ini.Get("hot_cool") == "0" };
        var staticColor = new CheckBox { Content = "AMD black geometry workaround", IsChecked = ini.Get("vk_static_color") == "1" };
        var intelNoHiz = new CheckBox { Content = "Intel blue layer workaround", IsChecked = ini.Get("intel_no_hiz") == "1" };
        bool fsr3Active = ini.Get("fsr3") == "1";
        var fsr2 = new CheckBox { Content = "AMD FSR 2 (temporal anti-aliasing)",
            IsChecked = ini.Get("fsr2") == "1" && !fsr3Active };
        var fsr2Window = new CheckBox { Content = "FSR 2 output at window size (when larger than the scene)",
            IsChecked = ini.Get("fsr2_out") == "window" && !fsr3Active, IsEnabled = fsr2.IsChecked == true };
        var fsr3 = new CheckBox { Content = "AMD FSR 3.1.4 (experimental temporal upscaling)", IsChecked = fsr3Active };
        var fsr3Window = new CheckBox { Content = "FSR 3 output at window size (when larger than the scene)",
            IsChecked = ini.Get("fsr3_out") == "window", IsEnabled = fsr3Active };
        var fsr3FrameGen = ChoiceBox(["Off", "2x (AMD FSR 3)"],
            ini.Get("fsr3_fg") == "1" ? "2x (AMD FSR 3)" : "Off");
        void RestoreDefaultSettings()
        {
            defaultSettingsSelected = true;
            fps.SelectedItem = "60";
            size.SelectedItem = "1280x800";
            renderScale.SelectedItem = "1920x1080";
            scale.SelectedItem = "fsr";
            shadow.SelectedItem = "0";
            ao.SelectedItem = "0";
            indirectLight.SelectedItem = "0";
            terrainDetail.SelectedIndex = 2;
            clodDetail.SelectedIndex = 2;
            treeDetail.SelectedIndex = 4;
            treeView.SelectedIndex = 0;
            itemView.SelectedIndex = 2;
            cliffDetail.SelectedIndex = 2;
            objectDetail.SelectedIndex = 2;
            objectView.SelectedIndex = 1;
            peopleView.SelectedIndex = 0;
            pokemonView.SelectedIndex = 0;
            population.SelectedItem = "switch";
            peopleShown.SelectedItem = "12";
            peopleDetail.SelectedIndex = 0;
            pokemonDetail.SelectedIndex = 0;
            performancePreset.SelectedItem = "Balanced";
            stutter.SelectedItem = "aggressive";
            runAhead.SelectedItem = "1";
            replayAsync.IsChecked = false;
            present.SelectedItem = "mailbox";
            overlay.SelectedItem = "off";
            gpu.SelectedItem = "";
            sharpness.Value = 80;
            handheld.IsChecked = false;
            fullscreen.IsChecked = false;
            noExclusives.IsChecked = false;
            noTradeEvo.IsChecked = false;
            safeSubmit.IsChecked = false;
            keepHotMemory.IsChecked = false;
            staticColor.IsChecked = false;
            intelNoHiz.IsChecked = false;
            fsr2.IsChecked = false;
            fsr2Window.IsChecked = false;
            fsr3.IsChecked = false;
            fsr3Window.IsChecked = false;
            fsr3FrameGen.SelectedIndex = 0;
            size.IsEnabled = true;
        }
        foreach (var option in new[] { handheld, fullscreen, noExclusives, noTradeEvo, safeSubmit, keepHotMemory, staticColor,
                     intelNoHiz, fsr2, fsr2Window, fsr3, fsr3Window })
            StyleOption(option);
        fsr2.IsCheckedChanged += (_, _) => fsr2Window.IsEnabled = fsr2.IsChecked == true;
        fsr2.IsCheckedChanged += (_, _) =>
        {
            if (fsr2.IsChecked == true) fsr3.IsChecked = false;
        };
        fsr3.IsCheckedChanged += (_, _) =>
        {
            fsr3Window.IsEnabled = fsr3.IsChecked == true;
            if (fsr3.IsChecked == true) fsr2.IsChecked = false;
        };
        Task SaveSettings()
        {
            string? warning = null;
            if (File.Exists(Install.Game(state.Target)))
                warning = Install.SaveSettings(state.Target, (string)fps.SelectedItem!, (string)size.SelectedItem!, handheld.IsChecked == true,
                    (string)scale.SelectedItem!, (string)present.SelectedItem!, (string)overlay.SelectedItem!, fullscreen.IsChecked == true,
                    (string)shadow.SelectedItem!, (string)population.SelectedItem!, noExclusives.IsChecked == true,
                    noTradeEvo.IsChecked == true, (string)stutter.SelectedItem!, (int)sharpness.Value,
                    (string)gpu.SelectedItem!, safeSubmit.IsChecked == true,
                    fsr2.IsChecked == true, fsr2Window.IsChecked == true,
                    peopleLevels[peopleDetail.SelectedIndex], pokemonLevels[pokemonDetail.SelectedIndex],
                    (string)peopleShown.SelectedItem!, (string)ao.SelectedItem!, (string)indirectLight.SelectedItem!,
                    keepHotMemory.IsChecked == true, (string)renderScale.SelectedItem!,
                    (string)runAhead.SelectedItem!, replayAsync.IsChecked == true,
                    fsr3.IsChecked == true, fsr3Window.IsChecked == true,
                    fsr3FrameGen: fsr3FrameGen.SelectedIndex == 1, staticColor: staticColor.IsChecked == true,
                    intelNoHiz: intelNoHiz.IsChecked == true,
                    terrainDetail: detailLevels[terrainDetail.SelectedIndex], cliffDetail: detailLevels[cliffDetail.SelectedIndex],
                    clodDetail: clodLevels[clodDetail.SelectedIndex],
                    treeDetail: detailLevels[treeDetail.SelectedIndex], treeView: detailLevels[treeView.SelectedIndex],
                    itemView: detailLevels[itemView.SelectedIndex],
                    objectDetail: detailLevels[objectDetail.SelectedIndex], objectView: objectViewLevels[objectView.SelectedIndex],
                    peopleView: peopleViewLevels[peopleView.SelectedIndex], pokemonView: pokemonViewLevels[pokemonView.SelectedIndex]);
            state.Colour = (string)colour.SelectedItem!;
            state.Save();
            ApplyEdition();
            Report(warning ?? (File.Exists(Install.Game(state.Target)) ? "Settings saved. They apply the next time the game starts." :
                "Launcher settings saved. Game settings can be saved after installation.")); return Task.CompletedTask;
        }
        var settingsActions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        settingsActions.Children.Add(Action("Default settings", () =>
        {
            RestoreDefaultSettings();
            return SaveSettings();
        }));
        settingsActions.Children.Add(Action("Save settings", SaveSettings, true));
        Page("Settings", "Display and performance", Card(Stack(
            Text("Performance preset", 14), performancePreset,
            applyPresetButton,
            Text("Presets adjust shadows, lighting, stutter reduction and run-ahead. " +
                "Resolution, upscaling, FPS and frame generation stay unchanged; click Save settings to apply. " +
                "Quality may reduce performance or increase memory use.", 13, "#B9AECF"),
            Text("FPS limit", 14), fps, Text("Window size (windowed mode)", 14), size,
            Text("Fullscreen uses the monitor size; Render scale remains independent.", 13, "#B9AECF"),
            Text("Render scale", 14), renderScale,
            Text(renderScaleAvailable
                ? "The game renders at this size and fits it to the window. Other aspect ratios are experimental."
                : "Render scale needs a Violet 4.0.0 build with the resolution patch.", 13, "#B9AECF"),
            Text("New game: use 1920 x 1080 through character creation, then change Render scale and restart. Other sizes can misplace the preview and ID photo.", 13, "#B9AECF"),
            Text("Frame sync", 14), present, Text("Graphics card (blank = automatic)", 14), gpu,
            Text("Upscaling", 14), scale, Text("FSR sharpness", 14), sharpness, fsr2, fsr2Window, fsr3, fsr3Window,
            Text("FSR 2 may leave trails on moving objects. It does not change the game's GPU pool or shadows.", 13, "#B9AECF"),
            Text("AMD FSR 3 frame generation", 14), fsr3FrameGen,
            Text("Experimental 2x output (one interpolated frame per game-rendered frame); gameplay still needs Linux testing. FSR 3.1.4 is built in. Window output needs a render scale below the window size.", 13, "#B9AECF"),
            fullscreen, handheld,
            Text("Performance overlay", 14), overlay, Text("Shadow quality (0 = original)", 14), shadow,
            Text("Ambient occlusion (0 = off; 1-3 quality)", 14), ao,
            Text("Indirect light (0 = off; 1-3 quality)", 14), indirectLight,
            Text("Screen-space GPU effects; the game's memory pools stay unchanged.", 13, "#B9AECF"),
            Text("Terrain detail distance", 14), terrainDetail, Text("Cliff and mountain detail distance", 14), cliffDetail,
            Text("Combined model distance (CLOD)", 14), clodDetail,
            Text("Tree detail distance", 14), treeDetail, Text("Tree view distance", 14), treeView,
            Text("Ground item view distance", 14), itemView,
            Text("Object detail distance", 14), objectDetail, Text("Object view distance", 14), objectView,
            Text("Wild Pokémon", 14), population,
            Text("Town people shown", 14), peopleShown,
            Text("How many static town people can have models at once. Higher counts may need more memory.", 13, "#B9AECF"),
            Text("People detail", 14), peopleDetail, Text("Pokémon detail", 14), pokemonDetail,
            Text("People view distance", 14), peopleView, Text("Wild Pokémon view distance", 14), pokemonView,
            Text("Minimum full-detail distance; an LOD mod may already use more. Spawning is separate.", 13, "#B9AECF"),
            Text("Stutter reduction", 14), stutter,
            Text("Run-ahead", 14), runAhead,
            Text("Holds up to N GPU submissions in flight where the game waits for the display each frame; the game's Advanced tab changes it too.", 13, "#B9AECF"),
            replayAsync,
            Text("Compatibility", 14), safeSubmit, keepHotMemory,
            Text("Keep hot memory active sets hot_cool = 0; turning it off restores 300. It may reduce performance over longer play.", 13, "#B9AECF"),
            staticColor,
            Text("Fixes the all black gemotery pass, where the player and terrain is all black for AMD GPU users. Experimental; may not work on every GPU.", 13, "#B9AECF"),
            intelNoHiz,
            Text("For a translucent blue layer over terrain and characters on Intel graphics. Turns off HiZ, which may lower FPS.", 13, "#B9AECF"),
            noExclusives, noTradeEvo,
            Text("Items are held while leveling up by day. Politoed and Slowking need Leader's Crest instead of King's Rock, Huntail Prism Scale, Gorebyss Splash Plate. Onix, Scyther, Spritzee and Swirlix need no item.", 13, "#B9AECF"),
            Text("Launcher colour", 14), colour,
            settingsActions)));
        _ = DetectGpus(gpu, ini.Get("gpu_name") ?? "");
        string gameExe = Install.Game(state.Target);
        if (File.Exists(gameExe)) _ = ApplyProbe(gameExe);

        // Rows whose value the game takes from the device profile or its own table are re-selected to the resolved
        // value: the fallbacks above cannot know a Deck profile. Player-set ini values and environment overrides stay.
        async Task ApplyProbe(string exe)
        {
            var map = await ProbeSettings(exe);
            if (map == null || defaultSettingsSelected) return;
            void SelectProbe(ComboBox c, string key, string[] choices)
            {
                if (!c.IsEnabled || !map.TryGetValue(key, out var f) || f.Value == "" || f.Source is not ("profile" or "default")) return;
                string selected = MatchChoice(choices, f.Value) ?? f.Value;
                c.ItemsSource = choices.Any(choice => NormalizeOptionValue(choice) == NormalizeOptionValue(f.Value))
                    ? choices : choices.Append(f.Value).ToArray();
                c.SelectedItem = selected;
            }
            SelectProbe(fps, "FPS_LIMIT", ["30", "40", "45", "60", "90", "120", "144", "display"]);
            SelectProbe(size, "WINDOW_SIZE", ["800x450", "854x480", "960x720", "1080x1920", "1200x800", "1280x720", "1280x800",
                "1440x1080", "1600x900", "1620x1080", "1920x1080", "1920x1200", "2560x1080", "2560x1440",
                "3440x1440", "3840x2160", "5120x1440"]);
            // The render scale is deliberately not re-selected: a device profile may ship a size this build cannot
            // render.
            SelectProbe(scale, "UPSCALER", ["fsr", "bilinear"]);
            SelectProbe(present, "VK_PRESENT", ["mailbox", "fifo", "immediate"]);
            SelectProbe(overlay, "PERF_OVERLAY", ["off", "fps", "full"]);
            SelectProbe(shadow, "SHADOW_RES", ["0", "2048", "3072", "4096", "off"]);
            SelectProbe(ao, "AO", ["0", "1", "2", "3"]);
            SelectProbe(indirectLight, "INDIRECT_LIGHT", ["0", "1", "2", "3"]);
            SelectProbe(population, "POPULATION", ["0", "switch", "switch2", "enhanced", "extreme"]);
            SelectProbe(peopleShown, "PEOPLE_SHOWN", ["12", "24", "36", "48"]);
            SelectProbe(runAhead, "RUN_AHEAD", ["0", "1", "2", "3"]);
            if (map.TryGetValue("FULLSCREEN", out var fs) && fs.Source is "profile" or "default" && fs.Value != "")
            {
                fullscreen.IsChecked = fs.Value == "1";
                size.IsEnabled = fs.Value != "1";
            }
            if (map.TryGetValue("OPERATION_MODE", out var om) && om.Source is "profile" or "default" && om.Value != "")
                handheld.IsChecked = om.Value == "handheld";
            if (map.TryGetValue("REPLAY_ASYNC", out var ra) && ra.Source is "profile" or "default" && ra.Value != "")
                replayAsync.IsChecked = ra.Value == "1";
        }
    }

    void Controls()
    {
        var ini = new Ini(Path.Combine(state.Target, "build", "game", "pokinative.ini"));
        var deck = new CheckBox { Content = "Steam Deck controls", IsChecked = state.DeckControls };
        var layout = ChoiceBox(["auto", "nintendo", "xbox"],
            ini.Get("pad_layout") is "nintendo" or "xbox" ? ini.Get("pad_layout") : "auto");
        // pad_prompts (runtime/data_patch.c): the letters the game's A/B/X/Y prompts show
        var prompts = ChoiceBox(["nintendo", "auto", "xbox"],
            ini.Get("pad_prompts") is "auto" or "xbox" ? ini.Get("pad_prompts") : "nintendo");
        var swap = new CheckBox { Content = "Swap movement and camera sticks", IsChecked = ini.Get("stick_swap") == "1" };
        var invertX = new CheckBox { Content = "Invert camera horizontally", IsChecked = ini.Get("camera_invert_x") == "1" };
        var invertY = new CheckBox { Content = "Invert camera vertically", IsChecked = ini.Get("camera_invert_y") == "1" };
        var mouseCapture = new CheckBox { Content = "Capture mouse for the camera", IsChecked = ini.Get("mouse_capture") != "0" };
        var dead = new Slider { Minimum = 0, Maximum = 50,
            Value = int.TryParse(ini.Get("stick_deadzone"), out int value) ? Math.Clamp(value, 0, 50) : 8,
            Foreground = Brush.Parse(Accent) };
        foreach (var option in new[] { deck, swap, invertX, invertY, mouseCapture }) StyleOption(option);
        Page("Controls", "Controller setup",
            Card(Stack(Text("Steam Deck preset", 20), deck,
                Text("Nintendo positions: Deck B → Switch A, A → B, Y → X, X → Y. Left stick moves; right stick controls the camera. L4 opens the PC menu; R4 is + and R5 is − when Steam exposes the rear buttons to the game.", 14, "#C1B7D1"),
                Text("Steam Deck mode ignores Steam's duplicate keyboard and mouse gameplay input while a gamepad is connected.", 13, "#B9AECF"))),
            Card(Stack(Text("Button layout", 14), layout,
                Text("Button prompts", 14), prompts,
                Text("nintendo keeps the game's letters; auto shows the letters printed on the controller connected when the game starts (turn it on for a Deck or Steam controller with the Nintendo layout); xbox shows an Xbox controller's.", 13, "#B9AECF"),
                Text("Stick dead zone (%)", 14), dead,
                swap, invertX, invertY, mouseCapture,
                Text("When enabled, the pointer is captured while the game window is active. Press Esc to release it; click the game window to capture it again.", 13, "#B9AECF"),
                Action("Save controls", () =>
                {
                    string? warning = null;
                    state.DeckControls = deck.IsChecked == true;
                    state.Save();
                    if (File.Exists(Install.Game(state.Target)))
                    {
                        if (Install.GameRunning) throw new IOException("Close the game before saving controls.");
                        var settings = new Ini(Path.Combine(state.Target, "build", "game", "pokinative.ini"));
                        settings.Set("input", "pad_layout", (string)layout.SelectedItem!);
                        settings.Set("input", "pad_prompts", (string)prompts.SelectedItem!);
                        settings.Set("input", "stick_swap", swap.IsChecked == true ? "1" : "0");
                        settings.Set("input", "camera_invert_x", invertX.IsChecked == true ? "1" : "0");
                        settings.Set("input", "camera_invert_y", invertY.IsChecked == true ? "1" : "0");
                        settings.Set("input", "mouse_capture", mouseCapture.IsChecked == true ? "1" : "0");
                        settings.Set("input", "stick_deadzone", ((int)dead.Value).ToString());
                        warning = settings.SaveWithSettingsLog(Path.Combine(state.Target, "launcher-linux.log"));
                    }
                    Report(warning ?? "Controls saved. Restart the game to apply these settings.");
                    return Task.CompletedTask;
                }, true))));
    }
    // The settings the game will really use, from --probe-settings (runtime/cfg_probe.c, no game files needed):
    // TOTK_<KEY> <source> <values> <live|restart> <value> per line, source env|ini|profile|default.
    async Task<Dictionary<string, (string Source, string Value)>?> ProbeSettings(string exe)
    {
        try
        {
            var start = new System.Diagnostics.ProcessStartInfo(exe, "--probe-settings")
            {
                WorkingDirectory = state.Target, RedirectStandardError = true,
                RedirectStandardOutput = true, UseShellExecute = false,
            };
            using var process = System.Diagnostics.Process.Start(start);
            if (process == null) return null;
            var output = process.StandardOutput.ReadToEndAsync();
            var error = process.StandardError.ReadToEndAsync();
            await Task.WhenAll(output, error, process.WaitForExitAsync());
            if (process.ExitCode != 0 || !output.Result.Contains("settings: ok")) return null;
            var map = new Dictionary<string, (string Source, string Value)>();
            foreach (var line in output.Result.Split('\n'))
            {
                var parts = line.TrimEnd('\r').Split(' ', 5);
                if (parts.Length == 5 && parts[0].StartsWith("TOTK_"))
                    map[parts[0]["TOTK_".Length..]] = (parts[1], parts[4]);
            }
            return map.Count > 0 ? map : null;
        }
        catch { return null; }
    }

    async Task DetectGpus(ComboBox combo, string selected)
    {
        string exe = Install.Game(state.Target);
        if (!File.Exists(exe)) { combo.IsEnabled = false; return; }
        combo.IsEnabled = false;
        try
        {
            var start = new System.Diagnostics.ProcessStartInfo(exe, "--probe-vkdevice")
            {
                WorkingDirectory = state.Target, RedirectStandardError = true,
                RedirectStandardOutput = true, UseShellExecute = false,
            };
            using var process = System.Diagnostics.Process.Start(start);
            if (process == null) return;
            var error = process.StandardError.ReadToEndAsync();
            var output = process.StandardOutput.ReadToEndAsync();
            await Task.WhenAll(error, output, process.WaitForExitAsync());
            var names = new List<string> { "" };
            foreach (Match match in Regex.Matches(error.Result, @"vk: gpu \d+: (.+?) \(type \d+"))
            {
                string name = match.Groups[1].Value.Trim();
                if (!names.Contains(name)) names.Add(name);
            }
            if (selected.Length > 0 && !names.Contains(selected)) names.Add(selected);
            combo.ItemsSource = names;
            combo.SelectedItem = defaultSettingsSelected ? "" : names.Contains(selected) ? selected : "";
        }
        catch
        {
            if (defaultSettingsSelected) combo.SelectedItem = "";
            else if (selected.Length > 0) { combo.ItemsSource = new[] { "", selected }; combo.SelectedItem = selected; }
        }
        finally { combo.IsEnabled = true; }
    }
    void Saves()
    {
        Page("Saves", "Take your progress with you", Card(Stack(
            Text("Import and export", 20), Text("Close the game before transferring saves. Import backs up the current save to save-backup.", 14, "#C1B7D1"),
            Action("Export save as ZIP", async () =>
            {
                var file = await StorageProvider.SaveFilePickerAsync(new() { Title = "Export save", SuggestedFileName = $"PokiNative-save-{DateTime.Now:yyyyMMdd-HHmmss}.zip", DefaultExtension = "zip" });
                if (file != null) { await Task.Run(() => Install.ExportSave(state.Target, file.Path.LocalPath)); Report("Save exported."); }
            }),
            Action("Import save from ZIP", async () =>
            {
                var files = await StorageProvider.OpenFilePickerAsync(new() { Title = "Import save", AllowMultiple = false,
                    FileTypeFilter = [new("ZIP save") { Patterns = ["*.zip"] }] });
                if (files.Count == 0) return;
                var yes = new Button { Content = "Import and back up current save" };
                var no = new Button { Content = "Cancel" };
                var dialog = new Window { Title = "Replace save?", Width = 480, Height = 210,
                    WindowStartupLocation = WindowStartupLocation.CenterOwner,
                    Content = Card(Stack(Text("The selected save will load next time. Your current save is backed up first."), yes, no)) };
                yes.Click += (_, _) => dialog.Close(true); no.Click += (_, _) => dialog.Close(false);
                if (await dialog.ShowDialog<bool>(this)) { await Task.Run(() => Install.ImportSave(state.Target, files[0].Path.LocalPath)); Report("Save imported and previous save backed up."); }
            }),
            Action("Open save folder", () => { Install.Open(Install.Profile(state.Target)); return Task.CompletedTask; }))));
    }
    void UpdatePage()
    {
        if (Program.FromRecompLauncher)
        {
            Page("Update", "Launcher updates", Card(Stack(Text("Installed launcher: " + Program.DisplayVersion, 20),
                Text("RecompLauncher keeps PokiNative up to date.", 16, "#C1B7D1"))));
            return;
        }
        var result = Text("Checking GitHub for a Linux release …", 16, "#C1B7D1");
        var actions = new StackPanel { Spacing = 12 };
        Page("Update", "Launcher updates",
            Card(Stack(Text("Installed launcher: " + Program.DisplayVersion, 20), result, actions)));
        async Task Check()
        {
            result.Text = "Checking GitHub for a Linux release …";
            actions.Children.Clear();
            try
            {
                LinuxRelease? release = await Updates.Latest();
                if (release == null)
                {
                    result.Text = "No Linux AppImage has been published on GitHub yet. This launcher can check and install future Linux releases here.";
                    return;
                }
                if (release.Version <= Version.Parse(Program.Version))
                {
                    result.Text = "You have the latest Linux launcher (" + Program.DisplayVersion + ").";
                    return;
                }
                result.Text = "Linux launcher " + release.Version + " is available.";
                actions.Children.Add(Action("Download and install update", async () =>
                {
                    if (!File.Exists(Install.Game(state.Target)))
                        throw new IOException("Set up the game or select its installation folder first.");
                    byte[] icon = EditionIcon();
                    progress.IsVisible = true;
                    progress.IsIndeterminate = false;
                    progress.Value = 0;
                    try
                    {
                        string target = await Updates.Download(release, state.Target, icon,
                            percent => Dispatcher.UIThread.Post(() => progress.Value = percent));
                        result.Text = "Update installed. Close this launcher and open PokiNative Launcher again.";
                        actions.Children.Clear();
                        Report("Updated launcher: " + target);
                    }
                    finally { progress.IsVisible = false; }
                }, true));
                actions.Children.Add(Action("View release on GitHub", () =>
                { Install.Open(release.PageUrl); return Task.CompletedTask; }));
            }
            catch (Exception e) { result.Text = "Could not check for updates: " + e.Message; }
            finally { actions.Children.Add(Action("Check again", Check)); }
        }
        _ = Check();
    }
    void Logs()
    {
        SelectNavigation(7);
        if (details.Parent is Border old) old.Child = null;
        if (buildComplete)
            Page("Logs", "Installation complete",
                Card(Stack(Text("✓  Ready to play", 24, "#8CE3B5"),
                    Text("The game and launcher are installed. Use Play in Home or the PokiNative (Direct) shortcut to start the game without opening the launcher.", 14, "#C1B7D1"),
                    Action("Play now", () => { ProcessGame(); return Task.CompletedTask; }, true))),
                Card(details));
        else Page("Logs", "Current activity", Card(details));
    }
    void Report(string message)
    {
        if (!message.StartsWith("PERCENT ") && !message.StartsWith("DONE ") && !message.StartsWith("TIMING "))
            status.Text = message.StartsWith("LOG ") ? message[4..] : message;
        AppendLog(message);
        if (message.StartsWith("PERCENT ") && int.TryParse(message[8..], out int pct))
        { progress.IsIndeterminate = false; progress.Value = Math.Clamp(pct, 0, 100); }
        if (message.StartsWith("STEP ")) progress.IsIndeterminate = true;
    }
    void AppendLog(string message)
    {
        log.Add(message);
        if (log.Count > 600) log.RemoveRange(0, log.Count - 600);
        details.Text = string.Join(Environment.NewLine, log);
        details.CaretIndex = details.Text.Length;
    }
}

static class LayoutExtensions
{
    public static StackPanel With(this StackPanel panel, IEnumerable<Control> controls)
    { foreach (Control control in controls) panel.Children.Add(control); return panel; }
}
