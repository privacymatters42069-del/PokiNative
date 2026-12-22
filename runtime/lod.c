// PokiNative: the LOD bias of Violet's patch set lod_bias (tools/fps_patches.py).
//
// Two sites in main load a float from an object right before a virtual call that takes it as its argument; a
// third-party frame-rate and camera mod for Violet replaces both with -15.0 and calls it the LOD bias (read for
// behaviour only; docs/progress.md 2026-11-02). With the set on (TOTK_LOD=1) both load the float at patch page +72,
// which this file sets from TOTK_LOD_BIAS (default -4, the menu's; the mod's -15 makes near objects vanish; a lower
// value is meant to keep detailed models and far
// objects longer).
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#define PAGE_LOD_BIAS 72   // byte offset on the patch page (recomp/patches.py layout)
#define PAGE_LOD_FREEZE_HOST 0xe70   // Match tools/fps_patches.py. Scripted walks use 0xf70.
#define PAGE_LOD_COMBINE_HOST 0xf60  // host wrapper of set lod_combine (tools/fps_patches.py)
#define COMBINE_WORKER 0x11647c8     // the gflib3 scene-combine LOD worker (combine_lod_entity.cpp)
#define HID_ZR (1ull << 9)          // the overworld throw button (input.h: libnx HidNpadButton bits)

static void host_lod_freeze(Cpu *c);
static void lod_release_init(void);
static void lod_dtor_init(void);
static void host_lod_combine(Cpu *c);
static void host_lod_dtor(Cpu *c);
static int combine_on, combine_who;
static uint64_t combine_worker, combine_frame_calls, combine_prev_calls, combine_total, combine_guard_skipped;
static void lod_parse(void);               // the knob block, defined below (lod_init reads it first)

void lod_init(void) {
    lod_parse();   // the knobs are read before anything else, so the local boot smoke exercises this path
    int set = rt_patch_set("lod_bias");
    if (set < 0 || !rt_patch_page()) {
        rt_log("lod: patch set lod_bias %s - the LOD instrumentation stays INERT (no page: "
               "generated/patches.h does not match the lift's patch table)",
               set < 0 ? "is missing" : "has no patch page");
        return;
    }
    const char *e = cfg_get("TOTK_LOD_BIAS");
    float v = e && *e ? strtof(e, NULL) : -4.0f;
    memcpy((uint8_t *)rt_patch_page() + PAGE_LOD_BIAS, &v, sizeof v);
    rt_log("lod: patch set lod_bias %s; bias %g (TOTK_LOD=1 turns it on, TOTK_LOD_BIAS sets the value)",
           rt_patch_enabled(set) ? "on" : "off", (double)v);
    int freeze = rt_patch_set("lod_freeze");
    if (freeze >= 0) {
        // The entry exists whenever the set does: with the set off the sites keep their original call and never come here.
        rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_FREEZE_HOST, host_lod_freeze);
        // The storm guard holds the selection calls inside its window as well (v10, logs108: the visible
        // popping that survived the combine hold is on terrain, and terrain is the candidate for this path).
        // The generated dispatch reads rt_patch_on at every site, so force-enabling here is enough.
        int guard = cmd_storm_guard_mode();
        if (!rt_patch_enabled(freeze) && guard) {
            rt_patch_enable(freeze);
            rt_log("lod: patch set lod_freeze force-on (the storm guard holds the selection calls in its window)");
        }
        rt_log("lod: patch set lod_freeze %s (TOTK_THROW_LOD_FREEZE opens a window on each ZR press)%s",
               rt_patch_enabled(freeze) ? "on" : "built, off",
               guard && !rt_patch_enabled(freeze) ? "" : "");
    }
    int combine = rt_patch_set("lod_combine");
    if (combine >= 0) {
        rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_COMBINE_HOST, host_lod_combine);
        combine_on = rt_patch_enabled(combine);
        combine_worker = ldr_module(0)->base + COMBINE_WORKER;
        rt_log("lod: patch set lod_combine %s (counts the scene-combine LOD worker's calls per frame)",
               combine_on ? "on" : "built, off");
    }
    lod_release_init();
    lod_dtor_init();
}

// ---- v24: the refcount clamp (TOTK_LOD_RELEASE_CLAMP, off).
// The destroyer (logs124 tex-watch): ONE caller, main+0xd5c0d8, finalizes every texture the storm windows
// release (698/53.5 MiB, 471/29.0 MiB) - the D2 destructor chain of a refcounted LOD-tier resource holder
// (secondary vtable main+0x44d3838: AddRef main+0x939a10, Release main+0x939a64; the 32-bit refcount sits
// at primary+0x28, i.e. +8 from the secondary subobject whose vtable dispatches here). Under the race model
// the holder's destruction runs against the replacement content's creation, and destruction winning is the
// vanish + the coarse repopulate. The clamp DELAYS the final Release through the animation window instead
// of dropping it: the wrapper blocks the calling thread until the window closes, then performs the real
// Release on the same thread. The arithmetic stays exact - a holder the game re-acquired inside the window
// releases 2->1 and survives (the decrement the game asked for, late); a never-re-acquired one releases
// 1->0 and the game's own destructor chain destroys it after the swap settled (the ~700 TextureFinalizes
// ride that one delayed call - blocking it stalls the whole walk, nothing finalizes inside the window).
// No synthetic calls, no queue bookkeeping; the delayed call IS the prevented one.
// TOTK_LOD_RELEASE_CLAMP=2 is the audit arm: log every final in-window Release (object, caller, count)
// and change nothing - it names the ordering thread and the per-throw volume before the blocking arm runs.
// The secondary vtable's Release slot is rewritten to the page host here, behind a verify-read guard
// (the slot must hold the real Release; anything else = fail-open, no patch).
#define RELEASE_FN 0x939a64ull       // the secondary interface's Release (decrement, destroy-on-zero)
#define SECONDARY_VT 0x44d3838ull    // the class's secondary vtable (offset-to-top -0x20); slot [3] = Release
#define PAGE_LOD_RELEASE_HOST 0xf90  // page-host slot of the clamp wrapper (registry: 0xe00-0xff0)
#define RELEASE_CLAMP_CAP 16         // simultaneous clamped objects (threads); beyond it, fail-open

static int release_clamp;            // 0 off, 1 block-and-delay, 2 audit
static uint64_t release_target;      // the real Release, dispatched after the wait
static uint64_t lod_rd64(uint64_t addr);   // guarded guest read, defined below
static uint64_t clamped_objs[RELEASE_CLAMP_CAP];
static struct { uint64_t clamped, restored, destroyed, audit, anon; } release_stats;

static void host_lod_release(Cpu *c);

static void lod_release_init(void) {
    const char *rc = cfg_get("TOTK_LOD_RELEASE_CLAMP");
    release_clamp = rc && *rc ? (!strcmp(rc, "2") ? 2 : !strcmp(rc, "0") ? 0 : 1) : 0;
    if (!release_clamp) return;
    const RtLoaded *main = ldr_module(0);
    uint64_t expect = main->base + RELEASE_FN;
    // The decode's slot index was wrong twice (each smoke's fail-open named the mismatch), so the slot is
    // found by content: scan the secondary vtable's pointer region for the Release itself. The header
    // (offset-to-top, typeinfo) sits before the function slots and the exact layout is uncertain, so the
    // window covers words before and after the recorded base; the dump below settles the layout if
    // nothing matches.
    uint64_t slot = 0;
    for (int64_t off = -0x10; off <= 0x30; off += 8) {
        if (lod_rd64(main->base + SECONDARY_VT + (uint64_t)off) == expect) {
            slot = main->base + SECONDARY_VT + (uint64_t)off;
            break;
        }
    }
    if (!slot) {
        rt_log("lod release: the Release main+%#llx is not among the secondary vtable's pointers - "
               "not patched (fail-open); the region's words:", RELEASE_FN);
        for (int64_t off = -0x10; off <= 0x30; off += 8)
            rt_log("  main+%#llx: %016llx",
                   (unsigned long long)(SECONDARY_VT + (uint64_t)off),
                   (unsigned long long)lod_rd64(main->base + SECONDARY_VT + (uint64_t)off));
        release_clamp = 0;
        return;
    }
    release_target = expect;
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_RELEASE_HOST, host_lod_release);
    uint64_t host_addr = (uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_RELEASE_HOST;
    memcpy((void *)(uintptr_t)slot, &host_addr, sizeof host_addr);
    if (lod_rd64(slot) != host_addr) {   // the write did not stick (read-only mapping): fail-open
        rt_log("lod release: the vtable page rejected the write - not patched (fail-open)");
        release_clamp = 0;
        return;
    }
    if (!cmd_storm_guard_mode())
        rt_log("lod release: NOTE - TOTK_LOD_STORM_GUARD is off, so no windows open and nothing is clamped");
    rt_log("lod release: clamp %s - the holder's final Release is delayed through the storm window "
           "(count at primary+0x28, Release main+%#llx; =2 audits only)",
           release_clamp == 2 ? "audit" : "on", RELEASE_FN);
}

static int lod_clamp_claim(uint64_t obj) {
    for (int i = 0; i < RELEASE_CLAMP_CAP; i++)
        if (__atomic_compare_exchange_n(&clamped_objs[i], &(uint64_t){0}, obj, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED))
            return 1;
    return 0;
}

static void lod_clamp_drop(uint64_t obj) {
    for (int i = 0; i < RELEASE_CLAMP_CAP; i++)
        if (__atomic_load_n(&clamped_objs[i], __ATOMIC_RELAXED) == obj)
            __atomic_store_n(&clamped_objs[i], 0, __ATOMIC_RELAXED);   // only the owning thread drops its own slot
}

static void host_lod_release(Cpu *c) {
    uint64_t obj = c->x[0];              // the secondary subobject; the primary sits at obj - 0x20
    uint32_t count = (uint32_t)lod_rd64(obj + 8);   // the refcount at primary+0x28
    int guard = cmd_storm_guard_mode();
    int in_window = guard && cmd_storm_guard_peek();
    if (!in_window || count != 1) {      // not final, or no window: perform the Release as the game asked
        c->pc = release_target;
        rt_dispatch(c);
        return;
    }
    char d[96];
    uint64_t caller = c->x[30];
    if (release_clamp == 2) {            // the audit arm: name it, change nothing
        __atomic_add_fetch(&release_stats.audit, 1, __ATOMIC_RELAXED);
        rt_log("lod release: final in-window Release obj=%016llx count=%u caller=%s t=%llu",
               (unsigned long long)obj, count, ldr_describe(caller, d, sizeof d),
               (unsigned long long)plat_now_ms());
        c->pc = release_target;
        rt_dispatch(c);
        return;
    }
    // The blocking arm. A second Release of an object we already hold must not destroy it mid-window
    // (the count still reads 1): it waits with the first and both perform at the close.
    int ours = lod_clamp_claim(obj);
    if (!ours) {
        int known = 0;
        for (int i = 0; i < RELEASE_CLAMP_CAP && !known; i++)
            known = __atomic_load_n(&clamped_objs[i], __ATOMIC_RELAXED) == obj;
        if (!known) {                    // the claim table is full: fail-open, release normally
            __atomic_add_fetch(&release_stats.anon, 1, __ATOMIC_RELAXED);
            c->pc = release_target;
            rt_dispatch(c);
            return;
        }
        rt_log("lod release: second Release of the clamped obj=%016llx - blocked with the first", (unsigned long long)obj);
    } else {
        __atomic_add_fetch(&release_stats.clamped, 1, __ATOMIC_RELAXED);
        rt_log("lod release: clamped obj=%016llx count=%u caller=%s (holds until the window closes)",
               (unsigned long long)obj, count, ldr_describe(caller, d, sizeof d));
    }
    uint64_t t0 = plat_now_ns();
    while (cmd_storm_guard()) plat_yield();   // the full guard: its watchdog closes a stuck window from here
    if (rewind_rewound()) {              // the window's memory was rewound: the rerun's own teardown handles
        lod_clamp_drop(obj);             // these objects - a deferred Release here would destroy a
        rt_log("lod release: obj=%016llx stands down, the window's memory was rewound",
               (unsigned long long)obj); // resurrected object a second time
        return;
    }
    uint32_t now = (uint32_t)lod_rd64(obj + 8);
    if (!ours && !now) {                 // the first waiter's Release already destroyed it: ours would be a
        lod_clamp_drop(obj);             // double release on freed memory - the check makes the paired
        rt_log("lod release: obj=%016llx destroyed by the first waiter, second Release skipped",
               (unsigned long long)obj);
        return;
    }
    if (ours) {
        if (now > 1) __atomic_add_fetch(&release_stats.restored, 1, __ATOMIC_RELAXED);
        else __atomic_add_fetch(&release_stats.destroyed, 1, __ATOMIC_RELAXED);
        rt_log("lod release: performed after %llu ms obj=%016llx count=%u -> %s",
               (unsigned long long)((plat_now_ns() - t0) / 1000000ull), (unsigned long long)obj, now,
               now > 1 ? "restored (re-acquired in the window; survives at count-1)"
                       : "destroyed (never re-acquired; the game's own chain runs late)");
    }
    lod_clamp_drop(obj);
    c->pc = release_target;
    rt_dispatch(c);
}

void lod_release_report(void) {
    if (!release_clamp) return;
    uint64_t clamped = __atomic_exchange_n(&release_stats.clamped, 0, __ATOMIC_SEQ_CST);
    uint64_t audit = __atomic_exchange_n(&release_stats.audit, 0, __ATOMIC_SEQ_CST);
    if (clamped || audit)
        rt_log("lod release: window summary - %llu clamped (%llu restored, %llu destroyed late)%s%llu audit finals",
               (unsigned long long)clamped, (unsigned long long)__atomic_exchange_n(&release_stats.restored, 0, __ATOMIC_SEQ_CST),
               (unsigned long long)__atomic_exchange_n(&release_stats.destroyed, 0, __ATOMIC_SEQ_CST),
               audit ? ", " : "", (unsigned long long)audit);
    uint64_t anon = __atomic_exchange_n(&release_stats.anon, 0, __ATOMIC_SEQ_CST);
    if (anon) rt_log("lod release: %llu releases failed the clamp claim (table full) and ran normally", (unsigned long long)anon);
}

// ---- v25: the destructor clamp (TOTK_DTOR_CLAMP, off).
// v24 clamped the secondary interface's Release and the logs125 runs showed the destruction never goes through
// it: the container clear calls the holder's destructor directly. The destructor BODY is the class's primary
// vtable slot [0] (main+0xd5be78; the decode self-confirmed the slot by its own address), so the clamp moves
// there: the slot is rewritten to the page host behind a content scan (the slot must hold the body itself;
// anything else = fail-open), and the wrapper holds every in-window destruction until the storm window closes,
// then dispatches the real body on the same thread. The holder stays alive through the window (bounded by the
// window), its tier-table textures stay registered, and the finalization runs after the swap settled - the
// race the user's model names (destruction against the replacement content's creation) is serialized instead
// of lost. TOTK_DTOR_CLAMP=2 is the audit arm: log every in-window destruction (this, caller) and change
// nothing. The claim table is the release clamp's (cap 16); a container clear is a single thread walking its
// entries, so one held claim parks the whole clear and the cap is headroom, not a limit.
#define DTOR_BODY 0xd5be78ull        // the D2 destructor body (walks the three-tier table, finalizes every texture)
#define PRIMARY_VT 0x44d3808ull      // the class's primary vtable; slot [0] = the body
#define PAGE_LOD_DTOR_HOST 0xe60     // page-host slot of the dtor clamp wrapper. First pick 0xf50 collided with
                                     // cmd_trace's Model/ForceLod host - the collision fires only when
                                     // TOTK_CMD_TRACE=1 also registers (a knob-combination the per-knob smokes
                                     // missed; the full-env boot smoke now runs before every handover).

static int dtor_clamp;               // 0 off, 1 block-and-dispatch, 2 audit
static uint64_t dtor_target;         // the real destructor body, dispatched after the wait
static struct { uint64_t held, performed, audit, anon; } dtor_stats;

static void lod_dtor_init(void) {
    const char *dc = cfg_get("TOTK_DTOR_CLAMP");
    dtor_clamp = dc && *dc ? (!strcmp(dc, "2") ? 2 : !strcmp(dc, "0") ? 0 : 1) : 0;
    // Older captures may already have the wrapper in their vtable. Supply
    // its original destination without patching the current game's table.
    if (!dtor_clamp) {
        if (rewind_requested() && rt_patch_page()) {
            dtor_target = ldr_module(0)->base + DTOR_BODY;
            rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_DTOR_HOST, host_lod_dtor);
        }
        return;
    }
    const RtLoaded *main = ldr_module(0);
    uint64_t expect = main->base + DTOR_BODY;
    uint64_t slot = 0;
    for (int64_t off = -0x10; off <= 0x30; off += 8) {
        if (lod_rd64(main->base + PRIMARY_VT + (uint64_t)off) == expect) {
            slot = main->base + PRIMARY_VT + (uint64_t)off;
            break;
        }
    }
    if (!slot) {
        rt_log("lod dtor: the body main+%#llx is not among the primary vtable's pointers - "
               "not patched (fail-open); the region's words:", DTOR_BODY);
        for (int64_t off = -0x10; off <= 0x30; off += 8)
            rt_log("  main+%#llx: %016llx",
                   (unsigned long long)(PRIMARY_VT + (uint64_t)off),
                   (unsigned long long)lod_rd64(main->base + PRIMARY_VT + (uint64_t)off));
        dtor_clamp = 0;
        return;
    }
    dtor_target = expect;
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_DTOR_HOST, host_lod_dtor);
    uint64_t host_addr = (uint64_t)(uintptr_t)rt_patch_page() + PAGE_LOD_DTOR_HOST;
    memcpy((void *)(uintptr_t)slot, &host_addr, sizeof host_addr);
    if (lod_rd64(slot) != host_addr) {   // the write did not stick (read-only mapping): fail-open
        rt_log("lod dtor: the vtable page rejected the write - not patched (fail-open)");
        dtor_clamp = 0;
        return;
    }
    if (!cmd_storm_guard_mode())
        rt_log("lod dtor: NOTE - TOTK_LOD_STORM_GUARD is off, so no windows open and nothing is held");
    rt_log("lod dtor: clamp %s - the holder's destructor body is held through the storm window "
           "(body main+%#llx, primary vtable main+%#llx; =2 audits only)",
           dtor_clamp == 2 ? "audit" : "on", DTOR_BODY, PRIMARY_VT);
}

static void host_lod_dtor(Cpu *c) {
    uint64_t obj = c->x[0];              // the primary this
    int guard = cmd_storm_guard_mode();
    int in_window = guard && cmd_storm_guard_peek();
    if (!dtor_clamp || !in_window) {     // no clamp: destroy as the game asked
        c->pc = dtor_target;
        rt_dispatch(c);
        return;
    }
    char d[96];
    uint64_t caller = c->x[30];
    if (dtor_clamp == 2) {               // the audit arm: name it, change nothing
        // Two frame-pointer hops up from the executor (value_scan.c's watch_write walk): the first return is
        // the processor's known slot-0 address, the next names what drove the drain (logs135: the enqueuer
        // side was still unnamed).
        uint64_t fp = c->x[29], fr[2], up1 = 0, up2 = 0;
        if (fp && !(fp & 7) && plat_mem_read(fp, fr, 16)) {
            up1 = fr[1];
            if (fr[0] && !(fr[0] & 7) && plat_mem_read(fr[0], fr, 16)) up2 = fr[1];
        }
        char e1[96], e2[96];
        __atomic_add_fetch(&dtor_stats.audit, 1, __ATOMIC_RELAXED);
        rt_log("lod dtor: destruction of holder this=%016llx caller=%s, then %s, then %s",
               (unsigned long long)obj, ldr_describe(caller, d, sizeof d), ldr_describe(up1, e1, sizeof e1),
               ldr_describe(up2, e2, sizeof e2));
        c->pc = dtor_target;
        rt_dispatch(c);
        return;
    }
    // The blocking arm. The container clear walks its entries on one thread, so the first held destruction
    // parks the whole clear until the window closes. A second destruction of an already-held object would be
    // the game's own double-destruction: it waits with the first and its dispatch is skipped (the first
    // waiter's body call performs the destruction; dispatching again would free the same memory twice).
    int ours = lod_clamp_claim(obj);
    if (!ours) {
        int known = 0;
        for (int i = 0; i < RELEASE_CLAMP_CAP && !known; i++)
            known = __atomic_load_n(&clamped_objs[i], __ATOMIC_RELAXED) == obj;
        if (!known) {                    // the claim table is full: fail-open, destroy normally
            __atomic_add_fetch(&dtor_stats.anon, 1, __ATOMIC_RELAXED);
            c->pc = dtor_target;
            rt_dispatch(c);
            return;
        }
        rt_log("lod dtor: second destruction of the held this=%016llx - blocked with the first", (unsigned long long)obj);
    } else {
        __atomic_add_fetch(&dtor_stats.held, 1, __ATOMIC_RELAXED);
        rt_log("lod dtor: held this=%016llx caller=%s (dispatches when the storm window closes)",
               (unsigned long long)obj, ldr_describe(caller, d, sizeof d));
    }
    uint64_t t0 = plat_now_ns();
    while (cmd_storm_guard()) plat_yield();   // the full guard: its watchdog closes a stuck window from here
    if (rewind_rewound()) {              // the window's memory was rewound: the rerun's own teardown handles
        lod_clamp_drop(obj);             // these destructions - a deferred dtor here would destroy a
        rt_log("lod dtor: this=%016llx stands down, the window's memory was rewound",
               (unsigned long long)obj); // resurrected object a second time
        return;
    }
    if (ours) {
        __atomic_add_fetch(&dtor_stats.performed, 1, __ATOMIC_RELAXED);
        rt_log("lod dtor: performed after %llu ms this=%016llx",
               (unsigned long long)((plat_now_ns() - t0) / 1000000ull), (unsigned long long)obj);
    } else {
        rt_log("lod dtor: this=%016llx was destroyed by the first waiter, second destruction skipped",
               (unsigned long long)obj);
        lod_clamp_drop(obj);
        return;
    }
    lod_clamp_drop(obj);
    c->pc = dtor_target;
    rt_dispatch(c);
}

void lod_dtor_report(void) {
    if (!dtor_clamp) return;
    uint64_t held = __atomic_exchange_n(&dtor_stats.held, 0, __ATOMIC_SEQ_CST);
    uint64_t performed = __atomic_exchange_n(&dtor_stats.performed, 0, __ATOMIC_SEQ_CST);
    uint64_t audit = __atomic_exchange_n(&dtor_stats.audit, 0, __ATOMIC_SEQ_CST);
    if (held || audit)
        rt_log("lod dtor: window summary - %llu held (%llu dispatched late)%s%llu audit destructions",
               (unsigned long long)held, (unsigned long long)performed,
               audit ? ", " : "", (unsigned long long)audit);
    uint64_t anon = __atomic_exchange_n(&dtor_stats.anon, 0, __ATOMIC_SEQ_CST);
    if (anon) rt_log("lod dtor: %llu destructions failed the clamp claim (table full) and ran normally", (unsigned long long)anon);
}

// ---- The LOD freeze (set lod_freeze, TOTK_THROW_LOD_FREEZE).
// Rare ball throws push the camera briefly under the terrain (issue #60); the game then re-evaluates the detail
// level of the small objects around it in masse - the flight dump measured ~20 frames of +259 draws and a 6 ms
// texture upload, with nothing else blocking. The two calls this set wraps are the per-object LOD selection (the
// third-party mod's "LodBias" float is their second argument). While the window is active the wrapper skips them,
// so no object changes its detail level: no storm from the dip, and none from the camera popping back up. The
// window opens on each ZR press and lasts TOTK_THROW_LOD_FREEZE_MS (2000 ms), covering the throw and the recovery.
//
// Diagnostics for the event detector (2026-12-06): TOTK_THROW_LOD_FREEZE=log counts the calls without skipping
// them; TOTK_LOD_TRACE=1 logs the per-frame counts and a line per frame over TOTK_LOD_SPIKE (64). If the
// selection is transition-only, its per-frame count spikes exactly when LOD changes run in masse - that spike
// is the event, before the frame drop (the storm starts with the LOD work, the frame drop follows).
static uint64_t freeze_until_ns, freeze_ms, freeze_last_buttons;
static int freeze_wanted = -1;                 // -1 before the first read; 1 freeze, 2 count-only (log)
static int freeze_trace;                       // TOTK_LOD_TRACE
static int freeze_spike = 64;                  // TOTK_LOD_SPIKE
static uint64_t freeze_frame_calls, freeze_frame_skipped, freeze_frame_storm, freeze_prev_calls;
static uint64_t freeze_window_open_ns;
static int freeze_who;
static uint64_t freeze_who_logged;
static struct { uint64_t windows, skipped, calls, spikes, storm_held; } freeze_stats;

// Diagnostic knobs read leniently (cfg_get): they are not rows in the settings table, and the strict
// readers (cfg_bool and friends) fatal on a table miss - the v10 startup crash on the Deck when
// TOTK_LOD_FREEZE_WHO was unset. The parse runs at lod_init so a regression of this class dies in the
// local boot smoke instead of on the first present.
static int lod_parsed;
static int cfg_on(const char *e) { return e && *e && strcmp(e, "0") != 0; }
static void lod_parse(void) {
    if (lod_parsed) return;
    lod_parsed = 1;
    const char *e = cfg_get("TOTK_THROW_LOD_FREEZE");
    freeze_wanted = e && *e ? (!strcmp(e, "0") ? 0 : !strcmp(e, "log") ? 2 : 1) : 0;
    const char *ms = cfg_get("TOTK_THROW_LOD_FREEZE_MS");
    freeze_ms = ms && *ms ? strtoull(ms, NULL, 10) : 2000;
    const char *sp = cfg_get("TOTK_LOD_SPIKE");
    if (sp && *sp) freeze_spike = atoi(sp);
    freeze_trace = cfg_on(cfg_get("TOTK_LOD_TRACE"));
    combine_who = cfg_on(cfg_get("TOTK_LOD_COMBINE_WHO"));
    freeze_who = cfg_on(cfg_get("TOTK_LOD_FREEZE_WHO"));
    if (freeze_wanted == 1)
        rt_log("lod freeze: skipping the LOD-selection calls for %llu ms from each ZR press", freeze_ms);
    else if (freeze_wanted == 2)
        rt_log("lod freeze: counting the LOD-selection calls, no skipping (log mode)");
}

static void host_lod_freeze(Cpu *c) {
    // The lifted call put the callee in x8 and the return address in x30; the object (or its stack descriptor) is
    // in x0 and the bias float in v0. The callers never read the return value (the lifted code re-loads x0 right
    // after), so a skipped call leaves x0 alone to set it to 0.
    // v27d probe 1, second attempt: x8 at wrapper entry is a heap cell, not the dispatch cell (logs128:
    // cell 0x70200016f0 outside every module, *cell == 0, identical across calls). Read the two runtime
    // dispatch descriptors the static decode found instead (main+0x475d178 / main+0x46ffd68 - the BSS cells
    // the two dispatch tables' slots point to); their first qword IS the callee the game built at boot.
    static int callee_logged;
    if (callee_logged < 4) {
        callee_logged++;
        const RtLoaded *main = ldr_module(0);
        uint64_t ca = main ? lod_rd64(main->base + 0x475d178) : 0;
        uint64_t cb = main ? lod_rd64(main->base + 0x46ffd68) : 0;
        char da[96], db[96];
        ldr_describe(ca, da, sizeof da);
        ldr_describe(cb, db, sizeof db);
        rt_log("lod freeze: selection callees: +475d178 %016llx (%s), +46ffd68 %016llx (%s) (probe 1, call %d)",
               (unsigned long long)ca, da, (unsigned long long)cb, db, callee_logged);
    }
    int guard = cmd_storm_guard_mode();
    int in_storm = guard && cmd_storm_guard();
    if (in_storm) {
        if (freeze_wanted > 0 || guard) {
            freeze_stats.calls++;
            freeze_frame_calls++;
        }
        if (guard == 2) {
            // Skip mode: the selection call is held inside the storm window, like the combine worker - the
            // object keeps its current LOD through the camera animation. Who-lines name the classes the
            // selection path re-selects during the storm (logs108: the surviving popping is on terrain).
            freeze_stats.storm_held++;
            freeze_frame_storm++;
            if (freeze_stats.storm_held <= 8) {
                const RtLoaded *main = ldr_module(0);
                uint64_t vt = lod_rd64(c->x[0]);
                rt_log("lod freeze: storm-guard skip x0=%016llx vt=%s%#llx (the selection call is held)",
                       (unsigned long long)c->x[0],
                       vt >= main->base && vt < main->base + main->size ? "main+" : "",
                       (unsigned long long)(vt >= main->base && vt < main->base + main->size ? vt - main->base : vt));
            }
            c->x[0] = 0;
            return;
        }
        if (freeze_who && __atomic_add_fetch(&freeze_who_logged, 1, __ATOMIC_RELAXED) <= 4096) {
            const RtLoaded *main = ldr_module(0);
            uint64_t vt = lod_rd64(c->x[0]);
            rt_log("lod freeze: who x0=%016llx vt=%s%#llx", (unsigned long long)c->x[0],
                   vt >= main->base && vt < main->base + main->size ? "main+" : "",
                   (unsigned long long)(vt >= main->base && vt < main->base + main->size ? vt - main->base : vt));
        }
    }
    int in_window = freeze_wanted == 1 && freeze_until_ns && kern_now_ns() < freeze_until_ns;
    if (freeze_wanted > 0) {
        if (!in_storm) {
            freeze_stats.calls++;
            freeze_frame_calls++;
        }
        if (in_window) {
            freeze_stats.skipped++;
            freeze_frame_skipped++;
        }
    }
    if (in_window) {
        c->x[0] = 0;
        return;
    }
    c->pc = c->x[8];
    rt_dispatch(c);
}

// The combine-layer counter (set lod_combine): counts every direct call of the scene-combine LOD worker and
// performs the original one. Tail dispatch, as in host_lod_freeze; the counter is atomic, the worker runs under
// the caller's own lock and possibly on several threads. TOTK_LOD_COMBINE=who additionally logs each call's
// object pointer and its vtable (first word) during bursts - the classes name what the re-selection works
// through (many small identical = instanced grass/debris, few large distinct = terrain chunks), which settles
// the terrain-vs-objects attribution of the storm (issue #60).
static uint64_t combine_who_logged, combine_frame_held;

// One guarded guest read (sv_detail.c's accessible pattern): a stale object pointer from another thread
// must never become a host access violation.
static uint64_t lod_rd64(uint64_t addr) {
    uint64_t v = 0;
    RtMemoryInfo info;
    if (!addr || addr >= RT_ADDRESS_LIMIT || mem_query(addr, &info)) return 0;
    if (addr - info.base <= info.size - sizeof v && (info.perm & 1u))
        memcpy(&v, (const void *)(uintptr_t)addr, sizeof v);
    return v;
}

static void host_lod_combine(Cpu *c) {
    if (combine_on) {
        uint64_t n = __atomic_add_fetch(&combine_frame_calls, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&combine_total, 1, __ATOMIC_RELAXED);
        if (combine_who && n <= 48 && __atomic_add_fetch(&combine_who_logged, 1, __ATOMIC_RELAXED) <= 4096) {
            const RtLoaded *main = ldr_module(0);
            uint64_t obj = c->x[0], vt = lod_rd64(obj);
            rt_log("lod combine: who x0=%016llx vt=%s%#llx", (unsigned long long)obj,
                   vt >= main->base && vt < main->base + main->size ? "main+" : "",
                   (unsigned long long)(vt >= main->base && vt < main->base + main->size ? vt - main->base : vt));
        }
    }
    // The storm guard's skip mode: inside a camera-animation window the worker call is not performed -
    // the entity keeps its current LOD through the transition and the next natural burst after the window
    // updates it (the re-selection cost moves off the 43-111 ms transition frames into normal play). The
    // window state lives in cmd_trace.c (opened by CameraAnimation/Play, closed by the animation's teardown).
    if (cmd_storm_guard_mode() == 2 && cmd_storm_guard()) {
        __atomic_add_fetch(&combine_frame_held, 1, __ATOMIC_RELAXED);
        if (__atomic_add_fetch(&combine_guard_skipped, 1, __ATOMIC_RELAXED) <= 8)
            rt_log("lod combine: storm-guard skip x0=%016llx (the worker call is held until the window closes)",
                   (unsigned long long)c->x[0]);
        c->x[0] = 0;
        return;
    }
    c->pc = combine_worker;
    rt_dispatch(c);
}

static void freeze_line(uint64_t frame) {
    rt_log("lod calls: frame %llu: %llu calls, %llu skipped in the window, %llu held by the storm guard (previous frame: %llu)",
           (unsigned long long)frame, (unsigned long long)freeze_frame_calls,
           (unsigned long long)freeze_frame_skipped, (unsigned long long)freeze_frame_storm,
           (unsigned long long)freeze_prev_calls);
}

void lod_freeze_present(uint64_t frame) {
    if (!lod_parsed) lod_parse();
    if (freeze_wanted == 1 && freeze_until_ns && kern_now_ns() >= freeze_until_ns) {
        uint64_t held = (kern_now_ns() - freeze_window_open_ns) / 1000000ull;
        rt_log("lod freeze: window closed after %llu ms, %llu selection calls skipped in it",
               (unsigned long long)held, (unsigned long long)freeze_stats.skipped);
        freeze_until_ns = 0;
    }
    // The per-frame lines run for the freeze knob's modes and for trace mode (the storm guard's counts ride
    // the same lines); the spike line stays threshold-driven regardless.
    if (freeze_frame_calls || freeze_frame_storm) {
        if (freeze_frame_calls > (uint64_t)freeze_spike) {
            freeze_stats.spikes++;
            freeze_line(frame);
        } else if (freeze_trace && (freeze_frame_calls != freeze_prev_calls || freeze_frame_storm))
            freeze_line(frame);
    }
    freeze_prev_calls = freeze_frame_calls;
    freeze_frame_calls = freeze_frame_skipped = freeze_frame_storm = 0;
    if (combine_on) {
        uint64_t n = __atomic_exchange_n(&combine_frame_calls, 0, __ATOMIC_RELAXED);
        uint64_t held = __atomic_exchange_n(&combine_frame_held, 0, __ATOMIC_RELAXED);
        if (freeze_trace && n && (n != combine_prev_calls || held))
            rt_log("lod combine: frame %llu: %llu calls (%llu held by the storm guard; previous frame: %llu; total %llu)",
                   (unsigned long long)frame, (unsigned long long)n, (unsigned long long)held,
                   (unsigned long long)combine_prev_calls, (unsigned long long)combine_total);
        else if (n > (uint64_t)freeze_spike)
            rt_log("lod combine: frame %llu: %llu calls - SPIKE over %d%s (previous frame: %llu; total %llu)",
                   (unsigned long long)frame, (unsigned long long)n, freeze_spike,
                   held ? ", all storm-guard-held" : "",
                   (unsigned long long)combine_prev_calls, (unsigned long long)combine_total);
        combine_prev_calls = n;
    }
    uint64_t buttons;
    int32_t lx, ly;
    if (!input_pad_read(&buttons, &lx, &ly)) {
        freeze_last_buttons = 0;
        return;
    }
    if ((buttons & HID_ZR) && !(freeze_last_buttons & HID_ZR)) {
        freeze_until_ns = kern_now_ns() + freeze_ms * 1000000ull;
        freeze_window_open_ns = kern_now_ns();
        if (++freeze_stats.windows <= 3 || !(freeze_stats.windows & 0x3f))
            rt_log("lod freeze: window %llu open for %llu ms (the LOD-selection calls are skipped in it)",
                   (unsigned long long)freeze_stats.windows, freeze_ms);
    }
    freeze_last_buttons = buttons;
}
