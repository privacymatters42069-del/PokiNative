using System.Diagnostics;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace PokiNativeLauncher;

// The launcher window: a sidebar (name, version, Setup / Settings / Update, Play) and one page at a time. The paths and
// the colour choice are remembered in this launcher's profile (paths only, never file contents).
partial class MainForm : Form
{
    // Setup
    readonly TextBox baseBox = Theme.TextBox(), updateBox = Theme.TextBox(), dlcBox = Theme.TextBox(),
                     keysBox = Theme.TextBox(), targetBox = Theme.TextBox(), firmwareBox = Theme.TextBox();
    readonly Button buildButton = Theme.Button("Build", true, Theme.GlyphBuild),
                    repairButton = Theme.Button("Repair", glyph: Theme.GlyphRepair),
                    cancelButton = Theme.Button("Cancel", glyph: Theme.GlyphStop),
                    cleanupButton = Theme.Button("Clean setup files", glyph: Theme.GlyphSetup),
                    steamButton = Theme.Button("Set up Steam shortcut and artwork", glyph: Theme.GlyphSetup),
                    playButton = Theme.Button("Play", true, Theme.GlyphPlay),
                    openGameFolder = Theme.Button("Open game folder", glyph: Theme.GlyphFolder);
    readonly Bar progress = new();
    readonly Label status = Theme.Label("Choose your files and a target folder, then press Build.", 9.5f, muted: true);
    readonly Label elapsedStatus = Theme.Label("", 9.5f, muted: true);
    readonly CheckBox details = new ChoiceBox { Text = "Show details", AutoSize = true, ForeColor = Theme.Muted, BackColor = Theme.Card };
    readonly TextBox log = new()
    {
        Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = false, Dock = DockStyle.Fill,
        Visible = false, BackColor = Theme.Card, ForeColor = Theme.Muted, BorderStyle = BorderStyle.None,
        Font = new Font("Cascadia Mono", 8.5f),
    };
    // Settings
    readonly CheckBox fullscreen = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, Text = "Start in fullscreen", BackColor = Theme.Card };
    readonly CheckBox hideGameConsole = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, Text = "Start game without a console window", BackColor = Theme.Card };
    readonly Label windowSizeNote = Theme.Label(
        "Window size applies in windowed mode. Choose 800 x 450 or 854 x 480 for a small window while keeping Render scale at 720p or higher; fullscreen uses the monitor.",
        9.5f, muted: true);
    readonly Label renderScaleNote = Theme.Label(
        "New game: keep 1920 x 1080 through character creation, then choose another Render scale and restart. Other sizes can misplace the preview and ID photo.",
        9.5f, muted: true);
    // submit_defer = 0: every GPU submission goes out at once. Players whose game crashed after the character creation
    // reported that TOTK_SUBMIT_DEFER=0 fixes it; far trees may flicker a little and the frame rate can drop.
    readonly CheckBox safeSubmit = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                           Text = "Compatibility mode (try it if the game crashes after the character creation)" };
    readonly CheckBox keepHotMemory = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                           Text = "Keep hot memory active (try if compatibility mode does not help)" };
    readonly CheckBox staticColor = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                           Text = "AMD black geometry workaround" };
    readonly CheckBox noExclusives = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                           Text = "No version exclusives (the other edition's wild Pokémon spawn here too)" };
    readonly CheckBox noTradeEvo = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                           Text = "No trade evolutions (they evolve on a level instead)" };
    readonly Label noTradeEvoNote = Theme.Label(
        "Items are held while leveling up by day. "
        + "Politoed and Slowking need Leader's Crest instead of King's Rock, Huntail Prism Scale, "
        + "Gorebyss Splash Plate. Onix, Scyther, Spritzee and Swirlix need no item.",
        9.5f, muted: true);
    // run_ahead holds up to N GPU submissions in flight where the game waits for the display each frame; replay_async
    // records the next frame's command buffers on a second thread (the game's Advanced tab changes both, too).
    readonly CheckBox replayAsync = new ChoiceBox { AutoSize = true, ForeColor = Theme.Text, BackColor = Theme.Card,
                                            Text = "Replay command buffers on a second thread" };
    readonly ComboBox windowSize = Combo(), renderScale = Combo(), fpsLimit = Combo(), present = Combo(), upscaler = Combo(), overlay = Combo(),
                      treeDetail = Combo(), treeView = Combo(), itemView = Combo(),
                      population = Combo(), terrainDetail = Combo(), clodDetail = Combo(), cliffDetail = Combo(), objectDetail = Combo(), objectView = Combo(), peopleView = Combo(), pokemonView = Combo(), peopleShown = Combo(), peopleDetail = Combo(), pokemonDetail = Combo(), ao = Combo(), indirectLight = Combo(), colour = Combo(), antiAliasing = Combo(), dlssModel = Combo(), frameGen = Combo(),
                      fsr3FrameGen = Combo(), gpu = Combo(), opMode = Combo(), shadowRes = Combo(), stutter = Combo(), runAhead = Combo(),
                      performancePreset = Combo();
    readonly Label gpuNote = Theme.Label("", 9.5f, muted: true);
    readonly Dictionary<Control, Label> rowLabels = new();
    readonly Button addStreamline = Theme.Button("Download NVIDIA FG files", glyph: Theme.GlyphSetup);
    readonly Label fgNote = Theme.Label("", 9.5f, muted: true);
    readonly Label fsr3FgNote = Theme.Label("", 9.5f, muted: true);
    readonly Label stutterNote = Theme.Label(
        "Timing changes that can smooth out hitches when the game streams in Pokémon and objects. Standard "
        + "starts the next frame earlier; Aggressive also lets threads share processor cores more freely than "
        + "the console. Aggressive is the default; switch to Off if anything looks wrong.", 9.5f, muted: true);
    readonly Label modelDetailNote = Theme.Label(
        "Minimum full-detail distance. An active LOD mod may already use a larger distance. This does not change spawning.",
        9.5f, muted: true);
    readonly Label peopleShownNote = Theme.Label(
        "How many static town people can have models at once. Higher counts may need more memory.",
        9.5f, muted: true);
    readonly Label lightingNote = Theme.Label(
        "Screen-space effects on the GPU. They can cost frame time; the game's memory pools stay unchanged.",
        9.5f, muted: true);
    readonly Label compatibilityNote = Theme.Label(
        "Keep hot memory active sets hot_cool = 0; turning it off restores 300. It may reduce performance over longer play.",
        9.5f, muted: true);
    readonly Label staticColorNote = Theme.Label(
        "Fixes the all black gemotery pass, where the player and terrain is all black for AMD GPU users. Experimental; may not work on every GPU.",
        9.5f, muted: true);
    readonly Label resizableBarNote = Theme.Label(
        "Resizable BAR can improve PokiNative performance on supported PCs. In your motherboard's UEFI/BIOS, enable "
        + "Above 4G Decoding and Re-Size BAR (sometimes Smart Access Memory), then restart. Use UEFI boot; "
        + "check NVIDIA Control Panel > System Information > Resizable BAR: Yes. Menu names vary by motherboard.",
        9.5f, muted: true);
    readonly Button addDlss = Theme.Button("Download DLSS from NVIDIA", glyph: Theme.GlyphSetup);
    readonly Label dlssNote = Theme.Label("", 9.5f, muted: true);
    readonly Label upscalerNote = Theme.Label("", 9.5f, muted: true);
    readonly TrackBar sharpness = new FocusSlider { Minimum = 0, Maximum = 100, TickFrequency = 10, Width = 280, BackColor = Theme.Card };
    readonly Label sharpnessValue = Theme.Label("80");
    readonly Label settingsNote = Theme.Label("", 9.5f, muted: true);
    readonly Button defaultSettings = Theme.Button("Default settings");
    readonly Button saveSettings = Theme.Button("Save settings", true, "");
    readonly Button applyPerformancePreset = Theme.Button("Apply preset");
    // Update
    readonly Label updateStatus = Theme.Label("", 10f);
    readonly Button checkUpdate = Theme.Button("Check for updates", true, Theme.GlyphUpdate),
                    installUpdate = Theme.Button("Download and install", glyph: Theme.GlyphSetup);
    readonly TextBox notes = new()
    {
        Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill, BackColor = Theme.Card,
        ForeColor = Theme.Text, BorderStyle = BorderStyle.None, Visible = false,
    };
    Updater.Release? release;

    readonly LogoMark sidebarLogo = new();
    readonly Label sidebarEdition = Theme.Label("", 10f, muted: true);
    readonly Surface content = new() { Dock = DockStyle.Fill, BackColor = Theme.Back, Glow = true };
    readonly Surface pageHost = new() { Dock = DockStyle.Fill, BackColor = Theme.Back, Glow = true };
    readonly Surface pageHeader = new() { Dock = DockStyle.Top, Height = 82, BackColor = Theme.Back, Glow = true };
    readonly Label pageCrumb = Theme.Label("", 9.5f, muted: true, style: FontStyle.Bold);
    readonly Dictionary<string, (NavButton Nav, Control Page)> pages = new();
    string currentPage = "";
    CancellationTokenSource? cancel;
    readonly bool updated;
    readonly Card cleanupCard = new Card { Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink };

    string settingsFile = "";
    bool freshSettingsProfile;
    static string LegacySettingsDirectory => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "PokiNative");

    // Values the game's PC settings use (runtime/cfg.c), with the names shown here.
    static readonly (string Value, string Name)[] Sizes =
        { ("800x450", "800 × 450"), ("854x480", "854 × 480"),
          ("1280x720", "1280 × 720"), ("1600x900", "1600 × 900"), ("1920x1080", "1920 × 1080"), ("2560x1440", "2560 × 1440"),
          ("3840x2160", "3840 × 2160"), ("2560x1080", "2560 × 1080 (21:9)"),
          ("3440x1440", "3440 × 1440 (21:9)"), ("5120x1440", "5120 × 1440 (32:9)"),
          ("960x720", "960 × 720 (4:3)"), ("1440x1080", "1440 × 1080 (4:3)"),
          ("1200x800", "1200 × 800 (3:2)"), ("1620x1080", "1620 × 1080 (3:2)"),
          ("1280x800", "1280 × 800 (16:10)"), ("1920x1200", "1920 × 1200 (16:10)"),
          ("720x1280", "720 × 1280 (9:16)"), ("1080x1920", "1080 × 1920 (9:16)") };
    // The game draws its 3D scene and UI at this size, then presents it in the separately chosen window size.
    // 1080p is the game's original mode; the other sizes use host-owned render targets without growing its GPU pool.
    static readonly (string Value, string Name)[] RenderScales =
        { ("800x450", "450p (800 × 450)"), ("854x480", "480p (854 × 480)"), ("1280x720", "720p (1280 × 720)"),
          ("1920x1080", "1080p (original)"), ("2560x1440", "1440p (2560 × 1440)"),
          ("3840x2160", "2160p / 4K (3840 × 2160)"),
          ("2560x1080", "21:9 (2560 × 1080, experimental)"),
          ("3440x1440", "21:9 (3440 × 1440, experimental)"),
          ("5120x1440", "32:9 (5120 × 1440, experimental)"),
          ("1440x1080", "4:3 (1440 × 1080, experimental)"),
          ("1620x1080", "3:2 (1620 × 1080, experimental)"),
          ("1280x800", "16:10 (1280 × 800, experimental)"),
          ("1920x1200", "16:10 (1920 × 1200, experimental)"),
          ("1080x1920", "9:16 (1080 × 1920, experimental)") };
    static readonly (string, string)[] Fps =
        { ("30", "30"), ("40", "40"), ("45", "45"), ("60", "60 (recommended)"), ("90", "90 (experimental)"),
          ("120", "120 (experimental)"), ("144", "144 (experimental)"), ("display", "Display refresh rate (experimental)") };
    static readonly (string, string)[] Presents =
        { ("mailbox", "Smooth, no tearing (mailbox)"), ("fifo", "V-Sync (fifo)"), ("immediate", "Off, lowest latency (immediate)") };
    // The picture's way to the window: FSR 1 or bilinear scaling of the game's 1080p image, or temporal upscaling to the
    // window size. DLSS turns DLAA on with it.
    static readonly (string, string)[] Upscalers =
        { ("fsr", "AMD FSR 1"), ("bilinear", "Bilinear"), ("dlss", "NVIDIA DLSS (to the window size)"),
          ("dlss4k", "NVIDIA DLSS 4K (supersampling)"), ("fsr2", "AMD FSR 2 (to window)"),
          ("fsr3", "AMD FSR 3.1.4 (experimental, to window)") };
    static readonly (string, string)[] AntiAliasings =
        { ("0", "Game's own"), ("1", "NVIDIA DLAA (RTX)"), ("2", "AMD FSR 2"),
          ("3", "AMD FSR 3.1.4 (game resolution, experimental)") };
    static readonly (string, string)[] FrameGens =
        { ("0", "Off"), ("2", "2x (RTX 40)"), ("3", "3x (RTX 50)"), ("4", "4x (RTX 50)") };
    static readonly (string, string)[] Fsr3FrameGens =
        { ("0", "Off"), ("1", "2x (AMD FSR 3)") };
    static readonly (string, string)[] GpuAuto = { ("", "Automatic (best card)") };
    // The console's own two output modes (runtime/ov_system.c): handheld renders at 1280x720, the console's own
    // lower-resolution mode, a real speed gain confirmed by the maintainer, no reverse engineering needed.
    static readonly (string, string)[] OperationModes =
        { ("docked", "Docked (1920x1080, full quality)"), ("handheld", "Handheld (1280x720, saves performance)") };
    // The generic TOTK_RENDER_SCALE percentage does not control Violet's own targets; RenderScales above selects
    // the actual output resolution through Violet's patch set.
    static readonly (string, string)[] DlssModels =
        { ("5", "CNN (steady, recommended)"), ("11", "Transformer (sharper, can smear)") };
    static readonly (string, string)[] Overlays = { ("off", "Off"), ("fps", "FPS only"), ("full", "Full") };
    static readonly (string, string)[] TerrainDetails =
        { ("1", "Original game"), ("1.5", "1.5x"), ("2", "2x (default)"), ("2.5", "2.5x"), ("3", "3x") };
    static readonly (string, string)[] TreeDetails =
        { ("1", "Original game"), ("1.5", "1.5x"), ("2", "2x"), ("2.5", "2.5x"), ("3", "3x (default)") };
    static readonly (string, string)[] ModelDetails =
        { ("1", "Original game (default)"), ("1.5", "1.5x"), ("2", "2x"), ("2.5", "2.5x"), ("3", "3x") };
    static readonly (string, string)[] ClodDetails =
        { ("1", "Original game"), ("1.25", "1.25x"), ("1.5", "1.5x (default)"), ("2", "2x"), ("3", "3x") };
    static readonly (string, string)[] PeopleViews =
        { ("48", "Game's own (48 m)"), ("70", "70 m"), ("100", "100 m") };
    static readonly (string, string)[] PokemonViews =
        { ("auto", "Automatic (40 m, 60 m from Switch 2 up)"), ("40", "40 m"), ("60", "60 m"), ("100", "100 m"), ("150", "150 m") };
    static readonly (string, string)[] ObjectViews =
        { ("1", "Larger objects earlier (default)"), ("2", "Even earlier"), ("0", "Original game") };
    static readonly (string, string)[] Populations =
        { ("0", "0 (testing)"), ("switch", "Switch (15, default)"), ("switch2", "Switch 2 (40)"), ("enhanced", "Enhanced (80)"),
          ("extreme", "Extreme (120, can lower the frame rate)") };
    static readonly (string, string)[] PeopleShown =
        { ("12", "Game's own (12)"), ("24", "24"), ("36", "36"), ("48", "48") };
    static readonly (string, string)[] PeopleDetails =
        { ("1", "Game's own (8 m)"), ("2", "16 m"), ("4", "32 m"), ("6", "48 m"),
          ("8", "64 m"), ("10", "80 m") };
    static readonly (string, string)[] PokemonDetails =
        { ("1", "Game's own (10 m)"), ("2", "20 m"), ("4", "40 m"), ("6", "60 m"),
          ("8", "80 m") };
    static readonly (string, string)[] LightingLevels =
        { ("0", "Off (default)"), ("1", "Low"), ("2", "Medium"), ("3", "High") };
    static readonly (string, string)[] Colours = { ("auto", "Automatic (from your game)"), ("violet", "Violet"), ("scarlet", "Scarlet") };
    // Two runtime switches behind one row (contributed in #49 and #53); aggressive is the default.
    // The launcher writes both for an explicit non-default choice. Power users can still set either in the ini.
    static readonly (string, string)[] Stutters =
        { ("off", "Off"), ("standard", "Standard (experimental)"),
          ("aggressive", "Aggressive (default)") };
    static readonly (string, string)[] RunAheads =
        { ("0", "Off (default)"), ("1", "1 submission in flight"), ("2", "2"), ("3", "3") };
    static readonly (string, string)[] ShadowReses =
        { ("0", "Original (1024×1024)"), ("2048", "x2 (2048×2048)"), ("3072", "x3 (3072×3072)"), ("4096", "x4 (4096×4096)"),
          ("off", "Disabled (no sun shadows)") };

    readonly string startTab;

    public MainForm(bool updated, string tab = "Setup")
    {
        this.updated = updated;
        startTab = tab;
        Text = "PokiNative Launcher";
        Font = new Font("Segoe UI", 10f);
        BackColor = Theme.Back;
        ForeColor = Theme.Text;
        MinimumSize = new Size(1000, 680);
        Size = new Size(1260, 840);
        DoubleBuffered = true;
        StartPosition = FormStartPosition.CenterScreen;
        try { Icon = Icon.ExtractAssociatedIcon(Environment.ProcessPath!); } catch { }

        pageCrumb.AutoSize = false;
        pageCrumb.Size = new Size(300, 22);
        pageHeader.Controls.Add(pageCrumb);
        pageHeader.Paint += (_, e) =>
        {
            using var pen = new Pen(Theme.Border);
            e.Graphics.DrawLine(pen, 0, pageHeader.Height - 1, pageHeader.Width, pageHeader.Height - 1);
        };
        pageHeader.Resize += (_, _) => LayoutPageHeader();
        content.Controls.Add(pageHost);
        content.Controls.Add(pageHeader);
        content.Resize += (_, _) => LayoutPageHeader();
        Controls.Add(content);
        var sidebar = Sidebar();
        sidebar.Width = ClientSize.Width < 1120 ? 204 : 232;
        SizeChanged += (_, _) => sidebar.Width = ClientSize.Width < 1120 ? 204 : 232;
        Controls.Add(sidebar);
        AddPage("Home", HomePage());
        AddPage("Setup", SetupPage());
        AddPage("Settings", SettingsPage());
        AddPage("Controls", ControlsPage());
        AddPage("Saves", SavesPage());
        AddPage("Mods", ModsPage());
        AddPage("Tools", ToolsPage());
        AddPage("Update", UpdatePage());
        AddPage("Feedback", FeedbackPage());

        buildButton.Click += async (_, _) => await Build(repair: false);
        repairButton.Click += async (_, _) => await Build(repair: true);
        cleanupButton.Click += async (_, _) => await Cleanup();
        steamButton.Click += async (_, _) => await SteamSetup();
        cancelButton.Click += (_, _) => cancel?.Cancel();
        cancelButton.Enabled = false;
        playButton.Click += (_, _) => Play();
        details.CheckedChanged += (_, _) => log.Visible = details.Checked;
        targetBox.TextChanged += (_, _) => Refresh_();
        sharpness.ValueChanged += (_, _) => sharpnessValue.Text = sharpness.Value.ToString();
        defaultSettings.Click += (_, _) => RestoreDefaultGameSettings();
        saveSettings.Click += (_, _) => SaveGameSettings();
        applyPerformancePreset.Click += (_, _) => ApplyPerformancePreset();
        addDlss.Click += async (_, _) => await DownloadDlss();
        addStreamline.Click += async (_, _) => await DownloadFrameGeneration();
        frameGen.SelectedIndexChanged += (_, _) =>
        {
            // frame generation runs on DLAA's picture at the window's size: both follow when it is switched on
            if (!loadingGame && Value(frameGen) != "0")
            {
                Select(antiAliasing, "1", "0");
                Select(upscaler, "dlss", "fsr");
                Select(fsr3FrameGen, "0", "0");
            }
            FgStatus();
        };
        fsr3FrameGen.SelectedIndexChanged += (_, _) =>
        {
            if (!loadingGame && Value(fsr3FrameGen) != "0") Select(frameGen, "0", "0");
        };
        antiAliasing.SelectedIndexChanged += (_, _) =>
        {
            if (!loadingGame)
            {
                string aa = Value(antiAliasing);
                if (aa != "1" && Value(upscaler).StartsWith("dlss")) Select(upscaler, "fsr", "fsr");
                if (aa != "2" && Value(upscaler) == "fsr2") Select(upscaler, "fsr", "fsr");
                if (aa != "0" && aa != "3" && Value(upscaler) == "fsr3")
                    Select(upscaler, "fsr", "fsr");
                if (aa != "1") Select(frameGen, "0", "0");
            }
            DlssStatus();
            UpdateRows();
        };
        upscaler.SelectedIndexChanged += (_, _) =>
        {
            string selected = Value(upscaler);
            if (!loadingGame && selected.StartsWith("dlss")) Select(antiAliasing, "1", "0");
            if (!loadingGame && selected == "fsr2") Select(antiAliasing, "2", "0");
            if (!loadingGame && selected == "fsr3") Select(antiAliasing, "3", "0");
            if (!loadingGame && !selected.StartsWith("dlss")) Select(frameGen, "0", "0");   // frame generation needs DLSS's window-sized picture
            UpdateAntiAliasingEnabled();
            DlssStatus();
            UpdateRows();
        };
        colour.SelectedIndexChanged += (_, _) => { ApplyColour(); if (!loading) SaveSettings(); };
        hideGameConsole.CheckedChanged += (_, _) => { if (!loading) SaveSettings(); };
        gpu.SelectedIndexChanged += (_, _) => { if (!loadingGame) UpdateGpuLock(); };
        checkUpdate.Click += async (_, _) => await CheckUpdate();
        installUpdate.Click += async (_, _) => await InstallUpdate();
        installUpdate.Visible = false;

        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
        StartPad();   // the controller (PadNav.cs)
        Load += async (_, _) =>
        {
            LoadSettings();
            if (!DeleteUnversionedGameSettings()) { Close(); return; }
            Refresh_();
            bool builtNow = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
            Show(pages.ContainsKey(startTab) && startTab != "Setup" ? startTab : builtNow ? "Home" : "Setup");
            // After an update, through the Update tab (--updated) or a launcher replaced by hand: the game's files and
            // build follow this launcher's source revision (only what changed is rebuilt).
            string builtWith = builtNow ? Builder.BuiltWith(targetBox.Text) : "";
            if (builtNow && !Program.DesignCheck && !Builder.IsSourceRoot(Builder.Root(targetBox.Text)) && (this.updated || builtWith != Program.BuildRevision))
            {
                status.Text = $"Updated to version {Program.DisplayVersion}. Rebuilding what changed …";
                await Build(repair: false);
            }
        };
        FormClosing += (_, e) =>
        {
            if (cancel != null && MessageBox.Show(this, "A build is running. Stop it and close?", Text, MessageBoxButtons.YesNo,
                    MessageBoxIcon.Warning) == DialogResult.No)
                e.Cancel = true;
            else cancel?.Cancel();
        };
    }

    // ---- layout

    Control Sidebar()
    {
        var side = new Surface { Dock = DockStyle.Left, Width = 232, BackColor = Theme.Panel };
        var logo = sidebarLogo;
        logo.Size = new Size(40, 40);
        logo.Location = new Point(17, 26);
        var title = Theme.Label("PokiNative", 15f, style: FontStyle.Bold);
        title.Location = new Point(70, 27);
        sidebarEdition.Location = new Point(71, 51);
        sidebarEdition.AutoSize = false;
        sidebarEdition.AutoEllipsis = true;
        sidebarEdition.Size = new Size(side.Width - sidebarEdition.Left - 10, 17);
        side.Controls.Add(logo);
        side.Controls.Add(title);
        side.Controls.Add(sidebarEdition);
        var library = Theme.Label("LIBRARY", 8.5f, muted: true, style: FontStyle.Bold);
        library.Location = new Point(18, 94);
        side.Controls.Add(library);
        int y = 119;
        foreach (var (name, glyph) in new[] { ("Home", Theme.GlyphHome), ("Setup", Theme.GlyphSetup), ("Settings", Theme.GlyphSettings),
                                               ("Controls", Theme.GlyphGame), ("Saves", Theme.GlyphSave),
                                               ("Mods", ""), ("Tools", Theme.GlyphSetup), ("Update", Theme.GlyphUpdate),
                                               ("Feedback", Theme.GlyphFeedback) })
        {
            var b = new NavButton { Text = name, Glyph = glyph, Width = side.Width - 32, Location = new Point(16, y) };
            b.Click += (_, _) => Show(name);
            side.Controls.Add(b);
            pages[name] = (b, new Panel());
            y += 44;
        }
        playButton.Font = new Font("Segoe UI Semibold", 10f);
        playButton.Text = "Play game";
        playButton.Height = 36;
        playButton.Margin = new Padding(0, 0, 0, 8);
        ((RoundButton)playButton).Radius = 9;
        var buildLabel = Theme.Label("GAME BUILD", 8.5f, muted: true, style: FontStyle.Bold);
        buildLabel.Margin = new Padding(0, 0, 0, 4);
        var launcherVersion = Theme.Label($"PokiNative · v{Program.DisplayVersion}", 8.5f, muted: true);
        launcherVersion.Margin = new Padding(0, 0, 0, 10);
        openGameFolder.Height = 32;
        openGameFolder.Margin = Padding.Empty;
        openGameFolder.Click += (_, _) =>
        {
            string root = Builder.Root(targetBox.Text);
            if (targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text)) || !Directory.Exists(root))
            {
                MessageBox.Show(this, "Set up the game first.", Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            Process.Start(new ProcessStartInfo(root) { UseShellExecute = true });
        };
        var buildContent = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown, WrapContents = false,
            BackColor = Theme.Card, Margin = Padding.Empty, Padding = Padding.Empty,
        };
        buildContent.Controls.AddRange(new Control[] { buildLabel, launcherVersion, playButton, openGameFolder });
        var buildCard = new Card { Padding = new Padding(12), Margin = Padding.Empty };
        buildCard.Controls.Add(buildContent);
        side.Controls.Add(buildCard);
        side.Controls.Add(padBack);
        void PlaceSidebar()
        {
            sidebarEdition.Width = side.Width - sidebarEdition.Left - 10;
            buildCard.SetBounds(14, side.Height - 192, side.Width - 28, 148);
            playButton.Width = openGameFolder.Width = buildCard.ClientSize.Width - buildCard.Padding.Horizontal;
            padBack.Location = new Point(18, side.Height - 34);
            int step = Math.Clamp((side.Height - 119 - 192) / pages.Count, 38, 44), row = 0;
            foreach (var (nav, _) in pages.Values)
            {
                nav.SetBounds(16, 119 + step * row++, side.Width - 32, step - 4);
            }
        }
        side.Resize += (_, _) => PlaceSidebar();
        PlaceSidebar();
        side.Paint += (_, e) =>
        {
            using var pen = new Pen(Theme.Border);
            e.Graphics.DrawLine(pen, side.Width - 1, 0, side.Width - 1, side.Height);
        };
        return side;
    }

    void AddPage(string name, Control page)
    {
        page.Dock = DockStyle.Fill;
        if (page is ScrollableControl sc) sc.AutoScroll = true;   // pages taller than the window scroll
        DarkScroll.Apply(page);   // ... with Windows' dark scrollbars
        FitPage(page, name == "Home");
        page.Visible = false;
        pageHost.Controls.Add(page);
        pages[name] = (pages[name].Nav, page);
    }

    static int PageInset(int width) => width < 920 ? 24 : Math.Max(38, (width - 1560) / 2);

    static void FitPage(Control page, bool home)
    {
        void Apply()
        {
            int inset = PageInset(page.ClientSize.Width);
            var padding = new Padding(inset, home ? 14 : 18, inset, home ? 20 : 24);
            if (page.Padding != padding) page.Padding = padding;
        }
        page.SizeChanged += (_, _) => Apply();
        Apply();
    }

    void LayoutPageHeader()
    {
        int inset = PageInset(pageHost.ClientSize.Width);
        pageCrumb.Text = $"LAUNCHER  /  {(currentPage == "" ? "HOME" : currentPage).ToUpperInvariant()}";
        pageCrumb.Location = new Point(inset, (pageHeader.Height - pageCrumb.Height) / 2);
        sidebarEdition.Text = Theme.Current.Name switch
        {
            "scarlet" => "Scarlet · Windows",
            "violet" => "Violet · Windows",
            _ => "PokiNative · Windows",
        };
    }

    void Show(string name)
    {
        if (currentPage == name) { PadMarkSidebar(); return; } // entering with A keeps unsaved edits and scroll position
        currentPage = name;
        using var paint = new PagePaint(pageHost);
        LayoutPageHeader();
        // Hide the old page before revealing the new one. Home used to paint while Setup still covered it.
        foreach (var (_, (_, page)) in pages) page.Visible = false;
        padInPage = false;
        ActiveControl = null;
        foreach (var (key, (nav, page)) in pages)
        {
            page.Visible = key == name;
            nav.Selected = key == name;
        }
        pages[name].Page.BringToFront();
        if (pages[name].Page is ScrollableControl shown) shown.AutoScrollPosition = Point.Empty;
        int pi = padTabs.IndexOf(name);   // the controller's cursor follows a tab chosen with the mouse
        if (pi >= 0) padIndex = pi;
        if (name == "Home") { RefreshHome(); WatchTeam(); }
        if (name == "Saves") RefreshSaves();
        if (name == "Mods") LoadMods();
        if (name == "Settings") {
            LoadGameSettings();
            // Loading the saved controls can focus a low row before the page finishes laying out.
            BeginInvoke(() => { if (currentPage == "Settings" && pages[name].Page is ScrollableControl settings)
                settings.AutoScrollPosition = Point.Empty; });
        }
        if (name == "Controls") LoadControls();
        if (name == "Feedback") _ = FillFeedback();
        PadMarkSidebar();
    }

    static TableLayoutPanel Grid(int columns) =>
        new() { Dock = DockStyle.Top, AutoSize = true, ColumnCount = columns, BackColor = Theme.Card };

    static Card CardOf(params Control[] children)
    {
        var card = new Card { Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink };
        foreach (var c in children.Reverse()) card.Controls.Add(c);
        return card;
    }

    static Control Spacer(int h, Color? back = null) => new Panel { Dock = DockStyle.Top, Height = h, BackColor = back ?? Theme.Back };

    static Control Header(string title, string subtitle, int height = 108, int subtitleY = 68)
    {
        var p = new Surface { Dock = DockStyle.Top, Height = height, BackColor = Theme.Back };
        var t = Theme.Label(title, 27f, style: FontStyle.Bold);
        t.Location = new Point(0, 2);
        var s = Theme.Label(subtitle, 10f, muted: true);
        s.Location = new Point(3, subtitleY);
        p.Controls.Add(t);
        p.Controls.Add(s);
        return p;
    }

    static ComboBox Combo() => new RoundCombo { Width = 320 };   // rounded, dark (Controls2.cs)

    Control SetupPage()
    {
        var page = new Surface { BackColor = Theme.Back };
        var grid = Grid(3);
        grid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        grid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        FileRow(grid, "Base game (.xci, .nsp, or .nup)", baseBox, () => PickFile(baseBox, "Base game (*.xci;*.nsp;*.nup)|*.xci;*.nsp;*.nup|XCI, NSP, or NUP game|*.xci;*.nsp;*.nup"));
        FileRow(grid, "Update (.nsp; required unless using .nup)", updateBox, () => PickFile(updateBox, "Update as NSP|*.nsp"));
        FileRow(grid, "DLC (.nsp, optional)", dlcBox, () => PickFile(dlcBox, "DLC as NSP|*.nsp"));
        FileRow(grid, "prod.keys (not needed for a .nup alone)", keysBox, () => PickFile(keysBox, "Keys|*.keys|All files|*.*"));
        // Optional: the console's system NCAs (a folder or .zip) for the shared fonts, when the base game is
        // an NSP or NUP, or an XCI converted from one, which lacks them (issue #18). Without it an NSP or NUP uses the free
        // fallback fonts.
        FileRow(grid, "Firmware folder or .zip (optional)", firmwareBox, PickFirmware,
                () => PickFile(firmwareBox, "Firmware ZIP|*.zip"));
        FileRow(grid, "Target folder", targetBox, PickFolder);

        var buttons = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0) };
        details.Margin = new Padding(6, 0, 0, 0);
        buttons.Controls.AddRange(new Control[] { buildButton, repairButton, cancelButton, details });
        var statusPanel = new Panel { Dock = DockStyle.Top, Height = 30, BackColor = Theme.Card };
        status.AutoSize = false;
        status.AutoEllipsis = true;
        status.Location = new Point(0, 8);
        status.Size = new Size(Math.Max(0, statusPanel.ClientSize.Width - 168), 18);
        status.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
        elapsedStatus.AutoSize = false;
        elapsedStatus.Size = new Size(158, 18);
        elapsedStatus.Location = new Point(statusPanel.ClientSize.Width - elapsedStatus.Width, 8);
        elapsedStatus.Anchor = AnchorStyles.Top | AnchorStyles.Right;
        elapsedStatus.TextAlign = ContentAlignment.MiddleRight;
        statusPanel.Controls.Add(status);
        statusPanel.Controls.Add(elapsedStatus);
        var logPanel = new Panel { Dock = DockStyle.Fill, Padding = new Padding(0, 4, 0, 0), BackColor = Theme.Back };
        logPanel.Controls.Add(log);

        var cleanupText = Theme.Label(
            "Remove generated C, compiler files, and build-only source files. The game, game data, settings, saves, and shader caches stay.",
            9.5f, muted: true);
        cleanupText.Dock = DockStyle.Fill;
        var cleanupRow = new FlowLayoutPanel
        {
            Dock = DockStyle.Top,
            AutoSize = true,
            BackColor = Theme.Card,
            Padding = new Padding(8),
        };
        cleanupRow.Controls.Add(cleanupText);
        cleanupRow.Controls.Add(cleanupButton);
        cleanupCard.Controls.Clear();
        cleanupCard.Controls.Add(cleanupRow);
        cleanupCard.Visible = false;

        page.Controls.Add(logPanel);
        page.Controls.Add(Spacer(6));
        page.Controls.Add(CardOf(buttons, Spacer(16, Theme.Card), progress, statusPanel));
        page.Controls.Add(Spacer(8));
        page.Controls.Add(cleanupCard);
        page.Controls.Add(Spacer(8));
        var steamText = Theme.Label(
            "Adds the launcher to Steam as a non-Steam game and writes the library artwork. Close Steam first; " +
            "Steam keeps the shortcut list in memory and rewrites it on exit.",
            9.5f, muted: true);
        steamText.Dock = DockStyle.Fill;
        var steamRow = new FlowLayoutPanel
        {
            Dock = DockStyle.Top,
            AutoSize = true,
            BackColor = Theme.Card,
            Padding = new Padding(8),
        };
        steamRow.Controls.Add(steamText);
        steamRow.Controls.Add(steamButton);
        page.Controls.Add(CardOf(steamRow));
        page.Controls.Add(Spacer(8));
        var filesCard = CardOf(grid);
        filesCard.Padding = new Padding(18, 10, 18, 10);
        page.Controls.Add(filesCard);
        page.Controls.Add(Header("Setup", "Choose your own dumps and keys and a folder for the game. Everything stays on your PC.", 84, 54));
        foreach (Control c in new Control[] { buttons, statusPanel }) c.BackColor = Theme.Card;
        return page;
    }

    static void FileRow(TableLayoutPanel grid, string label, TextBox box, Action browse, Action? browseZip = null)
    {
        int row = grid.RowCount++;
        var l = Theme.Label(label);
        l.Margin = new Padding(0, 13, 16, 0);
        grid.Controls.Add(l, 0, row);
        grid.Controls.Add(new Field(box) { Height = 40, Margin = new Padding(0, 1, 10, 1) }, 1, row);
        if (browseZip == null)
        {
            var b = Theme.Button("Browse", glyph: Theme.GlyphFolder);
            b.Margin = new Padding(0, 3, 0, 3);
            b.Click += (_, _) => browse();
            grid.Controls.Add(b, 2, row);
            return;
        }

        var choices = new FlowLayoutPanel
        {
            AutoSize = true, FlowDirection = FlowDirection.LeftToRight, WrapContents = false, Margin = new Padding(0),
        };
        var folderButton = Theme.Button("Folder…", glyph: Theme.GlyphFolder);
        folderButton.Margin = new Padding(0, 3, 6, 3);
        folderButton.Click += (_, _) => browse();
        var zipButton = Theme.Button("ZIP…", glyph: Theme.GlyphImport);
        zipButton.Margin = new Padding(0, 3, 0, 3);
        zipButton.Click += (_, _) => browseZip();
        choices.Controls.AddRange(new Control[] { folderButton, zipButton });
        grid.Controls.Add(choices, 2, row);
    }

    Control SettingsPage()
    {
        var page = new Surface { BackColor = Theme.Back };
        var grid = Grid(2);
        grid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        Fill(windowSize, Sizes);
        Fill(renderScale, RenderScales);
        Fill(fpsLimit, Fps);
        Fill(present, Presents);
        Fill(upscaler, Upscalers);
        Fill(gpu, GpuAuto);
        Fill(opMode, OperationModes);
        Fill(antiAliasing, AntiAliasings);
        Fill(dlssModel, DlssModels);
        Fill(frameGen, FrameGens);
        Fill(fsr3FrameGen, Fsr3FrameGens);
        Fill(overlay, Overlays);
        Fill(terrainDetail, TerrainDetails);
        Fill(clodDetail, ClodDetails);
        Fill(treeDetail, TreeDetails);
        Fill(treeView, ModelDetails);
        Fill(itemView, TerrainDetails);
        Fill(cliffDetail, TerrainDetails);
        Fill(objectDetail, TerrainDetails);
        Fill(objectView, ObjectViews);
        Fill(peopleView, PeopleViews);
        Fill(pokemonView, PokemonViews);
        Fill(population, Populations);
        Fill(peopleShown, PeopleShown);
        Fill(peopleDetail, PeopleDetails);
        Fill(pokemonDetail, PokemonDetails);
        Fill(ao, LightingLevels);
        Fill(indirectLight, LightingLevels);
        Fill(colour, Colours);
        Fill(shadowRes, ShadowReses);
        Fill(stutter, Stutters);
        Fill(runAhead, RunAheads);
        Fill(performancePreset, PerformancePresets.Names.Select(name => (name, name)).ToArray());
        Select(performancePreset, "Balanced", "Balanced");
        var presetRow = new FlowLayoutPanel { AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0), WrapContents = false };
        performancePreset.Margin = new Padding(0, 3, 10, 0);
        presetRow.Controls.Add(performancePreset);
        presetRow.Controls.Add(applyPerformancePreset);
        SettingRow(grid, "Performance preset", presetRow);
        var presetNote = Theme.Label(
            "Presets adjust shadows, lighting, stutter reduction and run-ahead. "
            + "Resolution, upscaling, FPS and frame generation stay unchanged; click Save settings to apply. "
            + "Quality may reduce performance or increase memory use.",
            9.5f, muted: true);
        presetNote.MaximumSize = new Size(560, 0);
        presetNote.AutoSize = true;
        SettingRow(grid, "", presetNote);
        var sharp = new FlowLayoutPanel { AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0) };
        sharpnessValue.Margin = new Padding(6, 6, 0, 0);
        sharp.Controls.Add(sharpness);
        sharp.Controls.Add(sharpnessValue);
        SettingRow(grid, "Display", fullscreen);
        SettingRow(grid, "Window size", windowSize);
        fullscreen.CheckedChanged += (_, _) => windowSize.Enabled = saveSettings.Enabled && !fullscreen.Checked;
        windowSizeNote.MaximumSize = new Size(560, 0);
        SettingRow(grid, "", windowSizeNote);
        SettingRow(grid, "Render scale", renderScale);
        renderScaleNote.MaximumSize = new Size(560, 0);
        SettingRow(grid, "", renderScaleNote);
        SettingRow(grid, "FPS limit", fpsLimit);
        SettingRow(grid, "Frame sync", present);
        SettingRow(grid, "Graphics card", gpu);
        gpuNote.MaximumSize = new Size(560, 0);
        gpuNote.AutoSize = true;
        SettingRow(grid, "", gpuNote);
        SettingRow(grid, "Mode", opMode);
        var aa = new FlowLayoutPanel { AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0), WrapContents = false };
        antiAliasing.Margin = new Padding(0, 3, 10, 0);
        addDlss.Margin = new Padding(0);
        aa.Controls.Add(antiAliasing);
        aa.Controls.Add(addDlss);
        SettingRow(grid, "Anti-aliasing", aa);
        dlssNote.MaximumSize = new Size(560, 0);
        dlssNote.AutoSize = true;
        SettingRow(grid, "", dlssNote);
        SettingRow(grid, "Upscaling", upscaler);
        upscalerNote.MaximumSize = new Size(560, 0);
        upscalerNote.AutoSize = true;
        SettingRow(grid, "", upscalerNote);
        rowLabels[sharp] = SettingRow(grid, "Sharpness", sharp);
        rowLabels[dlssModel] = SettingRow(grid, "DLSS model", dlssModel);
        var fg = new FlowLayoutPanel { AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0), WrapContents = false };
        frameGen.Margin = new Padding(0, 3, 10, 0);
        addStreamline.Margin = new Padding(0);
        fg.Controls.Add(frameGen);
        fg.Controls.Add(addStreamline);
        SettingRow(grid, "DLSS frame generation", fg);
        fgNote.MaximumSize = new Size(560, 0);
        fgNote.AutoSize = true;
        SettingRow(grid, "", fgNote);
        SettingRow(grid, "AMD FSR 3 frame generation", fsr3FrameGen);
        fsr3FgNote.MaximumSize = new Size(560, 0);
        fsr3FgNote.AutoSize = true;
        SettingRow(grid, "", fsr3FgNote);
        SettingRow(grid, "Performance overlay", overlay);
        SettingRow(grid, "Shadow quality", shadowRes);
        SettingRow(grid, "Ambient occlusion", ao);
        SettingRow(grid, "Indirect light", indirectLight);
        lightingNote.MaximumSize = new Size(560, 0);
        lightingNote.AutoSize = true;
        SettingRow(grid, "", lightingNote);
        SettingRow(grid, "Terrain detail distance", terrainDetail);
        SettingRow(grid, "Combined model distance (CLOD)", clodDetail);
        SettingRow(grid, "Tree detail distance", treeDetail);
        SettingRow(grid, "Tree view distance", treeView);
        SettingRow(grid, "Ground item view distance", itemView);
        SettingRow(grid, "Cliff and mountain detail distance", cliffDetail);
        SettingRow(grid, "Object detail distance", objectDetail);
        SettingRow(grid, "Object view distance", objectView);
        SettingRow(grid, "Wild Pokémon", population);
        SettingRow(grid, "People shown", peopleShown);
        peopleShownNote.MaximumSize = new Size(560, 0);
        peopleShownNote.AutoSize = true;
        SettingRow(grid, "", peopleShownNote);
        SettingRow(grid, "People detail", peopleDetail);
        SettingRow(grid, "Pokémon detail", pokemonDetail);
        SettingRow(grid, "People view distance", peopleView);
        SettingRow(grid, "Wild Pokémon view distance", pokemonView);
        modelDetailNote.MaximumSize = new Size(560, 0);
        modelDetailNote.AutoSize = true;
        SettingRow(grid, "", modelDetailNote);
        SettingRow(grid, "", noExclusives);
        SettingRow(grid, "", noTradeEvo);
        noTradeEvoNote.MaximumSize = new Size(560, 0);
        noTradeEvoNote.AutoSize = true;
        SettingRow(grid, "", noTradeEvoNote);
        SettingRow(grid, "Stutter reduction", stutter);
        stutterNote.MaximumSize = new Size(560, 0);
        stutterNote.AutoSize = true;
        SettingRow(grid, "", stutterNote);
        SettingRow(grid, "Run-ahead", runAhead);
        var runAheadNote = Theme.Label(
            "Holds up to N GPU submissions in flight where the game waits for the display each frame. 2 follows the console's pacing with more overlap; the game's Advanced tab changes it too.",
            9.5f, muted: true);
        runAheadNote.MaximumSize = new Size(560, 0);
        runAheadNote.AutoSize = true;
        SettingRow(grid, "", runAheadNote);
        SettingRow(grid, "", replayAsync);
        SettingRow(grid, "Compatibility", safeSubmit);
        SettingRow(grid, "", keepHotMemory);
        compatibilityNote.MaximumSize = new Size(560, 0);
        compatibilityNote.AutoSize = true;
        SettingRow(grid, "", compatibilityNote);
        SettingRow(grid, "", staticColor);
        staticColorNote.MaximumSize = new Size(560, 0);
        staticColorNote.AutoSize = true;
        SettingRow(grid, "", staticColorNote);
        resizableBarNote.MaximumSize = new Size(560, 0);
        resizableBarNote.AutoSize = true;
        SettingRow(grid, "Resizable BAR", resizableBarNote);
        var look = Grid(2);
        look.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        look.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        SettingRow(look, "Launcher colour", colour);
        SettingRow(look, "Game console", hideGameConsole);
        var consoleNote = Theme.Label(
            "Applies next time you start the game from this launcher. Runtime logging must be enabled to write the game log; turn this off and restart to see the console.",
            9.5f, muted: true);
        consoleNote.MaximumSize = new Size(560, 0);
        consoleNote.AutoSize = true;
        SettingRow(look, "", consoleNote);
        var bottom = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Back };
        settingsNote.Margin = new Padding(6, 10, 0, 0);
        bottom.Controls.Add(defaultSettings);
        bottom.Controls.Add(saveSettings);
        bottom.Controls.Add(settingsNote);
        page.Controls.Add(Spacer(14));
        page.Controls.Add(bottom);
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(look));
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(grid));
        page.Controls.Add(Header("Settings", "Used the next time the game starts. The game's own PC settings page changes the same values."));
        return page;
    }

    static Label SettingRow(TableLayoutPanel grid, string label, Control c)
    {
        int row = grid.RowCount++;
        var l = Theme.Label(label);
        l.Margin = new Padding(0, 9, 28, 6);
        l.MinimumSize = new Size(170, 0);
        c.Margin = new Padding(0, 5, 0, 5);
        grid.Controls.Add(l, 0, row);
        grid.Controls.Add(c, 1, row);
        return l;
    }

    void ShowRow(Control c, bool on)   // a setting row that only applies to some choices
    {
        c.Visible = on;
        if (rowLabels.TryGetValue(c, out var l)) l.Visible = on;
    }

    void ApplyPerformancePreset()
    {
        PerformancePresetSettings values = PerformancePresets.Get(Value(performancePreset));
        Select(shadowRes, values.ShadowResolution, "0");
        Select(ao, values.AmbientOcclusion, "0");
        Select(indirectLight, values.IndirectLight, "0");
        Select(stutter, values.StutterReduction, "aggressive");
        Select(runAhead, "0", "0");
        settingsNote.Text = $"{Value(performancePreset)} preset selected. Click Save settings to apply it.";
    }

    // Sharpness belongs to FSR 1's RCAS; the DLSS model to DLAA / DLSS
    void UpdateRows()
    {
        string up = Value(upscaler);
        ShowRow(sharpness.Parent!, up == "fsr");
        ShowRow(dlssModel, Value(antiAliasing) == "1" || up.StartsWith("dlss"));
        bool fsr3 = Value(antiAliasing) == "3" || up == "fsr3";
        upscalerNote.Text = fsr3
            ? "FSR 3.1.4 is built into the game; no separate FSR DLL download is needed. "
              + "Experimental: FSR 3 has caused a crash in a test report and does not include frame generation. "
              + "FSR 3 Upscaling automatically selects and locks FSR 3 Anti-aliasing. FSR 3 Anti-aliasing alone keeps FSR 1 or Bilinear presentation scaling selectable. "
              + "FSR 2 and DLSS upscaling are incompatible with FSR 3 Anti-aliasing. Use a lower render scale to upscale. Keep it off for normal play."
            : "";
        ShowRow(upscalerNote, fsr3);
    }

    // DLAA, DLSS upscaling and DLSS Frame Generation need an NVIDIA RTX card: locked (not just hidden, so it is clear
    // why) once a specific other card is picked above. "Automatic" leaves every option open, since any installed card
    // could end up running the game.
    void UpdateGpuLock()
    {
        string name = Value(gpu);
        bool locked = name != "" && !name.Contains("NVIDIA", StringComparison.OrdinalIgnoreCase);
        string curUp = Value(upscaler), curAa = Value(antiAliasing);
        bool wasLoading = loadingGame;
        loadingGame = true;
        Fill(upscaler, locked ? Upscalers.Where(u => !u.Item1.StartsWith("dlss")).ToArray() : Upscalers);
        Select(upscaler, locked && curUp.StartsWith("dlss") ? "fsr" : curUp, "fsr");
        Fill(antiAliasing, locked ? AntiAliasings.Where(a => a.Item1 != "1").ToArray() : AntiAliasings);
        Select(antiAliasing, locked && curAa == "1" ? "0" : curAa, "0");
        loadingGame = wasLoading;
        if (locked && Value(frameGen) != "0") Select(frameGen, "0", "0");
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        UpdateAntiAliasingEnabled();
        dlssModel.Enabled = frameGen.Enabled = built && !locked;
        addStreamline.Enabled = addDlss.Enabled = built && !locked && !dlssDownloading && !frameGenDownloading;
        gpuNote.Text = locked
            ? $"DLAA, DLSS and DLSS Frame Generation need an NVIDIA card: locked while \"{name}\" is selected above. AMD FSR 2 and experimental FSR 3 remain available."
            : "";
        UpdateRows();
    }

    void UpdateAntiAliasingEnabled()
    {
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        antiAliasing.Enabled = built && Value(upscaler) != "fsr3";
    }

    // The graphics cards pokinative.exe finds (vk_device.c pick_device logs "vk: gpu N: name (type T, ...)" on every
    // start): run once per built exe (cached) through --probe-vkdevice, which only enumerates devices, no game files
    // needed. wantName is the card saved in pokinative.ini (TOTK_GPU_NAME), selected once the list is in.
    (string Value, string Name)[]? gpuCacheItems;
    string? gpuCacheExe;

    async Task DetectGpus(string exe, string? wantName)
    {
        if (exe == "" || !File.Exists(exe)) { Fill(gpu, GpuAuto); Select(gpu, "", ""); gpu.Enabled = false; UpdateGpuLock(); return; }
        if (gpuCacheExe == exe && gpuCacheItems != null)
        {
            Fill(gpu, gpuCacheItems);
            Select(gpu, defaultGameSettingsSelected ? "" : wantName, "");
            UpdateGpuLock();
            return;
        }
        Fill(gpu, GpuAuto);
        Select(gpu, "", "");
        gpu.Enabled = false;
        gpuNote.Text = "Detecting graphics cards …";
        var found = new List<(string, string)>();
        try
        {
            var psi = new ProcessStartInfo(exe, "--probe-vkdevice")
            {
                WorkingDirectory = Path.GetDirectoryName(exe)!, RedirectStandardError = true, RedirectStandardOutput = true,
                UseShellExecute = false, CreateNoWindow = true,
            };
            using var p = Process.Start(psi);
            if (p != null)
            {
                var errTask = p.StandardError.ReadToEndAsync();
                var outTask = p.StandardOutput.ReadToEndAsync();
                using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(30));
                try { await p.WaitForExitAsync(timeout.Token); }
                catch (OperationCanceledException)
                {
                    try { p.Kill(entireProcessTree: true); } catch { }
                }
                string err = timeout.IsCancellationRequested ? "" : await errTask;
                foreach (Match m in Regex.Matches(err, @"vk: gpu \d+: (.+?) \(type (\d+)"))
                {
                    string name = m.Groups[1].Value.Trim();
                    string kind = m.Groups[2].Value == "1" ? " (integrated)" : m.Groups[2].Value == "2" ? " (discrete)" : "";
                    if (!found.Any(f => f.Item1 == name)) found.Add((name, name + kind));
                }
            }
        }
        catch { }
        // the exe or target may have changed while the probe ran: only apply a result for what is still selected
        if (targetBox.Text == "" || Builder.Exe(targetBox.Text) != exe) return;
        var items = GpuAuto.Concat(found).ToArray();
        gpuCacheExe = exe;
        gpuCacheItems = items;
        Fill(gpu, items);
        Select(gpu, defaultGameSettingsSelected ? "" : wantName, "");
        gpu.Enabled = true;
        UpdateGpuLock();
    }

    // The settings the game will really use, from --probe-settings (runtime/cfg_probe.c, no game files needed): rows
    // whose value comes from the device profile or the table are re-selected to what the game resolves on this
    // machine - the fallbacks above cannot know a Deck profile. Player-set ini values and environment overrides stay
    // as the ini shows them (the game's F1 menu handles those). Cached per exe and its last write time.
    Dictionary<string, (string Source, string Value)>? settingsCache;
    string? settingsCacheExe, settingsCacheStamp;

    async Task<Dictionary<string, (string Source, string Value)>?> ProbeSettings(string exe)
    {
        string stamp = File.GetLastWriteTimeUtc(exe).Ticks.ToString();
        if (settingsCacheExe == exe && settingsCacheStamp == stamp && settingsCache != null) return settingsCache;
        try
        {
            var psi = new ProcessStartInfo(exe, "--probe-settings")
            {
                WorkingDirectory = Path.GetDirectoryName(exe)!, RedirectStandardError = true, RedirectStandardOutput = true,
                UseShellExecute = false, CreateNoWindow = true,
            };
            using var p = Process.Start(psi);
            if (p == null) return null;
            // Both pipes are drained together: a probe that fills stderr while stdout is still being read would hang
            // forever and keep pokinative.exe locked against the next build.
            var outputTask = p.StandardOutput.ReadToEndAsync();
            var errorTask = p.StandardError.ReadToEndAsync();
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(30));
            try { await p.WaitForExitAsync(timeout.Token); }
            catch (OperationCanceledException)
            {
                try { p.Kill(entireProcessTree: true); } catch { }
                return null;
            }
            string output = await outputTask;
            await errorTask;
            if (p.ExitCode != 0 || !output.Contains("settings: ok")) return null;
            var map = new Dictionary<string, (string Source, string Value)>();
            foreach (Match m in Regex.Matches(output, @"^TOTK_([A-Z_0-9]+) (env|ini|profile|default) (\S+) (live|restart) (.*)\r?$", RegexOptions.Multiline))
                map[m.Groups[1].Value] = (m.Groups[2].Value, m.Groups[5].Value);
            if (map.Count == 0) return null;
            settingsCache = map;
            settingsCacheExe = exe;
            settingsCacheStamp = stamp;
            return map;
        }
        catch { return null; }
    }

    async Task ApplyProbeSettings(string exe)
    {
        var map = await ProbeSettings(exe);
        if (map == null || defaultGameSettingsSelected || targetBox.Text == "" || Builder.Exe(targetBox.Text) != exe) return;
        void SelectProbe(ComboBox c, string key, string fallback)
        {
            if (!c.Enabled || !map.TryGetValue(key, out var f) || f.Value == "" || f.Source is not ("profile" or "default")) return;
            var items = ((string Value, string Name)[])c.Tag!;
            int index = FindOptionIndex(items, f.Value);
            if (index < 0)
            {
                string value = f.Value.Trim();
                items = items.Append((value, value.Replace("x", " \u00d7 "))).ToArray();
                Fill(c, items);
                index = items.Length - 1;
            }
            Select(c, items[index].Value, fallback);
        }
        SelectProbe(fpsLimit, "FPS_LIMIT", "60");
        SelectProbe(windowSize, "WINDOW_SIZE", "1920x1080");
        SelectProbe(renderScale, "OUTPUT_RES", "1920x1080");
        SelectProbe(present, "VK_PRESENT", "mailbox");
        SelectProbe(opMode, "OPERATION_MODE", "docked");
        SelectProbe(dlssModel, "DLAA_PRESET", "5");
        SelectProbe(frameGen, "FRAMEGEN", "0");
        SelectProbe(overlay, "PERF_OVERLAY", "off");
        SelectProbe(population, "POPULATION", "switch");
        SelectProbe(peopleShown, "PEOPLE_SHOWN", "12");
        SelectProbe(shadowRes, "SHADOW_RES", "0");
        SelectProbe(ao, "AO", "0");
        SelectProbe(indirectLight, "INDIRECT_LIGHT", "0");
        SelectProbe(runAhead, "RUN_AHEAD", "0");
        if (map.TryGetValue("FULLSCREEN", out var fs) && fs.Source is "profile" or "default" && fs.Value != "")
            fullscreen.Checked = fs.Value == "1";
        if (map.TryGetValue("REPLAY_ASYNC", out var ra) && ra.Source is "profile" or "default" && ra.Value != "")
            replayAsync.Checked = ra.Value == "1";
    }

    static void Fill(ComboBox c, (string Value, string Name)[] items)
    {
        c.Items.Clear();
        foreach (var (_, name) in items) c.Items.Add(name);
        c.Tag = items;
    }

    static void Select(ComboBox c, string? value, string fallback)
    {
        var items = ((string Value, string Name)[])c.Tag!;
        int i = FindOptionIndex(items, value ?? fallback);
        c.SelectedIndex = i >= 0 ? i : Math.Max(0, FindOptionIndex(items, fallback));
    }

    static int FindOptionIndex((string Value, string Name)[] items, string? value)
    {
        if (string.IsNullOrWhiteSpace(value)) return -1;
        string normalized = NormalizeOptionValue(value);
        return Array.FindIndex(items, x => NormalizeOptionValue(x.Value) == normalized);
    }

    static string NormalizeOptionValue(string value) =>
        string.Concat(value.Where(c => !char.IsWhiteSpace(c))).Replace('×', 'x').ToLowerInvariant();

    static string? CapDetailSetting(string? value, int maximum) =>
        int.TryParse(value, out int saved) && saved > maximum ? maximum.ToString() : value;

    static string Value(ComboBox c) => ((string Value, string Name)[])c.Tag! is var items && c.SelectedIndex >= 0
        ? items[c.SelectedIndex].Value : "";

    Control ToolsPage()
    {
        var page = new Surface { BackColor = Theme.Back };
        
        var packNupButton = Theme.Button("Pack NUP Archive", true, Theme.GlyphSetup);
        packNupButton.Click += (_, _) =>
        {
            var dialog = new PackNupDialog(targetBox.Text, keysBox.Text);
            dialog.ShowDialog(this);
        };
        packNupButton.Margin = new Padding(6, 0, 0, 0);
        
        var toolsRow = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0), WrapContents = false };
        toolsRow.Controls.Add(packNupButton);
        
        var toolsDesc = Theme.Label("Combine base game, update, and DLC into a single .nup file for easier distribution and installation.", 9.5f, muted: true);
        toolsDesc.MaximumSize = new Size(500, 0);
        toolsDesc.AutoSize = true;
        toolsDesc.Margin = new Padding(0, 0, 0, 0);
        
        var descRow = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0), WrapContents = false, Padding = new Padding(0, 8, 0, 0) };
        descRow.Controls.Add(toolsDesc);
        
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(descRow, toolsRow));
        page.Controls.Add(Header("Tools", "Utilities for managing game files and formats."));
        
        return page;
    }

    Control UpdatePage()
    {
        var page = new Surface { BackColor = Theme.Back };
        var top = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, FlowDirection = FlowDirection.TopDown, WrapContents = false, BackColor = Theme.Card };
        var installed = Theme.Label($"Installed: version {Program.DisplayVersion}", 11f);
        installed.Margin = new Padding(0, 0, 0, 14);
        var row = new FlowLayoutPanel { AutoSize = true, BackColor = Theme.Card, Margin = new Padding(0) };
        row.Controls.Add(checkUpdate);
        row.Controls.Add(installUpdate);
        updateStatus.Margin = new Padding(0, 14, 0, 0);
        top.Controls.Add(installed);
        top.Controls.Add(row);
        top.Controls.Add(updateStatus);
        if (Program.FromRecompLauncher)
        {
            checkUpdate.Visible = installUpdate.Visible = false;
            updateStatus.Text = "RecompLauncher keeps PokiNative up to date.";
        }
        var notesPanel = new Panel { Dock = DockStyle.Fill, Padding = new Padding(0, 4, 0, 0), BackColor = Theme.Back };
        notesPanel.Controls.Add(notes);
        page.Controls.Add(notesPanel);
        page.Controls.Add(Spacer(14));
        page.Controls.Add(CardOf(top));
        page.Controls.Add(Header("Update", "New versions come from the upstream GitHub releases. Only what changed is rebuilt."));
        return page;
    }

    // ---- Feedback (Feedback.cs; a GitHub issue the player submits in their browser)

    readonly TextBox fbLauncher = Theme.TextBox(), fbGpu = Theme.TextBox(), fbCpu = Theme.TextBox(), fbRam = Theme.TextBox();
    readonly ComboBox fbGame = Combo(), fbUpdate = Combo(), fbDlc = Combo(), fbWindows = Combo();
    readonly TextBox fbReport = new()
    {
        Multiline = true, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill, BackColor = Theme.Field, ForeColor = Theme.Text,
        BorderStyle = BorderStyle.None, MaxLength = Feedback.ReportLimit, Font = new Font("Segoe UI", 8.5f),
        PlaceholderText = "How does it run? What went wrong? Where? Logs are welcome.",
    };
    readonly Label fbCount = Theme.Label($"0 / {Feedback.ReportLimit}", 9f, muted: true);
    readonly Label fbNote = Theme.Label("", 9.5f, muted: true);
    readonly Button fbSend = Theme.Button("Open on GitHub", true, ""), fbCopy = Theme.Button("Copy report", glyph: ""),
                    fbLog = Theme.Button("Attach log", glyph: "");
    bool fbDetected;
    static readonly (string, string)[] Games = { ("Violet", "Violet"), ("Scarlet", "Scarlet") };
    static readonly (string, string)[] YesNo = { ("Yes", "Yes"), ("No", "No") };
    static readonly (string, string)[] Windows = { ("Windows 11", "Windows 11"), ("Windows 10", "Windows 10") };

    Control FeedbackPage()
    {
        var page = new Surface { BackColor = Theme.Back };
        Fill(fbGame, Games);
        Fill(fbUpdate, YesNo);
        Fill(fbDlc, YesNo);
        Fill(fbWindows, Windows);
        fbLauncher.ReadOnly = true;
        fbLauncher.Text = Program.DisplayVersion;
        var metadata = new TableLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2, BackColor = Theme.Card, Margin = Padding.Empty,
        };
        metadata.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        metadata.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        int metadataIndex = 0;
        void AddMetadata(string label, Control control)
        {
            int row = metadataIndex / 2, column = metadataIndex % 2;
            if (column == 0)
            {
                metadata.RowCount++;
                metadata.RowStyles.Add(new RowStyle(SizeType.Absolute, 72));
            }
            var cell = new Panel { Dock = DockStyle.Fill, Margin = new Padding(0, 0, column == 0 ? 10 : 0, 6),
                BackColor = Theme.Card };
            var name = Theme.Label(label, 8.5f, muted: true);
            name.Location = new Point(2, 0);
            Control field = control is TextBox text ? new Field(text) : control;
            field.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            field.Location = new Point(0, 20);
            field.Height = 36;
            void LayoutField() => field.Width = cell.ClientSize.Width;
            cell.Resize += (_, _) => LayoutField();
            cell.Controls.Add(field);
            cell.Controls.Add(name);
            LayoutField();
            metadata.Controls.Add(cell, column, row);
            metadataIndex++;
        }
        AddMetadata("Launcher version", fbLauncher);
        AddMetadata("Game", fbGame);
        AddMetadata("Update 4.0.0", fbUpdate);
        AddMetadata("DLC", fbDlc);
        AddMetadata("GPU", fbGpu);
        AddMetadata("CPU", fbCpu);
        AddMetadata("RAM (type, size)", fbRam);
        AddMetadata("Windows", fbWindows);

        static Panel CardHeading(string title, string description)
        {
            var heading = new Panel { Dock = DockStyle.Top, Height = 48, BackColor = Theme.Card };
            var titleLabel = Theme.Label(title, 11f, style: FontStyle.Bold);
            titleLabel.Location = new Point(0, 0);
            var descriptionLabel = Theme.Label(description, 9f, muted: true);
            descriptionLabel.MaximumSize = new Size(480, 0);
            descriptionLabel.Location = new Point(0, 23);
            heading.Controls.Add(titleLabel);
            heading.Controls.Add(descriptionLabel);
            heading.Resize += (_, _) =>
            {
                descriptionLabel.MaximumSize = new Size(Math.Max(1, heading.ClientSize.Width), 0);
                descriptionLabel.Location = new Point(0, titleLabel.Bottom + 4);
                heading.Height = descriptionLabel.Bottom + 3;
            };
            return heading;
        }

        var reportCard = new Card { Dock = DockStyle.Fill, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MinimumSize = new Size(0, 410), Padding = new Padding(16, 15, 16, 15) };
        var reportField = new Field(fbReport) { Dock = DockStyle.Top, Height = 142, Padding = new Padding(10, 8, 4, 8),
            Margin = new Padding(0, 0, 0, 0) };
        var reportLabel = Theme.Label("Report", 9f, muted: true);
        reportLabel.Dock = DockStyle.Top;
        reportLabel.Height = 22;
        reportCard.Controls.Add(reportField);
        reportCard.Controls.Add(reportLabel);
        reportCard.Controls.Add(metadata);
        reportCard.Controls.Add(Spacer(12, Theme.Card));
        reportCard.Controls.Add(CardHeading("Your report", "Hardware and version details are filled in from your PC and remain editable."));

        var detailsCard = new Card { Dock = DockStyle.Fill, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MinimumSize = new Size(0, 410), Padding = new Padding(16, 15, 16, 15) };
        var countRow = new Panel { Dock = DockStyle.Top, Height = 32, BackColor = Theme.Card };
        var countTitle = Theme.Label("Report length", 9f, muted: true);
        countTitle.Location = new Point(0, 5);
        fbCount.Location = new Point(0, 5);
        countRow.Controls.Add(countTitle);
        countRow.Controls.Add(fbCount);
        countRow.Resize += (_, _) => fbCount.Left = countRow.Width - fbCount.Width;
        var warning = new Panel
        {
            Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Padding = new Padding(11), Margin = new Padding(0, 12, 0, 0),
            BackColor = Theme.Mix(Theme.Card, Theme.Accent, 0.08f),
        };
        var warningText = Theme.Label(
            "Reports are public on GitHub. Never attach game dumps, extracted game content, or prod.keys.", 9f, muted: true);
        warningText.MaximumSize = new Size(440, 0);
        warning.Controls.Add(warningText);
        warning.SizeChanged += (_, _) =>
            warningText.MaximumSize = new Size(Math.Max(1, warning.ClientSize.Width - warning.Padding.Horizontal), 0);
        var actions = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            WrapContents = true, BackColor = Theme.Card, Margin = new Padding(0, 12, 0, 0), Padding = Padding.Empty,
        };
        actions.Controls.AddRange(new Control[] { fbLog, fbCopy, fbSend });
        fbNote.Margin = new Padding(0, 10, 0, 0);
        fbNote.MaximumSize = new Size(440, 0);
        fbNote.Dock = DockStyle.Top;
        detailsCard.Controls.Add(fbNote);
        detailsCard.Controls.Add(actions);
        detailsCard.Controls.Add(warning);
        detailsCard.Controls.Add(countRow);
        detailsCard.Controls.Add(CardHeading("Attach diagnostic details", "Logs are optional; account folder names are removed."));

        var cards = new TableLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            BackColor = Theme.Back, Margin = Padding.Empty, Padding = Padding.Empty,
        };
        void ArrangeCards()
        {
            bool narrow = page.ClientSize.Width < 850;
            cards.SuspendLayout();
            cards.Controls.Clear();
            cards.ColumnStyles.Clear();
            cards.RowStyles.Clear();
            cards.ColumnCount = narrow ? 1 : 2;
            cards.RowCount = narrow ? 2 : 1;
            cards.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
            if (!narrow) cards.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
            for (int row = 0; row < cards.RowCount; row++)
                cards.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            reportCard.Margin = narrow ? new Padding(0, 0, 0, 12) : new Padding(0, 0, 10, 0);
            detailsCard.Margin = Padding.Empty;
            cards.Controls.Add(reportCard, 0, 0);
            cards.Controls.Add(detailsCard, narrow ? 0 : 1, narrow ? 1 : 0);
            cards.ResumeLayout(true);
        }
        page.SizeChanged += (_, _) => ArrangeCards();
        ArrangeCards();

        page.Controls.Add(cards);
        page.Controls.Add(Header("Feedback", "Tell us how PokiNative runs on your PC. It opens as a GitHub issue that you check and submit."));

        fbReport.TextChanged += (_, _) => fbCount.Text = $"{fbReport.TextLength} / {Feedback.ReportLimit}";
        fbLog.Click += (_, _) =>
        {
            string tail = Feedback.LogTail(targetBox.Text, Feedback.ReportLimit - fbReport.TextLength - 2);
            if (tail == "") { fbNote.Text = "No game log found (start the game once), or the report is full."; return; }
            fbReport.AppendText((fbReport.TextLength > 0 ? "\r\n\r\n" : "") + tail.Replace("\n", "\r\n"));
            fbNote.Text = "Log attached. Folder names of your user account are left out.";
        };
        fbCopy.Click += (_, _) => { Clipboard.SetText(Feedback.Text(FeedbackFields())); fbNote.Text = "Report copied to the clipboard."; };
        fbSend.Click += (_, _) =>
        {
            if (fbReport.Text.Trim() == "") { fbNote.Text = "Please write a few words in the report first."; return; }
            var f = FeedbackFields();
            string title = $"[Feedback] {f["game"]}, {f["gpu"]}, launcher {f["launcher"]}";
            fbNote.Text = Feedback.Open(f, title)
                ? "Opened in your browser: check it and press Submit new issue (a free GitHub account is needed)."
                : "Opened in your browser. The report was too long for the link: paste it from the clipboard (Ctrl+V).";
        };
        return page;
    }

    Dictionary<string, string> FeedbackFields() => new()
    {
        ["launcher"] = fbLauncher.Text, ["game"] = Value(fbGame), ["update"] = Value(fbUpdate), ["dlc"] = Value(fbDlc),
        ["gpu"] = fbGpu.Text.Trim(), ["cpu"] = fbCpu.Text.Trim(), ["ram"] = fbRam.Text.Trim(), ["windows"] = Value(fbWindows),
        ["report"] = fbReport.Text.Replace("\r\n", "\n").Trim(),
    };

    // Filled in once, the first time the tab opens: the game from the build, the PC from Windows.
    async Task FillFeedback()
    {
        if (fbDetected) return;
        fbDetected = true;
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        Select(fbGame, built && Builder.Game(targetBox.Text) == "scarlet" ? "Scarlet" : "Violet", "Violet");
        Select(fbUpdate, built || updateBox.Text != "" ? "Yes" : "No", "Yes");
        Select(fbDlc, (built ? Builder.HasDlc(targetBox.Text) : dlcBox.Text != "") ? "Yes" : "No", "No");
        Select(fbWindows, Feedback.WindowsName(), "Windows 11");
        fbNote.Text = "Reading your PC's hardware …";
        var s = await Feedback.Detect();
        if (fbGpu.Text == "") fbGpu.Text = s.Gpu;
        if (fbCpu.Text == "") fbCpu.Text = s.Cpu;
        if (fbRam.Text == "") fbRam.Text = s.Ram;
        fbNote.Text = "Filled in from your PC. Change anything that is wrong.";
    }

    // ---- Setup

    void PickFile(TextBox box, string filter)
    {
        using var d = new OpenFileDialog { Filter = filter, CheckFileExists = true };
        if (File.Exists(box.Text)) d.InitialDirectory = Path.GetDirectoryName(box.Text);
        if (d.ShowDialog(this) == DialogResult.OK) box.Text = d.FileName;
    }

    void PickFirmware()
    {
        using var d = new FolderBrowserDialog
        {
            Description = "The folder with your console's system files (.nca), e.g. an emulator's nand\\system\\Contents\\registered. " +
                          "Optional: without it an .nsp or .nup uses free fonts (no button icons); an XCI includes " +
                          "the console's fonts.",
            UseDescriptionForTitle = true,
        };
        if (Directory.Exists(firmwareBox.Text)) d.InitialDirectory = firmwareBox.Text;
        if (d.ShowDialog(this) == DialogResult.OK) firmwareBox.Text = d.SelectedPath;
    }

    void PickFolder()
    {
        using var d = new FolderBrowserDialog { Description = "Where should the game go?", UseDescriptionForTitle = true };
        if (Directory.Exists(targetBox.Text)) d.InitialDirectory = targetBox.Text;
        if (d.ShowDialog(this) == DialogResult.OK) targetBox.Text = d.SelectedPath;
    }

    // Messages for what the player can fix before anything runs.
    string? CheckInputs()
    {
        if (!File.Exists(baseBox.Text)) return "Please choose your base game (.xci, .nsp, or .nup).";
        bool nup = baseBox.Text.EndsWith(".nup", StringComparison.OrdinalIgnoreCase);
        bool nsp = baseBox.Text.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase);
        bool xci = baseBox.Text.EndsWith(".xci", StringComparison.OrdinalIgnoreCase);
        if (!nup && !nsp && !xci)
            return "The base game must be an .xci, .nsp, or .nup file.";
        if (firmwareBox.Text != "" && !Builder.FirmwareFound(firmwareBox.Text))
            return "The firmware folder or .zip was not found. Leave it empty to use the free fallback fonts.";
        if (nup && updateBox.Text != "")
            return "The NUP package already supplies the game update. Clear the separate update field.";
        if (!nup && (!File.Exists(updateBox.Text) || !updateBox.Text.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase)))
            return "Please choose the update (.nsp).";
        if (dlcBox.Text != "" && (!File.Exists(dlcBox.Text) || !dlcBox.Text.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase)))
            return "The DLC file was not found or is not an .nsp. Leave the field empty if you have no DLC.";
        // A NUP alone is unencrypted and needs no prod.keys; a typed path must still exist.
        if ((keysBox.Text != "" || Builder.KeysNeeded(baseBox.Text, dlcBox.Text, firmwareBox.Text)) && !File.Exists(keysBox.Text))
            return nup && keysBox.Text == "" ? "A .nup with a DLC or a firmware needs your prod.keys: choose them, or clear "
                                               + "the DLC and firmware fields." : "Please choose your prod.keys.";
        if (targetBox.Text == "") return "Please choose a target folder.";
        return null;
    }

    async Task Build(bool repair)
    {
        string? problem = CheckInputs();
        if (problem != null)
        {
            Show("Setup");
            MessageBox.Show(this, problem, Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        SaveSettings();
        var inputs = new Inputs(baseBox.Text, updateBox.Text, dlcBox.Text, keysBox.Text, targetBox.Text, firmwareBox.Text);
        var elapsedWatch = Stopwatch.StartNew();
        using var elapsedTimer = new System.Windows.Forms.Timer { Interval = 1000 };
        void UpdateElapsed() => elapsedStatus.Text = $"Elapsed {FormatElapsed(elapsedWatch.Elapsed)}";
        elapsedTimer.Tick += (_, _) => UpdateElapsed();
        UpdateElapsed();
        elapsedTimer.Start();
        cancel = new CancellationTokenSource();
        SetBusy(true);
        log.Clear();
        status.ForeColor = Theme.Muted;
        var b = new Builder
        {
            Status = s => BeginInvoke(() => status.Text = s),
            Percent = p => BeginInvoke(() => progress.Value = p),
            Log = s => BeginInvoke(() => { if (log.TextLength > 2_000_000) log.Clear(); log.AppendText(s + Environment.NewLine); }),
        };
        string? error;
        try { error = await b.Run(inputs, repair, cancel.Token); if (error != null && b.InputProblem != null) error = b.InputProblem; }
        catch (OperationCanceledException) { error = "Stopped. The next Build goes on where it stopped."; }
        catch (Exception e) { error = e.Message; }
        finally
        {
            elapsedTimer.Stop();
            elapsedWatch.Stop();
            UpdateElapsed();
        }
        cancel = null;
        SetBusy(false);
        Refresh_();
        if (error == null)
        {
            Builder.NoteBuilt(targetBox.Text);
            status.Text = "Done! Press Play, or use the shortcut in your target folder.";
            status.ForeColor = Theme.Text;
        }
        else
        {
            status.Text = "Error: " + error;
            status.ForeColor = Theme.Error;
            MessageBox.Show(this, "The build did not work:\n\n" + error + "\n\nThe full log is in " +
                            Path.Combine(Builder.Root(inputs.Target), "launcher.log"), Text, MessageBoxButtons.OK,
                            MessageBoxIcon.Error);
        }
    }

    internal static string FormatElapsed(TimeSpan elapsed)
    {
        var hours = ((long)elapsed.TotalHours).ToString("00");
        var minutes = elapsed.Minutes.ToString("00");
        var seconds = elapsed.Seconds.ToString("00");
        return hours + ":" + minutes + ":" + seconds;
    }

    async Task Cleanup()
    {
        if (cancel != null || targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text))) return;
        if (MessageBox.Show(this,
                "This removes generated C, intermediate objects, copied compiler/tool files, and build source files.\n\n"
                + "The game executable, required game data, settings, saves, and shader caches are preserved.\n\n"
                + "A later rebuild will take longer because those files must be unpacked and generated again.",
                "Free disk space?", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            return;

        cleanupCard.Enabled = false;
        log.Clear();
        status.ForeColor = Theme.Muted;
        status.Text = "Cleaning up build-only files …";
        try
        {
            await Task.Run(() => Builder.CleanupBuildFiles(targetBox.Text));
            status.Text = "Build-only files removed. The game, saves, and settings were kept.";
            status.ForeColor = Theme.Text;
        }
        catch (Exception e)
        {
            status.Text = "Could not clean setup files: " + e.Message;
            status.ForeColor = Theme.Error;
            MessageBox.Show(this, e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
        finally
        {
            cleanupCard.Enabled = true;
            Refresh_();
        }
    }

    async Task SteamSetup()
    {
        if (cancel != null) return;
        steamButton.Enabled = false;
        try
        {
            // The artwork follows the edition the launcher shows: the colour choice, or the game in the target
            // folder when the choice is automatic.
            string choice = colour.SelectedIndex >= 0 ? Value(colour) : "auto";
            string target = targetBox.Text;
            string game = choice == "auto" ? (target != "" ? Builder.Game(target) : "unknown") : choice;
            string message = await Task.Run(() => Steam.Setup(target, () => game == "scarlet"));
            MessageBox.Show(this, message, "Steam", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        catch (Exception e)
        {
            MessageBox.Show(this, e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
        finally
        {
            steamButton.Enabled = true;
            Refresh_();
        }
    }

    void SetBusy(bool busy)
    {
        buildButton.Enabled = repairButton.Enabled = cleanupButton.Enabled = steamButton.Enabled = checkUpdate.Enabled = installUpdate.Enabled = !busy;
        cancelButton.Enabled = busy;
        playButton.Enabled = !busy && File.Exists(Builder.Exe(targetBox.Text));
        foreach (var t in new[] { baseBox, updateBox, dlcBox, keysBox, targetBox }) t.ReadOnly = busy;
    }

    // Play, Repair and the colour follow what the target folder holds.
    void Refresh_()
    {
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        playButton.Enabled = cancel == null && built;
        repairButton.Enabled = cancel == null && built;
        buildButton.Enabled = cancel == null;
        cleanupCard.Visible = built;
        cleanupButton.Enabled = cancel == null;
        steamButton.Enabled = cancel == null;
        buildButton.Text = built ? "Rebuild" : "Build";
        if (cancel == null && status.ForeColor == Theme.Muted)
            status.Text = built ? "Ready to play. Rebuild or Repair only when something is missing or after a change."
                                : "Choose your files and a target folder, then press Build.";
        ApplyColour();
        RefreshHome();
    }

    void ApplyColour()
    {
        string choice = colour.SelectedIndex >= 0 ? Value(colour) : "auto";
        if (Program.PreviewColour != null) choice = Program.PreviewColour;   // --colour=scarlet: a look at a palette (design checks)
        string game = choice == "auto" ? (targetBox.Text != "" ? Builder.Game(targetBox.Text) : "unknown") : choice;
        Theme.SetPalette(Theme.PaletteFor(game), this);
        LayoutPageHeader();
        sidebarLogo.Edition = File.Exists(Builder.Exe(targetBox.Text)) ? Theme.Current.Name : "neutral";
        sidebarLogo.Invalidate();
        hero.Invalidate(true);
    }

    void Play()
    {
        string exe = Builder.Exe(targetBox.Text);
        if (!File.Exists(exe)) return;
        DisableOrphanedModList();
        var start = Builder.GameStartInfo(targetBox.Text, hideGameConsole.Checked);
        try
        {
            var game = Process.Start(start);
            if (game != null)
            {
                // Record successful starts for Home and distinguish installations in local reports.
                try { File.AppendAllText(Path.Combine(AppContext.BaseDirectory, "launcher-start.log"),
                    $"{DateTime.Now:O} exe={start.FileName} cwd={start.WorkingDirectory} launched{Environment.NewLine}"); } catch { }
                // the Home page follows the game: its save and team when it ends (the watcher covers saves while it runs)
                game.EnableRaisingEvents = true;
                game.Exited += (_, _) =>
                {
                    try { File.AppendAllText(Path.Combine(AppContext.BaseDirectory, "launcher-start.log"),
                        $"{DateTime.Now:O} exe={start.FileName} exit={game.ExitCode}{Environment.NewLine}"); } catch { }
                    BeginInvoke(() => { RefreshHome(); RefreshSaves(); });
                };
            }
        }
        catch (Exception e)
        {
            try { File.AppendAllText(Path.Combine(AppContext.BaseDirectory, "launcher-start.log"),
                $"{DateTime.Now:O} exe={start.FileName} failed={e.Message}{Environment.NewLine}"); } catch { }
            MessageBox.Show(this,
                $"PokiNative could not start.\n\n{e.Message}\n\nCheck build/game/logs/pokinative.log for game-side details.",
                "Could not start PokiNative",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
        }
        WatchTeam();
    }

    // <profile>	eam.json changes whenever the game saves: the Home page shows the new team at once, without a tab switch.
    FileSystemWatcher? teamWatch;
    void WatchTeam()
    {
        string? profile = ProfileDir();
        if (profile == null || !Directory.Exists(profile)) return;
        if (teamWatch != null && teamWatch.Path == profile) return;
        teamWatch?.Dispose();
        teamWatch = new FileSystemWatcher(profile, "team.json") { NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.FileName };
        FileSystemEventHandler changed = (_, _) => BeginInvoke(async () =>
        {
            await Task.Delay(300);   // the game writes the file and renames it into place
            RefreshHome();
        });
        teamWatch.Changed += changed;
        teamWatch.Created += changed;
        teamWatch.Renamed += (s, e) => changed(s, e);
        teamWatch.EnableRaisingEvents = true;
    }

    // ---- Settings (pokinative.ini next to pokinative.exe)

    bool DeleteUnversionedGameSettings()
    {
        if (Program.DesignCheck || string.IsNullOrWhiteSpace(targetBox.Text)) return true;
        string path = Builder.Ini(targetBox.Text);
        try
        {
            if (!File.Exists(path) || Ini.HasConfigVersion(path)) return true;
            // Deleted before the message so closing the box cannot keep the old file.
            Ini.DeleteIfUnversioned(path);
            MessageBox.Show(this, Ini.UnversionedConfigurationMessage, Text,
                MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return true;
        }
        catch (Exception e)
        {
            MessageBox.Show(this, "Could not remove the old pokinative.ini file. The launcher will close so it cannot use the old settings.\n\n" +
                e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return false;
        }
    }

    void LoadGameSettings()
    {
        defaultGameSettingsSelected = false;
        bool built = targetBox.Text != "" && File.Exists(Builder.Exe(targetBox.Text));
        var ini = new Ini(built ? Builder.Ini(targetBox.Text) : "");
        fullscreen.Checked = (built ? ini.Get("fullscreen") : null) == "1";
        Select(windowSize, built ? ini.Get("window_size") : null, "1920x1080");
        Select(renderScale, built ? ini.Get("output_res") : null, "1920x1080");
        Select(fpsLimit, built ? ini.Get("fps_limit") : null, "60");
        Select(present, built ? ini.Get("vk_present") : null, "mailbox");
        loadingGame = true;
        bool fsr3On = built && ini.Get("fsr3") == "1";
        bool dlssFrameGenOn = int.TryParse(built ? ini.Get("framegen") : null, out int frameGenMode) && frameGenMode >= 2;
        bool fsr3ToWindow = fsr3On && ini.Get("fsr3_out") == "window";
        bool fsr2On = built && !fsr3On && ini.Get("fsr2") == "1";
        Select(antiAliasing, fsr3On ? "3" : fsr2On ? "2" : built ? ini.Get("dlaa") : null, "0");
        string dlssOut = built ? ini.Get("dlss_out") ?? "game" : "game";
        string? savedUpscaler = built ? ini.Get("upscaler") : null;
        if (fsr3ToWindow) savedUpscaler = "fsr3";
        else if (!fsr3On)
        {
            if (fsr2On && ini.Get("fsr2_out") == "window") savedUpscaler = "fsr2";
            else if (dlssOut == "window") savedUpscaler = "dlss";
            else if (dlssOut == "3840x2160") savedUpscaler = "dlss4k";
        }
        Select(upscaler, savedUpscaler, "fsr");
        Select(opMode, built ? ini.Get("operation_mode") : null, "docked");
        Select(dlssModel, built ? ini.Get("dlaa_preset") : null, "5");
        Select(frameGen, built && !fsr3On ? ini.Get("framegen") : null, "0");
        Select(fsr3FrameGen, built && !dlssFrameGenOn ? ini.Get("fsr3_fg") : null, "0");
        fsr3FgNote.Text = built
            ? "Experimental 2x output (one interpolated frame per game-rendered frame). Separate from DLSS; gameplay still needs testing."
            : "";
        loadingGame = false;
        UpdateRows();
        Select(overlay, built ? ini.Get("perf_overlay") : null, "off");
        Select(terrainDetail, built ? ini.Get("terrain_detail") : null, "2");
        Select(clodDetail, built ? ini.Get("clod_detail") : null, "1.5");
        Select(treeDetail, built ? ini.Get("tree_detail") : null, "3");
        Select(treeView, built ? ini.Get("tree_view") : null, "1");
        Select(itemView, built ? ini.Get("item_view") : null, "2");
        Select(cliffDetail, built ? ini.Get("cliff_detail") : null, "2");
        Select(objectDetail, built ? ini.Get("object_detail") : null, "2");
        Select(objectView, built ? ini.Get("field_promotion") : null, "1");
        Select(peopleView, built ? ini.Get("people_view") : null, "48");
        Select(pokemonView, built ? ini.Get("pokemon_view") : null, "auto");
        Select(population, built ? ini.Get("population") : null, "switch");
        Select(peopleShown, built ? CapDetailSetting(ini.Get("people_shown"), 48) : null, "12");
        Select(peopleDetail, built ? CapDetailSetting(ini.Get("people_detail"), 10) : null, "1");
        Select(pokemonDetail, built ? CapDetailSetting(ini.Get("pokemon_detail"), 8) : null, "1");
        Select(ao, built ? ini.Get("ao") : null, "0");
        Select(indirectLight, built ? ini.Get("indirect_light") : null, "0");
        Select(shadowRes, built ? ini.Get("shadow_res") : null, "0");
        string ahead = (built ? ini.Get("acquire_ahead") : null) ?? "1", lazy = (built ? ini.Get("core_lazy") : null) ?? "1";
        Select(stutter, lazy != "0" ? "aggressive" : ahead != "0" ? "standard" : "off", "aggressive");
        Select(runAhead, built ? ini.Get("run_ahead") : null, "0");
        replayAsync.Checked = ((built ? ini.Get("replay_async") : null) ?? "0") == "1";
        safeSubmit.Checked = (built ? ini.Get("submit_defer") : null) == "0";
        keepHotMemory.Checked = (built ? ini.Get("hot_cool") : null) == "0";
        staticColor.Checked = (built ? ini.Get("vk_static_color") : null) == "1";
        noExclusives.Checked = (built ? ini.Get("no_exclusives") : null) == "1";
        noTradeEvo.Checked = (built ? ini.Get("no_trade_evo") : null) == "1";
        sharpness.Value = int.TryParse(built ? ini.Get("sharpness") : null, out int s) ? Math.Clamp(s, 0, 100) : 80;
        foreach (Control c in new Control[] { fullscreen, windowSize, fpsLimit, present, opMode, upscaler, antiAliasing, addDlss, dlssModel, frameGen, addStreamline, fsr3FrameGen, overlay, terrainDetail, clodDetail, treeDetail, treeView, itemView, cliffDetail, objectDetail, objectView, peopleView, pokemonView, population, peopleShown, peopleDetail, pokemonDetail, ao, indirectLight, noExclusives, noTradeEvo, shadowRes, stutter, runAhead, replayAsync, safeSubmit, keepHotMemory, staticColor, sharpness, performancePreset, applyPerformancePreset, saveSettings })
            c.Enabled = built;
        defaultSettings.Enabled = built;
        UpdateAntiAliasingEnabled();
        windowSize.Enabled = built && !fullscreen.Checked;
        renderScale.Enabled = built && Builder.HasRenderScale(targetBox.Text);
        settingsNote.Text = !built ? "Build the game first: the settings belong to its folder."
            : !renderScale.Enabled ? "Render scale needs a Violet 4.0.0 build with the resolution patch." : "";
        DlssStatus();
        FgStatus();
        _ = DetectGpus(built ? Builder.Exe(targetBox.Text) : "", built ? ini.Get("gpu_name") : null);
        if (built) _ = ApplyProbeSettings(Builder.Exe(targetBox.Text));
    }

    void RestoreDefaultGameSettings()
    {
        defaultGameSettingsSelected = true;
        loadingGame = true;
        fullscreen.Checked = false;
        Select(windowSize, "1920x1080", "1920x1080");
        Select(renderScale, "1920x1080", "1920x1080");
        Select(fpsLimit, "60", "60");
        Select(present, "mailbox", "mailbox");
        Select(gpu, "", "");
        Select(opMode, "docked", "docked");
        Select(antiAliasing, "0", "0");
        Select(upscaler, "fsr", "fsr");
        Select(dlssModel, "5", "5");
        Select(frameGen, "0", "0");
        Select(fsr3FrameGen, "0", "0");
        sharpness.Value = 80;
        Select(overlay, "off", "off");
        Select(shadowRes, "0", "0");
        Select(terrainDetail, "2", "2");
        Select(clodDetail, "1.5", "1.5");
        Select(treeDetail, "3", "3");
        Select(treeView, "1", "1");
        Select(itemView, "2", "2");
        Select(cliffDetail, "2", "2");
        Select(objectDetail, "2", "2");
        Select(objectView, "1", "1");
        Select(peopleView, "48", "48");
        Select(pokemonView, "auto", "auto");
        Select(population, "switch", "switch");
        Select(peopleShown, "12", "12");
        Select(peopleDetail, "1", "1");
        Select(pokemonDetail, "1", "1");
        Select(ao, "0", "0");
        Select(indirectLight, "0", "0");
        noExclusives.Checked = false;
        noTradeEvo.Checked = false;
        Select(stutter, "aggressive", "aggressive");
        Select(runAhead, "0", "0");
        replayAsync.Checked = false;
        safeSubmit.Checked = false;
        keepHotMemory.Checked = false;
        staticColor.Checked = false;
        Select(performancePreset, "Balanced", "Balanced");
        loadingGame = false;

        UpdateRows();
        UpdateAntiAliasingEnabled();
        DlssStatus();
        FgStatus();
        UpdateGpuLock();
        windowSize.Enabled = saveSettings.Enabled;
        SaveGameSettings();
    }

    // ---- DLSS Frame Generation: Streamline is downloaded from NVIDIA only after the player accepts its licenses.

    static readonly string[] StreamlineFiles = NvidiaRuntimeInstaller.StreamlineRuntimeNames.ToArray();
    static readonly (string Name, string Url)[] DlssLicenses =
    {
        ("NVIDIA DLSS SDK license", "https://github.com/NVIDIA/DLSS/blob/v310.9.16/LICENSE.txt"),
    };
    static readonly (string Name, string Url)[] FrameGenerationLicenses =
    {
        ("NVIDIA Streamline SDK license", "https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/license.txt"),
        ("NVIDIA DLSS SDK license", "https://github.com/NVIDIA/DLSS/blob/v310.9.16/LICENSE.txt"),
        ("NVIDIA NGX SDK license", "https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/external/ngx-sdk/license.txt"),
        ("NVIDIA Reflex SDK license", "https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/external/reflex-sdk-vk/reflex.license.txt"),
    };
    bool loadingGame;
    bool defaultGameSettingsSelected;
    bool dlssDownloading;
    bool frameGenDownloading;

    static bool HagsOn()
    {
        try
        {
            return Microsoft.Win32.Registry.GetValue(@"HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Control\GraphicsDrivers",
                                                     "HwSchMode", null) is int v && v == 2;
        }
        catch { return false; }
    }

    void FgStatus()
    {
        if (targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text))) { fgNote.Text = ""; return; }
        string dir = Path.GetDirectoryName(Builder.Exe(targetBox.Text))!;
        var missing = StreamlineFiles.Where(f => !File.Exists(Path.Combine(dir, f))).ToList();
        var notes = new List<string>();
        if (missing.Count > 0) notes.Add("Missing next to pokinative.exe: " + string.Join(", ", missing)
                                         + ". Download them directly from NVIDIA with the button (about 320 MiB the first time).");
        if (!File.Exists(DlssPath())) notes.Add("DLSS frame generation also needs nvngx_dlss.dll (Anti-aliasing above).");
        if (!HagsOn()) notes.Add("Turn on Windows' hardware-accelerated GPU scheduling (Settings > System > Display > Graphics) "
                                 + "and restart the PC.");
        fgNote.Text = notes.Count > 0 ? string.Join(" ", notes)
                    : "Ready: DLSS frame generation shows 2 to 4 frames for each one the game renders (NVIDIA RTX 40/50; 3x and 4x: RTX 50). "
                      + "Needs V-Sync off (Frame sync).";
    }

    string DlssPath() => Path.Combine(Path.GetDirectoryName(Builder.Exe(targetBox.Text))!, "nvngx_dlss.dll");

    void DlssStatus()
    {
        if (dlssDownloading || frameGenDownloading) return;
        if (targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text))) { dlssNote.Text = ""; return; }
        if (Value(upscaler) == "fsr3" || Value(antiAliasing) == "3") { dlssNote.Text = ""; return; }
        if (Value(antiAliasing) == "2")
        {
            dlssNote.Text = "AMD FSR 2 is included with PokiNative. Moving Pokémon, foliage and effects may leave trails until their motion is tracked separately.";
            return;
        }
        string dll = DlssPath();
        if (File.Exists(dll))
            dlssNote.Text = $"nvngx_dlss.dll {FileVersionInfo.GetVersionInfo(dll).FileVersion?.Replace(',', '.')} is in place. "
                          + "DLAA smooths edges on NVIDIA RTX cards (about 1 ms per frame); with a DLSS output above "
                          + "1080p, DLSS also sharpens the 3D world to that size (the HUD stays at 1080p).";
        else
            dlssNote.Text = Value(antiAliasing) == "1"
                ? "DLAA needs NVIDIA's nvngx_dlss.dll. Download it with the button above. "
                  + "Without it the game starts with its own anti-aliasing."
                : "NVIDIA DLAA needs an RTX card and NVIDIA's nvngx_dlss.dll. Download it directly from NVIDIA above.";
    }

    async Task DownloadDlss()
    {
        if (dlssDownloading || frameGenDownloading || targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text))) return;
        if (!NvidiaLicenseDialog.ShowFor(this, "NVIDIA DLSS", DlssLicenses)) return;
        dlssDownloading = true;
        UpdateGpuLock();
        try
        {
            string directory = Path.GetDirectoryName(Builder.Exe(targetBox.Text))!;
            string result = await NvidiaRuntimeInstaller.InstallDlssAsync(directory, message => dlssNote.Text = message);
            DlssStatus();
            FgStatus();
            settingsNote.Text = result + " Choose DLAA or DLSS above and save settings to use it.";
        }
        catch (Exception e) { dlssNote.Text = "NVIDIA DLSS operation failed: " + e.Message; }
        finally
        {
            dlssDownloading = false;
            UpdateGpuLock();
        }
    }

    async Task DownloadFrameGeneration()
    {
        if (dlssDownloading || frameGenDownloading || targetBox.Text == "" || !File.Exists(Builder.Exe(targetBox.Text))) return;
        if (!NvidiaLicenseDialog.ShowFor(this, "NVIDIA DLSS Frame Generation", FrameGenerationLicenses)) return;
        frameGenDownloading = true;
        UpdateGpuLock();
        try
        {
            string directory = Path.GetDirectoryName(Builder.Exe(targetBox.Text))!;
            string result = await NvidiaRuntimeInstaller.InstallFrameGenerationAsync(directory, message => fgNote.Text = message);
            FgStatus();
            DlssStatus();
            settingsNote.Text = result + " Choose a frame-generation mode and save settings to use it.";
        }
        catch (Exception e) { fgNote.Text = "NVIDIA Frame Generation setup failed: " + e.Message; }
        finally
        {
            frameGenDownloading = false;
            UpdateGpuLock();
        }
    }

    void SaveGameSettings()
    {
        try
        {
            var ini = new Ini(Builder.Ini(targetBox.Text));
            // A key the ini never had is only written when its value leaves the game's default (Ini.SetDefault):
            // the launcher's fallbacks are the game's own defaults, and a written default would outrank what a
            // newer build or a device profile ships (the Deck's fps_limit=40 lost to a launcher-written 60).
            ini.SetDefault("display", "fullscreen", fullscreen.Checked ? "1" : "0", fullscreen.Checked);
            ini.SetDefault("display", "window_size", Value(windowSize), Value(windowSize) != "1920x1080");
            if (Builder.HasRenderScale(targetBox.Text)) {
                string output = Value(renderScale);
                ini.SetDefault("display", "output_res", output, output != "1920x1080");
                ini.Set("display", "svhost_test", "1"); // also bypasses the unrelated generic HeapDef growth at 1080p
            }
            ini.SetDefault("frame rate", "fps_limit", Value(fpsLimit), Value(fpsLimit) != "60");
            ini.SetDefault("display", "vk_present", Value(present), Value(present) != "mailbox");
            ini.SetDefault("display", "gpu_name", Value(gpu), Value(gpu) != "");
            ini.Set("display", "gpu_index", "");   // clears a stale manual TOTK_GPU_INDEX: both set at once can match no device
            string up = Value(upscaler);
            string aa = Value(antiAliasing);
            bool fsr3 = aa == "3" || up == "fsr3";
            string presentUpscaler = up.StartsWith("dlss") || up == "fsr2" || up == "fsr3" ? "fsr" : up;
            ini.SetDefault("display", "upscaler", presentUpscaler, up != "fsr");
            ini.SetDefault("display", "operation_mode", Value(opMode), Value(opMode) != "docked");
            string dlaa = !fsr3 && aa == "1" ? "1" : "0";
            ini.SetDefault("display", "dlaa", dlaa, dlaa != "0");
            string fsr2 = !fsr3 && aa == "2" ? "1" : "0";
            ini.SetDefault("display", "fsr2", fsr2, fsr2 != "0");
            string fsr2Out = up == "fsr2" ? "window" : "game";
            ini.SetDefault("display", "fsr2_out", fsr2Out, fsr2Out != "game");
            ini.SetDefault("display", "fsr3", fsr3 ? "1" : "0", fsr3);
            string fsr3Out = up == "fsr3" ? "window" : "game";
            ini.SetDefault("display", "fsr3_out", fsr3Out, fsr3Out != "game");
            string dlssOut = up == "dlss" ? "window" : up == "dlss4k" ? "3840x2160" : "game";
            ini.SetDefault("display", "dlss_out", dlssOut, dlssOut != "game");
            ini.SetDefault("display", "dlaa_preset", Value(dlssModel), Value(dlssModel) != "5");
            ini.SetDefault("display", "framegen", Value(frameGen), Value(frameGen) != "0");
            bool useFsr3FrameGen = Value(fsr3FrameGen) != "0" && Value(frameGen) == "0";
            ini.SetDefault("display", "fsr3_fg", useFsr3FrameGen ? "1" : "0", useFsr3FrameGen);
            ini.SetDefault("display", "sharpness", sharpness.Value.ToString(), (int)sharpness.Value != 80);
            ini.SetDefault("display", "perf_overlay", Value(overlay), Value(overlay) != "off");
            ini.SetDefault("display", "terrain_detail", Value(terrainDetail), Value(terrainDetail) != "2");
            ini.SetDefault("display", "clod_detail", Value(clodDetail), Value(clodDetail) != "1.5");
            ini.SetDefault("display", "tree_detail", Value(treeDetail), Value(treeDetail) != "3");
            ini.SetDefault("display", "tree_view", Value(treeView), Value(treeView) != "1");
            ini.SetDefault("display", "item_view", Value(itemView), Value(itemView) != "2");
            ini.SetDefault("display", "cliff_detail", Value(cliffDetail), Value(cliffDetail) != "2");
            ini.SetDefault("display", "object_detail", Value(objectDetail), Value(objectDetail) != "2");
            ini.SetDefault("display", "field_promotion", Value(objectView), Value(objectView) != "1");
            ini.SetDefault("display", "people_view", Value(peopleView), Value(peopleView) != "48");
            ini.SetDefault("display", "pokemon_view", Value(pokemonView), Value(pokemonView) != "auto");
            ini.SetDefault("display", "population", Value(population), Value(population) != "switch");
            ini.SetDefault("display", "people_shown", Value(peopleShown), Value(peopleShown) != "12");
            ini.SetDefault("display", "people_detail", Value(peopleDetail), Value(peopleDetail) != "1");
            ini.SetDefault("display", "pokemon_detail", Value(pokemonDetail), Value(pokemonDetail) != "1");
            ini.SetDefault("display", "ao", Value(ao), Value(ao) != "0");
            ini.SetDefault("display", "indirect_light", Value(indirectLight), Value(indirectLight) != "0");
            ini.SetDefault("display", "shadow_res", Value(shadowRes), Value(shadowRes) != "0");
            ini.SetDefault("display", "no_exclusives", noExclusives.Checked ? "1" : "0", noExclusives.Checked);
            ini.SetDefault("display", "no_trade_evo", noTradeEvo.Checked ? "1" : "0", noTradeEvo.Checked);
            string level = Value(stutter);
            ini.SetDefault("performance", "acquire_ahead", level == "off" ? "0" : "1", level != "aggressive");
            ini.SetDefault("performance", "core_lazy", level == "aggressive" ? "1" : "0", level != "aggressive");
            string guard = ini.Get("readback_guard") == "0" ? "0" : "1";   // 1 is the runtime default: keep an opt-out line, write nothing fresh
            ini.SetDefault("performance", "readback_guard", guard, guard == "0");
            ini.SetDefault("compatibility", "submit_defer", safeSubmit.Checked ? "0" : "1", safeSubmit.Checked);
            ini.SetDefault("compatibility", "hot_cool", keepHotMemory.Checked ? "0" : "300", keepHotMemory.Checked);
            ini.SetDefault("compatibility", "vk_static_color", staticColor.Checked ? "1" : "0", staticColor.Checked);
            ini.SetDefault("performance", "run_ahead", Value(runAhead), Value(runAhead) != "0");
            ini.SetDefault("performance", "replay_async", replayAsync.Checked ? "1" : "0", replayAsync.Checked);
            string? warning = ini.SaveWithSettingsLog(Path.Combine(Builder.Root(targetBox.Text), "launcher.log"));
            settingsNote.Text = warning ?? "Saved. They apply the next time the game starts.";
        }
        catch (Exception e) { settingsNote.Text = "Could not save: " + e.Message; }
    }

    // ---- Update

    async Task CheckUpdate()
    {
        if (Program.FromRecompLauncher) return;   // RecompLauncher installs the updates
        checkUpdate.Enabled = false;
        updateStatus.Text = "Checking …";
        try
        {
            release = await Updater.Latest(CancellationToken.None);
            if (release == null) updateStatus.Text = "No releases published yet.";
            else if (Updater.Newer(release))
            {
                updateStatus.Text = $"Version {release.Version.ToString(3)} is available.";
                installUpdate.Visible = true;
                notes.Text = release.Notes.Replace("\n", Environment.NewLine);
                notes.Visible = release.Notes.Trim() != "";
            }
            else updateStatus.Text = $"You have the newest version ({Program.DisplayVersion}).";
        }
        catch (Exception e) { updateStatus.Text = "Could not check for updates: " + e.Message; }
        checkUpdate.Enabled = true;
    }

    async Task InstallUpdate()
    {
        if (release == null || Program.FromRecompLauncher) return;
        installUpdate.Enabled = checkUpdate.Enabled = false;
        updateStatus.Text = "Downloading …";
        try
        {
            SaveSettings();
            await Updater.Install(release, CancellationToken.None);
            Close();
        }
        catch (Exception e)
        {
            updateStatus.Text = "The update failed: " + e.Message;
            installUpdate.Enabled = checkUpdate.Enabled = true;
        }
    }

    // ---- remembered choices

    record Saved(string Base, string Update, string Dlc, string Keys, string Target, string? Colour, string? Firmware = null,
                 bool HideGameConsole = false);

    bool loading;   // LoadSettings fills the controls: their change events must not save half-filled settings

    void LoadSettings()
    {
        string launcherPath = Environment.ProcessPath ?? Path.Combine(AppContext.BaseDirectory, "PokiNative-Launcher.exe");
        var profile = LauncherSettingsProfile.Create(launcherPath, LegacySettingsDirectory);
        if (profile.NeedsChoice && !Program.DesignCheck)
        {
            string message = $"Existing launcher settings were found at:\n{profile.LegacyFile}\n\n" +
                "Yes: use those shared settings.\n" +
                $"No: start fresh with per-launcher settings at:\n{profile.LocalSettingsFile}\n\n" +
                "For a separate game build, choose a separate target folder.";
            bool useLegacy = MessageBox.Show(this, message, "Use existing launcher settings?",
                MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes;
            settingsFile = profile.Select(useLegacy);
        }
        else
        {
            settingsFile = profile.Resolve();
        }
        freshSettingsProfile = profile.IsFreshSelected;

        loading = true;
        Select(colour, "auto", "auto");
        try
        {
            var s = JsonSerializer.Deserialize<Saved>(File.ReadAllText(settingsFile));
            if (s != null)
            {
                (baseBox.Text, updateBox.Text, dlcBox.Text, keysBox.Text, targetBox.Text) = (s.Base, s.Update, s.Dlc, s.Keys, s.Target);
                firmwareBox.Text = s.Firmware ?? "";
                Select(colour, s.Colour, "auto");
                hideGameConsole.Checked = s.HideGameConsole;
            }
        }
        catch { }
        loading = false;
        // Started from the target folder (the copy a build puts there): that folder is the target.
        string here = Path.GetDirectoryName(Environment.ProcessPath ?? "") ?? "";
        string? repo = Program.FindRepository(AppContext.BaseDirectory);
        if (repo != null) targetBox.Text = repo; // preview2 uses the current repo; changing Target folder still works
        else if (!freshSettingsProfile && here != "" && File.Exists(Builder.Exe(here))) targetBox.Text = here;
    }

    void SaveSettings()
    {
        if (settingsFile == "") return;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(settingsFile)!);
            File.WriteAllText(settingsFile, JsonSerializer.Serialize(new Saved(baseBox.Text, updateBox.Text, dlcBox.Text,
                                                                                 keysBox.Text, targetBox.Text, Value(colour),
                                                                                 firmwareBox.Text, hideGameConsole.Checked)));
        }
        catch (Exception e) { MessageBox.Show(this, "Could not save launcher settings. Your changes will not be remembered.\n\n" + e.Message,
                                             Text, MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }
}
