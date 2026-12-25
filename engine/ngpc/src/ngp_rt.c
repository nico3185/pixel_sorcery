/* ngp_rt.c - the runtime of a recompiled Neo Geo Pocket Color title on the reference core's hardware (the oracle
 * build): memory map, K2GE, timers and interrupts, DMA, Z80 and sound, HLE BIOS from Mednafen's NGP core; the
 * TLCS-900/H program is the generated C (t9_generate.py), not the core's interpreter.
 *
 *   <title>_oracle <rom.ngc> [frames]
 *   <title> [--headless] <rom.ngc> [frames]      (NGP_FRONTEND: the playable build, ngp_front.c - a window, the pad,
 *                                                 sound, the settings menu; --headless runs exactly as the oracle)
 *
 * Same frame/poll events as the reference player ngp_ref (ngp_poll.h: PS_POLL_REPLAY, PS_CHECKPOINTS, PS_WATCH,
 * PS_PNG, PS_RAM_DUMP, PS_TELEPORT...): run both on the same pads and compare their checkpoints (selfcheck.py).
 * After each instruction the hardware advances by the instruction's states exactly as in ngp_ref's loop, so
 * interrupts are taken at the same instruction boundaries. Code the generator did not convert (an entry no seed
 * reached, an instruction it does not translate) runs on the core's interpreter until it returns or reaches
 * converted code; NGP_INTERP_PCS=file lists those instruction addresses (what the next seeds should cover).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "mednafen/ngp/neopop.h"
int32_t TLCS900h_interpret(void);
void reset_registers(void);
#include "mednafen/ngp/Z80_interface.h"
#include "mednafen/ngp/interrupt.h"
#include "mednafen/ngp/mem.h"
#include "mednafen/ngp/rom.h"
#include "mednafen/ngp/gfx.h"
#include "mednafen/ngp/sound.h"
#include "mednafen/ngp/dma.h"
#include "mednafen/ngp/bios.h"
#include "mednafen/ngp/flash.h"
#include "mednafen/video.h"
#include "ngpc/ngp_poll.h"
#include "ngpc/t9.h"
#ifdef NGP_FRONTEND
#include "ngpc/ngp_front.h"
#include <setjmp.h>
jmp_buf *ngp_state_root(void);
void ngp_state_resume(void), ngp_state_set_rom(const uint8_t *, size_t);
#endif

extern uint8_t CPUExRAM[16384];
extern ngpgfx_t *NGPGfx;
extern int32_t ngpc_soundTS;
extern int32_t ngp_z80_runtime;
void BIOSHLE_Reset(void);
extern const struct t9_func_entry t9_funcs[];
extern const size_t t9_nfuncs;
extern const struct t9_ram_code t9_ram_codes[];
extern const struct t9_ram_func t9_ram_funcs[];   /* functions compiled from code the game copies to RAM */
/* recomp.json's WIDESCREEN ENEMIES hooks ask the view (ngp_view.c) how far past the screen objects stay alive; a build
 * without the frontend (the oracle, the reference runs) keeps the original's range: 0 */
__attribute__((weak)) int ngp_view_obj_x(void) { return 0; }
__attribute__((weak)) int ngp_view_boss_lo(void) { return 12; }
__attribute__((weak)) int ngp_view_boss_hi(void) { return 148; }
__attribute__((weak)) int ngp_view_boss_cam(void) { return 2; }
__attribute__((weak)) void ngp_view_machine(unsigned o) { (void)o; }
__attribute__((weak)) int ngp_view_obj_y(void) { return 0; }

static t9_func_t *s_map;               /* cartridge address - 0x200000 -> converted function */
static MDFN_Surface s_surf;
static long s_frames, s_max_frames;
uint64_t t9_insn_count;
uint32_t t9_o7;                 /* XSP before an LD XSP (t9_generate.py: a stack load that raises it ends the C frame) */
static uint64_t s_interp;
static uint32_t *s_interp_pcs;

void neopop_reset(void)
{
    ngpgfx_power(NGPGfx);
    Z80_reset();
    reset_int();
    reset_timers();
    reset_memory();
    BIOSHLE_Reset();
    reset_registers();
    reset_dma();
}

static t9_func_t lookup(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a >= 0x200000 && a < 0x400000) return s_map[a - 0x200000];
    if (a >= 0x4000 && a < 0x8000)
        for (const struct t9_ram_func *r = t9_ram_funcs; r->f; r++) {
            if (r->addr != a) continue;
            /* only while RAM holds the bytes it was compiled from (the game copies several routines there) */
            const struct t9_ram_code *c = &t9_ram_codes[r->copy];
            uint32_t i = 0;
            while (i < c->len && loadB(c->addr + i) == c->bytes[i]) i++;
            if (i == c->len) return r->f;
        }
    return NULL;
}

static void finish(void)
{
    ngp_poll_done();
    if (getenv("NGP_FLASH") && *getenv("NGP_FLASH")) {   /* an explicit save file: written back at the end too */
        void ngp_flash_commit_if_changed(void); ngp_flash_commit_if_changed();
    }
    const char *e = getenv("NGP_INTERP_PCS");
    if (e && *e && s_interp_pcs) {
        FILE *f = fopen(e, "w");
        for (uint32_t a = 0; a < (1u << 24); a++) if (s_interp_pcs[a]) fprintf(f, "%06X %u\n", a, s_interp_pcs[a]);
        fclose(f);
    }
    fprintf(stderr, "ngp_rt: %ld polls; instructions interpreted by the core: %llu", ngp_poll_index(),
            (unsigned long long)s_interp);
#ifdef T9_COUNT
    fprintf(stderr, ", run as generated C: %llu", (unsigned long long)t9_insn_count);
#endif
    fputc('\n', stderr);
    exit(0);
}

static void frame_start(void)
{
    uint8_t pad;
    if (s_frames >= s_max_frames || !ngp_poll(&pad)) finish();
    storeB(0x6F82, pad);
    ngpc_soundTS = 0;
}

void t9_tick(int t)
{
    int done = updateTimers(&s_surf, t);
    ngp_z80_runtime += t;
    while (ngp_z80_runtime > 0) {
        int zt = Z80_RunOP();
        if (zt < 0) { ngp_z80_runtime = 0; break; }
        ngp_z80_runtime -= zt << 1;
    }
    if (done) {
        static int16_t sb[0x4000];
        int ns = MDFNNGPCSOUND_Flush(sb, 0x2000);
        ngp_poll_frame(s_surf.pixels, s_surf.pitch);
#ifdef NGP_FRONTEND
        if (!ngp_front_frame(s_surf.pixels, s_surf.pitch, sb, ns)) finish();
#else
        (void)ns;
#endif
        s_frames++;
        frame_start();
    }
}

/* an interrupt taken before the instruction at e: its handler run until it comes back to e - or until the game's
 * stack is popped past the interrupt's frame without coming back (another context went on), then the caller
 * (T9_END) returns to its own dispatcher: C frames of contexts the game left do not pile up */
void t9_irq(uint32_t e)
{
    e &= 0xFFFFFF;
    uint32_t sp0 = T9_XSP;
    while ((pc & 0xFFFFFF) != e) {
        t9_run(pc);
        if ((pc & 0xFFFFFF) != e && (int32_t)(T9_XSP - sp0) > 0) return;
    }
}

/* code with no converted function: the core's interpreter, until a return past this frame or converted code */
static int interp_run(void)
{
    uint32_t sp0 = T9_XSP;
    int first = 1;
    for (;;) {
        uint32_t at = pc & 0xFFFFFF;
        if (!first && lookup(at)) return T9_TAIL;
        first = 0;
        uint32_t sp_before = T9_XSP;
        int t = (uint8_t)TLCS900h_interpret();
        s_interp++;
        if (s_interp_pcs) s_interp_pcs[at]++;
        uint32_t post = pc & 0xFFFFFF;
        t9_tick(t);
        if ((pc & 0xFFFFFF) != post) t9_irq(post);
        if ((int32_t)(T9_XSP - sp0) > 0) return T9_RET;
        if (T9_XSP == sp_before - 4 && lookup(pc)) {
            uint32_t ret = loadL(T9_XSP) & 0xFFFFFF;
            if (ret > at && ret <= at + 8) {          /* a call into converted code: run it, then go on here */
                int k; uint32_t s = T9_XSP;         /* (a callee that dropped its return address: abandoned, T9_CALL) */
                do { k = t9_run(pc); } while (k == T9_TAIL && ((int32_t)(T9_XSP - s) <= 0 || (pc & 0xFFFFFF) == ret));
                if ((pc & 0xFFFFFF) != ret) return T9_RET;
            }
        }
    }
}

int t9_run(uint32_t a)
{
    t9_func_t f = lookup(a);
    if (f) return f();
    return interp_run();
}

int t9_interp_one(uint32_t a)
{
    pc = a;
    int t = (uint8_t)TLCS900h_interpret();
    s_interp++;
    if (s_interp_pcs) s_interp_pcs[a & 0xFFFFFF]++;
    uint32_t post = pc & 0xFFFFFF;
    t9_tick(t);
    if ((pc & 0xFFFFFF) != post) t9_irq(post);
    return 0;
}


int main(int argc, char **argv)
{
#ifdef NGP_FRONTEND
    argc = ngp_front_init(argc, argv, T9_TITLE);
#endif
    if (argc < 2) { fprintf(stderr, "usage: %s <rom.ngc> [frames]\n", argv[0]); return 2; }
    s_max_frames = argc > 2 ? atol(argv[2]) : 0x7FFFFFFF;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *rom = malloc(sz);
    if (fread(rom, 1, sz, f) != (size_t)sz) { perror("read"); return 1; }
    fclose(f);
    ngpc_rom.orig_data = rom; ngpc_rom.length = sz;
    rom_loaded(rom, sz);
    NGPGfx = calloc(1, sizeof *NGPGfx);
    NGPGfx->layer_enable = 1 | 2 | 4;
    ngpgfx_set_pixel_format(NGPGfx, 16);
    MDFNNGPCSOUND_Init();
    SetFRM();
    bios_install();
    neopop_reset();
    s_surf.width = 160; s_surf.height = 152; s_surf.pitch = 160; s_surf.depth = 16;
    s_surf.pixels = calloc(160 * 152, 2);

    s_map = calloc(0x200000, sizeof *s_map);
    for (size_t i = 0; i < t9_nfuncs; i++) {
        uint32_t a = t9_funcs[i].addr;
        if (a >= 0x200000 && a < 0x400000) s_map[a - 0x200000] = t9_funcs[i].f;
    }
    const char *e = getenv("NGP_INTERP_PCS");
    if (e && *e) s_interp_pcs = calloc(1 << 24, sizeof *s_interp_pcs);
    fprintf(stderr, "ngp_rt: %zu converted functions\n", t9_nfuncs);

    ngp_poll_init(CPUExRAM);
    frame_start();
#ifdef NGP_FRONTEND
    /* LOAD STATE / REWIND (ngp_state.c) unwind to here: the machine restored at a frame's end, the next frame on */
    ngp_state_set_rom(rom, (size_t)sz);
    if (setjmp(*ngp_state_root())) { ngp_state_resume(); frame_start(); }
#endif
    for (;;) t9_run(pc);
}
