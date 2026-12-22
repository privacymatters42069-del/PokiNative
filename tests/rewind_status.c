#include <assert.h>
#include <string.h>
#include "../runtime/rewind_status.h"

int main(void) {
    RwStatus status = {0};
    char text[192];
    assert(!rw_status_tick(&status, RW_IDLE, 0, text, sizeof text));
    assert(rw_status_tick(&status, RW_CHECKING, 100, text, sizeof text));
    assert(!strcmp(text, "Experimental savestate: Checking files."));
    assert(!rw_status_tick(&status, RW_CHECKING, 1099, text, sizeof text));
    assert(rw_status_tick(&status, RW_CHECKING, 1100, text, sizeof text));
    assert(strstr(text, "files..") && !strstr(text, "..."));
    assert(rw_status_tick(&status, RW_CHECKING, 2100, text, sizeof text));
    assert(strstr(text, "files..."));
    assert(rw_status_tick(&status, RW_CHECKING, 3100, text, sizeof text));
    assert(!strcmp(text, "Experimental savestate: Checking files."));
    assert(rw_status_tick(&status, RW_RESTORING, 3150, text, sizeof text));
    assert(!strcmp(text, "Experimental savestate: Restoring game."));
    assert(!rw_status_tick(&status, RW_IDLE, 3200, text, sizeof text));
    assert(rw_status_tick(&status, RW_RESTORING, 3300, text, sizeof text));
    assert(rw_status_tick(&status, RW_CAPTURING, 3350, text, sizeof text));
    assert(rw_status_tick(&status, RW_WRITING, 3400, text, sizeof text));
    assert(!rw_status_tick(&status, -1, 3500, text, sizeof text));
}
