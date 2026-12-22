// bar361: the offline capture-consistency scanner (architecture study C1, first bar).
//
// Scans an existing capture bundle (meta.bin + snapshot.bin + threads.bin) WITHOUT a run and
// answers two questions the post-restore hunt cannot:
//   1. FOLD CENSUS: which qwords in the captured world are bit-31 folds - v (bit 31 clear)
//      lies outside every captured run, but v | 0x80000000 is covered (both photographed
//      families fold exactly this bit: 0x540001001 <- 0x5c0001001, 0x5e <- 0x8000005e).
//      A fold found HERE exists in the capture itself (= cap): the author live-write it
//      BEFORE the park-gated copy - the restore never touched it. Provenance (meta prov:
//      0 local, 1 deck, 2 replay recap) says whose live world authored it.
//   2. STACK-SPAN COVERAGE: threads.bin's committed stack spans are the arm-time record of
//      the very words the live families fold into (the snapshot runs do not cover moved
//      stacks) - this scan reads them, which no runtime instrument ever did (the journal's
//      'uncov' verdicts only ever consulted snapshot runs).
//
// Usage: rewind_fold_scan <capture-dir>   (read-only; mmap, no guest needed)
// Build: cc -O2 -o rewind_fold_scan tools/rewind_fold_scan.c

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

// ---- memory.c layout mirrors (SnapHead is fixed-size: 8 u64 + StackMap maps[4096] +
// apages/aseens[ALIAS_PAGES], ALIAS_SIZE = 64 GiB / PAGE) ----
#define SNAP_MAGIC      0x52574e4400000001ull
#define ALIAS_PAGES     (64ull * 1024 * 1024 * 1024 / 4096)
#define MAX_STACK_MAPS  4096
#define SNAP_HEAD_BYTES (64 + MAX_STACK_MAPS * 24 + 2 * ALIAS_PAGES)

// ---- rewind.c / host.h layout mirrors ----
#define RW_THREADS_MAGIC 0x0000000052575431ull   // 'RWT1'
#define RW_META_EXT_MAGIC 0x0000000052574d58ull // 'RWMX'

typedef struct { uint64_t addr, size; } Run;

typedef struct { uint64_t addr, size; } SnapRun;

static SnapRun *runs;          // sorted copy of the snapshot's run list
static uint64_t runs_n;
static const uint8_t *content;  // the cumulative run contents (base for all coverage reads)
static uint64_t content_off;    // file offset of run 0's bytes

// binary search on the sorted list (runs are non-overlapping by construction)
static int covered(uint64_t a, uint64_t *idx) {
    uint64_t lo = 0, hi = runs_n;
    while (lo < hi) {
        uint64_t m = lo + (hi - lo) / 2;
        if (runs[m].addr <= a) lo = m + 1; else hi = m;
    }
    if (lo == 0) return 0;
    uint64_t i = lo - 1;
    if (idx) *idx = i;
    return a < runs[i].addr + runs[i].size;
}

// the capture's qword at a (like mem_rewind_captured, without the buffer)
static int cap_qword(uint64_t a, uint64_t *out) {
    uint64_t i;
    if (!covered(a, &i)) return 0;
    uint64_t base = content_off;
    for (uint64_t k = 0; k < i; k++) base += runs[k].size;
    memcpy(out, content + base + (a - runs[i].addr), 8);
    return 1;
}

typedef struct { uint64_t count, samples_shown; uint64_t saddr[4], sval[4]; } Fam;

static Fam *fams;            // per-origin-run family buckets
static uint64_t folds_total;

static void scan_span(const uint8_t *p, uint64_t bytes, uint64_t span_addr, const char *what) {
    uint64_t found = 0;
    for (uint64_t o = 0; o + 8 <= bytes; o += 8) {
        uint64_t v;
        memcpy(&v, p + o, 8);
        if (!v || (v & 0x80000000ull) || (v >> 40)) continue;   // guest-plausible pointer shape
        uint64_t orig = v | 0x80000000ull;
        uint64_t fi;
        if (!covered(orig, &fi)) continue;
        uint64_t dummy;
        if (covered(v, &dummy)) continue;                       // the live unwrap is covered too: not a fold
        found++;
        if (getenv("FOLD_DUMP")) {   // bar361: full candidate list + origin-content vetting
            // A real fold's origin points at an OBJECT: its head qword is a module pointer
            // (vtable/code/TLS: >> 32 in [0x700,0x7ff]) or a covered pointer. A float pair's
            // "origin" holds unrelated data - that separates the census candidates offline.
            uint64_t oq = 0;
            int oh = cap_qword(orig, &oq);
            uint64_t r32 = oq >> 32;
            const char *oc = !oh ? "nocontent"
                             : !oq ? "null"
                             : r32 >= 0x700 && r32 <= 0x7ff ? "MODULE"
                             : r32 == 0x11 ? "stack"
                             : r32 >= 0x3 && r32 <= 0xc ? "heap"
                             : r32 ? "far" : "small";
            printf("  cand %#llx = %#llx origin %#llx -> [%s] %#llx\n",
                   (unsigned long long)(span_addr + o), (unsigned long long)v,
                   (unsigned long long)orig, oc, (unsigned long long)oq);
        }
        Fam *f = &fams[fi];
        f->count++;
        if (f->samples_shown < 4) {
            f->saddr[f->samples_shown] = span_addr + o;
            f->sval[f->samples_shown] = v;
            f->samples_shown++;
        }
    }
    folds_total += found;
    printf("  [%s] %llu qwords scanned, %llu fold candidate(s)\n",
           what, (unsigned long long)bytes / 8, (unsigned long long)found);
}

static void *map_file(const char *path, uint64_t *size_out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { perror(path); exit(1); }
    struct stat st;
    if (fstat(fd, &st)) { perror("fstat"); exit(1); }
    void *p = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED) { perror("mmap"); exit(1); }
    if (size_out) *size_out = st.st_size;
    return p;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s <capture-dir>\n", argv[0]); return 1; }
    char path[512];

    // ---- meta.bin: provenance + capture age ----
    snprintf(path, sizeof path, "%s/meta.bin", argv[1]);
    uint64_t msz;
    uint8_t *m = map_file(path, &msz);
    uint64_t magic, play_host, flow, input_n, cap_presents;
    memcpy(&magic, m, 8);
    uint32_t version, prov;
    memcpy(&version, m + 8, 4);
    memcpy(&prov, m + 12, 4);
    memcpy(&play_host, m + 16, 8);
    memcpy(&flow, m + 24, 8);
    memcpy(&input_n, m + 32, 8);
    memcpy(&cap_presents, m + 40, 8);
    printf("meta.bin: magic %#llx version %u PROVENANCE %u (0 local, 1 deck, 2 replay-recap), "
           "play_host %#llx flow %#llx input_n %llu CAPTURE_AT_PRESENT %llu\n",
           (unsigned long long)magic, version, prov, (unsigned long long)play_host,
           (unsigned long long)flow, (unsigned long long)input_n, (unsigned long long)cap_presents);
    if (msz >= 336 && memcmp(m + 304, "RWMX", 4) == 0) {
        uint64_t mod_hash;
        memcpy(&mod_hash, m + 320, 8);
        printf("  build fingerprint %#llx\n", (unsigned long long)mod_hash);
    }
    munmap(m, msz);

    // ---- snapshot.bin: run list + contents ----
    snprintf(path, sizeof path, "%s/snapshot.bin", argv[1]);
    uint64_t ssz;
    uint8_t *s = map_file(path, &ssz);
    uint64_t smagic, run_count, content_bytes, mperm_bytes, heap_size, nstack_maps;
    memcpy(&smagic, s, 8);
    memcpy(&heap_size, s + 8, 8);
    memcpy(&nstack_maps, s + 32, 8);
    memcpy(&run_count, s + 40, 8);
    memcpy(&content_bytes, s + 48, 8);
    memcpy(&mperm_bytes, s + 56, 8);
    if (smagic != SNAP_MAGIC) { fprintf(stderr, "snapshot.bin: bad magic\n"); return 1; }
    uint64_t runs_off = SNAP_HEAD_BYTES + mperm_bytes;
    uint64_t content_base = runs_off + run_count * sizeof(SnapRun);
    if (content_base + content_bytes > ssz) { fprintf(stderr, "snapshot.bin: truncated\n"); return 1; }
    runs_n = run_count;
    runs = malloc(runs_n * sizeof *runs);
    if (!runs) { perror("malloc"); return 1; }
    memcpy(runs, s + runs_off, runs_n * sizeof *runs);
    // sort by address (the walk order is not guaranteed)
    for (uint64_t i = 1; i < runs_n; i++)
        for (uint64_t j = i; j > 0 && runs[j - 1].addr > runs[j].addr; j--) {
            SnapRun t = runs[j - 1]; runs[j - 1] = runs[j]; runs[j] = t;
        }
    content = s;
    content_off = content_base;
    uint64_t covered_bytes = 0;
    for (uint64_t i = 0; i < runs_n; i++) covered_bytes += runs[i].size;
    printf("snapshot.bin: %llu run(s), %.1f MiB contents, heap_size %#llx, nstack_maps %llu; "
           "coverage check follows\n",
           (unsigned long long)runs_n, covered_bytes / 1048576.0,
           (unsigned long long)heap_size, (unsigned long long)nstack_maps);
    for (uint64_t i = 0; i < runs_n && i < 200; i++)
        printf("  run %llu: %#llx + %#llx\n", (unsigned long long)i,
               (unsigned long long)runs[i].addr, (unsigned long long)runs[i].size);

    fams = calloc(runs_n, sizeof *fams);

    // ---- the known family words: what does the CAPTURE hold there? ----
    printf("family lookups (capture qwords):\n");
    static const struct { uint64_t a; const char *n; } probe[] = {
        {0x5df0c0aa0, "T0x1005 waddr-word (the bar357 =cap 0x8-family slot)"},
        {0x5c0001001, "the FreeFuncMode0 family ORIGIN (intact per bar355)"},
        {0x540001001, "the FreeFuncMode0 family FOLD (read pointer)"},
        {0x8000005e, "the 0x5e-family ORIGIN (unmapped per bar356)"},
    };
    for (unsigned i = 0; i < sizeof probe / sizeof probe[0]; i++) {
        uint64_t v;
        if (cap_qword(probe[i].a, &v))
            printf("  %#llx (%s): %#llx\n", (unsigned long long)probe[i].a, probe[i].n,
                   (unsigned long long)v);
        else
            printf("  %#llx (%s): NOT covered by the snapshot runs\n",
                   (unsigned long long)probe[i].a, probe[i].n);
    }

    // ---- fold census over the snapshot contents ----
    printf("fold census (v bit31 clear, v uncovered, v|0x80000000 covered):\n");
    folds_total = 0;
    {
        // the contents are cumulative in file order = run LIST order (pre-sort copy)
        const SnapRun *file_runs = (const SnapRun *)(s + runs_off);
        uint64_t off = content_base;
        for (uint64_t i = 0; i < runs_n; i++) {
            scan_span(s + off, file_runs[i].size, file_runs[i].addr, "snapshot runs");
            off += file_runs[i].size;
        }
    }

    // ---- threads.bin: the stack-span census (the coverage no runtime instrument read) ----
    // bar361 correction: the blob covers [base, stack_top) with base = stack_top - stack_bytes
    // (rw_stack_span's downward page walk, kernel.c); the record's sp is the RAW parked sp, not
    // the blob base. The earlier runs' stack ADRESSES were mis-attributed (values unaffected).
    snprintf(path, sizeof path, "%s/threads.bin", argv[1]);
    uint64_t tsz;
    uint8_t *t = map_file(path, &tsz);
    uint64_t tmagic, tcount;
    memcpy(&tmagic, t, 8);
    memcpy(&tcount, t + 8, 8);
    if (tmagic != RW_THREADS_MAGIC) { fprintf(stderr, "threads.bin: bad magic\n"); return 1; }
    printf("threads.bin: %llu record(s)\n", (unsigned long long)tcount);
    uint64_t tp = 16, stack_folds = 0;
    for (uint64_t i = 0; i < tcount; i++) {
        uint64_t id, sp, stack_top, stack_bytes, cpu_bytes, tls_bytes, tlr_bytes;
        memcpy(&id, t + tp, 8);
        memcpy(&sp, t + tp + 56, 8);
        memcpy(&stack_top, t + tp + 64, 8);
        memcpy(&cpu_bytes, t + tp + 72, 8);
        memcpy(&tls_bytes, t + tp + 80, 8);
        memcpy(&tlr_bytes, t + tp + 88, 8);
        memcpy(&stack_bytes, t + tp + 96, 8);
        uint64_t base = stack_top - stack_bytes;
        uint64_t body = cpu_bytes + tls_bytes + tlr_bytes + stack_bytes;
        const uint8_t *stack = t + tp + 104 + body - stack_bytes;
        printf("  rec %llu: id %#llx sp %#llx blob [%#llx..%#llx) (%llu bytes)\n",
               (unsigned long long)i, (unsigned long long)id,
               (unsigned long long)sp, (unsigned long long)base,
               (unsigned long long)stack_top, (unsigned long long)stack_bytes);

        // bar362 OFFLINE PROBE: the known live-family poison addresses - what did the arm-time
        // stack hold there? bar356-a's fault-time values: 0x11ffff660 = 0x540001001 (folded),
        // 0x11267fee8 = 0x5e (folded). If the capture holds the FOLD too, the folding store
        // predates the arm (a live-world bug); if it holds the ORIGIN (0x5c0001001 /
        // 0x8000005e), the fold formed between arm and fault (the restore's watch window).
        if (0x11ffff660 >= base && 0x11ffff660 < stack_top) {
            uint64_t q;
            memcpy(&q, stack + (0x11ffff660 - base), 8);
            printf("    PROBE 0x11ffff660 (T0x1001 poison word; bar356 live 0x540001001, "
                   "origin 0x5c0001001): capture %#llx\n", (unsigned long long)q);
        }
        if (0x11267fee8 >= base && 0x11267fee8 < stack_top) {
            uint64_t q;
            memcpy(&q, stack + (0x11267fee8 - base), 8);
            printf("    PROBE 0x11267fee8 (T0x100c poison word; bar356 live 0x5e, origin "
                   "0x8000005e): capture %#llx\n", (unsigned long long)q);
        }
        uint64_t before = folds_total;
        scan_span(stack, stack_bytes, base, "stack span");
        stack_folds += folds_total - before;
        tp += 104 + body;
    }
    printf("stack-span fold candidates total: %llu\n", (unsigned long long)stack_folds);

    // ---- family report ----
    printf("families (by origin run):\n");
    for (uint64_t i = 0; i < runs_n; i++) {
        if (!fams[i].count) continue;
        printf("  origin run %llu (%#llx + %#llx): %llu fold(s); samples:",
               (unsigned long long)i, (unsigned long long)runs[i].addr,
               (unsigned long long)runs[i].size, (unsigned long long)fams[i].count);
        for (uint64_t k = 0; k < fams[i].samples_shown; k++)
            printf(" [%#llx]=%#llx", (unsigned long long)fams[i].saddr[k],
                   (unsigned long long)fams[i].sval[k]);
        printf("\n");
    }
    printf("TOTAL fold candidates: %llu (of which stack spans: %llu)\n",
           (unsigned long long)folds_total, (unsigned long long)stack_folds);
    return 0;
}
