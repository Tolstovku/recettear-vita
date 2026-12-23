/*
 * gxm_draw_hook.h — common sceGxmDraw link-wrapper contract.
 *
 * The only __wrap_sceGxmDraw is in gxm_draw_hook.c.  It calls
 * vita_gxm_pre_draw(), which draws a waiting batch first, and then the real
 * sceGxmDraw.  CMake adds the file and -Wl,--wrap=sceGxmDraw with
 * VITA_QUAD_BATCH.
 */
#ifndef OPENRECET_VITA_GXM_DRAW_HOOK_H
#define OPENRECET_VITA_GXM_DRAW_HOOK_H

#ifndef VITA_QUAD_BATCH
#define VITA_QUAD_BATCH 0
#endif

void vita_gxm_pre_draw(void);

#endif /* OPENRECET_VITA_GXM_DRAW_HOOK_H */
