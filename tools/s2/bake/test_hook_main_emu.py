# Emulates every stub make_hook_main.py bakes into main and sdk for the built BTT subsdk1 (needs: pip install unicorn).
# Per hook: A) no table (rtld left main's glslcGetVersion GOT entry null) -> runs unhooked,
#           B) table -> reaches the hook with args/LR/SP intact + orig slot stored,
#           C) orig path == the stock first instruction.
# main and sdk are mapped at different bases; sdk's GOT entry for nnMain is filled as rtld would (main + nnMain), so
# the sdk dispatcher's way to main's table is exercised too.
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_hook_main as m
from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, arm64_const
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X30

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, 'Odyssey data')
names = m.subsdk_hooks(os.path.join(ROOT, 'BTT-Studio-Skybox-Build/build/exefs/subsdk1'))
patched, report, info, got = m.build(D, names)
_, link = m.main_table(D)

def stock(mod):
    segs = m.load_nso(open(os.path.join(D, mod), 'rb').read())
    if mod == 'main':
        for addr, o, n in m.PATCHES:
            struct.pack_into('<I', segs[0][1], addr - segs[0][0], n)
    return m.image(segs)

imgs = {mod: (m.image(m.load_nso(patched[mod])), stock(mod)) for mod in patched}
sdk_link_got = m.got_entry(imgs['sdk'][1], m.SDK_LINK_SYMBOL) if 'sdk' in imgs else None
BASE = {'main': 0x8000000000, 'sdk': 0x8800000000}
SCR, STACK, TABLE, HOOK, LR = 0x9400000000, 0x9000000000, 0x9100000000, 0x9200000000, 0x9300000000
XR = lambda i: getattr(arm64_const, f'UC_ARM64_REG_X{i}')  # noqa: E731

def emu(which, table_entries):
    """which: 'patched' or 'stock' image for every module."""
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for mod, (p, s) in imgs.items():
        img = p if which == 'patched' else s
        u.mem_map(BASE[mod], (len(img) + 0xFFFF) & ~0xFFFF)
        u.mem_write(BASE[mod], bytes(img))
    for a, size in ((STACK - 0x100000, 0x200000), (TABLE, 0x10000), (HOOK, 0x1000), (LR, 0x1000), (SCR, 0x20000)):
        u.mem_map(a, size)
    if 'sdk' in imgs:  # rtld: sdk's GOT[nnMain] = &main.nnMain
        u.mem_write(BASE['sdk'] + sdk_link_got, struct.pack('<Q', BASE['main'] + link))
    if table_entries is None:
        u.mem_write(BASE['main'] + got, struct.pack('<Q', 0))
    else:
        blob = struct.pack('<Q', len(table_entries)) + b''.join(struct.pack('<IIQQ', h, 0, hk, sl) for h, hk, sl in table_entries)
        u.mem_write(TABLE, blob)
        u.mem_write(BASE['main'] + got, struct.pack('<Q', TABLE))
    for i in range(29):
        u.reg_write(XR(i), SCR + 0x800 * i + 0x400)
    u.reg_write(UC_ARM64_REG_SP, STACK); u.reg_write(XR(29), STACK + 0x40); u.reg_write(UC_ARM64_REG_X30, LR)
    return u

def regs(u):
    return [u.reg_read(XR(i)) for i in range(29)] + [u.reg_read(UC_ARM64_REG_SP)]

def run_until(u, start, stops, limit=64):
    hit = {}
    def cb(uc, addr, size, _):
        if addr in stops:
            hit['pc'] = addr; uc.emu_stop()
    h = u.hook_add(UC_HOOK_CODE, cb)
    try:
        u.emu_start(start, 0, count=limit)
    except UcError as e:
        hit['err'] = str(e)
    u.hook_del(h)
    return hit

OK_CLOBBER = {9, 10, 11, 16, 17}
bad = 0
for mod, name, r in report:
    if not r.startswith('hooked'):
        print(f'---  {mod:5s} {r} {name[:60]}')
        continue
    site, stub = (int(x, 16) for x in __import__("re").findall(r"0x[0-9a-f]+", r)[:2])
    B = BASE[mod]; h = m.fnv1a32(name)
    u0 = emu('stock', None); u0.emu_start(B + site, 0, count=1)
    ref_pc, ref = u0.reg_read(UC_ARM64_REG_PC), regs(u0)
    ua = emu('patched', None); ra = run_until(ua, B + site, {ref_pc, B + site + 4})
    okA = ra.get('pc') == ref_pc and not [i for i, (a, b) in enumerate(zip(regs(ua), ref)) if a != b and i not in OK_CLOBBER]
    slot = TABLE + 0x8000
    ub = emu('patched', [(h ^ 0x5A5A, HOOK + 0x100, TABLE + 0x8100), (h, HOOK, slot)])
    rb = run_until(ub, B + site, {HOOK, HOOK + 0x100})
    args = all(ub.reg_read(XR(i)) == SCR + 0x800 * i + 0x400 for i in range(8)) \
        and ub.reg_read(UC_ARM64_REG_X30) == LR and ub.reg_read(UC_ARM64_REG_SP) == STACK
    stored = struct.unpack('<Q', ub.mem_read(slot, 8))[0]
    okB = rb.get('pc') == HOOK and args and stored == B + stub + 16
    uc_ = emu('patched', None); rc = run_until(uc_, stored or B + stub + 16, {ref_pc})
    okC = rc.get('pc') == ref_pc and not [i for i, (a, b) in enumerate(zip(regs(uc_), ref)) if a != b and i not in OK_CLOBBER]
    ok = okA and okB and okC
    bad += not ok
    print(f"{'OK ' if ok else 'BAD'} A={okA:d} B={okB:d} C={okC:d} {mod:5s} {name[:70]}")
print('all good' if not bad else f'{bad} BAD')
