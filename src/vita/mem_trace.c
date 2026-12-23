/* mem_trace.c — see mem_trace.h.  Pure C, no OS/file calls, no allocation. */
#include "mem_trace.h"

#include <stdio.h>
#include <string.h>

static uint32_t cfg_or(uint32_t value, uint32_t fallback)
{
    return value ? value : fallback;
}

void mem_trace_default_config(mem_trace_config *cfg)
{
    if (!cfg) return;
    cfg->sample_interval = MEM_TRACE_SAMPLE_INTERVAL_DEFAULT;
    cfg->low_user_bytes = MEM_TRACE_LOW_USER_DEFAULT;
    cfg->low_cdram_bytes = MEM_TRACE_LOW_CDRAM_DEFAULT;
    cfg->critical_cdram_bytes = MEM_TRACE_CRIT_CDRAM_DEFAULT;
    cfg->hysteresis_bytes = MEM_TRACE_HYSTERESIS_DEFAULT;
    cfg->failure_interval_frames = MEM_TRACE_FAIL_INTERVAL_DEFAULT;
}

static void copy_kind(char *dst, size_t cap, const char *kind)
{
    if (!cap) return;
    if (!kind) kind = "checkpoint";
    size_t n = 0;
    while (kind[n] && n + 1 < cap) {
        const char c = kind[n];
        const int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_' || c == '-';
        dst[n] = ok ? c : '_';
        ++n;
    }
    dst[n] = '\0';
}

static void emit_line(mem_trace *m, uint32_t frame, const char *kind,
                      int durable, int code, int slot)
{
    if (!m || !m->ops.emit) return;
    char kbuf[32];
    copy_kind(kbuf, sizeof kbuf, kind ? kind : "checkpoint");
    const uint32_t cur_u = (m->have_sample && m->have_current) ? m->free_user : 0u;
    const uint32_t cur_c = (m->have_sample && m->have_current) ? m->free_cdram : 0u;
    const uint32_t base_u = m->have_sample ? m->base_user : 0u;
    const uint32_t base_c = m->have_sample ? m->base_cdram : 0u;
    const uint32_t min_u = m->have_sample ? m->min_user : 0u;
    const uint32_t min_c = m->have_sample ? m->min_cdram : 0u;
    const uint32_t win_u = m->have_sample ? m->win_min_user : 0u;
    const uint32_t win_c = m->have_sample ? m->win_min_cdram : 0u;
    char line[768];
    const int n = snprintf(line, sizeof line,
        "{\"event\":\"mem_trace\",\"schema\":\"%s\",\"kind\":\"%s\","
        "\"frame\":%u,\"scene\":%d,\"map_type\":%d,\"stage\":%d,"
        "\"prev_scene\":%d,\"prev_map_type\":%d,\"prev_stage\":%d,"
        "\"busy\":%u,\"free_user\":%u,\"free_cdram\":%u,"
        "\"base_user\":%u,\"base_cdram\":%u,"
        "\"min_user\":%u,\"min_cdram\":%u,"
        "\"win_min_user\":%u,\"win_min_cdram\":%u,"
        "\"samples\":%u,\"win_samples\":%u,\"read_errors\":%u,"
        "\"low_flags\":%u,\"failures\":%u,\"failure_emits\":%u,"
        "\"suppressed\":%u,\"code\":%d,\"slot\":%d}",
        MEM_TRACE_SCHEMA, kbuf, frame, m->scene, m->map_type, m->stage,
        m->prev_scene, m->prev_map_type, m->prev_stage, m->busy,
        cur_u, cur_c, base_u, base_c, min_u, min_c, win_u, win_c,
        m->stats.samples, m->stats.window_samples, m->stats.read_errors,
        m->low_flags, m->stats.failure_calls, m->stats.failure_emits,
        m->stats.failures_suppressed, code, slot);
    if (n > 0 && (size_t)n < sizeof line) {
        m->stats.emits++;
        m->ops.emit(line, durable, m->ops.user);
    }
}

static int take_sample(mem_trace *m)
{
    mem_trace_mem mem;
    memset(&mem, 0, sizeof mem);
    if (!m->ops.read_memory) {
        m->stats.read_errors++;
        return 0;
    }
    if (!m->ops.read_memory(&mem, m->ops.user)) {
        m->stats.read_errors++;
        return 0;
    }
    m->free_user = mem.free_user;
    m->free_cdram = mem.free_cdram;
    m->total_user = mem.total_user;
    m->total_cdram = mem.total_cdram;
    m->have_current = 1;
    if (!m->have_sample) {
        m->have_sample = 1;
        m->base_user = mem.free_user;
        m->base_cdram = mem.free_cdram;
        m->min_user = mem.free_user;
        m->min_cdram = mem.free_cdram;
        m->win_min_user = mem.free_user;
        m->win_min_cdram = mem.free_cdram;
    } else {
        if (mem.free_user < m->min_user) m->min_user = mem.free_user;
        if (mem.free_cdram < m->min_cdram) m->min_cdram = mem.free_cdram;
        if (mem.free_user < m->win_min_user) m->win_min_user = mem.free_user;
        if (mem.free_cdram < m->win_min_cdram) m->win_min_cdram = mem.free_cdram;
    }
    m->stats.samples++;
    m->stats.window_samples++;
    return 1;
}

static void reset_window(mem_trace *m)
{
    if (m->have_sample && m->have_current) {
        m->win_min_user = m->free_user;
        m->win_min_cdram = m->free_cdram;
    } else if (m->have_sample) {
        m->win_min_user = m->min_user;
        m->win_min_cdram = m->min_cdram;
    } else {
        m->win_min_user = 0;
        m->win_min_cdram = 0;
    }
    m->stats.window_samples = 0;
}

static void check_low(mem_trace *m, uint32_t frame)
{
    if (!m->have_sample || !m->have_current) return;
    uint32_t flags = 0;
    if (m->free_user < m->cfg.low_user_bytes) flags |= MEM_TRACE_LOW_USER;
    if (m->free_cdram < m->cfg.low_cdram_bytes) flags |= MEM_TRACE_LOW_CDRAM;
    if (m->free_cdram < m->cfg.critical_cdram_bytes) flags |= MEM_TRACE_CRIT_CDRAM;
    if ((flags & ~m->low_flags) != 0u) {
        m->low_flags = flags;
        m->stats.low_events++;
        emit_line(m, frame, "low_water", 0, -1, -1);
        return;
    }
    if (m->low_flags != 0u && flags == 0u) {
        const uint64_t u_hi = (uint64_t)m->cfg.low_user_bytes +
                              (uint64_t)m->cfg.hysteresis_bytes;
        const uint64_t c_hi = (uint64_t)m->cfg.low_cdram_bytes +
                              (uint64_t)m->cfg.hysteresis_bytes;
        const uint64_t cc_hi = (uint64_t)m->cfg.critical_cdram_bytes +
                               (uint64_t)m->cfg.hysteresis_bytes;
        if ((uint64_t)m->free_user > u_hi &&
            (uint64_t)m->free_cdram > c_hi &&
            (uint64_t)m->free_cdram > cc_hi) {
            m->low_flags = 0;
            m->stats.recover_events++;
            emit_line(m, frame, "low_recovered", 0, -1, -1);
        }
    }
}

int mem_trace_init(mem_trace *m, const mem_trace_ops *ops,
                   const mem_trace_config *cfg)
{
    if (!m || !ops) return 0;
    memset(m, 0, sizeof *m);
    m->ops = *ops;
    mem_trace_default_config(&m->cfg);
    if (cfg) {
        m->cfg.sample_interval = cfg_or(cfg->sample_interval,
                                        MEM_TRACE_SAMPLE_INTERVAL_DEFAULT);
        m->cfg.low_user_bytes = cfg_or(cfg->low_user_bytes,
                                       MEM_TRACE_LOW_USER_DEFAULT);
        m->cfg.low_cdram_bytes = cfg_or(cfg->low_cdram_bytes,
                                        MEM_TRACE_LOW_CDRAM_DEFAULT);
        m->cfg.critical_cdram_bytes = cfg_or(cfg->critical_cdram_bytes,
                                             MEM_TRACE_CRIT_CDRAM_DEFAULT);
        m->cfg.hysteresis_bytes = cfg_or(cfg->hysteresis_bytes,
                                         MEM_TRACE_HYSTERESIS_DEFAULT);
        m->cfg.failure_interval_frames = cfg_or(cfg->failure_interval_frames,
                                                MEM_TRACE_FAIL_INTERVAL_DEFAULT);
    }
    if (m->cfg.critical_cdram_bytes > m->cfg.low_cdram_bytes)
        m->cfg.critical_cdram_bytes = m->cfg.low_cdram_bytes;
    m->scene = 0;
    m->map_type = 0;
    m->stage = 0;
    m->prev_scene = -1;
    m->prev_map_type = -1;
    m->prev_stage = -1;
    m->initialized = 1;
    m->busy = 0;
    m->last_frame = 0;
    m->frames_since_sample = 0;
    (void)take_sample(m);
    emit_line(m, 0, "baseline", 0, -1, -1);
    reset_window(m);
    return 1;
}

void mem_trace_frame(mem_trace *m, uint32_t frame, int scene, int map_type,
                     int stage, int busy)
{
    if (!m || !m->initialized || m->shutdown) return;
    m->last_frame = frame;
    m->busy = busy ? 1u : 0u;
    m->stats.frames++;
    const int changed = (m->scene != scene || m->map_type != map_type ||
                         m->stage != stage ||
                         m->prev_scene < 0 || m->prev_map_type < 0 ||
                         m->prev_stage < 0);
    if (changed) {
        const int old_scene = m->prev_scene;
        const int old_map = m->prev_map_type;
        const int old_stage = m->prev_stage;
        m->scene = scene;
        m->map_type = map_type;
        m->stage = stage;
        /* Keep prev_* as the previous tuple while emitting the scene line. */
        m->prev_scene = old_scene;
        m->prev_map_type = old_map;
        m->prev_stage = old_stage;
        (void)take_sample(m);
        check_low(m, frame);
        emit_line(m, frame, "scene", 0, -1, -1);
        m->stats.scene_changes++;
        m->stats.checkpoints++;
        m->prev_scene = scene;
        m->prev_map_type = map_type;
        m->prev_stage = stage;
        reset_window(m);
        m->frames_since_sample = 0;
        return;
    }
    m->scene = scene;
    m->map_type = map_type;
    m->stage = stage;
    m->frames_since_sample++;
    if (m->frames_since_sample >= m->cfg.sample_interval) {
        m->frames_since_sample = 0;
        if (take_sample(m))
            check_low(m, frame);
    }
}

void mem_trace_checkpoint(mem_trace *m, uint32_t frame, const char *kind)
{
    if (!m || !m->initialized || m->shutdown) return;
    if (frame > m->last_frame) m->last_frame = frame;
    (void)take_sample(m);
    check_low(m, frame);
    m->stats.checkpoints++;
    emit_line(m, frame, kind ? kind : "checkpoint", 0, -1, -1);
    reset_window(m);
}

int mem_trace_sample_now(mem_trace *m, uint32_t frame)
{
    if (!m || !m->initialized || m->shutdown) return 0;
    if (frame > m->last_frame) m->last_frame = frame;
    const int ok = take_sample(m);
    if (ok) check_low(m, frame);
    return ok;
}

void mem_trace_failure(mem_trace *m, uint32_t frame, int code, int slot)
{
    if (!m || !m->initialized || m->shutdown) return;
    if (frame > m->last_frame) m->last_frame = frame;
    m->stats.failure_calls++;
    const int read_ok = take_sample(m);
    if (read_ok) check_low(m, frame);
    int allowed = 1;
    if (m->have_failure_emit) {
        const uint32_t gap = (frame >= m->last_failure_emit_frame)
            ? (frame - m->last_failure_emit_frame) : 0u;
        allowed = (frame < m->last_failure_emit_frame) ||
                  (gap >= m->cfg.failure_interval_frames);
    }
    if (!allowed) {
        m->stats.failures_suppressed++;
        return;
    }
    m->have_failure_emit = 1;
    m->last_failure_emit_frame = frame;
    m->last_fail_code = code;
    m->last_fail_slot = slot;
    m->stats.last_fail_code = (uint32_t)code;
    m->stats.last_fail_slot = (uint32_t)slot;
    m->stats.failure_emits++;
    emit_line(m, frame, "failure", 1, code, slot);
}

void mem_trace_abandon(mem_trace *m, uint32_t frame, int abandoned)
{
    if (!m || !m->initialized || m->shutdown || abandoned <= 0) return;
    if (frame > m->last_frame) m->last_frame = frame;
    m->stats.guard_abandons += (uint32_t)abandoned;
    m->stats.failure_calls++;
    const int read_ok = take_sample(m);
    if (read_ok) check_low(m, frame);
    int allowed = 1;
    if (m->have_failure_emit) {
        const uint32_t gap = (frame >= m->last_failure_emit_frame)
            ? (frame - m->last_failure_emit_frame) : 0u;
        allowed = (frame < m->last_failure_emit_frame) ||
                  (gap >= m->cfg.failure_interval_frames);
    }
    if (!allowed) {
        m->stats.failures_suppressed++;
        return;
    }
    m->have_failure_emit = 1;
    m->last_failure_emit_frame = frame;
    m->last_fail_code = MEM_TRACE_FAIL_GUARD_ABANDON;
    m->last_fail_slot = abandoned;
    m->stats.last_fail_code = MEM_TRACE_FAIL_GUARD_ABANDON;
    m->stats.last_fail_slot = (uint32_t)abandoned;
    m->stats.failure_emits++;
    emit_line(m, frame, "failure", 1, MEM_TRACE_FAIL_GUARD_ABANDON, abandoned);
}

void mem_trace_shutdown(mem_trace *m, uint32_t frame)
{
    if (!m || !m->initialized || m->shutdown) return;
    if (frame > m->last_frame) m->last_frame = frame;
    (void)take_sample(m);
    check_low(m, m->last_frame);
    emit_line(m, m->last_frame, "shutdown", 1, -1, -1);
    m->stats.shutdowns++;
    m->shutdown = 1;
}

void mem_trace_get_stats(const mem_trace *m, mem_trace_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!m) return;
    *out = m->stats;
}

/* ── production singleton helpers ───────────────────────────────────── */

static mem_trace g_mem_prod;
static int g_mem_prod_ready;

void mem_trace_prod_init(const mem_trace_ops *ops)
{
    if (!ops) return;
    g_mem_prod_ready = 0;
    if (mem_trace_init(&g_mem_prod, ops, NULL))
        g_mem_prod_ready = 1;
}

void mem_trace_prod_frame(uint32_t frame, int scene, int map_type, int stage,
                          int busy)
{
    if (g_mem_prod_ready)
        mem_trace_frame(&g_mem_prod, frame, scene, map_type, stage, busy);
}

void mem_trace_prod_checkpoint(uint32_t frame, const char *kind)
{
    if (g_mem_prod_ready)
        mem_trace_checkpoint(&g_mem_prod, frame, kind);
}

int mem_trace_prod_sample_now(void)
{
    if (!g_mem_prod_ready) return 0;
    return mem_trace_sample_now(&g_mem_prod, g_mem_prod.last_frame);
}

void mem_trace_prod_failure(int code, int slot)
{
    if (g_mem_prod_ready)
        mem_trace_failure(&g_mem_prod, g_mem_prod.last_frame, code, slot);
}

void mem_trace_prod_abandon(int abandoned)
{
    if (g_mem_prod_ready)
        mem_trace_abandon(&g_mem_prod, g_mem_prod.last_frame, abandoned);
}

void mem_trace_prod_shutdown(void)
{
    if (!g_mem_prod_ready) return;
    mem_trace_shutdown(&g_mem_prod, g_mem_prod.last_frame);
    g_mem_prod_ready = 0;
}

int mem_trace_prod_ready(void)
{
    return g_mem_prod_ready;
}
