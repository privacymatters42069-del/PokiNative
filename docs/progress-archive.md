# Archived Progress

Historical progress entries moved from `progress.md` on 2026-12-08. Entries are preserved in their original order. Search this file for older topics; the historical German log remains in `progress-archive-de.md`.

## Rebased onto 0.4.7 and fixed the stock-default probe assertion (2026-12-04)

- Rebased getter-cost (19 commits) onto upstream/testing `47d83d9` (release 0.4.7; 45 commits since `208df0f`). Every conflict was the top of docs/progress.md (resolved keeping both sides); upstream's new `TOTK_LOCK_SPIN_US` (ArbitrateLock tag-word watch, PR #103) coexists with the wait/lock spins of 082cae1 as separate mechanisms in kernel.c. No runtime sources were added or removed upstream, so build.ninja needed no regeneration. The merged tree builds and links (114 TUs, clang) and `--selftest` passes (0 failures).
- `--probe-settings`, `--probe-nvn` (814 checks), `--probe-nvn-tex` (133 cases) and `--probe-texup` pass. `--probe-cfg` failed one new assertion from upstream's af109f8 ("Show stock-default status in system info"): it expected `TRACE = b (built-in default not recorded)`, but TRACE has a CfgMeta entry with an empty default, and sysinfo.c classifies an empty default as "no fixed built-in default" - the wording the neighboring GPU_INDEX assertion correctly expects and passes with. "Built-in default not recorded" is the no-metadata branch for keys without CfgMeta at all. The assertion, not the report, was wrong; [runtime/cfg_probe.c](../runtime/cfg_probe.c) now expects the classification the code prints. Upstream's own progress entry says these assertions were compiled but not executed, so this is their first execution.
- Verification: after the fix, `--probe-cfg` fails only the documented read-only-ini artifact of a root container (the 2026-11-29 entry has the details); build and link clean; the rebased binary is staged as `pokinative-test-<tip>` (sha256 verified, marker strings checked).
- Changed files: [runtime/cfg_probe.c](../runtime/cfg_probe.c) and this record.
- Next: the PR text for the branch. It must also correct #91's description: the nn::os getters are standalone lifted functions (pokinative.map: sdk+0x377320 = f_7005377320, sdk+0x379fc0 = f_7005379fc0; whole functions in the generated C), not "mid-function regions".

## Restrict release preparation to three-part versions (2026-12-04)

- The Prepare release workflow now accepts versions such as `0.4.7` and rejects four-part versions. If the README no longer contains a link to the previous release notes, the workflow adds the new notes link beside the releases-page link instead of failing before preparation.
- Changed files: [.github/workflows/build.yml](../.github/workflows/build.yml) and this progress record.
- Verification: checked the version validation and README-link update against the current README, including the missing previous-notes-link case; `git diff --check` passed.
- Remaining limitation: the GitHub Actions workflow has not been run in GitHub; the workflow still requires the previous release's Linux AppImage filename in the README.
- Next: run Prepare release with `0.4.7` on the intended branch.

## Select the Windows target explicitly for game builds (2026-12-04)

- Windows game builds now pass `--target=x86_64-w64-windows-gnu` to generated-code compilation, runtime compilation, and linking. This makes the intended Windows target explicit so `_WIN32` and the selected headers are consistent; it addresses the FSR3 `wcscpy_s` redeclaration seen in the 0.4.6.10 build log.
- Changed files: [tools/build_game.py](../tools/build_game.py) and this progress record.
- Verification: `python tools/check_compile.py` passed for 130 files; the failing `ffx_shader_blobs.cpp` compiled with the explicit target; `python tests/test_build_game_metadata.py` passed all 3 tests; `git diff --check` passed.
- Remaining limitation: the exact Clang 23.1.4 unpacked in the tester's install is not available here. The local Clang 23.1.6 compiled the source with the explicit target, but a full player build and test release have not been run.
- Next: prepare a test build with this change and confirm the FSR3 compile succeeds on the affected installation before resuming Frame Generation testing.

## Show stock-default status in system info (2026-12-04)

- The in-game Copy system info report now labels configured settings that match or differ from a fixed built-in default. Settings with no fixed default or no default metadata are identified as not comparable rather than guessed. Environment overrides retain their source label.
- Added focused `--probe-cfg` assertions for changed, matching, and non-comparable settings.
- Changed files: [runtime/sysinfo.c](../runtime/sysinfo.c), [runtime/sysinfo.h](../runtime/sysinfo.h), [runtime/cfg_probe.c](../runtime/cfg_probe.c), and this progress record.
- Verification: `python tools/check_compile.py` passed for 130 files; `git diff --check` passed. The probe assertions compile but were not executed because this workspace has no runtime executable.
- Remaining limitation: settings without a fixed `CfgMeta` default cannot be reliably classified as stock or changed; the report explicitly marks them as such.
- Next: run `pokinative.exe --probe-cfg` from a test runtime build, then confirm the in-game Copy system info report shows the new status labels.

## Windows CPU wins on by default: process priority and a short lock spin (2026-12-03)

- `TOTK_PROCESS_PRIORITY=above` (default, Windows only): [runtime/main.c](../runtime/main.c) `apply_priority` sets the process to the Above Normal priority class before anything else starts, through the new `plat_process_priority` ([runtime/platform/win32.c](../runtime/platform/win32.c); a no-op on Linux). Set `TOTK_PROCESS_PRIORITY=normal` (or `process_priority = normal` in `pokinative.ini`) for the old behavior: the Normal class. F1 menu: Advanced, Scheduling, "Game process priority".
- `TOTK_LOCK_SPIN_US=20` (default): [runtime/kernel.c](../runtime/kernel.c) `lock_spin` makes SVC 0x1A ArbitrateLock watch the lock's tag word for up to 20 microseconds before it blocks. Horizon already returns from ArbitrateLock without waiting when the tag is no longer `owner | WAITERS_BIT`, and the SDK's lock loop then retries in user mode, so the early return is a wait the guest allows. It does not spin while a thread waits for a virtual core. `TOTK_LOCK_SPIN_US=0` turns it off (`lock_spin_us = 0` in `pokinative.ini`). F1 menu: Advanced, Scheduling, "Short wait on busy locks". `TOTK_TRACE=sched` prints how many spins ended early, every 10 s.
- Both keys are in the `performance` section of `pokinative.ini` and in the F1 menu (restart to apply).
- Evidence and the exact A/B numbers are in the pull request description.

## Review Windows and Linux launcher parity (2026-12-03)

- Reviewed recent Windows launcher work against Linux. The Linux Home page already has the corresponding edition banner/logo, help card, team display and DLC indicator; its layout is platform-specific. Linux already installs an edition-branded AppImage shortcut, so the Windows `.lnk` icon change does not apply directly.
- Added the applicable settings-choice normalization to Linux, preventing equivalent formatted values from appearing as duplicate entries. Added an elapsed build timer and phase-duration log entries for project unpacking, Python setup, build planning, each setup step, finalization, launcher installation, and total elapsed time.
- Changed files: [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs), [docs/launcher-linux.md](./launcher-linux.md), and this progress record.
- Verification: Linux-targeted `dotnet build launcher-linux\PokiNativeLauncher.Linux.csproj --no-restore --verbosity:minimal -p:RuntimeIdentifier=linux-x64` succeeded with 0 warnings/errors; `dotnet run --project launcher-linux\PokiNativeLauncher.Linux.csproj --no-restore -p:RuntimeIdentifier= -p:SelfContained=false -- --self-check` passed all 40 checks; the Windows launcher build succeeded with 0 warnings/errors; `python tools/check_launcher.py`, `python tools/check_content.py`, and `git diff --check` passed.
- Remaining limitation: the Linux launcher has not been visually tested during a live build; no game build or in-game integration test was run.
- Next: verify the elapsed display and `TIMING` lines during a live Linux player build.

## Require cross-platform launcher review (2026-12-03)

- Added a shared agent rule requiring Windows and Linux launcher review for launcher UI or behavior changes. Implement the corresponding platform change when applicable; otherwise record why it does not apply.
- Changed files: [.github/copilot-instructions.md](../.github/copilot-instructions.md) and this progress record.
- Verification: documentation-only change; `git diff --check` passed.
- Remaining limitation: none.
- Next: apply this review rule to future launcher changes.

## Consolidate AI agent repository rules (2026-12-03)

- Merged the Copilot-specific guidance and shared project rules into `.github/copilot-instructions.md`, which is now the canonical rule set for Copilot and other AI coding agents. Replaced its template project context with the verified project overview, technologies, and validation entry points.
- Reduced `CLAUDE.md` to a pointer to the shared rules plus the requirement to read the roadmap and progress log at each session start, preventing the two agent instruction files from drifting apart.
- Changed files: [.github/copilot-instructions.md](../.github/copilot-instructions.md), [CLAUDE.md](../CLAUDE.md), and this progress record.
- Verification: documentation-only change; reviewed both files and checked the diff for whitespace errors.
- Remaining limitation: agents must follow the pointer in `CLAUDE.md` and load the canonical Copilot instructions file.
- Next: keep future repository-wide agent-rule changes in `.github/copilot-instructions.md`; change `CLAUDE.md` only for the shared-file pointer or Claude-specific bootstrapping.

## Apply script frame-step patch to mod overlays (2026-12-03)

- `TOTK_SCRIPT_STEP` now also scans `.blua` files served from RomFS overlays, so replacement scripts receive the same frame-rate-aware 1/30-to-frame-step conversion as original RomFS and Oodle-decoded data.
- The overlay reader reads at most seven surrounding bytes on either side of a script read, allowing 8-byte constants split across arbitrary read boundaries to be recognized without copying the entire file. Other overlay file types are unchanged. Added no-game-data self-tests for complete values, prefix/suffix-split values, and incomplete values.
- Changed files: [runtime/data_patch.c](../runtime/data_patch.c), [runtime/romfs.c](../runtime/romfs.c), [runtime/host.h](../runtime/host.h), [runtime/main.c](../runtime/main.c), and this progress record.
- Verification: `python tools/check_compile.py` checked 130 runtime files with 0 failures using MSYS2 UCRT64 Clang; `python tools/check_content.py` passed; `git diff --check` passed.
- Remaining limitation: the no-game-data self-test is wired into `pokinative.exe --selftest` but could not be run here without rebuilding the executable. `TOTK_DATA_FIND` output still does not identify overlay-file offsets.
- Next: run the game executable's `--selftest` and test a mod containing an overlay `.blua` script; confirm the log reports overlay script-step replacements and indoor walking updates at the selected frame limit.

## Log build phase durations (2026-12-03)

- Build and Repair now append one `TIMING` line per launcher phase and `setup_build.py` step to `launcher.log`. Each line reports a stable phase name, elapsed milliseconds, and whether it completed, failed, or was cancelled; a final line records the full launcher-run duration.
- Timed phases include project payload unpacking, Python setup, build planning, each step announced by the build tool (including extraction, lifting, compilation, and shader preparation), and launcher installation. The timing lines contain no game paths, game bytes, or key values.
- Changed files: [launcher/Builder.cs](../launcher/Builder.cs), [tools/check_launcher.py](../tools/check_launcher.py), [docs/launcher.md](./launcher.md), and this progress record.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check, including the timing check; `git diff --check` passed.
- Remaining limitation: durations identify the slow build step, not time spent within individual commands inside that step. No live first-build timing has yet been collected.
- Next: run a Build on a clean installation and inspect the `TIMING` lines in `launcher.log`; use the slowest phase to choose the next first-setup optimization.

## Show total build elapsed time (2026-12-03)

- Added an elapsed timer beside the Setup page's progress message. It updates once per second throughout Build or Repair and remains at the final total on success, failure, or cancellation. The display uses hours, minutes, and seconds for long shader-preparation runs.
- Added a launcher check for the timer's start, live updates, final stop, and right-aligned status-row placement.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [tools/check_launcher.py](../tools/check_launcher.py), and this progress record.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check, including the timer lifecycle check; `git diff --check` passed.
- Remaining limitation: the timer has not been visually checked during a live build on the maintainer's PC.
- Next: run a build that reaches shader preparation and confirm the elapsed clock increments beside the phase text and stops at the final duration.

## Keep formatted launcher setting choices (2026-12-03)

- The Windows launcher now matches probed setting values to existing choices after ignoring whitespace, letter case, and the `×`/`x` resolution separator. A profile value such as `1920 x 1080` therefore selects the existing formatted resolution instead of adding a raw duplicate at the bottom of the dropdown. Genuinely unsupported values remain available as custom entries.
- Added a launcher check for the normalization behavior and representative resolution, FPS, mode, and frame-generation values.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [tools/check_launcher.py](../tools/check_launcher.py), and this progress record.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check, including the new dropdown check; `git diff --check` passed.
- Remaining limitation: this checkout does not contain the maintainer's installed launcher or game profile, so the exact screenshots cannot be reproduced here.
- Next: build and run the updated launcher on the affected installation and confirm the formatted options remain without the raw duplicates.

## Restore edition-specific Windows shortcut icons (2026-12-03)

- Windows game shortcuts now use the launcher's existing Violet or Scarlet artwork instead of relying on the game executable's embedded icon. This restores an edition-coloured shortcut even when the optional game-icon extraction has no icon to add to `pokinative.exe`. The launcher wraps the matching embedded 256x256 PNG in a PNG-backed `.ico` and writes it beside the executable under ignored `build/game/`; the shortcut still targets the game executable.
- Added a launcher consistency check for the two assets, their embedding, edition selection, and shortcut icon path.
- Changed files: [launcher/Builder.cs](../launcher/Builder.cs), [tools/check_launcher.py](../tools/check_launcher.py), and this progress record.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `.venv\Scripts\python.exe tools\check_content.py` and `git diff --check` passed. Windows `System.Drawing.Icon` decoded both generated PNG-backed ICOs as 256x256.
- Remaining limitation: Explorer/taskbar rendering was not visually checked, and an existing installation's shortcut is updated when the launcher completes a build or repair—not just by replacing the launcher executable.
- Next: use the updated launcher to repair or rebuild the installation, then confirm the shortcut shows the matching Violet or Scarlet artwork.

## Report temporal reconstruction and presentation scaling separately (2026-12-03)

- The full performance overlay now shows final presentation scaling separately from temporal reconstruction. The temporal row reports the last successful DLAA/DLSS, FSR 2, or FSR 3 resolve with its version; if a backend is selected but did not resolve on the last frame, it says so rather than implying it was used. The FSR 1 row includes its shader-source version when applied.
- Runtime logs report the selected temporal backend and version, successful resolve dimensions and periodic resolve counts, FSR 3 fallback to FSR 2, and the final FSR 1 scaler selection/use. DLSS reports `nvngx_dlss.dll`'s Windows file version separately from NGX API `0x15`; the API number is not presented as the DLSS algorithm version. FSR 2/3 versions come from their vendored headers.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui_text.c](../runtime/ui_text.c), [runtime/ui_text.h](../runtime/ui_text.h), [runtime/vk_dlaa.c](../runtime/vk_dlaa.c), [runtime/vk_dlaa.h](../runtime/vk_dlaa.h), [runtime/vk_fsr.c](../runtime/vk_fsr.c), [runtime/vk_fsr2.cpp](../runtime/vk_fsr2.cpp), [runtime/vk_fsr2.h](../runtime/vk_fsr2.h), [runtime/vk_fsr3.cpp](../runtime/vk_fsr3.cpp), [runtime/vk_fsr3.h](../runtime/vk_fsr3.h), [runtime/vk_taa.c](../runtime/vk_taa.c), [runtime/vk_taa.h](../runtime/vk_taa.h), and this progress record.
- Verification: `python tools/check_compile.py` checked 130 files with 0 failures using MSYS2 UCRT64 Clang; `python tools/check_content.py` passed; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `git diff --check` passed.
- Remaining limitation: this checkout has no built game or local NVIDIA DLSS runtime DLL, so the overlay and extracted file version could not be visually/runtime-verified against the maintainer's setup.
- Next: build and run this revision, confirm the overlay's presentation-scaling and temporal-reconstruction rows, then share the matching `pokinative.log` entries beginning `taa:`, `dlaa:`, `fsr2:`, `fsr3:`, and `vk: present scaler` if the reported algorithm, version, or resolve status disagrees with the selected settings.

## Remove repeated setting and center option rows (2026-12-03)

- Removed the duplicate Performance overlay option from the in-game Graphics tab; it remains available on Controls, including Controls-only mode. Centered single-line option text and the two-line label/value notes vertically within each row.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui/option_rows.cpp](../runtime/ui/option_rows.cpp), and this progress record.
- Verification: `python tools/check_content.py` passed; `python tools/check_compile.py` checked 130 files with 0 failures using the installed MSYS2 UCRT64 Clang; `git diff --check` passed.
- Remaining limitation: this checkout has no `build/game/pokinative.exe`, so the menu cannot be visually verified here.
- Next: verify the Graphics and Controls tabs in a built game, including the last visible rows on a scrolled page.

## Resolve launcher-checker merge conflict (2026-12-03)

- Removed unresolved merge markers from [tools/check_launcher.py](../tools/check_launcher.py) and retained both checks: game launch paths continue to be validated, and runtime/launcher defaults are checked for Aggressive Stutter reduction with Run-ahead Off.
- Changed files: [tools/check_launcher.py](../tools/check_launcher.py) and this progress record.
- Verification: `python tools/check_launcher.py` passed every check; `git diff --check` passed. The Linux self-contained publish also succeeded after the related `SelfCheck.cs` conflict was resolved.
- Remaining limitation: GitHub Actions has not yet been rerun with the conflict-free commit.
- Next: commit and push this resolution, then rerun the test-build workflow.

## Default stutter reduction to Aggressive (2026-12-03)

- Runtime defaults `ACQUIRE_AHEAD=1` and `CORE_LAZY=1`, matching Aggressive stutter reduction; Run-ahead remains `0` (Off). Both launchers select Aggressive when these settings are absent and keep that default out of a fresh `pokinative.ini`, while saving explicit Off or Standard choices. The Windows settings labels now identify Aggressive and Run-ahead Off as the defaults.
- Changed files: [runtime/cfg.c](../runtime/cfg.c), [runtime/cfg_probe.c](../runtime/cfg_probe.c), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs), [tools/check_launcher.py](../tools/check_launcher.py), and this progress record.
- Verification: `python tools/check_launcher.py` passed; `python tools/check_compile.py` checked 130 files with 0 failures; Windows and Linux launcher builds completed with 0 warnings and 0 errors; `git diff --check` passed. The Linux launcher's `--self-check` stopped at its existing cleanup test's game-running guard before reaching the new settings-persistence assertions.
- Remaining limitation: the settings persistence self-check has not yet executed in this environment because of that guard.
- Next: rerun the Linux launcher `--self-check` when no game process blocks its cleanup test, then validate the fresh-install defaults on Windows and Steam Deck.

## Install and verify the Windows development tools (2026-12-02)

- MSYS2 was registered in Winget but its installation folder was missing. Reinstalled it, updated the package base, and installed the documented UCRT64 Clang, LLD, Ninja, SDL3, Opus, libvpx, zstd, Vulkan and memory-allocator packages. Created `.venv` and installed `tools/requirements.txt`.
- Python 3.15.2, Git 2.56.0, .NET SDK 10.0.404 and Visual Studio Build Tools were already installed; verified the MSVC C++ compiler and linker components. Clang 23.1.6 targets `x86_64-w64-windows-gnu`; Ninja is 1.13.2.
- Changed files: [runtime/ui/option_rows.cpp](../runtime/ui/option_rows.cpp) and this progress record. The compiler check caught a stale call signature in the new key-binding description pane; the helper now accepts the translated row label as text. Tool installs and Python packages are local machine/ignored environment state, not source changes.
- Verification: `python tools/check_compile.py` checked 130 runtime and vendored files with 0 failures; `git diff --check` passed. The Python environment successfully imports `cryptography`, `lz4` and `numpy`.
- Remaining limitation: no game inputs were accessed. `config.local.toml` and `build/game/pokinative.exe` are absent, so this confirms the development tools, not a complete game build. C: has about 35.6 GB free; the Windows guide recommends about 30 GB free during game setup.
- Next: when ready to build the game, provide the paths to the maintainer's own game inputs in the ignored local config and use the launcher or documented setup flow. The build flow fetches its pinned repository-local compiler tree as needed.

## Build and remove the Windows launcher preview (2026-12-02)

- Built the local test launcher with `python tools/make_launcher.py --test`; .NET publish succeeded and the Windows copy's SHA-256 matched its checksum. At the maintainer's request, removed the generated launcher files and publish intermediates. No launcher binaries or payload remain in the checkout.
- Changed files: this progress record only for this build/cleanup. No launcher source was changed; the F1 graphics source changes remain.
- Verification: confirmed the preview executables, manifest, checksum, payload, and publish-intermediate directory are absent after cleanup.
- Remaining limitation: `build/game/pokinative.exe` is not present, so the updated F1 graphics menu is not yet runnable or visually verified.
- Next: if another launcher build is needed, use `python tools/make_launcher.py --out "C:\\PokiNative\\preview"` to keep its outputs outside the checkout.

## Organize and clarify the F1 Graphics page (2026-12-02)

- Reorganized the existing Graphics tab into Display and output, Resolution and picture shape, Image scaling, Temporal upscaling, Frame generation, and Detail and lighting groups. Existing settings, values, persistence, and runtime behavior are unchanged.
- The settings description pane now has a bordered card and highlights the selected setting's label above its explanation. No external code was copied, and PokiNative's existing permissive-code policy remains intact.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui/option_rows.cpp](../runtime/ui/option_rows.cpp), [runtime/ui/option_rows.h](../runtime/ui/option_rows.h), [runtime/ui_text.c](../runtime/ui_text.c), [runtime/ui_text.h](../runtime/ui_text.h), and [docs/progress.md](progress.md).
- Verification: `python tools/check_content.py` and `git diff --check` passed. After installing Clang, `python tools/check_compile.py` checked 130 files with 0 failures; that check caught and prompted correction of the key-binding description row helper call.
- Remaining limitation: no runtime build or in-game screenshot was available, so the new grouping and description card still need visual confirmation. This change reorganizes supported settings; it does not add renderer features such as HDR or a global quality preset.
- Next: after the documented Windows toolchain is installed, run:

  ```
  python tools/build_game.py
  ```

  Expected final output includes `build\game\pokinative.exe: file ... MiB`. Then open F1 > Graphics with keyboard/controller and mouse navigation and confirm the groups, focus, scroll behavior, and setting descriptions.

## Investigate missing 0.4.6.10 draft release (2026-12-02)

- The maintainer's release sequence (run Prepare release on a branch, sync its commit, create an annotated numeric tag, then push the tag) matches the workflow. Remote tag `0.4.6.10` points to `208df0fbfdcddf31b3654a841a36007b3c3d8ae9`; its parent is the `Prepare release 0.4.6.10` commit. Actions run [#35](https://github.com/privacymatters42069-del/PokiNative/actions/runs/46940726929) confirms the tag push triggered the workflow.
- Validation and both launcher builds passed, and `publish-release` completed successfully. The supplied publish-step output shows the six release files downloaded but does not show whether the step created a draft or uploaded to an existing one, nor a final `isDraft` check. In [build-launchers.yml](../.github/workflows/build-launchers.yml), an existing draft is updated; otherwise the workflow calls `gh release create --draft`. Deleting a Git tag does not delete a GitHub Release, so tag deletion alone does not force the create branch.
- The maintainer reports no draft is visible. The unauthenticated public Releases API omits drafts, and the local `gh` CLI is unauthenticated, so the current release object could not be independently inspected. Do not claim a draft exists based only on the successful job status.
- Changed files: [docs/progress.md](progress.md) only; the release workflow was inspected but not changed.
- Verification: checked the local tag target, remote tag reference, workflow trigger and publish logic, public Actions run/jobs/artifacts, and the maintainer-provided publish-step output. No authenticated release-state check was available.
- Next: make the publish step log whether it creates or updates the release and verify/print the final draft URL; then rerun the tag workflow and confirm the draft in the signed-in repository UI.

## Investigate upscaling reported as bilinear (2026-12-02)

- The supplied overlay shows a 1904x1041 window and a 1920x1080 game image. The overlay's Scaling row describes the final window blit: [runtime/gfx_present.c](../runtime/gfx_present.c) uses FSR 1 only when the destination rectangle is larger than the source; otherwise it uses a bilinear blit. Since this window is smaller than the game image, bilinear downscaling is expected and does not by itself show whether DLSS or FSR 2 ran.
- The logs are from different settings/runs. `pokinative.log` and `.1.log` report `DLAA=0`, `FSR2=1`, `UPSCALER=fsr`, and `DLSS_OUT=game`; the missing `FSR2_OUT` uses its default `game`. `.2.log` reports `DLAA=1`, `DLSS_OUT=window`, and that DLSS is available. None of the five logs records a successful temporal resolve, and the screenshot's overlay has no DLAA/DLSS/FSR 2 label. In [runtime/vk_taa.c](../runtime/vk_taa.c), the overlay label is cleared on a frame without a temporal resolve, so a missing label means the overlay did not confirm that frame; it may be a missed resolve or status-reporting issue. The evidence does not establish which.
- Changed files: [docs/progress.md](progress.md) only; no runtime behavior was changed.
- Verification: compared the screenshot dimensions and overlay text with the supplied logs and the runtime present/overlay paths. No game files were accessed.
- Remaining limitation: the separate logs cannot establish the exact settings or resolve result for the screenshot.
- Next: investigate why the temporal resolve/overlay label that was previously visible is now absent, using one run with a single selected mode and the matching `pokinative.log` and `pokinative.ini`. For visible upscaling, ensure the output target is larger than the game image; the launcher also advises lowering render scale for temporal upscaling.
# Progress

## logs98: the watch read the race; the guard now covers the memcpy class too (2026-12-05)

- First watch run on the Deck (pokinative.log, RA2 + `TOTK_READBACK_WATCH=1`, fix 6cdc358): the watch armed in shadow mode (155 `readback:` lines, init line present) and measured the race the run-ahead artifacts come from. Four report windows: first CPU touches 3,740 / 91,334 / 125,912 / 111,102 per 600-presents window, ~100% of them before the GPU had finished their submission and without a sync wait covering them, 0.4-2 ms after the submit on average (max 116 ms). The race is systemic at RA2, not rare - the artifacts the user still sees are expected.
- **The guard fired 0 times** in all five windows - and that is the answer to the logs97 open question: C's cleanliness was incidental (depth 2 kept the race below the artifact threshold that day), not guard-protected.
- The dominant reader is guest code at `main+0xcd1b90` calling the host `memcpy`: 295,318 touches, 293,845 of them in the written bytes, all early, max 14 ms - the host-touch class the guard excludes by design (it waits only for lifted game code, `!host`), which is why 0 waits is by construction, not a benign outcome. A `main+0x...` with a host offset names the guest caller (x30) of the touching host call. A second mechanism is a lifted reader/writer at `main+0xb88fc0` (6,678 touches, all early; the old Windows-era reader, back) - in shadow mode those touches include writes, which the shadow-mode guard never waits and which the GPU-wins merge can overwrite with stale shadow bytes. Smaller readers: `main+0x7d0980` (1,288/486 inside), `main+0x7d052c` (558/158), `main+0xcd27c4` memcpy callers (392/93/54).
- Watch overhead is visible and acceptable for a diagnostic: the watch run's battle windows average 33-42 ms against pokinative.1's 32.6-33.6 (arming ~0.5M pages per window costs a few ms); the watch stays out of perf arms by default.
- The other runs (all RA2, all clean exits): pokinative.1 battle distribution p50 32.5-33.7, p95 34.9-40.9; pokinative.3 town pinned 25.0, battle 30.3 avg p95 43.2 max 215; pokinative.4 battle 34.8-36.6; pokinative.2 (18 MB, hours) census 1.57B host calls, battle windows avg 29-33 ms with submit backend 24-27 ms and replay 23-26 ms - walk-bound under RA2 as the frame model predicts.
- Follow-up in the same commit: with the watch explicitly asked (`TOTK_READBACK_WATCH` or `TOTK_READBACK_GUARD` set, cached at init), the guard now also waits for **host-called copies from guest context** - the `!host` exclusion stays only for the classification tables. Normal play never sets the knobs, so this cannot touch stock behavior; without the ask the guard behaves exactly as before. In shadow mode it still waits for reads only.
- Changed files: [runtime/readback_watch.c](../runtime/readback_watch.c), [docs/progress.md](progress.md).
- Verification: the game target builds and links (incremental ninja: 40 steps); `--selftest` passes (0 failures); `--probe-settings` passes; `--probe-cfg` shows only its documented root-container FAIL; `--probe-vkmem` with `TOTK_SHADOW=1 TOTK_READBACK_WATCH=1` still prints the watch's init line (the gate sits at the arm, not the wait). Not exercised locally: a guarded host copy (needs real gameplay); the next Deck run decides.
- Next: the Deck A/B the extension exists for - one run `TOTK_READBACK_WATCH=1 TOTK_RUN_AHEAD=2` vs one run plain RA2, same scenario with the catch that triggers the artifacts; the guard line then shows waits with real counts, and the artifact rate between the arms decides whether holding the game at its reads removes them (fix 2's acceptance) or whether the write class needs the bind-time snapshot too.

## The readback watch arms in shadow mode (2026-12-05)

- The logs97 instrument gap closed: with shadow storage (the Deck's mode) `rbw_arm_range` was called only from the mirror's write-back (vk_mem_mirror_end), so `TOTK_READBACK_WATCH=1` armed nothing and every logs97 capture's silence was the arm site, not the answer. The GPU-written ranges are already known at record time - `vk_mem_gpu_pending` receives them (vk_exec_draw.c vk_exec_note_written, vk_exec_xfer.c note_gpu_write) - so the watch now arms them there, exactly as the mirror does in `vk_mem_mirror_end`, with the submission's fence.
- `vk_mem_gpu_pending` gains a fence parameter (all callers pass the submission's fence; the probe passes 0, an unknown record). Arming is record-time like the mirror's: the report's timestamps and early/unsynced classes measure from the record, so a late CPU read of GPU results is counted as early - that classification is what decides whether logs97's clean C arm was guard-protected or incidentally rare.
- Shadow-mode arming requires an explicit ask (`cfg_is_set` on TOTK_READBACK_WATCH or TOTK_READBACK_GUARD, cached): READBACK_GUARD's default-on guard would otherwise silently change game-visible behavior on every Deck capture (the guard waits for fences inside guest reads - in shadow mode that is the read class of the run-ahead race), and the C-attribution A/B needs stock shadow mode as its base arm.
- The guard's shadow semantics: it waits only for reads there. The mirror writes guest memory inside the fence, so a guarded write waits correctly there; shadow mode copies GPU output to guest memory on the CPU after the fence (vk_gpu_written -> shadow_merge) and takes the GPU's word over one the game wrote meanwhile - a guarded write would first delay the game and then be overwritten, so in shadow mode writes pass (and the pre-existing staleness warning at vk_memory.c covers them). The completion thread runs the write-back callbacks before it publishes the fence as done, so a guarded read wakes with the merge already applied.
- Changed files: [runtime/vk_memory.c](../runtime/vk_memory.c), [runtime/vk_exec_draw.c](../runtime/vk_exec_draw.c), [runtime/vk_exec_xfer.c](../runtime/vk_exec_xfer.c), [runtime/vk.h](../runtime/vk.h), [runtime/readback_watch.c](../runtime/readback_watch.c), [runtime/tex_probe.c](../runtime/tex_probe.c), and [docs/progress.md](progress.md).
- Verification: the game target builds and links (incremental ninja: 40 steps, the two pre-existing simd_fp.h warnings only); `--selftest` passes (0 failures); `--probe-cfg` shows only its documented root-container FAIL; `--probe-settings` passes; `--probe-vkmem` shows the pre-existing llvmpipe failures (write-watch returns -1, the VMA assert at exit) identically on the tree before and after this change (the A/B with `SDL_VIDEODRIVER=offscreen` set on both sides; the first stash comparison without the video driver died at vk_init and proved nothing). With `TOTK_SHADOW=1 TOTK_READBACK_WATCH=1` the probe now prints the watch's init line - unreachable before this change, since baseline's only arm call site early-returns when `vk_mirror_on` is 0. Not exercised locally: the touch/fault/report cycle (the probe aborts at its pre-existing FAIL before the exit report; it needs real gameplay), the first C-shape Deck rerun decides C-clean = guard-protected vs incidental.
- Next: the Deck C-shape rerun (`TOTK_TRACE=host,perf,sched TOTK_PERF_SLOW_MS=50 TOTK_READBACK_WATCH=1`, run-ahead 2) - the `readback:` lines now appear, and their early/unsynced splits say whether the guard carries C's cleanliness.

## logs96: the ring-off default ships its battle gain; COMPUTE_VRAM keeps its default (2026-12-04)

- Four fresh runs: pokinative.2 = the new binary (eac1d2b) at defaults (its start-up log says "no VRAM ring for vertex streams: the GPU has no private memory (unified memory)"), pokinative.1 = the same binary with `TOTK_VB_VRAM=4096` (ring forced on), pokinative.log = the new binary with `TOTK_COMPUTE_VRAM=0` added, pokinative.3 = a long session (1.7 MB, 52 distribution lines) on the previous binary (4a1f721: ring-on start-up line with no env override) with `TOTK_ACQUIRE_AHEAD=1`; pokinative.4 (19:56) is logs95's ahead run carried over in the rolling window.
- **The default flip is confirmed and pays**: battle windows (30-60 ms) A (ring off) 37.76 ms / 26.5 fps (n=31) vs B (ring on) 39.72 / 25.4 (n=31) - about 2 ms and 1 fps back, against logs91's ~9%-of-frame prediction; the old binary's long ring-on session sits at 41.57 / 24.2 (n=313), bracketing the forced-on arm from above. The mechanism shows in both cost centers: battle GPU busy falls 19.86 → 17.35 ms, and the ring's copies leave the op stream - the barrier tracker's untracked-op writes per battle window drop from ~200-290 to ~105-195 while the game's own barriers stay flat (~87-89 in both arms), and the streams counter prints no line at all in the ring-off arms (2 counter lines in B, 33 in the long ring-on run).
- Town stays pinned at the 40 cap (25.0 ms) in every run, the world-load stall is unchanged, all runs end clean (the same three boilerplate lines each), no glitch. Run-wide submit totals track proportionally (prepare ~0.6 s, backend ~38-39 s for the three short runs).
- **`TOTK_COMPUTE_VRAM=0`: no second gain, the knob keeps its default.** Arm C (ring off + compute off) battle 37.45 / 26.8 (n=30) vs A 37.76 / 26.5 - within noise; battle GPU busy unchanged (17.51 vs 17.35 ms, parts 459 vs 460). Unlike the vertex ring, the compute copies are not a measurable cost on the Deck's scenes, so the blind-spot argument does not extend to it.
- Changed files: [docs/progress.md](progress.md) only.
- Verification: `tools/ab_compare.py` over both pairs (the cfg-difference lines list exactly the intended knob and nothing else); the per-scenario means above from `capture_budget.py` windows; no game files used.
- Next: `getter-cost` now sits 18 commits ahead of and 22 behind upstream/testing - pull/rebase, then the PR text (it must also correct the tex-unpack MR's "mid-function regions" wording: the getters are standalone lifted functions). The next perf lever per the frame model is the recording walk (~19 ms of a ~38 ms battle frame, the replay thread's EndRecording walk over the inlined recording bytes).

## logs95: acquire-ahead is a wash, and the vertex-stream ring's unified-memory default never fired on the Deck (2026-12-04)

- Five Deck runs in logs95: pokinative.4 (spin knobs forced off, `KWAIT_SPIN_US=0 KLOCK_SPIN=0`), pokinative.3 (spin defaults), pokinative.2 and pokinative.1 (base), pokinative.log (`TOTK_ACQUIRE_AHEAD=1`, its confirmation line present). All docked, 40 fps cap, same scenario shape (town walk-in, one world-load stall, battle, ball throw); pokinative.2 is a shorter run without 15-second distribution lines, used only as a variance reference.
- The repeat spin A/B (pokinative.3 vs pokinative.4) agrees with logs93: battle-window avg 40.40 vs 40.56 ms, p95 28.0 vs 29.7 - a wash. The spins stay default-on.
- **ACQUIRE_AHEAD=1: a wash on the Deck, the default stays 0.** pokinative.1 (base) vs pokinative.log: battle windows avg 41.20 ms / 27.1 fps / p50 25.0 / p95 34.4 → 39.99 ms / 27.6 fps / p50 25.0 / p95 28.9 - within run-to-run variance (pokinative.2's base windows land in the same band). Town is pinned at the 40 cap in both arms (25.0 ms, pacing 85-86%), the world-load stall is unchanged, the run ends clean (the same five boilerplate lines in both logs), no artifacts, and the vertical-line glitch did not appear. The sched split explains the wash: the render thread's pacing wait shrank (cv-wait 42→51% of its blocked time, host-side waits 50→41%) but the freed time went into waiting behind the submit backpressure - the battle window is walk+submit-bound, so pacing policy is not its binding wait. No upstream default-flip proposal; the knob remains for machines where pacing is the binding wait.
- **The find: the vertex-stream VRAM ring ran in every logs95 window.** All five logs start with "small vertex streams in guest memory are copied to VRAM (TOTK_VB_VRAM=4096)" (the ahead run reports 639,945 streams copied). The 04494e8 default-off never fired on the Deck: its predicate asked a device-local heap to be host-visible *and cached*, and the Deck's 6144 MiB BAR heap is device-local + host-visible + coherent, not cached - so the Deck classified as "discrete with BAR" and kept the ring, i.e. the logs91 barrier bomb (~150 full barriers + pass breaks per battle frame, about 9% of the battle frame) through every logs95 battle window.
- Fix: the unified-memory signature is the absence of private VRAM, not the cached bit. `vk_rebar_host_visible()` is now `vk_memory_unified()` ([runtime/vk_device.c](../runtime/vk_device.c)): 1 when no device-local memory type sits on a heap that no host-visible type shares, and also when a device reports no device-local type at all (nothing for a copy to reach faster). The Deck goes ring-off (logs91's evidence), the maintainer's discrete GPUs stay ring-on (test BT's PCIe premise), BAR or not; the off-arm log line now says "the GPU has no private memory (unified memory)".
- Changed files: [runtime/vk_device.c](../runtime/vk_device.c), [runtime/vk_exec_draw.c](../runtime/vk_exec_draw.c), [runtime/host.h](../runtime/host.h), [docs/progress.md](progress.md).
- Verification: full build and link (106 TUs, clang), `--selftest` passed (0 failures), `python tools/check_content.py` OK, `git diff --check` clean, no remaining `vk_rebar_host_visible` references. Not locally provable: llvmpipe's single heap is device-local + host-visible + cached, so it counts as unified under the old and the new predicate alike, and `--probe-vkexec` runs no qualifying draw, so the ring decision line does not fire in a probe - the proof is the next Deck capture, which should log "no VRAM ring for vertex streams: the GPU has no private memory (unified memory)" and battle windows near the logs91 ring-off arm (~37-38 ms).
- Next: stage the new binary and A/B on the Deck (new binary base vs `TOTK_VB_VRAM=4096`); the same session can carry the `TOTK_COMPUTE_VRAM=0` arm, whose default is unconditional since test BT and rests on the same discrete premise (vk_exec_draw.c:1282, `rt_knob("COMPUTE_VRAM", "1")`).

## logs94: the loading stalls are unchanged across our binaries; the inline-copy question is measured (2026-12-04)

- Five Deck sessions in one day formed an accidental binary ladder: pokinative.4 (105,601 frames, pre-6d4999a), pokinative.3/pokinative.2 (6d4999a-era: stale line, no spin), pokinative.1 (spin build 082cae1/2728312), pokinative.log (d2bed96: the inline counters). Same ini throughout (SVHOST_TEST=1, as in logs93; only FULLSCREEN moved into the ini).
- **The first big scene-change stall per session is unchanged**: 3287 (6d4999a) / 2858 (6d4999a) / 2982 (spin) / 3785 ms (d2bed96), always at frame ~400, always with pacing 0 and the presenting thread inside a tight cluster of game addresses (main+0x4487c, 0x42088, 0x44b68, 0x41754) - the game's own loading. The spin does not move it (spin session = 2982 ms, within noise of the no-spin ones); the diagnostic-only diffs cannot. **"Loading feels faster" is therefore not a binary effect** - the likelier source is repetition: within every session the first enter stalls ~3 s and later ones 350-720 ms (the game warms its own streams), and today's repeated travel hit warm caches. A cold-vs-warm experiment (fresh boot between enters vs enters in one session) would quantify the warm-up factor; not yet run.
- **Roadmap item 4 (list-call table) measured, verdict: marginal - parked.** In the battle windows of the d2bed96 run: calls inlined ~2400/frame, inline copies ~1.0 ms and 1.89 MiB of 2.11 MiB recorded bytes (the inlined share is ~90% of the recording), recording walk 18.7 ms over those bytes. A list-call table would address at most the ~1.0 ms copy plus a proportional walk share (~0.9 ms) = a ~1.9 ms/frame ceiling (~5% of a 38 ms battle frame), and only the repeated-call share of that is actually removable; it costs handle-identity tracking plus invalidation on control-memory reuse. Parked behind the levers that target the whole 18.7 ms walk (shadow workers).
- Battle shape on the Deck with d2bed96: 2104-2166 draws, 256-259 passes, 367-381 full barriers, submits 2.0/frame - consistent with the cost model. The new 600-frame line worked as designed in real play.
- Changed files: [docs/progress.md](progress.md) only.

## The 600-frame line reports the recording's inline copies and recorded bytes (2026-12-04)

- Roadmap item 4 (PokeV #25's list-call table) starts with the measurement. Our architecture differs from PokeV's: `nvnCommandBufferCallCommands`/`CopyCommands` **inline the called recording at record time** (nvn_api_cmd.c inline_recording: lookup + memcpy of the body into the caller's recording; "copies hold no OP_CALL or OP_JUMP" - nothing writes OP_CALL, the walker's branch is defensive), so the per-call lookup cost their table removes does not exist at replay here. Our costs are instead: the copy per call (guest side), the EndRecording copy of the whole (inlined) recording, and a longer walk over the inlined bytes.
- The counters for all of that existed in part (inline_ns/inline_bytes, cumulative, only visible under TOTK_COVERAGE); they now surface in every capture: **the 600-frame vk_exec line gains `calls inlined N (inline copies X ms, Y MiB, recorded Z MiB)`** - per-frame CallCommands/CopyCommands calls, their copy time and bytes, and the bytes EndRecording copies per frame (the walk's input size). The coverage counters gain `calls:inline`. nvn_inline_stats gained the calls out-parameter; new nvn_endrec_stats.
- Reading it (next Deck capture): a large inline-bytes share of the recorded bytes says a list-call table would shrink both the record-time copies and the walk; small shares close item 4 as measured-and-not-justified. The pc reports already hint the direction: nvnCommandBufferCallCommands held 0.8-1.8% of host samples in logs93.
- Changed files: runtime/nvn_api_cmd.c, nvn_api.h, vk_exec.c, [docs/progress.md](progress.md).

## SavageWind #1285's micro-opt bundle is already present here, stronger (2026-12-04)

- The roadmap's item 3 asked which of SavageWind's micro-opts (readback_keep, set_reuse, tex_track, each +1.7-3% there) would apply to our tree. Audited all three against our code and the logs93 counters; the result: **nothing to port - all three exist here in a stronger form or are already designed away.** Their wins came from a codebase missing these layers.
- **set_reuse -> already implemented, with more.** runtime/vk_exec_draw.c bind_resources: a graphics draw whose descriptor inputs equal the previous draw's skips the whole descriptor build (bind_sig, TOTK_BIND_SKIP, **default on**; =check builds anyway and stops on a divergence), a set whose contents equal the last one allocated for that set number is reused, a push equal to the last one is not recorded (TOTK_PUSH_SKIP), and update templates bypass VkWriteDescriptorSet where the layout has one. The census (BS.set_reuse, BS.bind_skip, "descriptor builds skipped") prints every 20000 draws under TOTK_BIND_STATS=1.
- **tex_track -> already the design here, and the residue is measured tiny.** Draw bindings answer the dirty question from the submission's write-watch snapshot (vk_texture.c make_fresh_snap via vk_mem_changed_snap), not per-texture system calls. logs93: 450-720 binding storage checks per 60-frame window = 7-12 per frame, 0 untracked - microseconds per frame, nothing worth caching away.
- **readback_keep -> not applicable.** Our readback staging comes from a dedicated VMA pool (runtime/vk_memory.c vk_staging: 64 MiB blocks, 2 kept; built to kill the 47-50 ms staging contention seen in the first frame after a save load), so a readback's buffer is a pooled suballocation, not a fresh driver allocation like theirs. The per-read residue is a pooled vmaCreateBuffer/vmaDestroyBuffer plus the submit+wait that NVN_BLOCKING imposes on every ReadTexels anyway - the wait dominates by orders of magnitude. No counter counts ReadTexels today; if one ever shows a hot read path, the right lever here is read batching, not buffer reuse.
- Changed files: [docs/progress.md](progress.md) only.

## logs93: the kernel spin works and catches 2/3 of hand-offs; fps unchanged (2026-12-04)

- The A/B ran as planned (spin on: pokinative.log, 95 s presenting; spin off: pokinative.1/.2/.3, up to 381 s). **The spin does its job**: 367,376 of 551,505 hand-offs were caught in the 30 us spin (66.6%), i.e. ~367k sleep+wake roundtrips avoided in one session; the ratio is stable across town (~60%) and battle (~64%). **But battle fps and p95 are indistinguishable between the arms** (spin-on battle windows avg 34-41 ms / p95 42-50; spin-off 33-45 ms / p95 35-53 across three runs - all within run-to-run variance). Reading against PokeV #58's own numbers explains it: their storm was ~22,000 hand-offs/s per loader thread on Windows (tens-of-us sleeps); ours is ~5,800/s total on Linux, because our spin-before-interrupt (250 us, the interrupt side) already removed most of the wake cost - the new spin covers the wait-list side, which is the smaller residual here. No regression, real mechanism, cheap: **the spins stay default-on** (30 us / 200 try-locks), the knobs remain for future A/B.
- The spin-off runs also gave the **new-default battle profile its longest sample yet** (pokinative.2, 381 s presenting, VB_VRAM off): battle windows avg 32-45 ms, p50 27-44, p95 28-49 - consistent with logs91's arm-A result (~9% over the old default), no decay over the long run.

## The A/B harness and the kernel wait/lock spins (2026-12-03)

- **tools/ab_compare.py** (new): two capture logs side by side - names the cfg differences between the arms from their logs (so a run that differs in more than the knob under test says so), compares the >=120 windows' avg/fps and the distribution lines' p50/p95/p99, then lists each side's windows and the report counts. Built on capture_budget's parser.
- **Fixed a latent capture_budget bug** found by the harness's first run: rows of the slow-frame section were appended to the previous pc table (or crashed when none existed) - they now go to their own section.
- **The kernel wait/lock spins** (runtime/kernel.c, PokeV-Recomp #58's block_current/klock, adapted to our wait list): after a waiter joins the wait list the global lock is released and the thread spins up to TOTK_KWAIT_SPIN_US (default 30, 0 off) on its own woke flag before the condition-variable wait - a hand-off inside the spin skips the sleep and the wake that would pay tens of microseconds. The wake path stores woke with a release store so the lock-free read is clean. The global kernel lock takes up to TOTK_KLOCK_SPIN try-locks (default 200, 0 off) before its blocking lock. The 60-s sched report gained `wait spin: N hand-offs caught in the spin, M fell through to the sleep`, and the spin lengths print once at the first wait.
- Verification: builds in the worktree (tools/build_game.py regenerated build.ninja there: POKINATIVE_MARCH=x86-64-v3 POKINATIVE_PORTABLE_ZIG=1, --deps deps-linux, --toolchain portable, --ninja portable/bin/ninja); selftest 0 failures; `--boot` passes with the spins on (933 SVCs) and with both knobs at 0 (no spin lines). The Deck decides what the spin catches (the sched line's caught/fell-through ratio).
- Changed files: [tools/ab_compare.py](../tools/ab_compare.py), [tools/capture_budget.py](../tools/capture_budget.py), [runtime/kernel.c](../runtime/kernel.c), [runtime/cfg.c](../runtime/cfg.c), and [docs/progress.md](progress.md).

## VB_VRAM default follows the memory model; the mutex walk in the stall (2026-12-02)

- **logs92 (base run, ring on, long town + battle start + clean quit)**: town holds the 40 cap rock-solid (p50 25.0, p95 25.8), the 2.8 s battle-entry stall fired its windows again, battle starts at 24-32 fps. The battle arena walk reached the same frontier as logs91 (`0x34ffc0000`), and the recording split's first two windows read walk 1.35 ms / around 0.09 and 3.63 / 0.22 - the walk dominates as expected. **No glitch this run with the ring on**, so the vertical-line artifact stays unattributed: today's binary has no rendering change, and two clean sessions on one binary say "timing-dependent noise" more than anything; watch and report if it returns.
- The stall gained a second face in tonight's chains: one stall-phase window is 34% `main+0x14d1340` with 14% `nn::os::LockMutex` and another window is 85% LockMutex - **a recursive, self-calling tree walk (538 instructions) running under a mutex** that other threads contend on, alongside the walker jobs (`main+0x27da0` trampoline into the registry walk, confirmed again). Game-internal both; noted for any later load-lightening work.
- **The decision from the logs91 A/B is implemented**: TOTK_VB_VRAM now defaults **off** when the GPU's device-local heap is host-visible and cached (unified memory - Deck: the streams never cross a bus, and every copy costs a full barrier + pass break + re-begin; about 9% faster in battle without it), and stays default **on** for discrete GPUs where test BT's premise holds. Explicit config overrides both ways. New helpers: `vk_rebar_host_visible()` (vk_device.c, memory-type scan) and the new default's own confirmation log line.
- Changed files: [runtime/vk_exec_draw.c](../runtime/vk_exec_draw.c), [runtime/vk_device.c](../runtime/vk_device.c), [runtime/host.h](../runtime/host.h), and [docs/progress.md](progress.md).
- Verification: build, selftest 0 failures; the default's behavior is exercised on the next Deck run (its log line), the memory-type scan is straight from rebar_report's proven logic.

## logs92's stall windows and the pending decision (2026-12-02)

- logs91's findings folded in: the ~9% arm-A battle win, p95 60.7 -> 47.5, the tracker's 4x barrier drop in menus, the corrected Deck arena picture (~2700 map calls, frontier 0x34ffc0000), the glitch lead with its ring-audit-clear result. Decision: make the unified-memory default off (done above).

## logs91: VB_VRAM=0 wins ~9% in battle; the tracker works; the Deck walks the arenas (2026-12-02)

- The three runs landed in one folder, Steam-rotated names, all on pokinative-test-2d64e44: pokinative.2 = base, pokinative.1 = arm A (TOTK_VB_VRAM=0), pokinative.log = arm B (+TOTK_GAME_BARRIER=track). **Battle steady-state** (windows 780-960): base ≈41.6 ms (24.2 fps) -> arm A ≈38.0 ms (26.4) -> arm B ≈37.7 ms (26.6). The battle distribution line: p95 60.7 -> 47.5 ms; the worst frames improve most. **TOTK_VB_VRAM=0 is a real ~9% battle win** - smaller than estimated, so the remaining battle cost sits in the 1886 draws and the ~90 game barriers themselves. The tracker works (arm B menu window: 18.1 full barriers vs 79.5 base, 86% of passes barrier-free) and its battle delta needs the long run (each run only reached the frames 1-601 window).
- **The Deck walks the arenas** - my logs90-based claim that it does not was wrong (logs90 had no svc trace; the one 0x2c line there was the deduplicated failure notice): ~2700 MapPhysicalMemory calls per run here, frontier 0x34ffc0000 (essentially the whole 256 MiB battle arena), and the same boot-time 0x10801 dance. The local anomaly is now precise: locally the walk stops 203 MiB early and the allocator then hands out an address past its own frontier; on the Deck the walk completes.
- A user-reported **preexisting visual glitch** (a short vertical line in the screen center, intermittent) disappeared during the arm runs; prime suspect is the VB_VRAM ring path (default on since test BT 2026-11-08), whose removal is the only rendering-relevant change. The static audit found no fault: the pass break preserves command-buffer state (pipeline, bindings, dynamic state survive EndRendering/BeginRendering), the re-bound vertex streams carry their exact sizes via vkCmdBindVertexBuffers2 (out-of-range fetches return zero, not garbage), the copy->draw ordering is recorded (COPY -> ALL_COMMANDS/MEMORY_READ barrier), and ring reuse wraps 16 MiB (~frames apart, behind the per-frame submit wait). Discriminators: the base-settings run logs92 watches for the line (ring on); the user's answer to "since when did the glitch exist" separates a pre-BT artifact from a ring one. The layered-draw diagnostics appear identically in all three arms - not arm-specific.
- Changed files: [docs/progress.md](progress.md) only.

## The frame-time distribution line: pacing without a threshold (2026-12-02)

- The user questioned the 50 ms slow-frame bar (a 50 ms frame reads as ~20 fps - too crude to describe a battle that *averages* ~41 ms). The resolution: the 50 ms bar only decides which single frames get their own blocked-breakdown line (its spam knob stays TOTK_PERF_SLOW_MS; raise it to 70+ if battle lines get noisy), while every frame now also feeds a new **distribution line every ~15 s**: `perf: last 15.1 s: N frames, avg X ms, p50/p95/p99/max; over 25/33/50/100 ms: a/b/c/d` (runtime/perf.c, RT_TRACE_PERF as before, qsort of <=2048 us values, 8 KiB static). The over-counts use the frame cap (25 ms), 30 fps (33 ms), the old bar (50 ms) and a hitch bar (100 ms); p95/p99 name the tail without any single frame dictating the picture. tools/capture_budget.py parses and prints it.
- Changed files: [runtime/perf.c](../runtime/perf.c), [tools/capture_budget.py](../tools/capture_budget.py), and [docs/progress.md](progress.md).
- Verification: builds, selftest 0 failures; the tool parses the line (synthetic check; first live appearance is the next Deck capture, which also fills the p95/p99 history for battle).

## The battle barrier bomb: TOTK_VB_VRAM's full barriers are the prime battle-fps suspect (2026-12-02)

- Reading the vk_exec hazard machinery against logs90's counts found the likely battle bottleneck - and it is a PokiNative default, not game code: **TOTK_VB_VRAM=4096** (on by default since test BT, 2026-11-08) copies each qualifying draw's small vertex streams from guest memory into a VRAM ring, and every such copy costs a **full barrier, a pass break and a pass re-begin** (runtime/vk_exec_draw.c vb_move). The battle windows fired it ~150x per frame (the `untracked writes (ops) 167.6` bucket minus 12.6 dispatches and 6.5 copies), alongside ~90 game barriers and 1886 draws - battle's 398 full barriers/frame serialize the GPU (GPU busy 28-29 ms per battle frame vs 6.7 in town; fence wait 18-19 ms of a ~40 ms frame). The premise of the copy - sparing the GPU PCIe reads of small streams - does not hold on the Deck: unified memory, the device-local heap is host-visible and cached (logs90: `rebar: Resizable BAR looks on`), so the streams were never across a bus. A capture arm `TOTK_VB_VRAM=0` needs no rebuild; `TOTK_GAME_BARRIER=track` is the second arm (the ~90 game-barrier fulls); both are config-only.
- The stall cluster resolved statically: the eight hot entries are **small state handlers of a table-driven walker** (28-182 instructions each), all calling one shared 296-instruction per-entry helper (`main+0x262b0`, 6555 static call sites) and tail-dispatching through a register; one handler compares strings (strcoll x3, strlen). The 2.3 s battle-entry stall is this registry walk's per-entry ALU work - the earlier "one merged 18 KiB decoder" read was wrong (the lifter merges the lift; the dump's discovery knows the real boundaries). Port-level levers look small (strcoll is a host call - a C-locale strcmp override is conceivable but its share is ~5%); the frame-chain capture will split the window exactly.
- tools/capture_budget.py now merges the two perf line formats (interval line + the gpu-avg line: GPU ms, parts, fence waits, VRAM) per frame - the GPU-serialization read above came out of that merge.
- Changed files: [tools/capture_budget.py](../tools/capture_budget.py), and [docs/progress.md](progress.md).
- Verification: the tool's output matches the raw log lines (spot-checked against logs90); no runtime change in this entry.
- Next: the Deck capture on `pokinative-test-0657158` (frame chains + svc trace), then the two config arms above as A/Bs in the same session if time allows - town, battle, scene change, quit in-game.

## The battle-fps profile from existing data: recording cost scales with ops; the budget tool (2026-12-02)

- **tools/capture_budget.py** (new): parses a capture log into the CPU-time budget - perf windows (fps, busy, replay, submit split, pacing), the host-call census, the pc tables (presenting/all-threads/frame chains), the slow-frame windows, the run-wide submit totals and the vk_exec per-frame counts - so every future capture reads itself. Tested against logs90 and a local log.
- **The logs90 data, re-read through the tool, corrects my "40 fps holds warm" conclusion**: the 40-fps windows were menu and town idle (pacing 85%, render busy 3.5-12 ms - huge headroom). **The battle runs at 20-31 fps with pacing 0% and the render thread busy the whole frame (38-50 ms), submit backend 10-25 ms of it** (prepare 0.03 - exonerated). The vk_exec counts name what the recording works through: battle frames carry **1886 draws, 257 passes, 398 full barriers** (town: 49/15/81), ~150-170 barriers caused by untracked op writes and ~90 by full game barriers, plus ~60 storage-block VRAM moves per frame. The recording cost (replay 8-24 ms) scales with exactly these ops - this is the CPU-time answer for goal 2, and the levers are ours: the barrier model (TOTK_GAME_BARRIER=track exists as a knob; the untracked-write causes are the same family the earlier barrier arcs worked on) and the per-op recording cost.
- The periodic 600-frame vk_exec line now also splits the recording time: `recording walk X ms, around it Y ms` (runtime/vk_exec.c frame_summary; the walk is the op stream into Vulkan commands, "around it" the mirror and uniform-snapshot work) - the next capture tells whether barriers or draws dominate the walk.
- Local gameplay remains blocked by the parked allocator crash (it dies before the first present, so the 600-frame reports never fire locally); the Deck remains the place for the battle-fps A/Bs. The intro-press input script did not apply locally because input only applies once the game loop reads pads - after the crash point.
- Changed files: [tools/capture_budget.py](../tools/capture_budget.py), [runtime/vk_exec.c](../runtime/vk_exec.c), and [docs/progress.md](progress.md).
- Verification: build and selftest pass; the tool's output matches the raw log lines; the new vk_exec line is exercised only after the next 600-frame window (Deck).

## The alias-page verdict, the ladder stop is game-internal, and the submit "contradiction" dissolved (2026-12-02)

- The local crash investigation reached a firm characterization and is parked as a local-environment artifact: the fault page in the battle-load arena (`0x34ea13f8b`, span `0x340000000` + 256 MiB) was **never mapped** (new `mem_alias_fault_info` history map: `alias: the fault page is unmapped, was never mapped; mapped high-water ..., nearest history below 0x3432c0000 above ...`), and raising the pool changes nothing - the arena's 512 KiB ladder stops at the same rung (`0x343240000`, frontier `0x3432c0000`) with a 3.2 GiB and a 7.2 GiB pool, and the crash address is byte-identical. No LimitReached failures occur during gameplay (the new per-call svc result trace shows exactly one, the boot probe). So the game's allocator hands out an address inside its own arena span without ever asking to map it - deterministic, invariant to save, audio content and pool. The boot sequence also became fully readable: the SDK reserves arenas by mapping up to `0xc5d80000` at once and, on LimitReached, unmaps ~2.48 GiB of another arena and retries - the arena sizes follow the pool we report (7.1 GiB alias at boot with the raised pool). Remaining suspect for the local/Deck divergence: environment-fixed differences (llvmpipe timing, thread/core counts), not the pool. The crash self-profiles, so it costs nothing to leave it in place; the local lab still yields 10-15 s of world-load data per run before it.
- Correction recorded: the logs90 "submit contradiction" was mine, not the data's - 40.6% `nvnQueueSubmitCommands` is a share of the presenting thread's *unblocked* samples (it paces ~85% of the wall), and unblocked-share x unblocked-time reproduces the 1.3-3.3 ms backend wall. The samples and the timed wall agree; the run-wide submit totals (new `nvn_submit_ns_all`, printed in the pc report as `the run's submit path: prepare X ms, backend Y ms`) make the comparison self-evident in the next report. Also corrected earlier: logs90 had no svc trace, so nothing is known about whether the Deck walks the battle arena - the next capture should include `svc` in TOTK_TRACE to settle it (the binary logs every memory-management svc result under it).
- Changed files: [runtime/memory.c](../runtime/memory.c), [runtime/main.c](../runtime/main.c), [runtime/host.h](../runtime/host.h), and [docs/progress.md](progress.md).

## The local crash lab: fault-state, layout, svc results - and the local world-load crash explained one layer deeper (2026-12-02)

- Autonomous work after the frame-chain commit: with the user's save, `TOTK_INPUT_SCRIPT` playback and the self-profiling crash reporter, the local container can now chase its own crash. The **local world-load crash** (game code, f_70011c2fcc, read of a garbage-looking pointer) resolved into a chain of findings:
  1. **The local dump has no audio language directories**: the romfs index lists `audio/wwise/bin/Switch/<bank>.bnk` flat, while the game asks for `audio/wwise/bin/Switch/English(US)/<bank>.bnk` - every bank open returned 0x202 (FileNotFound). New `TOTK_FS_ALIAS` (runtime/fs_host.c): `from=to` pairs (`;`-separated); an OpenFile or GetEntryType that returns not-found is retried on the mapped path, logged once per pair. With `data:/audio/wwise/bin/Switch/English(US)/=data:/audio/wwise/bin/Switch/` every bank opens; real dumps never set it. First version had a load-once guard bug (cfg_version 0 == zero-init) - aliases parsed only after the fix.
  2. **The crash is not the audio**: with all banks opening, the crash persists at the same lifted site (fault address shifts only with the allocation layout). addr2line on the faulting host pc names the real lifted function - the crash reporter's map-based attribution pinned the last dispatched entry instead (the same pin artifact the sampler learned to see around): the real site is `f_700110c3b8`, the SDK allocator's virtual call (`[this+0x10]` -> vtable -> dispatch), i.e. an allocation of 0x1001 bytes.
  3. **The fault address is a reserved-but-uncommitted alias page** (new crash-report line via plat_mem_state): inside the 64 GiB alias region, ~200 MiB past the mapped frontier. The SDK's arena walk (svc 0x2c MapPhysicalMemory) maps 512 KiB chunks upward from 0x340000000 - 143 calls, all successful, frontier 0x3432c0000 - and then the allocator hands out an address ~200 MiB further without mapping it. Raising TOTK_APP_POOL (+512 MiB, +4 GiB) changes nothing: the walk and the crash address are pool-independent. **The Deck never walks this arena** (logs90: exactly one svc 0x2c, the boot probe), so the local environment drives the game into a different allocator path - the seeding query is the next suspect (mem_info/GetSystemInfo feeding the SDK's arena layout).
  4. Instrument additions that made this readable, all kept: the crash report now prints the fault address's memory state, the guest layout (heap/alias/pool via mem_layout) and hexdumps of the two object-candidate registers; svc_result_check logs the memory-management group's returned code under TOTK_TRACE=svc (`svc 0x2c -> 0 at ...`); the alias retry failure logs itself (max 5).
- The one remaining local open failure is `data:/config/trinity_config/data.trowc` (not in the local romfs index at all) - noted, not yet connected to anything.
- Changed files: [runtime/fs_host.c](../runtime/fs_host.c), [runtime/svc.c](../runtime/svc.c), [runtime/main.c](../runtime/main.c), [runtime/nvn_api_core.c](../runtime/nvn_api_core.c), [runtime/nvn_api.h](../runtime/nvn_api.h), [runtime/kernel.c](../runtime/kernel.c), [runtime/host.h](../runtime/host.h), and [docs/progress.md](progress.md).
- Verification: builds and links; `--selftest` passes (0 failures); every new line exercised in real local runs (alias fired, fault-state/layout/hexdump/svc-result lines all appeared). Not run: a Deck capture.
- Next: read `mem_info` (memory.c) against the SDK's arena init to find which query seeds the local-vs-Deck difference; the frame-chain sampler's first Deck capture (staged binary) remains the priority for the user's two goals.

## logs90: the loading stall is named; frame-chain sampling replaces pin guessing (2026-12-02)

- The capture ran on `pokinative-test-d6b9a84` (pokinative.log is the new binary; pokinative.1-4 are earlier arms). **The submit split answers its question**: `submit: prepare 0.03 ms, backend 1.3-3.3 ms` - our op-stream/barrier work is exonerated (0.03 ms of a 25-39 ms frame), the backend call is real but modest, and "make prepare faster" is off the lever list. A new contradiction stays open: presenting samples say 40.6% inside `nvnQueueSubmitCommands` while the timed wall says ~5-14% - the samples pile up when the call runs long (blocking host calls keep the core given up, and long submits dominate a time-weighted histogram); the frame-chain sampler should clarify where the long submits actually sit.
- **The battle-entry stall is named** (goal 1): the 2282 ms frame (surrounded by `btl_app*.arc` fs reads) shows the game main thread in one merged lift region, `main+0x41754 ... main+0x44b68` (19.6%/17.9%/13.4%... - eight dispatch entries that are all "first instructions"). Static reading of the region (`generated/main/main_0002.c`, entry `f_700004487c`, code `main+0x41150-0x4572c`, ~18 KiB, no callers except the dispatch table): big-endian byte extraction (ROR32 24/16), byte-indexed 16-byte-stride tables, MSB-test loops (0x80000000 dominates), no CRC constants - a byte-stream/table-driven decoder, consistent with archive decompression on the game main thread. A widely used helper inside it, `f_70000262b0` (6555 static call sites), manipulates an object's bit fields and a down-counter at +0xb8..0xc0 - per-entry state work. The FP-chain sampler (below) turns the next capture's stall window into an exact per-function split inside this region.
- **The pin classifier taught us what "first instruction" means, and the sampler now sees past it.** A Cpu's pc is the last *dispatched* address: it stays pinned across the whole call *and* after the return, so entry-pins mean "last function dispatched", not necessarily a pin artifact. Instead of interpreting, the sampler now walks the guest frame chain ([runtime/kernel.c](../runtime/kernel.c) `pc_frames_add`): every lifted prologue stores the standard `[fp] = caller fp, [fp+8] = return address` pair, so each sample attributes to every function on the stack (depth-capped 8, validated against the thread's stack range, alignment and `plat_mem_readable` before any load). New reports: `pc-samples: frame chains, N samples over stack depth; the hottest stack frames:` in the exit report (run-wide) and `the same window, frame chains:` in the long-frame report. Local validation: 26 all-thread samples produced 145 chain samples at avg depth 5.6, naming callers (`main+0x11bcc84`, `main+0x11acb4c`) right in the crash's own call neighborhood - consistent with the crash reporter's frame dump.
- **The crash reporter now carries the pc report too** (`kern_pc_report_crash`, called after the guest frame dump in [runtime/main.c](../runtime/main.c)): every crash prints what every sampled thread was running, lock-free (the crashing thread may hold the kernel mutex; a torn read only skews a report that names orders of magnitude). The presenting section no longer hides the other tables when the presenting histogram is empty (the local runs crash before the first present).
- Local environment notes: the user's save arrived (`/home/repos/compilling/profile`, used only through a copy at /tmp/opencode/profile-local) and `TOTK_INPUT_SCRIPT` playback already existed in [runtime/input.c](../runtime/input.c) (lines `<frame> <button> [hold]`, `<frame> LSTICK|RSTICK <x> <y> [hold]`), so intro-screen presses can be scripted for local runs. Local world-load attempt crashes in game code (f_70011c2fcc, garbage x1 = 0x34ea13f8b) right after the Wwise bank opens fail with 0x202 - every bank open fails, so this looks like a dump without audio content, not our bug; the crash now self-profiles for a closer look.
- Changed files: [runtime/kernel.c](../runtime/kernel.c), [runtime/main.c](../runtime/main.c), [runtime/host.h](../runtime/host.h), and [docs/progress.md](progress.md).
- Verification: builds and links; `--selftest` passes (0 failures); the sampler and the crash-report hook ran for real in the local crash run (lines above). Not run here: a Deck capture with the frame-chain reports.
- Next: stage the binary; capture with `TOTK_TRACE=perf,sched TOTK_PERF_SLOW_MS=50 TOTK_HOTFN=0 %command%` (scene change inside the run, quit from the in-game menu). Read: the stall window's frame chains (which of the eight entries carries the 2.3 s), the presenting threads' chains (the submit contradiction), and the fps windows for the warmup-vs-steady question (logs90 windows 2-4 sat at exactly 40.0 fps, render busy 3.5-3.8 ms - "often below 40" may be warmup- and phase-dominated).


## The submit-path split, lifted-pin classification and the long-frame all-threads report (2026-12-02)

- Three instruments for the next capture, one binary. **The submit-path split** ([runtime/nvn_api_core.c](../runtime/nvn_api_core.c), [runtime/perf.c](../runtime/perf.c)): `nvnQueueSubmitCommands` now times its two halves separately - our `nvn_submit_prepare` (op-stream walk, barrier recording) against the backend's `vkQueueSubmit` - and the 60-s perf line gained `submit: prepare X ms, backend Y ms` next to `replay avg`. Motivation: logs89's presenting thread sat 41.4% inside `nvnQueueSubmitCommands` (~10 ms of a 40 ms frame, replay only 2.2 ms of it), GPU busy 6.05 ms, `bound: pace` - the Deck is CPU-bound in the submit path, and the split decides whether the lever is our barrier/ops work or submission batching. **The lifted-pin classifier** ([runtime/kernel.c](../runtime/kernel.c)): the exit report now separates lifted samples at a function's first instruction (a pin left by the last call - logs89 put SignalLightEvent's whole all-thread share on its entry, the same stale-pc signature the getter pins had) from samples spread through function bodies, with both totals on their own line. **The long-frame report now covers the other threads** (kern_pc_frame_end): a frame of 150 ms or more additionally reports what the *other guest threads* ran during that window - the battle-entry and scene-load stalls are the game's own loading work on its main thread while the presenting thread paces, which the presenting-only report hid (logs88: a 2063 ms frame with a single presenting sample). This is the loading-stall profiler the scene-change goal needs.
- Also recorded: the game boots headless in this container (llvmpipe, dummy audio: `boot: passed (925 SVCs, 11 threads, 98 host calls)`) after installing libvulkan + mesa-vulkan-drivers - local testing works for probes, correctness and boot-path profiling; fps and in-game stall profiling still need the Deck (`--boot` stops at the first NVN call, so no gameplay locally).
- Changed files: [runtime/nvn_api_core.c](../runtime/nvn_api_core.c), [runtime/nvn_api.h](../runtime/nvn_api.h), [runtime/perf.c](../runtime/perf.c), [runtime/kernel.c](../runtime/kernel.c), and [docs/progress.md](progress.md).
- Verification: the game target builds and links; `--selftest` passes (0 failures). The probe's absolute ns this hour are load-inflated (another process shares the container host; even the untracked path tripled) - the structure and cross-checks are intact, the Deck re-measures. Not run here: a capture; the new lines' first real appearance is the next Deck capture.
- Next: stage the binary; the capture is `TOTK_TRACE=perf,sched TOTK_PERF_SLOW_MS=50 TOTK_HOTFN=0 %command%`, town + battle + **a scene change or battle entry inside the run**, ended from the in-game menu. Read: the submit split (prepare vs backend), the pin ratio, the long-frame other-threads section over the stall.

## The sampler's stale-pc check: classify pinned samples instead of trusting them (2026-12-02)

- The logs88 capture answered the first stale-pc fix only partially: run on the fixed binary (`pokinative-test-8ef2031`, confirmed), the all-threads getter share dropped from 16.8%+5.0% to 10.6%+3.5% and total samples fell 14,331 → 8,774 (the excluded coreless threads), but ≈ 14% still pinned on the two getters - against a timed total of ≈ 2% of the run (logs87 census: 3.1 s of 157 s), an ≈ 8x over-attribution that a second staleness path must explain (a Cpu's `cur->pc` stays pinned at the last-dispatched address - a getter slot - across contexts that do not dispatch, e.g. fiber switches or host-side work entered without a dispatch).
- The sampler now classifies instead of guessing: `hostfn_entry`'s tracked path brackets every call with a per-slot in-flight counter (`Slot.inflight`, [runtime/hostfn.c](../runtime/hostfn.c), `hostfn_inflight(addr)`), and the pc sampler ([runtime/kernel.c](../runtime/kernel.c)) drops any sample whose pc sits on a host-function address with no call in flight, counting them separately. The exit report prints the dropped total as its own line ("N more samples sat on host-function addresses with no call in flight (stale pc) and are not counted above"), so the next capture separates "genuinely inside the getter" from "stale pin" with no interpretation. The check covers the presenting-thread histogram, the ≥150 ms slow-frame reports and the all-threads section alike; a frame whose only samples were stale now stays silent instead of naming stale code.
- What did not change: samples inside real host calls keep counting (a slot's in-flight counter is raised for the call's whole duration, so the presenting thread's nvn submit/pacing shares keep their meaning), and the untracked path (probes, `kern_host_track` off) is classified stale by design - the sampler profiles the game's tracked path.
- Also from logs88 (valid regardless of the sampler state, and the run's headline): the audio came back (real sinks listed - the Dummy Output race cleared on relaunch), and the 60-s perf lines say `bound: pace` with GPU 6.42 ms of a 38.8 ms frame - the Deck is **not** GPU-bound. The presenting thread's counted samples sit at 40.5% `nvnQueueSubmitCommands` + 40.3% `nvnSyncWait` (by-design pacing) + 10% acquire: essentially all of its real work is the submit path. The getters were never the bottleneck; the submit path is the next lever, and the sampler fix's next capture will show what the *other* threads really execute (logs88's `pokinative.1`-`pokinative.4` are the logs87 arms renumbered by the Deck's log rotation, not new runs).
- Changed files: [runtime/hostfn.c](../runtime/hostfn.c), [runtime/host.h](../runtime/host.h), [runtime/kernel.c](../runtime/kernel.c), and [docs/progress.md](progress.md).
- Verification: the game target builds and links; `--selftest` passes (0 failures); `--probe-hostfn` keeps its row structure and cross-checks (absolute ns this hour are load-inflated ~2-3x on the container host - another process shares the box - and were not re-measured; the Deck capture decides). Not run here: a game session; the stale line's first real appearance is the next Deck capture.
- Next: stage the new binary, one capture with `TOTK_TRACE=perf,sched TOTK_PERF_SLOW_MS=50 TOTK_HOTFN=0` ended from the in-game menu (logs88's run was killed before the exit reports - the host-call report was lost), then read the stale line and the corrected all-threads section; after that, instrument the submit path (our recording vs `vkQueueSubmit`) if the all-threads data confirms the presenting thread's picture.

## The getter-cost A/B on the Deck: the shares were an instrument artifact (2026-12-02)

- Four arms on the Steam Deck from one binary (`pokinative-test-d621bc1`), test order B-C-D-A (logs87; `pokinative.4.log` there is a byte-identical copy of the logs86 baseline for reference): **B** baseline (`TOTK_HOTFN=0` + the two getters in `TOTK_NO_OVERRIDE`), **C** marking only (`TOTK_NO_OVERRIDE=...`), **D** marking + native getter overrides, **A** census (`TOTK_HOTFN=0`). Arms identified from the logs' own markers: B/C report 355 of 912 slots with the getters sampled as lifted code (`sdk+0x...`), D/A report 357 of 914 with the getters as host slots.
- Frame time: flat in every arm. Steady-state 60-s windows are 24.7-26.8 fps in B, 25.2-26.1 in C, 26.8 in D (D's run is shorter - two windows), 25.5-26.1 in A. Neither the marking nor the overrides moved frame time.
- The census (arm A) finally measured the getters, which logs86 could not see (they were not slots): **GetCurrentThread 106,093,168 calls / 1077.4 ms (10.2 ns/call), GetTlsValue 100,022,297 calls / 2024.7 ms (20.2 ns/call)** - together 206.1 M calls, 75% of the run's 273.8 M host calls, and 3.1 s of host-function time. D's timed rows (uncounted) put the per-call count at ≈ 2.5-3.4 ns on the Deck, matching the container probe's ≈ 3.8 ns.
- The sample shares did **not** collapse with the overrides (B: 14.6% + 3.0% lifted; D: 16.8% + 5.0% as host slots) - and the reconciliation says they never could: the getters' timed total is ≈ 0.2% of the run, while the all-threads sampler had put 15-22% of its samples on their addresses. Cause found in [runtime/kernel.c](../runtime/kernel.c): the all-threads loop samples every thread with `wkind == W_NONE`, but a thread waiting for a core also has `wkind == W_NONE` and a **stale `cur->pc`** - coreless workers kept the pc of their last getter call, so parked time piled onto the two addresses. Fixed: the sampler now samples only threads that currently hold a core (`cur_core >= 0`); the presenting-thread section is unaffected (it parks inside host calls while holding its core, where the pc attribution is truthful).
- Verdict on the arc's premise: the 18.7% "getter cost" was instrument artifact, not execute time; there is no fps to win there, and the overrides/marking are fps-neutral by measurement. What the arc did produce: honest per-call costs (10.2/20.2 ns counted, ≈ 7/14 hot), the counting toggle and probe, the `memcpy` marking (the one genuinely hot slot: 31-44 M calls, 2.5-3.5 s timed per run), the `TOTK_NO_OVERRIDE` gate, the byte-equivalence-verified getter overrides (which made the census possible), and a corrected sampler. The next capture's all-threads report will show true executing shares for the first time - expect the getter and sync-primitive shares to collapse and the real hot lifted code to surface.
- Verification: the game target builds and links; `--selftest` passes (0 failures); `--probe-hostfn` rows unchanged in kind. Changed files: [runtime/kernel.c](../runtime/kernel.c) and [docs/progress.md](progress.md).
- Next: a short Deck recap with the fixed sampler to confirm the corrected all-threads section (expected: getter shares near their timed share, the previously hidden real hot code on top), then point fps work at what the presenting-thread sections actually show (nvnSyncWait 40-44% + nvnQueueSubmitCommands ~40% of the presenting thread in logs87's B and D - the submit path, not the getters).

## Native nn::os getter overrides (2026-12-02)

- New [runtime/os_getters.c](../runtime/os_getters.c): native stand-ins for `nn::os::GetCurrentThread` and `nn::os::GetTlsValue`, whose lifted bodies carry ≈ 19% of the all-threads captures' guest-thread samples (logs86). The bodies mirror the lift (`f_7005377320`, `f_7005379fc0`) exactly, including the x8 writeback the lifted C performs, and are installed through `HOST_OVERRIDE` - the loader resolves them ahead of the guest definition for every JUMP_SLOT, GLOB_DAT and ABS64 reference. A check in the generated C found no caller of the getters inside the sdk module itself, so every call reaches them through a relocation and nothing is missed.
- What the override changes, stated honestly after reconciling the logs86 evidence: today the getters run as plain lifted code (no slot, no count, ~48/59 B of lifted body behind the O(1) dispatch lookup); with the override they run as slots, which adds `hostfn_entry` (≈ 7 ns hot, tracked path included) on top of the same lookup. The sampler share will collapse either way - samples move from `sdk+0x...` to `host ...` - so share collapse alone is **not** evidence of a speedup; the frame times in the Deck A/B decide. The upside case: the override body is a few instructions and skips the lifted prologue/publish, and the hot marking removes the count.
- New diagnostic `TOTK_NO_OVERRIDE=<comma-separated mangled names>` ([runtime/hostfn.c](../runtime/hostfn.c)): binds the named symbols to their guest definitions instead of a linked HOST_OVERRIDE, so one Deck binary A/Bs every arm by environment alone (`TOTK_HOTFN`, `TOTK_NO_OVERRIDE`, both off = the old behavior). `hostfn_add_override` entries (probe machinery) are not affected.
- `--probe-hostfn` gained the differential check: it calls each override and the lifted getter through `rt_call` on the same fake TLS state and fails unless both return identical x0 and x8; it also times the override slot on the tracked path. With the gate set it prints that the overrides are disabled and skips those rows.
- Verification: the game target builds and links; `--selftest` passes (0 failures); `--probe-hostfn` prints the overrides-match-the-lift line and all rows in both gate states; `--probe-loader` loads the real modules and installs both overrides without a "matches no relocation" warning while all its structural checks still pass. Changed files: [runtime/os_getters.c](../runtime/os_getters.c) (new), [runtime/hostfn.c](../runtime/hostfn.c), [runtime/probe_hostfn.c](../runtime/probe_hostfn.c), and [docs/progress.md](progress.md).
- Remaining limitation: the getters' call volume is unknown (no slot counted it in logs86), so the per-call delta cannot be turned into a per-run saving yet; the A/B's frame times and the new slots' own call counts close that gap. If sdk-internal callers ever appear in a future game version, they would bypass the override, which the A/B would show as a residual share.
- Next: stage the binary for the Steam Deck A/B - runs with and without `TOTK_HOTFN=0` / `TOTK_NO_OVERRIDE=...` over the same scenarios (town, battle, Pokédex, ball throws, camera dip), parse the MAIN perf lines, compare frame times and shares; also read whether the getter samples concentrate in a few spin-polling threads, which would point at core-yielding rather than per-call cost.

## Cheapest dispatch path for the hottest host functions (2026-12-02)

- `hostfn_entry`'s per-call count and first-call trace are now skipped for the names the captures pay the most through: `memcpy` (the busiest slot: logs86 shows 33-40 M calls and 3.2-4.1 s timed per run) and the five `nn::os` names `GetCurrentThread`, `GetTlsValue`, `SignalLightEvent`, `WaitLightEvent` and `nn::os::detail::InternalCriticalSectionImplByHorizon::Enter` (the exact mangled names come from `tools/symbolize.py` over the maintainer's NSOs, symbol names only). `TOTK_HOTFN=0` restores full counting for a complete `hostfn_report`.
- A correction to this entry's first version, from reconciling the marking with the logs86 report: the `nn::os` names are **not** host-function slots in that build - they appear in the all-threads sampler as lifted code (`sdk+0x...`) and have no rows in the host-call report, because no override bound them; their calls run as plain lifted guest code through the dispatch table and nothing counted them. The marking therefore has no game effect for them until an override creates slots under those names (the getter overrides below do); memcpy is the slot the marking alone addresses. The mechanism itself is unchanged and probe-verified.
- The hot slots keep the `hostfn_tracked` path deliberately: `ap_try` uses `host_depth > 0` as its fast-path guard against an interrupt-stop round-trip, and its second check protects nested guest execution inside a host call, so removing the tracking would trade a 3.8 ns atomic for repeated `plat_intr_stop`s during scheduler contention.
- Consequences, documented: hot slots report no call counts (the exit report's total shrinks accordingly, and `hostfn_report` lists a slot by its accumulated time under `TOTK_TRACE=host` even when its calls are not counted), and the first-call "host call X from Y" trace lines do not fire for them. Watch observers (`POKINATIVE_WATCH`) are unaffected - they log per call, not through the counter.
- `--probe-hostfn` also measures the game's real slot path (a fake thread block with `kern_host_track = 1`) and a marked slot under its real name: getter tracked with counting 9.7-10.7 ns/call (runs vary), counting off 7.0-8.0, hot 6.8-7.2 - the hot slot lands at the counting-off number, which is the probe's built-in cross-check. The marking saves ≈ 2.6-3.7 ns of ≈ 10 ns per hot call (≈ 27-37%).
- Changed files: [runtime/hostfn.c](../runtime/hostfn.c), [runtime/probe_hostfn.c](../runtime/probe_hostfn.c), and [docs/progress.md](progress.md).
- Verification: the game target builds and links; `--selftest` passes (0 failures); `--probe-hostfn` prints the rows with the cross-check holding; `--probe-cfg` shows only its documented root-container FAIL. Not run here: the Deck A/B.

## Measuring the host-call dispatch cost (2026-12-02)

- The all-threads sampler points the remaining shared cost at host-call volume (73.5 M calls a run; the nn::os getters alone ≈ 41% of samples). `hostfn_entry`'s per-call count is now skippable: `hostfn_set_counting(int)` in [runtime/hostfn.c](../runtime/hostfn.c) (probe-only; the game path always counts, so reports keep working). New `pokinative.exe --probe-hostfn` ([runtime/probe_hostfn.c](../runtime/probe_hostfn.c)) times the `rt_call` dispatch over an empty slot and one shaped like `nn::os::GetTlsValue` (two dependent loads off tpidrro into a fake TLS region whose OsThread pointer is wired by hand), 5 M calls, best of 5.
- Measured on the container host (Core Ultra 7 265U, WSL2): empty 8.9 ns/call with counting, 5.1 without; getter-shaped 9.0 / 5.6. The atomic fetch-add is ≈ 3.8 ns of the ≈ 9 ns call (≈ 43%), matching the earlier 8-9 vs 4-5 ns estimates. The getter's two loads add ≈ 0.5 ns when L1-hot: the per-call cost is the dispatch and the count, not the getter body - which is what makes the native-override lever (replacing the lifted function wholesale) and the count itself the two things worth attacking.
- This session also proved the full Linux build after the FSR 3 portability shims (PR #92, then the UCRT fix): the game target compiles, links with lld and passes `--selftest` on Ubuntu 24.04, clang 18 - what the shims' own verification (a 130-file syntax check) did not cover.
- Changed files: [runtime/hostfn.c](../runtime/hostfn.c), [runtime/host.h](../runtime/host.h), [runtime/main.c](../runtime/main.c), [runtime/probe_hostfn.c](../runtime/probe_hostfn.c) (new), and [docs/progress.md](progress.md). `build/game/build.ninja` was regenerated with the `tools/build_game.py` snippet (the file list now picks up `runtime/*.c` automatically).
- Verification: the game target builds and links (clang 18, lld); `--selftest` passes (0 failures); `--probe-hostfn` prints the four numbers above; `--probe-cfg` shows only its documented root-container FAIL (read-only-file test), `--probe-settings` and `--probe-texup` pass; `python tools/check_content.py --staged` OK. Not run here: the same numbers on the Steam Deck (the absolute ns differ per host; the counting share is what transfers).
- Next: cheapest-path marking for the hot slots (the numbers above say dropping the count there saves ≈ 3.8 ns per hot call), then the two native getter overrides, then the Deck A/B with the all-threads sampler.

## Fix fresh Windows FSR3 rebuild with UCRT (2026-12-02)

- A fresh Windows rebuild failed while compiling FSR3 because the non-MSVC compatibility shims in [runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h](../runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h) redeclared `wcscpy_s`, `strcpy_s`, and `sprintf_s`, which the MSYS2 UCRT headers already provide. The same header is included by the Linux build, where those fallback functions are still needed.
- Kept the shared non-MSVC `_countof` and missing standard-header support, but limited the secure-string fallbacks to non-Windows C++ builds. Windows Clang now uses the UCRT declarations and its existing array overload.
- Changed files: [runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h](../runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h) and [docs/progress.md](progress.md).
- Verification: reproduced the four declaration conflicts with the MSYS2 UCRT64 Clang 23.1.4 compiler from the reported build toolchain; after the change the Windows UCRT header probe passed. `python tools/check_compile.py` checked 130 runtime and vendored source files with 0 failures.
- Remaining limitation: no full game build was run here; that requires the maintainer's local build inputs. The updated source must be used for the next fresh build.
- Next: update the Windows build source to this change and retry the fresh build. If it fails again, share the new error text and the end of `launcher.log`.

## Match the Linux Home help card to Windows (2026-12-02)

- Replaced the Linux Home page's long experimental-warning card with the same compact Quick help card as Windows: requirements, troubleshooting, GitHub issues, and contribution links. Its requirements are platform-specific (x86-64 Linux, glibc 2.38+, Vulkan 1.3); the links wrap to another row at narrower widths. Added the contribution link to the Windows card too, preserving the Linux launcher's existing pull-request link while keeping both layouts aligned.
- Changed files: [launcher/Home.cs](../launcher/Home.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs), and [docs/progress.md](progress.md).
- Verification: Windows and Linux launcher builds succeeded with 0 warnings and 0 errors; `python tools/check_launcher.py` and `git diff --check` passed. The Linux launcher's `--smoke-test` rendered the Home page and showed the new card and links. The updated GitHub-link self-check passed, but the full `--self-check` stopped at its existing cleanup test because its `GameRunning` guard reported "Close the game before cleaning build files"; no cleanup was forced.
- Remaining limitation: external links were not clicked and the responsive wrapping was not checked at minimum window width.
- Next: rerun the Linux self-check when its game-running guard permits it, and verify the Home page at minimum width on Linux/Steam Deck.

## Replace the Home-page AMD warning with quick help (2026-12-02)

- Replaced the persistent AMD-specific notice with an offline quick-help card showing the core PC and game requirements, plus links to the README requirements, troubleshooting section, and GitHub issues. The launcher does not fetch issue data; the issue link opens GitHub in the user's browser.
- Changed files: [launcher/Home.cs](../launcher/Home.cs) and [docs/progress.md](progress.md).
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `python tools/check_launcher.py`, `python tools/check_content.py`, and `git diff --check` passed. The launcher's built-in `--tab=Home --shot=...` design check showed the new card and links.
- Remaining limitation: open issues are a browser link, not a live list; the card was not checked at narrow window widths or by clicking the external links.
- Next: check the Home page at a narrow window width and confirm the README and issue links open correctly on the maintainer's PC.

## Default run-ahead to zero (2026-12-02)

- Run-ahead now defaults to `0` in the runtime and both launchers, so a fresh install does not hold GPU submissions in flight at the frame wait. The existing `0..3` control remains available in the F1 menu and launcher settings for players who want to opt in.
- The launchers still preserve an explicit saved value; only their fallback and the value treated as the default changed. Existing `pokinative.ini` settings are not migrated, so a saved nonzero value continues to take effect until the player changes it.
- Changed files: [runtime/cfg.c](../runtime/cfg.c), [runtime/cfg_probe.c](../runtime/cfg_probe.c), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), and [docs/progress.md](progress.md).
- Verification: `python tools/check_content.py`, `python tools/check_launcher.py`, and `git diff --check` passed; the Windows launcher builds with 0 warnings and 0 errors; the Linux launcher self-check passed all 36 checks. The runtime configuration probe and game build were not run because Clang and local game build inputs are unavailable here.
- Remaining limitation: existing `pokinative.ini` values are intentionally preserved, including an explicit nonzero `run_ahead`.
- Next: build with the maintainer's game files and test on Windows and Steam Deck to confirm the zero default avoids the reported problems while opt-in run-ahead remains usable.

## Firmware asks for prod.keys in Easy Setup (2026-12-02)

- [recomplauncher.json](../recomplauncher.json): both firmware formats (folder and `.zip`) now carry `"requires": ["keys"]`, so a NUP player who picks a firmware is also shown the prod.keys row, which reading the firmware needs. The firmware `help` line says so instead of "Setup asks for them with an .xci, an .nsp or DLC". This builds on the split game formats above (branch `nup-without-keys-japanese-font`). RecompLauncher allows `requires` on any input since elripalda/RecompLauncher#872 (merged as `a908b64`, `validate()` in `src-tauri/src/inputs.rs`: "Any input, required or optional: requires only says when it's shown"; its own test `a_firmware_pick_asks_for_the_keys_and_taking_it_away_hides_them` uses this layout), and it reads our `shared: "switch.prod-keys"` input as a plain `.keys` file input picked per game. Older launchers (0.90 beta 70 and before) drop the unknown optional role-`other` input in `prepare()`, called from `profile_of()` before any `validate()`, so its `requires` are never checked there and the file still loads without the firmware row. The AppImage copies made by [tools/make_appimage.py](../tools/make_appimage.py) only change `saves`, so they carry the new `requires`.
- The prod.keys `help` line no longer says a .nup needs no keys: it reads "Your console's keys unlock an encrypted .xci or .nsp, its update and DLC, and the system fonts in your firmware. A .nup on its own needs none, but a firmware or DLC added to it does.", which is the rule `tools/setup_build.py` enforces (keys for an XCI or NSP base game, and for a NUP only with a DLC or a firmware). The firmware `help` line drops "(in RecompLauncher versions after 0.90 beta 70)": older launchers never show the firmware row, so everyone who reads it has a launcher that brings up the keys row. Draft 7 `jsonschema` 4.26 passes for the file and the AppImage copy against RecompLauncher main's schema (`4f5613c`); `tools/check_content.py --staged` and `tests/test_nup.py` pass on the Linux VM.
- Verification: Draft 7 `jsonschema` 4.26 passes for the file and both AppImage-style copies against RecompLauncher main's `docs/recomplauncher.schema.json` (`194869d`, after #872); `tools/check_content.py --staged` (the `.githooks/pre-commit` hook) and `tests/test_nup.py` pass on the Linux VM.
- Not covered: a real RecompLauncher install with #872 (it ships in the next beta after 0.90 beta 70). `tools/setup_build.py` still refuses a NUP with a firmware but no keys; with #872 Setup no longer lets that happen. Next: once the beta is out, pick a NUP and a firmware in Easy Setup and check that the prod.keys row appears and goes away again with the firmware.

## Running every test in CI, linting the workflows, keeping test artifacts (2026-12-02)

- [.github/workflows/check.yml](../.github/workflows/check.yml) ran 4 of the 12 test files; every later test was written for a local session and never ran on a push or pull request. The content check now runs `test_launcher_version` (was only in the release gate), `test_nup`, `test_setup_nup`, `test_build_game_metadata`, `test_extract_fonts`, `test_font_fallback` (clang install moved above the tests so it can compile `font_fallback.c`), `test_cpu_march`, and `test_simd_arm64` (self-skips off Apple ARM). All eight were run locally first on plain Python 3.12 and passed, `test_nup` skipping only its zstd fixture.
- New "Lint the workflow files" step in the same job: the pinned official actionlint installer (1.7.7), then `./actionlint -color`. It passed clean over all six existing workflows locally, so the first CI run will not go red on a pre-existing finding. `build-launcher-artifacts.yml`'s validate job (the release gate) also gains the four stdlib tests, matching the battery it already duplicates; `test_font_fallback` and the ARM probes stay out of it because the release gate repeats a commit that check.yml has already gated.
- New [tools/check_compile.py](../tools/check_compile.py) and a "Syntax-check the runtime sources" step in check.yml: the check mirrors the Linux build's complete source list from [tools/build_game.py](../tools/build_game.py) - every `runtime/*.c` and `*.cpp`, `platform/*.c`, `ui/*.cpp`, Dear ImGui, FSR 2's two sources and FSR 3's shared, backend and component sources - 128 files with `clang -fsyntax-only -Wall` and the build's own defines, 0 failures in 29 s warm. Only what the lift writes from game files stays out (`layout.h` for boot/frame_rate/loader/memory, `romfs_config.h` for romfs.c; the `*_win`/`*_sdl`/`pokinative.rc` skip mirrors build_game.py). `menu_mod.inc` and `roboto_ttf.inc` are generated in a temp directory from the repository's own `menu_mod.lua` and `Roboto-Medium.ttf`, byte-identical to the build's, so `lua_mod.c` and the F1 menu's `ui/menu.cpp` are checked too. Headers come from `toolchain/deps-linux/include` when present, else the same pinned SDL 3.4.20, Vulkan-Headers 1.4.335 and vk_mem_alloc.h downloads as [tools/make_appimage.py](../tools/make_appimage.py) into the gitignored `toolchain/deps-check`, plus `libvulkan-dev libopus-dev libvpx-dev libzstd-dev g++` from the workflow's apt line.
- The vendored FSR 3 sources needed small PokiNative portability patches to compile with GCC and Clang, now in [runtime/third_party/fsr3/](../runtime/third_party/fsr3/) and the reason the Linux build of testing was broken (62 errors, 2026-12-02): `ffx_types.h` gained an `#if !defined(_MSC_VER)` block with the `_countof` macro, the `string.h`/`wchar.h` includes the sources assume, the `<codecvt>`/`<locale>` includes for `std::wstring_convert`, and MSVC's `wcscpy_s` (both arities), `strcpy_s` and `sprintf_s` as inline functions with faithful truncation semantics; `ffx_message.cpp` got the missing `ffx_util.h` include for `FFX_UNUSED`. The 4-byte Linux `wchar_t` also inflates the private contexts (19 `FfxPipelineState`s with `wchar_t name[64]` each: 837,848 bytes against MSVC's layout), so `FFX_SDK_DEFAULT_CONTEXT_SIZE` doubles to 256 KiB on non-MSVC compilers - host-side only, the game never sees these structures, and the MSVC path is byte-identical. [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) documents the patch in the FSR 3 row.
- Both artifact uploads in [build-launcher-artifacts.yml](../.github/workflows/build-launcher-artifacts.yml) now set `retention-days: 30` explicitly. The issue #3 thread lost a day to test-build links that 404ed because the effective retention was not the default a tester assumed; an explicit, documented lifetime makes test-build links predictable.
- [.github/workflows/test-build.yml](../.github/workflows/test-build.yml) gained a per-ref concurrency group with cancel-in-progress, so a re-run of the same branch cancels its superseded manual run instead of queueing two full Windows/Linux builds.
- Changed files: `.github/workflows/check.yml`, `.github/workflows/build-launcher-artifacts.yml`, `.github/workflows/test-build.yml`, [tools/check_compile.py](../tools/check_compile.py), [runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h](../runtime/third_party/fsr3/include/FidelityFX/host/ffx_types.h), [runtime/third_party/fsr3/src/shared/ffx_message.cpp](../runtime/third_party/fsr3/src/shared/ffx_message.cpp), [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md), and [docs/progress.md](progress.md).
- Verification: all eight newly added tests pass in this container on plain Python 3.12 (the CI runner uses 3.14; every test is standard-library only or compiles with the clang the job installs); the modified workflows parse as YAML and pass actionlint 1.7.7 locally with exit 0 over all six workflow files; `check_compile.py` checks 128 files with zero failures (29 s warm, headers fetched and SHA-256-verified, the `.inc` files regenerated from the repository's own assets); the four previously broken vendored FSR 3 files compile clean with the shims, and a probe program confirmed the context sizes (public 1,048,576 now, private 837,848). `python3 tools/check_content.py` and `git diff --check` pass.
- First CI run and fix: the branch's first run of the content check failed with `REFUSED actionlint: larger than 1024 KiB` - the lint step downloaded the actionlint binary into the checkout before the content check scanned every committable file, and the check refused it exactly as designed. The step order is now the content check first, and the lint downloads into a `mktemp -d` directory outside the checkout (the script writes to the current directory), running `actionlint -color` from the workspace so its default discovery finds `.github/workflows`. Verified locally with the exact sequence: content check OK, actionlint exit 0, no binary left in the tree.
- Limitations: no workflow run on GitHub was observed with these changes - the first Actions run of the PR is itself the confirmation for the ordering and the actionlint step. The actionlint installer downloads a pinned release from GitHub at run time; it is not vendored. The syntax check is not a link: it catches exactly the class of breakage the FSR 3 vendor code had (missing declarations, size asserts), not linker-level problems. The shim compiles to nothing on MSVC (`#if !defined(_MSC_VER)`), but no Windows compiler ran here; the next Windows build is the confirmation. The Linux game build still needs the maintainer's generated code, so the link remains unverified in CI by design.
- Next: merge and watch the first content-check run; the vendored sources now being checkable means the planned FSR 3 Linux port can be verified per commit from CI rather than on a local machine.

## NSP and NUP without firmware, free fallback fonts, firmware as a .zip (2026-12-02)

- Players without a firmware dump can now set up and play a base game as NSP or NUP. The game asks `nn::pl` for all six shared fonts at start, and without firmware the runtime stopped with a fatal. [runtime/font_fallback.c](../runtime/font_fallback.c) (new, called from `font_data` in [runtime/ov_system.c](../runtime/ov_system.c)) now loads a free font of the same script from `fallback-fonts` next to the exe when a shared-font file is missing, in the layout pl hands out (8-byte header with the fixed key, then the plain sfnt): Noto Sans CJK JP for Standard (it covers Latin, Greek and Cyrillic as well as kana and kanji: the console's Standard font carries Japanese, so Noto Sans, which has no kana or kanji, would leave Japanese text blank), Noto Sans CJK SC for Chinese Simplified and its extension, TC for Chinese Traditional, KR for Korean. Type 5, the Nintendo extension with the controller button icons, has no free equivalent: Noto Sans CJK JP stands in (the smallest bundled font, and the copy already loaded for type 0 is shared), so the icons stay blank (a box or nothing) instead of the game stopping. Types sharing a file share one copy. Real fonts from an XCI or firmware are used unchanged; with `TOTK_SHARED_FONTS` set a missing file stays the named fatal (the `--probe-services` fatal children rely on it).
- The fonts are in [runtime/fonts/](../runtime/fonts/) with their OFL text (`OFL-NotoSansCJK.txt`, noto-cjk `Sans/LICENSE`): NotoSansJP-Regular.otf 4,533,028 bytes, NotoSansSC-Regular.otf 8,331,336, NotoSansTC-Regular.otf 5,683,368, NotoSansKR-Regular.otf 4,644,748; 23,192,480 bytes in all (the region-specific subset OTFs of noto-cjk `f8d1575`, version 2.004, the smallest OFL builds with full regional coverage). Noto Sans (NotoSans-Regular.ttf, 431,364 bytes) and its OFL text were dropped once JP took over types 0 and 5; the set grew by 4,101,664 bytes. [tools/build_game.py](../tools/build_game.py) copies them to `build/game/fallback-fonts` (kept by the launchers' build-file cleanup, which removes `runtime/`). [tools/check_content.py](../tools/check_content.py) lets TrueType/OpenType files directly in `runtime/fonts/` exceed the 1 MiB limit. Row in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
- [tools/setup_build.py](../tools/setup_build.py) and [tools/extract_fonts.py](../tools/extract_fonts.py): an NSP or NUP base game without `--firmware` is accepted; the fonts step is left out of the plan and the log says the fallback fonts are used. `--firmware` takes a folder or a `.zip`; the zip's NCAs (at any depth, also `<id>.nca/00`) are read in place with `zipfile` and handed to the unmodified vendored extractor. Before any work the firmware is checked for titles 0100000000000810-814 (also in setup's `check` step); without them the reason is the last line, e.g. `That folder has no system font files (titles 0100000000000810-814)`, and setup prints `INPUT firmware <reason>` before its ERROR line.
- [launcher/Program.cs](../launcher/Program.cs), [launcher/Builder.cs](../launcher/Builder.cs), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/Program.cs](../launcher-linux/Program.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs): no more "NSP or NUP needs --firmware" refusals; firmware is a folder or a `.zip` and optional in Setup. A wrong input ends `--prepare` with RecompLauncher's `wrong-input <id> <reason>` line from one helper (`WrongInput`): `firmware` for a missing path, a non-zip file or a firmware without fonts; `update` for a NUP with a separate update or an XCI/NSP without one.
- [recomplauncher.json](../recomplauncher.json): the game input has two formats, `.xci`/`.nsp` requiring `keys` (the NSP reader takes title keys from the NSP's own ticket with prod.keys; no title.keys input) and `.nup` without `requires`, so RecompLauncher asks a NUP player for no prod.keys (`rows()` in `inputs.rs` at `e1359132`: a key input that a format names is active only while a file of that format is picked, and an unfilled `--keys={input:keys}` argument is left out). The update and DLC inputs are `.nsp` and keep `requires: ["keys"]`. The update is optional, since a NUP brings its own. New optional input `firmware`, role `other`, a folder or a `.zip`, passed as `--firmware={input:firmware}`. It is deliberately not named in any `requires`: RecompLauncher releases before role `other` drop the unknown optional input in `prepare()` but keep its id in `requires`, and `validate()` then fails the whole file ("Format dependencies must name a required shared key input in this profile.", `src-tauri/src/inputs.rs` in main `e72e95d`). recomplauncher.json has no minimum-launcher field, so it stays an optional row for every format; its label and help say it is only for an NSP or NUP. It needs a RecompLauncher with role `other` (elripalda/RecompLauncher#861); older ones don't show it. The AppImage's copies, written by [tools/make_appimage.py](../tools/make_appimage.py), follow unchanged.
- A NUP alone needs no prod.keys (it is unencrypted). [tools/setup_build.py](../tools/setup_build.py): `--keys` is optional; it is still required for an XCI or NSP and for a DLC, and a firmware with a NUP but no keys ends with `INPUT firmware Reading the firmware needs prod.keys, which a .nup alone does not: ...` (role `other` may not carry `requires`, so RecompLauncher cannot ask for keys for the firmware; it asks for them with a NUP only when DLC is chosen too, which the firmware help text says). The config then has `prod = ""`; `load_config` in [tools/extract.py](../tools/extract.py) accepts that for a NUP without DLC files and returns no keys path, [tools/extract.py](../tools/extract.py) and [tools/extract_dlc.py](../tools/extract_dlc.py) load keys only when given (the NUP and RomFS paths never use them), and [tools/game_icon.py](../tools/game_icon.py) exits with a named reason (the setup logs it as a warning; the exe gets no icon, as for a NUP before). Both launchers' `--prepare` and Setup tabs follow the same rule (`KeysNeeded`, `FirmwareNeedsKeys` in [launcher/Builder.cs](../launcher/Builder.cs) and [launcher-linux/Services.cs](../launcher-linux/Services.cs)), pass `--keys` only when given, and say "not needed for a .nup alone" at the prod.keys field. Guides updated.
- Easy Setup texts in [recomplauncher.json](../recomplauncher.json): the prod.keys label is short again ("prod.keys from your own Nintendo Switch"), and the keys, update, DLC and firmware inputs each carry a `help` line saying what the input does and when it is needed (keys: an .xci, an .nsp, DLC or the firmware; update: 4.0.0, the only supported version, for an .xci or .nsp; DLC: optional, its story areas; firmware: the console's system fonts with the button icons in text). `help` on any input needs a RecompLauncher with #861; older launchers ignore it. The file and both AppImage copies (made by [tools/make_appimage.py](../tools/make_appimage.py) from the same JSON) pass #861's schema (`e1359132`) under Draft 7 `jsonschema`; main's schema rejects `help` on these inputs, as it already did on the firmware input.
- Verification: `tests/test_font_fallback.py` (new; compiles `font_fallback.c` alone with clang: all six types load from `runtime/fonts` with the pl header, missing folder, bad type, non-font and cut font refused, the build copy step) and `tests/test_extract_fonts.py` (new; a made-up firmware with random keys and fake font bytes in the real NCA, IVFC and RomFS layout: identical fonts from the folder and the `.zip`, every refusal, NSP without firmware) pass, with `tests/test_setup_nup.py`, `test_extract`, `test_romfs`, `test_phases`, `test_nup`, `tests/lifter/test_lifter.py` (6400 runs) and `tools/check_launcher.py`, in an Ubuntu 24.04 container with the CI packages on the Linux VM. `ov_system.c` passes `clang -fsyntax-only -Wall -Wextra`. Schema: Draft 7 `jsonschema` passes against #861's schema (`e1359132`) for the repository file and both AppImage copies; main's schema rejects only role `other` and `help`, as expected before #861. Linux: `tools/make_appimage.py` with its self-checks (48 passed); the AppImage unpacked as RecompLauncher does (`APPIMAGE` unset), `AppRun --prepare` with placeholder files: a firmware folder or `.zip` without fonts ends with `wrong-input firmware That folder/.zip has no system font files (titles 0100000000000810-814)` and exit 1; the made-up firmware (folder and `.zip`) passes the check and plans the fonts step; NSP and NUP without firmware plan no fonts step and log the fallback; missing firmware and NUP plus update give their `wrong-input` lines. Windows VM: `tools/build_hactool.py`, `tools/build_xlate.py`, `tools/make_launcher.py`; the launcher (0 warnings) gives the same results for the same cases, and its payload unpacks `runtime/fonts` and `font_fallback.c`. No game files, firmware or console keys were used.
- Verification of the follow-up (NUP without prod.keys, Noto Sans CJK JP): in the Ubuntu 24.04 container with the CI packages and Python 3.14 on the Linux VM, `tests/test_setup_nup.py` (now also: a NUP alone without keys is accepted and its config names none, a NUP with a firmware or a DLC and an XCI without keys are refused, `load_config` returns no keys path for a NUP alone and refuses a DLC without keys), `tests/test_font_fallback.py` (now also: the fonts' cmap tables map Latin, kana and kanji for type 0 and Hanzi or Hangul for SC, TC and KR; the old Noto Sans fails it for kana and kanji), `test_extract_fonts`, `test_extract`, `test_romfs`, `test_phases`, `test_nup`, `test_launcher_version`, `tests/lifter/test_lifter.py` (6400 runs), `tools/check_launcher.py` and `tools/check_content.py` pass; `font_fallback.c` passes `clang -fsyntax-only -Wall -Wextra`. Draft 7 `jsonschema`: the repository file and both AppImage copies pass #861's schema (`e1359132`); the copies carry the split formats. `tools/make_appimage.py` (48 self-checks) and `AppRun --prepare` (unpacked, `APPIMAGE` unset) with placeholder files: a NUP without `--keys` and firmware passes `check`, plans no fonts step, logs the Noto Sans CJK fallback and gets through the toolchain step to `extract`, where the placeholder stops it (`main: not an NSO file`); an XCI without keys and a NUP with a DLC but no keys end with `prod.keys (--keys) are needed for an .xci or .nsp base game and for a DLC.`; a NUP with a firmware but no keys ends with `wrong-input firmware Reading the firmware needs prod.keys, ...`; with keys, a firmware folder or `.zip` without fonts, a non-zip file and a missing path give their `wrong-input firmware` lines, NUP plus update and XCI without update their `wrong-input update` lines; all exit 1. Windows VM (Python 3.14, .NET 10, its own MSYS2 UCRT64 gcc): `tools/build_hactool.py`, `tools/build_xlate.py` and `tools/make_launcher.py` build (no warnings); the launcher's `--prepare` gives the same results for the same cases (the NUP without keys also reaches `extract`), and its payload unpacks the four Noto Sans CJK fonts into `runtime/fonts`. No game files, firmware or console keys were used.
- Not covered: the fallback fonts and the real fonts in the game itself (no game build was possible without game files), so whether the game's font engine renders the CFF-based CJK OTFs, and how the blank button icons look, is untested; a real setup with game files; a real RecompLauncher install, and RecompLauncher's own `validate()` run on this file (checked by reading its code). The Windows Setup picker still picks folders only; a `.zip` path can be typed into the field. In RecompLauncher a NUP player can give a firmware only together with DLC (only then are prod.keys asked for); otherwise the firmware is refused with the reason above. The new tests (`test_font_fallback`, `test_extract_fonts`, `test_setup_nup`, `test_nup`) are not in CI yet. Next: build with an NSP and no firmware on the maintainer's PC and check the in-game text in each language, then the same through a RecompLauncher with #861.

## Exposing experimental FSR 3 in the Windows launcher (2026-12-01)

- Added **AMD FSR 3.1.4 (experimental)** to both the Windows launcher's Anti-aliasing and Upscaling menus. Anti-aliasing selects `fsr3=1` with `fsr3_out=game`; Upscaling selects `fsr3=1` with `fsr3_out=window`. Both disable conflicting FSR 2/DLAA and frame-generation settings and show a warning about the reported crash, missing frame generation, and lower render-scale requirement. Existing FSR 3 settings load into the matching choice; saving another mode clears FSR 3. It remains off by default.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [docs/launcher.md](launcher.md), and [docs/progress.md](progress.md).
- Verification: `python tools/check_launcher.py` passed all checks, `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors, and `git diff --check` passed.
- Limitations: this only exposes the existing runtime setting; it does not fix the reported FSR 3 access violation. The option is for the Windows launcher only; the Linux launcher remains unchanged while Linux linking and gameplay are unverified. No interactive UI or game-session test was performed, and no game files were accessed.
- Next: use a local Windows launcher test build to confirm the menu presentation. Keep FSR 3 off for normal play; diagnose the crash separately before recommending gameplay testing.

## FSR 3 crash follow-up (2026-12-01)

- The new screenshots show the game reaching the title screen and the F1 Graphics menu reporting FSR 3 **On** with output **Window size**. This confirms the setting was selected, not that an FSR 3 resolve completed.
- The performance overlay reports a 1920×1080 game image, a 1920×1061 window, and bilinear scaling. In `runtime/vk_taa.c`, the window output is accepted only when both output dimensions exceed the scene dimensions. These sizes therefore do not request an actual upscale; this does not explain the reported crash, but the screenshots do not prove successful FSR 3 upscaling.
- Both newly readable logs report `FSR3=1`, `FSR3_OUT=window`, `FSR2=0`, and `FRAMEGEN=0` on an RTX 3080 with NVIDIA driver 621.40. Each says `fsr3: on; resolves after fragment shader 333e928a`, but neither contains a tone-map match, FSR 3 backend/context, dispatch, resolved-frame, fallback, or shutdown/fault line. The mode-selection log does not prove that the FSR 3 resolve ran.
- The Windows Application Error records show eight recent `pokinative.exe` failures between 17:19 and 17:50, all with access violation `0xc0000005`, faulting module `unknown`, and offset `0`. This confirms repeated process faults but gives no actionable stack. No WER dump was inspected.
- Added bounded diagnostic markers to `runtime/vk_taa.c` and `runtime/vk_fsr3.cpp` for the first eight matching tone-map/resolve calls. They report sizes and the last completed FSR 3 setup/dispatch boundary; they do not capture game data or key values. This is diagnostic instrumentation, not a crash fix.
- Changed files: `runtime/vk_taa.c`, `runtime/vk_fsr3.cpp`, and `docs/progress.md`.
- Verification: Clang syntax checks passed for both modified runtime translation units; the C++ check emitted three warnings from the vendored `ffx_types.h` header (ignored MSVC pragma and two missing-braces warnings). `python tools/check_content.py` and `git diff --check` passed. A full game build and reproduction were not run because they require the maintainer's local game files; no game files were accessed.
- Next: keep FSR 3 off for normal play. Build a local diagnostic test and reproduce once; share the new `fsr3:` lines surrounding the crash so the failing boundary can be identified before changing runtime behavior.

## Checking recomplauncher.json against RecompLauncher (2026-12-01)

- Checked [recomplauncher.json](../recomplauncher.json) and both release packages against RecompLauncher's `docs/DEVELOPERS.md`, `docs/ADD-SUPPORT.md`, `docs/SETUP-INPUTS.md`, `docs/recomplauncher.schema.json` and its code (main `3f40ed0`).
- Linux start and prepare were fine as written. RecompLauncher unpacks the AppImage into the game folder and deletes it; `profile::to_apprun` (`src-tauri/src/profile.rs`) turns a `start.program`/`prepare.program` entry ending in `.AppImage` that isn't in the folder into the unpacked `AppRun`, so `PokiNative-Linux-Launcher.AppImage` starts `AppRun`, which runs `usr/lib/pokinative/PokiNative-Launcher-Linux`. The versioned release name does not matter. The Windows zip has `PokiNative-Launcher.exe` and `recomplauncher.json` at its top, and RecompLauncher picks the zip over the bare `.exe` (`src-tauri/src/assets.rs` `score`).
- [recomplauncher.json](../recomplauncher.json): removed `min` and `prepare.timeout`. Neither is in the schema, so the file failed validation; RecompLauncher ignores both (its developer check lists them as "Ignored"). The AppImage's copy, written by [tools/make_appimage.py](../tools/make_appimage.py), follows.
- [launcher/Program.cs](../launcher/Program.cs), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/Program.cs](../launcher-linux/Program.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs): with `RECOMPLAUNCHER=1` the Update page shows "RecompLauncher keeps PokiNative up to date." and offers no check or install. RecompLauncher runs the launcher without `--play` when a player skips Easy Setup; the Windows update then replaced `PokiNative-Launcher.exe`, and the Linux one downloaded `PokiNative-Linux-Launcher.AppImage` into the game folder, which RecompLauncher would start instead of `AppRun`. `--play` and `--prepare` never reached the updater. `--update` is the game's update NSP, not a self-update.
- Verification: `jsonschema` (Draft 7) passes for the repository file and both copies inside the built AppImage. Windows VM: `tools/build_hactool.py`, `tools/build_xlate.py`, `tools/make_launcher.py`; `--play`/`--prepare` give the same errors as before; `--tab=Update --shot` with and without `RECOMPLAUNCHER=1` shows the note or the unchanged button. Linux VM (Ubuntu 24.04 container, CI packages): `tools/make_appimage.py` with its self-checks (48 passed); the AppImage unpacked as RecompLauncher does (`APPIMAGE` unset), `AppRun --play`/`--prepare` reach the launcher; a prepare with empty placeholder files writes only at the top of `{install}` (sources, `build/`, `launcher-linux.log`) and leaves `usr/` and `AppRun` byte-identical; the GUI starts unchanged without arguments. No game files were used.
- Not covered: no real RecompLauncher install (recomplauncher.com returned Cloudflare errors 524/525, so the launcher could not load its catalog); the Linux Update page with `RECOMPLAUNCHER=1` was compiled and self-checked but not looked at. A setup step after a new release still needs the player's files (no `keeps_copy`), and `.pokinative-recomp-ready` is not removed when a rebuild starts. Next: install the next release through RecompLauncher on Windows and Linux and check Play and Set Up.

## Triage of all currently open GitHub issues (2026-12-01)

Scope: reviewed the 17 issues open during this pass. Closed issues were not audited. This is an evidence-based triage, not a claim that any issue is fixed. Findings below separate confirmed source behavior from user reports and hypotheses.

### Bugs and compatibility reports

- [Issue #84](https://github.com/privacymatters42069-del/PokiNative/issues/84) — installation uses more than 60 GB and leaves the reporter nearly out of disk space. The thread also records a maintainer test at about 13.3 GB installed, a 1.62 GB shader cache, and about 11.5 GB after cleanup; those numbers do not explain this reporter's larger total. Native setup now supports NSP/NUP, and the Windows launcher has **Clean setup files**, but the reporter is retrying with newer firmware and the 60 GB report is not resolved. Next: request a current launcher log plus sanitized top-level folder sizes from the same install, then identify whether old builds, extracted content, caches, or duplicate installs account for the difference. Do not ask for game files, keys, or file contents.
- [Issue #81](https://github.com/privacymatters42069-del/PokiNative/issues/81) — DLSS Frame Generation did not activate in the submitted report: it says `DLSS-G paused` and records 60 rendered and 60 shown frames per second. A 0.4.6.10 test build with automatic NVIDIA file setup was offered, but there is no confirming retest. Next: get a current log from a supported RTX system with Frame Generation prerequisites enabled; distinguish setup/activation from a separate animation-rate problem. Do not treat the Poké Ball animation report as proof that DLSS-G is active or broken.
- [Issue #76](https://github.com/privacymatters42069-del/PokiNative/issues/76) — UI/text corruption and flicker were reported, worsening after repeated battles. Commit `e3158a0` changed `TOTK_DYN_DELTA` to default on; commit `8a305bc` explicitly reverted it, restoring the default-off behavior. The maintainer says the 0.4.6.9 release contains that revert and has asked for confirmation. A user also reported improvement after a full rebuild and disabling second-thread replay, so that report does not isolate a cause. Do not reapply the default-on change; request confirmation on the reverted release and collect a new log if the issue persists.
- [Issue #75](https://github.com/privacymatters42069-del/PokiNative/issues/75) — test-build hub rather than one defect. It tracks FSR 3.1.4 test builds and separate user reports of Poké Ball frame drops/scenery disappearance. The later crash report's two logs show `FSR3=1`, `FSR3_OUT=window`, `FSR2=0`, and `FRAMEGEN=0` on an RTX 3080 with NVIDIA driver 621.40. Both say `fsr3: on; resolves after fragment shader 333e928a`, but neither records a matching tone-map callback, FSR 3 context/dispatch, successful resolve, fallback, or fault stack. The screenshot's 1920x1080 game image and 1920x1061 window do not meet the runtime's rule for a larger FSR 3 output, so this run does not demonstrate actual window upscaling. Eight recent Windows Application Error records report `pokinative.exe` access violations (`0xc0000005`) with faulting module `unknown` and offset `0`; an earlier WER record also showed `StackHash_ac46` / `PCH_DC_FROM_ntdll+0x166F34`. These confirm a crash but do not locate it. No WER dump was inspected. Bounded diagnostics now mark the first eight tone-map/resolve calls and FSR 3 backend setup/dispatch boundaries, through command recording. Keep FSR 3 off; use those markers in a local test build to identify the failing boundary before changing runtime behavior.
- [Issue #72](https://github.com/privacymatters42069-del/PokiNative/issues/72) — Intel Iris Xe report from RecompLauncher includes `vkCreateSwapchainKHR failed (-4)`, device loss, and a memory-commit failure around 4 GB process memory amid high system memory use. This does not yet separate a driver/swapchain fault from memory pressure, and the maintainer has no Intel test machine. Next: reproduce with the native launcher, a current Intel driver, and a low output resolution; collect the full runtime log and memory totals before changing Vulkan behavior.
- [Issue #67](https://github.com/privacymatters42069-del/PokiNative/issues/67) — transient black/colored screen lines. The maintainer attributes the regression to the same bad `TOTK_DYN_DELTA` default-on change and says 0.4.6.9 includes its revert. No fresh confirmation is recorded. Keep the default-off revert; request a same-scene retest and log before considering another rendering change.
- [Issue #63](https://github.com/privacymatters42069-del/PokiNative/issues/63) — Compass mod indoor walking is limited to 30 Hz. The reporter identified 13 double-precision `1/30` values in an overlaid `main.blua`; manually patching those values and the manifest hash produced smooth 60 FPS indoor movement over 460 frames. Source inspection confirms `romfs_read` calls `data_patch_read` only for the base RomFS image, so overlay reads bypass the existing `TOTK_SCRIPT_STEP` scan. This is the clearest targeted code candidate: add a narrowly scoped overlay `.blua` path and handle values split across read chunks. It needs synthetic boundary tests and a mod test before release; the issue was reopened for mod-loader discussion, so confirm priority before implementing.
- [Issue #62](https://github.com/privacymatters42069-del/PokiNative/issues/62) — moving an installation can leave stale game paths. `runtime/main.c` accepts `--exefs`, `--romfs`, and `--profile`; `launcher-linux/Services.cs` passes current-install paths, but Windows `launcher/Builder.cs` does not. This makes a Windows relocation bug a strong source-based candidate, not a confirmed reproduction. Next: pass resolved paths from Windows startup and add a relocation regression check; separately verify Linux folder and AppImage relocation.
- [Issue #57](https://github.com/privacymatters42069-del/PokiNative/issues/57) — sandwich-preparation crash at 4K reproduced on 0.4.6.5, 0.4.6.8, and a 0.4.6.9 test. Logs show the same access violation reading `0x30` at `main+0xc28198` with the same guest stack; scenery flicker was also mentioned. The logs narrow the reproduction but do not identify the cause. Next: reproduce on the same game step at 4K and a lower resolution, then capture the complete current log and compare the guest stack before editing code.
- [Issue #49](https://github.com/privacymatters42069-del/PokiNative/issues/49) — combines Mystery Gift/event Pokémon, Inkay evolution, and audio delay. Mystery Gift likely needs an explicitly scoped local save/event-data workflow and is not the same as implementing Nintendo's online service. Motion fusion already consumes gyro/accelerometer data from a motion-capable SDL gamepad, but Inkay's behavior is unverified; test with a supported motion controller first. Treat the audio delay as a separate report with its own reproduction and logs.
- [Issue #42](https://github.com/privacymatters42069-del/PokiNative/issues/42) — Mr Walksabout/Iono camera blur was intermittent: one tester saw it on the first zoom but not later zooms; another described it persisting after game events. No diagnostic log establishes a cause. The maintainer supplied test builds and requested fresh evidence. Next: reproduce from a known save/state and record the game version, steps, and log; do not make a speculative camera/render change.

### Feature requests and test trackers

- [Issue #29](https://github.com/privacymatters42069-del/PokiNative/issues/29) — photo folder for the in-game camera. `runtime/gfx_present.c` can capture a swapchain image for an internal menu test hook, but there is no user-facing photo-save flow. A profile-local screenshot action is feasible; first define how it is triggered and whether it should capture the rendered frame or the game's camera output.
- [Issue #12](https://github.com/privacymatters42069-del/PokiNative/issues/12) — broad mod-support request. The thread reports a long SV Plus session working and an Ultimate Scarlet capture step failing with an attached log; this supports per-mod compatibility work, not a blanket promise that all mods work. Next: inspect the specific failing capture log and reproduce that mod/version. An older updater complaint refers to 0.4.6.4 and needs a current-release retest before being treated as open work.
- [Issue #11](https://github.com/privacymatters42069-del/PokiNative/issues/11) — ultrawide. The launcher/runtime already list 21:9 and 32:9 sizes, and the roadmap labels those modes experimental. Wider-view LOD/culling and speech-bubble behavior still need playtesting. Next: ask the offered tester for a specific resolution, scene, and screenshots/log; avoid claiming full ultrawide support based only on the option being present.
- [Issue #6](https://github.com/privacymatters42069-del/PokiNative/issues/6) — cheat menu/trainer feature request, not a diagnosed defect. No exact cheat format, safety boundary, or user-facing behavior is specified. Defer implementation until the maintainer chooses a compatible mod/cheat format and defines the scope.
- [Issue #3](https://github.com/privacymatters42069-del/PokiNative/issues/3) — silent Linux audio. The latest probe report says the 440 Hz tone is audible and PipeWire/device opening works, while the game log contains nonzero audio data; this rules out basic device availability but not game-stream routing/mixing. The requested `wpctl status` and `audio_driver = pulseaudio` test are pending. Do not change the mixer until those results distinguish the paths.
- [Issue #2](https://github.com/privacymatters42069-del/PokiNative/issues/2) — Steam Controller report dates to 0.4.2; keyboard and an 8BitDo controller worked for the reporter. The runtime opens SDL gamepads, but no current Steam Controller reproduction is available. Next: test through Steam Input's standard gamepad mapping and capture the SDL device/button log before adding controller-specific code.

### Audit record

- Source paths inspected for the candidate fixes: [runtime/main.c](../runtime/main.c), [launcher/Builder.cs](../launcher/Builder.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), [runtime/romfs.c](../runtime/romfs.c), [runtime/data_patch.c](../runtime/data_patch.c), [runtime/input.c](../runtime/input.c), [runtime/gfx_present.c](../runtime/gfx_present.c), and [runtime/resolution.c](../runtime/resolution.c). The roadmap already records experimental ultrawide status.
- Changed files: [docs/progress.md](progress.md) only. No runtime or launcher fix was attempted in this triage, and no game files or keys were accessed.
- Verification: issue bodies/comments and the relevant source paths were reviewed; Git history confirms `8a305bc` reverts the `TOTK_DYN_DELTA` default-on change from `e3158a0`. The supplied FSR 3 log/screenshots and matching Windows Application Error/WER metadata were inspected. The records contain no faulting module or actionable stack, so the failing call remains unknown. No tests were run because this change records investigation findings only.
- Recommended next order: (1) keep FSR 3 disabled and obtain the exact runtime build plus a symbolized stack or a diagnostic build for #75; (2) fix and test Windows path overrides for #62; (3) obtain current diagnostics for #84, #57, #72, and #3; (4) confirm the #76/#67 revert with reporters; (5) scope and test the overlay `.blua` candidate for #63; then prioritize feature requests with the maintainer.

## Integrating FSR 3.1.4 upscaling (2026-12-01)

- Added the AMD FidelityFX SDK v1.1.4 source snapshot and generated Vulkan shader headers, pinned to `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`. The opt-in FSR 3.1.4 temporal upscaler is connected to the existing resolve/presentation path; FSR 2.2.1 remains the fallback if FSR 3 setup or dispatch fails. The in-game menu exposes the test setting and states that frame generation is not included yet.
- Resolved the FSR 2/FSR 3 Vulkan-backend symbol collisions by making FSR 2's internal backend helpers translation-unit-local and giving its device/command-list adapter functions FSR 2-specific names. Replaced the FSR 3 assertion formatter's `sprintf_s` calls with bounded `snprintf` calls to avoid a second set of duplicate MinGW secure-CRT definitions.
- Changed files: `runtime/vk_fsr3.h`, `runtime/vk_fsr3.cpp`, `runtime/vk_taa.c`, `runtime/vk_device.c`, `runtime/cfg.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.h`, `runtime/ui_text.c`, `runtime/vk_fsr2.cpp`, `runtime/third_party/fsr2/vk/ffx_fsr2_vk.h`, `runtime/third_party/fsr2/vk/ffx_fsr2_vk.cpp`, `runtime/third_party/fsr3/`, `tools/build_game.py`, `THIRD_PARTY_NOTICES.md`, `docs/roadmap.md`, and `docs/progress.md`.
- Verification: all 14 FSR 2/FSR 3 integration and SDK translation units compiled with the available Clang/MinGW toolchain. A combined LLD DLL link probe passed without duplicate-symbol errors; unresolved application, Vulkan and C-runtime symbols were explicitly allowed because this probe omits the full game/runtime link inputs, so it is not a successful production link. A broader runtime-library build using synthetic non-game metadata stopped when `runtime/boot.c` required the generated `layout.h`; no real ExeFS or generated game files were used. `python tools/check_content.py` and `git diff --check` passed.
- Limitations: no complete Windows or Linux game build, runtime link, or Steam Deck gameplay test has succeeded yet. The FSR 3 path still lacks Linux frame-interpolation presentation, pacing and synchronization; frame generation is not implemented. No game files were accessed.
- Next: run the actual Linux runtime build and resolve any remaining compile/link issues; then test FSR 3 upscaling on Steam Deck before starting portable frame-interpolation presentation work.

## Checking FSR 3.1.4 shader-generation tools (2026-12-01)

- With the maintainer's approval, downloaded AMD's official FidelityFX SDK v1.1.4 minimal package (470,858,939 bytes) and inspected its ZIP directory. It contains the shader-compiler source and a prebuilt GLSL compiler, but no prebuilt `ffx_sc.exe` and no generated FSR 3 shader-permutation headers.
- The elevated ATL install log ended with a generic channel-sync/installer error, but the component is present: `atlcomcli.h` exists under the Visual Studio 18 MSVC 14.52.37025 ATL include directory, and `vswhere` reports `Microsoft.VisualStudio.Component.VC.ATL`. Do not repeat the install unless that verification changes.
- Built AMD's `FidelityFX_SC.exe` successfully with Visual Studio 18, CMake 3.30.5 and Ninja. The upstream compiler emitted conversion/deprecation warnings but linked successfully. Local CMake path adjustments were used only inside the ignored AMD reference checkout and have been restored.
- Generated the Vulkan shader headers for all 10 FSR 3.1.4 upscaler passes and 11 frame-interpolation passes, including wave32, wave64, 16-bit and wave64/16-bit variants. The 84 compiler invocations produced 84 permutation headers and 308 total `.h` files (23,264,662 bytes); every quoted header include resolved. At the time of this entry, outputs remained in the ignored `refs/FidelityFX-SDK-v1.1.4/build-ffx-sc-ninja3/generated-fsr3-vk-complete/` directory for integration. These are AMD SDK shader assets, not game-derived generated code, so do not add the repository's `GENERATED_MARKER`.
- No runtime, launcher, or third-party source files changed; no game files were accessed. FSR 3 is not integrated or gameplay-tested.
- Next: vendor only the required MIT-licensed FSR 3.1.4 upscaler/frame-interpolation sources and generated headers, retain FSR 2.2.1 as a fallback, and implement a Linux-portable presentation/pacing path before Steam Deck frame-generation testing.

## Selecting the Steam Deck FSR implementation (2026-12-01)

- The Steam Deck's RDNA 2 Vulkan GPU is a better first target for source-available AMD FSR 3 than the current FSR SDK 2.4 signed-runtime path. AMD's FidelityFX SDK v1.1.4 tag (`c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`) contains MIT-licensed FSR 3.1.4 upscaling and analytical frame-interpolation sources with Vulkan support. FSR 3.1.5 belongs to the later SDK 2.0 line; do not treat it as the v1.1.4 source snapshot.
- PokiNative requests Vulkan 1.3, so its API baseline is sufficient for the upstream Vulkan backend. This is a hardware/API compatibility target, not a confirmed Steam Deck gameplay result; Linux runtime and visual quality still require maintainer testing.
- The upstream Vulkan frame-interpolation swapchain implementation is not Linux-ready as-is: it includes `Windows.h` and uses Win32 threads, events, and timing. Steam Deck frame generation therefore needs a portable presentation/pacing integration, not just enabling the AMD effect. Keep the existing FSR 2.2.1 path available until the new upscaler is verified.
- Changed files: [docs/progress.md](progress.md).
- Verification: checked AMD's official FSR 3 documentation and the v1.1.4 source tag/license, inspected the Vulkan upscaler and frame-interpolation sources, and confirmed the runtime's Vulkan 1.3 requirement. No runtime code or shader files changed; no game files were accessed.
- Next: vendor only the required MIT-licensed FSR 3.1.4 sources and generated Vulkan shaders, integrate the upscaler while retaining FSR 2 as fallback, then port the frame-interpolation presentation/pacing path for native Linux and validate it on Steam Deck gameplay.

## Defaulting Linux audio to SDL's pulseaudio driver (2026-12-02)

- Root cause of the silent game on Bazzite (issue #3), from the tester's verbose log and `wpctl` captures: the game produced real audio and handed it to SDL's pipewire driver at full rate (the `audio census: audout` lines showed 240k frames per 5 s with music-level samples, the SDL mixer callback consumed its stream in real time), PipeWire listed the game's stream as active and routed to the correct `ALC294 Analog` ports of the default sink, yet nothing was audible. `--probe-audio` proved the same binary, the same bundled SDL 3.4.20, the same driver selection and the same default device can reach the speakers. Setting `audio_driver = pulseaudio` in `pokinative.ini` made the sound appear (tester's report, 2026-12-01): SDL's pulseaudio path (the `pipewire-pulse` compatibility layer) works where SDL's native pipewire driver stays silent on that machine's PipeWire 1.6.11. The audren renderer being idle is the game's normal behaviour there (one RequestUpdate, no census line, mixer level rms 0) - the game's sound flows through the AudioOut path on this scene.
- `TOTK_AUDIO_DRIVER` now defaults to `pulseaudio` on Linux ([runtime/cfg.c](../runtime/cfg.c), the table row is platform-conditional like the scheduling block above it; Windows keeps no default). `pipewire` restores SDL's own pick, `alsa` addresses the hardware directly. The audio init ([runtime/audio_mixer.c](../runtime/audio_mixer.c)) retries with SDL's own choice when the configured driver cannot start, and logs that fallback - a forced driver that the session cannot serve no longer ends in silence.
- More audio logging for the next "no sound" report: the audout stream logs its resolved device, format and period at open; a failed `SDL_PutAudioStreamData` is logged (the return was ignored before) ([runtime/ov_offline.c](../ov_offline.c)); renderer Start/Stop transitions and `SetAudioDeviceOutputVolume` changes are logged ([runtime/audren.c](../audren.c), [runtime/audio_mixer.c](../runtime/audio_mixer.c)).
- Changed files: [runtime/cfg.c](../runtime/cfg.c), [runtime/cfg_probe.c](../runtime/cfg_probe.c), [runtime/audio_mixer.c](../runtime/audio_mixer.c), [runtime/audren.c](../runtime/audren.c), [runtime/ov_offline.c](../ov_offline.c), [docs/launcher-linux.md](launcher-linux.md), and [docs/progress.md](progress.md).
- Verification: the game target rebuilds and links (clang, 527 objects, 0 hash-mismatch rebuilds on the second pass); `--selftest` passes (0 failures); `--probe-cfg` fails only its documented read-only-ini container artifact (2026-11-29 entry) and asserts the new Linux default; `--probe-settings` resolves `TOTK_AUDIO_DRIVER ... pulseaudio`; `--probe-audio` in the container shows the new default in action - it tries `pulseaudio`, logs `failed (Could not setup connection to PulseAudio): trying SDL's own choice`, falls back and reports the ALSA driver; a forced `TOTK_AUDIO_DRIVER=pulseaudio` takes the same logged fallback path. `python3 tools/check_content.py` and `git diff --check` pass; `tests/test_build_game_metadata.py` and `tests/test_launcher_version.py` pass. No compiler diagnostics in the changed files.
- Limitations: the container has no sound server, so the audible end-to-end check (SDL pulseaudio driver actually producing sound through pipewire-pulse) needs the tester's Bazzite machine or the maintainer's planned Bazzite test rig. The Steam Deck now also defaults to `pulseaudio` - SteamOS ships `pipewire-pulse`, and SDL's own-choice fallback covers a session without it, but a Deck gameplay check is still wanted. SDL's pipewire driver itself is not fixed (that is upstream SDL's code); this change only routes around it by default. After the rebase onto testing, the Linux link of the whole game target is blocked by testing's own vendored FSR 3 sources (62 errors such as `_countof`/`wcscmp` in `ffx_fsr3upscaler.cpp`), reproduced on pristine `upstream/testing` without this change; this PR's five runtime files compile with zero diagnostics on the rebased base, and the link plus `--selftest` verification above ran on the same file contents before the rebase.
- Next: post the test build, let the Bazzite testers confirm sound without touching the ini; optionally file the upstream SDL report with the two-stream repro.

## Downloading official NVIDIA DLSS Frame Generation files (2026-12-01)

- Replaced the Windows Settings button that asked players to browse for Streamline DLLs with **Download NVIDIA FG files**. Before any download, the launcher opens the pinned NVIDIA license links and requires an explicit checkbox accepting the terms and confirming legal age or guardian consent. The existing DLSS download has the same acceptance step.
- The installer downloads NVIDIA Streamline SDK 2.14.16 and DLSS 310.9.16 only on request, directly from NVIDIA. It pins the Streamline archive at 276,016,170 bytes and SHA-256 `32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b`; it also pins sizes and SHA-256 hashes for each of the six DLLs the runtime loads, the Streamline/NGX/Reflex license texts, and the optional DLSS DLL and license. It extracts only those files, verifies staged copies, retains license texts beside `pokinative.exe`, and removes the temporary archive. The first download is about 320 MiB. No NVIDIA binaries are in the source tree or launcher payload.
- Existing non-matching Streamline files are preserved and reported instead of overwritten. A newer `nvngx_dlss.dll` is preserved; an absent or older one may be installed/replaced by the pinned NVIDIA version.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher/NvidiaLicenseDialog.cs](../launcher/NvidiaLicenseDialog.cs), [launcher/NvidiaRuntimeInstaller.cs](../launcher/NvidiaRuntimeInstaller.cs), [tools/check_launcher.py](../tools/check_launcher.py), [docs/launcher.md](launcher.md), and [docs/progress.md](progress.md).
- Verification: the official Streamline release metadata and downloaded archive SHA-256 matched; hashes and sizes for every selected archive entry, the DLSS runtime and its license were checked against the pinned values, and all four license URLs returned HTTP 200. The Windows launcher build succeeded with 0 warnings/errors; `python tools/check_launcher.py` and `python tools/check_content.py` passed. A standalone test launcher was built at `C:\Users\Admin\Downloads\PokiNative-DLSS-FG-test` (version 0.4.6.9, 59.3 MiB); its SHA-256 sidecar matched, and its Settings design-check launch exited 0. `python tools/check_launcher.py --payload` passed its earlier payload assertions, then stopped at the cleanup test's expected guard because a `pokinative.exe` process was active; no process was terminated. Building the translator prerequisite emitted one Ryujinx NativeAOT trim warning and a missing-package-readme warning; both prerequisite builds and the final launcher build succeeded. No user game files were accessed and no NVIDIA DLLs were installed by this verification.
- Limitations / next step: frame generation has not yet been tested in gameplay. On the maintainer's Windows PC, test the license refusal and acceptance paths, complete the first-time download, then try DLSS Frame Generation with a supported NVIDIA RTX GPU, HAGS enabled, and V-Sync off. The download requires about 320 MiB of network data.

## Adding Windows build-file cleanup (2026-12-01)

- Added **Setup > Clean setup files** to the Windows launcher. After confirmation, it removes generated C, intermediate objects, build metadata, temporary extraction directories, the embeddable Python copy, unpacked source trees (`recomp/`, `runtime/`, `tools/`, `docs/`) and the unpacked compiler/toolchain. It preserves `pokinative.exe`, `build/xlate/totk_xlate.exe`, runtime libraries, RomFS and extracted game data, settings, saves, shader caches, and setup state.
- The cleanup refuses filesystem roots, the user's profile directory, symbolic-link installation folders, Git checkouts, active `pokinative.exe` processes, and installations with no built executable. Every cleanup path is resolved and checked against the installation root before deletion. A later Rebuild or Repair starts from the launcher payload and restores build files, but the first rebuild will take longer.
- Changed files: [launcher/Builder.cs](../launcher/Builder.cs), [launcher/MainForm.cs](../launcher/MainForm.cs), and [docs/launcher.md](launcher.md).
- Verification: the Windows launcher builds with 0 warnings and 0 errors. `python tools/check_launcher.py` passes all static checks. The payload harness's synthetic Windows cleanup assertions pass: it removes generated C, intermediates, tools and Python, and preserves the executable, shader cache, settings, setup state and saves. `python tools/check_content.py` passes. A full disposable-install cleanup/rebuild and live game launch remain pending.
- Next: test cleanup on a disposable Windows installation, confirm a rebuild restores the removed sources/toolchain and launches with saved settings, then run `python tools/check_content.py --staged` and `git diff --check`.

## Adding native NUP package setup (2026-11-30)

- Added `tools/nup.py` to read RecompLauncher NUP tables, select a Scarlet or Violet title, extract ExeFS and DLC trees, and pack the selected RomFS into the flat image plus index that the existing runtime consumes. The reader bounds-checks metadata and paths, verifies each file's SHA-256 and declared decompressed size, limits decompression to that size, and does not copy game bytes into the repository.
- Updated setup validation and both native launchers to accept `.nup`; a NUP supplies the selected game title and update, so the separate update must be empty. NUP and NSP setups require the user's firmware folder for shared system fonts; XCI continues to source fonts from the cartridge image. `prod.keys` remains required. NUP DLC is extracted alongside any selected standalone DLC NSPs, and duplicate NUP/NSP DLC indices are rejected.
- RecompLauncher remains deliberately XCI-only with a required update and optional DLC. Its published input schema says it has no firmware input support and folder inputs are for game copies, not firmware, so the manifest does not offer a NUP/NSP path that cannot supply the system fonts. The update/key/DLC placeholders remain in the single-argument `--option={input:id}` form.
- Changed files: `tools/nup.py`; `tools/setup_build.py`; `tools/extract.py`; `tools/extract_romfs.py`; `tools/extract_dlc.py`; `launcher/Program.cs`; `launcher/Builder.cs`; `launcher/MainForm.cs`; `launcher-linux/Program.cs`; `launcher-linux/Services.cs`; `launcher-linux/MainWindow.cs`; `recomplauncher.json`; `config.example.toml`; `docs/setup-windows.en.md`; `docs/launcher-linux.md`; `tests/test_nup.py`; and `tests/test_setup_nup.py`.
- Verification: `python3 tests/test_nup.py` and `python3 tests/test_setup_nup.py` pass on synthetic packages, including raw-file SHA-256 checks and a regression check for XCI + update. Python AST syntax checks, `tools/setup_build.py --help`, RecompLauncher manifest JSON/input assertions, `python3 tools/check_content.py`, and `git diff --check` pass. The Linux launcher builds with 0 warnings/errors and its `--self-check` passes all 36 checks. The Windows launcher cross-build passes with `-p:EnableWindowsTargeting=true`, also with 0 warnings/errors. No real NUP, game files, keys, or firmware were used.
- Limitations: a compressed synthetic fixture is included but skipped on this host's Python 3.9.6; compression uses the project's Python 3.14 `compression.zstd` API. Tests use synthetic package metadata and do not verify a real package's title version. No full NUP setup, graphics build, or game launch has been verified.
- Next: on the maintainer's Windows PC, run the synthetic NUP tests with Python 3.14, then test a personally dumped NUP plus firmware and keys through PokiNative's native Setup; confirm shared fonts, RomFS, DLC, and a game launch. Verify RecompLauncher setup still accepts an XCI + update and does not advertise NUP.

## Adding optional Linux build-file cleanup and reviewing Deck build time (2026-11-30)

- Added **Setup > Clean setup files** to the Linux launcher. It asks for confirmation before removing only rebuild-time data: `generated/`, `build/lift/`, `build/xlate/`, `build/zig-cache/`, `build/game/obj/` and build metadata, temporary extraction directories, unpacked source trees (`recomp/`, `runtime/`, `tools/`, `docs/`) and the unpacked `toolchain/`. It preserves `launcher-linux/` and refuses to clean any Git checkout.
- The cleanup preserves `build/game/pokinative`, runtime libraries and `romfs-index.bin`, shader and pipeline caches, `pokinative.ini`, `build/profile` saves, `game/extracted/update/exefs`, `game/romfs`, optional DLC and shared fonts, logs, setup state, and launcher files. `tools/setup_build.py` now declares `generated/layout.json` as the lift step's output, so a later repair notices that cleanup removed it and regenerates before building.
- The confirmation explains that the installed launcher package contains the rebuild tools: if it remains available, restoring build files works offline. Internet is only needed if the user must download the launcher again. This corrects the earlier assumption that cleanup necessarily makes rebuilds require Internet.
- Build-time investigation: generation already uses multiple worker processes, capped by detected CPUs and available RAM (80% budget at 1.5 GiB per worker); generated C compiles with Ninja, and the final build also caps parallel jobs by CPU count and RAM. The documented lift stage alone can take 10–40 minutes. There is no safe, verified worker-count adjustment for Steam Deck without a Deck benchmark; reducing optimization flags could shorten compilation but risks slower game runtime and is not being done. Capture per-stage timings on a Deck before selecting a first-build speed optimization.
- Verification: `dotnet run --project launcher-linux/PokiNativeLauncher.Linux.csproj -- --self-check` built the launcher and passed all 36 checks, including synthetic cleanup assertions for removed build files, preserved launcher/runtime/save data, and refusal to clean filesystem roots or Git checkouts. Python AST syntax parsing, `python3 tools/check_content.py`, and `git diff --check` passed. No Steam Deck or live cleanup run was available. Next: test **Clean setup files** on a disposable install; confirm the game launches, saves/settings remain, and a repair plan includes `lift` and `build`.

## Instruments for the texture path and the render thread (2026-12-02)

- The 60-frame perf line reports the size of the largest single texture upload since the last summary next to the upload counts - the number that says whether a hitch is one huge texture or many small ones. The Steam Deck captures put the median at 0.3-0.7 MiB, the 95th percentile at 4 MiB, the maximum at 48 MiB; every wave that carried a single 20-48 MiB upload produced a texture hitch of 51-104 ms, waves of many small uploads were absorbed without a slow frame.
- `TOTK_TEX_UNPACK_THREADS` (default 0 = off) spreads one upload's per-region unpacking - the deswizzle, the ASTC decode, the RGB expansion - over a pool of up to 8 workers, the caller taking part; `TOTK_TEX_UNPACK_CHECK=1` compares the pooled result with the serial one region by region. `pokinative.exe --probe-texup` exercises the pool without the game (three synthesized storages, 22 regions, serial and pooled agree byte-for-byte). An A/B on the Deck (4 threads, a same-scene capture each way) moved nothing: the texture path is not a systemic cost there, texture% stayed at 0% in nearly every window - the pool ships off by default and waits for a machine where the deswizzle weighs more.
- With `TOTK_TRACE=host` every host-function call is timed into a per-slot total; the exit report ranks the host functions by time instead of calls, and the 60-frame line prints the window's host-fn total. The report now also prints when the game window closes (it used to fire only at the nvn boot event, so normal runs never showed it).
- With `TOTK_TRACE=sched` the presenting thread's guest pc is sampled about 50 times a second into a histogram (blocked waits not counted), reported at exit as the hottest addresses; every frame clears a second histogram, and a frame of 150 ms or more reports what the thread ran during it; the sampler also walks the other guest threads, and the exit report gains an all-threads section. The captures say: the presenting thread does not execute during the long frames - it parks in the acquire's pacing wait (up to 98.9% of its samples; the port mirrors the Switch's vblank rhythm, `TOTK_ACQUIRE_AHEAD` defaults to 0) or behind submit backpressure when the replay thread lags - and the stall work runs on the game's main thread, the 3.8 s battle-entry stalls being the game's own synchronous archive loading (fs reads average 0.9 ms; the cost is the game's loading logic, not the port's).
- Verification: full build and link, `--selftest` 0 failures, `check_content.py` OK for every commit; `--probe-cfg`, `--probe-settings`, `--probe-nvn` (814 checks), `--probe-nvn-tex` (133 cases) pass; `--probe-texup` proves the pool. Seven Steam Deck captures back the numbers; one capture ran without the host trace to rule out measurement overhead.
- Next: the all-threads report points the remaining shared cost at host-call volume; what to do about that is a separate piece of work.

## Audio diagnostics: the driver, the playback devices, and a tone you can hear (2026-11-30)

- The mixer now logs what the audio backend is the moment it starts: the SDL audio driver in use (SDL picks one silently - pipewire, pulseaudio, alsa, else the dummy driver, which opens without complaint and produces silence) and every playback device the session exposes ([runtime/audio_mixer.c](../runtime/audio_mixer.c)). An empty device list is the signature of a session that exposes nothing (sandbox, no running pipewire, wrong socket) - until now that case ended in "no output device" with no hint why.
- New setting `TOTK_AUDIO_DRIVER` (restart, default empty = SDL's own choice): forces the SDL audio driver before SDL starts, like `SDL_AUDIODRIVER`. A user whose default driver misbehaves can try `pipewire`, `pulseaudio` or `alsa` from the ini or the environment.
- New `pokinative.exe --probe-audio` ([runtime/audio_mixer.c](../runtime/audio_mixer.c)), for a "no sound" report without the game: it starts with the host lines and the settings dump, then names the audio driver, every playback device with its format, and finally plays a 1 s 440 Hz tone on the default device - the reporter can say whether they heard it, which separates "the game's mixing is broken" from "the session's default device is mute or routed elsewhere".
- Verification: the game target rebuilds and links (clang); `--selftest` passes (0 failures); `--probe-settings` lists the new row. The probe was exercised in the container: without audio libraries it names the missing `libasound.so.2`; with them installed it reports driver `alsa`, the visible device with its format, and a precise open failure (the container has no sound hardware); forced `pulseaudio` reports its connection failure; forced `dummy` plays the tone end to end and exits 0. Not run here: a real desktop session (no sound hardware in this container) - that is the point of the tone.

## The start-up log names the host and the chosen GPU's driver (2026-11-30)

- The log now opens with the machine the game runs on: `sys: OS: ...`, `sys: CPU: <brand>, N logical processors`, `sys: RAM: X.X GB, Y.Y GB in use` - the host lines of the "Copy system info" dialog, written once per run by `sysinfo_log_host` ([runtime/sysinfo.c](../runtime/sysinfo.c)), called from `cfg_init` right after the ini is read. The GPU and its driver join where they are known: the "vk: using gpu" line gained a driver line with the driver's name, extra info and version when the driver reports them (core since Vulkan 1.2) ([runtime/vk_device.c](../runtime/vk_device.c)).
- Together with the settings dump of this morning, every bug-report log now carries its own context: the machine, the values that do not come from the defaults table (ini, environment, device profile), and the GPU with its driver - no "Copy system info" needed to read a log.
- Verification: the game target rebuilds and links (clang); `--selftest` passes (0 failures); the probe run shows the three `sys:` lines followed by the settings dump, and `--probe-vkexec` shows the new driver line for the chosen device (`vk: driver llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2), version 0x06402008` in the container).

## Log the settings that do not come from the defaults table at start-up (2026-11-30)

- `cfg_init` now prints one line per known key whose value does not simply come from the defaults table: what `pokinative.ini` sets (`cfg: RUN_AHEAD = 0 (pokinative.ini)`), what the environment overrides (`(environment)`), and what the Steam Deck profile contributes (`(Steam Deck profile)`). Keys at their table defaults stay silent, so a normal boot adds a handful of lines ([runtime/cfg.c](../runtime/cfg.c)).
- Why: a stale `pokinative.ini` can hold an old default that silently beats a new one - a player-set `run_ahead = 0` kept the run-ahead off through a whole tuning session (five runs to diagnose; only the environment override revealed it). Such a value now shows up in every log at start-up, where the on-demand `--probe-settings` prints the full table only when somebody runs it.
- Verification: the game target rebuilds and links (clang); `--selftest` passes (0 failures); `--probe-cfg` shows the 25 keys of the container's `pokinative.ini` and, with `TOTK_DEVICE_PROFILE=deck`, the profile's non-default contribution (`RENDER_SCALE = game (Steam Deck profile)`) and `DEVICE_PROFILE = deck (environment)`; the probe's one failing check stays the read-only-file artifact of a root container (the entry of 2026-11-29 has the details).

## The menu shows the resolution in use, and the launchers read the game's resolved settings (2026-11-30)

- The F1 menu's output-resolution row showed a value the list does not know as a raw string and jumped to the first entry on the first press (the Steam Deck profile sets 1280x800, which the fixed list lacked). The row now inserts the current value where its area puts it, the window-size row's own pattern, so every value the game can run at is reachable with the controller ([runtime/ui/menu.cpp](../runtime/ui/menu.cpp)). While the running scene still has the size that `res_init` read at start, the row shows "in use: W × H" under it, the Presentation row's existing note (a changed resolution applies after a restart).
- New `pokinative.exe --probe-settings` ([runtime/cfg_probe.c](../runtime/cfg_probe.c)): every known setting as this machine resolves it - environment, pokinative.ini, the device profile, else the table's default - one line per key with its source, its allowed values and whether it is live or needs a restart. Needs no game files. This settles the three sources of truth (the game, the launcher, the F1 menu): the launchers can show the value the game will really use instead of their own fallback.
- Both launchers run the probe once per built exe (cached) and re-select the rows whose value the game takes from the device profile or its own table - on a Deck, the FPS limit shows 40 and the window size 1280x800 without the player writing them. Values the player set (ini or environment) stay as they are; a build without the probe keeps the old fallbacks ([launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs)).
- Verification: the game target builds and links (clang); `--selftest` passes (0 failures); `--probe-cfg` agrees with every default this touches (its one failing check is the read-only-ini save test, a root artifact of this container - the entry of 2026-11-29 has the details); `--probe-settings` was run on this machine with and without `TOTK_DEVICE_PROFILE=deck` and resolves the profile's values as documented; `python tools/check_content.py` and every check of `tools/check_launcher.py` pass; the Linux launcher's `--self-check` passes (32) and both launchers compile (0 errors, 0 warnings). Not run here: the menu and the launchers' settings pages on a real Deck (no display), and the probe's output against a build older than this change.
- Next: a look at the F1 menu's resolution row on the Deck (the inserted entry and the note), then the launcher's Settings page on the Deck showing 40 / 1280x800 for a fresh install without a pokinative.ini.

## The async replay defaults to Windows only, and a stream check measures how alike submissions are (2026-11-29)

- The issue #37 replay-stall reports are a Windows pattern: the game thread records the frame inline (92.9 ms replay frames) and the replay thread overlaps that work with the game, so `REPLAY_ASYNC` pays off there. The Steam Deck A/B from the run-ahead branch measured the opposite trade: the mean gained about 1 fps while the 1% low fell from 23.8 to 12.8 fps, with 409 frames spread over 50 ms (submissions piling up behind the fence). `REPLAY_ASYNC` therefore defaults to 1 on Windows and 0 on the other platforms ([runtime/cfg.c](../runtime/cfg.c)); the runtime reads the same default ([runtime/vk_backend.c](../runtime/vk_backend.c)), and the F1 menu's advanced toggle and the `TOTK_REPLAY_ASYNC` key keep it available everywhere.
- This is written against the site-gated run-ahead this branch already ships: with submissions held back at the pacing call site, an asynchronous replay also widens the window in which the game runs ahead of the GPU, and the Deck numbers above were measured with run-ahead at its default - the two interact, which is why the split is per platform instead of a global flip. A same-scene Deck A/B of this branch (async replay on and off, run-ahead at 2) is what would confirm the 0 for the Deck; a Windows `TOTK_TRACE=perf` A/B is what would confirm the 1 for Windows.
- New diagnostic `TOTK_STREAM_CHECK=1` (off by default): every 10 s it reports how similar a submission's op stream is to the one the previous submission of the same flight slot recorded - exact (op kinds, sizes and payload words, with call and jump targets excluded), data (like exact, but an UpdateUniformBuffer's inline data words are skipped: what a replay-from-cache with `TOTK_UBO_SNAPSHOT=1` could reuse) and struct (op kinds and sizes only) ([runtime/vk_exec.c](../runtime/vk_exec.c)). On the Steam Deck (heavy scene) all three stayed at 0.0% in every window at 20k-69k ops per submission: TotK rebuilds its op stream structurally every frame, so a command-buffer cache has nothing to hit. The check settles that cheaply before any replay-from-cache work starts.
- Verification: `python3 tools/check_content.py --staged` for both changes, and the whole game target builds and links in a Linux container with the game's own build file (clang); `--selftest` passes (0 failures) and `--probe-cfg` agrees with every default this touches (run-ahead still two submissions). Its one failing check is the read-only-ini save test - the container runs as root and root ignores permission bits, so a chmod read-only file stays writable; that is an artifact of the container, not of the change. Not run here: the Deck and Windows A/Bs above (no Deck or Windows machine in this container), and no visual check - both changes are defaults and a diagnostic, no rendering path is touched.

## Starting the Apple Silicon macOS prototype (2026-11-28)

- Used the [MacNativeGames Pokémon Violet README](https://github.com/ly05010419/MacNativeGames/blob/main/games/pokesv/README.md) as a reference. It reports a native M3 Pro/macOS 27 port using a custom Metal 4 runtime; this project uses Vulkan, so that README is a workflow and compatibility reference, not a drop-in game backend. No game files or third-party game bytes were used.
- The available development host is Apple Silicon (`arm64`, macOS 26.7.3, Apple Clang 21). The .NET SDK is present, but Ninja and Vulkan headers/MoltenVK are not. No complete game build was possible.
- Added Mach-O host-function sections: `HOST_OVERRIDE` and `HOST_OBSERVER` now emit `__DATA,totk_*` entries on macOS, and `hostfn.c` discovers them through `getsectiondata`. Windows PE/COFF and ELF section handling remain on their existing paths; missing sections now return empty results safely.
- Added ARM64 baseline handling to the build CPU selection and startup CPU self-check, so Apple ARM builds do not inherit x86-64-v3 compiler flags or call the x86-only `__builtin_cpu_init`. Added focused CPU-selection coverage.
- Made the generated-code SIMD C layer compile on ARM64 by using the host floating-point environment for guest directed-rounding slow paths and enabling the compiler's native FMA lowering. Added an Apple ARM test that executes upward, downward and toward-zero cases with the same compiler flags as the build.
- Replaced the recorder's direct x86 pause intrinsic with the platform spin hint; Apple ARM uses its `yield` instruction. Kept the movie interleave SIMD fast path on x86 and its scalar fallback on ARM.
- Changed files: [runtime/host.h](../runtime/host.h), [runtime/hostfn.c](../runtime/hostfn.c), [runtime/main.c](../runtime/main.c), [runtime/simd.h](../runtime/simd.h), [runtime/platform/platform.h](../runtime/platform/platform.h), [runtime/vk_rec.c](../runtime/vk_rec.c), [runtime/ov_movie.c](../runtime/ov_movie.c), [tools/cpu_march.py](../tools/cpu_march.py), [tools/lift.py](../tools/lift.py), [tools/build_game.py](../tools/build_game.py), [tests/test_cpu_march.py](../tests/test_cpu_march.py), and [tests/test_simd_arm64.py](../tests/test_simd_arm64.py).
- Verification: `python3 tests/test_simd_arm64.py` and `python3 tests/test_cpu_march.py` passed; Python compilation of the changed helpers/tests, Apple Clang syntax checks for `main.c`, `hostfn.c`, `nvn_api_core.c` and `simd.h`, `python3 tools/check_content.py`, and `git diff --check` passed. A linked Apple ARM64 probe using the actual `hostfn.c` found both a `HOST_OVERRIDE` and a `HOST_OBSERVER` in their Mach-O sections. No game build was run.
- Remaining blockers: the runtime still has only Windows/Linux host implementations; Linux contains x86 context handling and Linux-only userfaultfd/futex APIs. `kernel.c` also has x86 assembly for fibers and asynchronous preemption. [tools/build_game.py](../tools/build_game.py) still treats every non-Windows build as Linux, and this host has no Ninja or Vulkan/MoltenVK headers. A macOS memory/thread/fiber implementation and a distinct macOS toolchain/link path are required before the game can build. The first graphics route should be Vulkan through MoltenVK; the reference's native Metal 4 backend would be a separate renderer port.
- Next: implement and probe the macOS host platform (memory reservation/protection, threads, fibers and fault handling), then add an explicit macOS build/link target and MoltenVK dependency setup. Only after those pass should the launcher be packaged as a macOS app and the game be tested on Apple Silicon.

## Investigating Steam Deck city frame times (2026-11-28)

- Reviewed the performance logs attached to [#65](https://github.com/privacymatters42069-del/PokiNative/issues/65). The main capture varies substantially within one run: some 60-second windows are near 30 FPS or higher, while later city-scene windows fall from about 23 FPS to 17 FPS. The slow windows report roughly 900–950 render passes and 2,800–3,100 draws per frame. This points to a much heavier scene/workload, but the logs do not provide a controlled 0.4.6.7-versus-0.4.6.8 comparison.
- In the slowest samples, command replay takes about 35–43 ms and fence/present waits about 53–62 ms. These measurements overlap and must not be added together; the available log cannot isolate a single CPU or GPU bottleneck.
- The capture reports `1280x720` rendered images. The maintainer clarified that the minimum target is 720p handheld rendering upscaled to a 1080p image at a stable 30 FPS, with 60 FPS on Steam Deck as the goal. The earlier 800x450 suggestion was diagnostic only and is not an acceptable performance target. Keep the intended 720p/1080p configuration when measuring; F1's **Window size** and **Game resolution** are separate. The capture also reports SDL `x11` and Mesa `26.2.0-devel`; confirm Game Mode/Desktop Mode and keep the mode/driver consistent when comparing.
- The log shows the existing script-step hook changed 13 packed-script `1/30` values to `1/60` and routed Oodle decodes through the host. This path is unchanged since 0.4.6.7, and it runs while data is decoded rather than once per rendered frame, so it is only a candidate for targeted profiling—not evidence of a new 0.4.6.8 regression.
- The capture logs `replay command buffer split every 0 draws ... (off)`. Although [runtime/cfg.c](../runtime/cfg.c) and F1 define 64 as the default, [runtime/vk_exec.c](../runtime/vk_exec.c) was silently forcing it off whenever shadow memory was active and no explicit setting existed. Earlier town tests measured 41–47 FPS without splitting and 52–60 FPS with `SPLIT_DRAWS=64`; later `HOT_LATE_SUBS=1` / `RACE_SUBS=1` changes were recorded as removing the old foliage flicker. Removed the silent override so runtime now honors the configured default. Those results are not a Steam Deck benchmark.
- Read the maintainer's [#59 test-build comment](https://github.com/privacymatters42069-del/PokiNative/issues/59#issuecomment-7242528045) and Tommy's [preceding run-ahead report](https://github.com/privacymatters42069-del/PokiNative/issues/59#issuecomment-7242444068). Tommy reports that `RUN_AHEAD=2` raised heavy-area Deck performance from 21.5 to 40.3 FPS at 1280x720 with a 40 FPS cap, reduced fence waits from about 34 ms to 1 ms, and nearly eliminated frames over 50 ms; the heaviest stretches remained around 33 FPS and command-record-bound. This directly overlaps game CPU work with GPU execution and is more promising for the stated target than reducing render resolution. No related PR was found, so implemented a local version guarded to Violet's known per-frame wait rather than relaxing all NVN syncs.
- Added `RUN_AHEAD` with a default of 2 and F1 control from 0 to 3. Only the wait at `main+0xcd0eb0` uses the run-ahead window; all other sync waits still wait for their own fence. Added probe assertions for the exact callsite gate and window boundaries.
- The 0.4.6.8 changes reviewed here are primarily menu/configuration work; no general renderer regression was established. No build or controlled in-game A/B test was run.
- Changed files: [runtime/nvn_api_core.c](../runtime/nvn_api_core.c), [runtime/nvn_api.h](../runtime/nvn_api.h), [runtime/nvn_probe.c](../runtime/nvn_probe.c), [runtime/cfg.c](../runtime/cfg.c), [runtime/cfg_probe.c](../runtime/cfg_probe.c), [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui_text.c](../runtime/ui_text.c), [runtime/ui_text.h](../runtime/ui_text.h), [runtime/vk_exec.c](../runtime/vk_exec.c), and [docs/progress.md](./progress.md). `python3 tools/check_content.py`, `git diff --check`, and Clang syntax checks for `cfg.c`, `cfg_probe.c`, `ui_text.c`, and `nvn_probe.c` passed. `nvn_api_core.c` could not be syntax-checked on macOS because its existing host-function section attributes are ELF-specific; the Linux-target attempt lacked a C sysroot (`stdlib.h` missing). No native build or Steam Deck gameplay validation was possible here.
- Next: build on the maintainer's Windows/Linux setup and test on Steam Deck at the intended 720p render / 1080p output configuration in the same city scene. Confirm the log reports run-ahead at `main+0xcd0eb0` and 64-draw splits; compare 60-second mean FPS, 1% lows and fence waits, and check for foliage flicker, artifacts and input latency. Treat the community's reported 40 FPS test as a benchmark, not a guarantee of 60 FPS.

## Keeping the F1 footer visible and showing real build versions (2026-11-28)

- Rechecked the latest issue [#64](https://github.com/privacymatters42069-del/PokiNative/issues/64) screenshot: the full tabbed menu is present, but the bottom action buttons are clipped. The page-height reservation in [runtime/ui/menu.cpp](../runtime/ui/menu.cpp) now includes the tab-navigation hint line, so the settings rows scroll within the remaining height instead of pushing the footer below the window.
- Replaced the menu's display of the internal `rt_game_version` selector with a separate generated `rt_game_version_text` value (`4.0.0`). The internal selector remains `0`, which is required to avoid enabling legacy TotK version-specific runtime constants. [runtime/host.h](../runtime/host.h) declares the display string, and [tools/build_game.py](../tools/build_game.py) generates it.
- The game build version label previously showed `unknown` because this source tree has no root `VERSION` file. [tools/build_game.py](../tools/build_game.py) now prefers that file when present, then reads `<Version>` from the Windows launcher project, and labels an unversioned source tree `development`. Added [tests/test_build_game_metadata.py](../tests/test_build_game_metadata.py) for the version precedence, development fallback, and generated display metadata.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/host.h](../runtime/host.h), [runtime/ui_text.h](../runtime/ui_text.h), [tools/build_game.py](../tools/build_game.py), and [tests/test_build_game_metadata.py](../tests/test_build_game_metadata.py).
- Verification: all three focused metadata tests passed; Python syntax checks passed; `clang -std=gnu11 -fsyntax-only -Iruntime runtime/ui_text.c` passed; `python3 tools/check_content.py` and `git diff --check` passed. No native game build or in-game UI test was run, so the footer still needs confirmation at 1280×720 and on a high-DPI display.
- Next: push the change, run **Actions > Test build**, rebuild locally, and confirm the F1 header shows the launcher project version and game `4.0.0`, while the Continue/Quit buttons are fully visible and settings rows remain scrollable.

## Rebuilding the Windows game for Test build source revisions (2026-11-28)

- Issue [#64](https://github.com/privacymatters42069-del/PokiNative/issues/64) includes a screenshot of the old purple Controls-only menu. The current tabbed F1 code was already in the branch, but the Windows launcher's automatic rebuild check compared only the numeric launcher version. A Test build with a blank version override keeps that number unchanged, so an existing game build could be left running its older menu.
- Added the Test workflow's source commit as `PokiNativeSourceRevision` assembly metadata for both platforms. The Windows launcher compares `version+commit` in its local game-build marker; the Linux launcher stores the same revision after a successful build and automatically rebuilds on launch when the source commit changes. UI display, release-update comparisons, and RecompLauncher-ready markers remain numeric (with the separate `TEST` label unchanged). Release builds have no source-revision metadata and retain their prior numeric behavior.
- Updated both launcher build helpers to pass the source revision to MSBuild. The Test workflow passes `github.sha`; the reusable workflow defaults to no source revision for release builds.
- Verification: Windows launcher build succeeded with `LauncherBuildLabel=TEST` and a source revision; generated assembly metadata contained both values. An unlabeled Windows build succeeded without test metadata. The Linux launcher built with `TEST` and a source revision; its self-check passed all 32 checks, including source-revision metadata and missing/current marker handling. An unlabeled Linux build and self-check also passed with no test metadata. Ruby YAML/structure checks confirmed both platform paths and blank release defaults. The two launcher-version tests, `tools/check_content.py`, Python compilation of both build helpers, and `git diff --check` passed. No full AppImage packaging, game build, or GitHub Actions run was started; the maintainer still needs to confirm rebuild behavior and the tabs on real Windows and Linux installs.
- Next: push and run **Actions > Test build**. Open each platform's test launcher against an existing installation and confirm it rebuilds the game before F1 shows all five tabs. On Linux, ensure the original game file paths are still available in the launcher's saved setup; if not, the launcher opens Setup and requests them.

## Setting a per-run Test build launcher version (2026-11-28)

- Added the optional `launcher_version` input to [.github/workflows/test-build.yml](../.github/workflows/test-build.yml) and passed it to the shared [.github/workflows/build-launcher-artifacts.yml](../.github/workflows/build-launcher-artifacts.yml). The input accepts three or four numeric components (for example, `0.4.6.8`); blank keeps the committed project versions.
- The Test build now also passes a fixed `TEST` display label through the shared workflow. The Windows and Linux projects expose it as assembly metadata, and the launcher UI displays it beside the numeric version. The numeric assembly version remains unchanged, so update comparisons and install/build markers continue to use numeric versions. Release workflow calls leave the label blank.
- Added [tools/set_launcher_version.py](../tools/set_launcher_version.py) to validate the input and update the `<Version>` element in both launcher project files on each CI runner only. It prevalidates both project files before writing. The repository and release version remain unchanged, and the release workflow receives the blank default unless explicitly given an input.
- Added [tests/test_launcher_version.py](../tests/test_launcher_version.py) and run it in the shared validation job. The tests cover valid three- and four-part versions, invalid formats, duplicate project version tags, and updating both project files without changing unrelated content.
- Updated [README.md](../README.md) with the optional input and clarified that it only labels that run's Windows and Linux test artifacts.
- Verification: `python3 tests/test_launcher_version.py` passed (2 tests); `python3 tools/check_content.py` passed; Python compilation of the launcher build scripts passed; `git diff --check` passed; Ruby YAML parsing and structural checks confirmed the manual version input and test-label routing, with release calls defaulting to no label. Local .NET builds of both launcher projects succeeded with `LauncherBuildLabel=TEST`, and generated assembly metadata contains the label. The Linux launcher self-check passed all 29 checks, including the display-label check. The Windows UI and the actual GitHub Actions artifacts still need user-side confirmation.
- Next: push the `testing` branch, start **Actions > Test build**, enter a test version such as `0.4.6.8`, and confirm both downloaded launchers display `0.4.6.8 (TEST)`. A blank input should display the committed project version with `(TEST)`.

## Keeping the full F1 menu independent of INI settings (2026-11-28)

- Commit `5d00d83` changed the F1 default to the full settings menu, but its `rt_knob("MENU_LOCK", "0")` lookup could still honor an old `MENU_LOCK=1` value in `totk.ini`.
- Updated [runtime/ui/menu.cpp](../runtime/ui/menu.cpp) and [runtime/lua_mod.c](../runtime/lua_mod.c) to activate Controls-only mode only when `TOTK_MENU_LOCK` is explicitly present in the environment and set to `1`. A missing variable, or a stale INI value, now leaves the full menu enabled. The optional compatibility override remains available for test runs.
- Verification: `python3 tools/check_content.py` and `git diff --check` passed. A Clang syntax check of `lua_mod.c` was blocked because `runtime/ui/menu.h` includes unavailable Vulkan headers. No game build or UI test was run.
- Next: the just-built test artifact is from before this environment-only guard. Try it as planned; if it shows all tabs, the default is working. If it still shows only Controls, push this guard and the pending tab-hint changes, run **Actions > Test build**, and rebuild the game locally. No user INI changes should be required.

## Making F1 tab navigation visible (2026-11-28)

- Added a line below the full F1 menu's tab bar showing the selected tab and the navigation keys: `Q / E` or controller `L1 / R1`. The tab labels remain directly selectable.
- The Controls-only compatibility screen now identifies itself as `Controls only (MENU_LOCK=1)` in its header. This mode intentionally has no settings tabs; removing that override or setting `MENU_LOCK=0` opens the full menu.
- Added the status text in English and Russian in [runtime/ui_text.c](../runtime/ui_text.c) and [runtime/ui_text.h](../runtime/ui_text.h), rendered it from [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), and documented both modes in [docs/setup-windows.en.md](./setup-windows.en.md).
- Verification: `clang -std=gnu11 -fsyntax-only -Iruntime runtime/ui_text.c`, `python3 tools/check_content.py`, and `git diff --check` passed. The menu C++ could not be syntax-checked because Vulkan headers are unavailable, and no game build or UI test was run. The base full-menu change and Test build workflow were committed and pushed in `5d00d83`; the tab-hint change remains uncommitted.
- Next: after pushing the pending tab hint and environment-only lock guard, run **Actions > Test build**, download the Windows launcher artifact, and rebuild the game locally. Confirm the full menu shows the selected-tab/key hint.

## Adding a manual Test build workflow (2026-11-28)

- Added [.github/workflows/test-build.yml](../.github/workflows/test-build.yml), a manual `workflow_dispatch` named **Test build**. It builds on the branch selected when the workflow is started, runs the existing validation, and publishes two downloadable Actions artifacts: `launcher-windows` and `launcher-linux`.
- Extracted the validation, Windows launcher, and Linux AppImage jobs from [.github/workflows/build-launchers.yml](../.github/workflows/build-launchers.yml) into the reusable [.github/workflows/build-launcher-artifacts.yml](../.github/workflows/build-launcher-artifacts.yml). The release workflow calls the same jobs, so the two platforms use one build definition rather than diverging copies.
- Preserved tag-triggered draft releases. The release job now requires a tag-push event, so manual dispatches produce artifacts only, even if a tag is selected.
- Updated [README.md](../README.md) with the Actions path and clarified that these artifacts are launchers, not prebuilt game executables. The game's own files and generated code remain on the player's PC; the launcher builds the game locally.
- Verification: `python3 tools/check_content.py` passed, `git diff --check` passed, and Ruby YAML parsing plus structural assertions confirmed the manual-only Test build trigger, shared Windows/Linux jobs, and push-tag-only release condition. No GitHub Actions run was started from this workspace.
- Limitation: this workflow does not produce a ready-to-play game executable. It builds the Windows launcher package and Linux AppImage that build the game locally from the player's own files.
- Next: push these changes to the default branch. In GitHub, use **Actions > Test build > Run workflow**, select the branch to test, and start the run. Confirm it succeeds and offers `launcher-windows` and `launcher-linux`, then download the artifact for your platform.

## Exposing launcher runtime settings in F1 (2026-11-27)

- [runtime/ui/menu.cpp](../runtime/ui/menu.cpp) now opens the full settings menu from F1 by default. It has Graphics, Settings, Controls, Advanced and Logs tabs; Controls remains available from the game's PC Settings page, and the optional existing Saves page remains separate rather than becoming a tab. Graphics and Settings include the launcher's runtime choices, including game resolution, scaling, lighting, population/detail, language, volume and performance/compatibility controls. The Logs tab shows the log-folder path and provides an action to open it outside the game.
- The game-resolution choice enables `TOTK_SVHOST_TEST` when the environment does not override it. Reset All also clears that internal flag, so resetting the output resolution does not leave the experimental host-resolution path enabled.
- [runtime/cfg.c](../runtime/cfg.c) registers defaults, valid values, restart behavior and INI sections for `ACQUIRE_AHEAD`, `CORE_LAZY`, `SUBMIT_DEFER` and `HOT_COOL`; routes `SVHOST_TEST` to `[display]`; and writes `OPERATION_MODE` to `[display]`, matching the launcher's existing file format.
- [runtime/cfg_probe.c](../runtime/cfg_probe.c) checks the four newly exposed performance/compatibility settings' defaults, accepted values and restart requirements.
- [runtime/lua_mod.c](../runtime/lua_mod.c) and [runtime/ui/menu.h](../runtime/ui/menu.h) make Controls-only mode opt-in through `TOTK_MENU_LOCK=1`; the full menu is the default. Existing save-slot behavior is unchanged.
- [runtime/ui_text.h](../runtime/ui_text.h) and [runtime/ui_text.c](../runtime/ui_text.c) add the tab and option text in English and Russian. Toggle labels describe what enabling the option does. [docs/setup-windows.en.md](./setup-windows.en.md) documents the tabs, the retained PC Settings page and the compatibility override.
- Verification: `git diff --check` passed. `clang -std=gnu11 -fsyntax-only -Iruntime runtime/ui_text.c runtime/cfg.c runtime/cfg_probe.c` passed. A focused menu-text check also passed before the final label wording adjustment; that adjustment changed existing strings only and added no IDs.
- Not verified: the menu C++ could not be syntax-checked here because Vulkan headers are unavailable. The configuration probe was not executed, and the Windows runtime, settings persistence, log-folder action and gameplay have not been built or tested. The earlier launcher-check attempt on this Mac is also limited by Python 3.9.6 and missing `tomllib`, `lz4` and `cryptography`.
- Next: on the maintainer's Windows setup, build with:

  ```
  .venv\Scripts\python tools\build_game.py
  ```

  Expected final output includes `build\game\pokinative.exe: file ... MiB`. Then test all five F1 tabs, setting persistence and restart markers, Reset All, log path/open action, PC Settings -> Controls, `MENU_LOCK=1`, and the existing optional save-slot flow. Do not claim a working Windows build or gameplay validation until those checks pass.

## Listing the real save folders for RecompLauncher (2026-11-27)

- [recomplauncher.json](../recomplauncher.json) `saves` named `{install}/../PokiNative/build/profile/save`, a folder outside the installation. The Windows launcher builds in `{install}/PokiNative` (`Builder.Root`, [launcher/Builder.cs](../launcher/Builder.cs)) and the game's default profile is `<root>/build/profile` ([tools/build_game.py](../tools/build_game.py) `paths['profile']`), so RecompLauncher's backups, cloud saves and Uninstall's "keep saves" missed Windows saves.
- `saves` now lists `{install}/PokiNative/build/profile/save` and `.../save-tx` (Windows), then `{install}/build/profile/save` and `.../save-tx` (Linux). `save-tx/ready-<n>` holds a finished commit that the next start swaps in ([runtime/fs_host.c](../runtime/fs_host.c) "save transactions"), so a copy taken before that swap still has the newest save. `saves` entries are plain strings in the RecompLauncher schema; RecompLauncher skips one that is neither a file nor a folder (`src-tauri/src/saves.rs` `look`), so each platform only picks up its own.
- [tools/make_appimage.py](../tools/make_appimage.py) used to replace `saves` with the Linux save folder alone; it now drops the `{install}/PokiNative/` entries, so the AppImage's embedded copy keeps `save` and `save-tx`. Without it the Linux AppImage would still work (the PokiNative folders don't exist there), so the rewrite only keeps the embedded list exact.
- The other Windows paths already match the code: `config` `{install}/PokiNative/build/game/pokinative.ini` (`Builder.Ini`), logs `{install}/PokiNative/launcher.log` (`Builder.Run`) and `{install}/PokiNative/build/game/logs` (`runtime/main.c` `log_open`, next to `pokinative.exe`), `prepare.done` `{install}/.pokinative-recomp-ready` (`Builder.Run`, written to the target).
- Verification: `check-jsonschema` 0.39.0 against RecompLauncher's `docs/recomplauncher.schema.json` (main `de18d10c`) reports nothing for `saves`; it reports `min` and `prepare.timeout` as unknown keys, which the file had before this change. On a Windows test VM, the launcher built from this source without its payload ran `--prepare` on a folder holding only `recomplauncher.json`; it made `{install}\PokiNative\launcher.log` and stopped at the missing payload. `--play` then started `{install}\PokiNative\build\game\pokinative.exe` (a stand-in program). No game files were used.
- Not covered: a portable profile in `build/game/profile` (made by hand; the Saves page uses it when it exists) is not listed. Next: check a real Windows install's Saves tab in RecompLauncher after the next release.

## Investigating Linux name entry and Steam Deck keyboard (2026-11-26)

- The maintainer supplied the log from `/home/deck/Downloads/pokinative-files/build/game/logs/pokinative.log`. It says `swkbd: no text entry window on this host yet: the default name is taken`, then records the prompt `What is your name?` and the default answer `Horse`. This proves that the executable which wrote this log took the old fallback path and did not open a prompt.
- That fallback was removed in commit `4a07d33` and is absent from both the current `testing` source and tag `0.4.6.6` (`c1839c3`); Linux now routes the request to the ImGui text-entry modal in [menu.cpp](../runtime/ui/menu.cpp). The log therefore came from a pre-fix game executable, or from a run before the updated game was rebuilt. A launcher version label alone does not establish which runtime binary produced a log.
- GitHub Actions run [45869166998](https://github.com/privacymatters42069-del/PokiNative/actions/runs/45869166998) succeeded for validation, Windows, Linux AppImage, and draft-release creation. The AppImage build does not verify in-game name entry; actual gameplay with a runtime built from the tagged source is still unverified.
- The Linux launcher extracts source files from its bundled `payload.zip` before each build and runs `setup_build.py`, which rebuilds when `runtime/**/*` changes. Since the updated AppImage is attached to the `0.4.6.6` **draft** release, an older AppImage can rebuild its own older prompt code; draft releases are not offered by the launcher's public-release updater.
- The Linux backend calls `SDL_StartTextInput` on the SDL window thread ([gfx_window_sdl.c](../runtime/gfx_window_sdl.c)). SDL text input does not guarantee that SteamOS opens its on-screen keyboard; the ImGui prompt should still appear and accept input without it.
- The official Steamworks route is `ISteamUtils::ShowGamepadTextInput`, but `SteamAPI_Init` requires a Steam App ID and a valid Steam license. The maintainer confirms this app is only a non-Steam shortcut, and this public repository does not include the proprietary Steamworks runtime. Do not add a Steamworks call that cannot initialize in this setup or bundle that library.
- Next: use the Linux AppImage attached to the `0.4.6.6` draft release, select the existing `/home/deck/Downloads/pokinative-files` installation in Setup, and run Install / update / repair. Then launch the game and confirm that the old fallback log line is gone and the ImGui name prompt appears. Do not delete the installation folder or saves.

## Avoiding the blocked Microsoft APT mirror in CI (2026-11-26)

- The `0.4.6.6` tag's GitHub Actions run #45867762366 passed content and project tests, then failed at **Install lifter build tools** because the Ubuntu runner received HTTP 403 from its preconfigured `packages.microsoft.com` source. The Windows build, Linux build and draft-release jobs were skipped; no compiler failure was reported.
- Updated [.github/workflows/build-launchers.yml](../.github/workflows/build-launchers.yml) to restrict both the validation tool installation and Linux AppImage dependency installation to Ubuntu's `/etc/apt/sources.list.d/ubuntu.sources`. Updated [.github/workflows/check.yml](../.github/workflows/check.yml) for the same reason. The workflows still fail normally if Ubuntu's own repositories or package installation fail.
- The `0.4.6.6` tag was deleted and recreated at `c1839c3` after the workflow fix. GitHub Actions run [45869166998](https://github.com/privacymatters42069-del/PokiNative/actions/runs/45869166998) succeeded for validation, Windows, Linux AppImage, and draft-release creation. The AppImage build does not verify in-game name entry; gameplay with the updated runtime remains unverified.
- The Linux game name prompt from `4a07d33` in [swkbd_sdl.c](../runtime/swkbd_sdl.c) is included in this tag. The draft release still needs the maintainer's release checks and actual Deck gameplay verification before publication.

## Restoring the Linux in-game name prompt (2026-11-26)

- The SDL software-keyboard backend previously accepted the game's starting or default text immediately, without displaying a prompt. Replaced that behavior with an ImGui modal drawn in the existing Vulkan present path.
- Updated [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui/menu.h](../runtime/ui/menu.h), and [runtime/ui/menu_sdl.cpp](../runtime/ui/menu_sdl.cpp):
  - The modal shows the game's prompt and initial text, filters forbidden/numeric input, respects UTF-16 length limits, and supports Enter/A to accept and Esc/B to cancel.
  - SDL text events are queued to the present thread; menu toggles are suppressed while the prompt is active, and game input remains blocked by the existing software-keyboard call path.
- Updated [runtime/gfx_window_sdl.c](../runtime/gfx_window_sdl.c) and [runtime/swkbd_sdl.c](../runtime/swkbd_sdl.c) to start and stop SDL text input on the SDL window thread and connect Linux `nn::swkbd::ShowKeyboard` requests to the modal. The existing scripted `TOTK_SWKBD_TEST=ok|cancel` path remains available.
- Updated [runtime/swkbd.h](../runtime/swkbd.h) to give the request type a tag so the menu API can forward-declare it.
- Verification: `git diff --check` and `python3 tools/check_content.py --staged` passed. All four changed C/C++ files passed Clang syntax-only checks with `-Wall` against the pinned SDL 3.4.20 and Vulkan/VMA headers; those headers and the generated font include were kept under `/tmp` and removed after checking. The push-triggered GitHub content check run #96 passed. The full local `tools/check_launcher.py` stops at its `tools` section because this Mac has Python 3.9.6 (no `tomllib`) and lacks `lz4` and `cryptography`. No game files or keys were accessed.
- Remaining verification: a syntax-only check does not build the Linux runtime or exercise the UI. Test new-game trainer naming on a Linux desktop and Steam Deck, including typed text, A/Enter confirmation, B/Esc cancellation, and the SteamOS on-screen keyboard. The on-screen keyboard behavior still requires a real Steam Deck test.
- Next: update to commit `4a07d33` on `testing`, build the Linux runtime with the maintainer's local game setup, and verify the full name-entry flow before treating this as confirmed.

## Investigating RecompLauncher verified-copy and handheld badges (2026-11-24)

- The RecompLauncher guide defines **Verified Copies** through `inputs[].dumps`, with a verified copy's name and CRC32 (optionally its size). Its guidance is to use known-good dump metadata from Redump or No-Intro. The current [recomplauncher.json](../recomplauncher.json) has no `dumps` entries.
- No authoritative public CRC32 for the accepted Pokémon Scarlet/Violet XCI files was verified during this check. The official No-Intro site could not be reached from this environment, and public code searches did not locate an authoritative Scarlet/Violet XCI entry. No checksum was invented or added. The format requires reading the whole selected file, so a large XCI's setup-time cost should also be considered.
- The **Handheld Rating** shown in the screenshot is based on handheld players' reports, not a manifest setting. The project roadmap records experimental Steam Deck/Linux support, but that is not sufficient evidence to assign a player rating; a real-device report is still needed.
- Next: ask whether the maintainer can provide an authoritative public dump reference (or run a local hash report on their own copy for review) and whether a Steam Deck/handheld PC is available for a gameplay report. Do not claim a verified copy or handheld rating until the corresponding evidence exists.

## Verifying the RecompLauncher manifest in Windows release ZIPs (2026-11-24)

- The RecompLauncher request asked for `recomplauncher.json` at the top level of the next Windows release ZIP, beside `PokiNative-Launcher.exe`.
- No packaging change was needed: [tools/make_launcher.py](../tools/make_launcher.py) already adds the manifest as `recomplauncher.json` to `PokiNative-<version>-Windows-x64.zip`, and [.github/workflows/build-launchers.yml](../.github/workflows/build-launchers.yml) uploads that ZIP for release creation.
- Verified the public 0.4.6.5 release is latest and lists both `PokiNative-0.4.6.5-Windows-x64.zip` and a standalone `recomplauncher.json`. Downloaded the live ZIP to a temporary path and confirmed its root contains `PokiNative-Launcher.exe` and `recomplauncher.json`; the temporary ZIP was removed afterward. The release manifest's SHA-256 matches the repository file, which is also present on the default branch.
- The public RecompLauncher catalog entry reports version/tag 0.4.6.5 and a release timestamp after the assets were uploaded. However, the reported support badge still says the manifest is not in a release. This is inconsistent with the published assets and the documented package layout, so the badge may be stale or its release scanner may not recognize the package; the cause is not confirmed.
- No source or packaging change, launcher build, or new release was necessary. The Linux packaging script also puts the manifest at the AppDir root, but the live Linux AppImage payload was not independently inspected in this check.
- Next: refresh/restart RecompLauncher and check again. If the badge still says the manifest is missing, ask RecompLauncher support to refresh or investigate its release detection, providing the 0.4.6.5 release and Windows ZIP links rather than publishing another release.

## Updating README release references during preparation (2026-11-24)

- The release-preparation workflow generated `docs/releases/<version>.md` and changed both launcher project versions, but did not update the README. As a result, after preparing 0.4.6.5, the README still linked to 0.4.6.4 and named the 0.4.6.4 Linux AppImage.
- Updated [.github/workflows/build.yml](../.github/workflows/build.yml):
  - Added a step after release-note generation that changes the README's release-note link and Linux AppImage filename from the previous tag to the version being prepared.
  - The step requires exactly one match for each previous-version reference and fails before commit/push if the README does not match the expected release state.
  - Added `README.md` to the release-preparation commit, so the generated notes, launcher version metadata, and README references are pushed together.
- Updated [README.md](../README.md) to link to `docs/releases/0.4.6.5.md` and name the `PokiNative-0.4.6.5-linux-x86_64.AppImage`, aligning the current README with the latest prepared version. Future runs update these references from the previous numeric tag to the requested version.
- No launcher build or release was run or published as part of this change.
- Verification: `git diff --check` passed. A local assertion confirmed that both README references occur exactly once and that substituting 0.4.6.5 with a sample next version produces the expected changelog link and Linux AppImage name. The generated release-notes file for 0.4.6.5 exists. No GitHub Actions run was started. Next: commit and push the workflow and README changes on the release-preparation branch; the next manual workflow run should commit the versioned README references with the release preparation.

## Keeping save staging commits alive through temporary Windows locks (2026-11-24)

- Investigated [issue #45](https://github.com/privacymatters42069-del/PokiNative/issues/45) from the attached `pokinative.log`.
- The log contains repeated save Commit failures with the exact message `fs: save commit: cannot finish the staging copy; the newest save is unchanged`. It also records the game completing `team: the game saved`, followed by the runtime refusing to publish each staged save Commit. This is direct evidence of a runtime save-commit failure, not evidence of a launcher settings or export/import failure.
- The failure occurs while renaming `save-tx/new` to `save-tx/ready-<n>` after the staging copy has been completed. Windows directory locks or antivirus/Explorer scans can make this rename temporarily busy. The previous retry limit allowed only 2 seconds (`MOVE_TRIES = 40` at 50 ms per retry), so a longer lock could cause the Commit to be discarded.
- Changed [runtime/fs_host.c](runtime/fs_host.c):
  - Added `STAGING_TRIES = 200`, giving the staging rename up to 10 seconds instead of 2 seconds.
  - Kept the existing shorter retry policy unchanged for the committed-save swap and backup moves.
  - Added a staging-directory busy reason to the failure log when the retry is exhausted.
  - The retry leaves the committed save unchanged until the staging directory can be moved successfully. Rejected or still-locked Commits remain recoverable as before.
- Verification:
  - The attached log was downloaded outside the repository and searched for save Commit, unmount, recovery, fatal, and failed lines.
  - The save-commit path was traced in [runtime/fs_host.c](runtime/fs_host.c), including working-copy creation, staging copy, `ready-*` staging, swap-in, backup rotation, recovery, and `fs_save_flush`.
  - `git diff --check` and `git diff --stat` passed for the source change. No launcher, build workflow, settings, or export/import code was changed.
- Limitation: a real gameplay run is required to prove that this 10-second retry fixes issue #45. The issue log does not identify the process holding the staging directory, and no user save or game file was examined or copied into the repository.
- Next step: build and run one native Windows runtime test with `team: the game saved` followed by repeated saves, then check the log for successful `fs commit save` lines and no `cannot finish the staging copy` lines. Do not publish or package the result until that playtest passes.

## Changing maintainer-facing language and documentation rules (2026-11-24)

- The maintainer explicitly changed the communication and documentation rules: all maintainer-facing guides and explanations must now be written in English, replacing the previous German-guide requirement.
- Updated [CLAUDE.md](CLAUDE.md) in the project instructions:
  - Changed maintainer explanations from German to English.
  - Changed the guide requirement so setup, launcher, and release guides must all be written in English.
  - Added a documentation rule requiring thorough change records with changed files, behavior, verification, limitations, follow-ups, and exact next steps.
- This repository rule is in effect for future code changes and documentation. Existing German guides and historical German archive content are not rewritten as part of this change.
- No build or game test is needed for this instruction-only update.
- Verification: reviewed [CLAUDE.md](CLAUDE.md) and recorded the override here. Next: preserve English for all new or revised maintainer-facing documentation and document future work in this level of detail.

## Enabling the readback guard by default (2026-11-23)

- The runtime now defaults `TOTK_READBACK_GUARD` to on, and both launchers save `[performance] readback_guard = 1` when it is unset. An explicit `readback_guard = 0` remains an opt-out; the environment variable still takes precedence.
- Registered the setting's `performance` section for runtime saves. Added launcher checks for the runtime default and both platform writers, plus a Linux self-check for the default and preserved opt-out.
- The prior A/B recorded worse 1% lows with the guard enabled. This requested default has not yet been verified in gameplay; compare 1% lows and stutter with `readback_guard = 0` before publishing a release.

## Fixing Linux source updates and launcher metadata (2026-11-23)

- The Linux source unpacker now removes top-level `runtime/*.c` files absent from the newly installed payload after extraction succeeds. This prevents a removed source such as the old `runtime/compass.c` from being compiled on upgrades, without deleting build outputs or game data.
- The Linux launcher derives `Version` and `BuildRevision` from its generated assembly version instead of stale constants, and its Home-page issue/contribution links now point to the current PokiNative repository. The release-preparation workflow sets the project version; the existing AppImage build runs the self-check.
- Added self-checks for obsolete runtime source removal, the package-derived version, and both repository links. A build with `-p:Version=0.4.6.4` produced assembly version `0.4.6.4`; all new checks passed. The full self-check later stopped at its existing `GameRunning` guard while saving synthetic settings.
- Commit `1f072e8` is pushed to `testing`; `python tools/check_launcher.py --payload` passed every check. Both launcher projects were prepared as version `0.4.6.4`, and the `0.4.6.4` tag was pushed.
- [Actions run 45268461346](https://github.com/privacymatters42069-del/PokiNative/actions/runs/45268461346) succeeded for validation, Windows, Linux, and draft release creation. The Linux AppImage self-check passed all 40 checks, including removal of obsolete runtime C files; the draft contains `PokiNative-0.4.6.4-linux-x86_64.AppImage`.
- The release remains a draft, not published. Next: complete the manual launcher checks, including a clean Steam Deck build, then publish the draft if those checks pass.

## Investigating Windows performance requests for issue #37 (2026-11-23)

- Continued in the correct Git checkout, `PokiNative-git` on `testing` at `efcbae7`; the separate Downloads copy is not the active repository.
- The latest reporter log records `SetPerformanceConfiguration` calls for modes/configurations `0/0x20004`, `1/0x10001`, and `0/0x92220008`. `runtime/ov_system.c` validates the mode and logs the request but intentionally leaves scheduling to the host.
- These values describe Switch CPU, GPU, and memory clock profiles, not a CPU-thread priority request. The logged profiles hold CPU at 1020 MHz while selecting different GPU and memory clocks, so mapping them to Windows thread priority would not address the requested GPU behavior. Windows has no safe general API for reproducing those Switch clock settings per game; no speculative runtime change was made.
- The latest log's first 60-second window is 53.9 FPS mean / 15.9 FPS 1% low; the next is 59.2 / 47.6, and the final 27.4 seconds are 59.7 / 50.6. Its 1.59-second worst frame has almost no measured render, wait, or pacing time; other long frames include GPU/fence waits. This does not identify a safe code-level fix or prove that the reported background-game effect is caused by runtime scheduling.
- The maintainer clarifies their available hardware is a Ryzen 5 5600X3D with an RTX 3080 10 GB, reaching 60 FPS on 0.4.6.3; their Steam Deck gets about 30 FPS. Do not use the stale RTX 5080 assumption or ask the issue reporter for more setting experiments.
- The maintainer has one existing 0.4.6.3 log, from the 5600X3D/RTX 3080 system; no Steam Deck log is currently available. No new run is needed to start: inspect the 3080 log's 1% low, >100 ms frames, GPU busy time, and render/replay waits. It can identify a bottleneck on that system, but cannot classify the Deck's 30 FPS or explain the RTX 3060 Laptop's separate unexplained 1.59-second pause.
- The log filenames rotated during inspection: the original 5,474-line capture is now `pokinative.1.log` (80 complete 60-second windows); `pokinative.log` is a separate, newer 482-line capture with six windows. Keep their metrics separate.
- Across the long capture, mean FPS averages 59.9 and 1% lows average 50.4. Segmenting only windows with no focus changes: 30 focused windows average a 55.8 FPS 1% low (minimum 42.1); 21 unfocused windows average 44.7 (minimum 32.3); 29 mixed windows average 49.0. Eight consecutive windows with 32.3–32.5 FPS lows occurred while the window remained unfocused. Their worst frames were about 31 ms, with 2–5 ms replay and 25–27 ms pacing. This strongly correlates those sustained low-percentile periods with background/focus state rather than a persistent replay bottleneck, but does not prove causation. `TOTK_ASSUME_FOCUS=1` is the default, so guest focus is pinned on; host scheduling/present behavior or task-switching remains the lead.
- There are also distinct runtime hitches: one focused window has a 111.9 ms frame with 54.6 ms pipeline build and 92.9 ms replay. In the newer short capture, the first window is 54.0 FPS mean / 19.9 FPS 1% low with 13 frames over 100 ms; its worst frame is 1,981.6 ms with almost no measured replay, wait, or pacing, while another frame spends 481.1 ms in replay and another 278.6 ms waiting for fence/present. All six windows in that short capture include focus changes, so it is not a clean baseline. Both captures use synchronous replay (`TOTK_REPLAY_ASYNC=0`).
- Changed the runtime default for `REPLAY_ASYNC` from `0` to `1`. This uses the existing replay thread to overlap NVN-to-Vulkan command recording with game execution; the advanced-menu toggle remains available to restore synchronous replay, and the mode can add up to one frame of latency. It targets the measured replay stalls, not the separate focus-correlated pacing dips. `python tools/check_launcher.py` passes. No runtime build or real-game A/B has been run, so this is a targeted candidate, not yet a verified fix.
- Next: build this candidate and compare it with `REPLAY_ASYNC=0` on the same focused outdoor route and duration, using 1% lows and counts over 25/50/100 ms as the pass criteria. Validate on the Deck before calling it a general fix; do not compare raw FPS across different hardware.

## Fixing 0.4.6.2 launcher validation (2026-11-22)

- GitHub Actions run `45084779844` stopped in `validate` at `tools/check_launcher.py`; the workflow YAML and Python setup were not the cause. The checker found that `TOTK_SHADOW_SOFT` had no settings-table default and that `LIGHTING_HALF` was missing from the runtime's known-key list.
- Added the `SHADOW_SOFT` setting with a default of `0` (preserving the existing no-filter behavior), and registered both keys with the runtime. The check remains enabled.
- Local `tools/check_launcher.py` now passes the `settings` and `keys` checks. Its remaining `tools` check cannot pass here because this Mac has Python 3.9.6, which lacks `tomllib`, and the test dependencies are not installed; Actions uses Python 3.14.
- The fix is on `testing` at merge commit `72a7438`. Manual run `45085978944` passed validation and both platform builds and uploaded Windows and Linux artifacts. Draft creation was skipped by design because it requires a push of tag `0.4.6.2`; that remote tag does not exist yet. The maintainer chose to keep draft creation tag-only.
- The fix commit also includes generated .NET intermediate files from the prior worktree; leave history intact and clean them up in a follow-up if desired.
- Next: review the run artifacts, then push tag `0.4.6.2` to the approved `testing` commit. The tag push will run the workflow and create or refresh the draft release.

## Investigating the 0.4.2-to-0.4.4 performance report (2026-11-22)

- Open issue #25 reports 25–30 FPS on an RX 6600 / Core i3-10100F in the Cabo Poco-to-lighthouse route on 0.4.4 and 0.4.6, versus 45–50 FPS on 0.4.2 with the same settings. This is a matching regression report, but not a Steam Deck measurement.
- Comparing tags `0.4.2` and `0.4.4` shows no changes to `runtime/` or the core game build-pipeline sources. The tag diff is primarily documentation and launcher packaging, so the cause is not identified by the source diff.
- The newer optional AO and indirect-light settings default to `0`; they should not add work unless enabled in the user's configuration. Lower render scale can help only if the GPU is the bottleneck.
- Next: collect a controlled Steam Deck A/B in the same save/area and settings, with the game's Full performance overlay (CPU/GPU frame times and render-thread waits) and SteamOS/Mesa versions. Avoid changing runtime defaults until the bottleneck is measured.

## Escalating flicker and missing-texture investigation (2026-11-22)

- Existing tests have not found a settings fix: issue #16 reports no improvement from LOD, fresh shader/pipeline caches, GPL, submit sync, or higher people/Pokemon detail; the higher detail settings cost about 4 FPS on the Deck. Issue #26 reports no improvement from memory import or compute-copy tests. Do not repeat the combined `TOTK_SHADOW=0` / `TOTK_MEMORY=import` test, which caused severe slowdown and did not isolate the memory mode.
- Separate the symptoms before changing code. Flickering geometry can be a timing/script-step or resource-identity problem; missing building/ground textures can be an upload, decode, or texture-residency problem.
- Useful existing diagnostics are in `runtime/vk_texture.c` (unsupported layouts uploaded as zeros, ASTC decode failures, texture re-uploads and GPU-owned texture reclaim) and `runtime/vk_memory.c` (untracked write-watch snapshots). No #26 reproduction launch log has been captured.
- Next: capture a baseline reproduction with normal settings and its text log. If current logs do not identify the path, add a diagnostic-only trace correlating texture address, dimensions, format, write generation, cache/reclaim decision and upload result with frame number. Print metadata and counts only, never texture bytes or keys. Fix the specific failing path and add a focused regression test; verify on the Deck and another Vulkan GPU.
- A Steam Deck test with only `TOTK_SCRIPT_STEP=0` did not restore the tree model: close up, flicker stops but leaves remain extremely low-poly and the trunk is absent; at a distance, flicker returns. Building/ground textures were unchanged. This weakens the global script-step hypothesis and points toward distance-dependent model/visibility behavior for trees; the unchanged textures suggest their failure follows a separate path. Neither cause is identified.
- Next: with `TOTK_SCRIPT_STEP=0` removed and other settings unchanged, compare the default `readback_guard = 1` with only `readback_guard = 0` in `pokinative.ini` on the same Steam Deck route. Check the `readback:` lines alongside texture upload/decode/reclaim messages and compare FPS and stutter. Diagnose building/ground textures on their own path and avoid another broad settings sweep.

## Separating test launcher builds from `main` (2026-11-22)

- Updated the launcher workflow to build Windows and Linux artifacts for pushes to `main` or `testing`, pull requests targeting `testing`, and pushes of any tag. Build artifacts are named with the Actions run number and commit SHA unless the tag has a release-specific name.
- The `0.4.6.1` tag still creates or refreshes its draft release. The new `pre0.4.6.2` tag will build both launchers and publish a GitHub pre-release after validation succeeds.
- Windows and Linux launcher version metadata is set to `0.4.6.2` on `testing`; Linux package names follow that version. The stable `main` branch remains at `0.4.6.1`.
- Created `testing` from the current `main` commit; the branch is published to GitHub. The workflow, version, and progress-note changes are staged locally but not committed or pushed, so the updated workflow has not run yet.
- Diagnosis after the attempted `pre0.4.6.2` tag: GitHub had no remote ref or Actions run for that exact tag. The remote `testing` workflow still listened only for `0.4.6.1`; a separate placeholder `build-on-tag.yml` listens for `v*`, not `pre0.4.6.2`, and contains no build commands. The local branch was 14 commits behind `origin/testing` and has now been fast-forwarded to match it without losing the staged changes.
- Next: commit and push the staged changes in GitHub Desktop. Merge desired PRs into `testing` and test their Actions artifacts. Once a specific commit is ready for wider testing, push tag `pre0.4.6.2` to that commit; after the automated validation and builds pass, Actions publishes the pre-release. Do not merge `testing` to `main` until the candidate is approved.

## Triage report for issue #26 (2026-11-22)

- The maintainer reports that the `memory = import` and `compute_vram = 0` tests did not improve the issue: trees remain low-poly and flash, and buildings and ground textures can still be missing. These settings are not a confirmed workaround.
- The tests were run on Linux, separately, in the same save and area; no startup log was captured. The maintainer uses Steam Deck Game Mode and does not use a terminal. They followed the prior INI instructions, but the memory test did not set `TOTK_SHADOW=0` and `TOTK_MEMORY=import`, so it did not test imported guest memory: Linux defaults to shadow storage, and `memory = import` alone cannot disable it. The issue's step 5 also omits the `compute_vram = 0` line.
- After setting both overrides through Steam's Launch Options, the maintainer reports about 2 FPS and 530 ms frame latency and attributes the slowdown to `TOTK_SHADOW=0`, not memory mode. The combined command did not isolate the variables, and no startup log is available; do not treat this as evidence that `TOTK_MEMORY=import` alone causes the slowdown. Stop this test and restore the usual launch settings.
- Reviewed the linked Steam Deck log from #16: UMA with normal `mem: mode shadow`; 13 Oodle-packed `1/30` constants were rewritten to `1/40`, and the decoder hook remained active through 12,288 decodes / 611.2 MiB with zero wanted files found and zero failures. The source comments say tree flicker was seen while this Oodle redirect remained on; `TOTK_SCRIPT_STEP=0` disables the global script-step scan/patch. This is a more specific, untried lead than another memory or detail setting.
- The #16 reporter already found no flicker improvement from `TOTK_LOD=1`, submit sync, GPL, fresh shader/pipeline caches, or people/Pokémon detail 4/8 and 10/8. The maintainer separately saw less flicker at Pokémon detail 20 m, but that is a Violet-specific setting and does not explain missing textures.
- The maintainer reports the suggested Minus+Plus menu shortcut does nothing in Steam Deck Game Mode; do not rely on that route.
- Next: after restoring normal launch settings, run one reversible Game Mode A/B with only `TOTK_SCRIPT_STEP=0` in Steam Launch Options, comparing the same save and area for tree flicker, missing textures, and FPS. This may affect indoor fixed-step timing; clear the option to restore the prior behavior. Do not repeat the `TOTK_SHADOW=0` test.

## Preparing the 0.4.6.1 launcher release (2026-11-21)

- Bumped Windows and Linux launcher metadata and user-facing version strings to 0.4.6.1. Updated the release workflow to build both launchers and create a draft release when the `0.4.6.1` tag is pushed.
- Included the Linux launcher controller support and SDL3 packaging/self-check fix from PR #28. Windows' existing XInput support is unchanged.
- Updated the current README, launcher guides, release notes, and duplicate guide copies. Historical 0.4.6 and earlier release notes remain unchanged.
- Pushed the version bump to `main` as `ca9c7d1` through GitHub Desktop. The `0.4.6.1` tag points to that commit, and Actions run `44980045632` completed successfully: validation, Windows build, Linux AppImage build, and draft-release update all passed.
- Both versioned artifacts were uploaded, with their SHA-256 sidecars. The release remains a draft; do not publish until the exact Windows executable has passed the antivirus-vendor scan and RecompLauncher review. Real Linux controller validation remains outstanding.
- Next: review the draft assets and checksums, complete the Windows scan and RecompLauncher review, and test controller navigation on desktop Linux and Steam Deck.

## Linux launcher controller navigation (2026-11-21)

- Added SDL3 gamepad input to the Linux launcher. The D-pad and left stick navigate pages and controls; the standard bottom-face confirm button activates the focused control; B returns from a page; LB/RB change pages; Start launches or opens setup. Input waits for a neutral controller state after focus or connection changes so a held button cannot launch accidentally.
- Packaged SDL3 beside the Linux launcher, added self-checks for the native library and input edge/dead-zone behavior, and documented the Linux launcher controls. Windows already had XInput navigation and was left unchanged.
- The Linux launcher project builds on this macOS host with .NET SDK 11.0.100: 0 warnings and 0 errors. The AppImage and real-controller checks still need Linux hardware. The ZIP snapshot was matched against GitHub main at `945db69`; only the six controller-related files differed.
- The Linux launcher CI builds a bare .NET publish, while the AppImage packager adds SDL3 beside the executable. The SDL3 self-check now applies only to packaged runs using `--require-payload`; rerun the Linux workflow to verify both paths. The requested `/tmp/pokinative-linux-launcher` binary is not present on this Mac.
- Next: build and run the Linux AppImage on Linux, then verify actual controller navigation and launch behavior on desktop Linux and Steam Deck.

## Preparing the 0.4.6 GitHub Actions draft (2026-11-21)

- Kept the published 0.4.5 release and tag unchanged; no 0.4.6 tag existed when this work began.
- Bumped Windows and Linux launcher metadata to 0.4.6, updated the current download guides, added `docs/releases/0.4.6.md`, and replaced the placeholder workflow with Windows/Linux builds, checks, SHA-256 files, and a draft-only release step.
- The workflow creates or refreshes a draft only for a pushed `0.4.6` tag. The Windows executable remains unsigned; the draft must stay unpublished until its exact artifact is reviewed by the antivirus vendor and RecompLauncher.
- Excluded local `.githooks` copies and generated `tools/xlate/bin`/`obj` files from the Windows payload. Content, launcher, extraction, RomFS, and phase-report checks pass locally. The lifter test is Linux-only and will run in the Ubuntu workflow.
- The first `0.4.6` Actions run passed validation but both platform builds failed: MSYS2 was installed in a temporary directory instead of `C:\msys64`, and SDL's configure step needed `libxtst-dev`. The first workflow fixes were pushed to `main`, and the unpublished `0.4.6` tag was moved to that fix.
- The rerun (`44926255045`) passed validation and the Linux AppImage build. Windows hactool still failed with exit 127: the action installed MSYS2 under `D:\a\_temp\setup-msys2`, while the build helper invoked `C:\msys64\usr\bin\bash.exe`, which did not contain the installed compiler tools. No draft was created.
- Updated the workflow and `tools/build_hactool.py` to pass the setup action's actual `msys2-location` output to the builder. The builder now prints captured make output on failure. A local path-resolution check and `python tools/check_content.py --staged` passed.
- Pushed commit `b64aedd` to `main`, then, with approval, moved only the unpublished `0.4.6` tag to it. Run `44926916739` passed validation, both platform builds, both artifact uploads, and draft creation. The Windows hactool, shader translator, and launcher steps all succeeded.
- The draft has the Windows x64 launcher and checksum plus the Linux x86-64 AppImage and checksum. The published 0.4.5 release/tag is unchanged; 0.4.6 remains a draft.
- Next: review the draft assets and checksums, scan the exact Windows executable, and complete antivirus vendor and RecompLauncher review. Do not publish until those checks are clear.

## Publishing the 0.4.5 release notes (2026-11-21)

- Added `docs/releases/0.4.5.md` with the platform-specific save paths, AMD recorder setting, setup validation, launcher/download updates, and unverified test limitations.
- Updated the README to link to the 0.4.5 notes and fixed the malformed RecompLauncher badge URL. These are documentation changes; the already-built launcher binaries were not rebuilt or uploaded.
- Next: keep a matching `docs/releases/<version>.md` and update the README's latest-release link for each release.

## Aligning source with the 0.4.5 cloud-save-fix packages (2026-11-21)

- Compared `PokiNative-main` and `PokiNative-git` against the Windows and Linux source payloads in `PokiNative-0.4.5-cloud-save-fix`. The 20 modified tracked files match the release workspace; source payload hashes match except for `docs/progress.md`, which was updated after the packages were built. The Windows and Linux save manifests remain intentionally platform-specific.
- The full and staged `tools/check_content.py` checks, `tools/check_launcher.py`, and the extraction, RomFS, and phase-report tests pass in `PokiNative-git`. The payload path scan found no game or key paths.
- Kept local `.githooks` documentation/license copies and the generated `tools/xlate/obj` file out of Git. The Windows package's payload snapshot contains those local files; filter them from future Windows payloads. The old nested `docs/docs` files and the placeholder Windows build workflow remain unchanged.
- The README's RecompLauncher anchor was corrected in the documentation update below; the already-built package binaries remain unchanged.
- Next: commit and push the verified source changes to `main`, then confirm GitHub Actions. Do not publish the Windows/Linux binaries as part of this source sync.

## Building 0.4.5 with platform-correct RecompLauncher save paths (2026-11-21)

- RecompLauncher treats every manifest `saves` entry as an active location, not a fallback. Its UI makes developer-declared paths read-only, which explains why the Windows path could not be changed by the player.
- Changed the Windows manifest to the reported sibling game folder, `{install}/../PokiNative/build/profile/save`. The Linux package now generates its own manifest with only `{install}/build/profile/save`, preserving the working Steam Deck layout. Documented that the two platform layouts must not be listed together as fallback paths.
- Built version 0.4.5 packages in `C:\Users\Admin\Downloads\PokiNative-0.4.5-cloud-save-fix`. Verified the Windows path resolves to `C:\Recomp Library\pokinative\PokiNative\build\profile\save`; both Windows and Linux payloads still contain the AMD recorder-off fix.
- `tools/check_launcher.py` passed. Linux folder and AppImage self-checks passed 33 and 34 checks respectively. Verified all manifest copies and SHA-256 sidecars. Windows launcher SHA-256: `b1b32a12c27bd56a9a256eecb0fcb18a6a88d74d38e1fba01d520e9e70f2bff5`; main Linux AppImage SHA-256: `c5de2670005c5f43201ec294127c486dc3b9f90085d8c231571ad112cc96a7d5`; Linux folder archive SHA-256: `b31f65aba52daf8b446793c3ffbaf7de9b307fdaa98bfda32260ef4b8cc1405a`.
- No game playtest or cloud-sync round trip was run, and the packages were not uploaded to a public release. The Linux package restore used `NuGetAudit=false` for this invocation after the NuGet audit endpoint stalled.

## Building the 0.4.5 AMD recorder-off test release (2026-11-21)

- Built Windows and Linux test launchers in `C:\Users\Admin\Downloads\Pokinative-0.4.5-test-release`, with launcher version 0.4.5. The only runtime experiment is the recorder default off on AMD; `TOTK_SUBMIT_SYNC` remains off by default and XFB settings are unchanged.
- Windows output is under `windows`; `tools/check_launcher.py` passed. Verified the launcher is version 0.4.5.0, the payload includes the AMD recorder change, the manifest matches, and the x86-64 launcher SHA-256 is `1e15930f7058ca127d05c4834e32be59936081de158be831aaedbed70158246a`.
- Linux AppImage and complete-folder packages are under `linux`. The packaged self-check passed 33 checks for the folder package and 34 for the AppImage. Verified the AMD recorder change and manifest in the packages and all SHA-256 sidecars. Main AppImage SHA-256: `4b85e74478734c70a33465e90d43ce16ad5f4408a04dc9442a5599d9f3ae49dc`; folder archive SHA-256: `a81c54ec8703e3c764c11c479dd87c3274483258cb8ca53e98bd6bd26ed4d006`.
- No game build, gameplay test, or antivirus vendor scan was run. Linux restore initially stalled on NuGet audit; the successful package build used `NuGetAudit=false` for that invocation.

## First report on the AMD recorder-off test (2026-11-20)

- One user reports that test 1 (AMD recorder thread off by default) fixed their crash. This is a single, unverified report; the GPU/driver, play duration, startup log confirmation, and rendering status have not yet been recorded.
- Next: collect those details and seek repeat tests on other affected AMD GPUs before treating this as a confirmed fix.

## Building the submit-sync AMD test launcher (2026-11-20)

- Built a second Windows test launcher in `C:\Users\Admin\Downloads\PokiNative-0.4.5-amd-fix-test-2`. Its payload defaults `TOTK_SUBMIT_SYNC` to `1`; the recorder thread remains enabled by default on AMD, so this variant tests submission waits separately from the recorder-off test.
- The packaged source payload contains 814 files and includes the PokiNative RecompLauncher manifest. Verified the manifest matches the repository copy and the launcher alias matches its SHA-256 sidecar (`c2376c2d1f326e472d1b78bf03a48930503a2788125d701fcf44585e14dfa35d`).
- `tools/check_launcher.py` passed all checks. The launcher file version remains 0.4.4.0; the `0.4.5-amd-fix-test-2` folder name identifies this experiment only. No game build or AMD gameplay test was run.

## Building an AMD recorder-off test launcher (2026-11-20)

- For the AMD test, changed the Vulkan recorder default to off on AMD vendor devices while leaving it on by default for other GPUs. `TOTK_VK_RECORDER=1` remains an explicit opt-in; `TOTK_XFB_SYNC` behavior is unchanged. The AMD log now states when the recorder is off by default.
- Built the Windows test launcher in `C:\Users\Admin\Downloads\PokiNative-0.4.5-amd-fix-test`. Its payload contains the changed `runtime/vk_rec.c`; the RecompLauncher manifest matches the source.
- `tools/check_launcher.py` passed all checks. Verified the x86-64 launcher checksum (`7b28b5f68e14461936751f92fb78ba54a9bd045676da3aa47bcb16bfa928f2df`) and compatibility executable copy.
- The folder is named for the 0.4.5 test, but the launcher file version remains 0.4.4.0; no project release version was changed. No game-specific runtime build or AMD gameplay test was run.

## Always generating the Windows launcher checksum (2026-11-20)

- Updated `tools/make_launcher.py` to copy the built launcher to `PokiNative-Launcher-Windows-x86_x64.exe` and write its SHA-256 sidecar on every Windows build. The `PokiNative-Launcher.exe` path required by RecompLauncher remains alongside it.
- Rebuilt the 0.4.4 Windows test output. Verified the sidecar hash (`3e6c43f08296528386023e775329564578088da977cd6ec7c971b8698c33c4e9`), byte-identical compatibility executable, and packaged manifest hash.
- Documented the additional output in `docs/launcher.md`. No launcher UI or game test was run.

## Building matching 0.4.4 Windows and Linux test packages (2026-11-20)

- Built the Linux AppImages and folder archive in `C:\Users\Admin\Downloads\PokiNative-0.4.4-recomplauncher-test\linux`, keeping the executable name `PokiNative-Launcher-Linux` and the existing PokiNative package names.
- Verified the Windows manifest, Linux AppDir-root manifest, and Linux launcher-directory manifest all match the updated source `recomplauncher.json`; the Windows test launcher is version 0.4.4.0.
- Linux packaged self-check passed all 34 checks, including RecompLauncher manifest placement, the `--prepare` marker, and exclusion of game data and keys. All three AppImage checksums and the folder archive checksum match.
- No launcher UI session, RecompLauncher setup, or game build/test was run.

## Building a 0.4.4 Windows RecompLauncher test package (2026-11-20)

- Built a fresh test launcher and manifest in `C:\Users\Admin\Downloads\PokiNative-0.4.4-recomplauncher-test\windows`: `PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.4.0) and `recomplauncher.json`.
- Verified the packaged manifest SHA-256 matches the updated source manifest (`53AC23860518CB1323B9A074FAE637DADCCB69223C07900A021FC6CD78F1B888`).
- The payload contains 814 files (5.7 MiB). The launcher was not started, and no RecompLauncher setup or game test was run.

## Tailoring the RecompLauncher manifest for PokiNative (2026-11-20)

- Updated the manifest's displayed name, repository, and player-facing input/setup/log labels for PokiNative instead of PokiNative.
- Kept the launch commands and internal install paths unchanged because PokiNative's Windows and Linux launchers still use those compatibility names and paths.
- Parsed the manifest as JSON and verified its format, PokiNative identity, required setup inputs, and `--prepare` / `--play` arguments. No game files or keys were used; no end-to-end RecompLauncher setup was run.

## Building 0.4.4 Windows and Linux test launchers (2026-11-19)

- Bumped both launcher versions to 0.4.4 and the Linux pin revision to 0.4.4.0; updated the Linux AppImage user-agent and self-check label.
- Built Windows output in `C:\Users\Admin\Downloads\build-0.4.4-test\windows`: `PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.4.0), `recomplauncher.json`, and a verified SHA-256 sidecar.
- Built Linux output in `C:\Users\Admin\Downloads\build-0.4.4-test\linux`: three PokiNative-named AppImages (239.9 MiB each) and a complete folder archive (238.4 MiB). All four package SHA-256 sidecars match.
- Linux packaged launcher self-check passed all 33 checks. No GitHub release/push, launcher UI session, or game build/test was run.

## Use PokiNative names for future download packages (2026-11-19)

- Per the maintainer's choice, future download archives and AppImages use the `PokiNative-` prefix; embedded launcher executable names and installed paths stay `PokiNative` for compatibility.
- Updated the Windows ZIP and Linux AppImage/folder-archive output names, and taught the Linux updater to recognize PokiNative assets while continuing to accept legacy PokiNative AppImages.
- Updated the Linux guide. Python package scripts compile; the Linux launcher builds with zero warnings/errors and its self-check passes 23 checks, including old/new asset-name recognition.
- Existing 0.4.3 test packages were not renamed or rebuilt; these naming changes apply to future builds.

## Pointing launcher updates to PokiNative releases (2026-11-19)

- Changed both Windows and Linux update checks to `https://api.github.com/repos/privacymatters42069-del/PokiNative/releases/latest`. The Linux updater now parses the single-release response and treats HTTP 404 as no published release.
- Rebuilt the 0.4.3 Windows and Linux launchers under `C:\Users\Admin\Downloads\PokiNative-0.4.3-test`. Verified the API URL in the Windows executable and Linux launcher DLL; Linux's packaged self-check passed all 30 checks and all four Linux package checksums match.
- Added and verified `PokiNative-Launcher-Windows-x86_x64.exe.sha256` beside the Windows executable.
- No release was published, and no full launcher UI startup or game build/test was run.

## Building 0.4.3 Windows and Linux test launchers (2026-11-19)

- Bumped both launcher versions to 0.4.3, the Linux pin revision to 0.4.3.0, and the Linux AppImage user-agent and Steam Deck asset name. Updated the corresponding Linux self-check label.
- Built Windows output in `C:\Users\Admin\Downloads\PokiNative-0.4.3-test\windows`: `PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.3.0) and `recomplauncher.json`. Confirmed the Home and Feedback issue URLs are embedded.
- Built Linux output in `C:\Users\Admin\Downloads\PokiNative-0.4.3-test\linux`: generic and versioned AppImages, Steam Deck AppImage (239.9 MiB each), and complete folder archive (238.4 MiB). All four SHA-256 sidecars match.
- Linux restore initially stalled while NuGet vulnerability data was unreachable; after packages restored, the build completed with `NuGetAudit=false`. The packaged Linux launcher self-check passed all 30 checks. No full launcher UI startup or game build/test was run.

## Pointing Feedback submissions to PokiNative and rebuilding launcher (2026-11-19)

- Updated the Feedback page's issue form URL to `https://github.com/privacymatters42069-del/PokiNative/issues/new`, matching the PokiNative repository used by the Home page issue link.
- Rebuilt the Windows 0.4.2 launcher in `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\windows`; verified version `0.4.2.0` and confirmed both the Home page issues URL and Feedback form URL are embedded.
- Did not start the launcher or build/test the game.

## Correcting the homepage issue link and rebuilding launcher (2026-11-19)

- Changed the Home page's AMD known-issue link from the upstream PokiNative issues page to `https://github.com/privacymatters42069-del/PokiNative/issues`. The separate Feedback page still uses its existing upstream issue-submission URL.
- Rebuilt the Windows 0.4.2 launcher in `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\windows`; verified version `0.4.2.0` and confirmed the PokiNative issues URL is embedded in the executable.
- Did not start the launcher or build/test the game.

## Rebuilding the 0.4.2 Windows test launcher (2026-11-19)

- Built the Windows launcher and `recomplauncher.json` in `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\windows`.
- Verified the executable file and product versions are `0.4.2.0` and `0.4.2`; the launcher is 56.8 MiB.
- Verified the packaged manifest SHA-256 matches the source manifest. Payload and .NET build intermediates are outside the source tree under `.build`.
- No launcher startup or game build/test was run.

## Copy validation before setup (2026-11-19)

- Added explicit copy validation to `tools/extract.py`: setup now rejects base titles other than Pokémon Scarlet or Pokémon Violet and rejects an update whose title ID does not match the selected base.
- Kept the existing 4.0.0 patch-site check as the version guard: `tools/fps_patches.py` rejects instruction mismatches and reports "another game version" instead of building from a bad copy.
- Added synthetic unit assertions for supported Scarlet/Violet title IDs and wrong-base/wrong-update copies. No game files or keys were used.
- `recomplauncher.json` still has no verified size/CRC32 dump entries because the repository does not contain source-verifiable Redump or No-Intro values for these cartridge/container dumps; the new title-ID checks do not invent known-good dump hashes.

## RDNA 3 device loss with transform-feedback synchronization enabled (2026-11-19)

- A reported AMD Radeon 780M (integrated RDNA 3) on AMD proprietary driver 26.11.2 (LLPC), Vulkan 1.4.359, still lost the device with `TOTK_XFB_SYNC=1` explicitly active. Transform feedback was active; graphics pipeline libraries were off.
- The last GPU breadcrumb reached the start of part of submission 4895; `vkQueueSubmit2` for part 4897 then returned `VK_ERROR_DEVICE_LOST` (-4). The driver supplied no fault addresses or vendor data. The per-draw barrier mitigation alone did not prevent this 780M failure, but the breadcrumb does not identify the failing operation.
- The process/system commit report was 4,964 / 16,410 of 29,759 MiB, not evidence of system commit exhaustion. The “released textures under VRAM pressure: dropped above 90%” line reports the configured budget threshold, not proof that it was crossed. A texture-view type mismatch bound a stand-in around frame 2,400 and needs correlation, not attribution.
- The log also says there was no FPS patch table and the game was shipping 30 FPS whole-vsync steps despite a 60 FPS limit; confirm the patch table before treating this run as a 60 FPS test. The 256x256 view mismatch remains a separate rendering clue.
- Read all 11 comments in [issue #18](https://github.com/Grunttanamo/PokiNative/issues/18) through 2026-11-16. RX 7900 XTX reports confirm `TOTK_XFB=0` avoids the crash but corrupts skinned models; AMD Radeon Developer Panel Crash Analysis avoids it with models intact; and `TOTK_XFB_SYNC=1` still crashes. An RX 9070 XT (RDNA 4) completed character creation with defaults. The 780M's layout-2 buffers (0x510 bytes each) match a later RX 7900 report.
- Next: instrument and validate the transform-feedback buffer offsets/ranges passed to `vkCmdBindTransformFeedbackBuffersEXT` during the heavy opening scene; do not repeat the already-failing barrier test. A one-run `TOTK_XFB=0` on the 780M could confirm the same path, with broken models expected. Keep the 256x256 view mismatch as a separate rendering clue.

## Building branded 0.4.2 test launchers (2026-11-19)

- Built the Windows launcher and `recomplauncher.json` in `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\windows`; the launcher is 56.8 MiB.
- Built Linux packages in `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\linux`: generic, versioned and Steam Deck AppImages (239.9 MiB each) and a complete folder archive (238.4 MiB). The payload contains 765 source files and Linux dependencies; the desktop entry displays PokiNative.
- Verified all four Linux package checksum sidecars. Used `--skip-self-check`; no launcher was started, and no game build or test was run.

## Updating and building the 0.4.2 test launchers (2026-11-19)

- Bumped Windows and Linux launcher metadata, the Linux internal build revision, AppImage asset name and user-agent, and the Linux self-check label to 0.4.2. Updated the README and Linux launcher guide; added draft upstream release notes in `docs/releases/0.4.2.md`. Kept 0.4.1 notes and earlier progress entries as historical records.
- Added `--out` and `--skip-self-check` to `tools/make_appimage.py`, so Linux test package output and .NET intermediates can stay outside the source tree without launching the package checks.
- Built the Windows launcher at `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\windows\PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.2.0) with `recomplauncher.json`.
- Built Linux packages under `C:\Users\Admin\Downloads\PokiNative-0.4.2-test\linux` in WSL Ubuntu 24.04: AppImages (239.9 MiB each) and a complete folder archive (238.4 MiB). Its payload contains 765 source files and Linux dependencies.
- Verified the Windows version metadata, manifest identity and Steam Deck AppImage checksum. No launcher self-checks or game build/test were run.

## Rebranding visible launcher and game-window names (2026-11-19)

- Changed the Windows and Linux launchers' displayed branding, desktop/shortcut labels, and user-facing status messages to PokiNative; changed the Windows and SDL game-window titles to `PokiNative`.
- At the time, kept executable/AppImage filenames, install directories, settings and save locations, app IDs, update asset identifiers, and the upstream PokiNative repository URLs unchanged for compatibility. Bumped the Linux internal pin revision to 0.4.2.1 so an updated launcher could replace the prior 0.4.2 copy at the same path.
- No launcher/game build or tests were run for this branding change.

## Building the 0.4.1 Windows test launcher (2026-11-19)

- Added `tools/make_launcher.py --out <directory>` to place the test launcher, RecompLauncher manifest, payload, and .NET intermediates outside the source tree. Documented it in `docs/launcher.md`.
- Built `PokiNative-Launcher.exe` at `C:\Users\Admin\Downloads\PokiNative-Launcher-0.4.1-test\PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.1.0) and copied the matching `recomplauncher.json` beside it. The payload contains 814 files (5.7 MiB).
- Verified the executable's version metadata and the manifest's SHA-256 against the source. Did not launch or test the launcher or game.

## Fixing the transform-feedback compile error (2026-11-19)

- `runtime/vk_xfb.c` called `cfg_get("TOTK_XFB_SYNC")` without including `cfg.h`, the header that declares `cfg_get`. Added the missing include; the reported pointer-conversion diagnostic was a consequence of the missing declaration.
- Per the maintainer's instruction, no game build or build test was run. The maintainer can rerun the same build command to confirm the compile fix; any requested test-build output should be outside the source tree.
- Attempted the requested 0.4.1 game build with output directed outside the source tree to `C:\Users\Admin\Downloads\PokiNative-0.4.1-test`. It stopped before compilation because `game/extracted/update/exefs/main` is missing (`run tools/extract.py first`); the external output folder was not created. `config.local.toml` and the generated layout are also absent, so extraction cannot proceed here. Do not send game files or keys. No binary was built or tested.

## RecompLauncher support (2026-11-18)

- Workflow preference from the maintainer: do not build PokiNative or test a game build unless explicitly asked. When test builds are requested, place their outputs outside the source tree. The launcher packages built for this task remain under the ignored `dist/` folder.
- Added the RecompLauncher manifest at the repository root with XCI setup, the 4.0.0 update, optional DLC, the player's shared `prod.keys`, INI settings, save and log locations, and Windows/Linux start and prepare commands. `--prepare` reuses each launcher's existing build path, reports progress, and writes `.pokinative-recomp-ready`; `--play` starts the built game without opening the launcher UI. Default no-argument launcher startup is unchanged.
- Set the manifest minimum to RecompLauncher 0.90.0-beta.51, the first version that recognizes the `prepare.done` marker and avoids rebuilding a game already set up by PokiNative.
- RecompLauncher cannot request the firmware folder required by an NSP base game, so the manifest offers XCI only. The launchers still accept NSP with firmware through their normal Setup pages. No `game.dumps` entries were added because verified size/CRC32 values were not available.
- The Windows packaging script now creates `PokiNative-0.4.1-Windows-x64.zip` with the launcher and manifest. The Linux AppImage script places the manifest at the AppImage root and beside the folder-package binary, and creates the versioned `PokiNative-0.4.1-linux-x86_64.AppImage` release asset. `tools/make_launcher.py` also uses the existing `build/source-files.json` snapshot if Git metadata is unavailable.
- Added the exact light/dark RecompLauncher badge and quick-start note to the README, and updated the launcher guides.
- Validation: the manifest passes the official JSON schema; both launcher projects build with zero warnings/errors; the normal Windows launcher remained open during a four-second no-argument startup check; the packaged Windows CLI returns exit code 1 for invalid setup input. Linux synthetic self-checks passed 20 locally, 30 in the folder package, and 31 in the AppImage, including manifest presence at the AppImage root and game-content exclusion. Static `tools/check_launcher.py` checks pass. The Windows ZIP contains the launcher and a byte-identical manifest; the Linux release AppImage checksum matches its sidecar. No game files or keys were used.
- Remaining verification: no end-to-end RecompLauncher setup or game launch was run because no player-owned game files were available. Steam Deck gameplay also remains untested. `tools/check_content.py` could not enumerate files because this workspace has no Git metadata; the Windows and Linux package checks found no game-content files. `tools/check_launcher.py --payload` passed its synthetic assertions but still exits nonzero when Windows cannot remove its temporary build directory (`WinError 32`).
- No commit, release, or pull request was created.

## 0.4.1 upstream pull request preparation (2026-11-18)

- The user is preparing a pull request to the original PokiNative repository for a possible 0.4.1 release. The original maintainer's discontinuation notice remains unchanged; release and issue links continue to point to the original repository.
- The user confirms the RDNA 3 transform-feedback mitigation is not in the published 0.4.0 release and wants it included in 0.4.1. The working tree contains the runtime implementation in `runtime/vk_xfb.c` and RDNA 3 detection in `runtime/vk_caps.c`; the release notes now introduce it in 0.4.1.
- Launcher version metadata and the Linux AppImage asset name are updated to 0.4.1. Draft release notes are in `docs/releases/0.4.1.md`. Build and self-check results will be recorded after validation.
- `tools/check_content.py` and all six static checks in `tools/check_launcher.py` pass. The Windows launcher was rebuilt as `dist/PokiNative-Launcher.exe` (56.8 MiB, file version 0.4.1.0), with `dist/recomplauncher.json` copied from the source. All nine synthetic payload assertions pass, but `tools/check_launcher.py --payload` exits nonzero because Python cannot remove its temporary build directory (`WinError 32`, directory in use); retrying with .NET build servers disabled had the same cleanup error.
- Rebuilt the Linux AppImage and complete-folder archive under WSL2. Both packaged self-checks pass all 28 checks; the payload contains 765 source files and excludes game data and keys. SHA-256 sidecars were generated and verified against both artifacts.
- These are packaging and synthetic-data checks, not a clean game installation or gameplay test on Windows, Linux or Steam Deck. No commit, tag, release or pull request was created.

## 0.4.0 local test launcher build (2026-11-18)

- Built the Windows test launcher at `dist/PokiNative-Launcher.exe` (56.6 MiB) and copied the root `recomplauncher.json` to `dist/recomplauncher.json`. The copied manifest matches the source file. The Windows build includes the current repository payload and is for local testing, not a published release.
- `tools/check_launcher.py --payload` passed all static checks and all nine synthetic payload-unpacking checks. The check confirms the packaged build behavior; it does not replace a real game installation or gameplay test.
- Built `dist/linux/PokiNative-Linux-Launcher-0.4.0.AppImage` (239.9 MiB) and the complete Linux folder archive in Ubuntu 24.04 under WSL2. Its packaged self-check passed all 28 checks; the AppImage also passed a separate self-check with `--appimage-extract-and-run --self-check --require-payload`. The payload contains 764 source files and Linux tool dependencies, and the check confirms it excludes game data and keys. This verifies packaging, not installation or gameplay on a Steam Deck. No game files were used or packaged.

## Project discontinuation (2026-11-18)

- The maintainer announced in the README that PokiNative development is discontinued. The repository remains available under its license for anyone who wants to fork or continue the project. Version 0.4.0 is the last release from the original maintainer; no further development is planned by them.

## 0.4.0 clean-install feedback (2026-11-17)

- Follow-up: the maintainer confirmed the Steam Deck fresh install now builds, Windows fullscreen uses the full display, and the revised AO/indirect-light tiers work. The text-entry buttons showed white system-background pixels at their rounded corners; the owner-draw path now paints the complete button rectangle with the dialog background before drawing the rounded fill. A new local Windows test launcher was packaged, but the character-creation fix remains open.
- Character-photo capture was reproduced with an isolated profile in the playground. The game's 1440x864 BC1 photo buffer was dumped before the UI displayed it. At 1920x1080 output, the face is centred at roughly x=720 inside that buffer; at 2560x1440, the face is around x=1040, and the card shows only part of it. The offset change is approximately the 320-pixel difference between the two output centres. The photo capture appears to keep the original 1920x1080 crop origin while the output grows, so moving the UI photo alone will not correct the source image at every resolution. The independent 1280x840 character render target contains the complete centred character; the error happens later in the capture chain. This is evidence for a crop-origin mismatch, not yet a proven game-code patch site. The temporary BC1 diagnostic and isolated ini changes were removed from the playground runtime/build afterward; raw capture files remain under the ignored `C:/PokiNative/.staging/character-photo/` for analysis. No game memory budgets were altered.
- A second local-only guest call-stack probe found both copies into the 1440x864 photo texture at `main+0xb59668` via `main+0xb500bc` and `main+0xb4f9c8`. The first capture comes from `main+0xb4f7d4`; the later copy of the saved photo comes from `main+0xcd03d8`. Both copies use region `(0,0,1440,864)`, so the incorrect origin is upstream of this common transfer helper. The probe was removed and the playground game rebuilt. The next targeted investigation is the first capture's source-image/crop calculation, before changing any guest patch site.
- A controlled tester run kept game output at 1920x1080 and set `RENDER_SCALE=67`; the profile photo worked. This confirms the failure follows the game output/canvas resolution, not the 3D scene scale. Workaround: keep Game resolution at 1920x1080 and lower only 3D render scale. The actual low-output-resolution crop correction remains open: the known guest call sites identify the photo copy, but not the source crop calculation, so no runtime patch is safe yet. No further exploratory tester run is needed before tracing that calculation; request a tester only for a targeted verification after a candidate fix.
- Added guest call-site metadata to the existing photo diagnostics: `TOTK_READBACK_LOG=1` now identifies the texture-to-buffer copy caller, while `TOTK_WRITE_LOG=1440x864` identifies the buffer-to-photo-texture copy caller and matching compute-dispatch callers. These logs contain addresses and dimensions, not image bytes. `python tools/check_compile.py` passed (130 files); `git diff --check` passed. Next: make a test build, set output to 1280x720 with the normal render scale, capture one profile photo, and share that run's `pokinative.log` so the source/crop path can be traced.
- The maintainer's Windows fresh installation in `W:\\PC Ports\\PokiNative` built the game successfully. Its launcher SHA-256 matches the local 0.4.0 test package. The two existing compatibility settings are present in both launchers; the proposed PR #50 import-arena switch remains excluded for the corruption and crash reports noted below.
- The Linux fresh-install log failed only at the final game link: bundled SDL3 and Vulkan libraries reference glibc symbols newer than Zig's default Linux link target, and LLD rejected the unresolved shared-library references. The portable build now permits those shared-library references at link time. A full Linux rebuild linked 526 objects, and the resulting game passed `--selftest` when run in WSL with the bundled libraries. The rebuilt AppImage and folder archive passed 28 packaged launcher checks. An actual Steam Deck fresh-install check is still required to verify the fix on the target system.
- Windows fullscreen now switches to the monitor-sized borderless window before Vulkan queries surface capabilities for its first swapchain. Both launchers disable the Window size choice while fullscreen is selected. A local fullscreen probe with a 1280x720 saved window size and a 3840x2160 game image observed a 2560x1440 window and 2560x1440 swapchain on the 2560x1440 monitor. The probe's exact-pixel comparison still failed by a small color difference, so gameplay presentation remains to be checked.
- The Windows game text-entry dialog now uses the launcher's dark palette, larger Segoe UI text and custom buttons, keeping its native edit control and controller behavior. A native build and `--selftest` passed; the service probe reached its 12/12 software-keyboard cases, although the whole service suite still reports unrelated version-specific override failures.
- Ambient occlusion and indirect light already used distinct sample counts and strengths for Low, Medium and High. Their differences were small. The local shader now uses closer samples and more distinct strengths to address the reported weak tiers and detached contact effects; it compiled and the Windows game built. Visual quality still needs a gameplay check.
- New character-creation evidence shows photo ID framing wrong at every tested output except 1920x1080, low-resolution character framing wrong at 800x450, 854x480 and 1280x720, and misplaced bodies at some narrow aspect ratios. These are unresolved rendering problems; the 1920x1080 choice is the current workaround for character creation. No game-owned heap or shadow allocation was changed for these fixes.

## 0.4.0 candidate preparation (2026-11-17)

- Windows and Linux launcher versions are set to 0.4.0 locally. Linux Settings now exposes the same Render scale choices as Windows, including the new 800x450 option, as well as FSR 2, ambient occlusion, indirect lighting, detail distances and town-person count. Render scale is enabled only when the installation has the verified host-target marker. The Linux self-check passed 19 checks; both launcher projects build without warnings.
- The 800x450 host render target was added without changing the game's 268 MiB graphics pool or application pool. A native playground build, `--selftest` and `TOTK_SVHOST_TEST=1 TOTK_OUTPUT_RES=800x450 --boot` passed; the boot log confirms 800x450 images and unchanged pools. Gameplay at this size remains a maintainer test.
- Both launchers identify `.xci` and `.nsp` as base-game formats. An NSP base requires a console firmware folder containing system `.nca` files; the Windows file picker now shows both formats by default. The existing extraction support for NSP was retained, and the setup help and German launcher guide were corrected.
- PR #76's mod-state reconciliation was adapted for the Windows Mods page: when `mod_files=0` is set outside the launcher, the page no longer claims mods are active and its saved list follows the setting. A payload extraction check in a path with spaces passed. A built game also reached its first graphics call through a path with spaces; a complete fresh installation there remains to be tested.
- PR #73's RecompLauncher integration was adapted locally: `--prepare` uses the Windows launcher's existing build path and accepts paths with spaces, plus an NSP base with `--firmware`. The `recomplauncher.json` manifest is copied beside the release launcher. RecompLauncher's current manifest format cannot request a firmware folder, so that external frontend offers the XCI route; PokiNative's own Setup tab and headless CLI accept NSP with firmware. The external frontend still needs an end-to-end installation test.
- PR #50 was reviewed but not included, including as an optional compatibility setting: its author reported crashes and Oodle-corrupt input with the import arenas enabled. That is an unsafe diagnostic for a 0.4.0 candidate until the corruption is isolated. PR #75 remains deferred as requested. No commit or push.
- The 0.4.0 Linux AppImage and complete-folder archive were built from this source snapshot. Both packaged launcher self-checks passed 28 checks, including payload extraction with spaces, settings round trips and the Steam Deck controller preset. The AppImage contains 763 source files and portable Linux tools; no game data is included. The portable Zig compiler wrappers are now generated by the packaging script, and a simple compiler invocation passed.
- Final content and Windows launcher-payload checks passed. Remaining release gates: a Windows test launcher for fresh XCI and NSP installation, Steam Deck installation/gameplay, a RecompLauncher end-to-end check if available, then final settings and gameplay checks. These are not yet release claims.

## Playground transfer (2026-11-16)

- The tested launcher, runtime and build-source changes through this date were copied into the main working tree without a commit or push. The sections labelled *playground only* below describe where the original tests were run; they are retained as a record of the evidence and are not release claims.
- A later rebuild briefly omitted the verified Render-scale patch table, leaving every choice at 1920x1080. Regenerating with the combined table restored 3840x2160 and 5120x1440 in boot checks. The lifter now rejects the FPS-only table when Render-scale support is verified. Full gameplay after this rebuild remains to be checked.

## Opt-in matched shadow-memory budget experiment (2026-11-16, playground only)

- Added an isolated `TOTK_SHADOW_BUDGET_TEST=1` path for 4096x4096 shadows. It adds **180 MiB** to PokiNative's application ceiling, patches Violet's compressible NVN GPU pool from **268 to 448 MiB** at the verified `main+0x146e770` site, patches Violet's `GlobalHeap` fixed addend at verified `main+0x2b7db00` by **180 MiB**, and reports the two 4096 shadow textures at their real storage sizes (depth 128 MiB and R8UI 32 MiB) instead of the original 1024 sizes (8 and 2 MiB). The 150 MiB real increase has 30 MiB of margin. PokiNative does not modify SDK code; the SDK sees the larger application-memory report. The experiment refuses to start if either game patch site is unavailable or `TOTK_APP_POOL` overrides the shared ceiling.
- Two identical short starts, differing only in that switch, confirmed the actual chain. **Off:** application ceiling 3285 MiB, SDK initial map 3165.5 MiB, GlobalHeap 3011.082 MiB, NVN compressible pool 268 MiB, shadow sizes reported 8/2 MiB. **On:** ceiling 3465 MiB, SDK map 3345.5 MiB, GlobalHeap 3191.082 MiB, NVN pool 448 MiB, shadow sizes reported 128/32 MiB. Other main NVN pools remained 350 and 50 MiB. Logs: `build/shadow-budget-tests/startup-off.log` and `startup-on.log` (ignored local build output).
- The early SDK `MapPhysicalMemory` failure `0x10801` still occurs in both startup captures: the larger map consumes the extra 180 MiB and the failed 512 KiB request again sees only about 0.164 MiB of runtime headroom. The startup reached NVN pool and shadow-texture creation in both modes, with no fatal error before the timed stop. This does not establish gameplay stability or visibility. `Test-ShadowBudget-On.cmd` and `Test-ShadowBudget-Off.cmd` open the local preview launcher targeting this playground checkout, set 4096 shadows in the child process, and change only the experiment flag; after play they save separate logs under `build/shadow-budget-tests/`. The local preview launcher was rebuilt; its payload excludes `.staging/` and includes no game or generated files.
- The normal path is off by default and retains the existing host-owned shadow behavior. Lift: 0 unsupported instructions, 404 generated files compiled; native build and `--selftest` passed (0 failures). No commit or push.
- Maintainer gameplay check with **On**, archived at `build/shadow-budget-tests/20261116-194839-on-playtest.log`: the log confirms the 3465 MiB runtime ceiling, 3345.5 MiB SDK map, 3191.082 MiB GlobalHeap, 448 MiB compressible NVN pool, and truthful 128/32 MiB shadow storage. Violet accessed the map UI archives and continued through more than 3000 rendered frames; town-person samples reported 2632-2823 / 3191 MiB GlobalHeap used with 48 people configured. The game exited on window close without a fatal error. The maintainer saw no map crash, missing town NPCs, flicker, or despawning in this run. This verifies the **On** path really ran and is a positive gameplay result, not a general proof across locations/settings. The launcher wrapper initially returned before the GUI game started and missed its automatic log copy; the log was archived manually and the wrapper now waits for the local game process.

## Memory budget ownership chain (2026-11-16, playground only)

- The consolidated evidence map, including both proven branches and the remaining ownership gaps, is in `docs/memory-hierarchy.md`. It distinguishes runtime accounting, SDK page allocation, Violet's `GlobalHeap`, Trinity named heaps, NVN pools, and host VRAM.
- Follow-up live pointer trace: Violet initializes its static `GlobalHeap` instance at `main+0x4763918` through `main+0x2b7da90` -> `main+0x13eca54`. `main+0x2b7da90` calls Nintendo SDK's `nn::os::QueryMemoryInfo` (`sdk+0x379a70`, imported through `main+0x343fa40`) and reads its `MemoryInfo+0x20` field. The SDK obtains application total/used from GetInfo IDs 21/22; PokiNative's `runtime/memory.c` supplies those from its application ceiling and committed guest pages. The SDK computes the `+0x20` field after subtracting its own tracked reservations. In this startup it is ~91.082 MiB. Violet adds a fixed 2920 MiB (`0xB6800000`), yielding the observed **3011.082 MiB** at `GlobalHeap+0x28`. Its stored immediate parent is the separate static allocator object at `main+0x47639c8`. Thus 3011 MiB is a game calculation based partly on the SDK's memory report, not an independent Switch kernel limit or the 3165.5 MiB map size.
- The three large NVN pools follow the same game setup path `main+0x1587a5c` and the same object allocator pointer in one startup capture. Their *backing storage* requests of exactly 350/268/50 MiB go through `main+0xb40eb0`, which selects one of two `nn::mem::StandardAllocator` instances in the global manager at `main+0x4740ee0` (72-byte stride, selected by size/alignment). The imported `StandardAllocator::Allocate` leads through the SDK `CentralHeap`/physical-page path, and subsequent NVN pool initializations use the returned addresses. Thus the traced backing-allocation chain reaches the SDK allocator directly; it does not pass through a named `TrinityHeapType` heap in the observed call chain. A separate object seen inside the pool-setup helper had the same vtable as `GlobalHeap` but a different address and a 256 MiB field; one traced invocation requested zero bytes at that point. It cannot be identified as the parent of the 350 MiB backing allocation. No observed pointer links these pools to `TrinityHeapType::Gfx2` yet.
- The temporary probes were confined to three ignored generated game-code files. They were byte-for-byte restored, the three generated chunks recompiled into the normal game, `--selftest` passed (0 failures), and `git diff --check` passed. The capture is saved locally in `build/memory-chain-probe.log`; no commit or push.
- The top guest-visible ceiling is PokiNative's Horizon-like runtime: `runtime/memory.c` sets `DEFAULT_POOL = 0xCD500000` (3285 MiB), unless `TOTK_APP_POOL` is specified; the default also adds `res_heap_extra_bytes()` when resolution settings require it. `mem_info` exposes this as application memory. `alias_map` enforces it against distinct committed alias pages plus guest heap and loaded module images. This is a capacity limit, not one physically contiguous allocation.
- At `nninitStartup`, Nintendo SDK's `StandardAllocator` / `CentralHeap` obtains a mapped guest range `0x57a280000..0x640000000`, 3165.5 MiB, through `MapPhysicalMemory`. All 18 later traced physical maps of at least 8 MiB (#3-#20 in `build/memory-budget-startup.log`) lie **within** that range, including the 350, 268 and 50 MiB NVN pool backing ranges. These mappings overlap/reuse the parent range and must not be added to 3165.5 or to one another as independent consumption. This is an observed address-containment relationship; the exact SDK allocator bookkeeping still needs separate tracing.
- Violet's `trinity_config` is a separate game-level policy. `main+0x146e5f0` conditionally replaces configuration values, and `main+0x11e1a60` passes the first group to `main+0x11e3664` to allocate named `TrinityHeapType` sub-heaps. Their current sizes in MiB are: JobScheduler 90, Gfx2 900, Vfx2 68, Physics 140, Ui2d 32, Fs 800, Lua 104, Sound 64, EventSystem 8, Object 256. `JobScheduler` was identified from the game's original string at `main+0x3b368d3`; it was previously listed as unnamed. The ten requested sizes sum to 2462 MiB, but this is a configuration sum, not an additional kernel mapping.
- The nested configuration group changes 384/320/48 MiB to 350/268/50 MiB. The game requests those three sizes through its allocation wrapper and immediately creates matching NVN memory pools. They are GPU-visible *pools* inside the already mapped guest range, not 668 MiB to add above the SDK block. The remaining open edge is whether a named `TrinityHeapType` heap owns the allocator used for these backing requests; the observed address and call chains do not establish that link.
- No memory size, allocator result, game setting, or generated game file was changed for this analysis. No commit or push.

## Violet's named sub-heaps: 900 MiB Gfx2 and 800 MiB Fs (2026-11-16, playground only)

- A temporary local-only probe at `main+0x146e5f0` confirmed that the current Violet 4.0.0 startup actually changes the first table group's `+0x08` value from **768 to 900 MiB** and its `+0x28` value from **1024 to 800 MiB**. The nested values change from 384/320/48 to 350/268/50 MiB, matching the live NVN pools below. The capture is saved in `build/memory-budget-table-startup.log`.
- Static data flow from that table to `main+0x11e1a60` resolves the names: `+0x08` (900 MiB) is passed with the game's own `TrinityHeapType::Gfx2` string, and `+0x28` (800 MiB) with `TrinityHeapType::Fs`, to `main+0x11e3664`. That function stores the requested size and calls its underlying allocator to construct the named sub-heap. The other entries in the same table map to `Vfx2` (68 MiB), `Physics` (140 MiB), `Ui2d` (32 MiB), `Lua` (104 MiB), `Sound` (64 MiB), `EventSystem` (8 MiB), and `Object` (256 MiB). The first `+0x00` value becomes 90 MiB and is `TrinityHeapType::JobScheduler`, as confirmed from the original main image.
- The large 3165.5 MiB SDK mapping happens earlier, during `nninitStartup`; the game then creates these sub-heaps from that memory through its allocator. Their 900/800 MiB sizes therefore need not show up as separate `MapPhysicalMemory` calls. This establishes who chooses and consumes those sizes without changing either size. The temporary generated-code probe was removed, the normal game rebuilt, and `--selftest` passed (0 failures). No commit or push.

## Live budget and NVN pool correlation (2026-11-16, playground only)

- Added an opt-in read-only `TOTK_MEM_BUDGET_TRACE=1` trace for successful physical maps of at least 8 MiB (first 64) and NVN pools of at least 8 MiB. Both log the guest call chain. It is off by default and changes no allocator result, memory size, or game setting. A local Windows build and `--selftest` passed. Two unattended startup captures were closed normally; no gameplay conclusion is drawn from their frame times.
- The startup trace distinguishes a **3165.5 MiB** SDK `StandardAllocator` mapping during `nninitStartup` from later sub-pools. In the same game initialization chain (`main+0x1587a5c`, `nnMain+0xac`), the game maps and creates three large NVN pools: **350 MiB**, flags `0x22` (`CPU_UNCACHED|GPU_CACHED`); **268 MiB**, flags `0xa1` (`CPU_NO_ACCESS|GPU_CACHED|COMPRESSIBLE`); and **50 MiB**, flags `0x12` (`CPU_UNCACHED|GPU_UNCACHED`). Their physical mappings are 0.2 MiB larger, consistent with allocator overhead/alignment. These match the nested `main+0x146e5f0` size substitutions 384 -> 350, 320 -> 268, and 48 -> 50 MiB respectively. The 268 MiB pool is the known game graphics/render-target pool. A later **48 MiB** `0x12` NVN pool comes from a separate `main+0xcdefe0` initialization path. The remaining large physical maps lack matching NVN pools and should be treated as SDK/game allocations, not labelled graphics memory solely from their sizes.
- This identifies actual NVN pool consumers and allocation paths. The current data does not support expanding the application ceiling or claiming the boot `0x10801` causes missing objects. No commit or push.
- A temporary, local-only probe of the generated `main+0xb40eb0` allocation wrapper (then removed and rebuilt) showed requests of exactly 350, 268, and 50 MiB with 4096-byte alignment immediately before those NVN pools are made. Other observed requests included 66, 62.4, 39.6, and 48 MiB; the initial 3165.5 MiB map originates in `nninitStartup` rather than this wrapper. The first-group 900 and 800 MiB entries did not appear as separate kernel mappings, because they are consumed later as named game sub-heaps (see above). The capture is saved locally in `build/memory-budget-startup.log`. The temporary generated-code probe was removed, the game rebuilt, and `--selftest` passed (0 failures).

## Violet's internal memory-size decisions (2026-11-16, playground only)

- Static analysis of the locally generated Violet 4.0.0 code found the game's size-adjustment function at `main+0x146e5f0`. It obtains a configuration object through `main+0x146e944` and `main+0x146ea10`; that path references the `trinity_config` identifier in the original main image. The function checks several current 64-bit size fields and conditionally substitutes hard-coded values. Examples in MiB: first group offset `+0x00`, 32 -> 90; `+0x08`, 768 -> 900; `+0x28`, 1024 -> 800. In the nested group at `+0x40`, offset `+0x18` is 384 -> 350, and `+0x20` is 320 -> 268. The 320 -> 268 site is the previously traced graphics pool; the later analysis above resolves the named consumers of the first group. These are game decisions, separate from the runtime's 3285 MiB application ceiling.
- The boot-time `0x10801` is earlier in `nnMain` and follows the SDK's `StandardAllocator` / central-heap page acquisition. This trace does not pass through `main+0x146e5f0`, and a single failed 512 KiB request cannot identify one of the game's later sub-pools. The gameplay log reports a distinct `GlobalHeap` of 3011 MiB (`main+0x4763918`, total at `+0x28`, used at `+0x38`); 24 samples ranged from 2338 to 2631 MiB used, so this run shows no GlobalHeap exhaustion. This heap is below the 3285 MiB application pool and must not be conflated with it. Previous experiments with a larger application pool did not fix missing objects. No memory limits, tables, or generated game files were changed.

## First guest memory-limit trace, Violet startup (2026-11-16, playground only)

- The current 4K-render gameplay log has one `0x10801` at `nnMain` startup, before graphics initialization or world streaming; the same `MapPhysicalMemory 0x341b00000+0x80000` request appears in earlier logs. The SDK call chain is `nn::os::detail::VammManager::AllocateMemoryPages` -> `nn::nlibsdk::heap::TlsHeapCentral::AllocPhy_` -> `SplitSpan_` -> `CentralHeap::Alloc` -> `nn::mem::StandardAllocator::Allocate` -> game callers (`main+0xb40f10`, then `main+0x2a64b24`, reaching `nnMain+0xa4`). This is not evidence of a 4K texture allocation; the SDK asks the kernel for a 512 KiB page range, of which 256 KiB would be newly committed.
- The 3285 MiB ceiling comes from `runtime/memory.c`'s `DEFAULT_POOL = 0xCD500000` (unless `TOTK_APP_POOL` overrides it). `mem_info` exposes this as application memory, and `alias_map` refuses fresh mappings when `alias_bytes + heap_size + module_image_bytes + fresh_bytes > L.pool`. At the failure, mapped alias pages were 3192.754 MiB, module images 92.082 MiB, heap 0, leaving 0.164 MiB; the new 0.250 MiB cannot fit. The earlier enlarged-pool test still hit the boot limit and did not fix missing objects, because the game consumed the additional reported memory. The game's separate internal budget table near `main+0x146e6xx` and its `GlobalHeap` remain distinct from this kernel ceiling. The trace identifies the failing allocator path, but not yet the game sub-pool that owns the request or the source of the individual table sizes. No pool size or allocator behavior was changed.

## Guest memory-limit backtrace for issue #74 (2026-11-16, playground only)

- Added an opt-in `TOTK_MEM_LIMIT_TRACE=1` diagnostic at the `MapPhysicalMemory` SVC. On a `0x10801` result it logs the requested guest range, the exact guest SVC location and the existing `kern_backtrace` frame-pointer chain. It records failures 1-4, then powers of two, so SDK retries cannot flood the log. This uses the live guest `Cpu` register state; a Windows/Linux host backtrace from `memory.c` would mainly show runtime dispatch functions. The existing `memory.c` budget log remains next to it. By default the new trace does no work on successful mappings and emits no stack frames. No application/GPU pool size or game allocator was changed.
- The setting can be placed as `mem_limit_trace = 1` in the local `pokinative.ini` or supplied through the environment. It is for one focused report of the first real allocation failure and its later retry sites. The stack identifies callers, not automatically the owning sub-pool; that still requires correlating allocation initialization and lifetime. Native build, `--selftest` (0 failures), local preview launcher build, content guard and launcher checks pass. The diagnostic has not yet been triggered in gameplay. No commit or push.

## Issue #74: optional large texture-pack filters (2026-11-16, playground only)

- Reviewed [issue #74](https://github.com/Grunttanamo/PokiNative/issues/74). The reporter's 19,911 recognized replacements exceed `data_patch.c`'s former 16,384-entry **host** field array. The separate `MapPhysicalMemory` failure is `LimitReached`: the requested new guest pages plus already mapped alias, heap and module pages exceed the game's configured application pool. The reporter's 16 MiB plus `.bntx`-only selection ran 19,848 replacements in limited tests, but did not prove the full pack or all gameplay stable.
- Replaced the two fixed host-side field arrays with growing allocations. A failed allocation leaves fields out and disables all mod-file replacements if a paired `modsize` field cannot be kept. This removes the 16,384 host-field cutoff without enlarging the guest application pool, GPU pool or shadows. `MapPhysicalMemory` failures now log the new pages requested, available guest budget and its alias/heap/module components; the return code and allocation policy are unchanged.
- `tools/mod_files.py` now accepts optional `--max-size-mib` and `--bntx-only` filters, reports selected and skipped counts, and replaces its output manifest atomically. The Windows launcher's Mods page exposes No limit, 1/2/4/8/16/32/64 MiB and a BNTX-only switch. Both default off and are saved in the installation's local `build/mod_filters.json`, not the game's ini. Switching either regenerates the manifest; no original game or mod file is changed. The Linux launcher does not have a Mods page, but the Python tool works on both platforms.
- Focused local checks: Improved Dynamic LODs lists 2 files normally and 0 with BNTX-only. Pokémon Compass lists 1,467 normally and 140 with 1 MiB plus BNTX-only (112 over size, 1,215 non-BNTX, 568 unsupported); removing both filters on the **same** manifest restores all 1,467 entries. These counts test filtering and reversibility, not #74's 4K pack or gameplay. Windows game builds and `--selftest` passes (0 failures); the Windows launcher compiles, its test package builds in `launcher/bin/preview2/`, and `tools/check_launcher.py`, `tools/check_content.py` and `git diff --check` pass. No commit or push.

## Issue #71: Steam Deck gameplay result (2026-11-16, playground only)

- The maintainer tested the issue #71 AppImage on Steam Deck: all objects were visible again and none disappeared in that run. Linux graphics remain less polished than Windows, so this is a confirmed improvement rather than a complete Linux fix. The tested runtime source was restored from the local test AppImage into this playground and all seven issue #71 source files were verified byte-identical to its embedded payload before building #74. No commit or push.

## Issue review: deferred submit thread stack (2026-11-16, playground only)

- Reviewed the current open issues. Issue #69 includes a Windows fault report identifying a stack overflow in NVIDIA's driver on PokiNative's `submit defer` thread. The thread was created with a 64 KiB stack, unlike the platform's 16 MiB default used for other Vulkan workers. Changed only this worker to use the standard stack size (`plat_thread_spawn(..., 0)`). The existing `submit_defer = 0` workaround remains available. The native build, self-test (0 failures), content guard, and local preview launcher build passed; the reporter's RTX 3080 is needed to confirm the crash is fixed. No commit or push.
- Issues #71 and #74 have local follow-up work and test results above. Issue #46's request for 800x450 is only partly covered by the current 854x480 Render scale. Issue #72's Electric Gym crash has a reporter-confirmed 30 FPS workaround, not a root-cause fix. Issues #70 (different XCI used) and #67 (rebuild worked) have reporter-confirmed resolutions. Issue #60's ball-throw stutter remains under investigation; repeated unscripted runs are not a useful next step.

## Additional compatibility switch and Resizable BAR guidance (2026-11-16, playground only)

- Added an independent launcher switch for `hot_cool = 0` beside the existing `submit_defer = 0` compatibility mode. Both Windows and Linux Settings load its state from `pokinative.ini`; switching it off writes `hot_cool = 300`, the runtime's existing default. The runtime is unchanged. The switch may help some users but can cost performance over long sessions; gameplay benefit is unverified. The Windows Settings page also explains the general UEFI/BIOS steps for Resizable BAR and how NVIDIA users can verify it. Performance gain depends on the system. Built into the local `launcher/bin/preview2/` test launcher, without changing `dist/`. Windows and Linux builds, the launcher payload check, content guard, and 19 Linux self-checks passed; the latter checks both hot-memory switch states with a synthetic ini. No commit or push.

## Screen-space lighting gameplay check (2026-11-16, playground only)

- The maintainer confirmed that Original 1920x1080 render scale now works and that all Low/Medium/High levels of both Ambient occlusion and Indirect light run in a detailed Windows gameplay test, including 4K at High. Removed the experimental labels from both launcher Settings pages and their current guides. This confirms the tested Windows path; Linux gameplay and broader GPU compatibility remain unchecked. Future Windows test packages use `tools/make_launcher.py --test` and `launcher/bin/preview2/` instead of `dist/`. No commit or push.

## Screen-space lighting crash and Original render scale (2026-11-16, playground only)

- The maintainer's five most recent logs show every AO/indirect-light level that reached a processed scene frame failed on the GPU with `VK_ERROR_DEVICE_LOST` and an invalid read shortly after `lighting: 1 frames processed`. A controlled 1280x720 launch reproduced it. A colour-only passthrough through the same host images, copy and compute pipeline remained stable; adding one sampled depth read reproduced the fault. The new effect had called `vkCmdPushDescriptorSetKHR` directly while PokiNative's recorder queued the surrounding bind/dispatch commands. This allowed the GPU to execute with the wrong descriptor state. Changed the effect to `rec_push`, the recorder-aware descriptor path already used by DLAA. The original shader is restored. A hidden startup probe after the fix remained stable but did not reach a processed scene frame, so gameplay verification of the corrected depth sampling is still required. The playground's saved AO and indirect-light levels were reset from High to Off; all other settings were kept.
- The 1080p "Original" render-scale path returned from `res_init` before filling the `svhost` patch page, although `svhost` was enabled by the ini. The game's image-size reads therefore saw zero and Vulkan fell back to 1x1. The 1920x1080 branch now fills the same page as every other choice. A controlled boot logged actual 1920x1080 render passes and the unchanged 268 MiB game GPU pool; the earlier 1x1-only output is gone. A maintainer gameplay check remains.

## Experimental screen-space lighting controls (2026-11-16, playground only)

- Reviewed PokeV-Recomp PR #13: it fixes that project's Scarlet/Violet lighting-pass recognition so its already implemented GTAO and SSGI run. PokiNative has a different Vulkan replay and did not contain those effects. No PokeV shader or effect implementation was copied.
- Added an original, optional compute pass after Violet's known tone-map draw and before the HUD and temporal AA. It samples the scene depth and a copy of the tone-mapped colour, estimates contact occlusion from nearby depth, and adds a restrained screen-space colour bounce from nearby visible pixels. These are experimental approximations, not PokeV's XeGTAO/SSGI implementation or ray-traced/global lighting. Both are off by default; Windows and Linux Settings offer independent Off/Low/Medium/High choices. The runtime logs activation and processed-frame counts. Previous DLAA/FSR 2 and shadow settings remain independent.
- Two full-resolution RGBA8 images are allocated with VMA as host Vulkan resources and copied back into the scene before UI rendering. The game's GPU/application pools, shadow sizes, and game-visible texture sizes are unchanged. At 4K the two images consume about 63 MiB of host VRAM plus allocator overhead; GPU time and visual quality must be measured in actual gameplay, including colour correctness and depth behaviour. The effect can be switched off in Settings if it looks wrong. The native code, GLSL/SPIR-V, and both launcher frontends compile; gameplay visual verification is still pending. No commit or push.

## Detail-setting limits after town test (2026-11-16, playground only)

- At the maintainer's request, Windows and Linux Settings now stop at 48 town people and 80 m full-detail distance for both people and Pokémon. The available people counts are 12/24/36/48; people distances are game/16/32/48/64/80 m and Pokémon distances are game/20/40/60/80 m. Previously saved higher choices display and run at the new maximum. The game code also caps higher values from the ini or environment, so opening Settings is not required to apply the limit. No pool capacity or shadow allocation changed. Gameplay with this limit remains to be checked.

## Invisible buildings during high-detail town test (2026-11-16, investigation)

- The maintainer observed some buildings becoming invisible after traversing a city with all detail settings at their maximum, and began a lower-setting test. The test launcher's Mods page has no registered mods (`mods.json` is absent), but this copied installation retained `mod_files=1` in `build/game/pokinative.ini` and an old `game/mod_files.txt` containing two `Improved Dynamic LODs` replacements. The logs of both the 96-person and 48-person runs explicitly say those two mod files were loaded. The UI therefore did not reflect the actual game state. For the lower test the saved settings were `people_shown=48`, `people_detail=10`, `pokemon_detail=8`, 4K render output and 4096 shadows. The old runtime's multiplication log shows loaded first-detail thresholds of 24 m for both groups and then 240 m for people / 192 m for Pokemon. Its middle/far thresholds expand to 90,000/99,990 m and 72,000/79,992 m. This unintended interaction prevents attributing invisible buildings to the NPC count alone.
- Set the playground installation's `mod_files=0`; the old manifest is now inert. The Windows launcher also disables an orphaned `mod_files=1` before Play if no enabled, present mod is registered. This repairs copied installations with a stale setting while leaving a deliberately specified custom manifest path untouched.
- `sv_detail.c` now treats the launcher distances as minimum absolute distances based on Violet's original 8/15/30 m and 10/20/30 m tiers. It keeps each loaded game's or mod's already-higher threshold without multiplying it again. A 24/9000/9999 m mod entry at people level 80 m therefore becomes 80/9000/9999 m instead of 240/90000/99990 m. It also logs GlobalHeap used/total and NPC quality slots every 600 frames when more than 12 town people are requested. No pool capacity is changed. Gameplay with the corrected build remains to be verified.

## Vulkan Memory Allocator versus town-person limits (2026-11-16, review only)

- PokiNative already uses AMD's Vulkan Memory Allocator for host Vulkan images and buffers (`runtime/vk_vma.cpp`, `vk_device.c`, `vk_memory.c`), with `VK_EXT_memory_budget` when available and VMA block/allocation statistics in the VRAM log. `vk_headroom.c` even moves new VMA-block allocation work away from the render thread when there is budget headroom. Adding the library again would not expand the guest application's pool or Violet's GlobalHeap, nor change the town-person manager's limit or its invalid used counter.
- VMA statistics can help distinguish host VRAM pressure from game-side GlobalHeap pressure during high `people_shown` tests. The relevant next diagnostic is a synchronized report of GlobalHeap total/used/headroom, town-person quality slots and VMA VRAM budget at the same frame. No allocator or pool-size change was made for this review.

## Town people shown without pool growth (2026-11-16, playground only)

- Adapted PokeV-Recomp PR #15's static town-person manager limit to PokiNative with Settings choices 12 (game's default), 24, 36, 48, 60, 72, 84 and 96. This is separate from the wild-Pokemon population setting and the people/Pokemon mesh-detail distances. The runtime checks the Violet 4.0.0 manager vtable and guest memory before changing its limit each presented frame; an existing modded limit above the chosen value is respected.
- The PR's GlobalHeap underflow correction is adapted with a narrower guard: only a wrapped-negative unsigned used counter (high bit set and greater than the heap total) is reset to zero, and quality slots lost to it are restored from the last valid frame. A genuine used count above total is left alone. No application-memory limit, GlobalHeap capacity, 268 MiB GPU pool or shadow allocation changes were copied. This corrects an invalid counter, not a genuine lack of memory. At high counts the unchanged capacity may still cause real memory pressure or model-quality reductions; 96 exceeds the PR's tested maximum of 64.
- Windows and Linux Settings expose the choice; source adapted under MIT from PR #15 `a00907a`. The Windows native game and both launcher frontends compile, the game selftest passes, and the content and launcher payload checks pass. A populated-town playtest, especially at 72-96, is still needed to see whether genuine memory pressure reduces detail without any pool growth. No commit or push.

## PokeV-Recomp PR #15 review (2026-11-16, analysis only)

- PR #15 `a00907a` is distinct from the model LOD thresholds in PR #16. It changes the maximum number of simultaneously modeled static town people from the game's 12 to a choice of 24, 48 or 64; it does not change wild Pokemon visibility. PokiNative's existing `population` setting changes wild Pokemon counts, and `sv_detail.c` changes only full-detail model distances. Neither implements PR #15's town-person limit.
- The PR also clamps an invalid GlobalHeap used counter after travel and restores town-person quality slots lost because of that value. For more than 12 town people it reports 1 GiB more application memory, counts 512 MiB as used, and thereby expands the game's GlobalHeap and mapped memory by 512 MiB. This does not alter the separate 268 MiB graphics pool, but it does change game-visible memory accounting. PokiNative's earlier pool-size experiments caused missing entities and were rejected; no PR #15 code or memory change was copied. Next, if requested, isolate the NPC limit and heap-accounting behavior for separate measured tests before adopting any memory increase.

## More people and Pokemon detail distances (2026-11-16, playground only)

- The maintainer confirmed that the initial four-choice model-detail settings work in gameplay. Windows and Linux launchers now offer ten people choices (game's 8 m, then 16 to 144 m) and nine Pokemon choices (game's 10 m, then 20 to 160 m). The runtime accepts the corresponding even multipliers through 18 for people and 16 for Pokemon. The original level remains the default.
- These extra choices use the same named model LOD settings and do not change entity spawn/visibility distances, GPU or application pool sizes, or shadows. The larger distances still need a visual and performance playtest. No commit or push.

## People and Pokemon model detail distances (2026-11-16, playground only)

- PokeV-Recomp PR #16 identifies Violet 4.0.0's named `chara_model` and `pokemon` LOD settings. They select full-detail meshes at the game's roughly 8 m and 10 m thresholds; this is separate from entity spawning and visibility. PokiNative now offers four independent Windows and Linux launcher choices: game / 16 / 32 / 48 m for people and game / 20 / 40 / 60 m for Pokemon. The defaults retain the game's values.
- A host update after each guest present follows the model LOD manager, verifies its vtable and guest-memory ranges, then scales only those two named entries. Reloaded field entries are treated as new game values. Terrain, buildings, trees, entity counts, the application pool, GPU pool and shadow allocation are untouched. The runtime logs the applied values when a matching manager is active. The Settings tab explicitly distinguishes model detail from spawn distance.
- Source is adapted from PokeV PR #16 `bf928555` (MIT); see `THIRD_PARTY_NOTICES.md`. The next step is a maintainer playtest at a populated town and near wild Pokemon to confirm the log and the visual LOD transitions. No commit or push.

## AMD FSR 2 gameplay confirmation (2026-11-16, playground only)

- The maintainer tested the Windows FSR 2 path in gameplay and reported that the image looks good. Removed the experimental label from the Windows and Linux launcher controls. This confirms the Windows visual path in the tested situation; Linux gameplay and moving-object/reactive-mask quality still need their own checks.
- AMD's MIT FSR 2.2.1 source and 36 precompiled Vulkan shaders are included in the launcher payload and compiled into the native game during installation/build. Players do not have to download an FSR DLL. NVIDIA DLSS remains a separate optional download. Existing public releases do not acquire this playground work until the source is committed and a new launcher package is built. No commit or push was made.
- The rebuilt Windows launcher payload contains the FSR wrapper, AMD core/Vulkan source and all nine shader-permutation headers. The Linux source selector includes the FSR files, and its UI compiles with zero warnings/errors on Windows; a native Linux/AppImage build is still needed. The full launcher payload check and content guard pass. Next: test an actual Linux build and gameplay before describing Steam Deck FSR quality.

## Experimental AMD FSR 2 Vulkan path (2026-11-15, playground only)

- Vendored AMD's MIT FSR 2.2.1 core and Vulkan backend from PokeV-Recomp `529ef860`, with source and licence in `runtime/third_party/fsr2/`. A build-time generator turns AMD's GLSL into 36 Vulkan SPIR-V permutations split into nine headers below PokiNative's 1 MiB content guard. The game has no shader-compiler DLL dependency. The source snapshot and generated headers pass `tools/check_content.py`.
- `vk_taa.c` now selects NVIDIA DLAA/DLSS or AMD FSR 2 at start, sharing Violet's existing tone-mapped scene, scene depth, camera-derived motion vectors, jitter and HUD composition. FSR 2 owns only host Vulkan images and history; the game's 268 MiB compressible GPU pool, application pool and shadow allocation remain unchanged. Its reactive input currently uses AMD's default zero map, so moving objects and foliage may trail. FSR 2 at the scene's own size is temporal AA; when the chosen window area exceeds the scene size it can upscale there. A failed resolve leaves the original frame visible.
- Windows Settings offers experimental FSR 2 at scene size or to the window, with mutually exclusive DLAA/DLSS and FSR 2 modes. The Linux launcher offers experimental FSR 2 and an optional window-sized output. Both launchers compile; the Windows single-file package contains the new sources and no game content. `tools/check_launcher.py` and `tools/check_content.py` pass.
- The native Windows game compiles and links; its selftest passes with zero failures. All 36 embedded shader permutations pass `spirv-val --target-env vulkan1.1`. Three unattended startup runs reached the intro/title path with `TOTK_FSR2=1` and logged `fsr2: on` without a crash; none reached the game's 3D tone-map draw, so **the FSR context and dispatch are not yet verified in gameplay**. A maintainer playtest must confirm the `fsr2: context` and `fsr2: 1 frames resolved` log lines, visual quality and the ability to switch the setting off. The Linux Vulkan runtime and AppImage have not yet been tested with this path. No commit or push.

## Optional NVIDIA DLSS download (2026-11-15, playground only)

- The Windows Settings button now fetches `nvngx_dlss.dll` only when clicked, directly from NVIDIA/DLSS tag v310.9.16 (`lib/Windows_x86_64/rel/`). It streams the 58,956,912-byte DLL into a temporary file beside the game, checks the pinned SHA-256, and replaces the installed copy only after verification. A newer installed version is kept. The DLL remains outside the repository and launcher payload.
- The official DLL was downloaded independently and verified as NVIDIA-signed with a valid Authenticode signature; the pinned size and SHA-256 match. The launcher compiled with zero warnings/errors, its single-file release package was built, and the Settings page was visually checked. The button's live click path has not yet been exercised on a disposable installation. No commit or push.
- AMD's FidelityFX SDK currently includes FSR 2.3.4. The experimental integration above starts from PokeV's existing FSR 2.2.1 Vulkan path; a newer SDK and better reactive/motion inputs can follow after gameplay validation.

## Experimental 4:3, 3:2, 16:10 and 9:16 choices (2026-11-15, playground only)

- Windows Render scale now offers 1440x1080 (4:3), 1620x1080 (3:2), 1920x1200 (16:10), and 1080x1920 (9:16 portrait). Matching Window size choices include smaller windows such as 720x1280 for portrait testing on a landscape display. All four labels remain experimental, as do the ultrawide choices.
- The Violet 4.0.0 patch generator fingerprints 34 original sites: 29 image-size sites, the original GPU-pool instruction left unpatched, and four perspective-camera sites. For any non-16:9 output the aspect loads follow the chosen shape. Taller outputs also adjust half the vertical FOV to keep the original horizontal view (Vert+), using the player's camera aspect only when it is 16:9. The camera object is unchanged. The added no-op ARM instruction makes the lifter sync its local camera register before the host callback; generated C was inspected at both sites.
- The compositor UI now fits a centred 16:9 rectangle horizontally for wide outputs or vertically for tall outputs. Taller full and half render targets are separately allocated as host images while NVN reports their original storage sizes. Neither the 268 MiB game GPU pool, the application pool, nor the shadow allocation is enlarged.
- The native build and selftest passed. A 1080x1920 game run with a 720x1280 window visually showed the world filling the portrait frame and the map centred within it. Logs confirmed real 1080x1920 passes, separately allocated 1080x1920 and 540x960 host images, the camera's Vert+ adjustment, the UI composite, the unchanged 268.0 MiB pool, and no fatal error. A separate 1440x1080 startup confirmed 4:3 passes and the unchanged pool. 3:2 and 16:10 still need direct playtests, and portrait UI, LOD and menus need further work.

## First ultrawide pass (2026-11-15, playground only)

- The maintainer confirmed all five 16:9 Render scale choices in play, so their launcher labels no longer say experimental. Ultrawide choices remain experimental: the maintainer found that objects outside the old 16:9 view can be culled, especially at 32:9, and speech bubbles can lag behind their targets at 21:9.
- The existing Violet host-owned render-target path supplies wide image sizes without growing the 268 MiB game GPU pool, the application pool, or the shadow allocations. The camera builder's two 16:9 perspective aspect loads are redirected to host handlers that apply the chosen aspect for Hor+; the vertical FOV and the camera's stored data stay unchanged. The original instruction words are read from the player's local update, checked by SHA-256 and written only to ignored build output. The matching camera sites are enabled only for wide output.
- After the tone-map composite, subsequent UI draws into its image are fitted to a centred 16:9 viewport and scissor. Offscreen UI images and scene passes keep their own viewports. A live 3440x1440 run at a 1720x720 window confirmed the actual PokiNative composite shader, a wide world, the HUD and minimap inside the centred 16:9 area, active 3440x1440 passes, and the original 268.0 MiB compressible GPU pool. No fatal error was logged. The short visual check does not cover all menus or 32:9 yet.

## Violet host-owned render-target experiment (2026-11-15, playground only)

- The earlier 2560x1440 experiment that changed the game's GPU pool to 341 MiB crashed when the map opened. Increasing it to 512 MiB let the map open but made individual Pokemon and city NPCs despawn. Both pool-size experiments were rejected and their switches and launch scripts removed. The earlier assumption that more application-pool memory prevented these side effects was wrong.
- The current `C:\PokiNative\GTPPokiNative` experiment **does not change any game or application pool size**. `tools/sv_host_targets.py` verifies all 30 Violet 4.0.0 reference instruction sites against the local update and emits 29 image-dimension sites to an ignored build file. It excludes the one GPU-pool-size site and the independent shadow set. The patch instructions are adapted from Tera-recomp `ca4e2bd` (MIT) into `tools/data/violet_host_targets_v400.txt`; original instruction words remain only in ignored build output, and a digest checks them without putting them in the repository.
- `TOTK_SVHOST_TEST=1` plus `TOTK_OUTPUT_RES=2560x1440` activates the experiment. The game receives 2560x1440 render dimensions, but NVN reports the original storage size for the enlarged render targets. Vulkan allocates their actual images separately on the host rather than aliasing their old-sized slots in the game pool. This follows the existing enlarged-shadow method without modifying its implementation or setting. The normal resolution and HeapDef growth path is bypassed for this experiment.
- The isolated launcher `Test-HostRenderTargets.cmd` sets the two environment variables for its child process only; it does not write the user's ini. The main repository and its pre-existing local edits are untouched. No commit or push was made.
- Lift completed with 0 unsupported instructions; the native build verified 523 objects and linked. `pokinative.exe --selftest` passed with 0 failures. An initial short boot logged the unchanged 268 MiB game GPU pool, separately allocated host images, and actual 2560x1440 and 1280x720 Vulkan passes. It did not log a fatal error, out-of-range image copy, or failed image allocation. The existing 4096 shadow setting was not changed. Map and visibility were then checked in the maintainer playtest below.
- Maintainer playtest, `build/game/logs/pokinative.log` ending 2026-11-15 16:06: the map opened without a crash, and the maintainer saw no missing NPCs or Pokemon. The log shows `svhost on`, repeated 268.0 MiB for the game's compressible GPU pool, host-owned 2560x1440 and 1280x720 images, and active 2560x1440 Vulkan render passes throughout the run. `ymap_*` archives were accessed several times, including near the end; the game continued and exited on window close. No fatal error or image-allocation failure appears. Four 60-second frametime windows ran at 58.1-60.0 fps mean; this is a successful functional test, not evidence that every location and resolution is covered. The 341/512 MiB pool experiments remain rejected.

## Windows render-scale selector (2026-11-15, playground only)

- Windows Settings now separates Window size from Render scale: 480p (854x480), 720p, original 1080p, 1440p and 2160p. The chosen resolution is saved as `output_res`; `svhost_test=1` selects the Violet host-owned path, including an unpatched original 1080p branch. The old generic `render_scale` percentage is not used for Violet. The application and 268 MiB game GPU pools are unchanged at every choice; sun-shadow behavior is untouched.
- The build/repair path now writes the host-target patch table after the frame-rate patches and passes it to the lifter. It reads 29 MIT patch instructions from the repository, fingerprints 30 original instruction sites from the player's update, and puts the original words only in ignored `build/`. A nonmatching update gets the ordinary patch table and a disabled Render scale control instead of an unsafe patch. The new source files are included in the local launcher payload; it contains no game files.
- Launcher and game builds succeed. The Settings page was visually checked with the control near Window size. Short startup runs for 480p, 720p and 2160p logged actual render passes at the selected sizes, a 268.0 MiB game pool, and no fatal or image-creation failure. The original 1080p branch also started. The maintainer subsequently confirmed all five 16:9 choices in play, so their launcher labels no longer say experimental. No commit or push was made.

## Experimental Linux launcher 0.3.8 (2026-11-15)

- The separate `launcher-linux/` Avalonia frontend and `tools/make_appimage.py` provide an experimental Linux
  AppImage. Downloaded toolchains and build outputs remain ignored; the AppImage is distributed as a release asset.
  The Windows launcher and its release packaging remain in `launcher/` and `tools/make_launcher.py`.
- The Linux Home page names missing scenery and performance problems and links to Issues and pull requests for
  Linux/Vulkan contributors. The ineffective `MEMORY=import` and crash-inducing compute shader Settings options are
  removed; old saved values no longer affect game launches.
- The visible Linux version and AppImage filename are 0.3.8, matching the Windows release. Internal pin revision
  0.3.8.11 replaces earlier installed 0.3.8.9/.10 Deck test launchers. Platform-specific compiler and runtime paths
  are gated on Linux; Windows retains its embedded UI resources.

## Tera-recomp Scarlet/Violet widescreen source comparison (2026-11-14)

- Compared the `svres` and `svshadow` resolution sites from Tera-recomp at
  `ca4e2bdb7a072d385ee9501d601a488523f2046e` with the local Violet 4.0.0
  update module using a read-only, report-only checker: all 30 output/scene/
  half-target/memory sites and the separate shadow site match at their exact
  offsets. This confirms candidate patch locations, not that the solution
  already works in PokiNative or in other game versions.
- The previous single docked-width experiment changed only one of these
  dependent sites: Tera also changes the output-image producer, all scene
  targets, half-size targets and the game's own GPU render-target pool. Its
  Scarlet/Violet-specific runtime bypasses the inherited TotK HeapDef path,
  which does not exist in the local Violet archive.
- Tera says Scarlet/Violet's camera follows the synchronized target aspect;
  its separate Vulkan UI routing keeps HUD groups (including minimap pieces)
  in 16:9 proportions and preserves full-screen backdrops. Camera behavior,
  shader identification and UI grouping still require PokiNative-specific
  validation. Full site inventory, source links and integration steps are in
  `C:\PokiNative\Secrets\tera-widescreen-v400-review-2026-11-14.md`. No game
  patch, rebuild, launch or visual test was performed in this comparison.

## Launcher 21:9 size and native-render experiment (2026-11-14)

- Added `2560x1080 (21:9)` to the Settings window-size list. It follows the existing `[display] window_size`
  load/save path and changes the host window; it does not by itself change the game's 16:9 frame or camera. Settings
  now says explicitly that non-16:9 windows will show bars.
- Tested one version-checked docked width source as an isolated, initially disabled experiment using a copy of the
  save. The game accepted the changed mode width, but its 1920x1080 image builders and main rendering passes stayed
  at 1920x1080. It then tried to copy 2560x1080 from a 1920x1080 source; the host correctly skipped the out-of-bounds
  copy. This is a negative result, so the experimental checkbox and game patch were removed before delivery.
- The existing output-size/HeapDef code cannot supply the missing native render targets for this game's archive.
  Detailed version-specific evidence, limitations and the remaining producer/camera/memory work are recorded under
  `C:\PokiNative\Secrets\widescreen-21x9-probe-2026-11-14.txt`. The previous game executable was restored from a
  pretest backup, verified byte-for-byte, and passed its selftest with 0 failures. The launcher rebuild succeeded with 0 warnings and 0 errors, and its six
  static checks passed. No visual native widescreen claim or release was made.

## Launcher 16:10 window-size trial (2026-11-14)

- Added `1920x1200 (16:10)` to the Settings window-size list. The existing load/save path writes
  `[display] window_size = 1920x1200`; no original game resolution or camera patch is involved. The present's
  default fit mode will centre the game's current 16:9 image with bars in this window. This is a window/presentation
  trial, not native 16:10 rendering.
- Backed up the previous local executable under `C:\PokiNative\backup\launcher-16x10-20261114`, then rebuilt the development
  launcher at `launcher/bin/Release/net10.0-windows/win-x64/PokiNative-Launcher.exe` (0 warnings, 0 errors). Verified the
  adjacent compiled DLL contains the new value, and all six general launcher checks passed. No game launch or UI
  interaction was performed; the maintainer's visual trial is pending. No commit, push or release.

## Display and UI source map (2026-11-14)

- Scope correction: the maintainer's requested inventory concerns original files under `game/`. The host-side
  map below remains useful background, but does not locate the original game's display and UI data. The private
  inventory under `C:\PokiNative\Secrets` now records the original file locations, evidence and open questions.
- Deeper static inspection of the current local game archive and update module is recorded privately under
  `C:\PokiNative\Secrets`. A per-pane UI adjustment is supported by the existing local patch mechanism; a complete
  alternate aspect ratio and arbitrary internal rendering size still need version-specific game-side work and
  play validation. No game binary, assets or settings were changed during this inspection.
- The subsequent dependency review inspected archived UI states, available layouts and animation structure, and
  separated authored coordinates from physical display pixels. Some requested component internals are compressed
  and not present among the local decoded assets; their exact transforms and mode-specific positions remain open.
  Its detailed inventory and evidence limits are recorded only in the private notes. This was read-only analysis.
- A further static pass found a concrete mode-dependent size selection in the original update module and mapped
  additional UI screen families, part hierarchies and animation dependencies. The detailed game-derived evidence
  and corrections to earlier hypotheses are in the private research file under `C:\PokiNative\Secrets`. An exact
  component map still needs decoded assets; no runtime or visual validation was performed and no settings changed.
- Focused 16:10 research separated the original game's size selection, render targets, camera, UI canvas and host
  presentation/enhancement stages. The detailed private report distinguishes direct source findings from older
  observations and inferences; an original-camera producer and complete size-consumer graph are still open. No
  build, game run, patch or setting change was made.
- Mapped the host-side paths for window and swapchain sizing, picture fitting, present upscaling, the PC settings
  menus, and the separate runtime framework for changing the game's output and scene sizes. The current launcher
  exposes window size and the game's docked/handheld mode; its Render scale control was removed because that
  framework is not connected for the current game build. A setting's presence in `runtime/cfg.c` alone does not mean
  it works in play. See `runtime/gfx_present.c`, `runtime/gfx_window_win.c`, `runtime/resolution.c`,
  `runtime/ui/menu.cpp`, `launcher/MainForm.cs` and `generated/patches.h` for the relevant branches and build state.
- Aspect fitting at presentation, camera aspect, and game HUD layout are separate paths. The comments in
  `runtime/romfs.c` reference a wide-layout generator that is not present in the current tracked tools; do not
  present widescreen HUD support as complete. More detailed research based on local game-derived material is
  retained outside this public repository under `C:\PokiNative\Secrets` as requested by the maintainer.

## Launcher 0.3.8: stale objects after an update (issue #66, 2026-11-14)

- The report links updated runtime consumers against a stale `resolution.o`: all four missing `res_shadow_*`
  functions exist in the current `runtime/resolution.c`, but Ninja reports no work. The 0.3.7 unpacker restores
  ZIP timestamps, which can predate objects from an earlier build. The object manifest verifies object integrity,
  not whether an object matches current source contents, so it cannot repair this state.
- Completed the existing 0.3.8 work in `launcher/Builder.cs`: changed/new payload files get the current date;
  identical files keep their date for incremental builds, except on a launcher-version change, when every payload
  file is touched to recover already-installed sources with stale objects. Timestamp failures now propagate instead
  of silently continuing. The version marker is recorded only after a successful build.
- Added `tools/check_launcher_payload.py`, which builds the actual launcher with a synthetic embedded ZIP in an
  isolated temporary build directory, invokes its real unpacker without opening a window, and checks old ZIP dates
  against newer cached objects, equal-length edits, unchanged sources after a version change, incremental repeats,
  restored files, preservation of build outputs and rejection of a traversal entry. No game files are used.
  Run it through `tools/check_launcher.py --payload` before a release; the German checklist includes it.
- Removed the unconditional suggestion that a running game caused every link failure; the diagnostic now directs
  the user to the actual linker errors. The report's missing symbols do not establish a file lock.
- All seven launcher checks, including the nine unpacker assertions, pass. Launcher 0.3.8 builds successfully.
  The maintainer tested the executable against an existing installation and confirmed the update works. The empty
  installation build was already checked for 0.3.6 (below); this change addresses updates to existing installations.

## A build in its own folder, and the sixth check (2026-11-14)

- The maintainer built 0.3.6 into an empty folder from the release executable alone. It ran through to `DONE`:
  RomFS and DLC, the menu list, the patch table, **the icon step and `RC build/game/icon.rc`** (which is the issue
  #65 change in a real build), the lift (404 files, 0 errors), 523 objects with only the known warnings, the
  selftest with 0 failures, and the shaders.
- It took two runs, and together they cover the whole path. The first downloaded and unpacked the toolchain
  (**31 of 31 packages**), extracted the game and the fonts, and was interrupted during the RomFS copy; the second
  planned `check,romfs,dlc,...` **without** toolchain, extract and fonts and ran to the end. That second plan is
  the check of this release in its risky direction: `missing()` recognised the complete toolchain, so the step was
  left out. Had it been wrong the other way, every build would download the toolchain again.
- What that leaves untested is only an interruption **during** the toolchain download - the issue #62 state
  itself, which is covered by the five states `missing()` was tested against in a temporary folder.
- The shader step is worth keeping: the census read 23589 packs and prepared **35897 variants, 0 translations
  failed**, and the pipeline prebuild then met a driver crash (`0xc0000374`) twice. The recovery did its job - it
  restarted, narrowed the crash down to the single variant `7134bd0791007073`, set that one aside in
  shader-warm-skip.bin and finished the other 35896. Nothing to fix; the mechanism is sound and now seen working.
- **A new launcher bug the test found,** in 0.3.6 as released: clicking into the build log and switching the
  keyboard layout throws `CultureNotFoundException: Only the invariant culture is supported in
  globalization-invariant mode ... 1031 (0x0407) is an invalid culture identifier`, from
  `InputLanguage.get_LanguageTag` by way of `TextBox.WndProc`. WinForms asks the system for the culture of the new
  layout on every WM_INPUTLANGCHANGE, and `<InvariantGlobalization>true</InvariantGlobalization>` makes that throw.
  It hits anyone who switches layout over a text box, which for a German audience is a lot of people. The property
  is now false; Windows supplies ICU itself, so the executable is the same 55.8 MiB. `tools/check_launcher.py`
  gained a sixth check, `project`, for the launcher's build properties, and refuses the old setting.

## Checks before a launcher release, and what they already found (2026-11-14)

- Three bugs in two days all sat on the launcher's own path, where a mistake reaches every player at once and
  cannot be undone from inside the launcher. New `tools/check_launcher.py` runs five static checks, one per failure
  class that has actually happened, and `docs/launcher-checks.md` (German, the maintainer runs it) holds them with
  the manual steps a tool cannot take. `CLAUDE.md` points at both.
- **What the first run found, which is the point of it:** two more live instances of the `cfg_value` family read
  without a row in the settings table - `TOTK_SPIN` (`kernel.c`) and `TOTK_VRAM_HEADROOM` (`vk_headroom.c`). Both
  were guarded by a `cfg_get` first, so they only fired with the key present but **empty** in pokinative.ini, which is
  narrow - and exactly as unnecessary as the one that killed the launcher on 2026-11-13. Both now use `rt_knob`,
  which needs no row and treats an empty value as the default. The rule stays simple and checkable: no strict
  reader without a row, no exceptions.
- It also found `toolchain_msys2.TOOLS` naming `ar.exe`, which the build never calls, while `llvm-ar.exe`, which
  it does name, is not even shipped by MSYS2's clang package (it serves `--make-lib`, a developer option). TOOLS
  is now the four a launcher build really needs, and the check compares it against what the build scripts name, so
  the two cannot drift apart again.
- The five checks: `settings` (every strict read has a row), `keys` (every key the launcher writes is known to the
  runtime), `tools` (every script the build runs exists and imports under `python -I`, the issue #45 class),
  `toolchain` (issue #62), `payload` (nothing the player needs is git-ignored out of the release).
- `missing()` was tested against five states in a temporary folder: empty, the issue #62 state (3 of 31 packages
  with clang present - which the old check called complete), all packages but a binary gone, complete, and a
  corrupt state file. Right in all five.
- What a tool still cannot do, so it is in the checklist by hand: a build from an **empty** folder (only there do
  the toolchain, extract, fonts and icon steps run at all), the shader pre-build line in the log, the selftest,
  switching each new setting in the launcher rather than by environment variable, and playing - town NPCs at ~30 m,
  the map at the highest shadow setting, a battle, an area change.

## The map crash at x4: the companion texture was never under-reported (2026-11-14)

- The measurement the entry below asked for, from the maintainer's x4 run:

      shadow size texture 4096x4096, 2 layer(s), fmt 0x3:  32768 KiB in our own memory; the game was told 32768 KiB
      shadow size texture 4096x4096, 2 layer(s), fmt 0x34: 131072 KiB in our own memory; the game was told 8192 KiB

  So the lead was right. The patch site builds two targets at the patched side: the DEPTH32F map, correctly
  reported as the 8 MiB 1024 one, and an **R8UI companion** (`NVN_FORMAT_R8UI`, 2 layers) which was reported at its
  full size because `storage_size_for_game` only covered depth formats. 32 MiB against the 2 MiB the game sizes
  its pool for at 1024, so **30 MiB came off the game's own budget at x4** - 6 MiB at 2048 and 16 at 3072, which is
  why those two open the map and x4 does not.
- **Fix:** `nvn_tex_shadow_grown` no longer tests the format at all. Any texture the game builds square at the
  patched side is reported as the 1024 one it replaces and owns its memory; both of these are render targets the
  CPU never reads and the back end holds as its own image, which is what made the trick sound for the depth map in
  the first place. One predicate for both rules, so the two can no longer drift apart - which is exactly how this
  bug came about.
- **Confirmed in play by the maintainer:** the map opens at x4, and wild Pokemon and town NPCs are unchanged - the
  30 MiB went back to the game's own budget, where it belonged.
- The log line stays: it names every texture at the patched side with its real size, where its memory is, and what
  the game was told, so a third one appearing later cannot go unnoticed.

## It is the size, and the patch site builds two descriptions (2026-11-14)

- Bisection, both on the maintainer's machine: `TOTK_SHADOW_RES=1024` (the patch **on**, handing the game its own
  number) opens the map cleanly, and so does 2048. x4 crashes every time. So the patch mechanism is sound and the
  size is what matters - the same conclusion the 2026-11-12 bisection reached, now for the map instead of the
  load. The threshold lies above 2048; the reporter in #61 has x3 working, so between 3072 and 4096.
- **A lead from the patch site's own code** (lifted code read with the maintainer's standing permission; behaviour
  only). The function around `main+0x16dc200` lays out **two** descriptions from that one number: it stores
  `width = height = <the patched side>` into two separate structures on its stack, each with a second field read
  from `[x19 + 0x3d0]` - the neighbour of the patched field at `+0x3d4`, and not patched. Two lines before the
  patched load, the address `x19 + 0x3d4` is handed to a virtual call, which is what fills the field our patch then
  reads instead of.
- Why that matters: `storage_size_for_game` under-reports only **depth** formats. A second target of the same side
  that is not a depth texture is reported to the game at its real size and comes out of the same 268 MiB pool -
  64 MiB at 4096 against 4 MiB at 1024, which is exactly the kind of amount that would make a pool of that size
  run out, and exactly the failure the crash shows (a lookup that returns nothing).
- **Measuring it before changing anything:** the log line now fires for *every* texture built at the patched side,
  not only the depth map, and prints its real size, where its memory comes from, and what the game was told
  (`nvn_tex_shadow_side` in `runtime/nvn_api.h`, the line in `runtime/vk_texture.c`). One run with x4 says whether
  a second big target exists and what it costs. If it does, under-reporting it the same way is the fix; if the only
  texture of that side is the depth map, the pool is not what runs out and the lead is wrong.

## The map crash named: a LightEvent that was never initialized (2026-11-14)

- Making `nvnTextureGetStorageSize` agree with the builder did not help either: the crash repeats register for
  register (`reading address 0x30`, `f_7000c28198 = main+0xc28198`, `x1 0xffffffff`, `x2 0x200`, `x14 0x38`; only
  `x19` differs between runs). So neither of the two things the 2026-11-13 fix left behind is the cause.
- **What faults, named.** The report's `pc` is a bare guest address; `sdk+0x3726f0` is
  `nn::os::SignalLightEvent(nn::os::LightEventType *)`. New `tools/symbolize.py` resolves a pasted report against
  the dump's own symbol tables (the game's `main` is stripped, nnSdk and the subsdk are not) and places bare
  addresses with the lift's `generated/layout.json`.
- **The shape, from the lifted code** (read with the maintainer's standing permission; nothing of it here but
  behaviour): `f_7000c28198` is a "get or make" accessor. It calls a lookup, and when that returns nothing it
  runs the one-time construction `f_7000c29964` - which is the usual guard-acquire / construct / guard-release
  triple, the release tail-calling into the SDK. That release signals a LightEvent that sits inside the object at
  +0x48. The object pointer is sound (`0x618092260`, and the event at `0x6180922a8` is `x0` at the fault), but the
  event's own internal pointer is **zero**, so the SDK reads `[0 + 0x30]`. The event was never initialized, or its
  memory was zeroed.
- Also worth keeping: after the failed lookup the accessor stores the result and dereferences it at +0x30
  unconditionally, so a lookup that comes back empty is a crash either way. Same family as the 2026-11-12 crash
  ("a second lookup silently returns nothing") and as the Pokedex one, which goes through the same delegate layer.
- No host override touches LightEvent: all of it runs as lifted SDK code, so a split between our implementation
  and the game's is ruled out.
- **The next measurement, a bisection the earlier work already proved decisive:** `TOTK_SHADOW_RES=1024` - the
  patch switched **on** but handing the game its own number - and then 2048. If the map crashes at 1024 the patch
  mechanism is implicated rather than the size; if it is clean there and crashes somewhere above, the size is, and
  the threshold says what runs out.

## The map still crashes at x4, and what the log rules out (2026-11-14)

- The own-memory fix below is in the build the maintainer tested and the log confirms it works:
  `shadow map 4096x4096, 2 layer(s), fmt 0x34: 131072 KiB, our own memory` — one such texture, not several — and
  `pass sizes per frame` carries `4096x4096+depth 2.8 passes 105 draws`. The map still crashes, so the 124 MiB
  the image used to write past its reservation was real but not this crash.
- What the crash is: `access violation reading address 0x30 in f_7000c28198 = main+0xc28198`, reached from
  `main+0x107eedc / 0x107e4d4 / 0x1093e70`, with `main+0xb5decc / 0xb5d60c / 0xb5d074` further down the stack —
  the same delegate/Lua layer the Pokedex crash goes through, and the same shape as the earlier shadow crashes: a
  null object used at offset 0x30, i.e. something handed back nothing one step earlier. The frames before it are
  the map's own UI archives loading (`ymap_common_frame`, `ymap_topmenu`).
- The pool is as shipped, which the memory census confirms:
  `import 0xa1 CPU_NO_ACCESS|GPU_CACHED|COMPRESSIBLE: 1 pools, 268.0 MiB`. Not exhausted by us any more.
- **One inconsistency left by the 2026-11-13 fix, now fixed:** `nvnTextureBuilderGetStorageSize` under-reports an
  enlarged shadow map, but `nvnTextureGetStorageSize` — the same question asked of the finished texture — still
  answered with the real size, 32 times larger at 4096. Anything in the game that asks a texture how big it is
  while managing that pool gets a number that contradicts what it reserved. Both now answer through
  `storage_size_for_game`. Built, untested.
- Still open if that is not it: the crash is size-dependent (x2 and x3 are reported fine), which argues for
  bookkeeping rather than a script error, so the next thing to measure is what the game does with the shadow
  map's size on that screen - or to find the fixed-size pool whose lookup returns nothing, as the 2026-11-12
  entry did for the GPU memory pool.

## Issue #60: the stutter when a ball is thrown, measured (2026-11-14)

- The maintainer can trigger it at will, so the flight recorder answers it. `TOTK_FLIGHT=1 TOTK_FLIGHT_THUMBS=0
  TOTK_FLIGHT_SPIKE_MS=40`, throw, then `tools/flight_view.py`.
- What the dump says, on an RTX 5080 at a 60 fps limit: the quiet frames are 16.7 ms with **12.9 ms of them spent
  waiting for the frame limit**, so there is a great deal of headroom. The throw frame is 42.2 ms with a 6 ms
  texture upload in it; the ~20 frames after it run 33-48 ms **with nothing blocking the render thread at all** -
  no shader translation, no pipeline build, no fence wait. Work per frame over a quiet one: passes 283 vs 255,
  draws 1791 vs 1532, dispatches 26 vs 15.
- So it is neither a first-time cost (nothing is translated or built, it will stutter every time) nor the GPU
  being waited on. The time is in the frame's own work, and the flight recorder had no column for the one kind of
  work that is not a wait: **replay**, the NVN-to-Vulkan recording, which dominated the worst frames of the GTX
  1660 log in issue #60's neighbour reports. `flight_frame` now takes `replay_ns` from `perf_present` (it was
  already computed there for the frame-time summary) and writes a `replay_ms` column; `flight_view.py` reports it
  among the costs. Older dumps without the column still read.
- Next, with the new column: if replay carries those 20 frames, the lead is the recording of ~260 extra draws and
  11 extra dispatches, and `TOTK_COMPUTE_VRAM=0` is the first thing to try, since each dispatch's storage blocks
  are copied to VRAM around it. If it does not, the time is the game's own CPU work and nothing here can help it.

## Shadow map memory: the enlarged map must own it (2026-11-14)

- Issue #61 (and the maintainer reproduced it): with Shadow quality at **x4** the game crashes when the map is
  opened; x2, x3 and Original are fine. The same shape as the crashes the earlier shadow attempts kept producing,
  and the cause is the half of the 2026-11-13 fix that was never followed through.
- What that fix does is tell the game a patched shadow map is the 1024 map it replaces
  (`storage_size_for_game`, `runtime/nvn_api_obj.c`): 4 MiB instead of 128 at 4096. The game then reserves 4 MiB
  for it in its GPU pool and **hands the bytes after those to other textures**.
- What was missed: the back end does not hold that texture as its own image after all. A texture whose storage is
  in a CPU-invisible pool takes the alias path in `runtime/vk_texture.c` — `bind_pool_memory(c, e, img, L.size)`
  with `L` the **real** layout. So at 4096 the image aliases 128 MiB of pool memory where the game reserved 4,
  and writes 124 MiB over whatever the game put next in that pool. 20 MiB over at 2048, 60 at 3072. Nothing
  notices until a screen uses enough of that pool at once, which the map does.
- **The fix:** `nvn_tex_shadow_grown` (`runtime/nvn_api.h`, next to `nvn_gpu_only`) recognises the enlarged map
  from its description alone, `storage_size_for_game` now asks it instead of repeating the test, and
  `vk_texture.c` skips the alias path for it, so the image gets its own VMA allocation. The game's pool is then
  genuinely untouched: it keeps the 4 MiB it reserved and nothing is written past them. The real bytes come out of
  our own VRAM, 128 MiB at 4096 — which is what a bigger shadow map costs and where that cost belongs.
- Built; **not tested in play yet.** The two things to watch: the map at x4, and that the NPC draw distance in
  towns stays at the game's own ~30 m, since the game's streaming budget is still untouched.
- Open with it: whether x4 is safe on cards with less VRAM. The reporter has an 8 GB RTX 4060 Laptop, and 128 MiB
  of extra render target plus the map screen's own is not nothing there.

## A barrier after every captured transform feedback draw (2026-11-14)

- Issue #18, the AMD `VK_ERROR_DEVICE_LOST` during character creation. Two RDNA 3 reporters established that
  `TOTK_XFB=0` avoids it (and ruins the skinned models), that AMD's Crash Analysis avoids it with the models
  intact, and that `TOTK_SUBMIT_DEFER=0`, `TOTK_SUBMIT_SYNC=1`, `TOTK_BARRIER_TRACK=0` and `TOTK_XFB_MIRROR=0`
  all still crash. A fault that disappears under serializing instrumentation is an ordering problem.
- Reading `runtime/vk_xfb.c` with that in hand: the barrier after transform feedback is recorded **once per pass**,
  when the game ends capture, never between the captured draws inside the pass. That is the one place in this path
  with no ordering at all. `TOTK_XFB_SYNC=1` (`xfb_sync`, `vk_xfb_draw_end`) adds a full barrier after every
  captured draw. AMD RDNA 3 devices now enable it by default as a mitigation (RX 7600/RDNA 3 and RX 7900/RDNA 3);
  RDNA 4 and other GPUs keep the faster off-by-default behavior. `TOTK_XFB_SYNC=0` explicitly opts out.
- Hypothesis, not a finding until reproduced: no crash narrows the barrier down to the missing draw-to-draw ordering;
  still crashing moves the suspicion to the sizes and offsets handed to `vkCmdBindTransformFeedbackBuffersEXT`.

## Launcher: two builds that could not recover, and a report that named the wrong thing (2026-11-14)

- Issue #62: a player's toolchain download was interrupted after 3 of 31 packages. Every build afterwards failed
  at the lifter with "ninja not found", with no way out through the launcher — and each attempt first redid the
  three-minute RomFS merge. `plan()` in `tools/setup_build.py` asked for the toolchain step only when
  `clang.exe` was missing, and clang is package 1 of 31. New `toolchain_msys2.missing(dest)` compares
  `unpacked.json` against the pinned list and checks the binaries the build actually calls (ninja, lld, windres,
  ar); `fetch` ends with the same check, and `fetch` itself already resumes where it stopped. `tools/lift.py`
  no longer sends launcher builds to the MSYS2 install guide for a toolchain the launcher owns.
- Issue #65: a player installed into `D:\Game\Pokémon_Violet\PokiNative` on a Chinese Windows. `windres` opens the
  files a `.rc` names through the system ANSI codepage, which has no room for `é`, so `icon.rc` naming the icon by
  absolute path could not be read at all. It now names `icon.ico` by name and the `rc` rule carries a second,
  relative `-I` for the build directory. Everything else on those command lines was already relative.
- The same report also showed the launcher's error summary is useless where it matters most: it printed the last
  four lines of output, and a build that stops at one file still compiles the rest, so the player sent "905
  warnings generated | ninja: build stopped". `run()` now keeps the line that announces the failure and the two
  after it (`FAIL_LINE`, progress lines skipped). Replayed against that player's log, the summary becomes
  `FAILED: build/game/obj/icon.rc.o | ... can't open icon file ...: Invalid argument`.
- New `tools/flight_view.py`, which `runtime/flight.c` has referred to since it was written without it existing:
  it reads a dump's `frames.tsv` and prints the frames around the trigger, then what the slow frames spent that
  the quiet ones did not, per blocked kind, and which work counts only appear in them. For issue #60 (a stutter
  when a ball is thrown, which the maintainer can trigger at will): `TOTK_FLIGHT=1 TOTK_FLIGHT_THUMBS=0
  TOTK_FLIGHT_SPIKE_MS=40`, throw a ball, then run the tool. Thumbnails off keeps the dump to numbers, so its
  report can be pasted anywhere.

## Pokedex crash: narrowed to an unregistered handler, not fixed (2026-11-12)

- Sharper reproduction from the maintainer, which changes the picture from the entry below: it is **not** about
  Tauros and **not** about opening an entry. Opening one works, A (details) works, + (habitat) works — **paging to
  the next entry with left/right crashes, on every entry**. It happens with and without any mod.
- The abort is always `CallImpl (invoker.h line 137)` from `main+0xb5d92c`: invoking a delegate that was never
  bound. `obs_abort_impl` now also prints the message's own arguments through the existing name filter, and they
  are two 64-bit hashes (`C3B091777E3EC94A5`, `SE94F3E13286232CF`) plus an object pointer — this game keys things
  by hashed name everywhere, so the game is asking for a handler under a name nothing registered.
- Ruled out along the way: it is not a load that never finishes (the probe's "slot 2 still loading" lines all
  belong to opening the page, and **no file access happens at all** in the frames before the abort, so paging
  loads nothing); it is not PokiNative's own Lua extension (`TOTK_LUA_MOD=0` still crashes); it is not the spawn mod.
- Where it lives: the crashing function is `f_7000b5d450` (`main+0xb5d450`..`0xb5d960`), a delegate invoker that
  takes four arguments. `lua_pcallk` (`main+0xb5ddd0`, known from the `lua_mod` patch) is its neighbour, so this is
  the scripting/binding layer of the game, not game logic itself.
- **Root cause located.** The call the invoker asserts on is `main+0xb5ddd0`, which the `lua_mod` notes already
  name as `lua_pcallk`: paging runs a Lua function and it **raises an error**, and the abort is only the C++ side
  refusing a failed protected call. `obs_abort_impl` now also reads the error object off that state's stack (the
  state is in x22; the reader is guarded and cuts at the first non-printable character, and a script engine's own
  error is a diagnostic, not text of the game's). It says:
  `?:-1: attempt to index a nil value (field 'integer index')`.
  So a Lua table indexed by an integer gives nil and the script indexes that nil. The current entry displays and
  only paging fails, which fits a list that holds the entry being shown but not its neighbours. `?:-1` is Lua
  saying the chunk carries no name or line, so the scripts ship stripped and the error names no script.
- **What it is really about, found with that Lua hook.** The hook wrapped the member named by the abort and
  reported its calls: it runs constantly (over 200000 calls in a short session) and only raises while paging.
  Swallowing the error instead of re-raising it keeps the game alive, and then paging shows **the same species
  once per language** before moving on — so the member is the check that picks the one language entry to show.
  Scarlet and Violet record a Pokedex entry per language, unlocked by trading, and the slots a player has not
  unlocked are empty; the check walks into an empty slot and the index of it is nil. Filling every entry in every
  language made paging correct again.
- **Most likely not a bug of this port at all, and not a bug of the game's either.** The maintainer then
  remembered how that save got its Pokedex: a save editor had marked every species **seen** in every language.
  A foreign-language entry cannot be "seen" in the real game — it only exists for a species the player actually
  owns, through a trade — so the save held a combination the game never produces, and the script has no reason to
  expect it. That explains every symptom: the impossible rows are the empty slots the check walks into, and
  filling them in properly (owned, not merely seen) made it consistent again. **Unverified**: the clean check is
  a save the editor never touched (a new game), opening an entry and paging. Until that is done, treat the
  earlier reading of this entry — that it would hit every player — as withdrawn.
- The Lua hook lives in `build/game/dexprobe.lua` (ignored, never shipped) and is only a measuring tool: it is
  read by `TOTK_LUA_MOD_FILE`, which also replaces the built-in `menu_mod.lua`, so it must not be set for normal
  play. Nothing about it is needed for the fix.
- Next step from here: the project can already run its own Lua inside the game's state (`TOTK_LUA_MOD_FILE`,
  `runtime/lua_mod.c`, which sees every class the game's script defined), so the table that is short can be found
  and printed from a script instead of by more static reading. Older plan, now less likely to be the answer: find
  the registration counterpart that fills the container this invoker looks in, then
  probe whether that container is **empty** (an init step never ran — the same shape as the Wwise registry bug in
  the archive, where a find-or-create returned null because its root was never built) or merely missing this one
  hash. That decides between "a whole registration pass does not happen in this port" and "one specific handler
  does not".

## Pokedex crash on Tauros: first diagnosis, superseded by the entry above (2026-11-12)

- Reported by the maintainer, reproducible 100% of the time, with and without any mod: opening the Pokedex entry
  for Tauros aborts the game. Not a memory fault — the log shows the game's own assert firing
  (`guest abort in Abort (assert_api.cpp line 14), called from main+0x293d9bc`, then SVC 0x26 Break).
- Read back from there (lifted C, for investigation only, nothing copied here): `main+0x293d9bc` is the generic
  assert helper; the game code that asserts is `f_7000841140` (`main+0x841140`), and the condition is the return
  of `f_7000bc4dc0(object, 1)`. That function indexes a 16-byte-stride array out of the object, reads the state
  byte at `+8` of entry 1 and returns `(state != 1) && (state & 0xf) != 0` — the shape of a "has this resource
  finished loading" test, where 1 reads as still loading and 0 as never started. So the Pokedex asserts that
  resource slot 1 is ready and it is not.
- Nothing is missing on the file side: every `fs: GetEntryType` around the crash, the Pokedex archives included,
  resolves normally. So it is the slot's state, not a file that cannot be found.
- Plausible cause, untested: Tauros is the species with three Paldean forms, so its entry needs more loaded than
  others, and either one load never completes or the menu reaches the check before an asynchronous load does —
  a timing difference against the console is exactly the kind of thing this port changes.
- Probe built and run (`TOTK_DEX_PROBE=1`, `runtime/ov_system.c`, read-only, logs only the calls about to answer
  no): **slot 2, state 1, "still loading", over and over**. So the resource is asked for and never arrives, rather
  than never being requested. With the species caught (its entry registered), the run gets further and aborts
  somewhere else instead: `CallImpl (invoker.h line 137)` from `main+0xb5d92c`, the shape of invoking an unbound
  delegate, in the same menu subsystem (`main+0xb5d074` is in both backtraces). Right before it the game looks
  something up with index -1 and aborts on the result, so a lookup that finds nothing is the likely trigger.
  `obs_abort_impl` now also logs the abort message's numeric arguments (numbers only, never dereferenced) to name
  which item that is.
- Older next step, now superseded by the probe above: a read-only hook logging that state byte (0 vs 1 vs other)
  separates "never started" from "still loading" from "failed", which decides whether this is a race or a load
  that silently fails. The `FN_ENTER` hook point in `cpu.h` is how to reach it; reading is safe there, writing
  through a cached guest pointer is what went wrong on 2026-11-12 with the shadow work.

## Issue #45: a build that stops after 75 minutes (2026-11-13)

- A reporter's build lifted and compiled for 75 minutes and then ended with `ModuleNotFoundError: No module named
  'romfs_index'` at `tools/build_game.py` line 36. The module is tracked and ships in the launcher's payload, so
  it was there; what was missing is the search path. Python puts the script's own folder on `sys.path` only when
  it is started the usual way - with `-P` or `-I`, or with `PYTHONSAFEPATH` set in the environment, it does not,
  and then a tool importing a tool beside it fails. Reproduced exactly: `python -P -c "import romfs_index"` in
  `tools/` gives that very message.
- `build_game.py` and `romfs_index.py` now say where their siblings are
  (`sys.path.insert(0, Path(__file__).resolve().parent)`), which 7 other tools in the tree already did; those two
  were the only ones that imported a sibling without it. Checked with `-P`, `-I` and a normal start.
- Not reproducible here otherwise, so what sets it on that machine is unknown (`PYTHONSAFEPATH` is the likely
  one). The fix does not depend on knowing.

## Evolutions: the species table's format, and what trading gates (2026-11-13)

- For a "no trade evolutions" setting (offline, so trading cannot happen). The species table is
  `avalon/data/personal_array.bin`, pack 799, Oodle-kraken, 122439 -> 412572 bytes; it has no schema in the
  archive (`avalon/data/personal_array.bfbs` does not exist), so the layout below was read from the bytes.
- Root: one field, a vector of 1424 entries. In an entry, field 0 is the species number, field 1 the form, and
  **field 23 is a vector of 16-byte evolution structs**: `u16 level, u16 method, u16 argument, u16 x3, u16 target
  species, u16`. Pack 21985 holds `world/data/battle/plib_item_conversion/plib_item_conversion_array.bin`
  (865 -> 1604 bytes) with its own .bfbs, and `battle_item_conversion_array.bin` beside it.
- The methods, read off the data rather than from a list: **4** level reached (the level is in the struct's first
  field), **5 trade**, **6 trade holding an item** (argument a national item number), **8** use an item (argument
  a small index of its own, not the national number: Pikachu is 4), **19 / 20** level up holding an item by day /
  by night (small index too: Sneasel 49, Gligar 50, Happiny 9), **21** level up knowing a move (argument a move
  number: Lickitung 205, Tangela 246, Aipom 458).
- **Violet 4.0.0 has 12 plain trade evolutions** (Kadabra, Machoke, Graveler in two forms, Haunter, Boldore,
  Gurdurr, Phantump, Pumpkaboo in four sizes) **and 16 trade-holding-an-item ones** (Poliwhirl, Slowpoke, Onix,
  Rhydon, Seadra, Scyther, Electabuzz, Magmar, Porygon, Porygon2, Feebas, Dusclops, Clamperl twice, Spritzee,
  Swirlix).
- What the mod does (three files: the species table, the item conversion table, and `arc/data.trpfd`, which it
  only needs because it replaces files inside the archive): it **adds** 45 evolution structs rather than changing
  any. Haunter gets level 36; each trade-holding-an-item case gets a pair of methods 19 and 20 (day and night)
  with the item's small index, and the five small indices that had no item number yet are filled in in the
  conversion table. Diffing it field by field against the maintainer's own table is what showed this.
- So the two groups need different work. Method 5 -> 4 with a level is a change **inside** the existing struct:
  two bytes for the method, two for the level, no growth, a rule with nothing looked up. Method 6 needs the
  item's small index, which Violet's own data does not hold for these items (that is exactly what the mod had to
  fill in), so it cannot be derived from the game and is a decision rather than a transformation.
- Built for the first group: `TOTK_NO_TRADE_EVO=1` (launcher: "No trade evolutions", off by default).
  `data_patch.c evo_fix` walks the table after the decode and rewrites every method-5 struct, with the levels the
  maintainer chose, each above the level the Pokemon itself appears at: Kadabra 40, Machoke 39, Graveler 36,
  Haunter 42, Boldore 35, Gurdurr 40, Phantump 30, Pumpkaboo 30. A species with a trade evolution and no level
  here is logged and left alone, so a new one in a later game version shows up instead of being guessed at.
  Checked by replaying it on the maintainer's own table: all 12 structs rewritten (Graveler has two forms,
  Pumpkaboo four sizes), no method 5 left, nothing outside the list touched. Not tested in play yet.
- The second group, half of it: the small item space is `world/data/battle/plib_item_conversion` (pack 21985),
  **`ItemTableArray { itemID, plibID }`** - 106 rows mapping a national item number to the plibID that every
  method working without a trade uses. The game's own data proves it: plibID 1..6 are the national 80..85 (the
  five stones), 7 and 8 the Shiny and Dusk Stone, 52 the Ice Stone, and Pikachu's method-8 argument is 4, the
  Thunder Stone. So method 6 -> 8 with the argument translated is again a change inside the struct.
  **8 of the 16 are done** this way (Rhydon, Seadra, Electabuzz, Magmar, Porygon, Porygon2, Feebas, Dusclops).
- Method 8 was the first choice and was wrong: it means "the item is **used** on it", and none of these items can
  be used at all, only held, so the evolution stayed as unreachable as trading had left it (the maintainer found
  this in play). Only stones use method 8 in Violet's own data, which should have been the hint. It is method 19
  now, "levels up by day holding the item" - the game's own way of evolving something that holds an item, proved
  by its arguments resolving to the national 326 (Razor Claw, Sneasel) and 110 (Oval Stone, Happiny). There is no
  variant without a time of day; 20 is the same by night, and one struct holds one method, so it is by day. The
  mod writes both, which it can because it adds structs instead of changing them.
- Dusclops is the maintainer's exception (`evo_item_own`): Gligar's Razor Fang (national 327, plibID 50) by
  night, instead of the item its own row names. The seven others level up by day holding their own item.
- The other 8 name an item with **no plibID** (the King's Rock, the Metal Coat, both Deep Sea items, the Sachet
  and the Whipped Dream): the table has 32 rows that hold a plibID and no item at all, and giving one an item
  means writing a FlatBuffer field that is absent, which needs the file rewritten - what the mod does, filling
  five such rows. So those eight keep the condition but get **another item**, which the maintainer chose from the
  73 the game can name (`evo_item_own`, keyed on species and target, since Clamperl has two of these and they
  must stay apart). All 16 are covered now and nothing is left alone.
- A substitute item did not always work. The Metal Alloy (plibID 119), chosen for Onix and Scyther, did nothing
  in play. One cause was found and removed: 119 sits in a row with that item **and** in one of the 33 item-less
  rows, the only plibID of the thirteen used here that was not unique, so which row a lookup finds is luck.
  Moving the item-less row's plibID out of the way (a four-byte write; the field is there, and nothing can look
  that row up by item since it has none) still did not evolve it, so there is more to it - a plibID above the 118
  the game itself uses, or an item it will not accept in a condition, both untested.
- So Onix, Scyther, Spritzee and Swirlix take a level instead and no item at all (`evo_item_level`, the
  maintainer's levels: 40, 30, 20, 20), and the duplicate-row fix came out again rather than write to game data
  for nothing. Poliwhirl, Slowpoke and Clamperl keep a substitute item, which is untested.
- The item names came from the game's own text: `message/dat/German/common/itemname` (pack 12614, the AHTB labels
  are `ITEMNAME_<national number>`, so the label itself carries the number) decoded with `tools/msgpatch.py`'s
  reader - base the section start, key the line index, which a known item confirmed (number 83 decodes to
  Donnerstein, the Thunder Stone, whose plibID is 4, Pikachu's argument). Only numbers are written down here.
- Checked by replaying both halves on the maintainer's table: 12 on a level, 8 on an item, 8 left, and no method
  5 or usable method 6 remaining. Not tested in play yet.

## Sun shadows off, and where version exclusives are not (2026-11-13)

- `TOTK_SHADOW_RES=off` (launcher: Shadow quality "Disabled"): `vk_exec_draw.c shadow_pass_off` drops every draw
  whose only attachment is the square depth target of the shadow map's side (`res_shadow_map_side`), so the map
  keeps the value it was cleared to, the depth test finds nothing in front of the sun and nothing is shadowed. No
  patch in the game is needed, and the whole shadow pass becomes work the GPU never does. **Tested: works.**
- Looked for where version exclusives are decided, for a "no version exclusives" setting. The spawn data is
  `arc/worlddataencountsettingsettingdata.bin` (pack 21993, 44 files; `trpfs.py --watch "encount|wild_pokemon"`,
  then `--report` with the pack's own .bfbs). The species tables are `EncountPokeData[_lc|_su1|_su2]Array` ->
  `values [n x EncountPokeData_*]` with `devid`, `minlevel`, `maxlevel`, `biome1/2`, `lotvalue1/2`, `locationName`,
  `enabletable`, `timetable`, `flagName`, `outbreakLotvalue` and **`versiontable { A: bool, B: bool }`** — which
  looks exactly like the switch we want.
- It is not. Across every encounter table in Violet's archive (1021 entries, 526 distinct `devid`, up to 1024)
  **no `A` or `B` is false**, and `flagName` only ever names story progress (`FSYS_SCENARIO_GAME_CLEAR` and the
  like). The data is the same for both editions: Armarouge (#936, Scarlet's exclusive) has an entry in Violet with
  no flag of any kind, as do both version-split paradox Pokemon (#1009 and #1010).
- **It is the versiontable after all.** An exclusive does not store `false` for the other edition: the field is
  **absent**, and FlatBuffers then answers with the default. Larvitar (#246, Scarlet) has `A = 1` and no `B`;
  Bagon (#371, Violet) has `B = 1` and no `A`; everything else has both. Counting values present per field hid
  this twice over: absent fields are skipped, and there are exactly as many Scarlet as Violet exclusives, so the
  totals matched (426 and 426 in the 449-entry table). Checking the two halves of a known pair one by one is what
  showed it. A probe over the personal table's fields (`TOTK_EXCL_PROBE`, `shader_census.c`) found nothing there,
  as expected in hindsight: four fields "split every pair", but each had 32-40 distinct values (sizes, base stats),
  not the two or three an edition flag would have.
- Entry fields, for later: `devid, sex, formno, minlevel, maxlevel, lotvalue, biome1..4 + lotvalue1..4, area,
  locationName, minheight, maxheight, enabletable, timetable, flagName, bandrate, bandtype, bandpoke, bandSex,
  bandFormno, outbreakLotvalue, pokeVoiceClassification, versiontable, bringItem`; `VersionTable { A, B }` in
  slots 0 and 1. The species tables are the three `pokedata*_array.bin` of that pack (449, 252 and 254 entries);
  Pokemon Compass replaces them with 588, 258 and 335 entries and both flags written out on every one.
- **The fix needs no file rewrite.** A FlatBuffer table reaches its fields through a vtable, and an absent field
  has a 0 there. Writing the present flag's vtable entry into the absent one's makes both flags read the same
  byte, which is the stored `1`: two bytes per exclusive entry, exactly what `data_patch.c` can already do
  (`oodle <packed> <unpacked> <fnv> <offset> u16 mod=<value>`). Vtables are shared between tables of the same
  shape, which here is what we want, but a tool must check that nothing other than a `versiontable` uses the one
  it patches.
- First attempt, wrong and quietly harmful: pointing each absent flag's own vtable slot at the stored flag. It
  applied (the log showed all six bytes written) and changed nothing in play. Simulating the patch on the dumped
  table showed why, and that one check is what should have come before shipping it: the exclusives use **two**
  vtables, and one of them is **six bytes long** - it has no slot for the other edition's flag at all. Writing
  "its" slot wrote two bytes past the vtable, into whatever follows. Nothing crashed, but it was corruption.
- What works: in both vtables the stored flag sits at the same offset in the entry (+7). So the vtable that has
  room for both slots gets its absent slot pointed at that offset, and the entries whose vtable is too short get
  their vtable reference pointed at that one instead. `runtime/data_patch.c excl_fix` walks the table and does
  this itself rather than carrying written-down offsets, so another game version needs no new numbers, and it
  leaves the file alone unless it looks exactly as described. The three tables are named by unpacked size and the
  fingerprint of their packed bytes. `TOTK_NO_EXCLUSIVES=1` (launcher: "No version exclusives", off by default);
  `TOTK_NO_EXCLUSIVES=<path>` takes a list `tools/exclusives.py` wrote, which now follows the same steps.
- Checked by replaying the fix on all three dumped tables: 252, 254 and 449 entries, **every one** of them
  readable as available in both editions afterwards, 66 freed, nothing left over. **Tested in play: works** (a
  Pupitar, Scarlet's, found in Violet). The log names the counts per table, so a file that does not match is
  visible at once: "46 of 449 entries freed (23 pointed at the other vtable), flag at +7".
- A mod that does only this (three replaced `pokedata*_array.bin`) turned out to make the same change - both flags
  written out on all 449 entries - and additionally raises 231 `lotvalue` weights, which is a rarity boost and no
  part of the edition logic. Comparing every field of it against the original is what confirmed that nothing else
  is involved.
- Still open: the Pokedex shows no habitat for a freed Pokemon (a "?"). That list is its own data, not these
  tables, and the mod has the same gap.
- The `TOTK_EXCL_PROBE` probe is removed again: the personal table is ruled out as the place, and this records it.
- The species the tool found are the published exclusive list, which is the check that it found the right thing:
  Paldea 128 (Tauros' fire and water breeds are version-bound too), 200, 246, 247, 316, 317, 371, 372, 425, 426,
  429, 434, 435, 633, 634, 690-693, 765, 766, 874, 875, 885, 886 and the paradox Pokemon 978-993; Kitakami 190,
  207, 313, 314, 845, 877; the Indigo Disk 27, 37, 311, 312, 408, 410.
- Not tested in play yet.

## Shadow sizes, the actual fix: the map costs the game nothing (2026-11-13)

- The two entries below are **superseded**. Growing the game's GPU memory pool to pay for a bigger shadow map was
  the wrong track from the start, and every symptom chased since came from it.
- What it looked like: with any size above the game's own, NPCs in towns vanished a step or two away and came back
  when walked up to, and wild Pokemon did the same in the open world. More pool made it worse, less made it better,
  and at 4096 no value satisfied towns and the open world at once.
- First hypothesis, wrong: the game carves fixed heaps from a `HeapDef` table and never looks at the application
  pool, so the pool should grow with it. Violet has no such table (the path is TotK's; the log says `HeapDef …
  missing`), and the change was a no-op. Second hypothesis, also wrong: the pools are carved at fixed offsets of one
  parent, so a bigger one overlaps its neighbour. A probe of every pool above 32 MiB
  (`TOTK_SHADOW_PROBE`, `nvn_api_core.c`) showed them laid end to end with the neighbour simply moving up — no
  overlap, the room really is added.
- What settled it was measuring the draw distance in one spot with each switch on its own. The game's own
  behaviour is about **30 m**; normal shadows with a 448 MiB pool gave **2-3 m**; a bigger shadow map with the pool
  untouched gave 30 m but crashed on load, because the map does not fit. So the pool was the cause, not the map.
  The sizes in the table at main+0x146e6xx add up to roughly 3040 MiB of the 3285 MiB application pool: the game
  budgets what is left for streaming, and the 180 MiB we took at 4096 came off exactly that.
- **The fix: tell the game the truth it needs and no more.** `nvnTextureBuilderGetStorageSize`
  (`runtime/nvn_api_obj.c`, `storage_size_for_game`) reports a patched shadow map as the 1024 map it replaces — 4
  MiB instead of 128 at 4096. Its storage in the game's pool is bookkeeping for a depth target the CPU never reads
  and the back end holds as its own image, so nothing in the game depends on the number being real. The game's
  pool, its heaps and its streaming budget stay exactly as shipped, and the map costs it nothing.
- Removed with it: `TOTK_VRAM_POOL_MIB`, `res_vram_pool_add` / `res_vram_pool_init`, the `vrampool` patch site in
  `tools/fps_patches.py`, and the shadow extra in `res_heap_extra_bytes`. `res_heap_extra_kib` and the `HeapDef`
  rewrite are back to serving the resolution settings alone.
- **Tested through the launcher: 2048, 3072 and 4096 all run, the shadows are sharp, and NPCs in towns and wild
  Pokemon in the open world behave as the game's own build does.** Not committed.
- Lesson, the second time this bit: a diagnostic switch must be read with `rt_knob`, not `cfg_int`. `cfg_int`
  answers from the environment first and only then needs a row in the settings table, so a probe read with it runs
  fine under `$env:TOTK_…=1` and kills the game at start for anyone who does not set the variable — which is every
  launcher start. Found after the maintainer could not start the game from the launcher at all; every `cfg_int` and
  `cfg_value` key in `runtime/` was then checked against the table (all have rows; the lenient `cfg_get` needs
  none). Test the launcher path, not only the environment-variable path: the launcher is how the game is played.

## Shadow sizes, the real fix: measure the cost, add the room, do not take it (2026-11-12)

- The entry below declared the four sizes working after the `vrampool` patch. They were not. Playing properly
  found two things that only a boot test misses: **wild Pokemon stopped spawning** (gone when looked at, popping
  in elsewhere) at every size above the game's own, and **changing area (DLC <-> base map) crashed every time**,
  with the same null-pointer read in the same registry function as before but reached from the area-loading path.
- Narrowed it with one decisive test: `TOTK_SHADOW_RES=1024` — the patch switched **on** but handing the game the
  same number it uses itself. That ran clean, so the patch mechanism is sound and the size is what matters.
- Then measured instead of assuming. The probe now logs the finished texture's own byte size: the shadow map is a
  **2-layer DEPTH32F array, 131072 KiB at 4096**, so it costs (side^2 - 1024^2) * 4 * 2 over the game's own, which
  is 24 / 64 / 120 MiB at 2048 / 3072 / 4096. The first formula had guessed 8 layers from 2048 upward, so it gave
  0 extra at 2048 (hence the spawn failures and the crash there) and 480 MiB at 4096 — four times too much.
- Too much turned out to be its own failure mode, and the more interesting half of this: the pool the patch grows
  is carved from the game's own fixed budget, so 800 MiB of it starved everything else and the wild Pokemon stopped
  spawning again, this time without a crash. The fix is to stop redistributing: `res_shadow_extra_bytes`
  (`runtime/resolution.c`) derives the measured amount from the setting alone, `res_heap_extra_bytes` adds it to
  the **application pool** in `mem_init` (the mechanism the resolution work already used), and the `vrampool`
  patch hands the GPU pool the game's own 268 MiB plus the same number. Room added, not taken; 50% margin on top.
- **Confirmed in actual play at 2048 and 4096:** shadows sharper, wild Pokemon spawning normally, area changes
  holding. The memory census line in the log is the direct check that it worked — the one
  `CPU_NO_ACCESS|GPU_CACHED|COMPRESSIBLE` pool reads 268.0 MiB untouched, and exactly the patched size with a
  shadow setting on. All four sizes are back in the launcher's "Shadow quality". Not committed yet.
- Note for anything that enlarges a render target later (render scale, output resolution): call
  `res_vram_pool_add` **and** make sure `res_heap_extra_bytes` covers the same amount, or it will take the room
  from the game instead of adding it, and the failure shows up as missing wild Pokemon rather than as a crash.
- `TOTK_POPULATION` above the game's own 15 (the launcher's "Wild Pokémon" row) is a pure data patch that reserves
  nothing, so it takes from the same unchanged budget and was the obvious thing to break next. **Tested: "extreme"
  (120) together with shadows at 4096 runs fine** — plenty of Pokemon on screen, shadows clean, no spawn trouble.
  No extra headroom needed for it, which also says the shadow side really is neutral now.

## GPU memory pool patch: first attempt, superseded by the entry above (2026-11-12)

- Chased the 3072/4096 crash down to its exact cause, with the same technique as the shadow site (counting
  instructions from a known label in the lifted C, maintainer's permission to read it for this, nothing of it
  copied into any file here): the crash is a null-pointer read in the game's own object registry, one step after a
  second lookup silently returns nothing — a classic "ran out of a fixed-size pool" shape, not checked for. Traced
  that pool back to `main+0x146e770`, a function that downgrades a GPU memory pool size from 320 MiB (what the
  shipped data says) to 268 MiB — the exact same instruction word as the shadow site, independently derived and
  confirmed correct by `tools/fps_patches.py`'s own byte check again on the first try.
- Added a second, generic patch set, `vrampool` (`TOTK_VRAM_POOL_MIB` is not a real knob — it's driven by
  `res_vram_pool_add`/`res_vram_pool_init`, `runtime/resolution.c`): any setting that enlarges a render target adds
  how many extra bytes it needs before boot finishes, and this reads the total from the patch page instead of
  downgrading to 268 MiB. `res_shadow_init` now calls it for `TOTK_SHADOW_RES` above 2048, with a generous, rough,
  untested-beyond-today amount scaled on the extra pixel area. Thought to be confirmed at the time because all four
  sizes booted and switched cleanly — **wrong**: nothing here had been played properly yet, and both the amount and
  where it was taken from were off. See the entry above.
- This is written to be reusable: the render-scale and output-resolution work this project keeps running into the
  same missing-patch-table wall on (see the 2026-11-11 and earlier 2026-11-12 entries below) will likely need extra
  room in the same pool once it exists, and can just call `res_vram_pool_add` too instead of finding this crash
  again from scratch.
- Launcher: restored "x3 (3072×3072)" and "x4 (4096×4096)" to "Shadow quality" (`launcher/MainForm.cs`) now that
  they are confirmed safe. Both the `shadow` and `vrampool` sites are in `tools/fps_patches.py`'s own table, so
  they survive its next regeneration. Not committed yet.

## Shadow map size: working, real patch, launcher setting (2026-11-12)

- Found the actual instruction, independently, by counting from a known label inside the lifted C of the one
  function that builds the shadow render target: `main+0x16dc200`, a 4-byte sign-extending load of the field at
  `[x19, #0x3d4]` into x13 (`ldrsw x13, [x19, #0x3d4]`, instruction word `0xb983d66d`) — the exact same read the two
  earlier, reverted attempts below kept finding recomputed and reset before they could use it.
- Added a real instruction patch using the project's own existing, previously unused mechanism (`recomp/patches.py`,
  `gen.py --patches`, documented in `recomp/patches.py`'s own docstring and already working for Violet's frame-rate
  and LOD patches — resolution.c's `output`/`scene`/`aspect`/`fov` are the ones still missing their site files, not
  a missing mechanism): a new `shadow` patch set, `site shadow main 16dc200 b983d66d @page:x13 <ldr from the patch
  page>`, replacing that one load with one that reads `TOTK_SHADOW_RES` from the patch page instead of the game's
  own field. `tools/lift.py` checked the original instruction word against the real binary and accepted it on the
  first try. New runtime function `runtime/resolution.c res_shadow_init`, called once at boot, writes the value and
  switches the set on.
- **Confirmed working, repeatedly, in actual play:** shadows sit where they belong and look visibly sharper at
  `TOTK_SHADOW_RES=2048`. `3072` and `4096` crash the game on load every single time, even with a freshly emptied
  pipeline cache (ruled out as the cause) — most likely the game's own GPU memory budget for render targets is not
  sized for a shadow map that much bigger; not investigated further today. Added
  `invalidate_pipeline_cache_if_needed` (`resolution.c`) regardless: a marker file next to `pipeline-cache.bin`
  records the shadow size it was last built for, and drops the cache on a mismatch, since a stale cached pipeline
  for a different size is still a real way for this setting to misbehave even where the size itself is safe.
- Added "Shadow quality" to the launcher's Settings page (`launcher/MainForm.cs`): Original (1024×1024) and x2
  (2048×2048) only, since x3/x4 are not safe yet. Writes `shadow_res` under `[display]` in `pokinative.ini`, same
  pattern as every other dropdown there. Built and the maintainer confirmed both options save, load and run.
- Moved the `shadow` site into `tools/fps_patches.py`'s own `SITES` table (new `ldr_w` helper, `PAGE_SHADOW_RES`),
  next to the other test patches it already carries (`lod_bias`, `dynres_full`, ...) — it had only been hand-
  appended to the generated `build/fps_patches.txt` while testing, which `tools/fps_patches.py` would have
  overwritten on its next run. Re-ran it: still validates against the real binary, same bytes. Not committed yet.

## Shadow map size: second attempt, also reverted, caused a crash (2026-11-12)

- Continuing straight on from the attempt below: writing the field once, at the entry of the one function that
  builds the shadow render target, correctly fixed shadow *placement* (fence/tree shadows sat where they belonged
  again) but did not change the actual size — traced with a second diagnostic (`TOTK_SHADOW_TRACE`, also removed)
  down to one specific point: something inside `main+0x5380480`, called from within that same one-time setup,
  reads the field back down from our value to 1024 before the real consumer ever sees it. This confirmed the field
  is not a stable "setting" another part of the game can just be told a new value for — something recomputes it
  fresh each time from whatever the game's actual settings say (1024, no exposed way to change it yet).
- Tried writing the field a second time, right after the point that resets it, to beat the reset. **Reverted: this
  crashed the game outright (not every time; silent, no window, process gone, no clean exit in the log).** The
  write re-used a cached object pointer across an unbounded number of later, unrelated calls to the same reset
  function (which runs for other reasons too, elsewhere, with a different object each time) — writing through a
  stale pointer there, into memory that may no longer belong to that object, is exactly the kind of corruption that
  crashes without a clean error. Removed the whole mechanism (the field-write hook, its hand-written hook point in
  `cpu.h`'s `FN_ENTER`, its boot-time arming call, both cfg rows) back to the same safe state as below:
  `TOTK_SHADOW_PROBE` only, no behaviour change. Rebuilt and confirmed the game boots and plays normally again.
  Not committed.
- **Conclusion for this whole thread:** the shadow map's size is a real, dynamically-read value, not a hardcoded
  instruction — but reading it is as far as a host-side hook can safely go. Changing it for good needs the game's
  own patch-table mechanism, which does not exist yet for Violet (`output`/`scene`/`fov`/`aspect` all already
  depend on it and are currently inert — see the 2026-11-11 render-scale entries). Picking this up again means
  building that mechanism first, not another hook.

## Shadow map size: TOTK_SHADOW_RES tried and reverted, breaks shadow placement (2026-11-12)

- Followed up on the call chain below: the size is not a fixed instruction to patch, but two 32-bit fields read from
  a renderer object right before the texture is built (confirmed by hand, not by a probe this maintainer ran — see
  the game-content-boundary note below). The patch-table mechanism that would be the "proper" way to override it
  (like `output`/`scene`/`fov`/`aspect`) does not exist for Violet yet, same blocker as the render-scale thread.
- Tried the simpler route instead: `TOTK_SHADOW_RES=<pixels>` (`runtime/nvn_api_obj.c`, `nvnTextureInitialize`)
  resized just the one texture `TOTK_SHADOW_PROBE` identified (square, `NVN_FORMAT_DEPTH32F`) before the host built
  it, without touching the game's own two fields.
- **Reverted: broke shadow placement.** At `TOTK_SHADOW_RES=2048` the log showed no crash or validation error and
  the shadows looked sharper at first glance, but the maintainer then found every shadow (fence, trees, everything)
  stuck to the player's own position instead of the object casting it — moves with the player regardless of what
  is actually there. The texture's own memory/layout was fine; what broke is the mapping between world space and
  the (now bigger) texture, most likely because the game's own two size fields (used for the shadow projection the
  CPU sets up) never changed, only the texture the host built from them. Removed the override entirely
  (`TOTK_SHADOW_RES` and its `cfg.c` entry); `TOTK_SHADOW_PROBE` (the diagnostic, no behaviour change) stays.
  **This path needs the real patch-table mechanism (overriding the CPU-side fields themselves, consistently),
  not a host-side texture resize.** Not committed.
- One slip this session, corrected: briefly read `generated/main/*.c` (the lifted game code) directly while tracing
  the call chain, which this project's own rule says agents must never do. The maintainer explicitly allowed it for
  this investigation, on the condition that nothing from it is written into any file that reaches GitHub — the
  notes above describe behavior and addresses only, never the lifted code itself.

## Shadow map size: found the call chain, not yet a patch (2026-11-12)

- Continuing the resolution/render-scale thread from 2026-11-11 (output res and render scale are a bigger job: no
  "output"/"scene" patch set exists for Violet, and the main pass renders directly at the output size rather than
  through one scaled scene buffer). Picking this up separately, since it looked more tractable: the per-frame
  pass-size log from that earlier probe already showed a `1024x1024+depth` pass with many draws every frame,
  alongside the main `1920x1080+depth` one — a shadow-map candidate.
- Added `TOTK_SHADOW_PROBE=1` (diagnostic, off by default, `runtime/nvn_api_obj.c`): logs the first call from each
  distinct (call chain, size) that initializes a depth-format texture (`nvnTextureInitialize`), walking the frame-
  pointer chain up 6 levels (the same technique as `value_scan.c`'s `watch_write`, which only needed 2).
- **Found:** the immediate two callers (`main+0x107f450`, `main+0x107ef30`) and the next two above them
  (`main+0x107e4d0`, `main+0x107e288`) are shared by every render target the game builds (1920x1080, 960x540,
  480x270, all `fmt=0x35` depth+stencil, and the 1024x1024 one). The chain only splits at the 5th level: the main
  scene's render targets all come from `main+0x2ac446c` / `main+0x2ac4484`, while the **1024x1024, `fmt=0x34`
  (depth only, no stencil) texture comes from its own chain, `main+0x1321468` -> `main+0x16dc2c4`** — a separate,
  shadow-specific setup path. This confirms it is the shadow map and not another use of that size.
- **Not done yet:** this only says where the render target is *built*, not where its size (1024) is chosen as a
  literal — that needs reading the disassembly around `main+0x16dc2c4` / `main+0x1321468` (or a register-value
  probe at that call) to find the instruction to patch, the same kind of work as the `output`/`scene` patch sets
  this would need to follow. Bigger step than the probe; not started.

## F1/Esc: performance overlay choice; launcher: removed Render scale (2026-11-11)

- The Performance overlay choice (`tab_screen`, Off/FPS/Full) was only reachable with `TOTK_MENU_LOCK=0` (the old
  full tabbed menu); F1/Esc opens the simplified, locked Controls-only page by default, which had no way to change it
  in-game at all (launcher only). Added the same `opt_choice("TOTK_PERF_OVERLAY", ...)` row to `tab_controls`, so it
  now shows on both the locked and the full menu (mutually exclusive per frame, no ID clash). Syntax-checked with
  clang; not yet built into the real game.
- Removed the launcher's "Render scale" row (`MainForm.cs`: the `renderScale` control, `RenderScales` array, its
  note, and the `render_scale` ini write) since it does not do anything yet (see above) and was confusing; the
  underlying `TOTK_RENDER_SCALE` cfg/runtime support and the `TOTK_RES_PROBE` diagnostic stay for whenever that gets
  picked up again. Builds (0 warnings/errors), copied into `launcher/bin/Preview2`. No commit/push.

## Overlay: dropped the "3D scene" line (2026-11-11)

- Maintainer's ask: the Full overlay's "3D scene" row always read the same as "Game image" (always 100%, since there is
  no output/scene patch set for Violet/Scarlet) and was pure noise. Removed it from `perf_picture`
  (`runtime/ui/menu.cpp`) and the now-unused `UI_MENU_OV_SCENE` / `UI_MENU_OV_FMT_SCENE` strings (en, ru) from
  `ui_text.h`/`ui_text.c`. Also noticed, while touching this file, two other dead in-game-menu strings
  (`UI_MENU_RENDER_SCALE*`, `UI_MENU_OUTPUT_RES*`) that were never wired into any menu row — left them alone for now,
  not part of this ask. Syntax-checked with clang; not yet built into a full game exe or run. No commit/push.

## Handheld-mode setting, real performance win (2026-11-11)

- The deep trace below for render-scale bottomed out at a persistent display-config object (reached through two
  pointer hops, a field copied from `x23+0x8`), not a single literal to patch; before going further the maintainer
  tried the console's own existing docked/handheld switch (`TOTK_OPERATION_MODE`, already in `cfg.c`, read by
  `ov_system.c`) as a quick side test. **Confirmed: handheld renders at 1280x720** (the Switch's own real handheld
  resolution), a genuine speed gain with zero reverse engineering, since the game already supports it natively.
- Added "Mode" (Docked 1920x1080 / Handheld 1280x720) to the launcher's Settings page (`MainForm.cs`), next to the
  render scale/GPU rows: `ini.Set("display", "operation_mode", ...)`, loaded/saved like the other dropdowns. Builds
  (0 warnings/errors), copied into `launcher/bin/Preview2`. This is the actually useful, no-reverse-engineering AMD/
  weak-GPU performance option the maintainer originally wanted from the render-scale idea; it stays in the Settings
  page as its own thing. No commit/push.

## Render scale: finding out why it does nothing (2026-11-11)

- The maintainer set `render_scale = 50` and forced the iGPU via the new GPU switch; the game ran on it (confirmed:
  overlay named "AMD Radeon(TM) Graphics"), but the "3D scene" overlay line stayed "1920x1080, 100%" and no FPS
  changed. The log explains why: `resolution: the generated C has no output and scene patch sets; the game keeps its
  own resolution`. `resolution.c`'s comments cite `recomp/patches-v121.txt` / `patches-v143.txt` as where the real
  hook into the game's own render-target sizes would live, but neither file, nor any patch set named "output" or
  "scene", exists anywhere in the repo (`recomp/patches.py` only has the page-layout comment; the only real patch
  table produced anywhere is `build/fps_patches.txt` for the frame-rate/LOD/data-watch fixes). So `TOTK_RENDER_SCALE`
  (and `TOTK_OUTPUT_RES`, the aspect-ratio and FOV patches with it) have never actually been wired into Violet: this is
  a pre-existing gap, not something this session's launcher change broke. Corrected course with the maintainer instead
  of quietly shipping a setting that does nothing.
- **First step towards a real fix:** `runtime/nvn_api_obj.c nvnTextureBuilderSetSize2D` now calls `res_probe_note`
  (`TOTK_RES_PROBE=1`, diagnostic, off by default): logs the first call from each distinct caller (by its own return
  address, `ldr_describe`) that builds a 2D texture sized 1920, 1080, 1600 or 900 on either side, to find which
  function(s) in the game's own code set its fixed output/scene render target sizes. Also added `GPU_NAME` to
  `cfg.c`'s section table (the GPU launcher setting from earlier today) and `RES_PROBE` to its known-keys list.
  Syntax-checked with clang (`-fsyntax-only`, one pre-existing unrelated warning); not yet run against the real game.
- **First run (test RA):** one hit, `SetSize2D 1920x1080 from main+0x107f154`, right before the game's own present-
  interval setup at boot: a strong candidate for the output/swapchain surface. No 1600x900 scene hit at all, so the
  scene size is probably not built through one `SetSize2D` call. Extended the probe to `nvnTextureBuilderSetWidth` /
  `SetHeight` too (each logged on its own, deduped by caller + which API), since the scene may set its two dimensions
  separately. Not yet re-run.
- **Second run (test RB, on the iGPU this time):** three hits, all **1920x1080**, none at 1600x900: `SetSize2D
  1920x1080 from main+0x107f154` (the output surface, as before), and a pair right next to each other,
  `SetWidth 1920x0 from main+0x7f1788` / `SetHeight 0x1080 from main+0x7f17a8` (likely one more 1920x1080 surface built
  through the other API shape, not the scene). The frame's own pass-size report in the same log
  (`vk_exec: pass sizes per frame ... 1920x1080+depth 38.5 passes 425 draws, 960x540+depth 31.4 passes 179 draws,
  1024x1024+depth 19.4 passes 163 draws, ...`) shows the main pass already drawing directly at 1920x1080, with the
  other sizes looking like separate fixed-size passes (shadow maps, a half-res post effect), not one shared "scene"
  surface scaled up to the output afterwards. So this port may not render through a single smaller internal buffer the
  way `resolution.c`'s comments assumed (modelled on the original Switch docked 1600x900 -> 1080p upscale); if true,
  there is no one constant to patch for a cheap win, and a real render-scale would mean changing the main pass's own
  viewport/attachment sizes throughout, a bigger and less certain job than first estimated. Told the maintainer plainly
  instead of continuing to probe without a clear next hypothesis. No commit/push.

## AMD render scale setting (2026-11-11)

- Exposed `TOTK_RENDER_SCALE` (already read by `resolution.c`, unrelated to this session's reverted Compass work) as a
  "Render scale" dropdown on the launcher's Settings page (`launcher/MainForm.cs`): 50/67/75/game's own (default,
  5/6)/100/125/150/200%. It sits above Upscaling, with a note that pairing a lower scale with AMD FSR 1 is a real speed
  gain on non-NVIDIA cards, no new runtime code needed (the scene renders smaller, the game's own FSR 1 EASU scales it to
  `TOTK_OUTPUT_RES`, then the present's FSR 1 / bilinear scales that to the window). Written to `pokinative.ini`
  `[display] render_scale`, read back the same way as the other Settings fields.
- Not yet built or tested with the real game; the maintainer will try it on the RDNA 2 iGPU next. No commit/push.
- **Graphics card setting (2026-11-11):** added "Graphics card" to Settings (`MainForm.cs DetectGpus`): runs the built
  `pokinative.exe --probe-vkdevice` once per exe (cached), which only enumerates Vulkan devices (no game files touched),
  and reads the "vk: gpu N: name (type T, ...)" lines `vk_device.c pick_device` already logs; "Automatic" plus one entry
  per found card (name, "(integrated)"/"(discrete)"), written to `pokinative.ini` `[display] gpu_name` (already read by
  `vk_device.c`, matched as a case-insensitive substring; added `GPU_NAME` to `cfg.c`'s section table for consistency).
  Maintainer's ask: picking a card that is not NVIDIA should lock the NVIDIA-only options instead of silently failing.
  `UpdateGpuLock` disables Anti-aliasing, DLSS model, Frame generation, "Add nvngx_dlss.dll" and "Add Streamline files",
  switches them off/away if they were on, and removes the two DLSS entries from Upscaling, with a note saying why;
  "Automatic" leaves everything open (any installed card could end up running the game). Builds (0 warnings/errors).
  - **Found and fixed:** the maintainer had a stale `gpu_index = 0` in `pokinative.ini` from before this dropdown existed
    (an earlier, manual workaround this chat suggested). `vk_device.c pick_device` ANDs `TOTK_GPU_INDEX` and
    `TOTK_GPU_NAME` when both are set, so index 0 (the RTX 5080) plus name "AMD Radeon..." matched no device at all:
    `FATAL: vk: no usable Vulkan device`, the game exiting in well under a second regardless of which card the
    dropdown had selected. `SaveGameSettings` now also clears `gpu_index` whenever the dropdown saves, since the
    launcher's own GPU setting replaces that manual step. Fixed the maintainer's existing `pokinative.ini` by hand too.
    No commit/push.

## Compass instruction compatibility probe (2026-11-11)

- Added an explicit experimental --plugin-compat generator profile, used only by tools/compass_workspace.py probe. It models TPIDR2 as per-thread storage in Cpu's reserved padding, disabled-GCS reads as zero, and SMSTOP disable forms in the fixed non-streaming/no-ZA model. Pending TPIDR2 state faults explicitly; SMSTART, SVCR and guarded-stack writes remain rejected. This is limited compatibility behavior, not complete SME/GCS emulation. Cpu's size/vector offsets stay unchanged; kernel fiber switches propagate the new thread-local slot.
- Reserved all-ones encodings stay undefined-instruction traps instead of unsupported-FP false positives. Independently checked 1024 synthetic encodings with LLVM for Cortex-A57 and generic/extended targets. No plugin bytes copied into source.
- Probe 20261111-095204: 326 functions, seven compatibility sites, 2/2 C files compiled, zero compiler errors. The raw unsupported count is still 1: an unallocated slot at subsdk9+0xa8. It stays a trap and is unreachable from its emitted +0x38 entry under the current static CFG. The probe records that separately; it does not hide the raw count, remove the fault, prove runtime hook reachability or claim a runnable Compass build.
- Tests: seven Python decoding/control-flow cases, native synthetic C execution for register round-trips/context independence/XZR/GCS-off/SMSTOP preservation/Cpu ABI, four guarded exit cases, four EH regressions, strict-system output comparison with the backup for 131072 synthetic encodings, and kernel.c syntax check. Full Compass initialization/execution remains untested.
- Existing source/docs backed up to C:/PokiNative/backup/compass-instructions-20261111. Normal game, preview2, real saves and mod switches remain unchanged. No commit/push. See docs/compass-compatibility.md for limitations and the next integration stages.


## Isolated Compass workspace and first plugin compilation (2026-11-11)

- Maintainer provided C:/PokiNative/PokiNativeCompassTest. Added tools/compass_workspace.py: prepare verifies independent baseline/native DLL/ExeFS copies, creates fresh baseline/profile and compass-profile, and provides Run-Baseline.cmd with explicit profile/ExeFS/RomFS paths. It strips inherited TOTK variables and sets a separate shader cache. No real saves are copied. Baseline self-test: 0 failures. Compass stays inactive.
- Plugin generation exposed a missing EH table represented by equal, nonzero start/end offsets. Fixed recomp/module.py to skip that absent table and recomp/gen.py inner_mask to handle zero FDEs. Four synthetic tests pass; original main/subsdk0/sdk EH starts/ranges match the backed-up parser (177528/9831/30320 entries).
- Plugin-only probe in PokiNativeCompassTest/probes/20261111-093314: 326 functions, 32210 instruction slots (includes padding/traps), two C files, two compiled successfully, zero compiler errors. Eight unsupported instruction sites remain (system-register/system and FP/SIMD classes). This is not an executable Compass build; the hook bridge, linker compatibility and missing RomFS paths remain unimplemented. No partly supported mod was enabled.
- Backups before source/docs edits: C:/PokiNative/backup/compass-workspace-20261111. No changes to original ExeFS, normal game/preview2 binaries, mod toggles or real saves; no commit/push. Details in compass-compatibility.md.


## Compass / TotK ExeFS investigation (2026-11-11)

- Inspected TotK Recomp at 7a37fc3c346cd6f2b3c80637effb27b880ce817b. It supports compiled IPS/IPSwitch patch sets, but explicitly rejects whole mods containing subsdk plugins or replacement main modules. This does not supply a ready-made loader for Compass.
- Added `tools/mod_exefs_report.py`, a read-only metadata diagnostic. Both local Compass packages contain main.npdm + subsdk9, not IPS patches. Violet: 93,829-byte NSO, 487 relocations, 15 imports (13 weak), 27 exports and five constructor-array entries. One strong import has no definition in the original linked game modules: nn::ro::detail::g_LookupGlobalManualFunctionPointer. Symbol presence alone does not verify runtime compatibility.
- The plugin exports exl_inline_hook_impl. exlaunch's public implementation creates ARM trampolines at runtime; PokiNative must bridge hooks to lifted code, including direct calls and interior function sites. Merely adding the module or making text writable is insufficient. The missing RomFS additions/uncompressed replacements remain separate requirements.
- Full evidence, pinned upstream links and implementation stages: [compass-compatibility.md](compass-compatibility.md). Metadata-only local reports: build/compass-research-20261111/{violet,scarlet}-exefs.json. No mod toggles, launcher/game executables, save files or original ExeFS changed; no commit/push. Backed up this document under C:/PokiNative/backup/compass-research-20261111 before editing.


## Launcher banner alignment and input hints (2026-11-11)

- Home metadata now shares the bottom edge of Play/Open game folder at both normal and minimum window sizes. Compact labels and action widths keep all fields on one row in narrow windows.
- Violet's logo is right-aligned; only its background crop moves downward to show Miraidon's head. Scarlet retains its previous crop and left logo. Source image files are unchanged.
- A/B badges have a shaded face, upper highlight and drop shadow. Their glyphs use visible-ink bounds for centering; Back sits closer to B.
- An application message filter observes clicks and mouse-wheel scrolling in the launcher, hides pad hints without consuming mouse input, and lets subsequent pad input restore the contextual hint. Hover alone does not interrupt controller navigation. The filter is removed when the form closes.
- Backups preserve source/docs and replaced preview2 outputs under `C:\PokiNative\backup\launcher-polish-20261111`. No native game rebuild, commit or push.


## Launcher edition artwork and contextual controller hints (2026-11-11)

- Home now uses an edge-to-edge, square banner with the maintainer's supplied Scarlet/Violet backgrounds and transparent logos, following the automatic/manual launcher palette. Sidebar edition icons follow the same choice after a build; the neutral supplied image is also the executable icon.
- Removed the three redundant Home statistic cards and all Home shader counts. Banner chips show game version, DLC and the most recent matching launcher-start.log record, falling back to an explicitly labelled save timestamp. Team/profile/icon loading is unchanged.
- Sidebar A appears only on the controller-selected tab. Entering with A replaces it with B Back above Play; returning or switching tabs hides B. Removed persistent controller instruction text.
- Vertical pad movement prioritizes the nearest visual row, preventing wide checkboxes from being skipped in favour of distant narrow controls. Setup remains editable and Play still follows its selected target.
- Source/assets and changed preview2 publish outputs are backed up under `C:\PokiNative\backup\launcher-art-20261111-0917`, preserving repository-relative paths. Native game executable is not rebuilt. No commit or push.


The current state, the decisions that shaped it, and what comes next. Newest log entries on top.

The detailed German log up to 2026-11-08 (every test, A to BT, with its numbers) is in [progress-archive-de.md](progress-archive-de.md). Code comments that cite `docs/progress.md` with a date up to 2026-11-08 refer to that archive.

## Current milestone: M6, PC extras (M5 complete)

*Pokémon Violet* 4.0.0 runs from the title screen into the open world, with battles, picnics, fast travel, saving and loading. On the maintainer's PC (Ryzen 7 9800X3D, RTX 5080) it holds 56–60 FPS almost everywhere, towns included, with no tree flicker (test BT, 2026-11-08). The game's main menu has a PC Settings page; the older full settings menu on F1 is locked (`TOTK_MENU_LOCK=0` opens it). The PokiNative Launcher 0.3.2 builds the game from a player's own dumps without any setup ([launcher.md](launcher.md), German).

Scarlet and other game versions are untested.

## Defaults that matter

Runtime switches are environment variables `TOTK_<NAME>` or lines in `pokinative.ini`; `tools/run_with.py NAME=VALUE` sets them for one run. These defaults are the result of the frame rate and flicker work up to test BT:

| Switch | Default | What it does |
|---|---|---|
| `SUBMIT_SYNC` | 0 | Submits do not wait for the GPU (CPU and GPU overlap). |
| `SUBMIT_DEFER`, `SUBMIT_DEFER_US`, `DEFER_PRESENT` | 1, 6000, 1 | A recorded submission reaches the GPU when the next one begins, before a present/upload/wait, or after 6 ms: late CPU writes reach the VRAM mirrors first. |
| `HOT_REFRESH` | 0 | Hot chunks (memory the CPU writes late) are bound from imported guest memory, so the GPU reads them when it runs, as on the Switch. |
| `HOT_LATE_SUBS`, `RACE_SUBS` | 1, 1 | A chunk turns hot after one late write, or one write while the GPU ran a submission that read it from the mirror. Needed for split submissions without flicker. |
| `HOT_BIND_MAX`, `HOT_EXACT`, `HOT_COOL` | 512 KiB, 1, 300 | Only bindings up to 512 KiB read hot chunks from guest memory; index/indirect bindings use their real size; hot chunks cool after 300 quiet submissions. |
| `COMPUTE_VRAM` | 1 | A dispatch's storage blocks in guest memory are copied into a VRAM ring around the dispatch. |
| `VB_VRAM` | 4096 | For draws with at least 4096 vertex invocations, vertex streams up to 4 KiB in guest memory are copied into a VRAM ring right before the draw. |
| `XFB_MIRROR` | 1 | Transform feedback writes into the mirror (written back at the submission's end). |
| `SPLIT_DRAWS`, `SPLIT_US` | 64, 1000 | A submission goes to the GPU in parts, so the GPU starts while the replay still records. |
| `MIRROR_DEMOTE` | 1 | Pools the CPU writes while submissions are recorded give up their mirror. |

## What we learned (summary of the archive)

**Memory model.** The Switch has one memory for CPU and GPU; a discrete PC GPU has its own. CPU-visible pools are imported host memory with a VRAM mirror. The game writes some data late, even while the GPU already runs the work that reads it. Reading everything from imported memory is correct but slow (PCIe); reading stale mirrors makes trees flicker. The working combination: mirrors synced before each submit ("late sync"), deferred submits, and "hot" chunks that are read from imported memory once the game was seen writing them late or while the GPU ran.

**Frame rate: small data read very often over PCIe.** The cost of imported memory is not its bytes but how often the GPU reads it:
- *Snow and sandstorm:* the particle compute shader `1821327f` read and wrote six storage blocks in guest memory: 11 ms per frame, plus system-wide audio dropouts. In VRAM it takes 0.02 ms. Fixed by `COMPUTE_VRAM`.
- *Ground grass:* fragment shader `e963d67a`; every vertex of ~150,000 per frame read four stride-0 vertex streams of 16–192 bytes from guest memory: about 10 ms. Most of the cost was in the vertex stage, not the pixels (`SKIP_MODE=raster`). Fixed by `VB_VRAM`, which helped well beyond grass.

**Frame rate: towns.** In towns the GPU needed ~15 ms per frame but frames took ~24 ms. The game waits once per frame at `main+0xcd0eb0` (`nvnSyncWait`) for the previous frame, as on the Switch; here the GPU only started after the replay had recorded the whole submission. `SPLIT_DRAWS=64` starts the GPU earlier (towns went from 41–47 to 52–60 FPS); its old tree flicker disappears with `HOT_LATE_SUBS=1 RACE_SUBS=1`.

**What did not help.** `HOT_PASS` (copying the hot chunks a pass used last frame: the data moves every frame), `VS_VRAM` (vertex-stage uniform and storage buffers are not in guest memory), `MIRROR_DEMOTE=0` (fixed snow, but every other place lost frames), removing the submit deferral (no gain, short flicker), `HOT_REFRESH=1/2` (copies made too early: flicker).

**View distance.** The LOD table (`trinity_ModelLodSetting`, `MOD_FILES`) sets terrain and rock detail, not when objects appear. Trees and fences, Pokémon (the spawn table and the LOD table both limit them) and grass have limits of their own. Raising spawn distances made objects flicker or vanish. The Oodle data hook stays active for the whole session because the UI list waits for files that never load; it is a suspect for flicker after loading.

**PC Settings menu.** `game/ui_patch.txt` holds only sizes, hashes, offsets and PokiNative's own values and texts, the same for every Violet 4.0.0, so it ships as `tools/data/ui_patch_violet_4.0.0.txt`.

## Diagnostics

All off by default except the abort line.

| Tool | Shows |
|---|---|
| `TRACE=perf` | Frame times, render thread waits, mirror and hot chunk statistics, PCIe bindings by kind, and every 10 s the `nvnSyncWait` callers that blocked |
| `PASS_TIME=1/2/3` | GPU time by pass, fragment shader and compute shader; 2 adds a full barrier after each pass, 3 times every draw alone |
| `SKIP_FS=<id>` + F9 | Switches one shader's draws or dispatches off and on; describes its first draws (textures, buffers, where each lies, pipeline state) |
| `SKIP_MODE=raster` | With `SKIP_FS`: F9 keeps the vertex work and drops only the rasterization |
| `PCIE_RANK=1` | Every 600 frames, the shader pairs that read guest memory most often (vertex invocations × bindings) |
| `AUDIO_QUEUE_MAX_MS` | Caps the audio queue (diagnostic) |
| `guest abort in …` (always) | The SDK function, file and line before the game aborts |

## Launcher and build pipeline

- `launcher/` (C# WinForms, self-contained, one exe) carries the repository's files, the shader translator and hactool; `tools/make_launcher.py` builds it.
- `tools/setup_build.py` runs the steps of `docs/setup-windows.md` with Python's embeddable package and MSYS2's clang unpacked from pinned packages (`tools/toolchain_msys2.py`, `POKINATIVE_UCRT`). It runs only steps whose outputs are missing or whose inputs changed, which makes it the resume, Repair and Update path.
- Releases: tag `vX.Y.Z` with the asset `PokiNative-Launcher.exe`; raise `<Version>` in `launcher/PokiNativeLauncher.csproj` first. The Feedback tab opens `.github/ISSUE_TEMPLATE/feedback.yml` filled in; issues get the label `feedback`.

## Next steps

1. **Launcher review (2026-11-11).** Controller-sized controls and explicit focus, spatial navigation, atomic page changes and a cached Home banner are implemented locally. Test the revised launcher with a real controller, including tab changes and binding capture. Keep Home's team.json/catalog/icon interface intact.
2. **AMD temporal upscaling, then frame generation.** Reuse the existing tone-mapped scene/depth/camera-motion inputs and HUD separation from vk_taa.c. Start with an optional Vulkan FSR upscaler and an explicit fallback, then implement AMD's Vulkan frame-generation swapchain (separate from Streamline). The DLLs in AMD_NVIDIA_DLLs are DX12, not Vulkan. Reference: AMD's official FSR SDK and GPUOpen integration manuals; refs/PokeZ-ARecomp has FSR 2 source and a Vulkan FSR 3.1 upscaler adapter. Neither new path is implemented in PokiNative yet. Test on the maintainer's RDNA 2 iGPU; no performance promise for that small GPU. New paths stay off by default until tested.
3. **Complete mod support in separate stages.** First direct RomFS overlays and uncompressed replacements; then archive-table additions for new packed files (data.trpfd/trpfs). Code mods need version/build-ID checks, patched-code regeneration and/or lifting additional NSO modules with hook redirection. A Switch exefs plugin cannot simply execute as x86-64, and runtime instruction hooks must reach the lifted functions. Use a separate profile for Compass (it requires a new save); do not label the current partial support final.
4. **Stability.** Long sessions (hot chunks/PCIe), map-opening stutters and the roughly 70-second spike; collect complete community crash logs. A rare AbortImpl from main+0xb5d930 after fast travel remains unexplained.
5. **View distance** for grass, bushes and NPCs; **higher internal resolution**; Scarlet and other PCs remain to be tested.
6. Runtime leftovers: transform feedback pause/resume and DrawTransformFeedback, NVN functions as called, codec::HardwareOpusDecoder.

## Open questions

- Same names do not mean same structures: between SDK 13 and 20, struct layouts and revisions can change (for example `NpadFullKeyState`, the `AudioRendererParameter` revision). Every replacement function taken over must be checked against SDK 13.
- Spin-wait patches: TotK routes ~860 wait loops through `rt_spin_gate`. We have no patch file; asynchronous preemption (`TOTK_ASYNC_PREEMPT`, on) should catch hangs but may cost speed. Look here first for hangs at start.
- Internal names and environment variables are still called `TOTK_*`. Rename once the runtime has settled.
- `--seconds S` ends a run through TotK's world clock; with `rt_game_version = 0` it is unclear whether that runs. Timed runs with `--shot` need an end condition of their own (a frame count).
- `--probe-shader` needs a shader census (TotK's `tools/shader_census.py`, not taken over); only worth it once we know where Violet keeps its shader packs (likely in `data.trpfs`).
- Are `nn::movie` functions called at all? The videos are Bink 2 (`.bk2`), decoded by the game's own code, so TotK's `ov_movie.c` (VP9) is probably not needed.

## Log

### 2026-11-11: use preview2 directly, remove the workspace restrictions
- Maintainer request: work in the repo, put all launcher UI/controller/banner changes in `launcher/bin/preview2`, back up only replaced/changed files, keep every Setup path and Build/Repair/Update available; other setup/mod management is manual. The separate preview/workspace approach below is superseded.
- Removed the global workspace override, command/sidecar mode, disabled Setup grid, read-only target, Build/Repair/update guards and suppression of saved launcher preferences. Preview2 finds its source-checkout ancestor only to choose the initial Target folder. Builder.Root follows the editable target (source root directly, regular installation target + PokiNative), so all tabs and Play use the selected build. Local source builds do not auto-rebuild on startup; the buttons remain available for manual use.
- Kept spatial controller navigation, binding capture handling, focus/hit areas, banner bitmap/clip fix, atomic page changes, responsive team cards, edition metadata fallback, DLC-folder detection and existing game/runtime changes. No mod lists copied or toggles changed. Validation: isolated Release build (0 warnings/errors) and 37 synthetic UI/path checks passed, including editable Setup fields, Build/Repair/Update availability, selecting source and installed targets, team/save path changes and embedded build payload. Neither game executable is rebuilt or replaced. No commit or push.

### 2026-11-11: preview started the older installation instead of the workspace
- The maintainer confirmed that startup works again, but DLC and Quit in F1 were absent. Their working development launcher is `repo/launcher/bin/preview2/`. File times confirm two different game builds: `repo/build/game/pokinative.exe` 2026-11-11 06:37, installed `PokiNativeTEST/PokiNative/build/game/pokinative.exe` 2026-11-10 21:39. The workspace's existing log reports one add-on content and mounts aoc1. The preview inherited the installed target from launcher.json, which explained the missing local changes. The Compass/Lua failure observed in the older installation remains a separate diagnostic; it did not prove the preview was launching the intended build.
- Explicit development selection: `--workspace=<root>` or private `pokinative-workspace.txt` next to the launcher; a launcher inside a source checkout also finds its repository ancestor. Invalid explicit workspaces fail visibly instead of falling back. All game paths (Play, working directory, settings, team/icons, saves and mods) resolve from that root. Home shows Workspace and the game executable's build time; DLC is detected from the extracted add-on folders, not from a saved Setup input path. Normal installed-launcher behaviour is unchanged outside workspace mode.
- Workspace mode does not read/write installed launcher preferences, auto-rebuild via the release payload, or allow Build/Repair/release installation to overwrite local source. Use repository build tools for local game changes. Play logs its exact executable/working directory next to the launcher in launcher-start.log. The maintainer's original preview2 files and both game executables are left intact. The new preview's sidecar points explicitly to C:/PokiNative/repo. Workspace edition detection falls back to the extraction report's application ID when setup_info.json is absent (manual build). Isolated Release build and 37 synthetic UI/path checks passed, including stale-target override, preview2 ancestry, working directory, settings/save roots, DLC detection, invalid-path rejection and payload-write guards. No game launch was used as proof of these path checks. No commit or push.

### 2026-11-11: black screen after Play, partial Compass mod active
- The maintainer reported a persistent black screen after Play with the launcher preview. The installed game's log (`PokiNativeTEST/PokiNative/build/game/logs/pokinative.log`, 08:12 run) shows 1469 file replacements; Compass replaces main.blua and main_dynamic.blua, the second main-script call returns Lua runtime error 2, and rendering stays at the startup passes (14 draws per frame, no scene). mods.json enables Compass alongside Improved Dynamic LODs and PokePopulation; Compass still lacks its 552 added files, 16 uncompressed replacements and exefs code. This is strong evidence of the known incomplete Compass path, not a new renderer change (the preview changed only launcher UI/docs; Play's process start is unchanged).
- Recovery: backed up mods.json, mod_files.txt, pokinative.ini and the failing log under `C:/PokiNative/backup/blackscreen-20261111-081551/` before changing anything. Disabled only PokeCompass_Violet_Standalone and regenerated mod_files.txt from the other two mods: 3 replacement files, no script replacements. Graphics settings and real saves were not changed; mod_files remains enabled for the two supported mods. Restart from Play is needed to apply the list.
- An isolated startup attempt with a separate profile produced only the first four Streamline startup lines and exited before the Lua check; it does not establish whether recovery fixes the maintainer's desktop run. The maintainer must confirm the next launch. Do not claim a verified game-start fix from the configuration check alone. No commit or push.

### 2026-11-11: DLC accepted, launcher/controller review, next feature stages
- The maintainer confirmed that the DLC switch works and asked to make it standard. It already defaults to on (`fs_host.c dlc_on`, `rt_knob("DLC", "1")`); the normal `dlc` build step extracts the player's add-on content, and nn::aoc reports/mounts it. Keep `TOTK_DLC=0` as a diagnostic opt-out. No additional unlock patch is needed; only supplied DLC is reported.
- Launcher visual revision: 1260x840 initial window, responsive sidebar spacing down to the 1000x680 minimum, larger buttons/dropdown rows/checkbox hit areas and switches, explicit cyan focus, subtle card borders and edition gradients. Home distributes up to six team cards across one row. Its team.json fields, national-species/form catalog lookup, icon fallback and save watcher are unchanged. Replaced team/icon/chip controls are disposed on refresh.
- Tab glitch: hide outgoing pages before showing the incoming one, suspend content painting through layout/refresh and redraw all descendants once. Hero caches a bitmap by size/palette; child buttons/chips copy their own part without replacing the graphics clip. Revisiting the selected tab preserves pending edits instead of reloading them on controller A.
- Controller: spatial arrows follow the visible arrangement; up/down change rows; left/right change dropdowns/sliders/switches or move between neighbouring buttons. A enters/activates, B closes a dropdown or returns to the sidebar, LB/RB change tabs, X opens binding context options, Start plays. Disabled/read-only controls are skipped, focus scrolls into view, and a tab remembers its last control. Binding capture owns the pad while waiting (navigation must not consume B/Start/directions); returning from focus loss/reconnect first needs a neutral pad.
- Local checks: isolated .NET Release build and synthetic WinForms review (no game launched or real save modified), team JSON/catalog/icon/shiny handling, six-card widths at 1260/1000, 24 Setup/Home transitions, clip preservation and controller action handlers. Real-controller feel and absence of a transient glitch on the maintainer's desktop still need confirmation. FSR/frame-generation and broader mod formats are follow-ups, not implemented by this launcher revision. No commit, push or release.

### 2026-11-08: launcher 0.2.0
- Released PokiNative Launcher 0.2.0: NVIDIA DLAA, DLSS upscaling to the window or 4K, DLSS Frame Generation 2x-4x, the Controls tab (keys, controller buttons, sticks), rounded dropdowns and dark scrollbars, the game's DLC button back with F1 / Esc opening the Controls page. The first release whose Update tab can be tested from an older launcher (0.1.0 → 0.2.0).

### 2026-11-08: the scene camera for a temporal anti-aliasing (tests BU, BV)
- ZA Recomp (Pokémon Legends: Z-A, MIT, github.com/Hexveil404/PokeZ-ARecomp, read in `refs/`) runs NVIDIA DLAA and AMD FSR 2/3 on a recompiled Game Freak game: it jitters the scene passes' viewport, makes camera motion vectors from the depth with this and last frame's view-projection (vertex uniform block c5 of the G-buffer draws), replaces the game's final copy of its tone-mapped image with the resolve, and loads NGX at run time from the driver (`nvngx_dlss.dll` supplied by the player). Its other quality extras: GTAO, higher shadow map resolution, 16x anisotropic filtering, water reflections. Its frame rate comes mainly from a device-local cache of all vertex/index ranges refreshed from `GetWriteWatch` pages at each submission, with GPU-written pages tracked per 64-byte line and cached again after 120 frames.
- `TOTK_CAM_PROBE=1` (diagnostic, off): per draw with depth, the perspective matrices in the vertex shader's uniform blocks, every 600 frames in the log.
- Result (BV): Violet draws a G-buffer too (4 colour targets, 1920×1080). The camera's view-projection is **c5 (NVN uniform slot 2) +0, stored as columns**: 1 distinct per frame, changes in every frame while the camera moves and in none while it stands, fov 46°, aspect 1.778. c5 +0x180 behaves the same (a copy or last frame's: not yet told apart), +0x80 is the projection alone (constant), +0x140 its inverse. c10 (slot 7) holds per-object matrices (260+ per frame), as in Z-A. The shadow passes (1024×1024) use other c5 offsets.
- BW: c5 +0x180 is neither this frame's +0 nor last frame's (in every frame the camera moved): the last frame's camera has to be kept by us. The presented image (1920×1080, `R8G8B8A8_UNORM`) is filled by one draw (fragment shader `77a9f872`) from a 1920×1080 `R8G8B8A8_SRGB` image, into which the HUD is drawn last (a 20×20 BC4 icon, a 2048×2048 R8 font atlas). What fills that image first is the next question (BX: the probe now lists every run into each image, from the first).
- BX, the end of Violet's frame (Vulkan formats: 122 `B10G11R11_UFLOAT`, 130 `D32_SFLOAT_S8_UINT`, 64 `A2B10G10R10_UNORM`, 43 `R8G8B8A8_SRGB`, 37 `R8G8B8A8_UNORM`):
  1. `4042fad2` (one full-screen draw, 5 textures) writes a 1920×1080 HDR image (122) from the scene depth (130), a 1920×1080 HDR image and two 480×270 HDR images: a post pass that reads depth (fog / depth of field / bloom composite); some frames `48ffa881` adds a 960×540 HDR image into it.
  2. `333e928a` (one draw) tone-maps that HDR image with a 32×32 LUT (64) into the 1920×1080 sRGB image: the first run into it.
  3. The HUD is drawn over it (`0caa4920`, `efcb19c8`, `6db4269e`, `7e8532e8`: BC textures up to 700×700).
  4. `77a9f872` copies it into the presented image.
  No separate anti-aliasing pass shows between them, and the projection at c5 +0x80 never changes, so the game has no temporal anti-aliasing of its own.
- Where a DLAA / FSR 2 resolve fits: right after `333e928a` and before the first HUD draw, on the tone-mapped sRGB image (as ZA Recomp resolves Z-A's tone-mapped picture), with the depth `4042fad2` samples and motion vectors from c5 +0 of this frame and the last.
- DLAA step 1: `runtime/vk_dlaa.c` (adapted from ZA Recomp) loads NGX from the driver when `TOTK_DLAA=1` (default off), adds the extensions it asks for at instance and device creation, and shuts it down before `vkDestroyDevice` (without that, the driver faulted in `nvcuda64.dll` at exit). `pokinative.exe --probe-vkmem` with `TOTK_DLAA=1` on the RTX 5080 with `nvngx_dlss.dll` 310.9.1 next to the exe: "NGX up; DLSS available", exit 0. Not yet called for frames. Of the files the maintainer collected (`C:\PokiNative\AMD_NVIDIA_DLLs`, all validly signed): `nvngx_dlss.dll` is the one needed; `nvngx_dlssg.dll` and `sl.*` (Streamline 2.14: frame generation, Reflex) would need Streamline's interposer; `nvngx_dlssd.dll` (ray reconstruction) needs ray-traced inputs; the AMD files are DirectX 12 builds (FSR on Vulkan needs `amd_fidelityfx_vk.dll` or FSR 2 from source).
- DLAA step 2, **works (test BY)**: `runtime/vk_taa.c` with `TOTK_DLAA=1`. The scene passes (viewports of passes with the 1920×1080 scene depth) are jittered (Halton 2, 3, 8 frames) once a resolve has run; right after the tone mapping draw `333e928a` (`TOTK_DLAA_AT`) the sRGB image is copied to RGBA8, `shaders/taa_mv.comp` makes the camera's motion vectors from the depth (last frame's view-projection × this frame's inverse; NDC +y at row 0), DLSS resolves, and the result is copied back before the HUD is drawn. Violet's depth is reversed (clip depth 0.32 at 1 unit, 0.0003 at 1000; found from c5 +0x80 at run time). The maintainer saw smoother edges (stairs, trees) at 60 FPS; GPU busy per frame 5.3 → 6.4 ms. Switches for checks: `TOTK_DLAA_JX` / `_JY` (jitter sign), `TOTK_DLAA_JITTER_BIAS`, `TOTK_DLAA_DEPTH_INV`, `TOTK_DLAA_PRESET` (default 11, K). Building shaders needs MSYS2's `mingw-w64-ucrt-x86_64-shaderc` (installed 2026-11-08).
- Open for DLAA: moving characters and effects get the camera's motion only (ZA Recomp redraws skinned characters into the motion vectors for that); a setting in the launcher and the PC Settings page; the launcher has to bring or ask for `nvngx_dlss.dll`; AMD and Intel GPUs could get FSR 2 (MIT source) on the same inputs.
- DLAA setting: `dlaa = 0|1` in `[display]` of `pokinative.ini` (`runtime/cfg.c`, restart). The launcher's Settings page has "Anti-aliasing" (Game's own / NVIDIA DLAA) and "Add nvngx_dlss.dll", which copies the player's own copy next to `pokinative.exe` after checking the certificate name and file description. The in-game PC Settings page has no row for it: no checked free labels are left in the message file `option` (archive 2026-11-04); a row would need labels of another message file and a redirect in `fC8CEF9EF`.
- DLSS upscaling, **works (tests BZ-CB)**: `dlss_out = game|window|<w>x<h>` (`TOTK_DLSS_OUT`, live). DLSS resolves the 1080p scene to that size; the picture is scaled down into the game's image (so the HUD and the rest of the frame go on at 1080p) and kept. At the present, `shaders/taa_compose.comp` builds the shown picture at the output size: DLSS's picture where the game's image still equals the scaled-down copy, the presented image (bilinear) within one game pixel of anything the HUD drew. Found on the way: the last draw (`77a9f872`) reads the game's image sRGB-decoded (shown against it decoded: 0.7/1000 difference, as is: 160-220/1000), so DLSS's picture is decoded too (`TOTK_DLSS_CONVERT`, default 1); comparing against the presented image instead of the game's image marked everything as HUD (BZ). About 3% of the picture is HUD in the field. `TOTK_DLSS_DEBUG=1` tints the HUD part red. The maintainer: 1440p and 4K both "look fantastic"; slight smearing (ghosting) remains. The launcher has "DLSS output".
- Ghosting (test CC): trails behind what moves on its own (idle arms, freckles, leaves in front of the camera), which our camera-only motion vectors do not cover. Jitter flipped on both axes removed the trails but made the character tremble (history barely used: the default sign is right); Y alone: unchanged; preset E (CNN) instead of K (transformer): no trails, "everything looks good". Default preset now E (`dlaa_preset`, launcher "DLSS model"). Per-object motion vectors (ZA Recomp's objmv) would let K be used without trails.
- Frame generation, checked (no code yet): the maintainer's Streamline 2.14 files support it on Vulkan (`sl.interposer.dll` exports 229 `vk*` hooks and `slSetVulkanInfo`; `nvngx_dlssg.dll` has `NVSDK_NGX_VULKAN_*`). DLSS-G needs depth, motion vectors and a HUD-less colour image at present time (all available here), ideally UI colour and alpha, Reflex markers (FG depends on them), and the swapchain going through Streamline (its interposer as the Vulkan loader, or manual hooking of swapchain creation and present plus `slSetVulkanInfo` with the queues it asks for); the swapchain is recreated whenever FG turns on or off. Alternative for every GPU: AMD FSR 3.1 frame generation on Vulkan (`amd_fidelityfx_vk.dll` from the FidelityFX SDK; not among the collected files, which are DirectX 12 builds).
- Frame generation stage 1 (`runtime/vk_slfg.cpp`, `TOTK_FRAMEGEN=1`, Streamline headers in `runtime/third_party/streamline/`): Streamline is loaded at run time in manual hooking mode (no over-the-air downloads); PokiNative creates instance and device itself with the extensions and extra queues `slGetFeatureRequirements` lists and calls `slSetVulkanInfo`; surface, swapchain, acquire, present and `vkDeviceWaitIdle` go through Streamline's proxies. Streamline's own `vkCreateInstance`/`vkCreateDevice` proxies crashed in `sl.common.dll` (a call through a null pointer while its plugins initialised, even with no feature loaded); the Windows crash note now lists the stack words that point into modules when the fault address is 0. `sl.common.dll` is mandatory besides `sl.interposer.dll`. On the maintainer's PC (`pokinative.exe --probe-vkmem`, RTX 5080, driver 621.12): Reflex supported, DLSS-G **not**: "requires GPU hardware scheduling to be enabled in the OS" (HAGS was off, `HwSchMode = 1`).
- Frame generation stage 1, working (2026-11-08, after the maintainer turned HAGS on and restarted): DLSS-G "supported (ok)", multi-frame up to 5 generated frames. Three faults found with `pokinative.exe --probe-window` (no game data needed): (1) the manual hooking path's own instance/device proxies (above); (2) OBS Studio's implicit Vulkan layers (`VK_LAYER_OBS_HOOK`, `VK_LAYER_WEOBS_HOOK`) faulted in the driver under DLSS-G's swapchain: `DISABLE_VULKAN_OBS_CAPTURE=1` is set for PokiNative's process when frame generation is on (`TOTK_FRAMEGEN_OBS=1` keeps them); (3) `gfx_present.c` fetched the swapchain images in one call with room for 8: DLSS-G cloned 8 fake buffers for a 6-image swapchain and the driver faulted on the missing two; now count first, then exactly that many. Default integration is now the interposer mode (`TOTK_FRAMEGEN_MODE=interposer`): pokinative.exe's 152 `vulkan-1.dll` imports are pointed at `sl.interposer.dll` at start (Streamline's standard integration without relinking); `manual` keeps the manual hooking path (own device with Streamline's extensions, queues incl. the native optical flow queue, `slSetVulkanInfo`). Diagnostics: `TOTK_FRAMEGEN_VERBOSE=1` (Streamline's verbose log), `TOTK_FAULT_STACK=1` (module stack words for every foreign fault). `--probe-window` fails by one step in one pixel with or without Streamline (the maintainer's `pokinative.ini` picture settings; not looked into).
- Frame generation stage 2 (test CE, `FRAMEGEN=2` with `DLSS_OUT=window`): DLSS-G on, the first frame tagged (depth and motion vectors 1920×1080, HUD-less picture at the window's 2526×1421, near 0.32, far 6000, fov 46°). Each present tags the depth, the motion vectors and the HUD-less picture (a second output of `taa_compose.comp`) as `eOnlyValidNow` in the present's command buffer, sets the constants (Violet's column-major matrices read as rows are Streamline's row-major ones) and Reflex's PCL markers (all four up to the render submission at the present, the present markers around `vkQueuePresentKHR`). Found: frames without a scene (loading screens, menus) had no markers, and DLSS-G stopped with `eDLSSGStatusFailReflexNotDetectedAtRuntime`; now every present gets its markers and DLSS-G is switched off while frames come without the scene. PokiNative's overlay counts the game's own frames, not the generated ones. Open: a warning that no backbuffer extent was tagged (optional); the generated frame count in the overlay (`slDLSSGGetState`).
- **Frame generation works (test CG):** with `FRAMEGEN=4` the log shows 240 frames shown per second for 60 rendered (4.00 each, DLSS-G status 0), 195 for 49 in a dip; 2× and 3× work too; controls unchanged. The maintainer: 40 FPS now look smooth. The overlay's Presentation row shows "FG <n> FPS". Not yet in the launcher or `pokinative.ini` as a setting; it needs `dlss_out = window`, V-Sync off, HAGS on, `nvngx_dlssg.dll` and the `sl.*` DLLs (incl. `sl.common.dll`) next to `pokinative.exe`.
- Frame generation as a setting: `framegen = 0|1|2|3|4` in `[display]` of `pokinative.ini` (restart); with 2..4 DLSS's output follows the window whatever `dlss_out` says. The launcher's Settings page has "Frame generation" (Off/2x/3x/4x; choosing it sets Anti-aliasing to DLAA and DLSS output to the window), "Add Streamline files" (copies `sl.interposer`, `sl.common`, `sl.dlss_g`, `sl.reflex`, `sl.pcl` and `nvngx_dlssg` from a folder the player chooses, NVIDIA's certificate name checked) and a note naming missing files and whether HAGS is on.
- Launcher and menu rework (2026-11-08, the maintainer's list): the launcher's pages scroll; Upscaling offers AMD FSR 1, bilinear, NVIDIA DLSS to the window and DLSS 4K (the "DLSS output" row is gone; `dlss_out` is written from it); Sharpness shows only with FSR, the DLSS model only with DLAA/DLSS; the feedback link stays under 2000 characters (Windows' shell opened nothing for longer ones; the report goes to the clipboard) and a failed open is caught; a new **Controls** tab writes `[input]` (`pad_layout`, `stick_deadzone`, `mouse_sens`, `rumble_strength`, `rumble_triggers`, `motion`, and `bind_<action> = key:<name>, pad:default` for all 24 actions). In the game: the overlay's Scaling row names DLSS and its sizes or adds DLAA; the **PC settings page is off by default** (`TOTK_UI_PATCH` unset: the game's DLC button is back; `UI_PATCH=1` keeps the page), and F1 / Esc open PokiNative's Controls page (`TOTK_MENU_LOCK=0`: the whole old menu).
- Shader pre-build (asked by the maintainer): today shaders and pipelines met in play are recorded and built at each start (2120 pipelines in ~6 s); other games build all of them once after installing. That needs Violet's shader packs found in the RomFS (the open question below) and a translator run over all of them on the player's PC.
  - What a translation needs: the program (control section, code, c1) **and the answers** (texture/image types of the slots it reads, VS attribute types, FS output types), known only at draw time; the input id hashes both. The runtime already has the TotK machinery: `shader-programs.bin` / `shader-answers.bin` / `pipeline-keys.bin` recorded in play, `--prepare-shaders` from `seed-programs.bin` + `seed-answers.bin`, the cache pack. Missing: the programs from the player's own files (they cannot ship).
  - `tools/shader_where.py` (report: counts and names only) searched the 3394 recorded programs (14.3 MiB of code; only 1383 distinct code middles: many programs share their code) in the unpacked RomFS: **0 found**. Violet's shader code is inside Oodle-packed files of `data.trpfs`. The pack types hint little: one `.bnsh` pack (1.3 MiB) and one `.trsha` pack (3.7 MiB).
  - A free Oodle decoder (ooz, in ZA Recomp) is GPLv3: not usable here. The way left: the game's own `OodleLZ_Decompress` (`main+0xcc8750`, already hooked by `data_watch.c`), called by the runtime for every Oodle-packed file in a census mode, to find which packed files hold shader programs and then their container format.
  - **Census (test CH, `runtime/shader_census.c`, `SHADER_CENSUS=1`):** all 23589 packs of `data.trpfs`, 378977 Oodle decodes (31.8 GiB unpacked) with the game's decoder, none failed, 58 s. **3379 of 3394 recorded programs found** (stage 0: 1689/1691, 4: 1645/1658, 5: 45/45) in 769 packed files, all Oodle-packed. Of the 200 holders listed, 186 begin with `VFXB` (effect binaries, `.ptcl` / `.trsot` packs, up to 209 programs each) and 14 with `SARC` (UI layouts, `applidata*`). The report lists only the first 200 holders, so the containers of the other 569 (likely the model / material shaders, `.bnsh` / `.trsha`) are not yet known.
  - **Container probe (test CI):** every one of the 769 holders has its code inside a **BNSH**: 71 standalone BNSH files (`.trsha` packs 70 files / 361 programs, `system_resource/gfx2/shader/NX64/env_titan/material/standard.bnsh` 168 programs in 12 MiB), 684 VFXB effect files (`.ptcl` 301, `.trsot` 339, `.trskl` 21, `.tracp` 21, …; 2775 programs; a BNSH embedded after the texture block BNTX) and 14 UI SARCs (entry `bgsh/__ArchiveShader.bnsh`, 75 programs). Not found: 15 small programs (13 fragment, 2 vertex, 256..1792 bytes). So one extractor, a BNSH reader applied to standalone files, SARC entries and BNSHs inside VFXB, covers all of it.
  - **BNSH layout (test CJ):** BNSH starts with the NintendoWare file header ("BNSH", 0, version 0x2010c, BOM 0xFEFF with alignment 2^12, name offset, first block 0x60, relocation table offset, file size at +0x1C). A shader info holds **u64 control offset, u64 code offset, u32 code length** (offsets from the BNSH's start; the length equals control+0x704); code 0x100-aligned, controls 8-aligned; several infos can share one code with different controls.
  - **Extractor, dry run (test CK, same command):** the census now walks every BNSH in every unpacked file for such triples, takes the stage from the Maxwell SPH after the code's first 0x30 bytes (else compute), and writes each distinct program (code hash as `gfx_shader_code_hash`, exported from `gfx_shader.c`) to `bnsh-programs.bin` next to `pokinative.exe` in `shader-programs.bin` form; the report checks the result against the recorded programs (exact reproductions and stage mismatches).
  - **Extraction works (test CK):** 10472 BNSH, 112127 shader infos, **36043 distinct programs** (vertex 17853, fragment 17949, compute 241; no tessellation or geometry), 243.5 MiB; **3376 of the 3394 recorded programs reproduced exactly**, the stage guess never wrong (vertex 1684, fragment 1647, compute 45). 37 s of extra work in the 1-minute census.
  - **Answers:** the use masks of all 3401 recorded variants (`.use` files of `build/game/shader-cache`) have **no texture or image slots**: Violet's shaders never ask for texture types. So default answers (float attributes, float outputs, compute local size from control+0x748) reproduce 3385 of the 3401 play variants (7 vertex shaders read integer attributes, 2 fragment shaders write integer targets, 7 compute records carry a shared memory size).
  - **Seed (test CL):** the census now writes `seed-programs.bin` and `seed-answers.bin` (default answers; priority 0 for programs play recorded, 2 for the rest) next to `pokinative.exe`; `pokinative.exe --prepare-shaders` translates them and builds the stage libraries into the driver's cache (vk_pipeline.c lb_warm_prepared) and now also logs how many play-recorded variants the prepared ones cover. Next: measure the preparation's time and the stutter in play; then the launcher's "prepare shaders" step after the build (census + prepare).
  - **Preparation run (test CL):** `--prepare-shaders` translated 32530 programs in 271 s (the rest cached); 146 failed, all of them candidates the stage guess called compute (241 found, 95 good): probably no shaders at all, to be filtered out. 35897 variants prepared; they cover **3367 of the 3401 variants play recorded** (the 18 programs not extracted plus the 16 with other answers). The driver-cache step then ended without a message at about 32000 of 35897; `--warm-shaders` (6 s with a warm cache) ends the same way with exit code 0xc0000374 (heap corruption).
  - **Cause found:** variant 33238 of `shader-prepared.bin` alone (fragment shader, input id 7134bd07…, priority 2: never met in play) crashes inside `lib_create` (the NVIDIA 621.12 driver building its fragment library); its SPIR-V passes `spirv-val`; its neighbours, also with storage image writes and depth replacing, build fine. Crash hunt knobs: `TOTK_LIB_WARM_TRACE=1` (one thread, each variant and library build named on stderr), `TOTK_LIB_WARM_FROM` / `TOTK_LIB_WARM_COUNT` (a slice of the list).
  - **Next:** a crash guard for the preparation: each worker writes the variant it builds into `shader-warm-inflight.bin`; after a crash the process restarts, a single variant left there goes to `shader-warm-skip.bin` (builds at its first draw if ever needed), several suspects are built first one at a time. A draft is in the session scratchpad (`warm_resilient.py`, not applied; its list-compaction step must be rewritten). Also: filter the false compute candidates in the census, then the launcher step (census + prepare after the build), then measure stutter in play.
  - **Crash guard (done, 2026-11-09):** each preparation worker writes the variant it builds into `shader-warm-inflight.bin`; `--prepare-shaders` / `--warm-shaders` run their work in a child process (`plat_spawn_self`, at most 20 restarts) and start it again after a crash: one variant left in flight goes to `shader-warm-skip.bin`, several are built first one at a time. Measured: crash with 8 in flight, crash on the single suspect, third run sets 7134bd07… aside and finishes all 35896 others in 9.6 s.
  - The census leaves out header-less candidates without a sane compute local size (236; the 146 failed translations of test CL had sizes like 37054 x 0 x 36): 35897 programs, compute 95. It also runs without `shader-programs.bin` (a fresh install: extraction only).
  - **Build step `shaders`** (tools/setup_build.py, after the self-test; the launcher shows "Preparing all shaders"): the census (`TOTK_SHADER_CENSUS=1`), then `pokinative.exe --prepare-shaders`; runs again after every rebuild of pokinative.exe and when `shader-prepared.bin` is missing; a failure is logged and the build goes on. Measured on the maintainer's PC with warm caches: 72 s; a first run about 6 minutes (census 1, translation 4.5, driver cache 1).
  - **Community reports (2026-11-09):**
    - Self-test exit code 0xc000001d (illegal instruction) on a player's PC: the build used `-march=x86-64-v3` (AVX2, FMA, BMI2) and the CPU lacks it. `tools/cpu_march.py` now asks clang for the host CPU (`-march=native` macros) and builds for `x86-64-v2` when AVX2/FMA/BMI2 are missing (FMADD then goes through the C library's software `fma`); `POKINATIVE_MARCH` forces a level; release builds (`--sysroot`) keep v3; the self-test checks the level the build used. Not yet tested on such a CPU.
    - A crash right after the character creation, which players work around with `TOTK_SUBMIT_DEFER=0`: no log yet. The launcher's Settings get "Compatibility mode" (`submit_defer = 0` in `[compatibility]`). Needed: a whole `pokinative.log` of such a crash.
    - A crash after the language selection: only the log's last lines (transform feedback, compute storage copied to VRAM, a VRAM headroom block), no fault note. Needed: the whole log, the GPU and its driver.
    - A base game as `.nsp` fails in the fonts step (no shared fonts in an eShop image): the README says so in its requirements and troubleshooting.
  - Launcher: the dropdown's closed face is painted in WM_PAINT alone, buffered (the native square face showed through on hover).
  - README rewritten (requirements with tested / community / unsupported, platforms, status M6, features, troubleshooting); roadmap: M5 done, M6 in progress with its parts.
  - **Launcher redesign (2026-11-09, not released):** edition palettes (`Theme.Palette`: Violet night indigo with violet and neon cyan, Scarlet wine with scarlet and amber, neutral before a build; `Theme.SetPalette` maps every control's colours); a **Home** page (a scene painted from shapes and gradients per edition, no game art: Violet a ringed moon, circuit lines and a neon horizon grid, Scarlet a low sun with rays and mountain ridges; chips for version/DLC, prepared shaders and the last save; Play and Open game folder; three stat cards); a **Saves** page (`launcher/SavesPage.cs`: export the committed save `build/profile/save/<uid>` as a .zip, import a .zip with `main` at its top, restore one of `save-backup/*`; import and restore first move the current save and any finished commit `save-tx/ready-*` into `save-backup/<time>-launcher`; both refuse while `pokinative` runs); nav glyphs for every page; pages open at their top. Hidden switches for design checks: `--shot=<png>` (the window drawn into a picture), `--colour=violet|scarlet`.
  - **The current team on Home:** the save file is encrypted with a static pad from the game (SwishCrypto), which cannot ship. Instead `runtime/team.c` reads the party from the game's memory when the game commits its save (`team_on_save` from `fs_host.c save_commit`): a background thread scans the heap and alias region for PK9 records (the published format: LCRNG seeded by the EC, blocks shuffled by (EC >> 13) % 24, a u16 checksum over 0x08..0x148, no key needed), takes the longest run of at most six with party stats (level 1-100, current HP <= max) and writes `<profile>/team.json` (species as stored, form, level, shiny, nickname); later saves read the remembered place first. `TOTK_TEAM=0` turns it off, `TOTK_TEAM_PROBE=1` logs every run found. The launcher's Home shows the team as cards (a monogram in the edition's gradient, name, level, a star when shiny).
    - Test CM: the scan never started (`plat_cas32` takes (p, new, expected) and returns the old value; the check was inverted). Test CN, fixed: 2.55 GiB of committed heap scanned in 0.4 s (`plat_mem_next_readable` walks committed regions only; a one-word prefilter decrypts block A's species alone), **68 checksummed records** found: runs at stride 0x150 without party stats (stored copies, boxes) and four single records with party stats at scattered addresses (levels 55, 100, 14, 20). The party is no array of records; next probe (test CO): arrays of pointers to those records, and each party-like record's species and level, to match against the maintainer's team. Test CP (the maintainer's team: Azumarill 100, Lechonk 14, Jigglypuff 15, Hoppip 16, Meowscarada 100, Bounsweet 16, with their current HP): Lechonk, Hoppip and Meowscarada matched by species (national numbers: 915, 187, 908), current HP (0x8A) and name length, in one block at stride 0x150 (slots 2, 4, 5 of the party; no party stats: stored records). The three others did not decrypt: the game holds some records decrypted for the moment, so the scan now also accepts records whose checksum holds as they are (test CQ). The level is not in a stored record; it follows from the EXP (0x10) and the species' growth curve (checked: 3333 EXP medium-fast = 14, 2947 medium-slow = 16, 1059860 medium-slow = 100), so the growth curves are needed (from the player's own personal table, not shipped). Tests CR-CT: the three other slots hold valid encrypted records too; the block order index is `((EC >> 13) & 31) % 24` (the code had `(EC >> 13) % 24`, right only by chance for the first three). The party is now taken as a run of up to six records at stride 0x150 (`SLOT`) that look like a player's Pokémon (species 1-1025, EXP up to 1,640,000, HP below 1000, a name); the records the game holds plain were noise and are no longer accepted. Levels: the shader census looks for the personal table among the unpacked files (a FlatBuffer vector of 900-4000 tables; a u16 field the species, a u8 field grouping 16 well-known species by their curves) and writes `growth.bin` (one curve per species) next to `pokinative.exe`; `team.c` computes the level from the EXP with the six published curves. team.json gains `exp` and `hp`; the launcher hides the level when it is 0. **Test CU: works.** The census found the personal table (1424 entries, species field 0, curve field 10; 1026 species) and the scan the party (6 at stride 0x150, 0.4 s): Azumarill 100, Lechonk 14, Jigglypuff 15, Hoppip 16, Meowscarada 100, Bounsweet 16, all as in the game. Released with launcher 0.3.0. After the release the maintainer's Home page showed six wild Pokémon (an Arrokuda and five Hoppip, lv. 6-8, an outbreak) instead of the team: the game keeps the wild Pokémon around the player in the same form and stride. A team member now also needs an original trainer's name (0xF8, UTF-16); the probe logs its length and the TID. Test CV: works. Of the records logged, 53 had no original trainer (wild ones and others), the team's six all one (6 characters, one TID), and the scan took the team: Azumarill 100, Lechonk 14, Jigglypuff 15, Hoppip 16, Meowscarada 100, Bounsweet 16.
  - Launcher: the Home banners for Violet and Scarlet are pictures the maintainer drew in Paint Tool SAI in the editions' colours (`launcher/assets/banner-*.jpg`, embedded; no game art); the painted scenes stay as the fallback and for the neutral palette. The sidebar mark is drawn (`LogoMark`): a rounded square in the chosen edition's accent only, with a white K.
  - **GitHub issues (2026-11-10):** #12 black shadows on AMD RDNA 2 (RX 6750 XT, RX 6900 XT; driver 26.10.1 "shader compiler" branch); #17/#18 device lost on AMD during the character creation (#18: RX 7900 XTX, RDNA 3, LLPC; GPL was on there, `TOTK_GPL=0` ran 4-18 times longer; both runs end with "occlusion query slot … not available after its fence" and the breadcrumb in the submission right after a transform-feedback layout 2, the character's GPU skinning); #13/#22/#14 crashes around the character creation on NVIDIA (no full log yet); #20 the toolchain download fails with CERTIFICATE_VERIFY_FAILED behind HTTPS-scanning antivirus; #15 single-digit FPS on a CPU without AVX2 (the x86-64-v2 build works); #16 stutters.
    - GPL is now off by default on every AMD driver (was: RDNA 1/2 only).
    - Black shadows: the maintainer's Ryzen 9800X3D has an RDNA 2 iGPU (`TOTK_GPU_INDEX=1`) to reproduce it; first suspect the gather coordinate bias that only non-NVIDIA GPUs get (`TOTK_GATHER_BIAS=0` turns it off), as shadow filtering gathers depth (test CW). Test CW: reproduced on the iGPU (every surface facing away from the sun black), `GATHER_BIAS=0` changed nothing. The cause: the 32x32 ambient light cube (a square 2D array of 6 layers sampled through a cube view) needs CUBE_COMPATIBLE, which `vk_texture.c` left out on all AMD (for the rainbow terrain arrays of Savage Wind Recomp #59), so the replay bound a black stand-in. Now AMD gets the flag on square 6n-layer arrays up to 128x128 (the light probes) (test CX). **Test CX: fixed** on the iGPU (shaded sides lit as on NVIDIA, no rainbow blocks in the terrain).
    - #20: `tools/toolchain_msys2.py download` now tries Python's TLS, then Python with VERIFY_X509_STRICT off, then Windows' own TLS (`curl.exe` of Windows 10/11, Schannel), each ending at the pinned SHA-256; a certificate failure that remains names the antivirus cause. Checked here: both ways fetch a pinned package with the right hash.
    - #18 (setup note): `setup_build.py --firmware DIR` passes a folder of the console's system NCAs to `extract_fonts.py`; with it a base game as NSP is accepted (`extract.py` opens NSP and XCI). The launcher's Setup has "Firmware folder (optional)"; the README's requirements and troubleshooting say so.
    - #14 (GTX 1060, 16 GB RAM): the run that ended with a message ran out of commit (the system at 22676 of 22680 MB, PokiNative 4951 MB): `rt_fatal` now adds a plain-language line when the system is at 97% of its commit limit (close programs, or let Windows manage the page file).
    - #13 / #22 (RTX 4070 Ti / 4070, crash around the character creation): only the logs' last lines, no fault note; need the whole logs. A fresh game can be tested without touching the maintainer's save through `TOTK_PROFILE_DIR` (a profile folder of its own). Test CY (a fresh game through the character creation on the maintainer's RTX 5080): no crash; the full logs of #13/#22 are needed.
    - The maintainer's launcher folder still showed wild Pokémon after 0.3.1: its `PokiNative-Launcher.exe` was 0.3.1, but the game had been built by 0.3.0 and never rebuilt (the launcher had been replaced without the Update tab's `--updated` start), and its team.json was a day old. The launcher now writes `build/launcher_version.txt` after every finished build and rebuilds at start when it differs from its own version (also after a launcher replaced by hand); `--shot` design checks skip that.
  - **Team icons (2026-11-10):** the icons are packs `pokemon/data/pmNNNN/pmNNNN_FF_GG/icon/pmNNNN_FF_GG_00.bntx` (979; the trpfd names them without slashes), each with two BNTX textures, 100x100 and 256x256, format 0x1b01 (BC2), block-linear with block height 4 / 8 GOBs, data after BRTD (test CZ). Paldea's Pokémon have folders of their own numbers; the game's `pokemon/catalog/poke_resource_table.trpmcatalog` maps species and form to the model path `pmNNNN/pmNNNN_FF_GG/...` (Azumarill 184 -> pm0184, Meowscarada 908 -> pm1012, Lechonk 915 -> pm1019; test DA). The shader census now decodes every 100x100 icon (BC1/2/3, Tegra block-linear deswizzle) to `build/game/icons/<folder>.png` and writes `icons/catalog.txt` ("species form folder"); the launcher's team cards draw the icon (species and form, else form 0) over a glow in the edition's colours, else the monogram. **Test DB: works**: 966 icons written, a catalog of 1012 species and forms (Bounsweet 761 -> pm0812); the Azumarill icon decoded cleanly, and the Home page shows the whole team with icons (drawn at 96 px, as the icons carry a margin).
  - Launcher: Home refreshes when team.json changes (a FileSystemWatcher on the profile) and when the game it started exits; `Theme.Rounded` and the hero survive a size of 0 (a minimised window threw "Parameter is not valid" in GDI+).
  - **Mods tab (2026-11-10):** `launcher/ModsPage.cs`: mods (folders, or .zip unpacked into `<root>\mods`) in `<root>\mods.json` with a switch each; switching runs `tools/mod_files.py` for the mods switched on, in their order (a later mod wins a shared file), into `game\mod_files.txt`, and sets `mod_files` in pokinative.ini (0 when none is on). Nothing on disk is replaced. `mod_files.py` gained `--out` and a last line `SUMMARY {json}` per mod (files it replaces, adds, changes unpacked, code). `runtime/data_patch.c`: mod files unlimited (was 64), read from disk when the game unpacks the original (was: all loaded at start), looked up by packed size; `MAX_FIELDS` 16384 (a size field per file). Pokémon Compass 2.1.1.1 (Violet): 1467 files replaced, 552 added files (new wild Pokémon groups, Pokédex scenes, message files) and 16 files the game stores unpacked are not supported yet, and its exefs code cannot run; Improved Dynamic LODs (2 files) and PokePopulation (1 file) are fully usable. Test DC (repo build, Improved Dynamic LODs + PokePopulation): 3 mod files listed, `common_resident_1.trscn` (25444 bytes for 24828) and `object_generation_range_array.bin` used in a short visit; PokiNative's own population setting (switch2) then writes its values into the same file. Next: files a mod adds (they need entries in the archive's tables).
  - **Quit, pad, DLC (2026-11-11):** (1) the F1/Esc page has "Y  Quit game" in the lower bar (asks first; `UI_MENU_QUIT_CONFIRM`; issue #25). (2) The launcher works with a controller (`launcher/PadNav.cs`, XInput): stick / D-pad choose a tab or Play in the sidebar (the page follows), A enters a page, stick / D-pad move between controls, left/right change a dropdown, slider or switch, A presses, B goes back (or closes a dropdown), Start presses Play; focus rings show while a pad is used (issue #30; the auto-start option is still to do). (3) DLC: Violet's DLC NSP holds one PublicData NCA (index 1, 0.1 MiB) whose RomFS is only `keyfile.dat`, the proof of ownership; the expansions' data is in the update. `tools/extract_dlc.py` (build step `dlc`) unpacks it with hactool into `game/dlc/<index>/`; `fs_host.c fs_aoc_indices` lists those indices to `nn::aoc` (ListAddOnContent, CountAddOnContent) and `MountAddOnContent` mounts the folder read-only (`TOTK_DLC=0` hides it). Test DD: load a save that visited the DLC areas. The costumes may be a separate item (the game's own shop data), to be seen in the test.
  - **Test DD: works.** The build's log shows the add-on content reported and mounted at start (`aoc: 1 add-on content`, `fs mount aoc1: -> .../dlc/1`), and the maintainer confirmed the DLC areas play correctly on a save that had already visited them. No crash, no missing-content message. DLC counts as done for M6; it only needs to reach players through the next release's `dlc` build step (already in `tools/setup_build.py`). No commit/push yet.
  - **CPUs without AVX2 (issue #15, GTX 1660, 8 threads: 15.8 FPS, at times 1.5):** the frame time went to the lifted code, not to rendering. Without FMA, `__builtin_elementwise_fma` (FMADD, FMLA, FRECPS, FRSQRTS: 2943 scalar fused ops in main alone, plus the vector ones) compiled to calls of the C library's software fma, one per lane: main_0045.c had 115 such calls in an x86-64-v2 build. `runtime/simd.h KFMA` now computes a float FMA as the product and sum in double rounded once (the product is exact; 0 of 20,000,000 random cases differed from fmaf), vectors through 4 x double, and doubles unfused; with FMA it is the same instruction as before (118 vfmadd in main_0045.c). `tools/cpu_march.py` builds for `-march=native` on a CPU without AVX2/FMA/BMI2 (its own AVX, F16C, …; x86-64-v2 when even SSE4.2/POPCNT are missing), and the self-test checks each extension the build was compiled with. Not tested on such a CPU (the reporter of #15 can, after a release).
  - **Test in play (2026-11-09):** over half an hour with every shader prepared; the maintainer: it never ran as well as now. Next: a launcher release (0.3.0) with the `shaders` build step.
  - (Test CJ's command was the same:) the census measures the BNSH layout for two programs per file: where the control section lies, which u32 fields hold the code's and control's offsets, and the length / size / 0x880 fields beside them, plus the first BNSH header words. Then the extractor walks every BNSH and writes all programs in `shader-programs.bin` form.
- Next for DLAA: find the game's final copy of the tone-mapped image and its own anti-aliasing, then the jitter, the motion vector pass and NGX.

### 2026-11-08: progress log in English
- The log is in English from now on, so contributors who do not read German can follow it. The German log up to this point moved to [progress-archive-de.md](progress-archive-de.md), unchanged.
- Released PokiNative Launcher 0.1.0 (commit `c3bab43`, README `61ac70f`): https://github.com/Grunttanamo/PokiNative/releases/tag/v0.1.0.
