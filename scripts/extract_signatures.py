#!/usr/bin/env python3
"""Extract / refresh BetterTools signatures and review offsets for a new
``libminecraftpe.so`` build.

What this tool does
-------------------
1. Validates every pattern defined in ``src/sdk/memory/Signatures.cpp``
   against the supplied ``libminecraftpe.so`` (executable PT_LOAD segments
   only, exactly like the in-game scanner in ``Signatures.cpp``).
2. For patterns that no longer match, it retries with an AArch64-aware
   relaxation: opcode/structure bits are kept while register numbers and
   immediates of well-known instruction classes are wildcarded.  If that
   yields exactly one match, a *new* pattern is generated from the bytes at
   the new location (PC-relative instructions fully wildcarded, one fully
   fixed anchor word guaranteed - the runtime scanner needs one) and the
   generated pattern is verified to be unique in the whole binary.
3. Produces a candidate ``Signatures.updated.cpp`` (original file with only
   the auto-relaxed patterns replaced), a human readable ``report.md``, a
   machine readable ``results.json`` and an ``offsets_report.md``.

Important: offsets are *never* rewritten automatically.  Struct offsets in a
stripped binary can only be confirmed by hand (IDA/Ghidra); this tool gives
you the evidence - global load/store immediate frequencies plus the field
immediates used inside each resolved signature function - so you can spot
shifted fields ("expected 0x440, the function now uses 0x448") quickly.

The tool is stdlib-only.  If NumPy is installed (it is by default in Google
Colab) it is used to speed up the offsets frequency scan.

Usage (Colab or local)::

    python3 extract_signatures.py \
        --so /content/drive/MyDrive/libminecraftpe.so \
        --repo . \
        --out-dir bettertools_update_output
"""

from __future__ import annotations

import argparse
import collections
import hashlib
import json
import mmap
import re
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

try:  # optional acceleration, available in Colab by default
    import numpy as _np
except Exception:  # pragma: no cover - exercised only without numpy
    _np = None


# --------------------------------------------------------------------------
# AArch64 instruction templates
#
# Each template recognises one instruction class from a (value, fixed-mask)
# pair.  ``search_clear`` lists the bits wildcarded when *searching* for a
# moved function (registers / immediates that commonly change between game
# builds); ``gen_clear`` lists the bits wildcarded in a *generated* pattern.
# PC-relative classes clear everything for generation because their targets
# move with every link.
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class InsnTemplate:
    name: str
    match_mask: int
    match_value: int
    search_clear: int
    gen_clear: int


_RN_RD = (0x1F << 5) | 0x1F          # Rn + Rd/Rt fields
_RM = 0x1F << 16                     # Rm field
_RT2 = 0x1F << 10                    # Rt2 field (pair forms)

TEMPLATES: tuple[InsnTemplate, ...] = (
    # B / BL                              0b00101 imm26
    InsnTemplate("b_bl", 0x7C000000, 0x14000000, 0x03FFFFFF, 0xFFFFFFFF),
    # B.cond                              0101010 0 imm19 0 cond
    InsnTemplate("b_cond", 0xFF000010, 0x54000000, 0x00FFFFE0, 0xFFFFFFFF),
    # CBZ / CBNZ                          sf op 011010 imm19 Rt
    InsnTemplate("cbz_cbnz", 0x7E000000, 0x34000000, 0x03FFFFE0, 0xFFFFFFFF),
    # TBZ / TBNZ                          op 011011 b5 imm14 Rt (approx: b31)
    InsnTemplate("tbz_tbnz", 0x7E000000, 0x36000000, 0x03FFFFE0, 0xFFFFFFFF),
    # ADR / ADRP                          op immlo 10000 immhi Rd
    InsnTemplate("adr_adrp", 0x1F000000, 0x10000000, 0x00FFFFE0, 0x00FFFFE0),
    # LDR literal (GP + SIMD)             opc 011000 imm19 Rt
    InsnTemplate("ldr_literal", 0x3F000000, 0x18000000, 0x07FFFFE0, 0xFFFFFFFF),
    # LDR/STR pair (any addressing mode)  opc 101 V 0 mode imm7 Rt2 Rn Rt
    InsnTemplate("ldst_pair", 0x3A000000, 0x28000000,
                 (0x7F << 15) | _RT2 | _RN_RD, (0x7F << 15) | _RT2 | _RN_RD),
    # LDR/STR unsigned immediate          size 111 V 01 imm12 Rn Rt
    InsnTemplate("ldst_uimm", 0x3B000000, 0x39000000,
                 (0xFFF << 10) | _RN_RD, (0xFFF << 10) | _RN_RD),
    # LDR/STR unscaled immediate          size 111 V 00 imm9 00 Rn Rt
    InsnTemplate("ldst_unscaled", 0x3B000C00, 0x38000000,
                 (0x1FF << 12) | _RN_RD, (0x1FF << 12) | _RN_RD),
    # LDR/STR register offset             size 111 V 00 Rm opt S Rn Rt
    InsnTemplate("ldst_reg", 0x3B000C00, 0x38000800,
                 _RM | (0x7 << 13) | (1 << 12) | _RN_RD,
                 _RM | (0x7 << 13) | (1 << 12) | _RN_RD),
    # Load/store exclusive & atomic       size 001000 o2 L o1 Rs o0 Rt2 Rn Rt
    InsnTemplate("ldst_exclusive", 0x3F000000, 0x08000000,
                 _RM | (1 << 15) | _RT2 | _RN_RD, _RM | (1 << 15) | _RT2 | _RN_RD),
    # ADD/SUB immediate                   sf op S 100010 sh imm12 Rn Rd
    InsnTemplate("addsub_imm", 0x1F800000, 0x11000000,
                 (0xFFF << 10) | _RN_RD, (0xFFF << 10) | _RN_RD),
    # MOV wide (MOVN/MOVZ/MOVK)           sf opc 100101 hw imm16 Rd
    InsnTemplate("mov_wide", 0x1F800000, 0x12800000,
                 (0xFFFF << 5) | 0x1F, (0xFFFF << 5) | 0x1F),
    # Logical immediate (AND/ORR/EOR/ANDS) sf opc 100100 N immr imms Rn Rd
    InsnTemplate("logical_imm", 0x1F800000, 0x12000000,
                 0x003FFFFF, 0x003FFFFF),
    # ADD/SUB/logical shifted register    sf opc 0101x shift 0 Rm imm6 Rn Rd
    InsnTemplate("shifted_reg", 0x1E200000, 0x0A000000,
                 _RM | (0x3F << 10) | _RN_RD, _RM | (0x3F << 10) | _RN_RD),
    # Conditional select                  sf op 0 11010100 Rm cond op2 Rn Rd
    InsnTemplate("csel", 0x3FE00000, 0x1A800000,
                 _RM | (0xF << 12) | _RN_RD, _RM | (0xF << 12) | _RN_RD),
    # Conditional compare                 sf op 0 11010100 Rm/imm5 cond 01 Rn nzcv
    InsnTemplate("ccmp", 0x3FE00C00, 0x1A800400,
                 _RM | (0xF << 12) | _RN_RD, _RM | (0xF << 12) | _RN_RD),
    # Data-processing 2-source            sf 0 0 11010110 Rm opcode Rn Rd
    InsnTemplate("dp_2source", 0x7FE00000, 0x1AC00000,
                 _RM | _RN_RD, _RM | _RN_RD),
    # Data-processing 3-source            sf 0 0 11011 op31 Rm o0 Ra Rn Rd
    InsnTemplate("dp_3source", 0x7F000000, 0x1B000000,
                 _RM | (1 << 15) | (0x1F << 10) | _RN_RD,
                 _RM | (1 << 15) | (0x1F << 10) | _RN_RD),
    # Branch register (BR/BLR/RET/...)    1101011 opc 00000 11111 Rn 11111
    InsnTemplate("branch_reg", 0xFE000000, 0xD6000000, _RN_RD, _RN_RD),
)


def template_for(value: int, fixed_mask: int) -> InsnTemplate | None:
    """First template consistent with the fixed bits of ``value``."""
    bits = fixed_mask & 0xFFFFFFFF
    for template in TEMPLATES:
        overlap = bits & template.match_mask
        if overlap and (value & overlap) == (template.match_value & overlap):
            return template
    return None


# --------------------------------------------------------------------------
# ELF64 parsing (stdlib only)
# --------------------------------------------------------------------------

PT_LOAD = 1
PT_NOTE = 4
PF_X = 1
PF_R = 4
SHT_DYNSYM = 11


@dataclass
class Segment:
    index: int
    ptype: int
    flags: int
    offset: int
    vaddr: int
    filesz: int
    memsz: int

    @property
    def is_runtime_scanned(self) -> bool:
        # Mirrors Scan::module() in Signatures.cpp: PT_LOAD with PF_X|PF_R.
        return self.ptype == PT_LOAD and (self.flags & (PF_X | PF_R)) == (PF_X | PF_R)

    @property
    def is_executable(self) -> bool:
        return self.ptype == PT_LOAD and bool(self.flags & PF_X)

    def contains_off(self, off: int) -> bool:
        return self.offset <= off < self.offset + self.filesz


@dataclass
class Section:
    index: int
    name: str
    shtype: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int
    entsize: int


class ElfError(RuntimeError):
    pass


class ElfFile:
    def __init__(self, path: Path):
        self.path = Path(path)
        self._fh = open(self.path, "rb")
        self.size = self.path.stat().st_size
        if self.size < 64:
            raise ElfError(f"{path}: file too small to be an ELF ({self.size} bytes)")
        self.mm = mmap.mmap(self._fh.fileno(), 0, access=mmap.ACCESS_READ)
        ident = self.mm[:16]
        if ident[:4] != b"\x7fELF":
            raise ElfError(f"{path}: not an ELF file (bad magic)")
        if ident[4] != 2:
            raise ElfError(f"{path}: expected ELF64 (EI_CLASS={ident[4]}), file is not 64-bit")
        self.endian = "<" if ident[5] == 1 else ">"
        e = self.endian
        (_etype, _machine, _version, _entry, phoff, shoff, _flags,
         _ehsize, phentsize, phnum, shentsize, shnum, shstrndx) = struct.unpack_from(
            e + "HHIQQQIHHHHHH", self.mm, 16)
        self.machine = _machine
        if _machine != 183:  # EM_AARCH64
            print(f"warning: e_machine={_machine}, expected 183 (AArch64); "
                  "patterns are arm64 byte patterns", file=sys.stderr)
        self.segments = self._parse_segments(phoff, phentsize, phnum)
        self.sections = self._parse_sections(shoff, shentsize, shnum, shstrndx)
        self.build_id = self._parse_build_id()
        self.dynsym = self._parse_dynsym()

    # -- low level helpers -------------------------------------------------
    def _parse_segments(self, phoff: int, phentsize: int, phnum: int) -> list[Segment]:
        if phoff == 0 or phnum == 0:
            raise ElfError("no program headers found")
        fmt = self.endian + "IIQQQQQQ"
        size = struct.calcsize(fmt)
        segments: list[Segment] = []
        for i in range(phnum):
            off = phoff + i * (phentsize or size)
            ptype, flags, poff, vaddr, _paddr, filesz, memsz, _align = struct.unpack_from(
                fmt, self.mm, off)
            segments.append(Segment(i, ptype, flags, poff, vaddr, filesz, memsz))
        return segments

    def _parse_sections(self, shoff: int, shentsize: int, shnum: int,
                        shstrndx: int) -> list[Section]:
        if shoff == 0:
            return []
        fmt = self.endian + "IIQQQQIIQQ"
        size = struct.calcsize(fmt)
        count = shnum if shnum else struct.unpack_from(
            self.endian + "Q", self.mm, shoff + 32)[0]  # extended numbering
        raw: list[tuple] = []
        for i in range(count):
            raw.append(struct.unpack_from(fmt, self.mm, shoff + i * (shentsize or size)))
        strtab = b""
        if 0 <= shstrndx < len(raw):
            _, _, _, _, stroff, strsize, _, _, _, _ = raw[shstrndx]
            strtab = bytes(self.mm[stroff:stroff + strsize])

        def cstr(tab: bytes, off: int) -> str:
            if off >= len(tab):
                return ""
            end = tab.find(b"\x00", off)
            return tab[off:] if end < 0 else tab[off:end]

        sections: list[Section] = []
        for i, (noff, shtype, flags, addr, off, sz, link, _info, _al, entsize) in enumerate(raw):
            sections.append(Section(i, cstr(strtab, noff).decode("utf-8", "replace"),
                                    shtype, flags, addr, off, sz, link, entsize))
        return sections

    def _parse_build_id(self) -> str | None:
        for seg in self.segments:
            if seg.ptype != PT_NOTE:
                continue
            pos, end = seg.offset, seg.offset + seg.filesz
            while pos + 12 <= end:
                namesz, descsz, ntype = struct.unpack_from(self.endian + "III", self.mm, pos)
                name = bytes(self.mm[pos + 12:pos + 12 + namesz]).rstrip(b"\x00")
                desc_off = pos + 12 + ((namesz + 3) & ~3)
                if name == b"GNU" and ntype == 3 and descsz:
                    return bytes(self.mm[desc_off:desc_off + descsz]).hex()
                pos = desc_off + ((descsz + 3) & ~3)
        return None

    def _parse_dynsym(self) -> list[dict]:
        symbols: list[dict] = []
        for sec in self.sections:
            if sec.shtype != SHT_DYNSYM or sec.entsize == 0:
                continue
            if not (0 <= sec.link < len(self.sections)):
                continue
            strsec = self.sections[sec.link]
            strings = bytes(self.mm[strsec.offset:strsec.offset + strsec.size])
            fmt = self.endian + "IBBHQQ"
            step = struct.calcsize(fmt)
            for off in range(sec.offset, sec.offset + sec.size, sec.entsize or step):
                name_off, _info, _other, _shndx, value, size = struct.unpack_from(
                    fmt, self.mm, off)
                if name_off >= len(strings):
                    continue
                end = strings.find(b"\x00", name_off)
                name = strings[name_off:] if end < 0 else strings[name_off:end]
                symbols.append({"name": name.decode("utf-8", "replace"),
                                "value": value, "size": size})
            break  # only the (single) .dynsym table
        return symbols

    # -- mapping helpers ---------------------------------------------------
    @property
    def scanned_segments(self) -> list[Segment]:
        return [s for s in self.segments if s.is_runtime_scanned]

    def va_to_offset(self, va: int, seg: Segment | None = None) -> int | None:
        for s in ([seg] if seg else self.segments):
            if s is None:
                continue
            if s.vaddr <= va < s.vaddr + s.filesz:
                return s.offset + (va - s.vaddr)
        return None

    def offset_to_va(self, off: int) -> int | None:
        for s in self.segments:
            if s.contains_off(off):
                return s.vaddr + (off - s.offset)
        return None

    def segment_of_va(self, va: int) -> Segment | None:
        for s in self.segments:
            if s.vaddr <= va < s.vaddr + s.filesz:
                return s
        return None

    def read_words(self, va: int, word_count: int) -> list[int] | None:
        seg = self.segment_of_va(va)
        if seg is None:
            return None
        off = seg.offset + (va - seg.vaddr)
        if off + word_count * 4 > seg.offset + seg.filesz:
            return None
        return list(struct.unpack_from(f"{self.endian}{word_count}I", self.mm, off))

    def close(self) -> None:
        try:
            self.mm.close()
        finally:
            self._fh.close()


# --------------------------------------------------------------------------
# Signature patterns
# --------------------------------------------------------------------------

@dataclass
class SignatureDef:
    sid: str
    pattern: str
    adjustment: int = 0

    @property
    def tokens(self) -> list[str]:
        return self.pattern.split()

    @property
    def is_empty(self) -> bool:
        return not self.pattern.strip()


@dataclass
class CompiledPattern:
    """Pattern as per-word (value, mask) pairs; mask bit = byte is fixed."""

    definition: SignatureDef
    words: list[tuple[int, int]]  # (value, mask)

    @property
    def size(self) -> int:
        return len(self.words) * 4

    def fixed_bytes(self) -> list[tuple[int, int, int]]:
        """(offset, value, mask) for every non-zero byte mask lane."""
        out: list[tuple[int, int, int]] = []
        for wi, (value, mask) in enumerate(self.words):
            for b in range(4):
                lane = (mask >> (8 * b)) & 0xFF
                if lane:
                    out.append((wi * 4 + b, (value >> (8 * b)) & 0xFF, lane))
        return out

    def has_anchor(self) -> bool:
        """Runtime scanner needs at least one fully fixed instruction word."""
        return any(mask == 0xFFFFFFFF for _v, mask in self.words)

    def to_string(self) -> str:
        tokens: list[str] = []
        for value, mask in self.words:
            for b in range(4):
                if ((mask >> (8 * b)) & 0xFF) == 0xFF:
                    tokens.append(f"{(value >> (8 * b)) & 0xFF:02X}")
                else:
                    tokens.append("?")
        return " ".join(tokens)


def compile_pattern(defn: SignatureDef) -> CompiledPattern | None:
    tokens = defn.tokens
    if not tokens:
        return None
    if len(tokens) % 4 != 0:
        raise ValueError(f"{defn.sid}: pattern length {len(tokens)} is not a multiple of 4")
    words: list[tuple[int, int]] = []
    for i in range(0, len(tokens), 4):
        value = mask = 0
        for b, tok in enumerate(tokens[i:i + 4]):
            if tok in ("?", "??"):
                continue
            byte = int(tok, 16)  # ValueError propagates with context in caller
            if byte > 0xFF:
                raise ValueError(f"{defn.sid}: token {tok!r} is not a byte")
            value |= byte << (8 * b)
            mask |= 0xFF << (8 * b)
        words.append((value, mask))
    return CompiledPattern(defn, words)


def compiled_from_words(defn: SignatureDef, words: list[tuple[int, int]]) -> CompiledPattern:
    return CompiledPattern(defn, list(words))


def find_matches(elf: ElfFile, compiled: CompiledPattern,
                 max_matches: int = 5) -> list[int]:
    """All pattern-start VAs (before adjustment) in scanned segments.

    Uses the longest fully-fixed byte run as a ``bytes.find`` needle (via the
    mmap, so no segment copies), then verifies every fixed byte - the same
    semantics as the runtime scanner, including 4-byte alignment.
    """
    fixed = compiled.fixed_bytes()
    if not fixed:
        return []
    # Longest run of fully fixed bytes (best needle), earliest on tie.
    best_start, best_len, run_start, run_len = fixed[0][0], 0, fixed[0][0], 0
    prev_off = None
    full = [(off, val) for off, val, lane in fixed if lane == 0xFF]
    for off, _val in full:
        if prev_off is None or off != prev_off + 1:
            run_start, run_len = off, 0
        run_len += 1
        if run_len > best_len:
            best_start, best_len = run_start, run_len
        prev_off = off
    if best_len == 0:
        # No fully fixed byte at all (degenerate, heavily wildcarded word
        # masks only) - cannot search efficiently; treat as no match.
        return []
    needle = bytes(dict(full[off] for off in range(best_start, best_start + best_len))
                     for off in range(best_start, best_start + best_len)
                     ) if False else bytes(
        val for off, val in sorted(full) if best_start <= off < best_start + best_len)

    matches: list[int] = []
    size = compiled.size
    for seg in elf.scanned_segments:
        seg_start, seg_end = seg.offset, seg.offset + seg.filesz
        pos = elf.mm.find(needle, seg_start, seg_end)
        while pos != -1:
            cand_off = pos - best_start
            if cand_off >= seg_start and cand_off + size <= seg_end:
                va = seg.vaddr + (cand_off - seg.offset)
                if va % 4 == 0 and _verify(elf, compiled, cand_off):
                    matches.append(va)
                    if len(matches) >= max_matches:
                        return matches
            pos = elf.mm.find(needle, pos + 1, seg_end)
    return matches


def _verify(elf: ElfFile, compiled: CompiledPattern, cand_off: int) -> bool:
    for wi, (value, mask) in enumerate(compiled.words):
        if mask == 0:
            continue
        word = struct.unpack_from(elf.endian + "I", elf.mm, cand_off + wi * 4)[0]
        if (word & mask) != (value & mask):
            return False
    return True


def masked_variant(compiled: CompiledPattern, *, for_generation: bool = False) -> CompiledPattern:
    """Same pattern with instruction-class volatile bits wildcarded."""
    words: list[tuple[int, int]] = []
    for value, mask in compiled.words:
        template = template_for(value, mask)
        if template is None:
            words.append((value, mask))
            continue
        clear = template.gen_clear if for_generation else template.search_clear
        words.append((value, mask & ~clear & 0xFFFFFFFF))
    return compiled_from_words(compiled.definition, words)


def generate_pattern(elf: ElfFile, defn: SignatureDef, match_va: int,
                     orig_size: int, extend_words: int = 0) -> str | None:
    """Build a new pattern string from the bytes at ``match_va``.

    Volatile bits (registers/immediates of known classes, whole PC-relative
    instructions) become ``?``; afterwards one word is restored to fully
    fixed bytes so the runtime scanner gets an anchor word.
    """
    total_words = orig_size // 4 + extend_words
    src = elf.read_words(match_va, total_words)
    if src is None:
        return None
    words: list[tuple[int, int]] = []
    for value in src:
        template = template_for(value, 0xFFFFFFFF)
        if template is None:
            words.append((value, 0xFFFFFFFF))
        else:
            words.append((value, 0xFFFFFFFF & ~template.gen_clear))
    if not any(mask == 0xFFFFFFFF for _v, mask in words):
        # Restore the word that keeps the most bits (never a fully
        # wildcarded PC-relative word) as the anchor.
        best_i, best_bits = -1, -1
        for i, (_v, mask) in enumerate(words):
            bits = bin(mask).count("1")
            if mask != 0 and bits > best_bits:
                best_i, best_bits = i, bits
        if best_i >= 0:
            words[best_i] = (words[best_i][0], 0xFFFFFFFF)
    return compiled_from_words(defn, words).to_string()


# --------------------------------------------------------------------------
# Parsing the existing repository sources
# --------------------------------------------------------------------------

_SIGNATURE_RE = re.compile(
    r'SignatureDefinition\{\s*SignatureId::(?P<sid>\w+)\s*,\s*"(?P<pattern>[^"]*)"'
    r'(?:\s*,\s*(?P<adj>-?\d+))?\s*\}')


def parse_signatures_cpp(text: str) -> list[SignatureDef]:
    defs: list[SignatureDef] = []
    for m in _SIGNATURE_RE.finditer(text):
        defs.append(SignatureDef(m.group("sid"), m.group("pattern"),
                                 int(m.group("adj") or 0)))
    return defs


@dataclass
class OffsetDef:
    namespace: str       # e.g. bettertools::sdk::offsets::Weather
    name: str
    value: int | None    # None when the literal is not a plain integer
    raw: str
    type_name: str
    file: str

    @property
    def short_namespace(self) -> str:
        prefix = "bettertools::sdk::offsets"
        if self.namespace.startswith(prefix):
            rest = self.namespace[len(prefix):].lstrip(":")
            return rest or "(root)"
        return self.namespace


_CONST_RE = re.compile(
    r'inline\s+constexpr\s+(std::[\w:]+)\s+(\w+)\s*=\s*([^;]+);')
_NAMESPACE_RE = re.compile(r'namespace\s+([A-Za-z_][\w:]*(?:::\w+)*)\s*\{')
_INT_RE = re.compile(r'^-?(?:0[xX][0-9a-fA-F]+|\d+)[uUlL]*$')


def parse_offsets_header(path: Path) -> list[OffsetDef]:
    text = path.read_text(encoding="utf-8", errors="replace")
    offsets: list[OffsetDef] = []
    ns_stack: list[str] = []
    # Tokenise in document order: namespace opens, constants, closing
    # braces.  The offsets headers contain no non-namespace braces, so each
    # '}' closes the innermost open namespace.
    tokens: list[tuple[int, int, str, object]] = []
    for m in _NAMESPACE_RE.finditer(text):
        tokens.append((m.start(), 0, "open:" + m.group(1), None))
    for m in _CONST_RE.finditer(text):
        tokens.append((m.start(), 1, "const", m))
    for pos, ch in enumerate(text):
        if ch == "}":
            tokens.append((pos, 2, "close", None))
    tokens.sort(key=lambda t: (t[0], t[1]))
    for _pos, _prio, kind, m in tokens:
        if kind.startswith("open:"):
            ns_stack.append(kind[5:])
        elif kind == "close":
            if ns_stack:
                ns_stack.pop()
        elif kind == "const" and m is not None:
            type_name, name, raw = m.group(1), m.group(2), m.group(3).strip()
            value: int | None = None
            if _INT_RE.match(raw):
                cleaned = re.sub(r'[uUlL]+$', '', raw)
                try:
                    value = int(cleaned, 0)
                except ValueError:
                    value = None
            offsets.append(OffsetDef(
                namespace="::".join(ns_stack), name=name, value=value,
                raw=raw, type_name=type_name, file=str(path)))
    return offsets


def find_repo_file(explicit: Path | None, candidates: list[str],
                   arg_name: str) -> Path:
    seen: list[Path] = []
    if explicit is not None:
        if explicit.is_file():
            return explicit
        raise FileNotFoundError(f"--{arg_name} {explicit} does not exist or is not a file")
    for cand in candidates:
        p = Path(cand)
        seen.append(p)
        if p.is_file():
            return p
    raise FileNotFoundError(
        f"could not locate {arg_name}; tried: " + ", ".join(str(p) for p in seen) +
        " (pass --repo or the explicit path)")


def locate_repo(repo_arg: str | None) -> tuple[Path, Path, Path]:
    """Return (repo_root, Signatures.cpp, offsets_dir)."""
    roots: list[Path] = []
    if repo_arg:
        roots.append(Path(repo_arg))
    script_dir = Path(__file__).resolve().parent
    roots += [Path.cwd(), script_dir.parent, script_dir]
    sig = find_repo_file(None, [r / "src/sdk/memory/Signatures.cpp" for r in roots],
                         "Signatures.cpp")
    repo_root = sig.parents[3]
    offsets_dir = repo_root / "include/bettertools/sdk/offsets"
    if not offsets_dir.is_dir():
        raise FileNotFoundError(f"offsets directory not found: {offsets_dir}")
    return repo_root, sig, offsets_dir


# --------------------------------------------------------------------------
# AArch64 load/store immediate decoding (offsets evidence)
# --------------------------------------------------------------------------


def _sign_extend(value: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    return (value & ((1 << bits) - 1)) - (1 << bits) if value & sign else value


def decode_ldst(word: int) -> tuple[str, int, int, int] | None:
    """Decode a GP load/store immediate -> (category, imm, rn, rt).

    Only general-purpose forms (V=0) are decoded; SIMD/FP accesses are
    skipped because their scaled-immediate encoding differs.  This is a
    heuristic evidence scan, not a disassembler.
    """
    if (word >> 26) & 1:  # V=1 -> SIMD/FP, skip
        return None
    # Unsigned immediate: size 111 V 01 imm12 Rn Rt
    if (word & 0x3B000000) == 0x39000000:
        size = (word >> 30) & 0x3
        imm = ((word >> 10) & 0xFFF) << size
        return ("uimm", imm, (word >> 5) & 0x1F, word & 0x1F)
    # Unscaled immediate: size 111 V 00 imm9 00 Rn Rt
    if (word & 0x3B000C00) == 0x38000000:
        imm = _sign_extend((word >> 12) & 0x1FF, 9)
        return ("unscaled", imm, (word >> 5) & 0x1F, word & 0x1F)
    # Pair, signed offset: opc 101 V 0 010 imm7 Rt2 Rn Rt
    if ((word >> 27) & 0x7) == 0b101 and ((word >> 25) & 1) == 0 \
            and ((word >> 23) & 0x3) == 0b10:
        opc = (word >> 30) & 0x3
        if opc == 0b11 or (opc == 0b01 and not (word >> 22) & 1):
            return None
        scale = 3 if opc == 0b10 else 2
        imm = _sign_extend((word >> 15) & 0x7F, 7) << scale
        return ("pair", imm, (word >> 5) & 0x1F, word & 0x1F)
    return None


def decode_addsub_imm(word: int) -> int | None:
    """ADD/SUB immediate value (field address arithmetic), or None."""
    if ((word >> 23) & 0x3F) == 0b100010:
        imm = (word >> 10) & 0xFFF
        if (word >> 22) & 1:
            imm <<= 12
        return imm
    return None


def scan_immediate_counts(elf: ElfFile, max_imm: int = 0x4000,
                          progress: bool = True) -> tuple[collections.Counter, collections.Counter]:
    """Count ldst/addsub immediates over all scanned segments."""
    ldst_counts: collections.Counter = collections.Counter()
    add_counts: collections.Counter = collections.Counter()
    for seg in elf.scanned_segments:
        seg_end = seg.offset + seg.filesz
        if _np is not None:
            _scan_chunk_numpy(elf, seg.offset, seg_end, max_imm, ldst_counts, add_counts)
        else:
            pos = seg.offset
            total = seg_end - seg.offset
            while pos + 4 <= seg_end:
                word = struct.unpack_from(elf.endian + "I", elf.mm, pos)[0]
                decoded = decode_ldst(word)
                if decoded:
                    _cat, imm, _rn, _rt = decoded
                    if 0 <= imm <= max_imm:
                        ldst_counts[imm] += 1
                add_imm = decode_addsub_imm(word)
                if add_imm is not None and 0 < add_imm <= max_imm:
                    add_counts[add_imm] += 1
                pos += 4
                if progress and (pos - seg.offset) % (64 * 1024 * 1024) < 4:
                    done = (pos - seg.offset) // (1024 * 1024)
                    print(f"  offsets scan: segment {seg.index} {done}/{total // (1024 * 1024)} MiB",
                          file=sys.stderr)
    return ldst_counts, add_counts


def _scan_chunk_numpy(elf: ElfFile, start: int, end: int, max_imm: int,
                      ldst_counts: collections.Counter,
                      add_counts: collections.Counter) -> None:
    chunk = 16 * 1024 * 1024
    dtype = "<u4" if elf.endian == "<" else ">u4"
    for pos in range(start, end - 3, chunk):
        n = min(chunk, end - pos)
        n -= n % 4
        if n <= 0:
            break
        w = _np.frombuffer(elf.mm[pos:pos + n], dtype=dtype).astype(_np.uint32)
        gp = ((w >> _np.uint32(26)) & _np.uint32(1)) == 0
        # unsigned immediate
        m = gp & ((w & _np.uint32(0x3B000000)) == _np.uint32(0x39000000))
        if m.any():
            imm = (((w[m] >> _np.uint32(10)) & _np.uint32(0xFFF))
                   << ((w[m] >> _np.uint32(30)) & _np.uint32(3))).astype(_np.int64)
            counts = _np.bincount(imm[imm <= max_imm], minlength=max_imm + 1)
            ldst_counts.update({int(v): int(c) for v, c in enumerate(counts) if c})
        # unscaled immediate
        m = gp & ((w & _np.uint32(0x3B000C00)) == _np.uint32(0x38000000))
        if m.any():
            v = ((w[m] >> _np.uint32(12)) & _np.uint32(0x1FF)).astype(_np.int64)
            imm = _np.where(v & 0x100, v - 0x200, v)
            sel = imm[(imm >= 0) & (imm <= max_imm)]
            counts = _np.bincount(sel, minlength=max_imm + 1)
            ldst_counts.update({int(i): int(c) for i, c in enumerate(counts) if c})
        # pair, signed offset
        m = (gp & (((w >> _np.uint32(27)) & _np.uint32(0x7)) == _np.uint32(0x5))
             & (((w >> _np.uint32(25)) & _np.uint32(1)) == 0)
             & (((w >> _np.uint32(23)) & _np.uint32(0x3)) == _np.uint32(0x2))
             & (((w >> _np.uint32(30)) & _np.uint32(0x3)) != _np.uint32(0x3))
             & ~((((w >> _np.uint32(30)) & _np.uint32(0x3)) == _np.uint32(0x1))
                 & (((w >> _np.uint32(22)) & _np.uint32(0x1)) == 0)))
        if m.any():
            sel_w = w[m]
            v = ((sel_w >> _np.uint32(15)) & _np.uint32(0x7F)).astype(_np.int64)
            imm7 = _np.where(v & 0x40, v - 0x80, v)
            scale = _np.where(((sel_w >> _np.uint32(30)) & _np.uint32(0x3)) == 2, 3, 2)
            imm = imm7 << scale
            sel = imm[(imm >= 0) & (imm <= max_imm)]
            counts = _np.bincount(sel, minlength=max_imm + 1)
            ldst_counts.update({int(i): int(c) for i, c in enumerate(counts) if c})
        # add/sub immediate (separate counter)
        m = ((w >> _np.uint32(23)) & _np.uint32(0x3F)) == _np.uint32(0b100010)
        if m.any():
            sel_w = w[m]
            imm = ((sel_w >> _np.uint32(10)) & _np.uint32(0xFFF)).astype(_np.int64)
            imm = _np.where(((sel_w >> _np.uint32(22)) & _np.uint32(1)) == 1, imm << 12, imm)
            sel = imm[(imm > 0) & (imm <= max_imm)]
            counts = _np.bincount(sel, minlength=max_imm + 1)
            add_counts.update({int(i): int(c) for i, c in enumerate(counts) if c})


def function_immediates(elf: ElfFile, va: int,
                        window: int = 0x400) -> dict[int, list[dict]]:
    """Load/store immediates used in the first ``window`` bytes at ``va``."""
    seg = elf.segment_of_va(va)
    if seg is None:
        return {}
    remaining = seg.vaddr + seg.filesz - va
    words = elf.read_words(va, max(0, min(window, remaining)) // 4)
    if not words:
        return {}
    out: dict[int, list[dict]] = {}
    for i, word in enumerate(words):
        decoded = decode_ldst(word)
        if decoded is None:
            continue
        category, imm, rn, rt = decoded
        if imm < 0:
            continue
        out.setdefault(imm, []).append(
            {"va": va + i * 4, "category": category, "rn": rn, "rt": rt})
    return out


# Signature-id -> offsets namespaces whose fields the function plausibly
# touches.  Used only to prioritise the offsets review; unmapped signatures
# still contribute their immediate inventory to offsets_report.md.
SIG_STRUCT_MAP: list[tuple[str, list[str]]] = [
    (r"^ClientInstance", ["ClientInstance"]),
    (r"^Weather", ["Weather"]),
    (r"^BlockSource", ["BlockSource"]),
    (r"^Dimension", ["Dimension"]),
    (r"^(LevelChunk|SubChunk)", ["LevelChunk", "SubChunk"]),
    (r"^BlockTessellator", ["BlockTessellator"]),
    (r"^Tessellator", ["Tessellator"]),
    (r"^TextureUVCoordinateSet", ["TextureUVCoordinateSet", "IsotropicFaceData", "FlipFace"]),
    (r"^MinecraftUIRenderContext", ["MinecraftUIRenderContext", "ScreenContext"]),
    (r"^GuiData", ["GuiData", "GuiMessage"]),
    (r"^(GameMode|SurvivalMode)", ["GameMode"]),
    (r"^Block(Graphic|Occluder|Thin)", ["Block", "BlockType", "NameInfo", "BlockGraphics"]),
    (r"^HashedString", ["HashedString"]),
    (r"^ItemStack", ["Inventory"]),
    (r"^RenderChunk", ["RenderChunkCoordinator", "RenderChunkBuilder", "RenderChunkGeometry"]),
    (r"^(RenderLevel|LevelRenderer)", ["LevelRenderer", "LevelRendererPlayer"]),
    (r"^(LocalPlayer|Actor|PrimedTnt)", ["Actor", "SynchedActorData", "DataItem"]),
    (r"^Player(Get|List)", ["Player", "PlayerListEntry", "PlayerListPacket"]),
    (r"^HitResult", ["HitResult", "HitResultWrapper"]),
    (r"^(UpdatePlayerFromCamera|ActorGetHeadRotation|ActorSetHeadRotation)", ["CameraComponent"]),
    (r"^Level", ["Level"]),
]


def mapped_namespaces(sid: str) -> list[str]:
    out: list[str] = []
    for pattern, namespaces in SIG_STRUCT_MAP:
        if re.search(pattern, sid):
            out.extend(namespaces)
    return out


_NON_FIELD_HINTS = ("size", "mask", "pagesize", "alignment", "maxnodes",
                    "elementsize", "index", "count", "slot")


def classify_offset(off: OffsetDef) -> str:
    if off.value is None:
        return "unparsed"
    if off.value == 0:
        return "zero"
    lowered = off.name.lower()
    if any(hint in lowered for hint in _NON_FIELD_HINTS):
        return "non-field"
    if off.type_name != "std::size_t":
        return "non-field"
    return "field"


# --------------------------------------------------------------------------
# Version strings + dynamic symbol hints
# --------------------------------------------------------------------------

_VERSION_RE = re.compile(rb"\d+\.\d+\.\d+(?:\.\d+)?")


def _version_boundary_ok(blob: bytes, start: int, end: int) -> bool:
    """Plausible string boundaries around a version match.

    Used when scanning executable segments (libminecraftpe.so keeps its
    .rodata inside the big R+X PT_LOAD), where raw code bytes produce many
    coincidental digit/dot sequences.  A real version string is delimited
    by a NUL/quote/space on at least one side and is not glued to another
    digit or dot.
    """
    prev = blob[start - 1] if start > 0 else 0
    nxt = blob[end] if end < len(blob) else 0
    if prev in b"0123456789." or nxt in b"0123456789.":
        return False
    delimiters = (0, 34, 39, 32, 10, 13, 9)  # NUL " ' space LF CR TAB
    return prev in delimiters or nxt in delimiters + (44, 59)  # , ;


def _version_counts(elf: ElfFile) -> tuple[collections.Counter, dict[bytes, int]]:
    counts: collections.Counter = collections.Counter()
    first_off: dict[bytes, int] = {}
    # Prefer the .rodata sections when the ELF still carries section
    # headers (the optimised layout puts .rodata inside the executable
    # PT_LOAD, so scanning only non-executable segments misses it).
    sources: list[tuple[int, bytes, bool]] = []  # (file offset, blob, strict)
    rodata_sections = [s for s in elf.sections
                       if s.name.startswith(".rodata") and s.size]
    if rodata_sections:
        for sec in rodata_sections:
            sources.append((sec.offset,
                            bytes(elf.mm[sec.offset:sec.offset + sec.size]),
                            False))
    else:
        for seg in elf.segments:
            if seg.ptype != PT_LOAD:
                continue
            sources.append((seg.offset,
                            bytes(elf.mm[seg.offset:seg.offset + seg.filesz]),
                            seg.is_executable))
    for base_off, blob, strict in sources:
        for m in _VERSION_RE.finditer(blob):
            if strict and not _version_boundary_ok(blob, m.start(), m.end()):
                continue
            ver = m.group(0)
            counts[ver] += 1
            first_off.setdefault(ver, base_off + m.start())
    return counts, first_off


def _candidate_entry(elf: ElfFile, ver: bytes, count: int, off: int) -> dict:
    start = max(0, off - 24)
    end = min(elf.size, off + len(ver) + 24)
    context = bytes(elf.mm[start:end])
    printable = "".join(chr(c) if 32 <= c < 127 else "." for c in context)
    return {"version": ver.decode(), "count": count,
            "file_offset": off, "va": elf.offset_to_va(off),
            "context": printable}


def find_version_candidates(elf: ElfFile, top: int = 10) -> list[dict]:
    counts, first_off = _version_counts(elf)
    return [_candidate_entry(elf, ver, count, first_off[ver])
            for ver, count in counts.most_common(top)]


def _is_bedrock_version(ver: bytes) -> bool:
    """True for Bedrock-shaped versions: 1.<10..99>.<0..999>[.<0..99>].

    The generic candidate list is dominated by OpenSSL OID strings
    (2.16.840.1..., 1.2.840.113549...) on a real libminecraftpe.so run;
    this filter surfaces the actual game version shape instead.
    """
    try:
        parts = [int(p) for p in ver.decode("ascii").split(".")]
    except (UnicodeDecodeError, ValueError):
        return False
    return (len(parts) in (3, 4) and parts[0] == 1 and 10 <= parts[1] <= 99
            and parts[2] <= 999 and (len(parts) == 3 or parts[3] <= 99))


def find_bedrock_version_candidates(elf: ElfFile, top: int = 5) -> list[dict]:
    counts, first_off = _version_counts(elf)
    filtered = [(ver, count) for ver, count in counts.most_common()
                if _is_bedrock_version(ver)]
    return [_candidate_entry(elf, ver, count, first_off[ver])
            for ver, count in filtered[:top]]


_TOKEN_SPLIT_RE = re.compile(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])")


def signature_tokens(sid: str) -> list[str]:
    # Long tokens only (>=5 chars), de-duplicated: short tokens such as
    # "Item"/"In"/"Hand" (and repeated tokens) produced false-positive
    # dynsym hints (e.g. breakpad's ExceptionHandler for
    # ItemInHandRenderOffhandItem) on a real libminecraftpe.so run.
    tokens: list[str] = []
    for token in _TOKEN_SPLIT_RE.split(sid):
        lowered = token.lower()
        if len(lowered) >= 5 and lowered not in tokens:
            tokens.append(lowered)
    return tokens


def dynsym_hints(elf: ElfFile, sid: str, limit: int = 3) -> list[dict]:
    tokens = signature_tokens(sid)
    if not tokens or not elf.dynsym:
        return []
    hits: list[tuple[int, str, int]] = []
    for sym in elf.dynsym:
        if not sym["value"]:
            continue
        lowered = sym["name"].lower()
        score = sum(1 for t in tokens if t in lowered)
        if score >= 2 or (tokens and tokens[0] in lowered and len(tokens) == 1):
            hits.append((score, sym["name"], sym["value"]))
    hits.sort(key=lambda h: (-h[0], h[1]))
    return [{"score": s, "name": n, "va": v} for s, n, v in hits[:limit]]


# --------------------------------------------------------------------------
# Manual signature finder (for EMPTY patterns, no IDA/Ghidra required)
#
# Everything below runs inside Colab on the phone: it looks for a missing
# function by (a) dynamic-symbol names, (b) xrefs to keyword strings, and
# (c) neighbourhood analysis - functions near already-resolved relatives
# that share callees with them (e.g. an offhand-render helper calling the
# same transform/offhand-slot helpers as the first-person renderers).
# The output is a ranked candidate list with evidence and a ready-made
# pattern per candidate; a human (or the reviewing agent) confirms the
# top hit from the evidence in the report.
# --------------------------------------------------------------------------

MANUAL_KEYWORDS: dict[str, list[str]] = {
    "RaknetUpdate": ["raknet", "rakpeer", "update"],
    "ItemInHandRenderOffhandItem": ["offhand"],
}

# Evidence strength per keyword.  Generic words ("update", "render", ...)
# appear in thousands of unrelated dynsym names (cohtml/v8/webrtc), so a
# hit on them alone must barely score; distinctive words are strong.
_SPECIFIC_KEYWORD_WEIGHTS: dict[str, int] = {
    "raknet": 60,
    "rakpeer": 60,
    "offhand": 50,
    "mainhand": 40,
    "firstperson": 40,
    "nametag": 50,
}


def _keyword_weight(keyword: str) -> int:
    lowered = keyword.lower()
    if lowered in _SPECIFIC_KEYWORD_WEIGHTS:
        return _SPECIFIC_KEYWORD_WEIGHTS[lowered]
    return 30 if len(lowered) >= 8 else 8


def _dynsym_base_key(name: str) -> str:
    """Collapse C1/C2/D1/D2 constructor/destructor aliases to one key."""
    return re.sub(r"([CD])[12](?=E)", r"\1*", name)


def _camel_tokens(sid: str) -> list[str]:
    return [t for t in _TOKEN_SPLIT_RE.split(sid) if len(t) >= 2]


def decode_bl_target(word: int, pc: int) -> int | None:
    if (word >> 26) & 0x3F != 0b100101:  # BL
        return None
    return pc + (_sign_extend(word & 0x3FFFFFF, 26) << 2)


def _decode_adrp(word: int, pc: int) -> tuple[int, int] | None:
    """(rd, page_target) for ADRP, else None."""
    if ((word >> 24) & 0x1F) != 0b10000:
        return None
    imm = (((word >> 5) & 0x7FFFF) << 2) | ((word >> 29) & 0x3)
    page = (pc & ~0xFFF) + (_sign_extend(imm, 21) << 12)
    return word & 0x1F, page


def _decode_add_imm_reg(word: int) -> tuple[int, int, int] | None:
    """(rd, rn, imm) for ADD immediate (not SUB), else None."""
    if ((word >> 23) & 0x3F) != 0b100010 or (word >> 30) & 1 or (word >> 29) & 1:
        return None
    imm = (word >> 10) & 0xFFF
    if (word >> 22) & 1:
        imm <<= 12
    return word & 0x1F, (word >> 5) & 0x1F, imm


def _word_at(elf: ElfFile, va: int) -> int | None:
    seg = elf.segment_of_va(va)
    if seg is None:
        return None
    off = seg.offset + (va - seg.vaddr)
    if off + 4 > seg.offset + seg.filesz:
        return None
    return struct.unpack_from(elf.endian + "I", elf.mm, off)[0]


def callees_in_function(elf: ElfFile, va: int, max_bytes: int = 0x800,
                        stop_after_rets: int = 3) -> collections.Counter:
    """BL targets in the window at ``va`` (raw decode, no disassembler)."""
    seg = elf.segment_of_va(va)
    if seg is None:
        return collections.Counter()
    remaining = seg.vaddr + seg.filesz - va
    words = elf.read_words(va, max(0, min(max_bytes, remaining)) // 4) or []
    targets: collections.Counter = collections.Counter()
    rets = 0
    for i, word in enumerate(words):
        target = decode_bl_target(word, va + i * 4)
        if target is not None:
            targets[target] += 1
        elif word == 0xD65F03C0:  # RET
            rets += 1
            if rets >= stop_after_rets:
                break
    return targets


def _is_prologue_word(word: int) -> bool:
    template = template_for(word, 0xFFFFFFFF)
    if template is not None and template.name == "ldst_pair":
        # STP in any addressing mode right after a RET/B boundary is a
        # plausible frame-setup prologue (pre-indexed or offset + SUB SP).
        return True
    if template is not None and template.name == "addsub_imm":
        # SUB SP, SP, #imm (stack allocation) - sub has bit30 set
        return bool((word >> 30) & 1)
    return False


def find_function_starts(elf: ElfFile, lo_va: int, hi_va: int) -> list[int]:
    """Heuristic function starts: prologue right after RET/B/NOP padding."""
    starts: list[int] = []
    seg = None
    for candidate in elf.segments:
        if candidate.ptype != PT_LOAD:
            continue
        if candidate.vaddr + candidate.filesz > lo_va \
                and candidate.vaddr < hi_va:
            seg = candidate
            break
    if seg is None:
        return starts
    lo_va = max(lo_va, seg.vaddr)
    hi_va = min(hi_va, seg.vaddr + seg.filesz)
    words = elf.read_words(lo_va, max(0, (hi_va - lo_va) // 4)) or []
    prev_was_end = True  # window start is treated as a boundary candidate
    for i, word in enumerate(words):
        va = lo_va + i * 4
        if prev_was_end and _is_prologue_word(word):
            starts.append(va)
            prev_was_end = False
            continue
        if word == 0xD65F03C0 or (word >> 26) & 0x3F in (0b000101, 0b100101):
            prev_was_end = True  # RET or unconditional branch ends a body
        elif word == 0xD503201F:  # NOP padding keeps the boundary open
            continue
        else:
            prev_was_end = False
    return starts


def enclosing_function_start(elf: ElfFile, va: int,
                             lookback: int = 0x4000) -> int | None:
    starts = find_function_starts(elf, va - lookback, va + 4)
    candidates = [s for s in starts if s <= va]
    return candidates[-1] if candidates else None


def find_xrefs_to_any(elf: ElfFile, targets: set[int]) -> dict[int, list[int]]:
    """Xref VAs (ADRP+ADD pairs and LDR literals) pointing at ``targets``.

    Single pass over the scanned segments; NumPy-accelerated when available
    (always the case in Colab), scalar fallback otherwise.
    """
    out: dict[int, list[int]] = collections.defaultdict(list)
    if not targets:
        return {}
    if _np is not None:
        _xrefs_numpy(elf, targets, out)
    else:
        _xrefs_scalar(elf, targets, out)
    return dict(out)


def _xrefs_scalar(elf: ElfFile, targets: set[int],
                  out: dict[int, list[int]]) -> None:
    for seg in elf.scanned_segments:
        pos = seg.offset
        seg_end = seg.offset + seg.filesz
        while pos + 4 <= seg_end:
            word = struct.unpack_from(elf.endian + "I", elf.mm, pos)[0]
            pc = seg.vaddr + (pos - seg.offset)
            adrp = _decode_adrp(word, pc)
            if adrp is not None:
                rd, page = adrp
                if page in {t & ~0xFFF for t in targets}:
                    nxt = _word_at(elf, pc + 4)
                    if nxt is not None:
                        add = _decode_add_imm_reg(nxt)
                        if add is not None and add[1] == rd:
                            target = page + add[2]
                            if target in targets:
                                out[target].append(pc)
            if (word & 0x3F000000) == 0x18000000:  # LDR literal
                target = pc + (_sign_extend((word >> 5) & 0x7FFFF, 19) << 2)
                if target in targets:
                    out[target].append(pc)
            pos += 4


def _xrefs_numpy(elf: ElfFile, targets: set[int],
                 out: dict[int, list[int]]) -> None:
    wanted_pages = sorted({t & ~0xFFF for t in targets})
    pages_arr = _np.array(wanted_pages, dtype=_np.int64)
    chunk = 16 * 1024 * 1024
    dtype = "<u4" if elf.endian == "<" else ">u4"
    for seg in elf.scanned_segments:
        seg_start, seg_end = seg.offset, seg.offset + seg.filesz
        for pos in range(seg_start, seg_end - 3, chunk):
            n = min(chunk, seg_end - pos)
            n -= n % 4
            if n <= 0:
                break
            w = _np.frombuffer(elf.mm[pos:pos + n], dtype=dtype).astype(_np.uint32)
            base_pc = seg.vaddr + (pos - seg_start)
            pcs = base_pc + _np.arange(len(w), dtype=_np.int64) * 4
            # ADRP candidates on wanted pages, verified via the ADD after.
            adrp_idx = _np.nonzero(((w >> _np.uint32(24)) & _np.uint32(0x1F))
                                   == _np.uint32(0b10000))[0]
            if len(adrp_idx):
                sel = w[adrp_idx]
                imm = (((sel >> _np.uint32(5)) & _np.uint32(0x7FFFF)) << _np.uint32(2)) \
                    | ((sel >> _np.uint32(29)) & _np.uint32(0x3))
                imm = _np.where(imm & _np.uint32(0x100000),
                                imm.astype(_np.int64) - 0x200000,
                                imm.astype(_np.int64))
                pages = (pcs[adrp_idx] & ~_np.int64(0xFFF)) + (imm << 12)
                hit = _np.nonzero(_np.isin(pages, pages_arr))[0]
                for h in hit:
                    pc = int(pcs[adrp_idx[h]])
                    rd = int(sel[h]) & 0x1F
                    nxt = _word_at(elf, pc + 4)
                    if nxt is None:
                        continue
                    add = _decode_add_imm_reg(nxt)
                    if add is not None and add[1] == rd:
                        target = int(pages[h]) + add[2]
                        if target in targets:
                            out[target].append(pc)
            # LDR literal candidates compared directly.
            lit_idx = _np.nonzero((w & _np.uint32(0x3F000000))
                                  == _np.uint32(0x18000000))[0]
            if len(lit_idx):
                sel = w[lit_idx]
                imm19 = ((sel >> _np.uint32(5)) & _np.uint32(0x7FFFF)).astype(_np.int64)
                imm19 = _np.where(imm19 & _np.int64(0x40000),
                                  imm19 - _np.int64(0x80000), imm19)
                lit_targets = pcs[lit_idx] + (imm19 << 2)
                hit = _np.nonzero(_np.isin(lit_targets,
                                           _np.array(sorted(targets),
                                                     dtype=_np.int64)))[0]
                for h in hit:
                    out[int(lit_targets[h])].append(int(pcs[lit_idx[h]]))


def strings_with_keywords(elf: ElfFile, keywords: list[str],
                          limit: int = 50) -> list[tuple[int, str]]:
    """(VA, text) of printable strings containing any keyword (len>=4)."""
    needles = [k.lower() for k in keywords if len(k) >= 4]
    if not needles:
        return []
    blobs: list[tuple[int, bytes]] = []
    rodata_sections = [s for s in elf.sections
                       if s.name.startswith(".rodata") and s.size]
    if rodata_sections:
        for sec in rodata_sections:
            blobs.append((sec.addr,
                          bytes(elf.mm[sec.offset:sec.offset + sec.size])))
    else:
        for seg in elf.segments:
            if seg.ptype == PT_LOAD:
                blobs.append((seg.vaddr,
                              bytes(elf.mm[seg.offset:seg.offset + seg.filesz])))
    out: list[tuple[int, str]] = []
    seen: set[int] = set()
    for base_va, blob in blobs:
        for m in re.finditer(rb"[\x20-\x7e]{4,}", blob):
            text = m.group(0).decode("ascii", "replace")
            if any(n in text.lower() for n in needles):
                va = base_va + m.start()
                if va not in seen:
                    seen.add(va)
                    out.append((va, text))
                    if len(out) >= limit:
                        return out
    return out


@dataclass
class ManualCandidate:
    va: int
    score: int
    evidence: list[str] = field(default_factory=list)
    shared_callees: list[int] = field(default_factory=list)
    dynsym_name: str | None = None
    bl_callers: int = 0
    called_by_related: list[str] = field(default_factory=list)
    strings: list[str] = field(default_factory=list)
    pattern: str | None = None
    pattern_length: int | None = None
    preview: list[str] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {"va": self.va, "score": self.score,
                "evidence": self.evidence,
                "shared_callees_va": self.shared_callees,
                "dynsym_name": self.dynsym_name,
                "bl_callers": self.bl_callers,
                "called_by_related": self.called_by_related,
                "strings": self.strings,
                "pattern": self.pattern,
                "pattern_length": self.pattern_length,
                "preview": self.preview}


def _common_leading_tokens(a: list[str], b: list[str]) -> int:
    count = 0
    for x, y in zip(a, b):
        if x.lower() != y.lower():
            break
        count += 1
    return count


def related_signatures(results: list, sid: str) -> list:
    """Resolved signatures sharing a >=2-token (or long 1-token) prefix."""
    target_tokens = _camel_tokens(sid)
    related = []
    for r in results:
        if r.sid == sid or getattr(r, "resolved_va", None) is None:
            continue
        common = _common_leading_tokens(target_tokens, _camel_tokens(r.sid))
        if common >= 2 or (common == 1 and len(target_tokens[0]) >= 5):
            related.append(r)
    return related


def disasm_preview(elf: ElfFile, va: int, count: int = 16) -> list[str]:
    seg = elf.segment_of_va(va)
    if seg is None:
        return []
    off = seg.offset + (va - seg.vaddr)
    raw = bytes(elf.mm[off:off + count * 4])
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN
        md = Cs(CS_ARCH_ARM64,
                CS_MODE_LITTLE_ENDIAN if elf.endian == "<" else 0)
        return [f"{ins.address:#x}: {ins.mnemonic} {ins.op_str}".rstrip()
                for ins in md.disasm(raw, va)]
    except Exception:
        return [f"{va + i * 4:#x}: " + raw[i * 4:(i + 1) * 4].hex(" ")
                for i in range(len(raw) // 4)]


def bl_callers_map(elf: ElfFile,
                   targets: set[int]) -> dict[int, list[int]]:
    """Caller instruction VAs for BLs targeting any of ``targets``.

    One pass over the scanned segments (NumPy-accelerated when available).
    A real function entry is normally BL-targeted from somewhere; a
    mid-function false start usually is not, which makes this a useful
    entry-ness check.  Keys are instruction VAs, not yet mapped back to
    enclosing functions.
    """
    out: dict[int, list[int]] = collections.defaultdict(list)
    if not targets:
        return {}
    if _np is not None:
        _bl_callers_numpy(elf, targets, out)
    else:
        _bl_callers_scalar(elf, targets, out)
    return dict(out)


def _bl_callers_scalar(elf: ElfFile, targets: set[int],
                       out: dict[int, list[int]]) -> None:
    for seg in elf.scanned_segments:
        pos = seg.offset
        seg_end = seg.offset + seg.filesz
        while pos + 4 <= seg_end:
            word = struct.unpack_from(elf.endian + "I", elf.mm, pos)[0]
            pc = seg.vaddr + (pos - seg.offset)
            target = decode_bl_target(word, pc)
            if target is not None and target in targets:
                out[target].append(pc)
            pos += 4


def _bl_callers_numpy(elf: ElfFile, targets: set[int],
                      out: dict[int, list[int]]) -> None:
    wanted = _np.array(sorted(targets), dtype=_np.int64)
    chunk = 16 * 1024 * 1024
    dtype = "<u4" if elf.endian == "<" else ">u4"
    for seg in elf.scanned_segments:
        seg_start, seg_end = seg.offset, seg.offset + seg.filesz
        for pos in range(seg_start, seg_end - 3, chunk):
            n = min(chunk, seg_end - pos)
            n -= n % 4
            if n <= 0:
                break
            w = _np.frombuffer(elf.mm[pos:pos + n], dtype=dtype).astype(_np.uint32)
            base_pc = seg.vaddr + (pos - seg_start)
            pcs = base_pc + _np.arange(len(w), dtype=_np.int64) * 4
            idx = _np.nonzero(((w >> _np.uint32(26)) & _np.uint32(0x3F))
                              == _np.uint32(0b100101))[0]
            if not len(idx):
                continue
            imm = w[idx].astype(_np.int64) & _np.int64(0x3FFFFFF)
            imm = _np.where(imm & _np.int64(0x2000000),
                            imm - _np.int64(0x4000000), imm)
            tgts = pcs[idx] + (imm << 2)
            hit = _np.nonzero(_np.isin(tgts, wanted))[0]
            for h in hit:
                out[int(tgts[h])].append(int(pcs[idx[h]]))


def manual_candidates_for(elf: ElfFile, results: list, sid: str,
                          max_candidates: int = 12) -> list[ManualCandidate]:
    keywords = MANUAL_KEYWORDS.get(
        sid, [t.lower() for t in _camel_tokens(sid) if len(t) >= 4])
    pool: dict[int, ManualCandidate] = {}

    def entry(va: int) -> ManualCandidate:
        if va not in pool:
            pool[va] = ManualCandidate(va=va, score=0)
        return pool[va]

    # (a) Dynamic symbols containing a keyword.  Scoring is weighted by
    # keyword specificity and C1/C2 alias pairs at the same VA count once
    # (a bare "update" hit must not outrank raknet/rakpeer evidence).
    seen_dynsym_bases: dict[int, set[str]] = {}
    for sym in elf.dynsym:
        if not sym["value"]:
            continue
        lowered = sym["name"].lower()
        hits = [k for k in keywords if k in lowered]
        if not hits:
            continue
        va = sym["value"]
        base_key = _dynsym_base_key(sym["name"])
        seen = seen_dynsym_bases.setdefault(va, set())
        if base_key in seen:
            continue
        seen.add(base_key)
        cand = entry(va)
        cand.score += (sum(_keyword_weight(k) for k in hits)
                       + 10 * (len(hits) - 1))
        if cand.dynsym_name is None:
            cand.dynsym_name = sym["name"]
        cand.evidence.append(f"dynsym hit ({', '.join(hits)}): {sym['name']}")

    # (b) Xrefs to keyword strings -> enclosing function.  Only specific
    # keywords are used here: a generic word like "update" matches
    # thousands of unrelated strings and would flood the candidate pool.
    string_keywords = [k for k in keywords if _keyword_weight(k) >= 30] \
        or keywords
    found_strings = strings_with_keywords(elf, string_keywords, limit=200)
    if found_strings:
        xref_map = find_xrefs_to_any(elf, {va for va, _t in found_strings})
        text_by_va = dict(found_strings)
        for target_va, xref_vas in xref_map.items():
            for xref_va in xref_vas:
                start = enclosing_function_start(elf, xref_va)
                if start is None:
                    continue
                cand = entry(start)
                text = text_by_va.get(target_va, "")
                if text and text not in cand.strings:
                    # First xref to a new string is strong evidence; repeat
                    # xrefs to the same string (e.g. 21 hits for one format
                    # string in neighbouring small functions) must not
                    # drown out neighbourhood evidence.
                    kw_hits = sum(1 for k in string_keywords
                                    if k in text.lower())
                    cand.score += (30 if not cand.strings
                                   else 15 if kw_hits >= 2 else 10)
                    cand.strings.append(text)
                else:
                    cand.score += 1
                ev = f"string xref {text!r} at {xref_va:#x}"
                if ev not in cand.evidence:
                    cand.evidence.append(ev)

    # (c) Neighbourhood: functions near resolved relatives sharing callees.
    related = related_signatures(results, sid)
    related_caller_names: dict[int, set[str]] = {}
    if related:
        related_vas = {r.resolved_va for r in related if r.resolved_va}
        related_callees: collections.Counter = collections.Counter()
        for r in related:
            start = r.match_va if r.match_va is not None else r.resolved_va
            callees_r = callees_in_function(elf, start)
            related_callees.update(callees_r)
            for target in callees_r:
                related_caller_names.setdefault(target, set()).add(r.sid)
        lo = min(related_vas) - 0x30000
        hi = max(related_vas) + 0x30000
        resolved_vas = {r.resolved_va for r in results if r.resolved_va}
        starts = find_function_starts(elf, lo, hi)
        for start_idx, va in enumerate(starts):
            if va in resolved_vas:
                continue
            cand = entry(va)
            callees = callees_in_function(elf, va)
            shared = [t for t in callees if t in related_callees]
            cand.shared_callees = sorted(shared)
            score = 0
            for target in shared:
                score += 6 if target in related_vas else 2
            cand.score += score
            nearest = min(related_vas, key=lambda v: abs(v - va))
            ev = (f"neighbourhood: {len(shared)} shared callee(s) with "
                  f"related functions; nearest related at {nearest:#x} "
                  f"({va - nearest:+#x})")
            if start_idx + 1 < len(starts):
                ev += f"; next start +{starts[start_idx + 1] - va:#x}"
            cand.evidence.append(ev)

    # (d) Callers: BL xrefs to candidates - entry-ness proof, with a
    # strong boost when a resolved relative calls the candidate directly
    # (e.g. RenderFirstPerson calling the offhand renderer).  This breaks
    # ties inside clusters of nearby candidate starts.
    caller_map = bl_callers_map(elf, set(pool))
    for va, cand in pool.items():
        callers = caller_map.get(va, [])
        cand.bl_callers = len(callers)
        named = sorted(related_caller_names.get(va, ()))
        if named:
            cand.called_by_related = named
            cand.score += 80 * min(len(named), 2)
            cand.evidence.append(f"called by related: {', '.join(named)}")
        if callers:
            cand.score += 15
            examples = ", ".join(hexv(c) for c in callers[:3])
            cand.evidence.append(
                f"BL callers: {len(callers)} (e.g. {examples})")

    def _evidence_rank(ev: str) -> int:
        if ev.startswith("called by related"):
            return 0
        if ev.startswith("BL callers"):
            return 1
        if ev.startswith("dynsym"):
            return 2
        if ev.startswith("string xref"):
            return 3
        return 4

    for cand in pool.values():
        cand.evidence.sort(key=_evidence_rank)

    ranked = sorted(pool.values(), key=lambda c: (-c.score, c.va))[:max_candidates]
    # Attach a ready-made unique pattern + preview to the top candidates.
    dummy = SignatureDef(sid, "", 0)
    for cand in ranked:
        for extend_words in (0, 4, 8):
            pattern = generate_pattern(elf, dummy, cand.va, 32,
                                       extend_words=extend_words)
            if pattern is None:
                break
            compiled = compile_pattern(SignatureDef(sid, pattern, 0))
            if compiled is not None and \
                    find_matches(elf, compiled, max_matches=2) == [cand.va]:
                cand.pattern = pattern
                cand.pattern_length = compiled.size
                break
        cand.preview = disasm_preview(elf, cand.va)
    return ranked


# --------------------------------------------------------------------------
# Main analysis
# --------------------------------------------------------------------------


@dataclass
class SigResult:
    sid: str
    status: str
    adjustment: int = 0
    old_pattern: str = ""
    new_pattern: str | None = None
    match_va: int | None = None        # pattern start VA
    resolved_va: int | None = None     # match + adjustment
    exact_matches: list[int] = field(default_factory=list)
    relaxed_matches: list[int] = field(default_factory=list)
    generated_matches: list[int] = field(default_factory=list)
    generated_length: int | None = None
    note: str = ""

    def as_dict(self) -> dict:
        return {
            "id": self.sid,
            "status": self.status,
            "adjustment": self.adjustment,
            "old_pattern": self.old_pattern,
            "new_pattern": self.new_pattern,
            "match_va": self.match_va,
            "resolved_va": self.resolved_va,
            "exact_matches": self.exact_matches,
            "relaxed_matches_va": self.relaxed_matches,
            "generated_matches_va": self.generated_matches,
            "generated_length_bytes": self.generated_length,
            "note": self.note,
        }


def analyse_signature(elf: ElfFile, defn: SignatureDef, max_matches: int,
                      extend_max_bytes: int) -> SigResult:
    result = SigResult(sid=defn.sid, status="", adjustment=defn.adjustment,
                       old_pattern=defn.pattern)
    if defn.is_empty:
        result.status = "EMPTY"
        result.note = "empty pattern in Signatures.cpp; needs a manual signature"
        return result
    try:
        compiled = compile_pattern(defn)
    except ValueError as exc:
        result.status = "INVALID"
        result.note = str(exc)
        return result
    assert compiled is not None

    exact = find_matches(elf, compiled, max_matches=max_matches)
    result.exact_matches = exact
    if len(exact) == 1:
        result.status = "OK_EXACT"
        result.match_va = exact[0]
        result.resolved_va = exact[0] + defn.adjustment
        return result
    if len(exact) > 1:
        result.status = "AMBIGUOUS_EXACT"
        result.match_va = exact[0]
        result.resolved_va = exact[0] + defn.adjustment
        result.note = "old pattern matches multiple locations; lengthen/adjust manually"
        return result

    # Relaxed search: wildcard volatile bits per instruction class.
    relaxed = masked_variant(compiled, for_generation=False)
    relaxed_matches = find_matches(elf, relaxed, max_matches=max_matches)
    result.relaxed_matches = relaxed_matches
    if len(relaxed_matches) == 0:
        result.status = "MISSING"
        result.note = "no exact or relaxed match; function may be rewritten/removed"
        return result
    if len(relaxed_matches) > 1:
        result.status = "RELAXED_AMBIGUOUS"
        result.match_va = relaxed_matches[0]
        result.resolved_va = relaxed_matches[0] + defn.adjustment
        result.note = "relaxed pattern is ambiguous; needs manual disambiguation"
        return result

    # Unique relaxed hit: generate a fresh pattern, extending if needed.
    match_va = relaxed_matches[0]
    result.match_va = match_va
    result.resolved_va = match_va + defn.adjustment
    extend_words = 0
    while True:
        new_pattern = generate_pattern(elf, defn, match_va, compiled.size,
                                       extend_words=extend_words)
        if new_pattern is None:
            result.status = "GEN_FAILED"
            result.note = "could not read bytes at relaxed match"
            return result
        gen_defn = SignatureDef(defn.sid, new_pattern, defn.adjustment)
        gen_compiled = compile_pattern(gen_defn)
        assert gen_compiled is not None
        gen_matches = find_matches(elf, gen_compiled, max_matches=max_matches)
        result.generated_matches = gen_matches
        result.generated_length = gen_compiled.size
        if gen_matches == [match_va]:
            result.status = "RELAXED_UNIQUE"
            result.new_pattern = new_pattern
            result.note = (f"pattern regenerated ({compiled.size} -> "
                           f"{gen_compiled.size} bytes, unique)")
            return result
        if extend_words * 4 >= extend_max_bytes:
            result.status = "RELAXED_GEN_AMBIGUOUS"
            result.new_pattern = new_pattern
            result.note = ("generated pattern is not unique even after "
                           f"+{extend_max_bytes} bytes; manual review required")
            return result
        extend_words += 1


def apply_replacements(source_text: str, replacements: dict[str, str]) -> str:
    out = source_text
    for sid, new_pattern in replacements.items():
        pattern = re.compile(
            r'(SignatureDefinition\{\s*SignatureId::' + re.escape(sid) +
            r'\s*,\s*")[^"]*(")')
        out, count = pattern.subn(lambda m: m.group(1) + new_pattern + m.group(2),
                                  out, count=1)
        if count != 1:
            raise RuntimeError(f"failed to replace pattern for {sid} in Signatures.cpp")
    return out


def md5_of(path: Path) -> str:
    digest = hashlib.md5()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(8 * 1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def hexv(value: int | None) -> str:
    return "-" if value is None else f"0x{value:X}"


def build_report(meta: dict, results: list[SigResult],
                 version_candidates: list[dict],
                 offsets_summary: dict,
                 bedrock_version_candidates: list[dict] | None = None,
                 manual_map: dict | None = None,
                 resolved_name_by_va: dict | None = None) -> str:
    counts = collections.Counter(r.status for r in results)
    lines: list[str] = []
    lines.append("# BetterTools signature / offset update report")
    lines.append("")
    lines.append(f"- Library: `{meta['so_path']}`")
    lines.append(f"- Size: {meta['so_size']} bytes")
    lines.append(f"- Build ID: `{meta.get('build_id') or 'unknown'}`")
    if meta.get("md5"):
        lines.append(f"- MD5: `{meta['md5']}`")
    if meta.get("repo_root"):
        lines.append(f"- Repository analysed: `{meta['repo_root']}`")
    lines.append(f"- Scanned (PF_X|PF_R) segments: {len(meta.get('scanned_segments', []))}")
    for seg in meta.get("scanned_segments", []):
        lines.append(f"  - segment #{seg['index']}: VA {hexv(seg['vaddr'])} "
                     f"file+{hexv(seg['offset'])} size {hexv(seg['filesz'])}")
    lines.append("")
    lines.append("## Game version candidates (from .rodata strings)")
    lines.append("")
    if version_candidates:
        lines.append("| version | occurrences | VA | context |")
        lines.append("|---|---|---|---|")
        for cand in version_candidates:
            lines.append(f"| {cand['version']} | {cand['count']} | "
                         f"{hexv(cand['va'])} | `{cand['context']}` |")
    else:
        lines.append("No version-like strings found in non-executable segments.")
    if bedrock_version_candidates:
        lines.append("")
        lines.append("### Likely Minecraft Bedrock version (1.x.y[.z] shaped)")
        lines.append("")
        lines.append("Filtered from the generic list above, which is otherwise "
                     "dominated by OpenSSL OID strings.")
        lines.append("")
        lines.append("| version | occurrences | VA | context |")
        lines.append("|---|---|---|---|")
        for cand in bedrock_version_candidates:
            lines.append(f"| {cand['version']} | {cand['count']} | "
                         f"{hexv(cand['va'])} | `{cand['context']}` |")
    lines.append("")
    lines.append("## Signature summary")
    lines.append("")
    total = len(results)
    order = ["OK_EXACT", "RELAXED_UNIQUE", "RELAXED_GEN_AMBIGUOUS",
             "AMBIGUOUS_EXACT", "RELAXED_AMBIGUOUS", "MISSING", "EMPTY",
             "INVALID", "GEN_FAILED"]
    for status in order:
        if counts.get(status):
            lines.append(f"- **{status}**: {counts[status]}")
    lines.append(f"- **Total**: {total}")
    lines.append("")
    lines.append("`OK_EXACT` = old pattern still finds exactly one location. "
                 "`RELAXED_UNIQUE` = old pattern failed but an instruction-masked "
                 "search found one location and a new unique pattern was generated "
                 "(applied in `Signatures.updated.cpp`). Everything else needs "
                 "manual reverse engineering - see the manual queue below.")
    lines.append("")
    applied = [r for r in results if r.status == "RELAXED_UNIQUE"]
    if applied:
        lines.append("## Auto-applied pattern updates")
        lines.append("")
        for r in applied:
            lines.append(f"### `{r.sid}` -> VA {hexv(r.resolved_va)} "
                         f"(pattern at {hexv(r.match_va)}, "
                         f"{r.generated_length} bytes)")
            lines.append("")
            lines.append("- old: `" + r.old_pattern + "`")
            lines.append("- new: `" + (r.new_pattern or "") + "`")
            if r.adjustment:
                lines.append(f"- adjustment kept: {r.adjustment:+d}")
            lines.append("")
    manual = [r for r in results if r.status not in ("OK_EXACT", "RELAXED_UNIQUE")]
    if manual:
        lines.append("## Manual queue (needs IDA/Ghidra)")
        lines.append("")
        lines.append("| signature | status | exact matches | relaxed matches | note |")
        lines.append("|---|---|---|---|---|")
        for r in manual:
            lines.append(f"| `{r.sid}` | {r.status} | {len(r.exact_matches)} | "
                         f"{len(r.relaxed_matches)} | {r.note} |")
        lines.append("")
    lines.append("## All signatures")
    lines.append("")
    lines.append("| signature | status | VA (resolved) | length old->new |")
    lines.append("|---|---|---|---|")
    for r in results:
        new_len = r.generated_length if r.new_pattern else "-"
        old_len = len(r.old_pattern.split()) if r.old_pattern.strip() else 0
        lines.append(f"| `{r.sid}` | {r.status} | {hexv(r.resolved_va)} | "
                     f"{old_len}->{new_len} |")
    lines.append("")
    if manual_map:
        lines.append("## Manual finder candidates (no IDA/Ghidra needed)")
        lines.append("")
        lines.append("Ranked candidates for signatures that have no pattern yet, "
                     "found by dynamic symbols, keyword-string xrefs and "
                     "neighbourhood callees shared with resolved relatives, and "
             "BL callers (strongest when a resolved relative calls the "
             "candidate directly). "
                     "Confirm the top hit from its evidence (shared callees are "
                     "named when they are themselves resolved signatures), then "
                     "use its generated pattern.")
        lines.append("")
        for sid, candidates in manual_map.items():
            lines.append(f"### `{sid}`")
            lines.append("")
            if not candidates:
                lines.append("No candidates found.")
                lines.append("")
                continue
            lines.append("| VA | score | evidence | pattern |")
            lines.append("|---|---|---|---|")
            for cand in candidates[:5]:
                ev = "; ".join(cand.evidence)
                if resolved_name_by_va and cand.shared_callees:
                    named = ", ".join(
                        resolved_name_by_va.get(v, hexv(v))
                        for v in cand.shared_callees)
                    ev += f" | shared callees: {named}"
                pat = cand.pattern or "-"
                lines.append(f"| {hexv(cand.va)} | {cand.score} | {ev} | `{pat}` |")
            lines.append("")
            top = candidates[0]
            if top.pattern:
                lines.append(f"Top candidate pattern ({top.pattern_length} bytes):")
                lines.append("")
                lines.append("`" + top.pattern + "`")
                lines.append("")
            if top.preview:
                lines.append("Top candidate disassembly preview:")
                lines.append("")
                lines.append("```")
                lines.extend(top.preview)
                lines.append("```")
                lines.append("")
    lines.append("## Offsets")
    lines.append("")
    lines.append(f"- Parsed offset constants: {offsets_summary.get('total', 0)} "
                 f"(field candidates: {offsets_summary.get('field', 0)}, "
                 f"skipped non-field/zero: {offsets_summary.get('skipped', 0)})")
    lines.append(f"- FOUND_IN_MAPPED_FUNCTION: {offsets_summary.get('FOUND_IN_MAPPED_FUNCTION', 0)}")
    lines.append(f"- FOUND_GLOBALLY_ONLY: {offsets_summary.get('FOUND_GLOBALLY_ONLY', 0)}")
    lines.append(f"- NOT_FOUND: {offsets_summary.get('NOT_FOUND', 0)}")
    lines.append("")
    lines.append("Offsets are **not** rewritten automatically - see "
                 "`offsets_report.md` for the evidence per offset.")
    lines.append("")
    return "\n".join(lines)


def build_offsets_report(offset_results: list[dict],
                         inventories: dict[str, dict[int, list[dict]]]) -> str:
    lines: list[str] = []
    lines.append("# BetterTools offsets review (evidence, not auto-applied)")
    lines.append("")
    lines.append("How to read this: `FOUND_IN_MAPPED_FUNCTION` means the expected "
                 "immediate is used as a load/store offset inside at least one "
                 "resolved function mapped to that struct - strong evidence the "
                 "offset is still correct. `FOUND_GLOBALLY_ONLY` only proves the "
                 "immediate exists somewhere in .text (weak). `NOT_FOUND` plus "
                 "`neighbours` (immediates used in the mapped functions within "
                 "+/-0x40 of the expected value) points at likely shifted fields - "
                 "confirm in IDA/Ghidra before changing any header.")
    lines.append("")
    counts = collections.Counter(r["status"] for r in offset_results)
    for status, count in counts.most_common():
        lines.append(f"- **{status}**: {count}")
    lines.append("")
    lines.append("| offset | value | status | global ldst uses | mapped signatures | neighbours in mapped functions |")
    lines.append("|---|---|---|---|---|---|")
    for r in offset_results:
        neighbours = ", ".join(hexv(v) for v in r.get("neighbours", [])) or "-"
        mapped = ", ".join(r.get("mapped_signatures", [])) or "-"
        lines.append(f"| `{r['namespace']}::{r['name']}` | {hexv(r['value'])} | "
                     f"{r['status']} | {r.get('global_count', '-')} | {mapped} | {neighbours} |")
    lines.append("")
    lines.append("## Immediate inventory per resolved signature function")
    lines.append("")
    lines.append("Load/store immediates seen in the first 0x400 bytes of each "
                 "resolved function (heuristic window; register tracking is not "
                 "performed, so stack and unrelated-object accesses are included).")
    lines.append("")
    for sid in sorted(inventories):
        imms = sorted(inventories[sid].keys())
        rendered = ", ".join(hexv(v) for v in imms) if imms else "(none)"
        lines.append(f"- `{sid}`: {rendered}")
    lines.append("")
    return "\n".join(lines)


def build_manual_summary(manual_map: dict,
                         resolved_name_by_va: dict | None = None) -> str:
    """Compact manual-finder summary (kept small enough to read whole)."""
    lines: list[str] = ["# Manual finder summary", ""]
    for sid, candidates in manual_map.items():
        lines.append(f"## `{sid}`")
        lines.append("")
        if not candidates:
            lines.append("No candidates found.")
            lines.append("")
            continue
        lines.append("| VA | score | evidence | pattern |")
        lines.append("|---|---|---|---|")
        for cand in candidates[:5]:
            ev = "; ".join(cand.evidence[:3])
            if len(ev) > 320:
                ev = ev[:317] + "..."
            if resolved_name_by_va and cand.shared_callees:
                named = ", ".join(resolved_name_by_va.get(v, hexv(v))
                                  for v in cand.shared_callees[:12])
                ev += f" | shared callees: {named}"
            lines.append(f"| {hexv(cand.va)} | {cand.score} | {ev} | "
                         f"`{cand.pattern or '-'}` |")
        lines.append("")
        lines.append("Best by evidence channel:")
        lines.append("")
        channels = [
            ("called by related", lambda c: bool(c.called_by_related)),
            ("dynsym (specific)", lambda c: bool(c.dynsym_name) and any(
                k in c.dynsym_name.lower()
                for k in ("raknet", "rakpeer", "offhand"))),
            ("string xref", lambda c: bool(c.strings)),
            ("neighbourhood", lambda c: bool(c.shared_callees)),
            ("BL callers", lambda c: c.bl_callers > 0),
        ]
        for label, pred in channels:
            best = next((c for c in candidates if pred(c)), None)
            if best is not None:
                lines.append(
                    f"- {label}: {hexv(best.va)} (score {best.score}) "
                    f"pattern `{best.pattern or '-'}`")
        lines.append("")
        top = candidates[0]
        if top.pattern:
            lines.append(f"Top pattern ({top.pattern_length} bytes):")
            lines.append("")
            lines.append("`" + top.pattern + "`")
            lines.append("")
        if top.preview:
            lines.append("Top preview:")
            lines.append("")
            lines.append("```")
            lines.extend(top.preview[:10])
            lines.append("```")
            lines.append("")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Refresh BetterTools signatures for a new libminecraftpe.so "
                    "and produce an offsets review report.")
    parser.add_argument("--so", "--lib", dest="so", required=True,
                        help="path to libminecraftpe.so (on Drive in Colab, e.g. "
                             "/content/drive/MyDrive/libminecraftpe.so)")
    parser.add_argument("--repo", default=None,
                        help="repository root containing src/sdk/memory/Signatures.cpp "
                             "(default: auto-detect from cwd / script location)")
    parser.add_argument("--signatures-cpp", default=None,
                        help="explicit path to Signatures.cpp (overrides --repo)")
    parser.add_argument("--offsets-dir", default=None,
                        help="explicit path to include/bettertools/sdk/offsets "
                             "(overrides --repo)")
    parser.add_argument("--out-dir", default="bettertools_update_output",
                        help="output directory (default: bettertools_update_output)")
    parser.add_argument("--max-matches", type=int, default=5,
                        help="stop counting matches per pattern after this many "
                             "(default: 5)")
    parser.add_argument("--extend-max", type=int, default=64,
                        help="max extra bytes used to disambiguate a generated "
                             "pattern (default: 64)")
    parser.add_argument("--md5", action="store_true",
                        help="also compute the MD5 of the library (extra full read)")
    parser.add_argument("--skip-offsets-scan", action="store_true",
                        help="skip the global load/store immediate frequency scan")
    parser.add_argument("--skip-dynsym", action="store_true",
                        help="skip dynamic-symbol hints for unresolved signatures")
    parser.add_argument("--no-apply-relaxed", action="store_true",
                        help="do not write Signatures.updated.cpp with new patterns")
    parser.add_argument("--manual-find", action="store_true",
                        help="also run the manual finder (dynsym + string xrefs + "
                             "neighbourhood callees) for EMPTY/INVALID signatures; "
                             "no IDA/Ghidra needed, works in Colab")
    parser.add_argument("--manual-targets", default=None,
                        help="comma-separated signature ids to run the manual "
                             "finder for (implies --manual-find for those ids)")
    args = parser.parse_args(argv)

    so_path = Path(args.so)
    if not so_path.is_file():
        print(f"error: library not found: {so_path}", file=sys.stderr)
        return 2

    if args.signatures_cpp or args.offsets_dir:
        sig_path = Path(args.signatures_cpp) if args.signatures_cpp else None
        off_dir = Path(args.offsets_dir) if args.offsets_dir else None
        repo_root = sig_path.parents[3] if sig_path else Path.cwd()
        if sig_path is None or off_dir is None:
            detected_root, detected_sig, detected_off = locate_repo(args.repo)
            sig_path = sig_path or detected_sig
            off_dir = off_dir or detected_off
            repo_root = detected_root
    else:
        repo_root, sig_path, off_dir = locate_repo(args.repo)

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    source_text = sig_path.read_text(encoding="utf-8")
    defs = parse_signatures_cpp(source_text)
    if not defs:
        print(f"error: no SignatureDefinition entries parsed from {sig_path}",
              file=sys.stderr)
        return 2
    print(f"Parsed {len(defs)} signatures from {sig_path}")

    offset_defs: list[OffsetDef] = []
    for header in sorted(off_dir.glob("*.hpp")):
        offset_defs.extend(parse_offsets_header(header))
    print(f"Parsed {len(offset_defs)} offset constants from {off_dir}")

    print(f"Opening {so_path} ({so_path.stat().st_size} bytes) ...")
    elf = ElfFile(so_path)
    try:
        print(f"Build ID: {elf.build_id or 'unknown'}")
        print(f"Scanned segments: {len(elf.scanned_segments)}; "
              f"dynamic symbols: {len(elf.dynsym)}")

        results: list[SigResult] = []
        for i, defn in enumerate(defs, 1):
            res = analyse_signature(elf, defn, args.max_matches, args.extend_max)
            results.append(res)
            if i % 25 == 0 or res.status not in ("OK_EXACT",):
                print(f"[{i}/{len(defs)}] {res.sid}: {res.status}"
                      + (f" @ {hexv(res.resolved_va)}" if res.resolved_va else ""))
        counts = collections.Counter(r.status for r in results)
        print("Signature summary:", dict(counts))

        # ---- offsets evidence -------------------------------------------
        inventories: dict[str, dict[int, list[dict]]] = {}
        for r in results:
            if r.resolved_va is not None and r.status in (
                    "OK_EXACT", "RELAXED_UNIQUE", "AMBIGUOUS_EXACT",
                    "RELAXED_AMBIGUOUS", "RELAXED_GEN_AMBIGUOUS"):
                start_va = r.match_va if r.match_va is not None else r.resolved_va
                inventories[r.sid] = function_immediates(elf, start_va)

        if args.skip_offsets_scan:
            ldst_counts: collections.Counter = collections.Counter()
        else:
            print("Scanning load/store immediates (numpy accel: "
                  f"{_np is not None}) ...")
            ldst_counts, _add_counts = scan_immediate_counts(elf)

        # Map resolved signatures to offset namespaces.
        resolved_by_ns: dict[str, list[str]] = collections.defaultdict(list)
        for r in results:
            if r.sid in inventories:
                for ns in mapped_namespaces(r.sid):
                    resolved_by_ns[ns].append(r.sid)

        offset_results: list[dict] = []
        for off in offset_defs:
            cls = classify_offset(off)
            entry: dict = {
                "namespace": off.short_namespace, "name": off.name,
                "value": off.value, "raw": off.raw, "type": off.type_name,
                "file": off.file, "classification": cls,
            }
            if cls != "field" or off.value is None:
                entry["status"] = "SKIPPED_NON_FIELD"
                entry["global_count"] = None
                entry["mapped_signatures"] = []
                entry["neighbours"] = []
                offset_results.append(entry)
                continue
            mapped_sigs = resolved_by_ns.get(off.short_namespace, [])
            mapped_imms: set[int] = set()
            for sid in mapped_sigs:
                mapped_imms.update(inventories.get(sid, {}).keys())
            neighbours = sorted(v for v in mapped_imms
                                if v != off.value and abs(v - off.value) <= 0x40)
            entry["mapped_signatures"] = mapped_sigs
            entry["neighbours"] = neighbours
            entry["global_count"] = int(ldst_counts.get(off.value, 0))
            if off.value in mapped_imms:
                entry["status"] = "FOUND_IN_MAPPED_FUNCTION"
            elif entry["global_count"] > 0:
                entry["status"] = "FOUND_GLOBALLY_ONLY"
            else:
                entry["status"] = "NOT_FOUND"
            offset_results.append(entry)

        off_counts = collections.Counter(r["status"] for r in offset_results)
        offsets_summary = {
            "total": len(offset_results),
            "field": sum(1 for r in offset_results if r["classification"] == "field"),
            "skipped": sum(1 for r in offset_results if r["classification"] != "field"),
        }
        for status in ("FOUND_IN_MAPPED_FUNCTION", "FOUND_GLOBALLY_ONLY", "NOT_FOUND"):
            offsets_summary[status] = int(off_counts.get(status, 0))

        # ---- version + dynsym hints --------------------------------------
        print("Scanning version strings ...")
        version_candidates = find_version_candidates(elf)
        bedrock_version_candidates = find_bedrock_version_candidates(elf)

        dynsym_map: dict[str, list[dict]] = {}
        if not args.skip_dynsym:
            for r in results:
                if r.status not in ("OK_EXACT", "RELAXED_UNIQUE"):
                    hints = dynsym_hints(elf, r.sid)
                    if hints:
                        dynsym_map[r.sid] = hints

        manual_map: dict[str, list[ManualCandidate]] = {}
        manual_targets: list[str] = []
        if args.manual_targets:
            manual_targets = [t.strip() for t in args.manual_targets.split(",")
                              if t.strip()]
        if args.manual_find or manual_targets:
            if not manual_targets:
                manual_targets = [r.sid for r in results
                                  if r.status in ("EMPTY", "INVALID")]
            for target_sid in manual_targets:
                print(f"Manual finder: {target_sid} ...")
                manual_map[target_sid] = manual_candidates_for(
                    elf, results, target_sid)
                top = manual_map[target_sid][:1]
                if top:
                    print(f"  top candidate: {top[0].va:#x} "
                          f"(score {top[0].score})")

        meta = {
            "so_path": str(so_path),
            "so_size": so_path.stat().st_size,
            "build_id": elf.build_id,
            "md5": md5_of(so_path) if args.md5 else None,
            "repo_root": str(repo_root),
            "scanned_segments": [
                {"index": s.index, "vaddr": s.vaddr, "offset": s.offset,
                 "filesz": s.filesz}
                for s in elf.scanned_segments],
        }

        # ---- outputs ------------------------------------------------------
        replacements = {r.sid: r.new_pattern for r in results
                        if r.status == "RELAXED_UNIQUE" and r.new_pattern}
        updated_written = False
        if replacements and not args.no_apply_relaxed:
            updated = apply_replacements(source_text, replacements)
            updated_path = out_dir / "Signatures.updated.cpp"
            updated_path.write_text(updated, encoding="utf-8")
            updated_written = True
            print(f"Wrote {updated_path} ({len(replacements)} patterns updated)")
        elif args.no_apply_relaxed:
            print("Skipping Signatures.updated.cpp (--no-apply-relaxed)")
        elif not replacements:
            print("No patterns needed updating; Signatures.updated.cpp not written")

        resolved_name_by_va = {}
        for r in results:
            for va in (r.resolved_va, r.match_va):
                if va is not None:
                    resolved_name_by_va[va] = r.sid
        report = build_report(meta, results, version_candidates, offsets_summary,
                              bedrock_version_candidates, manual_map,
                              resolved_name_by_va)
        if dynsym_map:
            report += "\n## Dynamic symbol hints for unresolved signatures\n\n"
            report += ("Symbols from .dynsym whose names contain signature-id "
                       "tokens. Informational only - verify the address really "
                       "is the target function before using it.\n\n")
            for sid, hints in dynsym_map.items():
                for hint in hints:
                    report += (f"- `{sid}`: `{hint['name']}` @ {hexv(hint['va'])} "
                               f"(score {hint['score']})\n")
            report += "\n"
        (out_dir / "report.md").write_text(report, encoding="utf-8")
        if manual_map:
            (out_dir / "manual_summary.md").write_text(
                build_manual_summary(manual_map, resolved_name_by_va),
                encoding="utf-8")

        offsets_report = build_offsets_report(
            offset_results,
            {sid: inv for sid, inv in inventories.items()})
        (out_dir / "offsets_report.md").write_text(offsets_report, encoding="utf-8")

        payload = {
            "schema": 1,
            "meta": meta,
            "version_candidates": version_candidates,
            "bedrock_version_candidates": bedrock_version_candidates,
            "signature_counts": dict(counts),
            "signatures": [r.as_dict() for r in results],
            "dynsym_hints": dynsym_map,
            "manual_candidates": {
                sid: [c.as_dict() for c in cands]
                for sid, cands in manual_map.items()},
            "offsets_summary": offsets_summary,
            "offsets": offset_results,
            "numpy_available": _np is not None,
        }
        (out_dir / "results.json").write_text(
            json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    finally:
        elf.close()

    print(f"Done. Outputs in {out_dir}: report.md, offsets_report.md, results.json"
          + (", manual_summary.md" if manual_map else "")
          + (", Signatures.updated.cpp" if updated_written else ""))
    found_any = any(r.status in ("OK_EXACT", "RELAXED_UNIQUE") for r in results)
    return 0 if found_any else 2


if __name__ == "__main__":
    raise SystemExit(main())
