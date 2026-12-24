#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "../runtime/sv_detail.c"
#include "../runtime/sv_bounds.c"

static BoundsIndex saved;
int64_t plat_file_size(const char *path) { (void)path; return sizeof saved; }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    (void)path;
    *size = sizeof saved;
    return memcpy(malloc(sizeof saved), &saved, sizeof saved);
}
int plat_file_write_atomic(const char *path, const void *data, size_t n) {
    (void)path;
    assert(n == sizeof saved);
    memcpy(&saved, data, n);
    return 1;
}

unsigned rt_trace;
static char output[1024];
static int memory_calls, vram_calls, vram_mode;
static uint64_t test_base, test_size;

static const char *population = "switch", *view = "auto";
const char *cfg_value(const char *name) {
    if (!strcmp(name, "TOTK_POPULATION")) return population;
    assert(!strcmp(name, "TOTK_POKEMON_VIEW"));
    return view;
}
int cfg_int(const char *name) { return atoi(cfg_value(name)); }
uint64_t kern_now_ns(void) { return 0; }
const RtLoaded *ldr_module(int i) { (void)i; abort(); }
static unsigned full_queries;
uint32_t mem_query_local(uint64_t a, RtMemoryInfo *out) {
    if (a < test_base || a - test_base >= test_size) return 1;
    *out = (RtMemoryInfo){.base = test_base, .size = test_size, .perm = 3};
    return 0;
}
void mem_thaw(uint64_t a, uint64_t n) { assert(a >= test_base && a + n <= test_base + test_size); }
static double terrain_want = 1, object_want = 1, cliff_want = 1, clod_want = 1, people_want = 48;
static unsigned terrain_version;
static int promotion, shown = 12;
static double item_want = 1;
static void set_promotion(int value) {
    promotion = value;
    ++terrain_version;
}
unsigned cfg_version(void) { return terrain_version; }
double cfg_double(const char *name) {
    if (!strcmp(name, "TOTK_ITEM_VIEW")) return item_want;
    if (!strcmp(name, "TOTK_TREE_DETAIL")) return 2;
    if (!strcmp(name, "TOTK_TREE_VIEW")) return 1;
    if (!strcmp(name, "TOTK_CLOD_DETAIL")) return clod_want;
    if (!strcmp(name, "TOTK_FIELD_PROMOTION")) return promotion;
    if (!strcmp(name, "TOTK_PEOPLE_SHOWN")) return shown;
    if (!strcmp(name, "TOTK_OBJECT_DETAIL")) return object_want;
    if (!strcmp(name, "TOTK_CLIFF_DETAIL")) return cliff_want;
    if (!strcmp(name, "TOTK_PEOPLE_VIEW")) return people_want;
    assert(!strcmp(name, "TOTK_TERRAIN_DETAIL"));
    return terrain_want;
}
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    ++full_queries;
    return mem_query_local(a, out);
}

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(output, sizeof output, fmt, ap);
    va_end(ap);
}

void plat_process_memory(uint64_t *resident, uint64_t *private_bytes) {
    memory_calls++;
    *resident = 1024ull << 20;
    *private_bytes = vram_mode == 2 ? 0 : 768ull << 20;
}

int vk_mem_vram(uint64_t *used, uint64_t *budget, int *exact) {
    vram_calls++;
    *used = 2048ull << 20;
    *budget = 8192ull << 20;
    *exact = vram_mode == 0;
    return vram_mode != 2;
}

static void check_index(void) {
    char image[65] = {0};
    memset(image, 'a', 64);
    sv_bounds_init(".", image, 1, 0);
    sv_bound(7, 42);
    sv_bound(7 + CAPACITY, 17);
    sv_bounds_save();
    memset(&index_data, 0, sizeof index_data);
    image[0] = 'b';
    sv_bounds_init(".", image, 0, 0);
    assert(!sv_bound(7, 0));
    image[0] = 'a';
    sv_bounds_init(".", image, 0, 1);
    assert(!sv_bound(7, 0));
    sv_bounds_init(".", image, 0, 0);
    assert(sv_bound(7, 0) == 42 && sv_bound(7 + CAPACITY, 0) == 17);
}

static float inner_only(uint64_t component, uint64_t scene, uint64_t caller) {
    float outer;
    float inner = sv_field_extra(component, scene, caller, &outer);
    assert(!outer);
    return inner;
}

static float terrain_base(uint64_t terrain, float base) {
    uint32_t bits;
    memcpy(&bits, &base, 4);
    bits = sv_terrain_base(terrain, bits);
    memcpy(&base, &bits, 4);
    return base;
}

static void check_terrain(uint64_t terrain) {
    const float game[5] = {994.3689f, 464.0388f, 198.8738f, 66.2913f, 0};
    float *table = (float *)(uintptr_t)(terrain + 0x400);
    memset((void *)(uintptr_t)terrain, 0, 0x500);
    memcpy(table, game, sizeof game);
    ST64(terrain, 0x700449d098ull);
    ST64(terrain + 0xb8, terrain + 0x400);
    ST64(terrain + 0xc0, terrain + 0x414);
    *(float *)(uintptr_t)(terrain + 0x100) = 500;
    const float steps[] = {1, 2, 2, 3, 1.5f, 1};   // repeated and live changes always start from the game's values
    for (unsigned s = 0; s < 6; s++) {
        terrain_want = steps[s], terrain_version++;
        assert(terrain_base(terrain, 25) == 25 * steps[s]);
        for (int i = 0; i < 5; i++) assert(fabsf(table[i] - game[i] * steps[s]) <= game[i] * 1e-4f);
    }
    terrain_want = 2, terrain_version++;
    table[1] = 500;   // not the game's formula: untouched
    assert(terrain_base(terrain, 25) == 25 && table[0] < 1000 && table[1] == 500);
    table[1] = game[1];
    ST64(terrain + 0xc0, terrain + 0x400);
    assert(terrain_base(terrain, 25) == 25);
    ST64(terrain + 0xc0, terrain + 0x414);
    ST64(terrain, 0);
    assert(terrain_base(terrain, 25) == 25 && table[0] < 1000);
}

static void check_objects(uint64_t map) {
    memset((void *)(uintptr_t)map, 0, 0x500);
    uint64_t node = map + 0x100, name = map + 0x200, rows = map + 0x300;
    strcpy((char *)(uintptr_t)name, "field_graphic");
    ST64(map + 0x38, node);
    ST64(node + 0x18, name);
    ST64(node + 0x20, 13);
    ST64(node + 0x68, rows);
    ST64(node + 0x70, rows + 7 * 0x18);
    memcpy((void *)(uintptr_t)(node + 0x58), object_classes[0].d, 12);
    for (int k = 1; k < 8; k++) memcpy((void *)(uintptr_t)(rows + (k - 1) * 0x18 + 8), &object_classes[k], 16);
    const float steps[][2] = {{1.5f, 2}, {3, 1}, {2.5f, 2.5f}, {1, 3}, {1, 1}};
    for (unsigned s = 0; s < 5; s++) {
        object_want = steps[s][0], cliff_want = steps[s][1], terrain_version++;
        update_objects(map);
        for (int k = 0; k < 8; k++) {
            const float *at = (const float *)(uintptr_t)(k ? rows + (k - 1) * 0x18 + 0xc : node + 0x58);
            for (int i = 0; i < 3; i++) assert(at[i] == object_classes[k].d[i] * steps[s][k >= 5]);
        }
    }
    float *mod = (float *)(uintptr_t)(rows + 0xc);   // a mod's own row stays
    mod[0] = 90, mod[1] = 120, mod[2] = 181;
    object_want = 2, terrain_version++;
    update_objects(map);
    assert(mod[0] == 90 && mod[2] == 181 && mod[6] == 80);
    object_want = cliff_want = 1, terrain_version++;
}

static void check_people(uint64_t component, uint64_t scene, float *profile) {
    const uint64_t caller = 0x7000c3e588ull;
    float outer, saved[4];
    memcpy(saved, profile, sizeof saved);
    memcpy(profile, (float[]){47.5f, 49.5f, 67.5f, 69.5f}, sizeof saved);
    ST64(component, 0x70044a2ab0ull);   // a script, not a model
    ST32(component + 0x28, 0);
    set_promotion(0);
    assert(!sv_field_extra(component, scene, caller, &outer) && !outer && !sv_field_wake(scene, 100));
    people_want = 100, terrain_version++;
    assert(sv_field_extra(component, scene, caller, &outer) == 52.5f && outer == 52.5f);
    assert(sv_field_wake(scene, 121) && !sv_field_wake(scene, 122));
    ST32(component + 0x28, 4);
    people_want = 48, terrain_version++;
    assert(!sv_field_extra(component, scene, caller, &outer) && sv_field_wake(scene, 121));   // still loaded: let it go
    ST32(component + 0x28, 0);
    assert(!sv_field_wake(scene, 121));
    profile[0] = 50;
    people_want = 100, terrain_version++;
    assert(!sv_field_extra(component, scene, caller, &outer));
    people_want = 48, terrain_version++;
    memcpy(profile, saved, sizeof saved);
    ST64(component, 0x70044a1f38ull);
}

static void check_clod(uint64_t component, uint64_t scene) {
    uint64_t group = test_base + 0x3000, handles = group + 0xa00, handle = handles + 64, list = handle + 64;
    ST64(group, 0x70044a2ed8ull);
    ST64(group + 0x880, group + 0xb00);
    ST64(group + 0x888, group + 0xb00 + 40);
    ST64(group + 0x8b8, handles);
    ST64(group + 0x8c0, handles + 16);
    ST64(handles, handle);
    ST64(handles + 8, 17);
    ST64(handle, 17);
    ST64(handle + 16, scene + 40);
    ST64(scene + 0x638, list);
    ST64(scene + 0x640, list + 32);
    ST64(list, component);
    assert(sv_clod_limit(group, 480*480, 481*481) == 480*480);
    clod_want = 1.25;
    ++terrain_version;
    assert(sv_clod_limit(group, 480*480, 481*481) == 600*600);
    assert(sv_clod_limit(group, 500*500, 610*610) == 625*625);
    ST32(component + 0x28, 1);
    assert(sv_clod_limit(group, 480*480, 481*481) == 480*480);
    ST32(component + 0x28, 2);
    ST64(handle, 18);
    assert(sv_clod_limit(group, 480*480, 481*481) == 480*480);
    ST64(handle, 17);
    clod_want = 1;
    ++terrain_version;
    assert(sv_clod_limit(group, 500*500, 610*610) == 500*500);
    ST64(scene + 0x638, 0);
    ST64(scene + 0x640, 0);
}

static void check_spawn(uint64_t state) {
    uint64_t global = state + 128, reg = global + 128, array = reg + 128;
    uint64_t globals = array + 128, cls = globals + 128, mgr = cls + 128, slots = mgr + 128;
    ST64(state + 24, global);
    ST64(global + 64, reg);
    ST8(global + 72, 0x45);
    ST8(reg + 8, 5);
    ST32(reg + 12, 2);
    ST64(reg + 16, array);
    ST64(array + 16, globals);
    ST8(array + 24, 0x45);
    for (uint64_t t = globals; t <= cls; t += 128) {
        ST8(t + 8, 5);
        ST64(t + 24, t + 32);
        ST64(t + 32, t + 128);
        ST8(t + 40, 0x45);
        ST8(t + 41, 0x44);
        ST64(t + 48, t + 64);
        ST8(t + 75, 17);
        strcpy((char *)(uintptr_t)(t + 88), t == globals ? "C4EE52E49562F8277" : "SF3075AB31C9E8AF4");
    }
    ST8(mgr + 8, 5);
    ST32(mgr + 12, 36);
    ST64(mgr + 16, slots - 32);
    ST8(slots + 8, 3);
    ST8(slots + 24, 19);
    ST8(slots + 40, 19);
    ST8(slots + 56, 19);
    double *values = (double *)(uintptr_t)slots;
    ST64(slots, 15);
    values[2] = 25; values[4] = 40; values[6] = 2025;
    population = "0";
    full_queries = 0;
    ++spawn_epoch;
    sv_spawn_update(state);
    assert(!LD64(slots) && !values[6]);
    assert(!full_queries);
    population = "switch2";
    ++spawn_epoch;
    sv_spawn_update(state);
    assert(LD64(slots) == 40 && values[2] == 20 && values[4] == 60 && values[6] == 6400);
    population = "switch";
    ++spawn_epoch;
    sv_spawn_update(state);
    assert(LD64(slots) == 15 && values[2] == 25 && values[4] == 40 && values[6] == 2025);
    ST64(slots, 31);
    ++spawn_epoch;
    sv_spawn_update(state);
    assert(LD64(slots) == 31);
    ST64(slots, 15);
    ST8(slots + 56, 3);
    view = "150";
    ++spawn_epoch;
    sv_spawn_update(state);
    assert(values[4] == 40 && values[6] == 2025);
    view = "auto";
}

static void check_field_bounds(void) {
    test_size = 0x4000;
#ifdef _WIN32
    void *guest = VirtualAlloc((void *)(uintptr_t)0x400000000ull, test_size,
                               MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(guest);
#else
    void *guest = mmap((void *)(uintptr_t)0x400000000ull, test_size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(guest != MAP_FAILED);
#endif
    test_base = (uintptr_t)guest;
    assert(test_base + test_size < RT_ADDRESS_LIMIT);
    check_spawn(test_base + 0x3000);
    assert(sv_tree_scale(1) == 2 && sv_tree_scale(0) == 1);
    memset(guest, 0, test_size);
    uint64_t component = test_base, scene = test_base + 0x1000, model = test_base + 0x2000;
    const uint64_t caller = 0x7000c3e588ull;
    char *name = (char *)guest + 0x800, *root = name + 64;
    float *profile = (float *)((char *)guest + 0x900);
    memcpy(profile, (float[]){110, 165, 220, 275}, 4 * sizeof(float));
    strcpy(name, "objects_un_test");
    strcpy(root, "fixture");
    ST64(component, 0x70044a1f38ull);
    ST64(component + 0x10, (uintptr_t)name);
    ST32(component + 0x28, 2);
    ST64(component + 0x30, (uintptr_t)profile);
    ST64(component + 0x308, model);
    ST64(scene, 0x70044a4b90ull);
    ST64(scene + 0x370, (uintptr_t)root);
    ST64(model, 0x70044d1c88ull);
    memcpy(profile, (float[]){55, 75, 95, 115}, 4 * sizeof(float));
    strcpy(root, "itemball_area01_103");
    float item_shift;
    assert(!sv_field_extra(component, scene, caller, &item_shift) && !item_shift);
    item_want = 2;
    ++terrain_version;
    assert(sv_field_extra(component, scene, caller, &item_shift) == 55 && item_shift == 55);
    strcpy(root, "t02_field_effect_sea_idlling_01");
    assert(!sv_field_extra(component, scene, caller, &item_shift) && !item_shift);
    strcpy(root, "itemball_rare_area01_26");
    item_want = 3;
    ++terrain_version;
    assert(sv_field_extra(component, scene, caller, &item_shift) == 110 && item_shift == 110);
    memcpy(profile, (float[]){300, 320, 340, 360}, 4 * sizeof(float));
    assert(!sv_field_extra(component, scene, caller, &item_shift) && !item_shift);
    item_want = 1;
    ++terrain_version;
    strcpy(root, "fixture");
    memcpy(profile, (float[]){110, 165, 220, 275}, 4 * sizeof(float));
    check_clod(component, scene);
    float *radius = (float *)(uintptr_t)(model + 0x30c);
    float *offset = (float *)(uintptr_t)(scene + 0x7b0);
    float *scale = (float *)(uintptr_t)(scene + 0xc0);
    scale[0] = scale[1] = scale[2] = 1;
    *radius = 50;
    set_promotion(0);
    assert(inner_only(component, scene, caller) == 50);
    ST32(component + 0x28, 5);
    scale[1] = -1.5f;
    *offset = 10;
    assert(inner_only(component, scene, caller) == 65);
    assert(profile[0] == 110 && profile[1] == 165 && profile[2] == 220 && profile[3] == 275);
    *offset = 80;
    assert(!inner_only(component, scene, caller));
    *offset = 0;
    *radius = 100;
    assert(!inner_only(component, scene, caller));
    *radius = NAN;
    assert(!inner_only(component, scene, caller));
    *radius = 50;
    assert(!inner_only(component, scene, 0));
    strcpy(root, "ins_test");
    assert(!inner_only(component, scene, caller));
    strcpy(root, "fixture");
    profile[1] = 170;
    assert(!inner_only(component, scene, caller));
    profile[1] = 165;
    ST64(component + 0x308, test_base + test_size);
    assert(!inner_only(component, scene, caller));
    ST64(component + 0x308, model);
    ST64(component, 0);
    assert(!inner_only(component, scene, caller));
    ST64(component, 0x70044a1f38ull);
    ST64(component + 0x48, 0x7002a61328ull);
    uint64_t table = test_base + 0xa00, list = test_base + 0xb00;
    ST64(component + 0xd0, table);
    ST32(table, 8);
    ST16(table - 8, 6);
    ST16(table - 4, 4);
    ST32(table + 4, 4);
    const char path[] = "field_graphic/fixture.trmdl";
    ST32(table + 8, sizeof path - 1);
    memcpy((void *)(uintptr_t)(table + 12), path, sizeof path);
    RtMemoryInfo region = {0};
    assert(model_hash(&region, table) == 0xf6c47fda45afedd5ull); // tools/trpfs.py fnv1a64(path)
    ST64(scene + 0x638, list);
    ST64(scene + 0x640, list + 32);
    ST64(list, component);
    set_promotion(1);
    ST32(component + 0x28, 0);
    ST64(component + 0x308, 0);
    assert(!sv_field_wake(scene, 500));
    ST32(component + 0x28, 2);
    ST64(component + 0x308, model);
    scale[1] = 1;
    float outer;
    *radius = 1.99f;
    assert(inner_only(component, scene, caller) == *radius);
    const float radii[] = {2, 5, 15, 150, 50};
    const float shift[] = {57, 170, 455, 1800, 1040};
    for (unsigned i = 0; i < 5; i++) {
        *radius = radii[i];
        assert(sv_field_extra(component, scene, caller, &outer) == shift[i]);
        assert(outer == shift[i]);
    }
    set_promotion(2);
    assert(sv_field_extra(component, scene, caller, &outer) == 1.5f * 1100 - 110 + 50);
    set_promotion(0);
    assert(sv_field_extra(component, scene, caller, &outer) == 50 && outer == 0);
    set_promotion(1);
    ST32(component + 0x28, 0);
    ST64(component + 0x308, 0);
    assert(sv_field_wake(scene, 1314));
    assert(!sv_field_wake(scene, 1315));
    scale[0] = scale[1] = scale[2] = -0.5f;
    *offset = 10;
    assert(sv_field_extra(component, scene, caller, &outer) == 455 && outer == 455);
    assert(sv_field_wake(scene, 729));
    assert(!sv_field_wake(scene, 730));
    ST32(table + 8, UINT32_MAX);
    assert(!sv_field_wake(scene, 500));
    assert(profile[0] == 110 && profile[3] == 275);
    check_people(component, scene, profile);
    check_terrain(test_base);
    check_objects(test_base);
    RtLoaded module = {.base = test_base - NPC_MGR_GLOBAL, .size = NPC_MGR_GLOBAL + 8};
    uint64_t manager = test_base + 0x1000;
    ST64(test_base, manager);
    ST64(manager, module.base + NPC_MGR_VTABLE);
    ST32(manager + 0xe8, 12);
    const int limits[] = {12, 48, 24, 12, 13};
    for (unsigned i = 0; i < sizeof limits / sizeof *limits; i++) {
        shown = limits[i];
        ++terrain_version;
        update_people_shown(&module, i);
        assert(LD32(manager + 0xe8) == (shown == 13 ? 12 : shown));
    }
#ifdef _WIN32
    VirtualFree(guest, 0, MEM_RELEASE);
#else
    munmap(guest, test_size);
#endif
}

int main(void) {
    check_index();
    check_field_bounds();
    log_heap_sample(600, 24, 2000ull << 20, 3000ull << 20, 8);
    assert(strstr(output, "limit 24; GlobalHeap used 2000 / 3000 MiB; quality slots 8"));
    assert(!memory_calls && !vram_calls);

    rt_trace = RT_TRACE_PERF;
    log_heap_sample(1200, 12, 2000ull << 20, 3000ull << 20, 8);
    assert(strstr(output, "frame 1200; limit 12; GlobalHeap used 2000 / 3000 MiB; quality slots 8"));
    assert(strstr(output, "process working set 1024 MiB"));
#ifdef _WIN32
    assert(strstr(output, "private commit 768 MiB"));
#else
    assert(strstr(output, "resident anonymous 768 MiB"));
#endif
    assert(strstr(output, "device-local VRAM 2048 / 8192 MiB (driver estimate and budget)"));

    vram_mode = 1;
    log_heap_sample(1800, 24, 3100ull << 20, 3000ull << 20, 1);
    assert(strstr(output, "quality slots 1 (over total; no capacity change)"));
    assert(strstr(output, "device-local VRAM 2048 / 8192 MiB (VMA blocks and heap size)"));

    vram_mode = 2;
    log_heap_sample(2400, 24, 2000ull << 20, 3000ull << 20, 8);
    assert(strstr(output, "process working set 1024 MiB"));
    assert(strstr(output, "unavailable; device-local VRAM unavailable"));
    assert(memory_calls == 3 && vram_calls == 3);

#ifdef _WIN32
    test_size = GLOBAL_HEAP + 0x1000;
    void *guest = VirtualAlloc((void *)(uintptr_t)0x400000000ull, (SIZE_T)test_size,
                               MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(guest);
    test_base = (uint64_t)(uintptr_t)guest;
    RtLoaded main_module = {.base = test_base, .size = test_size};
    uint64_t heap = test_base + GLOBAL_HEAP, manager = test_base + 0x10000, good_slots = 0;
    *(uint64_t *)(uintptr_t)heap = test_base + GLOBAL_HEAP_VTABLE;
    *(uint64_t *)(uintptr_t)(heap + 0x28) = 3000ull << 20;
    *(uint64_t *)(uintptr_t)(heap + 0x38) = 2000ull << 20;
    *(uint64_t *)(uintptr_t)(manager + 0xc58) = 8;
    output[0] = 0;
    rt_trace = 0;
    for (int i = 0; i < 600; i++) fix_heap_counter(&main_module, manager, 12, &good_slots, i);
    assert(!output[0] && memory_calls == 3 && vram_calls == 3);
    rt_trace = RT_TRACE_PERF;
    for (int i = 0; i < 599; i++) fix_heap_counter(&main_module, manager, 12, &good_slots, i);
    assert(!output[0]);
    fix_heap_counter(&main_module, manager, 12, &good_slots, 777);
    assert(strstr(output, "frame 777; limit 12; GlobalHeap used 2000 / 3000 MiB; quality slots 8"));
    assert(memory_calls == 4 && vram_calls == 4);
    output[0] = 0;
    rt_trace = 0;
    for (int i = 0; i < 600; i++) fix_heap_counter(&main_module, manager, 24, &good_slots, i);
    assert(strstr(output, "people shown: limit 24; GlobalHeap used 2000 / 3000 MiB; quality slots 8"));
    assert(!strstr(output, "frame") && memory_calls == 4 && vram_calls == 4);
    output[0] = 0;
    rt_trace = RT_TRACE_PERF;
    *(uint64_t *)(uintptr_t)heap = 0;
    for (int i = 0; i < 600; i++) fix_heap_counter(&main_module, manager, 12, &good_slots, i);
    assert(!output[0] && memory_calls == 4 && vram_calls == 4);
    VirtualFree(guest, 0, MEM_RELEASE);
#endif
    return 0;
}
