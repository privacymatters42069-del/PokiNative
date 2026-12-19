// Bounded, session-local vertex-buffer groups for the opt-in draw diagnostic.
#pragma once
#include <stdint.h>

#define VK_MESH_PROBE_MAX 256

typedef struct {
    uint64_t address[VK_MESH_PROBE_MAX];
    int count, selected, key;
} VkMeshProbe;

static inline int vk_mesh_probe_add(VkMeshProbe *p, uint64_t address) {
    if (!address) return -1;
    for (int i = 0; i < p->count; i++)
        if (p->address[i] == address) return i;
    if (p->count == VK_MESH_PROBE_MAX) return -1;
    p->address[p->count] = address;
    return p->count++;
}

static inline int vk_mesh_probe_step(VkMeshProbe *p, int key) {
    int pressed = key && !p->key;
    p->key = key;
    if (!pressed || !p->count) return 0;
    p->selected = (p->selected + 1) % p->count;
    return 1;
}

static inline int vk_mesh_probe_selected(const VkMeshProbe *p, uint64_t address) {
    return p->selected >= 0 && p->selected < p->count && p->address[p->selected] == address;
}
