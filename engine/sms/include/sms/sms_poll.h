/* sms_poll.h - Neo Geo Pocket Color per-frame "poll" events, shared by the reference player (ngp_ref)
 * and the recompiled port: input replay/record, RAM checkpoints, watches, dumps, screenshots, teleport.
 *
 * A poll is the start of a frame (GPGX's system_frame_sms), on both sides: the pad byte is what port $DC reads
 * for the whole frame (GPGX's input.pad[0]: 01 up 02 down 04 left 08 right 10 button 1 20 button 2 80 pause). Environment (same names as the Mega Drive's ps_poll.c):
 *   PS_POLL_REPLAY=file   one pad byte (hex, first token of each line) per poll; 00 after the end
 *   PS_POLL_RECORD=file   write the pad byte of each poll
 *   PS_CHECKPOINTS=file   per poll: index + 32 FNV-1a hashes of the 256-byte blocks of RAM $C000-$DFFF
 *   PS_CHECKPOINT_MASK=a-b,...  RAM addresses (hex, end exclusive) zeroed before hashing
 *   PS_WATCH=file:ADDR[+LEN],...  those RAM bytes (absolute addresses, hex) at every poll
 *   PS_RAM_DUMP=dir:EVERY  RAM $C000-$DFFF into dir/ram_<poll>.bin every EVERY polls
 *   PS_PNG=dir:EVERY      the picture of the frame before each EVERY-th poll, dir/frame_<poll>.png
 *   PS_POLL_STOP=N        stop after poll N
 *   PS_TELEPORT=PLX,PLY,CAMX,CAMY,MAXX,MAXY,EVERY,SEED[,FROM]  coverage teleports (sms_poll.c)
 *   PS_RESUME=file:N      (live play) the first N polls of a recorded session replayed at full speed, then the pad
 */
#ifndef SMS_POLL_H
#define SMS_POLL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void sms_poll_init(uint8_t *ram /* 8 KB: $C000-$DFFF */);
/* at a frame's start: the pad byte for this frame into *pad; 0 = stop now */
int sms_poll(uint8_t *pad);
/* the frame just finished (XRGB8888 pixels, w x h, pitch in pixels) */
void sms_poll_frame(const uint32_t *fb, int w, int h, int pitch);
void sms_poll_done(void);
long sms_poll_index(void);
/* live play (sms_front.c): the pad of each poll from this when no PS_POLL_REPLAY is given (recorded as usual) */
void sms_poll_set_live(uint8_t (*live)(void));
int sms_poll_fast_forward(void);            /* PS_RESUME's polls still being replayed */
void sms_poll_set_index(long poll);         /* a snapshot restored (sms_state.c): its poll */
void sms_poll_record_flush(void);           /* the PS_POLL_RECORD file: on disk now / closed / appended again */
void sms_poll_record_close(void);
void sms_poll_record_reopen(void);
#ifdef __cplusplus
}
#endif
#endif
