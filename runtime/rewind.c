// PokiNative: the storm-window savestate (v27m, TOTK_REWIND). The throw's LOD storm reproduces only on the Deck,
// and one Deck session costs a day of round trips: this snapshots the guest memory when the storm window opens
// (CameraAnimation/Play), lets the window run normally, and at the window's closing teardown rewinds the guest
// to the snapshot and re-runs the window - one throw becomes an A/B experiment on the spot. Variant 0 re-runs
// the window as it was: if the teardown fires again on schedule, the storm is reproducible on demand. Variant 3
// suppresses the rerun's Play instead: if the teardown then never fires, the animation's run is what orders the
// destruction. The park machinery is kernel.c's (the threads stand still at their safe points), the snapshot
// and restore are memory.c's; this file drives them and records the window's input so the rerun sees the same
// sticks and buttons. All best-effort: every anomaly fails open and the run continues as without the rewind.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "rewind_status.h"
#include "host.h"
#include "sha256.h"
#include "platform/platform.h"


void menu_toast(const char *text);   // ui/menu.h, which is for the menu's C++ side too (vulkan types)
void vk_present_osd(void);           // gfx_present.c: the OSD's black canvas present (the game's frame pump is parked)

#define ROSTER_MAX 128
#define INPUT_MAX 8192

// v27n capture (TOTK_REWIND_CAPTURE): snapshot.bin holds the memory.c snapshot buffer byte-for-byte
// (SnapHead + the module-perm tables + the runs + the contents); meta.bin holds the small replay state:
// the Play call's registers, the window's flow object and the recorded input. The local replay
// (--rewind-replay) boots the game fully first, then at present N restores the snapshot and re-runs the
// captured Play on the game thread.
#define RW_CAP_MAGIC 0x00000000524d5732ull   // 'RWM2', the meta.bin layout version 1

typedef struct {
    uint64_t magic;
    uint32_t version, pad;
    uint64_t play_host;                  // the absolutized Play host address (the page is at a fixed base)
    uint64_t flow, input_n;
    uint64_t capture_presents;           // the present count when the capture armed (logs172: a mid-boot
                                         //  capture's world carries boot tasks in its queue; restoring it
                                         //  re-runs the game's init and asserts - the refusal keeps the
                                         //  process alive and names the reason)
    uint64_t x[32];
} RwMeta;

static int rw_on;                    // TOTK_REWIND
static int rw_variant;               // TOTK_REWIND_VARIANT: 0 plain rerun, 3 suppress the rerun's Play
static int rw_flight;                // TOTK_REWIND_FLIGHT: keep the rerun's automatic flight dumps
static uint32_t rw_ms;               // TOTK_REWIND_MS: the park waits
static uint64_t swallow_ms;          // TOTK_REWIND_SWALLOW_MS: how long the base pair's residue stays swallowed
static uint64_t rw_budget, rw_used;  // TOTK_REWIND_EVERY arms, then the machinery retires for the session
static volatile int rw_pending;      // armed: the snapshot waits for the window's closing teardown
static volatile int rw_rerun;        // the running window is a rerun
static int rw_gpu_mute;              // TOTK_REWIND_GPU_MUTE: submits are skipped while a rerun window runs
static int rw_gpu_mute_ini;          // the config value, for the restore-tail log (the disarm is unconditional)
static volatile int rw_recording, rw_replaying;
static volatile int rw_rewound;      // the running window's memory was rewound: the LOD clamps stand down
static uint64_t rw_play_host;        // the Play host's page address, for the close's re-dispatch
static Cpu rw_stash;                 // the Play call's registers at the arm: the rerun's argument state
static uint64_t rw_arm_ns, rw_rerun_ns;
static void *rw_roster[ROSTER_MAX];
static uint64_t rw_ids[ROSTER_MAX];  // the roster's thread ids: a freed slot reused by a new thread is not the
static int rw_roster_n;              // same thread - only the id tells them apart
static volatile int rw_driving;      // the close thread is mid-rewind: teardown-shaped calls are the base
static volatile int rw_pair_owned;   // pair's residue member, not a window close (rewind_swallow; ownership
                                     // ends at the rerun's close - the rerun's own pair must run)
static Cpu rw_cpus[ROSTER_MAX];      // v27m.4: the roster's arm-time checkpoint contexts - the threads are
static void *rw_curs[ROSTER_MAX];    // rewound too (logs142: a released close-time continuation walked the
static int rw_exec_idx = -1;         // arm-time world with close-time registers); curs[i] is the Cpu each
                                     // context lives in (a fiber switch inside the window invalidates it);
                                     // rw_exec_idx = the arm controller's slot (the Play's executor)
static int rw_capture;               // TOTK_REWIND_CAPTURE: snapshot to a file at the arm, the window runs on
static int rw_recap;                 // TOTK_REWIND_RECAPTURE: the reborn world re-captures itself at its first
static int rw_main_park;             // TOTK_REWIND_MAIN_PARK: the replay keeps the main parked through the release
                                     // instead of rebirthing it (run 71: the Deck's captured main continuation
                                     // always faults on the local rig - its slow path needs the executor's
                                     // close-time walker, which a replay has no record of). Default off: the
                                     // Deck's own rerun keeps the full rebirth semantics.
static int rw_f5_late;               // TOTK_REWIND_F5_LATE: the drain-at-arm probe (LEVER C, runs 300+): hold the
                                     // arm N extra presents so the queue's tail (the frame-end family: the
                                     // joins, the heap audit, the gfl2 ~IndexedHandleContainer::CheckObjectLeak
                                     // destructor) runs in the LIVE world before the snapshot - the captured
                                     // world then has no stale tail tasks, and the restored world's first
                                     // work is the frame LOOP's (the run300 verdict: the pump is the
                                     // last-resort fallback after the natural resume faults, not the driver
                                     // of a working loop - the tail must never be captured pending)
static uint64_t rw_f5_late_left;     // the hold counter (window-thread request vs the present hook: ATOMIC,
                                     // stored BEFORE the pending flag so the flag never outruns the hold)
static int rw_no_pump;               // TOTK_REWIND_NO_PUMP: the counter-test (runs 300+): skip the pump
                                     // request and let the main resume its captured checkpoint - either
                                     // the run-71 slow-path fault (the pump's necessity re-proven) or
                                     // presents (the pump-intercepts-the-loop hypothesis proven).
                                     // Default off: the pump request is set as always (the full semantics).
static int rw_fault_cont;            // TOTK_REWIND_FAULT_CONTINUE: a guest fault in a rerun thread abandons the
                                     // faulting dispatch (pc <- x30, x0 <- 0) and re-dispatches instead of
                                     // ending the run - the crash report still prints in full
static int rw_soft;                  // TOTK_REWIND_SOFT_MATCH: P0's fingerprint/shape mismatches log instead of
                                     // fatal (a knowingly-divergent replay)
static int rw_nvn_swallow;           // TOTK_REWIND_NVN_SWALLOW: a restored world's null-handle nvn submit is a
                                     // named gap (the sanitizer-drift class, run 94): log it capped and drop
                                     // the submission instead of ending the run - independent of the guest
                                     // fault-skip knob
static int rw_nvn_fresh;             // TOTK_REWIND_NVN_FRESH: the GPU is not restored - every command buffer's
                                     // recording/submit surface resets to the fresh-boot shape and the world's
                                     // render loop re-records it; rendering resumes at the next frame
static uint64_t rw_present_cap;       // Only bounded test runs set TOTK_REWIND_PRESENT_CAP.
static int rw_nocrc;                 // TOTK_REWIND_NO_CRC: skip the P0 integrity footers at load (speed on
                                     // trusted files); they are still written
static volatile int rw_f5_pending;   // F5: the user asked for a savestate - the capture arms at the next
static int rw_f5_window;             // CameraAnimation/Play (the proven safe point) and writes the three files;
                                     // rw_f5_window marks the window so its close writes the meta and runs on
                                     // presented frame (v27n.7 chained captures)
static uint32_t rw_prov;             // the meta's provenance: 1 = a Deck capture, 2 = a replay re-capture
static char rw_dir[PLAT_PATH_MAX];   // TOTK_REWIND_DIR: the capture directory (absolute)
static int rw_save;                  // TOTK_REWIND_SAVE: also stream the capture from a rewind session
static void *rw_threads;             // v27n.3: the arm-time thread records (kern_rewind_capture_threads)
static uint64_t rw_unlock_addrs[16]; // P1: the lock words the restore zeroes (the captured owner cannot
static int rw_unlock_n;              // survive the rebirth - TryLock's 'mutex owner is not this thread')
static int rw_unlock_off;
static int rw_unlock_log_only;   // the default after the identity-chain fix: report, zero nothing
static uint64_t rw_threads_n;
static uint64_t rw_threads_cap;      // nonzero = the buffer is plat_mem_alloc'd (mmap): release with
                                     // plat_mem_decommit, never free() - a mmap'd page has no malloc
                                     // header, and free() reads one at ptr-8 (the v27n.8 segfault)
static volatile int rw_cap_ok;       // the arm's snapshot stream succeeded: the close may write meta.bin
static uint64_t rw_replay_at;        // TOTK_REPLAY_AT: the present count that triggers the local replay
static uint64_t rw_capture_at;       // TOTK_CAPTURE_AT: the headless F5 - the capture arms at this present
static volatile int rw_capture_fired; // the headless capture fires once per process
static uint64_t rw_f7_at;             // TOTK_REWIND_F7_AT: the headless F7 - the restore arms at this present
static int rw_f7_fired;               // the headless restore fires once per process
static volatile int rw_replay_fired; // the replay runs once per process

static uint64_t rw_replay_again;     // TOTK_REPLAY_AGAIN: the reborn world's present count that arms a
                                     //  second restore from the same capture (the two-restore harness:
                                     //  every per-world reset - the pump counters, the wake-debt ledger,
                                     //  the entry gates - runs again on a world that RAN since its first
                                     //  restore). 0 = off
static int rw_replay_deferred;       // the restore deferred past an open camera-animation window (the F7
                                     // refusal's second layer: a battle/dialog entry that opened between
                                     // the press and the present must not eat the restore)
static int rw_replay_force;          // TOTK_REPLAY_FORCE: the recapture fires at the restore moment
static uint64_t rw_watch_env;        // TOTK_REWIND_WATCH_ADDR's value: the recapture's disarm clears the
                                     // watch mid-run (run306's unnamed writer) - the force path re-arms it
static int rw_break_cont;            // TOTK_REWIND_BREAK_CONTINUE: the rerun's SDK Break logs and resumes
static int rw_no_nudge;              // TOTK_REWIND_NO_NUDGE: the handoff writes stay off - the consumers
                                     // hold their captured waits until the world's own producers re-signal
static int rw_addr_cure;             // bar343 (TOTK_REWIND_ADDR_CURE): under NO_NUDGE, the W_ADDRESS
                                     // surgery alone still runs - the mesh lane's cheapest test (0x51's
                                     // eternal WaitLightEvent park, run338-a's NO-crash-no-progress shape)
static int rw_stagger;               // TOTK_REWIND_STAGGER: bar332's option A - the release replays the
                                     // captured rank (prio, then wseq) instead of the age-inverse burst
static uint64_t rw_replay_presents;  // the reborn world's presents - the run's cap backstop
static volatile uint64_t rw_replay_last_present_ns;   // the kick's stall gate: the last reborn present's time
static char rw_replay_dir[PLAT_PATH_MAX];
static volatile int rw_osd_phase;
static PlatMutex rw_status_lock = PLAT_MUTEX_INIT;

// Serialize final messages with the progress tick so a late tick cannot hide an error.
static void rw_finish(const char *text) {
    plat_mutex_lock(&rw_status_lock);
    __atomic_store_n(&rw_osd_phase, RW_IDLE, __ATOMIC_RELAXED);
    menu_toast(text);
    plat_mutex_unlock(&rw_status_lock);
}

// Refused and rolled-back loads leave the live game outside the replay counters.
static void rw_replay_disarm(void) {
    __atomic_store_n(&rw_osd_phase, RW_IDLE, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_replay_fired, 0, __ATOMIC_RELAXED);
    rw_replay_dir[0] = 0;
    rw_replay_at = 0;
}
static int rw_replay_checked;
static struct { uint64_t arms, rewinds, drops, fail_opens; } rw_stats;

// The multi-thread rebirth (BUILD 3): every record of threads.bin is reborn, not just the main's. A record
// matches the local thread whose TLR block sits at the record's (the kernel hands the blocks out in creation
// order, so the same boot step owns the same block on both sides, and the restored world references the
// thread object at exactly that address). Records with no local thread are born parked; locals with no
// record are held across the release.
#define RW_RECS_MAX 128
typedef struct {
    const RwThreadRec *rec;   // into the threads.bin buffer
    const uint8_t *body;      // the record's Cpu bytes
    uint64_t tpidrro;         // the capture's TLR block address (Cpu offset 288)
    void *t;                  // the local thread: matched, or born at the restore
    int born;                 // the thread was created for this record
} RwRec;
static RwRec rw_recs[RW_RECS_MAX];
static int rw_recs_n;
static void *rw_born[ROSTER_MAX];
static uint64_t rw_born_ids[ROSTER_MAX];
static int rw_born_n;
static int rw_held_n;

static void rebirth_apply(RwRec *e);   // defined below rewind_present: the span, the TLR block, the Cpu
static int rewind_arm_run(Cpu *c);     // the deferred arm's body: parked-world snapshot (P2)
static void rw_osd_fn(void *arg);      // the status OSD thread (spawned at init, below)
static int rewind_fault_redo(void *t);   // the fault skip's redo: re-apply the thread's record

typedef struct { uint64_t buttons; int32_t lx, ly, rx, ry; } RwInput;
static RwInput rw_input[INPUT_MAX];

static int capture_threads_bin(int write);   // v27m.5: defined below capture_meta; the arm's stream block
                                              // calls it first
static uint32_t rw_input_n, rw_input_at;
static int rw_live_input;

int rewind_requested(void) {
#if defined(__linux__) || defined(_WIN32)
    int mode = rt_knob("REWIND", "1");
#else
    int mode = rt_knob("REWIND", "0");
#endif
    return RT_KNOB_ON(mode);
}

static void resolve_slot(void *unused) {
    (void)unused;
    const char *dir = cfg_get("TOTK_REWIND_DIR");
    char dirbuf[PLAT_PATH_MAX];
    if (!dir || !*dir) {
        dir = fs_savestate_dir(dirbuf, sizeof dirbuf) ? dirbuf : NULL;
#ifdef _WIN32
        if (dir) {
            size_t len = strlen(dirbuf);
            if (len + sizeof "/windows" > sizeof dirbuf) dir = NULL;
            else memcpy(dirbuf + len, "/windows", sizeof "/windows");
        }
#endif
    }
    if (!dir || strlen(dir) >= sizeof rw_dir || !plat_full_path(dir, rw_dir, sizeof rw_dir) ||
        strlen(rw_dir) + sizeof "/recap/snapshot.bin" > sizeof rw_dir) {
        rw_dir[0] = 0;
        rt_log("rewind: invalid savestate directory");
        return;
    }
    rt_log("rewind: savestate directory: %s", rw_dir);
}

// Save storage selects the active slot after patch initialization.
static int slot_ready(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, resolve_slot, NULL);
    return rw_dir[0] != 0;
}

void rewind_init(void) {
    if (!rewind_requested()) return;
    rw_on = 1;
    {   // F4 (the review): spawn the OSD once, at init - a per-restore spawn would accumulate an
        // immortal thread per F7, and a restore-tail spawn misses the FIRST arm/restore entirely
        // (F3: the exact freeze being fixed happens before the thread exists).
        static volatile int osd_up;
        if (!__atomic_test_and_set(&osd_up, __ATOMIC_RELAXED)) {
            int spawned = plat_thread_spawn(rw_osd_fn, NULL, "rw-osd", 0);
            rt_log("rewind: the status osd %s", spawned ? "spawned" : "FAILED to spawn");
        }
    }
    const char *v = cfg_get("TOTK_REWIND_VARIANT");
    rw_variant = v && *v ? (!strcmp(v, "3") ? 3 : 0) : 0;
    const char *ms = cfg_get("TOTK_REWIND_MS");
    rw_ms = ms && *ms ? (uint32_t)strtoul(ms, NULL, 10) : 2000;
    const char *ev = cfg_get("TOTK_REWIND_EVERY");
    rw_budget = ev && *ev ? strtoull(ev, NULL, 10) : 0;
    const char *fl = cfg_get("TOTK_REWIND_FLIGHT");
    rw_flight = fl && *fl ? (!strcmp(fl, "0") ? 0 : 1) : 0;
    const char *cp = cfg_get("TOTK_REWIND_CAPTURE");
    rw_capture = cp && *cp ? (!strcmp(cp, "0") ? 0 : 1) : 0;
    const char *sv = cfg_get("TOTK_REWIND_SAVE");
    rw_save = sv && *sv ? (!strcmp(sv, "0") ? 0 : 1) : 0;   // a rewind session also streams the capture:
                                                            // the same throw validates the rerun AND feeds
                                                            // the local replay (the v2 thread records ride
                                                            // the arm in both modes)
    const char *rc = cfg_get("TOTK_REWIND_RECAPTURE");
    rw_recap = rc && *rc ? (!strcmp(rc, "0") ? 0 : 1) : 0;   // v27n.7 chained captures: the replay
                                                             // re-captures the reborn world once at its
                                                             // first post-rebirth present (TOTK_REWIND_DIR
                                                             // receives the files; the Deck rerun's shape)
    const char *mk = cfg_get("TOTK_REWIND_MAIN_PARK");
    rw_main_park = mk && *mk ? (!strcmp(mk, "0") ? 0 : 1) : 0;
    const char *np = cfg_get("TOTK_REWIND_NO_PUMP");
    rw_no_pump = !np || !*np || strcmp(np, "0") != 0;
    const char *fo = cfg_get("TOTK_REPLAY_FORCE");
    rw_replay_force = fo && *fo ? (!strcmp(fo, "0") ? 0 : 1) : 0;
    const char *fc = cfg_get("TOTK_REWIND_FAULT_CONTINUE");
    rw_fault_cont = fc && *fc ? (!strcmp(fc, "0") ? 0 : 1) : 0;
    const char *sm = cfg_get("TOTK_REWIND_SOFT_MATCH");
    rw_soft = sm && *sm ? (!strcmp(sm, "0") ? 0 : 1) : 0;
    const char *ns = cfg_get("TOTK_REWIND_NVN_SWALLOW");
    rw_nvn_swallow = ns && *ns ? (!strcmp(ns, "0") ? 0 : 1) : 0;
    const char *nf = cfg_get("TOTK_REWIND_NVN_FRESH");
    rw_nvn_fresh = !nf || !*nf || strcmp(nf, "0") != 0;
    const char *pc = cfg_get("TOTK_REWIND_PRESENT_CAP");
    if (pc && *pc) {
        rw_present_cap = strtoull(pc, NULL, 0);
        rt_log("rewind: the reborn world's present cap reads %llu (TOTK_REWIND_PRESENT_CAP; 0 = unlimited)",
               (unsigned long long)rw_present_cap);
    }
    const char *evk = cfg_get("TOTK_REWIND_EVIDENCE");
    if (evk && *evk && strcmp(evk, "0")) mem_rewind_capture_hold(1);
    const char *nc = cfg_get("TOTK_REWIND_NO_CRC");
    rw_nocrc = nc && *nc ? (!strcmp(nc, "0") ? 0 : 1) : 0;
    const char *gm = cfg_get("TOTK_REWIND_GPU_MUTE");
    rw_gpu_mute = gm && *gm ? (!strcmp(gm, "0") ? 0 : 1) : 0;
    rw_gpu_mute_ini = rw_gpu_mute;
    const char *bc = cfg_get("TOTK_REWIND_BREAK_CONTINUE");
    rw_break_cont = bc && *bc ? (!strcmp(bc, "0") ? 0 : 1) : 0;   // the rerun's SDK Break (the sync-op
                                                                  // abort) logs and resumes instead of
                                                                  // ending the run
    const char *nn = cfg_get("TOTK_REWIND_NO_NUDGE");
    rw_no_nudge = !nn || !*nn || strcmp(nn, "0") != 0;           // bar311's synthesis: the nudges +
                                                                  // wake debts push the consumers past
                                                                  // their gates into stale payload
    const char *ac = cfg_get("TOTK_REWIND_ADDR_CURE");
    rw_addr_cure = !ac || !*ac || strcmp(ac, "0") != 0;          // bar343: the mesh lane's carve-out -
                                                                  // under NO_NUDGE the W_ADDRESS surgery
                                                                  // (claim release + counter replay +
                                                                  // address wake) alone still runs; the
                                                                  // condvar nudges and the wake-debt
                                                                  // payment stay off (bar311's rule)
    const char *sg = cfg_get("TOTK_REWIND_STAGGER");
    rw_stagger = !sg || !*sg || strcmp(sg, "0") != 0;            // bar332's option A: the release
                                                                  // replays the captured rank - off
                                                                  // keeps the control shape (the A/B
                                                                  // pair's byte parity)
    // P1: the captured LOCK STATE used to be zeroed here because the reborn threads' identity was
    // broken (the +0x1f8 re-point at the zeroed local placeholder made every free mutex look owned by
    // the caller - owner 0 == id 0 - and TryLock asserted; see the born-TLR placement note). With the
    // captured chain preserved, the captured lock state is MEANINGFUL: a zeroed owner reads "not
    // locked" to every real thread id and re-acquires cleanly. The default is therefore LOG-ONLY
    // (what stood there is reported, nothing written); TOTK_REWIND_UNLOCK=<addrs> opts back into
    // zeroing for a capture that froze a thread mid-critical-section, 'off' skips entirely.
    rw_unlock_addrs[0] = 0x7005d78608ull;   // the dtor registry walker's mutexes (f_700540d330 locks
    rw_unlock_addrs[1] = 0x7005d7860cull;   // 0x608 and 0x60c) and the dtor entry's mutex (f_700540f460
    rw_unlock_addrs[2] = 0x7005d78614ull;   // locks 0x614); the neighboring words hold data - not listed
    rw_unlock_n = 3;
    const char *ul = cfg_get("TOTK_REWIND_UNLOCK");
    if (ul && !strcmp(ul, "off")) {
        rw_unlock_n = 0;
        rw_unlock_off = 1;
    } else if (ul && *ul) {
        rw_unlock_n = 0;
        char spec[512];
        snprintf(spec, sizeof spec, "%s", ul);
        for (char *s = spec, *end; s && rw_unlock_n < 16; s = end) {
            end = strchr(s, ',');
            if (end) *end++ = 0;
            rw_unlock_addrs[rw_unlock_n++] = strtoull(s, NULL, 16);
        }
    } else {
        rw_unlock_log_only = 1;   // the default: report the captured lock state, zero nothing
    }
    // The chained-capture loop's local exercise: locally the reborn world never presents again
    // (run 15), so the n==1 re-arm never fires - this knob fires the recapture at the restore
    // moment, and the next run loads the recap (TOTK_REWIND_DIR/recap) as its base capture.
    const char *swm = cfg_get("TOTK_REWIND_SWALLOW_MS");
    swallow_ms = swm && *swm ? strtoull(swm, NULL, 10) : 500;
    const char *ra = cfg_get("TOTK_REPLAY_AT");
    rw_replay_at = ra && *ra ? strtoull(ra, NULL, 10) : 600;
    const char *ag = cfg_get("TOTK_REPLAY_AGAIN");
    rw_replay_again = ag && *ag ? strtoull(ag, NULL, 10) : 0;
    const char *ca = cfg_get("TOTK_CAPTURE_AT");
    rw_capture_at = ca && *ca ? strtoull(ca, NULL, 10) : 0;
    const char *f5l = cfg_get("TOTK_REWIND_F5_LATE");
    rw_f5_late = f5l && *f5l ? (int)strtoull(f5l, NULL, 10) : 0;
    const char *f7 = cfg_get("TOTK_REWIND_F7_AT");
    rw_f7_at = f7 && *f7 ? strtoull(f7, NULL, 10) : 0;
    rt_log("rewind: on (variant %u, park cap %u ms, %llu arms; the storm window is snapshotted at "
           "CameraAnimation/Play and re-run at its teardown)%s%s%s%s%s%s%s%s%s%s",
           rw_variant, rw_ms, (unsigned long long)rw_budget,
           rw_flight ? "" : "; the rerun's automatic flight dumps are suppressed (TOTK_REWIND_FLIGHT)",
           rw_capture ? "; capture mode: the snapshot is written to disk at the arm, the window runs on unrewound"
                       : "",
           rw_save ? "; save mode: the capture (snapshot+threads+meta) is also streamed from this rewind session"
                   : "",
           rw_recap ? "; recapture: the replay re-captures the reborn world once (TOTK_REWIND_DIR)"
                    : "",
           rw_replay_force ? "; force: the recapture fires at the restore moment (TOTK_REPLAY_FORCE)"
                           : "",
           rw_break_cont ? "; Break continues: the rerun's SDK abort logs and resumes "
                           "(TOTK_REWIND_BREAK_CONTINUE)"
                          : "",
           rw_fault_cont ? "; fault continues: a rerun thread's guest fault abandons the dispatch and "
                           "re-dispatches (TOTK_REWIND_FAULT_CONTINUE)"
                         : "",
           rw_soft ? "; soft match: the capture's fingerprints and roster shape log instead of fatal "
                     "(TOTK_REWIND_SOFT_MATCH)"
                   : "",
           rw_nocrc ? "; no CRC: the integrity footers are not verified at load (TOTK_REWIND_NO_CRC)" : "",
           "; F5 saves, F7 loads");
    if (rw_capture_at)
        rt_log("rewind: headless capture: the F5 fires at present %llu (TOTK_CAPTURE_AT)",
               (unsigned long long)rw_capture_at);
    if (rw_f7_at)
        rt_log("rewind: headless restore: the F7 fires at present %llu (TOTK_REWIND_F7_AT)",
               (unsigned long long)rw_f7_at);
}

int rewind_rerun(void) { return rw_on && __atomic_load_n(&rw_rerun, __ATOMIC_RELAXED); }
int rewind_replaying(void) { return rw_on && __atomic_load_n(&rw_replaying, __ATOMIC_RELAXED); }

// The rerun's SDK Break (P1: the sync-op abort the restored world hits): when the knob asks, the Break logs
// its chain and the SVC resumes - the aborted op is lost, the sanitized surfaces carry the state instead.
int rewind_break_continue(void) { return rw_break_cont && rewind_rerun(); }

// The restored world's null-handle nvn submit as a named gap (bar378-c): the
// submit's command buffer is a sanitizer-drift artifact, never honest work.
int rewind_nvn_swallow(void) { return rw_nvn_swallow && rewind_replaying(); }

// The GPU is not restored (bar379, the user's direction): the command buffers
// restart fresh and the world's own render loop re-records them. The sanitize
// call site is restore-only, so the knob rides rw_on, not the replay window
// (rw_replaying's set point sits after part of the restore sequence).
int rewind_nvn_fresh(void) { return rw_nvn_fresh && rw_on; }

// The nudge gate (bar311's synthesis): TOTK_REWIND_NO_NUDGE holds the reborn consumers in their
// captured waits - the restore-time blanket nudge, the light-lock releases, the wake-debt payments
// and every heartbeat nudge stay off until the world's own producers re-signal.
int rewind_no_nudge(void) { return rw_no_nudge; }

// bar332 (option A): TOTK_REWIND_STAGGER turns the restore's release into the captured-rank
// replay (kern_rewind_phase_ranked) and the wait delivery into the captured registration order -
// the 331d endgame's read-0 family was ORDER divergence: the burst broadcast frees the wave
// age-inverse (the g_all walk is LIFO), and the shared allocator state then walks off the
// snapshot's runs. Default OFF: the control run stays byte-identical to 331d (the A/B pair's A).
int rewind_stagger(void) { return rw_stagger; }

// The release rank (L1's input): the waiters first - ordered the way pick() read the captured
// world, prio ascending then the registration ordinal wseq ascending - and the arm-runners
// (threads running at the arm, no wait record) last: never parked on a wait, they rode the
// running set's own interleave; they ride the remainder broadcast's tail.
typedef struct {
    uint64_t id;
    int64_t prio;
    uint64_t wseq;
    int waited;   // 1: the arm caught this thread on a wait - it ranks by (prio, wseq)
} RwRank;
static int rw_rank_cmp(const void *pa, const void *pb) {
    const RwRank *a = pa, *b = pb;
    if (a->waited != b->waited) return a->waited ? -1 : 1;
    if (a->prio != b->prio) return a->prio < b->prio ? -1 : 1;
    if (a->wseq != b->wseq) return a->wseq < b->wseq ? -1 : 1;
    return a->id < b->id ? -1 : (a->id > b->id ? 1 : 0);
}

// The GPU mute (v27n.9): while a rerun window runs, every QueueSubmitCommands is skipped - the restored
// world's command handles are stale against the host's released recordings, and the teardown is
// logic-driven, so the animation reaches it without rendering a frame (the user's design: 'the rendering
// is not what the scene tear down causes'). The base window's rendering is untouched.
int rewind_gpu_mute(void) { return __atomic_load_n(&rw_gpu_mute, __ATOMIC_RELAXED) && rewind_rerun(); }

// May an automatic flight dump trigger right now? The rerun is a controlled copy of the base window: its dumps
// would only double the disk use, so they stay off unless TOTK_REWIND_FLIGHT asks for them. Manual triggers
// (F8, TOTK_FLIGHT_AT) are not affected.
int rewind_flight_ok(void) {
    if (!rw_on || rw_flight) return 1;
    return !__atomic_load_n(&rw_rerun, __ATOMIC_RELAXED);
}

// 1 from a successful restore until the next arm: the window's memory is the arm-time world again, and the
// LOD clamps stand down for it (a deferred destruction here could free an object the rerun's own teardown
// destroys too). The clamp waiters parked across the rewind skip their deferred work with it.
int rewind_rewound(void) {
    return rw_on && __atomic_load_n(&rw_rewound, __ATOMIC_RELAXED);
}

// host_cmd_aux asks this for every teardown-shaped exec b (the caller checks the shape: the window's flow
// object in x2, the exec registry in x3). 1 while the rewind owns the animation's teardown pair - the residue
// member that was still queued when the first member triggered the rewind must neither close the rerun's
// window nor run its teardown body: logs139 crashed because the residue closed the rerun's window 1 ms into
// the rerun and its teardown body then destroyed the rerun's objects under it. The post-restore ownership is
// time-bound (TOTK_REWIND_SWALLOW_MS, default 500): the residue arrives within ~1 ms of the rerun's Play,
// while the rerun's own teardown - the experiment's readout - takes ~2 s. Ownership also covers the close
// itself, so a residue arriving mid-restore cannot dispatch its body against the memcpy.
int rewind_swallow(void) {
    if (!rw_on) return 0;
    if (__atomic_load_n(&rw_driving, __ATOMIC_RELAXED)) return 1;
    if (!__atomic_load_n(&rw_pair_owned, __ATOMIC_RELAXED)) return 0;
    return plat_now_ns() - rw_rerun_ns < swallow_ms * 1000000ull;
}

// The storm block calls this right after the window opened. P2 (TOTK_REWIND_ARM_AT, default "present"):
// the arm defers to the next present - the Play hook only validates the gates, captures the Play call's
// register stash and flags; the present hook runs the park + snapshot on a consistent frame boundary (the
// whole world sits between frames, not mid-Play inside the animation's own execution). "play" restores the
// inline arm. Returns -1 when the caller must suppress the Play (a variant 3 rerun), 1 when the arm ran or
// was deferred (the caller rebases the watchdog cap either way - the deferred arm rebases again after its
// own pause), 0 otherwise.
static volatile int rw_arm_pending;   // the deferred arm: the next present takes the snapshot
static Cpu rw_defer_stash;            // the Play call's registers, captured at the Play (the present's own
static uint64_t rw_defer_play;        // registers are the present call's, not the Play's)

// P0's stability probe, shared by the arm and the recapture: the live-thread table rides before the
// snapshot; a digest change after it means a thread moved under the copy and the capture would be torn.
// The diff names the mover; the caller skips the capture (logs150: the rt_fatal cost the whole session).
static uint64_t rw_probe_pre[48 * 5];
static int rw_probe_pre_n;

static void rewind_probe_before(uint64_t *digest) {
    rw_probe_pre_n = kern_rewind_stability_table(rw_probe_pre, 48);
    *digest = kern_rewind_stability_digest();
}

static int rewind_probe_after(uint64_t digest, const char *consequence) {
    if (kern_rewind_stability_digest() == digest) return 0;
    uint64_t post[48 * 5];
    int n = kern_rewind_stability_table(post, 48);
    rt_log("rewind: the world moved during the snapshot - %s", consequence);
    int shown = 0;
    for (int i = 0; i < n && shown < 12; i++) {
        const uint64_t *q = post + i * 5, *p = NULL;
        for (int j = 0; j < rw_probe_pre_n; j++)
            if (rw_probe_pre[j * 5] == q[0]) { p = rw_probe_pre + j * 5; break; }
        char d1[64], d2[64];
        if (!p) {
            rt_log("rewind:   thread %llx appeared: pc %s sp %#llx", (unsigned long long)q[0],
                   ldr_describe(q[3], d1, sizeof d1), (unsigned long long)q[4]);
            shown++;
        } else if (p[1] != q[1] || p[2] != q[2] || p[3] != q[3] || p[4] != q[4]) {
            rt_log("rewind:   thread %llx prio %llu %s: pc %s sp %#llx (was pc %s sp %#llx, %s)",
                   (unsigned long long)q[0], (unsigned long long)q[1], q[2] ? "parked" : "RUNNING",
                   ldr_describe(q[3], d1, sizeof d1), (unsigned long long)q[4],
                   ldr_describe(p[3], d2, sizeof d2), (unsigned long long)p[4], p[2] ? "parked" : "running");
            shown++;
        }
    }
    for (int j = 0; j < rw_probe_pre_n; j++) {
        int gone = 1;
        for (int i = 0; i < n; i++)
            if (post[i * 5] == rw_probe_pre[j * 5]) { gone = 0; break; }
        if (gone) rt_log("rewind:   thread %llx vanished during the snapshot",
                         (unsigned long long)rw_probe_pre[j * 5]);
    }
    return 1;
}

// The arm body: park the roster, snapshot, save the checkpoint contexts, stream the capture. Runs either
// inline at the Play (ARM_AT=play) or at the present hook (the default). Returns the rewind_play contract
// value; the deferred caller ignores it and rebases the watchdog caps itself.
// One scan of the spin wedges (the patient loop's body): every S_RUN thread sitting in an sdk sync
// spin whose lock-word owner is NOT a currently-running thread gets its word freed. Returns the count.
static int rw_unwedge_round(void) {
    uint64_t tab[48 * 10];
    int n = kern_rewind_wait_table(tab, 48);
    int freed = 0;
    for (int i = 0; i < n; i++) {
        uint64_t id = tab[i * 10 + 0];
        if ((int)tab[i * 10 + 3] != 1 /* S_RUN */) continue;
        uint64_t word = kern_rewind_spin_word(id);
        if (!word || (word & 3) || !plat_mem_readable(word, 4)) continue;
        uint32_t w = *(const uint32_t *)(uintptr_t)word;
        uint32_t owner = w & 0x3fffffffu;   // bit30 = the waiters flag
        if (!owner) continue;
        if (kern_rewind_owner_is_running(owner)) continue;   // a live owner releases on its own - never steal
        __atomic_store_n((uint32_t *)(uintptr_t)word, 0u, __ATOMIC_SEQ_CST);
        freed++;
        rt_log("rewind: the arm freed thread %#llx's spin lock %#llx (owner internal tid %#llx is not "
               "running)", (unsigned long long)id, (unsigned long long)word, (unsigned long long)owner);
    }
    return freed;
}

static int rewind_arm_run(Cpu *c) {
    if (!slot_ready()) {
        rw_f5_window = 0;
        rw_finish(RW_LABEL "Invalid save folder.");
        return 0;
    }
    __atomic_store_n(&rw_osd_phase, RW_CAPTURING, __ATOMIC_RELAXED);
    rw_roster_n = kern_rewind_roster(rw_roster, rw_ids, ROSTER_MAX);
    kern_rewind_set_controller(kern_rewind_self());
    if (!kern_rewind_begin_park(1, rw_ms)) {
        kern_rewind_set_controller(NULL);
        rw_f5_window = 0;
        rw_finish(RW_LABEL "Game still active. Try saving again.");
        return 0;
    }
    kern_rewind_park_request(rw_roster, rw_ids, rw_roster_n);
    uint64_t t0 = plat_now_ns();
    int settled = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, rw_ms);
    rt_log("rewind: capture initial park %llu ms", (unsigned long long)((plat_now_ns() - t0) / 1000000));
    // logs154: the late movers surface in the sdk Enter spin (and park at its svc) only SECONDS after
    // the request - at the first poll they sit elsewhere behind a stale host-call pc, so the spin
    // unwedge cannot see them yet, and they unblocked mid-snapshot, which the probe correctly refused.
    // Patient quiesce: unwedge and re-poll in rounds until the world settles - a still world is the
    // whole point of the capture. ~6 s budget on top of the park deadline; the probe stays strict.
    int rounds = 0, unwedged = 0;
    while (!settled && rounds < 12 && plat_now_ns() - t0 < 12000000000ull) {
        rounds++;
        unwedged += rw_unwedge_round();
        settled = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, 500);
    }
#ifdef _WIN32
    if (rounds)
        rt_log("rewind: the park needed %d extra quiesce round(s) (%d spin word(s) freed) - %s", rounds,
               unwedged, settled ? "settled" : "NOT settled");
    if (!settled) {
        rt_log("rewind: capture refused because the Windows threads did not settle");
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rw_f5_window = 0;
        rw_finish(RW_LABEL "Game still active. Try saving again.");
        return 0;
    }
#else
    if (rounds)
        rt_log("rewind: the park needed %d extra quiesce round(s) (%d spin word(s) freed) - %s", rounds,
               unwedged, settled ? "settled" : "NOT settled - the snapshot runs anyway");
#endif
    uint64_t runs = 0;
    uint64_t bytes = 0;
    // The snapshot attempt loop: the stability probe refuses a capture when a thread moved under the
    // copy (logs150: the strict probe). The mover is parked by then - the park request is still active
    // and it hit the Enter spin's svc during the copy - so a retry finds a still world where the first
    // attempt could not (releasing the world between attempts lets the mover walk back to its
    // host-call pin and the next present refuses again: runs 125/125b looped 160 times). Bounded: four
    // attempts; a snapshot FAILURE (the size cap) is not a mover problem and is not retried.
    int ok = 0, skipped = 0;
    for (int attempt = 1; attempt <= 4; attempt++) {
        uint64_t dig0;
        rewind_probe_before(&dig0);
        ok = mem_rewind_snapshot(&runs, &bytes);
        skipped = ok && rewind_probe_after(dig0, attempt < 4
                           ? "the capture retries - the mover is parked by now"
                           : "the capture is skipped (the window runs on unrewound; TOTK_REWIND_MS raises "
                             "the park's deadline)");
        if (!ok || !skipped) break;
        if (attempt < 4) {
            mem_rewind_drop();      // the torn capture's buffer goes back...
            mem_rewind_release();   // ...and its ~2 GiB decommit, exactly like the give-up path
            kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, 500);   // the fresh parkers register
            rt_log("rewind: the world moved during the snapshot - capture retry %d/3 begins (the movers "
                   "are parked by now)", attempt);
        }
        ok = 0;
    }
    if (skipped) ok = 0;
    void *recordings = NULL;
    size_t recording_bytes = 0;
    // Manual F5 needs the same thread records as automatic disk captures.
    const int write_capture = rw_capture || rw_save || rw_f5_window;
    if (ok && write_capture && rt_knob("REWIND_RECORDINGS", "1")) {
        recordings = nvn_recordings_save(&recording_bytes);
        if (!recordings) {
            rt_log("rewind: recording archive allocation failed or exceeded its limit");
            ok = 0;
        }
    }
    if (ok) {   // v27m.4: the parked threads' checkpoint contexts ride the snapshot - the close reborns them
        for (int i = 0; i < rw_roster_n; i++)
            if (rw_roster[i] == kern_rewind_self()) rw_exec_idx = i;
        int saved = kern_rewind_save_cpus(rw_roster, rw_ids, rw_roster_n, kern_rewind_self(), rw_cpus, rw_curs);
        rt_log("rewind: %d thread contexts saved at the arm (the executor's roster slot %d)", saved, rw_exec_idx);
        if (write_capture) {           // v27m.5: the arm-time thread records ride the capture (the rebirth-ready
                                       // dump: per thread the checkpoint Cpu, TLS/TLR+thread-obj, and the main
                                       // thread's live stack span) - taken here the phase is still 1, every
                                       // roster thread parked or blocked, so the contexts are stable
            uint64_t tn = kern_rewind_capture_threads(rw_roster, rw_ids, rw_roster_n, NULL, 0);
            rw_threads = tn ? malloc(tn) : NULL;
            rw_threads_cap = 0;
            if (rw_threads) {
                rw_threads_n = kern_rewind_capture_threads(rw_roster, rw_ids, rw_roster_n, rw_threads, tn);
                if (!rw_threads_n) {
                    free(rw_threads);
                    rw_threads = NULL;
                    rw_threads_n = 0;
                    rt_log("rewind: the thread capture overflowed - threads.bin skipped");
                }
            } else if (tn)
                rt_log("rewind: the thread capture alloc failed (%llu bytes) - threads.bin skipped",
                       (unsigned long long)tn);
        }
    }
    kern_rewind_phase(2);
    kern_rewind_set_controller(NULL);
    if (!ok) {
        __atomic_store_n(&rw_osd_phase, 0, __ATOMIC_RELAXED);   // the OSD stands down BEFORE the verdict toast (its next tick would clobber it)
        mem_rewind_drop();
        if (skipped) {   // the stability probe: the torn capture's buffer goes back, the F5 marker too
            mem_rewind_release();
            rw_f5_window = 0;
            rw_finish(RW_LABEL "Game still active. Try saving again.");
        } else {
            rt_log("rewind: the snapshot failed (over TOTK_REWIND_CAP_MB?), the window runs on unrewound");
            rw_finish(RW_LABEL "Save failed. See pokinative.log.");
        }
        return 0;
    }
    rw_used++;
    rw_arm_ns = plat_now_ns();
    rw_input_n = 0;
    __atomic_store_n(&rw_rewound, 0, __ATOMIC_RELAXED);   // a fresh window: the clamps work normally again
    __atomic_store_n(&rw_recording, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&rw_stats.arms, 1, __ATOMIC_RELAXED);
    rw_cap_ok = 0;
    if (write_capture) {
        // v27n capture: the snapshot goes to disk (the 2.6 GiB copy already happened; the stream adds the
        // SD write), the meta follows at the close when the input is complete. A capture session's window
        // runs normally - no pending rewind, no swallow, no rerun. Save mode (TOTK_REWIND_SAVE) streams
        // the same capture from a rewind session and then CONTINUES into the rewind. F5 (the manual
        // savestate) takes the capture path too - no rewind follows its window.
        char path[PLAT_PATH_MAX];
        snprintf(path, sizeof path, "%s/snapshot.bin", rw_dir);
        __atomic_store_n(&rw_osd_phase, RW_WRITING, __ATOMIC_RELAXED);
        plat_file_mkdir_p(rw_dir);
        int written = rw_threads && mem_rewind_stream_extra(path, recordings, recording_bytes);
        free(recordings);
        // Disk-only captures never restore from RAM. The thread and meta writers
        // use separate buffers. Keep the snapshot for a pending in-session rewind.
        if (rw_capture || rw_f5_window) mem_rewind_release();
        if (!written) {
            rt_log("rewind: the capture write failed (%s) - the window runs on unrewound", path);
            capture_threads_bin(0);
            rw_finish(RW_LABEL "Write failed. Check free space and permissions.");
            if (rw_capture || rw_f5_window) {
                __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
                rw_f5_window = 0;
                return 0;
            }
        } else {
            rw_cap_ok = 1;
            if (!capture_threads_bin(1)) {
                rw_cap_ok = 0;
                __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
                rw_f5_window = 0;
                rw_finish(RW_LABEL "Save incomplete. See pokinative.log.");
                return 0;
            }
            rt_log("rewind: captured %s (%llu runs, %.1f MiB) in %llu ms%s", path,
                   (unsigned long long)runs, (double)bytes / (1024.0 * 1024.0),
                   (unsigned long long)((plat_now_ns() - t0) / 1000000ull),
                   rw_capture ? " - the window runs on unrewound"
                              : rw_f5_window ? " - the savestate is written" : " - the rewind follows");
            __atomic_store_n(&rw_osd_phase, RW_IDLE, __ATOMIC_RELAXED);
            if (rw_capture || rw_f5_window) return 1;
        }
    }
    __atomic_store_n(&rw_pending, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&rw_stats.arms, 1, __ATOMIC_RELAXED);
    rt_log("rewind: armed (snapshot %llu runs, %.1f MiB, threads settled %s in %llu ms)",
           (unsigned long long)runs, (double)bytes / (1024.0 * 1024.0), settled ? "yes" : "NO",
           (unsigned long long)((plat_now_ns() - t0) / 1000000ull));
    { __atomic_store_n(&rw_osd_phase, 0, __ATOMIC_RELAXED); return 1; }
}

int rewind_play(Cpu *c, uint64_t play_host) {
    if (!rw_on) return 0;
    if (rewind_replay_active()) return 0;   // replay mode: the captured world is restored wholesale at
                                            // TOTK_REPLAY_AT - no local arms (a capture here would overwrite
                                            // the very capture the replay loads)
    if (__atomic_load_n(&rw_rerun, __ATOMIC_RELAXED)) {
        // The rerun's own Play: the window is already open; variant 3 suppresses the animation instead, the
        // watchdog closes that window.
        if (rw_variant == 3) {
            // The camera-hold experiment has no rerun Play: the threads already resumed at the close
            // (phase 4), their close-time work runs on the rewound world, and the watchdog - which needs
            // a running combine thread - closes the window.
            rt_log("rewind: the rerun's Play is suppressed (variant %u) - the watchdog closes the window",
                   rw_variant);
            return -1;
        }
        return 0;
    }
    if (__atomic_load_n(&rw_pending, __ATOMIC_RELAXED)) {
        // A second Play while a rewind is pending: the newest animation owns the window, the snapshot is stale.
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&rw_stats.drops, 1, __ATOMIC_RELAXED);
        rt_log("rewind: pending rewind dropped - a second CameraAnimation/Play replaced the window");
        return 0;
    }
    int f5 = __atomic_exchange_n(&rw_f5_pending, 0, __ATOMIC_RELAXED);
    if (f5) {
        rt_log("rewind: F5 - arming the capture at this CameraAnimation/Play (the manual arm skips the "
               "arm budget)");
        rw_f5_window = 1;
    }
    if (!f5 && rw_used >= rw_budget) {
        static int retired;
        if (!retired) {
            retired = 1;
            rt_log("rewind: retired for the session (%llu arms done, TOTK_REWIND_EVERY)",
                   (unsigned long long)rw_used);
        }
        return 0;
    }
    if (mem_rbw_armed()) {
        static int rbw_said;
        if (!rbw_said) {
            rbw_said = 1;
            rt_log("rewind: refused, the readback watch is armed (TOTK_READBACK_WATCH)");
        }
        return 0;
    }
    if (!kern_rewind_self()) return 0;   // command hosts run on guest threads; fail open otherwise
    // P2: the arm defers to the next present - the register stash is captured HERE (the Play call's
    // argument state, exactly what rw_stash held inline), the snapshot moves to the frame boundary.
    rw_defer_stash = *c;
    rw_defer_play = play_host;
    __atomic_store_n(&rw_arm_pending, 1, __ATOMIC_RELAXED);
    return 1;
}

// v27n capture: the meta follows at the close, when the input recording is complete - the Play call's
// registers (the rerun's argument state), the window's flow object and the recorded input, atomically written
// after snapshot.bin is complete (a crash leaves the pair apart, never a half meta).
static void capture_meta(void) {
    // P0: the meta gains the build fingerprint ('RWMX': the folded exefs SHA-256 table - a capture from
    // another game build must not load into this one) and the integrity footer ('RWMR': CRC-32 of
    // everything before it), both after the input array so the v1 layout keeps its prefix.
    uint64_t mod_hash = 0;
    for (int i = 0; i < rt_exefs_sha256_count; i++) {
        uint64_t v = 0;
        for (const char *s = rt_exefs_sha256[i].sha256; *s; s++)
            v = (v << 4) | (uint64_t)(*s <= '9' ? *s - '0' : (*s | 0x20) - 'a' + 10);
        mod_hash = (mod_hash ^ v) * 0x100000001b3ull;
    }
    uint64_t ext[4] = {RW_META_EXT_MAGIC, 4 * 8, mod_hash, rw_play_host};
    RwMeta *m = malloc(sizeof(RwMeta) + (size_t)rw_input_n * sizeof(RwInput) + sizeof ext + 16);
    if (!m) {
        rw_finish(RW_LABEL "Save incomplete. Out of memory.");
        rt_log("rewind: the capture meta alloc failed");
        return;
    }
    *m = (RwMeta){RW_CAP_MAGIC, 1, rw_prov, rw_play_host, rw_stash.x[2], rw_input_n,
                  gfx_frames_for_meta(),
                  {rw_stash.x[0], rw_stash.x[1], rw_stash.x[2], rw_stash.x[3], rw_stash.x[4], rw_stash.x[5],
                   rw_stash.x[6], rw_stash.x[7], rw_stash.x[8], rw_stash.x[9], rw_stash.x[10], rw_stash.x[11],
                   rw_stash.x[12], rw_stash.x[13], rw_stash.x[14], rw_stash.x[15], rw_stash.x[16],
                   rw_stash.x[17], rw_stash.x[18], rw_stash.x[19], rw_stash.x[20], rw_stash.x[21],
                   rw_stash.x[22], rw_stash.x[23], rw_stash.x[24], rw_stash.x[25], rw_stash.x[26],
                   rw_stash.x[27], rw_stash.x[28], rw_stash.x[29], rw_stash.x[30], rw_stash.x[31]}};
    uint64_t total = sizeof *m + (size_t)rw_input_n * sizeof *rw_input;
    if (rw_input_n) memcpy(m + 1, rw_input, (size_t)rw_input_n * sizeof *rw_input);
    memcpy((uint8_t *)m + total, ext, sizeof ext);
    total += sizeof ext;
    uint64_t foot[2] = {RW_META_FOOT_MAGIC, rt_crc32(m, total, 0)};
    memcpy((uint8_t *)m + total, foot, sizeof foot);
    total += sizeof foot;
    char path[PLAT_PATH_MAX];
    // A replay re-capture (rw_prov 2) writes under rw_dir/recap - the base capture's files stay intact.
    if (rw_prov == 2)
        snprintf(path, sizeof path, "%s/recap/meta.bin", rw_dir);
    else
        snprintf(path, sizeof path, "%s/meta.bin", rw_dir);
    if (!plat_file_write_atomic(path, m, total)) {
        rt_log("rewind: the capture meta write failed (%s)", path);
        rw_finish(RW_LABEL "Save incomplete. Check free space and permissions.");
    } else {
        rw_finish(RW_LABEL "Game saved.");
    }
    free(m);
}

// v27m.5: the arm-time thread records streamed to threads.bin (the rebirth-ready capture for the local
// replay); write = 0 frees the buffer without writing (a failed snapshot stream leaves no capture).
static int capture_threads_bin(int write) {
    if (!rw_threads) return 0;
    int written = 0;
    if (write) {
        char path[PLAT_PATH_MAX];
        // A replay re-capture (rw_prov 2) writes under rw_dir/recap - the base capture's files stay intact.
        if (rw_prov == 2)
            snprintf(path, sizeof path, "%s/recap/threads.bin", rw_dir);
        else
            snprintf(path, sizeof path, "%s/threads.bin", rw_dir);
        // P0: the integrity footer ('RWTR', CRC-32 of the records + the fiber section) rides after the
        // buffer - written from a temp so the kernel-built buffer stays its natural size.
        uint8_t *out = malloc(rw_threads_n + 16);
        if (out) {
            memcpy(out, rw_threads, rw_threads_n);
            uint64_t foot[2] = {RW_THREADS_FOOT_MAGIC, rt_crc32(rw_threads, rw_threads_n, 0)};
            memcpy(out + rw_threads_n, foot, sizeof foot);
        }
        if (out && plat_file_write_atomic(path, out, rw_threads_n + 16))
            written = 1;
        else
            rt_log("rewind: the thread capture write failed (%s)", path);
        free(out);
    }
    if (rw_threads_cap)   // plat_mem_alloc'd (mmap): free() would read a malloc header that is not there
                          // (the v27n.8 segfault - the fault address was the page-aligned buffer - 8)
        plat_mem_decommit((uintptr_t)rw_threads, rw_threads_cap);
    else
        free(rw_threads);
    rw_threads_cap = 0;
    rw_threads = NULL;
    rw_threads_n = 0;
    return written;
}

// The window's teardown closed it (host_cmd_aux). Returns 1 when the caller must return without dispatching the
// teardown: the rewind restored the arm-time memory and the Play host is already running again (the rerun).
// 0 means the caller dispatches the teardown normally - on a rerun's own close (the experiment's readout) and
// on every fail-open.
// v27n.6: the stale-state sanitize over the restored world, shared by the local rebirth and the Deck
// close. The capture freezes mid-animation state whose live form differs: the flow object's window slot
// (flow+0x10, dispatched by the real Play handler f_7002141b9c unless 0 - main_0211.c:5376) can hold
// stale non-code bytes (run 12's crash pc), and the animation-end wait event's counter ([0x70046d4248]
// -> [+0] = the holder, counter at holder+0x34, f_7000bf9884's wait via main_0075.c:939) can hold a
// mid-signal value the SDK's WaitLightEvent Breaks on unless it reads 0/1/2 (run 13; the Deck's own
// rerun died the same way - logs145). counter/force pick the event policy: the LOCAL rebirth passes
// (2, 1) - nobody can signal the event, every non-SET value becomes SET so the wait returns at once;
// the DECK close passes (0, 0) - the reborn threads deliver the real animation-end signal there, so
// only illegal values (> 2) become CLEAR (0) and legal states (0/1/2) are left to the live machinery.
// The flow slot is sanitized the same way in both: a stale non-module value is zeroed (the handler's
// designed skip), a real code pointer is left alone; the Deck's reborn threads usually re-initialized
// the flow between the restore and the rerun already (logs145 got past it unharmed).
// ---- the restored world's NVN objects (run 77): the null driver's own fields live INSIDE the
// guest-visible objects (cmd_t overlays the guest NVNcommandBuffer - cur @+8, end @+0x18, dev @+0x40,
// seg @+0x48 are the recording buffer this process mallocs), so a capture carries the CAPTURING
// process's host pointers. On the Deck they stay valid (the rerun is the same process, its heap never
// left); in a local replay they are foreign and every reborn touch faults: thread 0x5e drained the sdk
// wrapper's queue through the captured pair at cmd_t+0xa8 and wrote 0x7f6950021280 (FATAL), the
// presenter threads spun in the drain's retry with their cores held (the S_CORE starvation behind
// them). The pass walks the restored runs for the object magics and re-initializes ONLY what is
// foreign to THIS process - plat_mem_readable discriminates (a Deck pointer faults, every local or
// guest-span pointer reads). The Deck keeps everything; the guest-span fields (ctl, cmd_base, the
// callbacks) and the usage counters survive untouched - the image restored their data.
#define RW_CMD_MAGIC 0x42444d43u   // MAGIC('C','M','D','B'), nvn_api_cmd.c's CMD_MAGIC
static const RtLoaded *rw_mods[64];
static int rw_mods_n;
static int rw_foreign_ptr(uint64_t v) {
    return v > 0x10000ull && (v & 7) == 0 && !plat_mem_readable(v, 8);
}
static void rw_sanitize_cmd(uint64_t a, uint64_t *stat) {
    uint64_t ctl_size = *(const uint64_t *)(uintptr_t)(a + 0x58);
    uint64_t game_size = *(const uint64_t *)(uintptr_t)(a + 0x60);
    // The fingerprint of a live NVNcommandBuffer (nvn_obj.h's cmd_t): the Initialize state's inline
    // fast-path fields (~0/0), KiB-scale memories, and the game's own usage - the callback data IS the
    // object (all 6908 captured buffers match; a heap lookalike fails these and is left alone).
    if (ctl_size > 0x100000ull || game_size > 0x100000ull) return;
    if (*(const uint64_t *)(uintptr_t)(a + 0x20) != ~0ull || *(const uint64_t *)(uintptr_t)(a + 0x28) != 0) return;
    if (*(const uint64_t *)(uintptr_t)(a + 0x38) != a) return;
    uint64_t cb = *(const uint64_t *)(uintptr_t)(a + 0x30);
    if (cb) {
        int in_mod = 0;
        for (int i = 0; i < rw_mods_n && !in_mod; i++)
            in_mod = cb >= rw_mods[i]->base && cb < rw_mods[i]->base + rw_mods[i]->size;
        if (!in_mod) return;
    }
    int n = 0;
    if (rewind_nvn_fresh()) {
        // bar379, the user's direction: the GPU is NOT restored - it restarts.
        // Every command buffer's recording/submit surface goes to the fresh-boot
        // shape (nothing recorded, nothing mapped, nothing to drain); the world's
        // own render loop re-records and rendering resumes at the next frame.
        // The guest-private links (+0xb0/+0xb8) stay (run 82) - the game owns and
        // re-fills them; the capture restored their guest-side data.
        *(uint32_t *)(uintptr_t)(a + 4) = 0;
        *(uint64_t *)(uintptr_t)(a + 0x08) = 0;
        *(uint64_t *)(uintptr_t)(a + 0x18) = 0;
        *(uint64_t *)(uintptr_t)(a + 0x40) = 0;
        *(uint64_t *)(uintptr_t)(a + 0x48) = 0;
        *(uint64_t *)(uintptr_t)(a + 0x20) = ~0ull;
        *(uint64_t *)(uintptr_t)(a + 0x28) = 0;
        uint64_t curp = *(const uint64_t *)(uintptr_t)(a + 0xa8);
        if (curp && (curp & 7) == 0 && plat_mem_readable(curp, 16)) {
            *(uint64_t *)(uintptr_t)curp = 0;
            *(uint64_t *)(uintptr_t)(curp + 8) = 0;   // the drain exits with the pointer
        }
        if (*stat < 8)
            rt_log("rewind: nvn sanitize: cmd buffer %#llx: FRESH reset (the GPU restarts; recording, "
                   "submits and the drain are boot-state)",
                   (unsigned long long)a);
        (*stat)++;
        return;
    }
    uint64_t cur = *(const uint64_t *)(uintptr_t)(a + 0x08);
    if (rw_foreign_ptr(cur)) { *(uint64_t *)(uintptr_t)(a + 0x08) = 0; n++; }    // cur
    if (rw_foreign_ptr(*(const uint64_t *)(uintptr_t)(a + 0x18))) { *(uint64_t *)(uintptr_t)(a + 0x18) = 0; n++; }   // end
    if (rw_foreign_ptr(*(const uint64_t *)(uintptr_t)(a + 0x40))) { *(uint64_t *)(uintptr_t)(a + 0x40) = 0; n++; }   // dev
    if (rw_foreign_ptr(*(const uint64_t *)(uintptr_t)(a + 0x48))) { *(uint64_t *)(uintptr_t)(a + 0x48) = 0; n++; }   // seg
    if (!n) return;   // nothing foreign: the object is this process's own (the Deck's rerun) - untouched
    // recording @+4: a half-finished recording cannot resume - the fresh-boot value
    *(uint32_t *)(uintptr_t)(a + 4) = 0;
    // the inline fast-path fields: the fresh-boot values (the API path takes every call)
    *(uint64_t *)(uintptr_t)(a + 0x20) = ~0ull;
    *(uint64_t *)(uintptr_t)(a + 0x28) = 0;
    // the guest-private tail (+0xa0..+0xc0): foreign words only (run 82: wholesale zeroing destroyed
    // the guest call-list links at +0xb0/+0xb8 - CallCommands with a null handle). The drain cursor
    // OBJECT at [a+0xa8] holds the Deck-side {ptr, count} pair the sdk's drain loop walks - both go
    // together (a cleared pointer with a live count would store through NULL); its guest pointers stay.
    for (uint64_t o = 0xa0; o < 0xc0; o += 8) {
        if (!rw_foreign_ptr(*(const uint64_t *)(uintptr_t)(a + o))) continue;
        *(uint64_t *)(uintptr_t)(a + o) = 0;
        n++;
    }
    uint64_t curp = *(const uint64_t *)(uintptr_t)(a + 0xa8);
    if (curp && (curp & 7) == 0 && plat_mem_readable(curp, 16)) {
        if (rw_foreign_ptr(*(const uint64_t *)(uintptr_t)curp)) {
            *(uint64_t *)(uintptr_t)curp = 0;
            *(uint64_t *)(uintptr_t)(curp + 8) = 0;   // the count goes with it: the drain exits
            rt_log("rewind: nvn sanitize: cmd %#llx's drain cursor at %#llx held a foreign pointer - emptied",
                   (unsigned long long)a, (unsigned long long)curp);
        }
    }
    if (*stat < 8)
        rt_log("rewind: nvn sanitize: cmd buffer %#llx: %d foreign pointer(s) cleared, recording and "
               "inline state reset, the wrapper tail zeroed", (unsigned long long)a, n);
    (*stat)++;
}
static void rw_sanitize_run(uint64_t addr, uint64_t size, void *ctx) {
    uint64_t *stat = ctx;
    if (size < 0xc0) return;
    uint64_t end = addr + size;
    for (uint64_t a = addr; a + 0xc0 <= end; a += 4) {
        if (*(const uint32_t *)(uintptr_t)a != RW_CMD_MAGIC) continue;
        stat[1]++;   // the magic was seen
        int in_mod = 0;   // module code holds the magic as immediates; module data can be read-only
        for (int i = 0; i < rw_mods_n && !in_mod; i++)
            in_mod = a >= rw_mods[i]->base && a < rw_mods[i]->base + rw_mods[i]->size;
        if (in_mod) continue;
        stat[2]++;   // writable world memory
        rw_sanitize_cmd(a, stat);
    }
}
static void rw_sanitize_nvn(void) {
    uint64_t stat[3] = {0, 0, 0};
    rw_mods_n = 0;
    for (int i = 0; i < ldr_count() && rw_mods_n < 64; i++) rw_mods[rw_mods_n++] = ldr_module(i);
    int runs = mem_rewind_runs(rw_sanitize_run, stat);
    rt_log("rewind: nvn sanitize: %d run(s) scanned, %llu magic hit(s), %llu in world memory, %llu command buffer(s) reconciled",
           runs, (unsigned long long)stat[1], (unsigned long long)stat[2], (unsigned long long)stat[0]);
}

static void rewind_sanitize(uint64_t flow, uint32_t counter, int force) {
    if (flow && plat_mem_readable(flow + 0x10, 8)) {
        uint64_t val = *(const uint64_t *)(uintptr_t)(flow + 0x10);
        int code = 0;
        if (val && !(val & 7))
            for (int i = 0; i < ldr_count(); i++) {
                const RtLoaded *mo = ldr_module(i);
                if (val >= mo->base && val < mo->base + mo->size) {
                    code = 1;
                    break;
                }
            }
        if (val && !code) {
            *(uint64_t *)(uintptr_t)(flow + 0x10) = 0;
            rt_log("rewind: sanitize: the flow %#llx window slot held %#llx (stale, not code) - zeroed",
                   (unsigned long long)flow, (unsigned long long)val);
        }
    }
    uint64_t evreg = 0x70046d4248ull;   // absolute, as the lift reads it (main sits at the fixed base
                                        // 0x7000000000 - every generated lift hardcodes 0x700xxxxxxx)
    if (plat_mem_readable(evreg, 8)) {
        uint64_t p0 = *(const uint64_t *)(uintptr_t)evreg;
        if (p0 && plat_mem_readable(p0, 8)) {
            uint64_t holder = *(const uint64_t *)(uintptr_t)p0;
            if (holder && plat_mem_readable(holder + 0x34, 4)) {
                uint32_t v = *(const uint32_t *)(uintptr_t)(holder + 0x34);
                if ((force && v != counter) || (!force && v > 2)) {
                    *(uint32_t *)(uintptr_t)(holder + 0x34) = counter;
                    rt_log("rewind: sanitize: the wait event %#llx counter held %u - set %u",
                           (unsigned long long)(holder + 0x30), v, counter);
                }
            }
        }
    }
}

// P1: the captured lock state after the identity-chain fix. With the captured +0x1f8 chains preserved
// (the born-TLR placement note), the reborn threads carry their captured handles, so the captured lock
// state is MEANINGFUL: a mutex whose owner names a reborn thread reads "locked by that thread" (its own
// captured continuation unlocks it on resume), an unlocked mutex (owner 0) re-acquires cleanly. The
// default is therefore LOG-ONLY: report what the restore brought in, write nothing. TOTK_REWIND_UNLOCK=
// <addrs> opts into zeroing (a capture that froze a thread mid-critical-section needs it - the holder's
// continuation resumes INSIDE the section, but a thread whose Lock was still pending would stall
// forever), 'off' skips entirely.
static void rewind_unlock_locks(void) {
    for (int i = 0; i < rw_unlock_n; i++) {
        uint64_t a = rw_unlock_addrs[i];
        uint64_t cap = 0;
        int have_cap = mem_rewind_captured(a, &cap);
        if (!plat_mem_readable(a, 8)) {
            rt_log("rewind: lock state: %#llx is not readable - skipped (capture %s)", (unsigned long long)a,
                   have_cap ? "covered" : "uncovered");
            continue;
        }
        uint64_t old = *(uint64_t *)(uintptr_t)a;
        if (rw_unlock_log_only) {
            rt_log("rewind: lock state: %#llx world %#llx%s capture %s%#llx (log-only: the captured "
                   "identity chain is coherent)",
                   (unsigned long long)a, (unsigned long long)old, old ? "" : " (zero)",
                   have_cap ? "" : "uncovered ", (unsigned long long)cap);
            continue;
        }
        *(uint64_t *)(uintptr_t)a = 0;
        rt_log("rewind: lock state reset: %#llx world %#llx%s capture %s%#llx (zeroed: TOTK_REWIND_UNLOCK)",
               (unsigned long long)a, (unsigned long long)old, old ? "" : " (zero)",
               have_cap ? "" : "uncovered ", (unsigned long long)cap);
    }
}

// P1 diagnostic: at the rerun's SDK Break, the reborn world's and the capture's words across the dtor
// registry's head - which lock word is nonzero AT THE ABORT, and whether the restore brought the capture's
// bytes in at all. Once per run; svc.c's Break case calls it on the continue path.
// The abort's message instrument: a pointer-looking word that reads as printable ASCII is the sdk
// assert family's own text (the fmt strings nn::diag::detail::VAbortImpl carries in its frame) -
// print it inline so the run log NAMES the abort instead of counting it. Guarded reads only (the
// break dump runs on the aborting guest thread, no fault guard of its own).
static void break_dump_string(uint64_t a) {
    if (!a || a < 0x10000 || !plat_mem_readable(a, 8)) return;
    char buf[128];
    unsigned n = 0;
    for (; n < sizeof buf - 4; n++) {
        if (!plat_mem_readable(a + n, 1)) break;
        uint8_t ch = *(const uint8_t *)(uintptr_t)(a + n);
        if (!ch) break;
        if (ch < 0x20 || ch > 0x7e) return;   // not a C string: silent
        buf[n] = (char)ch;
    }
    if (n < 4) return;
    if (n == sizeof buf - 4) { buf[n++] = '.'; buf[n++] = '.'; buf[n++] = '.'; }   // the cap: it continues
    buf[n] = 0;
    rt_log("rewind: break dump: string %#llx \"%s\"", (unsigned long long)a, buf);
}

void rewind_break_lock_dump(const Cpu *c) {
    static int said;
    if (!rw_on || said) return;
    said = 1;
    for (uint64_t a = 0x7005d785e8ull; a < 0x7005d78628ull; a += 8) {
        uint64_t cap = 0;
        int have_cap = mem_rewind_captured(a, &cap);
        if (!plat_mem_readable(a, 8)) {
            rt_log("rewind: break lock dump: %#llx world unreadable (capture %s)", (unsigned long long)a,
                   have_cap ? "covered" : "uncovered");
            continue;
        }
        uint64_t w = *(uint64_t *)(uintptr_t)a;
        rt_log("rewind: break lock dump: %#llx world %#llx%s capture %s%#llx", (unsigned long long)a,
               (unsigned long long)w, w ? "" : " (zero)", have_cap ? "" : "uncovered ",
               (unsigned long long)cap);
    }
    // The assert's own words: the sdk mutex is 32-bit halves (count, owner) inside the registry struct -
    // the 8-byte dump above can hide the owner dword. 4-byte granularity over the lock region:
    for (uint64_t a = 0x7005d78600ull; a < 0x7005d78628ull; a += 4) {
        if (!plat_mem_readable(a, 4)) continue;
        rt_log("rewind: break lock dump: dword %#llx = %08x", (unsigned long long)a,
               *(const uint32_t *)(uintptr_t)a);
    }
    // The breaking thread's identity: the local kernel id vs the rebirth record's captured id - the
    // assert compares the thread id the sdk computes with the owner id stored in the mutex.
    void *self = kern_rewind_self();
    uint64_t rec_id = 0;
    const char *rec_note = "(no record) ";
    for (int i = 0; i < rw_recs_n; i++)
        if (rw_recs[i].t == self) {
            rec_id = rw_recs[i].rec->id;
            rec_note = "";
            break;
        }
    rt_log("rewind: break dump: the breaking thread: local id %#llx, its rebirth record's captured id %s%#llx",
           (unsigned long long)kern_rewind_thread_id(self), rec_note, (unsigned long long)rec_id);
    if (!c) return;
    // The abort frame's own words: the fmt pointer and the varargs (current-thread-id, mutex owner) sit
    // in the stack around sp; pointer-looking words are decoded.
    char d[64];
    rt_log("rewind: break dump: pc %s sp %llx", ldr_describe(c->pc, d, sizeof d),
           (unsigned long long)c->sp);
    rt_log("rewind: break dump: x0 %#llx x1 %#llx x2 %#llx x3 %#llx", (unsigned long long)c->x[0],
           (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    // The message instrument: the abort's own args (file/func/fmt pointers) print as text when they
    // name readable strings - the sdk assert family gets its name in the log.
    break_dump_string(c->x[0]);
    break_dump_string(c->x[1]);
    break_dump_string(c->x[2]);
    break_dump_string(c->x[3]);
    rt_log("rewind: break dump: x19 %#llx x20 %#llx x21 %#llx x22 %#llx", (unsigned long long)c->x[19],
           (unsigned long long)c->x[20], (unsigned long long)c->x[21], (unsigned long long)c->x[22]);
    // The VAbortImpl register contract (run298's dump): x21 = the assert's FILE path, x22 = the
    // MESSAGE/expression, x19/x20 carry stack or zero - name each when it reads as text (the trinity
    // assert family "C:/jenkins/.../trinity_titan/lib/gfl..." got its file named this way).
    break_dump_string(c->x[19]);
    break_dump_string(c->x[20]);
    break_dump_string(c->x[21]);
    break_dump_string(c->x[22]);
    for (int64_t off = -0x40; off < 0x140; off += 8) {
        uint64_t a = c->sp + (uint64_t)off;
        if (!plat_mem_readable(a, 8)) continue;
        uint64_t w = *(const uint64_t *)(uintptr_t)a;
        rt_log("rewind: break dump: stack sp%+lld = %#llx %s", (long long)off, (unsigned long long)w,
               ldr_describe(w, d, sizeof d));
        if (w >= 0x10000 && !(w >> 47))   // pointer-looking: the string pass names its text
            break_dump_string(w);
    }
    // The assert's two %08x words (the current thread id, the mutex owner) are 32-bit varargs - the
    // qword dump can hide them in halves. The window above the return address, at dword granularity:
    for (uint64_t a = c->sp + 0xf8; a < c->sp + 0x140; a += 4) {
        if (!plat_mem_readable(a, 4)) continue;
        rt_log("rewind: break dump: dword sp%+lld = %08x", (long long)(a - c->sp),
               *(const uint32_t *)(uintptr_t)a);
    }
    // The TryLock decode (sdk f_7005376120, tools/ldr_disasm.py): the assert's two %08x words are (a)
    // the current-thread-id global at 0x7005d712f0 (ldr w10 before the CAS; cbz w10 -> assert fires
    // IMMEDIATELY when it is 0 - a born thread that never set the global asserts regardless of the lock)
    // and (b) the Lock word's owner dword at [Lock+4] (the compare after the CAS). The Lock word sits at
    // TryLock_sp+0x60 = its frame's FP + 0x10 (prologue stp x29,x30,[sp,#-0x10]! / sub sp,#0x50); the
    // FP chain names TryLock's frame by its return into the walker, sdk+0x40d368.
    if (plat_mem_readable(0x7005d712f0ull, 4))
        rt_log("rewind: break dump: the sdk current-thread-id global (0x7005d712f0): %08x",
               *(const uint32_t *)(uintptr_t)0x7005d712f0ull);
    else
        rt_log("rewind: break dump: the sdk current-thread-id global (0x7005d712f0): unreadable");
    uint64_t fp = c->x[29];
    for (int i = 0; fp && i < 14; i++) {
        if (!plat_mem_readable(fp, 16)) break;
        uint64_t next = *(const uint64_t *)(uintptr_t)fp;
        uint64_t ret = *(const uint64_t *)(uintptr_t)(fp + 8);
        char d2[64];
        rt_log("rewind: break dump: fp %#llx -> %#llx, ret %s", (unsigned long long)fp,
               (unsigned long long)next, ldr_describe(ret, d2, sizeof d2));
        if (ret == 0x700540d368ull && plat_mem_readable(fp + 0x10, 8)) {
            uint64_t lock = *(const uint64_t *)(uintptr_t)(fp + 0x10);
            rt_log("rewind: break dump: THE LOCK at fp+0x10 (TryLock's state word): count %08x owner %08x "
                   "- the assert's two words",
                   (uint32_t)lock, (uint32_t)(lock >> 32));
        }
        if (!next || next == fp) break;
        fp = next;
    }
    // The generated sdk C (f_7005376134 + its trampoline f_70055c9ec0): the abort fires when the
    // IsLockedByCurrentThreadEv call through the import slot 0x7005ce0d10 returns TRUE. sdk's own
    // implementation (f_7005380284) compares the mutex owner dword against the id at the thread's TLS
    // chain (tpidrro +0x1f8 -> OsThread +0x1b0); MAIN's binding 0x70006987d0 is an empty return that
    // leaves x0 = the mutex pointer - which reads as "locked". Both readings at abort time separate
    // the candidates.
    {
        uint64_t slot = 0;
        if (plat_mem_readable(0x7005ce0d10ull, 8)) slot = *(const uint64_t *)(uintptr_t)0x7005ce0d10ull;
        char d3[64];
        rt_log("rewind: break dump: the TryLock slot 0x7005ce0d10: %#llx %s", (unsigned long long)slot,
               ldr_describe(slot, d3, sizeof d3));
        uint64_t ost = 0;
        if (c->tpidrro && plat_mem_readable(c->tpidrro + 0x1f8, 8))
            ost = *(const uint64_t *)(uintptr_t)(c->tpidrro + 0x1f8);
        if (ost && plat_mem_readable(ost + 0x1b0, 4))
            rt_log("rewind: break dump: the breaking thread's OsThread* %#llx, its id %08x",
                   (unsigned long long)ost, *(const uint32_t *)(uintptr_t)(ost + 0x1b0));
        else
            rt_log("rewind: break dump: the breaking thread's OsThread* %#llx (the id at +0x1b0 unreadable)",
                   (unsigned long long)ost);
        // The abort's message pointer rides the callee-saved x21 (x0 is clobbered deeper in the abort
        // chain); the string settles which assert fired.
        if (c->x[21] && plat_mem_readable(c->x[21], 96)) {
            char msg[97];
            const uint8_t *p = (const uint8_t *)(uintptr_t)c->x[21];
            unsigned n = 0;
            while (n < 96 && p[n] >= 0x20 && p[n] < 0x7f) n++;
            if (n >= 4) {
                memcpy(msg, p, n);
                msg[n] = 0;
                rt_log("rewind: break dump: the abort message: %s", msg);
            }
        }
    }
}

// P1: the two addresses whose values discriminate the rerun's Break (the TryLock import slot + the sdk
// current-thread-id global), probed world-vs-capture before and after the restore - the change point
// pins when a rebind could happen.
static void rw_p1_probe(const char *when) {
    static const struct { uint64_t addr; const char *name; } probes[] = {
        {0x7005ce0d10ull, "the sdk import slot 0x7005ce0d10"},
        {0x7005d712f0ull, "the sdk current-thread-id global"},
    };
    for (unsigned i = 0; i < sizeof probes / sizeof probes[0]; i++) {
        uint64_t w = 0, cap = 0;
        if (plat_mem_readable(probes[i].addr, 8)) w = *(uint64_t *)(uintptr_t)probes[i].addr;
        int have = mem_rewind_captured(probes[i].addr, &cap);
        rt_log("rewind: replay: %s: %s: world %#llx, capture %s%#llx", when, probes[i].name,
               (unsigned long long)w, have ? "" : "uncovered ", (unsigned long long)cap);
    }
}

int rewind_close(Cpu *c, uint64_t flow) {
    (void)flow;
    if (!rw_on) return 0;
    if (rw_cap_ok) {   // v27n/v27m.5: the meta follows when the window's input recording is complete; the base
        if (__atomic_load_n(&rw_recording, __ATOMIC_RELAXED)) {   // teardown dispatches normally
            capture_meta();
            __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
            rt_log("rewind: capture %s complete (%u input polls)%s", rw_dir, rw_input_n,
                   rw_capture || rw_f5_window ? " - the teardown runs normally" : " - the rewind follows");
        }
        if (rw_capture || rw_f5_window) {
            rw_f5_window = 0;   // the F5 savestate's window ran its course; the files are complete
            return 0;
        }
    }
    if (__atomic_load_n(&rw_rerun, __ATOMIC_RELAXED)) {
        __atomic_store_n(&rw_replaying, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_rerun, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pair_owned, 0, __ATOMIC_RELAXED);   // the rerun's own pair runs free from here
        if (rw_replay_dir[0]) {   // v27n.2 local replay: log and stop; with the full rebirth the reborn
                                  // world keeps running on its own threads, the readout is the point
            rt_log("rewind: the rerun window closed after %llu ms - the readout (the reborn world keeps "
                   "running)",
                   (unsigned long long)((plat_now_ns() - rw_rerun_ns) / 1000000ull));
            vk_tex_watch_report();
            return 0;
        }
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rt_log("rewind: rerun window closed after %llu ms (variant %u) - the base teardown follows",
               (unsigned long long)((plat_now_ns() - rw_rerun_ns) / 1000000ull), rw_variant);
        return 0;
    }
    if (!__atomic_load_n(&rw_pending, __ATOMIC_RELAXED)) return 0;
    // The teardown lands on whatever guest thread runs exec b (logs137: never the Play's executor). This
    // thread drives the rewind now: as the controller the park pass skips it while it parks everyone else.
    // The teardown pair is owned from here on: the residue member - still queued when this one triggered the
    // rewind, and it rides this very thread's base chain (logs139) - is swallowed instead of closing the
    // rerun's window or running its body mid-rewind (rewind_swallow, host_cmd_aux).
    __atomic_store_n(&rw_driving, 1, __ATOMIC_RELAXED);
    kern_rewind_set_controller(kern_rewind_self());
    kern_rewind_phase(3);
    kern_rewind_park_request(rw_roster, rw_ids, rw_roster_n);
    int settled = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, rw_ms);
    if (kern_rewind_roster_check(rw_roster, rw_ids, rw_roster_n)) {
        __atomic_store_n(&rw_driving, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&rw_stats.fail_opens, 1, __ATOMIC_RELAXED);
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rt_log("rewind: fail open - the thread roster changed inside the window");
        return 0;
    }
    uint64_t runs = 0, bytes = 0;
    if (!mem_rewind_restore(&runs, &bytes)) {
        __atomic_store_n(&rw_driving, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rt_log("rewind: fail open - the restore failed");
        return 0;
    }
    rewind_unlock_locks();   // P1: the captured lock state cannot survive the rebirth
    mem_rewind_release();   // v27m.6: the runs are back in guest memory - the ~2.6 GiB buffer is decommitted
                            // (logs144: the Deck OOM'd mid-rerun with the buffer still resident).
                            // TOTK_REWIND_EVIDENCE keeps it committed for the fault reporter's
                            // world-vs-capture comparison - a diagnostic-run knob, not a default.
    // v27n.6: the Deck rerun starts from the same restored arm-time state - sanitize its stale surfaces
    // too (logs145's Deck Break was the same mid-signal event counter). CLEAR (0), legal states kept:
    // the reborn threads run the animation and deliver the real animation-end signal - faking SET would
    // close the window before the animation ran (no readout).
    rewind_sanitize(flow, 0, 0);
    __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_driving, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_rerun, 1, __ATOMIC_RELAXED);
    rw_rerun_ns = plat_now_ns();   // before the ownership flag: a racing aux call reads the bound against it
    __atomic_store_n(&rw_pair_owned, 1, __ATOMIC_RELAXED);   // the base pair's residue member is swallowed
    rw_input_at = 0;
    __atomic_store_n(&rw_live_input, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_replaying, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_rewound, 1, __ATOMIC_RELAXED);   // the LOD clamps stand down (rewind_rewound)
    // v27m.4: the threads are rewound too. Every roster thread's live context becomes its arm-time
    // checkpoint state before the release, so each resumes its arm-time continuation over the arm-time
    // world and its intact arm-time stack frames (a released close-time continuation walked the restored
    // world with close-time registers: logs142). The executor is NOT reborn (v27m.6, logs144): its Play
    // stash's pc is a call site mid-function and the dispatcher rejects non-function-start pcs - it keeps
    // its close-time checkpoint Cpu (a valid function start) and resumes its walker over the restored
    // world, pulling the rerun's closing teardown from the queue.
    int reborn = kern_rewind_restore_cpus(rw_roster, rw_ids, rw_roster_n, kern_rewind_self(), rw_cpus, rw_curs);
    rt_log("rewind: %d thread contexts restored to their arm-time state (the executor resumes its own "
           "close-time walker)",
           reborn);
    kern_rewind_phase(4);   // even: the threads resume - the rerun's animation needs them. The residue member
                            // is handled by the swallow, not by parking everyone: logs139 showed it rides
                            // the close thread's own base chain, which no park can stop.
    __atomic_add_fetch(&rw_stats.rewinds, 1, __ATOMIC_RELAXED);
    rt_log("rewind: memory rewound (%llu runs, %.1f MiB, threads settled %s), the window re-runs on the "
           "teardown thread (variant %u)",
           (unsigned long long)runs, (double)bytes / (1024.0 * 1024.0), settled ? "yes" : "NO", rw_variant);
    // The close thread re-runs the window itself: the Play host is dispatched with the arm-time argument
    // state (the stash), but on this thread's own stack and TLS - the stash's sp/tpidr point into the
    // executor's arm-time frames, which its close-time execution has long overwritten. x30 = RT_RET_HOST
    // (the host-call pattern): the rerun's guest return is the C return of rt_dispatch, so the base chain's
    // continuation below is exact, and the base teardown batch stays skipped (return 1).
    Cpu base = *c;
    *c = rw_stash;
    c->sp = base.sp;
    c->tpidr = base.tpidr;
    c->tpidrro = base.tpidrro;
    c->excl_addr = base.excl_addr;
    c->excl_val = base.excl_val;
    c->excl_val_hi = base.excl_val_hi;
    c->thread = base.thread;
    c->x[29] = base.x[29];   // stack walkers must see this thread's own frame chain
    c->x[30] = RT_RET_HOST;
    c->pc = rw_play_host;    // the rerun's window opens over the restored memory
    rt_fpcr_sync(c);
    rt_dispatch(c);          // the whole rerun runs and unwinds inside this call
    *c = base;               // the base chain continues from its state at the aux call
    rt_fpcr_sync(c);
    return 1;
}

// The watchdog closed the window instead of the teardown: a pending rewind has no trigger anymore, and a rerun
// window ends here (variant 3 never sees a teardown).
void rewind_watchdog_closed(void) {
    if (!rw_on) return;
    if (__atomic_load_n(&rw_rerun, __ATOMIC_RELAXED)) {
        if (rw_replay_dir[0]) {   // v27n.2 local replay: log and stop (the reborn world keeps running).
                                  // rw_replaying STAYS set: the fault-continue and the codec gates keep
                                  // covering the post-close world and its presents count (run 78's
                                  // post-close Enter(0x5d) fatal died because the close cleared it).
            __atomic_store_n(&rw_rerun, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&rw_pair_owned, 0, __ATOMIC_RELAXED);
            rt_log("rewind: the rerun window closed by the watchdog after %llu ms - the readout (the reborn "
                   "world keeps running)", (unsigned long long)((plat_now_ns() - rw_rerun_ns) / 1000000ull));
            if (!__atomic_load_n(&rw_replay_presents, __ATOMIC_RELAXED))
                menu_toast(RW_LABEL "Waiting for the first restored frame.");
            vk_tex_watch_report();
            return;
        }
        __atomic_store_n(&rw_replaying, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_rerun, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pair_owned, 0, __ATOMIC_RELAXED);
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rt_log("rewind: rerun window closed by the watchdog after %llu ms (variant %u) - the game continues on "
               "the rewound state", (unsigned long long)((plat_now_ns() - rw_rerun_ns) / 1000000ull),
               rw_variant);
        return;
    }
    if (__atomic_load_n(&rw_pending, __ATOMIC_RELAXED)) {
        __atomic_store_n(&rw_pending, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&rw_stats.drops, 1, __ATOMIC_RELAXED);
        rt_log("rewind: pending rewind dropped - the window closed by the watchdog (no animation teardown)");
    }
}

// Manual frame-boundary saves resume with live controls. Only scripted
// animation replays consume the recorded stream and suppress later input.
void rewind_input_hook(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    if (!rw_on) return;
    if (__atomic_load_n(&rw_replaying, __ATOMIC_RELAXED)) {
        if (__atomic_load_n(&rw_live_input, __ATOMIC_RELAXED)) return;
        if (rw_input_at < rw_input_n) {
            const RwInput *e = &rw_input[rw_input_at++];
            *buttons = e->buttons;
            *lx = e->lx;
            *ly = e->ly;
            *rx = e->rx;
            *ry = e->ry;
        } else {
            *buttons = 0;
            *lx = *ly = *rx = *ry = 0;
        }
        return;
    }
    if (__atomic_load_n(&rw_recording, __ATOMIC_RELAXED) && rw_input_n < INPUT_MAX) {
        RwInput *e = &rw_input[rw_input_n++];
        e->buttons = *buttons;
        e->lx = *lx;
        e->ly = *ly;
        e->rx = *rx;
        e->ry = *ry;
    }
}

// ---- v27n local replay (--rewind-replay <dir>): the game boots FULLY first (the captured world references
// kernel state only a real boot creates - the old boot bypass ran on zeroed TLS and an empty kernel and died at
// the first uninitialized host dispatch), and at present N (TOTK_REPLAY_AT, default 600) the present hook
// restores the captured snapshot over the live world and dispatches the captured CameraAnimation/Play as a
// nested call. The Play opens the storm window over the restored world, the game loop keeps running (the
// animation evaluates per frame), and the window's own teardown delivers the readout: does the whole-tier-table
// destruction fire again over the restored memory, and how many TextureFinalize calls does it make.
int rewind_replay_active(void) {
    if (!rw_replay_checked) {
        rw_replay_checked = 1;
        const char *d = getenv("TOTK_REWIND_REPLAY");
        if (rw_on && d && *d) {
            snprintf(rw_replay_dir, sizeof rw_replay_dir, "%s", d);
            rt_log("rewind: replay: active (TOTK_REWIND_REPLAY=%s, restore at present %llu)", rw_replay_dir,
                   (unsigned long long)rw_replay_at);
        }
    }
    return rw_replay_dir[0];
}

// TOTK_REWIND_FAULT_CONTINUE: the crash handler may skip a guest fault instead of ending the run - only
// while a rerun window is active (the reborn world's crashes are the ones being survived; a normal boot's
// fault is still a real bug and still dies).
int rewind_fault_skip_active(void) {
    return rw_fault_cont && __atomic_load_n(&rw_replaying, __ATOMIC_RELAXED);
}

// The savestate hotkeys (F5 saves, F7 loads), from the window's key events. F5 arms the capture machinery -
// it fires at the next CameraAnimation/Play (the safe point every arm uses) and writes the three files to
// TOTK_REWIND_DIR without rewinding. F7 loads TOTK_REWIND_DIR at the next present: the replay path's
// park/restore/rebirth runs mid-run, replacing the live world with the captured one (the once-gate resets
// first; a replay already running refuses).
int rewind_hotkey(int key) {
    if (!rw_on || (key != 5 && key != 7)) return 0;
    if (!slot_ready()) {
        menu_toast(RW_LABEL "Invalid save folder.");
        return 1;
    }
    if (key == 5) {
        if (rewind_rerun()) {   // mid-window only: post-close the reborn world may be captured (the V4 recapture)
            rt_log("rewind: F5 refused - a rerun is running");
            menu_toast(RW_LABEL "Wait for replay to finish before saving.");
            return 1;
        }
        if (rw_f5_late) __atomic_store_n(&rw_f5_late_left, (uint64_t)rw_f5_late, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_f5_pending, 1, __ATOMIC_RELAXED);   // the flag AFTER the hold: it never outruns the counter
        rt_log("rewind: F5 - the capture arms at the next frame boundary (%s)", rw_dir);
        menu_toast(RW_LABEL "Save queued for next frame.");
        return 1;
    }
    if (rewind_rerun()) {   // mid-window only: post-close the machinery is free for the next F7
        rt_log("rewind: F7 refused - a rerun is running");
        menu_toast(RW_LABEL "Wait for replay to finish before loading.");
        return 1;
    }
    // The user's logs162 lesson (their F7 landed mid-battle-entry): refuse what the press can see.
    // A capture still arming (F5 just pressed, the snapshot mid-flight - rw_f5_window is the manual
    // arm's window, the snapshot takes seconds), no capture on disk, or an open camera-animation
    // window (fight starts and dialogs open exactly that window) all make the next present an unsafe
    // restore point - refuse like F5 does, with the toast naming the reason.
    if (__atomic_load_n(&rw_f5_pending, __ATOMIC_RELAXED) || rw_f5_window ||
        __atomic_load_n(&rw_pending, __ATOMIC_RELAXED) ||
        __atomic_load_n(&rw_recording, __ATOMIC_RELAXED)) {
        rt_log("rewind: F7 refused - a capture is still in flight");
        menu_toast(RW_LABEL "Wait for saving to finish.");
        return 1;
    }
    char ref_path[PLAT_PATH_MAX];
    snprintf(ref_path, sizeof ref_path, "%s/meta.bin", rw_replay_dir[0] ? rw_replay_dir : rw_dir);
    if (!plat_file_exists(ref_path)) {
        rt_log("rewind: F7 refused - no capture in %s", ref_path);
        menu_toast(RW_LABEL "No save found in this slot.");
        return 1;
    }
    if (cmd_storm_guard_peek()) {
        rt_log("rewind: F7 refused - a camera-animation window is open (an event entry is running)");
        menu_toast(RW_LABEL "Try loading after the event ends.");
        return 1;
    }
    if (!rw_replay_dir[0]) snprintf(rw_replay_dir, sizeof rw_replay_dir, "%s", rw_dir);
    rw_replay_at = 0;   // mid-run: the very next present restores
    __atomic_store_n(&rw_replay_fired, 0, __ATOMIC_RELAXED);
    rt_log("rewind: F7 - the world at the next present becomes the capture in %s", rw_replay_dir);
    menu_toast(RW_LABEL "Load queued for next frame.");
    return 1;
}

// v27n.7: re-capture the running world with the Deck's own arm machinery (the chained-capture pivot:
// load, run, re-capture, re-load). The caller owns the phase/controller state: in replay mode the hold
// continues (rw_replay_dir[0] set -> phase stays 3); a non-replay caller releases after the capture.
// The reborn main is mid-dispatch at the n==1 call site, so the arm must NOT park self there: as the
// controller the park pass skips it, and save_cpus skips it too. When the caller passes the rebirth
// state (the force path - the span is still pristine at the restore moment), the recap's threads.bin
// keeps every record but patches the caller's own (its live Cpu is a host-call boundary here, mid-hook):
// the record carries the captured Play re-entry instead, so the next run's dispatcher accepts it.
static void rewind_recapture(const Cpu *reborn, const RwThreadRec *base_main) {
    if (!slot_ready()) return;
    rw_prov = 2;   // this capture's meta is tagged as a replay re-capture
    rw_roster_n = kern_rewind_roster(rw_roster, rw_ids, ROSTER_MAX);
    kern_rewind_set_controller(kern_rewind_self());
    kern_rewind_phase(3);
    kern_rewind_park_request(rw_roster, rw_ids, rw_roster_n);
    int settled2 = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, rw_ms);
    uint64_t runs2 = 0, bytes2 = 0;
    uint64_t dig2;
    rewind_probe_before(&dig2);   // P0: the parked world must not move under the snapshot
    if (mem_rewind_snapshot(&runs2, &bytes2)) {
        if (rewind_probe_after(dig2, "the recap is skipped - the run continues (held)")) {
            mem_rewind_drop();   // a torn capture is never consumed; the buffer goes back
            mem_rewind_release();
        } else {
        for (int i = 0; i < rw_roster_n; i++)
            if (rw_roster[i] == kern_rewind_self()) rw_exec_idx = i;
        kern_rewind_save_cpus(rw_roster, rw_ids, rw_roster_n, kern_rewind_self(), rw_cpus, rw_curs);
        uint64_t tn2 = kern_rewind_capture_threads(rw_roster, rw_ids, rw_roster_n, NULL, 0);
        if (tn2 && (rw_threads = plat_mem_alloc(tn2)) != NULL) {
            rw_threads_cap = tn2;
            rw_threads_n = kern_rewind_capture_threads(rw_roster, rw_ids, rw_roster_n, rw_threads, tn2);
            if (!rw_threads_n) {
                plat_mem_decommit((uintptr_t)rw_threads, tn2);
                rw_threads = NULL;
                rw_threads_n = 0;
                rw_threads_cap = 0;
            }
        }
        if (reborn && base_main && rw_threads) {   // the caller's own record is a host-call boundary here
                                                    // (mid-hook): the rebuild patches it with the rebirth
                                                    // state and keeps every other record verbatim - the
                                                    // recap stays rebirth-ready for the whole roster. The
                                                    // caller's record is the one with its id.
            RwThreadsHead *oh = (RwThreadsHead *)rw_threads;
            RwThreadRec *o = (RwThreadRec *)(rw_threads + sizeof *oh);
            int om_found = 0;
            uint64_t tn3 = sizeof(RwThreadsHead);
            for (uint64_t i = 0; i < oh->count; i++) {
                if (o->id == base_main->id) om_found = 1;
                tn3 += sizeof(RwThreadRec) + o->cpu_bytes + o->tls_bytes + o->tlr_bytes +
                       (o->id == base_main->id ? base_main->stack_bytes : o->stack_bytes);
                o = (RwThreadRec *)((uint8_t *)o + sizeof *o + o->cpu_bytes + o->tls_bytes + o->tlr_bytes +
                                    o->stack_bytes);
            }
            uint64_t rec_end = (uint64_t)((uint8_t *)o - (uint8_t *)rw_threads);   // the fiber section rides the tail
            if (rw_threads_n > rec_end) tn3 += rw_threads_n - rec_end;
            uint8_t *nb = om_found ? plat_mem_alloc(tn3) : NULL;
            if (nb) {
                RwThreadsHead *nh = (RwThreadsHead *)nb;
                nh->magic = RW_THREADS_MAGIC;
                nh->count = oh->count;
                uint8_t *w = nb + sizeof *nh;
                o = (RwThreadRec *)(rw_threads + sizeof *oh);
                for (uint64_t i = 0; i < oh->count; i++) {
                    RwThreadRec *nm = (RwThreadRec *)w;
                    const uint8_t *ob = (const uint8_t *)(o + 1);
                    const uint8_t *ospan = ob + o->cpu_bytes + o->tls_bytes + o->tlr_bytes;
                    uint64_t sb = o->stack_bytes;
                    int mine = o->id == base_main->id;
                    *nm = *o;
                    if (mine) {
                        nm->sp = reborn->sp;
                        nm->stack_top = base_main->stack_top;
                        nm->stack_bytes = base_main->stack_bytes;
                        sb = base_main->stack_bytes;
                        ospan = (const uint8_t *)(uintptr_t)(base_main->stack_top - base_main->stack_bytes);
                    }
                    w += sizeof *nm;
                    memcpy(w, mine ? (const uint8_t *)reborn : ob, o->cpu_bytes);
                    w += o->cpu_bytes;
                    memcpy(w, ob + o->cpu_bytes, o->tls_bytes + o->tlr_bytes);
                    w += o->tls_bytes + o->tlr_bytes;
                    memcpy(w, ospan, sb);
                    w += sb;
                    o = (RwThreadRec *)((uint8_t *)o + sizeof *o + o->cpu_bytes + o->tls_bytes +
                                        o->tlr_bytes + o->stack_bytes);
                }
                if (rw_threads_n > rec_end) {   // the fiber section rides along untouched
                    memcpy(w, rw_threads + rec_end, rw_threads_n - rec_end);
                    w += rw_threads_n - rec_end;
                }
                plat_mem_decommit((uintptr_t)rw_threads, tn2);
                rw_threads = nb;
                rw_threads_n = tn3;
                rw_threads_cap = tn3;
            } else {
                rt_log("rewind: replay: the recap's main-record patch failed - the raw records are written");
            }
        }
        plat_file_mkdir_p(rw_dir);
        char p2[PLAT_PATH_MAX];
        snprintf(p2, sizeof p2, "%s/recap", rw_dir);   // the recap subdirectory: never overwrite the
        plat_file_mkdir_p(p2);                         // base capture (the v27n.8 bug: mkdir_p ran on
                                                       // the FILE path, creating snapshot.bin as a
                                                       // directory, the stream failed silently)
        snprintf(p2, sizeof p2, "%s/recap/snapshot.bin", rw_dir);
        int ok2 = mem_rewind_stream(p2);
        if (ok2 && rw_threads) {
            snprintf(p2, sizeof p2, "%s/recap/threads.bin", rw_dir);
            ok2 = capture_threads_bin(1);
        }
        if (ok2) rw_cap_ok = 1;
        if (ok2) {   // the recap's meta: the base capture's meta with this run's provenance - the reborn
                     // Play re-enters with the same arguments and flow, and the input hook replays the
                     // same recorded polls, so the next run loading recap/ gets the identical window
            snprintf(p2, sizeof p2, "%s/meta.bin", rw_replay_dir);
            uint64_t mn = 0;
            uint8_t *mb = plat_file_read(p2, &mn);
            if (mb && mn >= sizeof(RwMeta)) {
                ((RwMeta *)mb)->pad = 2;   // provenance: a replay re-capture
                // The pad edit invalidates the P0 footer's CRC (it covers the pad) - refresh it over
                // exactly the writer's range: the extension block rides right after the input array, and
                // the footer covers [meta, ext_end). The loaded file may carry extra tail bytes (older
                // writers padded the x[] array); the footer position is authoritative.
                uint64_t body = sizeof(RwMeta) + ((RwMeta *)mb)->input_n * sizeof(RwInput);
                const uint8_t *mbp = mb + body;
                if (mbp + 32 <= (uint8_t *)mb + mn && *(const uint64_t *)mbp == RW_META_EXT_MAGIC) {
                    uint64_t ext_size = ((const uint64_t *)mbp)[1];
                    uint64_t *tail = (uint64_t *)(uintptr_t)(mbp + ext_size);
                    if (mbp + ext_size + 16 <= (uint8_t *)mb + mn && tail[0] == RW_META_FOOT_MAGIC)
                        tail[1] = rt_crc32(mb, body + ext_size, 0);
                }
                snprintf(p2, sizeof p2, "%s/recap/meta.bin", rw_dir);
                if (!plat_file_write_atomic(p2, mb, mn))
                    rt_log("rewind: replay: the recapture's meta write failed (%s)", p2);
            } else {
                rt_log("rewind: replay: the recapture's meta copy failed (%s)", p2);
            }
        }
        rt_log("rewind: replay: the world recaptured (%llu runs, %.1f MiB) into %s/recap (threads "
               "settled %s) - the run continues (held)",
               (unsigned long long)runs2, (double)bytes2 / (1024.0 * 1024.0), rw_dir,
               settled2 ? "yes" : "NO");
        mem_rewind_drop();   // the fresh buffer is consumed: a stray second restore must not rewind
                             // again (the next run allocates its own)
        }
    } else {
        rt_log("rewind: replay: the recapture's snapshot failed - the run continues (held)");
    }
    kern_rewind_phase(!rw_replay_dir[0] ? 4 : 3);   // the caller's shape: in replay mode the hold
                                                    // continues (the run-10 divergence class); a
                                                    // non-replay caller releases after the capture
    if (!rw_replay_dir[0]) kern_rewind_set_controller(NULL);
}

// The reborn world's stall sampler (TOTK_REWIND_HEARTBEAT, run 67): a sample every 5 s from a host
// thread. Run 70's world went headless and only this sampler saw it - and its own two blind spots
// (the kernel-lock probe that stayed silent behind the congestion, and the parked main's stale pc)
// are named in the v2 notes below. v2 adds the two unwedges the run-70 readout asked for: the aged
// W_LOCK release (orphaned-owner locks - the forever-parked main's mutexes) and the settle-close
// (a rerun window that never sees its teardown ends by the watchdog so the readout still fires).
// The rewind OSD (the user's freeze-blindness: the Deck UI never updates during save/load, so
// 'still working' and 'dead' look identical and the app gets killed mid-work). While the game's
// frame pump is parked - the capture arm, the restore, a stalled reborn world - this thread
// refreshes the status toast (menu_toast is thread-safe) and presents a black host canvas
// (vk_present_osd) so the overlay stays visible. The game's own presents take over the moment they
// run; the toast then fades on its own.
static void rw_osd_fn(void *arg) {
    (void)arg;
    RwStatus status = {0};
    uint64_t last_ps = 0, last_change = 0;
    for (;;) {
        plat_sleep_ms(status.phase ? 100 : 250);
        plat_mutex_lock(&rw_status_lock);
        int phase = __atomic_load_n(&rw_osd_phase, __ATOMIC_RELAXED);
        uint64_t now = plat_now_ns();
        uint64_t ps = __atomic_load_n(&rw_replay_presents, __ATOMIC_RELAXED);
        if (phase == RW_RESTORING || ps != last_ps) {
            last_change = now;
            last_ps = ps;
        } else if (!__atomic_load_n(&rw_replaying, __ATOMIC_RELAXED)) {
            last_change = 0;
        } else if (phase == RW_IDLE && last_change && now - last_change >= 8000000000ull) {
            phase = RW_STALLED;
        }
        char line[192];
        int changed = rw_status_tick(&status, phase, now / 1000000, line, sizeof line);
        if (changed) menu_toast(line);
        plat_mutex_unlock(&rw_status_lock);
        // Never hold the status lock while waiting for the graphics queue.
        if (changed && __atomic_load_n(&rw_osd_phase, __ATOMIC_RELAXED) ==
                           (phase == RW_STALLED ? RW_IDLE : phase) &&
            __atomic_load_n(&rw_replay_presents, __ATOMIC_RELAXED) == ps)
            vk_present_osd();
    }
}
static void rw_heartbeat_fn(void *arg) {
    (void)arg;
    uint64_t tab[128 * 10];   // kern_rewind_wait_table writes TEN u64s per row (a 9 here once overflowed the
                              // buffer's tail at sample >115 rows)
    char d[128];
    static int settle;   // TOTK_REWIND_SETTLE_S: the rerun window's settle bound (0 = no fallback)
    kern_rewind_spin_init();   // the sdk sync spins' pc windows (the fixed sdk base, hardcoded)
    // bar366: TOTK_REWIND_ROUND_MS - the diagnostic round cadence. The default (5000 ms) keeps the
    // sampler's old 5 s rhythm; a fast cadence (e.g. 100 ms) turns the round head into a high-
    // frequency first-writer net: the persistent watch re-arms its hot page once per round, so a
    // one-shot store that a 5 s first-writer window shadows (bar365-a: the fold's store landed
    // mid-round behind T 0x51's GetTlsValue, the poll caught only the resultant) gets ~50x the
    // chances to be an arm's FIRST writer - the page keeps its slot as long as it faults (only a
    // silent round rotates it out), so the faster rounds do not shrink the coverage window.
    static int round_ms;
    if (!round_ms) {
        const char *r = cfg_get("TOTK_REWIND_ROUND_MS");
        round_ms = r && *r ? (int)strtoul(r, NULL, 10) : 5000;
        if (round_ms < 50) round_ms = 50;   // guard: the heartbeat never becomes a spin
        rt_log("rewind: heartbeat: the round cadence reads %d ms (TOTK_REWIND_ROUND_MS)", round_ms);
    }
    rt_log("rewind: heartbeat: the sampler runs (a round every %d ms)", round_ms);
    static uint64_t round_n;
    for (;;) {
        plat_sleep_ns((uint64_t)round_ms * 1000000ull);
        round_n++;
        // Run 74's sampler printed its banner and then nothing for 200+ s - the round-top tick says
        // whether the rounds stop happening at all (the thread died or a lock blocks before this line
        // could matter) or die mid-round (the tick logs, the sample lines don't).
        mem_watch_rearm();     // the persistent family watch: re-arm the last faulted page
        mem_watch_poll();      // the garbage-slot poll: log the watched window's value changes (no fault needed)
        mem_watch_rotate();    // and fill freed slots from the WATCH_ALL queue (multi-page sweep)
        rt_log("rewind: heartbeat: round %llu begins", (unsigned long long)round_n);
        if (!settle) {   // rt_knob is boolean: the settle bound is numeric (cfg_get + strtoul)
            const char *s = cfg_get("TOTK_REWIND_SETTLE_S");
            settle = s && *s ? (int)strtoul(s, NULL, 10) : 5;
            if (settle < 0) settle = 0;
            rt_log("rewind: heartbeat: the settle bound reads %d s (TOTK_REWIND_SETTLE_S)", settle);
        }
        // v2: the probe first - when the kernel lock is held the wait table would block behind it
        // and the sampler would go silent exactly when it matters (run 70's blind spot).
        int n = kern_rewind_wait_table(tab, 128);   // 10 u64s per row: id, prio, parked, st, wobj, since, pc, sp, wkind, core
        if (n < 0) {
            uint64_t holder = kern_rewind_klock_holder();
            // Run 134: the wedge valve. A permanent holder strands every kernel user - the sampler
            // stays blind forever and the settle watchdog inside it never fires (run 134: 82 blind
            // rounds behind holder 0x67, the world stillborn). No legitimate critical section spans
            // 6 rounds (30 s): force-release the named holder's take and re-sample the same round.
            static int blind;
            static uint64_t blind_holder;
            if (holder && holder == blind_holder) blind++;
            else {
                blind = 1;
                blind_holder = holder;
            }
            if (blind < 6) {
                rt_log("rewind: heartbeat: the kernel lock is contended - the sample is skipped (%#llx, blind %d)",
                       (unsigned long long)holder, blind);
                continue;
            }
            if (kern_rewind_klock_force_release(holder))
                n = kern_rewind_wait_table(tab, 128);   // the same round samples: the watchdog stays alive
            if (n < 0) {
                rt_log("rewind: heartbeat: the kernel lock is contended - the sample is skipped (%#llx, "
                       "the force-release did not take)",
                       (unsigned long long)kern_rewind_klock_holder());
                continue;
            }
        }
        rt_log("rewind: heartbeat: %d thread(s) sampled", n);
        uint64_t now = plat_now_ns();
        int aged_cv = 0, aged_lock = 0, aged_addr = 0, fresh = 0;
        // A runner that did not move (the same pc AND sp as the previous round) is pinned, not
        // progressing: run 115's two S_RUN spinners held their pc for 36 rounds while every round
        // logged "the world is making progress", which kept every unwedge gated off.
        static uint64_t pin_id[256], pin_pc[256], pin_sp[256];
        static int pin_rounds[256];
        static int pin_n;
        for (int i = 0; i < n; i++) {
            uint64_t id = tab[i * 10 + 0], prio = tab[i * 10 + 1], parked = tab[i * 10 + 2],
                     st = tab[i * 10 + 3], wobj = tab[i * 10 + 4], since = tab[i * 10 + 5],
                     pc = tab[i * 10 + 6], sp = tab[i * 10 + 7], wkind = tab[i * 10 + 8],
                     core = tab[i * 10 + 9];
            uint64_t age = since && now > since ? (now - since) / 1000000000ull : 0;
            if ((int)st == 6 /* S_CV */ && age >= 15) aged_cv++;
            if ((int)st == 7 /* S_LOCK */ && age >= 15) aged_lock++;
            if ((int)st == 8 /* S_ADDR */ && age >= 15) aged_addr++;
            int pi = -1;
            for (int k = 0; k < pin_n; k++)
                if (pin_id[k] == id) { pi = k; break; }
            int moved = pi >= 0 && (pc != pin_pc[pi] || sp != pin_sp[pi]);
            if (pi < 0 && pin_n < 256) {
                pi = pin_n++;
                pin_id[pi] = id;
                pin_rounds[pi] = 0;
            }
            if (pi >= 0) {
                pin_pc[pi] = pc;
                pin_sp[pi] = sp;
                if (moved) pin_rounds[pi] = 0;
                else pin_rounds[pi]++;
            }
            if ((int)st == 1 /* S_RUN */ && age < 15 && (pi < 0 || moved)) fresh++;
            static const char *const wk[] = {"none", "lock", "cv", "addr", "sync"};
            // Run 146: the truncated-pointer flag. A guest heap pointer in the 0x618/0x619/0x62e
            // arena is 48-bit; a wait object reading 0x1897dae0-class is a truncated or garbage
            // word that arrived through the reborn world's syscall args - the same class as the
            // final FATAL's 0xfffffd5200000020. Flag it in the sample line so the next decode
            // can count the class without re-deriving the threshold.
            // Run 147: the 64 GiB threshold sat ABOVE the whole heap arena (the 0x618/0x619
            // pointers are 24.6-27.8 GiB and flagged 138 valid samples); the genuine truncated
            // class (0x1897dae0/0x18fcc3f0, the 0x18-0x19 range) sits < 7 GiB - the threshold
            // drops to 16 GiB to separate the two.
            int trunc = wobj && wobj < 0x400000000ull;
            // Run 156: the heuristic is for pointer-ish wait objects only - a W_LOCK wobj is the
            // owner's HANDLE (lock_acquire_for: t->wobj = v & ~WAITERS_BIT), and handles are small
            // numbers (0x1001..): flagging them TRUNC misread legitimate owner tags as garbage.
            if (wkind == 1 /* W_LOCK */) trunc = 0;
            if ((int)core >= 0)
                rt_log("rewind: heartbeat: id %#llx prio %llu %s st %s wait %s obj %#llx%s age %llus pc %s sp %#llx core %lld",
                       (unsigned long long)id, (unsigned long long)prio, parked ? "PARKED" : "running",
                       kern_sched_state_name((int)st), wkind < 5 ? wk[wkind] : "?", (unsigned long long)wobj,
                       trunc ? " TRUNC" : "",
                       (unsigned long long)age, ldr_describe(pc, d, sizeof d), (unsigned long long)sp,
                       (long long)(int)core);
            else
                rt_log("rewind: heartbeat: id %#llx prio %llu %s st %s wait %s obj %#llx%s age %llus pc %s sp %#llx",
                       (unsigned long long)id, (unsigned long long)prio, parked ? "PARKED" : "running",
                       kern_sched_state_name((int)st), wkind < 5 ? wk[wkind] : "?", (unsigned long long)wobj,
                       trunc ? " TRUNC" : "",
                       (unsigned long long)age, ldr_describe(pc, d, sizeof d), (unsigned long long)sp);
        }
        // The join crawl (logs164): the restored main's frame-end joins crawl one worker per round -
        // each join resolves only when the reborn target's pumped body finishes and parks, and a
        // pumped body is a service loop. An aged sync join whose target is a reborn thread resolves
        // the way the game's own shutdown would: the target presents as exited and the joiner's next
        // re-check succeeds. Runs every round - the joins age while the rest of the world moves.
        // Unconditional per round (the review of 3ae9797, finding A): the gate keyed on st-based
        // ages aged_sync shut the valve for exactly the Deck shape it exists for - the sdk's
        // re-block loop refreshes st_since, so no S_SYNC row ever aged past 15. The valve reads the
        // INTENT clock and self-locks; its own 15 s intent test is the real gate. One g_wait scan
        // per 5 s round.
        {
            int fx = (int)kern_rewind_force_exit_joins();
            if (fx) rt_log("rewind: heartbeat: %d aged sync join(s) force-resolved", fx);
        }
        // The replay's main-loop pump (runs 92/95/99): the wedged main runs guest loops with NO safe
        // point (no gate, no svc) - it never crosses park_current, so its request starves. Force an
        // AP-style interruption: the rip redirect lands it in kern_ap_stub -> kern_ap_yield ->
        // park_current -> the pump. Runs even while the world "makes progress" - the nudge writes no
        // lock words, so the run-70 interference concern does not apply.
        // Run 108 adds the wedged core-holders: a thread stuck in S_RUN on a core for 15 s+ starves the
        // core-wait queue (the pumped main's join target 0x55 sat in S_CORE for 205 s behind the LeaveEv
        // looper 0x5b on core 2 - priority inversion, ap_yield only hands to BETTER waiters). The
        // forced nudge makes the holder give the core to the queue unconditionally.
        for (int i = 0; i < n; i++) {
            uint64_t id = tab[i * 10 + 0], st = tab[i * 10 + 3], since = tab[i * 10 + 5],
                     core = tab[i * 10 + 9];
            if ((int)st != 1 /* S_RUN */ || !since || now <= since) continue;
            uint64_t age = (now - since) / 1000000000ull;
            if (kern_rewind_pump_pending(id) && kern_rewind_ap_nudge(id, 2))
                rt_log("rewind: heartbeat: the aged runner %#llx was interrupted for its pump",
                       (unsigned long long)id);
            else if (age >= 15 && (int)core >= 0 && kern_rewind_ap_nudge(id, 2))
                rt_log("rewind: heartbeat: the wedged core-holder %#llx (age %llus) was forced to yield "
                       "its core %lld",
                       (unsigned long long)id, (unsigned long long)age, (long long)(int)core);
            else if (age < 15 && (int)core >= 0) {
                // Run 143: the age-0 zombie dispatch. A reborn runner can sit pinned on a core with
                // its st_since refreshed at every dispatch - age reads 0 s every round, so the
                // wedged core-holder's 15 s gate NEVER fires (0x5a held core 1 pinned at the
                // WaitLightEvent anchor through all 91 rounds: 106 samples, one pc, one sp, age 0
                // every time). The pin bookkeeping counts ROUNDS without movement - a pin that
                // survives this many rounds is wedged whatever its age reads. The nudge is the
                // wedged core-holder's own forced yield; the dump is the aged-addr detail's
                // neighborhood shape (the pinned pc names the wait, the words name its state).
                int pi2 = -1;
                for (int k = 0; k < pin_n; k++)
                    if (pin_id[k] == id) { pi2 = k; break; }
                if (pi2 >= 0 && pin_rounds[pi2] >= 6 && kern_rewind_ap_nudge(id, 2)) {
                    uint64_t wobj2 = tab[i * 10 + 4], pc2 = tab[i * 10 + 6];
                    char d4[96], nbline[160] = "";
                    uint32_t nb2[6] = {0, 0, 0, 0, 0, 0};
                    if (wobj2 >= 16 && plat_mem_read(wobj2 - 16, nb2, 16) &&
                        plat_mem_read(wobj2 + 4, nb2 + 4, 8))
                        snprintf(nbline, sizeof nbline,
                                 "; d[-4] %08x d[-3] %08x d[-2] %08x d[-1] %08x d[+1] %08x d[+2] %08x",
                                 nb2[0], nb2[1], nb2[2], nb2[3], nb2[4], nb2[5]);
                    rt_log("rewind: heartbeat: the pinned runner %#llx held core %lld at %s for %d round(s) "
                           "(age reads %llus, wobj %#llx%s) - forced to yield",
                           (unsigned long long)id, (long long)(int)core, ldr_describe(pc2, d4, sizeof d4),
                           pin_rounds[pi2], (unsigned long long)age, (unsigned long long)wobj2, nbline);
                }
            }
        }
        // Run 114's starvation: five waiters aged 744-845 s while cores sat FREE or under EXITED owners
        // the sampler cannot even see (exited rows are skipped). The sweep audits ownership every
        // round: an exited owner's core is reclaimed (its core_put can never come), every free core
        // is granted to the queue's best waiter - a grant only ever fired from a core_put, so a queue
        // that formed after the last release starved on a free core forever.
        {
            int fixed = kern_rewind_core_sweep();
            if (fixed) rt_log("rewind: heartbeat: the core sweep fixed %d ownership(ies)", fixed);
        }
        // The unwedges fire only when nothing is progressing (no S_RUN thread under 15 s): run 70's
        // world had a live CAS spinner while the nudge kept firing, and the nudge's mutex-transfer
        // writes stomp exactly the lock words a spinner CASes - the interference must not happen.
        // A thread stuck >= 15 s in S_RUN is a broken CAS spin (its mutex joins the release set).
        // Aged waiters escalate to the unwedge path even while something moves: run 115 had one
        // perpetually-young runner beside two pinned spinners, and progress-by-count kept the whole
        // unwedge gated off. The lock-word frees stay safe either way (they never touch a word whose
        // owner is currently running).
        // The logs164 lesson: the sampler must name FREEZE vs SLOW explicitly. A world where every
        // sampled runner moved is healthy; a stalled streak across rounds is a freeze regardless of
        // what the individual rows say (the churn class hides inside per-thread rows). The presents
        // counter rides along: it answers "does the render loop still run" without reading the
        // frametime lines (the Deck question) - the reborn world's frame pump is visible as a
        // growing count round over round.
        {
            static uint64_t stalled_rounds;
            static int pump_dead_named;
            uint64_t pm_id = 0;
            uint64_t ps = __atomic_load_n(&rw_replay_presents, __ATOMIC_RELAXED);
            if (fresh) {
                if (stalled_rounds)
                    rt_log("rewind: heartbeat: the world resumed after %llu stalled round(s)", (unsigned long long)stalled_rounds);
                stalled_rounds = 0;
                rt_log("rewind: heartbeat: %d runner(s) moved, %llu present(s) since the restore - the world is alive",
                       fresh, (unsigned long long)ps);
            } else {
                stalled_rounds++;
                rt_log("rewind: heartbeat: NOTHING moved, %llu present(s) since the restore (%d thread(s) "
                       "sampled) - stalled for %llu round(s) now",
                       (unsigned long long)ps, n, (unsigned long long)stalled_rounds);
            }
            // The run220 signature (the review's observability ask): the pump consumed its request and
            // the main still ended up parked/exited - the world has no frame driver. Name it once so
            // the Deck log says WHY nothing moves instead of counting stall rounds.
            if (!fresh && !pump_dead_named && kern_rewind_pump_main_dead(&pm_id)) {
                pump_dead_named = 1;
                rt_log("rewind: heartbeat: the pump main %#llx parked with its pump request consumed - "
                       "the world has no frame driver (the run220 signature)",
                       (unsigned long long)pm_id);
            }
        }
        if (fresh && !aged_cv && !aged_lock && !aged_addr) {
            // The world moves and nothing aged: the unwedge machinery stays OFF (run 70's
            // interference rule - the nudge's mutex-transfer writes stomp exactly the lock words
            // a live spinner CASes). The summary above already named the progress.
        } else {
            // The rebirth's lost wakeups (run 68): a condvar wait is predicate-guarded - a spurious
            // wake re-sleeps - so the broadcast can only unwedge.
            if (aged_cv) {
                int woke = rw_no_nudge ? 0 : kern_rewind_nudge_condvars(0);
                if (rw_no_nudge)   // bar311's synthesis: the nudge pushes the consumer past its gate
                                   // into stale payload - with the knob the wait stays held
                    rt_log("rewind: heartbeat: %d cv waiter(s) aged past 15 s - NOT nudged (TOTK_REWIND_NO_NUDGE)", aged_cv);
                else
                    rt_log("rewind: heartbeat: %d cv waiter(s) aged past 15 s - nudged %d", aged_cv, woke);
                // The predicate hunt (runs 83+): the aged CV waiters' guest call chains name the code
                // each waiter runs - whoever should signal the key is visible as the chain's missing
                // counterpart.
                for (int i = 0; i < n; i++) {
                    uint64_t id = tab[i * 10 + 0], st = tab[i * 10 + 3], since = tab[i * 10 + 5];
                    if ((int)st != 6 /* S_CV */ || !since || now <= since ||
                        now - since <= 15ull * 1000000000ull)
                        continue;
                    uint64_t fr[6];
                    int fn = kern_rewind_thread_frames(id, fr, 6);
                    if (!fn) continue;
                    char line[512];
                    size_t u = (size_t)snprintf(line, sizeof line, "rewind: heartbeat: the aged cv waiter "
                       "%#llx waits in", (unsigned long long)id);
                    for (int k = 0; k < fn && u < sizeof line - 8; k++) {
                        char d2[96];
                        u += (size_t)snprintf(line + u, sizeof line - u, " %s",
                                              ldr_describe(fr[k], d2, sizeof d2));
                    }
                    rt_log("%s", line);
                }
            }
            // Run 132: the address class. WaitLightEvent parks in the arbiter (svc 0x34) and the arbiter
            // wakes only at signal time - a signal consumed before the capture leaves the reborn waiter
            // asleep forever (run 131: the main sat in ONE WaitLightEvent 0x7004759e14 for 449 s). The
            // same run-68 lost-wakeup shape, the address class. Log each aged waiter's chain AND the
            // neighborhood words - the layout was settled by run 144's dump + the lift reads (waddr =
            // the wait address; p = waddr-4 = the LightEventType; the claim qword at waddr-12):
            //   waddr-4 (p+0)  the state dword {byte0 = 1 initialized, byte1 = 1} - the old "event
            //                  word 0x1/0x2" readings and "owner tid 257" were THIS marker
            //   waddr   (p+4)  the counter: 0 free / 1 claim-parked / 2 signaled (the predicate)
            //   waddr-12/x22   the claim qword {token_lo, token_hi} - the claimer's ThreadType
            //                  pointer; its halves masqueraded as "owner tid/queued count" and
            //                  d[-3]/d[-2] in the dump
            // The words keep naming the blocker while the release (kernel.c
            // light_lock_release_one, the claim qword at waddr-12) and the counter replay land.
            if (aged_addr) {
                // Run 134: the stale-claim release FIRST - the nudge alone only re-sleeps the waiter
                // while the claim qword reads nonzero. Run 144: the release targets the claim qword
                // at waddr-12 (the game's own stl64(x22,0)); the nudge then wakes the waiter into a
                // claim whose exclusive store finally wins.
                // bar311: under NO_NUDGE both writes stay off - the waiter keeps its captured park.
                // bar343 (TOTK_REWIND_ADDR_CURE): the mesh lane's carve-out - the W_ADDRESS
                // surgery (release + wake) alone runs under NO_NUDGE; the condvar nudges and
                // the wake-debt payment stay off (bar311's stale-payload rule).
                int addr_ok = !rw_no_nudge || rw_addr_cure;
                int freed = addr_ok ? kern_rewind_release_light_locks() : 0;
                if (freed) rt_log("rewind: heartbeat: %d stale light-lock claim(s) cleared", freed);
                int woke = addr_ok ? kern_rewind_nudge_addresses() : 0;
                if (!addr_ok)
                    rt_log("rewind: heartbeat: %d addr waiter(s) aged past 15 s - NOT nudged (TOTK_REWIND_NO_NUDGE)", aged_addr);
                else
                    rt_log("rewind: heartbeat: %d addr waiter(s) aged past 15 s - nudged %d", aged_addr, woke);
                for (int i = 0; i < n; i++) {
                    uint64_t id = tab[i * 10 + 0], st = tab[i * 10 + 3], wobj = tab[i * 10 + 4],
                             since = tab[i * 10 + 5];
                    if ((int)st != 8 /* S_ADDR */ || !since || now <= since ||
                        now - since <= 15ull * 1000000000ull)
                        continue;
                    uint32_t word = 0;
                    uint64_t owner = 0;
                    char words[200] = "";
                    if (wobj && plat_mem_read(wobj, &word, 4)) {
                        int wl = snprintf(words, sizeof words, " (the event word reads %#x", word);
                        if (wobj >= 8 && plat_mem_read(wobj - 8, &owner, 8))
                            wl += snprintf(words + wl, sizeof words - (size_t)wl,
                                     ", the owner word reads %#llx", (unsigned long long)owner);
                        else
                            wl += snprintf(words + wl, sizeof words - (size_t)wl, ")");
                        // Run 142: the layout dump. Two alignments fit the logs (the sampled word =
                        // the LightEventType counter at +4, or the struct's state dword at +0 with
                        // the counter one dword higher) and the release's qword offsets hang on the
                        // answer - dump the neighborhood once per aged line; the replay's own 2 and
                        // the wait's re-registration 1 mark the live dwords across rounds.
                        uint32_t nb[6] = {0, 0, 0, 0, 0, 0};
                        if (wobj >= 16 && plat_mem_read(wobj - 16, nb, 16) && plat_mem_read(wobj + 4, nb + 4, 8))
                            wl += snprintf(words + wl, sizeof words - (size_t)wl,
                                     "; d[-4] %08x d[-3] %08x d[-2] %08x d[-1] %08x d[+1] %08x d[+2] %08x",
                                     nb[0], nb[1], nb[2], nb[3], nb[4], nb[5]);
                        snprintf(words + wl, sizeof words - (size_t)wl, ")");
                    }
                    uint64_t fr[6];
                    int fn = kern_rewind_thread_frames(id, fr, 6);
                    if (!fn && !words[0]) continue;
                    char line[512];
                    size_t u = (size_t)snprintf(line, sizeof line, "rewind: heartbeat: the aged addr waiter "
                       "%#llx waits in", (unsigned long long)id);
                    for (int k = 0; k < fn && u < sizeof line - 8; k++) {
                        char d2[96];
                        u += (size_t)snprintf(line + u, sizeof line - u, " %s",
                                              ldr_describe(fr[k], d2, sizeof d2));
                    }
                    rt_log("%s%s", line, words);
                }
            }
            // Run 70: the forever-parked main's critical-section mutexes kept its waiters blocked in
            // W_LOCK forever (the aged 140 s rows), and 0x5b spun in LeaveEv on one of them. A dead
            // owner's lock releases the way process teardown releases one: zero the word, the aged
            // waiters wake and re-run their Enter CAS against the freed lock.
            if (aged_cv || aged_lock) {
                int freed = kern_rewind_release_locks();
                rt_log("rewind: heartbeat: %d cv + %d lock waiter(s) aged past 15 s - released %d lock(s)",
                       aged_cv, aged_lock, freed);
            }
            // The sdk sync spins (runs 79-81, sharpened in run 85): a thread stuck in S_RUN inside
            // Enter/LeaveEv/UnlockMutex spins user-mode on a lock word whose owner will not release
            // soon - either a ghost handle (a Deck thread the rebirth never produced) or a REBORN
            // thread parked mid-critical-section (parked for the capture, it resumes only at the
            // release and its LeaveEv then finds itself no longer the owner - the generated LeaveEv
            // checks the owner before it stores, so the late release is a no-op). Never an svc, so
            // the lock release never sees it. The probe reads the spinner's live register (the
            // generated functions keep the lock-word pointer there through the spin); a word whose
            // owner is not a CURRENTLY-RUNNING thread in the sample table is freed - the spinner's
            // next exclusive store wins and it proceeds. A running owner is never stolen from.
            // The review #14 (F4): the SAFETY model is the lookup's wkind == W_NONE gate, not the
            // sample's st and not the pc - run273 showed PARKED waiters pinned at Enter+0 (inside
            // the spin windows), so the pc filter never discriminated; a linked waiter is rejected
            // by the lookup, an unlinked spinner (any st) is the real target.
            for (int i = 0; i < n; i++) {
                uint64_t id = tab[i * 10 + 0], st = tab[i * 10 + 3], since = tab[i * 10 + 5];
                // The logs180 widening: a USER-MODE spinner can also carry the kernel's S_LOCK state -
                // stale from the restore nudge's W_LOCK conversion (acct sets S_LOCK, the condvar's own
                // timeout then unlinks and the thread resumes user mode with st never reset). Such a
                // spinner is invisible to every release pass (unlinked) AND to this watch (the old
                // S_RUN-only gate) - its ghost owner's word froze the presenter for the whole session
                // (the user's logs180 '0 presented frames', reproduced locally: run268's 0x5c aged 57
                // samples on born 0x100c's abandoned cs). The REAL filter is the lookup's
                // wkind == W_NONE gate (the review #14): a linked waiter - whatever its st, and
                // parked waiters were observed pinned at Enter+0 inside the spin windows - is
                // rejected there; the st widening only lets a row whose LIVE state is an unlinked
                // spin reach the lookup one round earlier (the run271 free rode exactly that).
                if ((int)st != 1 /* S_RUN */ && (int)st != 7 /* S_LOCK */)
                    continue;
                if (!since || now <= since || now - since <= 15ull * 1000000000ull)
                    continue;
                // The spinner's guest chain (run 85): the main sat pinned at LeaveEv+0 for 200 s - a
                // guest-level loop re-entering LeaveEv, invisible to every lock probe (the word reads
                // 0). The chain names the loop.
                uint64_t fr[6];
                int fn2 = kern_rewind_thread_frames(id, fr, 6);
                if (fn2) {
                    char line[512];
                    size_t u2 = (size_t)snprintf(line, sizeof line,
                       "rewind: heartbeat: the aged runner %#llx spins in", (unsigned long long)id);
                    for (int k = 0; k < fn2 && u2 < sizeof line - 8; k++) {
                        char d3[96];
                        u2 += (size_t)snprintf(line + u2, sizeof line - u2, " %s",
                                               ldr_describe(fr[k], d3, sizeof d3));
                    }
                    rt_log("%s", line);
                }
                // Run 99: the wedged main runs guest loops with NO safe point (no gate, no svc) - it
                // never crosses park_current, so the pump request starves. Force an AP-style
                // interruption: the rip redirect lands it in kern_ap_stub -> kern_ap_yield ->
                // park_current -> the pump. Harmless for every other aged runner (one checkpoint).
                if (kern_rewind_pump_pending(id) && kern_rewind_ap_nudge(id, 2))
                    rt_log("rewind: heartbeat: the aged runner %#llx was interrupted for its pump",
                           (unsigned long long)id);
                uint64_t word = kern_rewind_spin_word(id);
                if (!word || (word & 3) || !plat_mem_readable(word, 4)) continue;
                uint32_t w = *(const uint32_t *)(uintptr_t)word;
                uint32_t owner = w & 0x3fffffffu;   // bit30 = the waiters flag
                if (!owner) {
                    rt_log("rewind: heartbeat: thread %#llx spins in an sdk sync but its word %#llx "
                           "reads 0 (the arbitration re-entry loop, not a lock hold)",
                           (unsigned long long)id, (unsigned long long)word);
                    continue;
                }
                if (owner == kern_rewind_internal_tid(id)) {
                    // The 317 self-lock (bar317a): a fault-skip's longjmp abandons the pump main
                    // inside its OWN held critical section - the retry's Enter finds the owner named
                    // ITSELF and the sdk CS is not re-entrant, so the spin is a LEAK, not arbitration
                    // (235 s pinned on 0x5fed4c048). bar373 (C3 lock-half): the sdk CS's
                    // non-reentrancy IS the proof bar317 lacked - a "genuine re-entrant claim"
                    // cannot exist, so the owner-is-itself word is settled at the FIRST sample
                    // instead of three confirmed rounds (the 15 s the crash-fallout class paid per
                    // word). The word is cleared like the ghost-owner case above (the run 129
                    // writability guard); the spinner's next CAS/store then owns it honestly.
                    // bar345: the rounds key PER (id,word) - bar344-a froze 0x51's count at 1,2,1,2
                    // because the aged-runner samples of OTHER spinner words reset the single static
                    // slot between heartbeats; a small table keeps each spinner's own count.
                    // bar373 churn guard: the entry SURVIVES its clear - a pair that reappears
                    // still spinning after its clear is pathological (a reverting page or a
                    // re-abandoning loop); after 4 clears the pair is left to log-only.
                    static struct { uint64_t id, word; int rounds, clears; } sl_tab[16];
                    int sl_i = 0;
                    while (sl_i < 16 && sl_tab[sl_i].id &&
                           (sl_tab[sl_i].id != id || sl_tab[sl_i].word != word)) sl_i++;
                    if (sl_i == 16) {   // full: evict the shallowest count
                        sl_i = 0;
                        for (int k = 1; k < 16; k++)
                            if (sl_tab[k].rounds < sl_tab[sl_i].rounds) sl_i = k;
                        sl_tab[sl_i].id = id; sl_tab[sl_i].word = word;
                        sl_tab[sl_i].rounds = 0; sl_tab[sl_i].clears = 0;
                    } else if (!sl_tab[sl_i].id) {
                        sl_tab[sl_i].id = id; sl_tab[sl_i].word = word;
                        sl_tab[sl_i].rounds = 0; sl_tab[sl_i].clears = 0;
                    }
                    int sl_rounds = ++sl_tab[sl_i].rounds;
                    (void)sl_rounds;
                    // bar345: watch-aware (the bar344 precedent) - an armed page's clear runs through
                    // the fault thaw like every legal kernel write.
                    // bar373: FIRST-sample settlement - a genuine re-entrant claim cannot exist in a
                    // non-reentrant CS, so no round count is awaited; the clears counter is the churn
                    // guard (a pair that re-forms after a clear is pathological: a reverting page or
                    // a re-abandoning loop - capped at 4 clears, then log-only).
                    if (sl_tab[sl_i].clears < 4 &&
                        (plat_mem_writable(word, 4) || mem_watch_armed(word))) {
                        *(uint32_t *)(uintptr_t)word = 0;
                        rt_log("rewind: heartbeat: thread %#llx self-spun on %#llx - the fault-skip's "
                               "abandoned critical section (owner is ITSELF, the non-reentrant sdk CS "
                               "is the proof); the word is settled at the first sample, clear #%d "
                               "(the spinner's next CAS owns it)",
                               (unsigned long long)id, (unsigned long long)word,
                               sl_tab[sl_i].clears + 1);
                        sl_tab[sl_i].rounds = 0;
                        sl_tab[sl_i].clears++;
                    } else {
                        rt_log("rewind: heartbeat: thread %#llx spins in an sdk sync on %#llx whose owner "
                               "is ITSELF (word %#x, waiters bit %d) - the word is %s; left as is",
                               (unsigned long long)id, (unsigned long long)word, w,
                               (int)((w >> 30) & 1),
                               sl_tab[sl_i].clears >= 4
                                   ? "churn-capped (cleared 4x and re-formed)"
                                   : "not writable and not watch-armed");
                    }
                    continue;
                }
                if (kern_rewind_owner_is_running(owner)) continue;   // a live owner releases on its own
                // Run 129: the write itself must be guarded the same way - a re-protected page or a
                // garbage pointer would fault the heartbeat host thread (no fault guard of its own).
                // bar345: watch-aware (the bar344/run278 precedent) - an armed page's clear is legal
                // through the fault thaw; bar344-a's 0x5df1ca440 refusal was todform-#4 physiognomy.
                if (!plat_mem_writable(word, 4) && !mem_watch_armed(word)) {
                    rt_log("rewind: heartbeat: thread %#llx spins in an sdk sync on %#llx whose word is not "
                           "writable and not watch-armed (a re-protected or foreign page) - left as is",
                           (unsigned long long)id, (unsigned long long)word);
                    continue;
                }
                *(uint32_t *)(uintptr_t)word = 0;
                rt_log("rewind: heartbeat: thread %#llx spins in an sdk sync on %#llx owned by internal "
                       "tid %#llx (not a running thread: parked or a ghost) - the word is freed",
                       (unsigned long long)id, (unsigned long long)word, (unsigned long long)owner);
            }
        }
        // The settle-close (run 70): the executor-less local world may never deliver the teardown that
        // closes the rerun's window - then no present-side close fires and the readout never logs. The
        // watchdog close is the same path the Deck's own watchdog takes; the readout is the point.
        if (settle && __atomic_load_n(&rw_rerun, __ATOMIC_RELAXED) &&
            plat_now_ns() - rw_rerun_ns > (uint64_t)settle * 1000000000ull) {
            rt_log("rewind: heartbeat: the rerun window ran %llu s without its teardown - the settle "
                   "close (TOTK_REWIND_SETTLE_S=%d)",
                   (unsigned long long)((plat_now_ns() - rw_rerun_ns) / 1000000000ull), settle);
            rewind_watchdog_closed();
        }
    }
}

// The present hook (nvn_api_obj.c, the last call of nvnQueuePresentTexture): once, at TOTK_REPLAY_AT.
// P2: the arm is deferred to this frame boundary - the Play hook only flags (rewind_play's deferred tail),
// the first present after it parks the world and takes the snapshot (rewind_arm_run). The captured world
// is consistent: every thread stands at a safe point, no one is mid-lift, and the frame's logic completed.
// The frame kick's stall gate (kernel.c's park_forever asks): presents stalled for >= ns means the
// reborn world's visual loop is starved - the kick's honest deliver is wanted. A HEALTHY tail (the
// bar's 600-frame run into the game's own exit) presents every ~16 ms and never opens this gate.
int rewind_presents_stalled(uint64_t ns) {
    uint64_t last = __atomic_load_n(&rw_replay_last_present_ns, __ATOMIC_RELAXED);
    if (!last) return 0;   // the clock has not started (no restore): nothing to rescue
    uint64_t now = (uint64_t)kern_now_ns();
    return now - last > ns;
}

void rewind_present(Cpu *c, uint64_t presents) {
    if (!rw_on) return;
    // F5 at the frame boundary (2026-12-15, the user's semantic: a savestate at ANY moment): the manual
    // arm no longer waits for a CameraAnimation/Play. The same park + snapshot + file write as the storm
    // arm (the present is the proven safe point - the whole world sits between frames), closed inline:
    // the meta follows at once (no teardown will come for a mid-gameplay capture), the window state
    // clears, the game continues. A zeroed Play stash: no Play owns this capture, the meta records
    // play_host 0, and the replay's dispatch guard skips the animation (the restored world continues on
    // its own). A Play that arrives between F5 and this present still wins (rewind_play consumes the
    // flag first and defers with the Play's register stash - the richer capture, closed by its teardown).
    // TOTK_CAPTURE_AT: the headless F5 - the capture arms at this present once. The local
    // capture->restore roundtrip runs without the Deck: this knob is the F5 (it sets the same
    // rw_f5_pending flag the hotkey sets, so every guard rail - the refuse-on-replay, the inline
    // close - applies unchanged), and TOTK_REPLAY_AT is the F7.
    if (rw_capture_at && presents >= rw_capture_at &&
        !__atomic_exchange_n(&rw_capture_fired, 1, __ATOMIC_RELAXED)) {
        if (rw_f5_late) __atomic_store_n(&rw_f5_late_left, (uint64_t)rw_f5_late, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_f5_pending, 1, __ATOMIC_RELAXED);   // the flag AFTER the hold: it never outruns the counter
    }
    if (!__atomic_load_n(&rw_arm_pending, __ATOMIC_RELAXED) &&
        __atomic_exchange_n(&rw_f5_pending, 0, __ATOMIC_RELAXED)) {
        // After the restored game has presented and the settle window has
        // closed, the slot is available again. Keep the live codec gates.
        int resumed = __atomic_load_n(&rw_replay_fired, __ATOMIC_RELAXED) &&
                      __atomic_load_n(&rw_replay_presents, __ATOMIC_RELAXED) && !rewind_rerun();
        if ((rewind_replay_active() && !resumed) || __atomic_load_n(&rw_pending, __ATOMIC_RELAXED)) {
            rt_log("rewind: F5 refused - a replay or a rewind is in progress");
            if (rw_capture_at)
                __atomic_store_n(&rw_capture_fired, 0, __ATOMIC_RELAXED);   // the headless capture retries
                                                                            // at the next present
        } else if (__atomic_load_n(&rw_f5_late_left, __ATOMIC_RELAXED)) {
            // LEVER C's hold (the run300 verdict): the queue's tail (the frame-end family - the joins,
            // the heap audit, the gfl2 ~IndexedHandleContainer::CheckObjectLeak destructor) runs in the
            // LIVE world for N more presents before the snapshot; the captured world then has no stale
            // tail tasks. The exchange above consumed the flag - put it back so a later present arms.
            uint64_t left = __atomic_fetch_sub(&rw_f5_late_left, 1, __ATOMIC_RELAXED) - 1;
            __atomic_store_n(&rw_f5_pending, 1, __ATOMIC_RELAXED);
            rt_log("rewind: F5 held for the drain: %llu present(s) left before the capture arms",
                   (unsigned long long)left);
        } else {
            memset(&rw_defer_stash, 0, sizeof rw_defer_stash);
            rw_defer_play = 0;
            rw_stash = rw_defer_stash;
            rw_play_host = 0;
            rw_f5_window = 1;
            rt_log("rewind: F5 - the capture arms at this frame boundary (the manual arm skips the arm "
                   "budget)");
            if (rewind_arm_run(c)) {
                capture_meta();
                __atomic_store_n(&rw_recording, 0, __ATOMIC_RELAXED);
                rw_f5_window = 0;
                rw_cap_ok = 0;
                rt_log("rewind: F5 savestate complete (%u input polls) - the game continues", rw_input_n);
            } else if (rw_capture_at) {
                __atomic_store_n(&rw_capture_fired, 0, __ATOMIC_RELAXED);   // the headless capture retries
                                                                            // at the next present
                rt_log("rewind: F5 - the headless capture retries at the next present");
            }
            cmd_storm_rebase();   // the pause must not eat the watchdog cap
        }
    }
    if (__atomic_exchange_n(&rw_arm_pending, 0, __ATOMIC_RELAXED)) {   // the deferred arm: snapshot here
        rw_stash = rw_defer_stash;
        rw_play_host = rw_defer_play;
        rewind_arm_run(c);          // captured or skipped, the pause happened either way
        cmd_storm_rebase();         // the pause must not eat the watchdog cap
    }
    // TOTK_REWIND_F7_AT: the headless F7 - the restore arms at this present once, through the SAME
    // rewind_hotkey path the window's key event takes (every refusal guard applies unchanged). This
    // is the local mirror of the user's Deck scenario (F5 mid-run, play on, F7, the world continues)
    // - the bar that would have caught the F6 v1 regression (the trigger was unreachable for the F7
    // arm's dir-set-at-press shape; the startup replay's identical trigger only shares part of it).
    // Pair with TOTK_CAPTURE_AT at a smaller present. The pre-checks mirror the hotkey's refusal
    // gates so a hands-off run never burns the one shot on a refusal (the F5 knob's retry rule).
    if (rw_f7_at && presents >= rw_f7_at &&
        !__atomic_exchange_n(&rw_f7_fired, 1, __ATOMIC_RELAXED)) {
        if (rw_replay_dir[0]) {
            // A config replay (TOTK_REWIND_REPLAY) owns the restore machinery - the headless F7
            // has nothing to arm; stand down instead of retrying forever (the review #11).
            rt_log("rewind: the headless F7 stands down - a config replay owns the restore");
        } else if (!__atomic_load_n(&rw_f5_pending, __ATOMIC_RELAXED) && !rw_f5_window &&
                   !__atomic_load_n(&rw_pending, __ATOMIC_RELAXED) &&
                   !__atomic_load_n(&rw_recording, __ATOMIC_RELAXED) &&
                   !rewind_rerun() && !cmd_storm_guard_peek()) {
            rewind_hotkey(7);
            // The review #11 (F1): a hotkey refusal after the exchange would burn the one shot
            // (rewind_rerun and the meta.bin existence check are NOT pre-checkable cheaply here -
            // the rerun state can also open between the pre-check and the call). Verify the arm
            // took (the dir set, the trigger armed, the once-gate still clear) and retry otherwise.
            if (!rw_replay_dir[0] || rw_replay_at != 0 ||
                __atomic_load_n(&rw_replay_fired, __ATOMIC_RELAXED)) {
                __atomic_store_n(&rw_f7_fired, 0, __ATOMIC_RELAXED);
                rt_log("rewind: the headless F7 retries at the next present (the hotkey refused)");
            }
        } else {
            __atomic_store_n(&rw_f7_fired, 0, __ATOMIC_RELAXED);   // retry at the next present
        }
    }
    if (!rw_replay_dir[0]) return;
    // F6 (the review, the honest form v2): the counter counts UNGATED - but counting must NOT
    // shadow the restore trigger below. The F7 sets rw_replay_dir at the PRESS, before the restore
    // fires, so the v1 dir-keyed gate swallowed the trigger: every present counted and returned and
    // the mid-run load never ran (logs177's two Deck runs: the toast showed, the world kept playing,
    // the cap ended the run at 601 live-world presents - the user's "nothing stopped at all"). The
    // gate that separates "the reborn world's presents" from "the live world's presents waiting for
    // the restore" is the once-gate. A new F7 clears it even though the
    // restored game's codec and input paths still need rw_replaying.
    if (__atomic_load_n(&rw_replay_fired, __ATOMIC_RELAXED)) {
        uint64_t n = __atomic_add_fetch(&rw_replay_presents, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_replay_last_present_ns, (uint64_t)kern_now_ns(), __ATOMIC_RELAXED);
        // Run 157/162: name the frame pump. The reborn world's presents come from SOME thread's lift
        // chain - which one decides whether the Deck's freeze is a missing driver or a stalled graphics
        // pipeline. The first ten presents log their thread; the null-GPU local runs and the Deck must
        // name the same thread for the shape to match.
        if (n <= 10) {
            uint64_t gid = 0;
            uint32_t htid = 0;
            kern_rewind_self_ids(&gid, &htid);
            rt_log("rewind: replay: the present #%llu runs on thread guest %#llx (host tid %u)",
                   (unsigned long long)n, (unsigned long long)gid, htid);
        }
        if (n == 1) {
            rt_log("rewind: replay: the reborn world is presenting frames");
            // v27n.7 chained captures: re-capture the reborn world once at its first post-rebirth
            // present, with the Deck's own arm machinery - load, run, re-capture, re-load (the user's
            // pivot: mimic the Deck's behavior locally). The reborn main is mid-dispatch here (this
            // very hook), so the arm must NOT park self: as the controller the park pass skips it,
            // and save_cpus skips it too - the main's reborn Cpu stays the running one.
            if (rw_recap) rewind_recapture(NULL, NULL);   // the chained-capture pivot: load, run,
                                                          // re-capture, re-load (the reborn world's
                                                          // span is already clobbered by its own
                                                          // execution, so the raw records are written -
                                                          // the force knob produces the rebirth-ready
                                                          // recap)
            // run307's lesson: the recap's disarm cleared the family watch too - and this recap runs
            // at the FIRST reborn present, inside the 0x40 writer's window. Re-arm with the original
            // target; the WATCH_ALL sweep refills through the heartbeat's rotate only at the next
            // restore tail (the disarm dropped its queue - documented at the disarm site).
            // bar370: re-seeding the poll shadow here swallowed the restore burst's transitions
            // (368-a: burst :1634-1669, re-arm :1767, zero poll lines). Keep the shadow so the
            // first post-burst poll reports the window's NEW values - the fold VALUE question
            // (memory-resident fold vs consumer-side decode) is decided by exactly that poll.
            if (rw_watch_env) mem_watch_arm_keep(rw_watch_env);
        }
        // The two-restore harness (TOTK_REPLAY_AGAIN): the second F7 in one session is the shape the
        // per-world resets exist for - the pump counters, the ledger, the entry gates must all start
        // clean over a world that RAN since its first restore. At the configured present count the
        // reborn world's restore re-arms exactly the way the F7 handler does (the once-gate clears,
        // the trigger present moves to the next) and the same capture restores over the RUNNING world.
        if (rw_replay_again && n >= rw_replay_again) {
            rt_log("rewind: replay: the second restore arms - the reborn world presented %llu frame(s)",
                   (unsigned long long)n);
            __atomic_store_n(&rw_replaying, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&rw_replay_fired, 0, __ATOMIC_RELAXED);
            rw_replay_at = presents + 1;   // the next present takes the restore path
            return;
        }
        uint64_t cap = rw_present_cap;   // the soak knob: 0 = unlimited (the cap is the harness's
                                         // log backstop, not a wall - bar381's soak runs past it)
        if (cap && n > cap) {
            rt_log("rewind: replay: the present cap hit after %llu frames - ending the run with the log "
                   "intact",
                   (unsigned long long)n);
            vk_tex_watch_report();
            rt_fatal("rewind: replay: the present cap - the reborn world ran its course");
        }
        return;
    }
    if (presents < rw_replay_at) return;
    // The F7 refusal's second layer (the user's logs162 lesson): a camera-animation window that
    // opened BETWEEN the press and this present makes this instant an unsafe restore point (battle
    // and dialog entries open exactly that window). Defer to a later present - the once-gate stays
    // clear so the next safe present takes the restore.
    if (cmd_storm_guard_peek()) {
        if (!__atomic_exchange_n(&rw_replay_deferred, 1, __ATOMIC_RELAXED)) {
            rt_log("rewind: replay: the restore deferred - a camera-animation window is open (the F7 "
                   "lands at a present after it closes)");
            menu_toast(RW_LABEL "Waiting for event to finish.");
        }
        return;
    }
    if (__atomic_exchange_n(&rw_replay_fired, 1, __ATOMIC_RELAXED)) return;   // once per process
    if (!kern_rewind_self()) {
        rt_log("rewind: replay: the present ran on a host thread - no replay");
        return;
    }
    const uint64_t replay_start = plat_now_ns();
    rt_log("rewind: replay: restoring the captured world at present %lu", (unsigned long)rw_replay_at);
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s/meta.bin", rw_replay_dir);
    uint64_t n = 0;
    uint8_t *meta = plat_file_read(path, &n);
    if (!meta || n < sizeof(RwMeta))
    {
        rt_log("rewind: replay: REFUSED: %s is missing or too small",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    RwMeta *m = (RwMeta *)meta;
    if (m->magic != RW_CAP_MAGIC || m->version != 1)
    {
        rt_log("rewind: replay: REFUSED: %s is not a capture meta (magic %016llx version %u)",
             path,
                 (unsigned long long)m->magic, m->version);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    // The early-capture refusal (logs172): a capture taken during the game's boot/loading carries
    // boot tasks in its queue - the restored world re-runs the game's init and asserts (Break
    // 'already initialized'), the pump's pop then drains and the main parks. A capture of GAMEPLAY
    // (the frame boundary the F5 is for) presents hundreds of frames before the arm.
    // A capture_presents of 0 means the field predates the capture (an old capture's meta): unknown,
    // not early - allow it (the run-217 lesson: the refusal otherwise blocks every pre-existing
    // capture, including the local regression bar).
    if (m->capture_presents > 0 && m->capture_presents < 30) {
        rt_log("rewind: replay: REFUSED: the capture was taken at present %llu - the world was still "
               "booting/loading (a gameplay capture needs a few hundred frames; press F5 in-game)",
               (unsigned long long)m->capture_presents);
        menu_toast(RW_LABEL "Save during gameplay, outside loading screens.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    if ((uint64_t)sizeof(RwMeta) + m->input_n * sizeof(RwInput) > n)
    {
        rt_log("rewind: replay: REFUSED: %s is truncated (input %llu)",
             path, (unsigned long long)m->input_n);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    // P0: after the input array ride the extension block ('RWMX': the folded exefs SHA-256 table - a
    // capture from another game build must not load into this one) and the integrity footer ('RWMR').
    // The meta's layout is 8-aligned to here (64-byte head + 16-byte inputs), but the reads go through
    // memcpy anyway - the convention that survives unaligned layouts everywhere else.
    {
        uint64_t body = sizeof(RwMeta) + m->input_n * sizeof(RwInput);
        const uint8_t *mp = meta + body, *mend = meta + n;
        uint64_t head[3];   // the ext block is magic + ext_size + fingerprint: 3 qwords (head[2] was an
                            // out-of-bounds read - clang's -Warray-bounds caught it, and under -O2 the UB
                            // broke the gate: runs 45/46 took the else branch despite a perfect RWMX head)
        if (mp + 32 <= mend) {
            memcpy(head, mp, sizeof head);
            if (head[0] == RW_META_EXT_MAGIC) {
                uint64_t ext_size = head[1], cap_hash = head[2];
                uint64_t mod_hash = 0;
                for (int i = 0; i < rt_exefs_sha256_count; i++) {
                    uint64_t v = 0;
                    for (const char *s = rt_exefs_sha256[i].sha256; *s; s++)
                        v = (v << 4) | (uint64_t)(*s <= '9' ? *s - '0' : (*s | 0x20) - 'a' + 10);
                    mod_hash = (mod_hash ^ v) * 0x100000001b3ull;
                }
                if (mod_hash != cap_hash) {
                    if (rw_soft)
                        rt_log("rewind: replay: the capture's build fingerprint %016llx is not this build's "
                               "%016llx (TOTK_REWIND_SOFT_MATCH - proceeding)",
                               (unsigned long long)cap_hash, (unsigned long long)mod_hash);
                    else
                                                {
                            rt_log("rewind: replay: REFUSED: the capture is from another game build (fingerprint %016llx vs %016llx) - recapture on this build, or TOTK_REWIND_SOFT_MATCH=1",
                                 (unsigned long long)cap_hash, (unsigned long long)mod_hash);
                            rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
                            rw_replay_disarm();   // the refusal disarms (the review #11 F3)
                            return;
                        }
                }
                uint64_t foot[2];
                if (!rw_nocrc && mp + ext_size + 16 <= mend) {
                    memcpy(foot, mp + ext_size, sizeof foot);
                    if (foot[0] == RW_META_FOOT_MAGIC &&
                        rt_crc32(meta, body + ext_size, 0) != (uint32_t)foot[1])
                                                {
                            rt_log("rewind: replay: REFUSED: %s fails its integrity footer (a bad write or an older file)",
                                 path);
                            rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
                            rw_replay_disarm();   // the refusal disarms (the review #11 F3)
                            return;
                        }
                }
            } else {
                rt_log("rewind: replay: %s has no P0 extension (a pre-P0 capture): at body %llu (input %llu) "
                       "sits %#018llx, file %llu bytes",
                       path, (unsigned long long)body, (unsigned long long)m->input_n,
                       (unsigned long long)head[0], (unsigned long long)(mend - meta));
            }
        } else {
            rt_log("rewind: replay: %s has no P0 extension (a pre-P0 capture): file %llu bytes too short for "
                   "body %llu + 32",
                   path, (unsigned long long)(mend - meta), (unsigned long long)body);
        }
    }
    snprintf(path, sizeof path, "%s/threads.bin", rw_replay_dir);
    uint64_t tn = 0;
    uint8_t *thr = plat_file_read(path, &tn);
    if (!thr || tn < sizeof(RwThreadsHead))
    {
        rt_log("rewind: replay: REFUSED: %s is missing or too small",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    RwThreadsHead *th = (RwThreadsHead *)thr;
    if (th->magic != RW_THREADS_MAGIC)
    {
        rt_log("rewind: replay: REFUSED: %s is not a thread capture",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    RwThreadRec *main_rec = NULL, *exec_rec = NULL;
    // The meta's play_host decides: a Play-carrying capture (the storm/F5-with-Play arm) dispatches THIS
    // build's page host (the page sits at a fixed base, a Deck capture's host stays valid across builds);
    // a Play-less capture (the frame-boundary F5: play_host 0, a zeroed stash BY DESIGN) keeps 0 so the
    // restore's dispatch guard skips the animation - dispatching a zero-arg Play into the restored world
    // corrupted its state and walked it into its exit (logs158's Deck freeze, local run 123).
    uint64_t play_host = m->play_host ? cmd_play_host() : 0;
    uint8_t *tp = thr + sizeof *th, *tend = thr + tn;
    rw_recs_n = 0;   // the review's F3: a refused retry would otherwise leave the previous attempt's
                     // stale records in place - they steal the local matches and push every fresh
                     // record into the born path (or apply an old capture's spans over new memory)
    for (uint64_t i = 0; i < th->count && tp + sizeof(RwThreadRec) <= tend; i++) {
        RwThreadRec *r = (RwThreadRec *)tp;
        uint64_t body, available = (uint64_t)(tend - tp) - sizeof *r;
        if (__builtin_add_overflow(r->cpu_bytes, r->tls_bytes, &body) ||
            __builtin_add_overflow(body, r->tlr_bytes, &body) ||
            __builtin_add_overflow(body, r->stack_bytes, &body) || body > available) {
            rt_log("rewind: replay: REFUSED: %s is truncated (record %llu)",
                   path, (unsigned long long)i);
            rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
            rw_replay_disarm();   // the refusal disarms (the review #11 F3)
            return;
        }
        if (r->cpu_bytes != sizeof(Cpu)) {
            rt_log("rewind: replay: REFUSED: the capture's Cpu size (%llu) differs from this build's (%zu) - recapture",
                   (unsigned long long)r->cpu_bytes, sizeof(Cpu));
            rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
            rw_replay_disarm();   // the refusal disarms (the review #11 F3)
            return;
        }
        if (rw_recs_n == RW_RECS_MAX) {
            rt_log("rewind: replay: REFUSED: %s carries more than %d records",
                   path, RW_RECS_MAX);
            rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
            rw_replay_disarm();   // the refusal disarms (the review #11 F3)
            return;
        }
        const Cpu *bc = (const Cpu *)(tp + sizeof *r);
        if (!kern_rewind_supported_stack(bc, tp + sizeof *r + body, r->stack_top, r->stack_bytes)) {
            rt_log("rewind: REFUSED: unsupported wait stack on thread %#llx", (unsigned long long)r->id);
            rw_finish(RW_LABEL "This build cannot resume a saved thread. See pokinative.log.");
            rw_replay_disarm();
            return;
        }
        rw_recs[rw_recs_n++] = (RwRec){r, (const uint8_t *)bc, bc->tpidrro, NULL, 0};
        if (r->is_main) main_rec = r;
        if (bc->pc == play_host) exec_rec = r;
        tp += sizeof *r + body;
    }
    if (!main_rec)
    {
        rt_log("rewind: replay: REFUSED: %s has no main-thread record",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    const void *fiber_sec = NULL;
    uint64_t fiber_bytes = 0;
    const void *kern_sec = NULL;
    uint64_t kern_bytes = 0;
    const void *wait_sec = NULL;
    uint64_t wait_bytes = 0;
    if (tp + 16 <= tend && *(const uint64_t *)(const void *)tp == RW_FIBERS_MAGIC) {
        const uint64_t *fw = (const uint64_t *)(const void *)tp;
        uint64_t fcount = fw[1];
        const uint8_t *fp = tp + 16;
        int ok = fcount <= 4096;
        for (uint64_t i = 0; i < fcount && ok; i++) {
            if (fp + 32 > tend) { ok = 0; break; }
            uint64_t cb = ((const uint64_t *)(const void *)fp)[3];
            if (cb != sizeof(Cpu)) { ok = 0; break; }
            fp += 32 + cb;
        }
        if (ok && fp <= tend) {
            fiber_sec = tp;
            fiber_bytes = (uint64_t)(fp - tp);
            // P1 v2: the kernel-object section rides after the fibers ('RWK1'); a pre-P1 capture has none
            // and the local kernel's state stands (the load notes it).
            if (fp + 16 <= tend && *(const uint64_t *)(const void *)fp == RW_KERNELS_MAGIC) {
                const uint64_t *kw = (const uint64_t *)(const void *)fp;
                uint64_t kcount = kw[1];
                if (kcount <= 8192 && fp + 16 + kcount * sizeof(RwKernelRec) <= tend) {
                    kern_sec = fp;
                    kern_bytes = 16 + kcount * sizeof(RwKernelRec);
                    // P1 (A): the wait-state section rides after the kernel section ('RWW1'); a pre-P1
                    // capture has none - the blanket condvar nudge stays the fallback.
                    const uint8_t *wp = fp + kern_bytes;
                    if (wp + 16 <= tend && *(const uint64_t *)(const void *)wp == RW_WAITS_MAGIC) {
                        const uint64_t *ww = (const uint64_t *)(const void *)wp;
                        uint64_t wcount = ww[1];
                        if (wcount <= 8192 && wp + 16 + wcount * sizeof(RwWaitRec) <= tend) {
                            wait_sec = wp;
                            wait_bytes = 16 + wcount * sizeof(RwWaitRec);
                        } else {
                            rt_log("rewind: replay: the wait-state section is malformed - the blanket nudge stands in");
                        }
                    }
                } else {
                    rt_log("rewind: replay: the kernel-object section is malformed - the local state stands");
                }
            }
        } else {
            rt_log("rewind: replay: the fiber section is malformed - the fibers restore as they are");
        }
    } else {
        rt_log("rewind: replay: no fiber section (a pre-v4 capture) - the local fibers stand");
    }
    // P0: the integrity footer ('RWTR', CRC-32 over the records and the fiber section). The footer sits at
    // BYTE offset (body_end - thr) - record sizes are not 8-aligned (the stack spans) - memcpy reads only.
    {
        const uint8_t *body_end = wait_sec ? (const uint8_t *)wait_sec + wait_bytes
                                  : kern_sec ? (const uint8_t *)kern_sec + kern_bytes
                                  : fiber_sec ? (const uint8_t *)fiber_sec + fiber_bytes : tp;
        uint64_t foot[2];
        if (body_end + 16 <= tend) {
            memcpy(foot, body_end, sizeof foot);
            if (foot[0] == RW_THREADS_FOOT_MAGIC) {
                if (rt_crc32(thr, (uint64_t)(body_end - thr), 0) != (uint32_t)foot[1])
                                        {
                        rt_log("rewind: replay: REFUSED: %s fails its integrity footer (a bad write or an older file)",
                             path);
                        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
                        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
                        return;
                    }
            } else {
                rt_log("rewind: replay: %s has no integrity footer (a pre-P0 capture)", path);
            }
        } else {
            rt_log("rewind: replay: %s has no integrity footer (a pre-P0 capture)", path);
        }
    }
    rt_log("rewind: replay: the capture carries %llu thread records (the executor %s the main thread)",
           (unsigned long long)th->count,
           exec_rec == main_rec ? "is" : exec_rec ? "is not" : "is not among");
    snprintf(path, sizeof path, "%s/snapshot.bin", rw_replay_dir);
    int64_t size = plat_file_size(path);
    if (size <= 0x1000)
    {
        rt_log("rewind: replay: REFUSED: %s is missing or too small",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
#ifdef _WIN32
    PlatFile *f = plat_fs_open(path, 0, NULL);
#else
    PlatFile *f = plat_file_open(path);
#endif
    if (!f)
    {
        rt_log("rewind: replay: REFUSED: %s cannot be opened",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    const void *snap = plat_file_map(f);
    plat_file_close(f);
    if (!snap)
    {
        rt_log("rewind: replay: REFUSED: %s cannot be mapped",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    const uint64_t check_start = plat_now_ns();
    __atomic_store_n(&rw_osd_phase, RW_CHECKING, __ATOMIC_RELAXED);
    if (!rw_nocrc) {   // P0: the integrity footer ('RWCR', CRC-32 over the whole image)
        int crc = mem_rewind_file_check(snap, (uint64_t)size);
        if (crc < 0)
    {
        rt_log("rewind: replay: REFUSED: %s fails its integrity footer (a bad write or an older file)",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
        else if (crc == 0) rt_log("rewind: replay: %s has no integrity footer (a pre-P0 capture)", path);
    }
    size_t archive_size = 0;
    const void *archive = mem_rewind_extra(snap, (size_t)size, &archive_size);
    if (archive && !nvn_recordings_load(archive, archive_size, 0)) {
        rt_log("rewind: replay: REFUSED: invalid recording archive");
        rw_finish(RW_LABEL "Invalid graphics data. See pokinative.log.");
        rw_replay_disarm();
        return;
    }
    const uint64_t check_end = plat_now_ns();
    if (!mem_rewind_load(snap, (uint64_t)size))
    {
        rt_log("rewind: replay: REFUSED: %s is not a snapshot",
             path);
        rw_finish(RW_LABEL "Cannot load this save. See pokinative.log.");
        rw_replay_disarm();   // the refusal disarms (the review #11 F3)
        return;
    }
    if (!m->play_host)
        rt_log("rewind: replay: the capture has no Play (the frame-boundary F5) - the restored world continues "
               "without re-running one");
    else if (play_host != m->play_host)
        rt_log("rewind: replay: the capture's Play host %#llx is not this build's %#llx - dispatching this "
               "build's", (unsigned long long)m->play_host, (unsigned long long)play_host);
    // Park every other guest thread while the restore memcpy's over the live world (the Deck arm's shape);
    // blocked threads count as settled, their eventual writes land on restored pages.
    __atomic_store_n(&rw_osd_phase, RW_RESTORING, __ATOMIC_RELAXED);
    rw_roster_n = kern_rewind_roster(rw_roster, rw_ids, ROSTER_MAX);
    kern_rewind_set_controller(kern_rewind_self());
    if (!kern_rewind_begin_park(3, rw_ms)) {
        kern_rewind_set_controller(NULL);
        rw_finish(RW_LABEL "Game still active. Try loading again.");
        rw_replay_disarm();
        return;
    }
    kern_rewind_park_request(rw_roster, rw_ids, rw_roster_n);
    uint64_t t0 = plat_now_ns();
    int settled = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, rw_ms);
    // Run 87: the restore needs the arm's patient quiesce - a user-mode spinner the park cannot stop
    // ran THROUGH the memory copy and dispatched through a slot the restore had zeroed (rt_dispatch pc 0,
    // lr main+0x3344c74). Same rounds as the arm: free the spin words, re-poll, until the world stops.
    int rounds = 0, unwedged = 0;
    while (!settled && rounds < 12 && plat_now_ns() - t0 < 12000000000ull) {
        rounds++;
        unwedged += rw_unwedge_round();
        settled = kern_rewind_poll(rw_roster, rw_ids, rw_roster_n, 500);
    }
#ifdef _WIN32
    if (rounds)
        rt_log("rewind: replay: the park needed %d extra quiesce round(s) (%d spin word(s) freed) - %s",
               rounds, unwedged, settled ? "settled" : "NOT settled");
    if (!settled) {
        rt_log("rewind: restore refused because the Windows threads did not settle");
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        rw_finish(RW_LABEL "Game still active. Try loading again.");
        rw_replay_disarm();
        return;
    }
#else
    if (rounds)
        rt_log("rewind: replay: the park needed %d extra quiesce round(s) (%d spin word(s) freed) - %s",
               rounds, unwedged, settled ? "settled" : "NOT settled - the restore runs anyway");
#endif
    // BUILD 3: every captured thread continues here. Match each record to the local thread whose TLR block
    // sits at the record's address; the records without one are born now (parked at birth), and the locals
    // without a record are held across the release - their own continuations were built against a world the
    // restore has replaced. A born thread's guest-visible TLR block goes to the capture's kernel-region
    // address, so the allocator first jumps past the whole captured range.
    rw_born_n = rw_held_n = 0;
    void *self = kern_rewind_self();
    uint64_t self_id = 0;
    for (int j = 0; j < rw_roster_n; j++) {
        if (rw_roster[j] == self) self_id = rw_ids[j];
        rt_log("rewind: replay: the local roster: thread id %#llx tlr %#llx",
               (unsigned long long)rw_ids[j], (unsigned long long)kern_rewind_tlr(rw_roster[j]));
    }
    // The replay runs on the thread that presented (not necessarily the main): its record is the one whose
    // id equals this thread's, and it is reborn in the tail below. Every other record goes to its local
    // thread or to a born thread.
    RwThreadRec *self_rec = NULL;
    int self_i = -1;
    for (int i = 0; i < rw_recs_n; i++)
        if (rw_recs[i].rec->id == self_id) {
            self_rec = (RwThreadRec *)rw_recs[i].rec;
            self_i = i;
        }
    if (!self_rec)
        rt_fatal("rewind: replay: the capture has no record for this thread (local id %#llx)",
                 (unsigned long long)self_id);
    uint64_t bump_to = 0;
    for (int i = 0; i < rw_recs_n; i++)
        if (rw_recs[i].rec != self_rec && rw_recs[i].tpidrro + TLR_SIZE + THREAD_OBJ_SIZE > bump_to)
            bump_to = rw_recs[i].tpidrro + TLR_SIZE + THREAD_OBJ_SIZE;
    if (bump_to) mem_kernel_bump_past(bump_to);
    for (int i = 0; i < rw_recs_n; i++) {
        RwRec *e = &rw_recs[i];
        if (e->rec == self_rec) continue;   // the replay thread's record is reborn in the tail below
        for (int j = 0; j < rw_roster_n && !e->t; j++) {
            if (rw_roster[j] == self) continue;
            int taken = 0;
            for (int k = 0; k < rw_recs_n && !taken; k++) taken = rw_recs[k].t == rw_roster[j];
            // The id is the identity: both kernels hand ids out in creation order from the same base, so
            // the same id is the same thread even where the kernel-region allocations drifted apart.
            if (!taken && rw_ids[j] == e->rec->id) {
                // P1 (C): the handle assert - the id match is only an identity if the capture's handle
                // slot holds the same object the local boot issued. A drift means the two boots
                // diverged before the capture and every join/sync reference through the handle would
                // repoint: drop the match - the record takes the born path (a named divergence instead
                // of a mystery join target).
                uint32_t lh = kern_rewind_handle(rw_roster[j]);
                if (lh && lh != (uint32_t)e->rec->handle) {
                    // C2 (bar362): the handle assert's drop became the conform's first try: the
                    // boots' creation orders diverged, so the local thread holds a different slot -
                    // move it to the record's captured handle and KEEP the id match (every restored
                    // owner token through that handle then resolves to this thread). A refusal is
                    // the old drop, now with a name on it.
                    uint32_t ch = kern_rewind_conform_handle(rw_roster[j], e->rec->handle);
                    if (ch)
                        rt_log("rewind: replay: record id %#llx's local handle %#x conformed to the "
                               "capture's %#llx - the match stands",
                               (unsigned long long)e->rec->id, lh, (unsigned long long)e->rec->handle);
                    else {
                        rt_log("rewind: replay: record id %#llx's local handle %#x could not conform "
                               "to the capture's %#llx - the match is dropped (the boots' handle "
                               "tables diverged)",
                               (unsigned long long)e->rec->id, lh, (unsigned long long)e->rec->handle);
                        continue;
                    }
                }
                e->t = rw_roster[j];
            }
        }
        if (!e->t) {
            uint64_t id = 0;
            rt_log("rewind: replay: record id %#llx (tlr %#llx, sp %#llx) has no local thread - born",
                   (unsigned long long)e->rec->id, (unsigned long long)e->tpidrro,
                   (unsigned long long)e->rec->sp);
            e->t = kern_rewind_birth(e->rec->prio, e->rec->core, e->rec->mask, e->rec->stack_top,
                                     e->rec->is_main, &id);
            if (!e->t)
                rt_fatal("rewind: replay: the thread for record %llu (id %#llx) did not start",
                         (unsigned long long)i, (unsigned long long)e->rec->id);
            e->born = 1;
            rw_born[rw_born_n] = e->t;
            rw_born_ids[rw_born_n++] = id;
            // C2 (bar362): the born thread takes its record's captured handle, not the birth slot -
            // the restored lock words' owner tokens resolve to it from the first guest instruction
            // (the pre-conform world matched ghosts and aged them out by heuristics).
            if (e->rec->handle) {
                uint32_t ch = kern_rewind_conform_handle(e->t, e->rec->handle);
                if (!ch)
                    rt_log("rewind: replay: the born record %#llx could not take its captured "
                           "handle %#llx - it runs as a ghost owner",
                           (unsigned long long)e->rec->id, (unsigned long long)e->rec->handle);
            }
        } else {
            // P0: the shape assert - the id match is only an identity if the local boot created the same
            // thread the same way; a prio/core/mask drift names a divergent boot (the load then compares
            // apples to oranges and every later divergence is unexplainable).
            int64_t p = 0, co = 0;
            uint64_t mk = 0;
            kern_rewind_shape(e->t, &p, &co, &mk);
            if (p != e->rec->prio || co != e->rec->core || mk != e->rec->mask) {
                if (rw_soft)
                    rt_log("rewind: replay: record id %#llx's shape %lld/%lld/%#llx is not the local "
                           "thread's %lld/%lld/%#llx (TOTK_REWIND_SOFT_MATCH - proceeding)",
                           (unsigned long long)e->rec->id, (long long)e->rec->prio, (long long)e->rec->core,
                           (unsigned long long)e->rec->mask, (long long)p, (long long)co,
                           (unsigned long long)mk);
                else
                    rt_fatal("rewind: replay: the local boot diverged from the capture's boot: record id "
                             "%#llx is prio %lld core %lld mask %#llx, the local thread is %lld/%lld/%#llx "
                             "(recapture, or TOTK_REWIND_SOFT_MATCH=1)",
                             (unsigned long long)e->rec->id, (long long)e->rec->prio, (long long)e->rec->core,
                             (unsigned long long)e->rec->mask, (long long)p, (long long)co,
                             (unsigned long long)mk);
            }
            if (kern_rewind_tlr(e->t) != e->tpidrro) {
                // The TLR drift repair (the review's log-only item): the matched thread's local TLR
                // block sits at a different address than the capture's - the restored world's
                // references to the capture's address (mutex owner words, the identity chain) would
                // diverge from the block the thread itself reads. Repair the way born threads are
                // built: commit the capture's address, place the capture's OWN block bytes there
                // (the run-58/59 lesson: the captured identity chain is self-consistent - a
                // placeholder re-point broke the mutex asserts) and re-point the thread at it.
                const uint8_t *tlrp = e->body + e->rec->cpu_bytes + e->rec->tls_bytes;
                if (!plat_mem_commit(e->tpidrro, e->rec->tlr_bytes) ||
                    !kern_rewind_place_tlr(e->t, e->tpidrro, tlrp, e->rec->tlr_bytes))
                    rt_fatal("rewind: replay: the TLR drift repair for record %llu failed",
                             (unsigned long long)i);
                rt_log("rewind: replay: the local thread %#llx's TLR block drifted from the capture's "
                       "%#llx - repaired: the capture's block is placed and the thread re-pointed",
                       (unsigned long long)e->rec->id, (unsigned long long)e->tpidrro);
            }
        }
    }
    rt_log("rewind: replay: the match: %d record(s) born, the rest matched to the local roster",
           rw_born_n);
    if (rw_born_n && !kern_rewind_poll_parked(rw_born, rw_born_ids, rw_born_n, rw_ms))
        rt_fatal("rewind: replay: a born thread did not reach its park");
    for (int i = 0; i < rw_recs_n; i++) {
        RwRec *e = &rw_recs[i];
        if (!e->born) continue;
        uint64_t lo = e->tpidrro, tlr_bytes = TLR_SIZE + THREAD_OBJ_SIZE, end = 0;
        if (plat_mem_state(lo, lo + tlr_bytes, &end) == PLAT_PROT_RW) {
            // A live local object owns the capture's address - typically a local thread that exited just
            // before the restore (its block is not freed until its handle closes). Its record's
            // continuation cannot be placed; the born thread stays parked and the gap is named.
            rt_log("rewind: replay: the capture's TLR block %#llx (record id %#llx) already holds a live "
                   "local object - the record's continuation stays unrun, the born thread stays parked",
                   (unsigned long long)lo, (unsigned long long)e->rec->id);
            e->t = NULL;
            e->born = 0;
            continue;
        }
        if (!plat_mem_commit(lo, tlr_bytes)) rt_fatal("rewind: replay: the TLR commit at %#llx failed", (unsigned long long)lo);
        const uint8_t *tlrp = e->body + e->rec->cpu_bytes + e->rec->tls_bytes;
        if (!kern_rewind_place_tlr(e->t, lo, tlrp, e->rec->tlr_bytes))
            rt_fatal("rewind: replay: the TLR placement for record %llu failed", (unsigned long long)i);
        // P1 fix (run 59 + the threads.bin parse): the captured TLR block's +0x1f8 names the captured
        // world's REAL nn::os ThreadType (sdk .bss / main .bss / game heap) - the restore brings those
        // bytes back, so the captured identity chain is self-consistent. Re-pointing +0x1f8 at the
        // zeroed local placeholder made IsLockedByCurrentThreadEv read owner 0 == id 0 = TRUE on
        // UNLOCKED mutexes and TryLock asserted (the run-58/59 Break). The captured chain stays.
    }
    for (int j = 0; j < rw_roster_n; j++) {
        if (rw_roster[j] == self) continue;
        int matched = 0;
        for (int i = 0; i < rw_recs_n && !matched; i++) matched = rw_recs[i].t == rw_roster[j];
        if (!matched) {
            kern_rewind_hold(rw_roster[j], 1);
            rw_held_n++;
        }
    }
    rt_log("rewind: replay: the local roster (%d threads, self included) takes the capture's %d records: %d "
           "matched, %d born, %d held (no record)",
           rw_roster_n, rw_recs_n, rw_recs_n - 1 - rw_born_n, rw_born_n, rw_held_n);
    uint64_t runs = 0, bytes = 0;
    const uint64_t rollback_start = plat_now_ns();
    if (archive) nvn_recordings_drain();   // the old GPU world still sees its own guest memory here
    rw_p1_probe("pre-restore");   // P1: the healthy local runtime's values vs the capture's
    // The pre-load rollback (the user's safety request; PPSSPP's pre-load pattern): the LIVE world is
    // snapshotted while it is parked, so a failed apply restores the live state and fails open instead
    // of wedging the process. The snapshot costs its own ~2.6 GiB buffer - TOTK_REWIND_ROLLBACK=0
    // turns it off.
    void *rb_head = NULL;
    uint64_t rb_runs = 0, rb_bytes = 0;
    {
        const char *rb = cfg_get("TOTK_REWIND_ROLLBACK");
        int on = !(rb && *rb && !strcmp(rb, "0"));
        if (on && mem_rewind_snapshot(&rb_runs, &rb_bytes)) {
            rb_head = mem_rewind_buffer();
            rt_log("rewind: replay: the pre-load snapshot is up (%.1f MiB) - a failed apply rolls back",
                   (double)rb_bytes / (1024.0 * 1024.0));
        } else if (on)
            rt_log("rewind: replay: the pre-load snapshot FAILED - the restore runs without a rollback");
    }
    if (rb_head) mem_rewind_load(snap, (uint64_t)size);   // back to the capture: the snapshot took the machinery
    const uint64_t apply_start = plat_now_ns();
    if (!mem_rewind_restore(&runs, &bytes)) {
        int rolled = 0;
        if (rb_head) {
            mem_rewind_point(rb_head);
            uint64_t r2 = 0, b2 = 0;
            rolled = mem_rewind_restore(&r2, &b2);
            rt_log("rewind: replay: the restore FAILED - %s",
                   rolled ? "rolled back to the pre-load snapshot: the world continues unchanged"
                          : "THE ROLLBACK FAILED TOO - the process cannot continue safely");
        }
        if (!rolled) rt_fatal("rewind: replay: the restore failed");
        mem_rewind_load(snap, (uint64_t)size);   // the machinery points at the capture again
        plat_mem_decommit((uintptr_t)rb_head, rb_bytes);   // the review's F2: the buffer's world was
                                                           //  copied out; the VA stays, the pages go
        // Fail open: the live world's state is back. Un-hold the held threads, end the rewind phases,
        // clear the replay flags - the world resumes exactly as it was before the F7.
        for (int j = 0; j < rw_roster_n; j++)
            if (rw_roster[j] != self) kern_rewind_hold(rw_roster[j], 0);
        // The review of 4e84b17 (F1, critical): the born threads' park loop gates on (phase odd ||
        // rw_hold) - with holds cleared they would wake into their birth Cpu (pc 0, sp 0) and
        // dispatch_fail kills the process seconds after the rollback toast. A hold keeps them parked
        // forever: no record was ever applied, there is nothing for them to run.
        for (int i = 0; i < rw_born_n; i++)
            if (rw_born[i]) kern_rewind_hold(rw_born[i], 1);
        kern_rewind_phase(0);
        kern_rewind_set_controller(NULL);
        __atomic_store_n(&rw_replaying, 0, __ATOMIC_RELAXED);
        rw_replay_disarm();   // the review #11 F3: the rolled-back world resumes uncounted (and a
                              // fresh F7 can re-arm - the machinery state is fully cleared)
        __atomic_store_n(&rw_rerun, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_rewound, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_osd_phase, 0, __ATOMIC_RELAXED);
        rt_log("rewind: replay: %d born thread(s) stay parked (their records were never applied)",
               rw_born_n);
        rw_finish(RW_LABEL "Load failed. Previous game resumed.");
        return;
    }
    if (rb_head) plat_mem_decommit((uintptr_t)rb_head, rb_bytes);   // F2: the world was restored from
                                                                    //  the capture; the pre-load buffer's
                                                                    //  pages go back to the OS
    rewind_unlock_locks();   // P1: the captured lock state cannot survive the rebirth
    rw_p1_probe("post-restore");   // P1: did the restore move the discriminating slots?
    rw_sanitize_nvn();   // run 77/78: the restored NVN objects' foreign host pointers (a no-op on the Deck)
    if (archive && rewind_nvn_fresh()) nvn_rewind_bindings();
    if (archive && !nvn_recordings_load(archive, archive_size, 1))
        rt_fatal("rewind: recording archive installation failed");
    // BUILD 3: the restore replaced the world the parked threads' contexts were built against - the release
    // would restart them into divergence (run 10). Instead every captured thread is reborn below (the
    // matched locals take their captured continuations, missing threads are born, leftovers are held); the
    // controller stays set so the park pass keeps skipping this thread.
    rt_log("rewind: load ms: setup %llu, integrity %llu, prepare %llu, park+match %llu, rollback snapshot %llu, apply+verify %llu, total to NVN reset %llu",
           (unsigned long long)((check_start - replay_start) / 1000000),
           (unsigned long long)((check_end - check_start) / 1000000),
           (unsigned long long)((t0 - check_end) / 1000000),
           (unsigned long long)((rollback_start - t0) / 1000000),
           (unsigned long long)((apply_start - rollback_start) / 1000000),
           (unsigned long long)((plat_now_ns() - apply_start) / 1000000),
           (unsigned long long)((plat_now_ns() - replay_start) / 1000000));
    rt_log("rewind: replay: restored %llu runs (%.1f MiB) from %s (threads settled %s in %llu ms)",
           (unsigned long long)runs, (double)bytes / (1024.0 * 1024.0), rw_replay_dir, settled ? "yes" : "NO",
           (unsigned long long)((plat_now_ns() - t0) / 1000000ull));
    // The corruption family's one-shot write watch (run 150's three-moment verdict: the restore lands
    // the correct value and it survives - the corruption happens after the restore, in the reborn
    // world's own execution). Arm the watched address's page read-only: the first write faults into
    // thaw_fault's one-shot block, which names the writer (the guest pc/lr on the faulting thread)
    // and hands the page back read-write so the store lands - a one-shot, the corruption is a
    // one-time event. TOTK_REWIND_WATCH_ADDR, unset = off.
    const char *wenv = cfg_get("TOTK_REWIND_WATCH_ADDR");
    if (wenv && *wenv) {
        rw_watch_env = strtoull(wenv, NULL, 0);   // stashed: the force recapture disarms the watch
        mem_watch_arm(rw_watch_env);              // mid-run (run306) - the force path re-arms it below
        // bar367: TOTK_REWIND_WATCH_TRACE - the word-precise net. The page-wide one-shot
        // opened the WHOLE page at the first writer's store, and bar366-a watched the one-shot
        // fold store slip through that open window before round 1 ever re-armed it. Trace
        // mode reports the first writer PER WORD and opens the page only for the just-reported
        // word's own retry - a diagnostic instrument; unset/0 = the runs-145+ rhythm unchanged.
        const char *tenv = cfg_get("TOTK_REWIND_WATCH_TRACE");
        mem_watch_trace(tenv && *tenv && strcmp(tenv, "0"));
    }
    // TOTK_REWIND_WATCH_ALL: the restore's own suspects queued - every roster thread's join-handle
    // field (the ThreadType the captured identity chain points at; its [0x1b0] is the E401 spot) and
    // the captured lock words (the NULL-family's zeroed-mutex suspects). The single-watch machinery
    // rotates one page per heartbeat round; every zeroing writer names itself (thread + pc).
    const char *wall = cfg_get("TOTK_REWIND_WATCH_ALL");
    if (wall && *wall && strcmp(wall, "0")) {
        // The records' captured TLR blocks name the captured ThreadType at +0x1f8 (the identity
        // chain) - read the CAPTURE bytes (the restore's source of truth), not the placed TLR: the
        // suspect is the object the restore brought back.
        int queued = 0;
        for (int i = 0; i < rw_recs_n; i++) {
            const RwThreadRec *r = rw_recs[i].rec;
            if (!r || r->tlr_bytes < 0x200) continue;
            uint64_t obj = 0;
            const uint8_t *tlr = (const uint8_t *)rw_recs[i].body + r->cpu_bytes + r->tls_bytes;
            memcpy(&obj, tlr + 0x1f8, 8);
            if (!obj) continue;
            mem_watch_queue(obj + 0x1b0);
            queued++;
        }
        for (int i = 0; i < rw_unlock_n; i++) mem_watch_queue(rw_unlock_addrs[i]);
        // logs176's DIFF: the SDK-dispatch pointer pages (the trampolines' jump tables - f_700343c290
        // reads [0x70046c9a40], f_700343e5e0 reads [0x70046ca0be8]) came back from the capture
        // main-internal and were REWRITTEN with host-heap pointers before the first fault. Whoever
        // rewrites them writes through guest addresses - the sweep names it.
        mem_watch_queue(0x70046c9000ull);
        mem_watch_queue(0x70046ca000ull);
        rt_log("rewind: replay: WATCH_ALL queued %d join-handle page(s) (pre-dedupe; the sweep keeps "
               "one page) + %d lock word(s) - it rotates one page per heartbeat round, every "
               "zeroing writer names itself",
               queued, rw_unlock_n);
    }
    memcpy(rw_input, meta + sizeof(RwMeta), (size_t)(m->input_n * sizeof(RwInput)));
    rw_input_n = (uint32_t)m->input_n;
    __atomic_store_n(&rw_live_input, !m->play_host, __ATOMIC_RELAXED);
    rw_input_at = 0;
    __atomic_store_n(&rw_rerun, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_replaying, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_replay_presents, 0, __ATOMIC_RELAXED);   // the summary line names THIS restore's presents (F5, the review)
    __atomic_store_n(&rw_replay_last_present_ns, (uint64_t)kern_now_ns(), __ATOMIC_RELAXED);   // the kick's stall clock starts at the restore
    // The logs178 lesson (the user's Deck session, the A/B-proven cause): the standing ini's
    // REWIND_GPU_MUTE=1 (the v27n.9 stale-recording guard of the OLD rewind experiment) skips
    // EVERY QueueSubmitCommands while the rerun window runs - and the savestate's reborn world runs
    // inside that window, so its whole visual loop starves: no submits, no presents, no flip, the
    // presenter sleeps in its captured cv forever (run253 reproduced it locally: the prepare-side
    // counter froze, exactly one present, the treadmill). The mute is disarmed AT THE WINDOW OPEN -
    // before any reborn worker can run and lose a submit (the review #12's placement cure). The
    // command-state protection the mute gave the old experiment stands in the savestate's own
    // machinery: the sanitizer resets the restored buffers and the submit paths tolerate stale
    // handles under rw_replaying (the world's next frames re-record). Atomic stores: this is the
    // first post-init cross-thread write to a plain knob (the review #12 F2), and the log is
    // unconditional so the Deck's log proves the tail ran (the review #12 F6).
    __atomic_store_n(&rw_gpu_mute, 0, __ATOMIC_RELAXED);
    rt_log("rewind: replay: the gpu mute stands %s - the restored world's visual loop must submit "
           "and present", rw_gpu_mute_ini ? "disarmed (the config had it on)" : "off");
    __atomic_store_n(&rw_rewound, 1, __ATOMIC_RELAXED);   // the LOD clamps stand down on the restored memory
    rw_rerun_ns = plat_now_ns();
    // BUILD 3: the restore has put the world back - every other captured thread now takes its continuation
    // (the live stack span, the TLR block, the Cpu) while it is still parked or blocked. The main thread's
    // own record rides among them: the main resumes its game loop on the local main thread.
    kern_rewind_redo_hook(rewind_fault_redo);   // the fault skips redo the thread's own record
    kern_rewind_main_entry_hook(ldr_symbol("nnMain"));   // the pump's entry for the main thread
    kern_rewind_pump_reset();   // the pump counters are per world: the head-zero retirement keys on this restore's first pass
    int main_mid_wait = 0;   // runs 159/162: the main's captured pc domain (set in the loop below)
    for (int i = 0; i < rw_recs_n; i++)
        if (rw_recs[i].rec != self_rec && rw_recs[i].t) {
            rebirth_apply(&rw_recs[i]);
            // Runs 92/95: the matched main's captured checkpoint is not a scheduler boundary (the release
            // re-enters the captured LeaveEv/condvar tangle and the job system starves) - the main pumps
            // from its park release. Set ONCE here: rebirth_apply re-runs on every fault-skip redo, and a
            // request re-set during the pump's own dispatches recurses the pump through its safe points.
            // Runs 159/162: the captured pc's domain widens the rule - a present-boundary capture's main
            // pc is guest code (dispatch completes the frame tail), a mid-wait capture's is an sdk svc
            // trampoline (0x7020000000..): the wait would only re-issue, so the main-loop pump drives the
            // frame loop instead (runs 92-112's decoded shape; the walk's raw-lr diagnostic names failures).
            const Cpu *mcpu = (const Cpu *)rw_recs[i].body;
            int mid_wait = mcpu->pc >= 0x7020000000ull && mcpu->pc < 0x7020010000ull;
            // logs173: the main captured at an SDK HOST-CALL checkpoint (pc sdk+0x3726f0 =
            // SignalLightEvent; also the host memcpy class) is neither a frame boundary nor the
            // 0x702 trampoline window - its request stayed unset, the re-run call tree walked into
            // the game's own wait loop, blocked and never crossed a lifted gate, and the pump
            // never armed (the world-wide wedge: everyone waiting, no driver). A host-call pc
            // (hostfn_name resolves it) joins mid_wait: the re-run call's continuation is the
            // captured call tree, not a frame completion - the pump drives instead.
            // F2 (the review of 629d1f7): the host-call test is a DOMAIN test, not hostfn_name -
            // that resolves only the synthetic slot addresses (0x7020000000..), which the mid_wait
            // window already covers; a guest sdk pc (0x70053726f0 = SignalLightEvent, the logs173
            // shape) wraps the subtraction and resolves NULL. The sdk sits at the fixed base
            // 0x7005000000 (every generated lift hardcodes it, size 0xda8000 per the layout).
            int host_call = mcpu->pc >= 0x7005000000ull && mcpu->pc < 0x7005da8000ull;
            if (rw_recs[i].rec->is_main) main_mid_wait = mid_wait || host_call;   // F3: the switch
                                                                                  //  arms for the sdk
                                                                                  //  checkpoint too
            // F2 (the review of 83aef62): arm the switch at the main's OWN record apply - the
            // [apply .. post-loop-arm] window lets the matched main dispatch its captured
            // continuation through the still-OFF bridges (run220's race: the first dispatch
            // returned into the caller and rewrote the captured chain; the decode refused and the
            // main parked as exited, driverless). The request is only ever set by this loop,
            // never during a capture - arming here is safe.
            if (rw_recs[i].rec->is_main && (play_host || mid_wait || host_call)) {
                if (host_call && !mid_wait && !play_host) {
                    char hc[128];
                    rt_log("rewind: replay: the main was captured at an sdk host call (%s) - the "
                           "main-loop pump drives the frame loop (the re-run call tree only "
                           "re-issues waits)",
                           ldr_describe(mcpu->pc, hc, sizeof hc));
                }
                if (mid_wait && !play_host)
                    rt_log("rewind: replay: the main was captured mid-wait (pc %#llx, an sdk svc entry) - "
                           "the main-loop pump drives the frame loop instead of re-issuing the wait",
                           (unsigned long long)mcpu->pc);
                if (rw_no_pump)
                    rt_log("rewind: replay: TOTK_REWIND_NO_PUMP - the pump request SKIPPED; the main "
                           "resumes its captured checkpoint (the counter-test: the run-71 slow-path "
                           "fault is expected, presents would be a breakthrough)");
                else
                    kern_rewind_pump_request(rw_recs[i].t);   // runs 153/154: a guest-code main pc keeps the
                                                              // request unset - the dispatch completes the frame
            }
        }
    kern_rewind_family_dump();   // the family tree, once: who created whom (the join chains read from it)
    // TOTK_REWIND_MAIN_PARK: the main's captured continuation stays parked through the release. Run
    // 71: on the local rig the executor's close-time job walker has no record, so the reborn main's
    // frame-drain slow path ALWAYS faults (the 0x1814 store through the arm-time caller register) and
    // the fault skip parks it anyway - the hold just skips the fault round-trip. The full restore
    // above still applied (the span, the TLR block, the Cpu stay the captured world's). Default off:
    // the Deck's own rerun keeps the full rebirth semantics.
    if (rw_main_park) {
        for (int i = 0; i < rw_recs_n; i++)
            if (rw_recs[i].rec != self_rec && rw_recs[i].t && rw_recs[i].rec->is_main) {
                rt_log("rewind: replay: the main's continuation held (TOTK_REWIND_MAIN_PARK) - it "
                       "stays parked through the release");
                kern_rewind_hold(rw_recs[i].t, 1);
                break;
            }
    }
    if (fiber_sec) {
        int fibers = kern_rewind_restore_fibers(fiber_sec, fiber_bytes);
        rt_log("rewind: replay: %d fiber context(s) restored to their arm-time state", fibers);
    }
    if (kern_sec) {
        kern_rewind_restore_kernel(kern_sec, kern_bytes);   // the objects' captured state over the local
                                                            // kernel's - the reborn waits resolve against it
    } else {
        rt_log("rewind: replay: no kernel-object section (a pre-P1 capture) - the local kernel's state stands");
    }
    // v27n.3: this thread's rebirth (its own record - the replay runs on the thread that presented). The
    // record holds the whole checkpoint state: pc = the captured resume point, sp and the live stack span
    // (the caller frames its return unwinds through), the TLR block and the captured Cpu. Restore them over
    // this thread's own state and dispatch: the machine rsp stays on this hook's frames (the lifts reach the
    // guest stack only through c->sp), the local continuation below is abandoned - the reborn world runs
    // inside this dispatch and never returns (the run ends at the present cap or a guest exit; the capture's
    // own frames above sp are exactly what the unwinding needs).
    const RwThreadRec *sr = self_rec;
    uint8_t *body = (uint8_t *)(sr + 1);
    const Cpu *rc = (const Cpu *)body;
    const uint8_t *tlr = body + sr->cpu_bytes + sr->tls_bytes;
    const uint8_t *span = tlr + sr->tlr_bytes;
    if (sr->stack_bytes) {
        if (!(sr->stack_top > sr->sp) || sr->stack_top - sr->stack_bytes > sr->sp ||
            sr->stack_bytes > (32ull << 20))
            rt_fatal("rewind: replay: the replay thread's span is inconsistent (%llu bytes below sp %#llx, "
                     "top %#llx)",
                     (unsigned long long)sr->stack_bytes, (unsigned long long)sr->sp,
                     (unsigned long long)sr->stack_top);
        if (!plat_mem_commit((sr->stack_top - sr->stack_bytes) & ~0xFFFull,
                             ((sr->stack_top + 0xFFFull) & ~0xFFFull) -
                                 ((sr->stack_top - sr->stack_bytes) & ~0xFFFull)))
            rt_fatal("rewind: replay: the replay thread's span commit failed");
        memcpy((void *)(uintptr_t)(sr->stack_top - sr->stack_bytes), span, sr->stack_bytes);
    }
    uint64_t tlr_addr = kern_rewind_write_tlr(kern_rewind_self(), tlr, sr->tlr_bytes);
    if (!tlr_addr) rt_fatal("rewind: replay: the TLR restore failed");
    if (tlr_addr != rw_recs[self_i].tpidrro)
        rt_log("rewind: replay: this thread's TLR block %#llx drifted from the capture's %#llx - the local "
               "block is used, the restored world's references to the capture's address will diverge",
               (unsigned long long)tlr_addr, (unsigned long long)rw_recs[self_i].tpidrro);
    // C2 (bar362): the replay thread's own conform - it is reborn over its own record above, and its
    // restored lock words' owner tokens name the CAPTURED handle, not the slot this boot's order
    // handed out at birth.
    if (sr->handle) {
        uint32_t ch = kern_rewind_conform_handle(kern_rewind_self(), sr->handle);
        if (!ch)
            rt_log("rewind: replay: the replay thread could not conform to its captured handle %#llx - "
                   "its owner tokens stay ghosts",
                   (unsigned long long)sr->handle);
    }
    // P1 fix (run 59 + the threads.bin parse): the captured TLR block's +0x1f8 names the captured
    // world's REAL nn::os ThreadType - the identity chain stays as captured (see the born-TLR
    // placement note above). The old re-point at this build's zeroed block made every free mutex look
    // owned (owner 0 == id 0) and TryLock asserted.
    // v27n.6: the flow slot and the wait-event counter are sanitized by rewind_sanitize (shared with the
    // Deck close, which calls it with (0, 0) CLEAR - there the reborn threads deliver the real
    // animation-end signal). The local rebirth keeps the SET policy: nobody can signal the event here,
    // so every non-SET value becomes SET and the handler's wait returns at once. The flow comes from the
    // meta (the captured Play call's flow object; the executor record's x2 carries the same value).
    rewind_sanitize(m->flow, 2, 1);
    if (rw_replay_force) {   // TOTK_REPLAY_FORCE: the chained-capture loop's local exercise - the recapture
                             // fires at the restore moment, producing the next capture (recap/) for the
                             // next run to load; with the full rebirth the reborn world also presents, so
                             // the n==1 re-arm fires naturally and this knob is the belt to its suspenders
        rt_log("rewind: replay: force mode: re-capturing the restored world");
        rewind_recapture(rc, self_rec);
        // run306: the recap's disarm cleared the watch mid-run, so the family page sat read-only and
        // unnamed through the whole reborn window (the disarm now thaws the page first, so the recap
        // no longer dies on it). Re-arm here: the 0x40-class writer runs AFTER this point, and this
        // is the only window the watch can name it in.
        if (rw_watch_env) mem_watch_arm(rw_watch_env);
    }
    rt_log("rewind: replay: rebirthing the replay thread (local id %#llx -> record id %#llx, pc %#llx "
           "sp %#llx x30 %#llx, %llu stack bytes, %llu tlr bytes)",
           (unsigned long long)self_id, (unsigned long long)sr->id, (unsigned long long)rc->pc,
           (unsigned long long)rc->sp, (unsigned long long)rc->x[30],
           (unsigned long long)sr->stack_bytes, (unsigned long long)sr->tlr_bytes);
    Cpu reborn = *rc;
    reborn.thread = kern_rewind_self();   // the local thread object (the capture's points at the Deck's)
    reborn.tpidrro = tlr_addr;            // the local TLR block; tpidr stays captured (the alias TLS is
                                          // inside the snapshot)
    kern_rewind_sanitize_cpu(&reborn);
    *c = reborn;
    // BUILD 3: the release. The matched threads resume their captured continuations, the born threads
    // dispatch the Cpus loaded into them, the held locals keep waiting (rw_hold). This thread does NOT
    // dispatch: it returns normally, the present host completes, and the presenter's own live lift chain
    // continues with the reborn registers - the local park point is the same present-call site the capture
    // caught, so the chain's continuation is the captured one (the guest stack carries the captured frames,
    // the lifts read the guest state through c alone).
    // Run 83: the replay's main re-runs its slice on completion - the job workers (the CV waiter
    // flock) starve without the main's loop. RUNS 160/153: the pump is a PLAY-CAPTURE shape - it
    // decodes the captured nnMain frame chain (fps[10], the pop, the queue) that a mid-Play
    // checkpoint carries. A frame-boundary F5 (play_host 0) catches the main at a present boundary
    // whose chain the walk cannot decode (runs 160/153: nine 'host' frames -> 'no pumpable frame' ->
    // park) - and the parked main starves every worker: the freeze. There the captured dispatch IS
    // the correct continuation (rebirth_apply re-applied the record; the main resumes exactly like
    // every other matched thread), so the pump stays off and rebirth_main dispatches the captured Cpu.
    if (play_host || main_mid_wait) {   // the REPLAYED capture's shape (the meta's play field / the
                                        // main's captured pc domain), not the session-static rw_play_host
        kern_rewind_main_loop_pump(1);   // idempotent: the loop above armed it at the main's apply
    } else
        rt_log("rewind: replay: the capture has no Play and the main is dispatchable - the main-loop "
               "pump stays off, the main resumes its captured dispatch");
    if (wait_sec) kern_rewind_bind_waits(wait_sec, wait_bytes);
    if (rewind_stagger() && wait_sec) {
        // bar332 (option A, L1): the staggered release. The rank table replays the captured
        // order - the waiters walk out by (prio, wseq), the arm-runners behind them, the
        // remainder by broadcast - instead of the age-inverse burst the g_all walk's LIFO
        // drives. The 331d endgame's read-0 family was that order divergence: the reborn
        // interleave walked the shared allocator off the snapshot's runs.
        const uint64_t *whead = wait_sec;
        const RwWaitRec *wrecs = (const RwWaitRec *)(whead + 2);
        uint64_t wcount = whead[1];
        RwRank rank[RW_RECS_MAX];
        int nr = 0;
        for (int i = 0; i < rw_recs_n && nr < RW_RECS_MAX; i++) {
            const RwThreadRec *tr = rw_recs[i].rec;
            if (!tr) continue;
            RwRank r;
            r.id = tr->id;
            r.prio = tr->prio;
            r.wseq = 0;
            r.waited = 0;
            for (uint64_t k = 0; k < wcount; k++)
                if (wrecs[k].id == tr->id) {
                    r.wseq = wrecs[k].wseq;
                    r.waited = 1;
                    break;
                }
            rank[nr++] = r;
        }
        qsort(rank, nr, sizeof rank[0], rw_rank_cmp);
        uint64_t ids[RW_RECS_MAX];
        for (int i = 0; i < nr; i++) ids[i] = rank[i].id;
        if (nr > 0) {
            char order[512];
            int p = 0;
            for (int i = 0; i < nr && p < (int)sizeof order - 16; i++)
                p += snprintf(order + p, sizeof order - p, "%s%#llx", i ? " " : "",
                              (unsigned long long)ids[i]);
            rt_log("rewind: stagger: the release order the capture ranks: %s", order);
            kern_rewind_phase_ranked(4, ids, nr, 75);
        } else {
            kern_rewind_phase(4);   // an empty rank table: the plain broadcast
        }
    } else {
        kern_rewind_phase(4);
    }
    // P1 (A): the captured wait-state replay. The capture recorded which keys and addresses had
    // waiters at the arm - replay the wakeups the capture consumed in the captured shapes (the
    // svc-0x1D condvar wake per key, the svc-0x35 type-0 group wake per address) instead of the
    // blanket condvar nudge, which covers only condvars and races the rebirth. A pre-P1 capture
    // has no section - the blanket nudge stays the fallback.
    if (wait_sec) {
        kern_rewind_replay_waits(wait_sec, wait_bytes);
    } else {
        rt_log("rewind: replay: no wait-state section (a pre-P1 capture) - the blanket nudge stands in");
    }
    // P1 (run 68): the lost wakeups across the capture boundary - the signals that should have woken
    // the parked waiters were consumed before the capture (the Deck rerun's executor walker kept
    // driving them; the reborn world has nobody). One broadcast wake unwedges the already-true
    // predicates; the rest re-sleep harmlessly.
    // bar311: under NO_NUDGE this write stays off - the consumers hold their captured waits.
    if (rewind_no_nudge())
        rt_log("rewind: replay: the condvar nudge is OFF (TOTK_REWIND_NO_NUDGE)");
    else
        rt_log("rewind: replay: nudged %d condvar waiter(s) (the wakeups the capture consumed)",
               kern_rewind_nudge_condvars(1));   // deliver: the restore's wake carries the mutex (the
                                                 // run256 owner-assert cascade was a bare-wake artifact)
    // Run 136: the light-lock treatment at RESTORE TIME. The heartbeat's 15 s-aged paths never fire
    // when the main never re-registers (its captured chain unreadable -> parked as exited), so the
    // dead claimer's qword would outlive every run. Wait briefly for the reborn waiters to re-register
    // their SVC waits, then run the release + the address nudge here - deterministic, every run, with
    // the heartbeat keeping the aged path as the safety net. Release before nudge (the run-132
    // lesson: the nudge alone only re-sleeps a waiter whose claim is nonzero).
    {
        uint64_t rtab[128 * 10];
        int raddr = 0, waited = -1;
        for (int ms = 0; ms < 2000; ms += 100) {
            plat_sleep_ms(100);
            int rn = kern_rewind_wait_table(rtab, 128);
            if (rn < 0) break;   // a wedged kernel lock - the heartbeat's valve will act
            raddr = 0;
            for (int i = 0; i < rn; i++)
                if ((int)rtab[i * 10 + 8] == 3 /* W_ADDRESS */) raddr++;
            if (raddr) {
                waited = ms + 100;
                break;
            }
        }
        if (raddr)
            rt_log("rewind: replay: the reborn address waiters re-registered after %d ms", waited);
        else
            rt_log("rewind: replay: no address waiter re-registered within 2 s (the mainless shape)");
        kern_rewind_tid_census();
        // bar311: under NO_NUDGE both writes stay off - the reborn waiters keep their captured parks.
        // bar343 (TOTK_REWIND_ADDR_CURE): the mesh lane's carve-out - same addr_ok gate as the
        // heartbeat path, so ADDR_CURE=1 under NO_NUDGE serves the pump thread's addr wait here too.
        int addr_ok = !rewind_no_nudge() || rw_addr_cure;
        int rfreed = addr_ok ? kern_rewind_release_light_locks_all() : 0;
        int rwoke = addr_ok ? kern_rewind_nudge_addresses() : 0;
        if (!addr_ok)
            rt_log("rewind: replay: the light-lock release + the address nudge are OFF (TOTK_REWIND_NO_NUDGE)");
        else
            rt_log("rewind: replay: the restore-time light-lock release cleared %d lock(s); the address nudge woke %d",
                   rfreed, rwoke);
    }
    int hb = rt_knob("REWIND_HEARTBEAT", "1");
    rt_log("rewind: replay: the heartbeat knob reads %d", hb);
    if (hb) {   // the reborn world's stall sampler (rw_heartbeat_fn above)
        int spawned = plat_thread_spawn(rw_heartbeat_fn, NULL, "rw-heartbeat", 1 << 17);
        rt_log("rewind: replay: the heartbeat sampler %s", spawned ? "spawned" : "FAILED to spawn");
    }
    __atomic_store_n(&rw_osd_phase, 0, __ATOMIC_RELAXED);   // the world is rebuilt: the OSD stands down (its stall line takes over if no presents come)
    rw_finish(RW_LABEL "Game restored.");
    // v27n.1's promise, BUILD 3's loss: the captured CameraAnimation/Play is dispatched as a nested call
    // (the design comment at rewind_replay_active says so; the FORCE-recap runs never needed the window,
    // so the wiring never landed - runs 62-64 rebirthed a world whose deferred Play never re-ran and no
    // window ever opened). The Deck close path's exact shape (the rerun dispatch above): the meta's
    // Play-call registers (cross-checked against logs151's rerun dispatch x0..x3 = 5d5cecf40/5cb38d8d0/
    // 62930a880/70047d3e30), the reborn base's stack/TLS/exclusive state and frame chain (the captured
    // frames are intact here - the span restored them - unlike the Deck's overwritten close-time stack),
    // x30 = RT_RET_HOST, pc = the Play host. The cmd hook opens the rerun's window, the animation runs
    // over the restored world, and its teardown closes the window - rewind_close's rw_rerun branch logs
    // the readout (the TextureFinalize count). Variant 3 (suppress the rerun's Play) skips the dispatch.
    if (play_host && rw_variant != 3) {
        Cpu play = *c;
        for (int i = 0; i < 32; i++) play.x[i] = m->x[i];
        play.x[29] = reborn.x[29];   // stack walkers must see this thread's own frame chain
        play.x[30] = RT_RET_HOST;
        play.pc = play_host;         // the rerun's window opens over the restored memory
        *c = play;
        rt_log("rewind: replay: dispatching the captured CameraAnimation/Play (host %#llx, flow %#llx, "
               "record %#llx) - the rerun's window opens",
               (unsigned long long)play_host, (unsigned long long)m->flow, (unsigned long long)m->x[1]);
        rt_fpcr_sync(c);
        if (kern_rewind_guard_arm()) {   // run 79: the Play dispatch gets the reborn loop's fault guard -
                                         // the captured animation runs over the restored world's stale
                                         // event state (the Deck's own rerun dies there too)
            rt_dispatch(c);              // the whole rerun runs and unwinds inside this call
            rt_log("rewind: replay: the captured Play returned - the reborn world keeps running");
        } else {
            rt_log("rewind: replay: the Play dispatch faulted - the skip recovered it, the tail continues");
        }
        kern_rewind_guard_disarm();
        *c = reborn;
    }
    rt_fpcr_sync(c);
}

// BUILD 3: one record's continuation onto its local thread. The live stack span goes back onto the guest
// stack (the only source for frames the snapshot's runs exclude), the captured TLR block goes over the
// thread's own block (a born thread's block already sits at the capture's address, placed at birth), the
// thread-obj pointer is fixed to this build's block, and the captured Cpu takes this build's thread object
// and TLR address. tpidr stays captured: the alias TLS is inside the snapshot.
static void rebirth_apply(RwRec *e) {
    const RwThreadRec *r = e->rec;
    const Cpu *rc = (const Cpu *)e->body;
    const uint8_t *tlr = e->body + r->cpu_bytes + r->tls_bytes;
    const uint8_t *span = tlr + r->tlr_bytes;
    if (r->stack_bytes) {
        if (!(r->stack_top > r->sp) || r->stack_top - r->stack_bytes > r->sp ||
            r->stack_bytes > (32ull << 20))
            rt_fatal("rewind: replay: record id %#llx's span is inconsistent (%llu bytes below sp %#llx, "
                     "top %#llx)",
                     (unsigned long long)r->id, (unsigned long long)r->stack_bytes,
                     (unsigned long long)r->sp, (unsigned long long)r->stack_top);
        uint64_t lo = (r->stack_top - r->stack_bytes) & ~0xFFFull;
        if (!plat_mem_commit(lo, ((r->stack_top + 0xFFFull) & ~0xFFFull) - lo))
            rt_fatal("rewind: replay: the span commit at %#llx failed", (unsigned long long)lo);
        memcpy((void *)(uintptr_t)(r->stack_top - r->stack_bytes), span, r->stack_bytes);
    }
    uint64_t tlr_addr = kern_rewind_tlr(e->t);
    if (!tlr_addr) rt_fatal("rewind: replay: the record's thread has no TLR block");
    if (e->born && tlr_addr != e->tpidrro)
        rt_fatal("rewind: replay: the born thread's TLR block %#llx is not the record's %#llx",
                 (unsigned long long)tlr_addr, (unsigned long long)e->tpidrro);
    kern_rewind_write_tlr(e->t, tlr, r->tlr_bytes);
    // P1 fix: the captured +0x1f8 chain stays (see the born-TLR placement note) - no re-point.
    Cpu reborn = *rc;
    reborn.thread = e->t;
    reborn.tpidrro = tlr_addr;
    kern_rewind_write_cpu(e->t, &reborn, r->stack_top);
    kern_rewind_note_record(e->t, e);
    char d1[128], d2[128];
    rt_log("rewind: replay: reborn thread %s (id %#llx prio %lld core %lld): sp %#llx span %llu, pc %s, "
           "x30 %s",
           e->born ? "born" : "matched", (unsigned long long)r->id, (long long)r->prio, (long long)r->core,
           (unsigned long long)r->sp, (unsigned long long)r->stack_bytes,
           ldr_describe(rc->pc, d1, sizeof d1), ldr_describe(rc->x[30], d2, sizeof d2));
}

// The fault skip's redo: the thread re-applies its own rebirth record - the captured stack span, the TLR
// block and the checkpoint Cpu go back over whatever the first pass left - so the guarded re-dispatch
// restarts the captured continuation from its checkpoint. Deterministic poison sites redo until the skip
// cap parks the thread; the world's other threads keep running either way.
static int rewind_fault_redo(void *p) {
    for (int i = 0; i < rw_recs_n; i++)
        if (rw_recs[i].t == p && rw_recs[i].rec) {
            rebirth_apply(&rw_recs[i]);
            return 1;
        }
    return 0;
}

const Cpu *rewind_record_cpu(void *p) {
    return p ? (const Cpu *)((const RwRec *)p)->body : NULL;
}
