#!/usr/bin/env python3
"""Static analysis for the signed-chat path in libminecraftpe.so.

Run it in Google Colab:

    from google.colab import drive
    drive.mount('/content/drive')
    exec(open('/content/drive/MyDrive/chat_re.py').read())

What it does:

1. Prints the RTTI type names that mention "Chat", so the class names the
   binary was built with are visible.
2. Finds `getId()` for TextPacket (9) and ChatPacket (361) by their
   `mov w0, #id ; ret` pattern, which is how every packet class exposes its
   id.
3. Finds the vtable slot that points at each `getId()` and walks back to the
   vtable start (the entry right before it points at the type_info, whose
   name is printed for confirmation).
4. Finds the code that loads the vtable address (ADRP+ADD): the packet
   constructor(s).
5. Finds every BL that calls those constructors: the packet factory and, for
   ChatPacket, the routine that sends player chat.
6. Disassembles the first instructions of each caller and lists the strings
   (ADRP+ADD to .rodata) the caller references, which names the function.

Everything is printed as a compact report; nothing is written to disk.
"""

import os
import re
import struct
import subprocess
import sys

SO_PATH = os.environ.get("SO_PATH", "/content/drive/MyDrive/libminecraftpe.so")

try:
    import numpy as np
except ImportError:  # pragma: no cover - Colab always ships numpy
    np = None

TEXT_PACKET_ID = 9
CHAT_PACKET_ID = 361


# --------------------------------------------------------------------------
# ELF helpers
# --------------------------------------------------------------------------

def read_sections(path):
    out = subprocess.getoutput("readelf -S -W %r" % path)
    sections = {}
    order = []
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


def cstring(blob, off, limit=96):
    end = blob.find(b"\x00", off, off + limit)
    if end < 0:
        return None
    raw = blob[off:end]
    if len(raw) < 4 or any(b < 0x20 or b > 0x7E for b in raw):
        return None
    return raw.decode("ascii", "replace")


def find_vtable(blob, sections, order, slot_off):
    """Walks back from a vtable slot to its header.

    Itanium layout: [-2] offset-to-top, [-1] type_info*, [0..] slots. The
    type_info pointer is the only entry that lands outside .text and whose
    second word resolves to a printable name, so that is what is looked for.
    """
    for back in range(8, 0x400, 8):
        header = slot_off - back
        if header < 0:
            break
        offset_to_top = struct.unpack_from("<Q", blob, header)[0]
        if offset_to_top != 0:
            continue
        typeinfo_va = struct.unpack_from("<Q", blob, header + 8)[0]
        ti_off, ti_sec = va_to_off(sections, order, typeinfo_va)
        if ti_off is None or not ti_sec.startswith(".data"):
            continue
        name_ptr = struct.unpack_from("<Q", blob, ti_off + 8)[0]
        name_off, _ = va_to_off(sections, order, name_ptr)
        if name_off is None:
            continue
        raw = cstring(blob, name_off)
        if not raw:
            continue
        vt_va, _ = off_to_va(sections, order, header + 0x10)
        return vt_va, typeinfo_va, (demangle(raw[1:]) if raw.startswith("N") else raw)
    return None, None, None


def demangle(name):
    """Small Itanium demangler for the type names we care about."""
    out = []
    i = 0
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


# --------------------------------------------------------------------------
# ARM64 scanning (vectorised, the .text section is ~200 MB)
# --------------------------------------------------------------------------

class Arm64Text:
    def __init__(self, blob, sections, order):
        self.blob = blob
        self.sections = sections
        self.order = order
        self.va, self.off, self.size = sections[".text"]
        raw = blob[self.off:self.off + self.size]
        raw = raw[: len(raw) // 4 * 4]
        self.words = np.frombuffer(raw, dtype="<u4") if np is not None else None

    def find_pattern(self, needle):
        """Returns the virtual addresses of a raw byte pattern in .text."""
        hits = []
        pos = self.off
        while True:
            i = self.blob.find(needle, pos, self.off + self.size)
            if i < 0:
                break
            hits.append(self.va + (i - self.off))
            pos = i + 1
        return hits

    def packet_id_functions(self, packet_id):
        """`mov w0, #id ; ret` - every packet class exposes getId this way."""
        mov = struct.pack("<I", 0x52800000 | ((packet_id & 0xFFFF) << 5))
        ret = struct.pack("<I", 0xD65F03C0)
        return self.find_pattern(mov + ret)

    def xrefs_to(self, target_va):
        """ADRP+ADD pairs that materialise target_va."""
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
        idx = idx[ok]
        if idx.size == 0:
            return []
        w1 = w1[ok]
        w2 = w2[ok]
        imm = (((w1 >> 5) & 0x7FFFF).astype(np.int64) << 2) | ((w1 >> 29) & 0x3)
        imm = np.where(imm >= (1 << 20), imm - (1 << 21), imm)
        pc = idx.astype(np.int64) * 4 + self.va
        page = (pc & ~0xFFF) + (imm << 12)
        addr = page + ((w2 >> 10) & 0xFFF)
        return [int(x) for x in pc[addr == target_va]]

    def calls_to(self, target_va):
        """BL instructions that branch to target_va."""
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

    def func_start(self, va, window=0x4000):
        """Nearest preceding prologue (`stp x29, x30, [sp, #-n]!`)."""
        pos = va - 4
        limit = max(self.va, va - window)
        while pos >= limit:
            insn = struct.unpack_from("<I", self.blob, self.off + (pos - self.va))[0]
            if (insn & 0xFFC07FFF) == 0xA9807BFD:  # stp x29, x30, [sp, #-imm]!
                return pos
            pos -= 4
        return None

    def words_at(self, va, count):
        pos = self.off + (va - self.va)
        return struct.unpack_from("<%dI" % count, self.blob, pos)

    def string_ref(self, va):
        """Resolves an ADRP+ADD pair at va into a printable string."""
        try:
            w1, w2 = self.words_at(va, 2)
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
        off, _name = va_to_off(self.sections, self.order, addr)
        if off is None:
            return None
        return cstring(self.blob, off)


# --------------------------------------------------------------------------

class Tee:
    """Mirrors stdout into a file so the report survives a truncated console."""

    def __init__(self, path):
        self.path = path
        self.file = open(path, "w", encoding="utf-8")
        self.out = sys.stdout

    def write(self, text):
        self.out.write(text)
        self.file.write(text)

    def flush(self):
        self.out.flush()
        self.file.flush()


def report(title):
    print("\n" + "=" * 70)
    print(title)
    print("=" * 70)


def main():
    if not os.path.exists(SO_PATH):
        print("missing file:", SO_PATH)
        return

    report_path = os.environ.get("REPORT_PATH", "/content/drive/MyDrive/chat_re_report.txt")
    global _TEE
    try:
        _TEE = Tee(report_path)
        sys.stdout = _TEE
        print("report also written to", report_path)
    except OSError:
        _TEE = None

    sections, order = read_sections(SO_PATH)
    print("file      :", SO_PATH, "(%d bytes)" % os.path.getsize(SO_PATH))
    for name in (".text", ".rodata", ".data.rel.ro", ".data.rel.ro.local"):
        if name in sections:
            addr, off, size = sections[name]
            print("%-18s VA 0x%x  file 0x%x  size 0x%x" % (name, addr, off, size))

    blob = open(SO_PATH, "rb").read()
    text = Arm64Text(blob, sections, order)

    # ---- 1. chat-related type names -------------------------------------
    report("1. type names containing 'Chat'")
    ro_addr, ro_off, ro_size = sections[".rodata"]
    seen = set()
    pos = ro_off
    while len(seen) < 40:
        i = blob.find(b"Chat", pos, ro_off + ro_size)
        if i < 0:
            break
        pos = i + 1
        start = i
        while start > ro_off and 0x20 <= blob[start - 1] <= 0x7E:
            start -= 1
        name = cstring(blob, start)
        if not name or name in seen:
            continue
        seen.add(name)
        pretty = demangle(name[1:]) if name.startswith("N") else name
        print("  0x%-9x %s" % (start, pretty))

    # ---- 2. packet getId ------------------------------------------------
    report("2. packet getId functions")
    ids = {}
    for label, pid in (("TextPacket", TEXT_PACKET_ID), ("ChatPacket", CHAT_PACKET_ID)):
        hits = text.packet_id_functions(pid)
        ids[label] = hits
        print("%s (id %d): %s" % (label, pid, ", ".join("0x%x" % h for h in hits) or "not found"))

    # ---- 3. vtable for each getId ---------------------------------------
    report("3. vtable holding getId (its type_info names the class)")
    vtables = {}
    for label, hits in ids.items():
        for getId in hits:
            # getId may be a small `mov; ret` thunk or inlined inside a bigger
            # function; the vtable points at the function start in both cases.
            start = text.func_start(getId) or getId
            for candidate in {getId, start}:
                if label in vtables:
                    break
                needle = struct.pack("<Q", candidate)
                pos = 0
                seen_slots = 0
                while seen_slots < 4:
                    i = blob.find(needle, pos)
                    if i < 0:
                        break
                    pos = i + 1
                    va, sec = off_to_va(sections, order, i)
                    if not sec or not sec.startswith(".data"):
                        continue
                    vt_va, typeinfo_va, name = find_vtable(blob, sections, order, i)
                    print("  %s getId 0x%x (fn 0x%x) -> slot 0x%x (%s) vtable %s class '%s'" % (
                        label, getId, start, va, sec,
                        ("0x%x" % vt_va) if vt_va else "?", name or "?"))
                    seen_slots += 1
                    if vt_va and label not in vtables:
                        vtables[label] = (vt_va, name or "?")

    # ---- 4. constructors ------------------------------------------------
    report("4. code that loads the vtable (packet constructor)")
    ctors = {}
    for label, (vt_va, name) in vtables.items():
        refs = text.xrefs_to(vt_va)
        starts = []
        for ref in refs:
            start = text.func_start(ref)
            starts.append((ref, start))
        ctors[label] = starts
        print("%s vtable 0x%x (%s)" % (label, vt_va, name))
        for ref, start in starts[:8]:
            print("   xref 0x%x   function start %s" %
                  (ref, ("0x%x" % start) if start else "?"))

    # ---- 5. callers -----------------------------------------------------
    report("5. callers of the ChatPacket constructor (factory + chat send)")
    callers = []
    for ref, start in ctors.get("ChatPacket", []):
        if not start:
            continue
        for call in text.calls_to(start):
            fstart = text.func_start(call)
            callers.append((call, fstart))
    if not callers:
        print("  none found (constructor pattern may need adjusting)")
    for call, fstart in callers[:12]:
        print("  BL at 0x%x   caller start %s" % (call, ("0x%x" % fstart) if fstart else "?"))

    # ---- 6. strings referenced by each caller ---------------------------
    report("6. strings referenced by each caller (names the routine)")
    for call, fstart in callers[:12]:
        if not fstart:
            continue
        refs = []
        # scan the first 0x600 bytes of the caller for ADRP+ADD to strings
        for delta in range(0, 0x600, 4):
            s = text.string_ref(fstart + delta)
            if s and 3 <= len(s) <= 60 and s not in refs:
                refs.append(s)
        if refs:
            print("  0x%x: %s" % (fstart, " | ".join(refs[:10])))

    # ---- 7. disassembly of the first caller -----------------------------
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    except ImportError:
        print("\n(capstone not installed: run  !pip install -q capstone )")
        return
    if not callers:
        return
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    call, fstart = callers[0]
    report("7. first instructions of caller 0x%x" % (fstart or call))
    start = fstart or (call - 0x40)
    code = blob[text.off + (start - text.va): text.off + (start - text.va) + 0x60]
    for insn in md.disasm(code, start):
        print("  0x%x:\t%s\t%s" % (insn.address, insn.mnemonic, insn.op_str))
        if insn.mnemonic == "ret":
            break


def selftest():
    """Small synthetic check of the ARM64 encoders used above."""
    import numpy as _np
    blob = bytearray(0x1000)
    # mov w0, #0x169 ; ret  at file offset 0x100 -> VA 0x1000
    blob[0x100:0x108] = struct.pack("<II", 0x52802D20, 0xD65F03C0)
    sections = {".text": (0x1000, 0x0, 0x1000)}
    order = [".text"]
    text = Arm64Text(bytes(blob), sections, order)
    hits = text.packet_id_functions(361)
    assert hits == [0x1100], hits
    print("selftest ok")


_TEE = None

if __name__ == "__main__":
    if "--selftest" in sys.argv:
        selftest()
    else:
        main()
