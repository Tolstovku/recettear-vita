#pragma once
/* VITA_NEAR_JOBS: near-plane classification, cached per-mesh/group bounds and
 * exact order-preserving crossing split for room draws.
 *
 * The header is only included by room.c when VITA_NEAR_JOBS=1,
 * which requires VITA_DEFER_VERTS, VITA_OBJECT_GPU, VITA_FAST_HALL and
 * VITA_GPU_TRANSFORM.  Pure C (no GXM/libvita2d), host-testable.
 *
 * The exact predicate is the one surface_prep()/surface_distance() uses:
 *     d = (x*wvp[2] + y*wvp[6] + z*wvp[10] + wvp[14])
 *       + (x*wvp[3] + y*wvp[7] + z*wvp[11] + wvp[15])
 *     inside = d >= 0
 * Only the two clip-space rows are evaluated (no colour/fog work).  On ARM
 * the ambiguous vertex groups are scanned four vertices at a time with NEON,
 * in the same left-associated operation order (no FMA).
 *
 * A conservative linear range proof over a cached per-submesh AABB (and over
 * cached contiguous vertex-group AABBs when the submesh AABB is too coarse)
 * resolves whole groups/vertices as inside or outside without reading them.
 * Anything not strictly proved is scanned exactly.  Cache entries are keyed
 * by mesh pointer, vertex pointer, submesh, offset, count and generation;
 * a generation change clears every box and per-vertex mask before reuse so a
 * freed/reused mesh can never consult a stale box or mask. */

#include <stdint.h>
#include <string.h>
#include <math.h>

#include "mesh.h"
#include "surface_prep.h"

#ifndef NEAR_JOBS_MAX_VERTS
#define NEAR_JOBS_MAX_VERTS 8192
#endif
#ifndef NEAR_JOBS_BOUNDS_ENTRIES
#define NEAR_JOBS_BOUNDS_ENTRIES 128
#endif
#ifndef NEAR_JOBS_GROUP_VERTS
#define NEAR_JOBS_GROUP_VERTS 32
#endif
#ifndef NEAR_JOBS_MAX_GROUPS
#define NEAR_JOBS_MAX_GROUPS 32
#endif
#define NEAR_JOBS_MASK_WORDS ((NEAR_JOBS_MAX_VERTS + 31) / 32)
#define NEAR_JOBS_MARGIN_REL (1.f / 4096.f)
#define NEAR_JOBS_MARGIN_ABS 0.001f

_Static_assert((NEAR_JOBS_MAX_VERTS % 32) == 0, "mask word layout");
_Static_assert(NEAR_JOBS_GROUP_VERTS * NEAR_JOBS_MAX_GROUPS <= NEAR_JOBS_MAX_VERTS,
               "group table fits vertex cap");

enum {
    NEAR_JOBS_TRI_INSIDE = 0,
    NEAR_JOBS_TRI_OUTSIDE = 1,
    NEAR_JOBS_TRI_CROSS = 2
};

enum {
    NEAR_JOBS_BOX_INVALID = 0,
    NEAR_JOBS_BOX_FRONT = 1,
    NEAR_JOBS_BOX_BEHIND = 2,
    NEAR_JOBS_BOX_CROSS = 3,
    NEAR_JOBS_BOX_COARSE = 4
};

typedef struct { float min[3], max[3]; } near_jobs_aabb;

typedef struct {
    const void *mesh;
    const mesh_vertex *vertices;
    uint32_t generation;
    int submesh, offset, count;
    near_jobs_aabb box;
    int box_valid;
    int group_count;
    near_jobs_aabb group[NEAR_JOBS_MAX_GROUPS];
    uint8_t group_valid[NEAR_JOBS_MAX_GROUPS];
    float rows[8];                    /* wvp rows 2 and 3, exact bits */
    uint32_t mask[NEAR_JOBS_MASK_WORDS];
    int mask_valid;
    int mask_inside;
} near_jobs_entry;

typedef struct {
    const mesh_vertex *vkey[NEAR_JOBS_BOUNDS_ENTRIES]; /* compact first-level key */
    near_jobs_entry entry[NEAR_JOBS_BOUNDS_ENTRIES];
    int entries;
    int active;
    uint32_t generation;
    uint64_t lookups, hits, builds, mask_reuses;
    uint64_t box_proved, group_proved, scans, scan_vertices;
} near_jobs_cache;

typedef struct {
    const surface_prep_in *in;
    int count;
    int inside;
    int all_inside, all_outside;
    int valid;
    int cache_hit, mask_reused, box_proved, group_proved, scanned;
    int first_use;
    int reason;              /* VJ_NEAR_REASON_* supplied by room.c */
    uint32_t mask[NEAR_JOBS_MASK_WORDS];
#if defined(VITA_NEAR_FAST) && VITA_NEAR_FAST
    struct near_fast *fast;          /* near_fast.h lists of this draw, or NULL */
    const uint16_t *cpu_indices;     /* the mesh's own copy of its indices */
#endif
} near_jobs_plan;

typedef struct {
    int total, inside, outside, crossing;
} near_jobs_tri_counts;

typedef struct {
    int inside_runs;
    int inside_tris;
    int outside_tris;
    int crossing_tris;
    int clipped_polys;
    int clipped_vertices;
    int prepared_vertices;   /* crossing vertices prepared locally on main */
    int emitted_vertices;
} near_jobs_cross_stats;

static inline int near_jobs_bit(const uint32_t *mask, int i)
{
    return (int)((mask[i >> 5] >> (i & 31)) & 1u);
}

static inline void near_jobs_set_bit(uint32_t *mask, int i, int inside)
{
    uint32_t bit = 1u << (i & 31);
    if (inside) mask[i >> 5] |= bit;
    else mask[i >> 5] &= ~bit;
}

static inline void near_jobs_clear_mask(uint32_t *mask, int count)
{
    int words = (count + 31) >> 5;
    if (words > NEAR_JOBS_MASK_WORDS) words = NEAR_JOBS_MASK_WORDS;
    if (words > 0) memset(mask, 0, (size_t)words * sizeof *mask);
}

static inline void near_jobs_fill_mask(uint32_t *mask, int count, int inside)
{
    int words = (count + 31) >> 5;
    if (words > NEAR_JOBS_MASK_WORDS) words = NEAR_JOBS_MASK_WORDS;
    for (int w = 0; w < words; w++) mask[w] = inside ? ~0u : 0u;
    if (inside && (count & 31)) {
        int w = (count - 1) >> 5;
        mask[w] = (1u << (count & 31)) - 1u;
    }
}

static inline void near_jobs_rows_make(float rows[8], const float *wvp)
{
    rows[0] = wvp[2];  rows[1] = wvp[6];
    rows[2] = wvp[10]; rows[3] = wvp[14];
    rows[4] = wvp[3];  rows[5] = wvp[7];
    rows[6] = wvp[11]; rows[7] = wvp[15];
}

static inline int near_jobs_wvp_finite(const float *wvp)
{
    if (!wvp) return 0;
    for (int i = 0; i < 16; i++)
        if (!isfinite(wvp[i])) return 0;
    return 1;
}

static inline int near_jobs_aabb_build(near_jobs_aabb *b, const mesh_vertex *v,
                                       int count)
{
    if (!b || !v || count <= 0) return 0;
    float mnx = v[0].x, mxx = mnx;
    float mny = v[0].y, mxy = mny;
    float mnz = v[0].z, mxz = mnz;
    if (!isfinite(mnx) || !isfinite(mny) || !isfinite(mnz)) return 0;
    for (int i = 1; i < count; i++) {
        if (!isfinite(v[i].x) || !isfinite(v[i].y) || !isfinite(v[i].z))
            return 0;
        if (v[i].x < mnx) mnx = v[i].x;
        if (v[i].x > mxx) mxx = v[i].x;
        if (v[i].y < mny) mny = v[i].y;
        if (v[i].y > mxy) mxy = v[i].y;
        if (v[i].z < mnz) mnz = v[i].z;
        if (v[i].z > mxz) mxz = v[i].z;
    }
    b->min[0] = mnx; b->max[0] = mxx;
    b->min[1] = mny; b->max[1] = mxy;
    b->min[2] = mnz; b->max[2] = mxz;
    return 1;
}

static inline int near_jobs_aabb_finite(const near_jobs_aabb *b)
{
    if (!b) return 0;
    for (int k = 0; k < 3; k++)
        if (!isfinite(b->min[k]) || !isfinite(b->max[k]) ||
            b->min[k] > b->max[k])
            return 0;
    return 1;
}

/* Conservative range of the near-plane linear form z+w over an AABB.
 * side = +1 proves every vertex d > 0, -1 proves every vertex d < 0, 0 means
 * unknown.  The magnitude uses the original row terms plus the combined
 * form's terms so cancellation/rounding cannot invalidate the margin. */
static inline int near_jobs_aabb_near_side(const near_jobs_aabb *b,
                                           const float *wvp, int *side)
{
    if (side) *side = 0;
    if (!b || !wvp || !near_jobs_aabb_finite(b) || !near_jobs_wvp_finite(wvp))
        return 0;
    float A = wvp[2] + wvp[3];
    float B = wvp[6] + wvp[7];
    float C = wvp[10] + wvp[11];
    float D = wvp[14] + wvp[15];
    if (!isfinite(A) || !isfinite(B) || !isfinite(C) || !isfinite(D)) return 0;
    float xlo = A >= 0 ? b->min[0] : b->max[0];
    float ylo = B >= 0 ? b->min[1] : b->max[1];
    float zlo = C >= 0 ? b->min[2] : b->max[2];
    float xhi = A >= 0 ? b->max[0] : b->min[0];
    float yhi = B >= 0 ? b->max[1] : b->min[1];
    float zhi = C >= 0 ? b->max[2] : b->min[2];
    float lo = A * xlo + B * ylo + C * zlo + D;
    float hi = A * xhi + B * yhi + C * zhi + D;
    float ax = fabsf(b->min[0]) > fabsf(b->max[0]) ? fabsf(b->min[0]) : fabsf(b->max[0]);
    float ay = fabsf(b->min[1]) > fabsf(b->max[1]) ? fabsf(b->min[1]) : fabsf(b->max[1]);
    float az = fabsf(b->min[2]) > fabsf(b->max[2]) ? fabsf(b->min[2]) : fabsf(b->max[2]);
    float mag = (fabsf(wvp[2]) + fabsf(wvp[3])) * ax +
                (fabsf(wvp[6]) + fabsf(wvp[7])) * ay +
                (fabsf(wvp[10]) + fabsf(wvp[11])) * az +
                fabsf(wvp[14]) + fabsf(wvp[15]);
    float margin = mag * NEAR_JOBS_MARGIN_REL + NEAR_JOBS_MARGIN_ABS;
    if (!isfinite(lo) || !isfinite(hi) || !isfinite(mag) || !isfinite(margin))
        return 0;
    if (lo > margin) { if (side) *side = 1; return 1; }
    if (hi < -margin) { if (side) *side = -1; return 1; }
    return 0;
}

/* Diagnostics/reason classification for an existing AABB box: front/behind
 * when proved, CROSS when the un-margined range straddles the near plane,
 * otherwise COARSE/INVALID. */
static inline int near_jobs_aabb_relation(const float mn[3], const float mx[3],
                                          const float *wvp)
{
    if (!mn || !mx || !wvp) return NEAR_JOBS_BOX_INVALID;
    near_jobs_aabb b;
    memcpy(b.min, mn, sizeof b.min);
    memcpy(b.max, mx, sizeof b.max);
    if (!near_jobs_aabb_finite(&b) || !near_jobs_wvp_finite(wvp))
        return NEAR_JOBS_BOX_INVALID;
    int side = 0;
    if (near_jobs_aabb_near_side(&b, wvp, &side)) {
        if (side > 0) return NEAR_JOBS_BOX_FRONT;
        if (side < 0) return NEAR_JOBS_BOX_BEHIND;
    }
    float A = wvp[2] + wvp[3];
    float B = wvp[6] + wvp[7];
    float C = wvp[10] + wvp[11];
    float D = wvp[14] + wvp[15];
    float lo = A * (A >= 0 ? b.min[0] : b.max[0]) +
               B * (B >= 0 ? b.min[1] : b.max[1]) +
               C * (C >= 0 ? b.min[2] : b.max[2]) + D;
    float hi = A * (A >= 0 ? b.max[0] : b.min[0]) +
               B * (B >= 0 ? b.max[1] : b.min[1]) +
               C * (C >= 0 ? b.max[2] : b.min[2]) + D;
    if (isfinite(lo) && isfinite(hi) && lo <= 0.0f && hi >= 0.0f)
        return NEAR_JOBS_BOX_CROSS;
    return NEAR_JOBS_BOX_COARSE;
}

/* Exact scalar predicate matching surface_prep's p[2] + p[3] >= 0. */
static inline int near_jobs_vertex_inside(const mesh_vertex *v, const float *wvp)
{
    float z = v->x * wvp[2] + v->y * wvp[6] + v->z * wvp[10] + wvp[14];
    float w = v->x * wvp[3] + v->y * wvp[7] + v->z * wvp[11] + wvp[15];
    return z + w >= 0.0f;
}

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
/* Four vertices per iteration with a 4x4 transpose, exactly the operation
 * order of surface_neon_gpu_inside() and surface_prep(). */
static inline int near_jobs_scan_group(const mesh_vertex *v, int start, int n,
                                       const float *wvp, uint32_t *mask)
{
    if (n <= 0) return 0;
    float32x4_t zx = vdupq_n_f32(wvp[2]), zy = vdupq_n_f32(wvp[6]);
    float32x4_t zz = vdupq_n_f32(wvp[10]), zc = vdupq_n_f32(wvp[14]);
    float32x4_t wx = vdupq_n_f32(wvp[3]), wy = vdupq_n_f32(wvp[7]);
    float32x4_t wz = vdupq_n_f32(wvp[11]), wc = vdupq_n_f32(wvp[15]);
    int inside = 0, i = 0;
    for (; i + 4 <= n; i += 4) {
        const mesh_vertex *q = v + start + i;
        float32x4_t r0 = vld1q_f32(&q[0].x);
        float32x4_t r1 = vld1q_f32(&q[1].x);
        float32x4_t r2 = vld1q_f32(&q[2].x);
        float32x4_t r3 = vld1q_f32(&q[3].x);
        float32x4x2_t t0 = vtrnq_f32(r0, r1);
        float32x4x2_t t1 = vtrnq_f32(r2, r3);
        float32x4_t xv = vcombine_f32(vget_low_f32(t0.val[0]),
                                      vget_low_f32(t1.val[0]));
        float32x4_t yv = vcombine_f32(vget_low_f32(t0.val[1]),
                                      vget_low_f32(t1.val[1]));
        float32x4_t zv = vcombine_f32(vget_high_f32(t0.val[0]),
                                      vget_high_f32(t1.val[0]));
        float32x4_t pz = vaddq_f32(
            vaddq_f32(vaddq_f32(vmulq_f32(xv, zx), vmulq_f32(yv, zy)),
                      vmulq_f32(zv, zz)), zc);
        float32x4_t pw = vaddq_f32(
            vaddq_f32(vaddq_f32(vmulq_f32(xv, wx), vmulq_f32(yv, wy)),
                      vmulq_f32(zv, wz)), wc);
        float d0 = vgetq_lane_f32(pz, 0) + vgetq_lane_f32(pw, 0);
        float d1 = vgetq_lane_f32(pz, 1) + vgetq_lane_f32(pw, 1);
        float d2 = vgetq_lane_f32(pz, 2) + vgetq_lane_f32(pw, 2);
        float d3 = vgetq_lane_f32(pz, 3) + vgetq_lane_f32(pw, 3);
        int in0 = d0 >= 0.0f, in1 = d1 >= 0.0f;
        int in2 = d2 >= 0.0f, in3 = d3 >= 0.0f;
        near_jobs_set_bit(mask, start + i + 0, in0);
        near_jobs_set_bit(mask, start + i + 1, in1);
        near_jobs_set_bit(mask, start + i + 2, in2);
        near_jobs_set_bit(mask, start + i + 3, in3);
        inside += in0 + in1 + in2 + in3;
    }
    for (; i < n; i++) {
        const mesh_vertex *q = v + start + i;
        float32x4_t xv = vdupq_n_f32(q->x);
        float32x4_t yv = vdupq_n_f32(q->y);
        float32x4_t zv = vdupq_n_f32(q->z);
        float32x4_t pz = vaddq_f32(
            vaddq_f32(vaddq_f32(vmulq_f32(xv, zx), vmulq_f32(yv, zy)),
                      vmulq_f32(zv, zz)), zc);
        float32x4_t pw = vaddq_f32(
            vaddq_f32(vaddq_f32(vmulq_f32(xv, wx), vmulq_f32(yv, wy)),
                      vmulq_f32(zv, wz)), wc);
        int in = vgetq_lane_f32(pz, 0) + vgetq_lane_f32(pw, 0) >= 0.0f;
        near_jobs_set_bit(mask, start + i, in);
        inside += in;
    }
    return inside;
}
#else
static inline int near_jobs_scan_group(const mesh_vertex *v, int start, int n,
                                       const float *wvp, uint32_t *mask)
{
    int inside = 0;
    for (int i = 0; i < n; i++) {
        int in = near_jobs_vertex_inside(v + start + i, wvp);
        near_jobs_set_bit(mask, start + i, in);
        inside += in;
    }
    return inside;
}
#endif

static inline void near_jobs_cache_reset(near_jobs_cache *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
}

static inline void near_jobs_cache_frame(near_jobs_cache *c, uint32_t generation)
{
    if (!c) return;
    if (!c->active || c->generation != generation) {
        c->entries = 0;
        c->active = 1;
        c->generation = generation;
    }
}

static inline near_jobs_entry *near_jobs_cache_find(near_jobs_cache *c,
        const void *mesh, const mesh_vertex *verts, int submesh, int count,
        uint32_t generation, int *created)
{
    if (created) *created = 0;
    if (!c) return NULL;
    near_jobs_cache_frame(c, generation);
    c->lookups++;
    for (int i = 0; i < c->entries; i++) {
        if (c->vkey[i] != verts) continue;
        near_jobs_entry *e = &c->entry[i];
        if (e->mesh == mesh && e->vertices == verts &&
            e->generation == generation && e->submesh == submesh &&
            e->count == count && e->offset == 0) {
            c->hits++;
            return e;
        }
    }
    if (c->entries >= NEAR_JOBS_BOUNDS_ENTRIES) return NULL;
    c->vkey[c->entries] = verts;
    near_jobs_entry *e = &c->entry[c->entries++];
    memset(e, 0, sizeof *e);
    e->mesh = mesh;
    e->vertices = verts;
    e->generation = generation;
    e->submesh = submesh;
    e->offset = 0;
    e->count = count;
    e->box_valid = near_jobs_aabb_build(&e->box, verts, count);
    if (e->box_valid) {
        int ng = (count + NEAR_JOBS_GROUP_VERTS - 1) / NEAR_JOBS_GROUP_VERTS;
        if (ng > NEAR_JOBS_MAX_GROUPS) ng = 0;
        e->group_count = ng;
        for (int g = 0; g < ng; g++) {
            int start = g * NEAR_JOBS_GROUP_VERTS;
            int n = count - start;
            if (n > NEAR_JOBS_GROUP_VERTS) n = NEAR_JOBS_GROUP_VERTS;
            e->group_valid[g] = (uint8_t)near_jobs_aabb_build(
                &e->group[g], verts + start, n);
        }
    }
    c->builds++;
    if (created) *created = 1;
    return e;
}

/* Classify a draw's raw vertices.  Returns 1 when the classification is
 * valid (all_inside/all_outside or a crossing mask), 0 when the caller must
 * keep the stock path (too large / invalid / non-finite matrix). */
static inline int near_jobs_plan_build(near_jobs_cache *cache,
                                       near_jobs_plan *plan,
                                       const surface_prep_in *in,
                                       const void *mesh, int submesh,
                                       uint32_t generation)
{
    if (!plan) return 0;
    memset(plan, 0, sizeof *plan);
    if (!in || !in->vertices || !in->wvp || in->count <= 0 ||
        in->count > NEAR_JOBS_MAX_VERTS || !near_jobs_wvp_finite(in->wvp))
        return 0;
    const int count = in->count;
    const mesh_vertex *verts = in->vertices;
    plan->in = NULL; /* the caller's classification input is partial; room.c sets the full one */
    plan->count = count;
    plan->valid = 1;
    float rows[8];
    near_jobs_rows_make(rows, in->wvp);
    int created = 0;
    near_jobs_entry *e = near_jobs_cache_find(cache, mesh, verts, submesh,
                                              count, generation, &created);
    plan->first_use = created;
    if (e && e->mask_valid && memcmp(e->rows, rows, sizeof rows) == 0) {
        int nwords = (count + 31) >> 5;
        memcpy(plan->mask, e->mask, (size_t)nwords * sizeof plan->mask[0]);
        plan->inside = e->mask_inside;
        plan->cache_hit = 1;
        plan->mask_reused = 1;
        if (cache) cache->mask_reuses++;
        plan->all_inside = plan->inside == count;
        plan->all_outside = plan->inside == 0;
        return 1;
    }

    int inside = 0;
    int handled = 0;
    if (e && e->box_valid) {
        int side = 0;
        if (near_jobs_aabb_near_side(&e->box, in->wvp, &side)) {
            handled = 1;
            if (side > 0) {
                near_jobs_fill_mask(plan->mask, count, 1);
                inside = count;
                plan->box_proved = 1;
                if (cache) cache->box_proved++;
            } else {
                near_jobs_clear_mask(plan->mask, count);
                inside = 0;
                plan->box_proved = 1;
                if (cache) cache->box_proved++;
            }
        } else if (e->group_count > 0) {
            handled = 1;
            near_jobs_clear_mask(plan->mask, count);
            plan->group_proved = 1;
            for (int g = 0; g < e->group_count; g++) {
                int start = g * NEAR_JOBS_GROUP_VERTS;
                int n = count - start;
                if (n > NEAR_JOBS_GROUP_VERTS) n = NEAR_JOBS_GROUP_VERTS;
                int gside = 0;
                if (e->group_valid[g] &&
                    near_jobs_aabb_near_side(&e->group[g], in->wvp, &gside)) {
                    if (gside > 0) {
                        for (int k = 0; k < n; k++)
                            near_jobs_set_bit(plan->mask, start + k, 1);
                        inside += n;
                    }
                    if (cache) cache->group_proved++;
                } else {
                    plan->scanned = 1;
                    inside += near_jobs_scan_group(verts, start, n, in->wvp,
                                                   plan->mask);
                    if (cache) {
                        cache->scans++;
                        cache->scan_vertices += (uint64_t)n;
                    }
                }
            }
        }
    }
    if (!handled) {
        near_jobs_clear_mask(plan->mask, count);
        inside = near_jobs_scan_group(verts, 0, count, in->wvp, plan->mask);
        plan->scanned = 1;
        if (cache) {
            cache->scans++;
            cache->scan_vertices += (uint64_t)count;
        }
    }
    plan->inside = inside;
    plan->all_inside = inside == count;
    plan->all_outside = inside == 0;
    if (e) {
        int nwords = (count + 31) >> 5;
        memset(e->mask, 0, sizeof e->mask);
        memcpy(e->mask, plan->mask, (size_t)nwords * sizeof e->mask[0]);
        memcpy(e->rows, rows, sizeof rows);
        e->mask_inside = inside;
        e->mask_valid = 1;
    }
    return 1;
}

static inline int near_jobs_tri_state(const uint32_t *mask,
                                      uint16_t a, uint16_t b, uint16_t c)
{
    int ia = near_jobs_bit(mask, a);
    int ib = near_jobs_bit(mask, b);
    int ic = near_jobs_bit(mask, c);
    if (ia && ib && ic) return NEAR_JOBS_TRI_INSIDE;
    if (!ia && !ib && !ic) return NEAR_JOBS_TRI_OUTSIDE;
    return NEAR_JOBS_TRI_CROSS;
}

/* Scan a triangle list with the classified mask.  Returns 0 on success, -1
 * when an index is outside [0, count). */
static inline int near_jobs_plan_triangles(const near_jobs_plan *plan,
                                           const uint16_t *indices,
                                           int index_count,
                                           near_jobs_tri_counts *out)
{
    if (out) memset(out, 0, sizeof *out);
    if (!plan || !plan->valid || !indices || index_count < 0) return -1;
    int total = 0, in = 0, off = 0, cr = 0;
    for (int i = 0; i + 2 < index_count; i += 3) {
        uint16_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
        if (a >= plan->count || b >= plan->count || c >= plan->count)
            return -1;
        int st = near_jobs_tri_state(plan->mask, a, b, c);
        total++;
        if (st == NEAR_JOBS_TRI_INSIDE) in++;
        else if (st == NEAR_JOBS_TRI_OUTSIDE) off++;
        else cr++;
    }
    if (out) {
        out->total = total;
        out->inside = in;
        out->outside = off;
        out->crossing = cr;
    }
    return 0;
}

/* Prepare just one vertex with the exact surface_prep expressions.  The
 * single-element call uses the same vertices/uv/projection/colour arithmetic
 * as the full submesh loop, so its 80 bytes are bit-identical to slot
 * `index` of the full array (the loop body is independent per vertex). */
static inline void near_jobs_prep_one(const surface_prep_in *in, int index,
                                      surface_vertex *out)
{
    if (!in || !out || index < 0 || index >= in->count) return;
    surface_prep_in one = *in;
    one.vertices = in->vertices + index;
    one.uv = (const uint8_t *)in->uv + (size_t)index * (size_t)in->uv_stride;
    one.count = 1;
    (void)surface_prep(&one, out);
}

/* Clip one crossing triangle after preparing only its three vertices. */
static inline int near_jobs_clip_triangle(const surface_prep_in *in,
                                          uint16_t ia, uint16_t ib, uint16_t ic,
                                          surface_vertex cut[4])
{
    surface_vertex local[3];
    near_jobs_prep_one(in, (int)ia, &local[0]);
    near_jobs_prep_one(in, (int)ib, &local[1]);
    near_jobs_prep_one(in, (int)ic, &local[2]);
    static const uint16_t lidx[3] = {0, 1, 2};
    return surface_clip(local, lidx, cut);
}

typedef struct {
    void *user;
    int (*draw_indexed)(void *user, const surface_vertex *v,
                        const uint16_t *idx, int start, int count);
    int (*draw_poly)(void *user, const surface_vertex cut[4], int n);
} near_jobs_sink;

/* Exact order-preserving emission for a crossing draw.  Fully-inside
 * triangles stay in maximal runs and reference `full_out` (prepared off the
 * main thread through the deferred path); every triangle that touches/
 * crosses the near plane is prepared and clipped locally with the stock
 * surface_clip() arithmetic; all-outside triangles emit nothing.  The order
 * of emitted triangles and every emitted vertex byte is identical to the
 * stock surface_split() path over a fully prepared array. */
static inline int near_jobs_split_optimized(const near_jobs_plan *plan,
                                            const surface_vertex *full_out,
                                            const uint16_t *indices,
                                            int index_count,
                                            const surface_prep_in *in,
                                            const near_jobs_sink *sink,
                                            near_jobs_cross_stats *st)
{
    if (st) memset(st, 0, sizeof *st);
    if (!plan || !plan->valid || !full_out || !indices || !in || !in->uv ||
        !in->world || !sink ||
        !sink->draw_indexed || !sink->draw_poly)
        return -1;
    int start = 0;
    for (int i = 0; i + 2 < index_count; i += 3) {
        uint16_t ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia >= plan->count || ib >= plan->count || ic >= plan->count)
            return -1;
        int state = near_jobs_tri_state(plan->mask, ia, ib, ic);
        if (state == NEAR_JOBS_TRI_INSIDE) {
            if (st) st->inside_tris++;
            continue;
        }
        if (state == NEAR_JOBS_TRI_OUTSIDE) {
            if (st) st->outside_tris++;
        } else {
            if (st) st->crossing_tris++;
        }
        if (i > start) {
            if (sink->draw_indexed(sink->user, full_out, indices, start,
                                   i - start) < 0)
                return -1;
            if (st) {
                st->inside_runs++;
                st->emitted_vertices += i - start;
            }
        }
        start = i + 3;
        if (state == NEAR_JOBS_TRI_OUTSIDE) continue;
        surface_vertex cut[4];
        int n = near_jobs_clip_triangle(in, ia, ib, ic, cut);
        if (st) {
            st->prepared_vertices += 3;
        }
        if (n < 3) continue;
        if (st) {
            st->clipped_polys++;
            st->clipped_vertices += n == 4 ? 4 : 3;
        }
        if (sink->draw_poly(sink->user, cut, n) < 0) return -1;
        if (st) st->emitted_vertices += n == 4 ? 6 : 3;
    }
    if (start < index_count) {
        if (sink->draw_indexed(sink->user, full_out, indices, start,
                               index_count - start) < 0)
            return -1;
        if (st) {
            st->inside_runs++;
            st->emitted_vertices += index_count - start;
        }
    }
    return 0;
}

#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
#include "stage_fast.h"
#if STAGE_FAST_GEOM
#include "light_geom.h"
#endif

/* Exact fast preparation for crossing triangles: when the direction-
 * independent geometry tier has an entry for the submesh, crossing vertices
 * are finalized from it on demand (fresh dot recomputed only for the
 * requested vertices when the cached tag is stale) instead of re-running
 * the full per-vertex lighting math for every crossing triangle.  When no
 * geometry entry exists the unchanged near_jobs_prep_one() full preparation
 * is used, so every emitted byte stays identical. */
#ifndef NEAR_JOBS_FAST_BATCH
#define NEAR_JOBS_FAST_BATCH 96
#endif

typedef struct {
#if STAGE_FAST_GEOM
    const surface_geom_vertex *geom;
#else
    const void *geom;
#endif
    int dot_fresh;
} near_jobs_prep_accel;

static inline int near_jobs_accel_usable(const surface_prep_in *in,
                                         const near_jobs_prep_accel *accel,
                                         int start, int count)
{
#if STAGE_FAST_GEOM
    return accel && accel->geom && in && start >= 0 && count > 0 &&
           start <= in->count - count;
#else
    (void)in; (void)accel; (void)start; (void)count;
    return 0;
#endif
}

/* Prepare `n` consecutive vertices starting at `base` into dst[0..n-1] with
 * exactly the bytes surface_prep() writes for those vertex indices. */
static inline void near_jobs_prep_range(const surface_prep_in *in,
                                        const near_jobs_prep_accel *accel,
                                        int base, int n, surface_vertex *dst)
{
    int done = 0;
    while (done < n) {
        int chunk = n - done;
        if (chunk > NEAR_JOBS_FAST_BATCH) chunk = NEAR_JOBS_FAST_BATCH;
        const int start = base + done;
        if (near_jobs_accel_usable(in, accel, start, chunk)) {
#if STAGE_FAST_GEOM
            surface_reuse_vertex reuse[NEAR_JOBS_FAST_BATCH];
            surface_prep_in sub = *in;
            sub.vertices = in->vertices + start;
            sub.uv = (const uint8_t *)in->uv +
                     (size_t)start * (size_t)in->uv_stride;
            sub.count = chunk;
            surface_geom_final_build_fresh(&sub, accel->geom + start, reuse,
                                           accel->dot_fresh);
            (void)surface_prep_reused(&sub, reuse, dst + done);
            done += chunk;
            continue;
#endif
        }
        for (int j = 0; j < chunk; j++)
            near_jobs_prep_one(in, start + j, dst + done + j);
        done += chunk;
    }
}

static inline int near_jobs_clip_prepared(const surface_vertex v[3],
                                          surface_vertex cut[4])
{
    static const uint16_t lidx[3] = {0, 1, 2};
    return surface_clip(v, lidx, cut);
}

static inline int near_jobs_clip_triangle_sf(const surface_prep_in *in,
                                             const near_jobs_prep_accel *accel,
                                             uint16_t ia, uint16_t ib,
                                             uint16_t ic,
                                             surface_vertex cut[4])
{
    surface_vertex local[3];
    if ((int)ib == (int)ia + 1 && (int)ic == (int)ia + 2) {
        near_jobs_prep_range(in, accel, (int)ia, 3, local);
    } else {
        const int idx[3] = {(int)ia, (int)ib, (int)ic};
        for (int k = 0; k < 3; k++)
            near_jobs_prep_range(in, accel, idx[k], 1, &local[k]);
    }
    return near_jobs_clip_prepared(local, cut);
}

/* Same order, stats, sink calls and emitted bytes as
 * near_jobs_split_optimized(); consecutive crossing triangles in an
 * ascending linear index run are prepared together through the geometry
 * tier (or the unchanged full prep when no geometry entry is available). */
static inline int near_jobs_split_optimized_sf(const near_jobs_plan *plan,
                                               const surface_vertex *full_out,
                                               const uint16_t *indices,
                                               int index_count,
                                               const surface_prep_in *in,
                                               const near_jobs_prep_accel *accel,
                                               const near_jobs_sink *sink,
                                               near_jobs_cross_stats *st)
{
    if (st) memset(st, 0, sizeof *st);
    if (!plan || !plan->valid || !full_out || !indices || !in || !in->uv ||
        !in->world || !sink || !sink->draw_indexed || !sink->draw_poly)
        return -1;
    int start = 0;
    int i = 0;
    while (i + 2 < index_count) {
        uint16_t ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia >= plan->count || ib >= plan->count || ic >= plan->count)
            return -1;
        int state = near_jobs_tri_state(plan->mask, ia, ib, ic);
        if (state == NEAR_JOBS_TRI_INSIDE) {
            if (st) st->inside_tris++;
            i += 3;
            continue;
        }
        if (state == NEAR_JOBS_TRI_OUTSIDE) {
            if (st) st->outside_tris++;
        }
        if (i > start) {
            if (sink->draw_indexed(sink->user, full_out, indices, start,
                                   i - start) < 0)
                return -1;
            if (st) {
                st->inside_runs++;
                st->emitted_vertices += i - start;
            }
        }
        if (state == NEAR_JOBS_TRI_OUTSIDE) {
            start = i + 3;
            i += 3;
            continue;
        }
        if ((int)ib == (int)ia + 1 && (int)ic == (int)ia + 2) {
            int run_tris = 1;
            int next_i = i + 3;
            uint16_t expect = (uint16_t)(ic + 1);
            while (next_i + 2 < index_count) {
                uint16_t ja = indices[next_i];
                uint16_t jb = indices[next_i + 1];
                uint16_t jc = indices[next_i + 2];
                if (ja != expect || (int)jb != (int)expect + 1 ||
                    (int)jc != (int)expect + 2)
                    break;
                if (ja >= plan->count || jb >= plan->count ||
                    jc >= plan->count)
                    break;
                if (near_jobs_tri_state(plan->mask, ja, jb, jc) !=
                    NEAR_JOBS_TRI_CROSS)
                    break;
                expect = (uint16_t)(jc + 1);
                run_tris++;
                next_i += 3;
            }
            int t0 = 0;
            while (t0 < run_tris) {
                int batch = run_tris - t0;
                if (batch > NEAR_JOBS_FAST_BATCH / 3)
                    batch = NEAR_JOBS_FAST_BATCH / 3;
                surface_vertex verts[NEAR_JOBS_FAST_BATCH];
                const int base = (int)ia + t0 * 3;
                near_jobs_prep_range(in, accel, base, batch * 3, verts);
                if (st) st->crossing_tris += batch;
                for (int t = 0; t < batch; t++) {
                    surface_vertex cut[4];
                    int n = near_jobs_clip_prepared(verts + t * 3, cut);
                    if (st) st->prepared_vertices += 3;
                    if (n < 3) continue;
                    if (st) {
                        st->clipped_polys++;
                        st->clipped_vertices += n == 4 ? 4 : 3;
                    }
                    if (sink->draw_poly(sink->user, cut, n) < 0) return -1;
                    if (st) st->emitted_vertices += n == 4 ? 6 : 3;
                }
                t0 += batch;
            }
            start = next_i;
            i = next_i;
            continue;
        }
        surface_vertex cut[4];
        int n = near_jobs_clip_triangle_sf(in, accel, ia, ib, ic, cut);
        start = i + 3;
        i += 3;
        if (st) {
            st->crossing_tris++;
            st->prepared_vertices += 3;
        }
        if (n < 3) continue;
        if (st) {
            st->clipped_polys++;
            st->clipped_vertices += n == 4 ? 4 : 3;
        }
        if (sink->draw_poly(sink->user, cut, n) < 0) return -1;
        if (st) st->emitted_vertices += n == 4 ? 6 : 3;
    }
    if (start < index_count) {
        if (sink->draw_indexed(sink->user, full_out, indices, start,
                               index_count - start) < 0)
            return -1;
        if (st) {
            st->inside_runs++;
            st->emitted_vertices += index_count - start;
        }
    }
    return 0;
}
#endif /* VITA_STAGE_FAST */
