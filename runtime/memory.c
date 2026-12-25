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
#include "sha256.h"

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

int mem_rbw_armed(void) {
    return rbw && __atomic_load_n(&rbw_armed, __ATOMIC_RELAXED) != 0;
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
// The rewind's snapshot or restore (the section below) sets snap_hold while it copies under frz_lock: a write
// fault into a covered page - a frozen watched page, or a module data run the snapshot holds read-only for the
// copy - waits for the copy to settle the pages instead of racing the memcpy or dying on the crash handler.
static volatile int snap_hold;

// The corruption family's write watch (runs 145-152, TOTK_REWIND_WATCH_ADDR): the address's page is armed
// read-only at restore-complete; write faults are reported through kern_rewind_watch_report (the guest
// writer's pc/lr/registers) and the page goes back to read-write. Run 151's lesson: the one-shot disarmed on
// the page's UNRELATED first write (0x61888ddc8), leaving the target 0x61888d700 unnamed - the watch is
// persistent now: the heartbeat re-arms the page once per round (mem_watch_rearm), every writer on the page
// reports once per round, the exact target word is flagged TARGET. bar358: the 64-report budget
// spends on TARGET hits ONLY (a hot page's churn cannot end the watch); bar360 adds a 10000-fault
// non-target backstop, so the watch ends on the target's name, the backstop, or run death. The watched() guard keeps the arm inside the regions the
// fault hook can reach.
static uint64_t watch_addr;          // the armed page (0 = disarmed) - the WATCH_ALL sweep arms
                                     // up to WATCH_MAX pages at once (the NULL-family objects vary
                                     // per run; one page per 5 s round missed every writer)
static uint64_t watch_target;        // the exact word the family watches
static uint32_t watch_faults;        // bar360 (the review): every handed-back page fault, target or not -
                                     // the non-target backstop's clock (a never-hit target must not
                                     // fault/thaw/mprotect the hot page forever)
#define WATCH_MAX 8
static uint64_t watch_pages[WATCH_MAX];   // the additionally armed pages (0 = empty slot)
static int watch_page_n;
static int watch_hit(uint64_t page) {
    if (watch_addr && page == watch_addr) return 1;
    for (int i = 0; i < watch_page_n; i++) if (watch_pages[i] == page) return 1;
    return 0;
}
static void watch_take(uint64_t page) {   // remove from the armed set (the fault hands it back RW)
    if (watch_addr == page) { watch_addr = 0; return; }
    for (int i = 0; i < watch_page_n; i++)
        if (watch_pages[i] == page) { watch_pages[i] = watch_pages[--watch_page_n]; return; }
}
// The kernel's writers ask: this page is watch-armed READ-ONLY by the WATCH_ALL sweep - a write here
// is legal (the fault thaws, reports the writer, the retry lands; the sweep re-arms later), it just
// reads as not-RW to plat_mem_writable. The frame kick's delivery guard ORs this in (run278: every
// presenter lock word sat on an armed page and the kick's guard refused all 21 - a bare-wake-only
// kick is the dishonest shape the owner assert punishes).
int mem_watch_armed(uint64_t addr) {
    uint64_t page = addr & ~(PAGE - 1);
    return watch_hit(page);
}
static volatile int watch_rearm;     // the page was un-protected - re-arm at the next heartbeat round
static int watch_reports;            // reports so far; 64 ends the watch

// bar367: the word-precise watch (TOTK_REWIND_WATCH_TRACE, set by the replay's arm site via
// mem_watch_trace; 0 = the page-wide one-shot, the runs-145+ rhythm). bar366-a's structural
// lesson: the page-wide one-shot hands the WHOLE page back read-write at the FIRST writer's
// store, and the one-shot fold store slips through that open window - the restore-phase first
// writer (GetTlsValue) disarmed the page before round 1 ever re-armed it, so no round cadence,
// however fast, can catch the fold. Trace mode reports the first faulting writer PER WORD:
// the page stays read-only, the word is recorded, and only the SAME word's next fault (the
// store's retry) opens the page - for exactly that store - until the round head
// (mem_watch_rearm, a fresh generation) re-protects. A neighbor's store can never write
// through another word's open window unnamed: every word reports once per round.
static int watch_trace;              // 1 = the word-precise net (set once at arm time)
typedef struct { uint64_t word; int gen; } WatchPass;
static WatchPass watch_pass[16];     // this generation's reported words (a later fault = the pass)
static int watch_gen;                // the round head's generation: stale entries die by gen

// The garbage-slot poll (bar310's one-shot lesson): the persistent watch names a page's FIRST writer
// per round, so a hot page hides the TARGET word's writer behind an earlier unrelated store - and the
// tick-garbage family (0x5ff1d7000+0xd8, a nn::os tick the reborn code dereferences as a pointer) is a
// HOT page (the waiter registrations write it). This poll needs no fault: each heartbeat round reads
// the 128-byte window around the watched word and logs every changed qword (a change timeline of the
// garbage slot that survives the one-shot budget). The arm seeds the shadow from live memory, so a
// logged change is always a post-arm event.
static uint64_t watch_shadow[16];
// bar339: the head heal - the CURE side pivot. bar335/336/337 photographed the crash
// mechanism: a post-restore re-registration pass NULLS (or low-32-truncates) a held
// container's HEAD qword, and the consumer walks head+0x98 / head+0x340 off the dead
// head. The hunt instruments name the writer when they can; the cure restores the word
// before the consumer reaches it: a target word that read as a DEAD HEAD is written
// back to its LAST SEEN value - the arm-time capture-true word, or the last live
// relink (338a proved the nonzero rewrites are live state the heal NEVER touches).
// Called from the poll (the 5 s safety net) and the pulse (sub-second at the pop-fault
// recurrence). The heal keeps the hunt honest: a nuller that faults post-pulse is
// still named; heal and hunt do not exclude each other.
static uint64_t watch_heal_n;   // heals so far (the cure counter)
static int head_is_dead(uint64_t v, uint64_t was) {
    if (was == 0 || v == was) return 0;   // nothing good to restore / no change
    if (v == 0) return 1;                // the 0x98 class: the whole head qword zeroed
    if ((v & 0xffffffffull) == 0 && (was & 0xffffffffull) != 0)
        return 1;                       // the 0x340 class: the low 32 bits zeroed, high half kept
    return 0;
}
static uint64_t watch_heal_word(uint64_t addr, uint64_t dead, uint64_t good) {
    uint64_t page = addr & ~(PAGE - 1);
    // The snapshot discipline (thaw_fault's): never race a copy pass with the cure write.
    while (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {
        plat_mutex_lock(&frz_lock);
        plat_mutex_unlock(&frz_lock);
        if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) plat_sleep_ms(1);
    }
    int armed = watch_hit(page);
    if (armed) plat_mem_protect(page, PAGE, PLAT_PROT_RW);   // the armed page refuses its cure
    *(volatile uint64_t *)(uintptr_t)addr = good;
    if (armed) plat_mem_protect(page, PAGE, PLAT_PROT_READ);
    watch_heal_n++;
    rt_log("rewind: the head heal: %#llx died %#llx -> %#llx (heal %llu) - the dead-head cure",
           (unsigned long long)addr, (unsigned long long)dead, (unsigned long long)good,
           (unsigned long long)watch_heal_n);
    return good;
}
void mem_watch_poll(void) {
    if (!watch_target) return;
    uint64_t base = (watch_target - 0x40) & ~7ull;
    if (!plat_mem_readable(base, 0x80)) return;   // review #25: validate the window actually read
                                                  // (base can sit up to 7 bytes below the target-0x40)
    for (int i = 0; i < 16; i++) {
        uint64_t v = *(volatile uint64_t *)(uintptr_t)(base + i * 8);
        if (v != watch_shadow[i]) {
            rt_log("rewind: the watch poll: %#llx changed %#llx -> %#llx", (unsigned long long)(base + i * 8),
                   (unsigned long long)watch_shadow[i], (unsigned long long)v);
            // bar339: a target word that died inside the window is healed before any
            // consumer walks it - the poll is the 5-second safety net of the cure.
            if ((uint64_t)watch_target == base + (uint64_t)i * 8 &&
                head_is_dead(v, watch_shadow[i]))
                v = watch_heal_word(watch_target, v, watch_shadow[i]);
        }
        watch_shadow[i] = v;
    }
}

static void watch_arm(uint64_t addr, int keep_shadow) {
    uint64_t page = addr & ~(PAGE - 1);
    if (watch_addr && watch_addr != page) {   // F3 (the review): an abandoned armed page would stay
        if (watched(watch_addr, PAGE) || plat_mem_readable(watch_addr, 1))
            plat_mem_protect(watch_addr, PAGE, PLAT_PROT_RW);   // read-only and unhandled - thaw it
        watch_addr = 0;
    }
    // watched() covers the low + alias regions; the WATCH_ALL sweep also queues the SDK module's
    // lock words (0x7005d78xxx, the run225 sweep's refuse) - any host-mapped guest page is armable,
    // the fault path is the same handler either way.
    if (!watched(page, PAGE) && !plat_mem_readable(page, 1)) {
        rt_log("rewind: the watch address %#llx is outside the watched regions - not armed",
               (unsigned long long)addr);
        return;
    }
    watch_target = addr;
    watch_reports = 0;
    watch_rearm = 0;
    watch_gen++;   // bar367: a fresh arm is a fresh generation - old pass entries never carry
    watch_addr = addr & ~(PAGE - 1);
    // Seed the poll shadow (bar310's lesson): the poll only logs POST-arm changes.
    // Review #25: check the window the reads actually span (base can sit up to 7 bytes below
    // watch_target - 0x40 when the target is not 8-aligned).
    // bar370: keep_shadow skips the seeding (the first-present re-arm): a shadow re-seed
    // there swallows the restore burst's transitions - with the old shadow kept, the first
    // post-burst poll reports the window's NEW values instead (the fold-value question:
    // does 0x56156d720 ever exist in memory, or does the consumer decode it away?).
    if (!keep_shadow) {
        uint64_t pbase = (watch_target - 0x40) & ~7ull;
        if (plat_mem_readable(pbase, 0x80)) {
            for (int i = 0; i < 16; i++)
                watch_shadow[i] = *(volatile uint64_t *)(uintptr_t)(pbase + i * 8);
        } else
            for (int i = 0; i < 16; i++) watch_shadow[i] = 0;
    }
    plat_mem_protect(watch_addr, PAGE, PLAT_PROT_READ);
    rt_log("rewind: the family page %#llx is armed%s - the first write names its writer",
           (unsigned long long)watch_addr, keep_shadow ? " (poll shadow kept)" : "");
}

void mem_watch_arm(uint64_t addr) {
    watch_arm(addr, 0);
}

// bar370: the first-present re-arm's variant - the poll shadow is NOT re-seeded, so the
// first poll after the arm reports every value the restore burst left behind (the fold's
// value question). The other arm sites keep the re-seeding shape: the restore-complete
// arm must start from the restored window (the earlier world could have left anything).
void mem_watch_arm_keep(uint64_t addr) {
    watch_arm(addr, 1);
}

// bar367: the word-precise mode's toggle (the replay's arm site reads TOTK_REWIND_WATCH_TRACE
// and sets it right after mem_watch_arm). 0/unset = the page-wide one-shot exactly as before.
void mem_watch_trace(int on) {
    watch_trace = !!on;
    if (watch_trace)
        rt_log("rewind: the write watch runs word-precise - each word reports once per "
               "round, only its own retry opens the page (TOTK_REWIND_WATCH_TRACE)");
}

// The persistent watch (run 151's one-shot lesson): re-arm the page read-only once per heartbeat round, so
// every writer on the page reports once per round and the TARGET word's writer cannot hide behind an
// earlier unrelated store. Called from the heartbeat's round head; 64 reports end the watch. The fault path
// and the heartbeat thread touch the state without a common lock - benign: a lost race skips one round, a
// torn flag costs one line.
// The persistent watch (run 151's one-shot lesson), now MULTI-PAGE: the sweep arms up to WATCH_MAX
// pages at once (the NULL-family's faulting objects vary per run - one page per round missed every
// writer). Each armed page reports its FIRST writer, then the re-arm logic decides: a page that
// faulted is re-armed at the next round head (keep watching a hot page) unless its slot is needed.
// 64 reports end the watch entirely. The fault path and the heartbeat touch the state without a
// common lock - benign: a lost race skips one round, a torn flag costs one line.
static uint64_t watch_last_fault;
int mem_watch_rearm(void) {
    // bar367: the round head - a fresh generation retires the per-word pass table (every
    // word reports once per round as long as the watch stands).
    if (watch_trace) watch_gen++;
    // bar358: watch_reports now counts TARGET hits only - hot-page churn never
    // blocked the re-arm with the old 64-any-report ceiling. See the backstop
    // in the fault path for the never-hit case.
    if (!watch_rearm || watch_reports >= 64) return 0;
    watch_rearm = 0;
    if (!watch_last_fault) return 0;
    uint64_t page = watch_last_fault;
    if (!watched(page, PAGE) && !plat_mem_readable(page, 1)) return 0;
    plat_mem_protect(page, PAGE, PLAT_PROT_READ);
    if (!watch_hit(page)) {
        if (watch_page_n < WATCH_MAX) watch_pages[watch_page_n++] = page;
        else watch_addr = page;   // no free slot: the primary keeps it
    }
    return 1;   // the page saw a write last round: keep watching it
}

// bar338: the pop-fault pulse. bar337's structural lesson: a page-wide one-shot loses to the
// page's OWN hot sync words on the heartbeat's 5-second cadence - both round-head armings were
// eaten by the free mutex (0x5df1ca4e0) and a CriticalSection word (0x5df1ca738) before the
// nuller arrived, and the re-registration pass wrote through the open RW window. The nuller's
// PROVEN precursor is the pop-fault: both boots photographed the head nulling riding the pump
// re-dispatches immediately after thread 0x1001's pop faults. The pulse re-protects the
// env-target page AT that event, so the re-registration stores of the pump retries fault and
// name their writer with the TARGET flag. NOT called from the write-fault path itself - a
// re-arm after every report would loop the retrying store against the protection.
void mem_watch_pulse(void) {
    if (!watch_target || watch_reports >= 64) return;
    // bar339: check the target word BEFORE (re)protecting. A head that died in an open
    // RW window (the nulling rode the pump retries between two armings) gets its cure
    // here at the pop-fault's sub-second cadence - the poll's 5 s net catches the rest.
    uint64_t hbase = (watch_target - 0x40) & ~7ull;
    if ((watch_target - hbase) % 8 == 0 && plat_mem_readable(watch_target, 8)) {
        int hidx = (int)((watch_target - hbase) / 8);
        uint64_t hv = *(volatile uint64_t *)(uintptr_t)watch_target;
        if (hv != watch_shadow[hidx] && head_is_dead(hv, watch_shadow[hidx]))
            watch_heal_word(watch_target, hv, watch_shadow[hidx]);
    }
    uint64_t page = watch_target & ~(PAGE - 1);
    if (watch_hit(page)) return;   // a silent arming survived: nothing to do
    if (!watched(page, PAGE) && !plat_mem_readable(page, 1)) return;
    if (watch_addr && watch_addr != page) {   // the F3 guard (mem_watch_arm's): never orphan an armed page
        if (watched(watch_addr, PAGE) || plat_mem_readable(watch_addr, 1))
            plat_mem_protect(watch_addr, PAGE, PLAT_PROT_RW);
        watch_addr = 0;
    }
    plat_mem_protect(page, PAGE, PLAT_PROT_READ);
    if (watch_page_n < WATCH_MAX) watch_pages[watch_page_n++] = page;
    else watch_addr = page;   // no free slot: the primary keeps it
    rt_log("rewind: the pop-fault pulse re-arms the family page %#llx - the next writer names itself",
           (unsigned long long)page);
}

// TOTK_REWIND_WATCH_ALL: the restore's own objects under watch. The single-watch machinery takes one
// page at a time; the queue feeds it: each round either re-arms the CURRENT page (it saw a write -
// keep watching it) or rotates to the next queued page (the current one sat a whole round silently).
// Fills from rewind.c's restore tail: every roster thread's ThreadType+0x1b0 (the join handle the
// DestroyThread re-join reads - the E401 spot) and the captured lock words (the NULL-family's
// zeroed-mutex suspects). The user's next run needs no manual address: the log names each armed page
// and every zeroing writer by thread + pc.
static uint64_t watch_q[32];
static int watch_q_n, watch_q_at;
void mem_watch_queue(uint64_t addr) {
    if (watch_q_n >= 32) return;
    for (int i = 0; i < watch_q_n; i++)
        if ((watch_q[i] & ~(PAGE - 1)) == (addr & ~(PAGE - 1))) return;   // dedupe by page
    watch_q[watch_q_n++] = addr;
}
void mem_watch_rotate(void) {
    if (watch_reports >= 64) return;   // 64 TARGET hits ended the watch (bar358: churn spends nothing)
    // A silent armed page (no fault last round): give it back RW and refill its slot from the queue.
    // bar336's lesson: this silent retire had disarmed the TOTK_REWIND_WATCH_ADDR target page at the
    // very first round head - the :2086 nulling stores then landed on an unprotected page and the
    // poll photographed only the aftermath. The target page stays armed: only a fault hands it back
    // (and the fault names the writer; memo: the re-arm cycle re-protects it via mem_watch_rearm).
    if (watch_addr && !watch_rearm &&
        (!watch_target || (watch_target & ~(PAGE - 1)) != watch_addr)) {
        if (watched(watch_addr, PAGE) || plat_mem_readable(watch_addr, 1))
            plat_mem_protect(watch_addr, PAGE, PLAT_PROT_RW);
        watch_addr = 0;
    }
    // Fill every free slot from the queue (the multi-page sweep: the first fill arms WATCH_MAX pages
    // at once, later rounds fill slots freed by reported pages).
    while (watch_q_at < watch_q_n && watch_page_n < WATCH_MAX) {
        uint64_t page = watch_q[watch_q_at++] & ~(PAGE - 1);
        if (watch_hit(page)) continue;
        plat_mem_protect(page, PAGE, PLAT_PROT_READ);
        watch_pages[watch_page_n++] = page;
        rt_log("rewind: the family page %#llx is armed - the first write names its writer", (unsigned long long)page);
    }
}

// bar367: the pass/open paths below hand the watch page back read-write inside the fault
// handler - the same copy-pass discipline as the block below them: never race a snapshot or
// restore mid-flight memcpy (the copy holds its pages read-only).
static void watch_snap_wait(void) {
    while (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {
        plat_mutex_lock(&frz_lock);
        plat_mutex_unlock(&frz_lock);
        if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) plat_sleep_ms(1);
    }
}

static int thaw_fault(uint64_t a, uintptr_t rip) {
    static uint64_t stack_heal_n;   // bar340: stack-commit cures so far (capped)
    if (a >= RT_ADDRESS_LIMIT) return 0;
    // The write watch's HOST-thread reports must name the WRITER: the rip is available in the
    // report via plat_fault_rip() (the guest case has the Cpu context; a host writer has only its
    // rip here).
    // The corruption family's write watch (runs 145-152): the family page is armed read-only
    // at restore-complete (mem_watch_arm) and re-armed once per heartbeat round (mem_watch_rearm);
    // the FIRST write fault of a round lands HERE - report the writer's guest context (the TARGET
    // word flagged), set the re-arm flag, return the page to read-write and let the write
    // re-execute. Writers LATER in the same ~5 s round write silently (the page is RW until the
    // next re-arm) - the watch names the first writer per round, not every writer. bar358: the
    // 64-report budget spends on TARGET hits only (hot-page churn reports but never ends the
    // watch); bar360's 10000-fault backstop ends a never-hit watch instead.
    if (watch_hit(a & ~(PAGE - 1))) {
        uint64_t w = a & ~(PAGE - 1);
        // bar367 (TOTK_REWIND_WATCH_TRACE): the word-precise net. Report the first faulting
        // writer per word and KEEP the page read-only - the store re-faults at once, and only
        // the same word's retry (the pass below) opens the page, for exactly its own store;
        // the round head re-protects. The legacy path's page-wide disarm is what let the
        // one-shot fold store slip through unnamed (bar366-a's structural finding).
        if (watch_trace) {
            if (!watch_target) {   // an ended watch (the cap, the backstop) finishes disarmed
                watch_take(w);
                watch_snap_wait();
                plat_mem_protect(w, PAGE, PLAT_PROT_RW);
                return 1;
            }
            WatchPass *e = NULL;
            for (int i = 0; i < 16; i++)
                if (watch_pass[i].gen == watch_gen && watch_pass[i].word == a) {
                    e = &watch_pass[i];
                    break;
                }
            if (e) {   // the word already reported this round: the pass - open the page for
                       // its own store. bar368: the one-instruction window (plat_fault_step)
                       // closes the page again right after that single store - it STAYS
                       // armed, so a neighbor's store can no longer ride a page-wide open
                       // window to the round head (bar367-b's structural escape). The
                       // no-single-step fallback keeps the old shape: hand the page back
                       // read-write, re-arm it at the round head.
                watch_snap_wait();
                plat_mem_protect(w, PAGE, PLAT_PROT_RW);
                if (plat_fault_step(w)) return 1;
                watch_take(w);
                watch_last_fault = w;
                watch_rearm = 1;
                return 1;
            }
            int tgt = watch_target && a == watch_target;
            if (tgt) {
                uint64_t rep = __atomic_fetch_add(&watch_reports, 1, __ATOMIC_RELAXED) + 1;
                kern_rewind_watch_report(a, 1);
                if (rep >= 64) {
                    watch_target = 0;   // the cap ends the watch - the next fault disarms above
                    rt_log("rewind: the write watch reached its 64-report cap - ended");
                    return 1;           // page still read-only: the retry lands in the disarm
                }
            } else {
                kern_rewind_watch_report(a, 0);
                // bar360's backstop carries over: 10000 first-faults without a single TARGET
                // hit end the watch - "stands until the fold names itself" must not quietly
                // become an unbounded experiment.
                if (__atomic_fetch_add(&watch_faults, 1, __ATOMIC_RELAXED) + 1 >= 10000 &&
                    !__atomic_load_n(&watch_reports, __ATOMIC_RELAXED)) {
                    watch_target = 0;   // the backstop ends it - the next fault disarms above
                    watch_last_fault = 0;
                    watch_rearm = 0;
                    rt_log("rewind: the write watch hit its 10000-fault backstop "
                           "without a single TARGET hit - ended (the watch page's "
                           "everyday churn is not the family)");
                    return 1;           // page still read-only: the retry lands in the disarm
                }
            }
            int placed = 0;   // record the word this generation; a full table opens the
            for (int i = 0; i < 16; i++) {   // 17th word's store anyway (livelock guard)
                if (watch_pass[i].gen != watch_gen || !watch_pass[i].word) {
                    watch_pass[i].word = a;
                    watch_pass[i].gen = watch_gen;
                    placed = 1;
                    break;
                }
            }
            if (!placed) {   // the 17th word's.store goes through the same one-instruction
                watch_snap_wait();   // window - the page never lingers page-wide open, not
                plat_mem_protect(w, PAGE, PLAT_PROT_RW);   // even here (4 GiB of words, one
                if (!plat_fault_step(w)) {               // table: the guard stays the rar-
                    watch_take(w);                        // ity, but it rides the same clam-
                    watch_last_fault = w;                // per)
                    watch_rearm = 1;
                }
            }
            return 1;   // the page stays read-only: the retry completes through the pass
        }
        watch_take(w);
        watch_last_fault = w;
        watch_rearm = 1;
        // bar358: the budget spends on TARGET hits only. A stack-slot watch rides a
        // HOT page (bar310's lesson: the page's own churn eats the round's single
        // report): the stack's everyday traffic would burn the 64-report cap in a
        // few rounds and end the watch long before the folding store lands. Every
        // writer still reports - the page timeline names each one - but only the
        // exact target word's writer spends the budget: the watch stands until the
        // fold names itself or the run ends.
        int tgt = watch_target && a == watch_target;
        uint64_t rep = tgt ? __atomic_fetch_add(&watch_reports, 1, __ATOMIC_RELAXED) + 1 : 0;
        kern_rewind_watch_report(a, tgt);
        if (tgt && rep >= 64) {
            watch_target = 0;   // the cap ends the watch: no re-arm, the page stays read-write
            rt_log("rewind: the write watch reached its 64-report cap - ended");
        }
        if (!tgt) {
            // bar360 (the review): the non-target backstop. The target-only budget
            // means a never-hit target keeps the watch alive forever - a hot page
            // then fault/thaw/mprotect-cycles for the rest of the run. 10000 handed
            // back page faults without a single TARGET hit end the watch: "stands
            // until the fold names itself" cannot quietly become an unbounded
            // experiment. Benign races as ever: a torn end skips one fault.
            if (__atomic_fetch_add(&watch_faults, 1, __ATOMIC_RELAXED) + 1 >= 10000 &&
                !__atomic_load_n(&watch_reports, __ATOMIC_RELAXED)) {
                watch_target = 0;
                watch_last_fault = 0;   // no re-arm: the page stays read-write
                watch_rearm = 0;
                rt_log("rewind: the write watch hit its 10000-fault backstop "
                       "without a single TARGET hit - ended (the watch page's "
                       "everyday churn is not the family)");
            }
        }
        // The snapshot discipline (the review's bypass): a fault here during the gather or the
        // copy-back must wait for the copy's current pass exactly like the frozen-region path
        // below - restoring the page RW before the pass settles lets the write race the memcpy
        // and tear the snapshot. The wait is the established handler shape (the gate below sleeps
        // the same way).
        while (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {
            plat_mutex_lock(&frz_lock);   // the copy holds it: each pass waits for the current run to settle
            plat_mutex_unlock(&frz_lock);
            if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) plat_sleep_ms(1);
        }
        plat_mem_protect(w, PAGE, PLAT_PROT_RW);
        return 1;
    }
    if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {
        while (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {
            plat_mutex_lock(&frz_lock);   // the copy holds it: each pass waits for the current run to settle
            plat_mutex_unlock(&frz_lock);
            if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) plat_sleep_ms(1);
        }
        uint64_t end;
        if (plat_mem_state(a & ~(PAGE - 1), (a & ~(PAGE - 1)) + PAGE, &end) == PLAT_PROT_RW) return 1;
    }
    // bar340 (the stack-commit cure): the photographed write class - bar338's f_70013040e8
    // storing at its own sp, bar339-b's runner 0x53 writing 0x1182dfc0 with saved sp
    // 0x1182dfea0, the :1906 singleton at sp+8 - a teardown (UnmapAliasStack) decommitted
    // the span under a STILL-LIVE body and the next store dies 'reserved (uncommitted)'
    // as a write FATAL. The cure-side pattern of the head heal: ask the kernel whether
    // the faulting word sits inside a live thread's stack span (64 KiB under the saved
    // sp); if so, commit the page and retry the store - the decommit already dropped the
    // contents, the store lands on zeroed pages, the FATAL report was the only
    // alternative. Cap 256 heals: a runaway recursion must not quietly commit whole
    // stack reservations; past the cap the report path takes over again.
    {
        uint64_t spage = a & ~(PAGE - 1), send;
        if (stack_heal_n < 256 &&
            plat_mem_state(spage, spage + PAGE, &send) == PLAT_MEM_RESERVED) {
            uint64_t who = kern_stack_page_probe(a);
            if (who) {
                while (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) {   // the copy's page walk must
                    plat_mutex_lock(&frz_lock);                           // not race the new commit
                    plat_mutex_unlock(&frz_lock);
                    if (__atomic_load_n(&snap_hold, __ATOMIC_RELAXED)) plat_sleep_ms(1);
                }
                plat_mutex_lock(&frz_lock);
                thaw_range_locked(spage, PAGE, 3);
                int ok = plat_mem_commit(spage, PAGE);
                plat_mutex_unlock(&frz_lock);
                if (ok) {
                    stack_heal_n++;
                    rt_log("rewind: the stack heal: %#llx committed under thread %#llx's stack (heal %llu) - the stack-commit cure",
                           (unsigned long long)spage, (unsigned long long)who,
                           (unsigned long long)stack_heal_n);
                    return 1;
                }
                rt_log("rewind: the stack heal: %#llx under thread %#llx could not commit - the report takes it",
                       (unsigned long long)spage, (unsigned long long)who);
            }
        }
    }
    if (!watched(a, 1)) return 0;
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

// Run 164: kern_stack_live_probe's verdict for [a, a+n), logged: 0 when no live guest thread's saved
// frames rest in the span, the first occupant's id, UINT64_MAX when the kernel lock stayed busy (the
// probe is UNKNOWN - the caller resolves by direction). The reborn world's memory bookkeeping is the
// CAPTURED boot's: its CreateThread / DestroyThread act on the deck's stack addresses, and per-boot
// layout drift can put such a span over a live local thread's frames (run 164: the restored deck-0x5f
// span decommitted under the live presenter - nine fault skips, park). Withholding a physical action
// is the safe side on unknown; refusing a map on unknown is NOT - run 165 showed a busy probe refuse
// a plain-boot CreateThread (svc 0x4 0xd401), so the map path proceeds unprobed instead.
// The selftest's seam: a fake probe verdict so the withheld-span contract can be exercised without
// live guest threads. 0 = no override (the real probe runs).
static uint64_t stack_probe_fake;
static int stack_probe_override;
static uint64_t stack_live_probe_log(uint64_t a, uint64_t n, const char *what) {
    if (stack_probe_override) return stack_probe_fake;
    uint64_t occ = kern_stack_live_probe(a, n, kern_thread_debug_id());
    // bar330a: the occupant's guest id rides the refusal line - the drain task's CreateThread asks
    // for slots the local boot's threads occupy (bar329), and the id names WHO: a held local (cure:
    // relocate its span at the release) or a reborn record thread (cure: the slot assignment itself).
    if (occ == (uint64_t)-1)
        rt_log("rewind: %s %#llx+%#llx: the kernel lock stayed busy - the probe is unknown",
               what, (unsigned long long)a, (unsigned long long)n);
    else if (occ)
        rt_log("rewind: %s %#llx+%#llx: a live thread's stack rests in the span (guest id %#llx)",
               what, (unsigned long long)a, (unsigned long long)n, occ);
    return occ;
}

// bar329: TOTK_MEM_MAP_LOG - the refused-map probe. bar328b measured the drain task's CreateThread
// dying on svc 0x4's 0xDC01 (dst unknown there - the svc failure printer overwrote x0 with the
// error) and the whole chain behind it: the refused map aborts the SDK's thread build, the
// start-event handle slot stays 0, and the join's wait lists handle 0 -> 0xE401 -> diag Abort.
// The four refusal sites of stack_move each explain themselves ONCE (per site, knob-gated) with
// the operands and the layout they were judged against, so one run names the exact check that
// fires in the reborn world. The two sites inside the memory lock log after the unlock - the
// probe never extends the critical section.
static int mem_map_log_on(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("MEM_MAP_LOG", "0");
    return on;
}

static void mem_map_explain(int site, uint64_t dst, uint64_t src, uint64_t n, const char *why,
                            uint64_t a, uint64_t b) {
    static uint32_t seen;
    if (!mem_map_log_on() || site < 0 || site > 3) return;
    if (__atomic_fetch_or(&seen, 1u << site, __ATOMIC_RELAXED) & (1u << site)) return;
    rt_log("memory: the map probe: dst %#llx src %#llx n %#llx refused - %s (L.stack %#llx+%#llx, "
           "%d map(s), site %d, a %#llx b %#llx)",
           (unsigned long long)dst, (unsigned long long)src, (unsigned long long)n, why,
           (unsigned long long)L.stack.base, (unsigned long long)L.stack.size, nstack_maps, site,
           (unsigned long long)a, (unsigned long long)b);
}

static uint32_t stack_move(int unmap, uint64_t dst, uint64_t src, uint64_t n) {
    if (!n || ((dst | src | n) & (PAGE - 1))) return R_INVALID_ADDRESS;
    if (!inside(dst, n, L.stack)) {   // bar329: the probe names the firing refusal
        mem_map_explain(0, dst, src, n, "dst outside L.stack", L.stack.base, L.stack.size);
        return R_INVALID_REGION;
    }
    int in_heap = inside(src, n, (RtRange){L.heap.base, heap_size});
    int in_alias = inside(src, n, L.alias);
    if (!in_heap && !in_alias && !in_module_data(src, n)) {   // bar329: the probe names the firing refusal
        mem_map_explain(1, dst, src, n, "src in no arena", L.alias.base, L.alias.size);
        return R_INVALID_REGION;
    }
    plat_mutex_lock(&lock);
    uint32_t r = R_OK;
    int pend_site = -1;   // bar329: the in-lock refusals log after the unlock (see mem_map_explain)
    uint64_t pend_a = 0, pend_b = 0;
    if (in_alias && !alias_all_mapped(src, n)) {
        pend_site = 2;   // bar329: the alias span has holes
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
        // The reborn world's teardown unmaps the CAPTURED boot's spans; the unmap is served in full
        // (the source reopens, the stack copies back - the reborn world's bookkeeping, including the
        // freed alias range's physical accounting, stays exactly right) and only the physical decommit
        // is withheld while a live thread rests in the span - or while the probe is UNKNOWN
        // (withholding is the safe side). A PROVEN occupant also keeps the entry: the pages stay
        // committed, and popping would let a later map or free-range commit hand the span out while
        // the occupant's stack bytes are still in them (commit does not zero); a later unmap re-probes
        // and releases when clear. On UNKNOWN the entry pops as before - taking the span on a busy
        // probe refuses plain-boot bookkeeping (run 165's lesson) for a hazard nobody observed.
        uint64_t held = stack_live_probe_log(dst, n, "UnmapMemory");
        protect(src, n, PLAT_PROT_RW, "moved stack source");
        memcpy((void *)(uintptr_t)src, (const void *)(uintptr_t)dst, n);
        if (held && held != (uint64_t)-1) goto out;   // a proven occupant: the entry stays taken
        stack_maps[found] = stack_maps[--nstack_maps];
        if (!held) decommit(dst, n, "moved stack");
    } else {
        if (nstack_maps == MAX_STACK_MAPS) {
            r = R_INVALID_STATE;
            goto out;
        }
        for (unsigned i = 0; i < nstack_maps; i++)
            if (overlaps(dst, n, stack_maps[i].dst, stack_maps[i].size) ||
                overlaps(src, n, stack_maps[i].src, stack_maps[i].size)) {
                pend_site = 3;   // bar329: an existing map's span is hit
                pend_a = stack_maps[i].dst;
                pend_b = stack_maps[i].size;
                r = R_INVALID_REGION;
                goto out;
            }
        // A reborn CreateThread maps the CAPTURED boot's span choices; per-boot drift can put one over a
        // live local thread's frames - the commit and copy would clobber them. Refuse while a live
        // thread IS in the span: an error the guest can handle beats a clobber it cannot survive. An
        // UNKNOWN verdict (the probe's lock stayed busy) proceeds unprobed: refusing a plain-boot
        // CreateThread on a busy probe (run 165's svc 0x4 0xd401) breaks the boot harder than the
        // clobber it avoids.
        uint64_t occ = stack_live_probe_log(dst, n, "MapMemory");
        if (occ && occ != (uint64_t)-1) {
            r = R_INVALID_STATE;
            goto out;
        }
        commit(dst, n, "moved stack");
        memcpy((void *)(uintptr_t)dst, (const void *)(uintptr_t)src, n);
        protect(src, n, PLAT_PROT_NONE, "moved stack source");
        stack_maps[nstack_maps++] = (StackMap){dst, src, n};
    }
out:
    plat_mutex_unlock(&lock);
    if (pend_site >= 0) mem_map_explain(pend_site, dst, src, n,
                                        pend_site == 2 ? "alias span has holes"
                                                       : "an existing map's span is hit",
                                        pend_a, pend_b);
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

static uint32_t query_region(uint64_t a, RtMemoryInfo *out, int local) {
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
        uint64_t s = p, e = p + 1;
        if (local) {
            // A sub-page read can straddle two pages. Avoid walking the whole
            // alias allocation for each field sensor pointer.
            if (e < ALIAS_PAGES && alias_pages[e] == v) e++;
        } else {
            s = run_start(alias_pages, p, v);
            e = run_end(alias_pages, p, ALIAS_PAGES, v);
        }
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

uint32_t mem_query(uint64_t a, RtMemoryInfo *out) { return query_region(a, out, 0); }
uint32_t mem_query_local(uint64_t a, RtMemoryInfo *out) { return query_region(a, out, 1); }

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

// The multi-thread rebirth places a born thread's TLR block at the capture's kernel-region address (the
// restored world references it there). Advance the bump past that range, committing what the bump jumps, so
// no later allocation lands inside a placed block.
void mem_kernel_bump_past(uint64_t addr) {
    plat_mutex_lock(&klock);
    uint64_t a = align_up(addr, KCOMMIT);
    if (a > kbump) {
        if (a > kcommitted) {
            commit(kcommitted, a - kcommitted, "kernel region");
            kcommitted = a;
        }
        kbump = a;
    }
    plat_mutex_unlock(&klock);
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
    // Run 164: plugin.c's UnmapProcessMemory lands here; the same live-stack rule as stack_move's unmap -
    // the reborn world's teardown may name a span a live local thread rests on. Withhold the physical
    // decommit while occupied OR while the probe is unknown (the safe side; the alias bookkeeping below
    // only matters when the pages actually go).
    if (stack_live_probe_log(a, n, "the process-memory decommit")) return;
    decommit(a, n, "process memory map");
    if (inside(a, n, L.alias)) {
        plat_mutex_lock(&lock);
        memset(alias_pages + (a - L.alias.base) / PAGE, 0, n / PAGE);
        plat_mutex_unlock(&lock);
    }
}

// ---- PokiNative rewind snapshot/restore (rewind.c drives it, TOTK_REWIND): the storm window's guest memory state.
// The snapshot covers every committed readable page of the module data windows, the stack/heap block (the stack
// region itself excepted: the parked threads resume on their own stacks) and the alias region, minus the source
// ranges of moved stacks (a parked thread's stack is live state, not rewound data). The bookkeeping that
// addresses those pages rides along: the heap size, the alias bitmaps and high-water, the moved-stack table and
// the module data permissions. Snapshot and restore run under `lock` and frz_lock with snap_hold set: the back
// end's writers either block in thaw_fault's gate or fault into it, and the watched 2 MiB regions are frozen
// first so their writers stall until the copy has settled. The buffer is plat_mem_alloc'd once and reused.
#define SNAP_MAGIC 0x52574e4400000001ull   // 'RWND', layout version 1

typedef struct { uint64_t addr, size; } SnapRun;

typedef struct {
    uint64_t magic, heap_size, alias_bytes, alias_hi, nstack_maps, run_count, content_bytes, mperm_bytes;
    StackMap maps[MAX_STACK_MAPS];
    uint8_t apages[ALIAS_PAGES], aseens[ALIAS_PAGES];
} SnapHead;

static SnapHead *snap_head;   // readable snapshot only
static SnapHead *snap_spare;  // decommitted reservation, never exposed to readers
static uint64_t snap_spare_cap;
static uint64_t snap_cap;
static int snap_foreign;      // the buffer is a foreign read-only view (the replay's mapped capture file)
static int snap_hold_evidence;   // TOTK_REWIND_EVIDENCE: the capture bytes stay committed for the
                                 // fault reporter's world-vs-capture comparison (the logs174 NULL family)
static SnapRun *rw_scratch;   // the walk's run list, malloc'd and reused
static uint64_t rw_scratch_n, rw_scratch_cap;
static SnapHead *snap_orig;   // bar334: the load-time file view, kept for the evidence probes - the
                              // force recap re-points snap_head at its own buffer and the drop consumes
                              // it, so the probes need the original capture (mapped for the process
                              // lifetime) as their fallback

static void snap_push(uint64_t a, uint64_t n) {   // ascending, merges with the previous run
    if (!n) return;
    if (rw_scratch_n && rw_scratch[rw_scratch_n - 1].addr + rw_scratch[rw_scratch_n - 1].size == a) {
        rw_scratch[rw_scratch_n - 1].size += n;
        return;
    }
    if (rw_scratch_n == rw_scratch_cap) {
        uint64_t cap = rw_scratch_cap ? rw_scratch_cap * 2 : 256;
        SnapRun *p = realloc(rw_scratch, cap * sizeof *p);
        if (!p) rt_fatal("rewind: the snapshot run list grew past memory");
        rw_scratch = p;
        rw_scratch_cap = cap;
    }
    rw_scratch[rw_scratch_n++] = (SnapRun){a, n};
}

// Adds [a, a+n) unless a moved stack's source lies inside: those pages are the parked owner's live stack.
static void snap_push_keep_stacks(uint64_t a, uint64_t n) {
    if (!n) return;
    if (!nstack_maps) {
        snap_push(a, n);
        return;
    }
    uint64_t lo[64], hi[64];
    int m = 0;
    for (unsigned i = 0; i < nstack_maps && m < 64; i++) {
        uint64_t s = stack_maps[i].src, e = s + stack_maps[i].size;
        if (s < a + n && a < e) {
            lo[m] = s < a ? a : s;
            hi[m] = e > a + n ? a + n : e;
            m++;
        }
    }
    if (!m) {
        snap_push(a, n);
        return;
    }
    for (int i = 1; i < m; i++)
        for (int j = i; j && lo[j] < lo[j - 1]; j--) {
            uint64_t t;
            t = lo[j], lo[j] = lo[j - 1], lo[j - 1] = t;
            t = hi[j], hi[j] = hi[j - 1], hi[j - 1] = t;
        }
    uint64_t x = a;
    for (int i = 0; i < m; i++) {
        if (lo[i] > x) snap_push(x, lo[i] - x);
        if (hi[i] > x) x = hi[i];
    }
    if (x < a + n) snap_push(x, a + n - x);
}

// The committed readable runs of [a, end): frozen pages read fine and ride along.
static void snap_walk_committed(uint64_t a, uint64_t end) {
    for (uint64_t x = a; x < end;) {
        uint64_t e;
        int st = plat_mem_state(x, end, &e);
        if (st == PLAT_PROT_READ || st == PLAT_PROT_RW) snap_push_keep_stacks(x, e - x);
        x = e;
    }
}

static void snap_walk(void) {   // under `lock` and frz_lock
    for (int i = 0; i < ldr_count(); i++) {   // module data: the pages the guest may write, committed and readable
        const RtLoaded *m = ldr_module(i);
        uint64_t a = m->base + m->data_off, pages = (m->size - m->data_off) / PAGE;
        uint8_t *t = perm_table(i);
        for (uint64_t p = 0; p < pages; p++) {
            if ((t[p] & ~ATTR_PERMISSION_LOCKED) != PERM_RW || (t[p] & ATTR_PERMISSION_LOCKED)) continue;
            uint64_t e;
            if (plat_mem_state(a + p * PAGE, a + (p + 1) * PAGE, &e) != PLAT_PROT_RW) continue;
            snap_push(a + p * PAGE, PAGE);
        }
    }
    snap_walk_committed(L.aslr.base, L.stack.base);   // the stack/heap block without the stack region
    snap_walk_committed(L.stack.base + L.stack.size, L.aslr.base + LOW_SIZE);
    for (uint64_t p = 0; p < ALIAS_PAGES;) {          // the alias region, mapped pages only
        if (!alias_pages[p]) {
            p++;
            continue;
        }
        uint64_t q = p;
        while (q < ALIAS_PAGES && alias_pages[q]) q++;
        snap_walk_committed(L.alias.base + p * PAGE, L.alias.base + q * PAGE);
        p = q;
    }
}

// Decommits the committed readable pages of [a, end) the snapshot does not cover: the window's own commits
// (heap growth, alias maps) return to their reservation. Read-none pages are left alone (an armed readback page
// keeps its bookkeeping).
static void snap_drop_uncovered(uint64_t a, uint64_t end) {
    uint64_t n = snap_head->run_count;
    const SnapRun *runs = (const SnapRun *)((uint8_t *)snap_head + sizeof(SnapHead) + snap_head->mperm_bytes);
    uint64_t ri = 0;
    for (uint64_t x = a; x < end;) {
        uint64_t e;
        int st = plat_mem_state(x, end, &e);
        if (st == PLAT_PROT_READ || st == PLAT_PROT_RW) {
            uint64_t y = x;
            while (ri < n && runs[ri].addr + runs[ri].size <= y) ri++;
            while (y < e) {
                if (ri >= n || runs[ri].addr >= e) {
                    plat_mem_decommit(y, e - y);
                    break;
                }
                if (runs[ri].addr > y) {
                    plat_mem_decommit(y, runs[ri].addr - y);
                    y = runs[ri].addr;
                }
                if (runs[ri].addr + runs[ri].size > y) y = runs[ri].addr + runs[ri].size;
                ri++;
            }
        }
        x = e;
    }
}

// Points the module data protections at the restored permission tables: a page whose permission changed inside
// the window goes back to its arm-time protection.
static void snap_reapply_module_perms(void) {
    uint8_t *mp = (uint8_t *)snap_head + sizeof(SnapHead);
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        uint64_t a = m->base + m->data_off, pages = (m->size - m->data_off) / PAGE;
        uint8_t *t = perm_table(i);
        memcpy(t, mp, pages);
        mp += pages;
        for (uint64_t p = 0; p < pages; p++) {
            uint32_t perm = t[p] & ~ATTR_PERMISSION_LOCKED;
            int want = perm == PERM_RW || perm == PERM_RX ? PLAT_PROT_RW
                       : perm == PERM_R                  ? PLAT_PROT_READ
                                                          : PLAT_PROT_NONE;
            uint64_t e;
            if (plat_mem_state(a + p * PAGE, a + (p + 1) * PAGE, &e) != want)
                plat_mem_protect(a + p * PAGE, PAGE, want);
        }
    }
}

int mem_rewind_snapshot(uint64_t *out_runs, uint64_t *out_bytes) {
    uint64_t cap_mb = 4608;
    const char *cap = cfg_get("TOTK_REWIND_CAP_MB");
    if (cap && *cap) cap_mb = strtoull(cap, NULL, 10);
    // F4 (the review): an armed watch page makes its region refuse the freeze (freeze_locked wants
    // every page read-write) - the next capture would tear exactly the watched region. Disarm first:
    // the watch page goes back RW, the queue is dropped (the suspects were named by the rounds that
    // ran; a full restore re-queues at its own tail; the MID-RUN recaps - the force path and the
    // n==1 chained-capture recap - re-arm the family watch at their call sites, without a queue).
    for (int i = 0; i < watch_page_n; i++)
        if (watched(watch_pages[i], PAGE) || plat_mem_readable(watch_pages[i], 1))
            plat_mem_protect(watch_pages[i], PAGE, PLAT_PROT_RW);
    // run306's artifact: the primary armed page is not in the sweep's extra set - its own page stayed
    // read-only here while the state cleared, so the first legal writer faulted with no watch state
    // left to interpret it (thaw_fault's fall-through named nothing). The recap's run-count delta
    // (17 -> 16) is NOT a tear: the recap's content bytes match the pre-load capture; the delta is
    // the SnapHead alias-bitmap overhead every capture carries.
    if (watch_addr && (watched(watch_addr, PAGE) || plat_mem_readable(watch_addr, 1)))
        plat_mem_protect(watch_addr, PAGE, PLAT_PROT_RW);
    if (watch_addr || watch_page_n)
        rt_log("rewind: the write watch disarmed for the capture (an armed page would refuse its freeze)");
    watch_addr = 0;
    watch_page_n = 0;
    watch_target = 0;
    watch_rearm = 0;
    watch_q_at = 0;
    watch_q_n = 0;
    plat_mutex_lock(&lock);
    plat_mutex_lock(&frz_lock);
    snap_hold = 1;
    rw_scratch_n = 0;
    snap_walk();
    uint64_t content = 0;
    for (uint64_t i = 0; i < rw_scratch_n; i++) content += rw_scratch[i].size;
    uint64_t mperm = 0;
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        mperm += (m->size - m->data_off) / PAGE;
    }
    uint64_t need = sizeof(SnapHead) + mperm + rw_scratch_n * sizeof(SnapRun) + content;
    if (content > cap_mb << 20) {
        snap_hold = 0;
        plat_mutex_unlock(&frz_lock);
        plat_mutex_unlock(&lock);
        rt_log("rewind: the snapshot needs %.1f MiB, over the %.1f MiB cap (TOTK_REWIND_CAP_MB)",
               (double)content / (1024.0 * 1024.0), (double)cap_mb);
        return 0;
    }
    uint64_t t0 = plat_now_ms();
    // The watched 2 MiB regions freeze for the copy: the back end's writes into them fault and stall in
    // thaw_fault's gate until the pages have settled. Regions freeze_locked refuses (torn commits) stay
    // writable; their writers race the copy into pages that are mostly written before them.
    for (uint64_t r = L.aslr.base >> FRZ_SHIFT; r < (L.aslr.base + LOW_SIZE) >> FRZ_SHIFT; r++)
        if (!frz[r] && freeze_locked(r)) {
            __atomic_store_n(&frz[r], 1, __ATOMIC_RELEASE);
            plat_inc32(&nfrz);
            plat_inc64(&frz_count[0]);
        }
    for (uint64_t r = L.alias.base >> FRZ_SHIFT; r < (L.alias.base + ALIAS_SIZE) >> FRZ_SHIFT; r++)
        if (!frz[r] && freeze_locked(r)) {
            __atomic_store_n(&frz[r], 1, __ATOMIC_RELEASE);
            plat_inc32(&nfrz);
            plat_inc64(&frz_count[0]);
        }
    // The module data runs are not watched: hold them read-only directly, so a writer stalls in the gate too.
    for (uint64_t i = 0; i < rw_scratch_n; i++)
        if (rw_scratch[i].addr >= mods_lo && rw_scratch[i].addr < mods_hi)
            plat_mem_protect(rw_scratch[i].addr, rw_scratch[i].size, PLAT_PROT_READ);
    if ((!snap_head || snap_foreign) && snap_spare && need <= snap_spare_cap &&
        plat_mem_commit((uintptr_t)snap_spare, need)) {
        snap_head = snap_spare;
        snap_cap = snap_spare_cap;
        snap_spare = NULL;
        snap_foreign = 0;
    } else if (!snap_head || snap_foreign || need > snap_cap) {
        SnapHead *p = plat_mem_alloc(need);   // a foreign buffer is the read-only capture file: never a snapshot
        if (!p) {                             // target, allocate fresh; the old buffer is kept when this fails (a
                                              // pending rewind may still restore from it, alloc has no free)
            snap_hold = 0;
            plat_mutex_unlock(&frz_lock);
            plat_mutex_unlock(&lock);
            rt_log("rewind: the snapshot buffer alloc failed");
            return 0;
        }
        if (snap_head) rt_log("rewind: the snapshot buffer grows from %.1f to %.1f MiB",
                              (double)snap_cap / (1024.0 * 1024.0), (double)need / (1024.0 * 1024.0));
        snap_head = p;
        snap_cap = need;
        snap_foreign = 0;
    } else {
        // A smaller capture may have recommitted only part of the reservation.
        plat_mem_commit((uintptr_t)snap_head, need);
    }
    uint8_t *mp = (uint8_t *)snap_head + sizeof(SnapHead);
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        uint64_t pages = (m->size - m->data_off) / PAGE;
        memcpy(mp, perm_table(i), pages);
        mp += pages;
    }
    SnapRun *runs = (SnapRun *)mp;
    memcpy(runs, rw_scratch, rw_scratch_n * sizeof *runs);
    uint8_t *bytes = (uint8_t *)(runs + rw_scratch_n);
    for (uint64_t i = 0; i < rw_scratch_n; i++) {
        memcpy(bytes, (const void *)(uintptr_t)rw_scratch[i].addr, rw_scratch[i].size);
        bytes += rw_scratch[i].size;
    }
    snap_head->magic = SNAP_MAGIC;
    snap_head->heap_size = heap_size;
    snap_head->alias_bytes = alias_bytes;
    snap_head->alias_hi = alias_hi;
    snap_head->nstack_maps = (uint64_t)nstack_maps;
    snap_head->run_count = (uint64_t)rw_scratch_n;
    snap_head->content_bytes = content;
    snap_head->mperm_bytes = mperm;
    memcpy(snap_head->maps, stack_maps, sizeof stack_maps);
    memcpy(snap_head->apages, alias_pages, ALIAS_PAGES);
    memcpy(snap_head->aseens, alias_seen, ALIAS_PAGES);
    for (uint64_t i = 0; i < rw_scratch_n; i++)   // the module runs ran read-only for the copy
        if (rw_scratch[i].addr >= mods_lo && rw_scratch[i].addr < mods_hi)
            plat_mem_protect(rw_scratch[i].addr, rw_scratch[i].size, PLAT_PROT_RW);
    for (uint64_t r = L.aslr.base >> FRZ_SHIFT; r < (L.aslr.base + LOW_SIZE) >> FRZ_SHIFT; r++)
        if (frz[r]) thaw_locked(r, 2);
    for (uint64_t r = L.alias.base >> FRZ_SHIFT; r < (L.alias.base + ALIAS_SIZE) >> FRZ_SHIFT; r++)
        if (frz[r]) thaw_locked(r, 2);
    snap_hold = 0;
    plat_mutex_unlock(&frz_lock);
    plat_mutex_unlock(&lock);
    rt_log("rewind: snapshot taken in %llu ms (%llu runs, %.1f MiB)",
           (unsigned long long)(plat_now_ms() - t0), (unsigned long long)rw_scratch_n,
           (double)content / (1024.0 * 1024.0));
    *out_runs = rw_scratch_n;
    *out_bytes = need;
    return 1;
}

// P1 run-50 probe: read a few probe words back from guest memory and compare them with the capture's
// bytes - did the copy land, and does it stay? Called at three moments inside mem_rewind_restore
// (before the copy, after it, after the module perms are reapplied); the caller-side log lines
// (rewind_unlock_locks) continue the timeline after the restore returns.
static void snap_probe_words(const char *when) {
    static const uint64_t probes[] = {0x7005d78608ull, 0x7005d78614ull, 0x7005cb0000ull,
                                      0x618852450ull, 0x5b1400000ull,
                                      // The corruption family (runs 145/147): the terminal fault's node
                                      // field [x19+0x38] - the capture holds the FULL pointer
                                      // 0x6188622e0 (snap_probe.py), the reborn world read truncated
                                      // (0x189d47f1) then zero - the three moments name when it lost
                                      // the value.
                                      0x61888d700ull};
    if (!snap_head || !snap_head->run_count) return;
    const SnapRun *runs = (const SnapRun *)((uint8_t *)snap_head + sizeof(SnapHead) + snap_head->mperm_bytes);
    const uint8_t *content = (const uint8_t *)(runs + snap_head->run_count);
    for (unsigned i = 0; i < sizeof probes / sizeof *probes; i++) {
        uint64_t p = probes[i];
        uint64_t cap = 0;
        int covered = 0;
        uint64_t off = 0;   // cumulative: the writer stores run r's bytes after runs 0..r-1's
        for (uint64_t r = 0; r < snap_head->run_count; r++) {
            if (p >= runs[r].addr && p + 8 <= runs[r].addr + runs[r].size) {
                cap = *(const uint64_t *)(content + off + (p - runs[r].addr));   // x86: unaligned loads are fine
                covered = 1;
                break;
            }
            off += runs[r].size;
        }
        if (!covered) {
            rt_log("rewind: restore probe (%s): %#llx uncovered by the capture", when, (unsigned long long)p);
            continue;
        }
        if (!plat_mem_readable(p, 8)) {
            rt_log("rewind: restore probe (%s): %#llx world unreadable (capture %#llx)", when,
                   (unsigned long long)p, (unsigned long long)cap);
            continue;
        }
        uint64_t w = *(const uint64_t *)(uintptr_t)p;
        rt_log("rewind: restore probe (%s): %#llx world %#llx%s capture %#llx%s", when,
               (unsigned long long)p, (unsigned long long)w, w ? "" : " (zero)",
               (unsigned long long)cap, w == cap ? " MATCH" : "");
    }
}

int mem_rewind_restore(uint64_t *out_runs, uint64_t *out_bytes) {
    if (!snap_head || snap_head->magic != SNAP_MAGIC || !snap_head->run_count) return 0;
    plat_mutex_lock(&lock);
    plat_mutex_lock(&frz_lock);
    snap_hold = 1;
    uint64_t n = snap_head->run_count;
    SnapRun *runs = (SnapRun *)((uint8_t *)snap_head + sizeof(SnapHead) + snap_head->mperm_bytes);
    for (uint64_t i = 0; i < n; i++) thaw_range_locked(runs[i].addr, runs[i].size, 3);
    // TOTK_REWIND_KEEP_UNCOVERED (bar333, the L3 lever): off keeps the control shape - the
    // window's own commits return to their reservation, so a read of a once-mapped page fails loud. On, the
    // committed pages the capture does not cover stay mapped: the reborn continuations' allocator walks read
    // the live leftovers instead of the decommit's zero fill (the B/B2 poison class: 'unmapped, was once
    // mapped').
    const char *ku = cfg_get("TOTK_REWIND_KEEP_UNCOVERED");
    if (!ku || !*ku || strcmp(ku, "0")) {
        rt_log("rewind: the uncovered pages stay mapped (keep-uncovered)");
    } else {
        snap_drop_uncovered(L.aslr.base, L.stack.base);
        snap_drop_uncovered(L.stack.base + L.stack.size, L.aslr.base + LOW_SIZE);
        snap_drop_uncovered(L.alias.base, L.alias.base + ALIAS_SIZE);
    }
    snap_probe_words("pre-copy");
    uint8_t *bytes = (uint8_t *)(runs + n);
    for (uint64_t i = 0; i < n; i++) {
        if (!plat_mem_commit(runs[i].addr, runs[i].size)) {            // Mid-copy failure. A FOREIGN buffer is the replay's capture: the caller may hold a
            // pre-load snapshot and roll back - return 0. An OWN buffer is the rerun's captured
            // state with no rollback behind it: the old rt_fatal stands (resuming half-rewound
            // state is worse - the review's F4).
            rt_log("rewind: the restore's commit %#llx+%#llx failed - the restore aborts",
                   (unsigned long long)runs[i].addr, (unsigned long long)runs[i].size);
            snap_hold = 0;
            plat_mutex_unlock(&frz_lock);
            plat_mutex_unlock(&lock);
            if (!snap_foreign) rt_fatal("rewind: the restore's commit failed (no rollback behind this buffer)");
            return 0;
        }
        if (runs[i].addr >= mods_lo && runs[i].addr < mods_hi)
            // a module data page the window made read-only would fault the copy: make the run writable,
            // the arm-time permissions are reapplied below
            plat_mem_protect(runs[i].addr, runs[i].size, PLAT_PROT_RW);
        memcpy((void *)(uintptr_t)runs[i].addr, bytes, runs[i].size);
        bytes += runs[i].size;
    }
    snap_probe_words("post-copy");
    // TOTK_REWIND_EVIDENCE: verify the apply while the world is parked (under frz_lock+lock, no
    // writers) - every run's live bytes must equal the buffer bytes. The logs174 NULL family made
    // the fault-time comparison ambiguous (the restore delivered zeros, or the world zeroed it
    // after); this check splits it: a mismatch HERE is the restore's bug, a pass plus a later
    // zeroed object is the rerun's own behavior.
    if (snap_hold_evidence) {
        const uint8_t *cap0 = (const uint8_t *)(runs + n);
        uint64_t off = 0, bad_runs = 0, bad_bytes = 0;
        for (uint64_t i = 0; i < n; i++) {
            const uint8_t *live = (const uint8_t *)(uintptr_t)runs[i].addr;
            const uint8_t *cap = cap0 + off;
            off += runs[i].size;
            uint64_t j = 0;
            while (j < runs[i].size && live[j] == cap[j]) j++;
            if (j < runs[i].size) {
                bad_runs++;
                bad_bytes += runs[i].size - j;
                if (bad_runs <= 8)
                    rt_log("rewind: the apply verify: run %llu at %#llx+%#llx differs at +%#llx "
                           "(live %02x, capture %02x)",
                           (unsigned long long)i, (unsigned long long)runs[i].addr,
                           (unsigned long long)runs[i].size, (unsigned long long)j, live[j], cap[j]);
            }
        }
        rt_log("rewind: the apply verify: %llu/%llu run(s) differ, %llu bytes off (%.1f MiB checked)",
               (unsigned long long)bad_runs, (unsigned long long)n, (unsigned long long)bad_bytes,
               (double)off / (1024.0 * 1024.0));
    }
    heap_size = snap_head->heap_size;
    alias_bytes = snap_head->alias_bytes;
    alias_hi = snap_head->alias_hi;
    memcpy(stack_maps, snap_head->maps, sizeof stack_maps);
    nstack_maps = (unsigned)snap_head->nstack_maps;
    memcpy(alias_pages, snap_head->apages, ALIAS_PAGES);
    memcpy(alias_seen, snap_head->aseens, ALIAS_PAGES);
    snap_reapply_module_perms();
    snap_probe_words("post-reapply");
    snap_hold = 0;
    if (!snap_foreign && !snap_hold_evidence)
        snap_head->run_count = 0;   // consumed: a stray second restore must not rewind again
                                    // (a foreign buffer is the replay's read-only file view; an
                                    // EVIDENCE run keeps the runs - the fault reporter reads them)
    plat_mutex_unlock(&frz_lock);
    plat_mutex_unlock(&lock);
    *out_runs = n;
    *out_bytes = sizeof(SnapHead) + snap_head->mperm_bytes + n * sizeof(SnapRun) + snap_head->content_bytes;
    return 1;
}

void mem_rewind_drop(void) {
    if (snap_head && !snap_foreign) snap_head->run_count = 0;
}

// The restored run list, for the rerun's object sanitize (rewind.c): which guest ranges the restore put
// back. The runs still sit in snap_head (a foreign snapshot - the replay's file view - keeps its run
// list; a live capture consumes it, and the Deck's in-session rewind needs no scan anyway).
int mem_rewind_runs(void (*cb)(uint64_t addr, uint64_t size, void *ctx), void *ctx) {
    if (!snap_head || snap_head->magic != SNAP_MAGIC || !snap_head->run_count) return 0;
    uint64_t n = snap_head->run_count;
    SnapRun *runs = (SnapRun *)((uint8_t *)snap_head + sizeof(SnapHead) + snap_head->mperm_bytes);
    for (uint64_t i = 0; i < n; i++) cb(runs[i].addr, runs[i].size, ctx);
    return (int)n;
}

// bar334: the evidence view - the live snapshot when it still carries its runs, else the cached file
// view. The force recap's drop leaves the live buffer spent and every probe returned "uncovered" for
// addresses the original capture covers (333a's three reports); the probes read through this gate.
static SnapHead *snap_view(void) {
    if (snap_head && snap_head->magic == SNAP_MAGIC && snap_head->run_count) return snap_head;
    if (snap_orig && snap_orig->magic == SNAP_MAGIC && snap_orig->run_count) return snap_orig;
    return NULL;
}

// P1 diagnostic: the capture's value at addr (the replay's foreign file view included), 0 when no run
// covers it. Lets the lock-state reset log what the capture carried next to what the world now holds.
// The content is laid out CUMULATIVELY (run i's bytes sit after every earlier run's), matching the
// writer and the restore's copy - the first reader here used per-run offsets and reported garbage for
// every run after the first (runs 48-50's capture columns).
int mem_rewind_captured(uint64_t addr, uint64_t *out) {
    const SnapHead *h = snap_view();
    if (!h) return 0;
    const uint8_t *base = (const uint8_t *)h + sizeof(SnapHead) + h->mperm_bytes;
    const SnapRun *runs = (const SnapRun *)base;
    const uint8_t *content = base + h->run_count * sizeof(SnapRun);
    uint64_t off = 0;
    for (uint64_t i = 0; i < h->run_count; i++) {
        if (addr >= runs[i].addr && addr + 8 <= runs[i].addr + runs[i].size) {
            *out = *(const uint64_t *)(content + off + (addr - runs[i].addr));
            return 1;
        }
        off += runs[i].size;
    }
    return 0;
}

// v27m.6: the restore copied everything back into guest memory - the snapshot buffer's ~2.6 GiB need not
// stay committed (logs144: the Deck OOM'd during the rerun with the buffer still resident). Decommit it;
// the next arm's reuse path re-commits before the copy writes into it. The replay's foreign buffer (a
// mapped capture file) is never touched.
void mem_rewind_capture_hold(int on) {
    if (on && !snap_hold_evidence)
        rt_log("rewind: TOTK_REWIND_EVIDENCE - the capture bytes are held for the fault evidence "
               "(world-vs-capture + the apply verify; a diagnostic run, not a default)");
    snap_hold_evidence = on;
}

// Reads len bytes at the GUEST address from the capture buffer (the restore's source of truth).
// 1 written, 0 when the buffer is gone, decommitted, or the address lies outside every run.
int mem_rewind_capture_read(uint64_t addr, void *out, uint32_t len) {
    if (!snap_hold_evidence) return 0;
    const SnapHead *h = snap_view();
    if (!h) return 0;
    const SnapRun *runs = (const SnapRun *)((const uint8_t *)h + sizeof(SnapHead) + h->mperm_bytes);
    const uint8_t *bytes = (const uint8_t *)(runs + h->run_count);
    uint64_t off = 0;   // cumulative: run i's bytes sit after every earlier run's - the first reader
                        // here used per-run offsets and read the wrong bytes for every run past
                        // the first (the instrument bug this fixes)
    for (uint64_t i = 0; i < h->run_count; i++) {
        if (addr < runs[i].addr || addr + len > runs[i].addr + runs[i].size) {
            off += runs[i].size;
            continue;
        }
        memcpy(out, bytes + off + (addr - runs[i].addr), len);
        return 1;
    }
    return 0;
}

void mem_rewind_release(void) {
    if (!snap_head || snap_foreign || !snap_cap) return;
    if (snap_hold_evidence) {
        rt_log("rewind: the capture buffer is held for the fault evidence (TOTK_REWIND_EVIDENCE, %.1f MiB)",
               (double)snap_cap / (1024.0 * 1024.0));
        return;
    }
    if (plat_mem_decommit((uintptr_t)snap_head, snap_cap)) {
        snap_spare = snap_head;
        snap_spare_cap = snap_cap;
        snap_head = NULL;
        snap_cap = 0;
    }
}

// Streams the live snapshot buffer to path (v27n capture): SnapHead + the module-perm tables + the runs + the
// contents, byte-for-byte, in chunks. 1 written, 0 on any I/O failure.
int mem_rewind_stream(const char *path) {
    return mem_rewind_stream_extra(path, NULL, 0);
}

#ifdef _WIN32
static int rewind_write(PlatFile *f, const void *buf, uint64_t n, uint64_t *offset) {
    const uint8_t *p = buf;
    while (n) {
        uint32_t chunk = n < (8u << 20) ? (uint32_t)n : 8u << 20;
        int64_t put = plat_file_pwrite(f, p, chunk, *offset);
        if (put <= 0) return 0;
        p += put;
        n -= (uint64_t)put;
        *offset += (uint64_t)put;
    }
    return 1;
}
#endif

int mem_rewind_stream_extra(const char *path, const void *extra, size_t bytes) {
    if (!snap_head || !snap_head->run_count) return 0;
    const uint64_t start = plat_now_ns();
    uint64_t used = sizeof(SnapHead) + snap_head->mperm_bytes + snap_head->run_count * sizeof(SnapRun) +
                    snap_head->content_bytes;
#ifdef _WIN32
    char tmp[PLAT_PATH_MAX + 48];
    int len = snprintf(tmp, sizeof tmp, "%s.%u.%u.tmp", path, plat_process_id(), plat_thread_id());
    if (len < 0 || (size_t)len >= sizeof tmp) return 0;
    PlatFile *f = plat_fs_create(tmp, NULL);
#else
    FILE *f = fopen(path, "wb");
#endif
    if (!f) return 0;
    const uint8_t *p = (const uint8_t *)snap_head;
    int ok = 1;
#ifdef _WIN32
    uint64_t offset = 0;
    ok = rewind_write(f, p, used, &offset);
#else
    for (uint64_t off = 0; ok && off < used; off += 8 << 20)
        ok = fwrite(p + off, 1, used - off < 8 << 20 ? (size_t)(used - off) : 8 << 20, f) ==
             (used - off < 8 << 20 ? (size_t)(used - off) : 8 << 20);
#endif
    const uint64_t written = plat_now_ns();
    if (ok) {   // the P0 integrity footer: {RWCR magic, CRC-32 of everything before it} - a truncated or
                // bit-rotted SD write is caught at load instead of restoring garbage silently
        uint64_t foot[2] = {RW_SNAP_FOOT_MAGIC, rt_crc32(p, used, 0)};
#ifdef _WIN32
        ok = rewind_write(f, foot, sizeof foot, &offset);
        if (ok && bytes) ok = rewind_write(f, extra, bytes, &offset);
#else
        ok = fwrite(foot, 1, sizeof foot, f) == sizeof foot;
        if (ok && bytes) ok = fwrite(extra, 1, bytes, f) == bytes;
#endif
    }
    const uint64_t checked = plat_now_ns();
#ifdef _WIN32
    const int closed = plat_file_fsync(f);
    plat_file_close(f);
    if (ok && closed) ok = plat_file_replace(tmp, path);
    if (!ok || !closed) plat_file_delete(tmp);
#else
    const int closed = fclose(f) == 0;
#endif
    rt_log("rewind: save ms: write %llu, integrity+footer %llu, close %llu",
           (unsigned long long)((written - start) / 1000000),
           (unsigned long long)((checked - written) / 1000000),
           (unsigned long long)((plat_now_ns() - checked) / 1000000));
    return closed && ok;
}

// The loaded capture file's integrity check (P0): parses the SnapHead here where its layout is known,
// verifies the footer's CRC over the whole image. 1 ok, 0 no footer (a pre-P0 capture - load it as it is),
// -1 footer present and wrong (the caller fatal). The footer sits at BYTE offset `used` - the image length
// is not 8-aligned (the module-perm tables' bytes) - so the reads go through memcpy, never through
// aligned uint64 indexing.
int mem_rewind_file_check(const void *buf, uint64_t size) {
    if (size < sizeof(SnapHead) + 16) return 0;
    const SnapHead *h = buf;
    uint64_t used = sizeof(SnapHead) + h->mperm_bytes + h->run_count * sizeof(SnapRun) + h->content_bytes;
    uint64_t foot[2];
    if (used + 16 > size) return 0;
    memcpy(foot, (const uint8_t *)buf + used, sizeof foot);
    if (foot[0] != RW_SNAP_FOOT_MAGIC) return 0;
    return rt_crc32(buf, used, 0) == (uint32_t)foot[1] ? 1 : -1;
}

// Optional command archive immediately follows the original integrity footer.
const void *mem_rewind_extra(const void *buf, size_t size, size_t *bytes) {
    *bytes = 0;
    if (size < sizeof(SnapHead) + 16) return NULL;
    const SnapHead *h = buf;
    size_t left = size - sizeof *h - 16;
    if (h->mperm_bytes > left) return NULL;
    left -= h->mperm_bytes;
    if (h->run_count > left / sizeof(SnapRun)) return NULL;
    left -= h->run_count * sizeof(SnapRun);
    if (h->content_bytes >= left) return NULL;
    left -= h->content_bytes;
    const uint8_t *start = (const uint8_t *)buf + size - left;
    uint64_t magic;
    memcpy(&magic, start - 16, sizeof magic);
    if (magic != RW_SNAP_FOOT_MAGIC) return NULL;
    *bytes = left;
    return start;
}

// Points the snapshot machinery at a loaded capture file (v27n replay): the caller maps or reads the file and
// hands the buffer over. The magic is checked here, the run count on restore. 1 ready, 0 not a snapshot.
void *mem_rewind_buffer(void) { return snap_head; }   // the machinery's own buffer (the pre-load rollback re-points here)

// Re-point the machinery at a buffer it snapshotted itself (the pre-load rollback): always valid,
// never written by a restore.
void mem_rewind_point(void *buf) {
    snap_head = (SnapHead *)(uintptr_t)buf;
    snap_foreign = 1;
}

int mem_rewind_load(const void *buf, uint64_t size) {
    if (size < sizeof(SnapHead) || ((const SnapHead *)buf)->magic != SNAP_MAGIC) return 0;
    snap_head = (SnapHead *)(uintptr_t)buf;
    snap_orig = snap_head;   // bar334: the file view stays mapped for the process lifetime - the
                             // evidence probes read it after the recap consumes the live view
    snap_cap = size;
    snap_foreign = 1;   // the replay's mapped capture file: the restore reads it, nothing may write it
    return 1;
}

// The selftest round-trip: two alias pages, a pattern, snapshot, scribble and unmap one, restore, compare.
int mem_rewind_test(void) {
    uint64_t pat[64];
    for (uint64_t i = 0; i < 64; i++) pat[i] = 0x5bd1e995u * (i + 1) + (i << 8);
    uint64_t a = 0;
    for (uint64_t off = 0x300000; off < 0x4000000 && !a; off += 0x1000) {
        a = L.alias.base + ALIAS_SIZE - off;   // the alias tail is the last thing the game maps
        if (!mem_commit_free(a, 0x2000)) a = 0;
    }
    if (!a) return 1;
    RtMemoryInfo local;
    if (mem_query_local(a + PAGE - 1, &local) || !(local.perm & PERM_RW) ||
        local.base != a || local.size != 2 * PAGE) return 8;
    memcpy((void *)(uintptr_t)a, pat, sizeof pat);   // page 0; page 1 stays zero
    uint64_t runs = 0, bytes = 0;
    if (!mem_rewind_snapshot(&runs, &bytes)) return 2;
    // A disk-only capture releases its pages. A later arm can reuse the reservation.
    void *first_capture = mem_rewind_buffer();
    int held = snap_hold_evidence;
    mem_rewind_capture_hold(0);
    mem_rewind_release();
    mem_rewind_capture_hold(held);
    if (mem_rewind_buffer() || mem_rewind_restore(&runs, &bytes)) return 10;
    if (!mem_rewind_snapshot(&runs, &bytes) || mem_rewind_buffer() != first_capture) return 11;
    memset((void *)(uintptr_t)a, 0xaa, 0x2000);
    if (mem_unmap_physical(a, 0x1000)) return 3;   // drops the first page and its alias bookkeeping
    if (mem_query_local(a + PAGE - 1, &local) || local.perm || local.size != PAGE) return 9;
    if (!mem_rewind_restore(&runs, &bytes)) return 4;
    if (memcmp((const void *)(uintptr_t)a, pat, sizeof pat)) return 5;
    for (const uint8_t *p = (const uint8_t *)(uintptr_t)(a + 0x1000); p < (const uint8_t *)(uintptr_t)(a + 0x1010); p++)
        if (*p) return 6;   // the second page's scribble must be undone too
    uint64_t first = (a - L.alias.base) / PAGE;
    plat_mutex_lock(&lock);
    int mapped = alias_pages[first] && alias_pages[first + 1];
    plat_mutex_unlock(&lock);
    if (!mapped) return 7;
    mem_unmap_physical(a, 0x2000);   // leave the pages as the test found them
    return 0;
}

// The withheld-span contract (the review's withheld-decommit finding, fixed in e2175d9): a proven
// live occupant keeps the stack-map entry on unmap - the span must not reappear as fresh free memory
// while its stack bytes rest in the pages (a recommit does not zero) - and a later unmap after the
// occupant left pops the entry and decommits. UNKNOWN pops too, without the decommit (run 165's
// lesson: refusing plain-boot bookkeeping on a busy probe breaks the boot harder). The map-side
// refusal (a proven occupant under a map) rides along.
int mem_stack_test(void) {
    uint64_t dst = (L.stack.base + L.stack.size - 0x400000) & ~(PAGE - 1);
    uint64_t src = 0;
    for (uint64_t off = 0x400000; off < 0x4000000 && !src; off += 0x100000) {
        src = L.alias.base + ALIAS_SIZE - off;   // the alias tail area; mem_rewind_test used the last 0x2000
        if (!mem_commit_free(src, 0x100000)) src = 0;
    }
    if (!src) return 1;
    if (!mem_commit_free(src + 0x100000, 0x100000)) return 1;   // a second block: the refusal's map source
    memset((void *)(uintptr_t)src, 0x5b, 0x1000);   // a marker the copy must carry
    if (mem_map(dst, src, 0x100000) != R_OK) return 2;
    uint8_t first = *(const uint8_t *)(uintptr_t)dst;
    if (first != 0x5b) return 3;   // the map copied the source

    stack_probe_fake = 0x51;
    stack_probe_override = 1;
    if (mem_unmap(dst, src, 0x100000) != R_OK) { stack_probe_override = 0; return 4; }
    unsigned kept = nstack_maps;
    if (!kept) { stack_probe_override = 0; return 5; }   // the entry must stay taken on a proven occupant
    RtMemoryInfo qi;
    if (mem_query(dst, &qi) != R_OK || qi.state != ST_STACK) { stack_probe_override = 0; return 6; }
    if (mem_map(dst + 0x100000, src, 0x100000) != R_INVALID_REGION) { stack_probe_override = 0; return 7; }   // a kept entry refuses overlaps
    if (mem_map(dst + 0x100000, src + 0x100000, 0x100000) != R_INVALID_STATE) { stack_probe_override = 0; return 8; }   // the map-side refusal on a proven occupant

    stack_probe_fake = 0;   // the occupant left
    if (mem_unmap(dst, src, 0x100000) != R_OK) { stack_probe_override = 0; return 9; }
    if (nstack_maps != kept - 1) { stack_probe_override = 0; return 10; }   // popped + decommitted

    stack_probe_fake = (uint64_t)-1;   // UNKNOWN: pops without the decommit (run 165's direction)
    if (mem_map(dst, src, 0x100000) != R_OK) { stack_probe_override = 0; return 11; }
    unsigned before = nstack_maps;
    if (mem_unmap(dst, src, 0x100000) != R_OK || nstack_maps != before - 1) { stack_probe_override = 0; return 12; }

    stack_probe_override = 0;
    mem_unmap_physical(src, 0x200000);   // leave the alias range as the test found it
    return 0;
}
