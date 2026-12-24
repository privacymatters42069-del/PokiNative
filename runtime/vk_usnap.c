// Uniform blocks as of the submit call. NVN starts the GPU when nvnQueueSubmitCommands returns and the GPU reads the
// constants soon after; here the replay records for several milliseconds, and the GPU reads a pool's bytes when it
// runs the part that uses them (the VRAM mirror's sync copies run then, vk_memory.c "VRAM mirror"). Meanwhile the game,
// having handed the frame over, rewrites per-object uniform blocks on other threads with no fence: late draws read
// another object's matrix (phantom rocks, a flat far field; TotK 1.2.1's producer f_70008c6460, 14-24 ms after the
// submit). So at the start of a submission's recording every uniform range it binds is copied into an arena of its own,
// and the uniform bindings of the replay use the copy.
// - Only ranges of imported pools (memory the CPU writes) are copied, aligned out to 256 bytes (the largest
//   minUniformBufferOffsetAlignment) and at most 64 KiB from the bound address, overlapping ones merged.
// - A range the GPU wrote in a submission that has not completed is left out: its bytes reach guest memory only with
//   that submission's write-back, the mirror holds them until then.
// - A GPU write within the submission (UpdateUniformBuffer, a storage buffer a shader writes, a buffer copy or fill,
//   an image-to-buffer copy: vk_usnap_drop) drops the copies it touches from then on, so later draws read the result.
// - The arena goes back to a free list once the submission's fence is done (completion thread).
// - Large ranges (KEEP_MIN to KEEP_MAX) keep their copy from one submission to the next, in a buffer of their own, for
//   as long as the write watch reports no write to their pages. In Violet's field a submission binds about 6.8 MiB of
//   uniform ranges, three quarters of it in 80 blocks of 64 KiB, and 89% of the bytes are the previous frame's. A
//   changed range moves to another slot, as submissions in flight still read the old one: up to KEEP_VERS slots per
//   range, each with the generation of its contents, so an idle one takes only the pages written since.
//   TOTK_UBO_KEEP=0 copies every range each time; =check compares every kept copy with guest memory and logs
//   differences.
// The design follows MacNativeGames' TOTK_UBO_SNAPSHOT (games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m usnap_take,
// usnap_drop; MIT, Copyright (c) 2026 jhaizhou); the code is ours.
// The copy is taken where vk_exec_record starts: at the submit call when the replay runs on the submitting thread, later
// with TOTK_REPLAY_ASYNC. TOTK_UBO_SNAPSHOT=0 binds live memory as before; =ab alternates (TOTK_AB).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include "platform/platform.h"

#define ALIGN 256u
#define MAX_RANGE (64u << 10)
#define ARENA_MIN (4u << 20)
#define CALL_DEPTH 16

typedef struct Arena {
    struct Arena *next;
    VkBuffer buf;
    VmaAllocation alloc;
    uint8_t *map;
    uint64_t size;
} Arena;

typedef struct { uint64_t lo, hi; } Rng;
typedef struct { uint64_t lo, hi, off; int dropped, keep; VkBuffer buf; } Reg;   // keep: way of kept[], or -1
typedef struct { uint64_t lo, hi, fence; } Wrote;

static struct {
    int mode;                   // rt_knob: 0 off, 1 on, 2 ab
    int on;                     // this submission has a snapshot
    uint64_t fence, gen;
    Arena *arena;
    Rng *col;                   // collected ranges
    int ncol, ccol;
    Reg *reg;                   // merged, sorted by lo, disjoint
    int nreg, creg;
    Wrote *wr;                  // GPU writes of submissions not known to be complete
    int nwr, cwr;
    // since the last summary
    uint64_t subs, regions, bytes, copy_ns, hits, drops, inflight, refused, off_subs;
} U;

// ---- kept copies (replay thread only)
#define KEEP_MIN (8u << 10)
#define KEEP_MAX (128u << 10)
#define KEEP_CLASSES 4                  // slots of 16, 32, 64 and 128 KiB
#define KEEP_SLAB (2u << 20)
#define KEEP_SLABS 32
#define KEEP_VERS 4
#define KEEP_SETS 256
#define KEEP_WAYS 4
typedef struct { VkBuffer buf; VmaAllocation alloc; uint8_t *map; } Slab;
typedef struct { uint64_t fence; uint32_t slab, off; } Slot;   // fence: the last submission that reads it
typedef struct { Slot *v; uint32_t head, n, cap; } SlotQueue;  // free slots, oldest release first
typedef struct {
    uint64_t lo, hi, used;              // lo 0: empty; used: the last submission that bound it
    uint64_t pool;                      // vk_mem_pool_serial
    int cls, stale, nv, cur;            // cur: the version of the newest contents
    uint32_t gen[KEEP_VERS];
    Slot v[KEEP_VERS];
} Kept;
static struct {
    int mode;                           // 0 not read yet, 1 off, 2 on, 3 check
    Slab slab[KEEP_SLABS];
    uint32_t nslab;
    SlotQueue free[KEEP_CLASSES];
    Kept kept[KEEP_SETS][KEEP_WAYS];
    VkMemCheck chk[KEEP_SETS * KEEP_WAYS];
    uint8_t changed[KEEP_SETS * KEEP_WAYS];
    int reg[KEEP_SETS * KEEP_WAYS], n;  // this submission's candidates: indices into U.reg
    uint64_t reused, reused_bytes, updated, copied, copied_bytes, full, bad;   // since the last summary
} K;

static Arena *free_arenas;
static PlatMutex free_lock = PLAT_MUTEX_INIT;

static void *grow(void *p, int *cap, size_t elem) {
    int n = *cap ? *cap * 2 : 1024;
    void *q = realloc(p, (size_t)n * elem);
    if (!q) rt_fatal("vk_usnap: out of memory");
    *cap = n;
    return q;
}

static Arena *arena_get(uint64_t need) {
    plat_mutex_lock(&free_lock);
    Arena **pp = &free_arenas, *a = NULL;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->size >= need) {
            a = *pp, *pp = a->next;
            break;
        }
    plat_mutex_unlock(&free_lock);
    if (a) return a;
    a = calloc(1, sizeof *a);
    if (!a) rt_fatal("vk_usnap: out of memory");
    a->size = need < ARENA_MIN ? ARENA_MIN : (need + (1u << 20) - 1) & ~(uint64_t)((1u << 20) - 1);
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = a->size,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    // Device-local through the BAR when the device has it (the GPU reads constants on every draw), else host memory.
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                           VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    VkResult res = vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &a->buf, &a->alloc, &info);
    if (res != VK_SUCCESS) {
        rt_log("vk_usnap: arena of %llu bytes failed (%d): this submission binds live memory",
               (unsigned long long)a->size, (int)res);
        free(a);
        return NULL;
    }
    a->map = info.pMappedData;
    rt_log("vk_usnap: new arena of %.1f MiB", a->size / 1048576.0);
    return a;
}

static void slot_free(int cls, Slot s) {
    SlotQueue *q = &K.free[cls];
    if (q->n == q->cap) {
        uint32_t cap = q->cap ? q->cap * 2 : 128;
        Slot *v = malloc(cap * sizeof *v);
        if (!v) rt_fatal("vk_usnap: out of memory");
        for (uint32_t i = 0; i < q->n; i++) v[i] = q->v[(q->head + i) % q->cap];
        free(q->v);
        q->v = v, q->cap = cap, q->head = 0;
    }
    q->v[(q->head + q->n++) % q->cap] = s;
}

// A slot no submission in flight reads. 0: every slab is in use.
static int slot_get(int cls, uint64_t done, Slot *out) {
    SlotQueue *q = &K.free[cls];
    if (!q->n || q->v[q->head].fence > done) {
        if (K.nslab == KEEP_SLABS) return 0;
        Slab *b = &K.slab[K.nslab];
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = KEEP_SLAB,
                                 .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                               VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &b->buf, &b->alloc, &info) != VK_SUCCESS) return 0;
        b->map = info.pMappedData;
        uint32_t size = (16u << 10) << cls;
        for (uint32_t off = 0; off < KEEP_SLAB; off += size) slot_free(cls, (Slot){0, K.nslab, off});
        K.nslab++;
        // the new slots are at the tail, behind released ones still in flight: bring one to the head
        while (q->v[q->head].fence > done) {
            Slot s = q->v[q->head];
            q->head = (q->head + 1) % q->cap, q->n--;
            slot_free(cls, s);
        }
    }
    *out = q->v[q->head];
    q->head = (q->head + 1) % q->cap, q->n--;
    return 1;
}

// The entry of [lo, hi) in its set, else the way to replace: an empty one, else the one unused for longest.
static Kept *kept_find(uint64_t lo, uint64_t hi, int *way) {
    uint32_t set = (uint32_t)((lo / ALIGN) * 0x9e3779b97f4a7c15ull >> 56);
    Kept *w = K.kept[set], *old = w;
    for (int i = 0; i < KEEP_WAYS; i++) {
        if (w[i].lo == lo && w[i].hi == hi) { old = &w[i]; break; }
        if (old->lo && (!w[i].lo || w[i].used < old->used)) old = &w[i];
    }
    *way = (int)(old - &K.kept[0][0]);
    return old;
}

// Points this submission's large ranges at their kept copies, bringing the ones that changed up to date. A range left
// with keep < 0 goes into the arena.
static void keep_ranges(void) {
    uint64_t done = vk_sync_fence_done();
    int way;
    for (int i = 0; i < K.n; i++) {
        const Reg *r = &U.reg[K.reg[i]];
        const Kept *e = kept_find(r->lo, r->hi, &way);
        K.chk[i] = (VkMemCheck){r->lo, r->hi, e->lo == r->lo && e->hi == r->hi ? e->gen[e->cur] : 0};
    }
    // The writes are looked up before the copies: one that lands during a copy carries a newer generation next time.
    uint32_t now = vk_mem_changed_runs(K.chk, K.changed, K.n);
    for (int i = 0; i < K.n; i++) {
        Reg *r = &U.reg[K.reg[i]];
        uint64_t n = r->hi - r->lo;
        const void *guest = (const void *)(uintptr_t)r->lo;
        Kept *e = kept_find(r->lo, r->hi, &way);
        VkMemSpan sp;
        uint64_t pool = vk_mem_resolve(r->lo, n, &sp) ? vk_mem_pool_serial(&sp) : 0;
        if (e->lo != r->lo || e->hi != r->hi) {
            if (e->lo && e->used == U.fence) continue;   // the set is full of this submission's ranges
            for (int k = 0; k < e->nv; k++) slot_free(e->cls, e->v[k]);
            *e = (Kept){.lo = r->lo, .hi = r->hi};
            while ((16ull << 10 << e->cls) < n) e->cls++;
        }
        int whole = e->stale || e->pool != pool || K.changed[i] == 2;   // no version can be brought up to date by pages
        if (e->nv && !whole && !K.changed[i]) {
            K.reused++, K.reused_bytes += n;
        } else {
            int to = -1;   // the newest idle version, else another slot
            for (int k = 0; k < e->nv; k++)
                if (e->v[k].fence <= done && (to < 0 || e->gen[k] > e->gen[to])) to = k;
            if (to < 0) {
                if (e->nv == KEEP_VERS || !slot_get(e->cls, done, &e->v[e->nv])) {
                    if (whole) e->stale = 1;
                    K.full++;
                    continue;
                }
                to = e->nv++, e->gen[to] = 0;
            }
            if (whole)
                for (int k = 0; k < e->nv; k++) e->gen[k] = 0;
            uint8_t *dst = K.slab[e->v[to].slab].map + e->v[to].off;
            if (e->gen[to]) K.updated++, K.copied_bytes += vk_mem_copy_newer(dst, r->lo, r->hi, e->gen[to]);
            else memcpy(dst, guest, n), K.copied++, K.copied_bytes += n;
            vmaFlushAllocation(vk_ctx()->vma, K.slab[e->v[to].slab].alloc, e->v[to].off, n);
            e->gen[to] = now, e->cur = to, e->stale = 0, e->pool = pool;
        }
        Slot *v = &e->v[e->cur];
        if (K.mode == 3 && memcmp(K.slab[v->slab].map + v->off, guest, n)) {
            uint8_t again;   // a write since the lookup is a race every copy has, not a missed write
            VkMemCheck c = {r->lo, r->hi, now};
            vk_mem_changed_runs(&c, &again, 1);
            if (!again && K.bad++ < 50)
                rt_log("vk_usnap: kept copy of %#llx+%#llx differs from guest memory without a write seen",
                       (unsigned long long)r->lo, (unsigned long long)n);
        }
        v->fence = e->used = U.fence;
        r->keep = way, r->buf = K.slab[v->slab].buf, r->off = v->off;
    }
}

static void arena_done(void *arg) {   // completion thread: the GPU has read it
    Arena *a = arg;
    plat_mutex_lock(&free_lock);
    a->next = free_arenas, free_arenas = a;
    plat_mutex_unlock(&free_lock);
}

static void collect(const op_hdr *h, int depth) {
    for (;;) {
        if (h->size < sizeof *h || (h->size & 7) || h->op >= OP_COUNT_)
            rt_fatal("vk_usnap: corrupt command record at %p: op %u size %u", (const void *)h, h->op, h->size);
        const void *a = nvn_op_payload(h);
        if (h->op == OP_END) return;
        if (h->op == OP_JUMP) {
            h = (const op_hdr *)(uintptr_t)((const p_jump *)a)->target;
            continue;
        }
        if (h->op == OP_CALL && depth < CALL_DEPTH) collect(nvn_op_first(((const p_jump *)a)->target), depth + 1);
        if (h->op == OP_BIND_UBO) {
            const p_bind_buf *b = a;
            if (b->addr && b->size) {
                if (U.ncol == U.ccol) U.col = grow(U.col, &U.ccol, sizeof *U.col);
                uint64_t n = b->size < MAX_RANGE ? b->size : MAX_RANGE;
                U.col[U.ncol++] = (Rng){b->addr & ~(uint64_t)(ALIGN - 1), b->addr + n};
            }
        }
        h = nvn_op_next(h);
    }
}

static int by_lo(const void *a, const void *b) {
    uint64_t x = ((const Rng *)a)->lo, y = ((const Rng *)b)->lo;
    return x < y ? -1 : x > y;
}
static int wr_by_lo(const void *a, const void *b) {
    uint64_t x = ((const Wrote *)a)->lo, y = ((const Wrote *)b)->lo;
    return x < y ? -1 : x > y;
}

// Sorts the collected ranges by lo. A town frame binds about 10,000 uniform ranges and qsort took half a millisecond
// of the copy's 0.96 ms on the game thread, so they go through an LSD radix sort on (lo - lowest) / ALIGN, three
// passes of 11 bits; qsort is left for a span that does not fit in 33 bits (2 TiB).
#define RADIX_BITS 11
static void sort_col(void) {
    static Rng *tmp;
    static int ctmp;
    int n = U.ncol;
    if (n < 2) return;
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < n; i++) {
        if (U.col[i].lo < lo) lo = U.col[i].lo;
        if (U.col[i].lo > hi) hi = U.col[i].lo;
    }
    if ((hi - lo) / ALIGN >> (3 * RADIX_BITS)) {
        qsort(U.col, (size_t)n, sizeof *U.col, by_lo);
        return;
    }
    if (ctmp < n) {
        free(tmp);
        ctmp = U.ccol;
        if (!(tmp = malloc((size_t)ctmp * sizeof *tmp))) rt_fatal("vk_usnap: out of memory");
    }
    Rng *src = U.col, *dst = tmp;
    for (int pass = 0; pass < 3; pass++) {
        int shift = pass * RADIX_BITS, count[1 << RADIX_BITS] = {0};
        for (int i = 0; i < n; i++) count[(src[i].lo - lo) / ALIGN >> shift & ((1 << RADIX_BITS) - 1)]++;
        for (int k = 0, sum = 0; k < 1 << RADIX_BITS; k++) {
            int c = count[k];
            count[k] = sum, sum += c;
        }
        for (int i = 0; i < n; i++) dst[count[(src[i].lo - lo) / ALIGN >> shift & ((1 << RADIX_BITS) - 1)]++] = src[i];
        Rng *t = src;
        src = dst, dst = t;
    }
    if (src != U.col) memcpy(U.col, src, (size_t)n * sizeof *src);   // three passes end in tmp
}

// Keeps the GPU writes of submissions that are not done, merged into disjoint ranges sorted by lo (the terrain rewrites
// one block before every draw: hundreds of equal entries), each with the newest fence among its parts.
static void wr_prune(void) {
    uint64_t done = vk_sync_fence_done();
    int n = 0;
    for (int i = 0; i < U.nwr; i++)
        if (U.wr[i].fence > done) U.wr[n++] = U.wr[i];
    qsort(U.wr, (size_t)n, sizeof *U.wr, wr_by_lo);
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && U.wr[i].lo <= U.wr[m - 1].hi) {
            if (U.wr[i].hi > U.wr[m - 1].hi) U.wr[m - 1].hi = U.wr[i].hi;
            if (U.wr[i].fence > U.wr[m - 1].fence) U.wr[m - 1].fence = U.wr[i].fence;
        } else {
            U.wr[m++] = U.wr[i];
        }
    }
    U.nwr = m;
}
static int wr_hits(uint64_t lo, uint64_t hi) {   // wr_prune ran: disjoint, sorted
    int a = 0, b = U.nwr;
    while (a < b) {
        int k = (a + b) / 2;
        if (U.wr[k].hi <= lo) a = k + 1;
        else b = k;
    }
    return a < U.nwr && U.wr[a].lo < hi;
}

static void summary(void) {
    if (U.subs + U.off_subs < ((rt_trace & RT_TRACE_PERF) ? 600u : 3600u)) return;
    double s = U.subs ? (double)U.subs : 1.0;
    rt_log("vk_usnap: %llu submissions with a snapshot, %llu without; per submission %.0f ranges, %.1f KiB copied in "
           "%.3f ms, %.0f uniform bindings from the copy, %.1f dropped by GPU writes, %.1f left out (GPU writes in "
           "flight), %.1f refused (not an imported pool)",
           (unsigned long long)U.subs, (unsigned long long)U.off_subs, U.regions / s, U.bytes / s / 1024.0,
           U.copy_ns / s / 1e6, U.hits / s, U.drops / s, U.inflight / s, U.refused / s);
    if (K.mode > 1)
        rt_log("vk_usnap: kept copies per submission: %.0f unchanged (%.1f KiB), %.1f brought up to date, %.1f copied "
               "whole (%.1f KiB copied for both), %.1f without a slot; %u slabs of 2 MiB%s", K.reused / s,
               K.reused_bytes / s / 1024.0, K.updated / s, K.copied / s, K.copied_bytes / s / 1024.0, K.full / s,
               K.nslab, K.bad ? "; DIFFERENCES FOUND" : "");
    K.reused = K.reused_bytes = K.updated = K.copied = K.copied_bytes = K.full = 0;
    U.subs = U.off_subs = U.regions = U.bytes = U.copy_ns = U.hits = U.drops = U.inflight = U.refused = 0;
}

void vk_usnap_begin(const uint64_t *handles, int n, uint64_t fence) {
    if (!U.mode) U.mode = rt_knob("UBO_SNAPSHOT", "1") + 1;   // stored +1: 0 is "not read yet"
    if (!K.mode) {
        const char *e = cfg_get("TOTK_UBO_KEEP");
        K.mode = e && !strcmp(e, "0") ? 1 : e && !strcmp(e, "check") ? 3 : 2;
    }
    U.on = 0, U.fence = fence, U.gen++;
    summary();
    if (!RT_KNOB_ON(U.mode - 1)) {
        U.off_subs++;
        return;
    }
    uint64_t t0 = kern_now_ns();
    U.ncol = 0;
    for (int i = 0; i < n; i++)
        if (handles[i]) collect(nvn_op_first(handles[i]), 0);
    sort_col();
    wr_prune();
    // merge, keeping only what lies wholly in one imported pool and no GPU write in flight touches
    U.nreg = 0, K.n = 0;
    uint64_t total = 0;
    for (int i = 0; i < U.ncol;) {
        uint64_t lo = U.col[i].lo, hi = U.col[i].hi;
        for (i++; i < U.ncol && U.col[i].lo <= hi; i++)
            if (U.col[i].hi > hi) hi = U.col[i].hi;
        VkMemSpan sp;
        if (!vk_mem_resolve(lo, hi - lo, &sp) || sp.alloc || !sp.pool || sp.avail < hi - lo ||
            (sp.cls != VK_MCLS_HOST_CACHED && sp.cls != VK_MCLS_HOST_UNC)) {
            U.refused++;
            continue;
        }
        if (wr_hits(lo, hi)) {
            U.inflight++;
            continue;
        }
        if (U.nreg == U.creg) U.reg = grow(U.reg, &U.creg, sizeof *U.reg);
        if (K.mode > 1 && hi - lo >= KEEP_MIN && hi - lo <= KEEP_MAX && K.n < KEEP_SETS * KEEP_WAYS) K.reg[K.n++] = U.nreg;
        U.reg[U.nreg++] = (Reg){.lo = lo, .hi = hi, .keep = -1};
    }
    if (!U.nreg) return;
    if (K.n) keep_ranges();
    for (int i = 0; i < U.nreg; i++)
        if (U.reg[i].keep < 0) U.reg[i].off = total, total += (U.reg[i].hi - U.reg[i].lo + ALIGN - 1) & ~(uint64_t)(ALIGN - 1);
    if (total) {
        if (!(U.arena = arena_get(total))) return;
        for (int i = 0; i < U.nreg; i++) {
            Reg *r = &U.reg[i];
            if (r->keep >= 0) continue;
            r->buf = U.arena->buf;
            memcpy(U.arena->map + r->off, (const void *)(uintptr_t)r->lo, r->hi - r->lo);
        }
        vmaFlushAllocation(vk_ctx()->vma, U.arena->alloc, 0, total);   // a no-op on coherent memory
    }
    U.on = 1;
    U.subs++, U.regions += (uint64_t)U.nreg, U.bytes += total, U.copy_ns += kern_now_ns() - t0;
}

void vk_usnap_end(uint64_t fence) {
    if (U.arena) vk_completion_add(fence, arena_done, U.arena), U.arena = NULL;
    U.on = 0, U.gen++;
}

// First region whose end is above a.
static int first_above(uint64_t a) {
    int lo = 0, hi = U.nreg;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (U.reg[m].hi <= a) lo = m + 1;
        else hi = m;
    }
    return lo;
}

int vk_usnap_find(uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out) {
    if (!U.on || !n) return 0;
    int i = first_above(addr);
    if (i >= U.nreg) return 0;
    const Reg *r = &U.reg[i];
    if (r->dropped || addr < r->lo || addr + n > r->hi) return 0;
    uint64_t off = r->off + (addr - r->lo);
    if (off % align) return 0;
    *out = (VkDescriptorBufferInfo){r->buf, off, n};
    U.hits++;
    return 1;
}

void vk_usnap_drop(uint64_t addr, uint64_t n) {
    if (!U.mode || !n) return;
    if (U.nwr == U.cwr) U.wr = grow(U.wr, &U.cwr, sizeof *U.wr);
    U.wr[U.nwr++] = (Wrote){addr, addr + n, U.fence};
    if (!U.on) return;
    for (int i = first_above(addr); i < U.nreg && U.reg[i].lo < addr + n; i++)
        if (!U.reg[i].dropped) {
            U.reg[i].dropped = 1, U.drops++, U.gen++;
            if (U.reg[i].keep >= 0) (&K.kept[0][0])[U.reg[i].keep].stale = 1;
        }
}

uint64_t vk_usnap_gen(void) { return U.gen; }

// The arenas back on the free list (vk_exec_draw_shutdown: the device is idle, every completion ran).
void vk_usnap_shutdown(void) {
    plat_mutex_lock(&free_lock);
    for (Arena *a = free_arenas, *next; a; a = next) next = a->next, vmaDestroyBuffer(vk_ctx()->vma, a->buf, a->alloc), free(a);
    free_arenas = NULL;
    plat_mutex_unlock(&free_lock);
    for (uint32_t i = 0; i < K.nslab; i++) vmaDestroyBuffer(vk_ctx()->vma, K.slab[i].buf, K.slab[i].alloc);
    for (int i = 0; i < KEEP_CLASSES; i++) free(K.free[i].v);
    memset(&K, 0, sizeof K);
}
