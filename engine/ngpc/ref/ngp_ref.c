/* ngp_ref - the Neo Geo Pocket Color reference player and tracer (Mednafen's NGP core, HLE BIOS, headless).
 *
 *   ngp_ref <rom.ngc> [frames]
 *
 * Runs the cartridge for `frames` frames (default 600) with the pads of PS_POLL_REPLAY (ngp_poll.h: also
 * checkpoints, watches, RAM dumps, screenshots, teleports - the same events as the recompiled port's).
 *   NGP_PCS=file        the executed-code map: every TLCS-900/H instruction address that ran, "PC count cycmin cycmax
 *                       len" (hex PC; cycles as the core counts them; len = bytes the core fetched)
 *   NGP_ITRACE=file:N   the first N instructions: "pc cycles sr xwa xbc xde xhl xix xiy xiz xsp" (registers after)
 *   NGP_ITRACE_FROM=K   start the instruction trace at instruction K
 *   NGP_Z80PCS=file     the Z80's executed-code map (sound CPU), "PC count"
 *   NGP_RAMLOG=file     the work RAM ($4000-$6FFF) at each poll, 12 KB each
 *   NGP_VRAMLOG=file    the K2GE's memory at each poll, 12,608 bytes: the maps ($9000-$9FFF), the characters ($A000-$BFFF), the sprites and their palettes
 *   NGP_RAWLOG=file     the screen at each frame's end, 160x152 pixels of 16 bits (RGB 565), the host's order
 *   NGP_K2LOG=file      the K2GE's registers ($8000-$803F, $8118) and colours changed while a line of the screen is drawn: "frame line pc address old new"
 * No BIOS image is used: the core's HLE BIOS (bios.c, biosHLE.c) answers the system calls.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "mednafen/ngp/neopop.h"
#include "mednafen/ngp/TLCS-900h/TLCS900h_interpret.h"
#include "mednafen/ngp/TLCS-900h/TLCS900h_registers.h"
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

extern uint8_t CPUExRAM[16384];
extern ngpgfx_t *NGPGfx;
extern int32_t ngpc_soundTS;
void BIOSHLE_Reset(void);
#include "hw_cpu/z80-fuse/z80.h"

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

typedef struct { uint32_t n; uint8_t cmin, cmax, len; } pcinfo_t;

/* NGP_FLOW=file: every distinct control transfer that is not a fall-through - "FROM TO J" (an instruction that
 * left pc elsewhere than the next few bytes: jumps, calls, returns) and "FROM TO I" (an interrupt taken after the
 * instruction ending at FROM). Seeds for the recompiler (ngp_seeds.py): call targets, computed-jump targets,
 * interrupt handlers. */
static FILE *flowf;
static uint64_t *flow_tab; static size_t flow_cap = 1 << 20, flow_n;
static void flow_add(uint32_t from, uint32_t to, char k)
{
    if (!flow_tab) flow_tab = calloc(flow_cap, sizeof *flow_tab);
    uint64_t key = ((uint64_t)from << 32 | (uint64_t)to << 2 | (k == 'I')) + 1;
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 44) & (flow_cap - 1);
    while (flow_tab[h]) { if (flow_tab[h] == key) return; h = (h + 1) & (flow_cap - 1); }
    if (flow_n * 2 > flow_cap) return;
    flow_tab[h] = key; flow_n++;
    fprintf(flowf, "%06X %06X %c\n", from, to, k);
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: ngp_ref <rom.ngc> [frames]\n"); return 2; }
    long frames = argc > 2 ? atol(argv[2]) : 600;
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

    MDFN_Surface surf = { 0 };
    surf.width = 160; surf.height = 152; surf.pitch = 160; surf.depth = 16;
    surf.pixels = calloc(160 * 152, 2);

    const char *e;
    pcinfo_t *pcs = NULL; FILE *pcf = NULL;
    if ((e = getenv("NGP_PCS")) && *e) { pcf = fopen(e, "w"); pcs = calloc(1 << 24, sizeof *pcs); }
    uint32_t *zpcs = NULL; FILE *zpf = NULL;
    if ((e = getenv("NGP_Z80PCS")) && *e) { zpf = fopen(e, "w"); zpcs = calloc(1 << 16, sizeof *zpcs); }
    FILE *itf = NULL; long it_n = 0, it_from = 0, it_i = 0;
    if ((e = getenv("NGP_ITRACE")) && *e) {
        const char *c = strrchr(e, ':'); char p[512];
        snprintf(p, sizeof p, "%.*s", c ? (int)(c - e) : (int)strlen(e), e);
        itf = fopen(p, "w"); it_n = c ? atol(c + 1) : 100000;
        if ((e = getenv("NGP_ITRACE_FROM"))) it_from = atol(e);
    }

    if ((e = getenv("NGP_FLOW")) && *e) flowf = fopen(e, "w");
    FILE *k2f = (e = getenv("NGP_K2LOG")) && *e ? fopen(e, "w") : NULL; static uint8_t k2r[0x40], k2c[0x200];
    FILE *rlf = (e = getenv("NGP_RAMLOG")) && *e ? fopen(e, "wb") : NULL, *rwf = (e = getenv("NGP_RAWLOG")) && *e ? fopen(e, "wb") : NULL;
    FILE *vlf = (e = getenv("NGP_VRAMLOG")) && *e ? fopen(e, "wb") : NULL;
    ngp_poll_init(CPUExRAM);
    extern int32_t ngp_z80_runtime;
#define z80_runtime ngp_z80_runtime
    for (long fr = 0; fr < frames; fr++) {
        uint8_t pad;
        if (rlf) fwrite(CPUExRAM, 1, 0x3000, rlf);
        if (vlf) { fwrite(NGPGfx->ScrollVRAM, 1, 0x1000, vlf); fwrite(NGPGfx->CharacterRAM, 1, 0x2000, vlf); fwrite(NGPGfx->SpriteVRAM, 1, 0x100, vlf); fwrite(NGPGfx->SpriteVRAMColor, 1, 0x40, vlf); }
        if (!ngp_poll(&pad)) break;
        storeB(0x6F82, pad);
        ngpc_soundTS = 0;
        int done = 0;
        do {
            uint32_t at = pc & 0xFFFFFF;
            int32_t t = (uint8)TLCS900h_interpret();
            if (pcs) {
                pcinfo_t *p = &pcs[at];
                uint8_t len = (uint8_t)((pc - at) & 0xFF);
                if (!p->n) { p->cmin = p->cmax = (uint8_t)t; p->len = len; }
                else { if (t < p->cmin) p->cmin = t; if (t > p->cmax) p->cmax = t; }
                p->n++;
            }
            if (itf && it_i >= it_from && it_i < it_from + it_n)
                fprintf(itf, "%06X %d %04X %08X %08X %08X %08X %08X %08X %08X %08X\n", at, t, sr,
                        gprBank[(sr >> 8) & 3][0], gprBank[(sr >> 8) & 3][1], gprBank[(sr >> 8) & 3][2],
                        gprBank[(sr >> 8) & 3][3], gpr[0], gpr[1], gpr[2], gpr[3]);
            it_i++;
            if (k2f) {
                static const uint8_t rg[] = { 0x02, 0x03, 0x04, 0x05, 0x12, 0x20, 0x21, 0x30, 0x32, 0x33, 0x34, 0x35 };
                extern int32_t ngpc_soundTS; const int ln = NGPGfx->raster_line;
                for (unsigned i = 0; i < sizeof rg; i++) {
                    uint8_t v = ngpgfx_read8(NGPGfx, 0x8000u + rg[i]);
                    if (v != k2r[rg[i]]) { if (ln < 152) fprintf(k2f, "%ld %d %06X %04X %02X %02X\n", fr, ln, at, 0x8000 + rg[i], k2r[rg[i]], v); k2r[rg[i]] = v; }
                }
                if (memcmp(k2c, NGPGfx->ColorPaletteRAM, sizeof k2c)) {
                    if (ln < 152) { int a0 = -1, a1 = 0; for (int i = 0; i < 0x200; i++) if (k2c[i] != NGPGfx->ColorPaletteRAM[i]) { if (a0 < 0) a0 = i; a1 = i; } fprintf(k2f, "%ld %d %06X colours %03X-%03X\n", fr, ln, at, a0, a1); }
                    memcpy(k2c, NGPGfx->ColorPaletteRAM, sizeof k2c);
                }
            }
            uint32_t post = pc & 0xFFFFFF;
            if (flowf) {
                uint8_t op = loadB(at);   /* the destination group (B0-BF, F0-F5) holds JP/CALL cc,(mem): any length */
                if (post <= at || post > at + 8 || (op >= 0xB0 && op < 0xC0) || (op >= 0xF0 && op < 0xF6))
                    flow_add(at, post, 'J');
            }
            done = updateTimers(&surf, t);
            z80_runtime += t;
            while (z80_runtime > 0) {
                if (zpcs) zpcs[z80_getpc()]++;
                int zt = Z80_RunOP();
                if (zt < 0) { z80_runtime = 0; break; }
                z80_runtime -= zt << 1;
            }
            if (flowf && (pc & 0xFFFFFF) != post) flow_add(post, pc & 0xFFFFFF, 'I');
        } while (!done);
        { static int16_t sb[0x4000]; MDFNNGPCSOUND_Flush(sb, 0x2000); }
        ngp_poll_frame(surf.pixels, surf.pitch);
        if (rwf) fwrite(surf.pixels, 2, 160 * 152, rwf);
    }
    ngp_poll_done();
    if (rlf) fclose(rlf);
    if (rwf) fclose(rwf);
    if (vlf) fclose(vlf);
    if (flowf) fclose(flowf);
    if (pcf) {
        long n = 0;
        for (uint32_t a = 0; a < (1u << 24); a++)
            if (pcs[a].n) { fprintf(pcf, "%06X %u %u %u %u\n", a, pcs[a].n, pcs[a].cmin, pcs[a].cmax, pcs[a].len); n++; }
        fclose(pcf);
        fprintf(stderr, "ngp_ref: %ld instruction addresses executed\n", n);
    }
    if (zpf) {
        for (uint32_t a = 0; a < 0x10000; a++) if (zpcs[a]) fprintf(zpf, "%04X %u\n", a, zpcs[a]);
        fclose(zpf);
    }
    if (itf) fclose(itf);
    fprintf(stderr, "ngp_ref: %ld polls, %ld instructions\n", ngp_poll_index(), it_i);
    return 0;
}
