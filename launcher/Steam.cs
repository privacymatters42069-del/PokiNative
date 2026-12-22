using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.Reflection;
using System.Text;
using Microsoft.Win32;

// The Windows counterpart of launcher-linux/Steam.cs: a Steam library does not fill in a non-Steam shortcut's
// game page, because Steam has no per-game database entry for it. Its game page stays black unless the artwork
// files exist under userdata/<account>/config/grid, named after the shortcut's id. This adds the shortcut to
// shortcuts.vdf when it is missing, and writes the grid artwork from the launcher's edition assets.

namespace PokiNativeLauncher;

static class Steam
{
    // One call for the launcher's Steam button: reports what was found and written. Uses the edition of the
    // game in the target folder, so the artwork follows the selected game edition.
    public static string Setup(string target, Func<bool> scarlet)
    {
        if (Process.GetProcessesByName("steam").Any() ||
            Process.GetProcessesByName("steamwebhelper").Any())
            return "Steam is running. Close Steam (Steam menu \u2192 Exit) and try again, " +
                   "so Steam does not overwrite the shortcut list with its in-memory copy on shutdown.";
        List<string> roots = SteamRoots();
        if (roots.Count == 0)
            return "No Steam installation was found. Looked in the registry (HKCU\\Software\\Valve\\Steam) " +
                   "and in Program Files. Add the launcher as a non-Steam game in Steam first, or report " +
                   "this if Steam is installed somewhere else.";
        target = string.IsNullOrWhiteSpace(target) ? "" : Path.TrimEndingDirectorySeparator(Path.GetFullPath(target));
        string installed = Path.Combine(target, "PokiNative-Launcher.exe");
        string launcherExe = target != "" && File.Exists(installed) ? installed : Application.ExecutablePath;
        List<string> lines = [];
        foreach (string root in roots)
            lines.Add(Apply(root, launcherExe, target, scarlet));
        lines.Add("Restart Steam. The library game page then shows the PokiNative artwork (" +
                  "portrait capsule, wide banner, hero background, logo, and icon).");
        return string.Join(Environment.NewLine, lines);
    }

    // Everything one Steam installation needs, in one pass. Reads shortcuts.vdf, finds or adds the launcher's
    // shortcut, writes grid artwork, and returns a one-line report for the profile it touched.
    static string Apply(string steamRoot, string launcherExe, string target, Func<bool> scarlet)
    {
        string userData = Path.Combine(steamRoot, "userdata");
        if (!Directory.Exists(userData)) return Path.GetFileName(steamRoot) + ": no Steam user profiles.";
        // userdata/0 is Steam's accountless local cache (a pending-login or anonymous slot), not a player
        // account: Steam never renders its library artwork. Steam ROM Manager skips that id for the same reason.
        List<string> profiles = [.. Directory.GetDirectories(userData)
            .Where(profile => Directory.Exists(Path.Combine(profile, "config")) &&
                Path.GetFileName(profile) != "0")];
        if (profiles.Count == 0) return Path.GetFileName(steamRoot) + ": no Steam user profiles.";
        List<string> lines = [];
        foreach (string profile in profiles)
            lines.Add(ApplyProfile(Path.GetFileName(profile), Path.Combine(profile, "config"),
                launcherExe, target, scarlet));
        return string.Join(Environment.NewLine, lines);
    }

    // The Steam installations a Windows player has: the registry path Steam itself writes (HKCU\Software\Valve\Steam,
    // SteamPath, often with forward slashes), plus the default Program Files locations when the key is absent.
    // Candidates without a userdata folder drop out; the rest deduplicate by their normalized full path.
    static List<string> SteamRoots()
    {
        List<string> candidates = [];
        try
        {
            using RegistryKey? key = Registry.CurrentUser.OpenSubKey("Software\\Valve\\Steam");
            if (key?.GetValue("SteamPath") is string registered && registered.Trim() != "")
                candidates.Add(registered.Trim());
        }
        catch (IOException) { /* an unreadable registry is not an error; the defaults below still apply */ }
        candidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), "Steam"));
        candidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Steam"));
        HashSet<string> seen = new(StringComparer.OrdinalIgnoreCase);
        List<string> roots = [];
        foreach (string candidate in candidates)
        {
            if (!Directory.Exists(Path.Combine(candidate, "userdata"))) continue;
            if (!seen.Add(Path.GetFullPath(candidate))) continue;
            roots.Add(Path.GetFullPath(candidate));
        }
        return roots;
    }

    static string ApplyProfile(string profileName, string configDir, string launcherExe, string target, Func<bool> scarlet)
    {
        string shortcutsPath = Path.Combine(configDir, "shortcuts.vdf");
        VdfMap root = File.Exists(shortcutsPath) ? ParseVdf(File.ReadAllBytes(shortcutsPath), shortcutsPath) : [];
        VdfMap shortcuts = root.Find("shortcuts") as VdfMap ?? [];
        bool shortcutsAdded = root.Find("shortcuts") == null;
        if (shortcutsAdded) root.Set("shortcuts", shortcuts);
        string launcherDir = Path.GetDirectoryName(launcherExe) ?? "";
        bool directReady = target != "" && File.Exists(Builder.Exe(target));
        List<(string Name, string Options)> wanted = [("PokiNative Launcher", "")];
        if (directReady) wanted.Add(("PokiNative (Direct)", $"--play --target \"{target}\""));
        List<string> lines = [];
        bool changed = false;
        string gridDir = Path.Combine(configDir, "grid");
        List<VdfMap> existing = [.. shortcuts.Select(pair => pair.Value).OfType<VdfMap>()];
        foreach (var want in wanted)
        {
            VdfMap? entry = existing.FirstOrDefault(candidate =>
                string.Equals(candidate.Find("appname") as string, want.Name, StringComparison.OrdinalIgnoreCase));
            if (entry == null && want.Name == "PokiNative Launcher")
                entry = existing.FirstOrDefault(candidate =>
                    string.Equals(candidate.Find("appname") as string, "PokiNative", StringComparison.OrdinalIgnoreCase) &&
                    (candidate.Find("exe") as string ?? "").Contains("pokinative", StringComparison.OrdinalIgnoreCase));
            string exe, name;
            if (entry != null)
            {
                exe = entry.Find("exe") as string ?? "";
                name = entry.Find("appname") as string ?? want.Name;
            }
            else
            {
                exe = "\"" + launcherExe + "\"";
                name = want.Name;
            }
            // The grid file name is Steam's id of this shortcut. The appid field is the authority when Steam wrote
            // one (a renamed or tool-made entry's exe and name need not reproduce it); without the field the id is
            // the CRC-32 of the exe string (with its quotes) followed by the display name.
            uint gridId = entry != null && entry.Find("appid") is VdfNumber stored
                ? unchecked((uint)(int)stored.Value)
                : ShortcutId(exe, name);
            string id = gridId.ToString(CultureInfo.InvariantCulture);
            string iconPath = Path.Combine(gridDir, id + "_icon.png");
            string status;
            if (entry == null)
            {
                string startDir = Path.GetDirectoryName(launcherExe) ?? launcherExe;
                entry = [];
                // Steam writes the signed form of the shortcut id first in every entry it creates itself.
                entry.Set("appid", new VdfNumber(0x02, unchecked((int)gridId)));
                entry.Set("AppName", name);
                entry.Set("exe", exe);
                entry.Set("StartDir", "\"" + startDir + "\"");
                entry.Set("icon", iconPath);
                entry.Set("ShortcutPath", "");
                entry.Set("LaunchOptions", want.Options);
                entry.Set("IsHidden", new VdfNumber(0x02, 0));
                entry.Set("AllowDesktopConfig", new VdfNumber(0x02, 1));
                entry.Set("OpenVR", new VdfNumber(0x02, 0));
                entry.Set("tags", new VdfMap());
                int index = shortcuts.Count;
                while (shortcuts.Find(index.ToString(CultureInfo.InvariantCulture)) != null) index++;
                shortcuts.Set(index.ToString(CultureInfo.InvariantCulture), entry);
                status = $"shortcut \"{name}\" added";
                changed = true;
            }
            else
            {
                string current = entry.Find("icon") as string ?? "";
                status = $"existing shortcut \"{name}\" kept";
                if (current.Length == 0 || current == $"\"{iconPath}\"" ||
                    current == $"\"{Path.Combine(launcherDir, "shortcut-scarlet.ico")}\"" ||
                    current == $"\"{Path.Combine(launcherDir, "shortcut-violet.ico")}\"")
                {
                    entry.Set("icon", iconPath);
                    status += ", icon path repaired";
                    changed = true;
                }
            }
            string written = WriteArtwork(gridDir, id, scarlet);
            lines.Add($"Steam profile {profileName}: {status}, artwork written: {written}.");
        }
        if (changed)
        {
            if (File.Exists(shortcutsPath)) File.Copy(shortcutsPath, shortcutsPath + ".pokinative-backup", true);
            WriteVdfFile(Path.GetDirectoryName(shortcutsPath)!, Path.GetFileName(shortcutsPath),
                SerializeVdf(root));
        }
        return string.Join(Environment.NewLine, lines);
    }

    // Steam's shorthand for the grid files belonging to one shortcut: CRC-32 of the exe (including its
    // surrounding quotes) followed by the display name, with the top bit forced on.
    public static uint ShortcutId(string exe, string appName)
    {
        uint crc = 0xFFFFFFFF;
        foreach (byte b in Encoding.UTF8.GetBytes(exe + appName))
        {
            crc ^= b;
            for (int bit = 0; bit < 8; bit++) crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
        return ~crc | 0x80000000u;
    }

    // The five Steam library images a non-Steam shortcut can have, in Steam's grid naming: "<id>p.png" is the
    // portrait capsule, "<id>.png" the wide banner (the bare id is the banner and the "p" suffix the portrait,
    // so the two must not swap), "<id>_hero.png" the hero background, and "<id>_logo.png" the logo overlay.
    // The icon lives beside them as "<id>_icon.png", matching the shortcut's "icon" field, so the path in
    // shortcuts.vdf survives the launcher executable moving.
    static string WriteArtwork(string gridDir, string id, Func<bool> scarlet)
    {
        Directory.CreateDirectory(gridDir);
        bool isScarlet = scarlet();
        string edition = isScarlet ? "scarlet" : "violet";
        using Bitmap banner = LoadAsset("banner-" + edition + ".jpg");
        // Keep the off-center mascot in frame at all three aspect ratios.
        (double focalX, double focalY) = isScarlet ? (0.72, 0.4) : (0.28, 0.3);
        RenderCrop(banner, 600, 900, Path.Combine(gridDir, id + "p.png"), focalX, focalY);
        RenderCrop(banner, 1920, 620, Path.Combine(gridDir, id + "_hero.png"), focalX, focalY);
        RenderCrop(banner, 920, 430, Path.Combine(gridDir, id + ".png"), focalX, focalY);
        CopyAsset("logo-" + edition + ".png", Path.Combine(gridDir, id + "_logo.png"));
        // Steam keeps a library logo blank until the grid's "<id>.json" names where to pin it; Steam itself
        // writes that file only from its own set-artwork dialog, so a freshly written logo otherwise never
        // shows. BottomLeft at half size is what Steam's dialog produces, and an existing file is the
        // player's own choice and stays.
        string logoPosition = Path.Combine(gridDir, id + ".json");
        if (!File.Exists(logoPosition))
            File.WriteAllText(logoPosition,
                "{\n\t\"nVersion\": 1,\n\t\"logoPosition\": {\n\t\t\"pinnedPosition\": \"BottomLeft\"," +
                "\n\t\t\"nWidthPct\": 50,\n\t\t\"nHeightPct\": 50,\n\t\t\"nVersion\": 1\n\t}\n}\n");
        string icon = Path.Combine(gridDir, id + "_icon.png");
        if (!File.Exists(icon)) CopyAsset("icon-" + edition + ".png", icon);
        return "portrait capsule 600x900, banner 920x430, hero 1920x620, logo, and icon";
    }

    // A GDI+ render: draw the source scaled so the whole target is covered (Steam crops in a pan-and-zoom
    // dialog too), cutting the overflow away around the focal point instead of the middle, and save a png of
    // exactly w x h pixels.
    static void RenderCrop(Image source, int width, int height, string path, double focalX, double focalY)
    {
        using var target = new Bitmap(width, height);
        using (Graphics graphics = Graphics.FromImage(target))
        {
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.PixelOffsetMode = PixelOffsetMode.HighQuality;
            double scale = Math.Max(width / (double)source.Width, height / (double)source.Height);
            double visibleWidth = width / scale, visibleHeight = height / scale;
            var visible = new RectangleF(
                (float)Math.Clamp(focalX * source.Width - visibleWidth / 2, 0, source.Width - visibleWidth),
                (float)Math.Clamp(focalY * source.Height - visibleHeight / 2, 0, source.Height - visibleHeight),
                (float)visibleWidth, (float)visibleHeight);
            graphics.DrawImage(source, new RectangleF(0, 0, width, height), visible, GraphicsUnit.Pixel);
        }
        target.Save(path, ImageFormat.Png);
    }

    static Bitmap LoadAsset(string name)
    {
        Stream? resource = AssetStream(name);
        return resource == null ? throw new IOException("The launcher is missing its " + name + " artwork asset.")
                                : new Bitmap(resource);
    }

    static void CopyAsset(string name, string path)
    {
        using Stream source = AssetStream(name)
            ?? throw new IOException("The launcher is missing its " + name + " artwork asset.");
        using FileStream target = File.Create(path);
        source.CopyTo(target);
    }

    static Stream? AssetStream(string name) =>
        Assembly.GetExecutingAssembly().GetManifestResourceStream(name);

    // Valves binary VDF ("KeyValues") of shortcuts.vdf: a map is a type byte (0x00) + key + 0x00, its entries,
    // and 0x08. Entries are 0x01 + key + 0x00 + value + 0x00 for strings, or a numeric type + key + 0x00 +
    // raw bytes. Keys of repeated sub-maps are their decimal indices ("0", "1", ...).
    static void WriteVdfFile(string directory, string name, byte[] content)
    {
        Directory.CreateDirectory(directory);
        string temporary = Path.Combine(directory, "." + name + ".tmp");
        File.WriteAllBytes(temporary, content);
        File.Move(temporary, Path.Combine(directory, name), true);
    }

    // Byte-compatible with the Linux launcher's parser, which the self-check pins against Python's vdf library
    // (the format Steam itself reads and writes); this copy must stay identical to launcher-linux/Steam.cs.
    internal static VdfMap ParseVdf(byte[] data, string origin)
    {
        int end = 0;
        VdfMap map = ParseVdfMap(data, ref end, origin);
        if (end != data.Length || map.Find("shortcuts") is not VdfMap ||
            !data.AsSpan().SequenceEqual(SerializeVdf(map)))
            throw new IOException(origin + ": cannot safely rewrite this shortcut file.");
        return map;
    }

    internal static VdfMap ParseVdfMap(byte[] data, ref int end, string origin)
    {
        VdfMap map = [];
        while (end < data.Length && data[end] != 0x08)
        {
            byte type = data[end++];
            string key = ReadCString(data, ref end, origin);
            switch (type)
            {
                case 0x00:
                    map.Set(key, ParseVdfMap(data, ref end, origin));
                    break;
                case 0x01:
                    map.Set(key, ReadCString(data, ref end, origin));
                    break;
                case 0x02 or 0x04 or 0x06:
                    map.Set(key, new VdfNumber(type, ReadVdfInt32(data, ref end, origin)));
                    break;
                case 0x03:
                    map.Set(key, ReadVdfFloat32(data, ref end, origin));
                    break;
                case 0x07 or 0x0A:
                    map.Set(key, new VdfNumber(type, ReadVdfInt64(data, ref end, origin)));
                    break;
                default:
                    throw new IOException(origin + ": unhandled value type 0x" + type.ToString("X2", CultureInfo.InvariantCulture) + " at " + (end - 1));
            }
        }
        if (end == data.Length) throw new IOException(origin + ": incomplete shortcut file.");
        end++;
        return map;
    }

    static string ReadCString(byte[] data, ref int end, string origin)
    {
        int start = end;
        while (end < data.Length && data[end] != 0) end++;
        if (end == data.Length) throw new IOException(origin + ": unterminated string at " + start);
        string text = Encoding.UTF8.GetString(data, start, end - start);
        end++;
        return text;
    }

    static long ReadVdfInt32(byte[] data, ref int end, string origin)
    {
        if (end + 4 > data.Length) throw new IOException(origin + ": truncated 32-bit value at " + end);
        long value = BitConverter.ToInt32(data, end);
        end += 4;
        return value;
    }

    static long ReadVdfInt64(byte[] data, ref int end, string origin)
    {
        if (end + 8 > data.Length) throw new IOException(origin + ": truncated 64-bit value at " + end);
        long value = BitConverter.ToInt64(data, end);
        end += 8;
        return value;
    }

    static float ReadVdfFloat32(byte[] data, ref int end, string origin)
    {
        if (end + 4 > data.Length) throw new IOException(origin + ": truncated floating value at " + end);
        float value = BitConverter.ToSingle(data, end);
        end += 4;
        return value;
    }

    internal static byte[] SerializeVdf(VdfMap map)
    {
        List<byte> data = [];
        WriteVdfMap(map, data);
        data.Add(0x08);   // the closing byte of the root map every shortcuts.vdf ends with
        return [.. data];
    }

    static void WriteVdfMap(VdfMap map, List<byte> data)
    {
        foreach (KeyValuePair<string, object> pair in map)
        {
            switch (pair.Value)
            {
                case string text:
                    data.Add(0x01);
                    WriteCString(pair.Key, data);
                    WriteCString(text, data);
                    break;
                case VdfMap child:
                    data.Add(0x00);
                    WriteCString(pair.Key, data);
                    WriteVdfMap(child, data);
                    data.Add(0x08);
                    break;
                case VdfNumber number:
                    data.Add(number.Type);
                    WriteCString(pair.Key, data);
                    if (number.Type is 0x02 or 0x04 or 0x06) data.AddRange(BitConverter.GetBytes((int)number.Value));
                    else data.AddRange(BitConverter.GetBytes(number.Value));
                    break;
                case float value:
                    data.Add(0x03);
                    WriteCString(pair.Key, data);
                    data.AddRange(BitConverter.GetBytes(value));
                    break;
                default:
                    throw new IOException("cannot write value " + pair.Value);
            }
        }
    }

    static void WriteCString(string text, List<byte> data)
    {
        data.AddRange(Encoding.UTF8.GetBytes(text));
        data.Add(0);
    }
}

// A shortcuts.vdf map keeps its pairs in file order, so a rewritten file mirrors Steam's own layout. Keys are
// matched case-insensitively, because Steam rewrites the file with its own key casing between runs; a kept
// entry's existing casing wins over what we write, so a rewritten file stays as Steam wrote it.
sealed class VdfMap : List<KeyValuePair<string, object>>
{
    public object? Find(string key) =>
        this.FirstOrDefault(pair => string.Equals(pair.Key, key, StringComparison.OrdinalIgnoreCase)).Value;
    public VdfMap Set(string key, object value)
    {
        int index = FindIndex(pair => string.Equals(pair.Key, key, StringComparison.OrdinalIgnoreCase));
        if (index >= 0) this[index] = new KeyValuePair<string, object>(this[index].Key, value);
        else Add(new KeyValuePair<string, object>(key, value));
        return this;
    }
}

// Binary VDF has several numeric encodings that all carry 4 or 8 raw bytes; the type byte tells the width.
sealed record VdfNumber(byte Type, long Value);
