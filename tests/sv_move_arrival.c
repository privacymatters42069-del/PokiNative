#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "../runtime/sv_move_arrival.c"

static uint8_t *memory;
static uint64_t clock_ns;
static int allow_write = 1;

int plat_mem_read(uint64_t addr, void *out, size_t size) {
    uint64_t start = (uint64_t)(uintptr_t)memory;
    if (addr < start || addr - start > 4096 || size > 4096 - (addr - start)) return 0;
    memcpy(out, (void *)(uintptr_t)addr, size);
    return 1;
}
uint32_t mem_query(uint64_t addr, RtMemoryInfo *info) {
    (void)addr;
    *info = (RtMemoryInfo){.base = (uint64_t)(uintptr_t)memory, .size = 4096, .perm = allow_write ? 3 : 1};
    return 0;
}
void mem_thaw(uint64_t addr, uint64_t size) { (void)addr; (void)size; }
uint64_t plat_now_ns(void) { return clock_ns; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) { (void)fmt; }
int rt_patch_set(const char *name) { (void)name; return -1; }
int rt_patch_enabled(int set) { (void)set; return 0; }
void *rt_patch_page(void) { return NULL; }
const RtLoaded *ldr_module(int i) { (void)i; return NULL; }
void rt_register_host(uint64_t addr, GuestFn fn) { (void)addr; (void)fn; }

static void put64(size_t off, uint64_t value) { memcpy(memory + off, &value, sizeof value); }
static void put32(size_t off, uint32_t value) { memcpy(memory + off, &value, sizeof value); }
static uint64_t ptr(size_t off) { return (uint64_t)(uintptr_t)(memory + off); }

static double step(Cpu *cpu, int pc, double distance) {
    put64(0x120, ptr(0x500) + 4ull * (pc + 1));
    memcpy(memory + 0x600, &distance, sizeof distance);
    clock_ns += 16000000;
    cpu->x[0] = 1;
    cpu->x[30] = 0;
    host_move_arrival(cpu);
    assert(cpu->x[0] == cpu->x[19]);
    assert(cpu->x[30] == base + HOOK_SITE - 4);
    memcpy(&distance, memory + 0x600, sizeof distance);
    return distance;
}

int main(void) {
#ifdef _WIN32
    memory = VirtualAlloc((void *)(uintptr_t)0x300000000ull, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(memory);
#else
    memory = mmap((void *)(uintptr_t)0x300000000ull, 4096, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
#endif
    assert((uint64_t)(uintptr_t)memory + 4096 < RT_ADDRESS_LIMIT);
    base = 0x7000000000ull;
    Cpu cpu = {0};
    cpu.x[19] = ptr(0x10);
    cpu.x[22] = ptr(0x80);
    cpu.x[24] = base + DISTANCE_FN;
    put64(0x20, ptr(0x610));
    put64(0x90, ptr(0x100));
    put64(0x100, ptr(0x200));
    put64(0x200, ptr(0x300));
    put64(0x318, ptr(0x400));
    put32(0x418, WALK_SIZE);
    put32(0x42c, WALK_LINE);
    put64(0x440, ptr(0x500));
    memory[0x608] = 0x13;

    assert(step(&cpu, 175, 0.06) == 0.06);
    assert(step(&cpu, 175, 0.0357) == 0.0357);
    assert(step(&cpu, 175, 0.04) == 0.0);
    assert(step(&cpu, 175, 0.041) == 0.041);
    memset(slots, 0, sizeof slots);
    assert(step(&cpu, 34, 0.3) == 0.3);
    assert(step(&cpu, 34, 0.2) == 0.2);
    assert(step(&cpu, 34, 0.1) == 0.1);
    assert(step(&cpu, 34, 0.01) == 0.01);
    memset(slots, 0, sizeof slots);
    assert(step(&cpu, 175, 0.6) == 0.6);
    assert(step(&cpu, 175, 0.7) == 0.7);
    assert(step(&cpu, 175, 0.05) == 0.05);
    assert(step(&cpu, 20, 0.08) == 0.08);
    clock_ns += 250000000;
    assert(step(&cpu, 175, 0.08) == 0.08);
    allow_write = 0;
    assert(step(&cpu, 175, 0.09) == 0.09);
    allow_write = 1;
    cpu.x[24]++;
    assert(step(&cpu, 175, 0.1) == 0.1);
    cpu.x[24]--;
    memory[0x608] = 0;
    assert(step(&cpu, 175, 0.11) == 0.11);
    memory[0x608] = 0x13;
    memset(slots, 0, sizeof slots);
    put32(0x42c, WALK_LINE + 1);
    assert(step(&cpu, 175, 0.04) == 0.04);
    put32(0x42c, WALK_LINE);
    assert(step(&cpu, 175, 0.05) == 0.05);
    assert(step(&cpu, 175, 0.06) == 0.0);
    memset(slots, 0, sizeof slots);
    assert(step(&cpu, 175, 0.04) == 0.04);
    cpu.x[19] = ptr(0x30);
    put64(0x40, ptr(0x610));
    assert(step(&cpu, 175, 0.05) == 0.05);
    cpu.x[19] = ptr(0x10);
    assert(step(&cpu, 175, 0.06) == 0.0);
#ifdef _WIN32
    assert(VirtualFree(memory, 0, MEM_RELEASE));
#else
    assert(!munmap(memory, 4096));
#endif
    return 0;
}
