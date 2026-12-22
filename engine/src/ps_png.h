/* Minimal PNG writer (RGB, zlib) for debug dumps. */
#ifndef PS_PNG_H
#define PS_PNG_H
#include <stdbool.h>
#include <stdint.h>
/* `xrgb`: width*height XRGB8888 pixels, row stride = width. */
bool ps_png_write(const char *path, const uint8_t *xrgb, int width, int height);
/* Same pixels as a 32-bit BMP (the launcher's cartridge labels: SDL_LoadBMP reads it). */
bool ps_bmp_write(const char *path, const uint8_t *xrgb, int width, int height);
/* RGBA (0xAARRGGBB, straight alpha) out / in; the reader takes 8-bit non-interlaced PNGs of any colour type and
 * returns malloc'd pixels, NULL if it cannot */
bool ps_png_write_rgba(const char *path, const uint32_t *argb, int width, int height);
uint32_t *ps_png_read_rgba(const char *path, int *width, int *height);
#endif
