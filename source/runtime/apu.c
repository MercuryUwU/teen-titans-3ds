// Sound: the four Game Boy voices and the two sample streams. Samples are made up to "now" whenever something changes.
#include "gba.h"
#define IO(a) S.io[(a) >> 1]
#define RING 8192
static s16 ring[RING][2]; static u32 ring_w, ring_r;
static int batch;           // more than 1: that many frames share one frame of sound
static u32 silent_from;
#define STEP 512            // cycles in one output sample
static void trigger(int i) {
    Psg *c = &S.ch[i]; u32 env = i == 0 ? IO(0x62) : i == 1 ? IO(0x68) : i == 3 ? IO(0x78) : 0;
    c->on = 1; c->phase = i == 3 ? 0 : c->phase; c->lfsr = 0x7FFF; c->vol = env >> 12; c->env = env >> 8 & 7;
    if (!c->len) c->len = i == 2 ? 256 : 64;
    if (i == 0) { c->sweep = IO(0x60) >> 4 & 7; if (!c->sweep) c->sweep = 8; }
    if (i != 2 && !(env >> 11)) c->on = 0;
    if (i == 2) { c->phase = 0; if (!(IO(0x70) >> 7 & 1)) c->on = 0; }
}
static u32 sweep_next(void) { u32 f = S.ch[0].freq, d = f >> (IO(0x60) & 7); return (IO(0x60) >> 3 & 1) ? f - d : f + d; }
static void seq(void) {                                 // 512 times a second
    u32 k = S.seq++ & 7;
    if (!(k & 1)) for (int i = 0; i < 4; i++) { static const u16 ctl[4] = { 0x64, 0x6C, 0x74, 0x7C }; Psg *c = &S.ch[i]; if ((IO(ctl[i]) >> 14 & 1) && c->len && !--c->len) c->on = 0; }
    if ((k == 2 || k == 6) && S.ch[0].on && (IO(0x60) >> 4 & 7) && !--S.ch[0].sweep) {
        S.ch[0].sweep = IO(0x60) >> 4 & 7; u32 f = sweep_next();
        if (f > 2047) S.ch[0].on = 0; else if (IO(0x60) & 7) { S.ch[0].freq = f; }
    }
    if (k == 7) for (int i = 0; i < 4; i++) {
        if (i == 2) continue;
        Psg *c = &S.ch[i]; u32 e = i == 0 ? IO(0x62) : i == 1 ? IO(0x68) : IO(0x78);
        if ((e >> 8 & 7) && c->env && !--c->env) { if (e >> 11 & 1) { if (c->vol < 15) c->vol++; } else if (c->vol) c->vol--; c->env = e >> 8 & 7; }
    }
}
static int voice(int i) {                               // 0-15 around 0, times 8
    Psg *c = &S.ch[i]; if (!c->on) return 0;
    static const u8 duty[4] = { 0x01, 0x03, 0x0F, 0xFC };
    if (i < 2) {
        u32 per = (2048 - c->freq) * 16; c->phase += STEP; if (c->phase >= per * 8) c->phase %= per * 8;
        return (duty[(i ? IO(0x68) : IO(0x62)) >> 6 & 3] >> (c->phase / per) & 1) ? (int)c->vol * 8 : -(int)c->vol * 8;
    }
    if (i == 2) {
        u32 two = IO(0x70) >> 5 & 1, n = two ? 64 : 32, per = (2048 - c->freq) * 8; c->phase += STEP; if (c->phase >= per * n) c->phase %= per * n;
        u32 p = c->phase / per + (IO(0x70) >> 6 & 1) * 32; p &= 63; int s = S.wave[p >> 1] >> (p & 1 ? 0 : 4) & 15; u32 v = IO(0x72);
        s = (s * 2 - 15) * 4; return v >> 15 ? s * 3 / 4 * 2 : (v >> 13 & 3) ? s * 2 >> ((v >> 13 & 3) - 1) : 0;
    }
    u32 r = IO(0x7C) & 7, per = (r ? r * 16 : 8) * 4 << ((IO(0x7C) >> 4 & 15) + 1);
    for (c->phase += STEP; c->phase >= per; c->phase -= per) { u32 b = (c->lfsr ^ c->lfsr >> 1) & 1; c->lfsr = c->lfsr >> 1 | b << 14; if (IO(0x7C) >> 3 & 1) c->lfsr = (c->lfsr & ~0x40u) | b << 6; }
    return c->lfsr & 1 ? -(int)c->vol * 8 : (int)c->vol * 8;
}
void apu_flush(void) {
    s64 now = gba_now();
    while (S.snd_time + STEP <= now) {
        S.snd_time += STEP;
        if (++S.seq_clk == 64) { S.seq_clk = 0; seq(); }
        int l = 0, r = 0;
        if (IO(0x84) >> 7 & 1) {
            u32 h = IO(0x82), m = IO(0x80);
            if (m >> 8) { int pl = 0, pr = 0; for (int i = 0; i < 4; i++) { int v = voice(i); if (m >> (8 + i) & 1) pr += v; if (m >> (12 + i) & 1) pl += v; }
                u32 sh = 2 - ((h & 3) > 2 ? 2 : (h & 3)); r = pr * (int)((m & 7) + 1) >> sh >> 3; l = pl * (int)((m >> 4 & 7) + 1) >> sh >> 3; }
            int a = S.ff[0].cur * (h >> 2 & 1 ? 4 : 2), b = S.ff[1].cur * (h >> 3 & 1 ? 4 : 2);
            if (h >> 8 & 1) r += a;
            if (h >> 9 & 1) l += a;
            if (h >> 12 & 1) r += b;
            if (h >> 13 & 1) l += b;
        }
        l = l < -512 ? -512 : l > 511 ? 511 : l; r = r < -512 ? -512 : r > 511 ? 511 : r;
        ring[ring_w % RING][0] = (s16)(l * 48); ring[ring_w++ % RING][1] = (s16)(r * 48);
    }
}
void fifo_write(int i, u32 v) { Fifo *f = &S.ff[i]; for (int k = 0; k < 4; k++, v >>= 8) if (f->n < 32) { f->fifo[(f->rd + f->n) & 31] = (s8)v; f->n++; } }
void apu_timer(int t) {
    if (!(IO(0x84) >> 7 & 1)) return;
    int done = 0;
    for (int i = 0; i < 2; i++) {
        if ((IO(0x82) >> (i ? 14 : 10) & 1) != t) continue;
        if (!done) { apu_flush(); done = 1; }
        Fifo *f = &S.ff[i];
        if (f->n) { f->cur = f->fifo[f->rd]; f->rd = (f->rd + 1) & 31; f->n--; }
        if (f->n <= 16) dma_fifo(i);
    }
}
u32 apu_status(void) { u32 v = IO(0x84) & 0x80; for (int i = 0; i < 4; i++) v |= (u32)S.ch[i].on << i; return v; }
void apu_write(u32 a, u32 v) {
    apu_flush();
    if (a >= 0x90) { u8 *p = S.wave + ((IO(0x70) >> 6 & 1) ? 0 : 16) + (a - 0x90); p[0] = (u8)v; p[1] = (u8)(v >> 8); return; }
    if (a < 0x84 && a != 0x82 && !(IO(0x84) >> 7 & 1)) return;
    IO(a) = (u16)v;
    switch (a) {
    case 0x62: case 0x68: case 0x78: S.ch[a == 0x62 ? 0 : a == 0x68 ? 1 : 3].len = 64 - (v & 63); if (!(v >> 11)) S.ch[a == 0x62 ? 0 : a == 0x68 ? 1 : 3].on = 0; break;
    case 0x72: S.ch[2].len = 256 - (v & 255); break;
    case 0x70: if (!(v >> 7 & 1)) S.ch[2].on = 0; break;
    case 0x64: case 0x6C: case 0x74: { int i = (int)(a - 0x64) >> 3; S.ch[i].freq = v & 2047; if (v >> 15) trigger(i); break; }
    case 0x7C: if (v >> 15) trigger(3); break;
    case 0x82: for (int i = 0; i < 2; i++) if (v >> (i ? 15 : 11) & 1) { S.ff[i].n = S.ff[i].rd = 0; S.ff[i].cur = 0; } IO(a) = (u16)v & 0x770F; break;
    case 0x84: IO(a) = v & 0x80; if (!(v & 0x80)) { for (u32 i = 0x60; i < 0x82; i += 2) IO(i) = 0; for (int i = 0; i < 4; i++) S.ch[i].on = 0; } break;
    }
}
void apu_reset(void) { ring_r = ring_w; IO(0x88) = 0x200; }
void apu_batch_begin(int frames) { batch = frames; }
int apu_batch_end(s16 *out, int max, int frames) {          // at 2x only the last frame is heard
    apu_flush(); (void)frames; (void)silent_from;
    int n = (int)(ring_w - ring_r), one = 549;
    if (batch > 1 && n > one) { ring_r = ring_w - (u32)one; n = one; }
    if (n > RING - 8) { ring_r = ring_w - (u32)max; n = max; }
    if (n > max) n = max;
    for (int i = 0; i < n; i++, ring_r++) { out[i * 2] = ring[ring_r % RING][0]; out[i * 2 + 1] = ring[ring_r % RING][1]; }
    return n;
}
