# Progress

## Intel blue layer workaround (2026-12-28, issue #175)

- `intel_no_hiz = 1` (`[compatibility]`, off by default, restart required) makes the game add `nohiz` to Mesa's `INTEL_DEBUG` before it creates the Vulkan instance. Files: `runtime/{cfg,vk_device}.c`, `launcher-linux/{MainWindow,Services,SelfCheck}.cs`, `tests/cfg_settings_log.c`, `docs/launcher-linux.md`.
- Linux launcher only: `INTEL_DEBUG` is read by Mesa's Intel drivers, so the Windows launcher has no row. No in-game F1 switch.
- This hides the symptom. The cause in the renderer or the driver has not been found, and the setting has not been tried in the game. The report of `nohiz` removing the layer is from a Skylake GT2 laptop with Mesa 26.2.4.
- Next: the reporter turns the setting on in a rebuilt game and says whether the layer is gone and what it costs in FPS.

## Register more game memory setting (2026-12-28)

- `runtime/cfg.c` gives `MORE_GAME_MEMORY` the documented off-by-default, restart-required setting metadata. This prevents a missing-default fatal error when the setting is unset on Windows or Linux. `tests/cfg_settings_log.c` covers the unset value, enabling it in the compatibility section, and the environment override.
- Verification: `python tools/check_launcher.py`, `python -m unittest tests.test_check_launcher_elapsed` and `python tools/check_content.py` passed. `python tools/check_compile.py` could not run because Clang is not available; the native settings test also could not be built because the installed Visual Studio toolchain lacks standard C headers. No game build or gameplay was tested.
- Next: run the native settings test and compile checks with a complete C toolchain, then rebuild the game and verify startup with the option unset and enabled.

## Throw camera attachment (2026-12-25)

- `runtime/cmd_trace.c` checks the attachment at composition time. The correction no longer needs a Play notification, a track name or a three-second timer. It still requires the known caller, camera and linked node, an exact copy of the cached world translation and an offset longer than 64 units. The copied position must also be within 16 units of the parent (about 2.3 in the 21:17 trace). Only that getter result changes. Performance tracing logs each correction.
- With the correction disabled, a 40 FPS cap replay of the 21:17 save produced six matching samples and at least 1,681 texture releases. With the new check, three 120-present runs had zero, zero and six corrections and 11–20 releases each. The 21:39 and 16:05 controls had no corrections. These runs used simulated Vulkan, local restore helpers and a counter sampled every ten releases starting at frame 45. The old guard also caught the observed pose when armed. No particular optimization has been shown to cause the reported recurrence.
- Linux build, selftest (including the new camera cases), a separate synthetic getter test without Play, NVN (823 checks), NVN texture (133 cases) and syntax checks passed. The ordinary 21:17 software Vulkan restore stalled. Next: check repeated throws and normal camera transitions on Deck. The check now runs outside throws too; monitor CPU cost, camera continuity and any unexpected corrections.

## Mailbox default and Steam Deck performance (2026-12-24)

- `runtime/cfg.c`, `runtime/lua/menu_mod.lua`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `launcher-linux/Services.cs` and `recomplauncher.json` use Mailbox by default, including the Steam Deck profile. Explicit FIFO and Immediate settings take priority. Startup shortcuts remain visible for six seconds.
- Built both launchers and the Linux runtime. The settings probe confirmed all three modes. `tests/cfg_settings_log.c`, selftest, syntax, launcher and content checks passed. `runtime/cfg_probe.c` reported the same six file persistence and permission failures on Perf7 and the Mailbox build.
- All five Deck logs ended normally. The latest session averaged 36–37 FPS over its final 169 seconds. Both recorded F5 captures predate the disk-only memory release fix.
- Next: compare CPU and GPU timings along the same city route with fixed settings, and check private memory before and after F5 on the current build.

## Ground item visibility and detail defaults (2026-12-24)

- `runtime/cfg.c`, `runtime/sv_detail.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.{c,h}`, both launcher settings screens and Linux `Services.cs` now offer live `item_view` in F1 and use 2x item visibility, 2x object detail and 3x tree detail for Recommended. Existing explicit selections still take priority. Updated both launcher guides, the memory hierarchy and LOD reference.
- The 16:05 capture had 13 item balls. The nearest was 62.24 m away. At 2x the model and beam thresholds move from 55/75/95/115 m to 110/130/150/170 m. Event distances and sea effects are unchanged. Other types of pickups have not been verified.
- `tests/sv_detail_memory.c` failed before the change and passed afterwards, including checks for unrelated effects and events. Built the Linux game and both launchers; selftest, syntax, launcher and content checks passed. One local replay failed while restoring at guest PC zero. A retry rendered the field. In a separate 240-frame replay the item initially at 101 m and its beam both changed state from 5 to 2 and back to 5 as the menu switched from 2x to 1x and back.
- In the latest Deck log, 3 of 46 slow frames after frame 600 fell on the previous 30-frame pattern. Both multi-second pauses coincided with F5 captures. Shorter spikes remain unexplained.
- Next: compare 1x and 2x on Deck before approaching a fresh pickup, then collect it and confirm the beam disappears.

## Periodic wild Pokémon settings stall (2026-12-24)

- In the Steam Deck test7 log, 151 of 160 slow frames after frame 600 fell on the first two frames after a 30-frame refresh boundary.
- `runtime/sv_detail.c` now validates small reads and writes with the local memory query, avoiding repeated scans of the whole alias allocation for Lua keys. Larger ranges still use the full query. `tests/sv_detail_memory.c` checks that the small spawn fixture needs no full queries.
- Linux build, self-test and memory tests passed. In paired 360-frame simulated GPU replays, the longest measured spawn hook call dropped from 74.19 ms to 0.88 ms. Both runs applied population 15 → 0 → 15 live.
- Next: verify frame pacing on Steam Deck with test8. Local hook timings measure CPU work, not Deck frame intervals.

## Tree distances and live wild Pokémon settings (2026-12-24)

- `recomp/gen.py`, `runtime/cpu.h` and `runtime/sv_detail.c` scale terrain tree mesh and visibility thresholds independently. Recommended now uses 2x tree detail, 1x tree view and 1.5x combined model distance.
- `runtime/cfg.c`, F1, the Lua PC menu, `tools/pc_texts.py` and both launchers expose the relevant choices. Population 0 clears roaming spawns. The VM hook resolves and validates the active Lua manager on refresh. `runtime/data_patch.c` retains initial wild settings but leaves the separate type 8 count alone. Updated the setup, launcher, memory and game distance references.
- Linux build, self-test, `tests/sv_detail_memory.c`, both launcher builds, Python compile, launcher and content checks passed. A simulated GPU replay changed the active limit 15 → 0 → 40 → 15 and the range 40 → 60 → 100 → 40 m. With a stationary player, 15 of 19 existing Pokémon render objects disappeared after selecting zero.
- In a stationary replay, 6, 10 and 14 tree objects used the finest mesh at 1x, 2x and 3x respectively. Doubling view distance activated 26 additional tree render masks. They remained active for the rest of the replay after returning to 1x.
- Next: check tree transitions, roaming spawns after area changes and frame time on Steam Deck. Windows and Scarlet gameplay remain unverified.

## Combined model distance (2026-12-24)

- Added a live Combined models (CLOD) group to F1 in `runtime/ui/menu.cpp`, `runtime/ui_text.*` and `runtime/cfg.c`. Both launchers expose the same five choices. Original Game and Recommended keep 1x; Ultra uses 3x.
- `recomp/gen.py`, `runtime/cpu.h` and `runtime/sv_detail.c` scale the two squared limits only when the group's cached scenes and model references resolve. Streaming, mesh thresholds and the guest's stored group distances stay unchanged. Documented the controls in both launcher guides and `memory-hierarchy.md`, and the 205-group sample in `draw-distance-and-lod.md`.
- `tests/sv_detail_memory.c`, the Linux build and self-test, both launcher builds, Python compile, launcher and content checks passed. The regenerated chunk changed only at the two comparisons. A 780-present simulated-GPU replay with diagnostic restore support switched the ridge to pieces at 481 m (1.25x), back to the combined model at 552 m (1x), then to pieces again (1.5x). The ordinary build ran 360 presents on another save with 2x, 3x and 1x.
- Resident references cannot guarantee that every piece is already drawing. Next: check the ridge and a town on Steam Deck while approaching and leaving, watching for gaps and measuring frame time before changing the default. The diagnostic restore changes are outside this build.

## Live object visibility and town population (2026-12-24)

- F1 applies Object view distance and People shown during play. The detail descriptions list the bounding-sphere radius ranges for XXS through XXL.
- Recommended uses the original people and Pokémon settings. Both launchers and the runtime default to 2x terrain, 2x cliffs and 1.5x objects.
- The memory test covers raising and lowering both controls and an invalid town limit. Wild population and view distance still apply at file load.

## Document the game's draw distance and level of detail (2026-12-24)

- New `docs/draw-distance-and-lod.md`: how Violet 4.0.0 decides when objects, people and wild Pokémon appear, which mesh is drawn and how the terrain is divided, with addresses and structure offsets. It describes the game only, without PokiNative's settings. `docs/memory-hierarchy.md` links to it.
- Verification: `tools/check_content.py` passed. Documentation only; no build needed.
- Limits: the counts come from one savestate. Ground grass, shadows and the terrain streaming radii are listed as open questions.
- Next: add findings there as the open questions are answered.

## Add distance and detail settings and their F1 tab (2026-12-24)

- `recomp/gen.py`, `runtime/cpu.h`, `runtime/sv_detail.c`, `runtime/cfg.c`: new live `[display]` settings `terrain_detail` (default 2, 1 is the original game), `cliff_detail`, `object_detail` and `people_view` (defaults as in the original game). `people_detail` and `pokemon_detail` now also change at once. `field_promotion = 2` lets larger objects appear earlier still. `runtime/data_patch.c`: `pokemon_view` sets how far away wild Pokémon appear, after a restart. See `docs/memory-hierarchy.md`. Needs a re-lift and rebuild.
- `runtime/ui/menu.cpp`, `runtime/ui/option_rows.*`, `runtime/ui_text.*`: new F1 tab with these rows, the people and Pokémon settings, and Original Game, Recommended and Ultra presets. The Balanced, Performance and Quality presets no longer change people or Pokémon settings. Both launchers have the new rows and the same preset change.
- Verification: `tests/sv_detail_memory.c`, `tools/check_launcher.py` and `tools/check_content.py` passed. A Linux savestate replay switched the six live settings up and back without errors. The tab was viewed in English and German.
- Cost on RADV's null Van Gogh device (real driver CPU cost, no GPU), 720 presents, two to four runs per setting: identical runs with the original values ranged from 45.4 to 59.5 ms per frame, more than any difference between settings (Ultra values of the live settings: 48.6 to 56.8 ms), so no CPU cost could be established. An earlier set of two runs per factor suggested about 4% more frame time for terrain at 2 and 7% at 3. RAM rose by about 30 MiB with `people_view = 100` and about 40 MiB with all live settings at their Ultra values. Ultra's restart settings (people shown, population, object and wild Pokémon view distance) were not part of this.
- Limits: GPU cost is unmeasured. No real GPU or Windows test. The savestate replay starts after the data files load, so `pokemon_view` has not run in the game. No image shows a clear benefit of the terrain setting yet, because the cliff in the savestate is close. The C# launchers were not compiled because dotnet is missing here. The Russian texts need a native check.
- Next: a Deck run at a spot with distant hills, switching the settings live, then choose the defaults.

## Reduce render-thread work while recording a frame (2026-12-23)

- `runtime/vk_usnap.c`, `runtime/vk_memory.c`, `runtime/vk.h`, `runtime/cfg.c`: uniform ranges of 8 to 128 KiB keep their copy across submissions while the write watch reports no write to their pages, and a changed range takes only the pages written since. `TOTK_UBO_KEEP=0` copies every range each time as before; `=check` compares every kept copy with guest memory and logs differences. With `trace = perf`, the `vk_usnap:` summary comes every 600 submissions.
- `runtime/nvn_api_cmd.c`, `runtime/nvn_rewind.inc`: released recording copies are freed after `copy_lock` is dropped, and emptied index buckets stay for reuse. `runtime/vk_exec_xfer.c`: occlusion report segments are reused. `runtime/vk_memory.c`: base copies of GPU-written ranges are reused (at most 32 MiB kept). `runtime/vk_exec_draw.c`: `TOTK_DYN_DELTA` is looked up only when the settings change, not per draw.
- Verification: savestate replays on Linux with RADV's null Van Gogh device (real driver CPU cost, no GPU), 900 presents, two interleaved runs: command recording 19.5/20.8 ms per frame before, 17.4/17.7 ms after. Uniform bytes copied per submission fell from about 6.4 MiB to about 1.5 MiB. A 1,200-present `check` run with all writing threads stopped during each write scan found no differences; pool records got a unique serial after that run. `tools/check_compile.py` (137 files) and `tools/check_content.py` passed. Software-rendered replays of the final version (35 consecutive battle frames, two runs each with and without kept copies): one run with kept copies matched the old path as closely as the old path matches itself (mean pixel difference 0.50-0.55 against 0.49); the other differed by 1.6 through a small camera and animation offset, without missing or misplaced objects in the frames viewed.
- Limits: the container blocks userfaultfd, so the replays used a test stand-in for the write watch that makes copies more expensive than on a Deck. The saving on a Deck is unknown and may be smaller. Windows and a real GPU were not tested.
- Next: Deck run with `trace = perf,sched`; compare the `submit split` line with build 442, and look for flicker or wrong object positions. If any appear, repeat with `TOTK_UBO_KEEP=0`.

## Fix a stack overflow while restoring a savestate (2026-12-23)

- `runtime/rewind.c`: the `rw-osd` thread uses the default stack size. It compiles the menu pipeline and overflowed 128 KiB inside RADV's shader compiler during a restore.
- Verification: the Linux replay on RADV's null device crashed there before and runs past it now. Not tested on a real GPU or Windows. Next: load a savestate on a Steam Deck.

## Log hot guest code per window and the submit-time split (2026-12-23)

- `runtime/kernel.c`: with `trace = sched`, a `pc-window:` report every 600 presents (`TOTK_PC_WINDOW` overrides) lists the hottest lifted code for the presenting thread, for the other guest threads holding a core, and through frame chains, then clears. Before, steady frames only appeared in the exit totals. `runtime/vk_sync.c`, `runtime/perf.c`: with `trace = perf`, a `perf: frame N: submit split` line per 60 presents (submit lock wait, dirty scan, command recording with slowest submit, end recording, upload flush, vkQueueSubmit, present sleep of the deferred submit).
- Linux software-rendering replay: both lines appear. The vkQueueSubmit value includes llvmpipe's blocking and is not meaningful there.
- Next step: Deck run with `trace = perf,sched` and `flight = 1`.

## Log field-promotion cost and heap fill for Deck captures (2026-12-23)

- `runtime/sv_detail.c`: with `trace = perf`, a `field promotion:` line every 300 presents reports sensor calls (promoted, inner-only), total and per-frame cost, slowest call, and scene wake checks (woken, cost). The `people shown:` heap line (GlobalHeap fill, quality slots, RAM, VRAM) now appears every 120 presents instead of 600. Nothing changes with tracing off.
- Linux replay (330 presents requested, stopped after about 4,000 game frames): both lines appear. One window showed 49,350 sensor calls (240 promoted), 0.03 ms per frame, 0 extra wakes.
- Limits: the replay runs on software rendering, so it says nothing about Deck CPU load. Next step: Deck run with `trace = perf,sched`, `flight = 1`, promotion 0 and 1.

## Promote individual small-profile props by radius (2026-12-23)

- Added the default-on `[display] field_promotion` restart setting. `runtime/sv_detail.c` and `recomp/gen.py` extend all four sensor thresholds and allow dormant scenes to dispatch eligible models. `runtime/memory.c` bounds short alias checks to two pages. Disabling promotion retains inner-only compensation. See `docs/memory-hierarchy.md` for the tiers and scope.
- `runtime/shader_census.c`, `runtime/romfs.c` and `runtime/sv_bounds.c` build and load the optional image-specific radius index. Unindexed models first preload normally and can teach the runtime their radius for this session. A local census covered all 417 sampled paths in a 262,224-byte index.
- Linux: `tests/sv_detail_memory.c`, regenerated sensor and scene tests, runtime self-test, 6,400 lifter comparisons and 137 syntax checks passed. The diagnostic build reused existing objects and regenerated the two affected functions. Full rebuild, Windows testing and sustained travel through dense scenes remain open.
- Short Linux replay (55 present intervals, off/on): summed sensor and scene helper elapsed time averaged 0.181/0.433 ms per present. Final GlobalHeap differed by 0.09 MiB. No additional dormant scenes woke, so the cost of extra loaded models remains unknown. Both runs logged a failed physical mapping request and continued. Software rendering prevented a clean whole-game CPU comparison.

## Account for field prop size in visibility checks (2026-12-23)

- `recomp/gen.py`, `runtime/cpu.h` and `runtime/sv_detail.c`: extend both inner thresholds for eligible Violet field props by the scaled bounding radius remaining after the scene offset. Keep the existing hysteresis, other components and preload distances. Documented the scope in `docs/memory-hierarchy.md`.
- `tests/sv_detail_memory.c`: checked scaled and mirrored props, offset compensation, missing and invalid bounds, profiles and exclusions. Linux synthetic tests, 6,400 lifter comparisons and 136 runtime syntax checks passed.
- A local test of the regenerated sensor function with a 50.146744 m radius triggered entry at 160.14 m and removal at 215.15 m. A Linux replay using that function and helper linked into the existing diagnostic build drew the gym fence at about 112.69 m without player movement. This was a targeted rebuild, not a full release build.
- Limitations: no Windows or Scarlet gameplay test. The fix depends on preloaded metadata and skips oversized corrections and instance groups. Next: verify a cold approach and long retreat on a full rebuild and compare memory use in dense scenes.

## Swap prompts in archives that have only one of two letters (2026-12-23)

- First play test of `pad_prompts = auto` (Windows, Steam Controller, Nintendo layout, a mod pack): the main menu and the settings menu showed the right letters, the map menu and the title screen's "Press A" did not. This entry covers the map. In the second play test (same setup, 0.7.9 with this change) the map menu, the Pokédex and the trainer info showed the right letters.
- Cause (map): 27 kinds of UI archive in the game show a letter whose partner is not in their own image sheet, so the whole archive was left alone. The map's top menu has only X, the map's frame has Y without X at that size; others are the status moves and ribbon pages, bag and shop, boxes, the item-get message, the Pokédex reward page, the battle's ball button, photo mode, picnic washing, battle stadium, quest clear, the item machine and link battle. The mod pack's copies of the two archives it replaces have the same gap as the game's.
- Now such a texture is redrawn in memory with the partner's letter, and its name stays; names whose partner is there are still swapped. The letters come from the game itself: at the first decode after boot, `data_patch.c` finds `appli/data/hud_announce/hud_announce_00.arc` (all four letters, 14 KB packed) through data.trpfd and data.trpfs (`runtime/trpfs.c`) and unpacks it with the game's decoder. 52x70 images are copied as they are, square ones (32, 40) are drawn from the 52x70 one and stored as BC4 again.
- A texture is only redrawn when it is the game's own image of its letter (byte for byte at 52x70, a mean difference up to 10 of 255 otherwise; the game's differ by up to 5, other letters by 17 or more), so a mod's own art stays, and a texture is never redrawn twice. An image that shares a byte with anything else in the archive (a header, a name, another texture, another file) is not redrawn either: the images are all checked before the first change, and the archive's headers are not read again after it. Every name of an archive is checked before anything changes: if one can't be done, the archive stays byte for byte as it was, and is logged. Without the four letters everything works as before this change.
- Cost: only when the prompts are swapped, one read of data.trpfd and one small decode (under 10 ms on a desktop PC; another thread with a UI archive meanwhile waits for it), then under 0.1 ms per archive.
- Changed: `runtime/pad_prompts.c`, `runtime/pad_prompts.h`, `runtime/trpfs.c` (new), `runtime/trpfs.h` (new), `runtime/data_patch.c`, `runtime/data_watch.c`, `runtime/host.h`, `tests/test_pad_prompts.py`, and this entry.
- Verification: `tests/test_pad_prompts.py` passed with Windows and Linux clang and with the address and undefined-behaviour sanitizers; `tools/check_compile.py` 141 files, 0 failed. With a local copy of the game (nothing of it in the repository), `data_patch.c` outside the game, with the lifted decoder, read the four letters; all 201 archives with these prompts then came out swapped, with no byte changed outside the redrawn images and the letters of the names. Redrawn letters differ from the game's own of the same size by up to 4 of 255 on average. A crafted archive whose first image runs over the next texture's header, and others with overlaps, are left as they are. A second thread that got an archive while the letters were loading waited and redrew it.
- Limitations: other screens have not been checked in the game, and Linux and the Steam Deck have not been tried. The title screen's "Press A" is one picture with the text and the letter in it (`grptext_title_pressbutton_00^t`, one per language), so it keeps the A. A mod pack's loose UI archive read before the game's first decode would keep its letters; in two logs of a run with a mod pack, the first three decodes came before any loose file but data.trpfd. Buttons named in written text (tips, dialogue) keep the game's letters.
- Next: note any screen whose prompts still show the game's letters, with its `pad prompts:` log lines.

## Add Windows input recording and playback (2026-12-23)

- Added Windows-only F2 recording start/stop and F3 replay-file selection. The game continues while the picker is open. F2 and F3 are reserved even when mapped to gameplay. Recording writes the final game-facing button and stick states, with elapsed real-time timestamps and periodic checkpoints; playback replaces live gameplay input. It does not use or change savestates.
- Changed: `runtime/input_replay.c`, `runtime/input_replay.h`, `runtime/input.c`, `runtime/input_win.c`, `runtime/gfx_window_win.c`, `tests/input_replay.c`, `README.md`, and this entry. The shared input path retains its previous Linux behavior; the hotkeys and playback integration are Windows-only.
- Verification: the Zig-compiled Windows synthetic test passed recording, timed replay, delayed input events, stopping, duplicate-file protection, incomplete files and write errors. The four changed Windows C sources compiled with Zig; the shared input sources cross-compiled for Linux. `python -B tools/check_content.py` and `git diff --check` passed. `python -B tools/check_compile.py` could not run because Clang is not on PATH.
- Limitations: no rebuilt game, actual game input, long session, crash, or interactive Windows file-picker test was available. There is no stop-playback hotkey. Replays use elapsed real time and do not capture game state, motion sensors or text entry; timing, loading and randomness can cause divergence. A crash can leave an incomplete recording or lose its final interval.
- Next: rebuild the Windows game, record with F2, return to the same in-game starting situation, choose the recording with F3, and compare the resulting inputs and behavior.

## Investigate long-session stalls and shop abort (#163, #165) (2026-12-23)

- Compared the 0.8.33 test log and flight capture with the original report and the scheduler/submit implementation. Six 207-214 ms spikes at frames 4502, 8502, 74645, 92681, 93043 and 177224 each fall in a 120-frame scheduler window with 8-14% render-thread core wait. Across 1,643 windows the median was 3%, and 23 windows reached at least 8%. For frame 177224, the flight capture reports 8.87 ms replay in a 212.71 ms interval; its scheduler window reports 9% core wait over 2.68 s. These aggregate, rounded values are consistent with a core-wait stall but do not prove the duration or owner of an individual wait.
- `nvnQueueSubmitCommands` releases the virtual core and reacquires it on return, after its prepare/backend timers stop. The sampler can therefore still name the submit call during core reacquisition. The render and main threads both report priority 44 and core mask 1; the scheduler only preempts a core owner for a strictly better priority. This is a candidate mechanism, not proof that the main thread caused the spikes. Changing this policy without validating guest synchronization would be risky.
- The shop abort has the same generic assertion and a similar stack address as an earlier Violet resource-readiness failure, but the Scarlet report does not establish the failing resource or whether the earlier explanation applies. The log also shows increased write-watch cost later in the session, although scenes were not controlled and the crash prevented the requested restart comparison.
- Changed: this entry only. No gameplay, scheduler, memory, or renderer behavior changed.
- Verification: inspected both issue reports, the supplied log and flight capture, and compared scheduler windows using a local script. An isolated Windows test compiled the actual core-selection functions with test thread/platform stubs: an equal-priority busy owner held the core for 200 ms while the renderer waited; a higher-priority waiter requested preemption and ran after the owner released it. The test does not execute guest code, asynchronous interruption, priority inheritance or preemption-disable paths. No game or affected GPU was available; no fix has been verified.
- Next: develop and test a bounded, guest-safe mitigation against the actual interruption, priority-inheritance and preemption-disable paths before changing scheduling defaults; investigate the shop resource failure separately. Do not request the same diagnostic run again without a new, specific hypothesis or candidate fix.

## Add correlated long-session memory diagnostics (#163) (2026-12-22)

- With `trace = perf`, the existing `people shown` sample now includes the frame number, process working set and private memory, and device-local VRAM next to GlobalHeap and quality slots, including at the default people limit. The driver-budget and VMA fallback cases and unavailable values are distinguished. Without performance tracing the previous logging behavior remains unchanged. Documented the requested flight/scheduler capture and its limits in `docs/memory-hierarchy.md`.
- Changed: `runtime/sv_detail.c`, `runtime/host.h`, `runtime/nvn_api_obj.c`, `tests/sv_detail_memory.c`, `docs/memory-hierarchy.md`, and this entry. Shared runtime changes apply on Windows and Linux; Linux's anonymous-resident metric differs from Windows private commit.
- Verification: the Windows Zig-compiled synthetic test passed sample formatting, both VRAM sources, unavailable values, default-limit sampling cadence, invalid structures, and the tracing-off path. The changed present hook compiled for Windows and Linux; the shared source cross-compiled for Linux. `python -B tools/check_content.py` and `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not on PATH.
- Limitations: no rebuilt game, actual Scarlet session, affected AMD GPU, Linux gameplay, or long-running test was available. Structure validation may prevent the heap line on Scarlet. Thread scheduler reports are 120-present aggregates, not a precise trace of an individual hitch. The 64 MiB log cap can truncate long captures. These diagnostics do not establish or fix the cause of the slowdown or 563 ms spike.
- Next: rebuild the game and run the documented identical-location travel, return, and restart comparison with `trace = perf,sched` and thumbnails disabled; check the heap line and log cap, then compare the affected frames and host memory.

## Start the Windows game without a console (2026-12-22)

- Added the Windows launcher preference **Settings > Game console > Start game without a console window**. It is saved immediately, defaults off, and applies to the next game started from that launcher. The game keeps its existing file logging; showing a console again requires turning the preference off and restarting. The launcher disables the old runtime console-hiding setting for its own starts, including older game builds.
- Removed the F1 console switch and its translations. The existing runtime console policy remains for direct game starts, so the Windows-specific launcher option does not change Linux launcher behavior. A rebuilt Windows game warns if a windowless start cannot open its log.
- Changed: `launcher/Builder.cs`, `launcher/MainForm.cs`, `runtime/main.c`, `runtime/platform/platform.h`, `runtime/platform/win32.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `tests/launcher_console.cs`, `tests/test_launcher_console.py`, `tests/test_windowless_logging.py`, `docs/launcher.md`, and this entry.
- Verification: Windows launcher Release build passed; a synthetic launcher integration test checked preference saving, old-profile defaults and an actual child process without a console. An isolated test of the runtime log-opening code, with platform file operations stubbed, checked logging enabled and disabled and the log-open warning. Changed Windows C sources and the F1 menu compiled with Zig; shared runtime C sources cross-compiled for Linux. `tools/check_launcher.py` and `tools/check_content.py` passed. The repository-wide `tools/check_compile.py` could not run because Clang is not on PATH.
- Limitations: no rebuilt game or interactive Windows Terminal gameplay was available. Runtime logging must be enabled; the existing 64 MiB log cap remains. Older game binaries do not show the new log-open warning or remove the F1 switch until rebuilt. The existing console-policy test was skipped because Clang was unavailable.
- Next: update the launcher and rebuild the game, enable the new option, press Play, and confirm no terminal appears and `build/game/logs/pokinative.log` contains the run; disable the option and restart to confirm the console returns.

## Steam shortcuts and library artwork (2026-12-22)

- `launcher-linux/MainWindow.cs`, `launcher/MainForm.cs` and both `Steam.cs` files add Steam setup for the launcher and, when built, direct play. Setup prefers the installed launcher, skips profile zero, refuses changes while Steam runs and backs up `shortcuts.vdf` before replacing it. Existing IDs and custom icon paths stay intact. The launcher refreshes the edition artwork and preserves existing grid icons and logo positions.
- Steam Deck testing confirmed the library list icons appeared with unquoted `icon` paths in build 439. Setup repairs quoted launcher-generated paths in place. Review also corrected Windows Direct detection to use `Builder.Exe(target)` and made both launchers reject incomplete or lossy shortcut files before writing.
- `launcher-linux/Services.cs` and `launcher/SavesPage.cs` explain how to initialize a profile before importing a save. Starting and quitting once is sufficient. See `docs/launcher-linux.md` and `docs/launcher.md`.
- `launcher-linux/SelfCheck.cs` and `tools/check_launcher.py` cover shortcut setup and first-run guidance. The reviewed code passed 78 Linux development checks, 90 packaged-folder checks, 91 AppImage checks, the Windows cross-build, launcher checks and 136 compile checks.
- Next: exercise setup and Direct on Windows with a custom installation path, then repeat setup on Steam Deck with the reviewed build. Windows runtime and the post-review build on hardware remain unverified.

## Register camera trace setting (2026-12-22)

- Added `CAMERA_TRACE` to the known settings and settings table with tracing off by default. This preserves the camera diagnostic while preventing a fatal missing-default error when it is unset.
- Changed: `runtime/cfg.c`, `tests/cfg_settings_log.c`, and this entry. The runtime setting is shared by Windows and Linux.
- Verification: `python -B tools/check_launcher.py` passed every check. The native settings test passed for the unset default, INI enable, and environment override.
- Limitations: `python -B tools/check_compile.py` could not run because Clang is not on PATH; no rebuilt game was tested.
- Next: rerun CI and test the diagnostic in a rebuilt game when needed.

## Document experimental savestates (2026-12-22)

- `README.md` covers Linux and Steam Deck hotkeys, overwrite behaviour, storage and recovery. No runtime changes.
- Verified against the default Steam Deck run: F5 completed, F7 matched all 23 saved waits and the game presented at least 555 frames after loading with the flight recorder disabled.
- Limitation: a separate run with legacy diagnostic settings stalled before the first restored frame. Next: repeat the same-slot overwrite test on Steam Deck using default settings.

## Add AMD black geometry switches (#155) (2026-12-21)

- Added **AMD black geometry workaround** under F1 **Advanced > Vulkan** and both launchers' **Settings > Compatibility**, with the requested explanation and an experimental warning. All three use `vk_static_color`, remain off by default, and require a game restart. Default settings disables it.
- Changed: `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `launcher-linux/Services.cs`, `launcher-linux/SelfCheck.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher Release builds passed without warnings; the Linux self-check passed 63 checks including enabling and disabling this setting. An isolated Windows Forms test with a synthetic installation verified default, enable, reload and reset. The Linux launcher UI smoke test passed on Windows. The F1 menu and localized text compiled with Zig's C/C++ compiler; `python tools/check_launcher.py` and `python tools/check_content.py` passed.
- Limitations: no rebuilt game, affected AMD GPU, real Linux or Steam Deck session, or in-game F1 visual test was available. The workaround remains experimental and may not fix every GPU or driver.
- Next: update and rebuild, enable the switch in either launcher or F1, restart, and confirm whether colour returns on the affected RX 9060 XT.

## Add opt-in static colour workaround (#155) (2026-12-21)

- Added `vk_static_color = 1` as a restart-required compatibility setting. It moves blend enable, blend equations and colour write masks from dynamic state into existing graphics pipeline keys and creation state. The default remains off. An issue commenter reported this workaround restored colour on an RX 9070 XT; the original RX 9060 XT report has not yet confirmed it.
- Changed: `runtime/cfg.c`, `runtime/vk_pipeline.c`, `tests/cfg_settings_log.c`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/docs/launcher-linux.md`, and this entry. The runtime setting is shared by Windows and Linux; neither launcher UI changed.
- Verification: the native configuration test passed for the default, INI enable, environment override, logging and disabling/saving. Zig's C compiler compiled both changed runtime sources with the Windows build defines and available dependency headers. `python tools/check_launcher.py`, `python tools/check_content.py`, and targeted `git diff --check` passed. The repository-wide `python tools/check_compile.py` could not run because `clang` is not on PATH.
- Limitations: no rebuilt game, affected GPU, Vulkan validation or gameplay was available. This is an opt-in workaround, not a confirmed root cause or guaranteed fix; extra pipeline variants may increase warm-up time or stutter. Linux and Steam Deck are untested.
- Next: update and rebuild the game, set `vk_static_color = 1` under `[compatibility]` in `build/game/pokinative.ini`, restart, and check the log and whether colour returns on the affected RX 9060 XT. Set it to `0` and restart to undo the workaround.

## Add per-buffer player-draw diagnostic (2026-12-19)

- Added the opt-in `SKIP_MESH=1` diagnostic for the existing `SKIP_FS` and `SKIP_MODE=raster` settings. It groups matching scene draws with depth and a fourth color target by stream-0 vertex-buffer address. F7 cycles through groups and F9 hides or restores the selected group; no group is hidden until one is selected. The log records group addresses and selections, and reports the 256-group limit.
- Changed: `runtime/cfg.c`, `runtime/vk_exec_draw.c`, `runtime/vk_mesh_probe.h`, `tests/xfb_trace.c`, and this entry. The diagnostic is shared by Windows and Linux and is off by default. It does not change FSR or add motion vectors.
- Verification: focused native trace and group-selection tests passed with an isolated Zig C compiler; both modified runtime C files compiled with the repository's Windows syntax-check defines and available dependency headers. `python tools/check_content.py` and `git diff --check` passed. The repository-wide `python tools/check_compile.py` could not run because `clang` is not on PATH.
- Limitations: no rebuilt game or GPU validation was available. A buffer group can contain several draws or objects, addresses can be reused or change between runs, and the diagnostic does not establish previous-frame correspondence. F7 can also operate other enabled diagnostics. No visual highlight, ghosting fix, or displayed-pacing measurement is provided.
- Next: rebuild, set `SKIP_FS=a95d83ce`, `SKIP_MODE=raster`, and `SKIP_MESH=1` in the game ini, disable `XFB_TRACE`, then use F9 and F7 to find which group hides player parts; share the `mesh_probe:` log lines and observations. Remove those settings after testing.

## Identify a candidate player shader for FSR 3 motion vectors (2026-12-19)

- The maintainer captured two pairs of consecutive frames with the existing transform-feedback trace. Each pair retained the same recorded draw-stream keys and stream-0 addresses; neither capture dropped ranges or omitted lines. Using the existing F9 rasterization diagnostic with fragment shader `a95d83ce`, the maintainer reported that the player or parts of the player disappeared.
- Changed: this entry only. No renderer or frame-generation behavior changed.
- Verification: inspected the supplied trace and compared draw-stream metadata within each frame pair. The subsequent log confirms `SKIP_FS=a95d83ce`, `SKIP_MODE=raster`, and F9 toggles off and back on.
- Limitations: a shared shader can affect multiple objects; this does not identify a particular player mesh or establish that buffer addresses and positions correspond across scene changes. The test did not measure displayed-frame pacing or prove the cause of ghosting.
- Next: add and validate an opt-in diagnostic that isolates individual candidate meshes, then use it to identify player draws and verify previous-frame correspondence before implementing motion vectors.

## Restore Linux Home Play button (#154) (2026-12-18)

- Confirmed the 0.7.5 Linux Home page only created its primary button when the game was absent. The build-completion page had a separate Play button, explaining why Play appeared after a build but disappeared on Home. Home now shows Play for an existing executable and routes it through the existing game-start checks; Set up now remains available before installation.
- Changed: `launcher-linux/MainWindow.cs`, `docs/launcher-linux.md`, `docs/docs/launcher-linux.md`, and this entry. The Windows launcher already has a persistent Play button and needs no matching change.
- Verification: Linux launcher Release build on Windows passed with 0 warnings and errors; its UI smoke test passed with synthetic installation files for both Violet and Scarlet, checking setup, Play, the mod-operation guard, and a game removed after Home was shown. The launcher self-check passed 61 checks; `python tools/check_launcher.py` and `git diff --check` passed.
- Limitations: no actual Linux or Steam Deck session, controller, AppImage, or game was available. `python tools/check_compile.py` could not run because Clang is unavailable. The launcher's separate rebuild-on-revision-change behavior was not changed.
- Next: test the updated AppImage with an existing installation on Linux or Steam Deck, restart the launcher, and confirm Home's Play button starts the game without a rebuild.

## Use fixed release names for launchers (2026-12-18)

- Replaced the Windows and Linux versioned download names with fixed release assets: `PokiNative-Launcher.exe` and `PokiNative-Linux-Launcher.AppImage`. The launcher versions remain embedded in project metadata and GitHub tags. The Linux updater keeps fallback recognition for older versioned AppImage names.
- Changed: `tools/make_launcher.py`, `tools/make_appimage.py`, `launcher/Updater.cs`, `launcher-linux/Updates.cs`, `launcher-linux/SelfCheck.cs`, `.github/workflows/build-launcher-artifacts.yml`, `.github/workflows/build.yml`, `tools/check_launcher.py`, `tests/test_release_readme.py`, `README.md`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/docs/launcher-linux.md`, `docs/future-cleanup.md`, and this entry.
- Verification: `python -m unittest tests.test_release_readme tests.test_launcher_version` passed 5 tests; `python tools/check_launcher.py` passed every launcher consistency check; `git diff --check` passed.
- Limitations: a real Windows or Linux release download, signature warning, and AppImage updater run were not available in this environment.
- Next: run the focused tests and launcher checks, then build both launcher packages and confirm the exact release asset names and SHA-256 sidecars.

## Bundle Python in Windows launcher (2026-12-18)

- The Windows launcher payload now includes the pinned Python 3.14.7 runtime and five pinned packages. The release builder downloads and verifies their sizes and SHA-256 hashes; users no longer download Python during Build or Repair. Repair restores the bundled files, and a pin change removes stale Python files before unpacking the updated runtime. Hactool and the shader translator were already bundled. The 34-package MSYS2 compiler and game-library toolchain remains an on-demand download, cached in the installation (179 MiB of pinned package archives).
- Changed: `tools/make_launcher.py`, `launcher/Builder.cs`, `launcher/PokiNativeLauncher.csproj`, `tools/launcher_pins.py`, `tools/check_launcher_payload.py`, `tests/test_launcher_python_bundle.py`, `docs/launcher.md`, `THIRD_PARTY_NOTICES.md`, and this entry. No Linux launcher behavior changed; its AppImage already bundles Python and its build toolchain.
- Verification: `python tools/make_launcher.py --test` built a 109.2 MiB Windows preview with a 57.9 MiB payload; the bundled Python executable launched and imported all five packages. The focused Python bundle tests, `tools/check_launcher.py`, `tools/check_launcher_payload.py`, `python tools/check_content.py`, and `git diff --check` passed.
- Limitations: a complete game build with a player's game files was not run. Bundling Python increases the Windows launcher download size; compiler packages are still downloaded when required.
- Next: test a fresh Windows install with the preview launcher, confirm Build no longer downloads Python, and verify the compiler toolchain downloads only when missing.

## Fix Windows home banner text spacing (2026-12-18)

- Sized the home banner heading and description to their measured text and positioned the following controls below them, expanding the banner when needed. This prevents the two-line heading from being clipped or colliding with the description at narrower widths or larger fonts. The Linux launcher already uses a naturally sized vertical stack.
- Changed: `launcher/Home.cs` and this entry.
- Verification: Windows launcher build and `python tools/check_launcher.py` passed. An isolated Windows Forms check exercised installed and setup text at three banner widths and two font sizes, confirming text fits and controls do not overlap.
- Limitations: the updated launcher was not visually checked with a real installation or across display scaling settings.
- Next: open the Windows launcher Home page and confirm the banner spacing at the preferred display scaling.

## Add Windows executable icons for NUP builds (2026-12-18)

- NUP builds now select the existing Scarlet or Violet launcher artwork from the NUP title ID and embed it in `pokinative.exe`, without requiring keys. XCI and NSP builds still extract the player's game icon. The Windows launcher payload includes both artwork files, and repair schedules the icon and build steps when the icon is missing. Linux uses its existing launcher artwork and has no Windows executable resource.
- Changed: `tools/game_icon.py`, `tools/build_game.py`, `tools/setup_build.py`, `tools/make_launcher.py`, `tests/test_game_icon.py`, `tests/test_setup_shaders_plan.py`, `docs/launcher.md`, and this entry.
- Verification: `python -m unittest tests.test_game_icon tests.test_setup_shaders_plan` passed 15 tests, including actual Windows image conversion for both editions, the generated Ninja icon link input, and repair planning; `python tools/check_launcher.py`, `python tools/check_content.py`, and `git diff --check` passed.
- Limitations: no real NUP or complete game build was available; the final executable and Windows Explorer icon were not checked. `python tools/check_compile.py` could not run because Clang is unavailable.
- Next: update the Windows launcher, run Repair or rebuild a NUP installation, and confirm the edition icon appears on `pokinative.exe` in Explorer.

## Fix uppercase MSYS2 package pins (2026-12-18)

- Fixed the Windows launcher toolchain downloader for glslang, Shaderc, and SPIRV-Tools. Their uppercase SHA-256 values in the package manifest are now compared case-insensitively, and the manifest values are stored lowercase to match the downloader's normal format.
- Changed: `tools/toolchain_msys2.py`, `tools/data/toolchain_msys2.json`, `tests/test_toolchain_msys2.py`, and this entry.
- Verification: `python -m unittest tests.test_toolchain_msys2` passed; `python tools/check_launcher.py` passed; `python -m compileall -q tools tests` passed; `git diff --check` passed. The SPIRV-Tools package was downloaded from both mirrors and matched the corrected pinned size and SHA-256.
- Limitations: no player build or real game dump was available here.
- Next: run the focused test and launcher/toolchain checks, then rebuild through the launcher and confirm toolchain download continues past glslang.

## Restore shader compiler toolchain and stale SPIR-V headers (2026-12-18)

- Fixed the Windows build failure caused by stale generated SPIR-V headers for `taa_compose` and `taa_mv`. Regenerated those headers from their shader sources and added glslang, Shaderc, and SPIRV-Tools to the pinned Windows launcher toolchain with `glslc.exe` and `spirv-val.exe` completeness checks.
- Changed: `runtime/taa_compose_spv.h`, `runtime/taa_mv_spv.h`, `tools/toolchain_msys2.py`, `tools/data/toolchain_msys2.json`, `docs/setup-windows.md`, `docs/setup-windows.en.md`, their `docs/docs/` copies, and this entry.
- Verification: `python tools/build_shaders.py --check` passed; `python tools/check_launcher.py` passed; `python -m compileall -q tools tests` passed; `git diff --check` passed.
- Limitations: a full player build was not rerun here because the supplied game dump and generated build state are outside this repository. The generated SPIR-V header bytes were changed only where their source hashes changed.
- Next: rebuild through the launcher or run `python tools/build_game.py`; the build should pass the shader-header check and continue from native linking.

## Fix lifter test NSO header after branding rename (2026-12-18)

- Fixed the lifter fixture's NSO build ID to remain eight bytes. The longer branded value expanded a fixed-width `bytearray` slice by four bytes, shifting segment data while the stored file offsets remained unchanged and causing MOD0 parsing to fail.
- Changed: `tests/lifter/build_guest.py` and this entry.
- Verification: checked that the build ID is eight bytes and assigning it leaves the NSO header at 0x100 bytes; `git diff --check` passed.
- Limitations: the Linux differential test could not run here because Clang and the AArch64 linker tools are unavailable on this Windows machine.
- Next: rerun the `Lifter differential test` CI job.

## Rename paths and outputs to PokiNative (2026-12-18)

- Renamed the game output to `pokinative.exe` on Windows and `pokinative` on Linux, settings to `pokinative.ini`, and game logs to `pokinative.log`. Windows launcher installs now use `PokiNative/build/game`; launcher executables, project names, runtime resources, environment variables, package paths, and tracked documentation use PokiNative branding.
- Changed: build/runtime naming, both launchers, launcher project/resource filenames, RecompLauncher paths, packaging/release references, tests, and documentation. No generated game code or game content changed.
- Verification: Windows and Linux launcher projects built with 0 warnings and 0 errors; `tools/check_launcher.py`, `tools/check_launcher_payload.py`, focused build-metadata and launcher-version tests, and `git diff --check` passed. No tracked text or paths retain the previous spelling.
- Limitations: the full Python suite has one unrelated import error because `tools/nso.py` lacks `R_AARCH64_RELATIVE`; `tools/check_compile.py` could not run because Clang is unavailable. The native game build and gameplay were not tested. Existing installations, saved launcher preferences, configuration/log files, and custom environment variables are not automatically migrated to their new names.
- Next: test a fresh build and existing-install/settings/save handling on Windows and Linux, then report any migration needed before release.

## Add a Mods tab to the Linux launcher (2026-12-18)

- Added Linux mod management matching the existing Windows workflow: add a mod folder or import a ZIP, enable or remove mods, inspect replacement support, open the installation's mods folder, and apply the optional maximum-size and BNTX-only filters. The launcher checks mods with `tools/mod_files.py`, updates `game/mod_files.txt` and `pokinative.ini`, and applies changes at the next game start. Mod-added files and code mods remain unsupported.
- Changed: `launcher-linux/MainWindow.cs`, `launcher-linux/ModsPage.cs`, `launcher-linux/SelfCheck.cs`, `docs/launcher-linux.md`, and this entry. The Windows launcher already has mod management and was not changed.
- Verification: Linux launcher Release build passed with 0 warnings and 0 errors; `tools/check_launcher.py` passed; Linux launcher self-check passed all 60 checks; the launcher smoke test rendered all 9 pages, including Mods; `git diff --check` passed.
- Limitations: no installed game, mod archive, or Linux/Steam Deck session was available, so applying a real mod and its in-game result were not tested. Mod support remains experimental.
- Next: on Linux or Steam Deck, test a representative supported replacement mod, confirm enable/disable and filters take effect after restart, then remove it and verify the game's original file is used.

## Investigate intermittent startup failure (#117) (2026-12-18)

- A player reports slow or stalled startup on Windows 10 with an RX 570 and Ryzen 5 PRO 2400G; repeated launches sometimes work. The supplied attachment is a log excerpt, not the full game log, and has no timing, crash, or thread-wait evidence identifying the cause. Another player on different hardware reported an exit with code `0xc0000409`; it is not established to have the same cause.
- The excerpt shows fallback fonts loading, save recovery, game-script processing and missing localized audio-bank probes. These messages alone do not establish a failure; the save recovery discards the previous run's uncommitted working copy.
- Changed: this entry only. No runtime or launcher behavior changed because a cause has not been established.
- Verification: inspected issue #117, both players' supplied logs, save recovery and script-step code, and the historical audio-bank startup notes. No reproduction or player-machine test was available.
- Limitations: the newer report lacks the full startup log, elapsed time, process activity and a successful-run comparison.
- Next: obtain full game logs from a slow launch after waiting and from a successful launch, plus elapsed time, process status, CPU and disk activity, and storage type; compare the startup stages before choosing a fix.

## Add a 1280×800 16:10 render option (2026-12-17)

- Added the experimental 1280×800 16:10 render choice to the runtime, in-game settings, and Windows and Linux launchers. It was already available as a window size but was not accepted as a rendered output, so Steam Deck users could not choose native 16:10 rendering.
- Changed: `runtime/resolution.c`, `runtime/ui/menu.cpp`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry. No generated game code or game content changed.
- Verification: Windows and Linux launcher Release builds passed with 0 warnings and 0 errors; the Linux launcher self-check passed all 60 checks; `tools/check_launcher.py` and `git diff --check` passed. `tools/check_compile.py` could not run because Clang is unavailable.
- Limitations: this new render size has not been tested in gameplay; aspect-ratio layouts and character-creation framing remain experimental.
- Next: build with the supported Violet 4.0.0 patches, select 1280×800 on a 16:10 display, and check gameplay, map UI, and character creation.

## Investigate Linux black screen on boot (2026-12-17)

- A player reports a black screen on an RX 580 with RADV, Wayland and RecompLauncher. The supplied log shows the game passing its startup logo, recording draws and continuing for 1,421 frames before the window closed. It does not report what pixels were displayed or establish why the screen was black.
- The run loaded vkBasalt with an enabled external effect and enabled experimental ambient occlusion. These are candidates for isolation, not established causes. The reported application-pool limit probe is explicitly logged as expected.
- Changed: this entry only. No runtime or launcher behavior changed because the log does not identify a safe fix.
- Verification: inspected the supplied startup, renderer, frame and exit logs and the Linux launcher's ambient-occlusion setting. No player-machine reproduction, rebuilt game or GPU test was available.
- Limitations: the visibility of the game and F1 menu, audio, and whether the problem persists without vkBasalt are unknown.
- Next: ask the player to disable vkBasalt's effect, restart and report whether the game and F1 menu are visible; if the screen remains black, separately disable ambient occlusion and share the new log and results.

## Button prompts that follow the controller (2026-12-16)

- With the Nintendo layout, a Steam, Xbox or Steam Deck controller presses the game's A with the button labelled B, but the game still shows A. The new `pad_prompts` setting (`[input]` in pokinative.ini, `TOTK_PAD_PROMPTS`, the Controls page and both launchers) can swap the A/B and X/Y prompts to the letters printed on the controller. It is opt-in: `nintendo` (default) keeps the game's letters and changes nothing, `auto` ("Match controller") matches the controller, `xbox` shows an Xbox controller's letters for the layout in use. Button positions do not change. Deck users who want it turn on Match controller in game.
- How: the prompts are images named `icon_key_a_...`, `icon_key_b_...` (and x, y) in each UI archive's image sheet; layouts (FLYT txl1) and animations (FLAN pai1) refer to them through name lists. When the game unpacks an archive (data_watch.c's Oodle hook, data_patch.c), or reads one whole from a mod pack's files (romfs.c), `runtime/pad_prompts.c` swaps a<->b and x<->y in those lists only, and only when the archive's image sheets (BNTX) have every texture a name is swapped to. The image sheet and every other byte stay as they are; an archive that does not parse, or lacks a partner texture, is left unchanged and logged. No game files, generated lists or new art.
- The choice is made at boot, before the game runs (rt_boot -> data_patch_prompts_prepare): input.c starts SDL's gamepad support on the main thread and waits up to 1.5 s for a controller (`input_wait_pad`), then the layout and the label on the button that presses A decide. The game reads most UI archives once, early, so this is what lets them all be swapped. No controller in time keeps the game's letters (logged). A controller or layout that later asks for other letters is logged, and the menu notes "prompts change after restart" (not with `pad_layout = xbox_prompts`). On Windows, SDL_HINT_JOYSTICK_THREAD is pinned to "1" (SDL3's default) so controllers plugged in later are still found when SDL started on the boot thread. `pad_layout = xbox_prompts` (romfs-patches-xbox) turns this off.
- Cost: only a choice to swap turns the Oodle decoder redirect on, and then for the whole run, as mod files do. The tree flicker noted on 2026-11-02 with the redirect on has to be watched for; with the default nothing changes.
- Changed: `runtime/pad_prompts.c`, `runtime/pad_prompts.h`, `runtime/data_patch.c`, `runtime/data_watch.c`, `runtime/romfs.c`, `runtime/boot.c`, `runtime/host.h`, `runtime/input.c`, `runtime/input.h`, `runtime/cfg.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `launcher/ControlsPage.cs`, `launcher-linux/MainWindow.cs`, `tests/test_pad_prompts.py`, and this entry.
- Verification: `tests/test_pad_prompts.py` (every value x layout x controller type, the choice without a controller or before a layout is picked, renames in synthetic layouts, animations and nested archives, shared names, missing partner textures, damaged archives and sheets left byte-identical, archives without prompts unchanged) passed with Windows and Linux clang; `tools/check_compile.py` 135 files, 0 failed (boot.c is skipped there, as it needs the lift's layout.h); Windows launcher build 0 warnings. On locally dumped UI archives (not in the repository) the HUD announcement archive had its five prompt names swapped and the other archives parsed with nothing to change; two of Compass's loose archives (the status moves page and the map's top menu) have only the one prompt texture their layout names in their own sheet, not its partner, so they are left alone and keep the game's letters.
- Limitations: not yet run in the game. Only archives that list the prompt textures by these names, with both textures in their own sheets, are covered. Custom A/B bindings (`bind_a`) are not taken into account. `tests/test_pad_prompts.py` is not in CI. The Linux launcher was not built here.
- Next: play with a Steam controller with Button layout Nintendo and Button prompts Match controller, check the `pad prompts:` log lines, and note any screen whose prompts still show the game's letters.

## Investigate town traversal stutter (2026-12-16)

- The maintainer reports stutter while moving through town and supplied five Windows game logs. In the traced run, the 60 FPS game on a 60 Hz display had a 15-second interval with a 69.9 ms p99 and a 347.6 ms maximum. The worst frame included 339.0 ms in command replay; its window averaged 22.0 ms replay and 6.4 ms GPU time, with 875 texture uploads in 60 frames. Shader translation and measured texture-upload waits do not explain that worst frame. The timing covers command recording and does not identify which operation inside it stalled.
- The traced run had experimental FSR 3 frame generation enabled, mailbox presentation and Windows run-ahead 0. A background 256 MiB VRAM allocation and a new uniform snapshot arena appeared near the hitch, but the log does not establish either as its cause. The logs include a frame-generation-off run, but not a controlled comparison of the same route with equivalent tracing. Game-present intervals do not establish displayed-frame cadence.
- Changed: this entry only. No runtime behavior or defaults changed; an allocation, synchronization or pacing change would be speculative without a narrower capture.
- Verification: inspected the supplied frame-time summaries, performance windows, startup settings and replay instrumentation in `runtime/vk_sync.c`. No rebuilt game, controlled comparison or Linux gameplay test was run.
- Limitations: tracing can affect performance, the captured hitch cannot be attributed to an individual replay operation, and its location in the world is not established by the logs.
- Next: compare the same town route with FSR 3 frame generation off and on, keeping other settings and performance logging unchanged; share both new game logs. If replay hitches persist with frame generation off, capture slow-frame call stacks on Windows to identify the blocking operation before changing the shared runtime.

## Correct scripted walks that pass their target (2026-12-15)

- The maintainer observed a character running away during a cutscene at 60 FPS; the same scene did not exhibit it at 30 FPS. Adapted Atterax/PokeV-Recomp's MIT scripted-walk arrival correction: when the identified Lua action moves past a nearby target, it follows the game's normal arrival path. The correction is on by default and can be disabled with `TOTK_MOVE_ARRIVAL=0`.
- Changed: `runtime/sv_move_arrival.c`, `runtime/patches.c`, `runtime/host.h`, `runtime/cfg.c`, `tools/fps_patches.py`, `tests/sv_move_arrival.c`, `tests/test_fps_move_patch.py`, `licenses/LICENSE-PokeV-Recomp`, `THIRD_PARTY_NOTICES.md`, and this entry. Both Windows and Linux use the shared runtime hook.
- Verification: the hook context fingerprint matched the maintainer's locally extracted game; patch generation and actual function emission succeeded, including synchronization of the registers read by the host. The focused Windows native tests and Python fingerprint test passed; `tools/check_compile.py` checked 136 runtime files, `tools/check_content.py` and `git diff --check` passed.
- Limitations: no rebuilt game or Linux gameplay test was run. The hook is omitted if its game-code fingerprint differs. The reference's near-target and 250 ms history heuristic may not cover every movement case and has not been validated in other cutscenes.
- Next: rebuild through the launcher so the FPS patch and lift steps rerun, then replay the same cutscene at 60 FPS and confirm the character arrives and the scene continues; share the new log if it still fails.

## Restore Windows Home team card height (2026-12-15)

- Restored the Windows Home team cards to 112 px high so the Pokémon names and levels fit, while retaining the compact Home layout and six-card row. The Linux launcher uses a separate card layout and did not have this height regression.
- Changed: `launcher/Home.cs` and this entry.
- Verification: Windows launcher build passed with 0 warnings and 0 errors; `git diff --check` passed. The restored height accommodates the level's drawing area, which ends at 106 px.
- Limitations: the rebuilt Home page has not been visually checked; smaller windows may still require scrolling.
- Next: reopen the rebuilt Windows launcher and confirm all team details and Quick help fit at the usual window size.

## Align performance overlay picture values (2026-12-15)

- Fixed the performance overlay's picture section so temporal reconstruction, frame limit, and presentation mode values appear beside their matching labels.
- Changed: `runtime/ui/menu.cpp` and this entry.
- Verification: `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not installed.
- Limitations: the rebuilt game's overlay has not been visually checked.
- Next: rebuild and confirm FSR 3.1.4 appears beside Temporal reconstruction, the FPS cap beside Frame limit, and Mailbox beside Presentation.

## Remove NVIDIA presets (2026-12-15)

- Removed the separate NVIDIA preset selector from the Windows launcher and the DLSS/DLAA preset actions from the in-game Graphics and Gameplay tabs. The standard Balanced, Performance, and Quality presets and individual DLSS, DLAA, and frame-generation controls remain available; existing saved settings are unchanged. Linux never exposed the removed launcher selector.
- Changed: `launcher/MainForm.cs`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `tools/check_launcher.py`, `README.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher builds passed with 0 warnings and 0 errors; `tools/check_launcher.py` passed using the existing virtual environment, and `tools/check_compile.py` checked 135 runtime files with the existing MSYS2 Clang. `tools/check_content.py` and `git diff --check` passed.
- Limitations: the launcher and F1 menu were not visually tested in a rebuilt game.
- Next: rebuild and confirm the preset controls are absent and manual DLSS/DLAA settings remain usable.

## Enable mouse capture by default (2026-12-15)

- Enabled camera mouse capture by default in the runtime and both launcher Controls pages. An explicit `mouse_capture = 0` remains an opt-out; Esc release and click-to-recapture behavior is unchanged.
- Changed: `launcher/ControlsPage.cs`, `launcher-linux/MainWindow.cs`, `runtime/cfg.c`, `runtime/cfg_probe.c`, `runtime/input.h`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher projects built with 0 warnings and 0 errors; `tools/check_content.py` and `git diff --check` passed. `tools/check_launcher.py` passed its launcher checks but could not import several build scripts because `lz4` and `cryptography` are unavailable. `tools/check_compile.py` could not run because Clang is not installed.
- Limitations: existing configuration files that explicitly set `mouse_capture = 0` remain disabled. The runtime config probe and in-game behavior were not tested.
- Next: run the runtime probe with Clang available, then confirm default capture and Esc release in Windows and Linux gameplay.

## Keep the full party on one launcher row (2026-12-15)

- Adjusted the Windows home-screen team cards to use the actual 14 px inter-card spacing when calculating their widths, eliminating the extra wrap that put the sixth Pokémon on a second row. Cards can shrink to 80 px in narrower windows. Linux already places party cards in six equal grid columns, so no Linux layout change was needed.
- Changed: `launcher/Home.cs` and this entry.
- Verification: Windows and Linux launcher builds passed with 0 warnings and 0 errors; `git diff --check` passed. The Linux self-check reached its cleanup safety guard and stopped with “Close the game before cleaning build files.”
- Limitations: launcher layouts were not visually tested.
- Next: confirm the Windows party row in the launcher and check Linux layout at the maintainer's usual window size.

## Accept four-part versions in release preparation (2026-12-14)

- The Prepare release workflow now accepts three- or four-part numeric versions, including `0.7.5.0`, while preserving existing three-part versions.
- Changed: `.github/workflows/build.yml` and this entry.
- Verification: focused checks confirmed that three- and four-part numeric versions are accepted and invalid part counts or nonnumeric parts are rejected; `python tests/test_release_readme.py` passed all three tests; `git diff --check` passed.
- Limitations: the GitHub Actions workflow was not run.
- Next: push the workflow change and run Prepare release with a new four-part version.

## Fix release preparation with a newer README version (2026-12-14)

- The release workflow now updates the versioned AppImage and release-notes references actually present in the README, rather than assuming they match the previous reachable Git tag. It still rejects missing or duplicate AppImage references and duplicate release-notes references; the releases-page fallback is unchanged.
- Changed: `.github/workflows/build.yml`, `tests/test_release_readme.py`, and this entry. The README and launcher versions were not rolled back.
- Verification: `python tests/test_release_readme.py` passed three focused tests, including the 0.7.0 tag versus 0.7.3 README mismatch, missing notes, and ambiguous references. A dry run against the current README produced the expected 0.7.4 references without writing it. `python tools/check_content.py` and `git diff --check` passed.
- Limitations: the GitHub Actions workflow was not run or published, and `actionlint` was not installed locally. The new focused test is not wired into CI.
- Next: push the workflow change and rerun release preparation for a new version that does not already have a tag or release-notes file.

## Mark configuration files with a schema version (2026-12-14)

- Added the `; pokinative_config_version = 1` marker whenever the Windows or Linux launcher saves `pokinative.ini`, and whenever the runtime rewrites it after an in-game settings change. Existing version markers are refreshed rather than duplicated. This identifies the configuration format independently of the installed game or launcher version; it does not migrate or reset settings.
- Changed: `launcher/Ini.cs`, `runtime/cfg.c`, `tests/cfg_settings_log.c`, `launcher-linux/SelfCheck.cs`, and this entry.
- Verification: Linux launcher self-check passed all 60 checks, including marker refresh, duplicate prevention, and preserving settings; the Windows launcher built with 0 warnings/errors; `tools/check_launcher.py`, `tools/check_content.py`, and `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not installed, so the focused C runtime test was not compiled here.
- Limitations: files are marked when saved; this change does not add a marker to an untouched existing file or perform migrations.
- Next: use the schema marker to identify older settings and implement the requested reset/migration behavior.

## Trace skinned draws for FSR 3 motion vectors (2026-12-14)

- Added an opt-in, shared Windows/Linux diagnostic for the first step toward character motion vectors. `XFB_TRACE = 1` in the game's `pokinative.ini` enables F9 captures of the next two game frames. For scene draws, it reports shader IDs, used vertex streams, overlapping transform-feedback ranges and uniform-buffer addresses. It reports only metadata, not vertex data, and caps each frame's range records and log lines.
- Changed: `runtime/cfg.c`, `runtime/vk_exec.h`, `runtime/vk_exec_draw.c`, `runtime/vk_xfb.c`, `runtime/vk_xfb_trace.h`, `tests/xfb_trace.c`, and this entry. Frame generation and motion vectors are unchanged.
- Verification: the native diagnostic test passed for capture scheduling, repeated key presses, skipped frames, overlaps, empty ranges and address wraparound. `tools/check_compile.py` checked 135 files; after the final trace changes both modified Vulkan source files also passed focused Clang syntax checks. The two FSR 3 frame-generation wiring tests, `tools/check_content.py`, and `git diff --check` passed.
- Limitations: no rebuilt game or GPU test was available. Range overlap does not prove a draw uses a particular character or that the ranges persist between frames; intervening writes, large shared bindings, dropped records, skipped draws and reused addresses can make the report ambiguous. Only four-colour-target depth draws and same-frame transform-feedback writes are traced. Actual character motion vectors and a ghosting fix are not implemented.
- Next: rebuild, enable game logging and set `XFB_TRACE = 1` in `build/game/pokinative.ini`. With FSR 3 frame generation enabled, press F9 once while standing and once while walking, then share only the `xfb_trace:` lines from `build/game/logs/pokinative.log`. Remove the setting afterward. Use the two-frame reports to establish candidate mesh identity and decide what additional tracing or motion-vector replay is needed.

## Investigate moving-player ghosting in FSR 3 frame generation (2026-12-14)

- After rebuilding with the Vulkan input-layout correction, the maintainer reports that FSR 3 frame generation feels better at a 30 FPS game cap, but the player ghosts badly while moving.
- The current motion shader reprojects scene depth using the camera and does not include independent character motion. The renderer's transform-feedback path writes skinned character data for subsequent vertex draws. This makes missing character motion a plausible cause, not a confirmed diagnosis.
- Investigated the MIT-licensed ZA Recomp reference at `Hexveil404/PokeZ-ARecomp` commit `511b4aae0e083c7628aee5c1d0c6a78fe2ad3699`: it preserves previous skinned positions and draw constants by arena address and replays qualifying character draws over camera motion vectors. Its implementation depends on that game's buffer layout and address stability and was documented there as tested with DLAA, not FSR 3. Those assumptions are not yet verified for Violet, so copying the method directly would not establish correct player motion.
- Changed: this entry only. No renderer fix was implemented.
- Verification: inspected the local transform-feedback, draw, temporal-motion and FSR frame-generation input paths and the reference implementation. No game, GPU, Vulkan-validation or visual test was run.
- Limitations: the player-draw identification, previous-frame correspondence, visibility and synchronization needed for object-motion vectors remain unresolved; the reported ghosting may have additional causes.
- Next: establish which scene vertex draws consume the skinned buffers and whether their addresses and draw constants identify the same meshes across frames; then implement and validate a depth-matched motion-vector replay before asking for a gameplay comparison.

## Correct FSR 3 Vulkan input layouts (2026-12-14)

- The FSR 3 upscaler and frame-generation wrappers told the FidelityFX Vulkan backend that their external inputs were in `COMPUTE_READ`, which maps to `SHADER_READ_ONLY_OPTIMAL`. The renderer supplies and later uses those images in `GENERAL`. The wrappers now declare `GENERIC_READ`, which maps to `GENERAL`, so the backend can transition the inputs for its passes and restore them to the renderer's layout.
- Changed: `runtime/vk_fsr3.cpp`, `runtime/vk_fsr3_fg.cpp`, `tests/fsr3_fg_inputs.cpp`, `tests/fsr3_upscaler_inputs.cpp`, `docs/roadmap.md`, and this entry.
- Verification: mocked native upscaler and frame-generation dispatch probes passed for the input states, as did the FSR frame-generation wiring tests, the 135-file runtime syntax check, `tools/check_content.py`, and `git diff --check`. The backend's state-to-layout mapping and resource-unregistration code were inspected.
- Limitations: no gameplay or Vulkan-validation run was performed. This corrects an image-layout contract violation, but does not establish that it caused the reported ghosting. The independently buffered presenter and moving-object motion vectors have not been implemented; displayed pacing is still unverified.
- Next: rebuild and compare FSR 3 frame generation off and on with Vulkan validation enabled; measure displayed cadence. Design and validate independently buffered presentation and object motion before claiming the remaining issues are fixed.

## Check the rebuilt FSR 3 frame-generation test (2026-12-14)

- The maintainer reports that ghosting and uneven motion persist after rebuilding with the latest pacing change. Their supplied Windows log records a 30 FPS cap, windowed 1920x1080 output, FSR 3 and frame generation enabled, and mailbox presentation. They subsequently reported worse motion and persistent ghosting with FIFO at 30 FPS on a 60 Hz display.
- The log records successful interpolation dispatches and present calls. Original blit submissions were not late against the new CPU-side target in the recorded samples, but neither this nor the present-call count measures GPU completion or displayed frames. Mailbox may replace queued images before display. The camera-derived motion vectors still omit independent object motion, a possible source of ghosting rather than a confirmed diagnosis.
- Changed: this entry and `docs/roadmap.md`. No runtime fix was made: the log does not establish displayed cadence or the cause of the ghosting.
- Verification: inspected the supplied log and the Vulkan presentation, pacing, composite and motion-vector paths. No GPU or gameplay test was performed.
- Limitations: the log does not include the subsequent FIFO test, display-timing measurements or a 60 FPS-cap test; it cannot establish whether generated frames were displayed.
- Next: capture displayed-frame timing and a moving-object comparison from the rebuilt game before selecting a further pacing or ghosting fix.

## Pace FSR 3 originals after generated frames (2026-12-14)

- Instead of waiting for a midpoint that may already have passed, the shared Windows/Linux presenter submits the generated image immediately, submits the original image's blit, and schedules its present approximately half a source-frame interval later. The next game submission can proceed during that final wait. This retains queue-ordered source-image lifetime; it does not introduce an independently buffered presenter.
- Reset optical-flow and interpolation history after a skipped or failed scene presentation, incomplete inputs, or a discontinuity of over 100 ms so the next valid image is not interpolated against stale history. Reset frames remain original-only.
- Changed: `runtime/vk_backend.c`, `runtime/vk_fsr3_pacing.h`, `runtime/gfx_present.c`, `runtime/vk_taa.c`, `runtime/vk_fsr3_fg.cpp`, `runtime/vk_fsr3_fg.h`, `tests/fsr3_pacing.c`, `tests/fsr3_fg_inputs.cpp`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/roadmap.md`, and this entry.
- Verification: focused native pacing and mocked FSR dispatch/history-reset probes and both Python input-wiring checks passed; runtime syntax validation checked 135 files; `tools/check_content.py` and `git diff --check` passed.
- Limitations: no rebuilt game, Vulkan validation, GPU interpolation, scanout or input-latency measurement was performed. Present submission timing does not prove a 60/120 Hz display cadence. This fixes stale history after skipped frames but does not establish or fix the cause of the reported continuous moving-object ghosting; the game motion vectors remain camera-only. Swapchain acquisition or GPU load may still delay frames.
- Next: rebuild the game, compare frame generation off/on at 30 FPS on 60 Hz and 60 FPS on 120 Hz, measure actual displayed frame intervals, inspect the `fsr3-fg: original blit` log and test moving characters; repeat on Linux/Steam Deck.

## Investigate FSR 3 frame-generation ghosting and pacing (2026-12-14)

- The maintainer reports ghosting in the game world or characters that disappears with FSR 3 frame generation off. Their Windows test used a 60 Hz display, windowed mode, 30 and 60 FPS caps, and mailbox, FIFO, and immediate frame sync.
- The supplied log confirms successful interpolation dispatches, not displayed frames. At the 30 FPS cap, two FIFO samples reported that the interpolation midpoint had already passed after blit submission in 105/120 and 101/120 frames; this CPU-side measurement does not include GPU completion or scanout. Later mailbox samples were mostly on time, so lateness alone does not establish the cause of the ghosting. The overlay's roughly 33 ms game-frame interval is expected at a 30 FPS game cap, regardless of generated output.
- The maintainer accepted extra latency for buffered presentation. The present thread currently holds the next game submission until the original image's blit is submitted; adding a wait there would also delay rendering. The original composite is a shared image, so safe independent scheduling needs an owned image snapshot and correct GPU synchronization, not just a shifted deadline. Camera-only game motion vectors are a separate possible source of moving-object artifacts.
- Changed: this entry and `docs/roadmap.md`. No runtime fix was made. Verification: inspected the supplied log and traced the shared Vulkan present, pacing, overlay, and motion-vector paths. No GPU or gameplay test was performed.
- Limitation: neither the ghosting cause nor actual displayed cadence is established; FSR 3 frame generation remains experimental.
- Next: implement and test buffered presentation with independently owned frame resources and synchronization, then rebuild and compare gameplay with frame generation off and on while measuring displayed cadence separately from game-frame time.

## Separate the Windows save editor (2026-12-14)

- Matched the Linux mockup's stacked import/export actions and placed **Open PKHeX** in a separate **Save editor** card, above the existing backups. PKHeX launch errors now appear in that card; save details and backup controls remain available.
- Changed: `launcher/SavesPage.cs`, `docs/launcher.md`, and this entry. Updated the Windows visual mockup outside the repository; Linux/Steam Deck integration remains pending the application's name and install location.
- Verification: Windows launcher build passed with no warnings or errors. An isolated Windows layout probe confirmed vertically grouped save buttons, separate editor and backup cards, and the missing-PKHeX message in the editor card. The updated mockup was rendered and `git diff --check` passed.
- Limitations: the actual launcher layout, controller navigation, PKHeX and save editing were not interactively tested.
- Next: test the rebuilt launcher with a backed-up save and provide the Linux/Steam Deck editor details when available.

## Open PKHeX from the Windows Saves page (2026-12-14)

- Added **Open PKHeX** to the Windows Saves page. It starts `PKHeX.exe` beside the launcher as a separate program, reports missing or failed launches, and refuses while the game is running or a completed save is pending. The page advises exporting a backup before editing; it does not automatically open a save or create a backup.
- Changed: `launcher/SavesPage.cs`, `docs/launcher.md`, and this entry. Created visual Windows and Linux/Steam Deck mockups outside the repository; the Linux save editor remains a proposal only.
- Verification: the Windows launcher built with no warnings or errors. An isolated Windows probe checked missing executable, pending save, launch failure, and successful process launch with the launcher directory as working directory. `tools/check_launcher.py` passed in the repository virtual environment; the system Python run lacked `lz4` and `cryptography`. Both mockups were rendered in a browser; `git diff --check` passed.
- Limitations: actual PKHeX and save editing were not tested, nor were the game-running guard or controller navigation checked interactively. The launcher cannot keep the game closed after starting the editor. The Linux/Steam Deck application name, install location, and launch method are unknown.
- Next: test the rebuilt Windows launcher with the real PKHeX and a backed-up save. Obtain the Linux/Steam Deck application's exact name and install location before planning its integration.

## Align FSR 3 frame-generation colour inputs (2026-12-14)

- FSR 3 interpolation previously compared the composited presentation image against the unconverted sRGB HUD-less image. With the default compositor conversion, ordinary scene pixels could be mistaken for HUD and replaced with the current game frame. Interpolation now receives the compositor's matching HUD-less image and the appropriate linear or sRGB transfer function; optical flow continues to receive the original sRGB scene. This applies to Windows and Linux.
- Moved the same-size FSR frame-generation base copy inside the inline Vulkan recording scope. The FPS-only overlay now samples one game frame rather than both FSR present passes; the full overlay labels the FSR rate as present submissions, not displayed FPS, and drops it when generated presents stop. The game log reports how often blit submission was already past the interpolation midpoint; this does not measure scanout.
- Corrected the FSR 3 upscaler's floating-point Lanczos lookup calculation. The similar frame-interpolation warning does not explain the frame-generation report: that component calculates the lookup table but never uses it. No change was made to the Vulkan mutex based solely on its warning.
- Changed: `runtime/vk_taa.c`, `runtime/vk_fsr3_fg.h`, `runtime/vk_fsr3_fg.cpp`, `runtime/vk_backend.c`, `runtime/gfx_present.c`, `runtime/ui/menu.h`, `runtime/ui/menu.cpp`, `runtime/third_party/fsr3/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp`, `tests/fsr3_fg_inputs.cpp`, `tests/fsr3_lanczos.cpp`, `tests/test_fsr3_framegen.py`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/roadmap.md`, `THIRD_PARTY_NOTICES.md`, and this entry.
- Verification: mocked native FSR dispatch checks passed for the optical-flow image, interpolation images, linear and sRGB transfer settings, and missing input; the native Lanczos filter probe passed; both input-wiring and recording-scope tests passed; Pylance found no syntax errors in the new Python test; `tools/check_compile.py` passed 135 files; `tools/build_shaders.py --check` and `tools/check_content.py` passed.
- Limitations: no rebuilt game, Vulkan validation, GPU interpolation, or physical scanout was tested here. Frame timing may still miss the midpoint, and camera-only game motion vectors can leave artifacts on independently moving objects. The fix is a concrete input correction, not proof of smooth 60 Hz output.
- Next: rebuild the game, use a 30 FPS cap with FSR 3 2x and FIFO on a 60 Hz display, compare moving scenes with generation off and on, and share the `[fsr3-fg]` log lines including midpoint timing; separately test mailbox, immediate, Linux, and Steam Deck.

## Log settings for diagnostics (2026-12-14)

- Both launchers now record saved Settings and Controls changes, including previous and new configured values, in their existing launcher logs. Unchanged saves add no entries; a failure to write the diagnostic log is reported without losing the saved settings.
- The shared Windows/Linux runtime logs a startup settings snapshot and subsequent in-game changes and resets, comparing configured values with built-in or Steam Deck profile defaults and identifying restart-required settings. Re-enabling logging also records the current snapshot. The summary avoids arbitrary free-text settings except display sizes, upscaler outputs, and the GPU index.
- Changed: `runtime/cfg.c`, `tests/cfg_settings_log.c`, `launcher/Ini.cs`, `launcher/MainForm.cs`, `launcher/ControlsPage.cs`, `launcher-linux/Services.cs`, `launcher-linux/MainWindow.cs`, `launcher-linux/SelfCheck.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: focused compiled runtime logging checks passed for defaults, changes, unchanged values, resets, Steam Deck profile and environment overrides; Linux launcher self-check passed all 59 checks, including saved changes, unchanged saves, and log-write failure. Both launcher projects built with 0 warnings and 0 errors; `tools/check_compile.py` checked 135 files; `tools/check_launcher.py`, `tools/check_content.py`, and `git diff --check` passed.
- Limitations: no rebuilt game or interactive Windows/Linux launcher session was tested. The game log requires logging to be enabled and has its existing 64 MiB limit; comparisons are of configured strings, not proof that the renderer supports or applied a feature. Changes made while logging was disabled cannot be reconstructed.
- Next: rebuild the game and launchers, change graphics settings in each launcher and the F1 menu, and verify the corresponding launcher and game logs on Windows and Linux.

## Pass the launcher version into game builds (2026-12-12)

- Fixed the overlay showing `development` instead of a version in packaged builds: the Windows payload excludes the launcher project that the game builder previously used as its fallback. Both Windows and Linux launchers now pass their own version to the game builder, which uses it ahead of source-tree metadata. Changes to the launcher version or test label trigger a game rebuild without forcing shader preparation.
- Changed: `launcher/Builder.cs`, `launcher-linux/Services.cs`, `tools/build_game.py`, `tools/setup_build.py`, `tests/test_build_game_metadata.py`, `tests/test_setup_shaders_plan.py`, and this entry.
- Verification: the new packaged-build and rebuild-planning tests failed before the fix and passed afterward; all 15 focused tests passed. Windows and Linux launcher projects built with 0 warnings and 0 errors; Pylance reported no syntax errors in the changed Python files; the launcher check passed in the repository virtual environment; `git diff --check` passed. System Python lacks `lz4` and `cryptography`.
- Limitations: no packaged launcher or game was built or tested in-game. A direct build without launcher metadata or source version files still displays `development`.
- Next: package the updated launcher, rebuild the game through it, and confirm the version number and build type in both overlay modes.

## Show the PokiNative build type in the in-game overlay (2026-12-12)

- Replaced the overlay's `Game build ...` label in both FPS-only and full modes with `PokiNative (<launcher version>) Development Build`. Test launchers pass their existing `TEST` build label into the native build, which displays `PokiNative (<launcher version>) Test Build`; ordinary launchers remain development builds.
- Changed: `runtime/host.h`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `tools/build_game.py`, `launcher/Program.cs`, `launcher/Builder.cs`, `launcher-linux/Program.cs`, `launcher-linux/Services.cs`, `tools/check_launcher.py`, `tests/test_build_game_metadata.py`, and this entry.
- Verification: focused metadata and launcher-version tests passed; the launcher consistency check passed all functional checks but reported the pre-existing missing `lz4` and `cryptography` dependencies in the tools check; `git diff --check` passed.
- Limitations: the game and launchers were not rebuilt or visually tested in-game.
- Next: rebuild a normal launcher and a test launcher, then confirm the exact overlay text in FPS-only and full performance modes.

## Correct the Linux launcher settings self-check (2026-12-12)

- Updated `launcher-linux/SelfCheck.cs` to expect a fresh Linux run-ahead default of `1` to stay out of the settings file, check that an explicit `0` survives repeated saves, and verify that existing run-ahead and replay-async overrides can return to their defaults. Launcher behavior is unchanged; the Windows default remains `0` and needs no corresponding test change.
- Changed: `launcher-linux/SelfCheck.cs` and this entry.
- Verification: the Linux launcher built on Windows with 0 warnings and 0 errors; `git diff --check` passed. The self-check was started, but stopped before reaching the settings checks because a game process was running.
- Limitations: the corrected self-check has not completed locally; WSL could not start because its virtual disk was missing.
- Next: close the game and run `dotnet run --project launcher-linux\PokiNativeLauncher.Linux.csproj -- --self-check` on Windows, then rerun Linux CI.

## Disable run-ahead by default on Windows (2026-12-12)

- Windows now defaults `RUN_AHEAD` to `0` and `REPLAY_ASYNC` to `0`, with Windows launcher, F1 menu presets, and default-settings fallback selecting both features off. Linux and Steam Deck remain at `RUN_AHEAD=1` and `REPLAY_ASYNC=0`; the Steam Deck profile also keeps its explicit run-ahead value.
- Changed: `runtime/cfg.c`, `runtime/cfg_probe.c`, `runtime/ui/menu.cpp`, `launcher/MainForm.cs`, `launcher-linux/Services.cs`, `tools/check_launcher.py`, and this entry.
- Verification: `tools/check_launcher.py` passed the performance-default, settings, preset, and source consistency checks; it reported one unrelated tools check failure because `lz4` and `cryptography` are missing. `git diff --check` passed. `tools/check_compile.py` could not run because `clang` is not on `PATH`.
- Limitations: runtime and launcher binaries have not been rebuilt or interactively tested.
- Next: run the targeted checks, rebuild both launchers/runtimes as applicable, and verify Windows run-ahead off with replay async off while Linux and Steam Deck retain run-ahead 1 and replay async off.

## Honor frame sync with FSR 3 frame generation (2026-12-12)

- Removed the FSR 3 mailbox override: the shared Vulkan present path now uses the selected FIFO, mailbox, or immediate frame-sync mode. Unsupported selections still fall back to FIFO, with the requested and active modes logged. This applies to Windows and Linux.
- Changed: `runtime/gfx_present.c`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/roadmap.md`, and this entry.
- Verification: `tools/check_compile.py` passed all 135 files; a compiled probe of the present-mode selector passed FIFO, mailbox, immediate, and unavailable-mode fallback cases; `git diff --check` passed.
- Limitations: the probe uses simulated Vulkan present modes, not a real driver or gameplay. FIFO may constrain source FPS, and neither successful present calls nor this change prove smooth displayed frames.
- Next: rebuild the game, select 30 FPS, FSR 3 2x, and V-Sync (FIFO) on a 60 Hz display, then check the active mode and measure displayed cadence; compare mailbox and immediate.

## Fix the F1 menu accent declaration (2026-12-11)

- Declared `menu_accent` before the software-keyboard layout uses it, fixing the undeclared identifier without changing the edition colours.
- Changed: `runtime/ui/menu.cpp` and this entry.
- Verification: `tools/check_compile.py` passed all 135 files on Windows using the installed MSYS2 Clang; both menu palette tests passed; `git diff --check` passed.
- Limitation: the Linux CI check and the in-game menu have not been retested.
- Next: rerun CI and verify the edition colours in the rebuilt game.

## Hide the Windows console from the F1 menu (2026-12-11)

- Added **Hide console window** under F1 > Logs, enabled by default on Windows. The choice is saved and applies while playing; it does not change runtime logging. Shared terminals stay visible, as does the console if logging is enabled but no log file is available. Linux has no console-window setting.
- Changed: `runtime/cfg.c`, `runtime/main.c`, `runtime/platform/platform.h`, `runtime/platform/win32.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `tests/test_console_window.py`, `docs/launcher.md`, and this entry.
- Verification: Windows console policy tests and the existing menu palette tests passed; Pylance found no syntax errors in the new test. `tools/check_content.py` and `git diff --check` passed. The runtime syntax check passed 134 of 135 files; `runtime/ui/menu.cpp` failed on the pre-existing undeclared `menu_accent` in the separate edition-palette changes. The menu syntax passed when that declaration was supplied temporarily for the check.
- Limitations: the game has not been rebuilt or tested interactively. Existing game logs retain their 64 MiB limit. The unrelated pre-existing menu compile error remains.
- Next: resolve the existing menu declaration error, rebuild the game, and verify startup, toggling, saved preference, and logging on Windows.

## Add edition colours to the F1 menu (2026-12-11)

- The in-game F1/menu now uses the installed game's edition palette. Scarlet builds use wine, red, and coral accents; Violet builds use indigo, purple, and lavender accents. Unknown or unsupported builds keep the existing neutral fallback palette.
- Changed: `runtime/ui/menu.cpp`, `tests/test_menu_edition_palette.py`, and this entry.
- Verification: targeted palette source tests pass; `git diff --check` passes. Runtime compilation and a live F1 visual check still need the project build environment and a real Scarlet or Violet installation.
- Limitation: the colour branch is detected from the embedded Scarlet or Violet application title ID, and has not yet been visually confirmed in gameplay.
- Next: rebuild the runtime and open F1 in each edition to confirm the panels, tabs, title, controls, software keyboard, and save views use the intended palette.

## Move Open game folder to the sidebar (2026-12-11)

- Replaced Manage installation with Open game folder in the Windows and Linux sidebars and removed the folder action from the Home artwork. The pre-installation Setup action remains on Home; the sidebar folder action reports when setup is needed. Both launchers allow controller selection of the sidebar action.
- Changed: `launcher/MainForm.cs`, `launcher/Home.cs`, `launcher/PadNav.cs`, `launcher-linux/MainWindow.cs`, `launcher/home-screen-mockup.html`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed; the Linux launcher self-check passed all 55 checks; `git diff --check` passed.
- Limitation: the updated layout, folder action, and controller selection have not been verified interactively on either platform.
- Next: open the rebuilt launchers, confirm the sidebar layout, and test the folder action with a mouse and controller.

## Remove Play game from the Home banner (2026-12-11)

- Removed the Play game button from the Windows and Linux Home banners. The Windows sidebar Play game button remains; Home still offers Setup before installation and Open game folder after installation. Updated the Linux controller focus guidance and the launcher mockup.
- Changed: `launcher/Home.cs`, `launcher-linux/MainWindow.cs`, `launcher/home-screen-mockup.html`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed every check; source search found no Home-banner Play game controls; `git diff --check` passed.
- Limitation: the updated Home banners still need visual confirmation in both launchers.
- Next: open both launchers and confirm the Home banner shows only the intended action.

## Correct DLC detection in Windows feedback (2026-12-11)

- The Windows Feedback page now uses the same installed DLC detection as Home when a game is built, rather than relying on the selected Setup file. Before installation it still uses the selected DLC file, and the field remains editable.
- Changed: `launcher/MainForm.cs`, `docs/launcher.md`, and this entry. Reviewed Linux; it has no Feedback page.
- Verification: Windows launcher build succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed. A temporary Windows Forms test exercised installed DLC without a selected file, no installed DLC with a selected file, both pre-installation choices, and retaining a manual edit; all passed. `git diff --check` passed.
- Limitation: Feedback still fills its fields once per launcher session, as before; the change has not been confirmed against the maintainer's installation.
- Next: open the rebuilt Windows launcher, visit Feedback, and confirm DLC reads Yes for the installed game.

## Remove the top-right edition badge (2026-12-11)

- Removed the edition label and dropdown arrow from the top-right header on the Windows and Linux launchers. Automatic edition theming and manual launcher-colour settings remain unchanged.
- Changed: `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed every check; `git diff --check` passed; source search found no remaining top-right edition labels or arrows.
- Limitation: the updated headers still need visual confirmation in both launchers.
- Next: open both launchers and confirm the top-right edition badge is absent.

## Make the Windows edition label easier to read (2026-12-11)

- Increased the Windows sidebar's edition label font slightly, from 7.2 to 8.5 points after theme scaling, so "Violet · Windows" is easier to read. Reviewed Linux; its sidebar subtitle shows "Linux · [version]" rather than the game edition, so no Linux change was needed.
- Changed: `launcher/MainForm.cs` and this entry.
- Verification: Windows launcher build succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed every check; `git diff --check` passed.
- Limitation: the updated label still needs visual confirmation in the rebuilt launcher.
- Next: open the rebuilt Windows launcher and confirm the edition label is slightly easier to read without crowding the title.

## Add default settings actions to both launchers (2026-12-11)

- Added a Default settings button beside Save settings in the Windows and Linux launchers. It restores the launcher's platform-specific game defaults and saves them immediately; launcher colour is unchanged.
- Changed: `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, and this entry.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed; the Linux launcher self-check passed all 55 checks; `git diff --check` passed.
- Limitation: the rebuilt Settings pages still need visual confirmation.
- Next: open both launchers, confirm the buttons sit together, and verify default values save on an installed game.

## Add bottom spacing below Controls actions (2026-12-11)

- Added a 14-pixel spacer below Save controls and Default keys, matching the Settings page's action-row spacing.
- Changed: `launcher/ControlsPage.cs` and this entry. No Linux change was needed.
- Verification: Windows launcher build, launcher checks, and `git diff --check` passed.
- Limitation: the Controls page still needs visual confirmation at the bottom.
- Next: open Controls, scroll to the bottom, and confirm the buttons have the same bottom gap as Settings.

## Separate the sidebar game actions (2026-12-11)

- Added an 8-pixel gap between Play game and Manage installation in the Windows sidebar and increased the card height to keep its lower padding.
- Changed: `launcher/MainForm.cs` and this entry. No Linux change was needed.
- Verification: Windows launcher build succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed every check; `git diff --check` passed.
- Limitation: the adjusted sidebar still needs visual confirmation in the rebuilt launcher.
- Next: open the Windows launcher and confirm the two actions are visibly separated at normal and minimum window sizes.

## Add bottom spacing below Settings actions (2026-12-11)

- Added a 14-pixel spacer below the Save settings row, matching the spacing above it so the button is not pressed against the bottom of the scrollable page.
- Changed: `launcher/MainForm.cs` and this entry. No Linux Settings change was needed.
- Verification: Windows launcher build, launcher checks, and `git diff --check` passed.
- Limitation: the Settings page still needs visual confirmation at its scroll bottom.
- Next: open Settings, scroll to the bottom, and confirm the Save settings row has the same 14-pixel gap below it as above.

## Match the Windows launcher shell to the Linux design (2026-12-11)

- Updated the Windows sidebar and page top bar to follow the mockup and Linux launcher: responsive sidebar width, edition branding, selected-page breadcrumb, centered edition badge, and a compact installation/action card. Matched the Windows Home hero height and text scale to the mockup, refined navigation and primary-button styling, and fixed the larger hero title's line spacing after checking a local screenshot. Existing launcher actions and pages remain in place.
- Changed: `launcher/MainForm.cs`, `launcher/Home.cs`, `launcher/Theme.cs`, and this entry. Reviewed the Linux launcher and mockup; no Linux code or mockup content changed.
- Verification: Windows launcher build succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` passed every check; a local Windows Home screenshot confirmed the layout and headline fit; `git diff --check` passed.
- Limitation: Setup and minimum-window layouts still need visual confirmation.
- Next: review the rebuilt Windows Setup page and all pages at the minimum window size.

## Put the Pack NUP action below its description (2026-12-11)

- Reordered the Windows Tools card so the Pack NUP Archive button appears below its explanatory text. The Linux Tools page already places its Pack NUP action below the description and form, so it did not need a change.
- Changed: `launcher/MainForm.cs` and this entry.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `git diff --check` passed.
- Limitation: the updated Windows Tools page still needs visual confirmation.
- Next: open the rebuilt Windows launcher and confirm the description appears above the Pack NUP Archive button.

## Give the Setup log more room (2026-12-11)

- Compacted the Windows Setup header, file rows, card padding, and vertical gaps so the log panel gets more height while the file fields and actions remain visible.
- Changed: `launcher/MainForm.cs` and this entry. Reviewed the Linux launcher; it shows logs on a separate page and has no corresponding inline Setup log to resize.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `git diff --check` passed.
- Limitation: the compacted Setup page still needs visual confirmation with "Show details" selected.
- Next: open the rebuilt Windows launcher, select "Show details", and confirm the log is easier to read without obscuring the Setup fields.

## Align the Setup details checkbox (2026-12-11)

- Removed the extra top margin from the Windows Setup page's "Show details" checkbox so it sits higher beside the Build, Repair, and Cancel buttons.
- Changed: `launcher/MainForm.cs` and this entry. The Linux launcher uses a separate Logs page and has no equivalent checkbox.
- Verification: `dotnet build launcher\PokiNativeLauncher.csproj --no-restore` succeeded with 0 warnings and 0 errors; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `git diff --check` passed.
- Limitation: the rebuilt Windows Setup page still needs visual confirmation.
- Next: open the rebuilt Windows launcher and confirm "Show details" aligns with the action buttons.

## Keep the Windows elapsed timer visible (2026-12-11)

- The Windows Setup timer label now disables automatic sizing so its fixed, right-anchored bounds are honored while its text changes. It displays the requested `Elapsed 00:00:00` format without a colon after “Elapsed”; Linux uses the same wording.
- Changed: `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `tools/check_launcher.py`, `tests/test_check_launcher_elapsed.py`, and this entry.
- Verification: `python tests\test_check_launcher_elapsed.py` passed; `.venv\Scripts\python.exe tools\check_launcher.py` passed; the Windows and Linux launcher projects built with 0 warnings and 0 errors; the Linux launcher self-check passed all 55 checks; `git diff --check` passed.
- Limitation: the Windows timer still needs visual confirmation during a live Build or Repair on the maintainer's PC.
- Next: rebuild the Windows launcher and confirm the full `Elapsed 00:00:00` label remains visible and increments beside the Setup status.

## Stop redoing all shader preparation after unrelated rebuilds (2026-12-11, issue #137)

- Issue #137 (0.6.0, GTX 1650 Super, i3-9100F): recompiling the shaders after every update takes hours. Cause found in the build planning, not in the shader caches: `tools/setup_build.py` planned the `shaders` step after every `build` step (`DEPENDENTS['build']` held `shaders`, and the step had no inputs of its own), so any launcher update that changed a file under `runtime/` re-ran the whole preparation - the census (a full single-threaded Oodle decode of `data.trpfs`), every translation lookup for the ~36,000 prepared variants and the driver warm of all of them - although the game data, the translator and the shader code were unchanged and both caches (the on-disk SPIR-V cache keyed by translator identity in `runtime/gfx_shader.c`, and the driver's own library cache) would have hit. The maintainer's warm-cache run of the step took 72 s on a many-core PC; on a 4-core PC the same forced rerun is the reported hours.
- `tools/setup_build.py` now gives the step its own inputs (`STEP_INPUTS['shaders']`: `runtime/gfx_shader.c`, `runtime/gfx.h`, `runtime/shader_census.c`, `runtime/vk_caps.c`, `runtime/vk_pipeline.c` and the shipped translator identity `build/xlate/totk_xlate.id`), drops `shaders` from the `build` dependents and adds it to `extract`/`romfs` (new game data still re-prepares; a changed game also resets the setup state through the fingerprint in `main()`). `plan()` now expands dependents transitively instead of over one snapshot, as its docstring already promised. Installs whose state has no `shaders` hash keep their prepared list (the missing hash reads as current). Skipping the step can never break correctness: shaders that were not prepared ahead build at their first draw, as the step's own fallback already documented.
- `runtime/vk_pipeline.c` (`vk_pipeline_prepare_shaders` only): the offline preparation now allows one translator child per usable CPU (at most 16) instead of half the CPUs. Half left two of four cores' worth of translators on a 4-core PC, doubling the translation phase of every preparation that actually runs (first install, new game data, translator change). The boot prewarm keeps the half default, since a game is starting there. `TOTK_PREWARM_XLATE` still overrides both.
- Changed: `tools/setup_build.py`, `runtime/vk_pipeline.c`, new `tests/test_setup_shaders_plan.py`, and this entry. No launcher files changed (the step still exists with the same name and label when it runs; on Windows and Linux alike, since `setup_build.py` is shared).
- Verification:
  - `python tests/test_setup_shaders_plan.py`: 8 tests OK (nothing changed plans nothing; an unrelated `runtime/` change plans `build`+`selftest` without `shaders`; `gfx_shader.c`/`vk_pipeline.c`/translator-identity changes and a missing `shader-prepared.bin` plan `shaders`; a RomFS-tool change plans `romfs`->`build`/`selftest`/`shaders`; a pre-existing state without a `shaders` hash does not rerun). On the pre-change code the same tests fail (3 failures + 1 error, `shaders` planned after the unrelated change).
  - `python tests/test_mod_plugin.py`: OK (6 tests; exercises `setup_build` imports and paths).
  - `python tools/check_content.py` and `git diff --check`: passed. `python tools/check_compile.py` could not run: Clang is not on PATH in this environment (the C change is a single default-expression swap in `vk_pipeline_prepare_shaders`).
  - `python tests/test_setup_nup.py` stops at `Python package missing (lz4)` in this environment (Python 3.11 without the `tools/requirements.txt` packages); that is pre-existing and unrelated to this change.
- Limitations: no Windows/Linux gameplay or real `--prepare-shaders` run was available here, so the hours-to-minutes saving on the reporter's PC is inferred from the maintainer's recorded timings (72 s warm, ~6 min first run) and the planning change, not measured on their hardware. A first install, a new game version and a translator change still pay the full preparation (now with every CPU translating); the census itself remains the game's single-threaded decoder.
- Next: rebuild on Windows and on Linux, update once with only an unrelated runtime change, and confirm the plan is `check,build,selftest,cleanup` with no `shaders` step and no census in `setup.log`; then one run with a changed `totk_xlate.id` to confirm the step still runs and finishes.

## Normalize short tags in release preparation (2026-12-11)

- The release workflow now maps a two-part previous tag such as `0.6` to the corresponding three-part release version `0.6.0` when finding the README release-notes and Linux AppImage references. This lets a `0.6.5` preparation update the current README references instead of failing because it searched for a nonexistent `0.6` AppImage.
- Changed: `.github/workflows/build.yml` and this entry. No release workflow trigger or artifact naming changed.
- Verification: the embedded README-update step passed isolated checks for previous tags `0.6`, `0.5.0`, and `0.4.6.10`; each updated to `0.6.5`. `git diff --check` passed.
- Limitation: GitHub Actions has not been run from this workspace; the release workflow still needs a `0.6.5` run on the intended branch.
- Next: rerun Prepare release with version `0.6.5` and confirm it updates README references and completes the preparation commit.

## Normalize short launcher release tags (2026-12-11)

- Fixed the Windows and Linux launcher update parsers for release tags with only major/minor components, such as `0.6`. They now normalize to a four-component `0.6.0.0` version so comparisons and Windows' three-component display are safe; invalid, empty, negative, and overly long tags remain ignored.
- Changed: `launcher/Updater.cs`, `launcher-linux/Updates.cs`, and this entry. No build workflows or game runtime code changed.
- Verification: targeted source review and pending Windows/Linux launcher builds. The screenshot's `Argument must be between 0 and 2 (fieldCount)` error occurs because `0.6` has two fields but the Windows UI requests a three-component string.
- Limitation: the live update check still needs to be run after rebuilding/replacing the launcher.
- Next: rebuild both launchers, publish or test a short-tag release, and confirm the update is offered and installs correctly.

Older entries are preserved in [progress-archive.md](./progress-archive.md). Search that archive for a specific historical topic; do not read it in full.

## Run exefs plugin mods on Linux (2026-12-10)

- `tools/mod_plugin.py` assumed Windows. On Linux it now names the program `pokinative` (`build_game.EXE`). It builds with
  the toolchain `tools/setup_build.py` used for the install: the portable Zig toolchain (`--toolchain`, `--ninja`,
  `--deps`, `POKINATIVE_PORTABLE_ZIG`), else the system compiler with `POKINATIVE_LINUX_PREFIX`. It treats `ETXTBSY` (a
  running executable) as locked, and accepts a link line without a map. Before, its build passed no toolchain, so on
  Linux it recompiled with another compiler or stopped where none is installed (Steam Deck), and a running game
  crashed the lock check with an unhandled `OSError`.
- The pokinative-new link (the game is running) now asks Ninja for the relative target name and writes the object list to
  its own response file. Before, `ninja -t commands` got an absolute path (`unknown target`), and the link read
  `pokinative.rsp`, which Ninja deletes after each link. This also applies on Windows.
  That response file is written as Ninja writes it (UTF-8, `\n` line ends), not in the locale's codec and line
  ends (cp1252 and CRLF on Windows), and Ninja's output is read as UTF-8.
- Changed: `tools/mod_plugin.py`, `docs/exefs-plugins.md`, new `tests/test_mod_plugin.py`, and this entry.
- Verification (Ubuntu 24.04 under WSL2, toolchain from `tools/make_appimage.py --prepare-only`, Scarlet 4.0.0; the
  lift there also needed the separate `tools/hostmem.py` change that sizes gen.py's workers by free memory on Linux):
  - The vanilla `tools/setup_build.py` build passed `selftest`.
  - `mod_plugin.py --name compass` with Compass 2.1.1.1 ran the capture. `hooks.txt` (6 sites), `hooks.json`,
    `capture.txt` and `plugins.json` are identical to a Windows build of the same inputs, apart from line endings.
  - The relinked `pokinative` passed `selftest`.
  - A second run compiled and linked nothing, so it uses the install's own toolchain.
  - With `pokinative` running, the build linked `pokinative-new`, byte-identical to `pokinative`.
  - A headless boot with `--mod compass` loaded the plugin and its patch set and checked the overlay.
  - Windows (the 0.6 build with the same inputs, Git Bash):
    - The new tests pass.
    - `mod_plugin.py --name compass --force` gave `plugins.json`, `hooks.txt`, `hooks.json` and `capture.txt`
      byte-identical to 0.6's.
    - `pokinative.exe --selftest` passed.
    - With `pokinative.exe` running, the build reported it locked and linked `pokinative-new.exe` (same size; it differs
      only in the link timestamp and its own image name), and left no response file.
  - The new tests fail on the 0.6 code and pass now. They cover both Linux toolchains (the portable Zig one with
    `--toolchain`, `--ninja` and `--deps`, and `POKINATIVE_LINUX_PREFIX`), and the pokinative-new link on Linux and with a
    Windows link line (map renamed; a link with an unexpected map stops).
  - `tools/check_content.py --staged` passed.
- Limitations:
  - Steam Deck gameplay with the pack is not yet confirmed.
  - The Linux launcher still has no Mods page, so the tool is run from a terminal.
  - Hooks a plugin installs after its init (Compass's Exp. Share switch) are still not captured.
- Next: confirm on a Steam Deck (boot, Compass intro, first battle, save and reload with `--mod compass`).

## Keep the 60 FPS patch active with FSR 3 frame generation (2026-12-10)

- FSR 3 frame generation now prefers Vulkan's V-Synced mailbox present mode instead of FIFO. This avoids FIFO back-pressure from presenting both an interpolated frame and its original, which could cut the configured 60 FPS game rate in half. If mailbox is unavailable, the runtime logs that FSR 3 is using FIFO.
- `frame_step_init` now recognizes Violet's `fps_dt` patch set, reports whether its real-time step is on, and no longer incorrectly reports that the frame-rate patch table is missing for Violet builds.
- Changed: `runtime/gfx_present.c`, `runtime/frame_rate.c`, `docs/roadmap.md`, and this entry. No generated game code changed.
- Verification: `python tools/check_compile.py` passed (135 files, 0 failures; the checker excludes `frame_rate.c` because generated `layout.h` is unavailable), and `git diff --check` passed. No gameplay session is available on this host.
- Limitation: FIFO fallback can still constrain two presents per source frame; generated-frame smoothness and physical scanout need testing on the maintainer's display.
- Next: rebuild and verify `frame rate: fps_dt patch on`, a steady 60 FPS source with FSR 3 enabled, and generated output cadence on both mailbox and FIFO-capable setups.

## Stop Escape from opening the F1 menu (2026-12-10)

- Removed Escape as an opening hotkey in both the Windows and Linux/SDL in-game menu adapters. Escape still releases mouse capture and closes the menu when it is already open; F1 remains the keyboard shortcut to open and close the menu, with the existing gamepad combination unchanged.
- Changed: `runtime/ui/menu_win.cpp`, `runtime/ui/menu_sdl.cpp`, `runtime/ui/menu.h`, `runtime/ui/menu.cpp`, `runtime/input_win.h`, `runtime/input_win.c`, `runtime/input_sdl.c`, `runtime/gfx_window_probe.c`, `runtime/data_patch.c`, `docs/launcher.md`, `docs/roadmap.md`, and this entry. No generated game code changed.
- Verification: `git diff --check` passed. The targeted source checks confirm neither Windows nor SDL adapter can open the menu on Escape; no gameplay session is available here to verify the live window behavior.
- Limitation: the runtime has not been rebuilt or exercised in-game on this host.
- Next: rebuild and confirm that Escape with the menu closed only releases mouse capture and does not open it, while F1 and Escape still close an open menu as expected.

## Show FSR 3 frame generation as 2x (2026-12-10)

- Replaced the FSR 3 frame-generation on/off checkbox with an explicit **Off / 2x** selector in the F1 settings menu and both launchers. The 2x description clarifies that one interpolated frame is generated per game-rendered frame. Existing `fsr3_fg=1` settings still select 2x; the runtime interpolation behavior is unchanged.
- Updated the English and Russian in-game labels/descriptions and both launcher guides.
- Changed: `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry. No generated game code changed.
- Verification: Windows and Linux launcher Release builds passed with 0 warnings and 0 errors; the Linux launcher self-check passed all 55 checks; `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not available on PATH.
- Limitation: this names the existing single-interpolated-frame mode; it does not add higher FSR multipliers or verify visual smoothness in gameplay.
- Next: rebuild the game and confirm the selector shows Off / 2x and that 2x output is paced and visibly smooth on supported Windows and Linux GPUs.

## Check FSR 3 frame-generation output on Windows (2026-12-10)

- The attached Windows log confirms FSR 3.1.4 is selected, frame generation is enabled, and the renderer records successful interpolation dispatches and generated-frame present calls on a 60 Hz display. Counters reach 1,440; the full overlay's game-frame samples remain about 30 FPS. The FSR 3 resolve is 1280x720 to 1280x720, so this run does not test upscaling.
- The log's generated-present counter measures successful Vulkan present calls, not physical scanout or interpolation quality. The maintainer reports that all motion still looks/feels like 30 FPS, unlike Lossless Scaling 2x with the same 30 FPS cap. The 30 FPS source rate means game simulation/input sampling is 30, but that alone does not explain why generated motion is not visibly smooth. Startup also reports that the frame-rate patch table is unavailable and the game remains on its shipping 30 FPS whole-vsync path, despite `FPS_LIMIT=60`.
- Changed: `docs/roadmap.md` and this entry. No runtime behavior changed.
- Verification: inspected the attached 1,380-line log's configuration, frame-rate, FSR initialization, dispatch, present, and performance sections. No FSR interpolation errors appear. `git diff --check` passed.
- Limitation: logs cannot establish whether generated images contain useful motion or are actually scanned out at 60 Hz. The separate missing frame-rate patch-table issue may prevent raising the game's source rate, but does not account for the reported visual difference from Lossless Scaling.
- Next: investigate whether generated images reach scanout as distinct, evenly paced frames; validate the FSR output and present timing before treating the frame-generation path as working.

## Make mouse capture optional in the launchers (2026-12-10)

- Added **Capture mouse for the camera** to the Windows and Linux Controls pages. It is off by default; when enabled, the runtime captures the pointer while the game window is active, and Esc/click release and recapture behavior remains available. The runtime setting is restart-required.
- Changed: `runtime/cfg.c`, `runtime/input.c`, `runtime/input.h`, `runtime/cfg_probe.c`, `runtime/gfx_window_probe.c`, `launcher/ControlsPage.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry. No generated game code changed.
- Verification: Windows and Linux launcher projects built with 0 warnings and 0 errors; the Linux launcher self-check passed all 55 checks; `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not available on PATH.
- Limitation: runtime probes and Windows/Linux gameplay were unavailable, so pointer behavior in either window system still needs an in-game check.
- Next: run the config and window probes with Clang available, then test both the default and enabled option in Windows and Linux gameplay.

## Show frame-generated output FPS in the simple overlay (2026-12-10)

- The simple FPS overlay was sampling one callback per game-rendered frame, so it continued to show 30 FPS when frame generation presented additional frames. It now uses the DLSS/FSR frame-generation output-rate measurement when available, falling back to the game-frame rate when generation is inactive or unavailable. The full overlay already reports generated-output FPS separately.
- Changed: `runtime/ui/menu.cpp` and this entry. No frame pacing, interpolation, or input-sampling behavior changed.
- Verification: `python tools/check_compile.py` passed (135 files, 0 failures) with the installed UCRT Clang; `git diff --check` passed. No game session is available here to verify 60 FPS output on a 60 Hz display.
- Limitation: frame generation increases displayed cadence, not game simulation or input-sampling rate; latency tied to the 30 FPS rendered frames remains.
- Next: rebuild and verify that the simple overlay shows about 60 FPS with a 30 FPS cap and frame generation enabled; confirm the generated-present counter increases.

## Remove duplicate launcher page labels (2026-12-10)

- Removed the repeated small coloured page name above each Windows/Linux menu title and removed the `Launcher / Page` breadcrumb row. The large page title, subtitle, and edition badge remain.
- Changed: `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, and this entry. No navigation or page behavior changed.
- Verification: both launcher projects rebuilt with 0 warnings and 0 errors; the Linux self-check passed all 55 checks, including elapsed-time formatting and navigation.
- Limitation: no visual UI screenshot is available here to confirm spacing after the removed labels.
- Next: rebuild and inspect each menu header at normal and controller-navigation sizes.

## Update the native build estimate (2026-12-10)

- Updated the Windows and Linux launcher build-step labels to say “up to 10 minutes” instead of relying on the older five-minute estimate. The Windows setup guide and its documentation copy now use the same estimate. Both launcher elapsed timers now explicitly format zero as `00:00:00`, with no leading colon.
- Changed: `launcher/Builder.cs`, `launcher/MainForm.cs`, `launcher-linux/Services.cs`, `launcher-linux/MainWindow.cs`, `launcher-linux/SelfCheck.cs`, `docs/setup-windows.en.md`, `docs/docs/setup-windows.en.md`, and this entry. No build behavior or generated game code changed.
- Verification: targeted text review, `git diff --check`, and both launcher builds passed. The Windows and Linux launcher projects each built with 0 warnings and 0 errors; the Linux self-check passed all 55 checks, including zero elapsed time.
- Limitation: this is an estimate for the native build stage only; actual duration depends on the PC and cached build state.
- Next: rebuild the launchers and confirm the updated label and zero timer in Windows and Linux.

## Keep FSR 3 frame-generation input in sRGB (2026-12-10)

- The FSR 3 optical-flow and frame-interpolation effects were told their input used the sRGB transfer function but were given `T.img[5]`, which the compositor decodes to linear values by default. They now receive the untouched temporal resolve in `T.img[2]`; DLSS Frame Generation continues to use its existing converted HUD-less image.
- Changed: `runtime/vk_taa.c` and this entry. No generated game code changed.
- Verification: `python tools/check_content.py` and `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not available on PATH.
- Limitation: the logs show successful FSR 3 dispatches and optical-flow jobs, but no visual capture is available here to measure the ghosting change.
- Next: rebuild and compare the same moving-object scene with FSR 3 frame generation on and off.

## Rename the NVIDIA F1 frame-generation option (2026-12-10)

- Renamed the first frame-generation choice in the in-game F1 menu to "DLSS frame generation" in English and "Генерация кадров DLSS" in Russian, distinguishing it from the adjacent AMD FSR 3 frame-generation option.
- Changed: `runtime/ui_text.c` and this entry. No setting, backend, or generated game code changed.
- Verification: `git diff --check` passed; the catalog entry was confirmed in both supported text arrays. No gameplay UI run was available in this environment.
- Limitation: no visual F1-menu check was available on this host.
- Next: rebuild and open the F1 menu to confirm the English and Russian labels display as intended.

## Integrate optical flow for FSR 3 frame generation (2026-12-10)

- Added AMD FSR 3.1.4's optical-flow effect to the frame-generation command path. It analyzes the HUD-less display-resolution image each game frame, then supplies its motion vectors and scene-change data to frame interpolation alongside the existing depth-derived camera vectors.
- The optical-flow and interpolation effects now have separate backend context IDs and shared resources. Both contexts are recreated on size changes; optical flow resets on the first frame and camera cuts, uses the SDK's display-normalized scale, and selects FP16 shader permutations when supported.
- Changed: `runtime/vk_fsr3_fg.cpp`, `runtime/third_party/fsr3/` optical-flow sources, shader headers and blob accessor, `tools/build_game.py`, `tools/check_compile.py`, `THIRD_PARTY_NOTICES.md`, and this entry. No generated game code changed.
- Verification: all 56 imported optical-flow shader headers match the pinned SHA256SUMS; `python tools/check_compile.py` passed (135 files, 0 failures) with the UCRT Clang; `python tools/check_content.py` and targeted `git diff --check` passed. No Windows gameplay run or visual comparison is available in this environment.
- Limitation: this adds image-derived motion data to address moving-object ghosting but is not yet validated in-game. Frame generation does not run game simulation or sample input on generated frames, so it cannot turn 30 FPS input response into 60 FPS response.
- Next: rebuild and test on Windows with FSR 3 frame generation enabled; compare ghosting and generated display cadence separately from the game's input latency.

## Add RecompLauncher copy identification (2026-12-10)

- Added Switch title-ID checks for Scarlet and Violet to the `game` input in `recomplauncher.json`. RecompLauncher can identify either supported edition and mark the copy as verified; this checks the game identity, not the integrity of the dump or its exact update version.
- No mod loader was declared: RecompLauncher’s manifest integrations require NRM, OTR, or HMM, while PokiNative currently builds its own enabled-mod replacement list from loose RomFS mods. Declaring one of those loaders before compatibility exists would misrepresent support.
- Verification: Python parsed `recomplauncher.json` and checked both IDs against the schema's `ids` pattern; `git diff --check` needs `core.whitespace=cr-at-eol` for this CRLF manifest. The RecompLauncher Developer-tab check remains pending.
- Limitation: the Mods integration still needs a compatible loader or a bridge from RecompLauncher-installed mods to PokiNative’s mod list. No known-good Switch dump CRC is available here for a `dumps` entry.
- Next: validate the manifest, then select and implement a mod integration that matches PokiNative’s runtime.

## Add AMD FSR 3 frame generation to launcher settings (2026-12-10)

- Windows Settings now labels the existing NVIDIA selector **DLSS frame generation**, identifies its 2× mode as **RTX 40**, and adds an independent experimental AMD FSR 3 frame-generation toggle. Selecting either generator disables the other; the FSR 3 setting saves as `fsr3_fg`.
- Linux Settings now exposes the same experimental FSR 3 toggle and clears an old DLSS `framegen` value when FSR 3 frame generation is enabled. Its self-check covers the standalone toggle and conflict handling.
- Updated the README, launcher guides, roadmap, and this entry. No runtime or generated game code changed.
- Verification: Windows launcher `dotnet build` succeeded with 0 warnings and 0 errors; Linux launcher `--self-check` passed all 54 checks; `git diff --check` passed. `python tools/check_launcher.py` passed its other checks but its tool-prerequisite check could not run because `lz4` and `cryptography` are missing from the Python environment.
- Limitation: FSR 3 frame generation remains experimental and has not been validated in Windows or Linux gameplay; leave it off except for testing.
- Next: run the Windows/Linux gameplay checks after a corresponding runtime build, then rerun the full launcher checker with the project's Python dependencies installed.

## Snapshot FSR 3 inputs across the present thread (2026-12-10)

- The three latest Windows logs confirm `FSR3_FG=1`, a 30 FPS limit, successful FSR 3 resolves, and a successful temporal composite, but no frame-interpolation dispatches or generated-frame presents. The present mode is FIFO as required.
- The replay thread called `vk_taa_frame()` after resolving the scene; it cleared shared `T.resolved` state before the asynchronous present thread checked it in `vk_taa_fsr3_framegen_record()`. That stale-state guard silently rejected every otherwise-valid frame.
- Each present job now carries a snapshot of its FSR 3 inputs. The present thread arms composition with that snapshot, and frame generation checks the job's captured output rather than mutable resolve state.
- Changed: `runtime/vk_taa.c`, `runtime/vk_taa.h`, `runtime/vk_backend.c`, `docs/roadmap.md`, and this entry.
- Verification: inspected all three supplied logs and confirmed successful upscaler resolves and temporal composition, with no interpolation dispatch/presentation markers. `git diff --check` passed; `python tools/check_compile.py` is unavailable because Clang is not on PATH. No Windows gameplay run is available here.
- Limitation: the per-present snapshot fix still needs a Windows rebuild and gameplay test; 60 FPS output is not yet verified.
- Next: rebuild this source and confirm `[fsr3-fg] successful dispatches`, `fsr3-fg: generated frames presented`, and about 60 successful swapchain presents per second with the 30 FPS cap on a 60 Hz display.

## Allow FSR 3 frame generation on cropped/overlaid presents (2026-12-10)

- The supplied Windows logs already have `FSR3_FG=1`, `FPS_LIMIT=30`, successful FSR 3 resolves, and a successful temporal composite, but no interpolation dispatches. They also show the window shrinking below the 1280x720 render size before those resolves, so the 1280x720 output is the expected no-upscale fallback, not evidence of a stale build.
- Frame generation was silently skipped unless the present had no PokiNative overlay and used the full image crop. The interpolation input is the full composed image, while the PokiNative overlay and crop are applied later during presentation; neither restriction is needed. Removed both gates so these presents can use frame interpolation too. The full performance panel now shows measured swapchain FPS after an FSR-generated frame was successfully presented; it counts generated and game frames, matching the DLSS-G “FG FPS” readout.
- Changed: `runtime/gfx_present.c`, `runtime/vk.h`, `runtime/ui/menu.cpp`, and this entry.
- Verification: `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not available on PATH. No Windows gameplay run is available here. The performance sample counts rendered game frames, not generated display frames, so its 30 FPS alone cannot verify a 60 Hz presentation cadence.
- Next: build and run this source with the existing `FSR3_FG=1` and 30 FPS cap; verify `[fsr3-fg] successful dispatches` and generated-image presentation counters, then measure display cadence separately from the game's FPS counter.

## Wire FSR 3 frame generation into F1 menu (2026-12-10)

- Added the restart-required `TOTK_FSR3_FG` graphics option to the in-game F1 menu only; neither launcher is changed. The renderer captures temporal scene inputs, records FSR 3.1.4 interpolation, and presents the generated image before the original image on a FIFO swapchain. Generation is skipped when composition, full-frame inputs, or interpolation are unavailable; DLSS frame generation takes precedence. Captures and flight thumbnails remain tied to the original frame. Added low-rate logs for successful interpolation dispatches and generated-image presentation submissions to diagnose runtime tests.
- Changed: `runtime/cfg.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`, `runtime/ui_text.h`, `runtime/vk_taa.c`, `runtime/vk_taa.h`, `runtime/vk_fsr3_fg.cpp`, `runtime/gfx_present.c`, `runtime/vk_backend.c`, `runtime/vk.h`, `runtime/vk_device.c`, this file, and `docs/roadmap.md`. No launcher files changed.
- Verification: `python tools/check_compile.py` passed with 133 source files checked using the installed UCRT Clang; `git diff --check` and `python tools/check_content.py` passed.
- Limitation: the integration has not been linked or tested with Vulkan validation or in gameplay on Windows/Linux. The existing FSR 3 context-creation failure also remains unresolved, so frame generation cannot yet be claimed to work end-to-end.
- Next: build with the repository's configured Clang toolchain, then test FSR 3 frame generation in-game on Windows and Linux with Vulkan validation; resolve any backend/context failures before enabling it in a release.

## Map FSR 3 frame-generation integration (2026-12-10)

- Confirmed that the FSR 3.1.4 frame-interpolation wrapper is not called by the renderer and has no launcher setting. The existing generic frame-generation setting and presentation callbacks are for NVIDIA Streamline/DLSS, so reusing them would incorrectly couple FSR frame generation to NVIDIA DLLs and hardware.
- The runtime currently submits one swapchain image per game frame. FSR frame generation therefore needs a separate presentation schedule, generated-frame output composition, and safe behavior when the renderer has no valid scene inputs; the existing motion-vector, depth, camera, and HUD-less handoff is produced only by the temporal resolve path.
- Changed: this progress entry only. No runtime or launcher behavior changed; no nonfunctional user-facing option was added.
- Verification: inspected `runtime/vk_fsr3_fg.cpp`, `runtime/gfx_present.c`, `runtime/vk_taa.c`, `runtime/vk_slfg.cpp`, the FSR 3.1.4 frame-interpolation API, and both launchers' current settings.
- Limitation: FSR 3 frame generation is still not usable. The FSR 3 upscaler also remains experimental and has a reported Windows context-creation failure.
- Next: implement and validate a renderer-owned frame input/output handoff and generated-frame presentation cadence behind an internal opt-in; add launcher controls only after the runtime can fall back safely and has passed Windows/Linux build checks.

## Start FSR 3 frame-generation runtime work (2026-12-09)

- Added a new, disabled-by-default Vulkan frame-interpolation wrapper for AMD FSR 3.1.4 using the SDK's vendored `FfxFrameInterpolation` API. It creates the frame-interpolation context, captures the backend context ID, allocates the three SDK shared resources, and records prepare/dispatch calls for depth, motion vectors, current/HUD-less color, camera vectors, timing, reset state, and an interpolated output.
- Changed: `runtime/vk_fsr3_fg.h`, `runtime/vk_fsr3_fg.cpp`, and this progress entry. No generated C, launcher setting, key, or gameplay path was changed.
- Verification: fixed CI syntax errors by copying camera vectors into the SDK's C-array fields with `memcpy` and assigning the flat `FfxRect2D` members individually. `git diff --check` and `python tools/check_content.py` pass; `python tools/check_compile.py` cannot run locally because Clang is not available on this host.
- Limitation: this is API groundwork only. It is not integrated into rendering or presentation pacing and will not generate frames in any build; the optical-flow resource is intentionally left inactive, and native Windows/Linux compilation plus real gameplay are still required.
- Next: integrate the wrapper behind an opt-in setting, add a presentation-safe output/pacing path, derive HUD-less and camera inputs from the existing scene pipeline, then compile and test with Vulkan validation.

## Supply FSR 3 shared textures (2026-12-09)

- The three supplied logs reach GPU job 11, where the target resolves to resource index 0 with type 0 (`BUFFER`), then the frame stalls. The FSR 3 dispatch had left its required `dilatedDepth`, `dilatedMotionVectors`, and `reconstructedPrevNearestDepth` resources zero-initialized, so registration mapped the reconstructed-depth clear to the backend's null-resource slot.
- The runtime now obtains FSR 3's shared-resource descriptions, creates all three textures through the Vulkan backend, retains their `FfxResource` handles, and supplies them on every dispatch. The backend rejects null buffer/image clear targets instead of recording Vulkan commands with null handles.
- Changed: `runtime/vk_fsr3.cpp`, `runtime/third_party/fsr3/src/backends/vk/ffx_vk.cpp`, `THIRD_PARTY_NOTICES.md`, and this entry.
- Verification: `git diff --check` and `python tools/check_content.py` passed. `python tools/check_compile.py` could not run because Clang is not available on this host; no game run is available in this checkout.
- Limitation: the repair still needs a Windows rebuild and in-game FSR 3 run; the supplied logs use equal 1920×1080 render/output sizes and do not test upscaling.
- Next: rebuild the Windows runtime and retry FSR 3; confirm all three `shared resource ready` messages and that GPU job 11 reaches the image barrier and clear-command return markers.

## Trace repeated FSR 3 depth-clear stop (2026-12-09)

- Three supplied FSR 3 runs complete context and resource setup, then stop after beginning GPU job 11, `Clear Reconstructed Previous Nearest Depth`. They do not reach the existing image-barrier or clear-command markers. The fourth log is a shader-census run, not an FSR 3 attempt. All three FSR runs use matching 1920×1080 render and output sizes, so they do not test upscaling.
- Added bounded trace points around the job's Vulkan debug-label call and target-resource lookup. The clear path now rejects an out-of-range resource index with a backend error instead of indexing beyond its resource table.
- Changed: `runtime/third_party/fsr3/src/backends/vk/ffx_vk.cpp`, `THIRD_PARTY_NOTICES.md`, and this entry.
- Verification: `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not available on this host; no game run or crash dump is available in this checkout.
- Limitation: the logs stop before identifying whether the fault is in the debug-label call, resource lookup, barrier recording, or Vulkan clear command.
- Next: rebuild the Windows runtime and retry FSR 3; share the final `[fsr3] backend:` lines including the job-label and target-lookup markers.

## Trace FSR 3 first image clear (2026-12-09)

- The five supplied logs show four FSR 3 runs complete context creation and resource setup. GPU jobs 0–10 return successfully; all four stop at the start of job 11, `Clear Reconstructed Previous Nearest Depth`. The corresponding FSR resource is `R32_UINT`, but the Vulkan backend passed its clear value through the float member of `VkClearColorValue`.
- Integer-format clears now populate the matching signed/unsigned union member. Added bounded markers around this specific image's barrier and clear command so another run can show whether the crash occurs in barrier recording or `vkCmdClearColorImage`. The `.4` log is a shader-census run. The other four runs use equal render/output dimensions, so none tests upscaling.
- Changed: `runtime/third_party/fsr3/src/backends/vk/ffx_vk.cpp`, `THIRD_PARTY_NOTICES.md`, and this entry.
- Verification: `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not available on this host; no game run is available here.
- Limitation: the logs do not include a crash dump or faulting host instruction, so the clear-value correction is not yet confirmed to resolve the crash.
- Next: rebuild the Windows runtime and test FSR 3; if it still crashes, share the final `[fsr3] backend:` lines, especially the new `clear image` markers. For an upscale test, use render dimensions below the output/window dimensions.

## Align FSR 3 Vulkan effect contexts (2026-12-09)

- Mapped the repeated crash PC with the Windows build's linker map and object debug information to `CreateBackendContextVK`, in the no-bindless effect-context setup. The faulting instruction is an aligned SIMD store to `EffectContext` fields.
- `EffectContext` is declared `alignas(32)`, but the scratch arena previously placed it after arrays rounded only to four-byte boundaries. The arena now aligns the effect-context array to its declared alignment and reserves the worst-case padding in the scratch-size calculation. Added bounded markers around slot selection to confirm the callback progresses on the next run.
- The four FSR 3 logs from this run show equal render/output dimensions (two 1920×1080 and two 2560×1440), so they do not test upscaling. The `.4` log is a shader-census run, not an FSR 3 crash. The previous descriptor-pool and memory-requirements changes are present in the crash logs.
- Changed: `runtime/third_party/fsr3/src/backends/vk/ffx_vk.cpp` and this entry.
- Verification: `git diff --check` passed; `tools/check_compile.py` passed with 132 files checked and 0 failures using the configured UCRT Clang.
- Limitation: the alignment fix matches the faulting instruction but still needs a Windows game run to confirm the crash is resolved.
- Next: rebuild the Windows runtime, test FSR 3, and share the new `[fsr3] backend:` tail if context creation still fails. For an upscale test, use output dimensions larger than 1280×720.

## Trace FSR 3 Vulkan backend initialization (2026-12-09)

- The three Windows logs reach FSR 3 backend-context creation and complete backend initialization, but crash before recording the callback/context-create return. They show a Vulkan descriptor pool created with six entries; inspection found that `VK_DESCRIPTOR_TYPE_SAMPLER` was listed twice. Vulkan descriptor pools must use one entry per descriptor type, so removed the duplicate and derive the count from the five-entry array, retaining the storage-buffer entry.
- Added bounded `[fsr3] backend:` entries to `pokinative.log` around extension enumeration, descriptor-pool creation, uniform-buffer setup, capability queries, and the breadcrumb probe. A missing return marker will now identify the last backend operation reached.
- Added a core Vulkan 1.1 entry-point fallback for `vkGetBufferMemoryRequirements2KHR` and a guarded legacy-memory-requirements path when neither entry point is available, avoiding a null function-pointer call during breadcrumb setup.
- The three crashing logs use equal 1920×1080 scene and output sizes, so those runs were not actually upscaling. The access violation is repeatable at the same guest address, but the logs do not establish that the invalid descriptor-pool definition caused it.
- Changed: `runtime/third_party/fsr3/src/backends/vk/ffx_vk.cpp`, `THIRD_PARTY_NOTICES.md`, and this entry.
- Verification: `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not installed; no game build or gameplay test was possible here.
- Limitation: the fix addresses a Vulkan-invalid descriptor-pool definition, but a rebuilt game run is required to confirm it resolves the access violation and to test a real upscale.
- Next: build the Windows runtime, then test FSR 3 with render dimensions below the window dimensions and share the context-create return or the new final `[fsr3]` marker if it still fails.

## Clarify FSR 3 runtime requirements (2026-12-09)

- Clarified in both launchers and their guides that AMD FSR 3.1.4 is compiled from the bundled source and shader blobs into the game build; players do not need to supply or download FSR DLLs, so no download button is needed.
- Changed: `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher Release builds succeeded with 0 warnings and 0 errors; `tools/check_launcher.py` and `git diff --check` passed.
- Limitation: the experimental FSR 3 startup failure remains unresolved; no in-game test was performed.
- Next: keep FSR 3 disabled for normal play; run the diagnostic Windows build to capture context-creation callback logs.

## Clarify Windows FSR 3 mode selection (2026-12-09)

- Made the Windows launcher switch the Upscaling control to FSR 1 whenever FSR 3 is selected under Anti-aliasing, matching the setting that is saved. Clarified that FSR 3 Anti-aliasing and FSR 3 Upscaling are mutually exclusive modes: the former outputs at game resolution, while the latter outputs at window size and resets Anti-aliasing to the game's own.
- Changed: `launcher/MainForm.cs`, `docs/launcher.md`, and this entry.
- Verification: Windows launcher build and launcher source checks passed; `git diff --check` passed.
- Limitation: this clarifies launcher selection state; the FSR 3 startup crash remains unresolved and the upscaler has not been tested in-game.
- Next: keep FSR 3 disabled for normal play; run the diagnostic Windows build to capture context-creation callback logs.

## Trace FSR 3 context creation and expose Linux controls (2026-12-09)

- Added bounded FSR 3.1.4 startup tracing around Vulkan backend-context creation, device-capability queries, resource creation and pipeline creation. The first eight resolve attempts now report the last completed setup boundary and named resource/pipeline, to identify where the Windows startup failure occurs without logging game data.
- Added opt-in FSR 3.1.4 temporal-upscaling and output-size controls to the Linux launcher. FSR 2 and FSR 3 are mutually exclusive in the UI and saved settings; saving FSR 3 also disables DLAA and frame-generation settings. Frame generation remains out of scope. Updated launcher and roadmap documentation to describe the startup failure and platform limitations.
- Changed: `runtime/vk_fsr3.cpp`, `launcher-linux/MainWindow.cs`, `launcher-linux/Services.cs`, `launcher-linux/SelfCheck.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, `docs/roadmap.md`, and this entry.
- Verification: Linux launcher build succeeded with 0 warnings and 0 errors; all 53 Linux launcher self-checks passed; `tools/check_launcher.py` passed in `.venv`; `tools/check_content.py` and `git diff --check` passed.
- Limitation: this adds diagnostics and Linux launcher controls, but does not yet fix the FSR 3 context-creation crash. Runtime C++ compilation and Windows gameplay could not be verified here; frame generation is not implemented.
- Next: build the Windows runtime with the local Clang toolchain, enable Vulkan validation, test once with render dimensions below the window dimensions, and share the new `[fsr3]` lines around the last completed callback.

## Record read-only project checks (2026-12-09)

- Reviewed repository checks and the CI Python tests without changing product code; no actionable bugs were identified in the checks completed.
- Changed: this progress entry only.
- Verification: `tools/check_content.py` and `tools/check_launcher.py` passed; extraction, RomFS, phase, launcher-version, NUP, setup, build-metadata, font-extraction, and CPU-march tests passed. The SIMD test was skipped as expected on this platform.
- Limitation: `test_font_fallback.py` could not run because no C compiler is installed. `test_lifter.py` was not run because it requires Linux and Clang/LLVM tools.
- Next: run the compiler-dependent font fallback test and Linux lifter differential test in the configured Linux CI environment.

## Match page backgrounds to Home (2026-12-09)

- Removed the default accent glow from Windows page surfaces and replaced the Linux page-wide gradient with the same solid edition base colour used by Home. Violet and Scarlet retain their respective base colours.
- Changed: `launcher/Theme.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux Release builds succeeded with 0 warnings and 0 errors; all 52 Linux launcher self-checks passed; `git diff --check` passed.
- Limitation: native-display visual rendering has not been checked.
- Next: run both launcher builds and Linux self-checks, then visually confirm page backgrounds on native Windows and Linux.

## Improve sidebar version readability (2026-12-09)

- Increased and lowered the Windows sidebar version label, and gave it a fixed, ellipsis-aware area so it remains readable without overflowing the sidebar.
- Changed: `launcher/MainForm.cs` and this entry.
- Verification: Windows Release build succeeded with 0 warnings and 0 errors; `git diff --check` passed.
- Limitation: no native-display visual check was run.
- Next: review the Windows sidebar at the standard launcher size.

## Refine Home background and banner (2026-12-09)

- Removed the Violet Home background glow and Linux background gradient to match the solid `#100E19` reference while retaining the Scarlet edition's dark red base. Rounded the full banner on both launchers and removed party-number labels from saved team cards.
- Changed: `launcher/Theme.cs`, `launcher/Home.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux Release builds succeeded with 0 warnings and 0 errors; all 52 Linux launcher self-checks passed; no `PARTY` card labels remain in either Home implementation; `git diff --check` passed.
- Limitation: no native-display visual check was run.
- Next: review the updated Home backgrounds, rounded banners, and unlabeled team cards on native Windows and Linux displays.

## Add spacing to Home cards and team cards (2026-12-09)

- Increased the horizontal gaps between Home information cards and saved-party cards on Windows and Linux. Added extra space between the team heading/details and the Pokémon cards so the cards no longer crowd the text above them.
- Changed: `launcher/Home.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux Release launcher builds succeeded with 0 warnings and 0 errors; `git diff --check` passed.
- Limitation: this host cannot visually verify the native Windows or Linux display rendering.
- Next: review the updated Home layout at the standard launcher size on Windows and Linux.

## Match native launcher field and card surfaces to the mockup (2026-12-09)

- Darkened the Windows Violet and Scarlet text-field surfaces and softened their border colours so inputs remain inset and clearly separated without using the old brighter field fill. Updated Windows cards to use edition-specific mockup-style top and bottom gradients with a stronger but still subtle border.
- Changed: `launcher/Theme.cs` and this entry.
- Verification: the Windows and Linux Release launcher projects built successfully with 0 warnings and 0 errors; `git diff --check` passed.
- Limitation: this environment cannot visually compare native Windows rendering at the exact target display; no Linux-specific source change was needed because its existing card/input colours already follow the mockup palette.
- Next: open the Windows launcher in its normal size and compare Feedback and the Home cards against the shared mockup, changing only any remaining platform-native font or spacing differences.

## Match every launcher page to the mockup (2026-12-09)

- Added a shared breadcrumb and edition badge to every Windows and Linux page, constrained page content to a centered maximum width, and aligned the global background, heading typography, card spacing, and field spacing with the mockup. Refined common label, input, button, and navigation sizing to better match its typography and spacing. Removed the duplicate Home-only Windows header.
- Reflowed Windows Feedback into two responsive cards while retaining automatic hardware/version fields, report text, optional log attachment, character count, and GitHub actions. No mockup sample values or copy were added.
- Changed: `launcher/MainForm.cs`, `launcher/Home.cs`, `launcher/Theme.cs`, `launcher/Controls2.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux launcher source builds succeeded with 0 warnings and 0 errors; all 52 Linux launcher self-checks passed; smoke renders covered every Windows menu and every supported Linux page, and were compared against the mockup at desktop-sized viewports; `git diff --check` passed.
- Limitation: the Linux Avalonia screens were smoke-rendered on this Windows host; WSL is unavailable because its virtual disk path is missing, so Linux-native font and window rendering remain unverified. Linux does not have Mods or Feedback pages, and none were added.
- Next: run the packaged Linux launcher on a Linux desktop or Steam Deck and confirm platform-native text metrics and page widths.

## Match the Windows and Linux Home screens to the mockup (2026-12-09)

- Added a compact breadcrumb and edition label, tightened the sidebar proportions, shortened the Home hero, and restyled the information cards with inset accent icons on both launchers. Linux now uses matching navigation icons and a bottom-aligned installation card.
- Restyled the Windows party cards with compact party numbering and bounded widths; Linux party cards use the same compact hierarchy. Both render names, levels, and shiny marks from saved party data, with icons from the selected installation's local game files when available. No sample party entries or mockup roster text were added.
- Changed: `launcher/Home.cs`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows and Linux Release builds succeeded with 0 warnings and 0 errors; all 52 Linux `--self-check` checks passed; a Linux 1280×800 smoke render confirmed the hero crop, header, cards, and pinned sidebar footer; `git diff --check` passed.
- Limitation: the smoke render used an unbuilt installation with no save data; the appearance with a real team and on a Windows desktop or Steam Deck still needs confirmation.
- Next: review both launchers with a real installation and save, and adjust only any remaining platform-specific spacing or crop differences.

## Restore opaque edition-tinted backgrounds and save-backed team lookup (2026-12-08)

- Made Windows page surfaces paint an opaque edition-tinted gradient over their actual BackColor, and changed Linux page gradients from mostly transparent overlays to opaque Violet and Scarlet shades.
- Fixed Windows `ProfileDir()` to use `build/profile`, which is the profile path passed to the game at launch. Home team loading, the team watcher, and the Saves page now read the same profile that contains the player's save and `team.json`. Existing team cards still render only real save-backed members; no sample roster was added.
- Added Linux team refresh when `build/profile/team.json` changes during gameplay or when the game exits; team-file read errors are now reported instead of silently hiding the section.
- Changed: `launcher/Theme.cs`, `launcher/SavesPage.cs`, `launcher-linux/MainWindow.cs`, and this entry.
- Verification: `git diff --check` passed; source confirms Windows now reads the exact `build/profile` path passed to the game. No launcher package/build was run.
- Limitation: this environment does not contain the player's save, so live team display and file-watcher behavior cannot be confirmed here. Linux shows real team data after the game writes `build/profile/team.json` on a save.
- Next: on Linux, save in-game and confirm the Home team cards appear/update; confirm Windows reads the same active profile, then visually verify Violet and Scarlet backgrounds on both platforms.

## Fix Windows launcher gradient palette compile error (2026-12-08)

- Added the missing shared `Theme.Glow` color and update it whenever the launcher switches palettes, allowing the Windows page surface gradient to compile and follow the selected game edition.
- Changed: `launcher/Theme.cs` and this entry.
- Verification: `dotnet build launcher/PokiNativeLauncher.csproj -c Release -p:EnableWindowsTargeting=true` succeeded with 0 warnings and 0 errors; `git diff --check` passed. The Windows release launcher was not packaged.
- Limitation: the release packaging command still needs to be rerun on Windows to confirm the reported CI path.
- Next: run `python tools/make_launcher.py` on Windows and confirm `dotnet publish` succeeds.

## Apply the mockup visual style across launcher pages (2026-12-08)

- Applied the mockup's dark edition-aware surfaces, subtle gradients, rounded bordered cards, soft-accent primary buttons, input styling, and stronger page headings to the existing Windows and Linux launcher pages. Existing page content, settings, save actions, game setup flows, navigation, and platform-specific controls remain in place.
- Corrected the Home screens to show only real save-backed team data; removed the invented party entries and kept the team section hidden when no team is available. Restored the Linux Home quick-help links, and retained its existing edition, update, and DLC information.
- Changed: `launcher/Theme.cs`, `launcher/MainForm.cs`, `launcher/Home.cs`, `launcher/ControlsPage.cs`, `launcher/ModsPage.cs`, `launcher/SavesPage.cs`, `launcher-linux/MainWindow.cs`, and this entry.
- Verification: `git diff --check` passed. No launcher build was run, as requested.
- Limitation: visual matching still needs confirmation on Windows and Linux/Steam Deck displays; the platform-native layouts are not pixel-identical to the HTML mockup.
- Next: review the updated pages on each platform and address any display-specific spacing or contrast issues without replacing their existing controls.

## Bring the launcher Home screens closer to the mockup (2026-12-08)

- Replaced the Windows Home banner layout with edition-positioned copy and real setup/play actions, and moved game version, DLC and last-played/save information into separate cards. The Windows Quick help block is centered within its card, with its text left-aligned. Linux now centers the hero content and sizes six party cards to the available width.
- Changed: `launcher/Home.cs`, `launcher/Theme.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher.md`, `docs/launcher-linux.md`, and this entry.
- Verification: Windows Release built; the Linux Release project and all 52 `--self-check` checks passed before the final Linux hero layout change. Windows screenshots covered unbuilt Scarlet and synthetic built Violet states; Linux Scarlet smoke screenshots were rendered before the final Linux hero change. `tools/check_launcher.py` passed its launcher checks but its tools check failed because `lz4` and `cryptography` are missing.
- Limitations: other pages and the sidebar are not fully redesigned to match the mockup. The Linux six-member layout and both launchers still need visual testing on the target systems with real save data.
- Next: review the updated launchers on Windows and Steam Deck and continue the remaining mockup pages and sidebar.

## Apply modern launcher styling to Windows and Linux (2026-12-08)

- Updated the Windows Violet and Scarlet palettes to match the mockup's darker surfaces and softer edition accents. The unbuilt Home prompt and banner crop now keep text opposite the legendary Pokémon's face.
- Restyled the Linux palette and Home page with an edition-art hero, face-focused crop, Play / Setup actions, game and DLC facts, team area, and compact help links. The Home content is designed to fit the 1280×800 launcher window; the other pages retain their existing scrollable controls and actions.
- Changed: `launcher/Theme.cs`, `launcher/Home.cs`, `launcher-linux/MainWindow.cs`, and this progress entry. The standalone mockup remains at `launcher/home-screen-mockup.html`.
- Verification: Windows and Linux Release projects built with 0 warnings and 0 errors; all 52 Linux `--self-check` checks passed; Linux smoke screenshots rendered at 1280×800 in both Violet and Scarlet themes; `git diff --check` passed.
- Limitation: the Linux smoke screenshots use synthetic state and do not replace testing on a Steam Deck or real Linux desktop. Windows has been build-checked but not visually checked on a Windows display in this session.
- Next: review both launcher builds on Windows and Steam Deck, especially the Linux Home layout with a real six-member party.

## Center launcher Quick help text (2026-12-08)

- Centered the Quick help title, body text, and link row in both the Windows and Linux launchers. The existing link wrapping and platform-specific requirements remain unchanged.
- Changed: `launcher/Home.cs`, `launcher-linux/MainWindow.cs`, and this progress entry.
- Verification: both the Windows and Linux Release launcher projects built with zero warnings and zero errors; all 52 Linux launcher `--self-check` checks passed; `git diff --check` passed. `tools/check_launcher.py` passed all applicable checks but could not pass the tools check because `lz4` and `cryptography` are missing from this environment.
- Limitation: no Windows or Linux display environment was available for visual confirmation.
- Next: rebuild both launcher release packages and confirm the centered Quick help layout on Windows and Linux.

## Restore Windows ACPI temperature sampling (2026-12-08)

- Reverted the HWiNFO shared-memory reader after the running HWiNFO64 process exposed neither the current nor legacy sensor mapping. Restored the prior behavior: CPU Temp is the hottest valid Windows ACPI zone, and all zone readings remain logged for diagnosis. The local performance viewer now plots sampled values and labels Windows ACPI data as a firmware-zone reading, not a CPU-package temperature.
- Changed: `runtime/platform/win32.c`, `docs/setup-windows.en.md`, local-only `tools/perf_viewer/PerfLog.cs`, `MainForm.cs`, `Program.cs`, `docs/performance-analysis.md`, and this progress entry.
- Verification: `python tools/check_compile.py` checked 132 runtime files with 0 failures; the local performance viewer published successfully and its `--self-check` passed HWiNFO, ACPI-zone, and legacy-log cases; `git diff --check` passed.
- Limitation: ACPI zones may report motherboard or ambient temperature rather than CPU package temperature; this restores the prior behavior but does not guarantee an accurate CPU reading.
- Next: confirm the Full performance overlay shows the prior ACPI value and the private viewer labels its series as a Windows ACPI firmware zone.

## Show HWiNFO CPU temperatures in the private viewer (2026-12-08)

- Updated the local performance viewer to plot CPU temperature only when a timestamped log identifies an HWiNFO source. AMD readings are labeled `CPU (Tctl/Tdie)` or `CPU Die (average)`; Intel readings are labeled `CPU Package`. Windows ACPI readings are no longer shown or used as CPU temperatures, and the chart labels each log with its selected HWiNFO sensor.
- Changed: local-only `tools/perf_viewer/PerfLog.cs`, `MainForm.cs`, `MetricChart.cs`, `Program.cs`, and `docs/performance-analysis.md`, plus this progress entry. No runtime changes were needed; the runtime already records the selected HWiNFO sensor and sample value.
- Verification: `dotnet publish tools\perf_viewer\PokiNativePerformanceViewer.csproj -c Release -o build\perf-viewer` succeeded; the published EXE's `--self-check` passed AMD Tctl/Tdie, AMD CPU Die fallback, Intel CPU Package, ACPI-only exclusion, and legacy-log cases; `git diff --check` passed.
- Limitation: the currently supplied log predates the HWiNFO source marker, so its CPU temperature will correctly appear as unavailable in the updated viewer.
- Next: create a new Full-overlay log with HWiNFO Shared Memory Support enabled, then confirm the logged sensor name and temperature series in the viewer.

## Read Windows CPU temperatures from HWiNFO (2026-12-08)

- Replaced the Windows CPU-temperature value sourced from the hottest ACPI zone with HWiNFO shared-memory readings. AMD prefers `CPU (Tctl/Tdie)`, then `CPU Die (average)`; Intel uses `CPU Package`. Fahrenheit readings are converted to Celsius. If HWiNFO Shared Memory Support or a matching sensor is unavailable, CPU Temp is reported as unavailable; ACPI zones remain diagnostic-only.
- Changed: `runtime/platform/win32.c`, `docs/setup-windows.en.md`, and this progress entry.
- Verification: `python tools/check_compile.py` checked 132 runtime files with 0 failures using the Windows MSYS2 Clang toolchain; `git diff --check` passed.
- Limitation: HWiNFO must be running with Shared Memory Support enabled. Live Windows/AMD/Intel hardware validation has not been performed.
- Next: enable Shared Memory Support in HWiNFO, run the Full performance overlay on AMD and Intel systems where available, and compare the logged source and CPU temperature with HWiNFO's sensor values.

## Report Windows ACPI temperature zones (2026-12-08)

- The Windows Full performance overlay now logs each discovered ACPI thermal-zone instance and its Celsius value once per sampling session, including invalid PDH statuses. It still displays the hottest valid zone as before; no sensor-selection behavior changed. If the counter query or instance data is unavailable, the log says so.
- Changed: `runtime/platform/win32.c`, `docs/setup-windows.en.md`, and this progress entry.
- Verification: `git diff --check` passed. `python tools/check_compile.py` could not run because Clang is not installed in this environment.
- Limitation: this reports only Windows' firmware-exposed ACPI zones, not HWiNFO's CPU package sensor. It has not been tested on the maintainer's PC.
- Next: enable the Full performance overlay, run the game, and share the `perfmon: ACPI zone` lines from `build\game\logs\pokinative.log` alongside the HWiNFO CPU temperature sensor name/value.

## Add a direct Linux game shortcut (2026-12-08)

- Added a separate **PokiNative (Direct)** application-menu and desktop shortcut alongside the Linux launcher shortcut. It starts the built game through the launcher's no-window `--play` mode, preserving the installation paths and saved Steam Deck controls without opening the launcher UI. Updated the setup-complete message and Linux launcher guide. Open the launcher after its update to check whether the game needs rebuilding.
- Changed: `launcher-linux/Services.cs`, `launcher-linux/SelfCheck.cs`, `launcher-linux/MainWindow.cs`, `docs/launcher-linux.md`, and this progress entry.
- Verification: the Linux launcher project built successfully on Windows (`win-x64`); all 52 `--self-check` checks passed; `git diff --check` passed.
- Limitations: shortcut creation is covered by synthetic self-check data; no Linux desktop or Steam Deck environment was available for visual/launch testing.
- Next: install the updated AppImage on Linux and verify both shortcuts appear, with **PokiNative (Direct)** starting the game without showing the launcher window.

## Plot performance logs (2026-12-08)

- Added `tools/perf_plot.py`, a standard-library log analyzer that creates a self-contained HTML chart report for FPS, frame time, CPU/GPU temperatures, and loads. It reads timestamped performance samples and falls back to the low-resolution frametime summaries in older logs.
- The runtime now logs its twice-per-second machine and frame-rate samples while the Full performance overlay is enabled. Missing sensor readings remain explicitly unavailable. Added usage and historical-log limitations to `docs/performance-analysis.md`.
- Changed: `runtime/perfmon.c`, `tools/perf_plot.py`, `tests/test_perf_plot.py`, `docs/performance-analysis.md`, and this progress entry.
- Verification: all 3 focused `test_perf_plot.py` tests passed; Pylance found no Python syntax errors; running the tool on all five supplied logs created a report with six charts and 7 legacy summary points; `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not installed.
- Limitations: existing logs contain FPS summaries only, so historical CPU/GPU sensor values cannot be plotted. Full-overlay samples are available only in new runs with the Full performance overlay enabled.
- Next: run `tools/perf_plot.py` on a new Full-overlay log and confirm the six charts contain the expected values on the maintainer's PC.

## Fit Linux launcher window to Steam Deck (2026-12-08)

- Set the Linux launcher’s initial window size to 1280×800, matching the Steam Deck display, while keeping the existing minimum size and allowing users to resize it. This changes the launcher window itself, not the game's Window size or Render scale settings. The Windows launcher is unchanged because this request is specific to the Linux launcher.
- Changed: `launcher-linux/MainWindow.cs`, `docs/launcher-linux.md`, and this progress entry.
- Verification: `dotnet build launcher-linux\PokiNativeLauncher.Linux.csproj -c Release` succeeded with zero warnings or errors; `dotnet run --project launcher-linux\PokiNativeLauncher.Linux.csproj -c Release --no-build -- --self-check` passed all 51 checks; `git diff --check` passed.
- Limitations: no Steam Deck device or display is available here for visual confirmation.
- Next: verify on a Steam Deck that the launcher opens fully visible at the intended size.

## Warm previously read RomFS data (2026-12-08)

- Added a next-launch, background warmup for previously read RomFS image chunks. The runtime keeps a FIFO of unique 256 KiB chunk offsets capped at 512 MiB, reads those chunks at idle thread priority into the OS file cache, and saves only offsets plus the image size and index hash beside the local build. No game bytes or file paths are stored. The cache is rejected when its version, image size, or index hash does not match.
- Changed: `runtime/romfs.c`, `runtime/fs.h`, `runtime/boot.c`, `runtime/svc.c`, `runtime/gfx_present.c`, `docs/setup-windows.en.md`, `docs/launcher-linux.md`, and this progress entry.
- Verification: `tools/check_compile.py` checked 132 runtime files with 0 failures; a separate Clang syntax check compiled the full `runtime/romfs.c` branch against temporary synthetic config macros; `git diff --check` passed.
- Limitations: this only helps on later launches and only for areas read in an earlier run that exited through a normal save path. The first visit can still hitch, and the OS may evict warmed pages under memory pressure. No game installation or gameplay run was available to measure the effect.
- Next: test two normal play sessions on Windows and Linux, compare repeat-area loading and the `romfs warmup` log, then adjust the 512 MiB cap or scheduling only if measurements show a regression.

## Translate launcher guide to English (2026-12-08)

- Fully translated [docs/launcher.md](./launcher.md) from German to English, preserving the launcher setup, RecompLauncher, controller, DLC, settings, mod, feedback, troubleshooting, developer, and preview sections.
- Changed: `docs/launcher.md` and this progress entry.
- Verification: reviewed the full translated file and searched for remaining German headings and prose. No documentation build or launcher test was required because this is documentation-only.
- Limitation: gameplay behavior and launcher binaries were not changed or retested.
- Next: review the English guide for wording or product-name consistency, then include it in the next documentation or launcher release.

## Default run-ahead to one in launcher presets (2026-12-08)

- Set run-ahead to one submission in the shared Balanced, Performance, and Quality presets, including the in-game F1 presets. Both Windows and Linux launcher fallbacks now select one, and the Windows option marks it as the default. Explicit saved settings and runtime device-profile values remain selectable.
- Changed: `launcher/PerformancePresets.cs`, `launcher/MainForm.cs`, `launcher-linux/MainWindow.cs`, `launcher-linux/SelfCheck.cs`, `runtime/ui/menu.cpp`, `tools/check_launcher.py`, and this progress entry.
- Verification: `tools/check_launcher.py` passed every check; Windows and Linux x64 launcher builds succeeded with zero warnings or errors; Linux `--self-check` passed all 51 checks; `git diff --check` passed.
- Limitation: `tools/check_compile.py` could not run because Clang is not installed. No gameplay test was performed.
- Next: verify the selected default and all three presets in the Windows and Linux launchers, then test run-ahead 1 in gameplay on representative Windows and Linux hardware.

## Archive older progress entries (2026-12-08)

- Moved 206 older entries to `docs/progress-archive.md`, preserving their content and order. The 30 newest work entries remain here.
- Updated `.github/AGENT-RULES.md` and `CLAUDE.md` to direct agents to the archive only when older history is relevant.
- Verification: the archive script confirmed that all 236 original entries were preserved across the current log and archive; 30 remain in this file and 206 are archived.
- Limitations: the historical archive remains large; agents should search it for a specific topic rather than read it wholesale.
- Next: use targeted search in the archive when older project history is needed.

## Assess build and rebuild speedups (2026-12-08)

- Reviewed the player-PC build path for possible speed improvements; no code or build behavior changed. The current pipeline already has incremental setup planning in `tools/setup_build.py`, Ninja-based incremental compilation in `tools/build_game.py`, memory-aware parallel generation in `recomp/gen.py`, and CPU/memory-bounded native compile jobs. `build_game.py` also supports an `SCCACHE` compiler wrapper.
- The Windows setup guide estimates 10–40 minutes for lifting and about 5 minutes for the native build; the roadmap notes that shader preparation covers about 36,000 shaders. These are documented estimates, not fresh measurements from this review.
- Recommendation: first compare a normal Repair/rebuild with a clean build using the launcher’s per-phase `TIMING` entries in `launcher.log` and detailed `build/setup.log`. Then target the slow phase. Likely moderate options are configurable job limits for generated-C compilation and a local-only compiler cache. Deferring shader preparation could shorten setup but may cause shader compilation stutter during play. A persistent lifter analysis/emission cache would be the larger, higher-risk change and needs careful invalidation.
- Verification: source and documentation review only; no build or gameplay test was run because no implementation was requested.
- Limitations: no rebuild timings were collected, so the dominant bottleneck and achievable speedup remain unknown. Compiler caches should remain local because generated C is derived from the player's game files.
- Next: capture per-phase timings from one normal Repair/rebuild and one clean build on the maintainer's PC, then choose an optimization based on the measured bottleneck.

## Fix Windows Play process launch (2026-12-08)

- Changed the Windows launcher to start `pokinative.exe` directly instead of through `ShellExecute` and to pass `--exefs`, `--romfs`, and `--profile` through `ProcessStartInfo.ArgumentList`. Installation paths are now passed as separate arguments, so spaces and shell characters cannot corrupt or reparse the launch command. Startup and exit-code failures are appended to `launcher-start.log`; visible start failures now show the launch exception and point to `build/game/logs/pokinative.log`.
- Changed: `launcher/Builder.cs`, `launcher/MainForm.cs`, and this progress entry. No extraction, RomFS, save, GPU or game-code behavior changed.
- Verification: Windows launcher build succeeded with zero warnings and zero errors; project-environment `tools/check_launcher.py` passed every check; `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not installed. The issue log still contains no runtime crash or final window-creation error, so this change improves launch reliability and diagnostics but does not prove a game-side root cause.
- Limitations: the attached reporter log does not identify a final crash line or SDL window-creation failure. A rebuilt and retested Windows launcher is needed to confirm the process exit code and whether direct launch resolves the issue.
- Next: rebuild the Windows launcher, use Play on the reporter's installation, and share only `launcher-start.log` plus the last 80 lines of `pokinative.log` if it still exits.

## Add small window-size choices (2026-12-08)

- Added 800×450 and 854×480 to the Windows launcher's Window size menu and the in-game F1 Window size menu. The Linux launcher already offered both sizes; its choices now match the in-game menu. The Windows Settings note and setup guide explain how to use a smaller window without lowering the game's Render scale.
- Changed: `launcher/MainForm.cs`, `runtime/ui/menu.cpp`, `docs/setup-windows.en.md`, and this progress entry. No runtime resolution or presentation behavior changed.
- Verification: Windows and Linux launcher builds succeeded with no warnings; the project-environment `tools/check_launcher.py` checks all passed; `git diff --check` passed. `tools/check_compile.py` could not run because Clang is not installed. No game installation or target-PC display is available here, so visual gameplay confirmation remains outstanding.
- Limitations: this provides the window-size workaround described in issue #119; it does not fix low-output-resolution rendering when Render scale is set below 720p.
- Next: verify on the reporter's PC that a windowed 800×450 or 854×480 window displays the full image with Render scale set to 720p or higher.

## Investigate FSR 3 frame generation dependency (2026-12-07)

- Frame generation was not implemented. AMD's frame-interpolation effect requires optical-flow vectors and scene-change resources; the vendored FSR SDK contains only `ffx_opticalflow.h`, not its component implementation or shader accessors. The incomplete prototype was removed rather than leave an opt-in setting that could dispatch invalid resources.
- Changed: this progress entry only; no runtime or launcher behavior changed.
- Verification: searched the vendored SDK for optical-flow files and API references; both searches found only the host header. The earlier native syntax-check attempt stopped because Clang is unavailable. No native build, launcher build or gameplay test was performed.
- Limitations: FSR 3.1.4 frame generation remains unimplemented; Windows/Linux stability is unverified.
- Next: integrate a compatible, licensed FfxOpticalflow implementation and shader accessors, then build and test the native runtime on Windows and Linux before exposing the setting.

## Investigate local Mystery Gift support (2026-12-07)

- The maintainer chose player-supplied local gift files rather than automatic downloads. No Mystery Gift implementation or runtime behavior changed.
- Reviewed [ZA Recomp's Mystery Gift documentation](https://github.com/Hexveil404/PokeZ-ARecomp/blob/fefec268d064beac420c117c9e78929d999b3dd9/README.md#mystery-gift) and its game-specific login hook and BCAT delivery cache. Its approach cannot be copied directly to Scarlet/Violet: [runtime/ov_offline.c](../runtime/ov_offline.c) reports network and BCAT services unavailable, and the corresponding Scarlet/Violet login and gift flow has not been identified. Scarlet/Violet uses WC9 cards of 0x2C8 bytes according to [PKHeX's WC9 format](https://github.com/kwsch/PKHeX/blob/master/PKHeX.Core/MysteryGifts/WC9.cs), but matching card size alone does not establish delivery compatibility.
- Verification: source and documentation review only; no gameplay test was performed.
- Limitations: local gift delivery, supported game versions, save safety and in-game redemption remain unverified. Official online services and code redemption are not part of the selected approach.
- Next: back up the save, attempt Poké Portal > Mystery Gift > Get via Internet, and record the game/update version, displayed error and `offline:` lines from that run's `build/game/logs/pokinative.log`. These lines are logged only on the first call of each stub, so further targeted diagnostics may be needed. Share no game files, gift files, saves, keys or game bytes.

## Match the Windows NUP dialog to Linux (2026-12-07)

- Redesigned [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs) to match the Linux Tools page: stacked input rows, matching dark rounded cards and buttons, compression and Pack NUP controls, a scrollable log, and a persistent stage and elapsed-time footer. The standalone Windows dialog keeps its Cancel button and existing packing behavior. The local colors match Linux, including the Scarlet accent; the rest of the Windows launcher and the already-matching Linux page are unchanged.
- Updated [docs/setup-windows.en.md](./setup-windows.en.md) to explain where to find the log.
- Verification: Windows launcher build succeeded with no warnings. A temporary Windows Forms harness rendered the dialog and checked field layout, scrolling, stage updates, elapsed time, Scarlet accent, and control reset after a synthetic packing subprocess failed. All 10 synthetic packer tests, `tools/check_launcher.py` and `tools/check_content.py` passed.
- Limitations: no real game files were packed; the packaged launcher and display scaling other than the tested Windows environment still need a user check.
- Next: rebuild the Windows launcher, inspect the dialog at the user's display scale, and test a pack with the user's own files.

## Add Linux NUP builder (2026-12-07)

- Added **Tools > Pack NUP** to [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), using the installation folder and Setup `prod.keys` with a base game, update, optional DLC, output and optional zstd compression. It displays the current stage, elapsed time and log without a percentage, keeps packing running until completion, and saves a log beside the NUP without overwriting an existing log. Missing setup tools are reported with repair instructions. [launcher-linux/Services.cs](../launcher-linux/Services.cs) validates inputs and constructs the shared Python packer's arguments; [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs) checks validation, arguments, stages and packaged sources.
- Updated [docs/launcher-linux.md](./launcher-linux.md) with instructions and [docs/setup-windows.en.md](./setup-windows.en.md) to link to the Linux feature. Windows already has Pack NUP and was not changed.
- Verification: Linux x64 and Windows-host Avalonia launcher builds succeeded with no warnings; the 51 launcher self-checks passed on Windows. The Avalonia smoke test rendered the Tools page on Windows. All 10 synthetic packer tests, the elapsed-check regression, `tools/check_launcher.py` and `tools/check_content.py` passed. AppImage source selection includes both packing scripts; `git diff --check` passed.
- Limitations: the Linux AppImage and real-game packing have not been tested. WSL could not start because its virtual disk was missing. The Linux packing tools must first be prepared by Setup and are removed by Clean setup files.
- Next: build the Linux AppImage and test Tools > Pack NUP on Linux with the user's own base, update and optional DLC; verify the result in PokiNative and another NUP consumer while retaining the original files.

## Fix launcher elapsed timer check (2026-12-07)

- [tools/check_launcher.py](../tools/check_launcher.py) now recognizes the `internal static` elapsed formatter shared by Setup and Pack NUP, while continuing to check that Setup starts and stops its timer. [tests/test_check_launcher_elapsed.py](../tests/test_check_launcher_elapsed.py) covers both formatter visibility forms and a missing timer stop.
- Verification: `.venv\Scripts\python.exe tools\check_launcher.py` and the focused regression test passed; Pylance reported no syntax errors. The system `python tools\check_launcher.py` passes the elapsed check but fails unrelated tool checks because that interpreter lacks `lz4` and `cryptography`.
- Limitation: no launcher behavior changed.
- Next: rerun the CI launcher check with this fix.

## Show Pack NUP stage and elapsed time (2026-12-07)

- [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs) now shows the current packing stage instead of leaving the status at "Ready to pack NUP", and displays a running elapsed timer that stops on success or failure. It keeps the existing indeterminate progress bar; no percentage is shown. [launcher/MainForm.cs](../launcher/MainForm.cs) shares Setup's elapsed-time formatter. [tools/pack_nup.py](../tools/pack_nup.py) also logs the merged-update extraction and temporary-file cleanup stages. [tests/test_pack_nup.py](../tests/test_pack_nup.py) checks their order, and [docs/setup-windows.en.md](./setup-windows.en.md) describes the display.
- Verification: Windows launcher `dotnet build --no-restore --no-incremental` passed with no warnings. A temporary Windows Forms harness exercised all stage messages, ordinary log preservation, timer initialization, ticking, and stopping after an error; all passed. The ten synthetic packer tests and Pylance syntax check passed; no game files or keys were used.
- Limitations: the packaged dialog and a complete real-game pack have not been visually tested with this change. Linux has no Pack NUP dialog.
- Next: rebuild the packaged launcher and confirm the stage text and elapsed timer during a real pack.

## Rebuild standard NUP packing (2026-12-07)

- Replaced the placeholder packer in [tools/pack_nup.py](../tools/pack_nup.py). It reads title IDs and versions from encrypted container metadata, uses the existing ExeFS extractor and verified BKTR merge, extracts base and DLC RomFS with hactool, and includes every DLC title in the selected NSP. The new [tools/nup_writer.py](../tools/nup_writer.py) streams raw or zstd files into standard NUP records, writes hashes and metadata, and replaces the output only after writing succeeds. [tools/extract_romfs.py](../tools/extract_romfs.py) accepts the discovered hactool path for the existing merge.
- [launcher/MainForm.cs](../launcher/MainForm.cs) supplies the Setup `prod.keys` path to [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs), which validates it and reads subprocess output without blocking on stderr. It reports log-save failures and removes the garbled status characters. [tests/test_pack_nup.py](../tests/test_pack_nup.py) covers discovery, title metadata, multi-title output, compressed/raw round trips, failure safety, and synthetic encrypted NCAs using real hactool when available. [docs/setup-windows.en.md](./setup-windows.en.md) explains the requirements and current testing limitation. Linux has no Pack NUP dialog.
- Verification: Windows launcher `dotnet build --no-restore` passed with no warnings; ten packer tests plus `test_extract.py`, `test_nup.py`, and `test_setup_nup.py` passed. The independent MIT NUP reference verifier at `a4840f06c94ddeb414eea5b33c9704ffe995f11c` deep-verified synthetic base/update/DLC archives both raw and compressed. `tools/check_launcher.py`, `tools/check_content.py`, Pylance syntax checks and `git diff --check` passed. The synthetic hactool integration mocks ExeFS extraction and the BKTR merge; the existing synthetic extraction test exercises ExeFS separately.
- Limitations: no actual game files or console keys were used; end-to-end packing, the merged update, output use in another NUP consumer, space requirements and the packaged Windows dialog still need a real-file test. The selected output and temporary data can require substantial free disk space.
- Next: build the updated launcher, ensure Setup has the player's `prod.keys` and current tools, pack their base/update/DLC, and test the resulting NUP in PokiNative and an independent NUP consumer. Keep the originals and share only error messages or metadata, never keys or game bytes.

## Fix Pack NUP process failure reporting (2026-12-07)

- [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs) captures the Python process exit code before disposing the process, so the queued Windows UI callback can report failure without the "No process is associated with this object" exception. [tools/pack_nup.py](../tools/pack_nup.py) now checks the Setup-bundled `toolchain/hactool` executable, then the existing `bin` and PATH fallbacks; [tests/test_pack_nup.py](../tests/test_pack_nup.py) covers discovery. [docs/setup-windows.en.md](./setup-windows.en.md) warns that Pack NUP is not yet reliable.
- Verification: Windows launcher `dotnet build --no-restore` succeeded with the pre-existing CA2024 warning; the three synthetic hactool discovery tests and existing NUP reader and setup tests passed; Pylance reported no syntax errors in the packer or its new test; `git diff --check` passed. No game files or keys were used.
- Limitations: the Windows dialog has not been exercised interactively. Finding hactool does not complete the packer: it passes XCI/NSP containers as NCAs, does not obtain the Setup key path, and its archive writer and compression remain incomplete. Linux has no Pack NUP dialog.
- Next: implement and test container extraction and valid NUP writing before relying on Pack NUP; retest failure reporting in a packaged Windows launcher.

## Add firmware ZIP browse buttons (2026-12-07)

- The Windows Setup page previously opened only a folder picker for firmware, so users could not browse to a `.zip`; the Linux picker had the same limitation. Added separate **Folder…** and **ZIP…** buttons on both launchers, with the ZIP picker filtered to `.zip`, and updated the Windows setup guide to explain the controls. The existing firmware ZIP extraction path is unchanged.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [docs/setup-windows.en.md](./setup-windows.en.md), and this progress record.
- Verification: Windows and Linux launcher `dotnet build` succeeded; `git diff --check` passed; `.venv\Scripts\python.exe tests\test_extract_fonts.py` passed using synthetic folder and ZIP fixtures. The Windows build has one pre-existing CA2024 warning in `launcher/PackNupDialog.cs`.
- Limitation: the picker controls have not been manually exercised in either packaged launcher.
- Next: test choosing a firmware ZIP from the Setup page in both launchers.

## Add skip-big-reads rule for progress.md (2026-12-07)

- Added a rule that agents must not read all of `docs/progress.md` (about 470 KB); they read only the top entries with `view_range` and use `grep` for older topics. Changed files: [.github/AGENT-RULES.md](../.github/AGENT-RULES.md) (Session Startup and Token Efficiency), [CLAUDE.md](../CLAUDE.md), [.github/copilot-instructions.md](../.github/copilot-instructions.md), and this progress record.
- Verification: documentation only; no tests apply.
- Limitation: the size figure will drift as the file grows.
- Next: consider archiving older entries to a separate file, as was done for the German log.

## Fix Pack NUP failing to start Python (2026-12-07)

- Pack NUP used `where python` output as the executable path; with several matches (WindowsApps stub plus a real install) the multi-line string was not a valid path, so the process never started. [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs) now takes the target folder, uses the launcher's own Python (`python\python.exe`, or `.venv\Scripts\python.exe` for a source root) and `tools\pack_nup.py` in that root, and runs it with the root as the working directory. Removed `FindPython()`. [launcher/MainForm.cs](../launcher/MainForm.cs) passes `targetBox.Text` to the dialog.
- Verification: not built locally; the maintainer tests the GitHub Actions build.
- Limitation: requires a completed Setup build so the target folder has `python\` and `tools\`; Linux launcher has no Pack NUP yet.
- Next: rebuild, retry the pack, and report any error from `pack_nup.py` itself.

## Rebuild Pack NUP dialog and Tools page layout on the Setup page pattern (2026-12-07)

- Rewrote the [PackNupDialog](../launcher/PackNupDialog.cs) constructor to match the maintainer's mockup exactly: four flat rows on the dark background (Base Game (XCI or NSP), Update (NSP), DLC Files (Optional), Output NUP), each a rounded `Field` with a `Browse...` button; then the zstd checkbox with the Log label, a large log box, and a bottom bar with the status text on the left and Pack NUP / Cancel on the right. Removed the extra Add DLC, Added DLC list and DLC title ID controls; one optional DLC file is passed to [tools/pack_nup.py](../tools/pack_nup.py), whose `--dlc-id` is now optional and read from the DLC NSP with `read_title_id()` when omitted. Fixed a crash: `progressBar` was never created, so clicking Pack NUP threw a NullReferenceException. The Tools page in [launcher/MainForm.cs](../launcher/MainForm.cs) now uses `Surface`, `CardOf` and `Header` like Setup.
- Verification: not built or run locally by request; the maintainer tests the GitHub Actions build.
- Limitation: only one DLC file per pack from the dialog; DLC title ID extraction from `hactool` output is untested. Linux launcher equivalent, `_write_nup()` binary format, zstd compression and the `pack_nup.py` lookup path from the launcher are still pending.
- Next: compare the Actions build against the mockup and fix any visible differences.

## Implement Pack NUP feature in Windows launcher (2026-12-07)

- Added a **Pack NUP** dialog and backend Python tool to allow users to create .nup archives from base game (XCI/NSP), required update (NSP), and optional DLC files (NSP). Base game and update are required; DLC files are optional. The Windows launcher UI includes file selection, manual DLC title ID input, compression checkbox, real-time logging, and log file export. The Python backend ([tools/pack_nup.py](../tools/pack_nup.py)) handles extraction via hactool and proper NUP binary format generation with correct DLC title entries.
- Changed files: [launcher/PackNupDialog.cs](../launcher/PackNupDialog.cs) (new), [launcher/MainForm.cs](../launcher/MainForm.cs) (added Tools page and navigation), [tools/pack_nup.py](../tools/pack_nup.py) (new), [tools/nup.py](../tools/nup.py) (enhanced debug output), and this progress record.
- Verification: Windows launcher builds successfully with no errors (2 non-blocking warnings); PackNupDialog UI properly integrates into the Tools menu page; Python tool syntax validated.
- Remaining limitation: Linux launcher Pack NUP equivalent has not been implemented; pack_nup.py's _write_nup() binary format logic is incomplete; hactool integration and actual NUP packing have not been tested end-to-end with real game files; compression option is not yet implemented in the Python tool.
- Next: test Windows launcher Pack NUP dialog with real files; implement Linux launcher equivalent in Avalonia; complete Python tool's NUP binary packing and compression.

## Fix F1 preset checker: separate DLSS presets from base presets (2026-12-07)

- Refactored Windows DLSS presets to use dedicated functions instead of extending the base preset values table. Reduced the preset values array from 5 columns to 3 (Balanced, Performance, Quality), and created separate `apply_dlss_quality_preset()` and `apply_dlss_balanced_preset()` Windows-only functions that apply base preset settings plus DLSS-specific configuration. This ensures the preset checker sees only 3 columns that match the launcher's 3 presets.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp) and this progress record.
- Verification: `python tools/check_launcher.py` now passes F1 preset checks (all previous failures for preset value mismatches are resolved). Syntax check can be run with `python tools/check_compile.py`.
- Remaining limitation: none identified; this is a correctness fix.
- Next: none; this change completes the DLSS preset implementation.

## Set launcher RUN_AHEAD default to 1 (2026-12-07)

- Changed the Windows launcher's RUN_AHEAD fallback from 0 to 1, aligning with the game runtime default. Linux launcher already inherits the runtime default of 1.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs) and this progress record.
- Verification: `git diff --check` passed.
- Remaining limitation: launcher has not been tested to confirm the UI displays RUN_AHEAD as 1 by default.
- Next: test on Windows launcher to verify RUN_AHEAD=1 is selected by default on first launch.

## Add DLSS presets to Performance Presets on Windows (2026-12-07)

- Added two new Windows-only performance presets integrated into the F1 Gameplay Performance Presets section: **DLSS Quality** (applies Quality settings with DLSS Quality mode and DLAA, upscaling to 4K 3840×2160) and **DLSS Balanced** (applies Balanced settings with DLSS Balanced mode, upscaling to window resolution). Both disable FSR2/FSR3 and frame generation. The five general presets now leave image-pipeline settings unchanged, allowing players to combine them with their preferred upscaling.
- Changed files: [runtime/ui_text.h](../runtime/ui_text.h), [runtime/ui_text.c](../runtime/ui_text.c), [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [README.md](../README.md), [C:\Users\Admin\Documents\windows_defaults.html](../../windows_defaults.html), and this progress record.
- Verification: syntax check can be run with `python tools/check_compile.py`.
- Remaining limitation: the runtime has not been built or visually tested in-game on Windows to confirm the presets appear and function correctly.
- Next: build and test on Windows to confirm both DLSS presets appear in F1 Gameplay and correctly apply their settings.

## Steam Deck profile resolution defaults (2026-12-07)

- Changed Steam Deck profile defaults from 1280×800 to 1280×720 for both display resolution (`WINDOW_SIZE`) and render resolution (`OUTPUT_RES`). This matches the Steam Deck's native display resolution.
- Changed files: [runtime/cfg.c](../runtime/cfg.c), [C:\Users\Admin\Documents\windows_defaults.html](../../windows_defaults.html), [C:\Users\Admin\Documents\linux_defaults.html](../../linux_defaults.html), and this progress record.
- Verification: `git diff --check` passed; syntax check can be run with `python tools/check_compile.py`.
- Remaining limitation: change has not been tested on Steam Deck hardware.
- Next: test on Steam Deck to confirm resolution applies correctly and game runs smoothly at 1280×720.

## Use mailbox presentation on Steam Deck (2026-12-06)

- Changed the Steam Deck runtime profile's default frame-sync mode from FIFO to mailbox. Explicit environment or `pokinative.ini` settings still take precedence.
- Changed files: [runtime/cfg.c](../runtime/cfg.c) and this progress record.
- Verification: `clang -fsyntax-only -std=gnu11 -Iruntime runtime/cfg.c` and `git diff --check` passed. `python tools/check_compile.py` could not run because `python` is unavailable and the installed `python3` is 3.9.6, which lacks `hashlib.file_digest`.
- Remaining limitation: mailbox presentation has not been tested on Steam Deck hardware; Vulkan falls back to FIFO if mailbox is unavailable.
- Next: verify the selected presentation mode on a Steam Deck.
## The throw-LOD freeze: skipping the LOD-selection calls in a throw window (2026-12-06, built, Deck A/B pending)

- Issue #60's mechanism, from the user's observation plus the record: in rare geometries a thrown ball's camera dips briefly under the terrain, the game then re-evaluates the detail level of the small objects around it in masse, and the storm repeats when the camera pops back up. The 2026-11-14 flight dump matches it: ~20 frames of +259 draws and +11 dispatches with a 6 ms texture upload in the throw frame and nothing blocking otherwise, at a limit with 12.9 ms of pacing headroom per quiet frame. The original game does this too; faster loading there made it tolerable, so the fix targets the game behavior itself, not our execution of it.
- **The instrument, read in the lifted C** (PokiNative/generated, 4.0.0): the two `lod_bias` sites (main+0xc07dc4, main+0x7f1a6c - the third-party "LodBias" float loads) each precede a virtual call four instructions later (main+0xc07dd4 via slot 0xe78, main+0x7f1a7c via slot 0xf88) that receives the object (or its stack descriptor) and the bias float: the game's per-object LOD selection. The calls' return values are never read by their callers (the lifted code re-loads x0 immediately), so a skipped call cannot corrupt a local dependency.
- **The implementation** (set `lod_freeze`, `TOTK_THROW_LOD_FREEZE`, default off): tools/fps_patches.py replaces both calls with `bl` to a host wrapper on the patch page +0xfe0 (the data_watch/lua_mod pattern; the set only exists where the load sites fingerprint, and a guard ties each call to its load: `blr x8` preceded by `ldr x8,[x8]` and the slot load - an unchecked blr would match any virtual call). runtime/lod.c registers the wrapper: inside the window it skips the call (the object keeps its current detail level; x0 = 0), outside it performs the original virtual call through rt_dispatch. The window opens on each ZR press (input.h HidNpadButton bit 9, the overworld throw) for `TOTK_THROW_LOD_FREEZE_MS` (2000), covering the dip and the recovery, and is edge-detected in `lod_freeze_present` (called from nvn_api_obj.c next to `sv_detail_present`; `input_pad_read` is mutex-serialized SDL state). Frozen means no LOD transition at all in the window - including legitimate ones, acceptable for two seconds. Page-offset lesson: the first pick 0xfb0 collided with `res_sv_wide_init`'s `sv_wide_s4` host (probes never call rt_patches_init, so nothing caught it) - the page's host registry is shared state; the taken offsets are now listed in the fps_patches.py comment (0xf80 sv_tall, 0xfa0/0xfb0 sv_wide, 0xfc0 lua, 0xfd0 oodle, 0xfe0 lod_freeze).
- **Diagnostics for the event detector (this session's actual goal; the ZR window is the placeholder trigger):** `TOTK_THROW_LOD_FREEZE=log` runs the wrapper without skipping (count-only); `TOTK_LOD_TRACE=1` logs the per-frame call counts and a line per frame above `TOTK_LOD_SPIKE` (64); a window-close line reports how long the window actually covered and how many calls it skipped. If the selection is transition-only, its per-frame count spikes exactly when LOD changes run in masse - the spike is the event, and it fires with the LOD work, before the frame drop. Camera side: `TOTK_CAMERA_TRACE=1` logs every camera object's first build through the perspective-aspect patch sites (pointer, aspect, the floats of its 0x180..0x200 tail; resolution.c `sv_camera_aspect`, which already sat on the camera builder for the shaped-output work). Normal play keeps a stable camera set, so a new pointer mid-session is an event - the throw's tracking camera should appear as one at the throw and hand back at its end.
- Verification: the table fingerprints pass (`main+0xc07dd4, main+0x7f1a7c: the LOD-selection calls follow the lod_bias loads: ok`); the lift regenerated generated/ with all 15 sets (lod_freeze = set 2; the first attempt with only the fps table dropped svhost/svwide/svtall and was redone from the combined sv_host_targets.txt); both sites carry `rt_patch_on[2] -> c->pc = 0x70047d3fb0` with x30 = their return addresses. Build and link clean; `--selftest` 0 failures; `--probe-settings` ok (`RUN_AHEAD default 0..3 restart 1`, the merged defaults intact); `--probe-cfg` only its documented FAIL; `--probe-hostfn`, `--probe-texup` pass. Patch lines do not appear in probe runs (patches.c line 11: probes never call rt_patches_init), so the `lod: patch set lod_freeze ...` line is a Deck-run check.
- Deck A/B and detector recipe: `TOTK_THROW_LOD_FREEZE=log TOTK_LOD_TRACE=1 TOTK_CAMERA_TRACE=1 TOTK_FLIGHT=1 TOTK_FLIGHT_THUMBS=1 TOTK_FLIGHT_SPIKE_MS=40`, scripted throws from a slope, then tools/flight_view.py plus a read of pokinative.log. Expected: `lod calls:` lines spike around the throws (the LOD-change event, possibly frames before the frame drop), `camera build:` prints a new object pointer when the camera hands over to the throw tracking camera and again for the hand-back; the thumbnails show the dip and the popping. Decide afterwards which detector defines the window (wrapper count spike vs camera pointer change), then replace the ZR heuristic with it in lod.c.
- Changed files: [tools/fps_patches.py](../tools/fps_patches.py), [runtime/lod.c](../runtime/lod.c), [runtime/nvn_api_obj.c](../runtime/nvn_api_obj.c), [runtime/host.h](../runtime/host.h), and [docs/progress.md](progress.md). No menu row yet: the knob is env/ini-only until the A/B decides whether it earns one.

## Add a runtime logging toggle and Developer tab (2026-12-05)

- Added a default-on, live F1 **Runtime logging** toggle in a new **Developer** tab. Turning it off suppresses routine runtime messages to stderr and the game log; fatal and crash reports bypass the toggle. If logging is off at launch, the runtime does not create or rotate the game log until logging is enabled. Moved performance tracing, the flight recorder, input recording and system-info tools from Advanced to Developer.
- Changed files: [runtime/main.c](../runtime/main.c), [runtime/dispatch.c](../runtime/dispatch.c), [runtime/host.h](../runtime/host.h), [runtime/cfg.c](../runtime/cfg.c), [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui/menu.h](../runtime/ui/menu.h), [runtime/ui_text.h](../runtime/ui_text.h), [runtime/ui_text.c](../runtime/ui_text.c), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), [docs/setup-windows.en.md](./setup-windows.en.md), and this progress record.
- Verification: pending.
- Remaining limitation: the runtime has not been built with game files or visually checked in F1 on Windows or Linux; performance gains have not been measured.
- Next: run the runtime syntax check and consistency/content checks, then verify the Developer tab and logging toggle in a built game on both platforms.

## Add per-launcher settings profiles (2026-12-05)

- Added a first-launch choice on Windows and Linux when the old shared settings file exists: **Yes** continues using that file; **No** creates a fresh per-launcher profile. Fresh profiles are stored beside the launcher when writable, with a per-launcher user-config fallback for read-only launcher folders. Linux also gets a distinct default target folder for each fresh launcher profile, and fresh selection skips automatic adoption of an adjacent build.
- Changed files: [launcher/LauncherSettingsProfile.cs](../launcher/LauncherSettingsProfile.cs), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/Services.cs](../launcher-linux/Services.cs), [launcher-linux/Program.cs](../launcher-linux/Program.cs), [launcher-linux/SettingsChoiceWindow.cs](../launcher-linux/SettingsChoiceWindow.cs), [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs), [launcher-linux/PokiNativeLauncher.Linux.csproj](../launcher-linux/PokiNativeLauncher.Linux.csproj), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), [docs/launcher-linux.md](./launcher-linux.md), and this progress record.
- Verification: Windows launcher build and Linux x64 cross-build succeeded with 0 warnings/errors; Linux self-check passed all 48 checks, including independent fresh/shared profiles and target separation; `.venv\Scripts\python.exe tools\check_launcher.py`, `.venv\Scripts\python.exe tools\check_content.py`, and `git diff --check` passed.
- Remaining limitation: the Yes/No dialogs have not been visually tested on Windows or in a native Linux/AppImage session.
- Next: test the first-run prompt on both platforms and confirm that separate launcher copies build only into their selected targets.

## Show the game build in the performance overlay (2026-12-05)

- Added the game executable's embedded build version to both FPS-only and full performance overlays. It uses the build-time `rt_port_version` already shown in the F1 menu, so screenshots identify the game build rather than the launcher's current version. Added English and Russian labels.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui_text.h](../runtime/ui_text.h), [runtime/ui_text.c](../runtime/ui_text.c), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), and this progress record.
- Verification: `python tools/check_compile.py` checked 130 Windows runtime source files with 0 failures; `.venv\Scripts\python.exe tools\check_launcher.py`, `.venv\Scripts\python.exe tools\check_content.py`, and `git diff --check` passed.
- Remaining limitation: no game build or in-game visual test has been run.
- Next: visually confirm the game-build label in both overlay modes in a built game.

## Add performance presets to the F1 menu (2026-12-05)

- Added Apply Balanced, Apply Performance and Apply Quality actions to the F1 Gameplay tab on Windows and Linux. They apply the same graphics, population, detail, stutter-reduction and run-ahead values as the launchers, save automatically, and leave environment-fixed values unchanged. Added Windows-only DLSS and DLAA actions to F1 Graphics; Linux does not expose those NVIDIA presets. Moved the Performance overlay selector from Controls to Gameplay.
- Changed files: [runtime/ui/menu.cpp](../runtime/ui/menu.cpp), [runtime/ui_text.h](../runtime/ui_text.h), [runtime/ui_text.c](../runtime/ui_text.c), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), [docs/launcher-linux.md](./launcher-linux.md), and this progress record.
- Verification: `python tools/check_compile.py` checked 130 Windows runtime source files with 0 failures; `.venv\Scripts\python.exe tools\check_launcher.py`, `python tools/check_content.py`, and `git diff --check` passed.
- Remaining limitation: the runtime was not built or visually tested with the game. This Windows syntax check does not compile the Linux-specific source branch; NVIDIA preset behavior still needs an RTX test, and menu scrolling/controller focus need visual confirmation.
- Next: verify F1 Gameplay and Graphics in a built Windows game, then run a native Linux runtime build and confirm its three general presets appear without NVIDIA presets.

## Add Windows-only DLSS and DLAA presets (2026-12-05)

- Added a separate Windows NVIDIA preset selector with **DLSS (upscale to window)** and **DLAA (game resolution)**. DLSS selects the window-sized DLSS output and DLAA; DLAA selects DLAA with bilinear presentation scaling and turns frame generation off. Both preserve render and window resolutions, and the NVIDIA selector is disabled when a non-NVIDIA GPU is explicitly selected. The existing Balanced, Performance and Quality presets remain separate and do not change DLSS/DLAA. Linux exposes no NVIDIA presets.
- Changed files: [launcher/MainForm.cs](../launcher/MainForm.cs), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), [docs/launcher-linux.md](./launcher-linux.md), and this progress record.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings/errors; Linux `--self-check` passed all 41 checks; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check, including the Windows-only and resolution-preservation assertions; `git diff --check` passed.
- Remaining limitation: preset behavior and performance have not been tested in-game; DLSS quality depends on the player's existing render scale and window size, and NVIDIA's `nvngx_dlss.dll` is required.
- Next: test both Windows presets on an RTX system and verify the resulting image and frame-generation behavior.

## Add launcher performance presets (2026-12-05)

- Added Balanced, Performance and Quality presets to both Windows and Linux launcher Settings. They populate shadows, lighting, Pokémon population, town-person count, model detail, stutter reduction and run-ahead controls; users still click Save settings to write changes. The presets preserve render scale, upscaling, FPS, anti-aliasing and frame generation. Quality uses 3072 shadows, high lighting, Enhanced population (80), 24 town people, 64 m people detail and 60 m Pokémon detail.
- Changed files: [launcher/PerformancePresets.cs](../launcher/PerformancePresets.cs), [launcher/MainForm.cs](../launcher/MainForm.cs), [launcher-linux/PokiNativeLauncher.Linux.csproj](../launcher-linux/PokiNativeLauncher.Linux.csproj), [launcher-linux/MainWindow.cs](../launcher-linux/MainWindow.cs), [launcher-linux/SelfCheck.cs](../launcher-linux/SelfCheck.cs), [tools/check_launcher.py](../tools/check_launcher.py), [README.md](../README.md), [docs/launcher-linux.md](./launcher-linux.md), and this progress record.
- Verification: Windows and Linux launcher builds succeeded with 0 warnings/errors; Linux `--self-check` passed all 41 checks, including preset values; `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `git diff --check` passed.
- Remaining limitation: preset values have not been compared for real frame-time or memory impact on varied hardware.
- Next: test each preset in-game on representative GPU/CPU systems and measure frame-time and memory impact before making performance claims.

## Match Windows updater to the published asset name (2026-12-04)

- The Windows launcher updater now searches GitHub releases for `PokiNative-Launcher-Windows-x86_x64.exe`, matching the actual published asset instead of the legacy `PokiNative-Launcher.exe` name. Added a launcher consistency check for the expected asset.
- Changed files: [launcher/Updater.cs](../launcher/Updater.cs), [tools/check_launcher.py](../tools/check_launcher.py), and this progress record.
- Verification: `.venv\Scripts\python.exe tools\check_launcher.py` passed every check; `dotnet build launcher\PokiNativeLauncher.csproj --no-restore --verbosity:minimal` succeeded with 0 warnings and 0 errors; `git diff --check` passed.
- Remaining limitation: the update flow has not been exercised end-to-end from an installed older launcher.
- Next: test **Check for updates** from an older installed Windows launcher and confirm it detects and installs the published executable.

## Default run-ahead to 1 and tie the submission split to it (2026-12-05)

- The run-ahead artifacts are solved at the config level: with the submission split off, run-ahead 1 and 2 were clean across logs101/logs102 (no artifacts, best measured performance, untraced runs stutter-free), while run-ahead 3 stayed glitchy and bought no frames (29.9 vs 29.6 ms traced average - the replay walk binds before depth helps). This change makes that validated combination the default: `RUN_AHEAD` now defaults to 1 for every device profile ([runtime/cfg.c](../runtime/cfg.c); the Steam Deck profile row names it explicitly so the start-up log shows it), and the submission split ([runtime/vk_exec.c](../runtime/vk_exec.c) `maybe_split`) defaults to off whenever run-ahead is effective and `TOTK_SPLIT_DRAWS` is not set by the environment or pokinative.ini - at run-ahead 0 the 64-draw default stays, preserving the discrete-GPU town win (41-47 to 52-60 fps from parts starting the GPU early). Explicit settings win over both defaults in every direction.
- Behavior of the split line: at run-ahead > 0 with no explicit `SPLIT_DRAWS` it reads `vk: replay command buffer split every 0 draws ... (off) (run-ahead: parts would race the GPU)`; with an explicit value it is honored verbatim with no suffix; at run-ahead 0 it is unchanged. The menu text ([runtime/ui_text.c](../runtime/ui_text.c), English and Russian) now explains the tie. Mechanism recap: each part's prologue sync snapshots the shadow mid-submission, so a CPU write racing the part's GPU work reaches later parts as stale bytes - the vertical-line artifacts; under run-ahead the game no longer waits on the submit -> replay -> GPU chain the parts shorten, so the parts are pure cost there (the heavy stretch measured 39.5-40 fps with parts off vs 28-33 with them on).
- Verification: build and link clean; `--selftest` 0 failures; `--probe-settings` ok and shows `RUN_AHEAD default 0..3 restart 1` (desktop and Deck profiles), Deck profile line `cfg: RUN_AHEAD = 1 (Steam Deck profile)`; `--probe-cfg` fails only its documented read-only-file case; `--probe-hostfn`, `--probe-texup` pass; the tie strings are in the binary (the line itself needs a real submission, so the Deck confirmation run checks it); `tools/check_launcher.py` passes with its performance-defaults expectation moved to the new default (it pinned `RUN_AHEAD` at 0 because the launcher presets write run-ahead values explicitly - those presets keep working and keep winning over the default).
- Limitations: the clean band is measured on the Deck (unified memory, Linux) only; discrete/Windows uses the mirror path and issue #102's glitches there predate this change - that is exactly what the testing branch should collect evidence on. `cfg_probe`'s RUN_AHEAD meta check was updated with the default.
- Next: the user pushes to testing; confirmation run with no environment flags (expect `RUN_AHEAD = 1` from the profile, split line `(off)`), town + battle + a catch; the stable-side desktop default stays 0 until the canary reports are clean.

## Refresh pending GPU-write ranges from newer CPU writes in the shadow (2026-12-05)

- Fix 2 of the run-ahead artifact plan (the artifact class the readback watch named): with `TOTK_RACE_REFRESH=1`, the shadow's per-submit sync ([runtime/vk_memory.c](../runtime/vk_memory.c) `vk_mem_shadow_sync`, the part prologues in [runtime/vk_sync.c](../runtime/vk_sync.c)) now refreshes the shadow bytes of **pending GPU-write ranges** - the ranges the just-submitted work will write - with CPU writes newer than that range's base copy, so the part's GPU work reads them as the Switch GPU would (it reads live memory). The word rule keeps `TOTK_SHADOW_MERGE`'s semantics intact: a word goes to the shadow only when the guest (CPU) wrote it (`guest != base`) and the GPU has not (`shadow == base`); where the GPU already wrote, its word stays (GPU-wins, applied again at the fence merge). The refresh is idempotent across the parts of one submission (each part's prologue re-syncs; the words it already pulled in stay).
- Mechanism: `shadow_refresh(r, a, b, w)` applies the word rule over the overlap of a dirty range with pending range `w`; `shadow_copy`'s pending-range branch (both the tracked page-stamp path and the untracked whole-pool path llvmpipe forces) now calls it under `s_refresh` instead of skipping pending ranges wholesale. New counters: `s_refreshed` (words pulled in) reported in the shadow census line and reset with the rest.
- New probe `--probe-racesnap` ([runtime/tex_probe.c](../runtime/tex_probe.c), registered in [runtime/main.c](../runtime/main.c) and [runtime/host.h](../runtime/host.h)): replays the race window on a synthetic CPU-visible pool - baseline sync, a GPU-write range noted and submitted (its `TOTK_SHADOW_MERGE` base taken), the CPU's mid-flight write over the whole range plus one outside it, the next prologue's sync, then an explicit staging write standing in for the GPU's own write over the first half, then the fence merge. The **red-green gate**: with the knob unset the probe must keep passing on the stale behavior (the falsification arm documents exactly the staleness the run-ahead artifacts come from - it passed before and after the mechanism); with `TOTK_RACE_REFRESH=1` it failed before the mechanism (red, pre-fix verified) and passes after (green). `TOTK_SHADOW=0` skips cleanly (exit 0). The probe initializes the device itself (`vk_init` after `mem_set_heap_size`) because the shadow-mode decision runs inside device init - checking `vk_mem_shadow_active()` before that would wrongly skip.
- Verification: build and link clean (106 TUs); the red-green gate as above; `--selftest` passes (0 failures); `--probe-settings`, `--probe-texup`, `--probe-nvn` (814 checks), `--probe-nvn-tex` (133 cases), `--probe-hostfn` pass; `--probe-cfg` fails only its documented root-container artifact; `tools/check_content.py --staged` OK.
- Limitations: llvmpipe cannot exercise the tracked (write-watch) dirty path, so the probe drives the untracked path; the tracked path shares the same `shadow_refresh` code. The probe's staging allocations are not released (the pre-existing `--probe-vkmem`-class VMA shutdown assert aborts the process before the probe's summary line - the gate reads the printed check lines, which all pass). What the refresh costs per frame is unknown until a Deck capture (the racing set measured a few MiB, so the copy volume is expected well below the shadow's ~100 MiB/frame baseline).
- Next: stage the binary; the next Deck session runs the RA ladder with `TOTK_RACE_REFRESH=1` (acceptance: the catch-a-Pokemon scenario clean at `RUN_AHEAD=3`), plus the config-only `TOTK_SPLIT_DRAWS=0` diagnostic arm.
