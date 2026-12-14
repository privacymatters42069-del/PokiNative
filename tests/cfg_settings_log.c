#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/cfg.c"

static char output[32768];
static size_t used;

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(output + used, sizeof output - used, fmt, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof output - used) used += (size_t)n;
    if (used + 1 < sizeof output) output[used++] = '\n', output[used] = 0;
}

void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint8_t *plat_file_read(const char *path, uint64_t *size) { (void)path; (void)size; abort(); }
int plat_file_exists(const char *path) { (void)path; abort(); }
int64_t plat_file_size(const char *path) { (void)path; abort(); }
int plat_file_write_atomic(const char *path, const void *data, size_t n) { (void)path; (void)data; (void)n; abort(); }
int plat_exe_path(char *out, size_t cap) { (void)out; (void)cap; abort(); }
void sysinfo_log_host(void) { abort(); }

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "settings log check failed at line %d\n", __LINE__); return 1; } } while (0)

int main(void) {
#ifdef _WIN32
    _putenv_s("TOTK_FPS_LIMIT", "");
    _putenv_s("TOTK_SHADOW_RES", "");
    _putenv_s("TOTK_OUTPUT_RES", "");
    _putenv_s("TOTK_VK_PRESENT", "");
    _putenv_s("TOTK_LOGGING", "");
#else
    unsetenv("TOTK_FPS_LIMIT");
    unsetenv("TOTK_SHADOW_RES");
    unsetenv("TOTK_OUTPUT_RES");
    unsetenv("TOTK_VK_PRESENT");
    unsetenv("TOTK_LOGGING");
#endif
    profile = 0;
    settings_log_ready = 1;
    log_settings_snapshot();
    CHECK(strstr(output, "FPS_LIMIT = 60 (default; matches default; default 60; live)"));
    CHECK(strstr(output, "SHADOW_RES = 0 (default; matches default; default 0; restart required"));
    CHECK(strstr(output, "OUTPUT_RES = 1920x1080 (default; matches default"));
    used = 0; output[0] = 0;
    cfg_set("TOTK_SHADOW_RES", "2048");
    CHECK(strstr(output, "changed SHADOW_RES = 2048 (config/menu; differs from default; default 0; restart required"));
    used = 0; output[0] = 0;
    cfg_set("TOTK_SHADOW_RES", "2048");
    CHECK(!*output);
    const char *key = "SHADOW_RES";
    CHECK(cfg_reset(&key, 1) == 1);
    CHECK(strstr(output, "reset SHADOW_RES = 0 (default; matches default"));
    profile = 1;
    used = 0; output[0] = 0;
    log_setting("FPS_LIMIT", "snapshot");
    CHECK(strstr(output, "FPS_LIMIT = 40 (Steam Deck profile; matches default; default 40; live)"));
    used = 0; output[0] = 0;
    log_setting("VK_PRESENT", "snapshot");
    CHECK(strstr(output, "VK_PRESENT = mailbox (Steam Deck profile; matches default"));
#ifdef _WIN32
    _putenv_s("TOTK_FPS_LIMIT", "60");
#else
    setenv("TOTK_FPS_LIMIT", "60", 1);
#endif
    used = 0; output[0] = 0;
    log_setting("FPS_LIMIT", "snapshot");
    CHECK(strstr(output, "FPS_LIMIT = 60 (environment; differs from default; default 40; live)"));
    cfg_set("TOTK_LOGGING", "0");
    used = 0; output[0] = 0;
    key = "LOGGING";
    CHECK(cfg_reset(&key, 1) == 1);
    CHECK(strstr(output, "settings: startup/current configuration"));
    puts("settings log checks passed");
    return 0;
}
