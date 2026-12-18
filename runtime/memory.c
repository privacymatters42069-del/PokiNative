// Adapted from MacNativeGames games/totk/runtime/services.c and loader.c @ b75be8c (MIT, Copyright (c) 2026
// MacNativeGames contributors), and LAS Recomp runtime/main.c and platform/windows.c @ da35b83 (MIT, Copyright (c)
// 2026 Peiikai).
// Guest address space and the memory SVCs: heap, module data permissions, stack moves,
// QueryMemory, physical memory in the alias region, GetInfo memory ids, and the kernel-region allocator.
//
// Every region is a plain reservation; pages are committed and decommitted at 4 KiB granularity. Decommitted pages
// come back zeroed, so no stale-page bookkeeping is needed. The stack and heap block and the alias region are
// reserved write-watched (platform.h plat_mem_reserve): mem_written_pages reports the pages the CPU wrote, which
// the Vulkan back end uploads again.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#define PAGE 0x1000ull
#define GiB (1ull << 30)
#define LOW_SEARCH_FROM 0x100000000ull
#define LOW_SIZE (6 * GiB)
#define STACK_OFF 0x10000000ull
#define STACK_SIZE 0x10000000ull
#define HEAP_OFF (STACK_OFF + STACK_SIZE + 0x10000000ull)
#define HEAP_CAP (4 * GiB)
#define ALIAS_SIZE (64 * GiB)
#define ALIAS_ALIGN (4 * GiB)
#define ALIAS_PAGES (ALIAS_SIZE / PAGE)
#define DEFAULT_POOL 0xCD500000ull       // retail application pool
#define SYSTEM_RESOURCE_BUDGET (32ull << 20)
#define MAX_STACK_MAPS 4096
#define REEXEC_LIMIT 20

// Horizon memory states, permissions, attributes and results used here.
enum { ST_FREE = 0, ST_CODE = 3, ST_CODEDATA = 4, ST_NORMAL = 5, ST_STACK = 0xB, ST_THREADLOCAL = 0xC,
       ST_INACCESSIBLE = 0x10 };
enum { PERM_NONE = 0, PERM_R = 1, PERM_RW = 3, PERM_RX = 5 };
enum { ATTR_PERMISSION_LOCKED = 16 };
#define R_OK 0u
#define R_INVALID_ADDRESS 0xcc01u   // misaligned address
#define R_INVALID_SIZE 0xca01u
#define R_INVALID_NEW_PERM 0xd801u
#define R_INVALID_STATE 0xd401u     // InvalidCurrentMemory
#define R_INVALID_REGION 0xdc01u
#define R_LIMIT_REACHED 0x10801u

static RtGuestLayout L;
static uint64_t mods_lo, mods_hi;   // fixed module window
static PlatMutex lock = PLAT_MUTEX_INIT;
static uint64_t heap_size, alias_bytes;
static uint8_t *alias_pages;        // 1 per mapped 4 KiB page of the alias region
static uint8_t *alias_seen;         // 1 per page that was ever mapped (stays set across unmaps)
static uint64_t alias_hi;           // the highest page index ever mapped, ALIAS_PAGES when none
typedef struct { uint64_t dst, src, size; } StackMap;
static StackMap stack_maps[MAX_STACK_MAPS];
static unsigned nstack_maps;
static uint8_t *module_perm[MOD_COUNT];   // per data page of each module: perm | ATTR_PERMISSION_LOCKED
// PokiNative: regions QueryMemory reports before anything else (exefs plugins, plugin.c): the image of rtld, which the
// host never runs but an exlaunch plugin expects to find before main, and process-memory maps (svc 0x74).
#define MAX_EXTRA 64
typedef struct { uint64_t base, size; uint32_t state, perm; } Extra;
static Extra extras[MAX_EXTRA];
static unsigned nextras;
static int module_window_gaps;   // 1: gaps between modules read Inaccessible, not Code (mem_extra_add)
// PokiNative: with exefs plugins in the build, a large guest-owned block that reads Free once a plugin loaded. exlaunch
// maps its aliases at random addresses of the ASLR region and gives up after a few that are not free; most of that
// region is the host's here, so without this block its start-up failed now and then.
static RtRange plug;

static uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

static int reserve_at(uint64_t at, uint64_t size, int watch) { return plat_mem_reserve(at, size, watch); }

// ---- frozen regions
// A 2 MiB region of the watched reservations that nothing wrote for a while can be made read-only (mem_freeze), so the
// back end's write-watch queries skip it: no page of a frozen region changes before a thaw. The first write faults and
// thaw_handler makes the region writable again before the write retries. A kernel write into guest memory (a file
// read) fails on a read-only page instead of faulting, so file reads thaw their buffer first (mem_thaw), and so does
// every commit, decommit and protection change here. A region stays thawed for FRZ_HOLD_MS after a mem_thaw: a file
// read still in flight writes its buffer later. frz_lock is a leaf lock: nothing writes guest memory under it.
#define FRZ_SHIFT 21
#define FRZ_SIZE (1ull << FRZ_SHIFT)
#define FRZ_HOLD_MS 5000u
static volatile uint8_t frz[RT_ADDRESS_LIMIT >> FRZ_SHIFT];
static uint32_t thaw_ms[RT_ADDRESS_LIMIT >> FRZ_SHIFT];   // frz_lock: GetTickCount of the last thaw request, 0 never
static volatile int32_t nfrz;
static PlatMutex frz_lock = PLAT_MUTEX_INIT;
static volatile int64_t frz_count[4];   // freezes; thaws by a write fault, by mem_thaw, by a mapping change

static int watched(uint64_t addr, uint64_t size) {
    const RtGuestLayout *g = &L;
    return (addr >= g->aslr.base && size <= LOW_SIZE && addr - g->aslr.base <= LOW_SIZE - size) ||
           (addr >= g->alias.base && size <= ALIAS_SIZE && addr - g->alias.base <= ALIAS_SIZE - size);
}

// ---- PokiNative readback watch (readback_watch.c, TOTK_READBACK_WATCH / TOTK_READBACK_GUARD): pages the GPU writes back
// into are made inaccessible until the CPU first touches them. Under frz_lock like the freezes: a page is armed when
// it is read-write, or read-only in a frozen region (the GPU writes into frozen pages too); a release gives it back
// read-only while its region is still frozen, else read-write, so a freeze never loses a page. A region holding an
// armed page does not freeze (freeze_locked wants every page read-write), and a thaw leaves armed pages alone. Kernel
// accesses to guest memory fail on an armed page instead of faulting, so mem_thaw (file reads), mem_rbw_release (file
// writes) and every mapping change here release the pages first.
static uint8_t *rbw;   // one bit per guest page, NULL while the watch is off
static volatile int64_t rbw_armed;

static int rbw_bit(uint64_t p) { return rbw[p >> 15] >> (p >> 12 & 7) & 1; }

int mem_rbw_init(void) {
    if (!rbw) rbw = calloc(RT_ADDRESS_LIMIT >> 15, 1);
    return rbw != NULL;
}

// frz_lock held exclusively.
static void rbw_release_locked(uint64_t a, uint64_t n) {
    if (!rbw || !n || !__atomic_load_n(&rbw_armed, __ATOMIC_RELAXED) || a >= RT_ADDRESS_LIMIT) return;
    uint64_t end = a + n < RT_ADDRESS_LIMIT ? a + n : RT_ADDRESS_LIMIT;
    for (uint64_t p = a & ~(PAGE - 1); p < end; p += PAGE)
        if (rbw_bit(p)) {
            rbw[p >> 15] &= (uint8_t)~(1u << (p >> 12 & 7));
            plat_dec64(&rbw_armed);
            plat_mem_protect(p, PAGE, frz[p >> FRZ_SHIFT] ? PLAT_PROT_READ : PLAT_PROT_RW);
        }
}

void mem_rbw_release(uint64_t a, uint64_t n) {
    if (!rbw || !__atomic_load_n(&rbw_armed, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&frz_lock);
    rbw_release_locked(a, n);
    plat_mutex_unlock(&frz_lock);
}

// 1: the page is armed now, 2: it was armed already; 0: not a watched read-write page.
int mem_rbw_arm(uint64_t page) {
    if (!rbw || page >= RT_ADDRESS_LIMIT || (page & (PAGE - 1))) return 0;
    uint64_t end;
    int ok = 0;
    plat_mutex_lock(&frz_lock);
    int st = rbw_bit(page) || !watched(page, PAGE) ? -1 : plat_mem_state(page, page + PAGE, &end);
    if (rbw_bit(page)) ok = 2;
    else if ((st == PLAT_PROT_RW || (st == PLAT_PROT_READ && frz[page >> FRZ_SHIFT])) &&
             plat_mem_protect(page, PAGE, PLAT_PROT_NONE)) {
        rbw[page >> 15] |= (uint8_t)(1u << (page >> 12 & 7));
        plat_inc64(&rbw_armed);
        ok = 1;
    }
    plat_mutex_unlock(&frz_lock);
    return ok;
}

// The access-fault hook's half (readback_watch.c): 1 the page was armed and is accessible again (report it), 2 another
// thread released it meanwhile and the access can run now (retry), 0 not ours (a write into a frozen page goes on to
// thaw_fault).
int mem_rbw_fault(uint64_t a, int write) {
    if (!rbw || a >= RT_ADDRESS_LIMIT) return 0;
    uint64_t p = a & ~(PAGE - 1), end;
    int r = 0;
    plat_mutex_lock(&frz_lock);
    if (rbw_bit(p)) {
        rbw_release_locked(p, PAGE);
        r = 1;
    } else {
        int st = plat_mem_state(p, p + PAGE, &end);
        if (st == PLAT_PROT_RW || (!write && st == PLAT_PROT_READ)) r = 2;
    }
    plat_mutex_unlock(&frz_lock);
    return r;
}

// frz_lock held exclusively. why: 1 a write fault, 2 mem_thaw (holds the region thawed), 3 a mapping change here.
static void thaw_locked(uint64_t r, int why) {
    if (why == 2) thaw_ms[r] = (uint32_t)plat_now_ms() | 1;
    if (!frz[r]) return;
    // The read-only runs only: freeze_locked left reserved holes (heap pages given back) as they were. Every committed
    // page of a frozen region was read-write at the freeze, and mapping changes thaw before they run, so these are all
    // ours.
    uint64_t a = r << FRZ_SHIFT, end = a + FRZ_SIZE, b;
    for (; a < end; a = b)
        if (plat_mem_state(a, end, &b) == PLAT_PROT_READ && !plat_mem_protect(a, b - a, PLAT_PROT_RW))
            rt_fatal("memory: thawing %#llx+%#llx failed", (unsigned long long)a, (unsigned long long)(b - a));
    __atomic_store_n(&frz[r], 0, __ATOMIC_RELEASE);
    plat_dec32(&nfrz);
    plat_inc64(&frz_count[why]);
}

// frz_lock held exclusively. Releases the readback watch's pages in the range too.
static void thaw_range_locked(uint64_t a, uint64_t n, int why) {
    if (!n || a >= RT_ADDRESS_LIMIT) return;
    rbw_release_locked(a, n);
    uint64_t r0 = a >> FRZ_SHIFT, r1 = (a + n - 1 < RT_ADDRESS_LIMIT ? a + n - 1 : RT_ADDRESS_LIMIT - 1) >> FRZ_SHIFT;
    for (uint64_t r = r0; r <= r1; r++) thaw_locked(r, why);
}

void mem_thaw(uint64_t a, uint64_t n) {
    plat_mutex_lock(&frz_lock);   // also when nothing is frozen: the hold keeps a read's buffer writable
    thaw_range_locked(a, n, 2);
    plat_mutex_unlock(&frz_lock);
}

// frz_lock held exclusively. Makes the committed pages of region r read-only when every one of them is read-write;
// reserved holes (heap pages given back) stay as they are, and thaw_locked finds the read-only runs again.
static int freeze_locked(uint64_t r) {
    uint64_t a = r << FRZ_SHIFT, end = a + FRZ_SIZE, run[16][2];
    int n = 0;
    for (uint64_t x = a, y; x < end; x = y) {
        int st = plat_mem_state(x, end, &y);
        if (st >= PLAT_PROT_NONE) {
            if (st != PLAT_PROT_RW || n == 16) return 0;
            run[n][0] = x, run[n][1] = y, n++;
        } else if (st != PLAT_MEM_RESERVED) return 0;
    }
    for (int i = 0; i < n; i++)
        if (!plat_mem_protect(run[i][0], run[i][1] - run[i][0], PLAT_PROT_READ)) {
            while (i--) plat_mem_protect(run[i][0], run[i][1] - run[i][0], PLAT_PROT_RW);
            return 0;
        }
    return n > 0;
}

int mem_freeze(uint64_t a) {
    if ((a & (FRZ_SIZE - 1)) || !watched(a, FRZ_SIZE)) return 0;
    uint64_t r = a >> FRZ_SHIFT;
    int ok = 0;
    plat_mutex_lock(&frz_lock);
    if (frz[r]) ok = 1;
    else if (thaw_ms[r] && (int32_t)((uint32_t)plat_now_ms() - thaw_ms[r]) < (int32_t)FRZ_HOLD_MS) ok = 0;   // |1 may be ahead
    else if (freeze_locked(r)) {
        __atomic_store_n(&frz[r], 1, __ATOMIC_RELEASE);
        plat_inc32(&nfrz);
        plat_inc64(&frz_count[0]);
        ok = 1;
    }
    plat_mutex_unlock(&frz_lock);
    return ok;
}

int mem_frozen(uint64_t a) { return a < RT_ADDRESS_LIMIT && __atomic_load_n(&frz[a >> FRZ_SHIFT], __ATOMIC_ACQUIRE); }

void mem_freeze_stats(uint64_t *frozen, uint64_t *freezes, uint64_t *fault_thaws, uint64_t *other_thaws) {
    *frozen = (uint64_t)__atomic_load_n(&nfrz, __ATOMIC_RELAXED);
    *freezes = (uint64_t)plat_xchg64(&frz_count[0], 0);
    *fault_thaws = (uint64_t)plat_xchg64(&frz_count[1], 0);
    *other_thaws = (uint64_t)plat_xchg64(&frz_count[2], 0) + (uint64_t)plat_xchg64(&frz_count[3], 0);
}

// The first write into a frozen region thaws it and retries. A fault in a region another thread thawed meanwhile
// retries too; any other fault goes on to the crash handler.
// The platform's write-fault hook (plat_mem_fault_hook): 1 retries the write.
static int thaw_fault(uint64_t a) {
    if (a >= RT_ADDRESS_LIMIT || !watched(a, 1)) return 0;
    plat_mutex_lock(&frz_lock);
    int was = frz[a >> FRZ_SHIFT];
    thaw_locked(a >> FRZ_SHIFT, 1);
    plat_mutex_unlock(&frz_lock);
    if (was) return 1;
    uint64_t end;
    return plat_mem_state(a & ~(PAGE - 1), (a & ~(PAGE - 1)) + PAGE, &end) == PLAT_PROT_RW;
}

// Mapping changes thaw the regions they touch and run under frz_lock, so no freeze sees them half done.
static void commit(uint64_t a, uint64_t n, const char *what) {
    plat_mutex_lock(&frz_lock);
    thaw_range_locked(a, n, 3);
    int ok = !n || plat_mem_commit(a, n);
    plat_mutex_unlock(&frz_lock);
    if (!ok) rt_fatal("memory: commit %s %#llx+%#llx failed", what, (unsigned long long)a, (unsigned long long)n);
}

static void decommit(uint64_t a, uint64_t n, const char *what) {
    plat_mutex_lock(&frz_lock);
    thaw_range_locked(a, n, 3);
    int ok = !n || plat_mem_decommit(a, n);
    plat_mutex_unlock(&frz_lock);
    if (!ok) rt_fatal("memory: decommit %s %#llx+%#llx failed", what, (unsigned long long)a, (unsigned long long)n);
}

static void protect(uint64_t a, uint64_t n, int prot, const char *what) {
    plat_mutex_lock(&frz_lock);
    thaw_range_locked(a, n, 3);
    int ok = !n || plat_mem_protect(a, n, prot);
    plat_mutex_unlock(&frz_lock);
    if (!ok) rt_fatal("memory: protect %s %#llx+%#llx failed", what, (unsigned long long)a, (unsigned long long)n);
}

// The process is re-run when a region is taken: Windows places DLLs, heaps and thread stacks at random addresses,
// and a fresh process gets a fresh layout.
static void reexec_or_fail(const char *what) {
    const char *e = cfg_get("TOTK_REEXEC");
    int n = e ? atoi(e) : 0;
    if (n >= REEXEC_LIMIT) rt_fatal("memory: %s is not free after %d attempts", what, n);
    char buf[16];
    snprintf(buf, sizeof buf, "%d", n + 1);
    plat_setenv("TOTK_REEXEC", buf);
    plat_reexec();
}

void mem_init(void) {
    if (L.pool) return;
    // Fixed window: modules, kernel region, host-function addresses.
    mods_lo = MOD_MAIN_BASE;
    mods_hi = align_up(rt_layout[rt_layout_count - 1].base + rt_layout[rt_layout_count - 1].size, 0x10000);
    if (mods_hi > RT_KERNEL_BASE) rt_fatal("memory: modules end at %#llx, inside the kernel region",
                                           (unsigned long long)mods_hi);
    if (!reserve_at(mods_lo, mods_hi - mods_lo, 0)) reexec_or_fail("the module window");
    if (!reserve_at(RT_KERNEL_BASE, RT_KERNEL_SIZE, 0)) reexec_or_fail("the kernel region");
    if (!reserve_at(RT_HOSTFN_BASE, RT_HOSTFN_SIZE, 0)) reexec_or_fail("the host-function window");

    // Stack and heap block, then the alias region above it, both searched below the module window.
    uint64_t low = 0, alias = 0;
    for (uint64_t at = LOW_SEARCH_FROM; at + LOW_SIZE <= mods_lo && !low; at += GiB)
        if (reserve_at(at, LOW_SIZE, 1)) low = at;
    if (!low) reexec_or_fail("a 6 GiB stack and heap block below 2^39");
    for (uint64_t at = align_up(low + LOW_SIZE, ALIAS_ALIGN); at + ALIAS_SIZE <= mods_lo && !alias; at += ALIAS_ALIGN)
        if (reserve_at(at, ALIAS_SIZE, 1)) alias = at;
    if (!alias) reexec_or_fail("a 64 GiB alias region below 2^39");
    if (rt_plugin_count)
        for (uint64_t sz = 256 * GiB; sz >= 16 * GiB && !plug.size; sz /= 2)
            for (uint64_t at = align_up(alias + ALIAS_SIZE, GiB); at + sz + GiB <= mods_lo && !plug.size; at += GiB)
                if (reserve_at(at, sz, 0)) plug = (RtRange){at, sz};

    plat_mem_fault_hook(thaw_fault);   // before the crash handler
    alias_pages = calloc(ALIAS_PAGES, 1);
    if (!alias_pages) rt_fatal("memory: cannot allocate the alias page map");
    alias_seen = calloc(ALIAS_PAGES, 1);
    if (!alias_seen) rt_fatal("memory: cannot allocate the alias history map");
    // totk.ini is read here, once the address space is claimed and before the first setting: the pool size below
    // depends on TOTK_APP_POOL and on the resolution settings (resolution.c decides them once, on this first call).
    cfg_init();
    const char *pool = cfg_get("TOTK_APP_POOL");
    L = (RtGuestLayout){
        .aslr = {low, RT_ADDRESS_LIMIT - low},
        .stack = {low + STACK_OFF, STACK_SIZE},
        .heap = {low + HEAP_OFF, HEAP_CAP},
        .alias = {alias, ALIAS_SIZE},
        .kernel = {RT_KERNEL_BASE, RT_KERNEL_SIZE},
        .hostfn = {RT_HOSTFN_BASE, RT_HOSTFN_SIZE},
        .pool = pool && *pool ? strtoull(pool, NULL, 0) : DEFAULT_POOL + res_heap_extra_bytes() +
                res_shadow_budget_extra_bytes(),
    };
    if (!L.pool) rt_fatal("memory: TOTK_APP_POOL is 0");
    if (res_shadow_budget_extra_bytes())
        rt_log("shadow budget test: runtime application ceiling %.1f MiB (usual %.1f MiB)",
               (double)L.pool / (1024.0 * 1024.0), (double)DEFAULT_POOL / (1024.0 * 1024.0));
}

const RtGuestLayout *mem_layout(void) { return &L; }

// A range inside one watched reservation (stack and heap block, or alias region) only.
static uint64_t written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max, int reset) {
    if (!max || !size) return 0;
    if (!watched(addr, size)) return UINT64_MAX;
    return plat_mem_written(addr, size, pages, max, reset);
}

uint64_t mem_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    return written_pages(addr, size, pages, max, 1);
}

uint64_t mem_written_peek(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    return written_pages(addr, size, pages, max, 0);
}

static uint64_t image_bytes(void) {
    uint64_t n = 0;
    for (int i = 0; i < ldr_count(); i++) n += ldr_module(i)->size;
    return align_up(n, PAGE);
}

static int overlaps(uint64_t a, uint64_t n, uint64_t b, uint64_t m) { return a < b + m && b < a + n; }
static int inside(uint64_t a, uint64_t n, RtRange r) { return a >= r.base && n <= r.size && a - r.base <= r.size - n; }

// ---- 0x01 SetHeapSize
uint32_t mem_set_heap_size(uint64_t size, uint64_t *addr) {
    plat_mutex_lock(&lock);
    if (size > HEAP_CAP || size % 0x200000 || size + image_bytes() > L.pool) {
        plat_mutex_unlock(&lock);
        return R_INVALID_STATE;
    }
    if (size > heap_size) commit(L.heap.base + heap_size, size - heap_size, "heap");
    if (size < heap_size) decommit(L.heap.base + size, heap_size - size, "heap");
    heap_size = size;
    plat_mutex_unlock(&lock);
    if (addr) *addr = L.heap.base;
    return R_OK;
}

// ---- module data permissions (0x02, 0x03) and module pages for QueryMemory
static int module_index(uint64_t a) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (a - m->base < m->size) return i;
    }
    return -1;
}

static uint8_t *perm_table(int i) {   // under lock
    if (!module_perm[i]) {
        const RtLoaded *m = ldr_module(i);
        size_t n = (m->size - m->data_off) / PAGE;
        module_perm[i] = malloc(n);
        if (!module_perm[i]) rt_fatal("memory: module permission table");
        memset(module_perm[i], PERM_RW, n);
    }
    return module_perm[i];
}

static unsigned module_page_perm(int i, uint64_t off) {   // under lock
    const RtLoaded *m = ldr_module(i);
    if (off < m->data_off) return off < align_up(m->text_end, PAGE) ? PERM_RX : PERM_R;
    return module_perm[i] ? module_perm[i][(off - m->data_off) / PAGE] : PERM_RW;
}

// The module whose data segment holds [a, a+n), or -1.
static int module_data(uint64_t a, uint64_t n) {
    int i = module_index(a);
    if (i < 0) return -1;
    const RtLoaded *m = ldr_module(i);
    uint64_t off = a - m->base;
    return off >= m->data_off && n <= m->size - off ? i : -1;
}

uint32_t mem_set_permission(uint64_t a, uint64_t n, uint32_t perm) {
    if (a & (PAGE - 1)) return R_INVALID_ADDRESS;
    if (!n || (n & (PAGE - 1))) return R_INVALID_SIZE;
    if (perm != PERM_NONE && perm != PERM_R && perm != PERM_RW) return R_INVALID_NEW_PERM;
    int i = module_data(a, n);
    if (i < 0) return R_INVALID_STATE;
    const RtLoaded *m = ldr_module(i);
    plat_mutex_lock(&lock);
    uint8_t *t = perm_table(i) + (a - m->base - m->data_off) / PAGE;
    for (uint64_t p = 0; p < n / PAGE; p++)
        if (t[p] & ATTR_PERMISSION_LOCKED) {
            plat_mutex_unlock(&lock);
            return R_INVALID_STATE;
        }
    memset(t, (int)perm, n / PAGE);
    protect(a, n, perm == PERM_RW ? PLAT_PROT_RW : perm == PERM_R ? PLAT_PROT_READ : PLAT_PROT_NONE, "module data");
    plat_mutex_unlock(&lock);
    rt_log("%s data permission +%#llx size %#llx perm %u", m->name, (unsigned long long)(a - m->base),
           (unsigned long long)n, perm);
    return R_OK;
}

// The only module attribute the SDK sets is the irreversible RELRO lock.
uint32_t mem_set_attribute(uint64_t a, uint64_t n, uint32_t mask, uint32_t at) {
    if (a & (PAGE - 1)) return R_INVALID_ADDRESS;
    if (!n || (n & (PAGE - 1))) return R_INVALID_SIZE;
    if (mask != ATTR_PERMISSION_LOCKED || at != ATTR_PERMISSION_LOCKED) return R_INVALID_NEW_PERM;
    int i = module_data(a, n);
    if (i < 0) return R_INVALID_STATE;
    const RtLoaded *m = ldr_module(i);
    plat_mutex_lock(&lock);
    uint8_t *t = perm_table(i) + (a - m->base - m->data_off) / PAGE;
    for (uint64_t p = 0; p < n / PAGE; p++) t[p] |= ATTR_PERMISSION_LOCKED;
    plat_mutex_unlock(&lock);
    return R_OK;
}

// ---- 0x04/0x05 MapMemory, UnmapMemory: thread stacks move from heap, alias or a module's .data/.bss into the stack
// region by copy; the source is inaccessible while moved and gets the contents back on unmap.
static int alias_all_mapped(uint64_t a, uint64_t n) {   // under lock
    uint64_t first = (a - L.alias.base) / PAGE;
    for (uint64_t i = 0; i < n / PAGE; i++)
        if (!alias_pages[first + i]) return 0;
    return 1;
}

// PokiNative: 1 when [a, a+n) lies in the writable part (.data/.bss) of a loaded module. Violet keeps some thread stacks
// there (the vibration thread's, in main's .bss), and Horizon lets MapMemory move such a stack like a heap one.
static int in_module_data(uint64_t a, uint64_t n) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (inside(a, n, (RtRange){m->base + m->data_off, m->size - m->data_off})) return 1;
    }
    return 0;
}

static uint32_t stack_move(int unmap, uint64_t dst, uint64_t src, uint64_t n) {
    if (!n || ((dst | src | n) & (PAGE - 1))) return R_INVALID_ADDRESS;
    if (!inside(dst, n, L.stack)) return R_INVALID_REGION;
    int in_heap = inside(src, n, (RtRange){L.heap.base, heap_size});
    int in_alias = inside(src, n, L.alias);
    if (!in_heap && !in_alias && !in_module_data(src, n)) return R_INVALID_REGION;
    plat_mutex_lock(&lock);
    uint32_t r = R_OK;
    if (in_alias && !alias_all_mapped(src, n)) {
        r = R_INVALID_REGION;
        goto out;
    }
    unsigned found = nstack_maps;
    for (unsigned i = 0; i < nstack_maps; i++)
        if (stack_maps[i].dst == dst && stack_maps[i].src == src && stack_maps[i].size == n) found = i;
    if (unmap) {
        if (found == nstack_maps) {
            r = R_INVALID_STATE;
            goto out;
        }
        protect(src, n, PLAT_PROT_RW, "moved stack source");
        memcpy((void *)(uintptr_t)src, (const void *)(uintptr_t)dst, n);
        decommit(dst, n, "moved stack");
        stack_maps[found] = stack_maps[--nstack_maps];
    } else {
        if (nstack_maps == MAX_STACK_MAPS) {
            r = R_INVALID_STATE;
            goto out;
        }
        for (unsigned i = 0; i < nstack_maps; i++)
            if (overlaps(dst, n, stack_maps[i].dst, stack_maps[i].size) ||
                overlaps(src, n, stack_maps[i].src, stack_maps[i].size)) {
                r = R_INVALID_REGION;
                goto out;
            }
        commit(dst, n, "moved stack");
        memcpy((void *)(uintptr_t)dst, (const void *)(uintptr_t)src, n);
        protect(src, n, PLAT_PROT_NONE, "moved stack source");
        stack_maps[nstack_maps++] = (StackMap){dst, src, n};
    }
out:
    plat_mutex_unlock(&lock);
    return r;
}

uint32_t mem_map(uint64_t dst, uint64_t src, uint64_t n) { return stack_move(0, dst, src, n); }
uint32_t mem_unmap(uint64_t dst, uint64_t src, uint64_t n) { return stack_move(1, dst, src, n); }

// ---- 0x2C/0x2D MapPhysicalMemory, UnmapPhysicalMemory. Horizon maps only the still-unmapped pages of the range and
// leaves mapped pages and their contents alone; TotK's heaps grow by re-mapping ranges they partly own.
static void alias_runs(uint64_t first, uint64_t count, uint8_t want, int do_commit) {   // under lock
    uint64_t i = 0;
    while (i < count) {
        if (alias_pages[first + i] != want) { i++; continue; }
        uint64_t j = i;
        while (j < count && alias_pages[first + j] == want) j++;
        uint64_t a = L.alias.base + (first + i) * PAGE, n = (j - i) * PAGE;
        if (do_commit) commit(a, n, "physical memory");
        else decommit(a, n, "physical memory");
        memset(alias_pages + first + i, !want, j - i);
        if (do_commit) {
            memset(alias_seen + first + i, 1, j - i);
            if (first + j - 1 > alias_hi) alias_hi = first + j - 1;
        }
        i = j;
    }
}

static uint32_t alias_map(int unmap, uint64_t a, uint64_t n) {
    if (!n || ((a | n) & (PAGE - 1))) return R_INVALID_ADDRESS;
    if (!inside(a, n, L.alias)) return R_INVALID_REGION;
    uint64_t first = (a - L.alias.base) / PAGE, count = n / PAGE;
    plat_mutex_lock(&lock);
    uint32_t r = R_OK;
    uint64_t fresh_bytes = 0, image_used = 0, headroom = 0;
    if (unmap) {
        for (unsigned i = 0; i < nstack_maps; i++)
            if (overlaps(a, n, stack_maps[i].src, stack_maps[i].size)) {
                r = R_INVALID_REGION;
                goto out;
            }
        uint64_t released = 0;
        for (uint64_t i = 0; i < count; i++) released += alias_pages[first + i];
        alias_runs(first, count, 1, 0);
        alias_bytes -= released * PAGE;
    } else {
        uint64_t fresh = 0;
        for (uint64_t i = 0; i < count; i++) fresh += !alias_pages[first + i];
        fresh_bytes = fresh * PAGE;
        image_used = image_bytes();
        uint64_t used = alias_bytes + heap_size + image_used;
        headroom = used < L.pool ? L.pool - used : 0;
        if (used > L.pool || fresh_bytes > headroom) {
            r = R_LIMIT_REACHED;   // the SDK maps LimitReached to its recoverable out-of-memory result
            goto out;
        }
        alias_runs(first, count, 0, 1);
        alias_bytes += fresh * PAGE;
    }
out:
    plat_mutex_unlock(&lock);
    if (r == R_LIMIT_REACHED) {
        static int limit_explained;
        rt_log("MapPhysicalMemory %#llx+%#llx failed %#x (new %#llx, free %#llx, alias %#llx, heap %#llx, modules %#llx, pool %#llx)",
               (unsigned long long)a, (unsigned long long)n, r, (unsigned long long)fresh_bytes,
               (unsigned long long)headroom, (unsigned long long)alias_bytes, (unsigned long long)heap_size,
               (unsigned long long)image_used, (unsigned long long)L.pool);
        if (__atomic_exchange_n(&limit_explained, 1, __ATOMIC_RELAXED) == 0)
            rt_log("MapPhysicalMemory: this LimitReached is expected - the port models the retail application pool "
                   "(%.1f GiB, the Switch's own limit) and the SDK probes past it at boot; every caller recovers",
                   L.pool / 1073741824.0);
    } else if (r) {
        static int region_explained;
        rt_log("%sMapPhysicalMemory %#llx+%#llx failed %#x (alias %#llx used, heap %#llx)", unmap ? "Un" : "",
               (unsigned long long)a, (unsigned long long)n, r, (unsigned long long)alias_bytes,
               (unsigned long long)heap_size);
        if (r == R_INVALID_REGION && __atomic_exchange_n(&region_explained, 1, __ATOMIC_RELAXED) == 0)
            rt_log("UnMapPhysicalMemory: this InvalidRegion is expected - the SDK releases a region the pool never "
                   "mapped (its cleanup after a failed probe) and recovers");
    }
    return r;
}

uint32_t mem_map_physical(uint64_t a, uint64_t n) { return alias_map(0, a, n); }
uint32_t mem_unmap_physical(uint64_t a, uint64_t n) { return alias_map(1, a, n); }

// The crash reporter's question about a fault address in the alias region: is the page currently mapped,
// was it ever mapped (then freed), and where does the mapped/history frontier sit - this separates a
// never-mapped page (the allocator handed out an address it never arranged to back) from a page freed
// under us (a bookkeeping desync of our own). Locked, and only ever called on the crash path.
void mem_alias_fault_info(uint64_t a) {
    if (a < L.alias.base || a >= L.alias.base + L.alias.size) return;
    plat_mutex_lock(&lock);
    uint64_t first = (a - L.alias.base) / PAGE;
    int cur = alias_pages ? alias_pages[first] : -1, seen = alias_seen ? alias_seen[first] : -1;
    uint64_t hi = alias_hi < ALIAS_PAGES ? L.alias.base + (alias_hi + 1) * PAGE : 0;
    uint64_t below = 0, above = 0;
    if (alias_seen) {
        for (uint64_t i = first; i-- > 0 && !below;)
            if (alias_seen[i]) below = L.alias.base + (i + 1) * PAGE;
        for (uint64_t i = first + 1; i < ALIAS_PAGES && !above; i++)
            if (alias_seen[i]) above = L.alias.base + i * PAGE;
    }
    plat_mutex_unlock(&lock);
    rt_log("alias: the fault page is %s, was %s mapped; mapped high-water %#llx, nearest history below %#llx above %#llx",
           cur > 0 ? "mapped" : cur == 0 ? "unmapped" : "?", seen > 0 ? "once" : "never",
           (unsigned long long)hi, (unsigned long long)below, (unsigned long long)above);
}

// ---- 0x06 QueryMemory
// The region around a that no known region covers: everything else below 2^39 belongs to the host and is reported
// as taken (Code, RX), so the SDK never picks it.
static void taken_gap(uint64_t a, uint64_t *base, uint64_t *size) {
    uint64_t lo = 0, hi = RT_ADDRESS_LIMIT;
    RtRange known[3 + MOD_COUNT + 2 + MAX_EXTRA];
    int n = 0;
    known[n++] = (RtRange){L.aslr.base, LOW_SIZE};
    known[n++] = L.alias;
    known[n++] = L.kernel;
    known[n++] = L.hostfn;
    if (module_window_gaps && plug.size) known[n++] = plug;
    for (int i = 0; i < ldr_count(); i++) known[n++] = (RtRange){ldr_module(i)->base, ldr_module(i)->size};
    for (unsigned i = 0; i < nextras && n < (int)(sizeof known / sizeof *known); i++)
        known[n++] = (RtRange){extras[i].base, extras[i].size};
    for (int i = 0; i < n; i++) {
        uint64_t e = known[i].base + known[i].size;
        if (e <= a && e > lo) lo = e;
        if (known[i].base > a && known[i].base < hi) hi = known[i].base;
    }
    *base = lo;
    *size = hi - lo;
}

static uint64_t run_end(const uint8_t *p, uint64_t i, uint64_t n, uint8_t v) {
    while (i < n && (i & 7)) { if (p[i] != v) return i; i++; }
    uint64_t w = v ? 0x0101010101010101ull : 0;
    while (i + 8 <= n && *(const uint64_t *)(p + i) == w) i += 8;
    while (i < n && p[i] == v) i++;
    return i;
}

static uint64_t run_start(const uint8_t *p, uint64_t i, uint8_t v) {   // first index of the run that ends at i
    while (i > 0 && (i & 7)) { if (p[i - 1] != v) return i; i--; }
    uint64_t w = v ? 0x0101010101010101ull : 0;
    while (i >= 8 && *(const uint64_t *)(p + i - 8) == w) i -= 8;
    while (i > 0 && p[i - 1] == v) i--;
    return i;
}

uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    RtMemoryInfo r = {.base = a & ~(PAGE - 1), .size = PAGE};
    uint64_t low = L.aslr.base;
    plat_mutex_lock_shared(&lock);
    int mi;
    const Extra *x = NULL;
    for (unsigned i = 0; i < nextras && !x; i++)
        if (a - extras[i].base < extras[i].size) x = &extras[i];
    if (x) {
        r = (RtMemoryInfo){.base = x->base, .size = x->size, .state = x->state, .perm = x->perm};
        plat_mutex_unlock_shared(&lock);
        if (out) *out = r;
        return R_OK;
    }
    if (a >= RT_ADDRESS_LIMIT) {
        r.base = RT_ADDRESS_LIMIT;
        r.size = 0 - RT_ADDRESS_LIMIT;
        r.state = ST_INACCESSIBLE;
    } else if (a < low) {
        r.base = 0;
        r.size = low;
        r.state = ST_FREE;
    } else if (a < low + LOW_SIZE) {
        uint64_t heap = L.heap.base;
        if (a >= heap && a < heap + heap_size) {
            r = (RtMemoryInfo){.base = heap, .size = heap_size, .state = ST_NORMAL, .perm = PERM_RW};
        } else if (a < heap) {
            r = (RtMemoryInfo){.base = low, .size = heap - low, .state = ST_FREE};
        } else {
            r = (RtMemoryInfo){.base = heap + heap_size, .size = low + LOW_SIZE - heap - heap_size, .state = ST_FREE};
        }
    } else if (a - L.alias.base < L.alias.size) {
        uint64_t p = (a - L.alias.base) / PAGE;
        uint8_t v = alias_pages[p];
        uint64_t s = run_start(alias_pages, p, v), e = run_end(alias_pages, p, ALIAS_PAGES, v);
        r = (RtMemoryInfo){.base = L.alias.base + s * PAGE, .size = (e - s) * PAGE, .state = v ? ST_NORMAL : ST_FREE,
                           .perm = v ? PERM_RW : PERM_NONE};
    } else if ((mi = module_index(a)) >= 0) {
        const RtLoaded *m = ldr_module(mi);
        uint64_t off = (a - m->base) & ~(PAGE - 1), lo = off, hi = off + PAGE;
        unsigned perm = module_page_perm(mi, off);
        int data = off >= m->data_off;
        uint64_t limit = data ? m->data_off : 0, end = data ? m->size : m->data_off;
        while (lo > limit && module_page_perm(mi, lo - PAGE) == perm) lo -= PAGE;
        while (hi < end && module_page_perm(mi, hi) == perm) hi += PAGE;
        r = (RtMemoryInfo){.base = m->base + lo, .size = hi - lo, .state = data ? ST_CODEDATA : ST_CODE,
                           .perm = perm & 7, .attr = perm & ATTR_PERMISSION_LOCKED};
    } else if (a - L.kernel.base < L.kernel.size) {
        r = (RtMemoryInfo){.base = L.kernel.base, .size = L.kernel.size, .state = ST_THREADLOCAL, .perm = PERM_RW};
    } else if (a - L.hostfn.base < L.hostfn.size) {
        r = (RtMemoryInfo){.base = L.hostfn.base, .size = L.hostfn.size, .state = ST_INACCESSIBLE};
    } else if (module_window_gaps && a - plug.base < plug.size) {
        r = (RtMemoryInfo){.base = plug.base, .size = plug.size, .state = ST_FREE};
    } else {
        taken_gap(a, &r.base, &r.size);
        r.state = ST_CODE;
        r.perm = PERM_RX;
        // With an exefs plugin, a taken gap is not code: exlaunch finds modules by walking QueryMemory from 0 and
        // counts every Code RX block as one, so a Code RX gap shifts its module index (main must be the second).
        if (module_window_gaps) {
            r.state = ST_INACCESSIBLE;
            r.perm = PERM_NONE;
        }
    }
    // Moved stacks: the destination is Stack, the source Normal without access; free and normal regions around them
    // are clipped (MNG services.c).
    for (unsigned i = 0; i < nstack_maps; i++) {
        const StackMap *m = &stack_maps[i];
        uint64_t end = m->dst + m->size, send = m->src + m->size;
        if (a >= m->dst && a < end) {
            r = (RtMemoryInfo){.base = m->dst, .size = m->size, .state = ST_STACK, .perm = PERM_RW};
            break;
        }
        if (a >= m->src && a < send) {
            r = (RtMemoryInfo){.base = m->src, .size = m->size, .state = ST_NORMAL, .perm = PERM_NONE, .attr = 4};
            break;
        }
        uint64_t lo = r.base, hi = r.base + r.size;
        uint64_t b = r.state == ST_FREE ? m->dst : r.state == ST_NORMAL ? m->src : 0;
        uint64_t e = b + m->size;
        if (!b) continue;
        if (e <= a && e > lo) lo = e;
        if (b > a && b < hi) hi = b;
        r.base = lo;
        r.size = hi - lo;
    }
    // PokiNative: extra regions (an exefs plugin's aliases, rtld's image) are their own blocks: clip the one around them.
    for (unsigned i = 0; i < nextras; i++) {
        uint64_t lo = r.base, hi = r.base + r.size, b = extras[i].base, e = b + extras[i].size;
        if (e <= a && e > lo) lo = e;
        if (b > a && b < hi) hi = b;
        r.base = lo;
        r.size = hi - lo;
    }
    plat_mutex_unlock_shared(&lock);
    if (out) *out = r;
    return R_OK;
}

// ---- GetInfo memory ids
int mem_info(uint32_t id, uint64_t *out) {
    uint64_t v;
    switch (id) {
    case 2: v = L.alias.base; break;
    case 3: v = L.alias.size; break;
    case 4: v = L.heap.base; break;
    case 5: v = L.heap.size; break;
    case 6: case 21: v = L.pool; break;
    case 7: case 22:
        plat_mutex_lock_shared(&lock);
        v = image_bytes() + heap_size + alias_bytes;
        plat_mutex_unlock_shared(&lock);
        break;
    case 12: v = L.aslr.base; break;
    case 13: v = L.aslr.size; break;
    case 14: v = L.stack.base; break;
    case 15: v = L.stack.size; break;
    case 16: v = SYSTEM_RESOURCE_BUDGET; break;
    case 17: v = sizeof stack_maps + ALIAS_PAGES; break;   // system resource in use: our bookkeeping
    case 28: v = 0; break;   // AliasRegionExtraSize: no kernel-owned extension
    default: return 0;
    }
    *out = v;
    return 1;
}

// ---- kernel region: power-of-two blocks, a free list per size, bump allocation with lazy commit.
#define KCLASSES 29          // 64 B .. 256 MiB
#define KMIN_SHIFT 6
#define KCOMMIT 0x10000ull
typedef struct KFree { struct KFree *next; } KFree;
static KFree *kfree_list[KCLASSES];
static uint64_t kbump, kcommitted;
static PlatMutex klock = PLAT_MUTEX_INIT;

static int kclass(uint64_t size) {
    int s = KMIN_SHIFT;
    while ((1ull << s) < size) s++;
    return s - KMIN_SHIFT;
}

void *mem_kernel_alloc(uint64_t size, uint64_t align) {
    if (!L.pool) rt_fatal("mem_kernel_alloc before mem_init");
    if (align > KCOMMIT || (align & (align - 1))) rt_fatal("mem_kernel_alloc: alignment %#llx", (unsigned long long)align);
    uint64_t want = size > align ? size : align;
    int k = kclass(want ? want : 1);
    if (k >= KCLASSES) rt_fatal("mem_kernel_alloc: %#llx bytes", (unsigned long long)size);
    uint64_t bytes = 1ull << (k + KMIN_SHIFT), al = bytes < KCOMMIT ? bytes : KCOMMIT;
    plat_mutex_lock(&klock);
    KFree *f = kfree_list[k];
    void *p;
    if (f) {
        kfree_list[k] = f->next;
        p = f;
    } else {
        uint64_t a = align_up(kbump ? kbump : RT_KERNEL_BASE, al);
        if (a + bytes > RT_KERNEL_BASE + RT_KERNEL_SIZE) rt_fatal("kernel region exhausted (%#llx bytes)",
                                                                  (unsigned long long)bytes);
        uint64_t need = align_up(a + bytes, KCOMMIT);
        if (!kcommitted) kcommitted = RT_KERNEL_BASE;
        if (need > kcommitted) {
            commit(kcommitted, need - kcommitted, "kernel region");
            kcommitted = need;
        }
        kbump = a + bytes;
        p = (void *)(uintptr_t)a;
    }
    plat_mutex_unlock(&klock);
    memset(p, 0, size ? size : 1);
    return p;
}

// ---- PokiNative: spare memory the runtime writes for the game to read, within 2 GiB after a given address, so a 32-bit
// offset from a file the game unpacked reaches it (data_patch.c msgtext: message lines the runtime writes). Violet
// keeps its heap at 0 and takes all its memory with MapPhysicalMemory, at addresses spread over the 64 GiB alias
// region, so the file sits there: the first 64 KiB run of unmapped alias pages above it is taken. The game reads the
// offset as signed: a run near the top of the 4 GiB window (offset 0xfffedff0) gave an empty text, so the window is
// the 2 GiB after the address.
// Its pages count as mapped in alias_pages, so QueryMemory reports them taken and the game's address choice passes
// them by, but not in alias_bytes, so the game's pool keeps its full size. Within a run, bump allocation; never freed.
// Above the heap's cap (the end of the stack and heap block) is the place for a file in the heap.
#define SPARE_RUN 0x10000ull
static uint64_t srun, sbump;   // current run in the alias region and the next free byte in it
static uint64_t hbump, hcommitted;

static int within(uint64_t a, uint64_t size, uint64_t after) {
    return a > after && a + size - after <= 0x7FFFFFFFull;
}

void *mem_spare_near(uint64_t after, uint64_t size) {
    if (!L.pool) rt_fatal("mem_spare_near before mem_init");
    if (!size || size > SPARE_RUN) return NULL;
    void *p = NULL;
    plat_mutex_lock(&lock);
    uint64_t a = align_up(sbump, 16);
    if (srun && a + size <= srun + SPARE_RUN && within(a, size, after)) {
        sbump = a + size;
        p = (void *)(uintptr_t)a;
    } else if (inside(after, 1, L.alias)) {
        uint64_t top = after + 0x7FFFFFFFull - SPARE_RUN;
        if (top > L.alias.base + L.alias.size - SPARE_RUN) top = L.alias.base + L.alias.size - SPARE_RUN;
        uint64_t pages = SPARE_RUN / PAGE;
        for (uint64_t r = align_up(after + 1, SPARE_RUN); r <= top && !p; r += SPARE_RUN) {
            uint64_t first = (r - L.alias.base) / PAGE, i = 0;
            while (i < pages && !alias_pages[first + i]) i++;
            if (i < pages) continue;
            commit(r, SPARE_RUN, "spare memory");
            memset(alias_pages + first, 1, pages);
            srun = r, sbump = r + size;
            p = (void *)(uintptr_t)r;
        }
    } else {
        uint64_t lo = L.heap.base + L.heap.size, hi = L.aslr.base + LOW_SIZE;
        a = align_up(hbump ? hbump : lo, 16);
        if (a + size <= hi && within(a, size, after)) {
            uint64_t need = align_up(a + size, SPARE_RUN);
            if (!hcommitted) hcommitted = lo;
            if (need > hcommitted) commit(hcommitted, need - hcommitted, "spare memory"), hcommitted = need;
            hbump = a + size;
            p = (void *)(uintptr_t)a;
        }
    }
    plat_mutex_unlock(&lock);
    return p;
}

void mem_kernel_free(void *p, uint64_t size) {
    if (!p) return;
    uint64_t a = (uintptr_t)p;
    if (a - RT_KERNEL_BASE >= RT_KERNEL_SIZE) rt_fatal("mem_kernel_free(%p): not in the kernel region", p);
    int k = kclass(size ? size : 1);
    // A block allocated with a larger alignment sits in a larger class; freeing it into the smaller class only
    // wastes the rest.
    plat_mutex_lock(&klock);
    KFree *f = p;
    f->next = kfree_list[k];
    kfree_list[k] = f;
    plat_mutex_unlock(&klock);
}

// ---- PokiNative: regions of exefs plugins (plugin.c)
// Reports [base, base+size) as state/perm in QueryMemory; turns on the module-window gap rule above. 0 when full.
int mem_extra_add(uint64_t base, uint64_t size, uint32_t state, uint32_t perm) {
    plat_mutex_lock(&lock);
    int ok = nextras < MAX_EXTRA;
    if (ok) extras[nextras++] = (Extra){base, size, state, perm};
    module_window_gaps = 1;
    plat_mutex_unlock(&lock);
    return ok;
}

void mem_extra_remove(uint64_t base) {
    plat_mutex_lock(&lock);
    for (unsigned i = 0; i < nextras; i++)
        if (extras[i].base == base) {
            extras[i] = extras[--nextras];
            break;
        }
    plat_mutex_unlock(&lock);
}

// Commits [a, a+n) read-write where the guest may map memory of its own choosing: free pages of the stack and heap
// block (outside the heap, moved stacks and other extra regions) or of the alias region. 1 on success.
int mem_commit_free(uint64_t a, uint64_t n) {
    if ((a | n) & (PAGE - 1) || !n) return 0;
    RtMemoryInfo r;
    mem_query(a, &r);
    if (r.state != ST_FREE || a + n > r.base + r.size) return 0;
    // the stack region counts (free pages there are free on hardware too): only moved stacks and extras are taken
    int in_low = inside(a, n, (RtRange){L.aslr.base, LOW_SIZE}) && !overlaps(a, n, L.heap.base, L.heap.size);
    plat_mutex_lock_shared(&lock);
    for (unsigned i = 0; i < nstack_maps && in_low; i++)
        if (overlaps(a, n, stack_maps[i].dst, stack_maps[i].size)) in_low = 0;
    for (unsigned i = 0; i < nextras; i++)
        if (overlaps(a, n, extras[i].base, extras[i].size)) in_low = 0;
    plat_mutex_unlock_shared(&lock);
    int in_alias = inside(a, n, L.alias);
    int in_plug = module_window_gaps && inside(a, n, plug);
    if (!in_low && !in_alias && !in_plug) return 0;
    commit(a, n, "process memory map");
    if (in_alias) {   // taken, so the game's MapPhysicalMemory does not hand these pages out again
        plat_mutex_lock(&lock);
        memset(alias_pages + (a - L.alias.base) / PAGE, 1, n / PAGE);
        plat_mutex_unlock(&lock);
    }
    return 1;
}

void mem_decommit_free(uint64_t a, uint64_t n) {
    decommit(a, n, "process memory map");
    if (inside(a, n, L.alias)) {
        plat_mutex_lock(&lock);
        memset(alias_pages + (a - L.alias.base) / PAGE, 0, n / PAGE);
        plat_mutex_unlock(&lock);
    }
}
