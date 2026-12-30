// The bottom screen. The base draws the bar, the Save page and the background; a game may add pages of its
// own in games/<game>/panel.c. Nothing here depends on the 3DS, so the PC build can draw a page as well.
#ifndef PANEL_H_
#define PANEL_H_
#include <string.h>
#include <stdio.h>
#include "gba.h"
#include "font.h"

// ---- what a game provides (games/<game>/panel.c; without it only the Save page exists)
extern const char *const panel_tabs[];      // names of the game's pages, at most 4, then NULL
void panel_draw(int tab);                   // draw page number tab, about 7 times a second, on another core
extern volatile int panel_again;            // set it in panel_draw or panel_tick to have the page drawn again at once: show the map first and
                                            // do slow work (the way to the goal) in small pieces, one for each draw
int panel_tap(int tab, int x, int y);       // the page was tapped; return 1 to draw it again at once
// START skips dialogue. The game says what is going on, looking at S.ram, C.pc and so on (games/ff2/panel.c is an example):
//   0 no dialogue, START is the game's own button      1 dialogue, or a scene that runs by itself
//   2 dialogue that waits for A to show the next page  -1 stop skipping: a question, a battle, a shop
// START then runs the game at 4x and presses A on every 2, until the talk is over or the player presses something.
int game_talk(void) __attribute__((weak));  // optional
void game_where(char *out, int size) __attribute__((weak));     // optional: "battle", "map 36" ... for the timings in log.txt
extern int talk_skip;                       // 1 while skipping
u16 talk_pad(u16 pad);                      // called before every emulated frame: the player's buttons in, the game's out
void panel_tick(void) __attribute__((weak)); // optional: after every emulated frame, on the game's own core. The
                                             // place to copy things from video memory (P.vram, P.cgram); keep it short

#define PANEL_KEEP 1024
extern u8 panel_keep[PANEL_KEEP] __attribute__((weak));  // optional: what the page wants to remember; kept in the save slots and beside
                                             // the game's own save

// ---- what it can use
#define PANEL_W 320
#define PANEL_H 206
extern u8 pew[0x40000], piw[0x8000];        // copies of the console's RAM (0x02000000, 0x03000000) taken just before panel_draw
extern u16 *bfb;                            // the picture being drawn (rotated, use bpix)
static inline u16 rgb(int r, int g, int b) { return (u16)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }
static inline void bpix(int x, int y, u16 c) { if ((unsigned)x < 320 && (unsigned)y < 240) bfb[x * 240 + 239 - y] = c; }
void bmix(int x, int y, u16 c, int a);      // blend, a = 0-255
void fill(int x, int y, int w, int h, u16 c);
void frame(int x, int y, int w, int h);     // a plain box to put things in
void bar(int x, int y, int w, int h, int v, int max, u16 c);   // a gauge
int text_w(const Font *f, const char *s);
void text(const Font *f, int x, int y, const char *s, u16 c);          // x, y = top left
void text_c(const Font *f, int cx, int cy, const char *s, u16 c);      // centred, with a shadow
void text_r(const Font *f, int x, int y, const char *s, u16 c);        // x = right edge
void button(int x, int y, int w, int h, int r, int g, int b, const Font *f, const char *label, int down);
u16 gba_rgb(int c);                         // GBA colour (15 bit) to a screen colour
extern u16 (*const panel_backdrop)(int y);
// Everything on the bottom screen is in shades of one colour. A game picks it with: const u8 panel_hue[3] = { r, g, b };
extern const u8 panel_hue[3];
u16 shade(int l);                           // 0 black, 128 the colour itself, 255 white
void pbutton(int x, int y, int w, int h, int l, const Font *f, const char *label, int down);    // a button in shade l

// ---- between the base and its frontend
enum { B_NONE = -1, B_SAVE, B_LOAD, B_SLOT1, B_SLOT2, B_SLOT3, B_SIZE, B_SPEED, B_TAB1, B_PAGE = B_TAB1 + 5 };
typedef struct {
    int tab;                    // page shown; panel_ntabs() = the Save page
    int slot, speed, size, pressed;
    u8 used[3], battery, charging, can_speed;
    const char *title, *version;
    char status[64], perf[48];  // perf: how fast it runs, measured every second
} PanelUi;
extern PanelUi ui;
int panel_ntabs(void);
int panel_hit(int x, int y);                // button under the stylus, B_PAGE = the game's page
void panel_paint(u16 *to);                  // the whole screen, 240x320 rotated RGB565
#endif
