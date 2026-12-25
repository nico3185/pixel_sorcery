/* t9.h - the TLCS-900/H machine state and operation semantics the generated C of a Neo Geo Pocket Color title
 * is written against (engine/tools/ngpc/t9_generate.py).
 *
 * Machine state: the names a TLCS-900/H core uses (pc, sr, f_dash, gprBank[4][4] = XWA XBC XDE XHL of each
 * register bank, gpr[4] = XIX XIY XIZ XSP, statusRFP = the current bank), so the generated code runs on the
 * reference core's hardware (the oracle runtime) or on a native one with the same symbols. Memory: loadB/W/L,
 * storeB/W/L (little endian; 32-bit as two 16-bit accesses). Flags in sr: S 0x80, Z 0x40, H 0x10, V 0x04,
 * N 0x02, C 0x01; IFF in bits 12-14, RFP in bits 8-9.
 *
 * Each operation reproduces the state the reference core leaves (flags included, its quirks included: long
 * logical operations leave V, INC/DEC of a word or long register leave the flags, shifts by A count 16 for
 * 0...). Checked per statement against the core from random states (engine/tools/ngpc/t9_semcheck.py).
 * Host: little endian.
 */
#ifndef NGPC_T9_H
#define NGPC_T9_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

extern uint32_t pc, gprBank[4][4], gpr[4], rErr;
extern uint16_t sr;
extern uint8_t f_dash, statusRFP;
uint8_t loadB(uint32_t a);
uint16_t loadW(uint32_t a);
uint32_t loadL(uint32_t a);
void storeB(uint32_t a, uint8_t v);
void storeW(uint32_t a, uint16_t v);
void storeL(uint32_t a, uint32_t v);
void changedSP(void);
void setStatusIFF(uint8_t iff);
void setStatusRFP(uint8_t rfp);
void int_check_pending(void);
void set_interrupt(uint8_t index, bool set);
uint8_t dmaLoadB(uint8_t cr);
uint16_t dmaLoadW(uint8_t cr);
uint32_t dmaLoadL(uint8_t cr);
void dmaStoreB(uint8_t cr, uint8_t v);
void dmaStoreW(uint8_t cr, uint16_t v);
void dmaStoreL(uint8_t cr, uint32_t v);
#ifdef T9_INLINE_MEM
/* the 68000 build: work RAM ($4000-$6FFB) read and written in place, in the generated code itself (no call; a
 * constant address folds to one access) - the rest through the hardware's functions, as before */
extern uint8_t CPUExRAM[];
#ifdef T9_INLINE_CART
/* the cartridge ($200000 on) at its own address (the SSF2 mapper's banks 4-7: hw.c's cart_window) */
extern uint32_t hw_cart_len;
#define T9_CART(o, n) ((o) <= hw_cart_len - (n))
static inline __attribute__((always_inline)) const volatile uint8_t *t9_cart(uint32_t o)
{
    return (const volatile uint8_t *)0x200000 + o;
}
#else
#define T9_CART(o, n) 0
#define t9_cart(o) ((const volatile uint8_t *)0)
#endif
/* the Pocket's work RAM ($4000-$6FFB here): T9_PRAM (the Genesis build, linkgen.ld) - at $FFC000, a Pocket address a
 * the 68000's a - $8000: a constant one a 16-bit absolute address, a computed one -32768(An); no mask, no base added
 * (an address with its top byte set goes the slow way, which masks it). Its bytes swapped in pairs (the Pocket's a at
 * a ^ 1, hw.c the same): a little-endian word at an even address is the 68000's own word, a long its long with its
 * halves swapped */
#ifdef T9_PRAM
#define T9_RIN(a) ((uint32_t)(a) - 0x4000u < 0x2FFCu)
#define T9_RP(a) ((uint8_t *)((uint32_t)(a) - 0x8000u))
#ifndef T9_SW
#define T9_SW 1
#endif
#define T9_RB(a) (*T9_RP((uint32_t)(a) ^ T9_SW))
static inline __attribute__((always_inline)) uint16_t t9_rw(uint32_t a)
{ if (T9_SW && !(a & 1)) return *(const uint16_t *)T9_RP(a); return (uint16_t)(T9_RB(a) | T9_RB(a + 1) << 8); }
static inline __attribute__((always_inline)) uint32_t t9_rl(uint32_t a)
{ if (T9_SW && !(a & 1)) { uint32_t v = *(const uint32_t *)T9_RP(a); return v << 16 | v >> 16; } return t9_rw(a) | (uint32_t)t9_rw(a + 2) << 16; }
static inline __attribute__((always_inline)) void t9_ww(uint32_t a, uint16_t v)
{ if (T9_SW && !(a & 1)) *(uint16_t *)T9_RP(a) = v; else { T9_RB(a) = (uint8_t)v; T9_RB(a + 1) = (uint8_t)(v >> 8); } }
static inline __attribute__((always_inline)) void t9_wl(uint32_t a, uint32_t v)
{ if (T9_SW && !(a & 1)) *(uint32_t *)T9_RP(a) = v << 16 | v >> 16; else { t9_ww(a, (uint16_t)v); t9_ww(a + 2, (uint16_t)(v >> 16)); } }
#else
#define T9_RIN(a) (((uint32_t)(a) & 0xFFFFFF) - 0x4000u < 0x2FFCu)
#define T9_RP(a) (CPUExRAM + (((uint32_t)(a) & 0xFFFFFF) - 0x4000u))
#define T9_RB(a) (*T9_RP(a))
static inline __attribute__((always_inline)) uint16_t t9_rw(uint32_t a) { const uint8_t *p_ = T9_RP(a); return (uint16_t)(p_[0] | p_[1] << 8); }
static inline __attribute__((always_inline)) uint32_t t9_rl(uint32_t a)
{ const uint8_t *p_ = T9_RP(a); return (uint32_t)p_[0] | (uint32_t)p_[1] << 8 | (uint32_t)p_[2] << 16 | (uint32_t)p_[3] << 24; }
static inline __attribute__((always_inline)) void t9_ww(uint32_t a, uint16_t v) { uint8_t *p_ = T9_RP(a); p_[0] = (uint8_t)v; p_[1] = (uint8_t)(v >> 8); }
static inline __attribute__((always_inline)) void t9_wl(uint32_t a, uint32_t v)
{ uint8_t *p_ = T9_RP(a); p_[0] = (uint8_t)v; p_[1] = (uint8_t)(v >> 8); p_[2] = (uint8_t)(v >> 16); p_[3] = (uint8_t)(v >> 24); }
#endif
static inline __attribute__((always_inline)) uint8_t t9_lB(uint32_t a)
{
    if (T9_RIN(a)) return T9_RB(a);
    uint32_t o = (a & 0xFFFFFF) - 0x200000;
    if (T9_CART(o, 1)) return *t9_cart(o);
    return loadB(a);
}
static inline __attribute__((always_inline)) uint16_t t9_lW(uint32_t a)
{
    if (T9_RIN(a)) return t9_rw(a);
    uint32_t o = (a & 0xFFFFFF) - 0x200000;
    if (T9_CART(o, 2)) { const volatile uint8_t *p_ = t9_cart(o); return (uint16_t)(p_[0] | p_[1] << 8); }
    return loadW(a);
}
static inline __attribute__((always_inline)) uint32_t t9_lL(uint32_t a)
{
    if (T9_RIN(a)) return t9_rl(a);
    uint32_t o = (a & 0xFFFFFF) - 0x200000;
    if (T9_CART(o, 4)) { const volatile uint8_t *p_ = t9_cart(o); return (uint32_t)p_[0] | (uint32_t)p_[1] << 8 | (uint32_t)p_[2] << 16 | (uint32_t)p_[3] << 24; }
    return loadL(a);
}
static inline __attribute__((always_inline)) void t9_sB(uint32_t a, uint8_t v) { if (T9_RIN(a)) T9_RB(a) = v; else storeB(a, v); }
static inline __attribute__((always_inline)) void t9_sW(uint32_t a, uint16_t v) { if (T9_RIN(a)) t9_ww(a, v); else storeW(a, v); }
static inline __attribute__((always_inline)) void t9_sL(uint32_t a, uint32_t v) { if (T9_RIN(a)) t9_wl(a, v); else storeL(a, v); }
#define loadB t9_lB
#define loadW t9_lW
#define loadL t9_lL
#define storeB t9_sB
#define storeW t9_sW
#define storeL t9_sL
#endif

/* ---- registers ---------------------------------------------------------------------------------------- */
#define T9_XSP gpr[3]
/* 3-bit register fields of the current bank: byte W A B C D E H L, word WA..SP, long XWA..XSP */
#define RB(i) (((uint8_t *)&gprBank[statusRFP][(i) >> 1])[((i) & 1) ^ 1])
#define RW0(i) (((uint16_t *)&gprBank[statusRFP][(i)])[0])        /* WA BC DE HL */
#define RW1(i) (((uint16_t *)&gpr[(i) - 4])[0])                  /* IX IY IZ SP */
#define RL0(i) (gprBank[statusRFP][(i)])
#define RL1(i) (gpr[(i) - 4])
/* extended register codes (any bank, previous bank, XIX..XSP; others read the error register) */
static inline uint32_t *t9_rcL_p(uint8_t c)
{
    if (c >= 0xF0) return &gpr[(c >> 2) & 3];
    if (c >= 0xE0) return &gprBank[statusRFP][(c >> 2) & 3];
    if (c >= 0xD0) return statusRFP ? &gprBank[statusRFP - 1][(c >> 2) & 3] : &rErr;
    if (c < 0x40) return &gprBank[c >> 4][(c >> 2) & 3];
    return &rErr;
}
#define RCB(c) (((uint8_t *)t9_rcL_p(c))[(c) & 3])
#define RCW(c) (((uint16_t *)t9_rcL_p(c))[((c) >> 1) & 1])
#define RCL(c) (*t9_rcL_p(c))

/* ---- flags -------------------------------------------------------------------------------------------- */
#define FS 0x80
#define FZ 0x40
#define FH 0x10
#define FV 0x04
#define FN 0x02
#define FC 0x01
#define FLAGC (sr & 1)
#define FLAGZ ((sr >> 6) & 1)
#define FLAGS ((sr >> 7) & 1)
#define FLAGV ((sr >> 2) & 1)
#define FLAGH ((sr >> 4) & 1)
#define FLAGN ((sr >> 1) & 1)
#define SETF(m, c) do { if (c) sr |= (m); else sr &= (uint16_t)~(m); } while (0)

static inline int t9_parity8(uint8_t v) { return !(__builtin_popcount(v) & 1); }
static inline int t9_parity16(uint16_t v) { return !(__builtin_popcount(v) & 1); }

static inline bool t9_cc(int cc)
{
    switch (cc) {
    case 0: return 0;
    case 1: return FLAGS ^ FLAGV;
    case 2: return FLAGZ | (FLAGS ^ FLAGV);
    case 3: return FLAGC | FLAGZ;
    case 4: return FLAGV;
    case 5: return FLAGS;
    case 6: return FLAGZ;
    case 7: return FLAGC;
    case 8: return 1;
    case 9: return !(FLAGS ^ FLAGV);
    case 10: return !(FLAGZ | (FLAGS ^ FLAGV));
    case 11: return !(FLAGC | FLAGZ);
    case 12: return !FLAGV;
    case 13: return !FLAGS;
    case 14: return !FLAGZ;
    default: return !FLAGC;
    }
}

/* ---- stack -------------------------------------------------------------------------------------------- */
static inline void push8(uint8_t v) { T9_XSP -= 1; storeB(T9_XSP, v); }
static inline void push16(uint16_t v) { T9_XSP -= 2; storeW(T9_XSP, v); }
static inline void push32(uint32_t v) { T9_XSP -= 4; storeL(T9_XSP, v); }
static inline uint8_t pop8(void) { uint8_t v = loadB(T9_XSP); T9_XSP += 1; return v; }
static inline uint16_t pop16(void) { uint16_t v = loadW(T9_XSP); T9_XSP += 2; return v; }
static inline uint32_t pop32(void) { uint32_t v = loadL(T9_XSP); T9_XSP += 4; return v; }

/* ---- arithmetic (the flag rules of the reference core) -------------------------------------------------- */
static inline uint8_t t9_add8(uint8_t d, uint8_t s)
{
    uint8_t half = (d & 0xF) + (s & 0xF); uint32_t rc = (uint32_t)d + s; uint8_t r = (uint8_t)rc;
    SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int8_t)d >= 0 && (int8_t)s >= 0 && (int8_t)r < 0) || ((int8_t)d < 0 && (int8_t)s < 0 && (int8_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFF); return r;
}
static inline uint16_t t9_add16(uint16_t d, uint16_t s)
{
    uint16_t half = (d & 0xF) + (s & 0xF); uint32_t rc = (uint32_t)d + s; uint16_t r = (uint16_t)rc;
    SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int16_t)d >= 0 && (int16_t)s >= 0 && (int16_t)r < 0) || ((int16_t)d < 0 && (int16_t)s < 0 && (int16_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFFFF); return r;
}
static inline uint32_t t9_add32(uint32_t d, uint32_t s)
{
    uint64_t rc = (uint64_t)d + s; uint32_t r = (uint32_t)rc;
    SETF(FS, r & 0x80000000u); SETF(FZ, r == 0);
    SETF(FV, ((int32_t)d >= 0 && (int32_t)s >= 0 && (int32_t)r < 0) || ((int32_t)d < 0 && (int32_t)s < 0 && (int32_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFFFFFFFFu); return r;
}
static inline uint8_t t9_adc8(uint8_t d, uint8_t s)
{
    unsigned c = FLAGC; uint8_t half = (d & 0xF) + (s & 0xF) + c; uint32_t rc = (uint32_t)d + s + c; uint8_t r = (uint8_t)rc;
    SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int8_t)d >= 0 && (int8_t)s >= 0 && (int8_t)r < 0) || ((int8_t)d < 0 && (int8_t)s < 0 && (int8_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFF); return r;
}
static inline uint16_t t9_adc16(uint16_t d, uint16_t s)
{
    unsigned c = FLAGC; uint16_t half = (d & 0xF) + (s & 0xF) + c; uint32_t rc = (uint32_t)d + s + c; uint16_t r = (uint16_t)rc;
    SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int16_t)d >= 0 && (int16_t)s >= 0 && (int16_t)r < 0) || ((int16_t)d < 0 && (int16_t)s < 0 && (int16_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFFFF); return r;
}
static inline uint32_t t9_adc32(uint32_t d, uint32_t s)
{
    uint64_t rc = (uint64_t)d + s + FLAGC; uint32_t r = (uint32_t)rc;
    SETF(FS, r & 0x80000000u); SETF(FZ, r == 0);
    SETF(FV, ((int32_t)d >= 0 && (int32_t)s >= 0 && (int32_t)r < 0) || ((int32_t)d < 0 && (int32_t)s < 0 && (int32_t)r >= 0));
    sr &= ~FN; SETF(FC, rc > 0xFFFFFFFFu); return r;
}
static inline uint8_t t9_sub8(uint8_t d, uint8_t s)
{
    uint8_t half = (d & 0xF) - (s & 0xF); uint32_t rc = (uint32_t)d - s; uint8_t r = (uint8_t)rc;
    SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int8_t)d >= 0 && (int8_t)s < 0 && (int8_t)r < 0) || ((int8_t)d < 0 && (int8_t)s >= 0 && (int8_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFF); return r;
}
static inline uint16_t t9_sub16(uint16_t d, uint16_t s)
{
    uint16_t half = (d & 0xF) - (s & 0xF); uint32_t rc = (uint32_t)d - s; uint16_t r = (uint16_t)rc;
    SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int16_t)d >= 0 && (int16_t)s < 0 && (int16_t)r < 0) || ((int16_t)d < 0 && (int16_t)s >= 0 && (int16_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFFFF); return r;
}
static inline uint32_t t9_sub32(uint32_t d, uint32_t s)
{
    uint64_t rc = (uint64_t)d - s; uint32_t r = (uint32_t)rc;
    SETF(FS, r & 0x80000000u); SETF(FZ, r == 0);
    SETF(FV, ((int32_t)d >= 0 && (int32_t)s < 0 && (int32_t)r < 0) || ((int32_t)d < 0 && (int32_t)s >= 0 && (int32_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFFFFFFFFu); return r;
}
static inline uint8_t t9_sbc8(uint8_t d, uint8_t s)
{
    unsigned c = FLAGC; uint8_t half = (d & 0xF) - (s & 0xF) - c; uint32_t rc = (uint32_t)d - s - c; uint8_t r = (uint8_t)rc;
    SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int8_t)d >= 0 && (int8_t)s < 0 && (int8_t)r < 0) || ((int8_t)d < 0 && (int8_t)s >= 0 && (int8_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFF); return r;
}
static inline uint16_t t9_sbc16(uint16_t d, uint16_t s)
{
    unsigned c = FLAGC; uint16_t half = (d & 0xF) - (s & 0xF) - c; uint32_t rc = (uint32_t)d - s - c; uint16_t r = (uint16_t)rc;
    SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FH, half > 0xF);
    SETF(FV, ((int16_t)d >= 0 && (int16_t)s < 0 && (int16_t)r < 0) || ((int16_t)d < 0 && (int16_t)s >= 0 && (int16_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFFFF); return r;
}
static inline uint32_t t9_sbc32(uint32_t d, uint32_t s)
{
    uint64_t rc = (uint64_t)d - s - FLAGC; uint32_t r = (uint32_t)rc;
    SETF(FS, r & 0x80000000u); SETF(FZ, r == 0);
    SETF(FV, ((int32_t)d >= 0 && (int32_t)s < 0 && (int32_t)r < 0) || ((int32_t)d < 0 && (int32_t)s >= 0 && (int32_t)r >= 0));
    sr |= FN; SETF(FC, rc > 0xFFFFFFFFu); return r;
}
/* AND/OR/XOR: S Z (+ parity in V for byte and word), H = 1 for AND, N = C = 0 */
static inline uint8_t t9_logic8(uint8_t r, int and_) { SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); SETF(FH, and_); sr &= ~(FN | FC); return r; }
static inline uint16_t t9_logic16(uint16_t r, int and_) { SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); SETF(FH, and_); sr &= ~(FN | FC); return r; }
static inline uint32_t t9_logic32(uint32_t r, int and_) { SETF(FS, r & 0x80000000u); SETF(FZ, r == 0); SETF(FH, and_); sr &= ~(FN | FC); return r; }

/* INC/DEC #n of a byte register or of memory (byte, word): flags as the core sets them */
static inline uint8_t t9_inc8(uint8_t d, uint8_t v)
{
    uint8_t half = (d & 0xF) + v; uint8_t r = (uint8_t)(d + v);
    SETF(FS, r & 0x80); SETF(FV, (int8_t)d >= 0 && (int8_t)r < 0); SETF(FH, half > 0xF); SETF(FZ, r == 0); sr &= ~FN; return r;
}
static inline uint16_t t9_inc16(uint16_t d, uint8_t v)
{
    uint8_t half = (d & 0xF) + v; uint16_t r = (uint16_t)(d + v);
    SETF(FZ, r == 0); SETF(FH, half > 0xF); SETF(FS, r & 0x8000); sr &= ~FN; SETF(FV, (int16_t)d >= 0 && (int16_t)r < 0); return r;
}
static inline uint8_t t9_dec8(uint8_t d, uint8_t v)
{
    uint8_t half = (d & 0xF) - v; uint8_t r = (uint8_t)(d - v);
    SETF(FS, r & 0x80); SETF(FV, (int8_t)d < 0 && (int8_t)r >= 0); SETF(FH, half > 0xF); SETF(FZ, r == 0); sr |= FN; return r;
}
static inline uint16_t t9_dec16(uint16_t d, uint8_t v)
{
    uint8_t half = (d & 0xF) - v; uint16_t r = (uint16_t)(d - v);
    SETF(FZ, r == 0); SETF(FH, half > 0xF); SETF(FS, r & 0x8000); sr |= FN; SETF(FV, (int16_t)d < 0 && (int16_t)r >= 0); return r;
}

/* MUL/DIV: the core's generic division (V on overflow or /0, the /0 result pattern) */
static inline uint16_t t9_div8(uint16_t val, uint8_t div)
{
    if (div == 0) { sr |= FV; return (uint16_t)((val << 8) | ((val >> 8) ^ 0xFF)); }
    uint16_t q = val / div, r = val % div;
    SETF(FV, q > 0xFF); return (uint16_t)((q & 0xFF) | ((r & 0xFF) << 8));
}
static inline uint32_t t9_div16(uint32_t val, uint16_t div)
{
    if (div == 0) { sr |= FV; return (val << 16) | ((val >> 16) ^ 0xFFFF); }
    uint32_t q = val / div, r = val % div;
    SETF(FV, q > 0xFFFF); return (q & 0xFFFF) | ((r & 0xFFFF) << 16);
}
static inline uint16_t t9_divs8(int16_t val, int8_t div)
{
    if (div == 0) { sr |= FV; return (uint16_t)((val << 8) | ((val >> 8) ^ 0xFF)); }
    int16_t q = val / div, r = val % div;
    SETF(FV, q > 0xFF); return (uint16_t)((q & 0xFF) | ((r & 0xFF) << 8));
}
static inline uint32_t t9_divs16(int32_t val, int16_t div)
{
    if (div == 0) { sr |= FV; return (uint32_t)((val << 16) | ((val >> 16) ^ 0xFFFF)); }
    int32_t q = val / div, r = val % div;
    SETF(FV, q > 0xFFFF); return (uint32_t)((q & 0xFFFF) | ((r & 0xFFFF) << 16));
}

/* rotates and shifts of memory (one position) */
static inline uint8_t t9_szp8(uint8_t r) { SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); return r; }
static inline uint16_t t9_szp16(uint16_t r) { SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); return r; }
static inline uint32_t t9_sz32(uint32_t r) { SETF(FS, r & 0x80000000u); SETF(FZ, r == 0); return r; }

/* register rotates/shifts by a count (1..16), the core's loop semantics; `p` points at the register */
static inline void t9_rlc8(uint8_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 0x80); *p <<= 1; if (FLAGC) *p |= 1; } SETF(FS, *p & 0x80); SETF(FZ, *p == 0); SETF(FV, t9_parity8(*p)); sr &= ~(FH | FN); }
static inline void t9_rlc16(uint16_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 0x8000); *p <<= 1; if (FLAGC) *p |= 1; } SETF(FS, *p & 0x8000); SETF(FZ, *p == 0); SETF(FV, t9_parity16(*p)); sr &= ~(FH | FN); }
static inline void t9_rlc32(uint32_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 0x80000000u); *p <<= 1; if (FLAGC) *p |= 1; } SETF(FS, *p & 0x80000000u); SETF(FZ, *p == 0); sr &= ~(FH | FN); }
static inline void t9_rrc8(uint8_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 1); *p >>= 1; if (FLAGC) *p |= 0x80; } SETF(FS, *p & 0x80); SETF(FZ, *p == 0); SETF(FV, t9_parity8(*p)); sr &= ~(FH | FN); }
static inline void t9_rrc16(uint16_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 1); *p >>= 1; if (FLAGC) *p |= 0x8000; } SETF(FS, *p & 0x8000); SETF(FZ, *p == 0); SETF(FV, t9_parity16(*p)); sr &= ~(FH | FN); }
static inline void t9_rrc32(uint32_t *p, int sa) { for (int i = 0; i < sa; i++) { SETF(FC, *p & 1); *p >>= 1; if (FLAGC) *p |= 0x80000000u; } SETF(FS, *p & 0x80000000u); SETF(FZ, *p == 0); sr &= ~(FH | FN); }
static inline void t9_rl8(uint8_t *p, int sa) { uint8_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 0x80); r <<= 1; if (t) r |= 1; *p = r; } SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); sr &= ~(FH | FN); }
static inline void t9_rl16(uint16_t *p, int sa) { uint16_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 0x8000); r <<= 1; if (t) r |= 1; *p = r; } SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); sr &= ~(FH | FN); }
static inline void t9_rl32(uint32_t *p, int sa) { uint32_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 0x80000000u); r <<= 1; if (t) r |= 1; *p = r; } SETF(FS, r & 0x80000000u); SETF(FZ, r == 0); sr &= ~(FH | FN); }
static inline void t9_rr8(uint8_t *p, int sa) { uint8_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 1); r >>= 1; if (t) r |= 0x80; *p = r; } SETF(FS, r & 0x80); SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); sr &= ~(FH | FN); }
static inline void t9_rr16(uint16_t *p, int sa) { uint16_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 1); r >>= 1; if (t) r |= 0x8000; *p = r; } SETF(FS, r & 0x8000); SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); sr &= ~(FH | FN); }
static inline void t9_rr32(uint32_t *p, int sa) { uint32_t r = 0; for (int i = 0; i < sa; i++) { r = *p; int t = FLAGC; SETF(FC, r & 1); r >>= 1; if (t) r |= 0x80000000u; *p = r; } SETF(FS, r & 0x80000000u); SETF(FZ, r == 0); sr &= ~(FH | FN); }
/* SLA/SRA/SLL/SRL by sa (1..16): shift by sa-1, carry from the top/bottom bit, one more */
static inline void t9_sla8(uint8_t *p, int sa) { sa--; int8_t r = (int8_t)((int8_t)*p << sa); SETF(FC, r & 0x80); r = (int8_t)(r << 1); SETF(FS, r & 0x80); *p = (uint8_t)r; SETF(FZ, r == 0); SETF(FV, t9_parity8((uint8_t)r)); sr &= ~(FH | FN); }
static inline void t9_sla16(uint16_t *p, int sa) { sa--; int16_t r = (int16_t)((int16_t)*p << sa); SETF(FC, r & 0x8000); r = (int16_t)(r << 1); SETF(FS, r & 0x8000); *p = (uint16_t)r; SETF(FZ, r == 0); SETF(FV, t9_parity16((uint16_t)r)); sr &= ~(FH | FN); }
static inline void t9_sla32(uint32_t *p, int sa) { sa--; uint32_t r = *p << sa; SETF(FC, r & 0x80000000u); r <<= 1; SETF(FS, r & 0x80000000u); *p = r; SETF(FZ, r == 0); sr &= ~(FH | FN); }
static inline void t9_sra8(uint8_t *p, int sa) { sa--; int8_t r = (int8_t)((int8_t)*p >> sa); SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x80); *p = (uint8_t)r; SETF(FZ, r == 0); SETF(FV, t9_parity8((uint8_t)r)); sr &= ~(FH | FN); }
static inline void t9_sra16(uint16_t *p, int sa) { sa--; int16_t r = (int16_t)((int16_t)*p >> sa); SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x8000); *p = (uint16_t)r; SETF(FZ, r == 0); SETF(FV, t9_parity16((uint16_t)r)); sr &= ~(FH | FN); }
static inline void t9_sra32(uint32_t *p, int sa) { sa--; int32_t r = (int32_t)*p >> sa; SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x80000000u); *p = (uint32_t)r; SETF(FZ, r == 0); sr &= ~(FH | FN); }
static inline void t9_sll8(uint8_t *p, int sa) { sa--; uint8_t r = (uint8_t)(*p << sa); SETF(FC, r & 0x80); r <<= 1; SETF(FS, r & 0x80); *p = r; SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); sr &= ~(FH | FN); }
static inline void t9_sll16(uint16_t *p, int sa) { sa--; uint16_t r = (uint16_t)(*p << sa); SETF(FC, r & 0x8000); r <<= 1; SETF(FS, r & 0x8000); *p = r; SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); sr &= ~(FH | FN); }
static inline void t9_sll32(uint32_t *p, int sa) { sa--; uint32_t r = *p << sa; SETF(FC, r & 0x80000000u); r <<= 1; SETF(FS, r & 0x80000000u); *p = r; SETF(FZ, r == 0); sr &= ~(FH | FN); }
static inline void t9_srl8(uint8_t *p, int sa) { sa--; uint8_t r = (uint8_t)(*p >> sa); SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x80); *p = r; SETF(FZ, r == 0); SETF(FV, t9_parity8(r)); sr &= ~(FH | FN); }
static inline void t9_srl16(uint16_t *p, int sa) { sa--; uint16_t r = (uint16_t)(*p >> sa); SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x8000); *p = r; SETF(FZ, r == 0); SETF(FV, t9_parity16(r)); sr &= ~(FH | FN); }
static inline void t9_srl32(uint32_t *p, int sa) { sa--; uint32_t r = *p >> sa; SETF(FC, r & 1); r >>= 1; SETF(FS, r & 0x80000000u); *p = r; SETF(FZ, r == 0); sr &= ~(FH | FN); }

/* ---- the runtime the generated functions call ----------------------------------------------------------- */
enum { T9_RET = 0, T9_TAIL = 1 };
typedef int (*t9_func_t)(void);
struct t9_func_entry { uint32_t addr; t9_func_t f; };
struct t9_ram_code { uint32_t addr; uint32_t len; const uint8_t *bytes; };   /* code copied to RAM (recomp.json ram_code) */
struct t9_ram_func { uint32_t addr; uint32_t copy; t9_func_t f; };    /* a function of t9_ram_codes[copy] */
/* the hardware after an instruction of `states` states: timers, the K2GE line counter, the Z80; an interrupt
 * taken there leaves pc at its handler - the instruction's successor `e` is where it returns (t9_irq) */
void t9_tick(int states);
extern uint32_t t9_o7;                   /* XSP before an LD XSP (the check after it: t9_generate.py) */
void t9_irq(uint32_t e);
int t9_run(uint32_t addr);               /* run from addr (pc) until a return (T9_RET) or a jump out (T9_TAIL) */
int t9_interp_one(uint32_t addr);         /* one instruction the generator left to the core (oracle build) */
#ifndef T9_SEMCHECK
/* an instruction's end; an interrupt taken there runs until it comes back - if it does not (t9_irq gave up: the game
 * went on in another context), this function returns to its dispatcher, which goes on at pc */
#define T9_END(st, e) do { uint32_t _e = (e); t9_tick(st); if (pc != _e) { t9_irq(_e); if (pc != _e) return T9_RET; } } while (0)
/* a call: run the callee until it returns to `nx`; if it returned elsewhere, return from this function too. A callee
 * that drops its return address (the game's stack popped past it) and jumps on is abandoned: the task switches of
 * SHP's scheduler would otherwise nest a C frame per switch until the stack overflows */
#define T9_CALL(nx) do { int _k; uint32_t _s = T9_XSP; do { _k = t9_run(pc); } while (_k == T9_TAIL && ((int32_t)(T9_XSP - _s) <= 0 || pc == (nx))); if (pc != (nx)) return T9_RET; } while (0)
#define T9_TAILJ() return T9_TAIL
#else
/* the per-statement check (t9_semcheck.py): one instruction's statement alone - its state count and successor are
 * recorded, the hardware does not advance, control leaves after it */
extern int t9_sc_st;
#define T9_END(st, e) do { t9_sc_st = (st); } while (0)
#define T9_CALL(nx) return T9_RET
#define T9_TAILJ() return T9_TAIL
#endif

extern uint64_t t9_insn_count;
#ifdef T9_COUNT
#define T9_I() (t9_insn_count++)
#else
#define T9_I() ((void)0)
#endif

#ifdef __cplusplus
}
#endif
#endif
