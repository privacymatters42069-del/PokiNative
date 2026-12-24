# Setup on Windows

Deutsche Fassung: [setup-windows.md](setup-windows.md).

This guide takes you from an empty PC to the running game, with no prior knowledge needed. You build everything yourself from your own game.

**What you need:**
- Either *Pokémon Violet* with update **4.0.0** as an XCI/NSP plus its separate update NSP, or an updated `.nup` package. You also need `prod.keys`, except for a `.nup` alone (it is unencrypted; a DLC or firmware with it still needs them). For NSP/NUP your console's firmware (a folder of its system NCAs, or a `.zip` of one) is optional: it gives the console's own shared fonts; without it the game uses free fonts and the controller button icons in its text stay blank. How to get these is not covered here. Scarlet and other versions are not tested.
- Windows and a graphics card with a current Vulkan driver.
- About **30 GB of free space** during setup. About 12 GB stay in use afterwards.
- About 1 to 2 hours, most of it waiting.

**Important:** dumps, keys and the `game\` folder stay with you. Never share or upload them.

The Windows launcher's **Pack NUP** tool uses the `prod.keys` selected on Setup and packs a base XCI/NSP, its update NSP and an optional DLC NSP. It creates a standard NUP with the base, merged update and individual DLC titles; **Compress with zstd** is optional. The dialog shows the current packing stage and elapsed time; scroll down to see the packing log. Packing needs substantial additional free space in the target folder and beside the output, and can take a long time. This rebuilt tool has not yet been tested with a real game; keep the original files and test the resulting NUP before relying on it. Linux also offers **Tools > Pack NUP**; see the [Linux launcher guide](./launcher-linux.md).

## 1. Open a terminal

Start menu → type **"Terminal"** → open *Terminal*. The tab at the top should say "PowerShell".

Copy all the commands below into it and confirm each with Enter. Paste with **Ctrl+V** or a right click.

## 2. Install the programs

Git, Python, MSYS2 (which has the C compiler) and .NET 10 (for the shader translator). Answer any prompts with `Y`.

```
winget install --id Git.Git -e
```

```
winget install --id Python.Python.3.14 -e
```

```
winget install --id MSYS2.MSYS2 -e
```

```
winget install --id Microsoft.DotNet.SDK.10 -e
```

The Visual Studio Build Tools provide the linker for the shader translator. **This downloads about 3–5 GB and takes 10–20 minutes.** An installer window shows the progress and closes by itself at the end:

```
winget install --id Microsoft.VisualStudio.BuildTools -e --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

Update MSYS2. **Run this command twice**, because the first run only renews the base packages and then exits:

```
C:\msys64\usr\bin\bash.exe -lc "pacman -Syuu --noconfirm"
```

Install the compiler and libraries (about 1–2 GB):

```
C:\msys64\usr\bin\bash.exe -lc "pacman -S --needed --noconfirm make mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-lld mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-sdl3 mingw-w64-ucrt-x86_64-opus mingw-w64-ucrt-x86_64-libvpx mingw-w64-ucrt-x86_64-zstd mingw-w64-ucrt-x86_64-vulkan-devel mingw-w64-ucrt-x86_64-vulkan-memory-allocator mingw-w64-ucrt-x86_64-shaderc mingw-w64-ucrt-x86_64-spirv-tools"
```

**Now close the terminal and open it again**, so Windows finds the new programs. Then check:

```
python --version
```

Expected output: `Python 3.14` or newer. Older versions do not work.

```
dotnet --version
```

Expected output: a number starting with `10.`

```
C:\msys64\ucrt64\bin\clang.exe --version
```

Expected output: among others, `Target: x86_64-w64-windows-gnu`.

## 3. Get the project

Everything goes under `C:\PokiNative`. Paths without spaces save trouble later.

```
mkdir C:\PokiNative
```

```
cd C:\PokiNative
```

```
git clone https://github.com/Grunttanamo/PokiNative.git repo
```

```
cd C:\PokiNative\repo
```

Set up the Python environment:

```
python -m venv .venv
```

```
.venv\Scripts\python -m pip install -r tools\requirements.txt
```

Expected output at the end: `Successfully installed ...`

From now on, always start the tools with `.venv\Scripts\python`.

## 4. Enter your game files

Keep the dumps and `prod.keys` **outside** the repo, for example in `C:\PokiNative\dumps\`.

```
copy config.example.toml config.local.toml
```

```
notepad config.local.toml
```

Enter the **paths** to the base game, the update and `prod.keys`, and save. For a NUP package, set `update = ''`; the package supplies the game update. A NUP alone needs no `prod.keys`: you may set `prod = ''`. For NSP/NUP, the launcher's Setup page has separate **Folder…** and **ZIP…** buttons for optional firmware; you can also pass its folder or `.zip` path to the setup tools. If you have no separate DLC, write `dlc = []`. Git ignores this file, so it stays with you.

For NUP or NSP manual setup, supply your firmware folder or `.zip` when extracting the shared fonts, or skip that step to use the free fallback fonts (no button icons). For an XCI, the system fonts come from the cartridge image and no firmware argument is needed.

## 5. Unpack the game files

Unpack the program files (about a minute):

```
.venv\Scripts\python tools\extract.py
```

Expected output: a report between two lines of `=====`. A line with `error:` usually means a path from step 4 is wrong.

Get the system fonts (a few seconds):

```
.venv\Scripts\python tools\extract_fonts.py --firmware "D:\Switch\Firmware\registered"
```

Expected output: among others, six lines from `font 0 standard: ... bytes` to `font 5 nintendo-extension: ... bytes`. A firmware `.zip` works the same way (`--firmware "D:\Switch\Firmware.zip"`). If the last line says `error: That folder has no system font files (titles 0100000000000810-814)`, the folder is not your console's firmware.

If your base game is an XCI, run the command without `--firmware`. For an NSP or NUP without firmware it prints that the game uses the free fallback fonts, and extracts nothing:

```
.venv\Scripts\python tools\extract_fonts.py
```

For XCI/NSP inputs, build hactool, which merges the base game and update (under a minute). Skip this step for NUP:

```
.venv\Scripts\python tools\build_hactool.py
```

Merge the game data. **This takes about 5–20 minutes** and temporarily needs the roughly 30 GB of space:

```
.venv\Scripts\python tools\extract_romfs.py
```

Expected output: again a report between `=====` lines.

## 6. Build the shader translator

It turns the game's shaders into the language Vulkan understands. The first time, .NET downloads packages, so **expect 3–10 minutes**:

```
.venv\Scripts\python tools\build_xlate.py
```

Expected output at the end: `built ...\build\xlate\totk_xlate.exe (... MB) in ... s`. The name comes from the project the translator was taken from.

## 7. Translate and build the game

First prepare the frame rate patches. **Don't skip this step, or the game will only run at 30 FPS:**

```
.venv\Scripts\python tools\fps_patches.py
```

Expected output at the end: `patch table: ... written to ...\build\fps_patches.txt`. If the tool reports `sites differ`, this is not Violet 4.0.0.

Translate the game code to C and compile it. **This takes 10–40 minutes**, and your PC will be fully loaded and may get loud. In between you will see lines like `125/400 files, 300s`:

```
.venv\Scripts\python tools\lift.py
```

Expected output: a report containing `Compiled: 404 of 404 files (0 errors)` or similar, with 0 errors.

Build `pokinative.exe` (up to 10 minutes):

```
.venv\Scripts\python tools\build_game.py
```

Expected output at the end: `build\game\pokinative.exe: file ... MiB`.

Self-test (a few seconds, needs no game data):

```
build\game\pokinative.exe --selftest
```

Expected output at the end: `selftest: passed (0 failures)`

## 8. Start the game

```
.venv\Scripts\python tools\run_with.py
```

**Good to know for the first start:**
- The window opens behind your other windows, and its taskbar icon flashes. Click it.
- Setup prepares about 36,000 known game shaders for your graphics driver. Later launches also prewarm previously learned Vulkan pipelines and read up to 512 MiB of RomFS ranges used in earlier sessions into the OS file cache, in the background. The first play session and the first visit to a new area can still stutter; Windows may also evict warmed file data when memory is needed elsewhere.
- **F11** toggles fullscreen, **F10** the performance overlay, and **Esc** releases the mouse. A click in the window captures it again.

Close the game with the **X** on the window.

## 9. Set up PC Settings in the main menu

**For Violet 4.0.0 one command is enough.** It copies the list that comes with PokiNative into place:

```
copy tools\data\ui_patch_violet_4.0.0.txt game\ui_patch.txt
```

At the next start **PC Settings** is in the main menu under Options, and you can skip the rest of this step. For another game version:

For the "PC Settings" entry to appear in the game's main menu (X), you need a list that matches your game files. It stays under `game\`. Until then the game runs normally, with the settings in the menu on **F1**.

```
.venv\Scripts\python tools\pc_menu.py
```

The first time, the tool reports `game/dump lacks the unpacked menu files`. This is normal. Start the game once like this:

```
.venv\Scripts\python tools\run_with.py DATA_WATCH=1
```

Play until you can open the main menu (X), open it and then **Options**, and close the game. Then run the tool again:

```
.venv\Scripts\python tools\pc_menu.py
```

Expected last line: `done: ...\game\ui_patch.txt`

At the next normal start (step 8), **PC Settings** is in the main menu under Options:

- **Picture:** fullscreen, window size, frame rate limit, frame sync, upscaling, sharpness, performance overlay. In
  windowed mode, 800 × 450 and 854 × 480 are available for a smaller window while keeping the game's Render scale at
  720p or higher; fullscreen uses the monitor size.
- **Pokémon population**, meaning how many wild Pokémon roam at once: Off (0), Switch (15, the default), Switch 2 (40), Enhanced (80) or Extreme (120, can lower the frame rate a lot). Change it during play in F1.
- **Controls:** left or right opens the page for key mapping, controller, rumble and mouse.

Frame rate limits above 60 are experimental: effects may stutter. Restart after changing the limit so walking indoors stays smooth.

**F1** opens the full in-game settings menu: Graphics, Distance & Detail, Settings, Controls, Advanced, Developer and Logs. The optional Saves page
still appears only when save slots are enabled. The game's **PC Settings** page under Options remains available too.
Graphics includes the game resolution, scaling, DLAA / DLSS, FSR 2, frame generation, lighting and shadows. Distance &
Detail includes terrain, objects, people and Pokémon. Settings includes game mode, performance compatibility options, volume and menu language. Advanced
keeps the lower-level Vulkan and troubleshooting options. Developer contains runtime logging, performance tracing,
the flight recorder, input recording and system-info tools. Runtime logging is on by default; turning it off suppresses
routine messages while fatal and crash reports remain available. Rows that need a restart are marked in the menu. Logs
shows the game log folder and can open it in Windows while the game is running.
The line under the tabs shows the current tab and the switch keys: press **Q / E** on the keyboard or **L1 / R1** on a
controller.

The compatibility-only page instead shows **Controls only (MENU_LOCK=1)** in its header and has no other tabs. Remove
the `MENU_LOCK=1` override (or set `MENU_LOCK=0`) to show the full menu.

To limit F1 to the Controls page for compatibility testing:

```
.venv\Scripts\python tools\run_with.py MENU_LOCK=1
```

## Updating

Get what's new and rebuild. This is usually much faster than the first time:

```
cd C:\PokiNative\repo
```

```
git pull
```

```
.venv\Scripts\python -m pip install -r tools\requirements.txt
```

```
.venv\Scripts\python tools\fps_patches.py
```

```
.venv\Scripts\python tools\lift.py
```

```
.venv\Scripts\python tools\build_game.py
```

Close the game first: while it runs, `pokinative.exe` cannot be overwritten.

## If something goes wrong

- **Save data:** it is in `build\profile\save\`. Back up that folder before trying anything big.
- **Log of the last run:** `build\game\logs\pokinative.log`. Show the last 80 lines like this:

  ```
  Get-Content build\game\logs\pokinative.log -Tail 80
  ```

  With the Full performance overlay enabled, Windows reads the hottest valid ACPI thermal zone and logs each zone name and value once. These firmware readings can be motherboard or ambient temperatures rather than the CPU package temperature, so CPU Temp may not match hardware-monitoring tools. Look for lines containing `perfmon: ACPI zone` to see which readings Windows exposes.

- **Reporting a problem:** copy the exact error message or these log lines into an [issue on GitHub](https://github.com/Grunttanamo/PokiNative/issues). Reports and the log contain names, numbers and addresses, but also paths from your PC, so have a quick look first. Dumps, keys and files from `game\` never belong there.

The project is still in development. Crashes and graphics errors can happen; what is open is listed in [progress.md](progress.md).

## Working on the project yourself

Once, turn on the protection that blocks commits containing game files:

```
git config core.hooksPath .githooks
```

Before every commit:

```
python tools/check_content.py --staged
```

Expected output: `check_content: OK`
