#!/usr/bin/env python3
"""
Find SMO 1.4.1 addresses for functions whose 1.3.0 address is known (BTT's sym db has @smo:130 for most).

1.4.1 is the 1.3.0 codebase recompiled (with PAC), so a function keeps its shape and its place in link order. For
each name this compares the 1.3.0 function's instruction shape against every 1.4.1 function near the expected spot
(1.3.0 address + the drift interpolated from names already mapped in both @smo:130 and @smo:141) and reports the
best match and how far ahead it is of the runner-up.

  match.py <name> [<name>...]      names = mangled symbols with an @smo:130 entry in syms/
  match.py --addr 0x4d3ae0 ...     raw 1.3.0 addresses

Output is game-derived addresses: fine for syms/, keep any dumps in re-work/.
"""
import bisect
import difflib
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from nsotool import Module  # noqa: E402

ROOT = os.path.join(HERE, "..", "..", "..")
DUMPS = os.path.join(ROOT, "..")
M130 = os.path.join(DUMPS, "Odyssey exefs 1.3.0", "main")
M100 = os.path.join(DUMPS, "Odyssey data", "main")  # 1.0.0: full dynsyms (--from100 <mangled name>...)
M141 = os.path.join(DUMPS, "Odyssey exefs 1.4.1", "main")

PACIBSP, AUTIBSP, RETAB, RET, NOP = 0xD503237F, 0xD50323FF, 0xD65F0FFF, 0xD65F03C0, 0xD503201F
WINDOW = 0x6000


def sym_db():
    """{name: {version: addr}} from syms/**/*.sym (plain hex entries only)."""
    out = {}
    for path in glob.glob(os.path.join(ROOT, "syms", "**", "*.sym"), recursive=True):
        ver = None
        for line in open(path):
            line = line.strip()
            if line.startswith("@"):
                ver = line.split(":")[-1]
                continue
            m = re.match(r"(\S+)\s*=\s*(0x[0-9a-fA-F]+)\s*$", line)
            if m and ver:
                out.setdefault(m.group(1), {})[ver] = int(m.group(2), 16)
    return out


def token(w):
    """Control-flow skeleton token (None: not control flow). The 1.4.1 compiler reorders and reallocates ordinary
    instructions, but keeps the calls, branches and returns of the 1.3.0 function."""
    if w in (RET, RETAB):
        return "ret"
    if w & 0x7C000000 == 0x14000000:  # b / bl
        return "bl" if w >> 31 else "b"
    if w & 0xFF000010 == 0x54000000:  # b.cond
        return f"b.{w & 0xF}"
    if w & 0x7E000000 in (0x34000000, 0x36000000):  # cbz/cbnz/tbz/tbnz
        return f"cb{(w >> 24) & 0x7F:02x}"
    if w & 0xFFFFFC1F == 0xD63F0000:  # blr
        return "blr"
    if w & 0xFFFFFC1F == 0xD61F0000:  # br
        return "br"
    return None


def function_starts(mod):
    """Addresses that begin a function: pacibsp, code right after a return or zero padding, or 16-aligned code right
    after an unconditional branch (a tail call; mid-function branches are rarely followed by an aligned block)."""
    w = mod.words()
    starts = []
    for k in range(1, len(w)):
        a = mod.text_start + k * 4
        cur, prev = w[k], w[k - 1]
        if cur in (0, NOP):
            continue
        if cur == PACIBSP or prev in (0, RET, RETAB) or (a % 16 == 0 and (prev & 0xFC000000 == 0x14000000
                                                                         or prev == NOP)):
            starts.append(a)
    return starts


class Funcs:
    def __init__(self, mod):
        self.m = mod
        self.starts = function_starts(mod)

    def end(self, start):
        i = bisect.bisect_right(self.starts, start)
        return self.starts[i] if i < len(self.starts) else self.m.text_end

    def body(self, start):
        """(skeleton tokens, instruction count) up to the next function start."""
        w = self.m.words()
        toks, n = [], 0
        for a in range(start, min(self.end(start), start + 0x4000), 4):
            insn = w[(a - self.m.text_start) // 4]
            if insn in (0, NOP, PACIBSP, AUTIBSP):
                continue
            n += 1
            t = token(insn)
            if t:
                toks.append(t)
        return toks, n


def string_anchors(m130, m141):
    """(1.3.0 pc, 1.4.1 pc) for every C string that each module's code references exactly once (cached)."""
    import json
    tag = "100" if "Odyssey data" in m130.path else "130"
    cache = os.path.join(ROOT, "re-work", "cache", f"string-anchors-{tag}-141.json")
    if os.path.exists(cache):
        return [tuple(x) for x in json.load(open(cache))]

    def by_string(m):
        out = {}
        for pc, tgt in m.refs():
            if not (m.ro_start <= tgt < m.ro_end):
                continue
            s = m.cstr(tgt)
            if s and len(s) >= 4:
                out.setdefault(s, []).append(pc)
        return {k: v[0] for k, v in out.items() if len(v) == 1}

    a, b = by_string(m130), by_string(m141)
    pairs = sorted((a[k], b[k]) for k in a.keys() & b.keys())
    # keep the monotonic chain (link order is preserved; a string moved between functions breaks it)
    import bisect as bs
    tails, idx, prev = [], [], [-1] * len(pairs)
    for i, (_, y) in enumerate(pairs):
        k = bs.bisect_left(tails, y)
        if k == len(tails):
            tails.append(y)
            idx.append(i)
        else:
            tails[k] = y
            idx[k] = i
        prev[i] = idx[k - 1] if k else -1
    chain, i = [], idx[-1] if idx else -1
    while i >= 0:
        chain.append(pairs[i])
        i = prev[i]
    chain.reverse()
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    json.dump(chain, open(cache, "w"))
    return chain


def drift_at(anchors, a):
    i = bisect.bisect_right([x for x, _ in anchors], a)
    if i == 0:
        return anchors[0][1] - anchors[0][0]
    if i >= len(anchors):
        return anchors[-1][1] - anchors[-1][0]
    (x0, y0), (x1, y1) = anchors[i - 1], anchors[i]
    d0, d1 = y0 - x0, y1 - x0 - (x1 - x0)
    return int(d0 + (d1 - d0) * (a - x0) / max(1, x1 - x0))


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    db = sym_db()
    anchors = sorted({(v["130"], v["141"]) for v in db.values() if "130" in v and "141" in v})
    from100 = "--from100" in args
    args = [x for x in args if x != "--from100"]
    m130, m141 = Module(M100 if from100 else M130), Module(M141)
    if from100:  # the source is 1.0.0: its own names, anchors from strings only
        byname = {v: k for k, v in m130.syms.items()}
        db = {n: {"130": byname[n]} for n in args if n in byname}
        anchors = []
    anchors = sorted(set(anchors) | set(string_anchors(m130, m141)))
    f130, f141 = Funcs(m130), Funcs(m141)
    targets = []
    exclude = "--loo" in args  # leave-one-out test: ignore the name's own 1.4.1 entry
    args = [x for x in args if x != "--loo"]
    if args[0] == "--addr":
        targets = [(a, int(a, 16), None) for a in args[1:]]
    else:
        for n in args:
            if n not in db or "130" not in db[n]:
                print(f"{n}: no @smo:130 address")
                continue
            if "141" in db[n] and not exclude:
                print(f"{n}: already mapped {db[n]['141']:#x}")
                continue
            targets.append((n, db[n]["130"], db[n].get("141")))
    for name, a130, known in targets:
        anc = [x for x in anchors if x != (a130, known)]
        guess = a130 + drift_at(anc, a130)
        best, runner = align(f130, f141, a130, guess, anc)
        if best is None:
            print(f"{name}: {a130:#x} not aligned (guess {guess:#x})")
            continue
        tag = "" if known is None else ("  OK" if best == known else f"  WRONG (is {known:#x})")
        tag += "  calls " + check_calls(m130, m141, f130, f141, a130, best, anc)
        n = f130.body(a130)[1]
        print(f"{name}\n    130 {a130:#x} ({n} insns) guess {guess:#x} -> {best:#x} ({f141.body(best)[1]} insns)"
              f" score {runner}{tag}")


def check_calls(m130, m141, f130, f141, a130, a141, anchors):
    """k/n: how many of the 1.3.0 function's calls (in order) have a 1.4.1 counterpart, in the matched function,
    landing where the anchors put the 1.3.0 callee (within 0x100). n/n = the match is right."""
    def targets(m, f, a):
        w = m.words()
        out = []
        for pc in range(a, min(f.end(a), a + 0x4000), 4):
            insn = w[(pc - m.text_start) // 4]
            if insn & 0x7C000000 == 0x14000000:
                out.append(Module.bl_target(insn, pc))
        return out

    t130, t141 = targets(m130, f130, a130), targets(m141, f141, a141)
    if not t130:
        return "-"
    ok = 0
    pool = list(t141)
    for t in t130:
        want = t + drift_at(anchors, t)
        hit = next((x for x in pool if abs(x - want) < 0x40), None)
        if hit is None and len(t130) <= 4:  # few calls: match each callee itself (thunks' targets drift more)
            got, _ = align(f130, f141, t, want, anchors, span=0x1800, extra=0x800)
            hit = got if got in pool else None
        if hit is not None:
            ok += 1
            pool.remove(hit)
    return f"{ok}/{len(t130)}"


def sim(a, b):
    (ta, na), (tb, nb) = a, b
    size = min(na, nb) / max(na, nb, 1)
    score = 0.0
    if ta == tb:
        score += 2.0 if ta else 0.5
    elif ta and tb:
        score += 2.0 * difflib.SequenceMatcher(None, ta, tb, autojunk=False).quick_ratio() - 1.0
    else:
        score -= 1.0
    score += 2.0 * size - 1.0
    return score


def align(f130, f141, a130, guess, anchors, span=0x2400, extra=0x1800):
    """Local alignment (Smith-Waterman) of the 1.3.0 functions around a130 against the 1.4.1 functions around guess;
    link order is the same, so the best alignment pairs the target with its counterpart. Returns (addr, margin):
    margin = how much worse the best alignment that pairs the target differently is."""
    i0 = bisect.bisect_left(f130.starts, a130 - span)
    i1 = bisect.bisect_right(f130.starts, a130 + span)
    A = f130.starts[i0:i1]
    if a130 not in A:
        A = sorted(set(A) | {a130})
    j0 = bisect.bisect_left(f141.starts, guess - span - extra)
    j1 = bisect.bisect_right(f141.starts, guess + span + extra)
    B = f141.starts[j0:j1]
    fa = [tuple_body(f130, x) for x in A]
    fb = [tuple_body(f141, x) for x in B]
    gap = -1.0
    n, m = len(A), len(B)
    H = [[0.0] * (m + 1) for _ in range(n + 1)]
    P = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(1, n + 1):
        Hi, Hp, Pi = H[i], H[i - 1], P[i]
        for j in range(1, m + 1):
            d = Hp[j - 1] + sim(fa[i - 1], fb[j - 1])
            u = Hp[j] + gap
            l = Hi[j - 1] + gap
            v = max(0.0, d, u, l)
            Hi[j] = v
            Pi[j] = 1 if v == d and v > 0 else 2 if v == u and v > 0 else 3 if v == l and v > 0 else 0
    # trace back from the best cell
    bi, bj, bv = 0, 0, -1
    for i in range(n + 1):
        for j in range(m + 1):
            if H[i][j] > bv:
                bi, bj, bv = i, j, H[i][j]
    i, j = bi, bj
    pairs = {}
    while i > 0 and j > 0 and P[i][j]:
        if P[i][j] == 1:
            pairs[A[i - 1]] = B[j - 1]
            i, j = i - 1, j - 1
        elif P[i][j] == 2:
            i -= 1
        else:
            j -= 1
    return pairs.get(a130), f"{bv:.0f}/{len(pairs)}"


_cache = {}


def tuple_body(f, a):
    key = (id(f), a)
    if key not in _cache:
        toks, n = f.body(a)
        _cache[key] = (tuple(toks), n)
    return _cache[key]


if __name__ == "__main__":
    main()
