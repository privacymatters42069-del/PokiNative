// Adapted from MacNativeGames games/totk/runtime/threads.c @ b75be8c (MIT, Copyright (c) 2026 MacNativeGames
// contributors; itself from d2r-mobile dm/host/hle_thread.c), d2r-mobile dm/host/thread.c @ 53e7c5b (MIT, Copyright
// (c) 2026 jhaizhou) and LAS Recomp runtime/kernel.c @ da35b83 (MIT, Copyright (c) 2026 Peiikai); the preemption of
// virtual cores from MacNativeGames threads.c @ 33e8fa8 (MIT, as above).
// Threads, synchronization, virtual cores and fibers of the Horizon kernel.
//
// One guest thread = one Windows thread with a 256 MiB reserved host stack (every guest BL is a host call) and its own
// Cpu. The SDK's nn::os runs as lifted code; only the kernel under it is the host. Every wait hangs on one global lock
// G with one condition variable per thread; wake order is the kernel's: lower priority value first, then first come.
// Semantics follow the public Horizon kernel (KConditionVariable, KAddressArbiter, KSynchronization).
#define _GNU_SOURCE
#ifdef _WIN32
#define __USE_MINGW_SETJMP_NON_SEH   // setjmp(b) = _setjmp(b, NULL): longjmp restores registers, no SEH unwinding
#endif
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dlfcn.h>
#endif

#include "cfg.h"
#include "host.h"
#include "kernel.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "rewind_returns.h"

#define R_OK 0u
#define R_TIMEOUT KERN_R_TIMEOUT
#define R_CANCELLED KERN_R_CANCELLED
#define R_BAD_HANDLE KERN_R_BAD_HANDLE
#define R_BAD_STATE KERN_R_BAD_STATE
#define R_INVALID_ENUM KERN_R_INVALID_ENUM
#define WAITERS_BIT KERN_WAITERS_BIT
#define H_CUR_THREAD KERN_H_CURRENT_THREAD

#define MAX_H 4096
#define NCORE 3
#define HOST_STACK (256ull << 20)        // reserved, committed on demand
#define TLR_SIZE 0x200
#define THREAD_OBJ_SIZE 0x400            // "current thread object" at TLR+0x1F8 (d2r-mobile thread.c)
#define TLS_SIZE 0x2000
// The main thread's stack size, priority and core come from main.npdm (META +0x1C, +0xE, +0xF); boot.c reads them and
// sets them through kern_set_main_params before the guest starts. The defaults are TotK's, kept for the probes.
static uint64_t MAIN_STACK = 1ull << 20;
static int MAIN_PRIO = 44;
static int MAIN_CORE = 0;

void kern_set_main_params(int prio, int core, uint64_t stack) {
    MAIN_PRIO = prio;
    MAIN_CORE = core;
    MAIN_STACK = stack;
}
#define FIBER_MAX 1024

enum { O_FREE, O_THREAD, O_EVENT_R, O_EVENT_W, O_SESSION = KERN_SESSION, O_TMEM = KERN_TMEM, O_USER_SERVER, O_USER_CLIENT, O_PROCESS };
_Static_assert(O_EVENT_W < O_SESSION, "handle kinds");
enum { W_NONE = KERN_WAIT_NONE, W_LOCK = KERN_WAIT_LOCK, W_CONDVAR = KERN_WAIT_CONDVAR, W_ADDRESS = KERN_WAIT_ADDRESS,
       W_SYNC = KERN_WAIT_SYNC };

// Scheduler accounting states (TOTK_TRACE=sched).
enum { S_OFF, S_RUN, S_CORE, S_HOST, S_SLEEP, S_SYNC, S_CV, S_LOCK, S_ADDR, S_N };
static const char *const s_name[S_N] = {"off", "run", "core", "host", "sleep", "sync", "cv", "lock", "addr"};

typedef struct Event { int signaled, refs; } Event;
typedef struct Fiber Fiber;

struct RtThread {
    int preempt;               // first member: rt_dispatch reads it (host.h kern_preempt_pending)
    int host_depth;            // second member: host calls and SVCs in progress, while kern_host_track (host.h)
    uint32_t handle;
    uint64_t id;
    Cpu *cpu;                  // the thread's own context
    Cpu *cur;                  // the context running now: cpu, or the current fiber's
    uint64_t entry, arg, stack_top;
    uint64_t rw_applied_sp;
    jmp_buf cv_dispatch;
    int cv_ready, cv_pending, cv_returning, cv_depth, cv_dispatch_call;
    int rw_periodic_worker;
    int prio, core;
    uint64_t mask;
    int started, exited, closed, cancel, is_main;
    PlatCond cv;
    // current wait
    int wkind, woke;
    uint64_t waddr, wkey;
    uint32_t wtag, wres;
    uint64_t wseq;             // registration order: equal priority wakes first come first
    RtThread *next;            // wait list
    RtThread *all;             // every thread
    RtThread *parent;          // the creator (svcCreateThread's caller at creation time); NULL for the main and the born threads - the family tree, read after a rebirth
    // virtual core
    int cur_core;              // core held while running guest code, -1 while blocked
    int need_core;             // PokiNative TOTK_CORE_LAZY: asked its core number since its last own wait: runs on one
    uint64_t cseq;
    RtThread *cnext;
    uint8_t *tlr, *tls;
    jmp_buf exit_jmp;          // the thread start; ExitThread longjmps to it
    jmp_buf fault_jmp;         // the rerun's fault skip: the crash handler longjmps here with a fabricated Cpu
    volatile int fault_armed;  // the guarded region around the thread's dispatch is active
    volatile int fault_skips;  // the skips this thread took - capped so a poison site cannot spin
    volatile int fault_probe_shots;  // bar349: the fault probe's OWN per-thread budget (12) - the review's
                               // defect-6 hardening: fault_skips is owned by the pump/raw-resume loops and
                               // never bumps for e.g. 0x1005's wait-tree faults, so the old gate re-armed
                               // on every re-entry (bar348-a: 22 identical cycle photographs)
    volatile int rw_force;     // the join valve presented this RUNNING reborn body as exited: the guest's
                               //  close-after-join must not free the object (the parked-keeper's rule,
                               //  extended). Deliberate leak while the body services.
    void *rw_rec;              // the thread's rebirth record (rewind.c RwRec) - the fault skip redoes it
    volatile int rw_klock_orphaned;   // the klock valve force-released this thread's G take: its unlock skips the physical release
    uint32_t sync_hs[24];      // the current WaitSynchronization handle set (svc 0x18 stores it at block time;
    int sync_hn;               //  the wake paths filter on it - a broadcast resets every other waiter's wait age,
                               //  logs167's join-crawl perpetuum mobile). 0 = no set stored: unfilterable.
    uint64_t sync_since;       // the sync WAIT INTENT clock (logs168): st_since refreshes at every internal
                               //  sdk re-block (WaitForExitThread's retry loop), so the 15 s join valve never saw
                               //  the wait age. This clock starts at the first block of a handle set and survives
                               //  re-blocks; only a resolved wait or a NEW set restarts it. 0 = no open intent.
    uint64_t sync_key;         //  the intent's identity: the first handle's RtThread object when it
                               //  resolves to one (object identity survives h_new's slot reuse - the
                               //  review's finding D), else the raw handle. A different identity starts
                               //  a new intent.
    int64_t cond_ns;           // the condvar wait's timeout (-1 = infinite): the heartbeat nudge may
                               // wake finite waiters with R_TIMEOUT (the sdk's TimedWait re-locks
                               // natively); an infinite Wait stays asleep (its only honest wake
                               // carries the mutex - the handoff's job)
    // fibers
    PlatFiber *base_fiber;     // the host thread as a host fiber, after the first switch
    Fiber *fiber;              // current guest fiber, NULL on the thread's own context
    Fiber *leaving;            // fiber just switched away from, released by whoever resumes next
    int exit_pending;          // ExitThread on a fiber: unwind once back on the thread's own context
    // TOTK_TRACE=sched accounting (holding G)
    uint32_t tid;              // host thread id
    int st;                    // S_* state since st_since
    uint64_t st_since, st_ns[S_N], nblk, npre, pre_since, cpu_last;
    uint64_t wobj;             // what the current wait is on: owner handle, key, address or first handle
    uint32_t waker;            // the thread whose signal ended the last wait (0: a host thread or a timeout)
    uint64_t wake_at, grant_at;   // when a wait was signalled and a core granted, until the thread runs again
    uint64_t lw_ns, lw_n, lw_max, lg_ns, lg_n, lg_max, sl_n, sl_req, sl_act;   // those latencies; SleepThread asked/took
    uint64_t sp_n, sp_ho, sp_site;   // spin wait passes and core handoffs, the last loop head (the thread writes them)
    uint64_t nq, nq_all;             // PokiNative: GetCurrentProcessorNumber calls in this report window, in all
    RtThread *target;          // as a core waiter: the owner core_kick asked to give its core up for it (holding G)
    // TOTK_ASYNC_PREEMPT (holding G)
    PlatIntr *hthr;            // the host thread, for plat_intr_stop / resume; open while it may own a core
    uint64_t ap_rip;           // the interrupted host rip kern_ap_stub returns to
    uint64_t ap_last;          // the last redirect attempt on this owner
    int ap_pending;            // redirected to kern_ap_stub, which has not reached kern_ap_yield yet
    // TOTK_CORE_DIAG (holding G, except dg_host_end, which only the thread itself writes)
    uint64_t dg_since;         // as a waiter: core wait start
    int dg_cls;                // as a waiter: DG_* class at the start of the wait
    uint64_t dg_kick;          // as an owner: the preempt request
    uint64_t dg_host_end;      // as an owner: the return from the host call or SVC it was in at the request
    uint64_t dg_pc, dg_lr;     // as an owner: guest pc and lr at the checkpoint that gave the core up
    int dg_host_kick;          // as an owner: in a host call or SVC at the request
    uint32_t dg_svc;           // the thread's latest SVC (TOTK_CORE_DIAG: what an owner in a host call is in)
    int parked;                // v27m rewind: parked at a rewind phase (holding G)
    int rw_hold;               // the multi-thread rebirth: stay parked across the release - a local thread
                               // whose continuation the capture does not carry (holding G)
    int rw_pump_pending;       // the replay's main-loop pump: 1 = the matched main enters pump_or_park at
                               // its next park release, 2 = the pump is active for its remaining life
    int rw_forced_yield;       // the heartbeat's forced core handoff: the next kern_ap_yield gives the core
                               // up unconditionally (a wedged holder starves worse-priority waiters otherwise)
    struct DgRel { uint64_t kick, host_end, pc, lr; int host, pre, prio; uint32_t h; } dg_rel;   // as a waiter: the
                                                                                                 // owner that released
};

static PlatMutex G = PLAT_MUTEX_INIT;
static struct { int type; void *obj; } g_h[MAX_H];
static _Thread_local RtThread *tcur;
_Static_assert(offsetof(RtThread, preempt) == 0, "host.h kern_preempt_pending reads the first int");
_Static_assert(offsetof(RtThread, host_depth) == sizeof(int), "host.h kern_host_depth reads the second int");
static RtThread *g_all, *g_wait, *g_main;
static uint64_t g_next_id = 0x51, g_wseq, g_created;
static uint64_t g_main_stack;
static uintptr_t g_G_owner;   // the tcur that holds G: a fault inside a critical section longjmps past
                              // the unlock - the recover releases the faulting thread's own holding

static void lock(void) { plat_mutex_lock(&G); }
static void unlock(void) {
    // The force-release guard (the review's second-holder class): the heartbeat's valve may have
    // released a wedged holder's take (the physical unlock already happened, g_G_owner moved on).
    // When that holder resumes and reaches its own unlock, a second physical unlock would release
    // a mutex another thread now holds - the two-holders corruption. The valve marks the holder's
    // take ORPHANED; unlock() consumes the mark and skips the physical unlock. A fresh take clears
    // the mark (a re-take after the release is a real lock). A slow runner's extra work inside its
    // abandoned section is the valve's 30 s blind-window price (run 134's cure stays intact).
    if (tcur && __atomic_exchange_n(&tcur->rw_klock_orphaned, 0, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&g_G_owner, (uintptr_t)0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&G);
}

// The spin configuration, read once (block_inner calls it under the lock): the wait spin after joining the wait
// list, and the try-lock count the global lock spins first. PokeV-Recomp #58's block_current/klock.
static uint64_t g_spin_ns;
static int g_klock_spins = -1;
static uint64_t g_spin_wakes, g_spin_sleeps;

static void spin_config(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *e = cfg_get("TOTK_KWAIT_SPIN_US");
    uint64_t us = e && *e ? (uint64_t)strtoull(e, NULL, 10) : 30;
    g_spin_ns = us * 1000;
    const char *k = cfg_get("TOTK_KLOCK_SPIN");
    g_klock_spins = k && *k ? atoi(k) : 200;
    if (g_spin_ns || g_klock_spins)
        rt_log("kernel: waits spin up to %llu us before sleeping, the lock tries %d times first "
               "(TOTK_KWAIT_SPIN_US, TOTK_KLOCK_SPIN)", (unsigned long long)us, g_klock_spins);
}

// The lock spin: under contention the mutex's blocking path costs a syscall each way; a short try-lock spin
// first often catches the release inside the spin. 0 turns it off. The owner token rides along: a fault
// inside a critical section longjmps past the unlock - the thread would then block on its own lock forever
// (runs 95-101: G stayed held, the heartbeat's probe blocked behind it and the whole kernel starved) - the
// recover path releases the faulting thread's own holding.
static void lock_spinning(void) {
    if (g_klock_spins) for (int i = 0; i < g_klock_spins; i++) {
        if (plat_mutex_trylock(&G)) {
            if (tcur) __atomic_store_n(&tcur->rw_klock_orphaned, 0, __ATOMIC_RELAXED);   // a fresh take is never orphaned (tcur is NULL on host service threads)
            __atomic_store_n(&g_G_owner, (uintptr_t)tcur, __ATOMIC_RELAXED);
            return;
        }
        plat_pause();
    }
    plat_mutex_lock(&G);
    if (tcur) __atomic_store_n(&tcur->rw_klock_orphaned, 0, __ATOMIC_RELAXED);   // a fresh take is never orphaned
    __atomic_store_n(&g_G_owner, (uintptr_t)tcur, __ATOMIC_RELAXED);
}
#define lock() lock_spinning()

uint64_t kern_now_ns(void) { return plat_now_ns(); }

// ---- TOTK_CRIT=<first>-<last frame> with TOTK_TRACE=sched: every state change and wake of the guest threads and
// every present over those frames, written to TOTK_CRIT_OUT (default crit.bin) at the last one, for
// tools/crit_path.py, which walks the chain of waits back from each present (holding G). TOTK_CRIT=w<lo>-<hi> takes
// world-clock seconds instead (frame_step_world_us): from the first present at or after lo to the first after hi, so a
// session covers the same game time at any frame rate.
typedef struct { uint64_t ts, obj; uint32_t a, b; uint16_t kind, st; uint32_t pad; } CritEv;
enum { CRIT_STATE, CRIT_WAKE, CRIT_FRAME };   // a: thread; b: its waker (STATE), the waker (WAKE); st: new S_* state
#define CRIT_N (1u << 22)                // 128 MiB, about 2000 fight frames
static CritEv *g_crit;
static uint32_t g_crit_n;
static int g_crit_on;
static uint64_t g_crit_lo, g_crit_hi;   // frames; UINT64_MAX in world mode until the world clock fixes them
static int64_t g_crit_wlo, g_crit_whi;  // world mode: the window in microseconds of world clock, else 0

static void crit_add(int kind, uint32_t a, uint32_t b, int st, uint64_t obj, uint64_t ts) {
    if (g_crit_n < CRIT_N) g_crit[g_crit_n++] = (CritEv){ts, obj, a, b, (uint16_t)kind, (uint16_t)st, 0};
}

// ---- TOTK_TRACE=sched accounting (holding G)
#define RW_N 32
static RtThread *g_render;                               // the thread that presents (sched trace, core diag)
typedef struct { int st; uint32_t waker; uint64_t obj, ns; } WaitRec;
static WaitRec g_rw[RW_N], g_mw[RW_N];                   // the render and main thread's waits by object and waker
static uint64_t g_pre_req, g_pre_n, g_pre_ns, g_pre_max, g_pre_stale;  // preempt requests; releases after one and their latency
static uint64_t g_sync_calls, g_sync_blocks;              // WaitSynchronization calls and the blocks inside them

static void wait_add(WaitRec *w, int st, uint64_t obj, uint32_t waker, uint64_t ns) {
    for (int i = 0; i < RW_N; i++)
        if (!w[i].ns || (w[i].st == st && w[i].obj == obj && w[i].waker == waker)) {
            w[i].st = st;
            w[i].obj = obj;
            w[i].waker = waker;
            w[i].ns += ns;
            return;
        }
}

// Close the current state's interval and enter st.
static void acct(RtThread *t, int st) {
    uint64_t now = kern_now_ns();
    if (t->st_since) {
        if (rt_trace & RT_TRACE_SCHED) {   // the sched-trace-only bookkeeping: the per-state totals
            t->st_ns[t->st] += now - t->st_since;
            if (t->st >= S_HOST && (t == g_render || t->is_main)) {
                uint32_t waker = t->st == S_HOST || t->st == S_SLEEP ? 0 : t->waker;
                wait_add(t == g_render ? g_rw : g_mw, t->st, t->wobj, waker, now - t->st_since);
            }
        }
    }
    if (g_crit_on) crit_add(CRIT_STATE, t->handle, t->waker, st, t->wobj, now);
    // The state itself is ALWAYS live: the park protocol's settled check (kern_rewind_poll) and the
    // heartbeat sampler's ages read it, and neither may depend on a debug knob (the Deck runs without
    // TOTK_TRACE=sched - a stale st made every thread look settled and the sampler blind there).
    t->st = st;
    t->st_since = now;
}

static int st_of(int kind) {
    return kind == W_LOCK ? S_LOCK : kind == W_CONDVAR ? S_CV : kind == W_ADDRESS ? S_ADDR : S_SYNC;
}

// ---- handles (caller holds G)
static uint32_t h_new(int type, void *obj) {
    for (int i = 1; i < MAX_H; i++)
        if (!g_h[i].type) {
            g_h[i].type = type;
            g_h[i].obj = obj;
            return 0x1000 + i;
        }
    rt_fatal("kernel: handle table full (%d handles)", MAX_H);
}

static void *h_peek(uint32_t h, int type) {
    if (h == H_CUR_THREAD && type == O_THREAD) return tcur;
    unsigned i = h - 0x1000;
    if (i == 0 || i >= MAX_H || g_h[i].type != type) return NULL;
    return g_h[i].obj;
}

static void *h_get(uint32_t h, int type) {
    void *o = h_peek(h, type);
    if (!o) rt_log("kernel: invalid handle %#x (want kind %d)", h, type);
    return o;
}

static RtThread *cur(uint32_t svc) {
    if (!tcur) rt_fatal("kernel: svc %#x on a host thread (no guest thread)", svc);
    return tcur;
}

// ---- wait primitives (holding G)
static void wait_unlink(RtThread *t) {
    for (RtThread **p = &g_wait; *p; p = &(*p)->next)
        if (*p == t) {
            *p = t->next;
            break;
        }
    t->next = NULL;
}

// The waiter to wake in kernel order. Lock waits match by lock address, condvar waits by key, arbiter waits by
// address.
static RtThread *pick(int kind, uint64_t a) {
    RtThread *b = NULL;
    for (RtThread *t = g_wait; t; t = t->next) {
        if (t->wkind != kind || (kind == W_CONDVAR ? t->wkey : t->waddr) != a) continue;
        if (!b || t->prio < b->prio || (t->prio == b->prio && t->wseq < b->wseq)) b = t;
    }
    return b;
}

static void wake(RtThread *t, uint32_t res) {
    wait_unlink(t);
    t->wkind = W_NONE;
    __atomic_store_n(&t->woke, 1, __ATOMIC_RELEASE);   // the wait spin reads it without the lock
    t->wres = res;
    t->waker = tcur ? tcur->handle : 0;
    if (rt_trace & RT_TRACE_SCHED) t->wake_at = kern_now_ns();
    if (g_crit_on) crit_add(CRIT_WAKE, t->handle, t->waker, 0, 0, t->wake_at);
    plat_cond_signal(&t->cv);
}

static void wake_sync_waiters(void) {
    for (RtThread *w = g_wait; w;) {
        RtThread *n = w->next;
        if (w->wkind == W_SYNC) wake(w, (uint32_t)-1);
        w = n;
    }
}

// Waking only the sync waiters whose stored handle set names this object. The broadcast resets
// every OTHER sync waiter's wait age as a side effect - logs167's perpetuum mobile: each worker's
// park or each event signal broadcast-woke the main's FRESH join, its age never reached the 15 s
// the join valve needs, the join re-registered every round (age 0s in every sample) and the crawl
// never resolved (zero force-resolve lines). The stored set is the svc-0x18 handle array; a waiter
// with no stored set (the session shapes) or a truncated set wakes on every signal - the old
// behavior, conservative.
static int sync_set_names(RtThread *w, void *obj, int kind) {   // holding G
    if (w->wkind != W_SYNC) return 0;
    if (w->sync_hn <= 0 || w->sync_hn > 24) return 1;
    for (int i = 0; i < w->sync_hn; i++) {
        uint32_t h = w->sync_hs[i];
        if (!h) continue;
        // The review of 769f9e3 (F5): a NULL slot resolve does NOT re-block - the svc-0x18 loop's
        // sig_obj scan errors the dead handle and the wait resolves R_BAD_HANDLE (0xE401), which
        // the SDK's join treats as fatal (its retry list covers only the timeout shapes). The
        // better cure is handle_close's keeper below: a slot with sync waiters stays alive so the
        // join resolves through t->exited (the 83aef62 design).
        if (kind == O_THREAD && h_peek(h, O_THREAD) == obj) return 1;
        if (kind == O_EVENT_R && (h_peek(h, O_EVENT_R) == obj || h_peek(h, O_EVENT_W) == obj)) return 1;
        if (kind == O_USER_SERVER && h_peek(h, O_USER_SERVER) == obj) return 1;
    }
    return 0;
}
static void wake_sync_waiters_for(int kind, void *obj) {   // holding G
    for (RtThread *w = g_wait; w;) {
        RtThread *n = w->next;
        if (sync_set_names(w, obj, kind)) wake(w, (uint32_t)-1);
        w = n;
    }
}

// SleepConditionVariableSRW counts milliseconds: round up (late is legal, early is not) and re-check the deadline
// against the performance counter, because the wait may also end early.
// The wait spin (TOTK_KWAIT_SPIN_US, default 30, PokeV-Recomp's block_current): hand-offs that complete within
// the spin skip the sleep and the wake that would pay tens of microseconds. After joining the wait list the
// global lock is released, the thread spins on its own woke flag (the wake path stores it atomically), and
// either re-takes the lock with the wake in hand or falls through into the condition-variable wait.
static uint32_t block_inner(RtThread *t, int kind, int64_t ns, const uint32_t *hs, int hn) {
    t->wkind = kind;
    // The sync wait's handle set rides along (the wake paths filter on it; 0 = unfilterable). A
    // set larger than the stored slots wakes on every signal - the unfilterable fallback.
    t->sync_hn = 0;
    if (kind == W_SYNC && hs && hn > 0) {
        int store = hn > 24 ? 24 : hn;
        for (int i = 0; i < store; i++) t->sync_hs[i] = hs[i];
        t->sync_hn = hn > 24 ? 25 : hn;   // 25 = the '>24 unfilterable' sentinel: the stored count can
                                          //  never exceed the 24 slots (the review's finding E)
    }
    t->woke = 0;
    t->cond_ns = (kind == W_CONDVAR) ? ns : 0;   // the heartbeat nudge's contract test (the logs180
                                                 // round: R_OK wakes abort on a false predicate,
                                                 // R_TIMEOUT re-locks natively - infinite waits have
                                                 // no honest wake without the mutex and stay asleep)
    t->wseq = ++g_wseq;
    t->next = g_wait;
    g_wait = t;
    if (ns == 0) {
        wait_unlink(t);
        t->wkind = W_NONE;
        return R_TIMEOUT;
    }
    uint64_t now = kern_now_ns();
    int forever = ns < 0 || (uint64_t)ns > UINT64_MAX - now;
    uint64_t deadline = forever ? 0 : now + (uint64_t)ns;
    spin_config();
    if (g_spin_ns) {        uint64_t end = now + g_spin_ns;
        if (!forever && end > deadline) end = deadline;
        plat_mutex_unlock(&G);
        uint32_t it = 0;
        while (!__atomic_load_n(&t->woke, __ATOMIC_ACQUIRE)) {
            if ((++it & 31) == 0) {
                uint64_t at = kern_now_ns();
                if (at >= end) break;
            }
            plat_pause();
        }
        plat_mutex_lock(&G);
        if (__atomic_load_n(&t->woke, __ATOMIC_ACQUIRE)) {
            wait_unlink(t);
            t->wkind = W_NONE;
            g_spin_wakes++;
            return t->wres;
        }
        if (!forever && kern_now_ns() >= deadline) {
            wait_unlink(t);
            t->wkind = W_NONE;
            g_spin_sleeps++;
            return R_TIMEOUT;
        }
        g_spin_sleeps++;   // the spin did not catch the hand-off: the condvar wait follows
    }
    while (!t->woke) {
        if (forever) {
            plat_cond_wait(&t->cv, &G);
            continue;
        }
        now = kern_now_ns();
        if (now >= deadline) {
            wait_unlink(t);
            t->wkind = W_NONE;
            return R_TIMEOUT;
        }
        uint64_t ms = (deadline - now + 999999) / 1000000;
        plat_cond_wait_ms(&t->cv, &G, ms > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t)ms);
    }
    if (t->wake_at) {
        uint64_t d = kern_now_ns() - t->wake_at;
        t->lw_ns += d;
        t->lw_n++;
        if (d > t->lw_max) t->lw_max = d;
        t->wake_at = 0;
    }
    return t->wres;
}

// ---- virtual cores
// Horizon runs at most one thread per core, and TotK keys per-core data (allocators, job queues) by the current core
// number without locks. A guest thread therefore holds one of the three application cores while it runs guest code
// and gives it up only where Horizon would switch threads (waits, sleep, yield, exit, blocking host calls); a free
// core goes to the best waiting thread. A waiter better than a holder asks one holder to give its core up (core_kick),
// which it does at its next SVC or indirect call (kern_checkpoint, rt_dispatch), as Horizon runs the better thread at
// once; guest code without either keeps the core until it reaches one. TOTK_FREE_CORES=1 turns the gate off.
static RtThread *g_core_owner[NCORE], *g_core_wait;
static int g_cores_on = -1, g_held_max;
// PokiNative TOTK_CORE_LAZY=1 (default 0): a thread runs without a virtual core, like TOTK_FREE_CORES, until it asks its
// core number (GetCurrentProcessorNumber, how the game finds its per-core data). From then until its own next wait or
// sleep it holds a core under the rules above, also across preemptions, host calls and yields (a thread pinned to a
// core on Horizon never runs beside the thread that preempted it). So code that indexes per-core data keeps that core
// to itself, and the rest of the game's threads may use the PC's other cores.
static int g_core_lazy = -1;
static uint64_t g_lazy_take, g_lazy_wait, g_lazy_wait_ns;   // holding G: lazy core takes, those that waited, their wait

static int core_lazy(void) {
    if (g_core_lazy < 0) {
        const char *e = cfg_get("TOTK_CORE_LAZY");
        g_core_lazy = e && *e && strcmp(e, "0");
        if (g_core_lazy)
            rt_log("kernel: threads run without a virtual core until they ask their core number (TOTK_CORE_LAZY)");
    }
    return g_core_lazy;
}

static void pc_sampler(void *arg);
static void diag_init(void);
static void ap_init(void);

static int cores_enabled(void) {
    if (g_cores_on < 0) {
        g_cores_on = !cfg_bool("TOTK_FREE_CORES");   // "0" keeps the gate, like unset
        if (!g_cores_on)
            rt_log("kernel: virtual core gate off (TOTK_FREE_CORES): guest threads run without the limit of one per "
                   "core that the game's per-core data needs; for experiments only, the game can fail");
        diag_init();
        ap_init();
    }
    return g_cores_on;
}

static int core_allowed(const RtThread *t, int c) { return (int)((t->mask >> c) & 1); }

// ---- asynchronous preemption (TOTK_ASYNC_PREEMPT, on unless 0)
// Adapted from MacNativeGames games/totk/runtime/threads.c @ 33e8fa8 (8bf0893, PR #488; MIT, Copyright (c) 2026
// MacNativeGames contributors): Horizon gives a core to a strictly better thread the moment that thread is ready.
// Here a better waiter only marks the owner, which gives the core up at its next SVC or indirect call; an owner in a
// stretch of game code with neither keeps it (TOTK_CORE_DIAG: 0.5-1.1 ms of thread-time per frame, waits to 16 ms and
// more). With it on, three parts, all of which MacNativeGames found necessary:
// - The waiter interrupts the owner (plat_intr_stop) when it has waited AP_FIRST_NS, then every
//   millisecond: if the owner's host rip is in the lifted modules' code (g_gen_lo..g_gen_hi) and its host depth is 0
//   (not in a host call or SVC, nor in game code a host call made), it holds no host lock, so its rip is moved to
//   kern_ap_stub, which saves every volatile register, gives the core up like a checkpoint (kern_ap_yield) and jumps
//   back. Otherwise it is only marked, as before.
// - Priority inheritance (eff_prio): a thread owning a guest mutex counts at the priority of the best thread blocked on
//   it, for granting, kicking, preempting and yielding. Without it MacNativeGames' game stopped at its first
//   "Continue" (a better thread took the core of the low-priority owner of a mutex it then waited for).
// - Horizon's preemption disable: the SDK's spin locks (1.2.1 sdk f_70051242a8, f_7005124360 and siblings) count
//   TLR+0x100 (disable_count) while they try or hold the lock, and after clearing it call SVC 0x36 when TLR+0x102
//   (interrupt_flag) is set. Such an owner is not preempted, at a checkpoint either: interrupt_flag is set and the
//   switch happens at that SVC. Preempting it anyway hung MacNativeGames' game at "Continue" (the lock holder lost its
//   core to a thread that then spun on that lock).
// TOTK_ASYNC_PREEMPT=0 keeps the old scheduling exactly: raw priorities, no interruption, no disable_count; =2 keeps
// inheritance and the preemption disable without interrupting owners.
#define AP_FIRST_NS 250000ull   // the waiter spins this long before the first interruption (most waits end sooner)
#define AP_GAP_NS 1000000ull    // and interrupts the same owner at most this often
static int g_ap = -1, g_ap_int;   // g_ap_int: interrupt owners (TOTK_ASYNC_PREEMPT=2: inheritance and disable only)
static int g_ap_log;              // redirects logged so far (AP_LOG_N)
#define AP_LOG_N 40
static uintptr_t g_gen_lo, g_gen_hi;   // host code of the lifted modules: first and last function start
static uint64_t g_ap_sent, g_ap_taken, g_ap_host, g_ap_pc, g_ap_deferred, g_ap_fail, g_ap_spin_ok;
void kern_ap_stub(void);

static void ap_init(void) {
    if (g_ap >= 0) return;
    const char *e = cfg_value("TOTK_ASYNC_PREEMPT");
    g_ap = strcmp(e, "0") != 0;
    g_ap_int = g_ap && strcmp(e, "2") != 0;
    if (g_ap) {
        RtModule m[16];
        int n = rt_linked_modules(m, 16);
        uintptr_t lo = UINTPTR_MAX, hi = 0;
        for (int i = 0; i < n; i++)
            for (uint64_t k = 0; k < m[i].count; k++) {
                uintptr_t f = (uintptr_t)m[i].fns[k];
                if (f < lo) lo = f;
                if (f > hi) hi = f;
            }
        const uintptr_t host[] = {(uintptr_t)kern_ap_stub, (uintptr_t)kern_checkpoint, (uintptr_t)rt_svc,
                                  (uintptr_t)rt_dispatch, (uintptr_t)rt_call};
        int bad = !n || lo >= hi;
        for (unsigned i = 0; i < sizeof host / sizeof *host; i++) bad |= host[i] >= lo && host[i] <= hi;
        if (bad) {
            rt_log("kernel: asynchronous preemption off: the lifted code range %#llx-%#llx holds host code",
                   (unsigned long long)lo, (unsigned long long)hi);
            g_ap = 0;
        } else {
            g_gen_lo = lo;
            g_gen_hi = hi;
            kern_host_track = 1;
        }
    }
    rt_log("kernel: asynchronous preemption of virtual cores %s, priority inheritance and preemption disable %s; lifted "
           "code exe+%#llx-exe+%#llx", g_ap_int ? "on" : "off", g_ap ? "on (TOTK_ASYNC_PREEMPT=0 turns all off)" : "off",
           (unsigned long long)(g_gen_lo ? g_gen_lo - plat_exe_base() : 0),
           (unsigned long long)(g_gen_hi ? g_gen_hi - plat_exe_base() : 0));
}

// Horizon's priority inheritance: o counts at the priority of the best thread blocked on a guest mutex it owns (the
// owner is read from the mutex word, so it follows hand-offs). Holding G.
static int eff_prio(const RtThread *o) {
    int p = o->prio;
    for (const RtThread *w = g_wait; w; w = w->next)
        if (w->wkind == W_LOCK && w->prio < p && w->waddr &&
            (__atomic_load_n((const uint32_t *)(uintptr_t)w->waddr, __ATOMIC_RELAXED) & ~WAITERS_BIT) == o->handle)
            p = w->prio;
    return p;
}

// The priority the virtual cores go by: raw with TOTK_ASYNC_PREEMPT=0, as before.
static int prio_of(const RtThread *t) { return g_ap > 0 ? eff_prio(t) : t->prio; }

// TLR+0x100 disable_count, +0x102 interrupt_flag (any thread may read them; the flag is set from outside as the
// kernel does).
static volatile uint16_t *ap_tlr(const RtThread *t) { return (volatile uint16_t *)(t->tlr + 0x100); }
static int ap_disabled(const RtThread *t) { return g_ap > 0 && ap_tlr(t)[0]; }

// kern_ap_stub: entered in place of the interrupted instruction of top-level game code. It keeps every register the
// game code may have live (volatile GPRs, flags, YMM0-15, MXCSR; the C calls preserve the rest), gives the core up
// in kern_ap_yield and jumps back to kern_ap_rip(), whose value it first stores in the return slot it reserved at
// entry, so a stack walk sees the interrupted function as its caller. No ret: the jump keeps call/return pairs
// balanced. The waiter never writes the owner's stack.
#ifdef _WIN32
__asm__(".text\n"
        ".globl kern_ap_stub\n"
        ".def kern_ap_stub; .scl 2; .type 32; .endef\n"
        ".p2align 4\n"
        "kern_ap_stub:\n"
        ".seh_proc kern_ap_stub\n"
        "    leaq -8(%rsp), %rsp\n"   // not sub: the flags are still the interrupted code's until pushfq
        ".seh_stackalloc 8\n"
        "    pushfq\n"
        ".seh_stackalloc 8\n"
        "    pushq %rax\n"
        ".seh_pushreg %rax\n"
        "    pushq %rcx\n"
        ".seh_pushreg %rcx\n"
        "    pushq %rdx\n"
        ".seh_pushreg %rdx\n"
        "    pushq %r8\n"
        ".seh_pushreg %r8\n"
        "    pushq %r9\n"
        ".seh_pushreg %r9\n"
        "    pushq %r10\n"
        ".seh_pushreg %r10\n"
        "    pushq %r11\n"
        ".seh_pushreg %r11\n"
        "    pushq %rbp\n"
        ".seh_pushreg %rbp\n"
        "    movq %rsp, %rbp\n"
        ".seh_setframe %rbp, 0\n"
        ".seh_endprologue\n"
        "    andq $-32, %rsp\n"
        "    subq $576, %rsp\n"   // 0: shadow space, 32: MXCSR saved, 36: MXCSR default, 64: YMM0-15
        "    vmovdqa %ymm0, 64(%rsp)\n"
        "    vmovdqa %ymm1, 96(%rsp)\n"
        "    vmovdqa %ymm2, 128(%rsp)\n"
        "    vmovdqa %ymm3, 160(%rsp)\n"
        "    vmovdqa %ymm4, 192(%rsp)\n"
        "    vmovdqa %ymm5, 224(%rsp)\n"
        "    vmovdqa %ymm6, 256(%rsp)\n"
        "    vmovdqa %ymm7, 288(%rsp)\n"
        "    vmovdqa %ymm8, 320(%rsp)\n"
        "    vmovdqa %ymm9, 352(%rsp)\n"
        "    vmovdqa %ymm10, 384(%rsp)\n"
        "    vmovdqa %ymm11, 416(%rsp)\n"
        "    vmovdqa %ymm12, 448(%rsp)\n"
        "    vmovdqa %ymm13, 480(%rsp)\n"
        "    vmovdqa %ymm14, 512(%rsp)\n"
        "    vmovdqa %ymm15, 544(%rsp)\n"
        "    stmxcsr 32(%rsp)\n"
        "    movl $0x1f80, 36(%rsp)\n"
        "    ldmxcsr 36(%rsp)\n"
        "    cld\n"
        "    vzeroupper\n"
        "    call kern_ap_rip\n"
        "    movq %rax, 72(%rbp)\n"   // the return slot: rbp + 8 pushes + pushfq
        "    call kern_ap_yield\n"
        "    ldmxcsr 32(%rsp)\n"
        "    vmovdqa 64(%rsp), %ymm0\n"
        "    vmovdqa 96(%rsp), %ymm1\n"
        "    vmovdqa 128(%rsp), %ymm2\n"
        "    vmovdqa 160(%rsp), %ymm3\n"
        "    vmovdqa 192(%rsp), %ymm4\n"
        "    vmovdqa 224(%rsp), %ymm5\n"
        "    vmovdqa 256(%rsp), %ymm6\n"
        "    vmovdqa 288(%rsp), %ymm7\n"
        "    vmovdqa 320(%rsp), %ymm8\n"
        "    vmovdqa 352(%rsp), %ymm9\n"
        "    vmovdqa 384(%rsp), %ymm10\n"
        "    vmovdqa 416(%rsp), %ymm11\n"
        "    vmovdqa 448(%rsp), %ymm12\n"
        "    vmovdqa 480(%rsp), %ymm13\n"
        "    vmovdqa 512(%rsp), %ymm14\n"
        "    vmovdqa 544(%rsp), %ymm15\n"
        "    movq %rbp, %rsp\n"
        "    popq %rbp\n"
        "    popq %r11\n"
        "    popq %r10\n"
        "    popq %r9\n"
        "    popq %r8\n"
        "    popq %rdx\n"
        "    popq %rcx\n"
        "    popq %rax\n"
        "    popfq\n"
        "    leaq 8(%rsp), %rsp\n"
        "    jmpq *-8(%rsp)\n"
        ".seh_endproc\n");
#else
// The System V version: rsi and rdi are volatile there too, and the interrupted code may keep data in the 128 bytes
// below its stack pointer (the red zone), so the return slot and the saves go below that. Without a red zone in the
// way the slot is at entry - 136; the exit restores rsp to the entry value and jumps through the slot.
__asm__(".text\n"
        ".globl kern_ap_stub\n"
        ".type kern_ap_stub, @function\n"
        ".p2align 4\n"
        "kern_ap_stub:\n"
        "    .cfi_startproc\n"
        "    leaq -136(%rsp), %rsp\n"   // not sub: the flags are still the interrupted code's until pushfq
        "    pushfq\n"
        "    pushq %rax\n"
        "    pushq %rcx\n"
        "    pushq %rdx\n"
        "    pushq %rsi\n"
        "    pushq %rdi\n"
        "    pushq %r8\n"
        "    pushq %r9\n"
        "    pushq %r10\n"
        "    pushq %r11\n"
        "    pushq %rbp\n"
        "    movq %rsp, %rbp\n"
        "    andq $-32, %rsp\n"
        "    subq $576, %rsp\n"   // 32: MXCSR saved, 36: MXCSR default, 64: YMM0-15
        "    vmovdqa %ymm0, 64(%rsp)\n"
        "    vmovdqa %ymm1, 96(%rsp)\n"
        "    vmovdqa %ymm2, 128(%rsp)\n"
        "    vmovdqa %ymm3, 160(%rsp)\n"
        "    vmovdqa %ymm4, 192(%rsp)\n"
        "    vmovdqa %ymm5, 224(%rsp)\n"
        "    vmovdqa %ymm6, 256(%rsp)\n"
        "    vmovdqa %ymm7, 288(%rsp)\n"
        "    vmovdqa %ymm8, 320(%rsp)\n"
        "    vmovdqa %ymm9, 352(%rsp)\n"
        "    vmovdqa %ymm10, 384(%rsp)\n"
        "    vmovdqa %ymm11, 416(%rsp)\n"
        "    vmovdqa %ymm12, 448(%rsp)\n"
        "    vmovdqa %ymm13, 480(%rsp)\n"
        "    vmovdqa %ymm14, 512(%rsp)\n"
        "    vmovdqa %ymm15, 544(%rsp)\n"
        "    stmxcsr 32(%rsp)\n"
        "    movl $0x1f80, 36(%rsp)\n"
        "    ldmxcsr 36(%rsp)\n"
        "    cld\n"
        "    vzeroupper\n"
        "    call kern_ap_rip\n"
        "    movq %rax, 88(%rbp)\n"   // the return slot: rbp + 10 pushes + pushfq
        "    call kern_ap_yield\n"
        "    ldmxcsr 32(%rsp)\n"
        "    vmovdqa 64(%rsp), %ymm0\n"
        "    vmovdqa 96(%rsp), %ymm1\n"
        "    vmovdqa 128(%rsp), %ymm2\n"
        "    vmovdqa 160(%rsp), %ymm3\n"
        "    vmovdqa 192(%rsp), %ymm4\n"
        "    vmovdqa 224(%rsp), %ymm5\n"
        "    vmovdqa 256(%rsp), %ymm6\n"
        "    vmovdqa 288(%rsp), %ymm7\n"
        "    vmovdqa 320(%rsp), %ymm8\n"
        "    vmovdqa 352(%rsp), %ymm9\n"
        "    vmovdqa 384(%rsp), %ymm10\n"
        "    vmovdqa 416(%rsp), %ymm11\n"
        "    vmovdqa 448(%rsp), %ymm12\n"
        "    vmovdqa 480(%rsp), %ymm13\n"
        "    vmovdqa 512(%rsp), %ymm14\n"
        "    vmovdqa 544(%rsp), %ymm15\n"
        "    movq %rbp, %rsp\n"
        "    popq %rbp\n"
        "    popq %r11\n"
        "    popq %r10\n"
        "    popq %r9\n"
        "    popq %r8\n"
        "    popq %rdi\n"
        "    popq %rsi\n"
        "    popq %rdx\n"
        "    popq %rcx\n"
        "    popq %rax\n"
        "    popfq\n"
        "    leaq 136(%rsp), %rsp\n"
        "    jmpq *-136(%rsp)\n"
        "    .cfi_endproc\n"
        ".size kern_ap_stub, .-kern_ap_stub\n");
#endif

enum { AP_NONE, AP_RETRY, AP_SENT };

// The waiter w interrupts its target owner if that runs top-level game code (holding G; the owner is stopped only
// between plat_intr_stop and plat_intr_resume, during which nothing here takes a lock).
static int ap_try(RtThread *w) {
    RtThread *o = w->target;
    if (!o || o->cur_core < 0 || !o->preempt) return AP_NONE;
    if (!o->hthr || o->ap_pending) return AP_RETRY;
    volatile uint16_t *tl = ap_tlr(o);
    if (__atomic_load_n(&o->host_depth, __ATOMIC_RELAXED) > 0) {
        g_ap_host++;
        return AP_RETRY;
    }
    if (tl[0]) {   // preemption disabled: SVC 0x36 switches
        tl[1] = 1;
        g_ap_deferred++;
        return AP_RETRY;
    }
    uint64_t now = kern_now_ns();
    if (o->ap_last && now - o->ap_last < AP_GAP_NS) return AP_RETRY;
    o->ap_last = now;
    uint64_t rip, rsp;
    if (!plat_intr_stop(o->hthr, &rip, &rsp)) {
        g_ap_fail++;
        return AP_RETRY;
    }
    int r = AP_RETRY;
    uint64_t to = 0;
    if (rip < g_gen_lo || rip > g_gen_hi)
        g_ap_pc++;
    else if (__atomic_load_n(&o->host_depth, __ATOMIC_RELAXED) > 0)
        g_ap_host++;
    else if (tl[0]) {
        tl[1] = 1;
        g_ap_deferred++;
    } else {
        o->ap_rip = rip;
        o->ap_pending = 1;
        to = (uint64_t)(uintptr_t)kern_ap_stub;
    }
    if (!plat_intr_resume(o->hthr, to)) {
        o->ap_pending = 0;
        g_ap_fail++;
    } else if (to) {
        g_ap_sent++;
        r = AP_SENT;
    }
    if (r == AP_SENT && g_ap_log < AP_LOG_N) {
        g_ap_log++;
        rt_log("kernel: interrupt %#x p%d at exe+%#llx rsp %#llx for %#x p%d", o->handle, o->prio,
               (unsigned long long)(o->ap_rip - plat_exe_base()), (unsigned long long)rsp, w->handle, w->prio);
    }
    return r;
}

// ---- TOTK_CORE_DIAG=1: why ready threads wait for a virtual core, and for how long
// Each core wait is split into classes: the owner asked to give the core up ran game code (DG_GAME, the part an
// asynchronous preemption would remove), was in a host call or SVC that kept the core (DG_HOST), every owner the waiter
// may displace was of better or equal priority (DG_EQ: Horizon waits too), or the worse owners were claimed by better
// waiters (DG_NOCORE). Per 60 presents: time per frame and a wait-length histogram per class, the owners that cost
// most; a line per present over 25 ms; a line per wait with over 2 ms of DG_GAME (where the owner reached its
// checkpoint), and one host RIP sample of the owner per such wait (exe RVA, for totk.map).
enum { DG_GAME, DG_HOST, DG_EQ, DG_NOCORE, DG_N };
static const char *const dg_name[DG_N] = {"game", "host", "eq", "nocore"};
#define DG_NB 8   // wait lengths: < 0.05, 0.25, 1, 2, 4, 8, 16 ms, longer
static const uint64_t dg_edge[DG_NB - 1] = {50000, 250000, 1000000, 2000000, 4000000, 8000000, 16000000};
#define DG_LONG_LINES 400
#define DG_SAMPLES 600
#define DG_OWN 32
int kern_host_track;
static int g_diag = -1;
typedef struct {
    uint64_t ns[DG_N], n[DG_N], hist[DG_N][DG_NB];                    // this window
    struct { uint32_t h; int prio, cls; uint64_t ns; } own[DG_OWN];   // this window: owners by class
    uint64_t long_frames, long_game_frames;
} DgWindow;
static DgWindow g_dgw;
static uint64_t g_dgf[DG_N], g_dgfr[DG_N];   // this frame: all threads, the render thread
static uint64_t g_dg_samples, g_dg_lines, g_sync36, g_sync36_flag;

static void diag_init(void) {
    if (g_diag >= 0) return;
    const char *e = cfg_get("TOTK_CORE_DIAG");
    g_diag = e && *e && strcmp(e, "0");
    if (g_diag) {
        kern_host_track = 1;
        rt_log("core-diag: on (TOTK_CORE_DIAG)");
    }
    if (rt_trace & RT_TRACE_SCHED) plat_thread_spawn(pc_sampler, NULL, "pc-sampler", 0);
}

// ---- TOTK_TRACE=sched: where the presenting thread's lifted code runs. A thread of its own samples the render
// thread's current guest pc about 50 times a second into a histogram; windows in which the thread waits are not
// counted (the waits have their own accounting). The report at exit names the hottest addresses through the map
// (ldr_describe) - the stall attributions showed the render thread executing guest code, and this says where.
#define PC_SLOTS 4096
typedef struct { uint64_t pc, n; } PcSample;
static PcSample g_pc_samples[PC_SLOTS];
static uint64_t g_pc_n, g_pc_blocked, g_pc_start;

// The same samples again, but only those since the previous frame end: what the presenting thread
// executed while the current frame ran, which the run-wide histogram hides under the by-design
// pacing. kern_pc_frame_end (perf.c, every present) reports a long frame's samples and clears.
static PcSample g_pc_slow[PC_SLOTS];
static uint64_t g_pc_slow_n;

// The other guest threads: the scene and battle loads run on the game's main thread, and this is where
// their time sits - the presenting thread only paces through those windows.
static PcSample g_pc_thr[PC_SLOTS];
static uint64_t g_pc_thr_n;
static uint64_t g_pc_stale;   // samples dropped because their pc sat on a host-function address with no call in flight
static uint64_t g_pc_lift_start, g_pc_lift_body;   // lifted samples at a function's first instruction vs inside it
static PcSample g_pc_slow_thr[PC_SLOTS];   // the all-threads window since the last frame end (long-frame report)
static uint64_t g_pc_slow_thr_n;

static void pc_add_to(PcSample *tab, uint64_t pc) {
    uint32_t i = (uint32_t)(((pc >> 2) * 0x9E3779B97F4A7C15ull) >> 40) & (PC_SLOTS - 1);
    for (uint32_t probe = 0; probe < PC_SLOTS; probe++, i = (i + 1) & (PC_SLOTS - 1)) {
        if (!tab[i].pc) {
            tab[i] = (PcSample){pc, 1};
            return;
        }
        if (tab[i].pc == pc) {
            tab[i].n++;
            return;
        }
    }
    uint32_t floor = 0;   // full: the rarest entry gives way, the histogram stays representative of the hot code
    for (uint32_t k = 1; k < PC_SLOTS; k++)
        if (tab[k].n < tab[floor].n) floor = k;
    tab[floor] = (PcSample){pc, 1};
}

// The dispatched entry of the lifted function (or merged region) containing pc, 0 when pc lies outside
// every linked module's code. Large guest functions share one lifted entry, so a frame inside such a
// region names the region's entry, not the guest function that happens to own the address.
static uint64_t pc_fn_of(uint64_t pc) {
    static RtModule mods[16];
    static int n;
    if (!n) n = rt_linked_modules(mods, 16);
    for (int i = 0; i < n; i++) {
        const RtModule *m = &mods[i];
        if (pc < m->base || pc >= m->base + m->size || !m->count) continue;
        uint64_t lo = 0, hi = m->count - 1, best = 0;
        while (lo <= hi) {
            uint64_t mid = (lo + hi) / 2;
            if (m->addrs[mid] <= pc) { best = m->addrs[mid]; lo = mid + 1; }
            else hi = mid - 1;
        }
        return best;
    }
    return 0;
}

// Whether pc is a lifted function's first instruction: a pin from a finished call sits there (logs89 put
// SignalLightEvent's whole all-thread share on its entry), executing code spreads through the body.
static int pc_fn_start(uint64_t pc) {
    return pc_fn_of(pc) == pc;
}

// A sample whose pc sits on a host-function address names executing code only while a call to that slot is in
// flight (hostfn_inflight); past the return the Cpu's pc stays pinned there until the next dispatch - the logs88
// capture still put 14% of all-thread samples on the two nn::os getters whose timed total was 2% of the run.
static int pc_live(uint64_t pc) {
    if (!hostfn_name(pc) || hostfn_inflight(pc)) return 1;
    g_pc_stale++;
    return 0;
}

// Windowed copies of the three histograms (every 600 presents, see pc_window_report): the run-wide ones above only
// print at exit and the slow-frame ones only for frames over ~100 ms, so a steady 25 ms frame never named its hot code.
static PcSample g_win_render[PC_SLOTS], g_win_thr[PC_SLOTS], g_win_frames[PC_SLOTS];
static uint64_t g_win_render_n, g_win_render_blocked, g_win_thr_n, g_win_frames_n;

static void pc_sample_add(uint64_t pc) {
    if (!pc_live(pc)) return;
    if (pc_fn_start(pc)) g_pc_lift_start++; else g_pc_lift_body++;
    pc_add_to(g_win_render, pc);
    g_win_render_n++;
    pc_add_to(g_pc_samples, pc);
    pc_add_to(g_pc_slow, pc);
    g_pc_slow_n++;
}

// Frame chains. The Cpu's pc only names the last dispatched entry - inside lifted code it stays pinned
// there for the whole call, and after the return it pins the callee's entry. The guest frame chain fixes
// this: every lifted prologue stores [fp] = caller fp and [fp + 8] = the return address into the caller,
// so a walk from the thread's fp names every function on the stack, the callers that pc sampling cannot
// see. Depth 0 is the pinned pc's own function; each frame beyond it attributes the sample to the caller
// at its saved return address. Frames are validated against the thread's stack range and the linked
// modules before any load, so a corrupt or foreign chain just ends the walk.
static PcSample g_pc_frames[PC_SLOTS];     // run-wide, every sampled thread
static uint64_t g_pc_frames_n;
static PcSample g_pc_slow_frames[PC_SLOTS];   // the since-last-frame window (the long-frame report)
static uint64_t g_pc_slow_frames_n;

static void pc_frames_add(RtThread *t, uint64_t pc) {
    Cpu *c = t->cur;
    uint64_t f = pc_fn_of(pc);
    if (f) {
        pc_add_to(g_win_frames, f);
        g_win_frames_n++;
        pc_add_to(g_pc_frames, f);
        pc_add_to(g_pc_slow_frames, f);
        g_pc_frames_n++;
        g_pc_slow_frames_n++;
    }
    uint64_t fp = c->x[29];
    for (int i = 0; i < 8 && fp; i++) {
        if (fp & 7 || fp >= t->stack_top || fp < t->stack_top - 0x2000000ull || !plat_mem_readable(fp, 16)) return;
        uint64_t lr = LD64(fp + 8), nfp = LD64(fp);
        f = pc_fn_of(lr);
        if (!f) return;
        pc_add_to(g_win_frames, f);
        g_win_frames_n++;
        pc_add_to(g_pc_frames, f);
        pc_add_to(g_pc_slow_frames, f);
        g_pc_frames_n++;
        g_pc_slow_frames_n++;
        if (nfp <= fp) return;
        fp = nfp;
    }
}

static void pc_sampler(void *arg) {
    (void)arg;
    g_pc_start = kern_now_ns();
    for (;;) {
        if (!(rt_trace & RT_TRACE_SCHED)) return;
        plat_sleep_ms(20);
        lock();
        RtThread *t = g_render;
        if (t && t->cur) {
            if (t->wkind == W_NONE) {
                pc_sample_add(t->cur->pc);
                pc_frames_add(t, t->cur->pc);
                g_pc_n++;
            } else {
                g_pc_blocked++;
                g_win_render_blocked++;
            }
        }
        // The other guest threads: the scene and battle loads run on the game's main thread, and this is
        // where their time sits - the presenting thread only paces through those windows. Skipped: the
        // presenting thread itself and everything blocked on a kernel wait. A thread without a core is
        // skipped too: its cur->pc is stale (the logs87 A/B put 15-22% of all-thread samples on the two
        // nn::os getters whose timed total was 0.2% of the run - coreless workers keep the pc of their last
        // getter call), so only a thread that currently holds a core names executing code.
        for (t = g_all; t; t = t->all) {
            if (t == g_render || !t->cur || t->cur_core < 0) continue;
            if (t->wkind == W_NONE) {
                if (!pc_live(t->cur->pc)) continue;
                if (pc_fn_start(t->cur->pc)) g_pc_lift_start++; else g_pc_lift_body++;
                pc_add_to(g_pc_thr, t->cur->pc);
                pc_add_to(g_win_thr, t->cur->pc);
                g_win_thr_n++;
                pc_add_to(g_pc_slow_thr, t->cur->pc);
                pc_frames_add(t, t->cur->pc);
                g_pc_thr_n++;
                g_pc_slow_thr_n++;
            }
        }
        unlock();
    }
}

static int pc_by_n(const void *a, const void *b) {
    uint64_t x = ((const PcSample *)a)->n, y = ((const PcSample *)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void pc_window_one(const char *what, PcSample *tab, uint64_t total, int top) {
    static PcSample s[PC_SLOTS];   // called from one thread (the presenting thread), never concurrently
    int n = 0;
    lock();
    for (int i = 0; i < PC_SLOTS; i++)
        if (tab[i].pc) s[n++] = tab[i];
    memset(tab, 0, sizeof(PcSample) * PC_SLOTS);
    unlock();
    if (!n || !total) return;
    qsort(s, n, sizeof *s, pc_by_n);
    rt_log("pc-window: %s, %llu samples:", what, (unsigned long long)total);
    for (int i = 0; i < n && i < top; i++) {
        char d[96];
        rt_log("pc-window:   %5.1f%%  %s", 100.0 * s[i].n / total, ldr_describe(s[i].pc, d, sizeof d));
    }
}

// Every 600 presents (trace=sched): the hottest lifted code of the last window, for the presenting thread, for all the
// other guest threads that held a core, and through the frame chains (every function on those stacks), then cleared.
static void pc_window_report(uint64_t frame, uint64_t window) {
    lock();
    uint64_t rn = g_win_render_n, rb = g_win_render_blocked, tn = g_win_thr_n, fnn = g_win_frames_n;
    g_win_render_n = g_win_render_blocked = g_win_thr_n = g_win_frames_n = 0;
    unlock();
    rt_log("pc-window: frame %llu: last %llu presents; presenting thread %llu samples running, %llu blocked",
           (unsigned long long)frame, (unsigned long long)window, (unsigned long long)rn, (unsigned long long)rb);
    pc_window_one("presenting thread", g_win_render, rn, 16);
    pc_window_one("all other guest threads holding a core", g_win_thr, tn, 24);
    pc_window_one("frame chains, every function on those stacks (over stack depth)", g_win_frames, fnn, 24);
}

// The exit report: the hottest pcs of the presenting thread, named through the map. The histogram has a single
// writer (the sampler), so the copy under the lock is consistent. The crash variant (kern_pc_report_crash, run
// from the crash reporter) reads without the kernel mutex: the crashing thread may hold it, and blocking inside
// the crash reporter risks a hang - a torn read only skews a report that names orders of magnitude anyway.
static void pc_report(int crashed) {
    if (!(rt_trace & RT_TRACE_SCHED)) return;
    int l = !crashed;
    if (l) lock();
    PcSample s[PC_SLOTS];
    int n = 0;
    for (int i = 0; i < PC_SLOTS; i++)
        if (g_pc_samples[i].pc) s[n++] = g_pc_samples[i];
    uint64_t total = g_pc_n, blocked = g_pc_blocked, span = g_pc_start ? kern_now_ns() - g_pc_start : 0;
    if (l) unlock();
    if (n) {
        qsort(s, n, sizeof *s, pc_by_n);
        rt_log("pc-samples: %llu of the presenting thread over %.1f s (%llu samples while blocked, not counted); the "
               "hottest lifted code:",
               (unsigned long long)total, span / 1e9, (unsigned long long)blocked);
        for (int i = 0; i < n && i < 8; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * s[i].n / total, ldr_describe(s[i].pc, d, sizeof d));
        }
    } else {
        rt_log("pc-samples: the presenting thread had not started, stayed blocked, or never presented");
    }
    // The other guest threads: where the scene and battle loads actually ran.
    int tn = 0;
    PcSample ts[PC_SLOTS];
    uint64_t ttotal = 0;
    for (int i = 0; i < PC_SLOTS; i++)
        if (g_pc_thr[i].pc) {
            ts[tn++] = g_pc_thr[i];
            ttotal += g_pc_thr[i].n;
        }
    if (tn) {
        qsort(ts, tn, sizeof *ts, pc_by_n);
        rt_log("pc-samples: all threads, %llu samples; the hottest lifted code:", (unsigned long long)ttotal);
        for (int i = 0; i < tn && i < 8; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * ts[i].n / ttotal, ldr_describe(ts[i].pc, d, sizeof d));
        }
    }
    // The same samples, attributed through the guest frame chains: every function that was on a stack,
    // including the callers that the pinned pc cannot name. Frame counts sum over stack depth, so a
    // function high in many chains accumulates heavily; read the list as where executing code lives.
    int fn = 0;
    PcSample fs[PC_SLOTS];
    uint64_t ftotal = g_pc_frames_n;
    for (int i = 0; i < PC_SLOTS; i++)
        if (g_pc_frames[i].pc) fs[fn++] = g_pc_frames[i];
    if (fn) {
        qsort(fs, fn, sizeof *fs, pc_by_n);
        rt_log("pc-samples: frame chains, %llu samples over stack depth; the hottest stack frames:",
               (unsigned long long)ftotal);
        for (int i = 0; i < fn && i < 8; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * fs[i].n / ftotal, ldr_describe(fs[i].pc, d, sizeof d));
        }
    }
    // The run's submit-path totals against the sample shares above: the logs90 contradiction (40.6% of the
    // presenting samples inside nvnQueueSubmitCommands against ~5-14% per-window wall) reads correctly only
    // against a run-wide wall.
    uint64_t sp, sb;
    nvn_submit_ns_all(&sp, &sb);
    if (sp || sb)
        rt_log("pc-samples: the run's submit path: prepare %.1f ms, backend %.1f ms", sp / 1e6, sb / 1e6);
    uint64_t stale = g_pc_stale, lift_start = g_pc_lift_start, lift_body = g_pc_lift_body;
    if (l) g_pc_stale = g_pc_lift_start = g_pc_lift_body = 0;
    if (stale)
        rt_log("pc-samples: %llu more samples sat on host-function addresses with no call in flight (stale pc) and "
               "are not counted above",
               (unsigned long long)stale);
    if (lift_start + lift_body)
        rt_log("pc-samples: %llu of %llu lifted samples sat at a function's first instruction (a pin left by the "
               "last call); the rest spread through function bodies",
               (unsigned long long)lift_start, (unsigned long long)(lift_start + lift_body));
}

void kern_pc_report(void) { pc_report(0); }

// The crash reporter's variant: same histograms, no locking (see above).
void kern_pc_report_crash(void) { pc_report(1); }

// The presenting thread reached the end of a frame that took frame_ns: every frame clears the
// since-last-frame histograms, and a frame of 150 ms or more reports what the presenting thread ran and - the
// new part - what the other guest threads ran during the same window: the battle-entry and scene-load stalls
// are the game's own loading work on its main thread, which the presenting thread only paces through, so the
// presenting-only report showed nothing during them (logs88: a 2063 ms frame with a single sample).
void kern_pc_frame_end(uint64_t frame_ns) {
    if (!(rt_trace & RT_TRACE_SCHED)) return;
    lock();
    uint64_t total = g_pc_slow_n, thr_total = g_pc_slow_thr_n, fr_total = g_pc_slow_frames_n;
    PcSample s[PC_SLOTS], ts[PC_SLOTS], fs[PC_SLOTS];
    int n = 0, tn = 0, fn = 0;
    for (int i = 0; i < PC_SLOTS; i++) {
        if (g_pc_slow[i].pc) s[n++] = g_pc_slow[i];
        if (g_pc_slow_thr[i].pc) ts[tn++] = g_pc_slow_thr[i];
        if (g_pc_slow_frames[i].pc) fs[fn++] = g_pc_slow_frames[i];
    }
    memset(g_pc_slow, 0, sizeof g_pc_slow);
    memset(g_pc_slow_thr, 0, sizeof g_pc_slow_thr);
    memset(g_pc_slow_frames, 0, sizeof g_pc_slow_frames);
    g_pc_slow_n = g_pc_slow_thr_n = g_pc_slow_frames_n = 0;
    unlock();
    if (frame_ns < 150ull * 1000000ull) return;
    if (n) {
        qsort(s, n, sizeof *s, pc_by_n);
        rt_log("pc-samples: the %.1f ms frame ran %llu samples on the presenting thread; the hottest lifted code:",
               frame_ns / 1e6, (unsigned long long)total);
        for (int i = 0; i < n && i < 5; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * s[i].n / total, ldr_describe(s[i].pc, d, sizeof d));
        }
    }
    if (tn) {
        qsort(ts, tn, sizeof *ts, pc_by_n);
        rt_log("pc-samples:   the same window, other threads: %llu samples; the hottest lifted code:",
               (unsigned long long)thr_total);
        for (int i = 0; i < tn && i < 8; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * ts[i].n / thr_total, ldr_describe(ts[i].pc, d, sizeof d));
        }
    }
    if (fn) {
        qsort(fs, fn, sizeof *fs, pc_by_n);
        rt_log("pc-samples:   the same window, frame chains: %llu samples over stack depth; the hottest stack "
               "frames:",
               (unsigned long long)fr_total);
        for (int i = 0; i < fn && i < 5; i++) {
            char d[96];
            rt_log("  %5.1f%%  %s", 100.0 * fs[i].n / fr_total, ldr_describe(fs[i].pc, d, sizeof d));
        }
    }
}

int kern_core_diag_on(void) { return g_diag > 0; }

// A tracked host call or SVC returned to depth 0 with a preempt request pending (host.h); on the thread itself.
void kern_host_left(void *thread) {
    RtThread *t = thread;
    if (g_diag > 0 && t->dg_kick && t->dg_host_kick && !t->dg_host_end) t->dg_host_end = kern_now_ns();
}

static int dg_in_host(const RtThread *o) { return __atomic_load_n(&o->host_depth, __ATOMIC_RELAXED) > 0; }

static void dg_add(const RtThread *w, int cls, uint64_t ns, uint32_t oh, int oprio) {
    if (!ns) return;
    g_dgw.ns[cls] += ns;
    g_dgf[cls] += ns;
    if (w == g_render) g_dgfr[cls] += ns;
    if (!oh) return;
    int i = 0;
    for (; i < DG_OWN && g_dgw.own[i].ns; i++)
        if (g_dgw.own[i].h == oh && g_dgw.own[i].cls == cls) break;
    if (i == DG_OWN) return;
    g_dgw.own[i].h = oh;
    g_dgw.own[i].prio = oprio;
    g_dgw.own[i].cls = cls;
    g_dgw.own[i].ns += ns;
}

// The waiter's class at the start of its wait, after core_kick claimed (or did not claim) an owner for it.
static int dg_class0(const RtThread *t) {
    if (t->target) return dg_in_host(t->target) ? DG_HOST : DG_GAME;
    for (int i = 0; i < NCORE; i++)
        if (core_allowed(t, i) && g_core_owner[i] && g_core_owner[i]->prio > t->prio) return DG_NOCORE;
    return DG_EQ;
}

// The waiter got a core: split [dg_since, now] by what the owner that released it did after its preempt request.
static void dg_done(RtThread *t) {
    uint64_t now = kern_now_ns(), t0 = t->dg_since, w = now - t0;
    t->dg_since = 0;
    if (!t0) return;
    const struct DgRel *r = &t->dg_rel;
    uint64_t part[DG_N] = {0};
    uint32_t oh = t->target ? t->target->handle : r->h;
    int oprio = t->target ? t->target->prio : r->prio;
    if (r->pre && r->kick) {
        uint64_t k = r->kick > t0 ? (r->kick < now ? r->kick : now) : t0;
        part[t->dg_cls] += k - t0;
        if (r->host) {
            uint64_t he = r->host_end > k && r->host_end < now ? r->host_end : now;
            part[DG_HOST] += he - k;
            part[DG_GAME] += now - he;
        } else
            part[DG_GAME] += now - k;
        oh = r->h;
        oprio = r->prio;
    } else
        part[t->dg_cls] += w;
    int top = 0;
    for (int c = 0; c < DG_N; c++) {
        dg_add(t, c, part[c], oh, oprio);
        if (part[c] > part[top]) top = c;
    }
    int b = 0;
    while (b < DG_NB - 1 && w >= dg_edge[b]) b++;
    g_dgw.n[top]++;
    g_dgw.hist[top][b]++;
    if ((part[DG_GAME] >= 2000000 || part[DG_HOST] >= 2000000) && g_dg_lines < DG_LONG_LINES) {
        g_dg_lines++;
        char a[128], l[128];
        rt_log("core-diag: wait %.2f ms (game %.2f host %.2f): %#x p%d mask %llx; released by %#x p%d%s at %s lr %s",
               w / 1e6, part[DG_GAME] / 1e6, part[DG_HOST] / 1e6, t->handle, t->prio, (unsigned long long)t->mask, r->h,
               r->prio, r->pre ? " (preempted)" : "", r->pc ? ldr_describe(r->pc, a, sizeof a) : "-",
               r->lr ? ldr_describe(r->lr, l, sizeof l) : "-");
    }
    t->target = NULL;
    memset(&t->dg_rel, 0, sizeof t->dg_rel);
}

// Once per long DG_GAME or DG_HOST wait: where the owner's host thread runs (module and offset), its latest SVC and
// its guest lr. Holding G; the owner is resumed before anything that could take a lock it holds.
static void dg_sample(RtThread *t) {
    RtThread *o = t->target;
    if (!o || o->cur_core < 0 || !o->hthr || g_dg_samples >= DG_SAMPLES) return;
    uint64_t rip, rsp;
    if (!plat_intr_stop(o->hthr, &rip, &rsp)) return;
    int depth = __atomic_load_n(&o->host_depth, __ATOMIC_RELAXED);
    plat_intr_resume(o->hthr, 0);
    g_dg_samples++;
    char mn[256] = "?";
    uintptr_t m = 0;
    plat_module_of((uintptr_t)rip, mn, sizeof mn, &m);
    char lr[128];
    rt_log("core-diag: sample owner %#x p%d depth %d rip %s+%#llx, last svc %#x, guest lr %s (waiter %#x p%d, %s, "
           "%.2f ms)", o->handle, o->prio, depth, mn, (unsigned long long)(rip - m), o->dg_svc,
           o->cur ? ldr_describe(o->cur->x[30], lr, sizeof lr) : "-", t->handle, t->prio,
           t->dg_cls == DG_HOST ? "host" : "game", (kern_now_ns() - t->dg_since) / 1e6);
}


// perf_present, every present: a line for a present over 25 ms, the 60-present summary.
void kern_core_diag_frame(uint64_t frame, uint64_t interval_ns) {
    if (g_ap > 0 && frame && frame % 600 == 0) {   // TOTK_ASYNC_PREEMPT counters since the start
        lock();
        uint64_t v[8] = {g_ap_sent, g_ap_taken, g_ap_host, g_ap_pc, g_ap_deferred, g_ap_fail, g_ap_spin_ok, g_sync36};
        unlock();
        rt_log("kernel: frame %llu: asynchronous preemption: %llu interrupted, %llu cores given up there; refused: "
               "%llu in a host call, %llu outside game code, %llu preemption disabled, %llu failed; %llu waits ended "
               "in the first spin; SVC 0x36 %llu",
               (unsigned long long)frame, (unsigned long long)v[0], (unsigned long long)v[1], (unsigned long long)v[2],
               (unsigned long long)v[3], (unsigned long long)v[4], (unsigned long long)v[5], (unsigned long long)v[6],
               (unsigned long long)v[7]);
    }
    if (g_diag <= 0) return;
    DgWindow w;
    uint64_t f[DG_N], fr[DG_N], s36, s36f;
    lock();
    g_render = tcur;
    memcpy(f, g_dgf, sizeof f);
    memcpy(fr, g_dgfr, sizeof fr);
    memset(g_dgf, 0, sizeof g_dgf);
    memset(g_dgfr, 0, sizeof g_dgfr);
    int lng = interval_ns > 25000000ull;
    if (lng) {
        g_dgw.long_frames++;
        if (f[DG_GAME] > 1000000) g_dgw.long_game_frames++;
    }
    int rep = frame && frame % 60 == 0;
    if (rep) {
        w = g_dgw;
        memset(&g_dgw, 0, sizeof g_dgw);
    }
    s36 = g_sync36;
    s36f = g_sync36_flag;
    unlock();
    if (lng)
        rt_log("core-diag: frame %llu: %.1f ms; core wait game %.2f host %.2f eq %.2f nocore %.2f ms; render thread game "
               "%.2f host %.2f eq %.2f nocore %.2f ms",
               (unsigned long long)frame, interval_ns / 1e6, f[0] / 1e6, f[1] / 1e6, f[2] / 1e6, f[3] / 1e6,
               fr[0] / 1e6, fr[1] / 1e6, fr[2] / 1e6, fr[3] / 1e6);
    if (!rep) return;
    char s[1024];
    int o = 0;
    for (int c = 0; c < DG_N; c++) {
        o += snprintf(s + o, sizeof s - o, "%s %.3f ms/frame %llu waits [", dg_name[c], w.ns[c] / 60e6,
                      (unsigned long long)w.n[c]);
        for (int b = 0; b < DG_NB; b++)
            o += snprintf(s + o, sizeof s - o, "%s%llu", b ? " " : "", (unsigned long long)w.hist[c][b]);
        o += snprintf(s + o, sizeof s - o, "]%s", c < DG_N - 1 ? "; " : "");
    }
    rt_log("core-diag: frames %llu-%llu: %s; long frames %llu (game wait > 1 ms in %llu); SVC 0x36 %llu (flag set %llu)",
           (unsigned long long)frame - 59, (unsigned long long)frame, s, (unsigned long long)w.long_frames,
           (unsigned long long)w.long_game_frames, (unsigned long long)s36, (unsigned long long)s36f);
    o = 0;
    for (int k = 0; k < 6; k++) {
        int bi = -1;
        for (int i = 0; i < DG_OWN; i++)
            if (w.own[i].ns && (bi < 0 || w.own[i].ns > w.own[bi].ns)) bi = i;
        if (bi < 0) break;
        o += snprintf(s + o, sizeof s - o, " %#x p%d %s %.3f;", w.own[bi].h, w.own[bi].prio, dg_name[w.own[bi].cls],
                      w.own[bi].ns / 60e6);
        w.own[bi].ns = 0;
    }
    if (o) rt_log("core-diag: owners (ms/frame):%s", s);
}

static void core_count(void) {
    int n = 0;
    for (int i = 0; i < NCORE; i++) n += g_core_owner[i] != NULL;
    if (n > g_held_max) g_held_max = n;
}

static struct DgRel g_dg_rel;   // TOTK_CORE_DIAG: the owner core_put is releasing, for core_grant

static void core_grant(int c) {
    RtThread *b = NULL, **bp = NULL;
    int bpri = 0;
    for (RtThread **p = &g_core_wait; *p; p = &(*p)->cnext) {
        if (!core_allowed(*p, c)) continue;
        int pr = prio_of(*p);
        if (!b || pr < bpri || (pr == bpri && (*p)->cseq < b->cseq)) {
            b = *p;
            bp = p;
            bpri = pr;
        }
    }
    if (!b) return;
    *bp = b->cnext;
    b->cnext = NULL;
    b->cur_core = c;
    g_core_owner[c] = b;
    core_count();
    if (g_diag > 0) b->dg_rel = g_dg_rel;
    if (rt_trace & RT_TRACE_SCHED) b->grant_at = kern_now_ns();
    plat_cond_signal(&b->cv);
}

static void core_put(RtThread *t) {
    if (t->cur_core < 0) return;
    int c = t->cur_core;
    if (t->preempt && t->pre_since) {   // sched trace: time from the preempt request to this release
        uint64_t d = kern_now_ns() - t->pre_since;
        g_pre_n++;
        g_pre_ns += d;
        if (d > g_pre_max) g_pre_max = d;
        t->npre++;
    }
    t->pre_since = 0;
    if (g_diag > 0) {
        g_dg_rel = (struct DgRel){.kick = t->dg_kick, .host_end = t->dg_host_end, .pc = t->dg_pc, .lr = t->dg_lr,
                                  .host = t->dg_host_kick, .pre = t->preempt, .prio = t->prio, .h = t->handle};
        t->dg_kick = t->dg_host_end = t->dg_pc = t->dg_lr = 0;
        t->dg_host_kick = 0;
    }
    t->cur_core = -1;
    t->preempt = 0;
    g_core_owner[c] = NULL;
    core_grant(c);
}

// Whether a waiter better than t may run on core c.
static int core_better_waiter(const RtThread *t, int c) {
    int tp = prio_of(t);
    for (const RtThread *w = g_core_wait; w; w = w->cnext)
        if (core_allowed(w, c) && prio_of(w) < tp) return 1;
    return 0;
}

// Asks holders to give their cores up, one holder per waiter: waiters best first, each claims the worst holder worse
// than itself on a core it may run on that no better waiter claimed (a request already pending is reused). Asking
// every worse holder made several drop their cores for one waiter; the spare cores went to worse waiters, which asked
// again.
static void core_kick(void) {
    RtThread *w[64];
    int wp[64], op[NCORE], n = 0, claimed = 0;
    for (int i = 0; i < NCORE; i++) op[i] = g_core_owner[i] ? prio_of(g_core_owner[i]) : 0;
    for (RtThread *p = g_core_wait; p && n < 64; p = p->cnext) {
        int i = n++, pp = prio_of(p);
        for (; i > 0 && (wp[i - 1] > pp || (wp[i - 1] == pp && w[i - 1]->cseq > p->cseq)); i--) {
            w[i] = w[i - 1];
            wp[i] = wp[i - 1];
        }
        w[i] = p;
        wp[i] = pp;
    }
    for (int k = 0; k < n && claimed != (1 << NCORE) - 1; k++) {
        int v = -1;
        for (int i = 0; i < NCORE; i++) {
            RtThread *o = g_core_owner[i];
            if ((claimed >> i & 1) || !core_allowed(w[k], i) || !o || op[i] <= wp[k]) continue;
            RtThread *b = v < 0 ? NULL : g_core_owner[v];
            if (!b || op[i] > op[v] || (op[i] == op[v] && o->preempt && !b->preempt)) v = i;
        }
        if (v < 0) continue;
        claimed |= 1 << v;
        RtThread *o = g_core_owner[v];
        w[k]->target = o;
        if (o->preempt) continue;
        if (rt_trace & RT_TRACE_SCHED) {
            o->pre_since = kern_now_ns();
            g_pre_req++;
        }
        if (g_diag > 0) {
            o->dg_kick = kern_now_ns();
            o->dg_host_kick = dg_in_host(o);
            o->dg_host_end = 0;
        }
        __atomic_store_n(&o->preempt, 1, __ATOMIC_RELEASE);
    }
}

// ---- TOTK_TRACE=sched: a core wait long enough to be a visible stall names the holder (#165). The 120-frame
// percentages do not say who held the core, and TOTK_CORE_DIAG's line per wait leaves out waits behind a thread of
// equal priority, which is never asked to give its core up.
#define STALL_NS 100000000ull
#define STALL_LINES 100
static unsigned g_stall_lines;

// Holding G, STALL_NS into t's wait. A holder is stopped only to read where it is, as dg_sample does.
static void stall_report(const RtThread *t, uint64_t ns) {
    for (int i = 0; i < NCORE && g_stall_lines < STALL_LINES; i++) {
        RtThread *o = core_allowed(t, i) ? g_core_owner[i] : NULL;
        if (!o) continue;
        int depth = __atomic_load_n(&o->host_depth, __ATOMIC_RELAXED);
        uint64_t rip = 0, rsp = 0;
        if (o->hthr && plat_intr_stop(o->hthr, &rip, &rsp)) plat_intr_resume(o->hthr, 0);
        else rip = 0;
        char at[192] = "?", lr[128] = "-", mn[128] = "?";
        uint64_t fn = rip ? rt_lifted_function((uintptr_t)rip) : 0;
        uintptr_t base = 0;
        if (fn) ldr_describe(fn, at, sizeof at);
        else if (rip && plat_module_of((uintptr_t)rip, mn, sizeof mn, &base))
            snprintf(at, sizeof at, "host %s+%#llx", mn, (unsigned long long)(rip - base));
        if (o->cur) ldr_describe(o->cur->x[30], lr, sizeof lr);
        g_stall_lines++;
        rt_log("sched: core stall: thread %#x p%d has waited %llu ms for core %d, held by thread %#x p%d%s%s at %s, "
               "guest lr %s", t->handle, prio_of(t), (unsigned long long)(ns / 1000000), i, o->handle, prio_of(o),
               o->is_main ? " (main)" : "", depth > 0 ? " in a host call" : "", at, lr);
    }
}

static void core_take(RtThread *t) {
    if (t->cur_core >= 0) return;
    if (!cores_enabled() || (core_lazy() && !t->need_core)) {
        acct(t, S_RUN);
        return;
    }
    if (!(t->mask & ((1u << NCORE) - 1)))
        rt_fatal("kernel: thread %#x core mask %#llx has no application core", t->handle, (unsigned long long)t->mask);
    int c = t->core >= 0 && t->core < NCORE && core_allowed(t, t->core) && !g_core_owner[t->core] ? t->core : -1;
    for (int i = 0; c < 0 && i < NCORE; i++)
        if (core_allowed(t, i) && !g_core_owner[i]) c = i;
    if (c >= 0) {
        t->cur_core = c;
        g_core_owner[c] = t;
        core_count();
        acct(t, S_RUN);
        return;
    }
    acct(t, S_CORE);
    t->cseq = ++g_wseq;
    t->cnext = g_core_wait;
    g_core_wait = t;
    t->target = NULL;
    if (g_diag > 0) {
        t->dg_since = kern_now_ns();
        memset(&t->dg_rel, 0, sizeof t->dg_rel);
    }
    core_kick();
    if (g_diag > 0) t->dg_cls = dg_class0(t);
    if (g_ap_int && t->target && t->cur_core < 0) {   // most waits end within microseconds: spin before interrupting
        uint64_t end = kern_now_ns() + AP_FIRST_NS;
        unlock();
        while (__atomic_load_n(&t->cur_core, __ATOMIC_RELAXED) < 0 && kern_now_ns() < end) plat_pause();
        lock();
        if (t->cur_core >= 0) g_ap_spin_ok++;
    }
    int sampled = 0, stalled = 0;
    uint64_t stall_from = rt_trace & RT_TRACE_SCHED ? kern_now_ns() : 0;
    while (t->cur_core < 0) {
        uint32_t ms = 0;   // 0: until signalled
        if (g_ap_int && ap_try(t) != AP_NONE) ms = 1;   // the owner keeps its core: again in a millisecond
        int sample = g_diag > 0 && !sampled && (t->dg_cls == DG_GAME || t->dg_cls == DG_HOST);
        if (sample && !ms) ms = 2;
        if (stall_from && !stalled && !ms) ms = STALL_NS / 1000000;
        if (ms) plat_cond_wait_ms(&t->cv, &G, ms);
        else plat_cond_wait(&t->cv, &G);
        if (sample && t->cur_core < 0 && kern_now_ns() - t->dg_since >= 2000000) {
            sampled = 1;
            dg_sample(t);
        }
        if (stall_from && !stalled && t->cur_core < 0 && kern_now_ns() - stall_from >= STALL_NS) {
            stalled = 1;
            stall_report(t, kern_now_ns() - stall_from);
        }
    }
    if (stalled && g_stall_lines < STALL_LINES) {
        g_stall_lines++;
        rt_log("sched: core stall over: thread %#x waited %llu ms", t->handle,
               (unsigned long long)((kern_now_ns() - stall_from) / 1000000));
    }
    if (g_diag > 0) dg_done(t);
    if (t->grant_at) {
        uint64_t d = kern_now_ns() - t->grant_at;
        t->lg_ns += d;
        t->lg_n++;
        if (d > t->lg_max) t->lg_max = d;
        t->grant_at = 0;
    }
    t->target = NULL;
    acct(t, S_RUN);
}

// P1 (run 74): a held thread (rw_hold) must never execute guest code after a wake - the captured
// continuation it would resume is exactly the run-74 poison path (the main sat blocked in S_LOCK at the
// restore, a wake freed it, and it ran the drain-loop chain to its poison store before any safe point
// could stop it: the safe-point gates only act at checkpoints). Called with G held right after every
// block_inner return: a held thread transitions to the forever park instead of returning (no core, S_OFF,
// parked - park_forever's semantics). A no-op for everyone else.
static void pump_or_park(RtThread *t, Cpu *c);   // the replay's main-loop pump (the wake-to-pump
                                                 //  bridge below enters it; defined at the fold sites)
static int rw_wake_pump_carrier_locked(void);    // the pass-0 gate's carrier wake (defined at the
                                                 //  fold sites next to the frame kick's machinery)
static int rw_main_loop_pump;   // the replay's main-loop pump switch (rewind.c enables it at the restore)
static volatile int rw_pump_pass0 = 1;   // Only an actual pump request closes the gate.
                                     // 1 = pass 0 completed (the containers' heads are re-installed),
                                     // 2 = fail-open (the pump blocked or the 2 s cap hit)
static void rw_hold_park(RtThread *t, const char *what) {
    // TOTK_REWIND_QUIESCE (default on): a guest block exit at an ODD phase (the arm or the restore
    // park) parks for the release - the run175/logs175 hypothesis class: a timed wait whose deadline
    // expires mid-restore (the deadline path needs no wake) or a satisfied predicate wakes the thread
    // INSIDE the restore window; with the captured Cpu already applied, its continuation then
    // dispatches out of order against a half-assembled world, and the game's own timeout/cleanup
    // paths run early - the plausible NULL-writer class. Parking converts "run now, out of order"
    // into "run at the release, in order": the deadline's timeout path (and any destructor in it)
    // executes against the fully restored world, after the release's broadcast wakes us. The poll
    // already treats a blocked state as settled, so the barrier stays closed while we wait.
    static signed char rw_quiesce = -1;   // cached: this runs at EVERY guest block exit
    if (rw_quiesce < 0) rw_quiesce = (signed char)rt_knob("REWIND_QUIESCE", "1");
    if ((__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1) &&
        rw_quiesce) {   // TOTK_REWIND_QUIESCE=0 opts out
        acct(t, S_OFF);
        if (t->cur_core >= 0) core_put(t);
        t->preempt = 0;
        t->parked = 1;
        rt_log("rewind: thread %#x %s - parked for the restore window (a guest block exit must not "
               "run while the world is being reassembled)",
               t->handle, what);
        do plat_cond_wait(&t->cv, &G);
        while (__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1);
        // The pass-0 gate (logs176's 0x69 fault): the pump zeroed the loop containers' captured
        // heads right before its first pop (the run-166 cure - the captured occupant's dtor must
        // not run), and a worker released into that window read the zeroed head as its LIST OBJECT
        // (x0 = 0 -> [x0 + 0x8110] faulted). The first registration lands during pass 0's step and
        // re-installs a real head - so a released worker waits for the pump's pass 0 before it
        // resumes. The pump carrier (pending 1) and the pump itself (pending 2) are exempt - the
        // gate exists FOR them. Fail-open: a 2 s cap on the extra wait (no pass 0 in 2 s = the
        // world runs anyway, the old behavior); the pump's own block exit also opens the gate
        // (its step blocked on a held worker - the cycle must break).
        if (rw_quiesce &&
            !__atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) &&
            __atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 0) {
            uint64_t gate_deadline = plat_now_ns() + 2000000000ull;
            int gated = 0;
            int carrier_asked = 0;
            while (!__atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED)) {
                if (plat_now_ns() >= gate_deadline) {
                    __atomic_store_n(&rw_pump_pass0, 2, __ATOMIC_RELAXED);   // fail open for everyone
                    rt_log("rewind: the pass-0 gate timed out - the world releases (the pump's first "
                           "pass never completed)");
                    break;
                }
                // The run286 lesson: the gate can time out while the pump CARRIER (the main,
                // pending 1) is still asleep in its captured condvar - the workers fail open into a
                // world whose frame driver never woke, and the late main pops a queue the running
                // world has diverged around (the bimodal bar: the early-wake runs present, the
                // late-wake runs strand). The gated waits ask for the carrier until it is FOUND (the
                // review #17 finding 7: the request can land after the first scan; the no-carrier
                // outcome is not terminal), then stop - a found carrier's terminal outcomes latch.
                // The pump begins, pass 0 completes, and the gate opens the legal way instead of
                // the fail-open.
                if (!carrier_asked) carrier_asked = rw_wake_pump_carrier_locked();
                gated = 1;
                plat_cond_wait_ns(&t->cv, &G, 200000000ull);
            }
            if (gated && __atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) == 1)
                rt_log("rewind: thread %#x held for the pump's pass 0 - released", t->handle);
        }
        t->parked = 0;
        acct(t, S_OFF);
        rt_log("rewind: thread %#x resumes its captured continuation at the release", t->handle);
    } else if (rw_quiesce &&
               !(__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1) &&
               !__atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) &&
               __atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 2) {
        // The cycle-break: the pump itself blocked while the gate is still closed - its step needs
        // a worker that is gated. Fail open: the gate opens and the held workers run.
        __atomic_store_n(&rw_pump_pass0, 2, __ATOMIC_RELAXED);
        rt_log("rewind: the pump blocked before its first pass completed - the pass-0 gate opens "
               "(the step's dependency runs)");
        for (RtThread *x = g_all; x; x = x->all) plat_cond_broadcast(&x->cv);
    }
    // The wake-to-pump bridge (logs173): a matched main captured at a host-call checkpoint resumed
    // into its captured call tree and BLOCKED inside a host wait that never crosses a lifted gate -
    // its pump request (now set for host-call checkpoints too) starved forever and the world wedged
    // with no frame driver. Every block exit passes here with G held: this is the pump's second
    // entry. The phase guard keeps the capture/park phases out (the pump belongs to the restored
    // world only) - and a request carrier waking at an ODD phase parks for the release instead of
    // falling through into its old svc body (the run220 race: the captured Cpu is already applied,
    // the continuation dispatches, its return rewrites the captured chain, and the decode refuses).
    // The release's broadcast re-checks us; at the even phase the pump branch below runs.
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 1 && rw_main_loop_pump &&
        (__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1)) {
        rt_log("rewind: thread %#x %s with a pending pump request - parked for the restore's release "
               "(the captured continuation must not dispatch before the pump decision)",
               t->handle, what);
        do plat_cond_wait(&t->cv, &G);
        while (__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1);
    }
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 1 && rw_main_loop_pump &&
        !(__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1)) {
        rt_log("rewind: thread %#x %s - the pump request fires at the wake (the captured continuation "
               "blocked before any gate crossing)",
               t->handle, what);
        Cpu *pc_ = t->cur;
        rt_fpcr_sync(pc_);
        unlock();
        t->fault_armed = 1;
        pump_or_park(t, pc_);   // never returns; it consumes the request and marks itself active
                                // (the logs157 lesson: pre-setting 2 here would make its own guard
                                // refuse this very entry as 'already active')
    }
    if (!__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED)) return;
    acct(t, S_OFF);
    if (t->cur_core >= 0) core_put(t);
    t->preempt = 0;
    t->parked = 1;
    rt_log("rewind: thread %#x %s with the hold set - parked (never runs the captured continuation)",
           t->handle, what);
    for (;;) plat_cond_wait(&t->cv, &G);
}

static uint32_t block(RtThread *t, int kind, int64_t ns) {
    t->waker = 0;
    if (ns == 0) {
        uint32_t r = block_inner(t, kind, ns, NULL, 0);
        rw_hold_park(t, "its zero wait returned");
        return r;
    }
    core_put(t);
    t->need_core = 0;   // TOTK_CORE_LAZY: its own wait ends its use of the core number
    acct(t, st_of(kind));
    t->nblk++;
    uint32_t r = block_inner(t, kind, ns, NULL, 0);
    t->cv_returning = kind == W_CONDVAR;
    rw_hold_park(t, "it woke from its block");
    core_take(t);
    t->cv_returning = 0;
    if (t->rw_applied_sp && t->cur) {
        rt_log("rewind: first wait return id %#llx kind %d applied sp %#llx current sp %#llx fp %#llx",
               (unsigned long long)t->id, kind, (unsigned long long)t->rw_applied_sp,
               (unsigned long long)t->cur->sp, (unsigned long long)t->cur->x[29]);
        t->rw_applied_sp = 0;
    }
    return r;
}

// The sync wait with its handle set: the wake paths filter on it (the precise-wake cure,
// logs167). NULL/0 = unfilterable (the session shapes keep the old wake-everyone behavior).
static uint32_t block_sync(RtThread *t, int64_t ns, const uint32_t *hs, int hn) {
    t->waker = 0;
    // The intent clock (logs168): st_since refreshes at every re-block inside the sdk's retry loop,
    // so a join's age reset to 0 forever and the 15 s valve starved. A clock keyed on the handle set
    // starts at the first block of this intent and survives re-blocks; a resolved wait or a new set
    // restarts it. Under G (all callers hold it).
    {
        // Key on the object, not the handle value: h_new reuses freed slots, so a handle-based key
        // would let a fresh join on a reused handle inherit the old intent's clock (the review's
        // finding D). Non-thread firsts fall back to the handle itself.
        void *first = (hs && hn > 0) ? h_peek(hs[0], O_THREAD) : NULL;
        uint64_t key = first ? (uint64_t)(uintptr_t)first : (hs && hn > 0 ? hs[0] : 0);
        if (key != t->sync_key || !t->sync_since) {
            t->sync_since = kern_now_ns();
            t->sync_key = key;
        }
    }
    if (ns == 0) {
        uint32_t r = block_inner(t, W_SYNC, ns, hs, hn);
        rw_hold_park(t, "its zero wait returned");
        return r;
    }
    core_put(t);
    t->need_core = 0;
    acct(t, st_of(W_SYNC));
    t->nblk++;
    uint32_t r = block_inner(t, W_SYNC, ns, hs, hn);
    if (r != R_TIMEOUT) {   // resolved (success/error/cancel): the intent is served - the clock closes
        t->sync_since = 0;
        t->sync_key = 0;
    }
    rw_hold_park(t, "it woke from its block");
    core_take(t);
    return r;
}

int kern_core_away(void) {
    RtThread *t = tcur;
    if (!t || t->cur_core < 0) return 0;
    lock();
    core_put(t);
    acct(t, S_HOST);
    if (rt_trace & RT_TRACE_SCHED)   // the caller as an exe RVA (totk.map)
        t->wobj = (uintptr_t)__builtin_return_address(0) - plat_exe_base();
    unlock();
    return 1;
}

void kern_core_back(int *away) {
    RtThread *t = tcur;
    if (!*away || !t) return;
    lock();
    core_take(t);
    unlock();
    *away = 0;
}

// ---- v27m rewind (rewind.c): the storm-window savestate parks the guest threads while it snapshots or
// restores guest memory. The phase is odd while the threads must stand still (1 at the arm, 3 at the close)
// and even otherwise (0 idle, 2 the window runs after the arm, 4 the rerun runs after the restore - the
// threads resume, the rerun's animation needs them; the base teardown's residue member is kept off the rerun
// by rewind_swallow in the aux host instead). Every safe point parks the calling thread while the phase is
// odd: kern_checkpoint (SVCs and indirect calls), rt_spin_gate (a spin loop has no other safe point) and
// cmd_storm_guard (the clamp loops spin in host code). A parked thread waits on its condition variable under
// G and resumes transparently at the release: the interrupted indirect call or SVC body simply re-runs, now
// over the restored memory. The controller, the thread that drives the rewind, never parks.
volatile int32_t rw_phase;
static RtThread *g_rw_controller;   // under G; the park check reads it racily, and it is stable while odd

void *kern_rewind_self(void) { return tcur; }

// The corruption family's one-shot write watch (memory.c arms the page; thaw_fault lands here on the
// faulting thread): name the guest writer - the kernel thread id, the guest pc and lr (ldr_describe) and
// the argument registers the store's addresses may come from. Runs on the faulting thread inside the
// SIGSEGV handler: no locks, no allocation, async-signal-safe reads only.
void kern_rewind_watch_report(uint64_t addr, int target) {
    RtThread *t = tcur;
    if (!t) {
        uintptr_t rip = plat_fault_rip();
        char who[80];
        rt_log("rewind: the write watch: %#llx written by a HOST thread at %s%s",
               (unsigned long long)addr,
               rip ? ldr_describe(rip, who, sizeof who) : "unknown pc",
               target ? " TARGET" : "");
        return;
    }
    char pc[80], lr[80];
    Cpu *c = t->cur;
    if (!c) {
        rt_log("rewind: the write watch: %#llx written by thread %#llx (no live Cpu context)%s",
               (unsigned long long)addr, (unsigned long long)t->id, target ? " TARGET" : "");
        return;
    }
    rt_log("rewind: the write watch: %#llx written by thread %#llx pc %s lr %s x19 %llx x22 %llx%s",
           (unsigned long long)addr, (unsigned long long)t->id,
           ldr_describe(c->pc, pc, sizeof pc), ldr_describe(c->x[30], lr, sizeof lr),
           (unsigned long long)c->x[19], (unsigned long long)c->x[22], target ? " TARGET" : "");
}

int kern_rewind_am_controller(void) {
    RtThread *t = tcur;
    if (!t) return 0;
    lock();
    int am = t == g_rw_controller;
    unlock();
    return am;
}

void kern_rewind_set_controller(void *p) {
    lock();
    g_rw_controller = p;
    unlock();
}

// The calling thread's safe-point park. Called when the phase looks odd; rechecks under G in case the release
// won the race, and never parks the controller. A thread the rebirth holds (rw_hold: no captured continuation)
// keeps waiting through the release.
static int raw_resume_on(void);                  // TOTK_REWIND_RAW_RESUME
static void checkpoint_pump(RtThread *t, Cpu *c);   // the raw resume: dispatch the record's captured state
static int rw_raw_resume = -1;  // TOTK_REWIND_RAW_RESUME (default on): the checkpoint pump for shapes
                                // the chain decode refuses - the record's captured Cpu is the driver
static int rw_head_zero = -1;   // TOTK_REWIND_HEAD_ZERO (default on): the run-166 cure
static int head_zero_on(void);  // the loop-container head zeroing behind the knob
void kern_rewind_park_current(void) {
    RtThread *t = tcur;
    if (!t) return;
    // The pump request can arrive while this thread is BLOCKED (not parked) - it reaches a safe point
    // only after the release, when the phase is already even and the early return below would skip the
    // wake path. A spinner passes this function every gate iteration, so the check here catches it.
    // State 2 (active) never re-enters: the pump's own dispatches cross safe points, and a re-set
    // request recursed the whole setup through them (run 102).
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 1 && rw_main_loop_pump) {
        // logs157: the 2-store used to happen HERE, before the call - and pump_or_park's re-entry
        // guard tests exactly 2, so the first legit entry was refused as "already active" and the
        // captured continuation re-dispatched instead of pumping. pump_or_park marks itself active
        // now, after its own guard.
        Cpu *pc_ = t->cur;
        rt_fpcr_sync(pc_);
        t->fault_armed = 1;
        pump_or_park(t, pc_);   // never returns
    }
    // The phase-odd park, plus one case: a held thread (rw_hold) parks at its next safe point even at
    // an even phase - it was blocked when the hold was set (run 73: the main sat in S_LOCK at the
    // replay tail, the phase-4 release resumed it straight into its captured continuation), so its
    // waking must stop here instead of running the captured state.
    if (!(__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1) &&
        !__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
        return;
    lock();
    if (t == g_rw_controller ||
        (!((__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1)) &&
         !__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))) {
        unlock();
        return;
    }
    t->parked = 1;
    // A held thread (rw_hold: no captured continuation, the TLR gap) never leaves this loop - a
    // sleeping thread owns no core, so it hands its core back instead of starving the world with it
    // (the forever-park lesson of run 70).
    // F6 (the review): the wake-to-pump bridge above runs BEFORE the hold check - a held main with
    // a pending request is pumped at its first wake instead of staying parked (the pump is the
    // main's defined continuation; TOTK_REWIND_MAIN_PARK's "stays parked" names the no-record gap).
    if (__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED)) {
        if (t->cur_core >= 0) {
            acct(t, S_OFF);
            core_put(t);
        } else if (t->st == S_RUN) {
            acct(t, S_OFF);
        }
    }
    while ((__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1) ||
           __atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
        plat_cond_wait(&t->cv, &G);
    t->parked = 0;
    unlock();
    // The replay's main-loop pump (runs 92/95): a matched main resuming its captured checkpoint re-enters
    // the captured call tree - a LeaveEv/condvar tangle it never leaves (no fault, no completion, no
    // pump). The pump is the main's defined continuation: this thread never returns to the old chain.
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 1 && rw_main_loop_pump) {
        Cpu *pc_ = t->cur;
        rt_fpcr_sync(pc_);
        t->fault_armed = 1;
        pump_or_park(t, pc_);   // never returns: the pump loop ends in park_forever
    }
}

// The threads the rewind sees: every started, not-yet-exited guest thread. The id rides along: a roster slot
// whose thread exited and was freed can be handed to a new thread by the allocator, and only the id tells them
// apart (the rewind fails open on a roster entry it cannot recognize).
int kern_rewind_roster(void **out, uint64_t *ids, int max) {
    int n = 0;
    lock();
    for (RtThread *t = g_all; t && n < max; t = t->all)
        if (t->started && !t->exited) {
            out[n] = t;
            ids[n] = t->id;
            n++;
        }
    unlock();
    return n;
}

// Holding G: is t still a live thread object? A roster thread that exited and was freed is unlinked, and the
// roster pointers the arm stored must not be dereferenced after that.
static int rw_member(RtThread *t) {
    for (RtThread *p = g_all; p; p = p->all)
        if (p == t) return 1;
    return 0;
}

// Asks every roster thread but the controller to stop at its next safe point. The phase alone parks the threads
// there; the request also makes a core owner hand the core over instead of running to its next checkpoint first.
void kern_rewind_park_request(void **roster, const uint64_t *ids, int n) {
    lock();
    for (int i = 0; i < n; i++) {
        RtThread *t = roster[i];
        if (t != g_rw_controller && rw_member(t) && t->id == ids[i])
            __atomic_store_n(&t->preempt, 1, __ATOMIC_RELEASE);
    }
    unlock();
}

// Waits until every roster thread is parked, blocked (any state that cannot run guest code: a host call, a
// core wait, a sleep or a lock - its writes are the wait's own or land after the release) or gone. The
// controller counts as settled. A thread blocked in a host call cannot park: demanding 'parked' from it only
// burns the cap and lets the restore run with a straggler that is actually running guest code (logs139).
// 1 settled, 0 timed out.
int kern_rewind_poll(void **roster, const uint64_t *ids, int n, uint32_t ms) {
    uint64_t end = plat_now_ms() + ms;
    for (;;) {
        int settled = 1;
        lock();
        for (int i = 0; i < n && settled; i++) {
            RtThread *t = roster[i];
            if (t == g_rw_controller || !rw_member(t) || t->id != ids[i]) continue;
            // S_RUN executes, S_HOST is away inside a host call and WILL return to guest code at an
            // arbitrary moment (logs155: the two shader-translation threads returned mid-snapshot,
            // spun in the sdk Enter loop and parked inside the copy - the probe refused the capture;
            // a core-away thread is in flight to a safe point, not settled). Blocked and core-wait
            // states are asleep in the kernel - they cannot run until woken, and their wakeups' writes
            // land on restored pages anyway.
            if (t->parked || t->exited ||
                (t->st != S_RUN && t->st != S_HOST))
                continue;
            settled = 0;
        }
        unlock();
        if (settled) return 1;
        if (plat_now_ms() >= end) return 0;
        plat_sleep_ms(1);
    }
}

// 0 when the live threads still match the arm-time roster (same objects, same ids). A roster thread that exited
// fail-opens the rewind: its teardown (stack unmap, TLS free) already changed memory the snapshot covers, and the
// restore would rewind pages under the corpse's bookkeeping. A thread that started inside the window fails open
// too: the restore would rewind the pages under it. Logs and returns nonzero when the caller must fail open.
int kern_rewind_roster_check(void **roster, const uint64_t *ids, int n) {
    int bad = 0;
    lock();
    for (int i = 0; i < n; i++) {
        RtThread *t = roster[i];
        if (t == g_rw_controller || !rw_member(t) || t->id != ids[i] || !t->exited) continue;
        rt_log("rewind: roster thread %#llx exited inside the window - its teardown already changed the memory "
               "the snapshot covers",
               (unsigned long long)t->id);
        bad = 1;
    }
    for (RtThread *t = g_all; t; t = t->all) {
        if (!t->started || t->exited || t == g_rw_controller) continue;
        int known = 0;
        for (int i = 0; i < n && !known; i++) known = roster[i] == t && ids[i] == t->id;
        if (!known) {
            rt_log("rewind: thread %#llx started inside the window - its pages would be rewound under it",
                   (unsigned long long)t->id);
            bad = 1;
        }
    }
    unlock();
    return bad;
}

// Stores the phase. On a release (even phase) it wakes the parked threads and drops the rewind's own preempt
// requests; a parked thread keeps its request and processes it after waking, like any checkpoint.
// The periodic worker spends most of its active time in indirect calls
// without resumable frames. Identify it by the SDK wait, not a thread ID.
// Publish the odd phase under the wait lock so timeout cannot win the race.
int kern_rewind_begin_park(int32_t phase, uint32_t timeout_ms) {
    uint64_t start = plat_now_ms();
    do {
        lock();
        int ready = 1;
        for (RtThread *t = g_all; t; t = t->all) {
            if (!t->rw_periodic_worker || t->exited || t == g_rw_controller) continue;
            if (t->wkind != W_CONDVAR || t->wkey != 0x70047b0cc8ull ||
                !t->cv_ready || t->fiber || !t->cur || t->cur != t->cpu ||
                t->cur->x[30] != 0x700537fb00ull) ready = 0;
        }
        if (ready) __atomic_store_n(&rw_phase, phase, __ATOMIC_RELAXED);
        unlock();
        if (ready) return 1;
        plat_sleep_ms(1);
    } while (plat_now_ms() - start < timeout_ms);
    rt_log("rewind: periodic worker did not reach its timed wait");
    return 0;
}

void kern_rewind_phase(int32_t phase) {
    lock();
    __atomic_store_n(&rw_phase, phase, __ATOMIC_RELAXED);
    if (!(phase & 1)) {
        for (RtThread *t = g_all; t; t = t->all) {
            // A held thread (rw_hold) keeps its preempt request through the release: the hold must
            // survive the release for a thread that was blocked at it (the run-73 main) - it parks at
            // its next safe point instead of resuming the captured continuation.
            if (t != g_rw_controller && !t->parked && !__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
                t->preempt = 0;
            plat_cond_broadcast(&t->cv);
        }
        if (phase == 0) g_rw_controller = NULL;
    }
    unlock();
}

// bar332 (option A, L1): the staggered release. The plain broadcast above frees the whole parked
// wave in one burst - and g_all is LIFO-prepended, so the walk wakes the NEWEST-created threads
// first: the post-restore interleave runs age-inverse to the captured world's, and the shared
// allocator state (the TlsHeap central + the per-thread caches) walks off the snapshot's runs -
// the 331d endgame's read-0 family. This release replays the captured rank instead: the phase
// flips first (the parked loop's release condition), then each listed thread gets its own cv
// signal in rank order with a short visa between the steps - the woken thread runs while the
// rest stay parked - and the remainder (the unlisted and every held local: its re-park at the
// next safe point is the hold's own design) keeps the plain broadcast. No step ever blocks on
// its woken thread: the visa bounds it, and the fresh g_all walk under G re-verifies liveness.
void kern_rewind_phase_ranked(int32_t phase, const uint64_t *ids, int n, int visa_ms) {
    lock();
    __atomic_store_n(&rw_phase, phase, __ATOMIC_RELAXED);
    unlock();
    int signals = 0;
    for (int i = 0; i < n; i++) {
        lock();
        for (RtThread *t = g_all; t; t = t->all) {
            if (t->id != ids[i] || t == g_rw_controller)
                continue;
            if (!t->parked && !__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
                t->preempt = 0;   // the parity: a parked thread KEEPS its request and processes it after waking
            plat_cond_signal(&t->cv);   // the parked loop waits on its own cv: the signal releases exactly this thread
            signals++;
        }
        unlock();
        if (i + 1 < n && visa_ms > 0)
            plat_sleep_ms((uint32_t)visa_ms);   // the visa: never under G
    }
    lock();   // the remainder: the plain even-phase broadcast (held locals re-park harmlessly)
    for (RtThread *t = g_all; t; t = t->all) {
        if (t != g_rw_controller && !t->parked && !__atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
            t->preempt = 0;
        plat_cond_broadcast(&t->cv);
    }
    if (phase == 0) g_rw_controller = NULL;
    unlock();
    if (signals > 0)
        rt_log("rewind: stagger: %d cv signal(s) over %d rank step(s), visa %d ms - the wave replayed "
               "the captured order", signals, n, visa_ms);
}

// v27m.4: the parked threads' checkpoint contexts. The restore rewinds the heap, the alias and the moved
// stacks to the arm-time world; a released thread resuming its CLOSE-time checkpoint continuation walks
// arm-time memory with close-time register state (logs142: the destruction chain faulted on a restored
// bucket table). The save copies every roster thread's live Cpu at the arm (phase 1: parked or blocked -
// the Cpu is stable in both) plus the Cpu pointer each context lives in (the close's identity check: a
// fiber switch inside the window invalidates the reborn context). The arm controller - the Play's
// executor - is neither saved nor reborn (v27m.6, logs144): a reborn stash's pc is the Play call's return
// site - mid-function, and the dispatcher rejects non-function-start pcs outright. The executor keeps its
// CLOSE-time checkpoint Cpu (its pc is a valid function start there) and resumes its walker over the
// restored world, pulling the rerun's closing teardown from the queue.
int kern_rewind_save_cpus(void **roster, const uint64_t *ids, int n, void *self, Cpu *out, void **curs) {
    int saved = 0;
    lock();
    for (int i = 0; i < n; i++) {
        RtThread *t = roster[i];
        if (!rw_member(t) || t->id != ids[i]) {
            memset(&out[i], 0, sizeof out[i]);
            curs[i] = NULL;
            continue;
        }
        if (t == self) {   // the executor keeps its close-time checkpoint Cpu - restore_cpus skips this slot
            memset(&out[i], 0, sizeof out[i]);
            curs[i] = NULL;
            continue;
        }
        curs[i] = t->cur;
        out[i] = *t->cur;
        saved++;
    }
    unlock();
    return saved;
}

// The write-back (close, before the release): every saved thread's live context becomes its arm-time
// checkpoint state, so on the release each resumes its arm-time continuation over the arm-time world and
// its intact arm-time stack frames. The close thread itself (self, the driver) is skipped - it is mid-host
// call here, actively using its context. A thread whose cur pointer changed since the arm (a fiber switch)
// is skipped: its arm-time context belongs to another fiber. Returns the restored count.
int kern_rewind_restore_cpus(void **roster, const uint64_t *ids, int n, void *self, const Cpu *in, void **curs) {
    int done = 0, skipped = 0;
    lock();
    for (int i = 0; i < n; i++) {
        RtThread *t = roster[i];
        if (t == self || !rw_member(t) || t->id != ids[i] || !curs[i]) continue;
        if (t->cur != curs[i]) {
            skipped++;
            continue;
        }
        *t->cur = in[i];
        t->cur->excl_addr = ~0ull;   // the captured reservation cannot survive the restore: the monitor
                                     // clears at every real context switch, and a stale pair would make
                                     // the thread's first stx fail once
        done++;
    }
    unlock();
    if (skipped)
        rt_log("rewind: %d thread context(s) skipped at the restore (the thread switched contexts inside "
               "the window)",
               skipped);
    return done;
}

// ---- the multi-thread rebirth (the local replay restores every captured thread, not just the main). A local
// thread whose TLR block address equals a record's keeps its block: the restored world references the thread
// object at exactly that address, so the match is an identity, not a heuristic. Records with no local thread
// are born here; local threads with no record are held across the release (rw_hold), because their own
// continuations were built against a world the restore has replaced.

// Keeps t parked (or holds it at birth) through the release. The held threads never resume; the process ends
// at the present cap with the readout logged.
void kern_rewind_hold(void *p, int on) {
    RtThread *t = p;
    if (!t) return;
    lock();
    __atomic_store_n(&t->rw_hold, on, __ATOMIC_RELAXED);
    if (on && t->parked) {
        // A held thread never leaves the park loop - a sleeping thread owns no core (run 70's
        // forever-park lesson). The park-entry release in kern_rewind_park_current only fires for
        // threads that park AFTER the hold is set; an already-parked thread (the main at the replay
        // restore) needs the release here.
        if (t->cur_core >= 0) {
            acct(t, S_OFF);
            core_put(t);
        } else if (t->st == S_RUN) {
            acct(t, S_OFF);
        }
    }
    if (on && !t->parked) {
        // A held thread that was BLOCKED at the hold (the run-73 main: S_LOCK at the restore) leaves
        // its block on the release and runs guest code - the preempt request stops it at its next
        // safe point (kern_checkpoint / rt_spin_gate), where the phase-4 hold gate parks it.
        t->preempt = 1;
    }
    if (!on) plat_cond_broadcast(&t->cv);
    unlock();
}

uint64_t kern_rewind_tlr(void *p) {
    RtThread *t = p;
    return t && t->tlr ? (uint64_t)(uintptr_t)t->tlr : 0;
}

// Marks a matched thread (the main) to enter the pump at its next park release instead of resuming the
// captured checkpoint (runs 92/95). One-shot: the pump consumes the thread for good.
void kern_rewind_pump_request(void *p) {
    RtThread *t = p;
    if (t) {
        __atomic_store_n(&t->rw_pump_pending, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&rw_pump_pass0, 0, __ATOMIC_RELAXED);
        rt_log("rewind: the pump request set for thread %#x (from %p)", t->handle,
               __builtin_return_address(0));
    }
}

// The rerun's core audit + sweep, from the heartbeat (run 115): the sampler cannot see an EXITED core
// owner (exited rows are skipped) and a grant fires only from a core_put - when the last release of a
// core predates the wait queue (or a dead owner never releases), the queued waiters starve forever
// even on a free core (run 114: five waiters aged to 845 s, cores 0/1 without a visible owner, 0x5b
// pinned on core 2). The sweep reclaims an owner that has EXITED (its core_put can never come - a
// parked owner is only logged: the phase-odd capture window legitimately holds cores) and grants
// every free core to the queue's best waiter; with no waiters it stays silent. Returns the fixes.
int kern_rewind_core_sweep(void) {
    int fixed = 0, waiters = 0;
    lock();
    for (RtThread *w = g_core_wait; w; w = w->cnext) waiters++;
    if (!waiters) {
        unlock();
        return 0;
    }
    char d[96];
    for (int c = 0; c < NCORE; c++) {
        RtThread *o = g_core_owner[c];
        if (o)
            rt_log("rewind: core sweep: core %d owner %#llx prio %lld%s%s pc %s", c,
                   (unsigned long long)o->id, (long long)o->prio, o->exited ? " EXITED" : "",
                   o->parked ? " PARKED" : "",
                   ldr_describe(o->cur ? o->cur->pc : 0, d, sizeof d));
        else
            rt_log("rewind: core sweep: core %d FREE", c);
    }
    for (RtThread *w = g_core_wait; w; w = w->cnext)
        rt_log("rewind: core sweep: waiter %#llx prio %lld mask %#llx", (unsigned long long)w->id,
               (long long)w->prio, (unsigned long long)w->mask);
    for (int c = 0; c < NCORE; c++) {
        RtThread *o = g_core_owner[c];
        if (o && o->exited) {
            rt_log("rewind: core sweep: core %d's owner %#llx has exited - reclaimed", c,
                   (unsigned long long)o->id);
            o->cur_core = -1;
            o->preempt = 0;
            g_core_owner[c] = NULL;
            fixed++;
        }
        if (!g_core_owner[c]) {
            core_grant(c);
            if (g_core_owner[c]) {
                rt_log("rewind: core sweep: core %d granted to %#llx", c,
                       (unsigned long long)g_core_owner[c]->id);
                fixed++;
            }
        }
    }
    unlock();
    return fixed;
}

static inline void st32(uint64_t a, uint32_t v);
static inline uint32_t ld32(uint64_t a);
static inline int cas32(uint64_t a, uint32_t *exp, uint32_t v);
// The join crawl (logs164): the restored main's captured continuation re-entered the game's own
// frame-end thread joins (nn::os WaitForExitThread = svc WaitSynchronization on the worker's
// handle). Each join resolves only when the reborn target's continuation completes and parks - a
// pumped body is a service loop that winds down slowly, so the main crawled one join per round
// and the frame loop never resumed. An aged join on a REBORN target resolves the way the game's
// own shutdown would: the target presents as exited (the state park_forever sets) - the joiner's
// next re-check succeeds through that predicate alone; the kernel handle stays valid so later
// DestroyThread re-joins never pass a zeroed handle to svc 0x18 (the logs174 E401).
uint64_t kern_rewind_force_exit_joins(void) {
    uint64_t now = kern_now_ns();
    uint64_t n = 0;
    lock();
    // F1 (the review): the targeted wake unlinks the joiner itself (wait_unlink nulls its next),
    // so the loop must advance on a snapshot taken BEFORE the body - the first wake would
    // otherwise end the sweep and the other aged joins would wait another round.
    for (RtThread *w = g_wait; w;) {
        RtThread *nx = w->next;
        if (w->wkind != W_SYNC) {
            w = nx;
            continue;
        }
        RtThread *tgt = h_peek((uint32_t)w->wobj, O_THREAD);
        if (!tgt || tgt == w || !tgt->rw_rec || tgt->exited) {
            w = nx;
            continue;
        }
        // The intent age (logs168): st_since refreshes at every sdk-internal re-block, so the join's
        // age never reached 15 s. The wait intent's clock (block_sync) is the honest basis; a waiter
        // without one falls back to st_since.
        uint64_t since = w->sync_since ? w->sync_since : w->st_since;
        if (!since || now <= since || now - since <= 15ull * 1000000000ull) {
            w = nx;
            continue;
        }
        // The kernel-side join predicate is t->exited (sig_obj): the blocked svc 0x18 re-checks it
        // and resolves R_OK - the run-106 shape. The review of 3ae9797 (finding B) decoded the sdk:
        // WaitForExitThread reads ThreadType+0x1b0 - the thread's KERNEL HANDLE - fresh at every
        // wait entry, so the join must resolve through exited (zeroing [0x1b0] alone sends the NEXT
        // sdk wait entry into sig_obj(0) = R_BAD_HANDLE, an error path, not a resolution).
        // exited=1 is safe against the close-after-join free because the handle_close keeper keeps
        // rw_force objects alive (the parked-keeper's rule extended) - a deliberate leak while the
        // body keeps servicing. Side effect: the core sweep treats the body as gone and may reclaim
        // the core it holds; acceptable for a best-effort body (the sweep only starves, never
        // corrupts).
        if (!tgt->parked) __atomic_store_n(&tgt->rw_force, 1, __ATOMIC_RELAXED);
        tgt->exited = 1;
        // No [0x1b0] zeroing at all now (logs174's second half): DestroyThread re-enters
        // WaitForExitThread after the join resolves and passes [0x1b0] to svc 0x18 - zeroed,
        // that is handle 0 -> 0xE401 -> the sdk's diag::Abort. The valid handle plus the kernel
        // predicate resolves every wait entry on the spot; the parked-keeper keeps the object
        // alive for DestroyThread's close. (The parked-only lie was the same bug one level later.)
        wake_sync_waiters_for(O_THREAD, tgt);   // targeted: the joiners on THIS target (the broadcast reset the other joins' ages)
        if (tgt->parked)
            rt_log("rewind: heartbeat: the aged join on thread %#x resolves - the reborn target %#x "
                   "presents as exited (its body cannot complete in this world)",
                   w->handle, tgt->handle);
        else
            rt_log("rewind: heartbeat: the aged join on thread %#x resolves - the RUNNING reborn body "
                   "%#x presents as exited at the kernel (its service loop never will); its object "
                   "stays alive for the body, the join's re-check succeeds",
                   w->handle, tgt->handle);
        n++;
        w = nx;
    }
    unlock();
    return n;
}

// The family tree, once per rebirth: every live thread's creator (the svcCreateThread caller at
// creation time; born threads have none - the rebirth made them). The restored world's wedges were
// all join chains (run 114: the pump main joined 0x55, which starved on a core behind pinned
// spinners) - the creation edges turn the sampler's flat wait rows into a readable who-waits-for-whom.
void kern_rewind_family_dump(void) {
    lock();
    char d[96], pbuf[48];
    for (RtThread *t = g_all; t; t = t->all) {
        if (!t->started) continue;
        const char *par = "boot";
        if (t->parent) {
            snprintf(pbuf, sizeof pbuf, "id %#llx", (unsigned long long)t->parent->id);
            par = pbuf;
        }
        rt_log("rewind: family: id %#llx prio %lld%s entry %s <- %s",
               (unsigned long long)t->id, (long long)t->prio,
               t->exited ? " exited" : t->rw_rec ? " reborn" : "",
               ldr_describe(t->entry, d, sizeof d), par);
    }
    unlock();
}

// 1 when the kernel thread id has a pending OR active main-loop pump request - rewind.c's heartbeat
// gates its forced interruption on this. State 2 (the pump running) counts too: the wedged thread IS
// the pump main (run 114: it blocked inside its dispatch on a join whose target starved), and the
// forced nudge must reach it - pump_or_park's state-2 guard makes the redirected park_current a
// no-op pump entry, and the forced yield still hands the core over.
int kern_rewind_pump_pending(uint64_t id) {
    int on = 0;
    lock();
    for (RtThread *t = g_all; t && !on; t = t->all)
        if (t->started && !t->exited && t->id == id)
            on = __atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) != 0;
    unlock();
    return on;
}

// The run220 signature (rewind.c's heartbeat names it): 1 when the main-loop pump's carrier is done
// (its request consumed, the pump parked or exited) - the restored world has no frame driver. *id
// gets the main's kernel id. 0 when a pump is live or no main ever carried a request.
int kern_rewind_pump_main_dead(uint64_t *id) {
    int dead = 0;
    lock();
    for (RtThread *t = g_all; t; t = t->all)
        if (t->is_main && t->rw_rec) {
            if (id) *id = t->id;
            int p = __atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED);
            dead = p == 2 && (t->parked || t->exited);
            break;
        }
    unlock();
    return dead;
}

// The kernel id of whoever currently holds the kernel lock G (0: a host thread or nobody). The heart-
// beat's wedge diagnostic: a holder that is itself blocked wedges every kernel user - naming it is the
// first step of every such hunt.
uint64_t kern_rewind_klock_holder(void) {
    uintptr_t o = __atomic_load_n(&g_G_owner, __ATOMIC_RELAXED);
    if (!o) return 0;
    RtThread *t = (RtThread *)o;
    if (plat_mem_readable((uintptr_t)t, sizeof(RtThread) > 64 ? 64 : sizeof(RtThread)))
        return t->id;
    return 0;
}

// Run 134: the heartbeat's last net against a wedged kernel lock. The caller names the holder id it
// watched go blind (kern_rewind_klock_holder's read); the release happens only while the token still
// names that thread, so a holder that left and a new take in between are left alone. An unreadable
// token with no name is a dangling owner (the thread object is gone - it can never unlock) and is
// freed. The unlock itself does not take G (impossible - G is the lock being freed); the futex unlock
// carries no owner check, so releasing from another thread is sound. No legitimate critical section
// spans the 30 s the caller waits before calling.
int kern_rewind_klock_force_release(uint64_t id) {
#ifdef _WIN32
    // SRW locks must be released by their owner.
    (void)id;
    return 0;
#else
    uintptr_t o = __atomic_load_n(&g_G_owner, __ATOMIC_RELAXED);
    if (!o) return 0;   // the lock is free in the meantime
    RtThread *t = (RtThread *)o;
    if (plat_mem_readable((uintptr_t)t, 64)) {
        if (!id || t->id != id) return 0;   // a different holder took it in between
        // The orphan mark (the review's second-holder cure): the holder's take is resolved here -
        // when it resumes and reaches its own unlock, the mark makes unlock() skip the physical
        // release (a second unlock would release a mutex another thread now holds). No state
        // check separates a wedged holder from a slow runner (run 134 stays releasable).
        if (plat_mem_readable((uintptr_t)t, sizeof(RtThread)))
            __atomic_store_n(&t->rw_klock_orphaned, 1, __ATOMIC_RELAXED);
    } else if (id) {
        return 0;   // the named holder's token is unreadable - refusing to blind-release
    }
    __atomic_store_n(&g_G_owner, (uintptr_t)0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&G);
    rt_log("rewind: the kernel lock's wedge (holder %#llx) is force-released (no legitimate critical "
           "section spans the wait that named it)",
           (unsigned long long)id);
    return 1;
#endif
}

static int rewind_host_location(uint64_t rip, char *out, size_t cap) {
#ifdef _WIN32
    char name[96];
    uintptr_t base;
    if (plat_module_of((uintptr_t)rip, name, sizeof name, &base))
        snprintf(out, cap, " = %s+0x%llx", name, (unsigned long long)(rip - base));
    return 0;
#else
    Dl_info di;
    if (!dladdr((const void *)(uintptr_t)rip, &di) || !di.dli_fname) return 0;
    const char *s = di.dli_sname;
    const char *slash = strrchr(di.dli_fname, '/');
    snprintf(out, cap, " = %s+0x%llx (%s+0x%llx)", slash ? slash + 1 : di.dli_fname,
             (unsigned long long)(rip - (uintptr_t)di.dli_fbase), s ? s : "?",
             (unsigned long long)(di.dli_saddr ? rip - (uintptr_t)di.dli_saddr : 0));
    return s && (!strncmp(s, "clock_nanosleep", 15) || !strncmp(s, "nanosleep", 9) ||
                 !strncmp(s, "usleep", 6));
#endif
}

// Forces an AP-style interruption of the running thread id: its host rip is redirected to kern_ap_stub
// (which yields like a checkpoint and jumps back), so a thread stuck in a guest loop with no safe point
// still crosses kern_rewind_park_current once (the pump's entry; the same discipline as the waiter-driven
// ap_try, minus the better-waiter requirement - the heartbeat is the waiter). force=1 additionally hands
// the core to the wait queue unconditionally (a wedged holder starves worse-priority waiters).
int kern_rewind_ap_nudge(uint64_t id, int force) {
    RtThread *o = NULL;
    lock();
    for (RtThread *t = g_all; t && !o; t = t->all)
        if (t->started && !t->exited && t->id == id) o = t;
    if (!o || o->cur_core < 0 || !o->hthr || o->ap_pending) {
        if (o) rt_log("rewind: the nudge for %#llx refused (core %lld, hthr %d, ap_pending %d)",
                      (unsigned long long)id, (long long)o->cur_core, !!o->hthr, o->ap_pending);
        unlock();
        return 0;
    }
    RtThread *t = o;
    volatile uint16_t *tl = ap_tlr(t);
    int64_t hd = __atomic_load_n(&t->host_depth, __ATOMIC_RELAXED);
    uint32_t dis = tl[0];
    if (hd > 0 || dis) {
        // The guest pin: where the world's bookkeeping thinks the thread sits (stale when it is in
        // a host call - the pc pins at the last safe point).
        char pin[192] = "", d1[96], d2[96];
        if (t->cur)
            snprintf(pin, sizeof pin, ", guest pin pc %s, lr %s",
                     ldr_describe(t->cur->pc, d1, sizeof d1),
                     ldr_describe(t->cur->x[30], d2, sizeof d2));
        if (force && hd <= 0) {
            // Run 108's lesson, only now actually reachable (run 115: this refusal sat SILENT before
            // the force logic, so the bypass never ran - 0x51 died here without a line every round
            // for 36 rounds): a wedged sdk critical section keeps its disable_count elevated forever
            // (the holder never reaches the clearing SVC), so the defer path would defer forever.
            // The redirect is host-level and resumes at the same instruction - the interrupted
            // critical section continues unchanged after the yield.
            rt_log("rewind: the nudge for %#llx: preemption disabled (%u) - forced anyway%s",
                   (unsigned long long)id, dis, pin);
        } else if (force) {
            // A host call is a real no-go even under force (the interrupted state is a host frame,
            // not guest code) - but NAME it: stop the thread, dladdr the rip, resume unchanged.
            // Run 116 says which host call holds the wedged thread.
            uint64_t rip2 = 0, rsp2 = 0;
            if (plat_intr_stop(t->hthr, &rip2, &rsp2)) {
                char nb[96] = "";
                int sleeper = rewind_host_location(rip2, nb, sizeof nb);
                // Run 118: the main 0x51 sat at the SAME libc sleep rip as 0x5b but at host depth 1
                // (the sdk's timed wait runs the sleep inside a host frame), so the depth-0 redirect
                // below never saw it and this branch refused it every round of the window. A sleep's
                // syscall instruction is a clean restart point at any depth: the stub saves the
                // volatiles and yields, the jump back re-enters the syscall, and the host frames
                // below stay intact - they simply continue after the return.
                if (sleeper && force >= 2) {
                    t->ap_rip = rip2;
                    t->ap_pending = 1;
                    __atomic_store_n(&t->rw_forced_yield, 1, __ATOMIC_RELAXED);
                    rt_log("rewind: the nudge for %#llx: redirecting into the ap stub from host sleep "
                           "rip %#llx%s at host depth %lld (the core is given up and the sleep "
                           "re-enters)",
                           (unsigned long long)id, (unsigned long long)rip2, nb, (long long)hd);
                    int ok2 = plat_intr_resume(t->hthr, (uint64_t)(uintptr_t)kern_ap_stub);
                    if (!ok2) t->ap_pending = 0;
                    unlock();
                    return ok2;
                }
                rt_log("rewind: the nudge for %#llx: in a host call (depth %lld), rip %#llx%s - refused "
                       "even forced%s",
                       (unsigned long long)id, (long long)hd, (unsigned long long)rip2, nb, pin);
                plat_intr_resume(t->hthr, 0);
            } else {
                rt_log("rewind: the nudge for %#llx: in a host call (depth %lld), plat_intr_stop failed - "
                       "refused%s",
                       (unsigned long long)id, (long long)hd, pin);
            }
            unlock();
            return 0;
        } else {
            // Run 115: this refusal was silent - every refusal names its class now (depth, disable,
            // the guest pin); the next round may catch the thread at a safe point.
            rt_log("rewind: the nudge for %#llx: refused (host depth %lld, disable %u)%s",
                   (unsigned long long)id, (long long)hd, dis, pin);
            unlock();
            return 0;
        }
    }
    uint64_t rip, rsp;
    if (!plat_intr_stop(t->hthr, &rip, &rsp)) {
        rt_log("rewind: the nudge for %#llx: plat_intr_stop failed (host_depth %lld, disable %u)",
               (unsigned long long)id, (long long)__atomic_load_n(&t->host_depth, __ATOMIC_RELAXED),
               (int)tl[0]);
        unlock();
        return 0;
    }
    int ok = 0, to = 0;
    // force=1 overrides the preemption-disable guard: a wedged sdk critical section keeps its
    // disable_count elevated forever (the holder never reaches the clearing SVC), so the defer path
    // would defer forever too. The redirect itself is host-level and resumes at the same instruction
    // - the interrupted critical section continues unchanged after the yield.
    if (rip >= g_gen_lo && rip <= g_gen_hi &&
        (force || (__atomic_load_n(&t->host_depth, __ATOMIC_RELAXED) == 0 && !tl[0]))) {
        t->ap_rip = rip;
        t->ap_pending = 1;
        if (force) __atomic_store_n(&t->rw_forced_yield, 1, __ATOMIC_RELAXED);   // the stub yields the core
        to = 1;
    } else {
        // Run 114: the refusals named a CONSTANT libc rip (0x7e1c67bc2b9f, 145x) - name the module
        // and the nearest symbol so the parked-in moment is readable instead of a bare number.
        char nb[96] = "";
        int sleeper = rewind_host_location(rip, nb, sizeof nb);
        if (sleeper && force >= 2) {
            // Redirect the HOST rip into the stub: it saves every volatile register, kern_ap_yield
            // gives the core up unconditionally (rw_forced_yield), and the jump back re-enters the
            // nanosleep syscall instruction - the kernel restarts the sleep cleanly.
            t->ap_rip = rip;
            t->ap_pending = 1;
            __atomic_store_n(&t->rw_forced_yield, 1, __ATOMIC_RELAXED);
            to = 1;
            rt_log("rewind: the nudge for %#llx: redirecting into the ap stub from host sleep rip "
                   "%#llx%s (the core is given up and the sleep re-enters)",
                   (unsigned long long)id, (unsigned long long)rip, nb);
        } else {
            rt_log("rewind: the nudge for %#llx: the interrupted rip %#llx is not liftable guest "
                   "code%s (gen range %#llx..%#llx; force %d: only a sleep syscall may be "
                   "redirected from the host)",
                   (unsigned long long)id, (unsigned long long)rip, nb,
                   (unsigned long long)g_gen_lo, (unsigned long long)g_gen_hi, force);
        }
    }
    if (to) ok = plat_intr_resume(t->hthr, (uint64_t)(uintptr_t)kern_ap_stub);
    else plat_intr_resume(t->hthr, 0);
    if (to && !ok) t->ap_pending = 0;
    unlock();
    return to && ok;
}

// ---- the reborn world's instruments (rewind.c's heartbeat sampler; all safe from a host thread) ----

// 1 when the kernel lock is free (try + release): the sampler's probe for "every kernel user is blocked".
int kern_rewind_lock_free(void) {
    if (plat_mutex_trylock(&G)) return 0;
    plat_mutex_unlock(&G);
    return 1;
}

// One row of 9 u64 per live thread: id, prio, parked, st, wobj, st_since, cur->pc, cur->sp, wkind
// (kernel.h's KERN_WAIT_*: 0 none, 1 lock, 2 condvar, 3 address, 4 sync - the sampler names the wait
// and knows what wobj means per kind: lock = the lock word address, condvar = the futex key,
// address = the arbiter address, sync = the waited handle's low 32 bits, sleep = the timeout ns).
int kern_rewind_wait_table(uint64_t *out, int max) {
    int n = 0;
    // The sampler must never block behind G: the lock_free probe raced a take between the checks once
    // and the heartbeat went silent exactly when it mattered (runs 92-105's blind spot). Bail instead.
    if (!plat_mutex_trylock(&G)) return -1;
    for (RtThread *t = g_all; t && n < max; t = t->all) {
        if (!t->started || t->exited) continue;
        out[n * 10 + 0] = t->id;
        out[n * 10 + 1] = (uint64_t)t->prio;
        out[n * 10 + 2] = (uint64_t)t->parked;
        out[n * 10 + 3] = (uint64_t)t->st;
        out[n * 10 + 4] = t->wobj;
        out[n * 10 + 5] = t->st_since;
        out[n * 10 + 6] = t->cur ? t->cur->pc : 0;
        out[n * 10 + 7] = t->cur ? t->cur->sp : 0;
        out[n * 10 + 8] = (uint64_t)t->wkind;
        out[n * 10 + 9] = (uint64_t)(int64_t)t->cur_core;   // run 80: who actually holds the cores
        n++;
    }
    unlock();
    return n;
}

const char *kern_sched_state_name(int st) {
    return st >= 0 && st < S_N ? s_name[st] : "?";
}

// The sdk's sync-function user-mode spins (runs 79-81): a thread whose lock word's owner is a ghost
// handle (a Deck thread the rebirth never produced) spins in the LD/STX loop forever - S_RUN, never an
// svc, invisible to the lock release. The generated functions pin their pc at the function start (no
// safe point inside the spin) and keep the lock-word pointer in a register: Enter in x19, LeaveEv and
// UnlockMutex in x0. The sdk sits at the fixed base 0x7005000000 (every generated lift hardcodes it).
// kern_rewind_spin_word returns the lock-word address for a thread currently parked in one of those
// spins (0 when not).
static uint64_t rw_spin_lo[3], rw_spin_hi[3];
void kern_rewind_spin_init(void) {
    rw_spin_lo[0] = 0x7005380124ull; rw_spin_hi[0] = rw_spin_lo[0] + 0x80;   // InternalCriticalSection::Enter
    rw_spin_lo[1] = 0x7005380204ull; rw_spin_hi[1] = rw_spin_lo[1] + 0x70;   // InternalCriticalSection::LeaveEv
    rw_spin_lo[2] = 0x7005375ca0ull; rw_spin_hi[2] = rw_spin_lo[2] + 0x30;   // UnlockMutex (its tail re-syncs the pc)
    rt_log("rewind: the spin watch: Enter %#llx..%#llx, LeaveEv %#llx..%#llx, UnlockMutex %#llx..%#llx",
           (unsigned long long)rw_spin_lo[0], (unsigned long long)rw_spin_hi[0],
           (unsigned long long)rw_spin_lo[1], (unsigned long long)rw_spin_hi[1],
           (unsigned long long)rw_spin_lo[2], (unsigned long long)rw_spin_hi[2]);
}
uint64_t kern_rewind_spin_word(uint64_t id) {
    uint64_t out = 0;
    lock();
    for (RtThread *t = g_all; t && !out; t = t->all) {
        // The review #14 (F1): the real spinner gate is wkind == W_NONE - a user-mode spinner is
        // UNLINKED, every parked waiter carries wkind != W_NONE and stays here rejected (the old
        // st != S_RUN check alone was wrong twice: it blocked the stale-state spinner this watch
        // exists for, and run273 showed parked waiters pinned at Enter+0 - INSIDE the spin windows,
        // so the pc filter never discriminated). st is accepted in both live shapes: S_RUN (the
        // aged runner) and S_LOCK (the converted waiter whose condvar timeout resumed it - block()'s
        // core_take re-accts S_RUN, but a sample may have aged past the 15 s gate under the old
        // state; the wkind gate makes both safe to act on).
        if (!t->started || t->exited || t->id != id || t->wkind != W_NONE || !t->cur) continue;
        if (t->st != S_RUN && t->st != S_LOCK) continue;
        uint64_t pc = t->cur->pc;
        for (int i = 0; i < 3 && !out; i++) {
            if (pc < rw_spin_lo[i] || pc >= rw_spin_hi[i]) continue;
            out = i == 0 ? t->cur->x[19] : t->cur->x[0];   // Enter keeps the CS in x19, the others in x0
        }
    }
    unlock();
    return out;
}

// Run 164 (the reborn-stack fault class): the reborn world's memory bookkeeping is the CAPTURED boot's -
// its DestroyThread unmaps name the deck's stack addresses, and per-boot layout drift can place a live
// local thread's frames inside such a span (run 164: the restored deck-0x5f span decommitted under the
// live presenter - 9 fault skips, park). memory.c's teardown paths ask here before they decommit or copy
// over a span: 0 when no live thread's saved guest frames rest in [a, a+n), else the first occupant's id;
// UINT64_MAX when the kernel lock stayed busy (the caller resolves unknown by direction). The caller's
// own id is exempt (self_id): a thread tearing its own stack down must not block itself. The occupied
// zone is [cur->sp, stack_top): a thread blocked in a host call carries its last guest sp there; a
// mid-fiber or never-dispatched thread's sp lies outside this boot's stack geometry and fails the
// frame-walk bound (kern_thread_backtrace's). Trylock spin, not lock: the caller holds memory.c's
// mutex, and a kernel primitive taking the two in the other order would deadlock a blocking take -
// but a single failed trylock misread a transiently held lock as an occupant (run 165: a plain-boot
// CreateThread refused, svc 0x4 0xd401), so the try spins briefly first; an ABBA holder just burns
// the bound. Not rewind-gated: a guard that only existed after the restore would miss the teardown
// that arrives before the next rewind call.
uint64_t kern_stack_live_probe(uint64_t a, uint64_t n, uint64_t self_id) {
    uint64_t hit = 0;
    for (int i = 0;; i++) {
        if (plat_mutex_trylock(&G)) break;
        if (i >= 4) return (uint64_t)-1;
        plat_sleep_ms(1);
    }
    for (RtThread *t = g_all; t && !hit; t = t->all) {
        if (!t->started || t->exited || t->id == self_id || !t->cur) continue;
        uint64_t sp = t->cur->sp;
        if (!sp || sp > t->stack_top || t->stack_top - sp > 0x2000000ull) continue;
        if (sp < a + n && a < t->stack_top) hit = t->id;
    }
    plat_mutex_unlock(&G);
    return hit;
}

// bar340 (the stack-commit cure's probe): the photographed fault class - bar338's
// f_70013040e8 writing 0x11231dfc0 at its own sp, bar339-b's runner 0x53 pushing into
// 0x1182dfc0 with saved sp 0x1182dfea0, the :1906 singleton at sp+8 - is a teardown
// (UnmapAliasStack) decommitting a span a live runner still executes on; the next store
// faults reserved-uncommitted and dies as a FATAL. memory.c's fault hook asks here BEFORE
// it reports: does the faulting word sit inside a LIVE thread's stack span (below the
// saved sp, under stack_top, sane geometry)? The healer then commits the page
// and retries the store - the contents are already gone with the decommit, so the write
// lands on zeroed pages; the alternatives were the FATAL report. NOT self-exempt (unlike
// kern_stack_live_probe): a body faulting on its OWN stack below sp is exactly the
// classe's own shape - growing your stack by fault is how host stacks work anyway.
// bar341: the 64 KiB window missed bar340's only escape (:8134, thread 0x5a writing
// 0x116a25ed8, ~10.3 MiB BELOW its own sp 0x117477db0 - a stale deep pointer / fiber
// control area). The real span geometry is rw_stack_span's (:4463): down to 32 MiB
// under sp, inside the stack region. The floor here now matches that belt - the
// stack region check (L->stack) stays implicit: a word 32 MiB under one thread's sp,
// inside another mapping, would need a coincidence of a live thread's sp and the
// decommitted neighbor - the reserved-uncommitted gate on the healer's side does the
// rest. The same trylock idiom as the live probe: a busy lock is a NO-answer, never a
// wait - the fault falls back to its report as before the cure. Not rewind-gated for
// the same reason as kern_stack_live_probe.
uint64_t kern_stack_page_probe(uint64_t a) {
    uint64_t hit = 0;
    for (int i = 0;; i++) {
        if (plat_mutex_trylock(&G)) break;
        if (i >= 4) return 0;
        plat_sleep_ms(1);
    }
    for (RtThread *t = g_all; t && !hit; t = t->all) {
        if (!t->started || t->exited || !t->cur || !t->stack_top) continue;
        uint64_t top = t->stack_top, sp = t->cur->sp;
        if (!sp || sp > top || top - sp > 0x2000000ull) continue;
        uint64_t floor = sp > 0x2000000ull ? sp - 0x2000000ull : 0;
        if (a < floor || a >= top) continue;
        hit = t->id;
    }
    plat_mutex_unlock(&G);
    return hit;
}

int kern_rewind_thread_frames(uint64_t id, uint64_t *out, int max) {
    int n = 0;
    lock();
    for (RtThread *t = g_all; t && n < max; t = t->all) {
        if (!t->started || t->exited || t->id != id || !t->cur) continue;
        uint64_t fp = t->cur->x[29];
        for (; n < max && fp && !(fp & 7); n++) {
            if (!plat_mem_readable(fp, 16)) break;
            uint64_t next = *(const uint64_t *)(uintptr_t)fp, lr = *(const uint64_t *)(uintptr_t)(fp + 8);
            out[n] = lr;
            if (next <= fp || next - fp > (64ull << 20)) { n++; break; }
            fp = next;
        }
        break;
    }
    unlock();
    return n;
}

// The thread whose sdk internal tid (OsThread+0x1b0, read through the thread's own TLR block at
// tlr+0x1f8) matches tid. The light-lock release's owner resolution: the restore writes the captured
// TLR block over every record's own block (born AND matched alike), so a parked claimer still
// resolves - its captured OsThread rides its TLR. NULL = not among the live threads (a dead or ghost
// claimer). The caller holds the kernel lock G; the parked/exited decision is the caller's.
// The identity census (the run-137 discriminator): log every live thread's kernel id -> sdk internal
// tid once at restore. The cycle's claim token 0x101 must name its owner: a live thread carrying the
// tid means the claimer is alive (the release must refuse) and the signaller hunt starts; no live
// thread carrying it means the claimer is dead or 0x101 is the game's own held-marker magic - the
// release is simply correct either way. The read is the tid_owner read (tlr+0x1f8 -> OsThread, +0x1b0)
// run over the whole roster; the caller holds no lock (it takes G itself).
// Run 138's census missed the main: the matched local main thread has t->tlr == NULL (the tlr is a
// born-thread construct), so its line never printed - and the main is exactly the thread whose
// identity settles the 0x101 question. Fall back to the Cpu's tpidr (the guest TLS base - the same
// block the tlr field points at for born threads) when t->tlr is NULL.
// Run 157/162: the presenting thread's ids for the present-hook instrument (RtThread is opaque in rewind.c).
void kern_rewind_self_ids(uint64_t *guest, uint32_t *host_tid) {
    RtThread *t = tcur;
    if (!t) {
        *guest = 0;
        *host_tid = 0;
        return;
    }
    lock();
    *guest = t->id;
    *host_tid = t->tid;
    unlock();
}

void kern_rewind_tid_census(void) {
    int n = 0;
    char line[512];
    size_t u = (size_t)snprintf(line, sizeof line, "rewind: replay: the tid census:");
    lock();
    for (RtThread *t = g_all; t && u < sizeof line - 48; t = t->all) {
        if (!t->started || t->exited) continue;
        uint64_t tlr = t->tlr ? (uintptr_t)t->tlr : (t->cur ? t->cur->tpidr : 0);
        if (!tlr) continue;
        uint64_t os = 0;
        uint32_t tid = 0;
        if (plat_mem_readable(tlr + 0x1f8, 8))
            os = *(const uint64_t *)(uintptr_t)(tlr + 0x1f8);
        if (os && !(os & 7) && plat_mem_readable(os + 0x1b0, 4))
            tid = *(const uint32_t *)(uintptr_t)(os + 0x1b0);
        u += (size_t)snprintf(line + u, sizeof line - u, " %#llx->%u%s/%s", (unsigned long long)t->id, tid,
                              t->tlr ? "" : "(tpidr)", kern_sched_state_name(t->st));
        n++;
    }
    unlock();
    if (n) rt_log("%s", line);
    else rt_log("rewind: replay: the tid census: no live thread with a TLR block");
}

// Is the lock-word owner (an SDK INTERNAL tid - OsThread+0x1b0, the IsLockedByCurrentThreadEv chain:
// TLR+0x1f8 -> OsThread -> +0x1b0) a currently-RUNNING thread? Run 89 exposed the old check as
// apples-vs-oranges: it compared the internal tid against the kernel debug ids of the wait table (the
// spaces merely overlap for small values - a Deck ghost tid 1 masked by a local helper's kernel id 1),
// so the watch never freed a word. Here the owner resolves through the identity chain per thread.
// Holding G: does the sdk internal tid resolve to a live thread currently in S_RUN? The lock-word
// owner revalidation's locked variant - both call sites (the aged release, the pump completion)
// already hold G; calling the taking variant from under G would self-deadlock (run 179's
// heartbeat hang: nudge logged, the release line never came).
// The G-held body of the owner check (the frame kick reuses it while holding the kernel lock - the
// public form takes G itself). Same rules as before the refactor: only a STARTED, non-exited, S_RUN
// thread whose ThreadType+0x1b0 carries the owner counts as running; born bodies parked at the sdk
// thread-start trampoline present as exited and read as not running (the ghost-owner treatment).
static int owner_is_running_locked(uint32_t owner) {
    int run = 0;
    if (!owner) return 0;   // the review #16 parity: a word holding exactly the WAITERS_BIT (0) is
                            // not a live owner - the pre-refactor guard belongs in the locked body
    for (RtThread *t = g_all; t && !run; t = t->all) {
        if (!t->started || t->exited || t->st != S_RUN || !t->tlr) continue;
        uint64_t tlr = (uintptr_t)t->tlr;
        if (!plat_mem_readable(tlr + 0x1f8, 8)) continue;
        uint64_t os = *(const uint64_t *)(uintptr_t)(tlr + 0x1f8);
        if (!os || (os & 7) || !plat_mem_readable(os + 0x1b0, 4)) continue;
        if ((uint32_t)*(const uint32_t *)(uintptr_t)(os + 0x1b0) == owner) run = 1;
    }
    return run;
}

// G held. The review #17 finding 6: a thread the restore-tail nudge (or an earlier kick pass)
// DELIVERED this mutex to is awake in the SDK's wake path but cannot yet dispatch (the asker holds
// G; its acct(S_RUN) runs in its own context after it re-acquires). owner_is_running_locked sees
// only S_RUN and would classify it as a ghost - a CAS over its freshly delivered word is a STEAL
// (the owner assert aborts the world). The woken-not-yet-dispatched shape: started, not exited,
// not parked, unlinked (wkind == W_NONE - the wake unlinked it), not running. The tag comparison
// is direct: the kernel's wtag IS the sdk internal tid the lock words carry.
static int owner_is_woken_locked(uint32_t owner) {
    if (!owner) return 0;
    for (RtThread *t = g_all; t; t = t->all) {
        if (!t->started || t->exited || t->parked || t->wkind != W_NONE || t->st == S_RUN) continue;
        if (t->wtag == owner) return 1;
    }
    return 0;
}

int kern_rewind_owner_is_running(uint32_t owner) {
    if (!owner) return 0;
    int run = 0;
    lock();
    run = owner_is_running_locked(owner);
    unlock();
    return run;
}

// A kernel thread id's sdk INTERNAL tid (OsThread+0x1b0 via TLR+0x1f8), 0 when unresolvable. The heart-
// beat's diagnostic: a spinner whose lock word names ITSELF as the owner is in the release arbitration
// (LeaveEv) or a re-entrant acquire - never stealable, but worth a line with the word's raw value.
uint32_t kern_rewind_internal_tid(uint64_t id) {
    uint32_t out = 0;
    lock();
    for (RtThread *t = g_all; t && !out; t = t->all) {
        if (!t->started || t->exited || t->id != id || !t->tlr) continue;
        uint64_t tlr = (uintptr_t)t->tlr;
        if (!plat_mem_readable(tlr + 0x1f8, 8)) break;
        uint64_t os = *(const uint64_t *)(uintptr_t)(tlr + 0x1f8);
        if (!os || (os & 7) || !plat_mem_readable(os + 0x1b0, 4)) break;
        out = *(const uint32_t *)(uintptr_t)(os + 0x1b0);
        break;
    }
    unlock();
    return out;
}

// P1 (run 68): wake every condvar waiter once. The arm parked the world at the present with the frame's
// jobs already complete - the CV signals that should have woken the parked waiters were consumed before
// the capture, and the Deck rerun had the executor's close-time walker to keep driving them while the
// reborn world has nobody. The wake replays the SignalProcessWideKey SVC per key (run 69's bare wake
// stampeded the critical sections): find the first W_CONDVAR waiter, take its key, wake the key's group
// in kernel order - the highest-priority waiter for the key gets its captured mutex transferred
// (lock_acquire_for, a captured waiter's record carries waddr/wtag) - repeat until the key's group is
// drained, then clear the key the way the SVC does when nobody is left. The next group resumes at the
// walk head - waking one waiter can re-link or remove others, so each round re-scans from g_wait. A
// condvar wait is predicate-guarded; a woken thread that finds its predicate false re-blocks, so the
// nudge can only unwedge, never corrupt. Returns how many were woken.
static void lock_acquire_for(RtThread *t, uint64_t addr, uint32_t tag);
static inline void st32(uint64_t a, uint32_t v);
static inline uint32_t ld32(uint64_t a);
static int rw_wake_debt_take(uint64_t key, uint64_t id);   // the restore's wake-debt ledger (defined at the replay)
int kern_rewind_nudge_condvars(int deliver) {
    lock();
    int n = 0;
    if (!deliver) {
        // The heartbeat's honest nudge (the logs180 round): the bare R_OK wake is a COIN FLIP per
        // waiter - a true predicate proceeds, a false one re-enters the sdk's Wait wrapper WITHOUT
        // the cs and its owner assert queues the whole world inside nn::diag AbortImpl (run268's 16
        // aged runners all spinning at sdk+0x16b888 - the presenter starves behind the abort
        // convoy). The contract shape without lock-word writes (run 70's interference rule
        // holds; the key's own state word below is the one kernel write, guarded): FINITE waiters
        // get R_TIMEOUT - their TimedWait re-locks through its own user-mode
        // Enter and re-checks the predicate; INFINITE waiters are left ASLEEP (their only honest
        // wake carries the mutex - the aged release's handoff delivers it when their lock frees).
        // One pass over DISTINCT keys (waking re-links the list, and a re-scan would re-find an
        // un-woken infinite waiter forever - the run245 spin lesson lives in both shapes).
        uint64_t keys[32];
        int kn = 0;
        for (RtThread *x = g_wait; x && kn < 32; x = x->next)
            if (x->wkind == W_CONDVAR) {
                int known = 0;
                for (int i = 0; i < kn && !known; i++) known = keys[i] == x->wkey;
                if (!known) keys[kn++] = x->wkey;
            }
        for (int k = 0; k < kn; k++) {
            RtThread *group[32];
            int gn = 0;
            for (RtThread *x = g_wait; x && gn < 32; x = x->next)
                if (x->wkind == W_CONDVAR && x->wkey == keys[k]) group[gn++] = x;
            for (int i = 0; i < gn; i++) {
                if (group[i]->cond_ns >= 0) {
                    wake(group[i], R_TIMEOUT);
                    n++;
                }
            }
            // The review #14 (F3): the key clears only when its group FULLY drained - the cap on
            // group[] must not make `left` lie, so the drained check is the full-list scan (the
            // svc-0x1D's own clear rule, deliver=1's tail shape). An infinite waiter keeps the key
            // set (its signal must land when it comes).
            int left = 0;
            for (RtThread *x = g_wait; x && !left; x = x->next)
                left = x->wkind == W_CONDVAR && x->wkey == keys[k];
            // The review #14 (F2): the clear is a GUEST write from the heartbeat - guarded like the
            // aged release (run 129's write-into-own-text lesson; deliver=1's waddr write has
            // carried the guard since the review #13 cures, its tail key clear since the review #15).
            if (!left) {
                if (plat_mem_writable(keys[k], 4))
                    st32(keys[k], 0);
                else
                    rt_log("rewind: the nudge leaves key %#llx set (the word is not writable - a "
                           "re-protected or foreign page)",
                           (unsigned long long)keys[k]);
            }
        }
        unlock();
        return n;
    }
    // The RESTORE-time nudge (deliver=1): the world is parked behind the restore's hold, every
    // waiter's captured predicate state is known-stale, and the pump ignition needs the main (an
    // infinite waiter) awake. The wake carries the MUTEX (the exact svc-0x1D shape the wake replay
    // uses: lock_acquire_for hands each waiter its lock - a free word takes the waiter's tag and
    // wakes it; a contended one converts the waiter to W_LOCK for the handoff). A bare R_OK here
    // aborts the world on the first false predicate (the owner assert - the review #10 decode, seen
    // in run256's break dump). Termination: every lock_acquire_for outcome shrinks the group - the
    // free path unlinks (wake), the contended path converts to W_LOCK (pick skips it).
    for (;;) {
        RtThread *hit = NULL;
        for (RtThread *w = g_wait; w && !hit; w = w->next) if (w->wkind == W_CONDVAR) hit = w;
        if (!hit) break;
        uint64_t key = hit->wkey;
        // logs239's watch verdict: lock_acquire_for rewrote the kernel lock word from the HEARTBEAT
        // thread - the divergence behind the NULL-section family. THE CONTRACT-FIX ROUND (869355f)
        // tried waking only finite-timeout waiters here - and hung the world: pick() only FINDS the
        // highest waiter (wake() unlinks), so the un-woken infinite waiter was re-found every
        // iteration and the loop spun holding G (run245/run248: the restore died inside the nudge).
        // The mutex DELIVERY (the review #10 decode applied to the whole group) is the honest shape:
        // every waiter holds the cs when it re-checks its predicate, so a false predicate re-waits
        // LEGALLY (Wait releases the cs atomically) - no owner assert, no abort cascade.
        for (RtThread *x; (x = pick(W_CONDVAR, key)); n++) {
            // The review #13 hardening parity: the waddr dereference is guarded like the heartbeat's
            // aged release (run 129's write-into-own-text lesson) - a foreign or re-protected page is
            // skipped and counted, never written.
            if (!plat_mem_writable(x->waddr, 4)) {
                rt_log("rewind: the nudge cannot deliver thread %#llx's lock word %#llx (not writable "
                       "- a re-protected or foreign page): the spurious wake stands in (pick() only "
                       "finds - leaving it queued would spin the loop)",
                       (unsigned long long)x->id, (unsigned long long)x->waddr);
                wake(x, 0);
                continue;
            }
            lock_acquire_for(x, x->waddr, x->wtag);
        }
        int left = 0;
        for (RtThread *x = g_wait; x && !left; x = x->next) left = x->wkind == W_CONDVAR && x->wkey == key;
        // The review #15 (LOW 2): the tail's clear is a GUEST write from the restore path - guarded
        // like deliver=0's (run 129's class: the restore thread has no fault guard of its own; a
        // re-protected or foreign page must not fault it). A left-set key only costs a later waiter
        // one spurious wake it re-checks legally (it holds the cs - the delivery above).
        if (!left) {
            if (plat_mem_writable(key, 4))
                st32(key, 0);
            else
                rt_log("rewind: the nudge leaves key %#llx set (the word is not writable - a "
                       "re-protected or foreign page)",
                       (unsigned long long)key);
        }
    }
    unlock();
    return n;
}

// The frame kick (the plan's lever B, the honest shape): the pump's main is parking - the frame
// loop's driver is leaving and the presenter threads' condvar predicates would never be re-checked
// again (run268: 26 aged cv waiters, zero presents, the presenter aged 70 s on the job queue's
// not-empty cv whose only producer was the parked main). Hand every key that holds an INFINITE
// waiter its mutex once - the restore-tail deliver=1 shape (each waiter holds its cs when it
// re-checks its predicate, so a false one re-waits LEGALLY): if a predicate reads flip-side state
// the waiter proceeds and the visuals resume; if it reads the queue the main was feeding, it
// re-waits and the line proves the predicate class for the structural fix. Guarded against the
// run-70 interference rule (the mutex writes must not stomp a word a LIVE spinner CASes): a word
// whose owner is a running thread is skipped, a free word is CAS'd (atomic), a not-running owner's
// word is HANDED to the waiter (the CAS carries the WAITERS_BIT through - the run-76 rule: a bare
// zero strands the queued mutex waiters). The pump's terminal sites call it before their
// park_forever (the kick takes G itself; the sites hold none). Returns the processed waiter count.
// CALLED ONLY INSIDE THE MAIN-LOOP PUMP BLOCK'S TERMINAL PARKS (four sites - the run279 lesson:
// park_forever is shared with the born bodies' parks, a body-pump's park carries pump_pending 2
// too, and a kick into a live world is the run-70 interference). The pump block itself still
// admits born bodies whose entry is the main entry - the REAL discriminator is the 3 s
// presents-stall gate at each site (a live world presents every ~16 ms and never opens it); the
// site placement only bounds WHEN the gate is even asked. COST NOTE (the review #16): every
// armed-page delivery thaws that page and consumes one watch report - a kick can spend the
// WATCH_ALL sweep's 64-report budget; the sweep re-arms via mem_watch_rearm as usual.
int kern_rewind_frame_kick(void) {
    lock();
    int n = 0, spurious = 0;   // n = the for-clause count: every processed waiter; spurious = the
                               // undeliverable-word ones (their wake is the stand-in)
    uint64_t handed[32];       // the mutex words this kick already touched (the review #17 finding
                               // 2: one word takes at most ONE handoff; later waiters on it take
                               // the contended conversion - two keys can share one mutex word, so
                               // the set lives across all keys)
    int handed_n = 0;
    // The keys with infinite waiters (cond_ns < 0): the presenter class. The finite ones the
    // heartbeat's R_TIMEOUT covers; their only honest wake carries the mutex (the logs180 decode).
    uint64_t keys[32];
    int kn = 0;
    for (RtThread *x = g_wait; x && kn < 32; x = x->next)
        if (x->wkind == W_CONDVAR && x->cond_ns < 0) {
            int known = 0;
            for (int i = 0; i < kn && !known; i++) known = keys[i] == x->wkey;
            if (!known) keys[kn++] = x->wkey;
        }
    for (int k = 0; k < kn; k++) {
        // The whole group of the key (the restore-tail shape): every waiter holds the cs when it
        // re-checks. Termination: every lock_acquire_for outcome shrinks the group - the free path
        // unlinks (wake), the contended path converts to W_LOCK (pick skips it). The skip path (a
        // live owner) would spin - it cannot: pick() only FINDS, so the waiter stays in the list and
        // a re-scan re-finds it forever (the run245 lesson). The skip path therefore must unlink:
        // wake the waiter WITHOUT the lock (a bare R_OK) is the dishonest shape (the owner assert -
        // the review #10 decode). So a live owner ends the key's kick: break, leave the group queued
        // (the heartbeat's own machinery keeps unwedging it the honest way), and say so.
        int live = 0;
        for (RtThread *x = g_wait; x && !live; x = x->next)
            if (x->wkind == W_CONDVAR && x->wkey == keys[k] && x->waddr &&
                plat_mem_readable(x->waddr, 4)) {
                uint32_t v = *(const uint32_t *)(uintptr_t)x->waddr;
                if (v && owner_is_running_locked(v & 0x3fffffffu)) live = 1;
            }
        if (live) {
            rt_log("rewind: the frame kick leaves key %#llx queued (a live thread owns its mutex - "
                   "run 70's interference rule: the kernel does not stomp a live owner's word)",
                   (unsigned long long)keys[k]);
            continue;
        }
        for (RtThread *x; (x = pick(W_CONDVAR, keys[k])); n++) {
            // The write guard, watch-aware: a WATCH_ALL-armed page is read-only protected but its
            // writes are LEGAL (the thaw reports the writer and the retry lands - the guest's own
            // stores go through the same path). run278: every presenter lock word sat on an armed
            // page and the plain plat_mem_writable guard refused all 21 deliveries - a bare-wake-only
            // kick is the dishonest shape the owner assert punishes (the review #10 decode).
            if (!x->waddr || (!plat_mem_writable(x->waddr, 4) && !mem_watch_armed(x->waddr))) {
                // The review #13 parity: an undeliverable word gets the spurious wake + the named
                // line (pick() only finds - leaving it queued would spin the loop).
                rt_log("rewind: the frame kick cannot deliver thread %#llx's lock word %#llx (not "
                       "writable): the spurious wake stands in",
                       (unsigned long long)x->id, (unsigned long long)x->waddr);
                wake(x, 0);
                spurious++;
                continue;
            }
            uint32_t v = *(const uint32_t *)(uintptr_t)x->waddr;
            uint32_t owner = v & 0x3fffffffu;   // bit30 = the waiters flag (the spin-watch's mask)
            // The review #17 finding 2: one word takes at most ONE handoff per pass. A key's group
            // typically shares ONE mutex word: after the first waiter took it (delivered or queued),
            // a later waiter's ghost CAS would overwrite the delivered word (both waiters then
            // believe they hold the cs - the owner assert aborts) and the woken-owner check below
            // would misread the freshly delivered owner as woken-just-now. Every LATER waiter on an
            // already-touched word takes the contended conversion: the word names its holder, the
            // waiter queues as W_LOCK, the holder's own unlock hands off (protocol-correct).
            int handed_already = 0;
            for (int h = 0; h < handed_n && !handed_already; h++) handed_already = handed[h] == x->waddr;
            if (handed_already) {
                lock_acquire_for(x, x->waddr, x->wtag);
                continue;
            }
            if (owner && owner_is_running_locked(owner)) {
                // A live owner appeared since the pre-scan (guest CASes do not take G): stand the
                // key's kick down - the write would stomp exactly the word a live spinner CASes
                // (run 70). The waiter stays linked; the heartbeat's machinery keeps unwedging it
                // the honest way. The break exits the loop - pick() only finds, continuing would spin.
                rt_log("rewind: the frame kick stands key %#llx down (waiter %#llx's mutex owner %#llx "
                       "is running since the scan)",
                       (unsigned long long)keys[k], (unsigned long long)x->id,
                       (unsigned long long)owner);
                break;
            }
            if (owner && owner_is_woken_locked(owner)) {
                // The review #17 finding 6: the owner was DELIVERED this mutex moments ago (the
                // restore-tail nudge or an earlier key group) and is awake but not yet dispatched -
                // the same live-owner protection as above (a write here is a steal).
                rt_log("rewind: the frame kick stands key %#llx down (waiter %#llx's mutex owner %#llx "
                       "was just delivered it and is dispatching)",
                       (unsigned long long)keys[k], (unsigned long long)x->id,
                       (unsigned long long)owner);
                break;
            }
            if (v && !owner_is_running_locked(owner)) {
                // The owner is a ghost/parked/exited body: free the word BY HANDING IT to the waiter -
                // the run-76 rule (the release path's lesson): a bare zero strands the W_LOCK waiters
                // already queued on the word (their bit is erased, the later unlock wakes nobody); the
                // delivery therefore carries the WAITERS_BIT through, so the waiter's own user-mode
                // unlock hands the lock to the queued mutex waiters (the lock_handoff shape). The CAS
                // form (not a blind store) closes the check-then-act window (guests do not take G): a
                // word that changed since the read is never stomped - a live acquirer won the race and
                // the key stands down (the run-70 rule, the same verdict as the live owner above).
                if (!cas32(x->waddr, &v, x->wtag | (v & WAITERS_BIT))) {
                    rt_log("rewind: the frame kick stands key %#llx down (waiter %#llx's lock word %#llx "
                           "changed under the kick - a live acquirer won the race)",
                           (unsigned long long)keys[k], (unsigned long long)x->id,
                           (unsigned long long)x->waddr);
                    break;
                }
                rt_log("rewind: the frame kick hands key %#llx's abandoned lock word %#llx (owner %#llx "
                       "is not a running thread%s) to waiter %#llx",
                       (unsigned long long)keys[k], (unsigned long long)x->waddr,
                       (unsigned long long)owner, (v & WAITERS_BIT) ? ", the queued mutex waiters keep their bit"
                                                                    : "",
                       (unsigned long long)x->id);
                // handed[] caps at 32 (keys[] itself is capped at 32): on overflow the append is
                // skipped and a later waiter on an already-touched word re-runs the full chain, where
                // the woken-owner guard stands the key down - a safe degradation (no second free-word
                // handoff, no ghost CAS over a delivered word), practically unreachable.
                if (handed_n < (int)(sizeof handed / sizeof handed[0])) handed[handed_n++] = x->waddr;
                wake(x, 0);
                continue;
            }
            lock_acquire_for(x, x->waddr, x->wtag);
            if (handed_n < (int)(sizeof handed / sizeof handed[0])) handed[handed_n++] = x->waddr;
        }
        int left = 0;
        for (RtThread *x = g_wait; x && !left; x = x->next) left = x->wkind == W_CONDVAR && x->wkey == keys[k];
        if (!left) {
            if (plat_mem_writable(keys[k], 4) || mem_watch_armed(keys[k]))
                st32(keys[k], 0);
            else
                rt_log("rewind: the frame kick leaves key %#llx set (the word is not writable)",
                       (unsigned long long)keys[k]);
        }
    }
    unlock();
    rt_log("rewind: the frame kick processed %d waiter(s) across %d key(s): %d took their "
                  "mutex, %d spurious (the word not writable)",
                  n, kn, n - spurious, spurious);
    return n;
}

// P1 (run 132): the lost light-event wake. WaitLightEvent parks in WaitForAddress (svc 0x34) on the
// event's word; the arbiter wakes only at signal time, so a signal that ran before the capture (or in
// the dying world) left the reborn waiter asleep forever - run 131's main sat in ONE WaitLightEvent
// for 449 s. The same run-68 shape, the address class: the restore's nudge replays only the condvar
// keys. A spurious wake re-tests and re-sleeps, so the group wake can only unwedge, never corrupt -
// and it writes no words (the arbiter word belongs to the game's event state). Returns how many were
// woken.
int kern_rewind_nudge_addresses(void) {
    lock();
    int n = 0;
    for (;;) {
        RtThread *hit = NULL;
        for (RtThread *w = g_wait; w && !hit; w = w->next) if (w->wkind == W_ADDRESS) hit = w;
        if (!hit) break;
        uint64_t addr = hit->waddr;
        for (RtThread *x; (x = pick(W_ADDRESS, addr)); n++) wake(x, 0);
    }
    unlock();
    return n;
}

// P1 (run 134): the stale light-lock claim. These light locks pair the claim dword below the event
// word with a tag dword below that: the game's own claim loop (f_70020ea138, generated main_0209.c)
// spins "while (ldx64(q) != 0) wait(q + 8)" and claims with stx64(q, token); the sdk's LightEventType
// keeps its lock dword at event-4. The restore can leave the claim TORN - run 133 read 0x10100000000
// at 0x61895da04 every round: tag dword 0 (free), claim dword 0x101 (stale) - and then the loop sleeps
// forever no matter how often the nudge wakes it: only the whole claim reading 0 lets the claim store
// win. Release the run-70 way, surgical: for an aged W_ADDRESS waiter, clear the claim dword at
// waddr-4 ONLY when it reads nonzero AND the tag dword at waddr-8 reads 0 - a live claimer's token
// never carries a zero tag half, so the clear can only hit restore garbage; a nonzero tag half is
// never touched (and the event word itself is never written - it belongs to the game's event state).
// plat_mem_writable first (the run-129 lesson). Returns how many claims were cleared.
//
// Run 135 overturned the half-naming: the qword read 0x10100000006 every round - and the HIGH dword
// (waddr-4) read 0x101 in BOTH run 133 (0x10100000000) and run 135: stable across runs = the OWNER's
// sdk internal tid, not a claim word; the LOW dword (waddr-8) varies with the run (0 in the drained
// teardown, 6 with waiters queued) = the waiter count the svc-0x35 wakes maintain. So a REAL dead
// claimer holds the lock: its continuation died at restore, it will never release, and the loop's
// One light lock's release decision - the shared body of the aged and the restore-time releases.
// Run 144's dump + lift reads settled every word (waddr = the wait address the kernel samples;
// p = waddr-4 = the LightEventType; the claim site f_70020ea138, main_0209.c:10923, loads
// x22 = [0x70046d38f8] and its wait parks on WaitLightEvent(x22+8), so x22 = waddr-12):
//   waddr-12 (x22)     the CLAIM QWORD's low half {token_lo} - the loop's predicate spans
//                      waddr-12..waddr-5, claimed with stx64(x22, GetCurrentThread())
//                      (f_700343c290's return: the claimer's nn::os ThreadType pointer)
//   waddr-8  (p-4)     the CLAIM QWORD's high half {token_hi} - the "6 queued" the old release
//                      named was THIS half of the token, not a waiter count
//   waddr-4  (p+0)     the state dword {byte0 = 1 initialized, byte1 = 1} = the 0x101 every
//                      release since 133 named "owner tid 257" - an object marker, never a tid
//   waddr    (p+4)     the counter: 0 free / 1 claim-parked / 2 signaled (the wait's predicate)
// THE ROOT CAUSE of the runs-133..144 stall: the old release cleared {waddr-8, waddr-4} - the
// event's own fields, corrupting the initialized marker - and left the claim qword at waddr-12
// untouched, so its token (0x1895dae0, the PRE-RESTORE claimer's thread pointer - dead in the
// reborn world) kept ldx64(x22) != 0 true forever and the claimer spun in the lifted
// WaitLightEvent body (park -> wake -> re-test -> park; the "st run at the anchor" of runs
// 142-144 with host depth 2, the run-143 zombie theory dead). The release now clears the whole
// claim qword at x22 (the game's own unlock shape, stl64(x22,0)), touches nothing else, and
// resolves the token as a THREAD POINTER against the live roster (tlr+0x1f8, the tpidr fallback):
// a live running owner is refused (it will release itself), a parked/exited or unmatched owner
// (the pre-restore ghost) is released. The counter replay only arms a stuck-at-1 counter (see
// light_counter_replay). Returns 1 when the claim qword was released.
// the wait's predicate (0 free / 1 claim-parked / 2 signaled; light_counter_replay arms a stuck
// one). The counter is defined AFTER the release (its comment carries the run-141/144 story).
static int light_counter_replay(uint64_t waddr);
static int light_lock_release_one(uint64_t waddr) {
    uint64_t q = 0;   // the claim qword at waddr-12: {token_lo, token_hi}
    if (!plat_mem_read(waddr - 12, &q, 8)) return 0;
    if (!q)   // already free - a registered waiter can still sit on a stuck-1 counter (the same class)
        return light_counter_replay(waddr);
    // The token is the claimer's GetCurrentThread() pointer = its nn::os ThreadType pointer:
    // resolve it against each live thread's spawn arg (t->arg, the ThreadType the trampoline
    // was handed) before touching anything. The self-deadlock shape is real (run 139's cycle:
    // claim -> fault -> abandon-with-lock -> re-claim -> wait on the thread's OWN stale token):
    // a token naming the waiter on THIS very address is released, not refused - the holder is
    // the waiter itself and it will never release (it waits on its own claim).
    RtThread *owner = NULL;
    int self = 0, owner_run = 0;
    lock();
    for (RtThread *t = g_all; t; t = t->all) {
        if (!t->started || t->exited || !t->arg) continue;
        if ((uint64_t)(uintptr_t)t->arg != q) continue;
        owner = t;
        owner_run = (t->st == S_RUN);
        if (t->wkind == W_ADDRESS && t->waddr == waddr) self = 1;
    }
    unlock();
    // Run 148: the live-owner guard refused the main's own cure - the claim qword 0x7004759e08
    // (token 0x61895dae0) resolved to the reborn thread 0x5b, whose ThreadType lives at that
    // guest address in BOTH worlds (the deterministic heap), and the guard read "live" as
    // "mid-claim". But 0x5b spent the whole run BLOCKED (st lock on another object, then CV
    // waits) - a blocked thread cannot be executing the claim loop's work region, and its
    // captured continuation never re-crosses the claim site, so its claim is abandoned residue
    // it will never release. The guard now keys on the SCHEDULER state: only an S_RUN owner
    // (it could genuinely be mid-claim this instant - the claim loop spins in user mode with
    // no SVC, so a spinner IS S_RUN) is refused; a blocked or rewind-parked owner is released.
    // A momentary S_RUN sample costs one round's delay, never a wrong release.
    if (owner && owner_run && !self) {
        rt_log("rewind: the claim qword %#llx reads %#llx - its token names the live running thread %#llx "
               "(it could be mid-claim) - left as is",
               (unsigned long long)(waddr - 12), (unsigned long long)q, (unsigned long long)owner->id);
        return 0;
    }
    // bar344: watch-aware (the run278 precedent) - a watch-armed page is writable through the fault
    // thaw path, so its claims are releasable.
    if (!plat_mem_writable(waddr - 12, 8) && !mem_watch_armed(waddr - 12)) {
        rt_log("rewind: the claim qword %#llx is not writable and not watch-armed (a re-protected "
               "or foreign page) - left as is",
               (unsigned long long)(waddr - 12));
        return 0;
    }
    stl64(waddr - 12, 0);   // the game's own release shape (f_70020ea1fc: stl64(x22,0))
    light_counter_replay(waddr);
    rt_log("rewind: the claim qword %#llx reads %#llx - its token %s - the qword is released "
           "(the game's own release shape)",
           (unsigned long long)(waddr - 12), (unsigned long long)q,
           self ? "names the waiter itself (a self-deadlock: the claimer waits on its own claim)"
           : owner ? "names a blocked or parked thread (its claim is abandoned while it cannot run)"
                   : "names no live thread (a pre-restore claimer, dead in the reborn world)");
    return 1;
}
// Run 141: the LightEventType counter dword is the wait's own predicate. Run 143's lift read
// settles the layout (sdk_0021.c:51749, f_7005372880 = WaitLightEvent): the state byte sits at p+0
// (LD8; its value only picks the claim variant - 0 does NOT abort), the counter at p+4 - the entry
// sets x19 = p+4, claims it 0->1 exclusively, parks in svc 0x34 type-2 while it reads 1, and the
// PROCEED at 2 CONSUMES it (stx32 0 - the run-141 "sticky" reading was wrong). The kernel samples
// the park address itself, so waddr = p+4 and the counter is the dword AT waddr.
// A signal consumed before the capture leaves the counter at 1 forever - the parked-forever shape
// - and no wake can substitute (the woken loop re-enters the wait while the counter still reads 1).
// The replay stores the game's own commit (2) AT THE COUNTER (waddr), gated on reading exactly 1:
// a 0 counter belongs to a waiter already past the predicate, and arming a 2 there would let a
// FUTURE genuine contender through without waiting. Run 144: the replay fired 14x on the same
// address and the world still spun - the counter is a SECONDARY loop (the waiter's own entry claim
// rewrites it to 1 every pass; the replay only shortens each park), not the blocker. The blocker
// is the claim qword - see light_lock_release_one.
static int light_counter_replay(uint64_t waddr) {
    uint32_t counter = 0;
    if (!plat_mem_read(waddr, &counter, 4) || counter != 1) return 0;
    if (!plat_mem_writable(waddr, 4) && !mem_watch_armed(waddr)) return 0;   // bar344: watch-aware
    st32(waddr, 2);
    rt_log("rewind: the counter at %#llx (waddr) reads 1 (a signal consumed before the capture) - replayed as 2",
           (unsigned long long)waddr);
    return 1;
}

int kern_rewind_release_light_locks(void) {
    uint64_t laddrs[32];
    int n = 0;
    lock();
    uint64_t now = kern_now_ns();
    for (RtThread *t = g_wait; t && n < 32; t = t->next)
        if (t->wkind == W_ADDRESS && t->waddr >= 12 && t->st_since && now > t->st_since &&
            now - t->st_since >= 15000000000ull)
            laddrs[n++] = t->waddr;   // the wait address itself (light_lock_release_one's waddr)
    unlock();
    int freed = 0;
    for (int i = 0; i < n; i++) freed += light_lock_release_one(laddrs[i]);
    return freed;
}

// The restore-time release (run 136's lesson): every REGISTERED address waiter counts. The main may
// never re-register (its captured chain unreadable -> parked as exited), and then the heartbeat's
// 15 s-aged path never fires at all - the dead claimer's qword would outlive every run. The collector
// drops the age filter; duplicate addresses self-dedup (the helper skips a qword that already reads 0).
int kern_rewind_release_light_locks_all(void) {
    uint64_t laddrs[32];
    int n = 0;
    lock();
    for (RtThread *t = g_wait; t && n < 32; t = t->next)
        if (t->wkind == W_ADDRESS && t->waddr >= 12) laddrs[n++] = t->waddr;
    unlock();
    if (n == 32)
        rt_log("rewind: the restore-time light-lock release set hit its 32-entry cap - further claims wait for the heartbeat");
    int freed = 0;
    for (int i = 0; i < n; i++) freed += light_lock_release_one(laddrs[i]);
    return freed;
}

// P1 (run 70): the orphaned-owner release. A forever-parked owner (the fault-skipped main) leaves its
// critical-section mutexes locked; its waiters block in W_LOCK forever - the aged-lock rows of the
// run-70 heartbeat (0x64/63/62/60, ages to 140 s). A dead owner's lock is released the way process
// teardown releases one - but through the HANDOFF, not a bare zero (run 76): zeroing the word never
// woke the kernel's sleeping W_LOCK waiters (they only wake via the handoff path), so every released
// lock stayed taken as far as its sleepers knew and the nudge/release cycle re-ran each round with the
// main blocked at the same lock for 120+ s. lock_handoff hands the freed lock to its best waiter - the
// word becomes the waiter's tag, so its Enter CAS then owns it (a ghost owner's tag is overwritten
// with it) - and wakes it; with no waiter the word is cleared. A thread stuck >= 15 s in S_RUN is the
// other victim shape (0x5b's LeaveEv CAS spin): its partner died mid-handshake, and its CAS word - the
// wobj it keeps re-reading - joins the release set so the spin sees the freed state. The caller gates
// this on "nothing in the world is progressing", so a live spinner cannot be hit and the handoff never
// steals from a live owner. Returns how many lock words were released.
static void lock_handoff(uint64_t addr);
static uint64_t rw_waits_section_locked(void *buf, uint64_t cap);   // P1 (A): the wait-state section (defined below the fold sites)
int kern_rewind_release_locks(void) {
    uint64_t addrs[32];
    int n = 0, handed = 0, trunc = 0;
    lock();
    uint64_t now = kern_now_ns();
    for (RtThread *t = g_wait; t && n < 32; t = t->next)
        if (t->wkind == W_LOCK && t->waddr && t->st_since && now > t->st_since &&
            now - t->st_since > 15ull * 1000000000ull) {
            int known = 0;
            for (int i = 0; i < n && !known; i++) known = addrs[i] == t->waddr;
            if (!known) addrs[n++] = t->waddr;
            if (n == 32) trunc = 1;   // the fixed 32-window: more aged locks exist than this pass names
        }
    for (RtThread *t = g_all; t && n < 32; t = t->all) {
        if (!t->started || t->exited || t->st != S_RUN || !t->wobj || !t->st_since) continue;
        if (now <= t->st_since || now - t->st_since <= 15ull * 1000000000ull) continue;
        int known = 0;
        for (int i = 0; i < n && !known; i++) known = addrs[i] == t->wobj;
        if (!known) addrs[n++] = t->wobj;
    }
    for (int i = 0; i < n; i++) {
        if (!plat_mem_readable(addrs[i], 4)) continue;
        // Run 129: a garbage spin word (thread 0x60's captured EnterEv x19) pointed into the host
        // image - readable, so this loop wrote into pokinative's own text and the rw-heartbeat (no fault
        // guard of its own) killed the process. Only hand off words the runtime tracks as writable.
        // bar343-b: the same watch-aware shape as the frame kick (run278) - a WATCH_ALL-armed page is
        // read-only protected but kernel writes to it are LEGAL (the fault thaw reports the writer and
        // the sweep re-arms later). 0x51's handoff mutex 0x5df1ca4e0 sits on the trial's own watch
        // page and the plain guard refused the release 18x, leaving the carrier spinning in its
        // allocator redesign forever.
        if (!plat_mem_writable(addrs[i], 4) && !mem_watch_armed(addrs[i])) {
            rt_log("rewind: the aged lock word %#llx is not writable and not watch-armed (a re-protected "
                   "or foreign page) - left as is",
                   (unsigned long long)addrs[i]);
            continue;
        }
        // The owner revalidation (the review's blind-steal class): the lock word's tag is the owner's
        // guest HANDLE (lock_acquire_for stores v & ~WAITERS_BIT) - resolve it through the handle
        // table, not through the sdk internal tid (the first attempt matched the tid, which never
        // matched, logs165's aged crawl). Refuse only a NATIVE runner (a reborn owner's captured
        // sections are abandoned by design - the body pump will never run their Leave - and a
        // reborn body that holds a lock 15 s+ is itself wedged, exactly the aged-release case).
        uint32_t word = ld32(addrs[i]);
        RtThread *ow = h_peek((uint32_t)(word & ~WAITERS_BIT), O_THREAD);
        if (ow && !ow->rw_rec && !ow->exited && ow->st == S_RUN && ow->cur_core >= 0) {
            rt_log("rewind: the aged lock %#llx's owner %#x is a live native runner - the handoff leaves it",
                   (unsigned long long)addrs[i], word & ~WAITERS_BIT);
            continue;
        }
        lock_handoff(addrs[i]);   // G held: hand to the best waiter, else clear - svc 0x1B's exact path
        handed++;
    }
    unlock();
    if (trunc)
        rt_log("rewind: the aged-lock release set hit its 32-entry cap - further aged locks wait for the next round");
    return handed;   // the handed-off count, not the collected count (the caller's log names the release)
}


// A reborn continuation that returns to the host: the captured state was a call site whose function
// completed (the main's clamped SignalLightEvent) or a chain that unwound. Parking starves the thread's
// dependents (the run-34 stall: the presenter's frame wait needs the main's loop). The thread's top-level
// guest function (RtThread.entry; the main's nnMain) is its own loop - re-entering it over the restored
// world keeps the thread alive as the pump its dependents wait on. The pump re-applies the record first
// (the entry's fresh run overwrites the captured stack from the top down - normal), then rt_calls the
// entry; the entry running its loop never returns, so this call IS the thread's new life. An entry that
// returns (or a thread with no record/entry) parks.
static void park_returned(RtThread *t, const char *what);
static int (*rw_redo)(void *t);   // rewind.c's redo: re-apply the thread's rebirth record (defined below)
static uint64_t rw_main_entry;   // the main's nnMain (rewind.c registers it at the restore) (runs 92/95)
void kern_rewind_main_entry_hook(uint64_t fn) { rw_main_entry = fn; }
// The pump counters are per restored world - main_entries gates the container-head retirement on the
// first pass, and a second restore inheriting the first world's count would skip it. rewind.c resets
// both at every restore (the world is parked there: no pump entry can race the reset).
static uint64_t rw_pump_entries, rw_pump_main_entries;
void kern_rewind_pump_reset(void) {
    __atomic_store_n(&rw_pump_entries, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_pump_main_entries, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rw_pump_pass0, 1, __ATOMIC_RELAXED);
}
// A forever-park (the continuation ended: no pump, a trampoline entry, nnMain, the entry returned).
// The thread held its core up to here - leaving it set starves every runnable thread on that core
// forever (run 70: the parked main and the mutex spinner 0x5b ate two of three cores, the presenter
// starved in S_CORE and no present ever closed the window). Hardware-plausible: a sleeping thread owns
// no core. Releases the core, drops the preempt request and settles the sched accounting to a stopped
// state before the wait.
static void park_forever(RtThread *t, const char *what) {
    lock();
    if (t->cur_core >= 0) {
        acct(t, S_OFF);
        core_put(t);
    } else if (t->st == S_RUN) {
        acct(t, S_OFF);
    }
    t->preempt = 0;
    t->parked = 1;
    t->sync_since = 0;   // a parked thread's sync intent is closed (the valve must not wait on it)
    // The thread leaves the world for good - present it as EXITED to the kernel, exactly as
    // thread_finish does: the restored world's joins (WaitForExitThread's svcWaitSynchronization on the
    // thread handle) resolve instead of blocking forever or erroring into the sdk's abort (run 106: the
    // pumped main blocked at WaitForExitThread on a thread the replay had parked forever). The host
    // thread itself stays parked here; only the guest-visible state moves.
    t->exited = 1;
    // The pass-0 gate: a pump that ends here (drained, raw-resumed, completed) would leave the
    // workers gated forever when no pass completed - open the gate with the world alive.
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 2 &&
        !__atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED)) {
        __atomic_store_n(&rw_pump_pass0, 1, __ATOMIC_RELAXED);
        for (RtThread *x = g_all; x; x = x->all) plat_cond_broadcast(&x->cv);
    }
    // The sdk's real exit zeroes ThreadType+0x1b0 (the kernel handle) - but the logs174 lesson:
    // the game's DestroyThread then re-enters WaitForExitThread, which reads [0x1b0] fresh and
    // passes it to svc 0x18; with 0 the svc returns 0xE401 and the sdk's diag::Abort tears the
    // world down. With the handle KEPT the same wait resolves via the kernel predicate
    // (t->exited) and DestroyThread's close path meets the parked-keeper. The "guest polls a
    // live tid" risk the zeroing covered has no live repro - the E401 Break does.
    wake_sync_waiters_for(O_THREAD, t);   // targeted: a broadcast resets every OTHER join's age (logs167's crawl)
    rt_log("rewind: thread %#x %s - parked (its core released, the thread presents as exited)",
           t->handle, what);
    for (;;) plat_cond_wait(&t->cv, &G);
}
// bar352 (the frame-driver probe reach): bar351-a proved the blind spot - guest main 0x51
// ran 308 FATALs across its whole lane (TlsHeapCentral::UncacheSmallMemoryList reading 0,
// the alloc nulls, then the terminal main+0x165e858 fallback loop reading 0x42) with ZERO
// probe cover: the main-loop pump arms its own fault_jmp by bare setjmp and never sets
// fault_armed, so kern_rewind_fault_recover bails before the bar348 probe. The probe body
// moves HERE (both call sites share it; identical output, the shots cap still applies -
// RtThread.fault_probe_shots). The pump's else-branch photographs its faults with the same
// recipe: pc/access/addr/sp/waddr/x30, both register sweeps, the x0..x7 derefs, the bar350
// object words. Pure evidence, every read plat-guarded.
static void kern_fault_probe_photo(const RtThread *t, const Cpu *c) {
    uint64_t fa = rt_fault_addr;
    char p1[96];
    const char *ac = rt_fault_access == 1 ? "writing"
                     : rt_fault_access == 8 ? "executing"
                     : rt_fault_access == 0 ? "reading" : "?";
    rt_log("rewind: thread %#x bar348 fault probe: pc %s, %s (access %d), fault addr %#llx, "
           "sp %#llx, waddr %#llx, x30 %#llx",
           t->handle, ldr_describe(c->pc, p1, sizeof p1), ac, rt_fault_access,
           (unsigned long long)fa, (unsigned long long)c->sp,
           (unsigned long long)t->waddr, (unsigned long long)c->x[30]);
    rt_log("rewind: thread %#x bar348 fault probe sweep low: "
           "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx "
           "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx",
           t->handle,
           (unsigned long long)c->x[0], (unsigned long long)c->x[1],
           (unsigned long long)c->x[2], (unsigned long long)c->x[3],
           (unsigned long long)c->x[4], (unsigned long long)c->x[5],
           (unsigned long long)c->x[6], (unsigned long long)c->x[7],
           (unsigned long long)c->x[8], (unsigned long long)c->x[9],
           (unsigned long long)c->x[10], (unsigned long long)c->x[11],
           (unsigned long long)c->x[12], (unsigned long long)c->x[13],
           (unsigned long long)c->x[14], (unsigned long long)c->x[15]);
    rt_log("rewind: thread %#x bar348 fault probe sweep high: "
           "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx "
           "%#llx %#llx %#llx %#llx %#llx %#llx %#llx",
           t->handle,
           (unsigned long long)c->x[16], (unsigned long long)c->x[17],
           (unsigned long long)c->x[18], (unsigned long long)c->x[19],
           (unsigned long long)c->x[20], (unsigned long long)c->x[21],
           (unsigned long long)c->x[22], (unsigned long long)c->x[23],
           (unsigned long long)c->x[24], (unsigned long long)c->x[25],
           (unsigned long long)c->x[26], (unsigned long long)c->x[27],
           (unsigned long long)c->x[28], (unsigned long long)c->x[29],
           (unsigned long long)c->sp);
    {
        const uint64_t pr[8] = {c->x[0], c->x[1], c->x[2], c->x[3],
                                c->x[4], c->x[5], c->x[6], c->x[7]};
        char pd[8][24];
        for (int i = 0; i < 8; i++) {
            if (plat_mem_readable(pr[i], 8))
                snprintf(pd[i], sizeof pd[i], "%#llx",
                         (unsigned long long)*(const uint64_t *)(uintptr_t)pr[i]);
            else
                snprintf(pd[i], sizeof pd[i], "%s", "X");
        }
        rt_log("rewind: thread %#x bar348 fault probe derefs: x0 [%s], x1 [%s], "
               "x2 [%s], x3 [%s], x4 [%s], x5 [%s], x6 [%s], x7 [%s]",
               t->handle, pd[0], pd[1], pd[2], pd[3], pd[4], pd[5], pd[6], pd[7]);
    }
    {
        // bar350: the object-words photograph - x0+0x20..0x48 picks the poisoned cache
        // word (the +0x40 dir pointer candidate in the small-alloc path).
        const uint64_t offs[6] = {0x20, 0x28, 0x30, 0x38, 0x40, 0x48};
        char wd[6][24];
        for (int i = 0; i < 6; i++) {
            uint64_t w = c->x[0] + offs[i];
            if (plat_mem_readable(w, 8))
                snprintf(wd[i], sizeof wd[i], "%#llx",
                         (unsigned long long)*(const uint64_t *)(uintptr_t)w);
            else
                snprintf(wd[i], sizeof wd[i], "%s", "X");
        }
        rt_log("rewind: thread %#x bar350 object words: x0+%#x [%s], +%#x [%s], "
               "+%#x [%s], +%#x [%s], +%#x [%s], +%#x [%s]",
               t->handle,
               (unsigned)offs[0], wd[0], (unsigned)offs[1], wd[1],
               (unsigned)offs[2], wd[2], (unsigned)offs[3], wd[3],
               (unsigned)offs[4], wd[4], (unsigned)offs[5], wd[5]);
    }
    {
        // bar354: the tls-cache-header photograph at the alloc face. bar353-a: the
        // allocator faults reading 0 with this = the CENTRAL dir object, wholly
        // sane and =cap - including +0x40 = 0x5ded4c000, the per-thread cache header
        // pointer. The lift's small-alloc path (f_700531cef0 at L_700531d164) loads
        // x21 = [this+0x40] and walks the HEADER (its claim helpers run at x21+0x30,
        // the CS word family sits at x21+0x48) - so the exact-0 lives IN the header.
        // Photograph the header words with capture verdicts (=cap / !=cap(value) /
        // uncov); the poison word names itself, and the cure then restores it.
        if (c->pc == 0x700531cef0ull && c->x[0] &&
            plat_mem_readable(c->x[0] + 0x40, 8)) {
            uint64_t hdr = *(const uint64_t *)(uintptr_t)(c->x[0] + 0x40);
            if (hdr && plat_mem_readable(hdr, 0x58)) {
                const uint64_t hoffs[11] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28,
                                             0x30, 0x38, 0x40, 0x48, 0x50};
                char hl[768];   // bar360 (the review): 11 words x ~47 chars + header overflowed
                                // the old 512 in the ALL-!=cap case - exactly the poisoned-header
                                // case this photo exists for, and it truncated before +0x48
                int o = snprintf(hl, sizeof hl,
                                 "rewind: thread %#x bar354 tls-cache header %#llx:",
                                 t->handle, (unsigned long long)hdr);
                for (int i = 0; i < 11; i++) {
                    uint64_t a = hdr + hoffs[i];
                    uint64_t live = *(const uint64_t *)(uintptr_t)a;
                    uint8_t capw[8];
                    int cov = mem_rewind_capture_read(a, capw, 8);
                    uint64_t capv;
                    memcpy(&capv, capw, 8);
                    if (o <= 0 || o >= (int)sizeof hl - 64) break;
                    o += snprintf(hl + o, sizeof hl - (size_t)o, " +%#x %llx",
                                  (unsigned)hoffs[i], (unsigned long long)live);
                    if (!cov)
                        o += snprintf(hl + o, sizeof hl - (size_t)o, " uncov");
                    else if (capv == live)
                        o += snprintf(hl + o, sizeof hl - (size_t)o, " =cap");
                    else
                        o += snprintf(hl + o, sizeof hl - (size_t)o, " !=cap(%llx)",
                                      (unsigned long long)capv);
                }
                rt_log("%s", hl);
            }
        }
    }
    {
        // bar356: the container scan. bar355-a photographed the fold wherever it
        // lands (bit 31 cleared: the arena node 0x5e156d720 -> 0x56156d720, the
        // free path 0x5c0001001 -> 0x540001001 - two families, one bit), and the
        // origin word survives whole and =cap. The folded pointer must live in a
        // container word before the faulting deref reads it: scan one page around
        // each pointer-bearing base (the key registers, the wait word, the stack)
        // for the folded value and its bit-31 origin. Every hit names the slot
        // that HOLDS the poisoned pointer, with its capture verdict - the next bar
        // aims the write watch at that slot. Guarded reads, capped at 12 hits.
        if (fa) {
            // bar364: x10/x11 join the windows. bar362-b profiled the blind spot -
            // the WalkAllocatedPtrs_ fault photos run on x10 (the folded node it
            // derefs) and x11 (the packed-tree segment base 0x5e156d000, the
            // metadata that mutates post-restore); bar356's window list never
            // scanned either, so the tree page yielded 0 hits while carrying the
            // fold's home candidates.
            const uint64_t folded = fa, origin = fa ^ (1ull << 31);
            const uint64_t bases[10] = {c->x[0], c->x[10], c->x[11], c->x[19],
                                        c->x[20], c->x[21], c->x[22], c->x[23],
                                        t->waddr, c->sp};
            const char *bn[10] = {"x0", "x10", "x11", "x19", "x20", "x21", "x22",
                                 "x23", "waddr", "sp"};
            int hits = 0;
            for (int b = 0; b < 10 && hits < 12; b++) {
                if (!bases[b]) continue;
                int dup = 0;   // the same page twice would only repeat its hits
                for (int k = 0; k < b; k++)
                    if (bases[k] && (bases[k] ^ bases[b]) < 0x2000) dup = 1;
                if (dup) continue;
                for (uint64_t o = 0; o < 0x2000 && hits < 12; o += 8) {
                    uint64_t a = ((bases[b] & ~7ull) - 0x1000 + o) & ~7ull;
                    uint64_t v;
                    if (!plat_mem_read(a, &v, 8)) continue;
                    if (v != folded && v != origin) continue;
                    uint8_t capw[8];
                    int cov = mem_rewind_capture_read(a, capw, 8);
                    uint64_t capv;
                    memcpy(&capv, capw, 8);
                    rt_log("rewind: thread %#x bar356 container: %#llx near %s = %#llx "
                           "(the %s)%s", t->handle, (unsigned long long)a, bn[b],
                           (unsigned long long)v,
                           v == folded ? "folded pointer" : "bit-31 origin",
                           cov ? (capv == v ? " =cap" : " !=cap") : " uncov");
                    hits++;
                }
            }
            rt_log("rewind: thread %#x bar356 container scan done: %d hit(s) "
                   "(folded %#llx / origin %#llx)", t->handle, hits,
                   (unsigned long long)folded, (unsigned long long)origin);
        }
    }
    {
        // bar357: the stack-frame photograph. bar356-a named the poison's home
        // in BOTH families: the folded pointers sit in STACK words of the
        // faulting threads themselves (0x11ffff660 near sp ~0x11ffff330 on
        // 0x1001, 0x11267fee8 on 0x100c - both uncov), not in the heap, not in
        // the TLS header. A stack word belongs to a frame; the frame names the
        // function whose locals hold the folded pointer, and the write watch
        // then aims at a stable frame-base slot instead of the moving word.
        // Photograph the frame window sp..sp+0x400 word by word with the
        // capture verdict, then zoom +/-0x30 around the first folded/origin
        // words the page scan finds near the stack. Guarded reads, 4 qwords a
        // line, capped at 2 zooms.
        const uint64_t base = c->sp & ~7ull;
        rt_log("rewind: thread %#x bar357 stack frame: sp %#llx, window "
               "+0x0..+0x400, one verdict per word (=cap | !=cap | uncov)",
               t->handle, (unsigned long long)c->sp);
        for (uint64_t a = base; a < base + 0x400; a += 32) {
            char hl[640];
            int o = snprintf(hl, sizeof hl, "rewind: thread %#x bar357 +%llx:",
                             t->handle, (unsigned long long)(a - base));
            for (int k = 0; k < 4; k++) {
                const uint64_t wa = a + (uint64_t)k * 8;
                uint64_t v;
                if (!plat_mem_read(wa, &v, 8)) {
                    o += snprintf(hl + o, sizeof hl - (size_t)o, " [X]");
                    continue;
                }
                const char *tag = "";
                if (fa && v == (uint64_t)fa) tag = " *f*";
                else if (fa > 0xfff && v == ((uint64_t)fa ^ (1ull << 31)))
                    tag = " *O*";
                uint8_t capw[8];
                int cov = mem_rewind_capture_read(wa, capw, 8);
                uint64_t capv;
                memcpy(&capv, capw, 8);
                o += snprintf(hl + o, sizeof hl - (size_t)o, " %#llx%s%s",
                              (unsigned long long)v, tag,
                              cov ? (capv == v ? "=cap" : "!=cap") : "uncov");
            }
            rt_log("%s", hl);
        }
        if (fa) {
            const uint64_t folded = fa, origin = fa ^ (1ull << 31);
            int zooms = 0;
            for (uint64_t s = 0; s < 0x2000 && zooms < 2; s += 8) {
                const uint64_t a2 = ((base & ~7ull) - 0x1000 + s) & ~7ull;
                uint64_t v;
                if (!plat_mem_read(a2, &v, 8)) continue;
                if (v != folded && v != origin) continue;
                rt_log("rewind: thread %#x bar357 zoom around %#llx "
                       "(the %s):", t->handle, (unsigned long long)a2,
                       v == folded ? "folded word" : "origin word");
                for (uint64_t z = a2 - 0x30; z <= a2 + 0x28; z += 16) {
                    char hl[400];
                    int o = snprintf(hl, sizeof hl,
                                     "rewind: thread %#x bar357  %#llx:",
                                     t->handle, (unsigned long long)z);
                    for (int k = 0; k < 2; k++) {
                        const uint64_t wa = z + (uint64_t)k * 8;
                        uint64_t v2;
                        if (!plat_mem_read(wa, &v2, 8)) {
                            o += snprintf(hl + o, sizeof hl - (size_t)o, " [X]");
                            continue;
                        }
                        const char *tag = (wa == a2) ? " *" : "";
                        uint8_t capw[8];
                        int cov = mem_rewind_capture_read(wa, capw, 8);
                        uint64_t capv;
                        memcpy(&capv, capw, 8);
                        o += snprintf(hl + o, sizeof hl - (size_t)o, " %#llx%s%s",
                                      (unsigned long long)v2, tag,
                                      cov ? (capv == v2 ? "=cap" : "!=cap")
                                          : "uncov");
                    }
                    rt_log("%s", hl);
                }
                zooms++;
            }
        }
    }
}

// The entry-depth Cpu (thr_new's fresh shape). A completed continuation's entry
// pump must not reuse the captured register file: those registers belong to the
// captured call depth (a mid-wait wrapper), and their stale callee-saved values
// are the NULL-store fault class (bar375-a: x25 = 0 stored through by the re-run
// body). The entry convention is the one a born thread starts with: zeroed
// registers, the thread's own TLS/TLR, a fresh stack; rt_call sets x0 and x30.
static void entry_cpu(Cpu *c, RtThread *t) {
    memset(c, 0, sizeof *c);
    c->sp = t->stack_top & ~15ull;
    c->tpidrro = (uint64_t)(uintptr_t)t->tlr;
    c->tpidr = (uint64_t)(uintptr_t)t->tls;
    c->excl_addr = ~0ull;
    c->thread = t;
}

// The launch-machinery gate (bar378): the restored stack's captured return chain
// can walk a reborn thread out of its captured wrapper and back into the sdk
// thread-start machinery - the trampoline re-reads its one-shot initial frame
// (the original start consumed its arg slot) and calls the body with the stale
// arg (bar377-a: f_700341348c dereferenced x19 = its NULL argument). bar378-a
// proved the entry-pc check is not enough: the return chain lands at an INTERIOR
// site (the trampoline's post-call return address), so the gate covers the full
// text of both launch functions (sdk_table.c: the trampoline 0x700537e9f0 spans
// 0x74 bytes to 0x700537ea64, the CreateThread wrapper 0x70053783c0 spans 0xd4
// bytes to 0x7005378494). Dispatching a reborn thread into either range is
// always the crossing, never honest work. Called from rt_dispatch on every
// dispatch; cheap: one atomic load plus the record check.
int kern_rewind_launch_gate(const Cpu *c) {
    if (!rewind_replaying()) return 0;
    RtThread *t = (RtThread *)c->thread;
    if (!t || !t->rw_rec) return 0;
    return (c->pc >= 0x700537e9f0ull && c->pc < 0x700537ea64ull) ||
           (c->pc >= 0x70053783c0ull && c->pc < 0x7005378494ull);
}

void kern_rewind_launch_park(Cpu *c) {
    RtThread *t = (RtThread *)c->thread;
    char d[64], e[64];
    rt_log("rewind: thread %#x the captured continuation re-entered the thread-start launch "
           "machinery (%s via x30 %s) - parked (the initial frame is one-shot; the continuation "
           "walked out of its captured wrapper chain)",
           t->handle, ldr_describe(c->pc, d, sizeof d), ldr_describe(c->x[30], e, sizeof e));
    t->fault_armed = 0;
    park_forever(t, "parked (re-entered the thread-start trampoline/wrapper - the launch "
                    "machinery is one-shot)");
}

static void pump_or_park(RtThread *t, Cpu *c) {
    (void)c;
    uint64_t n = __atomic_fetch_add(&rw_pump_entries, 1ull, __ATOMIC_RELAXED);
    // logs157: the second return address walked the frame chain (mov 0x0(%rbp),%rax; mov 0x8(%rax),%r8)
    // and a reborn resume path's chain holds a 0 link - the log's own argument load faulted at
    // pump_or_park+0x33 reading 0x8 BEFORE any pump logic ran, nine times per thread until the skip cap
    // parked the main and 0x100c (the pump request was set, the pump never began). return_address(0)
    // reads the stack slot, no chain walk - keep that one only.
    rt_log("rewind: thread %#x pump_or_park entered (%llu) from %p, pending %d", t->handle,
           (unsigned long long)n, __builtin_return_address(0),
           __atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED));
    // The re-entry guard: the pump's own dispatches cross safe points, and a second pump_or_park while
    // the first loop is live (run 112: entered from pump_or_park's own address - the recursion's path
    // still unnamed) would stack a second loop over the first. State 2 means the pump is running: ignore.
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 2) {
        rt_log("rewind: thread %#x the pump is already active - the re-entry is ignored", t->handle);
        return;
    }
    // This entry consumes the request and marks the pump active (runs 112/157: the state-2 guard needs
    // a writer INSIDE the pump - the park-current hooks used to pre-set 2 and the guard refused their
    // own legit call).
    __atomic_store_n(&t->rw_pump_pending, 2, __ATOMIC_RELAXED);
    // Runs 158/162: the completion releases the thread's captured critical sections. The captured
    // continuation just returned to the host - the section it held at the arm will never run its
    // Leave (the body pump discards those frames), so the lock word keeps the captured owner tag
    // forever: every waiter blocks behind a ghost (the Deck's logs162: 0x5c waited on 0x100c's word
    // and never reached its present). Hand the abandoned locks to their best waiters - svc 0x1B's
    // exact handoff path - before the pump/park decision. The heartbeat's 15 s-aged path stays as
    // the safety net for owners that never complete.
    if (t->rw_rec) {
        uint64_t laddrs[32];
        int ln = 0;
        lock();
        for (RtThread *w = g_wait; w && ln < 32; w = w->next)
            if (w->wkind == W_LOCK && w->wobj == t->handle && w->waddr) laddrs[ln++] = w->waddr;
        for (int i = 0; i < ln; i++) {
            if (!plat_mem_writable(laddrs[i], 4)) continue;
            // The pump-completion release (runs 158/162): the completing thread is BETWEEN its
            // captured path and the body pump - it holds nothing legitimately, the captured
            // sections are abandoned by design. No owner revalidation here (the first attempt's
            // tid match never matched anyway - the word tag is a guest HANDLE, logs165's lesson).
            lock_handoff(laddrs[i]);
        }
        unlock();
    }
    uint64_t fn = t->entry ? t->entry : rw_main_entry;
    if (!t->rw_rec || !rw_redo || !rw_redo(t) || !fn) {
        rt_log("rewind: thread %#x the continuation returned to the host - no pump: %s", t->handle,
               !t->rw_rec ? "no record" : !fn ? "no entry" : "no redo");
        t->fault_armed = 0;
        park_forever(t, "the captured continuation returned to the host");
    }
    char d[128];
    // P1 (run 61): the sdk thread-start trampoline sdk+0x37e9f0 reads its inner entry from
    // *(stack_top) - the one-shot initial frame the CreateThread wrapper stamps at first start and
    // the thread's own first frame consumes. A re-entry after the captured continuation completed
    // reads dead stack (0) and dies on pc 0. Direct guest entries re-enter cleanly (their convention
    // has no initial-frame dependency), and the main's pump target is the registered nnMain - pump
    // those; park the trampoline entries with their ThreadType words logged for a later re-entry fix.
    if (t->entry == 0x700537e9f0ull && fn != rw_main_entry) {
        // Run 128: the ThreadType object must come from the thread's OWN TLR block - the captured
        // +0x1f8 chain (kept as captured since 48d6c54; the restored world references the object at
        // exactly the captured address) - NOT from t->arg. A matched thread's t->arg is the LOCAL
        // boot's CreateThread svc argument: still readable for some workers (0x1003/0x101f pumped
        // through it), but stale for others - 0x1019/0x1014's reads came back all-zero /
        // 0xffffff00ffffff and the pump refused them. The captured ThreadType rides the snapshot for
        // born and matched threads alike, so the +0x1f8 slot of t->tlr always names a live object in
        // the restored world; the stale local pointer stays a named fallback.
        uint64_t obj = 0, w0 = 0, w8 = 0, w60 = 0, w68 = 0;
        const char *src = "the captured tlr +0x1f8";
        if (t->tlr && plat_mem_readable((uint64_t)(uintptr_t)t->tlr + 0x1f8, 8))
            obj = *(const uint64_t *)(uintptr_t)(t->tlr + 0x1f8);
        if (obj && plat_mem_readable(obj + 0x60, 16)) {
            w60 = *(const uint64_t *)(uintptr_t)(obj + 0x60);
            w68 = *(const uint64_t *)(uintptr_t)(obj + 0x68);
            if (plat_mem_readable(obj, 16)) {
                w0 = *(const uint64_t *)(uintptr_t)obj;
                w8 = *(const uint64_t *)(uintptr_t)(obj + 8);
            }
        } else if (t->arg && plat_mem_readable(t->arg + 0x60, 16)) {
            obj = t->arg;
            src = "the stale local t->arg";
            w60 = *(const uint64_t *)(uintptr_t)(obj + 0x60);
            w68 = *(const uint64_t *)(uintptr_t)(obj + 0x68);
            if (plat_mem_readable(obj, 16)) {
                w0 = *(const uint64_t *)(uintptr_t)obj;
                w8 = *(const uint64_t *)(uintptr_t)(obj + 8);
            }
        }
        // The re-entry fix (the logs159 Deck freeze): parking these workers as exited strands the
        // restored world - the presenter spins on a parked worker's critical section (heartbeat:
        // lock wait obj 0x100d), the main's task blocks in a light-event wait only workers signal,
        // and 12 condvar waiters age out every heartbeat round. The ThreadType's [0x68] holds the
        // captured user thread body (the CreateThread entry the trampoline would have called) - a
        // service loop that re-enters cleanly from its top - so pump it with the captured user arg
        // [0x60] (the trampoline's convention: fn=[0x68], arg=[0x60]; t->arg is the ThreadType
        // pointer itself - the CreateThread wrapper's argument, not the body's) instead of parking.
        // A lost slice of the captured continuation's work is what a rewind is for; the loop's waits
        // re-resolve against the restored kernel state.
        uint64_t body = w68, barg = w60;
        // logs168: a body pumped with a NULL user arg (the captured ThreadType's [0x60] was 0) ran
        // straight into a guest NULL deref. Without the arg the body cannot be re-run honestly.
        if (body && !barg)
            rt_log("rewind: thread %#x the captured body %s has a NULL user arg ([0x60] of %#llx) - "
                   "not pumped (the run-5 crash class)",
                   t->handle, ldr_describe(body, d, sizeof d), (unsigned long long)obj);
        if (body && barg && body != t->entry && rt_dispatch_lookup(body)) {
            rt_log("rewind: thread %#x the captured continuation completed - pumping its captured "
                   "thread body %s (arg %#llx from %s, ThreadType %#llx, stale local arg %#llx)",
                   t->handle, ldr_describe(body, d, sizeof d), (unsigned long long)barg, src,
                   (unsigned long long)obj, (unsigned long long)t->arg);
            t->fault_armed = 1;   // the loop's fault skips ride the recover's longjmp
            entry_cpu(c, t);
            rt_fpcr_sync(c);
            for (;;) {
                if (!setjmp(t->fault_jmp)) {
                    rt_call(c, body, 1, barg);   // x30 = RT_RET_HOST inside; the body's loop lives here
                } else {
                    // The fault skip re-runs the body fresh at ENTRY depth - a redo would
                    // re-apply the captured mid-wait Cpu, the exact register file this pump
                    // exists to avoid (bar375-a's x25 fault class).
                    if (++t->fault_skips > 8) {
                        t->fault_armed = 0;
                        park_forever(t, "the thread body faulted too often - the site is poison");
                    }
                    entry_cpu(c, t);
                    rt_fpcr_sync(c);
                    continue;
                }
                break;   // a service loop does not return; park named if one does
            }
            t->fault_armed = 0;
            park_forever(t, "the captured thread body returned");
        }
        rt_log("rewind: thread %#x the captured continuation completed - the sdk thread start "
               "(sdk+0x37e9f0) cannot be re-entered (the initial frame at stack_top is consumed), "
               "and no captured thread body to pump. ThreadType %#llx: [0] %#llx %s, [8] %#llx %s, "
               "[0x60] %#llx %s, [0x68] %#llx %s",
               t->handle, (unsigned long long)obj, (unsigned long long)w0,
               ldr_describe(w0, d, sizeof d), (unsigned long long)w8, ldr_describe(w8, d, sizeof d),
               (unsigned long long)w60, ldr_describe(w60, d, sizeof d), (unsigned long long)w68,
               ldr_describe(w68, d, sizeof d));
        t->fault_armed = 0;
        park_forever(t, "the sdk thread-start trampoline cannot be re-entered");
    }
    // P2 (run 69): a pump target of nnMain IS the main thread - re-entering nnMain restarts the whole
    // boot over the restored world (run 69's second boot: services re-opened, the game heap
    // re-initialized under the still-running reborn threads, every captured ThreadType read zeros
    // afterward). The main's frame-loop continuation returning to the host is a boundary the pump must
    // not cross: park instead - the stall (if any) is named by the heartbeat sampler, and the wait
    // table shows the main parked instead of a corrupted world.
    // Run 83's frame chains overturned the park for the REPLAY path: the job workers (half the reborn
    // roster) wait in condvars fed by the main's loop, and the presenter thread waits among them - a
    // parked main starves the whole world into the CV cycle with no presents. Run 84 measured the
    // first attempt: re-running the CHECKPOINT slice is useless - the checkpoint pc is a one-store tail
    // (f_7002a60f24 writes 1 at [x0+0x750]) and 3.5 million slices filled 60 s without feeding anyone.
    // The real loop comes from the CAPTURED FRAME CHAIN: the chain's outermost real frame is the boot's
    // dispatched entry (its lr is the RT_RET_HOST sentinel - re-entering it would re-run nnMain, run
    // 69's second boot), so the pump target is the next frame down - the loop's per-iteration work
    // function (f_700165e858 here: the step nnMain's loop calls each iteration). Each pass: pc = that
    // function start, sp = the captured frame's fp (its prologue pushes into the dead callee frames
    // below), x30 = RT_RET_HOST (the pass returns to this loop), x0 = a scratch in the dead region (the
    // step's result slot; nobody reads it here). The world's state persists between passes - each pass
    // is one loop iteration. The outermost real frame is skipped UNCONDITIONALLY (the boot entry is
    // recognizable only as the sentinel's child) and any frame whose function is the registered nnMain
    // is skipped besides. Replay-only: the in-session rerun keeps the executor's close-time walker and
    // the main's park there is the proven shape (v27 sessions).
    if (t->is_main || fn == rw_main_entry) {
        // The terminal fallback (run 168): a pump-off main reaches this block only when its captured
        // dispatch completed - parking strands the job workers with no frame driver, and no present
        // ever closes. The chain walk below is the same decode the Play path uses; run it for the
        // pump-off main too, and only a chain with no step frame parks as before.
        if (rw_redo && t->rw_rec) {
            uint64_t fps[40], lrs[40];
            uint64_t pump_pc = 0, pump_sp = 0, pump_fp = 0, pump_queue = 0, pump_task = 0, pump_pop = 0;
            char chain[1024];
            char d3[96];
            // Run 93: ldr_symbol returns GUEST addresses (rw_main_entry = nnMain's guest start), so
            // the main image's base is rw_main_entry - 0x165cad0; the pop is nnMain+0x150 and the
            // loop's step is nnMain+0x1d88 (run 90's decode).
            uint64_t g = rw_main_entry >= 0x165cad0ull ? rw_main_entry - 0x165cad0ull : 0;
            uint64_t known_step = g ? g + 0x165e858ull : 0;
            for (int walk = 0; walk < 2 && !pump_pc; walk++) {
                // Walk 0 reads the live x29 (the mid-wait captures' chain, the pump-on path). Walk 1
                // reads the record's captured x29: a completed ENTRY dispatch unwound past the
                // captured chain, but the captured frames' memory above the entry sp stays intact
                // (an entry dispatch only writes below sp), so the captured root still decodes
                // (run 168's completion reached the pump with the live chain gone). CAVEAT
                // (run220's race): a captured-CONTINUATION resume that ran before this walk returns
                // into the captured caller and its loop advance REWRITES frames inside the captured
                // region - walk 1 then reads mutated bytes. The run220 fix pair (arm at apply +
                // park-until-even at the wake bridge) makes that shape impossible for the request
                // carrier instead of repairing it here - re-applying the record's stack is forbidden
                // for the aliasing thread and could not undo the dispatch's game-visible effects.
                // 40 frames: logs170's
                // mid-body capture had the loop step BELOW 16 mid-body frames - the old cap cut the
                // nnMain frames off and the walk anchored on the outermost mid-body frame.
                const Cpu *rec_cpu = rewind_record_cpu(t->rw_rec);
                uint64_t root = (walk && rec_cpu) ? rec_cpu->x[29] : c->x[29];
                uint64_t fp = root;
                int nf = 0;
                for (; nf < 40 && fp && !(fp & 7); nf++) {
                    if (!plat_mem_readable(fp, 16)) break;
                    uint64_t next = *(const uint64_t *)(uintptr_t)fp, lr = *(const uint64_t *)(uintptr_t)(fp + 8);
                    fps[nf] = fp, lrs[nf] = lr;
                    if (next <= fp || next - fp > (64ull << 20)) { nf++; break; }
                    fp = next;
                }
                size_t u = (size_t)snprintf(chain, sizeof chain, "rewind: thread %#x the captured chain "
                                            "(x29 %#llx, nf %d):", t->handle,
                                            (unsigned long long)root, nf);
                for (int k = nf - 1; k >= 0 && u < sizeof chain - 8; k--) {
                    // The dispatch table maps FUNCTION STARTS only - a frame's return site is mid-function.
                    // Scan back to the nearest start (the prologue is < 0x800 bytes in practice).
                    uint64_t start = 0;
                    for (uint64_t a = lrs[k]; a + 0x8000ull > lrs[k] && !start; a -= 4) {
                        uint64_t hf = (uint64_t)(uintptr_t)rt_dispatch_lookup(a);
                        if (hf) start = rt_lifted_function(hf);
                    }
                    // logs168 run 5 (the Deck): a real return site INSIDE the known step function
                    // (lr nnMain+0x1e7c; the step spans 0x1d88..0x1f84) scanned back to no dispatch
                    // start, so the shape parked as 'no pumpable frame'. A raw lr within the step's
                    // window IS the step's shape - same function, same prologue, the frame overlay
                    // below applies unchanged.
                    // The exact span (the review of 3ae9797, finding C): the next dispatch start is
                    // nnMain+0x1f84, so the step ends at +0x1fc - a window past that would
                    // misattribute foreign functions' return sites to the step and pump a foreign
                    // frame tree under the step's overlay.
                    if (!start && known_step && lrs[k] >= known_step && lrs[k] - known_step <= 0x1fcull)
                        start = known_step;
                    char d2[96];
                    // Runs 160/153: an unresolved frame prints its RAW lr, not a bare 'host' - a guest
                    // lr here names a lookup failure, a host lr names a wrong-stack walk (x29 not the
                    // captured fp at walk time).
                    u += (size_t)snprintf(chain + u, sizeof chain - u, " %s",
                                          start ? ldr_describe(start, d2, sizeof d2)
                                                : ldr_describe(lrs[k], d2, sizeof d2));
                    if (!start || start == rw_main_entry) continue;
                    if (pump_pc && start != known_step) continue;
                    if (pump_pc && start == known_step) {
                        // logs170's mid-body capture: the outermost real frame was 16 frames of
                        // game code, the loop step sat DEEPER in the captured chain. The known
                        // step re-anchors the overlay wherever it sits - the outermost frame is
                        // only the anchor when the chain holds no step frame.
                        pump_pc = pump_sp = pump_fp = pump_queue = pump_task = pump_pop = 0;
                    }
                    pump_pc = start;   // the outermost real, non-boot frame: the loop's step function
                    pump_sp = fps[k];
                    // Run 90's decode (generated/main main_0148.c, f_700165cad0 = nnMain, verified against
                    // the capture with decode_pump.py): the step's OWN frame is fps[k+1] (the frame whose
                    // saved lr points into the step - fps[k] is its callee's), its saved incoming x19
                    // (nnMain's x19 = the task QUEUE object) sits at fps[k+1]+0x28, and the in-flight TASK
                    // (the pop's sret slot [sp_+8], nulled only after the step returns - the capture froze
                    // mid-step) sits at fps[k+2]-0x88 (nnMain: sp_ = sp-0xc0). The pop is f_700165cc20
                    // (x0 = queue, x8 = sret slot): main+0x165cc20, resolved from nnMain's guest start.
                    if (k + 1 < nf) pump_fp = fps[k + 1];
                    if (pump_fp) pump_sp = pump_fp + 0x30;   // frame-exact overlay: both prologues recompute x29 = sp-0x30
                    if (pump_fp && plat_mem_readable(pump_fp + 0x28, 8))
                        pump_queue = *(const uint64_t *)(uintptr_t)(pump_fp + 0x28);
                    if (k + 2 < nf && plat_mem_readable(fps[k + 2] - 0x88, 8))
                        pump_task = *(const uint64_t *)(uintptr_t)(fps[k + 2] - 0x88);
                    if (g && rt_dispatch_lookup(g + 0x165cc20ull)) pump_pop = g + 0x165cc20ull;
                    // The pump-off fallback trusts only the KNOWN loop shape: a foreign outermost frame
                    // would run with the step's frame overlay and argument convention. Leave the decode
                    // unset so the record-root walk gets its turn; the post-loop guard parks otherwise.
                    if (!rw_main_loop_pump && pump_pc != known_step) {
                        pump_pc = 0, pump_sp = 0, pump_fp = 0, pump_queue = 0, pump_task = 0;
                        continue;
                    }
                }
            }
            if (!pump_pc) {
                rt_log("rewind: thread %#x the captured chain:%s - no pumpable frame", t->handle, chain);
                if (raw_resume_on()) checkpoint_pump(t, c);
                t->fault_armed = 0;
                park_forever(t, "parked (never re-enters nnMain, no step frame found)");
            }
            // logs170: the pump-ON path trusted ANY outermost real frame and pumped a mid-game
            // function (the main captured 16 frames deep in frame work) under the step's overlay -
            // the queue read 0 from a foreign frame (the step's own frame holds nnMain's x19 queue
            // at +0x28; a foreign call tree does not) and 301 poisoned passes burned the main. A
            // pump without a task queue is an overlay lie: the task system is mandatory for the
            // loop step. Park named instead - the raw-resume (the next feature) is the honest
            // answer for mid-body shapes.
            if (pump_pc != known_step || !pump_queue) {
                rt_log("rewind: thread %#x the captured chain:%s - the outermost frame %s is not the "
                       "known main-loop step and the overlay reads NO task queue - the shape is a "
                       "mid-body capture, not the loop (pumping it would corrupt the queue overlay)",
                       t->handle, chain, ldr_describe(pump_pc, d3, sizeof d3));
                if (raw_resume_on()) checkpoint_pump(t, c);   // the raw resume: the record's captured
                                                              // state, no shape synthesis
                t->fault_armed = 0;
                park_forever(t, "parked (the captured shape is mid-body, no honest pump target)");
            }
            if (!rw_main_loop_pump && pump_pc != known_step) {
                rt_log("rewind: thread %#x the captured chain:%s - the pump stays off and the outermost "
                       "frame %s is not the known main-loop step - parking (no fallback driver for this "
                       "shape)",
                       t->handle, chain, ldr_describe(pump_pc, d3, sizeof d3));
                if (raw_resume_on()) checkpoint_pump(t, c);
                t->fault_armed = 0;
                park_forever(t, "parked (never re-enters nnMain, the chain is not the known loop)");
            }
            rt_log("rewind: thread %#x the captured chain:%s - the main-loop pump target %s "
                   "(sp %#llx, queue %#llx, pop %#llx, in-flight task %#llx)",
                   t->handle, chain, ldr_describe(pump_pc, d3, sizeof d3),
                   (unsigned long long)pump_sp, (unsigned long long)pump_queue,
                   (unsigned long long)pump_pop, (unsigned long long)pump_task);
            uint64_t slices = 0, last_fault_pc = 0, total_faults = 0;
            // bar345 (the task-drop lever): the poisoned pop leaves the loop
            int pop_dropped = 0, pop_faults = 0;
            int cache_cs_cleaned = 0;   // bar347: the abandoned-cache CS is released at most once
            uint64_t entry = __atomic_fetch_add(&rw_pump_main_entries, 1ull, __ATOMIC_RELAXED);
            rt_log("rewind: thread %#x the pump begins (entry %llu)", t->handle,
                   (unsigned long long)entry);
            const uint64_t scratch = pump_fp ? (pump_fp - 0x900) & ~15ull : 0;
            // Run 166: the pop's first registration destroyed the CAPTURED occupant of the loop's
            // global registration containers (the constructor chain d43c -> d7e8/d8b0/d978 ->
            // ecf0/f0c0/f490 slot-replaces the head and runs the old head's virtual dtor - the
            // chain walked captured state and aborted on the game's own ~IndexedHandleContainer
            // CheckObjectLeak; the pump saw the pop fault and parked at pass 0). A live boot
            // destroys a legitimately-dead occupant; the reborn world's occupant is captured state
            // whose dtor cannot run (its lock's owner names no live thread, the identity global
            // reads 0). Zero the three heads BEFORE the first pop so every registration takes the
            // old == 0 fast path - the captured occupant leaks, and a lost slice of work is what a
            // rewind is for. The head slots are module-data offsets (run 165's g math).
            // Run 321: behind the knob. bar321a ran it off and the pass faults stayed - but the
            // ctor's 0x8000 class went with it (f_7000cb29dc reads this very head: slot 0x46d3910
            // -> *(x22) feeds f_7000b44204 the NULL), so the zeroing IS one fault source, just
            // not barrier 4's root: without it the passes fault elsewhere (0x9737531, the list
            // walk) and the walk thread still dies. A diagnostic toggle, not a cure.
            if (!entry && pump_queue && head_zero_on()) {
                uint64_t mb = rw_main_entry >= 0x165cad0ull ? rw_main_entry - 0x165cad0ull : 0;
                static const uint64_t cslots[3] = {0x46d3910ull, 0x46dd4c8ull, 0x46dd2f0ull};
                for (int ci = 0; mb && ci < 3; ci++) {
                    uint64_t cptr = 0, chead = 0;
                    if (!plat_mem_readable(mb + cslots[ci], 8) ||
                        !plat_mem_read(mb + cslots[ci], &cptr, 8) || !cptr ||
                        !plat_mem_readable(cptr, 8) || !plat_mem_read(cptr, &chead, 8) || !chead)
                        continue;
                    if (!plat_mem_writable(cptr, 8)) {
                        rt_log("rewind: thread %#x the loop container %#llx's captured head %#llx "
                               "is not writable - left as is",
                               t->handle, (unsigned long long)cptr, (unsigned long long)chead);
                        continue;
                    }
                    stl64(cptr, 0);
                    rt_log("rewind: thread %#x the loop container %#llx's captured head %#llx is "
                           "zeroed - the pop's registration will not destroy it",
                           t->handle, (unsigned long long)cptr, (unsigned long long)chead);
                }
            }
            for (;;) {
                uint64_t task = 0;
                int faulted = 0, popped = 0;
                if (pump_pop && pump_queue && scratch && !pop_dropped) {
                    // the decoded nnMain loop: EVERY pass pops the next task and runs the step on it.
                    // Run 91: re-running the CAPTURED in-flight task is wrong - its step is half-done
                    // (the capture froze inside its call tree) and the re-run hits the sdk's
                    // TimedWaitConditionVariable owner assert (the CV's owner tag belongs to another
                    // thread now). The in-flight task is dropped - a lost slice of work is what a
                    // rewind is for - and only untouched tasks re-run.
                    // Run 161: a faulted or garbage pop must not reach the step - the null task
                    // faulted the step (pass 1) and an out-of-arena task pointer (0x632fc5500, past
                    // the restored heap's alias window) ran garbage through the flow into the game's
                    // own Break(0). The task must be a readable word inside the restored arena.
                    task = 0;
                    {
                        c->pc = pump_pop;
                        c->sp = scratch;
                        c->x[29] = 0;
                        c->x[30] = RT_RET_HOST;
                        c->x[0] = pump_queue;
                        c->x[8] = scratch;   // the sret slot: f_700165cc20 stores the task there
                        rt_fpcr_sync(c);
                        if (!setjmp(t->fault_jmp)) rt_dispatch(c);
                        else {
                            faulted = 1;
                            // The pass-0 instrument (the plan's lever-A prescription): the pop's own
                            // verdict - the fault's pc, the access address (the crash handler stashed
                            // it), the queue word's class, and the task registry's index/flag words
                            // the alloc reads at 0x7004765a30/0xa38 (the lift's literals). Runs 268:
                            // the queue argument itself decoded plausibly (0x618862820) and the pop
                            // died INSIDE its alloc/constructor tree - this line names which.
                            uint64_t fa = rt_fault_addr;
                            const char *ac = rt_fault_access == 1 ? "writing"
                                             : rt_fault_access == 8 ? "executing"
                                             : rt_fault_access == 0 ? "reading" : NULL;
                            const char *qc = "unreadable";
                            uint64_t q0 = 0;
                            // The review #16 (INFO 5): a zero queue is "unreadable" (plat_mem_readable
                            // rejects 0), so the "zero" case never fires. The "heap" bound also covers
                            // the stack block ([low+0x10000000, low+0x20000000)) - harmless: a queue
                            // there is still guest data, and the first word tells the class apart.
                            if (plat_mem_readable(pump_queue, 8)) {
                                q0 = *(const uint64_t *)(uintptr_t)pump_queue;
                                qc = pump_queue < 0x230000000ull ? "heap"
                                     : (pump_queue >= 0x300000000ull && pump_queue < 0x1300000000ull) ? "alias"
                                     : pump_queue >= 0x70000000000ull ? "module" : "foreign";
                            }
                            uint32_t ridx = 0;
                            uint8_t rflag = 0;
                            if (plat_mem_readable(0x7004765a30ull, 4)) ridx = *(const uint32_t *)(uintptr_t)0x7004765a30ull;
                            if (plat_mem_readable(0x7004765a38ull, 1)) rflag = *(const uint8_t *)(uintptr_t)0x7004765a38ull;
                            char d5[96];
                            if (ac)
                                rt_log("rewind: thread %#x the pop faulted: pc %s, %s address %#llx, "
                                       "queue %#llx (%s, first word %#llx), the task registry index %u "
                                       "init-flag %u",
                                       t->handle, ldr_describe(c->pc, d5, sizeof d5), ac,
                                       (unsigned long long)fa, (unsigned long long)pump_queue, qc,
                                       (unsigned long long)q0, ridx, rflag);
                            else
                                rt_log("rewind: thread %#x the pop faulted: pc %s (the trap class - "
                                       "no memory access, access %d), queue %#llx (%s, first word "
                                       "%#llx), the task registry index %u init-flag %u",
                                       t->handle, ldr_describe(c->pc, d5, sizeof d5), rt_fault_access,
                                       (unsigned long long)pump_queue, qc, (unsigned long long)q0,
                                       ridx, rflag);
                            // bar346 (the pop-alloc probe): bar345-a's T5 branch named the
                            // field. The task-drop lever grips (the pop DROPPED after 8
                            // faults) but the fallback scratch cannot replace a real pop -
                            // every fallback pass faulted identically in the step (301x
                            // 0x679ab88), and the caps parked the only frame driver again.
                            // The poison IS the pop's alloc path, so NAME it: pure evidence,
                            // no behavior change, every read plat-guarded (the pump host must
                            // not fault inside the probe). nndiag::detail::Abort takes the
                            // Result* in x0 - its raw word says WHY the grant was refused
                            // (an nn::Result is decodable offline); x1 is the message
                            // pointer; the queue's pool object (first word q0) and its
                            // vtable's +0x10 slot name WHERE the request-grant tree breaks
                            // (the decompile: [queue+0]->vtable+0x10 is the allocator
                            // f_700165cef0 calls); the tls heap word names the allocator's
                            // cache state (bar344-a's 0x1001 spin word family).
                            {
                                char d6[96];
                                rt_log("rewind: thread %#x bar346 pop-alloc probe: pc %s, access %d, "
                                       "fault addr %#llx, x0 %#llx, x1 %#llx, x2 %#llx, x3 %#llx, "
                                       "x8 %#llx, x19 %#llx, sp %#llx",
                                       t->handle, ldr_describe(c->pc, d6, sizeof d6),
                                       rt_fault_access, (unsigned long long)fa,
                                       (unsigned long long)c->x[0], (unsigned long long)c->x[1],
                                       (unsigned long long)c->x[2], (unsigned long long)c->x[3],
                                       (unsigned long long)c->x[8], (unsigned long long)c->x[19],
                                       (unsigned long long)c->sp);
                                const uint64_t abargs[4] = {c->x[0], c->x[1], c->x[2], c->x[3]};
                                char abd[4][24];
                                for (int i = 0; i < 4; i++) {
                                    if (plat_mem_readable(abargs[i], 8))
                                        snprintf(abd[i], sizeof abd[i], "%#llx",
                                                 (unsigned long long)*(const uint64_t *)(uintptr_t)abargs[i]);
                                    else
                                        snprintf(abd[i], sizeof abd[i], "%s", "X");
                                }
                                uint32_t abres = 0;
                                int abres_ok = plat_mem_readable(c->x[0], 4) &&
                                               plat_mem_read(c->x[0], &abres, 4);
                                uint64_t poolvt = 0, poolslot = 0, pooln = 0;
                                int pool_v_ok = plat_mem_readable(q0, 8);
                                int pool_s_ok = plat_mem_readable(q0 + 0x10, 8);
                                int pool_n_ok = plat_mem_readable(q0 + 0x18, 8);
                                if (pool_v_ok) poolvt = *(const uint64_t *)(uintptr_t)q0;
                                if (pool_s_ok) poolslot = *(const uint64_t *)(uintptr_t)(q0 + 0x10);
                                if (pool_n_ok) pooln = *(const uint64_t *)(uintptr_t)(q0 + 0x18);
                                uint64_t tlsq = 0;
                                uint32_t tlslo = 0;
                                int tls_ok = plat_mem_readable(0x5ded4c048ull, 8);
                                if (tls_ok) {
                                    tlsq = *(const uint64_t *)(uintptr_t)0x5ded4c048ull;
                                    tlslo = (uint32_t)(tlsq >> 32);   // the 0x5ded4c04c word
                                }
                                // bar347 companion probe: the two dir slots the offline capture
                                // photographed (0x7005ce7fe8 -> 0x7005aec32b, 0x7005ce7f78 ->
                                // 0x7005aec3ec) - live-vs-captured drift diagnoses whether the
                                // TlsHeap cache dir was re-seeded by the pump's own retries.
                                uint64_t dir1 = 0, dir2 = 0;
                                int dir1_ok = plat_mem_readable(0x7005ce7fe8ull, 8);
                                int dir2_ok = plat_mem_readable(0x7005ce7f78ull, 8);
                                if (dir1_ok) dir1 = *(const uint64_t *)(uintptr_t)0x7005ce7fe8ull;
                                if (dir2_ok) dir2 = *(const uint64_t *)(uintptr_t)0x7005ce7f78ull;
                                rt_log("rewind: thread %#x bar346 abort args derefed: x0 [%s], x1 [%s], "
                                       "x2 [%s], x3 [%s], result word %s (%#x), pool vtable word %s "
                                       "(%#llx), pool+0x10 slot %s (%#llx), pool+0x18 %s (%#llx), "
                                       "tls heap word %s (%#llx, low %#x)",
                                       t->handle, abd[0], abd[1], abd[2], abd[3],
                                       abres_ok ? "read" : "X", abres_ok ? abres : 0,
                                       pool_v_ok ? "read" : "X", (unsigned long long)poolvt,
                                       pool_s_ok ? "read" : "X", (unsigned long long)poolslot,
                                       pool_n_ok ? "read" : "X", (unsigned long long)pooln,
                                       tls_ok ? "read" : "X", (unsigned long long)tlsq, tlslo);
                                rt_log("rewind: thread %#x bar346 register sweep low: "
                                       "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx "
                                       "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx",
                                       t->handle,
                                       (unsigned long long)c->x[0], (unsigned long long)c->x[1],
                                       (unsigned long long)c->x[2], (unsigned long long)c->x[3],
                                       (unsigned long long)c->x[4], (unsigned long long)c->x[5],
                                       (unsigned long long)c->x[6], (unsigned long long)c->x[7],
                                       (unsigned long long)c->x[8], (unsigned long long)c->x[9],
                                       (unsigned long long)c->x[10], (unsigned long long)c->x[11],
                                       (unsigned long long)c->x[12], (unsigned long long)c->x[13],
                                       (unsigned long long)c->x[14], (unsigned long long)c->x[15]);
                                rt_log("rewind: thread %#x bar346 register sweep high: "
                                       "%#llx %#llx %#llx %#llx %#llx %#llx %#llx %#llx "
                                       "%#llx %#llx %#llx %#llx %#llx %#llx %#llx",
                                       t->handle,
                                       (unsigned long long)c->x[16], (unsigned long long)c->x[17],
                                       (unsigned long long)c->x[18], (unsigned long long)c->x[19],
                                       (unsigned long long)c->x[20], (unsigned long long)c->x[21],
                                       (unsigned long long)c->x[22], (unsigned long long)c->x[23],
                                       (unsigned long long)c->x[24], (unsigned long long)c->x[25],
                                       (unsigned long long)c->x[26], (unsigned long long)c->x[27],
                                       (unsigned long long)c->x[28], (unsigned long long)c->x[29],
                                       (unsigned long long)c->x[30]);
                                rt_log("rewind: thread %#x bar347 dir-slot probe: %#llx %s (%#llx), "
                                       "%#llx %s (%#llx)",
                                       t->handle,
                                       0x7005ce7fe8ull, dir1_ok ? "read" : "X",
                                       (unsigned long long)dir1,
                                       0x7005ce7f78ull, dir2_ok ? "read" : "X",
                                       (unsigned long long)dir2);
                            }
                            // bar351 (the trap-site pair-photograph): bar350-a moved the pop's
                            // destructor into nnmem_nlib_debug_break+0 - the nlib's OWN registered
                            // abort (the free path f_7005321c30 tail-calls the import slot
                            // [0x7005cde000+0xf88], and that slot holds the debug_break entry).
                            // bar351-a's pop lane surfaced the SECOND abort face instead -
                            // nndiag::detail::Abort (sdk+0x16d120, 'guest abort ... called from
                            // nndiagAbort+0x20') - so the gate covers BOTH abort pcs now.
                            // The lift names the failing pair: the cache object (x0 at the trap -
                            // count [x0+0x10], range start [x0+0x18], span pages [x0+0x20],
                            // free-list head [x0+0x28]) against the central dir object (x1 - the
                            // XOR-chain key lives at [x1+0x38]). The abort fires when the pair is
                            // torn - one side from the capture epoch, the other reborn after the
                            // restore. Per word: live value plus the capture verdict (=cap, the
                            // pre-fault world held it; !=cap, the rebirth moved it; uncov, the
                            // capture never covered it) names WHICH side is stale. Pure evidence,
                            // every read plat-guarded; gated to the abort pc so it only fires on
                            // the allocator's own verdict.
                            if (c->pc == 0x7005318020ull || c->pc == 0x700016d120ull) {
                                static const uint64_t offs[2][6] = {
                                    {0x10, 0x18, 0x20, 0x28},
                                    {0x28, 0x30, 0x38, 0x40, 0x48},
                                };
                                static const int nwords[2] = {4, 5};
                                for (int obj = 0; obj < 2; obj++) {
                                    uint64_t base = obj ? c->x[1] : c->x[0];
                                    if (!base || !plat_mem_readable(base, 0x50)) continue;
                                    char line[288];
                                    int o = snprintf(line, sizeof line,
                                                     "rewind: thread %#x bar351 trap-site %s "
                                                     "(%#llx):",
                                                     t->handle, obj ? "central x1" : "cache x0",
                                                     (unsigned long long)base);
                                    for (int i = 0; i < nwords[obj]; i++) {
                                        uint64_t a = base + offs[obj][i];
                                        uint64_t live =
                                            *(const uint64_t *)(uintptr_t)a;
                                        uint8_t capw[8];
                                        int cov = mem_rewind_capture_read(a, capw, 8);
                                        uint64_t capv;
                                        memcpy(&capv, capw, 8);
                                        if (o <= 0 || o >= (int)sizeof line - 72) break;
                                        o += snprintf(line + o, sizeof line - (size_t)o,
                                                      " +%#x %llx", (unsigned)offs[obj][i],
                                                      (unsigned long long)live);
                                        if (!cov) {
                                            o += snprintf(line + o, sizeof line - (size_t)o,
                                                          " uncov");
                                        } else if (capv == live) {
                                            o += snprintf(line + o, sizeof line - (size_t)o,
                                                          " =cap");
                                        } else {
                                            o += snprintf(line + o, sizeof line - (size_t)o,
                                                          " !=cap(%llx)",
                                                          (unsigned long long)capv);
                                        }
                                    }
                                    rt_log("%s", line);
                                }
                            }
                            // bar353 (the rounded half-undo): bar352-a's pair-photograph named
                            // the torn half - the abort fires with the CENTRAL side wholly =cap
                            // and the CACHE side torn: +0x10 (the 16-bit alloc count decremented)
                            // and +0x28 (the free-list head published) drifted from the capture
                            // while +0x18/+0x20 stayed =cap. That is the signature of a free/
                            // alloc HALF done: the fault skip longjmped out of f_7005321c30
                            // BETWEEN the partner stores, so the cache object now advertises a
                            // head the central dir never got and a count the epoch never saw -
                            // and every retry re-aborts on the same invariant. The cure: at the
                            // debug_break trap (the allocator's own verdict; the nndiag face has
                            // no cache object in x0), roll the DRIFTED words back to their
                            // capture-epoch values - the other half of the aborted update
                            // becomes unwritten too, which is the state the captured world was
                            // consistent in. Idempotent by construction (a second pass finds
                            // live == cap and touches nothing), every word capture-covered
                            // before it is written (uncov ground is never touched), plat-guarded.
                            // bar360 (the review): the cap caps the CURE ITSELF (256 APPLIED
                            // repairs, terminal log - not just the 8-line evidence head), the
                            // budget spends on APPLIED cures only (a heal-less visit - live
                            // already == cap - burns nothing), and +0x10 repairs ONLY the
                            // low 16 bits (the photographed drift is the 16-bit alloc count -
                            // a qword-wide stl64 would revert 6 legitimate live bytes with
                            // the poison); +0x28 (free-list head) stays a full qword.
                            if (c->pc == 0x7005318020ull && c->x[0] &&
                                plat_mem_readable(c->x[0], 0x50)) {
                                static const uint64_t coffs[2] = {0x10, 0x28};
                                static uint32_t ncures;
                                uint32_t lastcn = 0;
                                int applied = 0;
                                for (int i = 0; i < 2; i++) {
                                    uint64_t a = c->x[0] + coffs[i];
                                    uint64_t live =
                                        *(const uint64_t *)(uintptr_t)a;
                                    uint8_t capw[8];
                                    if (!mem_rewind_capture_read(a, capw, 8)) continue;
                                    uint64_t capv;
                                    memcpy(&capv, capw, 8);
                                    int half = coffs[i] == 0x10;   // the 16-bit count word
                                    if (half) { live &= 0xffff; capv &= 0xffff; }
                                    if (live == capv) continue;   // heal-less: burns nothing
                                    if (!plat_mem_writable(a, 8)) continue;
                                    uint32_t cn = __atomic_fetch_add(&ncures, 1u,
                                                                     __ATOMIC_RELAXED) + 1;
                                    applied++;
                                    lastcn = cn;
                                    if (cn > 256) {
                                        if (cn == 257)
                                            rt_log("rewind: thread %#x bar353 half-undo hit "
                                                   "its 256-cure cap - further drift logged "
                                                   "no more, repairs stop",
                                                   t->handle);
                                        continue;
                                    }
                                    if (cn < 8)
                                        rt_log("rewind: thread %#x bar353 half-undo: cache "
                                               "%#llx +%#x rolled %#llx back to the capture "
                                               "epoch %#llx",
                                               t->handle, (unsigned long long)c->x[0],
                                               (unsigned)coffs[i], (unsigned long long)live,
                                               (unsigned long long)capv);
                                    if (half) stl16(a, (uint16_t)capv);
                                    else stl64(a, capv);
                                }
                                if (applied && lastcn < 8)
                                    rt_log("rewind: thread %#x bar353 half-undo applied %d "
                                           "word(s) - the aborted free/alloc halves now match "
                                           "the epoch the central side never left (#%u)",
                                           t->handle, applied, lastcn);
                            }
                            // bar347 (the abandoned-cache CS release): bar346's probe named the
                            // poison - the tls heap word 0x5ded4c048 reads the pump thread's OWN
                            // kernel handle at the pop fault (0x1001 in bar344-a): the allocator's
                            // TlsHeapCache took a CS in the pop's request-grant tree, the fault
                            // aborted it mid-critical-section, and every later retry then meets its
                            // own abandoned lock (the self-lock pinning todforms #5/#6). The
                            // offline capture reads 0 at the same word - the lock forms LIVE in
                            // the retry sequence, so releasing it at the fault site frees every
                            // later pop. At most once (the flag), checked at EVERY pop fault (the
                            // capture's 0 says the lock is not there on the first fault), every
                            // read plat-guarded, and a watch-armed page stays writable through
                            // the fault thaw path (the bar344 awareness).
                            if (!cache_cs_cleaned &&
                                plat_mem_readable(0x5ded4c048ull, 8)) {
                                uint64_t cw = *(const uint64_t *)(uintptr_t)0x5ded4c048ull;
                                if ((uint32_t)cw == (uint32_t)t->handle) {
                                    // The review's width cure (bar348-b, defect 1): the owner
                                    // lives in the LOW word; the 0x5ded4c04c neighbour is its
                                    // own word. A nonzero high half is a near-miss - logged
                                    // once, never cleaned (a half-matched word is not the
                                    // self-lock; silently skipping it hid the miss before).
                                    if (cw >> 32) {
                                        cache_cs_cleaned = 1;
                                        rt_log("rewind: thread %#x the pop fault names its own "
                                               "abandoned cache CS - the low word reads %#x (the "
                                               "thread's own handle) but the 0x5ded4c04c neighbour "
                                               "is dirty (%#x) - left as is (near-miss, counted, "
                                               "not cleaned)",
                                               t->handle, (unsigned)cw, (unsigned)(cw >> 32));
                                    } else if (plat_mem_writable(0x5ded4c048ull, 4) ||
                                               mem_watch_armed(0x5ded4c048ull)) {
                                        stl32(0x5ded4c048ull, 0);   // the game's own unlock shape
                                        cache_cs_cleaned = 1;
                                        rt_log("rewind: thread %#x the pop fault names its own "
                                               "abandoned cache CS - the tls heap word reads %#llx "
                                               "(the thread's own handle) - the CS is released "
                                               "(stl32 0); the pop retries un-self-locked",
                                               t->handle, (unsigned long long)cw);
                                    } else {
                                        // The review's once-cure (bar348-b, defect 3): the
                                        // refused shape logs once too, not at every pop fault.
                                        cache_cs_cleaned = 1;
                                        rt_log("rewind: thread %#x the pop fault names its own "
                                               "abandoned cache CS (the tls heap word reads %#llx) "
                                               "but the word is neither writable nor watch-armed - "
                                               "left as is (counted, not cleaned)",
                                               t->handle, (unsigned long long)cw);
                                    }
                                }
                            }
                            // bar338: the pop-fault pulse - both boots photographed the head nulling
                            // riding the pump re-dispatches immediately after this exact event (336a
                            // :2086, 337a :2043/:2097), and the 5-second round-head re-arm always came
                            // too late (337a: 'round 4 begins' one line after the nulling). Re-protect
                            // the env target page NOW so the re-registration stores of the pump's
                            // retries fault and name their writer with the TARGET flag.
                            mem_watch_pulse();
                            // run280: the trap class named - the pop's alloc hit nnmem_nlib_debug_break
                            // (the rt_udf stub of the allocator's debug break, the run-126 class): the
                            // reborn world's heap refused the 0x380-byte grant. run 107 survived 288
                            // allocation-failed aborts across ~150 passes - the condition can clear.
                            // The pop's fault is NO LONGER an instant park (the run162 hardening kept
                            // the park because a faulted pop's sret may hold garbage - but the task is
                            // never read on fault, so the step is never fed garbage): the fault joins
                            // the SAME poison accounting as a step fault (the site cap + the total
                            // churn cap park the main when the pop is truly poison) and the loop
                            // RETRIES the pop. A transient alloc failure clears on a later pass; a
                            // permanently poisoned pop burns the cap and parks - the same bound, the
                            // honest message.
                            if (c->pc != last_fault_pc) {
                                last_fault_pc = c->pc;
                                t->fault_skips = 0;
                            }
                            t->fault_skips++;
                            total_faults++;
                            slices++;
                            rt_log("rewind: thread %#x the pop's fault is counted (skip %d, total %llu) - "
                                   "the pop retries next pass",
                                   t->handle, t->fault_skips, (unsigned long long)total_faults);
                            // bar345 (the task-drop lever): bar344-a's evidence - 300+ faults on the
                            // SAME poisoned pop (the abort route rides the queue's request-grant tree,
                            // f_700165cef0's alloc/ctor chain) - and the caps then parked the ONLY
                            // frame driver: the world died with the pop (todform #5). No task word is
                            // ever materialized on a faulted pop, so there is no queue entry a host
                            // drop could dequeue; the honest drop takes the POISONED POP out of the
                            // loop: the passes continue on the documented fallback scratch, faults
                            // stay counted, the site/total caps still park a truly poisoned loop.
                            pop_faults++;
                            if (pop_faults >= 8 && !pop_dropped) {
                                pop_dropped = 1;
                                rt_log("rewind: thread %#x the pop faulted %d time(s) - the poisoned pop is "
                                       "DROPPED from the loop (the task-drop lever); the passes continue "
                                       "on the fallback scratch",
                                       t->handle, pop_faults);
                            }
                            if (t->fault_skips > 300 || total_faults > 1500) {
                                t->fault_armed = 0;
                                if (rewind_presents_stalled(3000000000ull)) kern_rewind_frame_kick();
                                park_forever(t, "the pop faults too often - the alloc path is poison");
                            }
                            continue;   // the pop retries: no task was read, the step is not fed garbage
                        }
                        if (!faulted) {
                            task = *(const uint64_t *)(uintptr_t)scratch;
                            popped = 1;
                        }
                    }
                    // The review #16 (INFO 5): the catch always `continue`s or parks, so `faulted`
                    // is dead here - the not-runnable park is the out-of-arena task only.
                    if (task && !plat_mem_readable(task, 32)) {
                        t->fault_armed = 0;
                        rt_log("rewind: thread %#x the main-loop task %#llx is outside the arena after "
                               "%llu pass(es) - parking the drained main (the job system is fed)",
                               t->handle, (unsigned long long)task, (unsigned long long)slices);
                        // Lever B at its exact site (the run279 lesson: park_forever is shared with the
                        // born bodies' parks - a body-pump's park carried pump_pending 2 too and the
                        // kick delivered mutexes into a LIVE world, the run-70 interference): the kick
                        // fires ONLY at the main-loop pump's terminal parks, gated on the stall.
                        if (rewind_presents_stalled(3000000000ull)) kern_rewind_frame_kick();
                        park_forever(t, "parked (the nnMain queue is drained or its state is stale)");
                    }
                    if (!task) {
                        t->fault_armed = 0;
                        rt_log("rewind: thread %#x the main-loop queue is drained after %llu pass(es) - "
                               "the job system is fed", t->handle, (unsigned long long)slices);
                        if (rewind_presents_stalled(3000000000ull)) kern_rewind_frame_kick();
                        park_forever(t, "parked (the nnMain queue is drained)");
                    }
                } else {
                    task = (pump_sp - 0x40) & ~7ull;   // the fallback: a scratch the step reads as garbage
                }
                c->pc = pump_pc;
                c->sp = pump_sp;
                c->x[29] = 0;
                c->x[30] = RT_RET_HOST;
                c->x[0] = task;
                rt_fpcr_sync(c);
                if (!setjmp(t->fault_jmp)) rt_dispatch(c);
                else {
                    faulted = 1;
                    // bar352: the pump's own fault catch photographs the faulting
                    // dispatch (guest main 0x51's whole lane was blind through
                    // bar351-a - 308 FATALs, no probe line). The longjmp landing
                    // still holds the fault context in c (the skips' own pc-compare
                    // reads it); the probe is pure evidence, capped per thread.
                    if (t->fault_probe_shots < 12) {
                        t->fault_probe_shots++;
                        kern_fault_probe_photo(t, c);
                    }
                }
                (void)popped;
                slices++;
                if (faulted) {
                    // The cap counts a POISON SITE (the same faulting pc forever), not churn: every
                    // pass here pops a different task - an abort-routed task failure lands at a new
                    // site and resets the count (run 107: 288 allocation-failed aborts across ~150
                    // passes were one site each; the flat 300 cap would have parked the main mid-drain).
                    if (c->pc != last_fault_pc) {
                        last_fault_pc = c->pc;
                        t->fault_skips = 0;
                    }
                    t->fault_skips++;
                    // The alternation backstop (the review's livelock class): the site reset above is
                    // per-site - two poison sites A/B alternating reset each other forever (run 145's
                    // churn). A total that never resets parks the main for good once the churn dwarfs
                    // any real drain.
                    total_faults++;
                }
                rt_log("rewind: thread %#x the main-loop pass %llu %s (task %#llx)", t->handle,
                       (unsigned long long)slices, faulted ? "faulted - the skip redoes it" : "completed",
                       (unsigned long long)task);
                if (!faulted && !__atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED)) {
                    // The pass-0 gate opens: the first completed pass ran the registration chain -
                    // the containers' heads are re-installed, the workers' submissions see real
                    // objects again (the logs176 0x69 class).
                    __atomic_store_n(&rw_pump_pass0, 1, __ATOMIC_RELAXED);
                    lock();
                    for (RtThread *x = g_all; x; x = x->all) plat_cond_broadcast(&x->cv);
                    unlock();
                    rt_log("rewind: the pump's first pass completed - the pass-0 gate opens (%d "
                           "container head(s) re-installed)", 3);
                }
                if (t->fault_skips > 300 || total_faults > 1500) {
                    t->fault_armed = 0;
                    if (rewind_presents_stalled(3000000000ull)) kern_rewind_frame_kick();
                    park_forever(t, total_faults > 1500 && t->fault_skips <= 300
                        ? "the main-loop passes faulted too often in total (the sites alternate - the churn is a livelock)"
                        : "the main-loop pass faults too often - the site is poison");
                }
            }
        }
        rt_log("rewind: thread %#x the captured continuation completed - never re-enters nnMain (a "
               "second boot would run over the restored world)", t->handle);
        t->fault_armed = 0;
        park_forever(t, "parked (never re-enters nnMain)");
    }
    rt_log("rewind: thread %#x pumps its entry %s (the captured continuation completed)", t->handle,
           ldr_describe(fn, d, sizeof d));
    entry_cpu(c, t);
    rt_fpcr_sync(c);
    rt_call(c, fn, t->entry ? 1 : 0, t->arg);   // x30 = RT_RET_HOST inside; the entry's loop lives here
    park_returned(t, "the entry returned");
}

static void park_returned(RtThread *t, const char *what) {
    park_forever(t, what);
}

// The checkpoint pump (the raw resume; the research report's CRIU rule - the raw exact state is the
// ground truth, the shape synthesis is the optimization): a reborn thread whose captured chain the
// pump's decode refused (mid-body captures: the logs170 class - the main 16 frames deep in game
// work, no honest loop-step target). Each pass re-applies the record's CAPTURED CPU - registers
// only - and dispatches at the captured checkpoint pc: the thread runs its REAL continuation (the
// frame work the capture interrupted) until it blocks at a safe point, faults, or returns to the
// host. The stack bytes ride the memory restore (the span is live); the record's stack-span
// re-apply must NEVER run here - the pump's own C frame lives in that span (run 130's lesson: the
// span memcpy overwrote the dispatching loop's frame and the process died silently). The fault
// caps bound a poison checkpoint; the knob TOTK_REWIND_RAW_RESUME turns the path off.
static int raw_resume_on(void) {
    if (rw_raw_resume < 0) {
        int v = rt_knob("REWIND_RAW_RESUME", "1");
        rw_raw_resume = RT_KNOB_ON(v);
        rt_log("rewind: the raw resume (the checkpoint pump) reads %d", rw_raw_resume);
    }
    return rw_raw_resume;
}
// Run 319/320: every pump pass faulted before completing, and a live walker thread (0x5c, the
// +0x88 read in f_70013040e8) died on a NULL head - first read as the zeroing feeding the pop's
// registration chain a NULL. Run 321 sharpened it: bar321a ran the zeroing off and the pass
// faults stayed, BUT the ctor's 0x8000 class disappeared with it (f_7000cb29dc reads slot
// 0x46d3910's very head - *(x22) feeds f_7000b44204 the NULL), so the zeroing IS one fault
// source - just not barrier 4's root: without it the passes fault elsewhere (0x9737531, the
// list walk) and the walker still dies. The zeroing remains the run-166 cure for the pop's
// first registration DESTROYING the captured occupant (its dtor walked captured state and
// aborted), and the knob stays a diagnostic toggle.
static int head_zero_on(void) {
    if (rw_head_zero < 0) {
        int v = rt_knob("REWIND_HEAD_ZERO", "1");
        rw_head_zero = RT_KNOB_ON(v);
        rt_log("rewind: the loop-container head zeroing (the run-166 cure) reads %d", rw_head_zero);
    }
    return rw_head_zero;
}
static void checkpoint_pump(RtThread *t, Cpu *c) {
    const Cpu *rec = rewind_record_cpu(t->rw_rec);
    char d[128];
    if (!rec) park_forever(t, "parked (the raw resume has no record Cpu)");
    // A HOST-call checkpoint (the capture parked the thread inside a host override; run 212's
    // 'host memcpy') cannot be raw-resumed: the host fn re-runs, but the LIFTED CALLER's continuation
    // lives in the caller's own C frame - inline code after rt_dispatch this loop does not own, and
    // hopping the x30 chain re-runs each caller function from its start with the wrong per-frame
    // state (64 restarts of divergent state in run 213). Only a LIFTED checkpoint (the record pc
    // inside a loaded module) has its full state in the Cpu - the runs 153/154 proven shape.
    // F4 (the review): the filter is the TEXT range, not the whole image (a data pc passes the
    // size test and dies in dispatch_fail).
    int lifted = 0;
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (rec->pc - m->base < m->text_end) { lifted = 1; break; }
    }
    // F2 (the review): without TOTK_REWIND_FAULT_CONTINUE a fault in the raw-resumed code goes to
    // the crash handler (plat_exit) - the caps never run and the old behavior (park, no dispatch)
    // was strictly safer. The raw resume ships only under fault-continue (the Deck env has it).
    if (!rewind_fault_skip_active()) {
        rt_log("rewind: thread %#x the raw resume needs TOTK_REWIND_FAULT_CONTINUE (a fault here "
               "would exit the process) - the thread parks as before",
               t->handle);
        t->fault_armed = 0;
        park_forever(t, "parked (the raw resume is off without fault-continue)");
    }
    if (!lifted) {
        rt_log("rewind: thread %#x the raw resume refuses a host-call checkpoint (%s) - the lifted "
               "caller's continuation is not in the Cpu; the thread parks (the loop pump is the "
               "honest driver for shapes it can decode)",
               t->handle, ldr_describe(rec->pc, d, sizeof d));
        t->fault_armed = 0;
        park_forever(t, "parked (the checkpoint is a host call - not raw-resumable)");
    }
    rt_log("rewind: thread %#x the raw resume begins at the checkpoint %s (sp %#llx, x30 %s) - the "
           "captured state is the ground truth, no shape synthesis",
           t->handle, ldr_describe(rec->pc, d, sizeof d), (unsigned long long)rec->sp,
           ldr_describe(rec->x[30], d + 64, sizeof d - 64));
    uint64_t passes = 0, last_fault_pc = 0, total_faults = 0;
    for (;;) {
        memcpy(c, rec, sizeof(Cpu));   // the captured register state; tpidrro/thread re-pointed below
        c->thread = t;
        c->tpidrro = (uint64_t)(uintptr_t)t->tlr;
        rt_fpcr_sync(c);
        t->fault_armed = 1;
        int faulted = 0;
        if (!setjmp(t->fault_jmp)) rt_dispatch(c);
        else faulted = 1;
        if (!faulted) {
            // The review of the checkpoint pump (F1): the honest raw resume is ONE dispatched call,
            // then park. The lift's continuation after rt_dispatch lives in the caller's own C frame
            // (inline code this loop does not own); hopping x30 was a dead store (the loop-top
            // memcpy re-applies the captured pc) and a live store would dispatch a mid-function
            // return site - dispatch_fail kills the run. The captured call ran: if it blocked, the
            // thread genuinely resumed (the real win); its return ends this loop.
            t->fault_armed = 0;
            rt_log("rewind: thread %#x the raw resume's captured call returned cleanly after %llu "
                   "pass(es) - the continuation is the caller's frame, which no pump can own; the "
                   "thread parks (the pump's decode is the honest driver for shapes it decodes)",
                   t->handle, (unsigned long long)passes);
            park_forever(t, "parked (the raw resume's captured call completed)");
        }
        passes++;
        // The same poison-site cap discipline as the main-loop pump (run 107/145): a site that
        // faults forever parks; alternating sites are bounded by the total.
        if (c->pc != last_fault_pc) {
            last_fault_pc = c->pc;
            t->fault_skips = 0;
        }
        t->fault_skips++;
        total_faults++;
        rt_log("rewind: thread %#x the raw resume pass %llu faulted at %s - the checkpoint re-applies",
               t->handle, (unsigned long long)passes, ldr_describe(c->pc, d, sizeof d));
        if (t->fault_skips > 300 || total_faults > 1500) {
            t->fault_armed = 0;
            park_forever(t, total_faults > 1500 && t->fault_skips <= 300
                ? "the raw resume faulted too often in total (the sites alternate - the churn is a livelock)"
                : "the raw resume's checkpoint faults too often - the site is poison");
        }
    }
}

// The born thread's body: park at birth (no core, no guest execution - thread_main's entry call would clobber
// the Cpu the replay is about to load), then dispatch the Cpu the replay left in t->cur. The exit longjmp
// still ends the thread like any other.
static void thread_finish(RtThread *t);
static PlatIntr *ap_open_self(void);
static RtThread *thr_new(int prio, int core, uint64_t mask);
static void thr_link(RtThread *t);   // holding G
static void rebirth_main(void *p) {
    RtThread *t = p;
    tcur = t;
    t->tid = plat_thread_id();
    PlatIntr *self = ap_open_self();
    lock();
    t->hthr = self;
    while (!t->started) plat_cond_wait(&t->cv, &G);
    t->parked = 1;
    while ((__atomic_load_n(&rw_phase, __ATOMIC_RELAXED) & 1) ||
           __atomic_load_n(&t->rw_hold, __ATOMIC_RELAXED))
        plat_cond_wait(&t->cv, &G);
    t->parked = 0;
    unlock();
    Cpu *c = t->cur;
    rt_fpcr_sync(c);
    // Runs 159/162: the capture SHAPE picks the main's continuation. A present-boundary capture's
    // captured pc is guest code (mid-dispatch: capture2's main+0x92dd14) - the captured call tree IS
    // the frame tail; dispatch it (runs 153/154's fix). A mid-wait capture's captured pc is an
    // sdk/trampoline address (rewind2/3: 0x70200021d0 = the WaitConditionVariable svc entry) - the
    // captured continuation re-issues the wait and the frame loop needs a DRIVER: the main-loop pump
    // (runs 92-112's decoded nnMain loop: pop, run the step, repeat) - its walk decodes this shape's
    // 19-frame captured chain, and the walk's raw-lr diagnostic names any failure before the park.
    // A Play-capture keeps rw_main_loop_pump (the storm rerun's shape, proven runs 92-112).
    if (t->is_main && t->rw_rec) {
        uint64_t pc0 = c->pc;
        // The host-fn svc trampolines, plus the review's F3 rider: a BORN main captured at an sdk
        // host call (0x7005000000.. = SignalLightEvent/the host memcpy class) wedges the same way -
        // its re-run call tree only re-issues waits; the pump is the driver here too.
        int mid_wait = (pc0 >= 0x7020000000ull && pc0 < 0x7020010000ull) ||
                       (pc0 >= 0x7005000000ull && pc0 < 0x7005da8000ull);
        if (rw_main_loop_pump || mid_wait) {
            // Runs 92/95: the main's captured continuation is NOT a scheduler boundary - it re-enters the
            // captured call tree (a LeaveEv/condvar tangle it never leaves: no fault, no completion, no
            // pump, and the job system starves). The pump is the main's defined continuation: skip the
            // captured dispatch entirely. rw_redo(t) inside pump_or_park re-applies the checkpoint first.
            if (!rw_main_loop_pump)
                rt_log("rewind: replay: the main was captured mid-wait (pc %#llx, an sdk svc entry) - "
                       "the frame loop pumps instead of re-issuing the wait", (unsigned long long)pc0);
            t->fault_armed = 1;
            pump_or_park(t, c);
        }
    }
    if (!setjmp(t->exit_jmp)) {
        // The rerun's fault skip (TOTK_REWIND_FAULT_CONTINUE): a guest fault in a reborn thread abandons the
        // faulting dispatch with a fabricated call-returned-0 state and re-dispatches here, bounded by the
        // skip cap so a poison site cannot spin. A fault while the thread was mid-fiber cannot re-dispatch
        // coherently (the fiber's host frame is gone, its saved state machinery bypassed) - that thread parks.
        t->fault_armed = 1;
        if (!setjmp(t->fault_jmp)) {
            rt_dispatch(c);
            pump_or_park(t, c);
        }
        // The FLAT cap stays (run 182/183's lesson): the pump-loop's site reset exists because the
        // pump's passes pop a DIFFERENT task each pass - one site each, resetting forever (run 107).
        // The rebirth skip loop's churn is different: alternating poison sites there multiplied the
        // fault storm 4x (19 FATALs vs the flat cap's 5) and starved the world's real progress -
        // the flat cap parks churners early, and a parked reborn thread presents as exited. Keep
        // the 300 total as a second backstop only.
        for (;;) {
            t->fault_skips++;
            if (t->fault_skips > 8)
                park_returned(t, "hit the fault-skip cap - the site is poison, the thread leaves the "
                                "world (its gap is named above)");
            if (t->fault_skips > 300)
                park_returned(t, "hit the fault-skip total (the sites alternate - the churn is a livelock)");
            if (t->cur != t->cpu) {
                rt_log("rewind: fault skip: thread %#x was mid-fiber - parked", t->handle);
                park_returned(t, "was mid-fiber");
            }
            rt_fpcr_sync(c);
            if (!setjmp(t->fault_jmp)) {
                rt_dispatch(c);
                pump_or_park(t, c);
            }
        }
    }
    thread_finish(tcur);
}

// A reborn thread with no local counterpart. prio/core/mask/stack come from the record (the CreateThread
// shape: the stack top is the guest's own allocation, restored by the snapshot). Returns the thread object,
// linked and started - rebirth_main parks it before the first guest instruction.
void *kern_rewind_birth(int64_t prio, int64_t core, uint64_t mask, uint64_t stack_top, int is_main,
                        uint64_t *id_out) {
    if (core < 0 || core >= NCORE) core = -1;
    if (!(mask & ((1u << NCORE) - 1))) mask = (1u << NCORE) - 1;
    RtThread *t = thr_new((int)prio, core >= 0 ? (int)core : MAIN_CORE, mask);
    if (!t) return NULL;
    t->is_main = is_main;
    t->stack_top = stack_top & ~15ull;
    if (!plat_thread_spawn(rebirth_main, t, "rebirth", HOST_STACK)) {
        rt_log("rewind: rebirth: the host thread did not start");
        mem_kernel_free(t->tlr, TLR_SIZE + THREAD_OBJ_SIZE);
        mem_kernel_free(t->tls, TLS_SIZE);
        plat_aligned_free(t->cpu);
        free(t);
        return NULL;
    }
    lock();
    thr_link(t);
    t->started = 1;
    if (id_out) *id_out = t->id;
    plat_cond_signal(&t->cv);
    unlock();
    return t;
}

// The birth gate: every listed thread must be parked. Blocked does not count - a born thread that has not
// reached its park still owns its Cpu, and the replay must not write into it. 1 settled, 0 timed out.
int kern_rewind_poll_parked(void **roster, const uint64_t *ids, int n, uint32_t ms) {
    uint64_t end = plat_now_ms() + ms;
    for (;;) {
        int settled = 1;
        lock();
        for (int i = 0; i < n && settled; i++) {
            RtThread *t = roster[i];
            if (!rw_member(t) || t->id != ids[i] || t->exited || t->parked) continue;
            settled = 0;
        }
        unlock();
        if (settled) return 1;
        if (plat_now_ms() >= end) return 0;
        plat_sleep_ms(1);
    }
}

// The rerun's fault skip bookkeeping: remember the record a thread was reborn from (the fault redo's
// source).
void kern_rewind_note_record(void *p, void *rec) {
    RtThread *t = p;
    if (t) t->rw_rec = rec;
}

// The member's scheduling shape (P0's load-time determinism assert): a capture's record must describe the
// same boot the local one produced - a prio/core/mask drift means the two boots created threads in a
// different order or policy, and the id match is then not an identity.
void kern_rewind_shape(void *p, int64_t *prio, int64_t *core, uint64_t *mask) {
    RtThread *t = p;
    if (!t) return;
    lock();
    if (rw_member(t)) {
        if (prio) *prio = t->prio;
        if (core) *core = t->core;
        if (mask) *mask = t->mask;
    }
    unlock();
}

// P1 (C): the member's kernel handle (h_new(O_THREAD, t) at birth) - the match-time handle assert's
// accessor. 0 = not a member of this boot's kernel (the caller skips the check).
uint32_t kern_rewind_handle(void *p) {
    RtThread *t = p;
    if (!t) return 0;
    lock();
    uint32_t h = rw_member(t) ? t->handle : 0;
    unlock();
    return h;
}

// C2 (bar362): the identity conform. The reborn boot hands handle-table slots out in ITS creation
// order, so a restored lock word's owner token (the raw captured handle of the thread that took the
// mutex) faces a ghost or the wrong thread - the wait resolution and the release path then lean on
// heuristics forever (the aged-release lungs this kernel grew). Conforming moves the thread's table
// slot to its record's captured handle so every captured token resolves to its thread again - and
// kern_rewind_restore_kernel's event/session synthesis finds the captured slots free instead of
// squatted by an unrelated local thread (a lost event was silently 'named' before). A wanted slot
// held by another member is EVACUATED to a free slot (that member's own record conforms it in turn;
// swap cycles break on the free slots, and the world is parked through the replay, so an interim
// handle resolves nothing mid-flight). A slot held by a non-thread object is a REFUSAL, not a
// repair - the name beats the silent repoint. Returns the conformed handle, 0 on refusal.
uint32_t kern_rewind_conform_handle(void *p, uint64_t want) {
    RtThread *t = p;
    if (!t || want < 0x1000 || want >= 0x1000 + (uint64_t)MAX_H) return 0;
    unsigned wi = (unsigned)(want - 0x1000);
    lock();
    uint32_t h = 0;
    do {
        if (!rw_member(t)) break;                        // refusal: not this boot's thread object
        if (t->handle == (uint32_t)want) { h = t->handle; break; }
        if (g_h[wi].type != O_FREE && !(g_h[wi].type == O_THREAD && g_h[wi].obj == t)) {
            if (g_h[wi].type != O_THREAD) {
                rt_log("kernel: conform: %#x cannot take the captured slot %#llx - an object of "
                       "type %d squats it (a divergent boot; the owner tokens through this handle "
                       "stay ghosts)",
                       t->handle, (unsigned long long)want, g_h[wi].type);
                break;                                   // refusal: refuse, don't repair
            }
            RtThread *occ = g_h[wi].obj;
            int to = 0;
            for (int i = 1; i < MAX_H; i++)
                if (!g_h[i].type) { to = i; break; }
            if (!occ || !to) {
                rt_log("kernel: conform: %#x cannot take the captured slot %#llx (holder %#x, no "
                       "free slot to evacuate to)",
                       t->handle, (unsigned long long)want, occ ? occ->handle : 0);
                break;
            }
            uint32_t from = occ->handle;
            g_h[to].type = O_THREAD;
            g_h[to].obj = occ;
            occ->handle = 0x1000 + (unsigned)to;
            g_h[wi].type = O_FREE;
            g_h[wi].obj = NULL;
            rt_log("kernel: conform: the captured slot %#llx held local thread %#x - it moved to "
                   "interim %#x (its own record conforms it in turn)",
                   (unsigned long long)want, from, occ->handle);
        }
        unsigned old = (unsigned)(t->handle - 0x1000u);
        uint32_t from = t->handle;
        if (old < MAX_H && g_h[old].obj == t && g_h[old].type == O_THREAD) {
            g_h[old].type = O_FREE;                      // the slot this boot's order gave out
            g_h[old].obj = NULL;
        }
        g_h[wi].type = O_THREAD;
        g_h[wi].obj = t;
        t->handle = (uint32_t)want;
        h = t->handle;
        rt_log("kernel: conform: the thread conformed %#x -> %#llx (its record's captured handle)",
               from, (unsigned long long)want);
    } while (0);
    unlock();
    return h;
}

// The parked world's stability digest (P0's snapshot-time probe): folds every live thread's identity and
// checkpoint context into one value. The arm computes it before and after the memory snapshot - a parked
// world must not move; a change names the race that would otherwise silently tear the capture.
uint64_t kern_rewind_stability_digest(void) {
    uint64_t h = 0x9e3779b97f4a7c15ull;
    lock();
    for (RtThread *t = g_all; t; t = t->all) {
        if (!t->started || t->exited) continue;
        uint64_t v[5] = {t->id, (uint64_t)t->prio, (uint64_t)t->parked,
                         t->cur ? t->cur->pc : 0, t->cur ? t->cur->sp : 0};
        for (int i = 0; i < 5; i++) h = (h ^ v[i]) * 0x100000001b3ull;
        h = (h << 31) | (h >> 33);
    }
    unlock();
    return h;
}

// The digest's inputs, one row of 5 words per live thread - the rewind reads the table before and after
// the snapshot to name the thread that moved.
int kern_rewind_stability_table(uint64_t *out, int max) {
    int n = 0;
    lock();
    for (RtThread *t = g_all; t && n < max; t = t->all) {
        if (!t->started || t->exited) continue;
        out[n * 5 + 0] = t->id;
        out[n * 5 + 1] = (uint64_t)t->prio;
        out[n * 5 + 2] = (uint64_t)t->parked;
        out[n * 5 + 3] = t->cur ? t->cur->pc : 0;
        out[n * 5 + 4] = t->cur ? t->cur->sp : 0;
        n++;
    }
    unlock();
    return n;
}

// The live thread's kernel id (0 when t is not a live thread). The Break dump compares it with the
// rebirth record's captured id: the SDK mutex assert checks owner ids, and a captured id would mismatch.
uint64_t kern_rewind_thread_id(const void *t) {
    if (!t) return 0;
    lock();
    uint64_t id = 0;
    for (RtThread *p = g_all; p; p = p->all)
        if ((const void *)p == t) {
            id = p->id;
            break;
        }
    unlock();
    return id;
}

// The recycled-event sanitize: a reborn context captured at the SignalLightEvent entry (pc
// 0x70053726f0) is about to signal an event whose state word the world has since recycled (run 32:
// the parent 0x61895d000 was streaming payload on the Deck already - the whole page is high-entropy,
// so the Deck's own next step was the same Break). The sdk's signal path reads [ev+4] and Breaks
// through the unimplemented-stub slot [0x7005cd5400] (= UnexpectedDefaultImpl itself) unless the
// state is 0/1/2; clamping an illegal state to 0 sends the dead signal through the clean CAS path.
// Reads only pc/x0 and edits guest memory - safe to call on any Cpu about to take effect.
void kern_rewind_sanitize_cpu(const Cpu *c) {
    if (!c || c->pc != 0x70053726f0ull) return;
    uint64_t ev = c->x[0];
    if (!ev || !plat_mem_readable(ev + 4, 4)) return;
    uint32_t v = *(const uint32_t *)(uintptr_t)(ev + 4);
    if (v <= 2) return;
    *(uint32_t *)(uintptr_t)(ev + 4) = 0;
    rt_log("rewind: sanitize: the signaled event %#llx state held %#x (recycled) - clamped to 0",
           (unsigned long long)ev, v);
}

// The reborn Cpu over the thread's live context. The thread is parked or blocked (the caller's gate), so the
// context is stable and it resumes the loaded state on the release. stack_top comes from the record: the
// captured stack addresses are the restored world's, and the local boot's allocation for this thread may
// sit elsewhere (the boots diverge in stack placement for the later threads).
static int cv_checkpoint(const Cpu *c) {
    return c->x[30] == 0x700537fa4cull || c->x[30] == 0x700537fb00ull;
}

// A worker can be parked at an indirect call in the capture but asleep in
// a condition wait locally. Only dispatch verified target/return pairs.
static int dispatch_checkpoint(const Cpu *c) {
    return c->pc == 0x70055ade00ull && c->x[30] == 0x7000d31b74ull; // strcmp
}

void kern_rewind_write_cpu(void *p, const Cpu *c, uint64_t stack_top) {
    RtThread *t = p;
    if (!t || !c) return;
    kern_rewind_sanitize_cpu(c);
    lock();
    if (rw_member(t) && t->cur) {
        if (rt_knob("REWIND_STACK_TRACE", "0")) {
            rt_log("rewind: stack apply id %#llx local sp %#llx top %#llx -> saved sp %#llx top %#llx",
                   (unsigned long long)t->id, (unsigned long long)t->cur->sp,
                   (unsigned long long)t->stack_top, (unsigned long long)c->sp,
                   (unsigned long long)stack_top);
            t->rw_applied_sp = c->sp;
        }
        t->cv_pending = t->cv_ready && t->cur == t->cpu && !t->fiber &&
                        (t->wkind == W_CONDVAR || t->cv_returning) &&
                        (cv_checkpoint(c) || dispatch_checkpoint(c));
        t->cv_dispatch_call = t->cv_pending && dispatch_checkpoint(c);
        *t->cur = *c;
        if (stack_top) t->stack_top = stack_top & ~15ull;
    }
    unlock();
}

// The rerun's fault skip: the crash handler has printed the report; a fault-continue run abandons the
// faulting dispatch and longjmps to the thread's guarded dispatch. The re-dispatch state comes from the
// redo hook when the thread has a rebirth record (the captured continuation restarts from its checkpoint -
// a return-site pc is never dispatchable, dispatch is function-granular), else from the fabricated
// call-returned-0 state (pc = x30 - at a return site x30 is scratch - and x0 = 0; a non-function pc dies
// cleanly at dispatch_fail). Returns 0 when this thread has no guarded region (the caller keeps the
// FATAL); never returns on success.
void kern_rewind_redo_hook(int (*fn)(void *t)) { rw_redo = fn; }
void kern_rewind_main_loop_pump(int on) { rw_main_loop_pump = on; }

// The nested-dispatch fault guard (run 79): the replay tail's Play dispatch runs the captured animation
// over the restored world - the same stale-event state the Deck's own rerun died on - but OUTSIDE the
// reborn loop, so a fault there was unarmed and killed the whole run. The caller arms, dispatches, and
// disarms; a fault in between lands in kern_rewind_fault_recover's longjmp back here (arm returned 0),
// the redo having re-applied the thread's record.
int kern_rewind_guard_arm(void) {
    RtThread *t = tcur;
    if (!t || !rewind_fault_skip_active()) return 1;   // no fault-continue: no guard - the caller dispatches bare
    t->fault_armed = 1;
    return !setjmp(t->fault_jmp);
}
void kern_rewind_guard_disarm(void) {
    RtThread *t = tcur;
    if (t) t->fault_armed = 0;
}
int kern_rewind_fault_recover(Cpu *c) {
    RtThread *t = tcur;
    // Run 134: the G-release must run even when this thread has no fault guard - an unarmed fault
    // inside a kernel critical section strands the kernel lock the same way (the runs 95-101 wedge:
    // the heartbeat's probe blocked behind the same lock and every kernel user starved; run 134's
    // strand wedged G for 82+ rounds and hung the first crasher's redo). Release the faulting
    // thread's own holding before anything else runs (the redo's write_cpu takes the lock).
    if (t) {
        uintptr_t me = (uintptr_t)t, o = __atomic_load_n(&g_G_owner, __ATOMIC_RELAXED);
        if (o == me) {
            __atomic_store_n(&g_G_owner, 0, __ATOMIC_RELAXED);
            plat_mutex_unlock(&G);
            rt_log("rewind: fault skip: the kernel lock was held by the faulting thread - released");
        }
    }
    if (!t || !c || !t->fault_armed) return 0;
    // bar348 (the frame-driver fault probe): bar347-a moved the real front - guest main
    // 0x51 got past its old step-machinery address wait and now fault-LOOPS at
    // main+0x165e858 reading 0x42 (a null-base + 0x42 deref, 301 of the run's 308
    // FATALs; the guest frames walk main+0x165cc54 -> 0x165d004 -> sdk+0x569d24 ->
    // sdk+0x5b143c). The pop-alloc probe (bar346) named the pop's poison the same
    // way; this is that recipe applied to the NEW front - pure evidence, no behavior
    // change, every deref plat-guarded. The first photographs are the ones that
    // name the null container the +0x42 deref wanted. The sweeps, x0..x7 derefs,
    // sp, and the last-wait address (waddr - 0x51's park line still asks which
    // event word the frame driver's tree was waiting on) together say which
    // pointer should have been alive.
    if (t->fault_probe_shots < 12) {
        t->fault_probe_shots++;
        kern_fault_probe_photo(t, c);
    }
    // Run 139: a fault inside a guest critical section abandons the dispatch WITH the light lock
    // held - the claim site (f_70020ea138) keeps the lock-qword pointer in the callee-saved x22,
    // so it still points there wherever the fault lands. The re-dispatch then re-claims from a
    // held lock: the claim loop 'while (ldx64(x22) != 0)' waits against the thread's own token
    // until the heartbeat's aged release frees it - release/claim/re-claim forever (run 139).
    // Release here, the game's own way (its release zeroes the whole qword at x22). The held
    // shape is a NONZERO claim qword (the claimer's own GetCurrentThread() token); run 144's
    // layout read overturned the 0x101 check (that value is the event's initialized marker at
    // p+0 = x22+12, never the claim qword - this block never fired because of it). Run 145's
    // 25 abandon releases named the LOOSENESS: x22 at unrelated fault sites holds foreign
    // pointers and uninitialized fill (0x62e227690-class, 0x...aaaaaaaa), and the rule zeroed
    // NON-light-event qwords. The LIGHT-EVENT SIGNATURE gates it: the qword is released only
    // when the sibling event reads the shape WaitLightEvent leaves it in while a claim loop
    // waits - the state byte at q+8 == 1 (initialized) and the counter at q+12 in {1, 2}
    // (claimed or signaled; a claim loop's wait parks only on 1, and a signaled event the
    // waiter has not yet consumed reads 2). Anything else is left alone, no line (a plain
    // qword is not ours).
    if (c->x[22] >= 12 && plat_mem_readable(c->x[22], 8)) {
        uint64_t q = 0;
        plat_mem_read(c->x[22], &q, 8);
        uint8_t state = 0;
        uint32_t counter = 0;
        if (q && plat_mem_readable(c->x[22] + 8, 1) && plat_mem_readable(c->x[22] + 12, 4) &&
            plat_mem_read(c->x[22] + 8, &state, 1) && state == 1 &&
            plat_mem_read(c->x[22] + 12, &counter, 4) && (counter == 1 || counter == 2) &&
            plat_mem_writable(c->x[22], 8)) {
            stl64(c->x[22], 0);
            rt_log("rewind: fault skip: thread %#x abandons its light lock %#llx (reads %#llx) - "
                   "the qword is released (the game's own release shape)",
                   t->handle, (unsigned long long)c->x[22], (unsigned long long)q);
        }
    }
    // Run 140: the x22 read above never fired - the abandons happen deeper in the continuation,
    // past the claim site, where x22 no longer holds the lock pointer. The thread's OWN wait state
    // names the lock instead: its last wait was the claim loop's wait on the event word, so the
    // claim qword sits at waddr-12 (the event p = waddr-4, x22 = p-8; run 144's layout). Release
    // it the same way when the LIGHT-EVENT SIGNATURE holds (the state byte at p+0 = waddr-4 == 1
    // and the counter at waddr in {1, 2}) - the run-145 loose rule zeroed uninitialized fill
    // (0x...aaaaaaaa) and foreign pointers here too. A stale waddr from an unrelated earlier wait
    // fails the signature - a no-op.
    if (t->waddr >= 12 && plat_mem_readable(t->waddr - 12, 8)) {
        uint64_t q = 0;
        plat_mem_read(t->waddr - 12, &q, 8);
        uint8_t state = 0;
        uint32_t counter = 0;
        if (q && plat_mem_readable(t->waddr - 4, 1) && plat_mem_readable(t->waddr, 4) &&
            plat_mem_read(t->waddr - 4, &state, 1) && state == 1 &&
            plat_mem_read(t->waddr, &counter, 4) && (counter == 1 || counter == 2) &&
            plat_mem_writable(t->waddr - 12, 8)) {
            stl64(t->waddr - 12, 0);
            rt_log("rewind: fault skip: thread %#x abandons the light lock %#llx its own wait names "
                   "(reads %#llx) - the qword is released (the game's own release shape)",
                   t->handle, (unsigned long long)(t->waddr - 12), (unsigned long long)q);
        }
    }
    // Run 130: a live pump loop (the main-loop pump or a body pump - both hold rw_pump_pending 2 for
    // their remaining life) is its own redo: every pass re-dispatches with a fresh pc/sp. The record
    // re-apply's stack-span memcpy would overwrite the pump's own C frame - the locals the loop
    // dispatches from and the stack the longjmp returns through: run 129 drifted (one pass logged,
    // then silence), run 130 died on the next dispatch with a silent segfault. Skip the re-apply; the
    // pump's own setjmp catches the longjmp and the loop continues.
    if (__atomic_load_n(&t->rw_pump_pending, __ATOMIC_RELAXED) == 2) {
        rt_log("rewind: fault skip: thread %#x abandons the faulting dispatch - the pump re-dispatches "
               "(the record re-apply would overwrite the live pump)",
               t->handle);
        // bar338: the pop-fault pulse, second site - the pumped body's own fault skips ride the same
        // re-dispatch cycle the nuller hides in (the 336a/337a blast-radius photograph); re-protect the
        // env target page so the retry's re-registration stores fault and name their writer.
        mem_watch_pulse();
    } else if (rw_redo && t->rw_rec) {
        // Run 134: named BEFORE the redo runs - the redo takes the kernel lock (write_cpu), and a
        // wedged lock hung the skip silently (run 134: no fault-skip line at all).
        rt_log("rewind: fault skip: thread %#x redoes its captured continuation (skip %d) - the redo "
               "re-applies the record",
               t->handle, t->fault_skips + 1);
        if (!rw_redo(t)) {
            char d[128];
            rt_log("rewind: fault skip: thread %#x the redo failed - abandons the faulting dispatch - "
                   "pc <- x30 %s, x0 <- 0",
                   t->handle, ldr_describe(c->x[30], d, sizeof d));
            if (!c->x[30]) goto pc0_park;   // F4 (the review): the redo-failed abandon loops into
                                            // 0 exactly like the no-redo one
            c->pc = c->x[30];
            c->x[0] = 0;
        }
    } else {
        char d[128];
        rt_log("rewind: fault skip: thread %#x abandons the faulting dispatch - pc <- x30 %s, x0 <- 0",
               t->handle, ldr_describe(c->x[30], d, sizeof d));
        if (!c->x[30]) {
pc0_park:
            // The abandon target is 0: dispatching there faults again into this handler forever
            // (run240's 0x1031: 9 identical skips, then the cap). The thread leaves the world -
            // its continuations cannot continue, and the fault-skip cap's poison verdict was
            // meant for exactly this outcome. park_forever takes G internally; the fault_recover
            // head already released the faulting thread's own holds, so the lock is FREE here -
            // no unlock() (F3: the old call cleared a foreign holder's bit - the two-holders
            // hazard).
            rt_log("rewind: fault skip: thread %#x's abandon target is 0 - the thread leaves the "
                   "world here instead of faulting into it (the pc=0 loop)",
                   t->handle);
            t->fault_armed = 0;
            park_forever(t, "parked (its abandon target is 0 - the captured continuation cannot continue)");
            return 1;   // park_forever never returns; the 1 satisfies the caller's formality
        }
        c->pc = c->x[30];
        c->x[0] = 0;
    }
    longjmp(t->fault_jmp, 1);
}

// The capture's TLR block content at the capture's kernel-region address (the caller commits the pages): the
// restored world references the thread object there, so a born thread's guest-visible block must sit at the
// captured address, not at the allocator's next free one. Returns the address, 0 on a bad call.
uint64_t kern_rewind_place_tlr(void *p, uint64_t addr, const void *buf, uint64_t bytes) {
    RtThread *t = p;
    if (!t || !addr || !buf || !bytes || bytes > TLR_SIZE + THREAD_OBJ_SIZE) return 0;
    memcpy((void *)(uintptr_t)addr, buf, bytes);
    lock();
    t->tlr = (uint8_t *)(uintptr_t)addr;
    unlock();
    return addr;
}


// ---- v27n.3 capture: the arm-time thread records for the local replay's thread rebirth. The memory
// snapshot covers the moved stacks (their bytes ride the stack maps) but not the main stack region, and
// the kernel region holds the TLS and TLR blocks; a reborn thread needs all three plus its checkpoint
// context. Recorded at the arm's phase-1 park (every roster member parked or blocked - the contexts are
// stable), written to threads.bin by rewind.c. A two-pass API: buf NULL queries the size.
// v27n.3 (rewind.c's local rebirth): write a captured TLR block over the calling thread's own and return
// the block's address (the reborn Cpu's tpidrro). 0 on a bad thread or size.
uint64_t kern_rewind_write_tlr(void *t, const void *buf, uint64_t bytes) {
    RtThread *th = t;
    if (!th || !th->tlr || !bytes || bytes > TLR_SIZE + THREAD_OBJ_SIZE) return 0;
    memcpy(th->tlr, buf, bytes);
    return (uint64_t)(uintptr_t)th->tlr;
}

// The member's full committed stack [base, stack_top): the snapshot excludes the whole stack region, so
// everything the continuation can touch on its own stack - the live frames AND the fiber control blocks
// below sp - must ride the record. The walk down from sp stops at the mapping's first uncommitted page;
// stack pointers outside the stack region (a fiber on a guest-provided heap stack) keep the old live-window
// span, capped, since the heap rides the snapshot's runs anyway.
static uint64_t rw_stack_span(const RtThread *t, uint64_t *base_out) {
    const Cpu *cu = t->cur;
    if (!cu || !(t->stack_top > cu->sp)) return 0;
    uint64_t top = t->stack_top, sp = cu->sp & ~0xFFFull;
    const RtGuestLayout *L = mem_layout();
    if (sp < L->stack.base || sp >= L->stack.base + L->stack.size) {
        if (base_out) *base_out = sp;
        return top - sp <= (32ull << 20) ? top - sp : 0;
    }
    uint64_t floor = sp > (32ull << 20) ? sp - (32ull << 20) : 0, base = sp;
    while (base > floor) {
        uint64_t end = 0;
        int st = plat_mem_state(base - 0x1000, base, &end);
        if (st != PLAT_PROT_RW && st != PLAT_PROT_READ) break;
        base -= 0x1000;
    }
    if (top - base > (32ull << 20)) base = top - (32ull << 20);   // the belt: a walk that crossed into
                                                                  // neighbor mappings never rides the record
    // The whole span must read as committed in one call: the pstate is kept per commit, and a hole inside
    // the walked range (a neighbor's decommitted pages) would fault the copy. The live window is the
    // fallback - it is what the v3 captures carried and it always read fine.
    uint64_t span_end = 0;
    int st = plat_mem_state(base, top, &span_end);
    if ((st != PLAT_PROT_RW && st != PLAT_PROT_READ) || span_end < top) {
        rt_log("rewind: the stack walk for id %#llx stopped at %#llx with a hole - the live window only",
               (unsigned long long)t->id, (unsigned long long)base);
        base = sp;
    }
    if (base < (cu->sp & ~0xFFFull))   // the walk extended below the live window: the fiber control area
        rt_log("rewind: the stack span for id %#llx: %#llx..%#llx (%llu KiB, sp %#llx)",
               (unsigned long long)t->id, (unsigned long long)base, (unsigned long long)top,
               (unsigned long long)((top - base) >> 10), (unsigned long long)cu->sp);
    if (base_out) *base_out = base;
    return top - base;
}
// The kernel-object section ('RWK1' after the fibers) - declared here for capture_threads; the definition
// sits with the fiber machinery below.
static uint64_t rw_kernel_section_locked(void *buf, uint64_t cap);

uint64_t kern_rewind_capture_threads(void **roster, const uint64_t *ids, int n, void *buf, uint64_t cap) {
    lock();
    if (!buf) {
        uint64_t need = sizeof(RwThreadsHead);
        for (int i = 0; i < n; i++) {
            RtThread *t = roster[i];
            if (!rw_member(t) || t->id != ids[i] || !t->tls || !t->tlr || !t->cur) continue;
            need += sizeof(RwThreadRec) + sizeof(Cpu) + TLS_SIZE + TLR_SIZE + THREAD_OBJ_SIZE +
                    rw_stack_span(t, NULL);
        }
        need += kern_rewind_capture_fibers(NULL, 0);
        need += rw_kernel_section_locked(NULL, 0);
        need += rw_waits_section_locked(NULL, 0);
        unlock();
        return need > sizeof(RwThreadsHead) ? need : 0;
    }
    RwThreadsHead *h = buf;
    uint8_t *p = (uint8_t *)buf + sizeof *h, *end = (uint8_t *)buf + cap;
    uint64_t count = 0;
    for (int i = 0; i < n; i++) {
        RtThread *t = roster[i];
        if (!rw_member(t) || t->id != ids[i] || !t->tls || !t->tlr || !t->cur) {
            // The arm-window roster gap (the review): a roster member that exits (and is freed) or
            // loses its tls/tlr/context inside the arm window is skipped SILENTLY - the capture then
            // misses a world member and nothing names it. Log the skip with its reason; the member's
            // world role is the restore's problem, not the capture's (exiting inside the arm is a
            // legitimate game shutdown step).
            if (buf)
                rt_log("rewind: the arm skips roster member %#llx (%s) - it left the world inside the "
                       "arm window",
                       (unsigned long long)ids[i],
                       !rw_member(t) ? "it exited and was freed"
                       : t->id != ids[i] ? "its id was reused"
                       : !t->cur ? "it has no context" : !t->tlr ? "it has no tlr" : "it has no tls");
            continue;
        }
        Cpu *cu = t->cur;
        uint64_t span_base = 0, stack_bytes = rw_stack_span(t, &span_base);
        if (p + sizeof(RwThreadRec) + sizeof(Cpu) + TLS_SIZE + TLR_SIZE + THREAD_OBJ_SIZE + stack_bytes > end) {
            unlock();
            return 0;
        }
        RwThreadRec *r = (RwThreadRec *)p;
        *r = (RwThreadRec){t->id,
                           t->handle,
                           (uint64_t)(uintptr_t)t->cur,
                           t->prio,
                           t->core,
                           t->mask,
                           t->is_main,
                           cu->sp,
                           t->stack_top,
                           sizeof(Cpu),
                           TLS_SIZE,
                           TLR_SIZE + THREAD_OBJ_SIZE,
                           stack_bytes};
        p += sizeof *r;
        memcpy(p, cu, sizeof(Cpu));
        p += sizeof(Cpu);
        memcpy(p, t->tls, TLS_SIZE);
        p += TLS_SIZE;
        memcpy(p, t->tlr, TLR_SIZE + THREAD_OBJ_SIZE);
        p += TLR_SIZE + THREAD_OBJ_SIZE;
        if (stack_bytes) {   // the member's full committed stack: the snapshot's runs exclude the stack region
            memcpy(p, (const void *)(uintptr_t)span_base, stack_bytes);
            p += stack_bytes;
        }
        count++;
    }
    h->magic = RW_THREADS_MAGIC;
    h->count = count;
    uint64_t fiber_bytes = kern_rewind_capture_fibers(p, (uint64_t)(end - p));
    if (!fiber_bytes) {
        unlock();
        return (uint64_t)(p - (uint8_t *)buf);
    }
    p += fiber_bytes;
    uint64_t kern_bytes = rw_kernel_section_locked(p, (uint64_t)(end - p));
    if (!kern_bytes) {
        unlock();
        return (uint64_t)(p - (uint8_t *)buf);
    }
    p += kern_bytes;
    uint64_t wait_bytes = rw_waits_section_locked(p, (uint64_t)(end - p));
    unlock();
    return wait_bytes ? (uint64_t)(p - (uint8_t *)buf) + wait_bytes
                      : (uint64_t)(p - (uint8_t *)buf) + kern_bytes;
}

// ---- spin waits (recomp/patches.py `spin` lines, found by tools/spin_waits.py)
// Adapted from MacNativeGames games/totk/runtime/threads.c runtime_spin_wait @ a038e6b and nxnative dm/host/hle_thread.c
// dm_spin_wait @ 6d34984 (MIT, Copyright (c) 2026 MacNativeGames contributors, Copyright (c) 2026 seedds).
// A pass of a guest loop that polls memory until another thread changes it. On the Switch it fills only its own core,
// where a better thread pinned there preempts it; here it holds a virtual core and a host core, and pollers that take a
// lock on every pass hand its cache line between their host cores so the thread whose item it is rarely gets it
// (nxnative found this in Breath of the Wild's job queue). Every pass pauses the host core once. A wait is a run of
// passes through the same loop at most SPIN_GAP_NS apart; once one has lasted TOTK_SPIN_HANDOFF_US (default 50) and a
// thread waits for a virtual core, each pass gives the core to the waiter, whatever its priority, yields the host CPU
// and takes a core again. Shorter waits keep the core: a lock held for a moment would otherwise make the next pass wait
// for another thread's next SVC (MacNativeGames). TOTK_SPIN=0 keeps the core always (the gate's own cost only).
#define SPIN_GAP_NS 20000ull
static int g_spin_on = -1;
static uint64_t g_spin_handoff_ns;
static _Thread_local uint64_t sw_head, sw_t0, sw_last;

void rt_spin_gate(Cpu *c, uint64_t head) {
    (void)c;
    plat_pause();
    RtThread *t = tcur;
    if (!t) return;
    kern_rewind_park_current();   // unconditional: the gate inside handles phase odd OR rw_hold set
    if (g_spin_on < 0) {
        const char *e = cfg_get("TOTK_SPIN_HANDOFF_US");
        g_spin_handoff_ns = (uint64_t)(e && *e ? atoll(e) : 50) * 1000;
        g_spin_on = rt_knob("SPIN", "1");   // rt_knob, not cfg_bool: no row in the settings table is needed, and an
                                             // empty value in pokinative.ini is the default rather than a fatal error
    }
    t->sp_n++;
    t->sp_site = head;
    uint64_t now = kern_now_ns();
    if (head != sw_head || now - sw_last > SPIN_GAP_NS) {   // a new wait
        sw_head = head;
        sw_t0 = now;
    }
    sw_last = now;
    if (!g_spin_on || t->cur_core < 0 || now - sw_t0 < g_spin_handoff_ns ||
        !__atomic_load_n(&g_core_wait, __ATOMIC_RELAXED))   // a racy look: a waiter missed now is seen at the next pass
        return;
    t->sp_ho++;
    int away = kern_core_away();
    plat_yield();
    kern_core_back(&away);
    sw_last = kern_now_ns();
}

// A pending preempt request, at an SVC or an indirect call. The core goes over only if a better thread still waits
// for it, so core_put grants it to a waiter better than t; a stale request (that waiter got another core) is dropped.
void kern_checkpoint(void) {
    RtThread *t = tcur;
    if (t) kern_rewind_park_current();   // unconditional: the gate inside handles phase odd OR rw_hold set
    if (!t || !__atomic_load_n(&t->preempt, __ATOMIC_RELAXED)) return;
    lock();
    if (g_diag > 0 && t->cur) {
        t->dg_pc = t->cur->pc;
        t->dg_lr = t->cur->x[30];
    }
    int better = t->cur_core >= 0 && core_better_waiter(t, t->cur_core);
    if (better && ap_disabled(t)) {   // preemption disabled: the switch comes at SVC 0x36
        ap_tlr(t)[1] = 1;
        t->preempt = 0;
        g_ap_deferred++;
    } else if (better) {
        core_put(t);   // clears preempt (after the sched trace reads it)
        core_take(t);
    } else {
        t->preempt = 0;
        t->pre_since = 0;
        t->dg_kick = t->dg_host_end = 0;
        t->dg_host_kick = 0;
        g_pre_stale++;
    }
    unlock();
}

// kern_ap_stub, on the interrupted owner: where to jump back to, then the core given up as at a checkpoint.
uint64_t kern_ap_rip(void) { return tcur->ap_rip; }

void kern_ap_yield(void) {
    RtThread *t = tcur;
    lock();
    t->ap_pending = 0;
    // The heartbeat's forced handoff (run 108: the wedged LeaveEv looper 0x5b held core 2 for 175 s
    // while the pumped main's join target 0x55 starved in S_CORE - priority inversion, since ap_yield
    // only hands to a BETTER waiter): a forced yield gives the core to the wait queue unconditionally,
    // and the holder re-competes from the queue.
    int forced = __atomic_exchange_n(&t->rw_forced_yield, 0, __ATOMIC_RELAXED);
    if (t->cur_core >= 0 && !ap_disabled(t) &&
        ((t->preempt && core_better_waiter(t, t->cur_core)) || forced)) {
        if (g_diag > 0) {
            t->dg_pc = t->cur->pc;
            t->dg_lr = t->cur->x[30];
        }
        g_ap_taken++;
        core_put(t);
        core_take(t);
    }
    unlock();
    kern_rewind_park_current();   // the interruption is a checkpoint: the phase-odd park, the hold gate
                                  // and the replay's main-loop pump all enter here (runs 92/95/99: the
                                  // wedged main runs guest loops with no other safe point)
}

// SVC 0x36 SynchronizePreemptionState: a preemption deferred by disable_count happens here.
static void ap_sync(RtThread *t) {
    lock();
    if (g_ap > 0 && t->cur_core >= 0 && core_better_waiter(t, t->cur_core)) {
        core_put(t);
        core_take(t);
    }
    unlock();
}

void kern_core_stats(int *held_now, int *held_max) {
    lock();
    int n = 0;
    for (int i = 0; i < NCORE; i++) n += g_core_owner[i] != NULL;
    *held_now = n;
    *held_max = g_held_max;
    unlock();
}

void kern_core_stats_reset(void) {
    lock();
    g_held_max = 0;
    core_count();
    unlock();
}

// TOTK_TRACE=sched: every 120 presents, the time split of the busiest threads (running, waiting for a core, host
// calls) and of the render thread, the render and the main thread's longest waits by object and by the thread whose
// signal ended them, and the preemption latency.
#define REP_N 8
// At each present (holding G): starts recording at TOTK_CRIT's first frame, stops and writes the file at its last.
// File: "CRIT", thread count, event count (u32 each); per thread handle, priority, flags (1 main, 2 presents), host
// tid (u32 each); then the CritEv records.
static void crit_frame(RtThread *self, uint64_t frame) {
    static int parsed;
    if (!parsed) {
        parsed = 1;
        const char *e = cfg_get("TOTK_CRIT");
        unsigned long long lo, hi;
        double wl, wh;
        if (e && e[0] == 'w' && sscanf(e + 1, "%lf-%lf", &wl, &wh) == 2 && wl >= 0 && wl < wh &&
            (g_crit = malloc(CRIT_N * sizeof *g_crit))) {
            g_crit_wlo = (int64_t)(wl * 1e6), g_crit_whi = (int64_t)(wh * 1e6);
            g_crit_lo = g_crit_hi = UINT64_MAX;
            rt_log("crit: recording world seconds %g-%g", wl, wh);
        } else if (e && sscanf(e, "%llu-%llu", &lo, &hi) == 2 && lo < hi && (g_crit = malloc(CRIT_N * sizeof *g_crit))) {
            g_crit_lo = lo;
            g_crit_hi = hi;
            rt_log("crit: recording frames %llu-%llu", lo, hi);
        }
    }
    if (g_crit && g_crit_whi && g_crit_hi == UINT64_MAX) {   // world mode: fix the frames as the clock passes lo and hi
        int64_t w = frame_step_world_us();
        if (g_crit_lo == UINT64_MAX) {
            if (w < g_crit_wlo) return;
            g_crit_lo = frame;
        }
        if (w > g_crit_whi) g_crit_hi = frame;
    }
    if (!g_crit || frame < g_crit_lo || frame > g_crit_hi) return;
    g_crit_on = 1;
    crit_add(CRIT_FRAME, self ? self->handle : 0, 0, 0, frame, kern_now_ns());
    if (frame < g_crit_hi) return;
    g_crit_on = 0;
    const char *path = cfg_get("TOTK_CRIT_OUT");
    FILE *f = fopen(path && *path ? path : "crit.bin", "wb");
    if (!f) {
        rt_log("crit: cannot write %s", path && *path ? path : "crit.bin");
        return;
    }
    uint32_t nt = 0;
    for (RtThread *t = g_all; t; t = t->all) nt++;
    fwrite("CRIT", 1, 4, f);
    fwrite(&nt, 4, 1, f);
    fwrite(&g_crit_n, 4, 1, f);
    for (RtThread *t = g_all; t; t = t->all) {
        uint32_t row[4] = {t->handle, (uint32_t)t->prio, (uint32_t)(t->is_main | (t == g_render) << 1), t->tid};
        fwrite(row, 4, 4, f);
    }
    fwrite(g_crit, sizeof *g_crit, g_crit_n, f);
    fclose(f);
    rt_log("crit: %u events, %u threads, frames %llu-%llu%s", g_crit_n, nt, (unsigned long long)g_crit_lo,
           (unsigned long long)g_crit_hi, g_crit_n >= CRIT_N ? " (buffer full: the last frames are incomplete)" : "");
}

void kern_sched_report(uint64_t frame) {
    static uint64_t last;
    typedef struct {
        uint32_t h;
        int prio, render;
        uint64_t mask, entry, ns[S_N], nblk, npre, cpu, lw_ns, lw_n, lw_max, lg_ns, lg_n, lg_max, sl_n, sl_req, sl_act;
        uint64_t sp_n, sp_ho, sp_site, nq, nq_all;
    } Row;
    Row rows[REP_N + 1];
    WaitRec rw[2][4] = {0};   // the render and the main thread's longest waits
    int nr = 0;
    RtThread *self = tcur;
    static uint64_t window;   // TOTK_PC_WINDOW presents per hot-code report (default 600; a short value is for slow test runs)
    if (!window) {
        const char *e = cfg_get("TOTK_PC_WINDOW");
        window = e && atoi(e) > 0 ? (uint64_t)atoi(e) : 600;
    }
    if (frame && frame % window == 0) pc_window_report(frame, window);
    lock();
    if (g_render != self) {
        g_render = self;
        memset(g_rw, 0, sizeof g_rw);
    }
    crit_frame(self, frame);
    if (frame % 120) {
        unlock();
        return;
    }
    uint64_t now = kern_now_ns(), span = last ? now - last : 0;
    last = now;
    RtThread *top[REP_N + 1] = {0};
    uint64_t busy[REP_N + 1] = {0}, all_run = 0, all_core = 0;
    for (RtThread *t = g_all; t; t = t->all) {
        acct(t, t->st);   // close the open interval
        uint64_t b = t->st_ns[S_RUN] + t->st_ns[S_CORE] + t->st_ns[S_HOST];
        all_run += t->st_ns[S_RUN];
        all_core += t->st_ns[S_CORE];
        if (t == self) continue;
        for (int i = 0; i < REP_N; i++)
            if (!top[i] || b > busy[i]) {
                memmove(top + i + 1, top + i, (REP_N - 1 - i) * sizeof *top);
                memmove(busy + i + 1, busy + i, (REP_N - 1 - i) * sizeof *busy);
                top[i] = t;
                busy[i] = b;
                break;
            }
    }
    if (self) {   // the render thread first
        memmove(top + 1, top, REP_N * sizeof *top);
        top[0] = self;
    }
    for (int i = 0; i <= REP_N && top[i]; i++) {
        RtThread *t = top[i];
        Row *r = &rows[nr++];
        r->h = t->handle;
        r->prio = t->prio;
        r->render = t == self;
        r->mask = t->mask;
        r->entry = t->entry;
        memcpy(r->ns, t->st_ns, sizeof r->ns);
        r->nblk = t->nblk;
        r->npre = t->npre;
        r->lw_ns = t->lw_ns, r->lw_n = t->lw_n, r->lw_max = t->lw_max;
        r->lg_ns = t->lg_ns, r->lg_n = t->lg_n, r->lg_max = t->lg_max;
        r->sl_n = t->sl_n, r->sl_req = t->sl_req, r->sl_act = t->sl_act;
        r->sp_n = t->sp_n, r->sp_ho = t->sp_ho, r->sp_site = t->sp_site;
        r->nq = t->nq, r->nq_all = t->nq_all;
        r->cpu = 0;
        uint64_t c = t->tid ? plat_thread_cpu_ns(t->tid) : 0;
        if (c) {
            r->cpu = t->cpu_last ? c - t->cpu_last : 0;
            t->cpu_last = c;
        }
    }
    for (int k = 0; k < 2; k++) {
        const WaitRec *src = k ? g_mw : g_rw;
        for (int i = 0; i < RW_N && src[i].ns; i++)
            for (int j = 0; j < 4; j++)
                if (src[i].ns > rw[k][j].ns) {
                    memmove(rw[k] + j + 1, rw[k] + j, (3 - j) * sizeof **rw);
                    rw[k][j] = src[i];
                    break;
                }
    }
    uint64_t pre_stale = g_pre_stale, pre_req = g_pre_req, pre_n = g_pre_n, pre_ns = g_pre_ns, pre_max = g_pre_max;
    uint64_t sc = g_sync_calls, sb = g_sync_blocks, lzt = g_lazy_take, lzw = g_lazy_wait, lzn = g_lazy_wait_ns;
    uint64_t spw = g_spin_wakes, spsl = g_spin_sleeps;
    g_lazy_take = g_lazy_wait = g_lazy_wait_ns = 0;
    g_spin_wakes = g_spin_sleeps = 0;
    for (RtThread *t = g_all; t; t = t->all) {
        memset(t->st_ns, 0, sizeof t->st_ns);
        t->nblk = t->npre = 0;
        t->lw_ns = t->lw_n = t->lw_max = t->lg_ns = t->lg_n = t->lg_max = t->sl_n = t->sl_req = t->sl_act = 0;
        t->nq = 0;
        t->sp_n = t->sp_ho = 0;   // racy against the thread's own increments: a few passes may be lost
    }
    memset(g_rw, 0, sizeof g_rw);
    memset(g_mw, 0, sizeof g_mw);
    g_pre_req = g_pre_n = g_pre_ns = g_pre_max = g_pre_stale = 0;
    g_sync_calls = g_sync_blocks = 0;
    unlock();
    if (!span) return;
    rt_log("sched: frame %llu: %.2f s, cores busy %.2f of %d, core wait %.2f thread-s, preempt req %llu released %llu "
           "avg %.2f ms max %.2f ms, WaitSynchronization %llu calls %llu blocks, stale preempt %llu%s",
           (unsigned long long)frame, span / 1e9, (double)all_run / span, NCORE, all_core / 1e9,
           (unsigned long long)pre_req, (unsigned long long)pre_n, pre_n ? pre_ns / 1e6 / pre_n : 0.0, pre_max / 1e6,
           (unsigned long long)sc, (unsigned long long)sb, (unsigned long long)pre_stale, self ? "" : " (render thread is not a guest thread)");
    if (g_core_lazy > 0)
        rt_log("sched: lazy cores: %llu takes at a core query, %llu waited over 20 us, %.2f ms waiting in all",
               (unsigned long long)lzt, (unsigned long long)lzw, lzn / 1e6);
    if (spw || spsl)
        rt_log("sched: wait spin: %llu hand-offs caught in the spin, %llu fell through to the sleep",
               (unsigned long long)spw, (unsigned long long)spsl);
    for (int i = 0; i < nr; i++) {
        Row *r = &rows[i];
        char d[128], s[256];
        int o = 0;
        for (int k = S_RUN; k < S_N; k++)
            o += snprintf(s + o, sizeof s - o, " %s %.0f%%", s_name[k], 100.0 * r->ns[k] / span);
        ldr_describe(r->entry, d, sizeof d);
        rt_log("sched: %s%#x p%d m%llx%s cpu %.0f%% blocks %llu preempted %llu core queries %llu (%llu in all) (%s)",
               r->render ? "render " : "", r->h, r->prio, (unsigned long long)r->mask, s, 100.0 * r->cpu / span,
               (unsigned long long)r->nblk, (unsigned long long)r->npre, (unsigned long long)r->nq,
               (unsigned long long)r->nq_all, r->entry ? d : "main");
        rt_log("sched:   %#x wake to run avg %.1f us max %.0f us (%llu), core grant to run avg %.1f us max %.0f us "
               "(%llu), sleep %llu asked avg %.1f us took avg %.1f us", r->h, r->lw_n ? r->lw_ns / 1e3 / r->lw_n : 0.0,
               r->lw_max / 1e3, (unsigned long long)r->lw_n, r->lg_n ? r->lg_ns / 1e3 / r->lg_n : 0.0, r->lg_max / 1e3,
               (unsigned long long)r->lg_n, (unsigned long long)r->sl_n, r->sl_n ? r->sl_req / 1e3 / r->sl_n : 0.0,
               r->sl_n ? r->sl_act / 1e3 / r->sl_n : 0.0);
        if (r->sp_n) {
            ldr_describe(r->sp_site, d, sizeof d);
            rt_log("sched:   %#x spin wait passes %llu, core handoffs %llu, last at %s", r->h,
                   (unsigned long long)r->sp_n, (unsigned long long)r->sp_ho, d);
        }
    }
    for (int k = 0; k < 2; k++)
        for (int j = 0; j < 4 && rw[k][j].ns; j++) {
            char by[32] = "";
            if (rw[k][j].waker) snprintf(by, sizeof by, ", woken by %#x", rw[k][j].waker);
            rt_log("sched: %s wait %d: %s on %s%#llx%s: %.1f%%", k ? "main" : "render", j + 1, s_name[rw[k][j].st],
                   rw[k][j].st == S_HOST ? "exe+" : "", (unsigned long long)rw[k][j].obj, by, 100.0 * rw[k][j].ns / span);
        }
}

// ---- locks: tag word = owner handle | WAITERS_BIT
static inline uint32_t ld32(uint64_t a) { return __atomic_load_n((uint32_t *)(uintptr_t)a, __ATOMIC_SEQ_CST); }
static inline void st32(uint64_t a, uint32_t v) { __atomic_store_n((uint32_t *)(uintptr_t)a, v, __ATOMIC_SEQ_CST); }
static inline int cas32(uint64_t a, uint32_t *exp, uint32_t v) {
    return __atomic_compare_exchange_n((uint32_t *)(uintptr_t)a, exp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// TOTK_LOCK_SPIN_US (default 20, 0 off): ArbitrateLock first watches the tag word for up to that long, without G, and
// returns at once if it changes. Horizon's ArbitrateLock returns without waiting whenever the tag is no longer
// owner | WAITERS_BIT, and the SDK's lock loop then retries in user mode, so this is a wait the guest already allows.
// The game's main thread and two workers hand locks back and forth thousands of times a second, mostly held for a few
// microseconds; each blocking wait costs a host sleep, a wake and a thread switch. No spin while a thread waits for a
// virtual core (the spinner holds one). Counts under TOTK_TRACE=sched, every 10 s.
static uint64_t g_lspin_ns = UINT64_MAX;
static uint64_t g_lspin_won, g_lspin_lost, g_lspin_skip, g_lspin_t;
static int lock_spin(uint32_t want, uint64_t addr) {
    if (g_lspin_ns == UINT64_MAX) {
        const char *e = cfg_get("TOTK_LOCK_SPIN_US");
        g_lspin_ns = (uint64_t)(e && *e ? atoll(e) : 20) * 1000;
    }
    if (!g_lspin_ns) return 0;
    if (__atomic_load_n(&g_core_wait, __ATOMIC_RELAXED)) {
        __atomic_add_fetch(&g_lspin_skip, 1, __ATOMIC_RELAXED);
        return 0;
    }
    uint64_t t0 = kern_now_ns(), now = t0;
    int won = 0;
    for (unsigned i = 1;; i++) {
        if (__atomic_load_n((uint32_t *)(uintptr_t)addr, __ATOMIC_ACQUIRE) != want) { won = 1; break; }
        plat_pause();
        if (!(i & 15) && (now = kern_now_ns()) - t0 >= g_lspin_ns) break;
    }
    __atomic_add_fetch(won ? &g_lspin_won : &g_lspin_lost, 1, __ATOMIC_RELAXED);
    if ((rt_trace & RT_TRACE_SCHED) && now - __atomic_load_n(&g_lspin_t, __ATOMIC_RELAXED) > 10000000000ull) {
        __atomic_store_n(&g_lspin_t, now, __ATOMIC_RELAXED);
        rt_log("sched: lock spin %llu us: %llu returned (tag changed), %llu blocked after the spin, %llu skipped (core wait)",
               (unsigned long long)(g_lspin_ns / 1000), (unsigned long long)g_lspin_won,
               (unsigned long long)g_lspin_lost, (unsigned long long)g_lspin_skip);
    }
    return won;
}

// Release the lock at addr: hand it to the best waiter, or clear it.
static void lock_handoff(uint64_t addr) {
    RtThread *w = pick(W_LOCK, addr);
    int more = 0;
    if (!w) {
        st32(addr, 0);
        return;
    }
    for (RtThread *t = g_wait; t; t = t->next)
        if (t != w && t->wkind == W_LOCK && t->waddr == addr) {
            more = 1;
            break;
        }
    st32(addr, w->wtag | (more ? WAITERS_BIT : 0));
    wake(w, 0);
}

// A condvar waiter takes its lock: directly if free (and wakes), else it becomes a lock waiter behind the others.
static void lock_acquire_for(RtThread *t, uint64_t addr, uint32_t tag) {
    uint32_t v = ld32(addr);
    for (;;) {
        if (v == 0) {
            if (cas32(addr, &v, tag)) {
                wake(t, 0);
                return;
            }
            continue;
        }
        if (cas32(addr, &v, v | WAITERS_BIT)) break;
    }
    acct(t, S_LOCK);
    t->wobj = v & ~WAITERS_BIT;
    t->wkind = W_LOCK;
    t->waddr = addr;
    t->wtag = tag;
    t->wseq = ++g_wseq;
}

// ---- the pass-0 gate's carrier wake (the run286 lesson, defined here for the machinery below)
// The gate's workers wait for the pump's pass 0; the pump CARRIER (the main, rw_pump_pending == 1)
// may still be asleep in its captured condvar when they start waiting (the restore-tail nudge's key
// set does not deterministically include it - the bimodal bar). The gate's gated waits ask until a
// carrier is FOUND (the review #17 finding 7: the request can land after the first scan - the
// no-carrier outcome is NOT terminal); a found carrier's terminal outcomes (not a condvar waiter,
// a live owner, a changed word) latch the ask - those states are stable within the window. The
// delivery: the word FREE (the dominant captured state - svc 0x1C released the mutex via
// lock_handoff before parking) is handed via lock_acquire_for (the review #17 finding 5: the
// honest deliver=1 - a bare wake would send the carrier into the SDK's Wait wrapper with the cs
// NOT held, the owner-assert abort); a ghost-owned word is handed via the CAS with the
// WAITERS_BIT carried (the run-76 handoff); a LIVE owner stands the wake down (the run-70 rule);
// a JUST-DELIVERED owner stands it down (the review #17 finding 6 - the steal guard). G held.
// Returns 1 when a carrier was found (any outcome), 0 when the scan found none.
static int rw_wake_pump_carrier_locked(void) {
    for (RtThread *x = g_all; x; x = x->all) {
        if (__atomic_load_n(&x->rw_pump_pending, __ATOMIC_RELAXED) != 1) continue;
        if (x->wkind != W_CONDVAR || !x->waddr || !x->wkey) {
            rt_log("rewind: the pass-0 gate's carrier %#llx is not a condvar waiter (kind %d) - the "
                   "pump request waits for its own wake",
                   (unsigned long long)x->id, x->wkind);
            return 1;
        }
        if (!plat_mem_writable(x->waddr, 4) && !mem_watch_armed(x->waddr)) {
            rt_log("rewind: the pass-0 gate cannot deliver the carrier %#llx's mutex %#llx (not "
                   "writable) - the spurious wake stands in",
                   (unsigned long long)x->id, (unsigned long long)x->waddr);
            wake(x, 0);
            return 1;
        }
        uint32_t v = *(const uint32_t *)(uintptr_t)x->waddr;
        uint32_t owner = v & 0x3fffffffu;
        if (owner && owner_is_running_locked(owner)) {
            rt_log("rewind: the pass-0 gate leaves the carrier %#llx asleep (its mutex owner %#llx is "
                   "running - the wake would be the run-70 interference)",
                   (unsigned long long)x->id, (unsigned long long)owner);
            return 1;
        }
        if (owner && owner_is_woken_locked(owner)) {
            rt_log("rewind: the pass-0 gate leaves the carrier %#llx asleep (its mutex owner %#llx was "
                   "just delivered it and is dispatching - the review #17's steal guard)",
                   (unsigned long long)x->id, (unsigned long long)owner);
            return 1;
        }
        if (!v) {
            // The free word: the honest delivery via lock_acquire_for - its free path CASes the
            // carrier's tag into the word and wakes it, so the carrier re-enters the SDK's Wait
            // path WITH the cs held (the review #17 finding 5: the bare wake was the dishonest
            // shape; the review #10 decode's owner assert punishes exactly this).
            rt_log("rewind: the pass-0 gate delivers the carrier %#llx its free mutex %#llx and wakes "
                   "it - the pump's first pass is the gate's whole purpose",
                   (unsigned long long)x->id, (unsigned long long)x->waddr);
            lock_acquire_for(x, x->waddr, x->wtag);
            return 1;
        }
        if (!cas32(x->waddr, &v, x->wtag | (v & WAITERS_BIT))) {
            rt_log("rewind: the pass-0 gate's carrier %#llx's lock word %#llx changed under the wake - "
                   "the pump request waits for its own wake",
                   (unsigned long long)x->id, (unsigned long long)x->waddr);
            return 1;
        }
        rt_log("rewind: the pass-0 gate hands the carrier %#llx the abandoned lock word %#llx%s and "
               "wakes it - the pump's first pass is the gate's whole purpose",
               (unsigned long long)x->id, (unsigned long long)x->waddr,
               (v & WAITERS_BIT) ? ", the queued mutex waiters keep their bit" : "");
        wake(x, 0);
        return 1;
    }
    rt_log("rewind: the pass-0 gate found no pump carrier yet - the ask retries at the next slice");
    return 0;
}

// ---- threads
static RtThread *thr_new(int prio, int core, uint64_t mask) {
    RtThread *t = calloc(1, sizeof *t);
    Cpu *c = plat_aligned_alloc(sizeof(Cpu), 64);
    if (!t || !c) rt_fatal("kernel: thread allocation");
    memset(c, 0, sizeof *c);
    plat_cond_init(&t->cv);
    t->prio = prio;
    t->core = core;
    t->mask = mask;
    t->cur_core = -1;
    // TLR (0x200) and the "current thread object" the SDK reads through TLR+0x1F8, in one guest-visible block.
    t->tlr = mem_kernel_alloc(TLR_SIZE + THREAD_OBJ_SIZE, TLR_SIZE);
    *(uint64_t *)(t->tlr + 0x1F8) = (uint64_t)(uintptr_t)(t->tlr + TLR_SIZE);
    t->tls = mem_kernel_alloc(TLS_SIZE, 16);
    c->tpidrro = (uint64_t)(uintptr_t)t->tlr;
    c->tpidr = (uint64_t)(uintptr_t)t->tls;
    c->excl_addr = ~0ull;
    c->thread = t;
    t->cpu = t->cur = c;
    return t;
}

static void thr_link(RtThread *t) {   // holding G
    t->handle = h_new(O_THREAD, t);
    t->id = g_next_id++;
    t->all = g_all;
    g_all = t;
    g_created++;
}

static void thr_free(RtThread *t) {   // holding G; t has exited and its handle is closed
    for (RtThread **p = &g_all; *p; p = &(*p)->all)
        if (*p == t) {
            *p = t->all;
            break;
        }
    mem_kernel_free(t->tlr, TLR_SIZE + THREAD_OBJ_SIZE);
    mem_kernel_free(t->tls, TLS_SIZE);
    plat_aligned_free(t->cpu);
    free(t);
}

// The end of every guest thread, on its own host context after the unwind: give the core up, signal the thread
// object, free it if its handle is already closed. t is not touched after the unlock.
static void thread_finish(RtThread *t) {
    if (t->base_fiber) plat_fiber_unself();
    t->base_fiber = NULL;
    tcur = NULL;
    lock();
    core_put(t);
    acct(t, S_OFF);
    if (t->hthr) plat_intr_free(t->hthr);   // no waiter interrupts a thread without a core
    t->hthr = NULL;
    t->exited = 1;
    t->sync_since = 0;   // the thread is gone: no open sync intent survives it
    wake_sync_waiters_for(O_THREAD, t);   // targeted: the joiners on THIS thread, not every sync waiter
    if (t->closed) thr_free(t);
    unlock();
}

// ExitThread: back to the thread start with a non-unwinding longjmp; no SEH unwinding through lifted frames.
// (__builtin_setjmp is not usable: on Win64 LLVM saves the frame address, which is not rbp when the frame register
// is offset, and the landing code then reads its locals through the wrong base.)
static __attribute__((noreturn)) void exit_now(RtThread *t) { longjmp(t->exit_jmp, 1); }

// The calling host thread, for ap_try (TOTK_ASYNC_PREEMPT) and dg_sample (TOTK_CORE_DIAG).
static PlatIntr *ap_open_self(void) {
    if (!cores_enabled() || (!g_ap_int && g_diag <= 0)) return NULL;
    PlatIntr *h = plat_intr_self();
    if (!h) rt_log("kernel: no interruption handle for this thread: it is not preempted asynchronously");
    return h;
}

// Check the saved frame chain before applying any guest memory. An older
// lift without return entries must decline the restore.
int kern_rewind_supported_stack(const Cpu *c, const uint8_t *end, uint64_t top, uint64_t size) {
    if (!cv_checkpoint(c) && !dispatch_checkpoint(c)) return 1;
    uint64_t fp = c->x[29], lr = c->x[30];
    for (int i = 0; i < 64; ++i) {
        if (lr == RT_RET_HOST) return 1;
        if (!cv_return_site(lr) || (fp & 15) || fp > top || top - fp < 16 || top - fp > size)
            return 0;
        const uint8_t *frame = end - (top - fp);
        uint64_t prev;
        memcpy(&prev, frame, 8);
        memcpy(&lr, frame + 8, 8);
        if (lr != RT_RET_HOST && prev <= fp) return 0;
        fp = prev;
    }
    return 0;
}

// Leave the old native frames only after the SVC releases G and unwinds
// host tracking. Their cached registers belong to the pre-load guest.
void kern_rewind_cv_return(Cpu *c) {
    RtThread *t = tcur;
    if (!t || !t->cv_pending) return;
    if (!t->cv_ready || t->cur != c || t->cpu != c || t->host_depth != t->cv_depth || t->fiber)
        rt_fatal("rewind: unsafe wait return boundary");
    t->cv_pending = 0;
    longjmp(t->cv_dispatch, 1);
}

static void cv_resume(Cpu *c) {
    rt_fpcr_sync(c);
    if (tcur->cv_dispatch_call) {
        tcur->cv_dispatch_call = 0;
        rt_dispatch(c);
    }
    for (int i = 0; i < 64; ++i) {
        c->pc = c->x[30];
        if (c->pc == RT_RET_HOST) return;
        GuestFn next = cv_return_site(c->pc);
        if (!next) rt_fatal("rewind: unexpected return to %#llx", (unsigned long long)c->pc);
        next(c);
    }
    rt_fatal("rewind: wait return chain too long");
}

void kern_rewind_main_dispatch(Cpu *c) {
    RtThread *t = tcur;
    if (!t || !t->is_main || t->cv_ready) {
        rt_dispatch(c);
        return;
    }
    t->cv_depth = t->host_depth;
    if (setjmp(t->cv_dispatch)) cv_resume(c);
    else {
        t->cv_ready = 1;
        rt_dispatch(c);
    }
    t->cv_ready = 0;
}

static void thread_main(void *p) {
    RtThread *t = p;
    tcur = t;
    t->tid = plat_thread_id();
    PlatIntr *self = ap_open_self();
    lock();
    t->hthr = self;
    while (!t->started) plat_cond_wait(&t->cv, &G);
    core_take(t);
    unlock();
    Cpu *c = t->cpu;
    c->sp = t->stack_top & ~15ull;
    if (!setjmp(t->exit_jmp)) {
        // The rerun's fault skip - the same guard rebirth_main installs (see it for the rationale).
        t->fault_armed = 1;
        if (!setjmp(t->fault_jmp)) {
            if (setjmp(t->cv_dispatch)) {
                cv_resume(c);
                rt_fatal("rewind: guest worker returned");
            }
            t->cv_ready = 1;
            rt_call(c, t->entry, 1, t->arg);
            t->fault_armed = 0;
            char d[128];
            rt_fatal("guest thread %#x: entry %s returned (Horizon threads end with ExitThread)", t->handle,
                     ldr_describe(t->entry, d, sizeof d));
        }
        for (;;) {
            if (++t->fault_skips > 8)
                park_returned(t, "hit the fault-skip cap - the site is poison, the thread leaves the "
                                 "world (its gap is named above)");
            if (t->cur != t->cpu) {
                rt_log("rewind: fault skip: thread %#x was mid-fiber - parked", t->handle);
                park_returned(t, "was mid-fiber");
            }
            rt_fpcr_sync(c);
            if (!setjmp(t->fault_jmp)) {
                rt_dispatch(c);
                pump_or_park(t, c);
            }
        }
    }
    thread_finish(tcur);
    return;
}

uint64_t kern_threads_created(void) {
    lock();
    uint64_t n = g_created;
    unlock();
    return n;
}

Cpu *kern_cpu(void) { return tcur ? tcur->cur : NULL; }

// Crash-report context: the faulting host thread's guest identity, 0 on a host-only thread.
uint32_t kern_thread_debug_id(void) { return tcur ? tcur->id : 0; }

uint32_t kern_main_thread(Cpu **cpu) {
    if (tcur) {
        if (!tcur->is_main) rt_fatal("kern_main_thread on guest thread %#x, not the main thread", tcur->handle);
        *cpu = tcur->cpu;
        return tcur->handle;
    }
    if (g_main) rt_fatal("kern_main_thread: the main thread already runs on another host thread");
    const RtGuestLayout *L = mem_layout();
    uint64_t stack = L->stack.base + L->stack.size - MAIN_STACK;
    if (!plat_mem_commit(stack, MAIN_STACK))
        rt_fatal("kernel: commit the main thread stack at %#llx failed", (unsigned long long)stack);
    RtThread *t = thr_new(MAIN_PRIO, MAIN_CORE, 7);
    t->started = 1;
    t->is_main = 1;
    t->stack_top = stack + MAIN_STACK;
    t->cpu->sp = t->stack_top;
    t->tid = plat_thread_id();
    perf_main_thread();
    PlatIntr *self = ap_open_self();
    lock();
    t->hthr = self;
    thr_link(t);
    g_main = t;
    g_main_stack = stack;
    core_take(t);
    unlock();
    tcur = t;
    *cpu = t->cpu;
    return t->handle;
}

void kern_main_stack(uint64_t *base, uint64_t *size) {
    uint64_t b = __atomic_load_n(&g_main_stack, __ATOMIC_ACQUIRE);
    *base = b;
    *size = b ? MAIN_STACK : 0;
}

static void guest_main(void *p) {
    void (*fn)(Cpu *) = (void (*)(Cpu *))p;
    Cpu *c;
    kern_main_thread(&c);
    RtThread *t = tcur;
    if (!setjmp(t->exit_jmp)) {
        // The rerun's fault skip - the same guard rebirth_main installs (see it for the rationale). The
        // main's normal fn return ends the thread as before; a fault skip re-dispatches the fabricated Cpu
        // (never fn again - that would restart the game's entry).
        t->fault_armed = 1;
        if (!setjmp(t->fault_jmp)) {
            fn(c);
            t->fault_armed = 0;
        } else {
            for (;;) {
                if (++t->fault_skips > 8)
                    park_returned(t, "hit the fault-skip cap - the site is poison, the thread leaves "
                                     "the world (its gap is named above)");
                if (t->cur != t->cpu) {
                    rt_log("rewind: fault skip: thread %#x was mid-fiber - parked", t->handle);
                    park_returned(t, "was mid-fiber");
                }
                rt_fpcr_sync(c);
                if (!setjmp(t->fault_jmp)) {
                    rt_dispatch(c);
                    pump_or_park(t, c);
                }
            }
        }
    }
    thread_finish(tcur);
    return;
}

void kern_run_on_guest_main(void (*fn)(Cpu *c)) {
    PlatThread *h = plat_thread_new_ex(guest_main, (void *)fn, "guest main", HOST_STACK);
    if (!h) rt_fatal("kernel: cannot start the guest main thread");
    plat_thread_join(h);
}

// The OS timer ends a wait late by up to PLAT_WAIT_LATE_NS (Windows' high-resolution waitable timer: 0.3-0.5 ms; the
// SDK's 20 us polling sleeps, main thread and job workers, about 1.5 per frame each, took 460-515 us). Sleeps up to
// twice that spin on the clock instead (1 ms on Windows, 120 us on Linux); the virtual core is already given up.
#define SLEEP_SPIN_NS (2 * PLAT_WAIT_LATE_NS)
static void sleep_ns(RtThread *t, int64_t ns) {
    (void)t;
    if (ns <= SLEEP_SPIN_NS) {
        uint64_t end = kern_now_ns() + (uint64_t)ns;
        while (kern_now_ns() < end) plat_pause();
        return;
    }
    plat_wait_ns((uint64_t)ns);
}

// ---- synchronization objects
// ---- user sessions (CreateSession, SendSyncRequest, ReplyAndReceive) between guest threads, and process handles.
// An exlaunch-style exefs plugin (plugin.c) sends itself a request with a copy of the pseudo handle 0xFFFF8001 to
// get a real handle to its own process, which MapProcessMemory then takes. Messages are the 0x100-byte TLS buffer;
// copy handles are translated (only the current-process pseudo handle; anything else is refused), move handles and
// buffers are not supported.
typedef struct {
    int server_open, client_open;
    int pending;    // a request waits for ReplyAndReceive
    int taken;      // the server has it; the client waits for the reply
    int replied;
    uint32_t msg[64];
} UserSession;

static int g_process_obj;   // the object of every process handle (there is one process)

static void us_put(UserSession *u) {
    if (!u->server_open && !u->client_open) free(u);
}

// Copies a request into the server's buffer with copy handles translated (holding G). 0 on success.
static uint32_t us_translate(uint32_t *to, const uint32_t *from) {
    memcpy(to, from, sizeof(uint32_t) * 64);
    if (!(from[1] & 0x80000000u)) return 0;
    uint32_t d = from[2];
    unsigned copies = (d >> 1) & 15, moves = (d >> 5) & 15, at = 3 + ((d & 1) ? 2 : 0);
    if (moves) return R_BAD_STATE;
    for (unsigned i = 0; i < copies; i++) {
        uint32_t h = from[at + i];
        if (h != 0xFFFF8001u) {
            rt_log("kernel: user session request copies handle %#x (only the current process is supported)", h);
            return R_BAD_HANDLE;
        }
        to[at + i] = h_new(O_PROCESS, &g_process_obj);
    }
    return 0;
}

uint32_t kern_process_handle_new(void) {
    lock();
    uint32_t h = h_new(O_PROCESS, &g_process_obj);
    unlock();
    return h;
}

int kern_is_process_handle(uint32_t h) {
    if (h == 0xFFFF8001u) return 1;
    lock();
    int r = h_peek(h, O_PROCESS) != NULL;
    unlock();
    return r;
}

static int sig_obj(uint32_t h, int *bad) {   // 1 = signaled (holding G)
    unsigned i = h - 0x1000;
    if (h == H_CUR_THREAD) return 0;
    if (i == 0 || i >= MAX_H) {
        *bad = 1;
        return 0;
    }
    switch (g_h[i].type) {
    case O_THREAD: return ((RtThread *)g_h[i].obj)->exited;
    case O_EVENT_R: return ((Event *)g_h[i].obj)->signaled;
    default: *bad = 1; return 0;
    }
}

int kern_thread_state(uint32_t h) {
    lock();
    RtThread *t = h_peek(h, O_THREAD);
    int r = !t ? -1 : t->exited ? KERN_THREAD_EXITED : t->wkind;
    unlock();
    return r;
}

// CloseHandle: an event goes with its last end; a thread object once it has also exited.
static uint32_t handle_close(uint32_t h) {
    unsigned i = h - 0x1000;
    int ok = 0, kind = 0;
    void *ipc = NULL;
    lock();
    if (i > 0 && i < MAX_H) {
        int type = g_h[i].type;
        void *o = g_h[i].obj;
        if (type == O_EVENT_R || type == O_EVENT_W) {
            Event *e = o;
            // F2 (the review): a sync waiter whose stored set names this event would never wake
            // once the slot clears (h_peek NULL) and no targeted signaler exists any more - the
            // close-under-wait hang. The broadcast restores the old self-healing re-check
            // (R_BAD_HANDLE) for exactly the waiters holding this event.
            if (--e->refs == 0) {
                wake_sync_waiters_for(O_EVENT_R, e);
                free(e);
            }
            ok = 1;
        } else if (type == O_SESSION || type == O_TMEM) {
            kind = type;
            ipc = o;
            ok = 1;
        } else if (type == O_THREAD) {
            RtThread *t = o;
            // The rebirth's permanent parks leave a host thread asleep on t->cv (park_forever). A
            // guest join-then-close that frees the object here (thr_free) makes that sleeper wake
            // into freed memory and re-take G on its way out - a use-after-free on t->parked/wkind
            // with G in hand. A forever-parked reborn thread cannot be freed: the parked sleeper is
            // its last owner. The reborn-id leak is the price (the replay's captures are small).
            if ((t->parked || __atomic_load_n(&t->rw_force, __ATOMIC_RELAXED)) && t->rw_rec) {
                rt_log("rewind: the closed handle %#x keeps thread %#x's object alive - its host "
                       "thread is %s (run-114's UAF shape, the join valve's extension)",
                       h, t->handle,
                       __atomic_load_n(&t->rw_force, __ATOMIC_RELAXED) ? "a running kept body" : "parked forever");
                unlock();
                return R_OK;
            }
            // F5 (the review of 769f9e3): a sync waiter naming THIS handle must not lose its slot
            // under the close - the wait would resolve R_BAD_HANDLE (0xE401) and the SDK's join
            // aborts the world. Keep the slot (the handle stays valid; the join resolves through
            // t->exited when the body finishes) - the slot-leak price is the same keeper's class.
            int woken = 0;
            for (RtThread *w = g_wait; w && !woken; w = w->next)
                woken = w->wkind == W_SYNC && sync_set_names(w, t, O_THREAD);
            if (woken) {
                static uint64_t rw_kept_slots;   // the audit counter (the review #11 F2: the kept
                                                 // slots are never revisited - a slow session leak,
                                                 // bounded by the waiter's residency in practice)
                uint64_t kept = __atomic_add_fetch(&rw_kept_slots, 1, __ATOMIC_RELAXED);
                rt_log("rewind: the closed handle %#x keeps thread %#x's slot alive (#%llu this "
                       "session) - a sync waiter names it (the join resolves through the exited "
                       "predicate, not 0xE401)",
                       h, t->handle, (unsigned long long)kept);
                unlock();
                return R_OK;
            }
            t->closed = 1;
            // F2 (the review): the same close-under-wait cure for threads - the waiters holding
            // this thread's handle must re-check (the slot clears below; their stored set would
            // never match a targeted wake again). thr_free may free the object; the wake happens
            // first, the woken joiners only get their flag set here (they re-run on their own
            // cores) and re-check the (now freed) slot state under G.
            wake_sync_waiters_for(O_THREAD, t);
            if (t->exited) thr_free(t);
            ok = 1;
        } else if (type == O_USER_SERVER || type == O_USER_CLIENT) {
            UserSession *u = o;
            if (type == O_USER_SERVER) u->server_open = 0;
            else u->client_open = 0;
            wake_sync_waiters();   // a client waiting for its reply returns "session closed"
            us_put(u);
            ok = 1;
        } else if (type == O_PROCESS) {
            ok = 1;
        }
        if (ok) {
            g_h[i].type = O_FREE;
            g_h[i].obj = NULL;
        }
    }
    unlock();
    if (ipc) ipc_handle_closed(kind, ipc);
    return ok ? R_OK : R_BAD_HANDLE;
}

void kern_handle_close(uint32_t h) {
    if (handle_close(h)) rt_fatal("kern_handle_close(%#x): bad handle", h);
}

// bar325/bar326: TOTK_REWIND_SIGNAL_LOG - the condvar signal probe. A condvar signal (svc 0x1D) never
// writes the key address at wake, so run324's write watch could only prove nobody WRITES
// cv 0x5fefa1f14 - not whether the signaler 0x5c waits on ever fires. Run325 named the replay's
// signalers but its once-per-call line flooded on the timer thread and spent its cap early. The
// probe now dedupes per shape - (phase, caller, key, lr), the phase split into live (before the
// restore) and replay (after it) - so one run answers both halves: which shape signals 0x5c's cv
// in the live world, and whether that same shape ever fires again post-restore. A shape repeats
// at powers of two, so a once-per-frame signaler shows its cadence without flooding.
static int kern_signal_log_on(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("REWIND_SIGNAL_LOG", "0");
    return on;
}

// bar328: TOTK_REWIND_WAIT_LOG - the failed-wait probe's knob. See the svc 0x18 handler's capture:
// the list is printed only when the sig scan judges a listed handle invalid (R_BAD_HANDLE) - the
// bar327 pop faults' 0xE401 aborts named the error but never the MEASURED handles.
static int kern_wait_log_on(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("REWIND_WAIT_LOG", "0");
    return on;
}

// Hooks of the probe's condvar negative control.
volatile int kern_test_cv_old_order;
void (*volatile kern_test_cv_hook)(void);

static void cv_hook(void) {
    void (*h)(void) = kern_test_cv_hook;
    if (h) h();
}

int kern_svc(Cpu *c, uint32_t imm) {
    uint64_t *x = c->x;
    if (g_diag > 0 && tcur) tcur->dg_svc = imm;
    switch (imm) {
    case 0x08: {   // CreateThread(-> w1 handle; x1 entry, x2 arg, x3 stack top, w4 priority, w5 core)
        int prio = (int)x[4], core = (int)x[5];
        // PokiNative: the whole Horizon range (priority 0-63, core -3..3). TotK's 28-59 and 0-2 refused a thread Violet
        // creates, and the SDK aborted. Core 3 is the system core on hardware; here it runs on any game core. A
        // refusal is logged with its values.
        if (!x[1] || !x[3] || prio < 0 || prio > 63 || core < -3 || core > 3) {
            char d[128];
            rt_log("kernel: CreateThread refused: entry %s stack %#llx prio %d core %d",
                   ldr_describe(x[1], d, sizeof d), (unsigned long long)x[3], prio, core);
            x[0] = R_BAD_STATE;
            return 1;
        }
        if (prio < 28 || prio > 59 || core == 3) {
            static int32_t noted;
            if (plat_inc32(&noted) <= 8) {
                char d[128];
                rt_log("kernel: CreateThread outside TotK's range: entry %s prio %d core %d",
                       ldr_describe(x[1], d, sizeof d), prio, core);
            }
        }
        int on = core >= 0 && core < NCORE ? core : -1;
        RtThread *t = thr_new(prio, on >= 0 ? on : MAIN_CORE, on >= 0 ? 1ull << on : 7);
        t->entry = x[1];
        t->parent = tcur;   // the creator at creation time: the family tree's edge (the join hunts read it)
        t->arg = x[2];
        t->stack_top = x[3] & ~15ull;
        lock();
        thr_link(t);
        unlock();
        if (!plat_thread_spawn(thread_main, t, "guest", HOST_STACK)) rt_fatal("kernel: cannot start a guest thread");
        if (rt_trace & RT_TRACE_SVC) {
            char d[128];
            rt_log("CreateThread %#x entry %s stack %#llx prio %d core %d", t->handle,
                   ldr_describe(t->entry, d, sizeof d), (unsigned long long)t->stack_top, prio, core);
        }
        x[0] = R_OK;
        x[1] = t->handle;
        return 1;
    }
    case 0x09: {   // StartThread(w0)
        lock();
        RtThread *t = h_get((uint32_t)x[0], O_THREAD);
        if (t) {
            t->started = 1;
            plat_cond_signal(&t->cv);
        }
        unlock();
        x[0] = t ? R_OK : R_BAD_HANDLE;
        return 1;
    }
    case 0x0A: {   // ExitThread
        RtThread *t = cur(imm);
        if (t->fiber) {   // on a guest fiber: unwind from the thread's own context (kern_fiber_switch resumes it)
            t->exit_pending = 1;
            t->leaving = t->fiber;
            t->fiber = NULL;
            t->cur = t->cpu;
            plat_fiber_switch(t->base_fiber);
            rt_fatal("kernel: ExitThread on a fiber came back");
        }
        exit_now(t);
    }
    case 0x0B: {   // SleepThread(x0 ns); 0, -1, -2 yield
        int64_t ns = (int64_t)x[0];
        RtThread *t = cur(imm);
        if (ns > 0) {
            lock();
            core_put(t);
            t->need_core = 0;
            acct(t, S_SLEEP);
            t->wobj = (uint64_t)ns;
            t->nblk++;
            unlock();
            uint64_t t0 = kern_now_ns();
            sleep_ns(t, ns);
            uint64_t took = kern_now_ns() - t0;
            lock();
            t->sl_n++;
            t->sl_req += (uint64_t)ns;
            t->sl_act += took;
            core_take(t);
            unlock();
            return 1;
        }
        // Yield: hand the core to a waiting thread of equal or better priority.
        lock();
        int give = 0;
        int tp = prio_of(t);
        for (RtThread *w = g_core_wait; w && !give; w = w->cnext)
            give = t->cur_core >= 0 && core_allowed(w, t->cur_core) && prio_of(w) <= tp;
        if (give) {
            core_put(t);
            core_take(t);
        }
        unlock();
        if (!give) plat_yield();
        return 1;
    }
    case 0x0C: {   // GetThreadPriority(w1 handle -> w1)
        lock();
        RtThread *t = h_get((uint32_t)x[1], O_THREAD);
        x[0] = t ? R_OK : R_BAD_HANDLE;
        if (t) x[1] = (uint64_t)t->prio;
        unlock();
        return 1;
    }
    case 0x0D: {   // SetThreadPriority(w0 handle, w1 priority)
        if ((uint32_t)x[1] > 63) {   // PokiNative: the Horizon range, as in CreateThread
            x[0] = R_BAD_STATE;
            return 1;
        }
        lock();
        RtThread *t = h_get((uint32_t)x[0], O_THREAD);
        if (t) t->prio = (int)x[1];
        x[0] = t ? R_OK : R_BAD_HANDLE;
        unlock();
        return 1;
    }
    case 0x0E: {   // GetThreadCoreMask(w2 handle -> w1 core, x2 mask)
        lock();
        RtThread *t = h_get((uint32_t)x[2], O_THREAD);
        x[0] = t ? R_OK : R_BAD_HANDLE;
        if (t) {
            x[1] = (uint64_t)(uint32_t)t->core;
            x[2] = t->mask;
        }
        unlock();
        return 1;
    }
    case 0x0F: {   // SetThreadCoreMask(w0 handle, w1 ideal core, x2 mask): -1 process default, -2/-3 keep the ideal core
        lock();
        RtThread *t = h_get((uint32_t)x[0], O_THREAD);
        if (t) {
            int core = (int)x[1];
            if (core >= 0) t->core = core;
            else if (core == -1) t->core = MAIN_CORE;
            if (x[2]) t->mask = x[2];
            if (t == tcur && t->cur_core >= 0 && !core_allowed(t, t->cur_core)) {   // move off a forbidden core
                core_put(t);
                core_take(t);
            }
        }
        x[0] = t ? R_OK : R_BAD_HANDLE;
        unlock();
        return 1;
    }
    case 0x10: {   // GetCurrentProcessorNumber: the virtual core held
        RtThread *t = cur(imm);
        if (t->cur_core < 0 && cores_enabled() && core_lazy()) {   // TOTK_CORE_LAZY: from here on it needs its core
            lock();
            t->need_core = 1;
            uint64_t w0 = kern_now_ns();
            core_take(t);
            uint64_t w = kern_now_ns() - w0;
            g_lazy_take++;
            if (w > 20000) g_lazy_wait++, g_lazy_wait_ns += w;
            unlock();
        }
        x[0] = (uint64_t)(uint32_t)(t->cur_core >= 0 ? t->cur_core : t->core);
        t->nq++, t->nq_all++;
        return 1;
    }
    case 0x36: {   // SynchronizePreemptionState: the SDK's spin locks call it after clearing TLR+0x100 (disable_count)
                   // when TLR+0x102 (interrupt_flag) is set; rt_svc's checkpoint has already honoured a pending preempt
        RtThread *t = cur(imm);
        volatile uint16_t *flag = (volatile uint16_t *)(t->tlr + 0x102);
        __atomic_fetch_add(&g_sync36, 1, __ATOMIC_RELAXED);
        if (*flag) __atomic_fetch_add(&g_sync36_flag, 1, __ATOMIC_RELAXED);
        *flag = 0;
        ap_sync(t);
        x[0] = R_OK;
        return 1;
    }
    case 0x25: {   // GetThreadId(w1 handle -> x1)
        lock();
        RtThread *t = h_get((uint32_t)x[1], O_THREAD);
        x[0] = t ? R_OK : R_BAD_HANDLE;
        if (t) x[1] = t->id;
        unlock();
        return 1;
    }

    case 0x1A: {   // ArbitrateLock(w0 owner handle, x1 address, w2 tag)
        RtThread *t = cur(imm);
        uint64_t addr = x[1];
        uint32_t r = R_OK;
        if (lock_spin((uint32_t)x[0] | WAITERS_BIT, addr)) {   // the tag changed: the guest retries in user mode
            x[0] = R_OK;
            return 1;
        }
        lock();
        if (ld32(addr) == ((uint32_t)x[0] | WAITERS_BIT)) {
            t->waddr = addr;
            t->wtag = (uint32_t)x[2];
            t->wobj = (uint32_t)x[0];
            r = block(t, W_LOCK, -1);
        }
        unlock();
        x[0] = r;
        return 1;
    }
    case 0x1B:   // ArbitrateUnlock(x0 address)
        lock();
        lock_handoff(x[0]);
        unlock();
        x[0] = R_OK;
        return 1;
    case 0x1C: {   // WaitProcessWideKeyAtomic(x0 lock, x1 key, w2 tag, x3 timeout)
        // The key is set before the lock is released. The SDK's Signal reads the key in user mode and skips svc 0x1D
        // when it is 0, and user mode takes the lock without G: releasing first lets another thread take the lock,
        // change the condition, read key 0 and wake nobody, after which this thread waits forever (MNG threads.c
        // 439-446). Linking into the wait list happens in block, still holding G, so svc 0x1D cannot come between.
        RtThread *t = cur(imm);
        uint64_t addr = x[0], key = x[1];
        lock();
        if (key == 0x70047b0cc8ull && x[30] == 0x700537fb00ull) t->rw_periodic_worker = 1;
        if (!kern_test_cv_old_order) {
            st32(key, 1);
            t->wkey = key;
            t->waddr = addr;
            t->wtag = (uint32_t)x[2];
            lock_handoff(addr);
            cv_hook();
        } else {   // the probe's negative control: MNG's pre-fix order
            lock_handoff(addr);
            cv_hook();
            st32(key, 1);
            t->wkey = key;
            t->waddr = addr;
            t->wtag = (uint32_t)x[2];
        }
            t->wobj = key;
            uint32_t r;
            // bar311: under NO_NUDGE the wake debt stays unpaid - the consumer holds its captured
            // wait until the world's own producer re-signals (the stale-payload deref died on this
            // payment; the take is skipped, not consumed - the ledger stays untouched, and the next
            // restore's replay resets it anyway).
            if (!rewind_no_nudge() && rw_wake_debt_take(key, t->id)) {
                // The review of e12e8ea (the SDK contract decoded from the binary: the condvar
                // Wait/TimedWait wrappers assert "caller holds the cs" BEFORE the svc via the owner
                // check, and on success they do NOT re-lock - the mutex delivery is the kernel's
                // job; an infinite Wait has no contract-honest wake without the mutex, its owner
                // assert aborts the world). The logs239 watch verdict stands - the kernel word must
                // not be written from the heartbeat - but R_OK delivers no mutex. The contract-
                // honest payment for a FINITE timeout is R_TIMEOUT: the SDK's TimedWait then re-locks
                // through its own InternalCriticalSectionImplByHorizon::Enter (native CAS, the guest
                // maintains its own word/node state - the divergence-free outcome), returns false,
                // and the game's predicate loop re-checks (the debt shapes are signaled-world).
                // An INFINITE Wait cannot be honestly woken without the mutex: keep the old
                // acquire-or-park payment there (the kernel's contract job).
                t->woke = 0;
                if ((int64_t)x[3] >= 0) {
                    r = R_TIMEOUT;
                    rt_log("rewind: replay: the wake debt for key %#llx pays thread %#llx a timeout "
                           "(it re-registered late) - its TimedWait re-locks natively",
                           (unsigned long long)key, (unsigned long long)t->id);
                } else {
                    lock_acquire_for(t, addr, t->wtag);
                    t->woke = 0;   // lock_acquire_for's free path wake(self) left the flag set; clear it
                                   // under G so the thread's next real wait is not eaten by the stale flag
                    if (t->wkind == W_LOCK)   // the mutex was held: park in the lock-wait queue
                        r = block(t, W_LOCK, -1);
                    else
                        r = R_OK;
                    rt_log("rewind: replay: the wake debt for key %#llx is paid to thread %#llx "
                           "(infinite wait, the kernel acquires) - it re-registered late",
                           (unsigned long long)key, (unsigned long long)t->id);
                }
            } else
                r = block(t, W_CONDVAR, (int64_t)x[3]);   // on timeout user mode takes the lock itself
        unlock();
        // A retired local wait has no guest result. Preserve the saved call's x0.
        if (!t->cv_dispatch_call) x[0] = r;
        return 1;
    }
    case 0x1D: {   // SignalProcessWideKey(x0 key, w1 count; <= 0 all)
        uint64_t key = x[0];
        int cnt = (int)x[1], n = 0;
        lock();
        for (RtThread *w; (cnt <= 0 || n < cnt) && (w = pick(W_CONDVAR, key)); n++) lock_acquire_for(w, w->waddr, w->wtag);
        int left = 0;
        for (RtThread *w = g_wait; w && !left; w = w->next) left = w->wkind == W_CONDVAR && w->wkey == key;
        if (!left) st32(key, 0);
        unlock();
        // bar325/bar326: the signal probe - see kern_signal_log_on above. The log runs after the
        // unlock so a sleeping waiter the acquire just freed cannot delay it; the shape table is
        // the probe's own mutex, not G (the scan stays off the kernel lock).
        if (kern_signal_log_on()) {
            static PlatMutex slock = PLAT_MUTEX_INIT;
            static struct { uint64_t gid, key, lr; int replay; uint32_t hits; } seen[1024];
            static int nseen;
            int replay = rewind_replaying();
            uint32_t hits = 0;
            int fresh = 1;
            uint64_t gid = 0;
            uint32_t htid = 0;
            kern_rewind_self_ids(&gid, &htid);
            plat_mutex_lock(&slock);
            for (int i = 0; i < nseen; i++) {
                if (seen[i].gid == gid && seen[i].key == key && seen[i].lr == c->x[30] &&
                    seen[i].replay == replay) {
                    fresh = 0;
                    hits = ++seen[i].hits;
                    break;
                }
            }
            if (fresh && nseen < 1024)
                seen[nseen++] = (typeof(seen[0])){gid, key, c->x[30], replay, 1};
            plat_mutex_unlock(&slock);
            if (fresh || (hits & (hits - 1)) == 0) {   // a new shape, or its 2nd/4th/8th... repeat
                char where[160];
                rt_log("rewind: %s: the signal probe: thread guest %#llx signals key %#llx count %d - %d woken, "
                       "%d waiter(s) left%s (lr %s)",
                       replay ? "replay" : "live", (unsigned long long)gid, (unsigned long long)key, cnt, n, left,
                       fresh ? "" : (hits <= 256 ? " (again)" : " (still firing)"),
                       ldr_describe(c->x[30], where, sizeof where));
            }
        }
        x[0] = R_OK;
        return 1;
    }

    case 0x34: {   // WaitForAddress(x0 address, w1 type, w2 value, x3 timeout): 0 if less, 1 decrement if less, 2 if equal
        RtThread *t = cur(imm);
        uint64_t addr = x[0];
        int type = (int)x[1];
        int32_t val = (int32_t)x[2];
        if (type < 0 || type > 2) {
            x[0] = R_INVALID_ENUM;
            return 1;
        }
        lock();
        uint32_t r, v = ld32(addr);
        int ok = type == 2 ? (int32_t)v == val : (int32_t)v < val;
        if (ok && type == 1)
            while (!cas32(addr, &v, v - 1))
                if (!((int32_t)v < val)) {
                    ok = 0;
                    break;
                }
        if (!ok) r = R_BAD_STATE;
        else {
            t->waddr = addr;
            t->wobj = addr;
            r = block(t, W_ADDRESS, (int64_t)x[3]);
        }
        unlock();
        x[0] = r;
        return 1;
    }
    case 0x35: {   // SignalToAddress(x0 address, w1 type, w2 value, w3 count): 0 wake, 1 increment if equal,
                   // 2 if equal modify by the number of waiters
        uint64_t addr = x[0];
        int type = (int)x[1], cnt = (int)x[3];
        int32_t val = (int32_t)x[2];
        if (type < 0 || type > 2) {
            x[0] = R_INVALID_ENUM;
            return 1;
        }
        lock();
        int nw = 0;
        for (RtThread *w = g_wait; w; w = w->next) nw += w->wkind == W_ADDRESS && w->waddr == addr;
        uint32_t r = R_OK;
        if (type != 0) {
            int32_t nv = val + 1;
            if (type == 2) {
                if (cnt <= 0) nv = nw > 0 ? val - 1 : val + 1;
                else nv = nw == 0 ? val + 1 : nw <= cnt ? val - 1 : val;
            }
            uint32_t e = (uint32_t)val;
            if (!cas32(addr, &e, (uint32_t)nv)) r = R_BAD_STATE;
        }
        if (!r)
            for (int n = 0; cnt <= 0 || n < cnt; n++) {
                RtThread *w = pick(W_ADDRESS, addr);
                if (!w) break;
                wake(w, 0);
            }
        unlock();
        x[0] = r;
        return 1;
    }

    case 0x45: {   // CreateEvent(-> w1 writable, w2 readable)
        Event *e = calloc(1, sizeof *e);
        if (!e) rt_fatal("kernel: event allocation");
        e->refs = 2;
        lock();
        uint32_t hw = h_new(O_EVENT_W, e), hr = h_new(O_EVENT_R, e);
        unlock();
        x[0] = R_OK;
        x[1] = hw;
        x[2] = hr;
        return 1;
    }
    case 0x11: case 0x12: case 0x17: {   // SignalEvent(writable), ClearEvent(either end), ResetSignal(readable)
        uint32_t h = (uint32_t)x[0];
        uint32_t r = R_OK;
        lock();
        Event *e = imm == 0x11 ? h_peek(h, O_EVENT_W) : imm == 0x17 ? h_peek(h, O_EVENT_R)
                 : h_peek(h, O_EVENT_W) ? h_peek(h, O_EVENT_W) : h_peek(h, O_EVENT_R);
        if (!e) {
            r = imm == 0x17 && h_peek(h, O_THREAD) ? R_BAD_STATE : R_BAD_HANDLE;
            if (r == R_BAD_HANDLE) rt_log("kernel: event svc %#x: invalid handle %#x", imm, h);
        } else if (imm == 0x11) {
            e->signaled = 1;
            wake_sync_waiters_for(O_EVENT_R, e);   // the event's waiters only - a broadcast resets every join's age
        } else if (imm == 0x17 && !e->signaled) {
            r = R_BAD_STATE;
        } else {
            e->signaled = 0;
        }
        unlock();
        x[0] = r;
        return 1;
    }
    case 0x40: {   // CreateSession(w2 is light, x3 name -> w1 server, w2 client)
        if (x[2]) {
            x[0] = R_BAD_STATE;   // light sessions are not supported
            return 1;
        }
        UserSession *u = calloc(1, sizeof *u);
        if (!u) rt_fatal("kernel: session allocation");
        u->server_open = u->client_open = 1;
        lock();
        x[1] = h_new(O_USER_SERVER, u);
        x[2] = h_new(O_USER_CLIENT, u);
        unlock();
        x[0] = R_OK;
        return 1;
    }
    case 0x21: {   // SendSyncRequest(w0 handle) on a user session; host service sessions go on to ipc.c
        lock();
        UserSession *u = h_peek((uint32_t)x[0], O_USER_CLIENT);
        if (!u) {
            unlock();
            return 0;
        }
        RtThread *t = cur(imm);
        uint32_t *m = (uint32_t *)(uintptr_t)c->tpidrro;
        uint32_t r = R_OK;
        if (!u->server_open) r = KERN_R_SESSION_CLOSED;
        else if (u->pending || u->taken) r = R_BAD_STATE;   // one request in flight per session
        else {
            r = us_translate(u->msg, m);
            if (!r) {
                u->pending = 1;
                u->replied = 0;
                wake_sync_waiters_for(O_USER_SERVER, u);
                while (!u->replied && u->server_open) block(t, W_SYNC, -1);
                if (u->replied) memcpy(m, u->msg, sizeof u->msg);
                else r = KERN_R_SESSION_CLOSED;
                u->pending = u->taken = u->replied = 0;
            }
        }
        unlock();
        x[0] = r;
        return 1;
    }
    case 0x43: {   // ReplyAndReceive(x1 handles, w2 count, w3 reply target, x4 timeout -> w1 index)
        RtThread *t = cur(imm);
        const uint32_t *hs = (const uint32_t *)(uintptr_t)x[1];
        int n = (int)x[2];
        uint32_t target = (uint32_t)x[3];
        int64_t ns = (int64_t)x[4];
        uint32_t *m = (uint32_t *)(uintptr_t)c->tpidrro;
        if (n < 0 || n > 64 || (!hs && n)) {
            x[0] = R_BAD_STATE;
            return 1;
        }
        lock();
        uint32_t r = R_OK;
        int idx = -1;
        if (target) {
            UserSession *u = h_peek(target, O_USER_SERVER);
            if (!u) r = R_BAD_HANDLE;
            else if (u->taken && !u->replied) {
                memcpy(u->msg, m, sizeof u->msg);
                u->replied = 1;
                wake_sync_waiters_for(O_USER_SERVER, u);
            }
        }
        uint64_t start = kern_now_ns();
        while (!r) {
            for (int i = 0; i < n && idx < 0; i++) {
                UserSession *u = h_peek(hs[i], O_USER_SERVER);
                if (!u) {
                    r = R_BAD_HANDLE;
                    idx = i;
                } else if (!u->client_open && !u->pending) {
                    r = KERN_R_SESSION_CLOSED;
                    idx = i;
                } else if (u->pending && !u->taken) {
                    memcpy(m, u->msg, sizeof u->msg);
                    u->taken = 1;
                    idx = i;
                }
            }
            if (idx >= 0 || r) break;
            if (t->cancel) {
                t->cancel = 0;
                r = R_CANCELLED;
                break;
            }
            int64_t left = ns;
            if (ns > 0) {
                uint64_t spent = kern_now_ns() - start;
                if (spent >= (uint64_t)ns) {
                    r = R_TIMEOUT;
                    break;
                }
                left = ns - (int64_t)spent;
            }
            if (!n && !ns) {
                r = R_TIMEOUT;
                break;
            }
            if (block(t, W_SYNC, left) == R_TIMEOUT) {
                r = R_TIMEOUT;
                break;
            }
        }
        unlock();
        x[0] = r;
        x[1] = idx >= 0 ? (uint64_t)idx : 0;
        return 1;
    }
    case 0x18: {   // WaitSynchronization(-> w1 index; x1 handles, w2 count, x3 timeout)
        RtThread *t = cur(imm);
        const uint32_t *hs = (const uint32_t *)(uintptr_t)x[1];
        int n = (int)x[2];
        int64_t ns = (int64_t)x[3];
        if (n < 0 || n > 64 || (!hs && n)) {
            x[0] = R_BAD_STATE;
            return 1;
        }
        // bar328: TOTK_REWIND_WAIT_LOG - the failed-wait probe. The abort printer (svc.c) shows only
        // the caller's registers once the abort unwound them, so bar327's 0xE401 pop faults named the
        // error class but never the MEASURED handle list the sig scan judged. Capture the list here,
        // print it after the unlock: the next run reads which ThreadType slot the reborn world's
        // CreateThread built its post-create wait on (a zeroed/dangling start-event handle is the
        // kernel.c 0x1b0-class suspect). Rare by construction - a R_BAD_HANDLE wait is a dying guest
        // thread's last call - but cap it anyway.
        uint32_t probe_hs[8];
        int probe_n = n < 8 ? n : (n > 0 ? 8 : 0);
        if (probe_n)
            for (int i = 0; i < probe_n; i++) probe_hs[i] = hs[i];
        uint64_t start = kern_now_ns();
        uint32_t r;
        int idx = -1;
        int probe_bad_i = -1;   // bar328: the slot the sig scan judged invalid (kept for the post-unlock log)
        lock();
        g_sync_calls++;
        for (;;) {
            if (t->cancel) {
                t->cancel = 0;
                r = R_CANCELLED;
                break;
            }
            int bad = 0;
            for (int i = 0; i < n && idx < 0; i++) {
                if (sig_obj(hs[i], &bad)) idx = i;
                if (bad && probe_bad_i < 0) probe_bad_i = i;   // bar328: the slot judged invalid
            }
            if (bad) {
                r = R_BAD_HANDLE;
                break;
            }
            if (idx >= 0) {
                r = R_OK;
                break;
            }
            int64_t left = ns;
            if (ns > 0) {
                uint64_t spent = kern_now_ns() - start;
                if (spent >= (uint64_t)ns) {
                    r = R_TIMEOUT;
                    break;
                }
                left = ns - (int64_t)spent;
            }
            t->wobj = n ? hs[0] | (uint64_t)n << 32 : 0;
            g_sync_blocks++;
            if (block_sync(t, left, hs, n) == R_TIMEOUT) {
                r = R_TIMEOUT;
                break;
            }
        }
        unlock();
        // bar328: the failed-wait probe - see kern_wait_log_on above. Printed after the unlock so a
        // wedged kernel lock never delays the sampler, and only on the error the pop faults die on:
        // the MEASURED handle list the sig scan judged, with the slot it failed on.
        if (kern_wait_log_on() && r == R_BAD_HANDLE) {
            static uint32_t cap;
            if (cap < 64) {
                cap++;
                char hs_txt[9 * 8 + 1];
                size_t u = 0;
                for (int i = 0; i < probe_n && u < sizeof hs_txt - 1; i++)
                    u += (size_t)snprintf(hs_txt + u, sizeof hs_txt - u, "%s%#x", i ? " " : "", probe_hs[i]);
                hs_txt[u < sizeof hs_txt ? u : sizeof hs_txt - 1] = 0;
                rt_log("kernel: the failed-wait probe: svc 0x18 listed %d handle(s) [%s] - slot %d is "
                       "invalid (count %d, thread %#x)",
                       n, hs_txt, probe_bad_i, n, t->handle);
            }
        }
        x[0] = r;
        x[1] = idx >= 0 ? (uint64_t)idx : 0;
        return 1;
    }
    case 0x19: {   // CancelSynchronization(w0 thread)
        lock();
        RtThread *t = h_get((uint32_t)x[0], O_THREAD);
        if (t) {
            t->cancel = 1;
            if (t->wkind == W_SYNC) wake(t, (uint32_t)-1);
        }
        unlock();
        x[0] = t ? R_OK : R_BAD_HANDLE;
        return 1;
    }
    case 0x16:   // CloseHandle(w0)
        x[0] = handle_close((uint32_t)x[0]);
        return 1;
    }
    return 0;
}

// ---- handles and events for host services (ipc.c and the service overrides)
uint32_t kern_handle_new(int kind, void *obj) {
    if (kind != KERN_SESSION && kind != KERN_TMEM) rt_fatal("kern_handle_new: kind %d", kind);
    lock();
    uint32_t h = h_new(kind, obj);
    unlock();
    return h;
}

void *kern_handle_get(uint32_t h, int kind) {
    lock();
    void *o = h_peek(h, kind);
    unlock();
    return o;
}

uint32_t kern_event_new(void) {
    Event *e = calloc(1, sizeof *e);
    if (!e) rt_fatal("kernel: event allocation");
    e->refs = 1;
    lock();
    uint32_t hw = h_new(O_EVENT_W, e);
    unlock();
    return hw;
}

// Copy-handle transfer of the readable end: each call gives the client its own handle to the same event.
uint32_t kern_event_readable(uint32_t hw) {
    lock();
    Event *e = h_peek(hw, O_EVENT_W);
    if (!e) rt_fatal("kern_event_readable: %#x is not a writable event handle", hw);
    e->refs++;
    uint32_t hr = h_new(O_EVENT_R, e);
    unlock();
    return hr;
}

void kern_event_signal(uint32_t hw) {
    lock();
    Event *e = h_peek(hw, O_EVENT_W);
    if (!e) rt_fatal("kern_event_signal: %#x is not a writable event handle", hw);
    e->signaled = 1;
    wake_sync_waiters_for(O_EVENT_R, e);   // the event's waiters only (logs167: the broadcast herd)
    unlock();
}

// System events of host services: the SDK's own nn::os::CreateSystemEvent creates the kernel event (SVC 0x45) on a
// guest thread; the writable handle is kept, so any thread (host audio tick included) can signal it later.
static struct { uint64_t ev; uint32_t wh; } g_se[512];
static int g_nse;
static PlatMutex g_se_lock = PLAT_MUTEX_INIT;

static uint32_t se_find(uint64_t ev) {
    plat_mutex_lock_shared(&g_se_lock);
    uint32_t wh = 0;
    for (int i = 0; i < g_nse && !wh; i++)
        if (g_se[i].ev == ev) wh = g_se[i].wh;
    plat_mutex_unlock_shared(&g_se_lock);
    return wh;
}

void kern_bind_system_event(Cpu *c, uint64_t ev, int autoclear) {
    if (se_find(ev)) return;
    if (!tcur || !c) rt_fatal("kern_bind_system_event(%#llx) on a host thread", (unsigned long long)ev);
    static uint64_t create, getw;
    if (!create) {
        create = ldr_symbol("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
        getw = ldr_symbol("_ZN2nn2os30GetWritableHandleOfSystemEventEPKNS0_15SystemEventTypeE");
        if (!create || !getw) rt_fatal("kern_bind_system_event: the SDK's system event functions are not loaded");
    }
    uint32_t r = (uint32_t)rt_call(c, create, 3, ev, (uint64_t)(autoclear ? 1 : 0), (uint64_t)1);
    if (r) rt_fatal("kern_bind_system_event: CreateSystemEvent(%#llx) failed %#x", (unsigned long long)ev, r);
    uint32_t wh = (uint32_t)rt_call(c, getw, 1, ev);
    plat_mutex_lock(&g_se_lock);
    if (g_nse == (int)(sizeof g_se / sizeof *g_se)) rt_fatal("kern_bind_system_event: table full");
    g_se[g_nse].ev = ev;
    g_se[g_nse++].wh = wh;
    plat_mutex_unlock(&g_se_lock);
}

// An event not bound yet is bound on the spot with manual clear, which needs a guest thread.
void kern_signal_system_event(uint64_t ev) {
    uint32_t wh = se_find(ev);
    if (!wh) {
        kern_bind_system_event(kern_cpu(), ev, 0);
        wh = se_find(ev);
    }
    kern_event_signal(wh);
}

// ---- fibers
// The SDK switches fibers by swapping register context, which breaks "RET = C return". Each guest fiber gets a host
// fiber (own 256 MiB reserved host stack) and its own Cpu, so a suspended fiber's registers and host frames stay
// untouched while others run, and a fiber may resume on another thread. A switch carries the thread state (TLR, TLS
// pointer, FPCR/FPSR) over to the target's Cpu and clears the exclusive monitor.
enum { F_NEW, F_STARTED, F_DONE };
struct Fiber {
    uint64_t addr, func, arg, stack, size;
    Cpu *cpu;
    PlatFiber *host;
    int state;
    int reborn;                // capture v4: fiber_main dispatches the restored Cpu instead of the entry
    volatile int running;
};
static Fiber *g_fibers[FIBER_MAX];
static PlatMutex g_fiber_lock = PLAT_MUTEX_INIT;

static Fiber *fiber_find(uint64_t addr) {
    Fiber *f = NULL;
    plat_mutex_lock_shared(&g_fiber_lock);
    for (int i = 0; i < FIBER_MAX && !f; i++)
        if (g_fibers[i] && g_fibers[i]->addr == addr) f = g_fibers[i];
    plat_mutex_unlock_shared(&g_fiber_lock);
    return f;
}

// ---- capture v4: the fibers' saved contexts. A reborn thread switching to a mid-execution fiber must find
// the fiber's arm-time saved Cpu, not the local boot's stale one - the game's fiber pool carries the job
// queue's continuations, and a stale resume runs logo-era code over the restored world. Recorded at the
// arm's phase-1 park (the owners are parked or blocked, the saved Cpus are stable); the section rides the
// end of threads.bin. Two-pass like the thread records: buf NULL queries the size.
uint64_t kern_rewind_capture_fibers(void *buf, uint64_t cap) {
    plat_mutex_lock(&g_fiber_lock);
    uint64_t need = 16;
    for (int i = 0; i < FIBER_MAX; i++) {
        const Fiber *f = g_fibers[i];
        if (f && f->state != F_NEW) need += 32 + sizeof(Cpu);
    }
    if (!buf) {
        plat_mutex_unlock(&g_fiber_lock);
        return need;
    }
    if (need > cap) {
        if (need > 16) rt_log("rewind: the fiber capture does not fit (%llu needed, %llu cap) - the fiber "
                              "section is omitted",
                              (unsigned long long)need, (unsigned long long)cap);
        plat_mutex_unlock(&g_fiber_lock);
        return 0;
    }
    uint64_t *w = buf, count = 0;
    *w++ = RW_FIBERS_MAGIC;
    uint64_t *count_at = w++;
    for (int i = 0; i < FIBER_MAX; i++) {
        const Fiber *f = g_fibers[i];
        if (!f || f->state == F_NEW) continue;
        *w++ = f->addr;
        *w++ = (uint64_t)f->state;
        *w++ = (uint64_t)f->running;
        *w++ = sizeof(Cpu);
        memcpy(w, f->cpu, sizeof(Cpu));
        w = (uint64_t *)((uint8_t *)w + sizeof(Cpu));
        count++;
    }
    *count_at = count;
    plat_mutex_unlock(&g_fiber_lock);
    return need;
}

// The write-back before the release: every captured fiber that exists locally gets its arm-time saved Cpu,
// state and running flag back. A fiber the local boot never initialized (F_NEW here, started on the Deck)
// also takes the reborn flag: its host fiber has never activated, so its first switch enters fiber_main,
// which then dispatches the captured Cpu instead of restarting the entry function. A fiber whose local
// state already ran keeps its own host-fiber context - its suspension point is the same wait site the
// capture caught, so the context resumes coherently over the restored Cpu. A fiber the capture knows but
// the local kernel never initialized is skipped and named. Returns the restored count.
int kern_rewind_restore_fibers(const void *buf, uint64_t bytes) {
    if (!buf || bytes < 16) return 0;
    const uint64_t *r = buf;
    if (*r++ != RW_FIBERS_MAGIC) return 0;
    uint64_t count = *r++;
    if (16 + count * (32 + sizeof(Cpu)) > bytes) {
        rt_log("rewind: the fiber section is truncated (%llu fibers claimed)", (unsigned long long)count);
        return 0;
    }
    int done = 0, skipped = 0;
    plat_mutex_lock(&g_fiber_lock);
    for (uint64_t i = 0; i < count; i++) {
        uint64_t addr = *r++, state = *r++, running = *r++, cpu_bytes = *r++;
        const Cpu *rc = (const Cpu *)r;
        r = (const uint64_t *)((const uint8_t *)r + cpu_bytes);
        Fiber *f = fiber_find(addr);
        if (!f) {
            rt_log("rewind: the fiber %#llx has no local object - its continuation cannot resume here",
                   (unsigned long long)addr);
            skipped++;
            continue;
        }
        if (f->state == F_DONE || (f->state != F_NEW && (int)state != f->state)) {
            rt_log("rewind: the fiber %#llx's local state %d does not match the capture's %llu - skipped",
                   (unsigned long long)addr, f->state, (unsigned long long)state);
            skipped++;
            continue;
        }
        *f->cpu = *rc;
        kern_rewind_sanitize_cpu(rc);
        // The captured Cpu's sp is the Deck's host fiber-stack address in a cross-machine replay -
        // not reserved by this build (run 75 FATAL-2: the first dispatch's prologue spill wrote
        // 0x7f6766..., "free (not reserved by us)"). The fiber stack is this build's own; the dispatch
        // re-creates the lift-chain frames on it, and the guest frames live in the restored span.
        // F_NEW's re-init in fiber_switch_to would reset the state machinery, so F_STARTED fibers get
        // the top here instead - but ONLY when the captured sp is foreign: a same-process recapture
        // (the V4 rewind) carries this build's own sp inside the fiber stack, and it stays valid.
        if (f->cpu->sp < f->stack || f->cpu->sp >= f->stack + f->size)
            f->cpu->sp = (f->stack + f->size) & ~15ull;
        f->state = (int)state;
        f->running = (int)running;
        if (f->state == F_STARTED) f->reborn = 1;   // the first switch dispatches the captured Cpu
        done++;
    }
    plat_mutex_unlock(&g_fiber_lock);
    if (skipped) rt_log("rewind: restored %d fibers, skipped %d", done, skipped);
    return done;
}

// ---- P1 v2: the kernel-object section. The reborn threads re-enter their SVC waits themselves (the
// interrupted-SVC re-run shape of their captured Cpus), so the waits re-register mechanically - what must
// match is the OBJECT STATE those waits resolve against: an event the captured world had signaled, a user
// session mid-request. The local kernel's objects are the fresh boot's; this section reconciles them.
// Host-service sessions (IpcSession) and transfer memories are report-only: their service state is deep
// host C and the local boot's own instances stand in their place.

// G held. The section: {'RWK1', count} + per object one RwKernelRec. One record per unique object: events
// at their writable end (the readable end's handle rides h2), user sessions at their server end; host-service
// sessions and transfer memories one record per handle (report-only). Threads and the process are skipped -
// the thread records carry the threads.
// P1 (A): the wait-state section ('RWW1'): every thread currently blocked in the kernel's wait list
// with the fields its wake needs - the restore replays the exact svc-0x1D/0x35 wake shapes against the
// reborn waiters instead of blanket-nudging. Caller holds the kernel lock (called from
// kern_rewind_capture_threads); the buf-NULL call queries the size.
static uint64_t rw_waits_section_locked(void *buf, uint64_t cap) {
    uint64_t need = 2 * 8;
    for (RtThread *t = g_wait; t; t = t->next) need += sizeof(RwWaitRec);
    if (!buf) return need > 16 ? need : 0;
    if (need > cap) return 0;
    uint64_t *w = buf;
    *w++ = RW_WAITS_MAGIC;
    uint64_t *count_at = w++;
    uint64_t count = 0;
    for (RtThread *t = g_wait; t; t = t->next) {
        *w++ = t->id;
        *w++ = (uint64_t)t->wkind;
        *w++ = t->waddr;
        *w++ = t->wkey;
        *w++ = (uint64_t)t->wtag | (uint64_t)t->wres << 32;
        *w++ = t->wseq;
        *w++ = t->wobj;
        *w++ = t->parent ? t->parent->id : 0;
        count++;
    }
    *count_at = count;
    return (uint64_t)((uint8_t *)w - (uint8_t *)buf);
}

// P1 (A): the captured wait-state replay. The blanket condvar nudge wakes whatever happens to be
// registered at that instant and covers only condvars; the capture knows exactly which keys and
// addresses had waiters - replay those wakes in the captured shapes (the svc-0x1D condvar wake per
// key, the svc-0x35 type-0 group wake per address) so a signal the capture consumed reaches the
// reborn waiter deterministically. The captured records only NAME the key/address; the wakes hit
// the LIVE re-registered waiters (matched-blocked threads never left the wait list, born threads
// re-register when their re-dispatch re-issues the SVC - for those the blanket nudge stays the
// fallback). One replay per distinct key/address. Returns the count woken.
// P1 (A): the captured wait-state replay. The blanket condvar nudge wakes whatever happens to be
// registered at that instant and covers only condvars; the capture knows exactly which keys and
// addresses had waiters - replay those wakes in the captured shapes (the svc-0x1D condvar wake per
// key, the svc-0x35 type-0 group wake per address) so a signal the capture consumed reaches the
// reborn waiter deterministically. The captured records only NAME the key/address; the wakes hit
// the LIVE re-registered waiters (matched-blocked threads never left the wait list, born threads
// re-register when their re-dispatch re-issues the SVC - for those the blanket nudge stays the
// fallback). One replay per distinct key/address. Returns the count woken.
//
// The wake-debt ledger (logs161/run 155): the replay fires ONCE, before the born threads re-dispatch
// and re-issue their SVCs - a captured waiter that re-registers LATER misses its wake forever (the
// Deck's frame-boundary F5 froze exactly there: the main was captured mid-CV-wait, its key's wake
// went to nobody - the readout's "23 keys - 22 wakes" gap - and the world starved). When a replayed
// wake finds no live waiter, the wake is recorded as a debt on the key; the next thread that
// re-registers on that key collects it in the captured wake's shape. Address debts stay open until
// a capture shows them (both RWW1 captures so far: 0 addresses).
#define RW_WAKE_DEBT_N 64
static struct { uint64_t key, n, born; uint64_t ids[8]; int nids; } rw_wake_debt[RW_WAKE_DEBT_N];
static int rw_wake_debt_n;
static void rw_wake_debt_add(uint64_t key, uint64_t n, const uint64_t *ids, int nids) {
    if (!key) return;
    for (int i = 0; i < rw_wake_debt_n; i++)
        if (rw_wake_debt[i].key == key) {
            rw_wake_debt[i].n += n;
            if (!rw_wake_debt[i].born) rw_wake_debt[i].born = kern_now_ns();
            for (int j = 0; j < nids && rw_wake_debt[i].nids < 8; j++) {
                int have = 0;
                for (int k = 0; k < rw_wake_debt[i].nids && !have; k++)
                    have = rw_wake_debt[i].ids[k] == ids[j];
                if (!have) rw_wake_debt[i].ids[rw_wake_debt[i].nids++] = ids[j];
            }
            return;
        }
    if (rw_wake_debt_n < RW_WAKE_DEBT_N) {
        rw_wake_debt[rw_wake_debt_n].key = key;
        rw_wake_debt[rw_wake_debt_n].n = n;
        rw_wake_debt[rw_wake_debt_n].born = kern_now_ns();
        rw_wake_debt[rw_wake_debt_n].nids = 0;
        for (int j = 0; j < nids && rw_wake_debt[rw_wake_debt_n].nids < 8; j++)
            rw_wake_debt[rw_wake_debt_n].ids[rw_wake_debt[rw_wake_debt_n].nids++] = ids[j];
        rw_wake_debt_n++;
    } else {
        // The cap dropped the key silently (review: the ledger's race class) - say so once per key.
        rt_log("rewind: replay: the wake-debt ledger is full (%d) - key %#llx's %llu wake(s) stay unpaid",
               RW_WAKE_DEBT_N, (unsigned long long)key, (unsigned long long)n);
    }
}
// The debt prefers the CAPTURED waiter: a different thread re-registering on the same key does not
// collect a wake the captured waiter never saw (the misattribution class - the wrong worker proceeds
// on a condition it never saw, the captured waiter still sleeps). BUT the replay shapes run on the
// blanket nudge as the safety net (run 68): a captured waiter whose continuation never re-registers
// would strand the key's whole consumer chain - run 182 (the strict id gate) stalled rewind2's
// presenter at its FIRST present, the misattributed payment was load-bearing there. Policy: the
// captured id pays strictly; a non-captured re-registrar pays only once the debt's age dwarfs a
// heartbeat window (20 s) - the debt becomes transferable, logged as such.
static int rw_wake_debt_take(uint64_t key, uint64_t id) {
    int loose = -1;
    for (int i = 0; i < rw_wake_debt_n; i++) {
        if (rw_wake_debt[i].key != key || !rw_wake_debt[i].n) continue;
        if (!rw_wake_debt[i].nids) { rw_wake_debt[i].n--; return 1; }   // no captured ids: the old shape
        if (loose < 0) loose = i;
        int hit = 0;
        for (int k = 0; k < rw_wake_debt[i].nids && !hit; k++) hit = rw_wake_debt[i].ids[k] == id;
        if (hit) { rw_wake_debt[i].n--; return 1; }   // the captured waiter itself re-registered
    }
    if (loose >= 0) {
        uint64_t now = kern_now_ns();
        if (rw_wake_debt[loose].born && now > rw_wake_debt[loose].born &&
            now - rw_wake_debt[loose].born > 20ull * 1000000000ull) {
            rw_wake_debt[loose].n--;
            rt_log("rewind: replay: the wake debt for key %#llx transfers to thread %#llx - the "
                   "captured waiter %#llx never re-registered",
                   (unsigned long long)key, (unsigned long long)id,
                   (unsigned long long)rw_wake_debt[loose].ids[0]);
            return 1;
        }
    }
    return 0;
}

// Reconcile the live wait queue while the world is still parked. The
// captured mutex, key and owner must agree with the restored SVC arguments.
void kern_rewind_bind_waits(const void *buf, uint64_t bytes) {
    const uint64_t *h = buf;
    if (!h || bytes < 16 || h[0] != RW_WAITS_MAGIC || h[1] > 8192 ||
        h[1] > (bytes - 16) / sizeof(RwWaitRec)) return;
    const RwWaitRec *recs = (const RwWaitRec *)(h + 2);
    int bound = 0, moved = 0;
    lock();
    for (RtThread *t = g_wait, *next; t; t = next) {
        next = t->next;
        if (!t->cv_pending || t->rw_hold || !t->rw_rec || t->wkind != W_CONDVAR) continue;
        if (t->cv_dispatch_call) {
            for (uint64_t i = 0; i < h[1]; ++i)
                if (recs[i].id == t->id) rt_fatal("rewind: saved call conflicts with a saved wait");
            rt_log("rewind: retiring local wait for saved call on thread %#llx", (unsigned long long)t->id);
            wake(t, R_OK);
            continue;
        }
        for (uint64_t i = 0; i < h[1]; ++i) {
            const RwWaitRec *w = &recs[i];
            const Cpu *c = t->cur;
            if (w->id != t->id) continue;
            if (w->wkind != W_CONDVAR || !w->waddr || !w->wkey || w->wobj != w->wkey ||
                c->x[0] != w->waddr || c->x[1] != w->wkey || t->handle != (uint32_t)c->x[2] ||
                t->handle != (uint32_t)w->wtag_wres || (t->cond_ns < 0) != ((int64_t)c->x[3] < 0))
                break;
            ++bound;
            moved += t->waddr != w->waddr || t->wkey != w->wkey;
            t->waddr = w->waddr;
            t->wobj = t->wkey = w->wkey;
            t->wtag = t->handle;
            t->wseq = w->wseq;
            if (g_wseq < t->wseq) g_wseq = t->wseq;
            break;
        }
    }
    unlock();
    rt_log("rewind: restored %d condition waits, moved %d", bound, moved);
}

uint64_t kern_rewind_replay_waits(const void *buf, uint64_t bytes) {
    if (!buf || bytes < 16) return 0;
    const uint64_t *r = buf;
    if (r[0] != RW_WAITS_MAGIC) return 0;
    lock();   // the ledger reset rides G: the svc-0x1C waiters take and add under the same lock
    rw_wake_debt_n = 0;   // the ledger is per restore
    unlock();
    uint64_t count = r[1];
    if (count > 8192 || 16 + count * sizeof(RwWaitRec) > bytes) {
        rt_log("rewind: replay: the wait-state section is malformed - the blanket nudge stands in");
        return 0;
    }
    const RwWaitRec *recs = (const RwWaitRec *)(r + 2);
    uint64_t woken = 0, keys = 0, addrs = 0;
    uint64_t woke_id[128];   // the census: which ids this replay delivered (rewind telemetry)
    int woke_n = 0;
    // THE CENSUS (telemetry only - the 314h/i/j falsification follow-up): all 23 captured
    // waiters were live within 100 ms yet only 10-11 of 23 keys delivered, so the reborn
    // waiters must re-register on re-computed condvar addresses. Snapshot the live waiters
    // before the delivery and name, per captured key, whose captured ids sit on that key,
    // wait elsewhere, or are not registered yet - the input the cure (an id-keyed wake) needs.
    uint64_t cg_id[256], cg_key[256];
    int cg_n = 0, cg_live = 0;
    lock();
    for (RtThread *t = g_wait; t; t = t->next) {
        if (t->wkind != W_CONDVAR) continue;
        cg_live++;
        if (cg_n < (int)(sizeof cg_id / sizeof *cg_id)) {
            cg_id[cg_n] = t->id;
            cg_key[cg_n] = t->wkey;
            cg_n++;
        }
    }
    unlock();
    int on_key = 0, rekeyed = 0, late = 0;
    for (uint64_t i = 0; i < count; i++) {
        const RwWaitRec *w = &recs[i];
        if (w->wkind != W_CONDVAR) continue;
        int dup = 0;
        for (uint64_t j = 0; j < i && !dup; j++)
            dup = recs[j].wkind == W_CONDVAR && recs[j].wkey == w->wkey;
        if (dup) continue;
        for (uint64_t j = i; j < count; j++) {
            if (recs[j].wkind != W_CONDVAR || recs[j].wkey != w->wkey) continue;
            int found = 0;
            for (int k = 0; k < cg_n; k++) {
                if (cg_id[k] != recs[j].id) continue;
                found = 1;
                if (cg_key[k] == w->wkey) on_key++;
                else {
                    rekeyed++;
                    rt_log("rewind: playback census: the captured id %#llx waits RE-KEYED on "
                           "%#llx (its captured key %#llx)",
                           (unsigned long long)cg_id[k], (unsigned long long)cg_key[k],
                           (unsigned long long)w->wkey);
                }
                break;
            }
            if (!found) late++;
        }
    }
    rt_log("rewind: playback census: %d live condvar waiter(s) at the replay; the captured ids: "
           "%d on their captured key(s), %d re-keyed, %d not back yet",
           cg_live, on_key, rekeyed, late);
    // bar332 (option A, L2): under TOTK_REWIND_STAGGER the delivery walks the capture's
    // registration order: the file stores the g_wait LIFO (wseq-DESC), and the captured
    // world's pick() read wseq-ASC - so the walk runs backwards. The distinct-key dup test
    // keeps the walk-order PREFIX (a record whose key the walk already delivered skips - the
    // visited side is j>i under the knob, j<i otherwise, exactly the records ahead of it in
    // walk order); the waiter-count and the debt-id scans read the whole array instead, the
    // first record seen owning its duplicates - so the control path's values are unchanged.
    int stag = rewind_stagger();
    for (uint64_t ii = 0; ii < count; ii++) {
        const uint64_t i = stag ? count - 1 - ii : ii;
        const RwWaitRec *w = &recs[i];
        if (w->wkind == W_CONDVAR) {
            int dup = 0;
            for (uint64_t j = stag ? i + 1 : 0; j < (stag ? count : i) && !dup; j++)
                dup = recs[j].wkind == W_CONDVAR && recs[j].wkey == w->wkey;
            if (dup) continue;
            keys++;
            uint64_t captured = 0;   // this record plus its duplicates: the captured waiter count
            for (uint64_t j = 0; j < count; j++)
                if (recs[j].wkind == W_CONDVAR && recs[j].wkey == w->wkey) captured++;
            lock();
            RtThread *lw;
            while ((lw = pick(W_CONDVAR, w->wkey))) {   // the svc-0x1D shape: every waiter on the key
                lock_acquire_for(lw, lw->waddr, lw->wtag);
                woken++;
                if (woke_n < (int)(sizeof woke_id / sizeof *woke_id)) woke_id[woke_n++] = lw->id;
            }
            int left = 0;
            for (RtThread *s = g_wait; s && !left; s = s->next)
                left = s->wkind == W_CONDVAR && s->wkey == w->wkey;
            if (!left) {
                st32(w->wkey, 0);   // the signal is fully consumed - the handler's own clear
                // The captured waiters' ids ride into the debt: only a matching id pays (the
                // misattribution class - the wrong thread must not collect the captured wake).
                uint64_t ids[8];
                int nids = 0;
                for (uint64_t j = 0; j < count && nids < 8; j++)
                    if (recs[j].wkind == W_CONDVAR && recs[j].wkey == w->wkey) {
                        int have = 0;
                        for (int k = 0; k < nids && !have; k++) have = ids[k] == recs[j].id;
                        if (!have) ids[nids++] = recs[j].id;
                    }
                rw_wake_debt_add(w->wkey, captured, ids, nids);   // no live recipient: the wake is owed
            }
            unlock();
        } else if (w->wkind == W_ADDRESS) {
            int dup = 0;   // the same walk-order prefix rule as the condvar keys
            for (uint64_t j = stag ? i + 1 : 0; j < (stag ? count : i) && !dup; j++)
                dup = recs[j].wkind == W_ADDRESS && recs[j].waddr == w->waddr;
            if (dup) continue;
            addrs++;
            lock();
            for (;;) {   // the svc-0x35 type-0 shape: the group wake
                RtThread *lw = pick(W_ADDRESS, w->waddr);
                if (!lw) break;
                wake(lw, 0);
                woken++;
            }
            unlock();
        }
        // W_LOCK/W_SYNC waiters ride their own machinery (the lock handoff, the spin watch).
    }
    rt_log("rewind: replay: the captured waits replayed: %llu condvar key(s), %llu address(es) - %llu wake(s)",
           (unsigned long long)keys, (unsigned long long)addrs, (unsigned long long)woken);
    for (int i = 0; i < woke_n; i += 8) {   // the census tail: who collected (the id-keyed cure's input)
        char ids[128];
        int p = 0;
        for (int k = i; k < woke_n && k < i + 8; k++)
            p += snprintf(ids + p, sizeof ids - p, "%s%#llx", k > i ? " " : "",
                          (unsigned long long)woke_id[k]);
        rt_log("rewind: playback census: delivered to id(s) %s", ids);
    }
    return woken;
}

static uint64_t rw_kernel_section_locked(void *buf, uint64_t cap) {
    uint64_t need = 2 * 8;
    for (int i = 1; i < MAX_H; i++) {
        int ty = g_h[i].type;
        if (!ty || ty == O_THREAD || ty == O_PROCESS) continue;
        if (ty == O_EVENT_R || ty == O_USER_CLIENT) continue;
        need += sizeof(RwKernelRec);
    }
    if (!buf) return need > 16 ? need : 0;
    if (need > cap) return 0;
    uint64_t *w = buf;
    *w++ = RW_KERNELS_MAGIC;
    uint64_t *count_at = w++;
    uint64_t count = 0;
    for (int i = 1; i < MAX_H; i++) {
        int ty = g_h[i].type;
        if (!ty || ty == O_THREAD || ty == O_PROCESS) continue;
        if (ty == O_EVENT_R || ty == O_USER_CLIENT) continue;
        RwKernelRec rec = {0};
        if (ty == O_EVENT_W) {
            Event *e = g_h[i].obj;
            uint32_t hr = 0;
            for (int j = 1; j < MAX_H; j++)   // the readable end: the sibling handle to the same object
                if (g_h[j].type == O_EVENT_R && g_h[j].obj == e) {
                    hr = 0x1000u + (uint32_t)j;
                    break;
                }
            rec = (RwKernelRec){1, 0x1000u + (uint32_t)i, hr, (uint64_t)e->signaled, (uint64_t)e->refs, 0, 0, 0};
        } else if (ty == O_USER_SERVER) {
            UserSession *u = g_h[i].obj;
            rec = (RwKernelRec){2, 0x1000u + (uint32_t)i, 0, (uint64_t)u->server_open, (uint64_t)u->client_open,
                                (uint64_t)u->pending, ((uint64_t)u->taken << 32) | (uint64_t)u->replied, 0};
        } else if (ty == O_SESSION || ty == O_TMEM) {
            rec = (RwKernelRec){ty == O_SESSION ? 3 : 4, 0x1000u + (uint32_t)i, 0, 0, 0, 0, 0, 0};
        } else {
            continue;
        }
        *w++ = rec.kind;
        *w++ = rec.h1;
        *w++ = rec.h2;
        *w++ = rec.a;
        *w++ = rec.b;
        *w++ = rec.c;
        *w++ = rec.d;
        *w++ = 0;
        count++;
    }
    *count_at = count;
    return (uint64_t)((uint8_t *)w - (uint8_t *)buf);
}

int kern_rewind_restore_kernel(const void *buf, uint64_t bytes) {
    if (!buf || bytes < 16) return 0;
    const uint64_t *r = buf;
    if (*r++ != RW_KERNELS_MAGIC) return 0;
    uint64_t count = *r++;
    if (16 + count * sizeof(RwKernelRec) > bytes) {
        rt_log("rewind: the kernel-object section is truncated (%llu object(s) claimed)",
               (unsigned long long)count);
        return 0;
    }
    int applied = 0, named = 0, events = 0, sessions = 0;
    lock();
    for (uint64_t k = 0; k < count; k++) {
        uint64_t kind = *r++, h1 = *r++, h2 = *r++, a = *r++, b = *r++, c = *r++, d = *r++;
        r++;   // the record's pad word
        unsigned i1 = h1 >= 0x1000 && h1 < 0x1000 + MAX_H ? (unsigned)(h1 - 0x1000) : MAX_H;
        unsigned i2 = h2 >= 0x1000 && h2 < 0x1000 + MAX_H ? (unsigned)(h2 - 0x1000) : MAX_H;
        if (kind == 1) {   // EVENT
            Event *e = NULL;
            if (i1 < MAX_H && (g_h[i1].type == O_EVENT_W || g_h[i1].type == O_EVENT_R)) e = g_h[i1].obj;
            if (!e && h2 && i2 < MAX_H && (g_h[i2].type == O_EVENT_W || g_h[i2].type == O_EVENT_R))
                e = g_h[i2].obj;
            if (e) {
                e->signaled = (int)a;
                e->refs = (int)(b ? b : 1);
                applied++;
                events++;
                continue;
            }
            if (i1 < MAX_H && !g_h[i1].type) {   // the local kernel never made it: synthesize at the slot
                Event *e2 = calloc(1, sizeof *e2);
                if (e2) {
                    e2->signaled = (int)a;
                    e2->refs = (int)(b ? b : 2);
                    g_h[i1].type = O_EVENT_W;
                    g_h[i1].obj = e2;
                    if (h2 && i2 < MAX_H && !g_h[i2].type) {
                        g_h[i2].type = O_EVENT_R;
                        g_h[i2].obj = e2;
                    }
                    applied++;
                    events++;
                    continue;
                }
            }
            named++;
        } else if (kind == 2) {   // USER_SESSION
            UserSession *u = NULL;
            if (i1 < MAX_H && (g_h[i1].type == O_USER_SERVER || g_h[i1].type == O_USER_CLIENT))
                u = g_h[i1].obj;
            if (u) {
                u->server_open = (int)a;
                u->client_open = (int)b;
                u->pending = (int)c;
                u->taken = (int)(d >> 32);
                u->replied = (int)(d & 0xffffffffu);
                applied++;
                sessions++;
                continue;
            }
            if (i1 < MAX_H && !g_h[i1].type) {
                u = calloc(1, sizeof *u);
                if (u) {
                    u->server_open = (int)a;
                    u->client_open = (int)b;
                    u->pending = (int)c;
                    u->taken = (int)(d >> 32);
                    u->replied = (int)(d & 0xffffffffu);
                    g_h[i1].type = O_USER_SERVER;
                    g_h[i1].obj = u;
                    applied++;
                    sessions++;
                    continue;
                }
            }
            named++;
        } else {
            named++;   // host-service session or tmem: report-only, the local instances stand
        }
    }
    unlock();
    rt_log("rewind: the kernel state: %d object(s) reconciled (%d event(s), %d session(s)), %d left to the "
           "local boot (host-service objects)",
           applied, events, sessions, named);
    return applied;
}

static void fiber_switch_to(RtThread *t, const Cpu *from, Fiber *to);

// After a host fiber switch: release the context left behind, and finish an ExitThread issued on a fiber.
static void fiber_resumed(void) {
    RtThread *t = tcur;
    rt_fpcr_sync(t->cur);   // the host fiber resumes with its own MXCSR (platform.h fibers switch it)
    if (t->leaving) {
        __atomic_store_n(&t->leaving->running, 0, __ATOMIC_RELEASE);
        t->leaving = NULL;
    }
    if (t->exit_pending && !t->fiber) exit_now(t);
}

static void fiber_main(void *p) {
    Fiber *f = p;
    fiber_resumed();
    Cpu *c = f->cpu;
    tcur->host_depth = 0;   // a new fiber starts at the top level; each context restores its own depth on resume
    uint64_t next;
    if (f->reborn) {   // capture v4: the fiber continues its captured mid-fiber state, not its entry function
        f->reborn = 0;
        rt_dispatch(c);
        next = c->x[0];
    } else {
        next = rt_call(c, f->func, 1, f->arg);
    }
    f->state = F_DONE;
    Fiber *n = NULL;
    if (next && !(n = fiber_find(next)))
        rt_fatal("fiber %#llx returned %#llx, which is not an initialized fiber", (unsigned long long)f->addr,
                 (unsigned long long)next);
    fiber_switch_to(tcur, c, n);   // NULL: back to the thread's own context
    rt_fatal("fiber %#llx resumed after it finished", (unsigned long long)f->addr);
}

static void fiber_switch_to(RtThread *t, const Cpu *from, Fiber *to) {
    if (!t->base_fiber) {
        t->base_fiber = plat_fiber_self();
        if (!t->base_fiber) rt_fatal("kernel: cannot make the thread a fiber");
    }
    Cpu *dst = to ? to->cpu : t->cpu;
    if (to) {
        if (to->state == F_DONE) rt_fatal("SwitchToFiber(%#llx): the fiber has finished", (unsigned long long)to->addr);
        int idle = 0;
        if (!__atomic_compare_exchange_n(&to->running, &idle, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            rt_fatal("SwitchToFiber(%#llx): the fiber is running", (unsigned long long)to->addr);
        if (to->state == F_NEW) {
            dst->sp = (to->stack + to->size) & ~15ull;
            to->state = F_STARTED;
        }
    }
    dst->tpidr = from->tpidr;
    dst->tpidrro = from->tpidrro;
    dst->fpcr = from->fpcr;
    dst->fpsr = from->fpsr;
    dst->excl_addr = ~0ull;
    dst->thread = t;
    t->leaving = t->fiber;
    t->fiber = to;
    t->cur = dst;
    int depth = t->host_depth;
    plat_fiber_switch(to ? to->host : t->base_fiber);
    t->host_depth = depth;
    fiber_resumed();
}

// InitializeFiber(x0 FiberType*, x1 function, x2 argument, x3 stack, x4 stack size, w5 flags)
void kern_fiber_initialize(Cpu *c) {
    uint64_t addr = c->x[0];
    Fiber *f = fiber_find(addr);
    if (f && f->running) rt_fatal("InitializeFiber(%#llx): the fiber is running", (unsigned long long)addr);
    if (!f) {
        f = calloc(1, sizeof *f);
        Cpu *fc = plat_aligned_alloc(sizeof(Cpu), 64);
        if (!f || !fc) rt_fatal("kernel: fiber allocation");
        f->cpu = fc;
        plat_mutex_lock(&g_fiber_lock);
        int i = 0;
        while (i < FIBER_MAX && g_fibers[i]) i++;
        if (i == FIBER_MAX) rt_fatal("kernel: more than %d fibers", FIBER_MAX);
        g_fibers[i] = f;
        plat_mutex_unlock(&g_fiber_lock);
    } else if (f->host) {
        plat_fiber_free(f->host);
    }
    memset(f->cpu, 0, sizeof *f->cpu);
    f->cpu->excl_addr = ~0ull;
    f->addr = addr;
    f->func = c->x[1];
    f->arg = c->x[2];
    f->stack = c->x[3];
    f->size = c->x[4];
    f->state = F_NEW;
    f->running = 0;
    f->host = plat_fiber_new(HOST_STACK, fiber_main, f);
    if (!f->host) rt_fatal("kernel: cannot create a host fiber");
}

// FinalizeFiber(x0 FiberType*)
void kern_fiber_finalize(Cpu *c) {
    uint64_t addr = c->x[0];
    plat_mutex_lock(&g_fiber_lock);
    Fiber *f = NULL;
    for (int i = 0; i < FIBER_MAX && !f; i++)
        if (g_fibers[i] && g_fibers[i]->addr == addr) {
            f = g_fibers[i];
            g_fibers[i] = NULL;
        }
    plat_mutex_unlock(&g_fiber_lock);
    if (!f) rt_fatal("FinalizeFiber(%#llx): not an initialized fiber", (unsigned long long)addr);
    if (f->running) rt_fatal("FinalizeFiber(%#llx): the fiber is running", (unsigned long long)addr);
    plat_fiber_free(f->host);
    plat_aligned_free(f->cpu);
    free(f);
}

// SwitchToFiber(x0 FiberType*)
void kern_fiber_switch(Cpu *c) {
    RtThread *t = tcur;
    if (!t) rt_fatal("SwitchToFiber on a host thread");
    Fiber *to = fiber_find(c->x[0]);
    if (!to) rt_fatal("SwitchToFiber(%#llx): not an initialized fiber", (unsigned long long)c->x[0]);
    if (to == t->fiber) return;
    fiber_switch_to(t, c, to);
}

// GetCurrentFiber() -> x0, NULL on the thread's own context
void kern_fiber_current(Cpu *c) {
    RtThread *t = tcur;
    c->x[0] = t && t->fiber ? t->fiber->addr : 0;
}

HOST_OVERRIDE(KERN_SYM_INITIALIZE_FIBER, kern_fiber_initialize);
HOST_OVERRIDE(KERN_SYM_FINALIZE_FIBER, kern_fiber_finalize);
HOST_OVERRIDE(KERN_SYM_SWITCH_TO_FIBER, kern_fiber_switch);
HOST_OVERRIDE(KERN_SYM_GET_CURRENT_FIBER, kern_fiber_current);

// ---- The sync-wake contract's selftest (the regression harness's kernel seed). Synthetic threads
// (calloc + a cv; the wake machinery only needs g_wait links, wkind and the handle table) pin the
// behaviors the Deck fixes introduced: the precise-wake filter, the >24 unfilterable sentinel, the
// valve sweep's next-snapshot (the review's F1), the running-body keeper and the valve's intent
// fallback. Headless: no scheduler, no guest code - the tested paths run under G on synthetic
// RtThread objects and never dispatch anything.
static RtThread *sync_test_thread(int is_tgt) {
    RtThread *t = calloc(1, sizeof *t);
    plat_cond_init(&t->cv);
    t->prio = 44;
    t->wseq = ++g_wseq;
    if (is_tgt) t->rw_rec = (void *)(uintptr_t)1;   // a reborn target (the valve's requirement)
    return t;
}
static void sync_test_link(RtThread *w, uint32_t h0, int hn) {
    w->wkind = W_SYNC;
    w->wobj = h0;
    w->sync_hs[0] = h0;
    w->sync_hn = hn;
    w->next = g_wait;
    g_wait = w;
}
static void sync_test_drop(RtThread *t) {
    wait_unlink(t);
    free(t);
}
// The Phase 2 microcosm (temp/savestate-architecture-plan.md): a waiter rebuilt
// purely from its RWW1 record must behave exactly like the original under the
// restore's replay. This is the reconstruction seed the plan promotes in Phase 3.
static RtThread *sync_test_rebuild(const RwWaitRec *w) {
    RtThread *t = calloc(1, sizeof *t);
    plat_cond_init(&t->cv);
    t->prio = 44;
    t->id = w->id;
    t->wkind = (int)w->wkind;
    t->waddr = w->waddr;
    t->wkey = w->wkey;
    t->wtag = (uint32_t)w->wtag_wres;
    t->wres = (uint32_t)(w->wtag_wres >> 32);
    t->wseq = w->wseq;
    t->wobj = w->wobj;
    t->next = g_wait;
    g_wait = t;
    return t;
}
static void sync_test_encode(RwWaitRec *r, const RtThread *t) {
    *r = (RwWaitRec){t->id, (uint64_t)t->wkind, t->waddr, t->wkey,
                     (uint64_t)t->wtag | (uint64_t)t->wres << 32, t->wseq, t->wobj, 0};
}

int kern_sync_test(void) {
    int err = 0;
    // The run-179 lesson in test form: kern_rewind_force_exit_joins and handle_close take G
    // THEMSELVES - the segments that call them run unlocked; the pure-static segments hold G.
    lock();
    // The targets: two reborn threads with real handles.
    RtThread *tA = sync_test_thread(1), *tB = sync_test_thread(1);
    kern_rewind_pump_reset();
    err |= __atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) == 0;
    kern_rewind_pump_request(tA);
    err |= __atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) != 0;
    __atomic_store_n(&tA->rw_pump_pending, 0, __ATOMIC_RELAXED);
    kern_rewind_pump_reset();
    err |= __atomic_load_n(&rw_pump_pass0, __ATOMIC_RELAXED) == 0;
    tA->handle = h_new(O_THREAD, tA);
    tB->handle = h_new(O_THREAD, tB);
    uint64_t now = kern_now_ns();

    // 1. The filter: a waiter naming A is matched by A and by nothing else.
    RtThread *wA = sync_test_thread(0);
    sync_test_link(wA, tA->handle, 1);
    err |= sync_set_names(wA, tA, O_THREAD) != 1;
    err |= sync_set_names(wA, tB, O_THREAD) != 0;
    err |= sync_set_names(wA, wA, O_EVENT_R) != 0;   // a thread waiter ignores an event object

    // 2. The unfilterable shapes: no set (0) and the >24 sentinel (25) wake for anything.
    RtThread *wU = sync_test_thread(0);
    wU->wkind = W_SYNC;
    wU->next = g_wait, g_wait = wU;
    err |= sync_set_names(wU, tA, O_THREAD) != 1;
    RtThread *wBig = sync_test_thread(0);
    sync_test_link(wBig, tA->handle, 25);
    err |= sync_set_names(wBig, tB, O_THREAD) != 1;   // >24: the always-wake fallback, never never-wake

    // 3. The precise targeted wake: two waiters on different threads; waking A moves only A's waiter.
    //    (The unfilterable waiters are dropped first - they wake on ANY targeted wake by design.)
    sync_test_drop(wU);
    sync_test_drop(wBig);
    RtThread *wB = sync_test_thread(0);
    sync_test_link(wB, tB->handle, 1);
    wake_sync_waiters_for(O_THREAD, tA);
    err |= wA->wkind != W_NONE;                          // wA woke
    err |= wB->wkind != W_SYNC;                          // the other stayed linked

    unlock();
    // 4. The valve sweep's next-snapshot (review #1's F1): TWO aged joins resolve in ONE pass.
    //    (Unlocked: the valve takes G itself.)
    uint64_t aged = now - 16ull * 1000000000ull;
    RtThread *j1 = sync_test_thread(0), *j2 = sync_test_thread(0);
    sync_test_link(j1, tA->handle, 1);
    sync_test_link(j2, tB->handle, 1);
    j1->sync_since = j2->sync_since = aged;   // the intent clock aged past 15 s
    j2->sync_since = 0;                       // j2 tests the st_since fallback (the intent is unset)
    j2->st_since = aged;
    tA->exited = tB->exited = 0;
    int resolved = (int)kern_rewind_force_exit_joins();
    err |= resolved != 2;         // the sweep must not stop after the first targeted wake
    err |= !tA->exited || !tB->exited;
    err |= j1->wkind != W_NONE || j2->wkind != W_NONE;

    // 5. The running-body keeper (review #4's F1 fix): closing the handle of a RUNNING kept body
    //    (rw_force, not parked) must not free the object - the sleeper-safety extends.
    //    (Unlocked: handle_close takes G itself.)
    tA->exited = 0;
    tA->parked = 0;
    __atomic_store_n(&tA->rw_force, 1, __ATOMIC_RELAXED);
    err |= handle_close(tA->handle) != R_OK;
    err |= h_peek(tA->handle, O_THREAD) != tA;   // the object survives (the slot stays)

    // 6. Phase 2 (the architecture plan): the RWW1 record defines the waiter.
    //    Serialize two condvar waiters, drop them, rebuild from the records
    //    alone; the restore's own replay must wake each exactly once, deliver
    //    the captured mutex tag and consume the signal.
    uint32_t *cv1 = calloc(1, 4), *cv2 = calloc(1, 4);
    uint32_t *lk1 = calloc(1, 4), *lk2 = calloc(1, 4);
    RtThread *r1 = sync_test_thread(0), *r2 = sync_test_thread(0);
    r1->id = 0x4441;
    r1->wkind = W_CONDVAR;
    r1->wkey = (uint64_t)(uintptr_t)cv1;
    r1->waddr = (uint64_t)(uintptr_t)lk1;
    r1->wtag = 0x1011;
    r1->wres = 0x1357;
    r1->wobj = r1->wkey;
    r1->next = g_wait, g_wait = r1;
    r2->id = 0x4442;
    r2->wkind = W_CONDVAR;
    r2->wkey = (uint64_t)(uintptr_t)cv2;
    r2->waddr = (uint64_t)(uintptr_t)lk2;
    r2->wtag = 0x1022;
    r2->wres = 0x2468;
    r2->wobj = r2->wkey;
    r2->next = g_wait, g_wait = r2;
    uint64_t wbuf[2 + 16];
    RwWaitRec recs[2];
    sync_test_encode(&recs[0], r1);
    sync_test_encode(&recs[1], r2);
    wbuf[0] = RW_WAITS_MAGIC;
    wbuf[1] = 2;
    memcpy(wbuf + 2, recs, sizeof recs);
    sync_test_drop(r1);
    sync_test_drop(r2);
    RtThread *b1 = sync_test_rebuild(&recs[0]);
    RtThread *b2 = sync_test_rebuild(&recs[1]);
    err |= b1->wtag != 0x1011 || b2->wkey != (uint64_t)(uintptr_t)cv2;   // the round-trip identity
    // The local worker is on another key. Only the matching saved owner
    // may move its registration, and the subsequent wake must use lk1.
    Cpu saved = {0};
    saved.x[0] = b1->waddr;
    saved.x[1] = b1->wkey;
    b1->handle = b1->wtag;
    b1->cur = &saved;
    b1->rw_rec = &saved;
    b1->cv_pending = 1;
    b1->waddr = b2->waddr;
    b1->wkey = b1->wobj = b2->wkey;
    kern_rewind_bind_waits(wbuf, sizeof wbuf);
    err |= b1->wkey != b2->wkey || b1->waddr != b2->waddr;
    saved.x[2] = b1->handle;
    kern_rewind_bind_waits(wbuf, sizeof wbuf);
    err |= b1->wkey != saved.x[1] || b1->waddr != saved.x[0] || b1->wobj != b1->wkey;
    saved.x[30] = 0x700537fa4cull;
    saved.x[29] = 0x1000;
    uint64_t frame[] = {0, RT_RET_HOST};
    const uint8_t *end = (const uint8_t *)(frame + 2);
    err |= kern_rewind_supported_stack(&saved, end, 0x1010, 8);
    err |= kern_rewind_supported_stack(&saved, end, 0x1010, 16) != !!cv_return_site(saved.x[30]);
    frame[0] = saved.x[29];
    frame[1] = saved.x[30];
    err |= kern_rewind_supported_stack(&saved, end, 0x1010, 16);
    // A captured call must drop only its own obsolete local registration.
    // Wake removes it from g_wait while the binding pass is iterating.
    RtThread *caller = sync_test_rebuild(&recs[0]);
    caller->id = 0x4445;
    caller->rw_rec = &saved;
    caller->cv_pending = caller->cv_dispatch_call = 1;
    saved.pc = 0x70055ade00ull;
    saved.x[30] = 0x7000d31b74ull;
    err |= kern_rewind_supported_stack(&saved, end, 0x1010, 16);
    kern_rewind_bind_waits(wbuf, sizeof wbuf);
    err |= caller->wkind != W_NONE || !caller->woke || b1->wkind != W_CONDVAR || b2->wkind != W_CONDVAR;
    sync_test_drop(caller);
    err |= (int)kern_rewind_replay_waits(wbuf, sizeof wbuf) != 2;        // each key woke its waiter
    err |= b1->wkind != W_NONE || b2->wkind != W_NONE;
    err |= __atomic_load_n(lk1, __ATOMIC_RELAXED) != 0x1011;             // the mutex delivered
    err |= __atomic_load_n(cv1, __ATOMIC_RELAXED) != 0;                  // the signal consumed
    err |= (int)kern_rewind_replay_waits(wbuf, sizeof wbuf) != 0;        // exactly once: the re-run wakes nobody
    sync_test_drop(b1);
    sync_test_drop(b2);
    free(cv1);
    free(cv2);
    free(lk1);
    free(lk2);

    // 7. The captured order: two rebuilt waiters on ONE key, the lower wseq
    //    takes the mutex (wakes once), the higher re-parks honestly on the
    //    mutex (W_LOCK) instead of stealing the CV wake.
    uint32_t *cv3 = calloc(1, 4), *lk3 = calloc(1, 4);
    RtThread *r3 = sync_test_thread(0), *r4 = sync_test_thread(0);
    r3->id = 0x4443;
    r3->wkind = W_CONDVAR;
    r3->wkey = r3->wobj = (uint64_t)(uintptr_t)cv3;
    r3->waddr = (uint64_t)(uintptr_t)lk3;
    r3->wtag = 0x1033;
    r3->wseq = 500;
    r3->next = g_wait, g_wait = r3;
    r4->id = 0x4444;
    r4->wkind = W_CONDVAR;
    r4->wkey = r4->wobj = (uint64_t)(uintptr_t)cv3;
    r4->waddr = (uint64_t)(uintptr_t)lk3;
    r4->wtag = 0x1044;
    r4->wseq = 501;
    r4->next = g_wait, g_wait = r4;
    RwWaitRec recs3[2];
    sync_test_encode(&recs3[0], r3);
    sync_test_encode(&recs3[1], r4);
    uint64_t wbuf3[2 + 16];
    wbuf3[0] = RW_WAITS_MAGIC;
    wbuf3[1] = 2;
    memcpy(wbuf3 + 2, recs3, sizeof recs3);
    sync_test_drop(r3);
    sync_test_drop(r4);
    RtThread *b3 = sync_test_rebuild(&recs3[0]);
    RtThread *b4 = sync_test_rebuild(&recs3[1]);
    err |= (int)kern_rewind_replay_waits(wbuf3, sizeof wbuf3) != 2;      // both processed: one wake, one queue
    err |= b3->wkind != W_NONE;                                          // the lower captured wseq resumed
    err |= b4->wkind != W_LOCK || b4->wobj != 0x1033;                    // the higher re-parked on the mutex
    err |= __atomic_load_n(lk3, __ATOMIC_RELAXED) != (0x1033 | WAITERS_BIT);
    sync_test_drop(b3);
    sync_test_drop(b4);
    free(cv3);
    free(lk3);


    lock();
    sync_test_drop(wB);
    sync_test_drop(j1);
    sync_test_drop(j2);
    sync_test_drop(tA);
    sync_test_drop(tB);
    unlock();
    return err;
}
