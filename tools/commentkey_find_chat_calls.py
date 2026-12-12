#!/usr/bin/env python3
"""Read-only discovery of direct ARM64 calls to the inspected packet factory.

Requires NumPy and Capstone. Results are candidates, not proof of chat semantics.
Never reads string contents intentionally; prints nearby machine instructions.
"""
import argparse
import struct

import numpy as np
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN

FACTORY_VA = 0xC343BB0
MOV_W0_9 = 0x52800120


def direct_calls(data, va, target):
    """Yield instruction offsets of AArch64 BLs targeting target (little-endian)."""
    data = data[:len(data) & ~3]
    words = np.frombuffer(data, dtype='<u4')
    positions = np.flatnonzero((words & 0xFC000000) == 0x94000000)
    immediates = (words[positions] & 0x03FFFFFF).astype(np.int64)
    signed = (immediates ^ (1 << 25)) - (1 << 25)
    destinations = np.int64(va) + positions.astype(np.int64) * 4 + signed * 4
    return [int(i) * 4 for i in positions[destinations == target]]


def executable_segments(f):
    f.seek(0)
    header = f.read(64)
    if len(header) != 64 or header[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', header, 18)[0] != 183:
        raise ValueError('Expected a little-endian AArch64 ELF64 file')
    phoff = struct.unpack_from('<Q', header, 32)[0]
    entsize, count = struct.unpack_from('<HH', header, 54)
    if entsize < 56:
        raise ValueError('Invalid ELF program header size')
    result = []
    for i in range(count):
        f.seek(phoff + i * entsize)
        ph = f.read(56)
        if len(ph) != 56:
            raise ValueError('Truncated program header table')
        kind, flags, offset, vaddr, _, filesz, _, _ = struct.unpack('<IIQQQQQQ', ph)
        if kind == 1 and flags & 1 and filesz:
            if offset % 4 or vaddr % 4:
                raise ValueError('Unexpected executable segment alignment')
            result.append((offset, vaddr, filesz))
    if not result:
        raise ValueError('No executable segments found')
    return result


def inspect(path, targets=(FACTORY_VA,), include_all=False, max_results=4):
    results = {target: [] for target in targets}
    with open(path, 'rb') as f:
        for offset, va, size in executable_segments(f):
            for start in range(0, size, 8 * 1024 * 1024):
                f.seek(offset + start)
                expected = min(8 * 1024 * 1024, size - start)
                block = f.read(expected)
                if len(block) != expected:
                    raise ValueError('Truncated executable segment')
                for target in results:
                    for relative in direct_calls(block, va + start, target):
                        file_pos = offset + start + relative
                        address = va + start + relative
                        lookback = min(0x100, start + relative)
                        f.seek(file_pos - lookback)
                        preceding = f.read(lookback)
                        mov = struct.pack('<I', MOV_W0_9)
                        matches = [i for i in range(0, len(preceding) - 3, 4)
                                   if preceding[i:i + 4] == mov]
                        results[target].append((file_pos, address, lookback,
                                                matches, offset + size))
        md = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
        for target, hits in results.items():
            print(f'\nDirect BL calls to 0x{target:x}: {len(hits)}')
            selected = hits if include_all else [hit for hit in hits if hit[3]]
            if not include_all:
                print(f'Calls with nearby mov w0, #9: {len(selected)}')
            for _, address, _, _, _ in hits[:50]:
                print(f'  direct call: 0x{address:x}')
            if len(hits) > 50:
                print(f'  ... {len(hits) - 50} more call addresses omitted')
            for file_pos, address, lookback, matches, segment_end in selected[:max_results]:
                back = min(0x60, lookback) if include_all else lookback - matches[-1]
                begin = file_pos - back
                length = min(back + 0x80, segment_end - begin)
                f.seek(begin)
                code = f.read(length)
                print(f'\nInstructions around call 0x{address:x}:')
                for ins in md.disasm(code, address - back):
                    print(f'0x{ins.address:x}: {ins.mnemonic} {ins.op_str}')
            if len(selected) > max_results:
                print(f'\n{len(selected) - max_results} additional disassemblies omitted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', help='path to the inspected libminecraftpe.so')
    parser.add_argument('--target', action='append', type=lambda value: int(value, 0),
                        help='target virtual address; may be passed multiple times')
    parser.add_argument('--all-calls', action='store_true',
                        help='disassemble direct callers even without mov w0, #9 nearby')
    parser.add_argument('--max-results', type=int, default=4,
                        help='maximum disassemblies per target (default: 4)')
    args = parser.parse_args()
    if args.max_results < 0 or args.max_results > 20:
        parser.error('--max-results must be between 0 and 20')
    try:
        inspect(args.file, args.target or [FACTORY_VA], args.all_calls, args.max_results)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'Error: {exc}\n')


if __name__ == '__main__':
    main()
