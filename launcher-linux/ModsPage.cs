using System.ComponentModel;
using System.IO.Compression;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;
using PokiNativeLauncher;

namespace PokiNativeLinux;

sealed class LinuxModEntry
{
    public string Path { get; set; } = "";
    public bool Enabled { get; set; }
    public int Replaces { get; set; }
    public int Adds { get; set; }
    public int Unpacked { get; set; }
    public bool Code { get; set; }
    public bool Analysed { get; set; }
}

sealed class LinuxModFilterSettings
{
    public int MaxSizeMiB { get; set; }
    public bool BntxOnly { get; set; }
}

sealed partial class MainWindow
{
    const int ModsNavigationIndex = 5;
    static readonly int[] ModSizeChoices = [0, 1, 2, 4, 8, 16, 32, 64];
    static readonly JsonSerializerOptions ModJsonOptions = new() { WriteIndented = true };
    TextBlock? modStatusControl;
    readonly List<LinuxModEntry> mods = [];
    int modMaxSizeMiB;
    bool modBntxOnly;
    bool modsBusy;
    string modStatusText = "";
    bool modStatusError;

    string ModsFile => Path.Combine(state.Target, "mods.json");
    string ModFiltersFile => Path.Combine(state.Target, "build", "mod_filters.json");
    string GameIniFile => Path.Combine(state.Target, "build", "game", "pokinative.ini");
    bool GameBuilt => !string.IsNullOrWhiteSpace(state.Target) && File.Exists(Install.Game(state.Target));

    void Mods()
    {
        SelectNavigation(ModsNavigationIndex);
        LoadModFilters();
        LoadMods();
        FollowModIni();
        RenderMods();
    }

    void LoadMods()
    {
        mods.Clear();
        if (string.IsNullOrWhiteSpace(state.Target) || !File.Exists(ModsFile)) return;
        try
        {
            List<LinuxModEntry?> loaded = JsonSerializer.Deserialize<List<LinuxModEntry?>>(File.ReadAllText(ModsFile)) ?? [];
            if (loaded.Any(mod => mod == null || string.IsNullOrWhiteSpace(mod.Path)))
                throw new InvalidDataException("The saved mod list contains an entry without a folder path.");
            mods.AddRange(loaded.Select(mod => mod!));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            ModMessage("Could not read the mod list: " + e.Message, true);
        }
    }

    void LoadModFilters()
    {
        modMaxSizeMiB = 0;
        modBntxOnly = false;
        if (!GameBuilt || !File.Exists(ModFiltersFile)) return;
        try
        {
            var saved = JsonSerializer.Deserialize<LinuxModFilterSettings>(File.ReadAllText(ModFiltersFile));
            if (saved != null)
            {
                if (!ModSizeChoices.Contains(saved.MaxSizeMiB))
                    throw new InvalidDataException("The saved maximum file size is not supported.");
                modMaxSizeMiB = saved.MaxSizeMiB;
                modBntxOnly = saved.BntxOnly;
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            ModMessage("Could not read the mod filters: " + e.Message, true);
        }
    }

    void FollowModIni()
    {
        if (!GameBuilt) return;
        try
        {
            string? enabled = new Ini(GameIniFile).Get("mod_files");
            if (enabled == "0" && mods.Any(mod => mod.Enabled))
            {
                foreach (var mod in mods) mod.Enabled = false;
                if (SaveMods())
                    ModMessage("pokinative.ini starts the game without mods. All mods are shown off; switch one on to use it again.");
            }
            else if (enabled != null && enabled != "0" && mods.Count > 0 && !mods.Any(mod => mod.Enabled))
                ModMessage("pokinative.ini enables mod files, but none is selected here. Select the mods you want to use.");

            if (enabled != "1" || mods.Any(mod => mod.Enabled && Directory.Exists(mod.Path))) return;
            var ini = new Ini(GameIniFile);
            ini.Set("mods", "mod_files", "0");
            ini.Save();
            ModMessage("Disabled a stale mod list because no enabled mod folder is available.");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ModMessage("Could not reconcile mod settings with pokinative.ini: " + e.Message, true);
        }
    }

    void RenderMods()
    {
        bool built = GameBuilt;
        if (!built) ModMessage("Build the game first: mods belong to its installation folder.");
        var statusControl = Text(modStatusText, 13, modStatusError ? "#FFFF806F" : MutedText);
        modStatusControl = statusControl;
        var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        actions.Children.Add(ModAction("Add mod folder…", AddModFolder, built));
        actions.Children.Add(ModAction("Add .zip…", AddModZip, built));
        actions.Children.Add(ModAction("Open mods folder", OpenModsFolder, built));

        var modRows = new StackPanel { Spacing = 9 };
        if (mods.Count == 0) modRows.Children.Add(Text("No mods yet. Add a mod folder or a .zip from NexusMods or another site.", 13, MutedText));
        foreach (var mod in mods.ToArray())
        {
            var (name, version) = ModInfo(mod.Path);
            string analysis = !mod.Analysed ? "Not checked yet."
                : $"{mod.Replaces:N0} replacement files" +
                  (mod.Adds > 0 ? $", {mod.Adds:N0} added files not supported" : "") +
                  (mod.Unpacked > 0 ? $", {mod.Unpacked:N0} unsupported files" : "") +
                  (mod.Code ? ", code (exefs) not supported" : "") +
                  (mod.Adds > 0 || mod.Code ? "; the mod may not work fully" : "");
            var summary = Stack(Text(name + (version.Length > 0 ? "  " + version : ""), 14),
                Text(analysis, 11, MutedText), Text(mod.Path, 10, MutedText));
            var toggle = new CheckBox { Content = "Enabled", IsChecked = mod.Enabled, IsEnabled = built && !busy && !modsBusy,
                VerticalAlignment = VerticalAlignment.Center };
            StyleOption(toggle);
            toggle.IsCheckedChanged += async (_, _) =>
            {
                bool previous = mod.Enabled;
                mod.Enabled = toggle.IsChecked == true;
                if (!SaveMods()) { mod.Enabled = previous; toggle.IsChecked = previous; return; }
                await ApplyMods();
            };
            var remove = ModAction("Remove", () => RemoveMod(mod), built);
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto,Auto"), ColumnSpacing = 12 };
            row.Children.Add(summary);
            Grid.SetColumn(toggle, 1);
            row.Children.Add(toggle);
            Grid.SetColumn(remove, 2);
            row.Children.Add(remove);
            modRows.Children.Add(Card(row));
        }

        string[] sizeLabels = ModSizeChoices.Select(size => size == 0 ? "No size limit" : $"{size} MiB").ToArray();
        var sizeFilter = ChoiceBox(sizeLabels, modMaxSizeMiB == 0 ? sizeLabels[0] : $"{modMaxSizeMiB} MiB");
        sizeFilter.IsEnabled = built && !busy && !modsBusy;
        sizeFilter.SelectionChanged += async (_, _) =>
        {
            int previous = modMaxSizeMiB;
            modMaxSizeMiB = ModSizeChoices[Math.Clamp(sizeFilter.SelectedIndex, 0, ModSizeChoices.Length - 1)];
            if (!SaveModFilters()) { modMaxSizeMiB = previous; RenderMods(); return; }
            await ApplyMods();
        };
        var bntxFilter = new CheckBox { Content = "Only .bntx texture replacements", IsChecked = modBntxOnly,
            IsEnabled = built && !busy && !modsBusy };
        StyleOption(bntxFilter);
        bntxFilter.IsCheckedChanged += async (_, _) =>
        {
            bool previous = modBntxOnly;
            modBntxOnly = bntxFilter.IsChecked == true;
            if (!SaveModFilters()) { modBntxOnly = previous; RenderMods(); return; }
            await ApplyMods();
        };

        List<Control> cards = [
            Card(Stack(Text("Installed mods", 18), Text("Enabled mods are used when the game reads a matching original file. Changes apply at the next game start.", 13, MutedText),
                actions, statusControl)),
            Card(Stack(Text("Mod list", 18), modRows)),
            Card(Stack(Text("Large-pack filters", 18),
                Text("Optional for large texture packs. Excluded files stay in their original mod folders; these filters do not change game memory limits.", 13, MutedText),
                Text("Maximum replacement file size", 12, MutedText), sizeFilter, bntxFilter)),
            Card(Stack(Text("Before you play", 18),
                Text("Mods are experimental and may cause crashes or unexpected behavior. Only supported file replacements are used; added files and code mods (exefs) are not supported. If a mod causes trouble, disable it and report which one you used.", 13, MutedText)))];
        if (ModPackCard(built) is { } packCard) cards.Insert(1, packCard);
        Page("Mods", "Your mods (experimental)", cards.ToArray());
    }

    // Shown only when there is a pack to choose, or pokinative.ini names one.
    Control? ModPackCard(bool built)
    {
        if (!built) return null;
        string? selected;
        (string Value, string Name)[] packs;
        try
        {
            selected = new Ini(GameIniFile).Get("mod_pack");
            packs = ModPacks.Choices(Path.GetDirectoryName(GameIniFile)!, selected);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ModMessage("Could not read the mod packs: " + e.Message, true);
            return null;
        }
        if (packs.Length == 1) return null;
        string current = ModPacks.Current(selected);
        var choice = ChoiceBox(packs.Select(pack => pack.Name));
        choice.SelectedIndex = Array.FindIndex(packs, pack => pack.Value == current);   // names may differ only in case
        choice.IsEnabled = !busy && !modsBusy;
        choice.SelectionChanged += (_, _) =>
        {
            if (choice.SelectedIndex < 0) return;
            try
            {
                var ini = new Ini(GameIniFile);
                ini.Set("compatibility", "mod_pack", packs[choice.SelectedIndex].Value);
                ini.Save();
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                ModMessage("Could not save the mod pack: " + e.Message, true);
            }
        };
        return Card(Stack(Text("Mod pack", 18), Text(ModPacks.Note, 13, MutedText), choice));
    }

    Button ModAction(string title, Func<Task> action, bool built, bool primary = false)
    {
        var button = Action(title, async () =>
        {
            try { await action(); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException
                or JsonException or InvalidOperationException or ArgumentException or NotSupportedException or Win32Exception)
            {
                ModMessage("Could not " + title.ToLowerInvariant() + ": " + e.Message, true);
                RenderMods();
            }
        }, primary);
        button.IsEnabled = built && !busy && !modsBusy;
        return button;
    }

    async Task AddModFolder()
    {
        var selected = await StorageProvider.OpenFolderPickerAsync(new()
            { Title = "Choose a mod folder (it holds a romfs folder)", AllowMultiple = false });
        string? path = selected.FirstOrDefault()?.Path.LocalPath;
        if (path != null) await AddMod(path);
    }

    async Task AddModZip()
    {
        var selected = await StorageProvider.OpenFilePickerAsync(new()
        {
            Title = "Choose a mod ZIP archive", AllowMultiple = false,
            FileTypeFilter = [new("Mod archive") { Patterns = ["*.zip"] }],
        });
        string? archive = selected.FirstOrDefault()?.Path.LocalPath;
        if (archive == null) return;
        string destination = Path.Combine(state.Target, "mods", Path.GetFileNameWithoutExtension(archive));
        if (Directory.Exists(destination)) throw new IOException("A mod with that archive name is already in the mods folder.");
        ZipFile.ExtractToDirectory(archive, destination);
        string[] inner = Directory.GetDirectories(destination);
        string modFolder = !Directory.Exists(Path.Combine(destination, "romfs")) && inner.Length == 1
            ? inner[0] : destination;
        await AddMod(modFolder);
    }

    Task OpenModsFolder()
    {
        string directory = Path.Combine(state.Target, "mods");
        Directory.CreateDirectory(directory);
        Install.Open(directory);
        return Task.CompletedTask;
    }

    async Task AddMod(string directory)
    {
        if (!Directory.EnumerateFiles(directory, "*", SearchOption.AllDirectories).Any())
            throw new InvalidDataException("That mod folder is empty.");
        string fullPath = Path.GetFullPath(directory);
        if (mods.Any(mod => string.Equals(Path.GetFullPath(mod.Path), fullPath, StringComparison.Ordinal)))
            throw new InvalidDataException("That mod is already in the list.");
        var added = new LinuxModEntry { Path = fullPath, Enabled = true };
        mods.Add(added);
        if (!SaveMods()) { mods.Remove(added); return; }
        await ApplyMods();
    }

    async Task RemoveMod(LinuxModEntry mod)
    {
        int index = mods.IndexOf(mod);
        if (index < 0) return;
        mods.RemoveAt(index);
        if (!SaveMods()) { mods.Insert(index, mod); return; }
        await ApplyMods();
    }

    bool SaveMods()
    {
        try
        {
            Directory.CreateDirectory(state.Target);
            string temporary = ModsFile + ".tmp";
            File.WriteAllText(temporary, JsonSerializer.Serialize(mods, ModJsonOptions));
            File.Move(temporary, ModsFile, true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ModMessage("Could not save the mod list: " + e.Message, true);
            return false;
        }
    }

    bool SaveModFilters()
    {
        if (!GameBuilt) return false;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(ModFiltersFile)!);
            string temporary = ModFiltersFile + ".tmp";
            var settings = new LinuxModFilterSettings { MaxSizeMiB = modMaxSizeMiB, BntxOnly = modBntxOnly };
            File.WriteAllText(temporary, JsonSerializer.Serialize(settings, ModJsonOptions));
            File.Move(temporary, ModFiltersFile, true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ModMessage("Could not save the mod filters: " + e.Message, true);
            return false;
        }
    }

    (string Name, string Version) ModInfo(string directory)
    {
        string name = Path.GetFileName(directory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar));
        string version = "";
        try
        {
            foreach (string line in File.ReadLines(Path.Combine(directory, "info.toml")))
            {
                string text = line.Trim();
                if (text.StartsWith("display_name=", StringComparison.Ordinal) || text.StartsWith("display_name =", StringComparison.Ordinal))
                    name = text[(text.IndexOf('=') + 1)..].Trim().Trim('"');
                else if (text.StartsWith("version=", StringComparison.Ordinal) || text.StartsWith("version =", StringComparison.Ordinal))
                    version = text[(text.IndexOf('=') + 1)..].Trim().Trim('"');
            }
        }
        catch (FileNotFoundException) { }
        catch (DirectoryNotFoundException) { }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            name = Path.GetFileName(directory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar));
            ModMessage("Could not read mod metadata: " + e.Message, true);
        }
        return (name, version);
    }

    void ModMessage(string text, bool error = false)
    {
        modStatusText = text;
        modStatusError = error;
        if (modStatusControl != null)
        {
            modStatusControl.Text = text;
            modStatusControl.Foreground = Brush.Parse(error ? "#FFFF806F" : MutedText);
        }
    }

    void ModProgress(string text) => ModMessage(text);

    async Task ApplyMods()
    {
        if (modsBusy) return;
        if (!GameBuilt) { ModMessage("Build the game first: mods belong to its installation folder.", true); RenderMods(); return; }
        modsBusy = true;
        RenderMods();
        try
        {
            string root = Path.GetFullPath(state.Target);
            string python = Install.Python(root);
            string tool = Path.Combine(root, "tools", "mod_files.py");
            if (!File.Exists(python) || !File.Exists(tool))
                throw new IOException("The mod tools are missing from the installation. Run Install / update / repair in Setup first.");

            foreach (var mod in mods.Where(mod => !mod.Analysed).ToArray())
            {
                ModProgress("Checking " + ModInfo(mod.Path).Name + " against your game …");
                ModRunResult result = await RunModFiles(python, root, [mod.Path], Path.Combine(root, "build", "mod_check.txt"));
                if (result.Mods.Count != 1) throw new IOException("The mod checker returned an unexpected result.");
                var analysis = result.Mods[0];
                (mod.Replaces, mod.Adds, mod.Unpacked, mod.Code, mod.Analysed) =
                    (analysis.Replaces, analysis.Adds, analysis.Unpacked, analysis.Code, true);
                if (analysis.Replaces == 0)
                    ModMessage(ModInfo(mod.Path).Name + ": none of its files matches your game (possibly another game or version).", true);
            }

            string[] enabled = mods.Where(mod => mod.Enabled && Directory.Exists(mod.Path)).Select(mod => mod.Path).ToArray();
            var ini = new Ini(GameIniFile);
            if (enabled.Length == 0)
            {
                ini.Set("mods", "mod_files", "0");
                ini.Save();
                ModMessage(mods.Count == 0 ? "" : "No mod is switched on: the game uses its own files.");
            }
            else
            {
                ModProgress("Preparing the selected mods for the game …");
                ModRunResult result = await RunModFiles(python, root, enabled, Path.Combine(root, "game", "mod_files.txt"),
                    modMaxSizeMiB, modBntxOnly);
                ini.Set("mods", "mod_files", "1");
                ini.Save();
                ModMessage($"{result.Listed:N0} replacement files selected from {enabled.Length} mod{(enabled.Length == 1 ? "" : "s")}; " +
                    $"{result.SizeSkipped:N0} over the size limit and {result.TypeSkipped:N0} non-BNTX excluded. Used at the next start.");
            }
            if (!SaveMods()) throw new IOException("Could not save the mod analysis results.");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException
            or JsonException or InvalidOperationException or ArgumentException or NotSupportedException or Win32Exception)
        {
            try
            {
                var ini = new Ini(GameIniFile);
                ini.Set("mods", "mod_files", "0");
                ini.Save();
            }
            catch (Exception disableError) when (disableError is IOException or UnauthorizedAccessException)
            {
                ModMessage("Could not apply the mods: " + e.Message + "; could not disable the mod list safely: " + disableError.Message, true);
            }
            if (!modStatusError || !modStatusText.Contains("could not disable the mod list safely", StringComparison.Ordinal))
                ModMessage("Could not apply the mods: " + e.Message + ". The game will use its own files if the setting was saved.", true);
        }
        finally
        {
            modsBusy = false;
            RenderMods();
        }
    }

    sealed record ModFileResult(int Replaces, int Adds, int Unpacked, bool Code);
    sealed record ModRunResult(List<ModFileResult> Mods, int Listed, int SizeSkipped, int TypeSkipped);

    static async Task<ModRunResult> RunModFiles(string python, string root, string[] directories, string output,
        int maxSizeMiB = 0, bool bntxOnly = false)
    {
        var start = new System.Diagnostics.ProcessStartInfo(python)
        {
            WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
        };
        start.ArgumentList.Add(Path.Combine(root, "tools", "mod_files.py"));
        foreach (string directory in directories) start.ArgumentList.Add(directory);
        start.ArgumentList.Add("--out");
        start.ArgumentList.Add(output);
        start.ArgumentList.Add("--quiet-files");
        if (maxSizeMiB > 0)
        {
            start.ArgumentList.Add("--max-size-mib");
            start.ArgumentList.Add(maxSizeMiB.ToString(System.Globalization.CultureInfo.InvariantCulture));
        }
        if (bntxOnly) start.ArgumentList.Add("--bntx-only");
        using var process = System.Diagnostics.Process.Start(start) ?? throw new IOException("Could not start the mod checker.");
        Task<string> stdout = process.StandardOutput.ReadToEndAsync();
        Task<string> stderr = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        string outputText = await stdout, errorText = await stderr;
        File.AppendAllText(Path.Combine(root, "launcher-linux.log"),
            $"=== mods {DateTime.Now:yyyy-MM-dd HH:mm:ss}{Environment.NewLine}{outputText}{errorText}{Environment.NewLine}");
        if (process.ExitCode != 0) throw new IOException($"The mod checker exited with code {process.ExitCode}. {errorText.Trim()}");
        string? summary = outputText.Split('\n').LastOrDefault(line => line.StartsWith("SUMMARY ", StringComparison.Ordinal));
        string? filter = outputText.Split('\n').LastOrDefault(line => line.StartsWith("FILTER ", StringComparison.Ordinal));
        if (summary == null || filter == null) throw new IOException("The mod checker did not return its summary.");
        try
        {
            using var modsJson = JsonDocument.Parse(summary[8..]);
            using var filterJson = JsonDocument.Parse(filter[7..]);
            var results = modsJson.RootElement.EnumerateArray().Select(mod => new ModFileResult(
                mod.GetProperty("replaces").GetInt32(), mod.GetProperty("adds").GetInt32(),
                mod.GetProperty("unpacked").GetInt32(), mod.GetProperty("code").GetBoolean())).ToList();
            JsonElement totals = filterJson.RootElement;
            return new ModRunResult(results, totals.GetProperty("listed").GetInt32(),
                totals.GetProperty("size_skipped").GetInt32(), totals.GetProperty("type_skipped").GetInt32());
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException)
        {
            throw new IOException("The mod checker returned an invalid summary.", e);
        }
    }
}
