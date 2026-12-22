#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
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

int main(void) {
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
