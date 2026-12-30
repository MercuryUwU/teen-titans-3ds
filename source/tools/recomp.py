#!/usr/bin/env python3
"""recomp.py ROM OUTDIR ENTRIES : translates a GBA game's Thumb and ARM code to C.
ENTRIES lines: "8001235" (hex, bit 0 = Thumb) code starts there; "copy RAM ROMOFFSET LEN" (hex) code that runs in the fast RAM;
"smc RAM shift" / "smc RAM cond": an instruction whose shift amount, or whose condition (PL or MI), the game patches;
"var RAM LEN" bytes inside such a copy that the game changes (variables between the code).
"""
import sys, os, re, struct, zlib, bisect
rom = open(sys.argv[1], 'rb').read(); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
N = len(rom); NFILES = 48
M32 = 0xFFFFFFFF
copies = []; seeds = []; varis = []; smc = {}
for l in open(sys.argv[3]):
    p = l.split('#')[0].split()
    if not p: continue
    if p[0] == 'var': varis.append((int(p[1], 16), int(p[1], 16) + int(p[2], 16)))
    elif p[0] == 'smc': smc[int(p[1], 16)] = p[2]; varis.append((int(p[1], 16), int(p[1], 16) + 4))
    elif p[0] == 'copy': copies.append(tuple(int(x, 16) for x in p[1:4]))
    else: seeds.append(int(p[0], 16))
# a code address: space << 32 | address | thumb.  space 0 = ROM, k = copies[k - 1]
def off(k, n=2):
    s = k >> 32; a = k & 0xFFFFFFFE
    if s == 0: o = a - 0x8000000; return o if 0 <= o and o + n <= N else None
    r, ro, ln = copies[s - 1]; o = a - r
    return ro + o if 0 <= o and o + n <= ln else None
def r16(k): o = off(k); return None if o is None else rom[o] | rom[o + 1] << 8
def r32(k): o = off(k & ~3, 4); return None if o is None else struct.unpack_from('<I', rom, o)[0]
def spaces(a):        # keys of address a (with the Thumb bit)
    if a >> 24 == 8: return [a] if (a & 0xFFFFFF) < N and (a >> 23) == 0x10 else []
    return [(i + 1) << 32 | a for i, (r, o, l) in enumerate(copies) if r <= (a & ~1) < r + l]
def sx(v, b): return (v & (1 << b) - 1) - ((v & 1 << b - 1) << 1)
AL = 0xE0000000
def t2a(o):
    rd = o & 7; rs = o >> 3 & 7; rn = o >> 6 & 7; r8 = o >> 8 & 7; h = o >> 12
    if h < 2:
        if o >> 11 != 3: return AL | 0x01B00000 | rd << 12 | (o >> 6 & 31) << 7 | (o >> 11 & 3) << 5 | rs
        return AL | (0x500000 if o >> 9 & 1 else 0x900000) | (o >> 10 & 1) << 25 | rs << 16 | rd << 12 | rn
    if h < 4:
        k = o >> 11 & 3
        return AL | (0x03B00000, 0x03500000, 0x02900000, 0x02500000)[k] | (r8 << 16 if k else 0) | (0 if k == 1 else r8 << 12) | o & 255
    if h == 4:
        if o & 0x800: return AL | 0x059F0000 | r8 << 12 | (o & 255) << 2
        if o & 0x400:
            d = rd | o >> 4 & 8; s = o >> 3 & 15; k = o >> 8 & 3
            return AL | (0x00800000 | d << 16 | d << 12 | s, 0x01500000 | d << 16 | s, 0x01A00000 | d << 12 | s, 0x012FFF10 | s)[k]
        k = o >> 6 & 15
        if k in (0, 1, 5, 6, 12, 14): return AL | {0: 0x100000, 1: 0x300000, 5: 0xB00000, 6: 0xD00000, 12: 0x1900000, 14: 0x1D00000}[k] | rd << 16 | rd << 12 | rs
        if k in (2, 3, 4, 7): return AL | 0x01B00010 | {2: 0, 3: 1, 4: 2, 7: 3}[k] << 5 | rd << 12 | rs << 8 | rd
        if k in (8, 10, 11): return AL | {8: 0x1100000, 10: 0x1500000, 11: 0x1700000}[k] | rd << 16 | rs
        if k == 9: return AL | 0x02700000 | rs << 16 | rd << 12
        if k == 13: return AL | 0x00100090 | rd << 16 | rd << 8 | rs
        return AL | 0x01F00000 | rd << 12 | rs
    if h == 5: return AL | (0x07800000, 0x018000B0, 0x07C00000, 0x019000D0, 0x07900000, 0x019000B0, 0x07D00000, 0x019000F0)[o >> 9 & 7] | rs << 16 | rd << 12 | rn
    L = o & 0x800
    if h == 6: return AL | (0x05900000 if L else 0x05800000) | rs << 16 | rd << 12 | (o >> 6 & 31) << 2
    if h == 7: return AL | (0x05D00000 if L else 0x05C00000) | rs << 16 | rd << 12 | (o >> 6 & 31)
    if h == 8: i = (o >> 6 & 31) << 1; return AL | (0x01D000B0 if L else 0x01C000B0) | rs << 16 | rd << 12 | (i & 0xF0) << 4 | i & 15
    if h == 9: return AL | (0x059D0000 if L else 0x058D0000) | r8 << 12 | (o & 255) << 2
    if h == 10: return AL | 0x02800F00 | (13 if L else 15) << 16 | r8 << 12 | o & 255
    if h == 11:
        if o & 0xF00 == 0: return AL | (0x024DDF00 if o & 0x80 else 0x028DDF00) | o & 127
        if o & 0xF600 == 0xB400 and o & 0x1FF: return AL | (0x08BD0000 | o & 255 | (o >> 8 & 1) << 15 if L else 0x092D0000 | o & 255 | (o >> 8 & 1) << 14)
        return None
    if h == 12: return AL | (0x08B00000 if L else 0x08A00000) | r8 << 16 | o & 255 if o & 255 else None
def pop(x): return bin(x).count('1')
def cost(o, a, t):    # the same as cost_of in runtime/cpu.c
    reg = a >> 24; k = 1 if reg == 3 else (3 if t else 6) if reg == 2 else (2 if t else 4)
    if t:
        h = o >> 12
        if h in (13, 14, 15): return k + 2
        if h in (5, 6, 7, 8, 9) or (h == 4 and o & 0x800): return k + (2 if h == 4 or (h == 5 and o & 0xE00 >= 0x600) or (h > 5 and o & 0x800) else 1)
        if h == 12 or (h == 11 and o & 0x400): return k + 1 + pop(o & (0xFF if h == 12 else 0x1FF))
        if o & 0xFFC0 == 0x4340: return k + 2
        return k
    if o & 0x0E000000 == 0x0A000000: return k + 2
    if o & 0x0C000000 == 0x04000000: return k + (2 if o & 0x100000 else 1)
    if o & 0x0E000000 == 0x08000000: return k + 1 + pop(o & 0xFFFF)
    if o & 0x0E000090 == 0x90: return k + 2
    return k

class I: __slots__ = ('k', 'n', 'raw', 'arm', 'kind', 'tgt', 'cond', 'cost', 'fall')
# kinds: op (goes on), b (jump, maybe conditional), bl, dyn (computed jump, maybe conditional), one (run by the interpreter), bad
def decode(k):
    t = k & 1; a = k & 0xFFFFFFFE; i = I(); i.k = k; i.tgt = None; i.cond = 14; i.fall = True; i.arm = None
    w = r16(k)
    if w is None: return None
    if t:
        i.n = 2; i.raw = w; i.cost = cost(w, a, 1); h = w >> 12; i.kind = 'op'
        if h == 13:
            c = w >> 8 & 15
            if c == 15: i.kind = 'one'
            elif c == 14: return None
            else: i.kind = 'b'; i.cond = c; i.tgt = (k & ~M32) | (a + 4 + sx(w, 8) * 2 | 1)
            return i
        if h == 14:
            if w & 0x800: return None
            i.kind = 'b'; i.fall = False; i.tgt = (k & ~M32) | (a + 4 + sx(w, 11) * 2 | 1); return i
        if h == 15:
            w2 = r16(k + 2)
            if w & 0x800: i.kind = 'one'; i.fall = False; return i
            if w2 is None or w2 >> 11 != 31: return None
            i.n = 4; i.raw = w | w2 << 16; i.cost += cost(w2, a, 1); i.kind = 'bl'; i.tgt = (a + 4 + (sx(w, 11) << 12) + ((w2 & 0x7FF) << 1)) & M32 | 1; return i
        i.arm = o = t2a(w)
        if o is None: return None
    else:
        o = r32(k)
        if o is None: return None
        i.n = 4; i.raw = i.arm = o; i.cost = cost(o, a, 0); i.kind = 'op'
        if o >> 28 == 15: return None
        i.cond = o >> 28; g = o >> 25 & 7
        if g == 5:
            d = (a + 8 + sx(o, 24) * 4) & M32
            if o >> 24 & 1: i.kind = 'bl'; i.tgt = d
            else: i.kind = 'b'; i.tgt = (k & ~M32) | d; i.fall = i.cond != 14
            return i
        if g == 7 or g == 6: i.kind = 'one'; return (i if g == 7 and o >> 24 & 1 else None)
        if g == 3 and o & 16: return None
        if g == 0 and (o & 0x90) == 0x90 and not o >> 5 & 3 and o >> 24 & 1: i.kind = 'one'; return i
        if g in (0, 1) and not o >> 20 & 1 and 8 <= (o >> 21 & 15) <= 11 and (g == 1 or (o & 0x90) != 0x90) and o & 0x0FFFFFF0 != 0x012FFF10:
            if o & 0x0FBF0FFF == 0x010F0000 or o & 0x0DB0F000 == 0x0120F000: i.kind = 'one'; return i
            return None
        if g == 4 and (o >> 22 & 1 or not o & 0xFFFF): i.kind = 'one'; i.fall = not (o >> 20 & 1 and o >> 15 & 1); return i
    # computed jumps
    g = o >> 25 & 7; rd = o >> 12 & 15; dyn = False
    if o & 0x0FFFFFF0 == 0x012FFF10: dyn = True
    elif g in (0, 1):
        if not (g == 0 and (o & 0x90) == 0x90) and rd == 15 and not 8 <= (o >> 21 & 15) <= 11:
            if o >> 20 & 1: i.kind = 'one'; i.fall = i.cond != 14; return i
            dyn = True
    elif g in (2, 3) and o >> 20 & 1 and rd == 15: dyn = True
    elif g == 4 and o >> 20 & 1 and o >> 15 & 1: dyn = True
    if dyn: i.kind = 'dyn'; i.fall = i.cond != 14
    return i

code = {}; entries = set(); calls = set(); leaders = set(); work = []
def entry(a, call=False):
    for k in (spaces(a) if a >> 32 == 0 else [a]):
        if call: calls.add(k)
        if k not in entries: entries.add(k); leaders.add(k); work.append(k)
def table_targets(k, i):        # jump tables: "ldr rX, [table + index * 4]; mov pc, rX"
    if k >> 32 or not k & 1: return
    a = k & ~1
    for back in range(2, 24, 2):  # the literal that points at the table right behind the jump
        w = r16(k - back)
        if w is not None and w >> 11 == 9:
            lit = r32(((a - back + 4) & ~3) + (w & 255) * 4)
            if lit is None or not a < lit <= a + 0x40 or lit & 3: continue
            p = lit; lo = 1 << 40
            while p < min(lo, lit + 2048):
                v = r32(p)
                if v is None or not (a - 0x1000 < v < a + 0x8000): break
                entry(v | 1); p += 4
                if v & ~1 > a: lo = min(lo, v & ~1)
            return
def trace():
    while work:
        k = work.pop()
        while True:
            if k in code: break
            i = decode(k)
            if i is None: break
            code[k] = i; nx = k + i.n
            if i.kind == 'b':
                if off(i.tgt) is not None: leaders.add(i.tgt); (work.append(i.tgt) if i.tgt not in code else None)
                if not i.fall: break
                leaders.add(nx)
            elif i.kind == 'bl':
                entry(i.tgt, True); entry(nx); break
            elif i.kind == 'one':
                if i.fall: entry(nx)
                break
            elif i.kind == 'dyn':
                table_targets(k, i)
                if not i.fall: break
                leaders.add(nx)
            k = nx
entry(0x8000000, True)
for s in seeds: entry(s)
trace()
if not copies or True:          # functions only reached through pointers
    code_hi = max([a & 0x7FFFFF for a in code if a >> 32 == 0] + [0]) + 0x20000
    for o in range(0, N - 3, 4):
        w = rom[o] | rom[o + 1] << 8 | rom[o + 2] << 16 | rom[o + 3] << 24
        if w >> 23 == 0x10 and w & 1 and w & 0x7FFFFF < code_hi:
            h = r16(w)
            if h is not None and h & 0xFF00 == 0xB500 or w in calls: entry(w, True)
    trace()
sys.stderr.write('instructions %d entries %d\n' % (len(code), len(entries)))

# ------------------------------------------------------------------ blocks and functions
for k in list(leaders):
    if k not in code: leaders.discard(k); entries.discard(k); calls.discard(k)
blocks = {}
for k in leaders:
    b = []; p = k
    while True:
        i = code.get(p)
        if i is None: break
        b.append(i); p += i.n
        if i.kind != 'op' or p in leaders: break
    blocks[k] = b
par = {k: k for k in blocks}
def find(x):
    while par[x] != x: par[x] = par[par[x]]; x = par[x]
    return x
def joins(b):
    l = b[-1]; nx = l.k + l.n; r = []
    if l.kind == 'b': r.append(l.tgt)
    if l.fall and l.kind != 'bl' or l.kind == 'op': r.append(nx)
    if l.kind == 'bl': r.append(nx)
    return [x for x in r if x in blocks]
for k, b in blocks.items():
    for x in joins(b):
        if x in calls: continue
        par[find(x)] = find(k)
funcs = {}
for k in blocks: funcs.setdefault(find(k), []).append(k)
flist = []
for f in funcs.values(): f.sort(); flist.append(f)
flist.sort()
infn = {k: n for n, f in enumerate(flist) for k in f}

# ------------------------------------------------------------------ C
CC = ['z == 0', 'z != 0', 'c', '!c', '(s32)n < 0', '(s32)n >= 0', 'v', '!v', '(c && z != 0)', '(!c || z == 0)', '(n >> 31) == v', '(n >> 31) != v', '(z != 0 && (n >> 31) == v)', '(z == 0 || (n >> 31) != v)']
def cctext(i):
    if i.k >> 32 and smc.get(i.k & 0xFFFFFFFE) == 'cond': return '((IW8(0x%Xu) >> 4 & 1) ? (s32)n >= 0 : (s32)n < 0)' % ((i.k & 0xFFFFFFFE) + 3)
CMP = ['fa == fb', 'fa != fb', 'fa >= fb', 'fa < fb', None, None, None, None, 'fa > fb', 'fa <= fb', '(s32)fa >= (s32)fb', '(s32)fa < (s32)fb', '(s32)fa > (s32)fb', '(s32)fa <= (s32)fb']
class E:
    def __init__(s, sp): s.L = []; s.con = {}; s.cmp = False; s.sp = sp
    def w(s, t): s.L.append(t)
    def cond(s, c): return CMP[c] if s.cmp and CMP[c] else CC[c]
    def setr(s, r, e, con=None):
        if con is not None: con &= M32; s.con[r] = con; s.w('r%d = 0x%Xu;' % (r, con))
        else: s.con.pop(r, None); s.w('r%d = %s;' % (r, e))
def lit(e, a):
    k = e.sp << 32 | a
    if e.sp: used_lit.append(a)
    return k
def load(e, size, sgn, base, add, addc):      # C text of the value; base register, offset text, offset constant or None
    con = None
    if addc is not None and base in e.con: con = (e.con[base] + addc) & M32
    if con is not None:
        reg = con >> 24; al = con & (size - 1)
        if not al:
            if reg == 8 or e.sp and off(e.sp << 32 | con, size) is not None and con in fixed_lits:
                v = {1: lambda: rom[off(con, 1) or 0], 2: lambda: r16(con), 4: lambda: r32(con)}[size]() if reg == 8 and off(con, size) is not None else None
                if v is not None: return '0x%Xu' % ((sx(v, size * 8) if sgn else v) & M32), (sx(v, size * 8) if sgn else v) & M32
            if reg in (2, 3): return ('(u32)(s32)(s%d)' % (size * 8) if sgn else '') + ('IW' if reg == 3 else 'EW') + '%d(0x%Xu)' % (size * 8, con), None
        t = '0x%Xu' % con
    else: t = add
    if base == 13 and not (size > 1 and addc is not None and addc & (size - 1)):
        return ('(u32)(s32)(s%d)' % (size * 8) if sgn else '') + 'IW%d(%s)' % (size * 8, t), None
    return ('mrs%d(%s)' if sgn else 'mr%d(%s)') % (size * 8, t), None
def store(e, size, base, add, addc, val):
    con = (e.con[base] + addc) & M32 if addc is not None and base in e.con else None
    t = '0x%Xu' % con if con is not None else add
    if con is not None and con >> 24 in (2, 3): e.w('%s%d(%s) = %s%s;' % ('IW' if con >> 24 == 3 else 'EW', size * 8, t, '(u%d)' % (size * 8) if size < 4 else '', val))
    elif base == 13: e.w('IW%d(%s) = %s%s;' % (size * 8, t, '(u%d)' % (size * 8) if size < 4 else '', val))
    else: e.w('mw%d(%s, %s);' % (size * 8, t, val))
def op(e, i):        # one instruction without its condition; returns C text of the target for computed jumps
    o = i.arm; t = i.k & 1; pc = i.k & 0xFFFFFFFE; P = pc + (4 if t else 8)
    g = o >> 25 & 7; rd = o >> 12 & 15; rn = o >> 16 & 15; rm = o & 15
    R = lambda r: '0x%Xu' % P if r == 15 else 'r%d' % r
    Cn = lambda r: P if r == 15 else e.con.get(r)
    if o & 0x0FFFFFF0 == 0x012FFF10: return 'bx(%s)' % R(rm)
    if g == 0 and o & 0x90 == 0x90:
        k = o >> 5 & 3
        if not k:
            rs = o >> 8 & 15
            if o >> 23 & 1:
                ty = '(s64)(s32)' if o >> 22 & 1 else '(u64)'
                e.w('{ u64 q = (u64)(%sr%d * %sr%d)%s;' % (ty, rm, ty, rs, ' + ((u64)r%d << 32 | r%d)' % (rn, rd) if o >> 21 & 1 else ''))
                e.setr(rd, '(u32)q'); e.setr(rn, '(u32)(q >> 32)'); e.w('}')
                if o >> 20 & 1: e.w('n = r%d; z = r%d | r%d;' % (rn, rn, rd)); e.cmp = False
            else:
                e.setr(rn, 'r%d * r%d%s' % (rm, rs, ' + r%d' % rd if o >> 21 & 1 else ''))
                if o >> 20 & 1: e.w('n = z = r%d;' % rn); e.cmp = False
            return
        imm = o >> 4 & 0xF0 | rm if o >> 22 & 1 else None; L = o >> 20 & 1; size = 1 if k == 2 else 2; sg = k > 1
        return mem(e, o, R, rn, rd, imm, None if imm is not None else 'r%d' % rm, L, size, sg, P, t)
    if g in (0, 1):
        opc = o >> 21 & 15; S = o >> 20 & 1; logic = opc in (0, 1, 8, 9, 12, 13, 14, 15); cy = None; bc = None
        if g == 1:
            q = o >> 7 & 30; bc = o & 255
            if q: bc = (bc >> q | bc << 32 - q) & M32; cy = '%d' % (bc >> 31)
            b = '0x%Xu' % bc
        else:
            ty = o >> 5 & 3; v = R(rm)
            if o & 16:
                if rm == 15: v = '0x%Xu' % (P + 4)
                e.w('{ u32 s = r%d & 255, x = %s;' % (o >> 8 & 15, v))
                b = ('(s < 32 ? x << s : 0)', '(s < 32 ? x >> s : 0)', '(u32)((s32)x >> (s < 32 ? s : 31))', 'ror32(x, s)')[ty]
                cy = '(s ? %s : c)' % ('(s <= 32 ? x >> (32 - s) & 1 : 0)', '(s <= 32 ? x >> (s - 1) & 1 : 0)', '(s < 32 ? x >> (s - 1) & 1 : x >> 31)', 'ror32(x, s) >> 31')[ty]
                if S and logic: e.w('u32 y = %s, k = %s;' % (b, cy)); b = 'y'; cy = 'k'
                else: e.w('u32 y = %s;' % b); b = 'y'
            else:
                q = o >> 7 & 31
                if ty == 0: b = '(%s << %d)' % (v, q) if q else v; cy = '%s >> %d & 1' % (v, 32 - q) if q else None; bc = Cn(rm); bc = None if bc is None else bc << q & M32
                elif ty == 1 and smc.get(pc) == 'shift' and e.sp: b = '(%s >> (IW32(0x%Xu) >> 7 & 31))' % (v, pc)
                elif ty == 1: b = '(%s >> %d)' % (v, q) if q else '0u'; cy = '%s >> %d%s' % (v, (q or 32) - 1, ' & 1' if q else '')
                elif ty == 2: b = '(u32)((s32)%s >> %d)' % (v, q or 31); cy = '%s >> %d & 1' % (v, (q or 32) - 1)
                elif q: b = 'ror32(%s, %d)' % (v, q); cy = '%s >> %d & 1' % (v, q - 1)
                else: b = '(%s >> 1 | c << 31)' % v; cy = '%s & 1' % v
        a = R(rn); ac = Cn(rn)
        if rn == 15 and t and g == 1: ac = P & ~3; a = '0x%Xu' % ac
        if rn == 15 and g == 0 and o & 16: ac = None; a = '0x%Xu' % (P + 4)
        ex = {0: '%s & %s', 8: '%s & %s', 1: '%s ^ %s', 9: '%s ^ %s', 12: '%s | %s', 14: '%s & ~%s', 4: '%s + %s', 11: '%s + %s', 2: '%s - %s', 10: '%s - %s', 5: '%s + %s + c', 6: '%s - %s - !c'}
        con = None
        if ac is not None and bc is not None and opc in (2, 4, 12): con = {2: ac - bc, 4: ac + bc, 12: ac | bc}[opc]
        if opc == 13: con = bc
        if opc == 15 and bc is not None: con = ~bc
        if opc == 13: x = b
        elif opc == 15: x = '~' + b
        elif opc == 3: x = '%s - %s' % (b, a)
        elif opc == 7: x = '%s - %s - !c' % (b, a)
        else: x = ex[opc] % (a, b)
        test = 8 <= opc <= 11; ret = None
        if not S:
            if rd == 15: ret = ('((%s) | 1)' if t else '((%s) & ~3u)') % x
            else: e.setr(rd, x, con)
        elif logic:
            cs = cy is not None
            if cs: e.w('{ u32 kk = %s;' % cy)
            if test: e.w('n = z = %s;' % x)
            else: e.setr(rd, x, con); e.w('n = z = r%d;' % rd)
            if cs: e.w('c = kk; }')
            e.cmp = False
        else:
            if opc in (2, 10, 3):
                p, q = (b, a) if opc == 3 else (a, b)
                e.w('fa = %s; fb = %s; n = z = fa - fb; c = fa >= fb; v = ((fa ^ fb) & (fa ^ n)) >> 31;' % (p, q)); e.cmp = True
            elif opc in (4, 11): e.w('fa = %s; fb = %s; n = z = fa + fb; c = n < fa; v = (~(fa ^ fb) & (fa ^ n)) >> 31;' % (a, b)); e.cmp = False
            else:
                p, q = (b, a) if opc == 7 else (a, b); q = q if opc == 5 else '~' + q
                e.w('{ fa = %s; fb = %s; u64 w = (u64)fa + fb + c; n = z = (u32)w; c = (u32)(w >> 32); v = (~(fa ^ fb) & (fa ^ n)) >> 31; }' % (p, q)); e.cmp = False
            if not test: e.setr(rd, 'n')
        if g == 0 and o & 16: e.w('}')
        return ret
    if g in (2, 3):
        imm = o & 0xFFF if g == 2 else None; rt = None
        if g == 3:
            q = o >> 7 & 31; ty = o >> 5 & 3; v = 'r%d' % rm
            rt = ('(%s << %d)' % (v, q) if q else v, '(%s >> %d)' % (v, q) if q else '0u', '(u32)((s32)%s >> %d)' % (v, q or 31), 'ror32(%s, %d)' % (v, q) if q else '(%s >> 1 | c << 31)' % v)[ty]
        return mem(e, o, R, rn, rd, imm, rt, o >> 20 & 1, 1 if o >> 22 & 1 else 4, False, P, t)
    # LDM, STM
    l = o & 0xFFFF; n = pop(l) * 4; up = o >> 23 & 1; pre = o >> 24 & 1; wb = o >> 21 & 1; L = o >> 20 & 1; regs = [r for r in range(16) if l >> r & 1]
    st = (4 if pre else 0) if up else -n + (0 if pre else 4); end = n if up else -n; ret = None
    e.con.pop(rn, None) if wb else None
    if rn == 13:
        e.w('{ u32 a = r13 + 0x%Xu;' % (st & M32)); A = lambda j: 'IW32(a%s)' % (' + %d' % (j * 4) if j else '')
        if L:
            if wb: e.w('r13 += 0x%Xu;' % (end & M32))
            for j, r in enumerate(regs):
                if r == 15: ret = 'tp'; e.w('tp = IW32(a + %d) %s;' % (j * 4, '| 1' if t else '& ~3u'))
                else: e.setr(r, A(j))
        else:
            for j, r in enumerate(regs): e.w('%s = %s;' % (A(j), '0x%Xu' % (P + 4) if r == 15 else 'r%d' % r if r != 13 or not wb or r == regs[0] else 'r13 + 0x%Xu' % (end & M32)))
            if wb: e.w('r13 += 0x%Xu;' % (end & M32))
        e.w('}'); return ret
    e.w('{ u32 a = (r%d + 0x%Xu) & ~3u, b = r%d + 0x%Xu;' % (rn, st & M32, rn, end & M32))
    if L:
        if len(regs) > 2 and 15 not in regs:        # from RAM or ROM in one go
            e.w('if (a >> 28 == 0 && g_map[a >> 24].p && (a & 0x7FFF) < 0x%X) { const u32 *p = (const u32 *)(const void *)(g_map[a >> 24].p + (a & g_map[a >> 24].mask));' % (0x8000 - n))
            if wb: e.w('r%d = b;' % rn)
            for j, r in enumerate(regs): e.setr(r, 'p[%d]' % j)
            e.w('} else {')
            if wb: e.w('r%d = b;' % rn)
            for j, r in enumerate(regs): e.setr(r, 'mr32(a + %d)' % (j * 4))
            e.w('}')
        else:
            if wb: e.w('r%d = b;' % rn)
            for j, r in enumerate(regs):
                if r == 15: ret = 'tp'; e.w('tp = mr32(a + %d) %s;' % (j * 4, '| 1' if t else '& ~3u'))
                else: e.setr(r, 'mr32(a + %d)' % (j * 4))
    else:
        for j, r in enumerate(regs): e.w('mw32(a + %d, %s);' % (j * 4, '0x%Xu' % (P + 4) if r == 15 else 'r%d' % r if r != rn or not wb or r == regs[0] else 'b'))
        if wb: e.w('r%d = b;' % rn)
    e.w('(void)b; }'); return ret
def mem(e, o, R, rn, rd, imm, rt, L, size, sg, P, t):
    up = o >> 23 & 1; pre = o >> 24 & 1; wb = not pre or o >> 21 & 1; ret = None
    if imm is not None and not up: imm = -imm
    if rn == 15:
        a = (P & ~3) + (imm or 0)
        if L and imm is not None and size == 4 and rd != 15:
            if e.sp and any(p < a + 4 and a < q for p, q in varis): e.setr(rd, 'IW32(0x%Xu)' % a); return
            v = r32(lit(e, a))
            if v is not None: e.setr(rd, None, v); return
        base = '0x%Xu' % (P & ~3)
    else: base = 'r%d' % rn
    if imm is not None: add = base + (' + 0x%Xu' % (imm & M32) if imm else '')
    else: add = '%s %s %s' % (base, '+' if up else '-', rt)
    if imm is None and pre and rt in ('r%d' % x for x in range(15)) and up and e.con.get(int(rt[1:])) is not None and rn not in e.con and False: pass
    ea, ec = (add, imm) if pre else (base, 0)
    if L:
        v, con = load(e, size, sg, rn, ea, ec)
        if rd == 15: e.w('tp = %s %s;' % (v, '| 1' if t else '& ~3u')); ret = 'tp'
        if wb:
            if rd != 15 and rd == rn: e.setr(rd, v, con); return
            if rd != 15: e.w('{ u32 q = %s;' % v); e.setr(rn, add); e.setr(rd, 'q'); e.w('}')
            else: e.setr(rn, add)
        elif rd != 15: e.setr(rd, v, con)
        return ret
    store(e, size, rn, ea, ec, '0x%Xu' % (P + 4) if rd == 15 else 'r%d' % rd)
    if wb: e.setr(rn, add)
fixed_lits = set()
IDLE = 0
def idle(b, k):      # a short loop on itself that only looks at memory
    global IDLE
    if b[-1].kind != 'b' or b[-1].tgt != k or len(b) > 10: return False
    wr = set(); rd1 = set()
    for i in b[:-1]:
        o = i.arm
        if i.kind != 'op' or o >> 28 != 14: return False
        g = o >> 25 & 7
        if g == 0 and o & 0x90 == 0x90:
            if not o >> 5 & 3 or not o >> 20 & 1 or not o >> 24 & 1 or o >> 21 & 1: return False
            src = [o >> 16 & 15] + ([] if o >> 22 & 1 else [o & 15]); dst = [o >> 12 & 15]
        elif g in (0, 1):
            src = ([] if o >> 21 & 15 in (13, 15) else [o >> 16 & 15]) + ([o & 15] + ([o >> 8 & 15] if o & 16 else []) if g == 0 else []); dst = [] if 8 <= (o >> 21 & 15) <= 11 else [o >> 12 & 15]
            if o >> 21 & 15 in (5, 6, 7): return False
        elif g in (2, 3):
            if not o >> 20 & 1 or not o >> 24 & 1 or o >> 21 & 1: return False
            src = [o >> 16 & 15] + ([o & 15] if g == 3 else []); dst = [o >> 12 & 15]
        else: return False
        rd1 |= {s for s in src if s not in wr}; wr |= set(dst)
    if rd1 & wr: return False
    IDLE += 1
    return True
segs = []; rngs = []
fninfo = []
files = [[] for _ in range(NFILES)]; sizes = [0] * NFILES
rx = re.compile(r'\br(\d+)\b'); rxw = re.compile(r'\br(\d+) (?:\+|)= ')
for fn, ks in enumerate(flist):
    inn = set(ks); used_lit = []; body = []; one = False
    back = set()
    for k in ks:
        l = blocks[k][-1]
        if l.kind == 'b' and l.tgt in inn and l.tgt <= k: back.add(l.tgt)
    entries |= back             # a loop can be left there for an interrupt, and is entered there again
    name = 'f%d_%X' % (fn + 1, ks[0] & M32)
    lab = lambda k: 'L%X' % (k & M32)
    def go(k):
        if k in inn: return 'goto %s;' % lab(k)
        return '{ pc = 0x%Xu; goto out; }' % (k & M32)
    for n, k in enumerate(ks):
        b = blocks[k]; e = E(k >> 32); chk = k in entries or k in back; cst = sum(i.cost for i in b)
        body.append('%s:%s C.left -= %d;' % (lab(k), ' if (C.left <= 0) { pc = 0x%Xu; goto out; }' % (k & M32) if chk else '', cst))
        segs.append((k, cst, chk, b))
        for i in b:
            nx = i.k + i.n; pcn = i.k & M32
            if i.kind == 'op':
                if i.cond != 14:
                    e.w('if (%s) {' % e.cond(i.cond)); sv = dict(e.con); cm = e.cmp; op(e, i); e.w('}')
                    e.con = {r: v for r, v in sv.items() if e.con.get(r) == v}; e.cmp = cm and not i.arm >> 20 & 1 if i.arm >> 26 & 3 == 0 else cm
                else: op(e, i)
            elif i.kind == 'b':
                if k == i.tgt and idle(b, k): e.w(('if (%s) ' % e.cond(i.cond) if i.cond != 14 else '') + '{ if (C.left > 0 && !g_noidle) C.left = 0; goto %s; }' % lab(k))
                elif i.cond != 14: e.w('if (%s) %s' % (e.cond(i.cond), go(i.tgt)))
                else: e.w(go(i.tgt))
            elif i.kind == 'bl':
                q = '{ r14 = 0x%Xu; pc = 0x%Xu; goto out; }' % (nx & M32, i.tgt)
                if i.cond != 14: e.w('if (%s) %s' % (cctext(i) or e.cond(i.cond), q))
                else: e.w(q)
            elif i.kind == 'one': one = True; e.w('{ pc = 0x%Xu; one = 1; goto out; }' % pcn)
            elif i.kind == 'dyn':
                if i.cond != 14: e.w('if (%s) {' % e.cond(i.cond))
                r = op(e, i); e.w('pc = %s; goto out;' % r)
                if i.cond != 14: e.w('}')
        l = b[-1]; nx = l.k + l.n
        if l.kind == 'op' or l.kind == 'bl' and l.cond != 14 or l.kind in ('b', 'dyn') and l.fall:
            if not (n + 1 < len(ks) and ks[n + 1] == nx): e.w(go(nx))
        body += ['  ' + x for x in e.L]
    txt = '\n'.join(body)
    used = sorted({int(x) for x in rx.findall(txt)}); wr = sorted({int(x) for x in rxw.findall(txt)})
    fl = [x for x in 'nzcv' if re.search(r'\b%s\b' % x, txt)]
    ent = [k for k in ks if k in entries]
    h = ['u32 %s(u32 pc) {' % name, '  u32 %s;' % ', '.join(['r%d = C.r[%d]' % (r, r) for r in used] + ['%s = C.%s' % (x, x) for x in fl] + ['tp', 'fa', 'fb'])]
    if one: h.append('  int one = 0;')
    h.append('  (void)tp; (void)fa; (void)fb;')
    h.append('  switch (pc) { ' + ' '.join('case 0x%Xu: goto %s;' % (k & M32, lab(k)) for k in ent) + ' default: return miss(pc); }')
    tail = ['out:', '  ' + ' '.join('C.r[%d] = r%d;' % (r, r) for r in wr) + ' ' + ' '.join('C.%s = %s;' % (x, x) for x in fl)]
    tail.append('  return one ? interp_one(pc) : pc;' if one else '  return pc;'); tail.append('}')
    src = '\n'.join(h) + '\n' + txt + '\n' + '\n'.join(tail) + '\n'
    j = min(range(NFILES), key=lambda q: sizes[q]); files[j].append(src); sizes[j] += len(src)
    if ks[0] >> 32:
        sp = ks[0] >> 32; lo = ks[0] & 0xFFFFFFFE; hi = max((i.k & 0xFFFFFFFE) + i.n for k in ks for i in blocks[k]); hi = max([hi] + [a + 4 for a in used_lit]); lo = min([lo] + used_lit)
        
        a = lo; r0 = len(rngs)
        for p, q in sorted(varis) + [(hi, hi)]:
            if q <= a: continue
            if p > a: rngs.append((a, min(p, hi) - a, copies[sp - 1][1] + a - copies[sp - 1][0]))
            a = q
            if a >= hi: break
        fninfo.append((lo, len(rngs) - r0, r0, name))
    else: fninfo.append((ks[0] & 0xFFFFFFFE, 0, 0, name))
for j in range(NFILES):
    with open('%s/rc_%02d.c' % (out, j), 'w') as f:
        f.write('#include "gba.h"\n#pragma GCC diagnostic ignored "-Wunused"\n#define bx(a) ({ u32 q_ = (a); q_ & 1 ? q_ : q_ & ~3u; })\nu32 miss(u32);\n' + '\n'.join(files[j]))
nxt = [0] * (len(flist) + 1); iw = {}; pages = {}
for k in sorted(entries):
    if k not in infn: continue
    f = infn[k] + 1; a = k & 0xFFFFFFFE
    if k >> 32 == 0: pages.setdefault((a & 0x7FFFFF) >> 10, {})[(a & 1023) >> 1] = f
    elif a >> 24 == 3:
        i = (a & 0x7FFF) >> 1
        if i in iw:
            q = iw[i]
            while nxt[q] and q != f: q = nxt[q]
            if q != f: nxt[q] = f
        else: iw[i] = f
with open('%s/rc_tab.c' % out, 'w') as f:
    f.write('#include "gba.h"\nconst uint32_t g_rom_crc = 0x%08Xu;\nu32 miss(u32 pc) { C.left -= 4; return interp_one(pc); }\n' % zlib.crc32(rom))
    for _, _, _, n in fninfo: f.write('u32 %s(u32);' % n)
    f.write('\nconst FnRange g_rng[] = {%s};' % (','.join('{0x%X,%d,0x%X}' % x for x in rngs) or '{0}'))
    f.write('\nconst FnInfo g_fn[] = { {0},\n' + '\n'.join('{0x%X,0x%X,0x%X,%s,%d},' % (a, b, c, n, nxt[q + 1]) for q, (a, b, c, n) in enumerate(fninfo)) + '};\n')
    for p, d in pages.items(): f.write('static const u16 p%d[512] = {%s};\n' % (p, ','.join('[%d]=%d' % x for x in sorted(d.items()))))
    f.write('const u16 *const g_page[0x2000] = {%s};\n' % ','.join('[%d]=p%d' % (p, p) for p in sorted(pages)))
    f.write('const u16 g_iw[0x4000] = {%s};\n' % (','.join('[%d]=%d' % x for x in sorted(iw.items())) or '0'))
with open('%s/seg_tab.c' % out, 'w') as f:     # only the PC build uses this
    f.write('#include "gba.h"\nconst Seg g_segs[] = {\n')
    n = 0
    for k, cst, chk, b in segs:
        if k >> 32: continue
        for q, i in enumerate(b):
            if i.kind == 'bl' and i.k & 1: f.write('{0x%X,%d,%d},{0x%X,0,1},' % (i.k, cst if q == 0 else 0, 1 | (2 if chk and q == 0 else 0), i.k + 2)); n += 2
            else: f.write('{0x%X,%d,%d},' % (i.k, cst if q == 0 else 0, 1 | (2 if chk and q == 0 else 0))); n += 1
        f.write('\n')
    f.write('{0,0,0}};\nconst int g_nsegs = %d;\n' % n)
sys.stderr.write('functions %d, idle loops %d, C %d KB\n' % (len(flist), IDLE, sum(sizes) // 1024))
