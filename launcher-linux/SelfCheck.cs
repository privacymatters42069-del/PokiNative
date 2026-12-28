using System.Globalization;
using System.IO.Compression;
using System.Reflection;
using Avalonia;
using Avalonia.Media.Imaging;
using Avalonia.Skia;
using PokiNativeLauncher;

namespace PokiNativeLinux;

static class SelfCheck
{
    public static int Run(bool requirePayload = false)
    {
        string root = Path.Combine(Path.GetTempPath(), "pokinative-linux-check-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        int checks = 0;
        void Check(bool condition, string name)
        {
            if (!condition) throw new InvalidOperationException(name);
            checks++; Console.WriteLine("PASS " + name);
        }
        try
        {
            string versionIniPath = Path.Combine(root, "versioned.ini");
            File.WriteAllText(versionIniPath, "; pokinative_config_version = 0\n[display]\nvolume = 75\n");
            var versionedIni = new Ini(versionIniPath);
            versionedIni.Save();
            versionedIni.Save();
            string[] versionLines = File.ReadAllLines(versionIniPath);
            Check(versionLines.Count(line => line == "; pokinative_config_version = 1") == 1 &&
                !versionLines.Contains("; pokinative_config_version = 0") && versionLines.Contains("volume = 75"),
                "INI saves refresh the schema version without duplicating the marker or changing settings");

            string packGame = Path.Combine(root, "pack-game");
            Check(ModPacks.Choices(packGame, null).Length == 1 && ModPacks.Choices(packGame, "0").Length == 1,
                "no mod pack choice without installed packs");
            Directory.CreateDirectory(Path.Combine(packGame, "mods", "compass"));
            Directory.CreateDirectory(Path.Combine(packGame, "mods", "has space"));
            Check(ModPacks.Choices(packGame, "compass").Select(pack => pack.Value).SequenceEqual(["off", "compass"]),
                "mod pack choices are None and the folders the game accepts");
            Check(ModPacks.Choices(packGame, "gone").Last() == ("gone", "gone (folder missing)"),
                "a mod pack named in pokinative.ini stays visible when its folder is gone");

            PerformancePresetSettings balanced = PerformancePresets.Get("Balanced");
            PerformancePresetSettings performance = PerformancePresets.Get("Performance");
            PerformancePresetSettings quality = PerformancePresets.Get("Quality");
            Check(balanced.ShadowResolution == "0" && balanced.AmbientOcclusion == "1" &&
                balanced.IndirectLight == "1" &&
                balanced.StutterReduction == "aggressive" && balanced.RunAhead == "1" &&
                performance.ShadowResolution == "off" && performance.AmbientOcclusion == "0" &&
                performance.IndirectLight == "0" &&
                performance.RunAhead == "1" &&
                quality.ShadowResolution == "3072" && quality.AmbientOcclusion == "3" &&
                quality.IndirectLight == "3" &&
                quality.RunAhead == "1",
                "Balanced, Performance and Quality preset values");

            string? payload = null;
            try { payload = BundledFiles.Payload(); }
            catch (FileNotFoundException) { if (requirePayload) throw; }
            if (payload != null)
            {
                using var archive = ZipFile.OpenRead(payload);
                Check(archive.GetEntry("tools/setup_build.py") != null && archive.GetEntry("tools/mod_files.py") != null &&
                    archive.GetEntry("runtime/platform/linux.c") != null,
                    "packaged Linux build and mod-management sources");
                Check(new[] { "tools/pack_nup.py", "tools/nup_writer.py" }.All(name => archive.GetEntry(name) != null),
                    "NUP packing sources in Linux payload");
                foreach (string helper in new[] { "toolchain/python/bin/python3", "toolchain/hactool/hactool", "build/xlate/totk_xlate",
                    "toolchain/zig/zig", "toolchain/portable/bin/ninja" })
                {
                    var entry = archive.GetEntry(helper) ?? throw new InvalidDataException("Missing packaged tool: " + helper);
                    using var input = entry.Open();
                    byte[] elf = new byte[4];
                    input.ReadExactly(elf);
                    Check(elf.SequenceEqual(new byte[] { 0x7f, (byte)'E', (byte)'L', (byte)'F' }) &&
                        (entry.ExternalAttributes >> 16 & 0x49) != 0, "native executable in payload " + helper);
                }
                var compiler = archive.GetEntry("toolchain/portable/bin/clang") ?? throw new InvalidDataException("Portable compiler wrapper missing");
                using (var input = compiler.Open())
                {
                    byte[] shebang = new byte[2];
                    input.ReadExactly(shebang);
                    Check(shebang.SequenceEqual(new byte[] { (byte)'#', (byte)'!' }), "portable compiler wrapper in payload");
                }
                Check(new[] { "toolchain/portable/bin/llvm-ar", "toolchain/deps-linux/include/SDL3/SDL.h",
                    "toolchain/deps-linux/include/vulkan/vulkan.h", "toolchain/deps-linux/include/vma/vk_mem_alloc.h",
                    "toolchain/deps-linux/include/opus/opus.h", "toolchain/deps-linux/include/vpx/vpx_decoder.h",
                    "toolchain/deps-linux/lib/libopus.a", "toolchain/deps-linux/lib/libvpx.a", "toolchain/deps-linux/lib/libzstd.a",
                    "toolchain/deps-linux/lib/libclang_rt.builtins-x86_64.a", "toolchain/deps-linux/lib/libvulkan.so",
                    "toolchain/deps-linux/lib/libSDL3.so.0" }.All(name => archive.GetEntry(name) != null),
                    "portable Linux build headers and libraries in payload");
                Check(File.Exists(Path.Combine(Path.GetDirectoryName(payload)!, "recomplauncher.json")) ||
                    archive.GetEntry("recomplauncher.json") != null, "RecompLauncher manifest in Linux package");
                Check(!archive.Entries.Any(e => e.FullName.StartsWith("game/", StringComparison.Ordinal) ||
                    e.FullName.StartsWith("generated/", StringComparison.Ordinal) || e.FullName.EndsWith(".keys", StringComparison.OrdinalIgnoreCase)),
                    "payload excludes game data and keys");
            }
            if (Environment.GetEnvironmentVariable("APPDIR") is { Length: > 0 } appDir)
                Check(File.Exists(Path.Combine(appDir, "recomplauncher.json")),
                    "RecompLauncher manifest at AppImage root");
            Check(Updates.IsSupportedAppImageAsset("PokiNative-Linux-Launcher.AppImage"),
                "fixed PokiNative Linux AppImage release asset is recognized");
            Check(Updates.IsSupportedAppImageAsset($"PokiNative-{Program.Version}-linux-x86_64.AppImage"),
                "current PokiNative Linux AppImage release assets are recognized");
            Check(Updates.IsSupportedAppImageAsset("PokiNative-0.4.6.1-linux-x86_64.AppImage"),
                "previous PokiNative Linux AppImage release assets remain recognized");
            Check(Updates.IsSupportedAppImageAsset("PokiNative-Linux-Launcher-0.4.2.AppImage"),
                "legacy PokiNative Linux AppImage assets remain recognized");
            Check(!Updates.IsSupportedAppImageAsset($"PokiNative-{Program.Version}-Windows-x64.zip"),
                "non-AppImage release assets are ignored");
            Check(Program.Version == typeof(Program).Assembly.GetName().Version?.ToString() &&
                Program.BuildRevision == Program.Version,
                "Linux launcher version follows the project assembly version");
            string? sourceRevision = typeof(Program).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
                .FirstOrDefault(attribute => attribute.Key == "PokiNativeSourceRevision")?.Value;
            Check(Program.GameBuildRevision == (string.IsNullOrWhiteSpace(sourceRevision)
                    ? Program.Version : $"{Program.Version}+{sourceRevision}"),
                "Linux game build revision tracks the Test build source commit");
            string? buildLabel = typeof(Program).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
                .FirstOrDefault(attribute => attribute.Key == "PokiNativeBuildLabel")?.Value;
            Check(Program.DisplayVersion == (string.IsNullOrWhiteSpace(buildLabel)
                    ? Program.Version : $"{Program.Version} ({buildLabel})"),
                "Linux launcher displays its build label separately from its numeric version");
            Check(MainWindow.RequirementsUrl == "https://github.com/privacymatters42069-del/PokiNative#requirements" &&
                MainWindow.TroubleshootingUrl == "https://github.com/privacymatters42069-del/PokiNative#troubleshooting" &&
                MainWindow.IssuesListUrl == "https://github.com/privacymatters42069-del/PokiNative/issues" &&
                MainWindow.PullRequestsUrl == "https://github.com/privacymatters42069-del/PokiNative/pulls",
                "Linux Home help links target PokiNative");
            Check(MainWindow.MatchChoice(["1920x1080"], "1920 x 1080") == "1920x1080" &&
                MainWindow.MatchChoice(["1920x1080"], "1920 × 1080") == "1920x1080" &&
                MainWindow.MatchChoice(["DOCKED"], "docked") == "DOCKED" &&
                MainWindow.MatchChoice(["1920x1080"], "unsupported") == null,
                "Linux settings reuse normalized choices without duplicate formatted values");
            Check(MainWindow.FormatElapsed(new TimeSpan(27, 4, 5)) == "27:04:05",
                "Linux build elapsed time formats runs longer than a day");
            Check(MainWindow.FormatElapsed(TimeSpan.Zero) == "00:00:00",
                "Linux build elapsed time starts with zero hours");
            string nupRoot = Path.Combine(root, "nup tools");
            Directory.CreateDirectory(nupRoot);
            string baseFile = Path.Combine(nupRoot, "base file.xci");
            string updateFile = Path.Combine(nupRoot, "update file.nsp");
            string dlcFile = Path.Combine(nupRoot, "DLC file.nsp");
            string keysFile = Path.Combine(nupRoot, "prod.keys");
            string outputFile = Path.Combine(nupRoot, "output file.nup");
            foreach (string file in new[] { baseFile, updateFile, dlcFile, keysFile }) File.WriteAllText(file, "");
            Check(NupPacking.Validate(nupRoot, baseFile, updateFile, "", keysFile, outputFile)?.Contains("packing tools") == true &&
                NupPacking.Validate(nupRoot, baseFile, updateFile, "missing", keysFile, outputFile)?.Contains("DLC") == true &&
                NupPacking.Validate(nupRoot, baseFile, updateFile, "", "", outputFile)?.Contains("prod.keys") == true,
                "Linux NUP packing reports missing tools, DLC and keys");
            foreach (string file in new[] { Install.Python(nupRoot), Path.Combine(nupRoot, "tools", "pack_nup.py"),
                Path.Combine(nupRoot, "toolchain", "hactool", "hactool") })
            {
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file, "");
            }
            Check(NupPacking.Validate(nupRoot, baseFile, updateFile, dlcFile, keysFile, outputFile) == null &&
                NupPacking.Arguments(outputFile, baseFile, updateFile, dlcFile, keysFile, true).SequenceEqual(
                    new[] { Path.Combine("tools", "pack_nup.py"), outputFile, "--base", baseFile, "--update", updateFile,
                        "--keys", keysFile, "--dlc", dlcFile, "--compress" }) &&
                !NupPacking.Arguments(outputFile, baseFile, updateFile, "", keysFile, false)
                    .Any(arg => arg is "--dlc" or "--compress"),
                "Linux NUP packing preserves paths and optional arguments");
            string[] nupStages = ["Reading base game and update...", "Extracting the base RomFS...",
                "Merging the update RomFS...", "Extracting the merged update RomFS...", "Reading DLC 1...",
                "Writing 3 NUP titles...", "Cleaning up temporary files..."];
            Check(nupStages.All(stage => NupPacking.Stage("[14:16:50] " + stage) == stage) &&
                NupPacking.Stage("[14:16:50] Extracting a file") == null,
                "Linux NUP packing displays stages rather than ordinary log lines");
            var timingLines = new List<string>();
            Install.WriteTiming(root, "self_check", 1234, "completed", timingLines.Add);
            Check(timingLines.SequenceEqual(["TIMING phase=self_check duration_ms=1234 outcome=completed"]) &&
                File.ReadAllText(Path.Combine(root, "launcher-linux.log")).Contains(timingLines[0]),
                "Linux launcher timing entries are written to the install log");
            if (OperatingSystem.IsLinux() && requirePayload)
                Check(File.Exists(Path.Combine(AppContext.BaseDirectory, "libSDL3.so")) &&
                    File.Exists(Path.Combine(AppContext.BaseDirectory, "libSDL3.so.0")),
                    "SDL3 gamepad runtime is next to the Linux launcher");
            Check(LinuxGamepad.NewlyPressed(LinuxGamepad.ConfirmButton, LinuxGamepad.ConfirmButton) == 0 &&
                LinuxGamepad.NewlyPressed(LinuxGamepad.ConfirmButton, 0) == LinuxGamepad.ConfirmButton,
                "controller buttons activate once per press");
            Check(LinuxGamepad.Directions(0, -16001) == LinuxGamepad.UpButton &&
                LinuxGamepad.Directions(16000, 0) == 0,
                "left-stick navigation uses a dead zone");
            Check(Install.Game(root).EndsWith(Path.Combine("build", "game", "pokinative")), "native executable path");
            Check(Install.BuiltWith(root) == "", "missing game source revision is detected");
            Directory.CreateDirectory(Path.GetDirectoryName(Install.BuildRevisionFile(root))!);
            File.WriteAllText(Install.BuildRevisionFile(root), Program.GameBuildRevision);
            Check(Install.BuiltWith(root) == Program.GameBuildRevision, "game source revision marker is read");
            Check(Install.StartInfo(root).WorkingDirectory == root && Install.StartInfo(root).FileName == Install.Game(root), "native launch path and working directory");
            var start = Install.StartInfo(root);
            Check(start.ArgumentList.SequenceEqual(new[] { "--exefs", Path.Combine(root, "game", "extracted", "update", "exefs"),
                "--romfs", Path.Combine(root, "game", "romfs"), "--profile", Install.Profile(root) }),
                "native launch uses transferable game paths");
            string cleanupRoot = Path.Combine(root, "cleanup-install");
            void WriteCleanupFile(string relative, string contents)
            {
                string path = Path.Combine(cleanupRoot, relative);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.WriteAllText(path, contents);
            }
            WriteCleanupFile("build/game/pokinative", "synthetic game");
            WriteCleanupFile("build/game/romfs-index.bin", "synthetic index");
            WriteCleanupFile("build/game/libSDL3.so.0", "synthetic runtime library");
            WriteCleanupFile("build/game/shader-prepared.bin", "synthetic shader cache");
            WriteCleanupFile("build/game/pokinative.ini", "synthetic settings");
            WriteCleanupFile("build/xlate/totk_xlate", "synthetic shader translator");
            WriteCleanupFile("PokiNative-Linux-Launcher.AppImage", "synthetic launcher");
            WriteCleanupFile("build/setup_state.json", "synthetic setup state");
            WriteCleanupFile("build/profile/save/user/main", "synthetic save");
            WriteCleanupFile("game/extracted/update/exefs/main", "synthetic executable data");
            WriteCleanupFile("game/romfs/romfs.bin", "synthetic game data");
            WriteCleanupFile("game/firmware/shared-fonts/font.dat", "synthetic shared font");
            WriteCleanupFile("game/dlc/1/content.bin", "synthetic optional DLC");
            WriteCleanupFile("generated/main/main_0000.c", "synthetic generated source");
            WriteCleanupFile("build/lift/obj/main.o", "synthetic intermediate");
            WriteCleanupFile("build/game/obj/runtime.o", "synthetic intermediate");
            WriteCleanupFile("build/game/build.ninja", "synthetic build file");
            WriteCleanupFile("tools/setup_build.py", "synthetic build source");
            WriteCleanupFile("recomp/gen.py", "synthetic build source");
            WriteCleanupFile("runtime/platform/linux.c", "synthetic build source");
            WriteCleanupFile("launcher-linux/MainWindow.cs", "synthetic launcher source");
            WriteCleanupFile("toolchain/portable/bin/clang", "synthetic compiler");
            WriteCleanupFile("build/xlate/totk_xlate", "synthetic translator");
            Install.CleanupBuildFiles(cleanupRoot);
            Check(!Directory.Exists(Path.Combine(cleanupRoot, "generated")) &&
                !Directory.Exists(Path.Combine(cleanupRoot, "build", "lift")) &&
                !Directory.Exists(Path.Combine(cleanupRoot, "toolchain")) &&
                !Directory.Exists(Path.Combine(cleanupRoot, "tools")),
                "build cleanup removes generated code, intermediates, and setup tools");
            Check(File.Exists(Path.Combine(cleanupRoot, "build", "game", "pokinative")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "game", "romfs-index.bin")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "game", "libSDL3.so.0")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "game", "shader-prepared.bin")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "game", "pokinative.ini")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "xlate", "totk_xlate")) &&
                File.Exists(Path.Combine(cleanupRoot, "PokiNative-Linux-Launcher.AppImage")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "setup_state.json")) &&
                File.Exists(Path.Combine(cleanupRoot, "build", "profile", "save", "user", "main")) &&
                File.Exists(Path.Combine(cleanupRoot, "game", "extracted", "update", "exefs", "main")) &&
                File.Exists(Path.Combine(cleanupRoot, "game", "romfs", "romfs.bin")) &&
                File.Exists(Path.Combine(cleanupRoot, "game", "firmware", "shared-fonts", "font.dat")) &&
                File.Exists(Path.Combine(cleanupRoot, "game", "dlc", "1", "content.bin")) &&
                File.Exists(Path.Combine(cleanupRoot, "launcher-linux", "MainWindow.cs")),
                "build cleanup preserves the launcher, runtime data, settings, shader cache, and saves");
            bool refusedRootCleanup = false;
            try { Install.CleanupBuildFiles("/"); }
            catch (IOException) { refusedRootCleanup = true; }
            Check(refusedRootCleanup, "build cleanup refuses filesystem roots");
            string sourceRoot = Path.Combine(root, "source-checkout");
            Directory.CreateDirectory(Path.Combine(sourceRoot, ".git"));
            string sourceExe = Path.Combine(sourceRoot, "build", "game", "pokinative");
            Directory.CreateDirectory(Path.GetDirectoryName(sourceExe)!);
            File.WriteAllText(sourceExe, "synthetic game");
            bool refusedCheckoutCleanup = false;
            try { Install.CleanupBuildFiles(sourceRoot); }
            catch (IOException) { refusedCheckoutCleanup = true; }
            Check(refusedCheckoutCleanup, "build cleanup refuses Git checkouts");
            Check(Install.StartInfo(root, true).Environment["POKINATIVE_DECK_CONTROLS"] == "1",
                "Steam Deck launch enables the controller preset");
            Install.MarkPrepared(root);
            Check(File.Exists(Install.PreparedMarker(root)), "prepared marker written for RecompLauncher");
            Check(!start.Environment.ContainsKey("TOTK_MEMORY") && !start.Environment.ContainsKey("TOTK_XLATE_DEBUG") &&
                !start.Environment.ContainsKey("TOTK_SUBMIT_SYNC"),
                "Linux launch leaves the removed memory, shader and timing experiments unset");
            string? previousAppImage = Environment.GetEnvironmentVariable("APPIMAGE");
            string? previousConfig = Environment.GetEnvironmentVariable("XDG_CONFIG_HOME");
            string? previousData = Environment.GetEnvironmentVariable("XDG_DATA_HOME");
            string? previousSteamDeck = Environment.GetEnvironmentVariable("SteamDeck");
            try
            {
                string source = Path.Combine(root, "PokiNative-Deck.AppImage");
                Environment.SetEnvironmentVariable("APPIMAGE", source);
                Environment.SetEnvironmentVariable("XDG_CONFIG_HOME", Path.Combine(root, "settings"));
                Environment.SetEnvironmentVariable("XDG_DATA_HOME", Path.Combine(root, "data"));
                Environment.SetEnvironmentVariable("SteamDeck", "1");
                Directory.CreateDirectory(UserState.DirectoryPath);
                string stateFile = Path.Combine(UserState.DirectoryPath, "launcher.json");
                File.WriteAllText(stateFile, "{\"DeckGpuSync\":true,\"DeckMemoryImport\":true,\"DeckCullingSafe\":true}");
                var oldState = UserState.Load();
                Check(!Install.StartInfo(root, oldState.DeckControls).Environment.ContainsKey("TOTK_MEMORY") &&
                    !Install.StartInfo(root, oldState.DeckControls).Environment.ContainsKey("TOTK_XLATE_DEBUG"),
                    "old saved experiment values cannot affect a new game launch");
                oldState.Save();
                Check(!File.ReadAllText(stateFile).Contains("DeckMemoryImport") &&
                    !File.ReadAllText(stateFile).Contains("DeckCullingSafe") &&
                    !File.ReadAllText(stateFile).Contains("DeckGpuSync"),
                    "removed experiment values disappear from saved launcher settings");

                string freshLauncher = Path.Combine(root, "fresh", "PokiNative-Linux-Launcher.AppImage");
                Directory.CreateDirectory(Path.GetDirectoryName(freshLauncher)!);
                Environment.SetEnvironmentVariable("APPIMAGE", freshLauncher);
                Check(UserState.NeedsSettingsChoice, "a launcher copy detects the existing shared settings");
                string freshSettingsFile = UserState.SelectSettings(useLegacy: false);
                Check(freshSettingsFile == Path.Combine(Path.GetDirectoryName(freshLauncher)!, "launcher.json"),
                    "No selects a launcher-local settings file");
                var freshState = UserState.Load();
                Check(freshState.Target != oldState.Target, "a fresh profile gets a separate default game folder");
                freshState.Base = "fresh-profile-only";
                freshState.Save();
                Check(File.ReadAllText(freshSettingsFile).Contains("fresh-profile-only") &&
                    !File.ReadAllText(stateFile).Contains("fresh-profile-only"),
                    "a fresh profile does not overwrite the shared settings");
                Check(!UserState.NeedsSettingsChoice, "the fresh-settings choice is remembered for this launcher copy");

                string sharedLauncher = Path.Combine(root, "shared", "PokiNative-Linux-Launcher.AppImage");
                Directory.CreateDirectory(Path.GetDirectoryName(sharedLauncher)!);
                Environment.SetEnvironmentVariable("APPIMAGE", sharedLauncher);
                Check(UserState.NeedsSettingsChoice, "a second launcher copy gets its own settings choice");
                Check(UserState.SelectSettings(useLegacy: true) == stateFile,
                    "Yes keeps using the old shared settings file");
                Environment.SetEnvironmentVariable("APPIMAGE", source);

                Directory.CreateDirectory(Path.GetDirectoryName(Install.Game(root))!);
                File.WriteAllText(Install.Game(root), "synthetic executable");
                Check(UserState.Load().Target == root, "launcher detects a ready game beside the AppImage");
                File.WriteAllText(source, "synthetic AppImage");
                string pinned = Path.Combine(root, "pinned install with spaces");
                Directory.CreateDirectory(Path.GetDirectoryName(Install.Game(pinned))!);
                File.WriteAllText(Install.Game(pinned), "synthetic executable");
                string installed = Install.PinLauncher(pinned, [1, 2, 3])!;
                string directEntryPath = Path.Combine(root, "data", "applications", "PokiNative.desktop");
                string directEntry = File.ReadAllText(directEntryPath);
                Check(File.ReadAllText(installed) == "synthetic AppImage" &&
                    File.Exists(Path.Combine(root, "data", "applications", "PokiNative-Linux-Launcher.desktop")),
                    "installed launcher and desktop entry created");
                Check(directEntry.Contains("Name=PokiNative (Direct)") &&
                    directEntry.Contains("Exec=" + Install.DesktopExecArgument(installed) + " --play --target " +
                        Install.DesktopExecArgument(pinned)),
                    "direct game shortcut launches the built game without opening the launcher window");
                File.WriteAllText(installed, "obsolete 0.3.8.10 launcher");
                File.WriteAllText(Path.Combine(pinned, ".pokinative-linux-launcher-version"), "0.3.8.10");
                Install.PinLauncher(pinned, [1, 2, 3]);
                Check(File.ReadAllText(installed) == "synthetic AppImage" &&
                    File.ReadAllText(Path.Combine(pinned, ".pokinative-linux-launcher-version")) == Program.BuildRevision,
                    "current release replaces the obsolete 0.3.8.10 Deck launcher");
                File.WriteAllText(installed, "newer launcher");
                File.WriteAllText(Path.Combine(pinned, ".pokinative-linux-launcher-version"), "99.0.0");
                Install.PinLauncher(pinned, [1, 2, 3]);
                Check(File.ReadAllText(installed) == "newer launcher", "older launcher does not replace an update");
            }
            finally
            {
                Environment.SetEnvironmentVariable("APPIMAGE", previousAppImage);
                Environment.SetEnvironmentVariable("XDG_CONFIG_HOME", previousConfig);
                Environment.SetEnvironmentVariable("XDG_DATA_HOME", previousData);
                Environment.SetEnvironmentVariable("SteamDeck", previousSteamDeck);
            }
            string zipPath = Path.Combine(root, "sources.zip");
            using (var zip = ZipFile.Open(zipPath, ZipArchiveMode.Create))
            {
                using (var writer = new StreamWriter(zip.CreateEntry("tools/hello.txt").Open())) writer.Write("synthetic source");
                using (var writer = new StreamWriter(zip.CreateEntry("runtime/current.c").Open())) writer.Write("current source");
            }
            string install = Path.Combine(root, "installation with spaces");
            string runtime = Path.Combine(install, "runtime");
            Directory.CreateDirectory(runtime);
            File.WriteAllText(Path.Combine(runtime, "compass.c"), "obsolete source");
            Install.Unpack(zipPath, install, CancellationToken.None);
            Check(File.ReadAllText(Path.Combine(install, "tools", "hello.txt")) == "synthetic source" &&
                File.Exists(Path.Combine(runtime, "current.c")) && !File.Exists(Path.Combine(runtime, "compass.c")),
                "source payload extraction removes obsolete runtime C files");
            DateTime modified = File.GetLastWriteTimeUtc(Path.Combine(install, "tools", "hello.txt"));
            Install.Unpack(zipPath, install, CancellationToken.None);
            Check(File.GetLastWriteTimeUtc(Path.Combine(install, "tools", "hello.txt")) == modified, "unchanged sources retain incremental build dates");
            string bad = Path.Combine(root, "bad.zip");
            using (var zip = ZipFile.Open(bad, ZipArchiveMode.Create)) zip.CreateEntry("../escape.txt");
            bool rejected = false;
            try { Install.Unpack(bad, install, CancellationToken.None); } catch (InvalidDataException) { rejected = true; }
            Check(rejected && !File.Exists(Path.Combine(root, "escape.txt")), "archive traversal rejected");
            Directory.CreateDirectory(Path.GetDirectoryName(Install.Game(install))!);
            File.WriteAllText(Install.Game(install), "synthetic");
            string iniPath = Path.Combine(install, "build", "game", "pokinative.ini");
            File.WriteAllText(iniPath, "# keep this\n[display]\nvolume = 75\n");
            File.WriteAllText(Path.Combine(install, "build", "svhost_supported.txt"), "1\n");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps",
                gpu: "Synthetic GPU", safeSubmit: true, keepHotMemory: true, outputRes: "800x450");
            var ini = new Ini(iniPath);
            Check(ini.Get("operation_mode") == "handheld" && ini.Get("vk_present") == "fifo" &&
                ini.Get("perf_overlay") == "fps" && ini.Get("gpu_name") == "Synthetic GPU" &&
                ini.Get("submit_defer") == "0" && ini.Get("hot_cool") == "0" &&
                ini.Get("vk_static_color") == null && ini.Get("intel_no_hiz") == null &&
                ini.Get("readback_guard") == null && ini.Get("fps_limit") == null &&
                ini.Get("acquire_ahead") == null && ini.Get("core_lazy") == null &&
                ini.Get("run_ahead") == null && ini.Get("replay_async") == null &&
                ini.Get("output_res") == "800x450" && ini.Get("svhost_test") == "1" && ini.Get("volume") == "75" &&
                File.ReadAllText(iniPath).Contains("# keep this") &&
                File.ReadAllText(iniPath).Contains("; pokinative_config_version = 1"),
                "settings preserve values and comments, while aggressive stutter and other defaults stay out of the file");
            string settingsLog = Path.Combine(install, "launcher-linux.log");
            string firstSettingsLog = File.ReadAllText(settingsLog);
            Check(firstSettingsLog.Contains("settings: output_res: (unset; default/profile) -> 800x450") &&
                firstSettingsLog.Contains("settings: vk_present: (unset; default/profile) -> fifo") &&
                !firstSettingsLog.Contains("volume"),
                "launcher log records changed settings without unrelated ini values");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps",
                gpu: "Synthetic GPU", safeSubmit: true, keepHotMemory: true, outputRes: "800x450");
            Check(File.ReadAllText(settingsLog) == firstSettingsLog, "unchanged settings do not add log entries");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps", staticColor: true);
            Check(new Ini(iniPath).Get("vk_static_color") == "1", "AMD black geometry workaround can be enabled");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps");
            Check(new Ini(iniPath).Get("vk_static_color") == "0", "AMD black geometry workaround can be disabled again");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps", intelNoHiz: true);
            Check(new Ini(iniPath).Get("intel_no_hiz") == "1", "Intel blue layer workaround can be enabled");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps");
            Check(new Ini(iniPath).Get("intel_no_hiz") == "0", "Intel blue layer workaround can be disabled again");
            var logFailure = new Ini(iniPath);
            logFailure.Set("display", "shadow_res", "2048");
            string? warning = logFailure.SaveWithSettingsLog(install);
            Check(warning != null && warning.Contains("Settings saved") && new Ini(iniPath).Get("shadow_res") == "2048",
                "a log failure is reported without losing the saved setting");
            File.WriteAllText(iniPath, "# keep this\n[display]\nfsr2 = 1\nfsr2_out = window\ndlaa = 1\nframegen = 2\nhot_cool = 0\n");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps",
                fsr2: true, fsr2Window: true, fsr3: true, fsr3Window: true, fsr3FrameGen: true);
            var temporalUpscaling = new Ini(iniPath);
            Check(temporalUpscaling.Get("fsr3") == "1" && temporalUpscaling.Get("fsr3_out") == "window" &&
                temporalUpscaling.Get("fsr2") == "0" && temporalUpscaling.Get("fsr2_out") == "game" &&
                temporalUpscaling.Get("dlaa") == "0" && temporalUpscaling.Get("framegen") == "0" &&
                temporalUpscaling.Get("fsr3_fg") == "1",
                "FSR 3 upscaling and frame generation are saved while conflicting FSR 2, DLAA and DLSS frame generation are disabled");
            temporalUpscaling.Set("display", "framegen", "2");
            temporalUpscaling.Save();
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps", fsr3FrameGen: true);
            var standaloneFrameGen = new Ini(iniPath);
            Check(standaloneFrameGen.Get("fsr3") == "0" && standaloneFrameGen.Get("fsr3_fg") == "1" &&
                standaloneFrameGen.Get("framegen") == "0",
                "FSR 3 frame generation works as a separate launcher option and clears conflicting DLSS frame generation");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps",
                gpu: "Synthetic GPU", safeSubmit: true, keepHotMemory: false, stutter: "off",
                runAhead: "0", replayAsync: true);
            var optOut = new Ini(iniPath);
            optOut.Set("performance", "readback_guard", "0");
            optOut.Save();
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps",
                gpu: "Synthetic GPU", safeSubmit: true, keepHotMemory: false, stutter: "off",
                runAhead: "0", replayAsync: true);
            var saved = new Ini(iniPath);
            Check(saved.Get("hot_cool") == "300" && saved.Get("readback_guard") == "0" &&
                saved.Get("run_ahead") == "0" && saved.Get("replay_async") == "1" &&
                saved.Get("acquire_ahead") == "0" && saved.Get("core_lazy") == "0" &&
                saved.Get("fsr3") == "0" && saved.Get("fsr3_out") == "game" &&
                saved.Get("fsr3_fg") == "0" &&
                saved.Get("fps_limit") == null,
                "saved stutter Off and run-ahead values, disabled FSR 3, hot memory reset and readback guard opt-out are preserved");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps", runAhead: "1");
            var restoredDefaults = new Ini(iniPath);
            Check(restoredDefaults.Get("run_ahead") == "1" && restoredDefaults.Get("replay_async") == "0",
                "existing run-ahead and replay async overrides return to their Linux defaults");
            File.WriteAllText(iniPath, "# keep this\n[display]\nvolume = 75\n");
            Install.SaveSettings(install, "60", "1280x800", true, "fsr", "fifo", "fps", gpu: "Synthetic GPU");
            var pinnedOutput = new Ini(iniPath);
            Check(pinnedOutput.Get("output_res") == "1920x1080" && pinnedOutput.Get("svhost_test") == "1",
                "svhost pins output_res even at the default size so a profile value cannot win");
            string profile = Install.Profile(install);
            Directory.CreateDirectory(profile);
            File.WriteAllBytes(Path.Combine(profile, "account.uid"), Enumerable.Range(0, 16).Select(i => (byte)i).ToArray());
            string save = Install.SaveDirectory(install);
            Check(Path.GetFileName(save) == "0f0e0d0c0b0a09080706050403020100", "binary account identifier uses runtime byte order");
            Directory.CreateDirectory(save);
            File.WriteAllText(Path.Combine(save, "main"), "first synthetic save");
            string export = Path.Combine(root, "save.zip");
            Install.ExportSave(install, export);
            File.WriteAllText(Path.Combine(save, "main"), "second synthetic save");
            Install.ImportSave(install, export);
            Check(File.ReadAllText(Path.Combine(save, "main")) == "first synthetic save", "save import round trip");
            Check(Directory.GetFiles(Path.Combine(profile, "save-backup"), "main", SearchOption.AllDirectories).Any(f => File.ReadAllText(f) == "second synthetic save"), "prior save preserved in backup");

            // A started profile that never saved has no save folder yet: the account id alone names it, so the
            // import must work, and a profile without a started game must report what to do instead of failing
            // on its missing account file.
            string freshProfile = Path.Combine(root, "fresh-profile", "build", "profile");
            Directory.CreateDirectory(freshProfile);
            File.WriteAllBytes(Path.Combine(freshProfile, "account.uid"), Enumerable.Range(16, 16).Select(i => (byte)i).ToArray());
            Install.ImportSave(Path.Combine(root, "fresh-profile"), export);
            Check(File.ReadAllText(Path.Combine(Install.SaveDirectory(Path.Combine(root, "fresh-profile")), "main")) == "first synthetic save",
                "save import into a started but never-saved profile");
            bool refusedWithoutAccount = false;
            try { Install.ImportSave(Path.Combine(root, "never-started-profile"), export); }
            catch (InvalidDataException e) { refusedWithoutAccount = e.Message.Contains("Start the game once", StringComparison.Ordinal); }
            Check(refusedWithoutAccount, "importing before the first game start reports starting the game once");

            // Steam shortcut and library artwork. shortcuts.vdf is Valve's binary "KeyValues" format; the two
            // reference files below come from Python's vdf library, which produces exactly the bytes Steam reads
            // and writes. Drawing the artwork needs Avalonia's rasterizer and resource loader, which the
            // windowed launcher starts with the application; this section runs without a window, so Steam's
            // headless start brings up the same services first.
            Steam.StartHeadless();
            byte[] otherShortcuts = Convert.FromHexString(
                "0073686f72746375747300003000014170704e616d6500536f6d652047616d65000165786500222f7573722f67616d65732f6f746865722e657865220001537461727444697200222f7573722f67616d657322000169636f6e00000153686f7274637574506174680000014c61756e63684f7074696f6e73000002497348696464656e000000000002416c6c6f774465736b746f70436f6e6669670001000000024f70656e5652000000000000746167730008080808");
            byte[] deckShortcuts = Convert.FromHexString(
                "0073686f72746375747300003000014170704e616d6500506f6b694e6174697665000165786500222f686f6d652f6465636b2f506f6b694e61746976652d4c61756e636865722d4c696e7578220001537461727444697200222f686f6d652f6465636b22000169636f6e00000153686f7274637574506174680000014c61756e63684f7074696f6e73000002497348696464656e000000000002416c6c6f774465736b746f70436f6e6669670001000000024f70656e5652000000000000746167730008080808");
            string deckId = Steam.ShortcutId("\"/home/deck/PokiNative-Launcher-Linux\"", "PokiNative")
                .ToString(CultureInfo.InvariantCulture);
            Check(deckId == "2579335746",
                "a non-Steam shortcut id is the CRC-32 of the quoted exe path and the display name");
            VdfMap deckRoot = Steam.ParseVdf(deckShortcuts, "deck shortcuts.vdf");
            VdfMap deckEntry = (deckRoot.Find("shortcuts") as VdfMap ?? throw new InvalidOperationException("shortcuts"))
                .Select(pair => pair.Value).OfType<VdfMap>().FirstOrDefault()
                ?? throw new InvalidOperationException("shortcut entry");
            Check(Steam.SerializeVdf(deckRoot).SequenceEqual(deckShortcuts) &&
                (deckEntry.Find("exe") as string) == "\"/home/deck/PokiNative-Launcher-Linux\"" &&
                (deckEntry.Find("IsHidden") as VdfNumber)?.Value == 0,
                "binary shortcuts.vdf parses field by field and serializes back to the same bytes");

            string brokenRoot = Path.Combine(root, "broken Steam");
            string brokenConfig = Path.Combine(brokenRoot, "userdata", "42", "config");
            Directory.CreateDirectory(brokenConfig);
            string brokenPath = Path.Combine(brokenConfig, "shortcuts.vdf");
            byte[] truncated = deckShortcuts[..^1];
            File.WriteAllBytes(brokenPath, truncated);
            bool refusedTruncated = false;
            try { Steam.Apply(brokenRoot, Path.Combine(root, "launcher"), () => true); }
            catch (IOException) { refusedTruncated = true; }
            Check(refusedTruncated && File.ReadAllBytes(brokenPath).SequenceEqual(truncated) &&
                !Directory.Exists(Path.Combine(brokenConfig, "grid")),
                "incomplete shortcut files are refused before changing the profile");

            string steamRoot = Path.Combine(root, "Steam Library");
            string otherConfig = Path.Combine(steamRoot, "userdata", "123", "config");
            string deckConfig = Path.Combine(steamRoot, "userdata", "456", "config");
            string freshConfig = Path.Combine(steamRoot, "userdata", "789", "config");
            Directory.CreateDirectory(otherConfig);
            Directory.CreateDirectory(deckConfig);
            Directory.CreateDirectory(freshConfig);
            string otherShortcutsPath = Path.Combine(otherConfig, "shortcuts.vdf");
            string deckShortcutsPath = Path.Combine(deckConfig, "shortcuts.vdf");
            string freshShortcutsPath = Path.Combine(freshConfig, "shortcuts.vdf");
            File.WriteAllBytes(otherShortcutsPath, otherShortcuts);
            File.WriteAllBytes(deckShortcutsPath, deckShortcuts);
            string gameRoot = Path.Combine(root, "PokiNative");
            string launcherExe = Path.Combine(gameRoot, "PokiNative-Linux-Launcher.AppImage");
            Directory.CreateDirectory(Path.Combine(gameRoot, "build", "game"));
            File.WriteAllText(Path.Combine(gameRoot, "build", "game", "pokinative"), "synthetic game");
            File.WriteAllText(Path.Combine(gameRoot, "pokinative-launcher-icon.png"), "icon");
            string cacheConfig = Path.Combine(steamRoot, "userdata", "0", "config");
            Directory.CreateDirectory(cacheConfig);
            string report = Steam.Apply(steamRoot, launcherExe, () => true);
            Check(!Directory.EnumerateFileSystemEntries(cacheConfig).Any(), "Steam profile zero stays untouched");
            string addedId = Steam.ShortcutId("\"" + launcherExe + "\"", "PokiNative Launcher")
                .ToString(CultureInfo.InvariantCulture);
            string directId = Steam.ShortcutId("\"" + launcherExe + "\"", "PokiNative (Direct)")
                .ToString(CultureInfo.InvariantCulture);
            VdfMap addedRoot = Steam.ParseVdf(File.ReadAllBytes(otherShortcutsPath), "shortcuts.vdf after adding");
            VdfMap addedShortcuts = addedRoot.Find("shortcuts") as VdfMap ?? throw new InvalidOperationException("shortcuts");
            List<VdfMap> entries = [.. addedShortcuts.Select(pair => pair.Value).OfType<VdfMap>()];
            VdfMap addedPoki = entries.Count == 3 ? entries[1] : throw new InvalidOperationException("entry count " + entries.Count);
            VdfMap addedDirect = entries.Count == 3 ? entries[2] : throw new InvalidOperationException("entry count " + entries.Count);
            Check(report.Contains("shortcut \"PokiNative Launcher\" added") &&
                report.Contains("shortcut \"PokiNative (Direct)\" added") &&
                File.ReadAllBytes(otherShortcutsPath + ".pokinative-backup").SequenceEqual(otherShortcuts) &&
                (addedPoki.Find("AppName") as string) == "PokiNative Launcher" &&
                (addedDirect.Find("AppName") as string) == "PokiNative (Direct)" &&
                (addedDirect.Find("LaunchOptions") as string) == "--play --target \"" + gameRoot + "\"" &&
                (addedPoki.Find("appid") as VdfNumber)?.Value ==
                    unchecked((int)uint.Parse(addedId, CultureInfo.InvariantCulture)) &&
                (addedPoki.Find("exe") as string) == "\"" + launcherExe + "\"" &&
                (addedPoki.Find("StartDir") as string) == "\"" + gameRoot + "\"" &&
                (addedPoki.Find("icon") as string) == Path.Combine(otherConfig, "grid", addedId + "_icon.png") &&
                (addedDirect.Find("icon") as string) == Path.Combine(otherConfig, "grid", directId + "_icon.png") &&
                (addedPoki.Find("AllowDesktopConfig") as VdfNumber)?.Value == 1 &&
                !File.Exists(freshShortcutsPath + ".pokinative-backup"),
                "new shortcuts use unquoted grid icons and quoted executable paths");
            Check(File.ReadAllBytes(deckShortcutsPath + ".pokinative-backup").SequenceEqual(deckShortcuts) &&
                Steam.ParseVdf(File.ReadAllBytes(deckShortcutsPath), "legacy").Find("shortcuts") is VdfMap legacy &&
                legacy.Count == 2 && (legacy[0].Value as VdfMap)?.Find("icon") as string ==
                    Path.Combine(deckConfig, "grid", deckId + "_icon.png") &&
                (legacy[1].Value as VdfMap)?.Find("AppName") as string == "PokiNative (Direct)",
                "legacy shortcut gets its missing icon and remains distinct from Direct");
            VdfMap freshRoot = Steam.ParseVdf(File.ReadAllBytes(freshShortcutsPath), "fresh shortcuts.vdf");
            VdfMap freshShortcuts = freshRoot.Find("shortcuts") as VdfMap ?? throw new InvalidOperationException("shortcuts");
            Check(freshShortcuts.Count == 2 &&
                ((freshShortcuts[0].Value as VdfMap)?.Find("exe") as string) == "\"" + launcherExe + "\"" &&
                ((freshShortcuts[1].Value as VdfMap)?.Find("LaunchOptions") as string) == "--play --target \"" + gameRoot + "\"",
                "a fresh Steam profile receives a complete shortcuts.vdf with both shortcuts");
            byte[] stable = File.ReadAllBytes(otherShortcutsPath);
            addedPoki.Set("icon", "\"" + addedPoki.Find("icon") + "\"");
            addedDirect.Set("icon", "\"" + addedDirect.Find("icon") + "\"");
            byte[] quoted = Steam.SerializeVdf(addedRoot);
            File.WriteAllBytes(otherShortcutsPath, quoted);
            string customIcon = Path.Combine(root, "custom icon.png");
            File.Copy(Path.Combine(otherConfig, "grid", addedId + "_icon.png"), customIcon);
            ((VdfMap)freshShortcuts[0].Value).Set("icon", customIcon);
            byte[] customized = Steam.SerializeVdf(freshRoot);
            File.WriteAllBytes(freshShortcutsPath, customized);
            string secondReport = Steam.Apply(steamRoot, launcherExe, () => true);
            Check(File.ReadAllBytes(otherShortcutsPath + ".pokinative-backup").SequenceEqual(quoted) &&
                File.ReadAllBytes(otherShortcutsPath).SequenceEqual(stable) &&
                File.ReadAllBytes(freshShortcutsPath).SequenceEqual(customized) &&
                !File.Exists(freshShortcutsPath + ".pokinative-backup"),
                "repair removes only the two icon quote pairs and preserves custom icons");
            Steam.Apply(steamRoot, launcherExe, () => true);
            Check(File.ReadAllBytes(otherShortcutsPath).SequenceEqual(stable) &&
                File.ReadAllBytes(otherShortcutsPath + ".pokinative-backup").SequenceEqual(quoted) &&
                Steam.ParseVdf(File.ReadAllBytes(otherShortcutsPath), "shortcuts.vdf again")
                    .Find("shortcuts") is VdfMap again && again.Count == 3 &&
                secondReport.Contains("existing shortcut") && secondReport.Contains("kept"),
                "a second pass finds the shortcuts instead of duplicating them, and leaves the file alone");

            // Steam rewrites shortcut keys in its own casing ("Exe"), and entries it made itself carry an appid
            // field whose value is the authority for the grid file names even when exe and name would hash to
            // something else (a renamed entry keeps its id).
            string caseConfig = Path.Combine(steamRoot, "userdata", "321", "config");
            Directory.CreateDirectory(caseConfig);
            VdfMap casedRoot = [];
            VdfMap casedShortcuts = [];
            VdfMap casedEntry = [];
            casedEntry.Set("appid", new VdfNumber(0x02, 12345));
            casedEntry.Set("Exe", "\"" + launcherExe + "\"");
            casedEntry.Set("AppName", "PokiNative Launcher");
            casedShortcuts.Set("1", casedEntry);
            casedRoot.Set("shortcuts", casedShortcuts);
            string casePath = Path.Combine(caseConfig, "shortcuts.vdf");
            File.WriteAllBytes(casePath, Steam.SerializeVdf(casedRoot));
            Steam.Apply(steamRoot, launcherExe, () => true);
            VdfMap casedAfter = Steam.ParseVdf(File.ReadAllBytes(casePath), "steam-cased shortcuts.vdf");
            VdfMap casedList = casedAfter.Find("shortcuts") as VdfMap ?? throw new InvalidOperationException("shortcuts");
            Check(casedList.Count == 2 &&
                ((casedList[0].Value as VdfMap)?.Find("Exe") as string) == "\"" + launcherExe + "\"" &&
                ((casedList[0].Value as VdfMap)?.Find("appid") as VdfNumber)?.Value == 12345 &&
                ((casedList[0].Value as VdfMap)?.Find("icon") as string) == Path.Combine(caseConfig, "grid", "12345_icon.png") &&
                File.Exists(Path.Combine(caseConfig, "grid", "12345" + ".png")) &&
                !File.Exists(Path.Combine(caseConfig, "grid", Steam.ShortcutId("\"" + launcherExe + "\"", "PokiNative Launcher")
                    .ToString(CultureInfo.InvariantCulture) + "p.png")),
                "a Steam-cased entry with an appid field is kept, its casing untouched, and its appid names the artwork");

            // Artwork: the banner is cropped to Steam's portrait, hero, and banner sizes; the last pass
            // switches the edition and must overwrite the previous logo.
            var portrait = new Bitmap(Path.Combine(otherConfig, "grid", addedId + "p.png"));
            var hero = new Bitmap(Path.Combine(otherConfig, "grid", addedId + "_hero.png"));
            var banner = new Bitmap(Path.Combine(otherConfig, "grid", addedId + ".png"));
            Check(portrait.PixelSize == new PixelSize(600, 900) && hero.PixelSize == new PixelSize(1920, 620) &&
                banner.PixelSize == new PixelSize(920, 430),
                "library artwork is written in Steam's portrait, hero, and banner sizes");
            var logo = new Bitmap(Path.Combine(otherConfig, "grid", addedId + "_logo.png"));
            var icon = new Bitmap(Path.Combine(otherConfig, "grid", addedId + "_icon.png"));
            Check(logo.PixelSize == new PixelSize(284, 128) && icon.PixelSize == new PixelSize(256, 256) &&
                File.ReadAllText(Path.Combine(otherConfig, "grid", addedId + ".json")).Contains("logoPosition") &&
                File.ReadAllText(Path.Combine(otherConfig, "grid", addedId + ".json")).Contains("BottomLeft"),
                "edition logo, icon, and the logo position Steam shows it at are written next to the capsules");
            Steam.Apply(steamRoot, launcherExe, () => false);
            var violetLogo = new Bitmap(Path.Combine(otherConfig, "grid", addedId + "_logo.png"));
            Check(violetLogo.PixelSize == new PixelSize(300, 161) &&
                File.Exists(Path.Combine(deckConfig, "grid", deckId + "p.png")),
                "switching the edition rewrites the logo; artwork also lands in the existing-shortcut profile");
            Console.WriteLine($"Linux launcher checks passed: {checks}");
            return 0;
        }
        catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        finally { Directory.Delete(root, true); }
    }
}
