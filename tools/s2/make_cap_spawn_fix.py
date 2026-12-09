#!/usr/bin/env python3
"""
BTT's "Fix Cap Scenario 1 Spawn", applied to any version's CapWorldHomeStageMap.szs.

In Cap Kingdom scenario 1 the "start" entrance (ChangeStageArea obj711 -> PlayerStartObj obj712) is the point high in the
sky Mario falls from in the opening. Warping there without that cutscene drops Mario into the void. BTT's romfs file
moves obj712 to the normal spawn by the Odyssey: Translate (200, -900, 29050), Rotate Y -180.

BTT ships that change baked into a re-saved 1.0.0 map. This applies the same two values to the given file instead (for
Switch 2: the newest dump we have, 1.3.0), patching the floats in place so nothing else in the file changes. A value
shared with another object (BYML writers deduplicate identical dictionaries) is not edited; instead obj712 is pointed at
an existing dictionary holding exactly the wanted values (the map's default player spawn has Rotate (0, -180, 0)).

Usage: make_cap_spawn_fix.py <CapWorldHomeStageMap.szs> <out.szs>
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "re"))
from stagefile import Byml, sarc, yaz0  # noqa: E402

MAP = "CapWorldHomeStageMap.byml"
START_AREA, START_POS = "obj711", "obj712"
NEW_TRANSLATE = {"X": 200.0, "Y": -900.0, "Z": 29050.0}
NEW_ROTATE = {"X": 0.0, "Y": float(os.environ.get("CAP_SPAWN_ROTATE_Y", "-180")), "Z": 0.0}  # env: experiments


def yaz0_store(data):
    """Yaz0 without compression: every group is 8 literal bytes (a valid stream any decoder accepts)."""
    out = bytearray(b"Yaz0" + struct.pack(">I", len(data)) + bytes(8))
    for i in range(0, len(data), 8):
        out.append(0xFF)
        out += data[i:i + 8]
    return bytes(out)


class Patcher:
    def __init__(self, buf, base):
        self.buf, self.base = buf, base  # the BYML is buf[base:]
        self.byml = Byml(bytes(buf[base:]))

    def entries(self, off):
        """[(key, type, value, entry offset)] of the dict node at off (BYML-relative)."""
        d = self.byml.d
        n = struct.unpack_from("<I", d, off)[0] >> 8
        out = []
        for i in range(n):
            e = off + 4 + i * 8
            key = struct.unpack_from("<I", d, e)[0] & 0xFFFFFF
            out.append((self.byml.keys[key], d[e + 3], struct.unpack_from("<I", d, e + 4)[0], e))
        return out

    def array(self, off):
        d = self.byml.d
        n = struct.unpack_from("<I", d, off)[0] >> 8
        vals = off + 4 + ((n + 3) & ~3)
        return [(d[off + 4 + i], struct.unpack_from("<I", d, vals + i * 4)[0]) for i in range(n)]

    def references(self):
        """How many container entries point at each node offset (also fills self.dicts: every dict node offset)."""
        refs = {}
        self.dicts = set()
        seen = set()
        root = struct.unpack_from("<I", self.byml.d, 12)[0]
        stack = [(self.byml.d[root], root)]
        while stack:
            t, off = stack.pop()
            if off in seen:
                continue
            seen.add(off)
            if t == 0xC1:
                self.dicts.add(off)
            children = self.array(off) if t == 0xC0 else [(et, v) for _, et, v, _ in self.entries(off)]
            for ct, v in children:
                if ct in (0xC0, 0xC1):
                    refs[v] = refs.get(v, 0) + 1
                    stack.append((ct, v))
        return refs

    def float_dict(self, off):
        """{key: float} when every entry of the dict at off is a float, else None."""
        ents = self.entries(off)
        if not ents or any(et != 0xD2 for _, et, _, _ in ents):
            return None
        return {k: struct.unpack("<f", struct.pack("<I", v))[0] for k, _, v, _ in ents}

    def find_object(self, scenario_off, obj_id):
        """The dict node (offset) with Id == obj_id anywhere under the scenario node."""
        stack = [(0xC1, scenario_off)]
        seen = set()
        while stack:
            t, off = stack.pop()
            if off in seen:
                continue
            seen.add(off)
            if t == 0xC1:
                ents = self.entries(off)
                if any(k == "Id" and et == 0xA0 and self.byml.strings[v] == obj_id for k, et, v, _ in ents):
                    return off
                stack += [(et, v) for _, et, v, _ in ents if et in (0xC0, 0xC1)]
            else:
                stack += [(et, v) for et, v in self.array(off) if et in (0xC0, 0xC1)]
        return None

    def set_floats(self, dict_off, values, refs, label):
        if refs.get(dict_off, 0) > 1:
            print(f"  {label}: shared by {refs[dict_off]} objects, left unchanged")
            return False
        for key, et, _, e in self.entries(dict_off):
            if key in values and et == 0xD2:
                struct.pack_into("<f", self.buf, self.base + e + 4, values[key])
        print(f"  {label}: set {values}")
        return True


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    data = bytearray(yaz0(open(src, "rb").read()))
    files = sarc(bytes(data))
    blob = files[MAP]
    base = bytes(data).find(blob)
    p = Patcher(data, base)
    root = struct.unpack_from("<I", p.byml.d, 12)[0]
    scenario1 = p.array(root)[0][1]
    pos = p.find_object(scenario1, START_POS)
    if pos is None:
        sys.exit(f"{START_POS} not found in scenario 1: not a Cap Kingdom map this fix knows")
    refs = p.references()
    ents = {k: (et, v) for k, et, v, _ in p.entries(pos)}
    print(f"{src}: {START_POS} at BYML {pos:#x}")
    p.set_floats(ents["Translate"][1], NEW_TRANSLATE, refs, "Translate")
    def rotate(obj_off, label):
        obj_ents = {k: (et, v) for k, et, v, _ in p.entries(obj_off)}
        if p.set_floats(obj_ents["Rotate"][1], NEW_ROTATE, refs, f"{label} Rotate"):
            return
        same = [d for d in sorted(p.dicts) if p.float_dict(d) == NEW_ROTATE]
        if same:
            entry = next(e for k, _, _, e in p.entries(obj_off) if k == "Rotate")
            struct.pack_into("<I", data, base + entry + 4, same[0])
            print(f"  {label} Rotate: pointed at the existing {NEW_ROTATE} dictionary at {same[0]:#x}")
        else:
            print(f"  {label} Rotate: no existing dictionary with those values, left unchanged")

    rotate(pos, START_POS)
    # HW: obj712's rotation (0 or -180) made no difference to Mario's facing after a scenario-1 warp, while the other
    # scenarios (no "start" area: the default PlayerActorHakoniwa placement, Rotate -180) face the tower. So the
    # facing comes from the entrance area obj711 itself (Rotate 0 = toward the void). Turning a box-shaped area 180
    # degrees about its own centre covers the same space, so this changes nothing else.
    area = p.find_object(scenario1, START_AREA)
    if area is None:
        sys.exit(f"{START_AREA} not found in scenario 1")
    rotate(area, START_AREA)

    # verify by reading the result back
    check = Byml(bytes(data[base:base + len(blob)]))
    obj = next(o for o in check.root[0]["AreaList"] if o.get("Id") == START_AREA)
    restart = obj["Links"]["PlayerRestartPos"][0]
    print(f"  result: {START_POS} Translate {restart['Translate']} Rotate {restart['Rotate']}")
    print(f"          {START_AREA} Translate {obj['Translate']} Rotate {obj['Rotate']} Scale {obj['Scale']}")
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    open(dst, "wb").write(yaz0_store(bytes(data)))
    print(f"-> {dst}")


if __name__ == "__main__":
    main()
