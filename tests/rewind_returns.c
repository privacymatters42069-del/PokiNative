#include <assert.h>
#include "../runtime/rewind_returns.h"

static void first(Cpu *c) { c->x[0] = 123; }
static void second(Cpu *c) { c->x[0] = 456; }
#ifdef _WIN32
#define RETURN_SECTION ".rewind$m"
#else
#define RETURN_SECTION "rewind_returns"
#endif
__attribute__((used, section(RETURN_SECTION), aligned(8)))
static const RewindReturn a = {0x1234, first};
__attribute__((used, section(RETURN_SECTION), aligned(8)))
static const RewindReturn b = {0x5678, second};

int main(void) {
    Cpu c = {0};
    GuestFn f = cv_return_site(0x1234);
    assert(f);
    f(&c);
    assert(c.x[0] == 123);
    assert(cv_return_site(0x5678) == second);
    assert(!cv_return_site(0x9999));
    return 0;
}
