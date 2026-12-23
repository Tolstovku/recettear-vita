/*
 * quad_batch.h — ordered quad draw merger.
 *
 * Compile-time switch: VITA_QUAD_BATCH.  When 0 every helper in this header is
 * excluded.
 *
 * Design contract:
 *  - Only successful, triangle-list, non-indexed linear-index draws with
 *    identical full state and physically contiguous vertex streams are
 *    merged into one sceGxmDraw.
 *  - An opaque fixed-size quad_batch_key carries every draw-visible state
 *    category (target, texture identity + generation + full 16-byte sampler,
 *    vertex/fragment program, blend, color op, filters, cull, depth, stencil,
 *    clip, uniforms, primitive, index format/source).  Any mismatch breaks
 *    the run.
 *  - The helper owns no vertex memory and performs no allocation; callers
 *    pass the already-prepared vertex ranges (quad.c uses surface_buffer).
 *    It never reorders vertices or triangles and never copies pixels.
 *  - The span list preserves the original per-draw boundaries so a failed
 *    merged draw can be replayed span-by-span as the fallback path.
 *  - Capacity is bounded: at most QB_MAX_VERTICES vertices and QB_MAX_SPANS
 *    spans per batch; callers flush and start a new batch at either limit.
 */
#ifndef OPENRECET_VITA_QUAD_BATCH_H
#define OPENRECET_VITA_QUAD_BATCH_H

#ifndef VITA_QUAD_BATCH
#define VITA_QUAD_BATCH 0
#endif

#if VITA_QUAD_BATCH

#include <stdint.h>
#include <string.h>

#define QB_MAX_VERTICES 16384u
#define QB_MAX_SPANS      64u

enum {
    QB_PRIMITIVE_TRIANGLES = 0,
    QB_PRIMITIVE_TRIANGLE_STRIP = 1
};

enum {
    QB_INDEX_U16 = 0,
    QB_INDEX_U32 = 1
};

enum quad_batch_action {
    QB_ACTION_DIRECT = 0,   /* not mergeable: submit immediately (after flushing pending) */
    QB_ACTION_START = 1,    /* no pending: start a new batch */
    QB_ACTION_APPEND = 2,   /* compatible + contiguous: append to pending */
    QB_ACTION_REPLACE = 3   /* incompatible/non-contiguous: flush pending, start new */
};

typedef struct quad_batch_key {
    const void *sprite;             /* bound sprite_t identity (if any) */
    const void *texture;            /* bound texture handle */
    uint64_t    texture_generation; /* bumped on load/destroy/mutation */
    uint32_t    sampler[4];         /* full SceGxmTexture (16 bytes) */

    const void *vertex_program;
    const void *fragment_program;
    const void *index_data;
    const void *uniforms;           /* uniform snapshot identity / epoch */
    const void *clip;               /* clip/region identity */
    const void *target;             /* render target / surface-pool generation */

    uint32_t    blend_src;
    uint32_t    blend_dst;
    uint32_t    blend_program;      /* fragment program selected by blend */
    uint32_t    color_op;
    uint32_t    min_filter;
    uint32_t    mag_filter;
    uint32_t    cull;
    uint32_t    depth_test;
    uint32_t    depth_write;
    uint32_t    stencil;
    uint32_t    reserved0;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    uint32_t    fillcut_path;
    uint32_t    fillcut_depth_sensitive;
    uint32_t    fillcut_tint[4];
#endif

    int32_t     primitive;
    int32_t     index_format;
    int32_t     linear_indices;     /* 1 = linear 0..count-1, 0 = arbitrary indices */
    int32_t     strip;              /* 1 = triangle strip, 0 = list/fan-expanded list */
} quad_batch_key;

typedef struct quad_batch_span {
    const uint8_t *base;
    unsigned count;
} quad_batch_span;

typedef struct quad_batch {
    int active;
    quad_batch_key key;
    const uint8_t *vertices;
    unsigned count;
    unsigned max_vertices;
    unsigned vertex_stride;
    unsigned span_count;
    quad_batch_span spans[QB_MAX_SPANS];
    uint64_t merged_draws;          /* draws folded into closed/appended runs */
} quad_batch;

static inline int qb_key_equal(const quad_batch_key *a, const quad_batch_key *b)
{
    return a->sprite == b->sprite &&
           a->texture == b->texture &&
           a->texture_generation == b->texture_generation &&
           memcmp(a->sampler, b->sampler, sizeof a->sampler) == 0 &&
           a->vertex_program == b->vertex_program &&
           a->fragment_program == b->fragment_program &&
           a->index_data == b->index_data &&
           a->uniforms == b->uniforms &&
           a->clip == b->clip &&
           a->target == b->target &&
           a->blend_src == b->blend_src &&
           a->blend_dst == b->blend_dst &&
           a->blend_program == b->blend_program &&
           a->color_op == b->color_op &&
           a->min_filter == b->min_filter &&
           a->mag_filter == b->mag_filter &&
           a->cull == b->cull &&
           a->depth_test == b->depth_test &&
           a->depth_write == b->depth_write &&
           a->stencil == b->stencil &&
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
           a->fillcut_path == b->fillcut_path &&
           a->fillcut_depth_sensitive == b->fillcut_depth_sensitive &&
           memcmp(a->fillcut_tint, b->fillcut_tint,
                  sizeof a->fillcut_tint) == 0 &&
#endif
           a->primitive == b->primitive &&
           a->index_format == b->index_format &&
           a->linear_indices == b->linear_indices &&
           a->strip == b->strip;
}

static inline int qb_is_batchable(const quad_batch_key *k, unsigned count,
                                  unsigned max_vertices)
{
    if (!count || count > max_vertices || count > 65535u) return 0;
    if (k->strip || k->primitive != QB_PRIMITIVE_TRIANGLES) return 0;
    if (k->index_format != QB_INDEX_U16 || !k->linear_indices) return 0;
    if (count % 3u != 0) return 0;
    return 1;
}

static inline void qb_reset(quad_batch *b, unsigned max_vertices)
{
    memset(b, 0, sizeof *b);
    b->max_vertices = max_vertices ? max_vertices : QB_MAX_VERTICES;
}

static inline void qb_clear(quad_batch *b)
{
    b->active = 0;
    b->vertices = 0;
    b->count = 0;
    b->span_count = 0;
}

static inline enum quad_batch_action qb_plan(const quad_batch *b,
                                             const quad_batch_key *k,
                                             const void *verts, unsigned count,
                                             unsigned vertex_stride)
{
    if (!qb_is_batchable(k, count, b->max_vertices)) return QB_ACTION_DIRECT;
    if (!b->active) return QB_ACTION_START;
    if (b->vertex_stride != vertex_stride) return QB_ACTION_REPLACE;
    if (!qb_key_equal(&b->key, k)) return QB_ACTION_REPLACE;
    if (b->span_count >= QB_MAX_SPANS) return QB_ACTION_REPLACE;
    if (count > b->max_vertices - b->count) return QB_ACTION_REPLACE;
    if ((const uint8_t *)verts != b->vertices + (size_t)b->count * b->vertex_stride)
        return QB_ACTION_REPLACE;
    return QB_ACTION_APPEND;
}

static inline int qb_start(quad_batch *b, const quad_batch_key *k,
                           const void *verts, unsigned count,
                           unsigned vertex_stride)
{
    if (!qb_is_batchable(k, count, b->max_vertices)) return 0;
    b->active = 1;
    b->key = *k;
    b->vertices = (const uint8_t *)verts;
    b->count = count;
    b->vertex_stride = vertex_stride;
    b->span_count = 1;
    b->spans[0].base = (const uint8_t *)verts;
    b->spans[0].count = count;
    return 1;
}

static inline int qb_append(quad_batch *b, const void *verts, unsigned count)
{
    if (!b->active || !count || b->span_count >= QB_MAX_SPANS ||
        count > b->max_vertices - b->count)
        return 0;
    if ((const uint8_t *)verts != b->vertices + (size_t)b->count * b->vertex_stride)
        return 0;
    b->spans[b->span_count].base = (const uint8_t *)verts;
    b->spans[b->span_count].count = count;
    b->span_count++;
    b->count += count;
    b->merged_draws++;
    return 1;
}

#endif /* VITA_QUAD_BATCH */
#endif /* OPENRECET_VITA_QUAD_BATCH_H */
