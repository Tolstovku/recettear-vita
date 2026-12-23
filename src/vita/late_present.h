/*
 * late_present.h — VITA_LATE_PRESENT: defer the frame-end GPU completion
 * wait until the next frame's resource-reuse point.
 *
 * Default mode (VITA_LATE_PRESENT + VITA_PRESENT_QUEUE) is the stock-order
 * deferred pair: finish -> retire -> swap.  Split-phase presentation is
 * only on request (explicit -DVITA_LATE_PRESENT_SPLIT_SWAP=1 and not
 * -DVITA_LATE_PRESENT_LEGACY=1) because enqueueing presentation before a
 * GPU finish relies on an unverified libvita2d display-queue ordering
 * assumption:
 *
 *   end of frame N:
 *       vita2d_end_drawing() has submitted the scene;
 *       late_present_frame_end() calls vita2d_swap_buffers() immediately,
 *       enqueueing frame N on libvita2d's display queue while the GPU is
 *       still executing and swapping the CPU-side front/back pointers.
 *   next frame post-sim, before pool/resource reuse:
 *       late_present_after_sim() waits for GPU completion and retires
 *       glyph textures.  It never swaps: presentation was already queued.
 *
 * The required CPU synchronization is unchanged: GPU finish still precedes
 * every CPU write to GPU-visible memory (retire, transient pool reset,
 * surface reset, texture free).  Only the display-queue enqueue -- which
 * synchronizes with the GPU through libvita2d's GXM sync objects and the
 * vblank display callback -- moves ahead of the wait, so the display
 * callback and the next frame's CPU simulation/preparation can overlap
 * instead of serializing behind finish.  Exactly one swap is issued per
 * submitted frame; at most one frame's finish/retire is outstanding, so
 * display-queue depth and memory stay bounded exactly as in the stock
 * single-frame pipeline.
 *
 * Legacy/default mode (VITA_PRESENT_QUEUE off, split-swap not requested, or
 * VITA_LATE_PRESENT_LEGACY=1):
 * the original pair is preserved: frame N is recorded at frame end and the
 * next post-sim point executes finish -> retire -> swap in stock order.
 *
 * In both modes late_present_hazard_fence() completes the pending frame's
 * GPU finish (without swapping or retiring) before any CPU mutation/free of
 * a GPU-visible resource during the simulation window.  It returns 1 when
 * the pending frame's GPU completion is known finished (including an earlier
 * hazard fence), 0 otherwise.  Orderly exit drains the pending frame
 * (finish -> retire, and swap only in legacy mode) before any resource free.
 */
#ifndef OPENRECET_LATE_PRESENT_H
#define OPENRECET_LATE_PRESENT_H

#include <stdint.h>

#if defined(VITA_LATE_PRESENT) && VITA_LATE_PRESENT
#define LATE_PRESENT_ENABLED 1
#else
#define LATE_PRESENT_ENABLED 0
#endif


/* CMake rejects this pair too; reject it here as well so direct compiler
 * flags cannot silently run two conflicting frame-completion paths. */

#if LATE_PRESENT_ENABLED
typedef struct late_present_ops {
    void (*wait)(void);         /* finish (profiled main callback) */
    void (*retire)(void);       /* retire (font retirement flush) */
    void (*swap)(void);         /* presentation swap (split: at frame end) */
    void (*hazard_wait)(void);  /* raw finish used by mid-sim hazard fence */
} late_present_ops;

/* Diagnostic counters (constant-size BSS; no allocation or I/O).  Frames
 * counts frame_end() calls, swaps counts swap callbacks, finishes counts
 * wait/hazard_wait callbacks, hazard_finishes is the hazard-fence subset,
 * retires counts retire callbacks, drains counts non-empty after_sim/cleanup
 * drains, and defensive_drains counts frame_end() calls that had to finish a
 * still-pending older frame first. */
typedef struct late_present_stats {
    uint64_t frames;
    uint64_t swaps;
    uint64_t finishes;
    uint64_t hazard_finishes;
    uint64_t retires;
    uint64_t drains;
    uint64_t defensive_drains;
} late_present_stats;

void late_present_init(const late_present_ops *ops);
void late_present_frame_end(void);
int  late_present_hazard_fence(void);
void late_present_after_sim(void);
void late_present_cleanup(void);
int  late_present_pending(void);
int  late_present_gpu_finished(void);
void late_present_get_stats(late_present_stats *out);
#else
#define late_present_init(ops)          ((void)0)
#define late_present_frame_end()        ((void)0)
#define late_present_hazard_fence()     0
#define late_present_after_sim()        ((void)0)
#define late_present_cleanup()          ((void)0)
#define late_present_pending()          0
#define late_present_gpu_finished()     0
#define late_present_get_stats(out)     ((void)(out))
#endif

#endif /* OPENRECET_LATE_PRESENT_H */
