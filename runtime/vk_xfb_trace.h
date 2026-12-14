// Bounded transform-feedback range tracking for the opt-in motion diagnostic.
#pragma once
#include <stdint.h>

typedef struct {
    uint64_t address, size;
    uint32_t stride, buffer;
} VkXfbTraceRange;

typedef struct {
    uint64_t frame, first;
    int key, active;
} VkXfbTraceCapture;

enum {
    XFB_TRACE_FRAME = 1, XFB_TRACE_START = 2, XFB_TRACE_FINISH = 4,
    XFB_TRACE_SCHEDULED = 8, XFB_TRACE_BUSY = 16
};

static inline int vk_xfb_trace_tick(VkXfbTraceCapture *capture, uint64_t frame, int key) {
    int events = 0;
    if (frame != capture->frame) {
        events |= XFB_TRACE_FRAME;
        capture->frame = frame;
        capture->active = capture->first && frame >= capture->first && frame - capture->first < 2;
        if (capture->first && frame > capture->first && frame - capture->first >= 2) {
            capture->first = 0;
            events |= XFB_TRACE_FINISH;
        }
        if (capture->active) events |= XFB_TRACE_START;
    }
    if (key && !capture->key) {
        if (capture->first) events |= XFB_TRACE_BUSY;
        else capture->first = frame + 1, events |= XFB_TRACE_SCHEDULED;
    }
    capture->key = key;
    return events;
}

static inline int vk_xfb_trace_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) {
    if (!an || !bn) return 0;
    return a <= b ? b - a < an : a - b < bn;
}

static inline int vk_xfb_trace_matches(const VkXfbTraceRange *ranges, int count,
                                       uint64_t address, uint64_t size, int *latest) {
    int matches = 0;
    *latest = -1;
    for (int i = 0; i < count; i++) {
        if (!vk_xfb_trace_overlap(address, size, ranges[i].address, ranges[i].size)) continue;
        *latest = i;
        matches++;
    }
    return matches;
}
