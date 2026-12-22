/* ps_upscale.c - pixel-art upscalers on the CPU (own implementations, no third-party code).
 *
 *   PS_UP_XBR  edge-directed, in the manner of xBR / xBRZ: for every 2x2 block of source pixels the two diagonals
 *              are weighed (YCbCr colour distances over a 4x4 neighbourhood, the centre diagonal counted 4 times),
 *              the corner across the stronger edge is marked for blending (dominant when 3.6x stronger); each pixel
 *              then blends its marked corners towards the nearer neighbour colour along a diagonal, a shallow
 *              (2:1) or steep (1:2) line, both, or only a rounded corner, guarded the way xBRZ does (no second
 *              blend for an isolated pixel, none for L shapes). The sub-pixel weights are not tables per factor:
 *              each output pixel's coverage by the line's region is measured (16x16 samples), so any factor 2-6.
 *   PS_UP_EPX  Scale2x / Scale3x (the EPX rule: a corner takes a neighbour's colour where two neighbours meeting
 *              there agree and the other two do not): crisp, no new colours; 4x = 2x twice, 6x = 3x then 2x,
 *              5x = 4x (the presenter scales the rest).
 *
 * Pixels are 0xAARRGGBB. Frames (alpha = false): the top byte is ignored and written 0. Layers (alpha = true, the
 * per-layer upscaling): alpha 0 is transparent, colours premultiplied; a transparent and an opaque pixel are never
 * "similar", and blends mix the premultiplied values, so edges against transparency come out partly transparent.
 */
#include "ps_upscale.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ colour distance */
static int s_alpha;                          /* the image has transparency */
static float dist(uint32_t a, uint32_t b)
{
    if (s_alpha) {
        int ta = (a >> 24) == 0, tb = (b >> 24) == 0;
        if (ta || tb) return ta == tb ? 0.0f : 1000.0f;
    }
    if (((a ^ b) & 0xFFFFFF) == 0) return 0.0f;
    float r = (float)((int)(a >> 16 & 0xFF) - (int)(b >> 16 & 0xFF));
    float g = (float)((int)(a >> 8 & 0xFF) - (int)(b >> 8 & 0xFF));
    float bl = (float)((int)(a & 0xFF) - (int)(b & 0xFF));
    const float kb = 0.0593f, kr = 0.2627f, kg = 1 - kb - kr;   /* ITU-R BT.2020 */
    float y = kr * r + kg * g + kb * bl;
    float cb = 0.5f / (1 - kb) * (bl - y), cr = 0.5f / (1 - kr) * (r - y);
    return sqrtf(y * y + cb * cb + cr * cr);
}
static int same(uint32_t a, uint32_t b)
{
    if (s_alpha) return a == b || ((a >> 24) == 0 && (b >> 24) == 0);
    return ((a ^ b) & 0xFFFFFF) == 0;
}
static int near_eq(uint32_t a, uint32_t b) { return dist(a, b) < 30.0f; }

/* ------------------------------------------------------------------ sub-pixel coverage */
enum { P_DIAG, P_SHALLOW, P_STEEP, P_BOTH, P_CORNER, P_N };
static float *s_cov[7][P_N];                 /* [factor][pattern]: k*k weights, for the bottom-right corner */
static int inside(int p, float x, float y)   /* x, y in the source pixel, 0..1, y down */
{
    switch (p) {
    case P_DIAG: return x + y > 1.5f;                          /* through (1, .5) and (.5, 1) */
    case P_SHALLOW: return y > 1.0f - x * 0.5f;               /* through (0, 1) and (1, .5) */
    case P_STEEP: return x > 1.0f - y * 0.5f;                 /* through (1, 0) and (.5, 1) */
    case P_BOTH: return y > 1.0f - x * 0.5f || x > 1.0f - y * 0.5f;
    default: return x > 0.5f && y > 0.5f && (x - 0.5f) * (x - 0.5f) + (y - 0.5f) * (y - 0.5f) > 0.25f;  /* rounded */
    }
}
static const float *coverage(int k, int p)
{
    if (!s_cov[k][p]) {
        float *t = malloc(sizeof(float) * (size_t)(k * k));
        enum { S = 16 };
        for (int j = 0; j < k; j++)
            for (int i = 0; i < k; i++) {
                int n = 0;
                for (int sy = 0; sy < S; sy++)
                    for (int sx = 0; sx < S; sx++)
                        n += inside(p, (i + (sx + 0.5f) / S) / k, (j + (sy + 0.5f) / S) / k);
                t[j * k + i] = (float)n / (S * S);
            }
        s_cov[k][p] = t;
    }
    return s_cov[k][p];
}

static uint32_t mix(uint32_t d, uint32_t s, float a)
{
    if (a <= 0.0f) return d;
    if (a >= 1.0f) return s;
    uint32_t o = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        float v = (float)(d >> sh & 0xFF) * (1 - a) + (float)(s >> sh & 0xFF) * a;
        o |= (uint32_t)(v + 0.5f) << sh;
    }
    return o;
}

/* ------------------------------------------------------------------ xBR-style */
enum { B_NONE, B_NORMAL, B_DOMINANT };
/* corner indices: 0 bottom-right, 1 bottom-left, 2 top-left, 3 top-right; offsets (dx, dy) */
static const int k_cx[4] = { 1, -1, -1, 1 }, k_cy[4] = { 1, 1, -1, -1 };
static int corner_of(int dx, int dy) { return dy > 0 ? (dx > 0 ? 0 : 1) : (dx > 0 ? 3 : 2); }
static void rot(int r, int *dx, int *dy) { for (int i = 0; i < r; i++) { int t = *dx; *dx = -*dy; *dy = t; } }

static void xbr(const uint32_t *src, int w, int h, int k, uint32_t *dst)
{
#define P(x, y) src[((y) < 0 ? 0 : (y) >= h ? h - 1 : (y)) * w + ((x) < 0 ? 0 : (x) >= w ? w - 1 : (x))]
    uint8_t *bl = calloc((size_t)(w * h), 4);           /* per pixel, per corner: B_* */
    for (int y = -1; y < h; y++)
        for (int x = -1; x < w; x++) {
            /* the 2x2 square f g / j k with top-left (x, y), in its 4x4 neighbourhood a..p */
            uint32_t b = P(x, y - 1), c = P(x + 1, y - 1), e = P(x - 1, y), f = P(x, y), g = P(x + 1, y),
                     hh = P(x + 2, y), i = P(x - 1, y + 1), j = P(x, y + 1), kk = P(x + 1, y + 1), l = P(x + 2, y + 1),
                     n = P(x, y + 2), o = P(x + 1, y + 2);
            if ((same(f, g) && same(j, kk)) || (same(f, j) && same(g, kk))) continue;
            float jg = dist(i, f) + dist(f, c) + dist(n, kk) + dist(kk, hh) + 4 * dist(j, g);
            float fk = dist(e, j) + dist(j, o) + dist(b, g) + dist(g, l) + 4 * dist(f, kk);
#define SET(px, py, cn, v) do { if ((px) >= 0 && (px) < w && (py) >= 0 && (py) < h) bl[((py) * w + (px)) * 4 + (cn)] = (uint8_t)(v); } while (0)
            if (jg < fk) {
                int dom = 3.6f * jg < fk ? B_DOMINANT : B_NORMAL;
                if (!same(f, g) && !same(f, j)) SET(x, y, 0, dom);              /* f: bottom-right */
                if (!same(kk, j) && !same(kk, g)) SET(x + 1, y + 1, 2, dom);   /* k: top-left */
            } else if (fk < jg) {
                int dom = 3.6f * fk < jg ? B_DOMINANT : B_NORMAL;
                if (!same(j, f) && !same(j, kk)) SET(x, y + 1, 3, dom);         /* j: top-right */
                if (!same(g, f) && !same(g, kk)) SET(x + 1, y, 1, dom);         /* g: bottom-left */
            }
#undef SET
        }
    int ow = w * k;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t ce = P(x, y);
            uint32_t *out = dst + (size_t)y * k * ow + (size_t)x * k;
            for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) out[j * ow + i] = ce;
            const uint8_t *cb = bl + (y * w + x) * 4;
            if (!(cb[0] | cb[1] | cb[2] | cb[3])) continue;
            for (int r = 0; r < 4; r++) {
                /* the frame rotated r quarter turns: its bottom-right corner is the pixel's corner rc */
                int dx = 1, dy = 1; rot(r, &dx, &dy);
                int rc = corner_of(dx, dy);
                if (cb[rc] < B_NORMAL) continue;
#define N(ax, ay) (__extension__({ int _x = (ax), _y = (ay); rot(r, &_x, &_y); P(x + _x, y + _y); }))
                uint32_t vb = N(0, -1), vc = N(1, -1), vd = N(-1, 0), vf = N(1, 0), vg = N(-1, 1), vh = N(0, 1), vi = N(1, 1);
#undef N
                int tx = 1, ty = -1; rot(r, &tx, &ty); int c_tr = corner_of(tx, ty);
                int lx = -1, ly = 1; rot(r, &lx, &ly); int c_bl = corner_of(lx, ly);
                int line;
                if (cb[rc] >= B_DOMINANT) line = 1;
                else if (cb[c_tr] != B_NONE && !near_eq(ce, vg)) line = 0;      /* an isolated pixel: one blend */
                else if (cb[c_bl] != B_NONE && !near_eq(ce, vc)) line = 0;
                else if (!near_eq(ce, vi) && near_eq(vg, vh) && near_eq(vh, vi) && near_eq(vi, vf) && near_eq(vf, vc)) line = 0;   /* L */
                else line = 1;
                uint32_t px = dist(ce, vf) <= dist(ce, vh) ? vf : vh;
                int pat = P_CORNER;
                if (line) {
                    float fg = dist(vf, vg), hc = dist(vh, vc);
                    int shallow = 2.2f * fg <= hc && !same(ce, vg) && !same(vd, vg);
                    int steep = 2.2f * hc <= fg && !same(ce, vc) && !same(vb, vc);
                    pat = shallow && steep ? P_BOTH : shallow ? P_SHALLOW : steep ? P_STEEP : P_DIAG;
                }
                const float *t = coverage(k, pat);
                for (int j = 0; j < k; j++)
                    for (int i = 0; i < k; i++) {
                        float a = t[j * k + i];
                        if (a <= 0.0f) continue;
                        /* (i, j) in the rotated frame -> the output pixel: r times (x, y) -> (k-1-y, x) */
                        int X = i, Y = j;
                        for (int q = 0; q < r; q++) { int t2 = X; X = k - 1 - Y; Y = t2; }
                        out[Y * ow + X] = mix(out[Y * ow + X], px, a);
                    }
            }
        }
    free(bl);
#undef P
}

/* ------------------------------------------------------------------ EPX: Scale2x / Scale3x */
static void epx2(const uint32_t *s, int w, int h, uint32_t *d)
{
#define Q(x, y) s[((y) < 0 ? 0 : (y) >= h ? h - 1 : (y)) * w + ((x) < 0 ? 0 : (x) >= w ? w - 1 : (x))]
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t B = Q(x, y - 1), D = Q(x - 1, y), E = Q(x, y), F = Q(x + 1, y), H = Q(x, y + 1);
            uint32_t *o = d + (size_t)(y * 2) * (w * 2) + x * 2;
            if (!same(B, H) && !same(D, F)) {
                o[0] = same(D, B) ? D : E; o[1] = same(B, F) ? F : E;
                o[w * 2] = same(D, H) ? D : E; o[w * 2 + 1] = same(H, F) ? F : E;
            } else o[0] = o[1] = o[w * 2] = o[w * 2 + 1] = E;
        }
}
static void epx3(const uint32_t *s, int w, int h, uint32_t *d)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t A = Q(x - 1, y - 1), B = Q(x, y - 1), C = Q(x + 1, y - 1), D = Q(x - 1, y), E = Q(x, y),
                     F = Q(x + 1, y), G = Q(x - 1, y + 1), H = Q(x, y + 1), I = Q(x + 1, y + 1);
            uint32_t o[9];
            if (!same(B, H) && !same(D, F)) {
                o[0] = same(D, B) ? D : E;
                o[1] = (same(D, B) && !same(E, C)) || (same(B, F) && !same(E, A)) ? B : E;
                o[2] = same(B, F) ? F : E;
                o[3] = (same(D, B) && !same(E, G)) || (same(D, H) && !same(E, A)) ? D : E;
                o[4] = E;
                o[5] = (same(B, F) && !same(E, I)) || (same(H, F) && !same(E, C)) ? F : E;
                o[6] = same(D, H) ? D : E;
                o[7] = (same(D, H) && !same(E, I)) || (same(H, F) && !same(E, G)) ? H : E;
                o[8] = same(H, F) ? F : E;
            } else for (int i = 0; i < 9; i++) o[i] = E;
            uint32_t *p = d + (size_t)(y * 3) * (w * 3) + x * 3;
            for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) p[j * w * 3 + i] = o[j * 3 + i];
        }
#undef Q
}

int ps_upscale_factor(int method, int k)
{
    if (k < 1) k = 1;
    if (k > 6) k = 6;
    if (method == PS_UP_EPX && k == 5) return 4;
    return method == PS_UP_NONE ? 1 : k;
}

int ps_upscale(int method, const uint32_t *src, int w, int h, int k, uint32_t *dst, bool alpha)
{
    k = ps_upscale_factor(method, k);
    s_alpha = alpha;
    if (k == 1) { memcpy(dst, src, sizeof *src * (size_t)(w * h)); return 1; }
    if (method == PS_UP_XBR) xbr(src, w, h, k, dst);
    else if (method == PS_UP_EPX) {
        if (k == 2) epx2(src, w, h, dst);
        else if (k == 3) epx3(src, w, h, dst);
        else {                                  /* 4 = 2x2, 6 = 3x2 */
            uint32_t *t = malloc(sizeof *t * (size_t)(w * h * (k / 2) * (k / 2)));
            if (k == 4) epx2(src, w, h, t); else epx3(src, w, h, t);
            epx2(t, w * (k / 2), h * (k / 2), dst);
            free(t);
        }
    } else {                                    /* nearest */
        for (int y = 0; y < h * k; y++)
            for (int x = 0; x < w * k; x++) dst[(size_t)y * w * k + x] = src[(y / k) * w + x / k];
    }
    return k;
}
