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


def inspect(path):
    hits = []
    candidates = []
    with open(path, 'rb') as f:
        for offset, va, size in executable_segments(f):
            for start in range(0, size, 8 * 1024 * 1024):
                f.seek(offset + start)
                block = f.read(min(8 * 1024 * 1024, size - start))
                if len(block) != min(8 * 1024 * 1024, size - start):
                    raise ValueError('Truncated executable segment')
                for relative in direct_calls(block, va + start, FACTORY_VA):
                    file_pos = offset + start + relative
                    address = va + start + relative
                    hits.append(address)
                    lookback = min(0x100, start + relative)
                    f.seek(file_pos - lookback)
                    preceding = f.read(lookback)
                    mov = struct.pack('<I', MOV_W0_9)
                    matches = [i for i in range(0, len(preceding) - 3, 4)
                               if preceding[i:i + 4] == mov]
                    if matches:
                        candidates.append((file_pos, address, lookback - matches[-1],
                                           offset + size))
        print(f'Direct BL calls to factory: {len(hits)}')
        print(f'Calls with nearby mov w0, #9: {len(candidates)}')
        if not candidates:
            for address in hits[:20]:
                print(f'  direct call: 0x{address:x}')
            return
        md = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
        for file_pos, address, back, end in candidates[:4]:
            begin = file_pos - back
            length = min(back + 0x90, end - begin)
            f.seek(begin)
            code = f.read(length)
            print(f'\nCandidate at 0x{address:x}:')
            for ins in md.disasm(code, address - back):
                print(f'0x{ins.address:x}: {ins.mnemonic} {ins.op_str}')
        if len(candidates) > 4:
            print(f'\n{len(candidates) - 4} further candidates omitted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', help='path to the inspected libminecraftpe.so')
    args = parser.parse_args()
    try:
        inspect(args.file)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'Error: {exc}\n')


if __name__ == '__main__':
    main()
