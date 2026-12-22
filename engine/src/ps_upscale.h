/* ps_upscale.h - pixel-art upscalers on the CPU (ps_upscale.c). */
#ifndef PS_UPSCALE_H
#define PS_UPSCALE_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { PS_UP_NONE, PS_UP_XBR, PS_UP_EPX, PS_UP_NEAREST };
/* the factor a method gives for a wanted one (2..6): EPX has no 5x (4x) */
int ps_upscale_factor(int method, int k);
/* src (w x h, 0xAARRGGBB) into dst (k'w x k'h, k' = ps_upscale_factor), returns k'. alpha: the image has
 * transparency (alpha 0 = transparent, colours premultiplied), else the top byte is ignored */
int ps_upscale(int method, const uint32_t *src, int w, int h, int k, uint32_t *dst, bool alpha);
#ifdef __cplusplus
}
#endif
#endif
