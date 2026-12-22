/* sms_rt.c - the oracle runtime of the Master System: the generated C (sms_code_run, engine/tools/sms/sms_generate.py)
 * in place of Genesis Plus GX's Z80 core, on GPGX's own hardware (mapper, VDP, PSG, pads).
 *
 * GPGX calls z80_run(cycles) line by line; the run hook (patches/genesis-plus-gx.patch) hands each slice to the
 * generated code instead. The registers live in GPGX's Z80 struct between slices (an NMI, a reset, a savestate
 * act on it) and in a PsZ80 inside one. What the generated code has no label for (RAM, a bank no seed saw) runs one
 * instruction at a time on GPGX's interpreter.
 *   SMS_MISS=file   at exit, every (pc, bank) that was interpreted, "AAAA:OOOOO count" (R for not ROM)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shared.h"
#include "genrecomp/ps_z80rt.h"

void sms_code_run(PsZ80 *z);
extern const int sms_code_count;
const uint8_t *sms_rom;
int sms_missed;
uint8_t ps_z80_sz53[256], ps_z80_sz53p[256], ps_z80_parity[256];

static PsZ80 s_z;
static uint64_t s_interp, s_slices;
typedef struct { uint16_t a; int32_t o; uint32_t n; } miss_t;
static miss_t *s_miss; static size_t s_miss_n, s_miss_cap;

static void tables(void)
{
    for (int i = 0; i < 256; i++) {
        int p = 0; for (int b = 0; b < 8; b++) p ^= (i >> b) & 1;
        ps_z80_parity[i] = p ? 0 : FP;
        ps_z80_sz53[i] = (uint8_t)((i & (FS | F3 | F5)) | (i ? 0 : FZ));
        ps_z80_sz53p[i] = ps_z80_sz53[i] | ps_z80_parity[i];
    }
}

static void load(PsZ80 *z)
{
    z->a = Z80.af.b.h; z->f = Z80.af.b.l; z->b = Z80.bc.b.h; z->c = Z80.bc.b.l;
    z->d = Z80.de.b.h; z->e = Z80.de.b.l; z->h = Z80.hl.b.h; z->l = Z80.hl.b.l;
    z->a_ = Z80.af2.b.h; z->f_ = Z80.af2.b.l; z->b_ = Z80.bc2.b.h; z->c_ = Z80.bc2.b.l;
    z->d_ = Z80.de2.b.h; z->e_ = Z80.de2.b.l; z->h_ = Z80.hl2.b.h; z->l_ = Z80.hl2.b.l;
    z->ixh = Z80.ix.b.h; z->ixl = Z80.ix.b.l; z->iyh = Z80.iy.b.h; z->iyl = Z80.iy.b.l;
    z->i = Z80.i; z->r = Z80.r; z->r2 = Z80.r2;
    z->sp = Z80.sp.w.l;
    z->halted = Z80.halt;
    z->pc = (uint16_t)(Z80.pc.w.l + (Z80.halt ? 1 : 0));   /* GPGX keeps pc on the HALT; the generated code past it */
    z->iff1 = Z80.iff1; z->iff2 = Z80.iff2; z->im = Z80.im;
    z->ei_block = Z80.after_ei;
    z->irq_line = Z80.irq_state;
    z->cyc = Z80.cycles;
}

static void store(const PsZ80 *z)
{
    Z80.af.b.h = z->a; Z80.af.b.l = z->f; Z80.bc.b.h = z->b; Z80.bc.b.l = z->c;
    Z80.de.b.h = z->d; Z80.de.b.l = z->e; Z80.hl.b.h = z->h; Z80.hl.b.l = z->l;
    Z80.af2.b.h = z->a_; Z80.af2.b.l = z->f_; Z80.bc2.b.h = z->b_; Z80.bc2.b.l = z->c_;
    Z80.de2.b.h = z->d_; Z80.de2.b.l = z->e_; Z80.hl2.b.h = z->h_; Z80.hl2.b.l = z->l_;
    Z80.ix.b.h = z->ixh; Z80.ix.b.l = z->ixl; Z80.iy.b.h = z->iyh; Z80.iy.b.l = z->iyl;
    Z80.i = z->i; Z80.r = z->r; Z80.r2 = z->r2;
    Z80.sp.w.l = z->sp;
    Z80.halt = z->halted;
    Z80.pc.w.l = (uint16_t)(z->pc - (z->halted ? 1 : 0));
    Z80.iff1 = z->iff1; Z80.iff2 = z->iff2; Z80.im = z->im;
    Z80.after_ei = z->ei_block;
    Z80.cycles = (UINT32)z->cyc;
}

/* a port access at the instruction's cycle (early: master clocks before its end - INI/IND); GPGX's handlers may
 * move the counter (a wait) and change the interrupt line (the VDP's status read clears it) */
uint8_t sms_in(PsZ80 *z, uint16_t port, int early)
{
    UINT32 at = (UINT32)(z->cyc - early);
    Z80.cycles = at;
    uint8_t v = z80_readport(port);
    z->cyc += (int64_t)Z80.cycles - at;
    z->irq_line = Z80.irq_state;
    return v;
}

void sms_out(PsZ80 *z, uint16_t port, uint8_t v)
{
    UINT32 at = (UINT32)z->cyc;
    Z80.cycles = at;
    z80_writeport(port, v);
    z->cyc += (int64_t)Z80.cycles - at;
    z->irq_line = Z80.irq_state;
}

static void run_hook(unsigned int cycles);

static void miss_note(uint16_t a)
{
    if (!getenv("SMS_MISS")) return;
    const uint8_t *p = z80_readmap[a >> 10] + (a & 0x3FF);
    int32_t o = (p >= cart.rom && p < cart.rom + cart.romsize) ? (int32_t)(p - cart.rom) : -1;
    for (size_t i = 0; i < s_miss_n; i++) if (s_miss[i].a == a && s_miss[i].o == o) { s_miss[i].n++; return; }
    if (s_miss_n == s_miss_cap) { s_miss_cap = s_miss_cap ? s_miss_cap * 2 : 256; s_miss = realloc(s_miss, s_miss_cap * sizeof *s_miss); }
    s_miss[s_miss_n++] = (miss_t){ a, o, 1 };
}

/* one instruction (or the interrupt due before it) on GPGX's interpreter */
static void interpret_one(PsZ80 *z)
{
    miss_note(z->pc);
    store(z);
    z80_run_hook = NULL;
    z80_run(Z80.cycles + 1);
    z80_run_hook = run_hook;
    load(z);
    s_interp++;
}

static void run_hook(unsigned int cycles)
{
    PsZ80 *z = &s_z;
    load(z);
    while (z->cyc < (int64_t)cycles) {
        z->cyc_end = cycles;
        sms_code_run(z);
        s_slices++;
        if (sms_missed) { sms_missed = 0; if (z->cyc < (int64_t)cycles) interpret_one(z); }
    }
    store(z);
}

static void report(void)
{
    fprintf(stderr, "sms_rt: %d generated instructions; %llu interpreted\n", sms_code_count, (unsigned long long)s_interp);
    const char *e = getenv("SMS_MISS");
    if (e && *e) {
        FILE *f = fopen(e, "w");
        for (size_t i = 0; f && i < s_miss_n; i++) {
            if (s_miss[i].o >= 0) fprintf(f, "%04X:%05X %u\n", s_miss[i].a, s_miss[i].o, s_miss[i].n);
            else fprintf(f, "%04X:R %u\n", s_miss[i].a, s_miss[i].n);
        }
        if (f) fclose(f);
    }
}

void sms_rt_install(void)
{
    tables();
    sms_rom = cart.rom;
    z80_run_hook = run_hook;
    atexit(report);
}
