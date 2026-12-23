#pragma once
/* VITA_DUNGEON_GROUP_CULL: conservative whole-group early reject for dungeon
 * room geometry, plus the same proof for individual submeshes in passes that
 * had no screen/near test.
 *
 * Pure C (no GXM, no allocation), host-testable.
 *
 * Geometry in a dungeon frame is drawn through draw_mesh()/draw_surface()
 * with a row-vector world*view*projection matrix (wvp).  The reference pass-0
 * path already rejects a submesh only when every vertex is beyond one screen
 * plane or wholly behind the near plane (outside_screen / surface_submit).
 * Passes 1..3, static dungeon objects and the per-cell loop itself had no
 * equivalent early reject, so every cell within the radial stage distance
 * reached per-submesh CPU preparation and (for off-screen passes) GXM
 * submission of geometry the GPU then clipped.
 *
 * This helper computes a mesh's local axis-aligned bounds once (keyed by
 * mesh, vertex pointer, generation, submesh/offset/count) and proves the
 * same conservative conditions over that box for the whole mesh or submesh.
 * The proof uses a safety margin (1/8192 relative + 1e-4 absolute) matching
 * fast_opaque.h.  If any vertex coordinate/matrix entry is non-finite, or the
 * shape is invalid, or the fixed table is full, the helper returns VISIBLE,
 * so callers keep the exact stock path.  Anything not strictly proved is
 * never rejected: touching/near-boundary boxes keep drawing.
 *
 * Fixed storage: one cache is FAST_OPAQUE_BOUNDS-style open addressing; no
 * heap, no per-frame allocation or I/O. */

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "mesh.h"

#ifndef DUNGEON_CULL_ENTRIES
#define DUNGEON_CULL_ENTRIES 1024
#endif
#ifndef DUNGEON_CULL_BUCKETS
#define DUNGEON_CULL_BUCKETS 2048
#endif

#if (DUNGEON_CULL_BUCKETS & (DUNGEON_CULL_BUCKETS - 1)) != 0
#error "DUNGEON_CULL_BUCKETS must be a power of two"
#endif
_Static_assert(DUNGEON_CULL_BUCKETS > DUNGEON_CULL_ENTRIES,
               "open-addressed bounds table needs an empty slot");

typedef struct { float min[3], max[3]; } dungeon_cull_aabb;

typedef struct {
    const mesh_t *mesh;
    const mesh_vertex *vertices;
    uint32_t generation;
    int32_t part, offset, count;   /* part = -1 for the whole mesh */
    dungeon_cull_aabb box;
} dungeon_cull_bounds_entry;

typedef struct {
    dungeon_cull_bounds_entry entry[DUNGEON_CULL_ENTRIES];
    int32_t table[DUNGEON_CULL_BUCKETS];  /* entry index + 1, 0 = empty */
    int entries;
    uint32_t generation;
    int active;
} dungeon_cull_bounds_cache;

/* Counters are plain integers for host tests / optional diagnostics. */
typedef struct {
    uint32_t groups;
    uint32_t reject_screen;
    uint32_t reject_near;
    uint32_t bounds_hit;
    uint32_t bounds_build;
    uint32_t bounds_full;
    uint32_t bounds_invalid;
    uint64_t vertices_skipped_screen;
    uint64_t vertices_skipped_near;
} dungeon_cull_work;

enum {
    DUNGEON_CULL_VISIBLE = 0,
    DUNGEON_CULL_REJECT_SCREEN = 1,
    DUNGEON_CULL_REJECT_NEAR = 2
};

/* 1/8192 relative plus a small absolute term (same margin class as
 * fast_opaque.h): roughly 100x float epsilon for the clipped forms. */
#define DUNGEON_CULL_MARGIN_REL (1.f / 8192.f)
#define DUNGEON_CULL_MARGIN_ABS 0.0001f

static inline void dungeon_cull_clear(dungeon_cull_bounds_cache *c)
{
    c->entries = 0;
    memset(c->table, 0, sizeof c->table);
}

static inline void dungeon_cull_frame(dungeon_cull_bounds_cache *c, uint32_t generation)
{
    if (c->active && c->generation != generation)
        dungeon_cull_clear(c);
    c->generation = generation;
    c->active = 1;
}

static inline uint32_t dungeon_cull_hash(const mesh_t *m, const mesh_vertex *v,
                                         uint32_t generation, int32_t part,
                                         int32_t offset, int32_t count)
{
    uint64_t h = UINT64_C(1469598103934665603);
#define DGC_MIX(x) do { uint64_t _w = (uint64_t)(x); \
    h = (h ^ _w) * UINT64_C(1099511628211); } while (0)
    DGC_MIX((uintptr_t)m);
    DGC_MIX((uintptr_t)v);
    DGC_MIX(generation);
    DGC_MIX((uint32_t)part);
    DGC_MIX((uint32_t)offset);
    DGC_MIX((uint32_t)count);
#undef DGC_MIX
    h ^= h >> 32;
    return (uint32_t)h;
}

/* Return the cached local AABB for mesh/range.  Returns NULL (keep exact
 * stock path) on invalid shape, non-finite vertices, or a full table. */
static inline const dungeon_cull_aabb *dungeon_cull_bounds_get(
    dungeon_cull_bounds_cache *c, const mesh_t *m, int32_t part,
    int32_t offset, int32_t count, uint32_t generation, dungeon_cull_work *w)
{
    if (!c || !m || !m->vertices || part < -1) {
        if (w) w->bounds_invalid++;
        return NULL;
    }
    if (m->vertex_count < 0 || offset < 0 || count <= 0 ||
        offset > INT_MAX - count || offset + count > m->vertex_count) {
        if (w) w->bounds_invalid++;
        return NULL;
    }
    if (!c->active || c->generation != generation) {
        dungeon_cull_clear(c);
        c->generation = generation;
        c->active = 1;
    }
    const mesh_vertex *verts = m->vertices;
    uint32_t mask = DUNGEON_CULL_BUCKETS - 1u;
    uint32_t b = dungeon_cull_hash(m, verts, generation, part, offset, count) & mask;
    for (uint32_t probes = 0; probes < DUNGEON_CULL_BUCKETS; probes++) {
        int32_t slot = c->table[b];
        if (!slot) {
            if (c->entries >= DUNGEON_CULL_ENTRIES) {
                if (w) w->bounds_full++;
                return NULL;
            }
            float mnx = verts[offset].x, mxx = mnx;
            float mny = verts[offset].y, mxy = mny;
            float mnz = verts[offset].z, mxz = mnz;
            if (!isfinite(mnx) || !isfinite(mny) || !isfinite(mnz)) {
                if (w) w->bounds_invalid++;
                return NULL;
            }
            for (int i = 1; i < count; i++) {
                const mesh_vertex *v = &verts[offset + i];
                if (!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z)) {
                    if (w) w->bounds_invalid++;
                    return NULL;
                }
                if (v->x < mnx) mnx = v->x;
                if (v->x > mxx) mxx = v->x;
                if (v->y < mny) mny = v->y;
                if (v->y > mxy) mxy = v->y;
                if (v->z < mnz) mnz = v->z;
                if (v->z > mxz) mxz = v->z;
            }
            int e = c->entries++;
            dungeon_cull_bounds_entry *en = &c->entry[e];
            en->mesh = m;
            en->vertices = verts;
            en->generation = generation;
            en->part = part;
            en->offset = offset;
            en->count = count;
            en->box = (dungeon_cull_aabb){{mnx, mny, mnz}, {mxx, mxy, mxz}};
            c->table[b] = e + 1;
            if (w) w->bounds_build++;
            return &en->box;
        }
        dungeon_cull_bounds_entry *en = &c->entry[slot - 1];
        if (en->mesh == m && en->vertices == verts &&
            en->generation == generation && en->part == part &&
            en->offset == offset && en->count == count) {
            /* A corrupted/unknown cached box still fails open. */
            for (int k = 0; k < 3; k++)
                if (!isfinite(en->box.min[k]) || !isfinite(en->box.max[k]) ||
                    en->box.min[k] > en->box.max[k]) {
                    if (w) w->bounds_invalid++;
                    return NULL;
                }
            if (w) w->bounds_hit++;
            return &en->box;
        }
        b = (b + 1) & mask;
    }
    if (w) w->bounds_full++;
    return NULL;
}

static inline float dungeon_cull_maxabs(float a, float b)
{
    float aa = fabsf(a), bb = fabsf(b);
    return aa > bb ? aa : bb;
}

static inline float dungeon_cull_form_mag(const dungeon_cull_aabb *b,
    float A, float B, float C, float D)
{
    return fabsf(A) * dungeon_cull_maxabs(b->min[0], b->max[0]) +
           fabsf(B) * dungeon_cull_maxabs(b->min[1], b->max[1]) +
           fabsf(C) * dungeon_cull_maxabs(b->min[2], b->max[2]) +
           fabsf(D);
}

static inline void dungeon_cull_form_range(const dungeon_cull_aabb *b,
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
    *margin = mag * DUNGEON_CULL_MARGIN_REL + DUNGEON_CULL_MARGIN_ABS;
}

/* Build a conservative AABB for world/local point geometry supplied by a
 * caller with an arbitrary byte stride (posed model vertices, character
 * sprite billboards, effect strips).  Every point begins with three floats
 * x,y,z.  Returns 0 (fail open) on invalid shape, pointer overflow or any
 * non-finite coordinate so the caller falls back to the stock path. */
static inline int dungeon_cull_points_aabb(dungeon_cull_aabb *out,
    const void *base, int count, size_t stride)
{
    if (!out || !base || count <= 0 || stride < 3u * sizeof(float)) return 0;
    uint64_t n = (uint64_t)(unsigned)count;
    uint64_t st = (uint64_t)stride;
    if (n > 1 && st > UINT64_MAX / (n - 1)) return 0;
    uint64_t span = (n - 1) * st;
    if (span > (uint64_t)(UINTPTR_MAX - (uintptr_t)base)) return 0;
    const uint8_t *p = (const uint8_t *)base;
    float v[3];
    memcpy(v, p, sizeof v);
    if (!isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2])) return 0;
    float mnx = v[0], mxx = v[0];
    float mny = v[1], mxy = v[1];
    float mnz = v[2], mxz = v[2];
    for (int i = 1; i < count; i++) {
        memcpy(v, p + (size_t)i * stride, sizeof v);
        if (!isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2])) return 0;
        if (v[0] < mnx) mnx = v[0];
        if (v[0] > mxx) mxx = v[0];
        if (v[1] < mny) mny = v[1];
        if (v[1] > mxy) mxy = v[1];
        if (v[2] < mnz) mnz = v[2];
        if (v[2] > mxz) mxz = v[2];
    }
    out->min[0] = mnx; out->max[0] = mxx;
    out->min[1] = mny; out->max[1] = mxy;
    out->min[2] = mnz; out->max[2] = mxz;
    return 1;
}

/* outside_screen plane: sign*px - 1.01*w - .001 > 0. */
static inline void dungeon_cull_edge_range(const dungeon_cull_aabb *b, float sign,
    float ax, float bx, float cx, float dx,
    float aw, float bw, float cw, float dw,
    float *lo, float *hi, float *margin)
{
    float A = sign * ax - 1.01f * aw;
    float B = sign * bx - 1.01f * bw;
    float C = sign * cx - 1.01f * cw;
    float D = sign * dx - 1.01f * dw - 0.001f;
    float mag = (fabsf(ax) + 1.01f * fabsf(aw)) * dungeon_cull_maxabs(b->min[0], b->max[0]) +
                (fabsf(bx) + 1.01f * fabsf(bw)) * dungeon_cull_maxabs(b->min[1], b->max[1]) +
                (fabsf(cx) + 1.01f * fabsf(cw)) * dungeon_cull_maxabs(b->min[2], b->max[2]) +
                fabsf(dx) + 1.01f * fabsf(dw) + 0.001f;
    dungeon_cull_form_range(b, A, B, C, D, mag, lo, hi, margin);
}

static inline int dungeon_cull_finite_box(const dungeon_cull_aabb *b)
{
    for (int k = 0; k < 3; k++)
        if (!isfinite(b->min[k]) || !isfinite(b->max[k]) ||
            b->min[k] > b->max[k])
            return 0;
    return 1;
}

/* Prove that the whole AABB is beyond one screen plane (all w > margin), or
 * wholly behind the near plane (all z+w < -margin).  Otherwise VISIBLE. */
static inline int dungeon_cull_classify(const dungeon_cull_aabb *b,
                                        const float *wvp, int vertex_count,
                                        dungeon_cull_work *w)
{
    if (w) w->groups++;
    if (!b || !wvp || vertex_count <= 0) return DUNGEON_CULL_VISIBLE;
    for (int i = 0; i < 16; i++)
        if (!isfinite(wvp[i])) return DUNGEON_CULL_VISIBLE;
    if (!dungeon_cull_finite_box(b)) return DUNGEON_CULL_VISIBLE;

    const float *wp = wvp;
    float wlo, whi, wm;
    dungeon_cull_form_range(b, wp[3], wp[7], wp[11], wp[15],
        dungeon_cull_form_mag(b, wp[3], wp[7], wp[11], wp[15]),
        &wlo, &whi, &wm);
    if (!isfinite(wlo) || !isfinite(whi) || !isfinite(wm))
        return DUNGEON_CULL_VISIBLE;
    int reject_screen = 0;
    if (wlo > wm) {
        float lo, hi, m;
        float ax = wp[0], bx = wp[4], cx = wp[8], dx = wp[12];
        float aw = wp[3], bw = wp[7], cw = wp[11], dw = wp[15];
        dungeon_cull_edge_range(b, 1.f, ax, bx, cx, dx, aw, bw, cw, dw, &lo, &hi, &m);
        if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        if (!reject_screen) {
            dungeon_cull_edge_range(b, -1.f, ax, bx, cx, dx, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
        float ay = wp[1], by = wp[5], cy = wp[9], dy = wp[13];
        if (!reject_screen) {
            dungeon_cull_edge_range(b, 1.f, ay, by, cy, dy, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
        if (!reject_screen) {
            dungeon_cull_edge_range(b, -1.f, ay, by, cy, dy, aw, bw, cw, dw, &lo, &hi, &m);
            if (isfinite(lo) && isfinite(m) && lo > m) reject_screen = 1;
        }
    }
    if (reject_screen) {
        if (w) {
            w->reject_screen++;
            w->vertices_skipped_screen += (uint64_t)vertex_count;
        }
        return DUNGEON_CULL_REJECT_SCREEN;
    }

    float nlo, nhi, nm;
    float nmag = (fabsf(wp[2]) + fabsf(wp[3])) * dungeon_cull_maxabs(b->min[0], b->max[0]) +
                 (fabsf(wp[6]) + fabsf(wp[7])) * dungeon_cull_maxabs(b->min[1], b->max[1]) +
                 (fabsf(wp[10]) + fabsf(wp[11])) * dungeon_cull_maxabs(b->min[2], b->max[2]) +
                 fabsf(wp[14]) + fabsf(wp[15]);
    dungeon_cull_form_range(b, wp[2] + wp[3], wp[6] + wp[7],
        wp[10] + wp[11], wp[14] + wp[15], nmag, &nlo, &nhi, &nm);
    if (isfinite(nhi) && isfinite(nm) && nhi < -nm) {
        if (w) {
            w->reject_near++;
            w->vertices_skipped_near += (uint64_t)vertex_count;
        }
        return DUNGEON_CULL_REJECT_NEAR;
    }
    return DUNGEON_CULL_VISIBLE;
}

static inline int dungeon_cull_classify_points(const void *base, int count,
    size_t stride, const float *wvp, dungeon_cull_work *w)
{
    dungeon_cull_aabb box;
    if (!dungeon_cull_points_aabb(&box, base, count, stride))
        return DUNGEON_CULL_VISIBLE;
    return dungeon_cull_classify(&box, wvp, count, w);
}
