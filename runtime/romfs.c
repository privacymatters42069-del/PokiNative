// Adapted from MacNativeGames games/totk/runtime/romfs.c @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors).
// Read-only game RomFS backed by the player's extracted image.
//
// Input: <romfs>/romfs.bin (rt_config()->romfs), whose six IVFC levels and SHA-256 tools/extract.py verified, and
// romfs-index.bin next to pokinative.exe (TOTK_ROMFS_INDEX overrides), which tools/romfs_index.py wrote together with
// romfs_config.h. fs_init checks the index's SHA-256 and layout and the image size. The full 17 GB hash runs only with
// TOTK_ROMFS_VERIFY=full; a proof file (.romfs-verified-v1 next to the index, or in TOTK_ROMFS_PROOF_DIR) keyed by
// the file's volume, file id, size and times skips it on later starts, TOTK_ROMFS_VERIFY=force ignores the proof.
//
// Reads are positional (platform.h plat_file_pread), so threads read the image in parallel without a file-pointer
// lock. TOTK_ROMFS_MMAP=1 maps the image instead.
//
// Overlays: files listed in a directory's manifest.tsv are served in place of the originals. Each line names a RomFS
// path, the overlay's size and SHA-256 and the original's SHA-256 ("-" adds a file the RomFS lacks; it is numbered
// after the RomFS's own files, file_count + k in path order). The directories, in this order: TOTK_ROMFS_PATCHES and
// TOTK_ROMFS_MODS (unset: romfs-mods next to romfs-index.bin when it has a manifest); "0" = none. A missing path, a size or hash mismatch or a changed original stops the start.
// An overlay file is opened when the game opens it; its identity (volume, file id, size, last write) is kept from the
// start check, and an open that finds another file there stops the game.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "romfs_config.h"
#include "romfs_path.h"
#include "platform/platform.h"
#include "sha256.h"

#define NH 65536                     // RomFS handle slots
#define READ_CHUNK (64u << 20)       // largest single read
#define HASH_CHUNK (8u << 20)
#define SCRIPT_EDGE 7                // an 8-byte constant can cross either edge of a read
#define ADDED UINT64_MAX             // an added overlay file's index until overlay_init numbers it
#define WARM_CHUNK (256u << 10)
#define WARM_MAX_BYTES (512u << 20)
#define WARM_MAX_CHUNKS (WARM_MAX_BYTES / WARM_CHUNK)
#define WARM_HASH_CAP (WARM_MAX_CHUNKS * 2)
#define WARM_TOMBSTONE UINT64_MAX

typedef struct { uint64_t offset, size; uint32_t name, len; } Entry;
_Static_assert(sizeof(Entry) == 24, "index entry layout");

typedef struct { uint32_t volume, pad; uint64_t file_id, size, write_time, create_time; } Identity;   // no padding
typedef struct { uint64_t index, size; char *path, *name; Identity id; int opened; } Overlay;   // opened: logged

static uint8_t *index_bytes;
static size_t index_size;
static uint64_t file_count, strings_offset;
static PlatFile *image;
static const uint8_t *image_map;
static char image_file[2048];
static char pack_dir[2100];          // mods/<TOTK_MOD_PACK> next to romfs-index.bin, empty = no mod pack
static char index_dir[2048];         // the directory of romfs-index.bin: the proof file's default place
static char mount_name[32];
static PlatMutex lock = PLAT_MUTEX_INIT;
static uint64_t handles[NH];         // file index + 1; 0 is free
static uint32_t handle_ovl[NH];      // overlay slot + 1 of an open handle, 0 = original
static PlatFile *handle_file[NH];    // the handle's open overlay file, when handle_ovl is set
static Overlay *overlays;            // sorted by RomFS index after overlay_init
static size_t noverlay, overlay_cap;
static char **added;                 // RomFS paths of the added files, sorted; added[k] is index file_count + k
static size_t nadded;
// Store only the image chunks that were read, never their contents; a launch warms these into the OS file cache.
static PlatMutex warm_lock = PLAT_MUTEX_INIT;
static uint64_t warm_order[WARM_MAX_CHUNKS];
static uint64_t warm_hash[WARM_HASH_CAP];
static uint32_t warm_count, warm_cursor;

typedef struct {
    char magic[8];
    uint32_t version, chunk_size;
    uint64_t image_size;
    uint32_t count, reserved;
    char index_sha256[64];
} WarmHeader;
_Static_assert(sizeof(WarmHeader) == 96, "RomFS warmup header layout");

static void need(int c, const char *m) {
    if (!c) rt_fatal("RomFS: %s", m);
}

static Entry entry(uint64_t i) {
    Entry e;
    memcpy(&e, index_bytes + 24 + i * 24, 24);
    return e;
}
static const char *entry_name(Entry e) { return (const char *)index_bytes + strings_offset + e.name; }

static double now_s(void) { return (double)plat_now_ns() / 1e9; }

typedef struct {
    uint32_t count, pad;
    uint64_t chunks[];
} WarmJob;

static uint32_t warm_hash_slot(uint64_t id) {
    id ^= id >> 30;
    id *= 0xbf58476d1ce4e5b9ull;
    id ^= id >> 27;
    id *= 0x94d049bb133111ebull;
    id ^= id >> 31;
    return (uint32_t)id & (WARM_HASH_CAP - 1);
}

static int warm_find(uint64_t id, uint32_t *found, uint32_t *empty) {
    uint32_t slot = warm_hash_slot(id), tombstone = UINT32_MAX;
    for (uint32_t i = 0; i < WARM_HASH_CAP; i++, slot = (slot + 1) & (WARM_HASH_CAP - 1)) {
        uint64_t value = warm_hash[slot];
        if (value == id) {
            if (found) *found = slot;
            return 1;
        }
        if (value == WARM_TOMBSTONE && tombstone == UINT32_MAX) tombstone = slot;
        if (!value) {
            if (empty) *empty = tombstone == UINT32_MAX ? slot : tombstone;
            return 0;
        }
    }
    if (empty) *empty = tombstone;
    return 0;
}

static void warm_add(uint64_t id) {
    uint32_t slot;
    if (warm_find(id, NULL, &slot)) return;
    if (warm_count == WARM_MAX_CHUNKS) {
        uint64_t old = warm_order[warm_cursor];
        uint32_t old_slot;
        if (warm_find(old, &old_slot, NULL)) warm_hash[old_slot] = WARM_TOMBSTONE;
        warm_order[warm_cursor] = id;
        warm_cursor = (warm_cursor + 1) % WARM_MAX_CHUNKS;
    } else {
        warm_order[warm_count++] = id;
        if (warm_count == WARM_MAX_CHUNKS) warm_cursor = 0;
    }
    if (slot != UINT32_MAX) warm_hash[slot] = id;
}

static int warm_chunk_cmp(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void warmup_main(void *arg) {
    WarmJob *job = arg;
    plat_thread_priority(PLAT_PRIO_IDLE);
    qsort(job->chunks, job->count, sizeof *job->chunks, warm_chunk_cmp);
    uint8_t *buf = malloc(WARM_CHUNK);
    if (!buf) {
        rt_log("romfs warmup: could not allocate its %u KiB read buffer", WARM_CHUNK >> 10);
        free(job);
        return;
    }
    uint64_t done = 0;
    for (uint32_t i = 0; i < job->count; i++) {
        uint64_t off = job->chunks[i] * (uint64_t)WARM_CHUNK;
        uint32_t size = ROMFS_IMAGE_SIZE - off < WARM_CHUNK ? (uint32_t)(ROMFS_IMAGE_SIZE - off) : WARM_CHUNK;
        uint32_t at = 0;
        while (at < size) {
            int64_t n = plat_file_pread(image, buf + at, size - at, off + at);
            if (n <= 0) {
                rt_log("romfs warmup: read failed at image offset %#llx", (unsigned long long)(off + at));
                free(buf);
                free(job);
                return;
            }
            at += (uint32_t)n;
        }
        done += size;
    }
    rt_log("romfs warmup: read %.1f MiB from %u previously used ranges into the OS file cache",
           done / 1048576.0, job->count);
    free(buf);
    free(job);
}

static void warmup_begin(void) {
    char path[PLAT_PATH_MAX * 2];
    if (snprintf(path, sizeof path, "%s/romfs-warmup.bin", index_dir) >= (int)sizeof path) {
        rt_log("romfs warmup: cache path is too long");
        return;
    }
    int64_t file_size = plat_file_size(path);
    uint64_t max_size = sizeof(WarmHeader) + (uint64_t)WARM_MAX_CHUNKS * sizeof(uint64_t);
    if (file_size < 0 && plat_file_exists(path)) {
        rt_log("romfs warmup: could not inspect the local range cache");
        return;
    }
    if (file_size > (int64_t)max_size) {
        rt_log("romfs warmup: ignoring an oversized local cache");
        return;
    }
    uint64_t size = 0;
    uint8_t *data = plat_file_read(path, &size);
    if (file_size >= 0 && !data) {
        rt_log("romfs warmup: could not read the local range cache");
        return;
    }
    if (data) {
        int valid = size >= sizeof(WarmHeader);
        WarmHeader h;
        if (valid) memcpy(&h, data, sizeof h);
        valid = valid && !memcmp(h.magic, "KPRMWUP1", 8) && h.version == 1 && h.chunk_size == WARM_CHUNK &&
                h.image_size == ROMFS_IMAGE_SIZE && h.count <= WARM_MAX_CHUNKS &&
                size == sizeof h + (uint64_t)h.count * sizeof(uint64_t) &&
                !memcmp(h.index_sha256, ROMFS_INDEX_SHA256, sizeof h.index_sha256);
        if (valid) {
            uint64_t limit = (ROMFS_IMAGE_SIZE + WARM_CHUNK - 1) / WARM_CHUNK;
            for (uint32_t i = 0; i < h.count; i++) {
                uint64_t chunk;
                memcpy(&chunk, data + sizeof h + (uint64_t)i * sizeof chunk, sizeof chunk);
                if (chunk < limit) warm_add(chunk + 1);
            }
        } else {
            rt_log("romfs warmup: ignoring an invalid or mismatched cache");
        }
        free(data);
    }
    if (!warm_count) {
        rt_log("romfs warmup: no previous image ranges; recording reads for the next launch");
        return;
    }
    size_t bytes = sizeof(WarmJob) + (size_t)warm_count * sizeof(uint64_t);
    WarmJob *job = malloc(bytes);
    if (!job) {
        rt_log("romfs warmup: could not allocate its range list");
        return;
    }
    job->count = warm_count;
    for (uint32_t i = 0; i < warm_count; i++)
        job->chunks[i] = warm_order[(warm_cursor + i) % warm_count] - 1;
    if (!plat_thread_spawn(warmup_main, job, "romfs warmup", 0)) {
        free(job);
        rt_log("romfs warmup: could not start the background reader");
    }
}

static void warmup_note(uint64_t offset, uint64_t size) {
    if (!size) return;
    uint64_t first = offset / WARM_CHUNK;
    uint64_t last = (offset + size - 1) / WARM_CHUNK;
    plat_mutex_lock(&warm_lock);
    for (uint64_t i = first; i <= last; i++) warm_add(i + 1);
    plat_mutex_unlock(&warm_lock);
}

void romfs_warmup_save(void) {
    plat_mutex_lock(&warm_lock);
    uint32_t count = warm_count;
    if (!count) {
        plat_mutex_unlock(&warm_lock);
        return;
    }
    size_t size = sizeof(WarmHeader) + (size_t)count * sizeof(uint64_t);
    uint8_t *data = calloc(1, size);
    if (!data) {
        plat_mutex_unlock(&warm_lock);
        rt_log("romfs warmup: could not allocate its cache file");
        return;
    }
    WarmHeader h = {.magic = "KPRMWUP1", .version = 1, .chunk_size = WARM_CHUNK,
                    .image_size = ROMFS_IMAGE_SIZE, .count = count};
    memcpy(h.index_sha256, ROMFS_INDEX_SHA256, sizeof h.index_sha256);
    memcpy(data, &h, sizeof h);
    uint64_t *ids = (uint64_t *)(data + sizeof h);
    for (uint32_t i = 0; i < count; i++)
        ids[i] = warm_order[(warm_cursor + i) % warm_count] - 1;
    plat_mutex_unlock(&warm_lock);

    char path[PLAT_PATH_MAX * 2];
    if (snprintf(path, sizeof path, "%s/romfs-warmup.bin", index_dir) >= (int)sizeof path) {
        rt_log("romfs warmup: cache path is too long; ranges were not saved");
    } else if (!plat_file_write_atomic(path, data, size)) {
        rt_log("romfs warmup: could not save the local range cache");
    } else {
        rt_log("romfs warmup: saved %u image ranges for the next launch", count);
    }
    free(data);
}

// ---- positional reads
// Bytes read at off (0 at or past the end of the file), -1 on an I/O error.
static int64_t read_at(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    mem_thaw((uintptr_t)buf, n);   // the kernel's write would fail on a frozen page instead of faulting
    int64_t got = plat_file_pread(f, buf, n, off);
    if (got == -2)   // a read-only page in the buffer: a frozen region missed its thaw
        rt_log("RomFS: read of %u bytes into %p refused: the buffer is not writable", n, buf);
    return got < 0 ? -1 : got;
}

static void read_edge(PlatFile *f, uint8_t *buf, uint8_t n, uint64_t off) {
    uint8_t done = 0;
    while (done < n) {
        int64_t r = read_at(f, buf + done, n - done, off + done);
        if (r <= 0) rt_fatal("RomFS overlay read failure at %#llx", (unsigned long long)(off + done));
        done += (uint8_t)r;
    }
}

static int script_path(const char *path) {
    size_t n = strlen(path);
    if (n < 5) return 0;
    const char *s = path + n - 5;
    return s[0] == '.' && (s[1] == 'b' || s[1] == 'B') && (s[2] == 'l' || s[2] == 'L') &&
           (s[3] == 'u' || s[3] == 'U') && (s[4] == 'a' || s[4] == 'A');
}

static PlatFile *open_read(const char *path) { return plat_file_open(path); }

static Identity identity_of(PlatFile *f) {
    PlatFileId i;
    need(plat_file_id(f, &i), "file information");
    return (Identity){(uint32_t)i.volume, 0, i.file_id, i.size, i.write_time, i.create_time};
}

// ---- SHA-256 over a file range, streaming
static void hex32(const uint8_t d[32], char out[65]) {
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static void sha_range(PlatFile *f, uint64_t offset, uint64_t size, char hex[65], int progress) {
    Sha256 h;
    sha256_init(&h);
    uint8_t *buf = malloc(HASH_CHUNK);
    need(buf != NULL, "hash buffer");
    double t0 = now_s();
    for (uint64_t done = 0; done < size;) {
        uint32_t want = size - done > HASH_CHUNK ? HASH_CHUNK : (uint32_t)(size - done);
        int64_t n = read_at(f, buf, want, offset + done);
        need(n > 0, "read of hash input");
        sha256_update(&h, buf, (size_t)n);
        done += (uint64_t)n;
        if (progress && (done % (2ull << 30) < (uint64_t)n || done == size))
            rt_log("RomFS: hashed %.1f of %.1f GiB (%.0f MiB/s)", done / 1073741824.0, size / 1073741824.0,
                   done / 1048576.0 / (now_s() - t0 + 1e-9));
    }
    uint8_t d[32];
    sha256_final(&h, d);
    free(buf);
    hex32(d, hex);
}

// ---- full image verification with a proof file
typedef struct { char magic[16], sha256[65]; uint8_t pad[7]; Identity id; } RomfsProof;

static void verify_image(const char *dir) {
    const char *mode = cfg_get("TOTK_ROMFS_VERIFY");
    if (!mode || (strcmp(mode, "full") && strcmp(mode, "force"))) return;
    const char *pdir = cfg_get("TOTK_ROMFS_PROOF_DIR");
    if (pdir && *pdir) dir = pdir;
    RomfsProof want = {0}, saved;
    memcpy(want.magic, "TOTKRFS-PROOF-1", 16);
    memcpy(want.sha256, ROMFS_IMAGE_SHA256, sizeof ROMFS_IMAGE_SHA256 < 65 ? sizeof ROMFS_IMAGE_SHA256 : 65);
    want.id = identity_of(image);
    char path[2100];
    need(snprintf(path, sizeof path, "%s/.romfs-verified-v1", dir) < (int)sizeof path, "proof path");
    if (strcmp(mode, "force")) {
        PlatFile *p = open_read(path);
        if (p) {
            int ok = plat_file_pread(p, &saved, sizeof saved, 0) == sizeof saved;
            plat_file_close(p);
            if (ok && !memcmp(&saved, &want, sizeof want)) {
                rt_log("RomFS unchanged since its full SHA-256 check (%s)", path);
                return;
            }
        }
    }
    rt_log("RomFS: verifying the SHA-256 of %s (%llu bytes)", image_file, (unsigned long long)want.id.size);
    char hex[65];
    sha_range(image, 0, want.id.size, hex, 1);
    if (strcmp(hex, ROMFS_IMAGE_SHA256))
        rt_fatal("RomFS image %s has SHA-256 %s, the extraction recorded %s (extract it again)", image_file, hex,
                 ROMFS_IMAGE_SHA256);
    Identity after = identity_of(image);
    need(!memcmp(&after, &want.id, sizeof after), "image changed during verification");
    plat_file_write_atomic(path, &want, sizeof want);
    rt_log("RomFS: image SHA-256 ok");
}

// ---- index lookup
static uint64_t lower(const char *name) {
    uint64_t lo = 0, hi = file_count;
    while (lo < hi) {
        uint64_t m = lo + (hi - lo) / 2;
        if (strcmp(entry_name(entry(m)), name) < 0) lo = m + 1;
        else hi = m;
    }
    return lo;
}

static size_t added_lower(const char *p) {
    size_t lo = 0, hi = nadded;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (strcmp(added[m], p) < 0) lo = m + 1;
        else hi = m;
    }
    return lo;
}

// The index of RomFS path p (an added file: file_count + k), or UINT64_MAX.
static uint64_t file_index(const char *p) {
    uint64_t i = lower(p);
    if (i < file_count && !strcmp(p, entry_name(entry(i)))) return i;
    size_t k = added_lower(p);
    return k < nadded && !strcmp(added[k], p) ? file_count + k : UINT64_MAX;
}

// 1 when a RomFS file or an added one lies under folder (a path ending in '/').
static int folder_exists(const char *folder) {
    size_t n = strlen(folder);
    uint64_t i = lower(folder);
    if (i < file_count && !strncmp(entry_name(entry(i)), folder, n)) return 1;
    size_t k = added_lower(folder);
    return k < nadded && !strncmp(added[k], folder, n);
}

// The overlay slot + 1 that replaces RomFS file i, or 0.
static uint32_t overlay_slot(uint64_t i) {
    size_t lo = 0, hi = noverlay;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (overlays[m].index < i) lo = m + 1;
        else hi = m;
    }
    return lo < noverlay && overlays[lo].index == i ? (uint32_t)(lo + 1) : 0;
}

// ---- overlays
// Loads and checks one overlay folder. A failed check stops the game, except with optional set (the Xbox prompts
// folder): the folder is dropped, the reason logged, and 0 returned. Returns 1 when the folder is loaded or has no
// manifest.
static int overlay_load(const char *dir, int optional) {
#define BAD(...) do { if (!optional) rt_fatal(__VA_ARGS__); rt_log(__VA_ARGS__); goto bad; } while (0)
    char path[2100];
    need(snprintf(path, sizeof path, "%s/manifest.tsv", dir) < (int)sizeof path, "overlay path");
    FILE *m = fopen(path, "rb");
    if (!m) {
        rt_log("RomFS overlay: none (%s)", path);
        return 1;
    }
    char line[8192];
    size_t first = noverlay;
    uint64_t hashed = 0;
    double t0 = now_s();
    while (fgets(line, sizeof line, m)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char name[4096], sha[65], orig[65], hex[65];
        unsigned long long size = 0;
        need(sscanf(line, "%4095[^\t]\t%llu\t%64[0-9a-f]\t%64[0-9a-f-]", name, &size, sha, orig) == 4 &&
             strlen(sha) == 64 && (strlen(orig) == 64 || !strcmp(orig, "-")), "overlay manifest line");
        need(romfs_path_valid_relative(name), "overlay path");
        uint64_t i = lower(name);
        int known = i < file_count && !strcmp(entry_name(entry(i)), name), add = !strcmp(orig, "-");
        if (!known && !add)
            BAD("RomFS overlay: %s/manifest.tsv names %s, which the RomFS lacks; a new file has \"-\" as its "
                "original's SHA-256", dir, name);
        if (known && add)
            BAD("RomFS overlay: %s/manifest.tsv adds %s, which the RomFS already has; give its original's SHA-256",
                dir, name);
        Entry e = {0};
        if (known) {
            e = entry(i);
            sha_range(image, e.offset, e.size, hex, 0);
            if (strcmp(hex, orig)) BAD("RomFS overlay: the original of %s has SHA-256 %s, %s/manifest.tsv says %s",
                                       name, hex, dir, orig);
        } else {
            i = ADDED;
        }
        char file[8200];
        need(snprintf(file, sizeof file, "%s/%s", dir, name) < (int)sizeof file, "overlay file path");
        PlatFile *f = open_read(file);
        if (!f) BAD("RomFS overlay: %s missing", file);
        Identity id = identity_of(f);
        if (id.size != size) {
            plat_file_close(f);
            BAD("RomFS overlay: %s has %llu bytes, its manifest says %llu", file, (unsigned long long)id.size, size);
        }
        sha_range(f, 0, size, hex, 0);
        plat_file_close(f);
        if (strcmp(hex, sha)) BAD("RomFS overlay: %s has SHA-256 %s, its manifest says %s", file, hex, sha);
        hashed += e.size + size;
        if (noverlay == overlay_cap) {
            overlay_cap = overlay_cap ? overlay_cap * 2 : 16;
            overlays = realloc(overlays, overlay_cap * sizeof *overlays);
            need(overlays != NULL, "overlay table");
        }
        char *copy = strdup(file), *rel = strdup(name);
        need(copy && rel, "overlay path copy");
        overlays[noverlay++] = (Overlay){i, size, copy, rel, id};
        if (noverlay - first <= 16)
            rt_log("RomFS overlay: %s (%llu bytes) %s", name, size, add ? "is added" : "replaces the original");
    }
    fclose(m);
    if (noverlay - first > 16) rt_log("RomFS overlay: %zu files from %s (%zu not listed)", noverlay - first, dir,
                                      noverlay - first - 16);
    if (noverlay > first) rt_log("RomFS overlay: %s checked, %zu files, %.1f MiB hashed in %.2f s", dir,
                                 noverlay - first, hashed / 1048576.0, now_s() - t0);
    return 1;
bad:
    fclose(m);
    for (size_t k = first; k < noverlay; k++) {
        free((void *)overlays[k].path);
        free((void *)overlays[k].name);
    }
    noverlay = first;
    return 0;
#undef BAD
}

static int overlay_order(const void *a, const void *b) {
    uint64_t x = ((const Overlay *)a)->index, y = ((const Overlay *)b)->index;
    return (x > y) - (x < y);
}

static int added_order(const void *a, const void *b) {
    return strcmp((*(Overlay *const *)a)->name, (*(Overlay *const *)b)->name);
}

// Number the added files in path order after the RomFS's own (file_count + k); two overlays adding one path stop.
static void added_init(void) {
    Overlay **list = NULL;
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].index == ADDED) {
            list = realloc(list, (nadded + 1) * sizeof *list);
            need(list != NULL, "added files");
            list[nadded++] = &overlays[k];
        }
    if (!nadded) return;
    qsort(list, nadded, sizeof *list, added_order);
    added = malloc(nadded * sizeof *added);
    need(added != NULL, "added files");
    for (size_t k = 0; k < nadded; k++) {
        if (k && !strcmp(list[k]->name, list[k - 1]->name))
            rt_fatal("RomFS overlay: %s and %s both add %s", list[k - 1]->path, list[k]->path, list[k]->name);
        list[k]->index = file_count + k;
        added[k] = list[k]->name;
    }
    free(list);
    rt_log("RomFS overlay: %zu files added to the RomFS", nadded);
}

// The HeapDef table a bigger game resolution needs (resolution.c): its texture heap and that heap's parent grow. The
// base is an overlay that replaces the table (a mod's heap sizes stay), else the RomFS original; the grown table is
// written to <profile>/resolution/ and served in the base's place.
#define HEAPDEF "System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs"
static void heapdef_overlay(void) {
    if (!res_heap_extra_kib()) return;
    uint64_t i = lower(HEAPDEF);
    if (i >= file_count || strcmp(entry_name(entry(i)), HEAPDEF)) {
        rt_log("RomFS: %s missing; the game keeps its own resolution", HEAPDEF);
        return;
    }
    Overlay *base = NULL;
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].index == i) base = &overlays[k];
    PlatFile *f = base ? open_read(base->path) : image;
    uint64_t off = base ? 0 : entry(i).offset, n = base ? base->size : entry(i).size;
    void *in = n && n < (16u << 20) && f ? malloc((size_t)n) : NULL;
    int ok = in && read_at(f, in, (uint32_t)n, off) == (int64_t)n;
    if (base && f) plat_file_close(f);
    void *out = NULL;
    size_t out_n = 0;
    ok = ok && res_heapdef_build(in, (size_t)n, &out, &out_n);
    free(in);
    if (!ok) return;
    char dir[2100], file[2200];
    need(snprintf(dir, sizeof dir, "%s/resolution", rt_config()->profile) < (int)sizeof dir, "resolution path");
    need(snprintf(file, sizeof file, "%s/Product.Nin_NX_NVN.HeapDef.byml.zs", dir) < (int)sizeof file, "resolution path");
    plat_file_mkdir_p(dir);
    ok = plat_file_write(file, out, out_n);
    free(out);
    PlatFile *r = ok ? open_read(file) : NULL;
    if (!r) {
        rt_log("RomFS: cannot write %s; the game keeps its own resolution", file);
        return;
    }
    Identity id = identity_of(r);
    plat_file_close(r);
    char *copy = strdup(file);
    need(copy != NULL, "overlay path copy");
    if (base) {
        free(base->path);
        base->path = copy;
        base->size = out_n;
        base->id = id;
    } else {
        if (noverlay == overlay_cap) {
            overlay_cap = overlay_cap ? overlay_cap * 2 : 16;
            overlays = realloc(overlays, overlay_cap * sizeof *overlays);
            need(overlays != NULL, "overlay table");
        }
        char *rel = strdup(HEAPDEF);
        need(rel != NULL, "overlay path copy");
        overlays[noverlay++] = (Overlay){i, out_n, copy, rel, id};
    }
    rt_log("RomFS overlay: %s (%zu bytes, grown heaps) replaces %s", file, out_n, base ? "the mod's table" : "the original");
    res_heapdef_served();
}

static int xbox_prompts_ready;    // romfs-patches-xbox/manifest.tsv was next to romfs-index.bin at start
static int xbox_prompts_active;   // and overlay_init loaded it

int romfs_xbox_prompts_ready(void) { return xbox_prompts_ready; }
int romfs_xbox_prompts_active(void) { return xbox_prompts_active; }

static void overlay_init(void) {
    // TOTK_ROMFS_PATCHES unset: romfs-patches next to romfs-index.bin if it has a manifest (tools/make_romfs_patches.py).
    // A game resolution that is not 16:9 takes romfs-patches-<w>x<h> instead when it is there: the same overlay with
    // the UI laid out for that shape (make_romfs_patches.py --aspect), when the game version has the camera aspect patch
    // the layout goes with (res_wants_wide_overlay).
    // With pad_layout = xbox_prompts, romfs-patches-xbox in its place: the same patches with the A/B and X/Y prompts
    // swapped (make_romfs_patches.py --xbox-prompts). The game reads the archives once at boot, so the prompts stay
    // until restart even though the layout itself changes live. Each folder replaces romfs-patches as a whole and the
    // setup builds no wide folder with Xbox prompts, so a wide game resolution keeps the Switch prompts.
    char def[2100], xbox[2100];
    const char *patches = cfg_get("TOTK_ROMFS_PATCHES");
    int wide = 0;
    unsigned out[2];
    res_wanted(out);
    if (!patches && res_wants_wide_overlay(out)) {
        if (snprintf(def, sizeof def, "%s/romfs-patches-%ux%u/manifest.tsv", index_dir, out[0], out[1]) < (int)sizeof def &&
            plat_file_exists(def)) {
            def[strlen(def) - strlen("/manifest.tsv")] = 0;
            patches = def, wide = 1;
        } else {
            rt_log("RomFS overlay: no romfs-patches-%ux%u for this game resolution, the UI keeps its 16:9 layout "
                   "(tools/make_romfs_patches.py --aspect %ux%u)", out[0], out[1], out[0], out[1]);
        }
    }
    xbox_prompts_ready =
        snprintf(xbox, sizeof xbox, "%s/romfs-patches-xbox/manifest.tsv", index_dir) < (int)sizeof xbox &&
        plat_file_exists(xbox);
    int want_xbox = !strcasecmp(cfg_value("TOTK_PAD_LAYOUT"), "xbox_prompts");
    if (!patches && want_xbox && xbox_prompts_ready) {
        xbox[strlen(xbox) - strlen("/manifest.tsv")] = 0;
        xbox_prompts_active = overlay_load(xbox, 1);
        if (xbox_prompts_active) rt_log("RomFS overlay: Xbox button prompts (%s)", xbox);
        else rt_log("RomFS overlay: %s failed its check (run the setup again); romfs-patches loads instead", xbox);
    } else if (want_xbox) {
        rt_log("RomFS overlay: pad_layout = xbox_prompts, but %s; Switch prompts stay",
               wide      ? "the game resolution takes the wide UI layout"
               : patches ? "TOTK_ROMFS_PATCHES is set"
                         : "romfs-patches-xbox has no manifest.tsv (run the setup again)");
    }
    if (!patches && !xbox_prompts_active && snprintf(def, sizeof def, "%s/romfs-patches/manifest.tsv", index_dir) < (int)sizeof def &&
        plat_file_exists(def)) {
        def[strlen(def) - strlen("/manifest.tsv")] = 0;
        patches = def;
    }
    // TOTK_ROMFS_MODS unset: romfs-mods next to romfs-index.bin if it has a manifest (tools/mod_overlay.py builds it
    // from a mod's romfs folder, e.g. Pokemon Compass with its own arc/data.trpfd and loose files); "0" = none.
    // A mod pack (TOTK_MOD_PACK=<name>, pokinative.exe --mod <name>) brings its own overlay in mods/<name>/romfs instead.
    char mods_def[2100];
    const char *mods = cfg_get("TOTK_ROMFS_MODS");
    const char *pack = rt_mod_pack();
    if (pack) {
        if (snprintf(pack_dir, sizeof pack_dir, "%s/mods/%s", index_dir, pack) >= (int)sizeof pack_dir)
            rt_fatal("mod pack %s: path too long", pack);
        if (!plat_dir_exists(pack_dir))
            rt_fatal("mod pack %s: no folder %s", pack, pack_dir);
        rt_log("mod pack %s: %s (own saves in save-%s)", pack, pack_dir, pack);
        // patch-sets.txt: one code patch set per line (tools/fps_patches.py) that the pack needs, turned on here,
        // before the game's code first runs a site (fs_init comes before the game's own start-up)
        char sets_path[2200];
        uint64_t sn = 0;
        char *sets = snprintf(sets_path, sizeof sets_path, "%s/patch-sets.txt", pack_dir) < (int)sizeof sets_path
                         ? (char *)plat_file_read(sets_path, &sn) : NULL;
        for (char *p = sets, *end = sets ? sets + sn : NULL; p && p < end;) {
            char *nl = memchr(p, '\n', (size_t)(end - p));
            char *e = nl ? nl : end;
            char name[64];
            size_t k = (size_t)(e - p);
            while (k && (p[k - 1] == '\r' || p[k - 1] == ' ')) k--;
            if (k && k < sizeof name && *p != '#') {
                memcpy(name, p, k), name[k] = 0;
                int set = rt_patch_set(name);
                if (set < 0) rt_log("mod pack %s: code patch set %s is not in this build (re-lift with tools/fps_patches.py)", pack, name);
                else {
                    rt_patch_enable(set);
                    rt_log("mod pack %s: code patch set %s on", pack, name);
                }
            }
            p = e + 1;
        }
        free(sets);
        if (!mods) {
            if (snprintf(mods_def, sizeof mods_def, "%s/romfs/manifest.tsv", pack_dir) >= (int)sizeof mods_def ||
                !plat_file_exists(mods_def))
                rt_fatal("mod pack %s: no %s/romfs/manifest.tsv (tools/mod_overlay.py makes it)", pack, pack_dir);
            mods_def[strlen(mods_def) - strlen("/manifest.tsv")] = 0;
            mods = mods_def;
        }
    }
    if (!mods && !pack && snprintf(mods_def, sizeof mods_def, "%s/romfs-mods/manifest.tsv", index_dir) < (int)sizeof mods_def &&
        plat_file_exists(mods_def)) {
        mods_def[strlen(mods_def) - strlen("/manifest.tsv")] = 0;
        mods = mods_def;
        rt_log("RomFS overlay: mods from %s", mods);
    }
    int promote = cfg_bool("TOTK_FIELD_PROMOTION");
    sv_field_init(promote);
    if (promote || shader_census_wanted())
        sv_bounds_init(index_dir, ROMFS_IMAGE_SHA256, shader_census_wanted(), mods && *mods && strcmp(mods, "0"));
    const char *dirs[2] = {patches, mods};
    for (int i = 0; i < 2; i++)
        if (dirs[i] && *dirs[i] && strcmp(dirs[i], "0")) overlay_load(dirs[i], 0);
    heapdef_overlay();
    added_init();
    if (noverlay) qsort(overlays, noverlay, sizeof *overlays, overlay_order);
    for (size_t k = 1; k < noverlay; k++)
        if (overlays[k].index == overlays[k - 1].index)
            rt_fatal("RomFS overlay: %s and %s replace the same file %s", overlays[k - 1].path, overlays[k].path,
                     overlays[k].name);
}

// ---- start
// romfs-index.bin next to pokinative.exe, or TOTK_ROMFS_INDEX.
static void index_path(char *out, size_t cap) {
    const char *e = cfg_get("TOTK_ROMFS_INDEX");
    if (e && *e) {
        need(snprintf(out, cap, "%s", e) < (int)cap, "index path");
        return;
    }
    need(plat_exe_path(out, cap), "executable path");
    char *sep = plat_last_sep(out);
    size_t k = sep ? (size_t)(sep - out) + 1 : 0;
    need(k + 16 < cap, "executable path");
    strcpy(out + k, "romfs-index.bin");
}

static void load_index(void) {
    char path[2100];
    index_path(path, sizeof path);
    snprintf(index_dir, sizeof index_dir, "%s", path);
    char *sep = plat_last_sep(index_dir);
    if (sep) *sep = 0;
    else strcpy(index_dir, ".");
    uint64_t sz = 0;
    index_bytes = plat_file_read(path, &sz);
    if (!index_bytes) rt_fatal("RomFS index %s missing (tools/build_game.py writes it next to pokinative.exe)", path);
    need(sz >= 24 && sz < (128 << 20), "index size");
    index_size = (size_t)sz;
    uint8_t d[32];
    char hex[65];
    rt_sha256(index_bytes, index_size, d);
    hex32(d, hex);
    if (strcmp(hex, ROMFS_INDEX_SHA256))
        rt_fatal("RomFS index %s has SHA-256 %s, this build expects %s (rebuild with tools/build_game.py)", path, hex,
                 ROMFS_INDEX_SHA256);
    need(!memcmp(index_bytes, "TOTKRFS1", 8), "index format");
    memcpy(&file_count, index_bytes + 8, 8);
    memcpy(&strings_offset, index_bytes + 16, 8);
    need(file_count == ROMFS_FILE_COUNT && file_count < 1000000 && strings_offset == 24 + file_count * 24 &&
         strings_offset < index_size, "index layout");
    const char *previous = NULL;
    for (uint64_t i = 0; i < file_count; i++) {
        Entry e = entry(i);
        need(e.offset <= ROMFS_IMAGE_SIZE && e.size <= ROMFS_IMAGE_SIZE - e.offset, "file bounds");
        need(e.name < index_size - strings_offset && e.len > 1 && e.len <= index_size - strings_offset - e.name,
             "name bounds");
        const char *name = entry_name(e);
        need(name[e.len - 1] == 0 && strlen(name) == e.len - 1 && (!previous || strcmp(previous, name) < 0),
             "sorted paths");
        previous = name;
    }
    rt_log("RomFS index %s: SHA-256 ok, %llu files, %zu bytes", path, (unsigned long long)file_count, index_size);
}

static void init_once(void *param) {
    (void)param;
#ifdef ROMFS_MISSING
    rt_fatal("this build has no RomFS: tools/build_game.py found no index.json in its --romfs directory");
#else
    double t0 = now_s();
    load_index();
    const char *dir = rt_config()->romfs;
    need(snprintf(image_file, sizeof image_file, "%s/romfs.bin", dir) < (int)sizeof image_file, "image path");
    image = open_read(image_file);
    if (!image) rt_fatal("RomFS image %s missing; put romfs.bin into the romfs folder next to pokinative or set TOTK_ROMFS",
                         image_file);
    PlatFileId sz;
    need(plat_file_id(image, &sz), "image size");
    if (sz.size != ROMFS_IMAGE_SIZE)
        rt_fatal("RomFS image %s has %llu bytes, the index was built for %llu", image_file,
                 (unsigned long long)sz.size, (unsigned long long)ROMFS_IMAGE_SIZE);
    rt_log("RomFS image %s: size ok (%llu bytes)", image_file, (unsigned long long)ROMFS_IMAGE_SIZE);
    verify_image(index_dir);
    const char *mm = cfg_get("TOTK_ROMFS_MMAP");
    if (mm && strcmp(mm, "0")) {
        const void *v = plat_file_map(image);
        if (v) {
            image_map = v;
            rt_log("RomFS: mapped read path enabled");
        } else {
            rt_log("RomFS: mapping failed; using positional reads");
        }
    }
    overlay_init();
    data_patch_init();   // data_patch.c: view/spawn distance fields (TOTK_VIEW_DIST, TOTK_SPAWN_DIST)
    warmup_begin();
    rt_log("RomFS ready: %llu files, %zu overlays, %zu added, %.2f s", (unsigned long long)file_count, noverlay,
           nadded, now_s() - t0);
#endif
    return;
}

void fs_init(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, init_once, NULL);
}

// ---- the RomFS interface (fs.h)
void fs_trace(const char *what, const char *path) {
    static double t0;
    if (!(rt_trace & RT_TRACE_FS)) return;
    if (!t0) t0 = now_s();
    rt_log("fs %8.3f %s %s", now_s() - t0, what, path ? path : "(null)");
}

uint64_t romfs_file_count(void) { return file_count; }

const char *romfs_entry(uint64_t i, uint64_t *offset, uint64_t *size) {
    if (i >= file_count) return NULL;
    Entry e = entry(i);
    if (offset) *offset = e.offset;
    if (size) *size = e.size;
    return entry_name(e);
}

// TOTK_MOD_PACK: a folder name (letters, digits, '-', '_'); empty, "0" or "off" = none. Another name stops the start.
const char *rt_mod_pack(void) {
    const char *p = cfg_get("TOTK_MOD_PACK");
    if (!p || !*p || !strcmp(p, "0") || !strcmp(p, "off")) return NULL;
    size_t n = strlen(p);
    for (size_t i = 0; i < n; i++)
        if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9') ||
              p[i] == '-' || p[i] == '_'))
            rt_fatal("TOTK_MOD_PACK '%s': use a folder name (letters, digits, - and _)", p);
    if (n > 64) rt_fatal("TOTK_MOD_PACK '%s': name too long", p);
    return p;
}

const char *romfs_mod_pack_dir(void) { return *pack_dir ? pack_dir : NULL; }

const char *romfs_image_path(void) { return image_file; }

size_t romfs_overlay_count(void) { return noverlay; }

const char *romfs_overlay(size_t k, const char **file, uint64_t *size, int *is_added) {
    if (k >= noverlay) return NULL;
    *file = overlays[k].path;
    *size = overlays[k].size;
    *is_added = overlays[k].index >= file_count;
    return overlays[k].name;
}

int romfs_owns(const char *path) {
    size_t n = strlen(mount_name);
    return n && path && !strncmp(path, mount_name, n) && path[n] == ':';
}

int romfs_handle(uint64_t h) { return h > ROMFS_HANDLE_BASE && h < ROMFS_HANDLE_BASE + NH; }

uint32_t romfs_mount(const char *name) {
    fs_init();
    if (!name || !romfs_path_valid_relative(name) || strlen(name) >= sizeof mount_name || strchr(name, '/') ||
        strchr(name, ':'))
        return FS_R_INVALID;
    plat_mutex_lock(&lock);
    if (*mount_name && strcmp(name, mount_name)) rt_fatal("second RomFS mount %s (%s is mounted)", name, mount_name);
    strcpy(mount_name, name);
    plat_mutex_unlock(&lock);
    rt_log("fs mount %s: -> RomFS", name);
    return 0;
}

uint32_t romfs_open(uint64_t *out, const char *path, int mode) {
    fs_trace("rom", path);
    if (!out || mode != FS_OPEN_READ) return FS_R_UNSUPPORTED_OPEN;
    const char *p = romfs_path_relative(mount_name, path);
    if (!p) { fs_trace("rom MISSING (outside the mount)", path); return FS_R_PATH_NOT_FOUND; }
    uint64_t i = file_index(p);
    if (i == UINT64_MAX) { fs_trace("rom MISSING", path); return FS_R_PATH_NOT_FOUND; }
    uint32_t ov = overlay_slot(i);
    PlatFile *f = NULL;
    if (ov) {
        const Overlay *o = &overlays[ov - 1];
        f = open_read(o->path);
        Identity id;
        if (f) id = identity_of(f);
        if (!f || memcmp(&id, &o->id, sizeof id))
            rt_fatal("RomFS overlay %s is missing or changed since the start check (restart the game)", o->path);
        // The first open of each overlay file goes to the log (the first 48, then every 100th), so a run shows
        // which files of a mod the game actually reads.
        static unsigned nopened;
        plat_mutex_lock(&lock);
        int first = !overlays[ov - 1].opened;
        overlays[ov - 1].opened = 1;
        unsigned k = first ? ++nopened : 0;
        plat_mutex_unlock(&lock);
        if (k && (k <= 48 || k % 100 == 0)) rt_log("RomFS overlay: the game opened %s (%u overlay files so far)", o->name, k);
    }
    plat_mutex_lock(&lock);
    for (unsigned j = 1; j < NH; j++)
        if (!handles[j]) {
            handles[j] = i + 1;
            handle_ovl[j] = ov;
            handle_file[j] = f;
            *out = ROMFS_HANDLE_BASE + j;
            plat_mutex_unlock(&lock);
            return 0;
        }
    plat_mutex_unlock(&lock);
    rt_fatal("RomFS file handle table full (%d)", NH);
}

// The handle's index row (an added file's is empty: its bytes are all in its overlay), and where its bytes come from:
// the overlay file, or the original's range of the image.
static int handle_source(uint64_t h, PlatFile **f, uint64_t *base, uint64_t *size, const char **overlay_name) {
    if (!romfs_handle(h)) return 0;
    uint64_t j = h - ROMFS_HANDLE_BASE;
    plat_mutex_lock_shared(&lock);
    uint64_t i = handles[j];
    uint32_t ov = handle_ovl[j];
    PlatFile *of = handle_file[j];
    plat_mutex_unlock_shared(&lock);
    if (!i) return 0;
    if (ov) {
        *f = of;
        *base = 0;
        *size = overlays[ov - 1].size;
        if (overlay_name) *overlay_name = overlays[ov - 1].name;
    } else {
        Entry e = entry(i - 1);
        *f = image;
        *base = e.offset;
        *size = e.size;
        if (overlay_name) *overlay_name = NULL;
    }
    return 1;
}

uint32_t romfs_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) {
    PlatFile *f;
    const char *overlay_name = NULL;
    uint64_t base, fsize;
    if (!out || offset < 0 || !handle_source(h, &f, &base, &fsize, &overlay_name)) return FS_R_INVALID;
    if ((uint64_t)offset > fsize || (!buffer && size)) return FS_R_INVALID;
    uint64_t n = size < fsize - (uint64_t)offset ? size : fsize - (uint64_t)offset, done = 0;
    if (f == image && image_map) {
        memcpy(buffer, image_map + base + (uint64_t)offset, (size_t)n);
        done = n;
    }
    while (done < n) {
        uint32_t chunk = n - done > READ_CHUNK ? READ_CHUNK : (uint32_t)(n - done);
        int64_t r = read_at(f, (uint8_t *)buffer + done, chunk, base + (uint64_t)offset + done);
        if (r <= 0) rt_fatal("RomFS read failure at %#llx", (unsigned long long)(base + offset + done));
        done += (uint64_t)r;
    }
    if (f == image) warmup_note(base + (uint64_t)offset, done);
    if (f == image) data_patch_read(base + (uint64_t)offset, buffer, done);
    else if (done && overlay_name && script_path(overlay_name) && data_patch_script_step_enabled()) {
        uint8_t prefix[SCRIPT_EDGE], suffix[SCRIPT_EDGE];
        uint64_t file_off = (uint64_t)offset;
        uint8_t prefix_n = file_off < SCRIPT_EDGE ? (uint8_t)file_off : SCRIPT_EDGE;
        uint64_t after = file_off + done;
        uint64_t remain = fsize - after;
        uint8_t suffix_n = remain < SCRIPT_EDGE ? (uint8_t)remain : SCRIPT_EDGE;
        if (prefix_n) read_edge(f, prefix, prefix_n, file_off - prefix_n);
        if (suffix_n) read_edge(f, suffix, suffix_n, after);
        data_patch_overlay_read(buffer, done, prefix, prefix_n, suffix, suffix_n);
    } else if (done && overlay_name && !offset && done == fsize) {
        data_patch_overlay_file(overlay_name, buffer, done);   // a mod pack's UI archive read whole (pad prompts)
    }
    *out = done;
    return 0;
}

uint32_t romfs_size(int64_t *out, uint64_t h) {
    PlatFile *f;
    uint64_t base, size;
    if (!out || !handle_source(h, &f, &base, &size, NULL)) return FS_R_INVALID;
    *out = (int64_t)size;
    return 0;
}

void romfs_close(uint64_t h) {
    PlatFile *f;
    uint64_t base, size;
    if (!handle_source(h, &f, &base, &size, NULL))
        rt_fatal("RomFS: close of invalid file handle %#llx", (unsigned long long)h);
    uint64_t j = h - ROMFS_HANDLE_BASE;
    plat_mutex_lock(&lock);
    PlatFile *of = handle_ovl[j] ? handle_file[j] : NULL;
    handles[j] = 0;
    handle_ovl[j] = 0;
    handle_file[j] = NULL;
    plat_mutex_unlock(&lock);
    if (of) plat_file_close(of);
}

uint32_t romfs_entry_type(int *out, const char *path) {
    if (!out) return FS_R_INVALID;
    const char *p = romfs_path_relative(mount_name, path);
    if (!p) return FS_R_PATH_NOT_FOUND;
    if (file_index(p) != UINT64_MAX) {
        *out = FS_ENTRY_FILE;
        return 0;
    }
    // PokiNative: a folder may be asked for with a trailing '/' (Violet's Wwise setup asks for "audio/wwise/bin/Switch/");
    // the separators are dropped before one is appended, and the RomFS root itself is a folder.
    char dir[4096];
    size_t n = strlen(p);
    while (n && p[n - 1] == '/') n--;
    if (!n) {
        *out = FS_ENTRY_DIRECTORY;
        return 0;
    }
    if (n + 2 > sizeof dir) return FS_R_INVALID;
    memcpy(dir, p, n);
    dir[n] = '/';
    dir[n + 1] = 0;
    if (folder_exists(dir)) {
        *out = FS_ENTRY_DIRECTORY;
        return 0;
    }
    return FS_R_PATH_NOT_FOUND;
}

// ---- overrides
// nn::Result nn::fs::MountRom(const char *name, void *cache, size_t cache_size)
static void ov_mount_rom(Cpu *c) { ret_x(c, romfs_mount(arg_p(c, 0))); }
// nn::Result nn::fs::QueryMountRomCacheSize(size_t *out): no cache needed, the host reads the image directly
static void ov_query_cache(Cpu *c) {
    uint64_t *out = arg_p(c, 0);
    if (out) *out = 0;
    ret_x(c, out ? 0 : FS_R_INVALID);
}
// void nn::fs::InitializeForApplication(): SDK-internal; opens the index instead of the fs service session
static void ov_initialize(Cpu *c) {
    (void)c;
    fs_init();
}

HOST_OVERRIDE("_ZN2nn2fs8MountRomEPKcPvm", ov_mount_rom);
// PokiNative: the one-argument overload of SDK 13 (Scarlet/Violet), which keeps its cache itself
HOST_OVERRIDE("_ZN2nn2fs8MountRomEPKc", ov_mount_rom);
HOST_OVERRIDE("_ZN2nn2fs22QueryMountRomCacheSizeEPm", ov_query_cache);
HOST_OVERRIDE("_ZN2nn2fs24InitializeForApplicationEv", ov_initialize);
