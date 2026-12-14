#pragma once
#include <stdint.h>

static inline uint64_t vk_fsr3_real_present_time(uint64_t previous_at, uint64_t game_at, uint64_t generated_at) {
    if (!previous_at || game_at <= previous_at || game_at - previous_at > 100000000ull)
        return game_at > generated_at ? game_at : generated_at;
    uint64_t half = (game_at - previous_at) / 2;
    uint64_t paced = generated_at > UINT64_MAX - half ? UINT64_MAX : generated_at + half;
    return game_at > paced ? game_at : paced;
}
