#!/usr/bin/env python3
"""
Helpers for finding SMO 1.4.1 addresses (its main is stripped) by matching against 1.0.0 / 1.3.0.

  nsotool.py layout   <nso>                    segments
  nsotool.py sym      <nso> <name-substring>   defined dynsyms matching (1.0.0 has them all)
  nsotool.py str      <nso> <text>             where a NUL-terminated string lives, and every code ref to it
  nsotool.py dis      <nso> <addr> [bytes]     annotated disassembly (bl targets named, string refs shown)
  nsotool.py calls    <nso> <addr>             the bl targets of the function at addr
  nsotool.py callers  <nso> <addr>             functions that bl to addr

Addresses are offsets from the module base. Outputs are game-derived: keep them out of git (re-work/).
"""
import bisect
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "..", "SMO-Switch2"))
from make_hook_main import dynamic_tags, image, load_nso  # noqa: E402

CACHE = os.path.join(HERE, "..", "..", "..", "re-work", "cache")


class Module:
    def __init__(self, path):
        self.path = os.path.abspath(path)
        data = open(path, "rb").read()
        self.segs = load_nso(data)
        self.img = bytes(image(self.segs))
        (self.text_start, text), (self.ro_start, ro), (self.data_start, dat) = self.segs
        self.text_end = self.text_start + len(text)
        self.ro_end = self.ro_start + len(ro)
        self.syms = self._syms()
        self.func_starts = sorted({a for a, _ in self.syms.items() if self.text_start <= a < self.text_end})
        self._words = None

    def _syms(self):
        """{address: name} of defined dynsyms (functions and objects)."""
        out = {}
        try:
            tags = dynamic_tags(bytearray(self.img))
        except AssertionError:
            return out
        symtab, strtab = tags[6], tags[5]
        count = struct.unpack_from("<I", self.img, tags[4] + 4)[0] if 4 in tags else (strtab - symtab) // 24
        for k in range(count):
            st_name, _info, _other, shndx, value = struct.unpack_from("<IBBHQ", self.img, symtab + k * 24)
            if shndx and value:
                name = self.img[strtab + st_name:self.img.index(b"\0", strtab + st_name)].decode()
                out.setdefault(value, name)
        return out

    def relocs(self):
        """{slot: target} for R_AARCH64_RELATIVE: the image's pointers, which only exist after the loader runs."""
        if getattr(self, "_relocs", None) is None:
            tags = dynamic_tags(bytearray(self.img))
            self._relocs = {}
            rela, size = tags.get(7, 0), tags.get(8, 0)
            self._symslots = set()  # slots bound to an imported symbol (e.g. __cxa_pure_virtual in a vtable)
            for o in range(0, size, 24):
                off, info, addend = struct.unpack_from("<QQq", self.img, rela + o)
                if info & 0xFFFFFFFF == 1027:
                    self._relocs[off] = addend
                elif info & 0xFFFFFFFF in (257, 1025):  # ABS64, GLOB_DAT
                    self._symslots.add(off)
            # SDK 20 builds (SMO 1.4.1) pack their relative relocations as RELR (DT_RELR 36, DT_RELRSZ 35): an even
            # entry is a slot address, an odd entry a bitmap of the 63 slots after the current one; the target is
            # the value already stored in the slot.
            relr, relrsz = tags.get(36, 0), tags.get(35, 0)
            where = 0
            for o in range(0, relrsz, 8):
                entry = struct.unpack_from("<Q", self.img, relr + o)[0]
                if entry & 1 == 0:
                    self._relocs[entry] = struct.unpack_from("<Q", self.img, entry)[0]
                    where = entry + 8
                else:
                    bits = entry >> 1
                    for i in range(63):
                        if bits & (1 << i):
                            slot = where + i * 8
                            self._relocs[slot] = struct.unpack_from("<Q", self.img, slot)[0]
                    where += 63 * 8
        return self._relocs

    def vtables(self, type_name):
        """Vtables of a class from its RTTI name (e.g. "16HakoniwaSequence"): [(vtable address, offset-to-top,
        [function addresses])]. typeinfo+8 points at the name; vtable[-1] points at the typeinfo."""
        r = self.relocs()
        by_target = {}
        for slot, target in r.items():
            by_target.setdefault(target, []).append(slot)
        # every occurrence a typeinfo points at (the name need not follow a NUL: rodata packs data before it)
        names, name = [], self.img.find(type_name.encode() + b"\0", self.ro_start)
        while name > 0:
            if name in by_target:
                names.append(name)
            name = self.img.find(type_name.encode() + b"\0", name + 1)
        # a whole string (after a NUL) wins; otherwise the name may be packed after other data, but then it must
        # not be the tail of a longer mangled name (those continue with a letter or digit before it)
        whole = [n for n in names if self.img[n - 1] == 0]
        names = whole or [n for n in names if not chr(self.img[n - 1]).isalnum() and self.img[n - 1] != ord("_")]
        out = []
        for ti_name_slot in [s for n in names for s in by_target[n]]:
            typeinfo = ti_name_slot - 8
            for ti_slot in by_target.get(typeinfo, []):
                vt = ti_slot + 8
                top = struct.unpack_from("<q", self.img, ti_slot - 8)[0]
                funcs = []
                a = vt
                while (a in r and self.text_start <= r[a] < self.text_end) or a in self._symslots:
                    funcs.append(r.get(a, 0))  # 0: an imported function (pure virtual)
                    a += 8
                out.append((vt, top, funcs))
        return out

    def u32(self, a):
        return struct.unpack_from("<I", self.img, a)[0]

    def cstr(self, a, limit=120):
        if not (self.ro_start <= a < self.ro_end or self.data_start <= a < len(self.img)):
            return None
        end = self.img.find(b"\0", a, a + limit)
        if end <= a:
            return None
        s = self.img[a:end]
        if all(32 <= c < 127 for c in s):
            return s.decode()
        return None

    def name(self, a):
        return self.syms.get(a)

    def words(self):
        if self._words is None:
            self._words = struct.unpack_from(f"<{(self.text_end - self.text_start) // 4}I", self.img, self.text_start)
        return self._words

    # --- tiny AArch64 decoding (only what matching needs) ---
    @staticmethod
    def bl_target(insn, pc):
        if insn & 0xFC000000 in (0x94000000, 0x14000000):  # bl / b
            imm = insn & 0x3FFFFFF
            if imm & 0x2000000:
                imm -= 0x4000000
            return pc + imm * 4
        return None

    @staticmethod
    def adrp_page(insn, pc):
        if insn & 0x9F000000 != 0x90000000:
            return None
        immlo = (insn >> 29) & 3
        immhi = (insn >> 5) & 0x7FFFF
        imm = (immhi << 2) | immlo
        if imm & 0x100000:
            imm -= 0x200000
        return (pc & ~0xFFF) + (imm << 12)

    def refs(self):
        """Yields (pc, target) for adrp+add / adrp+ldr pairs (same register, next few instructions)."""
        w = self.words()
        base = self.text_start
        for i, insn in enumerate(w):
            pc = base + i * 4
            page = self.adrp_page(insn, pc)
            if page is None:
                continue
            rd = insn & 0x1F
            for j in range(1, 4):
                if i + j >= len(w):
                    break
                nxt = w[i + j]
                if nxt & 0xFFC00000 == 0x91000000 and (nxt >> 5) & 0x1F == rd:  # add xd, xn, #imm
                    yield pc, page + ((nxt >> 10) & 0xFFF)
                    break
                if nxt & 0xFFC00000 == 0xF9400000 and (nxt >> 5) & 0x1F == rd:  # ldr xt, [xn, #imm*8]
                    yield pc, page + ((nxt >> 10) & 0xFFF) * 8
                    break

    def function_start(self, a):
        """Nearest known symbol at or below a; else scan back for a prologue (pacibsp / stp x29,x30 / sub sp)."""
        i = bisect.bisect_right(self.func_starts, a) - 1
        if i >= 0 and self.func_starts[i] <= a and (a - self.func_starts[i]) < 0x4000:
            return self.func_starts[i]
        w = self.words()
        k = (a - self.text_start) // 4
        while k > 0:
            insn = w[k]
            prev = w[k - 1]
            is_ret_or_b = prev in (0xD65F03C0, 0xD65F0BFF) or prev & 0xFC000000 == 0x14000000 or prev == 0xD503201F
            if insn == 0xD503237F and is_ret_or_b:  # pacibsp after a ret/b/nop
                return self.text_start + k * 4
            if (insn & 0xFFC003E0 == 0xA98003E0 or insn & 0xFF0003FF == 0xD10003FF) and is_ret_or_b:
                return self.text_start + k * 4
            k -= 1
        return self.text_start

    def function_end(self, start):
        i = bisect.bisect_right(self.func_starts, start)
        nxt = self.func_starts[i] if i < len(self.func_starts) else None
        w = self.words()
        k = (start - self.text_start) // 4 + 1
        while k < len(w):
            a = self.text_start + k * 4
            if nxt is not None and a >= nxt:
                return a
            if w[k] == 0xD503237F and w[k - 1] in (0xD65F03C0, 0xD65F0BFF):  # next pacibsp after a ret
                return a
            k += 1
        return self.text_end

    def calls(self, start):
        end = self.function_end(start)
        w = self.words()
        out = []
        for a in range(start, end, 4):
            t = self.bl_target(w[(a - self.text_start) // 4], a)
            if t is not None and w[(a - self.text_start) // 4] & 0xFC000000 == 0x94000000:
                out.append((a, t))
        return out

    def flat_elf(self):
        os.makedirs(CACHE, exist_ok=True)
        stem = os.path.join(CACHE, f"{os.path.basename(os.path.dirname(self.path))}-{os.path.basename(self.path)}")
        stem = stem.replace(" ", "_")
        elf = stem + ".elf"
        if not os.path.exists(elf):
            open(stem + ".bin", "wb").write(self.img)
            subprocess.run(["llvm-objcopy", "-I", "binary", "-O", "elf64-littleaarch64", stem + ".bin", elf], check=True)
        return elf

    def dis(self, start, length):
        out = subprocess.run(
            ["llvm-objdump", "-D", "--no-show-raw-insn", f"--start-address={start}", f"--stop-address={start + length}",
             self.flat_elf()], capture_output=True, text=True, check=True).stdout
        refs = {pc: t for pc, t in self.refs_in(start, start + length)}
        lines = []
        for line in out.splitlines():
            parts = line.strip().split(":", 1)
            try:
                pc = int(parts[0], 16)
            except ValueError:
                continue
            text = parts[1].strip() if len(parts) > 1 else ""
            note = ""
            insn = self.u32(pc)
            t = self.bl_target(insn, pc)
            if t is not None:
                note = f"-> {t:#x} {self.name(t) or ''}"
            elif pc in refs:
                tgt = refs[pc]
                s = self.cstr(tgt)
                note = f"&{tgt:#x} " + (repr(s) if s else (self.name(tgt) or ""))
            lines.append(f"{pc:#09x}  {text:<44} {note}")
        return "\n".join(lines)

    def refs_in(self, start, end):
        w = self.words()
        sub = Module.__new__(Module)
        sub.__dict__.update(self.__dict__)
        lo, hi = (start - self.text_start) // 4, (end - self.text_start) // 4 + 4
        sub._words = w[lo:hi]
        sub.text_start = start
        return list(sub.refs())


def main():
    cmd, path = sys.argv[1], sys.argv[2]
    m = Module(path)
    if cmd == "layout":
        print(f"text {m.text_start:#x}-{m.text_end:#x} rodata {m.ro_start:#x}-{m.ro_end:#x} data {m.data_start:#x}"
              f" image {len(m.img):#x}, {len(m.syms)} dynsyms")
    elif cmd == "sym":
        for a, n in sorted(m.syms.items()):
            if sys.argv[3] in n:
                print(f"{a:#09x} {n}")
    elif cmd == "str":
        needle = sys.argv[3].encode() + b"\0"
        hits = []
        start = m.ro_start
        while True:
            i = m.img.find(needle, start, m.ro_end)
            if i < 0:
                break
            if m.img[i - 1] == 0:  # whole string, not a suffix
                hits.append(i)
            start = i + 1
        hitset = set(hits)
        for h in hits:
            print(f"string {h:#x}")
        for pc, t in m.refs():
            if t in hitset:
                f = m.function_start(pc)
                print(f"  ref at {pc:#09x} in {f:#09x} {m.name(f) or ''}")
    elif cmd == "dis":
        a = int(sys.argv[3], 16)
        n = int(sys.argv[4], 16) if len(sys.argv) > 4 else m.function_end(a) - a
        print(m.dis(a, n))
    elif cmd == "vtable":
        for vt, top, funcs in m.vtables(sys.argv[3]):
            print(f"vtable {vt:#x} offset-to-top {top}")
            for i, f in enumerate(funcs):
                print(f"  [{i:3}] {f:#09x} {m.name(f) or ''}")
    elif cmd == "calls":
        a = int(sys.argv[3], 16)
        for pc, t in m.calls(a):
            print(f"{pc:#09x} bl {t:#09x} {m.name(t) or ''}")
    elif cmd == "callers":
        a = int(sys.argv[3], 16)
        w = m.words()
        for i, insn in enumerate(w):
            pc = m.text_start + i * 4
            if insn & 0xFC000000 == 0x94000000 and m.bl_target(insn, pc) == a:
                f = m.function_start(pc)
                print(f"{pc:#09x} in {f:#09x} {m.name(f) or ''}")


if __name__ == "__main__":
    main()
