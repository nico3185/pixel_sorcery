/* ngp_front.c - a Neo Geo Pocket Color port in PixelSorcery's player front end.
 *
 * The same front end as the Mega Drive ports: platform_sdl.c (window, Metal/OpenGL presenter, pacing, audio queue),
 * input.c (keyboard, gamepads, CONTROLLER SETUP), ps_menu.c (F1 / Tab / the pad's Back: the settings menu). Here
 * the window's logical screen is the NGPC's 160x152 at integer scales, the menu draws on the picture at twice the
 * size (320x304, where its 5x7 text fits), and the Mega Drive pad maps onto the NGPC's:
 *
 *   NGPC      keyboard          gamepad (by position)
 *   d-pad     arrows            d-pad / left stick
 *   A         Z or X            left or bottom face button
 *   B         C or S            right or top face button
 *   Option    Return            Start
 *
 * DISPLAY > UPSCALER (OFF / XBR / EPX) and SCALE (2X-6X): the frame upscaled on the CPU (ps_upscale.c) before it is
 * presented; the presenter keeps the 160x152 logical screen, so the window's size does not change.
 * UPSCALE BY: FRAME (the finished picture) or LAYERS (with the NATIVE video: the background, both scroll planes and
 * the sprites of each priority upscaled one by one, transparency kept - an edge is smoothed against its own layer,
 * not against what lies behind it - then composited by priority at the high resolution, ngp_layers_up below).
 * NGP_UPSCALE=xbr:4 (or epx:3, off; xbr:4:layers) sets them for a run; NGP_UPSHOT=FRAME:file.png writes that frame's upscaled
 * picture (checks).
 *
 * DISPLAY > VIDEO: NATIVE (our K2GE renderer, k2ge.c, the default) or MEDNAFEN (the reference core's renderer).
 * Both draw each scanline at the same moment (ngp_gfx_draw_hook); with NATIVE the core's drawing is skipped.
 * NGP_K2GE_CHECK=file (headless too): both draw every frame and are compared pixel for pixel; one line per frame
 * that differs ("frame N: P pixels"), a summary at the end; NGP_K2GE_DIFF=dir also writes the first 20 such frames
 * (both pictures, PNG).
 *
 * DISPLAY > HD PACK: ON draws the K2GE layers with the replacement characters of an HD pack (ngp_hd.c; made by
 * engine/tools/ngpc/hdpack.py from a dump of the game's own art), at the pack's scale, the original pixels where
 * it has none; it takes the place of the upscaler. The pack: NGP_HD_PACK=file, else hdpack.bin in the title's
 * settings folder. NGP_HD_DUMP=dir (NGP_HD_RUN=name; headless too): the dump of what the run shows.
 *
 * Headless (--headless, or the tools' plain `<exe> <rom> [frames]` from ngp_rt.c's oracle build) nothing here runs:
 * the pads come from PS_POLL_REPLAY as before, so the self-check and teleport tools see the same program.
 */
#include "ngpc/ngp_front.h"
#include "ngpc/ngp_poll.h"
#include "genrecomp/platform.h"
#include "genrecomp/input.h"
#include "genrecomp/ps_menu.h"
#include "ps_upscale.h"
#include "ngpc/k2ge.h"
#include "ngpc/ngp_hd.h"
#include "ps_png.h"
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

#define W 160
#define H 152

static bool s_live;
long ps_frames;                                  /* frames shown (ps_menu.c, input.c) */
int g_ps_boot_hidden;
bool g_ps_home;

/* ---- what the shared front end asks of a platform (the Mega Drive's hardware layer elsewhere): nothing here */
int ps_wide_max_extra(void) { return 0; }
void ps_wide_set_aspect(int num, int den) { (void)num; (void)den; }
void ps_wide_set_objects(int on) { (void)on; }
void ps_render_set_water(int mode) { (void)mode; }
bool ps_render_water_allowed(void) { return false; }
int ps_poll_fast_forward(void) { return ngp_poll_fast_forward(); }
void ps_poll_flush(void) { ngp_poll_record_flush(); }
void ps_poll_record_close(void) { ngp_poll_record_close(); }
void ps_poll_record_reopen(void) { ngp_poll_record_reopen(); }
long ps_poll_index(void) { return ngp_poll_index(); }
void bus_dump_state(void *f) { (void)f; }
void bus_write8(uint32_t a, uint8_t v) { (void)a; (void)v; }
void bus_write16(uint32_t a, uint16_t v) { (void)a; (void)v; }
uint16_t ps_hw_rom_patch16(uint32_t a, uint16_t v) { (void)a; return v; }
uint16_t movie_buttons(long frame, int port) { (void)frame; (void)port; return 0; }
void movie_watch(long frame) { (void)frame; }
void movie_record(long frame, uint16_t p1, uint16_t p2) { (void)frame; (void)p1; (void)p2; }
void io_set_pad_state(int port, uint16_t buttons) { (void)port; (void)buttons; }
/* machine snapshots (SAVE / LOAD STATE, REWIND): ngp_state.c */
void ngp_state_frame_end(const uint32_t *picture);

/* DISPLAY > UPSCALER / SCALE */
static const char *const k_up_names[] = { "OFF", "XBR", "EPX" };
static const int k_up_methods[] = { PS_UP_NONE, PS_UP_XBR, PS_UP_EPX };
static const char *const k_scale_names[] = { "2X", "3X", "4X", "5X", "6X" };
static const char *const k_by_names[] = { "FRAME", "LAYERS" };
static int s_up, s_scale = 2, s_by;               /* OFF, 4X, FRAME */
static uint32_t s_big[W * 6 * H * 6];

/* the picture as the menu sees it: 2x, XRGB8888 */
static uint32_t s_xrgb[W * H], s_canvas[W * 2 * H * 2];
const uint8_t *genrecomp_get_framebuffer(void) { return (const uint8_t *)s_canvas; }
int genrecomp_present_width(void) { return W * 2; }

/* the NGPC pad byte ($6F82): bit 0 up, 1 down, 2 left, 3 right, 4 A, 5 B, 6 Option */
static uint8_t live_pad(void)
{
    uint16_t p = recomp_input_read_pad(0);
    uint8_t v = p & 0x0F;
    if (p & (GEN_BTN_A | GEN_BTN_B)) v |= 0x10;
    if (p & (GEN_BTN_C | GEN_BTN_Y)) v |= 0x20;
    if (p & GEN_BTN_START) v |= 0x40;
    return v;
}

/* DISPLAY > VIDEO; the K2GE renderer's frame (layers) and its composite */
static const char *const k_video_names[] = { "NATIVE", "MEDNAFEN" };
static int s_video;
static k2ge_frame s_kf;
static uint16_t s_k12[W * H], s_k565[W * H];
extern void (*ngp_line_hook)(int line);
extern bool ngp_gfx_skip;
uint8_t ngp_k2ge_read(uint32_t a);
static void on_line(int line) { k2ge_line(&s_kf, line, ngp_k2ge_read); }
void ngp_view_frame(long frame, k2ge_read_fn rd, const k2ge_frame *f);   /* ngp_view.c: the larger view */
int ngp_view_w(void); int ngp_view_h(void); const uint16_t *ngp_view_pixels(void); void ngp_view_set_size(int w, int h);
bool ngp_view_shown(void); const uint16_t *ngp_view_bg(void); const uint16_t *ngp_view_layer(int i);
static int s_wobj = 1;                                   /* WIDESCREEN ENEMIES: on unless set off */
static void wobj_changed(void) { void ngp_view_set_objects(bool on); ngp_view_set_objects(s_wobj != 0); }
static int s_wboss = 1;                                  /* WIDESCREEN BOSSES: on unless set off */
static void wboss_changed(void) { void ngp_view_set_bosses(bool on); ngp_view_set_bosses(s_wboss != 0); }
/* DISPLAY > ASPECT RATIO and ZOOM: the view around the chip's 160x152 (ngp_view.c), the level drawn from the game's
 * map; ZOOM is the view's height (152 lines at 1X), ASPECT RATIO its shape (ORIGINAL: the screen's 160:152) */
static const char *const k_aspect_names[] = { "ORIGINAL", "4:3", "16:10", "16:9", "21:9" };
static const char *const k_zoom_names[] = { "1X", "1.25X", "1.5X", "2X" };
static int s_aspect, s_zoom, s_out_w, s_out_h;   /* the output the view was sized for */
static uint32_t *s_vx, *s_vbig; static size_t s_vbig_n;
static void view_changed(void)
{
    static const int zh[] = { 152, 190, 228, 304 }, num[] = { 160, 4, 16, 16, 21 }, den[] = { 152, 3, 10, 9, 9 };
    int h = zh[s_zoom % 4], w = (h * num[s_aspect % 5] + den[s_aspect % 5] / 2) / den[s_aspect % 5];
    int dw = 0, dh = 0;
    if (!platform_is_headless()) platform_output_size(&dw, &dh);
    s_out_w = dw; s_out_h = dh;
    if (dw > 0 && dh > 0) {                          /* the screen's shape at a whole scale: a few pixels more, */
        int k = dw / w < dh / h ? dw / w : dh / h;   /* so the view covers it (fullscreen: no black bars) */
        if (k >= 1) {
            int w2 = (dw + k - 1) / k, h2 = (dh + k - 1) / k;
            w2 += w2 & 1; h2 += h2 & 1;
            if (w2 >= w && h2 >= h && (w2 - w) * 24 <= w && (h2 - h) * 24 <= h) { w = w2; h = h2; }
        }
    }
    ngp_view_set_size(w, h);
    if (!platform_is_headless()) platform_set_screen(ngp_view_w(), ngp_view_h());
}
static FILE *s_check; static long s_check_frames, s_check_same, s_check_diffs, s_layer_same; static const char *s_diff_dir;
static const char *const k_off_on[] = { "OFF", "ON" };
static int s_hd, s_dumping;
static const char *s_title_name = "game";
static int s_flash_live; static unsigned s_flash_tick;   /* live play: the flash committed every 120 frames */
static long s_fcount;                               /* frames (headless too) */
static uint32_t s_hdbuf[W * 8 * H * 8];
static void video_changed(void) { ngp_gfx_skip = s_video == 0 && !s_check; }
static void hd_changed(void)
{
    static int tried;
    if (s_hd && !tried) {
        tried = 1;
        char p[1100]; const char *e = getenv("NGP_HD_PACK"), *home = getenv("HOME");
        if (e && *e) snprintf(p, sizeof p, "%s", e);
        else snprintf(p, sizeof p, "%s/Library/Application Support/PixelSorcery/%s/hdpack.bin", home ? home : ".", s_title_name);
        if (!ngp_hd_load(p)) fprintf(stderr, "ngp_front: no HD pack at %s\n", p);
    }
    k2ge_set_keys(s_dumping || (s_hd && ngp_hd_scale()));
}
static void check_done(void)
{
    if (!s_check) return;
    fprintf(s_check, "layers: %ld of %ld frames composited at 2x (nearest) equal to the 2x frame\n", s_layer_same, s_check_frames);
    fprintf(s_check, "frames %ld identical %ld differing %ld\n", s_check_frames, s_check_same, s_check_frames - s_check_same);
    fclose(s_check); s_check = NULL;
    fprintf(stderr, "k2ge: %ld frames compared, %ld pixel-identical; layers composited: %ld equal\n", s_check_frames, s_check_same, s_layer_same);
}

static FILE *s_wav;
static void wav_header(void), wav_close(void);

int ngp_front_init(int argc, char **argv, const char *title)
{
    argc = platform_parse_args(argc, argv);
    s_title_name = title;
    k2ge_reset();
    ngp_line_hook = on_line;
    {   const char *c = getenv("NGP_K2GE_CHECK");
        if (c && *c && (s_check = fopen(c, "w"))) { atexit(check_done); s_diff_dir = getenv("NGP_K2GE_DIFF"); }
    }
    video_changed();
    {   const char *d = getenv("NGP_HD_DUMP");
        if (d && *d) { ngp_hd_dump_init(d, getenv("NGP_HD_RUN")); atexit(ngp_hd_dump_done); s_dumping = 1; }
    }
    if (platform_is_headless()) {
        if (!s_check && !s_dumping && !getenv("NGP_VIEW_PROBE") && !getenv("NGP_VIEW_SHOT") && !getenv("NGP_VIEW_BAKE")) ngp_line_hook = NULL;   /* headless: exactly the oracle */
        return argc;
    }
    if (getenv("PS_POLL_REPLAY") && *getenv("PS_POLL_REPLAY")) {
        /* a replay in a window: shown and heard, its pads as recorded (its save: X.flash, ngp_core_glue.c) */
    } else {
        ngp_poll_set_live(live_pad);
        if (!getenv("NGP_FLASH")) {                      /* live play: the cartridge's save kept between sessions */
            const char *home = getenv("HOME"); static char fp[1100], dir[1100];
            snprintf(dir, sizeof dir, "%s/Library/Application Support/PixelSorcery/%s", home ? home : ".", title);
            mkdir(dir, 0755);
            snprintf(fp, sizeof fp, "%s/flash.bin", dir);
            setenv("NGP_FLASH", fp, 1);
            const char *rec = getenv("PS_POLL_RECORD"); size_t n = rec ? strlen(rec) : 0;
            if (n > 6 && !strcmp(rec + n - 6, ".polls")) {   /* the session's save at its start, beside its pads:
                                                              * its replays start from it (a menu showing the
                                                              * levels finished plays as recorded) */
                char cp[1200]; snprintf(cp, sizeof cp, "%.*s.flash", (int)(n - 6), rec);
                FILE *in = fopen(fp, "rb"), *out = in ? fopen(cp, "wb") : NULL;
                char b[4096]; size_t k;
                while (out && (k = fread(b, 1, sizeof b, in)) > 0) fwrite(b, 1, k, out);
                if (out) fclose(out);
                if (in) fclose(in);
            }
            void ngp_flash_commit_if_changed(void);
            atexit(ngp_flash_commit_if_changed);
            if (n > 6 && !strcmp(rec + n - 6, ".polls")) {   /* the session's language, for its replays */
                extern uint32_t setting_ngp_language;
                char lp[1200]; snprintf(lp, sizeof lp, "%.*s.lang", (int)(n - 6), rec);
                FILE *l = fopen(lp, "w"); if (l) { fputs(setting_ngp_language ? "en\n" : "ja\n", l); fclose(l); }
            }
            s_flash_live = 1;
        }
    }
    platform_set_screen(W, H);
    ps_menu_set_canvas(H * 2);
    ps_menu_set_md_display(false);
    ps_menu_set_title(title);
    if (!strcmp(title, "shp")) {                 /* the title scene: baked once from the attract demo */
        char sp[1100]; const char *home = getenv("HOME");
        snprintf(sp, sizeof sp, "%s/Library/Application Support/PixelSorcery/%s/title_scene.bin", home ? home : ".", title);
        FILE *t = fopen(sp, "rb");
        if (t) fclose(t);
        else {
            const char *rom = NULL;
            for (int i = 1; i < argc; i++) { const char *e = strrchr(argv[i], '.'); if (e && (!strcasecmp(e, ".ngc") || !strcasecmp(e, ".ngp") || !strcasecmp(e, ".npc"))) rom = argv[i]; }
            if (rom) {
                char dir[1100]; snprintf(dir, sizeof dir, "%s/Library/Application Support/PixelSorcery/%s", home ? home : ".", title);
                mkdir(dir, 0755);
                char cmd[4000];
                snprintf(cmd, sizeof cmd, "NGP_VIEW=1024x320 NGP_VIEW_BAKE='%s' NGP_VIEW_BAKE_AT=500 PS_POLL_REPLAY= '%s' --headless '%s' 3000 >/dev/null 2>&1", sp, argv[0], rom);
                fprintf(stderr, "ngp_front: baking the title scene (once)\n");
                if (system(cmd) != 0) { /* the bake exits 0 after writing; no file: no clouds */ }
            }
        }
        void ngp_view_set_scene(const char *path); ngp_view_set_scene(sp);
    }
    if (!strcmp(title, "shp")) {                 /* the game's pause, then B: the settings */
        bool ngp_view_paused(void);
        ps_menu_set_pause_hook(ngp_view_paused);
        ps_menu_set_pause_text("B: SETTINGS");
    }
    ps_menu_add_choice("ASPECT RATIO", "ngp_aspect", k_aspect_names, 5, &s_aspect, view_changed);
    ps_menu_add_choice("ZOOM", "ngp_zoom", k_zoom_names, 4, &s_zoom, view_changed);
    ps_menu_add_choice("WIDESCREEN ENEMIES", "ngp_wide_objects", k_off_on, 2, &s_wobj, wobj_changed);
    if (!strcmp(title, "shp")) ps_menu_add_choice("WIDESCREEN BOSSES", "ngp_wide_bosses", k_off_on, 2, &s_wboss, wboss_changed);
    ps_menu_add_choice("VIDEO", "ngp_video", k_video_names, 2, &s_video, video_changed);
    ps_menu_add_choice("UPSCALER", "ngp_upscaler", k_up_names, 3, &s_up, NULL);
    ps_menu_add_choice("SCALE", "ngp_scale", k_scale_names, 5, &s_scale, NULL);
    ps_menu_add_choice("UPSCALE BY", "ngp_upscale_by", k_by_names, 2, &s_by, NULL);
    ps_menu_add_choice("HD PACK", "ngp_hdpack", k_off_on, 2, &s_hd, hd_changed);
    if (!platform_init(title, 4)) { fprintf(stderr, "ngp_front: no window\n"); exit(1); }
    ps_menu_load();
    view_changed();
    {   const char *u = getenv("NGP_UPSCALE");
        if (u && *u) {
            for (int i = 0; i < 3; i++) if (!strncasecmp(u, k_up_names[i], strlen(k_up_names[i]))) s_up = i;
            const char *c = strchr(u, ':'); if (c && atoi(c + 1) >= 2 && atoi(c + 1) <= 6) s_scale = atoi(c + 1) - 2;
            if (strstr(u, "layers")) s_by = 1;
        }
    }
    {   const char *v = getenv("NGP_VIDEO");
        if (v && *v) { s_video = !strcasecmp(v, "mednafen"); video_changed(); }
        const char *hp = getenv("NGP_HD_PACK");
        if (hp && *hp) { s_hd = 1; hd_changed(); }
    }
    platform_poll_events();                    /* the window shown before its first frame */
    recomp_input_update();
    s_live = true;
    const char *w = getenv("NGP_WAV");
    if (w && *w && (s_wav = fopen(w, "wb"))) { wav_header(); atexit(wav_close); }
    return argc;
}

bool ngp_front_live(void) { return s_live; }

/* NGP_WAV=file: the sound played, as a 44.1 kHz stereo WAV (checks) */
static uint32_t s_wav_n;
static void wav_header(void)
{
    uint32_t data = s_wav_n * 4, v;
    fseek(s_wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, s_wav); v = 36 + data; fwrite(&v, 4, 1, s_wav);
    fwrite("WAVEfmt ", 1, 8, s_wav); v = 16; fwrite(&v, 4, 1, s_wav);
    uint16_t fmt[2] = { 1, 2 }; fwrite(fmt, 2, 2, s_wav);
    v = 44100; fwrite(&v, 4, 1, s_wav); v = 44100 * 4; fwrite(&v, 4, 1, s_wav);
    uint16_t ba[2] = { 4, 16 }; fwrite(ba, 2, 2, s_wav);
    fwrite("data", 1, 4, s_wav); fwrite(&data, 4, 1, s_wav);
    fseek(s_wav, 0, SEEK_END);
}
static void wav_close(void) { if (s_wav) { wav_header(); fclose(s_wav); s_wav = NULL; } }

static uint32_t rgb565_to_xrgb(uint16_t c)
{
    uint32_t r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* LAYERS: each layer of the K2GE frame (premultiplied ARGB, alpha 0 = nothing drawn) upscaled alone, then
 * composited back to front as the chip's depths order them: background, sprites of priority 1 (depth 2), the back
 * plane (3), sprites 2 (4), the front plane (5), sprites 3 (6). At 1x this is exactly k2ge_compose. */
static uint32_t s_lay[W * H], s_layup[W * 6 * H * 6];
static int ngp_layers_up(int method, int want, uint32_t *out)
{
    int k = ps_upscale_factor(method, want), ow = W * k, n = ow * H * k;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) s_lay[y * W + x] = 0xFF000000u | k2ge_toxrgb(s_kf.bg[y][x]);
    ps_upscale(method, s_lay, W, H, k, out, true);
    for (int d = 2; d <= 6; d++) {
        bool any = false;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const k2ge_px *p = d == 3 ? &s_kf.plane[0][y][x] : d == 5 ? &s_kf.plane[1][y][x] : &s_kf.spr[y][x];
                bool on = p->depth == d;
                s_lay[y * W + x] = on ? 0xFF000000u | k2ge_toxrgb(p->c) : 0;
                any |= on;
            }
        if (!any) continue;
        ps_upscale(method, s_lay, W, H, k, s_layup, true);
        for (int i = 0; i < n; i++) {                      /* premultiplied "over" */
            uint32_t s = s_layup[i], a = s >> 24;
            if (!a) continue;
            if (a == 255) { out[i] = s; continue; }
            uint32_t dst = out[i], o = 0xFF000000u;
            for (int sh = 0; sh < 24; sh += 8) {
                uint32_t v = (s >> sh & 0xFF) + ((dst >> sh & 0xFF) * (255 - a) + 127) / 255;
                o |= (v > 255 ? 255 : v) << sh;
            }
            out[i] = o;
        }
    }
    for (int i = 0; i < n; i++) out[i] &= 0xFFFFFF;
    return k;
}

/* the larger view (ngp_view.c) upscaled the same way: its background, then each depth's pixels of its three layers */
static uint32_t *s_vlay, *s_vlayup; static size_t s_vlay_n, s_vlayup_n;
static int ngp_view_layers_up(int method, int want, uint32_t *out, int w, int h)
{
    int k = ps_upscale_factor(method, want); size_t n = (size_t)w * k * h * k, m = (size_t)w * h;
    if (m > s_vlay_n) { free(s_vlay); s_vlay = malloc(m * 4); s_vlay_n = m; }
    if (n > s_vlayup_n) { free(s_vlayup); s_vlayup = malloc(n * 4); s_vlayup_n = n; }
    const uint16_t *bg = ngp_view_bg();
    for (size_t i = 0; i < m; i++) s_vlay[i] = 0xFF000000u | k2ge_toxrgb(bg[i]);
    ps_upscale(method, s_vlay, w, h, k, out, true);
    for (int d = 2; d <= 6; d++) {
        const uint16_t *L = ngp_view_layer(d == 3 ? 0 : d == 5 ? 1 : 2);
        bool any = false;
        for (size_t i = 0; i < m; i++) { bool on = (L[i] >> 12) == d; s_vlay[i] = on ? 0xFF000000u | k2ge_toxrgb(L[i] & 0xFFF) : 0; any |= on; }
        if (!any) continue;
        ps_upscale(method, s_vlay, w, h, k, s_vlayup, true);
        for (size_t i = 0; i < n; i++) {
            uint32_t sp = s_vlayup[i], a = sp >> 24;
            if (!a) continue;
            if (a == 255) { out[i] = sp; continue; }
            uint32_t dst = out[i], o = 0xFF000000u;
            for (int sh = 0; sh < 24; sh += 8) {
                uint32_t v = (sp >> sh & 0xFF) + ((dst >> sh & 0xFF) * (255 - a) + 127) / 255;
                o |= (v > 255 ? 255 : v) << sh;
            }
            out[i] = o;
        }
    }
    for (size_t i = 0; i < n; i++) out[i] &= 0xFFFFFF;
    return k;
}

static void check_frame(const uint16_t *fb, int pitch)
{
    s_check_frames++;
    {   /* the LAYERS path itself: each layer upscaled 2x (nearest) and composited = the composited frame at 2x */
        static uint32_t up[W * 2 * H * 2];
        ngp_layers_up(PS_UP_NEAREST, 2, up);
        bool eq = true;
        for (int y = 0; y < H * 2 && eq; y++)
            for (int x = 0; x < W * 2; x++) if (up[y * W * 2 + x] != k2ge_toxrgb(s_k12[(y / 2) * W + x / 2])) { eq = false; break; }
        s_layer_same += eq;
    }
    int diff = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) diff += s_k565[y * W + x] != fb[y * pitch + x];
    if (!diff) { s_check_same++; return; }
    fprintf(s_check, "frame %ld: %d pixels\n", s_check_frames - 1, diff);
    if (s_diff_dir && s_check_diffs++ < 20) {
        static uint32_t a[W * H], b[W * H];
        for (int i = 0; i < W * H; i++) {
            uint16_t m = fb[(i / W) * pitch + i % W], k = s_k565[i];
            a[i] = (m >> 11) << 19 | ((m >> 5) & 0x3F) << 10 | (m & 0x1F) << 3;
            b[i] = (k >> 11) << 19 | ((k >> 5) & 0x3F) << 10 | (k & 0x1F) << 3;
        }
        char p[600];
        snprintf(p, sizeof p, "%s/frame_%06ld_mednafen.png", s_diff_dir, s_check_frames - 1); ps_png_write(p, (const uint8_t *)a, W, H);
        snprintf(p, sizeof p, "%s/frame_%06ld_native.png", s_diff_dir, s_check_frames - 1); ps_png_write(p, (const uint8_t *)b, W, H);
    }
}

bool ngp_front_frame(const uint16_t *fb, int pitch, const int16_t *snd, int nframes)
{
    if (!platform_is_headless() && s_title_name && (s_fcount & 15) == 0) {   /* fullscreen on / off, resized */
        int dw, dh; platform_output_size(&dw, &dh);
        if (dw != s_out_w || dh != s_out_h) view_changed();
    }
    if (s_flash_live && ++s_flash_tick % 120 == 0) {      /* a save the game wrote: on disk within 2 s */
        void ngp_flash_commit_if_changed(void); ngp_flash_commit_if_changed();
    }
    if (ngp_line_hook) {                                  /* our renderer drew this frame too */
        k2ge_compose(&s_kf, s_k12);
        for (int i = 0; i < W * H; i++) s_k565[i] = k2ge_to565(s_k12[i]);
        if (s_check) check_frame(fb, pitch);
        if (s_dumping) ngp_hd_dump_frame(&s_kf, ngp_k2ge_read, s_fcount);
        ngp_view_frame(s_fcount, ngp_k2ge_read, &s_kf);
        s_fcount++;
        if (s_video == 0) { fb = s_k565; pitch = W; }
    }
    { void ngp_state_save_at(void); ngp_state_save_at(); }
    if (!s_live) return true;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) s_xrgb[y * W + x] = rgb565_to_xrgb(fb[y * pitch + x]);
    for (int y = 0; y < H * 2; y++)
        for (int x = 0; x < W * 2; x++) s_canvas[y * W * 2 + x] = s_xrgb[(y >> 1) * W + (x >> 1)];
    ps_frames++;
    if (ngp_poll_fast_forward()) return true;             /* PS_RESUME: replaying a session's start, unseen */
    ngp_state_frame_end(s_xrgb);                          /* rewind, SAVE STATE */
    {   /* NGP_MENU_AT=N: the settings menu opened at frame N (checks, with PS_SHOW_SHOT) */
        static long at = -2; if (at == -2) { const char *e = getenv("NGP_MENU_AT"); at = e ? atol(e) : -1; }
        if (ps_frames == at) ps_menu_request();
    }
    ps_menu_run((uint8_t *)s_canvas, W * 2);              /* modal while open */
    ps_menu_pause_hint((uint8_t *)s_canvas, W * 2);       /* notices */
    int vw = ngp_view_w(), vh = ngp_view_h();
    if (s_video == 0 && (vw != W || vh != H) && ngp_view_shown()) {   /* the larger view (HD packs: not yet in it) */
        if (!s_vx) s_vx = malloc(1024 * 640 * sizeof *s_vx);
        const uint16_t *v = ngp_view_pixels();
        for (int i = 0; i < vw * vh; i++) s_vx[i] = k2ge_toxrgb(v[i]);
        ps_menu_set_canvas(vh); ps_menu_pause_hint((uint8_t *)s_vx, vw); ps_menu_set_canvas(H * 2);   /* the hints, on the view */
        int k = s_scale + 2; while (k > 2 && vw * k > 2048) k--;
        if (k_up_methods[s_up] != PS_UP_NONE) {
            size_t n = (size_t)vw * k * vh * k;
            if (n > s_vbig_n) { free(s_vbig); s_vbig = malloc(n * sizeof *s_vbig); s_vbig_n = n; }
            k = s_by == 1 ? ngp_view_layers_up(k_up_methods[s_up], k, s_vbig, vw, vh)
                          : ps_upscale(k_up_methods[s_up], s_vx, vw, vh, k, s_vbig, false);
            platform_present_frame_wh((const uint8_t *)s_vbig, vw * k, vh * k);
        } else platform_present_frame_wh((const uint8_t *)s_vx, vw, vh);
    } else if (s_hd && s_video == 0 && ngp_hd_scale()) {
        int k = ngp_hd_scale();
        ngp_hd_compose(&s_kf, s_hdbuf);
        {   static long at = -2; static const char *file;
            if (at == -2) { const char *e = getenv("NGP_UPSHOT"); at = e && strchr(e, ':') ? atol(e) : -1; file = at >= 0 ? strchr(e, ':') + 1 : NULL; }
            if (ps_frames == at) ps_png_write(file, (const uint8_t *)s_hdbuf, W * k, H * k);
        }
        platform_present_frame_wh((const uint8_t *)s_hdbuf, W * k, H * k);
    } else if (k_up_methods[s_up] != PS_UP_NONE) {
        int k = s_by == 1 && s_video == 0 ? ngp_layers_up(k_up_methods[s_up], s_scale + 2, s_big)
                                          : ps_upscale(k_up_methods[s_up], s_xrgb, W, H, s_scale + 2, s_big, false);
        {   static long at = -2; static const char *file;
            if (at == -2) { const char *e = getenv("NGP_UPSHOT"); at = e && strchr(e, ':') ? atol(e) : -1; file = at >= 0 ? strchr(e, ':') + 1 : NULL; }
            if (ps_frames == at) ps_png_write(file, (const uint8_t *)s_big, W * k, H * k);
        }
        platform_present_frame_wh((const uint8_t *)s_big, W * k, H * k);
    } else platform_present_frame_wh((const uint8_t *)s_xrgb, W, H);
    if (snd && nframes > 0) platform_queue_audio(snd, nframes);
    if (s_wav && snd && nframes > 0) s_wav_n += (uint32_t)fwrite(snd, 4, (size_t)nframes, s_wav);
    platform_frame_sync();
    if (!platform_poll_events()) return false;
    recomp_input_update();
    ps_menu_frame_pokes();
    return true;
}
