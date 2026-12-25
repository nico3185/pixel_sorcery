/* ngp_rooms.h (ngp_view.c): THE ROOMS' MENUS IN A LARGER VIEW. Around the Pocket's screen are its own cells again, by what its edges look like:
 *  - a cell whose dots are the same all the way to the edge goes on (a colour, a band, a line across);
 *  - a line along the edge, a plain colour behind it: that colour, the frame stays one;
 *  - empty and filled cells in turn: chequers;
 *  - an edge with few of these: mirrored when it is the back plane's (a texture; it turns back before a panel laid under a picture), nothing
 *    in front (texts are never mirrored);
 *  - the few others of an edge: as their neighbours when these are alike; else mirrored at the sides, and above and below the nearest.
 * A plane whose whole map is drawn (the chequers that go by, the puzzle's board) is shown as it is. The Mega Drive's has the same rules. */
enum { RM_NONE = 0x10000, RM_UNEV, RM_MIRR, RM_CHEQ, RM_MAX = 80 };      /* in place of an entry: empty; an edge's cell that does not go on by itself; mirrored; chequers */
typedef struct {
    k2ge_read_fn rd; uint32_t vram; int cx, cy, w, h, L, T, W, H; bool back; int sol[4];
    int l[20], r[20], ml[20], mr[20];
} rm_t;
static void rm_px(const rm_t *s, int e, uint8_t o[8][8])     /* a cell's dots, turned as it is shown */
{
    for (int y = 0; y < 8; y++) {
        uint16_t b = e >= RM_NONE ? 0 : rd16(s->rd, 0xA000 + (e & 0x1FFu) * 16u + (unsigned)(e & 0x4000 ? 7 - y : y) * 2u);
        for (int x = 0; x < 8; x++) o[y][x] = (b >> (14 - 2 * (e & 0x8000 ? 7 - x : x))) & 3;
    }
}
static int rm_map(const rm_t *s, int c, int r) { return rd16(s->rd, s->vram + (uint32_t)((((r + s->cy) & 31) * 32 + ((c + s->cx) & 31)) * 2)) & ~0x2000; }
static int rm_plain(const rm_t *s, int e)                    /* one value: which; else -1 */
{
    uint8_t o[8][8]; rm_px(s, e, o);
    for (int i = 1; i < 64; i++) if (o[i >> 3][i & 7] != o[0][0]) return -1;
    return o[0][0];
}
static int rm_solid(rm_t *s, int v)
{
    if (s->sol[v] < 0) { s->sol[v] = RM_NONE; for (int n = 0; n < 512; n++) if (rm_plain(s, n) == v) { s->sol[v] = n; break; } }
    return s->sol[v];
}
static bool rm_alike(const rm_t *s, int a, int b)
{
    if (a == b) return true;
    if (a >= RM_NONE || b >= RM_NONE || ((a ^ b) & 0xDE00)) return false;
    for (unsigned i = 0; i < 16; i += 2) if (rd16(s->rd, 0xA000 + (a & 0x1FFu) * 16u + i) != rd16(s->rd, 0xA000 + (b & 0x1FFu) * 16u + i)) return false;
    return true;
}
/* a cell of an edge, side 0 left, 1 right, 2 above, 3 below: how it goes on. key: its outermost dots (at the sides) */
static int rm_on(rm_t *s, int e, int side, uint32_t *key, int *frames)
{
    uint8_t o[8][8]; int v; bool go = true, in = true, any = false; uint32_t k = 0;
    *key = 0; rm_px(s, e, o);
    for (int i = 0; i < 64; i++) any |= o[i >> 3][i & 7] != 0;
    if (!any) return RM_NONE;
    if (side < 2) {
        v = o[0][3];                                         /* (behind the line: the dots inside) */
        for (int y = 0; y < 8; y++) {
            for (int x = 1; x < 8; x++) go &= o[y][x] == o[y][0];
            in &= o[y][2] == v && o[y][3] == v && o[y][4] == v && o[y][5] == v;
            k = k << 2 | o[y][side ? 7 : 0];
        }
        if (k) *key = (uint32_t)(e & 0x1E00) << 16 | k;
    } else {
        v = o[2][0];
        for (int x = 0; x < 8; x++) {
            for (int y = 1; y < 8; y++) go &= o[y][x] == o[0][x];
            for (int y = 2; y < 6; y++) in &= o[y][x] == v;
        }
    }
    if (go) return e;
    if (v && in && rm_solid(s, v) != RM_NONE) { ++*frames; return (e & 0x1E00) | rm_solid(s, v); }
    return RM_UNEV;
}
/* an edge, its n cells e: f how each goes on; -> it is a frame's */
static bool rm_edge(rm_t *s, int side, const int *e, int n, int *f)
{
    uint32_t q[RM_MAX]; int known = 0, none = 0, frames = 0, turns = 0, first = RM_UNEV, all; bool one = true, frame;
    for (int i = 0; i < n; i++) {
        int t = f[i] = rm_on(s, e[i], side, &q[i], &frames);
        if (i && (t == RM_NONE) != (f[i - 1] == RM_NONE)) turns++;
        if (t == RM_UNEV) continue;
        known++; none += t == RM_NONE;
        if (first == RM_UNEV) first = t; else if (one && first != t && !rm_alike(s, first, t)) one = false;
    }
    one = one && known > 1; frame = frames * 2 > n || (one && frames);
    if (turns * 4 >= (n - 1) * 3) { all = RM_CHEQ; frame = false; }
    else if (one) all = first;
    else if (known * 2 < n) { all = s->back && none < 2 ? RM_MIRR : RM_NONE; frame = false; }
    else {
        for (int i = 0, j; i < n; i = j) {
            j = i + 1;
            if (f[i] != RM_UNEV) continue;
            while (j < n && f[j] == RM_UNEV) j++;
            int a = i ? f[i - 1] : RM_UNEV, b = j < n ? f[j] : RM_UNEV;
            for (int k = i; k < j; k++) {
                if (side > 1) f[k] = a != RM_UNEV && (b == RM_UNEV || k - i < (j - i + 1) >> 1) ? a : b;
                else if (a != RM_UNEV && ((b != RM_UNEV && rm_alike(s, a, b)) || q[k] == q[i - 1])) f[k] = a;
                else f[k] = b != RM_UNEV && q[k] == q[j] ? b : RM_MIRR;
            }
        }
        return frame;
    }
    for (int i = 0; i < n; i++) f[i] = all;
    return frame;
}
/* where a mirror of n cells from an edge in turns back: three plain ones alike */
static int rm_turn(const rm_t *s, const int *e, int st, int n)
{
    for (int d = 1; d < n - 1; d++) { const int *q = e + d * st; if (q[0] == q[st] && q[0] == q[2 * st] && q[0] < RM_NONE && rm_plain(s, q[0]) > 0) return d; }
    return n;
}
static int rm_src(int j, int m, bool *turned) { j %= 2 * m; *turned = j < m; return j < m ? j : 2 * m - 1 - j; }
/* one of the Pocket's rows with what is beside it: W cells */
static void rm_row(const rm_t *s, int *e, int r)
{
    int o = r + 1 < s->h ? r + 1 : r - 1;
    for (int i = 0; i < s->w; i++) e[s->L + i] = rm_map(s, i, r);
    for (int side = 0; side < 2; side++) {
        int f = side ? s->r[r] : s->l[r], m = side ? s->mr[r] : s->ml[r], n = side ? s->W - s->L - s->w : s->L, in = side ? s->L + s->w - 1 : s->L, d = side ? 1 : -1;
        for (int j = 0; j < n; j++) {
            int *t = &e[in + d * (j + 1)]; bool turned;
            if (f == RM_MIRR) { int q = e[in - d * rm_src(j, m, &turned)]; *t = q >= RM_NONE || !turned ? q : q ^ 0x8000; }
            else if (f == RM_CHEQ) *t = j & 1 ? e[in] : rm_map(s, side ? s->w - 1 : 0, o);
            else *t = f;
        }
    }
}
/* plane p's cells of the whole view, H rows of W, the screen's first at L, T */
static void rm_fill(rm_t *s, int (*g)[RM_MAX])
{
    int e[RM_MAX], f[2][RM_MAX], m[2][RM_MAX]; bool fr[2], fl, fg;
    for (int i = 0; i < 4; i++) s->sol[i] = -1;
    for (int d = 0; d < 2; d++) { for (int i = 0; i < s->w; i++) e[i] = rm_map(s, i, d ? s->h - 1 : 0); fr[d] = rm_edge(s, 2 + d, e, s->w, f[d]); }
    for (int i = 0; i < s->h; i++) e[i] = rm_map(s, 0, i);
    fl = rm_edge(s, 0, e, s->h, s->l);
    for (int i = 0; i < s->h; i++) e[i] = rm_map(s, s->w - 1, i);
    fg = rm_edge(s, 1, e, s->h, s->r);
    if (fr[0]) { s->l[0] = s->l[1]; s->r[0] = s->r[1]; }         /* a frame's corners: as beside them */
    if (fr[1]) { s->l[s->h - 1] = s->l[s->h - 2]; s->r[s->h - 1] = s->r[s->h - 2]; }
    for (int i = 0; i < s->h; i++) { for (int c = 0; c < s->w; c++) e[c] = rm_map(s, c, i); s->ml[i] = rm_turn(s, e, 1, 10); s->mr[i] = rm_turn(s, e + s->w - 1, -1, 10); }
    for (int r = 0; r < s->h; r++) rm_row(s, g[s->T + r], r);
    for (int d = 0; d < 2; d++) {
        int in = s->T + (d ? s->h - 1 : 0), st = d ? -1 : 1, n = d ? s->H - s->T - s->h : s->T;
        rm_edge(s, 2 + d, g[in], s->W, f[d]);
        if (fl) f[d][s->L] = f[d][s->L + 1];
        if (fg) f[d][s->L - 1 + s->w] = f[d][s->L - 2 + s->w];
        for (int c = 0; c < s->W; c++) { int a[10]; for (int k = 0; k < 10; k++) a[k] = g[in + st * k][c]; m[d][c] = rm_turn(s, a, 1, 8); }
        for (int j = 0; j < n; j++) for (int c = 0; c < s->W; c++) {
            int *t = &g[in - st * (j + 1)][c], v = f[d][c]; bool turned;
            if (v == RM_CHEQ) *t = g[in][j & 1 ? c : c < s->W - 1 ? c + 1 : c - 1];
            else if (v == RM_MIRR) { int q = g[in + st * rm_src(j, m[d][c], &turned)][c]; *t = q >= RM_NONE || !turned ? q : q ^ 0x4000; }
            else *t = v;
        }
    }
}
/* the room's picture, or not one's. task: scene()'s, the rooms' own unless a level is behind it; so: the planes' scroll registers */
typedef struct { int kind; uint8_t x, y; } rmv_t;            /* 0 none, 1 the window is shut, 2 its map as it is, 5 by its edges */
static rmv_t s_rmv[2]; static bool s_rmb;                    /* plane 1, plane 2; the puzzle's board: its map once */
static bool rm_scene(uint32_t task, const uint8_t so[4], bool open)
{
    bool was = s_rmv[0].kind != 0;
    if (task == 0x20018D && was) { for (int p = 0; p < 2; p++) { s_rmv[p].x = so[p * 2]; s_rmv[p].y = so[p * 2 + 1]; } return true; }      /* (a fade: what is shown stays) */
    if (task != 0x3D68EB) { s_rmv[0].kind = s_rmv[1].kind = 0; s_rmb = false; return false; }
    if (!open) { s_rmv[0].kind = s_rmv[1].kind = 1; s_rmb = false; return true; }
    rmv_t v[2] = { { 5, so[0], so[1] }, { 5, so[2], so[3] } }; bool brd = false;
    if ((uint8_t)(so[2] + so[3]) == 96 && (so[3] || s_rmv[1].kind == 2)) v[1].kind = 2;      /* the chequers go by, from 0, 96 on */
    else if (so[0] == so[2] && !(so[1] | so[3]) && (so[0] == 80 || s_rmb || (s_rmv[0].kind == 5 && so[0] != s_rmv[0].x))) { brd = true; v[0].kind = v[1].kind = 2; }      /* the puzzle's board, 80 dots along, and as it slides */
    s_rmv[0] = v[0]; s_rmv[1] = v[1]; s_rmb = brd;
    return true;
}
/* plane p (1, 2) around the screen, into L: colour | depth << 12 */
static void rm_paint(k2ge_read_fn rd, int p, bool back, uint16_t pal[16][4], uint16_t *L, int depth, int vw, int vh, int ex, int ey)
{
    static int g[RM_MAX][RM_MAX]; const rmv_t *v = &s_rmv[p - 1]; int fx = v->x & 7, fy = v->y & 7;
    rm_t s = { .rd = rd, .vram = p == 1 ? 0x9000 : 0x9800, .cx = v->x >> 3, .cy = v->y >> 3, .w = fx ? 21 : 20, .h = fy ? 20 : 19, .back = back, .L = (ex + 7) >> 3, .T = (ey + 7) >> 3 };
    s.W = s.L + s.w + ((vw - ex - K2GE_W + fx + 7) >> 3); s.H = s.T + s.h + ((vh - ey - K2GE_H + fy + 7) >> 3);
    if (s.W > RM_MAX || s.H > RM_MAX) return;
    if (v->kind == 5) rm_fill(&s, g);
    else for (int r = 0; r < s.H; r++) for (int c = 0; c < s.W; c++) {
        int mc = c - s.L + s.cx, mr = r - s.T + s.cy;
        g[r][c] = s_rmb && (mc < 0 || mc > 31 || mr < 0 || mr > 18) ? RM_NONE : rm_map(&s, c - s.L, r - s.T);
    }
    for (int r = 0; r < s.H; r++) for (int c = 0; c < s.W; c++) {
        if (g[r][c] >= RM_NONE) continue;
        uint8_t o[8][8]; int x0 = ex - fx + (c - s.L) * 8, y0 = ey - fy + (r - s.T) * 8; const uint16_t *pc = pal[(g[r][c] >> 9) & 15];
        rm_px(&s, g[r][c], o);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++)
            if (o[y][x] && x0 + x >= 0 && x0 + x < vw && y0 + y >= 0 && y0 + y < vh) L[(y0 + y) * vw + x0 + x] = (uint16_t)(pc[o[y][x]] | depth << 12);
    }
}
