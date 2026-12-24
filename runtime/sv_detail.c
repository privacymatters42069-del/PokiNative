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
    if (!addr || addr >= RT_ADDRESS_LIMIT || size > RT_ADDRESS_LIMIT - addr) return 0;
    // A small Lua key spans at most two pages. Walking the entire alias allocation
    // for every candidate string stalls the VM on each spawn refresh.
    if (size <= 4096 ? mem_query_local(addr, &info) : mem_query(addr, &info)) return 0;
    return addr >= info.base && size <= info.size && addr - info.base <= info.size - size &&
           (info.perm & (write ? 3u : 1u)) == (write ? 3u : 1u);
}

static uint64_t read_ptr(uint64_t addr) {
    uint64_t value = 0;
    if (accessible(addr, sizeof value, 0)) memcpy(&value, (const void *)(uintptr_t)addr, sizeof value);
    return value;
}

// A live numeric setting, looked up again only after a settings change. Sensor and terrain hooks run on several guest
// threads. A value that is not in the list counts as the first one, the game's own.
typedef struct { const char *key; const float *values; int n; unsigned seen; int ready; float value; } Live;

static float live_value(Live *l) {
    unsigned v = cfg_version();
    float s = l->values[0];
    if (!__atomic_load_n(&l->ready, __ATOMIC_ACQUIRE) || __atomic_load_n(&l->seen, __ATOMIC_RELAXED) != v) {
        float want = (float)cfg_double(l->key);
        for (int i = 0; i < l->n; i++)
            if (want == l->values[i]) s = want;
        __atomic_store(&l->value, &s, __ATOMIC_RELAXED);
        __atomic_store_n(&l->seen, v, __ATOMIC_RELAXED);
        __atomic_store_n(&l->ready, 1, __ATOMIC_RELEASE);
        return s;
    }
    __atomic_load(&l->value, &s, __ATOMIC_RELAXED);
    return s;
}

static const float detail_scales[] = {1, 1.5f, 2, 2.5f, 3};
enum { SCALES = sizeof detail_scales / sizeof *detail_scales };
static const float people_views[] = {48, 70, 100};
static Live terrain_detail = {.key = "TOTK_TERRAIN_DETAIL", .values = detail_scales, .n = SCALES};
static Live object_detail = {.key = "TOTK_OBJECT_DETAIL", .values = detail_scales, .n = SCALES};
static Live item_view = {.key = "TOTK_ITEM_VIEW", .values = detail_scales, .n = SCALES};
static Live cliff_detail = {.key = "TOTK_CLIFF_DETAIL", .values = detail_scales, .n = SCALES};
static Live people_view = {.key = "TOTK_PEOPLE_VIEW", .values = people_views, .n = 3};

float sv_tree_scale(int detail) {
    static Live mesh = {.key = "TOTK_TREE_DETAIL", .values = detail_scales, .n = SCALES};
    static Live view = {.key = "TOTK_TREE_VIEW", .values = detail_scales, .n = SCALES};
    return live_value(detail ? &mesh : &view);
}

// Violet 4.0.0, Lua 5.4. Resolve the two short string keys on the VM thread.
// The registry, hash nodes and array can all move across reloads.
static uint64_t lua_table_field(uint64_t table, const char *name) {
    if (!accessible(table, 32, 0) || LD8(table + 8) != 5 || LD8(table + 11) > 16) return 0;
    uint64_t nodes = LD64(table + 24), bytes = 24ull << LD8(table + 11);
    if (!accessible(nodes, bytes, 0)) return 0;
    size_t len = strlen(name);
    for (uint64_t p = nodes; p < nodes + bytes; p += 24) {
        if (LD8(p + 8) != 0x45 || LD8(p + 9) != 0x44) continue;
        uint64_t key = LD64(p + 16);
        if (accessible(key, 24 + len, 0) && LD8(key + 11) == len &&
            !memcmp((const void *)(uintptr_t)(key + 24), name, len)) return LD64(p);
    }
    return 0;
}

static unsigned spawn_epoch;

void sv_spawn_update(uint64_t state) {
    // At most once per Lua global state per refresh, even with many coroutine calls.
    static _Thread_local unsigned seen;
    static _Thread_local uint64_t checked[8];
    static _Thread_local unsigned count;
    unsigned epoch = __atomic_load_n(&spawn_epoch, __ATOMIC_ACQUIRE);
    if (!epoch) return;
    if (seen != epoch) seen = epoch, count = 0;
    uint64_t global = LD64(state + 24);
    for (unsigned i = 0; i < count; ++i) if (checked[i] == global) return;
    if (count == 8) return;
    checked[count++] = global;
    if (!accessible(global, 80, 0) || LD8(global + 72) != 0x45) return;
    uint64_t registry = LD64(global + 64);
    if (!accessible(registry, 24, 0) || LD8(registry + 8) != 5 || LD32(registry + 12) < 2) return;
    uint64_t array = LD64(registry + 16);
    if (!accessible(array, 32, 0) || LD8(array + 24) != 0x45) return;
    uint64_t cls = lua_table_field(LD64(array + 16), "C4EE52E49562F8277");
    uint64_t mgr = lua_table_field(cls, "SF3075AB31C9E8AF4");
    if (!accessible(mgr, 24, 0) || LD8(mgr + 8) != 5 || LD32(mgr + 12) != 36) return;
    uint64_t base = LD64(mgr + 16);
    if (!accessible(base, 96, 1)) return;
    uint64_t p = base + 32;
    if (LD8(p + 8) != 3 || LD8(p + 24) != 19 || LD8(p + 40) != 19 || LD8(p + 56) != 19) return;
    const char *level = cfg_value("TOTK_POPULATION");
    uint64_t limit = !strcmp(level, "0") ? 0 : !strcmp(level, "switch2") ? 40 :
                     !strcmp(level, "enhanced") ? 80 : !strcmp(level, "extreme") ? 120 : 15;
    const char *view = cfg_value("TOTK_POKEMON_VIEW");
    double far = !strcmp(view, "auto") ? (limit > 15 ? 60 : 40) : cfg_int("TOTK_POKEMON_VIEW");
    if (far != 60 && far != 100 && far != 150) far = 40;
    double near = far == 40 ? 25 : 20;
    double remove = !limit ? 0 : far == 40 ? 45 : far + (far == 150 ? 30 : 20);
    double squared = remove * remove;
    unsigned char *slots = (unsigned char *)(uintptr_t)p;
    // Leave custom generation profiles alone, including modded values loaded on area changes.
    uint64_t current = LD64(p);
    double inner, outer, radius2;
    memcpy(&inner, slots + 16, 8);
    memcpy(&outer, slots + 32, 8);
    memcpy(&radius2, slots + 48, 8);
    if (current != 0 && current != 15 && current != 40 && current != 80 && current != 120) return;
    if (outer != 40 && outer != 60 && outer != 100 && outer != 150) return;
    double radius = !current ? 0 : outer == 40 ? 45 : outer + (outer == 150 ? 30 : 20);
    if (inner != (outer == 40 ? 25 : 20) || radius2 != radius * radius) return;
    if (LD64(p) == limit && !memcmp(slots + 16, &near, 8) && !memcmp(slots + 32, &far, 8) &&
        !memcmp(slots + 48, &squared, 8)) return;
    mem_thaw(p, 56);
    ST64(p, limit);
    memcpy(slots + 16, &near, 8);
    memcpy(slots + 32, &far, 8);
    memcpy(slots + 48, &squared, 8);
    rt_log("wild Pokemon: limit %u, spawn %.0f-%.0f m, removal %.0f m", (unsigned)limit, near, far, remove);
}

// TOTK_FIELD_PROMOTION: 0 the game's distances, 1 larger objects earlier, 2 the same with 1.5 times the distances
static const float promotion_levels[] = {0, 1, 2};
static const float people_limits[] = {12, 24, 36, 48};
static Live field_promotion = {.key = "TOTK_FIELD_PROMOTION", .values = promotion_levels, .n = 3};
static Live people_shown = {.key = "TOTK_PEOPLE_SHOWN", .values = people_limits, .n = 4};

// ---- distance at which town people and placed Pokemon appear (TOTK_PEOPLE_VIEW)
// All their components (script, character, Pokemon setup) share one sensor profile that nothing else uses.
static int people_profile(const float *d) { return d[0] == 47.5f && d[1] == 49.5f && d[2] == 67.5f && d[3] == 69.5f; }

static float people_shift(void) {
    float view = live_value(&people_view);
    return view > 48 ? view - 47.5f : 0;
}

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
    if (LD64(component) != 0x70044a1f38ull) return 0;
    int promote = (int)live_value(&field_promotion);
    if (!promote && !LD32(component + 0x28)) return 0;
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
        *outer = minimum_entry(world) * (promote == 2 ? 1.5f : 1) - enter + extra;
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
    float d[4];   // the sensor reads this record itself right after this call
    memcpy(d, (const void *)(uintptr_t)LD64(component + 0x30), sizeof d);
    if (people_profile(d)) return *outer = people_shift();
    // Sea effects share this profile. Only move the item ball and its beam;
    // the event's 360 m scene gate already covers the largest release distance.
    if (d[0] == 55 && d[1] == 75 && d[2] == 95 && d[3] == 115 &&
        field_readable(&region, scene, 0x378) && LD64(scene) == 0x70044a4b90ull) {
        uint64_t root = LD64(scene + 0x370);
        if (field_readable(&region, root, 9) && !memcmp((const void *)(uintptr_t)root, "itemball_", 9))
            return *outer = 55 * (live_value(&item_view) - 1);
    }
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
    // Scenes that hold only a person's accessory are gated at 69.5 m. After the distance was lowered, let such a
    // component run until the game has released it.
    static int people_used;
    float people = people_shift();
    if (people > 0) __atomic_store_n(&people_used, 1, __ATOMIC_RELAXED);
    int check_people = distance < 125 && __atomic_load_n(&people_used, __ATOMIC_RELAXED);
    int promote = (int)live_value(&field_promotion);
    if ((!promote && !check_people) || !field_readable(&region, scene, 0x7b4) || LD64(scene) != 0x70044a4b90ull ||
        LD8(scene + 0x750)) return 0;
    uint64_t lo = LD64(scene + 0x638), hi = LD64(scene + 0x640);
    if (hi <= lo || hi - lo > 32768 || (hi - lo) % 32 || !field_readable(&region, lo, hi - lo)) return 0;
    for (uint64_t p = lo; p < hi; p += 32) {
        uint64_t component = LD64(p);
        if (!field_readable(&region, component, 0x50) || LD64(component + 0x48) != 0x7002a61328ull) continue;
        if (check_people) {
            float d[4];
            uint64_t profile = LD64(component + 0x30);
            if (field_readable(&region, profile, sizeof d)) {
                memcpy(d, (const void *)(uintptr_t)profile, sizeof d);
                if (people_profile(d) && (distance < d[3] + people || LD32(component + 0x28))) return 1;
            }
        }
        if (!promote) continue;
        float outer;
        field_shift(&region, component, scene, &outer);
        if (outer > 0 && distance < 275 + outer) return 1;
    }
    return 0;
}

// A combined model can cover several scenes. Extend the switch only while every
// cached handle still identifies its scene and each scene has a resident model.
static int clod_scene_ready(RtMemoryInfo *region, uint64_t scene) {
    if (!field_readable(region, scene, 0x648) || LD64(scene) != 0x70044a4b90ull) return 0;
    uint64_t lo = LD64(scene + 0x638), hi = LD64(scene + 0x640);
    if (hi <= lo || hi - lo > 32768 || (hi - lo) % 32 || !field_readable(region, lo, hi - lo)) return 0;
    int found = 0;
    for (uint64_t p = lo; p < hi; p += 32) {
        uint64_t component = LD64(p);
        if (!field_readable(region, component, 8)) return 0;
        if (LD64(component) != 0x70044a1f38ull) continue;
        if (!field_readable(region, component, 0x310)) return 0;
        unsigned state = LD32(component + 0x28);
        uint64_t model = LD64(component + 0x308);
        if ((state != 2 && state != 5) || !field_readable(region, model, 8) || LD64(model) != 0x70044d1c88ull)
            return 0;
        found = 1;
    }
    return found;
}

float sv_clod_limit(uint64_t group, float limit_sq, float distance_sq) {
    static const float scales[] = {1, 1.25f, 1.5f, 2, 3};
    static Live detail = {.key = "TOTK_CLOD_DETAIL", .values = scales, .n = 5};
    float scale = live_value(&detail);
    if (scale == 1 || !(limit_sq > 0) || distance_sq < limit_sq) return limit_sq;
    float extended = limit_sq * scale * scale;
    // Outside the band where the comparison could change, avoid walking the group.
    if (!isfinite(extended) || distance_sq > extended) return limit_sq;
    RtMemoryInfo region = {0};
    if (!field_readable(&region, group, 0x8c8) || LD64(group) != 0x70044a2ed8ull) return limit_sq;
    uint64_t lo = LD64(group + 0x8b8), hi = LD64(group + 0x8c0);
    uint64_t first = LD64(group + 0x880), end = LD64(group + 0x888);
    if (hi <= lo || hi - lo > 32768 || (hi - lo) % 16 || end <= first ||
        end - first != (hi - lo) / 16 * 40 || !field_readable(&region, lo, hi - lo)) return limit_sq;
    for (uint64_t p = lo; p < hi; p += 16) {
        uint64_t handle = LD64(p);
        if (!field_readable(&region, handle, 24) || LD64(handle) != LD64(p + 8) ||
            !clod_scene_ready(&region, LD64(handle + 16) - 0x28)) return limit_sq;
    }
    return extended;
}

// ---- ground mesh detail distance (TOTK_TERRAIN_DETAIL)
// Called by the lifted terrain update (recomp/gen.py TERRAIN_BASE) with the terrain object and the base distance it is
// about to store at +0xf0. The split test and the tile walk both use base + table[level], so the table and the base
// take the same factor. The game's table (floats +0xb8..+0xc0, coarsest first, last 0) grows by 1.5 tile diagonals per
// level of the tile size at +0x100. Only that table, at a factor written here before, is changed; anything else keeps
// the game's distances. Returns the base to store.
uint32_t sv_terrain_base(uint64_t terrain, uint32_t base_bits) {
    RtMemoryInfo region = {0};
    float size, base, table[8], game[8] = {0};
    if (!field_readable(&region, terrain, 0x104) || LD64(terrain) != 0x700449d098ull) return base_bits;
    uint64_t at = LD64(terrain + 0xb8), end = LD64(terrain + 0xc0), bytes = end - at;
    if (end <= at || bytes % 4 || bytes < 8 || bytes > sizeof table || !field_readable(&region, at, bytes)) return base_bits;
    int n = (int)(bytes / 4);
    memcpy(&size, (const void *)(uintptr_t)(terrain + 0x100), sizeof size);
    memcpy(&base, &base_bits, sizeof base);
    memcpy(table, (const void *)(uintptr_t)at, bytes);
    if (!(size > 0 && size < 100000 && base >= 0 && base < 100000) || table[n - 1] != 0) return base_bits;
    for (int i = n - 2; i >= 0; i--) game[i] = game[i + 1] + 2.12132034f * size / (float)(2 << i);
    float now = 0;
    for (int k = 0; k < SCALES && !now; k++) {
        int same = 1;
        for (int i = 0; i < n - 1; i++) same &= fabsf(table[i] - game[i] * detail_scales[k]) <= game[i] * 1e-4f;
        if (same) now = detail_scales[k];
    }
    if (!now) {
        static int told;
        if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
            rt_log("detail: terrain with an unknown distance table (%d levels, tile %.0f m) keeps the game's distances", n, size);
        return base_bits;
    }
    float want = live_value(&terrain_detail);
    if (now != want) {
        for (int i = 0; i < n; i++) table[i] = game[i] * want;
        mem_thaw(at, bytes);
        memcpy((void *)(uintptr_t)at, table, bytes);
        static float logged = 1;
        float last;
        __atomic_exchange(&logged, &want, &last, __ATOMIC_RELAXED);
        if (last != want) rt_log("detail: terrain detail distance %.1fx (coarsest level within %.0f m)", want, table[0] + base * want);
    }
    base *= want;
    memcpy(&base_bits, &base, sizeof base);
    return base_bits;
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
    uint32_t wanted = (uint32_t)live_value(&people_shown);
    static uint64_t manager, good_slots;
    static uint32_t original, written;
    static int logged = -1;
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
    uint32_t target = wanted > original ? wanted : original;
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

static uint64_t find_node(uint64_t map, const char *name) {
    uint64_t node = read_ptr(map + 0x38);
    const size_t name_size = strlen(name);
    for (int i = 0; i < 64 && node; ++i) {
        if (!accessible(node, 0x64, 0)) return 0;
        uint64_t chars = read_ptr(node + 0x18);
        if (read_ptr(node + 0x20) == name_size && accessible(chars, name_size, 0) &&
            !memcmp((const void *)(uintptr_t)chars, name, name_size)) return node;
        uint64_t next = read_ptr(node);
        if (next == node) return 0;
        node = next;
    }
    return 0;
}

static void update_entry(uint64_t map, Detail *entry, int multiplier) {
    uint64_t node = find_node(map, entry->name);
    if (!node) return;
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
}

// ---- mesh detail distance of objects and of cliffs and mountains (TOTK_OBJECT_DETAIL, TOTK_CLIFF_DETAIL)
// Three switch distances per size class (bounding radius below size). The first five rows are objects.
static const struct { float size, d[3]; } object_classes[] = {
    {0, {20, 40, 60}},   // the entry itself, for models without a class
    {2, {30, 40, 60}}, {5, {40, 80, 100}}, {25, {80, 150, 250}}, {60, {100, 200, 300}},
    {200, {180, 280, 400}}, {350, {350, 500, 1000}}, {1000, {650, 900, 1500}},
};
enum { CLIFF_CLASS = 5 };

// Changes only distances that are the game's at a factor written here, so a mod's own table stays as it is.
// Returns 0 for those.
static int scale_class(uint64_t at, int k, float want) {
    float now[3], next[3];
    const float *game = object_classes[k].d;
    if (!accessible(at, sizeof now, 1)) return 0;
    memcpy(now, (const void *)(uintptr_t)at, sizeof now);
    int known = 0;
    for (int f = 0; f < SCALES && !known; f++)
        known = now[0] == game[0] * detail_scales[f] && now[1] == game[1] * detail_scales[f] && now[2] == game[2] * detail_scales[f];
    if (!known) return 0;
    for (int i = 0; i < 3; i++) next[i] = game[i] * want;
    if (memcmp(now, next, sizeof now)) {
        mem_thaw(at, sizeof next);
        memcpy((void *)(uintptr_t)at, next, sizeof next);
    }
    return 1;
}

static void update_objects(uint64_t map) {
    uint64_t node = find_node(map, "field_graphic");
    if (!node || !accessible(node, 0x78, 0)) return;
    float objects = live_value(&object_detail), cliffs = live_value(&cliff_detail);
    int done = scale_class(node + 0x58, 0, objects), left = !done;
    uint64_t at = read_ptr(node + 0x68), end = read_ptr(node + 0x70);
    if (end > at && end - at <= 64 * 0x18 && (end - at) % 0x18 == 0 && accessible(at, end - at, 1))
        for (; at < end; at += 0x18) {
            float size;
            memcpy(&size, (const void *)(uintptr_t)(at + 8), sizeof size);
            int k = 1;
            while (k < (int)(sizeof object_classes / sizeof *object_classes) && object_classes[k].size != size) k++;
            if (k < (int)(sizeof object_classes / sizeof *object_classes) &&
                scale_class(at + 0xc, k, k < CLIFF_CLASS ? objects : cliffs)) done++;
            else left++;
        }
    static float logged_objects = 1, logged_cliffs = 1;
    static int logged_left;
    if (objects != logged_objects || cliffs != logged_cliffs || left != logged_left)
        rt_log("detail: object detail distance %.1fx, cliffs and mountains %.1fx (%d size classes set, %d left as loaded)",
               objects, cliffs, done, left);
    logged_objects = objects, logged_cliffs = cliffs, logged_left = left;
}

void sv_detail_present(uint64_t frame) {
    static int people_level, pokemon_level;
    static unsigned seen;
    int changed = !people_level || seen != cfg_version();
    if (changed || frame % 30 == 0) __atomic_add_fetch(&spawn_epoch, 1, __ATOMIC_RELEASE);
    if (changed) {
        seen = cfg_version();
        people_level = level("TOTK_PEOPLE_DETAIL", 10);
        pokemon_level = level("TOTK_POKEMON_DETAIL", 8);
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
               live_value(&field_promotion) > 0 ? "promotion on" : "promotion off");
    }
    const RtLoaded *main = ldr_module(0);
    if (!main) return;
    update_people_shown(main, frame);
    // The table is rebuilt only on a load, so a look every 15 presents is enough.
    if (!changed && frame % 15) return;
    if (LOD_GLOBAL + 8 > main->size || LOD_MGR_VTABLE >= main->size) return;
    uint64_t p = read_ptr(main->base + LOD_GLOBAL);
    p = read_ptr(p);
    p = read_ptr(p + 0x38);
    p = read_ptr(p + 0x50);
    if (!p || read_ptr(p) != main->base + LOD_MGR_VTABLE) return;
    uint64_t map = read_ptr(p + 0x30);
    if (!map) return;
    // Once raised, an entry is kept up to date at level 1 too, which puts the loaded distances back.
    if (people_level > 1 || people.node) update_entry(map, &people, people_level);
    if (pokemon_level > 1 || pokemon.node) update_entry(map, &pokemon, pokemon_level);
    update_objects(map);
}
