import importlib.util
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

    def test_partial_instruction_and_empty(self):
        self.assertEqual(calls.direct_calls(b'', 0x1000, 0x1000), [])
        data = struct.pack('<I', bl(0x1000, 0x2000)) + b'\x94'
        self.assertEqual(calls.direct_calls(data, 0x1000, 0x2000), [0])


if __name__ == '__main__':
    unittest.main()
