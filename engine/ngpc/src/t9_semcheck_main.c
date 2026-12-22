/* t9_semcheck_main.c - each generated C statement against the reference core's TLCS-900/H interpreter, from random
 * machine states (engine/tools/ngpc/t9_semcheck.py writes the statements, one function each, and runs this).
 *
 * For every statement, N times: random registers (all four banks, XIX..XIZ; XSP and address registers inside
 * work RAM), random flags, register bank, F', random work RAM; the whole machine saved (ngp_state_save); the core
 * interprets the instruction at its address; the machine restored; the statement runs. Compared: every register,
 * SR, F', the error register, the successor pc, all 16 KB of RAM and the state count. Prints each mismatch, then
 * "statements: N, checks: M, mismatches: K".
 *
 *   t9_semcheck <rom.ngc> [states per statement] [seed]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "mednafen/ngp/neopop.h"
#include "mednafen/ngp/Z80_interface.h"
#include "mednafen/ngp/interrupt.h"
#include "mednafen/ngp/mem.h"
#include "mednafen/ngp/rom.h"
#include "mednafen/ngp/gfx.h"
#include "mednafen/ngp/sound.h"
#include "mednafen/ngp/dma.h"
#include "mednafen/ngp/bios.h"
#include "ngpc/t9.h"

int32_t TLCS900h_interpret(void);
void reset_registers(void);
void BIOSHLE_Reset(void);
uint8_t *ngp_state_save(size_t *len);
void ngp_state_load(const uint8_t *data, size_t len);
extern uint8_t CPUExRAM[16384];
extern ngpgfx_t *NGPGfx;

int t9_sc_st;
struct sc_test { uint32_t addr; int (*f)(void); const char *text; };
extern const struct sc_test sc_tests[];
extern const size_t sc_ntests;
/* not used by a lone statement, but declared by t9.h */
uint64_t t9_insn_count;
uint32_t t9_o7;
void t9_tick(int s) { (void)s; }
void t9_irq(uint32_t e) { (void)e; }
int t9_run(uint32_t a) { (void)a; return 0; }
int t9_interp_one(uint32_t a) { (void)a; return 0; }

void neopop_reset(void)
{
    ngpgfx_power(NGPGfx); Z80_reset(); reset_int(); reset_timers(); reset_memory(); BIOSHLE_Reset();
    reset_registers(); reset_dma();
}

typedef struct { uint32_t bank[4][4], gpr[4], err, pc; uint16_t sr; uint8_t fd; int st; uint8_t ram[16384]; } snap_t;
static void take(snap_t *s, int st)
{
    memcpy(s->bank, gprBank, sizeof s->bank); memcpy(s->gpr, gpr, sizeof s->gpr);
    s->err = rErr; s->pc = pc & 0xFFFFFF; s->sr = sr; s->fd = f_dash; s->st = st;
    memcpy(s->ram, CPUExRAM, sizeof s->ram);
}

static uint64_t rng;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint32_t ramaddr(void) { return 0x4400 + rnd() % 0x3800; }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: t9_semcheck <rom.ngc> [states] [seed]\n"); return 2; }
    int n = argc > 2 ? atoi(argv[2]) : 16;
    rng = argc > 3 ? strtoull(argv[3], 0, 0) : 0x9E3779B97F4A7C15ull;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *rom = malloc(sz);
    if (fread(rom, 1, sz, f) != (size_t)sz) return 1;
    fclose(f);
    ngpc_rom.orig_data = rom; ngpc_rom.length = sz;
    rom_loaded(rom, sz);
    NGPGfx = calloc(1, sizeof *NGPGfx);
    ngpgfx_set_pixel_format(NGPGfx, 16);
    MDFNNGPCSOUND_Init();
    SetFRM();
    bios_install();
    neopop_reset();

    static snap_t a, b;
    long checks = 0, bad = 0, badst = 0;
    for (size_t t = 0; t < sc_ntests; t++) {
        int shown = 0;
        for (int k = 0; k < n; k++) {
            for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
                gprBank[i][j] = (rnd() & 3) ? ramaddr() | (rnd() & 0xFFFF0000u) * ((rnd() & 7) == 0) : rnd() << 16 ^ rnd();
            for (int j = 0; j < 3; j++) gpr[j] = ramaddr();
            gpr[3] = 0x5000 + rnd() % 0x1C00;
            for (int i = 0; i < 16384; i++) CPUExRAM[i] = (uint8_t)rnd();
            sr = (uint16_t)(0x7000 | (rnd() & 0x3FF) | 0x0800);     /* IFF 7: no interrupt; RFP random; flags */
            f_dash = (uint8_t)rnd(); rErr = 0;
            changedSP();
            size_t len; uint8_t *st = ngp_state_save(&len);
            pc = sc_tests[t].addr;
            int c1 = (uint8_t)TLCS900h_interpret();
            take(&a, c1);
            ngp_state_load(st, len);
            rErr = 0;
            pc = sc_tests[t].addr;
            t9_sc_st = -1;
            sc_tests[t].f();
            take(&b, (uint8_t)t9_sc_st);
            free(st);
            checks++;
            int ok = !memcmp(a.bank, b.bank, sizeof a.bank) && !memcmp(a.gpr, b.gpr, sizeof a.gpr) && a.err == b.err &&
                     a.pc == b.pc && a.sr == b.sr && a.fd == b.fd && !memcmp(a.ram, b.ram, sizeof a.ram);
            if (!ok) {
                bad++;
                if (!shown++) {
                    printf("MISMATCH %06X %s:", sc_tests[t].addr, sc_tests[t].text);
                    if (a.pc != b.pc) printf(" pc %06X/%06X", a.pc, b.pc);
                    if (a.sr != b.sr) printf(" sr %04X/%04X", a.sr, b.sr);
                    if (a.fd != b.fd) printf(" f' %02X/%02X", a.fd, b.fd);
                    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
                        if (a.bank[i][j] != b.bank[i][j]) printf(" bank%d.r%d %08X/%08X", i, j, a.bank[i][j], b.bank[i][j]);
                    for (int j = 0; j < 4; j++) if (a.gpr[j] != b.gpr[j]) printf(" x%d %08X/%08X", j, a.gpr[j], b.gpr[j]);
                    for (int i = 0; i < 16384; i++) if (a.ram[i] != b.ram[i]) { printf(" ram %04X %02X/%02X", 0x4000 + i, a.ram[i], b.ram[i]); break; }
                    printf("\n");
                }
            } else if (a.st != b.st) {
                badst++;
                if (!shown++) printf("STATES %06X %s: core %d, statement %d\n", sc_tests[t].addr, sc_tests[t].text, a.st, b.st);
            }
        }
    }
    printf("statements: %zu, checks: %ld, mismatches: %ld (state counts: %ld)\n", sc_ntests, checks, bad, badst);
    return bad || badst ? 1 : 0;
}
