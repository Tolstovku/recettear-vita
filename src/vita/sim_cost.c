/*
 * sim_cost.c — simulation-tick cost profiler.  See sim_cost.h.
 *
 * Measurement model: one clock read on scope enter and one on leave.  Link
 * wrappers (sim_cost_wrap.c) and the timing-adapter/main.c hooks call
 * sim_cost_enter()/leave(); nested scopes subtract their elapsed span from
 * the parent so every bucket reports exclusive self time.  The root tick is
 * timed by sim_cost_tick_begin()/end(); time not covered by any root scope
 * is accumulated as unassigned_us, giving an exact partition of total_us.
 *
 * Host tests compile with -DSIM_COST_HOST and supply
 * uint64_t sim_cost_host_now_us(void).
 */
#include "sim_cost.h"

#ifdef VITA_SIM_COST

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#ifdef VITA_NODISCARD_BLEND
extern uint32_t surface_nodiscard_draws, surface_stock_draws;
#endif

#ifdef SIM_COST_HOST
uint64_t sim_cost_host_now_us(void);
static uint64_t sc_clock_raw(void) { return sim_cost_host_now_us(); }
#else
#include <psp2/kernel/processmgr.h>
static uint64_t sc_clock_raw(void)
{
    return (uint64_t)sceKernelGetProcessTimeWide();
}
#endif

#ifndef SIM_COST_WINDOW_FRAMES
#define SIM_COST_WINDOW_FRAMES 120u
#endif

#define SC_STACK_MAX 32

struct sc_frame {
    int      bucket;
    uint64_t t0;
    uint64_t child_us;
};

struct sc_window {
    uint32_t scene, stage, map_type;
    uint32_t loop_frames;
    uint32_t frame_first, frame_last;
    uint32_t ticks;
    uint32_t no_tick_frames;
    uint32_t multi_tick_frames;
    uint64_t total_us;
    uint64_t measured_us;
    uint64_t unassigned_us;
    uint32_t calls[SC_COUNT];
    uint32_t bucket_ticks[SC_COUNT];
    uint64_t self_us[SC_COUNT];
    uint64_t incl_us[SC_COUNT];
    uint32_t extra_calls[SC_EXTRA_COUNT];
    uint64_t extra_us[SC_EXTRA_COUNT];
    /* coarse room render phases (outside the tick timeline) */
    uint32_t room_frames;
    uint64_t room_us;
    uint32_t room_phase_calls[SC_ROOM_COUNT];
    uint64_t room_phase_us[SC_ROOM_COUNT];
    sim_cost_opaque room_opaque;
#ifdef VITA_OPAQUE_HSR
    sim_cost_opaque_hsr room_opaque_hsr;
#endif
    /* timing adapter window stats */
    uint32_t adapter_frames;
    uint32_t adapter_steps;
    uint32_t adapter_due;
    uint32_t adapter_dropped;
    uint32_t adapter_resync;
    uint32_t adapter_start_edges;
    uint32_t adapter_delayed;
    uint32_t adapter_multi;
    uint32_t adapter_paused;
    uint64_t adapter_virtual_ms_last;
};

static sim_cost_emit_fn g_emit;
static int      g_initialized;
static int      g_window_active;
static int      g_adapter_enabled;
static struct sc_window g_win;

static struct sc_frame g_stack[SC_STACK_MAX];
static int      g_depth;
static int      g_tick_active;
static uint64_t g_tick_start;
static uint64_t g_tick_root_covered;
static uint32_t g_tick_id;
static uint32_t g_tick_seen[SC_COUNT];
static uint32_t g_frame_ticks;
static int      g_have_prev_frame;
static uint32_t g_timer_reads_window;
static uint64_t g_extra_start[SC_EXTRA_COUNT];
static int g_extra_active[SC_EXTRA_COUNT];
static uint32_t g_overflows;
static uint32_t g_unbalanced;
static uint32_t g_mismatches;
static int      g_room_active;
static int      g_room_phase;
static uint64_t g_room_last;
static uint64_t g_room_acc_us;

/* Timing adapter cumulative counters -> deltas per window. */
static uint32_t g_prev_due, g_prev_dropped, g_prev_resync, g_prev_start_edges;
static uint32_t g_prev_delayed, g_prev_multi, g_prev_paused;
#ifdef VITA_NODISCARD_BLEND
static uint32_t g_prev_nodiscard_draws, g_prev_stock_draws;
#endif

static const char *const k_bucket_names[SC_COUNT] = {
    "sim_step", "ingame", "particles", "records_b", "table_c", "ai",
    "anim", "collision", "player", "party", "actor_say", "event",
    "tutorial", "dialogue", "objects", "traps", "dungeon", "hud",
    "audio", "input", "loading", "particles_open", "particles_active",
    "records_b_active"
};

static const char *const k_extra_names[SC_EXTRA_COUNT] = {
    "audio_pump", "loading_pump"
};

static const char *const k_room_phase_names[SC_ROOM_COUNT] = {
    "setup", "sky", "light", "batch", "pass0", "objects0", "shadow",
    "objects1", "actors", "alpha", "pass1", "prepass", "pass2", "pass3",
    "objects23", "post", "restore"
};

static const char *scene_name(uint32_t scene)
{
    switch (scene) {
    case 0:  return "title";
    case 1:  return "ingame";
    case 2:  return "gameover";
    case 3:  return "staffroll";
    case 6:  return "guild";
    case 7:  return "ending";
    case 8:  return "worldmap";
    case 9:  return "pause";
    case 11: return "adv_guild";
    case 13: case 14: case 15: case 16: return "town_event";
    default: return "other";
    }
}

static uint64_t sc_now(void)
{
    g_timer_reads_window++;
    return sc_clock_raw();
}

static void sc_reset_window(void)
{
    memset(&g_win, 0, sizeof g_win);
    memset(g_tick_seen, 0, sizeof g_tick_seen);
    g_tick_id = 0;
    g_timer_reads_window = 0;
    g_window_active = 0;
    g_room_active = 0;
    g_room_phase = 0;
    g_room_last = 0;
    g_room_acc_us = 0;
}

static int sc_put(char *buf, size_t cap, int n, const char *fmt, ...)
{
    if (n < 0 || (size_t)n >= cap) return (int)cap;
    va_list ap;
    va_start(ap, fmt);
    int wrote = vsnprintf(buf + n, cap - (size_t)n, fmt, ap);
    va_end(ap);
    if (wrote < 0) return n;
    if ((size_t)n + (size_t)wrote >= cap) return (int)cap;
    return n + wrote;
}

static void sc_flush_window(void)
{
    if (!g_window_active) return;

    /* Calibrate one raw clock read (same style as fps_profile) so the
     * reported overhead is measured, not guessed.  Calibration calls use
     * sc_clock_raw, not sc_now, so they do not alter timer_reads. */
    uint64_t t0 = sc_clock_raw();
    volatile uint64_t sink = 0;
    for (int i = 0; i < 256; i++) sink += sc_clock_raw();
    uint64_t read_ns = (sc_clock_raw() - t0) * 1000u / 257u;
    (void)sink;

    uint64_t reads = g_timer_reads_window;
    uint64_t overhead_est_us = reads * read_ns / 1000u;
#ifdef VITA_NODISCARD_BLEND
    uint32_t nodiscard_draws = surface_nodiscard_draws - g_prev_nodiscard_draws;
    uint32_t stock_draws = surface_stock_draws - g_prev_stock_draws;
    g_prev_nodiscard_draws = surface_nodiscard_draws;
    g_prev_stock_draws = surface_stock_draws;
#endif

    char line[8192];
    int n = 0;
    n = sc_put(line, sizeof line, n,
        "{\"event\":\"sim_cost\",\"schema\":\"sim_cost.v1\","
        "\"frame\":%u,\"frame_first\":%u,\"frame_last\":%u,"
        "\"loop_frames\":%u,\"ticks\":%u,\"idle_frames\":%u,"
        "\"multi_tick_frames\":%u,\"scene\":%u,\"scene_name\":\"%s\","
        "\"stage\":%u,\"map_type\":%u,"
        "\"total_us\":%llu,\"measured_us\":%llu,\"unassigned_us\":%llu,"
        "\"us_semantics\":\"exclusive_self\","
        "\"accounting\":\"sum(buckets[].us)+unassigned_us==total_us\","
        "\"timer_reads\":%llu,\"timer_read_ns\":%llu,"
        "\"probe_overhead_est_us\":%llu,"
        "\"unbalanced_scopes\":%u,\"scope_overflows\":%u,\"scope_mismatches\":%u,"
        "\"buckets\":[",
        g_win.frame_last, g_win.frame_first, g_win.frame_last,
        g_win.loop_frames, g_win.ticks, g_win.no_tick_frames,
        g_win.multi_tick_frames, g_win.scene, scene_name(g_win.scene),
        g_win.stage, g_win.map_type,
        (unsigned long long)g_win.total_us,
        (unsigned long long)g_win.measured_us,
        (unsigned long long)g_win.unassigned_us,
        (unsigned long long)reads, (unsigned long long)read_ns,
        (unsigned long long)overhead_est_us,
        (unsigned)g_unbalanced, (unsigned)g_overflows, (unsigned)g_mismatches);

    for (int b = 0; b < SC_COUNT; b++) {
        n = sc_put(line, sizeof line, n,
            "%s{\"name\":\"%s\",\"us\":%llu,\"inclusive_us\":%llu,"
            "\"calls\":%u,\"ticks\":%u}",
            b ? "," : "", k_bucket_names[b],
            (unsigned long long)g_win.self_us[b],
            (unsigned long long)g_win.incl_us[b],
            (unsigned)g_win.calls[b], (unsigned)g_win.bucket_ticks[b]);
    }
    n = sc_put(line, sizeof line, n, "],\"outside_tick\":[");
    for (int b = 0; b < SC_EXTRA_COUNT; b++) {
        n = sc_put(line, sizeof line, n,
            "%s{\"name\":\"%s\",\"us\":%llu,\"calls\":%u}",
            b ? "," : "", k_extra_names[b],
            (unsigned long long)g_win.extra_us[b],
            (unsigned)g_win.extra_calls[b]);
    }
    n = sc_put(line, sizeof line, n,
        "],\"room\":{\"schema\":\"room_cost.v1\",\"frames\":%u,"
        "\"us\":%llu,\"accounting\":\"sum(phases[].us)==us\","
        "\"phases\":[",
        (unsigned)g_win.room_frames,
        (unsigned long long)g_win.room_us);
    for (int p = 0; p < SC_ROOM_COUNT; p++) {
        n = sc_put(line, sizeof line, n,
            "%s{\"name\":\"%s\",\"us\":%llu,\"calls\":%u}",
            p ? "," : "", k_room_phase_names[p],
            (unsigned long long)g_win.room_phase_us[p],
            (unsigned)g_win.room_phase_calls[p]);
    }
    n = sc_put(line, sizeof line, n,
        "]},\"opaque_pass0\":{\"classified\":%u,\"gpu\":%u,\"cpu\":%u,"
        "\"reject_screen\":%u,\"reject_near\":%u,"
        "\"bounds_hit\":%u,\"bounds_build\":%u,\"bounds_full\":%u,"
        "\"vertices_gpu\":%llu,\"vertices_cpu\":%llu,"
        "\"vertices_skipped_screen\":%llu,\"vertices_skipped_near\":%llu},"
#ifdef VITA_NODISCARD_BLEND
        "\"nodiscard_draws\":%u,\"stock_draws\":%u,"
#endif
        "\"adapter\":{\"enabled\":%d,\"frames\":%u,\"steps\":%u,"
        "\"due_steps\":%u,\"dropped_steps\":%u,\"resync_events\":%u,"
        "\"start_edges\":%u,\"delayed_frames\":%u,"
        "\"multi_step_frames\":%u,\"paused_frames\":%u,"
        "\"virtual_ms_last\":%llu}}",
        (unsigned)g_win.room_opaque.classified,
        (unsigned)g_win.room_opaque.gpu, (unsigned)g_win.room_opaque.cpu,
        (unsigned)g_win.room_opaque.reject_screen,
        (unsigned)g_win.room_opaque.reject_near,
        (unsigned)g_win.room_opaque.bounds_hit,
        (unsigned)g_win.room_opaque.bounds_build,
        (unsigned)g_win.room_opaque.bounds_full,
        (unsigned long long)g_win.room_opaque.vertices_gpu,
        (unsigned long long)g_win.room_opaque.vertices_cpu,
        (unsigned long long)g_win.room_opaque.vertices_skipped_screen,
        (unsigned long long)g_win.room_opaque.vertices_skipped_near,
#ifdef VITA_NODISCARD_BLEND
        (unsigned)nodiscard_draws, (unsigned)stock_draws,
#endif
        g_adapter_enabled, (unsigned)g_win.adapter_frames,
        (unsigned)g_win.adapter_steps, (unsigned)g_win.adapter_due,
        (unsigned)g_win.adapter_dropped, (unsigned)g_win.adapter_resync,
        (unsigned)g_win.adapter_start_edges, (unsigned)g_win.adapter_delayed,
        (unsigned)g_win.adapter_multi, (unsigned)g_win.adapter_paused,
        (unsigned long long)g_win.adapter_virtual_ms_last);

#ifdef VITA_OPAQUE_HSR
    if (n > 0 && (size_t)n < sizeof line) {
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '}') {
            line[len - 1] = '\0';
            n = sc_put(line, sizeof line, (int)(len - 1),
                ",\"opaque_hsr\":{\"draws\":%u,\"stock_draws\":%u,"
                "\"triangles\":%llu,\"stock_triangles\":%llu}}",
                (unsigned)g_win.room_opaque_hsr.draws,
                (unsigned)g_win.room_opaque_hsr.stock_draws,
                (unsigned long long)g_win.room_opaque_hsr.triangles,
                (unsigned long long)g_win.room_opaque_hsr.stock_triangles);
        }
    }
#endif
    if (g_emit && n > 0 && (size_t)n < sizeof line)
        g_emit(line);
    sc_reset_window();
}

static void sc_finalize_prev_frame(void)
{
    if (!g_have_prev_frame) return;
    if (g_window_active) {
        if (g_frame_ticks == 0) g_win.no_tick_frames++;
        else if (g_frame_ticks >= 2) g_win.multi_tick_frames++;
    }
    g_have_prev_frame = 0;
}

void sim_cost_init(sim_cost_emit_fn emit)
{
    g_emit = emit;
    g_initialized = 1;
    g_adapter_enabled = 0;
    g_depth = 0;
    g_tick_active = 0;
    g_frame_ticks = 0;
    g_have_prev_frame = 0;
    g_timer_reads_window = 0;
    g_overflows = 0;
    g_unbalanced = 0;
    g_mismatches = 0;
    g_room_active = 0;
    g_room_phase = 0;
    g_room_last = 0;
    g_room_acc_us = 0;
    memset(g_extra_start, 0, sizeof g_extra_start);
    memset(g_extra_active, 0, sizeof g_extra_active);
    g_prev_due = g_prev_dropped = g_prev_resync = g_prev_start_edges = 0;
    g_prev_delayed = g_prev_multi = g_prev_paused = 0;
#ifdef VITA_NODISCARD_BLEND
    g_prev_nodiscard_draws = surface_nodiscard_draws;
    g_prev_stock_draws = surface_stock_draws;
#endif
    sc_reset_window();
}

void sim_cost_set_adapter_enabled(int enabled)
{
    g_adapter_enabled = enabled ? 1 : 0;
}

void sim_cost_frame_begin(uint32_t frame, int32_t scene, int32_t stage,
                          int32_t map_type)
{
    if (!g_initialized) return;
    sc_finalize_prev_frame();

    if (g_window_active &&
        (g_win.scene != (uint32_t)scene ||
         g_win.stage != (uint32_t)stage ||
         g_win.map_type != (uint32_t)map_type))
        sc_flush_window();

    if (g_window_active && g_win.loop_frames >= SIM_COST_WINDOW_FRAMES)
        sc_flush_window();

    if (!g_window_active) {
        sc_reset_window();
        g_win.scene = (uint32_t)scene;
        g_win.stage = (uint32_t)stage;
        g_win.map_type = (uint32_t)map_type;
        g_win.frame_first = frame;
        g_window_active = 1;
    }
    g_win.loop_frames++;
    g_win.frame_last = frame;
    g_frame_ticks = 0;
    g_have_prev_frame = 1;
}

void sim_cost_tick_begin(void)
{
    if (!g_initialized) return;
    if (g_tick_active) {
        /* Previous tick never closed: unwind rather than lose its scopes. */
        g_unbalanced++;
        while (g_depth > 0)
            sim_cost_leave(g_stack[g_depth - 1].bucket);
        g_tick_active = 0;
    }
    g_tick_active = 1;
    g_depth = 0;
    g_tick_root_covered = 0;
    g_tick_id++;
    g_tick_start = sc_now();
}

void sim_cost_tick_end(void)
{
    if (!g_initialized || !g_tick_active) return;
    while (g_depth > 0) {
        g_unbalanced++;
        sim_cost_leave(g_stack[g_depth - 1].bucket);
    }
    uint64_t total = sc_now() - g_tick_start;
    if (g_window_active) {
        g_win.total_us += total;
        g_win.measured_us += g_tick_root_covered;
        g_win.unassigned_us +=
            total >= g_tick_root_covered ? total - g_tick_root_covered : 0;
        g_win.ticks++;
    }
    g_frame_ticks++;
    g_tick_active = 0;
}

void sim_cost_note_adapter_sample(uint32_t frame_steps,
                                  uint32_t due_steps,
                                  uint32_t dropped_steps,
                                  uint32_t resync_events,
                                  uint32_t start_edges,
                                  uint32_t delayed_frames,
                                  uint32_t multi_step_frames,
                                  uint32_t paused_frames,
                                  uint64_t virtual_ms)
{
    if (!g_initialized || !g_window_active) return;
    g_win.adapter_frames++;
    g_win.adapter_steps += frame_steps;
    g_win.adapter_due += due_steps - g_prev_due;
    g_win.adapter_dropped += dropped_steps - g_prev_dropped;
    g_win.adapter_resync += resync_events - g_prev_resync;
    g_win.adapter_start_edges += start_edges - g_prev_start_edges;
    g_win.adapter_delayed += delayed_frames - g_prev_delayed;
    g_win.adapter_multi += multi_step_frames - g_prev_multi;
    g_win.adapter_paused += paused_frames - g_prev_paused;
    g_prev_due = due_steps;
    g_prev_dropped = dropped_steps;
    g_prev_resync = resync_events;
    g_prev_start_edges = start_edges;
    g_prev_delayed = delayed_frames;
    g_prev_multi = multi_step_frames;
    g_prev_paused = paused_frames;
    g_win.adapter_virtual_ms_last = virtual_ms;
}

void sim_cost_enter(int bucket)
{
    if (!g_initialized || !g_tick_active) return;
    if (bucket < 0 || bucket >= SC_COUNT) bucket = 0;
    if (g_depth >= SC_STACK_MAX) {
        g_overflows++;
        return;
    }
    struct sc_frame *f = &g_stack[g_depth++];
    f->bucket = bucket;
    f->t0 = sc_now();
    f->child_us = 0;
    if (g_tick_seen[bucket] != g_tick_id) {
        g_tick_seen[bucket] = g_tick_id;
        if (g_window_active) g_win.bucket_ticks[bucket]++;
    }
}

void sim_cost_leave(int bucket)
{
    (void)bucket;
    if (!g_initialized || !g_tick_active) return;
    if (g_depth <= 0) {
        g_unbalanced++;
        return;
    }
    struct sc_frame *f = &g_stack[--g_depth];
    if (f->bucket != bucket) g_mismatches++;
    uint64_t dt = sc_now() - f->t0;
    int b = f->bucket;
    if (g_window_active) {
        g_win.incl_us[b] += dt;
        g_win.self_us[b] += dt >= f->child_us ? dt - f->child_us : 0;
        g_win.calls[b]++;
    }
    if (g_depth > 0)
        g_stack[g_depth - 1].child_us += dt;
    else
        g_tick_root_covered += dt;
}

void sim_cost_extra_begin(int bucket)
{
    if (!g_initialized || bucket < 0 || bucket >= SC_EXTRA_COUNT) return;
    g_extra_start[bucket] = sc_now();
    g_extra_active[bucket] = 1;
    if (g_window_active) g_win.extra_calls[bucket]++;
}

void sim_cost_extra_end(int bucket)
{
    if (!g_initialized || bucket < 0 || bucket >= SC_EXTRA_COUNT) return;
    if (!g_extra_active[bucket]) return;
    uint64_t dt = sc_now() - g_extra_start[bucket];
    g_extra_start[bucket] = 0;
    g_extra_active[bucket] = 0;
    if (g_window_active) g_win.extra_us[bucket] += dt;
}

static void sc_room_segment(int phase, uint64_t dt)
{
    if (!g_window_active || phase < 0 || phase >= SC_ROOM_COUNT) return;
    g_win.room_phase_us[phase] += dt;
    g_win.room_phase_calls[phase]++;
    g_room_acc_us += dt;
}

void sim_cost_room_begin(void)
{
    if (!g_initialized) return;
    if (g_room_active) {
        g_unbalanced++;
        sim_cost_room_end();
    }
    g_room_active = 1;
    g_room_phase = SC_ROOM_SETUP;
    g_room_last = sc_now();
    g_room_acc_us = 0;
}

void sim_cost_room_phase(int phase)
{
    if (!g_initialized || !g_room_active) return;
    if (phase < 0 || phase >= SC_ROOM_COUNT) {
        g_mismatches++;
        return;
    }
    uint64_t now = sc_now();
    uint64_t dt = now >= g_room_last ? now - g_room_last : 0;
    sc_room_segment(g_room_phase, dt);
    g_room_phase = phase;
    g_room_last = now;
}

void sim_cost_room_end(void)
{
    if (!g_initialized || !g_room_active) {
        if (g_initialized && !g_room_active) g_unbalanced++;
        return;
    }
    uint64_t now = sc_now();
    uint64_t dt = now >= g_room_last ? now - g_room_last : 0;
    sc_room_segment(g_room_phase, dt);
    if (g_window_active) {
        g_win.room_frames++;
        g_win.room_us += g_room_acc_us;
    }
    g_room_active = 0;
    g_room_acc_us = 0;
}

void sim_cost_room_opaque(const sim_cost_opaque *counts)
{
    if (!g_initialized || !g_window_active || !counts) return;
    g_win.room_opaque.classified += counts->classified;
    g_win.room_opaque.gpu += counts->gpu;
    g_win.room_opaque.cpu += counts->cpu;
    g_win.room_opaque.reject_screen += counts->reject_screen;
    g_win.room_opaque.reject_near += counts->reject_near;
    g_win.room_opaque.bounds_hit += counts->bounds_hit;
    g_win.room_opaque.bounds_build += counts->bounds_build;
    g_win.room_opaque.bounds_full += counts->bounds_full;
    g_win.room_opaque.vertices_gpu += counts->vertices_gpu;
    g_win.room_opaque.vertices_cpu += counts->vertices_cpu;
    g_win.room_opaque.vertices_skipped_screen += counts->vertices_skipped_screen;
    g_win.room_opaque.vertices_skipped_near += counts->vertices_skipped_near;
}

#ifdef VITA_OPAQUE_HSR
void sim_cost_room_opaque_hsr(const sim_cost_opaque_hsr *counts)
{
    if (!g_initialized || !g_window_active || !counts) return;
    g_win.room_opaque_hsr.draws += counts->draws;
    g_win.room_opaque_hsr.stock_draws += counts->stock_draws;
    g_win.room_opaque_hsr.triangles += counts->triangles;
    g_win.room_opaque_hsr.stock_triangles += counts->stock_triangles;
}
#endif

void sim_cost_flush(void)
{
    if (!g_initialized) return;
    sc_finalize_prev_frame();
    if (g_window_active) sc_flush_window();
}

void sim_cost_shutdown(void)
{
    if (!g_initialized) return;
    sc_finalize_prev_frame();
    if (g_window_active) sc_flush_window();
    g_initialized = 0;
}

#endif /* VITA_SIM_COST */
