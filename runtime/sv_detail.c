// Violet 4.0.0: keep the detailed people and Pokemon meshes farther from the camera.
// Based on PokeV-Recomp PR #16 (MIT, bf92855) and PR #15 (MIT, a00907a).
// Model LOD thresholds and the number of simultaneously modeled town people are separate.
// No guest-visible memory capacity or GPU pool size is changed.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

#define LOD_GLOBAL 0x46d4e00ull
#define LOD_MGR_VTABLE 0x44a00b8ull
#define NPC_MGR_GLOBAL 0x473af30ull
#define NPC_MGR_VTABLE 0x4468fd8ull
#define GLOBAL_HEAP 0x4763918ull
#define GLOBAL_HEAP_VTABLE 0x44a6500ull

typedef struct {
    const char *name;
    const char *label;
    float baseline[3];  // Violet's unmodded full / middle / far thresholds
    uint64_t node;
    float original[3], written[3];
    int logged;
} Detail;

static Detail people = {.name = "chara_model", .label = "people", .baseline = {8, 15, 30}, .logged = -1};
static Detail pokemon = {.name = "pokemon", .label = "Pokemon", .baseline = {10, 20, 30}, .logged = -1};

// Check the guest map before following a pointer from the model manager. A stale node from
// a field reload must never become a host access violation.
static int accessible(uint64_t addr, uint64_t size, int write) {
    RtMemoryInfo info;
    if (!addr || addr >= RT_ADDRESS_LIMIT || size > RT_ADDRESS_LIMIT - addr || mem_query(addr, &info)) return 0;
    return addr >= info.base && size <= info.size && addr - info.base <= info.size - size &&
           (info.perm & (write ? 3u : 1u)) == (write ? 3u : 1u);
}

static uint64_t read_ptr(uint64_t addr) {
    uint64_t value = 0;
    if (accessible(addr, sizeof value, 0)) memcpy(&value, (const void *)(uintptr_t)addr, sizeof value);
    return value;
}

static int promote;
void sv_field_init(int enabled) { promote = enabled; }

// A scene's components usually share a readable mapping. Reuse its bounds
// within one sensor call only; QueryMemory may scan a long run of pages.
static int field_readable(RtMemoryInfo *region, uint64_t p, uint64_t n) {
    if (!p || p >= RT_ADDRESS_LIMIT || n > RT_ADDRESS_LIMIT - p) return 0;
    if (n > region->size || p < region->base || p - region->base > region->size - n) {
        if ((n <= 4096 ? mem_query_local(p, region) : mem_query(p, region))) return 0;
    }
    return (region->perm & 1) && p >= region->base && n <= region->size && p - region->base <= region->size - n;
}

// ModelComponent FlatBuffer field 0 remains valid after resource release.
static uint64_t model_hash(RtMemoryInfo *region, uint64_t table) {
    if (!field_readable(region, table, 4)) return 0;
    uint64_t vt = table - (int32_t)LD32(table);
    if (!field_readable(region, vt, 6) || LD16(vt) < 6) return 0;
    unsigned slot = LD16(vt + 4);
    if (!slot || !field_readable(region, table + slot, 4)) return 0;
    uint64_t path = table + slot + LD32(table + slot);
    if (!field_readable(region, path, 4)) return 0;
    unsigned len = LD32(path);
    if (len < 20 || len > 512 || !field_readable(region, path + 4, len)) return 0;
    const uint8_t *s = (const uint8_t *)(uintptr_t)(path + 4);
    if (memcmp(s, "field_graphic/", 14) || memcmp(s + len - 6, ".trmdl", 6)) return 0;
    // The archive uses a nonstandard FNV seed (tools/trpfs.py).
    uint64_t h = 0xcbf29ce484222645ull;
    for (unsigned i = 0; i < len; i++) h = (h ^ s[i]) * 0x100000001b3ull;
    return h;
}

static float minimum_entry(float radius) {
    if (radius < 2) return 110;
    if (radius < 5) return 165;
    if (radius < 15) return 275;
    if (radius < 50) return 550;
    if (radius < 150) return 1100;
    return 1760;
}

// Keep the original inner-only compensation when promotion is off or inapplicable.
static float field_shift(RtMemoryInfo *region, uint64_t component, uint64_t scene, float *outer) {
    *outer = 0;
    // The verified caller supplies a live component and scene. Reject unrelated
    // component types before querying any additional guest memory.
    if (LD64(component) != 0x70044a1f38ull || (!promote && !LD32(component + 0x28))) return 0;
    if (!field_readable(region, component, 0x310) || !field_readable(region, scene, 0x7b4) ||
        LD64(scene) != 0x70044a4b90ull || LD8(scene + 0x750)) return 0;

    uint64_t profile = LD64(component + 0x30);
    float distances[4];
    if (!field_readable(region, profile, sizeof distances)) return 0;
    memcpy(distances, (const void *)(uintptr_t)profile, sizeof distances);
    float enter = distances[0];
    if (!(enter == 110 || enter == 550 || enter == 1760 || enter == 3025) ||
        distances[1] != enter + 55 || distances[2] != enter + 110 || distances[3] != enter + 165) return 0;

    // Single field props only. Instance-list roots have separate group bounds.
    uint64_t name = LD64(component + 0x10), root = LD64(scene + 0x370);
    if (!field_readable(region, name, 11) || memcmp((const void *)(uintptr_t)name, "objects_un_", 11) ||
        !field_readable(region, root, 4) || !memcmp((const void *)(uintptr_t)root, "ins_", 4)) return 0;
    int eligible = promote && enter == 110;
    uint64_t model = LD64(component + 0x308);
    float scale[3], radius = 0, offset;
    if (LD32(component + 0x28) && model) {
        if (!field_readable(region, model, 0x310) || LD64(model) != 0x70044d1c88ull) return 0;
        memcpy(&radius, (const void *)(uintptr_t)(model + 0x30c), sizeof radius);
        if (!(radius > 0) || !isfinite(radius)) return 0;
    }
    if (eligible) {
        uint64_t hash = model_hash(region, LD64(component + 0xd0));
        if (hash) radius = sv_bound(hash, radius);
    }
    memcpy(scale, (const void *)(uintptr_t)(scene + 0xc0), sizeof scale);
    memcpy(&offset, (const void *)(uintptr_t)(scene + 0x7b0), sizeof offset);
    if (!(radius > 0 && offset >= 0) || !isfinite(offset)) return 0;
    float largest = 0;
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(scale[i])) return 0;
        if (fabsf(scale[i]) > largest) largest = fabsf(scale[i]);
    }
    float world = radius * largest;
    if (!isfinite(world)) return 0;
    float extra = world > offset ? world - offset : 0;
    if (eligible && world >= 2 && world < 10000) {
        *outer = minimum_entry(world) - enter + extra;
        return *outer;
    }
    return extra > 0 && enter + extra < distances[2] && distances[1] + extra < distances[3] ? extra : 0;
}

// Promotion counters for the periodic "field promotion:" line (trace=perf). Sensor calls may come from several
// guest threads, so they are atomics; the clock reads only run while perf tracing is on.
static uint64_t st_calls, st_promoted, st_extra, st_ns, st_wake_calls, st_wakes, st_wake_ns, st_max_ns;

float sv_field_extra(uint64_t component, uint64_t scene, uint64_t caller, float *outer) {
    *outer = 0;
    if (caller != 0x7000c3e588ull || !component || !scene) return 0;
    RtMemoryInfo region = {0};
    if (!(rt_trace & RT_TRACE_PERF)) return field_shift(&region, component, scene, outer);
    uint64_t t0 = kern_now_ns();
    float extra = field_shift(&region, component, scene, outer);
    uint64_t dt = kern_now_ns() - t0;
    __atomic_fetch_add(&st_calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&st_ns, dt, __ATOMIC_RELAXED);
    if (*outer > 0) __atomic_fetch_add(&st_promoted, 1, __ATOMIC_RELAXED);
    else if (extra > 0) __atomic_fetch_add(&st_extra, 1, __ATOMIC_RELAXED);
    uint64_t m = __atomic_load_n(&st_max_ns, __ATOMIC_RELAXED);
    if (dt > m) __atomic_store_n(&st_max_ns, dt, __ATOMIC_RELAXED);
    return extra;
}

// Only called when the original scene gate would skip an entirely dormant scene.
// Let the game dispatch normally; sibling sensors still see their original distance.
static int field_wake(uint64_t scene, float distance);

int sv_field_wake(uint64_t scene, float distance) {
    if (!(rt_trace & RT_TRACE_PERF)) return field_wake(scene, distance);
    uint64_t t0 = kern_now_ns();
    int r = field_wake(scene, distance);
    __atomic_fetch_add(&st_wake_ns, kern_now_ns() - t0, __ATOMIC_RELAXED);
    __atomic_fetch_add(&st_wake_calls, 1, __ATOMIC_RELAXED);
    if (r) __atomic_fetch_add(&st_wakes, 1, __ATOMIC_RELAXED);
    return r;
}

static int field_wake(uint64_t scene, float distance) {
    RtMemoryInfo region = {0};
    if (!promote || !field_readable(&region, scene, 0x7b4) || LD64(scene) != 0x70044a4b90ull ||
        LD8(scene + 0x750)) return 0;
    uint64_t lo = LD64(scene + 0x638), hi = LD64(scene + 0x640);
    if (hi <= lo || hi - lo > 32768 || (hi - lo) % 32 || !field_readable(&region, lo, hi - lo)) return 0;
    for (uint64_t p = lo; p < hi; p += 32) {
        uint64_t component = LD64(p);
        if (!field_readable(&region, component, 0x50) || LD64(component + 0x48) != 0x7002a61328ull) continue;
        float outer;
        field_shift(&region, component, scene, &outer);
        if (outer > 0 && distance < 275 + outer) return 1;
    }
    return 0;
}

static int level(const char *key, int maximum) {
    int value = cfg_int(key);
    if (value < 2 || (value & 1)) return 1;
    return value < maximum ? value : maximum;
}

static void log_heap_sample(uint64_t frame, uint32_t limit, uint64_t used, uint64_t total, uint64_t slots) {
    if (rt_trace & RT_TRACE_PERF) {
        uint64_t resident, private_bytes, vram_used, vram_budget;
        int exact;
        char working[32], private_mem[32], vram[128];
        plat_process_memory(&resident, &private_bytes);
        if (resident) snprintf(working, sizeof working, "%.0f MiB", resident / 1048576.0);
        else snprintf(working, sizeof working, "unavailable");
        if (private_bytes) snprintf(private_mem, sizeof private_mem, "%.0f MiB", private_bytes / 1048576.0);
        else snprintf(private_mem, sizeof private_mem, "unavailable");
        if (vk_mem_vram(&vram_used, &vram_budget, &exact))
            snprintf(vram, sizeof vram, "%.0f / %.0f MiB (%s)", vram_used / 1048576.0, vram_budget / 1048576.0,
                     exact ? "driver estimate and budget" : "VMA blocks and heap size");
        else snprintf(vram, sizeof vram, "unavailable");
        rt_log("people shown: frame %llu; limit %u; GlobalHeap used %.0f / %.0f MiB; quality slots %llu%s; "
               "process working set %s; %s %s; device-local VRAM %s",
               (unsigned long long)frame, limit, used / 1048576.0, total / 1048576.0, (unsigned long long)slots,
               used > total ? " (over total; no capacity change)" : "", working,
#ifdef _WIN32
               "private commit",
#else
               "resident anonymous",
#endif
               private_mem, vram);
    } else {
        rt_log("people shown: limit %u; GlobalHeap used %.0f / %.0f MiB; quality slots %llu%s",
               limit, used / 1048576.0, total / 1048576.0, (unsigned long long)slots,
               used > total ? " (over total; no capacity change)" : "");
    }
}

// The game's GlobalHeap can underflow its unsigned used counter when it subtracts the
// free sizes of two allocators. Only this wrapped-negative case is corrected; a real
// used value above total is left alone. The last valid quality-slot count is restored.
static void fix_heap_counter(const RtLoaded *main, uint64_t manager, uint32_t limit, uint64_t *good_slots, uint64_t frame) {
    uint64_t heap = main->base + GLOBAL_HEAP;
    uint64_t slots_at = manager + 0xc58;
    if (GLOBAL_HEAP + 0x40 > main->size || read_ptr(heap) != main->base + GLOBAL_HEAP_VTABLE ||
        !accessible(heap + 0x28, 0x18, 1) || !accessible(slots_at, 8, 1)) return;
    uint64_t total = read_ptr(heap + 0x28), used = read_ptr(heap + 0x38), slots = read_ptr(slots_at);
    if (total < (128ull << 20) || total > (8ull << 30) || slots > 1024) return;
    if (used <= total) {
        if (slots) *good_slots = slots;
    } else if (used >= (1ull << 63)) {
        uint64_t zero = 0;
        mem_thaw(heap + 0x38, sizeof zero);
        memcpy((void *)(uintptr_t)(heap + 0x38), &zero, sizeof zero);
        uint64_t restored = *good_slots > slots ? *good_slots : slots;
        if (restored != slots) {
            mem_thaw(slots_at, sizeof restored);
            memcpy((void *)(uintptr_t)slots_at, &restored, sizeof restored);
        }
        static unsigned logged;
        if (logged++ < 8)
            rt_log("people shown: corrected wrapped GlobalHeap used counter; quality slots %llu -> %llu",
                   (unsigned long long)slots, (unsigned long long)restored);
        used = 0, slots = restored;
    }
    static uint64_t samples;
    // trace=perf: every 2 s (120 presents) so heap fill lines up with the frame-time lines; otherwise every 10 s.
    uint64_t every = (rt_trace & RT_TRACE_PERF) ? 120 : 600;
    if ((limit > 12 || (rt_trace & RT_TRACE_PERF)) && ++samples % every == 0)
        log_heap_sample(frame, limit, used, total, slots);
}

static void update_people_shown(const RtLoaded *main, uint64_t frame) {
    static int wanted;
    static uint64_t manager, good_slots;
    static uint32_t original, written;
    static int logged = -1;
    if (!wanted) {
        wanted = cfg_int("TOTK_PEOPLE_SHOWN");
        if (wanted < 12 || wanted % 12) wanted = 12;
        if (wanted > 48) wanted = 48;
    }
    if (NPC_MGR_GLOBAL + 8 > main->size || NPC_MGR_VTABLE >= main->size) return;
    uint64_t current_manager = read_ptr(main->base + NPC_MGR_GLOBAL);
    if (!current_manager || read_ptr(current_manager) != main->base + NPC_MGR_VTABLE ||
        !accessible(current_manager + 0xe8, 4, 1) || !accessible(current_manager + 0xc58, 8, 1)) {
        manager = 0;
        return;
    }
    uint32_t current;
    memcpy(&current, (const void *)(uintptr_t)(current_manager + 0xe8), sizeof current);
    if (current_manager != manager || current != written) {
        if (current == 0 || current > 1024) { manager = 0; return; }
        manager = current_manager;
        original = written = current;
    }
    uint32_t target = (uint32_t)wanted > original ? (uint32_t)wanted : original;
    if (current != target) {
        mem_thaw(manager + 0xe8, sizeof target);
        memcpy((void *)(uintptr_t)(manager + 0xe8), &target, sizeof target);
        written = target;
    }
    if (logged != (int)target) {
        logged = (int)target;
        rt_log("people shown: %u town people at once (game %u); this setting does not resize memory pools", target, original);
    }
    fix_heap_counter(main, manager, target, &good_slots, frame);
}

static void update_entry(uint64_t map, Detail *entry, int multiplier) {
    uint64_t node = read_ptr(map + 0x38);
    const size_t name_size = strlen(entry->name);
    for (int i = 0; i < 64 && node; ++i) {
        if (!accessible(node, 0x64, 0)) return;
        uint64_t chars = read_ptr(node + 0x18);
        uint64_t length = read_ptr(node + 0x20);
        if (length == name_size && accessible(chars, length, 0) &&
            !memcmp((const void *)(uintptr_t)chars, entry->name, name_size)) {
            uint64_t at = node + 0x58;
            if (!accessible(at, sizeof entry->written, 1)) return;
            float current[3];
            memcpy(current, (const void *)(uintptr_t)at, sizeof current);
            if (node != entry->node || memcmp(current, entry->written, sizeof current)) {
                if (!(current[0] > 0 && current[0] < current[1] && current[1] < current[2] && current[2] < 10000)) {
                    entry->node = 0;
                    return;
                }
                if (node != entry->node || memcmp(current, entry->original, sizeof current)) entry->logged = -1;
                entry->node = node;
                memcpy(entry->original, current, sizeof current);
                memcpy(entry->written, current, sizeof current);
            }
            float scaled[3];
            // The UI lists distances based on the unmodded game. A mod may already raise
            // individual thresholds (e.g. 24 / 9000 / 9999 m). Keep those as a floor,
            // rather than multiplying them into enormous distances on every LOD tier.
            for (int j = 0; j < 3; ++j) {
                float requested = entry->baseline[j] * (float)multiplier;
                scaled[j] = entry->original[j] > requested ? entry->original[j] : requested;
            }
            if (memcmp(current, scaled, sizeof scaled)) {
                mem_thaw(at, sizeof scaled);
                memcpy((void *)(uintptr_t)at, scaled, sizeof scaled);
                memcpy(entry->written, scaled, sizeof scaled);
            }
            if (entry->logged != multiplier) {
                entry->logged = multiplier;
                rt_log("detail: %s full model within %.0f m (requested at least %.0f m, loaded %.0f m); thresholds %.0f / %.0f / %.0f m",
                       entry->label, scaled[0], entry->baseline[0] * multiplier, entry->original[0],
                       scaled[0], scaled[1], scaled[2]);
            }
            return;
        }
        uint64_t next = read_ptr(node);
        if (next == node) return;
        node = next;
    }
}

void sv_detail_present(uint64_t frame) {
    static int people_level, pokemon_level;
    if (!people_level) {
        people_level = level("TOTK_PEOPLE_DETAIL", 10);
        pokemon_level = level("TOTK_POKEMON_DETAIL", 8);
        if (people_level > 1 || pokemon_level > 1)
            rt_log("detail: people at least %.0f m, Pokemon at least %.0f m; original GPU and application pools unchanged",
                   people.baseline[0] * people_level, pokemon.baseline[0] * pokemon_level);
    }
    if ((rt_trace & RT_TRACE_PERF) && frame % 300 == 0) {
        uint64_t c = __atomic_exchange_n(&st_calls, 0, __ATOMIC_RELAXED), pr = __atomic_exchange_n(&st_promoted, 0, __ATOMIC_RELAXED),
                 ex = __atomic_exchange_n(&st_extra, 0, __ATOMIC_RELAXED), ns = __atomic_exchange_n(&st_ns, 0, __ATOMIC_RELAXED),
                 mx = __atomic_exchange_n(&st_max_ns, 0, __ATOMIC_RELAXED), wc = __atomic_exchange_n(&st_wake_calls, 0, __ATOMIC_RELAXED),
                 w = __atomic_exchange_n(&st_wakes, 0, __ATOMIC_RELAXED), wn = __atomic_exchange_n(&st_wake_ns, 0, __ATOMIC_RELAXED);
        rt_log("field promotion: frame %llu; per 300 frames: sensor calls %llu (promoted %llu, inner-only %llu), %.2f ms total, "
               "%.2f ms per frame, slowest call %.1f us; scene wake checks %llu (woken %llu), %.2f ms total; %s",
               (unsigned long long)frame, (unsigned long long)c, (unsigned long long)pr, (unsigned long long)ex, ns / 1e6,
               ns / 1e6 / 300, mx / 1e3, (unsigned long long)wc, (unsigned long long)w, wn / 1e6,
               promote ? "promotion on" : "promotion off");
    }
    const RtLoaded *main = ldr_module(0);
    if (!main) return;
    update_people_shown(main, frame);
    if (people_level == 1 && pokemon_level == 1) return;
    if (LOD_GLOBAL + 8 > main->size || LOD_MGR_VTABLE >= main->size) return;
    uint64_t p = read_ptr(main->base + LOD_GLOBAL);
    p = read_ptr(p);
    p = read_ptr(p + 0x38);
    p = read_ptr(p + 0x50);
    if (!p || read_ptr(p) != main->base + LOD_MGR_VTABLE) return;
    uint64_t map = read_ptr(p + 0x30);
    if (!map) return;
    if (people_level > 1) update_entry(map, &people, people_level);
    if (pokemon_level > 1) update_entry(map, &pokemon, pokemon_level);
}
