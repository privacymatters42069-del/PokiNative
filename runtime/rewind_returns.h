#pragma once

#include "cpu.h"

static GuestFn cv_return_site(uint64_t pc) {
#ifdef _WIN32
    __attribute__((section(".rewind$a"), used)) static const RewindReturn start[1];
    __attribute__((section(".rewind$z"), used)) static const RewindReturn stop[1];
    const RewindReturn *first = start + 1, *last = stop;
    __asm__("" : "+r"(first), "+r"(last));
    for (const RewindReturn *r = first; r < last; ++r)
        if (r->pc == pc) return r->fn;
#elif defined(__linux__)
    extern const RewindReturn __start_rewind_returns[] __attribute__((weak));
    extern const RewindReturn __stop_rewind_returns[] __attribute__((weak));
    for (const RewindReturn *r = __start_rewind_returns; r && r != __stop_rewind_returns; ++r)
        if (r->pc == pc) return r->fn;
#endif
    return NULL;
}
