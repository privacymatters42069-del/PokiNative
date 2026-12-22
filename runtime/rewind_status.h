#pragma once

#include <stdint.h>
#include <stdio.h>

#define RW_LABEL "Experimental savestate: "
enum { RW_IDLE, RW_CAPTURING, RW_RESTORING, RW_WRITING, RW_CHECKING, RW_STALLED };

typedef struct {
    int phase;
    uint64_t start_ms, second;
} RwStatus;

static inline int rw_status_tick(RwStatus *status, int phase, uint64_t now_ms, char *line, size_t size) {
    static const char *const messages[] = {
        "", "Pausing game", "Restoring game", "Saving to disk", "Checking files",
        "Waiting for game to resume"
    };
    if (phase <= RW_IDLE || phase > RW_STALLED) {
        status->phase = RW_IDLE;
        return 0;
    }
    if (phase != status->phase) {
        status->phase = phase;
        status->start_ms = now_ms;
    } else if ((now_ms - status->start_ms) / 1000 == status->second) {
        return 0;
    }
    status->second = (now_ms - status->start_ms) / 1000;
    snprintf(line, size, RW_LABEL "%s%.*s", messages[phase], 1 + (int)(status->second % 3), "...");
    return 1;
}
