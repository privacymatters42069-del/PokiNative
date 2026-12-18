import hashlib
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("toolchain_msys2", ROOT / "tools" / "toolchain_msys2.py")
toolchain_msys2 = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(toolchain_msys2)


class ToolchainMsys2Tests(unittest.TestCase):
    def test_sha256_matches_accepts_uppercase_pin(self):
        with tempfile.TemporaryDirectory() as tmp:
            package = Path(tmp) / "package.pkg.tar.zst"
            package.write_bytes(b"package")
            digest = hashlib.sha256(package.read_bytes()).hexdigest().upper()

            self.assertTrue(toolchain_msys2.sha256_matches(package, package.stat().st_size, digest))

    def test_spirv_tools_pin_matches_downloaded_archive(self):
        pins = json.loads((ROOT / "tools" / "data" / "toolchain_msys2.json").read_text(encoding="utf-8"))
        pin = next(p for p in pins["packages"] if "spirv-tools" in p["file"])

        self.assertEqual(pin["sha256"], "d31d67fe918aeee21d1e930fd96360856a60146d23094e4ae8baf071a4049aaa")


if __name__ == "__main__":
    unittest.main()
