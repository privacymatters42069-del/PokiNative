// PokiNative: the game's command registrar and the executor's queue helpers (set cmd_trace, tools/fps_patches.py).
//
// The game runs its camera, battle and flow logic through named commands ("Camera/SetTarget",
// "Camera/SetTargetObject", "Title/Battle/CompositionCamera", ...). Subsystem registrars (main+0x11fd2d0
// camera, main+0x1527904 battle, 218 direct call sites in total across all subsystems) build a record
// {key, name string, arg, handler, param table} and call the registrar main+0x152f274, which hashes the key
// into the map the executor worker (main+0x212c694) pops from; its queue helpers main+0x212d080 and
// main+0x212d190 fire only when a command actually runs. The names are runtime-assembled (obfuscated), so
// the registration host logs them from the record's own pointer at boot: one pass dumps the whole command
// surface with handler addresses, and the executor logs the commands that actually run. Three commands of
// the throw arc (Camera/SetTarget, Camera/SetTrackingCameraWithNode, Model/ForceLod) additionally get their
// record handler pointer swapped to page hosts, so every execution logs the command's arguments - the event
// source for the ball-throw camera-transition trigger (issue #60 arc; logs106: the teardown batch (sdk
// TlsHeapCache::FreeFuncMode0 callback) fired 6 times, each right before a combine burst where one followed;
// storm throws f4005/f4526 vs clean f7138/f7600). Log-only: TOTK_CMD_TRACE=1, default off.
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "flight.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#define PAGE_CMD_REG_HOST 0xf10   // host of set cmd_trace: the registrar dump (tools/fps_patches.py)
#define PAGE_CMD_POP_HOST 0xf20   // host of set cmd_trace: the executor's queue helper 1
#define PAGE_CMD_AUX_HOST 0xf30   // host of set cmd_trace: the executor's queue helper 2
#define PAGE_CMD_SETTARGET_HOST 0xf00 // cmd_trace: Camera/SetTarget's handler, swapped in the record
#define PAGE_CMD_TRACKNODE_HOST 0xf40 // cmd_trace: Camera/SetTrackingCameraWithNode's handler
#define PAGE_CMD_FORCELOD_HOST 0xf50 // cmd_trace: Model/ForceLod's handler
#define PAGE_CMD_TARGETOBJ_HOST 0xe00 // cmd_trace: Camera/SetTargetObject's handler
#define PAGE_CMD_SELECT_HOST 0xe10    // cmd_trace: Camera/SelectThis's handler
#define PAGE_CMD_CAMANIM_LOAD 0xe20   // cmd_trace: CameraAnimation/Load's handler
#define PAGE_CMD_CAMANIM_PLAY 0xe30   // cmd_trace: CameraAnimation/Play's handler
#define PAGE_CMD_SCENE_LOAD 0xe40     // cmd_trace: Scene/LoadSubScene's handler
#define PAGE_CMD_SCENE_TERM 0xe50     // cmd_trace: Scene/TerminateSubScene's handler
#define CMD_REGISTRAR 0x152f274   // the registrar the subsystem registrars direct-call
#define CMD_POP 0x212d080         // the executor worker's queue helper (the wait/pop side)
#define CMD_AUX 0x212d190         // the executor worker's second queue helper
#define CMD_EXEC_REGISTRY 0x212d2e0 // the registry pointer the teardown batches carry in x3 (logs106/107)
#define HID_ZR (1ull << 9)        // the overworld throw button (input.h: libnx HidNpadButton bits)

static uint64_t reg_target, pop_target, aux_target, main_base;
static int trace_on;
static uint64_t reg_logged, exec_logged;   // line caps, so a chatty subsystem cannot flood the log
static uint64_t real_settarget, real_tracknode, real_forcelod;   // the swapped-out real handlers
static uint64_t real_targetobj, real_select, real_camanim_load, real_camanim_play, real_scene_load, real_scene_term;

// ---- The teardown-skip experiment (TOTK_CMD_SKIP, off). Logs106 showed every throw transition runs a
// teardown batch through the executor's queue helper (two objects + the sdk TlsHeapCache::FreeFuncMode0
// callback, x3=8) 1-5 frames before the combine LOD storm; dialogs and fight starts run the same shape, so
// the batch itself is a scene-change consequence, not throw-specific - but as a SUPPRESSION it may break the
// storm's chain: with the window open the helper call is skipped entirely (the old scene objects stay alive
// through the transition), and the paired second helper (x2=0x10, x3=0) with it. The window is the placeholder
// ZR trigger (TOTK_CMD_SKIP_MS, 2000) until the measurement run names the real start/end commands. Skipping
// executor work is the risky part: a leak inside the window is bounded by it, a visible transition glitch or
// a crash on the Deck is itself the experiment's result. Logs every skipped batch and window edges.
static int skip_wanted = -1;                   // -1 before the first read; 1 skip, 0 off
static uint64_t skip_ms, skip_until_ns, skip_last_buttons, skip_window_open_ns;
static struct { uint64_t windows, skipped_a, skipped_b; } skip_stats;
static uint64_t sdk_base, sdk_end;

// ---- The LOD storm guard (TOTK_LOD_STORM_GUARD, off) - the real freeze, built on the logs107 verdicts.
// The throw's camera animation is the storm's event: CameraAnimation/Load -> (teardown batch) ->
// CameraAnimation/Play + Camera/SelectThis, then the combine worker re-selects the small objects en masse
// (99-167 calls over 4-13 frames, the 43-111 ms frames). The window opens at Play (its x2 flow object),
// closes at the animation's own teardown batch (the exec-b pair carrying the same flow object and the
// registry pointer, 1.8-2.6 s after Play in both logs107 runs) or at the watchdog cap
// (TOTK_LOD_STORM_GUARD_MS, 3000). In log mode the window only logs; in skip mode lod.c's combine wrapper
// skips the worker's calls inside it - the entities keep their current LOD through the transition and the
// next natural burst after the window updates them, moving the re-selection cost off the 43-111 ms
// transition frames into normal play. Holding LOD state is side-effect-free when no re-selection follows,
// so a window on a clean throw (or another situation's animation) changes nothing visible; the identity
// fields are logged so a noisy animation can be pinned by its record later. Needs the cmd_trace set (the
// swapped hosts carry the events).
static int storm_mode;                       // 0 off, 1 log, 2 skip
static int storm_parsed;

// ---- The camera-animation forbid (TOTK_CAMANIM_FORBID, off). The throw's dip is the game's own camera
// animation: demo/ee/hokaku/ee101_cam_c01.trcma, track 'NoRide Fall' (logs115 decode: the .trcma is a
// camera LOGIC resource - states, rules, runtime-computed positions; 'Fall' lowers the camera to
// ball/ground level at the animation's start, the original game plays the same thing). Not playing the
// animation removes the dip and with it the LOD storm - the guard below stays as the safety net. The
// Play handler is swapped at registration, so the suppression is a name check on the record's resource
// block ('CAM\0' + length-prefixed track name) and a skip: 1 = skip the Play (the camera select still
// runs: the camera may hold the animation's start pose, which is the current pose), 2 = skip the Play
// AND the following Camera/SelectThis with the same flow object (the camera stays in normal play mode).
// The teardown/cleanup still runs on the flow's own schedule; the loaded resource (~1 KB) is freed there
// or stays bounded per throw.
static int forbid_mode;                      // 0 off, 1 skip Play, 2 skip Play + SelectThis
static uint64_t forbid_flow, forbid_until_ns, forbid_count;
static int forbid_parsed;

static uint64_t rd64(uint64_t a);                    // defined below (guest memory reads)
static uint64_t cmd_rd64_guarded(uint64_t a);        // defined below (guarded guest reads)

// 1 when the record's resource block carries the named track ('CAM\0', u32 length, name). Guarded reads
// throughout; a different layout simply never matches (fail-open: the animation plays).
static int camanim_named(uint64_t rec, const char *want) {
    uint64_t base = cmd_rd64_guarded(rec);
    if (base < 0x100000000ull || base >= RT_ADDRESS_LIMIT) return 0;
    for (uint64_t off = 0; off + 16 < 0x400; off += 4) {
        if ((uint32_t)cmd_rd64_guarded(base + off) != 0x004d4143) continue;   // 'CAM\0'
        uint32_t len = (uint32_t)cmd_rd64_guarded(base + off + 4);
        if (!len || len > 63) continue;
        char name[64];
        uint32_t k = 0;
        for (; k < len; k++) {
            uint64_t word = cmd_rd64_guarded(base + off + 8 + (k & ~7ull));
            name[k] = (char)((word >> ((k & 7) * 8)) & 0xff);
        }
        name[k] = 0;
        if (!strcmp(name, want)) return 1;
    }
    return 0;
}static uint64_t storm_cap_ns, storm_flow, storm_open_ns;
static int storm_open;
static struct { uint64_t windows, watchdog, replaced, teardown; } storm_stats;
static int storm_skip;   // TOTK_CMD_SKIP_STORM: also skip the teardown-shaped exec-a batches inside the window
static uint64_t skip_followup_ns;   // the aux follow-up of a storm-skipped batch (short deadline, shape-checked)

int cmd_storm_guard_mode(void) {
    // Lazy parse: lod_init (which force-enables the selection wrapper for the guard) can run before
    // cmd_trace_init; the config is ready by then either way.
    if (!storm_parsed) {
        storm_parsed = 1;
        const char *g = cfg_get("TOTK_LOD_STORM_GUARD");
        if ((!g || !*g) && rewind_requested()) g = "log";   // keep F7 out of camera transitions
        storm_mode = g && *g ? (!strcmp(g, "0") ? 0 : !strcmp(g, "log") ? 1 : 2) : 0;
        if (storm_mode) {
            const char *ms = cfg_get("TOTK_LOD_STORM_GUARD_MS");
            storm_cap_ns = (ms && *ms ? strtoull(ms, NULL, 10) : 3000) * 1000000ull;
            const char *ss = cfg_get("TOTK_CMD_SKIP_STORM");
            storm_skip = ss && *ss ? (!strcmp(ss, "2") ? 2 : 1) : 0;
            if (storm_skip)
                rt_log("cmd storm guard: teardown batches are skipped inside the window (TOTK_CMD_SKIP_STORM=%d%s)",
                       storm_skip, storm_skip == 2 ? "; the animation-end pair is suppressed too" : "");
        }
    }
    return storm_mode;
}

// ---- The camera-object delta logger (TOTK_CAM_HEIGHT=1, off). The v26 candidate scan printed nothing:
// world coordinates (x up to 6500, z negative) fail the 0.1..500 plausibility window and the eye does not
// sit in the first 12 words. The delta logger instead scans the candidates' first 0x200 bytes every present
// inside a storm window and prints ONLY the words that changed since the previous frame: the animation's
// ~3400-unit teleport flips exactly the fields the animation writes, so the changed offsets are the
// animation's write set on the camera object - the clamp's future write point. The first frame inside a
// window fills the shadow (the baseline, one line per candidate); every later frame logs its changes.
#define CAM_SCAN_WORDS 64
static int camtrace_on;
static uint64_t camtrace_open_ns;
static int camtrace_lines;
static uint64_t cam_objs[4];
static int cam_objs_n;
static uint64_t cam_shadow[4][CAM_SCAN_WORDS];
static uint8_t cam_shadow_valid[4];

// The two floats packed in one word, decoded.
static void cam_floats(uint64_t v, float *a, float *b) {
    uint32_t u;
    u = (uint32_t)v; memcpy(a, &u, 4);
    u = (uint32_t)(v >> 32); memcpy(b, &u, 4);
}

// A word prints as floats when either half is a finite, non-tiny magnitude; anything else prints raw.
static int cam_floaty(float f) { return f == f && f > -100000.f && f < 100000.f && (f > 0.001f || f < -0.001f); }

static int cam_log_deltas(const char *tag, int idx, uint64_t frame, uint64_t obj) {
    if (obj < 0x100000000ull || obj >= RT_ADDRESS_LIMIT) return 0;
    uint64_t cur[CAM_SCAN_WORDS];
    for (int w = 0; w < CAM_SCAN_WORDS; w++) cur[w] = cmd_rd64_guarded(obj + w * 8);
    if (!cam_shadow_valid[idx]) {
        memcpy(cam_shadow[idx], cur, sizeof cur);
        cam_shadow_valid[idx] = 1;
        rt_log("cmd cam: %s f=%llu %016llx baseline captured (%d words, deltas follow)", tag,
               (unsigned long long)frame, (unsigned long long)obj, CAM_SCAN_WORDS);
        return 1;
    }
    int changed = 0;
    for (int w = 0; w < CAM_SCAN_WORDS; w++)
        if (cur[w] != cam_shadow[idx][w]) changed++;
    if (!changed) return 0;
    char line[640];
    int n = snprintf(line, sizeof line, "cmd cam: %s f=%llu:", tag, (unsigned long long)frame);
    int shown = 0;
    for (int w = 0; w < CAM_SCAN_WORDS && n < (int)sizeof line - 64; w++) {
        if (cur[w] == cam_shadow[idx][w]) continue;
        float a0, b0, a1, b1;
        cam_floats(cam_shadow[idx][w], &a0, &b0);
        cam_floats(cur[w], &a1, &b1);
        if (shown < 12) {
            if (cam_floaty(a0) || cam_floaty(b0) || cam_floaty(a1) || cam_floaty(b1))
                n += snprintf(line + n, sizeof line - n, " +%#x %.2f/%.2f->%.2f/%.2f", w * 8,
                              (double)a0, (double)b0, (double)a1, (double)b1);
            else
                n += snprintf(line + n, sizeof line - n, " +%#x %016llx", w * 8, (unsigned long long)cur[w]);
            shown++;
        }
        cam_shadow[idx][w] = cur[w];
    }
    if (changed > shown) n += snprintf(line + n, sizeof line - n, " (+%d more)", changed - shown);
    rt_log("%s", line);
    return 1;
}

void cmd_cam_height_present(uint64_t frame) {
    if (!camtrace_on) return;
    if (!__atomic_load_n(&storm_open, __ATOMIC_SEQ_CST)) {
        if (cam_objs_n) {
            cam_objs_n = 0;   // collect fresh candidates per window
            memset(cam_shadow_valid, 0, sizeof cam_shadow_valid);
        }
        return;
    }
    uint64_t t = plat_now_ns() - camtrace_open_ns;
    if (t > 5000000000ull || camtrace_lines >= 500) return;   // the teleport is at the start; cap the spam
    for (int i = 0; i < cam_objs_n; i++) {
        char tag[8];
        snprintf(tag, sizeof tag, "obj%d", i + 1);
        camtrace_lines += cam_log_deltas(tag, i, frame, cam_objs[i]);
    }
}

// SelectThis hands over the camera-side object (x0). The Play handler's record (x1) is the .trcma
// animation record: v27c watches the record itself, the instance at rec+0x30, and that instance's +0x8
// object - the evaluation state that computes the camera path is the prime suspect for the teleport's
// write set (the first two candidates came up churn-only/dead in logs127).
static void cam_capture_objects(uint64_t select_obj, uint64_t rec) {
    if (cam_objs_n < (int)(sizeof cam_objs / sizeof *cam_objs) && select_obj) cam_objs[cam_objs_n++] = select_obj;
    if (!rec) return;   // the SelectThis path passes rec=0; reading rec+0x30 was the logs116 crash (0x30)
    if (rec >= 0x100000000ull && rec < RT_ADDRESS_LIMIT && cam_objs_n < (int)(sizeof cam_objs / sizeof *cam_objs))
        cam_objs[cam_objs_n++] = rec;
    uint64_t inst = cmd_rd64_guarded(rec + 0x30);
    if (inst >= 0x100000000ull && inst < RT_ADDRESS_LIMIT) {
        if (cam_objs_n < (int)(sizeof cam_objs / sizeof *cam_objs)) cam_objs[cam_objs_n++] = inst;
        uint64_t o2 = cmd_rd64_guarded(inst + 8);
        if (cam_objs_n < (int)(sizeof cam_objs / sizeof *cam_objs) && o2) cam_objs[cam_objs_n++] = o2;
    }
}

// Read-only window check for other subsystems' loggers (vk_exec_draw.c's camera-height lines): 1 while a
// window is open and inside the cap, without the watchdog's side effects (the lazy close belongs to the
// combine path; a logger must not close anything).
int cmd_storm_guard_peek(void) {
    if (!__atomic_load_n(&storm_open, __ATOMIC_SEQ_CST)) return 0;
    return plat_now_ns() <= __atomic_load_n(&storm_open_ns, __ATOMIC_SEQ_CST) + storm_cap_ns;
}

// The deferred arm's second pause (the rewind's frame-boundary arm): the snapshot runs at the present after
// the Play, so the watchdog cap must restart there too - the Play-time rebase covered only the first pause.
void cmd_storm_rebase(void) {
    uint64_t now = plat_now_ns();
    __atomic_store_n(&storm_open_ns, now, __ATOMIC_SEQ_CST);
    __atomic_store_n(&camtrace_open_ns, now, __ATOMIC_SEQ_CST);
}

// The absolutized address of the CameraAnimation/Play page host (rewind.c's local replay dispatches it by
// this address; the patch page sits at a fixed base, so a Deck-side capture keeps the value valid).
uint64_t cmd_play_host(void) {
    return (uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_CAMANIM_PLAY;
}

// 1 while a storm window is open; closes it past the cap (watchdog) on this lazy path. Called from the
// combine wrapper on every burst call, so the watchdog runs exactly when it matters.
int cmd_storm_guard(void) {
    if (!__atomic_load_n(&storm_open, __ATOMIC_SEQ_CST)) return 0;
    // The rewind's park point: the lod.c clamp loops spin here while a window is open, and a spin has no other
    // safe point - the arm's pause catches them here. At the close the window is already closed, so the loops
    // exit and their deferred destruction parks at the next SVC or indirect call instead. The call is
    // unconditional: the gate inside park_current handles phase odd OR rw_hold set (a held thread parks at
    // its next safe point even at an even phase).
    kern_rewind_park_current();
    if (plat_now_ns() > __atomic_load_n(&storm_open_ns, __ATOMIC_SEQ_CST) + storm_cap_ns) {
        if (__atomic_exchange_n(&storm_open, 0, __ATOMIC_SEQ_CST)) {
            __atomic_add_fetch(&storm_stats.watchdog, 1, __ATOMIC_RELAXED);
            rt_log("cmd storm guard: window closed by the %llu ms watchdog (no animation teardown seen)",
                   (unsigned long long)(storm_cap_ns / 1000000ull));
            vk_tex_watch_report();
            lod_release_report();
            lod_dtor_report();
            if (rewind_flight_ok()) flight_event("storm watchdog");
            rewind_watchdog_closed();   // a pending rewind loses its trigger; a rerun window ends here
        }
        return 0;
    }
    return 1;
}

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    if (a) memcpy(&v, (const void *)(uintptr_t)a, sizeof v);
    return v;
}

static const char *guest_cstr(uint64_t a, char *buf, unsigned n) {
    if (!a) return "";
    for (unsigned i = 0; i + 1 < n; i++) {
        char ch;
        memcpy(&ch, (const void *)(uintptr_t)(a + i), 1);
        buf[i] = ch;
        if (!ch) break;
        buf[i + 1] = 0;
    }
    buf[n - 1] = 0;
    return buf;
}

// The registration host: the lifted caller put the record in x1 (its layout comes from the lifted insert
// path: +0x0 key, +0x8 name string, +0x10 arg, +0x30 handler, +0x38 param table). Log, then perform the
// original call by tail dispatch - the registrar itself is untouched. For three commands of the throw arc
// (Camera/SetTarget, Camera/SetTrackingCameraWithNode, Model/ForceLod) the handler pointer in the record is
// swapped to this file's page hosts before the registry copies it: every later dispatch of those commands
// runs through the hosts below, with the real handler saved here. No map walking, no code patching.
static const struct { const char *name; uint64_t *slot; uint64_t host; } swaps[] = {
    {"Camera/SetTarget", &real_settarget, PAGE_CMD_SETTARGET_HOST},
    {"Camera/SetTrackingCameraWithNode", &real_tracknode, PAGE_CMD_TRACKNODE_HOST},
    {"Model/ForceLod", &real_forcelod, PAGE_CMD_FORCELOD_HOST},
    {"Camera/SetTargetObject", &real_targetobj, PAGE_CMD_TARGETOBJ_HOST},
    {"Camera/SelectThis", &real_select, PAGE_CMD_SELECT_HOST},
    {"CameraAnimation/Load", &real_camanim_load, PAGE_CMD_CAMANIM_LOAD},
    {"CameraAnimation/Play", &real_camanim_play, PAGE_CMD_CAMANIM_PLAY},
    {"Scene/LoadSubScene", &real_scene_load, PAGE_CMD_SCENE_LOAD},
    {"Scene/TerminateSubScene", &real_scene_term, PAGE_CMD_SCENE_TERM},
};

static void host_cmd_reg(Cpu *c) {
    uint64_t rec = c->x[1];
    if (trace_on && __atomic_add_fetch(&reg_logged, 1, __ATOMIC_RELAXED) <= 1024) {
        uint64_t key = rd64(rec), namep = rd64(rec + 8), arg = rd64(rec + 0x10);
        uint64_t handler = rd64(rec + 0x30), tbl = rd64(rec + 0x38);
        char name[48];
        guest_cstr(namep, name, sizeof name);
        rt_log("cmd: reg key=%016llx name=\"%s\" arg=%#llx handler=main+%#llx tbl=main+%#llx owner=%#llx",
               (unsigned long long)key, name, (unsigned long long)arg,
               (unsigned long long)(handler ? handler - main_base : 0),
               (unsigned long long)(tbl ? tbl - main_base : 0), (unsigned long long)c->x[0]);
    }
    if ((trace_on || storm_mode) && rec) {
        char name[48];
        guest_cstr(rd64(rec + 8), name, sizeof name);
        for (unsigned i = 0; i < sizeof swaps / sizeof *swaps; i++)
            if (!strcmp(name, swaps[i].name)) {
                *swaps[i].slot = rd64(rec + 0x30);
                uint64_t host = (uint64_t)(uintptr_t)rt_patch_page() + swaps[i].host;
                memcpy((void *)(uintptr_t)(rec + 0x30), &host, sizeof host);
                rt_log("cmd: \"%s\" handler main+%#llx swapped to the page host (arguments logged on every run)",
                       name, (unsigned long long)(*swaps[i].slot - main_base));
            }
    }
    c->pc = reg_target;
    rt_dispatch(c);
}

// The executor's queue helpers: one line per executed command batch with the raw arguments. The record
// layout behind them is unknown on purpose - the raw words still separate busy from quiet and carry the
// key when it is among them. exec a lines also log the two objects' first words (their vtables), which
// classifies the teardown batches (throw scene vs dialog vs fight start). With the skip window open the
// teardown-shaped batches are skipped instead (see the skip block above).
static int skip_window_open(void) {
    uint64_t buttons;
    int32_t lx, ly;
    if (!input_pad_read(&buttons, &lx, &ly)) {
        skip_last_buttons = 0;
        return skip_until_ns && plat_now_ns() < skip_until_ns;
    }
    if ((buttons & HID_ZR) && !(skip_last_buttons & HID_ZR)) {
        skip_until_ns = plat_now_ns() + skip_ms * 1000000ull;
        skip_window_open_ns = plat_now_ns();
        if (++skip_stats.windows <= 3 || !(skip_stats.windows & 0x3f))
            rt_log("cmd skip: window %llu open for %llu ms (teardown batches are skipped in it)",
                   (unsigned long long)skip_stats.windows, (unsigned long long)skip_ms);
    }
    skip_last_buttons = buttons;
    return skip_until_ns && plat_now_ns() < skip_until_ns;
}

static void host_cmd_pop(Cpu *c) {
    if (skip_wanted < 0) {
        const char *e = cfg_get("TOTK_CMD_SKIP");
        skip_wanted = e && *e && strcmp(e, "0") ? 1 : 0;
        if (skip_wanted) {
            const char *ms = cfg_get("TOTK_CMD_SKIP_MS");
            skip_ms = ms && *ms ? strtoull(ms, NULL, 10) : 2000;
            const RtLoaded *sdk = ldr_find("sdk");
            if (sdk) sdk_base = sdk->base, sdk_end = sdk->base + sdk->size;
            rt_log("cmd skip: skipping the executor's teardown batches in each %llu ms window after ZR "
                   "(TOTK_CMD_SKIP=1; the selection-freeze window of TOTK_THROW_LOD_FREEZE is independent)",
                   (unsigned long long)skip_ms);
        }
    }
    int in_window = skip_wanted == 1 && skip_window_open();
    if (in_window && c->x[3] == 8 && c->x[2] >= sdk_base && c->x[2] < sdk_end) {
        skip_stats.skipped_a++;
        rt_log("cmd skip: teardown batch skipped t=%llu x0=%016llx x1=%016llx (vt main+%#llx / main+%#llx)",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0], (unsigned long long)c->x[1],
               (unsigned long long)(rd64(c->x[0]) ? rd64(c->x[0]) - main_base : 0),
               (unsigned long long)(rd64(c->x[1]) ? rd64(c->x[1]) - main_base : 0));
        c->x[0] = 0;
        return;
    }
    // The storm guard's race-prevention arm (TOTK_CMD_SKIP_STORM=1, =2): while a camera-animation storm
    // window is open, the teardown-shaped batches (x3=8, the sdk heap callback) are skipped - the race's
    // losing side under the user's model (content freed before its replacement is ready; only some throws
    // lose, the rest run the same event cleanly). The window scopes the skip to throw animations, so the
    // same shape in dialogs and fight starts is untouched. The batch's aux follow-up gets a 3 ms deadline.
    if (storm_skip >= 1 && storm_mode && cmd_storm_guard_peek() && c->x[3] == 8 &&
        c->x[2] >= sdk_base && c->x[2] < sdk_end) {
        __atomic_add_fetch(&storm_stats.teardown, 1, __ATOMIC_RELAXED);
        skip_followup_ns = plat_now_ns() + 3000000ull;
        rt_log("cmd storm guard: teardown batch skipped t=%llu x0=%016llx x1=%016llx (vt main+%#llx / main+%#llx)",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0], (unsigned long long)c->x[1],
               (unsigned long long)(rd64(c->x[0]) ? rd64(c->x[0]) - main_base : 0),
               (unsigned long long)(rd64(c->x[1]) ? rd64(c->x[1]) - main_base : 0));
        c->x[0] = 0;
        return;
    }
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192) {
        if (c->x[3] == 8)   // the teardown-batch shape (x2 = the sdk heap callback): add the objects' vtables
            rt_log("cmd: exec a t=%llu x0=%016llx(vt main+%#llx) x1=%016llx(vt main+%#llx) x2=main+%#llx x3=%#llx",
                   (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
                   (unsigned long long)(rd64(c->x[0]) ? rd64(c->x[0]) - main_base : 0),
                   (unsigned long long)c->x[1],
                   (unsigned long long)(rd64(c->x[1]) ? rd64(c->x[1]) - main_base : 0),
                   (unsigned long long)(c->x[2] > main_base ? c->x[2] - main_base : c->x[2]),
                   (unsigned long long)c->x[3]);
        else
            rt_log("cmd: exec a t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
                   (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
                   (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    }
    c->pc = pop_target;
    rt_dispatch(c);
}

static void host_cmd_aux(Cpu *c) {
    // The storm window closes at the animation's own teardown batch: exec b carrying the opening Play's
    // flow object in x2 and the registry pointer in x3 (logs107: 1.8-2.6 s after Play, at the storm's
    // last combine frame). The unrelated follow-up shape (x2=0x10, x3=0) cannot match a heap pointer.
    // The rewind owns the animation's teardown pair while it closes and re-runs: the residue member -
    // still queued when the first member triggered the rewind, riding the close thread's own base chain
    // (logs139) - is swallowed here instead of closing the rerun's window and destroying its objects.
    if (storm_mode && rewind_swallow() && c->x[2] == __atomic_load_n(&storm_flow, __ATOMIC_SEQ_CST) &&
        c->x[3] == main_base + CMD_EXEC_REGISTRY) {
        rt_log("rewind: teardown residue swallowed x2=%016llx", (unsigned long long)c->x[2]);
        c->x[0] = c->x[1];   // the aux helper's completed-batch contract: it returns the range end, and the
                             // exec walker compares that against the object's own list-end field ([E+0x130]/
                             // [E+0x168] = the [begin,end) pairs it passed) - a 0 return hit the mismatch
                             // path's member deref instead (logs143: FATAL reading 0)
        return;
    }
    int closed_here = 0;
    if (storm_mode && __atomic_load_n(&storm_open, __ATOMIC_SEQ_CST) &&
        c->x[2] == __atomic_load_n(&storm_flow, __ATOMIC_SEQ_CST) && c->x[3] == main_base + CMD_EXEC_REGISTRY) {
        if (__atomic_exchange_n(&storm_open, 0, __ATOMIC_SEQ_CST)) {
            closed_here = 1;
            rt_log("cmd storm guard: window closed after %llu ms at the animation teardown x2=%016llx",
                   (unsigned long long)((plat_now_ns() -
                                         __atomic_load_n(&storm_open_ns, __ATOMIC_SEQ_CST)) / 1000000ull),
                   (unsigned long long)c->x[2]);
            vk_tex_watch_report();
            lod_release_report();
            lod_dtor_report();
            // The event's frames are in the ring; the dump (armed FLIGHT_POST frames out) starts after them,
            // so its SD writes cannot pollute the storm's own measurement. A visual event with no frame
            // spike (logs111) still gets its thumbnails this way.
            // a rerun's own close must not enqueue a dump request: flight_frame would consume it after the
            // rerun flag cleared and dump it anyway (rewind_flight_ok also gates the consumer side)
            if (rewind_flight_ok()) flight_event("storm window");
            // The rewind (TOTK_REWIND) re-runs the window from the arm-time snapshot instead of the base
            // teardown: the Play host is dispatched again inside rewind_close, the base teardown batch never
            // runs, and the call returns with the rerun's registers restored for the base chain.
            if (rewind_close(c, c->x[2])) return;
        }
    }
    // TOTK_CMD_SKIP_STORM=2: the animation-end pair itself is suppressed - the teardown never runs for the
    // throw's animation. Only the pair that just closed the window is suppressed (the watchdog path keeps
    // its teardown, skipping there would be pointless), and the game sees a null return.
    if (storm_skip == 2 && closed_here) {
        __atomic_add_fetch(&storm_stats.teardown, 1, __ATOMIC_RELAXED);
        rt_log("cmd storm guard: animation-end pair suppressed (mode 2) x2=%016llx", (unsigned long long)c->x[2]);
        c->x[0] = 0;
        return;
    }
    int in_window = skip_wanted == 1 && skip_until_ns && plat_now_ns() < skip_until_ns;
    if ((in_window || plat_now_ns() < skip_followup_ns) && c->x[2] == 0x10 && c->x[3] == 0) {
        skip_stats.skipped_b++;
        rt_log("cmd skip: teardown follow-up skipped t=%llu x0=%016llx x1=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0], (unsigned long long)c->x[1]);
        c->x[0] = 0;
        return;
    }
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: exec b t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    c->pc = aux_target;
    rt_dispatch(c);
}

// The swapped command handlers: the executor dispatches here with the command's own arguments; log them and
// tail-dispatch to the real handler saved at registration time. The camera commands' target (ball node vs
// player node) and ForceLod's arguments (model + tier) are the event source and the freeze primitive's shape.
static void host_cmd_settarget(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: Camera/SetTarget t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    c->pc = real_settarget;
    rt_dispatch(c);
}

static void host_cmd_tracknode(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: Camera/SetTrackingCameraWithNode t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0], (unsigned long long)c->x[1],
               (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    c->pc = real_tracknode;
    rt_dispatch(c);
}

static void host_cmd_forcelod(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: Model/ForceLod t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    c->pc = real_forcelod;
    rt_dispatch(c);
}

// ---- The camera-animation record dump (TOTK_CAMANIM_DUMP, off). The single out-of-bounds frame (the
// throw camera's dip under the terrain) is the animation's content: the Play command's x1 record is guest
// memory this hook can read. The dump prints the record's first words, follows pointer-shaped words one
// level and tries them as strings (all guarded reads), and scans the first 0x400 bytes for float-shaped
// values - positions and keyframe timestamps are float-heavy. One dump per record pointer, cap 8; the t=
// timestamps align the dump with the flight recorder's frames.tsv, so the thumbnails' dip frame names the
// keyframe the next build then rewrites (position[0] -> position[1] or a start-time offset). The lifted
// Play handler (f_7002141b9c) reads the record at +0x10 (a sub-object), +0x110/+0x118 (a pair) and
// +0x120/+0x128 (a pointer the handler virtually calls through) - the dump covers the first 0x140 bytes
// so those fields land in it.
static int anim_dump;
static uint64_t anim_dump_seen[8];
static int anim_dump_n;

static uint64_t cmd_rd64_guarded(uint64_t a) {
    uint64_t v = 0;
    RtMemoryInfo info;
    // The throw hook reads thousands of pointers. Even an unaligned word spans
    // at most two pages, so it never needs the full alias allocation's bounds.
    if (!a || a > RT_ADDRESS_LIMIT - sizeof v || mem_query_local(a, &info)) return 0;
    if (a >= info.base && info.size >= sizeof v && a - info.base <= info.size - sizeof v && (info.perm & 1u))
        memcpy(&v, (const void *)(uintptr_t)a, sizeof v);
    return v;
}

static int cmd_guest_ptr(uint64_t v) { return v >= 0x100000000ull && v < RT_ADDRESS_LIMIT && !(v & 7); }

static int cmd_floatish(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return (f > 1e-4f && f < 1e6f) || (f < -1e-4f && f > -1e6f);
}

// The animation instance (logs111/112: the record's +0x30/+0xb0 target, vt 0x700449c4c8): the .cam resource
// parsed into runtime state - the parsed keyframe array (positions, count, cursor) lives in here, which is
// where the position[0]-skip and the height clamp would act. Fields as words, then plausible heap pointers
// followed with a short dump each (guarded reads throughout; a wrong guess prints zeros and stops costing).
static uint64_t inst_seen[8];
static int inst_seen_n;

static void cmd_dump_instance(const char *what, uint64_t obj) {
    if (!obj || obj < 0x100000000ull || obj >= RT_ADDRESS_LIMIT) return;
    for (int i = 0; i < inst_seen_n; i++)
        if (inst_seen[i] == obj) return;
    if (inst_seen_n < (int)(sizeof inst_seen / sizeof *inst_seen)) inst_seen[inst_seen_n++] = obj;
    uint64_t vt = cmd_rd64_guarded(obj);
    rt_log("cmd: anim %s inst=%016llx vt=%016llx", what, (unsigned long long)obj, (unsigned long long)vt);
    for (int w = 0; w < 0x100 / 8; w += 4)
        rt_log("cmd: anim %s inst w +%#04x %016llx %016llx %016llx %016llx", what, w * 8,
               (unsigned long long)cmd_rd64_guarded(obj + (w + 0) * 8), (unsigned long long)cmd_rd64_guarded(obj + (w + 1) * 8),
               (unsigned long long)cmd_rd64_guarded(obj + (w + 2) * 8), (unsigned long long)cmd_rd64_guarded(obj + (w + 3) * 8));
    int followed = 0;
    for (int w = 0; w < 0x100 / 8 && followed < 6; w++) {
        uint64_t v = cmd_rd64_guarded(obj + w * 8);
        if (v < 0x100000000ull || v >= RT_ADDRESS_LIMIT || v == obj) continue;
        if (!cmd_rd64_guarded(v) && !cmd_rd64_guarded(v + 8)) continue;   // nothing readable behind it
        followed++;
        rt_log("cmd: anim %s inst ptr +%#04x -> %016llx", what, w * 8, (unsigned long long)v);
        for (int k = 0; k < 0x60 / 8; k += 2)
            rt_log("cmd: anim %s inst a +%#04x %016llx %016llx", what, k * 8,
                   (unsigned long long)cmd_rd64_guarded(v + k * 8), (unsigned long long)cmd_rd64_guarded(v + (k + 1) * 8));
    }
    // The vector triple at +0x50/+0x58/+0x60 (logs113: the +0x40 word line carries four words - begin at
    // +0x50, end at +0x58, capacity at +0x60 == end, fully populated; 0x580 or 0x5C0 span - the on-foot
    // and ride variants): dump its contents fully, words and the float scan. This is the parsed keyframe
    // array - the position samples the camera animation walks, the fix surface for the dip.
    uint64_t v0 = cmd_rd64_guarded(obj + 0x50), v1 = cmd_rd64_guarded(obj + 0x58);
    if (v0 >= 0x100000000ull && v0 < RT_ADDRESS_LIMIT && v1 > v0 && v1 - v0 <= 0x2000 &&
        (v1 - v0) % 8 == 0 && cmd_rd64_guarded(v0)) {
        rt_log("cmd: anim %s keyframes %016llx..%016llx (%llu bytes)", what, (unsigned long long)v0,
               (unsigned long long)v1, (unsigned long long)(v1 - v0));
        for (uint64_t a = v0; a < v1; a += 32)
            rt_log("cmd: anim %s kf +%#05llx %016llx %016llx %016llx %016llx", what,
                   (unsigned long long)(a - v0), (unsigned long long)cmd_rd64_guarded(a),
                   (unsigned long long)cmd_rd64_guarded(a + 8), (unsigned long long)cmd_rd64_guarded(a + 16),
                   (unsigned long long)cmd_rd64_guarded(a + 24));
        for (uint64_t o = 0; o < v1 - v0; o += 16) {
            uint32_t u[4];
            int printable = 0;
            for (int k = 0; k < 4; k++) {
                u[k] = (uint32_t)cmd_rd64_guarded(v0 + o + k * 4);
                printable += cmd_floatish(u[k]);
            }
            if (printable >= 3)
                rt_log("cmd: anim %s kf f +%#05llx %.4g %.4g %.4g %.4g", what, (unsigned long long)o,
                       (double)*(float *)&u[0], (double)*(float *)&u[1], (double)*(float *)&u[2],
                       (double)*(float *)&u[3]);
        }
    }
}

static void cmd_anim_dump_record(const char *what, uint64_t rec) {
    if (!rec) return;
    for (unsigned i = 0; i < sizeof anim_dump_seen / sizeof *anim_dump_seen; i++)
        if (anim_dump_seen[i] == rec) return;
    if (anim_dump_n >= (int)(sizeof anim_dump_seen / sizeof *anim_dump_seen)) return;
    anim_dump_seen[anim_dump_n++] = rec;
    rt_log("cmd: anim dump %s rec=%016llx t=%llu", what, (unsigned long long)rec,
           (unsigned long long)plat_now_ms());
    for (int w = 0; w < 40; w += 4)
        rt_log("cmd: anim %s +%#04x %016llx %016llx %016llx %016llx", what, w * 8,
               (unsigned long long)rd64(rec + (w + 0) * 8), (unsigned long long)rd64(rec + (w + 1) * 8),
               (unsigned long long)rd64(rec + (w + 2) * 8), (unsigned long long)rd64(rec + (w + 3) * 8));
    int followed = 0;
    for (int w = 0; w < 40 && followed < 10; w++) {
        uint64_t v = rd64(rec + w * 8);
        if (!cmd_guest_ptr(v) || v == rec) continue;
        followed++;
        rt_log("cmd: anim %s ptr +%#04x -> %016llx: %016llx %016llx", what, w * 8, (unsigned long long)v,
               (unsigned long long)cmd_rd64_guarded(v), (unsigned long long)cmd_rd64_guarded(v + 8));
        char s[48];
        unsigned i = 0;
        for (; i + 1 < sizeof s; i++) {
            uint64_t word = cmd_rd64_guarded((v + i) & ~7ull);   // the byte via its holding word, guarded
            s[i] = (char)((word >> ((v + i) % 8 * 8)) & 0xff);
            if (!s[i]) break;
        }
        s[i] = 0;
        if (i > 3 && s[0] >= ' ' && s[0] < 0x7f)
            rt_log("cmd: anim %s str +%#04x \"%s\"", what, w * 8, s);
    }
    // The record is a descriptor: the animation's data lives in the resource block rec+0x0 points at
    // (logs111: one ~0x260-byte block per animation; the Load and Play descriptors point into the same
    // block at different offsets, +0x110/+0x118 sit in it too). Dump it fully - words and the float scan -
    // and read the name blocks at rec+0x110/rec+0x118 as strings even when they are only 4-byte aligned.
    // The resource block (rec+0x0) is the loaded .cam file itself ('CAM\0' magic, length-prefixed animation
    // name, fileName string - logs112/113). A full camera animation is ~2 KB, so the old 0x300 window never
    // reached its keyframe section; 0x1000 covers it. Words + the float scan, all reads guarded.
    uint64_t res = rd64(rec);
    if (res >= 0x100000000ull && res < RT_ADDRESS_LIMIT && (cmd_rd64_guarded(res) || cmd_rd64_guarded(res + 8))) {
        rt_log("cmd: anim %s res=%016llx", what, (unsigned long long)res);
        for (int w = 0; w < 0x1000 / 8; w += 4) {
            uint64_t a = cmd_rd64_guarded(res + (w + 0) * 8), b = cmd_rd64_guarded(res + (w + 1) * 8),
                     c = cmd_rd64_guarded(res + (w + 2) * 8), d = cmd_rd64_guarded(res + (w + 3) * 8);
            if (!(a | b | c | d)) continue;   // past the file's end: keep the log readable
            rt_log("cmd: anim %s res w +%#05x %016llx %016llx %016llx %016llx", what, w * 8,
                   (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, (unsigned long long)d);
        }
        for (int o = 0; o < 0x1000; o += 16) {
            uint32_t u[4];
            int printable = 0;
            for (int k = 0; k < 4; k++) {
                u[k] = (uint32_t)cmd_rd64_guarded(res + o + k * 4);
                printable += cmd_floatish(u[k]);
            }
            if (printable < 3) continue;
            float f[4];
            memcpy(f, u, sizeof f);
            rt_log("cmd: anim %s res f +%#05x %.4g %.4g %.4g %.4g", what, o, (double)f[0], (double)f[1],
                   (double)f[2], (double)f[3]);
        }
    }
    // The animation instance: the record's +0x30 sub-object (logs111: vt 0x700449c4c8; +0xb0 carries the
    // same object). Its parsed keyframe array is the fix surface.
    uint64_t inst = rd64(rec + 0x30);
    if (!(inst >= 0x100000000ull && inst < RT_ADDRESS_LIMIT)) inst = rd64(rec + 0xb0);
    cmd_dump_instance(what, inst);
    for (int no = 0x110; no <= 0x118; no += 8) {
        uint64_t np = rd64(rec + no);
        if (!np || np >= RT_ADDRESS_LIMIT) continue;
        char s[64];
        unsigned i = 0;
        for (; i + 1 < sizeof s; i++) {
            uint64_t word = cmd_rd64_guarded((np + i) & ~7ull);
            s[i] = (char)((word >> ((np + i) % 8 * 8)) & 0xff);
            if (!s[i]) break;
        }
        s[i] = 0;
        if (i > 3 && s[0] >= ' ' && s[0] < 0x7f)
            rt_log("cmd: anim %s name +%#04x \"%s\"", what, no, s);
    }
}

// The same shape for the scene-flow commands; one macro keeps the dispatch obvious.
#define CMD_HOST(NAME, SLOT) \
    static void host_cmd_##SLOT(Cpu *c) { \
        if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192) \
            rt_log("cmd: " NAME " t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx", \
                   (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0], \
                   (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]); \
        c->pc = real_##SLOT; \
        rt_dispatch(c); \
    }
CMD_HOST("Camera/SetTargetObject", targetobj)
CMD_HOST("Scene/LoadSubScene", scene_load)
CMD_HOST("Scene/TerminateSubScene", scene_term)

// Camera/SelectThis follows the suppressed Play with the same flow object (logs107: x2 = the trio's x2).
// In forbid mode 2 it is skipped too, so the camera never switches to the animation camera at all; and it
// feeds the height logger's candidate list (x0 is the camera-side object the animation commands address).
static void host_cmd_select(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: Camera/SelectThis t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    if (camtrace_on) cam_capture_objects(c->x[0], 0);
    if (forbid_mode == 2 && c->x[2] == forbid_flow && plat_now_ns() < forbid_until_ns) {
        if (forbid_count <= 8 || !(forbid_count & 0x3f))
            rt_log("cmd: Camera/SelectThis suppressed after the 'NoRide Fall' skip (x2=%016llx)",
                   (unsigned long long)c->x[2]);
        c->x[0] = 0;
        return;
    }
    c->pc = real_select;
    rt_dispatch(c);
}

// CameraAnimation/Load: logged like the macro hosts, plus the record dump (the Load record may carry the
// animation's resource/name where Play's carries the instance).
static void host_cmd_camanim_load(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: CameraAnimation/Load t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    if (anim_dump) cmd_anim_dump_record("load", c->x[1]);
    c->pc = real_camanim_load;
    rt_dispatch(c);
}

// CameraAnimation/Play opens the storm window: x2 is the animation's flow object (the closing teardown
// batch carries the same value in x2 plus the registry pointer in x3), x1 the animation record (logged
// for identity pinning). A Play while a window is open replaces it - the newest animation is the one
// about to run; the watchdog and its own teardown bound the overlap, and the replacement is logged so
// overlapping animations stay visible. With the forbid knob on and the record naming 'NoRide Fall', the
// play is suppressed instead: mode 1 still opens the window (protection if the cost happens anyway),
// mode 2 skips everything and marks the flow object so the following Camera/SelectThis is skipped too.
static void host_cmd_camanim_play(Cpu *c) {
    if (trace_on && __atomic_add_fetch(&exec_logged, 1, __ATOMIC_RELAXED) <= 8192)
        rt_log("cmd: CameraAnimation/Play t=%llu x0=%016llx x1=%016llx x2=%016llx x3=%016llx",
               (unsigned long long)plat_now_ms(), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    if (anim_dump) cmd_anim_dump_record("play", c->x[1]);
    if (forbid_mode && camanim_named(c->x[1], "NoRide Fall")) {
        forbid_count++;
        if (forbid_count <= 8 || !(forbid_count & 0x3f))
            rt_log("cmd: CameraAnimation/Play 'NoRide Fall' suppressed (count %llu, TOTK_CAMANIM_FORBID=%d; "
                   "the camera stays %s)", (unsigned long long)forbid_count, forbid_mode,
                   forbid_mode == 2 ? "in normal play mode" : "on the animation camera (not played)");
        if (forbid_mode == 2) {
            forbid_flow = c->x[2];
            forbid_until_ns = plat_now_ns() + 5000000000ull;
            c->x[0] = 0;
            return;
        }
    }
    if (storm_mode && c->x[2]) {
        __atomic_store_n(&storm_flow, c->x[2], __ATOMIC_SEQ_CST);
        __atomic_store_n(&storm_open_ns, plat_now_ns(), __ATOMIC_SEQ_CST);
        camtrace_open_ns = plat_now_ns();
        camtrace_lines = 0;
        cam_capture_objects(0, c->x[1]);
        int prev = __atomic_exchange_n(&storm_open, 1, __ATOMIC_SEQ_CST);
        if (prev) __atomic_add_fetch(&storm_stats.replaced, 1, __ATOMIC_RELAXED);
        else __atomic_add_fetch(&storm_stats.windows, 1, __ATOMIC_RELAXED);
        vk_tex_watch_reset();   // the destroyer detector watches each window
        rt_log("cmd storm guard: window %s at CameraAnimation/Play x2=%016llx (animation record x1=%016llx, mode %s)",
               prev ? "replaced" : "open", (unsigned long long)c->x[2], (unsigned long long)c->x[1],
               storm_mode == 2 ? "skip" : "log");
        // The rewind (TOTK_REWIND) arms here: it pauses the other threads, snapshots the guest memory and lets
        // the window run. -1 suppresses the rerun's Play (variant 3) - the window stays open until the watchdog
        // closes it, which is the experiment's readout. 1 means the arm paused the threads: the watchdog cap
        // restarts now, so the pause does not eat it.
        int rw = rewind_play(c, (uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_CAMANIM_PLAY);
        if (rw < 0) {
            c->x[0] = 0;
            return;
        }
        if (rw > 0) {
            __atomic_store_n(&storm_open_ns, plat_now_ns(), __ATOMIC_SEQ_CST);
            camtrace_open_ns = plat_now_ns();
        }
    }
    c->pc = real_camanim_play;
    rt_dispatch(c);
}

// A throw can briefly supply a world pose while the attachment composer
// still treats it as local. Applying the parent again moves the camera far
// enough to unload the scene. Keep this independent of command tracing.
static RtDispatchHook throw_hook;

// The detach sample copies the cached world translation into the local
// slot. Require a large offset that also lies near the parent's world
// position. This survives a missed Play or a mid-animation restore.
static int camera_world_offset(const float pos[3], const float cached[3], const float parent[3]) {
    if (memcmp(pos, cached, 3 * sizeof(float)) ||
        !(pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2] > 64.f * 64.f)) return 0;
    float dx = pos[0] - parent[0], dy = pos[1] - parent[1], dz = pos[2] - parent[2];
    return dx * dx + dy * dy + dz * dz <= 16.f * 16.f;
}

int cmd_camera_selftest(void) {
    const float world[3] = {2400, 80, -1200}, parent[3] = {2402, 80, -1201};
    const float local[3] = {-2, 0, 1};
    return camera_world_offset(world, world, parent) &&
           !camera_world_offset(world, parent, parent) &&
           !camera_world_offset(local, local, local) &&
           !camera_world_offset(world, world, local);
}

static void throw_parent(Cpu *c) {
    GuestFn original = throw_hook.original;
    if (c->x[30] != main_base + 0xb68d70)
        __attribute__((musttail)) return original(c);

    // Validate the camera before reading its cached and local positions.
    // The composer holds the child in x19 and its attachment node in x22.
    uint64_t child = c->x[19], node = c->x[22];
    if (!cmd_guest_ptr(child) || child > RT_ADDRESS_LIMIT - 0x3a0 ||
        cmd_rd64_guarded(child) != main_base + 0x44a2bf0 ||
        cmd_rd64_guarded(child + 0x398) != node ||
        cmd_rd64_guarded(node) != main_base + 0x44e8f38)
        __attribute__((musttail)) return original(c);
    original(c);

    float pos[3], cached[3], parent[3];
    memcpy(pos, (const void *)(uintptr_t)(child + 0xe0), sizeof pos);
    memcpy(cached, (const void *)(uintptr_t)(child + 0xb0), sizeof cached);
    memcpy(parent, &c->v[3], sizeof parent);
    if (!camera_world_offset(pos, cached, parent)) return;
    if (rt_trace & RT_TRACE_PERF) rt_log("camera: corrected duplicate parent translation");
    // Return identity in v0-v3 for this composition only; preserve the hierarchy.
    static const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    memcpy(c->v, identity, sizeof identity);
}

void cmd_trace_init(void) {
    main_base = ldr_module(0)->base;
    throw_hook = (RtDispatchHook){main_base + 0x2a5d1c8, throw_parent, NULL};
    rt_dispatch_set_hooks(&throw_hook, 1);
    int set = rt_patch_set("cmd_trace");
    if (set < 0 || !rt_patch_page()) {
        rt_log("cmd: patch set cmd_trace %s - the instrumentation stays INERT (no CameraAnimation/Play page host: "
               "generated/patches.h does not match the lift's patch table)",
               set < 0 ? "is missing" : "has no patch page");
        return;
    }
    reg_target = main_base + CMD_REGISTRAR;
    pop_target = main_base + CMD_POP;
    aux_target = main_base + CMD_AUX;
    const RtLoaded *sdk = ldr_find("sdk");   // the teardown batches' callback lives in the sdk module
    if (sdk) sdk_base = sdk->base, sdk_end = sdk->base + sdk->size;
    cmd_storm_guard_mode();   // lazy-parse the guard knob here too, so the log lines below are correct
    const char *ch = cfg_get("TOTK_CAM_HEIGHT");   // lenient: not a settings-table row
    camtrace_on = ch && *ch && strcmp(ch, "0") != 0;
    const char *d = cfg_get("TOTK_CAMANIM_DUMP");   // lenient: not a settings-table row
    anim_dump = d && *d && strcmp(d, "0") != 0;
    const char *fb = cfg_get("TOTK_CAMANIM_FORBID");   // lenient: not a settings-table row
    forbid_mode = fb && *fb ? (!strcmp(fb, "0") ? 0 : !strcmp(fb, "2") ? 2 : 1) : 0;
    int enabled = rt_patch_enabled(set);
    if (!enabled && !storm_mode) {
        rt_log("cmd: patch set cmd_trace built, off (TOTK_CMD_TRACE=1 dumps the command registrations and executions)");
        return;
    }
    trace_on = enabled;   // the storm guard alone runs the swapped hosts silently (no reg/exec dumps)
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_REG_HOST, host_cmd_reg);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_POP_HOST, host_cmd_pop);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_AUX_HOST, host_cmd_aux);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_SETTARGET_HOST, host_cmd_settarget);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_TRACKNODE_HOST, host_cmd_tracknode);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_FORCELOD_HOST, host_cmd_forcelod);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_TARGETOBJ_HOST, host_cmd_targetobj);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_SELECT_HOST, host_cmd_select);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_CAMANIM_LOAD, host_cmd_camanim_load);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_CAMANIM_PLAY, host_cmd_camanim_play);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_SCENE_LOAD, host_cmd_scene_load);
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_CMD_SCENE_TERM, host_cmd_scene_term);
    if (camtrace_on)
        rt_log("cmd cam: logging the candidates' changed words while a storm window is open "
               "(TOTK_CAM_HEIGHT=1; the offsets that flip at the teleport are the animation's write set)");
    if (trace_on)
        rt_log("cmd: patch set cmd_trace on (the registrar dump prints one line per command registration; "
               "the Camera/Scene/CameraAnimation/ForceLod commands log every run)");
    else
        rt_log("cmd: patch set cmd_trace hosts on for the storm guard only (TOTK_CMD_TRACE=1 adds the dumps)");
    if (storm_mode)
        rt_log("cmd storm guard: %s (the window opens at CameraAnimation/Play and closes at the animation's "
               "own teardown, cap %llu ms; TOTK_LOD_STORM_GUARD_MS overrides the cap)",
               storm_mode == 2 ? "skipping the combine worker inside the window"
                               : "logging the window only (combine calls still performed)",
               (unsigned long long)(storm_cap_ns / 1000000ull));
    if (forbid_mode)
        rt_log("cmd: CameraAnimation/Play is suppressed for the throw's 'NoRide Fall' track "
               "(TOTK_CAMANIM_FORBID=%d: %s)", forbid_mode,
               forbid_mode == 2 ? "the play and the camera select are skipped; the camera stays in normal play mode"
                                : "the play is skipped; the camera select still runs");
}
