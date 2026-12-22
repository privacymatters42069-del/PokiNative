// Adapted from LAS Recomp runtime/hle.h and runtime/dispatch.c @ da35b83 (MIT, Copyright (c) 2026 Peiikai).
// Host functions at synthetic guest addresses: the HOST_OVERRIDE / HOST_OBSERVER
// linker tables, the registry behind them, and the calls between host and guest (rt_call, rt_original).
//
// Every registered function dispatches through hostfn_entry, which counts the call, traces the first one
// (TOTK_TRACE=host) and tail-calls the real function. The registry is fixed by hostfn_seal, which builds the dispatch
// table; guest threads start after that, so lookups need no lock.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#endif

#include "host.h"
#include "cfg.h"

#define MAX_HOSTFN 4096   // dispatch.c holds HOST_CAP / 2 host functions
#define MAX_ADDED 64

#ifdef _WIN32
// PE/COFF: the linker sorts .ovr$a < .ovr$m (entries, host.h) < .ovr$z by the text after '$'.
__attribute__((section(".ovr$a"), used)) static const RtHostEntry ovr_start[1];
__attribute__((section(".ovr$z"), used)) static const RtHostEntry ovr_stop[1];
__attribute__((section(".obs$a"), used)) static const RtHostEntry obs_start[1];
__attribute__((section(".obs$z"), used)) static const RtHostEntry obs_stop[1];
#elif !defined(__APPLE__)
// ELF: the linker defines __start_<section> and __stop_<section> around a section named like a C identifier. Weak: a
// build without observers has no such section, and both bounds are then NULL.
extern const RtHostEntry __start_totk_ovr[] __attribute__((weak)), __stop_totk_ovr[] __attribute__((weak));
extern const RtHostEntry __start_totk_obs[] __attribute__((weak)), __stop_totk_obs[] __attribute__((weak));
#define ovr_start __start_totk_ovr
#define ovr_stop __stop_totk_ovr
#define obs_start __start_totk_obs
#define obs_stop __stop_totk_obs
#endif

typedef struct {
    const char *name;
    GuestFn fn;
    uint64_t original;   // observers: the guest definition rt_original calls
    uint64_t calls;
    int blocking;        // runs with the virtual core given up (hostfn_blocking)
    int hot;             // TOTK_HOTFN: no per-call count and no first-call trace (is_hot); the report shows no calls
    int inflight;        // calls in flight on the tracked path (hostfn_tracked); the pc sampler's stale check reads it
    uint64_t ns;         // TOTK_TRACE=host: the time fn took, per slot
} Slot;
static Slot slots[MAX_HOSTFN];
static int nslots;
static RtHostEntry added[MAX_ADDED];
static int nadded;
static int sealed;
static int counting = 1;   // hostfn_set_counting: probe-hostfn measures the dispatch without the count; the game path always counts

// The imports the all-threads captures pay the most dispatch cost through (logs86: ~33% of guest-thread samples):
// the two getters are pure dispatch overhead, the events and the critical section add kernel work on top. A hot slot
// skips the per-call count and the first-call trace (the tracked path and the report's timing stay); TOTK_HOTFN=0
// restores full counting for a complete hostfn_report.
// The nn::os names carry their sampling share; the marking only bites for names that register as slots (memcpy
// always; the getters once an override binds them - logs86 ran them as plain lifted code).
static const char *const hot_names[] = {
    "memcpy",                                                         // logs86: 33-40 M calls, 3.2-4.1 s timed - the busiest slot
    "_ZN2nn2os16GetCurrentThreadEv",                                  // nn::os::GetCurrentThread()
    "_ZN2nn2os11GetTlsValueENS0_7TlsSlotE",                           // nn::os::GetTlsValue(TlsSlot)
    "_ZN2nn2os16SignalLightEventEPNS0_14LightEventTypeE",             // nn::os::SignalLightEvent(LightEventType*)
    "_ZN2nn2os14WaitLightEventEPNS0_14LightEventTypeE",               // nn::os::WaitLightEvent(LightEventType*)
    "_ZN2nn2os6detail36InternalCriticalSectionImplByHorizon5EnterEv",  // ...::InternalCriticalSectionImplByHorizon::Enter()
};

static int hot_marking = -1;   // -1: TOTK_HOTFN not read yet (the first registration reads it)

static int is_hot(const char *name) {
    if (hot_marking < 0) {
        const char *e = cfg_get("TOTK_HOTFN");
        hot_marking = e && !strcmp(e, "0") ? 0 : 1;
    }
    if (!hot_marking) return 0;
    for (size_t i = 0; i < sizeof hot_names / sizeof *hot_names; i++)
        if (!strcmp(hot_names[i], name)) return 1;
    return 0;
}
static volatile uint64_t timed_ns;   // TOTK_TRACE=host: fn time across all slots, read and reset per window
static __thread int timed_depth;     // a nested host call counts into the outer call's time, not twice

static void table_bounds(int observers, const RtHostEntry **start, const RtHostEntry **stop) {
#ifdef __APPLE__
    unsigned long size = 0;
    const char *section = observers ? "totk_obs" : "totk_ovr";
    const RtHostEntry *entries = (const RtHostEntry *)getsectiondata(&_mh_execute_header, "__DATA", section, &size);
    *start = entries;
    *stop = entries ? entries + size / sizeof(*entries) : entries;
#else
    *start = observers ? obs_start : ovr_start;
    *stop = observers ? obs_stop : ovr_stop;
#endif
}

static GuestFn table_find(int observers, const char *name) {
    const RtHostEntry *start, *stop;
    table_bounds(observers, &start, &stop);
    __asm__("" : "+r"(start), "+r"(stop));   // separate objects: keep the compiler from reasoning about them
    if (!start || !stop) return NULL;
    for (const RtHostEntry *p = start; p < stop; p++)
        if (p->name && !strcmp(p->name, name)) return p->fn;
    return NULL;
}

GuestFn hostfn_override(const char *name) {
    for (int i = 0; i < nadded; i++)
        if (!strcmp(added[i].name, name)) return added[i].fn;
    // TOTK_NO_OVERRIDE=a,b: bind the named symbols to their guest definitions instead - a suspect HOST_OVERRIDE goes
    // off for an A/B without a rebuild (hostfn_add_override entries above stay: probes register their own).
    static char list[512];
    static int read;
    if (!read) {
        const char *e = cfg_get("TOTK_NO_OVERRIDE");
        if (e && *e) snprintf(list, sizeof list, ",%s,", e);
        read = 1;
    }
    if (list[0]) {
        char pat[128];
        snprintf(pat, sizeof pat, ",%s,", name);
        if (strlen(pat) < sizeof pat && strstr(list, pat)) return NULL;
    }
    return table_find(0, name);
}

GuestFn watch_observer(const char *name);   // PokiNative: watch.c, POKINATIVE_WATCH
GuestFn hostfn_observer(const char *name) {
    GuestFn f = table_find(1, name);
    return f ? f : watch_observer(name);
}

// Linked HOST_OVERRIDE / HOST_OBSERVER entries (the loader reports how many it installed).
int hostfn_table_size(int observers) {
    const RtHostEntry *p, *e;
    table_bounds(observers, &p, &e);
    __asm__("" : "+r"(p), "+r"(e));
    if (!p || !e) return 0;
    int n = 0;
    for (; p < e; p++) n += p->name != NULL;
    return n;
}

const char *hostfn_table_name(int observers, int i) {
    const RtHostEntry *p, *e;
    table_bounds(observers, &p, &e);
    __asm__("" : "+r"(p), "+r"(e));
    if (!p || !e) return NULL;
    for (; p < e; p++)
        if (p->name && i-- == 0) return p->name;
    return NULL;
}

void hostfn_add_override(const char *name, GuestFn fn) {
    if (ldr_count()) rt_fatal("hostfn_add_override(%s) after ldr_load", name);
    if (nadded == MAX_ADDED) rt_fatal("hostfn_add_override: more than %d", MAX_ADDED);
    added[nadded++] = (RtHostEntry){name, fn};
}

static void hostfn_entry(Cpu *c);
static void hostfn_timed_entry(Cpu *c);   // TOTK_TRACE=host: the same dispatch, timed

static uint64_t slot_addr(int i) { return RT_HOSTFN_BASE + 16ull * (uint64_t)i; }

uint64_t hostfn_register(const char *name, GuestFn fn) {
    if (sealed) rt_fatal("hostfn_register(%s) after hostfn_seal", name);
    if (!name || !fn) rt_fatal("hostfn_register: empty entry");
    for (int i = 0; i < nslots; i++)
        if (slots[i].fn == fn && !strcmp(slots[i].name, name)) return slot_addr(i);
    if (nslots == MAX_HOSTFN) rt_fatal("hostfn_register: more than %d host functions", MAX_HOSTFN);
    uint64_t a = slot_addr(nslots);
    if (a >= RT_RET_HOST) rt_fatal("hostfn_register: host-function window full");
    slots[nslots] = (Slot){.name = name, .fn = fn, .blocking = !strncmp(name, "_ZN2nn2fs", 9), .hot = is_hot(name)};
    rt_register_host(a, rt_trace & RT_TRACE_HOSTCALL ? hostfn_timed_entry : hostfn_entry);
    nslots++;
    return a;
}

// Loader: an observer slot and the guest definition it wraps.
uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original) {
    uint64_t a = hostfn_register(name, fn);
    slots[(a - RT_HOSTFN_BASE) >> 4].original = original;
    return a;
}

const char *hostfn_name(uint64_t addr) {
    if (addr == RT_RET_HOST) return "<return to host>";
    uint64_t i = (addr - RT_HOSTFN_BASE) >> 4;
    if ((addr & 15) || i >= (uint64_t)nslots) return NULL;
    return slots[i].name;
}

__attribute__((noinline, noreturn, cold)) static void bad_entry(Cpu *c) {
    char lr[96];
    rt_fatal("host function call at %#llx: no host function registered there (lr %s)", (unsigned long long)c->pc,
             ldr_describe(c->x[30], lr, sizeof lr));
}

// kern_host_track: the call counted in the thread's host depth. Not a tail call, so the host stack holds this frame
// while fn runs; longjmp out of fn (ExitThread) leaves the depth raised on a thread that ends. The slot's inflight
// count brackets the call for the pc sampler's stale check (kernel.c): a pc on a slot address with no call in flight
// is a stale pin, not executing code.
__attribute__((noinline)) static void hostfn_tracked(Cpu *c, Slot *s) {
    void *t = c->thread;
    int *d = kern_host_depth(t);
    __atomic_store_n(d, *d + 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s->inflight, 1, __ATOMIC_RELAXED);
    s->fn(c);
    __atomic_sub_fetch(&s->inflight, 1, __ATOMIC_RELAXED);
    int n = *d - 1;
    __atomic_store_n(d, n, __ATOMIC_RELAXED);
    if (!n && kern_preempt_pending(t)) kern_host_left(t);
}

// nn::fs: the call waits for the disk and the OS, and on the Switch it is an IPC request that blocks its thread, so
// the thread gives its virtual core up for it. TOTK_CORE_DIAG found the game's loader threads (priority 58) holding
// a core through CloseFile and CreateCacheStorage while job workers and better threads waited 2-6 ms for it.
__attribute__((noinline)) static void hostfn_blocking(Cpu *c, Slot *s) {
    int away = kern_core_away();
    if (kern_host_track && c->thread) hostfn_tracked(c, s);
    else s->fn(c);
    kern_core_back(&away);
}

// TOTK_TRACE=host: like hostfn_entry, but times every outermost call (kern_now_ns deltas) into the slot's and the
// global total; nested host calls (a host function calling guest code that calls back in) count into the outer call's
// time. Registered for every slot when the trace bit is set at start-up, so a capture runs either this entry or the
// plain one, never both; the plain entry keeps its tail call.
static void hostfn_timed_entry(Cpu *c) {
    uint64_t i = (c->pc - RT_HOSTFN_BASE) >> 4;
    if (__builtin_expect((c->pc & 15) || i >= (uint64_t)nslots, 0)) bad_entry(c);
    Slot *s = &slots[i];
    if (!s->hot) {
        if (counting) {
            uint64_t n = __atomic_fetch_add(&s->calls, 1, __ATOMIC_RELAXED);
            if (__builtin_expect(!n && (rt_trace & RT_TRACE_HOSTCALL), 0)) {
                char lr[96];
                rt_log("host call %s from %s", s->name, ldr_describe(c->x[30] - 4, lr, sizeof lr));
            }
        }
    }
    if (timed_depth) {   // nested: the outer call's time covers it
        if (s->blocking) hostfn_blocking(c, s);
        else if (kern_host_track && c->thread) hostfn_tracked(c, s);
        else s->fn(c);
        return;
    }
    timed_depth = 1;
    uint64_t t0 = kern_now_ns();
    if (s->blocking) hostfn_blocking(c, s);
    else if (kern_host_track && c->thread) hostfn_tracked(c, s);
    else s->fn(c);
    uint64_t dt = kern_now_ns() - t0;
    timed_depth = 0;
    __atomic_fetch_add(&s->ns, dt, __ATOMIC_RELAXED);
    __atomic_fetch_add(&timed_ns, dt, __ATOMIC_RELAXED);
}

static void hostfn_entry(Cpu *c) {
    uint64_t i = (c->pc - RT_HOSTFN_BASE) >> 4;
    if (__builtin_expect((c->pc & 15) || i >= (uint64_t)nslots, 0)) bad_entry(c);
    Slot *s = &slots[i];
    if (!s->hot) {
        if (counting) {
            uint64_t n = __atomic_fetch_add(&s->calls, 1, __ATOMIC_RELAXED);
            if (__builtin_expect(!n && (rt_trace & RT_TRACE_HOSTCALL), 0)) {
                char lr[96];
                rt_log("host call %s from %s", s->name, ldr_describe(c->x[30] - 4, lr, sizeof lr));
            }
        }
    }
    if (s->blocking) {
        hostfn_blocking(c, s);
        return;
    }
    if (__builtin_expect(kern_host_track && c->thread, 0)) {
        hostfn_tracked(c, s);
        return;
    }
    __attribute__((musttail)) return s->fn(c);
}

// A guest jump to the rt_call return sentinel: guest code used x30 as data, which a lifted RET never does.
static void return_sentinel(Cpu *c) {
    rt_fatal("guest code jumped to the host return address %#llx (x0 %#llx)", (unsigned long long)RT_RET_HOST,
             (unsigned long long)c->x[0]);
}

void hostfn_seal(void) {
    static RtModule mods[16];   // kept by the dispatcher
    if (sealed) return;
    rt_register_host(RT_RET_HOST, return_sentinel);
    sealed = 1;
    int n = rt_linked_modules(mods, 16);
    rt_dispatch_init(mods, n);
}

uint64_t hostfn_calls(void) {
    uint64_t n = 0;
    for (int i = 0; i < nslots; i++) n += __atomic_load_n(&slots[i].calls, __ATOMIC_RELAXED);
    return n;
}

void hostfn_set_counting(int on) { counting = on; }

// The pc sampler's stale check: a sample whose pc sits on a host-function address names executing code only while a
// call to that slot is in flight; past the return, the Cpu's pc stays pinned there until the next dispatch. 0 for
// any address that is not a slot, and for slots on the untracked path (probes), which the sampler does not profile.
int hostfn_inflight(uint64_t addr) {
    uint64_t i = (addr - RT_HOSTFN_BASE) >> 4;
    if ((addr & 15) || i >= (uint64_t)nslots) return 0;
    return __atomic_load_n(&slots[i].inflight, __ATOMIC_RELAXED);
}

int hostfn_count(void) { return nslots; }

// TOTK_TRACE=host: the host-function time accumulated since the last call (all threads), for the perf line's window.
uint64_t hostfn_ns_take(void) { return __atomic_exchange_n(&timed_ns, 0, __ATOMIC_RELAXED); }

const char *hostfn_slot_name(int i) { return i >= 0 && i < nslots ? slots[i].name : NULL; }

// PokiNative: the running call counts, read without stopping the guest; coverage.c takes one at every phase change and
// reports the differences, so the per-phase counts cost nothing on the call path.
void hostfn_snapshot(uint64_t *out, int n) {
    for (int i = 0; i < n && i < nslots; i++) out[i] = __atomic_load_n(&slots[i].calls, __ATOMIC_RELAXED);
}

static int by_calls(const void *a, const void *b) {
    uint64_t x = (*(const Slot *const *)a)->calls, y = (*(const Slot *const *)b)->calls;
    return x < y ? 1 : x > y ? -1 : 0;
}

static int by_ns(const void *a, const void *b) {
    uint64_t x = (*(const Slot *const *)a)->ns, y = (*(const Slot *const *)b)->ns;
    return x < y ? 1 : x > y ? -1 : 0;
}

void hostfn_report(void) {
    static const Slot *order[MAX_HOSTFN];
    int n = 0;
    for (int i = 0; i < nslots; i++)
        if (__atomic_load_n(&slots[i].calls, __ATOMIC_RELAXED) || slots[i].ns) order[n++] = &slots[i];
    int timed = 0;
    for (int i = 0; i < nslots; i++)
        if (slots[i].ns) timed = 1;
    qsort(order, n, sizeof *order, timed ? by_ns : by_calls);
    rt_log("host calls: %llu in %d of %d host functions%s", (unsigned long long)hostfn_calls(), n, nslots,
           timed ? ", slowest first" : "");
    for (int i = 0; i < n; i++)
        if (timed) rt_log("  %10llu  %9.1f ms  %s", (unsigned long long)order[i]->calls, order[i]->ns / 1e6,
                          order[i]->name);
        else rt_log("  %10llu  %s @ %#llx", (unsigned long long)order[i]->calls, order[i]->name,
                    (unsigned long long)(RT_HOSTFN_BASE + 16ull * (order[i] - slots)));
}

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    if (n < 0 || n > 8) rt_fatal("rt_call: %d arguments", n);
    if (!sealed) hostfn_seal();
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) c->x[i] = va_arg(ap, uint64_t);
    va_end(ap);
    uint64_t lr = c->x[30], pc = c->pc;
    c->x[30] = RT_RET_HOST;
    c->pc = fn;
    rt_fpcr_sync(c);   // guest code may start here on a host thread or fiber that has not run it
    rt_dispatch(c);
    c->x[30] = lr;
    c->pc = pc;
    return c->x[0];
}

uint64_t rt_original(Cpu *c) {
    uint64_t i = (c->pc - RT_HOSTFN_BASE) >> 4;
    if ((c->pc & 15) || i >= (uint64_t)nslots || !slots[i].original)
        rt_fatal("rt_original at %#llx: not inside an observer with a guest definition", (unsigned long long)c->pc);
    uint64_t lr = c->x[30], pc = c->pc;
    c->x[30] = RT_RET_HOST;
    c->pc = slots[i].original;
    if (c->pc == 0x700165cad0ull) kern_rewind_main_dispatch(c);
    else rt_dispatch(c);
    c->x[30] = lr;
    c->pc = pc;
    return c->x[0];
}
