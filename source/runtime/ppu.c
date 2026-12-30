// Picture: modes 0-5, sprites, windows, blending, mosaic. Lines are queued with a copy of the registers and drawn from
// a copy of the video memory, so that a second core can draw while the game goes on.
#include "gba.h"
typedef struct { u16 io[0x30]; s32 bgx[2], bgy[2]; u8 y; } Line;
static struct { u8 vram[0x18000]; u8 oam[0x400]; } V __attribute__((aligned(8)));
static Line queue[160];
volatile int ppu_queued, ppu_drawn; static int ppu_taken;
void (*ppu_kick)(void); void (*ppu_sleep)(void);
static int pal_gen; static int q_palgen[160]; static u16 pal_store[8][512] __attribute__((aligned(8)));

#define CLEAR 0x80000000u
typedef struct { u32 bg[4][248]; u32 obj[240]; u8 win[240] __attribute__((aligned(4))); u8 objwin[240]; } Ctx;      // a pixel: colour, CLEAR = nothing there
static Ctx ctxs[2];

static void text_bg(Ctx *c, const Line *l, const u16 *pal, int b) {
    u32 ct = l->io[4 + b], x0 = l->io[8 + b * 2] & 511, y = (l->io[9 + b * 2] & 511), ly = l->y;
    if (ct >> 6 & 1) ly -= ly % ((l->io[0x26] >> 4 & 15) + 1u);
    y = (y + ly) & 511;
    u32 sz = ct >> 14, map = (ct >> 8 & 31) * 0x800, chr = (ct >> 2 & 3) * 0x4000;
    if (sz >> 1) { if (y & 256) map += sz == 3 ? 0x1000 : 0x800; }
    const u16 *row = (const u16 *)(const void *)(V.vram + map + (y >> 3 & 31) * 64);
    u32 *o = c->bg[b], fine = x0 & 7; int n = (int)(240 + fine + 7) >> 3; u32 tx = x0 >> 3;
    u32 tmp[256], *p = tmp;
    for (; n--; tx++, p += 8) {
        const u16 *r = row + (tx & 31) + ((sz & 1) && (tx & 32) ? 0x400 : 0);
        u32 e = (const u8 *)r < V.vram + 0x10000 ? *r : 0, ty = e & 0x800 ? 7 - (y & 7) : y & 7;
        if (ct >> 7 & 1) {
            u32 a = chr + (e & 1023) * 64 + ty * 8; if (a >= 0x10000) { for (int i = 0; i < 8; i++) p[i] = CLEAR; continue; }
            const u8 *g = V.vram + a;
            if (!(*(const u32 *)(const void *)g | *(const u32 *)(const void *)(g + 4))) { for (int i = 0; i < 8; i++) p[i] = CLEAR; continue; }
            if (e & 0x400) for (int i = 0; i < 8; i++) p[i] = g[7 - i] ? pal[g[7 - i]] : CLEAR; else for (int i = 0; i < 8; i++) p[i] = g[i] ? pal[g[i]] : CLEAR;
        } else {
            u32 a = chr + (e & 1023) * 32 + ty * 4, w = a < 0x10000 ? *(const u32 *)(const void *)(V.vram + a) : 0; const u16 *q = pal + (e >> 12) * 16;
            if (!w) { for (int i = 0; i < 8; i++) p[i] = CLEAR; continue; }
            if (e & 0x400) { for (int i = 7; i >= 0; i--, w >>= 4) p[i] = w & 15 ? q[w & 15] : CLEAR; } else for (int i = 0; i < 8; i++, w >>= 4) p[i] = w & 15 ? q[w & 15] : CLEAR;
        }
    }
    memcpy(o, tmp + fine, 240 * 4);
}
static void affine_bg(Ctx *c, const Line *l, const u16 *pal, int b) {
    int k = b - 2; u32 ct = l->io[4 + b]; s32 x = l->bgx[k], y = l->bgy[k], dx = (s16)l->io[0x10 + k * 8], dy = (s16)l->io[0x12 + k * 8]; u32 *o = c->bg[b];
    int mode = l->io[0] & 7;
    if (mode <= 2) {
        u32 sh = 4 + (ct >> 14), size = 8u << sh, map = (ct >> 8 & 31) * 0x800, chr = (ct >> 2 & 3) * 0x4000;
        for (int i = 0; i < 240; i++, x += dx, y += dy) {
            u32 px = (u32)(x >> 8), py = (u32)(y >> 8);
            if (px >= size || py >= size) { if (!(ct >> 13 & 1)) { o[i] = CLEAR; continue; } px &= size - 1; py &= size - 1; }
            u32 t = V.vram[(map + (py >> 3 << sh) + (px >> 3)) & 0xFFFF], v = V.vram[(chr + t * 64 + (py & 7) * 8 + (px & 7)) & 0xFFFF];
            o[i] = v ? pal[v] : CLEAR;
        }
        return;
    }
    u32 pg = (l->io[0] >> 4 & 1) * 0xA000, w = mode == 5 ? 160 : 240, h = mode == 5 ? 128 : 160;
    for (int i = 0; i < 240; i++, x += dx, y += dy) {
        u32 px = (u32)(x >> 8), py = (u32)(y >> 8);
        if (px >= w || py >= h) { o[i] = CLEAR; continue; }
        if (mode == 4) { u32 v = V.vram[pg + py * 240 + px]; o[i] = v ? pal[v] : CLEAR; }
        else o[i] = *(u16 *)(void *)(V.vram + (mode == 5 ? pg : 0) + (py * w + px) * 2) & 0x7FFF;
    }
}
#define O_SEMI 0x10000u
#define O_PRIO 17
static int sprites(Ctx *c, const Line *l, const u16 *pal) {        // returns bit 0 sprites, bit 1 sprite window
    static const u8 W[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } }, H[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };
    int any = 0, budget = l->io[0] & 0x20 ? 954 : 1210; const u16 *oa = (const u16 *)(const void *)V.oam; u32 oned = l->io[0] >> 6 & 1, bitmap = (l->io[0] & 7) > 2;
    for (int i = 0; i < 128 && budget > 0; i++, oa += 4) {
        u32 a0 = oa[0], a1 = oa[1], a2 = oa[2], md = a0 >> 8 & 3, gm = a0 >> 10 & 3, sp = a0 >> 14;
        if (md == 2 || sp == 3 || gm == 3) continue;
        int w = W[sp][a1 >> 14], h = H[sp][a1 >> 14], bw = md == 3 ? w * 2 : w, bh = md == 3 ? h * 2 : h, y = (l->y - (int)(a0 & 255)) & 255, x = (int)(a1 & 511);
        if (y >= bh) continue;
        if (x >= 240) x -= 512;
        budget -= md & 1 ? bw * 2 + 10 : w;
        if (x + bw <= 0) continue;
        if (!any) { for (int k = 0; k < 240; k++) c->obj[k] = CLEAR; memset(c->objwin, 0, 240); any = 1; }
        if (a0 >> 12 & 1) { int m = (l->io[0x26] >> 12) + 1; int t = y - l->y % m; if (t >= 0) y = t; }
        u32 c8 = a0 >> 13 & 1, tile = a2 & 1023, prio = a2 >> 10 & 3, step = oned ? (u32)w >> 3 << c8 : 32; const u16 *q = pal + 256 + (c8 ? 0 : (a2 >> 12) * 16);
        if (gm == 2) any |= 2; else any |= 16 << prio;
        u32 flag = prio << O_PRIO | (gm == 1 ? O_SEMI : 0);
        s32 pa = 256, pc = 0, u, v; 
        if (md & 1) { const s16 *m = (const s16 *)(const void *)(V.oam + (a1 >> 9 & 31) * 32 + 6); s32 pb, pd; pa = m[0]; pb = m[4]; pc = m[8]; pd = m[12]; u = pa * -(bw / 2) + pb * (y - bh / 2) + (w << 7); v = pc * -(bw / 2) + pd * (y - bh / 2) + (h << 7); }
        else { if (a1 >> 13 & 1) y = h - 1 - y; u = 0; v = y << 8; }
        int flip = !(md & 1) && (a1 >> 12 & 1), k0 = x < 0 ? -x : 0, k1 = x + bw > 240 ? 240 - x : bw;
        if (!(md & 1)) {
            u32 ty = (u32)y >> 3, fy = (u32)y & 7;
            for (int k = k0; k < k1; ) {
                int sx = flip ? w - 1 - k : k; u32 t = tile + ty * step + ((u32)(sx >> 3) << c8), a = 0x10000 + (t & 1023) * 32;
                if (bitmap && (t & 1023) < 512) { k++; continue; }
                int fx = sx & 7, run = flip ? fx + 1 : 8 - fx; if (run > k1 - k) run = k1 - k;
                if (c8) { const u8 *g = V.vram + (a + fy * 8 < 0x18000 ? a + fy * 8 : 0x17FF8);
                    for (; run--; k++, fx += flip ? -1 : 1) { u32 p = g[fx]; if (!p) continue; if (gm == 2) c->objwin[x + k] = 1; else if (c->obj[x + k] == CLEAR || (c->obj[x + k] >> O_PRIO) > prio) c->obj[x + k] = q[p] | flag; } }
                else { u32 g = *(const u32 *)(const void *)(V.vram + a + fy * 4); if (!g) { k += run; continue; }
                    for (; run--; k++, fx += flip ? -1 : 1) { u32 p = g >> (fx * 4) & 15; if (!p) continue; if (gm == 2) c->objwin[x + k] = 1; else if (c->obj[x + k] == CLEAR || (c->obj[x + k] >> O_PRIO) > prio) c->obj[x + k] = q[p] | flag; } }
            }
        } else {
            u += pa * k0; v += pc * k0;
            for (int k = k0; k < k1; k++, u += pa, v += pc) {
                u32 sx = (u32)(u >> 8), sy = (u32)(v >> 8); if (sx >= (u32)w || sy >= (u32)h) continue;
                u32 t = tile + (sy >> 3) * step + ((sx >> 3) << c8), a = 0x10000 + (t & 1023) * 32, p; if (bitmap && (t & 1023) < 512) continue;
                if (c8) p = a + (sy & 7) * 8 + (sx & 7) < 0x18000 ? V.vram[a + (sy & 7) * 8 + (sx & 7)] : 0; else p = V.vram[a + (sy & 7) * 4 + ((sx & 7) >> 1)] >> ((sx & 1) * 4) & 15;
                if (!p) continue;
                if (gm == 2) c->objwin[x + k] = 1; else if (c->obj[x + k] == CLEAR || (c->obj[x + k] >> O_PRIO) > prio) c->obj[x + k] = q[p] | flag;
            }
        }
    }
    return any;
}
static inline u16 to565(u32 c) { return (u16)((c & 31) << 11 | (c & 0x3E0) << 1 | (c & 0x200) >> 4 | (c >> 10 & 31)); }
static u32 blend(u32 a, u32 b, u32 ea, u32 eb) {
    u32 r = ((a & 31) * ea + (b & 31) * eb) >> 4, g = ((a >> 5 & 31) * ea + (b >> 5 & 31) * eb) >> 4, l = ((a >> 10 & 31) * ea + (b >> 10 & 31) * eb) >> 4;
    return (r > 31 ? 31 : r) | (g > 31 ? 31 : g) << 5 | (l > 31 ? 31 : l) << 10;
}
static u32 bright(u32 a, u32 e, int down) {
    u32 r = a & 31, g = a >> 5 & 31, b = a >> 10 & 31;
    if (down) { r -= r * e >> 4; g -= g * e >> 4; b -= b * e >> 4; } else { r += (31 - r) * e >> 4; g += (31 - g) * e >> 4; b += (31 - b) * e >> 4; }
    return r | g << 5 | b << 10;
}
static inline bool in_win(u32 v, u32 p) { u32 a = v >> 8, b = v & 255; return a <= b ? p >= a && p < b : p >= a || p < b; }
static void draw_line(Ctx *c, const Line *l, const u16 *pal) {
    u32 dc = l->io[0], y = l->y; u16 *out = g_fb[y];
    if (dc >> 7 & 1) { memset(out, 255, 480); return; }
    int mode = dc & 7, order[4], n = 0; u32 on = dc >> 8 & 15;
    on &= mode == 0 ? 15 : mode == 1 ? 7 : mode == 2 ? 12 : 4;
    for (int p = 3; p >= 0; p--) for (int b = 3; b >= 0; b--) if ((on >> b & 1) && (l->io[4 + b] & 3) == p) order[n++] = b;   // back to front
    for (int i = 0; i < n; i++) {
        int b = order[i];
        if (mode == 0 || (mode == 1 && b < 2)) text_bg(c, l, pal, b); else affine_bg(c, l, pal, b);
        u32 m = (l->io[0x26] & 15) + 1u; if ((l->io[4 + b] >> 6 & 1) && m > 1) for (u32 x = 0; x < 240; x++) if (x % m) c->bg[b][x] = c->bg[b][x - 1];
    }
    int ob = dc >> 12 & 1 ? sprites(c, l, pal) : 0; if (!(ob & 1)) ob = 0;
    u32 bl = l->io[0x28], fx = bl >> 6 & 3, t1 = bl & 63, t2 = bl >> 8 & 63, ea = l->io[0x29] & 31, eb = l->io[0x29] >> 8 & 31, ey = l->io[0x2A] & 31;
    if (ea > 16) ea = 16;
    if (eb > 16) eb = 16;
    if (ey > 16) ey = 16;
    bool win = dc >> 13 & 7, semi = ob & 1;
    if (win) {
        u8 outm = l->io[0x25] & 63; memset(c->win, outm, 240);
        if ((dc >> 15) && (ob & 2)) for (int x = 0; x < 240; x++) if (c->objwin[x]) c->win[x] = l->io[0x25] >> 8 & 63;
        for (int w = 1; w >= 0; w--) if (dc >> (13 + w) & 1) {
            u32 v = l->io[0x22 + w]; if (!in_win((v >> 8 << 8) | ((v & 255)), y) ) continue;
            u32 h = l->io[0x20 + w], a = h >> 8, b = h & 255; u8 m = l->io[0x24] >> (w * 8) & 63;
            if (b > 240) b = 240;
            if (a <= b) { if (a < b) memset(c->win + a, m, b - a); } else { memset(c->win, m, b); if (a < 240) memset(c->win + a, m, 240 - a); }
        }
    }
    if (win) {                          // often one window covers the whole line
        const u32 *q = (const u32 *)(const void *)c->win; int i = 1; while (i < 60 && q[i] == q[0]) i++;
        u32 m = q[0] & 255;
        if (i == 60 && q[0] == m * 0x01010101u) {
            int k = 0; for (int j = 0; j < n; j++) if (m >> order[j] & 1) order[k++] = order[j];
            n = k; win = false; if (!(m >> 4 & 1)) semi = false;
            if (!(m >> 5 & 1)) fx = 0;
        }
    }
    if ((fx > 1 && !ey) || !t1) fx = 0;
    u32 back = pal[0] & 0x7FFF;
    if (!win && !fx && !semi) {         // nothing but layers
        u16 *restrict o = out; u16 bk = to565(back);
        if (!n) for (int x = 0; x < 240; x++) o[x] = bk;
        for (int i = 0; i < n; i++) { const u32 *g = c->bg[order[i]]; if (!i) for (int x = 0; x < 240; x++) { u32 p = g[x]; o[x] = (s32)p < 0 ? bk : to565(p); } else for (int x = 0; x < 240; x++) { u32 p = g[x]; if ((s32)p >= 0) o[x] = to565(p); } }
        return;
    }
    // back to front: top is what shows, sec what is under it (only kept when something is see-through)
    static const u32 TAG = 1u << 20; u32 top[240], sec[240]; const u8 *wm = c->win; bool alpha = semi || fx == 1;
    for (int x = 0; x < 240; x++) top[x] = back | 5 * TAG;
    if (alpha) memcpy(sec, top, sizeof sec);
    #define PUT(cond, val) for (int x = 0; x < 240; x++) { u32 p = src[x]; if (cond) { if (alpha) sec[x] = top[x]; top[x] = val; } }
    #define LAYER(cond, val) do { if (alpha) { if (win) PUT((cond) && (wm[x] & bit), val) else PUT(cond, val) } else if (win) PUT((cond) && (wm[x] & bit), val) else PUT(cond, val) } while (0)
    for (int pr = 3, i = 0; pr >= 0; pr--) {
        for (; i < n && (l->io[4 + order[i]] & 3) == pr; i++) { const u32 *src = c->bg[order[i]], tag = (u32)order[i] * TAG; u32 bit = 1u << order[i]; LAYER((s32)p >= 0, p | tag); }
        if (semi && (ob >> (4 + pr) & 1)) { const u32 *src = c->obj; u32 bit = 16; LAYER((p & (CLEAR | 3u << O_PRIO)) == (u32)pr << O_PRIO, p | 4 * TAG); }
    }
    u32 last = ~0u, lsec = ~0u; u16 res = 0;
    for (int x = 0; x < 240; x++) {
        u32 a = top[x], la = a >> 20;
        if (win && !(wm[x] >> 5 & 1)) la |= 8;                      // no effects here
        else if (a == last && (!alpha || sec[x] == lsec)) { out[x] = res; continue; }
        u32 r = a & 0x7FFF, lb = alpha ? sec[x] >> 20 : 5;
        if ((a & O_SEMI) && (t2 >> lb & 1)) r = blend(a, sec[x], ea, eb);
        else if (la < 8 && (t1 >> la & 1)) { if (fx == 1) { if ((t2 >> lb & 1) && la != 5) r = blend(a, sec[x], ea, eb); } else if (fx) r = bright(r, ey, fx == 3); }
        out[x] = res = to565(r); if (la < 8) { last = a; if (alpha) lsec = sec[x]; }
    }
}

// ------------------------------------------------------------------ line queue
static int draw_one(Ctx *c) {
    int t = __atomic_load_n(&ppu_taken, __ATOMIC_ACQUIRE);
    do if (t == __atomic_load_n(&ppu_queued, __ATOMIC_ACQUIRE)) return 0;
    while (!__atomic_compare_exchange_n(&ppu_taken, &t, t + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    int i = t % 160; draw_line(c, &queue[i], pal_store[q_palgen[i]]);
    __atomic_add_fetch(&ppu_drawn, 1, __ATOMIC_ACQ_REL);
    return 1;
}
void ppu_wait(void) {
    if (ppu_kick) ppu_kick();
    while (draw_one(&ctxs[1])) ;
    while (__atomic_load_n(&ppu_drawn, __ATOMIC_ACQUIRE) != ppu_queued) if (ppu_sleep) ppu_sleep();
}
void ppu_worker(void) { while (draw_one(&ctxs[0])) ; }
void ppu_invalidate(void) { memset(g_vram_dirty, 255, sizeof g_vram_dirty); g_pal_dirty = g_oam_dirty = 1; }
void ppu_line(int y) {
    if (g_vram_dirty[0] | g_vram_dirty[1] | g_vram_dirty[2] | g_oam_dirty) {
        ppu_sync();
        for (int k = 0; k < 3; k++) { for (u32 d = g_vram_dirty[k]; d; d &= d - 1) { u32 i = ((u32)k * 32 + (u32)__builtin_ctz(d)) * 1024; memcpy(V.vram + i, g_vram + i, 1024); } g_vram_dirty[k] = 0; }
        if (g_oam_dirty) { memcpy(V.oam, g_oam, sizeof V.oam); g_oam_dirty = 0; }
    }
    if (g_pal_dirty) { if (++pal_gen == 8) { ppu_sync(); pal_gen = 0; } memcpy(pal_store[pal_gen], g_pal, 1024); g_pal_dirty = 0; }
    int q = ppu_queued; if (q - ppu_drawn >= 156) ppu_wait();
    Line *l = &queue[q % 160]; memcpy(l->io, S.io, sizeof l->io); memcpy(l->bgx, S.bgx, sizeof l->bgx); memcpy(l->bgy, S.bgy, sizeof l->bgy); l->y = (u8)y; q_palgen[q % 160] = pal_gen;
    __atomic_store_n(&ppu_queued, q + 1, __ATOMIC_RELEASE);
    if (!ppu_kick) { while (draw_one(&ctxs[1])) ; } else if ((q & 7) == 0 || y == 159) ppu_kick();
}
