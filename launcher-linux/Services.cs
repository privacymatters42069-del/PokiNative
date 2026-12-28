using System.Diagnostics;
using System.IO.Compression;
using System.Text.Json;
using PokiNativeLauncher;

namespace PokiNativeLinux;

sealed class UserState
{
    public static bool IsSteamDeck
    {
        get
        {
            if (Environment.GetEnvironmentVariable("SteamDeck") == "1") return true;
            try
            {
                if (File.ReadAllLines("/etc/os-release").Any(line =>
                    line.Trim().Equals("ID=steamos", StringComparison.OrdinalIgnoreCase) ||
                    line.Trim().Equals("ID=\"steamos\"", StringComparison.OrdinalIgnoreCase))) return true;
                return File.ReadAllText("/sys/class/dmi/id/board_vendor").Trim() == "Valve" &&
                    (File.ReadAllText("/sys/class/dmi/id/product_name").Trim() is "Jupiter" or "Galileo");
            }
            catch { return false; }
        }
    }
    public static string DirectoryPath => Path.Combine(
        Environment.GetEnvironmentVariable("XDG_CONFIG_HOME") ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".config"), "pokinative-linux");
    // Where the launcher itself runs from: the AppImage's path, or the process path of a folder build. Steam
    // starts this, so a shortcut created for the player points here.
    internal static string LauncherPath
    {
        get
        {
            string? appImage = Environment.GetEnvironmentVariable("APPIMAGE");
            return string.IsNullOrWhiteSpace(appImage)
                ? Environment.ProcessPath ?? Path.Combine(AppContext.BaseDirectory, "PokiNative-Linux-Launcher.AppImage")
                : appImage;
        }
    }
    public static LauncherSettingsProfile SettingsProfile =>
        LauncherSettingsProfile.Create(LauncherPath, DirectoryPath);
    public static bool NeedsSettingsChoice => SettingsProfile.NeedsChoice;
    public static string LegacySettingsFile => SettingsProfile.LegacyFile;
    public static string LocalSettingsFile => SettingsProfile.LocalSettingsFile;
    public static string SelectSettings(bool useLegacy) => SettingsProfile.Select(useLegacy);
    static string FilePath => SettingsProfile.Resolve();
    static string DefaultTarget
    {
        get
        {
            string dataHome = Environment.GetEnvironmentVariable("XDG_DATA_HOME") ??
                Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".local", "share");
            return Path.Combine(dataHome, "pokinative-linux", "instances", LauncherSettingsProfile.InstanceId(LauncherPath));
        }
    }
    public string Target { get; set; } = DefaultTarget;
    public string Base { get; set; } = "";
    public string Update { get; set; } = "";
    public string Keys { get; set; } = "";
    public string Firmware { get; set; } = "";
    public string Dlc { get; set; } = "";
    public string Colour { get; set; } = "auto";
    public bool DeckControls { get; set; } = IsSteamDeck;
    public static UserState Load()
    {
        var profile = SettingsProfile;
        var state = File.Exists(FilePath) ? JsonSerializer.Deserialize<UserState>(File.ReadAllText(FilePath)) ?? new() : new();
        string? appImage = Environment.GetEnvironmentVariable("APPIMAGE");
        string? adjacent = string.IsNullOrWhiteSpace(appImage) ? null : Path.GetDirectoryName(appImage);
        if (!profile.IsFreshSelected && adjacent != null && File.Exists(Path.Combine(adjacent, "build", "game", "pokinative")) &&
            !File.Exists(Path.Combine(state.Target, "build", "game", "pokinative")))
            state.Target = adjacent;
        return state;
    }
    public void Save()
    {
        string filePath = FilePath;
        Directory.CreateDirectory(Path.GetDirectoryName(filePath)!);
        string temporary = filePath + ".tmp";
        File.WriteAllText(temporary, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }));
        File.Move(temporary, filePath, true);
    }
}

static class BundledFiles
{
    public static string Payload()
    {
        var roots = new[]
        {
            AppContext.BaseDirectory,
            Path.GetDirectoryName(Environment.ProcessPath),
            Environment.GetEnvironmentVariable("APPDIR") is { Length: > 0 } appDir ? Path.Combine(appDir, "usr", "lib", "pokinative") : null,
        };
        foreach (string? root in roots.Distinct())
        {
            if (string.IsNullOrWhiteSpace(root)) continue;
            string path = Path.Combine(root, "payload.zip");
            if (File.Exists(path)) return path;
        }
        string location = Environment.GetEnvironmentVariable("APPDIR") is { Length: > 0 }
            ? "The source package is missing from this AppImage."
            : "The Linux executable has no source package beside it. Run the .AppImage file or extract the complete Linux folder package.";
        throw new FileNotFoundException(location + " Checked: " +
            string.Join(", ", roots.Where(r => !string.IsNullOrWhiteSpace(r)).Distinct().Select(r => Path.Combine(r!, "payload.zip"))));
    }
}

// An input the player chose is wrong (setup_build.py "INPUT <input> <reason>", such as a firmware without system font
// files): Input names it, the message is the reason for the player.
sealed class InputProblemException(string input, string reason) : IOException(reason)
{
    public string Input { get; } = input;
}

static class NupPacking
{
    public static string? Validate(string root, string basePath, string update, string dlc, string keys, string output)
    {
        if (string.IsNullOrWhiteSpace(root)) return "Choose an installation folder in Setup first.";
        if (!File.Exists(basePath)) return "Choose a valid base game file.";
        if (!File.Exists(update)) return "Choose a valid update file.";
        if (dlc.Length > 0 && !File.Exists(dlc)) return "The DLC file was not found.";
        if (!File.Exists(keys)) return "Choose your prod.keys on the Setup page.";
        if (string.IsNullOrWhiteSpace(output)) return "Choose an output NUP file.";
        if (!File.Exists(Install.Python(root)) || !File.Exists(Path.Combine(root, "tools", "pack_nup.py")) ||
            !File.Exists(Path.Combine(root, "toolchain", "hactool", "hactool")))
            return "The packing tools are missing from the installation. Run Install / update / repair in Setup first.";
        return null;
    }

    public static List<string> Arguments(string output, string basePath, string update, string dlc, string keys, bool compress)
    {
        var args = new List<string> { Path.Combine("tools", "pack_nup.py"), output, "--base", basePath, "--update", update, "--keys", keys };
        if (dlc.Length > 0) args.AddRange(["--dlc", dlc]);
        if (compress) args.Add("--compress");
        return args;
    }

    public static string? Stage(string line)
    {
        string message = line.Length > 11 && line[0] == '[' && line[9] == ']' && line[10] == ' '
            ? line[11..] : line;
        if (message is "Reading base game and update..." or "Extracting the base RomFS..." or
            "Merging the update RomFS..." or "Extracting the merged update RomFS..." or "Cleaning up temporary files..." ||
            (message.StartsWith("Reading DLC ", StringComparison.Ordinal) && message.EndsWith("...", StringComparison.Ordinal)) ||
            (message.StartsWith("Writing ", StringComparison.Ordinal) && message.EndsWith(" NUP titles...", StringComparison.Ordinal)))
            return message;
        return null;
    }
}

static class Install
{
    // The firmware for the shared fonts: a folder of the console's system NCAs, or a .zip of one.
    public static bool FirmwareFound(string path) =>
        Directory.Exists(path) || (File.Exists(path) && path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase));

    // prod.keys decrypt an XCI or NSP, a DLC (.nsp) and the firmware; a NUP is unencrypted, so a NUP alone needs none.
    public static bool KeysNeeded(string game, string dlc, string firmware) =>
        !game.EndsWith(".nup", StringComparison.OrdinalIgnoreCase) || dlc.Length > 0 || firmware.Length > 0;
    // The reason for a firmware given with a NUP and no prod.keys (the same text as tools/setup_build.py).
    public const string FirmwareNeedsKeys = "Reading the firmware needs prod.keys, which a .nup alone does not: leave the "
                                          + "firmware out to play with the free fonts, or give your prod.keys too.";

    static readonly Dictionary<string, (string Text, int Weight)> Steps = new()
    {
        ["check"] = ("Checking the game files", 1),
        ["toolchain"] = ("Preparing the compiler", 4),
        ["extract"] = ("Unpacking the game code", 2),
        ["fonts"] = ("Unpacking the system fonts", 1),
        ["romfs"] = ("Merging the game data", 18),
        ["dlc"] = ("Unpacking the DLC", 1),
        ["menu"] = ("Setting up the PC settings menu", 1),
        ["fps"] = ("Preparing the 60 FPS patches", 1),
        ["icon"] = ("Taking the game icon", 1),
        ["lift"] = ("Translating the game code", 55),
        ["build"] = ("Building pokinative (up to 10 minutes)", 14),
        ["selftest"] = ("Running the game self-test", 1),
        ["shaders"] = ("Preparing shaders", 6),
        ["cleanup"] = ("Cleaning up", 1),
    };

    public static string Game(string root) => Path.Combine(root, "build", "game", "pokinative");
    public static string BuildRevisionFile(string root) => Path.Combine(root, "build", "launcher_version.txt");
    public static string BuiltWith(string root)
    {
        string marker = BuildRevisionFile(root);
        return File.Exists(marker) ? File.ReadAllText(marker).Trim() : "";
    }

    public static string Profile(string root) => Path.Combine(root, "build", "profile");
    public static string Python(string root) => Path.Combine(root, "toolchain", "python", "bin", "python3");
    public static bool GameRunning => Process.GetProcessesByName("pokinative").Any();
    public static string? PinLauncher(string root, byte[] icon)
    {
        string? source = Environment.GetEnvironmentVariable("APPIMAGE");
        if (string.IsNullOrWhiteSpace(source) || !File.Exists(source)) return null;
        if (root.Contains('\n') || root.Contains('\r')) throw new InvalidDataException("Invalid installation folder name.");
        string target = Path.Combine(root, "PokiNative-Linux-Launcher.AppImage");
        Directory.CreateDirectory(root);
        string marker = Path.Combine(root, ".pokinative-linux-launcher-version");
        bool current = File.Exists(target) && File.Exists(marker) &&
            Version.TryParse(File.ReadAllText(marker), out Version? installed) &&
            installed >= Version.Parse(Program.BuildRevision);
        if (!Path.GetFullPath(source).Equals(Path.GetFullPath(target), StringComparison.Ordinal) && !current)
        {
            string temporary = target + ".new";
            try
            {
                File.Copy(source, temporary, true);
                if (OperatingSystem.IsLinux())
                    File.SetUnixFileMode(temporary, File.GetUnixFileMode(source) | UnixFileMode.UserExecute);
                File.Move(temporary, target, true);
                File.WriteAllText(marker, Program.BuildRevision);
            }
            finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
        else if (!File.Exists(marker)) File.WriteAllText(marker, Program.BuildRevision);
        RegisterLauncher(root, icon);
        return target;
    }

    internal static void RegisterLauncher(string root, byte[] icon)
    {
        string target = Path.Combine(root, "PokiNative-Linux-Launcher.AppImage");
        string image = Path.Combine(root, "pokinative-launcher-icon.png");
        File.WriteAllBytes(image, icon);
        RegisterDesktopShortcut("PokiNative-Linux-Launcher", "PokiNative Linux Launcher", "PokiNative Launcher",
            "Play PokiNative on Linux", DesktopExecArgument(target), image);
        if (File.Exists(Game(root)))
            RegisterDesktopShortcut("PokiNative", "PokiNative", "PokiNative (Direct)",
                "Start PokiNative without opening the launcher window",
                DesktopExecArgument(target) + " --play --target " + DesktopExecArgument(root), image);
    }

    internal static string DesktopExecArgument(string path) =>
        "\"" + path.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("$", "\\$")
            .Replace("`", "\\`").Replace("%", "%%") + "\"";

    static void RegisterDesktopShortcut(string appId, string desktopName, string name, string comment, string exec, string icon)
    {
        string dataHome = Environment.GetEnvironmentVariable("XDG_DATA_HOME") ??
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".local", "share");
        string application = Path.Combine(dataHome, "applications", appId + ".desktop");
        Directory.CreateDirectory(Path.GetDirectoryName(application)!);
        string entry = "[Desktop Entry]\nType=Application\nName=" + name + "\nComment=" + comment + "\n" +
            "Exec=" + exec + "\nIcon=" + icon + "\nTerminal=false\nCategories=Game;\n";
        File.WriteAllText(application, entry);
        string desktop = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Desktop");
        if (Directory.Exists(desktop))
        {
            string shortcut = Path.Combine(desktop, desktopName + ".desktop");
            File.WriteAllText(shortcut, entry);
            if (OperatingSystem.IsLinux())
                File.SetUnixFileMode(shortcut, UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute);
        }
    }
    public static ProcessStartInfo StartInfo(string root, bool deckControls = false)
    {
        var start = new ProcessStartInfo(Game(root)) { WorkingDirectory = root, UseShellExecute = false };
        start.ArgumentList.Add("--exefs");
        start.ArgumentList.Add(Path.Combine(root, "game", "extracted", "update", "exefs"));
        start.ArgumentList.Add("--romfs");
        start.ArgumentList.Add(Path.Combine(root, "game", "romfs"));
        start.ArgumentList.Add("--profile");
        start.ArgumentList.Add(Profile(root));
        start.Environment.Remove("APPIMAGE");
        start.Environment.Remove("APPDIR");
        if (deckControls) start.Environment["POKINATIVE_DECK_CONTROLS"] = "1";
        return start;
    }

    public static string SafePath(string root, string relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || relative.Contains('\\') || relative.Contains('\0') || Path.IsPathRooted(relative))
            throw new InvalidDataException("Invalid path in archive.");
        string fullRoot = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        string full = Path.GetFullPath(Path.Combine(fullRoot, relative));
        if (!full.StartsWith(fullRoot, StringComparison.Ordinal)) throw new InvalidDataException("Archive path escapes the installation folder.");
        string? parent = Path.GetDirectoryName(full);
        while (parent != null && parent.Length >= fullRoot.Length - 1)
        {
            if (new DirectoryInfo(parent).LinkTarget != null) throw new InvalidDataException("An installation folder is a symbolic link.");
            parent = Path.GetDirectoryName(parent);
        }
        if (new FileInfo(full).LinkTarget != null) throw new InvalidDataException("An installation file is a symbolic link.");
        return full;
    }

    public static void Unpack(string archive, string root, CancellationToken cancel, Action<int, int>? report = null)
    {
        using var zip = ZipFile.OpenRead(archive);
        var packagedFiles = zip.Entries
            .Where(entry => !entry.FullName.EndsWith('/'))
            .Select(entry => entry.FullName)
            .ToHashSet(StringComparer.Ordinal);
        // Validate every entry before touching the installation.
        foreach (var entry in zip.Entries)
        {
            if ((entry.ExternalAttributes >> 16 & 0xf000) == 0xa000) throw new InvalidDataException("Symbolic link in source package.");
            if (!entry.FullName.EndsWith('/')) SafePath(root, entry.FullName);
        }
        int total = zip.Entries.Count(e => !e.FullName.EndsWith('/'));
        int prepared = 0;
        foreach (var entry in zip.Entries)
        {
            cancel.ThrowIfCancellationRequested();
            if (entry.FullName.EndsWith('/')) continue;
            string dest = SafePath(root, entry.FullName);
            Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
            string tmp = dest + ".linux-update-" + Guid.NewGuid().ToString("N");
            try
            {
                entry.ExtractToFile(tmp);
                if (!OperatingSystem.IsWindows()) File.SetUnixFileMode(tmp, (UnixFileMode)((entry.ExternalAttributes >> 16) & 0x1ff));
                File.SetLastWriteTimeUtc(tmp, DateTime.UtcNow);
                bool unchanged = File.Exists(dest) && new FileInfo(dest).Length == entry.Length &&
                    System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(dest)).AsSpan().SequenceEqual(
                        System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(tmp)));
                if (!unchanged) File.Move(tmp, dest, true);
            }
            finally { if (File.Exists(tmp)) File.Delete(tmp); }
            prepared++;
            if (prepared % 500 == 0 || prepared == total) report?.Invoke(prepared, total);
        }
        cancel.ThrowIfCancellationRequested();
        string runtime = Path.Combine(root, "runtime");
        if (Directory.Exists(runtime))
        {
            string fullRoot = Path.GetFullPath(root);
            foreach (string source in Directory.EnumerateFiles(runtime, "*.c", SearchOption.TopDirectoryOnly))
            {
                string relative = Path.GetRelativePath(fullRoot, source).Replace(Path.DirectorySeparatorChar, '/');
                if (!packagedFiles.Contains(relative)) File.Delete(SafePath(root, relative));
            }
        }
    }

    public static async Task Run(string exe, IEnumerable<string> args, string cwd, Action<string> log, CancellationToken token)
    {
        var start = new ProcessStartInfo(exe)
        {
            WorkingDirectory = cwd, RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false,
        };
        foreach (string arg in args) start.ArgumentList.Add(arg);
        start.Environment["PYTHONUNBUFFERED"] = "1";
        start.Environment["PYTHONIOENCODING"] = "utf-8";
        start.Environment["POKINATIVE_BUILD_LABEL"] = Program.IsTestBuild ? "TEST" : "";
        start.Environment["POKINATIVE_LAUNCHER_VERSION"] = Program.Version;
        using var process = Process.Start(start) ?? throw new IOException("Could not start the build process.");
        using var registration = token.Register(() => { try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { } });
        async Task Read(StreamReader reader)
        {
            while (await reader.ReadLineAsync() is { } line) log(line);
        }
        await Task.WhenAll(Read(process.StandardOutput), Read(process.StandardError));
        await process.WaitForExitAsync(token);
        token.ThrowIfCancellationRequested();
        if (process.ExitCode != 0) throw new IOException($"{Path.GetFileName(exe)} exited with code {process.ExitCode}. See Logs for details.");
    }

    public static async Task Build(UserState input, Action<string> log, CancellationToken cancel,
        Action<double, string>? progress = null)
    {
        if (!OperatingSystem.IsLinux()) throw new PlatformNotSupportedException("The game build requires Linux.");
        string root = Path.GetFullPath(input.Target);
        if (root == "/" || root == Environment.GetFolderPath(Environment.SpecialFolder.UserProfile))
            throw new IOException("Choose a dedicated PokiNative installation folder.");
        if (GameRunning) throw new IOException("Close the running game first.");
        string archive = BundledFiles.Payload();
        Directory.CreateDirectory(root);
        using var buildLock = new FileStream(Path.Combine(root, ".linux-build.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        using var writer = new StreamWriter(Path.Combine(root, "launcher-linux.log"), append: true) { AutoFlush = true };
        var totalWatch = Stopwatch.StartNew();
        var phaseWatch = new Stopwatch();
        string? currentPhase = null;
        string runOutcome = "failed";
        void WriteLog(string line)
        {
            lock (writer) writer.WriteLine(line);
            log(line);
        }
        void FinishPhase(string outcome = "completed")
        {
            if (currentPhase == null) return;
            phaseWatch.Stop();
            WriteLog($"TIMING phase={currentPhase} duration_ms={phaseWatch.ElapsedMilliseconds} outcome={outcome}");
            currentPhase = null;
        }
        void StartPhase(string name)
        {
            FinishPhase();
            currentPhase = name;
            phaseWatch.Restart();
        }
        WriteLog($"=== {DateTime.Now:yyyy-MM-dd HH:mm:ss} Linux launcher build");
        try
        {
            StartPhase("payload_unpack");
            progress?.Invoke(0, "Preparing project files");
            WriteLog("Preparing project files …");
            await Task.Run(() => Unpack(archive, root, cancel, (done, total) =>
                WriteLog($"Project files: {done:N0} of {total:N0} prepared")), cancel);

            StartPhase("python_setup");
            progress?.Invoke(0.05, "Setting up the build");
            string python = Python(root);
            if (!File.Exists(python)) throw new IOException("Bundled Linux Python is missing.");
            var arguments = new List<string> { "tools/setup_build.py", "--base", input.Base };
            if (input.Update.Length > 0) arguments.AddRange(["--update", input.Update]);
            if (input.Keys.Length > 0) arguments.AddRange(["--keys", input.Keys]);   // none for a NUP alone (unencrypted)
            arguments.Add("--keep");
            if (input.Firmware.Length > 0) arguments.AddRange(["--firmware", input.Firmware]);
            if (input.Dlc.Length > 0) arguments.AddRange(["--dlc", input.Dlc]);
            StartPhase("build_planning");
            string[] plan = [];
            int before = 5, weight = 0, totalWeight = 1;
            string status = "Building PokiNative";
            string? inputName = null, inputProblem = null;
            void Report(string line)
            {
                WriteLog(line);
                string[] parts = line.Split(' ', 4);
                if (parts[0] == "INPUT" && line.Split(' ', 3) is { Length: 3 } input)
                    (inputName, inputProblem) = (input[1], input[2]);
                else if (parts[0] == "PLAN" && parts.Length >= 2)
                {
                    plan = parts[1].Split(',');
                    totalWeight = Math.Max(1, plan.Sum(step => Steps.GetValueOrDefault(step).Weight));
                    FinishPhase();
                }
                else if (parts[0] == "STEP" && parts.Length >= 4)
                {
                    StartPhase(parts[3]);
                    int done = plan.TakeWhile(step => step != parts[3]).Sum(step => Steps.GetValueOrDefault(step).Weight);
                    before = 5 + done * 95 / totalWeight;
                    weight = Steps.GetValueOrDefault(parts[3]).Weight * 95 / totalWeight;
                    status = Steps.TryGetValue(parts[3], out var step) ? step.Text : parts[3];
                    progress?.Invoke(before / 100.0, status);
                }
                else if (parts[0] == "DONE")
                    StartPhase("build_finalize");
                else if (parts[0] == "ERROR")
                    FinishPhase("failed");
                else if (parts[0] == "PERCENT" && parts.Length >= 2 &&
                         int.TryParse(parts[^1], System.Globalization.NumberStyles.Integer,
                             System.Globalization.CultureInfo.InvariantCulture, out int percent))
                {
                    progress?.Invoke((before + weight * Math.Clamp(percent, 0, 100) / 100) / 100.0, status);
                }
            }
            try { await Run(python, arguments, root, Report, cancel); }
            catch (IOException) when (inputName != null && inputProblem != null)
            {
                throw new InputProblemException(inputName, inputProblem);
            }
            if (!File.Exists(Game(root))) throw new IOException("The build did not create a game executable.");
            File.WriteAllText(BuildRevisionFile(root), Program.GameBuildRevision);
            File.WriteAllText(Path.Combine(root, ".pokinative-linux-version"), Program.Version);
            MarkPrepared(root);
            progress?.Invoke(1, "PokiNative is ready");
            runOutcome = "completed";
        }
        finally
        {
            FinishPhase(cancel.IsCancellationRequested ? "cancelled" : runOutcome);
            WriteLog($"TIMING phase=build_total duration_ms={totalWatch.ElapsedMilliseconds} outcome={(cancel.IsCancellationRequested ? "cancelled" : runOutcome)}");
        }
    }

    public static void WriteTiming(string root, string phase, long durationMs, string outcome, Action<string> log)
    {
        string line = $"TIMING phase={phase} duration_ms={durationMs} outcome={outcome}";
        File.AppendAllText(Path.Combine(root, "launcher-linux.log"), line + Environment.NewLine);
        log(line);
    }

    public static void CleanupBuildFiles(string root)
    {
        string fullRoot = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar);
        if (fullRoot == "" || fullRoot == "/" ||
            fullRoot.Equals(Path.GetFullPath(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile)).TrimEnd(Path.DirectorySeparatorChar),
                StringComparison.Ordinal))
            throw new IOException("Refusing to clean a filesystem or home directory.");
        if (new DirectoryInfo(fullRoot).LinkTarget != null)
            throw new IOException("Refusing to clean through a symbolic-link installation folder.");
        if (File.Exists(Path.Combine(fullRoot, ".git")) || Directory.Exists(Path.Combine(fullRoot, ".git")))
            throw new IOException("Refusing to clean a Git checkout. Choose a dedicated game installation folder.");
        if (GameRunning) throw new IOException("Close the game before cleaning build files.");
        if (!File.Exists(Game(fullRoot))) throw new IOException("No built game was found in this installation folder.");

        string[] directories =
        [
            "generated", "build/lift", "build/zig-cache", "build/game/obj",
            "game/tmp", "game/tmp-icon", "recomp", "runtime", "tools", "toolchain", "docs",
        ];
        string[] files =
        [
            "build/game/build.ninja", "build/game/pokinative.map", "build/game/romfs_config.h",
        ];
        string[] directoryPaths = directories.Select(relative => SafePath(fullRoot, relative)).ToArray();
        string[] filePaths = files.Select(relative => SafePath(fullRoot, relative)).ToArray();
        foreach (string path in directoryPaths)
        {
            if (Directory.Exists(path) && new DirectoryInfo(path).LinkTarget != null)
                throw new IOException("Refusing to follow a symbolic link while cleaning build files.");
        }
        foreach (string path in filePaths)
        {
            if (File.Exists(path) && new FileInfo(path).LinkTarget != null)
                throw new IOException("Refusing to follow a symbolic link while cleaning build files.");
        }
        foreach (string path in directoryPaths)
        {
            if (!Directory.Exists(path)) continue;
            Directory.Delete(path, recursive: true);
        }
        foreach (string path in filePaths)
        {
            if (!File.Exists(path)) continue;
            File.Delete(path);
        }
    }

    public static string PreparedMarker(string root) => Path.Combine(root, ".pokinative-recomp-ready");

    public static void MarkPrepared(string root) => File.WriteAllText(PreparedMarker(root), Program.Version);

    public static string? SaveSettings(string root, string fps, string window, bool handheld, string upscaler, string present, string overlay,
        bool fullscreen = false, string shadow = "0", string population = "switch", bool noExclusives = false,
        bool noTradeEvo = false, string stutter = "aggressive", int sharpness = 80, string gpu = "", bool safeSubmit = false,
        bool fsr2 = false, bool fsr2Window = false, string peopleDetail = "1", string pokemonDetail = "1",
        string peopleShown = "12", string ao = "0", string indirectLight = "0", bool keepHotMemory = false,
        string outputRes = "1920x1080", string runAhead = "1", bool replayAsync = false,
        bool fsr3 = false, bool fsr3Window = false, bool fsr3FrameGen = false, bool staticColor = false, bool intelNoHiz = false,
        string terrainDetail = "2", string cliffDetail = "2", string objectDetail = "2", string objectView = "1",
        string peopleView = "48", string pokemonView = "auto", string clodDetail = "1.5",
        string treeDetail = "3", string treeView = "1", string itemView = "2")
    {
        if (!File.Exists(Game(root))) throw new IOException("Select or create a Linux game installation first.");
        if (GameRunning) throw new IOException("Close the game before saving settings.");
        var ini = new Ini(Path.Combine(root, "build", "game", "pokinative.ini"));
        // A key the ini never had is only written when its value leaves the game's default (Ini.SetDefault): the
        // launcher's fallbacks are the game's own defaults, and a written default would outrank what a newer build
        // or the device profile ships (the Deck's fps_limit=40 lost to a launcher-written 60).
        ini.SetDefault("frame rate", "fps_limit", fps, fps != "60");
        ini.SetDefault("display", "window_size", window, window != "1920x1080");
        if (File.Exists(Path.Combine(root, "build", "svhost_supported.txt")) &&
            File.ReadAllText(Path.Combine(root, "build", "svhost_supported.txt")).Trim() == "1")
        {
            // svhost renders only the sizes the launcher lists (runtime/resolution.c sv_host_decide): with
            // svhost_test = 1 an unpinned output_res lets a device profile's unsupported size black-screen the game.
            ini.Set("display", "output_res", outputRes);
            ini.Set("display", "svhost_test", "1");
        }
        ini.SetDefault("display", "fullscreen", fullscreen ? "1" : "0", fullscreen);
        ini.SetDefault("display", "operation_mode", handheld ? "handheld" : "docked", handheld);
        ini.SetDefault("display", "upscaler", upscaler, upscaler != "fsr");
        bool useFsr2 = fsr2 && !fsr3;
        ini.SetDefault("display", "fsr2", useFsr2 ? "1" : "0", useFsr2);
        string fsr2Out = useFsr2 && fsr2Window ? "window" : "game";
        ini.SetDefault("display", "fsr2_out", fsr2Out, fsr2Out != "game");
        ini.SetDefault("display", "fsr3", fsr3 ? "1" : "0", fsr3);
        string fsr3Out = fsr3 && fsr3Window ? "window" : "game";
        ini.SetDefault("display", "fsr3_out", fsr3Out, fsr3Out != "game");
        ini.SetDefault("display", "fsr3_fg", fsr3FrameGen ? "1" : "0", fsr3FrameGen);
        if (fsr3)
        {
            ini.SetDefault("display", "dlaa", "0", true);
            ini.SetDefault("display", "framegen", "0", true);
        }
        else if (fsr3FrameGen)
        {
            ini.SetDefault("display", "framegen", "0", true);
        }
        ini.SetDefault("display", "vk_present", present, present != "mailbox");
        ini.SetDefault("display", "gpu_name", gpu, gpu != "");
        ini.Set("display", "gpu_index", "");
        ini.SetDefault("display", "perf_overlay", overlay, overlay != "off");
        ini.SetDefault("display", "shadow_res", shadow, shadow != "0");
        ini.SetDefault("display", "terrain_detail", terrainDetail, terrainDetail != "2");
        ini.SetDefault("display", "clod_detail", clodDetail, clodDetail != "1.5");
        ini.SetDefault("display", "tree_detail", treeDetail, treeDetail != "3");
        ini.SetDefault("display", "tree_view", treeView, treeView != "1");
        ini.SetDefault("display", "item_view", itemView, itemView != "2");
        ini.SetDefault("display", "cliff_detail", cliffDetail, cliffDetail != "2");
        ini.SetDefault("display", "object_detail", objectDetail, objectDetail != "2");
        ini.SetDefault("display", "field_promotion", objectView, objectView != "1");
        ini.SetDefault("display", "people_view", peopleView, peopleView != "48");
        ini.SetDefault("display", "pokemon_view", pokemonView, pokemonView != "auto");
        ini.SetDefault("display", "population", population, population != "switch");
        ini.SetDefault("display", "people_detail", peopleDetail, peopleDetail != "1");
        ini.SetDefault("display", "pokemon_detail", pokemonDetail, pokemonDetail != "1");
        ini.SetDefault("display", "people_shown", peopleShown, peopleShown != "12");
        ini.SetDefault("display", "ao", ao, ao != "0");
        ini.SetDefault("display", "indirect_light", indirectLight, indirectLight != "0");
        ini.SetDefault("display", "no_exclusives", noExclusives ? "1" : "0", noExclusives);
        ini.SetDefault("display", "no_trade_evo", noTradeEvo ? "1" : "0", noTradeEvo);
        ini.SetDefault("display", "sharpness", sharpness.ToString(), sharpness != 80);
        ini.SetDefault("performance", "acquire_ahead", stutter == "off" ? "0" : "1", stutter != "aggressive");
        ini.SetDefault("performance", "core_lazy", stutter == "aggressive" ? "1" : "0", stutter != "aggressive");
        string guard = ini.Get("readback_guard") == "0" ? "0" : "1";   // 1 is the runtime default: keep an opt-out line, write nothing fresh
        ini.SetDefault("performance", "readback_guard", guard, guard == "0");
        ini.SetDefault("compatibility", "submit_defer", safeSubmit ? "0" : "1", safeSubmit);
        ini.SetDefault("compatibility", "hot_cool", keepHotMemory ? "0" : "300", keepHotMemory);
        ini.SetDefault("compatibility", "vk_static_color", staticColor ? "1" : "0", staticColor);
        ini.SetDefault("compatibility", "intel_no_hiz", intelNoHiz ? "1" : "0", intelNoHiz);
        ini.SetDefault("performance", "run_ahead", runAhead, runAhead != "1");
        ini.SetDefault("performance", "replay_async", replayAsync ? "1" : "0", replayAsync);
        return ini.SaveWithSettingsLog(Path.Combine(root, "launcher-linux.log"));
    }

    public static string SaveDirectory(string root)
    {
        string profile = Profile(root);
        string saves = Path.Combine(profile, "save");
        if (Directory.Exists(saves))
        {
            var existing = Directory.GetDirectories(saves).Where(d => Path.GetFileName(d).Length == 32 &&
                Path.GetFileName(d).All(Uri.IsHexDigit) && File.Exists(Path.Combine(d, "main"))).ToArray();
            if (existing.Length == 1) return existing[0];
        }
        string uidPath = AccountUid(profile);
        if (!File.Exists(uidPath))
            throw new InvalidDataException("No account folder yet. Start the game once (quitting right away is enough) so it creates its account folder, then import the save.");
        byte[] uid = File.ReadAllBytes(uidPath);
        if (uid.Length != 16) throw new InvalidDataException("No valid user ID yet. Start the game once.");
        return Path.Combine(saves, Convert.ToHexString(uid.Reverse().ToArray()).ToLowerInvariant());
    }

    // The game writes its 16-byte account id on first start; the save folder name comes from it, so a save
    // cannot be imported before the game has run once.
    static string AccountUid(string profile) => Path.Combine(profile, "account.uid");

    public static void ExportSave(string root, string destination)
    {
        if (GameRunning) throw new IOException("Close the game first.");
        string profile = Profile(root);
        if (Directory.Exists(Path.Combine(profile, "save-tx")) && Directory.EnumerateDirectories(Path.Combine(profile, "save-tx"), "ready-*").Any())
            throw new IOException("A pending save needs to be applied. Start and close the game once.");
        string save = SaveDirectory(root);
        if (!File.Exists(Path.Combine(save, "main"))) throw new IOException("No completed save found.");
        ZipFile.CreateFromDirectory(save, destination);
    }

    public static void ImportSave(string root, string archive)
    {
        if (GameRunning) throw new IOException("Close the game first.");
        string dest = SaveDirectory(root);
        string stage = Path.Combine(Profile(root), "import-" + Guid.NewGuid().ToString("N"));
        try
        {
            using (var zip = ZipFile.OpenRead(archive))
            {
                if (!zip.Entries.Any(e => e.FullName == "main")) throw new InvalidDataException("The ZIP must contain main at the top level.");
                if (zip.Entries.Sum(e => e.Length) > 128 * 1024 * 1024) throw new InvalidDataException("Save archive is too large.");
            }
            Unpack(archive, stage, CancellationToken.None);
            string backup = Path.Combine(Profile(root), "save-backup", DateTime.UtcNow.ToString("yyyyMMdd-HHmmss") + "-linux-" + Guid.NewGuid().ToString("N")[..8]);
            Directory.CreateDirectory(backup);
            bool moved = false;
            try
            {
                if (Directory.Exists(dest)) { Directory.Move(dest, Path.Combine(backup, "current")); moved = true; }
                string tx = Path.Combine(Profile(root), "save-tx");
                if (Directory.Exists(tx)) foreach (string pending in Directory.GetDirectories(tx, "ready-*"))
                    Directory.Move(pending, Path.Combine(backup, Path.GetFileName(pending)));
                Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
                Directory.Move(stage, dest);
            }
            catch
            {
                if (moved && !Directory.Exists(dest)) Directory.Move(Path.Combine(backup, "current"), dest);
                foreach (string pending in Directory.GetDirectories(backup, "ready-*"))
                    Directory.Move(pending, Path.Combine(Profile(root), "save-tx", Path.GetFileName(pending)));
                throw;
            }
        }
        finally { if (Directory.Exists(stage)) Directory.Delete(stage, true); }
    }

    public static void Open(string path) => Process.Start(new ProcessStartInfo("xdg-open") { ArgumentList = { path }, UseShellExecute = false });

}
