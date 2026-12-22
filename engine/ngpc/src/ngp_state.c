/* ngp_state.c - machine snapshots of a Neo Geo Pocket Color port for the settings menu: SAVE / LOAD STATE and the
 * REWIND timeline (ps_menu.c), the same calls as the Mega Drive's ps_state.c.
 *
 * A snapshot is taken at a frame's end (the machine between two polls): "NGPS", a version, the ROM's hash, the poll
 * and frame numbers, then the core's whole state (ngp_state_save: CPU registers, RAM, K2GE, sound, Z80, timers,
 * DMA, HLE BIOS). Loading one unwinds the running program to the root ngp_rt.c's main set (longjmp: the generated C
 * holds nothing but the machine's own state on its C stack), restores the machine there and carries on from the
 * restored PC - on the core's interpreter until the next converted function entry, then the generated C.
 * Rewind: while a session records (PS_POLL_RECORD; PS_REWIND=1 forces it, PS_NO_REWIND=1 turns it off) one
 * snapshot every 6 frames, the last 30 seconds, with the picture of its frame.
 */
#include "ngpc/ngp_poll.h"
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t *ngp_state_save(size_t *len);
void ngp_state_load(const uint8_t *data, size_t len);
extern long ps_frames;

enum { HDR = 32, VERSION = 1 };
static uint32_t s_rom_hash;
static jmp_buf s_root;
static bool s_root_set;
static uint8_t *s_load; static size_t s_load_n;
static void (*s_save_cb)(const uint8_t *, size_t, long);

void ngp_state_set_rom(const uint8_t *rom, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= rom[i]; h *= 16777619u; }
    s_rom_hash = h;
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t *capture(size_t *n)
{
    size_t m; uint8_t *core = ngp_state_save(&m);
    uint8_t *b = malloc(HDR + m);
    memset(b, 0, HDR);
    memcpy(b, "NGPS", 4); put32(b + 4, VERSION); put32(b + 8, s_rom_hash);
    put32(b + 12, (uint32_t)ngp_poll_index()); put32(b + 16, (uint32_t)ps_frames); put32(b + 20, (uint32_t)m);
    memcpy(b + HDR, core, m); free(core);
    *n = HDR + m;
    return b;
}

const char *ps_state_check(const uint8_t *b, size_t n)
{
    if (!b || n < HDR || memcmp(b, "NGPS", 4)) return "not a Neo Geo Pocket snapshot";
    if (get32(b + 4) != VERSION) return "another snapshot version";
    if (get32(b + 8) != s_rom_hash) return "another cartridge";
    if (HDR + get32(b + 20) != n) return "truncated";
    return NULL;
}

/* main's root (ngp_rt.c): setjmp(*ngp_state_root()) returns nonzero after a load; then ngp_state_resume() */
jmp_buf *ngp_state_root(void) { s_root_set = true; return &s_root; }
void ngp_state_resume(void)
{
    uint8_t *b = s_load; s_load = NULL;
    ngp_state_load(b + HDR, s_load_n - HDR);
    ngp_poll_set_index((long)get32(b + 12));
    ps_frames = (long)get32(b + 16);
    fprintf(stderr, "ngp_state: restored at poll %ld\n", ngp_poll_index());
    free(b);
}

/* load b (taken over) now: returns only if refused, with the reason */
const char *ps_state_load_now(uint8_t *b, size_t n)
{
    const char *why = ps_state_check(b, n);
    if (why) { free(b); return why; }
    if (!s_root_set) { free(b); return "no root"; }
    s_load = b; s_load_n = n;
    longjmp(s_root, 1);
}

uint8_t *ps_state_read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = len > 0 ? malloc((size_t)len) : NULL;
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) { free(b); b = NULL; }
    fclose(f);
    *n = b ? (size_t)len : 0;
    return b;
}

void ps_state_request(void (*cb)(const uint8_t *, size_t, long)) { s_save_cb = cb; }

/* ---- rewind */
enum { RW_MAX = 300, RW_EVERY = 6, RW_TW = 160, RW_TH = 152 };
static struct { uint8_t *b; size_t n; long poll, frame; uint32_t thumb[RW_TW * RW_TH]; } *s_rw;
static int s_rw_head, s_rw_count, s_rw_on = -1;
static long s_rw_last = -1000000;

int ps_state_rewind_count(void) { return s_rw_count; }
int ps_state_rewind_every(void) { return RW_EVERY; }
const uint32_t *ps_state_rewind_thumb(int steps, int *w, int *h, long *age)
{
    if (steps < 1 || steps > s_rw_count) return NULL;
    int i = (s_rw_head + RW_MAX - steps) % RW_MAX;
    *w = RW_TW; *h = RW_TH; *age = ps_frames - s_rw[i].frame;
    return s_rw[i].thumb;
}
uint8_t *ps_state_rewind_take(int steps, size_t *n, long *poll)
{
    if (!s_rw_count) return NULL;
    if (steps > s_rw_count) steps = s_rw_count;
    for (int k = 1; k < steps; k++) { s_rw_head = (s_rw_head + RW_MAX - 1) % RW_MAX; free(s_rw[s_rw_head].b); s_rw[s_rw_head].b = NULL; s_rw_count--; }
    s_rw_head = (s_rw_head + RW_MAX - 1) % RW_MAX; s_rw_count--;
    uint8_t *b = s_rw[s_rw_head].b; *n = s_rw[s_rw_head].n; *poll = s_rw[s_rw_head].poll; s_rw[s_rw_head].b = NULL;
    s_rw_last = ps_frames;
    return b;
}

/* a frame's end (ngp_front.c, the picture on screen: 160x152 XRGB): rewind snapshot, a requested SAVE STATE */
/* PS_STATE_SAVE_AT=POLL:FILE: a snapshot written at that poll's frame end (a save state made from a recorded session,
 * for the menu's LOAD STATE: <saves>/slotN.state); headless too */
void ngp_state_save_at(void)
{
    static long at = -2; static const char *file;
    if (at == -2) { const char *e = getenv("PS_STATE_SAVE_AT"); at = -1;
        if (e && strchr(e, ':')) { at = atol(e); file = strchr(e, ':') + 1; } }
    if (at >= 0 && ngp_poll_index() >= at) {
        at = -1; size_t n; uint8_t *b = capture(&n);
        FILE *f = fopen(file, "wb");
        if (f) { fwrite(b, 1, n, f); fclose(f); fprintf(stderr, "ngp_state: snapshot at poll %ld -> %s\n", ngp_poll_index(), file); }
        free(b);
    }
}

void ngp_state_frame_end(const uint32_t *picture)
{
    if (s_rw_on < 0) {
        const char *e = getenv("PS_POLL_RECORD");
        s_rw_on = !getenv("PS_NO_REWIND") && ((e && *e) || getenv("PS_REWIND"));
        if (s_rw_on) s_rw = calloc(RW_MAX, sizeof *s_rw);
    }
    if (s_rw_on && ps_frames - s_rw_last >= RW_EVERY && !ngp_poll_fast_forward()) {
        s_rw_last = ps_frames;
        free(s_rw[s_rw_head].b);
        s_rw[s_rw_head].b = capture(&s_rw[s_rw_head].n);
        s_rw[s_rw_head].poll = ngp_poll_index(); s_rw[s_rw_head].frame = ps_frames;
        memcpy(s_rw[s_rw_head].thumb, picture, sizeof s_rw[0].thumb);
        s_rw_head = (s_rw_head + 1) % RW_MAX;
        if (s_rw_count < RW_MAX) s_rw_count++;
    }
    {   /* PS_REWIND_AT=FRAME:STEPS: a rewind at that frame, as the key does (tests, as ps_state.c's) */
        static long at = -2; static int steps;
        if (at == -2) { const char *e = getenv("PS_REWIND_AT"); at = e ? atol(e) : -1; steps = e && strchr(e, ':') ? atoi(strchr(e, ':') + 1) : 1; }
        if (at >= 0 && ps_frames >= at) { at = -1; void ps_menu_rewind(int); ps_menu_rewind(steps); }
    }
    if (s_save_cb) {
        size_t n; uint8_t *b = capture(&n);
        void (*cb)(const uint8_t *, size_t, long) = s_save_cb; s_save_cb = NULL;
        cb(b, n, ngp_poll_index());
        free(b);
    }
}
