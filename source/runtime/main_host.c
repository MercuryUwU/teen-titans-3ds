// PC test runner:  host ROM FRAMES [options], see README.txt
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "gba.h"
#include "panel.h"
typedef struct { int f, n; u16 b; } Step;
static Step st[20000]; static int nst;
static u16 parse_btn(const char *s) {
    static const struct { const char *n; u16 v; } T[] = { {"UP",PAD_UP},{"DOWN",PAD_DOWN},{"LEFT",PAD_LEFT},{"RIGHT",PAD_RIGHT},{"START",PAD_START},{"SELECT",PAD_SELECT},{"A",PAD_A},{"B",PAD_B},{"L",PAD_L},{"R",PAD_R} };
    u16 v = 0; char b[64]; snprintf(b, sizeof b, "%s", s);
    for (char *t = strtok(b, "+"); t; t = strtok(NULL, "+")) for (unsigned i = 0; i < sizeof T / sizeof *T; i++) if (!strcmp(t, T[i].n)) v |= T[i].v;
    return v;
}
static void load_pad(const char *fn) {
    FILE *f = fopen(fn, "r"); char l[128], b[64]; int a, n, e, h;
    if (!f) { perror(fn); exit(1); }
    while (fgets(l, sizeof l, f)) {
        if (sscanf(l, "R %d %d %d %d %63s", &a, &e, &n, &h, b) == 5) { for (int i = a; i < e && nst < 20000; i += n) st[nst++] = (Step){ i, h, parse_btn(b) }; }
        else if (sscanf(l, "%d %d %63s", &a, &n, b) == 3 && nst < 20000) st[nst++] = (Step){ a, n, parse_btn(b) };
    }
    fclose(f);
}
static u16 fb[160][256];
static void ppm(const char *p) {
    FILE *f = fopen(p, "wb"); if (!f) return;
    fprintf(f, "P6 240 160 255\n");
    for (int y = 0; y < 160; y++) for (int x = 0; x < 240; x++) { u16 c = fb[y][x]; u8 o[3] = { (u8)((c >> 11) * 255 / 31), (u8)((c >> 5 & 63) * 255 / 63), (u8)((c & 31) * 255 / 31) }; fwrite(o, 1, 3, f); }
    fclose(f);
}
static u8 *seen, *seen_ram; static u64 hot[0x8000];
static u32 watch, watch_old;           // -watch: print who changes this word (with -i)
static void hook(u32 pc) {
    static u32 prev; if (watch) { u32 x = mr32(watch); if (x != watch_old) { printf("frame %u: [%07X] %08X -> %08X by %07X lr %07X r0-7 %X %X %X %X %X %X %X %X\n", S.frames, watch, watch_old, x, prev, C.r[14], C.r[0], C.r[1], C.r[2], C.r[3], C.r[4], C.r[5], C.r[6], C.r[7]); watch_old = x; } prev = pc; }
    static u32 last; u32 last_ = last, d = (pc & ~1u) - last; last = pc & ~1u;
    if ((pc >> 24) == 3) { seen_ram[pc & 0x7FFF] |= 1; hot[pc & 0x7FFF]++; }
    if ((d && d <= 4) || last_ == 0x138) return;            // only where a jump lands, not where an interrupt returns to
    if ((pc >> 25) == 4) seen[(pc & 0x7FFFFF) | 0] = 1;
    else if ((pc >> 24) == 3) seen_ram[pc & 0x7FFF] |= 2;
}
static u8 *readall(const char *fn, size_t *n) {
    FILE *f = fopen(fn, "rb"); if (!f) { perror(fn); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); u8 *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(1); fclose(f); return b;
}
static void writeall(const char *fn, const void *p, size_t n) { FILE *f = fopen(fn, "wb"); if (f) { fwrite(p, 1, n, f); fclose(f); } }
u16 panel_bot(void) __attribute__((weak));
int main(int argc, char **v) {
    size_t n; u8 *rom = readall(v[1], &n); int frames = atoi(v[2]), every = 0, autop = 0, savef = -1, hash = 0, bot = 0, npan = 0, pan[8], ntap = 0, tap[8][3], npk = 0, speed = 1, pokef = 0;
    const char *sdir = "/tmp", *wav = 0, *prof = 0, *sfile = 0, *lfile = 0, *ee = 0, *eeo = 0, *ramo = 0, *panf[8]; char *list = 0; unsigned long pk[64][3]; int hold = 0;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(v[i], "-i")) g_force_interp = 1;
        else if (!strcmp(v[i], "-pad")) load_pad(v[++i]);
        else if (!strcmp(v[i], "-shot")) { every = atoi(v[++i]); sdir = v[++i]; }
        else if (!strcmp(v[i], "-shots")) { list = v[++i]; sdir = v[++i]; }
        else if (!strcmp(v[i], "-wav")) wav = v[++i];
        else if (!strcmp(v[i], "-prof")) prof = v[++i];
        else if (!strcmp(v[i], "-save")) { savef = atoi(v[++i]); sfile = v[++i]; }
        else if (!strcmp(v[i], "-load")) lfile = v[++i];
        else if (!strcmp(v[i], "-sav")) ee = v[++i];
        else if (!strcmp(v[i], "-savout")) eeo = v[++i];
        else if (!strcmp(v[i], "-hash")) hash = 60;
        else if (!strcmp(v[i], "-hash1")) hash = 1;
        else if (!strcmp(v[i], "-lockA")) g_noidle = 1;
        else if (!strcmp(v[i], "-lockB")) {
            g_noidle = 1; g_force_interp = 1; g_lock_kind = calloc(1, 1 << 24); g_lock_cost = calloc(2, 1 << 24);
            for (int k = 0; k < g_nsegs; k++) { u32 a = (g_segs[k].pc & 0x1FFFFFF) >> 1; g_lock_kind[a] = (u8)g_segs[k].check; g_lock_cost[a] = g_segs[k].cost; }
        }
        else if (!strcmp(v[i], "-auto")) autop = atoi(v[++i]);
        else if (!strcmp(v[i], "-bot")) bot = 1;
        else if (!strcmp(v[i], "-poke")) { for (int k = 0; k < 3; k++) pk[npk][k] = strtoul(v[++i], 0, 16); npk++; }     // hex: address, size 1/2/4, value
        else if (!strcmp(v[i], "-pokeat")) pokef = atoi(v[++i]);
        else if (!strcmp(v[i], "-hold")) hold = 1;                                                                          // -poke before every frame
        else if (!strcmp(v[i], "-ramout")) ramo = v[++i];           // slow RAM, fast RAM, video, colours, sprites
        else if (!strcmp(v[i], "-speed")) speed = atoi(v[++i]);
        else if (!strcmp(v[i], "-watch")) watch = (u32)strtoul(v[++i], 0, 16);
        else if (!strcmp(v[i], "-norender")) g_skip_render = 1;
        else if (!strcmp(v[i], "-panel") && npan < 8) { pan[npan] = atoi(v[++i]); panf[npan++] = v[++i]; }
        else if (!strcmp(v[i], "-tap") && ntap < 8) { for (int k = 0; k < 3; k++) tap[ntap][k] = atoi(v[++i]); ntap++; }
        else { printf("unknown option %s\n", v[i]); return 1; }
    }
    g_fb = fb;
    if (gba_load(rom, (u32)n)) { puts("bad rom"); return 1; }
    seen = calloc(1, 1 << 23); seen_ram = calloc(1, 0x8000); g_hook = hook;
    gba_reset();
    if (ee) { size_t m; u8 *b = readall(ee, &m); memcpy(S.ee_mem, b, m < 8192 ? m : 8192); }
    if (lfile) { size_t m; u8 *b = readall(lfile, &m); if (gba_state_load(b, m)) { puts("state rejected"); return 1; } }
    FILE *w = wav ? fopen(wav, "wb") : 0; u32 nsmp = 0; if (w) fseek(w, 44, SEEK_SET);
    clock_t t0 = clock(); u64 h = 1469598103934665603ull;
    for (int f = 0; f < frames; f++) {
        u16 pad = 0;
        for (int i = 0; i < nst; i++) if (f >= st[i].f && f < st[i].f + st[i].n) pad |= st[i].b;
        if (autop) {                    // random player: runs mostly to the right, jumps and hits
            static u32 r; static u16 dir; static int left; if (!r) r = (u32)autop * 2654435761u | 1;
            if (left-- <= 0) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; dir = (r >> 5 & 7) < 5 ? PAD_RIGHT : (r >> 5 & 7) == 5 ? PAD_LEFT : (r >> 5 & 7) == 6 ? PAD_DOWN : PAD_UP; left = 8 + (int)((r >> 9) % 60); }
            pad |= dir; u32 q = (r >> 14) % 100;
            if (q < 35) { if (f % 12 < 5) pad |= PAD_B; } else if (q < 65) { if (f % 40 < 20) pad |= PAD_A; } else if (q < 75) pad |= PAD_R; else if (q < 80) pad |= PAD_L;
            if (f % 600 < 4) pad = PAD_START; if (f % 600 >= 60 && f % 600 < 64) pad = PAD_START;
        }
        if (bot && panel_bot) pad = panel_bot();
        if (f == pokef || (hold && f >= pokef)) for (int i = 0; i < npk; i++) { if (pk[i][1] == 1) mw8((u32)pk[i][0], (u32)pk[i][2]); else if (pk[i][1] == 2) mw16((u32)pk[i][0], (u32)pk[i][2]); else mw32((u32)pk[i][0], (u32)pk[i][2]); }
        if (f % speed == 0) apu_batch_begin(speed);
        g_pad = pad; gba_run_frame(); ppu_sync();
        if (panel_tick) panel_tick();
        if (hash) { for (u32 i = 0; i < 0x40000; i += 4) h = (h ^ *(u32 *)(void *)(g_ew + i)) * 1099511628211ull; for (u32 i = 0; i < 0x8000; i += 4) h = (h ^ *(u32 *)(void *)(g_iw_ram + i)) * 1099511628211ull;
            for (u32 i = 0; i < 0x18000; i += 4) h = (h ^ *(u32 *)(void *)(g_vram + i)) * 1099511628211ull;
            if (f % hash == hash - 1) printf("%d %016llx %lld %08x\n", f, (unsigned long long)h, (long long)gba_now(), C.pc); }
        s16 b[4096 * 2]; int k = f % speed == speed - 1 ? apu_batch_end(b, 4096, speed) : 0;
        if (w) { fwrite(b, 4, (size_t)k, w); nsmp += (u32)k; }
        char p[512]; int want = every && f % every == every - 1;
        if (list) { char q[32], *L; snprintf(q, sizeof q, ",%d,", f + 1); if (asprintf(&L, ",%s,", list) > 0) { want |= strstr(L, q) != 0; free(L); } }
        if (want) { snprintf(p, sizeof p, "%s/f%06d.ppm", sdir, f + 1); ppm(p); }
        if (f + 1 == savef) { size_t m = gba_state_size(); u8 *s = malloc(m); gba_state_save(s); writeall(sfile, s, m); free(s); }
        if (!C.halted && (C.pc >> 24) != 8 && (C.pc >> 24) != 3 && C.pc > 0x4000) { printf("lost at frame %d pc %08x lr %08x\n", f, C.pc, C.r[14]); break; }
    }
    double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (ramo) { FILE *f = fopen(ramo, "wb"); fwrite(g_ew, 1, sizeof g_ew, f); fwrite(g_iw_ram, 1, sizeof g_iw_ram, f); fwrite(g_vram, 1, sizeof g_vram, f); fwrite(g_pal, 1, 1024, f); fwrite(g_oam, 1, 1024, f); fwrite(S.io, 1, 0x400, f); fclose(f); }
    if (eeo) writeall(eeo, S.ee_mem, g_save_size ? g_save_size : 8192);
    ui.title = "Title"; ui.version = "0"; memcpy(pew, g_ew, sizeof pew); memcpy(piw, g_iw_ram, sizeof piw);
    for (int i = 0; i < ntap; i++) panel_tap(tap[i][0], tap[i][1], tap[i][2]);
    for (int i = 0; i < npan; i++) {
        static u16 b[320 * 240]; ui.tab = pan[i]; for (int k = 0; k < 50; k++) { panel_again = 0; panel_paint(b); if (!panel_again && k > 1) break; }
        FILE *f = fopen(panf[i], "wb"); fprintf(f, "P6 320 240 255\n");
        for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) { u16 c = b[x * 240 + 239 - y]; fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f); }
        fclose(f);
    }
    if (w) {
        u32 r = APU_RATE, d = nsmp * 4, a = 36 + d, br = r * 4; u16 one = 1, two = 2, four = 4, sixteen = 16; u32 st16 = 16;
        rewind(w); fwrite("RIFF", 1, 4, w); fwrite(&a, 4, 1, w); fwrite("WAVEfmt ", 1, 8, w); fwrite(&st16, 4, 1, w); fwrite(&one, 2, 1, w); fwrite(&two, 2, 1, w);
        fwrite(&r, 4, 1, w); fwrite(&br, 4, 1, w); fwrite(&four, 2, 1, w); fwrite(&sixteen, 2, 1, w); fwrite("data", 1, 4, w); fwrite(&d, 4, 1, w); fclose(w);
    }
    if (prof) { FILE *f = fopen(prof, "a"); int k = 0; for (u32 a = 0; a < 1u << 23; a++) if (seen[a]) { fprintf(f, "%X\n", 0x8000000 | a); k++; } for (u32 a = 0; a < 0x8000; a++) if (seen_ram[a] & 2) { fprintf(f, "%X\n", 0x3000000 | a); k++; } fclose(f); printf("profile: %d code addresses\n", k); }
    u32 lo = 0; for (u32 a = 0; a < 0x8000; a++) if (seen_ram[a]) { u32 e = a, last = a; u64 c = 0; for (; e < 0x8000 && e < last + 64; e++) if (seen_ram[e]) { last = e; c += hot[e]; }      // stretches of code in fast RAM
        if (lo++ < 20) { u32 q = 0; int hits = 0; for (u32 o = 0; o + 32 < g_rom_size; o += 4) if (!memcmp(g_rom + o, g_iw_ram + (a & ~3u), 32)) { if (!hits++) q = o; } printf("ram code %07X-%07X, %llu runs, rom %X (%d)\n", 0x3000000 + a, 0x3000000 + last, (unsigned long long)c, q, hits); }
        a = e; }
    printf("%d frames, %.1f fps, interpreted %llu, pc %08x, save %u\n", frames, frames / s, (unsigned long long)g_interp_count, C.pc, g_save_size);
    return 0;
}
