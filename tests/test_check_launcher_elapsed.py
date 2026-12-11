"""Check elapsed timer validation with the shared launcher formatter."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import check_launcher


class ElapsedCheckTests(unittest.TestCase):
    def test_formatter_visibility_and_missing_timer_stop(self):
        source = (ROOT / 'launcher' / 'MainForm.cs').read_text(encoding='utf-8')
        with tempfile.TemporaryDirectory() as temporary:
            launcher = Path(temporary)
            path = launcher / 'MainForm.cs'
            with mock.patch.object(check_launcher, 'LAUNCHER', launcher):
                for modifier in ('static', 'internal static'):
                    with self.subTest(modifier=modifier):
                        variant = source.replace('internal static string FormatElapsed', f'{modifier} string FormatElapsed')
                        path.write_text(variant, encoding='utf-8')
                        self.assertEqual(check_launcher.build_elapsed_problems(), [])
                        path.write_text(variant.replace('elapsedStatus.AutoSize = false;', ''), encoding='utf-8')
                        self.assertTrue(any('elapsedStatus.AutoSize = false;' in error
                                            for error in check_launcher.build_elapsed_problems()))
                        path.write_text(variant.replace('Elapsed {FormatElapsed', 'Elapsed: {FormatElapsed'), encoding='utf-8')
                        self.assertTrue(any('Elapsed {FormatElapsed' in error
                                            for error in check_launcher.build_elapsed_problems()))
                        path.write_text(variant.replace('elapsedTimer.Stop();', ''), encoding='utf-8')
                        self.assertTrue(any('elapsedTimer.Stop();' in error
                                            for error in check_launcher.build_elapsed_problems()))


if __name__ == '__main__':
    unittest.main()
