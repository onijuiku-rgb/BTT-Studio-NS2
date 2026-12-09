#!/usr/bin/env python3
"""
Build the SMO 1.0.0 code mod for Moader on Switch 2 (works on hardware, 2026-11-21).

    exefs.nsp = 1.0.0 main with the downgrader's memory patch baked in + 1.0.0 rtld/sdk/subsdk0 + 1.3.0 main.npdm

Both changes are required on Switch 2:
  - main.npdm from 1.3.0: the 1.0.0 one is refused before any code loads (the loader never reads rtld/main/sdk).
    It differs in svc 0x34/0x35, the declared kernel version, two services, and its signing key.
  - The memory patch: plain 1.0.0 asks for a 0xC8000000 heap + a 96 MiB test allocation and dies at startup.
    The patch makes it ask for exactly what 1.3.0 asks for.
The 1.0.0 sdk must stay: 1.0.0 main on the 1.3.0 sdk crashes.
Pair it with the data mod from make_downgrade_diff.py ("SMO 1.0.0 data (diff)").

Istador/odyssey-downgrade's "Add patch" is an IPS32 for main build 3CA12DFA...: at 0x536F44 the heap request
`mov w0, #0xC8000000` becomes `mov w0, #0xC3000000` (80 MiB less), and at 0x536F68 a 96 MiB allocation is skipped
(`b +0x18`). Moader applies IPS only to the game's own, unreplaced files, so for a 1.0.0 main that comes from a
mod it has to be in the file itself. The NSO is written uncompressed with fresh segment hashes and the same build ID.

Output: <out>/library/0100000000010000/smo-100-code/{exefs.nsp, mod.meta}

Usage: make_memfix_main.py <1.0.0 dump folder> <1.3.0 exefs folder> <out folder>
"""
import hashlib
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_downgrade_mod import BUILD_ID_100, EXEFS_FILES, TITLE_ID, write_pfs0  # noqa: E402

PATCHES = [  # memory offset (IPS offset - 0x100 header), original, patched
    (0x536F44, 0x52B90000, 0x52B86000),  # mov w0, #0xC8000000 -> #0xC3000000
    (0x536F68, 0x910023E0, 0x14000006),  # add x0, sp, #8 -> b +0x18 (skip the 96 MiB allocation)
]


def lz4_block(src, size):
    dst = bytearray()
    i = 0
    while i < len(src):
        t = src[i]; i += 1
        lit = t >> 4
        if lit == 15:
            while True:
                b = src[i]; i += 1; lit += b
                if b != 255:
                    break
        dst += src[i:i + lit]; i += lit
        if i >= len(src):
            break
        off = src[i] | (src[i + 1] << 8); i += 2
        ml = t & 15
        if ml == 15:
            while True:
                b = src[i]; i += 1; ml += b
                if b != 255:
                    break
        ml += 4
        st = len(dst) - off
        for k in range(ml):
            dst.append(dst[st + k])
    assert len(dst) == size, (len(dst), size)
    return bytes(dst)


def patched_nso(path):
    d = open(path, "rb").read()
    assert d[:4] == b"NSO0" and d[0x40:0x50] == BUILD_ID_100, "not SMO 1.0.0 main"
    flags = struct.unpack_from("<I", d, 0xC)[0]
    segs = []
    for s in range(3):
        foff, moff, size = struct.unpack_from("<III", d, 0x10 + s * 0x10)
        csize = struct.unpack_from("<I", d, 0x60 + s * 4)[0]
        raw = d[foff:foff + csize]
        segs.append([moff, bytearray(lz4_block(raw, size) if flags & (1 << s) else raw[:size])])
    text_moff, text = segs[0]
    for addr, orig, new in PATCHES:
        at = addr - text_moff
        cur = struct.unpack_from("<I", text, at)[0]
        assert cur == orig, f"{addr:#x}: {cur:#010x}, expected {orig:#010x}"
        struct.pack_into("<I", text, at, new)
    name_off, name_size = struct.unpack_from("<I", d, 0x1C)[0], struct.unpack_from("<I", d, 0x2C)[0]
    name = d[name_off:name_off + name_size]

    hdr = bytearray(d[:0x100])
    struct.pack_into("<I", hdr, 0xC, 0x38)  # nothing compressed, hash check on for all three
    struct.pack_into("<I", hdr, 0x1C, 0x100)  # module name right after the header
    pos = 0x100 + len(name)
    body = bytearray(name)
    for s, (moff, data) in enumerate(segs):
        pad = (-pos) % 0x10
        body += b"\0" * pad
        pos += pad
        struct.pack_into("<III", hdr, 0x10 + s * 0x10, pos, moff, len(data))
        struct.pack_into("<I", hdr, 0x60 + s * 4, len(data))
        hdr[0xA0 + s * 0x20:0xC0 + s * 0x20] = hashlib.sha256(data).digest()
        body += data
        pos += len(data)
    return bytes(hdr + body)


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        sys.exit(1)
    dump, exefs130, out = sys.argv[1], sys.argv[2], sys.argv[3]
    npdm130 = os.path.join(exefs130, "main.npdm")
    with open(npdm130, "rb") as f:
        if f.read(4) != b"META":
            sys.exit(f"{npdm130} is not an NPDM")
    mod = os.path.join(out, "library", TITLE_ID, "smo-100-code")
    os.makedirs(mod, exist_ok=True)
    main_path = os.path.join(mod, "main.patched.tmp")
    with open(main_path, "wb") as f:
        f.write(patched_nso(os.path.join(dump, "main")))
    files = [(n, main_path if n == "main" else npdm130 if n == "main.npdm" else os.path.join(dump, n))
             for n in EXEFS_FILES]
    write_pfs0(os.path.join(mod, "exefs.nsp"), files)
    os.remove(main_path)
    with open(os.path.join(mod, "mod.meta"), "w") as f:
        f.write("SMO 1.0.0 code")  # no newline: Moader shows it as part of the name
    print("done:", mod)


if __name__ == "__main__":
    main()
