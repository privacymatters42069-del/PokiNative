# Future Cleanup and Optimization Ideas

This document collects observations and ideas for future improvements regarding unnecessary file generation, build artifacts, and application cleanup opportunities.

---

## Unnecessary Files in Build Output (Real Observations from C:\Users\Admin\Downloads\PokeNative-Play\PokiNative)

**Observation:** Actual player build folder contains unnecessary files totaling significant space:

**Root-level files that are NOT needed by players:**
- `README.md` (22 KB) — developer documentation
- `README-old.md` (20.5 KB) — historical documentation  
- `CLAUDE.md` (0.4 KB) — AI agent guidelines
- `.gitignore` (1.1 KB) — version control metadata
- `.gitattributes` (0.1 KB) — git configuration
- `config.example.toml` (0.8 KB) — example configuration (players use config.local.toml)
- `LICENSE` (1.1 KB) — optional (keep for transparency? or link to online)
- **Subtotal: ~65 KB at root level alone**

**Directories that contain ONLY documentation (can be excluded entirely):**
- `docs/` — 49 files including:
  - `*.md` files: launcher.md, launcher-linux.md, launcher-checks.md, roadmap.md, progress.md, progress-archive-de.md, setup-windows.en.md, setup-windows.md, memory-hierarchy.md, exefs-plugins.md
  - `releases/` subdirectory with version history (0.3.8.md through 0.4.7.md)
  - Images: pokinative-logo.png
  - **None of these are needed to play the game**

**Version control directories:**
- `.github/` — empty in build (workflows, actions, CI/CD configuration)
- `.githooks/` — 1 file (pre-commit hook, used only during development)
- **Neither needed for gameplay**

**Directories that might be partially unnecessary:**
- `tests/` — 19 files (Python test suite, not needed for players)
- `tools/` — includes both needed (setup_build.py, build scripts) and unneeded files
  - Needed: setup_build.py, setup_build_*.py, build scripts
  - Unneeded: testing scripts, documentation scripts, utility scripts
- `launcher/` — source code (players run compiled launcher.exe, not source)
- `launcher-linux/` — source code (players run compiled AppImage, not source)
- `runtime/` — source code (compiled into pokinative.exe)

**Files that MUST be included (verified in actual build):**
- `recomplauncher.json` (6.4 KB) — required for RecompLauncher integration
- `config.local.toml` (0.2 KB) — player's game configuration
- `THIRD_PARTY_NOTICES.md` (12.8 KB) — license attribution (keep)
- `launcher.log` (347.8 KB) — build log (could be cleaned up after first build completes)
- `build/` directory — compiled game and assets
- `game/` directory — extracted game files
- `python/` — Python runtime (needed for tools)
- `toolchain/` — compiler and build tools (needed for compilation)
- `tools/setup_build.py` and related build scripts
- Build system files (Clang, etc.)

**Current handling:**
Looking at build artifacts, these files are present but unnecessary. The workflow/builder includes everything from the source repo without filtering player-only files.

**Potential improvement:**
Create an exclusion list for the build process to:
1. Exclude entire `docs/` directory (~100+ KB)
2. Exclude `.github/` and `.githooks/` directories
3. Exclude `README*.md`, `CLAUDE.md`, `.gitignore`, `.gitattributes`
4. Exclude `tests/` directory
5. Exclude launcher source code (`launcher/`, `launcher-linux/`) after compilation
6. Exclude runtime source code (`runtime/`) after compilation
7. Optionally clean `launcher.log` after first successful build
8. Keep `recomplauncher.json`, `THIRD_PARTY_NOTICES.md`, build tools, and essential scripts

**Estimated space savings: 200-300+ KB per installation** (may be significant on Steam Deck or limited storage)

**Related files:**
- [.github/workflows/build-launchers.yml](../.github/workflows/build-launchers.yml) — artifact definition
- [tools/make_launcher.py](../tools/make_launcher.py) — payload collection logic
- [tools/make_appimage.py](../tools/make_appimage.py) — Linux AppImage payload
- [tools/setup_build.py](../tools/setup_build.py) — build entry point
- [launcher/PokiNativeLauncher.csproj](../launcher/PokiNativeLauncher.csproj) — launcher build configuration
- [launcher-linux/PokiNativeLauncher.Linux.csproj](../launcher-linux/PokiNativeLauncher.Linux.csproj) — Linux launcher build

**Impact consideration:**
- Reduces disk space needed for player installations
- Makes build folder cleaner and easier to understand
- Must verify no build scripts depend on excluded files
- Launcher's own logs (launcher.log) can grow large and should be managed

---

## Launcher Naming and Versioning

**Observation:** The build workflow produces both versioned and unversioned launcher executables:
- `PokiNative-Launcher.exe` (fixed name, for releases and installations)
- `PokiNative-Launcher.exe` (unversioned, copied by Builder.cs during build)

The unversioned copy is created by `launcher/Builder.cs` in the `Install()` function:
```csharp
string self = Environment.ProcessPath ?? "";
string copy = Path.Combine(target, "PokiNative-Launcher.exe");
if (self != "" && !string.Equals(...)) File.Copy(self, copy, overwrite: true);
```

**Current behavior:**
- Workflow produces both files in release artifacts
- Builder.cs always copies the launcher to `PokiNative-Launcher.exe` regardless of the source filename
- Maintains compatibility with RecompLauncher and existing installations

**Potential improvement:**
- Change Builder.cs to preserve the original launcher filename instead of always creating an unversioned copy
- Example: `string copy = Path.Combine(target, Path.GetFileName(self));`
- Eliminate the duplicate file and reduce release artifact size
- May require updating RecompLauncher integration if it expects the unversioned name

**Related files:**
- [launcher/Builder.cs](../launcher/Builder.cs) - `Install()` function (line ~243)
- [.github/workflows/build-launchers.yml](../.github/workflows/build-launchers.yml) - release artifact generation
- [launcher-linux/Updates.cs](../launcher-linux/Updates.cs) - asset naming patterns

**Decision point:** Requires clarification on whether RecompLauncher or legacy installations depend on the unversioned `PokiNative-Launcher.exe` name. If so, versioning strategy would need revision.

---

## Notes for Future Sessions

Add observations here as you discover opportunities for:
- Eliminating redundant build outputs
- Reducing unnecessary intermediate files
- Optimizing release artifact sizes
- Streamlining file generation in workflows
- Cleanup of temporary build directories
- Log file management during/after builds
