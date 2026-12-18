using System.Buffers.Binary;
using System.Diagnostics;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace PokiNativeLauncher;

// The inputs the player chose. Dlc is empty when they have none.
record Inputs(string Base, string Update, string Dlc, string Keys, string Target, string Firmware = "");

// Everything a build does outside the window: unpack the repository files, set up Python, run tools/setup_build.py,
// then put the launcher and a shortcut into the target folder. Progress comes back through the callbacks on a worker
// thread; the window marshals them.
class Builder
{
    public Action<string>? Status;       // a line for the status label
    public Action<int>? Percent;         // overall progress, 0-100
    public Action<string>? Log;          // raw lines for the details box and launcher.log
    // setup_build.py "INPUT <input> <reason>": an input the player chose is wrong (such as a firmware without fonts)
    public string? InputName, InputProblem;

    // The firmware for the shared fonts: a folder of the console's system NCAs, or a .zip of one.
    public static bool FirmwareFound(string path) =>
        Directory.Exists(path) || (File.Exists(path) && path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase));

    // prod.keys decrypt an XCI or NSP, a DLC (.nsp) and the firmware; a NUP is unencrypted, so a NUP alone needs none.
    public static bool KeysNeeded(string game, string dlc, string firmware) =>
        !game.EndsWith(".nup", StringComparison.OrdinalIgnoreCase) || dlc != "" || firmware != "";
    // The reason for a firmware given with a NUP and no prod.keys (the same text as tools/setup_build.py).
    public const string FirmwareNeedsKeys = "Reading the firmware needs prod.keys, which a .nup alone does not: leave the "
                                          + "firmware out to play with the free fonts, or give your prod.keys too.";

    public static bool IsSourceRoot(string target) =>
        !string.IsNullOrWhiteSpace(target) &&
        File.Exists(Path.Combine(target, "launcher", "PokiNativeLauncher.csproj")) &&
        File.Exists(Path.Combine(target, "tools", "setup_build.py"));
    public static string Root(string target) => IsSourceRoot(target) ? Path.GetFullPath(target) : Path.Combine(target, "PokiNative");
    public static string Exe(string target) => Path.Combine(Root(target), "build", "game", "pokinative.exe");
    public static string Ini(string target) => Path.Combine(Root(target), "build", "game", "pokinative.ini");
    public static bool HasRenderScale(string target)
    {
        try { return File.ReadAllText(Path.Combine(Root(target), "build", "svhost_supported.txt")).Trim() == "1"; }
        catch { return false; }
    }
    public static bool HasDlc(string target)
    {
        string dir = Path.Combine(Root(target), "game", "dlc");
        try { return Directory.Exists(dir) && Directory.EnumerateDirectories(dir).Any(d =>
            int.TryParse(Path.GetFileName(d), out int index) && index > 0 && index < 0x1000); }
        catch { return false; }
    }

    public static ProcessStartInfo GameStartInfo(string target)
    {
        string root = Root(target).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        var start = new ProcessStartInfo(Exe(target)) { WorkingDirectory = root, UseShellExecute = false };
        // The build bakes its data paths in at build time (runtime/main.c): after moving the folder the game found
        // nothing and exited at once, which read as "Play does nothing". Pass the current paths the way
        // launcher-linux/Services.cs does.
        start.ArgumentList.Add("--exefs");
        start.ArgumentList.Add(Path.Combine(root, "game", "extracted", "update", "exefs"));
        start.ArgumentList.Add("--romfs");
        start.ArgumentList.Add(Path.Combine(root, "game", "romfs"));
        start.ArgumentList.Add("--profile");
        start.ArgumentList.Add(Path.Combine(root, "build", "profile"));
        return start;
    }

    // The steps of tools/setup_build.py: their names here and their weight (rough share of a first build's time).
    static readonly Dictionary<string, (string Text, int Weight)> Steps = new()
    {
        ["check"] = ("Checking the game files", 1),
        ["toolchain"] = ("Downloading the compiler (about 160 MB)", 4),
        ["extract"] = ("Unpacking the game code", 2),
        ["fonts"] = ("Unpacking the system fonts", 1),
        ["romfs"] = ("Merging the game data (5-20 minutes)", 18),
        ["dlc"] = ("Unpacking the DLC", 1),
        ["menu"] = ("Setting up the PC settings menu", 1),
        ["fps"] = ("Preparing the 60 FPS patches", 1),
        ["icon"] = ("Taking the game icon", 1),
        ["lift"] = ("Translating the game code (10-40 minutes)", 55),
        ["build"] = ("Building pokinative.exe (up to 10 minutes)", 14),
        ["selftest"] = ("Self-test", 1),
        ["shaders"] = ("Preparing all shaders (about 5 minutes)", 6),
        ["cleanup"] = ("Cleaning up", 1),
    };
    const int SetupShare = 5;   // unpacking the files and setting up Python, before setup_build.py starts

    sealed class PhaseTiming : IDisposable
    {
        readonly Action<string> log;
        readonly Func<string> outcome;
        readonly Stopwatch totalWatch = Stopwatch.StartNew();
        readonly Stopwatch phaseWatch = new();
        string? currentPhase;

        public PhaseTiming(Action<string> log, Func<string> outcome)
        {
            this.log = log;
            this.outcome = outcome;
        }

        public void Start(string name)
        {
            Finish();
            currentPhase = name;
            phaseWatch.Restart();
        }

        public void Finish(string phaseOutcome = "completed")
        {
            if (currentPhase == null) return;
            phaseWatch.Stop();
            log($"TIMING phase={currentPhase} duration_ms={phaseWatch.ElapsedMilliseconds} outcome={phaseOutcome}");
            currentPhase = null;
        }

        public void Dispose()
        {
            string finalOutcome = outcome();
            Finish(finalOutcome);
            log($"TIMING phase=launcher_total duration_ms={totalWatch.ElapsedMilliseconds} outcome={finalOutcome}");
        }
    }

    // Builds (or repairs: Python set up again from scratch) and returns null, or the reason it failed.
    public async Task<string?> Run(Inputs inp, bool repair, CancellationToken cancel)
    {
        string root = Root(inp.Target);
        Directory.CreateDirectory(root);
        using var logFile = new StreamWriter(Path.Combine(root, "launcher.log"), append: true, Encoding.UTF8);
        void L(string s) { lock (logFile) { logFile.WriteLine(s); logFile.Flush(); } Log?.Invoke(s); }
        string runOutcome = "failed";
        using var timing = new PhaseTiming(L, () => cancel.IsCancellationRequested ? "cancelled" : runOutcome);
        L($"=== {DateTime.Now:yyyy-MM-dd HH:mm:ss} launcher {Program.DisplayVersion}{(repair ? " (repair)" : "")}");

        timing.Start("payload_unpack");
        Status?.Invoke(repair ? "Restoring the project files" : "Unpacking the project files");
        // After an update everything we unpack is dated now, even where the bytes are unchanged: the objects of the
        // earlier build are newer than the files a release carries, and Ninja decides by date alone.
        bool updated = BuiltWith(inp.Target) != Program.BuildRevision;
        await Task.Run(() => UnpackPayload(root, updated), cancel);
        if (updated) L("project files unpacked and dated now: this folder was last built by another launcher revision");
        Percent?.Invoke(2);

        timing.Start("python_setup");
        string python = await SetupPython(root, repair, L, cancel);
        Percent?.Invoke(SetupShare);

        timing.Start("build_planning");
        var psi = new ProcessStartInfo(python)
        {
            WorkingDirectory = root, RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false,
            CreateNoWindow = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
        };
        var arguments = new List<string> { Path.Combine(root, "tools", "setup_build.py"), "--base", inp.Base };
        if (inp.Update != "") arguments.AddRange(["--update", inp.Update]);
        if (inp.Keys != "") arguments.AddRange(["--keys", inp.Keys]);   // none for a NUP alone (unencrypted)
        foreach (var a in arguments)
            psi.ArgumentList.Add(a);
        if (inp.Dlc != "") { psi.ArgumentList.Add("--dlc"); psi.ArgumentList.Add(inp.Dlc); }
        // the shared fonts from the console's system files (a folder or a .zip): optional for a base game as NSP or NUP,
        // which then uses the free fallback fonts, and for an XCI converted from an NSP (issue #18)
        if (inp.Firmware != "") { psi.ArgumentList.Add("--firmware"); psi.ArgumentList.Add(inp.Firmware); }
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        psi.Environment["PYTHONUNBUFFERED"] = "1";
        psi.Environment["POKINATIVE_BUILD_LABEL"] = Program.IsTestBuild ? "TEST" : "";
        psi.Environment["POKINATIVE_LAUNCHER_VERSION"] = Program.Version;

        using var p = Process.Start(psi) ?? throw new InvalidOperationException("Python could not be started");
        using var reg = cancel.Register(() => { try { p.Kill(entireProcessTree: true); } catch { } });
        var stderr = p.StandardError.ReadToEndAsync();
        string? error = null, exe = null;
        List<string> plan = new();
        int before = SetupShare, weight = 0;
        string? line;
        while ((line = await p.StandardOutput.ReadLineAsync()) != null)
        {
            var parts = line.Split(' ', 4);
            switch (parts[0])
            {
                case "PLAN" when parts.Length >= 2:
                    plan = parts[1].Split(',').ToList();
                    L(line);
                    timing.Finish();
                    break;
                case "STEP" when parts.Length >= 4:
                    timing.Start(parts[3]);
                    int total = Math.Max(1, plan.Sum(s => Steps.GetValueOrDefault(s).Weight));
                    int done = plan.TakeWhile(s => s != parts[3]).Sum(s => Steps.GetValueOrDefault(s).Weight);
                    before = SetupShare + done * (100 - SetupShare) / total;
                    weight = Steps.GetValueOrDefault(parts[3]).Weight * (100 - SetupShare) / total;
                    Status?.Invoke($"Step {parts[1]} of {parts[2]}: " + (Steps.TryGetValue(parts[3], out var st) ? st.Text : parts[3]));
                    Percent?.Invoke(before);
                    L(line);
                    break;
                case "PERCENT" when parts.Length >= 2 && int.TryParse(parts[^1], out int pc):
                    Percent?.Invoke(before + weight * Math.Clamp(pc, 0, 100) / 100);
                    break;
                case "LOG":
                    L(line.Length > 4 ? line[4..] : "");
                    break;
                case "DONE":
                    exe = line[5..];
                    timing.Start("build_finalize");
                    L(line);
                    break;
                case "INPUT" when line.Split(' ', 3) is { Length: 3 } input:
                    InputName = input[1];
                    InputProblem = input[2];
                    L(line);
                    break;
                case "ERROR":
                    error = line[6..];
                    timing.Finish("failed");
                    L(line);
                    break;
                default:
                    L(line);
                    break;
            }
        }
        await p.WaitForExitAsync(cancel);
        string err = await stderr;
        if (err.Trim() != "") L(err);
        if (exe == null || p.ExitCode != 0)
        {
            timing.Finish(cancel.IsCancellationRequested ? "cancelled" : "failed");
            return error ?? (err.Trim() != "" ? err.Trim().Split('\n')[^1] : $"The build ended with code {p.ExitCode}");
        }
        timing.Start("launcher_install");
        try { Install(inp.Target, L); } catch (Exception e) { L("warning: " + e.Message); }
        File.WriteAllText(Path.Combine(inp.Target, ".pokinative-recomp-ready"), Program.Version);
        Percent?.Invoke(100);
        runOutcome = "completed";
        return null;
    }

    // The launcher next to the game (for updates) and an edition-coloured shortcut in the target folder.
    static void Install(string target, Action<string> L)
    {
        string self = Environment.ProcessPath ?? "";
        string copy = Path.Combine(target, "PokiNative-Launcher.exe");
        if (self != "" && !string.Equals(Path.GetFullPath(self), Path.GetFullPath(copy), StringComparison.OrdinalIgnoreCase))
            File.Copy(self, copy, overwrite: true);
        string exe = Exe(target);
        foreach (var old in Directory.GetFiles(target, "* (PokiNative).lnk")) File.Delete(old);
        string edition = Game(target) == "scarlet" ? "scarlet" : "violet";
        string name = edition == "scarlet" ? "Pokémon Scarlet (PokiNative)" : "Pokémon Violet (PokiNative)";
        string iconPath = Path.Combine(Path.GetDirectoryName(exe)!, $"shortcut-{edition}.ico");
        File.WriteAllBytes(iconPath, EditionIcon(edition));
        var shellType = Type.GetTypeFromProgID("WScript.Shell") ?? throw new InvalidOperationException("no WScript.Shell");
        dynamic shell = Activator.CreateInstance(shellType)!;
        dynamic lnk = shell.CreateShortcut(Path.Combine(target, name + ".lnk"));
        lnk.TargetPath = exe;
        lnk.WorkingDirectory = Root(target);
        lnk.IconLocation = Path.GetFullPath(iconPath) + ",0";
        lnk.Description = "Start " + name;
        lnk.Save();
        L($"shortcut {name}.lnk uses the {edition} icon; PokiNative-Launcher.exe in {target}");
    }

    static byte[] EditionIcon(string edition)
    {
        using var resource = typeof(Builder).Assembly.GetManifestResourceStream($"icon-{edition}.png")
            ?? throw new InvalidDataException($"The embedded {edition} shortcut icon is missing.");
        using var pngStream = new MemoryStream();
        resource.CopyTo(pngStream);
        byte[] png = pngStream.ToArray();
        byte[] signature = [137, 80, 78, 71, 13, 10, 26, 10];
        if (png.Length < 24 || !png.AsSpan(0, 8).SequenceEqual(signature) ||
            BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(16, 4)) != 256 ||
            BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(20, 4)) != 256)
            throw new InvalidDataException($"The embedded {edition} shortcut icon must be a 256x256 PNG.");

        // Windows Vista and later accept PNG-backed entries in an .ico file.
        using var ico = new MemoryStream(22 + png.Length);
        using (var writer = new BinaryWriter(ico, Encoding.UTF8, leaveOpen: true))
        {
            writer.Write((ushort)0); writer.Write((ushort)1); writer.Write((ushort)1);
            writer.Write((byte)0); writer.Write((byte)0); writer.Write((byte)0); writer.Write((byte)0);
            writer.Write((ushort)1); writer.Write((ushort)32); writer.Write((uint)png.Length); writer.Write((uint)22);
            writer.Write(png);
        }
        return ico.ToArray();
    }

    // "violet", "scarlet" or "unknown": the game a build was made from (tools/setup_build.py, build/setup_info.json).
    // The launcher build revision that last finished a build of this target (build\launcher_version.txt): a launcher
    // replaced by hand (downloaded, copied) is not started with --updated, and the game stayed built from older files.
    public static string BuiltWith(string target)
    {
        try { return File.ReadAllText(Path.Combine(Root(target), "build", "launcher_version.txt")).Trim(); }
        catch { return ""; }
    }

    public static void NoteBuilt(string target)
    {
        try { File.WriteAllText(Path.Combine(Root(target), "build", "launcher_version.txt"), Program.BuildRevision); }
        catch { }
    }

    public static void CleanupBuildFiles(string target)
    {
        string root = Root(target);
        string fullRoot = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        string userProfile = Path.GetFullPath(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile))
            .TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        string? driveRoot = Path.GetPathRoot(fullRoot)?.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        if (fullRoot == "" || (driveRoot != null && driveRoot.Equals(fullRoot, StringComparison.OrdinalIgnoreCase)) ||
            fullRoot.Equals(userProfile, StringComparison.OrdinalIgnoreCase))
            throw new IOException("Refusing to clean a filesystem or user-profile directory.");
        if (new DirectoryInfo(fullRoot).LinkTarget != null)
            throw new IOException("Refusing to clean through a symbolic-link installation folder.");
        if (File.Exists(Path.Combine(fullRoot, ".git")) || Directory.Exists(Path.Combine(fullRoot, ".git")))
            throw new IOException("Refusing to clean a Git checkout. Choose a dedicated game installation folder.");
        if (Process.GetProcessesByName("pokinative").Length > 0)
            throw new IOException("Close the game before cleaning build files.");
        if (!File.Exists(Exe(target)))
            throw new IOException("No built game was found in this installation folder.");

        string[] directories =
        [
            "generated", "build/lift", "build/zig-cache", "build/game/obj",
            "game/tmp", "game/tmp-icon", "python", "recomp", "runtime", "tools", "toolchain", "docs",
        ];
        string[] files =
        [
            "build/game/build.ninja", "build/game/pokinative.map", "build/game/romfs_config.h",
        ];

        foreach (string relative in directories)
        {
            string path = SafeCleanupPath(fullRoot, relative);
            if (Directory.Exists(path) && new DirectoryInfo(path).LinkTarget != null)
                throw new IOException("Refusing to follow a symbolic link while cleaning build files.");
        }
        foreach (string relative in files)
        {
            string path = SafeCleanupPath(fullRoot, relative);
            if (File.Exists(path) && new FileInfo(path).LinkTarget != null)
                throw new IOException("Refusing to follow a symbolic link while cleaning build files.");
        }
        foreach (string relative in directories)
        {
            string path = SafeCleanupPath(fullRoot, relative);
            if (Directory.Exists(path)) Directory.Delete(path, recursive: true);
        }
        foreach (string relative in files)
        {
            string path = SafeCleanupPath(fullRoot, relative);
            if (File.Exists(path)) File.Delete(path);
        }
    }

    static string SafeCleanupPath(string root, string relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || relative.Contains('\0') || Path.IsPathRooted(relative))
            throw new InvalidDataException("Invalid build cleanup path.");
        string fullRoot = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        string path = Path.GetFullPath(Path.Combine(fullRoot, relative.Replace('/', Path.DirectorySeparatorChar)));
        if (!path.StartsWith(fullRoot + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Build cleanup path escapes the installation folder.");
        return path;
    }

    public static string Game(string target)
    {
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(Path.Combine(Root(target), "build", "setup_info.json")));
            string? game = doc.RootElement.GetProperty("game").GetString();
            if (game is "violet" or "scarlet") return game;
        }
        catch { }
        // Manual workspace builds predate setup_build.py's launcher metadata. The extraction report contains the
        // application ID (metadata only), so edition colours do not depend on a separate installed build's inputs.
        try
        {
            string report = File.ReadAllText(Path.Combine(Root(target), "game", "report", "m1-report.txt"));
            if (report.Contains("01008F6008C5E000", StringComparison.OrdinalIgnoreCase)) return "violet";
            if (report.Contains("0100A3D008C5C000", StringComparison.OrdinalIgnoreCase)) return "scarlet";
        }
        catch { }
        return "unknown";
    }

    // The repository's files (and the prebuilt translator and hactool) into root; what the build made stays. Files the
    // player changed or deleted come back as they were released: this is also the source half of Repair.
    static void UnpackPayload(string root, bool stampAll)
    {
        using var s = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip")
            ?? throw new InvalidOperationException("This launcher lacks its project files (payload.zip)");
        using var zip = new ZipArchive(s);
        string full = Path.GetFullPath(root) + Path.DirectorySeparatorChar;
        foreach (var e in zip.Entries)
        {
            if (e.FullName.EndsWith('/')) continue;
            string dest = Path.GetFullPath(Path.Combine(root, e.FullName));
            if (!dest.StartsWith(full, StringComparison.OrdinalIgnoreCase)) continue;
            Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
            if (SameContent(dest, e)) { if (stampAll) Touch(dest); continue; }   // unchanged: at most a new date
            e.ExtractToFile(dest, overwrite: true);
            // Stamp it now. ExtractToFile would give it the time the release was packed, which can be older than an
            // object file an earlier build of this folder left behind - Ninja would then keep that object and the link
            // fails on symbols the new source added (undefined res_shadow_* after updating to 0.3.7). What was just
            // written has to look newer than everything built before it.
            Touch(dest);
        }
    }

    // Now, as the file's date. A file a release carries keeps the date it had on the machine that packed it, which can
    // be older than an object an earlier build of this folder left behind; Ninja would then keep that object, and the
    // link fails on whatever the new source added (undefined res_shadow_* after updating to 0.3.7).
    static void Touch(string path)
    {
        // A failure here must stop the build: silently keeping the archive's date can reuse stale objects again.
        File.SetLastWriteTimeUtc(path, DateTime.UtcNow);
    }

    // True when the file already holds exactly these bytes, so unpacking it again would change nothing.
    static bool SameContent(string path, ZipArchiveEntry e)
    {
        var info = new FileInfo(path);
        if (!info.Exists || info.Length != e.Length) return false;
        using var s = e.Open();
        using var m = new MemoryStream((int)e.Length);
        s.CopyTo(m);
        return m.GetBuffer().AsSpan(0, (int)m.Length).SequenceEqual(File.ReadAllBytes(path));
    }

    record Pin(string url, long size, string sha256);
    record WheelPin(string name, string version, string url, long size, string sha256);
    record Pins(Pin python, string python_version, List<WheelPin> wheels);

    static Pins LoadPins()
    {
        using var s = Assembly.GetExecutingAssembly().GetManifestResourceStream("pins.json")!;
        return JsonSerializer.Deserialize<Pins>(s)!;
    }

    // Python's embeddable package and the pinned wheels in root\python; returns python.exe. Repair sets it up again.
    async Task<string> SetupPython(string root, bool repair, Action<string> L, CancellationToken cancel)
    {
        var pins = LoadPins();
        string dir = Path.Combine(root, "python"), exe = Path.Combine(dir, "python.exe");
        string stamp = Path.Combine(dir, "pokinative-pins.txt");
        string want = pins.python.sha256 + string.Concat(pins.wheels.Select(w => w.sha256));
        if (!repair && File.Exists(exe) && File.Exists(stamp) && File.ReadAllText(stamp) == want) return exe;

        if (Directory.Exists(dir)) Directory.Delete(dir, true);
        Directory.CreateDirectory(dir);
        using var http = new HttpClient { Timeout = TimeSpan.FromMinutes(10) };
        Status?.Invoke($"Downloading Python {pins.python_version}");
        ZipFile.ExtractToDirectory(new MemoryStream(await Download(http, pins.python, L, cancel)), dir);
        string site = Path.Combine(dir, "Lib", "site-packages");
        Directory.CreateDirectory(site);
        foreach (var w in pins.wheels)
        {
            Status?.Invoke($"Downloading the Python package {w.name}");
            ZipFile.ExtractToDirectory(new MemoryStream(await Download(http, new Pin(w.url, w.size, w.sha256), L, cancel)),
                                       site, overwriteFiles: true);
        }
        // The ._pth file decides sys.path in an embeddable Python: the standard library, the wheels, the repository root
        // (recomp/) and tools/ (the scripts import each other).
        foreach (var pth in Directory.GetFiles(dir, "python*._pth"))
        {
            string zipName = Path.GetFileNameWithoutExtension(pth) + ".zip";
            File.WriteAllText(pth, string.Join("\r\n", zipName, ".", @"Lib\site-packages", root,
                                               Path.Combine(root, "tools"), "import site") + "\r\n");
        }
        File.WriteAllText(stamp, want);
        return exe;
    }

    static async Task<byte[]> Download(HttpClient http, Pin pin, Action<string> L, CancellationToken cancel)
    {
        L($"download {pin.url}");
        byte[] data = await http.GetByteArrayAsync(pin.url, cancel);
        string got = Convert.ToHexString(SHA256.HashData(data)).ToLowerInvariant();
        if (data.Length != pin.size || got != pin.sha256)
            throw new InvalidOperationException($"{Path.GetFileName(pin.url)} does not match its expected checksum");
        return data;
    }
}
