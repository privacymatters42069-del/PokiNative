<div align="center">

![PokiNative](docs/images/pokinative-logo.png)

# WARNING TO ALL PLAYERS! DO NOT RUN CODE IF YOU DONT UNDERSTAND ITS EFFECTS!!! You assume the risk of following or running code posted by strangers on Github issues postings, The contributors or maintainer may ask you to apply targeted fixes to your configuration .ini file but we will never ask you to download files or run powershell commands without building a rapport first, 99 percent of the time we will push fixes to the games code and ask you to either download a test version we made through github actions or a fresh release which you can verify on this projects page first, again we will not redirect you to external sites or ask you to run code on your machine!!!

# Read the following before install or if you have any questions, it may solve your issue and clarify the projects goals,limitations and its future
## Join the discussion on [github!](https://github.com/privacymatters42069-del/PokiNative/discussions) or post an issue [here](https://github.com/privacymatters42069-del/PokiNative/issues)


**Pokémon Scarlet & Violet, recompiled into a native PC game.**

*Native Windows and Linux x86-64 builds with a Vulkan renderer, built on your own PC from your own copy of the game. Not an emulator.*

**Quick start:** Use your own `.XCI`,`.NSP` or `.NUP`, the 4.0.0 update only (no other update works), and `prod.keys`; build with PokiNative's launcher or RecompLauncher.

# Thank you all for 22,000+ downloads and 100 stars on Github, over 440 players in the last 90 days and 190+ player reports on recomplauncher with 2.8k+ saves, Its so exciting and so fulfilling to know we all are enjoying Paldea, hopefully soon we can all enjoy it together! :) 

</div>

---

> [!IMPORTANT]
> **if you want to use framegen DLSS Frame Generation in PokiNative requires an RTX 40-series or newer GPU. RTX 50-series is required for 3×/4× modes.**
> A DLSS DLL Download was added to the launcher for convenience,Turn on Windows' hardware-accelerated GPU scheduling (Settings > System > Display > Graphics) and restart the PC."

> [!IMPORTANT]
> **For a new game, keep Render scale at 1920×1080 until character creation is complete.** The character preview and ID photo can be misplaced or missing at other internal resolutions. After finishing character creation, change Render scale to your preferred size and restart the game. This is a temporary workaround while the capture and layout are fixed.

> [!IMPORTANT]
> **If the game crashes, try the two independent Compatibility switches in Settings.** The original mode changes GPU submission timing; **Keep hot memory active** sets `hot_cool = 0` and can be turned off again. On supported desktop PCs, enabling Resizable BAR may also improve performance; see the [launcher guide](docs/launcher.md#die-tabs) for the general UEFI/BIOS steps. Results vary by system.

> [!IMPORTANT]
> **This repository contains no game files and never will.** You need your own legally obtained copy of the game and the keys of your own console. Instructions for obtaining them will not be provided.
>
> Everything is built from your files, on your PC, for your own use. Do not share it.

## What is PokiNative?

PokiNative is an independent, non-commercial fan project. It takes the ARM64 code of *Pokémon Scarlet & Violet* (Nintendo Switch, 2022) and translates it into C code, which it compiles into a native Windows or Linux program. The Switch system and its graphics API are replaced by a runtime of our own, and the game draws its pictures through Vulkan.

# All credits to @Grunttanamo for making KarPur

In practice that means:

- **60+ FPS**
- **DLSS, DLAA and Frame Generation**
- **FSR 1,2 and 3** adjustable internal render resolution, screen-space lighting and framegen
- **keyboard,mouse and controller support!**
- **more wild Pokémon**

The **PokiNative Launcher** does all the building for you.

## Requirements

### Your game

| | What you need | Status |
|---|---|---|
| 🟢 | ***Pokémon Violet or Scarlet*, base game as `.xci`,`.nsp` or `.nup`** (a cartridge dump) | Tested by the maintainer |
| 🟢 | **Update 4.0.0 as `.nsp`** | Tested; the only supported update |
| 🟢 | **DLC as `.nsp`** (optional) | Confirmed working, including the story areas |
| 🟢 | **Firmware 22.5.0** used in testing for `.nsp` | Other versions should work |
| 🟢 | **prod.keys** You need **`prod.keys`** from the same console for an `.xci`, an `.nsp`, DLC or firmware. A `.nup` is unencrypted, so a `.nup` alone needs no `prod.keys`. |
| 🟡 | **Base game as `.nsp`** (an eShop copy, or an `.xci` converted from nsp causes errors) | Merges with the update since launcher. The system fonts come from the cartridge image, so an eShop copy takes them from your console's firmware (the launcher's optional *Firmware folder or .zip*). Without firmware it uses free fonts (Noto Sans CJK, which covers Latin, Japanese, Chinese and Korean) and the controller button icons in text stay blank |
| 🔴 | Other updates than 4.0.0 | Not supported |



### Your PC

| | |
|---|---|
| **System** | Windows 10 or 11, 64-bit; experimental x86-64 Linux with glibc 2.38 or newer |
| **Graphics card** | Vulkan 1.3 with a current driver. DLSS and DLAA works on RTX 30 series (Frame Generation requires an RTX 40-series or newer GPU. RTX 50-series is required for 3×/4× modes.) |
| **Processor** | 64-bit x86 with AVX2 (most CPUs from 2015 on). Older CPUs get a build of their own automatically; how well the game runs on them is still being tested: reports are very welcome |
| **Memory** | 16 GB RAM recommended |
| **Disk** | About **30 GB free** while building; about 13 GB stay in use afterwards |
| **Internet** | For the first build (about 250 MB of tools, all checked against fixed checksums) |
| **Resizable Bar Activated** | For better performance and less crash |

## At this time we recommend an SSD/HDD or NVME drive for installation, SD cards do work on steam deck but are limited in speed

### Platforms

| | Platform | Status |
|---|---|---|
| 🟢 | Windows 10 / 11 | Tested by maintainer(Ryzen 7 7800X3D, 9070XT,5600X3D, RTX 3080) |
| 🟢 | Linux, Steam Deck | Linux/Vulkan reports and pull requests are welcome. See [Linux launcher guide](docs/launcher-linux.md) |

## Status

**Milestone M7 of 7?: PC extras.** The game is playable: from the title screen into the open world, with battles, picnics, fast travel, saving and loading. Now the work is on PC features and polish.

| | Milestone | |
|---|---|---|
| ✅ | M0-M3 | Foundation, tools, the code translator, first sign of life |
| ✅ | M4 | First picture through Vulkan |
| ✅ | M5 | Playable |
| ✅ | M6 | Polish : 60 FPS ✅, DLSS / DLAA / Frame Generation ✅ (Frame Generation needs the separate supported Streamline files), FSR 2 ✅, launcher ✅, settings ✅, shader pre-build ✅, DLC ✅, render scale ✅, shadow quality ✅, detail and population controls ✅, Linux Audio Fix ✅|
| 🔄 | **M7** | PC Extras: , FSR 3 ✅,FSR 3 Framegen 🔄,Steam Controller Support 🔄,Ultrawide resolutions ✅,Photo folder for the in-game camera ✅, Mytery Gift support 🔄,Easy Mod Loader🔄,Portable Install ✅|

Details: [docs/roadmap.md](docs/roadmap.md) · daily log: [docs/progress.md](docs/progress.md)

## Features

### 🧈 Smooth play
- **60 FPS**, with the game's speed kept right, smooth effects and smooth walking indoors. Stay at 60 FPS for normal play: limits above 60 can break battle transitions and visual effects
- **Stutter reduction** (Settings tab, on by default, experimental): two contributed changes that let a
  window image be acquired again at its display time and let threads run without a virtual core until they ask for
  their core number. Measured as an improvement in play, but new, so they stay off until more people have tried them.
- **All shaders prepared during the build:** about 36,000+ shaders from your own game files are translated and handed to the graphics driver ahead of time. New areas, Pokémon and attacks appear without the stutter of first-time shader builds.

### ✨ Picture
- **NVIDIA DLAA**: smooth edges in the 3D world, at about 1 ms per frame.
- **NVIDIA DLSS**: the 3D world is rendered at your window's size, or at 4K and then scaled down.
- **DLSS Frame Generation**: 2× on RTX 40, up to 4× on RTX 50 cards. It needs Windows' hardware-accelerated GPU scheduling.
- (NVIDIA's files are not bundled. The launcher can download `nvngx_dlss.dll` from NVIDIA on request, or you can provide your own copy.)
- **AMD FSR 3 frame generation**: experimental launcher option; no extra files needed. Gameplay still needs testing.
- **AMD FSR 1** or bilinear scaling, with sharpness, when DLSS is off.
- **AMD FSR 2**: temporal anti-aliasing or window-sized upscaling on Vulkan, included with PokiNative. Moving characters and effects can leave trails until their own motion is tracked.
- **AMD FSR 3.1.4**: temporal upscaling and experimental frame generation on Vulkan, bundled with PokiNative; it can run at the game resolution or upscale to the window size, but moving characters and effects may leave trails. Frame generation is not verified in gameplay.
- **Render scale**: internal image sizes from 800×450 to 3840×2160, independent of the window size. Wide, tall and portrait formats are experimental; their UI, visibility and character framing still need work. Fullscreen uses the monitor size.
- **Ambient occlusion** and **Indirect light**: separate Off/Low/Medium/High settings for contact shading and screen-space colour bounce.
- **Handheld mode** The console's own (1280×720,a real speed gain) is selectable too, next to the usual Docked (1920×1080) — a genuine performance option for AMD
  and other non-NVIDIA cards, no reverse engineering required.
- **Graphics card** setting (Settings tab) picks which GPU runs the game when more than one is installed; NVIDIA-only
  features lock themselves off automatically once you pick a non-NVIDIA card.
- **Shadow quality** (Settings tab): the game's own sun shadow map is 1024×1024. x2, x3 and x4 take it up to
  4096×4096, which removes most of the jagged edges on shadows, and **Disabled** skips the shadow pass completely.
  It costs the game no memory: the map is reported to the game as the original size, so nothing is taken from the
  streaming it does for NPCs and wild Pokémon.
- At non-16:9 render scales, the HUD stays in a centred 16:9 area; some screens still need layout work.

### 🌿 A livelier Paldea
- **Wild Pokémon population**: choose 0, 15, 40, 80 or 120 during play. Use 0 for testing.

| Level | Pokémon at once | Good for |
|---|---|---|
| Switch (default) | 15 | the game as it ships |
| Switch 2 | 40 | playing |
| Enhanced | 80 | playing |
| Extreme | 120 | screenshots; can drop to about 35 FPS |

Switch 2 uses the spawn values of the fan mod [Pokémon Compass](https://compass.seri.studio) by Aria Seri and Kas Seri. The higher levels only raise the count. PokiNative contains these numbers, none of the mod's files.

- **People detail** and **Pokémon detail** can keep models at full detail farther away, up to 80 m. **Town people shown** offers the game's 12 or 24, 36 and 48 at once. Higher choices can increase memory pressure, so lower them if buildings or characters disappear.

- **No version exclusives** (off by default): the wild Pokémon that are exclusive to the other edition spawn in yours
as well — 66 spawn entries across Paldea, Kitakami and the Blueberry Academy, including the version-split paradox
Pokémon and Tauros' two breeds. Your own edition's Pokémon are unaffected.

- **No trade evolutions** (off by default): the 28 evolutions that can only happen through a trade work without one.
16 of them on reaching a level, 12 by holding an item and gaining a level during the day. Eight of those 12 use the
item they needed; the other four use a different one (see the table below). Both settings change values
in the data your own copy of the game already contains; PokiNative adds none.

| Evolution | Hold this | Instead of |
|---|---|---|
| Poliwhirl → Politoed | Leader's Crest | King's Rock |
| Slowpoke → Slowking | Leader's Crest | King's Rock |
| Clamperl → Huntail | Prism Scale | Deep Sea Tooth |
| Clamperl → Gorebyss | Splash Plate | Deep Sea Scale |

Onix, Scyther, Spritzee and Swirlix need no item.

### 🕹️ Controls
- **Mouse and keyboard or controller**; the mouse turns the camera.
- **New F1 Menu**! Change launcher options in game (Some options require a restart of the game)
- **Graphics**: display and image settings, including DLSS/FSR.
- **Distance & Detail**: detail and view distances for terrain, cliffs, objects, people and Pokémon, with Original Game, Recommended and Ultra presets.
- **Gameplay**: frame-rate settings, Balanced/Performance/Quality presets, and a performance overlay that identifies the game build.
- **Controls** Reconfigure your buttons on the fly
- **Advanced** Settings for testing and troubleshooting, Change them only when you know why!
- **Developer**: toggle routine runtime logging (on by default), view diagnostics, and copy system information. Fatal and crash reports remain available with logging off.
- **Logs!** 
Its texts are in English, German and Russian.
- **The launcher itself works with a controller** too (#30): the sidebar's tabs and Play follow the stick or D-pad, A
  opens a page or presses a button, B goes back.

### Windows input recording

Press **F2** to start or stop recording gameplay inputs. Recordings are saved in the `recordings` folder inside the
profile folder; if the profile is not yet available, the folder is beside the game executable. Press **F3** to choose
a `.pkr` file and replay it. F2 and F3 are reserved for these controls on Windows, even if assigned to gameplay.

The game keeps running while the file picker is open. Start playback from the same in-game situation as the recording;
no save or savestate is restored. Playback can change your save, so use a backup. It replaces live gameplay buttons and
sticks until it finishes; there is no stop-playback hotkey. It uses elapsed real time, so pauses, loading and randomness
can make it diverge. A crash is not
guaranteed to repeat. Motion sensors and text entry are not recorded. If the game crashes during recording, the latest
input changes are kept when possible, but the recording can end up to a second early or be incomplete. This feature has
not been tested in gameplay yet.

### 💾 Experimental savestates

Savestates let you return to a moment in gameplay. They're enabled by default without an INI file. On Steam Deck, you can assign **F5** and **F7** to two buttons in Steam Input.

1. Press **F5** to save. Wait for the on-screen confirmation before loading or quitting.
2. Press **F7** to load the latest savestate for the active save slot. You'll lose any progress made since that snapshot.

Each **F5** replaces the previous savestate for that slot. Look for the `savestate` folder beside your savegame folder (by default, `<profile>/savestate/`; slots use `savestate@2`, mod packs `savestate-<pack>`). Allow several GiB of free space. Gameplay pauses while saving or loading.

On Windows, savestates are stored in the `windows` subfolder and cannot be shared with Linux. Windows support has not yet been tested in gameplay.

**Keep a regular in-game save.** Some game states can't be restored, and loading can stall. If that happens, restart the game and use your regular save. Only load savestates you created yourself.

### 🧰 The PokiNative Launcher
- **One file**: no installation and no administrator rights.
- **Home**: a start page in your edition's colours, with Play, the state of your build, your last save and **your current team** (name and level, read when the game saves) at a glance.
- **Setup**: builds the game from your dumps, shaders included. A stopped build goes on where it stopped.
- **Settings**: fullscreen, window size, Render scale, GPU choice, DLSS/FSR 2, lighting, shadows, population, detail distance, two independent compatibility switches and Balanced, Performance and Quality presets. The general presets leave image-pipeline settings unchanged; environment-fixed settings are not changed.
- **Controls**: keyboard, mouse and controller, with swapped sticks and an inverted camera.
- **Saves**: export your save as a `.zip`, import one, open its folder, or restore one of the last saves.
- **Mods** (experimental, only a few mods tried so far): add your own mods (a folder or a `.zip`, for example from NexusMods) and switch each on or off. Nothing of your game is replaced: PokiNative gives the game a mod's file as it loads the original. The tab follows `mod_files` in the game's settings and offers optional size and BNTX filters for large texture packs. Files a mod adds and a mod's code (`exefs`) are not supported yet.
- **Tools**: allows you to pack your own NUP (all you need is the switch firmware.zip or folder)
- **Repair** and **Update**: only what changed is rebuilt. Your saves and settings stay.
- **Separate launcher copies**: when old shared settings exist, the first launch offers to reuse them or start a fresh profile beside that launcher (or in a per-launcher user-config folder if needed). Choose a separate target folder for a separate game build.
- **Feedback**: a ready-made report about your system for a GitHub issue.

## Getting started

1. **Download** `PokiNative-Launcher.exe` for Windows or `PokiNative-Linux-Launcher.AppImage` for Linux from the [0.7.9 release notes](docs/releases/0.7.9.md) · [releases page](https://github.com/privacymatters42069-del/PokiNative/releases). Windows may warn that the file is unknown, because it is not signed: choose *More info* → *Run anyway*. Linux instructions are in the [AppImage guide](docs/launcher-linux.md).
2. **Choose your files** in the *Setup* tab:
   - the base game (`.xci`, an eShop `.nsp` or a `.nup`; for `.nsp` and `.nup` optionally your console's firmware as a folder or a `.zip`, for the console's own fonts with the button icons)
   - the update and DLC (`.nsp`)
   - `prod.keys` (not needed for a `.nup` alone)
   - a target folder with at least 30 GB free; spaces in its path are supported
3. **Press Build.** The first build takes about 30-60 minutes and keeps your PC busy:
   - the launcher downloads Python and the compiler from their official sources
   - it translates the game's code
   - it compiles `pokinative.exe`
   - finally, it prepares all shaders
4. **Play**: press *Play*, or use the shortcut **Pokémon Violet (PokiNative)** that the launcher puts into your target folder.

Your dumps, your keys and the built game stay on your PC. A guide in German is in [docs/launcher.md](docs/launcher.md). If you want to do everything by hand, see [docs/setup-windows.en.md](docs/setup-windows.en.md) ([Deutsch](docs/setup-windows.md)).

### Use RecompLauncher

- Install PokiNative from its page in RecompLauncher, then provide your own `.xci`, `.nsp` or `.nup`, the 4.0.0 update (not for a `.nup`), and `prod.keys` from your console (not for a `.nup`, which is unencrypted, unless you add DLC); DLC is optional. RecompLauncher runs PokiNative's normal build in the background and starts the game when it finishes. For an `.nsp` or `.nup`, a RecompLauncher version with the new "other" input also asks for your console's firmware (a folder or a `.zip`, optional); without it the game uses free fonts and the button icons stay blank.



## Troubleshooting

<details>
<summary><b>The build stops with an error about the firmware, or the button icons in the game's text are blank</b></summary>

Your base game is an `.nsp` or `.nup`, or an `.xci` converted from one. The game's system fonts come from the cartridge image, which an eShop copy does not have. Without firmware PokiNative uses free fonts (Noto Sans CJK, which covers Latin, Japanese, Chinese and Korean text), so the game plays, but the controller button icons in its text stay blank: those exist only in the console's own font. For the console's fonts, choose your console's firmware in the launcher's *Setup* as **Firmware folder or .zip**: the folder with the `.nca` files of your console's system, for example an emulator's `nand\system\Contents\registered`, or a `.zip` of it. Then press **Build** again. If the build says the folder or `.zip` has no system font files, it is not your console's firmware (titles 0100000000000810-814 are missing). A cartridge dump (`.xci`) needs no firmware.
</details>

<details>
<summary><b> Does PokiNative support mods? (Like Compass)</b></summary>

The short answer is yes, Compass for example needs a conversion tool made by @finalpantasy for now [link](https://github.com/privacymatters42069-del/pokinative-compass-converter)

PokiNative can run experimental RomFS replacement mods: mods that replace a file already in the game, such as textures (.bntx), if the game’s file format is supported. You can add them as a folder or .zip in the launcher’s Mods tab. Mods that add new files aren’t supported, and only a few mods have been tested, so they may cause crashes. [See launcher mod notes.](https://github.com/privacymatters42069-del/PokiNative/blob/testing/docs/launcher.md)

There’s also a separate, more advanced tool for some exefs plugin mods. It has limits—including one plugin per mod, and no replacement of the game’s main, sdk, or subsdk0 modules. It’s not the same as enabling a code mod in the launcher’s Mods tab. Details: [exefs plugin instructions.](https://github.com/privacymatters42069-del/PokiNative/blob/testing/docs/exefs-plugins.md)
</details>


<details>
<summary><b>The game crashes right after the character creation</b></summary>

In the launcher, open **Settings** and turn on **Compatibility mode**, then **Save settings**. This sends the game's graphics work to the GPU at once, instead of slightly delayed. Far trees may flicker a little more, and the frame rate can drop a little.

Without the launcher, start the game from PowerShell in the folder of `pokinative.exe` like this:

```powershell
$env:TOTK_SUBMIT_DEFER = "0"
.\pokinative.exe
```

Please also send us a report (see below), so we can find the cause.
</details>

<details>
<summary><b>The build stops at the linking step with "Permission denied"</b></summary>

The game is still running from that folder and holds `pokinative.exe` open, so the new one cannot be written (#48).
Close the game and press **Repair** or **Update** again. The message names the cause in its last line, but it
arrives as a compiler error, which hides it.
</details>

<details>
<summary><b>The build stops at "Self-test"</b></summary>

Exit code `3221225501` means that the processor lacks an instruction set the build used (AVX2). Current builds detect this and build for your processor. Support for CPUs without AVX2 is **a test run**: the game builds and starts, and launcher 0.3.2 makes its math much faster there, but it has hardly been tried. Please tell us in a report how it runs (your CPU and the FPS). Press **Repair** in the launcher after updating it. If the self-test still fails, please send us the launcher log.
</details>

<details>
<summary><b>The game crashes or freezes somewhere else</b></summary>

Use the launcher's **Feedback** tab with **Attach log**, or open an [issue](https://github.com/privacymatters42069-del/PokiNative/issues) and attach the whole `build\game\logs\pokinative.log` from your target folder. Please send the whole file: the last lines alone rarely show the cause. Name your graphics card and its driver version too.
</details>

## Feedback

PokiNative is mostly tested on the maintainer's PC, so reports from other systems help a lot. The launcher's **Feedback** tab fills in:
- your launcher version, game, update and DLC
- your GPU, CPU, RAM, Windows version, and GPU Driver Version

You add a few words, and with *Attach log* the end of the game's log. **Open on GitHub** opens it as a filled-in [issue](https://github.com/privacymatters42069-del/PokiNative/issues). You need a free GitHub account for that, and reports are public. Without an account, *Copy report* copies the report for anywhere else.

## Known limits

**This section is to set player expectations, GameFreak did not create a perfect game...this recomp aims to fix as many issues as we can but our goal remains stability,on parity features and a better experience than emulation or the Switch 2 update**

- Render scale changes the game's internal output resolution. The character creation preview and ID photo are currently reliable at 1920×1080; switch scales after creating your character. Wide, tall and portrait layouts remain experimental.
- Online features (Union Circle, trading, Tera Raid matchmaking) are not available. **We are working on implemenation in the future**
- The evolutions that would need a trade have an offline route instead (**No trade evolutions** in Settings); because the game cannot name some items in an evolution condition, four of them take a level instead of an item and four take a different item.
- People and Pokémon detail distance and the number of town people are configurable. Tree and grass visibility still follows the game's own streaming and culling decisions.
- PokiNative can run experimental RomFS replacement mods: mods that replace a file already in the game, such as textures (.bntx), if the game’s file format is supported. You can add them as a folder or .zip in the launcher’s Mods tab. Mods that add new files aren’t supported, and only a few mods have been tested, so they may cause crashes. [See launcher mod notes.](https://github.com/privacymatters42069-del/PokiNative/blob/testing/docs/launcher.md)
- There’s also a separate, more advanced tool for some exefs plugin mods. It has limits—including one plugin per mod, and no replacement of the game’s main, sdk, or subsdk0 modules. It’s not the same as enabling a code mod in the launcher’s Mods tab. Details: [exefs plugin instructions.](https://github.com/privacymatters42069-del/PokiNative/blob/testing/docs/exefs-plugins.md)

## How it works

1. **Lifting**: the game's ARM64 executables are translated into C code automatically.
2. **Runtime**: our own code stands in for the Switch operating system, including threads, files, input and audio.
3. **Graphics**: the Switch graphics API (NVN) is mapped to Vulkan. The game's shaders are translated with the Ryujinx shader translator.
4. **Build**: Clang compiles everything into an `.exe`, on the player's own PC.
5. **Run-time patches**: the game's menus and data are extended as the game loads them. Your game files on disk stay untouched.

PokiNative builds on the MIT-licensed [TotK Recomp](https://github.com/valentderah/totk-pc-recomp) and [LAS Recomp](https://github.com/peiikai/LASRecomp). Code taken from other projects is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Built with AI

This project would not exist without AI. An AI coding agent ([Claude Code](https://claude.com/claude-code) by Anthropic) wrote most of the code and documentation for PokiNative. It also plans the work, explains every step, and analyses the reports and crash logs. The current agent in use is Github Copilot

The maintainer owns the game and the console, runs and tests every build on real hardware, and decides what goes in. The rules the agent works under are in [CLAUDE.md](CLAUDE.md).

## Contributing

Read [CLAUDE.md](CLAUDE.md) first for the project rules. Enable the protective hook once per clone:

```
git config core.hooksPath .githooks
```

Before every commit, run:

```
python tools/check_content.py --staged
```

## License

The project's own code is under the [MIT License](LICENSE); third-party code keeps its own license. The license grants nothing for the game.

PokiNative is an independent, non-commercial fan project. It is not affiliated with or endorsed by Nintendo, The Pokémon Company, Game Freak or Creatures Inc. *Pokémon*, *Pokémon Scarlet*, *Pokémon Violet* and *Nintendo Switch* are trademarks of their respective owners.
