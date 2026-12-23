#pragma once
/* VITA_NEAR_SUBMIT_TRIM: bounded reduction of the vertex bytes
 * copied by the stock (non-coalescing) near-plane split path in room.c.
 *
 * surface_clip() returns a 3-vertex triangle or a 4-vertex convex polygon.
 * Stock surface_split() expands a 4-vertex polygon to six vertices
 * (0,1,2,0,2,3) so it can reuse the library's 0..N linear index table.  The
 * last two vertices are byte-for-byte duplicates of vertices 0 and 2.
 *
 * This helper copies only the four distinct vertices into one GPU-visible
 * surface_vertex buffer and appends the six-entry triangle-list index table
 * (0,1,2,0,2,3) inside the same allocation:
 *
 *   [4 * surface_vertex][6 * uint16_t]   = 332 bytes requested
 *   stock: [6 * surface_vertex]          = 480 bytes requested
 *
 * The draw still submits six indices (the same two triangles in the same
 * order with the same vertex bytes) and one GXM draw call.  The allocation
 * is the caller's normal ROOM_SURFACE_BUFFER allocation, so it has exactly
 * the stock lifetime: mapped/owned until the frame surface pool or prep
 * owner bank is reset, never trimmed, unmapped or reused while GXM may read
 * it.  No allocation in this header; the caller supplies alloc/submit macros
 * so the same production helper is host-testable against recording sinks.
 *
 * Without the option room.c uses surface_split() as it was. */

#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM

#include <stdint.h>
#include <string.h>
#include "surface_prep.h"

#ifndef VITA_STAGE_CLIP_BATCH
/* On whenever both VITA_STAGE_BATCH and VITA_NEAR_SUBMIT_TRIM are enabled.
 * -DVITA_STAGE_CLIP_BATCH=0 submits every clipped polygon by itself. */
#define VITA_STAGE_CLIP_BATCH 1
#endif

#ifndef NEAR_SUBMIT_TRIM_ALLOC
#error "NEAR_SUBMIT_TRIM_ALLOC(bytes) must be defined by the caller"
#endif
#ifndef NEAR_SUBMIT_TRIM_SUBMIT
#error "NEAR_SUBMIT_TRIM_SUBMIT(context, vertices, indices, count) must be defined by the caller"
#endif

#define NEAR_SUBMIT_TRIM_QUAD_VERTICES 4u
#define NEAR_SUBMIT_TRIM_QUAD_INDICES 6u
#define NEAR_SUBMIT_TRIM_QUAD_BYTES \
    ((NEAR_SUBMIT_TRIM_QUAD_VERTICES * sizeof(surface_vertex)) + \
     (NEAR_SUBMIT_TRIM_QUAD_INDICES * sizeof(uint16_t)))

/* Emit a 4-vertex clipped polygon as two ordered triangles.  Returns 0 on
 * success (including a successful near_submit), -1 if the normal surface
 * allocation or the GXM submission fails at this exact point in the stock
 * split loop.  No other fallback is attempted, matching stock. */
static inline int near_submit_trim_quad(void *ctx, const surface_vertex cut[4])
{
    (void)ctx;
    surface_vertex *out = (surface_vertex *)NEAR_SUBMIT_TRIM_ALLOC(
        NEAR_SUBMIT_TRIM_QUAD_BYTES);
    if (!out) return -1;
    uint16_t *indices = (uint16_t *)(void *)(out + NEAR_SUBMIT_TRIM_QUAD_VERTICES);
    memcpy(out, cut, NEAR_SUBMIT_TRIM_QUAD_VERTICES * sizeof(*out));
    /* Same fan as stock: (cut0,cut1,cut2) and (cut0,cut2,cut3). */
    indices[0] = 0;
    indices[1] = 1;
    indices[2] = 2;
    indices[3] = 0;
    indices[4] = 2;
    indices[5] = 3;
    if (NEAR_SUBMIT_TRIM_SUBMIT(ctx, out, indices,
                                (int)NEAR_SUBMIT_TRIM_QUAD_INDICES) < 0)
        return -1;
    return 0;
}

#undef NEAR_SUBMIT_TRIM_QUAD_VERTICES
#undef NEAR_SUBMIT_TRIM_QUAD_INDICES
#undef NEAR_SUBMIT_TRIM_QUAD_BYTES

#if VITA_STAGE_CLIP_BATCH && defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH && \
    defined(OPENRECET_VITA_DRAW_BATCH_H)
/* Order-preserving near-clip merge into the open stage batch.
 *
 * The stock VITA_NEAR_SUBMIT_TRIM split path emits every clipped polygon as
 * its own GPU-visible allocation + draw and every fully-inside run around it
 * as another draw, and room.c has to flush any pending same-state stage batch
 * before that direct sequence.  This helper instead appends the draw's exact
 * ordered triangle stream to the already-open draw_batch chunk:
 *
 *   - `v` points at `vertex_count` already-prepared surface_vertex records
 *     stored at local vertex base `base` (b->active ? b->vertex_count : 0);
 *     `indices` is the draw's original U16 index list local to `v`.
 *   - Every fully-inside triangle becomes the original three indices rebased
 *     by `base` (original vertex bytes are reused untouched, no copy).
 *   - Every triangle crossing the near plane is clipped with the exact same
 *     surface_clip() call used by the stock split path; its 3 or 4 polygon
 *     vertices (identical bytes to cut[0..n-1]) are appended to the chunk
 *     vertex prefix and its 3 or 6 indices (fan {0,1,2}/{0,2,3}) are appended
 *     to the chunk index area, preserving exact triangle order and winding.
 *   - A previous linear or source-backed (VITA_BATCH_INDEX_TRIM) pending
 *     batch is first materialised in the chunk index area so the combined
 *     batch has one explicit ordered index stream.
 *   - Capacity is bounded by the chunk's existing vertex/index reservations
 *     (and DRAW_BATCH_MAX_*).  If a triangle does not fit, the function
 *     returns 0 without committing this draw: the caller flushes the pending
 *     batch (which retains this draw's staged vertex prefix) and emits the
 *     draw through the stock split path, preserving order.  Invalid indices
 *     are rejected before any chunk write and return -1.
 *   - No allocation, free, trim or GXM call happens here; the clipped
 *     vertices/indices live in the same GPU-visible chunk as the rest of the
 *     batch and share its exact pool lifetime (kept until the frame/prep bank
 *     reset, unused tail reclaimed only at the existing flush/abandon trim).
 *
 * Returns 1 when the draw's ordered stream was committed, 2 on capacity
 * spill (caller may flush the pending batch and retry this draw in a fresh
 * bounded chunk, or take the stock fallback), 3 when no triangle survived
 * (caller flushes/emits nothing or takes its stock fallback), and -1 on
 * invalid arguments/state/index list. */
static inline int draw_batch_commit_clipped_prepared(draw_batch *b,
        const draw_batch_key *key, const surface_vertex *v,
        const uint16_t *indices, unsigned vertex_count, unsigned index_count)
{
    if (!b || !key || !v || !indices || !b->vertices || !b->indices ||
        !b->vertex_bytes || vertex_count == 0 || index_count < 3 ||
        (index_count % 3) != 0 || b->vertex_bytes != sizeof(surface_vertex) ||
        vertex_count > DRAW_BATCH_MAX_VERTICES ||
        index_count > DRAW_BATCH_MAX_INDICES)
        return -1;
    if (b->failed) return -1;
    unsigned base = b->active ? b->vertex_count : 0u;
    if (b->active && !draw_batch_key_equal(&b->key, key)) return -1;
    /* Validate the whole index list before any capacity decision or chunk
     * mutation, so a corrupted draw can never be mistaken for a spill and
     * later handed to the unvalidated stock split path. */
    for (unsigned i = 0; i < index_count; ++i) {
        if (indices[i] >= vertex_count) {
            b->session_clip_invalid++;
            b->total_clip_invalid++;
            return -1;
        }
    }
    if (base > 65535u || vertex_count > 65535u - base ||
        base > b->chunk_vertex_cap ||
        vertex_count > b->chunk_vertex_cap - base)
        return 2;
    unsigned old_indices = b->index_count;
    if (b->active && b->linear) {
        for (unsigned i = 0; i < old_indices; ++i)
            b->indices[i] = (uint16_t)i;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
        draw_batch_note_index_write(b,
            old_indices * (unsigned)sizeof(uint16_t));
#endif
        b->linear = 0;
    }
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    if (b->active && b->source_backed) {
        memcpy(b->indices, b->source_indices,
               (size_t)b->index_count * sizeof(uint16_t));
        draw_batch_note_index_write(b,
            b->index_count * (unsigned)sizeof(uint16_t));
        b->source_backed = 0;
        b->source_indices = NULL;
        b->source_vertex_count = b->source_index_count = 0;
        b->linear = 0;
    }
#endif
    unsigned dst_off = old_indices;
    unsigned clip_vertex = base + vertex_count;
    surface_vertex *clip_dst = (surface_vertex *)(void *)
        ((uint8_t *)b->vertices + (size_t)clip_vertex * b->vertex_bytes);
    unsigned new_indices = 0;
    unsigned clipped_tris = 0;
    for (unsigned i = 0; i + 2 < index_count; i += 3) {
        unsigned ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (surface_distance(v + ia) >= 0 &&
            surface_distance(v + ib) >= 0 &&
            surface_distance(v + ic) >= 0) {
            if (dst_off + 3u > b->chunk_index_cap) {
                b->session_clip_spills++;
                b->total_clip_spills++;
                return 2;
            }
            b->indices[dst_off + 0] = (uint16_t)(base + ia);
            b->indices[dst_off + 1] = (uint16_t)(base + ib);
            b->indices[dst_off + 2] = (uint16_t)(base + ic);
            dst_off += 3u;
            new_indices += 3u;
            continue;
        }
        surface_vertex cut[4];
        /* Matches stock surface_split()'s FPS_ADD(clipped_triangles, 1)
         * for every triangle that is not all-inside, even when n < 3. */
        clipped_tris++;
        int n = surface_clip(v, indices + i, cut);
        if (n < 3) continue;
        unsigned need_i = n == 4 ? 6u : 3u;
        unsigned need_v = n == 4 ? 4u : 3u;
        if (dst_off + need_i > b->chunk_index_cap ||
            clip_vertex + need_v > b->chunk_vertex_cap ||
            clip_vertex > 65535u || need_v > 65535u - clip_vertex) {
            b->session_clip_spills++;
            b->total_clip_spills++;
            return 2;
        }
        memcpy(clip_dst, cut, (size_t)need_v * sizeof(*clip_dst));
        if (n == 4) {
            b->indices[dst_off + 0] = (uint16_t)(clip_vertex + 0u);
            b->indices[dst_off + 1] = (uint16_t)(clip_vertex + 1u);
            b->indices[dst_off + 2] = (uint16_t)(clip_vertex + 2u);
            b->indices[dst_off + 3] = (uint16_t)(clip_vertex + 0u);
            b->indices[dst_off + 4] = (uint16_t)(clip_vertex + 2u);
            b->indices[dst_off + 5] = (uint16_t)(clip_vertex + 3u);
        } else {
            b->indices[dst_off + 0] = (uint16_t)(clip_vertex + 0u);
            b->indices[dst_off + 1] = (uint16_t)(clip_vertex + 1u);
            b->indices[dst_off + 2] = (uint16_t)(clip_vertex + 2u);
        }
        dst_off += need_i;
        new_indices += need_i;
        clip_vertex += need_v;
        clip_dst += need_v;
    }
    if (!new_indices) return 3;
    if (!b->active) {
        b->key = *key;
        b->active = 1;
    }
    b->linear = 0;
    b->vertex_count = clip_vertex;
    b->index_count = old_indices + new_indices;
    b->pending_draws++;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->session_logical_draws++;
    b->total_logical_draws++;
    b->session_clipped_draws++;
    b->total_clipped_draws++;
    b->session_clipped_vertices += (uint64_t)(clip_vertex - (base + vertex_count));
    b->total_clipped_vertices += (uint64_t)(clip_vertex - (base + vertex_count));
    b->session_clipped_indices += (uint64_t)new_indices;
    b->total_clipped_indices += (uint64_t)new_indices;
    b->session_clipped_triangles += (uint64_t)clipped_tris;
    b->total_clipped_triangles += (uint64_t)clipped_tris;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    draw_batch_note_index_write(b, new_indices * (unsigned)sizeof(uint16_t));
#endif
    return 1;
}
#endif

#endif /* VITA_NEAR_SUBMIT_TRIM */
