/* k2ge.c - PixelSorcery's own renderer of the K2GE, the Neo Geo Pocket Color's video chip, written from the
 * console's documentation; each layer is drawn to its own buffer (k2ge.h) and composited after, so the layers can
 * be upscaled or replaced one by one (ngp_front.c). It reads the chip's address space through a function, as the
 * CPU does - no emulator structure:
 *
 *   $8000 interrupt control     $8002-5 window origin (x, y) and size (w, h)    $8006 frame period (lines - 1)
 *   $8009 raster line           $8012 2D control (NEG bit 7, out-of-window colour bits 0-2)
 *   $8020-1 sprite offset (x, y)    $8030 plane priority (bit 7: scroll plane 1 behind plane 2)
 *   $8032-5 scroll plane 1 / 2 offsets (x, y)    $8100 / $8108 / $8110 mono palettes of the sprites / plane 1 /
 *         plane 2: two palettes of 4 registers each, shades 1-3 in the last three (3 bits)
 *   $8118 background colour (bits 7-6 = 10: on in mono; bits 0-2: the entry)    $87E2 mode (nonzero: mono)
 *   $8200 colour palettes: sprites 16 x 4, plane 1 16 x 4 ($8280), plane 2 16 x 4 ($8300), background 8 ($83E0),
 *         out-of-window 8 ($83F0), each 0x0BGR, 4 bits a channel
 *   $8800 sprites: 64 x (character + flags word, x, y): bit 15 H flip, 14 V flip, 13 mono palette, 12-11
 *         priority (0 hidden, 1 behind both planes, 2 between, 3 in front), 10 H chain, 9 V chain (position
 *         relative to the previous sprite), 8-0 character;  $8C00 their colour palette numbers
 *   $9000 / $9800 scroll planes 1 / 2: 32 x 32 entries (bit 15 H flip, 14 V flip, 13 mono palette, 12-9 colour
 *         palette, 8-0 character)    $A000 characters: 512 x 8 x 8, 2 bits a pixel, a row a little-endian word,
 *         the leftmost pixel in its top bits; 0 is transparent
 *
 * The chip latches the window, the offsets, the priority flag, the background colour and the 2D control at the
 * start of a line period (lines 0-150 and the last line of the frame, which is line 0's); the palettes, VRAM and the
 * mode are read as the line is drawn. Behaviour checked pixel for pixel against the reference core's renderer
 * (Mednafen's gfx.c) frame by frame: it is the reference here too - where the documents leave it open (a sprite
 * chained to the previous one's unscrolled position, the window clipping sprites, the colour mode's background
 * colour used whatever bits 7-6 say) the reference's behaviour is the one kept.
 */
#include "ngpc/k2ge.h"
#include <string.h>

/* latched at the line period's start */
static struct { uint8_t winx, winy, winw, winh, s1x, s1y, s2x, s2y, sprx, spry, swap, bgc, oowc, neg; } L;

void k2ge_reset(void) { memset(&L, 0, sizeof L); L.winw = L.winh = 0xFF; L.bgc = 7; }

static void latch(k2ge_read_fn rd)
{
    L.winx = rd(0x8002); L.winy = rd(0x8003); L.winw = rd(0x8004); L.winh = rd(0x8005);
    L.s1x = rd(0x8032); L.s1y = rd(0x8033); L.s2x = rd(0x8034); L.s2y = rd(0x8035);
    L.sprx = rd(0x8020); L.spry = rd(0x8021);
    L.swap = rd(0x8030) & 0x80;
    L.bgc = rd(0x8118);
    uint8_t c2 = rd(0x8012);
    L.oowc = c2 & 7; L.neg = c2 & 0x80;
}

static uint16_t rd16(k2ge_read_fn rd, uint32_t a) { return (uint16_t)(rd(a) | rd(a + 1) << 8); }
static bool s_keys;
void k2ge_set_keys(bool on) { s_keys = on; }
uint64_t k2ge_tile_key(k2ge_read_fn rd, uint16_t tile, uint8_t pal, uint32_t palbase, bool mono, bool neg)
{
    uint64_t h = 1469598103934665603ull;
#define H8(b) (h = (h ^ (uint8_t)(b)) * 1099511628211ull)
    for (int i = 0; i < 16; i++) H8(rd(0xA000 + tile * 16u + (unsigned)i));
    for (int v = 1; v <= 3; v++) {
        uint16_t c = mono ? rd(palbase + pal * 4u + (unsigned)v) & 7 : rd16(rd, palbase + pal * 8u + v * 2u) & 0xFFF;
        H8(c); H8(c >> 8);
    }
    H8((mono ? 1 : 0) | (neg ? 2 : 0));
#undef H8
    return h ? h : 1;
}
static uint16_t mono_shade(uint8_t v) { v &= 7; return (uint16_t)~(v << 1 | v << 5 | v << 9); }

/* one character row at screen column sx (wrapping at 256) into a layer line, inside the window's columns */
static void pattern(k2ge_px *dst, k2ge_read_fn rd, bool mono, uint8_t sx, uint16_t tile, uint8_t row, bool hflip,
                    bool vflip, uint8_t pal, uint32_t palbase, uint8_t depth, uint8_t spr, bool first_wins)
{
    uint16_t bits = rd16(rd, 0xA000 + tile * 16u + row * 2u);
    uint64_t key = 0;
    for (int p = 0; p < 8; p++) {
        int X = (sx + p) & 0xFF;
        if (X < L.winx || X >= L.winx + L.winw || X >= K2GE_W) continue;
        int col = hflip ? 7 - p : p;
        uint8_t v = (bits >> (14 - 2 * col)) & 3;
        k2ge_px *o = &dst[X];
        if (!v) {                                           /* transparent: noted for HD packs only */
            if (s_keys && !o->depth && o->hdepth < depth) {
                if (!key) key = k2ge_tile_key(rd, tile, pal, palbase, mono, L.neg);
                o->hdepth = depth; o->key = key; o->tx = (uint8_t)col; o->ty = row;
                o->flags = (uint8_t)((hflip ? K2GE_HFLIP : 0) | (vflip ? K2GE_VFLIP : 0) | (mono ? K2GE_MONO : 0));
            }
            continue;
        }
        if (first_wins && o->depth >= depth) continue;      /* sprites: a later one shows only above */
        uint16_t c;
        if (mono) c = mono_shade(rd(palbase + pal * 4u + v));      /* 4 registers a palette, the first unused */
        else c = rd16(rd, palbase + pal * 8u + v * 2u);
        if (L.neg) c = (uint16_t)~c;
        o->c = c & 0xFFF; o->depth = depth; o->pal = pal; o->tile = tile; o->tx = (uint8_t)col; o->ty = row;
        o->flags = (uint8_t)((hflip ? K2GE_HFLIP : 0) | (vflip ? K2GE_VFLIP : 0) | (mono ? K2GE_MONO : 0));
        o->spr = spr;
        if (s_keys && !key) key = k2ge_tile_key(rd, tile, pal, palbase, mono, L.neg);
        o->key = key;
    }
}

static void plane(k2ge_px *dst, k2ge_read_fn rd, bool mono, int which, int line, uint8_t depth)
{
    uint8_t sx = which == 1 ? L.s1x : L.s2x, sy = which == 1 ? L.s1y : L.s2y;
    uint8_t y = (uint8_t)(line + sy), row = y & 7;
    uint32_t map = which == 1 ? 0x9000 : 0x9800;
    for (int i = 0; i < 32; i++) {
        uint16_t e = rd16(rd, map + ((i + (y >> 3) * 32u) << 1));
        bool vf = e & 0x4000;
        pattern(dst, rd, mono, (uint8_t)((i << 3) - sx), e & 0x1FF, vf ? 7 - row : row, e & 0x8000, vf,
                mono ? (e & 0x2000) != 0 : (e & 0x1E00) >> 9,
                mono ? (which == 1 ? 0x8108 : 0x8110) : (which == 1 ? 0x8280 : 0x8300), depth, 0, false);
    }
}

void k2ge_line(k2ge_frame *f, int line, k2ge_read_fn rd)
{
    if (line < K2GE_H - 1 || line == rd(0x8006)) latch(rd);
    if (line >= K2GE_H) return;
    bool mono = rd(0x87E2) != 0;
    uint16_t out;
    if (mono) out = mono_shade(L.oowc);
    else out = rd16(rd, 0x83F0 + L.oowc * 2u);
    if (L.neg) out = (uint16_t)~out;
    out &= 0xFFF;
    memset(f->plane[0][line], 0, sizeof f->plane[0][line]);
    memset(f->plane[1][line], 0, sizeof f->plane[1][line]);
    memset(f->spr[line], 0, sizeof f->spr[line]);
    for (int x = 0; x < K2GE_W; x++) f->bg[line][x] = out;
    bool inside = line >= L.winy && line < L.winy + L.winh;
    f->drawn[line] = inside;
    f->plane_src[line][0] = L.swap ? 1 : 2; f->plane_src[line][1] = L.swap ? 2 : 1;
    if (!inside) return;
    uint16_t bg;
    if (mono) bg = (L.bgc & 0xC0) == 0x80 ? mono_shade(L.bgc) : 0x0FFF;
    else bg = rd16(rd, 0x83E0 + (L.bgc & 7) * 2u);
    if (L.neg) bg = (uint16_t)~bg;
    bg &= 0xFFF;
    int x1 = L.winx + L.winw < K2GE_W ? L.winx + L.winw : K2GE_W;
    for (int x = L.winx; x < x1; x++) f->bg[line][x] = bg;
    plane(f->plane[0][line], rd, mono, f->plane_src[line][0], line, 3);
    plane(f->plane[1][line], rd, mono, f->plane_src[line][1], line, 5);
    /* sprites: positions (chained ones relative to the previous sprite's) before the offset is added */
    int lx = 0, ly = 0;
    for (int s = 0; s < 64; s++) {
        uint16_t e = rd16(rd, 0x8800 + s * 4u);
        uint8_t sx = rd(0x8802 + s * 4u), sy = rd(0x8803 + s * 4u);
        int x = sx, y = sy;
        if (e & 0x0400) x = lx + sx;
        if (e & 0x0200) y = ly + sy;
        lx = x; ly = y;
        int pri = (e >> 11) & 3;
        if (!pri) continue;
        x += L.sprx; y += L.spry;
        x = (x > 248 && x < 256) ? x - 256 : (x & 0xFF);
        y = (y > 248 && y < 256) ? y - 256 : (y & 0xFF);
        if (line < y || line > y + 7) continue;
        int row = (line - y) & 7;
        bool vf = e & 0x4000;
        pattern(f->spr[line], rd, mono, (uint8_t)x, e & 0x1FF, vf ? 7 - row : row, e & 0x8000, vf,
                mono ? (e & 0x2000) != 0 : rd(0x8C00 + s) & 0xF, mono ? 0x8100 : 0x8200, (uint8_t)(pri << 1),
                (uint8_t)s, true);
    }
}

void k2ge_compose(const k2ge_frame *f, uint16_t *out)
{
    for (int y = 0; y < K2GE_H; y++)
        for (int x = 0; x < K2GE_W; x++) {
            uint16_t c = f->bg[y][x]; int d = 0;
            const k2ge_px *a = &f->plane[0][y][x], *b = &f->plane[1][y][x], *s = &f->spr[y][x];
            if (a->depth > d) { d = a->depth; c = a->c; }
            if (b->depth > d) { d = b->depth; c = b->c; }
            if (s->depth > d) { d = s->depth; c = s->c; }
            out[y * K2GE_W + x] = c;
        }
}

uint16_t k2ge_to565(uint16_t c)
{
    int r = (c & 0xF) * 17, g = (c >> 4 & 0xF) * 17, b = (c >> 8 & 0xF) * 17;
    return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}
uint32_t k2ge_toxrgb(uint16_t c)
{
    uint32_t r = (c & 0xF) * 17, g = (c >> 4 & 0xF) * 17, b = (c >> 8 & 0xF) * 17;
    return r << 16 | g << 8 | b;
}
