/*
 * frame_pipeline.h — VITA_FRAME_PIPELINE: real two-frames-in-flight.
 *
 * Every hook is behind the VITA_FRAME_PIPELINE compile definition.
 *
 * When enabled, frame N is recorded/submitted on the CPU while frame N-1 is
 * still executing on the GPU.  Two alternating frame slots own distinct
 * fragment notification words in sceGxmGetNotificationRegion(); each frame
 * arms a unique monotonic token on its own slot's word, so a newer frame can
 * never overwrite an older frame's completion proof.  Before slot/bank k is
 * reused, the frame that last used k is awaited with blocking
 * sceGxmNotificationWait (never a polling spin and never sceGxmFinish inside
 * an open scene).  Presentation is enqueued by swap immediately after
 * end_drawing, exactly once per successfully submitted display frame.
 *
 * CPU-written / GPU-read resources are either double-banked by frame parity
 * (libvita2d transient pool, live surface_pool), taken from three prep owner
 * banks only after their last frame is complete, or written
 * to fresh never-submitted memory and freed only through frame-tagged retire
 * queues after completion (glyph/sprite/scene-cache/backdrop/attract
 * textures).  Rare multi-scene/loading/pause/capture frames fall back to a
 * full finish at a closed-scene boundary and resume overlap automatically.
 */
#ifndef OPENRECET_VITA_FRAME_PIPELINE_H
#define OPENRECET_VITA_FRAME_PIPELINE_H

#ifndef VITA_FRAME_PIPELINE
#define VITA_FRAME_PIPELINE 0
#endif

#if VITA_FRAME_PIPELINE
#if !defined(VITA_LATE_PRESENT) || !VITA_LATE_PRESENT || \
    !defined(VITA_PREP_OVERLAP) || !VITA_PREP_OVERLAP || \
    !defined(VITA_PRESENT_QUEUE) || !VITA_PRESENT_QUEUE
#error "VITA_FRAME_PIPELINE requires VITA_LATE_PRESENT, VITA_PREP_OVERLAP and VITA_PRESENT_QUEUE"
#endif
#define FRAME_PIPELINE_ENABLED 1
#else
#define FRAME_PIPELINE_ENABLED 0
#endif

#include <stdint.h>
#include <stddef.h>

#if FRAME_PIPELINE_ENABLED

/* New accounting fields are present in frame_pipeline_stats. */
#define FRAME_PIPELINE_STATS_EXTENDED 1

#include <vita2d.h>

/* Static configurables (constants by default; tests may override at compile
 * time to model a smaller bank while still compiling the real sources). */
#ifndef FP_POOL_BANK_BYTES
#define FP_POOL_BANK_BYTES (128u * 1024u)
#endif
#ifndef FP_RETIRED_MAX
#define FP_RETIRED_MAX 512
#endif
#ifndef FP_OUT_MAX
#define FP_OUT_MAX 4
#endif

typedef struct frame_pipeline_ops {
    void (*wait)(void);         /* full finish (profiled callback) */
    void (*retire)(void);       /* retire-font flush callback */
    void (*swap)(void);         /* presentation swap callback */
    void (*hazard_wait)(void);  /* raw full finish for closed boundaries */
} frame_pipeline_ops;

int  frame_pipeline_init(const frame_pipeline_ops *ops);
void frame_pipeline_frame_begin(unsigned frame);
void frame_pipeline_before_prep(void);
void frame_pipeline_fallback(void);
void frame_pipeline_hazard_fence(void);

void frame_pipeline_note_begin_scene(void);
void frame_pipeline_note_begin_scene_result(int result);
int  frame_pipeline_end_scene_notification(void *notification_storage);
void frame_pipeline_note_end_scene_result(int result);
void frame_pipeline_frame_end(void);
void frame_pipeline_note_raw_finish(void);

int  frame_pipeline_begin_recording_frame(void);
void frame_pipeline_start_drawing(void);
void frame_pipeline_cleanup(void);
int  frame_pipeline_shutdown(void);

int  frame_pipeline_is_active(void);
int  frame_pipeline_scene_closed(void);
int  frame_pipeline_gpu_ops_allowed(void);
int  frame_pipeline_surface_reset_allowed(void);
int  frame_pipeline_teardown_deferred(void);
unsigned frame_pipeline_current_frame(void);
int  frame_pipeline_retire_texture(void *texture);
/* True once the GPU work of frame ``frame`` is provably complete. */
int  frame_pipeline_frame_complete(uint32_t frame);
/* Floor load window: at a closed boundary, drain all outstanding older GPU
 * work and free textures retired during the load immediately so the old and
 * new floor texture sets are never resident together. */
void frame_pipeline_floor_load_begin(void);
void frame_pipeline_floor_load_end(void);

/* Accounting / tests. */
typedef struct frame_pipeline_stats {
    uint64_t frames;
    uint64_t armed_frames;
    uint64_t fallback_frames;
    uint64_t drained_frames;
    uint64_t notification_waits;
    uint64_t full_finishes;
    uint64_t hazard_waits;
    uint64_t swaps;
    uint64_t multi_scene_drains;
    uint64_t failed_scenes;
    uint64_t recovered_scenes;
    uint64_t retired_queued;
    uint64_t retired_freed;
    uint64_t retired_retained;
    uint64_t stock_spills;
    uint64_t max_outstanding;
    uint64_t waits_in_open_scene;
    uint64_t finish_refused_open;
    uint64_t longest_refused_run;
    uint64_t pool_null_allocs;
} frame_pipeline_stats;
void frame_pipeline_get_stats(frame_pipeline_stats *out);
/* Format one additive non-timed benchmark summary line with deltas from
 * ``prev`` to ``cur``.  Returns 1 on success, 0 if the buffer is too small. */
int  frame_pipeline_format_stats_event(char *buf, size_t cap,
        unsigned frame, unsigned index, int count, int dungeon, int floor,
        const frame_pipeline_stats *cur, const frame_pipeline_stats *prev);

/* Internal pool-module hooks exported for frame_pipeline_pool.c; tests link
 * the real pool module too. */
int  fp_pool_state_begin_drawing(int *stock_fresh, int *blocked_append);
void fp_pool_state_note_stock_spill(void);
int  fp_pool_select_bank(int bank);
void fp_pool_force_blocked(void);
void fp_pool_state_note_gpu_complete(void);
void fp_pool_state_note_null_alloc(void);
int  fp_pool_outstanding_uses_stock(void);
int  frame_pipeline_pool_init(void);
void frame_pipeline_pool_shutdown(void);
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
int  frame_pipeline_pool_room_prepare(void);
#endif

#else /* !FRAME_PIPELINE_ENABLED */

#define frame_pipeline_frame_begin(frame)            ((void)(frame))
#define frame_pipeline_before_prep()                 ((void)0)
#define frame_pipeline_fallback()                    ((void)0)
#define frame_pipeline_hazard_fence()                ((void)0)
#define frame_pipeline_note_begin_scene()            ((void)0)
#define frame_pipeline_note_begin_scene_result(r)    ((void)(r))
#define frame_pipeline_end_scene_notification(p)     (0)
#define frame_pipeline_note_end_scene_result(r)      ((void)(r))
#define frame_pipeline_frame_end()                   ((void)0)
#define frame_pipeline_note_raw_finish()             ((void)0)
#define frame_pipeline_begin_recording_frame()       (-1)
#define frame_pipeline_start_drawing()               vita2d_start_drawing()
#define frame_pipeline_cleanup()                     ((void)0)
#define frame_pipeline_shutdown()                    (1)
#define frame_pipeline_is_active()                   (0)
#define frame_pipeline_scene_closed()                (1)
#define frame_pipeline_gpu_ops_allowed()             (1)
#define frame_pipeline_surface_reset_allowed()       (1)
#define frame_pipeline_teardown_deferred()           (0)
#define frame_pipeline_current_frame()               (0u)
#define frame_pipeline_retire_texture(t)             (0)
#define frame_pipeline_frame_complete(f)             (1)
#define frame_pipeline_floor_load_begin()            ((void)0)
#define frame_pipeline_floor_load_end()              ((void)0)
#define frame_pipeline_get_stats(o)                  ((void)(o))
#define frame_pipeline_format_stats_event(b, c, f, i, n, d, fl, cu, pr) (0)

#endif /* FRAME_PIPELINE_ENABLED */

#endif /* OPENRECET_VITA_FRAME_PIPELINE_H */
