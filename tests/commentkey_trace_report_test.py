import importlib.util
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
spec = importlib.util.spec_from_file_location('report', root / 'tools/commentkey_trace_report.py')
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


class TraceReportTest(unittest.TestCase):
    def test_virtual_read_permissions_and_bounds(self):
        data = io.BytesIO(b'0123456789abcdef')
        segments = [(4, 0x1000, 8, 5)]
        self.assertEqual(report.read_va(data, segments, 0x1002, 3, True), b'678')
        with self.assertRaises(ValueError):
            report.read_va(data, segments, 0x1007, 2)
        with self.assertRaises(ValueError):
            report.read_va(data, [(4, 0x1000, 8, 4)], 0x1000, 2, True)

    def test_rejects_wrong_hash_without_creating_output(self):
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / 'input.so'
            output = Path(d) / 'report.txt'
            source.write_bytes(b'not the game')
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                report.create_report(str(source), str(output))
            self.assertFalse(output.exists())

    def test_rejects_invalid_header(self):
        with self.assertRaises(ValueError):
            report.load_segments(io.BytesIO(b'not ELF'))


if __name__ == '__main__':
    unittest.main()
