#!/usr/bin/env python3
"""Locate the chat packet layouts in libminecraftpe.so (v6).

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

VERSION = "v6"
DRIVE_ROOT = os.environ.get("DRIVE_ROOT", "/content/drive")
SO_PATH = os.environ.get("SO_PATH", "")
REPORT_PATH = os.environ.get("REPORT_PATH",
                             os.path.join(DRIVE_ROOT, "MyDrive", "chat_re_report6.txt"))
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

    # ---- 1. RTTI names ------------------------------------------------
    report("1. type_info names")
    name_hits = []
    for target in TARGETS:
        for hit in in_sections(SECTIONS, ORDER, target.encode(), limit=8):
            begin = string_start(hit)
            raw = cstring(BLOB, begin)
            if not raw:
                continue
            pretty = demangle(raw[1:]) if raw.startswith("N") else demangle(raw)
            if not (pretty == target or pretty.endswith("::" + target)):
                continue
            va, sec = off_to_va(SECTIONS, ORDER, begin)
            print("  %-12s %r -> VA 0x%x (%s)" % (target, raw, va, sec))
            name_hits.append((target, va))

    # ---- 2. type_info -> vtable ---------------------------------------
    report("2. type_info and vtable")
    vtables = []
    for target, name_va in name_hits:
        for ptr in pointers_to(SECTIONS, ORDER, name_va, limit=4):
            ti_va, ti_sec = off_to_va(SECTIONS, ORDER, ptr - 8)
            if ti_va is None:
                continue
            print("  %s type_info 0x%x (%s)" % (target, ti_va, ti_sec))
            for vt_ptr in pointers_to(SECTIONS, ORDER, ti_va, limit=4):
                vt_va, vt_sec = off_to_va(SECTIONS, ORDER, vt_ptr + 8)
                if vt_va is None:
                    continue
                slots = [struct.unpack_from("<Q", BLOB, vt_ptr + 8 + 8 * i)[0]
                         for i in range(4)]
                print("    vtable 0x%x (%s) slots %s" %
                      (vt_va, vt_sec, " ".join("0x%x" % x for x in slots)))
                vtables.append((target, vt_va))

    # ---- 3. constructors and the offsets they store -------------------
    report("3. constructors of the packet classes")
    ctors = []
    for target, vt_va in vtables:
        refs = text.xrefs_to(vt_va)
        if not refs:
            refs = text.literal_refs(vt_va)
        for ref in refs[:6]:
            start_va = text.func_start(ref)
            if start_va and start_va not in [c for c, _n in ctors]:
                ctors.append((start_va, target))
                print("  %s ctor 0x%x (from 0x%x)" % (target, start_va, ref))

    if not ctors:
        print("  none: no code loads those vtables (RTTI may be stripped)")

    # ---- 4. disassembly ------------------------------------------------
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    except ImportError:
        print("\n(install capstone to decode the constructors: !pip install -q capstone)")
        md = None
    else:
        md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)

    def disasm(start_va, length=0x300, note=""):
        if md is None:
            return
        report(note or ("disassembly of 0x%x" % start_va))
        base = text.off + (start_va - text.va)
        code = BLOB[base:base + length]
        stores = []
        count = 0
        for insn in md.disasm(code, start_va):
            print("  0x%x:\t%s\t%s" % (insn.address, insn.mnemonic, insn.op_str))
            if insn.mnemonic in ("str", "strb", "strh", "stur", "sturb", "stp", "stnp"):
                stores.append("%s %s" % (insn.mnemonic, insn.op_str))
            count += 1
            if insn.mnemonic == "ret" or count >= 160:
                break
        if stores:
            print("  stores in that window:")
            for line in stores:
                print("    ", line)

    for start_va, target in ctors[:2]:
        disasm(start_va, 0x240, "%s constructor at 0x%x" % (target, start_va))

    # ---- 5. the handler that reads TextPacket on the way in -----------
    report("5. ClientNetworkHandlerHandleText (reads the TextPacket fields)")
    data, mask = parse_signature(
        "? ? ? D1 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 57 D0 3B "
        "D5 F4 03 00 AA ? ? ? 91 ? ? ? F9 F3 03 02 AA ? ? ? F8 ? ? ? ? ? ? ? 12")
    hits = find_signature(BLOB, text.off, text.off + text.size, data, mask)
    print("  %d signature hit(s)" % len(hits))
    for hit in hits[:3]:
        va = text.va + (hit - text.off)
        print("  hit 0x%x" % va)
        disasm(va, 0x260, "TextPacket consumer at 0x%x" % va)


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
