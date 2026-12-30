// Memory map, DMA, timers, interrupts, the BIOS calls and the EEPROM.
#include <math.h>
#include "gba.h"
Gba S; Region g_map[16];
u8 g_ew[0x40000] __attribute__((aligned(8))), g_iw_ram[0x8000] __attribute__((aligned(8)));
u8 g_vram[0x18000] __attribute__((aligned(8))), g_pal[0x400] __attribute__((aligned(8))), g_oam[0x400] __attribute__((aligned(8)));
u32 g_vram_dirty[3]; u8 g_pal_dirty, g_oam_dirty;
u8 *g_rom; u32 g_rom_size, g_save_size; u16 g_pad; u16 (*g_fb)[256]; int g_skip_render, gba_loads;
static int frame_done;
#define IO(a) S.io[(a) >> 1]
#define R C.r
static void kick(void) { C.target -= C.left; C.left = 0; }          // look at events and interrupts at the next chance
static void raise(int i) { IO(0x202) |= (u16)(1 << i); }

// ------------------------------------------------------------------ EEPROM (read and written one bit at a time by DMA)
static u32 ee_read(void) {
    if (S.ee_state != 2) return 1;
    u32 k = S.ee_outn++, b = k < 4 ? 0 : S.ee_out[(k - 4) >> 3] >> (7 - ((k - 4) & 7)) & 1;
    if (S.ee_outn == 68) S.ee_state = 0;
    return b;
}
static void ee_write(u32 bit) {     // "1", then 1 read / 0 write, the address, 64 bits of data for a write, and one more bit
    bit &= 1; S.ee_state = 1;
    u32 k = S.ee_n++, ab = S.ee_bits ? S.ee_bits : 14;
    if (k == 0) { if (!bit) S.ee_n = 0; S.ee_adr = 0; return; }
    if (k == 1) { S.ee_adr = bit << 31; return; }
    if (k < 2 + ab) { S.ee_adr = (S.ee_adr & 1u << 31) | ((S.ee_adr << 1 | bit) & 0x3FFF); return; }
    u32 a = (S.ee_adr & 0x3FF) * 8;
    if (S.ee_adr >> 31) { memcpy(S.ee_out, S.ee_mem + a, 8); S.ee_outn = 0; S.ee_state = 2; S.ee_n = 0; return; }
    if (k < 2 + ab + 64) { S.ee_in = S.ee_in << 1 | bit; return; }
    for (int i = 0; i < 8; i++) S.ee_mem[a + (u32)i] = (u8)(S.ee_in >> (56 - 8 * i));
    S.ee_state = 0; S.ee_n = 0;
}

// ------------------------------------------------------------------ bus
static inline bool ee_at(u32 a) { return (a >> 24) == 13 && (g_rom_size <= 0x1000000 || a >= 0x0DFFFF00); }
u32 mr16x(u32 a) {
    a &= ~1u;
    if ((a >> 24) == 4) return a < 0x4000400 ? io_read16(a & 0x3FF) : 0;
    if (ee_at(a)) return ee_read();
    if ((a >> 25) >= 4 && (a >> 24) < 14) return a >> 1 & 0xFFFF;       // no cartridge there
    return 0;
}
u32 mr8x(u32 a) { u32 v = mr16x(a); return a & 1 ? v >> 8 : v & 255; }
u32 mr32x(u32 a) { a &= ~3u; return mr16x(a) | mr16x(a + 2) << 16; }
#define FAST(a) ((a) >> 28 == 0 && g_map[(a) >> 24].p)
u32 mr32(u32 a) { u32 v; if (LIKELY(FAST(a))) { Region *m = &g_map[a >> 24]; v = *(u32 *)(void *)(m->p + (a & m->mask & ~3u)); } else v = mr32x(a); return UNLIKELY(a & 3) ? ror32(v, (a & 3) * 8) : v; }
u32 mr16(u32 a) { u32 v; if (LIKELY(FAST(a))) { Region *m = &g_map[a >> 24]; v = *(u16 *)(void *)(m->p + (a & m->mask & ~1u)); } else v = mr16x(a); return UNLIKELY(a & 1) ? ror32(v, 8) : v; }
u32 mr8(u32 a) { if (LIKELY(FAST(a))) { Region *m = &g_map[a >> 24]; return m->p[a & m->mask]; } return mr8x(a); }
u32 mrs8(u32 a) { return (u32)(s32)(s8)mr8(a); }
u32 mrs16(u32 a) { return UNLIKELY(a & 1) ? mrs8(a) : (u32)(s32)(s16)mr16(a); }
static inline void vdirty(u32 o) { g_vram_dirty[o >> 15] |= 1u << (o >> 10 & 31); }
static void w16v(u32 a, u32 v) {        // everything but RAM
    switch (a >> 24) {
    case 4: if (a < 0x4000400) io_write16(a & 0x3FE, v & 0xFFFF); break;
    case 5: *(u16 *)(void *)(g_pal + (a & 0x3FE)) = (u16)v; g_pal_dirty = 1; break;
    case 6: { u32 o = a & 0x1FFFE; if (o >= 0x18000) o -= 0x8000; *(u16 *)(void *)(g_vram + o) = (u16)v; vdirty(o); break; }
    case 7: *(u16 *)(void *)(g_oam + (a & 0x3FE)) = (u16)v; g_oam_dirty = 1; break;
    case 13: if (ee_at(a)) ee_write(v); break;
    }
}
void mw16(u32 a, u32 v) {
    u32 k = a >> 24;
    if (k == 3) IW16(a) = (u16)v; else if (k == 2) EW16(a) = (u16)v; else w16v(a & ~1u, v);
}
void mw32(u32 a, u32 v) {
    u32 k = a >> 24; a &= ~3u;
    if (k == 3) IW32(a) = v; else if (k == 2) EW32(a) = v;
    else if (k == 6) { u32 o = a & 0x1FFFC; if (o >= 0x18000) o -= 0x8000; *(u32 *)(void *)(g_vram + o) = v; vdirty(o); }
    else if (k == 4 && (a & 0x3FF) - 0xA0 < 8) fifo_write(a >> 2 & 1, v);
    else { w16v(a, v & 0xFFFF); w16v(a + 2, v >> 16); }
}
void mw8(u32 a, u32 v) {
    u32 k = a >> 24; v &= 255;
    if (k == 3) IW8(a) = (u8)v; else if (k == 2) EW8(a) = (u8)v;
    else if (k == 4) { if (a < 0x4000400) { u32 o = a & 0x3FF; if (o == 0x301) { io_write16(0x300, IO(0x300) | v << 8); return; }
        u32 old = (o & ~1u) == 0x202 ? 0 : (o >= 0x60 && o < 0xA0) ? S.io[o >> 1] : IO(o & ~1u); io_write16(o & ~1u, o & 1 ? (old & 255) | v << 8 : (old & 0xFF00) | v); } }
    else if (k == 5) w16v(a & ~1u, v * 0x101);
    else if (k == 6) { u32 o = a & 0x1FFFE; if (o >= 0x18000) o -= 0x8000; if (o < ((IO(0) & 7) > 2 ? 0x14000u : 0x10000u)) w16v(a & ~1u, v * 0x101); }
}

// ------------------------------------------------------------------ DMA
static void dma_run(int i) {
    Dma *d = &S.dma[i]; u32 n = d->cnt, w = d->ctl >> 10 & 1, sm = d->ctl >> 7 & 3, dm = d->ctl >> 5 & 3;
    s32 st = w ? 4 : 2, si = sm == 0 ? st : sm == 1 ? -st : 0, di = dm == 1 ? -st : dm == 2 ? 0 : st;
    u32 s = d->sad & (w ? ~3u : ~1u), t = d->dad & (w ? ~3u : ~1u);
    if ((t >> 24) == 13 && i == 3 && !S.ee_bits) { S.ee_bits = n == 9 || n == 73 ? 6 : 14; g_save_size = S.ee_bits == 6 ? 512 : 8192; }
    if ((s >> 24) == 13 && (g_rom_size <= 0x1000000)) si = 0;
    C.left -= (s32)(n * (w ? 3 : 2));
    if (w) {
        if (si == 4 && di == 4 && FAST(s) && (t >> 24) == 6 && (t & 0x1FFFF) + n * 4 <= 0x18000 && (s & g_map[s >> 24].mask) + n * 4 <= g_map[s >> 24].mask + 1) {
            u32 o = t & 0x1FFFF; memmove(g_vram + o, g_map[s >> 24].p + (s & g_map[s >> 24].mask), n * 4);
            for (u32 k = o & ~1023u; k < o + n * 4; k += 1024) vdirty(k);
            s += n * 4; t += n * 4;
        } else for (; n; n--, s += (u32)si, t += (u32)di) mw32(t, FAST(s) ? *(u32 *)(void *)(g_map[s >> 24].p + (s & g_map[s >> 24].mask)) : mr32x(s));
    } else for (; n; n--, s += (u32)si, t += (u32)di) mw16(t, mr16(s));
    d->sad = s; d->dad = t;
    u32 b = 0xB0 + (u32)i * 12;
    if ((d->ctl >> 9 & 1) && (d->ctl >> 12 & 3)) {
        u32 c = IO(b + 8) & (i == 3 ? 0xFFFF : 0x3FFF); d->cnt = c ? c : i == 3 ? 0x10000 : 0x4000;
        if (dm == 3) d->dad = IO(b + 4) | (u32)IO(b + 6) << 16;
    } else { d->ctl &= 0x7FFF; IO(b + 10) &= 0x7FFF; }
    if (d->ctl >> 14 & 1) { raise(8 + i); kick(); }
}
static void dma_event(int when) { for (int i = 0; i < 4; i++) if ((S.dma[i].ctl >> 15) && (S.dma[i].ctl >> 12 & 3) == when) dma_run(i); }
void dma_fifo(int f) {
    for (int i = 1; i < 3; i++) {
        Dma *d = &S.dma[i];
        if ((d->ctl >> 12 & 11) != 11 || d->dad != 0x40000A0u + (u32)f * 4) continue;
        int si = (d->ctl >> 7 & 3) == 0 ? 4 : (d->ctl >> 7 & 3) == 1 ? -4 : 0;
        for (int k = 0; k < 4; k++) { fifo_write(f, mr32(d->sad)); d->sad += (u32)si; }
        if (d->ctl >> 14 & 1) { raise(8 + i); kick(); }
    }
}
static void dma_ctl(int i, u32 v) {
    Dma *d = &S.dma[i]; u16 old = d->ctl; u32 b = 0xB0 + (u32)i * 12;
    d->ctl = (u16)v;
    if ((old >> 15) || !(v >> 15)) return;
    d->sad = (IO(b) | (u32)IO(b + 2) << 16) & 0xFFFFFFF; d->dad = (IO(b + 4) | (u32)IO(b + 6) << 16) & 0xFFFFFFF;
    u32 c = IO(b + 8) & (i == 3 ? 0xFFFF : 0x3FFF); d->cnt = c ? c : i == 3 ? 0x10000 : 0x4000;
    if ((v >> 12 & 3) == 0) dma_run(i);
}

// ------------------------------------------------------------------ timers
static const u8 tshift[4] = { 0, 6, 8, 10 };
static inline bool tcounts(int i) { return (S.tm[i].ctl & 0x80) && !(i && (S.tm[i].ctl & 4)); }
static u32 tread(int i) {
    Timer *t = &S.tm[i];
    return tcounts(i) ? (t->reload + (u32)((gba_now() - t->start) >> tshift[t->ctl & 3])) & 0xFFFF : t->stopped;
}
static inline s64 tnext(int i) { Timer *t = &S.tm[i]; return t->start + ((s64)(0x10000 - t->reload) << tshift[t->ctl & 3]); }
static void tover(int i) {
    if (S.tm[i].ctl & 0x40) raise(3 + i);
    if (i < 2) apu_timer(i);
    if (i < 3 && (S.tm[i + 1].ctl & 0x84) == 0x84 && ++S.tm[i + 1].stopped == 0) { S.tm[i + 1].stopped = S.tm[i + 1].reload; tover(i + 1); }
}
static void tctl(int i, u32 v) {
    Timer *t = &S.tm[i]; u16 now = (u16)tread(i), old = t->ctl; s64 n = gba_now();
    t->stopped = now; t->ctl = (u16)v & 0xC7;
    if (!(old & 0x80) && (v & 0x80)) { t->reload = IO(0x100 + (u32)i * 4); t->stopped = t->reload; t->start = n; }
    else if (tcounts(i)) t->start = n - ((s64)(now - t->reload) << tshift[v & 3]);
    kick();
}

// ------------------------------------------------------------------ registers
u32 io_read16(u32 a) {
    switch (a) {
    case 4: { u32 s = IO(4) & 0xFF38; return s | (S.vcount >= 160 && S.vcount < 227) | (u32)S.in_hblank << 1 | (u32)(S.vcount == s >> 8) << 2; }
    case 6: return S.vcount;
    case 0x84: return apu_status();
    case 0x100: case 0x104: case 0x108: case 0x10C: return tread((int)(a - 0x100) >> 2);
    case 0x130: return ~g_pad & 0x3FF;
    case 0xA0: case 0xA2: case 0xA4: case 0xA6: return 0;
    }
    if (a >= 0x90 && a < 0xA0) { u32 b = (IO(0x70) >> 6 & 1) ? 0 : 16; u8 *p = S.wave + b + (a - 0x90); return p[0] | (u32)p[1] << 8; }
    if ((a >= 0x10 && a < 0x48) || (a >= 0x4C && a < 0x50) || (a >= 0x54 && a < 0x60)) return 0;
    if (a >= 0xB0 && a < 0xE0 && (a - 0xB0) % 12 < 10) return 0;
    return IO(a);
}
void io_write16(u32 a, u32 v) {
    if (a >= 0x60 && a < 0xA8) { if (a >= 0xA0) { fifo_write(a >> 2 & 1, v); return; } apu_write(a, v); return; }
    switch (a) {
    case 6: case 0x130: return;
    case 0x28: case 0x2A: case 0x38: case 0x3A: { IO(a) = (u16)v; int i = a >= 0x38; u32 b = 0x28 + (u32)i * 16; S.bgx[i] = (s32)((IO(b) | (u32)IO(b + 2) << 16) << 4) >> 4; return; }
    case 0x2C: case 0x2E: case 0x3C: case 0x3E: { IO(a) = (u16)v; int i = a >= 0x38; u32 b = 0x2C + (u32)i * 16; S.bgy[i] = (s32)((IO(b) | (u32)IO(b + 2) << 16) << 4) >> 4; return; }
    case 0xBA: case 0xC6: case 0xD2: case 0xDE: IO(a) = (u16)v; dma_ctl((int)(a - 0xBA) / 12, v); return;
    case 0x100: case 0x104: case 0x108: case 0x10C: { IO(a) = (u16)v; int i = (int)(a - 0x100) >> 2; Timer *t = &S.tm[i];
        if (tcounts(i)) { u32 n = tread(i); if (tnext(i) > gba_now()) { t->start = gba_now() - ((s64)((s32)n - (s32)v) * (1 << tshift[t->ctl & 3])); } }
        t->reload = (u16)v; return; }
    case 0x102: case 0x106: case 0x10A: case 0x10E: IO(a) = (u16)v; tctl((int)(a - 0x102) >> 2, v); return;
    case 0x200: case 0x208: IO(a) = (u16)v; kick(); return;
    case 0x202: IO(a) &= (u16)~v; return;
    case 0x300: if (v >> 8 && !(v >> 15)) { C.halted = 1; kick(); } IO(a) = (u16)v & 255; return;
    case 0x128: IO(a) = (u16)(v & ~0x80u); if ((v & 0x4080) == 0x4080) { raise(7); kick(); } return;
    }
    IO(a) = (u16)v;
}

// ------------------------------------------------------------------ events
static void line_event(void) {
    if (!S.in_hblank) {                                     // the picture part of the line is over
        S.in_hblank = 1; S.ev_line = S.line_start + 1232;
        if (S.vcount < 160) {
            if (!g_skip_render) ppu_line((int)S.vcount);
            for (int i = 0; i < 2; i++) { S.bgx[i] += (s16)IO(0x22 + i * 16); S.bgy[i] += (s16)IO(0x26 + i * 16); }
            dma_event(2);
        }
        if (IO(4) & 0x10) raise(1);
        return;
    }
    S.in_hblank = 0; S.line_start += 1232; S.ev_line = S.line_start + 1006;
    if (++S.vcount == 228) S.vcount = 0;
    if (S.vcount == IO(4) >> 8 && (IO(4) & 0x20)) raise(2);
    if (S.vcount == 160) {
        S.frames++; frame_done = 1;
        for (u32 i = 0; i < 2; i++) { u32 b = 0x28 + i * 16; S.bgx[i] = (s32)((IO(b) | (u32)IO(b + 2) << 16) << 4) >> 4; S.bgy[i] = (s32)((IO(b + 4) | (u32)IO(b + 6) << 16) << 4) >> 4; }
        if (IO(4) & 8) raise(0);
        dma_event(1);
    }
}
static void irq_enter(void) {
    u32 p = cpu_cpsr(C.pc & 1), ret = (C.pc & ~1u) + 4;
    cpu_set_mode(0x92 | (C.ctl & 0x40)); C.spsr[2] = p; R[14] = ret;
    R[13] -= 24;                                            // what the BIOS does before it calls the game's routine
    for (int i = 0; i < 4; i++) mw32(R[13] + (u32)i * 4, R[i]);
    mw32(R[13] + 16, R[12]); mw32(R[13] + 20, R[14]);
    R[0] = 0x4000000; R[14] = 0x138; C.pc = mr32(0x3007FFC); C.pc &= C.pc & 1 ? ~0u : ~3u;
    C.left -= 30;
}
void gba_run_frame(void) {
    frame_done = 0;
    while (!frame_done) {
        s64 now = gba_now();
        for (int k = 0; k < 64; k++) {                      // everything that is due, in order
            s64 best = S.ev_line; int w = 4;
            for (int i = 0; i < 4; i++) if (tcounts(i)) { s64 t = tnext(i); if (t < best) { best = t; w = i; } }
            if (best > now) { C.target = best; C.left = (s32)(best - now); break; }
            C.target = best; C.left = 0;                    // DMA started here counts from here
            if (w == 4) line_event(); else { S.tm[w].start = tnext(w); S.tm[w].reload = IO(0x100 + w * 4); tover(w); }
            s64 spent = gba_now() - best; now += spent;
            if (frame_done) { C.target = now; C.left = 0; break; }
        }
        u32 p = IO(0x200) & IO(0x202);
        if (p) { C.halted = 0; if ((IO(0x208) & 1) && !(C.ctl & 0x80)) irq_enter(); }
        if (frame_done) return;
        if (C.halted) { C.left = 0; continue; }
        if (C.left > 0) cpu_run();
    }
}

// ------------------------------------------------------------------ BIOS calls
static void halt(void) { C.halted = 1; kick(); }
static void lz77(u32 s, u32 d, int w) {
    u32 h = mr32(s), n = h >> 8, o = 0; s += 4; u16 acc = 0;
    static u8 win[0x1000];
    while (o < n) {
        u32 f = mr8(s++);
        for (int i = 0; i < 8 && o < n; i++, f <<= 1) {
            u32 len = 1, disp = 0;
            if (f & 0x80) { u32 a = mr8(s), b = mr8(s + 1); s += 2; len = (a >> 4) + 3; disp = ((a & 15) << 8 | b) + 1; }
            for (; len && o < n; len--, o++) {
                u8 v = disp ? win[(o - disp) & 0xFFF] : (u8)mr8(s++);
                win[o & 0xFFF] = v;
                if (!w) mw8(d + o, v); else if (o & 1) mw16(d + o - 1, acc | (u32)v << 8); else acc = v;
            }
        }
    }
    C.left -= (s32)(n * 6);
}
static void rl(u32 s, u32 d, int w) {
    u32 n = mr32(s) >> 8, o = 0; s += 4; u16 acc = 0;
    while (o < n) {
        u32 f = mr8(s++), len = (f & 127) + (f & 128 ? 3 : 1), v = f & 128 ? mr8(s++) : 0;
        for (; len && o < n; len--, o++) { u32 x = f & 128 ? v : mr8(s++); if (!w) mw8(d + o, x); else if (o & 1) mw16(d + o - 1, acc | x << 8); else acc = (u16)x; }
    }
    C.left -= (s32)(n * 5);
}
static void huff(u32 s, u32 d) {
    u32 h = mr32(s), bits = h & 15, n = h >> 8, tree = s + 5, p = s + 4 + (mr8(s + 4) + 1) * 2, acc = 0, na = 0, o = 0, node = tree;
    while (o < n) {
        u32 w = mr32(p); p += 4;
        for (int i = 31; i >= 0 && o < n; i--) {
            u32 b = w >> i & 1, v = mr8(node), next = (node & ~1u) + ((v & 63) + 1) * 2 + b;
            if (v >> (7 - b) & 1) { acc |= mr8(next) << na; na += bits; if (na == 32) { mw32(d + o, acc); o += 4; acc = na = 0; } node = tree; } else node = next;
        }
    }
    C.left -= (s32)(n * 12);
}
static void diff(u32 s, u32 d, int src, int dst) {
    u32 n = mr32(s) >> 8, v = 0; s += 4; u32 acc = 0;
    for (u32 o = 0; o < n; o += (u32)src) { v += src == 2 ? mr16(s + o) : mr8(s + o); if (src == 2) mw16(d + o, v); else if (dst == 1) mw8(d + o, v); else if (o & 1) mw16(d + o - 1, acc | (v & 255) << 8); else acc = v & 255; }
}
static void unpack(void) {
    u32 s = R[0], d = R[1], p = R[2], n = mr16(p), sb = mr8(p + 2), db = mr8(p + 3), off = mr32(p + 4), acc = 0, na = 0;
    while (n--) { u32 v = mr8(s++); for (u32 b = 0; b < 8; b += sb) { u32 x = v >> b & ((1u << sb) - 1); if (x || off >> 31) x += off & 0x7FFFFFFF; acc |= x << na; na += db; if (na >= 32) { mw32(d, acc); d += 4; acc = na = 0; } } }
}
static s16 sini(u32 a) { return (s16)lrint(sin((a & 255) * 3.14159265358979 / 128) * 16384); }
static void bgaffine(void) {
    u32 s = R[0], d = R[1];
    for (u32 n = R[2]; n--; s += 20, d += 16) {
        s32 ox = (s32)mr32(s), oy = (s32)mr32(s + 4), dx = (s16)mr16(s + 8), dy = (s16)mr16(s + 10), sx = (s16)mr16(s + 12), sy = (s16)mr16(s + 14); u32 a = mr16(s + 16) >> 8;
        s32 c = sini(a + 64), si = sini(a), pa = sx * c >> 14, pb = -(sx * si) >> 14, pc = sy * si >> 14, pd = sy * c >> 14;
        mw16(d, (u32)pa); mw16(d + 2, (u32)pb); mw16(d + 4, (u32)pc); mw16(d + 6, (u32)pd);
        mw32(d + 8, (u32)(ox - pa * dx - pb * dy)); mw32(d + 12, (u32)(oy - pc * dx - pd * dy));
    }
}
static void objaffine(void) {
    u32 s = R[0], d = R[1], st = R[3];
    for (u32 n = R[2]; n--; s += 8) {
        s32 sx = (s16)mr16(s), sy = (s16)mr16(s + 2); u32 a = mr16(s + 4) >> 8; s32 c = sini(a + 64), si = sini(a);
        mw16(d, (u32)(sx * c >> 14)); d += st; mw16(d, (u32)(-(sx * si) >> 14)); d += st; mw16(d, (u32)(sy * si >> 14)); d += st; mw16(d, (u32)(sy * c >> 14)); d += st;
    }
}
static s32 atan_(s32 i) { s32 a = -(i * i >> 14), b = 0xA9 * a >> 14; static const s16 k[6] = { 0x390, 0x91C, 0xFB6, 0x16AA, 0x2081, 0x3651 }; for (int n = 0; n < 6; n++) b = ((b + k[n]) * a) >> 14; return i * (b + 0xA2F9) >> 16; }
static u32 atan2_(s32 x, s32 y) {
    if (!y) return x >= 0 ? 0 : 0x8000;
    if (!x) return y >= 0 ? 0x4000 : 0xC000;
    if (y >= 0) { if (x >= 0) { if (x >= y) return (u32)atan_((y << 14) / x); } else if (-x >= y) return (u32)(atan_((y << 14) / x) + 0x8000); return (u32)(0x4000 - atan_((x << 14) / y)); }
    if (x <= 0) { if (-x > -y) return (u32)(atan_((y << 14) / x) + 0x8000); } else if (x >= -y) return (u32)(atan_((y << 14) / x) + 0x10000);
    return (u32)(0xC000 - atan_((x << 14) / y));
}
static void divide(s32 a, s32 b) { if (!b) { R[0] = a < 0 ? ~0u : 1; R[1] = (u32)a; R[3] = 1; return; } s32 q = a == INT32_MIN && b == -1 ? a : a / b; R[1] = (u32)a - (u32)q * (u32)b; R[0] = (u32)q; R[3] = q < 0 ? 0u - (u32)q : (u32)q; C.left -= 60; }
void gba_swi(u32 n) {
    u32 a = R[0], b = R[1], c = R[2];
    C.left -= 40;
    switch (n) {
    case 0: gba_reset(); break;
    case 1:
        if (a & 1) memset(g_ew, 0, sizeof g_ew);
        if (a & 2) memset(g_iw_ram, 0, 0x7E00);
        if (a & 4) { memset(g_pal, 0, sizeof g_pal); g_pal_dirty = 1; }
        if (a & 8) { memset(g_vram, 0, sizeof g_vram); memset(g_vram_dirty, 255, sizeof g_vram_dirty); }
        if (a & 16) { memset(g_oam, 0, sizeof g_oam); g_oam_dirty = 1; }
        if (a & 0x40) for (u32 i = 0x60; i < 0xA0; i += 2) if (i != 0x88) apu_write(i, 0);
        if (a & 0x80) { for (u32 i = 0; i < 0x60; i += 2) io_write16(i, 0); for (u32 i = 0xB0; i < 0x120; i += 2) io_write16(i, 0); io_write16(0x200, 0); io_write16(0x208, 0); }
        io_write16(0, 0x80);
        break;
    case 2: halt(); break;
    case 3: halt(); break;
    case 5: a = R[0] = 1; b = R[1] = 1; /* fall through */
    case 4: {                                               // the call is repeated until one of the wanted interrupts has come
        if (!C.waiting && a) IW16(0x3007FF8) &= (u16)~b;
        io_write16(0x208, 1);
        if (IW16(0x3007FF8) & b) { IW16(0x3007FF8) &= (u16)~b; C.waiting = 0; break; }
        C.waiting = 1; C.pc -= C.pc & 1 ? 2 : 4; halt(); break; }
    case 6: divide((s32)a, (s32)b); break;
    case 7: divide((s32)b, (s32)a); break;
    case 8: { u32 r = (u32)sqrt((double)a); while ((u64)r * r > a) r--; while ((u64)(r + 1) * (r + 1) <= a) r++; R[0] = r; C.left -= 60; break; }
    case 9: R[0] = (u32)atan_((s32)a); break;
    case 10: R[0] = atan2_((s16)a, (s16)b) & 0xFFFF; break;
    case 11: { u32 k = c & 0x1FFFFF, w = c >> 26 & 1, st = w ? 4 : 2, f = c >> 24 & 1; a &= ~(st - 1); b &= ~(st - 1);
        if (w) { u32 v = mr32(a); for (; k; k--, b += 4) { if (!f) { v = mr32(a); a += 4; } mw32(b, v); } } else { u32 v = mr16(a); for (; k; k--, b += 2) { if (!f) { v = mr16(a); a += 2; } mw16(b, v); } }
        C.left -= (s32)((c & 0x1FFFFF) * 6); break; }
    case 12: { u32 k = ((c & 0x1FFFFF) + 7) & ~7u, f = c >> 24 & 1; a &= ~3u; b &= ~3u; u32 v = mr32(a); C.left -= (s32)(k * 3); for (; k; k--, b += 4) { if (!f) { v = mr32(a); a += 4; } mw32(b, v); } break; }
    case 13: R[0] = 0xBAAE187F; break;
    case 14: bgaffine(); break;
    case 15: objaffine(); break;
    case 16: unpack(); break;
    case 17: lz77(a, b, 0); break;
    case 18: lz77(a, b, 1); break;
    case 19: huff(a, b); break;
    case 20: rl(a, b, 0); break;
    case 21: rl(a, b, 1); break;
    case 22: diff(a, b, 1, 1); break;
    case 23: diff(a, b, 1, 2); break;
    case 24: diff(a, b, 2, 2); break;
    case 25: io_write16(0x88, a ? 0x200 : 0); break;
    case 31: R[0] = (u32)(mr32(a + 4) / pow(2.0, (180.0 - b - c / 256.0) / 12.0)); break;
    }
}

// ------------------------------------------------------------------ start, save states
int gba_load(const u8 *rom, u32 size) {
    if (size < 0x100000 || (size & (size - 1))) return -1;
    g_rom = (u8 *)rom; g_rom_size = size;
    static u8 bios[0x4000];
    g_map[0] = (Region){ bios, 0x3FFF }; g_map[2] = (Region){ g_ew, 0x3FFFF }; g_map[3] = (Region){ g_iw_ram, 0x7FFF };
    g_map[5] = (Region){ g_pal, 0x3FF }; g_map[6] = (Region){ g_vram, 0x1FFFF }; g_map[7] = (Region){ g_oam, 0x3FF };
    for (int i = 8; i < 13; i++) g_map[i] = (Region){ g_rom, size - 1 };
    return 0;
}
void gba_reset(void) {
    u8 ee[sizeof S.ee_mem]; u8 bits = S.ee_bits; memcpy(ee, S.ee_mem, sizeof ee);
    static int first = 1; if (first) { memset(ee, 255, sizeof ee); first = 0; }
    ppu_sync();
    memset(&S, 0, sizeof S); memset(&C, 0, sizeof C); memset(g_iw_ram, 0, sizeof g_iw_ram); memset(g_ew, 0, sizeof g_ew);
    memset(g_vram, 0, sizeof g_vram); memset(g_pal, 0, sizeof g_pal); memset(g_oam, 0, sizeof g_oam);
    memcpy(S.ee_mem, ee, sizeof ee); S.ee_bits = bits;
    C.ctl = 0x1F; R[13] = 0x3007F00; C.sp_[2] = 0x3007FA0; C.sp_[3] = 0x3007FE0; C.pc = 0x8000000; C.z = 1;
    IO(0) = 0x80; IO(0x20) = IO(0x26) = IO(0x30) = IO(0x36) = 0x100; S.ev_line = 1006;
    apu_reset(); ppu_invalidate();
}
#define PARTS(X) X(&C, sizeof C) X(&S, sizeof S) X(g_ew, sizeof g_ew) X(g_iw_ram, sizeof g_iw_ram) X(g_vram, sizeof g_vram) X(g_pal, sizeof g_pal) X(g_oam, sizeof g_oam)
#define MAGIC 0x31414247u
size_t gba_state_size(void) { size_t n = 8;
    #define X(p, k) n += k;
    PARTS(X)
    #undef X
    return n; }
void gba_state_save(u8 *b) { u32 h[2] = { MAGIC, (u32)gba_state_size() }; memcpy(b, h, 8); b += 8;
    #define X(p, k) memcpy(b, p, k); b += k;
    PARTS(X)
    #undef X
}
int gba_state_load(const u8 *b, size_t n) {
    u32 h[2]; if (n != gba_state_size()) return -1;
    memcpy(h, b, 8); if (h[0] != MAGIC || h[1] != n) return -1;
    ppu_sync(); b += 8;
    #define X(p, k) memcpy(p, b, k); b += k;
    PARTS(X)
    #undef X
    gba_loads++; ppu_invalidate();
    return 0;
}
