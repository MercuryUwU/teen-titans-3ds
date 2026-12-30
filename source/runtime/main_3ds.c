// 3DS app for the recompiled GBA ports. Everything about one game is in games/<game>/game.h.
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <opendsp.h>
#include "gba.h"
#include "panel.h"
#include "game.h"

#define BASE "sdmc:/3ds/" GAME_DIR
#define BASE_FS "/3ds/" GAME_DIR
#define NSLOT 3
#define SAVE_BYTES 8192u                 // EEPROM; the file has the whole larger size
#define g_sram S.ee_mem

static volatile int menu_dirty = 1; static int status_timer;
#define size_mode ui.size
#define slot ui.slot
#define slot_used ui.used
static FILE *log_f;

// Writing to the SD card can take a tenth of a second. During play a thread of low priority does it, never the game's.
static Thread io_th; static LightEvent ev_io; static LightLock log_lock;
static char log_buf[4096]; static int log_n;
static void log_flush(void) {
    static char b[sizeof log_buf];
    LightLock_Lock(&log_lock); int n = log_n; memcpy(b, log_buf, (size_t)n); log_n = 0; LightLock_Unlock(&log_lock);
    if (n && log_f) { fwrite(b, 1, (size_t)n, log_f); fflush(log_f); }
}
static void logmsg(const char *fmt, ...) {
    char l[256];
    va_list ap; va_start(ap, fmt); int n = vsnprintf(l, sizeof l - 1, fmt, ap); va_end(ap);
    if (n > (int)sizeof l - 2) n = sizeof l - 2;
    l[n++] = '\n';
    LightLock_Lock(&log_lock);
    if (log_n + n <= (int)sizeof log_buf) { memcpy(log_buf + log_n, l, (size_t)n); log_n += n; }
    LightLock_Unlock(&log_lock);
    if (io_th) LightEvent_Signal(&ev_io); else log_flush();
}
static u32 crc32_buf(const u8 *p, size_t n) {
    static u32 t[256];
    if (!t[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); t[i] = c; }
    u32 c = ~0u;
    while (n--) c = c >> 8 ^ t[(c ^ *p++) & 255];
    return ~c;
}

// ------------------------------------------------------------------ ROM search (the ROM is never bundled)
static u8 *rombuf; static u32 romlen; static int other_roms;
static int try_rom(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0x100000 || n > 0x2000000) { fclose(f); return 0; }
    u8 *b = malloc((size_t)n);
    if (!b) { fclose(f); return 0; }
    fseek(f, 0, SEEK_SET);
    size_t got = fread(b, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n || crc32_buf(b, got) != g_rom_crc) { free(b); other_roms++; return 0; }
    rombuf = b; romlen = (u32)n;
    logmsg("rom: %s", path);
    return 1;
}
static int scan_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e; char path[600]; int ok = 0;
    while (!ok && (e = readdir(d))) {
        const char *x = strrchr(e->d_name, '.');
        if (!x || strcasecmp(x, ".gba")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        ok = try_rom(path);
    }
    closedir(d);
    return ok;
}
static int find_rom(void) {
    static const char *const dirs[] = { BASE, "sdmc:/roms/gba", "sdmc:/roms/GBA", "sdmc:/roms", "sdmc:/gba", "sdmc:/3ds", "sdmc:" };
    for (unsigned i = 0; i < sizeof dirs / sizeof *dirs; i++) if (scan_dir(dirs[i])) return 1;
    return 0;
}

static void set_status(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(ui.status, sizeof ui.status, fmt, ap); va_end(ap);
    status_timer = 180; menu_dirty = 1;
    logmsg("status: %s", ui.status);
}

// ------------------------------------------------------------------ settings
static volatile int settings_new;            // to be written by the card thread
static void save_settings(void) {
    settings_new = 0;
    FILE *f = fopen(BASE "/settings.ini", "w");
    if (!f) return;
    fprintf(f, "size=%d\ntab=%d\n", size_mode, ui.tab);
    fclose(f);
}
static void load_settings(void) {
    FILE *f = fopen(BASE "/settings.ini", "r");
    if (!f) return;
    char l[64]; int v;
    while (fgets(l, sizeof l, f)) {
        if (sscanf(l, "size=%d", &v) == 1 && v >= 0 && v < 3) size_mode = v;
        if (sscanf(l, "tab=%d", &v) == 1 && v >= 0 && v <= panel_ntabs()) ui.tab = v;
    }
    fclose(f);
}

// ------------------------------------------------------------------ files that must survive a power cut:
// written flushed to a temporary file, then renamed over the old one
static int fs_write_file(const char *path, const char *tmp, const void *data, u32 size) {
    FS_Archive sd; Handle fh; int ok = 0;
    if (R_FAILED(FSUSER_OpenArchive(&sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) return -1;
    FSUSER_DeleteFile(sd, fsMakePath(PATH_ASCII, tmp));
    if (R_SUCCEEDED(FSUSER_OpenFile(&fh, sd, fsMakePath(PATH_ASCII, tmp), FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) {
        u32 wrote = 0;
        ok = R_SUCCEEDED(FSFILE_Write(fh, &wrote, 0, data, size, FS_WRITE_FLUSH)) && wrote == size && R_SUCCEEDED(FSFILE_Flush(fh));
        FSFILE_Close(fh);
    }
    if (ok) {
        FSUSER_DeleteFile(sd, fsMakePath(PATH_ASCII, path));
        ok = R_SUCCEEDED(FSUSER_RenameFile(sd, fsMakePath(PATH_ASCII, tmp), sd, fsMakePath(PATH_ASCII, path)));
    }
    FSUSER_CloseArchive(sd);
    return ok ? 0 : -1;
}
static u8 *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = l > 0 ? malloc((size_t)l) : NULL;
    *n = b ? fread(b, 1, (size_t)l, f) : 0;
    fclose(f);
    return b;
}

// the game's own saves
static u8 sram_disk[SAVE_BYTES], sram_last[SAVE_BYTES];
static void sram_load(void) {
    size_t n; u8 *b = read_file(BASE "/" GAME_DIR ".sav", &n);
    if (!b) b = read_file(BASE "/" GAME_DIR ".sav.tmp", &n);    // power was lost between delete and rename
    if (b) { memcpy(g_sram, b, n < SAVE_BYTES ? n : SAVE_BYTES); logmsg("save file: %u bytes", (unsigned)n); }
    free(b);
    if (panel_keep && (b = read_file(BASE "/" GAME_DIR ".map", &n))) { memcpy(panel_keep, b, n < PANEL_KEEP ? n : PANEL_KEEP); free(b); }
    memcpy(sram_disk, g_sram, sizeof g_sram); memcpy(sram_last, g_sram, sizeof g_sram);
}
static u8 sram_out[sizeof g_sram]; static volatile int sram_job;
static void sram_write(void) {
    int ok = fs_write_file(BASE_FS "/" GAME_DIR ".sav", BASE_FS "/" GAME_DIR ".sav.tmp", sram_out, SAVE_BYTES) == 0;
    if (ok) memcpy(sram_disk, sram_out, SAVE_BYTES);
    if (panel_keep) fs_write_file(BASE_FS "/" GAME_DIR ".map", BASE_FS "/" GAME_DIR ".map.tmp", panel_keep, PANEL_KEEP);
    logmsg(ok ? "save file written" : "save file could not be written");
    __dmb(); sram_job = 0;
}
static void sram_check(int force) {       // write once the game has stopped changing it
    if (sram_job || !memcmp(g_sram, sram_disk, SAVE_BYTES)) return;
    if (!force && memcmp(g_sram, sram_last, SAVE_BYTES)) { memcpy(sram_last, g_sram, SAVE_BYTES); return; }
    memcpy(sram_out, g_sram, SAVE_BYTES); memcpy(sram_last, g_sram, SAVE_BYTES);
    __dmb(); sram_job = 1;
    if (io_th) LightEvent_Signal(&ev_io); else sram_write();
}
static volatile int io_quit;
static void io_work(void) { if (sram_job) sram_write(); if (settings_new) save_settings(); log_flush(); }
static void io_fn(void *arg) { (void)arg; while (!io_quit) { LightEvent_Wait(&ev_io); io_work(); } }
static void io_start(void) { LightEvent_Init(&ev_io, RESET_ONESHOT); io_th = threadCreate(io_fn, NULL, 32 * 1024, 0x31, -2, false); }
static void io_stop(void) {
    if (io_th) { io_quit = 1; LightEvent_Signal(&ev_io); threadJoin(io_th, U64_MAX); threadFree(io_th); io_th = NULL; }
    io_work(); sram_check(1); log_flush();
}

static void slot_scan(void) {
    char p[96]; struct stat st;
    for (int i = 0; i < NSLOT; i++) { snprintf(p, sizeof p, BASE "/states/slot%d.state", i + 1); slot_used[i] = stat(p, &st) == 0; }
}
static void do_save(void) {
    size_t n = gba_state_size();
    size_t k = panel_keep ? PANEL_KEEP : 0;     // after the state, so that older slots still load
    u8 *b = malloc(n + 4 + k); char p[96], t[96];
    if (!b) { set_status("Save failed (memory)"); return; }
    memcpy(b, &g_rom_crc, 4); gba_state_save(b + 4); if (k) memcpy(b + 4 + n, panel_keep, k);
    snprintf(p, sizeof p, BASE_FS "/states/slot%d.state", slot + 1);
    snprintf(t, sizeof t, BASE_FS "/states/slot%d.tmp", slot + 1);
    int ok = fs_write_file(p, t, b, (u32)(n + 4 + k)) == 0;
    free(b); slot_scan();
    if (ok) set_status("Saved to slot %d", slot + 1); else set_status("Save failed, is the SD card full?");
}
static void do_load(void) {
    char p[96]; size_t n = 0; u32 crc = 0;
    snprintf(p, sizeof p, BASE "/states/slot%d.state", slot + 1);
    u8 *b = read_file(p, &n);
    if (!b) { set_status("Slot %d is empty", slot + 1); return; }
    if (n > 4) memcpy(&crc, b, 4);
    u8 *keep = NULL;
#if GAME_SRAM_IS_SAVES
    keep = malloc(sizeof g_sram); if (keep) memcpy(keep, g_sram, sizeof g_sram);   // never roll back the game's own saves
#endif
    size_t st = gba_state_size(), k = n > st + 4 ? n - st - 4 : 0;     // k: the page's part, whatever its size was then
    int ok = n > 4 && k <= PANEL_KEEP && crc == g_rom_crc && gba_state_load(b + 4, n - 4 - k) == 0;
    if (ok && panel_keep) { memset(panel_keep, 0, PANEL_KEEP); memcpy(panel_keep, b + 4 + st, k); }
    if (ok && keep) memcpy(g_sram, keep, SAVE_BYTES);
    free(keep); free(b);
    if (ok) set_status("Loaded slot %d", slot + 1); else set_status("Slot %d is from another version", slot + 1);
}

// ------------------------------------------------------------------ picture thread (third core of the New 3DS)
static LightEvent ev_work, ev_done;
static volatile int worker_quit; static Thread worker;
static void worker_fn(void *arg) {
    (void)arg;
    while (!worker_quit) {
        LightEvent_Wait(&ev_work);
        ppu_worker();
        GSPGPU_FlushDataCache(g_fb, 256 * 160 * 2);
        LightEvent_Signal(&ev_done);
    }
}
static void worker_kick(void) { LightEvent_Signal(&ev_work); }
static void worker_sleep(void) { LightEvent_WaitTimeout(&ev_done, 200000); LightEvent_Signal(&ev_work); }
static void panel_start(void);
static void worker_start(void) {
    LightEvent_Init(&ev_work, RESET_ONESHOT); LightEvent_Init(&ev_done, RESET_ONESHOT);
    bool n3ds = false; APT_CheckNew3DS(&n3ds);
    if (n3ds) worker = threadCreate(worker_fn, NULL, 32 * 1024, 0x18, 2, false);
    logmsg("new 3ds: %d, picture on its own core: %d", n3ds, worker != NULL);
    if (worker) { ppu_sleep = worker_sleep; ppu_kick = worker_kick; }
    if (n3ds) panel_start();
}

// ------------------------------------------------------------------ bottom screen: painted by its own thread of low
// priority (New 3DS: third core, in the time the picture thread leaves free), so it never slows the game down
static LightEvent ev_panel; static Thread panel_th; static volatile int panel_busy;
static u16 paint_buf[320 * 240];
static void panel_show(void) {
    u64 t0 = svcGetSystemTick(); panel_paint(paint_buf); double ms = (double)(svcGetSystemTick() - t0) / CPU_TICKS_PER_MSEC;
    static double most = 100; if (ms > most) { most = ms; logmsg("bottom screen took %.0f ms to paint", ms); }
    u16 *fb = (u16 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    memcpy(fb, paint_buf, sizeof paint_buf);
    GSPGPU_FlushDataCache(fb, sizeof paint_buf);
}
static void panel_fn(void *arg) {
    (void)arg;
    while (1) { LightEvent_Wait(&ev_panel); if (worker_quit) break; panel_show(); __dmb(); panel_busy = 0; }
}
static void panel_start(void) { LightEvent_Init(&ev_panel, RESET_ONESHOT); panel_th = threadCreate(panel_fn, NULL, 32 * 1024, 0x30, 2, false); }
static void battery(void) {
    u8 lvl = 0, st = 0;
    ui.battery = R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl)) && lvl <= 5 ? lvl : 0;
    ui.charging = R_SUCCEEDED(PTMU_GetBatteryChargeState(&st)) && st;
}
static void panel_update(void) {            // once per frame
    static int age;
    if ((++age >= 8 || panel_again) && ui.tab < panel_ntabs()) menu_dirty = 1;
    if (!menu_dirty || panel_busy) return;
    menu_dirty = 0; age = 0; panel_again = 0;
    if (ui.tab < panel_ntabs()) { memcpy(pew, g_ew, sizeof pew); memcpy(piw, g_iw_ram, sizeof piw); };
    if (!panel_th) { panel_show(); return; }
    panel_busy = 1; __dmb(); LightEvent_Signal(&ev_panel);
}

// ------------------------------------------------------------------ top screen
static C3D_RenderTarget *top, *big_rt;
static C3D_Tex tex, big; static u16 (*fbbuf)[256];
static const Tex3DS_SubTexture sub = { 240, 160, 0.0f, 1.0f, 240.0f / 256.0f, 1.0f - 160.0f / 256.0f };
static const Tex3DS_SubTexture big_sub = { 480, 320, 0.0f, 1.0f, 480.0f / 512.0f, 1.0f - 320.0f / 512.0f };
static void video_init(void) {
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE); C2D_Init(64); C2D_Prepare();
    top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_TexInit(&tex, 256, 256, GPU_RGB565);
    C3D_TexSetFilter(&tex, GPU_NEAREST, GPU_NEAREST);
    if (C3D_TexInitVRAM(&big, 512, 512, GPU_RGB565)) {
        C3D_TexSetFilter(&big, GPU_LINEAR, GPU_LINEAR);
        big_rt = C3D_RenderTargetCreateFromTex(&big, GPU_TEXFACE_2D, 0, -1);
    }
    fbbuf = linearAlloc(256 * 256 * 2); memset(fbbuf, 0, 256 * 256 * 2);
    g_fb = fbbuf;
}
// The stretched sizes go through a copy with every pixel doubled. Smoothing that copy blends only where two pixels of
// the game meet on one pixel of the screen; smoothing the game's picture itself would blur everything.
static void draw_top(int fresh) {
    if (fresh) GSPGPU_FlushDataCache(fbbuf, 256 * 160 * 2);
    C3D_FrameBegin(0);
    if (fresh) C3D_SyncDisplayTransfer((u32 *)fbbuf, GX_BUFFER_DIM(256, 256), (u32 *)tex.data, GX_BUFFER_DIM(256, 256),
        GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
        GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    float w = size_mode == 0 ? 240 : size_mode == 1 ? 360 : 400, h = size_mode == 0 ? 160 : 240;
    C2D_Image img = { &tex, &sub };
    if (size_mode && big_rt) {
        C2D_SceneBegin(big_rt);
        C2D_DrawImageAt(img, 0, 0, 0.5f, NULL, 2, 2);
        img.tex = &big; img.subtex = &big_sub;
    }
    C2D_TargetClear(top, C2D_Color32(0, 0, 0, 255));
    C2D_SceneBegin(top);
    C2D_DrawImageAt(img, (400 - w) / 2, (240 - h) / 2, 0.5f, NULL, w / img.subtex->width, h / img.subtex->height);
    C3D_FrameEnd(0);
}

// ------------------------------------------------------------------ sound
#define NBUF 8
#define BUFSMP 1100
#define LCD_FPS 59.8261f
#define GBA_FPS 59.7275f
static ndspWaveBuf wbuf[NBUF]; static s16 *abuf; static int wnext, have_sound, use_opendsp;
static void audio_init(void) {
    struct stat st; Result rc = -1;
    if (stat("sdmc:/3ds/dspfirm.cdc", &st) == 0) { rc = ndspInit(); logmsg("audio: dspfirm.cdc %08lX", (unsigned long)rc); }
    if (R_FAILED(rc)) { rc = opendspInit(); use_opendsp = R_SUCCEEDED(rc); logmsg("audio: OpenDSP %08lX", (unsigned long)rc); }
    have_sound = R_SUCCEEDED(rc);
    if (!have_sound) return;
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_POLYPHASE);
    ndspChnSetRate(0, APU_RATE * LCD_FPS / GBA_FPS);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12] = { 1.0f, 1.0f }; ndspChnSetMix(0, mix);
    abuf = linearAlloc(NBUF * BUFSMP * 4);
    for (int i = 0; i < NBUF; i++) { wbuf[i].data_vaddr = abuf + i * BUFSMP * 2; wbuf[i].status = NDSP_WBUF_DONE; }
}
static void audio_feed(int frames) {
    static s16 in[BUFSMP * 2 * 4];
    int n = apu_batch_end(in, BUFSMP * 4, frames);
    if (!have_sound || n < 8) return;
    int queued = 0, qs = 0;
    for (int i = 0; i < NBUF; i++) if (wbuf[i].status == NDSP_WBUF_QUEUED || wbuf[i].status == NDSP_WBUF_PLAYING) { queued++; qs += (int)wbuf[i].nsamples; }
    ndspWaveBuf *w = &wbuf[wnext];
    if (queued >= NBUF - 1 || (w->status != NDSP_WBUF_DONE && w->status != NDSP_WBUF_FREE)) return;
    // hold about 3 frames queued by bending the rate a little (under half a percent)
    float r = APU_RATE * LCD_FPS / GBA_FPS, err = (float)(qs - 1600) / 1600.0f;
    if (err > 1) err = 1;
    if (err < -1) err = -1;
    ndspChnSetRate(0, r * (1.0f + 0.004f * err));
    if (!queued) {                  // ran dry (start, or a long hitch): two frames of silence first
        for (int k = 0; k < 2; k++) {
            ndspWaveBuf *z = &wbuf[wnext]; if (z->status != NDSP_WBUF_DONE && z->status != NDSP_WBUF_FREE) break;
            memset((void *)z->data_vaddr, 0, 534 * 4); z->nsamples = 534; DSP_FlushDataCache(z->data_vaddr, 534 * 4); ndspChnWaveBufAdd(0, z);
            wnext = (wnext + 1) % NBUF;
        }
        w = &wbuf[wnext];
    }
    if (n > BUFSMP) n = BUFSMP;
    memcpy((void *)w->data_vaddr, in, (size_t)n * 4);
    w->nsamples = (u32)n;
    DSP_FlushDataCache(w->data_vaddr, (u32)n * 4);
    ndspChnWaveBufAdd(0, w);
    wnext = (wnext + 1) % NBUF;
}

// ------------------------------------------------------------------ messages
static void error_screen(const char *l1, const char *l2, const char *l3) {
    logmsg("error: %s %s %s", l1, l2, l3);
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & (KEY_START | KEY_B)) break;
        bfb = (u16 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        for (int i = 0; i < 320 * 240; i++) bfb[i] = shade(24);
        text(&font_18, 8, 8, GAME_TITLE, shade(225));
        text(&font_14, 8, 60, l1, rgb(255, 255, 255)); text(&font_14, 8, 84, l2, rgb(255, 255, 255)); text(&font_14, 8, 108, l3, rgb(255, 255, 255));
        text(&font_14, 8, 200, "Press START to leave.", shade(190));
        GSPGPU_FlushDataCache(bfb, 320 * 240 * 2);
        draw_top(1);        // the screens are only switched on by the first frame that is presented
        gspWaitForVBlank();
    }
}

int main(void) {
    osSetSpeedupEnable(true);
    gfxInit(GSP_BGR8_OES, GSP_RGB565_OES, false);
    gfxSetDoubleBuffering(GFX_BOTTOM, false);
    gfxSwapBuffersGpu();
    ptmuInit();
    LightLock_Init(&log_lock);
    mkdir("sdmc:/3ds", 0777); mkdir(BASE, 0777); mkdir(BASE "/states", 0777);
    log_f = fopen(BASE "/log.txt", "w");
    logmsg(GAME_TITLE " " GAME_VERSION);
    video_init();
    if (!find_rom() || gba_load(rombuf, romlen)) {
        error_screen(other_roms ? "None of the ROMs found is this one:" : "No game found. Please put", GAME_ROM ".gba", "in /3ds/" GAME_DIR "/ on the SD card.");
        C2D_Fini(); C3D_Fini(); ptmuExit(); gfxExit(); return 0;
    }
    ui.title = GAME_TITLE; ui.version = GAME_VERSION; ui.can_speed = GAME_SPEED2X;
    load_settings(); slot_scan();
    audio_init(); worker_start();
    gba_reset(); sram_load(); io_start();
    int frame = 0, touch = 0, skip = 0;
    int undrawn = 0, pn = 0; double psum = 0, pworst = 0; u64 pt = 0;
    double acc = 0, worst = 0, wait_ms = 0; u64 t0 = osGetTime();
    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysHeld(); u16 p = 0;
        if (k & KEY_UP) p |= PAD_UP;
        if (k & KEY_DOWN) p |= PAD_DOWN;
        if (k & KEY_LEFT) p |= PAD_LEFT;
        if (k & KEY_RIGHT) p |= PAD_RIGHT;
        if (k & KEY_A) p |= PAD_A;
        if (k & KEY_B) p |= PAD_B;
        if (k & KEY_X) p |= PAD_A;
        if (k & KEY_Y) p |= PAD_B;
        if (k & (KEY_L | KEY_ZL)) p |= PAD_L;
        if (k & (KEY_R | KEY_ZR)) p |= PAD_R;
        if (k & KEY_START) p |= PAD_START;
        if (k & KEY_SELECT) p |= PAD_SELECT;
        if ((p & (PAD_UP | PAD_DOWN)) == (PAD_UP | PAD_DOWN)) p &= (u16)~(PAD_UP | PAD_DOWN);
        if ((p & (PAD_LEFT | PAD_RIGHT)) == (PAD_LEFT | PAD_RIGHT)) p &= (u16)~(PAD_LEFT | PAD_RIGHT);
        g_pad = p;
        if (k & KEY_TOUCH) {
            touchPosition t; hidTouchRead(&t);
            if (!touch) {
                int i = panel_hit(t.px, t.py), n = panel_ntabs();
                ui.pressed = i; menu_dirty = 1;
                if (i == B_SAVE) do_save();
                else if (i == B_LOAD) do_load();
                else if (i >= B_SLOT1 && i <= B_SLOT3) slot = i - B_SLOT1;     // not remembered: every start is on slot 1
                else if (i == B_SIZE) { size_mode = (size_mode + 1) % 3; settings_new = 1; LightEvent_Signal(&ev_io); }
                else if (i == B_SPEED) ui.speed = ui.speed >= 4 ? 1 : ui.speed * 2;
                else if (i >= B_TAB1 && i <= B_TAB1 + n) { ui.tab = i - B_TAB1; settings_new = 1; LightEvent_Signal(&ev_io); }
                else if (i == B_PAGE) menu_dirty = panel_tap(ui.tab, t.px, t.py);
            }
            touch = 1;
        } else if (touch) { touch = 0; ui.pressed = B_NONE; menu_dirty = 1; }

        int n = talk_skip ? 4 : ui.speed, was = talk_skip;
        u64 a = svcGetSystemTick();
        apu_batch_begin(n);
        // the first frame of a batch is the one to draw: the second core then has the time of all of them for it
        for (int i = 0; i < n; i++) { g_skip_render = i || skip; g_pad = talk_pad(p); gba_run_frame(); if (panel_tick) panel_tick(); }
        audio_feed(n);
        if (talk_skip != was) menu_dirty = 1;
        u64 mid = svcGetSystemTick();
        ppu_sync();
        wait_ms += (double)(svcGetSystemTick() - mid) / CPU_TICKS_PER_MSEC;
        double ms = (double)(svcGetSystemTick() - a) / CPU_TICKS_PER_MSEC;
        psum += ms; if (ms > pworst) pworst = ms;
        if (++pn == 60) {                   // the timing line on the Save page
            u64 now = svcGetSystemTick(); double f = 60000.0 * CPU_TICKS_PER_MSEC / (double)(now - pt);
            snprintf(ui.perf, sizeof ui.perf, "%.1f fps  %.1f ms  worst %.1f", f, psum / 60, pworst);
            if (f < 58.5 && pt) {
                char w[40] = ""; if (game_where) game_where(w, sizeof w);
                logmsg("frame %d: only %.1f fps, %dx, work %.1f ms average, %.1f worst  %s", frame, f, n, psum / 60, pworst, w);
            }
            pt = now; pn = 0; psum = pworst = 0;
            if (ui.tab == panel_ntabs()) menu_dirty = 1;
        }
        acc += ms; if (ms > worst) worst = ms;
        draw_top(!skip); undrawn += skip;
        if (status_timer && !--status_timer) { ui.status[0] = 0; menu_dirty = 1; }
        if (frame % 1800 == 0) { battery(); menu_dirty = 1; }
        panel_update();
        if (frame % 60 == 30) sram_check(0);
        if (frame % 600 == 599) {
            u64 t = osGetTime();
            char w[40] = ""; if (game_where) game_where(w, sizeof w);
            logmsg("frame %d: %.1f fps, %dx, work %.1f ms average, %.1f worst, %.1f waiting for the picture, %d frames not drawn  %s", frame + 1, 600000.0 / (double)(t - t0), n, acc / 600, worst, wait_ms / 600, undrawn, w);
            undrawn = 0; t0 = t; acc = worst = wait_ms = 0;
        }
        frame++;
        // Wait for the frame's turn, counted in screen refreshes. After a frame that took too long the next one starts at
        // once and makes up for it; waiting for another refresh each time would turn 17 ms into 33.
        static u32 due; u32 now = C3D_FrameCounter(0);
        if ((s32)(now - ++due) > 3 || (s32)(due - now) > 3) due = now;
        skip = !skip && (s32)(now - due) >= 0;      // late: the next frame is not drawn, which keeps the game's speed
        while ((s32)(due - C3D_FrameCounter(0)) > 0) C3D_FrameSync();
    }
    logmsg("exit");
    io_stop();
    if (worker) { ppu_sync(); ppu_kick = NULL; worker_quit = 1; LightEvent_Signal(&ev_work); threadJoin(worker, U64_MAX); threadFree(worker); }
    if (panel_th) { worker_quit = 1; LightEvent_Signal(&ev_panel); threadJoin(panel_th, U64_MAX); threadFree(panel_th); }
    if (have_sound) { if (use_opendsp) opendspExit(); else ndspExit(); }
    if (log_f) fclose(log_f);
    C2D_Fini(); C3D_Fini(); ptmuExit(); gfxExit();
    return 0;
}
