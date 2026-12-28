using System.Text.RegularExpressions;

// Mod packs are the folders build/game/mods/<name> (tools/mod_plugin.py, or a converter). The game loads one when
// pokinative.ini says mod_pack = <name> (runtime/romfs.c), the same as starting it with --mod <name>.
static class ModPacks
{
    public const string None = "off";
    public const string Note = "Packs installed in build/game/mods, for example by tools/mod_plugin.py or a mod converter. " +
        "A pack keeps its own saves, so it starts without your normal save. Choose None to return to it.";

    // None, the installed packs, and the one pokinative.ini names when its folder is gone (the game would not start).
    public static (string Value, string Name)[] Choices(string gameDir, string? selected)
    {
        var choices = new List<(string Value, string Name)> { (None, "None") };
        string mods = Path.Combine(gameDir, "mods");
        if (Directory.Exists(mods))
            choices.AddRange(Directory.GetDirectories(mods).Select(d => Path.GetFileName(d)).Where(IsName)
                .OrderBy(n => n, StringComparer.OrdinalIgnoreCase).Select(n => (n, n)));
        string current = Current(selected);
        var folderCase = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        if (!choices.Any(c => c.Value.Equals(current, folderCase))) choices.Add((current, current + " (folder missing)"));
        return choices.ToArray();
    }

    // The game reads an empty value, "0" and "off" as no pack.
    public static string Current(string? selected) => string.IsNullOrEmpty(selected) || selected == "0" ? None : selected;

    // The folder names the game accepts.
    static bool IsName(string name) => name != None && name != "0" && Regex.IsMatch(name, @"\A[A-Za-z0-9_-]{1,64}\z");
}
