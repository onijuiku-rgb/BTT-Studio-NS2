#!/usr/bin/env python3
"""
Read-only Yaz0 / SARC / BYML (v2/v3, little endian, as SMO uses) for comparing stage files.

  stagefile.py ls   <file.szs>                       files inside the SARC
  stagefile.py dump <file.szs> <inner.byml> [path]   the BYML as JSON (path: dotted, e.g. 0.ObjectList)
  stagefile.py diff <a.szs> <b.szs>                  what differs, file by file, BYML value by value
"""
import json
import struct
import sys


def yaz0(data):
    if data[:4] != b"Yaz0":
        return data
    size = struct.unpack_from(">I", data, 4)[0]
    out = bytearray()
    src = 16
    while len(out) < size:
        header = data[src]
        src += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if header & (0x80 >> bit):
                out.append(data[src])
                src += 1
            else:
                b1, b2 = data[src], data[src + 1]
                src += 2
                dist = ((b1 & 0xF) << 8 | b2) + 1
                n = b1 >> 4
                if n == 0:
                    n = data[src] + 0x12
                    src += 1
                else:
                    n += 2
                for _ in range(n):
                    out.append(out[-dist])
    return bytes(out)


def sarc(data):
    data = yaz0(data)
    assert data[:4] == b"SARC", "not a SARC"
    bom = struct.unpack_from(">H", data, 6)[0]
    e = "<" if bom == 0xFFFE else ">"
    data_off = struct.unpack_from(e + "I", data, 0xC)[0]
    sfat = 0x14
    count = struct.unpack_from(e + "H", data, sfat + 6)[0]
    sfnt = sfat + 0xC + count * 0x10
    names_start = sfnt + 8
    files = {}
    for i in range(count):
        _hash, attr, start, end = struct.unpack_from(e + "IIII", data, sfat + 0xC + i * 0x10)
        name_off = names_start + (attr & 0xFFFF) * 4
        name = data[name_off:data.index(b"\0", name_off)].decode()
        files[name] = data[data_off + start:data_off + end]
    return files


class Byml:
    def __init__(self, data):
        assert data[:2] == b"YB", "only little-endian BYML"
        self.d = data
        self.version, keys, strings, root = struct.unpack_from("<HIII", data, 2)
        self.keys = self._strtable(keys) if keys else []
        self.strings = self._strtable(strings) if strings else []
        self.root = self.node(data[root], root) if root else None

    def _strtable(self, off):
        n = struct.unpack_from("<I", self.d, off)[0] >> 8
        offs = struct.unpack_from(f"<{n + 1}I", self.d, off + 4)
        return [self.d[off + o:self.d.index(b"\0", off + o)].decode("utf-8", "replace") for o in offs[:n]]

    def value(self, t, raw):
        if t == 0xA0:
            return self.strings[raw]
        if t in (0xC0, 0xC1):
            return self.node(t, raw)
        if t == 0xD0:
            return bool(raw)
        if t == 0xD1:
            return struct.unpack("<i", struct.pack("<I", raw))[0]
        if t == 0xD2:
            return round(struct.unpack("<f", struct.pack("<I", raw))[0], 4)
        if t == 0xD3:
            return raw
        if t in (0xD4, 0xD5, 0xD6):
            fmt = {0xD4: "<q", 0xD5: "<Q", 0xD6: "<d"}[t]
            return struct.unpack_from(fmt, self.d, raw)[0]
        if t == 0xFF:
            return None
        raise ValueError(f"byml node type {t:#x}")

    def node(self, t, off):
        n = struct.unpack_from("<I", self.d, off)[0] >> 8
        if t == 0xC0:
            types = self.d[off + 4:off + 4 + n]
            vals_off = off + 4 + ((n + 3) & ~3)
            return [self.value(types[i], struct.unpack_from("<I", self.d, vals_off + i * 4)[0]) for i in range(n)]
        if t == 0xC1:
            out = {}
            for i in range(n):
                e = off + 4 + i * 8
                key = struct.unpack_from("<I", self.d, e)[0] & 0xFFFFFF
                et = self.d[e + 3]
                out[self.keys[key]] = self.value(et, struct.unpack_from("<I", self.d, e + 4)[0])
            return out
        raise ValueError(f"byml container type {t:#x}")


def diff(a, b, path="", out=None, limit=200):
    out = [] if out is None else out
    if len(out) >= limit:
        return out
    if type(a) is not type(b):
        out.append(f"{path}: {short(a)} -> {short(b)}")
    elif isinstance(a, dict):
        for k in sorted(set(a) | set(b)):
            if k not in a:
                out.append(f"{path}.{k}: + {short(b[k])}")
            elif k not in b:
                out.append(f"{path}.{k}: - {short(a[k])}")
            else:
                diff(a[k], b[k], f"{path}.{k}", out, limit)
    elif isinstance(a, list):
        # objects in stage lists are best matched by their Id
        def ids(lst):
            return {x["Id"]: x for x in lst if isinstance(x, dict) and isinstance(x.get("Id"), (str, int))}
        ida, idb = ids(a), ids(b)
        if ida and len(ida) == len(a) and len(idb) == len(b):
            for k in ida:
                if k not in idb:
                    out.append(f"{path}[{k}]: - {short(ida[k])}")
                else:
                    diff(ida[k], idb[k], f"{path}[{k}]", out, limit)
            for k in idb:
                if k not in ida:
                    out.append(f"{path}[{k}]: + {short(idb[k])}")
        else:
            if len(a) != len(b):
                out.append(f"{path}: {len(a)} -> {len(b)} entries")
            for i in range(min(len(a), len(b))):
                diff(a[i], b[i], f"{path}[{i}]", out, limit)
    elif a != b:
        out.append(f"{path}: {short(a)} -> {short(b)}")
    return out


def short(v, n=300):
    s = json.dumps(v, ensure_ascii=False)
    return s if len(s) <= n else s[:n] + "..."


def main():
    cmd = sys.argv[1]
    if cmd == "ls":
        for name, blob in sarc(open(sys.argv[2], "rb").read()).items():
            print(f"{len(blob):9} {name}")
    elif cmd == "dump":
        files = sarc(open(sys.argv[2], "rb").read())
        v = Byml(files[sys.argv[3]]).root
        for part in (sys.argv[4].split(".") if len(sys.argv) > 4 else []):
            v = v[int(part)] if isinstance(v, list) else v[part]
        print(json.dumps(v, indent=1, ensure_ascii=False))
    elif cmd == "diff":
        fa, fb = sarc(open(sys.argv[2], "rb").read()), sarc(open(sys.argv[3], "rb").read())
        for name in sorted(set(fa) | set(fb)):
            if name not in fa or name not in fb:
                print(f"{name}: only in {'b' if name not in fa else 'a'}")
            elif fa[name] != fb[name]:
                print(f"== {name} differs")
                if name.endswith(".byml"):
                    for line in diff(Byml(fa[name]).root, Byml(fb[name]).root):
                        print("  " + line)


if __name__ == "__main__":
    main()
