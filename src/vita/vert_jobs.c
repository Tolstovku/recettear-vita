/*
 * vert_jobs.c — VITA_DEFER_VERTS (revision 2) worker queue.
 *
 * One frame-long batch: the first submitted job opens it, the worker drains
 * it with a bounded poll and then sleeps on the semaphore/condvar, and
 * vert_jobs_join() (EndScene / true hazards) claims all remaining READY jobs
 * on the main thread before waiting only for jobs already executing.
 */
#include "vert_jobs.h"

#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if defined(__vita__)
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#ifndef SCE_KERNEL_CPU_MASK_USER_2
#define SCE_KERNEL_CPU_MASK_USER_2 0x00040000u
#endif
#ifndef SCE_KERNEL_CPU_MASK_USER_1
#define SCE_KERNEL_CPU_MASK_USER_1 0x00020000u
#endif
#ifndef SCE_KERNEL_CPU_MASK_USER_0
#define SCE_KERNEL_CPU_MASK_USER_0 0x00010000u
#endif
#ifndef SCE_KERNEL_CPU_MASK_USER_ALL
#define SCE_KERNEL_CPU_MASK_USER_ALL \
    (SCE_KERNEL_CPU_MASK_USER_0 | SCE_KERNEL_CPU_MASK_USER_1 | \
     SCE_KERNEL_CPU_MASK_USER_2)
#endif
#else
#include <pthread.h>
#include <time.h>
#include <sched.h>
#endif

#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
#include "light_geom.h"
#endif

#define VJ_SLOT_FREE   0
#define VJ_SLOT_READY  1
#define VJ_SLOT_WORKER 2
#define VJ_SLOT_MAIN   3
#define VJ_SLOT_DONE   4

/* Legal Vita user thread priority range (64 most urgent, 191 least). */
#define VJ_PRIORITY_USER_MIN 64
#define VJ_PRIORITY_USER_MAX 191

enum vert_job_kind {
    VJ_KIND_COLOUR = 1,
    VJ_KIND_PREP = 2,
    VJ_KIND_PREP_REUSED = 3,
    VJ_KIND_PREP_GEOM = 4
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    , VJ_KIND_MODEL = 5
#endif
};

typedef struct vert_job {
    uint8_t kind;
    uint8_t has_light;
    uint16_t reserved;
    int count;
    const mesh_vertex *vertices;
    const void *uv;
    unsigned uv_stride;
    const void *geom;
    const surface_reuse_vertex *reuse_src;
    const scene1_maplight_values_t *light_ptr; /* negative-control build only */
    void *dst;
    float wvp[16];
    float world[16];
    scene1_maplight_values_t light;
    scene1_fog_values fog;
    float emission[3];
    float inv;
    float alpha;
    int alpha_pass;
    int fog_enabled;
    int mode;
    int table_factor;
    int mover_flash;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    int geom_dot_fresh;
#endif
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    vert_model_job model;
#endif
} vert_job;

typedef struct vert_job_slot {
    volatile int state;
    uint32_t vertices;
    vert_job job;
} vert_job_slot;

typedef struct vert_stream_entry {
    surface_reuse_key key;
    unsigned epoch;
    surface_reuse_vertex *stream;
} vert_stream_entry;

static vert_job_slot s_ring[VERT_JOBS_RING];
static vert_stream_entry s_streams[VERT_JOBS_STREAM_ENTRIES];
static int s_stream_count;

/* Worker-private final-colour scratch (main and each worker are distinct so
 * concurrent execution never shares scratch). */
static surface_reuse_vertex s_worker_scratch[VERT_JOBS_WORKERS][VERT_JOBS_SCRATCH_VERTS];
static surface_reuse_vertex s_main_scratch[VERT_JOBS_SCRATCH_VERTS];

static volatile int s_batch_active;
static volatile uint32_t s_batch_gen;
static volatile uint32_t s_produced;
static volatile uint32_t s_closed_gen;
static uint32_t s_used_prev;          /* slots touched by the previous batch */
static volatile int s_stop;
static volatile uint32_t s_wake_gen;  /* host condvar token */
static volatile int s_asleep[VERT_JOBS_WORKERS];
#if VERT_JOBS_WORKERS > 1
static volatile uint32_t s_ready_jobs; /* READY slots still unclaimed */
#endif
static int s_initialized;
static int s_thread_up;
#if VERT_JOBS_WORKERS > 1 || \
    (defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS)
static int s_workers_up;
static int s_worker_error;
#endif
static int s_main_priority;
static int s_worker_priority;
static int s_main_affinity;

static vert_jobs_stats s_stats;

#if defined(__vita__)
static SceUID s_sem[VERT_JOBS_WORKERS];
static SceUID s_thread[VERT_JOBS_WORKERS];
#else
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
#if VERT_JOBS_WORKERS > 1
static pthread_cond_t s_wait_cond[VERT_JOBS_WORKERS];
#else
static pthread_cond_t s_cond = PTHREAD_COND_INITIALIZER;
#endif
static int s_lock_ready;
static pthread_t s_thread[VERT_JOBS_WORKERS];
#endif

#if defined(VERT_JOBS_HOST_TEST)
static volatile uint32_t s_test_delay_us;
static volatile int s_test_pause;
static volatile int s_test_hold_worker;
static volatile int s_test_worker_held;
static volatile int s_worker_alive;
static volatile uint64_t s_test_clock_reads;
#if VERT_JOBS_WORKERS > 1
static volatile unsigned s_test_hold_mask;
static volatile unsigned s_test_held_mask;
#endif
#endif

/* ---- clock / pause --------------------------------------------------- */

static uint64_t vj_raw_now_us(void)
{
#if defined(__vita__)
    return (uint64_t)sceKernelGetProcessTimeWide();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

/* Production clock read helper: sceKernelGetProcessTimeWide on Vita.
 * Called at worker burst start/end, around the main run and wait phases at
 * join, and only every few hundred spins inside the bounded polls. */
static uint64_t vj_now_us(void)
{
#if defined(VERT_JOBS_HOST_TEST)
    __atomic_fetch_add(&s_test_clock_reads, 1, __ATOMIC_RELAXED);
#endif
    return vj_raw_now_us();
}

static inline void vj_cpu_yield(void)
{
#if defined(__arm__) || defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("pause" ::: "memory");
#else
    __asm__ volatile("" ::: "memory");
#endif
}

static void vj_sleep_us(unsigned us)
{
#if defined(__vita__)
    (void)sceKernelDelayThread((SceUInt)us);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(us / 1000000u);
    ts.tv_nsec = (long)((us % 1000000u) * 1000u);
    if (nanosleep(&ts, NULL) != 0) (void)sched_yield();
#endif
}

static int vj_clamp_priority(int p)
{
    if (p < VJ_PRIORITY_USER_MIN) return VJ_PRIORITY_USER_MIN;
    if (p > VJ_PRIORITY_USER_MAX) return VJ_PRIORITY_USER_MAX;
    return p;
}

/* ---- job snapshot / execution --------------------------------------- */

static void vj_snapshot_in(vert_job *j, const surface_prep_in *in)
{
    j->has_light = in->light != NULL;
    j->count = in->count;
    j->vertices = in->vertices;
    j->uv = in->uv;
    j->uv_stride = in->uv_stride;
    j->alpha = in->alpha;
    j->alpha_pass = in->alpha_pass;
    j->fog_enabled = in->fog_enabled;
    j->fog = in->fog;
    j->emission[0] = in->emission[0];
    j->emission[1] = in->emission[1];
    j->emission[2] = in->emission[2];
    j->inv = in->inv;
    j->mode = in->mode;
    j->table_factor = in->table_factor;
    j->mover_flash = in->mover_flash;
    if (in->wvp) memcpy(j->wvp, in->wvp, sizeof j->wvp);
    else memset(j->wvp, 0, sizeof j->wvp);
    if (in->world) memcpy(j->world, in->world, sizeof j->world);
    else memset(j->world, 0, sizeof j->world);
    j->light_ptr = NULL;
    if (in->light) j->light = *in->light;
    else memset(&j->light, 0, sizeof j->light);
    j->reserved = 0;
}

static void vj_build_in(const vert_job *j,
                        const scene1_maplight_values_t *light,
                        surface_prep_in *in)
{
    memset(in, 0, sizeof *in);
    in->wvp = j->wvp;
    in->world = j->world;
    in->vertices = j->vertices;
    in->uv = j->uv;
    in->uv_stride = j->uv_stride;
    in->count = j->count;
    in->alpha = j->alpha;
    in->alpha_pass = j->alpha_pass;
    in->fog_enabled = j->fog_enabled;
    in->light = j->has_light ? light : NULL;
    in->fog = j->fog;
    in->emission[0] = j->emission[0];
    in->emission[1] = j->emission[1];
    in->emission[2] = j->emission[2];
    in->inv = j->inv;
    in->mode = j->mode;
    in->table_factor = j->table_factor;
    in->mover_flash = j->mover_flash;
}

static void vj_execute(const vert_job *j, surface_reuse_vertex *scratch)
{
    surface_prep_in in;
    const scene1_maplight_values_t *light = &j->light;
    vj_build_in(j, light, &in);
    switch (j->kind) {
    case VJ_KIND_COLOUR:
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
        if (j->geom && j->dst)
            surface_geom_final_build_fresh(&in,
                (const surface_geom_vertex *)j->geom,
                (surface_reuse_vertex *)j->dst, j->geom_dot_fresh);
#else
        if (j->geom && j->dst)
            surface_geom_final_build(&in,
                (const surface_geom_vertex *)j->geom,
                (surface_reuse_vertex *)j->dst);
#endif
#endif
        break;
    case VJ_KIND_PREP:
        if (j->dst) (void)surface_prep(&in, (surface_vertex *)j->dst);
        break;
    case VJ_KIND_PREP_REUSED:
        if (j->dst && j->reuse_src)
            (void)surface_prep_reused(&in, j->reuse_src,
                                      (surface_vertex *)j->dst);
        break;
    case VJ_KIND_PREP_GEOM:
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
        if (j->geom && j->dst && scratch && j->count > 0) {
            int chunk = (int)VERT_JOBS_SCRATCH_VERTS;
            for (int off = 0; off < j->count; off += chunk) {
                int n = j->count - off;
                if (n > chunk) n = chunk;
                surface_prep_in sub = in;
                sub.vertices = j->vertices + off;
                sub.uv = (const uint8_t *)j->uv +
                         (size_t)off * (size_t)j->uv_stride;
                sub.count = n;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
                surface_geom_final_build_fresh(&sub,
                    (const surface_geom_vertex *)j->geom + off,
                    scratch, j->geom_dot_fresh);
#else
                surface_geom_final_build(&sub,
                    (const surface_geom_vertex *)j->geom + off, scratch);
#endif
                (void)surface_prep_reused(&sub, scratch,
                                          (surface_vertex *)j->dst + off);
            }
        }
#endif
        break;
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    case VJ_KIND_MODEL:
        vert_model_job_run(&j->model);
        break;
#endif
    default:
        break;
    }
}

static void vj_account_job(const vert_job *j, int worker)
{
    uint64_t v = (uint64_t)j->count;
    __atomic_fetch_add(&s_stats.jobs, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&s_stats.vertices, v, __ATOMIC_RELAXED);
    if (worker) {
#if VERT_JOBS_WORKERS > 1
        __atomic_fetch_add(&s_stats.jobs_worker, 1, __ATOMIC_SEQ_CST);
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
        if (worker > 1)
            __atomic_fetch_add(&s_stats.jobs_worker1, 1, __ATOMIC_SEQ_CST);
#endif
        __atomic_fetch_add(&s_stats.vertices_worker, v, __ATOMIC_RELAXED);
#else
        __atomic_fetch_add(&s_stats.jobs_worker, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_worker, v, __ATOMIC_RELAXED);
#endif
    } else {
        __atomic_fetch_add(&s_stats.jobs_main, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_main, v, __ATOMIC_RELAXED);
    }
    switch (j->kind) {
    case VJ_KIND_COLOUR:
        __atomic_fetch_add(&s_stats.jobs_colour, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_colour, v, __ATOMIC_RELAXED);
        break;
    case VJ_KIND_PREP:
        __atomic_fetch_add(&s_stats.jobs_prep, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_prep, v, __ATOMIC_RELAXED);
        break;
    case VJ_KIND_PREP_REUSED:
        __atomic_fetch_add(&s_stats.jobs_prep_reused, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_prep_reused, v, __ATOMIC_RELAXED);
        break;
    case VJ_KIND_PREP_GEOM:
        __atomic_fetch_add(&s_stats.jobs_prep_geom, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s_stats.vertices_prep_geom, v, __ATOMIC_RELAXED);
        break;
    default:
        break;
    }
}

/* ---- ring / batch / worker sleep ------------------------------------ */

static void vj_reset_streams(void) { s_stream_count = 0; }

static void vj_open_batch(void)
{
    uint32_t prev = s_used_prev;
    for (uint32_t i = 0; i < prev; i++)
        __atomic_store_n(&s_ring[i].state, VJ_SLOT_FREE, __ATOMIC_RELAXED);
    s_used_prev = 0;
    uint32_t gen = __atomic_add_fetch(&s_batch_gen, 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_closed_gen, gen - 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_produced, 0, __ATOMIC_SEQ_CST);
#if VERT_JOBS_WORKERS > 1
    __atomic_store_n(&s_ready_jobs, 0, __ATOMIC_SEQ_CST);
#endif
    __atomic_store_n(&s_batch_active, 1, __ATOMIC_SEQ_CST);
    vj_reset_streams();
}

static int vj_claim_slot(int worker, uint32_t *cursor)
{
    uint32_t prod = __atomic_load_n(&s_produced, __ATOMIC_ACQUIRE);
    for (uint32_t i = *cursor; i < prod; i++) {
        vert_job_slot *s = &s_ring[i];
        int expect = VJ_SLOT_READY;
        int wanted = worker ? VJ_SLOT_WORKER : VJ_SLOT_MAIN;
        if (__atomic_compare_exchange_n(&s->state, &expect, wanted, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
#if VERT_JOBS_WORKERS > 1
            __atomic_fetch_sub(&s_ready_jobs, 1, __ATOMIC_RELAXED);
#endif
            *cursor = i + 1u;
            return (int)i;
        }
        if (expect >= VJ_SLOT_WORKER) *cursor = i + 1u;
    }
    return -1;
}

static int vj_has_new_work(uint32_t seen_gen, uint32_t cursor)
{
    if (__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) return 1;
    if (!__atomic_load_n(&s_batch_active, __ATOMIC_SEQ_CST)) return 0;
    uint32_t gen = __atomic_load_n(&s_batch_gen, __ATOMIC_SEQ_CST);
    if (gen != seen_gen)
        return __atomic_load_n(&s_produced, __ATOMIC_SEQ_CST) > 0;
    if (__atomic_load_n(&s_closed_gen, __ATOMIC_SEQ_CST) == gen) return 0;
    return __atomic_load_n(&s_produced, __ATOMIC_SEQ_CST) > cursor;
}

static void vj_worker_sleep(int id, uint32_t seen_gen, uint32_t cursor)
{
#if defined(__vita__)
    __atomic_store_n(&s_asleep[id], 1, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    if (vj_has_new_work(seen_gen, cursor)) {
        __atomic_store_n(&s_asleep[id], 0, __ATOMIC_SEQ_CST);
        return;
    }
    if (sceKernelWaitSema(s_sem[id], 1, NULL) < 0) {
        __atomic_store_n(&s_asleep[id], 0, __ATOMIC_RELAXED);
        return;
    }
    __atomic_store_n(&s_asleep[id], 0, __ATOMIC_RELAXED);
#else
#if VERT_JOBS_WORKERS > 1
    if (!s_lock_ready) return;
    pthread_mutex_lock(&s_lock);
    __atomic_store_n(&s_asleep[id], 1, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    if (vj_has_new_work(seen_gen, cursor)) {
        __atomic_store_n(&s_asleep[id], 0, __ATOMIC_SEQ_CST);
        pthread_mutex_unlock(&s_lock);
        return;
    }
    while (!__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&s_asleep[id], __ATOMIC_SEQ_CST))
        pthread_cond_wait(&s_wait_cond[id], &s_lock);
    __atomic_store_n(&s_asleep[id], 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&s_lock);
#else
    pthread_mutex_lock(&s_lock);
    uint32_t snap = __atomic_load_n(&s_wake_gen, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_asleep[id], 1, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    if (vj_has_new_work(seen_gen, cursor)) {
        __atomic_store_n(&s_asleep[id], 0, __ATOMIC_SEQ_CST);
        pthread_mutex_unlock(&s_lock);
        return;
    }
    while (!__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&s_wake_gen, __ATOMIC_SEQ_CST) == snap)
        pthread_cond_wait(&s_cond, &s_lock);
    __atomic_store_n(&s_asleep[id], 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&s_lock);
#endif
#endif
}

static void vj_signal_workers(void)
{
#if VERT_JOBS_WORKERS > 1
    uint32_t waiting = __atomic_load_n(&s_ready_jobs, __ATOMIC_ACQUIRE);
    int wake[VERT_JOBS_WORKERS];
    wake[0] = 1;
    wake[1] = s_workers_up > 1 && waiting >= VERT_JOBS_WAKE_SECOND_JOBS;
#if defined(__vita__)
    for (int i = 0; i < s_workers_up; i++) {
        if (!wake[i]) continue;
        if (__atomic_load_n(&s_asleep[i], __ATOMIC_SEQ_CST) &&
            __atomic_exchange_n(&s_asleep[i], 0, __ATOMIC_SEQ_CST)) {
            if (s_sem[i] >= 0) (void)sceKernelSignalSema(s_sem[i], 1);
            __atomic_fetch_add(&s_stats.signals_sent, 1, __ATOMIC_RELAXED);
        }
    }
#else
    if (!s_lock_ready) return;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < s_workers_up; i++) {
        if (!wake[i]) continue;
        if (__atomic_exchange_n(&s_asleep[i], 0, __ATOMIC_SEQ_CST)) {
            pthread_cond_signal(&s_wait_cond[i]);
            __atomic_fetch_add(&s_stats.signals_sent, 1, __ATOMIC_RELAXED);
        }
    }
    pthread_mutex_unlock(&s_lock);
#endif
#else
#if defined(__vita__)
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        if (__atomic_load_n(&s_asleep[i], __ATOMIC_SEQ_CST) &&
            __atomic_exchange_n(&s_asleep[i], 0, __ATOMIC_SEQ_CST)) {
            if (s_sem[i] >= 0) (void)sceKernelSignalSema(s_sem[i], 1);
            __atomic_fetch_add(&s_stats.signals_sent, 1, __ATOMIC_RELAXED);
        }
    }
#else
    int any = 0;
    for (int i = 0; i < VERT_JOBS_WORKERS; i++)
        if (__atomic_load_n(&s_asleep[i], __ATOMIC_SEQ_CST)) any = 1;
    if (!any || !s_lock_ready) return;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        if (__atomic_exchange_n(&s_asleep[i], 0, __ATOMIC_SEQ_CST)) {
            __atomic_add_fetch(&s_wake_gen, 1, __ATOMIC_SEQ_CST);
            __atomic_fetch_add(&s_stats.signals_sent, 1, __ATOMIC_RELAXED);
            any = 2;
        }
    }
    if (any == 2) pthread_cond_broadcast(&s_cond);
    pthread_mutex_unlock(&s_lock);
#endif
#endif
}

static void vj_run_worker_job(int idx, int id)
{
    vert_job_slot *s = &s_ring[idx];
    vj_execute(&s->job, s_worker_scratch[id]);
#if VERT_JOBS_WORKERS > 1
    vj_account_job(&s->job, id + 1);
#else
    vj_account_job(&s->job, 1);
#endif
    __sync_synchronize();
    __atomic_store_n(&s->state, VJ_SLOT_DONE, __ATOMIC_RELEASE);
}

#if defined(VERT_JOBS_HOST_TEST)
static void vj_test_delay(void)
{
    uint32_t delay = __atomic_load_n(&s_test_delay_us, __ATOMIC_RELAXED);
    if (!delay) return;
    uint64_t t0 = vj_raw_now_us();
    while (vj_raw_now_us() - t0 < delay) { }
}
#if VERT_JOBS_WORKERS > 1
static void vj_test_hold_claimed(int id)
{
    unsigned bit = 1u << (unsigned)id;
    if (!(__atomic_load_n(&s_test_hold_mask, __ATOMIC_ACQUIRE) & bit)) return;
    __atomic_fetch_or(&s_test_held_mask, bit, __ATOMIC_RELEASE);
    while (__atomic_load_n(&s_test_hold_mask, __ATOMIC_ACQUIRE) & bit)
        vj_sleep_us(100);
    __atomic_fetch_and(&s_test_held_mask, ~bit, __ATOMIC_RELEASE);
}
#else
static void vj_test_hold_claimed(void)
{
    if (!__atomic_load_n(&s_test_hold_worker, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&s_test_worker_held, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&s_test_hold_worker, __ATOMIC_ACQUIRE))
        vj_sleep_us(100);
    __atomic_store_n(&s_test_worker_held, 0, __ATOMIC_RELEASE);
}
#endif
#endif

/* Worker poll bound: VERT_JOBS_POLL_US of empty spinning by the clock,
 * sampling the clock at most once per VERT_JOBS_POLL_ITERS spins. */
static int vj_poll_expired(uint64_t start, uint32_t *spins)
{
    if (++(*spins) < VERT_JOBS_POLL_ITERS) return 0;
    *spins = 0;
    uint64_t now = vj_now_us();
    return now >= start && now - start >= (uint64_t)VERT_JOBS_POLL_US;
}

static void vj_worker_body(int id)
{
#if defined(VERT_JOBS_HOST_TEST)
    __atomic_fetch_add(&s_worker_alive, 1, __ATOMIC_RELAXED);
#endif
    uint32_t seen_gen = __atomic_load_n(&s_batch_gen, __ATOMIC_ACQUIRE);
    uint32_t cursor = 0;
    for (;;) {
        if (__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) break;
        int active = __atomic_load_n(&s_batch_active, __ATOMIC_ACQUIRE);
        if (!active) {
            vj_worker_sleep(id, seen_gen, cursor);
            continue;
        }
        uint32_t gen = __atomic_load_n(&s_batch_gen, __ATOMIC_ACQUIRE);
        if (gen != seen_gen) { seen_gen = gen; cursor = 0; }
        if (__atomic_load_n(&s_closed_gen, __ATOMIC_ACQUIRE) == seen_gen) {
            vj_worker_sleep(id, seen_gen, cursor);
            continue;
        }
        int burst = 0;
        uint64_t b0 = 0;
        int sleep_needed = 0;
        uint64_t empty_start = 0;
        uint32_t empty_spins = 0;
        int empty_active = 0;
        for (;;) {
            if (__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) break;
            if (__atomic_load_n(&s_batch_gen, __ATOMIC_ACQUIRE) != seen_gen)
                break;
            if (__atomic_load_n(&s_closed_gen, __ATOMIC_ACQUIRE) == seen_gen)
                break;
#if defined(VERT_JOBS_HOST_TEST)
            if (__atomic_load_n(&s_test_pause, __ATOMIC_RELAXED)) {
                if (!empty_active) {
                    empty_active = 1;
                    empty_start = vj_now_us();
                    empty_spins = 0;
                } else if (vj_poll_expired(empty_start, &empty_spins)) {
                    sleep_needed = 1;
                    break;
                }
                vj_cpu_yield();
                continue;
            }
#endif
            int idx = vj_claim_slot(1, &cursor);
            if (idx >= 0) {
                if (!burst) {
                    burst = 1;
                    b0 = vj_now_us();
                    __atomic_fetch_add(&s_stats.worker_bursts, 1,
                                       __ATOMIC_RELAXED);
                }
#if defined(VERT_JOBS_HOST_TEST)
#if VERT_JOBS_WORKERS > 1
                vj_test_hold_claimed(id);
#else
                vj_test_hold_claimed();
#endif
                vj_test_delay();
#endif
                vj_run_worker_job(idx, id);
                empty_active = 0;
                empty_spins = 0;
                continue;
            }
            if (!empty_active) {
                empty_active = 1;
                empty_start = vj_now_us();
                empty_spins = 0;
            } else if (vj_poll_expired(empty_start, &empty_spins)) {
                sleep_needed = 1;
                break;
            }
            vj_cpu_yield();
        }
        if (burst) {
            uint64_t b1 = vj_now_us();
            uint64_t dt = b1 > b0 ? b1 - b0 : 0;
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
            __atomic_fetch_add(&s_stats.worker_busy_us, dt, __ATOMIC_SEQ_CST);
            if (id == 1)
                __atomic_fetch_add(&s_stats.worker1_busy_us, dt,
                                   __ATOMIC_SEQ_CST);
#else
            __atomic_fetch_add(&s_stats.worker_busy_us, dt, __ATOMIC_RELAXED);
#endif
        }
        if (__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) break;
        if (sleep_needed) vj_worker_sleep(id, seen_gen, cursor);
    }
#if defined(VERT_JOBS_HOST_TEST)
    __atomic_fetch_sub(&s_worker_alive, 1, __ATOMIC_RELAXED);
#endif
}

#if defined(__vita__)
static int vj_worker_entry(SceSize args, void *argp)
{
    int id = -1;
    if (args != (SceSize)sizeof id || !argp) return 0;
    memcpy(&id, argp, sizeof id);
    if (id < 0 || id >= VERT_JOBS_WORKERS) return 0;
    vj_worker_body(id);
    return 0;
}
#else
static void *vj_worker_entry(void *arg)
{
    vj_worker_body((int)(intptr_t)arg);
    return NULL;
}
#endif

static int vj_start_workers(void)
{
#if defined(__vita__)
#if VERT_JOBS_WORKERS > 1
    int started = 0;
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        s_sem[i] = -1;
        s_thread[i] = -1;
    }
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        char name[32];
        snprintf(name, sizeof name, "OpenRecetVertW%d", i);
        s_sem[i] = sceKernelCreateSema(name, 0, 0, 255, NULL);
        if (s_sem[i] < 0) {
            s_worker_error = (int)s_sem[i];
            break;
        }
        SceUID th = sceKernelCreateThread("OpenRecetVertJobs", vj_worker_entry,
            s_worker_priority, 128u * 1024u, 0,
            i == 0 ? SCE_KERNEL_CPU_MASK_USER_2 : SCE_KERNEL_CPU_MASK_USER_1,
            NULL);
        if (th < 0) {
            s_worker_error = (int)th;
            (void)sceKernelDeleteSema(s_sem[i]);
            s_sem[i] = -1;
            break;
        }
        int id = i;
        int start_rc = sceKernelStartThread(th, sizeof id, &id);
        if (start_rc < 0) {
            s_worker_error = start_rc;
            (void)sceKernelDeleteThread(th);
            (void)sceKernelDeleteSema(s_sem[i]);
            s_sem[i] = -1;
            break;
        }
        s_thread[i] = th;
        started++;
    }
    return started;
#else
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        s_sem[i] = -1;
        s_thread[i] = -1;
        char name[32];
        snprintf(name, sizeof name, "OpenRecetVertW%d", i);
        s_sem[i] = sceKernelCreateSema(name, 0, 0, 255, NULL);
        if (s_sem[i] < 0) return 0;
        SceUID th = sceKernelCreateThread("OpenRecetVertJobs", vj_worker_entry,
            s_worker_priority, 128u * 1024u, 0,
            i == 0 ? SCE_KERNEL_CPU_MASK_USER_2 : SCE_KERNEL_CPU_MASK_USER_1,
            NULL);
        if (th < 0) return 0;
        int id = i;
        if (sceKernelStartThread(th, sizeof id, &id) < 0) {
            (void)sceKernelDeleteThread(th);
            return 0;
        }
        s_thread[i] = th;
    }
    return 1;
#endif
#else
#if VERT_JOBS_WORKERS > 1
    if (!s_lock_ready) {
        if (pthread_mutex_init(&s_lock, NULL) != 0) {
            s_worker_error = -1;
            return 0;
        }
        for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
            if (pthread_cond_init(&s_wait_cond[i], NULL) != 0) {
                for (int j = 0; j < i; j++)
                    (void)pthread_cond_destroy(&s_wait_cond[j]);
                (void)pthread_mutex_destroy(&s_lock);
                s_worker_error = -1;
                return 0;
            }
        }
        s_lock_ready = 1;
    }
    int started = 0;
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        if (pthread_create(&s_thread[i], NULL, vj_worker_entry,
                           (void *)(intptr_t)i) != 0) {
            s_worker_error = -1;
            break;
        }
        started++;
    }
    return started;
#else
    if (!s_lock_ready) {
        if (pthread_mutex_init(&s_lock, NULL) != 0) return 0;
        if (pthread_cond_init(&s_cond, NULL) != 0) {
            pthread_mutex_destroy(&s_lock);
            return 0;
        }
        s_lock_ready = 1;
    }
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        if (pthread_create(&s_thread[i], NULL, vj_worker_entry,
                           (void *)(intptr_t)i) != 0)
            return 0;
    }
    return 1;
#endif
#endif
}

int vert_jobs_init(void)
{
    if (s_initialized) return 1;
    memset(s_ring, 0, sizeof s_ring);
    memset((void *)&s_stats, 0, sizeof s_stats);
    s_stream_count = 0;
    s_used_prev = 0;
#if VERT_JOBS_WORKERS > 1
    __atomic_store_n(&s_ready_jobs, 0, __ATOMIC_SEQ_CST);
#endif
    __atomic_store_n(&s_batch_gen, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_produced, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_closed_gen, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_batch_active, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_stop, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_wake_gen, 0, __ATOMIC_SEQ_CST);
    for (int i = 0; i < VERT_JOBS_WORKERS; i++)
        __atomic_store_n(&s_asleep[i], 0, __ATOMIC_SEQ_CST);
    s_main_affinity = 0;
#if defined(__vita__)
    s_main_priority = vj_clamp_priority(sceKernelGetThreadCurrentPriority());
#else
    s_main_priority = 160;
#endif
    s_worker_priority = vj_clamp_priority(s_main_priority - 1);
#if defined(VERT_JOBS_HOST_TEST)
    __atomic_store_n(&s_test_delay_us, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_test_pause, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_test_hold_worker, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_test_worker_held, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_worker_alive, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_test_clock_reads, 0, __ATOMIC_RELAXED);
#if VERT_JOBS_WORKERS > 1
    __atomic_store_n(&s_test_hold_mask, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_test_held_mask, 0u, __ATOMIC_RELAXED);
#endif
#endif
    s_thread_up = 0;
#if VERT_JOBS_WORKERS > 1 || \
    (defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS)
    s_workers_up = 0;
    s_worker_error = 0;
#endif
#if VERT_JOBS_WORKERS > 1
    s_workers_up = vj_start_workers();
    if (s_workers_up > 0) {
        s_thread_up = 1;
    }
#else
    if (vj_start_workers()) {
        s_thread_up = 1;
    }
#endif
    s_initialized = 1;
    return s_thread_up;
}

void vert_jobs_shutdown(void)
{
    if (!s_initialized && !s_thread_up) return;
    vert_jobs_join();
    __atomic_store_n(&s_stop, 1, __ATOMIC_SEQ_CST);
    __sync_synchronize();
#if defined(__vita__)
#if VERT_JOBS_WORKERS > 1
    for (int i = 0; i < s_workers_up; i++)
        if (s_sem[i] >= 0) (void)sceKernelSignalSema(s_sem[i], 1);
    for (int i = 0; i < s_workers_up; i++) {
        if (s_thread[i] >= 0) {
            (void)sceKernelWaitThreadEnd(s_thread[i], NULL, NULL);
            (void)sceKernelDeleteThread(s_thread[i]);
            s_thread[i] = -1;
        }
        if (s_sem[i] >= 0) {
            (void)sceKernelDeleteSema(s_sem[i]);
            s_sem[i] = -1;
        }
    }
#else
    for (int i = 0; i < VERT_JOBS_WORKERS; i++)
        if (s_thread_up && s_sem[i] >= 0)
            (void)sceKernelSignalSema(s_sem[i], 1);
    for (int i = 0; i < VERT_JOBS_WORKERS; i++) {
        if (s_thread_up && s_thread[i] >= 0) {
            (void)sceKernelWaitThreadEnd(s_thread[i], NULL, NULL);
            (void)sceKernelDeleteThread(s_thread[i]);
            s_thread[i] = -1;
        }
        if (s_sem[i] >= 0) {
            (void)sceKernelDeleteSema(s_sem[i]);
            s_sem[i] = -1;
        }
    }
#endif
#else
#if VERT_JOBS_WORKERS > 1
    if (s_workers_up > 0) {
        if (s_lock_ready) {
            pthread_mutex_lock(&s_lock);
            for (int i = 0; i < s_workers_up; i++)
                pthread_cond_broadcast(&s_wait_cond[i]);
            pthread_mutex_unlock(&s_lock);
        }
        for (int i = 0; i < s_workers_up; i++)
            pthread_join(s_thread[i], NULL);
    }
#else
    if (s_thread_up) {
        if (s_lock_ready) {
            pthread_mutex_lock(&s_lock);
            __atomic_add_fetch(&s_wake_gen, 1, __ATOMIC_SEQ_CST);
            pthread_cond_broadcast(&s_cond);
            pthread_mutex_unlock(&s_lock);
        }
        for (int i = 0; i < VERT_JOBS_WORKERS; i++)
            pthread_join(s_thread[i], NULL);
    }
#endif
#endif
    s_thread_up = 0;
    s_initialized = 0;
}

void vert_jobs_batch_begin(void)
{
    if (!s_initialized) (void)vert_jobs_init();
    if (__atomic_load_n(&s_batch_active, __ATOMIC_ACQUIRE)) vert_jobs_join();
    vj_open_batch();
}

static void vj_run_inline(const vert_job *j, int fallback_reason)
{
    vj_execute(j, s_main_scratch);
    vj_account_job(j, 0);
    if (fallback_reason == 1) s_stats.ring_full_fallbacks++;
    else if (fallback_reason == 2) s_stats.inline_fallbacks++;
}

static int vj_enqueue(const vert_job *j)
{
    if (!s_initialized) (void)vert_jobs_init();
    if (!__atomic_load_n(&s_batch_active, __ATOMIC_SEQ_CST)) vj_open_batch();
    uint32_t idx = __atomic_load_n(&s_produced, __ATOMIC_RELAXED);
    if (idx >= VERT_JOBS_RING) {
        vj_run_inline(j, 1);
        return 1;
    }
    vert_job_slot *s = &s_ring[idx];
    s->job = *j;
    s->vertices = (uint32_t)j->count;
    __sync_synchronize();
#if VERT_JOBS_WORKERS > 1
    __atomic_fetch_add(&s_ready_jobs, 1, __ATOMIC_RELAXED);
#endif
    __atomic_store_n(&s->state, VJ_SLOT_READY, __ATOMIC_RELEASE);
    __atomic_store_n(&s_produced, idx + 1u, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    vj_signal_workers();
    return 1;
}

int vert_jobs_submit_prep(const surface_prep_in *in, surface_vertex *dst)
{
    if (!in || !dst || in->count <= 0 || !in->vertices || !in->uv ||
        !in->wvp || !in->world) return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_PREP;
    j.dst = dst;
    vj_snapshot_in(&j, in);
    return vj_enqueue(&j);
}

int vert_jobs_submit_prep_reused(const surface_prep_in *in,
                                 const surface_reuse_vertex *src,
                                 surface_vertex *dst)
{
    if (!in || !src || !dst || in->count <= 0 || !in->vertices || !in->uv ||
        !in->wvp || !in->world) return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_PREP_REUSED;
    j.reuse_src = src;
    j.dst = dst;
    vj_snapshot_in(&j, in);
    return vj_enqueue(&j);
}

int vert_jobs_submit_prep_geom(const surface_prep_in *in, const void *geom,
                               surface_vertex *dst)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!in || !geom || !dst || in->count <= 0 || !in->vertices || !in->uv ||
        !in->wvp || !in->world) return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_PREP_GEOM;
    j.geom = geom;
    j.dst = dst;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    j.geom_dot_fresh = 1;
#endif
    vj_snapshot_in(&j, in);
    return vj_enqueue(&j);
#else
    (void)in; (void)geom; (void)dst;
    return 0;
#endif
}

#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
int vert_jobs_submit_model(const vert_model_job *job)
{
    if (!job || !job->vertices || !job->out || job->count <= 0 ||
        !job->vp || job->vertex_offset < 0)
        return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_MODEL;
    j.model = *job;
    j.count = job->count;
    j.dst = job->out;
    return vj_enqueue(&j);
}
#endif

#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
int vert_jobs_submit_prep_geom_ex(const surface_prep_in *in,
                                  const void *geom, surface_vertex *dst,
                                  int geom_dot_fresh)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!in || !geom || !dst || in->count <= 0 || !in->vertices || !in->uv ||
        !in->wvp || !in->world) return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_PREP_GEOM;
    j.geom = geom;
    j.dst = dst;
    j.geom_dot_fresh = geom_dot_fresh;
    vj_snapshot_in(&j, in);
    return vj_enqueue(&j);
#else
    (void)in; (void)geom; (void)dst; (void)geom_dot_fresh;
    return 0;
#endif
}
#endif

int vert_jobs_colour_stream(fast_hall_cache *c, const surface_prep_in *in,
                            const void *mesh, int submesh, unsigned epoch,
                            void *(*alloc)(void *user, unsigned bytes),
                            void *alloc_user,
                            surface_reuse_vertex **out_stream)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!c || c->disabled || !c->arena || !in || in->count <= 0 ||
        !in->vertices || !mesh || !alloc || !out_stream) return 0;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    int geom_dot_fresh = 0;
    const surface_geom_vertex *geom = fast_hall_geom_lookup_ex(
        &c->geom, in, mesh, submesh, c->generation, &geom_dot_fresh);
#else
    const surface_geom_vertex *geom =
        fast_hall_geom_lookup(&c->geom, in, mesh, submesh, c->generation);
#endif
    if (!geom) return 0;
    surface_reuse_key key;
    surface_reuse_key_make_lean(&key, in, mesh, submesh, c->generation);
    for (int i = 0; i < s_stream_count; i++) {
        vert_stream_entry *e = &s_streams[i];
        if (e->epoch == epoch &&
            memcmp(&e->key, &key, sizeof key) == 0) {
            *out_stream = e->stream;
            return 1;
        }
    }
    if (s_stream_count >= VERT_JOBS_STREAM_ENTRIES) return 0;
    void *dst = alloc(alloc_user,
        (unsigned)in->count * (unsigned)sizeof(surface_reuse_vertex));
    if (!dst) return 0;
    vert_job j;
    memset(&j, 0, sizeof j);
    j.kind = VJ_KIND_COLOUR;
    j.geom = geom;
    j.dst = dst;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    j.geom_dot_fresh = geom_dot_fresh;
#endif
    vj_snapshot_in(&j, in);
    if (!vj_enqueue(&j)) return 0;
    vert_stream_entry *e = &s_streams[s_stream_count++];
    e->key = key;
    e->epoch = epoch;
    e->stream = (surface_reuse_vertex *)dst;
    *out_stream = e->stream;
    return 1;
#else
    (void)c; (void)in; (void)mesh; (void)submesh; (void)epoch;
    (void)alloc; (void)alloc_user; (void)out_stream;
    return 0;
#endif
}

int vert_jobs_hall_colour_hit(fast_hall_cache *c, const surface_prep_in *in,
                              const void *mesh, int submesh,
                              const surface_reuse_vertex **out_src)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!c || c->disabled || !c->arena || !in || in->count <= 0 ||
        !mesh || !out_src) return 0;
    c->geom.stats.colour_lookups++;
    surface_reuse_key key;
    surface_reuse_key_make_lean(&key, in, mesh, submesh, c->generation);
    const uint32_t mask = FAST_HALL_BUCKETS - 1u;
    uint32_t b = fast_hall_hash_geom(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_BUCKETS; ++probes) {
        int32_t slot = c->table[b];
        if (!slot) return 0;
        const surface_reuse_entry *e = &c->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            c->geom.stats.colour_hits++;
            *out_src = c->arena + e->first;
            return 1;
        }
        b = (b + 1u) & mask;
    }
    return 0;
#else
    (void)c; (void)in; (void)mesh; (void)submesh; (void)out_src;
    return 0;
#endif
}

const void *vert_jobs_geom_lookup(fast_hall_cache *c, const surface_prep_in *in,
                                  const void *mesh, int submesh)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!c || c->disabled || !c->arena || !in || in->count <= 0 ||
        !in->vertices || !mesh) return NULL;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    int dot_fresh = 0;
    return (const void *)fast_hall_geom_lookup_ex(&c->geom, in, mesh,
                                                  submesh, c->generation,
                                                  &dot_fresh);
#else
    return (const void *)fast_hall_geom_lookup(&c->geom, in, mesh, submesh,
                                               c->generation);
#endif
#else
    (void)c; (void)in; (void)mesh; (void)submesh;
    return NULL;
#endif
}

#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
const void *vert_jobs_geom_lookup_fresh(fast_hall_cache *c,
                                        const surface_prep_in *in,
                                        const void *mesh, int submesh,
                                        int *dot_fresh)
{
    if (dot_fresh) *dot_fresh = 0;
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!c || c->disabled || !c->arena || !in || in->count <= 0 ||
        !in->vertices || !mesh) return NULL;
    return (const void *)fast_hall_geom_lookup_ex(&c->geom, in, mesh,
                                                  submesh, c->generation,
                                                  dot_fresh);
#else
    (void)c; (void)in; (void)mesh; (void)submesh;
    return NULL;
#endif
}
#endif

void vert_jobs_note_main_near(unsigned vertices)
{
    s_stats.near_main_draws++;
    s_stats.near_main_vertices += (uint64_t)vertices;
}

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
void vert_jobs_note_near_draw(unsigned vertices, unsigned reason,
                              int result, unsigned inside_tris,
                              unsigned cross_tris, unsigned outside_tris,
                              unsigned prep_vertices,
                              unsigned clipped_polys,
                              int cache_hit, int first_use,
                              int box_proved, int group_proved,
                              unsigned scanned_vertices)
{
    s_stats.near_class_draws++;
    s_stats.near_class_vertices += (uint64_t)vertices;
    if (reason & VJ_NEAR_REASON_BOX_CROSS) s_stats.near_kind_box_cross++;
    if (reason & VJ_NEAR_REASON_BOX_COARSE) s_stats.near_kind_box_coarse++;
    if (reason & VJ_NEAR_REASON_NO_BOX) s_stats.near_kind_no_box++;
    if (reason & VJ_NEAR_REASON_OBJECT) s_stats.near_kind_object++;
    if (reason & VJ_NEAR_REASON_FIRST) s_stats.near_kind_first++;
    if (reason & VJ_NEAR_REASON_FALLBACK) s_stats.near_kind_fallback++;
    if (result == VJ_NEAR_RESULT_INSIDE) {
        s_stats.near_inside_draws++;
        s_stats.near_inside_vertices += (uint64_t)vertices;
    } else if (result == VJ_NEAR_RESULT_OUTSIDE) {
        s_stats.near_outside_draws++;
        s_stats.near_outside_vertices += (uint64_t)vertices;
    } else if (result == VJ_NEAR_RESULT_CROSS) {
        s_stats.near_cross_draws++;
        s_stats.near_cross_vertices += (uint64_t)vertices;
        s_stats.near_cross_triangles += (uint64_t)inside_tris +
                                        (uint64_t)cross_tris +
                                        (uint64_t)outside_tris;
        s_stats.near_cross_inside_triangles += (uint64_t)inside_tris;
        s_stats.near_cross_clip_triangles += (uint64_t)cross_tris;
        s_stats.near_cross_outside_triangles += (uint64_t)outside_tris;
    }
    (void)prep_vertices;
    (void)clipped_polys;
    if (cache_hit) s_stats.near_cache_hits++;
    if (first_use) s_stats.near_cache_builds++;
    if (box_proved) s_stats.near_box_proved++;
    if (group_proved) s_stats.near_group_proved++;
    s_stats.near_scan_vertices += (uint64_t)scanned_vertices;
}

void vert_jobs_note_near_cache(unsigned cache_hits, unsigned cache_builds,
                               unsigned mask_reuses)
{
    s_stats.near_cache_hits += cache_hits;
    s_stats.near_cache_builds += cache_builds;
    s_stats.near_mask_reuses += mask_reuses;
}

void vert_jobs_note_near_split(unsigned prep_vertices, unsigned clipped_polys,
                               unsigned emitted_vertices)
{
    s_stats.near_cross_prep_vertices += (uint64_t)prep_vertices;
    s_stats.near_cross_clipped_polys += (uint64_t)clipped_polys;
    s_stats.near_cross_emitted_vertices += (uint64_t)emitted_vertices;
}

void vert_jobs_note_near_fallback(void)
{
    s_stats.near_kind_fallback++;
}

#endif

/* Bounded join wait: spin at most VERT_JOBS_JOIN_SPIN_US (sampling the
 * clock every VERT_JOBS_JOIN_CLOCK_ITERS spins), then give the core up for
 * VERT_JOBS_JOIN_SLEEP_US and repeat until the claimed slot is DONE. */
static void vj_wait_slot_done(vert_job_slot *s)
{
    uint64_t spin_start = vj_now_us();
    uint32_t spins = 0;
    int yielding = 0;
    for (;;) {
        if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) == VJ_SLOT_DONE)
            break;
        if (!yielding) {
            if (++spins >= VERT_JOBS_JOIN_CLOCK_ITERS) {
                spins = 0;
                uint64_t now = vj_now_us();
                if (now >= spin_start &&
                    now - spin_start >= (uint64_t)VERT_JOBS_JOIN_SPIN_US)
                    yielding = 1;
            }
            if (!yielding) {
                vj_cpu_yield();
                continue;
            }
        }
        __atomic_fetch_add(&s_stats.join_delays, 1, __ATOMIC_RELAXED);
        vj_sleep_us(VERT_JOBS_JOIN_SLEEP_US);
    }
}

void vert_jobs_join(void)
{
    if (!__atomic_load_n(&s_batch_active, __ATOMIC_ACQUIRE)) return;
    uint32_t gen = __atomic_load_n(&s_batch_gen, __ATOMIC_ACQUIRE);
    uint32_t produced = __atomic_load_n(&s_produced, __ATOMIC_ACQUIRE);
    if (!produced) {
        s_used_prev = 0;
        __atomic_store_n(&s_batch_active, 0, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&s_closed_gen, gen, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    int ran = 0;
    uint64_t run0 = 0, run1 = 0;
    for (uint32_t i = 0; i < produced; i++) {
        vert_job_slot *s = &s_ring[i];
        int state = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
        if (state != VJ_SLOT_READY) continue;
        int expect = VJ_SLOT_READY;
        if (!__atomic_compare_exchange_n(&s->state, &expect, VJ_SLOT_MAIN, 0,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;
#if VERT_JOBS_WORKERS > 1
        __atomic_fetch_sub(&s_ready_jobs, 1, __ATOMIC_RELAXED);
#endif
        if (!ran) {
            run0 = vj_now_us();
            ran = 1;
        }
        vj_execute(&s->job, s_main_scratch);
        vj_account_job(&s->job, 0);
        __sync_synchronize();
        __atomic_store_n(&s->state, VJ_SLOT_DONE, __ATOMIC_RELEASE);
    }
    if (ran) {
        run1 = vj_now_us();
        uint64_t dt = run1 > run0 ? run1 - run0 : 0;
        s_stats.main_run_us += dt;
    }
    int waited = 0;
    uint64_t w0 = 0, w1 = 0;
    for (uint32_t i = 0; i < produced; i++) {
        vert_job_slot *s = &s_ring[i];
        int state = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
        if (state == VJ_SLOT_WORKER || state == VJ_SLOT_MAIN) {
            if (!waited) {
                w0 = vj_now_us();
                waited = 1;
            }
            vj_wait_slot_done(s);
        }
    }
    if (waited) {
        w1 = vj_now_us();
        uint64_t dt = w1 > w0 ? w1 - w0 : 0;
        s_stats.main_wait_us += dt;
        uint64_t prev_max =
            __atomic_load_n(&s_stats.join_wait_max_us, __ATOMIC_RELAXED);
        while (dt > prev_max &&
               !__atomic_compare_exchange_n(&s_stats.join_wait_max_us,
                    &prev_max, dt, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        }
    }
    __sync_synchronize();
    s_stats.batches++;
    s_used_prev = produced;
    __atomic_store_n(&s_batch_active, 0, __ATOMIC_RELEASE);
}

int vert_jobs_pending(void)
{
    if (!__atomic_load_n(&s_batch_active, __ATOMIC_ACQUIRE)) return 0;
    uint32_t prod = __atomic_load_n(&s_produced, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < prod; i++)
        if (__atomic_load_n(&s_ring[i].state, __ATOMIC_ACQUIRE) != VJ_SLOT_DONE)
            return 1;
    return 0;
}

void vert_jobs_get_stats(vert_jobs_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->batches = s_stats.batches;
    out->jobs = __atomic_load_n(&s_stats.jobs, __ATOMIC_ACQUIRE);
    out->vertices = __atomic_load_n(&s_stats.vertices, __ATOMIC_ACQUIRE);
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    out->jobs_worker1 = __atomic_load_n(&s_stats.jobs_worker1,
                                        __ATOMIC_SEQ_CST);
    out->jobs_worker = __atomic_load_n(&s_stats.jobs_worker,
                                       __ATOMIC_SEQ_CST);
#else
    out->jobs_worker = __atomic_load_n(&s_stats.jobs_worker, __ATOMIC_ACQUIRE);
#endif
    out->jobs_main = __atomic_load_n(&s_stats.jobs_main, __ATOMIC_ACQUIRE);
    out->vertices_worker = __atomic_load_n(&s_stats.vertices_worker, __ATOMIC_ACQUIRE);
    out->vertices_main = __atomic_load_n(&s_stats.vertices_main, __ATOMIC_ACQUIRE);
    out->jobs_colour = __atomic_load_n(&s_stats.jobs_colour, __ATOMIC_ACQUIRE);
    out->jobs_prep = __atomic_load_n(&s_stats.jobs_prep, __ATOMIC_ACQUIRE);
    out->jobs_prep_reused = __atomic_load_n(&s_stats.jobs_prep_reused, __ATOMIC_ACQUIRE);
    out->jobs_prep_geom = __atomic_load_n(&s_stats.jobs_prep_geom, __ATOMIC_ACQUIRE);
    out->vertices_colour = __atomic_load_n(&s_stats.vertices_colour, __ATOMIC_ACQUIRE);
    out->vertices_prep = __atomic_load_n(&s_stats.vertices_prep, __ATOMIC_ACQUIRE);
    out->vertices_prep_reused = __atomic_load_n(&s_stats.vertices_prep_reused, __ATOMIC_ACQUIRE);
    out->vertices_prep_geom = __atomic_load_n(&s_stats.vertices_prep_geom, __ATOMIC_ACQUIRE);
    out->worker_bursts = __atomic_load_n(&s_stats.worker_bursts, __ATOMIC_ACQUIRE);
    out->signals_sent = __atomic_load_n(&s_stats.signals_sent, __ATOMIC_ACQUIRE);
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    out->worker1_busy_us = __atomic_load_n(&s_stats.worker1_busy_us,
                                           __ATOMIC_SEQ_CST);
    out->worker_busy_us = __atomic_load_n(&s_stats.worker_busy_us,
                                          __ATOMIC_SEQ_CST);
    out->workers_started = s_workers_up;
    out->worker_error = s_worker_error;
#else
    out->worker_busy_us = __atomic_load_n(&s_stats.worker_busy_us, __ATOMIC_ACQUIRE);
#endif
    out->main_run_us = s_stats.main_run_us;
    out->main_wait_us = s_stats.main_wait_us;
    out->ring_full_fallbacks = s_stats.ring_full_fallbacks;
    out->inline_fallbacks = s_stats.inline_fallbacks;
    out->near_main_draws = s_stats.near_main_draws;
    out->near_main_vertices = s_stats.near_main_vertices;
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    out->near_class_draws = s_stats.near_class_draws;
    out->near_class_vertices = s_stats.near_class_vertices;
    out->near_kind_box_cross = s_stats.near_kind_box_cross;
    out->near_kind_box_coarse = s_stats.near_kind_box_coarse;
    out->near_kind_no_box = s_stats.near_kind_no_box;
    out->near_kind_object = s_stats.near_kind_object;
    out->near_kind_first = s_stats.near_kind_first;
    out->near_kind_fallback = s_stats.near_kind_fallback;
    out->near_inside_draws = s_stats.near_inside_draws;
    out->near_inside_vertices = s_stats.near_inside_vertices;
    out->near_outside_draws = s_stats.near_outside_draws;
    out->near_outside_vertices = s_stats.near_outside_vertices;
    out->near_cross_draws = s_stats.near_cross_draws;
    out->near_cross_vertices = s_stats.near_cross_vertices;
    out->near_cross_triangles = s_stats.near_cross_triangles;
    out->near_cross_inside_triangles = s_stats.near_cross_inside_triangles;
    out->near_cross_clip_triangles = s_stats.near_cross_clip_triangles;
    out->near_cross_outside_triangles = s_stats.near_cross_outside_triangles;
    out->near_cross_prep_vertices = s_stats.near_cross_prep_vertices;
    out->near_cross_clipped_polys = s_stats.near_cross_clipped_polys;
    out->near_cross_emitted_vertices = s_stats.near_cross_emitted_vertices;
    out->near_cache_hits = s_stats.near_cache_hits;
    out->near_cache_builds = s_stats.near_cache_builds;
    out->near_mask_reuses = s_stats.near_mask_reuses;
    out->near_box_proved = s_stats.near_box_proved;
    out->near_group_proved = s_stats.near_group_proved;
    out->near_scan_vertices = s_stats.near_scan_vertices;
#endif
    out->join_delays = __atomic_load_n(&s_stats.join_delays, __ATOMIC_ACQUIRE);
    out->join_wait_max_us =
        __atomic_exchange_n(&s_stats.join_wait_max_us, 0, __ATOMIC_ACQ_REL);
    out->worker_priority = s_worker_priority;
    out->main_priority = s_main_priority;
    out->main_affinity = s_main_affinity;
}

static uint64_t vj_stat_delta(uint64_t cur, uint64_t prev)
{
    return cur >= prev ? cur - prev : 0;
}

int vert_jobs_format_stats_event(char *buf, size_t cap,
        unsigned frame, unsigned index, int count, int dungeon, int floor,
        const char *window,
        const vert_jobs_stats *cur, const vert_jobs_stats *prev)
{
    if (!buf || cap == 0) return 0;
    vert_jobs_stats zero;
    memset(&zero, 0, sizeof zero);
    if (!cur) cur = &zero;
    if (!prev) prev = &zero;
    int n = snprintf(buf, cap,
        "{\"event\":\"vert_jobs\",\"schema\":\"vert_jobs.v2\","
        "\"frame\":%u,\"index\":%u,\"count\":%d,\"dungeon\":%d,\"floor\":%d,"
        "\"window\":\"%s\",\"batches\":%llu,\"jobs\":%llu,\"vertices\":%llu,"
        "\"jobs_worker\":%llu,\"jobs_main\":%llu,"
        "\"vertices_worker\":%llu,\"vertices_main\":%llu,"
        "\"jobs_colour\":%llu,\"jobs_prep\":%llu,"
        "\"jobs_prep_reused\":%llu,\"jobs_prep_geom\":%llu,"
        "\"vertices_colour\":%llu,\"vertices_prep\":%llu,"
        "\"vertices_prep_reused\":%llu,\"vertices_prep_geom\":%llu,"
        "\"worker_bursts\":%llu,\"signals_sent\":%llu,"
        "\"worker_busy_us\":%llu,\"main_run_us\":%llu,\"main_wait_us\":%llu,"
        "\"ring_full_fallbacks\":%llu,\"inline_fallbacks\":%llu,"
        "\"near_main_draws\":%llu,\"near_main_vertices\":%llu}",
        frame, index, count, dungeon, floor, window ? window : "window",
        (unsigned long long)vj_stat_delta(cur->batches, prev->batches),
        (unsigned long long)vj_stat_delta(cur->jobs, prev->jobs),
        (unsigned long long)vj_stat_delta(cur->vertices, prev->vertices),
        (unsigned long long)vj_stat_delta(cur->jobs_worker, prev->jobs_worker),
        (unsigned long long)vj_stat_delta(cur->jobs_main, prev->jobs_main),
        (unsigned long long)vj_stat_delta(cur->vertices_worker, prev->vertices_worker),
        (unsigned long long)vj_stat_delta(cur->vertices_main, prev->vertices_main),
        (unsigned long long)vj_stat_delta(cur->jobs_colour, prev->jobs_colour),
        (unsigned long long)vj_stat_delta(cur->jobs_prep, prev->jobs_prep),
        (unsigned long long)vj_stat_delta(cur->jobs_prep_reused, prev->jobs_prep_reused),
        (unsigned long long)vj_stat_delta(cur->jobs_prep_geom, prev->jobs_prep_geom),
        (unsigned long long)vj_stat_delta(cur->vertices_colour, prev->vertices_colour),
        (unsigned long long)vj_stat_delta(cur->vertices_prep, prev->vertices_prep),
        (unsigned long long)vj_stat_delta(cur->vertices_prep_reused, prev->vertices_prep_reused),
        (unsigned long long)vj_stat_delta(cur->vertices_prep_geom, prev->vertices_prep_geom),
        (unsigned long long)vj_stat_delta(cur->worker_bursts, prev->worker_bursts),
        (unsigned long long)vj_stat_delta(cur->signals_sent, prev->signals_sent),
        (unsigned long long)vj_stat_delta(cur->worker_busy_us, prev->worker_busy_us),
        (unsigned long long)vj_stat_delta(cur->main_run_us, prev->main_run_us),
        (unsigned long long)vj_stat_delta(cur->main_wait_us, prev->main_wait_us),
        (unsigned long long)vj_stat_delta(cur->ring_full_fallbacks, prev->ring_full_fallbacks),
        (unsigned long long)vj_stat_delta(cur->inline_fallbacks, prev->inline_fallbacks),
        (unsigned long long)vj_stat_delta(cur->near_main_draws, prev->near_main_draws),
        (unsigned long long)vj_stat_delta(cur->near_main_vertices, prev->near_main_vertices));
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    if (n > 0 && (size_t)n < cap) {
        int base = n - 1;                 /* overwrite closing '}' */
        int m = snprintf(buf + base, cap - (size_t)base,
            ",\"near_class_draws\":%llu,\"near_class_vertices\":%llu,"
            "\"near_kind_box_cross\":%llu,\"near_kind_box_coarse\":%llu,"
            "\"near_kind_no_box\":%llu,\"near_kind_object\":%llu,"
            "\"near_kind_first\":%llu,\"near_kind_fallback\":%llu,"
            "\"near_inside_draws\":%llu,\"near_inside_vertices\":%llu,"
            "\"near_outside_draws\":%llu,\"near_outside_vertices\":%llu,"
            "\"near_cross_draws\":%llu,\"near_cross_vertices\":%llu,"
            "\"near_cross_triangles\":%llu,"
            "\"near_cross_inside_triangles\":%llu,"
            "\"near_cross_clip_triangles\":%llu,"
            "\"near_cross_outside_triangles\":%llu,"
            "\"near_cross_prep_vertices\":%llu,"
            "\"near_cross_clipped_polys\":%llu,"
            "\"near_cross_emitted_vertices\":%llu,"
            "\"near_cache_hits\":%llu,\"near_cache_builds\":%llu,"
            "\"near_mask_reuses\":%llu,\"near_box_proved\":%llu,"
            "\"near_group_proved\":%llu,\"near_scan_vertices\":%llu}",
            (unsigned long long)vj_stat_delta(cur->near_class_draws, prev->near_class_draws),
            (unsigned long long)vj_stat_delta(cur->near_class_vertices, prev->near_class_vertices),
            (unsigned long long)vj_stat_delta(cur->near_kind_box_cross, prev->near_kind_box_cross),
            (unsigned long long)vj_stat_delta(cur->near_kind_box_coarse, prev->near_kind_box_coarse),
            (unsigned long long)vj_stat_delta(cur->near_kind_no_box, prev->near_kind_no_box),
            (unsigned long long)vj_stat_delta(cur->near_kind_object, prev->near_kind_object),
            (unsigned long long)vj_stat_delta(cur->near_kind_first, prev->near_kind_first),
            (unsigned long long)vj_stat_delta(cur->near_kind_fallback, prev->near_kind_fallback),
            (unsigned long long)vj_stat_delta(cur->near_inside_draws, prev->near_inside_draws),
            (unsigned long long)vj_stat_delta(cur->near_inside_vertices, prev->near_inside_vertices),
            (unsigned long long)vj_stat_delta(cur->near_outside_draws, prev->near_outside_draws),
            (unsigned long long)vj_stat_delta(cur->near_outside_vertices, prev->near_outside_vertices),
            (unsigned long long)vj_stat_delta(cur->near_cross_draws, prev->near_cross_draws),
            (unsigned long long)vj_stat_delta(cur->near_cross_vertices, prev->near_cross_vertices),
            (unsigned long long)vj_stat_delta(cur->near_cross_triangles, prev->near_cross_triangles),
            (unsigned long long)vj_stat_delta(cur->near_cross_inside_triangles, prev->near_cross_inside_triangles),
            (unsigned long long)vj_stat_delta(cur->near_cross_clip_triangles, prev->near_cross_clip_triangles),
            (unsigned long long)vj_stat_delta(cur->near_cross_outside_triangles, prev->near_cross_outside_triangles),
            (unsigned long long)vj_stat_delta(cur->near_cross_prep_vertices, prev->near_cross_prep_vertices),
            (unsigned long long)vj_stat_delta(cur->near_cross_clipped_polys, prev->near_cross_clipped_polys),
            (unsigned long long)vj_stat_delta(cur->near_cross_emitted_vertices, prev->near_cross_emitted_vertices),
            (unsigned long long)vj_stat_delta(cur->near_cache_hits, prev->near_cache_hits),
            (unsigned long long)vj_stat_delta(cur->near_cache_builds, prev->near_cache_builds),
            (unsigned long long)vj_stat_delta(cur->near_mask_reuses, prev->near_mask_reuses),
            (unsigned long long)vj_stat_delta(cur->near_box_proved, prev->near_box_proved),
            (unsigned long long)vj_stat_delta(cur->near_group_proved, prev->near_group_proved),
            (unsigned long long)vj_stat_delta(cur->near_scan_vertices, prev->near_scan_vertices));
        if (m <= 0 || (size_t)base + (size_t)m >= cap) return 0;
        n = base + m;
    }
#endif
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    if (n > 0 && (size_t)n < cap) {
        int base = n - 1;                 /* overwrite closing '}' */
        int m = snprintf(buf + base, cap - (size_t)base,
            ",\"join_delays\":%llu,\"join_wait_max_us\":%llu,"
            "\"worker_priority\":%d,\"main_priority\":%d,"
            "\"main_affinity\":%d,\"jobs_worker1\":%llu,"
            "\"worker1_busy_us\":%llu,\"workers_started\":%d,"
            "\"worker_error\":%d}",
            (unsigned long long)vj_stat_delta(cur->join_delays, prev->join_delays),
            (unsigned long long)cur->join_wait_max_us,
            cur->worker_priority, cur->main_priority, cur->main_affinity,
            (unsigned long long)vj_stat_delta(cur->jobs_worker1, prev->jobs_worker1),
            (unsigned long long)vj_stat_delta(cur->worker1_busy_us,
                                             prev->worker1_busy_us),
            cur->workers_started, cur->worker_error);
        if (m <= 0 || (size_t)base + (size_t)m >= cap) return 0;
        n = base + m;
    }
#else
    if (n > 0 && (size_t)n < cap) {
        int base = n - 1;                 /* overwrite closing '}' */
        int m = snprintf(buf + base, cap - (size_t)base,
            ",\"join_delays\":%llu,\"join_wait_max_us\":%llu,"
            "\"worker_priority\":%d,\"main_priority\":%d,"
            "\"main_affinity\":%d}",
            (unsigned long long)vj_stat_delta(cur->join_delays, prev->join_delays),
            (unsigned long long)cur->join_wait_max_us,
            cur->worker_priority, cur->main_priority, cur->main_affinity);
        if (m <= 0 || (size_t)base + (size_t)m >= cap) return 0;
        n = base + m;
    }
#endif
    return n > 0 && (size_t)n < cap ? 1 : 0;
}
#if defined(VERT_JOBS_HOST_TEST)
void vert_jobs_test_set_delay_us(uint32_t us)
{
    __atomic_store_n(&s_test_delay_us, us, __ATOMIC_RELEASE);
}
void vert_jobs_test_set_pause(int paused)
{
    __atomic_store_n(&s_test_pause, paused ? 1 : 0, __ATOMIC_RELEASE);
}
void vert_jobs_test_set_hold_worker(int hold)
{
#if VERT_JOBS_WORKERS > 1
    unsigned mask = hold ? ((1u << VERT_JOBS_WORKERS) - 1u) : 0u;
    __atomic_store_n(&s_test_hold_mask, mask, __ATOMIC_RELEASE);
#else
    __atomic_store_n(&s_test_hold_worker, hold ? 1 : 0, __ATOMIC_RELEASE);
#endif
}
int vert_jobs_test_worker_held(void)
{
#if VERT_JOBS_WORKERS > 1
    return __atomic_load_n(&s_test_held_mask, __ATOMIC_ACQUIRE) != 0;
#else
    return __atomic_load_n(&s_test_worker_held, __ATOMIC_ACQUIRE);
#endif
}
int vert_jobs_test_worker_asleep(void)
{
    return __atomic_load_n(&s_asleep[0], __ATOMIC_ACQUIRE);
}
uint64_t vert_jobs_test_worker_jobs(void)
{
    return __atomic_load_n(&s_stats.jobs_worker, __ATOMIC_RELAXED);
}
void vert_jobs_test_reset_clock_reads(void)
{
    __atomic_store_n(&s_test_clock_reads, 0, __ATOMIC_RELAXED);
}
uint64_t vert_jobs_test_clock_reads(void)
{
    return __atomic_load_n(&s_test_clock_reads, __ATOMIC_RELAXED);
}
int vert_jobs_test_worker_count(void)
{
    return __atomic_load_n(&s_worker_alive, __ATOMIC_RELAXED);
}
#if VERT_JOBS_WORKERS > 1
const void *vert_jobs_test_scratch_addr(int id)
{
    if (id < 0 || id >= VERT_JOBS_WORKERS) return NULL;
    return s_worker_scratch[id];
}
#if defined(__vita__)
int vert_jobs_test_entry_invalid(unsigned args, void *argp)
{
    return vj_worker_entry((SceSize)args, argp);
}
#endif
void vert_jobs_test_set_hold_mask(unsigned mask)
{
    unsigned valid = (1u << VERT_JOBS_WORKERS) - 1u;
    __atomic_store_n(&s_test_hold_mask, mask & valid, __ATOMIC_RELEASE);
}
unsigned vert_jobs_test_held_mask(void)
{
    return __atomic_load_n(&s_test_held_mask, __ATOMIC_ACQUIRE);
}
int vert_jobs_test_worker_asleep_id(int id)
{
    if (id < 0 || id >= VERT_JOBS_WORKERS) return 0;
    return __atomic_load_n(&s_asleep[id], __ATOMIC_ACQUIRE);
}
#endif
#endif

#endif /* VITA_DEFER_VERTS */
