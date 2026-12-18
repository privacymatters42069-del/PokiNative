import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_game


class BuildGameMetadataTests(unittest.TestCase):
    def test_launcher_version_is_used_for_packaged_builds_and_overrides_source_metadata(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with patch.object(build_game, "ROOT", root), patch.dict(
                "os.environ", {"POKINATIVE_LAUNCHER_VERSION": "0.7.0.8"}
            ):
                self.assertEqual(build_game.port_version(), "0.7.0.8")
                (root / "VERSION").write_text("0.6.0+old", encoding="utf-8")
                self.assertEqual(build_game.port_version(), "0.7.0.8")
                with patch.object(build_game, "plugin_entries", return_value=[]):
                    source = build_game.module_glue(
                        [], [], {}, {"exefs": Path("exefs"), "romfs": Path("romfs"), "profile": Path("profile")}, 0
                    )
                self.assertIn('const char rt_port_version[] = "0.7.0.8";', source)

    def test_port_version_prefers_release_file_then_launcher_version(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            launcher = root / "launcher" / "PokiNativeLauncher.csproj"
            launcher.parent.mkdir(parents=True)
            launcher.write_text(
                "<Project><PropertyGroup><Version>0.4.6.7</Version></PropertyGroup></Project>",
                encoding="utf-8",
            )

            with patch.object(build_game, "ROOT", root):
                self.assertEqual(build_game.port_version(), "0.4.6.7")
                (root / "VERSION").write_text("0.4.6.8+abc123", encoding="utf-8")
                self.assertEqual(build_game.port_version(), "0.4.6.8+abc123")

    def test_port_version_marks_an_unversioned_source_tree_as_development(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(build_game, "ROOT", Path(directory)):
            self.assertEqual(build_game.port_version(), "development")

    def test_port_build_type_uses_the_launcher_test_label(self):
        with patch.dict("os.environ", {"POKINATIVE_BUILD_LABEL": "TEST"}):
            self.assertEqual(build_game.port_build_type(), "Test")
        with patch.dict("os.environ", {"POKINATIVE_BUILD_LABEL": ""}):
            self.assertEqual(build_game.port_build_type(), "Development")

    def test_generated_metadata_separates_display_version_from_runtime_selector(self):
        with patch.object(build_game, "plugin_entries", return_value=[]), patch.object(
            build_game, "port_version", return_value="0.4.6.7"
        ):
            source = build_game.module_glue(
                [],
                [],
                {},
                {"exefs": Path("exefs"), "romfs": Path("romfs"), "profile": Path("profile")},
                0,
            )

        self.assertIn("const int rt_game_version = 0;", source)
        self.assertIn('const char rt_game_version_text[] = "4.0.0";', source)
        self.assertIn('const char rt_port_version[] = "0.4.6.7";', source)
        self.assertIn('const char rt_port_build_type[] = "Development";', source)

        with patch.dict("os.environ", {"POKINATIVE_BUILD_LABEL": "TEST"}):
            test_source = build_game.module_glue(
                [],
                [],
                {},
                {"exefs": Path("exefs"), "romfs": Path("romfs"), "profile": Path("profile")},
                0,
            )
        self.assertIn('const char rt_port_build_type[] = "Test";', test_source)


if __name__ == "__main__":
    unittest.main()
