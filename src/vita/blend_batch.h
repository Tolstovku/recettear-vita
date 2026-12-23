#pragma once
/* VITA_BLEND_BATCH: exact adjacent-state grouping for the
 * late-stage translucent/overlay DrawPrimitiveUP submission route.
 *
 * Why this route is separate from VITA_STAGE_BATCH and VITA_QUAD_BATCH:
 *   - room.c's IDirect3DDevice8_DrawPrimitiveUP() is the common submission
 *     choke point for scene1_overlay_render (all overlay layers),
 *     scene1_effects trails/projectiles/puffs, scene1_chr_shadow blobs,
 *     scene1_wide_followup strips and other late-stage translucent strips.
 *     It converts a triangle strip into surface vertices, allocates vertex
 *     and index buffers, binds surface_vp/surface_fp[blend]/texture, calls
 *     surface_submit() and restores the texture programs for every call.
 *     Neither stage batching (draw_surface inside draw_stage_pass) nor quad
 *     batching (render_quad draw_ui) covers this path.
 *   - Consecutive calls are often state-equivalent: the same layer texture,
 *     vertex/fragment program, depth state, blend program and colour op,
 *     with only the CPU-side world transform changing per slot/particle.
 *     Because DrawPrimitiveUP bakes that transform and colour into the
 *     80-byte surface_vertex stream before submission, those adjacent calls
 *     can share one bounded GPU-visible chunk and one near_submit draw with
 *     exactly the same triangle/vertex byte order.
 *
 * Exactness contract:
 *   - key equality covers the full 16-byte SceGxmTexture descriptor, the
 *     owning texture pointer, vertex/fragment programs, depth test/write,
 *     blend enum, colour op, primitive and index format;
 *   - only fully-inside strips are merged by room.c; a strip with any
 *     outside vertex (inside != vertex_count), an all-outside strip, an
 *     oversized strip, or recording mode flushes the pending batch and takes
 *     the stock direct path with the original per-call clip boundary;
 *   - a committed strip's triangle indices are the exact stock
 *     effect_triangle() strip expansion rebased by the chunk vertex offset;
 *     vertex bytes are never rewritten after staging;
 *   - a near-clip/split or direct draw never merges with pending geometry;
 *     pending geometry is flushed first (preserving order), and trailing
 *     staged vertices remain mapped for their direct draw;
 *   - the chunk is bounded (BLEND_BATCH_MAX_VERTICES/INDICES) and is trimmed
 *     to the referenced prefix before submission; only the unreferenced tail
 *     is returned through the backend trim callback.  Kept bytes stay mapped
 *     until the existing frame/prep pool reset.  A trim failure only loses
 *     the reclaim, never data;
 *   - chunk allocation is mapped-surface-pool only (or the prep owner bank
 *     while recording); speculative chunk slack is never placed in
 *     libvita2d's shared transient pool, where surface_trim_tail() cannot
 *     reclaim it.  On mapped-pool exhaustion allocation fails cleanly and
 *     the caller falls back to exact per-call direct buffers;
 *   - allocation failure at chunk start returns -1 without changing the
 *     caller's pending state; the caller directs that call through the stock
 *     path.  GXM submit failure returns -1 so the caller mirrors the stock
 *     error accounting for every logical DrawPrimitiveUP in the batch.
 *   - optional VITA_BLEND_BATCH_LATE (requires VITA_BLEND_BATCH)
 *     lets only proven no-op state updates in late overlay/effect loops keep
 *     a pending batch: SetTexture(stage 0) with the identical owning texture
 *     pointer and full descriptor, or a tracked blend/filter/color-op setter
 *     already equal to the device value.  Every other state change, target,
 *     scene, region, cull, depth or program event still flushes first.
 */
#ifndef OPENRECET_VITA_BLEND_BATCH_H
#define OPENRECET_VITA_BLEND_BATCH_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "d3d_states.h"

#ifndef BLEND_BATCH_MAX_VERTICES
#define BLEND_BATCH_MAX_VERTICES 8192u
#endif
#ifndef BLEND_BATCH_MAX_INDICES
#define BLEND_BATCH_MAX_INDICES 16384u
#endif
#ifndef BLEND_BATCH_MAX_CHUNK_BYTES
#define BLEND_BATCH_MAX_CHUNK_BYTES (4u * 1024u * 1024u)
#endif

#define BLEND_BATCH_PRIMITIVE_TRIANGLES 0
#define BLEND_BATCH_INDEX_FORMAT_U16 0

enum {
    BLEND_BATCH_DIRECT = 0,   /* not mergeable: caller takes the stock path */
    BLEND_BATCH_START = 1,    /* no pending batch: open a new chunk */
    BLEND_BATCH_APPEND = 2,   /* compatible: stage at current end */
    BLEND_BATCH_REPLACE = 3   /* flush pending, then start a new batch */
};

typedef struct {
    const void *texture_object;      /* owning sprite texture pointer */
    const void *vertex_program;
    const void *fragment_program;
    uint8_t texture[16];             /* full SceGxmTexture bytes */
    uint32_t depth_test;
    uint32_t depth_write;
    uint32_t blend;
    uint32_t color_op;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    uint32_t fillcut_path;
    uint32_t fillcut_depth_sensitive;
    uint32_t fillcut_tint[4];
#endif
    int32_t primitive;
    int32_t index_format;
} blend_batch_key;

typedef struct {
    void (*set_vp)(void *user, const void *vertex_program);
    void (*set_fp)(void *user, const void *fragment_program);
    int (*set_texture)(void *user, const uint8_t texture[16]);
    int (*submit)(void *user, const void *vertices, const void *indices,
                  unsigned index_count);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    int (*set_tint)(void *user, const float color[4]);
#endif
    void (*restore)(void *user);
    void *(*alloc)(void *user, unsigned bytes);
    unsigned (*trim)(void *user, void *block, unsigned old_bytes,
                     unsigned keep_bytes);
    void *user;
} blend_batch_backend;

typedef struct {
    int active;                      /* committed pending draws exist */
    blend_batch_key key;
    void *vertices;                  /* GPU-visible chunk base */
    uint16_t *indices;               /* current chunk index base */
    unsigned vertex_bytes;
    unsigned chunk_vertex_cap, chunk_index_cap;
    unsigned vertex_count, index_count;
    unsigned pending_draws;          /* logical DrawPrimitiveUP calls */
    unsigned chunk_bytes;            /* aligned bytes requested */
    int staged;                      /* 0 none, 1 known staged extent */
    unsigned staged_vertex_end;      /* staged direct draw vertex end */

    uint64_t total_logical_draws;    /* committed logical calls */
    uint64_t total_physical_draws;   /* successful merged submissions */
    uint64_t total_saved_draws;      /* logical - physical on success */
    uint64_t total_flushes;
    uint64_t total_errors;           /* failed submissions */
    uint64_t total_chunks;
    uint64_t total_chunk_bytes_allocated;
    uint64_t total_chunk_alloc_fail;
    uint64_t total_trim_released;
    uint64_t total_trim_fail;
} blend_batch;

static inline int blend_batch_key_equal(const blend_batch_key *a,
                                        const blend_batch_key *b)
{
    return a->texture_object == b->texture_object &&
           a->vertex_program == b->vertex_program &&
           a->fragment_program == b->fragment_program &&
           memcmp(a->texture, b->texture, sizeof a->texture) == 0 &&
           a->depth_test == b->depth_test &&
           a->depth_write == b->depth_write &&
           a->blend == b->blend &&
           a->color_op == b->color_op &&
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
           a->fillcut_path == b->fillcut_path &&
           a->fillcut_depth_sensitive == b->fillcut_depth_sensitive &&
           memcmp(a->fillcut_tint, b->fillcut_tint,
                  sizeof a->fillcut_tint) == 0 &&
#endif
           a->primitive == b->primitive &&
           a->index_format == b->index_format;
}

static inline void blend_batch_key_make(blend_batch_key *k,
                                        const void *texture_object,
                                        const void *texture16,
                                        const void *vertex_program,
                                        const void *fragment_program,
                                        uint32_t depth_test,
                                        uint32_t depth_write,
                                        uint32_t blend,
                                        uint32_t color_op)
{
    memset(k, 0, sizeof *k);
    k->texture_object = texture_object;
    if (texture16) memcpy(k->texture, texture16, sizeof k->texture);
    k->vertex_program = vertex_program;
    k->fragment_program = fragment_program;
    k->depth_test = depth_test;
    k->depth_write = depth_write;
    k->blend = blend;
    k->color_op = color_op;
    k->primitive = BLEND_BATCH_PRIMITIVE_TRIANGLES;
    k->index_format = BLEND_BATCH_INDEX_FORMAT_U16;
}

/* Exact stock effect_triangle() triangle-strip expansion with a vertex base.
 * For a strip of tris triangles (tris + 2 vertices):
 *   triangle i = { i + (i&1), i + 1 - (i&1), i + 2 }. */
static inline void blend_batch_fill_strip(uint16_t *dst, unsigned base,
                                          unsigned tris)
{
    for (unsigned i = 0; i < tris; ++i) {
        dst[3u * i] = (uint16_t)(base + i + (i & 1u));
        dst[3u * i + 1u] = (uint16_t)(base + i + 1u - (i & 1u));
        dst[3u * i + 2u] = (uint16_t)(base + i + 2u);
    }
}

static inline void blend_batch_clear_pending(blend_batch *b)
{
    b->active = 0;
    b->vertices = NULL;
    b->indices = NULL;
    b->vertex_bytes = 0;
    b->chunk_vertex_cap = b->chunk_index_cap = 0;
    b->vertex_count = b->index_count = 0;
    b->pending_draws = 0;
    b->chunk_bytes = 0;
    b->staged = 0;
    b->staged_vertex_end = 0;
    memset(&b->key, 0, sizeof b->key);
}

static inline void blend_batch_reset(blend_batch *b)
{
    memset(b, 0, sizeof *b);
}

static inline int blend_batch_plan(const blend_batch *b,
                                   const blend_batch_key *key,
                                   unsigned vertex_count,
                                   unsigned index_count)
{
    if (vertex_count < 3 || !index_count || index_count < 3 ||
        (index_count % 3) != 0 || index_count != 3u * (vertex_count - 2u))
        return BLEND_BATCH_DIRECT;
    if (vertex_count > BLEND_BATCH_MAX_VERTICES ||
        index_count > BLEND_BATCH_MAX_INDICES || vertex_count > 65535u)
        return BLEND_BATCH_DIRECT;
    if (!b->active)
        return BLEND_BATCH_START;
    if (!blend_batch_key_equal(&b->key, key) ||
        vertex_count > b->chunk_vertex_cap - b->vertex_count ||
        index_count > b->chunk_index_cap - b->index_count)
        return BLEND_BATCH_REPLACE;
    return BLEND_BATCH_APPEND;
}

/* Open a fresh GPU-visible chunk for a START plan.  Bounded slack lets
 * adjacent same-state strips (overlay slots / effect particles) merge while
 * keeping memory small; the unused tail is trimmed at flush/abandon.
 * Returns 0 on success or -1 when allocation/sanity checks fail; no pending
 * or chunk state is changed on failure. */
static inline int blend_batch_begin_chunk(blend_batch *b,
                                          const blend_batch_backend *be,
                                          unsigned vertex_bytes,
                                          unsigned vertex_count,
                                          unsigned index_count)
{
    if (!b || !be || !be->alloc || b->active || b->vertices ||
        !vertex_bytes || vertex_count < 3 ||
        vertex_count > BLEND_BATCH_MAX_VERTICES ||
        index_count > BLEND_BATCH_MAX_INDICES || vertex_count > 65535u)
        return -1;
    unsigned cap_v = vertex_count * 4u;
    if (cap_v < vertex_count + 64u) cap_v = vertex_count + 64u;
    if (cap_v > BLEND_BATCH_MAX_VERTICES) cap_v = BLEND_BATCH_MAX_VERTICES;
    unsigned cap_i = index_count * 4u;
    if (cap_i < index_count + 128u) cap_i = index_count + 128u;
    if (cap_i > BLEND_BATCH_MAX_INDICES) cap_i = BLEND_BATCH_MAX_INDICES;
    uint64_t vbytes64 = (uint64_t)cap_v * vertex_bytes;
    vbytes64 = (vbytes64 + 15u) & ~(uint64_t)15u;
    uint64_t total64 = vbytes64 + (uint64_t)cap_i * sizeof(uint16_t);
    if (total64 > (uint64_t)UINT32_MAX - 15u) {
        b->total_chunk_alloc_fail++;
        return -1;
    }
    unsigned vbytes = (unsigned)vbytes64;
    unsigned total_bytes = (unsigned)((total64 + 15u) & ~(uint64_t)15u);
    if (total_bytes > BLEND_BATCH_MAX_CHUNK_BYTES) {
        b->total_chunk_alloc_fail++;
        return -1;
    }
    void *block = be->alloc(be->user, total_bytes);
    if (!block) {
        b->total_chunk_alloc_fail++;
        return -1;
    }
    b->vertices = block;
    b->indices = (uint16_t *)(void *)((uint8_t *)block + vbytes);
    b->vertex_bytes = vertex_bytes;
    b->chunk_vertex_cap = cap_v;
    b->chunk_index_cap = cap_i;
    b->chunk_bytes = total_bytes;
    b->vertex_count = b->index_count = b->pending_draws = 0;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->active = 0;
    memset(&b->key, 0, sizeof b->key);
    b->total_chunks++;
    b->total_chunk_bytes_allocated += total_bytes;
    return 0;
}

/* Staging destination for the next direct/merged strip.  Records the exact
 * vertex extent so a later direct fallback keeps those bytes mapped. */
static inline void *blend_batch_stage_vertices(blend_batch *b,
                                               unsigned vertex_count)
{
    if (!b || !b->vertices || !b->vertex_bytes) return NULL;
    unsigned base = b->active ? b->vertex_count : 0u;
    if (vertex_count > b->chunk_vertex_cap - base) return NULL;
    b->staged = 1;
    b->staged_vertex_end = base + vertex_count;
    return (void *)((uint8_t *)b->vertices +
                    (size_t)base * b->vertex_bytes);
}

/* The staged strip is all-outside or failed before submission: drop its
 * extent without touching any committed pending prefix. */
static inline void blend_batch_discard_staged(blend_batch *b)
{
    if (b) { b->staged = 0; b->staged_vertex_end = 0; }
}

/* Commit a fully-inside strip already written at blend_batch_stage_vertices().
 * Writes the exact stock strip indices rebased by the pending vertex base.
 * Returns 0 on success, -1 (without changing pending state) if not
 * committable. */
static inline int blend_batch_commit_strip(blend_batch *b,
                                           const blend_batch_key *key,
                                           unsigned vertex_count,
                                           unsigned tris)
{
    if (!b || !key || vertex_count < 3 || !tris ||
        vertex_count != tris + 2u)
        return -1;
    unsigned index_count = 3u * tris;
    if (vertex_count > BLEND_BATCH_MAX_VERTICES ||
        index_count > BLEND_BATCH_MAX_INDICES || vertex_count > 65535u)
        return -1;
    if (!b->vertices || !b->indices) return -1;
    unsigned base = b->active ? b->vertex_count : 0u;
    if (b->active) {
        if (!blend_batch_key_equal(&b->key, key) ||
            vertex_count > b->chunk_vertex_cap - b->vertex_count ||
            index_count > b->chunk_index_cap - b->index_count)
            return -1;
    } else {
        if (vertex_count > b->chunk_vertex_cap ||
            index_count > b->chunk_index_cap)
            return -1;
    }
    if (base > 65535u || vertex_count > 65535u - base)
        return -1;
    uint16_t *dst = b->indices + b->index_count;
    blend_batch_fill_strip(dst, base, tris);
    if (!b->active) {
        b->key = *key;
        b->active = 1;
    }
    b->vertex_count += vertex_count;
    b->index_count += index_count;
    b->pending_draws++;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->total_logical_draws++;
    return 0;
}

/* Shrink the chunk to the referenced vertex/index prefix.  Indices are
 * compacted (memmove) directly after the kept vertex prefix before any trim
 * callback; the kept prefix stays allocated for its GPU lifetime. */
static inline void blend_batch_trim_to(blend_batch *b,
                                       const blend_batch_backend *be,
                                       unsigned keep_vertices,
                                       unsigned keep_indices)
{
    if (!b || !b->vertices || !b->chunk_bytes) return;
    if (keep_vertices > b->chunk_vertex_cap)
        keep_vertices = b->chunk_vertex_cap;
    if (keep_indices > b->chunk_index_cap)
        keep_indices = b->chunk_index_cap;
    unsigned vkeep = (unsigned)(((uint64_t)keep_vertices * b->vertex_bytes +
                                 15u) & ~(uint64_t)15u);
    if (vkeep > b->chunk_bytes) vkeep = b->chunk_bytes;
    uint64_t total_keep64 = (uint64_t)vkeep +
                            (uint64_t)keep_indices * sizeof(uint16_t);
    unsigned total_keep = total_keep64 > b->chunk_bytes
                              ? b->chunk_bytes : (unsigned)total_keep64;
    if (total_keep >= b->chunk_bytes) {
        b->chunk_bytes = total_keep;
        return;
    }
    if (!be || !be->trim) return; /* cannot release; keep old layout intact */
    uint16_t *dst = (uint16_t *)(void *)((uint8_t *)b->vertices + vkeep);
    if (keep_indices && dst != b->indices)
        memmove(dst, b->indices,
                (size_t)keep_indices * sizeof(uint16_t));
    b->indices = dst;
    unsigned old = b->chunk_bytes;
    unsigned released = be->trim(be->user, b->vertices, old, total_keep);
    if (released > old - total_keep) released = old - total_keep;
    if (!released) {
        b->total_trim_fail++;
    } else {
        b->total_trim_released += released;
    }
    b->chunk_bytes = total_keep;
}

/* Drop an open, uncommitted chunk after directing its staged vertices
 * immediately.  The staged vertex prefix stays mapped; only the unused tail
 * after it is returned.  Clears pending/chunk state and keeps stats. */
static inline void blend_batch_abandon_chunk(blend_batch *b,
                                             const blend_batch_backend *be)
{
    if (!b || b->active) return;
    if (b->vertices) {
        unsigned keep_v = b->staged > 0 ? b->staged_vertex_end : 0u;
        blend_batch_trim_to(b, be, keep_v, 0u);
    }
    blend_batch_clear_pending(b);
}

static inline unsigned blend_batch_pending_draws(const blend_batch *b)
{
    return b ? b->pending_draws : 0u;
}

/* Emit the committed batch as one ordered state + stream + draw and restore
 * the stock texture-program state.  No vertex copy/allocation occurs here.
 * Returns 0 on success, -1 on state/submit failure (pending is still cleared
 * and the caller mirrors error accounting for pending_draws). */
static inline int blend_batch_flush_pending(blend_batch *b,
                                            const blend_batch_backend *be)
{
    if (!b || !be || !b->active) return 0;
    unsigned draws = b->pending_draws;
    unsigned keep_v = b->vertex_count;
    if (b->staged > 0 && b->staged_vertex_end > keep_v)
        keep_v = b->staged_vertex_end;
    blend_batch_trim_to(b, be, keep_v, b->index_count);
    if (be->set_vp) be->set_vp(be->user, b->key.vertex_program);
    if (be->set_fp) be->set_fp(be->user, b->key.fragment_program);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (b->key.fillcut_path == 2u && be->set_tint) {
        float tint[4];
        memcpy(tint, b->key.fillcut_tint, sizeof tint);
        if (be->set_tint(be->user, tint) < 0) {
            if (be->restore) be->restore(be->user);
            blend_batch_clear_pending(b);
            b->total_errors++;
            return -1;
        }
    }
#endif
    int rc = 0;
    if (!be->set_texture || be->set_texture(be->user, b->key.texture) < 0)
        rc = -1;
    else if (!be->submit ||
             be->submit(be->user, b->vertices, b->indices,
                        b->index_count) < 0)
        rc = -1;
    if (be->restore) be->restore(be->user);
    if (rc < 0) {
        b->total_errors++;
    } else {
        b->total_flushes++;
        b->total_physical_draws++;
        if (draws > 1) b->total_saved_draws += draws - 1;
    }
    blend_batch_clear_pending(b);
    return rc;
}

#if defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE
/* Conservative no-op test for IDirect3DDevice8_SetTexture(stage 0, next_tex).
 * True only when next_tex is non-NULL, already the bound fx.texture pointer
 * and (with a pending batch) the exact owning texture object and 16-byte
 * SceGxmTexture descriptor of that batch.  A different pointer, NULL, an
 * in-place descriptor mutation or any doubt returns 0 so the caller flushes. */
static inline int blend_batch_texture_bind_noop(const blend_batch *b,
                                                const void *bound_tex,
                                                const void *next_tex,
                                                const uint8_t next_desc[16])
{
    if (!next_tex || bound_tex != next_tex || !next_desc) return 0;
    if (!b || !b->active) return 1;
    if (b->key.texture_object != next_tex) return 0;
    return memcmp(b->key.texture, next_desc, sizeof b->key.texture) == 0;
}

/* Conservative no-op test for IDirect3DDevice8_SetTextureStageState under
 * VITA_BLEND_BATCH_LATE.  The GXM backend only tracks COLOROP, MINFILTER and
 * MAGFILTER (see quad.c); every other D3D texture-stage state is ignored, so a
 * call setting it cannot change the pending batch's GXM state.  Tracked states
 * are no-ops only when the requested value already equals the cached value.
 * Anything unknown still flushes conservatively. */
static inline int blend_batch_texstate_noop(int state, int op,
                                            int color_op, int min_filter,
                                            int mag_filter)
{
    if (state == D3DTSS_COLOROP) return op == color_op;
    if (state == D3DTSS_MINFILTER) return op == min_filter;
    if (state == D3DTSS_MAGFILTER) return op == mag_filter;
    return 1;
}

/* Conservative no-op test for IDirect3DDevice8_SetRenderState under
 * VITA_BLEND_BATCH_LATE.  SRCBLEND/DESTBLEND only preserve a pending batch when
 * already equal.  ZENABLE/ZWRITEENABLE change GXM depth state immediately and
 * must always flush.  All other render states are ignored by the Vita backend
 * (vita_depth_change handles only the two depth states; nothing else changes
 * GXM state), so they must not split a pending batch. */
static inline int blend_batch_blendstate_noop(int state, int value,
                                              int src_blend, int dst_blend)
{
    if (state == D3DRS_SRCBLEND) return value == src_blend;
    if (state == D3DRS_DESTBLEND) return value == dst_blend;
    if (state == D3DRS_ZENABLE || state == D3DRS_ZWRITEENABLE) return 0;
    return 1;
}
#endif

/* Defined in room.c; flushes any pending DrawPrimitiveUP batch from a
 * state/target/scene barrier (quad.c, gxm_draw_hook.c, gxm_guard.c). */
void vita_blend_batch_flush(void);

#endif /* OPENRECET_VITA_BLEND_BATCH_H */
