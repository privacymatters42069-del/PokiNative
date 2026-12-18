using System.Diagnostics;
using System.Reflection;

namespace PokiNativeLauncher;

static class Program
{
    // The launcher's version (PokiNativeLauncher.csproj <Version>), shown top left and compared with GitHub releases.
    public static readonly Version Current = Assembly.GetExecutingAssembly().GetName().Version ?? new Version(0, 1, 0);
    public static string Version => Current.Revision > 0 ? Current.ToString(4) : Current.ToString(3);
    static readonly Assembly LauncherAssembly = Assembly.GetExecutingAssembly();
    static readonly string? BuildLabel = Metadata("PokiNativeBuildLabel");
    static readonly string? SourceRevision = Metadata("PokiNativeSourceRevision");

    static string? Metadata(string key) => LauncherAssembly.GetCustomAttributes<AssemblyMetadataAttribute>()
        .FirstOrDefault(attribute => attribute.Key == key)?.Value;

    public static string BuildRevision =>
        string.IsNullOrWhiteSpace(SourceRevision) ? Version : $"{Version}+{SourceRevision}";

    public static string DisplayVersion
    {
        get
        {
            return string.IsNullOrWhiteSpace(BuildLabel) ? Version : $"{Version} ({BuildLabel})";
        }
    }
    public static bool IsTestBuild => string.Equals(BuildLabel, "TEST", StringComparison.OrdinalIgnoreCase);

    // RecompLauncher sets RECOMPLAUNCHER=1 for every program it starts. It installs and updates PokiNative itself, so
    // the launcher's own update check and install stay off then: a replaced launcher would break its version tracking.
    public static bool FromRecompLauncher => Environment.GetEnvironmentVariable("RECOMPLAUNCHER") == "1";
    public static string? PreviewColour;
    public static bool DesignCheck;   // --shot: a picture of the window only, nothing else runs
    // A preview built inside the checkout starts its existing local game by default. This only chooses the initial
    // target: every Setup path stays editable and Builder.Root follows the target the user chooses.
    public static string? FindRepository(string directory)
    {
        for (var p = new DirectoryInfo(directory); p != null; p = p.Parent)
            if (Builder.IsSourceRoot(p.FullName)) return p.FullName;
        return null;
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

    // Build from an external launcher using the same installer as the Setup tab.
    // Paths are passed as individual arguments and may contain spaces.
    static int Prepare(string[] args)
    {
        Console.SetOut(new StreamWriter(Console.OpenStandardOutput()) { AutoFlush = true });
        Console.SetError(new StreamWriter(Console.OpenStandardError()) { AutoFlush = true });
        string target = Option(args, "--target") ?? Path.GetDirectoryName(Environment.ProcessPath) ?? "";
        if (target != "") target = Path.TrimEndingDirectorySeparator(target);
        var inp = new Inputs(Option(args, "--game") ?? "", Option(args, "--update") ?? "",
                             Option(args, "--dlc") ?? "", Option(args, "--keys") ?? "", target,
                             Option(args, "--firmware") ?? "");
        if (!File.Exists(inp.Base)) return Fail("The base game (.xci, .nsp, or .nup) given with --game was not found.");
        bool nup = inp.Base.EndsWith(".nup", StringComparison.OrdinalIgnoreCase);
        bool nsp = inp.Base.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase);
        bool xci = inp.Base.EndsWith(".xci", StringComparison.OrdinalIgnoreCase);
        if (!nup && !nsp && !xci) return Fail("The base game must be an .xci, .nsp, or .nup file.");
        // The update is optional in recomplauncher.json, since a NUP brings its own: these name it as the wrong input.
        if (nup && inp.Update != "") return WrongInput("update", "The NUP package already supplies the game update; do not select a separate update.");
        if (!nup && !File.Exists(inp.Update))
            return WrongInput("update", inp.Update == "" ? "An .xci or .nsp base game needs its 4.0.0 update (.nsp)."
                                                         : "The update (.nsp) given with --update was not found.");
        // A NUP is unencrypted: a NUP alone needs no prod.keys (recomplauncher.json asks for them only for an .xci, an
        // .nsp or a DLC). A firmware with a NUP does need them; that names the firmware, the input the player can change.
        if (inp.Keys == "" && nup && inp.Dlc == "" && inp.Firmware != "") return WrongInput("firmware", Builder.FirmwareNeedsKeys);
        if ((inp.Keys != "" || Builder.KeysNeeded(inp.Base, inp.Dlc, inp.Firmware)) && !File.Exists(inp.Keys))
            return Fail(inp.Keys == "" ? "prod.keys (--keys) are needed for an .xci or .nsp base game and for a DLC."
                                       : "The prod.keys given with --keys was not found.");
        if (inp.Dlc != "" && !File.Exists(inp.Dlc)) return Fail("The DLC file given with --dlc was not found.");
        // --firmware is optional: without it an NSP or NUP base game uses the free fallback fonts.
        if (inp.Firmware != "" && !Builder.FirmwareFound(inp.Firmware))
            return WrongInput("firmware", File.Exists(inp.Firmware)
                ? "That file is not a .zip: choose a folder of your console's system NCA files or a .zip of one."
                : "The firmware given with --firmware was not found: choose a folder of your console's system NCA files or a .zip of one.");
        if (inp.Target == "") return Fail("No target folder.");

        string status = "Starting";
        int percent = 0;
        void Report() => Console.WriteLine($"progress {(percent / 100.0).ToString("0.00", System.Globalization.CultureInfo.InvariantCulture)} {status}");
        var builder = new Builder
        {
            Status = s => { status = s; Report(); },
            Percent = p => { p = Math.Clamp(p, 0, 100); if (p == percent) return; percent = p; Report(); },
        };
        string? error;
        try { error = builder.Run(inp, false, CancellationToken.None).GetAwaiter().GetResult(); }
        catch (Exception e) { error = e.Message; }
        if (error != null)
            return builder.InputName != null && builder.InputProblem != null
                ? WrongInput(builder.InputName, builder.InputProblem) : Fail(error);
        Builder.NoteBuilt(inp.Target);
        percent = 100;
        status = "Ready";
        Report();
        return 0;
    }

    static int Play(string[] args)
    {
        Console.SetOut(new StreamWriter(Console.OpenStandardOutput()) { AutoFlush = true });
        Console.SetError(new StreamWriter(Console.OpenStandardError()) { AutoFlush = true });
        string? target = Option(args, "--target");
        if (string.IsNullOrWhiteSpace(target)) return Fail("The --target installation folder is required.");
        string exe = Builder.Exe(target);
        if (!File.Exists(exe)) return Fail("The PokiNative game executable was not found. Run setup first.");
        try
        {
            using var game = Process.Start(Builder.GameStartInfo(target))
                ?? throw new InvalidOperationException("Windows could not start the PokiNative game executable.");
            game.WaitForExit();
            return game.ExitCode;
        }
        catch (Exception e) { return Fail("Could not start PokiNative: " + e.Message); }
    }

    [STAThread]
    static int Main(string[] args)
    {
        if (args.Contains("--prepare")) return Prepare(args);
        if (args.Contains("--play")) return Play(args);
        Updater.CleanUpOld();
        ApplicationConfiguration.Initialize();
        PreviewColour = args.FirstOrDefault(a => a.StartsWith("--colour="))?[9..];
        string tab = args.FirstOrDefault(a => a.StartsWith("--tab="))?[6..] ?? "Setup";   // --tab=Settings: open on that page
        var form = new MainForm(updated: args.Contains("--updated"), tab);
        // --shot=<png>: a picture of the window a moment after it opened, then exit (a check of the design)
        string? shot = args.FirstOrDefault(a => a.StartsWith("--shot="))?[7..];
        DesignCheck = shot != null;
        if (shot != null)
            form.Shown += async (_, _) =>
            {
                await Task.Delay(1500);
                // the window's own painting (not the screen: another window may lie on top)
                using var bmp = new Bitmap(form.Width, form.Height);
                form.DrawToBitmap(bmp, new Rectangle(0, 0, form.Width, form.Height));
                bmp.Save(shot);
                form.Close();
            };
        Application.Run(form);
        return 0;
    }
}
