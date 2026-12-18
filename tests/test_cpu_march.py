import os
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from cpu_march import march


class CpuMarchTests(unittest.TestCase):
    def test_arm64_uses_the_compiler_portable_baseline(self):
        with patch("cpu_march.platform.machine", return_value="arm64"), patch.dict(
            os.environ, {"POKINATIVE_MARCH": "", "POKINATIVE_PORTABLE_ZIG": ""}
        ):
            self.assertIsNone(march(Path("clang")))


if __name__ == "__main__":
    unittest.main()
