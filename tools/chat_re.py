#!/usr/bin/env python3
"""Locate the signed-chat path in libminecraftpe.so (v4).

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

VERSION = "v4"
DRIVE_ROOT = os.environ.get("DRIVE_ROOT", "/content/drive")
SO_PATH = os.environ.get("SO_PATH", "")
REPORT_PATH = os.environ.get("REPORT_PATH",
                             os.path.join(DRIVE_ROOT, "MyDrive", "chat_re_report4.txt"))
MIN_SO_BYTES = 50 * 1024 * 1024

try:
    import numpy as np
except ImportError:  # Colab always ships numpy
    np = None

TARGETS = ("ChatPacket",)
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

    # ---- 1. the class name ----------------------------------------------
    report("1. type_info name 'ChatPacket'")
    name_hits = []
    for target in TARGETS:
        for hit in in_sections(SECTIONS, ORDER, target.encode(), limit=8):
            start = string_start(hit)
            raw = cstring(BLOB, start)
            if not raw:
                continue
            pretty = demangle(raw[1:]) if raw.startswith("N") else demangle(raw)
            if not (pretty == target or pretty.endswith("::" + target)):
                continue  # a longer message that merely contains the word
            va, sec = off_to_va(SECTIONS, ORDER, start)
            print("  '%s' = %r at file 0x%x (VA 0x%x, %s)" % (target, raw, start, va, sec))
            name_hits.append((target, start, va))

    # ---- 2. type_info -> vtable -----------------------------------------
    report("2. type_info and vtable")
    vtables = []
    for target, off, name_va in name_hits:
        for ptr in pointers_to(SECTIONS, ORDER, name_va, limit=4):
            ti_off = ptr - 8
            ti_va, ti_sec = off_to_va(SECTIONS, ORDER, ti_off)
            if ti_va is None:
                continue
            print("  %s type_info 0x%x (%s)" % (target, ti_va, ti_sec))
            for vt_ptr in pointers_to(SECTIONS, ORDER, ti_va, limit=4):
                vt_va, vt_sec = off_to_va(SECTIONS, ORDER, vt_ptr + 8)
                if vt_va is None:
                    continue
                slots = [struct.unpack_from("<Q", BLOB, vt_ptr + 8 + 8 * i)[0] for i in range(3)]
                print("    vtable 0x%x (%s) first slots %s" %
                      (vt_va, vt_sec, " ".join("0x%x" % s for s in slots)))
                vtables.append(vt_va)

    # ---- 3. constructors ------------------------------------------------
    report("3. code that loads the vtable (ChatPacket constructor)")
    ctors = []
    for vt_va in vtables:
        refs = text.xrefs_to(vt_va)
        print("  vtable 0x%x: %d adrp/add reference(s)" % (vt_va, len(refs)))
        for ref in refs:
            start = text.func_start(ref)
            print("    xref 0x%x -> function start %s" % (ref, ("0x%x" % start) if start else "?"))
            if start and start not in ctors:
                ctors.append(start)
        if not refs:
            # Some constructors load the vtable from a literal pool instead.
            for lit in text.literal_refs(vt_va):
                start = text.func_start(lit)
                print("    literal 0x%x -> function start %s" %
                      (lit, ("0x%x" % start) if start else "?"))
                if start and start not in ctors:
                    ctors.append(start)

    # ---- 4. callers -----------------------------------------------------
    report("4. callers of the constructor (factory + chat send)")
    callers = []
    for ctor in ctors:
        hits = text.calls_to(ctor)
        print("  ctor 0x%x: %d call site(s)" % (ctor, len(hits)))
        for call in hits[:10]:
            start = text.func_start(call)
            print("    BL 0x%x -> caller start %s" % (call, ("0x%x" % start) if start else "?"))
            if start and start not in callers:
                callers.append(start)
    if not callers:
        print("  none (the constructor may store the vtable through a helper)")
        report("4b. fallback: callers of ChatPacket::getId")
        for getId in text.packet_id_functions(361):
            print("  getId 0x%x" % getId)
            for call in text.calls_to(getId)[:10]:
                start = text.func_start(call)
                print("    BL 0x%x -> caller %s" % (call, ("0x%x" % start) if start else "?"))
                if start and start not in callers:
                    callers.append(start)

    # ---- 5. strings referenced by each caller ---------------------------
    report("5. strings each caller references (names the routine)")
    for start in callers[:12]:
        refs = []
        for delta in range(0, 0x1200, 4):
            s = text.string_ref(start + delta)
            if s and 4 <= len(s) <= 80 and s not in refs:
                refs.append(s)
        print("  0x%x: %s" % (start, " | ".join(refs[:12]) if refs else "-"))

    # ---- 6. chat-service strings for orientation ------------------------
    report("6. managed-chat related strings in the binary")
    for needle in (b"ManagedChat", b"Chat Service", b"SignChat", b"Managed Chat"):
        hits = in_sections(SECTIONS, ORDER, needle, limit=6)
        for off in hits:
            s = cstring(BLOB, off)
            if s:
                print("  0x%-9x %s" % (off, s))

    # ---- 7. disassembly of the most chat-looking caller -----------------
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    except ImportError:
        print("\n(install capstone to see disassembly: !pip install -q capstone)")
        return
    if not callers:
        return
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    for start in callers[:3]:
        report("7. first instructions at 0x%x" % start)
        code = BLOB[text.off + (start - text.va): text.off + (start - text.va) + 0x80]
        for insn in md.disasm(code, start):
            print("  0x%x:\t%s\t%s" % (insn.address, insn.mnemonic, insn.op_str))
            if insn.mnemonic == "ret":
                break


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
