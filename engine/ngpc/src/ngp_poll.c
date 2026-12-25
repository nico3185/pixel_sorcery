/* ngp_poll.c - per-frame poll events of the Neo Geo Pocket Color side (see ngpc/ngp_poll.h). */
#include "ngpc/ngp_poll.h"
#include "ps_png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *s_ram;
static uint8_t *s_play; static long s_play_n;
static FILE *s_rec, *s_ck, *s_watch;
static long s_poll, s_stop = -1, s_dump_every, s_png_every;
static char s_dump_dir[512], s_png_dir[512];
static int s_nwatch, s_watch_a[32], s_watch_n[32];
static int s_mask[32][2], s_nmask;
static uint8_t s_tmp[0x4000];

long ngp_poll_index(void) { return s_poll; }
static uint8_t (*s_live)(void);
static long s_resume_n = -1;                  /* PS_RESUME: polls replayed before the live pad */
void ngp_poll_set_live(uint8_t (*live)(void)) { s_live = live; }
int ngp_poll_fast_forward(void) { return s_resume_n >= 0 && s_poll < s_resume_n; }
void ngp_poll_set_index(long poll) { s_poll = poll; }
static char s_rec_path[1024];
void ngp_poll_record_flush(void) { if (s_rec) fflush(s_rec); }
void ngp_poll_record_close(void) { if (s_rec) fclose(s_rec); s_rec = NULL; }
void ngp_poll_record_reopen(void) { if (!s_rec && *s_rec_path) s_rec = fopen(s_rec_path, "a"); }

static uint32_t fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

#define RAMB(a) s_ram[((a) - 0x4000) & 0x3FFF]
static unsigned rw(unsigned a) { return RAMB(a) | RAMB(a + 1) << 8; }          /* little endian */
static void ww(unsigned a, unsigned v) { RAMB(a) = v & 0xFF; RAMB(a + 1) = (v >> 8) & 0xFF; }

/* PS_TELE_PATH=PLX,PLY,STEP,FROM;X,Y;X,Y...: from poll FROM the player (words at PLX, PLY) is carried through each point in turn, STEP pixels a poll
 * at most each way, then left to play: a boss at a level's end, with all that is loaded on the way there. PS_TELE_LOG: when */
static void path(long n)
{
    static int np = -1, at; static unsigned px, py; static int st, wx[96], wy[96]; static long from;
    if (np < 0) { np = 0; const char *e = getenv("PS_TELE_PATH");
        if (e && sscanf(e, "%x,%x,%d,%ld", &px, &py, &st, &from) == 4)
            while ((e = strchr(e, ';')) && np < 96 && sscanf(++e, "%d,%d", &wx[np], &wy[np]) == 2) np++; }
    if (at >= np || n < from) return;
    static int x, y; static long l = -2;
    if (l != n - 1) { x = (int16_t)rw(px); y = (int16_t)rw(py); }
    l = n;
    int dx = wx[at] - x, dy = wy[at] - y;
    x += dx > st ? st : dx < -st ? -st : dx; y += dy > st ? st : dy < -st ? -st : dy;
    ww(px, (unsigned)x); ww(py, (unsigned)y);
    if (x == wx[at] && y == wy[at]) { at++; if (getenv("PS_TELE_LOG")) fprintf(stderr, "path: point %d at poll %ld\n", at, n); }
}

/* PS_TELEPORT=PLX,PLY,CAMX,CAMY,MAXX,MAXY,EVERY,SEED[,FROM[,LEVELB]]: from poll FROM, every EVERY polls the player
 * (words at PLX, PLY) and the camera (CAMX, CAMY) go to a random spot of the act whose extent is the words at MAXX,
 * MAXY (the camera's limits) - code that only places far along a level run, for coverage (teleport_cover.py).
 * LEVELB: a RAM byte that must be nonzero (in a level) for a teleport. PS_TELE_SET=ADDR=VV[VV],... is written too. */
static void teleport(long n)
{
    static int tp = -1; static unsigned px, py, cx, cy, mx, my, ev, seed, lvb; static long from;
    if (tp < 0) { tp = 0; const char *e = getenv("PS_TELEPORT");
        if (e && sscanf(e, "%x,%x,%x,%x,%x,%x,%u,%u,%ld,%x", &px, &py, &cx, &cy, &mx, &my, &ev, &seed, &from, &lvb) >= 8 && ev)
            tp = 1; }
    if (!tp || n < from) return;
    /* PS_TELE_GLIDE=STEP (with PS_TELE_REL): the hop is travelled STEP pixels a poll instead of at once - a title
     * whose collision map follows the player block by block sees a fast walk, not a jump */
    static int glide = -1, gdx, gdy;
    if (glide < 0) { const char *e = getenv("PS_TELE_GLIDE"); glide = e ? atoi(e) : 0; }
    /* PS_TELE_CALM=N: no hop while the camera's last jump (over 32 pixels a poll: a level begins, again after a death) is less than
     * N polls ago - one that is due waits, one under way is dropped: the title's opening of a level is what a player sees */
    static int calm = -1, due; static unsigned lx, ly; static long cj;
    if (calm < 0) { const char *e = getenv("PS_TELE_CALM"); calm = e ? atoi(e) : 0; lx = rw(cx); ly = rw(cy); cj = n; }
    if (calm) {
        int ax = (int16_t)(rw(cx) - lx), ay = (int16_t)(rw(cy) - ly); lx = rw(cx); ly = rw(cy);
        if (ax > 32 || ax < -32 || ay > 32 || ay < -32) { cj = n; gdx = gdy = 0; }
    }
    if (glide > 0 && (gdx || gdy)) {
        int sx = gdx > glide ? glide : gdx < -glide ? -glide : gdx, sy = gdy > glide ? glide : gdy < -glide ? -glide : gdy;
        ww(px, rw(px) + sx); ww(py, rw(py) + sy); gdx -= sx; gdy -= sy;
    }
    if ((n - from) % ev && !due) return;
    if (calm && n - cj < calm) { due = 1; return; }
    due = 0;
    if (lvb && !RAMB(lvb)) return;
    /* MAXX/MAXY below $4000 (not RAM): the extent itself, in pixels (a title whose limits are not found yet) */
    unsigned cmx = mx < 0x4000 ? mx : rw(mx), cmy = my < 0x4000 ? my : rw(my);
    if (cmx > 0x4000) cmx = 0x4000;
    if (cmy > 0x1000) cmy = 0x1000;
    seed = seed * 1103515245u + 12345u; unsigned x = (seed >> 8) % (cmx + 1);
    seed = seed * 1103515245u + 12345u; unsigned y = (seed >> 8) % (cmy + 1);
    static int rel = -1; static int rdx0, rdx1, rdy0, rdy1;
    if (rel < 0) { const char *e = getenv("PS_TELE_REL");
        rel = e && sscanf(e, "%d,%d,%d,%d", &rdx0, &rdx1, &rdy0, &rdy1) == 4; }
    if (rel) {   /* PS_TELE_REL=DX0,DX1,DY0,DY1: a hop from where the player is (a title that streams its level map
                  * around the camera - a far jump lands where no map is loaded yet): player and camera move by
                  * dx in [DX0,DX1], dy in [DY0,DY1], kept inside the extent */
        int dx = rdx0 + (int)(x % (unsigned)(rdx1 - rdx0 + 1)), dy = rdy0 + (int)(y % (unsigned)(rdy1 - rdy0 + 1));
        int ncx = (int)rw(cx) + dx, ncy = (int)rw(cy) + dy;
        if (ncx < 0) ncx = 0; if (ncx > (int)cmx) ncx = (int)cmx;
        if (ncy < 0) ncy = 0; if (ncy > (int)cmy) ncy = (int)cmy;
        dx = ncx - (int)rw(cx); dy = ncy - (int)rw(cy);
        if (glide > 0) { gdx = dx; gdy = dy; goto set; }
        ww(px, rw(px) + dx); ww(py, rw(py) + dy); if (!(getenv("PS_TELE_NOCAM"))) { ww(cx, (unsigned)ncx); ww(cy, (unsigned)ncy); }
        x = (unsigned)ncx; y = (unsigned)ncy;
    } else {
        ww(cx, x); ww(cy, y); ww(px, x + 48); ww(py, y + 76);
    }
set:
    if (getenv("PS_TELE_LOG")) fprintf(stderr, "teleport poll %ld: camera %u,%u\n", n, x, y);
    static int ns = -1; static unsigned sa[16], sv[16], sw[16];
    if (ns < 0) { ns = 0; const char *e = getenv("PS_TELE_SET");
        for (const char *q = e; q && *q && ns < 16; ) {
            unsigned a, v; int p0 = 0, p1 = 0;
            if (sscanf(q, "%x=%n%x%n", &a, &p0, &v, &p1) == 2) { sa[ns] = a; sv[ns] = v; sw[ns] = (p1 - p0) > 2; ns++; }
            q = strchr(q, ','); if (q) q++; } }
    for (int i = 0; i < ns; i++) { if (sw[i]) ww(sa[i], sv[i]); else RAMB(sa[i]) = sv[i] & 0xFF; }
}

int ngp_poll(uint8_t *pad)
{
    long n = s_poll;
    if (s_ck) {
        memcpy(s_tmp, s_ram, sizeof s_tmp);
        for (int m = 0; m < s_nmask; m++)
            for (int a = s_mask[m][0]; a < s_mask[m][1]; a++) if (a >= 0x4000 && a < 0x8000) s_tmp[a - 0x4000] = 0;
        fprintf(s_ck, "%ld", n);
        for (int b = 0; b < 64; b++) fprintf(s_ck, " %08X", fnv(s_tmp + b * 256, 256));
        fputc('\n', s_ck);
    }
    if (s_watch) {
        fprintf(s_watch, "%ld", n);
        for (int w = 0; w < s_nwatch; w++) {
            fputc(' ', s_watch);
            for (int i = 0; i < s_watch_n[w]; i++) fprintf(s_watch, "%02X", RAMB(s_watch_a[w] + i));
        }
        fputc('\n', s_watch);
    }
    if (s_dump_every && n % s_dump_every == 0) {
        char p[600]; snprintf(p, sizeof p, "%s/ram_%06ld.bin", s_dump_dir, n);
        FILE *f = fopen(p, "wb"); if (f) { fwrite(s_ram, 1, 0x4000, f); fclose(f); }
    }
    if (s_stop >= 0 && n > s_stop) return 0;
    {   /* PS_POKE=POLL:ADDR=VV[,POLL:ADDR=VV...]: a RAM byte set at a poll (a level select: the level number written
         * before the level loads), on both sides alike */
        static int np = -1; static long pp[32]; static unsigned pa[32], pv[32];
        if (np < 0) { np = 0; const char *e = getenv("PS_POKE");
            for (const char *q = e; q && *q && np < 32; ) {
                if (sscanf(q, "%ld:%x=%x", &pp[np], &pa[np], &pv[np]) == 3) np++;
                q = strchr(q, ','); if (q) q++; } }
        for (int i = 0; i < np; i++) if (pp[i] == n) RAMB(pa[i]) = pv[i] & 0xFF;
    }
    teleport(n); path(n);
    uint8_t v = 0;
    if (s_play && (s_resume_n < 0 || n < s_resume_n)) v = n < s_play_n ? s_play[n] : 0;
    else if (s_live) v = s_live();
    if (s_rec) fprintf(s_rec, "%02X\n", v);
    *pad = v;
    s_poll++;
    return 1;
}

void ngp_poll_frame(const uint16_t *fb, int pitch)
{
    if (!s_png_every || s_poll % s_png_every) return;
    static uint8_t px[160 * 152 * 4];
    for (int y = 0; y < 152; y++) for (int x = 0; x < 160; x++) {
        uint16_t c = fb[y * pitch + x]; uint8_t *o = px + (y * 160 + x) * 4;
        o[0] = (c & 0x1F) << 3; o[1] = ((c >> 5) & 0x3F) << 2; o[2] = (c >> 11) << 3; o[3] = 0;   /* XRGB, LE */
    }
    char p[600]; snprintf(p, sizeof p, "%s/frame_%06ld.png", s_png_dir, s_poll);
    ps_png_write(p, px, 160, 152);
}

void ngp_poll_done(void)
{
    if (s_rec) fclose(s_rec);
    if (s_ck) fclose(s_ck);
    if (s_watch) fclose(s_watch);
    s_rec = s_ck = s_watch = NULL;
}

void ngp_poll_init(uint8_t *ram)
{
    const char *e;
    s_ram = ram;
    if ((e = getenv("PS_POLL_REPLAY")) && *e) {
        FILE *f = fopen(e, "r"); char line[256]; long cap = 0;
        if (!f) { fprintf(stderr, "ngp_poll: cannot open %s\n", e); exit(1); }
        while (fgets(line, sizeof line, f)) {
            unsigned v; if (sscanf(line, "%x", &v) != 1) continue;
            if (s_play_n == cap) { cap = cap ? cap * 2 : 4096; s_play = realloc(s_play, cap); }
            s_play[s_play_n++] = (uint8_t)v;
        }
        fclose(f);
        if (!s_play) s_play = malloc(1);
    }
    if ((e = getenv("PS_RESUME")) && *e) {     /* file:N - its first N polls, at full speed, then the live pad */
        char path[1024]; snprintf(path, sizeof path, "%s", e);
        char *c = strrchr(path, ':'); long n = c ? atol(c + 1) : -1; if (c) *c = 0;
        FILE *f = fopen(path, "r"); char line[256]; long cap = 0;
        while (f && fgets(line, sizeof line, f) && (n < 0 || s_play_n < n)) {
            unsigned v; if (sscanf(line, "%x", &v) != 1) continue;
            if (s_play_n == cap) { cap = cap ? cap * 2 : 4096; s_play = realloc(s_play, cap); }
            s_play[s_play_n++] = (uint8_t)v;
        }
        if (f) fclose(f);
        if (!s_play) s_play = malloc(1);
        s_resume_n = s_play_n;
    }
    if ((e = getenv("PS_POLL_RECORD")) && *e) { snprintf(s_rec_path, sizeof s_rec_path, "%s", e); s_rec = fopen(e, "w"); }
    if ((e = getenv("PS_CHECKPOINTS")) && *e) s_ck = fopen(e, "w");
    if ((e = getenv("PS_CHECKPOINT_MASK")) && *e)
        for (const char *q = e; q && *q && s_nmask < 32; ) {
            unsigned a, b; if (sscanf(q, "%x-%x", &a, &b) == 2) { s_mask[s_nmask][0] = a; s_mask[s_nmask][1] = b; s_nmask++; }
            q = strchr(q, ','); if (q) q++; }
    if ((e = getenv("PS_WATCH")) && *e) {
        const char *c = strrchr(e, ':');
        if (c) {
            char path[512]; snprintf(path, sizeof path, "%.*s", (int)(c - e), e);
            for (const char *q = c + 1; q && *q && s_nwatch < 32; ) {
                unsigned a, len = 1; int k = sscanf(q, "%x+%u", &a, &len);
                if (k >= 1) { s_watch_a[s_nwatch] = (int)a; s_watch_n[s_nwatch] = len > 0 && len <= 64 ? (int)len : 1; s_nwatch++; }
                q = strchr(q, ','); if (q) q++; }
            s_watch = fopen(path, "w");
        }
    }
    if ((e = getenv("PS_POLL_STOP")) && *e) s_stop = atol(e);
    if ((e = getenv("PS_RAM_DUMP")) && *e) {
        const char *c = strrchr(e, ':');
        if (c) { snprintf(s_dump_dir, sizeof s_dump_dir, "%.*s", (int)(c - e), e); s_dump_every = atol(c + 1); }
    }
    if ((e = getenv("PS_PNG")) && *e) {
        const char *c = strrchr(e, ':');
        if (c) { snprintf(s_png_dir, sizeof s_png_dir, "%.*s", (int)(c - e), e); s_png_every = atol(c + 1); }
    }
}
