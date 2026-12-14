#include <assert.h>
#include <stdint.h>

#include "../runtime/vk_xfb_trace.h"

int main(void) {
    VkXfbTraceRange ranges[] = {{100, 20, 12, 0}, {110, 10, 4, 1}, {200, 10, 12, 0}};
    int latest;
    assert(vk_xfb_trace_matches(ranges, 3, 110, 1, &latest) == 2 && latest == 1);
    assert(vk_xfb_trace_matches(ranges, 3, 90, 11, &latest) == 1 && latest == 0);
    assert(vk_xfb_trace_matches(ranges, 3, 120, 80, &latest) == 0 && latest == -1);
    assert(vk_xfb_trace_matches(ranges, 3, 100, 0, &latest) == 0 && latest == -1);
    assert(vk_xfb_trace_overlap(UINT64_MAX - 2, 8, UINT64_MAX, 1));
    assert(!vk_xfb_trace_overlap(UINT64_MAX - 2, 8, 0, 1));

    VkXfbTraceCapture capture = {0};
    assert(vk_xfb_trace_tick(&capture, 10, 0) == XFB_TRACE_FRAME && !capture.active);
    assert(vk_xfb_trace_tick(&capture, 10, 1) == XFB_TRACE_SCHEDULED && capture.first == 11);
    assert(vk_xfb_trace_tick(&capture, 11, 1) == (XFB_TRACE_FRAME | XFB_TRACE_START) && capture.active);
    assert(vk_xfb_trace_tick(&capture, 11, 0) == 0);
    assert(vk_xfb_trace_tick(&capture, 11, 1) == XFB_TRACE_BUSY);
    assert(vk_xfb_trace_tick(&capture, 12, 1) == (XFB_TRACE_FRAME | XFB_TRACE_START) && capture.active);
    assert(vk_xfb_trace_tick(&capture, 13, 1) == (XFB_TRACE_FRAME | XFB_TRACE_FINISH) && !capture.active);
    assert(vk_xfb_trace_tick(&capture, 13, 1) == 0 && !capture.first);
    assert(vk_xfb_trace_tick(&capture, 13, 0) == 0);
    assert(vk_xfb_trace_tick(&capture, 13, 1) == XFB_TRACE_SCHEDULED && capture.first == 14);
    assert(vk_xfb_trace_tick(&capture, 16, 0) == (XFB_TRACE_FRAME | XFB_TRACE_FINISH) && !capture.active);
    return 0;
}
