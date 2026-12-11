import sys
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MENU = ROOT / "runtime" / "ui" / "menu.cpp"


class MenuEditionPaletteTests(unittest.TestCase):
    def test_menu_detects_both_supported_application_ids(self):
        source = MENU.read_text(encoding="utf-8")
        self.assertIn("rt_application_id == 0x01008F6008C5E000ULL", source)
        self.assertIn("rt_application_id == 0x0100A3D008C5C000ULL", source)
        self.assertIn("MENU_EDITION_VIOLET", source)
        self.assertIn("MENU_EDITION_SCARLET", source)

    def test_menu_title_and_full_style_use_the_edition_palette(self):
        source = MENU.read_text(encoding="utf-8")
        self.assertIn("ImGui::TextColored(menu_accent(),", source)
        self.assertIn("c[ImGuiCol_TabSelectedOverline] = accent;", source)
        self.assertIn("c[ImGuiCol_NavCursor] = accent;", source)
        self.assertIn("menu_accent_hover()", source)


if __name__ == "__main__":
    unittest.main()
