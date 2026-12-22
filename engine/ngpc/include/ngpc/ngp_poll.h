/* ngp_poll.h - Neo Geo Pocket Color per-frame "poll" events, shared by the reference player (ngp_ref)
 * and the recompiled port: input replay/record, RAM checkpoints, watches, dumps, screenshots, teleport.
 *
 * On the NGPC the pad is a byte the system writes to $6F82 once a frame; a poll is that write, at the start
 * of each frame on both sides. Environment (same names as the Mega Drive's ps_poll.c):
 *   PS_POLL_REPLAY=file   one pad byte (hex, first token of each line) per poll; 00 after the end
 *   PS_POLL_RECORD=file   write the pad byte of each poll
 *   PS_CHECKPOINTS=file   per poll: index + 64 FNV-1a hashes of the 256-byte blocks of RAM $4000-$7FFF
 *   PS_CHECKPOINT_MASK=a-b,...  RAM addresses (hex, end exclusive) zeroed before hashing
 *   PS_WATCH=file:ADDR[+LEN],...  those RAM bytes (absolute addresses, hex) at every poll
 *   PS_RAM_DUMP=dir:EVERY  RAM $4000-$7FFF into dir/ram_<poll>.bin every EVERY polls
 *   PS_PNG=dir:EVERY      the picture of the frame before each EVERY-th poll, dir/frame_<poll>.png
 *   PS_POLL_STOP=N        stop after poll N
 *   PS_TELEPORT=PLX,PLY,CAMX,CAMY,MAXX,MAXY,EVERY,SEED[,FROM]  coverage teleports (ngp_poll.c)
 *   PS_RESUME=file:N      (live play) the first N polls of a recorded session replayed at full speed, then the pad
 */
#ifndef NGP_POLL_H
#define NGP_POLL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void ngp_poll_init(uint8_t *ram /* 16 KB: $4000-$7FFF */);
/* at a frame's start: the pad byte for this frame into *pad; 0 = stop now */
int ngp_poll(uint8_t *pad);
/* the frame just finished (RGB565 pixels, 160x152, pitch in pixels) */
void ngp_poll_frame(const uint16_t *fb, int pitch);
void ngp_poll_done(void);
long ngp_poll_index(void);
/* live play (ngp_front.c): the pad of each poll from this when no PS_POLL_REPLAY is given (recorded as usual) */
void ngp_poll_set_live(uint8_t (*live)(void));
int ngp_poll_fast_forward(void);            /* PS_RESUME's polls still being replayed */
void ngp_poll_set_index(long poll);         /* a snapshot restored (ngp_state.c): its poll */
void ngp_poll_record_flush(void);           /* the PS_POLL_RECORD file: on disk now / closed / appended again */
void ngp_poll_record_close(void);
void ngp_poll_record_reopen(void);
#ifdef __cplusplus
}
#endif
#endif
