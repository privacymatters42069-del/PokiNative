#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../runtime/input_replay.c"

struct PlatFile { int unused; };
static struct PlatFile memory_file;
static unsigned char data[4096];
static size_t data_size;
static uint64_t clock_ns;
static int exists, fail_write;
static char last_notice[192];

void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return clock_ns; }
void rt_log(const char *fmt, ...) { (void)fmt; }
void menu_toast(const char *text) { snprintf(last_notice, sizeof last_notice, "%s", text); }
PlatFile *plat_fs_create(const char *path, int *err) {
    (void)path;
    if (exists) { if (err) *err = PLAT_FS_EXISTS; return NULL; }
    exists = 1;
    data_size = 0;
    return &memory_file;
}
PlatFile *plat_file_open(const char *path) { (void)path; return exists ? &memory_file : NULL; }
void plat_file_close(PlatFile *f) { (void)f; }
int64_t plat_file_pwrite(PlatFile *f, const void *buf, uint32_t n, uint64_t off) {
    (void)f;
    if (fail_write || off + n > sizeof data) return -1;
    memcpy(data + off, buf, n);
    if (off + n > data_size) data_size = (size_t)(off + n);
    return n;
}
int64_t plat_file_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    (void)f;
    if (off >= data_size) return 0;
    if (n > data_size - off) n = (uint32_t)(data_size - off);
    memcpy(buf, data + off, n);
    return n;
}

static void poll(uint64_t *b, int32_t *x) {
    int32_t ly = 0, rx = 0, ry = 0;
    input_replay_poll(b, x, &ly, &rx, &ry);
    assert(!ly && !rx && !ry);
}

int main(void) {
    uint64_t b = 1;
    int32_t x = 123;
    clock_ns = 100;
    assert(input_replay_record("test"));
    poll(&b, &x);
    clock_ns += 500000000;
    b = 2; x = 456;
    poll(&b, &x);
    clock_ns += 1500000000;
    poll(&b, &x);
    clock_ns += 1000000000;
    input_replay_stop_recording();
    assert(!input_replay_recording());
    assert(data_size == sizeof replay_magic + 4 * sizeof(InputReplaySample));
    assert(!input_replay_record("test"));
    assert(data_size == sizeof replay_magic + 4 * sizeof(InputReplaySample));

    clock_ns = 9000000000ull;
    assert(input_replay_play("test"));
    b = 99; x = 999;
    poll(&b, &x);
    assert(b == 1 && x == 123);
    clock_ns += 499999999;
    b = 99; x = 999;
    poll(&b, &x);
    assert(b == 1 && x == 123);
    clock_ns++;
    poll(&b, &x);
    assert(b == 2 && x == 456);
    clock_ns += 2500000000ull;
    poll(&b, &x);
    assert(b == 2 && x == 456);
    poll(&b, &x);
    assert(b == 2 && x == 456);
    poll(&b, &x);
    assert(b == 0 && x == 0 && strstr(last_notice, "finished"));
    b = 99; x = 999;
    poll(&b, &x);
    assert(b == 99 && x == 999);

    data_size--;
    assert(input_replay_play("test"));
    poll(&b, &x);
    clock_ns += 4000000000ull;
    poll(&b, &x);
    poll(&b, &x);
    assert(!b && !x && strstr(last_notice, "invalid"));
    data[0] = 0;
    assert(!input_replay_play("test"));
    exists = 0;
    assert(input_replay_record("test"));
    fail_write = 1;
    poll(&b, &x);
    assert(!input_replay_recording() && strstr(last_notice, "failed"));
    fail_write = 0;
    exists = 0;
    clock_ns = 12000000000ull;
    assert(input_replay_record("test"));
    input_replay_stop_recording();
    assert(input_replay_play("test"));
    b = 99; x = 999;
    poll(&b, &x);
    assert(!b && !x);
    poll(&b, &x);
    poll(&b, &x);
    assert(!b && !x && strstr(last_notice, "finished"));

    exists = 0;
    clock_ns = 20000000000ull;
    assert(input_replay_record("test"));
    b = 0; x = 0;
    poll(&b, &x);
    clock_ns += 10;
    b = 1;
    poll(&b, &x);
    clock_ns += 10;
    b = 0;
    poll(&b, &x);
    clock_ns += 10;
    input_replay_stop_recording();
    assert(input_replay_play("test"));
    b = 99;
    poll(&b, &x);
    assert(b == 0);
    clock_ns += 100;
    poll(&b, &x);
    assert(b == 1);
    poll(&b, &x);
    assert(b == 0);
    poll(&b, &x);
    poll(&b, &x);
    assert(strstr(last_notice, "finished"));
    puts("input replay tests passed");
    return 0;
}
