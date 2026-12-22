using System.Diagnostics;
using System.IO.Compression;

namespace PokiNativeLauncher;

// The Saves page: the game's save data in the build's profile folder (runtime/fs_host.c):
//   <profile>/save/<uid>/          the committed save (files main, backup, poke_trade)
//   <profile>/save-tx/ready-<n>/   a finished commit the next start swaps in (newer than save/<uid>)
//   <profile>/save-backup/<time>/  the runtime's backups of earlier saves
// <profile> is build\profile, the path passed to the game at launch. Export writes the committed
// save into a .zip; Import (and Restore) first moves the current save into save-backup\<time>-launcher, never deletes it.
// Both refuse while the game runs.
partial class MainForm
{
    readonly Label saveWhere = Theme.Label("", 9.5f, muted: true), saveInfo = Theme.Label("", 11f, style: FontStyle.Bold),
                   saveNote = Theme.Label("", 9.5f, muted: true),
                   editorNote = Theme.Label("Close the game and export a backup before editing your save.", 9.5f, muted: true);
    readonly Button exportSave = Theme.Button("Export save as ZIP", true, Theme.GlyphExport), importSave = Theme.Button("Import save from ZIP", glyph: Theme.GlyphImport),
                    openSaves = Theme.Button("Open save folder", glyph: Theme.GlyphFolder), openPkhex = Theme.Button("Open PKHeX"),
                    restoreBackup = Theme.Button("Restore", glyph: Theme.GlyphHistory);
    readonly ComboBox backups = Combo();

    Control SavesPage()
    {
        var page = new Surface { BackColor = Theme.Back };
        var current = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, FlowDirection = FlowDirection.TopDown, BackColor = Theme.Card, WrapContents = false };
        var title = Theme.Label("Import and export", 16f, style: FontStyle.Bold);
        saveInfo.Margin = new Padding(0, 6, 0, 2);
        saveWhere.MaximumSize = new Size(700, 0);
        current.Controls.AddRange(new Control[] { title, saveInfo, saveWhere });
        var actions = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, FlowDirection = FlowDirection.TopDown, WrapContents = false, BackColor = Theme.Card };
        exportSave.Margin = importSave.Margin = new Padding(0, 0, 0, 8);
        actions.Controls.AddRange(new Control[] { exportSave, importSave, openSaves });

        var editorTitle = Theme.Label("Save editor", 16f, style: FontStyle.Bold);
        var editorActions = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Card };
        editorActions.Controls.Add(openPkhex);
        editorNote.MaximumSize = new Size(700, 0);

        var restore = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Card, WrapContents = false };
        backups.Width = 360;
        backups.Margin = new Padding(0, 4, 10, 0);
        restore.Controls.AddRange(new Control[] { backups, restoreBackup });
        var backupTitle = Theme.Label("BACKUPS", 8.5f, muted: true, style: FontStyle.Bold);
        var backupText = Theme.Label("PokiNative keeps your last saves. Restoring one keeps the current save as a backup too.", 9.5f, muted: true);
        backupText.Margin = new Padding(0, 4, 0, 8);
        saveNote.MaximumSize = new Size(700, 0);

        foreach (var l in new[] { backupTitle, backupText, saveNote, editorTitle, editorNote }) l.Dock = DockStyle.Top;   // CardOf stacks docked rows
        page.Controls.Add(CardOf(backupTitle, backupText, restore));
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(editorTitle, Spacer(8, Theme.Card), editorNote, Spacer(12, Theme.Card), editorActions));
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(current, Spacer(14, Theme.Card), actions, Spacer(8, Theme.Card), saveNote));
        page.Controls.Add(Header("Saves", "Your progress, kept in the game's folder. Back it up, move it to another PC or bring one back."));
        foreach (Control c in new Control[] { current, actions, editorActions, restore }) c.BackColor = Theme.Card;

        exportSave.Click += (_, _) => ExportSave();
        importSave.Click += (_, _) => ImportSave();
        openSaves.Click += (_, _) =>
        {
            string? dir = SaveDir() ?? ProfileDir();
            if (dir != null && Directory.Exists(dir)) Process.Start(new ProcessStartInfo(dir) { UseShellExecute = true });
        };
        openPkhex.Click += (_, _) => OpenPkhex();
        restoreBackup.Click += (_, _) => RestoreBackup();
        return page;
    }

    string? ProfileDir()
    {
        if (targetBox.Text == "") return null;
        return Path.Combine(Builder.Root(targetBox.Text), "build", "profile");
    }

    // save\<uid>: the existing folder, else the name the runtime gives it (account.uid's 16 bytes, reversed, in hex)
    string? SaveDir()
    {
        string? profile = ProfileDir();
        if (profile == null) return null;
        string saves = Path.Combine(profile, "save");
        if (Directory.Exists(saves))
        {
            var dirs = Directory.GetDirectories(saves);
            if (dirs.Length > 0) return dirs.OrderByDescending(Directory.GetLastWriteTime).First();
        }
        try
        {
            var uid = File.ReadAllBytes(Path.Combine(profile, "account.uid"));
            if (uid.Length == 16) return Path.Combine(saves, Convert.ToHexString(uid.Reverse().ToArray()).ToLowerInvariant());
        }
        catch { }
        return null;
    }

    DateTime? NewestSave()
    {
        string? dir = SaveDir();
        string? main = dir != null ? Path.Combine(dir, "main") : null;
        return main != null && File.Exists(main) ? File.GetLastWriteTime(main) : null;
    }

    static bool GameRunning() => Process.GetProcessesByName("pokinative").Length > 0;

    void RefreshSaves()
    {
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        string? dir = SaveDir();
        var last = NewestSave();
        saveInfo.Text = !built ? "Build the game first" : last != null ? $"Saved {last.Value:dddd, d MMMM yyyy, HH:mm}" : "No save yet: start a new game first";
        saveWhere.Text = dir ?? "";
        exportSave.Enabled = built && last != null;
        importSave.Enabled = built;
        openSaves.Enabled = built && dir != null;
        backups.Items.Clear();
        string? profile = ProfileDir();
        string bdir = profile != null ? Path.Combine(profile, "save-backup") : "";
        if (built && Directory.Exists(bdir))
            foreach (var d in Directory.GetDirectories(bdir).Where(d => File.Exists(Path.Combine(d, "main"))).OrderByDescending(Path.GetFileName))
                backups.Items.Add(new BackupItem(d));
        if (backups.Items.Count > 0) backups.SelectedIndex = 0;
        backups.Enabled = restoreBackup.Enabled = built && backups.Items.Count > 0;
        bool pending = profile != null && Directory.Exists(Path.Combine(profile, "save-tx")) &&
                       Directory.GetDirectories(Path.Combine(profile, "save-tx"), "ready-*").Length > 0;
        if (saveNote.ForeColor != Theme.Error)
            saveNote.Text = pending ? "The game finished a save that it applies at its next start: start and close the game once before exporting."
                                    : "Close the game before you import or restore a save.";
    }

    record BackupItem(string Dir)
    {
        public override string ToString()
        {
            var t = File.GetLastWriteTime(Path.Combine(Dir, "main"));   // when the game wrote that save
            string name = Path.GetFileName(Dir);
            return $"{t:yyyy-MM-dd  HH:mm}" + (name.Contains("-launcher") ? "  (kept by the launcher)" : "");
        }
    }

    void SaveMessage(string text, bool error = false)
    {
        saveNote.ForeColor = error ? Theme.Error : Theme.Muted;
        saveNote.Text = text;
    }

    void OpenPkhex()
    {
        void EditorMessage(string text, bool error = false)
        {
            editorNote.ForeColor = error ? Theme.Error : Theme.Muted;
            editorNote.Text = text;
        }

        if (GameRunning()) { EditorMessage("Close the game before opening PKHeX.", true); return; }
        try
        {
            string? profile = ProfileDir();
            string? tx = profile != null ? Path.Combine(profile, "save-tx") : null;
            if (tx != null && Directory.Exists(tx) && Directory.GetDirectories(tx, "ready-*").Length > 0)
            {
                EditorMessage("A finished save is pending. Start and close the game once before editing.", true);
                return;
            }
            string exe = Path.Combine(AppContext.BaseDirectory, "PKHeX.exe");
            if (!File.Exists(exe))
            {
                EditorMessage("PKHeX.exe was not found beside the launcher.", true);
                return;
            }
            Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = AppContext.BaseDirectory, UseShellExecute = false });
            EditorMessage("PKHeX opened separately. Export a backup before editing and keep the game closed.");
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or IOException or UnauthorizedAccessException or InvalidOperationException)
        {
            EditorMessage("Could not open PKHeX: " + e.Message, true);
        }
    }

    void ExportSave()
    {
        string? dir = SaveDir();
        if (dir == null || !Directory.Exists(dir)) return;
        using var dlg = new SaveFileDialog
        {
            Filter = "Save archive|*.zip", FileName = $"PokiNative-save-{DateTime.Now:yyyy-MM-dd-HHmm}.zip",
            InitialDirectory = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),
        };
        if (dlg.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            if (File.Exists(dlg.FileName)) File.Delete(dlg.FileName);
            ZipFile.CreateFromDirectory(dir, dlg.FileName, CompressionLevel.Optimal, includeBaseDirectory: false);
            SaveMessage($"Exported to {dlg.FileName}.");
        }
        catch (Exception e) { SaveMessage("Could not export: " + e.Message, true); }
    }

    // The current save (and a finished commit not applied yet) into save-backup\<time>-launcher; returns false on failure.
    bool BackUpCurrent(string profile, string dir)
    {
        string dest = Path.Combine(profile, "save-backup", $"{DateTime.Now:yyyyMMdd-HHmmss}-launcher");
        Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
        if (Directory.Exists(dir)) Directory.Move(dir, dest);
        string tx = Path.Combine(profile, "save-tx");
        if (Directory.Exists(tx))
            foreach (var ready in Directory.GetDirectories(tx, "ready-*"))
                Directory.Move(ready, Path.Combine(dest + "-pending-" + Path.GetFileName(ready)));
        return true;
    }

    void ImportSave()
    {
        string? profile = ProfileDir();
        if (profile == null) return;
        if (GameRunning()) { SaveMessage("Close the game first.", true); return; }
        // The save folder is named after the game's account id, which only exists after the game ran once;
        // importing before that would place the save where the game never looks for it.
        string? dir = SaveDir();
        if (dir == null)
        {
            SaveMessage("No save folder yet. Start the game once (quitting right away is enough) so it creates its account folder, then import the save.", true);
            return;
        }
        using var dlg = new OpenFileDialog { Filter = "Save archive|*.zip" };
        if (dlg.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            using (var zip = ZipFile.OpenRead(dlg.FileName))
                if (!zip.Entries.Any(e => e.FullName.Equals("main", StringComparison.OrdinalIgnoreCase)))
                {
                    SaveMessage("This archive holds no save: a PokiNative save archive has the file \"main\" at its top level.", true);
                    return;
                }
            if (MessageBox.Show(this, "Replace your current save with this one? The current save is kept as a backup.", "Import save",
                    MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
                return;
            BackUpCurrent(profile, dir);
            Directory.CreateDirectory(dir);
            ZipFile.ExtractToDirectory(dlg.FileName, dir);
            SaveMessage("Imported. The game loads it at its next start.");
        }
        catch (Exception e) { SaveMessage("Could not import: " + e.Message, true); }
        RefreshSaves();
        RefreshHome();
    }

    void RestoreBackup()
    {
        string? profile = ProfileDir(), dir = SaveDir();
        if (profile == null || dir == null || backups.SelectedItem is not BackupItem b) return;
        if (GameRunning()) { SaveMessage("Close the game first.", true); return; }
        if (MessageBox.Show(this, $"Restore the save from {b}? The current save is kept as a backup.", "Restore save",
                MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            return;
        try
        {
            string src = b.Dir;
            BackUpCurrent(profile, dir);
            Directory.CreateDirectory(dir);
            foreach (var f in Directory.GetFiles(src)) File.Copy(f, Path.Combine(dir, Path.GetFileName(f)), true);
            SaveMessage("Restored. The game loads it at its next start.");
        }
        catch (Exception e) { SaveMessage("Could not restore: " + e.Message, true); }
        RefreshSaves();
        RefreshHome();
    }
}
