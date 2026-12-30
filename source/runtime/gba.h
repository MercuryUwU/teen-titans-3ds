// GBA runtime for the recompiled ports. One console, global state.
#ifndef GBA_H
#define GBA_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

// ------------------------------------------------------------------ CPU
// Flags are kept apart: N = bit 31 of n, Z = (z == 0), c and v are 0 or 1.
// Code addresses that are passed around carry the Thumb state in bit 0.
typedef struct Cpu {
    u32 r[16];
    u32 n, z, c, v;
    s32 left;                   // cycles until the next event; now = target - left
    u32 pc;                     // with bit 0 = Thumb
    s64 target;
    u32 ctl;                    // CPSR bits 0-7 without T
    u32 sp_[6], lr_[6], spsr[6];   // banks: 0 user/system, 1 fiq, 2 irq, 3 svc, 4 abort, 5 undefined
    u32 fiq[5], usr[5];         // r8-r12
    u32 halted, waiting;        // stopped until an interrupt; inside IntrWait
} Cpu;
extern Cpu C;
static inline s64 gba_now(void) { return C.target - C.left; }

typedef u32 (*Fn)(u32 pc);
typedef struct { u32 lo, n, rng; Fn f; u16 next; } FnInfo;     // RAM code: its n ranges in g_rng must still be as in the ROM; next: another version
typedef struct { u32 ram, len, rom; } FnRange;
extern const FnRange g_rng[];
extern const FnInfo g_fn[];                                     // from the generated code, index 0 unused
extern const u16 *const g_page[0x2000];                         // ROM, by 1 KB: function number for every halfword
extern const u16 g_iw[0x4000];                                  // the same for the 32 KB of fast RAM
extern const uint32_t g_rom_crc;
typedef struct { u32 pc; u16 cost, check; } Seg;
extern const Seg g_segs[]; extern const int g_nsegs;            // every translated block (lockstep test)
u32 interp_one(u32 pc);         // runs one instruction with the registers in C, returns the next address
extern int g_noidle, g_force_interp;
extern void (*g_hook)(u32 pc);
extern u8 *g_lock_kind; extern u16 *g_lock_cost;                // by ROM halfword, interpreter side of the lockstep test
extern u64 g_interp_count;

// ------------------------------------------------------------------ memory
typedef struct { u8 *p; u32 mask; } Region;
extern Region g_map[16];
extern u8 g_ew[0x40000], g_iw_ram[0x8000];
u32 mr32x(u32 a); u32 mr16x(u32 a); u32 mr8x(u32 a);
void mw32(u32 a, u32 v); void mw16(u32 a, u32 v); void mw8(u32 a, u32 v);
u32 mr32(u32 a); u32 mr16(u32 a); u32 mr8(u32 a); u32 mrs16(u32 a); u32 mrs8(u32 a);
#define IW32(a) (*(u32 *)(void *)(g_iw_ram + ((a) & 0x7FFC)))
#define IW16(a) (*(u16 *)(void *)(g_iw_ram + ((a) & 0x7FFE)))
#define IW8(a)  (g_iw_ram[(a) & 0x7FFF])
#define EW32(a) (*(u32 *)(void *)(g_ew + ((a) & 0x3FFFC)))
#define EW16(a) (*(u16 *)(void *)(g_ew + ((a) & 0x3FFFE)))
#define EW8(a)  (g_ew[(a) & 0x3FFFF])
static inline u32 ror32(u32 v, u32 n) { n &= 31; return n ? v >> n | v << (32 - n) : v; }

// ------------------------------------------------------------------ the rest of the console
enum { PAD_A = 1, PAD_B = 2, PAD_SELECT = 4, PAD_START = 8, PAD_RIGHT = 16, PAD_LEFT = 32, PAD_UP = 64, PAD_DOWN = 128, PAD_R = 256, PAD_L = 512 };
typedef struct { u32 sad, dad, cnt; u16 ctl; } Dma;
typedef struct { u16 reload, ctl; s64 start; u16 stopped; } Timer;
typedef struct { s8 fifo[32]; u8 rd, n; s8 cur; } Fifo;
typedef struct { u32 phase, len, vol, env, sweep, freq, on, lfsr; } Psg;
typedef struct Gba {
    u16 io[0x200];
    Dma dma[4]; Timer tm[4];
    s64 line_start; s64 ev_line;       // time of the next line event
    u32 vcount, frames; u8 in_hblank;
    s32 bgx[2], bgy[2];                 // affine reference points of the current line
    Fifo ff[2]; Psg ch[4]; s64 snd_time; u32 seq; u8 wave[32]; u32 seq_clk;
    u8 ee_mem[0x2000]; u8 ee_bits, ee_state; u32 ee_n; u64 ee_in; u32 ee_adr; u8 ee_out[9]; u32 ee_outn;
} Gba;
extern Gba S;
extern u8 g_vram[0x18000], g_pal[0x400], g_oam[0x400];
extern u32 g_vram_dirty[3]; extern u8 g_pal_dirty, g_oam_dirty;
extern u8 *g_rom; extern u32 g_rom_size;
extern u32 g_save_size;                 // bytes of EEPROM in use (512 or 8192), 0 = not known yet
extern u16 g_pad;
extern u16 (*g_fb)[256];                // RGB565, 240 x 160 used
extern int g_skip_render, gba_loads;
#define APU_RATE 32768
int gba_load(const u8 *rom, u32 size);  // 0 = ok; keeps a reference
void gba_reset(void);
void gba_run_frame(void);               // vertical blank to vertical blank
size_t gba_state_size(void); void gba_state_save(u8 *b); int gba_state_load(const u8 *b, size_t n);
u32 io_read16(u32 a); void io_write16(u32 a, u32 v);
void gba_swi(u32 n);                    // registers in C; may change C.pc
void cpu_set_mode(u32 ctl); u32 cpu_cpsr(u32 t);
void cpu_run(void);                     // until C.left <= 0
// apu.c
void apu_reset(void); void apu_flush(void); void apu_write(u32 a, u32 v); u32 apu_status(void);
void apu_timer(int t);                  // timer 0 or 1 ran over
void fifo_write(int i, u32 v); void dma_fifo(int i);
void apu_batch_begin(int frames); int apu_batch_end(s16 *out, int max, int frames);
// ppu.c
void ppu_line(int y);                   // queue or draw line y from the registers as they are now
void ppu_invalidate(void);
extern volatile int ppu_queued, ppu_drawn;
void ppu_wait(void);
static inline void ppu_sync(void) { if (UNLIKELY(ppu_queued != ppu_drawn)) ppu_wait(); }
extern void (*ppu_kick)(void), (*ppu_sleep)(void);
void ppu_worker(void);
#endif
