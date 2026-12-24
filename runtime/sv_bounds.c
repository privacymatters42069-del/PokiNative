// Violet model bounds. The census already decodes the archive during setup.
// Gameplay only looks up path hashes and learns missing radii from live models.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

enum { CAPACITY = 16384, PROBES = 32 };
typedef struct { uint64_t hash; uint32_t bits, reserved; } Bound;
typedef struct {
    char magic[8], image[65], padding[7];
    Bound slots[CAPACITY];
} BoundsIndex;
static BoundsIndex index_data;
static char index_path[2200];
static int building;

// Keys never change. A racing reader can briefly see zero (unknown).
float sv_bound(uint64_t hash, float radius) {
    if (!hash) return 0;
    for (unsigned i = 0; i < PROBES; i++) {
        Bound *slot = &index_data.slots[(hash + i) % CAPACITY];
        uint64_t key = __atomic_load_n(&slot->hash, __ATOMIC_RELAXED);
        if (!key) {
            if (!radius) return 0;
            if (__atomic_compare_exchange_n(&slot->hash, &key, hash, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                key = hash;
        }
        if (key != hash) continue;
        uint32_t bits = __atomic_load_n(&slot->bits, __ATOMIC_RELAXED);
        if (radius > 0 && isfinite(radius)) {
            uint32_t value;
            memcpy(&value, &radius, sizeof value);
            if (bits != value) __atomic_store_n(&slot->bits, value, __ATOMIC_RELAXED);
            return radius;
        }
        memcpy(&radius, &bits, sizeof radius);
        return isfinite(radius) && radius > 0 ? radius : 0;
    }
    return 0;
}

void sv_bounds_init(const char *dir, const char *image, int census, int mods) {
    if (mods || strlen(image) != 64) return;
    int n = snprintf(index_path, sizeof index_path, "%s/field-bounds.bin", dir);
    if (n < 0 || n >= (int)sizeof index_path) return;
    memcpy(index_data.magic, "SVBOUND1", 8);
    memcpy(index_data.image, image, 65);
    building = census;
    if (census || plat_file_size(index_path) != sizeof index_data) return;
    uint64_t size = 0;
    uint8_t *data = plat_file_read(index_path, &size);
    if (data && size == sizeof index_data && !memcmp(data, &index_data, offsetof(BoundsIndex, slots)))
        memcpy(&index_data, data, sizeof index_data);
    free(data);
}

void sv_bounds_save(void) {
    if (building && !plat_file_write_atomic(index_path, &index_data, sizeof index_data))
        rt_log("field bounds: cannot write index; learning from loaded props instead");
}
