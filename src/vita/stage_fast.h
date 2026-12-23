#pragma once
/* VITA_STAGE_FAST: exact CPU-work reductions for the crowded
 * dungeon room stage/object path.  Everything here is pure C.
 *
 * The helpers are caches of pure function results keyed on the exact input
 * bytes that determine the result:
 *   - wvp matrix product: mat4_mul(world, vp) reused while both inputs match;
 *   - object normal matrix: object_normal_matrix(world) reused across
 *     submeshes/slots/passes while world matches;
 *   - fast-opaque submesh classification: fast_opaque_classify(box, wvp,
 *     count) reused across passes/frames while the box, wvp and count match.
 * A cache hit returns bit-identical floats/classification to recomputing the
 * reference expression; a miss builds through the caller's unchanged
 * reference function.  Nothing camera- or light-dependent is stored except
 * under the full input-byte key, so a light/camera/mesh-generation change
 * always misses or is overwritten by the new key bytes.  Each cache is a
 * small 2-way set-associative table (128 sets x 2 ways) so a single colliding
 * draw cannot evict a hotter key. */

#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
#ifndef OPENRECET_VITA_STAGE_FAST_H
#define OPENRECET_VITA_STAGE_FAST_H

#include <stdint.h>
#include <string.h>

#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS && \
    defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM && \
    defined(VITA_FAST_HALL) && VITA_FAST_HALL
#define STAGE_FAST_GEOM 1
#else
#define STAGE_FAST_GEOM 0
#endif

static inline uint32_t stage_fast_mix32(uint32_t h, uint32_t v)
{
    h ^= v;
    h *= 2654435761u;
    return h;
}

static inline uint32_t stage_fast_ptr_hash32(const void *p, uint32_t seed)
{
    uint64_t x = (uint64_t)(uintptr_t)p + (uint64_t)seed;
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    return (uint32_t)x;
}

static inline uint32_t stage_fast_floats_hash32(const float *p, int n,
                                                uint32_t seed)
{
    uint32_t h = seed;
    for (int i = 0; i < n; i++) {
        uint32_t u;
        memcpy(&u, &p[i], sizeof u);
        h = stage_fast_mix32(h, u);
    }
    return h;
}

/* ---- exact 4x4 matrix product cache -------------------------------- */
#ifndef STAGE_FAST_MAT_SETS
#define STAGE_FAST_MAT_SETS 64
#define STAGE_FAST_MAT_WAYS 4
#endif
typedef struct {
    uint8_t valid;
    float a[16];
    float b[16];
    float out[16];
} stage_fast_wvp_entry;

typedef struct {
    stage_fast_wvp_entry way[STAGE_FAST_MAT_WAYS];
    uint8_t next;
} stage_fast_wvp_set;

typedef struct {
    stage_fast_wvp_set set[STAGE_FAST_MAT_SETS];
    uint64_t lookups, hits, builds;
} stage_fast_wvp_cache;

static inline uint32_t stage_fast_wvp_index(const float *world, const float *vp)
{
    return stage_fast_ptr_hash32(world, stage_fast_ptr_hash32(vp, 0x51ed270bu)) &
           (STAGE_FAST_MAT_SETS - 1u);
}

static inline int stage_fast_wvp_match(const stage_fast_wvp_entry *e,
                                       const float *world, const float *vp)
{
    return e->valid && memcmp(e->a, world, 16 * sizeof(float)) == 0 &&
           memcmp(e->b, vp, 16 * sizeof(float)) == 0;
}

/* 1 = hit (out filled from cache); 0 = caller must compute and call put. */
static inline int stage_fast_wvp_get(stage_fast_wvp_cache *c,
                                     const float *world, const float *vp,
                                     float out[16])
{
    if (!c || !world || !vp || !out) return 0;
    c->lookups++;
    stage_fast_wvp_set *s = &c->set[stage_fast_wvp_index(world, vp)];
    for (int w = 0; w < STAGE_FAST_MAT_WAYS; w++) {
        if (stage_fast_wvp_match(&s->way[w], world, vp)) {
            memcpy(out, s->way[w].out, 16 * sizeof(float));
            c->hits++;
            return 1;
        }
    }
    return 0;
}

static inline void stage_fast_wvp_put(stage_fast_wvp_cache *c,
                                      const float *world, const float *vp,
                                      const float out[16])
{
    if (!c || !world || !vp || !out) return;
    stage_fast_wvp_set *s = &c->set[stage_fast_wvp_index(world, vp)];
    int target = -1;
    for (int w = 0; w < STAGE_FAST_MAT_WAYS; w++) {
        if (stage_fast_wvp_match(&s->way[w], world, vp)) { target = w; break; }
        if (!s->way[w].valid && target < 0) target = w;
    }
    if (target < 0) target = s->next & (STAGE_FAST_MAT_WAYS - 1);
    s->next = (uint8_t)((s->next + 1) & (STAGE_FAST_MAT_WAYS - 1));
    stage_fast_wvp_entry *e = &s->way[target];
    memcpy(e->a, world, 16 * sizeof(float));
    memcpy(e->b, vp, 16 * sizeof(float));
    memcpy(e->out, out, 16 * sizeof(float));
    e->valid = 1;
    c->builds++;
}

/* ---- exact object normal matrix cache ------------------------------ */
#ifndef STAGE_FAST_NORMAL_SETS
#define STAGE_FAST_NORMAL_SETS 64
#define STAGE_FAST_NORMAL_WAYS 4
#endif
typedef struct {
    uint8_t valid;
    float world[16];
    float out[16];
} stage_fast_normal_entry;

typedef struct {
    stage_fast_normal_entry way[STAGE_FAST_NORMAL_WAYS];
    uint8_t next;
} stage_fast_normal_set;

typedef struct {
    stage_fast_normal_set set[STAGE_FAST_NORMAL_SETS];
    uint64_t lookups, hits, builds;
} stage_fast_normal_cache;

static inline uint32_t stage_fast_normal_index(const float *world)
{
    return stage_fast_ptr_hash32(world, 0x9e3779b9u) &
           (STAGE_FAST_NORMAL_SETS - 1u);
}

static inline int stage_fast_normal_match(const stage_fast_normal_entry *e,
                                          const float *world)
{
    return e->valid && memcmp(e->world, world, 16 * sizeof(float)) == 0;
}

static inline int stage_fast_normal_get(stage_fast_normal_cache *c,
                                        const float *world, float out[16])
{
    if (!c || !world || !out) return 0;
    c->lookups++;
    stage_fast_normal_set *s = &c->set[stage_fast_normal_index(world)];
    for (int w = 0; w < STAGE_FAST_NORMAL_WAYS; w++) {
        if (stage_fast_normal_match(&s->way[w], world)) {
            memcpy(out, s->way[w].out, 16 * sizeof(float));
            c->hits++;
            return 1;
        }
    }
    return 0;
}

static inline void stage_fast_normal_put(stage_fast_normal_cache *c,
                                         const float *world,
                                         const float out[16])
{
    if (!c || !world || !out) return;
    stage_fast_normal_set *s = &c->set[stage_fast_normal_index(world)];
    int target = -1;
    for (int w = 0; w < STAGE_FAST_NORMAL_WAYS; w++) {
        if (stage_fast_normal_match(&s->way[w], world)) { target = w; break; }
        if (!s->way[w].valid && target < 0) target = w;
    }
    if (target < 0) target = s->next & (STAGE_FAST_NORMAL_WAYS - 1);
    s->next = (uint8_t)((s->next + 1) & (STAGE_FAST_NORMAL_WAYS - 1));
    stage_fast_normal_entry *e = &s->way[target];
    memcpy(e->world, world, 16 * sizeof(float));
    memcpy(e->out, out, 16 * sizeof(float));
    e->valid = 1;
    c->builds++;
}

/* ---- exact fast-opaque classification cache ------------------------ */
#ifndef STAGE_FAST_CLASS_SETS
#define STAGE_FAST_CLASS_SETS 64
#define STAGE_FAST_CLASS_WAYS 4
#endif
typedef struct {
    uint8_t valid;
    const void *box;
    int32_t count;
    int32_t cls;
    float min[3], max[3];
    float wvp[16];
} stage_fast_class_entry;

typedef struct {
    stage_fast_class_entry way[STAGE_FAST_CLASS_WAYS];
    uint8_t next;
} stage_fast_class_set;

typedef struct {
    stage_fast_class_set set[STAGE_FAST_CLASS_SETS];
    uint64_t lookups, hits, builds;
} stage_fast_class_cache;

static inline uint32_t stage_fast_class_index(const float *wvp)
{
    uint32_t h = stage_fast_floats_hash32(wvp, 16, 0x7f4a7c15u);
    return h & (STAGE_FAST_CLASS_SETS - 1u);
}

static inline int stage_fast_class_match(const stage_fast_class_entry *e,
                                         const float mn[3], const float mx[3],
                                         const float *wvp, int count)
{
    return e->valid && e->count == count &&
           memcmp(e->min, mn, 3 * sizeof(float)) == 0 &&
           memcmp(e->max, mx, 3 * sizeof(float)) == 0 &&
           memcmp(e->wvp, wvp, 16 * sizeof(float)) == 0;
}

static inline int stage_fast_class_get(stage_fast_class_cache *c,
                                       const void *box,
                                       const float mn[3], const float mx[3],
                                       const float *wvp, int count,
                                       int *cls)
{
    if (!c || !box || !mn || !mx || !wvp || !cls) return 0;
    c->lookups++;
    stage_fast_class_set *s = &c->set[stage_fast_class_index(wvp)];
    for (int w = 0; w < STAGE_FAST_CLASS_WAYS; w++) {
        if (stage_fast_class_match(&s->way[w], mn, mx, wvp, count)) {
            *cls = s->way[w].cls;
            c->hits++;
            return 1;
        }
    }
    return 0;
}

static inline void stage_fast_class_put(stage_fast_class_cache *c,
                                        const void *box,
                                        const float mn[3], const float mx[3],
                                        const float *wvp, int count, int cls)
{
    if (!c || !box || !mn || !mx || !wvp) return;
    stage_fast_class_set *s = &c->set[stage_fast_class_index(wvp)];
    int target = -1;
    for (int w = 0; w < STAGE_FAST_CLASS_WAYS; w++) {
        if (stage_fast_class_match(&s->way[w], mn, mx, wvp, count)) {
            target = w; break;
        }
        if (!s->way[w].valid && target < 0) target = w;
    }
    if (target < 0) target = s->next & (STAGE_FAST_CLASS_WAYS - 1);
    s->next = (uint8_t)((s->next + 1) & (STAGE_FAST_CLASS_WAYS - 1));
    stage_fast_class_entry *e = &s->way[target];
    e->box = box;
    e->count = (int32_t)count;
    e->cls = (int32_t)cls;
    memcpy(e->min, mn, 3 * sizeof(float));
    memcpy(e->max, mx, 3 * sizeof(float));
    memcpy(e->wvp, wvp, 16 * sizeof(float));
    e->valid = 1;
    c->builds++;
}

static inline void stage_fast_caches_reset(stage_fast_wvp_cache *wvp,
                                           stage_fast_normal_cache *normal,
                                           stage_fast_class_cache *cls)
{
    if (wvp) memset(wvp, 0, sizeof *wvp);
    if (normal) memset(normal, 0, sizeof *normal);
    if (cls) memset(cls, 0, sizeof *cls);
}

#endif /* OPENRECET_VITA_STAGE_FAST_H */
#endif /* VITA_STAGE_FAST */
