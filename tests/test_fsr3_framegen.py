import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class Fsr3FrameGenerationTests(unittest.TestCase):
    def test_interpolation_uses_composited_hudless_image(self):
        taa = (ROOT / "runtime" / "vk_taa.c").read_text(encoding="utf-8")
        shader = (ROOT / "runtime" / "shaders" / "taa_compose.comp").read_text(encoding="utf-8")
        self.assertIn("T.fsr3_fg.optical_flow_color = T.img[2]", taa)
        self.assertIn("{VK_NULL_HANDLE, T.view[5], VK_IMAGE_LAYOUT_GENERAL}", taa)
        self.assertIn("imageStore(nohud, p, vec4(h, 1.0))", shader)
        self.assertIn("frame.hudless = T.img[5]", taa)
        self.assertIn("frame.color_linear = composite_conversion() == 1", taa)

    def test_same_size_base_copy_is_inside_inline_recording(self):
        taa = (ROOT / "runtime" / "vk_taa.c").read_text(encoding="utf-8")
        start = taa.index("void vk_taa_after_draw(")
        end = taa.index("vk_exec_inline_end(reopen)", start)
        copy = taa.index("if (ok && T.fg_enabled && !up) copy_image", start)
        self.assertLess(copy, end)


if __name__ == "__main__":
    unittest.main()
