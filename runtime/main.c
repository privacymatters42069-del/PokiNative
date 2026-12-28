// pokinative.exe entry: reserves the guest address space, parses the command line and runs one mode.
//
//   pokinative.exe [--exefs DIR] [--romfs DIR] [--profile DIR] [--mod NAME] <mode>
//     --selftest        layout, dispatch table and host-function registry; needs no game files
//     --probe-loader    load and relocate the modules, check them against the measured 1.2.1 values
//     --probe-kernel, --probe-ipc, --probe-services, --probe-fs    host probes
//     --probe-dpi       the process DPI awareness (per-monitor v2) and the primary monitor's size; no game files
//     --probe-gfx-abi   NVN object layouts against nvn.h's reserved sizes; needs no game files
//     --probe-nvn, --probe-nvn-tex, --probe-window, --probe-shader, --probe-vkmem, --probe-vkexec    graphics probes
//     --probe-racesnap  the run-ahead race-refresh scenario (shadow storage; skips without TOTK_SHADOW)
//     --probe-astc      the compute ASTC decoder against astc_decode_ldr; needs no game files
//     --probe-movie     host VP9 movie::Decoder on one RomFS movie; skips without game data
//     --boot            run the game to the first NVN call
//     --seconds S       run the game (implies --boot's start-up) until the world clock (game time since the loaded
//                       save's first frame) passed S seconds, then exit 0 at that present
//     --shot PNG        with --seconds: save that frame; env TOTK_GPU=null|vulkan selects the back end
//     (no mode)         run the game
//
// Also here: the runtime services the generated code calls besides rt_dispatch and rt_svc (rt_brk, rt_udf,
// rt_ticks, the function profiler hook), logging, SHA-256, and the crash reporter (a vectored exception handler that
// names the lifted function, the guest registers and the guest frame-pointer chain).
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "photo.h"
#include "platform/platform.h"
#include "sha256.h"

extern void vk_pipeline_save(void);   // the save sequence (vk.h is heavy; this is its only user here)

#define MAX_MODULES 16

// ---- logging, tracing, hashing
unsigned rt_trace;

// When enabled, a game run whose stderr is not a file also writes logs\totk.log next to pokinative.exe; run_game.py and
// `2> file` keep their own file. Each logging-enabled start moves earlier logs to totk.1.log .. totk.4.log. A file stops
// at 64 MiB (TOTK_TRACE can write that much). Lines from before log_open wait in a static buffer: mem_init runs first
// so that nothing else lands in the guest address space, and an earlier open would put the CRT's heap there.
#define LOG_KEEP 5
#define LOG_CAP (64ull << 20)
enum { LOG_EARLY, LOG_FILE, LOG_OFF };
static int g_log_state;
static PlatAppend *g_log_file;
static char g_log_path[PLAT_PATH_MAX * 3];
static char g_log_early[32768];
static size_t g_log_early_n;
static uint64_t g_log_bytes;
static PlatMutex g_log_open_lock = PLAT_MUTEX_INIT;
static int g_log_open_ready, g_log_open_attempted;
static int g_log_cfg_ready, g_log_cfg_enabled = 1;
static unsigned g_log_cfg_version;

static int log_enabled(void) {
    if (!__atomic_load_n(&g_log_cfg_ready, __ATOMIC_ACQUIRE)) return cfg_bool("TOTK_LOGGING");
    unsigned version = cfg_version();
    if (version != __atomic_load_n(&g_log_cfg_version, __ATOMIC_ACQUIRE)) {
        int enabled;
        unsigned after;
        do {
            version = cfg_version();
            enabled = cfg_bool("TOTK_LOGGING");
            after = cfg_version();
        } while (version != after);
        __atomic_store_n(&g_log_cfg_enabled, enabled, __ATOMIC_RELEASE);
        __atomic_store_n(&g_log_cfg_version, version, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&g_log_cfg_enabled, __ATOMIC_ACQUIRE);
}

static void log_config_init(void) {
    unsigned version;
    int enabled;
    do {
        version = cfg_version();
        enabled = cfg_bool("TOTK_LOGGING");
    } while (version != cfg_version());
    __atomic_store_n(&g_log_cfg_enabled, enabled, __ATOMIC_RELEASE);
    __atomic_store_n(&g_log_cfg_version, version, __ATOMIC_RELEASE);
    __atomic_store_n(&g_log_cfg_ready, 1, __ATOMIC_RELEASE);
}

static void log_open(int game);

static void log_ensure_file(void) {
    if (__atomic_load_n(&g_log_open_ready, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE) == LOG_OFF &&
        !__atomic_load_n(&g_log_open_attempted, __ATOMIC_ACQUIRE) && log_enabled())
        log_open(1);
}

void rt_log_raw(const char *p, size_t n) {
    fwrite(p, 1, n, stderr);
    int state = __atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE);
    if (state == LOG_EARLY) {
        size_t at = __atomic_fetch_add(&g_log_early_n, n, __ATOMIC_RELAXED);
        if (at + n <= sizeof g_log_early) memcpy(g_log_early + at, p, n);
    } else if (state == LOG_FILE) {
        uint64_t at = __atomic_fetch_add(&g_log_bytes, n, __ATOMIC_RELAXED);
        if (at + n <= LOG_CAP) {
            plat_append_write(g_log_file, p, n);
        } else if (at <= LOG_CAP) {   // the first write past the cap says so, once
            static const char cut[] = "[host] log: the file reached 64 MiB, the rest of this run goes to stderr only\n";
            plat_append_write(g_log_file, cut, sizeof cut - 1);
        }
    }
}

void rt_vlogf(const char *fmt, va_list ap) {
    char buf[2048];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n > 0) rt_log_raw(buf, n < (int)sizeof buf ? (size_t)n : sizeof buf - 1);
}

void rt_logf(const char *fmt, ...) {
    if (!log_enabled()) return;
    log_ensure_file();
    va_list ap;
    va_start(ap, fmt);
    rt_vlogf(fmt, ap);
    va_end(ap);
}

void rt_logf_force(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    rt_vlogf(fmt, ap);
    va_end(ap);
}

static void rt_logv(const char *fmt, va_list ap, int force) {
    if (!force && !log_enabled()) return;
    if (!force) log_ensure_file();
    char buf[2048];
    int n = snprintf(buf, sizeof buf, "[host] ");
    int k = vsnprintf(buf + n, sizeof buf - n - 1, fmt, ap);
    n = k < 0 ? n : n + k < (int)sizeof buf - 1 ? n + k : (int)sizeof buf - 2;
    buf[n++] = '\n';
    rt_log_raw(buf, n);
}

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    rt_logv(fmt, ap, 0);
    va_end(ap);
}

void rt_log_force(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    rt_logv(fmt, ap, 1);
    va_end(ap);
}

const char *rt_log_path(void) {
    return __atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE) == LOG_FILE ? g_log_path : NULL;
}

// Opens the log file once. If logging is off, drops the early buffer and can open lazily if the player enables it later.
static void log_open(int game) {
    char dir[PLAT_PATH_MAX * 3], from[PLAT_PATH_MAX * 3 + 16], to[PLAT_PATH_MAX * 3 + 16];
    char *cut = NULL;
    plat_mutex_lock(&g_log_open_lock);
    __atomic_store_n(&g_log_open_ready, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE) == LOG_FILE ||
        __atomic_load_n(&g_log_open_attempted, __ATOMIC_ACQUIRE)) {
        plat_mutex_unlock(&g_log_open_lock);
        return;
    }
    if (!game || !log_enabled()) {
        g_log_early_n = 0;
        __atomic_store_n(&g_log_state, LOG_OFF, __ATOMIC_RELEASE);
        if (!game) __atomic_store_n(&g_log_open_attempted, 1, __ATOMIC_RELEASE);
        plat_mutex_unlock(&g_log_open_lock);
        return;
    }
    __atomic_store_n(&g_log_open_attempted, 1, __ATOMIC_RELEASE);
    if (game && !plat_stderr_path(dir, sizeof dir) && plat_exe_path(dir, sizeof dir)) {
        cut = plat_last_sep(dir);
        char *f = strrchr(dir, '/');
        if (f > cut) cut = f;
    }
    if (cut && (size_t)(cut - dir) + sizeof "/logs" <= sizeof dir) {
        strcpy(cut, "/logs");
        plat_file_mkdir_p(dir);
        for (int i = LOG_KEEP - 1; i > 0; i--) {   // totk.3.log -> totk.4.log, ..., totk.log -> totk.1.log
            if (i > 1) snprintf(from, sizeof from, "%s/pokinative.%d.log", dir, i - 1);
            else snprintf(from, sizeof from, "%s/pokinative.log", dir);
            snprintf(to, sizeof to, "%s/pokinative.%d.log", dir, i);
            if (plat_file_exists(from)) plat_file_replace(from, to);
        }
        snprintf(g_log_path, sizeof g_log_path, "%s/pokinative.log", dir);
        g_log_file = plat_append_open(g_log_path);
    }
    if (!g_log_file) {
        __atomic_store_n(&g_log_state, LOG_OFF, __ATOMIC_RELEASE);
        plat_mutex_unlock(&g_log_open_lock);
        if (cut) fprintf(stderr, "[host] log: could not open %s; continuing on stderr\n", g_log_path);
#ifdef _WIN32
        if (getenv("POKINATIVE_WINDOWLESS")) plat_console_log_failure();
#endif
        return;
    }
    size_t n = __atomic_load_n(&g_log_early_n, __ATOMIC_RELAXED);
    if (n > sizeof g_log_early) n = sizeof g_log_early;
    plat_append_write(g_log_file, g_log_early, n);
    g_log_bytes = n;
    __atomic_store_n(&g_log_state, LOG_FILE, __ATOMIC_RELEASE);
    plat_mutex_unlock(&g_log_open_lock);
    if (log_enabled()) rt_log("log: %s", g_log_path);
}

// TOTK_PROCESS_PRIORITY=above (default) | normal: the game's Windows priority class. At normal, every background
// program (builds, browsers, capture tools) gets the same share of the CPU as the game's threads, and the 1% low
// frame rate falls. Above normal lets the game's threads run first, still below the system's own work.
// normal sets the Normal class (the old behavior, whatever class the game was started with). No effect on Linux.
static void apply_priority(void) {
    const char *e = cfg_get("TOTK_PROCESS_PRIORITY");
    int above = !e || !*e || !strcmp(e, "above") || !strcmp(e, "1");
    if (!above && strcmp(e, "normal") && strcmp(e, "0")) {
        rt_log("process priority: %s is not above or normal; left alone", e);
        return;
    }
    int r = plat_process_priority(above);
    rt_log("process priority: %s%s (TOTK_PROCESS_PRIORITY=normal turns it off)", above ? "above normal" : "normal",
           r ? ", refused by the system" : "");
}

static void parse_trace(void) {
    const char *e = cfg_get("TOTK_TRACE");   // no default: nothing is traced when unset
    if (!e) return;
    static const struct { const char *name; unsigned bit; } names[] = {
        {"svc", RT_TRACE_SVC}, {"host", RT_TRACE_HOSTCALL}, {"ipc", RT_TRACE_IPC}, {"fs", RT_TRACE_FS},
        {"gfx", RT_TRACE_GFX}, {"perf", RT_TRACE_PERF}, {"sched", RT_TRACE_SCHED}, {"audio", RT_TRACE_AUDIO},
        {"present", RT_TRACE_PRESENT}, {"all", ~0u}};
    for (const char *p = e; *p;) {
        size_t n = strcspn(p, ",");
        int known = 0;
        for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
            if (strlen(names[i].name) == n && !strncmp(p, names[i].name, n)) rt_trace |= names[i].bit, known = 1;
        if (!known && n) rt_log("TOTK_TRACE: unknown item '%.*s' (svc, host, ipc, fs, gfx, perf, sched, audio, present, all)", (int)n, p);
        p += n + (p[n] == ',');
    }
}

void rt_sha256(const void *p, size_t n, uint8_t out[32]) { sha256(p, n, out); }

// ---- configuration
static RtConfig cfg;
const RtConfig *rt_config(void) { return &cfg; }

// ---- runtime services the generated code calls (cpu.h)
// g_fnprof and fnprof_hit: runtime/coverage.c (TOTK_COVERAGE)

void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) {
    char at[128], lr[128];
    rt_fatal("brk #%#x at %s (lr %s)", imm, ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], lr, sizeof lr));
}

void rt_udf(Cpu *c, uint64_t pc) {
    char at[128], lr[128];
    // Run 126: the restored F5 world died at nnmem_nlib_debug_break (the nn::mem allocator's own
    // debug-break trap inside the modeled 3.2 GiB application pool - the same OOM budget whose
    // LimitReached probes the boot recovers from) ~25 s into a HEALTHY run: the game was presenting
    // frames and loading shader archives when an allocation the pool could not grant hit the trap.
    // The Break(0) clean-exit precedent (svc.c) applies: in a replaying world a guest debug break is
    // the game's own allocator bailing - log it, let the fault skip try (the born threads are armed),
    // and otherwise take the clean exit instead of killing the process.
    // bar330/331: the trap DECODED. pc sdk+0x318020 is the rt_udf STUB of nnmem_nlib_debug_break
    // (unimplemented in the lift - ANY reach trapped), reached via the GOT trampoline f_70055c63b0
    // (table slot 0x7005cde000+0xf88) from lr sdk+0x321d88 = sdk_0020.c:7573, the tail of
    // f_7005321c30 = TlsHeapCentral's FREE path: the freelist walk failed, the fail exit was about
    // to unwind the pointer into the heap's head slot - and the trap sat between the walk and the
    // HEAL (7574-7578: head reset + two zero writes). The fault skip longjmped OUT of the free path:
    // the heap lock on 0x1001 never released and the whole world wedged behind it (0x51, 0x8f-0x92,
    // 34 cv waiters). The call at 7573 is a plain C call - the stub body is 'rt_udf; return;' - so
    // RESUMING (returning to the caller) lets the allocator's own heal path run and the lock release
    // naturally. Gate on the break-continue knob: this is the same 'the game's own abort, log and
    // resume' contract as the SDK Break at svc.c:268.
    if (rewind_replaying() && rewind_break_continue() && pc == 0x7005318020ull) {
        static uint32_t heals;
        uint32_t hn = __atomic_fetch_add(&heals, 1u, __ATOMIC_RELAXED);
        if (hn < 8)
            rt_log("rewind: the allocator's debug break at %s (lr %s) - resuming into the free path's heal (#%u)",
                   ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], lr, sizeof lr), hn + 1);
        return;   // the stub returns; the caller (free path) heals the freelist and unlocks
    }
    if (rewind_replaying()) {
        rt_log("guest undefined instruction at %s (lr %s) - the replayed world's allocator or debug trap",
               ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], lr, sizeof lr));
        // The review #16 (LOW 3): a BRK/rt_udf fault leaves NO memory-access evidence - zero the
        // pop instrument's stash so the pump's verdict line does not print the PREVIOUS fault's
        // address as this trap's (run280's "reading address 0" was exactly that stale read).
        rt_fault_addr = 0;
        rt_fault_access = -1;
        if (kern_rewind_fault_recover(c)) return;   // takes the longjmp; unreachable when it skips
        rt_log("rewind: no fault guard on the trap - the replayed world's run ends cleanly");
        fs_save_flush();
        romfs_warmup_save();
        vk_pipeline_save();
        prof_write();
        fflush(NULL);
        plat_exit(0);
    }
    rt_fatal("undefined instruction at %s (lr %s)", ldr_describe(pc, at, sizeof at),
             ldr_describe(c->x[30], lr, sizeof lr));
}

// CNTPCT_EL0: the Switch counter runs at 19.2 MHz. The scale is set before main, so no thread reads it half written.
static PlatScale tick_scale;

__attribute__((constructor)) static void tick_scale_init(void) { tick_scale = plat_scale(19200000u, plat_counter_hz()); }

uint64_t rt_ticks(void) { return plat_scaled(tick_scale, plat_counter()); }

// ---- crash reporter
typedef struct { uintptr_t host; uint64_t guest; } FnRev;
static FnRev *fn_rev;
static uint64_t fn_rev_n;

static int by_host(const void *a, const void *b) {
    uintptr_t x = ((const FnRev *)a)->host, y = ((const FnRev *)b)->host;
    return x < y ? -1 : x > y;
}

// The lifted function that contains a host code address, by the nearest function start below it; 0 outside the lifted
// code.
static uint64_t lifted_function(uintptr_t rip) {
    if (!fn_rev) {
        static RtModule mods[MAX_MODULES];
        int n = rt_linked_modules(mods, MAX_MODULES);
        uint64_t total = 0;
        for (int i = 0; i < n; i++) total += mods[i].count;
        fn_rev = malloc((total ? total : 1) * sizeof *fn_rev);
        if (!fn_rev) return 0;
        for (int i = 0; i < n; i++)
            for (uint64_t k = 0; k < mods[i].count; k++)
                fn_rev[fn_rev_n++] = (FnRev){(uintptr_t)mods[i].fns[k], mods[i].addrs[k]};
        qsort(fn_rev, fn_rev_n, sizeof *fn_rev, by_host);
    }
    // The lifted code is one range with the host code outside it (kernel.c ap_init checks that); an address above the
    // last function start is taken for host code, which costs only the last function's body.
    if (!fn_rev_n || rip > fn_rev[fn_rev_n - 1].host) return 0;
    uint64_t lo = 0, hi = fn_rev_n;
    while (lo < hi) {
        uint64_t mid = (lo + hi) / 2;
        if (fn_rev[mid].host <= rip) lo = mid + 1;
        else hi = mid;
    }
    return lo ? fn_rev[lo - 1].guest : 0;
}

uint64_t rt_lifted_function(uintptr_t rip) { return lifted_function(rip); }

static int readable(uint64_t a, uint64_t n) { return plat_mem_readable(a, n); }

volatile uint64_t rt_fault_addr;
volatile int rt_fault_access = -1;

// bar355: the folded-bit photograph at the host crash. run354-a's killer FATAL read
// 0x56156d720 inside TlsHeapCentral::WalkAllocatedPtrs_ - ONE bit off the live arena
// word of its bar349-a twin (x10 = 0x56156d720, x11 = 0x5e156d000: a node at +0x720
// whose arena nibble folded 0xe -> 0x6, bit 27 cleared). A pointer that dies while a
// single flipped bit turns it into the running address names a poisoned store, not a
// freed object. The photo names the registers that carry the fault address, and for an
// unreadable fault address tries the single-bit cures both ways: every candidate that
// maps is the word the pointer SHOULD have named, and its capture verdict says whether
// the fold predates the capture or the live rerun wrote it - the follow-up write watch
// (bar356) would hunt the folding store by exactly that address. Pure log, guarded
// reads only (the bar348 warranty), fires only inside the existing guest-thread FATAL
// path - a handful of shots per run, bounded at 8 candidate photos per fault.
static void crash_fold_photo(const PlatCrash *x, const Cpu *c) {
    if (!x->addr) return;
    for (int r = 0; r <= 30; r++)
        if (c->x[r] == x->addr)
            rt_logf("  bar355 fold: x%d carries the fault address %#llx\n", r,
                    (unsigned long long)x->addr);
    if (readable(x->addr, 8)) return;  // the address maps: a plain poison-word fault, nothing folded
    for (int b = 0, bits = 0; b < 64 && bits < 8; b++) {
        uint64_t cand[2] = {x->addr | (1ull << b), x->addr & ~(1ull << b)};
        for (int d = 0; d < 2; d++) {
            if (cand[d] == x->addr || !readable(cand[d], 32)) continue;
            bits++;
            uint8_t live[32];
            memcpy(live, (const void *)(uintptr_t)cand[d], sizeof live);
            uint8_t cap[32];
            int cov = mem_rewind_capture_read(cand[d], cap, sizeof cap);
            rt_logf("  bar355 fold: %#llx | %s bit %d = %#llx (readable: the pointer's origin)\n",
                    (unsigned long long)x->addr, d ? "clear" : "set", b, (unsigned long long)cand[d]);
            rt_logf("  bar355 fold: origin %#llx - %s\n", (unsigned long long)cand[d],
                    cov ? (memcmp(live, cap, sizeof cap) ? "DIFFERS from the capture"
                                                         : "SAME as the capture")
                        : "the capture does not cover the address");
            if (cov && memcmp(live, cap, sizeof cap)) {
                char hex[80];
                int o = 0;
                for (int i = 0; i < 32; i++)
                    o += snprintf(hex + o, sizeof hex - (size_t)o, "%s%02x", i % 8 ? "" : " ", live[i]);
                rt_logf("  bar355 fold: origin live:     %s\n", hex);
                o = 0;
                for (int i = 0; i < 32; i++)
                    o += snprintf(hex + o, sizeof hex - (size_t)o, "%s%02x", i % 8 ? "" : " ", cap[i]);
                rt_logf("  bar355 fold: origin captured: %s\n", hex);
            }
        }
    }
}

static void crash_handler(const PlatCrash *x) {
    static volatile int32_t busy;
    if (plat_xchg32(&busy, 1)) {
        // Run 134: the silent park held the kernel lock forever when this crasher had faulted inside
        // a kernel critical section - it never printed, never reached the recover's G-release, and
        // every kernel user starved (the heartbeat went blind for 82 rounds, the first crasher hung
        // in its redo behind the wedge). The recover releases the faulting thread's own holding
        // armed or not, and an armed thread resumes through the fault skip instead of parking.
        rt_logf_force("FATAL: a concurrent crasher parks (the first report continues)\n");
        kern_rewind_fault_recover(kern_cpu());
        for (;;) plat_sleep_ms(1000);   // an unarmed crasher parks: the first print completes and the
    }                                   // process dies at its re-fault - an exit here would cut the report
    char d[160];
    uintptr_t rip = x->rip;
    rt_logf_force("FATAL: %s (%#x) at host %p (pokinative+%#llx)", x->what, x->code, (void *)rip,
                  (unsigned long long)x->offset);
    if (x->access >= 0)
        rt_logf_force(", %s address %#llx", x->access == 1 ? "writing" : x->access == 8 ? "executing" : "reading",
                      (unsigned long long)x->addr);
    rt_log_raw("\n", 1);
    uint64_t f = lifted_function(rip);
    if (f) rt_logf_force("  in lifted function f_%llx = %s\n", (unsigned long long)f,
                         ldr_describe(f, d, sizeof d));
    rt_logf_force("  thread id %#x%s\n", kern_thread_debug_id(),
                  kern_thread_debug_id() ? "" : " (no guest context: a host thread)");
    if (x->thread[0]) rt_logf_force("  thread name '%s'\n", x->thread);
    for (int i = 0; i < x->nframes; i++) {   // the host call chain (Windows abort frames, Linux faults)
        uint64_t g = lifted_function(x->frames[i]);
        rt_logf_force("  host frame %2d: pokinative+%#llx", i, (unsigned long long)(x->frames[i] - (rip - x->offset)));
        if (g) rt_logf_force(" in lifted function f_%llx", (unsigned long long)g);
        rt_log_raw("\n", 1);
    }
    Cpu *c = kern_cpu();
    if (c) {
        for (int i = 0; i < 31; i++)
            rt_logf_force("  x%-2d %016llx%s", i, (unsigned long long)c->x[i], i % 4 == 3 ? "\n" : "");
        rt_logf_force("  sp  %016llx\n  pc  %016llx  lr %s\n", (unsigned long long)c->sp,
                      (unsigned long long)c->pc, ldr_describe(c->x[30], d, sizeof d));
        uint64_t fp = c->x[29];
        for (int n = 0; n < 32 && fp && !(fp & 7) && readable(fp, 16); n++) {
            uint64_t next = LD64(fp), lr = LD64(fp + 8);
            rt_logf_force("  guest frame %2d: %s\n", n, ldr_describe(lr, d, sizeof d));
            if (next <= fp || next - fp > (64u << 20)) break;
            fp = next;
        }
        // The fault address's memory state: RESERVED-but-uncommitted names our commit gap, FREE names a
        // pointer the game computed past its reservations; committed states name a stale mapping.
        if (x->addr) {
            uint64_t end = 0;
            int st = plat_mem_state(x->addr, x->addr + (1ull << 32), &end);
            const char *names[] = { "free (not reserved by us)", "reserved (uncommitted)", "none (guard)",
                                    "read-only", "read-write" };
            rt_logf("  fault address %#llx: %s through %#llx\n", (unsigned long long)x->addr, names[st + 2],
                    (unsigned long long)end);
            mem_alias_fault_info(x->addr);
        }
        // bar335: the read-0 class (the pump's NULL-deref signature) crashed with
        // x0/x19 unreported because the whole holder dump sat inside the nonzero
        // addr gate - hoist the register-object evidence out; only the fault
        // address probes need a real addr.
        {
            const RtGuestLayout *lay = mem_layout();
            rt_logf("  guest memory: heap %#llx+%#llx, alias %#llx+%#llx, pool %#llx\n",
                    (unsigned long long)lay->heap.base, (unsigned long long)lay->heap.size,
                    (unsigned long long)lay->alias.base, (unsigned long long)lay->alias.size,
                    (unsigned long long)lay->pool);
            for (int r = 0; r < 2; r++) {   // the allocator object lives in a register; dump what reads
                uint64_t a = c->x[r ? 19 : 0];
                if (!a || !readable(a, 32)) continue;
                const uint8_t *p = (const uint8_t *)(uintptr_t)a;
                char hex[80];
                int o = 0;
                for (int i = 0; i < 32; i++) o += snprintf(hex + o, sizeof hex - (size_t)o, "%s%02x", i % 8 ? "" : " ", p[i]);
                rt_logf("  object at x%d %#llx: %s\n", r ? 19 : 0, (unsigned long long)a, hex);
                // TOTK_REWIND_EVIDENCE: the same 32 bytes from the capture buffer - the restore's
                // source of truth. Same => the NULL was captured (the capture is the bug's origin);
                // DIFF => the restored world moved it after the apply (the rebirth/rerun wrote it).
                uint8_t cap[32];
                int cov = mem_rewind_capture_read(a, cap, sizeof cap);
                const char *verdict = cov ? (memcmp(p, cap, sizeof cap) ? "DIFFERS from the capture"
                                                                        : "SAME as the capture")
                                          : "the capture does not cover the address";
                rt_logf("  capture at x%d: %s\n", r ? 19 : 0, verdict);
                if (cov && memcmp(p, cap, sizeof cap)) {
                    int o2 = 0;
                    for (int i = 0; i < 32; i++)
                        o2 += snprintf(hex + o2, sizeof hex - (size_t)o2, "%s%02x", i % 8 ? "" : " ", cap[i]);
                    rt_logf("  capture bytes:  %s\n", hex);
                }
                // bar342: the top-level verdicts came back SAME (bar341) - the NULL sits one
                // dereference deeper. Chase every qword of the held object as a pointer: dump
                // the child bytes, compare them against the capture, name the first differing
                // word offset. A 0 word in a covered child = the localized zeroed field.
                for (int w = 0; w < 4; w++) {
                    uint64_t c2 = LD64(a + w * 8);
                    if (!c2 || !readable(c2, 32)) continue;
                    uint8_t live2[32];
                    memcpy(live2, (const void *)(uintptr_t)c2, sizeof live2);
                    uint8_t cap2[32];
                    int cov2 = mem_rewind_capture_read(c2, cap2, sizeof cap2);
                    int diff = -1;
                    if (cov2)
                        for (int i = 0; i < 32; i += 4)
                            if (memcmp(live2 + i, cap2 + i, 4)) { diff = i; break; }
                    rt_logf("  deref x%d+%#04x -> %#llx: %s\n", r ? 19 : 0, w * 8,
                            (unsigned long long)c2, cov2 ? (diff < 0 ? "SAME as the capture"
                            : "DIFFERS") : "the capture does not cover the child");
                    if (cov2 && diff >= 0) {
                        int o3 = 0;
                        for (int i = 0; i < 32; i++)
                            o3 += snprintf(hex + o3, sizeof hex - (size_t)o3, "%s%02x", i % 8 ? "" : " ", live2[i]);
                        rt_logf("  live child first diff at %#x:   %s\n", diff, hex);
                        o3 = 0;
                        for (int i = 0; i < 32; i++)
                            o3 += snprintf(hex + o3, sizeof hex - (size_t)o3, "%s%02x", i % 8 ? "" : " ", cap2[i]);
                        rt_logf("  capture child first diff at %#x: %s\n", diff, hex);
                    }
                }
            }
        }
        // bar355: the folded-bit photograph - a fault address one bit off a mapped
        // word names the poisoned store that wrote it (see crash_fold_photo).
        crash_fold_photo(x, c);
        // The pc sampler's histograms at the moment of the crash: what every sampled thread was running
        // when the guest died, with the frame chains. Lock-free (see kern_pc_report_crash), and it logs
        // through the same channel as everything above.
        kern_pc_report_crash();
        if (rt_trace & RT_TRACE_HOSTCALL) hostfn_report();
    } else {
        rt_logf_force("  not on a guest thread\n");
    }
    fflush(stderr);
    // The pop-fault instrument: the pump's setjmp catch reads the last fault's access address - stash
    // it before the recover's longjmp erases the context (the Cpu carries pc/regs but not si_addr).
    rt_fault_addr = x->addr;
    rt_fault_access = x->access;
    if (c && rewind_fault_skip_active()) {
        plat_xchg32(&busy, 0);   // the skip keeps the process alive - the next fault must print again
        kern_rewind_fault_recover(c);   // longjmps to the thread's guarded dispatch; returns only unarmed
    }
    plat_exit(71);
}

// ---- self-test: layout, dispatch table, host-function registry, without game files
static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: " __VA_ARGS__); putchar('\n'); } } while (0)

static double now_s(void) { return (double)plat_now_ns() / 1e9; }

static volatile int host_probe_hits;
static void host_probe(Cpu *c) { host_probe_hits++; c->x[0] = 42; }

// The instruction set extensions this build was compiled with (tools/cpu_march.py) must be present on the CPU it runs
// on: each one the compiler defined is checked.
#if defined(__x86_64__) || defined(_M_X64)
static void cpu_need(char *used, char *missing, size_t cap, const char *feat, int has) {
    size_t u = strlen(used), m = strlen(missing);
    snprintf(used + u, cap - u, "%s%s", u ? " " : "", feat);
    if (!has) snprintf(missing + m, cap - m, " %s", feat);
}
#endif

static void check_cpu(void) {
#if defined(__x86_64__) || defined(_M_X64)
    __builtin_cpu_init();
    char used[160] = "", missing[160] = "";
#if defined(__SSE4_2__)
    cpu_need(used, missing, sizeof used, "sse4.2", __builtin_cpu_supports("sse4.2"));
#endif
#if defined(__POPCNT__)
    cpu_need(used, missing, sizeof used, "popcnt", __builtin_cpu_supports("popcnt"));
#endif
#if defined(__AVX__)
    cpu_need(used, missing, sizeof used, "avx", __builtin_cpu_supports("avx"));
#endif
#if defined(__AVX2__)
    cpu_need(used, missing, sizeof used, "avx2", __builtin_cpu_supports("avx2"));
#endif
#if defined(__FMA__)
    cpu_need(used, missing, sizeof used, "fma", __builtin_cpu_supports("fma"));
#endif
#if defined(__BMI2__)
    cpu_need(used, missing, sizeof used, "bmi2", __builtin_cpu_supports("bmi2"));
#endif
    printf("cpu: built for %s: %s\n", used[0] ? used : "the x86-64 baseline", missing[0] ? "MISSING" : "present");
    if (missing[0]) printf("cpu: missing:%s\n", missing);
    CHECK(!missing[0], "the lifted code needs instructions this CPU lacks");
#elif defined(__aarch64__) || defined(__arm64__)
    printf("cpu: built for the ARM64 baseline: present\n");
#else
#error "Unsupported host architecture"
#endif
}

// Layout: ascending, no overlap, below 2^39, and inside the window mem_init reserved.
static void check_layout(void) {
    const RtLayoutEntry *lay = rt_layout;
    int n = rt_layout_count;
    printf("layout: %d modules\n", n);
    for (int i = 0; i < n; i++) {
        printf("  %-8s base %#llx  size %#10llx  end %#llx\n", lay[i].name, (unsigned long long)lay[i].base,
               (unsigned long long)lay[i].size, (unsigned long long)(lay[i].base + lay[i].size));
        CHECK(lay[i].size > 0, "%s has size 0", lay[i].name);
        CHECK(lay[i].base % 0x10000 == 0, "%s base is not 64 KiB aligned", lay[i].name);
        CHECK(lay[i].base + lay[i].size <= RT_KERNEL_BASE, "%s reaches into the kernel region", lay[i].name);
        if (i) {
            CHECK(lay[i].base > lay[i - 1].base, "%s base is not above %s", lay[i].name, lay[i - 1].name);
            CHECK(lay[i - 1].base + lay[i - 1].size <= lay[i].base, "%s overlaps %s", lay[i - 1].name, lay[i].name);
        }
        uint64_t end;
        int ours = plat_mem_state(lay[i].base, lay[i].base + 1, &end) == PLAT_MEM_RESERVED;
        CHECK(ours, "%s is not inside the reserved module window", lay[i].name);
    }
    const RtGuestLayout *g = mem_layout();
    printf("guest memory: aslr %#llx+%#llx stack %#llx heap %#llx alias %#llx+%#llx kernel %#llx host functions %#llx\n",
           (unsigned long long)g->aslr.base, (unsigned long long)g->aslr.size, (unsigned long long)g->stack.base,
           (unsigned long long)g->heap.base, (unsigned long long)g->alias.base, (unsigned long long)g->alias.size,
           (unsigned long long)g->kernel.base, (unsigned long long)g->hostfn.base);
    CHECK(g->alias.base + g->alias.size <= lay[0].base && g->heap.base + g->heap.size <= g->alias.base,
          "guest regions overlap");
}

// Every function start dispatches to its own function. The word after a start (unless that is a start too), a
// misaligned address and the word below the module dispatch to nothing.
static void check_modules(const RtModule *mods, int n) {
    uint64_t total = 0;
    for (int i = 0; i < n; i++) {
        const RtModule *m = &mods[i];
        const RtLayoutEntry *l = NULL;
        for (int k = 0; k < rt_layout_count; k++)
            if (!strcmp(rt_layout[k].name, m->name)) l = &rt_layout[k];
        CHECK(l && l->base == m->base && l->size == m->size, "%s: linked base/size differ from the layout", m->name);

        uint64_t bad = 0, bad_neg = 0;
        for (uint64_t k = 0; k < m->count; k++) {
            uint64_t a = m->addrs[k];
            if (rt_dispatch_lookup(a) != m->fns[k] && bad++ < 5)
                printf("  FAIL: %s_fn_addrs[%llu] %#llx does not dispatch to its function\n", m->name,
                       (unsigned long long)k, (unsigned long long)a);
            int next_is_start = k + 1 < m->count && m->addrs[k + 1] == a + 4;
            if ((!next_is_start && rt_dispatch_lookup(a + 4)) || rt_dispatch_lookup(a + 2)) bad_neg++;
        }
        if (rt_dispatch_lookup(m->base - 4)) bad_neg++;
        failures += bad > 0;
        CHECK(!bad_neg, "%s: %llu addresses that are not function starts dispatch to a function", m->name,
              (unsigned long long)bad_neg);
        uint64_t lo = m->count ? m->addrs[0] : 0, hi = m->count ? m->addrs[m->count - 1] : 0;
        printf("  %-8s %8llu functions, first %#llx, last %#llx: %s\n", m->name, (unsigned long long)m->count,
               (unsigned long long)lo, (unsigned long long)hi, bad || bad_neg ? "FAIL" : "ok");
        total += m->count;
    }
    printf("  total    %8llu functions\n", (unsigned long long)total);
}

static void bench(const RtModule *mods, int n) {
    uint64_t total = 0, sink = 0;
    double t0 = now_s();
    for (int i = 0; i < n; i++) {
        for (uint64_t k = 0; k < mods[i].count; k++) sink += (uintptr_t)rt_dispatch_lookup(mods[i].addrs[k]);
        total += mods[i].count;
    }
    double dt = now_s() - t0;
    __asm__ volatile("" ::"r"(sink));
    if (total) printf("lookup: %.1f ns per function start (address order)\n", dt * 1e9 / (double)total);
}

// Memory SVCs without modules: heap, physical memory in the alias region, a stack move, QueryMemory, GetInfo.
static void check_memory(void) {
    const RtGuestLayout *g = mem_layout();
    RtMemoryInfo q;
    uint64_t heap = 0, v = 0;
    int before = failures;
    CHECK(mem_set_heap_size(0x400000, &heap) == 0 && heap == g->heap.base, "SetHeapSize 4 MiB");
    memset((void *)(uintptr_t)heap, 0xAB, 0x400000);
    mem_query(heap + 0x1000, &q);
    CHECK(q.base == heap && q.size == 0x400000 && q.state == 5 && q.perm == 3, "QueryMemory on the heap");
    CHECK(mem_set_heap_size(0x300000, &heap) != 0, "SetHeapSize accepts a size that is not a 2 MiB multiple");

    uint64_t a = g->alias.base + 0x100000;
    CHECK(mem_map_physical(a, 0x10000) == 0, "MapPhysicalMemory");
    ST64(a + 0x8000, 0x1234);
    CHECK(mem_map_physical(a - 0x4000, 0x20000) == 0 && LD64(a + 0x8000) == 0x1234,
          "MapPhysicalMemory over a mapped range lost its contents");
    mem_query(a, &q);
    CHECK(q.base == a - 0x4000 && q.size == 0x20000 && q.state == 5, "QueryMemory on mapped alias pages");
    mem_info(7, &v);
    CHECK(v == 0x400000 + 0x20000, "GetInfo 7 (used memory) %#llx", (unsigned long long)v);

    uint64_t stack = g->stack.base + 0x100000;
    ST64(a + 8, 0x99);
    CHECK(mem_map(stack, a, 0x4000) == 0 && LD64(stack + 8) == 0x99, "MapMemory alias -> stack did not copy");
    ST64(stack + 0x10, 0x5678);
    mem_query(stack, &q);
    CHECK(q.base == stack && q.size == 0x4000 && q.state == 0xB, "QueryMemory on a moved stack");
    mem_query(a, &q);
    CHECK(q.base == a && q.state == 5 && q.perm == 0, "QueryMemory on a moved stack's source");
    CHECK(mem_unmap_physical(a, 0x4000) != 0, "UnmapPhysicalMemory under a moved stack");
    CHECK(mem_unmap(stack, a, 0x4000) == 0 && LD64(a + 0x10) == 0x5678, "UnmapMemory did not copy the stack back");

    CHECK(mem_unmap_physical(a - 0x4000, 0x20000) == 0, "UnmapPhysicalMemory");
    mem_query(a, &q);
    CHECK(q.state == 0 && q.base == g->alias.base && q.size == g->alias.size, "QueryMemory on the free alias region");
    CHECK(mem_map_physical(a, 0x1000) == 0 && LD64(a + 0x10) == 0 && mem_unmap_physical(a, 0x1000) == 0,
          "remapped physical memory is not zeroed");
    CHECK(mem_map_physical(a, (g->pool + 0x1fff) & ~0xfffull) == 0x10801, "MapPhysicalMemory beyond the pool is not LimitReached");
    mem_query(RT_HOSTFN_BASE + 0x40, &q);
    CHECK(q.state == 0x10 && q.base == RT_HOSTFN_BASE, "QueryMemory on the host-function window");
    mem_query(g->alias.base + g->alias.size + 0x1000, &q);
    CHECK(q.state == 3 && q.base == g->alias.base + g->alias.size, "QueryMemory on host memory");
    CHECK(mem_set_heap_size(0, &heap) == 0, "SetHeapSize 0");
    printf("memory: heap, physical memory, stack move, QueryMemory, GetInfo: %s\n", failures > before ? "FAIL" : "ok");
}

// The photo file name (photo.h): pokinative_YYYY-MM-DD_HH-MM-SS.png, a digit at every X.
static int photo_name_ok(const char *path) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (strncmp(name, "pokinative_", 11)) return 0;
    static const char shape[] = "XXXX-XX-XX_XX-XX-XX.png";
    const char *s = name + 11;
    if (strlen(s) != sizeof shape - 1) return 0;
    for (size_t i = 0; shape[i]; i++)
        if (shape[i] == 'X' ? (s[i] < '0' || s[i] > '9') : s[i] != shape[i]) return 0;
    return 1;
}

static int selftest(void) {
    static RtModule mods[MAX_MODULES];
    int n = rt_linked_modules(mods, MAX_MODULES);

    check_cpu();
    check_layout();
    uint64_t probe = hostfn_register("<selftest probe>", host_probe);

    double t0 = now_s();
    hostfn_seal();
    double dt = now_s() - t0;
    RtDispatchStats s = rt_dispatch_stats();
    printf("dispatch: %d modules linked, table covers %#llx-%#llx: %llu slots, %.1f MiB reserved, built in %.0f ms\n",
           n, (unsigned long long)s.lo, (unsigned long long)s.hi, (unsigned long long)s.slots,
           (double)s.table_bytes / (1 << 20), dt * 1e3);
    check_modules(mods, n);
    CHECK(s.functions > 0, "no functions linked");
    Cpu *c = plat_aligned_alloc(sizeof(Cpu), 64);
    memset(c, 0, sizeof *c);
    uint64_t r = rt_call(c, probe, 1, (uint64_t)7);
    CHECK(rt_dispatch_lookup(probe) && r == 42 && host_probe_hits == 1 && c->x[30] == 0,
          "a registered host function does not dispatch through rt_call");
    CHECK(!rt_dispatch_lookup(probe + 16), "an unregistered host-function address dispatches");
    CHECK(rt_dispatch_lookup(RT_RET_HOST), "the rt_call return sentinel is not registered");
    plat_aligned_free(c);
    CHECK(data_patch_script_step_selftest() == 0, "SCRIPT_STEP does not patch overlay constants across read boundaries");
    CHECK(cmd_camera_selftest(), "camera attachment distinguishes a copied world position from a local offset");
    bench(mods, n);

    void *k1 = mem_kernel_alloc(0x200, 16), *k2 = mem_kernel_alloc(0x2000, 0x1000);
    CHECK((uintptr_t)k1 - RT_KERNEL_BASE < RT_KERNEL_SIZE && !((uintptr_t)k2 & 0xFFF) && k1 != k2,
          "kernel-region allocation");
    mem_kernel_free(k1, 0x200);
    CHECK(mem_kernel_alloc(0x200, 16) == k1, "a freed kernel-region block is not reused");
    check_memory();
    int rw_err = mem_rewind_test();
    CHECK(rw_err == 0, "the rewind snapshot/restore round-trip (memory.c) (code %d)", rw_err);
    int st_err = mem_stack_test();
    CHECK(st_err == 0, "the withheld-span contract (memory.c) (code %d)", st_err);
    CHECK(rt_crc32(NULL, 0, 123) == 123, "empty CRC preserves the seed");
    CHECK(rt_crc32("123456789", 9, 0) == 0xcbf43926u, "snapshot CRC-32 check value");
    CHECK(rt_crc32("23456789", 8, rt_crc32("1", 1, 0)) == 0xcbf43926u,
          "chunked snapshot CRC-32");
    int sync_err = kern_sync_test();
    CHECK(sync_err == 0, "the sync-wake contract (kernel.c) (code %d)", sync_err);

    // The photo album (photo.h): one present consumes the request, and the file name is the local time of the save,
    // so two photos in the same second share a name and the latest one wins. The folder here is a scratch one in
    // the system's temporary directory; the file the test writes stands for the photo a present saves.
    CHECK(!rt_photo_pending(), "no photo is pending without a request");
    rt_photo_request();
    CHECK(rt_photo_pending() && !rt_photo_pending(), "one present consumes the photo request");
    char pdir[PLAT_PATH_MAX], pdir_got[PLAT_PATH_MAX], p1[PLAT_PATH_MAX], p2[PLAT_PATH_MAX];
    if (plat_temp_dir(pdir, sizeof pdir)) {
        strncat(pdir, "/pokinative-photo-selftest", sizeof pdir - strlen(pdir) - 1);
        plat_setenv("TOTK_PHOTOS_DIR", pdir);
        rt_photo_dir(pdir_got, sizeof pdir_got);
        CHECK(!strcmp(pdir_got, pdir), "TOTK_PHOTOS_DIR chooses the photo folder");
        rt_photo_path(pdir, p1, sizeof p1);
        CHECK(photo_name_ok(p1), "a photo file is named pokinative_YYYY-MM-DD_HH-MM-SS.png for the local time");
        plat_file_write(p1, "", 1);   // the present wrote its photo
        rt_photo_path(pdir, p2, sizeof p2);
        CHECK(!strcmp(p1, p2), "a photo in the same second takes the same name: the latest one wins");
        plat_fs_unlink(p1);
        plat_setenv("TOTK_PHOTOS_DIR", NULL);
    }
    char pics[PLAT_PATH_MAX];
    int have_pics = plat_pictures_dir(pics, sizeof pics);
    rt_photo_dir(pdir_got, sizeof pdir_got);
    if (have_pics) CHECK(!strcmp(pdir_got, pics), "the photo folder default is the system's picture folder");
    else CHECK(strstr(pdir_got, "photos"), "without a system picture folder the photos go beside the saves");

    float used, total, proc;
    plat_mem_info(&used, &total, &proc);
    if (proc >= 0) printf("process: working set %.0f MiB\n", proc);
    printf("selftest: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}

static int usage(const char *argv0) {
    fprintf(stderr, "usage: %s [--exefs DIR] [--romfs DIR] [--profile DIR] [--mod NAME] [--selftest | --probe-loader | "
                    "--probe-cfg | --probe-settings | --probe-audio | --probe-dpi | --probe-kernel | --probe-ipc | --probe-services | --probe-fs | --probe-gfx-abi | "
                    "--probe-nvn | --probe-nvn-tex | --probe-window | --probe-shader | --probe-vkmem | "
                    "--probe-hostnames | --probe-vkexec | --probe-astc | --probe-texup | --probe-hostfn | --probe-racesnap | --probe-movie | --prepare-shaders | --warm-shaders | --boot | --rewind-replay DIR | --seconds S [--shot PNG]]\n", argv0);
    return 2;
}

// Paths for a copied folder (tools/package_build.py). Per path: TOTK_EXEFS, TOTK_ROMFS, TOTK_PROFILE_DIR, else the
// folder next to pokinative.exe (exefs with main.npdm, romfs with romfs.bin, any profile folder) if it is there, else the
// build's own layout seen from pokinative.exe (game and profile above build/game: a moved folder keeps working when the
// game is started directly, without a launcher to pass the paths), else the path baked in at build time. A relative
// value is relative to pokinative.exe's folder.
static char pp_exefs[PLAT_PATH_MAX * 2], pp_romfs[PLAT_PATH_MAX * 2], pp_profile[PLAT_PATH_MAX * 2];

static const char *portable_path(const char *dir, const char *var, const char *sub, const char *must,
                                 const char *source_sub, char *out, size_t cap, const char *fallback) {
    const char *e = cfg_get(var);
    if (e && *e) {
        int abs_path = e[0] == '\\' || e[0] == '/' || e[1] == ':';
        if (abs_path) snprintf(out, cap, "%s", e);
        else snprintf(out, cap, "%s/%s", dir, e);
        return out;
    }
    char probe[PLAT_PATH_MAX * 3];
    const char *subs[2] = {sub, source_sub};
    for (int i = 0; i < 2; i++) {
        snprintf(out, cap, "%s/%s", dir, subs[i]);
        if (!must) {
            if (plat_dir_exists(out)) return out;   // the folder itself is the sign
            continue;
        }
        snprintf(probe, sizeof probe, "%s/%s", out, must);
        if (plat_file_exists(probe)) return out;
    }
    return fallback;
}

static void portable_paths(RtConfig *c) {
    char exe[PLAT_PATH_MAX * 2];
    int n = plat_exe_path(exe, sizeof exe);
    char *cut = n && n < sizeof exe ? plat_last_sep(exe) : NULL;
    if (!cut) return;
    *cut = 0;
    c->exefs = portable_path(exe, "TOTK_EXEFS", "exefs", "main.npdm", "../../game/extracted/update/exefs",
                             pp_exefs, sizeof pp_exefs, c->exefs);
    c->romfs = portable_path(exe, "TOTK_ROMFS", "romfs", "romfs.bin", "../../game/romfs",
                             pp_romfs, sizeof pp_romfs, c->romfs);
    c->profile = portable_path(exe, "TOTK_PROFILE_DIR", "profile", NULL, "../profile",
                               pp_profile, sizeof pp_profile, c->profile);
}

int main(int argc, char **argv) {
    mem_init();   // first: claim the guest address space before anything else can land there; reads totk.ini
    log_config_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    plat_crash_hook(crash_handler);
    parse_trace();
    apply_priority();
    prof_start();
    // Timed guest waits (kernel.c block_inner) sleep in whole milliseconds; at the default 15.6 ms tick a 1 ms wait
    // costs a full tick. TOTK_TIMER_1MS=0 keeps the default for comparison.
    if (cfg_bool("TOTK_TIMER_1MS")) plat_timer_1ms();
    cfg = (RtConfig){.exefs = rt_default_exefs, .romfs = rt_default_romfs, .profile = rt_default_profile,
                     .gpu = cfg_get("TOTK_GPU")};
    portable_paths(&cfg);   // command-line paths below still win
    if (cfg.gpu && strcmp(cfg.gpu, "null") && strcmp(cfg.gpu, "vulkan")) {
        rt_logf("TOTK_GPU must be null or vulkan, not '%s'\n", cfg.gpu);
        return 2;
    }
    const char *mode = NULL;
    for (int i = 1; i < argc; i++) {
        const char **path = !strcmp(argv[i], "--exefs") ? &cfg.exefs : !strcmp(argv[i], "--romfs") ? &cfg.romfs
                          : !strcmp(argv[i], "--profile") ? &cfg.profile : NULL;
        if (path) {
            if (++i == argc) return usage(argv[0]);
            *path = argv[i];
        } else if (!strcmp(argv[i], "--seconds")) {
            char *end;
            if (++i == argc) return usage(argv[0]);
            double s = strtod(argv[i], &end);
            if (*end || !(s > 0) || s > 1e6) return usage(argv[0]);
            cfg.seconds = s;
        } else if (!strcmp(argv[i], "--mod")) {   // a mod pack for this run only (TOTK_MOD_PACK; not written to the ini)
            if (++i == argc) return usage(argv[0]);
            plat_setenv("TOTK_MOD_PACK", argv[i]);
        } else if (!strcmp(argv[i], "--shot")) {
            if (++i == argc) return usage(argv[0]);
            cfg.shot = argv[i];
        } else if (!strcmp(argv[i], "--rewind-replay")) {
            if (++i == argc) return usage(argv[0]);
            plat_setenv("TOTK_REWIND_REPLAY", argv[i]);
        } else if (!mode && !strncmp(argv[i], "--", 2)) {
            mode = argv[i];
        } else {
            return usage(argv[0]);
        }
    }
    if (cfg.shot && !cfg.seconds) return usage(argv[0]);
    if (cfg.seconds && mode) return usage(argv[0]);
    log_open(!mode);
    if (!mode) {
#ifdef _WIN32
        plat_console_hide(cfg_bool("TOTK_HIDE_CONSOLE"));
#endif
        cfg.boot = cfg.seconds > 0;   // --seconds starts the game like --boot, with its checkpoints
        rt_boot();
        return 0;
    }
    if (!strcmp(mode, "--selftest")) return selftest();
    if (!strcmp(mode, "--probe-loader")) return probe_loader();
    if (!strcmp(mode, "--probe-cfg")) return probe_cfg();
    if (!strcmp(mode, "--probe-settings")) return probe_settings();
    if (!strcmp(mode, "--probe-audio")) return probe_audio();
#ifdef _WIN32
    if (!strcmp(mode, "--probe-dpi")) return probe_dpi();   // the Win32 DPI awareness of totk.manifest
#endif
    if (!strcmp(mode, "--probe-kernel")) return probe_kernel();
    if (!strcmp(mode, "--probe-ipc")) return probe_ipc();
    if (!strcmp(mode, "--probe-services")) return probe_services();
    if (!strcmp(mode, "--probe-fs")) return probe_fs();
    if (!strcmp(mode, "--probe-gfx-abi")) return probe_gfx_abi();
    if (!strcmp(mode, "--probe-nvn")) return probe_nvn();
    if (!strcmp(mode, "--probe-nvn-tex")) return probe_nvn_tex();
    if (!strcmp(mode, "--probe-window")) return probe_window();
    if (!strcmp(mode, "--probe-shader")) return probe_shader();
    if (!strcmp(mode, "--probe-vkmem")) return probe_vkmem();
    if (!strcmp(mode, "--probe-vkexec")) return probe_vkexec();
    if (!strcmp(mode, "--probe-astc")) return probe_astc();
    if (!strcmp(mode, "--probe-vkdevice")) return probe_vkdevice();
    if (!strcmp(mode, "--probe-texup")) return probe_texup();
    if (!strcmp(mode, "--probe-hostfn")) return probe_hostfn();
    if (!strcmp(mode, "--probe-hostnames")) {
        hostfn_seal();
        for (unsigned i = 0; i < 4096; i++) {
            uint64_t a = RT_HOSTFN_BASE + 16ull * i;
            const char *nm = hostfn_name(a);
            if (!nm) break;
            if (i % 8 == 0) printf("slot %04x-%x:\n", i, i + 7 > 4096 ? 4095 : i + 7);
            printf("  %04x %s\n", i, nm);
        }
        return 0;
    }
    if (!strcmp(mode, "--probe-racesnap")) return probe_racesnap();
    if (!strcmp(mode, "--probe-movie")) return probe_movie();
    if ((!strcmp(mode, "--prepare-shaders") || !strcmp(mode, "--warm-shaders")) && !getenv("TOTK_WARM_CHILD")) {
        // A driver can crash compiling one shader. The work runs in a child process; after a crash the child is started
        // again, and the preparation's crash guard (vk_pipeline.c, shader-warm-inflight.bin) sets the culprit aside.
        // Each restart finds at least one culprit; at most 20 restarts.
        plat_setenv("TOTK_WARM_CHILD", "1");
        int code = 0;
        for (int run = 0; run <= 20; run++) {
            code = plat_spawn_self();
            if (code == 0 || code == 1 || code == 2) break;   // done, or a failure of our own (no device, no files)
            printf("prepare-shaders: the process ended with code %#x (a driver crash); starting again\n", (unsigned)code);
            fflush(stdout);
        }
        return code;
    }
    if (!strcmp(mode, "--prepare-shaders")) return vk_pipeline_prepare_shaders();
    if (!strcmp(mode, "--warm-shaders")) return vk_pipeline_warm_shaders();
    if (!strcmp(mode, "--boot")) { cfg.boot = 1; rt_boot(); return 0; }
    if (!strcmp(mode, "--rewind-replay")) { cfg.boot = 1; rt_boot(); return 0; }
    return usage(argv[0]);
}
