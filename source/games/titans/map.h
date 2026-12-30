// The Map page of Teen Titans 1 and 2: both games keep their levels in the same way, so games/tt1/panel.c and
// games/tt2/panel.c only say where things are, what the places are called and which colour the bottom screen has.
//
// The ROM holds one data block (at BASE). Its first words are offsets of lists: 0 room files, 5 palettes, 8 wall shapes,
// 9 wall types, WORLDS the levels. A level is a list of rooms, each at its own place on one big sheet, measured in chunks
// of 256 x 256 dots; the last picture layer of a room also has the walls: 16 x 16 wall types for every chunk.
// The map is drawn from the walls: the room the player is in is bright, rooms seen before are lighter than the others.
// Walls are mostly hollow in the ROM, so the space where one can walk is found by filling it from the places of the
// objects. No hints: only the level and a white dot for the player.
// Teen Titans 2 (ONE_FILE) has no sheets: a level is one room file. There the space around the player is bright, and
// what has been seen is kept for squares of 128 dots.
#include "panel.h"
#include <stdlib.h>
#ifdef ONE_FILE
#define ONE_SEEN level < 0
#else
#define ONE_SEEN !seen || level < 0
#endif
#ifndef WORLDS
#define WORLDS 12
#endif
const char *const panel_tabs[] = { "Map", NULL };

#define ROM(o) (g_rom + BASE + (o))
static u32 r32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static int r16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rw(u32 o) { return o < 0x1000000 - BASE - 4 ? r32(ROM(o)) : 0; }

enum { GW = 128, GH = 64, CMAX = 400, RMAX = 128, HEAD = 24 };
typedef struct { u8 x, y, w, h, lx, ly; u32 id, layer[4]; } Room;         // lx, ly: where it begins in its layers
typedef struct { u8 c[64][64]; } Cells;          // 4 x 4 dots each: 0 wall, 1 empty, 2 the player can get there
static Room room[RMAX]; static int nroom, level = -1, here = -1;
static s16 grid[GW][GH], slot[GW][GH];          // room + 1, cells + 1
static s16 near[CMAX][4];                       // the cells to the right, left, below, above
static Cells *cells; static int ncells; static u32 *stack;
static int far, seen;
u8 panel_keep[PANEL_KEEP];                      // rooms seen, a bit each; the base saves it with the game

static int load_room(u32 o, Room *r) {
    const u8 *p = ROM(o);
    r->id = r32(p); r->lx = r->ly = 0; r->x = p[8]; r->y = p[10]; r->w = p[12]; r->h = p[14];
    for (int i = 0; i < 4; i++) r->layer[i] = r32(p + 20 + 8 * i);
    return r->w && r->h && r->x + r->w <= GW && r->y + r->h <= GH;
}
static const u8 *file(u32 id) { return ROM(rw(rw(0) + 4 * id)); }        // a room's file; it starts with its name
static int is_filler(u32 id) { char n[25]; memcpy(n, file(id), 24); n[24] = 0; return strstr(n, "Fil") || strstr(n, "fil") || strstr(n, "_Wa") || strstr(n, "_Sky"); }

// ------------------------------------------------------------------ walls
static void load_cells(const Room *r) {
    const u8 *d = ROM(r->layer[2]); u32 wall = r->layer[2] ? r32(d + 0x14) : 0; int dw = r16(d + 4) * d[2] >> 5, dh = r16(d + 6) * d[3] >> 5;
    for (int y = 0; y < r->h; y++) for (int x = 0; x < r->w; x++) {
        if (ncells >= CMAX) return;
        Cells *c = &cells[ncells]; slot[r->x + x][r->y + y] = (s16)++ncells; memset(c, 1, sizeof *c);
#ifdef ONE_FILE                                 // one byte for 16 x 16 dots, line after line over the whole level
        int W = r16(d + 4), H = r16(d + 6), X = (x + r->lx) * 16, Y = (y + r->ly) * 16; static u8 m[256]; (void)dw; (void)dh;
        for (int k = 0; k < 256; k++) { int u = X + (k & 15), v = Y + (k >> 4); m[k] = 0; if (u < W && v < H) m[k] = *ROM(wall + (u32)(v * W + u)); else for (int a = 0; a < 16; a++) c->c[(k >> 4) * 4 + (a >> 2)][(k & 15) * 4 + (a & 3)] = 0; }
#else
        if (!wall || x + r->lx >= dw || y + r->ly >= dh) continue;
        const u8 *m = ROM(rw(wall + 4 * (u32)((y + r->ly) * dw + x + r->lx)) + 1);
#endif
        for (int k = 0; k < 256; k++) {
            const u8 *t = ROM(rw(36) + 4 * m[k]), *s = ROM(rw(32) + 4 * r16(t + 2)); int kind = t[0] & 15;
            if (kind) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++)
                if (kind == 1 || (kind == 2 && s[(a * 4 + 2) * 16 + b * 4 + 2])) c->c[(k >> 4) * 4 + a][(k & 15) * 4 + b] = 0;
        }
    }
}
#ifdef ONE_FILE
static int lw, lh;                              // the level's size in chunks
#endif
static u8 *cell(int x, int y) {                 // in steps of 4 dots; NULL outside of all rooms
    if (x < 0 || y < 0 || x >= GW * 64 || y >= GH * 64) return NULL;
    int s = slot[x >> 6][y >> 6]; return s ? &cells[s - 1].c[y & 63][x & 63] : NULL;
}
static int flood(int x, int y, int from, int to) {              // paint everything open around x, y
    u8 *c = cell(x, y), *base = cells[0].c[0]; int n = 0; if (!c || *c != from) return 0;
    #define GO(I) { u32 q_ = (I); if (base[q_] == from) { base[q_] = (u8)to; stack[n++] = q_; } }
    GO((u32)(c - base))
    while (n) {
        u32 p = stack[--n], u = p & 63, v = p >> 6 & 63; const s16 *nb = near[p >> 12];     // chunk, line, column
        if (u < 63) GO(p + 1) else if (nb[0]) GO((u32)(nb[0] - 1) << 12 | v << 6)
        if (u) GO(p - 1) else if (nb[1]) GO((u32)(nb[1] - 1) << 12 | v << 6 | 63)
        if (v < 63) GO(p + 64) else if (nb[2]) GO((u32)(nb[2] - 1) << 12 | u)
        if (v) GO(p - 64) else if (nb[3]) GO((u32)(nb[3] - 1) << 12 | 63 << 6 | u)
    }
    return 1;
}
// Spaces that hold two objects or more are rooms; the inside of a rock holds none, or one by mistake.
static void find_space(void) {
    static struct { s16 x, y, used; } o[4000]; int n = 0;
    for (int x = 0; x < GW; x++) for (int y = 0; y < GH; y++) if (slot[x][y]) {
        s16 *q = near[slot[x][y] - 1];
        q[0] = x < GW - 1 ? slot[x + 1][y] : 0; q[1] = x ? slot[x - 1][y] : 0; q[2] = y < GH - 1 ? slot[x][y + 1] : 0; q[3] = y ? slot[x][y - 1] : 0;
    }
    for (int i = 0; i < nroom; i++) {
#ifdef ONE_FILE
        if (i) break;
        Room whole = room[0]; whole.w = (u8)lw; whole.h = (u8)lh; const Room *r = &whole;
#else
        const Room *r = &room[i]; if (!slot[r->x][r->y]) continue;
#endif
        const u8 *a = file(r->id); int cn = r16(a + 0x4C) * r16(a + 0x4E); u32 t = r32(a + 0x50), last = 0;
        for (int k = 0; k < cn; k++) {
            u32 p = rw(t + 4 * (u32)k); if (p == last) continue;
            last = p; const u8 *q = ROM(p); int m = r16(q + 4);
            for (int j = 0; j < m && n < 4000; j++) {
                const u8 *e = q + 8 + 0x1C * j; int x = (s16)r16(e + 0x14) >> 2, y = ((s16)r16(e + 0x16) - 12) >> 2;
                if (x < 0 || y < 0 || x >= r->w * 64 || y >= r->h * 64) continue;
                x += r->x * 64; y += r->y * 64; u8 *c = cell(x, y);
                if (c && *c) { o[n].x = (s16)x; o[n].used = 0; o[n++].y = (s16)y; }
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (!flood(o[i].x, o[i].y, 1, 2)) continue;
        int m = 0; for (int k = i; k < n; k++) if (!o[k].used && *cell(o[k].x, o[k].y) == 2) { o[k].used = 1; m++; }
        if (m < 2) flood(o[i].x, o[i].y, 2, 4);
    }
}

// ------------------------------------------------------------------ the level
static int bx0, by0, bx1, by1;                  // the part of the sheet that is used, in dots
static int stage;                               // rooms whose walls are read; -1 all done
#ifdef ONE_FILE
static int level_size(int l, int *w, int *h) {  // in chunks; 0 when it has no walls
    const u8 *a = file((u32)l); u32 o = r32(a + 0x44); const u8 *d = ROM(o);
    if (!o || !r32(d + 0x14)) return 0;
    *w = (r16(d + 4) + 15) >> 4; *h = (r16(d + 6) + 15) >> 4;
    return *w * *h <= RMAX ? *w * *h : 0;
}
static void load_level(int l) {
    level = l; nroom = 0; ncells = 0; here = -1; stage = 0; memset(grid, 0, sizeof grid); memset(slot, 0, sizeof slot);
    if (!level_size(l, &lw, &lh)) { lw = lh = 0; return; }
    for (int y = 0; y < lh; y++) for (int x = 0; x < lw; x++) {
        Room *r = &room[nroom++]; memset(r, 0, sizeof *r); r->id = (u32)l; r->x = r->lx = (u8)x; r->y = r->ly = (u8)y; r->w = r->h = 1;
        r->layer[2] = r32(file((u32)l) + 0x44); grid[x][y] = nroom;
    }
}
static int seen_bit(int r) { int n = 0, w, h; for (int i = 0; i < level; i++) if (HAS_MAP(i)) n += level_size(i, &w, &h); return (n + r) & (PANEL_KEEP * 8 - 1); }
#else
static int seen_bit(int r) { return level * RMAX + r; }
static void load_level(int l) {
    u32 w = rw(rw(4 * WORLDS) + 4 * l + WORLD0);
    level = l; nroom = 0; ncells = 0; here = -1; stage = 0; memset(grid, 0, sizeof grid); memset(slot, 0, sizeof slot);
    int n = rw(w + 4);
    for (int i = 0; i < n && nroom < RMAX; i++) {
        Room *r = &room[nroom];
        if (!load_room(rw(w + 8 + 4 * i), r)) { r->w = r->h = 0; }
        nroom++;                                // the number in the ROM's list
        if (!is_filler(r->id)) for (int x = r->x; x < r->x + r->w; x++) for (int y = r->y; y < r->y + r->h; y++) grid[x][y] = nroom;
    }
}
#endif
static void measure(void) {
    bx0 = by0 = 1 << 20; bx1 = by1 = 0;
    for (int x = 0; x < GW; x++) for (int y = 0; y < GH; y++) if (slot[x][y]) {
        const Cells *c = &cells[slot[x][y] - 1];
        for (int v = 0; v < 64; v++) for (int u = 0; u < 64; u++) if (c->c[v][u] == 2) {
            int a = x * 256 + u * 4, b = y * 256 + v * 4;
            if (a < bx0) bx0 = a;
            if (a + 4 > bx1) bx1 = a + 4;
            if (b < by0) by0 = b;
            if (b + 4 > by1) by1 = b + 4;
        }
    }
}
static int load_some(void) {                    // 1 when there is more to do
    if (stage < 0) return 0;
    if (stage < nroom) { for (int k = 0; k < 3 && stage < nroom; k++, stage++) if (room[stage].w && !is_filler(room[stage].id)) load_cells(&room[stage]); return 1; }
    find_space(); stage = -1; measure(); return 0;
}
// Where the shown part begins: the player in the middle, but little empty space beyond the level's edges.
static int view(int p, int a, int b, int size, int k) {
    int m = 20, lo = a * k / 256 - m, hi = b * k / 256 + m - size, v = p * k / 256 - size / 2;
    return hi < lo ? (lo + hi) / 2 : v < lo ? lo : v > hi ? hi : v;
}
static int is_seen(int r) { int b = seen_bit(r); return panel_keep[b >> 3] >> (b & 7) & 1; }
// Where the player is: the room whose place holds him and whose layers are the ones on the screen.
static u32 ew(u32 a) { a -= 0x2000000; return a < 0x3FFFC ? r32(pew + a) : 0; }
#ifdef ONE_FILE
static int find_place(int *px, int *py) {
    u32 obj = ew(PLAYER), f = ew(LEVEL_FILE); int l = -1;
    if (obj >> 24 != 2 || f >> 24 != 8) return 0;
    for (int i = 0; i < NFILE && l < 0; i++) if (HAS_MAP(i) && file((u32)i) == g_rom + (f - 0x8000000)) l = i;
    if (l < 0) return 0;
    if (l != level) load_level(l);
    *px = (s32)ew(obj + 0x14) >> 8; *py = (s32)ew(obj + 0x18) >> 8;
    int cx = *px >> 8, cy = (*py - 20) >> 8;
    if (cx < 0 || cy < 0 || cx >= lw || cy >= lh) return 0;
    here = cy * lw + cx; return 1;
}
#else
static int find_place(int *px, int *py) {
    u32 obj = ew(PLAYER), on[4]; int n = 0;
    if (obj >> 24 != 2) return 0;
    *px = (s32)ew(obj + 0x14) >> 8; *py = (s32)ew(obj + 0x18) >> 8;
    int cx = *px >> 8, cy = *py >> 8;
    if (cx < 0 || cy < 0 || cx >= GW || cy >= GH) return 0;
    for (u32 l = ew(LAYERS), k = 0; l && k < 4; l = ew(l), k++) {
        u32 d = ew(ew(ew(l + 0x858 + 0x14)) + 0x10);        // layer, its window of chunks, a chunk, the packed layer in the ROM
        if (d >> 24 == 8) on[n++] = d - 0x8000000 - BASE;
    }
    if (!n) return 0;
    for (int t = -1; t < NWORLD; t++) {                     // the level shown now first
        int l = t < 0 ? level : t;
        if (l < 0) continue;
        u32 w = rw(rw(4 * WORLDS) + 4 * l + WORLD0); int m = rw(w + 4);
        for (int i = 0; i < m && i < RMAX; i++) {
            Room r; if (!load_room(rw(w + 8 + 4 * i), &r)) continue;
            if (cx < r.x || cy < r.y || cx >= r.x + r.w || cy >= r.y + r.h) continue;
            for (int k = 0; k < 4; k++) for (int j = 0; j < n; j++) if (r.layer[k] && r.layer[k] == on[j]) {
                if (l != level) load_level(l);
                here = i; return 1;
            }
        }
    }
    if (level >= 0) {                                       // between two rooms the old one's pictures are still there
        int g = grid[cx][cy], same = 0;
        for (int i = 0; i < nroom && g; i++) for (int k = 0; k < 4; k++) for (int j = 0; j < n; j++) same |= room[i].layer[k] && room[i].layer[k] == on[j];
        if (g && same) { here = g - 1; return 1; }
    }
    return 0;
}
#endif

// ------------------------------------------------------------------ the page
int panel_tap(int tab, int x, int y) { (void)tab; (void)x; (void)y; far = !far; return 1; }
static int zoom;                                // cells for one dot of the map: 1, 2 or 4
static int open_at(int x, int y) {              // one dot of the map: 0 rock, otherwise the room + 1
    const u8 *c;
    if (x < 0 || y < 0 || !(c = cell(x * zoom, y * zoom))) return 0;
    int g = grid[x * zoom >> 6][y * zoom >> 6];
    if (zoom == 1) return *c == 2 ? g : 0;
    if (zoom == 2) return c[0] == 2 && c[1] == 2 && c[64] == 2 && c[65] == 2 ? g : 0;
    int n = 0; for (int v = 0; v < 4; v++) for (int u = 0; u < 4; u++) n += c[v * 64 + u] == 2;     // thin walls stay, thin passages too
    return n >= 10 ? g : 0;
}
#ifdef ONE_FILE
enum { NW = 72, NH = 52 };                      // the space around the player, in cells
static u8 around[NW][NH]; static int ax, ay;
static int seen_at(int x, int y) { static int l = -1, base; if (l != level) { l = level; base = seen_bit(0) * 4; } int b = base + (y >> 5) * lw * 2 + (x >> 5); return b < PANEL_KEEP * 8 ? b : 0; }
static void look_around(int x, int y) {         // x, y = the player's cell
    static u8 q[NW * NH][2]; static u16 count[4][4]; int n = 0, i = 0;
    memset(around, 0, sizeof around); memset(count, 0, sizeof count); ax = x - NW / 2; ay = y - NH / 2;
    #define LOOK(X, Y) { int x_ = (X), y_ = (Y); const u8 *c_; if (x_ >= 0 && y_ >= 0 && x_ < NW && y_ < NH && !around[x_][y_] && (c_ = cell(ax + x_, ay + y_)) && *c_ == 2) { around[x_][y_] = 1; q[n][0] = (u8)x_; q[n++][1] = (u8)y_; } }
    LOOK(NW / 2, NH / 2)
    for (; i < n; i++) {
        int u = q[i][0], v = q[i][1], cx = ((ax + u) >> 5) - (ax >> 5), cy = ((ay + v) >> 5) - (ay >> 5);
        if (++count[cx & 3][cy & 3] == 200) { int b = seen_at(ax + u, ay + v); panel_keep[b >> 3] |= (u8)(1 << (b & 7)); }
        LOOK(u + 1, v) LOOK(u - 1, v) LOOK(u, v + 1) LOOK(u, v - 1)
    }
}
static int light(int g, int x, int y) {         // 1 not seen yet, 2 seen, 3 around the player
    (void)g; x = x * zoom; y = y * zoom;
    if (x >= ax && y >= ay && x < ax + NW && y < ay + NH && around[x - ax][y - ay]) return 3;
    int b = seen_at(x, y); return panel_keep[b >> 3] >> (b & 7) & 1 ? 2 : 1;
}
#endif
void panel_draw(int tab) {
    (void)tab;
    enum { MH = PANEL_H - HEAD };
    static int px, py, away, last_level = -1, last_room = -1; static u8 b[322][MH + 2], lit[RMAX + 1];
    if (!cells) { cells = malloc(CMAX * sizeof *cells); stack = malloc(CMAX * sizeof *cells * 4); }
    if (!cells || !stack) return;
    int in = find_place(&px, &py);
    if (in) {
        const char *n = (const char *)file(room[here].id); (void)n;
        if (away > 20 && NEW_GAME(n) && (here != last_room || level != last_level)) memset(panel_keep, 0, sizeof panel_keep);
        
#ifndef ONE_FILE
        int bit = seen_bit(here); panel_keep[bit >> 3] |= (u8)(1 << (bit & 7));
#endif
        last_level = level; last_room = here; seen = 1; away = 0;
    } else if (away < 100) away++;
    if (ONE_SEEN) { text_c(&font_14, 160, 100, "The map is here once you play.", shade(200)); return; }
    const char *name = "", *part = "";
#ifdef ONE_FILE
    if (level >= 0) place_name((const char *)file((u32)level), &name, &part);
#else
    if (here >= 0) place_name((const char *)file(room[here].id), &name, &part);
#endif
    if (!nroom) text_c(&font_14, 160, 112, "No map for this one.", shade(200));
    else if (load_some()) { panel_again = 1; }
    else {
        if (in) { int x = px >> 2, y = (py - 20) >> 2; if (flood(x, y, 1, 2) || flood(x, y, 4, 2)) measure(); }
        zoom = far ? 4 : 2;
#ifdef ONE_FILE
        int W = bx1 - bx0, H = by1 - by0;                       // where the whole level is shown anyway, a tap goes nearer
        if (W / 4 <= 300 && H / 4 <= MH - 10) zoom = 1; else if (W / 8 <= 300 && H / 8 <= MH - 10) zoom = far ? 1 : 2;
#endif
        int k = 64 / zoom;
#ifdef ONE_FILE
        if (in) look_around(px >> 2, (py - 20) >> 2); else memset(around, 0, sizeof around);
#endif
        int vx = view(px, bx0, bx1, 320, k), vy = view(py - 20, by0, by1, MH, k);
        for (int i = 0; i < nroom; i++) lit[i + 1] = i == here ? 3 : is_seen(i) ? 2 : 1;
        for (int x = 0; x < 322; x++) for (int y = 0; y < MH + 2; y++) {
            int g = open_at(x - 1 + vx, y - 1 + vy);
#ifdef ONE_FILE
            b[x][y] = g ? (u8)light(g, x - 1 + vx, y - 1 + vy) : 0;
#else
            b[x][y] = lit[g];
#endif
        }
        u16 in_c[4], edge[4]; static const u8 a1[4] = { 10, 36, 62, 104 }, a2[4] = { 10, 96, 150, 215 };
        for (int i = 0; i < 4; i++) { in_c[i] = shade(a1[i]); edge[i] = shade(a2[i]); }
        for (int x = 1; x <= 320; x++) for (int y = 1; y <= MH; y++) {
            int c = b[x][y]; u16 q = in_c[c];
            if (!c) {
                int m = 0;
                for (int u = -1; u <= 1; u++) for (int v = -1; v <= 1; v++) if (b[x + u][y + v] > m) m = b[x + u][y + v];
                q = edge[m];
            }
            bpix(x - 1, y - 1 + HEAD, q);
        }
        if (in) {                               // the player
            int x = px * k / 256 - vx, y = HEAD + (py - 20) * k / 256 - vy;
            for (int v = -6; v <= 6; v++) for (int u = -6; u <= 6; u++) {
                int d = u * u + v * v;
                if (y + v < HEAD || y + v >= PANEL_H) continue;
                if (d <= 18) bpix(x + u, y + v, rgb(255, 255, 255)); else if (d <= 30) bpix(x + u, y + v, shade(10));
            }
        }
    }
    fill(0, 0, 320, HEAD - 1, shade(34)); fill(0, HEAD - 1, 320, 1, shade(110));
    text(&font_14, 8, (HEAD - 1 - font_14.h) / 2, name, shade(230));
    text_r(&font_11, 312, (HEAD - 1 - font_11.h) / 2, part, shade(190));
}
