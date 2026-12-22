/* ngp_hd.h - HD packs for the NGPC K2GE renderer: the dump of the art a run shows, and replacement tiles drawn
 * in place of the originals (ngp_hd.c). */
#ifndef NGP_HD_H
#define NGP_HD_H
#include "ngpc/k2ge.h"
#ifdef __cplusplus
extern "C" {
#endif
/* the dump (NGP_HD_DUMP=dir, NGP_HD_RUN=name): every character + palette seen, the sprite chains and the scroll
 * planes as images with each character's place in them */
void ngp_hd_dump_init(const char *dir, const char *run);
void ngp_hd_dump_frame(const k2ge_frame *f, k2ge_read_fn rd, long frame);
void ngp_hd_dump_done(void);
/* a pack (hdpack.bin, made by ngp_hdpack from a dump): its scale, 0 if none is loaded */
int ngp_hd_load(const char *path);
int ngp_hd_scale(void);
/* the frame at the pack's scale: each layer's pixels from the replacement of their character where the pack has
 * one, else the original pixel; composited by depth. out: (160k x 152k) XRGB. Returns the pixels replaced (stats) */
long ngp_hd_compose(const k2ge_frame *f, uint32_t *out);
#ifdef __cplusplus
}
#endif
#endif
