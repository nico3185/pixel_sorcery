/* ngp_hdpack - an HD pack (hdpack.bin, ngp_hd.c) from a dump of the art a run showed (NGP_HD_DUMP).
 *
 *   ngp_hdpack <dump dir> <out hdpack.bin> [--scale K] [--method xbr|epx|nearest] [--upscaled DIR] [--export DIR]
 *              [--sheet sheet.png]
 *
 * Each assembly of the dump (sprites/s_HASH.png: a sprite chain; chunks/RUN_pN_FRAME.png: a whole scroll plane) is upscaled as a
 * picture - its characters in their context, so their edges join - with ps_upscale's transparency-aware mode
 * (default xbr, 4x); or, with --upscaled, read already upscaled from DIR (the same relative names: what an external
 * upscaler made of them, e.g. the opt-in AI path of hdpack.py), resized to K if its scale differs (and given the
 * original's transparency if it came back without an alpha channel). Then every
 * character placed in it ("key x y hflip vflip" in the .txt beside it) is cut out at its place, turned back to the
 * character data's orientation and kept - from the placement in the key's most frequent context (the same 8
 * neighbours, flips included), so the blends at its edges are the ones it usually has. --sheet: all replacements
 * side by side, to look at. --export DIR: the upscaled assemblies as PNGs (to retouch by hand, then --upscaled DIR).
 */
#include "ps_png.h"
#include "ps_upscale.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct { uint64_t key; uint32_t *px; } Rep;
static Rep *s_reps; static long s_n, s_cap;
static int s_k = 4, s_method = PS_UP_XBR;
static const char *s_updir, *s_export;

static uint64_t s_set[1 << 18];                       /* keys already given a replacement */
static bool have(uint64_t key)
{
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 40) & ((1 << 18) - 1);
    while (s_set[h]) { if (s_set[h] == key) return true; h = (h + 1) & ((1 << 18) - 1); }
    return false;
}
static void mark(uint64_t key)
{
    size_t h = (size_t)(key * 0x9E3779B97F4A7C15ull >> 40) & ((1 << 18) - 1);
    while (s_set[h]) h = (h + 1) & ((1 << 18) - 1);
    s_set[h] = key;
}

static uint32_t premul(uint32_t c) { uint32_t a = c >> 24; if (a == 255) return c; if (!a) return 0;
    return a << 24 | ((c >> 16 & 0xFF) * a / 255) << 16 | ((c >> 8 & 0xFF) * a / 255) << 8 | (c & 0xFF) * a / 255; }
static uint32_t unpremul(uint32_t c) { uint32_t a = c >> 24; if (a == 255 || !a) return a ? c : 0;
    uint32_t r = (c >> 16 & 0xFF) * 255 / a, g = (c >> 8 & 0xFF) * 255 / a, b = (c & 0xFF) * 255 / a;
    return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b); }

/* an assembly at s_k: computed, or the external upscaler's picture resized (nearest) to s_k */
static uint32_t *assembly(const char *dump, const char *rel, int *w, int *h)
{
    char p[2048]; snprintf(p, sizeof p, "%s/%s", dump, rel);
    int w1, h1; uint32_t *img = ps_png_read_rgba(p, &w1, &h1);
    if (!img) return NULL;
    *w = w1 * s_k; *h = h1 * s_k;
    uint32_t *out = malloc(sizeof *out * (size_t)(*w) * (size_t)(*h));
    if (s_updir) {
        char q[2048]; snprintf(q, sizeof q, "%s/%s", s_updir, rel);
        int wu, hu; uint32_t *up = ps_png_read_rgba(q, &wu, &hu);
        if (!up) { fprintf(stderr, "ngp_hdpack: no upscaled %s, skipped\n", q); free(img); free(out); return NULL; }
        for (int y = 0; y < *h; y++)
            for (int x = 0; x < *w; x++) out[y * *w + x] = up[(size_t)(y * hu / *h) * wu + x * wu / *w];
        free(up);
        /* an upscaler that dropped the alpha channel: the original's transparency, nearest */
        bool opaque = true;
        for (int i = 0; i < *w * *h && opaque; i++) opaque = (out[i] >> 24) == 255;
        if (opaque)
            for (int y = 0; y < *h; y++)
                for (int x = 0; x < *w; x++) if (!(img[(y / s_k) * w1 + x / s_k] >> 24)) out[y * *w + x] = 0;
    } else {
        for (int i = 0; i < w1 * h1; i++) img[i] = premul(img[i]);
        ps_upscale(s_method, img, w1, h1, s_k, out, true);
        for (int i = 0; i < *w * *h; i++) out[i] = unpremul(out[i]);
        if (s_export) {
            char q[2048]; snprintf(q, sizeof q, "%s", s_export); mkdir(q, 0755);
            snprintf(q, sizeof q, "%s/%s", s_export, rel); *strrchr(q, '/') = 0; mkdir(q, 0755);
            snprintf(q, sizeof q, "%s/%s", s_export, rel); ps_png_write_rgba(q, out, *w, *h);
        }
    }
    free(img);
    return out;
}

/* every placement of every assembly; per key the one kept is the one in its most frequent context (the same
 * neighbours all round, flips included): a character cut from an unusual neighbourhood would carry that
 * neighbourhood's blends into every place it is drawn */
typedef struct { uint64_t key, sig; int as, x, y; uint8_t hf, vf, keep; long idx; } Pl;
static Pl *s_pl; static long s_npl, s_cappl;
static char **s_as; static long s_nas, s_capas;

static int by_xy(const void *a, const void *b) { const Pl *p = a, *q = b; return p->y != q->y ? p->y - q->y : p->x - q->x; }
static void scan(const char *dump, const char *png)
{
    char txt[2048]; snprintf(txt, sizeof txt, "%s/%s", dump, png); strcpy(txt + strlen(txt) - 4, ".txt");
    FILE *f = fopen(txt, "r");
    if (!f) return;
    if (s_nas == s_capas) { s_capas = s_capas ? s_capas * 2 : 1024; s_as = realloc(s_as, sizeof *s_as * (size_t)s_capas); }
    s_as[s_nas] = strdup(png);
    long first = s_npl; char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned long long key; int x, y, hf, vf;
        if (sscanf(line, "%llx %d %d %d %d", &key, &x, &y, &hf, &vf) != 5) continue;
        if (s_npl == s_cappl) { s_cappl = s_cappl ? s_cappl * 2 : 65536; s_pl = realloc(s_pl, sizeof *s_pl * (size_t)s_cappl); }
        s_pl[s_npl++] = (Pl){ key, 0, (int)s_nas, x, y, (uint8_t)hf, (uint8_t)vf, 0, 0 };
    }
    fclose(f);
    long n = s_npl - first; Pl *p = s_pl + first;
    qsort(p, (size_t)n, sizeof *p, by_xy);
    for (long i = 0; i < n; i++) {                       /* the 8 neighbours' keys and flips, and its own flips */
        uint64_t h = 1469598103934665603ull ^ (uint64_t)(p[i].hf | p[i].vf << 1);
        for (int dy = -8; dy <= 8; dy += 8)
            for (int dx = -8; dx <= 8; dx += 8) {
                if (!dx && !dy) continue;
                Pl k = { 0 }; k.x = p[i].x + dx; k.y = p[i].y + dy;
                const Pl *q = bsearch(&k, p, (size_t)n, sizeof *p, by_xy);
                uint64_t v = q ? q->key ^ (uint64_t)(q->hf | q->vf << 1) << 62 : 0;
                h = (h ^ v) * 1099511628211ull; h ^= h >> 29;
            }
        p[i].sig = h;
    }
    s_nas++;
}

static int by_key_sig(const void *a, const void *b)
{
    const Pl *p = a, *q = b;
    if (p->key != q->key) return p->key < q->key ? -1 : 1;
    if (p->sig != q->sig) return p->sig < q->sig ? -1 : 1;
    return p->idx < q->idx ? -1 : p->idx > q->idx;
}
static int by_as(const void *a, const void *b) { const Pl *p = a, *q = b; return p->as != q->as ? p->as - q->as : (p->idx > q->idx) - (p->idx < q->idx); }

static void choose(void)
{
    for (long i = 0; i < s_npl; i++) s_pl[i].idx = i;
    qsort(s_pl, (size_t)s_npl, sizeof *s_pl, by_key_sig);
    for (long i = 0; i < s_npl; ) {
        long j = i, best = i, bestn = 0;
        while (j < s_npl && s_pl[j].key == s_pl[i].key) {
            long r = j; while (r < s_npl && s_pl[r].key == s_pl[j].key && s_pl[r].sig == s_pl[j].sig) r++;
            if (r - j > bestn) { bestn = r - j; best = j; }
            j = r;
        }
        s_pl[best].keep = 1;
        i = j;
    }
    qsort(s_pl, (size_t)s_npl, sizeof *s_pl, by_as);
}

static void cut_all(const char *dump)
{
    long kept = 0;
    for (long i = 0; i < s_npl; ) {
        long j = i; bool any = false;
        while (j < s_npl && s_pl[j].as == s_pl[i].as) any |= s_pl[j++].keep;
        if (any) {
            int w, h; uint32_t *img = assembly(dump, s_as[s_pl[i].as], &w, &h);
            for (long q = i; img && q < j; q++) {
                const Pl *pl = &s_pl[q];
                if (!pl->keep || have(pl->key)) continue;
                int t = 8 * s_k;
                uint32_t *px = malloc(sizeof *px * (size_t)(t * t));
                for (int v = 0; v < t; v++)
                    for (int u = 0; u < t; u++) {
                        int sx = pl->x * s_k + (pl->hf ? t - 1 - u : u), sy = pl->y * s_k + (pl->vf ? t - 1 - v : v);   /* the data's way */
                        px[v * t + u] = sx >= 0 && sy >= 0 && sx < w && sy < h ? img[sy * w + sx] : 0;
                    }
                if (s_n == s_cap) { s_cap = s_cap ? s_cap * 2 : 1024; s_reps = realloc(s_reps, sizeof *s_reps * (size_t)s_cap); }
                s_reps[s_n].key = pl->key; s_reps[s_n].px = px; s_n++; kept++; mark(pl->key);
            }
            free(img);
        }
        i = j;
    }
    fprintf(stderr, "ngp_hdpack: %ld assemblies, %ld placements, %ld characters\n", s_nas, s_npl, kept);
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void folder(const char *dump, const char *sub)
{
    char p[2048]; snprintf(p, sizeof p, "%s/%s", dump, sub);
    DIR *d = opendir(p); if (!d) return;
    char **names = NULL; long n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".png")) continue;
        if (n == cap) { cap = cap ? cap * 2 : 256; names = realloc(names, sizeof *names * (size_t)cap); }
        names[n] = malloc(strlen(sub) + l + 2); sprintf(names[n], "%s/%s", sub, e->d_name); n++;
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, by_name);
    for (long i = 0; i < n; i++) { scan(dump, names[i]); free(names[i]); }
    free(names);
}

static int by_key(const void *a, const void *b) { uint64_t x = ((const Rep *)a)->key, y = ((const Rep *)b)->key; return x < y ? -1 : x > y; }

int main(int argc, char **argv)
{
    const char *dump = NULL, *out = NULL, *sheet = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--scale") && i + 1 < argc) s_k = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--method") && i + 1 < argc) { i++; s_method = !strcmp(argv[i], "epx") ? PS_UP_EPX : !strcmp(argv[i], "nearest") ? PS_UP_NEAREST : PS_UP_XBR; }
        else if (!strcmp(argv[i], "--upscaled") && i + 1 < argc) s_updir = argv[++i];
        else if (!strcmp(argv[i], "--sheet") && i + 1 < argc) sheet = argv[++i];
        else if (!strcmp(argv[i], "--export") && i + 1 < argc) s_export = argv[++i];
        else if (!dump) dump = argv[i];
        else out = argv[i];
    }
    if (!dump || !out || s_k < 1 || s_k > 8) {
        fprintf(stderr, "usage: ngp_hdpack <dump dir> <out.bin> [--scale K] [--method xbr|epx|nearest] [--upscaled DIR] [--sheet file.png]\n");
        return 2;
    }
    if (!s_updir) s_k = ps_upscale_factor(s_method, s_k);
    folder(dump, "sprites");
    folder(dump, "chunks");
    choose();
    cut_all(dump);
    qsort(s_reps, (size_t)s_n, sizeof *s_reps, by_key);
    FILE *f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    uint32_t hdr[4] = { 0, 1, (uint32_t)s_k, (uint32_t)s_n }; memcpy(hdr, "NGHD", 4);
    fwrite(hdr, 4, 4, f);
    int t = 8 * s_k;
    for (long i = 0; i < s_n; i++) { fwrite(&s_reps[i].key, 8, 1, f); fwrite(s_reps[i].px, 4, (size_t)(t * t), f); }
    fclose(f);
    fprintf(stderr, "ngp_hdpack: %s: %ld characters at %dx%s\n", out, s_n, s_k, s_updir ? " (from the upscaled pictures)" : "");
    if (sheet && s_n) {
        int cols = 32, rows = (int)((s_n + cols - 1) / cols);
        uint32_t *sh = calloc((size_t)(cols * t * rows * t), 4);
        for (long i = 0; i < s_n; i++)
            for (int v = 0; v < t; v++)
                for (int u = 0; u < t; u++) sh[((i / cols) * t + v) * (cols * t) + (i % cols) * t + u] = s_reps[i].px[v * t + u];
        ps_png_write_rgba(sheet, sh, cols * t, rows * t);
        free(sh);
    }
    return 0;
}
