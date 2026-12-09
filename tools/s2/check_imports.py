#!/usr/bin/env python3
"""
Check that SMO 1.4.1 (Switch 2) can resolve every symbol a BTT subsdk imports.

Why: Hakkun's sail resolves each non-weak import of the module at boot with abort=true. An import that no 1.4.1 module
exports (for example a 1.0.0 game function: 1.4.1's main is stripped down to ~74 exports) is not a link error, it is a
HakkunAbort the moment the game starts. This script catches that on the PC instead.

A symbol counts as resolvable when one of the 1.4.1 modules (main, sdk, rtld, subsdk0) exports it by name, or when the
sym db gives it an address for 1.4.1 (a `name = 0x...` line under an `@smo:141` block).

Usage: check_imports.py <built subsdk (NSO) or ELF> <1.4.1 exefs folder> [syms folders...]
       check_imports.py --exports <1.4.1 exefs folder> <name>...   (look names up in the 1.4.1 exports)
Exit code 1 when an import is unresolvable.
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "SMO-Switch2"))
from make_hook_main import dynamic_tags, image, load_nso  # noqa: E402

MODULES = ("main", "sdk", "rtld", "subsdk0")


def module_syms(path):
    """[(name, defined, weak)] from an NSO or ELF."""
    data = open(path, "rb").read()
    if data[:4] == b"NSO0":
        return nso_dynsyms(image(load_nso(data)))
    return elf_dynsyms(data)


def nso_dynsyms(img):
    """Like make_hook_main.dynsyms, but keeps the binding (weak imports resolve to 0 instead of aborting)."""
    tags = dynamic_tags(img)
    symtab, strtab = tags[6], tags[5]
    if 4 in tags:  # DT_HASH
        count = struct.unpack_from("<I", img, tags[4] + 4)[0]
    else:  # GNU hash only (SMO 1.4.1's sdk): dynsym ends where dynstr starts
        count = (strtab - symtab) // 24
    out = []
    for k in range(count):
        st_name, info, _other, shndx, _value = struct.unpack_from("<IBBHQ", img, symtab + k * 24)
        name = img[strtab + st_name:img.index(b"\0", strtab + st_name)].decode()
        out.append((name, shndx != 0, info >> 4 == 2))
    return out


def elf_dynsyms(data):
    """[(name, defined, weak)] from an ELF's .dynsym (the build's unstripped ELF)."""
    assert data[:4] == b"\x7fELF", "neither an NSO nor an ELF"
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
    dynsym = next(s for s in sections if s[1] == 11)  # SHT_DYNSYM
    strtab = sections[dynsym[6]]
    out = []
    for off in range(dynsym[4], dynsym[4] + dynsym[5], 24):
        st_name, info, _other, shndx, _value = struct.unpack_from("<IBBHQ", data, off)
        name = data[strtab[4] + st_name:data.index(b"\0", strtab[4] + st_name)].decode()
        out.append((name, shndx != 0, info >> 4 == 2))
    return out


def exports_141(exefs):
    names = {}
    for m in MODULES:
        p = os.path.join(exefs, m)
        if os.path.exists(p):
            for name, defined, _ in module_syms(p):
                if defined and name:
                    names.setdefault(name, m)
    return names


def read_sym_db(syms_dirs):
    """(names placed at an address for 1.4.1, {alias: target}) from the sym db.

    `name = 0x...` inside an @smo:...141... block places a symbol for 1.4.1; `name = "target"` (any block) makes sail
    resolve `name` by looking `target` up instead (e.g. HeapSourceDynamic's hk_malloc = "malloc")."""
    placed, aliases = set(), {}
    for syms_dir in syms_dirs:
        for root, _, files in os.walk(syms_dir):
            for f in files:
                if not f.endswith(".sym"):
                    continue
                in_141 = False
                for line in open(os.path.join(root, f), encoding="utf-8", errors="replace"):
                    line = line.split("//")[0].strip()
                    if line.startswith("@"):
                        m = re.match(r"@smo:([\d,]+)", line)
                        in_141 = bool(m) and "141" in m.group(1).split(",")
                    elif "=" in line:
                        name, value = (s.strip() for s in line.split("=", 1))
                        if value.startswith('"') and value.endswith('"'):
                            aliases[name] = value[1:-1]
                        elif in_141:
                            placed.add(name)
    return placed, aliases


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "--exports":
        names = exports_141(sys.argv[2])
        for n in sys.argv[3:]:
            print(f"{'OK ' + names[n]:12} {n}" if n in names else f"{'MISSING':12} {n}")
        return
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    module, exefs = sys.argv[1], sys.argv[2]
    syms_dirs = sys.argv[3:]
    exports = exports_141(exefs)
    placed, aliases = read_sym_db(syms_dirs)

    imports = [(name, weak) for name, defined, weak in module_syms(module) if name and not defined]

    missing = []
    for name, weak in sorted(set(imports)):
        target = aliases.get(name, name)
        if target in exports or name in placed:
            continue
        missing.append((name if target == name else f"{name} (= \"{target}\")", weak))

    hard = [n for n, w in missing if not w]
    print(f"{len(imports)} imports, {len(imports) - len(missing)} resolvable on 1.4.1")
    for name, weak in missing:
        print(f"  {'weak (ok, resolves to 0)' if weak else 'UNRESOLVED -> boot abort'}: {name}")
    if hard:
        print(f"\n{len(hard)} import(s) would abort at boot on 1.4.1.")
        sys.exit(1)
    print("All hard imports resolve on 1.4.1.")


if __name__ == "__main__":
    main()
