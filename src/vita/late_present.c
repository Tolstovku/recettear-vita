/*
 * late_present.c — VITA_LATE_PRESENT bounded one-frame state machine.
 * Host-testable: no VitaSDK/GXM calls; finish/retire/swap callbacks are
 * injected by main.c in production and by tests on the host.
 *
 * Default/legacy mode preserves the original deferred finish -> retire ->
 * swap pair (finish always precedes swap).  Split-phase mode
 * (VITA_LATE_PRESENT_SPLIT_SWAP=1) presents at frame end and drains only
 * finish -> retire at the next frame's resource-reuse point.  Both modes
 * keep at most one outstanding frame and never skip the GPU finish before
 * retire or before the caller resets/frees GPU-visible pools.
 */
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif

#if LATE_PRESENT_ENABLED

#include <string.h>

static late_present_ops s_ops;
static int s_pending;      /* a submitted frame's completion is not drained */
static int s_finished;     /* its GPU finish already completed via hazard fence */
static late_present_stats s_stats;

static void finish_pending(void)
{
    if (s_finished) return;
    if (s_ops.wait) {
        s_ops.wait();
        s_stats.finishes++;
    }
    s_finished = 1;
}

static void retire_pending(void)
{
    if (s_ops.retire) {
        s_ops.retire();
        s_stats.retires++;
    }
}

/* Legacy stock-order pair: finish -> retire -> swap. */
static void drain_pair(void)
{
    if (!s_pending) return;
    s_stats.drains++;
    finish_pending();
    retire_pending();
    if (s_ops.swap) {
        s_ops.swap();
        s_stats.swaps++;
    }
    s_pending = 0;
    s_finished = 0;
}

void late_present_frame_end(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) { frame_pipeline_frame_end(); return; }
#endif
    /* Defensive single-frame bound: complete the previous pair rather than
     * queueing a second deferred frame. */
    if (s_pending) {
        s_stats.defensive_drains++;
        drain_pair();
    }
    s_pending = 1;
    s_finished = 0;
    s_stats.frames++;
}

int late_present_hazard_fence(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        frame_pipeline_hazard_fence();
        return frame_pipeline_scene_closed() ? 1 : 0;
    }
#endif
    /* Called before a CPU write/free/reuse of a GPU-visible resource during
     * the simulation window.  Finish the pending frame if it has not already
     * completed.  Split mode has already presented it; legacy mode keeps the
     * swap pending so presentation still occurs once in the post-sim pair. */
    if (!s_pending) return 0;
    if (!s_finished) {
        if (s_ops.hazard_wait) {
            s_ops.hazard_wait();
            s_stats.hazard_finishes++;
            s_stats.finishes++;
        } else if (s_ops.wait) {
            s_ops.wait();
            s_stats.finishes++;
        }
        s_finished = 1;
    }
    return 1;
}

void late_present_after_sim(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) { frame_pipeline_before_prep(); return; }
#endif
    drain_pair();
}

void late_present_cleanup(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        frame_pipeline_cleanup();
        if (!frame_pipeline_teardown_deferred())
            (void)frame_pipeline_shutdown();
        return;
    }
#endif
    /* Orderly exit: present the last finished frame exactly once before any
     * cleanup path frees or unmaps GPU-visible resources. */
    drain_pair();
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    (void)frame_pipeline_shutdown();
#endif
}

void late_present_init(const late_present_ops *ops)
{
    memset(&s_ops, 0, sizeof s_ops);
    if (ops) s_ops = *ops;
    s_pending = 0;
    s_finished = 0;
    memset(&s_stats, 0, sizeof s_stats);
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    const frame_pipeline_ops fp_ops = {
        s_ops.wait,
        s_ops.retire,
        s_ops.swap,
        s_ops.hazard_wait,
    };
    (void)frame_pipeline_init(&fp_ops);
#endif
}

#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
int late_present_pending(void)
{
    if (frame_pipeline_is_active()) return 0;
    return s_pending;
}
int late_present_gpu_finished(void)
{
    if (frame_pipeline_is_active()) return 1;
    return s_pending && s_finished;
}
#else
int late_present_pending(void) { return s_pending; }
int late_present_gpu_finished(void) { return s_pending && s_finished; }
#endif

void late_present_get_stats(late_present_stats *out)
{
    if (out) *out = s_stats;
}

#endif /* LATE_PRESENT_ENABLED */
