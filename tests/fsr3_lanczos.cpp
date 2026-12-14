#include <cassert>
#include <cmath>

#include "../runtime/third_party/fsr3/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp"

int main() {
    assert(lanczos2(0.0f) == 1.0f);
    assert(std::fabs(lanczos2(0.5f) - 0.573159f) < 0.0001f);
    assert(std::fabs(lanczos2(-0.5f) - lanczos2(0.5f)) < 0.0001f);
    assert(std::fabs(lanczos2(1.0f)) < 0.0001f);
}
