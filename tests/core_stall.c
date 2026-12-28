// The core stall report of TOTK_TRACE=sched (runtime/kernel.c): a thread waiting 100 ms behind one of equal priority
// names that thread; a shorter wait, or a run without the sched trace, logs nothing. It builds kernel.c itself and
// has the few platform calls the core handover needs, over pthreads; the rest of the runtime that kernel.c names is
// never called here and stays unresolved. Linux, from the repository root:
//   clang -Iruntime -no-pie -Wl,--unresolved-symbols=ignore-all tests/core_stall.c -lpthread
//       -o core_stall && ./core_stall
#include "../runtime/kernel.c"

#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <time.h>

unsigned rt_trace;
static char g_log[2048];

void rt_log(const char *fmt, ...) {
    size_t n = strlen(g_log);
    va_list a;
    va_start(a, fmt);
    vsnprintf(g_log + n, sizeof g_log - n, fmt, a);
    va_end(a);
    n = strlen(g_log);
    snprintf(g_log + n, sizeof g_log - n, "\n");
}

uint64_t plat_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

// A PlatMutex and a PlatCond are one pointer each: made on first use.
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;   // kernel.c's G is the only one here
void plat_mutex_lock(PlatMutex *m) { (void)m; pthread_mutex_lock(&g_mutex); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; pthread_mutex_unlock(&g_mutex); }
void plat_cond_init(PlatCond *c) {
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    assert((c->p = malloc(sizeof(pthread_cond_t))));
    pthread_cond_init(c->p, &a);
}
void plat_cond_wait(PlatCond *c, PlatMutex *m) { (void)m; pthread_cond_wait(c->p, &g_mutex); }
int plat_cond_wait_ns(PlatCond *c, PlatMutex *m, uint64_t ns) {
    (void)m;
    uint64_t end = plat_now_ns() + ns;
    struct timespec t = {(time_t)(end / 1000000000u), (long)(end % 1000000000u)};
    return pthread_cond_timedwait(c->p, &g_mutex, &t) == 0;
}
void plat_cond_signal(PlatCond *c) { pthread_cond_signal(c->p); }

// No thread handle is set below, so these are never called.
int plat_intr_stop(PlatIntr *t, uint64_t *rip, uint64_t *rsp) { (void)t; (void)rip; (void)rsp; return 0; }
int plat_intr_resume(PlatIntr *t, uint64_t to) { (void)t; (void)to; return 0; }
int plat_module_of(uintptr_t a, char *name, size_t cap, uintptr_t *base) {
    (void)a; (void)name; (void)cap; (void)base;
    return 0;
}

uint64_t rt_lifted_function(uintptr_t rip) { (void)rip; return 0; }
const char *ldr_describe(uint64_t a, char *buf, int n) {
    snprintf(buf, (size_t)n, "%#llx", (unsigned long long)a);
    return buf;
}

static RtThread owner = {.handle = 0x11, .prio = 44, .mask = 1, .cur_core = -1, .is_main = 1};
static RtThread waiter = {.handle = 0x22, .prio = 44, .mask = 1, .cur_core = -1};

static void *wait_for_core(void *arg) {
    (void)arg;
    lock();
    core_take(&waiter);
    core_put(&waiter);
    unlock();
    return NULL;
}

// The owner keeps core 0 for ms while the waiter asks for it.
static void hold(unsigned trace, unsigned ms) {
    g_log[0] = 0;
    rt_trace = trace;
    lock();
    core_take(&owner);
    unlock();
    pthread_t t;
    assert(!pthread_create(&t, NULL, wait_for_core, NULL));
    nanosleep(&(struct timespec){ms / 1000, (long)(ms % 1000) * 1000000}, NULL);
    lock();
    core_put(&owner);
    unlock();
    assert(!pthread_join(t, NULL));
    assert(!g_core_wait && !g_core_owner[0]);
}

int main(void) {
    g_cores_on = 1;
    g_core_lazy = 0;
    g_diag = 0;
    g_ap = g_ap_int = 0;
    plat_cond_init(&owner.cv);
    plat_cond_init(&waiter.cv);

    hold(RT_TRACE_SCHED, 300);
    assert(strstr(g_log, "core stall: thread 0x22 p44 has waited"));
    assert(strstr(g_log, "for core 0, held by thread 0x11 p44 (main)"));
    assert(strstr(g_log, "core stall over: thread 0x22 waited"));
    assert(strstr(strstr(g_log, "core stall:") + 1, "core stall:") == NULL);   // once a wait
    fputs(g_log, stdout);

    hold(RT_TRACE_SCHED, 30);
    assert(!g_log[0]);
    hold(0, 300);
    assert(!g_log[0]);
    puts("core_stall: ok");
    return 0;
}
