/*
 * genrecomp reference runner: plays a ROM on Genesis Plus GX's own 68K
 * interpreter, with the same flags as a recomp (--headless, --record,
 * --frames, --press, --ram-dump). It is the ground truth a recomp is
 * compared against: record both, or dump RAM from both and diff, and the
 * first frame they disagree on is where the recompiled code went wrong.
 *
 *   genrecomp_ref --headless --frames 1800 --ram-dump ref:60 rom.gen
 *
 * Playing from an explorer's stuck point (tools/explore): GENRECOMP_STATE=stuck_N.state
 * starts there, GENRECOMP_PATCH=ADDR=WORD[,...] applies the run's ROM cheats,
 * GENRECOMP_PLAY_OUT=file records the pads from there ("P1 P2" hex per frame, written
 * on exit), R rewinds to the state (the recording restarts with it), and Backspace steps
 * back one second at a time over the last minute (the recording is cut to match).
 */

#include <genrecomp/genrecomp.h>
#include <genrecomp/platform.h>
#include <genrecomp/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL.h>

#include "shared.h"
#include "../../src/ps_png.h"

static uint8_t *s_state; static size_t s_state_len;
static uint16_t *s_play; static long s_play_n, s_play_cap;
#define REW_N 64                                     /* one state per second, the last minute */
static uint8_t *s_rew[REW_N]; static long s_rew_play[REW_N]; static int s_rew_head, s_rew_count;

#ifdef REF_EMBEDDED
#include "genrecomp/ps_menu.h"
uint8_t *ps_hw_sram(bool *there) { if (there) *there = sram.on; return sram.sram; }      /* ps_menu.c: the core's save memory */
/* a title's own player: the cartridge is in the program (cartridge.S), the file named on the
 * command line - the dump it was built from - is not read. load_rom wants a file: one for the moment of the load */
extern const uint8_t ref_cartridge[], ref_cartridge_end[];
static int cartridge_file(char *path, size_t n) {
    const char *t = getenv("TMPDIR"); if (!t || !*t) t = getenv("TEMP"); if (!t || !*t) t = "/tmp";
    snprintf(path, n, "%s/ref_cartridge_%lx.bin", t, (unsigned long)time(NULL) ^ (unsigned long)(uintptr_t)&path);
    FILE *f = fopen(path, "wbx"); if (!f) return 0;
    size_t len = (size_t)(ref_cartridge_end - ref_cartridge), w = fwrite(ref_cartridge, 1, len, f);
    if (fclose(f) || w != len) { remove(path); return 0; }
    return 1;
}
#endif

void ps_megacd_bios(void); void ps_megacd_brm(bool load_files, bool save);

static void write_play(void) {
    const char *out = getenv("GENRECOMP_PLAY_OUT");
    FILE *f = out ? fopen(out, "w") : NULL;
    if (!f) return;
    for (long i = 0; i < s_play_n; i++) fprintf(f, "%04X 0000\n", s_play[i]);
    fclose(f);
    printf("ref: %ld frames of play -> %s\n", s_play_n, out);
}

static unsigned s_cur_frame;   /* the frame being run (PS_ITRACE, PS_WWATCH; set in every build) */
#ifdef HOOK_CPU
/* PS_PCRING=1 (builds with HOOK_CPU, e.g. build-trace): the main CPU's last 512 instruction
 * addresses, appended to PS_RAMDUMP_AT's dump (oldest first) - the path into a crash */
#include "debug/cpuhook.h"
static uint32_t s_pcring[512]; static unsigned s_pcpos;
static int s_spmin_on; static uint32_t s_spmin = 0xFFFFFF; static int s_badread;
static void pc_hook(hook_type_t t, int w, unsigned int a, unsigned int v) {
    (void)w; (void)v;
    {   /* PS_ITRACE=FROM-TO: every main 68000 instruction of those frames (stderr: frame PC SR SP, cy = the CPU's cycle count in the frame, master clocks) */
        static long f0 = -2, f1; static long n;
        if (f0 == -2) { const char *e = getenv("PS_ITRACE"); f0 = -1; if (e) sscanf(e, "%ld-%ld", &f0, &f1); }
        if (t == HOOK_M68K_E && f0 >= 0 && s_cur_frame >= f0 && s_cur_frame <= f1 && n++ < 2000000)
            fprintf(stderr, "it %u %06X %04X %06X cy %u d0 %08X a0 %08X a1 %08X d1 %08X d2 %08X d7 %08X a4 %08X a5 %08X\n", s_cur_frame, a & 0xFFFFFF, m68k_get_reg(M68K_REG_SR), m68k_get_reg(M68K_REG_SP) & 0xFFFFFF, (unsigned)m68k.cycles, m68k_get_reg(M68K_REG_D0), m68k_get_reg(M68K_REG_A0), m68k_get_reg(M68K_REG_A1), m68k_get_reg(M68K_REG_D1), m68k_get_reg(M68K_REG_D2), m68k_get_reg(M68K_REG_D7), m68k_get_reg(M68K_REG_A4), m68k_get_reg(M68K_REG_A5));
    }
    /* stops once a game running from program/word RAM ($020000-$23FFFF) reaches the BIOS
     * ROM below $020000 or its error slots ($FFFD18-$FFFD1F): a jump the relocation missed */
    static int frozen, game; static unsigned prev, lastpc;
    if (t == HOOK_M68K_E) lastpc = a & 0xFFFFFF;
    {   /* PS_WWATCH=ADDR (with PS_PCRING=1): every main-CPU write to that RAM long (stderr: frame, PC, address, value) */
        static long ww = -2, we; if (ww == -2) { const char *e = getenv("PS_WWATCH"); char *x = 0; ww = e ? strtol(e, &x, 16) : -1;
            we = (x && *x == '-') ? strtol(x + 1, 0, 16) : (ww & 0xFFFFFF) + 4; static long wv = -2; (void)wv; }
        static long wval = -2; if (wval == -2) { const char *e = getenv("PS_WWATCH_VAL"); wval = e ? strtol(e, 0, 16) : -1; }
        if (ww >= 0 && t == HOOK_M68K_W && ((a & 0xFFFFFF) >= (unsigned)(ww & 0xFFFFFF)) && ((a & 0xFFFFFF) < (unsigned)(we & 0xFFFFFF))
            && (wval < 0 || (long)(v & 0xFFFF) == wval || (long)v == wval))
            fprintf(stderr, "ww %u %06X %06X %X w%d\n", s_cur_frame, lastpc, a & 0xFFFFFF, v, w);
    }
    /* PS_BADREAD: a disc game's reads where none of its data is (BIOS ROM $000200-$01FFFF, $040000-$1FFFFF)
     * while its own code runs: a pointer the relocation left at its cartridge address (first 64, distinct) */
    if (t == HOOK_M68K_R && s_badread && ((lastpc >= 0x020000 && lastpc < 0x040000) || (lastpc >= 0x200200 && lastpc < 0x240000))) {   /* not the menu ($200000+) */
        unsigned x = a & 0xFFFFFF; static unsigned seen[64]; static int ns; static unsigned sk[4][2]; static int sk_n = -1;
        if (sk_n < 0) {                            /* PS_BADREAD_SKIP=LO-HI[,LO-HI...]: PCs left out (a checksum loop, the menu) */
            sk_n = 0;
            for (const char *e = getenv("PS_BADREAD_SKIP"); e && *e && sk_n < 4; ) {
                if (sscanf(e, "%x-%x", &sk[sk_n][0], &sk[sk_n][1]) == 2) sk_n++;
                e = strchr(e, ','); if (e) e++;
            }
        }
        for (int q = 0; q < sk_n; q++) if (lastpc >= sk[q][0] && lastpc < sk[q][1]) return;
        if ((x >= 0x200 && x < 0x020000) || (x >= 0x040000 && x < 0x200000)) {
            int k; for (k = 0; k < ns && seen[k] != (lastpc << 8 ^ x); k++) ;
            if (k == ns && ns < 64) { seen[ns++] = lastpc << 8 ^ x; fprintf(stderr, "ref: bad read %06X at PC %06X\n", x, lastpc); }
        }
    }
    if (t == HOOK_M68K_E && s_spmin_on) {             /* PS_SPMIN: the lowest stack pointer in work RAM */
        uint32_t sp = m68k_get_reg(M68K_REG_SP) & 0xFFFFFF;
        if (sp >= 0xFF0000 && sp < s_spmin) { s_spmin = sp; fprintf(stderr, "ref: stack down to %06X at PC %06X\n", sp, a & 0xFFFFFF); }
    }
    if (t != HOOK_M68K_E || frozen) return;
    s_pcring[s_pcpos++ & 511] = a;
    a &= 0xFFFFFF;
    prev = a;
    if (a >= 0x020000 && a < 0x240000) game = 1;
    else if (game && (a < 0x020000 || (a >= 0xFFFD18 && a < 0xFFFD20)) && !getenv("PS_PCRING_NOFREEZE")) frozen = 1;   /* $FFFD20+: an image switch stub (swap.s) */
    {   /* PS_PCRING_STOP=LO-HI: also freeze when the PC enters that range (SH2 on the disc: an exception lands in
         * the BIOS's slots past $FFFD7E, inside the switch stub's area, so the default rule never fires) */
        static unsigned lo = 1, hi; if (lo == 1) { const char *e = getenv("PS_PCRING_STOP"); if (!e || sscanf(e, "%x-%x", &lo, &hi) != 2) lo = hi = 0; }
        if (game && a >= lo && a < hi) frozen = 1;
    }
}
#endif

/* PS_SLOTCENSUS=FILE: which palette-line-0 colour slots each VRAM tile draws with - sprites (all their
 * tiles) and plane cells whose palette is 0, sprite tiles in PS_CENSUS_SKIP=LO-HI left out (a character's
 * own art) - per zone (the byte at PS_CENSUS_ZONE, work RAM address, default SH1's $FE10), every frame.
 * PS_CENSUS_MODE=ADDR=VALUE counts only frames whose game mode byte (bit 7 aside) is VALUE.
 * FILE: "kind zone tile slot count" lines at exit (kind sprite / plane). */
static FILE *s_census; static unsigned s_skip_lo = 1, s_skip_hi = 0, s_zone_addr = 0xFE10, s_mode_addr, s_mode_val;
static unsigned s_cnt[2][8][0x800][16];
#define VB(a) READ_BYTE(vram, (a) & 0xFFFF)          /* VRAM byte as the VDP sees it */
static void census_write(void) {
    if (!s_census) return;
    for (int k = 0; k < 2; k++) for (int z = 0; z < 8; z++) for (int t = 0; t < 0x800; t++) for (int c = 1; c < 16; c++)
        if (s_cnt[k][z][t][c]) fprintf(s_census, "%s %d %03X %d %u\n", k ? "plane" : "sprite", z, t, c, s_cnt[k][z][t][c]);
    fclose(s_census); s_census = NULL;
}
static void census_tile(int k, int z, unsigned t) {
    for (int i = 0; i < 32; i++) { uint8_t b = VB((t & 0x7FF) * 32 + (unsigned)i); if (b >> 4) s_cnt[k][z][t & 0x7FF][b >> 4]++; if (b & 15) s_cnt[k][z][t & 0x7FF][b & 15]++; }
}
static void census_frame(void) {
    if (s_mode_addr && (READ_BYTE(work_ram, s_mode_addr) & 0x7F) != s_mode_val) return;   /* PS_CENSUS_MODE: in a level only */
    int z = READ_BYTE(work_ram, s_zone_addr) & 7;
    unsigned sat = ((unsigned)reg[5] & 0x7E) << 9, link = 0;
    for (int n = 0; n < 80; n++) {
        unsigned e = sat + link * 8;
        unsigned size = VB(e + 2), next = VB(e + 3) & 0x7F, attr = (unsigned)VB(e + 4) << 8 | VB(e + 5);
        unsigned tile = attr & 0x7FF;
        if (!((attr >> 13) & 3) && !(tile >= s_skip_lo && tile < s_skip_hi)) {
            int w = ((size >> 2) & 3) + 1, h = (size & 3) + 1;
            for (int i = 0; i < w * h; i++) census_tile(0, z, tile + (unsigned)i);
        }
        if (!next) break; link = next;
    }
    unsigned pw = 32 << (reg[16] & 3), ph = 32 << ((reg[16] >> 4) & 3); if (pw > 128) pw = 128; if (ph > 128) ph = 128;
    unsigned base[2] = { ((unsigned)reg[2] & 0x38) << 10, ((unsigned)reg[4] & 7) << 13 };
    for (int b = 0; b < 2; b++) for (unsigned i = 0; i < pw * ph; i++) {
        unsigned a = base[b] + i * 2, en = (unsigned)VB(a) << 8 | VB(a + 1);
        if (!((en >> 13) & 3) && (en & 0x7FF)) census_tile(1, z, en & 0x7FF);
    }
}

int main(int argc, char *argv[]) {
    argc = platform_parse_args(argc, argv);
#ifdef HOOK_CPU
    if (getenv("PS_PCRING") || getenv("PS_SPMIN") || getenv("PS_BADREAD")) set_cpu_hook(pc_hook);
    s_badread = getenv("PS_BADREAD") != NULL;
    s_spmin_on = getenv("PS_SPMIN") != NULL;
#endif
#ifdef REF_EMBEDDED
    static char path[MAXPATHLEN];
    if (!cartridge_file(path, sizeof path)) { fprintf(stderr, "cannot write the cartridge to the temporary folder\n"); return 1; }
    if (!genrecomp_init(REF_EMBEDDED, 3)) { remove(path); return 1; }
#else
    if (argc < 2) {
        fprintf(stderr, "usage: genrecomp_ref [--headless] [--record out.mp4] "
                        "[--frames N] [--press F:BTN[:LEN]] [--ram-dump DIR:EVERY] rom.gen\n");
        return 1;
    }
    if (!genrecomp_init("genrecomp reference", 3)) return 1;
#endif
    { const char *e = getenv("PS_SLOTCENSUS"); if (e && *e) { s_census = fopen(e, "w"); atexit(census_write); }
      if ((e = getenv("PS_CENSUS_SKIP"))) sscanf(e, "%x-%x", &s_skip_lo, &s_skip_hi);
      if ((e = getenv("PS_CENSUS_ZONE"))) s_zone_addr = (unsigned)strtol(e, NULL, 16) & 0xFFFF;
      if ((e = getenv("PS_CENSUS_MODE"))) sscanf(e, "%x=%x", &s_mode_addr, &s_mode_val); }   /* ADDR=VALUE, e.g. F600=0C */

    /* Not genrecomp_load_rom: that stubs Z80 bus control for recompiled
     * code, and the reference must run the untouched hardware. */
#ifdef REF_EMBEDDED
    int loaded = load_rom(path); remove(path);
    if (!loaded) { fprintf(stderr, "the cartridge does not load\n"); return 1; }
#else
    ps_megacd_bios();                                  /* Mega CD discs: .cue/.iso/.chd */
    char path[MAXPATHLEN];
    strncpy(path, argv[1], sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    { void ps_60hz(const char *); ps_60hz(path); }   /* discs: their region's BIOS, 60 Hz (as genrecomp) */
    if (!load_rom(path)) { fprintf(stderr, "ref: cannot load %s\n", argv[1]); return 1; }
#endif
    audio_init(44100, 0);
    input.system[0] = SYSTEM_GAMEPAD;  /* before system_init: io_init binds ports */
    input.system[1] = SYSTEM_GAMEPAD;
    system_init();
    system_reset();
#ifdef REF_EMBEDDED
    ps_menu_set_title(REF_SAVES);                      /* its battery save memory: from <title>/save.srm (ps_menu.c) */
#endif
    ps_megacd_brm(!platform_is_headless(), false);
    const char *patch = getenv("GENRECOMP_PATCH");
    for (const char *q = patch; q && *q; ) {                /* GPGX keeps the ROM word-swapped */
        unsigned a, v;
        if (sscanf(q, "%x=%x", &a, &v) == 2) { cart.rom[a ^ 1] = (uint8)(v >> 8); cart.rom[(a + 1) ^ 1] = (uint8)v; }
        q = strchr(q, ',');
        if (q) q++;
    }
    const char *st = getenv("GENRECOMP_STATE");
    if (st && *st) {
        FILE *f = fopen(st, "rb");
        if (!f) { fprintf(stderr, "ref: cannot open %s\n", st); return 1; }
        s_state = malloc(STATE_SIZE);
        s_state_len = fread(s_state, 1, STATE_SIZE, f);
        fclose(f);
        state_load(s_state);
        printf("ref: from %s (R rewinds to it)\n", st);
    } else if (getenv("GENRECOMP_PLAY_OUT")) {   /* from power-on: record, R and Backspace work too */
        s_state = malloc(STATE_SIZE);
        s_state_len = state_save(s_state);
    }

    static uint8_t present[GEN_RENDER_WIDTH * GEN_RENDER_HEIGHT * 4];
    static int16_t audio[4096];
    for (;;) {
        if (!platform_poll_events()) break;
        if (s_state) {   /* R: back to the saved state, recording restarts */
            static int prev;
            int r = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_R];
            if (r && !prev) { state_load(s_state); s_play_n = 0; s_rew_count = 0; printf("ref: rewound\n"); fflush(stdout); }
            prev = r;
            static int prevb;
            int b = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_BACKSPACE];
            if (b && !prevb && s_rew_count > 1) {      /* the newest is now: go to the one before */
                s_rew_count--;
                s_rew_head = (s_rew_head + REW_N - 1) % REW_N;
                int i = (s_rew_head + REW_N - 1) % REW_N;
                state_load(s_rew[i]);
                s_play_n = s_rew_play[i];
                printf("ref: back 1 s\n"); fflush(stdout);
            }
            prevb = b;
            static long n;
            if (n++ % 60 == 0) {                         /* a rewind point every second */
                if (!s_rew[s_rew_head]) s_rew[s_rew_head] = malloc(STATE_SIZE);
                state_save(s_rew[s_rew_head]);
                s_rew_play[s_rew_head] = s_play_n;
                s_rew_head = (s_rew_head + 1) % REW_N;
                if (s_rew_count < REW_N) s_rew_count++;
            }
        }
        recomp_input_update();
        if (s_state) {
            if (s_play_n == s_play_cap) s_play = realloc(s_play, (size_t)(s_play_cap = s_play_cap ? s_play_cap * 2 : 4096) * sizeof *s_play);
            s_play[s_play_n++] = recomp_input_read_pad(0);
        }
        if (system_hw == SYSTEM_MCD) system_frame_scd(0); else system_frame_gen(0);
        {   /* PS_PC_LOG=FILE: the main 68000's PC and SR after each frame (where a hang sits) */
            static FILE *pf; static int pinit; static unsigned s_frame_n;
            if (!pinit) { pinit = 1; const char *e = getenv("PS_PC_LOG"); if (e && *e) pf = fopen(e, "w"); }
            {   /* PS_WRAM_AT=FRAME:FILE: the Mega CD's 2M word RAM (256 KB, as the main CPU sees it) at that frame */
                static long wat = -2; static const char *wf;
                if (wat == -2) { const char *e = getenv("PS_WRAM_AT"); wat = -1; if (e && strchr(e, ':')) { wat = atol(e); wf = strchr(e, ':') + 1; } }
                if (system_hw == SYSTEM_MCD && (long)s_frame_n == wat) {
                    FILE *f = fopen(wf, "wb");
                    if (f) { for (int i = 0; i < 0x40000; i += 2) { fputc(scd.word_ram_2M[i + 1], f); fputc(scd.word_ram_2M[i], f); } fclose(f); }
                }
            }
            {   /* PS_VRAM_AT=FRAME:FILE: video RAM (64 KB, VDP byte order) at that frame */
                static long vat = -2; static const char *vfn;
                if (vat == -2) { const char *e = getenv("PS_VRAM_AT"); vat = -1; if (e && strchr(e, ':')) { vat = atol(e); vfn = strchr(e, ':') + 1; } }
                if ((long)s_frame_n == vat) { FILE *f = fopen(vfn, "wb"); if (f) { for (int i = 0; i < 0x10000; i++) fputc(vram[i ^ 1], f); fclose(f); } }
            }
            {   /* PS_PRGRAM_AT=FRAME:FILE: the Mega CD's program RAM (512 KB, byte order of the 68000s) at that frame */
                static long pat = -2; static const char *pfn;
                if (pat == -2) { const char *e = getenv("PS_PRGRAM_AT"); pat = -1; if (e && strchr(e, ':')) { pat = atol(e); pfn = strchr(e, ':') + 1; } }
                if (system_hw == SYSTEM_MCD && (long)s_frame_n == pat) {
                    FILE *f = fopen(pfn, "wb");
                    if (f) { for (int i = 0; i < 0x80000; i += 2) { fputc(scd.prg_ram[i + 1], f); fputc(scd.prg_ram[i], f); } fclose(f); }
                }
            }
            if (pf) fprintf(pf, "%u %06X %04X %08X sub %06X %X %02X m%X r%04X c%d e%d z%X\n", s_frame_n, m68k_get_reg(M68K_REG_PC) & 0xFFFFFF,
                            m68k_get_reg(M68K_REG_SR), m68k_get_reg(M68K_REG_SP),
                            system_hw == SYSTEM_MCD ? s68k_get_reg(M68K_REG_PC) & 0xFFFFFF : 0,
                            system_hw == SYSTEM_MCD ? s68k.stopped : 0, system_hw == SYSTEM_MCD ? scd.regs[0x00].byte.l : 0, (unsigned)m68k.stopped, system_hw == SYSTEM_MCD ? scd.regs[0x02 >> 1].w : 0, (int)m68k.cycles, (int)m68k.cycle_end, (unsigned)zstate);
            s_frame_n++; s_cur_frame = s_frame_n;
        }
        {   /* PS_WAV_OUT=FILE: the sound (44.1 kHz stereo, 16-bit) for recordings */
            int ns = audio_update(audio);
            if (ns > 0) platform_queue_audio(audio, ns);          /* the speakers (nothing when headless) */
            static FILE *wf; static int init; static long bytes;
            if (!init) { init = 1; const char *w = getenv("PS_WAV_OUT"); if (w && *w && (wf = fopen(w, "wb"))) fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\2\0\x44\xAC\0\0\x10\xB1\2\0\4\0\x10\0data\0\0\0\0", 1, 44, wf); }
            if (wf && ns > 0) {
                fwrite(audio, 4, (size_t)ns, wf); bytes += ns * 4;
                long pos = ftell(wf); uint32_t r = (uint32_t)(bytes + 36), d = (uint32_t)bytes;
                fseek(wf, 4, SEEK_SET); fwrite(&r, 4, 1, wf); fseek(wf, 40, SEEK_SET); fwrite(&d, 4, 1, wf); fseek(wf, pos, SEEK_SET);
                fflush(wf);
            }
        }

        memset(present, 0, sizeof(present));
        int w = bitmap.viewport.w < GEN_RENDER_WIDTH ? bitmap.viewport.w : GEN_RENDER_WIDTH;
        int h = bitmap.viewport.h < GEN_RENDER_HEIGHT ? bitmap.viewport.h : GEN_RENDER_HEIGHT;
        const uint8_t *src = bitmap.data + bitmap.viewport.y * bitmap.pitch + bitmap.viewport.x * 4;
        for (int y = 0; y < h; y++)
            memcpy(present + y * GEN_RENDER_WIDTH * 4, src + y * bitmap.pitch, (size_t)w * 4);
        { extern long ps_frames; ps_frames++; }   /* frames since power-on: the frame column of PS_WATCH and PS_CHECKPOINTS */
#ifdef M68K_OVERCLOCK_SHIFT
        {   /* PS_M68K_SPEED=PCT (diagnostic builds with -DM68K_OVERCLOCK_SHIFT=20 only): the main 68000 at PCT% of its
             * speed (101: a little faster) - does a disc's divergence come from its CPU getting less done a frame? */
            static int init; if (!init) { init = 1; const char *e = getenv("PS_M68K_SPEED");
                if (e) m68k.cycle_ratio = (int)(((long long)1 << M68K_OVERCLOCK_SHIFT) * 100 / atof(e)); }
        }
#endif
        {   /* PS_POKE=ADDR=VAL@FRAME[,...]: one work-RAM byte written at that frame (as the tracer's: put a
             * player where a bug is, on the cartridge and on the disc alike) */
            extern long ps_frames; static int pn = -1; static unsigned pa[64], pv[64]; static long pf[64];
            if (pn < 0) { pn = 0;
                for (const char *q = getenv("PS_POKE"); q && *q && pn < 64; ) {
                    if (sscanf(q, "%x=%x@%ld", &pa[pn], &pv[pn], &pf[pn]) == 3) pn++;
                    q = strchr(q, ','); if (q) q++; } }
            for (int i = 0; i < pn; i++) if (pf[i] == ps_frames) work_ram[(pa[i] & 0xFFFF) ^ 1] = (unsigned char)pv[i];
        }
        {   /* PS_FRAMES_DIR=DIR [PS_FRAMES_EVERY=N]: PNGs of the frames, for headless checks */
            static const char *fd; static long every, fn; static int init;
            if (!init) { init = 1; fd = getenv("PS_FRAMES_DIR"); every = getenv("PS_FRAMES_EVERY") ? atol(getenv("PS_FRAMES_EVERY")) : 60; if (every < 1) every = 1; }
            if (fd && *fd && fn % every == 0) { char png[1024]; snprintf(png, sizeof png, "%s/f%06ld.png", fd, fn); ps_png_write(png, present, GEN_RENDER_WIDTH, h); }
            fn++;
        }
        {   /* PS_RAMDUMP_AT=FRAME:FILE: work RAM (64 KB, as the 68000 sees it), CRAM (128 bytes, host
             * order) and the 68000's D0-D7, A0-A7, PC (4 bytes each, host order) at that frame, to compare a disc build with its cartridge */
            static long at = -2, n; static const char *file;
            if (at == -2) { const char *e = getenv("PS_RAMDUMP_AT"); at = -1;
                            if (e && strchr(e, ':')) { at = atol(e); file = strchr(e, ':') + 1; } }
            if (n++ == at) {
                FILE *f = fopen(file, "wb");
                if (f) { uint8_t r[0x10000];
                         for (int i = 0; i < 0x10000; i += 2) { r[i] = work_ram[i + 1]; r[i + 1] = work_ram[i]; }  /* GPGX keeps words byte-swapped */
                         fwrite(r, 1, sizeof r, f); fwrite(cram, 1, sizeof cram, f);
                         for (int k = M68K_REG_D0; k <= M68K_REG_SR; k++) { uint32_t v = m68k_get_reg((m68k_register_t)k); fwrite(&v, 4, 1, f); }   /* D0-D7, A0-A7, PC, SR */
                         if (getenv("PS_RAMDUMP_VDP")) { fwrite(reg, 1, 0x20, f); fwrite(&vint_pending, 1, 1, f); fwrite(&status, 2, 1, f); }   /* PS_RAMDUMP_VDP=1: VDP registers, VInt pending, status */
#ifdef HOOK_CPU
                         for (int k = 0; k < 512; k++) fwrite(&s_pcring[(s_pcpos + k) & 511], 4, 1, f);
#endif
                         fclose(f); }
            }
        }
        {   /* PS_ZRAM_AT=FRAME:FILE: the Z80's 8 KB RAM at that frame (the sound driver as it runs: patched banks, its code) */
            static long zat = -2, zn; static const char *zf;
            if (zat == -2) { const char *e = getenv("PS_ZRAM_AT"); zat = -1; if (e && strchr(e, ':')) { zat = atol(e); zf = strchr(e, ':') + 1; } }
            if (zn++ == zat) { FILE *f = fopen(zf, "wb"); if (f) { fwrite(zram, 1, 0x2000, f); fclose(f); } }
        }
        if (s_census) census_frame();
#ifdef REF_EMBEDDED
        ps_menu_frame_pokes();                         /* (back to it, within a second of a change) */
#endif
        platform_present_frame(present);
        platform_frame_sync();
    }
#ifdef HOOK_CPU
    if (s_spmin_on) printf("ref: lowest stack pointer %06X\n", s_spmin);
#endif
    write_play();
    if (!platform_is_headless()) ps_megacd_brm(false, true);
    genrecomp_shutdown();
    return 0;
}
