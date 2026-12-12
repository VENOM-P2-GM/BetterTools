#!/usr/bin/env python3
"""Read-only ELF signature check for the existing BetterTools packet functions.

A unique match is only a starting point: it does not prove function identity,
TextPacket object layout, C++ ABI compatibility, or successful message sending.
"""
import argparse
import hashlib
import mmap
import struct

PATTERNS = {
    'LoopbackPacketSenderSendToServer': '? ? ? A9 ? ? ? A9 ? ? ? A9 FD 03 00 91 ? ? ? D1 54 D0 3B D5 F3 03 01 AA ? ? ? F9 ? ? ? F8 ? ? ? 39',
    'ClientInstanceGetPacketSender': '? ? ? F9 C0 03 5F D6 ? ? ? F9 ? ? ? F9 ? ? ? F9 20 00 1F D6 ? ? ? F9 ? ? ? F9 ? ? ? F9 20 00 1F D6 ? ? ? A9 ? ? ? F9',
    'MinecraftPacketsCreatePacket': '? ? ? 71 ? ? ? 54 E9 03 00 2A ? ? ? ? ? ? ? 91 ? ? ? ? ? ? ? 78 6B 09 0C 8B',
}


def executable_segments(data):
    if len(data) < 64 or data[:4] != b'\x7fELF' or data[4:6] != b'\x02\x01':
        raise ValueError('Expected a little-endian ELF64 file')
    if struct.unpack_from('<H', data, 18)[0] != 183:
        raise ValueError('Expected an AArch64 (arm64-v8a) ELF')
    phoff = struct.unpack_from('<Q', data, 32)[0]
    entsize, count = struct.unpack_from('<HH', data, 54)
    if entsize < 56 or phoff + entsize * count > len(data):
        raise ValueError('Invalid ELF program header table')
    segments = []
    for i in range(count):
        kind, flags, offset, vaddr, _, filesz, _, _ = struct.unpack_from('<IIQQQQQQ', data, phoff + i * entsize)
        if kind == 1 and flags & 1 and filesz:
            if offset + filesz > len(data):
                raise ValueError('ELF segment extends beyond end of file')
            segments.append((offset, offset + filesz, vaddr))
    if not segments:
        raise ValueError('No executable PT_LOAD segments found')
    return segments


def find_pattern(data, start, end, pattern):
    tokens = [None if v in ('?', '??') else int(v, 16) for v in pattern.split()]
    if not tokens or all(t is None for t in tokens):
        raise ValueError('Pattern needs at least one fixed byte')
    # Use the longest fixed byte run as an anchor, then verify the full pattern.
    runs = []
    i = 0
    while i < len(tokens):
        if tokens[i] is None:
            i += 1
            continue
        j = i
        while j < len(tokens) and tokens[j] is not None:
            j += 1
        runs.append((i, bytes(tokens[i:j])))
        i = j
    anchor_offset, anchor = max(runs, key=lambda item: len(item[1]))
    pos = start + anchor_offset
    found = []
    while True:
        hit = data.find(anchor, pos, end)
        if hit < 0:
            break
        candidate = hit - anchor_offset
        if candidate >= start and candidate + len(tokens) <= end and all(
            value is None or data[candidate + idx] == value for idx, value in enumerate(tokens)
        ):
            found.append(candidate)
        pos = hit + 1
    return found


def inspect(path):
    with open(path, 'rb') as file:
        with mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
            segments = executable_segments(data)
            digest = hashlib.sha256()
            for offset in range(0, len(data), 4 * 1024 * 1024):
                digest.update(data[offset:offset + 4 * 1024 * 1024])
            lines = [f'Size: {len(data)} bytes', f'SHA-256: {digest.hexdigest()}',
                     'Architecture: ELF64 little-endian AArch64',
                     'Executable PT_LOAD segments: ' + str(len(segments))]
            for name, pattern in PATTERNS.items():
                matches = []
                for start, end, vaddr in segments:
                    matches.extend((p, vaddr + p - start) for p in find_pattern(data, start, end, pattern))
                lines.append(f'\n{name}: {len(matches)} match(es)')
                for offset, va in matches[:20]:
                    lines.append(f'  file_offset=0x{offset:x} virtual_address=0x{va:x}')
                if len(matches) > 20:
                    lines.append('  ... additional matches omitted')
            lines.append('\nUnique matches do not verify function identity, ABI, TextPacket layout, or in-game behavior.')
            return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', help='path to an arm64 libminecraftpe.so')
    parser.add_argument('--output', help='optional text report path')
    args = parser.parse_args()
    try:
        report = inspect(args.file)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'Error: {exc}\n')
    print(report)
    if args.output:
        with open(args.output, 'w', encoding='utf-8') as out:
            out.write(report + '\n')


if __name__ == '__main__':
    main()
