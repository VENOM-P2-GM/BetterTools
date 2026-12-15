#!/usr/bin/env python3
"""Tests for extract_signatures.py using a synthetic AArch64 ELF.

Run with the stdlib test runner (no pytest needed)::

    python3 scripts/test_extract_signatures.py
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import extract_signatures as ex  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[1]

# ---------------------------------------------------------------------------
# Tiny AArch64 instruction encoders (just the forms the tests need)
# ---------------------------------------------------------------------------

RET = 0xD65F03C0
NOP = 0xD503201F
STP_PRE = 0xA9BF7BFD          # STP X29, X30, [SP, #-16]!
MOV_X29_SP = 0x910003FD       # ADD X29, SP, #0


def mov_reg(rd: int, rm: int) -> int:
    return 0xAA000000 | (rm << 16) | (31 << 5) | rd  # ORR rd, XZR, rm


def ldr_uimm(rt: int, rn: int, byte_off: int, size: int = 3) -> int:
    return (size << 30) | (0b111 << 27) | (1 << 24) \
        | (((byte_off >> size) & 0xFFF) << 10) | (rn << 5) | rt


def ldur(rt: int, rn: int, imm9: int) -> int:
    return (3 << 30) | (0b111 << 27) | ((imm9 & 0x1FF) << 12) | (rn << 5) | rt


def add_imm(rd: int, rn: int, imm: int) -> int:
    return 0x91000000 | ((imm & 0xFFF) << 10) | (rn << 5) | rd


def movz(rd: int, imm16: int, hw: int = 0) -> int:
    return 0xD2800000 | (hw << 21) | ((imm16 & 0xFFFF) << 5) | rd


def bl(word_offset: int) -> int:
    return 0x94000000 | (word_offset & 0x3FFFFFF)


def bl_to(target_va: int, pc: int) -> int:
    return bl((target_va - pc) // 4)


def adrp(rd: int, target_page: int, pc: int) -> int:
    imm = (target_page - (pc & ~0xFFF)) >> 12
    return 0x90000000 | ((imm & 0x3) << 29) | (0b10000 << 24) \
        | (((imm >> 2) & 0x7FFFF) << 5) | rd


def pattern_of(words: list[int], *wildcard_word_bytes: tuple[int, int]) -> str:
    """Repo-style pattern string; (word, byte) pairs become '?'."""
    wild = set(wildcard_word_bytes)
    tokens: list[str] = []
    for wi, word in enumerate(words):
        for b in range(4):
            tokens.append("?" if (wi, b) in wild
                          else f"{(word >> (8 * b)) & 0xFF:02X}")
    return " ".join(tokens)


# ---------------------------------------------------------------------------
# Synthetic ELF builder
# ---------------------------------------------------------------------------

TEXT_VA = 0x10000
TEXT_OFF = 0x1000
RODATA_VA = 0x20000
RODATA_OFF = 0x3000
NOTE_OFF = 0x3200
SH_OFF = 0x5000


SYNTHETIC_BODIES: dict[str, list[int]] = {}


def build_synthetic_elf(path: Path) -> dict[str, int]:
    """Write a small ELF64/AArch64 shared object; return function VAs."""
    raknet_str = b"RakNet::Update called\x00"
    rodata_prefix = (b"1.26.66.02\x00" * 3) + b"MinecraftPE 1.26.66.02\x00" \
        + b"9.9.9\x00" + b"1.2.840.113549\x00" * 3  # OID noise must not win
    raknet_str_va = RODATA_VA + len(rodata_prefix)
    # --- "new build" function bodies ------------------------------------
    func_a_new = [STP_PRE, MOV_X29_SP, mov_reg(20, 0), ldr_uimm(0, 0, 0x660),
                  bl(16), ldr_uimm(1, 0, 0x1D0), add_imm(2, 0, 0x38), RET]
    func_a_clone = [STP_PRE, MOV_X29_SP, mov_reg(21, 0), ldr_uimm(0, 0, 0x670),
                    RET, RET]
    func_b = [STP_PRE, movz(0, 0x1234), ldr_uimm(0, 0, 0x38),
              ldr_uimm(1, 0, 0x3C), RET]
    chunk_c = [movz(0, 0x4321), add_imm(0, 0, 0x10), RET, NOP]
    func_f = [STP_PRE, movz(3, 0x777), add_imm(3, 3, 0x20), RET]

    words: list[int] = []
    vas: dict[str, int] = {}

    def place(name: str, body: list[int]) -> None:
        while len(words) % 8:
            words.append(RET)
        vas[name] = TEXT_VA + len(words) * 4
        SYNTHETIC_BODIES[name] = list(body)
        words.extend(body)
        words.append(NOP)  # isolated NOP: keeps the "missing" NOP*4 absent

    def next_va() -> int:
        padded = ((len(words) + 7) // 8) * 8
        return TEXT_VA + padded * 4

    place("func_a", func_a_new)
    place("func_a_clone", func_a_clone)
    place("func_b", func_b)
    place("chunk_c1", chunk_c)
    place("chunk_c2", chunk_c)
    place("func_f", func_f)
    place("func_offhand_slot", [STP_PRE, ldr_uimm(0, 0, 0x88), RET])
    fp_va = next_va()
    place("func_first_person",
          [STP_PRE, bl_to(vas["func_offhand_slot"], fp_va + 4),
           movz(1, 0x111), RET])
    rh_va = next_va()
    place("func_render_hand",
          [STP_PRE, bl_to(fp_va, rh_va + 4),
           bl_to(vas["func_offhand_slot"], rh_va + 8), RET])
    cand_va = next_va()
    place("func_offhand_candidate",
          [STP_PRE, bl_to(fp_va, cand_va + 4),
           bl_to(vas["func_offhand_slot"], cand_va + 8),
           ldr_uimm(2, 0, 0xA8), RET])
    place("func_decoy", [STP_PRE, bl_to(vas["func_offhand_candidate"], next_va() + 4), RET])
    rak_va = next_va()
    place("func_raknet",
          [STP_PRE, adrp(0, raknet_str_va & ~0xFFF, rak_va + 4),
           add_imm(0, 0, raknet_str_va & 0xFFF),
           bl_to(vas["func_offhand_slot"], rak_va + 12), RET])

    text = b"".join(struct.pack("<I", w) for w in words)
    # A version string inside the *executable* segment: libminecraftpe.so
    # keeps .rodata in its big R+X PT_LOAD, so the scan must not skip
    # executable segments outright (strict-boundary mode).
    text += b"\x00Version: 1.26.66.02\x00"
    assert len(text) <= RODATA_OFF - TEXT_OFF, "synthetic text overflows its segment"

    rodata = rodata_prefix + raknet_str

    build_id = bytes(range(20))
    note = struct.pack("<III", 4, 20, 3) + b"GNU\x00" + build_id

    # --- dynamic symbols --------------------------------------------------
    dynstr = b"\x00"
    name_offsets: dict[str, int] = {}

    def dyn_name(name: str) -> int:
        nonlocal dynstr
        off = len(dynstr)
        name_offsets[name] = off
        dynstr += name.encode() + b"\x00"
        return off

    syms = [
        ("", 0, 0),
        ("_ZN14ClientInstance16getLocalPlayerEv", vas["func_a"], 32),
        ("_ZN7Weather14getRainLevelEv", vas["func_b"], 20),
        ("_ZN14ClientInstance5timerEv", TEXT_VA, 8),
        ("_ZN7RakNet6RakPeer6UpdateEv", vas["func_raknet"], 20),
        ("_ZN6webrtc20NetworkControlUpdateC1Ev", vas["func_decoy"], 20),
        ("_ZN6webrtc20NetworkControlUpdateC2Ev", vas["func_decoy"], 20),
    ]
    dynsym = b""
    for name, value, size in syms:
        dynsym += struct.pack("<IBBHQQ", dyn_name(name) if name else 0,
                              0x12, 0, 3, value, size)

    shstrtab = b"\x00.dynsym\x00.dynstr\x00.text\x00.shstrtab\x00"
    sh_names = {".dynsym": 1, ".dynstr": 9, ".text": 17, ".shstrtab": 23}
    dynsym_off = 0x4000
    dynstr_off = dynsym_off + len(dynsym)
    text_sh_off = TEXT_OFF
    shstr_off = dynstr_off + len(dynstr)

    def sh(name: str, shtype: int, flags: int, addr: int, off: int, size: int,
           link: int, entsize: int) -> bytes:
        return struct.pack("<IIQQQQIIQQ", sh_names.get(name, 0), shtype, flags,
                           addr, off, size, link, 0, 8, entsize)

    sections = b"".join([
        b"\x00" * 64,
        sh(".dynsym", 11, 0, 0, dynsym_off, len(dynsym), 2, 24),
        sh(".dynstr", 3, 0, 0, dynstr_off, len(dynstr), 0, 0),
        sh(".text", 1, 0x6, TEXT_VA, text_sh_off, len(text), 0, 4),
        sh(".shstrtab", 3, 0, 0, shstr_off, len(shstrtab), 0, 0),
    ])

    def ph(ptype: int, flags: int, off: int, va: int, size: int) -> bytes:
        return struct.pack("<IIQQQQQQ", ptype, flags, off, va, va, size, size, 0x1000)

    phdrs = b"".join([
        ph(1, 5, TEXT_OFF, TEXT_VA, len(text)),          # PT_LOAD R+X (scanned)
        ph(1, 4, RODATA_OFF, RODATA_VA, len(rodata)),    # PT_LOAD R
        ph(4, 4, NOTE_OFF, 0, len(note)),                # PT_NOTE
    ])
    e_ident = b"\x7fELF" + bytes([2, 1, 1, 0]) + b"\x00" * 8
    ehdr = e_ident + struct.pack(
        "<HHIQQQIHHHHHH", 3, 183, 1, 0, 64, SH_OFF, 0, 64, 56, 3, 64, 5, 4)

    blob = bytearray(SH_OFF + len(sections))
    blob[0:len(ehdr)] = ehdr
    blob[64:64 + len(phdrs)] = phdrs
    blob[TEXT_OFF:TEXT_OFF + len(text)] = text
    blob[RODATA_OFF:RODATA_OFF + len(rodata)] = rodata
    blob[NOTE_OFF:NOTE_OFF + len(note)] = note
    blob[dynsym_off:dynsym_off + len(dynsym)] = dynsym
    blob[dynstr_off:dynstr_off + len(dynstr)] = dynstr
    blob[shstr_off:shstr_off + len(shstrtab)] = shstrtab
    blob[SH_OFF:SH_OFF + len(sections)] = sections
    path.write_bytes(bytes(blob))
    return vas


# Old-build patterns (what the repo currently ships) for the synthetic SE.
FUNC_A_OLD_WORDS = [STP_PRE, MOV_X29_SP, mov_reg(19, 0), ldr_uimm(0, 0, 0x658),
                    bl(64), ldr_uimm(1, 0, 0x1D0), add_imm(2, 0, 0x38), RET]
FUNC_B_WORDS = [STP_PRE, movz(0, 0x1234), ldr_uimm(0, 0, 0x38),
                ldr_uimm(1, 0, 0x3C), RET]
CHUNK_C_WORDS = [movz(0, 0x4321), add_imm(0, 0, 0x10), RET, NOP]
FUNC_F_WORDS = [STP_PRE, movz(3, 0x777), add_imm(3, 3, 0x20), RET]


def synthetic_defs() -> list[ex.SignatureDef]:
    return [
        # exact-match breakers + relaxed unique (offset 0x658 -> 0x660)
        ex.SignatureDef("ClientInstanceGetLocalPlayer",
                        pattern_of(FUNC_A_OLD_WORDS, (0, 0))),
        # unchanged function
        ex.SignatureDef("WeatherGetRainLevel",
                        pattern_of(FUNC_B_WORDS, (0, 0))),
        # duplicated chunk in the new build
        ex.SignatureDef("AmbiguousThing", pattern_of(CHUNK_C_WORDS)),
        # first 16 bytes of the old FuncA: relaxed matches FuncA + clone
        ex.SignatureDef("ShortRelaxed", pattern_of(FUNC_A_OLD_WORDS[:4])),
        # NOP x4 never occurs contiguously
        ex.SignatureDef("MissingThing", pattern_of([NOP, NOP, NOP, NOP])),
        ex.SignatureDef("EmptyThing", ""),
        # adjustment handling (resolved = match + 16)
        ex.SignatureDef("AdjustedThing", pattern_of(FUNC_F_WORDS, (0, 0)),
                        adjustment=16),
        ex.SignatureDef("ActorGetOffhandSlot",
                        pattern_of(SYNTHETIC_BODIES["func_offhand_slot"], (0, 0))),
        ex.SignatureDef(
            "ItemInHandRendererRenderFirstPerson",
            pattern_of(SYNTHETIC_BODIES["func_first_person"], (0, 0))),
        ex.SignatureDef(
            "ItemInHandRendererRenderHand",
            pattern_of(SYNTHETIC_BODIES["func_render_hand"], (0, 0))),
        ex.SignatureDef("ItemInHandRenderOffhandItem", ""),
        ex.SignatureDef("RaknetUpdate", ""),
    ]


class SyntheticElfTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls._tmp = tempfile.TemporaryDirectory()
        cls.so_path = Path(cls._tmp.name) / "libminecraftpe.so"
        cls.vas = build_synthetic_elf(cls.so_path)
        cls.elf = ex.ElfFile(cls.so_path)
        cls.results = {d.sid: ex.analyse_signature(cls.elf, d, 5, 64)
                       for d in synthetic_defs()}

    @classmethod
    def tearDownClass(cls) -> None:
        cls.elf.close()
        cls._tmp.cleanup()

    def test_elf_metadata(self) -> None:
        self.assertEqual(self.elf.build_id, bytes(range(20)).hex())
        self.assertEqual(len(self.elf.scanned_segments), 1)
        seg = self.elf.scanned_segments[0]
        self.assertEqual(seg.vaddr, TEXT_VA)
        names = {s["name"]: s["value"] for s in self.elf.dynsym}
        self.assertEqual(names["_ZN14ClientInstance16getLocalPlayerEv"],
                         self.vas["func_a"])
        off = self.elf.va_to_offset(self.vas["func_b"])
        self.assertEqual(self.elf.offset_to_va(off), self.vas["func_b"])

    def test_exact_still_matches(self) -> None:
        res = self.results["WeatherGetRainLevel"]
        self.assertEqual(res.status, "OK_EXACT")
        self.assertEqual(res.resolved_va, self.vas["func_b"])

    def test_relaxed_unique_and_generated_pattern(self) -> None:
        res = self.results["ClientInstanceGetLocalPlayer"]
        self.assertEqual(res.status, "RELAXED_UNIQUE", res.note)
        self.assertEqual(res.match_va, self.vas["func_a"])
        self.assertIsNotNone(res.new_pattern)
        assert res.new_pattern is not None
        tokens = res.new_pattern.split()
        self.assertEqual(len(tokens) % 4, 0)
        self.assertTrue(all(t == "?" or len(t) == 2 for t in tokens),
                        "generated tokens must use single '?' wildcards")
        compiled = ex.compile_pattern(
            ex.SignatureDef(res.sid, res.new_pattern))
        assert compiled is not None
        self.assertTrue(compiled.has_anchor(),
                        "runtime scanner requires a fully fixed anchor word")
        self.assertEqual(ex.find_matches(self.elf, compiled), [self.vas["func_a"]])

    def test_ambiguous_exact(self) -> None:
        res = self.results["AmbiguousThing"]
        self.assertEqual(res.status, "AMBIGUOUS_EXACT")
        self.assertEqual(sorted(res.exact_matches),
                         [self.vas["chunk_c1"], self.vas["chunk_c2"]])

    def test_relaxed_ambiguous(self) -> None:
        res = self.results["ShortRelaxed"]
        self.assertEqual(res.status, "RELAXED_AMBIGUOUS")
        self.assertEqual(sorted(res.relaxed_matches),
                         [self.vas["func_a"], self.vas["func_a_clone"]])

    def test_missing_and_empty(self) -> None:
        self.assertEqual(self.results["MissingThing"].status, "MISSING")
        self.assertEqual(self.results["EmptyThing"].status, "EMPTY")

    def test_adjustment(self) -> None:
        res = self.results["AdjustedThing"]
        self.assertEqual(res.status, "OK_EXACT")
        self.assertEqual(res.match_va, self.vas["func_f"])
        self.assertEqual(res.resolved_va, self.vas["func_f"] + 16)

    def test_version_candidates(self) -> None:
        candidates = ex.find_version_candidates(self.elf)
        self.assertTrue(candidates)
        self.assertEqual(candidates[0]["version"], "1.26.66.02")
        self.assertGreaterEqual(candidates[0]["count"], 5)

    def test_bedrock_version_candidates(self) -> None:
        candidates = ex.find_bedrock_version_candidates(self.elf)
        self.assertTrue(candidates)
        self.assertEqual(candidates[0]["version"], "1.26.66.02")
        self.assertNotIn("1.2.840.113549",
                         [c["version"] for c in candidates])
        self.assertFalse(ex._is_bedrock_version(b"2.16.840.1"))
        self.assertFalse(ex._is_bedrock_version(b"1.2.840.113549"))
        self.assertFalse(ex._is_bedrock_version(b"1.9.9"))
        self.assertTrue(ex._is_bedrock_version(b"1.26.66"))

    def test_dynsym_hint(self) -> None:
        hints = ex.dynsym_hints(self.elf, "ClientInstanceGetLocalPlayer")
        self.assertTrue(any(h["va"] == self.vas["func_a"] for h in hints), hints)

    def test_function_immediates(self) -> None:
        imms = ex.function_immediates(self.elf, self.vas["func_a"])
        self.assertIn(0x660, imms)   # shifted mGuiData neighbour
        self.assertIn(0x1D0, imms)   # mLevelRenderer, unchanged

    def test_immediate_scan(self) -> None:
        counts, _adds = ex.scan_immediate_counts(self.elf, progress=False)
        self.assertGreaterEqual(counts.get(0x660, 0), 1)
        self.assertGreaterEqual(counts.get(0x1D0, 0), 1)
        self.assertEqual(counts.get(0x658, 0), 0)


class DecoderTest(unittest.TestCase):
    def test_ldst_decoding(self) -> None:
        self.assertEqual(ex.decode_ldst(ldr_uimm(0, 0, 0x658)),
                         ("uimm", 0x658, 0, 0))
        self.assertEqual(ex.decode_ldst(ldr_uimm(2, 5, 0x23, size=0)),
                         ("uimm", 0x23, 5, 2))
        self.assertEqual(ex.decode_ldst(ldur(1, 2, -8)), ("unscaled", -8, 2, 1))
        # STP X0, X1, [X2, #0x20] (64-bit pair, signed offset)
        pair = (2 << 30) | (0b101 << 27) | (0b010 << 23) | (4 << 15) \
            | (1 << 10) | (2 << 5) | 0
        self.assertEqual(ex.decode_ldst(pair), ("pair", 0x20, 2, 0))
        self.assertIsNone(ex.decode_ldst(NOP))
        # SIMD form (V=1) is intentionally not decoded
        self.assertIsNone(ex.decode_ldst(ldr_uimm(0, 0, 0x10) | (1 << 26)))

    def test_addsub_imm_decoding(self) -> None:
        self.assertEqual(ex.decode_addsub_imm(add_imm(2, 0, 0x38)), 0x38)
        shifted = 0x91400000 | (0x123 << 10) | (1 << 5) | 0  # ADD sh=1
        self.assertEqual(ex.decode_addsub_imm(shifted), 0x123 << 12)
        self.assertIsNone(ex.decode_addsub_imm(RET))


class VersionAndTokensTest(unittest.TestCase):
    def test_version_boundary(self) -> None:
        ok = ex._version_boundary_ok
        self.assertTrue(ok(b"\x001.26.66.02\x00", 1, 11))
        self.assertTrue(ok(b' "version":"1.2.3"', 12, 17))
        self.assertFalse(ok(b"\x011.2.3\x99", 1, 6))      # code garbage
        self.assertFalse(ok(b"a1.2.3b", 1, 6))              # glued to letters
        self.assertFalse(ok(b"\x001.2.3.4.5\x00", 1, 6))  # longer number

    def test_signature_tokens(self) -> None:
        self.assertEqual(
            ex.signature_tokens("ItemInHandRenderOffhandItem"),
            ["render", "offhand"])
        self.assertEqual(
            ex.signature_tokens("ClientInstanceGetLocalPlayer"),
            ["client", "instance", "local", "player"])
        self.assertEqual(ex.signature_tokens("RaknetUpdate"),
                         ["raknet", "update"])


class ManualFinderTest(unittest.TestCase):
    """The manual finder must locate EMPTY-pattern functions without a
    disassembler/IDA - this is what runs for the user inside Colab."""

    @classmethod
    def setUpClass(cls) -> None:
        cls._tmp = tempfile.TemporaryDirectory()
        cls.so_path = Path(cls._tmp.name) / "libminecraftpe.so"
        cls.vas = build_synthetic_elf(cls.so_path)
        cls.elf = ex.ElfFile(cls.so_path)
        cls.results = [ex.analyse_signature(cls.elf, d, 5, 64)
                       for d in synthetic_defs()]

    @classmethod
    def tearDownClass(cls) -> None:
        cls.elf.close()
        cls._tmp.cleanup()

    def test_offhand_candidate_ranked_first(self) -> None:
        candidates = ex.manual_candidates_for(
            self.elf, self.results, "ItemInHandRenderOffhandItem")
        self.assertTrue(candidates)
        top = candidates[0]
        self.assertEqual(top.va, self.vas["func_offhand_candidate"])
        self.assertIn(self.vas["func_first_person"], top.shared_callees)
        self.assertIn(self.vas["func_offhand_slot"], top.shared_callees)
        decoy = next(c for c in candidates
                     if c.va == self.vas["func_decoy"])
        self.assertLess(decoy.score, top.score)
        self.assertGreaterEqual(top.bl_callers, 1)
        self.assertTrue(any("BL callers" in e for e in top.evidence),
                        top.evidence)
        self.assertIsNotNone(top.pattern)
        assert top.pattern is not None
        compiled = ex.compile_pattern(
            ex.SignatureDef("ItemInHandRenderOffhandItem", top.pattern))
        assert compiled is not None
        self.assertEqual(ex.find_matches(self.elf, compiled, max_matches=2),
                         [top.va])

    def test_raknet_candidate_by_dynsym_and_string(self) -> None:
        candidates = ex.manual_candidates_for(
            self.elf, self.results, "RaknetUpdate")
        self.assertTrue(candidates)
        top = candidates[0]
        self.assertEqual(top.va, self.vas["func_raknet"])
        self.assertEqual(top.dynsym_name, "_ZN7RakNet6RakPeer6UpdateEv")
        self.assertTrue(any("RakNet::Update" in s for s in top.strings),
                        top.strings)
        self.assertTrue(any("string xref" in e for e in top.evidence))
        decoy = next(c for c in candidates
                     if c.va == self.vas["func_decoy"])
        self.assertEqual(decoy.dynsym_name,
                         "_ZN6webrtc20NetworkControlUpdateC1Ev")
        self.assertEqual(
            sum("dynsym hit" in e for e in decoy.evidence), 1)
        self.assertLess(decoy.score, top.score)

    def test_keyword_weights_alias_dedupe_and_bl_callers(self) -> None:
        self.assertEqual(ex._keyword_weight("raknet"), 60)
        self.assertEqual(ex._keyword_weight("update"), 8)
        self.assertEqual(
            ex._dynsym_base_key("_ZN6webrtc20NetworkControlUpdateC1Ev"),
            ex._dynsym_base_key("_ZN6webrtc20NetworkControlUpdateC2Ev"))
        callers = ex.bl_callers_map(
            self.elf, {self.vas["func_first_person"]})
        sites = callers[self.vas["func_first_person"]]
        self.assertIn(self.vas["func_render_hand"] + 4, sites)
        self.assertIn(self.vas["func_offhand_candidate"] + 4, sites)

    def test_xref_and_enclosing_function(self) -> None:
        raknet_va = self.vas["func_raknet"]
        self.assertEqual(
            ex.enclosing_function_start(self.elf, raknet_va + 8), raknet_va)
        starts = ex.find_function_starts(self.elf, TEXT_VA, TEXT_VA + 0x400)
        self.assertIn(self.vas["func_offhand_candidate"], starts)
        self.assertIn(raknet_va, starts)


class RepoParsingTest(unittest.TestCase):
    def test_real_repo_parses(self) -> None:
        defs = ex.parse_signatures_cpp(
            (REPO_ROOT / "src/sdk/memory/Signatures.cpp").read_text())
        self.assertGreaterEqual(len(defs), 200)
        for defn in defs:
            compiled = ex.compile_pattern(defn) if defn.pattern else None
            if compiled is not None:
                self.assertTrue(compiled.has_anchor(),
                                f"{defn.sid} has no runtime anchor word")
        offsets: list[ex.OffsetDef] = []
        for header in sorted((REPO_ROOT / "include/bettertools/sdk/offsets")
                             .glob("*.hpp")):
            offsets.extend(ex.parse_offsets_header(header))
        self.assertGreaterEqual(len(offsets), 200)
        by_key = {(o.short_namespace, o.name): o for o in offsets}
        level = by_key[("ClientInstance", "mLevelRenderer")]
        assert level.value is not None
        self.assertEqual(level.value, 0x1D0)
        self.assertEqual(ex.classify_offset(level), "field")
        self.assertEqual(
            ex.classify_offset(by_key[("EntityStorage", "IndexMask")]),
            "non-field")


class EndToEndTest(unittest.TestCase):
    def test_main_writes_updated_cpp_and_reports(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            so_path = root / "libminecraftpe.so"
            vas = build_synthetic_elf(so_path)
            repo = root / "repo"
            sig_dir = repo / "src/sdk/memory"
            sig_dir.mkdir(parents=True)
            defs = synthetic_defs()
            lines = "\n".join(
                f'    SignatureDefinition{{SignatureId::{d.sid}, "{d.pattern}"'
                + (f", {d.adjustment}" if d.adjustment else "") + "},"
                for d in defs)
            (sig_dir / "Signatures.cpp").write_text(
                "definitions{{\n" + lines + "\n}};\n")
            off_dir = repo / "include/bettertools/sdk/offsets"
            off_dir.mkdir(parents=True)
            (off_dir / "Core.hpp").write_text(
                "#pragma once\n#include <cstddef>\n"
                "namespace bettertools::sdk::offsets {\n"
                "namespace ClientInstance {\n"
                "inline constexpr std::size_t mLevelRenderer = 0x1D0;\n"
                "inline constexpr std::size_t mGuiData = 0x658;\n"
                "}\n"
                "namespace Weather {\n"
                "inline constexpr std::size_t mRainLevel = 0x38;\n"
                "inline constexpr std::size_t mOldRainLevel = 0x34;\n"
                "}\n"
                "}\n")
            out_dir = root / "out"
            rc = ex.main(["--so", str(so_path), "--repo", str(repo),
                          "--out-dir", str(out_dir), "--manual-find"])
            self.assertEqual(rc, 0)

            payload = json.loads((out_dir / "results.json").read_text())
            by_id = {s["id"]: s for s in payload["signatures"]}
            self.assertEqual(by_id["ClientInstanceGetLocalPlayer"]["status"],
                             "RELAXED_UNIQUE")
            self.assertEqual(by_id["WeatherGetRainLevel"]["status"], "OK_EXACT")
            self.assertEqual(by_id["MissingThing"]["status"], "MISSING")
            self.assertEqual(payload["version_candidates"][0]["version"],
                             "1.26.66.02")
            self.assertEqual(
                payload["bedrock_version_candidates"][0]["version"],
                "1.26.66.02")

            updated = (out_dir / "Signatures.updated.cpp").read_text()
            self.assertIn(by_id["ClientInstanceGetLocalPlayer"]["new_pattern"],
                          updated)
            self.assertIn(by_id["WeatherGetRainLevel"]["old_pattern"], updated)
            self.assertIn("RELAXED_UNIQUE",
                          (out_dir / "report.md").read_text())
            manual_summary = (out_dir / "manual_summary.md").read_text()
            self.assertIn("RaknetUpdate", manual_summary)
            self.assertIn(f"0x{vas['func_raknet']:X}", manual_summary)
            self.assertIn("ItemInHandRenderOffhandItem", manual_summary)
            offsets_report = (out_dir / "offsets_report.md").read_text()
            self.assertIn("mOldRainLevel", offsets_report)
            self.assertIn("NOT_FOUND", offsets_report)
            gui = next(r for r in payload["offsets"] if r["name"] == "mGuiData")
            self.assertEqual(gui["status"], "NOT_FOUND")
            self.assertIn(0x660, gui["neighbours"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
