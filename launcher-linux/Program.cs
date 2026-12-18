using Avalonia;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Themes.Fluent;
using System.Diagnostics;
using System.Globalization;
using System.Reflection;

namespace PokiNativeLinux;

static class Program
{
    static readonly Assembly LauncherAssembly = typeof(Program).Assembly;
    static readonly System.Version AssemblyVersion =
        LauncherAssembly.GetName().Version ?? new System.Version(0, 1, 0, 0);
    static string? Metadata(string key) => LauncherAssembly.GetCustomAttributes<AssemblyMetadataAttribute>()
        .FirstOrDefault(attribute => attribute.Key == key)?.Value;
    static readonly string? BuildLabel = Metadata("PokiNativeBuildLabel");
    static readonly string? SourceRevision = Metadata("PokiNativeSourceRevision");
    public static string Version => AssemblyVersion.ToString();
    public static string DisplayVersion => string.IsNullOrWhiteSpace(BuildLabel) ? Version : $"{Version} ({BuildLabel})";
    public static bool IsTestBuild => string.Equals(BuildLabel, "TEST", StringComparison.OrdinalIgnoreCase);
    public static string GameBuildRevision =>
        string.IsNullOrWhiteSpace(SourceRevision) ? Version : $"{Version}+{SourceRevision}";
    public static string BuildRevision => Version;
    // RecompLauncher sets RECOMPLAUNCHER=1 for every program it starts. It installs and updates PokiNative itself, so
    // the launcher's own update check and download stay off then: a downloaded AppImage would break its version tracking.
    public static bool FromRecompLauncher => Environment.GetEnvironmentVariable("RECOMPLAUNCHER") == "1";
    [STAThread]
    public static int Main(string[] args)
    {
        if (args.Contains("--self-check")) return SelfCheck.Run(args.Contains("--require-payload"));
        if (args.Contains("--prepare")) return Prepare(args);
        if (args.Contains("--play")) return Play(args);
        try { return AppBuilder.Configure<App>().UsePlatformDetect().LogToTrace().StartWithClassicDesktopLifetime(args); }
        catch (Exception e)
        {
            string path = Path.Combine(UserState.DirectoryPath, "launcher-start.log");
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            File.WriteAllText(path, e.ToString());
            Console.Error.WriteLine($"PokiNative could not start. Details in {path}\n{e.Message}");
            return 1;
        }
    }

    static string? Option(string[] args, string name)
    {
        int i = Array.IndexOf(args, name);
        if (i >= 0 && i + 1 < args.Length) return args[i + 1];
        string prefix = name + "=";
        return args.FirstOrDefault(a => a.StartsWith(prefix, StringComparison.Ordinal)) is { } value
            ? value[prefix.Length..] : null;
    }

    static int Fail(string message)
    {
        Console.Error.WriteLine(message.Replace("\r", " ").Replace("\n", " "));
        return 1;
    }

    // An input the player chose is wrong: RecompLauncher's "wrong-input <id> <reason>" line, with the id of the input in
    // recomplauncher.json (update, firmware), as the last line before the exit code 1. Easy Setup then marks that input
    // wrong with the reason and asks for it again; run by hand, the line still says what to fix.
    static int WrongInput(string input, string reason) => Fail($"wrong-input {input} {reason}");

    static int Prepare(string[] args)
    {
        var state = new UserState
        {
            Target = Option(args, "--target") ?? "",
            Base = Option(args, "--game") ?? "",
            Update = Option(args, "--update") ?? "",
            Keys = Option(args, "--keys") ?? "",
            Dlc = Option(args, "--dlc") ?? "",
            Firmware = Option(args, "--firmware") ?? "",
        };
        if (string.IsNullOrWhiteSpace(state.Target)) return Fail("The --target installation folder is required.");
        if (!File.Exists(state.Base)) return Fail("The base game (.xci, .nsp, or .nup) given with --game was not found.");
        string extension = Path.GetExtension(state.Base);
        bool nup = extension.Equals(".nup", StringComparison.OrdinalIgnoreCase);
        bool nsp = extension.Equals(".nsp", StringComparison.OrdinalIgnoreCase);
        bool xci = extension.Equals(".xci", StringComparison.OrdinalIgnoreCase);
        if (!nup && !nsp && !xci) return Fail("The base game must be an .xci, .nsp, or .nup file.");
        // The update is optional in recomplauncher.json, since a NUP brings its own: these name it as the wrong input.
        if (nup && state.Update != "") return WrongInput("update", "The NUP package already supplies the game update; do not select a separate update.");
        if (!nup && !File.Exists(state.Update))
            return WrongInput("update", state.Update == "" ? "An .xci or .nsp base game needs its 4.0.0 update (.nsp)."
                                                           : "The update given with --update was not found.");
        // A NUP is unencrypted: a NUP alone needs no prod.keys (recomplauncher.json asks for them only for an .xci, an
        // .nsp or a DLC). A firmware with a NUP does need them; that names the firmware, the input the player can change.
        if (state.Keys.Length == 0 && nup && state.Dlc.Length == 0 && state.Firmware.Length > 0)
            return WrongInput("firmware", Install.FirmwareNeedsKeys);
        if ((state.Keys.Length > 0 || Install.KeysNeeded(state.Base, state.Dlc, state.Firmware)) && !File.Exists(state.Keys))
            return Fail(state.Keys.Length == 0 ? "prod.keys (--keys) are needed for an .xci or .nsp base game and for a DLC."
                                               : "The prod.keys file given with --keys was not found.");
        if (state.Dlc.Length > 0 && !File.Exists(state.Dlc)) return Fail("The DLC file was not found.");
        // --firmware is optional: without it an NSP or NUP base game uses the free fallback fonts.
        if (state.Firmware.Length > 0 && !Install.FirmwareFound(state.Firmware))
            return WrongInput("firmware", File.Exists(state.Firmware)
                ? "That file is not a .zip: choose a folder of your console's system NCA files or a .zip of one."
                : "The firmware given with --firmware was not found: choose a folder of your console's system NCA files or a .zip of one.");

        void Report(double fraction, string text) =>
            Console.WriteLine($"progress {Math.Clamp(fraction, 0, 1).ToString("0.00", CultureInfo.InvariantCulture)} {text}");
        try
        {
            Install.Build(state, _ => { }, CancellationToken.None, Report).GetAwaiter().GetResult();
            return 0;
        }
        catch (InputProblemException e) { return WrongInput(e.Input, e.Message); }
        catch (Exception e) { return Fail(e.Message); }
    }

    static int Play(string[] args)
    {
        string? target = Option(args, "--target");
        if (string.IsNullOrWhiteSpace(target)) return Fail("The --target installation folder is required.");
        target = Path.GetFullPath(target);
        string exe = Install.Game(target);
        if (!File.Exists(exe)) return Fail("The PokiNative game executable was not found. Run setup first.");
        try
        {
            using var game = Process.Start(Install.StartInfo(target, UserState.Load().DeckControls))
                ?? throw new InvalidOperationException("Linux could not start the PokiNative game executable.");
            game.WaitForExit();
            return game.ExitCode;
        }
        catch (Exception e) { return Fail("Could not start PokiNative: " + e.Message); }
    }
}

sealed class App : Application
{
    public override void Initialize()
    {
        RequestedThemeVariant = Avalonia.Styling.ThemeVariant.Dark;
        Styles.Add(new FluentTheme());
    }

    public override void OnFrameworkInitializationCompleted()
    {
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            bool smoke = desktop.Args?.Contains("--smoke-test") == true;
            if (!smoke && UserState.NeedsSettingsChoice)
            {
                var choice = new SettingsChoiceWindow(UserState.LegacySettingsFile, UserState.LocalSettingsFile);
                choice.ChoiceMade += useLegacy =>
                {
                    try
                    {
                        UserState.SelectSettings(useLegacy);
                        var main = new MainWindow(false);
                        desktop.MainWindow = main;
                        main.Show();
                        choice.Close();
                    }
                    catch (Exception e) { choice.ShowError(e.Message); }
                };
                desktop.MainWindow = choice;
            }
            else
            {
                desktop.MainWindow = new MainWindow(smoke);
            }
        }
        base.OnFrameworkInitializationCompleted();
    }
}
