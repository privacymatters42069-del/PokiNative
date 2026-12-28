# Violet memory hierarchy in PokiNative (2026-11-16)

This is an ownership and accounting map for the local Violet 4.0.0 build. It combines static data flow with the saved startup traces in `build/memory-budget-startup.log` and `build/memory-chain-probe.log`. A matching size or address containment does not by itself prove a C++ parent-child relationship.

## The two chains

```text
PokiNative guest-memory runtime (runtime/memory.c)
  application ceiling: 3285 MiB by default, plus optional resolution allowance
  reported through GetInfo 21/22; enforced on newly committed guest pages
    |
    +--> Nintendo SDK StandardAllocator / CentralHeap
    |      startup physical map: 3165.5 MiB guest address range
    |      separate earlier map: 27.2 MiB
    |      later mappings lie inside the 3165.5 MiB range
    |        |
    |        +--> game allocation wrapper main+0xb40eb0
    |               global SDK allocator instances at main+0x4740ee0
    |               350 / 268 / 50 MiB backing requests
    |                 --> matching NVN pools in main+0x1587a5c
    |
    +--> Nintendo SDK QueryMemoryInfo
           game function main+0x2b7da90: queried field (~91.082 MiB)
           + fixed 2920 MiB = GlobalHeap total (~3011.082 MiB)
           GlobalHeap object main+0x4763918
           immediate stored parent: main+0x47639c8

Violet trinity_config (game policy; main+0x146e5f0)
  +--> named TrinityHeapType allocations via main+0x11e1a60
  |      JobScheduler 90, Gfx2 900, Vfx2 68, Physics 140,
  |      Ui2d 32, Fs 800, Lua 104, Sound 64, EventSystem 8,
  |      Object 256 MiB
  +--> nested graphics sizes 350 / 268 / 50 MiB
         --> the matching requests and NVN pools above
```

The top runtime ceiling is an application-memory accounting limit, not 3285 MiB of host VRAM. The 64 GiB alias reservation is virtual address space, not committed RAM. Host Vulkan allocations have their own VMA and driver budget. All these numbers describe different layers and must not be added together.

## Field model visibility

This section and the two after it describe PokiNative's settings. How the game itself handles these distances is in [draw-distance-and-lod.md](draw-distance-and-lod.md).

The Violet 4.0.0 component sensor can have model metadata before the first draw. `runtime/sv_detail.c` reads the model handle at component `+0x308`, the local sphere radius at model `+0x30c`, the scale at scene `+0xc0` and the existing distance offset at scene `+0x7b0`. The extra distance is the scaled radius minus the offset, with a minimum of zero. The largest absolute scale accounts for nonuniform scaling.

Change **Object view distance** in F1 → Distance & Detail during play. In `[display]`, `field_promotion = 0` disables automatic promotion, `1` is the default and `2` multiplies the base activation distances below by 1.5. The optional bounds index loads at startup even at `0` so it is available when you enable promotion.

Promotion applies to individual `objects_un_` models using the 110/165/220/275 m profile on the direct sensor path. The scaled radius selects the minimum activation distance before extent compensation:

| Radius (m) | Base activation (m) |
|---|---:|
| Below 2 | 110 |
| 2 to below 5 | 165 |
| 5 to below 15 | 275 |
| 15 to below 50 | 550 |
| 50 to below 150 | 1,100 |
| 150 and above | 1,760 |

For promoted models, `recomp/gen.py` shifts activation, removal, preload and release together and lets dormant scenes evaluate their sensors within the extended range. Other components keep their own thresholds. Shared profiles, mesh LOD and memory limits stay unchanged. Long, narrow objects can qualify for a large increase, and more models may stay resident.

Setup's shader census writes `field-bounds.bin` next to `romfs-index.bin`. The runtime looks up each model path as the scene is evaluated, applying the current scale. A missing index, different image or active RomFS mods cause the runtime to learn bounds from live models instead. Unknown models initially preload at the game's distance. Valid paths can reuse the learned radius for the rest of the session. Instance groups (`ins_`) are excluded.

With promotion disabled, for smaller objects and for the three larger profiles, only the inner thresholds get extent compensation from loaded metadata. Corrections that would reach the outer thresholds are skipped in this mode.

## Combined model distance (CLOD)

In F1 → Distance & Detail → Combined models, **Group detail distance** (`clod_detail` in `[display]`) scales both switching distances of each group by 1, 1.25, 1.5, 2 or 3. Original Game uses 1, Recommended uses 1.5; Ultra uses 3. Changes take effect during play. The game retains its previous choice between the two thresholds.

`sv_clod_limit` adjusts the squared comparison in `recomp/gen.py` without writing to the group. It checks member handles and resident model references only where the result could change. Missing or unresolved members leave the game's threshold intact. Individual streaming and mesh distances still apply, so the selected factor is an upper bound. See [the mountain replay](draw-distance-and-lod.md#when-a-whole-group-changes-shape-combined-models-clod).

## Terrain detail distance

The ground is a quadtree of tiles, 500 m at the coarsest level. A tile splits into four while the camera is closer than the distance for its level. The terrain object (vtable main+0x449d098) holds these distances as a float table at `+0xb8`, coarsest first (994.4, 464.0, 198.9, 66.3, 0), and a base distance (25) at `+0xf0` that is added to each entry. The terrain update main+0xc4fbc0 stores the base every frame. The split test main+0x208b038 and the tile walk main+0xb7ae24, which writes the tile list for the GPU, both read the same two fields.

`recomp/gen.py` routes the store of the base through `sv_terrain_base` in `runtime/sv_detail.c`, which multiplies the table and the base by `terrain_detail`. It only changes a table that matches the game's formula for the tile size; any other table keeps the game's distances and is logged once. Set `terrain_detail` under `[display]` in `pokinative.ini` or in the F1 menu (Distance & Detail). It changes at once. `1` is the original game.

Software-rendered savestate replays showed broken cliffs at every factor, including `1`. The test stand-in for the write watch caused this: an older build without the terrain code showed it too, and the current build was correct in 3 of 3 runs with the stand-in off and in 3 of 3 with all writing threads paused during its scans. With paused threads the terrain was correct at 1, 1.5, 2, 2.5 and 3. The tile list was not full at 3 (208 of 4,096 entries at most).

## Object, cliff and people distances

These settings are in `[display]` and in F1 under Distance & Detail. Object view distance and the `people_shown` limit change during play. Wild Pokémon population and view distance also change during play. Recommended defaults to 2x terrain, 2x cliffs, 2x objects, 3x tree detail, 2x ground item visibility and promotion level 1, with original values for people and Pokémon.

- `object_detail` and `cliff_detail` (1, 1.5, 2, 2.5 or 3) multiply the mesh switch distances of the game's `field_graphic` table. Objects are the entry itself and the size classes below 60 m; cliffs and mountains are the three larger classes. They change which mesh is drawn, not when an object appears. Rows that do not hold the game's distances, such as those of a LOD mod, stay as loaded.
- `people_view` (48, 70 or 100 m) moves the thresholds at which town people and placed Pokémon appear and leave. They share the sensor profile 47.5/49.5/67.5/69.5 m; in the savestate examined, all 168 components with it belonged to them. All four thresholds move together.
- `item_view` (default 2) adds 55 m per extra multiple to all four visual thresholds of `itemball_` scenes. The event sensor keeps its original distances.
- `tree_detail` (default 3) scales the terrain tree mesh thresholds. `tree_view` (default 1) scales the tree group visibility radius. Both support 1, 1.5, 2, 2.5 and 3.
- `population` (0, switch, switch2, enhanced, extreme) sets the roaming limit to 0, 15, 40, 80 or 120. Zero also reduces the removal radius to zero.
- `pokemon_view` (auto, 40, 60, 100 or 150 m) sets how far away wild Pokémon appear, in `runtime/sv_detail.c`. The Lua VM hook checks the active spawn manager and updates its numeric fields. `auto` is the game's 40 m, or 60 m with a higher population. In an earlier test 150 m caused flicker and vanishing trees; it has not been retested since the memory model changed.

## Long-session diagnostics

For a travel-and-return test, enable runtime logging and put these keys in the existing `[diagnostics]` section of `build/game/pokinative.ini` (or the equivalent path in a custom installation), then restart the game. Note any existing values so they can be restored afterward:

```ini
trace = perf,sched
flight = 1
flight_spike_ms = 100
flight_thumbs = 0
```

In the updated game, `people shown` reports a frame number, GlobalHeap, quality slots, process working set and private memory, and device-local VRAM together every 600 valid samples (every 120 with `trace = perf`) when the expected game structures are present. This also works at the default people limit. Windows private memory is private commit; Linux reports resident anonymous memory instead. The VRAM line distinguishes the driver's estimated usage and budget from the fallback VMA block allocations and heap size. The values overlap and are not a measure of memory exclusively outside GlobalHeap. A missing value is reported as unavailable. The structure offsets were established for Violet 4.0.0; the line is only emitted when its existing checks succeed, and Scarlet still needs verification.

The flight recorder saves `frames.tsv` in a `flight` directory next to the game executable's parent directory (`build/flight` for the default installation) for frames over 100 ms (at most one automatic spike trigger per 10 seconds) and after F8. It waits for 30 more presents before writing, so a crash or exit immediately after a spike can leave no dump. `flight_thumbs = 0` prevents game screenshots from being included; confirm the startup log says `no thumbnails`. Scheduler reports are aggregates over 120 presents, not a per-frame thread trace, so they may not identify the cause of an individual spike. A thread that waits 100 ms or longer for a virtual core also logs `sched: core stall:` with the thread holding that core and where it is, then `sched: core stall over:` with the whole wait (at most 100 lines a run). Tracing itself has overhead and repeated dumps consume disk space.

Record a repeatable scene and route at the beginning, travel and return after the slowdown, then restart and repeat the same scene. Save the game log and relevant `frames.tsv` files before another run rotates the log; check for the 64 MiB log-cap warning, which means later file output is missing. Restore the previous diagnostic values and restart after testing. Share reports only after checking them for personal paths or other sensitive information; do not share game files, keys, or screenshots.

## Proven links and their evidence

| Link | Evidence | Scope |
| --- | --- | --- |
| Runtime ceiling to SDK report | `runtime/memory.c` defines `DEFAULT_POOL=0xCD500000`, reports `L.pool` for GetInfo 21 and used pages for 22, and checks new alias commits against that pool. | Code, default path. `TOTK_APP_POOL` and resolution allowance can change the value. |
| SDK mapping to nested maps | Physical map #2 is `0x57a280000..0x640000000` (3165.5 MiB). Each logged later map #3-#20 of at least 8 MiB lies within this address interval. Map #1, 27.2 MiB, is separate. | Observed startup address ranges; no claim about every unlogged small map. |
| Graphics sizes to NVN pools | `main+0x146e5f0` changes 384/320/48 to 350/268/50 MiB. The wrapper requests precisely those sizes with 4096-byte alignment; `main+0x1587a5c` then initializes NVN pools of those sizes. | Static table flow plus live startup trace. |
| NVN backing to SDK allocator | `main+0xb40eb0` selects one of two allocator objects at `main+0x4740ee0` with a 72-byte stride and imports `nn::mem::StandardAllocator::Allocate`. The SDK call chain continues through `CentralHeap`, `TlsHeapCentral` and `VammManager` to physical page mapping. | Observed wrapper calls and imported target; this is the backing-storage path. |
| SDK memory report to GlobalHeap | `main+0x2b7da90` calls `nn::os::QueryMemoryInfo`, reads its `+0x20` field, adds `0xB6800000` (2920 MiB), and passes the result to `main+0x13eca54` for the static GlobalHeap object. In one capture the result was 3011.082 MiB. | Code and one live initialization sample. |
| Trinity names to their sizes | `main+0x11e1a60` passes the config's first group and original `TrinityHeapType::*` strings to `main+0x11e3664`; that function allocates each named heap through the supplied allocator interface. | Static game-code flow. Ten requested sizes total 2462 MiB, but are not an additional kernel map. |

## Links still unproven

1. **Trinity Gfx2 versus the 350/268/50 MiB NVN backing.** The three pool sizes are in the nested Trinity configuration, but their observed backing-storage calls go through the SDK `StandardAllocator` path. The pool-setup helper also has an object allocator; one observed object had a 256 MiB field and a zero-byte request. This cannot be the direct 350 MiB backing allocator. A size-table relationship is proven; an object ownership relationship to the named 900 MiB `Gfx2` heap is not.
2. **GlobalHeap versus the named Trinity heaps.** The GlobalHeap's stored immediate parent is a static allocator object at `main+0x47639c8`. The named heap constructor instead receives its allocator through a Trinity manager interface. We have not observed a pointer joining these objects, so the named sizes must not be presented as subdivisions of the 3011 MiB GlobalHeap.
3. **All SDK internal bookkeeping.** Address containment shows later mappings reuse the 3165.5 MiB guest range. It does not expose the SDK's complete page ownership or all smaller allocations.

## What this says about changing MiB values

The game's config, `GlobalHeap` calculation, SDK allocator, and runtime ceiling are separate decisions. Increasing one number does not automatically expand its children or give them independent space. In the earlier 4K experiment, enlarging the 268 MiB pool coincided with lost NPCs and Pokemon; this analysis does not identify a safe replacement size or prove a single cause for despawning. The live startup `0x10801` came from a 512 KiB SDK page request when only about 0.164 MiB remained under the runtime ceiling; it happened before world streaming and does not identify a specific scene heap.

The opt-in 4096-shadow experiment recorded in `docs/progress.md` later raised the runtime report, the SDK's initial map, Violet's GlobalHeap and its compressible NVN pool by the same 180 MiB. The SDK map grew automatically from its memory query; no SDK binary patch was needed. GlobalHeap required its own game patch. Despite all four increases, the early `0x10801` request still had about 0.164 MiB of headroom in both modes. This startup result does not establish whether the larger budgets preserve world objects during play.

## More game memory (`more_game_memory`)

Issue #159: with mods, 4K output or large crowds the SDK can ask for more than the application pool still has (`MapPhysicalMemory` fails with `0x10801`) and Violet aborts in `OnAllocationFailed`. `more_game_memory = 1` under `[compatibility]` raises two numbers by the same 1084 MiB: the application pool (`runtime/memory.c`) and the fixed term of GlobalHeap at `main+0x2b7db00` (patch set `global_heap`, the value comes from the patch page). The NVN pools and the named Trinity heaps keep their sizes, unlike the retired tests below. It is off by default, does nothing when `TOTK_APP_POOL` is set, and does nothing where the generator did not find the GlobalHeap instruction.

The pair of amounts is the one a player reported in issue #159 (Violet on Linux, 1080p, one session of almost two hours on their own modified build, GlobalHeap peak 3090 of 4095 MiB). This implementation has not been run with the game. Still to check: a loaded world on Violet and Scarlet, the reporter's 4K texture pack, whether people and Pokémon keep appearing, and savestates taken with the other setting.

## Retired +512 MiB stress test (2026-11-16)

The removed `Test-Memory-Plus512.cmd` launched the preview launcher with `TOTK_MEMORY_PLUS512_TEST=1` for one process. It raised the runtime application ceiling 3285 -> 3797 MiB, the fixed term in GlobalHeap 2920 -> 3432 MiB, all ten verified Trinity named heap values by 512 MiB each, and four verified nested graphics values (18/350/268/50 -> 530/862/780/562 MiB). The SDK's initial physical map grew from its memory query; there was no separate SDK binary patch. The test was deliberately overcommitted if these heap requests drew from one parent: the ten named sizes alone grew from 2462 to 7582 MiB. It did not alter unrelated dynamic allocations, unverified config fields, host VRAM, or the 64 GiB virtual reservation.
Violet has no `HeapDef` table to increase; that older path is for TotK (see `docs/progress.md`).

An automated `--boot` run with this flag reached the first NVN call successfully (925 SVCs, 11 threads, 624 host calls). Its trace confirmed all fourteen table edits. It did not reach a loaded world or prove that those heaps can all be committed. The early SDK `0x10801` still occurred with ~0.164 MiB free. The separate +180 MiB shadow-budget mode also reached `--boot` after the GlobalHeap patch became shared.

The full launcher run at 20:31 failed during startup (`build/memory-plus512-tests/20261116-203125-plus512-failed.log`). The runtime ceiling was 3797 MiB; the SDK mapped 3677.5 MiB at startup. The GlobalHeap reported 3523.082 MiB. The three initial NVN pools really requested 862, 780 and 562 MiB. Later `MapPhysicalMemory` failed for a new 369.5 MiB request with only 45.414 MiB free; then 13.25 MiB failed with 8.414 MiB free and 0.5 MiB failed with 0.164 MiB free. Violet logged `OnAllocationFailed` and the SDK aborted. The final `svc #0x26 unknown` is the unimplemented Break used by that abort, not the initial failure. This demonstrates that raising each confirmed game budget by 512 MiB while raising the application ceiling by only 512 MiB is insufficient for startup. It does not identify a safe alternative budget layout.

### Split-report follow-up

The removed split-report variant raised the runtime's guest-page commit allowance while `GetInfo` still reported 3797 MiB to the SDK, so the SDK's initial map remained 3677.5 MiB. `Test-Memory-Split.cmd` used 4096 MiB extra for its child launcher. It created an inconsistent total-versus-used report and was strictly a diagnostic experiment.

Automated, hidden, time-limited starts with identical +512 game heap values showed: +1024 MiB commit-only allowance exhausted and aborted with `OnAllocationFailed` (`split1024-timed.stderr.txt`); +2048 MiB ran for 35 seconds beyond frame 1200 with no `0x10801` (`split2048-timed.stderr.txt`); +4096 MiB ran for 45 seconds beyond frame 1800 with no `0x10801` (`split4096-timed.stderr.txt`). The latter two were stopped by the test timeout while in the menu; neither demonstrates stable play in a loaded world. The comparison supports the diagnosis that extra runtime commit headroom, separate from the SDK's reported starting size, resolves this particular startup failure.

The maintainer's full `Test-Memory-Split.cmd` playtest (`build/memory-plus512-tests/20261116-204758-plus512-split.log`) reached the world and exited on window close after more than 10,000 frames, with no `0x10801`, `OnAllocationFailed` or fatal error. NPCs and Pokemon nevertheless despawned. The game-visible GlobalHeap total was only 3523 MiB, while the sampled used counter remained 4934-5158 MiB for most of the run; the town-person manager reported one quality slot despite a `People shown` limit of 48. Later the used counter wrapped, the existing narrow correction reset it, and quality slots eventually rose to 10. In the earlier positive +180 MiB shadow run, the comparable samples were 2632-2823 / 3191 MiB and 10 quality slots. The split test therefore removed the kernel commit failure but did not give Violet consistent internal accounting or prove that its streaming and visibility policies had more usable capacity. The quality-slot collapse is a strong correlate of the reported missing NPCs; the log cannot prove that every missing NPC or Pokemon had that same cause. Do not treat this split-report configuration as a gameplay fix.

After the playtest, the +512 and split-report patch sets, runtime allowance, and test launchers were removed. The targeted 180 MiB shadow-budget experiment remains available. The captured logs stay under ignored `build/` for analysis. Nothing was committed or pushed.
