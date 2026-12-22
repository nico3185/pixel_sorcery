/* ngp_hd.c - HD packs for the NGPC K2GE renderer (k2ge.c).
 *
 * A character is keyed by its pixels and the colours it is drawn with (k2ge_tile_key: its 16 bytes, the palette's
 * three colours, mono/NEG), so the same art in another palette is another key and a pack never shows a character
 * in the wrong colours.
 *
 * Dump (NGP_HD_DUMP=dir, NGP_HD_RUN=name, at each frame's end; nothing here is committed - the art is the game's):
 *   dir/tiles_<run>.txt        every key seen: "key character palette where frames first last" (where: S sprite,
 *                              1 / 2 scroll plane; frames: how many frames showed it)
 *   dir/sprites/s_<hash>.png   each distinct sprite chain as shown (a head sprite and the ones chained to it, at
 *                              their places, 1x RGBA, transparent where nothing is drawn) + .txt: "key x y hflip vflip"
 *                              for each of its characters
 *   dir/chunks/<run>_p<N>_<frame>.png  a scroll plane's whole 32x32 map (256x256) every NGP_HD_EVERY frames (15) when
 *                              it shows a key no earlier chunk had, + .txt as above
 * The generator (ngp_hdpack) upscales these assemblies - characters in their context, so their edges join - and
 * cuts each character's replacement out of them.
 *
 * Pack (hdpack.bin): "NGHD", version 1, scale k, count, then per key (ascending): the key (u64) and its 8k x 8k
 * pixels (0xAARRGGBB, straight alpha) in the character data's own orientation. ngp_hd_compose draws every layer at
 * k: a pixel whose key the pack has takes the k x k pixels of the replacement at its place in the character
 * (flips applied), any other pixel stays the original colour (k x k); the layers are composited by depth.
 */
#include "ngpc/ngp_hd.h"
#include "ps_png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ the dump */
typedef struct { uint64_t key; uint16_t tile; uint8_t pal, where; long frames, first, last; } Seen;
enum { SEEN_CAP = 1 << 17 };
static Seen *s_seen; static long s_nseen;
static uint64_t *s_imgs; static long s_nimgs;          /* sprite images written (hashes) */
static uint64_t *s_pkeys;                             /* keys some chunk already had */
static char s_dir[900], s_run[64];
static int s_every = 15;

static Seen *seen_get(uint64_t key, bool add)
{
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 47) & (SEEN_CAP - 1);
    while (s_seen[h].key) { if (s_seen[h].key == key) return &s_seen[h]; h = (h + 1) & (SEEN_CAP - 1); }
    if (!add || s_nseen > SEEN_CAP / 2) return NULL;
    s_seen[h].key = key; s_nseen++;
    return &s_seen[h];
}
static bool set_add(uint64_t *set, long *n, uint64_t key)       /* false if it was there */
{
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 47) & (SEEN_CAP - 1);
    while (set[h]) { if (set[h] == key) return false; h = (h + 1) & (SEEN_CAP - 1); }
    if (n && *n > SEEN_CAP / 2) return false;
    set[h] = key; if (n) (*n)++;
    return true;
}

void ngp_hd_dump_init(const char *dir, const char *run)
{
    snprintf(s_dir, sizeof s_dir, "%s", dir);
    snprintf(s_run, sizeof s_run, "%s", run && *run ? run : "run");
    char p[1000];
    mkdir(s_dir, 0755);
    snprintf(p, sizeof p, "%s/sprites", s_dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/chunks", s_dir); mkdir(p, 0755);
    s_seen = calloc(SEEN_CAP, sizeof *s_seen);
    s_imgs = calloc(SEEN_CAP, sizeof *s_imgs);
    s_pkeys = calloc(SEEN_CAP, sizeof *s_pkeys);
    const char *e = getenv("NGP_HD_EVERY"); if (e && atoi(e) > 0) s_every = atoi(e);
    k2ge_set_keys(true);
}

static uint16_t rd16(k2ge_read_fn rd, uint32_t a) { return (uint16_t)(rd(a) | rd(a + 1) << 8); }
/* one character at (x, y) of an RGBA image (w x h), its own colours, transparent where its pixel is 0 */
static void put_tile(uint32_t *img, int w, int h, int x, int y, k2ge_read_fn rd, uint16_t tile, uint8_t pal,
                     uint32_t palbase, bool mono, bool hf, bool vf)
{
    for (int r = 0; r < 8; r++) {
        uint16_t bits = rd16(rd, 0xA000 + tile * 16u + (vf ? 7 - r : r) * 2u);
        for (int p = 0; p < 8; p++) {
            int col = hf ? 7 - p : p, v = (bits >> (14 - 2 * col)) & 3, X = x + p, Y = y + r;
            if (!v || X < 0 || Y < 0 || X >= w || Y >= h) continue;
            uint16_t c;
            if (mono) { uint8_t s = rd(palbase + pal * 4u + (unsigned)v) & 7; c = (uint16_t)(~(s << 1 | s << 5 | s << 9) & 0xFFF); }
            else c = rd16(rd, palbase + pal * 8u + (unsigned)v * 2u) & 0xFFF;
            img[Y * w + X] = 0xFF000000u | k2ge_toxrgb(c);
        }
    }
}
static bool blank(k2ge_read_fn rd, uint16_t tile)
{
    for (int i = 0; i < 16; i++) if (rd(0xA000 + tile * 16u + (unsigned)i)) return false;
    return true;
}

static void dump_sprites(k2ge_read_fn rd, bool mono, bool neg)
{
    struct { int x, y; uint16_t tile; uint8_t pal; bool hf, vf, on; } m[64];
    int lx = 0, ly = 0, n = 0;
    for (int s = 0; s <= 64; s++) {
        uint16_t e = s < 64 ? rd16(rd, 0x8800 + s * 4u) : 0;
        if (s == 64 || !(e & 0x0600)) {                    /* a group ends where an unchained sprite starts */
            int vis = 0, x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
            for (int i = 0; i < n; i++) if (m[i].on) {
                vis++;
                int dx = (int8_t)((m[i].x - m[0].x) & 0xFF), dy = (int8_t)((m[i].y - m[0].y) & 0xFF);
                if (dx < x0) x0 = dx; if (dy < y0) y0 = dy; if (dx > x1) x1 = dx; if (dy > y1) y1 = dy;
            }
            if (vis) {
                int w = x1 - x0 + 8, h = y1 - y0 + 8;
                uint32_t *img = calloc((size_t)(w * h), 4);
                uint64_t hh = 1469598103934665603ull;
                for (int i = 0; i < n; i++) if (m[i].on) {
                    int dx = (int8_t)((m[i].x - m[0].x) & 0xFF) - x0, dy = (int8_t)((m[i].y - m[0].y) & 0xFF) - y0;
                    put_tile(img, w, h, dx, dy, rd, m[i].tile, m[i].pal, mono ? 0x8100 : 0x8200, mono, m[i].hf, m[i].vf);
                }
                for (int i = 0; i < w * h; i++) { hh = (hh ^ img[i]) * 1099511628211ull; }
                hh = (hh ^ (uint64_t)(w << 16 | h)) * 1099511628211ull;
                if (set_add(s_imgs, &s_nimgs, hh ? hh : 1)) {
                    char p[1100];
                    snprintf(p, sizeof p, "%s/sprites/s_%016llx.png", s_dir, (unsigned long long)hh);
                    ps_png_write_rgba(p, img, w, h);
                    snprintf(p, sizeof p, "%s/sprites/s_%016llx.txt", s_dir, (unsigned long long)hh);
                    FILE *f = fopen(p, "w");
                    for (int i = 0; f && i < n; i++) if (m[i].on && !blank(rd, m[i].tile)) {
                        int dx = (int8_t)((m[i].x - m[0].x) & 0xFF) - x0, dy = (int8_t)((m[i].y - m[0].y) & 0xFF) - y0;
                        fprintf(f, "%016llx %d %d %d %d\n", (unsigned long long)k2ge_tile_key(rd, m[i].tile, m[i].pal,
                                mono ? 0x8100 : 0x8200, mono, neg), dx, dy, m[i].hf, m[i].vf);
                    }
                    if (f) fclose(f);
                }
                free(img);
            }
            n = 0;
        }
        if (s == 64) break;
        uint8_t sx = rd(0x8802 + s * 4u), sy = rd(0x8803 + s * 4u);
        int x = (e & 0x0400) ? lx + sx : sx, y = (e & 0x0200) ? ly + sy : sy;
        lx = x; ly = y;
        m[n].x = x; m[n].y = y; m[n].tile = e & 0x1FF; m[n].hf = e & 0x8000; m[n].vf = e & 0x4000;
        m[n].pal = mono ? (e & 0x2000) != 0 : rd(0x8C00 + s) & 0xF; m[n].on = ((e >> 11) & 3) != 0;
        n++;
    }
}

static void dump_plane(k2ge_read_fn rd, int which, bool mono, bool neg, long frame)
{
    uint32_t map = which == 1 ? 0x9000 : 0x9800, palbase = mono ? (which == 1 ? 0x8108 : 0x8110) : (which == 1 ? 0x8280 : 0x8300);
    uint64_t keys[1024]; bool fresh = false;
    for (int i = 0; i < 1024; i++) {
        uint16_t e = rd16(rd, map + i * 2u);
        keys[i] = blank(rd, e & 0x1FF) ? 0 : k2ge_tile_key(rd, e & 0x1FF, mono ? (e & 0x2000) != 0 : (e & 0x1E00) >> 9, palbase, mono, neg);
        if (keys[i] && set_add(s_pkeys, NULL, keys[i])) fresh = true;
    }
    if (!fresh) return;
    static uint32_t img[256 * 256];
    memset(img, 0, sizeof img);
    char p[1100];
    snprintf(p, sizeof p, "%s/chunks/%s_p%d_%06ld.txt", s_dir, s_run, which, frame);
    FILE *f = fopen(p, "w");
    for (int i = 0; i < 1024; i++) {
        uint16_t e = rd16(rd, map + i * 2u);
        uint8_t pal = mono ? (e & 0x2000) != 0 : (e & 0x1E00) >> 9;
        put_tile(img, 256, 256, (i & 31) * 8, (i >> 5) * 8, rd, e & 0x1FF, pal, palbase, mono, e & 0x8000, e & 0x4000);
        if (f && keys[i]) fprintf(f, "%016llx %d %d %d %d\n", (unsigned long long)keys[i], (i & 31) * 8, (i >> 5) * 8,
                                  (e & 0x8000) != 0, (e & 0x4000) != 0);
    }
    if (f) fclose(f);
    snprintf(p, sizeof p, "%s/chunks/%s_p%d_%06ld.png", s_dir, s_run, which, frame);
    ps_png_write_rgba(p, img, 256, 256);
}

void ngp_hd_dump_frame(const k2ge_frame *f, k2ge_read_fn rd, long frame)
{
    if (!s_seen) return;
    for (int y = 0; y < K2GE_H; y++)
        for (int l = 0; l < 3; l++)
            for (int x = 0; x < K2GE_W; x++) {
                const k2ge_px *p = l < 2 ? &f->plane[l][y][x] : &f->spr[y][x];
                if (!p->depth || !p->key) continue;
                Seen *s = seen_get(p->key, true);
                if (!s) continue;
                if (!s->frames) { s->tile = p->tile; s->pal = p->pal; s->first = frame; }
                s->where |= l == 2 ? 4 : f->plane_src[y][l] == 1 ? 1 : 2;
                if (s->last != frame || s->frames == 0) { s->frames++; s->last = frame; }
            }
    bool mono = rd(0x87E2) != 0, neg = rd(0x8012) & 0x80;
    dump_sprites(rd, mono, neg);
    if (frame % s_every == 0) { dump_plane(rd, 1, mono, neg, frame); dump_plane(rd, 2, mono, neg, frame); }
}

void ngp_hd_dump_done(void)
{
    if (!s_seen) return;
    char p[1100]; snprintf(p, sizeof p, "%s/tiles_%s.txt", s_dir, s_run);
    FILE *f = fopen(p, "w");
    if (f) {
        fprintf(f, "# key character palette where(S sprite, 1/2 scroll plane) frames first last\n");
        for (long i = 0; i < SEEN_CAP; i++) if (s_seen[i].key) {
            const Seen *s = &s_seen[i];
            fprintf(f, "%016llx %u %u %s%s%s %ld %ld %ld\n", (unsigned long long)s->key, s->tile, s->pal,
                    s->where & 4 ? "S" : "", s->where & 1 ? "1" : "", s->where & 2 ? "2" : "", s->frames, s->first, s->last);
        }
        fclose(f);
    }
    fprintf(stderr, "ngp_hd: %ld characters+palettes seen, %ld sprite images (%s)\n", s_nseen, s_nimgs, s_dir);
    free(s_seen); s_seen = NULL;
}

/* ------------------------------------------------------------------ the pack */
static int s_k;
static long s_count;
static uint64_t *s_keys; static const uint32_t **s_rep;   /* hash table: key -> its pixels */
static uint32_t *s_data;
static long s_cap;

int ngp_hd_scale(void) { return s_k; }

static const uint32_t *lookup(uint64_t key)
{
    if (!s_k || !key) return NULL;
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 40) & (size_t)(s_cap - 1);
    while (s_keys[h]) { if (s_keys[h] == key) return s_rep[h]; h = (h + 1) & (size_t)(s_cap - 1); }
    return NULL;
}

int ngp_hd_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint32_t hdr[4];
    if (fread(hdr, 4, 4, f) != 4 || memcmp(hdr, "NGHD", 4) || hdr[1] != 1 || hdr[2] < 1 || hdr[2] > 8) { fclose(f); return 0; }
    int k = (int)hdr[2]; long n = hdr[3], px = 64L * k * k;
    s_data = malloc((size_t)(n * px) * 4);
    for (s_cap = 1024; s_cap < n * 2; s_cap <<= 1) ;
    s_keys = calloc((size_t)s_cap, sizeof *s_keys); s_rep = calloc((size_t)s_cap, sizeof *s_rep);
    for (long i = 0; i < n; i++) {
        uint64_t key;
        if (fread(&key, 8, 1, f) != 1 || fread(s_data + i * px, 4, (size_t)px, f) != (size_t)px) { fclose(f); return 0; }
        size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 40) & (size_t)(s_cap - 1);
        while (s_keys[h]) h = (h + 1) & (size_t)(s_cap - 1);
        s_keys[h] = key; s_rep[h] = s_data + i * px;
    }
    fclose(f);
    s_k = k; s_count = n;
    fprintf(stderr, "ngp_hd: %s: %ld characters at %dx\n", path, n, k);
    return k;
}

static long s_st_drawn, s_st_rep, s_st_frames;
static void stats(void)
{
    if (s_st_frames) fprintf(stderr, "ngp_hd: %ld frames drawn with the pack: %.1f%% of the drawn plane/sprite pixels from replacements\n",
                             s_st_frames, s_st_drawn ? 100.0 * s_st_rep / s_st_drawn : 0.0);
}
long ngp_hd_compose(const k2ge_frame *f, uint32_t *out)
{
    if (!s_st_frames++) atexit(stats);
    int k = s_k, ow = K2GE_W * k;
    long replaced = 0;
    for (int y = 0; y < K2GE_H; y++)
        for (int x = 0; x < K2GE_W; x++) {
            uint32_t c = k2ge_toxrgb(f->bg[y][x]);
            for (int v = 0; v < k; v++) for (int u = 0; u < k; u++) out[(y * k + v) * ow + x * k + u] = c;
        }
    uint64_t last = 0; const uint32_t *rep = NULL;
    for (int d = 2; d <= 6; d++)
        for (int y = 0; y < K2GE_H; y++)
            for (int x = 0; x < K2GE_W; x++) {
                const k2ge_px *p = d == 3 ? &f->plane[0][y][x] : d == 5 ? &f->plane[1][y][x] : &f->spr[y][x];
                bool halo = !p->depth && p->hdepth == d && p->key;   /* a transparent pixel of a drawn character */
                if (p->depth != d && !halo) continue;
                if (p->key != last) { last = p->key; rep = lookup(p->key); }
                uint32_t *o = out + (y * k) * ow + x * k;
                if (halo && !rep) continue;
                if (!halo) { s_st_drawn++; s_st_rep += rep != NULL; }
                if (!rep) {
                    uint32_t c = k2ge_toxrgb(p->c);
                    for (int v = 0; v < k; v++) for (int u = 0; u < k; u++) o[v * ow + u] = c;
                    continue;
                }
                replaced++;
                bool hf = p->flags & K2GE_HFLIP, vf = p->flags & K2GE_VFLIP;
                for (int v = 0; v < k; v++)
                    for (int u = 0; u < k; u++) {
                        int uu = hf ? k - 1 - u : u, vv = vf ? k - 1 - v : v;
                        uint32_t s = rep[(p->ty * k + vv) * (8 * k) + p->tx * k + uu], a = s >> 24;
                        if (!a) continue;
                        if (a == 255) { o[v * ow + u] = s & 0xFFFFFF; continue; }
                        uint32_t dst = o[v * ow + u], r = 0;
                        for (int sh = 0; sh < 24; sh += 8)
                            r |= (((s >> sh & 0xFF) * a + (dst >> sh & 0xFF) * (255 - a) + 127) / 255) << sh;
                        o[v * ow + u] = r;
                    }
            }
    return replaced;
}
