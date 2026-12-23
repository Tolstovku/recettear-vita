#pragma once
/* VITA_NEAR_FAST (needs VITA_NEAR_JOBS): cheaper cutting of room
 * draws at the near plane; same vertices, indices, order and draw state.
 *
 * Before, a crossing draw read each index three times from the GPU copy,
 * which is uncached memory, and ran surface_prep() separately for each corner
 * of each crossing triangle, setup and light included.  Now one pass over the
 * mesh's own cached indices (the GPU copy is a memcpy of them) classifies the
 * triangles and lists the crossing corners once each; those are gathered and
 * prepared by one surface_prep() call per block.  surface_prep() handles
 * every vertex on its own, so the bytes are those of the single calls.
 *
 * The state belongs to the draw being cut and is rebuilt for each; nothing
 * is kept between draws.  Main thread only.  Included by room.c after
 * near_plan_batch.h. */
#include "near_jobs.h"
#include "draw_batch.h"

#define NEAR_FAST_TRIS 8192     /* triangles of one draw */
#ifndef NEAR_FAST_CORNERS
#define NEAR_FAST_CORNERS 768   /* different corners of its crossing triangles */
#endif
#define NEAR_FAST_BLOCK 64      /* corners prepared per call */

typedef struct near_fast {
    int corners, cross;
    int prepared;
    uint8_t state[NEAR_FAST_TRIS];              /* NEAR_JOBS_TRI_* */
    uint16_t vertex[NEAR_FAST_CORNERS];         /* corner -> mesh vertex */
    uint16_t tri[NEAR_FAST_CORNERS][3];         /* crossing triangle -> corners */
    uint32_t seen[NEAR_JOBS_MASK_WORDS];
    uint16_t slot[NEAR_JOBS_MAX_VERTS];         /* vertex -> corner, where seen */
    surface_vertex out[NEAR_FAST_CORNERS];
} near_fast;

/* Same counts and return value as near_jobs_plan_triangles().  *usable = 0
 * when the draw is too large for the lists: cut it the old way. */
static inline int near_fast_scan(near_fast *f, const near_jobs_plan *plan,
                                 const uint16_t *indices, int index_count,
                                 near_jobs_tri_counts *out, int *usable)
{
    *usable = 0;
    memset(out, 0, sizeof *out);
    if (!plan->valid || !indices || index_count < 0) return -1;
    const unsigned count = (unsigned)plan->count;
    const uint32_t *mask = plan->mask;
    int fits = index_count / 3 <= NEAR_FAST_TRIS;
    int tris = 0, inside = 0, outside = 0, cross = 0, corners = 0;
    memset(f->seen, 0, (size_t)((count + 31u) >> 5) * sizeof f->seen[0]);
    for (int i = 0; i + 2 < index_count; i += 3, tris++) {
        const unsigned v[3] = {indices[i], indices[i + 1], indices[i + 2]};
        if (v[0] >= count || v[1] >= count || v[2] >= count) return -1;
        const unsigned in = (mask[v[0] >> 5] >> (v[0] & 31) & 1u) +
                            (mask[v[1] >> 5] >> (v[1] & 31) & 1u) +
                            (mask[v[2] >> 5] >> (v[2] & 31) & 1u);
        int state = NEAR_JOBS_TRI_CROSS;
        if (in == 3) { state = NEAR_JOBS_TRI_INSIDE; inside++; }
        else if (in == 0) { state = NEAR_JOBS_TRI_OUTSIDE; outside++; }
        else {
            if (cross >= NEAR_FAST_CORNERS || corners > NEAR_FAST_CORNERS - 3) fits = 0;
            if (fits)
                for (int k = 0; k < 3; k++) {
                    const uint32_t bit = 1u << (v[k] & 31);
                    if (!(f->seen[v[k] >> 5] & bit)) {
                        f->seen[v[k] >> 5] |= bit;
                        f->slot[v[k]] = (uint16_t)corners;
                        f->vertex[corners++] = (uint16_t)v[k];
                    }
                    f->tri[cross][k] = f->slot[v[k]];
                }
            cross++;
        }
        if (fits) f->state[tris] = (uint8_t)state;
    }
    out->total = tris;
    out->inside = inside;
    out->outside = outside;
    out->crossing = cross;
    f->corners = corners;
    f->cross = cross;
    f->prepared = 0;
    *usable = fits;
    return 0;
}

static inline void near_fast_prepare(near_fast *f, const surface_prep_in *in)
{
    if (f->prepared) return;
    f->prepared = 1;
    for (int base = 0; base < f->corners; base += NEAR_FAST_BLOCK) {
        mesh_vertex v[NEAR_FAST_BLOCK];
        surface_uv uv[NEAR_FAST_BLOCK];
        int n = f->corners - base;
        if (n > NEAR_FAST_BLOCK) n = NEAR_FAST_BLOCK;
        for (int i = 0; i < n; i++) {
            const int k = f->vertex[base + i];
            v[i] = in->vertices[k];
            uv[i] = surface_prep_uv(in, k);
        }
        surface_prep_in block = *in;
        block.vertices = v;
        block.uv = uv;
        block.uv_stride = sizeof uv[0];
        block.count = n;
        (void)surface_prep(&block, f->out + base);
    }
}

/* near_jobs_split_optimized() on the lists; `indices` is only passed on. */
static inline int near_fast_split(near_fast *f, const near_jobs_plan *plan,
                                  const surface_vertex *full_out,
                                  const uint16_t *indices, int index_count,
                                  const surface_prep_in *in,
                                  const near_jobs_sink *sink,
                                  near_jobs_cross_stats *st)
{
    memset(st, 0, sizeof *st);
    if (!plan || !plan->valid || !full_out || !indices || !in || !in->uv ||
        !in->world || !sink || !sink->draw_indexed || !sink->draw_poly)
        return -1;
    near_fast_prepare(f, in);
    int start = 0, cross = 0;
    for (int i = 0, t = 0; i + 2 < index_count; i += 3, t++) {
        const int state = f->state[t];
        if (state == NEAR_JOBS_TRI_INSIDE) { st->inside_tris++; continue; }
        if (state == NEAR_JOBS_TRI_OUTSIDE) st->outside_tris++;
        else st->crossing_tris++;
        if (i > start) {
            if (sink->draw_indexed(sink->user, full_out, indices, start, i - start) < 0)
                return -1;
            st->inside_runs++;
            st->emitted_vertices += i - start;
        }
        start = i + 3;
        if (state == NEAR_JOBS_TRI_OUTSIDE) continue;
        surface_vertex cut[4];
        const int n = surface_clip(f->out, f->tri[cross++], cut);
        st->prepared_vertices += 3;
        if (n < 3) continue;
        st->clipped_polys++;
        st->clipped_vertices += n == 4 ? 4 : 3;
        if (sink->draw_poly(sink->user, cut, n) < 0) return -1;
        st->emitted_vertices += n == 4 ? 6 : 3;
    }
    if (start < index_count) {
        if (sink->draw_indexed(sink->user, full_out, indices, start, index_count - start) < 0)
            return -1;
        st->inside_runs++;
        st->emitted_vertices += index_count - start;
    }
    return 0;
}

/* draw_batch_commit_clipped_planned() on the lists: same checks, writes and
 * results.  `indices` are the mesh's cached indices the scan has checked. */
static inline int near_fast_commit(draw_batch *b, const draw_batch_key *key,
                                   near_fast *f, const near_jobs_plan *np,
                                   const surface_prep_in *in,
                                   const uint16_t *indices,
                                   unsigned vertex_count, unsigned index_count)
{
    if (!b || !key || !np || !np->valid || !in || !in->uv || !in->world ||
        (unsigned)np->count != vertex_count || !indices || !b->vertices || !b->indices ||
        !b->vertex_bytes || vertex_count == 0 || index_count < 3 ||
        (index_count % 3) != 0 || b->vertex_bytes != sizeof(surface_vertex) ||
        vertex_count > DRAW_BATCH_MAX_VERTICES ||
        index_count > DRAW_BATCH_MAX_INDICES)
        return -1;
    if (b->failed) return -1;
    const unsigned base = b->active ? b->vertex_count : 0u;
    if (b->active && !draw_batch_key_equal(&b->key, key)) return -1;
    if (base > 65535u || vertex_count > 65535u - base ||
        base > b->chunk_vertex_cap ||
        vertex_count > b->chunk_vertex_cap - base)
        return 2;
    const unsigned old_indices = b->index_count;
    if (b->active && b->linear) {
        for (unsigned i = 0; i < old_indices; ++i)
            b->indices[i] = (uint16_t)i;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
        draw_batch_note_index_write(b, old_indices * (unsigned)sizeof(uint16_t));
#endif
        b->linear = 0;
    }
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    if (b->active && b->source_backed) {
        memcpy(b->indices, b->source_indices,
               (size_t)b->index_count * sizeof(uint16_t));
        draw_batch_note_index_write(b, b->index_count * (unsigned)sizeof(uint16_t));
        b->source_backed = 0;
        b->source_indices = NULL;
        b->source_vertex_count = b->source_index_count = 0;
        b->linear = 0;
    }
#endif
    near_fast_prepare(f, in);
    uint16_t *const dst = b->indices;
    const unsigned index_cap = b->chunk_index_cap, vertex_cap = b->chunk_vertex_cap;
    unsigned dst_off = old_indices;
    unsigned clip_vertex = base + vertex_count;
    surface_vertex *clip_dst = (surface_vertex *)b->vertices + clip_vertex;
    unsigned clipped_tris = 0;
    int cross = 0;
    for (unsigned i = 0, t = 0; i < index_count; i += 3, t++) {
        const int state = f->state[t];
        if (state == NEAR_JOBS_TRI_INSIDE) {
            if (dst_off + 3u > index_cap) goto spill;
            dst[dst_off + 0] = (uint16_t)(base + indices[i]);
            dst[dst_off + 1] = (uint16_t)(base + indices[i + 1]);
            dst[dst_off + 2] = (uint16_t)(base + indices[i + 2]);
            dst_off += 3u;
            continue;
        }
        clipped_tris++;
        if (state == NEAR_JOBS_TRI_OUTSIDE) continue;
        surface_vertex cut[4];
        const int n = surface_clip(f->out, f->tri[cross++], cut);
        if (n < 3) continue;
        const unsigned need_i = n == 4 ? 6u : 3u;
        const unsigned need_v = n == 4 ? 4u : 3u;
        if (dst_off + need_i > index_cap || clip_vertex + need_v > vertex_cap ||
            clip_vertex > 65535u || need_v > 65535u - clip_vertex)
            goto spill;
        memcpy(clip_dst, cut, (size_t)need_v * sizeof *clip_dst);
        dst[dst_off + 0] = (uint16_t)clip_vertex;
        dst[dst_off + 1] = (uint16_t)(clip_vertex + 1u);
        dst[dst_off + 2] = (uint16_t)(clip_vertex + 2u);
        if (n == 4) {
            dst[dst_off + 3] = (uint16_t)clip_vertex;
            dst[dst_off + 4] = (uint16_t)(clip_vertex + 2u);
            dst[dst_off + 5] = (uint16_t)(clip_vertex + 3u);
        }
        dst_off += need_i;
        clip_vertex += need_v;
        clip_dst += need_v;
    }
    const unsigned new_indices = dst_off - old_indices;
    if (!new_indices) return 3;
    if (!b->active) {
        b->key = *key;
        b->active = 1;
    }
    b->linear = 0;
    b->vertex_count = clip_vertex;
    b->index_count = dst_off;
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
spill:
    b->session_clip_spills++;
    b->total_clip_spills++;
    return 2;
}
