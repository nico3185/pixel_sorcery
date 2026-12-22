/* ps_poll.c — controller-poll events: input record/replay and RAM checkpoints.
 *
 * A "poll" is a TH 0->1 write to port A, which the game does once per input read.
 * Keying inputs and checkpoints by poll index (not video frame) keeps the recompiled
 * build and the original on the oracle aligned even when their lag frames differ.
 * Linked into both the recompiled game and the GPGX tracer (same hook in io_ctrl.c).
 *
 *   PS_POLL_RECORD=file   write "P1 P2" (hex) per poll
 *   PS_POLL_REPLAY=file   feed recorded pads per poll (keyboard ignored)
 *   PS_CHECKPOINTS=file   per poll: index + 256 hashes of 256-byte blocks of 68K RAM
 *   PS_CHECKPOINT_DUMP=N:dir   full 68K RAM (and Z80 RAM) at poll N into dir/ram_N.bin
 *   PS_RESUME=file:N      replay the first N polls of a recorded session at full speed, then
 *                         hand control to the player (resume a run; PS_POLL_RECORD keeps the
 *                         whole session, replayed part included, so it still replays exactly;
 *                         PS_RESUME_PAUSE=1: the pause menu opens there, the game waits for the player)
 *   PS_POLL_STOP=N        exit after poll N (replay to a divergence and stop)
 *   PS_STATE_DUMP=dir:N   (PS_STATE_MCD=1: + Mega CD PRG-RAM 512K | 2M Word RAM 256K) every N polls: dir/state_<poll>.bin = 68K RAM 64K | Z80 RAM 8K | VRAM 64K |
 *                         CRAM 128 | VSRAM 128 | VDP regs 32 (GPGX native byte order)
 *   PS_AUDIO_LOG=file     every YM2612/PSG write: "poll line chip addr data"
 *   PS_CHECKPOINT_MASK=a-b,c-d   68K RAM offsets (hex, end exclusive) zeroed before hashing:
 *                         known-benign differences such as stack scratch
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps_hw.h"
#include "ps_portable.h"
#ifdef PS_NATIVE
#include "genrecomp/ps_vdp.h"
#endif

static FILE *s_rec, *s_ck, *s_watch;
/* PS_WATCH=FILE:ADDR[+LEN],...: those main RAM bytes (68000 addresses $FF0000+ADDR, hex) at every controller
 * poll, one line "poll frame hex hex ..." - zone, act, positions read numerically by the checks */
static int s_nwatch, s_watch_a[32], s_watch_n[32], s_watch_pic;
static uint16_t (*s_play)[2];
static uint16_t s_cur[2];          /* replay: pad value held until the next poll */
static long s_play_n, s_poll, s_dump_at = -1, s_stop = -1;
static char s_dump_dir[512];
static unsigned s_th = 0x40;
static int s_mask[32][2], s_nmask;
static char s_state_dir[512]; static long s_state_every;
static FILE *s_alog;
static int s_live_after;           /* PS_RESUME: live input once the replay is used up */
int g_ps_boot_hidden;   /* booting unseen (a disc's BIOS menu): nothing shown or heard, no pacing */
int movie_fast(void);
int ps_poll_fast_forward(void) { return (s_play && s_live_after) || g_ps_boot_hidden || movie_fast(); }
#ifndef PS_NATIVE
static void (*s_fm_w)(unsigned int, unsigned int, unsigned int);
static void alog_fm(unsigned int c, unsigned int a, unsigned int v)
{ fprintf(s_alog, "%ld %d FM %u %02X\n", s_poll, v_counter, a, v & 0xFF); s_fm_w(c, a, v); }
static int alog_psg(unsigned int c, unsigned int v)
{ (void)c; fprintf(s_alog, "%ld %d PSG 0 %02X\n", s_poll, v_counter, v & 0xFF); return 0; }
#endif
static uint8_t s_tmp[0x10000];            /* port A TH as last driven (power-on: pulled high) */

long ps_poll_index(void) { return s_poll; }
long ps_frames;                          /* frames (VBlanks) since power-on, both sides */

static uint32_t fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

/* PS_TELEPORT=PLX,PLY,CAMX,CAMY,MAXX,MAXY,KIND,EVERY,SEED[,FROM[,XR,YR[,LIM]]] (hex addresses; KIND c or l): from poll FROM (a
 * level start's end: a start that passes through a level on its way - SH3's - is not disturbed), once in a level
 * (game mode $0C at $F600) for 120 frames, every EVERY frames the player (words at PLX, PLY) and the camera (CAMX, CAMY) are put at
 * a random spot of the act - code that only places far along it run (objects, events, water, bosses), for coverage
 * (engine/tools/teleport_cover.py). Checked at each poll, counted in the level's own frames: the cartridge, the native
 * port and a Mega CD disc (lag frames of its own) teleport alike on the same game frame. The act's extent: KIND c, the camera limits (words at
 * MAXX, MAXY; SH1, 2); KIND l, the layout header's size in 128-px blocks (words at MAXX, MAXY; SH3's engine) */
static void teleport(long n)
{
    static int tp = -1; static unsigned px, py, cx_, cy_, mx, my, ev, seed, rxa, rya, lim; static char k; static long tin = -1, from;
    if (tp < 0) { tp = 0; const char *e = getenv("PS_TELEPORT");
        if (e && sscanf(e, "%x,%x,%x,%x,%x,%x,%c,%u,%u,%ld,%x,%x,%x", &px, &py, &cx_, &cy_, &mx, &my, &k, &ev, &seed, &from, &rxa, &rya, &lim) >= 9 && ev) tp = 1; }
    if (!tp || n < from) return;
#define TPW(a) ((unsigned)READ_BYTE(work_ram, (a) & 0xFFFF) << 8 | READ_BYTE(work_ram, ((a) + 1) & 0xFFFF))
#define TPS(a, v) do { WRITE_BYTE(work_ram, (a) & 0xFFFF, ((v) >> 8) & 0xFF); WRITE_BYTE(work_ram, ((a) + 1) & 0xFFFF, (v) & 0xFF); } while (0)
    /* counted in game frames - the level frame counter ($FFFE04 in every Sonic), not polls: a lag frame still reads
     * the pad in SH1's VBlank, and a disc has lag frames of its own - by polls its teleports landed a frame off */
    /* the game's own RAM (Sonic's by default) - PS_TELE_MODE=ADDR=VV (byte) or ADDR=VVVV (word): "in a level";
     * PS_TELE_CLOCK=ADDR: a word counting game frames; PS_TELE_LIVES=ADDR=VV: lives refilled (none: left alone) -
     * the Disney games (teleport_cover.py TELE) */
    static int gi = 0, mw; static unsigned ma = 0xF600, mv = 0x0C, mm = 0x7F, ca = 0xFE04, la = 0xFE12, lv = 9, lon = 1;
    if (!gi) { gi = 1; const char *e; char vs[16];
        if ((e = getenv("PS_TELE_MODE")) && sscanf(e, "%x=%15s", &ma, vs) == 2) { mw = strlen(vs) > 2; mv = (unsigned)strtoul(vs, 0, 16); mm = mw ? 0xFFFF : 0xFF; }
        if ((e = getenv("PS_TELE_CLOCK"))) ca = (unsigned)strtoul(e, 0, 16);
        if ((e = getenv("PS_TELE_LIVES"))) { if (sscanf(e, "%x=%x", &la, &lv) != 2) lon = 0; } }
    if (((mw ? TPW(ma) : READ_BYTE(work_ram, ma & 0xFFFF)) & mm) != mv) { tin = -1; return; }
    static unsigned lastfc = 0x10000; unsigned fc = TPW(ca);
    if (fc == lastfc) return;
    /* the counter going back: the act restarted (a death, a reload) - counted from there again, its first 120 frames
     * left alone. Counted on (fc - tin wrapping to 65520...), a teleport landed mid-reload: the game faulted */
    if (lastfc != 0x10000 && ((fc - lastfc) & 0xFFFF) > 0x8000) tin = -1;
    lastfc = fc;
    if (tin < 0) tin = fc;
    unsigned el = (fc - (unsigned)tin) & 0xFFFF;
    if (el < 120 || el % ev) return;
    unsigned cmx, cmy;
    if (k == 'l') { unsigned w = TPW(mx) * 128, h = TPW(my) * 128; cmx = w > 320 ? w - 320 : 0; cmy = h > 224 ? h - 224 : 0; }
    else { cmx = TPW(mx); cmy = TPW(my); }
    if (cmx > 0x7000) cmx = 0x7000;
    if (cmy > 0x1000) cmy = 0x1000;
    /* LIM: the game's own camera limits at that moment (words min X, max X, min Y, max Y: SH3's Camera_min_X_pos
     * $EE14...): the hop stays where the camera may go. Past them, Angel Island 1's background deformation (its
     * line table indexed by the background camera) ran over RAM up to the VBlank routine byte: the game faulted */
    unsigned x0 = 0, y0 = 0;
    if (lim) {
        unsigned a = TPW(lim), b = TPW(lim + 2), c = TPW(lim + 4), d = TPW(lim + 6);
        if (a <= cmx) x0 = a;
        if (b < cmx && b >= x0) cmx = b;
        if (c <= cmy && !(c & 0x8000)) y0 = c;
        if (d < cmy && d >= y0) cmy = d;
    }
    seed = seed * 1103515245u + 12345u; unsigned x = x0 + (seed >> 8) % (cmx - x0 + 1);
    seed = seed * 1103515245u + 12345u; unsigned y = y0 + (seed >> 8) % (cmy - y0 + 1);
    TPS(cx_, x); TPS(cy_, y); TPS(px, x + 0xA0); TPS(py, y + 0x60);
    /* XR,YR: the level drawer's own copy of the camera, rounded to its 16-px blocks (SH3's Camera_X/Y_pos_rounded),
     * moved along: left behind, the drawer took the hop for thousands of pixels of scrolling to draw column by column,
     * ran past its buffers and the game faulted */
    if (rxa) { TPS(rxa, x & ~0xFu); TPS(rya, y & ~0xFu); }
    if (getenv("PS_TELE_DEBUG")) fprintf(stderr, "teleport: poll %ld frame %u camera %X,%X (limits %X,%X)\n", n, el, x, y, cmx, cmy);
    if (lon) WRITE_BYTE(work_ram, la & 0xFFFF, lv);   /* lives ($FFFE12 in every Sonic): no game over back to the title mid-run */
    {   /* PS_TELE_SET=ADDR=VV[VV][,...]: a state set at each teleport too (teleport_cover.py's plans: 50 rings and 7
         * emeralds for Super Sonic, a shield bit...); 2 hex digits write a byte, 4 a word */
        static int ns = -1; static unsigned sa[16], sv[16], sw[16];
        if (ns < 0) { ns = 0; const char *e = getenv("PS_TELE_SET");
            for (const char *q = e; q && *q && ns < 16; ) {
                unsigned a, v; int p0 = 0, p1 = 0;
                if (sscanf(q, "%x=%n%x%n", &a, &p0, &v, &p1) == 2) { sa[ns] = a; sv[ns] = v; sw[ns] = (p1 - p0) > 2; ns++; }
                q = strchr(q, ','); if (q) q++; } }
        for (int i = 0; i < ns; i++) { if (sw[i]) TPS(sa[i], sv[i]); else WRITE_BYTE(work_ram, sa[i] & 0xFFFF, sv[i] & 0xFF); }
    }
#undef TPW
#undef TPS
}

static void on_poll(void)
{
    long n = s_poll++;
    teleport(n);
#ifndef PS_NATIVE
    if (s_alog && !s_fm_w && fm_write) { s_fm_w = fm_write; fm_write = alog_fm; psg_write_hook = alog_psg; }
#endif
    if (s_state_every > 0 && n % s_state_every == 0) {
        char path[600];
        snprintf(path, sizeof path, "%s/state_%07ld.bin", s_state_dir, n);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(work_ram, 1, 0x10000, f); fwrite(zram, 1, 0x2000, f);
#ifdef PS_NATIVE
            fwrite(g_ps_vdp.vram, 1, 0x10000, f); fwrite(g_ps_vdp.cram, 1, 0x80, f);
            fwrite(g_ps_vdp.vsram, 1, 0x50, f); { static const uint8_t z[0x30]; fwrite(z, 1, 0x30, f); }
            fwrite(g_ps_vdp.reg, 1, 0x20, f); fclose(f);
#else
            fwrite(vram, 1, 0x10000, f);
            fwrite(cram, 1, 0x80, f); fwrite(vsram, 1, 0x80, f); fwrite(reg, 1, 0x20, f);
            { extern int ps_mcd_mem(const uint8_t **, const uint8_t **); const uint8_t *prg, *wram;
              if (getenv("PS_STATE_MCD") && ps_mcd_mem(&prg, &wram)) { fwrite(prg, 1, 0x80000, f); fwrite(wram, 1, 0x40000, f); } }
            fclose(f);
#endif
        }
    }
#ifndef PS_NATIVE
    {   /* PS_CDD_TRACK=file: "poll status track lba" whenever the CD drive's state changes (Mega CD) */
        static FILE *cl; static int init, ls = -1, lt = -1;
        if (!init) { init = 1; const char *p = getenv("PS_CDD_TRACK"); if (p && *p) cl = fopen(p, "w"); }
        int st, tr, lba; extern int ps_cdd_state(int *, int *, int *);
        if (cl && ps_cdd_state(&st, &tr, &lba) && (st != ls || tr != lt)) { fprintf(cl, "%ld %d %d %d\n", n, st, tr, lba); fflush(cl); ls = st; lt = tr; }
    }
#endif
    if (s_play && s_live_after && n >= s_play_n) {
        free(s_play); s_play = NULL;
        fprintf(stderr, "ps_poll: resumed at poll %ld, live input\n", n);
        if (getenv("PS_RESUME_PAUSE")) { extern void ps_menu_request(void); ps_menu_request(); }   /* paused there, waiting for the player */
    }
    if (s_play) {
        if (n < s_play_n) { s_cur[0] = s_play[n][0]; s_cur[1] = s_play[n][1]; }
        else { s_cur[0] = s_cur[1] = 0; }
        input.pad[0] = s_cur[0]; input.pad[PS_PAD_INDEX(1)] = s_cur[1];
    }
    {   /* PS_STATE_AT_READ=N:FILE: work RAM (64 KB, 68000 order), video RAM (64 KB, 68000 order) and the palette
         * (64 words of 9-bit BBBGGGRRR, little-endian as GPGX keeps them) at pad read N - the one point where a disc
         * build and its cartridge have run the same game logic, whatever their timing (render_compare.py: a palette
         * written mid-frame lands a few cycles apart). The same file on the native port and on GPGX */
        static long sr = -2; static const char *sf;
        if (sr == -2) { const char *e = getenv("PS_STATE_AT_READ"); sr = -1; if (e && strchr(e, ':')) { sr = atol(e); sf = strchr(e, ':') + 1; } }
        if (n == sr) { FILE *f = fopen(sf, "wb");
            if (f) { for (int i = 0; i < 0x10000; i++) fputc(READ_BYTE(work_ram, i), f);
#ifdef PS_NATIVE
                     fwrite(g_ps_vdp.vram, 1, 0x10000, f);
                     for (int i = 0; i < 64; i++) { fputc(g_ps_vdp.cram[i] & 0xFF, f); fputc(g_ps_vdp.cram[i] >> 8, f); }
#else
                     for (int i = 0; i < 0x10000; i++) fputc(READ_BYTE(vram, i), f);
                     fwrite(cram, 1, 0x80, f);
#endif
                     fclose(f); } }
    }
    if (s_rec) {
        fprintf(s_rec, "%04X %04X\n", input.pad[0], input.pad[PS_PAD_INDEX(1)]);
        if (n % 60 == 0) fflush(s_rec);             /* crash reports keep the last second of input */
    }
    if (s_watch) {
        fprintf(s_watch, "%ld %ld", n, ps_frames);
        for (int w = 0; w < s_nwatch; w++) {
            fputc(' ', s_watch);
            for (int i = 0; i < s_watch_n[w]; i++) fprintf(s_watch, "%02X", READ_BYTE(work_ram, (s_watch_a[w] + i) & 0xFFFF));
        }
#ifndef PS_NATIVE
        if (s_watch_pic) {   /* PS_WATCH_PIC=1: the picture - " P<palette> V<video RAM> F<frame>" (FNV-1a). Video RAM
                              * also holds what is never drawn (a disc's boot leaves bytes there): the frame decides.
                              * 2: + the raw palette; 3: + video RAM in 1 KB blocks; PS_WATCH_VRAM=ADDR+LEN: raw bytes */
            uint32_t hp = 2166136261u, hv = 2166136261u, hf = 2166136261u;
            for (int i = 0; i < 0x80; i++) hp = (hp ^ cram[i]) * 16777619u;
            for (int i = 0; i < 0x10000; i++) hv = (hv ^ vram[i]) * 16777619u;
            for (int y = 0; y < bitmap.viewport.h; y++) {
                const uint32_t *row = (const uint32_t *)(bitmap.data + (y + bitmap.viewport.y) * bitmap.pitch) + bitmap.viewport.x;
                for (int x = 0; x < bitmap.viewport.w; x++) hf = (hf ^ (row[x] & 0xFFFFFF)) * 16777619u;
            }
            fprintf(s_watch, " P%08X V%08X F%08X", hp, hv, hf);
            if (s_watch_pic == 2) { fputs(" C", s_watch); for (int i = 0; i < 0x80; i++) fprintf(s_watch, "%02X", cram[i]); }
            if (s_watch_pic == 3) for (int k = 0; k < 64; k++) {   /* 3: + video RAM in 1 KB blocks, where it differs */
                uint32_t hb = 2166136261u; for (int i = k * 1024; i < k * 1024 + 1024; i++) hb = (hb ^ vram[i]) * 16777619u;
                fprintf(s_watch, " %08X", hb); }
            { static long va = -2, vn; if (va == -2) { const char *e = getenv("PS_WATCH_VRAM"); va = -1;   /* ADDR+LEN: raw */
                  if (e && *e) { char *q; va = strtol(e, &q, 16); vn = *q == '+' ? strtol(q + 1, NULL, 16) : 0x100; } }
              if (va >= 0) { fputs(" R", s_watch); for (long i = va; i < va + vn && i < 0x10000; i++) fprintf(s_watch, "%02X", vram[i]); } }
        }
#endif
        fputc('\n', s_watch);
    }
    if (s_ck) {
        memcpy(s_tmp, work_ram, sizeof s_tmp);
        for (int m = 0; m < s_nmask; m++) memset(s_tmp + s_mask[m][0], 0, s_mask[m][1] - s_mask[m][0]);
        fprintf(s_ck, "%ld f=%ld", n, ps_frames);
        for (int b = 0; b < 256; b++) fprintf(s_ck, " %08X", fnv(s_tmp + b * 0x100, 0x100));
        fputc('\n', s_ck);
    }
    if (n == s_dump_at) {
        char path[600];
        snprintf(path, sizeof path, "%s/ram_%ld.bin", s_dump_dir, n);
        FILE *f = fopen(path, "wb");
        if (f) { fwrite(work_ram, 1, 0x10000, f); fwrite(zram, 1, 0x2000, f); fclose(f); }
    }
    if (n == s_stop) {
        if (s_rec) fflush(s_rec);
        if (s_ck) fflush(s_ck);
        fprintf(stderr, "ps_poll: reached poll %ld, exiting\n", n);
        exit(0);
    }
}

static void pad_write_hook(int port, unsigned int data, unsigned int ctrl)
{
    if (s_play) { input.pad[0] = s_cur[0]; input.pad[PS_PAD_INDEX(1)] = s_cur[1]; }   /* frame-start input updates must not override the recording */
    if (port != 0) return;
    unsigned th = (ctrl & 0x40) ? (data & 0x40) : 0x40;
    /* The game may read the TH-low half (Start/A) before the TH 0->1 edge that counts as
     * the poll; live, that read saw the same frame's pad, i.e. the upcoming poll's value. */
    if (!th && s_th && s_play) {
        long n = s_poll < s_play_n ? s_poll : s_play_n - 1;
        if (n >= 0) { s_cur[0] = s_play[n][0]; s_cur[1] = s_play[n][1]; input.pad[0] = s_cur[0]; input.pad[PS_PAD_INDEX(1)] = s_cur[1]; }
    }
    if (th && !s_th) on_poll();
    s_th = th;
}

static void load_replay(const char *path)
{
    {   /* SESSION.poke beside SESSION.polls: the RAM start the session began with (the menu's level select) */
        char pf[600]; snprintf(pf, sizeof pf, "%s", path);
        char *d = strrchr(pf, '.'); if (d && !strcmp(d, ".polls")) strcpy(d, ".poke");
        FILE *k = d ? fopen(pf, "r") : NULL; char pk[200];
        if (k && fgets(pk, sizeof pk, k) && !getenv("GENRECOMP_POKE")) {
            pk[strcspn(pk, "\r\n")] = 0;
#ifdef _WIN32
            _putenv_s("GENRECOMP_POKE", pk);
#else
            setenv("GENRECOMP_POKE", pk, 1);
#endif
            fprintf(stderr, "ps_poll: with the RAM start %s (%s)\n", pk, pf);
        }
        if (k) fclose(k);
    }
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "ps_poll: cannot open %s\n", path); return; }
    long cap = 1 << 16;
    s_play = malloc(sizeof *s_play * cap);
    unsigned a, b;
    while (fscanf(f, "%x %x", &a, &b) == 2) {
        if (s_play_n == cap) { cap *= 2; s_play = realloc(s_play, sizeof *s_play * cap); }
        s_play[s_play_n][0] = (uint16_t)a; s_play[s_play_n][1] = (uint16_t)b; s_play_n++;
    }
    fclose(f);
    fprintf(stderr, "ps_poll: replaying %ld polls from %s\n", s_play_n, path);
}

void ps_poll_flush(void) { if (s_rec) fflush(s_rec); }
/* a restored snapshot (menu LOAD STATE): the recording is rewritten to the slot's inputs */
void ps_poll_record_close(void) { if (s_rec) { fclose(s_rec); s_rec = NULL; } }
void ps_poll_record_reopen(void) { const char *e = getenv("PS_POLL_RECORD"); if (e && *e) s_rec = fopen(e, "a"); }
static void flush_all(void) { if (s_rec) fclose(s_rec); if (s_ck) fclose(s_ck); if (s_watch) fclose(s_watch); if (s_alog) fclose(s_alog); }

PS_INITIALIZER(ps_poll_init)
{
    const char *e;
    if ((e = getenv("PS_POLL_REPLAY")) && *e) load_replay(e);
    if ((e = getenv("PS_RESUME")) && *e) {
        char path[512]; const char *c = strrchr(e, ':');
        snprintf(path, sizeof path, "%.*s", c ? (int)(c - e) : (int)strlen(e), e);
        load_replay(path);
        if (s_play && c && atol(c + 1) < s_play_n) s_play_n = atol(c + 1);
        s_live_after = 1;
    }
    if ((e = getenv("PS_POLL_RECORD")) && *e) s_rec = fopen(e, "w");
    if ((e = getenv("PS_CHECKPOINTS")) && *e) s_ck = fopen(e, "w");
    if ((e = getenv("PS_WATCH")) && *e) {
        const char *c = strrchr(e, ':');
        if (c && c[1] && !(c - e == 1 && c[1] == '\\')) {   /* FILE:list (a Windows drive letter is not the list) */
            char path[512]; snprintf(path, sizeof path, "%.*s", (int)(c - e), e);
            for (const char *p = c + 1; *p && s_nwatch < 32; ) {
                char *q; long a = strtol(p, &q, 16), len = (*q == '+') ? strtol(q + 1, &q, 10) : 1;
                s_watch_a[s_nwatch] = (int)(a & 0xFFFF); s_watch_n[s_nwatch] = len > 0 && len <= 64 ? (int)len : 1; s_nwatch++;
                p = (*q == ',') ? q + 1 : q; if (*q != ',') break;
            }
            s_watch = fopen(path, "w");
            s_watch_pic = getenv("PS_WATCH_PIC") ? atoi(getenv("PS_WATCH_PIC")) : 0;
        }
    }
    if ((e = getenv("PS_CHECKPOINT_DUMP")) && *e) {
        s_dump_at = atol(e);
        const char *c = strchr(e, ':');
        snprintf(s_dump_dir, sizeof s_dump_dir, "%s", c ? c + 1 : ".");
    }
    if ((e = getenv("PS_POLL_STOP")) && *e) s_stop = atol(e);
    if ((e = getenv("PS_STATE_DUMP")) && *e) {
        const char *c = strrchr(e, ':');                /* last ':' (Windows paths have C:) */
        if (c && (c[1] < '0' || c[1] > '9')) c = NULL;  /* "C:\dir" alone: no interval */
        snprintf(s_state_dir, sizeof s_state_dir, "%.*s", c ? (int)(c - e) : (int)strlen(e), e);
        s_state_every = c ? atol(c + 1) : 60;
    }
    if ((e = getenv("PS_AUDIO_LOG")) && *e) s_alog = fopen(e, "w");
    if ((e = getenv("PS_CHECKPOINT_MASK")) && *e) {
        for (const char *p = e; *p && s_nmask < 32; ) {
            char *q; long a = strtol(p, &q, 16), b = (*q == '-') ? strtol(q + 1, &q, 16) : a + 2;
            if (a >= 0 && b <= 0x10000 && a < b) { s_mask[s_nmask][0] = (int)a; s_mask[s_nmask][1] = (int)b; s_nmask++; }
            p = (*q == ',') ? q + 1 : q; if (!*q) break;
        }
    }
    if (s_play || s_rec || s_ck || s_watch || s_dump_at >= 0 || s_stop >= 0 || s_state_every || s_alog) {
        io_pad_write_hook = pad_write_hook;
        atexit(flush_all);
    }
}

/* ps_state.c: poll counter, TH line, the pad value held, frames since power-on */
void ps_state_blob(void *p, unsigned long n);
void ps_poll_state(void) {
#define B(v) ps_state_blob(&(v), sizeof (v))
    B(s_poll); B(s_th); B(s_cur); B(ps_frames);
#undef B
}
