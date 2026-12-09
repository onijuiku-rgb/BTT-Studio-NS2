#!/usr/bin/env python3
"""
Build the Super Mario Odyssey 1.0.0 downgrade as a Moader mod (Switch 2), from your own 1.0.0 dump.

Same result as Istador/odyssey-downgrade on a Switch 1 (an ExeFS image + a RomFS image of the base 1.0.0 program
that replace the 1.3.0 update), in Moader's library layout:

    <out>/library/0100000000010000/smo-100-downgrade/
        exefs.nsp    PFS0 of main, main.npdm, rtld, sdk, subsdk0 (1.0.0, build ID 3CA12DFA...)
        romfs/       the 1.0.0 RomFS as loose files
        mod.meta     display name

Copy <out>/library/ to the SD card's /moader/library/, refresh in Moader's browser page and enable the mod.

Moader's runtime takes at most 64 MiB per mod file, so the RomFS can't be one romfs.bin image (5 GB): it is loose
files, and the three 1.0.0 files over 64 MiB (a sound bank, a music stream, the effect pack) stay as the cart's
version. ExeFS stays an image: the randomizer's loose exefs/main.npdm overrides it without clashing. RomFS paths the
randomizer also ships are left out (Moader refuses two enabled mods with the same path): rerun this after the
randomizer starts shipping another vanilla file, if Moader reports a file conflict.

Usage: make_downgrade_mod.py <1.0.0 dump folder: exefs files + romfs folders side by side> <out folder> [rando romfs]
       make_downgrade_mod.py --verify <romfs.bin> <romfs folder>   (checks a romfs.bin built by build_romfs)
"""
import os
import struct
import sys

TITLE_ID = "0100000000010000"
MOD_ID = "smo-100-downgrade"
MOD_NAME = "SMO 1.0.0 downgrade"
EXEFS_FILES = ["main", "main.npdm", "rtld", "sdk", "subsdk0"]
BUILD_ID_100 = bytes.fromhex("3ca12dfaaf9c82da064d1698df79cda1")
EMPTY = 0xFFFFFFFF


def align(v, a):
    return (v + a - 1) // a * a


# ---------------------------------------------------------------- ExeFS (PFS0)

def write_pfs0(out_path, files):
    names = b""
    name_offsets = []
    for name, _ in files:
        name_offsets.append(len(names))
        names += name.encode() + b"\0"
    header_len = 0x10 + 0x18 * len(files)
    names += b"\0" * (align(header_len + len(names), 0x20) - header_len - len(names))  # data starts 0x20-aligned
    entries = b""
    offset = 0
    for (name, path), name_off in zip(files, name_offsets):
        size = os.path.getsize(path)
        entries += struct.pack("<QQII", offset, size, name_off, 0)
        offset += size
    with open(out_path, "wb") as f:
        f.write(b"PFS0" + struct.pack("<III", len(files), len(names), 0) + entries + names)
        for _, path in files:
            with open(path, "rb") as src:
                f.write(src.read())


# ---------------------------------------------------------------- RomFS
# Layout as Atmosphere's LayeredFS builder writes it: 0x50 header, file data from 0x200 (each file 16-aligned), then
# directory hash table, directory table, file hash table, file table (4-aligned). Hashes and table sizes as in
# Atmosphere/hactool (CalcPathHash, romfs_get_hash_table_count).

def path_hash(parent, name):
    h = (parent ^ 123456789) & 0xFFFFFFFF
    for c in name:
        h = ((h >> 5) | (h << 27)) & 0xFFFFFFFF
        h ^= c
    return h


def hash_table_count(n):
    if n < 3:
        return 3
    if n < 19:
        return n | 1
    while any(n % p == 0 for p in (2, 3, 5, 7, 11, 13, 17)):
        n += 1
    return n


class Dir:
    def __init__(self, name, parent):
        self.name, self.parent = name, parent
        self.dirs, self.files = [], []
        self.offset = 0


def scan(root, skip_top):
    top = Dir(b"", None)

    def walk(node, path):
        entries = sorted(os.listdir(path), key=lambda s: s.encode())
        for e in entries:
            full = os.path.join(path, e)
            if node is top and e in skip_top:
                continue
            if os.path.isdir(full):
                child = Dir(e.encode(), node)
                node.dirs.append(child)
                walk(child, full)
            elif os.path.isfile(full):
                node.files.append([e.encode(), full, os.path.getsize(full), 0, 0])  # name, path, size, data, offset

    walk(top, root)
    return top


def build_romfs(src_root, out_path, skip_top=()):
    root = scan(src_root, set(skip_top))
    # directories in breadth-first order (root first), files grouped by directory in that order
    dirs = [root]
    i = 0
    while i < len(dirs):
        dirs.extend(dirs[i].dirs)
        i += 1
    dir_off = 0
    for d in dirs:
        d.offset = dir_off
        dir_off += 0x18 + align(len(d.name), 4)
    files = []
    file_off = 0
    data = 0
    for d in dirs:
        for f in d.files:
            f[4] = file_off
            file_off += 0x20 + align(len(f[0]), 4)
            data = align(data, 0x10)
            f[3] = data
            data += f[2]
            files.append((d, f))

    dir_buckets = hash_table_count(len(dirs))
    file_buckets = hash_table_count(len(files))
    dir_hash = [EMPTY] * dir_buckets
    file_hash = [EMPTY] * file_buckets
    dir_table = bytearray(dir_off)
    file_table = bytearray(file_off)

    for d in dirs:
        parent = d.parent.offset if d.parent else 0
        siblings = d.parent.dirs if d.parent else [d]
        idx = siblings.index(d)
        sibling = siblings[idx + 1].offset if idx + 1 < len(siblings) else EMPTY
        child_dir = d.dirs[0].offset if d.dirs else EMPTY
        child_file = d.files[0][4] if d.files else EMPTY
        b = path_hash(parent, d.name) % dir_buckets
        nxt = dir_hash[b]
        dir_hash[b] = d.offset
        name = d.name + b"\0" * (align(len(d.name), 4) - len(d.name))
        struct.pack_into("<IIIIII", dir_table, d.offset, parent, sibling, child_dir, child_file, nxt, len(d.name))
        dir_table[d.offset + 0x18:d.offset + 0x18 + len(name)] = name

    for d in dirs:
        for k, f in enumerate(d.files):
            sibling = d.files[k + 1][4] if k + 1 < len(d.files) else EMPTY
            b = path_hash(d.offset, f[0]) % file_buckets
            nxt = file_hash[b]
            file_hash[b] = f[4]
            name = f[0] + b"\0" * (align(len(f[0]), 4) - len(f[0]))
            struct.pack_into("<IIQQII", file_table, f[4], d.offset, sibling, f[3], f[2], nxt, len(f[0]))
            file_table[f[4] + 0x20:f[4] + 0x20 + len(name)] = name

    data_offset = 0x200
    dir_hash_off = align(data_offset + data, 4)
    dir_table_off = dir_hash_off + 4 * dir_buckets
    file_hash_off = dir_table_off + len(dir_table)
    file_table_off = file_hash_off + 4 * file_buckets
    header = struct.pack("<10Q", 0x50, dir_hash_off, 4 * dir_buckets, dir_table_off, len(dir_table),
                         file_hash_off, 4 * file_buckets, file_table_off, len(file_table), data_offset)

    done = 0
    with open(out_path, "wb") as out:
        out.write(header + b"\0" * (data_offset - len(header)))
        for k, (_, f) in enumerate(files):
            pos = data_offset + f[3]
            out.write(b"\0" * (pos - out.tell()))
            with open(f[1], "rb") as src:
                while True:
                    chunk = src.read(8 << 20)
                    if not chunk:
                        break
                    out.write(chunk)
            done += f[2]
            if k % 500 == 0:
                print(f"  romfs: {done >> 20} / {data >> 20} MiB", flush=True)
        out.write(b"\0" * (dir_hash_off - out.tell()))
        out.write(struct.pack(f"<{dir_buckets}I", *dir_hash))
        out.write(dir_table)
        out.write(struct.pack(f"<{file_buckets}I", *file_hash))
        out.write(file_table)
    return len(dirs), len(files), data


# ---------------------------------------------------------------- verification

def verify_romfs(image, src_root, skip_top=()):
    """Walk the image like a reader (tree links and hash lookups) and compare every file with the source folder."""
    with open(image, "rb") as f:
        h = struct.unpack("<10Q", f.read(0x50))
        _, dho, dhs, dto, dts, fho, fhs, fto, fts, do = h
        f.seek(dho); dhash = struct.unpack(f"<{dhs // 4}I", f.read(dhs))
        f.seek(dto); dtab = f.read(dts)
        f.seek(fho); fhash = struct.unpack(f"<{fhs // 4}I", f.read(fhs))
        f.seek(fto); ftab = f.read(fts)

        def dir_entry(off):
            p, s, cd, cf, n, ln = struct.unpack_from("<IIIIII", dtab, off)
            return p, s, cd, cf, n, dtab[off + 0x18:off + 0x18 + ln]

        def file_entry(off):
            p, s, o, sz, n, ln = struct.unpack_from("<IIQQII", ftab, off)
            return p, s, o, sz, n, ftab[off + 0x20:off + 0x20 + ln]

        def lookup_file(parent, name):
            off = fhash[path_hash(parent, name) % len(fhash)]
            while off != EMPTY:
                e = file_entry(off)
                if e[0] == parent and e[5] == name:
                    return e
                off = e[4]
            return None

        def lookup_dir(parent, name):
            off = dhash[path_hash(parent, name) % len(dhash)]
            while off != EMPTY:
                e = dir_entry(off)
                if e[0] == parent and e[5] == name:
                    return off
                off = e[4]
            return None

        assert lookup_dir(0, b"") == 0, "root not found by hash"
        count = 0
        stack = [(0, src_root, True)]
        while stack:
            doff, path, is_top = stack.pop()
            d = dir_entry(doff)
            seen_files = set()
            c = d[3]
            while c != EMPTY:
                e = file_entry(c)
                name = e[5].decode()
                full = os.path.join(path, name)
                assert os.path.isfile(full), full
                assert e[3] == os.path.getsize(full), full
                assert lookup_file(doff, e[5]) == e, "hash lookup " + full
                with open(full, "rb") as s:
                    head = s.read(min(4096, e[3]))
                    s.seek(max(0, e[3] - 4096))
                    tail = s.read()
                f.seek(do + e[2]); assert f.read(len(head)) == head, "data head " + full
                f.seek(do + e[2] + max(0, e[3] - 4096)); assert f.read(len(tail)) == tail, "data tail " + full
                seen_files.add(name)
                count += 1
                c = e[1]
            seen_dirs = set()
            c = d[2]
            while c != EMPTY:
                e = dir_entry(c)
                name = e[5].decode()
                assert lookup_dir(doff, e[5]) == c, "dir hash lookup " + name
                seen_dirs.add(name)
                stack.append((c, os.path.join(path, name), False))
                c = e[1]
            on_disk = [x for x in os.listdir(path) if not (is_top and x in skip_top)]
            assert set(x for x in on_disk if os.path.isfile(os.path.join(path, x))) == seen_files, path
            assert set(x for x in on_disk if os.path.isdir(os.path.join(path, x))) == seen_dirs, path
        return count


MOADER_MAX_SOURCE = 64 * 1024 * 1024  # Moader's runtime refuses any single mod source file above this (runtime_backend.cpp)
# Folders left entirely to the cart (1.3.0). Each holds a file over Moader's 64 MiB limit (EffectPtcl.szs,
# SeResourceStd2nd.aras) that has to stay 1.3.0, and its folder's other files are indexes into it (EffectDataBase.szs;
# the .bfsar sound archives for the .aras banks): mixing 1.0.0 indexes with 1.3.0 data crashed at boot on Switch 2
# (2026-11-21), while 1.0.0 code with an all-1.3.0 RomFS booted.
KEEP_CART_FOLDERS = ("SoundData", "EffectData")
RANDO_ROMFS = os.environ.get("RANDO_ROMFS", "")  # randomizer romfs folder (only for the old downgrade-mod CLI)


def link_or_copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        os.remove(dst)
    try:
        os.link(src, dst)  # same disk: no second copy of the game on the PC
    except OSError:
        import shutil
        shutil.copyfile(src, dst)


def write_loose_romfs(dump, mod, rando_romfs):
    """The 1.0.0 RomFS as loose files under romfs/: Moader takes at most 64 MiB per mod file, so a romfs.bin image of
    the whole game can't load. Files over that limit stay as the cart's version. Paths the randomizer also ships are
    left out: Moader refuses two enabled mods with the same path, and the randomizer's file is the one that should win."""
    rando = set()
    if rando_romfs and os.path.isdir(rando_romfs):
        for root, _, names in os.walk(rando_romfs):
            for n in names:
                rando.add(os.path.relpath(os.path.join(root, n), rando_romfs).replace(os.sep, "/").lower())
    out_root = os.path.join(mod, "romfs")
    if os.path.isdir(out_root):
        import shutil
        shutil.rmtree(out_root)
    written, too_big, shared, total = 0, [], [], 0
    for root, dirs, names in os.walk(dump):
        dirs.sort()
        for n in sorted(names):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, dump).replace(os.sep, "/")
            if "/" not in rel and n in EXEFS_FILES:
                continue
            if rel.split("/", 1)[0] in KEEP_CART_FOLDERS:
                continue
            size = os.path.getsize(full)
            if size > MOADER_MAX_SOURCE:
                too_big.append((rel, size))
                continue
            if rel.lower() in rando:
                shared.append(rel)
                continue
            link_or_copy(full, os.path.join(out_root, rel))
            written += 1
            total += size
    return written, total, too_big, shared


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "--verify":
        n = verify_romfs(sys.argv[2], sys.argv[3], EXEFS_FILES)
        print(f"verified {n} files")
        return
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        sys.exit(1)
    dump, out = sys.argv[1], sys.argv[2]
    rando_romfs = sys.argv[3] if len(sys.argv) == 4 else RANDO_ROMFS
    for name in EXEFS_FILES:
        if not os.path.isfile(os.path.join(dump, name)):
            sys.exit(f"missing {name} in {dump}")
    with open(os.path.join(dump, "main"), "rb") as f:
        hdr = f.read(0x60)
    if hdr[:4] != b"NSO0" or hdr[0x40:0x50] != BUILD_ID_100:
        sys.exit("main is not SMO 1.0.0 (build ID 3CA12DFA...)")

    mod = os.path.join(out, "library", TITLE_ID, MOD_ID)
    os.makedirs(mod, exist_ok=True)
    write_pfs0(os.path.join(mod, "exefs.nsp"), [(n, os.path.join(dump, n)) for n in EXEFS_FILES])
    print("exefs.nsp written")
    old_image = os.path.join(mod, "romfs.bin")
    if os.path.exists(old_image):
        os.remove(old_image)  # an earlier build's image: over Moader's 64 MiB per-file limit
    written, total, too_big, shared = write_loose_romfs(dump, mod, rando_romfs)
    print(f"romfs/ written: {written} files, {total >> 20} MiB")
    for rel, size in too_big:
        print(f"  kept the cart's version (over Moader's 64 MiB per file): {rel} ({size >> 20} MiB)")
    for rel in shared:
        print(f"  left to the randomizer (it ships this path too): {rel}")
    with open(os.path.join(mod, "mod.meta"), "w") as f:
        f.write(MOD_NAME)  # no newline: Moader shows it as part of the name
    print("done:", mod)


if __name__ == "__main__":
    main()
