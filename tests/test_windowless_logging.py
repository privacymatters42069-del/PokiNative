"""Exercise the real Windows log writer without a console or game files."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent

MAIN = r'''
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

static int enabled = 1;
int cfg_bool(const char *name) { (void)name; return enabled; }
unsigned cfg_version(void) { return 0; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int plat_stderr_path(char *out, size_t cap) { (void)out; (void)cap; return 0; }
int plat_exe_path(char *out, size_t cap) { return GetModuleFileNameA(NULL, out, (DWORD)cap); }
void plat_file_mkdir_p(const char *path) { CreateDirectoryA(path, NULL); }
int plat_file_exists(const char *path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }
int plat_file_replace(const char *from, const char *to) { return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING); }
PlatAppend *plat_append_open(const char *path) { return (PlatAppend *)fopen(path, "wb"); }
int plat_append_write(PlatAppend *file, const void *data, size_t n) {
    FILE *f = (FILE *)file;
    int ok = fwrite(data, 1, n, f) == n;
    fflush(f);
    return ok;
}
void plat_console_log_failure(void) {
    FILE *f = fopen("warning.txt", "w");
    if (!f) return;
    fputs("warning", f);
    fclose(f);
}
'''

TEST_MAIN = r'''
int main(int argc, char **argv) {
    if (GetConsoleWindow()) return 1;
    enabled = argc < 2 || strcmp(argv[1], "off");
    log_config_init();
    log_open(1);
    rt_log("windowless logging test");
    return 0;
}
'''


@unittest.skipUnless(os.name == "nt", "Windows windowless logging")
class WindowlessLoggingTests(unittest.TestCase):
    def test_logging_and_open_failure_without_console(self):
        zig = os.environ.get("POKINATIVE_TEST_ZIG")
        compiler = [zig, "cc", "-target", "x86_64-windows-gnu"] if zig else [shutil.which("clang")]
        if not compiler[0]:
            self.skipTest("clang or POKINATIVE_TEST_ZIG is required")
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            main = directory / "main_test.c"
            executable = directory / "game.exe"
            source = (ROOT / "runtime" / "main.c").read_text(encoding="utf-8")
            logging = source[source.index("// When enabled, a game run"):source.index("// TOTK_PROCESS_PRIORITY=")]
            main.write_text(MAIN + logging + TEST_MAIN, encoding="utf-8")
            subprocess.run(
                compiler + ["-std=c11", "-O1", "-I", str(ROOT / "runtime"), str(main),
                            "-o", str(executable)],
                check=True,
            )
            env = os.environ.copy()
            env["POKINATIVE_WINDOWLESS"] = "1"
            def run(*args):
                subprocess.run([str(executable), *args], cwd=directory, env=env,
                               creationflags=subprocess.CREATE_NO_WINDOW, check=True)
            run("off")
            self.assertFalse((directory / "logs").exists())
            run()
            log = directory / "logs" / "pokinative.log"
            self.assertIn("windowless logging test", log.read_text(encoding="utf-8"))
            log.unlink()
            (directory / "logs").rmdir()
            (directory / "logs").write_text("not a directory", encoding="utf-8")
            run()
            self.assertEqual((directory / "warning.txt").read_text(encoding="utf-8"), "warning")


if __name__ == "__main__":
    unittest.main()
