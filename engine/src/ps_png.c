/* Minimal PNG writer (8-bit RGB, one zlib-compressed IDAT). */
#include "ps_png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    put32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uint32_t crc = (uint32_t)crc32(0, (const Bytef *)type, 4);
    if (len) crc = (uint32_t)crc32(crc, data, len);
    uint8_t c[4];
    put32(c, crc);
    fwrite(c, 1, 4, f);
}

bool ps_png_write(const char *path, const uint8_t *xrgb, int width, int height) {
    size_t raw_len = (size_t)height * (1 + (size_t)width * 3);
    uint8_t *raw = malloc(raw_len);
    if (!raw) return false;
    const uint32_t *px = (const uint32_t *)xrgb;
    uint8_t *o = raw;
    for (int y = 0; y < height; y++) {
        *o++ = 0;                                  /* filter: none */
        for (int x = 0; x < width; x++) {
            uint32_t p = px[(size_t)y * width + x];
            *o++ = (uint8_t)(p >> 16); *o++ = (uint8_t)(p >> 8); *o++ = (uint8_t)p;
        }
    }
    uLongf zlen = compressBound((uLong)raw_len);
    uint8_t *z = malloc(zlen);
    bool ok = z && compress2(z, &zlen, raw, (uLong)raw_len, 6) == Z_OK;
    FILE *f = ok ? fopen(path, "wb") : NULL;
    if (f) {
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        uint8_t ihdr[13];
        fwrite(sig, 1, 8, f);
        put32(ihdr, (uint32_t)width); put32(ihdr + 4, (uint32_t)height);
        ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        chunk(f, "IHDR", ihdr, 13);
        chunk(f, "IDAT", z, (uint32_t)zlen);
        chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(raw); free(z);
    return f != NULL;
}

/* 32-bit BMP (bottom-up, BGRX): what SDL_LoadBMP reads without an image library */
bool ps_bmp_write(const char *path, const uint8_t *xrgb, int width, int height) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    uint32_t size = (uint32_t)width * (uint32_t)height * 4;
    uint8_t h[54] = { 'B', 'M' };
    uint32_t v[] = { 54 + size, 0, 54, 40, (uint32_t)width, (uint32_t)height };
    for (int i = 0; i < 6; i++) for (int b = 0; b < 4; b++) h[2 + i * 4 + b] = (uint8_t)(v[i] >> (8 * b));
    h[26] = 1; h[28] = 32; h[34] = (uint8_t)size; h[35] = (uint8_t)(size >> 8);
    h[36] = (uint8_t)(size >> 16); h[37] = (uint8_t)(size >> 24);
    fwrite(h, 1, 54, f);
    for (int y = height - 1; y >= 0; y--) fwrite(xrgb + (size_t)y * width * 4, 4, (size_t)width, f);   /* XRGB LE = BGRX */
    fclose(f);
    return true;
}

/* RGBA: `argb` 0xAARRGGBB, straight alpha */
bool ps_png_write_rgba(const char *path, const uint32_t *argb, int width, int height) {
    size_t raw_len = (size_t)height * (1 + (size_t)width * 4);
    uint8_t *raw = malloc(raw_len), *o = raw;
    if (!raw) return false;
    for (int y = 0; y < height; y++) {
        *o++ = 0;
        for (int x = 0; x < width; x++) {
            uint32_t p = argb[(size_t)y * width + x];
            *o++ = (uint8_t)(p >> 16); *o++ = (uint8_t)(p >> 8); *o++ = (uint8_t)p; *o++ = (uint8_t)(p >> 24);
        }
    }
    uLongf zlen = compressBound((uLong)raw_len);
    uint8_t *z = malloc(zlen);
    bool ok = z && compress2(z, &zlen, raw, (uLong)raw_len, 6) == Z_OK;
    FILE *f = ok ? fopen(path, "wb") : NULL;
    if (f) {
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        uint8_t ihdr[13];
        fwrite(sig, 1, 8, f);
        put32(ihdr, (uint32_t)width); put32(ihdr + 4, (uint32_t)height);
        ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        chunk(f, "IHDR", ihdr, 13);
        chunk(f, "IDAT", z, (uint32_t)zlen);
        chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(raw); free(z);
    return f != NULL;
}

/* PNG reader: 8-bit greyscale, RGB, palette, grey+alpha or RGBA, not interlaced (what the dump tools and the usual
 * upscalers write) -> 0xAARRGGBB, straight alpha; malloc'd, NULL if it cannot */
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t *ps_png_read_rgba(const char *path, int *width, int *height) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = n > 8 ? malloc((size_t)n) : NULL;
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n || memcmp(d, "\x89PNG", 4)) { fclose(f); free(d); return NULL; }
    fclose(f);
    uint32_t w = 0, h = 0; int depth = 0, ct = -1, il = 0;
    uint8_t *idat = NULL; size_t ilen = 0; uint8_t plte[256 * 3] = { 0 }, trns[256]; memset(trns, 255, sizeof trns);
    for (long i = 8; i + 12 <= n; ) {
        uint32_t len = get32(d + i); const uint8_t *t = d + i + 4, *c = d + i + 8;
        if (i + 12 + (long)len > n) break;
        if (!memcmp(t, "IHDR", 4)) { w = get32(c); h = get32(c + 4); depth = c[8]; ct = c[9]; il = c[12]; }
        else if (!memcmp(t, "PLTE", 4)) memcpy(plte, c, len < sizeof plte ? len : sizeof plte);
        else if (!memcmp(t, "tRNS", 4) && ct == 3) memcpy(trns, c, len < 256 ? len : 256);
        else if (!memcmp(t, "IDAT", 4)) { idat = realloc(idat, ilen + len); memcpy(idat + ilen, c, len); ilen += len; }
        i += 12 + (long)len;
    }
    free(d);
    int bpp = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
    if (!w || !h || depth != 8 || !bpp || il || !idat) { free(idat); return NULL; }
    size_t stride = (size_t)w * bpp; uLongf rlen = (uLongf)((stride + 1) * h);
    uint8_t *raw = malloc(rlen);
    if (uncompress(raw, &rlen, idat, (uLong)ilen) != Z_OK || rlen != (stride + 1) * h) { free(idat); free(raw); return NULL; }
    free(idat);
    uint32_t *out = malloc(sizeof *out * w * h);
    uint8_t *prev = calloc(stride, 1), *line = malloc(stride);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *r = raw + y * (stride + 1); int ft = r[0]; r++;
        for (size_t x = 0; x < stride; x++) {
            int a = x >= (size_t)bpp ? line[x - bpp] : 0, b = prev[x], c = x >= (size_t)bpp ? prev[x - bpp] : 0, v = r[x];
            if (ft == 1) v += a; else if (ft == 2) v += b; else if (ft == 3) v += (a + b) / 2;
            else if (ft == 4) { int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
            line[x] = (uint8_t)v;
        }
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *p = line + x * bpp; uint32_t R, G, B, A = 255;
            if (ct == 0) R = G = B = p[0];
            else if (ct == 4) { R = G = B = p[0]; A = p[1]; }
            else if (ct == 3) { R = plte[p[0] * 3]; G = plte[p[0] * 3 + 1]; B = plte[p[0] * 3 + 2]; A = trns[p[0]]; }
            else { R = p[0]; G = p[1]; B = p[2]; if (ct == 6) A = p[3]; }
            out[y * w + x] = A << 24 | R << 16 | G << 8 | B;
        }
        memcpy(prev, line, stride);
    }
    free(prev); free(line); free(raw);
    *width = (int)w; *height = (int)h;
    return out;
}
