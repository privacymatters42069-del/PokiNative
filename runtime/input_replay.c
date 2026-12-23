#include <stdint.h>
#include <string.h>

#include "host.h"
#include "input_replay.h"
#include "platform/platform.h"
#include "ui/menu.h"

typedef struct {
    uint64_t ns, buttons;
    int32_t lx, ly, rx, ry;
} InputReplaySample;
_Static_assert(sizeof(InputReplaySample) == 32, "input replay sample size");

static const char replay_magic[8] = {'P', 'K', 'I', 'N', 'P', '0', '0', '1'};
static PlatMutex replay_lock = PLAT_MUTEX_INIT;
static PlatFile *file;
static int mode;   // 0 idle, 1 recording, 2 playing
static uint64_t offset, start_ns;
static int started;
static InputReplaySample current, next;
static int have_next;

static void report(const char *message) {
    rt_log("input replay: %s", message);
    menu_toast(message);
}

static void close_file(void) {
    if (file) plat_file_close(file);
    file = NULL;
    mode = 0;
    started = 0;
    have_next = 0;
}

static int write_sample(const InputReplaySample *sample) {
    if (plat_file_pwrite(file, sample, sizeof *sample, offset) != sizeof *sample) {
        close_file();
        report("Input recording failed while writing.");
        return 0;
    }
    offset += sizeof *sample;
    return 1;
}

int input_replay_record(const char *path) {
    plat_mutex_lock(&replay_lock);
    if (mode) {
        report("Stop the current recording or replay first.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    int error = 0;
    file = plat_fs_create(path, &error);
    if (!file) {
        rt_log("input replay: cannot create recording %s (error %d)", path, error);
        menu_toast("Could not create input recording.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    if (plat_file_pwrite(file, replay_magic, sizeof replay_magic, 0) != sizeof replay_magic) {
        close_file();
        report("Could not write input recording header.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    offset = sizeof replay_magic;
    mode = 1;
    started = 0;
    rt_log("input replay: recording to %s", path);
    menu_toast("Input recording started (F2 to stop).");
    plat_mutex_unlock(&replay_lock);
    return 1;
}

int input_replay_recording(void) {
    plat_mutex_lock(&replay_lock);
    int recording = mode == 1;
    plat_mutex_unlock(&replay_lock);
    return recording;
}

void input_replay_stop_recording(void) {
    plat_mutex_lock(&replay_lock);
    if (mode == 1) {
        if (!started) {
            memset(&current, 0, sizeof current);
            started = 1;
            start_ns = plat_now_ns();
            if (!write_sample(&current)) {
                plat_mutex_unlock(&replay_lock);
                return;
            }
        }
        current.ns = plat_now_ns() - start_ns;
        if (write_sample(&current)) {
            close_file();
            report("Input recording saved.");
        }
    }
    plat_mutex_unlock(&replay_lock);
}

static int read_sample(InputReplaySample *sample) {
    int64_t n = plat_file_pread(file, sample, sizeof *sample, offset);
    if (n == 0) return 0;
    if (n != sizeof *sample || sample->buttons >> 24 ||
        sample->lx < -32767 || sample->lx > 32767 || sample->ly < -32767 || sample->ly > 32767 ||
        sample->rx < -32767 || sample->rx > 32767 || sample->ry < -32767 || sample->ry > 32767) return -1;
    offset += sizeof *sample;
    return 1;
}

int input_replay_play(const char *path) {
    plat_mutex_lock(&replay_lock);
    if (mode) {
        report("Stop the current recording or replay first.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    file = plat_file_open(path);
    char magic[sizeof replay_magic];
    if (!file || plat_file_pread(file, magic, sizeof magic, 0) != sizeof magic ||
        memcmp(magic, replay_magic, sizeof magic)) {
        close_file();
        rt_log("input replay: cannot open or invalid recording: %s", path);
        menu_toast("Could not open input recording.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    offset = sizeof magic;
    if (read_sample(&current) != 1 || current.ns != 0) {
        close_file();
        report("Input recording is empty or invalid.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    int n = read_sample(&next);
    if (n != 1 || next.ns < current.ns) {
        close_file();
        report("Input recording is incomplete or invalid.");
        plat_mutex_unlock(&replay_lock);
        return 0;
    }
    have_next = 1;
    mode = 2;
    started = 0;
    rt_log("input replay: playing %s", path);
    menu_toast("Input playback started.");
    plat_mutex_unlock(&replay_lock);
    return 1;
}

void input_replay_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    plat_mutex_lock(&replay_lock);
    if (!mode) {
        plat_mutex_unlock(&replay_lock);
        return;
    }
    uint64_t now = plat_now_ns();
    int first_poll = !started;
    if (!started) {
        started = 1;
        start_ns = now;
        if (mode == 1) {
            current = (InputReplaySample){0, *buttons, *lx, *ly, *rx, *ry};
            if (!write_sample(&current)) {
                plat_mutex_unlock(&replay_lock);
                return;
            }
        }
    }
    uint64_t elapsed = now - start_ns;
    if (mode == 1) {
        InputReplaySample sample = {elapsed, *buttons, *lx, *ly, *rx, *ry};
        if (sample.buttons != current.buttons || sample.lx != current.lx || sample.ly != current.ly ||
            sample.rx != current.rx || sample.ry != current.ry || elapsed - current.ns >= 1000000000ull) {
            if (write_sample(&sample)) current = sample;
        }
    } else {
        if (!have_next) {
            close_file();
            report("Input playback finished.");
            *buttons = 0; *lx = *ly = *rx = *ry = 0;
            plat_mutex_unlock(&replay_lock);
            return;
        }
        if (!first_poll && next.ns <= elapsed) {
            current = next;
            int n = read_sample(&next);
            if (n < 0 || (n == 1 && next.ns < current.ns)) {
                close_file();
                report("Input playback stopped: invalid recording.");
                *buttons = 0; *lx = *ly = *rx = *ry = 0;
                plat_mutex_unlock(&replay_lock);
                return;
            }
            have_next = n == 1;
        }
        *buttons = current.buttons; *lx = current.lx; *ly = current.ly; *rx = current.rx; *ry = current.ry;
    }
    plat_mutex_unlock(&replay_lock);
}
