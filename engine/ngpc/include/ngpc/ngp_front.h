/* ngp_front.h - a Neo Geo Pocket Color port in PixelSorcery's player front end (window, pad, sound, settings menu:
 * engine/src/platform_sdl.c, input.c, ps_menu.c, shared with the Mega Drive ports). See ngp_front.c. */
#ifndef NGP_FRONT_H
#define NGP_FRONT_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* takes the front end's options out of argv (--headless, --frames ...: platform_parse_args) and, unless headless,
 * opens the window; returns the new argc */
int ngp_front_init(int argc, char **argv, const char *title);
bool ngp_front_live(void);                  /* a window: live pads, pacing, sound */
/* a frame just finished: its picture (RGB565, 160x152, pitch in pixels) and sound (stereo int16 frames at 44100 Hz);
 * shown, played, paced, and the next frame's events read. false: the player quit. */
bool ngp_front_frame(const uint16_t *fb, int pitch, const int16_t *snd, int nframes);
#ifdef __cplusplus
}
#endif
#endif
