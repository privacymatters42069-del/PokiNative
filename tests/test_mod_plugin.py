import errno
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import mod_plugin


class Done:
    returncode = 0

    def __init__(self, stdout=""):
        self.stdout = stdout


def windows_text_defaults():
    """io as on Windows: text files default to the locale's codec (cp1252) and write "\\n" as CRLF."""
    text_encoding, real_open = io.text_encoding, io.open

    def win_open(file, mode="r", buffering=-1, encoding=None, errors=None, newline=None, *args, **kw):
        if "b" not in mode and newline is None:
            newline = "\r\n"
        return real_open(file, mode, buffering, encoding, errors, newline, *args, **kw)
    return (patch("io.text_encoding", lambda e, *a: "cp1252" if e is None else text_encoding(e, *a)),
            patch("io.open", win_open))


class ModPluginLinuxTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def test_running_linux_executable_counts_as_locked(self):
        exe = self.dir / "pokinative"
        exe.write_bytes(b"")
        busy = OSError(errno.ETXTBSY, "Text file busy")
        with patch("builtins.open", side_effect=busy):
            self.assertTrue(mod_plugin.locked(exe))

    def test_linux_build_uses_the_toolchain_of_setup_build(self):
        zig = self.dir / "zig"
        zig.write_bytes(b"")
        calls = []
        with patch.object(mod_plugin, "WIN", False), patch.object(mod_plugin, "EXE", "pokinative"), \
                patch.object(mod_plugin.setup_build, "ZIG", zig), \
                patch.object(mod_plugin, "locked", return_value=False), \
                patch.object(mod_plugin, "included_sources", return_value=[]), \
                patch.object(mod_plugin, "run", side_effect=lambda cmd, **kw: calls.append((cmd, kw))):
            exe = mod_plugin.build()
        cmd, kw = calls[0]
        self.assertEqual(exe.name, "pokinative")
        args = [str(c) for c in cmd]
        for flag, value in (("--toolchain", mod_plugin.setup_build.PORTABLE),
                            ("--ninja", mod_plugin.setup_build.PORTABLE / "bin" / "ninja"),
                            ("--deps", mod_plugin.setup_build.PORTABLE_DEPS)):
            self.assertEqual(args[args.index(flag) + 1], str(value))
        self.assertEqual(kw["env"]["POKINATIVE_PORTABLE_ZIG"], "1")
        self.assertNotIn("POKINATIVE_UCRT", kw["env"])
        self.assertNotIn("POKINATIVE_LINUX_PREFIX", kw["env"])

    def test_linux_build_without_zig_uses_the_system_compiler_with_toolchain_linux(self):
        calls = []
        with patch.object(mod_plugin, "WIN", False), patch.object(mod_plugin, "EXE", "pokinative"), \
                patch.object(mod_plugin.setup_build, "ZIG", self.dir / "no-zig"), \
                patch.dict(os.environ, {"POKINATIVE_UCRT": "x", "POKINATIVE_PORTABLE_ZIG": "1"}), \
                patch.object(mod_plugin, "locked", return_value=False), \
                patch.object(mod_plugin, "included_sources", return_value=[]), \
                patch.object(mod_plugin, "run", side_effect=lambda cmd, **kw: calls.append((cmd, kw))):
            mod_plugin.build()
        cmd, kw = calls[0]
        self.assertNotIn("--toolchain", [str(c) for c in cmd])
        self.assertEqual(kw["env"]["POKINATIVE_LINUX_PREFIX"], str(mod_plugin.setup_build.LINUX_PREFIX))
        self.assertNotIn("POKINATIVE_UCRT", kw["env"])

    def link_pokinative_new(self, win, exe, link):
        game = self.dir / "build" / "game"
        game.mkdir(parents=True)
        new = exe.replace("pokinative", "pokinative-new")
        query = (f"build/game/{exe}:\n  input: link\n    build/game/obj/a.o\n    build/game/obj/caf\u00e9.o\n"
                 "    | runtime/x.h\n  outputs:\n")
        seen = {}

        def fake_run(cmd, **kw):
            if kw.get("shell"):
                seen["link"] = cmd
                seen["rsp"] = (game / f"{new}.rsp").read_bytes()
                return Done()
            seen.setdefault("targets", []).append(cmd[-1])
            self.assertEqual(kw.get("encoding"), "utf-8")
            return Done(link if "commands" in cmd else query)

        env = {"POKINATIVE_UCRT": str(self.dir / "ucrt")} if win else {}
        text_encoding, io_open = windows_text_defaults()
        with text_encoding, io_open, patch.object(mod_plugin, "WIN", win), patch.object(mod_plugin, "EXE", exe), \
                patch.dict(os.environ, env), patch.object(mod_plugin, "GAME", game), patch.object(mod_plugin, "ROOT", self.dir), \
                patch.object(mod_plugin.setup_build, "ZIG", self.dir / "no-zig"), \
                patch.object(mod_plugin, "locked", return_value=True), \
                patch.object(mod_plugin, "included_sources", return_value=[]), \
                patch.object(mod_plugin, "run"), \
                patch.object(mod_plugin, "subprocess", SimpleNamespace(run=fake_run)):
            result = mod_plugin.build()
        self.assertEqual(result, game / new)
        self.assertEqual(seen["targets"], [f"build/game/{exe}", f"build/game/{exe}"])
        self.assertIn(f"@build/game/{new}.rsp", seen["link"])
        self.assertIn(f"-o build/game/{new}", seen["link"])
        # as Ninja writes it: UTF-8 and \n, whatever the platform's text defaults
        self.assertEqual(seen["rsp"], "build/game/obj/a.o\nbuild/game/obj/caf\u00e9.o\n".encode("utf-8"))
        self.assertFalse((game / f"{new}.rsp").exists())
        return seen["link"]

    def test_running_game_links_pokinative_new_with_its_own_response_file(self):
        self.link_pokinative_new(False, "pokinative", "clang -fuse-ld=lld @build/game/pokinative.rsp -lSDL3 -o build/game/pokinative\n")

    def test_running_windows_game_links_pokinative_new_with_its_own_map(self):
        link = self.link_pokinative_new(True, "pokinative.exe", (
            "clang.exe --target=x86_64-w64-windows-gnu -fuse-ld=lld -Xlinker \"--Map=build/game/pokinative.map\" "
            "@build/game/pokinative.exe.rsp -lSDL3 -o build/game/pokinative.exe\n"))
        self.assertIn('"--Map=build/game/pokinative-new.map"', link)

    def test_unexpected_map_name_stops_the_pokinative_new_link(self):
        with self.assertRaisesRegex(mod_plugin.ModError, r"^unexpected link command: .*other\.map"):
            self.link_pokinative_new(True, "pokinative.exe", (
                "clang.exe -fuse-ld=lld -Xlinker \"--Map=build/game/other.map\" "
                "@build/game/pokinative.exe.rsp -o build/game/pokinative.exe\n"))


if __name__ == "__main__":
    unittest.main()
