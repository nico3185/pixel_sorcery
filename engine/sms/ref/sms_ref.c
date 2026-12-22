/* sms_ref - the Master System reference player and tracer (Genesis Plus GX's SMS mode, headless).
 *
 *   sms_ref <rom.sms> [frames]
 *
 * Built with SMS_ORACLE it is a title's <title>_oracle: the same player with the title's generated C running the
 * Z80's code (src/sms_rt.c), for the self-check (the same pads, RAM compared at every poll).
 *
 * Runs the cartridge for `frames` frames (default 600) with the pads of PS_POLL_REPLAY (sms_poll.h: also
 * checkpoints, watches, RAM dumps, screenshots, teleports - the same events as the recompiled port's).
 *
 * Code addresses are bank-aware: "AAAA:OOOOO" is the CPU address and where its bytes come from - the ROM
 * offset (hex, 5 digits) through the mapper at that moment, or R for RAM. The same CPU address in another
 * bank is another piece of code.
 *   SMS_PCS=file        the executed-code map: "AAAA:OOOOO count" per instruction address that ran
 *   SMS_FLOW=file       every distinct control transfer that is not a fall-through: "FROM TO J" (a jump, call,
 *                       return, RST) and "FROM TO I" (an interrupt or NMI taken after the instruction at FROM)
 *   SMS_ITRACE=file:N   the first N instructions: "AAAA:OOOOO af bc de hl ix iy sp" (registers before it)
 *   SMS_ITRACE_FROM=K   start the instruction trace at instruction K
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "shared.h"
#include "cpuhook.h"
#include "sms/sms_poll.h"

void genrecomp_config_default(void);
void (*cpu_hook)(hook_type_t type, int width, unsigned int address, unsigned int value);

static uint32_t s_bitmap[1024 * 512];

/* where the instruction at CPU address a comes from: a ROM offset, or -1 (RAM, BIOS, nothing) */
static long rom_off(unsigned a)
{
    const uint8_t *p = z80_readmap[(a >> 10) & 63] + (a & 0x3FF);
    if (cart.rom && p >= cart.rom && p < cart.rom + cart.romsize) return (long)(p - cart.rom);
    return -1;
}
static void key(char *o, unsigned a)
{
    long r = rom_off(a);
    if (r >= 0) sprintf(o, "%04X:%05lX", a & 0xFFFF, r); else sprintf(o, "%04X:R", a & 0xFFFF);
}
static uint8_t rdb(unsigned a) { return z80_readmap[(a >> 10) & 63][a & 0x3FF]; }

/* control-transfer opcodes: the instruction at a may leave pc elsewhere than its next byte */
static int is_transfer(unsigned a)
{
    uint8_t op = rdb(a);
    if (op == 0x10 || op == 0x18 || op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38) return 1;   /* DJNZ, JR */
    if ((op & 0xC7) == 0xC0 || op == 0xC9 || (op & 0xC7) == 0xC2 || op == 0xC3 || (op & 0xC7) == 0xC4 ||
        op == 0xCD || (op & 0xC7) == 0xC7 || op == 0xE9) return 1;                         /* RET, JP, CALL, RST */
    if ((op == 0xDD || op == 0xFD) && rdb(a + 1) == 0xE9) return 1;                       /* JP (IX/IY) */
    if (op == 0xED) { uint8_t o2 = rdb(a + 1); if ((o2 & 0xC7) == 0x45) return 1; }      /* RETN, RETI */
    return 0;
}

/* the executed-code map: key -> count, open addressing on (cpu address, rom offset + 1) */
typedef struct { uint32_t a; int32_t r; uint32_t n; } pcent_t;
static pcent_t *pc_tab; static size_t pc_cap = 1 << 20, pc_n;
static void pc_add(unsigned a, long r)
{
    uint64_t k = ((uint64_t)(r + 1) << 16 | a) * 0x9E3779B97F4A7C15ull;
    size_t h = (size_t)(k >> 44) & (pc_cap - 1);
    while (pc_tab[h].n) {
        if (pc_tab[h].a == a && pc_tab[h].r == (int32_t)r) { pc_tab[h].n++; return; }
        h = (h + 1) & (pc_cap - 1);
    }
    if (pc_n * 2 > pc_cap) return;
    pc_tab[h].a = a; pc_tab[h].r = (int32_t)r; pc_tab[h].n = 1; pc_n++;
}

static FILE *flowf;
static uint64_t *flow_tab; static size_t flow_cap = 1 << 20, flow_n;
static void flow_add(unsigned from, long rf, unsigned to, long rt, char k)
{
    uint64_t key_ = (((uint64_t)(rf + 1) & 0xFFFFF) << 44 | (uint64_t)from << 28 | ((uint64_t)(rt + 1) & 0xFFFFF) << 8 |
                     (uint64_t)(to >> 8)) ^ ((uint64_t)(to & 0xFF) << 56) ^ (k == 'I');
    key_ = key_ * 0x9E3779B97F4A7C15ull + 1;
    size_t h = (size_t)(key_ >> 44) & (flow_cap - 1);
    while (flow_tab[h]) { if (flow_tab[h] == key_) return; h = (h + 1) & (flow_cap - 1); }
    if (flow_n * 2 > flow_cap) return;
    flow_tab[h] = key_; flow_n++;
    char a[16], b[16];
    if (rf >= 0) sprintf(a, "%04X:%05lX", from, rf); else sprintf(a, "%04X:R", from);
    if (rt >= 0) sprintf(b, "%04X:%05lX", to, rt); else sprintf(b, "%04X:R", to);
    fprintf(flowf, "%s %s %c\n", a, b, k);
}

static FILE *itf; static long it_n, it_from, it_i;
static int have_prev; static unsigned prev_pc; static long prev_r;

static void hook(hook_type_t type, int width, unsigned int address, unsigned int value)
{
    (void)width; (void)value;
    if (type != HOOK_Z80_E) return;
    unsigned a = address & 0xFFFF;
    long r = rom_off(a);
    if (pc_tab) pc_add(a, r);
    if (flowf && have_prev) {
        unsigned d = (a - prev_pc) & 0xFFFF;
        int tr = is_transfer(prev_pc);
        if (tr ? (d == 0 || d > 4 || rdb(prev_pc) == 0xCD || (rdb(prev_pc) & 0xC7) == 0xC4) : d > 4)
            flow_add(prev_pc, prev_r, a, r, tr ? 'J' : 'I');
    }
    if (itf && it_i >= it_from && it_i < it_from + it_n) {
        char k[16]; key(k, a);
        fprintf(itf, "%s %04X %04X %04X %04X %04X %04X %04X\n", k, Z80.af.w.l, Z80.bc.w.l, Z80.de.w.l, Z80.hl.w.l,
                Z80.ix.w.l, Z80.iy.w.l, Z80.sp.w.l);
    }
    it_i++;
    have_prev = 1; prev_pc = a; prev_r = r;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: sms_ref <rom.sms> [frames]\n"); return 2; }
    long frames = argc > 2 ? atol(argv[2]) : 600;
    genrecomp_config_default();
    config.region_detect = 1;                 /* USA: NTSC 60 Hz, the export Master System */
    memset(&bitmap, 0, sizeof bitmap);
    bitmap.width = 1024; bitmap.height = 512; bitmap.pitch = 1024 * 4; bitmap.data = (uint8 *)s_bitmap;
    char path[1024]; snprintf(path, sizeof path, "%s", argv[1]);
    if (!load_rom(path)) { fprintf(stderr, "sms_ref: GPGX rejected %s\n", argv[1]); return 1; }
    if (!(system_hw & SYSTEM_SMS)) fprintf(stderr, "sms_ref: warning, system %02X is not a Master System\n", system_hw);
    audio_init(44100, 0);
    input.system[0] = SYSTEM_GAMEPAD; input.system[1] = SYSTEM_GAMEPAD;
    system_init();
    system_reset();
    bitmap.data = (uint8 *)s_bitmap;
#ifdef SMS_ORACLE
    { void sms_rt_install(void); sms_rt_install(); }   /* the generated code in place of GPGX's Z80 core */
#endif

    const char *e;
    FILE *pcf = NULL;
    if ((e = getenv("SMS_PCS")) && *e) { pcf = fopen(e, "w"); pc_tab = calloc(pc_cap, sizeof *pc_tab); }
    if ((e = getenv("SMS_FLOW")) && *e) { flowf = fopen(e, "w"); flow_tab = calloc(flow_cap, sizeof *flow_tab); }
    if ((e = getenv("SMS_ITRACE")) && *e) {
        const char *c = strrchr(e, ':'); char p[512];
        snprintf(p, sizeof p, "%.*s", c ? (int)(c - e) : (int)strlen(e), e);
        itf = fopen(p, "w"); it_n = c ? atol(c + 1) : 100000;
        if ((e = getenv("SMS_ITRACE_FROM"))) it_from = atol(e);
    }
    if (pcf || flowf || itf) cpu_hook = hook;

    sms_poll_init(work_ram);
    static int16_t snd[4096 * 2];
    for (long fr = 0; fr < frames; fr++) {
        uint8_t pad;
        if (!sms_poll(&pad)) break;
        input.pad[0] = pad;
        system_frame_sms(0);
        audio_update(snd);
        if (getenv("SMS_VPLOG") && fr < 3) fprintf(stderr, "viewport %d,%d %dx%d\n", bitmap.viewport.x, bitmap.viewport.y, bitmap.viewport.w, bitmap.viewport.h);
        sms_poll_frame((const uint32_t *)(bitmap.data + bitmap.viewport.y * bitmap.pitch) + bitmap.viewport.x,
                       bitmap.viewport.w, bitmap.viewport.h, bitmap.pitch / 4);
    }
    sms_poll_done();
    if (flowf) fclose(flowf);
    if (pcf) {
        for (size_t i = 0; i < pc_cap; i++) if (pc_tab[i].n) {
            if (pc_tab[i].r >= 0) fprintf(pcf, "%04X:%05X %u\n", pc_tab[i].a, pc_tab[i].r, pc_tab[i].n);
            else fprintf(pcf, "%04X:R %u\n", pc_tab[i].a, pc_tab[i].n);
        }
        fclose(pcf);
        fprintf(stderr, "sms_ref: %zu instruction addresses executed\n", pc_n);
    }
    if (itf) fclose(itf);
    fprintf(stderr, "sms_ref: %ld polls, %ld instructions\n", sms_poll_index(), it_i);
    return 0;
}
