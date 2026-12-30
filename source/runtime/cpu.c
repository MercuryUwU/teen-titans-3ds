// ARM7TDMI: dispatcher for the translated code, and an interpreter for code that was not translated.
#include "gba.h"
Cpu C;
int g_noidle, g_force_interp; void (*g_hook)(u32 pc); u8 *g_lock_kind; u16 *g_lock_cost; u64 g_interp_count;

static int bank(u32 m) { switch (m & 31) { case 0x11: return 1; case 0x12: return 2; case 0x13: return 3; case 0x17: return 4; case 0x1B: return 5; default: return 0; } }
void cpu_set_mode(u32 ctl) {
    int o = bank(C.ctl), n = bank(ctl);
    if (o != n) {
        C.sp_[o] = C.r[13]; C.lr_[o] = C.r[14]; C.r[13] = C.sp_[n]; C.r[14] = C.lr_[n];
        if (o == 1) for (int i = 0; i < 5; i++) { C.fiq[i] = C.r[8 + i]; C.r[8 + i] = C.usr[i]; }
        if (n == 1) for (int i = 0; i < 5; i++) { C.usr[i] = C.r[8 + i]; C.r[8 + i] = C.fiq[i]; }
    }
    C.ctl = ctl & 0xDF;
    if (!(ctl & 0x80) && (S.io[0x208 / 2] & 1) && (S.io[0x200 / 2] & S.io[0x202 / 2])) { C.target -= C.left; C.left = 0; }
}
u32 cpu_cpsr(u32 t) { return (C.n & 0x80000000u) | (C.z == 0) << 30 | C.c << 29 | C.v << 28 | C.ctl | t << 5; }
static void set_flags(u32 p) { C.n = p; C.z = !(p >> 30 & 1); C.c = p >> 29 & 1; C.v = p >> 28 & 1; }

static u32 thumb_to_arm(u32 o) {        // everything but branches, BL and SWI
    #define AL 0xE0000000u
    u32 rd = o & 7, rs = o >> 3 & 7, rn = o >> 6 & 7, r8 = o >> 8 & 7;
    switch (o >> 12) {
    case 0: case 1:
        if ((o >> 11) != 3) return AL | 0x01B00000 | rd << 12 | (o >> 6 & 31) << 7 | (o >> 11 & 3) << 5 | rs;
        return AL | ((o >> 9 & 1) ? 0x00500000 : 0x00900000) | (o >> 10 & 1) << 25 | rs << 16 | rd << 12 | rn;
    case 2: case 3: { static const u32 op[4] = { 0x03B00000, 0x03500000, 0x02900000, 0x02500000 }; int k = o >> 11 & 3;
        return AL | op[k] | (k ? r8 << 16 : 0) | (k == 1 ? 0 : r8 << 12) | (o & 255); }
    case 4:
        if (o & 0x800) return AL | 0x059F0000 | r8 << 12 | (o & 255) << 2;
        if (o & 0x400) {
            u32 d = rd | (o >> 4 & 8), s = o >> 3 & 15;
            switch (o >> 8 & 3) { case 0: return AL | 0x00800000 | d << 16 | d << 12 | s; case 1: return AL | 0x01500000 | d << 16 | s;
                case 2: return AL | 0x01A00000 | d << 12 | s; default: return AL | 0x012FFF10 | s; }
        }
        switch (o >> 6 & 15) {
        case 0: return AL | 0x00100000 | rd << 16 | rd << 12 | rs; case 1: return AL | 0x00300000 | rd << 16 | rd << 12 | rs;
        case 2: return AL | 0x01B00010 | rd << 12 | rs << 8 | rd; case 3: return AL | 0x01B00030 | rd << 12 | rs << 8 | rd;
        case 4: return AL | 0x01B00050 | rd << 12 | rs << 8 | rd; case 5: return AL | 0x00B00000 | rd << 16 | rd << 12 | rs;
        case 6: return AL | 0x00D00000 | rd << 16 | rd << 12 | rs; case 7: return AL | 0x01B00070 | rd << 12 | rs << 8 | rd;
        case 8: return AL | 0x01100000 | rd << 16 | rs; case 9: return AL | 0x02700000 | rs << 16 | rd << 12;
        case 10: return AL | 0x01500000 | rd << 16 | rs; case 11: return AL | 0x01700000 | rd << 16 | rs;
        case 12: return AL | 0x01900000 | rd << 16 | rd << 12 | rs; case 13: return AL | 0x00100090 | rd << 16 | rd << 8 | rs;
        case 14: return AL | 0x01D00000 | rd << 16 | rd << 12 | rs; default: return AL | 0x01F00000 | rd << 12 | rs;
        }
    case 5: { static const u32 op[8] = { 0x07800000, 0x018000B0, 0x07C00000, 0x019000D0, 0x07900000, 0x019000B0, 0x07D00000, 0x019000F0 };
        return AL | op[o >> 9 & 7] | rs << 16 | rd << 12 | rn; }
    case 6: return AL | ((o & 0x800) ? 0x05900000 : 0x05800000) | rs << 16 | rd << 12 | (o >> 6 & 31) << 2;
    case 7: return AL | ((o & 0x800) ? 0x05D00000 : 0x05C00000) | rs << 16 | rd << 12 | (o >> 6 & 31);
    case 8: { u32 i = (o >> 6 & 31) << 1; return AL | ((o & 0x800) ? 0x01D000B0 : 0x01C000B0) | rs << 16 | rd << 12 | (i & 0xF0) << 4 | (i & 15); }
    case 9: return AL | ((o & 0x800) ? 0x059D0000 : 0x058D0000) | r8 << 12 | (o & 255) << 2;
    case 10: return AL | 0x02800F00 | ((o & 0x800) ? 13u : 15u) << 16 | r8 << 12 | (o & 255);
    case 11:
        if ((o & 0xF00) == 0) return AL | ((o & 0x80) ? 0x024DDF00 : 0x028DDF00) | (o & 127);
        if ((o & 0xF600) == 0xB400) return (o & 0x800) ? AL | 0x08BD0000 | (o & 255) | (o >> 8 & 1) << 15 : AL | 0x092D0000 | (o & 255) | (o >> 8 & 1) << 14;
        return 0;
    case 12: return AL | ((o & 0x800) ? 0x08B00000 : 0x08A00000) | r8 << 16 | (o & 255);
    }
    return 0;
}
static inline bool cond(u32 cc) {
    bool n = C.n >> 31, z = !C.z;
    switch (cc) { case 0: return z; case 1: return !z; case 2: return C.c; case 3: return !C.c; case 4: return n; case 5: return !n; case 6: return C.v; case 7: return !C.v;
        case 8: return C.c && !z; case 9: return !C.c || z; case 10: return n == C.v; case 11: return n != C.v; case 12: return !z && n == C.v; case 13: return z || n != C.v; case 14: return true; }
    return false;
}
static int cost_of(u32 o, int region, int t) {      // must be the same as in tools/recomp.py
    int k = region == 3 || region == 0 ? 1 : region == 2 ? (t ? 3 : 6) : (t ? 2 : 4);
    if (t) {
        u32 h = o >> 12;
        if (h == 13 || h == 14 || h == 15) return k + 2;
        if (h == 5 || h == 6 || h == 7 || h == 8 || h == 9 || (h == 4 && (o & 0x800))) return k + ((h == 4 || (h == 5 && (o & 0xE00) >= 0x600) || (h > 5 && (o & 0x800))) ? 2 : 1);
        if (h == 12 || (h == 11 && (o & 0x400))) return k + 1 + __builtin_popcount(o & 0x1FF & (h == 12 ? 0xFF : 0x1FF));
        if ((o & 0xFFC0) == 0x4340) return k + 2;
        return k;
    }
    if ((o & 0x0E000000) == 0x0A000000) return k + 2;
    if ((o & 0x0C000000) == 0x04000000) return k + ((o & 0x100000) ? 2 : 1);
    if ((o & 0x0E000000) == 0x08000000) return k + 1 + __builtin_popcount(o & 0xFFFF);
    if ((o & 0x0E000090) == 0x00000090) return k + 2;
    return k;
}
#define NEXT (pc + (t ? 2 : 4))
static u32 arm(u32 o, u32 pc, u32 t) {              // pc without the Thumb bit
    u32 *r = C.r, P = pc + (t ? 4 : 8);
    #define R(i) ((i) == 15 ? P : r[i])
    if ((o >> 28) != 14 && !cond(o >> 28)) return NEXT | t;
    u32 rd = o >> 12 & 15, rn = o >> 16 & 15, rm = o & 15;
    switch (o >> 25 & 7) {
    case 0:
        if ((o & 0x90) == 0x90) {
            u32 k = o >> 5 & 3;
            if (!k) {
                if (o & 0x01000000) {               // SWP
                    u32 a = r[rn], v = r[rm];
                    if (o >> 22 & 1) { u32 x = mr8(a); mw8(a, v); r[rd] = x; } else { u32 x = mr32(a); mw32(a, v); r[rd] = x; }
                    return NEXT | t;
                }
                u32 rs = o >> 8 & 15;               // rn and rd change places in multiplies
                if (o >> 23 & 1) {
                    u64 x = (o >> 22 & 1) ? (u64)((s64)(s32)r[rm] * (s32)r[rs]) : (u64)r[rm] * r[rs];
                    if (o >> 21 & 1) x += (u64)r[rn] << 32 | r[rd];
                    r[rd] = (u32)x; r[rn] = (u32)(x >> 32);
                    if (o >> 20 & 1) { C.n = r[rn]; C.z = r[rn] | r[rd]; }
                } else {
                    u32 x = r[rm] * r[rs] + ((o >> 21 & 1) ? r[rd] : 0);
                    r[rn] = x; if (o >> 20 & 1) C.n = C.z = x;
                }
                return NEXT | t;
            }
            u32 off = (o >> 22 & 1) ? (o >> 4 & 0xF0) | rm : r[rm], b = R(rn), a = (o >> 23 & 1) ? b + off : b - off, e = (o >> 24 & 1) ? a : b;
            if (o >> 20 & 1) {
                u32 v = k == 1 ? mr16(e) : k == 2 ? mrs8(e) : mrs16(e);
                if (!(o >> 24 & 1) || (o >> 21 & 1)) r[rn] = a;
                r[rd] = v;
            } else { u32 v = rd == 15 ? P + 4 : r[rd]; mw16(e, v); if (!(o >> 24 & 1) || (o >> 21 & 1)) r[rn] = a; }
            return NEXT | t;
        }
        /* fall through */
    case 1: {
        u32 op = o >> 21 & 15, s = o >> 20 & 1, b, cy = C.c;
        if (!s && op >= 8 && op <= 11) {
            if ((o & 0x0FFFFFF0) == 0x012FFF10) { u32 a = R(rm); return a & 1 ? a : a & ~3u; }
            if ((o & 0x0FBF0FFF) == 0x010F0000) { r[rd] = (o >> 22 & 1) ? C.spsr[bank(C.ctl)] : cpu_cpsr(t); return NEXT | t; }
            if ((o & 0x0DB0F000) == 0x0120F000) {
                u32 v = (o >> 25 & 1) ? ror32(o & 255, o >> 7 & 30) : r[rm], m = ((o >> 16 & 1) ? 255u : 0) | ((o >> 19 & 1) ? 0xFF000000u : 0);
                if (o >> 22 & 1) { u32 *q = &C.spsr[bank(C.ctl)]; *q = (*q & ~m) | (v & m); }
                else { if (m >> 24) set_flags(v); if (m & 1 && (C.ctl & 31) != 16) cpu_set_mode(v | 16); }
                return NEXT | t;
            }
            return NEXT | t;
        }
        if (o >> 25 & 1) { u32 q = o >> 7 & 30; b = ror32(o & 255, q); if (q) cy = b >> 31; }
        else {
            u32 ty = o >> 5 & 3, q, v = R(rm);
            if (o & 16) {
                if (rm == 15) v += 4;
                q = r[o >> 8 & 15] & 255;
                if (!q) b = v;
                else if (ty == 0) { b = q < 32 ? v << q : 0; cy = q <= 32 ? v >> (32 - q) & 1 : 0; }
                else if (ty == 1) { b = q < 32 ? v >> q : 0; cy = q <= 32 ? v >> (q - 1) & 1 : 0; }
                else if (ty == 2) { if (q > 31) { b = (u32)((s32)v >> 31); cy = b & 1; } else { b = (u32)((s32)v >> q); cy = v >> (q - 1) & 1; } }
                else { b = ror32(v, q); cy = b >> 31; }
            } else {
                q = o >> 7 & 31;
                if (ty == 0) { b = v << q; if (q) cy = v >> (32 - q) & 1; }
                else if (ty == 1) { b = q ? v >> q : 0; cy = q ? v >> (q - 1) & 1 : v >> 31; }
                else if (ty == 2) { b = (u32)((s32)v >> (q ? q : 31)); cy = q ? v >> (q - 1) & 1 : v >> 31; }
                else if (q) { b = ror32(v, q); cy = b >> 31; }
                else { b = v >> 1 | C.c << 31; cy = v & 1; }
            }
        }
        u32 a = R(rn), x, c = 0, v = 0; int ar = 1;
        if (rn == 15 && t && (o >> 25 & 1)) a &= ~3u;
        if (rn == 15 && !(o >> 25 & 1) && (o & 16)) a += 4;
        #define ADDC(p, q, ci) { u64 w = (u64)(p) + (q) + (ci); x = (u32)w; c = (u32)(w >> 32); v = (~((p) ^ (q)) & ((p) ^ x)) >> 31; }
        switch (op) {
        case 0: case 8: x = a & b; ar = 0; break; case 1: case 9: x = a ^ b; ar = 0; break;
        case 2: case 10: ADDC(a, ~b, 1u) break; case 3: ADDC(b, ~a, 1u) break;
        case 4: case 11: ADDC(a, b, 0u) break; case 5: ADDC(a, b, C.c) break;
        case 6: ADDC(a, ~b, C.c) break; case 7: ADDC(b, ~a, C.c) break;
        case 12: x = a | b; ar = 0; break; case 13: x = b; ar = 0; break; case 14: x = a & ~b; ar = 0; break; default: x = ~b; ar = 0; break;
        }
        if (s) {
            if (rd == 15 && (op < 8 || op > 11)) {  // return from an exception
                u32 p = C.spsr[bank(C.ctl)]; set_flags(p); cpu_set_mode(p); t = p >> 5 & 1;
                return t ? x | 1 : x & ~3u;
            }
            C.n = C.z = x; if (ar) { C.c = c; C.v = v; } else C.c = cy;
        }
        if (op < 8 || op > 11) { if (rd == 15) return t ? x | 1 : x & ~3u; r[rd] = x; }
        return NEXT | t; }
    case 2: case 3: {
        u32 off;
        if (o >> 25 & 1) {
            u32 q = o >> 7 & 31, v = r[rm];
            switch (o >> 5 & 3) { case 0: off = v << q; break; case 1: off = q ? v >> q : 0; break; case 2: off = (u32)((s32)v >> (q ? q : 31)); break; default: off = q ? ror32(v, q) : v >> 1 | C.c << 31; }
        } else off = o & 0xFFF;
        u32 b = rn == 15 ? P & ~3u : r[rn], a = (o >> 23 & 1) ? b + off : b - off, e = (o >> 24 & 1) ? a : b; int wb = !(o >> 24 & 1) || (o >> 21 & 1);
        if (o >> 20 & 1) {
            u32 v = (o >> 22 & 1) ? mr8(e) : mr32(e);
            if (wb) r[rn] = a;
            if (rd == 15) return t ? v | 1 : v & ~3u;
            r[rd] = v;
        } else { u32 v = rd == 15 ? P + 4 : r[rd]; if (o >> 22 & 1) mw8(e, v); else mw32(e, v); if (wb) r[rn] = a; }
        return NEXT | t; }
    case 4: {
        u32 l = o & 0xFFFF, n = (u32)__builtin_popcount(l) * 4, b = r[rn], up = o >> 23 & 1, pre = o >> 24 & 1, e;
        if (!l) { l = 0x8000; n = 64; }
        u32 a = up ? b + (pre ? 4 : 0) : b - n + (pre ? 0 : 4);
        e = up ? b + n : b - n;
        int user = (o >> 22 & 1) && !((o >> 20 & 1) && (l & 0x8000)); u32 ctl = C.ctl, ret = NEXT | t;
        if (o >> 20 & 1) {
            if (o >> 21 & 1) r[rn] = e;
            if (user) cpu_set_mode(31 | (C.ctl & 0xC0));
            for (int i = 0; i < 16; i++) if (l >> i & 1) { u32 v = mr32(a & ~3u); a += 4; if (i == 15) ret = t ? v | 1 : v & ~3u; else r[i] = v; }
            if (user) cpu_set_mode(ctl);
            if ((o >> 22 & 1) && (l & 0x8000)) { u32 p = C.spsr[bank(C.ctl)]; set_flags(p); cpu_set_mode(p); ret = (p >> 5 & 1) ? ret | 1 : ret & ~3u; }
        } else {
            if (user) cpu_set_mode(31 | (C.ctl & 0xC0));
            int first = 1;
            for (int i = 0; i < 16; i++) if (l >> i & 1) {
                mw32(a & ~3u, i == 15 ? P + 4 : r[i]); a += 4;
                if (first && !user && (o >> 21 & 1)) r[rn] = e;     // the old base is stored only when it comes first
                first = 0;
            }
            if (user) { cpu_set_mode(ctl); if (o >> 21 & 1) r[rn] = e; }
        }
        return ret; }
    case 5: {
        u32 d = P + (u32)((s32)(o << 8) >> 6);
        if (o >> 24 & 1) r[14] = pc + 4;
        return d; }
    case 7: if (o >> 24 & 1) { C.pc = NEXT; gba_swi(o >> 16 & 255); return C.pc; }
    }
    return NEXT;
}
static inline u32 fetch16(u32 a) { u32 k = a >> 24; if (k >= 14 || !g_map[k].p) return mr16x(a); return *(u16 *)(void *)(g_map[k].p + (a & g_map[k].mask & ~1u)); }
static u32 exec(u32 pcx, u32 o) {
    u32 pc = pcx & ~1u;
    if (!(pcx & 1)) return arm(o, pc, 0);
    switch (o >> 12) {
    case 13:
        if ((o >> 8 & 15) == 15) { C.pc = pcx + 2; gba_swi(o & 255); return C.pc; }
        return cond(o >> 8 & 15) ? pcx + 4 + (u32)((s32)(o << 24) >> 23) : pcx + 2;
    case 14: return pcx + 4 + (u32)((s32)(o << 21) >> 20);
    case 15:
        if (!(o & 0x800)) { C.r[14] = pc + 4 + (u32)((s32)(o << 21) >> 9); return pcx + 2; }
        { u32 d = C.r[14] + ((o & 0x7FF) << 1); C.r[14] = (pc + 2) | 1; return d | 1; }
    }
    return arm(thumb_to_arm(o), pc, 1);
}
static inline u32 fetch(u32 pcx) { u32 a = pcx & ~1u; return pcx & 1 ? fetch16(a) : fetch16(a) | fetch16(a + 2) << 16; }
u32 interp_one(u32 pcx) { return exec(pcx, fetch(pcx)); }        // its cost is counted by the translated block
#define IRQ_RET 0x138u
static u32 irq_return(void) {                                    // end of the BIOS's interrupt routine
    u32 *r = C.r;
    for (int i = 0; i < 4; i++) { r[i] = mr32(r[13]); r[13] += 4; }
    r[12] = mr32(r[13]); r[14] = mr32(r[13] + 4); r[13] += 8;
    u32 p = C.spsr[2], a = r[14] - 4;
    set_flags(p); cpu_set_mode(p);
    return p >> 5 & 1 ? a | 1 : a & ~3u;
}
static u32 interp(u32 pcx) {
    if (pcx < 0x4000) { if ((pcx & ~3u) == IRQ_RET) { if (g_hook) g_hook(IRQ_RET); C.left -= 20; return irq_return(); } }
    if (g_hook) g_hook(pcx);
    g_interp_count++;
    u32 o = fetch(pcx);
    if (g_lock_kind && (pcx >> 25) == 4) {
        u32 i = (pcx & 0x1FFFFFF) >> 1;
        if (g_lock_kind[i]) { C.left -= g_lock_cost[i]; return exec(pcx, o); }     // costs come with the block, 0 inside it
    }
    C.left -= cost_of(o, pcx >> 24, pcx & 1);
    return exec(pcx, o);
}
static bool same(u32 f) {
    const FnRange *r = g_rng + g_fn[f].rng;
    for (u32 n = g_fn[f].n; n; n--, r++) if (memcmp(g_iw_ram + (r->ram & 0x7FFF), g_rom + r->rom, r->len)) return false;
    return true;
}
void cpu_run(void) {
    u32 pc = C.pc;
    if (g_force_interp) {
        while (1) {
            int k = g_lock_kind && (pc >> 25) == 4 ? g_lock_kind[(pc & 0x1FFFFFF) >> 1] : 2;
            if (C.left <= 0 && (!k || (k & 2))) break;
            pc = interp(pc);
        }
        C.pc = pc; return;
    }
    while (C.left > 0) {
        u32 k = pc >> 24, f = 0;
        if (k == 8) { const u16 *pg = g_page[(pc & 0x7FFFFF) >> 10]; if (pg) f = pg[(pc & 1023) >> 1]; }
        else if (k == 3 && !g_noidle) {          // (the lockstep test interprets RAM code on both sides)
            f = g_iw[(pc & 0x7FFF) >> 1];
            while (f && !same(f)) f = g_fn[f].next;
        }
        pc = f ? g_fn[f].f(pc) : interp(pc);
    }
    C.pc = pc;
}
