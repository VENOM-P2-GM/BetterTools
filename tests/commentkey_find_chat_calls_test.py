import contextlib
import importlib.util
import io
import tempfile
import struct
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location('calls', Path(__file__).resolve().parents[1] / 'tools/commentkey_find_chat_calls.py')
calls = importlib.util.module_from_spec(spec)
spec.loader.exec_module(calls)


def bl(pc, target):
    return 0x94000000 | (((target - pc) // 4) & 0x03ffffff)


class DirectCallsTest(unittest.TestCase):
    def test_forward_backward_and_other_branches(self):
        va = 0x1000
        target = 0x2000
        words = [bl(va, target), 0x140003ff, bl(va + 8, 0x100), bl(va + 12, target)]
        data = struct.pack('<4I', *words)
        self.assertEqual(calls.direct_calls(data, va, target), [0, 12])
        self.assertEqual(calls.direct_calls(data, va, 0x100), [8])
        self.assertEqual(calls.direct_calls(data, va, 0x101), [])

    def test_scans_multiple_targets_and_all_callers(self):
        elf = bytearray(384)
        elf[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<H', elf, 18, 183)
        struct.pack_into('<Q', elf, 32, 64)
        struct.pack_into('<HH', elf, 54, 56, 1)
        struct.pack_into('<IIQQQQQQ', elf, 64, 1, 5, 256, 0x1000, 0, 128, 128, 4096)
        struct.pack_into('<I', elf, 256, 0x52800120)  # mov w0, #9
        struct.pack_into('<I', elf, 264, bl(0x1008, 0x2000))
        struct.pack_into('<I', elf, 280, bl(0x1018, 0x3000))
        with tempfile.NamedTemporaryFile() as f:
            f.write(elf)
            f.flush()
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                calls.inspect(f.name, [0x2000, 0x3000], include_all=True, max_results=1)
            text = out.getvalue()
            self.assertIn('Direct BL calls to 0x2000: 1', text)
            self.assertIn('Direct BL calls to 0x3000: 1', text)
            self.assertIn('Instructions around call 0x1008', text)
            self.assertIn('Instructions around call 0x1018', text)

    def test_partial_instruction_and_empty(self):
        self.assertEqual(calls.direct_calls(b'', 0x1000, 0x1000), [])
        data = struct.pack('<I', bl(0x1000, 0x2000)) + b'\x94'
        self.assertEqual(calls.direct_calls(data, 0x1000, 0x2000), [0])


if __name__ == '__main__':
    unittest.main()
