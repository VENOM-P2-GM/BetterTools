#!/usr/bin/env python3
"""Create a small, read-only static-analysis report for the inspected game build.

No game binary is included in the report. It contains selected native assembly,
short static string literals, call-site addresses, and the binary's SHA-256.
Requires NumPy and Capstone. The report cannot prove in-game behavior.
"""
import argparse
import hashlib
import io
import os
import struct

from capstone import Cs, CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN
from commentkey_find_chat_calls import direct_calls, executable_segments

EXPECTED_SHA256 = '0ce861be6f1cee8b7d401c858bdbe5c76b0a35c72f1186d2e794e6c4b5cbae3d'
REGIONS = (
    ('TextPacket factory candidates', 0xCD73200, 0x1600),
    ('Stack-allocated TextPacket candidate', 0xC5BDD80, 0x300),
)
LITERALS = (('Candidate literal A', 0x2245E6E, 18),
            ('Candidate literal B', 0x221CF00, 32))
CALLEE = 0xCD73C80


def load_segments(f):
    f.seek(0)
    header = f.read(64)
    if len(header) != 64 or header[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', header, 18)[0] != 183:
        raise ValueError('Expected a little-endian AArch64 ELF64 file')
    phoff = struct.unpack_from('<Q', header, 32)[0]
    entsize, count = struct.unpack_from('<HH', header, 54)
    if entsize < 56:
        raise ValueError('Invalid ELF program header size')
    segments = []
    for i in range(count):
        f.seek(phoff + i * entsize)
        raw = f.read(56)
        if len(raw) != 56:
            raise ValueError('Truncated ELF program header table')
        kind, flags, offset, address, _, filesz, _, _ = struct.unpack('<IIQQQQQQ', raw)
        if kind == 1:
            segments.append((offset, address, filesz, flags))
    return segments


def read_va(f, segments, address, length, executable=False):
    for offset, va, size, flags in segments:
        if va <= address and address + length <= va + size and (not executable or flags & 1):
            f.seek(offset + address - va)
            result = f.read(length)
            if len(result) == length:
                return result
            break
    raise ValueError(f'Virtual address 0x{address:x} is not fully file-backed')


def create_report(path, output, *, expected_hash=EXPECTED_SHA256):
    with open(path, 'rb') as f:
        digest = hashlib.sha256()
        for chunk in iter(lambda: f.read(4 * 1024 * 1024), b''):
            digest.update(chunk)
        actual = digest.hexdigest()
        if expected_hash and actual != expected_hash:
            raise ValueError('SHA-256 does not match the previously inspected game library')
        segments = load_segments(f)
        report = io.StringIO()
        print(f'Library SHA-256: {actual}', file=report)
        print('Read-only report: static instructions and literals; no account data.', file=report)
        for label, address, length in LITERALS:
            raw = read_va(f, segments, address, length)
            print(f'\n{label} at 0x{address:x}: {raw!r}', file=report)
        md = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
        for label, address, length in REGIONS:
            code = read_va(f, segments, address, length, executable=True)
            print(f'\n--- {label} at 0x{address:x} ---', file=report)
            for ins in md.disasm(code, address):
                print(f'0x{ins.address:x}: {ins.mnemonic} {ins.op_str}', file=report)

        hits = []
        for offset, va, size in executable_segments(f):
            for start in range(0, size, 8 * 1024 * 1024):
                f.seek(offset + start)
                expected = min(8 * 1024 * 1024, size - start)
                block = f.read(expected)
                if len(block) != expected:
                    raise ValueError('Truncated executable segment')
                hits.extend(va + start + rel for rel in direct_calls(block, va + start, CALLEE))
        print(f'\nDirect calls to 0x{CALLEE:x}: {len(hits)}', file=report)
        for address in hits[:50]:
            print(f'  0x{address:x}', file=report)
        if len(hits) > 50:
            print(f'  ... {len(hits) - 50} further addresses omitted', file=report)
        for address in hits[:8]:
            # The exact address is a known aligned BL; only show a small window
            # when the complete range is file-backed by an executable segment.
            try:
                code = read_va(f, segments, address - 0x30, 0x70, executable=True)
            except ValueError:
                continue
            print(f'\n--- Call site 0x{address:x} ---', file=report)
            for ins in md.disasm(code, address - 0x30):
                print(f'0x{ins.address:x}: {ins.mnemonic} {ins.op_str}', file=report)
        result = report.getvalue()
    # Open output only after all validation/analysis, and never overwrite input.
    if os.path.realpath(output) == os.path.realpath(path):
        raise ValueError('Output path must differ from the game library')
    with open(output, 'x', encoding='utf-8') as out:
        out.write(result)
    return len(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', help='path to libminecraftpe.so')
    parser.add_argument('--output', required=True, help='path to the small text report')
    args = parser.parse_args()
    try:
        count = create_report(args.file, args.output)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'Error: {exc}\n')
    print(f'Saved text report ({count} characters): {args.output}')


if __name__ == '__main__':
    main()
