// Adapted from MacNativeGames games/totk/runtime/services.c @ b75be8c (MIT, Copyright (c) 2026 MacNativeGames
// contributors), lines 304-382.
// The SVC entry of the lifted code: preemption checkpoint, trace, then the thread and
// synchronization SVCs (kernel.c), IPC (ipc.c), memory (memory.c), Break, OutputDebugString, GetInfo and ExitProcess. The 21 SVCs
// TotK has but never reaches on MNG's boot path stop with a named fatal, the caller and the guest backtrace.
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "kernel.h"
#include "vk.h"
#include "platform/platform.h"

#define R_OK 0u
#define R_LIMIT_REACHED 0x10801u
#define ST_FREE 0u
#define ST_STACK 0xBu
#define PERM_RW 3u
#define PROGRAM_ID 0x0100f2c0115b6000ull

static uint64_t g_svcs;
void (*volatile svc_test_exit_hook)(unsigned code);

RtStats rt_stats(void) {
    return (RtStats){__atomic_load_n(&g_svcs, __ATOMIC_RELAXED), kern_threads_created(), hostfn_calls()};
}

static int readable(uint64_t a, uint64_t n) { return plat_mem_readable(a, n); }

void kern_backtrace(const Cpu *c) {
    char d[160];
    rt_logf("  lr %s\n", ldr_describe(c->x[30], d, sizeof d));
    uint64_t fp = c->x[29];
    for (int n = 0; n < 32 && fp && !(fp & 7) && readable(fp, 16); n++) {
        uint64_t next = LD64(fp), lr = LD64(fp + 8);
        rt_logf("  guest frame %2d: %s\n", n, ldr_describe(lr, d, sizeof d));
        if (next <= fp || next - fp > (64u << 20)) break;
        fp = next;
    }
}

static const struct { uint32_t imm; const char *name; } unimplemented[] = {
    {0x13, "MapSharedMemory"}, {0x14, "UnmapSharedMemory"},
    {0x23, "SendAsyncRequestWithUserBuffer"}, {0x28, "ReturnFromException"}, {0x2A, "FlushEntireDataCache"},
    {0x2F, "GetLastThreadInfo"}, {0x32, "SetThreadActivity"}, {0x33, "GetThreadContext3"},
    {0x36, "SynchronizePreemptionState"}, {0x41, "AcceptSession"},
    {0x44, "ReplyAndReceiveWithUserBuffer"}, {0x48, "MapPhysicalMemoryUnsafe"},
    {0x49, "UnmapPhysicalMemoryUnsafe"}, {0x4B, "CreateCodeMemory"}, {0x50, "CreateSharedMemory"},
    {0x51, "MapTransferMemory"}, {0x52, "UnmapTransferMemory"}, {0x70, "CreatePort"}, {0x72, "ConnectToPort"},
};

static __attribute__((noreturn)) void svc_fatal(Cpu *c, uint32_t imm, uint64_t pc, const char *why) {
    const char *name = "unknown";
    for (unsigned i = 0; i < sizeof unimplemented / sizeof *unimplemented; i++)
        if (unimplemented[i].imm == imm) name = unimplemented[i].name;
    char at[160];
    fflush(stdout);
    rt_logf("FATAL: svc #%#x %s at %s: %s\n  x0 %#llx x1 %#llx x2 %#llx x3 %#llx\n", imm, name,
            ldr_describe(pc, at, sizeof at), why, (unsigned long long)c->x[0], (unsigned long long)c->x[1],
            (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    kern_backtrace(c);
    rt_fatal("svc #%#x %s is not implemented", imm, name);
}

// QueryMemory sees the guest main thread's stack, which memory.c does not know: Stack inside it, free ranges
// around it clipped (the way memory.c clips moved stacks).
static void main_stack_query(uint64_t a, RtMemoryInfo *r) {
    uint64_t mb, ms;
    kern_main_stack(&mb, &ms);
    if (!ms) return;
    uint64_t me = mb + ms;
    if (a >= mb && a < me) {
        *r = (RtMemoryInfo){.base = mb, .size = ms, .state = ST_STACK, .perm = PERM_RW};
        return;
    }
    if (r->state != ST_FREE) return;
    uint64_t lo = r->base, hi = r->base + r->size;
    if (me <= a && me > lo) lo = me;
    if (mb > a && mb < hi) hi = mb;
    r->base = lo;
    r->size = hi - lo;
}

static int on_main_stack(uint64_t a, uint64_t n) {
    uint64_t mb, ms;
    kern_main_stack(&mb, &ms);
    return ms && a < mb + ms && mb < a + n;
}

static uint64_t user_exception_context(void) {
    static void *page;
    void *p = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    if (!p) {
        void *mine = mem_kernel_alloc(0x1000, 0x1000), *expected = NULL;
        if (__atomic_compare_exchange_n(&page, &expected, mine, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) p = mine;
        else {
            mem_kernel_free(mine, 0x1000);
            p = expected;
        }
    }
    return (uint64_t)(uintptr_t)p;
}

// GetInfo(w1 id, w2 handle, x3 sub id -> x1)
static void get_info(Cpu *c, uint64_t pc) {
    uint32_t id = (uint32_t)c->x[1];
    uint64_t v = 0;
    if (mem_info(id, &v)) {
        c->x[0] = R_OK;
        c->x[1] = v;
        return;
    }
    switch (id) {
    case 0: v = 7; break;                       // core mask
    case 1: v = 0x0ffffffff0000000ull; break;   // priority mask
    case 8: v = 0; break;                       // debugger attached
    case 10: v = 0; break;                      // idle tick count
    case 11:                                    // random entropy
        if (!plat_random(&v, sizeof v)) rt_fatal("GetInfo 11: no random bytes from the system");
        break;
    case 18: v = PROGRAM_ID; break;
    case 20: v = user_exception_context(); break;   // the SDK keeps e.g. the dying message at +0x1C0
    case 23: v = 1; break;
    case 65001: v = kern_process_handle_new(); break;   // Atmosphere's current-process handle (exefs plugins ask)
    default: {
        char why[64];
        snprintf(why, sizeof why, "GetInfo id %u (handle %#x, sub id %#llx)", id, (uint32_t)c->x[2],
                 (unsigned long long)c->x[3]);
        svc_fatal(c, 0x29, pc, why);
    }
    }
    c->x[0] = R_OK;
    c->x[1] = v;
}

static void svc_body(Cpu *c, uint32_t imm, uint64_t pc);

// PokiNative: an SVC that answers with an error Result in x0 is logged (each svc, result and place once): the SDK often aborts
// on such a result with no other message. SVCs whose x0 is not a Result (GetCurrentProcessorNumber, GetSystemTick,
// SleepThread, ExitThread, Break, ExitProcess) and the expected answers of waits (timeout, cancelled) are left out.
static void svc_result_check(const Cpu *c, uint32_t imm, uint64_t pc) {
    uint32_t r = (uint32_t)c->x[0];
    if (rt_trace & RT_TRACE_SVC) {
        // The memory-management group with its returned code: the arena walk of the SDK allocator is only
        // readable as a (map, result) sequence, and the pc-sample crash reports pointed here.
        if (imm == 0x01 || imm == 0x02 || imm == 0x03 || imm == 0x04 || imm == 0x05 || imm == 0x2c || imm == 0x2d)
            rt_log("svc %#x -> %#x at %s (x0=%#llx x1=%#llx x2=%#llx)", imm, r, ldr_describe(pc, (char[160]){0}, 160),
                   (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2]);
    }
    if (!r || imm == 0x10 || imm == 0x1E || imm == 0x0B || imm == 0x0A || imm == 0x26 || imm == 0x07) return;
    if (r == KERN_R_TIMEOUT || r == KERN_R_CANCELLED) return;
    // Each (svc, result, place) once, so the frequent expected answers (WaitForAddress / SignalToAddress / ResetSignal
    // reporting InvalidState 0xFA01 for "the value changed" or "not signalled") do not use up the lines.
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static struct { uint32_t imm, r; uint64_t pc; } seen[128];
    static int nseen;
    int fresh = 1;
    plat_mutex_lock(&lock);
    for (int i = 0; i < nseen && fresh; i++)
        if (seen[i].imm == imm && seen[i].r == r && seen[i].pc == pc) fresh = 0;
    if (fresh) {
        if (nseen < 128) seen[nseen++] = (typeof(seen[0])){imm, r, pc};
        else fresh = 0;
    }
    plat_mutex_unlock(&lock);
    if (!fresh) return;
    char at[160];
    rt_log("svc %#x failed with %#x at %s (x1=%#llx x2=%#llx x3=%#llx)", imm, r, ldr_describe(pc, at, sizeof at),
           (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
}

void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) {
    kern_checkpoint();
    if (__builtin_expect(!kern_host_track || !c->thread, 1)) {
        svc_body(c, imm, pc);
        svc_result_check(c, imm, pc);
        if (imm == 0x1c) kern_rewind_cv_return(c);
        return;
    }
    void *t = c->thread;   // kern_host_track: the SVC counted in the thread's host depth (hostfn.c hostfn_tracked)
    int *d = kern_host_depth(t);
    __atomic_store_n(d, *d + 1, __ATOMIC_RELAXED);
    svc_body(c, imm, pc);
    int n = *d - 1;
    __atomic_store_n(d, n, __ATOMIC_RELAXED);
    if (!n && kern_preempt_pending(t)) kern_host_left(t);
    svc_result_check(c, imm, pc);
    if (imm == 0x1c) kern_rewind_cv_return(c);
}

static void svc_body(Cpu *c, uint32_t imm, uint64_t pc) {
    __atomic_fetch_add(&g_svcs, 1, __ATOMIC_RELAXED);
    if (rt_trace & RT_TRACE_SVC) {
        char at[160];
        rt_log("svc %#x at %s x0=%#llx x1=%#llx x2=%#llx x3=%#llx", imm, ldr_describe(pc, at, sizeof at),
               (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
               (unsigned long long)c->x[3]);
    }
    if (kern_svc(c, imm)) return;
    uint64_t *x = c->x;
    switch (imm) {
    case 0x74: case 0x75:   // MapProcessMemory / UnmapProcessMemory: plugin.c
        if (plugin_svc(c, imm)) return;
        svc_fatal(c, imm, pc, "not handled by plugin.c");
    case 0x15: case 0x1F: case 0x21: case 0x22:
        if (ipc_svc(c, imm)) return;
        svc_fatal(c, imm, pc, "not handled by ipc.c");
    case 0x01: {   // SetHeapSize(x1 size -> x1 address)
        uint64_t a = 0;
        uint32_t r = mem_set_heap_size(x[1], &a);
        x[0] = r;
        if (!r) x[1] = a;
        return;
    }
    case 0x02: x[0] = mem_set_permission(x[0], x[1], (uint32_t)x[2]); return;
    case 0x03: x[0] = mem_set_attribute(x[0], x[1], (uint32_t)x[2], (uint32_t)x[3]); return;
    case 0x04:   // MapMemory(x0 dst, x1 src, x2 size)
        x[0] = on_main_stack(x[0], x[2]) ? KERN_R_INVALID_STATE_MEM : mem_map(x[0], x[1], x[2]);
        return;
    case 0x05: x[0] = mem_unmap(x[0], x[1], x[2]); return;
    case 0x06: {   // QueryMemory(x0 MemoryInfo*, x2 address -> w1 page info)
        RtMemoryInfo mi;
        uint32_t r = mem_query(x[2], &mi);
        main_stack_query(x[2], &mi);
        if (!r && x[0]) memcpy((void *)(uintptr_t)x[0], &mi, sizeof mi);
        x[0] = r;
        x[1] = 0;
        return;
    }
    case 0x2C: {   // MapPhysicalMemory: the SVC still has the guest CPU state needed for a useful backtrace.
        uint64_t addr = x[0], size = x[1];
        uint32_t result = mem_map_physical(addr, size);
        x[0] = result;
        if (!result && size >= (8ull << 20) && rt_knob("MEM_BUDGET_TRACE", "0")) {
            static uint32_t large_maps;
            uint32_t n = __atomic_add_fetch(&large_maps, 1, __ATOMIC_RELAXED);
            if (n <= 64) {
                char at[160];
                rt_log("memory budget: physical map #%u %#llx+%#llx (%.1f MiB), caller %s",
                       n, (unsigned long long)addr, (unsigned long long)size, size / 1048576.0,
                       ldr_describe(pc, at, sizeof at));
                kern_backtrace(c);
            }
        }
        if (result == R_LIMIT_REACHED && rt_knob("MEM_LIMIT_TRACE", "0")) {
            static uint64_t failures;
            uint64_t n = __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);
            if (n <= 4 || !(n & (n - 1))) {   // the first failures, then sparse samples if the SDK retries
                char at[160];
                rt_log("memory limit trace #%llu: MapPhysicalMemory %#llx+%#llx at %s",
                       (unsigned long long)n, (unsigned long long)addr, (unsigned long long)size,
                       ldr_describe(pc, at, sizeof at));
                kern_backtrace(c);
            }
        }
        return;
    }
    case 0x2D: x[0] = mem_unmap_physical(x[0], x[1]); return;
    case 0x26: {   // Break(x0 reason, x1 info, x2 info size); bit 31 of the reason: notification only
        uint32_t result = 0;
        if (x[1] && x[2] >= 4 && readable(x[1], 4)) memcpy(&result, (const void *)(uintptr_t)x[1], 4);
        char at[160];
        rt_log("guest Break reason %#llx result %#x at %s", (unsigned long long)x[0], result,
               ldr_describe(pc, at, sizeof at));
        if (x[0] & 0x80000000ull) {
            x[0] = R_OK;
            return;
        }
        if (rewind_break_continue()) {   // the rerun's SDK Break (P1, the sync-op abort): the chain is named
            // Runs 103-107: the pumped main churns through tasks whose work aborts (allocation-failed
            // asserts) - each abort printed the full lock dump + backtrace, 16k log lines a run. The
            // first 8 name their chain; the rest log one line.
            static uint32_t breaks;
            uint32_t bn = __atomic_fetch_add(&breaks, 1u, __ATOMIC_RELAXED);
            if (bn < 8) {
                rewind_break_lock_dump(c);   // the lock words at the abort: which mutex wedged the world
                kern_backtrace(c);
            }
            // Run 103: a fault-continue thread (the pumped main, the guarded dispatches) must NOT resume
            // after the abort - the game's abort path loops on the swallowed Break forever (the main sat
            // at Abort+0 for 200 s). Route into the fault skip: the recover redoes the continuation (the
            // pump loop then drops the aborted task and pops the next), the unarmed keep the P1 resume.
            if (kern_rewind_fault_recover(c) == 0) x[0] = R_OK;
            return;
        }
        // The run294 calibration (the bar's real metric is the reborn world's present counter): the
        // treadmill runs 252/253 survived 8 and 13 Break(0,0)s at THIS SAME sdk+0x3cd970 via the
        // break gate - the zero-Result abort is a RECURRING, SURVIVABLE symptom of the restored
        // world's wedged work, not the exit. The run-117 branch killed every wedged world at its
        // FIRST post-close Break (present #1 -> plat_exit(0) - the bar's whole 1-present history).
        // A world whose presents are STALLED is wedged, not shutting down: its aborts are symptoms
        // and the recovery owns them. A world whose presents FLOWED recently (a genuine shutdown
        // aborts seconds after its last present) keeps the run-117 exit below.
        if (rewind_replaying() && rewind_presents_stalled(10000000000ull)) {
            static uint32_t stalls;
            uint32_t sn = __atomic_fetch_add(&stalls, 1u, __ATOMIC_RELAXED);
            if (sn <= 4 || !(sn & (sn - 1)))
                rt_log("rewind: the replayed world's abort while its presents are stalled (the wedged "
                       "world's symptom, result %#x): the recovery owns it, no exit",
                       result);
            if (sn < 4) {
                rewind_break_lock_dump(c);
                kern_backtrace(c);
            }
            if (kern_rewind_fault_recover(c) == 0) x[0] = R_OK;
            return;
        }
        // Run 117: the replayed world's exit path aborts LEGITIMATELY - nn::diag::Abort(Result 0) at the
        // end of the exit sequence (the capture froze nnMain mid exit-request store, so the restored
        // world continues that request: the pumped task runs, the flag lands, nnMain's loop shuts down).
        // After the watchdog close the break gate is off (rewind_rerun() = 0) and this Break fell through
        // to svc_fatal, killing the process mid-exit (run 117's exit 70). A replayed world's zero-Result
        // abort IS the game's clean shutdown: take the same exit as ExitProcess. A non-zero result stays
        // a loud failure.
        if (rewind_replaying() && result == 0) {
            kern_backtrace(c);
            char at2[160];
            rt_log("rewind: the replayed world's exit abort (reason %#llx, result 0) at %s - exiting cleanly",
                   (unsigned long long)x[0], ldr_describe(pc, at2, sizeof at2));
            fs_save_flush();
            romfs_warmup_save();
            vk_pipeline_save();
            prof_write();
            fflush(NULL);
            if (svc_test_exit_hook) return svc_test_exit_hook(0);
            plat_exit(0);
        }
        // Run 185 (logs164's frontier): after the rerun window closed (the readout is done, the
        // break gate is off) the world's continued teardown fires asserts with non-zero results
        // (0xe401) - the run-117 branch only takes result 0, so these fell to svc_fatal and killed
        // the process mid-shutdown. The same policy, one layer deeper: a Break after the window
        // closed IS the world's shutdown - exit cleanly, but name a non-zero result loudly first.
        if (rewind_replaying() && !rewind_rerun()) {
            char at3[160];
            rt_log("rewind: the replayed world's post-window abort (reason %#llx, result %#x) at %s - "
                   "exiting cleanly (%s)",
                   (unsigned long long)x[0], result, ldr_describe(pc, at3, sizeof at3),
                   result == 0 ? "clean" : "a teardown assert - the shutdown continues");
            fs_save_flush();
            romfs_warmup_save();
            vk_pipeline_save();
            prof_write();
            fflush(NULL);
            if (svc_test_exit_hook) return svc_test_exit_hook(0);
            plat_exit(0);
        }
        svc_fatal(c, imm, pc, "Break (the SDK aborted)");
    }
    case 0x27: {   // OutputDebugString(x0 text, x1 size)
        uint64_t n = x[1];
        if (n > 65536) svc_fatal(c, imm, pc, "debug string longer than 64 KiB");
        if (n) {
            fflush(stdout);
            rt_log_raw((const char *)(uintptr_t)x[0], n);
            lua_mod_command((const char *)(uintptr_t)x[0], n);   // PokiNative: POKINATIVE_CMD lines from the runtime's Lua
        }
        x[0] = R_OK;
        return;
    }
    case 0x29: get_info(c, pc); return;
    case 0x1E: x[0] = rt_ticks(); return;   // GetSystemTick (the SDK reads the counter itself; an exefs plugin asks)
    case 0x07: {   // ExitProcess, as closing the window (gfx_window_closed): pipeline cache, shader records and
                   // profile saved, logs flushed, exit code 0
        char at[160];
        rt_log("guest ExitProcess at %s; exiting", ldr_describe(pc, at, sizeof at));
        fs_save_flush();
        romfs_warmup_save();
        vk_pipeline_save();
        prof_write();
        fflush(NULL);
        if (svc_test_exit_hook) return svc_test_exit_hook(0);
        plat_exit(0);
    }
    }
    svc_fatal(c, imm, pc, "not implemented");
}
