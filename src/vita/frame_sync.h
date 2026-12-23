/*
 * frame_sync.h — order-sensitive frame-boundary helpers shared by the real
 * main loop (main.c).
 *
 * The two completion operations are the only I/O of these helpers, supplied
 * as function pointers so a host test can substitute mocks:
 *
 *   wait   = vita2d_wait_rendering_done()   (sceGxmFinish)
 *   retire = font_slot_flush_retired()       (frees retired glyph textures)
 *
 * The presentation call vita2d_swap_buffers() is NOT hidden in a helper: it
 * stays a direct call in main.c so that it is easy to find.  frame_sync_end()
 * must return immediately before it.
 *
 * CONTRACT:
 *
 *  - frame_sync_after_sim() runs after the simulation block and BEFORE any
 *    transient pool is reset (vita_surface_frame_begin / start_drawing).
 *    With the deferred order, frame > 1 waits for the previous
 *    frame's GPU work and flushes retired glyph textures here.
 *  - frame_sync_end() runs after vita2d_end_drawing() (and the gxm guard
 *    report), immediately before the direct vita2d_swap_buffers() call.
 *    The baseline waits and retires here; the deferred build does neither.
 *  - frame_sync_cleanup() runs from `cleanup:`; a loop break can land
 *    before the next frame's deferred wait, so the deferred build drains
 *    once when `video` is set.
 *
 * FRAME_SYNC_DEFER is 0: the deferred order here is unused, because
 * late_present.h and frame_pipeline.h took over that work.  Without those
 * two options the helpers do the plain wait at the end of the frame.
 */
#ifndef OPENRECET_FRAME_SYNC_H
#define OPENRECET_FRAME_SYNC_H

#include "shared_profile.h"

#define FRAME_SYNC_DEFER 0

typedef struct frame_sync_ops {
    void (*wait)(void);
    void (*retire)(void);
} frame_sync_ops;

/* After the simulation block, before vita_surface_frame_begin(). */
static inline void frame_sync_after_sim(const frame_sync_ops *ops, int defer,
                                        unsigned frame)
{
    if (defer && frame > 1) {
        ops->wait();
        ops->retire();
    }
}

/* After vita2d_end_drawing(): the baseline wait/retire; the caller then
 * executes the direct vita2d_swap_buffers() call (always exactly once). */
static inline void frame_sync_end(const frame_sync_ops *ops, int defer)
{
    if (!defer) {
        ops->wait();
        shared_profile_mark(SHARED_PROFILE_WAIT);
        ops->retire();
        shared_profile_mark(SHARED_PROFILE_RETIRE);
    }
}

/* From cleanup: drain if the deferred completion owns this frame's wait. */
static inline void frame_sync_cleanup(const frame_sync_ops *ops, int defer,
                                      int video)
{
    if (defer && video) ops->wait();
}

#endif /* OPENRECET_FRAME_SYNC_H */
