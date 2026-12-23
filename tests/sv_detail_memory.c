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

unsigned rt_trace;
static char output[1024];
static int memory_calls, vram_calls, vram_mode;
static uint64_t test_base, test_size;

int cfg_int(const char *name) { (void)name; abort(); }
const RtLoaded *ldr_module(int i) { (void)i; abort(); }
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    if (a < test_base || a - test_base >= test_size) return 1;
    *out = (RtMemoryInfo){.base = test_base, .size = test_size, .perm = 3};
    return 0;
}
void mem_thaw(uint64_t a, uint64_t n) { (void)a; (void)n; abort(); }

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

static void check_field_bounds(void) {
    test_size = 0x3000;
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
    float *radius = (float *)(uintptr_t)(model + 0x30c);
    float *offset = (float *)(uintptr_t)(scene + 0x7b0);
    float *scale = (float *)(uintptr_t)(scene + 0xc0);
    scale[0] = scale[1] = scale[2] = 1;
    *radius = 50;
    assert(sv_field_extra(component, scene, caller) == 50);
    ST32(component + 0x28, 5);
    scale[1] = -1.5f;
    *offset = 10;
    assert(sv_field_extra(component, scene, caller) == 65);
    assert(profile[0] == 110 && profile[1] == 165 && profile[2] == 220 && profile[3] == 275);
    *offset = 80;
    assert(!sv_field_extra(component, scene, caller));
    *offset = 0;
    *radius = 100;
    assert(!sv_field_extra(component, scene, caller));
    *radius = NAN;
    assert(!sv_field_extra(component, scene, caller));
    *radius = 50;
    assert(!sv_field_extra(component, scene, 0));
    strcpy(root, "ins_test");
    assert(!sv_field_extra(component, scene, caller));
    strcpy(root, "fixture");
    profile[1] = 170;
    assert(!sv_field_extra(component, scene, caller));
    profile[1] = 165;
    ST64(component + 0x308, test_base + test_size);
    assert(!sv_field_extra(component, scene, caller));
    ST64(component + 0x308, model);
    ST64(component, 0);
    assert(!sv_field_extra(component, scene, caller));
#ifdef _WIN32
    VirtualFree(guest, 0, MEM_RELEASE);
#else
    munmap(guest, test_size);
#endif
}

int main(void) {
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
