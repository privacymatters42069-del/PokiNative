import io
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import make_launcher


def package_bytes(files):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w") as archive:
        for name, content in files.items():
            archive.writestr(name, content)
    return buffer.getvalue()


class LauncherPythonBundleTests(unittest.TestCase):
    def test_pinned_runtime_and_wheels_are_added_to_payload(self):
        packages = {
            "python": package_bytes({"python.exe": b"python", "python314._pth": b"stdlib"}),
            "wheel": package_bytes({"example/__init__.py": b"package"}),
        }
        pins = {
            "python_version": "3.14.7",
            "python": {"url": "python", "size": 1, "sha256": "a"},
            "wheels": [{"url": "wheel", "size": 1, "sha256": "b"}],
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "launcher").mkdir()
            (root / "launcher" / "pins.json").write_text(json.dumps(pins), encoding="utf-8")
            output = io.BytesIO()
            with patch.object(make_launcher, "ROOT", root), \
                    patch.object(make_launcher, "download_pinned", side_effect=lambda pin: packages[pin["url"]]), \
                    zipfile.ZipFile(output, "w") as archive:
                make_launcher.add_python_payload(archive)

        with zipfile.ZipFile(io.BytesIO(output.getvalue())) as archive:
            self.assertEqual(archive.read("python/python.exe"), b"python")
            self.assertEqual(archive.read("python/python314._pth"), b"stdlib")
            self.assertEqual(
                archive.read("python/Lib/site-packages/example/__init__.py"),
                b"package",
            )

    def test_pinned_download_rejects_mismatched_hash(self):
        data = b"not the pinned package"
        pin = {"url": "https://example.invalid/package.zip", "size": len(data), "sha256": "wrong"}
        with patch("make_launcher.urllib.request.urlopen", return_value=io.BytesIO(data)):
            with self.assertRaisesRegex(RuntimeError, "expected size and SHA-256"):
                make_launcher.download_pinned(pin)

    def test_python_package_paths_cannot_escape_payload(self):
        unsafe = package_bytes({"../outside.txt": b"outside"})
        pins = {
            "python_version": "3.14.7",
            "python": {"url": "python", "size": 1, "sha256": "a"},
            "wheels": [],
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "launcher").mkdir()
            (root / "launcher" / "pins.json").write_text(json.dumps(pins), encoding="utf-8")
            with patch.object(make_launcher, "ROOT", root), \
                    patch.object(make_launcher, "download_pinned", return_value=unsafe), \
                    zipfile.ZipFile(io.BytesIO(), "w") as archive:
                with self.assertRaisesRegex(RuntimeError, "unsafe path"):
                    make_launcher.add_python_payload(archive)


if __name__ == "__main__":
    unittest.main()
