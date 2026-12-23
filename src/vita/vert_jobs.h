/*
 * vert_jobs.h — VITA_DEFER_VERTS: deferred per-vertex room
 * preparation on persistent free-core worker(s).  VITA_VJ_TWO_WORKERS=1 adds
 * a second worker (VERT_JOBS_WORKERS=2) woken only when several READY jobs
 * are waiting.
 *
 * Requires VITA_FRAME_PIPELINE, VITA_FAST_HALL and VITA_STAGE_BATCH.
 *
 * One batch is open for a whole frame (opened lazily by the first job of the
 * frame, including pass-0 prep recording) and is joined only at sceGxmEndScene
 * and true hazards (memory reuse/free, pool/bank reset, cache clear, discarded
 * recording, target scene end, shutdown).
 *
 * Job kinds:
 *   VJ_COLOUR        geometry-tier entry -> GPU-visible colour stream
 *   VJ_PREP          surface_prep into reserved vertices
 *   VJ_PREP_REUSED   cached colour entry -> surface_prep_reused into dst
 *   VJ_PREP_GEOM     geometry-tier entry -> private scratch final colour ->
 *                    surface_prep_reused into dst (split for large submeshes)
 *
 * Jobs copy every mutable input.  Only mesh/UV data and cache-tier entries
 * (fixed arenas, append-only until a joined clear) are shared by pointer.
 */
#ifndef OPENRECET_VITA_VERT_JOBS_H
#define OPENRECET_VITA_VERT_JOBS_H

#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST && \
    (!defined(VITA_DEFER_VERTS) || !VITA_DEFER_VERTS)
#error "VITA_MODEL_FAST requires VITA_DEFER_VERTS"
#endif

#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS

#if !defined(VITA_FRAME_PIPELINE) || !VITA_FRAME_PIPELINE
#error "VITA_DEFER_VERTS requires VITA_FRAME_PIPELINE"
#endif
#if !defined(VITA_FAST_HALL) || !VITA_FAST_HALL
#error "VITA_DEFER_VERTS requires VITA_FAST_HALL"
#endif
#if !defined(VITA_STAGE_BATCH) || !VITA_STAGE_BATCH
#error "VITA_DEFER_VERTS requires VITA_STAGE_BATCH"
#endif

#include <stdint.h>
#include <stddef.h>
#include <math.h>

#include "fast_hall.h"
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
#include "../mesh.h"
#include "surface_effect.h"
#include "model_vertex.h"
#endif

#ifndef VERT_JOBS_WORKERS
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
#define VERT_JOBS_WORKERS 2
#else
#define VERT_JOBS_WORKERS 1
#endif
#endif
#if VERT_JOBS_WORKERS > 1
/* Do not wake the second worker for one small job: it joins only when at
 * least this many READY jobs are waiting in the batch. */
#ifndef VERT_JOBS_WAKE_SECOND_JOBS
#define VERT_JOBS_WAKE_SECOND_JOBS 4u
#endif
#endif
#ifndef VERT_JOBS_RING
#define VERT_JOBS_RING 512
#endif
#ifndef VERT_JOBS_STREAM_ENTRIES
#define VERT_JOBS_STREAM_ENTRIES 512
#endif
/* Worker-private final-colour scratch; larger submeshes are split. */
#ifndef VERT_JOBS_SCRATCH_VERTS
#define VERT_JOBS_SCRATCH_VERTS 4096u
#endif
/* Clock sample interval (in empty spins) and time budget (~20 us) of the
 * worker's empty-ring poll before it sleeps on the semaphore/condvar. */
#ifndef VERT_JOBS_POLL_ITERS
#define VERT_JOBS_POLL_ITERS 256u
#endif
#ifndef VERT_JOBS_POLL_US
#define VERT_JOBS_POLL_US 20u
#endif
/* Join wait: bounded spin budget (~50 us), clock sample interval in spins,
 * and core-yield delay (~50 us) repeated until the claimed slot is DONE. */
#ifndef VERT_JOBS_JOIN_SPIN_US
#define VERT_JOBS_JOIN_SPIN_US 50u
#endif
#ifndef VERT_JOBS_JOIN_CLOCK_ITERS
#define VERT_JOBS_JOIN_CLOCK_ITERS 256u
#endif
#ifndef VERT_JOBS_JOIN_SLEEP_US
#define VERT_JOBS_JOIN_SLEEP_US 50u
#endif

#if VERT_JOBS_WORKERS < 1 || VERT_JOBS_WORKERS > 2
#error "VERT_JOBS_WORKERS must be 1 or 2"
#endif
#if VERT_JOBS_RING < 2 || VERT_JOBS_RING > 4096
#error "VERT_JOBS_RING out of range"
#endif

typedef struct vert_jobs_stats {
    uint64_t batches;
    uint64_t jobs;
    uint64_t vertices;
    uint64_t jobs_worker;
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    uint64_t jobs_worker1;
#endif
    uint64_t jobs_main;
    uint64_t vertices_worker;
    uint64_t vertices_main;
    uint64_t jobs_colour;
    uint64_t jobs_prep;
    uint64_t jobs_prep_reused;
    uint64_t jobs_prep_geom;
    uint64_t vertices_colour;
    uint64_t vertices_prep;
    uint64_t vertices_prep_reused;
    uint64_t vertices_prep_geom;
    uint64_t worker_bursts;
    uint64_t signals_sent;
    uint64_t worker_busy_us;
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    uint64_t worker1_busy_us;
#endif
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    int workers_started;
    int worker_error;
#endif
    uint64_t main_run_us;
    uint64_t main_wait_us;
    uint64_t ring_full_fallbacks;
    uint64_t inline_fallbacks;
    uint64_t near_main_draws;
    uint64_t near_main_vertices;
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    /* VITA_NEAR_JOBS (appended fields; earlier fields unchanged). */
    uint64_t near_class_draws;
    uint64_t near_class_vertices;
    uint64_t near_kind_box_cross;
    uint64_t near_kind_box_coarse;
    uint64_t near_kind_no_box;
    uint64_t near_kind_object;
    uint64_t near_kind_first;
    uint64_t near_kind_fallback;
    uint64_t near_inside_draws;
    uint64_t near_inside_vertices;
    uint64_t near_outside_draws;
    uint64_t near_outside_vertices;
    uint64_t near_cross_draws;
    uint64_t near_cross_vertices;
    uint64_t near_cross_triangles;
    uint64_t near_cross_inside_triangles;
    uint64_t near_cross_clip_triangles;
    uint64_t near_cross_outside_triangles;
    uint64_t near_cross_prep_vertices;
    uint64_t near_cross_clipped_polys;
    uint64_t near_cross_emitted_vertices;
    uint64_t near_cache_hits;
    uint64_t near_cache_builds;
    uint64_t near_mask_reuses;
    uint64_t near_box_proved;
    uint64_t near_group_proved;
    uint64_t near_scan_vertices;
#endif
    /* Vjsync liveness/priority diagnostics (appended fields).
     * join_wait_max_us is the longest single vert_jobs_join wait since the
     * previous vert_jobs_get_stats() call (i.e. the reporting window). */
    uint64_t join_delays;
    uint64_t join_wait_max_us;
    int worker_priority;
    int main_priority;
    int main_affinity;
} vert_jobs_stats;

#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
/* VITA_MODEL_FAST: one model submesh's combined skinning + surface vertex
 * preparation.  Mirrors model_draw()'s per-vertex skinning and
 * model_vertex()'s clip/colour arithmetic exactly, in the same operation
 * order, so the resulting 80-byte surface vertices are bit-identical to the
 * stock main-thread loops.  All inputs are immutable snapshots owned by the
 * caller until the vert_jobs batch is joined. */
typedef struct vert_model_job {
    const mesh_vertex *vertices;   /* full rest mesh vertices */
    const int32_t *src_vertex;     /* mesh->src_vertex or NULL */
    const void *influences;        /* const model_influence * */
    int influence_count;           /* infl_t.nv */
    int vertex_offset;
    int count;
    int skin_count;                /* nsk, capped at 64 by caller */
    const float *palette;          /* skin_count * 16 floats */
    const float *fallback;         /* 16 floats or NULL */
    const float *vp;               /* 16 floats */
    float su, sv;
    int op;
    unsigned alpha;
    surface_vertex *out;
    int *inside_out;
    int *box_valid_out;
    float *box_min_out;
    float *box_max_out;
} vert_model_job;

static inline void vert_model_job_run(const vert_model_job *j)
{
    if (j && j->inside_out) *j->inside_out = 0;
    if (j && j->box_valid_out) *j->box_valid_out = 0;
    if (!j || !j->vertices || !j->out || j->count <= 0 || !j->vp) return;
    const model_influence *infl = (const model_influence *)j->influences;
    const float (*pal)[16] = (const float (*)[16])j->palette;
    float mnx = 0.f, mxx = 0.f, mny = 0.f, mxy = 0.f, mnz = 0.f, mxz = 0.f;
    int box_valid = 1, have = 0, inside = 0;
#if NEON_KERNELS && defined(__ARM_NEON)
    /* On ARM with VITA_PREP_NEON the stock main-thread path prepared each
     * submesh with surface_neon_model_prep().  Skin into a small chunk and
     * call the same NEON batch function per chunk: the per-vertex arithmetic
     * is identical to the full-submesh call. */
    enum { VERT_MODEL_CHUNK = 64 };
    for (int base = 0; base < j->count; base += VERT_MODEL_CHUNK) {
        int n = j->count - base;
        if (n > VERT_MODEL_CHUNK) n = VERT_MODEL_CHUNK;
        mesh_vertex posed[VERT_MODEL_CHUNK];
        for (int k = 0; k < n; k++) {
            const int i = base + k;
            const int v = j->vertex_offset + i;
            mesh_vertex out = j->vertices[v];
            const float p[3] = { out.x, out.y, out.z };
            const int32_t src = j->src_vertex ? j->src_vertex[v] : -1;
            const model_influence *inf =
                (j->skin_count > 0 && infl && src >= 0 &&
                 src < j->influence_count && infl[src].n > 0)
                ? &infl[src] : NULL;
            float r[3];
            model_skin_point(r, p, j->skin_count, inf, pal, j->fallback);
            out.x = r[0]; out.y = r[1]; out.z = r[2];
            posed[k] = out;
            if (!isfinite(out.x) || !isfinite(out.y) || !isfinite(out.z)) {
                box_valid = 0;
            } else if (!have) {
                mnx = mxx = out.x; mny = mxy = out.y; mnz = mxz = out.z;
                have = 1;
            } else {
                if (out.x < mnx) mnx = out.x;
                if (out.x > mxx) mxx = out.x;
                if (out.y < mny) mny = out.y;
                if (out.y > mxy) mxy = out.y;
                if (out.z < mnz) mnz = out.z;
                if (out.z > mxz) mxz = out.z;
            }
        }
        int ci = 0;
        int rc = surface_neon_model_prep(posed, n, j->vp, j->su, j->sv,
                                         j->op, j->alpha, j->out + base, &ci);
        if (rc < 0) {
            ci = 0;
            for (int k = 0; k < n; k++) {
                surface_vertex sv = model_vertex(&posed[k], j->vp, j->su,
                                                 j->sv, j->op, j->alpha);
                j->out[base + k] = sv;
                ci += surface_distance(&sv) >= 0;
            }
        }
        inside += ci;
    }
#else
    for (int i = 0; i < j->count; i++) {
        const int v = j->vertex_offset + i;
        mesh_vertex out = j->vertices[v];
        const float p[3] = { out.x, out.y, out.z };
        const int32_t src = j->src_vertex ? j->src_vertex[v] : -1;
        const model_influence *inf =
            (j->skin_count > 0 && infl && src >= 0 &&
             src < j->influence_count && infl[src].n > 0)
            ? &infl[src] : NULL;
        float r[3];
        model_skin_point(r, p, j->skin_count, inf, pal, j->fallback);
        out.x = r[0]; out.y = r[1]; out.z = r[2];
        if (!isfinite(out.x) || !isfinite(out.y) || !isfinite(out.z)) {
            box_valid = 0;
        } else if (!have) {
            mnx = mxx = out.x; mny = mxy = out.y; mnz = mxz = out.z;
            have = 1;
        } else {
            if (out.x < mnx) mnx = out.x;
            if (out.x > mxx) mxx = out.x;
            if (out.y < mny) mny = out.y;
            if (out.y > mxy) mxy = out.y;
            if (out.z < mnz) mnz = out.z;
            if (out.z > mxz) mxz = out.z;
        }
        surface_vertex sv = model_vertex(&out, j->vp, j->su, j->sv,
                                         j->op, j->alpha);
        j->out[i] = sv;
        inside += surface_distance(&sv) >= 0;
    }
#endif
    if (j->inside_out) *j->inside_out = inside;
    if (j->box_valid_out) *j->box_valid_out = box_valid && have;
    if (j->box_min_out && box_valid && have) {
        j->box_min_out[0] = mnx; j->box_min_out[1] = mny;
        j->box_min_out[2] = mnz;
    }
    if (j->box_max_out && box_valid && have) {
        j->box_max_out[0] = mxx; j->box_max_out[1] = mxy;
        j->box_max_out[2] = mxz;
    }
}
#endif

int  vert_jobs_init(void);
void vert_jobs_shutdown(void);

/* Explicitly open an empty batch (tests/first-job fallback).  Room code does
 * not call this: the first submitted job opens the frame batch lazily. */
void vert_jobs_batch_begin(void);
void vert_jobs_join(void);
int  vert_jobs_pending(void);

/* Conservative AABB proof of p[2]+p[3] > 0 for every vertex under wvp. */
static inline int vert_jobs_aabb_in_front(const float mn[3], const float mx[3],
                                          const float *wvp)
{
    if (!mn || !mx || !wvp) return 0;
    for (int i = 0; i < 16; i++)
        if (!isfinite(wvp[i])) return 0;
    for (int k = 0; k < 3; k++)
        if (!isfinite(mn[k]) || !isfinite(mx[k]) || mn[k] > mx[k]) return 0;
    float A = wvp[2] + wvp[3], B = wvp[6] + wvp[7],
          C = wvp[10] + wvp[11], D = wvp[14] + wvp[15];
    if (!isfinite(A) || !isfinite(B) || !isfinite(C) || !isfinite(D)) return 0;
    float xlo = A >= 0 ? mn[0] : mx[0];
    float ylo = B >= 0 ? mn[1] : mx[1];
    float zlo = C >= 0 ? mn[2] : mx[2];
    float lo = A * xlo + B * ylo + C * zlo + D;
    if (!isfinite(lo)) return 0;
    float ax = fabsf(mn[0]) > fabsf(mx[0]) ? fabsf(mn[0]) : fabsf(mx[0]);
    float ay = fabsf(mn[1]) > fabsf(mx[1]) ? fabsf(mn[1]) : fabsf(mx[1]);
    float az = fabsf(mn[2]) > fabsf(mx[2]) ? fabsf(mn[2]) : fabsf(mx[2]);
    float mag = (fabsf(wvp[2]) + fabsf(wvp[3])) * ax +
                (fabsf(wvp[6]) + fabsf(wvp[7])) * ay +
                (fabsf(wvp[10]) + fabsf(wvp[11])) * az +
                fabsf(wvp[14]) + fabsf(wvp[15]);
    float margin = mag * (1.f / 8192.f) + 0.0001f;
    if (!isfinite(mag) || !isfinite(margin)) return 0;
    return lo > margin;
}

int vert_jobs_submit_prep(const surface_prep_in *in, surface_vertex *dst);
int vert_jobs_submit_prep_reused(const surface_prep_in *in,
                                 const surface_reuse_vertex *src,
                                 surface_vertex *dst);
int vert_jobs_submit_prep_geom(const surface_prep_in *in, const void *geom,
                               surface_vertex *dst);
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
int vert_jobs_submit_prep_geom_ex(const surface_prep_in *in, const void *geom,
                                  surface_vertex *dst, int geom_dot_fresh);
#endif
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
int vert_jobs_submit_model(const vert_model_job *job);
#endif

#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
/* Job (a): colour finalise from geometry tier into shared GPU-visible stream. */
int vert_jobs_colour_stream(fast_hall_cache *c, const surface_prep_in *in,
                            const void *mesh, int submesh, unsigned epoch,
                            void *(*alloc)(void *user, unsigned bytes),
                            void *alloc_user,
                            surface_reuse_vertex **out_stream);
#endif

/* Existing colour-tier entry for the current light (no build, no insert). */
int vert_jobs_hall_colour_hit(fast_hall_cache *c, const surface_prep_in *in,
                              const void *mesh, int submesh,
                              const surface_reuse_vertex **out_src);
/* Main-thread geometry-tier lookup/bookkeeping; NULL on full/disabled. */
const void *vert_jobs_geom_lookup(fast_hall_cache *c, const surface_prep_in *in,
                                  const void *mesh, int submesh);
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
const void *vert_jobs_geom_lookup_fresh(fast_hall_cache *c,
                                        const surface_prep_in *in,
                                        const void *mesh, int submesh,
                                        int *dot_fresh);
#endif

/* Count a draw left on the main thread because the AABB did not prove it in
 * front of the near plane. */
void vert_jobs_note_main_near(unsigned vertices);

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
/* VITA_NEAR_JOBS cheap per-draw classification/split counters. */
enum {
    VJ_NEAR_REASON_BOX_CROSS  = 1u << 0,
    VJ_NEAR_REASON_BOX_COARSE = 1u << 1,
    VJ_NEAR_REASON_NO_BOX     = 1u << 2,
    VJ_NEAR_REASON_OBJECT     = 1u << 3,
    VJ_NEAR_REASON_FIRST      = 1u << 4,
    VJ_NEAR_REASON_FALLBACK   = 1u << 5
};
enum {
    VJ_NEAR_RESULT_FALLBACK = 0,
    VJ_NEAR_RESULT_INSIDE = 1,
    VJ_NEAR_RESULT_OUTSIDE = 2,
    VJ_NEAR_RESULT_CROSS = 3
};
void vert_jobs_note_near_draw(unsigned vertices, unsigned reason,
                              int result, unsigned inside_tris,
                              unsigned cross_tris, unsigned outside_tris,
                              unsigned prep_vertices,
                              unsigned clipped_polys,
                              int cache_hit, int first_use,
                              int box_proved, int group_proved,
                              unsigned scanned_vertices);
void vert_jobs_note_near_cache(unsigned cache_hits, unsigned cache_builds,
                               unsigned mask_reuses);
void vert_jobs_note_near_split(unsigned prep_vertices, unsigned clipped_polys,
                               unsigned emitted_vertices);
void vert_jobs_note_near_fallback(void);
#endif

void vert_jobs_get_stats(vert_jobs_stats *out);
int  vert_jobs_format_stats_event(char *buf, size_t cap,
        unsigned frame, unsigned index, int count, int dungeon, int floor,
        const char *window,
        const vert_jobs_stats *cur, const vert_jobs_stats *prev);

#if defined(VERT_JOBS_HOST_TEST)
void     vert_jobs_test_set_delay_us(uint32_t us);
void     vert_jobs_test_set_pause(int paused);
void     vert_jobs_test_set_hold_worker(int hold);
int      vert_jobs_test_worker_held(void);
int      vert_jobs_test_worker_asleep(void);
uint64_t vert_jobs_test_worker_jobs(void);
void     vert_jobs_test_reset_clock_reads(void);
uint64_t vert_jobs_test_clock_reads(void);
int      vert_jobs_test_worker_count(void);
#if VERT_JOBS_WORKERS > 1
const void *vert_jobs_test_scratch_addr(int id);
int      vert_jobs_test_entry_invalid(unsigned args, void *argp);
void     vert_jobs_test_set_hold_mask(unsigned mask);
unsigned vert_jobs_test_held_mask(void);
int      vert_jobs_test_worker_asleep_id(int id);
#endif
#endif

#endif /* VITA_DEFER_VERTS */

#endif /* OPENRECET_VITA_VERT_JOBS_H */
