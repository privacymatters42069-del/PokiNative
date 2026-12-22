"""Check what a launcher build depends on, before a release, without building anything.

The launcher is how the game is played, so a mistake on that path reaches every player at once and usually cannot be
undone from inside the launcher. The checks here are the ones that have actually gone wrong (docs/launcher-checks.md
has the story of each):

  settings   every key the runtime reads with cfg_value / cfg_int / cfg_double / cfg_bool has a row in the settings
             table of runtime/cfg.c. Without one those four kill the game the moment the environment variable is
             unset - which is every launcher start, and never a command-line test.
  keys       every key the launcher writes to pokinative.ini, and every row of the table, is in cfg.c's `known` list.
  tools      every script the build runs exists, and imports with Python's isolated mode, which is how a build
             started by the launcher may run: a script that imports a neighbour without saying where it lives
             compiles for an hour and then stops.
  toolchain  the executables the build calls are the ones toolchain_msys2.TOOLS checks for, so an interrupted
             toolchain download is noticed instead of being remembered as complete.
  payload    the files a built game needs are ones tools/make_launcher.py puts into the release.

    .venv\\Scripts\\python tools\\check_launcher.py

It prints one line per check and exits non-zero if any failed. Reads this repository only, no game data.
"""

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNTIME = ROOT / 'runtime'
LAUNCHER = ROOT / 'launcher'

# What the runtime's four strict readers are called with, and the three tables of runtime/cfg.c.
STRICT = re.compile(r'\bcfg_(?:value|int|double|bool)\("TOTK_([A-Z_0-9]+)"\)')
META_ROW = re.compile(r'\{"([A-Z_0-9]+)",\s*"[^"]*",\s*(?:"[^"]*"|NULL),\s*(?:LIVE|RESTART)\}')
SECTION_ROW = re.compile(r'\{"([A-Z_0-9]+)",\s*"(display|language|audio|input|performance|diagnostics|compatibility|mods)"\}')
INI_SET = re.compile(r'ini\.Set(?:Default)?\("([a-z]+)",\s*"([a-z_0-9]+)"')
# A path under the toolchain's bin: how the build names an executable it calls.
UCRT_EXE = re.compile(r"UCRT\s*/\s*'([A-Za-z0-9._+-]+\.exe)'")
# Named in the build but never by a launcher build: llvm-ar serves --make-lib and llvm-windres --toolchain, both
# developer options. MSYS2's clang package does not even ship llvm-ar, so demanding it would fail a sound toolchain.


def cfg_tables():
    text = (RUNTIME / 'cfg.c').read_text(encoding='utf-8')
    known = re.search(r'static const char \*const known\[\] = \{(.*?)\n\};', text, re.S)
    names = set(re.findall(r'"([A-Z_0-9]+)"', known.group(1))) if known else set()
    metas = re.search(r'static const CfgMeta metas\[\] = \{(.*?)\n\};', text, re.S)
    sections = re.search(r'sections\[\] = \{(.*?)\n\};', text, re.S)
    return (names,
            set(META_ROW.findall(metas.group(1))) if metas else set(),
            dict(SECTION_ROW.findall(sections.group(1))) if sections else {})


def cfg_defaults():
    text = (RUNTIME / 'cfg.c').read_text(encoding='utf-8')
    metas = re.search(r'static const CfgMeta metas\[\] = \{(.*?)\n\};', text, re.S)
    return dict(re.findall(r'\{"([A-Z_0-9]+)",\s*"([^"]*)"', metas.group(1))) if metas else {}


def strict_reads():
    """{key: [files]} for every key read with one of the four readers that need a row."""
    out = {}
    for p in sorted(RUNTIME.rglob('*.c')):
        for key in STRICT.findall(p.read_text(encoding='utf-8', errors='replace')):
            out.setdefault(key, []).append(p.name)
    return out


def launcher_keys():
    """{key: section} for every key the launcher writes to pokinative.ini."""
    out = {}
    for directory in (LAUNCHER, ROOT / 'launcher-linux'):
        for p in sorted(directory.glob('*.cs')):
            for section, key in INI_SET.findall(p.read_text(encoding='utf-8', errors='replace')):
                out[key] = section
    return out


def build_tools():
    """The scripts tools/setup_build.py runs, by path."""
    text = (ROOT / 'tools' / 'setup_build.py').read_text(encoding='utf-8')
    return sorted(set(re.findall(r"'(tools/[a-z_0-9]+\.py)'", text)))


def build_exes():
    """The executables under the toolchain's bin that the build names."""
    out = set()
    for name in ('build_game.py', 'lift.py', 'build_shaders.py'):
        p = ROOT / 'tools' / name
        if not p.is_file():
            continue
        text = p.read_text(encoding='utf-8')
        out |= set(UCRT_EXE.findall(text))
        out |= {f'{t}.exe' for t in re.findall(r"find_tool\('([a-z.+-]+)'", text)}
    return out - {'llvm-ar.exe', 'llvm-windres.exe'}


def nvidia_runtime_problems():
    installer = (LAUNCHER / 'NvidiaRuntimeInstaller.cs').read_text(encoding='utf-8')
    runtime = (RUNTIME / 'vk_slfg.cpp').read_text(encoding='utf-8')
    needs = re.search(r'static const wchar_t \*const need\[\]\s*=\s*\{(.*?)\};', runtime, re.S)
    downloads = re.search(r'static readonly PinnedFile\[\] StreamlineRuntime\s*=\s*\{(.*?)\n    \};',
                          installer, re.S)
    licenses = re.search(r'static readonly PinnedFile\[\] StreamlineLicenses\s*=\s*\{(.*?)\n    \};',
                         installer, re.S)
    if not needs or not downloads or not licenses:
        return ['runtime requirements or installer manifest could not be read']

    required = set(re.findall(r'L"([^"]+\.dll)"', needs.group(1)))
    runtime_files = re.findall(
        r'new\("([^"]+\.dll)", "bin/x64/[^"]+",\s*\d+,\s*"([A-F0-9]{64})"\)',
        downloads.group(1))
    license_files = re.findall(
        r'new\("([^"]+\.txt)", "[^"]+",\s*\d+,\s*"([A-F0-9]{64})"\)',
        licenses.group(1))
    problems = []
    if required != {name for name, _ in runtime_files}:
        problems.append('Streamline DLL download list does not match vk_slfg.cpp requirements')
    if len(runtime_files) != len(required):
        problems.append('Streamline DLL manifest has duplicate or unpinned entries')
    if len(license_files) != 3 or len({name for name, _ in license_files}) != 3:
        problems.append('Streamline license manifest must pin all three license files')
    for name in ('StreamlineSize', 'StreamlineSha256', 'DlssSize', 'DlssSha256',
                 'DlssLicenseSize', 'DlssLicenseSha256'):
        if not re.search(rf'\b{name}\s*=', installer):
            problems.append(f'{name} is missing')
    main_form = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    for product in ('NVIDIA DLSS Frame Generation', 'NVIDIA DLSS'):
        if not re.search(rf'NvidiaLicenseDialog\.ShowFor\(this, "{re.escape(product)}"', main_form):
            problems.append(f'{product} download has no explicit license-acceptance step')
    return problems


def left_out(paths):
    """The paths of the list that tools/make_launcher.py would not put into payload.zip.

    It excludes launcher files embedded in the executable, workflow/staging files, and local or generated build output.
    """
    excluded = ('launcher/', '.github/', '.staging/', '.githooks/docs/', '.githooks/licenses/',
                'tools/xlate/bin/', 'tools/xlate/obj/')
    out = [p for p in paths if p.startswith(excluded)]
    if paths:
        r = subprocess.run(['git', 'check-ignore', '--stdin'], cwd=ROOT, input='\n'.join(paths),
                           capture_output=True, text=True)
        out += [p for p in r.stdout.splitlines() if p and p not in out]
    return out


def game_start_paths():
    # The build bakes its data paths in at build time (issue #62): a launcher that starts the game without
    # --exefs/--romfs/--profile breaks the moment the folder moves. Both launchers pass the paths they resolve.
    windows = (LAUNCHER / 'Builder.cs').read_text(encoding='utf-8')
    linux = (ROOT / 'launcher-linux' / 'Services.cs').read_text(encoding='utf-8')
    problems = []
    start = re.search(r'public static ProcessStartInfo GameStartInfo\(string target\)\s*\{.*?return start;',
                      windows, re.S)
    if not start:
        return ['Builder.cs: GameStartInfo is not a block ending in "return start" any more']
    for flag in ('--exefs', '--romfs', '--profile'):
        if flag not in start.group(0):
            problems.append(f'Windows GameStartInfo does not pass {flag}')
    if 'Path.Combine(root' not in start.group(0):
        problems.append('Windows GameStartInfo does not build the paths from the install root')
    start = re.search(r'public static ProcessStartInfo StartInfo\(string root[^)]*\)\s*\{.*?return start;', linux, re.S)
    if not start:
        return ['Services.cs: StartInfo is not a block ending in "return start" any more']
    for flag in ('--exefs', '--romfs', '--profile'):
        if flag not in start.group(0):
            problems.append(f'Linux StartInfo does not pass {flag}')
    runtime_main = (RUNTIME / 'main.c').read_text(encoding='utf-8')
    for probe in ('../../game/extracted/update/exefs', '../../game/romfs', '../profile'):
        if probe not in runtime_main:
            problems.append(f'runtime/main.c no longer probes the moved-folder layout {probe}')
    return problems


def shortcut_icon_problems():
    builder = (LAUNCHER / 'Builder.cs').read_text(encoding='utf-8')
    project = (LAUNCHER / 'PokiNativeLauncher.csproj').read_text(encoding='utf-8')
    problems = []
    for edition in ('violet', 'scarlet'):
        if not (LAUNCHER / 'assets' / f'icon-{edition}.png').is_file():
            problems.append(f'the {edition} shortcut icon asset is missing')
    if '<EmbeddedResource Include="assets/*.png" LogicalName="%(Filename)%(Extension)" />' not in project:
        problems.append('the edition icon PNGs are not embedded in the Windows launcher')
    for expected in (
        'string edition = Game(target) == "scarlet" ? "scarlet" : "violet";',
        'File.WriteAllBytes(iconPath, EditionIcon(edition));',
        'lnk.IconLocation = Path.GetFullPath(iconPath) + ",0";',
        'GetManifestResourceStream($"icon-{edition}.png")',
    ):
        if expected not in builder:
            problems.append(f'Windows shortcut icon setup is missing: {expected}')
    return problems


def steam_artwork_problems():
    problems = []
    for edition in ('violet', 'scarlet'):
        for asset in (f'banner-{edition}.jpg', f'logo-{edition}.png', f'icon-{edition}.png'):
            if not (LAUNCHER / 'assets' / asset).is_file():
                problems.append(f'the {edition} Steam artwork asset {asset} is missing')
    marker = 'internal static VdfMap ParseVdf(byte[] data, string origin)'
    tails = {}
    for platform, path in (('Linux', ROOT / 'launcher-linux' / 'Steam.cs'),
                           ('Windows', LAUNCHER / 'Steam.cs')):
        source = path.read_text(encoding='utf-8')
        tails[platform] = source[source.index(marker):]
        # Steam keeps the shortcut list in memory and rewrites shortcuts.vdf on exit, and grid files only show
        # for the id the library computes from the exe and display name; these are the parts that silently
        # break both.
        for expected in (
            'return "Steam is running. Close Steam',
            'uint gridId = entry != null && entry.Find("appid") is VdfNumber stored',
            'File.Copy(shortcutsPath, shortcutsPath + ".pokinative-backup", true)',
            '(double focalX, double focalY) = isScarlet ? (0.72, 0.4) : (0.28, 0.3);',
            'RenderCrop(banner, 600, 900, Path.Combine(gridDir, id + "p.png"), focalX, focalY)',
            'RenderCrop(banner, 1920, 620, Path.Combine(gridDir, id + "_hero.png"), focalX, focalY)',
            'RenderCrop(banner, 920, 430, Path.Combine(gridDir, id + ".png"), focalX, focalY)',
            'CopyAsset("logo-" + edition + ".png", Path.Combine(gridDir, id + "_logo.png"))',
            'string icon = Path.Combine(gridDir, id + "_icon.png");',
        ):
            if expected not in source:
                problems.append(f'{platform} Steam artwork setup is missing: {expected}')
        folder = 'iconDir' if platform == 'Linux' else 'gridDir'
        if (f'string iconPath = Path.Combine({folder}, id + "_icon.png");' not in source
                or 'entry.Set("icon", iconPath);' not in source):
            problems.append(f'{platform} shortcut needs an unquoted grid icon path')
        if 'portrait capsule, wide banner, hero background, logo, and icon' not in source:
            problems.append(f'{platform} Steam result message does not use the grid files\' Steam names')
        if 'entry.Set("appid", new VdfNumber(0x02, unchecked((int)gridId)));' not in source:
            problems.append(f'{platform} new shortcuts do not carry the appid field Steam itself writes')
        if 'string.Equals(pair.Key, key, StringComparison.OrdinalIgnoreCase)' not in source:
            problems.append(f'{platform} VDF keys are matched case-sensitively, unlike Steam\'s rewrites')
        if 'logoPosition' not in source:
            problems.append(f'{platform} artwork does not write the logo position Steam needs to show the logo')
        if 'Path.GetFileName(profile) != "0"' not in source:
            problems.append(f'{platform} Steam setup does not skip the accountless userdata/0 cache profile')
    if tails['Linux'] != tails['Windows']:
        # The Linux self-check pins the binary VDF code byte for byte against Python's vdf library; the Windows
        # launcher has no self-check, so its copy must stay identical to stay correct.
        problems.append('the Windows binary VDF code diverged from the Linux one the self-check pins')
    window = (ROOT / 'launcher-linux' / 'MainWindow.cs').read_text(encoding='utf-8')
    main_form = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    if 'Action("Set up Steam shortcut and artwork", SteamSetup)' not in window:
        problems.append('Linux Steam button is missing: Action("Set up Steam shortcut and artwork", SteamSetup)')
    if 'Apply(root, launcherExe, scarlet)' not in (ROOT / 'launcher-linux' / 'Steam.cs').read_text(encoding='utf-8'):
        problems.append('Linux Steam setup does not pass the launcher path on to every Steam installation')
    if 'Path.Combine(state.Target, "PokiNative-Linux-Launcher.AppImage")' not in window:
        problems.append('Linux Steam button does not prefer the pinned launcher beside the game')
    if 'steamButton = Theme.Button("Set up Steam shortcut and artwork", glyph: Theme.GlyphSetup)' not in main_form:
        problems.append('Windows Steam button is missing')
    if 'Steam.Setup(target, () => game == "scarlet")' not in main_form:
        problems.append('Windows Steam button does not follow the shown edition')
    windows = (LAUNCHER / 'Steam.cs').read_text(encoding='utf-8')
    if ('File.Exists(Builder.Exe(target))' not in windows
            or r'--play --target \"{target}\"' not in windows
            or 'Path.Combine(target, "PokiNative-Launcher.exe")' not in windows
            or 'string target = targetBox.Text;' not in main_form):
        problems.append('Windows Steam setup must use the selected installation')
    saves = (LAUNCHER / 'SavesPage.cs').read_text(encoding='utf-8')
    if 'importSave.Enabled = built;' not in saves:
        problems.append('Windows save import cannot show its first-run guidance')
    if 'Steam.StartHeadless();' not in (ROOT / 'launcher-linux' / 'SelfCheck.cs').read_text(encoding='utf-8'):
        problems.append('the self-check does not start the Steam artwork rendering headlessly')
    return problems


def settings_dropdown_problems():
    source = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    problems = []
    for expected in (
        "int index = FindOptionIndex(items, f.Value);",
        "Select(c, items[index].Value, fallback);",
        "int i = FindOptionIndex(items, value ?? fallback);",
        "char.IsWhiteSpace(c)",
        ".Replace('×', 'x').ToLowerInvariant()",
    ):
        if expected not in source:
            problems.append(f'Windows settings dropdown matching is missing: {expected}')

    def normalize(value):
        return ''.join(value.split()).replace('×', 'x').casefold()

    for probed, option in (
        ('1920 x 1080', '1920x1080'),
        ('1920 × 1080', '1920x1080'),
        (' 60 ', '60'),
        ('DOCKED', 'docked'),
        ('0', '0'),
    ):
        if normalize(probed) != normalize(option):
            problems.append(f'Equivalent setting values do not match: {probed!r} and {option!r}')
    return problems


def build_elapsed_problems():
    source = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    build = re.search(r'async Task Build\(bool repair\)\s*\{(.*?)\n\s*(?:internal\s+)?static string FormatElapsed', source, re.S)
    if not build:
        return ['Build method or elapsed formatter is missing']
    problems = []
    for expected in (
        'var elapsedWatch = Stopwatch.StartNew();',
        'using var elapsedTimer = new System.Windows.Forms.Timer { Interval = 1000 };',
        'elapsedTimer.Tick += (_, _) => UpdateElapsed();',
        'elapsedTimer.Start();',
        'elapsedTimer.Stop();',
        'elapsedWatch.Stop();',
        'UpdateElapsed();',
    ):
        if expected not in build.group(1):
            problems.append(f'Build elapsed timer is missing: {expected}')
    for expected in (
        'readonly Label elapsedStatus = Theme.Label("", 9.5f, muted: true);',
        'elapsedStatus.AutoSize = false;',
        'elapsedStatus.Text = $"Elapsed {FormatElapsed(elapsedWatch.Elapsed)}";',
        'elapsedStatus.Anchor = AnchorStyles.Top | AnchorStyles.Right;',
        'status.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;',
    ):
        if expected not in source:
            problems.append(f'Build elapsed display is missing: {expected}')
    return problems


def build_phase_timing_problems():
    source = (LAUNCHER / 'Builder.cs').read_text(encoding='utf-8')
    run = re.search(r'public async Task<string\?> Run\(Inputs inp, bool repair, CancellationToken cancel\)\s*\{(.*?)\n\s*// The launcher next', source, re.S)
    if not run:
        return ['Builder.Run method is missing']
    body = run.group(1)
    problems = []
    for expected in (
        'timing.Start("payload_unpack");',
        'timing.Start("python_setup");',
        'timing.Start("build_planning");',
        'timing.Start(parts[3]);',
        'timing.Start("build_finalize");',
        'timing.Start("launcher_install");',
        'timing.Finish("failed");',
        'cancel.IsCancellationRequested ? "cancelled" : "failed"',
    ):
        if expected not in body:
            problems.append(f'Build phase timing is missing: {expected}')
    for expected in (
        'TIMING phase={currentPhase} duration_ms={phaseWatch.ElapsedMilliseconds} outcome={phaseOutcome}',
        'TIMING phase=launcher_total duration_ms={totalWatch.ElapsedMilliseconds} outcome={finalOutcome}',
    ):
        if expected not in source:
            problems.append(f'Build timing log format is missing: {expected}')
    return problems


def updater_asset_problems():
    source = (LAUNCHER / 'Updater.cs').read_text(encoding='utf-8')
    expected = 'const string Asset = "PokiNative-Launcher.exe";'
    return [] if expected in source else ['Windows updater does not look for the published release asset']


def performance_preset_problems():
    source = (LAUNCHER / 'PerformancePresets.cs').read_text(encoding='utf-8')
    windows = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    linux_project = (ROOT / 'launcher-linux' / 'PokiNativeLauncher.Linux.csproj').read_text(encoding='utf-8')
    linux = (ROOT / 'launcher-linux' / 'MainWindow.cs').read_text(encoding='utf-8')
    problems = []
    for name in ('Balanced', 'Performance', 'Quality'):
        if f'"{name}" =>' not in source:
            problems.append(f'{name} preset is missing')
            continue
        match = re.search(rf'"{name}" => new\(([^)]*)\)', source)
        if match is None or match.group(1).rsplit(',', 1)[-1].strip() != '"1"':
            problems.append(f'{name} preset does not select one run-ahead submission')
    for platform, text in (('Windows', windows), ('Linux', linux)):
        if 'PerformancePresets.Get(' not in text or 'Click Save settings to apply' not in text:
            problems.append(f'{platform} launcher does not apply presets without saving automatically')
        if 'Resolution, upscaling, FPS and frame generation stay unchanged' not in text:
            problems.append(f'{platform} preset note does not describe the settings it preserves')
    if '../launcher/PerformancePresets.cs' not in linux_project:
        problems.append('Linux launcher does not include the shared preset definitions')
    if 'NvidiaPerformancePreset' in windows or 'SettingRow(grid, "NVIDIA preset"' in windows:
        problems.append('Windows launcher still exposes NVIDIA presets')
    for control in ('aa.Controls.Add(antiAliasing)', 'SettingRow(grid, "Upscaling", upscaler)',
                    'fg.Controls.Add(frameGen)'):
        if control not in windows:
            problems.append(f'Windows launcher is missing a manual graphics control: {control}')
    return problems


def f1_menu_preset_problems():
    menu = (RUNTIME / 'ui' / 'menu.cpp').read_text(encoding='utf-8')
    shared = (LAUNCHER / 'PerformancePresets.cs').read_text(encoding='utf-8')
    problems = []
    graphics_start = menu.find('static void tab_graphics(float scale)')
    settings_start = menu.find('static void tab_settings(float scale)')
    controls_start = menu.find('static void tab_controls(float scale)')
    advanced_start = menu.find('static void tab_advanced(float scale)')
    if min(graphics_start, settings_start, controls_start, advanced_start) < 0:
        return ['F1 Graphics, Gameplay/Settings, Controls, or Advanced tab is missing']

    graphics = menu[graphics_start:settings_start]
    settings = menu[settings_start:controls_start]
    controls = menu[controls_start:advanced_start]
    ui_text = (RUNTIME / 'ui_text.c').read_text(encoding='utf-8')
    if '[UI_MENU_TAB_GAME] = "Gameplay"' not in ui_text:
        problems.append('F1 Settings tab is not labelled Gameplay')
    for label in ('UI_MENU_PRESET_BALANCED', 'UI_MENU_PRESET_PERFORMANCE', 'UI_MENU_PRESET_QUALITY'):
        if label not in settings:
            problems.append(f'F1 Gameplay/Settings tab is missing {label}')
    if 'opt_choice("TOTK_PERF_OVERLAY"' not in settings:
        problems.append('F1 Performance overlay is not in the Gameplay/Settings tab')
    if 'TOTK_PERF_OVERLAY' in controls:
        problems.append('F1 Performance overlay is still in the Controls tab')

    for label in ('UI_MENU_PRESET_DLSS', 'UI_MENU_PRESET_DLAA', 'UI_MENU_GROUP_NVIDIA_PRESETS'):
        if label in graphics or label in settings:
            problems.append(f'F1 still exposes an NVIDIA preset: {label}')
    for control in ('opt_choice("TOTK_DLAA"', 'opt_choice_list("TOTK_DLSS_OUT"',
                    'opt_choice_list("TOTK_FRAMEGEN"'):
        if control not in graphics:
            problems.append(f'F1 Graphics tab is missing a manual NVIDIA control: {control}')

    csharp_rows = dict((name, re.findall(r'"([^"]+)"', values))
                       for name, values in re.findall(
                           r'"(Balanced|Performance|Quality)"\s*=>\s*new\(([^)]*)\)', shared))
    runtime_rows = {
        key: re.findall(r'"([^"]+)"', values)
        for key, values in re.findall(r'\{"(TOTK_[A-Z_]+)",\s*\{([^}]+)\}\}', menu)
    }
    value_indexes = {
        'TOTK_SHADOW_RES': 0, 'TOTK_AO': 1, 'TOTK_INDIRECT_LIGHT': 2,
        'TOTK_POPULATION': 3, 'TOTK_PEOPLE_SHOWN': 4, 'TOTK_PEOPLE_DETAIL': 5,
        'TOTK_POKEMON_DETAIL': 6,
    }
    expected_names = ('Balanced', 'Performance', 'Quality')
    if any(len(csharp_rows.get(name, [])) != 9 for name in expected_names):
        problems.append('Shared launcher preset values could not be read')
    else:
        for key, index in value_indexes.items():
            expected = [csharp_rows[name][index] for name in expected_names]
            if runtime_rows.get(key) != expected:
                problems.append(f'F1 preset values do not match the launcher for {key}')
        stutter_values = {'off': ('0', '0'), 'standard': ('0', '1'), 'aggressive': ('1', '1')}
        for key, component in (('TOTK_CORE_LAZY', 0), ('TOTK_ACQUIRE_AHEAD', 1)):
            expected = [stutter_values.get(csharp_rows[name][7], ('?', '?'))[component]
                        for name in expected_names]
            if runtime_rows.get(key) != expected:
                problems.append(f'F1 preset values do not match the launcher for {key}')

    return problems


def f1_developer_logging_problems():
    menu = (RUNTIME / 'ui' / 'menu.cpp').read_text(encoding='utf-8')
    config = (RUNTIME / 'cfg.c').read_text(encoding='utf-8')
    runtime = (RUNTIME / 'main.c').read_text(encoding='utf-8')
    fatal = (RUNTIME / 'dispatch.c').read_text(encoding='utf-8')
    texts = (RUNTIME / 'ui_text.c').read_text(encoding='utf-8')
    problems = []
    start = menu.find('static void tab_developer(float scale)')
    end = menu.find('static void tab_logs(float scale)', start)
    if start < 0 or end < 0:
        return ['F1 Developer tab is missing']
    developer = menu[start:end]
    if 'TAB_DEVELOPER' not in menu or 'case TAB_DEVELOPER: tab_developer(scale); break;' not in menu:
        problems.append('F1 Developer tab is not connected to the tab bar')
    if 'opt_toggle("TOTK_LOGGING", UI_MENU_LOGGING, UI_MENU_LOGGING_DESC)' not in developer:
        problems.append('F1 Developer tab is missing the runtime logging toggle')
    if '{"LOGGING", "1", "0|1", LIVE}' not in config or '{"LOGGING", "diagnostics"}' not in config:
        problems.append('Runtime logging is not a live, default-on diagnostics setting')
    if 'log_ensure_file();' not in runtime or 'if (!log_enabled()) return;' not in runtime:
        problems.append('Routine runtime logging is not gated by the logging setting')
    if 'rt_log_force(' not in fatal or 'rt_logf_force(' not in runtime:
        problems.append('Fatal and crash reports do not bypass the runtime logging toggle')
    if '[UI_MENU_TAB_DEVELOPER] = "Developer"' not in texts or '[UI_MENU_TAB_DEVELOPER] = "Разработчик"' not in texts:
        problems.append('F1 Developer tab is missing English or Russian text')
    return problems


def game_build_overlay_problems():
    menu = (RUNTIME / 'ui' / 'menu.cpp').read_text(encoding='utf-8')
    ui_text = (RUNTIME / 'ui_text.c').read_text(encoding='utf-8')
    full_start = menu.find('static void perf_full_draw(')
    fps_start = menu.find('static void perf_draw(')
    frame_start = menu.find('extern "C" int menu_overlay_frame(')
    if min(full_start, fps_start, frame_start) < 0:
        return ['performance overlay drawing functions are missing']
    full = menu[full_start:fps_start]
    fps = menu[fps_start:frame_start]
    problems = []
    for mode, source in (('full', full), ('FPS', fps)):
        if 'menu_text(UI_MENU_OV_BUILD), rt_port_version' not in source:
            problems.append(f'{mode} overlay does not use the executable-embedded game build version')
    if '[UI_MENU_OV_BUILD] = "PokiNative (%s) %s Build"' not in ui_text:
        problems.append('English game-build overlay label is missing')
    if '[UI_MENU_OV_BUILD] = "PokiNative (%s) Сборка %s"' not in ui_text:
        problems.append('Russian game-build overlay label is missing')
    return problems


def launcher_settings_profile_problems():
    profile = (LAUNCHER / 'LauncherSettingsProfile.cs').read_text(encoding='utf-8')
    windows = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    linux = (ROOT / 'launcher-linux' / 'Services.cs').read_text(encoding='utf-8')
    linux_program = (ROOT / 'launcher-linux' / 'Program.cs').read_text(encoding='utf-8')
    linux_choice = (ROOT / 'launcher-linux' / 'SettingsChoiceWindow.cs').read_text(encoding='utf-8')
    problems = []
    for expected in ('Path.Combine(launcherDirectory, "launcher.json")',
                     'public bool NeedsChoice',
                     'public string Select(bool useLegacy)',
                     'Path.Combine(fallbackDirectory, "launcher.json")'):
        if expected not in profile:
            problems.append(f'per-launcher settings profile is missing: {expected}')
    for expected in ('profile.NeedsChoice && !Program.DesignCheck',
                     'MessageBoxDefaultButton.Button2',
                     'profile.Select(useLegacy)',
                     'else if (!freshSettingsProfile'):
        if expected not in windows:
            problems.append(f'Windows legacy/fresh settings choice is missing: {expected}')
    for expected in ('public static bool NeedsSettingsChoice',
                     'public static string SelectSettings(bool useLegacy)',
                     'LauncherSettingsProfile.InstanceId(LauncherPath)',
                     '!profile.IsFreshSelected'):
        if expected not in linux:
            problems.append(f'Linux per-launcher settings behavior is missing: {expected}')
    if 'UserState.NeedsSettingsChoice' not in linux_program or 'UserState.SelectSettings(useLegacy)' not in linux_program:
        problems.append('Linux launcher does not prompt before loading a legacy settings file')
    if 'No, start fresh' not in linux_choice or 'Yes, use existing settings' not in linux_choice:
        problems.append('Linux settings prompt does not clearly distinguish fresh and existing settings')
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--payload', action='store_true',
                        help='also build and test the actual payload unpacker (.NET 10 SDK required)')
    args = parser.parse_args()
    bad = []

    def check(name, problems, detail=''):
        if problems:
            bad.append(name)
            print(f'FAIL {name}: {problems if isinstance(problems, str) else ", ".join(problems)}')
            if detail:
                print(f'     {detail}')
        else:
            print(f'ok   {name}{" " + detail if detail else ""}')

    known, metas, sections = cfg_tables()
    if not known or not metas:
        sys.exit('error: could not read the tables of runtime/cfg.c (did their shape change?)')

    reads = strict_reads()
    no_row = sorted(f'{k} ({reads[k][0]})' for k in reads if k not in metas)
    check('settings', no_row, f'{len(reads)} keys read strictly, {len(metas)} rows in the table')

    unknown = sorted((metas | set(sections)) - known)
    keys = launcher_keys()
    # bind_<button> is written per button from one place; cfg.c lists the buttons themselves.
    written = {k.upper() for k in keys if k != 'bind_'}
    check('keys', unknown + sorted(k for k in written if k not in known),
          f'{len(written)} keys written by the launcher, {len(known)} known to the runtime')

    readback = (RUNTIME / 'readback_watch.c').read_text(encoding='utf-8')
    guard_default = re.search(r'guard\s*=\s*rt_knob\("READBACK_GUARD",\s*"1"\)', readback)
    guard_writer = re.compile(
        r'ini\.SetDefault\("performance",\s*"readback_guard",\s*guard,\s*guard\s*==\s*"0"\s*\)'
    )
    guard_problems = []
    if not guard_default:
        guard_problems.append('runtime default is not enabled')
    if sections.get('READBACK_GUARD') != 'performance':
        guard_problems.append('runtime save section is not performance')
    for platform, path in (('Windows', LAUNCHER / 'MainForm.cs'),
                           ('Linux', ROOT / 'launcher-linux' / 'Services.cs')):
        if not guard_writer.search(path.read_text(encoding='utf-8')):
            guard_problems.append(f'{platform} launcher does not write the default')
    check('readback guard', guard_problems, 'runtime default stays on; the launchers preserve an opt-out line')

    check('game paths', game_start_paths(),
          "both launchers start the game with the data paths they resolve (a moved folder keeps working, issue #62)")
    check('Windows shortcut icons', shortcut_icon_problems(),
          'Violet and Scarlet shortcuts use their matching embedded edition artwork')
    check('Steam library artwork', steam_artwork_problems(),
          'both launchers add the shortcut and write the grid files a non-Steam library page shows')
    check('Windows settings dropdowns', settings_dropdown_problems(),
          'probe values reuse matching formatted choices instead of adding raw duplicates')
    check('Build elapsed timer', build_elapsed_problems(),
          'total elapsed time updates during a build and remains visible when it ends')
    check('Build phase timings', build_phase_timing_problems(),
          'launcher.log records durations for setup phases and build steps')
    check('Windows updater asset', updater_asset_problems(),
          'release checks find PokiNative-Launcher.exe')
    check('Performance presets', performance_preset_problems(),
          'Balanced, Performance and Quality are consistent across both launchers')
    check('F1 menu presets', f1_menu_preset_problems(),
          'general presets and manual NVIDIA controls remain available; the overlay is in Gameplay')
    check('F1 Developer logging', f1_developer_logging_problems(),
          'runtime logging defaults on, can be toggled live, and fatal/crash reports remain available')
    check('Game build overlay', game_build_overlay_problems(),
          "FPS and full modes show the game executable's embedded build version, not the launcher version")
    check('Launcher settings profiles', launcher_settings_profile_problems(),
          'Yes reuses legacy settings; No keeps separate per-launcher settings on Windows and Linux')

    defaults = cfg_defaults()
    text = (RUNTIME / 'cfg.c').read_text(encoding='utf-8')
    performance_problems = []
    for key, value in (('ACQUIRE_AHEAD', '1'), ('CORE_LAZY', '1')):
        if defaults.get(key) != value:
            performance_problems.append(f'{key} default is not {value}')
    if '#ifdef _WIN32\n    {"RUN_AHEAD", "0"' not in text:
        performance_problems.append('Windows RUN_AHEAD default is not 0')
    if '#else\n    {"RUN_AHEAD", "1"' not in text:
        performance_problems.append('Linux RUN_AHEAD default is not 1')
    if '#ifdef _WIN32\n    {"ASYNC_PREEMPT", "1", "0|1|2", RESTART}, {"REPLAY_ASYNC", "0"' not in text:
        performance_problems.append('Windows replay-async default is not off')
    if '#else\n    {"ASYNC_PREEMPT", "1", "0|1|2", RESTART}, {"REPLAY_ASYNC", "0"' not in text:
        performance_problems.append('Linux replay-async default is not off')
    windows = (LAUNCHER / 'MainForm.cs').read_text(encoding='utf-8')
    linux_window = (ROOT / 'launcher-linux' / 'MainWindow.cs').read_text(encoding='utf-8')
    linux_services = (ROOT / 'launcher-linux' / 'Services.cs').read_text(encoding='utf-8')
    for label, source, expected in (
        ('Windows Stutter reduction', windows,
         'Select(stutter, lazy != "0" ? "aggressive" : ahead != "0" ? "standard" : "off", "aggressive");'),
        ('Windows Run-ahead preset fallback', windows, 'Select(runAhead, "0", "0");'),
        ('Windows Run-ahead', windows, 'Select(runAhead, built ? ini.Get("run_ahead") : null, "0");'),
        ('Windows replay async default', windows, '?? "0") == "1"'),
        ('Windows replay async restore default', windows, 'replayAsync.Checked = false'),
        ('Windows replay async persistence', windows, 'replayAsync.Checked ? "1" : "0", replayAsync.Checked'),
        ('Windows missing stutter values', windows,
         'ini.Get("acquire_ahead") : null) ?? "1", lazy = (built ? ini.Get("core_lazy") : null) ?? "1"'),
        ('Windows acquire-ahead persistence', windows,
         'ini.SetDefault("performance", "acquire_ahead", level == "off" ? "0" : "1", level != "aggressive");'),
        ('Windows core-lazy persistence', windows,
         'ini.SetDefault("performance", "core_lazy", level == "aggressive" ? "1" : "0", level != "aggressive");'),
        ('Windows Aggressive label', windows, '("aggressive", "Aggressive (default)")'),
        ('Windows Run-ahead label', windows, 'RunAheads'),
        ('Linux Stutter reduction', linux_window,
         'lazy != "0" ? "aggressive" : ahead != "0" ? "standard" : "off"'),
        ('Linux Run-ahead', linux_window, 'ini.Get("run_ahead") ?? "1"'),
        ('Linux replay async default', linux_window, 'ini.Get("replay_async") ?? "0"'),
        ('Linux missing stutter values', linux_window,
         'string lazy = ini.Get("core_lazy") ?? "1";\n        string ahead = ini.Get("acquire_ahead") ?? "1";'),
        ('Linux acquire-ahead persistence', linux_services,
         'ini.SetDefault("performance", "acquire_ahead", stutter == "off" ? "0" : "1", stutter != "aggressive");'),
        ('Linux core-lazy persistence', linux_services,
         'ini.SetDefault("performance", "core_lazy", stutter == "aggressive" ? "1" : "0", stutter != "aggressive");'),
        ('Linux stutter writer fallback', linux_services, 'string stutter = "aggressive"'),
    ):
        if expected not in source:
            performance_problems.append(f'{label} does not match the runtime default')
    check('performance defaults', performance_problems,
          'Aggressive stutter reduction is the default; Windows run-ahead is off, Linux remains at one submission')

    missing_tools = [t for t in build_tools() if not (ROOT / t).is_file()]
    isolated = []
    for t in build_tools():
        if (ROOT / t).is_file():
            # -I is isolated mode: no script directory on sys.path, as PYTHONSAFEPATH and -P also leave it off.
            r = subprocess.run([sys.executable, '-I', '-c', f'import importlib.util as u, sys; '
                                f'spec = u.spec_from_file_location("m", r"{ROOT / t}"); '
                                'm = u.module_from_spec(spec); spec.loader.exec_module(m)'],
                               cwd=ROOT, capture_output=True, text=True)
            if r.returncode:
                last = [l for l in r.stderr.strip().splitlines() if l.strip()]
                isolated.append(f'{t}: {last[-1] if last else "failed"}')
    check('tools', missing_tools + isolated, f'{len(build_tools())} scripts the build runs')

    sys.path.insert(0, str(ROOT / 'tools'))
    import toolchain_msys2
    exes = build_exes()
    check('toolchain', sorted(exes - set(toolchain_msys2.TOOLS)),
          f'{len(exes)} executables called, {len(toolchain_msys2.TOOLS)} checked after unpacking')

    need = build_tools() + ['tools/data', 'tools/vendor', 'tools/requirements.txt', 'recomp/patches.py',
                            'recomp/gen.py', 'runtime/cfg.c', 'docs/launcher-checks.md']
    check('payload', left_out(need), f'{len(need)} files the launcher needs on the player\'s PC')
    local_build_files = ['.githooks/docs/launcher.md', '.githooks/licenses/notice.txt',
                         'tools/xlate/obj/Generated.cs', 'tools/xlate/bin/Generated.exe']
    check('source package exclusions', [p for p in local_build_files if p not in left_out([p])],
          'local documentation copies and generated .NET output stay out of launcher payloads')

    # Build properties that are wrong for a WinForms program the player types into.
    proj = (LAUNCHER / 'PokiNativeLauncher.csproj').read_text(encoding='utf-8')
    wrong = []
    if re.search(r'<InvariantGlobalization>\s*true\s*</InvariantGlobalization>', proj):
        wrong.append('InvariantGlobalization is true: switching keyboard layout over a text box throws')
    if not re.search(r'<SelfContained>\s*true\s*</SelfContained>', proj):
        wrong.append('SelfContained is not true: the player would need the .NET runtime installed')
    check('project', wrong, 'the build properties of the launcher')
    check('NVIDIA runtime downloads', nvidia_runtime_problems(),
          'pinned NVIDIA files match the runtime requirements and have an acceptance gate')

    if args.payload:
        result = subprocess.run([sys.executable, str(ROOT / 'tools' / 'check_launcher_payload.py')], cwd=ROOT)
        check('payload_dates', [] if result.returncode == 0 else ['payload unpacking regression failed'],
              'real launcher code with synthetic archive and cached build outputs (issue #66)')

    print()
    if bad:
        sys.exit(f'{len(bad)} check(s) failed: {", ".join(bad)}')
    print('every check passed')


if __name__ == '__main__':
    main()
