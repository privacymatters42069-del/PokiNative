#include <assert.h>
#include <stdint.h>

#include "../runtime/vk_fsr3_pacing.h"

int main(void) {
    const uint64_t ms = 1000000;
    uint64_t generated = 1033333333;
    uint64_t original = vk_fsr3_real_present_time(1000 * ms, 1033333333, generated);
    assert(original - generated == 16666666);
    generated = 1066666666;
    assert(generated - original == 16666667);

    generated = 1016666667;
    original = vk_fsr3_real_present_time(1000 * ms, 1016666667, generated);
    assert(original - generated == 8333333);
    generated = 1033333334;
    assert(generated - original == 8333334);

    assert(vk_fsr3_real_present_time(1000 * ms, 1033 * ms, 1040 * ms) == 1056500000);
    assert(vk_fsr3_real_present_time(0, 1000 * ms, 990 * ms) == 1000 * ms);
    assert(vk_fsr3_real_present_time(1000 * ms, 1200 * ms, 1201 * ms) == 1201 * ms);
    assert(vk_fsr3_real_present_time(1000 * ms, 999 * ms, 1001 * ms) == 1001 * ms);
    assert(vk_fsr3_real_present_time(1000 * ms, 1033 * ms, UINT64_MAX - 1) == UINT64_MAX);
    return 0;
}
