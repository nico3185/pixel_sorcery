/*
 * semcheck harness: each generated C statement against Genesis Plus GX's 68000 (the core the
 * self-checks compare with), one instruction at a time (engine/tools/semcheck.py writes the cases).
 *
 * Both sides start from the same state: D0-D7, A0-A7, USP, SR (supervisor, random X N Z V C), 16 MB
 * of random memory (one image per case, the instruction's bytes at its address, the vector table
 * pointing at $F00000 + 4 * vector). The C side runs the statement exactly as generated (the real
 * m68k.h macros; the runtime's calls replaced by what they do to the 68000's state: a JSR pushes its
 * return address and goes to the callee, an RTS pops, RTE pops SR and PC, an exception is its vector);
 * GPGX runs one instruction. Compared: D0-D7, A0-A7, USP/SSP, SR, the next PC, every byte either side
 * wrote. A trial where the 68000 takes an address error (an odd word access: no game does it and
 * lives) is drawn again. Cycles are not compared (timing is checked by the replays).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <genrecomp/m68k.h>
#include <genrecomp/bus.h>
#include "m68k.h"            /* GPGX's */

/* ---- the C side's runtime state (m68k.h externs) ---- */
M68kContext g_m68k;
unsigned int g_cyc, g_cyc_event = 0x7FFFFFFF, g_refresh = 0x7FFFFFFF, g_cyc_skip, g_refresh_hold, g_m68k_icost;
uint32_t g_m68k_pf, g_m68k_ipc, g_m68k_redirect, g_func_resume_pc;
uint8_t g_m68k_ipc_kind, g_m68k_irq_pending;
unsigned g_irq_phase_at; bool g_irq_phase_set;
void bus_cycle_event(void) {}
void ps_itrace(uint32_t pc) { (void)pc; }
unsigned int vdp_68k_irq_ack(int l) { (void)l; return 0; }

#define MEM (1u << 24)
static uint8_t *memP, *memC, *memG;      /* pristine, C side, GPGX side (GPGX's byte order: LSB_FIRST) */
static uint32_t wlog[4096]; static int nw;
static long gpgx_quirk;                   /* GPGX sets N on a DIVU/DIVS overflow; the 68000 does not (SingleStepTests, isa_check.py) */
static long trace_only;                   /* trials equal but for SR's trace bit, set by an RTE from a random stacked SR */
static int odd;                           /* the C side made a word/long access at an odd address (the 68000: address error) */
#define B(m, a) (m)[((a) & 0xFFFFFF) ^ 1]
static void logw(uint32_t a) { if (nw < 4096) wlog[nw++] = a & 0xFFFFFF; }

uint8_t bus_read8(uint32_t a) { return B(memC, a); }
uint16_t bus_read16(uint32_t a) { odd |= a & 1; return (uint16_t)(B(memC, a) << 8 | B(memC, a + 1)); }
uint32_t bus_read32(uint32_t a) { return (uint32_t)bus_read16(a) << 16 | bus_read16(a + 2); }
void bus_write8(uint32_t a, uint8_t v) { B(memC, a) = v; logw(a); }
void bus_write16(uint32_t a, uint16_t v) { odd |= a & 1; bus_write8(a, v >> 8); bus_write8(a + 1, (uint8_t)v); }
void bus_write32(uint32_t a, uint32_t v) { bus_write16(a, v >> 16); bus_write16(a + 2, (uint16_t)v); }

/* the runtime's control transfers, as the 68000 state sees them */
static uint32_t t_pc; static int t_set, t_exc;
#define GO(x) do { if (!t_set) { t_pc = (x) & 0xFFFFFF; t_set = 1; } } while (0)
void func_table_tail(uint32_t x) { GO(x); }
bool func_table_call(uint32_t x) { GO(x); return true; }
bool func_table_jsr(uint32_t x, uint32_t ret) { g_m68k.a[7] -= 4; bus_write32(g_m68k.a[7], ret); GO(x); return true; }
void func_table_rts(void) { uint32_t r = bus_read32(g_m68k.a[7]); g_m68k.a[7] += 4; GO(r); }
bool m68k_rte(uint32_t *pc) {
    uint32_t sp = g_m68k.a[7]; uint16_t sr = bus_read16(sp);
    *pc = bus_read32(sp + 2) & 0xFFFFFF; g_m68k.a[7] = sp + 6; m68k_set_sr(sr); return true;
}
void recomp_m68k_exception(uint8_t v) { if (!t_exc) t_exc = v; }
void m68k_interp_run(uint32_t pc) { GO(pc); t_exc = -1; }
int ps_cheat_on(int n) { (void)n; return 0; }

/* ---- GPGX side ---- */
static void gw8(unsigned a, unsigned v) { B(memG, a) = (uint8_t)v; logw(a); }
static void gw16(unsigned a, unsigned v) { gw8(a, v >> 8); gw8(a + 1, v & 0xFF); }

typedef struct { void (*fn)(void); uint32_t addr; uint8_t len; uint8_t bytes[10]; const char *src; } Case;
extern const Case cases[]; extern const int ncases;

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)rs; }
static uint32_t rval(void) {
    static const uint32_t edge[] = {0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0x10000};
    unsigned k = rnd() % 8;
    if (k == 0) return edge[rnd() % 12];
    if (k == 1) return rnd() & 0xFF;
    if (k == 2) return rnd() & 0xFFFF;
    return rnd();
}

static void put(uint8_t *m, uint32_t a, uint8_t v) { B(m, a) = v; }

int main(int argc, char **argv) {
    int trials = argc > 1 ? atoi(argv[1]) : 64, verbose = argc > 2 ? atoi(argv[2]) : 3;
    memP = calloc(1, MEM + 64); memC = calloc(1, MEM + 64); memG = calloc(1, MEM + 64);   /* + a word past the end: GPGX reads by bank */
    for (uint32_t i = 0; i < MEM; i += 4) { uint32_t r = rnd(); memcpy(memP + i, &r, 4); }
    for (int v = 0; v < 256; v++) { uint32_t t = 0xF00000 + 4 * v; for (int k = 0; k < 4; k++) put(memP, 4 * v + k, (uint8_t)(t >> (24 - 8 * k))); }
    memcpy(memC, memP, MEM); memcpy(memG, memP, MEM);
    m68k_init();
    for (int i = 0; i < 256; i++) { m68k.memory_map[i].base = memG + (i << 16); m68k.memory_map[i].read8 = NULL; m68k.memory_map[i].read16 = NULL;
                                    m68k.memory_map[i].write8 = gw8; m68k.memory_map[i].write16 = gw16; }
    m68k_pulse_reset();                  /* as at power-on: normal run mode */
    m68k.aerr_enabled = 1;               /* the 68000's address error (GPGX: an option, set by its config) */
    { int k; for (k = 0; k < nw; k++) { uint32_t w = wlog[k]; B(memG, w) = B(memP, w); } nw = 0; }
    int bad_cases = 0; long done = 0, skipped = 0;
    for (int ci = 0; ci < ncases; ci++) {
        const Case *c = &cases[ci];
        uint8_t keep[10];
        for (int k = 0; k < c->len; k++) { keep[k] = B(memP, c->addr + k); put(memP, c->addr + k, c->bytes[k]); put(memC, c->addr + k, c->bytes[k]); put(memG, c->addr + k, c->bytes[k]); }
        int fails = 0;
        for (int t = 0, tries = 0; t < trials && tries < trials * 8; tries++) {
            uint32_t d[8], a[8], usp = rval() & ~1u; uint16_t sr = 0x2700 | (rnd() & 0x1F);
            for (int k = 0; k < 8; k++) { d[k] = rval(); a[k] = rnd() % 3 ? (rnd() & 0xFFFFFE) : rval(); }
            a[7] &= ~1u;
            if (a[7] < 0x1000) a[7] += 0x1000;      /* the stack clear of the vector table (an exception's frame would overwrite it) */
            /* C side */
            memset(&g_m68k, 0, sizeof g_m68k);
            memcpy(g_m68k.d, d, 32); memcpy(g_m68k.a, a, 32); g_m68k.flag_S = true; g_m68k.ssp = a[7]; g_m68k.usp = usp;
            m68k_set_sr(sr);
            t_set = 0; t_exc = 0; nw = 0; odd = 0;
            c->fn();
            uint32_t cpc = t_set ? t_pc : (c->addr + c->len) & 0xFFFFFF;
            int cnw = nw;
            /* GPGX side */
            for (int k = 0; k < 8; k++) { m68k_set_reg(M68K_REG_D0 + k, d[k]); m68k_set_reg(M68K_REG_A0 + k, a[k]); }
            m68k_set_reg(M68K_REG_SR, sr); m68k_set_reg(M68K_REG_USP, usp); m68k_set_reg(M68K_REG_ISP, a[7]); m68k_set_reg(M68K_REG_A7, a[7]);
            m68k.stopped = 0; m68k.int_level = 0; m68k.cycles = 0; m68k.run_mode = 0; m68k.instr_mode = 0; /* RUN_MODE_NORMAL, INSTRUCTION_YES=0 */
            m68k_set_reg(M68K_REG_PC, c->addr);
            m68k.pref_addr = 0xFFFFFFFF;   /* no stale prefetch: the opcode is fetched from this case's bytes */
            m68k.refresh_cycles = 0x7FFFFFFF;
            m68k_run(1);
            uint32_t gpc = m68k_get_reg(M68K_REG_PC) & 0xFFFFFF;
            int aerr = gpc == 0xF0000C || m68k.stopped || odd;  /* vector 3, halted on a double fault, or an odd word access
                                                                 (GPGX checks it on data reads, not PC-relative ones) */
            int gexc = !t_exc && gpc == cpc ? 0 :          /* an RTS/RTE whose popped PC happens to be in the table area */
                       gpc >= 0xF00000 && gpc < 0xF00400 && !(gpc & 3) ? (int)((gpc - 0xF00000) / 4) : 0;
            const char *why = NULL; char buf[256];
            if (aerr) { skipped++; goto restore; }
            if (gexc || t_exc) {
                if (gexc != t_exc) { snprintf(buf, sizeof buf, "exception: 68000 vector %d, C %d", gexc, t_exc); why = buf; }
                else for (int k = 0; k < 8 && !why; k++) if (g_m68k.d[k] != m68k_get_reg(M68K_REG_D0 + k)) { snprintf(buf, sizeof buf, "D%d before exception %d: C %08X 68000 %08X", k, gexc, g_m68k.d[k], m68k_get_reg(M68K_REG_D0 + k)); why = buf; }
            } else {
                /* DIVS $80000000 / -1: GPGX (Musashi) writes 0 and clears the flags; the 68000 overflows (V set,
                 * register kept) - our C. Counted with the DIV quirks, the rest compared. */
                if ((c->bytes[0] & 0xF1) == 0x81 && (c->bytes[1] & 0xC0) == 0xC0) {
                    int r = (c->bytes[0] >> 1) & 7;
                    if (d[r] == 0x80000000u && g_m68k.d[r] == 0x80000000u && m68k_get_reg(M68K_REG_D0 + r) == 0 && g_m68k.flag_V)
                        { gpgx_quirk++; goto restore; }
                }
                for (int k = 0; k < 8 && !why; k++) if (g_m68k.d[k] != m68k_get_reg(M68K_REG_D0 + k)) { snprintf(buf, sizeof buf, "D%d: C %08X 68000 %08X", k, g_m68k.d[k], m68k_get_reg(M68K_REG_D0 + k)); why = buf; }
                for (int k = 0; k < 8 && !why; k++) if (g_m68k.a[k] != m68k_get_reg(M68K_REG_A0 + k)) { snprintf(buf, sizeof buf, "A%d: C %08X 68000 %08X", k, g_m68k.a[k], m68k_get_reg(M68K_REG_A0 + k)); why = buf; }
                uint16_t csr = m68k_get_sr(), gsr = m68k_get_reg(M68K_REG_SR) & 0xA71F;
                if (!why && csr != gsr && (csr ^ gsr) == 0x8000) { trace_only++; gsr = csr; }  /* trace mode: not modelled */
                if (!why && csr != gsr && (csr ^ gsr) == 0x0008 && (gsr & 0x0A) == 0x0A && (c->bytes[0] & 0xF0) == 0x80 && (c->bytes[1] & 0xC0) == 0xC0)
                    { gpgx_quirk++; gsr = csr; }   /* DIVU/DIVS overflow (V set): N as the hardware leaves it */
                if (!why && csr != gsr) { snprintf(buf, sizeof buf, "SR: C %04X 68000 %04X (from %04X)", csr, gsr, sr); why = buf; }
                if (!why && cpc != gpc) { snprintf(buf, sizeof buf, "next PC: C %06X 68000 %06X", cpc, gpc); why = buf; }
                for (int k = 0; k < nw && !why; k++) if (B(memC, wlog[k]) != B(memG, wlog[k])) { snprintf(buf, sizeof buf, "memory $%06X: C %02X 68000 %02X (%s)", wlog[k], B(memC, wlog[k]), B(memG, wlog[k]), k < cnw ? "C wrote" : "68000 wrote"); why = buf; }
            }
            if (why) {
                if (fails++ < 1 && bad_cases < verbose * 50) {
                    printf("FAIL $%06X %s\n  %s\n  D:", c->addr, c->src, why);
                    for (int k = 0; k < 8; k++) printf(" %08X", d[k]);
                    printf("\n  A:"); for (int k = 0; k < 8; k++) printf(" %08X", a[k]);
                    printf(" SR %04X\n", sr);
                    if (getenv("SEMDEBUG")) { uint32_t x = g_m68k.a[1]; printf("  a1 %08X memP", a[1]);
                        for (int k = 0; k < 4; k++) printf(" %02X", B(memP, a[1] + k));
                        printf(" memC"); for (int k = 0; k < 4; k++) printf(" %02X", B(memC, a[1] + k));
                        printf(" memG"); for (int k = 0; k < 4; k++) printf(" %02X", B(memG, a[1] + k));
                        printf(" GPGX a1 %08X C a1 %08X\n", m68k_get_reg(M68K_REG_A1), x); }
                }
            }
            t++; done++;
        restore:
            for (int k = 0; k < nw; k++) { uint32_t w = wlog[k]; B(memC, w) = B(memP, w); B(memG, w) = B(memP, w); }
        }
        if (fails) bad_cases++;
        for (int k = 0; k < c->len; k++) { put(memP, c->addr + k, keep[k]); put(memC, c->addr + k, keep[k]); put(memG, c->addr + k, keep[k]); }
    }
    printf("semcheck: %d statements, %ld trials (%ld redrawn: address error; %ld equal but for the trace bit, not modelled; %ld DIVU/DIVS overflows where GPGX differs from the 68000: N set, $80000000/-1 = 0), %d statements differ\n",
           ncases, done, skipped, trace_only, gpgx_quirk, bad_cases);
    return bad_cases != 0;
}
