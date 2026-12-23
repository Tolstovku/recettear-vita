#pragma once
/*
 * timing_adapter.h — fixed-step timing adapter for the Vita loop.
 *
 * A loop with one simulation step per presented frame runs the game at half
 * speed at 30 FPS.  This adapter decouples
 * simulation ticks from presentation: it paces the real presentation clock
 * to 60 Hz simulation deadlines in 1/3-ms units and dispatches each due tick
 * through the real reference scheduler tick_step_with_now() (speed 0), so
 * input_poll -> sim_a -> sim_b ordering, time accounting and callbacks stay
 * identical to the reference.  Presentation happens once per presentation
 * frame outside the simulation steps.
 *
 * Contract:
 *  - One active adapter per process; it owns g_tick via tick_init().
 *  - Each simulation tick calls callbacks in reference order:
 *      input_poll (returns nonzero for a Start edge), sim_a, sim_b.
 *  - render (optional) is called once per presented frame, after all due
 *    simulation ticks.  The Vita integration leaves it NULL and renders the
 *    existing frame body after timing_adapter_frame() returns.
 *  - First frame and post-resume frame run one tick immediately (boot tick),
 *    with virtual reference time at TIMING_ADAPTER_EPOCH_MS; subsequent tick
 *    virtual timestamps advance by the reference integer-ms threshold grid
 *    (17,34,50,... ms from epoch) so g_tick time accounting matches a 60 Hz
 *    reference scheduler driven against the same wall interval.
 *  - Steady pacing: 60 simulation ticks per 1000 ms wall time (1/3-ms
 *    accumulator, threshold 50 thirds).  Fractional ms phase is preserved
 *    across frames, so 30 FPS runs 2 ticks/frame on average and 60 FPS 1.
 *  - Bounded catch-up: at most TIMING_ADAPTER_MAX_STEPS ticks run for one
 *    presented frame; excess whole deadlines are documented in
 *    stats.dropped_steps and discarded (no unbounded spiral).
 *  - Long gaps >= TIMING_ADAPTER_RESYNC_MS or an explicit pause/resume are
 *    treated as suspend/stall: the gap is discarded and the next frame runs
 *    exactly one tick to resume, never a burst of backlogged steps.
 *  - Speed setting: only reference speed 0 (60 Hz) is supported; the
 *    unported F-key speed selector is pinned to 0 by the adapter.  Higher
 *    speed indices are unverified and intentionally not exposed here.
 */
#include <stdint.h>

#define TIMING_ADAPTER_THRESHOLD_THIRDS 50u  /* reference speed 0: 50 thirds = 16.667 ms */
#define TIMING_ADAPTER_THIRDS_PER_MS     3u
#define TIMING_ADAPTER_EPOCH_MS         10000u
#define TIMING_ADAPTER_MAX_STEPS          4u
#define TIMING_ADAPTER_RESYNC_MS        250u

#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
/* Phase alignment uses a 64-bit microsecond monotonic clock.  The
 * 60 Hz tick period is exactly 50000 units of 1/3 microsecond
 * (16666.666... us), so integer arithmetic tracks wall time with no
 * cumulative rounding bias.  BAND is one tick period: the phase error
 * between dispatched simulation ticks and wall time stays within +-1
 * tick (16.67 ms) in steady state, while normal near-60 FPS frames run
 * one tick each and only bounded corrections produce a 2-tick or
 * (when the presenter really is faster than 60 Hz) a 0-tick frame. */
#define TIMING_PHASE_ALIGN_PERIOD_UNITS 50000u
#define TIMING_PHASE_ALIGN_BAND_UNITS   50000
#endif

typedef struct timing_adapter_callbacks {
    /* Once per simulation tick, before sim_a; nonzero return = Start edge. */
    int  (*input_poll)(void *user);
    void (*sim_a)(void *user);
    void (*sim_b)(void *user);
    /* Optional: once per presented frame after all due simulation ticks. */
    void (*render)(void *user);
    void *user;
} timing_adapter_callbacks;

typedef struct timing_adapter_stats {
    uint32_t frames;             /* timing_adapter_frame() calls while active */
    uint32_t steps;              /* reference scheduler ticks dispatched */
    uint32_t due_steps;          /* deadlines due (including capped) */
    uint32_t dropped_steps;      /* due deadlines dropped by max-steps cap */
    uint32_t delayed_frames;     /* active frames with 0 simulation ticks */
    uint32_t multi_step_frames;  /* frames with >= 2 ticks */
    uint32_t resync_events;      /* long-gap or resume resyncs */
    uint32_t start_edges;        /* input_poll nonzero returns */
    uint32_t paused_frames;      /* timing_adapter_frame calls while paused */
    uint64_t real_elapsed_ms;    /* active wall ms accumulated into pacing */
    uint64_t dropped_ms;         /* wall ms discarded by long-gap resync */
    uint64_t virtual_ms;         /* last dispatched tick virtual time - epoch */
} timing_adapter_stats;

typedef struct timing_adapter {
    timing_adapter_callbacks cb;
    timing_adapter_stats stats;
    int initialized;
    int started;
    int paused;
    int resume_pending;
    int first_tick;
    uint32_t last_now_ms;
    uint32_t accum_thirds;       /* real-time pacing remainder, 0..49 thirds */
    uint32_t sim_vnow_ms;        /* virtual reference scheduler now_ms */
    uint32_t pending_start_edge;
#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
    uint64_t last_now_us;        /* microsecond clock for frame_us */
    int64_t phase_err_units;     /* dispatched ticks*period - wall, 1/3 us units */
    uint32_t real_frac_us;       /* sub-ms remainder for real_elapsed_ms */
#endif
} timing_adapter;

void timing_adapter_init(timing_adapter *a, const timing_adapter_callbacks *cb);
/* Pause freezes simulation/input/render callbacks; paused wall time is
 * discarded.  Resume makes the next timing_adapter_frame() run exactly one
 * tick (no catch-up burst). */
void timing_adapter_set_paused(timing_adapter *a, int paused, uint32_t now_ms);
int  timing_adapter_take_start_edge(timing_adapter *a);
/* Process one presented frame at wall-clock ms `now_ms` (monotonic 32-bit
 * milliseconds; wrap handled by unsigned difference).  Returns the number of
 * simulation ticks dispatched for this frame (0..TIMING_ADAPTER_MAX_STEPS). */
uint32_t timing_adapter_frame(timing_adapter *a, uint32_t now_ms);
#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
/* Phase-aligned frame entry point.  Takes a monotonically increasing
 * 64-bit microsecond wall clock and applies a bounded frame-phase
 * correction to the exact 60 Hz grid: while frame pacing is near 60 FPS
 * a frame runs one tick, and the phase error relative to wall time is
 * kept within +-TIMING_PHASE_ALIGN_BAND_UNITS.  Long gaps (>=250 ms),
 * pause/resume, the first frame, overload catch-up (max 4 steps with
 * excess deadlines counted in dropped_steps) and all callback/start-edge
 * semantics are unchanged.  Do not mix calls on one adapter with
 * timing_adapter_frame(). */
uint32_t timing_adapter_frame_us(timing_adapter *a, uint64_t now_us);
#endif
void timing_adapter_get_stats(const timing_adapter *a, timing_adapter_stats *out);
