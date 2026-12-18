"""Issue #137: a rebuild for an unrelated runtime change must not redo the shaders step.

tools/setup_build.py used to plan 'shaders' after every 'build' (DEPENDENTS), so every launcher update that
changed any file under runtime/ re-ran the census (a full Oodle decode of the game data), every translation
lookup and the driver warm of all ~36,000 prepared variants - hours on a small PC, although the game data,
the translator and the shader code were unchanged. The step now reruns only on its own inputs
(STEP_INPUTS['shaders']), on new game data (extract/romfs planned, or the fingerprint reset in main()) and
when shader-prepared.bin is missing. No game files needed.

    python tests/test_setup_shaders_plan.py
"""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import setup_build

INPUT_FILES = [
    'tools/extract.py', 'tools/switchfs.py', 'tools/nso.py', 'tools/nup.py',
    'tools/extract_fonts.py', 'tools/extract_romfs.py', 'tools/romfs_index.py',
    'tools/extract_dlc.py', 'tools/data/ui_patch_violet_4.0.0.txt',
    'tools/fps_patches.py', 'tools/sv_host_targets.py', 'tools/data/violet_host_targets_v400.txt',
    'tools/game_icon.py', 'recomp/lift.py', 'tools/lift.py',
    'launcher/assets/icon-violet.png', 'launcher/assets/icon-scarlet.png',
    'tools/build_game.py',
    'runtime/gfx_shader.c', 'runtime/gfx.h', 'runtime/shader_census.c',
    'runtime/vk_caps.c', 'runtime/vk_pipeline.c', 'runtime/unrelated.c',
    'build/xlate/totk_xlate.id',
]
OUTPUT_FILES = [
    'game/extracted/update/exefs/main', 'game/report/m1-report.txt',
    'game/romfs/romfs.bin', 'game/romfs/index.json', 'game/ui_patch.txt',
    'build/fps_patches.txt', 'build/sv_host_targets.txt', 'build/svhost_supported.txt',
    'generated/layout.json', 'build/game/shader-prepared.bin',
    'build/game/pokinative', 'build/game/pokinative.exe', 'build/game/icon.ico',
]
OUTPUT_DIRS = ['game/firmware/shared-fonts', 'game/dlc']


def make_project(root: Path) -> None:
    for rel in INPUT_FILES + OUTPUT_FILES:
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(rel + '\n', encoding='utf-8')
    for rel in OUTPUT_DIRS:
        (root / rel).mkdir(parents=True, exist_ok=True)


class ShadersPlanTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.project = Path(self.tmp.name)
        make_project(self.project)
        patcher = mock.patch.object(setup_build, 'ROOT', self.project)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.state = {
            'done': list(setup_build.STEPS),
            'hashes': {s: setup_build.inputs_hash(s) for s in setup_build.STEP_INPUTS},
        }

    def planned(self):
        # 'toolchain' joins whenever a build is planned on a machine without the bundled toolchain:
        # irrelevant here, and platform-dependent.
        return set(setup_build.plan(self.state)) - {'check', 'cleanup', 'toolchain'}

    def change(self, rel, text):
        (self.project / rel).write_text(text, encoding='utf-8')

    def test_nothing_changed_plans_nothing(self):
        self.assertEqual(self.planned(), set())

    def test_launcher_version_change_rebuilds_without_preparing_shaders(self):
        with mock.patch.dict('os.environ', {'POKINATIVE_LAUNCHER_VERSION': '0.7.0.8'}):
            planned = self.planned()
            self.state['hashes']['build'] = setup_build.inputs_hash('build')
            self.assertEqual(self.planned(), set())
        self.assertIn('build', planned)
        self.assertIn('selftest', planned)
        self.assertNotIn('shaders', planned)

    def test_build_label_change_rebuilds_without_preparing_shaders(self):
        with mock.patch.dict('os.environ', {'POKINATIVE_LAUNCHER_VERSION': '0.7.0', 'POKINATIVE_BUILD_LABEL': ''}):
            self.state['hashes']['build'] = setup_build.inputs_hash('build')
            with mock.patch.dict('os.environ', {'POKINATIVE_BUILD_LABEL': 'TEST'}):
                planned = self.planned()
        self.assertIn('build', planned)
        self.assertNotIn('shaders', planned)

    def test_unrelated_runtime_change_skips_shaders(self):
        self.change('runtime/unrelated.c', 'changed\n')
        planned = self.planned()
        self.assertIn('build', planned)
        self.assertIn('selftest', planned)
        self.assertNotIn('shaders', planned)

    def test_icon_artwork_change_rebuilds_without_preparing_shaders(self):
        self.change('launcher/assets/icon-violet.png', 'changed\n')
        planned = self.planned()
        self.assertIn('icon', planned)
        self.assertIn('build', planned)
        self.assertNotIn('shaders', planned)

    def test_missing_windows_icon_rebuilds_even_without_old_icon_hash(self):
        (self.project / 'build/game/icon.ico').unlink()
        del self.state['hashes']['icon']
        with mock.patch.object(setup_build, 'WIN', True):
            planned = self.planned()
        self.assertIn('icon', planned)
        self.assertIn('build', planned)
        self.assertNotIn('shaders', planned)

    def test_shader_code_change_reruns_shaders(self):
        self.change('runtime/gfx_shader.c', 'changed\n')
        planned = self.planned()
        self.assertIn('build', planned)
        self.assertIn('shaders', planned)

    def test_pipeline_change_reruns_shaders(self):
        self.change('runtime/vk_pipeline.c', 'changed\n')
        self.assertIn('shaders', self.planned())

    def test_translator_change_reruns_shaders_without_rebuild(self):
        self.change('build/xlate/totk_xlate.id', '0' * 64 + '\n')
        planned = self.planned()
        self.assertIn('shaders', planned)
        self.assertNotIn('build', planned)

    def test_missing_prepared_list_reruns_shaders(self):
        (self.project / 'build/game/shader-prepared.bin').unlink()
        self.assertIn('shaders', self.planned())

    def test_romfs_change_reruns_shaders_transitively(self):
        self.change('tools/extract_romfs.py', 'changed\n')
        planned = self.planned()
        self.assertIn('romfs', planned)
        self.assertIn('build', planned)
        self.assertIn('selftest', planned)
        self.assertIn('shaders', planned)

    def test_state_without_shaders_hash_does_not_rerun(self):
        # installs from before this step had an input hash: their prepared list stands
        del self.state['hashes']['shaders']
        self.assertNotIn('shaders', self.planned())


if __name__ == '__main__':
    unittest.main()
