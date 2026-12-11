# The PokiNative Launcher

The launcher builds the game without commands. It requires no installation or administrator privileges, and it downloads tools only from their official sites. Your dumps, keys, and finished game remain on your PC. The launcher is in English so everyone can use it.

Every page shares the mockup's breadcrumb, centered content width, consistent heading, card, and field spacing, and the same solid edition background as Home. Feedback uses two cards on wide windows and stacks them on narrow windows. Existing launcher text, controls, and saved data remain unchanged.

## What you need
- *Pokémon Scarlet* or *Violet* from your own console:
  - the **base game as `.xci`, `.nsp`, or `.nup`**. For `.nsp` and `.nup`, you can also provide your console's firmware (folder or `.zip`), which supplies the console system fonts and button symbols. Without firmware, PokiNative uses free fonts (Noto Sans CJK, including Japanese); button symbols in text remain empty. This also applies to an `.xci` converted from `.nsp` if it is missing the fonts.
  - the **4.0.0 update as `.nsp`**
  - the **DLC as `.nsp`**, if you have it (optional)
- `prod.keys` from the same console (not required for a `.nup` by itself because it is unencrypted; required with DLC or firmware)
- Windows with a Vulkan-capable graphics card and a current driver
- About **30 GB of free storage** in the target folder during the build. Afterward, about 12.5 GB remains occupied.
- An internet connection for the tools (about 250 MB)

## How to use it
1. Start `KarPur-Launcher.exe`.
2. On the **Setup** tab, use **Browse...** to select the files and a **Target folder**, for example `C:\Games\KarPur`.
3. Click **Build**. The first build takes about 30–60 minutes, depending on your PC. Your PC will work at full capacity and may become loud. **Show details** shows what is happening.
4. Start the game with **Play**.

The target folder contains:
- a **“Pokémon Violet (PokiNative)” shortcut** with the game icon for double-click startup
- a copy of **`KarPur-Launcher.exe`** for settings, repair, and updates
- the **`KarPur`** folder containing the game and all of its data

You can close the launcher at any time or cancel the build with **Cancel**. The next **Build** continues from the same point.

## RecompLauncher (additional startup method)

The RecompLauncher entry supports Windows and Linux. The `recomplauncher.json` manifest requests the base game as `.xci`, `.nsp`, or `.nup`, the update (not for `.nup`), and `prod.keys` (for `.nup`, only when DLC is included because a `.nup` is unencrypted); DLC is optional. Firmware for a `.nup` without `prod.keys` is reported by the build with `wrong-input firmware` because firmware is encrypted. Afterward, the same PokiNative build starts without opening the launcher interface, and RecompLauncher can start the game directly. Settings, saves, and logs are also included. Installation paths containing spaces are supported.

Firmware (folder or `.zip`, optional, only for `.nsp` and `.nup`) is requested only by a RecompLauncher with the new `other` input role (elripalda/RecompLauncher#861); older versions do not show this line, so an `.nsp` or `.nup` is built with free fonts. Firmware without system fonts is reported by the build with `wrong-input firmware <base>`, and RecompLauncher requests it again. A complete setup and gameplay test through RecompLauncher is still outstanding.

## Controller support

The launcher supports Xbox-compatible controllers (XInput). The stick or D-pad moves the selection according to the visible layout, including the sidebar's **Open game folder** button. **A** opens a page or activates the selected button. **B** closes a list or returns to the sidebar. **LB/RB** switch tabs, and **Start** starts the game. Left/right changes lists, sliders, and switches. **X** opens additional options for button mappings, such as Default and None. The turquoise outline shows the current selection; the green **A** label appears beside the selected tab. After opening with A, the label disappears and **B Back** appears to the left above Play. When going back, B disappears again. Mouse clicks and scrolling hide controller hints; the next controller input restores the appropriate hint. File selection and text entry continue to use Windows dialogs or the keyboard.

## DLC

When you provide your own DLC in Setup, it is extracted during the build and detected automatically at game startup. No additional switch is required. If no DLC file is provided, no additional content is reported as present. The maintainer has confirmed that DLC unlocking works and that DLC areas play correctly even on a save that has already visited them.

## Tabs
- **New game and Render scale:** Until character creation is complete, choose **1920×1080** for Render scale. At other internal resolutions, the character and passport photo may be misplaced or missing. You can then change Render scale and restart the game. Window size can be selected independently.
- **Home:** the shared breadcrumb sits above the edition-art banner, with a Setup action before the game is built. Use the sidebar's **Play game** button to launch or **Open game folder** to open the installation; before installation the folder button asks you to set up the game first. The banner has rounded corners, and every page uses the same solid edition background as Home. The design follows the game automatically; under **Launcher colour**, you can manually choose Violet or Scarlet. Three icon-led cards below the banner show the game version, DLC status, and latest launch through this launcher; if no launch is recorded, the last save is shown instead. When `team.json` exists, compact party cards show its saved names, levels, and shiny marks alongside icons from the selected installation's game files, without party-number labels. The launcher does not add example party members. The Quick help text is left-aligned in a centered block. Before the first build, the sidebar shows the neutral icon.

- **Setup:** paths, **Build** (or **Rebuild**), **Repair**, **Clean setup files**, and **Cancel**. **Repair** restores all project files, reinstalls Python, checks the game data, and rebuilds only entries that are missing or changed. **Clean setup files** removes generated C code, object files, compiler/tool copies, and build sources after confirmation, but keeps the executable game, shader translator, game data, settings, saves, and shader caches. Repair does not touch saves or settings.
- **Settings:** the same settings as the PC settings in the game: fullscreen, window size, FPS limit, vertical synchronization, **Graphics card** (automatic or a specific card when multiple cards are installed), **Mode** (Docked 1920×1080 at full quality, or Handheld 1280×720 for more performance on weaker/AMD cards), upscaling, sharpness, performance overlay, and the number of wild Pokémon. These include DLAA, DLSS, **DLSS frame generation** (available only with a selected or automatically detected NVIDIA card), experimental **AMD FSR 3 frame generation**, and **AMD FSR 2**. FSR 2 can smooth the 3D scene at its own resolution or upscale it to the window size; moving Pokémon, plants, and effects may still show trails. FSR 1 and Bilinear remain available. Additional options include **Compatibility mode** (if the game crashes after character creation) and **Launcher colour**: automatic based on your game (purple for Violet, red for Scarlet) or manually selected. **Download DLSS from NVIDIA** downloads `nvngx_dlss.dll` only after clicking, directly from NVIDIA’s official DLSS repository, verifies its size and SHA-256 hash, and places it beside `karpur.exe`. The DLL is not included in the launcher. After downloading, select DLAA or DLSS and save the settings. AMD FSR 2 and its Vulkan shaders are supplied with the launcher source package and integrated directly into the native game during setup; no separate download is required.
- **Ambient occlusion / Indirect light:** separate GPU effects with Off/Low/Medium/High settings. Both are disabled by default. They process the scene before the HUD: Ambient Occlusion adds contact shadows, while Indirect Light uses a simple screen-space approximation of reflected light. They can affect frame rate and image quality and require additional graphics resources. The game’s memory pools and shadow allocation remain unchanged.
- **Compatibility:** two independent switches. The existing mode writes `submit_defer = 0`; **Keep hot memory active** writes `hot_cool = 0`. Turning off the second switch restores `hot_cool = 300`, the previous default. It prevents selected memory regions from cooling and may cost performance during long play sessions. Changes take effect at the next game start.
- **Resizable BAR:** On supported PCs, it can speed up PokiNative. Enable **Above 4G Decoding** and **Re-Size BAR Support** (sometimes **Smart Access Memory**) in the motherboard UEFI/BIOS, start in UEFI mode, and restart the PC. In NVIDIA Control Panel, check **System Information → Resizable BAR** and verify that it says “Yes.” Menu names vary by motherboard; [Intel’s guide](https://www.intel.com/content/www/us/en/support/articles/000090831/software.html) and [NVIDIA’s check](https://www.nvidia.com/en-us/geforce/news/geforce-rtx-30-series-resizable-bar-support/) explain the general steps. Performance gains depend on the hardware.
- **People shown:** determines how many fixed town NPCs receive a model at the same time: Original 12, followed by 24, 36, or 48. This setting is separate from wild Pokémon count and model detail distance. An invalid GlobalHeap counter is corrected; memory pools are not enlarged. Higher values can still cost quality or performance under real memory pressure.
- **People detail / Pokémon detail:** ranges from the original 8 m to 80 m for people and from the original 10 m to 80 m for Pokémon. They set a minimum distance for the detailed model; an active LOD mod may already provide larger values. They do not change when a character appears or spawns. Original is the default. The first four levels were confirmed in gameplay; the larger distances are still being tested.
- **Render scale:** on supported Pokémon Violet 4.0.0, sets the resolution at which the game draws its images. The maintainer has tested the 16:9 levels 480p, 720p, 1080p, 1440p, and 2160p in gameplay. 450p (800×450) is new and still needs a gameplay test. Experimental ratios include 21:9 and 32:9, plus 4:3 (1440×1080), 3:2 (1620×1080), 16:10 (1920×1200), and 9:16 portrait (1080×1920). On wider images, the camera expands the horizontal view; on taller images, it expands the vertical view. The game interface remains in a centered 16:9 area for now; LOD, speech bubbles, and individual menus may still malfunction with different ratios. **Window size** controls the screen size independently. A smaller 720×1280 window is also available for 9:16. The game’s GPU memory pool and shadow memory sizes remain unchanged. If the build does not contain the required patches, the setting is disabled.
- **Controls:** keyboard, mouse, and controller. Click a button, then press the desired key; right-click resets to Default or None. **Capture mouse for the camera** is off by default; enable it to hide and confine the pointer while the game window is active. Press Esc to release it, then click the game window to capture it again. The same page is available in the game itself with **F1**. Press Esc while the page is open to close it. It also includes the **Performance overlay** (Off/FPS/Full) and, through the Y button in the lower-left, **Quit game** (with confirmation).
- **Saves:** your save data. **Export…** saves it as `.zip` for backup or another PC. **Import…** restores a saved archive. **Open folder** opens the save folder. Under **Backups**, you can restore one of the recent saves. Before import or restoration, the launcher backs up the current save, so data is not lost. The game must be closed.
- **Mods (experimental):** your own mods, such as mods from NexusMods. Only a few mods have been tested so far; a mod can crash or behave strangely in the game. Disable the mod and report which one it was in Feedback. **Add mod folder…** adds a mod folder. **Add .zip…** extracts an archive into the Mods folder. Every mod has a switch. Nothing is replaced in your game: PokiNative provides the mod file to the game when the original file is loaded. When disabled, the mod is absent at the next game start. For large texture packs, you can optionally set a maximum file size and **Only .bntx texture replacements**; the list is then rebuilt and shows the number of selected and skipped files. The reporter for #74 tested 16 MiB together with BNTX-only successfully, but the complete pack can still exhaust the game's memory. Without filters, the existing mod selection remains unchanged. Mod-added files and code mods (`exefs`) are not yet supported.
- **Feedback:** a report describing how PokiNative runs on your PC. The launcher fills in the launcher version, game, update, DLC, graphics card, processor, memory (type and size), and Windows version automatically, and you can edit everything. For an installed game, DLC is detected from the installation; before installation, it uses the DLC selected in Setup. It also provides a text field (up to 5,000 characters). **Attach log** appends the end of the game log while removing your user account folder names. **Open on GitHub** opens the completed report as a GitHub issue in the browser, where you can review and submit it. A free GitHub account is required. Reports are public. **Copy report** copies the report, for example for Discord.
- **Update:** searches the GitHub Releases page for a newer version. **Download and install** replaces the launcher and then rebuilds only what has changed. It usually takes a few minutes.

## What the launcher downloads
- Python (official package from python.org) and five Python packages from PyPI
- the compiler: Clang and the game's libraries as MSYS2 packages (mirror.msys2.org)

Every file has a fixed checksum. The launcher rejects a file if it has changed.
The optional NVIDIA DLSS DLL is downloaded only after clicking the button and is also verified before it is installed.

## NVIDIA DLSS and Frame Generation downloads (Windows)

In Settings, **Download NVIDIA FG files** replaces the old folder-picking step. After reviewing and accepting the linked NVIDIA licenses, the launcher downloads the official Streamline 2.14.16 package and, if needed, NVIDIA DLSS 310.9.16 directly from NVIDIA. The first download is about 320 MiB. The launcher verifies the archive, each installed DLL, and the license texts with pinned sizes and SHA-256 hashes. It extracts only the required runtime files, keeps their license texts beside `karpur.exe`, and removes the temporary archive. NVIDIA binaries are not bundled in the launcher or stored in the repository. Existing mismatched Streamline files are kept and reported instead of overwritten; a newer `nvngx_dlss.dll` is also preserved.

## Experimental AMD FSR 3.1.4 in the Windows launcher

The Windows launcher offers FSR 3.1.4 in **Anti-aliasing**, **Upscaling**, and a separate **FSR 3 frame generation** selector with **Off** and **2x** modes. 2x generates one interpolated frame per game-rendered frame. Its AMD source and shader blobs are compiled into the game build, so players do not need to supply or download FSR DLLs. Selecting FSR 3 under Upscaling automatically selects and locks FSR 3 under Anti-aliasing; it outputs at window size (`FSR3_OUT=window`). Selecting FSR 3 under Anti-aliasing alone leaves FSR 1 or Bilinear presentation scaling independently selectable and outputs at game resolution (`FSR3_OUT=game`). FSR 2 and DLSS upscaling are incompatible with FSR 3 Anti-aliasing. DLSS and FSR 3 frame generation are separate and cannot be selected together. The FSR 3 frame-generation path is experimental and still needs Windows/Linux gameplay testing. A Windows RTX 3080 test reaches FSR3 upscaler context creation but does not complete, so keep FSR 3 upscaling off except when testing. To actually upscale, use a render scale below the selected output resolution.

## If something goes wrong
- The launcher explains the error. The full log is `KarPur\launcher.log` in the target folder; detailed tool output is in `KarPur\build\setup.log`.
- Each Build or Repair run records `TIMING phase=... duration_ms=... outcome=...` entries in `launcher.log`, including the total and individual setup/build phases. Share these entries to show where the time went.
- If that does not help, try **Repair**.
- The logs contain no keys. Still, never share your game dumps or `prod.keys`.

## For developers
- **Build the launcher:** `tools/make_launcher.py`. It requires the .NET 10 SDK, the shader translator, and hactool. The version is stored in `launcher/KarPurLauncher.csproj`.
- **Build script:** `tools/setup_build.py`. It can also be started without the launcher. It rebuilds only steps whose output is missing or whose input files have changed (`STEP_INPUTS`).
- **Download versions:** `tools/launcher_pins.py` (Python) and `tools/toolchain_msys2.py pin` (compiler) pin the download versions.
- **Publish an update:** For 0.4.6.1, push the `0.4.6.1` tag. `.github/workflows/build.yml` checks the source, builds the Windows and Linux launchers, and, after a successful build, creates a GitHub draft with SHA-256 files. Publish the draft only after the specific Windows build has been checked for virus reports and approved by RecompLauncher.
- **Menu list:** `tools/data/ui_patch_violet_4.0.0.txt` is the list behind the PC settings in the game menu. It contains only sizes, checksums, positions, our values, and our text.

## Local preview in preview2

The test version is created with `tools/make_launcher.py --test` under `launcher\bin\preview2\KarPur-Launcher.exe`; `dist` remains reserved for releases. When started from that folder, it selects the current repository state as the Target folder and uses `build\game\karpur.exe` from that state. All Setup paths and the Build, Repair, and Update actions remain normally accessible. The Target folder can be changed manually: a source repository is used directly, while an installation target contains the `KarPur` subfolder as before.

For a test build outside the source folder, use `tools/make_launcher.py --out "C:\PokiNative\tests\0.4.6.1"`. The launcher and `recomplauncher.json` are then placed directly there; payload and .NET intermediate files are placed in the `.build` subfolder. The build additionally creates `KarPur-Launcher-Windows-x86_x64.exe` with a SHA-256 file. `KarPur-Launcher.exe` remains available for RecompLauncher and existing installations.

The Windows manifest file at the project root points to the actual Windows save folder `{install}/../KarPur/build/profile/save`. The Linux package build creates a separate manifest copy using `{install}/build/profile/save`, because the Linux launcher builds directly under `{install}`. RecompLauncher `saves` entries represent all active storage locations and are not fallback lists; alternative platform paths must therefore not be placed together in the same array.

Settings, team, saves, and the mod list belong to the selected target. Mod lists are not copied between different builds. Local builds are not automatically rebuilt when opened; the maintainer starts Build or Repair themselves. The previously introduced workspace locks and sidecar configuration are no longer used.
