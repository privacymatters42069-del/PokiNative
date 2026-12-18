"""Check NUP executable icons without game content or keys."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import game_icon
import make_launcher
import build_game
from tests.test_nup import build_package


class GameIconTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.package = self.root / 'game.nup'
        self.config = self.root / 'config.toml'
        self.output = self.root / 'build' / 'icon.ico'
        self.root_patch = mock.patch.object(game_icon, 'ROOT', self.root)
        self.root_patch.start()
        self.addCleanup(self.root_patch.stop)

    def run_icon(self, title_id, keys=''):
        build_package(self.package, [
            (title_id, 4, {'main': b'main', 'main.npdm': b'npdm'}, {}),
        ])
        self.config.write_text(f'[game]\nbase = {self.package.as_posix()!r}\n[keys]\nprod = {keys!r}\n',
                               encoding='utf-8')
        with mock.patch.object(sys, 'argv', ['game_icon.py', '--config', str(self.config),
                                            '--out', str(self.output)]):
            game_icon.main()

    @unittest.skipUnless(sys.platform == 'win32', 'Windows image conversion')
    def test_nup_editions_replace_stale_icon_without_keys(self):
        assets = self.root / 'launcher' / 'assets'
        assets.mkdir(parents=True)
        for edition in ('violet', 'scarlet'):
            (assets / f'icon-{edition}.png').write_bytes(
                (ROOT / 'launcher' / 'assets' / f'icon-{edition}.png').read_bytes())
        self.output.parent.mkdir(parents=True)
        self.output.write_bytes(b'stale')
        with mock.patch.object(game_icon, 'scale_icon', wraps=game_icon.scale_icon) as scale:
            self.run_icon(0x01008F6008C5E000)
            self.assertEqual(scale.call_args.args[0], assets / 'icon-violet.png')
            violet = self.output.read_bytes()
            self.run_icon(0x0100A3D008C5C000, 'nonexistent.keys')
            self.assertEqual(scale.call_args.args[0], assets / 'icon-scarlet.png')
        scarlet = self.output.read_bytes()
        self.assertEqual(struct.unpack_from('<HHH', violet), (0, 1, 5))
        self.assertEqual(struct.unpack_from('<HHH', scarlet), (0, 1, 5))
        self.assertNotEqual(violet, scarlet)
        with mock.patch.object(build_game, 'WIN', True), \
             mock.patch.object(build_game, 'vma_include', return_value=self.root), \
             mock.patch.object(build_game, 'runtime_sources', return_value=[]):
            ninja, objects, _ = build_game.ninja_file(self.root, self.output.parent, {}, 1)
        icon_object = self.output.parent / 'obj' / 'icon.rc.o'
        self.assertIn(icon_object, objects['runtime'])
        self.assertIn(build_game.ninja_path(self.output), ninja)
        self.assertEqual((self.output.parent / 'icon.rc').read_text(encoding='utf-8'), '1 ICON "icon.ico"\n')

    @unittest.skipUnless(sys.platform == 'win32', 'Windows executable icons')
    def test_missing_artwork_reports_failure(self):
        with self.assertRaisesRegex(SystemExit, 'bundled violet artwork is missing'):
            self.run_icon(0x01008F6008C5E000)
        self.assertFalse(self.output.exists())

    def test_windows_payload_contains_both_artworks(self):
        files = make_launcher.repo_files()
        for edition in ('violet', 'scarlet'):
            self.assertEqual(files.count(f'launcher/assets/icon-{edition}.png'), 1)


if __name__ == '__main__':
    unittest.main()
