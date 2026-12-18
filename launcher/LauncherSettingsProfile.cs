using System.Security.Cryptography;
using System.Text;

namespace PokiNativeLauncher;

internal sealed class LauncherSettingsProfile
{
    const string Shared = "shared";
    const string Fresh = "fresh";
    const string Local = "local";

    readonly string legacyFile;
    readonly string sidecarFile;
    readonly string fallbackDirectory;
    readonly string selectionFile;

    LauncherSettingsProfile(string legacyFile, string sidecarFile, string fallbackDirectory, string selectionFile)
    {
        this.legacyFile = legacyFile;
        this.sidecarFile = sidecarFile;
        this.fallbackDirectory = fallbackDirectory;
        this.selectionFile = selectionFile;
    }

    public string LegacyFile => legacyFile;
    public string LocalSettingsFile => !File.Exists(sidecarFile) && File.Exists(FallbackSettingsFile)
        ? FallbackSettingsFile : WritableLocalFile();
    public bool NeedsChoice => !File.Exists(selectionFile) && !File.Exists(sidecarFile) &&
        !File.Exists(FallbackSettingsFile) && File.Exists(legacyFile);
    public bool IsFreshSelected => ReadSelection() == Fresh;
    string FallbackSettingsFile => Path.Combine(fallbackDirectory, "launcher.json");

    public static LauncherSettingsProfile Create(string launcherPath, string settingsDirectory)
    {
        string fullPath = Path.GetFullPath(launcherPath);
        string fullSettingsDirectory = Path.GetFullPath(settingsDirectory);
        string launcherDirectory = Path.GetDirectoryName(fullPath) ?? AppContext.BaseDirectory;
        string key = InstanceId(fullPath);
        string profileDirectory = Path.Combine(fullSettingsDirectory, "instances", key);
        return new LauncherSettingsProfile(
            Path.Combine(fullSettingsDirectory, "launcher.json"),
            Path.Combine(launcherDirectory, "launcher.json"),
            profileDirectory,
            Path.Combine(profileDirectory, "settings-source"));
    }

    public static string InstanceId(string path)
    {
        string normalized = Path.GetFullPath(path);
        if (OperatingSystem.IsWindows()) normalized = normalized.ToUpperInvariant();
        return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(normalized))).ToLowerInvariant()[..20];
    }

    public string Select(bool useLegacy)
    {
        WriteSelection(useLegacy ? Shared : Fresh);
        return useLegacy ? legacyFile : WritableLocalFile();
    }

    public string Resolve()
    {
        string? selection = ReadSelection();
        if (selection == Shared) return legacyFile;
        if (selection == Fresh || selection == Local) return WritableLocalFile();
        if (selection != null) throw new InvalidDataException("The saved launcher settings choice is invalid.");

        if (File.Exists(sidecarFile) || File.Exists(FallbackSettingsFile))
        {
            WriteSelection(Local);
            return LocalSettingsFile;
        }
        return File.Exists(legacyFile) ? legacyFile : WritableLocalFile();
    }

    string WritableLocalFile()
    {
        string directory = Path.GetDirectoryName(sidecarFile)!;
        string probe = Path.Combine(directory, ".pokinative-settings-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(directory);
            using (new FileStream(probe, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose)) { }
            return sidecarFile;
        }
        catch (IOException)
        {
            return FallbackLocalFile();
        }
        catch (UnauthorizedAccessException)
        {
            return FallbackLocalFile();
        }
    }

    string FallbackLocalFile()
    {
        Directory.CreateDirectory(fallbackDirectory);
        string fallback = FallbackSettingsFile;
        if (File.Exists(sidecarFile) && !File.Exists(fallback)) File.Copy(sidecarFile, fallback);
        return fallback;
    }

    string? ReadSelection()
    {
        if (!File.Exists(selectionFile)) return null;
        string value = File.ReadAllText(selectionFile).Trim();
        if (value is Shared or Fresh or Local) return value;
        throw new InvalidDataException("The saved launcher settings choice is invalid.");
    }

    void WriteSelection(string value)
    {
        Directory.CreateDirectory(fallbackDirectory);
        string temporary = selectionFile + ".tmp";
        File.WriteAllText(temporary, value);
        File.Move(temporary, selectionFile, true);
    }
}
