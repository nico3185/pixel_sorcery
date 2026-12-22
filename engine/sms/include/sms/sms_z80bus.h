/* sms_z80bus.h - the Master System's bus for statically recompiled Z80 code (included by genrecomp/ps_z80rt.h when
 * PS_Z80RT_BUS names it; the generated code of engine/tools/sms/sms_generate.py).
 *
 * The oracle model: the generated code runs on Genesis Plus GX's hardware in its Master System mode. Memory goes
 * through GPGX's mapper handlers (z80_readmem / z80_writemem), ports through z80_readport / z80_writeport with
 * GPGX's cycle counter brought up to the instruction's (the VDP's counters and interrupt flags are timed by it),
 * and the interrupt line is re-read after each port access. Everything as GPGX's own Z80 core counts it: master
 * clocks (15 a T-state), R incremented per opcode fetch, HALT burning 4 T-states at a time. */
#if !defined(SMS_Z80BUS_H) && !defined(PS_Z80RT_BUS_TAIL)
#define SMS_Z80BUS_H
#include <stdint.h>

extern unsigned char *z80_readmap[64];
extern void (*z80_writemem)(unsigned int address, unsigned char data);
extern unsigned char (*z80_readmem)(unsigned int address);
extern const uint8_t *sms_rom;                 /* cart.rom: code addresses are ROM offsets through the mapper */
extern int sms_missed;                         /* the dispatch found no generated code for (pc, bank) */
uint8_t sms_in(PsZ80 *z, uint16_t port, int early);
void sms_out(PsZ80 *z, uint16_t port, uint8_t v);

/* where CPU address a reads from now: a ROM offset (RAM and anything else give a value no code key has) */
#define SMS_OFF(a) ((uint32_t)(z80_readmap[((a) >> 10) & 63] + ((a) & 0x3FF) - sms_rom))

static inline uint8_t ps_z80_rd(PsZ80 *z, uint16_t a) { (void)z; return z80_readmem(a); }
static inline void ps_z80_wr(PsZ80 *z, uint16_t a, uint8_t v)
{
    z80_writemem(a, v);
    /* a mapper register: the next instruction may come from another bank - leave through the next boundary,
     * the run loop dispatches again on (pc, bank) */
    if (a >= 0xFFFC) z->cyc_end = z->cyc;
}

#define RD(a)     ps_z80_rd(z, (uint16_t)(a))
#define WR(a, v)  ps_z80_wr(z, (uint16_t)(a), (uint8_t)(v))
#define IN(p)     sms_in(z, (uint16_t)(p), 0)
#define OUT(p, v) sms_out(z, (uint16_t)(p), (uint8_t)(v))
#define CYC(t)    (z->cyc += (t) * 15)
#define RINC(n)   (z->r += (n))

/* instruction boundary, as GPGX's z80_run: the budget, then the EI shadow and the interrupt line */
#define CHK(pc_) do { \
    if (z->cyc >= z->cyc_end) { z->pc = (pc_); return; } \
    if (z->ei_block) z->ei_block = 0; \
    else if (z->irq_line && z->iff1) { z->pc = (pc_); goto take_int; } \
} while (0)
#define JUMPX(t) do { z->pc = (uint16_t)(t); goto dispatch; } while (0)
/* a jump into another slot: the code there if its bank is the one seen, else the dispatch */
#define JUMPK(t, off, lbl) do { if (SMS_OFF(t) == (uint32_t)(off)) goto lbl; JUMPX(t); } while (0)
#define RET()    JUMPX(POP16(z))
#define HALT(next) do { z->pc = (next); z->halted = 1; goto halted; } while (0)
/* IM 1 (the Master System's): RST $38 + 2 T-states of latency; the vector of IM 2 read as the MD driver runtime does */
#define TAKE_INT() do { z->halted = 0; z->iff1 = z->iff2 = 0; \
    PUSH16(z, z->pc); z->pc = (z->im == 2) ? (uint16_t)(RD((z->i << 8) | 0xFF) | (RD(((z->i << 8) | 0xFF) + 1) << 8)) : 0x0038; \
    CYC(13); } while (0)

#endif

/* the block I/O instructions, as GPGX's INI/IND/OUTI/OUTD (flags from B, the byte and L or C+-1); INI/IND read
 * the port 4 T-states before the instruction's end (GPGX's cycle-accurate port reads) */
#if defined(PS_Z80RT_BUS_TAIL) && !defined(SMS_Z80BUS_TAIL_DONE)
#define SMS_Z80BUS_TAIL_DONE
static inline void sms_blkio_flags(PsZ80 *z, uint8_t io, unsigned t)
{
    z->f = ps_z80_sz53[z->b] & ~FP;
    if (io & 0x80) z->f |= FN;
    if (t & 0x100) z->f |= FH | FC;
    z->f |= ps_z80_sz53p[(uint8_t)((t & 7) ^ z->b)] & FP;
}
static inline void INX(PsZ80 *z, int dir)
{
    uint8_t io = sms_in(z, GET_BC(z), 4 * 15);
    z->b--;
    WR(GET_HL(z), io); SET_HL(z, GET_HL(z) + dir);
    sms_blkio_flags(z, io, (unsigned)((uint8_t)(z->c + dir)) + io);
}
static inline void OUTX(PsZ80 *z, int dir)
{
    uint8_t io = RD(GET_HL(z));
    z->b--;
    OUT(GET_BC(z), io); SET_HL(z, GET_HL(z) + dir);
    sms_blkio_flags(z, io, (unsigned)z->l + io);
}
#endif
