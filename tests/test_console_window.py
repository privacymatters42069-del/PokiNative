"""Exercise the Windows console visibility policy without opening a real window."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <windows.h>
#include <stdarg.h>
#include <string.h>

static int visible = 1, present = 1, count = 1, log_enabled = 1, file_available = 1, errors, fail_show;
static HWND mock_console(void) { return present ? (HWND)1 : NULL; }
static BOOL mock_visible(HWND window) { (void)window; return visible; }
static DWORD mock_processes(LPDWORD processes, DWORD capacity) {
    (void)processes; (void)capacity; return count;
}
static BOOL mock_show(HWND window, int command) {
    (void)window;
    if (!fail_show) visible = command != SW_HIDE;
    return TRUE;
}

#define GetConsoleWindow mock_console
#define IsWindowVisible mock_visible
#define GetConsoleProcessList mock_processes
#define ShowWindow mock_show
#include "platform/win32.c"

int cfg_bool(const char *name) { (void)name; return log_enabled; }
const char *rt_log_path(void) { return file_available ? "log" : NULL; }
void rt_log(const char *fmt, ...) { (void)fmt; }
void rt_log_force(const char *fmt, ...) { (void)fmt; errors++; }

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
int main(void) {
    count = 2;
    plat_console_hide(1);
    CHECK(visible && errors == 1);
    plat_console_hide(0);
    CHECK(visible);
    count = 1;
    file_available = 0;
    plat_console_hide(1);
    CHECK(visible && errors == 2);
    file_available = 1;
    fail_show = 1;
    plat_console_hide(1);
    CHECK(visible && errors == 3);
    fail_show = 0;
    plat_console_hide(1);
    CHECK(!visible);
    fail_show = 1;
    plat_console_hide(0);
    CHECK(!visible && errors == 4);
    fail_show = 0;
    plat_console_hide(0);
    CHECK(visible);
    log_enabled = 0;
    file_available = 0;
    plat_console_hide(1);
    CHECK(!visible);
    plat_console_hide(0);
    CHECK(visible);
    visible = 0;
    plat_console_hide(1);
    plat_console_hide(0);
    CHECK(!visible);
    present = 0;
    plat_console_hide(1);
    CHECK(!visible && errors == 4);
    return 0;
}
'''


class ConsoleWindowTests(unittest.TestCase):
    @unittest.skipUnless(os.name == "nt", "Windows console policy")
    def test_visibility_policy(self):
        compiler = shutil.which("clang")
        if not compiler:
            self.skipTest("clang is not available")
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / "console_test.c"
            executable = directory / "console_test.exe"
            source.write_text(HARNESS, encoding="utf-8")
            subprocess.run(
                [compiler, "-std=c11", "-O1", "-ffunction-sections", "-fdata-sections",
                 "-I", str(ROOT / "runtime"), str(source), "-Wl,--gc-sections", "-lbcrypt",
                 "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], capture_output=True, check=True)


if __name__ == "__main__":
    unittest.main()
