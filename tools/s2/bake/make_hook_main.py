#!/usr/bin/env python3
"""
Load-time hooks for LibHakkun mods on Switch 2 (S2): bake every hook a Hakkun subsdk registers into the SMO 1.0.0
downgrade main, so the mod's hooks run on Switch 2 WITHOUT any runtime .text patch (nothing can patch code at runtime
there: no MapProcessMemory, execute-only .text).

How it fits together (Hakkun side: sys/hakkun/include/hk/hook/Switch2.h):
  - On Switch 2, Hakkun's installAtSym<"name">() registers { FNV-1a hash of the name, hook, orig slot } in a table the
    subsdk EXPORTS as `glslcGetVersion`, and leaves an "HKS2SYM:<name>" tag in the subsdk's rodata.
  - main imports glslcGetVersion weakly and nothing else defines it, so rtld writes the table's address into main's
    GOT entry for it (main's own .data, always mapped). nn::gfx's GlslcDll only uses the shader compiler when all
    eight glslc* imports resolve, so the game never mistakes it for a function.
  - This tool reads the tags from the built subsdk and, for each hooked function main defines (found by name in main's
    dynsym), replaces its first instruction with `B stub`. The stubs and one shared dispatcher live in the padding
    between main's .text and .rodata:
        stub:  movz/movk w17, #hash ; adr x16, orig ; b dispatch ; orig: <first instruction, relocated> ; b fn+4
        dispatch: x9 = table (GOT); find the entry whose hash is w17; store x16 (the orig path) through its origSlot;
                  br to its hook. No table / no entry: br x16 (the function runs as if unhooked).
    It only clobbers x9-x11, x16, x17 at function entry (caller-saved), never reads data from code pages (constants
    are built with movz/movk), and the hook returns straight to the function's caller (LR is untouched).
  - Hooks on functions outside main (the SDK: nn::hid, nn::socket, nvnBootstrapLoader, ...) are listed and skipped:
    a later stage.

The NSO is rebuilt uncompressed with fresh segment hashes and the same build ID, exactly like make_memfix_main.py
(the memory patch is applied too, so this main is a drop-in for the downgrade's). Output is a full exefs.nsp with the
subsdk inside it (a loose subsdk in another Moader mod is never loaded, and the loader stops at the first missing
subsdk slot, so the subsdk must be subsdk1).

History: S1 hooked GameSystem::init alone (0x535850 in 1.0.0; the first tries used 0x4e1720, 1.3.0's address from
BTT's sym db, which in 1.0.0 is inside a minigame ranking function - nothing fired) and proved the GOT rendezvous on
hardware. A slot in a grown .bss was tried first and abandoned.

Usage: make_hook_main.py <1.0.0 dump folder> <1.3.0 exefs folder> <out exefs.nsp> <subsdk1 path>
       make_hook_main.py <1.4.1 exefs folder> <1.4.1 exefs folder> <out exefs.nsp> <subsdk1 path>
         (1.4.1 is detected by main's build id: its own main.npdm, no memory patch)
       make_hook_main.py --ips <dump> <exefs folder> <out patch dir> <subsdk1 path>
         (release form for kaiHEN: <build id>.ips per patched module instead of an exefs.nsp; no game code inside)
"""
import hashlib
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_memfix_main import PATCHES, lz4_block  # noqa: E402
from make_downgrade_mod import BUILD_ID_100, EXEFS_FILES, write_pfs0  # noqa: E402

RENDEZVOUS_SYMBOL = "glslcGetVersion"  # weak import nobody defines; Hakkun's table is exported under this name
SDK_LINK_SYMBOL = "nnMain"  # main defines it and sdk imports it (GLOB_DAT): sdk finds main, so main's table, through it
TAG = b"HKS2SYM:"
CALLSITE_TAG = b"HKS2BL:"  # call-site hooks: one instruction inside a function becomes `bl <hook>` (see build_callsite)
STUB_SIZE = 32  # 8 instructions: 4 to reach the dispatcher, up to 4 for the relocated first instruction
BRK = 0xD4200000


def fnv1a32(name):
    h = 0x811C9DC5
    for b in name.encode():
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


# --- NSO / ELF dynamic helpers ------------------------------------------------------------------------------------
def load_nso(data):
    flags = struct.unpack_from("<I", data, 0xC)[0]
    segs = []
    for s in range(3):
        foff, moff, size = struct.unpack_from("<III", data, 0x10 + s * 0x10)
        csize = struct.unpack_from("<I", data, 0x60 + s * 4)[0]
        raw = data[foff:foff + csize]
        segs.append([moff, bytearray(lz4_block(raw, size) if flags & (1 << s) else raw[:size])])
    return segs


def image(segs):
    img = bytearray(max(m + len(b) for m, b in segs))
    for m, b in segs:
        img[m:m + len(b)] = b
    return img


def dynamic_tags(img):
    mod0 = struct.unpack_from("<I", img, 4)[0]
    assert img[mod0:mod0 + 4] == b"MOD0", "no MOD0"
    at = mod0 + struct.unpack_from("<i", img, mod0 + 4)[0]
    tags = {}
    while True:
        tag, val = struct.unpack_from("<qQ", img, at)
        at += 16
        if tag == 0:
            break
        tags.setdefault(tag, val)
    return tags


def dynsyms(img):
    """[(name, defined, value)] from the module's dynsym (count from DT_HASH; without one - SMO 1.4.1's sdk has only
    DT_GNU_HASH - from the table's extent: dynsym ends where dynstr starts)."""
    tags = dynamic_tags(img)
    symtab, strtab = tags[6], tags[5]
    if 4 in tags:
        count = struct.unpack_from("<I", img, tags[4] + 4)[0]
    else:
        assert strtab > symtab, "no DT_HASH and dynstr is not after dynsym: cannot count symbols"
        count = (strtab - symtab) // 24
    out = []
    for k in range(count):
        st_name, _info, _other, shndx, value = struct.unpack_from("<IBBHQ", img, symtab + k * 24)
        name = img[strtab + st_name:img.index(b"\0", strtab + st_name)].decode()
        out.append((name, shndx != 0, value))
    return out


def got_entry(img, name):
    """The address of the module's GOT entry (R_AARCH64_GLOB_DAT) for the imported symbol `name`."""
    tags = dynamic_tags(img)
    syms = dynsyms(img)
    index = next((k for k, (n, defined, _) in enumerate(syms) if n == name and not defined), None)
    assert index is not None, f"main does not import {name}"
    for table, size in ((tags[7], tags[8]), (tags.get(23, 0), tags.get(2, 0))):  # DT_RELA, DT_JMPREL
        for o in range(0, size, 24):
            off, info, _add = struct.unpack_from("<QQq", img, table + o)
            if info >> 32 == index and info & 0xFFFFFFFF == 1025:  # R_AARCH64_GLOB_DAT
                return off
    raise AssertionError(f"no GLOB_DAT relocation for {name}")


def plt_stub(img, text_moff, text, name):
    """main's PLT stub for an import it calls lazily (R_AARCH64_JUMP_SLOT): adrp x16, GOT; ldr x17, [x16, #off]; ...
    None when the module does not import name that way."""
    tags = dynamic_tags(img)
    syms = dynsyms(img)
    index = next((k for k, (n, d_, _) in enumerate(syms) if n == name and not d_), None)
    if index is None or 23 not in tags:
        return None
    got = None
    for o in range(0, tags[2], 24):
        off, info, _add = struct.unpack_from("<QQq", img, tags[23] + o)
        if info >> 32 == index and info & 0xFFFFFFFF == 1026:  # R_AARCH64_JUMP_SLOT
            got = off
    if got is None:
        return None
    words = struct.unpack_from("<%dI" % (len(text) // 4), text)
    for i in range(len(words) - 1):
        w, v = words[i], words[i + 1]
        if w & 0x9F00001F != 0x90000010 or v & 0xFFC003FF != 0xF9400211:  # adrp x16 / ldr x17, [x16, #imm]
            continue
        pc = text_moff + i * 4
        page = (pc & ~0xFFF) + (signed(((w >> 5) & 0x7FFFF) << 2 | (w >> 29) & 3, 21) << 12)
        if page + ((v >> 10) & 0xFFF) * 8 == got:
            return pc
    return None


def subsdk_hooks(path, tag=TAG):
    """The function names a Hakkun subsdk registers hooks for (its HKS2SYM: tags), in order, without repeats.
    tag=CALLSITE_TAG: the call-site names instead (HKS2BL:)."""
    img = image(load_nso(open(path, "rb").read()))
    names, at = [], img.find(tag)
    while at != -1:
        end = img.index(b"\0", at)
        name = img[at + len(tag):end].decode()
        if name and name not in names:
            names.append(name)
        at = img.find(tag, end)
    return names


# --- minimal AArch64 encoders ---------------------------------------------------------------------------------------
def signed(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def enc_b(frm, to, link=False):
    off = (to - frm) >> 2
    assert -(1 << 25) <= off < (1 << 25), "branch out of range"
    return (0x94000000 if link else 0x14000000) | (off & 0x03FFFFFF)


def enc_adrp(rd, frm, to):
    pd = (to >> 12) - (frm >> 12)
    assert -(1 << 20) <= pd < (1 << 20)
    return 0x90000000 | ((pd & 3) << 29) | (((pd >> 2) & 0x7FFFF) << 5) | rd


def enc_adr(rd, frm, to):
    off = to - frm
    assert -(1 << 20) <= off < (1 << 20)
    return 0x10000000 | ((off & 3) << 29) | (((off >> 2) & 0x7FFFF) << 5) | rd


def enc_add_imm(rd, rn, imm):
    assert 0 <= imm < 0x1000
    return 0x91000000 | (imm << 10) | (rn << 5) | rd


def enc_sub_imm(rd, rn, imm):
    return 0xD1000000 | (imm << 10) | (rn << 5) | rd


def enc_ldr_x(rt, rn, off):
    return 0xF9400000 | ((off // 8) << 10) | (rn << 5) | rt


def enc_ldr_x_post(rt, rn, imm):
    return 0xF8400400 | ((imm & 0x1FF) << 12) | (rn << 5) | rt


def enc_ldr_w(rt, rn, off):
    return 0xB9400000 | ((off // 4) << 10) | (rn << 5) | rt


def enc_str_x(rt, rn, off):
    return 0xF9000000 | ((off // 8) << 10) | (rn << 5) | rt


def enc_cmp_w(rn, rm):
    return 0x6B00001F | (rm << 16) | (rn << 5)


def enc_cbz_x(rt, frm, to):
    return 0xB4000000 | ((((to - frm) >> 2) & 0x7FFFF) << 5) | rt


def enc_beq(frm, to):
    return 0x54000000 | ((((to - frm) >> 2) & 0x7FFFF) << 5)


def enc_br(rn):
    return 0xD61F0000 | (rn << 5)


def enc_movz_w(rd, imm16):
    return 0x52800000 | (imm16 << 5) | rd


def enc_movk_w16(rd, imm16):
    return 0x72A00000 | (imm16 << 5) | rd


def enc_movz_x(rd, imm16, shift=0):
    return 0xD2800000 | ((shift // 16) << 21) | (imm16 << 5) | rd


def enc_movk_x(rd, imm16, shift):
    return 0xF2800000 | ((shift // 16) << 21) | (imm16 << 5) | rd


def enc_add_reg_x(rd, rn, rm):
    return 0x8B000000 | (rm << 16) | (rn << 5) | rd


def relocate(instr, old_pc, new_pc, back):
    """The instruction at old_pc, re-encoded to run at new_pc, then continuing at `back` (old_pc + 4)."""
    pc = lambda i: new_pc + 4 * i  # noqa: E731
    if instr & 0x9F000000 == 0x90000000:  # adrp
        imm = signed(((instr >> 5) & 0x7FFFF) << 2 | (instr >> 29) & 3, 21)
        return [enc_adrp(instr & 31, pc(0), (old_pc & ~0xFFF) + (imm << 12)), enc_b(pc(1), back)]
    if instr & 0x9F000000 == 0x10000000:  # adr -> adrp + add
        rd = instr & 31
        target = old_pc + signed(((instr >> 5) & 0x7FFFF) << 2 | (instr >> 29) & 3, 21)
        return [enc_adrp(rd, pc(0), target), enc_add_imm(rd, rd, target & 0xFFF), enc_b(pc(2), back)]
    if instr & 0x7C000000 == 0x14000000:  # b / bl
        target = old_pc + (signed(instr & 0x3FFFFFF, 26) << 2)
        link = bool(instr & 0x80000000)
        return [enc_b(pc(0), target, link)] + ([enc_b(pc(1), back)] if link else [])
    cond19 = instr & 0xFF000010 == 0x54000000 or instr & 0x7E000000 == 0x34000000  # b.cond, cbz/cbnz
    if cond19 or instr & 0x7E000000 == 0x36000000:  # ... tbz/tbnz
        bits, mask = (19, 0x7FFFF) if cond19 else (14, 0x3FFF)
        target = old_pc + (signed((instr >> 5) & mask, bits) << 2)
        taken = (instr & ~(mask << 5)) | (2 << 5)  # same test, jumping 2 instructions on: to the far branch
        return [taken, enc_b(pc(1), back), enc_b(pc(2), target)]
    if instr & 0x3B000000 == 0x18000000:  # ldr (literal)
        raise ValueError("starts with a literal load")
    return [instr, enc_b(pc(1), back)]


def build_dispatcher(at, table_ref):
    """The shared dispatcher (see the module doc). Returns its words.

    table_ref: ("got", addr) - main: the table's address is in main's own GOT entry at addr (glslcGetVersion).
               ("via", addr, delta) - another module (sdk): addr is its GOT entry for a symbol main defines (nnMain);
               main's table entry is that symbol's address + delta."""
    pc = lambda i: at + 4 * i  # noqa: E731
    w = []
    if table_ref[0] == "got":
        got = table_ref[1]
        w += [enc_adrp(9, pc(0), got), enc_ldr_x(9, 9, got & 0xFFF)]          # x9 = the table (null: no mod)
    else:
        got, delta = table_ref[1], table_ref[2]
        assert 0 <= delta < 1 << 32
        w += [enc_adrp(9, pc(0), got), enc_ldr_x(9, 9, got & 0xFFF),            # x9 = &main's symbol
              None,                                                             # cbz x9, fallback (below)
              enc_movz_x(10, delta & 0xFFFF), enc_movk_x(10, delta >> 16, 16),  # x10 = delta
              enc_add_reg_x(9, 9, 10),                                          # x9 = &main's table entry
              enc_ldr_x(9, 9, 0)]                                               # x9 = the table
    base = len(w)
    L_CBZ, L_COUNT, L_LOOP = base, base + 1, base + 2
    L_FOUND, L_SKIP, L_FALLBACK = base + 9, base + 12, base + 14
    w += [
        enc_cbz_x(9, pc(L_CBZ), pc(L_FALLBACK)),
        enc_ldr_x_post(10, 9, 8),                 # x10 = count, x9 = entries
        enc_cbz_x(10, pc(L_LOOP), pc(L_FALLBACK)),  # loop: none left
        enc_ldr_w(11, 9, 0),                      # w11 = entry hash
        enc_cmp_w(11, 17),
        enc_beq(pc(L_LOOP + 3), pc(L_FOUND)),
        enc_add_imm(9, 9, 24),                    # next entry
        enc_sub_imm(10, 10, 1),
        enc_b(pc(L_LOOP + 6), pc(L_LOOP)),
        enc_ldr_x(11, 9, 16),                     # found: x11 = origSlot
        enc_cbz_x(11, pc(L_FOUND + 1), pc(L_SKIP)),
        enc_str_x(16, 11, 0),                     # *origSlot = this function's orig path
        enc_ldr_x(9, 9, 8),                       # x9 = hook
        enc_br(9),
        enc_br(16),                               # fallback: run the function unhooked
    ]
    if table_ref[0] == "via":
        w[2] = enc_cbz_x(9, pc(2), pc(L_FALLBACK))
    assert all(x is not None for x in w)
    return w


def build_stub(at, site, hash_, dispatch, first_instr):
    words = [
        enc_movz_w(17, hash_ & 0xFFFF),
        enc_movk_w16(17, hash_ >> 16),
        enc_adr(16, at + 8, at + 16),
        enc_b(at + 12, dispatch),
    ]
    words += relocate(first_instr, site, at + 16, site + 4)
    assert len(words) <= STUB_SIZE // 4
    return words + [BRK] * (STUB_SIZE // 4 - len(words))


def build_callsite(at, site, hash_, dispatch, instr):
    """Stub for a call-site hook: the instruction at `site` becomes `bl <this stub>`, so the hook (found by the
    dispatcher, origSlot null) runs as a call and returns to site + 4. Without the mod the stub does what the
    instruction did: a `bl X` continues as `b X` (X returns to site + 4); any other instruction runs here, then
    `ret`. Like the S1 patch it replaces, x30 is clobbered at the site, and the dispatcher also clobbers x9-x11,
    x16, x17: only fine where those are dead, which a call site guarantees."""
    words = [
        enc_movz_w(17, hash_ & 0xFFFF),
        enc_movk_w16(17, hash_ >> 16),
        enc_adr(16, at + 8, at + 16),
        enc_b(at + 12, dispatch),
    ]
    if instr & 0xFC000000 == 0x94000000:  # bl X -> b X
        words.append(enc_b(at + 16, site + (signed(instr & 0x3FFFFFF, 26) << 2)))
    else:
        pc_relative = (instr & 0x1F000000 == 0x10000000 or instr & 0x7C000000 == 0x14000000
                       or instr & 0xFF000010 == 0x54000000 or instr & 0x7E000000 in (0x34000000, 0x36000000)
                       or instr & 0x3B000000 == 0x18000000)
        if pc_relative:
            raise ValueError(f"call site holds a pc-relative instruction {instr:#010x}")
        words += [instr, 0xD65F03C0]  # the instruction, then ret
    return words + [BRK] * (STUB_SIZE // 4 - len(words))


# nninitStartup in 1.0.0 main: `mov w0, #0xC8000000 ; bl nn::os::SetMemoryHeapSize`, then 36 MiB for malloc and
# 96 MiB for nn::oe::EnableGamePlayRecording. Stock leaves under ~2 MiB of the application pool spare, so an added
# subsdk (BTT 1.75 MiB, lunakit 8 MiB) makes SetMemoryHeapSize fail before nnMain (dies before RomFS mounts).
# SMO 1.4.1 (Switch 2 native, stripped): main's build id. Hooks there are by name only (nnMain, nninitStartup and the
# SDK's exports); the heap patch below is 1.0.0's and is not applied.
BUILD_ID_141 = bytes.fromhex("dfc5bb2d13bddab19e37f703dc40dff8")

HEAP_SITE = 0x536F44
STOCK_HEAP = 0xC8000000
STOCK_HEAP_MOVZ = 0x52B90000
DEFAULT_HEAP = 0xC7000000  # stock - 16 MiB


def sym_db_addresses(dirs, version="141"):
    """{name: address} from Hakkun sym files: `name = 0x...` lines in an @smo block listing `version`. SMO 1.4.1's main
    is stripped, so hooks on its functions need these (set S2_SYMS to the mod's syms/ folder(s), ':'-separated)."""
    import re
    out = {}
    for d in dirs:
        for root, _, files in os.walk(d):
            for f in files:
                if not f.endswith(".sym"):
                    continue
                active = False
                for line in open(os.path.join(root, f), encoding="utf-8", errors="replace"):
                    line = line.split("//")[0].strip()
                    if line.startswith("@"):
                        m = re.match(r"@smo:([\d,]+)", line)
                        active = bool(m) and version in m.group(1).split(",")
                    elif active and "=" in line:
                        name, value = (x.strip() for x in line.split("=", 1))
                        if re.fullmatch(r"0x[0-9a-fA-F]+", value):
                            out[name] = int(value, 16)
    return out


def padding_gaps(text, text_moff, min_words=5):
    """[[address, words]] of zero padding inside .text that no code reaches: runs of zero words (udf #0) right after a
    return / unconditional branch / brk. Stubs that no longer fit between .text and .rodata go here (SMO 1.4.1's main
    has 800 bytes there, and ~1500 such runs of 6+ words between functions)."""
    words = struct.unpack_from(f"<{len(text) // 4}I", text)
    ends = lambda x: (x in (0xD65F03C0, 0xD65F0FFF, BRK) or x & 0xFC000000 == 0x14000000  # noqa: E731
                      or x & 0xFFFFFC1F == 0xD61F0000)
    gaps, k = [], 1
    while k < len(words):
        if words[k] == 0 and ends(words[k - 1]):
            j = k
            while j < len(words) and words[j] == 0:
                j += 1
            if j - k >= min_words:
                gaps.append([text_moff + 4 * k, j - k])
            k = j
        else:
            k += 1
    return gaps


def patch_module(path, hook_names, table_ref_for, memfix=False, build_id=None, hook_plts=False, heap=None,
                 extra_defined=None, callsites=None):
    """Patch every hook in hook_names that this module defines. table_ref_for(img) -> the dispatcher's table_ref.
    extra_defined: {name: address} for functions the module does not export (stripped 1.4.1 main, from the sym db).
    callsites: {name: instruction address} for call-site hooks (HKS2BL: tags; see build_callsite).
    Returns (nso bytes, report, dispatch address, (bytes used, bytes available))."""
    d = open(path, "rb").read()
    assert d[:4] == b"NSO0", f"{path} is not an NSO"
    if build_id is not None:
        assert d[0x40:0x50] == build_id, f"{path}: unexpected build id {d[0x40:0x50].hex()}"
    segs = load_nso(d)
    text_moff, text = segs[0]
    rodata_moff = segs[1][0]

    if memfix:  # the downgrade's memory fix (same as make_memfix_main)
        for addr, orig, new in PATCHES:
            at = addr - text_moff
            cur = struct.unpack_from("<I", text, at)[0]
            assert cur == orig, f"{addr:#x}: {cur:#010x}, expected {orig:#010x}"
            struct.pack_into("<I", text, at, new)
    elif heap is not None:  # heap cut only (see HEAP_SITE): room for the added subsdk, recording left as stock
        assert heap <= STOCK_HEAP and heap % 0x200000 == 0, f"heap {heap:#x}: must be <= {STOCK_HEAP:#x}, 2 MiB multiple"
        at = HEAP_SITE - text_moff
        cur = struct.unpack_from("<I", text, at)[0]
        assert cur == STOCK_HEAP_MOVZ, f"{HEAP_SITE:#x}: {cur:#010x}, expected {STOCK_HEAP_MOVZ:#010x}"
        struct.pack_into("<I", text, at, 0x52A00000 | ((heap >> 16) & 0xFFFF) << 5)  # movz w0, #heap>>16, lsl #16

    img = image(segs)
    defined = {}
    for name, is_def, value in dynsyms(img):
        if is_def and name not in defined:
            defined[name] = value
    sym_db = set()
    for name, value in (extra_defined or {}).items():
        if name not in defined and name in hook_names:
            assert text_moff <= value < text_moff + len(text), f"{name}: {value:#x} is outside .text"
            defined[name] = value
            sym_db.add(name)
    # a hooked function this module defines; or, one it imports through a PLT stub (the stub is hooked: calls from this
    # module reach the hook whichever module the import binds to - on Switch 2, main's nvnBootstrapLoader import does
    # not reach sdk's function)
    sites_for = {}
    for n in hook_names:
        if n in defined:
            sites_for[n] = (defined[n], " (sym db address)" if n in sym_db else "")
        elif hook_plts:
            stub_at = plt_stub(img, text_moff, text, n)
            if stub_at is not None:
                sites_for[n] = (stub_at, " (its PLT stub)")
    mine = [n for n in hook_names if n in sites_for]
    callsites = {n: a for n, a in (callsites or {}).items() if text_moff <= a < text_moff + len(text)}
    if not mine and not callsites:
        return None, [], 0, (0, 0)

    # the dispatcher, then the stubs, in the padding between .text and .rodata
    dispatch = (text_moff + len(text) + 15) // 16 * 16
    text += b"\0" * (dispatch - text_moff - len(text))
    text += b"".join(struct.pack("<I", w) for w in build_dispatcher(dispatch, table_ref_for(img)))

    gaps = None  # found on first need

    def place(build):
        """Put a stub (build(at) -> words, trailing BRK fill dropped) at the end of .text if it still fits before
        .rodata, else into a padding gap. Returns its address."""
        nonlocal text, gaps
        size = len(trim(build(0)))
        at = (text_moff + len(text) + 15) // 16 * 16
        if at + 4 * size <= rodata_moff:
            text += b"\0" * (at - text_moff - len(text))
            text += b"".join(struct.pack("<I", w) for w in trim(build(at)))
            return at
        if gaps is None:
            gaps = padding_gaps(text, text_moff)
        gap = next((g for g in gaps if g[1] >= size), None)
        assert gap is not None, f"{path}: no room left for hook stubs"
        at = gap[0]
        gap[0] += 4 * size
        gap[1] -= size
        for i, w in enumerate(trim(build(at))):
            struct.pack_into("<I", text, at - text_moff + 4 * i, w)
        return at

    def trim(words):
        while words and words[-1] == BRK:
            words = words[:-1]
        return words

    report, sites = [], {}
    for name in mine:
        site, how = sites_for[name]
        if site in sites:
            report.append((name, f"skipped: same address as {sites[site]} (one hook per function)"))
            continue
        first = struct.unpack_from("<I", text, site - text_moff)[0]
        try:
            stub = place(lambda at: build_stub(at, site, fnv1a32(name), dispatch, first))
        except ValueError as e:
            report.append((name, f"skipped: {e}"))
            continue
        struct.pack_into("<I", text, site - text_moff, enc_b(site, stub))
        sites[site] = name
        report.append((name, f"hooked at {site:#x} -> stub {stub:#x}{how}"))
    for name, site in callsites.items():
        if site in sites:
            report.append((name, f"skipped: {site:#x} is already hooked ({sites[site]})"))
            continue
        instr = struct.unpack_from("<I", text, site - text_moff)[0]
        try:
            stub = place(lambda at: build_callsite(at, site, fnv1a32(name), dispatch, instr))
        except ValueError as e:
            report.append((name, f"skipped: {e}"))
            continue
        struct.pack_into("<I", text, site - text_moff, enc_b(site, stub, link=True))
        sites[site] = name
        report.append((name, f"call site {site:#x} ({instr:#010x}) -> stub {stub:#x}"))
    assert text_moff + len(text) <= rodata_moff, \
        f"{path}: stubs overrun .rodata ({text_moff + len(text):#x} > {rodata_moff:#x}): too many hooks for the padding"

    # --- rebuild the NSO uncompressed, fresh hashes, same build id (bss untouched) ---
    name_off, name_size = struct.unpack_from("<I", d, 0x1C)[0], struct.unpack_from("<I", d, 0x2C)[0]
    mod_name = d[name_off:name_off + name_size]
    hdr = bytearray(d[:0x100])
    struct.pack_into("<I", hdr, 0xC, 0x38)         # uncompressed, hashes checked
    struct.pack_into("<I", hdr, 0x1C, 0x100)
    pos = 0x100 + len(mod_name)
    body = bytearray(mod_name)
    for s_, (moff, data_) in enumerate(segs):
        pad = (-pos) % 0x10
        body += b"\0" * pad
        pos += pad
        struct.pack_into("<III", hdr, 0x10 + s_ * 0x10, pos, moff, len(data_))
        struct.pack_into("<I", hdr, 0x60 + s_ * 4, len(data_))
        hdr[0xA0 + s_ * 0x20:0xC0 + s_ * 0x20] = hashlib.sha256(data_).digest()
        body += data_
        pos += len(data_)
    used = text_moff + len(text) - dispatch
    spilled = sum(1 for _, r in report if "-> stub" in r and int(r.split("-> stub ")[1].split()[0], 16) < dispatch)
    if spilled:
        report.append(("-", f"{spilled} stub(s) placed in padding between functions (end of .text was full)"))
    return bytes(hdr + body), report, dispatch, (used, rodata_moff - dispatch)


def main_table(dump):
    """main's table GOT entry, and main's address of SDK_LINK_SYMBOL (both main-relative)."""
    img = image(load_nso(open(os.path.join(dump, "main"), "rb").read()))
    got = got_entry(img, RENDEZVOUS_SYMBOL)
    link = next(v for n, d_, v in dynsyms(img) if d_ and n == SDK_LINK_SYMBOL)
    return got, link


def build(dump, hook_names, callsite_names=()):
    """Patch main and sdk for hook_names. Returns ({module: nso bytes}, [(module, name, result)], info)."""
    got, link = main_table(dump)
    patched, report, info = {}, [], {}
    main_id = open(os.path.join(dump, "main"), "rb").read(0x50)[0x40:0x50]
    if main_id == BUILD_ID_141:
        print("main: SMO 1.4.1 (Switch 2 native): stock memory, no heap patch")
        dirs = [d for d in os.environ.get("S2_SYMS", "").split(":") if d]
        extra = sym_db_addresses(dirs) if dirs else {}
        if dirs:
            print(f"main: {len(extra)} 1.4.1 addresses from the sym db ({', '.join(dirs)})")
        callsites = {n: extra[n] for n in callsite_names if n in extra}
        for n in callsite_names:
            if n not in extra:
                report.append(("-", n, "skipped: call site has no @smo:141 address in the sym db"))
        nso, rep_, disp, room = patch_module(os.path.join(dump, "main"), hook_names, lambda img: ("got", got),
                                             build_id=BUILD_ID_141, hook_plts=True, extra_defined=extra,
                                             callsites=callsites)
        if nso is not None:
            patched["main"] = nso
            report += [("main", n, r) for n, r in rep_]
            info["main"] = (disp, room)
        return build_sdk(dump, hook_names, got, link, patched, report, info)
    # Default: only cut the heap (S2_HEAP, default stock - 16 MiB) so the added subsdk fits; the full Istador memfix
    # (heap -80 MiB + skip EnableGamePlayRecording) crashed the downgrade at the boot layout on Moader V4 (HW
    # 2026-11-25). S2_MEMFIX=1 applies the full memfix instead; S2_HEAP=0xC8000000 leaves the heap stock.
    memfix = os.environ.get("S2_MEMFIX", "0") == "1"
    heap = int(os.environ.get("S2_HEAP", hex(DEFAULT_HEAP)), 0)
    print(f"main memory: {'full memfix' if memfix else f'heap {heap:#x}, recording stock'}")
    nso, rep_, disp, room = patch_module(os.path.join(dump, "main"), hook_names, lambda img: ("got", got),
                                         memfix=memfix, build_id=BUILD_ID_100, hook_plts=True,
                                         heap=None if memfix else heap)
    patched["main"] = nso
    report += [("main", n, r) for n, r in rep_]
    info["main"] = (disp, room)
    return build_sdk(dump, hook_names, got, link, patched, report, info)


def build_sdk(dump, hook_names, got, link, patched, report, info):
    nso, rep_, disp, room = patch_module(
        os.path.join(dump, "sdk"), hook_names,
        lambda img: ("via", got_entry(img, SDK_LINK_SYMBOL), got - link))
    if nso is not None:
        patched["sdk"] = nso
        report += [("sdk", n, r) for n, r in rep_]
        info["sdk"] = (disp, room)
    done = {n for _, n, r in report}
    report += [("-", n, "skipped: neither main nor sdk defines it") for n in hook_names if n not in done]
    return patched, report, info, got


# --- IPS output (--ips) -------------------------------------------------------------------------------------------
# kaiHEN (layeredfs/README.md) applies sdmc:/kaihen/exefs_patches/<set>/<build id>.ips to every NATIVE game NSO with that
# build id, Atmosphere-style: record offsets are mapped-image offsets + 0x100 (the NSO header), and a record may run
# past a segment's end up to the next segment (codefs_nso.cpp extendForPatch), which is where our stubs live. Members of
# an exefs.nsp are never patched, so an IPS release ships the subsdk loose (exefs/subsdk1) and no exefs.nsp.
IPS_NSO_HEADER = 0x100
IPS_MAX_RECORD = 0xFFFF
IPS_MERGE_GAP = 8  # unchanged bytes shorter than this between two changes go into one record


def ips_records(orig_nso, patched_nso):
    """[(image offset, bytes)] where patched differs from orig. Bytes past an original segment's end compare against
    zero (that padding is zero-filled in memory)."""
    a, b = load_nso(orig_nso), load_nso(patched_nso)
    runs = []
    for (moff, old), (moff2, new) in zip(a, b):
        assert moff == moff2, "segment layout changed"
        assert len(new) >= len(old), f"segment at {moff:#x} shrank"
        old = bytes(old) + b"\0" * (len(new) - len(old))
        i, n = 0, len(new)
        while i < n:
            if new[i] == old[i]:
                i += 1
                continue
            start = i
            last = i
            while i < n and i - last < IPS_MERGE_GAP:
                if new[i] != old[i]:
                    last = i
                i += 1
            runs.append((moff + start, bytes(new[start:last + 1])))
            i = last + 1
    return runs


def write_ips(path_noext, runs):
    """Writes <path>.ips, or <path>.ips32 when an offset needs more than 24 bits (or hits IPS's 'EOF' marker).
    Returns the path written."""
    recs = []
    for off, data in runs:
        for k in range(0, len(data), IPS_MAX_RECORD):
            recs.append((off + k + IPS_NSO_HEADER, data[k:k + IPS_MAX_RECORD]))
    ips32 = any(o > 0xFFFFFF or o == 0x454F46 for o, _ in recs)
    out = bytearray(b"IPS32" if ips32 else b"PATCH")
    for o, data in recs:
        out += o.to_bytes(4 if ips32 else 3, "big") + len(data).to_bytes(2, "big") + data
    out += b"EEOF" if ips32 else b"EOF"
    path = path_noext + (".ips32" if ips32 else ".ips")
    with open(path, "wb") as f:
        f.write(out)
    return path, len(recs)


def apply_ips_check(orig_nso, patched_nso, runs):
    """Self-check: the records applied to the original image must give the patched image."""
    a, b = load_nso(orig_nso), load_nso(patched_nso)
    img = bytearray(max(m + len(x) for m, x in b))
    for m, x in a:
        img[m:m + len(x)] = x
    for off, data in runs:
        img[off:off + len(data)] = data
    for m, x in b:
        assert img[m:m + len(x)] == x, f"IPS self-check failed in the segment at {m:#x}"


def ips_name(nso):
    """Build id as kaiHEN/Atmosphere name it: 32 bytes hex, trailing zero bytes left out."""
    bid = nso[0x40:0x60]
    return bid.rstrip(b"\0").hex().upper() or "00"


def main():
    ips_dir = None
    args = sys.argv[1:]
    if args and args[0] == "--ips":
        args = args[1:]
        if len(args) == 4:
            ips_dir = args[2]
    if len(args) != 4:
        print(__doc__)
        sys.exit(1)
    dump, exefs130, out_nsp, subsdk = args
    npdm130 = os.path.join(exefs130, "main.npdm")
    with open(npdm130, "rb") as f:
        if f.read(4) != b"META":
            sys.exit(f"{npdm130} is not an NPDM")
    hook_names = subsdk_hooks(subsdk)
    if not hook_names:
        sys.exit(f"{subsdk} registers no hooks (no HKS2SYM: tags): not a Switch 2 Hakkun build?")
    callsite_names = subsdk_hooks(subsdk, CALLSITE_TAG)
    patched, report, info, got = build(dump, hook_names, callsite_names)
    if ips_dir is not None:
        os.makedirs(ips_dir, exist_ok=True)
        for mod, nso in patched.items():
            orig = open(os.path.join(dump, mod), "rb").read()
            assert orig[0x40:0x60] == nso[0x40:0x60], f"{mod}: build id changed"
            runs = ips_records(orig, nso)
            apply_ips_check(orig, nso, runs)
            path, nrec = write_ips(os.path.join(ips_dir, ips_name(orig)), runs)
            print(f"ips: {mod:5s} -> {path} ({nrec} records, {sum(len(d) for _, d in runs)} bytes changed)")
        print(f"done: IPS patches in {ips_dir} (ship {os.path.basename(subsdk)} loose in exefs/, no exefs.nsp)")
        for mod, (disp, (used, room)) in info.items():
            n = sum(1 for m_, _, r in report if m_ == mod and r.startswith(("hooked", "call site")))
            print(f"  {mod:5s} hooks    : {n}, dispatcher {disp:#010x}, padding used {used} of {room} bytes")
        for mod, name, r in report:
            if not r.startswith(("hooked", "call site")):
                print(f"    {mod:5s} {r:42s} {name}")
        return
    os.makedirs(os.path.dirname(os.path.abspath(out_nsp)), exist_ok=True)
    tmps = {}
    for mod, nso in patched.items():
        tmps[mod] = f"{out_nsp}.{mod}.tmp"
        with open(tmps[mod], "wb") as f:
            f.write(nso)
    files = [(n, tmps[n] if n in tmps else npdm130 if n == "main.npdm" else os.path.join(dump, n))
             for n in EXEFS_FILES]
    files.append((os.path.basename(subsdk), subsdk))  # slot name = the file's basename (subsdk1)
    write_pfs0(out_nsp, files)
    for t in tmps.values():
        os.remove(t)
    print(f"done: {out_nsp}")
    print(f"  table         : main's GOT entry for {RENDEZVOUS_SYMBOL} at {got:#010x} (sdk reaches it via {SDK_LINK_SYMBOL})")
    for mod, (disp, (used, room)) in info.items():
        n = sum(1 for m_, _, r in report if m_ == mod and r.startswith(("hooked", "call site")))
        print(f"  {mod:5s} hooks    : {n}, dispatcher {disp:#010x}, padding used {used} of {room} bytes")
    for mod, name, r in report:
        print(f"    {mod:5s} {r:42s} {name}")


if __name__ == "__main__":
    main()
