# PokiNative Launcher for Linux

This separate Linux launcher uses Avalonia. The release uses one x86-64 AppImage, `PokiNative-Linux-Launcher.AppImage`, for desktop Linux and Steam Deck; there is no separate Deck binary. A local build also creates a complete folder archive for testing, but the release publishes only the AppImage and its SHA-256 file.

Release packages use the `PokiNative-` filename prefix. The Linux game executable is `pokinative`, and game data stays in the installation's `build/game` and `build/profile` folders.

The launcher builds and repairs the native Linux game from your own dumps, starts an existing installation, manages graphics settings and saves, and shows the build log. All pages use a centered max-width content shell, consistent heading, card, and field spacing, and the same solid edition background as Home. Home follows the compact edition-banner and icon-led information-card layout, with a fully rounded banner; its party cards show members from the selected installation's save and use local game icons when available, without party-number labels. No mockup sample values or party members are added. Home shows **Set up now** before installation and **Play** when the game is installed; the sidebar's **Open game folder** opens the installation and reports when setup is needed.

The launcher window opens at 1280×800 to fit the Steam Deck display. This is the size of the launcher itself; it is separate from the game's Window size and Render scale settings.

During Build or Repair, Setup shows the elapsed time. The install's `launcher-linux.log` records `TIMING phase=... duration_ms=... outcome=...` entries for project unpacking, Python setup, build planning, each build step, finalization, launcher installation, and the total run.

**Experimental:** Trees and other scenery can be missing on Steam Deck, and performance can vary. Home links to GitHub Issues and pull requests. Reports from people familiar with Linux and Vulkan are especially helpful when they include the device, graphics driver, and logs.

## Start the launcher

This release requires x86-64 Linux with glibc 2.38 or newer, such as Ubuntu 24.04 or newer. The minimum comes from the bundled SDL3 library. Make the AppImage executable:

```sh
chmod +x PokiNative-Linux-Launcher.AppImage
```

Then start it:

```sh
./PokiNative-Linux-Launcher.AppImage
```

Developers testing a locally built folder package should extract the entire archive and start `linux-x64/PokiNative-Launcher-Linux`. Keep `linux-x64/payload.zip` beside the executable. A launcher copied on its own from `bin/Release` cannot install the game. The folder archive is not a separate public release download.

If your system cannot mount AppImages with FUSE, use the extraction fallback:

```sh
./PokiNative-Linux-Launcher.AppImage --appimage-extract-and-run
```

## Set up the game

In **Setup**, choose an installation folder and select your own base game and `prod.keys` (a NUP alone is unencrypted and needs no `prod.keys`; with a DLC or firmware it does). For an XCI or NSP base game, also select its 4.0.0 update. A RecompLauncher `.nup` contains the selected game title and update, so do not select a separate update. For an NSP or NUP you may also select your console's firmware, a folder or a `.zip`, for the console's own system fonts; without it the game uses free fonts (Noto Sans CJK, Japanese included) and the controller button icons in its text stay blank. DLC may be in the NUP or selected as a separate NSP. **Install / update / repair** extracts the embedded source package and runs the build steps. Completed steps are reused on the next attempt.

The AppImage includes Python 3.14 and its required packages, SDL3, hactool, the shader translator, a portable Zig/Clang compiler, Ninja, and the Vulkan, Opus, VPX, and Zstd development libraries needed to build the game. Installing the game on Steam Deck does not require `apt` or `pacman` commands. The first build still needs time and free disk space. Graphics output uses your system's Vulkan driver.

The installation folder needs at least 30 GB of free space. The game, generated code, and saves stay in that writable folder. Launcher preferences are saved at `$XDG_CONFIG_HOME/pokinative-linux/launcher.json` (or `~/.config/pokinative-linux/launcher.json` when `XDG_CONFIG_HOME` is unset). If that shared file exists, the first launch of each launcher copy asks whether to reuse it. **Yes** keeps using the shared file; **No** starts a separate profile with `launcher.json` beside that AppImage. If the AppImage's folder is not writable, the profile is stored in the per-launcher XDG settings folder instead. A fresh profile gets its own default game folder; choose a separate installation folder when building a separate version. Only paths are saved for the selected game files.

After a successful build, **Play** starts `build/game/pokinative`. Setup prepares about 36,000 known game shaders for the system Vulkan driver. Later launches also prewarm previously learned Vulkan pipelines and read up to 512 MiB of RomFS ranges used in earlier sessions into the OS file cache, in the background. The first play session and the first visit to a new area can still stutter, and Linux may evict warmed file data when memory is needed elsewhere. The launcher also places a runnable `PokiNative-Linux-Launcher.AppImage` in the installation folder and creates application-menu and desktop shortcuts for both the launcher and **PokiNative (Direct)**. The direct shortcut starts the built game without opening the launcher window, while retaining the launch paths and Steam Deck controls. Open the launcher after a launcher update so it can check whether the game needs rebuilding. To use an existing Linux installation, select its project folder in **Setup**. It must have the same `build/game` and `build/profile` structure.

After installation, **Setup > Clean setup files** can remove the generated C, compiler/toolchain copies, and build-only source and intermediate files. It keeps the shader translator, executable and libraries, extracted game data, settings, saves, and shader caches. A later repair or update regenerates the removed build files and takes longer. The launcher package contains the build tools, so this can be done offline while that launcher is available; downloading the launcher again requires Internet access.

## Mods (experimental)

The **Mods** tab manages file-replacement mods for the selected installation. Add an existing mod folder or import a `.zip`; imported archives are unpacked under that installation's `mods` folder, while folders added directly remain in their original location. Enable or disable mods individually, remove them from the list, and open the mods folder. The launcher checks mods against the installed game and prepares the replacement list for the next game start. If multiple mods replace one file, the later mod in the list wins.

Large texture packs can use the optional maximum-file-size and BNTX-only filters. These filters affect which replacements are selected, not the game's memory limits. Mods are experimental and may cause crashes or unexpected behavior. Only supported file replacements are used; added files and code mods (`exefs`) are not supported.

## Pack a NUP

After **Install / update / repair** has prepared the installation files, choose **Tools > Pack NUP**. Select your base XCI or NSP, its update NSP, an optional DLC NSP, and an output path. The tool uses the `prod.keys` selected in Setup and optionally compresses the archive with zstd. It shows the current packing stage, elapsed time, and log without a percentage. Leave the launcher open until packing finishes.

Packing needs substantial free space in the installation folder and beside the output. A successful pack saves a `.log` beside the NUP if that log does not already exist. **Clean setup files** removes the packing tools; run **Install / update / repair** to restore them. The Linux interface and real-game packing have not yet been tested: keep your original files and test the NUP before relying on it.

## RecompLauncher

The Linux release includes `recomplauncher.json` both at the AppImage root and beside the folder-package launcher. RecompLauncher takes an XCI or NSP with `prod.keys`, or a NUP without them (a NUP is unencrypted; `prod.keys` are asked for only if DLC is chosen too), the update for an XCI or NSP, and optional DLC. A RecompLauncher with the "other" input role (elripalda/RecompLauncher#861) also asks for the optional firmware, a folder or a `.zip`; older versions don't show it, and an NSP or NUP then builds with the free fonts. A firmware without the system font titles stops the setup with `wrong-input firmware <reason>`, so RecompLauncher asks for it again.

## Steam Deck controls

**Controls** enables the Deck preset by default on SteamOS. It uses Nintendo button positions: Deck B maps to Switch A, A to B, Y to X, and X to Y. The left stick moves the character and the right stick controls the camera. L4 opens the PC menu; R4 is Plus and R5 is Minus when SDL exposes the rear buttons. When a controller is detected, the game ignores duplicate keyboard and mouse actions generated by Desktop Mode.

The **Controls** page can disable the preset, change stick and camera options, and enable or disable **Capture mouse for the camera**. Mouse capture is on by default; uncheck it to leave the pointer free. When enabled, the pointer is captured while the game window is active. Press Esc to release it and click the game window to capture it again. Actual Deck input still needs to be checked on the device; the local Linux tests have no Steam Deck controller.

The launcher itself also supports SDL-mapped controllers. Use the D-pad or left stick to move through the sidebar, including **Open game folder**, press the controller's confirm button to enter a page or activate the focused button, choice, or slider, and press **Start** to launch the game from anywhere. On Home, confirm focuses the available page actions, including **Set up now** before installation or **Play** afterward; **B** returns to the sidebar, and **LB/RB** switch pages. The confirm button is the standard bottom face button (Xbox A, Nintendo Switch B, or PlayStation Cross). Controller input is ignored until the launcher is focused and all buttons have been released, preventing a held button from triggering an action when the window opens. Typing paths and choosing files still require a keyboard and mouse.

## Steam shortcut and library artwork

Exit Steam (Steam menu → Exit), then select **Setup → Set up Steam shortcut and artwork**. Steam keeps shortcuts in memory and rewrites them on exit. The launcher checks native and Flatpak Steam installations and backs up each account's existing `shortcuts.vdf` as `shortcuts.vdf.pokinative-backup` before changing it.

**PokiNative Launcher** opens the launcher. When the game is installed, **PokiNative (Direct)** starts it without the launcher window. Each shortcut gets its own edition artwork in `userdata/<account>/config/grid`: portrait `<id>p.png` (600×900), banner `<id>.png` (920×430), background `<id>_hero.png` (1920×620), logo `<id>_logo.png`, logo position `<id>.json`, and icon `<id>_icon.png`.

Run setup again to repair missing icon paths or remove quotes from launcher-generated paths. Setup keeps existing shortcut IDs and custom icon paths. Restart Steam to check the library list.

## Updates

**Update** checks public GitHub releases for a Linux AppImage. When one is available, the launcher can download it, verify its SHA-256 file when provided, and install a runnable copy in the game folder. Restart the launcher afterwards. Until a Linux AppImage is published, the page says so.

## 0.4.6.1 release status

The `0.4.6.1` tag starts the GitHub Actions build. After checks pass, Actions creates a **draft** release with one Windows launcher, one Linux x86-64 AppImage, and their SHA-256 files. The draft stays unpublished until the Windows scan and RecompLauncher review are complete.

## Settings and saves

Settings are written to `build/game/pokinative.ini` while preserving existing comments and other values. Window size selects the display size; Render scale selects the game's image size on a supported Violet 4.0.0 build. Choices include 800×450 through 3840×2160 and experimental wide, tall, portrait, 4:3, 3:2 and 16:10 shapes, including 1280×800 and 1920×1200. The former Steam Deck experiments for `MEMORY=import` and compute shader translation have been removed. Old values in `launcher.json` no longer affect game launches.

Saved launcher Settings and Controls changes are recorded in `launcher-linux.log` in the installation folder. `build/game/logs/pokinative.log` lists settings at startup and records later in-game changes and resets, comparing them with the active device-profile defaults. Restart-required changes are identified; configured values do not prove that a graphics feature was supported or active. The summary excludes free-text settings except display sizes, upscaler outputs, and the GPU index. Game entries require logging to be enabled and stop at the log size limit; enabling logging during play records the current settings.

The **Balanced**, **Performance**, and **Quality** presets fill the matching graphics and performance controls; click **Save settings** to write them. Balanced uses original shadows and low ambient/indirect lighting. Performance disables sun shadows and screen-space lighting. Quality uses 3072-pixel shadows and high lighting; it can reduce performance. All three keep the selected render scale, upscaler, FPS limit, frame-generation, terrain, object, people and Pokémon settings unchanged. The same three profiles are available from the in-game F1 Gameplay tab and save immediately when applied.

For a **new game**, leave Render scale at **1920×1080 through character creation**. The character preview and ID photo can be misplaced or absent at other internal resolutions. After character creation, change Render scale and restart the game. The window may still be set to a different size during setup.

Settings has a separate **Keep hot memory active** compatibility switch. On writes `hot_cool = 0`; off restores the runtime's `hot_cool = 300` default. It is independent of the existing immediate GPU submission option. Keeping hot chunks active may reduce performance over longer play; Steam Deck gameplay has not been checked with this option.

For black characters or scenery, the experimental Windows-reported **AMD black geometry workaround** is also available under **Settings > Compatibility** and **F1 > Advanced > Vulkan**. It is off by default and writes `vk_static_color = 1` when enabled. After updating and rebuilding, save the setting and restart; check the game log for `static blend and color write masks enabled`. Turn it off and restart to undo it. It may increase pipeline warm-up time; Linux and Steam Deck gameplay have not been tested with it.

On some Intel integrated GPUs a translucent blue layer covers terrain and characters outdoors with FSR off. Turn on **Settings > Compatibility > Intel blue layer workaround**, save and restart the game; it writes `intel_no_hiz = 1` under `[compatibility]`, and the game then adds `nohiz` to Mesa's `INTEL_DEBUG`, which only Intel's Mesa drivers read. The game log shows `INTEL_DEBUG=nohiz (TOTK_INTEL_NO_HIZ=1)`. It is off by default, may lower FPS, and needs a rebuilt game. The workaround comes from a player's report ([issue #175](https://github.com/privacymatters42069-del/PokiNative/issues/175)); the setting itself has not been tried in the game.

The launcher carries optional **AMD FSR 2** and experimental **AMD FSR 3.1.4** temporal upscaling, each with a separate window-sized output switch, plus a separate experimental **FSR 3 frame generation** selector with **Off** and **2x** modes. 2x generates one interpolated frame per game-rendered frame. Their Vulkan implementations and shaders are in the source payload and compiled into the game build; players do not need to supply or download FSR DLLs. Saving FSR 3 upscaling disables conflicting FSR 2, DLAA, and DLSS frame-generation settings. FSR 3 upscaling has crashed during startup in a Windows test, and frame generation still needs Linux gameplay testing; keep both off except when testing. Window-sized output only upscales when the render scale is below the window size. Linux linking and gameplay remain unverified; Steam Deck gameplay with FSR 2 also still needs testing.

FSR 3 frame generation uses the selected **Frame sync** mode: V-Sync (FIFO), mailbox, or off (immediate). If the selected mode is unavailable, the runtime falls back to FIFO and reports the active mode in the log and in-game overlay. For a 30 FPS cap on a 60 Hz display, FIFO is a starting point for testing 2x output; smooth displayed frames are not yet verified.

With FSR 3 frame generation, the FPS-only overlay reports the game-frame rate. The full overlay's **FG submits** is the rate of successful Vulkan present calls, not a measurement of frames actually displayed. The presenter queues the generated frame first, then schedules the original roughly half a game-frame interval later. The game log reports when original-frame submission misses that target; this CPU-side timing does not measure GPU completion or display scanout. Frame generation adds latency and does not increase the game simulation rate.

Settings offers separate **Ambient occlusion** and **Indirect light** levels (0 off, 1–3 quality levels), both off by default. They add screen-space contact shadowing and a simple visible-colour bounce before the HUD, using host Vulkan images outside the game's unchanged pools. Linux gameplay and GPU performance remain untested.

Settings also offers six **People detail** distances (the game's 8 m through 80 m) and five **Pokémon detail** distances (the game's 10 m through 80 m). They set a minimum full-detail model distance; an active LOD mod may already set a higher one. They do not change when an entity spawns or becomes visible. Both default to the loaded game's own distances. The Linux AppImage and gameplay have not yet been tested with these choices.

**Terrain detail distance** (`terrain_detail`, default 2), **Cliff and mountain detail distance** (`cliff_detail`, default 2) and **Object detail distance** (`object_detail`, default 2) set how far away the finer meshes are kept: 1, 1.5, 2, 2.5 or 3 times the original game. **Object view distance** (`field_promotion`: 0, 1 or 2, default 1) lets larger objects appear earlier. **People view distance** (`people_view`: 48, 70 or 100 m) and **Wild Pokémon view distance** (`pokemon_view`: auto, 40, 60, 100 or 150 m) set when they appear. The F1 menu under Distance & Detail offers Original Game, Recommended (default), Ultra and Custom. Recommended uses the original settings for people and Pokémon.

**Combined model distance (CLOD)** (`clod_detail`) shows the separate pieces of mountains, buildings and bridges earlier when loaded. Choose 1x, 1.25x, 1.5x (default), 2x or 3x. Drawing more pieces can lower the frame rate.

**Tree detail distance** (default 3x) keeps finer tree meshes visible farther away. **Tree view distance** (default 1x) controls how far tree groups are visible. Both range from 1x to 3x. **Ground item view distance** (default 2x) shows item balls and their beams from 110 m instead of 55 m. Pickup range stays the same. Set **Wild Pokémon** to 0 in F1 for testing without roaming spawns. Story encounters can still occur.

**Town people shown** controls how many static people in a town can have models at once: 12 (the game's own value), 24, 36 or 48. The separate GlobalHeap correction only resets a wrapped-negative used counter; it does not enlarge any memory pool. Higher counts may run into real memory pressure, especially on Steam Deck. The Linux build and gameplay still need testing.

**More game memory** (no launcher row). If the game closes with `OnAllocationFailed` in the log (mods, 4K output, many people or Pokémon), add `more_game_memory = 1` under `[compatibility]` in `build/game/pokinative.ini` and start the game again. It gives the game 1084 MiB more memory, so the PC needs about 1 GB more. It is off by default and has not been tested in the game in this form.

**Audio driver** sets how the game connects to the system's sound server (`audio_driver` in `build/game/pokinative.ini`). On Linux it defaults to `pulseaudio`, which works on Bazzite, SteamOS and other PipeWire desktops through the bundled `pipewire-pulse` compatibility layer, because SDL's own `pipewire` driver stays silent on some current PipeWire versions (issue #3). `pipewire` restores SDL's native connection, `alsa` addresses the sound hardware directly. The game logs the driver it actually uses at start-up, and `pokinative --probe-audio` in `build/game` plays a test tone without the game. On Windows the setting has no default and can stay unset.

Save export creates a ZIP with `main` at its top level. Import checks the archive before replacing anything and backs up the current save under `build/profile/save-backup`; a profile that has never saved receives the import without a backup. Start the game once before the first import — quitting right away is enough, saving in-game is not — because the game creates its account folder (the save folder's name) on its first run. Import and export are disabled while the game is running. Let the game finish any pending save before exporting.

## Build the AppImage yourself (developers only)

You do not need this section to install the game. Building the AppImage requires the .NET 10 SDK, C/C++ tools, CMake, Git, Python, and `squashfs-tools` on the build system:

```sh
python3 tools/make_appimage.py
```

To put a test build outside the source tree and skip launching its built-in self-checks, pass an external output directory:

```sh
python3 tools/make_appimage.py --out /mnt/c/Users/Admin/Downloads/PokiNative-0.4.6.1-test/linux --skip-self-check
```

The script downloads pinned Python, SDL3, Zig, and AppImage components with SHA-256 verification, builds the native helper programs, and publishes the launcher with its .NET runtime. The AppImage, checksums, and complete folder package are written to `dist/linux` by default, or to the directory passed to `--out`. With `--out`, .NET intermediates also stay there. `--skip-self-check` avoids launching the built launcher or AppImage. The source package comes from the project's source file list. Game files, generated game code, and ordinary build outputs are excluded, except for explicitly required helper programs built for Linux.

The same build works under WSL2. The Linux interface lives in `launcher-linux/` and reuses only the existing launcher's platform-independent INI reader. Controller navigation and experimental file-replacement mod management are supported in the launcher.

Before this work, the native Violet runtime had no confirmed full Linux playthrough. Launcher checks with synthetic data do not replace a real playthrough. Verified build results are recorded in `docs/progress.md`.

The package layout follows [Avalonia's Linux deployment guidance](https://docs.avaloniaui.net/docs/deployment/linux) and uses the [AppImage Type 2 runtime](https://github.com/AppImage/type2-runtime).
