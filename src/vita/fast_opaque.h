#pragma once
/* VITA_FAST_OPAQUE: persistent bounds + visibility/near-plane classification
 * for static Hall opaque pass 0.
 *
 * This is a host-testable pure-C helper (no GXM). It is used by room.c only
 * when VITA_FAST_OPAQUE is enabled. The feature preserves the reference decisions:
 *
 *   - The reference draw_surface() first calls outside_screen() on every
 *     vertex of a submesh (a per-vertex clip-space scan), then
 *     surface_prep_reused() transforms every vertex and counts vertices on or
 *     in front of the near plane, then surface_split() near-clips any crossing
 *     triangles.
 *   - Here a submesh's local AABB is built once and cached across instances
 *     and frames keyed by (mesh, vertices, generation, submesh, offset, count).
 *     Each frame a constant-size linear-form min/max over the AABB proves (or
 *     fails to prove) that the whole submesh is beyond one screen plane, wholly
 *     behind the near plane, or wholly on/in front of the near plane.
 *   - A proof uses a conservative floating-point safety margin. Anything not
 *     safely proved falls back to the exact per-vertex CPU path, so clipping,
 *     winding, lighting, fog and near-wall/camera behaviour are unchanged.
 *   - Submeshes proved wholly in front of the near plane are drawn through
 *     the existing surface_wvp_v GPU transform (surface_gpu.h) without the
 *     per-vertex CPU transform/fog/colour preparation. Submeshes crossing or
 *     near the plane keep the exact CPU surface_prep_reused + surface_split
 *     path. Provably offscreen/behind-near submeshes are skipped cheaply.
 *
 * Lifetime: entries are pure functions of the mesh vertex data and are
 * invalidated by g_mesh_generation (mesh free/address reuse), by a changed
 * vertex pointer, or by a changed submesh shape (index/offset/count). The
 * fixed-size table never allocates; a full table returns a miss and the
 * caller uses the exact CPU path. No light, camera or per-frame state is
 * cached in an entry. */

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "mesh.h"

#ifndef FAST_OPAQUE_BOUNDS_ENTRIES
#define FAST_OPAQUE_BOUNDS_ENTRIES 512
#endif
#ifndef FAST_OPAQUE_BOUNDS_BUCKETS
#define FAST_OPAQUE_BOUNDS_BUCKETS 1024
#endif

#if (FAST_OPAQUE_BOUNDS_BUCKETS & (FAST_OPAQUE_BOUNDS_BUCKETS - 1)) != 0
#error "FAST_OPAQUE_BOUNDS_BUCKETS must be a power of two"
#endif
_Static_assert(FAST_OPAQUE_BOUNDS_BUCKETS > FAST_OPAQUE_BOUNDS_ENTRIES,
               "open-addressed bounds table needs an empty slot");

typedef struct { float min[3], max[3]; } fast_opaque_aabb;

typedef struct {
    const mesh_t *mesh;
    const mesh_vertex *vertices;
    uint32_t generation;
    int32_t submesh, offset, count;
    fast_opaque_aabb box;
} fast_opaque_bounds_entry;

typedef struct {
    fast_opaque_bounds_entry entry[FAST_OPAQUE_BOUNDS_ENTRIES];
    int32_t table[FAST_OPAQUE_BOUNDS_BUCKETS]; /* entry index + 1, 0 = empty */
    int entries;
    uint32_t generation;
    int active;
} fast_opaque_bounds_cache;

/* Work counters used by host tests and optional diagnostics. Production
 * updates are plain integer increments, no timers or logging. */
typedef struct {
    uint32_t classified;
    uint32_t gpu;
    uint32_t cpu;
    uint32_t reject_screen;
    uint32_t reject_near;
    uint32_t bounds_hit;
    uint32_t bounds_build;
    uint32_t bounds_full;
    uint64_t vertices_gpu;
    uint64_t vertices_skipped_screen;
    uint64_t vertices_skipped_near;
    uint64_t vertices_cpu;
} fast_opaque_work;

enum {
    FAST_OPAQUE_CPU = 0,
    FAST_OPAQUE_GPU = 1,
    FAST_OPAQUE_REJECT_SCREEN = 2,
    FAST_OPAQUE_REJECT_NEAR = 3
};

static inline void fast_opaque_clear(fast_opaque_bounds_cache *c)
{
    c->entries = 0;
    memset(c->table, 0, sizeof c->table);
}

static inline void fast_opaque_frame(fast_opaque_bounds_cache *c, uint32_t generation)
{
    if (c->active && c->generation != generation) fast_opaque_clear(c);
    c->generation = generation;
    c->active = 1;
}

static inline uint32_t fast_opaque_hash(const mesh_t *m, const mesh_vertex *v,
                                        uint32_t generation, int sub,
                                        int offset, int count)
{
    uint64_t h = UINT64_C(1469598103934665603);
#define FO_MIX(x) do { uint64_t _w = (uint64_t)(x); \
    h = (h ^ _w) * UINT64_C(1099511628211); } while (0)
    FO_MIX((uintptr_t)m);
    FO_MIX((uintptr_t)v);
    FO_MIX(generation);
    FO_MIX((uint32_t)sub);
    FO_MIX((uint32_t)offset);
    FO_MIX((uint32_t)count);
#undef FO_MIX
    h ^= h >> 32;
    return (uint32_t)h;
}

/* Return the cached local AABB, building it on the first sighting. Returns
 * NULL when the shape is invalid or the fixed table is full; the caller then
 * stops using the fast classification for this draw. */
static inline const fast_opaque_aabb *fast_opaque_bounds_get(
    fast_opaque_bounds_cache *c, const mesh_t *m, const mesh_submesh *sub,
    int sub_index, uint32_t generation, fast_opaque_work *w)
{
    if (!c || !m || !sub || !m->vertices || sub_index < 0) return NULL;
    int off = sub->vertex_offset, count = sub->vertex_count;
    if (count <= 0 || off < 0 || m->vertex_count < 0) return NULL;
    if (off > INT_MAX - count || off + count > m->vertex_count) return NULL;
    if (!c->active || c->generation != generation) {
        fast_opaque_clear(c);
        c->generation = generation;
        c->active = 1;
    }
    const mesh_vertex *verts = m->vertices;
    uint32_t mask = FAST_OPAQUE_BOUNDS_BUCKETS - 1;
    uint32_t b = fast_opaque_hash(m, verts, generation, sub_index, off, count) & mask;
    for (uint32_t probes = 0; probes < FAST_OPAQUE_BOUNDS_BUCKETS; probes++) {
        int32_t slot = c->table[b];
        if (!slot) {
            if (c->entries >= FAST_OPAQUE_BOUNDS_ENTRIES) {
                if (w) w->bounds_full++;
                return NULL;
            }
            float mnx = verts[off].x, mxx = mnx;
            float mny = verts[off].y, mxy = mny;
            float mnz = verts[off].z, mxz = mnz;
            /* NaN/inf vertices: comparisons would silently skip them and
             * could prove the remaining box. Such geometry is not representable
             * by a finite AABB, so return a miss and keep the exact CPU path. */
            if (!isfinite(mnx) || !isfinite(mny) || !isfinite(mnz)) return NULL;
            for (int i = 1; i < count; i++) {
                const mesh_vertex *v = &verts[off + i];
                if (!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z)) return NULL;
                if (v->x < mnx) mnx = v->x;
                if (v->x > mxx) mxx = v->x;
                if (v->y < mny) mny = v->y;
                if (v->y > mxy) mxy = v->y;
                if (v->z < mnz) mnz = v->z;
                if (v->z > mxz) mxz = v->z;
            }
            int e = c->entries++;
            fast_opaque_bounds_entry *en = &c->entry[e];
            en->mesh = m;
            en->vertices = verts;
            en->generation = generation;
            en->submesh = sub_index;
            en->offset = off;
            en->count = count;
            en->box = (fast_opaque_aabb){{mnx, mny, mnz}, {mxx, mxy, mxz}};
            c->table[b] = e + 1;
            if (w) w->bounds_build++;
            return &en->box;
        }
        fast_opaque_bounds_entry *en = &c->entry[slot - 1];
        if (en->mesh == m && en->vertices == verts && en->generation == generation &&
            en->submesh == sub_index && en->offset == off && en->count == count) {
            if (w) w->bounds_hit++;
            return &en->box;
        }
        b = (b + 1) & mask;
    }
    if (w) w->bounds_full++;
    return NULL;
}

/* 1/8192 relative plus a small absolute term. The reference per-vertex
 * evaluations take a handful of float ops, so this is ~100x float epsilon. */
#define FAST_OPAQUE_MARGIN_REL (1.f / 8192.f)
#define FAST_OPAQUE_MARGIN_ABS 0.0001f

static inline float fast_opaque_maxabs(float a, float b)
{
    float aa = fabsf(a), bb = fabsf(b);
    return aa > bb ? aa : bb;
}

/* Magnitude of a linear form A*x+B*y+C*z+D over the AABB, summed from the
 * absolute values of the terms (so cancellation cannot shrink the bound). */
static inline float fast_opaque_form_mag(const fast_opaque_aabb *b,
    float A, float B, float C, float D)
{
    return fabsf(A) * fast_opaque_maxabs(b->min[0], b->max[0]) +
           fabsf(B) * fast_opaque_maxabs(b->min[1], b->max[1]) +
           fabsf(C) * fast_opaque_maxabs(b->min[2], b->max[2]) +
           fabsf(D);
}

/* Min/max of A*x+B*y+C*z+D over the AABB plus a conservative float error
 * margin. The caller passes mag = an upper bound on the sum of absolute
 * values of the ORIGINAL reference terms; that keeps the margin valid when
 * combining columns cancels in float (e.g. px - 1.01*w or z + w). */
static inline void fast_opaque_form_range(const fast_opaque_aabb *b,
    float A, float B, float C, float D, float mag,
    float *lo, float *hi, float *margin)
{
    float xmn = b->min[0], xmx = b->max[0];
    float ymn = b->min[1], ymx = b->max[1];
    float zmn = b->min[2], zmx = b->max[2];
    float xlo = A >= 0 ? xmn : xmx, xhi = A >= 0 ? xmx : xmn;
    float ylo = B >= 0 ? ymn : ymx, yhi = B >= 0 ? ymx : ymn;
    float zlo = C >= 0 ? zmn : zmx, zhi = C >= 0 ? zmx : zmn;
    *lo = A * xlo + B * ylo + C * zlo + D;
    *hi = A * xhi + B * yhi + C * zhi + D;
    *margin = mag * FAST_OPAQUE_MARGIN_REL + FAST_OPAQUE_MARGIN_ABS;
}

/* outside_screen plane: sign*(px) - 1.01*w - .001 > 0 (sign +1 right,
 * -1 left/up/down), using the original px/w columns for the margin. */
static inline void fast_opaque_edge_range(const fast_opaque_aabb *b, float sign,
    float ax, float bx, float cx, float dx,
    float aw, float bw, float cw, float dw,
    float *lo, float *hi, float *margin)
{
    float A = sign * ax - 1.01f * aw;
    float B = sign * bx - 1.01f * bw;
    float C = sign * cx - 1.01f * cw;
    float D = sign * dx - 1.01f * dw - 0.001f;
    float mag = (fabsf(ax) + 1.01f * fabsf(aw)) * fast_opaque_maxabs(b->min[0], b->max[0]) +
                (fabsf(bx) + 1.01f * fabsf(bw)) * fast_opaque_maxabs(b->min[1], b->max[1]) +
                (fabsf(cx) + 1.01f * fabsf(cw)) * fast_opaque_maxabs(b->min[2], b->max[2]) +
                fabsf(dx) + 1.01f * fabsf(dw) + 0.001f;
    fast_opaque_form_range(b, A, B, C, D, mag, lo, hi, margin);
}

static inline int fast_opaque_finite_box(const fast_opaque_aabb *b)
{
    for (int k = 0; k < 3; k++)
        if (!isfinite(b->min[k]) || !isfinite(b->max[k]) ||
            b->min[k] > b->max[k])
            return 0;
    return 1;
}

static inline int fast_opaque_fail_open(int vertex_count, fast_opaque_work *w)
{
    if (w) {
        w->cpu++;
        w->vertices_cpu += (uint64_t)(vertex_count > 0 ? vertex_count : 0);
    }
    return FAST_OPAQUE_CPU;
}

/* Classify a submesh from its local AABB and the draw's WVP. The returned
 * decision is conservative: FAST_OPAQUE_GPU/REJECT_* are only returned when
 * the corresponding condition is safely proved for every vertex. Otherwise
 * FAST_OPAQUE_CPU means "run the exact reference path". Any invalid or
 * non-finite input (box, matrix, intermediate) returns CPU: unknown data must
 * never be rejected or handed to the GPU transform. */
static inline int fast_opaque_classify(const fast_opaque_aabb *b, const float *wvp,
                                       int vertex_count, fast_opaque_work *w)
{
    if (w) w->classified++;
    if (!b || !wvp || vertex_count <= 0) {
        if (w) w->vertices_cpu += (uint64_t)(vertex_count > 0 ? vertex_count : 0);
        return FAST_OPAQUE_CPU;
    }
    for (int i = 0; i < 16; i++)
        if (!isfinite(wvp[i])) return fast_opaque_fail_open(vertex_count, w);
    if (!fast_opaque_finite_box(b)) return fast_opaque_fail_open(vertex_count, w);
    /* Precompute the clip-space rows in the same row-vector convention as
     * surface_prep: p[k] = x*wvp[k] + y*wvp[4+k] + z*wvp[8+k] + wvp[12+k]. */
    const float *wp = wvp;
    float wlo, whi, wm;
    fast_opaque_form_range(b, wp[3], wp[7], wp[11], wp[15],
        fast_opaque_form_mag(b, wp[3], wp[7], wp[11], wp[15]), &wlo, &whi, &wm);
    if (!isfinite(wlo) || !isfinite(whi) || !isfinite(wm))
        return fast_opaque_fail_open(vertex_count, w);
    int reject_screen = 0;
    if (wlo > wm) {
        /* outside_screen checks edge = w*1.01f + .001f and requires w > 0
         * for every vertex. Each plane function is linear in local x,y,z. */
        float lo, hi, m;
        float ax = wp[0], bx = wp[4], cx = wp[8], dx = wp[12];
        float aw = wp[3], bw = wp[7], cw = wp[11], dw = wp[15];
        fast_opaque_edge_range(b, 1.f, ax, bx, cx, dx, aw, bw, cw, dw, &lo, &hi, &m);
        if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        if (!reject_screen) {
            fast_opaque_edge_range(b, -1.f, ax, bx, cx, dx, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
        float ay = wp[1], by = wp[5], cy = wp[9], dy = wp[13];
        if (!reject_screen) {
            fast_opaque_edge_range(b, 1.f, ay, by, cy, dy, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
        if (!reject_screen) {
            fast_opaque_edge_range(b, -1.f, ay, by, cy, dy, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
    }
    if (reject_screen) {
        if (w) {
            w->reject_screen++;
            w->vertices_skipped_screen += (uint64_t)vertex_count;
        }
        return FAST_OPAQUE_REJECT_SCREEN;
    }
    float nlo, nhi, nm;
    float nmag = (fabsf(wp[2]) + fabsf(wp[3])) * fast_opaque_maxabs(b->min[0], b->max[0]) +
                 (fabsf(wp[6]) + fabsf(wp[7])) * fast_opaque_maxabs(b->min[1], b->max[1]) +
                 (fabsf(wp[10]) + fabsf(wp[11])) * fast_opaque_maxabs(b->min[2], b->max[2]) +
                 fabsf(wp[14]) + fabsf(wp[15]);
    fast_opaque_form_range(b, wp[2] + wp[3], wp[6] + wp[7],
        wp[10] + wp[11], wp[14] + wp[15], nmag, &nlo, &nhi, &nm);
    if (!isfinite(nlo) || !isfinite(nhi) || !isfinite(nm))
        return fast_opaque_fail_open(vertex_count, w);
    if (nhi < -nm) {
        if (w) {
            w->reject_near++;
            w->vertices_skipped_near += (uint64_t)vertex_count;
        }
        return FAST_OPAQUE_REJECT_NEAR;
    }
    if (nlo > nm && wlo > wm) {
        if (w) {
            w->gpu++;
            w->vertices_gpu += (uint64_t)vertex_count;
        }
        return FAST_OPAQUE_GPU;
    }
    if (w) {
        w->cpu++;
        w->vertices_cpu += (uint64_t)vertex_count;
    }
    return FAST_OPAQUE_CPU;
}
