import contextlib
import io
import os
import textwrap
import unittest
from pathlib import Path
from unittest.mock import patch


WORKFLOW = Path(__file__).resolve().parents[1] / ".github" / "workflows" / "build.yml"
RELEASES_LINK = (
    "[releases page](https://github.com/privacymatters42069-del/PokiNative/releases)"
)
APPIMAGE = "PokiNative-0.7.3-linux-x86_64.AppImage"
NOTES = "[0.7.3 release notes](docs/releases/0.7.3.md)"


def run_readme_step(text):
    workflow = WORKFLOW.read_text(encoding="utf-8")
    step = workflow.split("      - name: Update README release references\n", 1)[1]
    script = textwrap.dedent(
        step.split("          python - <<'PY'\n", 1)[1].split("          PY\n", 1)[0]
    )
    with (
        patch.dict(os.environ, {"VERSION": "0.7.4", "PREVIOUS_TAG": "0.7.0"}),
        patch.object(Path, "read_text", return_value=text),
        patch.object(Path, "write_text") as write,
        contextlib.redirect_stdout(io.StringIO()),
    ):
        try:
            exec(compile(script, str(WORKFLOW), "exec"), {})
        except SystemExit as error:
            return str(error), write.call_count
        return write.call_args.args[0], write.call_count


class ReleaseReadmeTests(unittest.TestCase):
    def test_updates_existing_references_independently_of_previous_tag(self):
        result, writes = run_readme_step(f"{APPIMAGE} {NOTES} {RELEASES_LINK}")
        self.assertEqual(
            result,
            f"PokiNative-0.7.4-linux-x86_64.AppImage "
            f"[0.7.4 release notes](docs/releases/0.7.4.md) {RELEASES_LINK}",
        )
        self.assertEqual(writes, 1)

    def test_adds_missing_notes_link(self):
        result, writes = run_readme_step(f"{APPIMAGE} {RELEASES_LINK}")
        self.assertEqual(
            result,
            f"PokiNative-0.7.4-linux-x86_64.AppImage "
            f"[0.7.4 release notes](docs/releases/0.7.4.md) · {RELEASES_LINK}",
        )
        self.assertEqual(writes, 1)

    def test_rejects_missing_or_ambiguous_references_without_writing(self):
        for text, expected in (
            (NOTES, "Expected one README AppImage reference, found 0"),
            (f"{APPIMAGE} {APPIMAGE} {NOTES}", "Expected one README AppImage reference, found 2"),
            (f"{APPIMAGE} {NOTES} {NOTES}", "Expected at most one README release-notes reference, found 2"),
            (APPIMAGE, "Expected one README releases-page link"),
        ):
            with self.subTest(text=text):
                result, writes = run_readme_step(text)
                self.assertIn(expected, result)
                self.assertEqual(writes, 0)


if __name__ == "__main__":
    unittest.main()
