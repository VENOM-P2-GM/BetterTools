import importlib.util
import struct
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location('check', Path(__file__).resolve().parents[1] / 'tools/commentkey_signature_check.py')
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class SignatureCheckTest(unittest.TestCase):
    def test_wildcards_and_overlapping_matches(self):
        self.assertEqual(check.find_pattern(b'\xaa\xbb\xaa\xbb\xaa', 0, 5, 'AA ? AA'), [0, 2])

    def test_respects_segment_bounds(self):
        self.assertEqual(check.find_pattern(b'123ABC456', 4, 8, '41 42 43'), [])
        self.assertEqual(check.find_pattern(b'123ABC456', 3, 6, '41 42 43'), [3])

    def test_elf_segments_and_architecture(self):
        elf = bytearray(256)
        elf[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<H', elf, 18, 183)
        struct.pack_into('<Q', elf, 32, 64)
        struct.pack_into('<HH', elf, 54, 56, 1)
        struct.pack_into('<IIQQQQQQ', elf, 64, 1, 5, 128, 4096, 0, 64, 64, 4096)
        self.assertEqual(check.executable_segments(elf), [(128, 192, 4096)])
        struct.pack_into('<H', elf, 18, 62)
        with self.assertRaises(ValueError):
            check.executable_segments(elf)

    def test_invalid_pattern(self):
        with self.assertRaises(ValueError):
            check.find_pattern(b'123', 0, 3, '? ?')


if __name__ == '__main__':
    unittest.main()
