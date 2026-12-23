/*
 * mem_trace.h — VITA_MEM_TRACE: bounded, low-overhead record of free
 * memory and its low points.
 *
 * What it does
 *   - Samples free user and CDRAM bytes through an injected callback on a
 *     coarse cadence (default every 30 frames), on scene/map/stage changes,
 *     at explicit checkpoints (preload phases, shutdown) and at allocation /
 *     fallback failures.  It never calls any file API itself.
 *   - Keeps the current value, the minimum free value since the last
 *     checkpoint and the minimum free value of the whole run (the genuine
 *     high-water mark = highest used memory observed).
 *   - Emits compact numeric JSON lines through an injected callback only
 *     for events: baseline, scene change, preload checkpoint, low-water
 *     crossing/recovery, failure (rate limited) and shutdown.  There is no
 *     per-frame emit or disk I/O, and no heap allocation in this module.
 *   - A failed memory read is counted (read_errors) and never fabricates a
 *     zero/low sample; later events still include the last good values and
 *     the read-error count.
 *
 * Production wiring lives in main.c (sceKernelGetFreeMemorySize + boot_event
 * callbacks); scene_pause.c adds the preload progress/failure hooks.  This
 * file is pure C and host-testable with synthetic memory callbacks.
 */
#ifndef OPENRECET_VITA_MEM_TRACE_H
#define OPENRECET_VITA_MEM_TRACE_H

#include <stdint.h>

#define MEM_TRACE_SCHEMA "mem_trace.v1"
#define MEM_TRACE_SAMPLE_INTERVAL_DEFAULT   30u
#define MEM_TRACE_LOW_USER_DEFAULT          (16u * 1024u * 1024u)
#define MEM_TRACE_LOW_CDRAM_DEFAULT         (12u * 1024u * 1024u)
#define MEM_TRACE_CRIT_CDRAM_DEFAULT        (8u * 1024u * 1024u)
#define MEM_TRACE_HYSTERESIS_DEFAULT        (2u * 1024u * 1024u)
#define MEM_TRACE_FAIL_INTERVAL_DEFAULT     15u

/* low_flags bits */
#define MEM_TRACE_LOW_USER  1u
#define MEM_TRACE_LOW_CDRAM 2u
#define MEM_TRACE_CRIT_CDRAM 4u

/* Failure codes recorded with the free-memory sample at the failure. */
enum {
    MEM_TRACE_FAIL_NONE = 0,
    MEM_TRACE_FAIL_EARLY_INIT = 1,       /* begin cb: invalid destination/dims */
    MEM_TRACE_FAIL_EARLY_ALLOC = 2,      /* begin cb: sprite_stage_begin failed */
    MEM_TRACE_FAIL_EARLY_DECODE = 3,     /* fill cb: sprite_asset_load failed */
    MEM_TRACE_FAIL_EARLY_COPY = 4,       /* fill cb: row copy failed */
    MEM_TRACE_FAIL_EARLY_PUBLISH = 5,    /* publish cb: commit failed */
    MEM_TRACE_FAIL_WORKER_CREATE = 6,    /* pause_early_create failed */
    MEM_TRACE_FAIL_FALLBACK_LOAD = 7,    /* Ensure fallback slot load failed */
    MEM_TRACE_FAIL_GUARD_ABANDON = 8     /* reserve guard abandoned empty slots */
};

typedef struct mem_trace_mem {
    uint32_t free_user;
    uint32_t free_cdram;
    uint32_t total_user;   /* optional, 0 when unknown */
    uint32_t total_cdram;  /* optional, 0 when unknown */
} mem_trace_mem;

typedef struct mem_trace_ops {
    /* Return non-zero and fill *out on success; 0 on query failure. */
    int (*read_memory)(mem_trace_mem *out, void *user);
    /* Called only for emitted event lines.  durable=1 asks the caller for a
     * synchronous event (failures/shutdown); 0 can use the existing async
     * logger queue.  The line is valid only during the callback. */
    void (*emit)(const char *line, int durable, void *user);
    void *user;
} mem_trace_ops;

typedef struct mem_trace_config {
    uint32_t sample_interval;        /* frames, 0 = default 30 */
    uint32_t low_user_bytes;         /* 0 = default 16 MiB */
    uint32_t low_cdram_bytes;        /* 0 = default 12 MiB */
    uint32_t critical_cdram_bytes;   /* 0 = default 8 MiB */
    uint32_t hysteresis_bytes;       /* 0 = default 2 MiB */
    uint32_t failure_interval_frames;/* 0 = default 15 (max 1 emit per interval) */
} mem_trace_config;

typedef struct mem_trace_stats {
    uint32_t frames;
    uint32_t samples;
    uint32_t window_samples;
    uint32_t read_errors;
    uint32_t scene_changes;
    uint32_t checkpoints;
    uint32_t low_events;
    uint32_t recover_events;
    uint32_t failure_calls;
    uint32_t failure_emits;
    uint32_t failures_suppressed;
    uint32_t emits;
    uint32_t shutdowns;
    uint32_t guard_abandons;
    uint32_t last_fail_code;
    uint32_t last_fail_slot;
} mem_trace_stats;

typedef struct mem_trace {
    mem_trace_ops ops;
    mem_trace_config cfg;
    mem_trace_stats stats;

    int initialized;
    int shutdown;
    int have_sample;       /* at least one successful read in this run */
    int have_current;      /* last read succeeded */
    uint32_t free_user;
    uint32_t free_cdram;
    uint32_t total_user;
    uint32_t total_cdram;
    uint32_t base_user;
    uint32_t base_cdram;
    uint32_t min_user;     /* all-time minimum free (high-water) */
    uint32_t min_cdram;
    uint32_t win_min_user; /* minimum free since last checkpoint */
    uint32_t win_min_cdram;

    int scene;
    int map_type;
    int stage;
    int prev_scene;
    int prev_map_type;
    int prev_stage;
    uint32_t busy;
    uint32_t last_frame;
    uint32_t frames_since_sample;
    uint32_t low_flags;

    int have_failure_emit;
    uint32_t last_failure_emit_frame;
    int last_fail_code;
    int last_fail_slot;
} mem_trace;

void mem_trace_default_config(mem_trace_config *cfg);
int  mem_trace_init(mem_trace *m, const mem_trace_ops *ops,
                    const mem_trace_config *cfg);
void mem_trace_frame(mem_trace *m, uint32_t frame, int scene, int map_type,
                     int stage, int busy);
void mem_trace_checkpoint(mem_trace *m, uint32_t frame, const char *kind);
int  mem_trace_sample_now(mem_trace *m, uint32_t frame);
void mem_trace_failure(mem_trace *m, uint32_t frame, int code, int slot);
void mem_trace_abandon(mem_trace *m, uint32_t frame, int abandoned);
void mem_trace_shutdown(mem_trace *m, uint32_t frame);
void mem_trace_get_stats(const mem_trace *m, mem_trace_stats *out);

/* Production singleton helpers (used only when VITA_MEM_TRACE is defined). */
void mem_trace_prod_init(const mem_trace_ops *ops);
void mem_trace_prod_frame(uint32_t frame, int scene, int map_type, int stage,
                          int busy);
void mem_trace_prod_checkpoint(uint32_t frame, const char *kind);
int  mem_trace_prod_sample_now(void);
void mem_trace_prod_failure(int code, int slot);
void mem_trace_prod_abandon(int abandoned);
void mem_trace_prod_shutdown(void);
int  mem_trace_prod_ready(void);

#endif /* OPENRECET_VITA_MEM_TRACE_H */
