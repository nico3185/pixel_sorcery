/* ngp_view.c - a larger view of the game for the NGPC: widescreen and zoomed out, as ps_wide.c does for the Mega
 * Drive. The original 160x152 screen is the chip's frame as k2ge.c drew it, line by line, layer by layer; around it
 * the view is extended to the menu's ASPECT RATIO and ZOOM (or NGP_VIEW=WxH), layer by layer too, so the front end
 * upscales and composites it as it does the screen (UPSCALE BY LAYERS).
 *
 * Margins, per scroll plane: the game's own level map where the plane follows the camera (the current characters
 * and palettes), else the cells seen on screen in this level (a world-space cache), else nothing - the screen is
 * never repeated (owner: "duplicated screen is not ideal"), except a background plane scrolled on its own (the
 * boss arena's parallax: made to tile at 256). Outside play (title, menus, between acts) the screen is pillarboxed.
 *
 * SHP: camera x $67BC, y $67BE (words; y points up); level $49A8 ($FF outside the acts). Level map (the
 * plane drawer $291BD1 / $291AE2): descriptor [$508E]: +0 width, +2 height in 32-px blocks; +26 plane 1's layout,
 * +10 plane 2's (a word per block, rows from the top); +14 the blocks (16 cell words, 4 rows of 4). Plane 1's cells
 * erased (rings taken, blocks broken) by the bitmap at $509A (a bit per 16x16, rows of [$667A] bytes). Layout row
 * = (screen top + height * 32 - 152) / 8; fitted on the owner's session: 420/420 cells (NGP_VIEW_FIT=frame).
 * Not yet: sprites in the margins (the game culls them and wraps them at 8 bits: hooks, as the Mega Drive's
 * widescreen enemies). Checks: NGP_VIEW_SHOT=dir:N (a PNG every N frames), NGP_VIEW_PROBE=file (camera / scroll). */
#include "ngpc/ngp_poll.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "ngpc/k2ge.h"
#include "ngpc/t9.h"
#include "ps_png.h"

static FILE *s_probe;
static int s_w = K2GE_W, s_h = K2GE_H, s_ex, s_ey;          /* view size, margins (left, top) */
static uint16_t *s_out, *s_bg, *s_lay[3];                   /* composite and layers: back plane, front plane,
                                                              * sprites - colour | depth << 12 (0: transparent) */
static uint32_t *s_rgb;
static const char *s_shot_dir; static long s_shot_every;
static int s_level = -1;
static bool s_shown;                                         /* this frame composed a larger view */

/* the cache: open addressing on (plane, world cell x, world cell y) */
#define CACHE_BITS 18
static uint64_t s_key[1 << CACHE_BITS]; static uint16_t s_val[1 << CACHE_BITS]; static long s_used;
static uint64_t ckey(int p, int cx, int cy) { return 1ull << 63 | (uint64_t)p << 48 | (uint64_t)(uint32_t)(cx & 0xFFFFFF) << 24 | (uint32_t)(cy & 0xFFFFFF); }
static uint32_t chash(uint64_t k) { k *= 0x9E3779B97F4A7C15ull; return (uint32_t)(k >> (64 - CACHE_BITS)); }
static void cache_put(int p, int cx, int cy, uint16_t e)
{
    uint64_t k = ckey(p, cx, cy); uint32_t h = chash(k);
    while (s_key[h] && s_key[h] != k) h = (h + 1) & ((1 << CACHE_BITS) - 1);
    if (!s_key[h]) { if (s_used > (1 << CACHE_BITS) * 3 / 4) return; s_key[h] = k; s_used++; }
    s_val[h] = e;
}
static bool cache_get(int p, int cx, int cy, uint16_t *e)
{
    uint64_t k = ckey(p, cx, cy); uint32_t h = chash(k);
    while (s_key[h]) { if (s_key[h] == k) { *e = s_val[h]; return true; } h = (h + 1) & ((1 << CACHE_BITS) - 1); }
    return false;
}
static void cache_clear(void) { memset(s_key, 0, sizeof s_key); s_used = 0; }

static int fdiv8(int v) { return v >= 0 ? v >> 3 : -((-v + 7) >> 3); }
/* the value nearest `near` whose low byte is `lo` */
static int snap(int near, uint8_t lo) { int v = (near & ~0xFF) | lo; if (v - near > 128) v -= 256; else if (near - v > 128) v += 256; return v; }
static uint16_t rd16(k2ge_read_fn rd, uint32_t a) { return (uint16_t)(rd(a) | rd(a + 1) << 8); }
#include "ngp_rooms.h"

static void alloc_bufs(void)
{
    size_t n = (size_t)s_w * s_h;
    free(s_out); free(s_bg); free(s_rgb); for (int i = 0; i < 3; i++) free(s_lay[i]);
    s_out = calloc(n, 2); s_bg = calloc(n, 2); s_rgb = calloc(n, 4);
    for (int i = 0; i < 3; i++) s_lay[i] = calloc(n, 2);
}
static void init(void)
{
    static int done; if (done) return; done = 1;
    const char *p = getenv("NGP_VIEW_PROBE"); if (p && *p) s_probe = fopen(p, "w");
    const char *v = getenv("NGP_VIEW");
    int w, h;
    if (v && sscanf(v, "%dx%d", &w, &h) == 2 && w >= K2GE_W && h >= K2GE_H && w <= 1024 && h <= 640) { s_w = w & ~1; s_h = h & ~1; }
    s_ex = (s_w - K2GE_W) / 2; s_ey = (s_h - K2GE_H) / 2;
    alloc_bufs();
    const char *sh = getenv("NGP_VIEW_SHOT");
    static char dir[512];
    if (sh && *sh) { const char *c = strrchr(sh, ':'); s_shot_every = c ? atol(c + 1) : 600; snprintf(dir, sizeof dir, "%.*s", c ? (int)(c - sh) : (int)strlen(sh), sh); s_shot_dir = dir; }
}

int ngp_view_w(void) { init(); return s_w; }
/* the game's own pause in a level (SHP: $4AA9 = $FF while its PAUSE banner shows): the settings menu
 * opens on B (owner: "like pause then B") */
/* playing a level (the attract demo too): the game's task list ($401A, a node: code pointer, +6 the next node) runs
 * the level scene $39E41A as its third task (the title: $3E37C0). The level byte $49A8 and the camera keep their
 * values on the title after a game - they made the title count as play (owner's capture: Sonic's face sprites moved
 * to the corner as the HUD) */
static uint32_t scene(void)
{
    uint16_t n = 0x401A;
    for (int i = 0; i < 2; i++) n = loadW(n + 6u);
    uint32_t s = loadL(n) & 0xFFFFFF;
    if (s == 0x3D68EB) {                                  /* the rooms' own: a time trial's level is played behind it */
        n = loadW(n + 6u);
        if (!(n & 1) && n >= 0x4000 && n < 0x6FF0 && (loadL(n) & 0xFF0000) == 0x390000) return loadL(n) & 0xFFFFFF;
    }
    return s;
}
static bool in_level(void) { return scene() == 0x39E41A; }
/* the level is still what the screen shows, though not played: a life lost, the act's end (scenes of their own, as genesis/k2direct.h's s_lvr),
 * while plane 2 (its scroll registers sx, sy) stays at the camera's place */
static bool level_shown(int camx, int camy, uint8_t sx, uint8_t sy)
{
    static const uint16_t t[] = { 0xE486, 0xE49E, 0xE4AB, 0xE4CA, 0xE4DF, 0xE534, 0xE6AA, 0xE6D3 };
    uint32_t s = scene(); int dx = (int8_t)(sx - (uint8_t)camx), dy = (int8_t)(sy + (uint8_t)camy);
    if (s == 0x39E41A) return true;
    if (s >> 16 != 0x39 || dx < -16 || dx > 16 || dy < -16 || dy > 16) return false;
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) if (t[i] == (uint16_t)s) return true;
    return false;
}
/* the game's pause: Option, when $49EA allows it, sets the pause menu's state $49EB ($FF: playing; $23BD7E). $4AA9,
 * used before, is $FF at many moments of play and in the demos (owner: "settings option appears randomly") */
bool ngp_view_paused(void) { return in_level() && loadB(0x49EB) != 0xFF; }
/* WIDESCREEN ENEMIES (DISPLAY; NGP_WIDE_OBJECTS=0 turns it off): the display list's range widened by the view's
 * margins (recomp.json hooks at $23C231 / $23C23D), so objects reach the whole margin instead of appearing 64 px out.
 * The list holds 30 objects: the wider range only while more than 10 slots are free (crowded screens keep theirs). */
static int s_obj_on = -1;
void ngp_view_set_objects(bool on) { s_obj_on = on; }
static bool obj_on(void)
{
    if (s_obj_on < 0) { const char *e = getenv("NGP_WIDE_OBJECTS"); s_obj_on = !(e && *e == '0'); }
    return s_obj_on && loadB(0x4CEF) > 10;
}
int ngp_view_obj_x(void) { init(); return obj_on() && s_ex > 64 ? s_ex - 64 + 16 : 0; }
int ngp_view_obj_y(void) { init(); return obj_on() && s_ey > 64 ? s_ey - 64 + 16 : 0; }
/* WIDESCREEN BOSSES (DISPLAY; NGP_WIDE_BOSSES=0 turns it off, =N: as with margins of N): a boss closes the camera's range ($507A-$507C) and the game then holds
 * Sonic 12 pixels inside the Pocket's screen ($39C47E) - walls nobody sees in a larger view. There the limits move out by this many
 * pixels, to 20 from the view's edges (recomp.json hooks at $39C496 / $39C49D). An arena: a range narrower than the screen that ends
 * before the level's own end (its width - 224: where an act's goal stops the camera, which stays as it is); not Sky Chase (8), whose limits are its own;
 * not Aero Base (9): Mecha Sonic never leaves the Pocket's screen, a player beside it would be safe for ever. The level's number in play: $67D2.
 * Once the camera is let go he keeps his place, and it catches him up by 6 pixels a step instead of 2 (hooks at $39CA17-$39CA25), until he is
 * within the Pocket's 12-148 (as the Mega Drive's: genesis/k2arena.h).
 * It changes the game: a recorded session X.polls writes how far out, and from which poll, in X.bosses; its replays take it from
 * there (none: 0, as every session before). The rest follows from the game's RAM. */
#define ARENA_IN 20
static int s_boss_on = -1;
void ngp_view_set_bosses(bool on) { s_boss_on = on; }
static bool arena(void)
{
    uint32_t d = loadL(0x508E) & 0xFFFFFF; int lo = loadW(0x507A), hi = loadW(0x507C);
    return d >= 0x200000 && loadB(0x67D2) < 14 && loadB(0x67D2) != 8 && loadB(0x67D2) != 9 && lo > 64 && hi >= lo && hi - lo < K2GE_W && hi < loadW(d) * 32 - 224;
}
/* a boss's machine, plane 1: the game empties the plane when he is off the Pocket's screen ($3A07AD, $3A55E4: recomp.json's hooks, once a step while
 * he lives) and, the last one's, the half that is out ($3A5541); in the margins all of him is drawn from his map: width, height, a word, the cells
 * by rows; turned: from right to left ($23EC91) */
static uint16_t s_mach; static long s_mach_at, s_now; static int s_mw, s_mh; static uint16_t s_mcell[32 * 32];
void ngp_view_machine(unsigned o) { s_mach = (uint16_t)o; s_mach_at = s_now; }
static bool mach_cells(void)
{
    bool last = loadB(0x67D2) == 12; uint8_t face = loadB(s_mach + 20u);
    uint32_t m = last ? 0x623A : loadL((loadL(s_mach + 42u) & 0xFFFFFF) + 4u) & 0xFFFFFF;
    if (last) face ^= loadB(s_mach + 41u);
    s_mw = loadB(m); s_mh = loadB(m + 1);
    if (!s_mw || !s_mh || s_mw > 32 || s_mh > 32) return false;
    for (int r = 0; r < s_mh; r++) for (int c = 0; c < s_mw; c++) {
        uint16_t e = loadW(m + 4u + (uint32_t)(r * s_mw + c) * 2u);
        s_mcell[r * 32 + (face & 0x80 ? s_mw - 1 - c : c)] = face & 0x80 ? e ^ 0x8000 : e;
    }
    return true;
}
static int boss_out(void)                                 /* how far out the limits may go */
{
    static struct { long at; int e; } *ev; static int nev = -1; static FILE *rec; static int last;
    init();
    if (nev < 0) {
        const char *r = getenv("PS_POLL_REPLAY"), *rs = getenv("PS_RESUME"), *w = getenv("PS_POLL_RECORD"); char p[1300]; size_t n;
        if (!r || !*r) r = rs;
        nev = 0;
        const char *z = r ? strstr(r, ".polls") : NULL;
        if (z) {
            snprintf(p, sizeof p, "%.*s.bosses", (int)(z - r), r);
            FILE *f = fopen(p, "r"); long at; int e;
            while (f && fscanf(f, "%ld %d", &at, &e) == 2) { ev = realloc(ev, (size_t)(nev + 1) * sizeof *ev); ev[nev].at = at; ev[nev++].e = e; }
            if (f) fclose(f);
        }
        n = w ? strlen(w) : 0;
        if (n > 6 && !strcmp(w + n - 6, ".polls")) { snprintf(p, sizeof p, "%.*s.bosses", (int)(n - 6), w); rec = fopen(p, "w"); }
    }
    const char *force = getenv("NGP_WIDE_BOSSES"), *rp = getenv("PS_POLL_REPLAY"); int e = 0; long now = ngp_poll_index();
    if (((rp && *rp) || ngp_poll_fast_forward()) && !(force && *force)) { for (int i = 0; i < nev && ev[i].at <= now; i++) e = ev[i].e; }
    else {
        int m = force && atoi(force) > 1 ? atoi(force) : s_ex;
        if (s_boss_on < 0) s_boss_on = 1;
        if (s_boss_on && !(force && *force == '0') && m > ARENA_IN) e = m - ARENA_IN;
    }
    if (rec && e != last) { fprintf(rec, "%ld %d\n", now, e); fflush(rec); }
    last = e;
    return e;
}
static int s_blo = 12, s_bhi = 148, s_bcam = 2;
int ngp_view_boss_lo(void)                                  /* (the first asked for in a step) */
{
    int e = boss_out(), lo = 12, hi = 148, x = (int16_t)(loadW(0x671A) - loadW(0x506C));
    s_bcam = 2;
    if (e && arena()) { lo -= e; hi += e; }
    else if (e) {                                           /* (16: more than he moves in a step) */
        if (s_blo < 12 && x < 12 && x >= s_blo - 16) { lo = x < 12 - e ? 12 - e : x; s_bcam = 6; }
        if (s_bhi > 148 && x > 148 && x <= s_bhi + 16) { hi = x > 148 + e ? 148 + e : x; s_bcam = 6; }
    }
    s_blo = lo; s_bhi = hi;
    return lo;
}
int ngp_view_boss_hi(void) { return s_bhi; }
int ngp_view_boss_cam(void) { return s_bcam; }
int ngp_view_h(void) { init(); return s_h; }
bool ngp_view_shown(void) { return s_shown; }
const uint16_t *ngp_view_pixels(void) { return s_out; }
const uint16_t *ngp_view_bg(void) { return s_bg; }
/* layer 0 / 1 / 2: back plane, front plane, sprites; colour | depth << 12 */
const uint16_t *ngp_view_layer(int i) { return s_lay[i]; }
/* the menu's ASPECT RATIO / ZOOM (NGP_VIEW, when set, wins) */
void ngp_view_set_size(int w, int h)
{
    init();
    if (getenv("NGP_VIEW") && *getenv("NGP_VIEW")) return;
    if (w < K2GE_W) w = K2GE_W;
    if (h < K2GE_H) h = K2GE_H;
    if (w > 1024) w = 1024;
    if (h > 640) h = 640;
    w &= ~1; h &= ~1;
    if (w == s_w && h == s_h) return;
    s_w = w; s_h = h; s_ex = (s_w - K2GE_W) / 2; s_ey = (s_h - K2GE_H) / 2;
    alloc_bufs();
}

/* the level map, read once a frame */
static struct { bool ok; int w, h, lh, stride, x0, x1, y0, y1; uint32_t lay[2], blk, desc; } M;   /* x0-x1, y0-y1: the real level (blocks; outside: an empty border) */
static void map_frame(void)
{
    uint32_t d = loadL(0x508E) & 0xFFFFFF;
    M.ok = d >= 0x200000 && !getenv("NGP_VIEW_NOMAP");
    if (!M.ok) return;
    M.w = loadW(d); M.h = loadW(d + 2); M.lh = M.h * 32 - K2GE_H; M.stride = loadW(0x667A);
    M.lay[0] = loadL(d + 10) & 0xFFFFFF; M.lay[1] = loadL(d + 26) & 0xFFFFFF; M.blk = loadL(d + 14) & 0xFFFFFF;
    if (d != M.desc) {                                    /* a new level: its border - columns / rows of the main layout with at
                                                           * most one block (NSI1's thin line); Cosmic Casino is tall and sparse */
        M.desc = d;
#define NZ(bx, by) (loadW(M.lay[0] + ((uint32_t)(by) * (uint32_t)M.w + (uint32_t)(bx)) * 2u) != 0)
        int cnt;
        for (M.x0 = 0; M.x0 < M.w - 1; M.x0++) { cnt = 0; for (int by = 0; by < M.h; by++) cnt += NZ(M.x0, by); if (cnt > 1) break; }
        for (M.x1 = M.w - 1; M.x1 > M.x0; M.x1--) { cnt = 0; for (int by = 0; by < M.h; by++) cnt += NZ(M.x1, by); if (cnt > 1) break; }
        for (M.y0 = 0; M.y0 < M.h - 1; M.y0++) { cnt = 0; for (int bx = 0; bx < M.w; bx++) cnt += NZ(bx, M.y0); if (cnt > 1) break; }
        for (M.y1 = M.h - 1; M.y1 > M.y0; M.y1--) { cnt = 0; for (int bx = 0; bx < M.w; bx++) cnt += NZ(bx, M.y1); if (cnt > 1) break; }
#undef NZ
        if (getenv("NGP_VIEW_PROBE")) fprintf(stderr, "view: level %06X %dx%d blocks, real x %d-%d y %d-%d\n", d, M.w, M.h, M.x0, M.x1, M.y0, M.y1);
    }
}
/* cell (cx, row from the layout's top) of layout q (1: plane 1, 0: plane 2) */
static bool level_cell(int q, int cx, int cr, uint16_t *e)
{
    if (!M.ok) return false;
    /* past the level's ends: its edge block repeated (the ground and sky go on; the cache would hold stale cells) */
    /* past the real level (its empty border included): its first / last two block columns, its first / last block
     * row, repeated - the ground, the water and the sky go on */
    int a = M.x0 * 4, b = M.x1 * 4 + 3, t = M.y0 * 4, u = M.y1 * 4 + 3;
    if (cx < a) cx = a + (((cx - a) % 8) + 8) % 8; else if (cx > b) cx = b - 7 + (((cx - b + 7) % 8) + 8) % 8;
    if (cr < t) cr = t + (((cr - t) % 4) + 4) % 4; else if (cr > u) cr = u - 3 + (((cr - u + 3) % 4) + 4) % 4;
    if (cx < 0 || cr < 0 || (cx >> 2) >= M.w || (cr >> 2) >= M.h) return false;
    uint16_t idx = loadW(M.lay[q] + ((uint32_t)(cr >> 2) * (uint32_t)M.w + (uint32_t)(cx >> 2)) * 2u);
    *e = loadW(M.blk + idx * 32u + (uint32_t)(((cr & 3) * 4 + (cx & 3)) * 2));
    if (q == 1 && (loadB(0x509Au + (uint32_t)(cr >> 1) * (uint32_t)M.stride + (uint32_t)(cx >> 4)) >> ((cx >> 1) & 7) & 1)) *e = 0;
    return true;
}
/* the period (8-64) of a plane row over the 64 px next to a side, 0 if none */
static int row_period(const k2ge_px *row, int side)
{
    for (int per = 8; per <= 64; per += 8) {
        bool ok = true, any = false;
        for (int j = 0; j < 64 && ok; j++) {
            int x = side ? K2GE_W - 1 - j : j, x2 = side ? x - per : x + per;
            const k2ge_px *a = &row[x], *b = &row[x2];
            if (a->depth != b->depth || (a->depth && a->c != b->c)) ok = false;
            any |= a->depth != 0;
        }
        if (ok && any) return per;
    }
    return 0;
}
static void fit_probe(k2ge_read_fn rd, const int *ox, const int *oy)
{
    fprintf(stderr, "fit: w %d h %d lay %06X %06X blk %06X\n", M.w, M.h, M.lay[0], M.lay[1], M.blk);
    for (int p = 1; p <= 2; p++) for (int q = 0; q < 2; q++) {
        int best = -1, bk = 0, tot = 0;
        for (int k = -8192; k <= 8192; k += 8) {
            int ok = 0; tot = 0;
            for (int cy = fdiv8(oy[p]); cy <= fdiv8(oy[p] + K2GE_H - 1); cy++)
                for (int cx = fdiv8(ox[p]); cx <= fdiv8(ox[p] + K2GE_W - 1); cx++) {
                    uint16_t live = rd16(rd, (p == 1 ? 0x9000u : 0x9800u) + ((((unsigned)cx & 31) + ((unsigned)cy & 31) * 32u) << 1)), e;
                    tot++;
                    if (level_cell(q, cx, cy + k / 8, &e) && e == live && live) ok++;
                }
            if (ok > best) { best = ok; bk = k; }
        }
        fprintf(stderr, "fit: plane %d layout %d: best y offset %d px (%d of %d cells)\n", p, q, bk, best, tot);
    }
}

/* The title's clouds (owner: "the welcome screen has a too blue screen", "add clouds"): Neo South Island's own
 * clouds, cut from the baked panorama (NGP_VIEW_BAKE) - light cyan to white shapes (blue >= $C0, green + blue >= $120) wholly surrounded
 * (16-64 x 5-32 px; outlines, their inside filled white; recoloured to the title's own cloud whites)
 * by the level's sky (its most common colour along the top), 8-64 x 5-32 px - and scattered in the title's empty
 * sky: in the margins and above the screen, whole, never cut by the screen's edges. */
typedef struct { int w, h; uint16_t px[64 * 32]; } cloud_t;            /* 12-bit colour | 0x8000, 0: none */
static cloud_t s_clouds[24]; static int s_nclouds = -1;
static char s_scene_path[1100];
void ngp_view_set_scene(const char *path) { snprintf(s_scene_path, sizeof s_scene_path, "%s", path); s_nclouds = -1; }
static void load_clouds(void)
{
    s_nclouds = 0;
    const char *p = getenv("NGP_TITLE_SCENE"); if (!p || !*p) p = s_scene_path;
    FILE *fi = *p ? fopen(p, "rb") : NULL; if (!fi) return;
    int32_t wh[2]; if (fread(wh, 4, 2, fi) != 2 || wh[0] <= 0 || wh[1] <= 0 || wh[0] > 4096 || wh[1] > 2048) { fclose(fi); return; }
    int w = wh[0], h = wh[1]; uint32_t *img = malloc((size_t)w * h * 4); uint8_t *seen = calloc((size_t)w * h, 1);
    int *q = malloc((size_t)w * h * sizeof *q);
    if (!img || !seen || !q || fread(img, 4, (size_t)w * h, fi) != (size_t)w * h) { fclose(fi); free(img); free(seen); free(q); return; }
    fclose(fi);
    /* the sky: the most common colour of the top 8 rows */
    uint32_t sky = 0; int best = 0;
    for (int i = 0; i < w * 8; i += 7) { int c = 0; for (int j = 0; j < w * 8; j += 3) c += img[j] == img[i]; if (c > best) { best = c; sky = img[i]; } }
    for (int y0 = 0; y0 < h && s_nclouds < 24; y0++)
        for (int x0 = 0; x0 < w && s_nclouds < 24; x0++) {
            int i0 = y0 * w + x0;
            if (seen[i0] || img[i0] == sky || !(img[i0] >> 24)) continue;
            int n = 0, hd = 0, bx0 = x0, bx1 = x0, by0 = y0, by1 = y0; bool pale = true, edge = false;
            q[n++] = i0; seen[i0] = 1;
            while (hd < n) {
                int i = q[hd++], x = i % w, y = i / w; uint32_t c = img[i];
                if (x < bx0) bx0 = x; if (x > bx1) bx1 = x; if (y < by0) by0 = y; if (y > by1) by1 = y;
                if ((c & 0xFF) < 0xC0 || ((c >> 8 & 0xFF) + (c & 0xFF)) < 0x120) pale = false;   /* light cyan to white */
                if (x == 0 || y == 0 || x == w - 1 || y == h - 1) edge = true;
                for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy; if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    int j = ny * w + nx; if (seen[j] || img[j] == sky || !(img[j] >> 24)) continue;
                    seen[j] = 1; q[n++] = j;
                }
            }
            int cw = bx1 - bx0 + 1, ch = by1 - by0 + 1;
            if (!pale || edge || cw < 16 || cw > 64 || cw > ch * 4 || ch < 7 || ch > 32) continue;
            cloud_t *cl = &s_clouds[s_nclouds];
            bool dup = false;                                  /* the same cloud seen again: once */
            for (int k = 0; k < s_nclouds && !dup; k++) if (s_clouds[k].w == cw && s_clouds[k].h == ch) dup = true;
            if (dup) continue;
            memset(cl, 0, sizeof *cl); cl->w = cw; cl->h = ch;
            for (int k = 0; k < n; k++) { int x = q[k] % w - bx0, y = q[k] / w - by0; uint32_t c = img[q[k]];
                cl->px[y * 64 + x] = (uint16_t)(0x8000 | ((c >> 4 & 15) << 8) | ((c >> 12 & 15) << 4) | (c >> 20 & 15)); }
            s_nclouds++;
        }
    free(img); free(seen); free(q);
    /* the level's clouds are shaded in its sky's blues; on the title they take the title's own cloud colours
     * (white, $CEF, $8DF as RGB - the clouds on its horizon), lightest to darkest by brightness rank */
    {   uint16_t col[16]; int nc = 0;
        for (int k = 0; k < s_nclouds; k++) for (int i = 0; i < 64 * 32; i++) {
            uint16_t c = s_clouds[k].px[i]; if (!c) continue;
            int j = 0; while (j < nc && col[j] != c) j++; if (j == nc && nc < 16) col[nc++] = c;
        }
        #define LUM(c) (((c) & 15) * 3 + ((c) >> 4 & 15) * 6 + ((c) >> 8 & 15))
        for (int a = 0; a < nc; a++) for (int b = a + 1; b < nc; b++) if (LUM(col[b] & 0xFFF) > LUM(col[a] & 0xFFF)) { uint16_t t = col[a]; col[a] = col[b]; col[b] = t; }
        #undef LUM
        static const uint16_t title_c[3] = { 0xFFF, 0xFEC, 0xFD8 };   /* 12-bit: blue<<8 | green<<4 | red */
        for (int k = 0; k < s_nclouds; k++) for (int i = 0; i < 64 * 32; i++) {
            uint16_t c = s_clouds[k].px[i]; if (!c) continue;
            int j = 0; while (j < nc && col[j] != c) j++;
            s_clouds[k].px[i] = (uint16_t)(0x8000 | title_c[j < 3 ? j : 2]);
        }
        /* the level's clouds are outlines over its sky: the inside (not reachable from the box's edge) white */
        for (int k = 0; k < s_nclouds; k++) {
            cloud_t *cl = &s_clouds[k]; uint8_t out[64 * 32] = { 0 }; int st[64 * 32], n = 0;
            for (int y = 0; y < cl->h; y++) for (int x = 0; x < cl->w; x++)
                if ((x == 0 || y == 0 || x == cl->w - 1 || y == cl->h - 1) && !cl->px[y * 64 + x]) { out[y * 64 + x] = 1; st[n++] = y * 64 + x; }
            while (n) {
                int i = st[--n], x = i % 64, y = i / 64;
                static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
                for (int d = 0; d < 4; d++) {
                    int nx = x + dx[d], ny = y + dy[d]; if (nx < 0 || ny < 0 || nx >= cl->w || ny >= cl->h) continue;
                    int j = ny * 64 + nx; if (out[j] || cl->px[j]) continue; out[j] = 1; st[n++] = j;
                }
            }
            for (int y = 0; y < cl->h; y++) for (int x = 0; x < cl->w; x++)
                if (!cl->px[y * 64 + x] && !out[y * 64 + x]) cl->px[y * 64 + x] = 0x8000 | 0xFFF;
        }
    }
    if (getenv("NGP_VIEW_PROBE")) fprintf(stderr, "view: %d clouds from %s\n", s_nclouds, p);
}
static void place_clouds(int top_limit)
{
    if (s_nclouds < 0) load_clouds();
    if (s_nclouds <= 0) return;
    uint32_t r = 12345;
    static uint8_t *occ; static size_t occ_n;             /* where clouds already are (the sky itself is tiles) */
    if ((size_t)s_w * s_h > occ_n) { free(occ); occ_n = (size_t)s_w * s_h; occ = malloc(occ_n); }
    memset(occ, 0, (size_t)s_w * s_h);
    for (int i = 0, placed = 0; i < 400 && placed < (s_w * top_limit) / 3300; i++) {
        r = r * 1103515245u + 12345u; const cloud_t *cl = &s_clouds[(r >> 8) % (uint32_t)s_nclouds];
        r = r * 1103515245u + 12345u; int x = (int)((r >> 8) % (uint32_t)(s_w - cl->w));
        r = r * 1103515245u + 12345u; int y = (int)((r >> 8) % (uint32_t)(top_limit - cl->h > 1 ? top_limit - cl->h : 1));
        bool inside = x + cl->w > s_ex && x < s_ex + K2GE_W && y + cl->h > s_ey;          /* would touch the screen */
        if (inside) continue;
        bool clash = false;                                   /* not over another cloud */
        for (int yy = -2; yy < cl->h + 2 && !clash; yy++) for (int xx = -4; xx < cl->w + 4 && !clash; xx += 2) {
            int vx = x + xx, vy = y + yy; if (vx < 0 || vy < 0 || vx >= s_w || vy >= s_h) continue;
            if (occ[(size_t)vy * s_w + (size_t)vx]) clash = true;
        }
        if (clash) continue;
        for (int yy = 0; yy < cl->h; yy++) for (int xx = 0; xx < cl->w; xx++) {
            uint16_t c = cl->px[yy * 64 + xx]; if (!c) continue;
            s_lay[0][(size_t)(y + yy) * s_w + (size_t)(x + xx)] = (uint16_t)((c & 0xFFF) | 3 << 12);
        }
        for (int yy = 0; yy < cl->h; yy++) for (int xx = 0; xx < cl->w; xx++) occ[(size_t)(y + yy) * s_w + (size_t)(x + xx)] = 1;
        placed++;
    }
}

/* the frame: record what the original screen shows, then the view's layers around the chip's (f) */
void ngp_view_frame(long frame, k2ge_read_fn rd, const k2ge_frame *f)
{
    s_now = frame;
    init();
    s_shown = false;
    int camx = loadW(0x67BC), camy = loadW(0x67BE), lvl = loadB(0x49A8);
    if (s_probe)
        fprintf(s_probe, "%ld cam %04X %04X lvl %02X p1 %02X %02X p2 %02X %02X swap %d player %04X %04X scene %06X\n", frame,
                camx, camy, lvl, rd(0x8032), rd(0x8033), rd(0x8034), rd(0x8035), (rd(0x8030) & 0x80) != 0,
                loadW(0x671A), loadW(0x671E), (unsigned)scene());
    bool mono = rd(0x87E2) != 0, active = lvl < 14 && !mono && level_shown(camx, camy, rd(0x8034), rd(0x8035));
    {   int key = (int)(loadL(0x508E) & 0xFFFFFF);         /* the level's map descriptor (the level byte stays 0 in demos) */
        if (key != s_level) { cache_clear(); s_level = key; } }
    int ox[3], oy[3];                                     /* world position of the screen's top-left, per plane */
    for (int p = 1; p <= 2; p++) {
        ox[p] = snap(camx, rd(p == 1 ? 0x8032 : 0x8034));
        oy[p] = snap(-camy, rd(p == 1 ? 0x8033 : 0x8035));
    }
    /* a boss's body may stand on a plane of its own, scrolled to follow him (the first boss: plane 1): in an arena, a plane that
     * leaves the camera is his until the arena ends. Its map wraps at 256: ux, uy = the one copy that is him, followed from frame
     * to frame and taken again from the screen whenever some of him is on it */
    static bool own[3]; static int ux[3], uy[3];
    bool body = s_mach && frame - s_mach_at >= 0 && frame - s_mach_at <= 4 && mach_cells();
    bool ar = active && arena();
    for (int p = 1; p <= 2; p++) {
        bool away = abs(ox[p] - camx) > 24 || abs(oy[p] + camy) > 24;
        if (!ar) { own[p] = false; continue; }
        int lx = rd(p == 1 ? 0x8032 : 0x8034), ly = rd(p == 1 ? 0x8033 : 0x8035), used = 0, x0 = 0, y0 = 0; bool seen = false;
        for (int c = 0; c < 1024; c++) {
            uint16_t e = rd16(rd, (p == 1 ? 0x9000u : 0x9800u) + c * 2u), any = 0;
            for (int k = 0; k < 8; k++) any |= rd16(rd, 0xA000 + (e & 0x1FFu) * 16u + k * 2u);
            if (!any) continue;
            used++;
            int sx = ((c & 31) * 8 - lx) & 255, sy = ((c >> 5) * 8 - ly) & 255;
            if (!seen && sx < K2GE_W && sy < K2GE_H) { seen = true; x0 = (c & 31) * 8 - sx; y0 = (c >> 5) * 8 - sy; }
        }
        if (!own[p]) { if (!(p == 1 && body) && (!away || used > 300)) continue; own[p] = true; ux[p] = lx; uy[p] = ly; }   /* (a full plane: scenery) */
        ux[p] += (int8_t)(lx - ux[p]); uy[p] += (int8_t)(ly - uy[p]);
        if (seen) { ux[p] = x0; uy[p] = y0; }
        if (p == 1 && ar) {                               /* the game's own count of its place, 16 bits: the right one of the copies */
            int w = (int16_t)loadW(0x5056), h = (int16_t)((int8_t)loadB(0x5086) - loadW(0x5058)), dx = (int8_t)(lx - w), dy = (int8_t)(ly - h);
            if (abs(dx) <= 24 && abs(dy) <= 24) { ux[p] = w + dx; uy[p] = h + dy; }
        }
    }
    if (active) {                                         /* record the cells on screen */
        int wx0 = rd(0x8002), wy0 = rd(0x8003), ww = rd(0x8004), wh = rd(0x8005);
        if (wx0 == 0 && wy0 == 0 && ww >= K2GE_W && wh >= K2GE_H)
            for (int p = 1; p <= 2; p++) {
                if (own[p]) continue;
                uint32_t map = p == 1 ? 0x9000 : 0x9800;
                for (int cy = fdiv8(oy[p]); cy <= fdiv8(oy[p] + K2GE_H - 1); cy++)
                    for (int cx = fdiv8(ox[p]); cx <= fdiv8(ox[p] + K2GE_W - 1); cx++)
                        cache_put(p, cx, cy, rd16(rd, map + ((((unsigned)cx & 31) + ((unsigned)cy & 31) * 32u) << 1)));
            }
    }
    if (active) map_frame(); else M.ok = false;
    {   static long rat = -2; static char rpath[600];   /* NGP_VIEW_RAM=frame:file - work RAM $4000-$6FFF (probes) */
        if (rat == -2) { const char *e = getenv("NGP_VIEW_RAM"); rat = e && strchr(e, ':') ? atol(e) : -1; if (rat >= 0) snprintf(rpath, sizeof rpath, "%s", strchr(e, ':') + 1); }
        if (frame == rat) { FILE *o = fopen(rpath, "wb"); if (o) { for (uint32_t a = 0x4000; a < 0x7000; a++) fputc(loadB(a), o); fclose(o); } } }
    {   static long mat = -2; if (mat == -2) { const char *e = getenv("NGP_VIEW_MAPDUMP"); mat = e ? atol(e) : -1; }
        if (frame == mat && M.ok)
            for (int q = 0; q < 2; q++) for (int by = 0; by < M.h; by++) {
                fprintf(stderr, "map %d row %2d:", q, by);
                for (int bx = 0; bx < 12; bx++) fprintf(stderr, " %3X", loadW(M.lay[q] + ((uint32_t)by * (uint32_t)M.w + (uint32_t)bx) * 2u));
                fprintf(stderr, "\n");
            } }
    {   static long sat = -2; if (sat == -2) { const char *e = getenv("NGP_VIEW_SPR"); sat = e ? atol(e) : -1; }
        if (frame == sat) for (int i = 0; i < 64; i++) {
            uint16_t e = rd16(rd, 0x8800 + i * 4u);
            if ((e >> 11) & 3) fprintf(stderr, "spr %2d tile %03X pri %d chain %d%d x %3d y %3d\n", i, e & 0x1FF, (e >> 11) & 3,
                                       (e >> 10) & 1, (e >> 9) & 1, rd(0x8802 + i * 4u), rd(0x8803 + i * 4u));
        } }
    {   static long fitat = -2; if (fitat == -2) { const char *e = getenv("NGP_VIEW_FIT"); fitat = e ? atol(e) : -1; }
        if (frame == fitat) fit_probe(rd, ox, oy); }
    if (s_w == K2GE_W && s_h == K2GE_H && !s_shot_dir) return;   /* the original size: nothing to compose */
    s_shown = true;
    size_t n = (size_t)s_w * s_h;
    /* margins: the background colour, the two planes (a cell at a time: its entry, its character row, its palette) */
    uint16_t bg = rd16(rd, 0x83E0 + (rd(0x8118) & 7) * 2u) & 0xFFF;
    bool neg = rd(0x8012) & 0x80;
    if (neg) bg = ~bg & 0xFFF;
    /* title, menus, between acts: the planes stay the screen's; the margins take its background colour (a splash
     * on a plain colour extends seamlessly) */
    for (size_t i = 0; i < n; i++) s_bg[i] = bg;
    memset(s_lay[2], 0, n * 2);
    uint16_t pal[3][16][4];                               /* plane 1 / 2 colour palettes */
    for (int p = 1; p <= 2; p++) for (int i = 0; i < 16; i++) for (int v = 1; v < 4; v++) {
        uint16_t c = rd16(rd, (p == 1 ? 0x8280u : 0x8300u) + i * 8u + v * 2u) & 0xFFF;
        pal[p][i][v] = neg ? ~c & 0xFFF : c;
    }
    int back = (rd(0x8030) & 0x80) ? 1 : 2;
    for (int k = 0; k < 2; k++) {
        int p = k ? (back == 1 ? 2 : 1) : back, depth = k ? 5 : 3;
        uint16_t *L = s_lay[k];
        memset(L, 0, n * 2);
        if (!active) continue;
        if (own[p]) { ox[p] = ux[p]; oy[p] = uy[p]; }
        bool follows = active && !own[p] && abs(ox[p] - camx) <= 24 && abs(oy[p] + camy) <= 24;   /* give or take a shake / a frame */
        uint32_t vram = p == 1 ? 0x9000u : 0x9800u;
        for (int y = 0; y < s_h; y++) {
            int sy = y - s_ey, wy = oy[p] + sy, cy = fdiv8(wy), row = wy - cy * 8;
            bool core_row = sy >= 0 && sy < K2GE_H;
            int cx0 = fdiv8(ox[p] - s_ex), cx1 = fdiv8(ox[p] - s_ex + s_w - 1);
            for (int cx = cx0; cx <= cx1; cx++) {
                int x0 = cx * 8 - ox[p] + s_ex;                  /* the cell's first view column */
                if (core_row && x0 >= s_ex && x0 + 8 <= s_ex + K2GE_W) continue;   /* wholly inside the screen */
                uint16_t e = 0; bool have = false;
                if (follows) have = level_cell(p == 1 ? 1 : 0, cx, fdiv8(wy + M.lh), &e) || cache_get(p, cx, cy, &e);
                if (!have) {                              /* never the screen repeated: only a background */
                    if (own[p] && p == 1 && body) { if (cx < 0 || cx >= s_mw || cy < 0 || cy >= s_mh) continue; e = s_mcell[cy * 32 + cx]; }
                    else {
                    if (own[p] ? cx < 0 || cx > 31 || cy < 0 || cy > 31 : follows || p != 2) continue;   /* scrolled on its own (parallax), made to tile; a boss: once */
                    e = rd16(rd, vram + ((((unsigned)cx & 31) + ((unsigned)cy & 31) * 32u) << 1));
                    }
                }
                bool hf = e & 0x8000, vf = e & 0x4000;
                uint16_t bits = rd16(rd, 0xA000 + (e & 0x1FFu) * 16u + (unsigned)(vf ? 7 - row : row) * 2u);
                if (!bits) continue;
                const uint16_t *pc = pal[p][(e & 0x1E00) >> 9];
                for (int px = 0; px < 8; px++) {
                    int x = x0 + px;
                    if (x < 0 || x >= s_w || (core_row && x >= s_ex && x < s_ex + K2GE_W)) continue;
                    int col = hf ? 7 - px : px;
                    uint8_t v = (bits >> (14 - 2 * col)) & 3;
                    if (v) L[y * s_w + x] = (uint16_t)(pc[v] | depth << 12);
                }
            }
        }
    }
    {   /* NGP_VIEW_LAYERS=frame:dir: the screen's three layers as PNGs (which layer holds what) */
        static long lat = -2; static char ldir[512];
        if (lat == -2) { const char *e = getenv("NGP_VIEW_LAYERS"); lat = e && strchr(e, ':') ? atol(e) : -1; if (lat >= 0) snprintf(ldir, sizeof ldir, "%s", strchr(e, ':') + 1); }
        if (frame == lat) {
            static uint32_t px[K2GE_W * K2GE_H];
            for (int l = 0; l < 3; l++) {
                for (int y = 0; y < K2GE_H; y++) for (int x = 0; x < K2GE_W; x++) {
                    const k2ge_px *a = l == 2 ? &f->spr[y][x] : &f->plane[l][y][x];
                    px[y * K2GE_W + x] = a->depth ? k2ge_toxrgb(a->c) : 0xFF00FF;
                }
                char pth[700]; snprintf(pth, sizeof pth, "%s/layer%d_src%d.png", ldir, l, l < 2 ? f->plane_src[76][l] : 0);
                ps_png_write(pth, (const uint8_t *)px, K2GE_W, K2GE_H);
            }
        }
    }
    {   /* NGP_VIEW_PLANES=frame:dir: both planes' whole 256x256 maps as PNGs, scroll offsets in the name (probes) */
        static long pat = -2; static char pdir[512];
        if (pat == -2) { const char *e = getenv("NGP_VIEW_PLANES"); pat = e && strchr(e, ':') ? atol(e) : -1; if (pat >= 0) snprintf(pdir, sizeof pdir, "%s", strchr(e, ':') + 1); }
        if (frame == pat) {
            static uint32_t px[256 * 256];
            for (int p = 1; p <= 2; p++) {
                for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) {
                    uint16_t e = rd16(rd, (p == 1 ? 0x9000u : 0x9800u) + (((unsigned)(x >> 3) + (unsigned)(y >> 3) * 32u) << 1));
                    int row = (e & 0x4000) ? 7 - (y & 7) : (y & 7), col = (e & 0x8000) ? 7 - (x & 7) : (x & 7);
                    uint8_t v = (rd16(rd, 0xA000 + (e & 0x1FFu) * 16u + (unsigned)row * 2u) >> (14 - 2 * col)) & 3;
                    px[y * 256 + x] = v ? k2ge_toxrgb(pal[p][(e & 0x1E00) >> 9][v]) : 0xFF00FF;
                }
                char pth[700]; snprintf(pth, sizeof pth, "%s/plane%d_%d_%d.png", pdir, p, rd(p == 1 ? 0x8032 : 0x8034), rd(p == 1 ? 0x8033 : 0x8035));
                ps_png_write(pth, (const uint8_t *)px, 256, 256);
            }
        }
    }
    bool fullwin = rd(0x8002) == 0 && rd(0x8003) == 0 && rd(0x8004) >= K2GE_W && rd(0x8005) >= K2GE_H;
    uint8_t so[4]; for (unsigned i = 0; i < 4; i++) so[i] = rd(0x8032 + i);
    bool room = rm_scene(scene(), so, fullwin) && fullwin && !active;
    if (room) for (int k = 0; k < 2; k++) rm_paint(rd, k ? 3 - back : back, !k, pal[k ? 3 - back : back], s_lay[k], k ? 5 : 3, s_w, s_h, s_ex, s_ey);
    if (!active && !room && fullwin) {   /* title, menus, act cards: the margins painted from the screen itself */
        /* the background: the colour most of the screen's border shows */
        uint16_t cand[4] = { f->bg[0][0], f->bg[K2GE_H - 1][0], f->bg[0][K2GE_W - 1], f->bg[K2GE_H - 1][K2GE_W - 1] };
        int best = -1; uint16_t bc = bg;
        for (int c = 0; c < 4; c++) {
            int cnt = 0;
            for (int y = 0; y < K2GE_H; y++) cnt += (f->bg[y][0] == cand[c]) + (f->bg[y][K2GE_W - 1] == cand[c]);
            for (int x = 0; x < K2GE_W; x++) cnt += (f->bg[0][x] == cand[c]) + (f->bg[K2GE_H - 1][x] == cand[c]);
            if (cnt > best) { best = cnt; bc = cand[c]; }
        }
        for (size_t i = 0; i < n; i++) s_bg[i] = bc;
        /* a side whose edge-touching back-plane rows are almost all plain at the edge (the SEGA screen's box) is
         * padded flat, never mirrored (owner: "SEGA reverted is uggly") */
        bool plain[2];
        for (int side = 0; side < 2; side++) {
            int touch = 0, flat = 0;
            for (int sy = 0; sy < K2GE_H; sy++) {
                const k2ge_px *row = f->plane[0][sy], *e0 = &row[side ? K2GE_W - 1 : 0];
                if (!e0->depth) continue;
                touch++;
                bool fl = true;
                for (int j = 1; j < 16 && fl; j++) { const k2ge_px *a = &row[side ? K2GE_W - 1 - j : j]; if (a->depth != e0->depth || a->c != e0->c) fl = false; }
                flat += fl;
            }
            plain[side] = touch && flat * 5 >= touch * 4;
        }
        /* each plane row that repeats near a screen edge (sea, sky bands, a tiled floor) goes on with its period */
        for (int k = 0; k < 2; k++)
            for (int sy = 0; sy < K2GE_H; sy++) {
                uint16_t *L = s_lay[k] + (size_t)(sy + s_ey) * s_w;
                for (int side = 0; side < 2; side++) {
                    const k2ge_px *row = f->plane[k][sy];   /* this side's source row (a band's clean row may replace it) */
                    int pfound = row_period(row, side);
                    bool clean = false;                    /* row replaced by its band's clean row */
                    if (!pfound && k == 0) {
                        /* text over a band (the title's "(C) SEGA ... 1992,1999" over the sea): inside a band (a
                         * periodic row within 16 lines), the row a tile above or below that mostly is this one stands
                         * in for it - the sea without the text - so letters are never mirrored */
                        bool band = false;
                        for (int r = sy - 16; r <= sy + 16 && !band; r++)
                            if (r >= 0 && r < K2GE_H && r != sy && row_period(f->plane[0][r], side)) band = true;
                        static const int tries[4] = { -8, 8, -16, 16 };
                        for (int t = 0; t < 4 && band && !clean; t++) {
                            int r2 = sy + tries[t];
                            if (r2 < 0 || r2 >= K2GE_H) continue;
                            int same = 0;
                            for (int j = 0; j < 64; j++) {
                                int x = side ? K2GE_W - 1 - j : j;
                                const k2ge_px *a = &row[x], *b = &f->plane[0][r2][x];
                                same += a->depth == b->depth && (!a->depth || a->c == b->c);
                            }
                            if (same * 10 >= 64 * 4) { row = f->plane[0][r2]; pfound = row_period(row, side); clean = true; }
                        }
                    }
                    if (!pfound) {
                        /* not periodic: scenery touching the edge (a cloud bank) continues mirrored - seamless,
                         * redrawn every frame from the screen, so it animates with it; not the logo (front plane) */
                        if (k != 0) continue;
                        const k2ge_px *edge = &row[side ? K2GE_W - 1 : 0];
                        if (!edge->depth) continue;
                        if (plain[side]) {                  /* flat: the edge's colour goes on */
                            for (int x = 0; x < s_ex; x++) L[side ? s_ex + K2GE_W + x : s_ex - 1 - x] = (uint16_t)(edge->c | edge->depth << 12);
                            continue;
                        }
                        if (getenv("NGP_VIEW_PROBE")) fprintf(stderr, "view: frame %ld mirror side %d row %d\n", frame, side, sy);
                        for (int x = 0; x < s_ex; x++) {
                            int vx = side ? s_ex + K2GE_W + x : s_ex - 1 - x, t = x % (2 * K2GE_W);
                            int d = t < K2GE_W ? t : 2 * K2GE_W - 1 - t;   /* back and forth across the screen */
                            const k2ge_px *a = &row[side ? K2GE_W - 1 - d : d];
                            L[vx] = a->depth ? (uint16_t)(a->c | a->depth << 12) : 0;
                        }
                        continue;
                    }
                    for (int x = 0; x < s_ex; x++) {          /* view column outside the screen on this side */
                        int vx = side ? s_ex + K2GE_W + x : s_ex - 1 - x;
                        int src = side ? K2GE_W - pfound + (x % pfound) : pfound - 1 - (x % pfound);
                        const k2ge_px *a = &row[src];
                        L[vx] = a->depth ? (uint16_t)(a->c | a->depth << 12) : 0;
                    }
                }
            }
    }
    if (!active && !room && fullwin && s_ex) {
        /* scenery pieces near the sides (the title's islands): front-plane clusters in the lower half within 64 px of
         * a side, at least 16x10, reflected across that side into the margin - the game's own pixels, redrawn every
         * frame (animated with it); the logo, "TM" and the menu do not qualify */
        static uint8_t seen[K2GE_H][K2GE_W]; static int16_t qx[K2GE_W * K2GE_H], qy[K2GE_W * K2GE_H];
        memset(seen, 0, sizeof seen);
        for (int y0 = K2GE_H / 2; y0 < K2GE_H; y0++)
            for (int x0 = 0; x0 < K2GE_W; x0++) {
                if (seen[y0][x0] || !f->plane[1][y0][x0].depth) continue;
                int n_ = 0, h_ = 0, bx0 = x0, bx1 = x0, by0 = y0, by1 = y0;
                qx[n_] = (int16_t)x0; qy[n_++] = (int16_t)y0; seen[y0][x0] = 1;
                while (h_ < n_) {
                    int x = qx[h_], y = qy[h_++];
                    if (x < bx0) bx0 = x; if (x > bx1) bx1 = x; if (y < by0) by0 = y; if (y > by1) by1 = y;
                    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= K2GE_W || ny >= K2GE_H || seen[ny][nx] || !f->plane[1][ny][nx].depth) continue;
                        seen[ny][nx] = 1; qx[n_] = (int16_t)nx; qy[n_++] = (int16_t)ny;
                    }
                }
                if (getenv("NGP_VIEW_PROBE") && frame % 100 == 0) fprintf(stderr, "view: frame %ld cluster x %d-%d y %d-%d\n", frame, bx0, bx1, by0, by1);
                if (by1 < K2GE_H / 2 + 16 || by1 - by0 + 1 < 10) continue;   /* scenery, not a line of text (the copyright) */
                /* a cluster joined to its neighbours by a thin shore: cut at its thinnest column (<= 3 px) */
                static int colc[K2GE_W];
                memset(colc, 0, sizeof colc);
                for (int i = 0; i < n_; i++) if (qy[i] >= K2GE_H / 2) colc[qx[i]]++;
                int lo = bx0, hi = bx1;
                if (bx0 < 64 && bx1 >= 64) { for (int x = bx0 + 16; x <= bx1; x++) if (colc[x] <= 3) { hi = x - 1; break; } }
                else if (bx1 > K2GE_W - 64 && bx0 <= K2GE_W - 64) { for (int x = bx1 - 16; x >= bx0; x--) if (colc[x] <= 3) { lo = x + 1; break; } }
                if (hi - lo + 1 < 16) continue;
                int side = hi < 64 ? 0 : lo > K2GE_W - 64 ? 1 : -1;
                if (side < 0) continue;
                for (int i = 0; i < n_; i++) {
                    int x = qx[i], y = qy[i], vx = side ? 2 * K2GE_W - 1 - x + s_ex : s_ex - 1 - x;
                    if (x < lo || x > hi || y < K2GE_H / 2) continue;
                    if (vx < 0 || vx >= s_w) continue;
                    const k2ge_px *a = &f->plane[1][y][x];
                    s_lay[1][(size_t)(y + s_ey) * s_w + (size_t)vx] = (uint16_t)(a->c | a->depth << 12);
                }
            }
    }
    if (!active && !room && fullwin) {
        /* the title's horizon (owner: "bottom clouds are cut"): the back plane's bottom band - its cloud bank and sea,
         * text-free (the menu line is sprites, the islands and copyright the front plane) - laid in the side margins
         * from the plane itself, mirrored at each screen edge (its art does not tile end to end), instead of the edge
         * rows continued */
        int p2 = back == 1 ? 1 : 2, kk = 0, dep = 3;                /* the back plane: layer 0 */
        (void)p2;
        uint32_t vram = back == 1 ? 0x9000u : 0x9800u;
        int scx = rd(back == 1 ? 0x8032 : 0x8034), scy = rd(back == 1 ? 0x8033 : 0x8035);
        #define P2PX(x, y, out) do { int _px = ((x) + scx) & 255, _py = ((y) + scy) & 255; \
            uint16_t _e = rd16(rd, vram + (((unsigned)(_px >> 3) + (unsigned)(_py >> 3) * 32u) << 1)); \
            int _r = (_e & 0x4000) ? 7 - (_py & 7) : (_py & 7), _c = (_e & 0x8000) ? 7 - (_px & 7) : (_px & 7); \
            uint8_t _v = (rd16(rd, 0xA000 + (_e & 0x1FFu) * 16u + (unsigned)_r * 2u) >> (14 - 2 * _c)) & 3; \
            out = _v ? pal[back][(_e & 0x1E00) >> 9][_v] : 0; } while (0)
        int last = -1, top = -1, gap = 0;                        /* up to 3 empty rows inside (the horizon's sky line) */
        for (int y = K2GE_H - 1; y >= 0; y--) {
            int cnt = 0; for (int x = 0; x < K2GE_W; x++) { uint16_t c; P2PX(x, y, c); cnt += c != 0; }
            if (cnt) { if (last < 0) last = y; top = y; gap = 0; }
            else if (last >= 0 && ++gap > 3) break;
        }
        bool full = false;                                       /* its bottom row spans the screen (the sea) */
        if (last >= 0) { full = true; for (int x = 0; x < K2GE_W && full; x++) { uint16_t c; P2PX(x, last, c); full = c != 0; } }
        if (getenv("NGP_VIEW_PROBE") && frame % 300 == 0) fprintf(stderr, "view: horizon back %d top %d last %d full %d\n", back, top, last, full);
        if (top > K2GE_H / 2 && last - top >= 16 && full)
            for (int sy = top; sy <= last; sy++) {
                size_t r0 = (size_t)(sy + s_ey) * s_w;
                for (int x = 0; x < s_w; x++) {
                    if (x >= s_ex && x < s_ex + K2GE_W) continue;
                    int d = x < s_ex ? s_ex - 1 - x : x - s_ex - K2GE_W;     /* distance from the screen's edge */
                    d %= 2 * K2GE_W; int m = d < K2GE_W ? d : 2 * K2GE_W - 1 - d;   /* mirrored at the edge: seamless */
                    int t = x < s_ex ? m : K2GE_W - 1 - m; uint16_t c; P2PX(t, sy, c);
                    s_lay[kk][r0 + (size_t)x] = c ? (uint16_t)(c | dep << 12) : 0;
                }
            }
        #undef P2PX
    }
    /* NGP_VIEW_BAKE=file (with a large NGP_VIEW, e.g. 1024x320): the title scene's panorama - the first level's
     * two scroll planes over the whole view, from the attract demo NGP_VIEW_BAKE_AT frames into it (default 300), as
     * ARGB (alpha 0 where both planes are transparent: the sky), then exit. Sprites left out. */
    {   static long in_lvl = 0; static const char *bake = (const char *)1; static long bake_at;
        if (bake == (const char *)1) { bake = getenv("NGP_VIEW_BAKE"); const char *a = getenv("NGP_VIEW_BAKE_AT"); bake_at = a ? atol(a) : 300; }
        in_lvl = active ? in_lvl + 1 : 0;
        if (bake && *bake && in_lvl == bake_at) {
            FILE *o = fopen(bake, "wb");
            if (o) {
                int32_t wh[2] = { s_w, s_h }; fwrite(wh, 4, 2, o);
                for (size_t i = 0; i < n; i++) {
                    int sy = (int)(i / (size_t)s_w) - s_ey, sx = (int)(i % (size_t)s_w) - s_ex;
                    uint16_t a = s_lay[0][i], b = s_lay[1][i];
                    if (sy >= 0 && sy < K2GE_H && sx >= 0 && sx < K2GE_W) {
                        const k2ge_px *pa = &f->plane[0][sy][sx], *pb = &f->plane[1][sy][sx];
                        a = pa->depth ? (uint16_t)(pa->c | pa->depth << 12) : 0; b = pb->depth ? (uint16_t)(pb->c | pb->depth << 12) : 0;
                    }
                    uint16_t c = b ? b : a;
                    uint32_t px = c ? 0xFF000000u | k2ge_toxrgb(c & 0xFFF) : 0;
                    fwrite(&px, 4, 1, o);
                }
                fclose(o);
                fprintf(stderr, "view: title scene baked to %s (%dx%d, level %06X, camera %04X %04X)\n", bake, s_w, s_h, s_level, camx, camy);
            }
            exit(0);
        }
    }
    /* the screen itself: the chip's layers */
    for (int sy = 0; sy < K2GE_H; sy++)
        for (int sx = 0; sx < K2GE_W; sx++) {
            size_t i = (size_t)(sy + s_ey) * s_w + (size_t)(sx + s_ex);
            const k2ge_px *a = &f->plane[0][sy][sx], *b = &f->plane[1][sy][sx], *s = &f->spr[sy][sx];
            s_bg[i] = f->bg[sy][sx];
            s_lay[0][i] = a->depth ? (uint16_t)(a->c | a->depth << 12) : 0;
            s_lay[1][i] = b->depth ? (uint16_t)(b->c | b->depth << 12) : 0;
            s_lay[2][i] = s->depth ? (uint16_t)(s->c | s->depth << 12) : 0;
        }
    if (!active && !room && fullwin && s_ey) {
        /* below the screen: its last rows go on with their vertical period (the title's sea), side margins included */
        int base = s_ey + K2GE_H - 1, per = 0;
        for (int pp = 1; pp <= 16 && !per; pp++) {
            bool ok = true;
            for (int r = 0; r < 16 - pp && ok; r++)
                for (int x = s_ex; x < s_ex + K2GE_W && ok; x++) {
                    size_t i0 = (size_t)(base - r) * s_w + (size_t)x, i1 = (size_t)(base - r - pp) * s_w + (size_t)x;
                    if (s_lay[0][i0] != s_lay[0][i1] || s_bg[i0] != s_bg[i1]) ok = false;
                }
            if (ok) per = pp;
        }
        bool bottom_scenery = false;                       /* only if the bottom row is scenery (the back plane) */
        for (int x = s_ex; x < s_ex + K2GE_W; x++) if (s_lay[0][(size_t)base * s_w + (size_t)x]) { bottom_scenery = true; break; }
        /* the screen's bottom rows reflected downward, back and forth (seamless: no stacked copies, no stripes; owner:
         * "the sea looks ugly" with the copies, and with them widening) */
        int band = 0;                                      /* the sea: rows up from the bottom whose ends are blue, */
        for (int r = base; r >= s_ey && band < K2GE_H / 2; r--, band++) {   /* not the clouds' near-white */
            uint16_t e[2];                                 /* the colour shown at each end (the top layer, else the backdrop) */
            for (int k = 0; k < 2; k++) {
                size_t i = (size_t)r * s_w + (size_t)(k ? s_ex + K2GE_W - 1 : s_ex); int d = 0; e[k] = s_bg[i];
                for (int l = 0; l < 3; l++) if ((s_lay[l][i] >> 12) > d) { d = s_lay[l][i] >> 12; e[k] = s_lay[l][i]; }
            }
            if ((e[0] & 0xF) > 6 || (e[1] & 0xF) > 6 || (e[0] >> 8 & 0xF) < 12 || (e[1] >> 8 & 0xF) < 12) break;   /* blue; the clouds' near-white out */
        }
        if (band < 2) band = 2;
        if (per && bottom_scenery)
            for (int y = base + 1; y < s_h; y++) {
                int d = (y - base - 1) % (2 * band), src = d < band ? base - d : base - (2 * band - 1 - d);
                /* perspective: nearer rows stretched from the middle (waves longer and further apart toward the
                 * viewer), each reflection pass shifted - no grid of dashes (owner: "the sea still is ugly") */
                double scale = 1.0 + (y - base) / 24.0;
                int shift = ((y - base - 1) / (2 * band)) * 53, cx = s_w / 2;
                static uint16_t rl[1024], rb[1024];
                memcpy(rl, s_lay[0] + (size_t)src * s_w, (size_t)s_w * 2); memcpy(rb, s_bg + (size_t)src * s_w, (size_t)s_w * 2);
                for (int x = 0; x < s_w; x++) {
                    int sx = cx + (int)((x - cx) / scale) + shift; sx = ((sx % s_w) + s_w) % s_w;
                    s_lay[0][(size_t)y * s_w + (size_t)x] = rl[sx]; s_bg[(size_t)y * s_w + (size_t)x] = rb[sx];
                }
            }
        if (getenv("NGP_VIEW_PROBE") && frame % 100 == 0) fprintf(stderr, "view: frame %ld bottom period %d scenery %d\n", frame, per, bottom_scenery);
        /* above (and below, when not continued) the screen: a row of one colour across goes on (the SEGA screen's white) */
        for (int end = 0; end < 2; end++) {
            int sr = end ? s_ey + K2GE_H - 1 : s_ey;
            if (end && per && bottom_scenery) continue;
            uint16_t c0 = 0; bool one = true;
            for (int x = s_ex; x < s_ex + K2GE_W && one; x++) {
                size_t i = (size_t)sr * s_w + (size_t)x;
                uint16_t c = s_bg[i]; int d = 0;
                for (int l = 0; l < 3; l++) if ((s_lay[l][i] >> 12) > d) { d = s_lay[l][i] >> 12; c = s_lay[l][i] & 0xFFF; }
                if (x == s_ex) c0 = c; else if (c != c0) one = false;
            }
            if (!one) continue;
            for (int y = end ? sr + 1 : 0; y < (end ? s_h : sr); y++)
                for (int x = 0; x < s_w; x++) {
                    size_t i = (size_t)y * s_w + (size_t)x;
                    s_bg[i] = c0; s_lay[0][i] = s_lay[1][i] = s_lay[2][i] = 0;
                }
        }
        /* the title: its sky gets clouds (after the flat rows above the screen) */
        if (per && bottom_scenery && band >= 8) place_clouds(s_ey + K2GE_H * 2 / 3);
    }
    {   /* NGP_VIEW_OBJ=file: every frame in play, each task of the game's list ($401A; an object: +18 x, +22 y in the
         * world, y up) - its node, code and position relative to the screen (probes: the spawn / remove windows) */
        static FILE *ob = (FILE *)1;
        if (ob == (FILE *)1) { const char *e = getenv("NGP_VIEW_OBJ"); ob = e ? fopen(e, "w") : NULL; }
        if (ob) fprintf(ob, "%ld P %d %02X %02X\n", frame, in_level(), loadB(0x49EB), loadB(0x49EA));
        if (ob && active) {
            uint16_t nd = 0x401A; int cx = (int16_t)loadW(0x67BC), cy = (int16_t)loadW(0x67BE);
            for (int g = 0; g < 200 && nd; g++) {
                uint32_t code = loadL(nd) & 0xFFFFFF;
                int sx = (int16_t)loadW(nd + 18u) - cx, sy = cy + 0x97 - (int16_t)loadW(nd + 22u);
                fprintf(ob, "%ld %04X %06X %d %d\n", frame, nd, code, sx, sy);
                uint16_t nx = loadW(nd + 6u); if (nx == nd || nx == 0x401A) break; nd = nx;
            }
            for (uint16_t dn = loadW(0x49FA), g = 0; dn != 0xFFFF && g < 128; g++, dn = loadW(dn))
                fprintf(ob, "%ld D %04X %d %d\n", frame, loadW(dn + 8u), (int16_t)loadW(dn + 4u), (int16_t)loadW(dn + 6u));
        }
    }
    /* sprites in the margins (owner: "moving sprites are not rendered well in wide screen mode"): the game culls
     * each 8x8 piece outside the 160x152 screen when it builds its sprite table ($23C03D: x+7 > $A6, y+7 > $9E) -
     * the chip's positions are 8-bit. The view walks the same display list and draws the pieces that fall in the
     * margins: list head $49FA, a node: +0 next ($FFFF ends), +4 x, +6 y (screen), +8 its piece table ($20xxxx),
     * +10 attributes (bit 7 h-flip, 6 v-flip, 4-3 priority), +11 palette. Piece table: +0 count, then 4 bytes a
     * piece: ROM tile ($20CB34 + 16 * n), x, y offsets (signed; a flip mirrors them: -(d + 8)); a tile $FFFF makes
     * a vertical strip: +2 its length, then the first tile and offsets, the next tiles below (above when v-flipped).
     * Screen position + the sprite offset registers ($8020/$8021). */
    /* the list read here may already be the next picture's (rebuilt every other frame, after the chip took its
     * table): the last three lists are kept, the one matching the chip's sprites is drawn */
    {
        typedef struct { int16_t x, y; uint32_t ta; uint8_t hf, vf, dep, pal; } piece_t;
        static piece_t pcs[3][256]; static int npc[3]; static int cur;
        int prev = 0;
        int offx = (int8_t)rd(0x8020), offy = (int8_t)rd(0x8021);
        npc[cur] = 0;
        if (active) {
            uint16_t node = loadW(0x49FA);
            for (int guard = 0; node != 0xFFFF && guard < 128; guard++, node = loadW(node)) {
                int ox_ = (int16_t)loadW(node + 4u), oy_ = (int16_t)loadW(node + 6u);
                uint8_t at = loadB(node + 10u); int pal = loadB(node + 11u) & 15;
                bool hf = at & 0x80, vf = at & 0x40; int pri = (at >> 3) & 3;
                if (!pri) continue;
                uint32_t tab = 0x200000u | loadW(node + 8u);
                int cnt = loadW(tab); tab += 2;
                for (int k = 0; k < cnt && k < 64; ) {
                    uint16_t tile = loadW(tab); int len = 1; uint32_t pc = tab;
                    if (tile == 0xFFFF) { len = loadB(tab + 2u); pc = tab + 4u; tile = loadW(pc); k += len; tab += 8; }
                    else { k++; tab += 4; }
                    int dx = (int8_t)loadB(pc + 2u), dy = (int8_t)loadB(pc + 3u);
                    if (hf) dx = -(dx + 8);
                    if (vf) dy = -(dy + 8);
                    for (int j = 0; j < len && npc[cur] < 256; j++)
                        pcs[cur][npc[cur]++] = (piece_t){ (int16_t)(ox_ + dx + offx), (int16_t)(oy_ + dy + (vf ? -8 : 8) * j + offy),
                                                          0x20CB34u + (uint32_t)(uint16_t)(tile + j) * 16u, hf, vf,
                                                          (uint8_t)(pri == 1 ? 2 : pri == 2 ? 4 : 6), (uint8_t)pal };
                }
            }
        }
        /* which list the chip shows: the game rebuilds it every other frame, after the chip took its table - the
         * one whose on-screen pixels the chip drew (current or previous) */
        int use = cur; long best = -(1L << 40);
        if (active)
            for (int w = 0; w < 3; w++) {                 /* the current list, then the two before */
                int L = (cur + 3 - w) % 3; long sc = 0;
                if (w && !npc[L]) continue;
                for (int k = 0; k < npc[L]; k++) {
                    const piece_t *pp = &pcs[L][k];
                    for (int r = 0; r < 8; r += 2) {
                        int y = pp->y + r; if (y < 0 || y >= K2GE_H) continue;
                        uint16_t bits = loadW(pp->ta + (unsigned)(pp->vf ? 7 - r : r) * 2u);
                        for (int c = 0; c < 8; c++) {
                            int x = pp->x + c; if (x < 0 || x >= K2GE_W) continue;
                            int col = pp->hf ? 7 - c : c; if (!((bits >> (14 - 2 * col)) & 3)) continue;
                            sc += f->spr[y][x].depth ? 1 : -1;
                        }
                    }
                }
                if (sc > best) { best = sc; use = L; }
            }
        prev = use; cur = (cur + 1) % 3;                  /* draw `use`; the next call fills the next buffer */
        if (active) {
            uint16_t spal[16][4];
            for (int i = 0; i < 16; i++) for (int v = 1; v < 4; v++) {
                uint16_t c = rd16(rd, 0x8200u + i * 8u + v * 2u) & 0xFFF; spal[i][v] = neg ? ~c & 0xFFF : c; }
            static int chk = -1; if (chk < 0) chk = getenv("NGP_VIEW_SPRCHK") != NULL;
            long chk_n = 0, chk_bad = 0, chk_col = 0;
            static uint8_t chk_buf[K2GE_W * K2GE_H]; uint8_t *chk_img = NULL;
            {   const char *e = getenv("NGP_VIEW_SPRCHK"); if (e && atol(e) == frame) { chk_img = chk_buf; memset(chk_buf, 0, sizeof chk_buf); } }
            for (int k = 0; k < npc[prev]; k++) {
                const piece_t *pp = &pcs[prev][k];
                int px0 = pp->x + s_ex, py0 = pp->y + s_ey;
                for (int r = 0; r < 8; r++) {
                    int y = py0 + r; if (y < 0 || y >= s_h) continue;
                    uint16_t bits = loadW(pp->ta + (unsigned)(pp->vf ? 7 - r : r) * 2u); if (!bits) continue;
                    bool core_y = y >= s_ey && y < s_ey + K2GE_H;
                    for (int c = 0; c < 8; c++) {
                        int x = px0 + c; if (x < 0 || x >= s_w) continue;
                        int col = pp->hf ? 7 - c : c; uint8_t v = (bits >> (14 - 2 * col)) & 3;
                        if (!v) continue;
                        if (core_y && x >= s_ex && x < s_ex + K2GE_W) {   /* the chip's own; NGP_VIEW_SPRCHK: compared */
                            if (chk) { const k2ge_px *q = &f->spr[y - s_ey][x - s_ex]; chk_n++;
                                if (chk_img) chk_img[(y - s_ey) * K2GE_W + (x - s_ex)] |= 1;
                                if (!q->depth) chk_bad++; else if ((q->c & 0xFFF) != spal[pp->pal][v]) { chk_col++; if (chk_img) chk_img[(y - s_ey) * K2GE_W + (x - s_ex)] |= 4; } }
                            continue;
                        }
                        size_t i = (size_t)y * s_w + (size_t)x;
                        if ((s_lay[2][i] >> 12) < pp->dep) s_lay[2][i] = (uint16_t)(spal[pp->pal][v] | pp->dep << 12);
                    }
                }
            }
            if (chk_img) {
                static uint32_t px[K2GE_W * K2GE_H];
                for (int y = 0; y < K2GE_H; y++) for (int x = 0; x < K2GE_W; x++) {
                    int i = y * K2GE_W + x, m = chk_img[i] | (f->spr[y][x].depth ? 2 : 0);
                    px[i] = (m & 4) ? 0x00FFFF : m == 3 ? 0xFFFF00 : m == 2 ? 0x00C000 : m == 1 ? 0xFF0000 : 0x202020;
                }
                const char *o = getenv("NGP_VIEW_SPRCHK_OUT"); if (o) ps_png_write(o, (const uint8_t *)px, K2GE_W, K2GE_H);
            }
            if (chk && frame % 100 == 0) fprintf(stderr, "view: sprites frame %ld: %ld on-screen pixels, %ld where the chip has none, %ld another colour\n", frame, chk_n, chk_bad, chk_col);
        }
    }
    /* the HUD (sprites 0-9, priority 3: lives at the bottom left, time and rings at the top left) at the view's
     * corners, as far from them as on the screen (owner: "ring and counter info could be moved closer to edges") */
    /* also after the act (the capsule, the tally: no longer play, owner: "issues at level ends" - the HUD jumped
     * back to the screen's corner): while the HUD's own layout is up (sprites 0-9, priority 3, at its places) */
    int hud = 0;                                          /* its sprites, the first ones: 10, a time trial's 11 */
    {
        static const uint8_t hx[2][11] = { { 8, 20, 8, 16, 24, 32, 8, 16, 24, 32 }, { 56, 48, 40, 32, 24, 16, 8, 8, 16, 24, 32 } },
                             hy[2][11] = { { 141, 141, 8, 8, 8, 8, 24, 24, 24, 24 }, { 8, 8, 8, 8, 8, 8, 8, 24, 24, 24, 24 } };
        for (int k = 1; k >= 0 && !hud; k--) {            /* (the act's end runs its own scene: in_level() is false) */
            hud = 10 + k;
            for (int i = 0; i < 10 + k && hud; i++)
                if (((rd16(rd, 0x8800 + i * 4u) >> 11) & 3) != 3 || rd(0x8802 + i * 4u) != hx[k][i] || rd(0x8803 + i * 4u) != hy[k][i]) hud = 0;
        }
        if (!hud && active && in_level()) hud = 10;
    }
    if (hud && (s_ex || s_ey))
        for (int sy = 0; sy < K2GE_H; sy++)
            for (int sx = 0; sx < K2GE_W; sx++) {
                const k2ge_px *sp = &f->spr[sy][sx];
                if (sp->depth != 6 || sp->spr >= hud) continue;
                size_t i = (size_t)(sy + s_ey) * s_w + (size_t)(sx + s_ex);
                int ty = sy < K2GE_H / 2 ? sy : sy + 2 * s_ey;
                s_lay[2][i] = 0;
                s_lay[2][(size_t)ty * s_w + (size_t)sx] = (uint16_t)(sp->c | 6 << 12);
            }
    /* composite (as k2ge_compose: the highest depth) */
    for (size_t i = 0; i < n; i++) {
        uint16_t c = s_bg[i]; int d = 0;
        for (int l = 0; l < 3; l++) { int ld = s_lay[l][i] >> 12; if (ld > d) { d = ld; c = s_lay[l][i] & 0xFFF; } }
        s_out[i] = c;
    }
    if (s_shot_dir && s_shot_every > 0 && frame % s_shot_every == 0) {
        for (size_t i = 0; i < n; i++) s_rgb[i] = k2ge_toxrgb(s_out[i]);
        char path[700]; snprintf(path, sizeof path, "%s/view_%06ld.png", s_shot_dir, frame);
        ps_png_write(path, (const uint8_t *)s_rgb, s_w, s_h);
    }
}
