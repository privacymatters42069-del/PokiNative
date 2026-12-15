// Adapted from PokeV-Recomp 9f0148ca8d4155b93014aa085b172e6abfaae863.
// MIT, Copyright (c) 2026 Peiikai; see licenses/LICENSE-PokeV-Recomp.
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

#define HOOK_SITE 0x27b08ull
#define DISTANCE_FN 0xb41690ull
#define PAGE_HOST 0xf70
#define WALK_LINE 183577u
#define WALK_SIZE 307u
#define SLOT_COUNT 32

static uint64_t base;
static PlatMutex lock = PLAT_MUTEX_INIT;
static struct { uint64_t state, time; double distance; } slots[SLOT_COUNT];

static int read_guest(uint64_t addr, void *out, size_t size) {
    return addr && addr < RT_ADDRESS_LIMIT && size <= RT_ADDRESS_LIMIT - addr &&
           plat_mem_read(addr, out, size);
}

static int read64(uint64_t addr, uint64_t *value) {
    return read_guest(addr, value, sizeof *value);
}

static int writable(uint64_t addr, size_t size) {
    RtMemoryInfo info;
    return addr && addr < RT_ADDRESS_LIMIT && size <= RT_ADDRESS_LIMIT - addr &&
           !mem_query(addr, &info) && addr >= info.base && size <= info.size &&
           addr - info.base <= info.size - size && (info.perm & 3u) == 3u;
}

static void host_move_arrival(Cpu *c) {
    uint64_t L = c->x[19], ci = c->x[22], fn = c->x[24], n = c->x[0];
    // The added BL replaces a MOV; restore both that MOV and the preceding BLR's link.
    c->x[0] = L;
    c->x[30] = base + HOOK_SITE - 4;
    if (fn != base + DISTANCE_FN || (uint32_t)n != 1) return;

    uint64_t prev, value, closure, proto, savedpc, code, top;
    uint16_t status;
    uint32_t line, size;
    if (!read64(ci + 0x10, &prev) || !prev ||
        !read_guest(prev + 0x3e, &status, sizeof status) || (status & 2) ||
        !read64(prev, &value) || !read64(value, &closure) || !read64(closure + 0x18, &proto) ||
        !read_guest(proto + 0x2c, &line, sizeof line) ||
        !read_guest(proto + 0x18, &size, sizeof size) || line != WALK_LINE || size != WALK_SIZE ||
        !read64(prev + 0x20, &savedpc) || !read64(proto + 0x40, &code) ||
        (savedpc != code + 4ull * 35 && savedpc != code + 4ull * 176) ||
        !read64(L + 0x10, &top) || top < 16) return;

    uint8_t tag;
    double distance;
    uint64_t result = top - 16;
    if (!read_guest(result + 8, &tag, sizeof tag) || tag != 0x13 ||
        !read_guest(result, &distance, sizeof distance) || !(distance >= 0.0)) return;
    uint64_t now = plat_now_ns();
    int passed = 0, chosen = -1, free_slot = -1, oldest = 0;
    double last = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < SLOT_COUNT; i++) {
        if (slots[i].state == L) { chosen = i; break; }
        if (!slots[i].state && free_slot < 0) free_slot = i;
        if (slots[i].time < slots[oldest].time) oldest = i;
    }
    if (chosen >= 0 && now >= slots[chosen].time && now - slots[chosen].time < 250000000ull) {
        last = slots[chosen].distance;
        passed = last <= 0.5 && distance <= 0.5 && distance > last;
    }
    if (chosen < 0) chosen = free_slot >= 0 ? free_slot : oldest;
    slots[chosen].state = passed ? 0 : L;
    slots[chosen].distance = distance;
    slots[chosen].time = now;
    plat_mutex_unlock(&lock);
    if (passed) {
        if (!writable(result, sizeof distance)) {
            rt_log("scripted walk: cannot write Lua result at %#llx", (unsigned long long)result);
            return;
        }
        double zero = 0;
        mem_thaw(result, sizeof zero);
        memcpy((void *)(uintptr_t)result, &zero, sizeof zero);
        rt_log("scripted walk: passed target (%.4f -> %.4f); arriving", last, distance);
    }
}

void sv_move_arrival_init(void) {
    if (rt_patch_set("move_arrival") < 0 || !rt_patch_page()) return;
    base = ldr_module(0)->base;
    rt_register_host((uint64_t)(uintptr_t)rt_patch_page() + PAGE_HOST, host_move_arrival);
    if (rt_patch_enabled(rt_patch_set("move_arrival")))
        rt_log("scripted walk: arrival correction on (TOTK_MOVE_ARRIVAL=0 turns it off)");
}
