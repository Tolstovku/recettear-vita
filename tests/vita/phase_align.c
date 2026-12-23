/*
 * Tests of VITA_PHASE_ALIGN with the real timing_adapter.c and tick.c.
 *
 * A made-up 64-bit microsecond clock gives clean 60 Hz, 59.94/59.8 Hz
 * screens, slow and fast runs, long and moderate stalls, the overload cap,
 * pause/resume and changes between them.
 *
 * Every scenario drives the real adapter through the real tick scheduler
 * (tick_step_with_now) and checks callback order, stats invariants and the
 * externally measured bounded phase error:
 *   | (dispatched_after_boot + dropped) * P - elapsed_units | <= BAND
 * where P = 50000 units of 1/3 us (one 60 Hz tick) and elapsed_units is
 * derived only from the test's timestamps.  This is the no-drift proof.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "timing_adapter.h"
#include "tick.h"

#define MAX_FRAMES 40010
#define MAX_EVENTS 600000

static int g_failures;

static void check_impl(int ok, const char *file, int line,
                       const char *cond, const char *msg)
{
    if (!ok) {
        printf("FAIL %s:%d: %s (%s)\n", file, line, msg, cond);
        g_failures++;
    }
}
#define CHECK(c, msg) check_impl((c) ? 1 : 0, __FILE__, __LINE__, #c, (msg))

/* ---- callback/event recorder ----------------------------------------- */
enum { EV_POLL = 0, EV_SIM_A = 1, EV_SIM_B = 2, EV_RENDER = 3 };

static struct {
    int expect;
    int errors;
    int poll_count, a_count, b_count, render_count;
    int edge_mode;
    int edge1, edge2;
    int edges_this_frame;
    int edge_seen;
    int first_error;
    uint8_t events[MAX_EVENTS];
    int nevents;
} G;

static int input_thunk(void *user)
{
    (void)user;
    if (G.expect != 0) { G.errors++; if (!G.first_error) G.first_error = 1; }
    G.expect = 1;
    if (G.nevents < MAX_EVENTS) G.events[G.nevents++] = EV_POLL;
    G.poll_count++;
    int ret = 0;
    if (G.edge_mode) {
        if (G.poll_count == G.edge1 || G.poll_count == G.edge2) {
            ret = 1;
            G.edges_this_frame++;
            G.edge_seen++;
        }
    }
    return ret;
}
static void sim_a_thunk(void *user)
{
    (void)user;
    if (G.expect != 1) { G.errors++; if (!G.first_error) G.first_error = 2; }
    G.expect = 2;
    if (G.nevents < MAX_EVENTS) G.events[G.nevents++] = EV_SIM_A;
    G.a_count++;
}
static void sim_b_thunk(void *user)
{
    (void)user;
    if (G.expect != 2) { G.errors++; if (!G.first_error) G.first_error = 3; }
    G.expect = 0;
    if (G.nevents < MAX_EVENTS) G.events[G.nevents++] = EV_SIM_B;
    G.b_count++;
}
static void render_thunk(void *user)
{
    (void)user;
    if (G.expect != 0) { G.errors++; if (!G.first_error) G.first_error = 4; }
    if (G.nevents < MAX_EVENTS) G.events[G.nevents++] = EV_RENDER;
    G.render_count++;
}

/* ---- scenario frame log ---------------------------------------------- */
static struct {
    int n;
    uint64_t t_us[MAX_FRAMES];
    uint8_t due[MAX_FRAMES];
    uint8_t was_paused[MAX_FRAMES];
    uint32_t due_delta[MAX_FRAMES];
    uint32_t steps_delta[MAX_FRAMES];
    uint32_t drop_delta[MAX_FRAMES];
    uint32_t resync_delta[MAX_FRAMES];
} L;

#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
#define HAVE_PHASE_ALIGN 1
#else
#define HAVE_PHASE_ALIGN 0
#endif

#if HAVE_PHASE_ALIGN
static uint32_t frame_api(timing_adapter *a, uint64_t t_us)
{
    return timing_adapter_frame_us(a, t_us);
}
#else
static uint32_t frame_api(timing_adapter *a, uint64_t t_us)
{
    return timing_adapter_frame(a, (uint32_t)(t_us / 1000u));
}
#endif

static void scenario_init(timing_adapter *a, int edge_mode, int edge1, int edge2)
{
    memset(&G, 0, sizeof G);
    memset(&L, 0, sizeof L);
    G.edge_mode = edge_mode;
    G.edge1 = edge1;
    G.edge2 = edge2;
    timing_adapter_callbacks cb = {
        .input_poll = input_thunk,
        .sim_a = sim_a_thunk,
        .sim_b = sim_b_thunk,
        .render = render_thunk,
        .user = NULL,
    };
    timing_adapter_init(a, &cb);
}

static uint32_t scenario_frame(timing_adapter *a, uint64_t t_us, int paused_call)
{
    timing_adapter_stats before, after;
    timing_adapter_get_stats(a, &before);
    G.edges_this_frame = 0;
    uint32_t due;
    if (paused_call) {
        /* Adapter is expected to already be paused; frame_api returns 0. */
        due = frame_api(a, t_us);
    } else {
        due = frame_api(a, t_us);
    }
    timing_adapter_get_stats(a, &after);
    int got = timing_adapter_take_start_edge(a);
    int want_edge = G.edges_this_frame > 0 ? 1 : 0;
    CHECK(got == want_edge, "take_start_edge mismatch");
    CHECK(timing_adapter_take_start_edge(a) == 0, "take_start_edge not cleared");

    int i = L.n++;
    CHECK(i < MAX_FRAMES, "frame log overflow");
    if (i < MAX_FRAMES) {
        L.t_us[i] = t_us;
        L.due[i] = (uint8_t)due;
        L.was_paused[i] = (uint8_t)(paused_call ? 1 : 0);
        L.due_delta[i] = after.due_steps - before.due_steps;
        L.steps_delta[i] = after.steps - before.steps;
        L.drop_delta[i] = after.dropped_steps - before.dropped_steps;
        L.resync_delta[i] = after.resync_events - before.resync_events;
        if (paused_call) {
            CHECK(after.frames == before.frames, "paused frame changed stats.frames");
            CHECK(after.paused_frames == before.paused_frames + 1u,
                  "paused frame count not incremented");
            CHECK(due == 0, "paused frame dispatched ticks");
            CHECK(after.due_steps == before.due_steps &&
                  after.steps == before.steps &&
                  after.dropped_steps == before.dropped_steps,
                  "paused frame changed step counters");
            CHECK(after.start_edges == before.start_edges, "paused frame polled input");
        } else {
            CHECK(after.frames == before.frames + 1u, "active frame count not incremented");
            CHECK(after.paused_frames == before.paused_frames, "active frame counted paused");
            CHECK(after.steps - before.steps == due, "steps delta != returned due");
            CHECK(after.steps == (uint32_t)G.poll_count && after.steps == (uint32_t)G.a_count &&
                  after.steps == (uint32_t)G.b_count, "callback/step count mismatch");
            CHECK(after.due_steps - before.due_steps ==
                  (after.steps - before.steps) + (after.dropped_steps - before.dropped_steps),
                  "due_steps != steps + dropped_steps");
        }
    }
    return due;
}

/* Verify ordering, stats and (when HAVE_PHASE_ALIGN) the bounded-phase
 * invariant over the whole logged scenario. */
static void scenario_verify(timing_adapter *a, const char *name,
                            int expect_resync, uint64_t expect_dropped_ms)
{
    timing_adapter_stats st;
    timing_adapter_get_stats(a, &st);
    CHECK(G.errors == 0, "callback ordering error");
    CHECK(G.expect == 0, "unfinished tick at end");
    CHECK(G.nevents < MAX_EVENTS, "event log overflow");

    /* Exact expected event stream: [POLL,SIM_A,SIM_B]*due then RENDER, for
     * every active frame; paused frames emit nothing (including no render). */
    int pos = 0;
    int active = 0, paused = 0, delayed = 0, multi = 0, events_ok = 1;
    for (int i = 0; i < L.n; i++) {
        if (L.was_paused[i]) {
            paused++;
            continue;
        }
        active++;
        if (L.due[i] == 0) delayed++;
        if (L.due[i] >= 2) multi++;
        for (int k = 0; k < L.due[i]; k++) {
            if (pos + 2 >= G.nevents ||
                G.events[pos] != EV_POLL ||
                G.events[pos + 1] != EV_SIM_A ||
                G.events[pos + 2] != EV_SIM_B) {
                events_ok = 0;
            }
            pos += 3;
        }
        if (pos >= G.nevents || G.events[pos] != EV_RENDER) events_ok = 0;
        pos++;
    }
    if (pos != G.nevents) events_ok = 0;
    CHECK(events_ok, "event order differs from tick*3 + render-per-frame");
    CHECK(st.frames == (uint32_t)active, "stats.frames != active frames");
    CHECK(st.paused_frames == (uint32_t)paused, "stats.paused_frames mismatch");
    CHECK(st.delayed_frames == (uint32_t)delayed, "stats.delayed_frames mismatch");
    CHECK(st.multi_step_frames == (uint32_t)multi, "stats.multi_step_frames mismatch");
    CHECK(st.steps == (uint32_t)G.poll_count, "stats.steps != polls");
    CHECK(G.poll_count == G.a_count && G.a_count == G.b_count,
          "internal callback counts inconsistent");
    CHECK(G.a_count == G.b_count, "sim_a/sim_b count mismatch");
    CHECK(G.poll_count == G.b_count, "poll/sim_b count mismatch");
    CHECK(G.render_count == active, "render callback count != active frames");
    CHECK(st.start_edges == (uint32_t)G.edge_seen, "stats.start_edges mismatch");
    CHECK(st.due_steps == st.steps + st.dropped_steps,
          "due_steps != steps + dropped_steps at end");
    CHECK(st.resync_events == (uint32_t)expect_resync, "resync_events mismatch");
    CHECK(st.dropped_ms == expect_dropped_ms, "dropped_ms mismatch");
    CHECK(g_tick.frame_count == st.steps, "g_tick.frame_count != steps");
    CHECK(g_tick.speed == 0, "adapter did not pin reference speed 0");

#if HAVE_PHASE_ALIGN
    /* External bounded-phase/no-drift proof, anchored after boot/resume/
     * resync frames. */
    const int64_t P = (int64_t)TIMING_PHASE_ALIGN_PERIOD_UNITS;
    const int64_t BAND = (int64_t)TIMING_PHASE_ALIGN_BAND_UNITS;
    int active_seg = 0;
    int64_t cum_sched = 0, elapsed = 0, max_abs = 0;
    uint64_t last_t = 0;
    for (int i = 0; i < L.n; i++) {
        if (L.was_paused[i]) {
            continue;
        }
        if (!active_seg || L.resync_delta[i] > 0) {
            active_seg = 1;
            cum_sched = 0;
            elapsed = 0;
            last_t = L.t_us[i];
            CHECK(L.due[i] == 1, "boot/resume/resync frame must run exactly one tick");
            continue;
        }
        int64_t dt = (int64_t)(L.t_us[i] - last_t);
        last_t = L.t_us[i];
        elapsed += dt * 3;
        cum_sched += (int64_t)L.due_delta[i] * P;
        int64_t err = cum_sched - elapsed;
        if (err < 0) err = -err;
        if (err > max_abs) max_abs = err;
        if (err > BAND) {
            CHECK(0, "phase error exceeded +-1 tick band");
            printf("  scenario %s frame %d err=%" PRId64 " units (P=%" PRId64 ")\n",
                   name, i, err, P);
            break;
        }
    }
    printf("ok  %-28s frames=%-5d steps=%-5u delayed=%-4u multi=%-4u dropped=%-4u resync=%u max_phase_err=%" PRId64 "/%d\n",
           name, active, st.steps, st.delayed_frames, st.multi_step_frames,
           st.dropped_steps, st.resync_events, max_abs, (int)BAND);
#else
    printf("ok  %-28s frames=%-5d steps=%-5u delayed=%-4u multi=%-4u dropped=%-4u resync=%u\n",
           name, active, st.steps, st.delayed_frames, st.multi_step_frames,
           st.dropped_steps, st.resync_events);
    (void)name;
#endif
}

/* ---- deterministic rational timestamp generators --------------------- *
 * t(i) = floor(i * num / den) microseconds; num/den is exact period us. */
static uint64_t rat_time(uint64_t i, uint64_t num, uint64_t den)
{
    return (i * num) / den;
}

/* Run n frames spaced by num/den us; optionally insert one stall gap after
 * frame stall_at (replacing the normal interval with stall_gap_us). */
static void run_uniform(timing_adapter *a, int n, uint64_t num, uint64_t den,
                        int stall_at, uint64_t stall_gap_us)
{
    uint64_t prev = 0;
    for (int i = 0; i < n; i++) {
        uint64_t t = rat_time((uint64_t)i, num, den);
        if (stall_at >= 0 && i > stall_at) {
            /* Shift all times after stall_at by gap difference. Normal
             * interval at i=stall_at+1 is rat_time(i)-rat_time(i-1); make
             * the actual interval exactly stall_gap_us instead. */
            uint64_t normal = rat_time((uint64_t)stall_at + 1, num, den)
                            - rat_time((uint64_t)stall_at, num, den);
            t += stall_gap_us - normal;
        }
        uint32_t due = scenario_frame(a, t, 0);
        if (i == 0) {
            CHECK(due == 1, "first frame must be boot tick 1");
        }
        if (stall_at >= 0 && i == stall_at + 1) {
            /* stall handling asserted by caller via stats */
        }
        (void)prev;
    }
}

static void count_dues(int *zeros, int *ones, int *twos, int *other)
{
    *zeros = *ones = *twos = *other = 0;
    for (int i = 0; i < L.n; i++) {
        if (L.was_paused[i]) continue;
        if (L.due[i] == 0) (*zeros)++;
        else if (L.due[i] == 1) (*ones)++;
        else if (L.due[i] == 2) (*twos)++;
        else (*other)++;
    }
}

#if HAVE_PHASE_ALIGN
/* ---- ON synthetic scenarios ------------------------------------------ */
static void test_clean_60(const char *name, int n)
{
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, n, 50000u, 3u, -1, 0);
    int z, o, tw, ot;
    count_dues(&z, &o, &tw, &ot);
    scenario_verify(&a, name, 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(z == 0 && tw == 0 && ot == 0, "clean 60 Hz run must dispatch one tick every frame");
    CHECK(st.steps == (uint32_t)n, "clean 60 Hz steps must equal frames");
    CHECK(st.delayed_frames == 0 && st.multi_step_frames == 0, "clean 60 Hz no anomalies");
    uint64_t span = rat_time((uint64_t)n - 1u, 50000u, 3u);
    int64_t ideal_num = (int64_t)(span * 3u); /* /50000 ticks */
    int64_t diff = (int64_t)(st.steps - 1u) * 50000 - ideal_num;
    if (diff < 0) diff = -diff;
    CHECK(diff <= 50000, "clean 60 Hz drift > 1 tick");
}

static void test_panel_rate(const char *name, int n, uint64_t num, uint64_t den,
                            int max_multi)
{
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, n, num, den, -1, 0);
    int z, o, tw, ot;
    count_dues(&z, &o, &tw, &ot);
    scenario_verify(&a, name, 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(z == 0, "panel-rate near 60 FPS must have zero 0-tick (stale) frames");
    CHECK(ot == 0, "panel-rate near 60 FPS must never need >2 ticks");
    CHECK(tw == (int)st.multi_step_frames, "multi count mismatch");
    CHECK(tw >= 1, "panel-rate slower than 60 Hz needs at least one bounded catch-up tick");
    CHECK(tw <= max_multi, "too many 2-tick corrections for panel rate");
    uint64_t span = rat_time((uint64_t)n - 1u, num, den);
    int64_t ideal_num = (int64_t)(span * 3u);
    int64_t diff = (int64_t)(st.steps - 1u) * 50000 - ideal_num;
    if (diff < 0) diff = -diff;
    CHECK(diff <= 50000, "panel-rate long-run drift > 1 tick");
}

static void test_slow_uniform(const char *name, int n, uint64_t num, uint64_t den,
                              uint32_t expect_due, int allow_cap,
                              uint32_t expect_dropped_per_frame)
{
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, n, num, den, -1, 0);
    scenario_verify(&a, name, 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    for (int i = 1; i < n; i++) {
        if (allow_cap) {
            CHECK(L.due[i] == expect_due, "slow capped frame due mismatch");
        } else {
            CHECK(L.due[i] == expect_due || L.due[i] == expect_due + 1,
                  "slow frame due unexpected");
        }
    }
    if (allow_cap) {
        CHECK(st.dropped_steps == (uint32_t)(n - 1) * expect_dropped_per_frame,
              "capped dropped_steps mismatch");
        CHECK(st.steps == 1u + (uint32_t)(n - 1) * expect_due,
              "capped steps mismatch");
    } else {
        CHECK(st.delayed_frames == 0, "slow run must not produce 0-tick frames");
        uint64_t span = rat_time((uint64_t)n - 1u, num, den);
        int64_t ideal_num = (int64_t)(span * 3u);
        int64_t diff = (int64_t)(st.steps - 1u) * 50000 - ideal_num;
        if (diff < 0) diff = -diff;
        CHECK(diff <= 50000, "slow run long-term drift > 1 tick");
    }
}

static void test_mixed_fractional_slow(void)
{
    /* 45 FPS: mean ticks/frame 1.333; must mix 1 and 2, never 0 or >2. */
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    int n = 2700;
    run_uniform(&a, n, 200000u, 9u, -1, 0);
    int z, o, tw, ot;
    count_dues(&z, &o, &tw, &ot);
    scenario_verify(&a, "45fps_1min", 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(z == 0 && ot == 0, "45fps must dispatch 1/2 ticks only");
    CHECK(tw > 0 && o > tw, "45fps should mix 1 and 2 ticks");
    uint64_t span = rat_time((uint64_t)n - 1u, 200000u, 9u);
    int64_t diff = (int64_t)(st.steps - 1u) * 50000 - (int64_t)(span * 3u);
    if (diff < 0) diff = -diff;
    CHECK(diff <= 50000, "45fps drift > 1 tick");
}

static void test_fast_runs(void)
{
    /* 61 FPS and 120 FPS render faster than 60 Hz: must insert occasional
     * 0-tick frames to keep game speed at 60 ticks/s, never 2-tick bursts. */
    timing_adapter a;
    int n = 3660;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, n, 1000000u, 61u, -1, 0);
    int z, o, tw, ot;
    count_dues(&z, &o, &tw, &ot);
    scenario_verify(&a, "61fps_1min", 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(tw == 0 && ot == 0, "61fps must not run 2-tick frames");
    CHECK(z > 0 && z <= (int)(n * 0.02), "61fps 0-tick rate not minimal");
    uint64_t span = rat_time((uint64_t)n - 1u, 1000000u, 61u);
    int64_t diff = (int64_t)(st.steps - 1u) * 50000 - (int64_t)(span * 3u);
    if (diff < 0) diff = -diff;
    CHECK(diff <= 50000, "61fps tick rate drifted from 60/s");

    n = 7200;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, n, 1000000u, 120u, -1, 0);
    count_dues(&z, &o, &tw, &ot);
    scenario_verify(&a, "120fps_1min", 0, 0);
    timing_adapter_get_stats(&a, &st);
    CHECK(tw == 0 && ot == 0, "120fps must not run 2-tick frames");
    CHECK(z == n / 2, "120fps should alternate 0/1 ticks");
    span = rat_time((uint64_t)n - 1u, 1000000u, 120u);
    diff = (int64_t)(st.steps - 1u) * 50000 - (int64_t)(span * 3u);
    if (diff < 0) diff = -diff;
    CHECK(diff <= 50000, "120fps tick rate drifted from 60/s");
}

static void test_long_stalls(void)
{
    /* 300 ms and 5000 ms gaps: >=250 ms is suspend/resync, one tick only,
     * no backlog burst, gap recorded in dropped_ms. */
    timing_adapter a;
    static const struct { const char *name; int n; uint64_t gap; } cases[] = {
        { "stall_300ms_60hz", 240, 300000u },
        { "stall_5000ms_60hz", 240, 5000000u },
    };
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        scenario_init(&a, 0, 0, 0);
        run_uniform(&a, cases[c].n, 50000u, 3u, 120, cases[c].gap);
        scenario_verify(&a, cases[c].name, 1, cases[c].gap / 1000u);
        timing_adapter_stats st;
        timing_adapter_get_stats(&a, &st);
        CHECK(L.due[121] == 1, "long-stall resume frame must run exactly one tick");
        CHECK(L.resync_delta[121] == 1, "long stall must increment resync_events");
        CHECK(st.steps == (uint32_t)cases[c].n,
              "long stall must not create backlog burst");
        CHECK(st.delayed_frames == 0 && st.multi_step_frames == 0,
              "long stall must not distort steady tick dispatch");
    }
}

static void test_moderate_stalls_and_cap(void)
{
    /* Sub-resync gaps keep overload catch-up: 50 ms -> 3 ticks, 100 ms ->
     * 4 ticks capped with 2 dropped deadlines, no future spiral. */
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, 120, 50000u, 3u, 60, 50000u); /* 50 ms == 3 ticks */
    scenario_verify(&a, "stall_50ms_catchup3", 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(L.due[61] == 3, "50 ms gap should catch up 3 ticks");
    CHECK(L.drop_delta[61] == 0 && L.resync_delta[61] == 0, "50 ms gap not overload");
    CHECK(st.dropped_steps == 0, "50 ms gap dropped steps");
    CHECK(L.due[62] == 1, "after 50 ms catch-up frame must return to 1 tick");

    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, 120, 50000u, 3u, 60, 100000u); /* 100 ms == 6 ticks */
    scenario_verify(&a, "stall_100ms_cap4_drop2", 0, 0);
    timing_adapter_get_stats(&a, &st);
    CHECK(L.due[61] == 4, "100 ms gap capped to 4 ticks");
    CHECK(L.drop_delta[61] == 2, "100 ms gap drops 2 excess deadlines");
    CHECK(L.resync_delta[61] == 0, "100 ms gap below 250 ms resync");
    CHECK(st.dropped_steps == 2, "dropped_steps should record exactly 2");
    CHECK(L.due[62] == 1, "100 ms cap must not cause later spiral");
    CHECK(st.multi_step_frames == 1, "only catch-up frame may be multi-tick");

    scenario_init(&a, 0, 0, 0);
    run_uniform(&a, 120, 50000u, 3u, 60, 200000u); /* 200 ms == 12 ticks */
    scenario_verify(&a, "stall_200ms_cap4_drop8", 0, 0);
    timing_adapter_get_stats(&a, &st);
    CHECK(L.due[61] == 4 && L.drop_delta[61] == 8, "200 ms cap drop accounting");
    CHECK(L.resync_delta[61] == 0 && L.due[62] == 1, "200 ms cap no resync/spiral");
}

static void test_pause_resume_and_cadence(void)
{
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    uint64_t t = 1000000u;
    const uint64_t pre_start = t;
    for (int i = 0; i < 30; i++) {
        t = pre_start + rat_time((uint64_t)i, 50000u, 3u);
        scenario_frame(&a, t, 0);
    }
    /* Pause; frame calls while paused must run no callback and no render. */
    timing_adapter_set_paused(&a, 1, (uint32_t)((t + 1000u) / 1000u));
    for (int i = 0; i < 5; i++) {
        t += 100000u;
        scenario_frame(&a, t, 1);
    }
    /* Resume: next frame runs one tick even after ~500 ms paused wall time. */
    uint64_t resume_t = t + 500000u;
    timing_adapter_set_paused(&a, 0, (uint32_t)(resume_t / 1000u));
    t = resume_t;
    uint32_t due = scenario_frame(&a, t, 0);
    CHECK(due == 1, "resume frame must run exactly one tick");
    CHECK(L.resync_delta[L.n - 1] == 1, "resume must increment resync_events");
    for (int i = 0; i < 30; i++) {
        t = resume_t + rat_time((uint64_t)i + 1u, 50000u, 3u);
        scenario_frame(&a, t, 0);
    }
    scenario_verify(&a, "pause_resume_60hz", 1, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(st.paused_frames == 5, "paused_frames mismatch");
    CHECK(st.steps == 30u + 1u + 30u, "pause/resume step count mismatch");
    for (int i = 0; i < L.n; i++) {
        if (L.was_paused[i] || i == 0 || L.resync_delta[i] > 0) continue;
        CHECK(L.due[i] == 1, "steady 60 Hz around pause/resume must stay 1 tick");
    }

    /* Cadence mode transitions: 60 -> 30 FPS -> 60, no spurious 0 ticks. */
    scenario_init(&a, 0, 0, 0);
    uint64_t seg = 5000000u;
    for (int i = 0; i < 20; i++) {
        t = seg + rat_time((uint64_t)i, 50000u, 3u);
        scenario_frame(&a, t, 0);
    }
    seg = t;
    for (int i = 1; i <= 20; i++) {
        t = seg + rat_time((uint64_t)i, 100000u, 3u); /* 30 FPS */
        scenario_frame(&a, t, 0);
    }
    seg = t;
    for (int i = 1; i <= 20; i++) {
        t = seg + rat_time((uint64_t)i, 50000u, 3u); /* back to 60 FPS */
        scenario_frame(&a, t, 0);
    }
    scenario_verify(&a, "cadence_60_30_60", 0, 0);
    /* 30 FPS section (frames 20..39) should dispatch ~2 ticks/frame; the
     * 60 FPS tail (frames 40..59) one tick each. */
    int slow_ticks = 0;
    for (int i = 20; i < 40; i++) slow_ticks += L.due[i];
    CHECK(slow_ticks >= 38 && slow_ticks <= 41, "30 FPS catch-up ticks");
    for (int i = 40; i < 60; i++)
        CHECK(L.due[i] == 1, "return to 60 FPS must dispatch 1 tick");
}

static void test_edges_and_controller_semantics(void)
{
    timing_adapter a;
    scenario_init(&a, 1, 5, 6);
    /* Four 60 Hz frames, then a 2-tick catch-up frame carrying poll #5 and
     * #6 (both edges in one frame: pending_start_edge is a boolean, so
     * take_start_edge returns 1 once while stats.start_edges counts 2),
     * then a normal frame with poll #7. */
    uint64_t t = 2000000u;
    for (int i = 0; i < 4; i++) {
        if (i) t += 16667u;
        CHECK(scenario_frame(&a, t, 0) == 1, "pre-edge frame tick count");
    }
    t += 33333u; /* 2 ticks */
    CHECK(scenario_frame(&a, t, 0) == 2, "multi-edge catch-up frame tick count");
    for (int i = 0; i < 6; i++) {
        t += 16667u;
        CHECK(scenario_frame(&a, t, 0) == 1, "post-edge frame tick count");
    }
    scenario_verify(&a, "edges_multi_same_frame", 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(st.start_edges == 2, "both same-frame edges must be counted");
    CHECK(G.edge_seen == 2, "edge poll helper count");
    CHECK(st.steps == 12, "edge scenario steps");
}

static void test_rollover_and_adapter_reset(void)
{
    /* 64-bit microsecond clock rollover at UINT64_MAX: unsigned elapsed
     * arithmetic must stay exact, with no resync, drop or catch-up. */
    timing_adapter a;
    scenario_init(&a, 0, 0, 0);
    uint64_t base = UINT64_MAX - 1000000u;
    for (int i = 0; i < 120; i++) {
        uint64_t t = base + rat_time((uint64_t)i, 50000u, 3u);
        CHECK(scenario_frame(&a, t, 0) == 1,
              "60 Hz tick across uint64 rollover must be 1 per frame");
    }
    scenario_verify(&a, "uint64_rollover_60hz", 0, 0);
    timing_adapter_stats st;
    timing_adapter_get_stats(&a, &st);
    CHECK(st.steps == 120u && st.resync_events == 0 && st.dropped_steps == 0,
          "rollover must not resync/catch up/drop");

    /* Re-initialising the same adapter object (reset) must clear every
     * pacing field and statistic, start with one boot tick, and show no
     * carried-over phase error on a 59.94 Hz run. */
    scenario_init(&a, 0, 0, 0);
    uint64_t t = 5000000u;
    CHECK(scenario_frame(&a, t, 0) == 1, "reset boot tick");
    for (int i = 1; i < 240; i++) {
        t += rat_time((uint64_t)i, 50000000u, 2997u)
           - rat_time((uint64_t)(i - 1), 50000000u, 2997u);
        (void)scenario_frame(&a, t, 0);
    }
    scenario_verify(&a, "reset_59.94hz", 0, 0);
    timing_adapter_get_stats(&a, &st);
    CHECK(st.frames == 240u && st.steps >= 239u && st.steps <= 241u,
          "reset stats/step count");
    CHECK(st.delayed_frames == 0 && st.multi_step_frames <= 1u,
          "reset near-60 Hz anomalies");

    /* Pause/resume straddling the uint64 wrap. */
    scenario_init(&a, 0, 0, 0);
    uint64_t p0 = UINT64_MAX - 200000u;
    CHECK(scenario_frame(&a, p0, 0) == 1, "pre-pause tick");
    timing_adapter_set_paused(&a, 1, (uint32_t)(p0 / 1000u));
    CHECK(scenario_frame(&a, p0 + 16667u, 1) == 0, "paused frame at wrap");
    timing_adapter_set_paused(&a, 0, (uint32_t)((p0 + 16667u) / 1000u));
    uint64_t pr = p0 + 400000u; /* > UINT64_MAX: wraps */
    CHECK(scenario_frame(&a, pr, 0) == 1, "resume tick across uint64 wrap");
    scenario_verify(&a, "pause_resume_rollover", 1, 0);
    CHECK(L.resync_delta[L.n - 1] == 1, "resume across wrap resyncs once");
}

static void test_cap_boundaries(void)
{
    /* 83.334 ms: 5 ticks wanted, capped at 4 with 1 dropped.  249.999 ms:
     * 15 wanted, capped at 4 with 11 dropped, still below the 250 ms resync
     * threshold.  250.000 ms: resync, one tick, gap in dropped_ms. */
    static const struct {
        const char *name; uint64_t gap; uint32_t due; uint32_t drop; uint32_t resync;
    } cases[] = {
        { "cap_83.334ms_drop1",   83334u, 4u,  1u, 0u },
        { "cap_249.999ms_drop11", 249999u, 4u, 11u, 0u },
        { "resync_250.000ms",     250000u, 1u,  0u, 1u },
    };
    timing_adapter a;
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        scenario_init(&a, 0, 0, 0);
        run_uniform(&a, 120, 50000u, 3u, 60, cases[c].gap);
        scenario_verify(&a, cases[c].name, (int)cases[c].resync,
                        cases[c].resync ? cases[c].gap / 1000u : 0u);
        timing_adapter_stats st;
        timing_adapter_get_stats(&a, &st);
        CHECK(L.due[61] == cases[c].due, "boundary gap tick count");
        CHECK(st.dropped_steps == cases[c].drop, "boundary gap dropped_steps");
        CHECK(L.resync_delta[61] == cases[c].resync, "boundary gap resync delta");
        CHECK(L.due[62] == 1, "frame after boundary gap returns to 1 tick");
        CHECK(L.drop_delta[62] == 0 && L.resync_delta[62] == 0,
              "boundary gap does not spill into next frame");
    }
}
#endif /* HAVE_PHASE_ALIGN */

int main(void)
{
#if HAVE_PHASE_ALIGN
    test_clean_60("clean60_1min", 3600);
    test_clean_60("clean60_10min", 36000);
    /* Panel 59.94 Hz = 50,000,000/2997 us per frame; allow <=0.2% 2-tick
     * corrections (ideal ~0.1%). */
    test_panel_rate("panel59.94_1min", 3600, 50000000u, 2997u, 12);
    test_panel_rate("panel59.94_10min", 36000, 50000000u, 2997u, 72);
    /* 59.8 FPS: 5,000,000/299 us. */
    test_panel_rate("panel59.8_1min", 3600, 5000000u, 299u, 30);
    test_slow_uniform("30fps_30s", 1800, 100000u, 3u, 2u, 0, 0);
    test_slow_uniform("20fps_1min", 1200, 50000u, 1u, 3u, 0, 0);
    test_slow_uniform("12fps_cap_1min", 720, 250000u, 3u, 4u, 1, 1u);
    test_mixed_fractional_slow();
    test_fast_runs();
    test_long_stalls();
    test_moderate_stalls_and_cap();
    test_pause_resume_and_cadence();
    test_edges_and_controller_semantics();
    test_rollover_and_adapter_reset();
    test_cap_boundaries();
    if (g_failures) {
        printf("phase align tests: %d FAILURE(S)\n", g_failures);
        return 1;
    }
    printf("phase align tests: ALL PASS\n");
#else
#error "build with -DVITA_PHASE_ALIGN=1"
#endif
    return g_failures ? 1 : 0;
}
