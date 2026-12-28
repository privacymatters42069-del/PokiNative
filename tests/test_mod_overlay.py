import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import mod_overlay

LOOSE = "pokemon/data/one.bin"


def trpfd(*paths):
    """A data.trpfd with only file_hashes: root offset, vtable, table, vector."""
    hashes = [mod_overlay.fnv1a64(p) for p in paths]
    return (struct.pack("<I", 10) + struct.pack("<HHH", 6, 8, 4) + struct.pack("<iI", 6, 4) +
            struct.pack("<I", len(hashes)) + struct.pack(f"<{len(hashes)}Q", *hashes))


class ModOverlayShadowTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def overlay(self, game_table, mod_files):
        romfs = self.dir / "romfs-game"
        romfs.mkdir()
        (romfs / "romfs.bin").write_bytes(game_table)
        (romfs / "index.json").write_text(json.dumps(
            {"files": [{"path": "arc/data.trpfd", "offset": 0, "size": len(game_table)}]}))
        for rel, data in mod_files.items():
            p = self.dir / "mod" / "romfs" / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        out = self.dir / "out"
        r = subprocess.run([sys.executable, "-I", str(TOOLS / "mod_overlay.py"), str(self.dir / "mod"),
                            "--romfs", str(romfs), "--out", str(out)], capture_output=True, text=True, check=True)
        self.assertTrue((out / "manifest.tsv").is_file())
        return r.stdout

    def test_a_file_the_mods_own_table_lists_is_reported(self):
        out = self.overlay(trpfd(LOOSE, "a/b.bin"), {"arc/data.trpfd": trpfd(LOOSE), LOOSE: b"x", "a/b.bin": b"y"})
        self.assertIn("WARNING: 1 of the mod's files are listed in the mod's arc/data.trpfd", out)
        self.assertIn(f"hidden {LOOSE}", out)
        self.assertNotIn("hidden a/b.bin", out)

    def test_no_warning_when_the_mods_table_leaves_its_files_out(self):
        out = self.overlay(trpfd(LOOSE), {"arc/data.trpfd": trpfd("other"), LOOSE: b"x"})
        self.assertNotIn("WARNING", out)

    def test_without_a_table_of_its_own_the_games_counts(self):
        out = self.overlay(trpfd(LOOSE), {LOOSE: b"x"})
        self.assertIn("listed in the game's arc/data.trpfd", out)

    def test_a_broken_table_still_gives_an_overlay(self):
        out = self.overlay(trpfd(), {"arc/data.trpfd": b"junk", LOOSE: b"x"})
        self.assertIn("could not be read", out)


if __name__ == "__main__":
    unittest.main()
