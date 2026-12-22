/* k2ge.h - PixelSorcery's own K2GE renderer (Neo Geo Pocket / Color video chip), drawing each layer to its own
 * buffer (k2ge.c). */
#ifndef NGPC_K2GE_H
#define NGPC_K2GE_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { K2GE_W = 160, K2GE_H = 152 };

/* one pixel of a layer: what the chip drew there and where it came from (the HD pack's key) */
typedef struct {
    uint16_t c;        /* colour, 12 bits as the chip outputs it (0x0BGR; NEG applied) */
    uint8_t depth;     /* 0 transparent; scroll planes 3 (back) / 5 (front), sprites 2 / 4 / 6 (priority 1-3) */
    uint8_t pal;       /* palette: colour mode 0-15; mono mode 0 / 1 (the upper half) */
    uint16_t tile;     /* character 0-511 */
    uint8_t tx, ty;    /* the pixel inside the character's data (flips applied: the data's own column / row) */
    uint8_t flags;     /* K2GE_HFLIP | K2GE_VFLIP | K2GE_MONO; the sprite's index below */
    uint8_t spr;       /* sprite layer: the sprite (0-63) */
    uint8_t hdepth;    /* with k2ge_set_keys, on a transparent pixel (depth 0) of a drawn character: its depth, and
                        * key / tx / ty / flags describe it (an HD replacement may draw there: its smoothed edge) */
    uint64_t key;      /* with k2ge_set_keys: the character's 8x8 pixels + its 3 colours (k2ge_tile_key), 0 otherwise */
} k2ge_px;
enum { K2GE_HFLIP = 1, K2GE_VFLIP = 2, K2GE_MONO = 4 };

/* a frame, layer by layer: the back and front scroll planes (in drawing order: which scroll plane each one is
 * depends on the priority flag, see plane_src), the sprites (per pixel the one shown: highest priority, then the
 * lowest index), the background (inside the window: the background colour; outside: the out-of-window colour) */
typedef struct {
    k2ge_px plane[2][K2GE_H][K2GE_W];
    k2ge_px spr[K2GE_H][K2GE_W];
    uint16_t bg[K2GE_H][K2GE_W];
    uint8_t plane_src[K2GE_H][2];      /* 1 or 2: scroll plane 1 / 2 drawn as the back / front plane */
    uint8_t drawn[K2GE_H];             /* the line was drawn (inside the window's vertical range) */
} k2ge_frame;

/* the chip's address space $8000-$BFFF as the CPU reads it (registers, palettes, sprite and scroll VRAM, characters) */
typedef uint8_t (*k2ge_read_fn)(uint32_t addr);

/* a scanline period starts (line 0-198, as the chip's raster counter): the registers the chip latches at that
 * point (scroll offsets, window, sprite offset, plane priority, background colour, 2D control) are taken, and a
 * visible line (< 152) is drawn into f */
void k2ge_line(k2ge_frame *f, int line, k2ge_read_fn rd);
/* the layers composited as the chip outputs them: 12-bit colours, 160x152 */
void k2ge_compose(const k2ge_frame *f, uint16_t *out);
/* 12-bit chip colour -> RGB565 (the reference core's surface format), XRGB8888 */
uint16_t k2ge_to565(uint16_t c);
uint32_t k2ge_toxrgb(uint16_t c);
void k2ge_reset(void);
/* HD packs: each drawn pixel's key - a hash of its character's 16 bytes and the palette's three colours (colour
 * entries, or mono shades) and the mode/NEG bits, as read when the line is drawn. Off by default (cost). */
void k2ge_set_keys(bool on);
/* palbase: $8200 / $8280 / $8300 (colour sprites / plane 1 / plane 2) or $8100 / $8108 / $8110 (mono) */
uint64_t k2ge_tile_key(k2ge_read_fn rd, uint16_t tile, uint8_t pal, uint32_t palbase, bool mono, bool neg);
#ifdef __cplusplus
}
#endif
#endif
