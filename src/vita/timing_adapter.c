/* timing_adapter.c — see timing_adapter.h.  Pure C11 + reference tick.c;
 * no VitaSDK/GXM/clock calls (the caller supplies wall ms). */
#include "timing_adapter.h"

#include <string.h>

#include "tick.h"
#ifdef VITA_SIM_COST
#include "sim_cost.h"
#endif

static timing_adapter *g_active_adapter;

static void adapter_input_thunk(void)
{
    timing_adapter *a = g_active_adapter;
    if (!a || !a->cb.input_poll) return;
    if (a->cb.input_poll(a->cb.user)) {
        a->pending_start_edge = 1;
        a->stats.start_edges++;
    }
}

static void adapter_sim_a_thunk(void)
{
    timing_adapter *a = g_active_adapter;
    if (a && a->cb.sim_a) a->cb.sim_a(a->cb.user);
}

static void adapter_sim_b_thunk(void)
{
    timing_adapter *a = g_active_adapter;
    if (a && a->cb.sim_b) a->cb.sim_b(a->cb.user);
}

/* Reference scheduler callback table.  render is NULL: presentation is
 * dispatched once by timing_adapter_frame() after all due ticks; the
 * reference tick still updates g_tick frame_count/state/flags exactly as
 * the engine's tick did per simulation step. */
static const struct tick_callbacks k_adapter_thunks = {
    .input_poll = adapter_input_thunk,
    .sim_a      = adapter_sim_a_thunk,
    .sim_b      = adapter_sim_b_thunk,
    .render     = NULL,
};

void timing_adapter_init(timing_adapter *a, const timing_adapter_callbacks *cb)
{
    if (!a) return;
    memset(a, 0, sizeof *a);
    if (cb) a->cb = *cb;
    tick_init();
    g_tick.pending_speed = 0;
    a->initialized = 1;
    a->first_tick = 1;
    a->sim_vnow_ms = TIMING_ADAPTER_EPOCH_MS;
}

void timing_adapter_set_paused(timing_adapter *a, int paused, uint32_t now_ms)
{
    if (!a || !a->initialized) return;
    if (paused) {
        if (!a->paused) {
            a->paused = 1;
            a->last_now_ms = now_ms;
        }
    } else if (a->paused) {
        a->paused = 0;
        a->resume_pending = 1;
        a->last_now_ms = now_ms;
    }
}

int timing_adapter_take_start_edge(timing_adapter *a)
{
    if (!a) return 0;
    int edge = a->pending_start_edge ? 1 : 0;
    a->pending_start_edge = 0;
    return edge;
}

static void adapter_dispatch_tick(timing_adapter *a)
{
    /* Reference speed 0 only (see header). */
    g_tick.pending_speed = 0;

    if (a->first_tick) {
        a->first_tick = 0;
        a->sim_vnow_ms = TIMING_ADAPTER_EPOCH_MS;
        /* Boot tick: epoch delta is huge => TICKED with leftover based on
         * the epoch; epoch*3 is a multiple of 50, so leftover is 0. */
    } else {
        uint32_t left = (uint32_t)g_tick.leftover_thirds;
        if (left >= TIMING_ADAPTER_THRESHOLD_THIRDS)
            left %= TIMING_ADAPTER_THRESHOLD_THIRDS;
        uint32_t d = (TIMING_ADAPTER_THRESHOLD_THIRDS - left
                      + (TIMING_ADAPTER_THIRDS_PER_MS - 1u))
                     / TIMING_ADAPTER_THIRDS_PER_MS;
        if (d == 0) d = 1;
        a->sim_vnow_ms += d;
    }

    g_active_adapter = a;
#ifdef VITA_SIM_COST
    sim_cost_tick_begin();
#endif
    (void)tick_step_with_now(a->sim_vnow_ms, /*has_device=*/1u,
                             &k_adapter_thunks, NULL);
#ifdef VITA_SIM_COST
    sim_cost_tick_end();
#endif
    g_active_adapter = NULL;

    a->stats.steps++;
    a->stats.virtual_ms = (uint64_t)(uint32_t)(a->sim_vnow_ms - TIMING_ADAPTER_EPOCH_MS);
}

uint32_t timing_adapter_frame(timing_adapter *a, uint32_t now_ms)
{
    if (!a || !a->initialized) return 0;

    if (a->paused) {
        a->last_now_ms = now_ms;
        a->stats.paused_frames++;
        return 0;
    }

    uint32_t due = 0;
    if (!a->started) {
        a->started = 1;
        a->last_now_ms = now_ms;
        a->accum_thirds = 0;
        due = 1;
        a->stats.due_steps++;
    } else if (a->resume_pending) {
        /* First frame after resume: one tick, discard all paused time. */
        a->resume_pending = 0;
        a->last_now_ms = now_ms;
        a->accum_thirds = 0;
        due = 1;
        a->stats.due_steps++;
        a->stats.resync_events++;
    } else {
        uint32_t elapsed = now_ms - a->last_now_ms;
        a->last_now_ms = now_ms;
        if (elapsed >= TIMING_ADAPTER_RESYNC_MS) {
            /* Suspend/stall: discard the gap and run one tick to resume. */
            a->accum_thirds = 0;
            a->stats.dropped_ms += elapsed;
            a->stats.resync_events++;
            a->stats.due_steps++;
            due = 1;
        } else {
            uint64_t total = (uint64_t)a->accum_thirds
                           + (uint64_t)elapsed * TIMING_ADAPTER_THIRDS_PER_MS;
            uint64_t q = total / TIMING_ADAPTER_THRESHOLD_THIRDS;
            uint32_t rem = (uint32_t)(total % TIMING_ADAPTER_THRESHOLD_THIRDS);
            a->accum_thirds = rem;
            a->stats.real_elapsed_ms += elapsed;
            if (q > TIMING_ADAPTER_MAX_STEPS) {
                uint32_t capped = TIMING_ADAPTER_MAX_STEPS;
                a->stats.due_steps += (uint32_t)q;
                a->stats.dropped_steps += (uint32_t)(q - capped);
                due = capped;
            } else {
                a->stats.due_steps += (uint32_t)q;
                due = (uint32_t)q;
            }
        }
    }

    for (uint32_t i = 0; i < due; i++)
        adapter_dispatch_tick(a);

    a->stats.frames++;
    if (due == 0) a->stats.delayed_frames++;
    if (due >= 2) a->stats.multi_step_frames++;

    if (a->cb.render) a->cb.render(a->cb.user);
    return due;
}

#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
/* Frame-phase-aligned bounded pacing on the exact 64-bit microsecond
 * monotonic clock.  Instead of exposing the fixed-grid crossing jitter
 * (16/17 ms truncation plus sub-ms frame jitter) as 0/2-tick frame pairs,
 * each near-60 FPS frame defaults to one tick and the accumulated phase
 * error versus wall time is corrected only when it leaves the +-1 tick
 * band.  The rational 1/3-us period has no rounding bias, so over long
 * steady runs the simulated tick average stays at exactly 60/s and the
 * phase error cannot drift.  Overload catch-up keeps the existing
 * MAX_STEPS cap; excess deadlines are counted in dropped_steps and are
 * not carried into later frames (matching timing_adapter_frame()). */
uint32_t timing_adapter_frame_us(timing_adapter *a, uint64_t now_us)
{
    if (!a || !a->initialized) return 0;

    if (a->paused) {
        a->last_now_us = now_us;
        a->stats.paused_frames++;
        return 0;
    }

    uint32_t due = 0;
    if (!a->started) {
        a->started = 1;
        a->last_now_us = now_us;
        a->phase_err_units = 0;
        a->stats.due_steps++;
        due = 1;
    } else if (a->resume_pending) {
        /* First frame after resume: one tick, discard all paused time. */
        a->resume_pending = 0;
        a->last_now_us = now_us;
        a->phase_err_units = 0;
        a->stats.due_steps++;
        due = 1;
        a->stats.resync_events++;
    } else {
        uint64_t elapsed_us = now_us - a->last_now_us;
        a->last_now_us = now_us;
        if (elapsed_us >= (uint64_t)TIMING_ADAPTER_RESYNC_MS * 1000u) {
            /* Suspend/stall: discard the gap and run one tick to resume. */
            a->phase_err_units = 0;
            a->stats.dropped_ms += elapsed_us / 1000u;
            a->stats.resync_events++;
            a->stats.due_steps++;
            due = 1;
        } else {
            uint64_t frac = (uint64_t)a->real_frac_us + elapsed_us;
            a->stats.real_elapsed_ms += frac / 1000u;
            a->real_frac_us = (uint32_t)(frac % 1000u);

            /* Exact rational elapsed in 1/3-us units (< 750000 here). */
            const int64_t period = (int64_t)TIMING_PHASE_ALIGN_PERIOD_UNITS;
            const int64_t band   = (int64_t)TIMING_PHASE_ALIGN_BAND_UNITS;
            int64_t elapsed = (int64_t)(elapsed_us * 3u);
            /* Nearest whole number of 60 Hz ticks over this frame.  For
             * a normal 8.3..25.0 ms frame this is exactly one tick. */
            int64_t want = (elapsed + period / 2) / period;
            int64_t next = a->phase_err_units + want * period - elapsed;
            if (next > band) {
                int64_t k = (next - band + period - 1) / period;
                if (k > want) k = want;
                want -= k;
                next -= k * period;
            } else if (next < -band) {
                int64_t k = (-band - next + period - 1) / period;
                want += k;
                next += k * period;
            }
            if (want < 0) {
                next -= want * period;
                want = 0;
            }
            a->phase_err_units = next;

            /* Same bounded overload catch-up and discard accounting as
             * timing_adapter_frame(): deadlines above MAX_STEPS are
             * counted in dropped_steps and not chased on later frames. */
            uint32_t dispatch = (uint32_t)want;
            uint32_t dropped = 0;
            if (dispatch > TIMING_ADAPTER_MAX_STEPS) {
                dropped = dispatch - TIMING_ADAPTER_MAX_STEPS;
                dispatch = TIMING_ADAPTER_MAX_STEPS;
            }
            a->stats.due_steps += dispatch + dropped;
            a->stats.dropped_steps += dropped;
            due = dispatch;
        }
    }

    for (uint32_t i = 0; i < due; i++)
        adapter_dispatch_tick(a);

    a->stats.frames++;
    if (due == 0) a->stats.delayed_frames++;
    if (due >= 2) a->stats.multi_step_frames++;

    if (a->cb.render) a->cb.render(a->cb.user);
    return due;
}
#endif

void timing_adapter_get_stats(const timing_adapter *a, timing_adapter_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (a) *out = a->stats;
}
