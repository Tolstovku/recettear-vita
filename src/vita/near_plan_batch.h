#pragma once
/* VITA_NEAR_JOBS: draw_batch_commit_clipped_prepared() for a draw whose vertex
 * array is still being written by a vertex job.  Same validation, capacity
 * rules, triangle order, indices and clipped bytes; the inside test uses the
 * plan's mask and the crossing triangles' vertices are prepared locally, so
 * the (uncached, not yet filled) chunk is never read.  Keep it in step with
 * near_submit_trim.h. */
#include "near_jobs.h"
#include "near_submit_trim.h"
static inline int draw_batch_commit_clipped_planned(draw_batch *b,
        const draw_batch_key *key, const near_jobs_plan *np,
        const surface_prep_in *in,
        const uint16_t *indices, unsigned vertex_count, unsigned index_count)
{
    if (!b || !key || !np || !np->valid || !in || !in->uv || !in->world ||
        (unsigned)np->count != vertex_count || !indices || !b->vertices || !b->indices ||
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
        int state = near_jobs_tri_state(np->mask, (uint16_t)ia, (uint16_t)ib,
                                        (uint16_t)ic);
        if (state == NEAR_JOBS_TRI_INSIDE) {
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
        if (state == NEAR_JOBS_TRI_OUTSIDE) continue; /* surface_clip() == 0 */
        int n = near_jobs_clip_triangle(in, (uint16_t)ia, (uint16_t)ib,
                                        (uint16_t)ic, cut);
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
