import hashlib
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import fps_patches as fps


class FakeModule:
    def __init__(self):
        self.image = bytearray(fps.MOVE_DISTANCE + 64)
        self.put(fps.MOVE_SITE - 8, 0xd63f0300)
        self.put(fps.MOVE_SITE - 4, 0x2a0003e1)
        self.put(fps.MOVE_SITE, 0xaa1303e0)

    def put(self, off, word):
        self.image[off:off + 4] = word.to_bytes(4, 'little')

    def in_text(self, addr):
        return 0 <= addr <= len(self.image) - 4

    def word(self, addr):
        return int.from_bytes(self.image[addr:addr + 4], 'little')


class MoveHookCheck(unittest.TestCase):
    def test_move_and_lod_hooks_have_distinct_runtime_addresses(self):
        hooks = [
            ('sv_move_arrival.c', 'PAGE_HOST', fps.PAGE_MOVE_HOST),
            ('lod.c', 'PAGE_LOD_FREEZE_HOST', fps.PAGE_LOD_FREEZE_HOST),
        ]
        self.assertNotEqual(fps.PAGE_MOVE_HOST, fps.PAGE_LOD_FREEZE_HOST)
        for source, name, offset in hooks:
            runtime = (ROOT / 'runtime' / source).read_text(encoding='utf-8')
            self.assertRegex(runtime, rf'(?m)^#define\s+{name}\s+{offset:#x}\b')

    def test_context_and_call_must_match(self):
        m = FakeModule()
        context = (m.image[fps.MOVE_SITE - 24:fps.MOVE_SITE + 24] +
                   m.image[fps.MOVE_DISTANCE:fps.MOVE_DISTANCE + 64])
        with patch.object(fps, 'MOVE_CONTEXT_SHA256', hashlib.sha256(context).hexdigest()):
            self.assertTrue(fps.move_hook_ok(m, 0))
            m.image[fps.MOVE_DISTANCE + 12] ^= 1
            self.assertFalse(fps.move_hook_ok(m, 0))
            m.image[fps.MOVE_DISTANCE + 12] ^= 1
            m.put(fps.MOVE_SITE - 8, 0xd503201f)
            self.assertFalse(fps.move_hook_ok(m, 0))


if __name__ == '__main__':
    unittest.main()
