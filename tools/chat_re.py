#!/usr/bin/env python3
"""Locate the client chat send path in libminecraftpe.so (v7).

Run it in Google Colab:

    !pip install -q capstone
    from google.colab import drive
    drive.mount('/content/drive')
    exec(open('/content/drive/MyDrive/chat_re.py').read())

Version 1 looked for the vtable through `getId()`, which found the thunk but
no vtable slot: in this build `getId()` is not the entry the vtable is keyed
on. Version 2 walks the other way, starting from the type_info name:

    "ChatPacket" string -> type_info -> vtable -> constructor -> callers

and reports the strings each caller references, which is what names the
routine that actually signs and sends player chat.
"""

import os
import re
import struct
import subprocess
import sys

VERSION = "v9"
DRIVE_ROOT = os.environ.get("DRIVE_ROOT", "/content/drive")
SO_PATH = os.environ.get("SO_PATH", "")
# comma/space separated hex addresses to disassemble on their own, e.g.
# DISASM=0x9a40a40,0x9a409e8 python3 chat_re.py
DISASM = os.environ.get("DISASM", "").strip()
REPORT_PATH = os.environ.get("REPORT_PATH",
                             os.path.join(DRIVE_ROOT, "MyDrive", "chat_re_report9.txt"))
MIN_SO_BYTES = 50 * 1024 * 1024

try:
    import numpy as np
except ImportError:  # Colab always ships numpy
    np = None

TARGETS = ("TextPacket", "ChatPacket")
DATA_SECTIONS = (".data.rel.ro", ".data.rel.ro.local", ".data", ".rodata")


# --------------------------------------------------------------------------
# ELF helpers
# --------------------------------------------------------------------------

def read_sections(path):
    out = subprocess.getoutput("readelf -S -W %r" % path)
    sections, order = {}, []
    for line in out.splitlines():
        m = re.match(
            r"\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)",
            line,
        )
        if not m:
            continue
        name, _kind, addr, off, size = m.groups()
        sections[name] = (int(addr, 16), int(off, 16), int(size, 16))
        order.append(name)
    return sections, order


def off_to_va(sections, order, off):
    for name in order:
        addr, sec_off, size = sections[name]
        if addr and sec_off <= off < sec_off + size:
            return addr + (off - sec_off), name
    return None, None


def va_to_off(sections, order, va):
    for name in order:
        addr, sec_off, size = sections[name]
        if addr and addr <= va < addr + size:
            return sec_off + (va - addr), name
    return None, None


def cstring(blob, off, limit=120):
    end = blob.find(b"\x00", off, off + limit)
    if end < 0:
        return None
    raw = blob[off:end]
    if len(raw) < 3 or any(b < 0x20 or b > 0x7E for b in raw):
        return None
    return raw.decode("ascii", "replace")


def string_start(off, back=200):
    """Start of the printable run that contains off."""
    start = off
    while start > 0 and off - start < back and 0x20 <= BLOB[start - 1] <= 0x7E:
        start -= 1
    return start


def demangle(name):
    out, i = [], 0
    while i < len(name):
        if name[i].isdigit():
            j = i
            while j < len(name) and name[j].isdigit():
                j += 1
            length = int(name[i:j])
            out.append(name[j:j + length])
            i = j + length
        else:
            if name[i] not in "$._":
                out.append(name[i])
            i += 1
    return "::".join(part for part in out if part)


def parse_signature(spec):
    """Turns "? ? 12 A9 ? ?" into (data, mask) byte strings."""
    data, mask = bytearray(), bytearray()
    for token in spec.split():
        if token in ("?", "??"):
            data.append(0)
            mask.append(0)
        else:
            data.append(int(token, 16))
            mask.append(0xFF)
    return bytes(data), bytes(mask)


def find_signature(blob, start, end, data, mask):
    """Anchors on the longest literal run, then verifies the whole mask."""
    best_at, best_len, i = 0, 0, 0
    while i < len(mask):
        if mask[i]:
            j = i
            while j < len(mask) and mask[j]:
                j += 1
            if j - i > best_len:
                best_at, best_len = i, j - i
            i = j
        else:
            i += 1
    if not best_len:
        return []
    hits, pos = [], start
    anchor = data[best_at:best_at + best_len]
    while True:
        found = blob.find(anchor, pos, end)
        if found < 0:
            return hits
        base = found - best_at
        if base >= start and all(mask[k] == 0 or blob[base + k] == data[k]
                                 for k in range(len(mask))):
            hits.append(base)
        pos = found + 1


def in_sections(sections, order, needle, limit=40, sections_to_scan=DATA_SECTIONS):
    """File offsets of a byte pattern inside the given sections."""
    hits = []
    for name in sections_to_scan:
        if name not in sections:
            continue
        _addr, off, size = sections[name]
        pos = off
        while len(hits) < limit:
            i = blob_find(needle, pos, off + size)
            if i < 0:
                break
            hits.append(i)
            pos = i + 1
    return hits


BLOB = b""


def blob_find(needle, start, end):
    return BLOB.find(needle, start, end)


def pointers_to(sections, order, va, limit=40):
    """Every 8-byte little-endian value equal to va inside the data sections."""
    out = []
    for name in DATA_SECTIONS:
        if name not in sections:
            continue
        _addr, off, size = sections[name]
        pos = off
        while len(out) < limit:
            i = blob_find(struct.pack("<Q", va), pos, off + size)
            if i < 0:
                break
            out.append(i)
            pos = i + 1
    return out


# --------------------------------------------------------------------------
# ARM64 helpers
# --------------------------------------------------------------------------

class Arm64Text:
    def __init__(self, blob, sections):
        self.blob = blob
        self.va, self.off, self.size = sections[".text"]
        count = self.size // 4
        self.words = None
        if np is not None:
            try:
                # frombuffer on the mmap avoids copying ~200 MB.
                self.words = np.frombuffer(blob, dtype="<u4", count=count, offset=self.off)
            except (TypeError, ValueError, BufferError):
                raw = blob[self.off:self.off + count * 4]
                self.words = np.frombuffer(raw, dtype="<u4")

    def xrefs_to(self, target_va):
        w = self.words
        if w is None:
            return []
        idx = np.nonzero((w[:-1] & 0x9F000000) == 0x90000000)[0]
        if idx.size == 0:
            return []
        w1 = w[idx]
        w2 = w[idx + 1]
        rd = w1 & 0x1F
        ok = ((w2 & 0xFF800000) == 0x91000000) & ((w2 & 0x1F) == rd) & (((w2 >> 5) & 0x1F) == rd)
        idx, w1, w2 = idx[ok], w1[ok], w2[ok]
        if idx.size == 0:
            return []
        imm = (((w1 >> 5) & 0x7FFFF).astype(np.int64) << 2) | ((w1 >> 29) & 0x3)
        imm = np.where(imm >= (1 << 20), imm - (1 << 21), imm)
        pc = idx.astype(np.int64) * 4 + self.va
        page = (pc & ~0xFFF) + (imm << 12)
        addr = page + ((w2 >> 10) & 0xFFF)
        return [int(x) for x in pc[addr == target_va]]

    def calls_to(self, target_va):
        w = self.words
        if w is None:
            return []
        idx = np.nonzero((w & 0xFC000000) == 0x94000000)[0]
        if idx.size == 0:
            return []
        off = w[idx].astype(np.int64) & 0x3FFFFFF
        off = np.where(off >= (1 << 25), off - (1 << 26), off)
        src = idx.astype(np.int64) * 4 + self.va
        return [int(x) for x in src[(src + off * 4) == target_va]]

    def func_start(self, va, window=0x8000):
        pos = va - 4
        limit = max(self.va, va - window)
        while pos >= limit:
            insn = struct.unpack_from("<I", self.blob, self.off + (pos - self.va))[0]
            if (insn & 0xFFC07FFF) == 0xA9807BFD:  # stp x29, x30, [sp, #-imm]!
                return pos
            pos -= 4
        return None

    def literal_refs(self, target_va, limit=8):
        """Occurrences of target_va as an 8-byte literal inside .text."""
        needle = struct.pack("<Q", target_va)
        hits, pos = [], self.off
        while len(hits) < limit:
            i = BLOB.find(needle, pos, self.off + self.size)
            if i < 0:
                break
            hits.append(self.va + (i - self.off))
            pos = i + 1
        return hits

    def packet_id_functions(self, packet_id):
        mov = struct.pack("<I", 0x52800000 | ((packet_id & 0xFFFF) << 5))
        pattern = mov + struct.pack("<I", 0xD65F03C0)
        hits, pos = [], self.off
        while True:
            i = BLOB.find(pattern, pos, self.off + self.size)
            if i < 0:
                return hits
            hits.append(self.va + (i - self.off))
            pos = i + 1

    def imm_sites(self, value):
        """Every movz wN,#value, whatever the destination register is."""
        w = self.words
        if w is None:
            return []
        idx = np.nonzero((w & np.uint32(0xFFE0001F)) == np.uint32(0x52800000))[0]
        if idx.size == 0:
            return []
        imm = (w[idx] >> np.uint32(5)) & np.uint32(0xFFFF)
        return [int(self.va + int(i) * 4) for i in idx[imm == np.uint32(value & 0xFFFF)]]

    def calls_near(self, va, back=0x100, fwd=0x100):
        """(site, target) for every BL within a window around va."""
        out = []
        for pos in range(va - back, va + fwd, 4):
            if pos < self.va or pos >= self.va + self.size:
                continue
            insn = struct.unpack_from("<I", self.blob, self.off + (pos - self.va))[0]
            if (insn & 0xFC000000) != 0x94000000:
                continue
            off = insn & 0x3FFFFFF
            if off & (1 << 25):
                off -= 1 << 26
            out.append((pos, pos + off * 4))
        return out

    def strings_near(self, va, back=0x100, fwd=0x100):
        """(delta, text) for adrp/add string loads around va."""
        out, seen = [], set()
        for pos in range(va - back, va + fwd, 4):
            s = self.string_ref(pos)
            if s and 4 <= len(s) <= 90 and s not in seen:
                seen.add(s)
                out.append((pos - va, s))
        return out

    def string_ref(self, va):
        try:
            w1, w2 = struct.unpack_from("<2I", self.blob, self.off + (va - self.va))
        except struct.error:
            return None
        if (w1 & 0x9F000000) != 0x90000000:
            return None
        rd = w1 & 0x1F
        if (w2 & 0xFF800000) != 0x91000000 or (w2 & 0x1F) != rd or ((w2 >> 5) & 0x1F) != rd:
            return None
        imm = (((w1 >> 5) & 0x7FFFF) << 2) | ((w1 >> 29) & 0x3)
        if imm & (1 << 20):
            imm -= 1 << 21
        page = ((va + 4) & ~0xFFF) + (imm << 12)
        addr = page + ((w2 >> 10) & 0xFFF)
        off, _name = va_to_off(SECTIONS, ORDER, addr)
        if off is None:
            return None
        return cstring(self.blob, off)


def parse_addrs(spec):
    addrs = []
    for part in re.split(r"[,;\s]+", spec):
        part = part.strip()
        if not part:
            continue
        try:
            addrs.append(int(part, 16))
        except ValueError:
            print("ignoring bad address %r" % part)
    return addrs


def looks_like_entry(blob, text, va):
    """A function starts with a prologue; a mid-function block does not."""
    try:
        insn = struct.unpack_from("<I", blob, text.off + (va - text.va))[0]
    except (struct.error, IndexError):
        return False
    if (insn & 0xFFC07FFF) == 0xA9807BFD:      # stp x29, x30, [sp, #-imm]!
        return True
    return (insn & 0xFFC003FF) == 0xD10003FF     # sub sp, sp, #imm


def find_entry(text, va, window=0x6000):
    """Nearest prologue at or before va, without snapping a real entry away."""
    if text is None:
        return va
    if looks_like_entry(BLOB, text, va):
        return va
    pos = va
    limit = max(text.va, va - window)
    while pos > limit:
        pos -= 4
        if looks_like_entry(BLOB, text, pos):
            return pos
    return va


def disasm_only(addrs, text=None):
    """Decode the named functions and list every field offset they touch.

    FUNC=1 snaps each address back to its prologue, WINDOW sets the number of
    bytes decoded (hex), BRIEF=1 prints only memory accesses, calls and returns
    so a long handler can still be read at a glance.
    """
    from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)

    try:
        window = int(os.environ.get("WINDOW", "0x900"), 0)
    except ValueError:
        window = 0x900
    brief = os.environ.get("BRIEF", "") not in ("", "0")
    snap = os.environ.get("FUNC", "") not in ("", "0")

    field_re = re.compile(r"\[(x\d+|sp|w\d+)(?:, #(-?0x[0-9a-f]+|-?\d+))?\]")
    for start in addrs:
        if snap and text is not None:
            entry = find_entry(text, start)
            if entry and entry != start:
                print("  0x%x is mid-function; snapping back to 0x%x" % (start, entry))
                start = entry
        report("disassembly of 0x%x%s" % (start, " (brief)" if brief else ""))
        off, name = va_to_off(SECTIONS, ORDER, start)
        if off is None:
            print("  0x%x is not inside a mapped section" % start)
            continue
        print("  in %s, file offset 0x%x" % (name, off))
        fields, calls, count, shown = [], [], 0, 0
        end = min(off + window, len(BLOB))
        for insn in md.disasm(BLOB[off:end], start):
            count += 1
            is_access = bool(field_re.search(insn.op_str))
            interesting = (is_access or insn.mnemonic in ("bl", "blr", "ret", "br", "b",
                                                          "cbz", "cbnz", "tbz", "tbnz")
                           or insn.mnemonic.startswith("b."))
            if not brief or interesting:
                print("  0x%x:\t%s\t%s" % (insn.address, insn.mnemonic, insn.op_str))
                shown += 1
            for reg, imm in field_re.findall(insn.op_str):
                if reg in ("sp", "wsp"):  # stack traffic, not a member
                    continue
                val = int(imm, 0) if imm else 0
                fields.append((val, insn.mnemonic, reg, insn.address))
            if insn.mnemonic in ("bl", "blr"):
                calls.append((insn.address, insn.op_str))
            if insn.mnemonic == "ret":
                break
        print("  -- %d instruction(s) decoded, %d printed" % (count, shown))
        if fields:
            print("  member offsets touched (offset, width, access, first at):")
            seen = set()
            for val, mnem, reg, at in fields:
                width = 4 if reg.startswith("w") or mnem.endswith("32") else 8
                key = (val, mnem)
                if key in seen:
                    continue
                seen.add(key)
                print("    +0x%-4x %-3d %-6s at 0x%x" % (val, width, mnem, at))
        if calls:
            print("  calls:")
            for at, tgt in calls:
                note = ""
                m = re.search(r"#(0x[0-9a-f]+)", tgt)
                if m and text is not None:
                    target = int(m.group(1), 16)
                    note = " fn-entry" if looks_like_entry(BLOB, text, target) else " mid-block"
                print("    at 0x%x -> %s%s" % (at, tgt, note))


SECTIONS, ORDER = {}, []


class Tee:
    def __init__(self, path):
        self.path = path
        self.file = None
        for candidate in (path, "/content/chat_re_report.txt", "/tmp/chat_re_report.txt"):
            try:
                self.file = open(candidate, "w", encoding="utf-8")
                self.path = candidate
                break
            except OSError:
                continue
        self.out = sys.stdout

    def write(self, text):
        self.out.write(text)
        self.out.flush()
        if self.file:
            self.file.write(text)
            self.file.flush()

    def flush(self):
        self.out.flush()
        if self.file:
            self.file.flush()


def report(title):
    print("\n" + "=" * 72)
    print(title)
    print("=" * 72)


def find_so():
    """Drive mounts My Drive and shared drives under different folders."""
    tried = []

    def usable(path):
        return os.path.isfile(path) and os.path.getsize(path) >= MIN_SO_BYTES

    if SO_PATH:
        tried.append(SO_PATH)
        if usable(SO_PATH):
            return SO_PATH

    import glob
    bases = [os.path.join(DRIVE_ROOT, part)
             for part in ("MyDrive", "Shareddrives", "Shared drives", "Team Drives")]
    for base in bases:
        path = os.path.join(base, "libminecraftpe.so")
        tried.append(path)
        if usable(path):
            return path
    for base in bases:
        if not os.path.isdir(base):
            continue
        for pattern in ("libminecraftpe*.so", "*/libminecraftpe*.so",
                        "*/*/libminecraftpe*.so", "*/*/*/libminecraftpe*.so"):
            for path in sorted(glob.glob(os.path.join(base, pattern))):
                tried.append(path)
                if usable(path):
                    return path

    print("could not find a libminecraftpe*.so of at least %d bytes. Tried:" % MIN_SO_BYTES)
    for path in tried:
        print("   ", path)
    if os.path.isdir(DRIVE_ROOT):
        print("top level of %s:" % DRIVE_ROOT)
        for entry in sorted(os.listdir(DRIVE_ROOT))[:10]:
            print("   ", os.path.join(DRIVE_ROOT, entry))
    return None


def run():
    global BLOB, SECTIONS, ORDER, SO_PATH
    global_stdout = sys.stdout
    mirror = Tee(REPORT_PATH)
    sys.stdout = mirror
    print("chat_re %s" % VERSION)
    print("report file: %s" % mirror.path)
    print("drive root %s" % DRIVE_ROOT)

    SO_PATH = find_so()
    print("input file : %s" % SO_PATH)
    if not SO_PATH:
        print("aborting: no library found")
        return

    import time
    t0 = time.time()
    SECTIONS, ORDER = read_sections(SO_PATH)
    print("sections parsed in %.1fs" % (time.time() - t0))

    print("file :", SO_PATH, "(%d bytes)" % os.path.getsize(SO_PATH))
    for name in (".text", ".rodata", ".data.rel.ro", ".data.rel.ro.local"):
        if name in SECTIONS:
            addr, off, size = SECTIONS[name]
            print("%-18s VA 0x%x  file 0x%x  size 0x%x" % (name, addr, off, size))

    import mmap
    handle = open(SO_PATH, "rb")
    BLOB = mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ)
    print("mapped %d bytes in %.1fs" % (len(BLOB), time.time() - t0))
    text = Arm64Text(BLOB, SECTIONS)
    print("text indexed in %.1fs" % (time.time() - t0))

    if DISASM:
        addrs = parse_addrs(DISASM)
        print("disasm mode, %d address(es)" % len(addrs))
        try:
            disasm_only(addrs, text)
        finally:
            sys.stdout = global_stdout
            print("report file: %s" % mirror.path)
        return

    # ---- 1. every function that materialises the TextPacket id --------
    report("1. functions that build a TextPacket (id 9)")
    sites = text.imm_sites(9)
    print("  %d movz #9 site(s)" % len(sites), flush=True)
    groups = {}
    for site in sites:
        begin = text.func_start(site)
        groups.setdefault(begin if begin else site, []).append(site)
    print("  %d distinct function(s)" % len(groups))

    def label(va):
        found = text.strings_near(va, back=0, fwd=0x400)
        return " | ".join(t for _d, t in found[:5])

    scored = []
    for begin in sorted(groups):
        text_near = label(begin)
        calls = text.calls_near(begin, back=0, fwd=0x400)
        score = 0
        low = text_near.lower()
        for word in ("chat", "say", "message", "author", "text"):
            if word in low:
                score += 1
        scored.append((score, begin, text_near, calls))

    scored.sort(reverse=True)
    for score, begin, text_near, calls in scored[:14]:
        print("  fn 0x%-9x score=%d sites=%s" %
              (begin, score, " ".join("0x%x" % x for x in groups[begin][:4])))
        if text_near:
            print("      strings: %s" % text_near)
        for site, target in calls[:8]:
            print("      BL 0x%x -> 0x%x %s" % (site, target, "(%s)" % label(target)[:70]))

    # ---- 2. disassembly of the best candidates ------------------------
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    except ImportError:
        print("\n(install capstone to decode: !pip install -q capstone)")
        return
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)

    def disasm(start_va, length=0x220):
        report("disassembly of 0x%x" % start_va)
        base = text.off + (start_va - text.va)
        count = 0
        for insn in md.disasm(BLOB[base:base + length], start_va):
            print("  0x%x:\t%s\t%s" % (insn.address, insn.mnemonic, insn.op_str))
            count += 1
            if insn.mnemonic == "ret" or count >= 140:
                break

    def takes_string_and_sends(start_va):
        """A chat sender reads a std::string argument and calls something."""
        base = text.off + (start_va - text.va)
        code = BLOB[base:base + 0x200]
        names = []
        calls = 0
        for insn in md.disasm(code, start_va):
            if insn.mnemonic == "bl":
                calls += 1
            names.append(insn.mnemonic)
            if insn.mnemonic == "ret":
                break
        return calls >= 2

    shown = 0
    for score, begin, text_near, calls in scored:
        if shown >= 3:
            break
        if not takes_string_and_sends(begin):
            continue
        disasm(begin)
        shown += 1

    # ---- 3. the receive side, for reference ---------------------------
    report("3. ClientNetworkHandlerHandleText (field offsets already known)")
    data, mask = parse_signature(
        "? ? ? D1 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 57 D0 3B "
        "D5 F4 03 00 AA ? ? ? 91 ? ? ? F9 F3 03 02 AA ? ? ? F8 ? ? ? ? ? ? ? 12")
    hits = find_signature(BLOB, text.off, text.off + text.size, data, mask)
    for hit in hits[:2]:
        print("  handler at 0x%x" % (text.va + (hit - text.off)))


def selftest():
    """Builds a miniature type_info -> vtable -> constructor -> caller chain."""
    global BLOB, SECTIONS, ORDER
    blob = bytearray(0x2600)
    # ".rodata" holds the class name
    blob[0x2410:0x241d] = b"N10ChatPacket\x00"
    # type_info at VA 0x3300 (name pointer at +8)
    struct.pack_into("<Q", blob, 0x2308, 0x4010)
    # vtable at VA 0x3100 with its type_info pointer in front
    struct.pack_into("<Q", blob, 0x20f8, 0x3300)
    struct.pack_into("<Q", blob, 0x2100, 0x1100)
    # constructor at VA 0x1800: prologue, adrp/add -> 0x3100, ret
    struct.pack_into("<4I", blob, 0x800, 0xA9BE7BFD, 0xD0000009, 0x91040129, 0xD65F03C0)
    # caller at VA 0x1c00: prologue, bl 0x1800, ret
    imm = ((0x1800 - 0x1C04) // 4) & 0x3FFFFFF
    struct.pack_into("<4I", blob, 0xC00, 0xA9BE7BFD, 0x94000000 | imm, 0xD65F03C0, 0xD503201F)

    BLOB = bytes(blob)
    SECTIONS = {".text": (0x1000, 0x0, 0x1000),
                ".data.rel.ro": (0x3000, 0x2000, 0x400),
                ".rodata": (0x4000, 0x2400, 0x100)}
    ORDER = list(SECTIONS)

    hit = in_sections(SECTIONS, ORDER, b"ChatPacket")[0]
    off = string_start(hit)
    assert off == 0x2410, hex(off)
    name_va = off_to_va(SECTIONS, ORDER, off)[0]
    ptr = pointers_to(SECTIONS, ORDER, name_va)[0]
    ti_va = off_to_va(SECTIONS, ORDER, ptr - 8)[0]
    assert ti_va == 0x3300, hex(ti_va)
    vt_ptr = pointers_to(SECTIONS, ORDER, ti_va)[0]
    vt_va = off_to_va(SECTIONS, ORDER, vt_ptr + 8)[0]
    assert vt_va == 0x3100, hex(vt_va)
    text = Arm64Text(BLOB, SECTIONS)
    refs = text.xrefs_to(vt_va)
    assert refs == [0x1804], [hex(r) for r in refs]
    ctor = text.func_start(refs[0])
    assert ctor == 0x1800, hex(ctor)
    calls = text.calls_to(ctor)
    assert calls == [0x1C04], [hex(c) for c in calls]
    print("selftest ok")


def main():
    try:
        run()
    except BaseException:
        import traceback
        traceback.print_exc()
        raise


if __name__ == "__main__":
    if "--selftest" in sys.argv:
        selftest()
    else:
        main()
