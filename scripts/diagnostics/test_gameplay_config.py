import unittest
from gameplay import with_ppu_trap_stub


class GameplayConfigTest(unittest.TestCase):
    def test_preserves_other_core_and_video_options(self):
        before = 'Core:\n  PPU Decoder: Recompiler (LLVM)\n  Stub PPU Traps: 0\nVideo:\n  Renderer: DirectX 12\n'
        self.assertEqual(with_ppu_trap_stub(before, 1), before.replace('Traps: 0', 'Traps: 1'))

    def test_inserts_without_consuming_empty_lines(self):
        self.assertEqual(with_ppu_trap_stub('Core:\n\nVideo:\n', 0), 'Core:\n  Stub PPU Traps: 0\n\nVideo:\n')
        self.assertEqual(with_ppu_trap_stub('Video:\n', -1), 'Core:\n  Stub PPU Traps: -1\nVideo:\n')

    def test_rejects_out_of_range(self):
        with self.assertRaises(ValueError):
            with_ppu_trap_stub('', 65)


if __name__ == '__main__':
    unittest.main()
