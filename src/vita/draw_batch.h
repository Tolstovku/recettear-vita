/*
 * draw_batch.h — ordered batching of adjacent identical-state
 * room stage draws (VITA_STAGE_BATCH).
 *
 * Host-testable core with no GXM/libvita2d dependency.  room.c supplies the
 * real GXM operations and GPU-visible allocation through draw_batch_backend.
 *
 * Contract:
 *  - Only complete, unclipped triangle-list draws whose index format is U16
 *    and whose vertex stream is the self-contained surface_vp layout (no
 *    uniforms) take part.  draw_surface() keeps near clipping, fast-opaque
 *    GPU draws, untextured draws and all non-stage draws on the stock path,
 *    flushing a pending batch first so draw order never changes.
 *  - A batch merges only consecutive draws with an identical opaque key:
 *    full 16-byte SceGxmTexture, vertex/fragment program, uniforms, cull,
 *    depth test/write, blend, primitive and index format.
 *  - The caller allocates one GPU-visible chunk for the batch (directly from
 *    its prep owner bank or live surface pool), runs its unchanged
 *    surface_prep straight into the chunk, and remaps only the indices by
 *    the draw's vertex offset on commit.  Vertices are never copied again or
 *    modified.  At flush one state + stream + draw emits the exact ordered
 *    triangle stream, in place of the run of draws.
 *  - If every draw's indices are the exact 0..count-1 linear run (the mesh
 *    builder's duplicated-vertex submesh layout) with index_count ==
 *    vertex_count, the combined batch is also linear, so no index buffer is
 *    written at all: flush draws the shared linear index table with
 *    index_count == vertex_count.  When a non-linear (or just a linear draw
 *    with index_count != vertex_count) same-state draw follows a pending
 *    linear run inside chunk capacity, the prior linear indices are
 *    materialized into the chunk index area and the new draw is remapped
 *    after them, so the whole state run still merges into one draw.  A draw
 *    with an invalid non-linear index still rejects the commit without
 *    touching the pending linear batch (caller flushes it and draws stock).
 *  - Capacity is bounded (DRAW_BATCH_MAX_VERTICES / INDICES).  The chunk
 *    starts with a bounded slack factor over the first draw so adjacent
 *    same-state draws coalesce without unbounded memory; if a later draw
 *    does not fit or changes state, the chunk flushes and a new one starts.
 *    A single draw larger than the cap is left to the caller's stock path.
 *  - The bounded slack is only a reservation.  At flush/abandon the unused
 *    tail (and, for linear shared-index batches, the whole index area) is
 *    returned to the owner pool through backend->trim after compacting any
 *    used chunk indices before submission.  The referenced prefix stays
 *    allocated unchanged for the GPU until the frame pool resets; no GPU
 *    memory is freed, unmapped or reused early.
 *  - Allocation failure at chunk start returns -1 without touching the pooled
 *    state; the caller draws that item through its stock per-draw path (live)
 *    or lets the prepared frame fall back to the live path (recording).
 *  - VITA_BATCH_INDEX_TRIM: a standalone non-linear first draw
 *    is validated and referenced from the caller's index pointer instead of
 *    being copied into the chunk.  The caller must keep that index buffer
 *    valid until the batch flushes, a same-key draw appends (which copies it
 *    into the chunk first), or the session ends; room.c's frame geometry and
 *    persistent-cache index buffers live at least for the whole stage pass,
 *    and the host tests hold them for the session lifetime.  At flush the
 *    whole unused index reservation is returned to the pool; the kept vertex
 *    prefix remains mapped/allocated exactly as before.
 *  - High-water byte/peak counters (per session and per live/recording mode)
 *    and allocation/flush/trim error counters are maintained in draw_batch.
 *  - OFF: this header expands to nothing.
 */
#ifndef OPENRECET_VITA_DRAW_BATCH_H
#define OPENRECET_VITA_DRAW_BATCH_H

#if defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH

#include <stdint.h>
#include <string.h>

#ifndef DRAW_BATCH_MAX_VERTICES
#define DRAW_BATCH_MAX_VERTICES 8192u
#endif
#ifndef DRAW_BATCH_MAX_INDICES
#define DRAW_BATCH_MAX_INDICES 16384u
#endif

#define DRAW_BATCH_CULL_NONE 0u
#define DRAW_BATCH_PRIMITIVE_TRIANGLES 0
#define DRAW_BATCH_INDEX_FORMAT_U16 0

enum {
    DRAW_BATCH_DIRECT = 0,   /* not mergeable: caller runs the stock path */
    DRAW_BATCH_START = 1,    /* no pending batch: open a new chunk */
    DRAW_BATCH_APPEND = 2,   /* compatible: stage at current end */
    DRAW_BATCH_REPLACE = 3   /* flush pending, then start a new batch */
};

typedef struct {
    uint8_t texture[16];            /* full SceGxmTexture bytes */
    const void *vertex_program;
    const void *fragment_program;
    const void *uniforms;           /* NULL for surface_vp (no uniforms) */
    const void *target;             /* render target / clip identity */
    uint32_t cull;
    uint32_t depth_test;
    uint32_t depth_write;
    uint32_t blend;
    int32_t primitive;
    int32_t index_format;
} draw_batch_key;

typedef struct {
    int (*set_texture)(void *user, const uint8_t texture[16]);
    void (*set_vp)(void *user, const void *vertex_program);
    void (*set_fp)(void *user, const void *fragment_program);
    void (*set_cull)(void *user, uint32_t cull);
    int (*set_stream)(void *user, const void *vertices);
    int (*draw)(void *user, const void *indices, unsigned count);
    void (*restore)(void *user);
    void *(*alloc)(void *user, unsigned bytes);
    /* Optional: shrink the current chunk allocation to its first keep_bytes
     * and return the bytes actually released (0 if unsupported or not the
     * top allocation).  The kept prefix remains allocated and unchanged. */
    unsigned (*trim)(void *user, void *block, unsigned old_bytes,
                     unsigned keep_bytes);
    void *user;
} draw_batch_backend;

typedef struct {
    int scope;                      /* draw_stage_pass session active */
    int active;                     /* a committed pending batch exists */
    int failed;                     /* a flush failed in this session */
    uint32_t logical_cull;          /* current draw_mesh cull mode */
    int touched;                    /* draw_mesh changed cull in this session */

    draw_batch_key key;
    void *vertices;                 /* current GPU-visible chunk base */
    uint16_t *indices;              /* current chunk index base */
    const uint16_t *linear_indices; /* session's 0..65535 linear table */
    int linear;                     /* pending batch uses linear_indices */
    unsigned vertex_bytes;
    unsigned chunk_vertex_cap, chunk_index_cap;
    unsigned vertex_count, index_count;
    unsigned pending_draws;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    /* Pending single non-linear draw still referenced from the
     * caller's validated index pointer instead of a chunk copy.  Any
     * append materializes it first; flush may use it directly and release
     * the whole unused index area. */
    int source_backed;
    const uint16_t *source_indices;
    unsigned source_vertex_count;
    unsigned source_index_count;
    uint64_t session_index_bytes_written, total_index_bytes_written;
    uint64_t session_source_index_draws, total_source_index_draws;
    uint64_t session_source_index_bytes, total_source_index_bytes;
#endif

    int recording;                  /* session is prep recording (stats) */
    int staged;                     /* 0 none, 1 known extent, -1 unknown */
    unsigned chunk_bytes;           /* aligned bytes requested for chunk */
    unsigned staged_vertex_end;     /* staged draw vertex end (exclusive) */

    uint64_t session_logical_draws, session_physical_draws;
    uint64_t session_saved_draws, session_flushes, session_fallbacks;
    uint64_t session_errors;
    uint64_t total_logical_draws, total_physical_draws;
    uint64_t total_saved_draws, total_flushes, total_fallbacks;
    uint64_t total_errors;
    uint64_t session_chunk_allocs, total_chunk_allocs;
    uint64_t session_chunk_alloc_fail, total_chunk_alloc_fail;
    uint64_t session_fallback_alloc_fail, total_fallback_alloc_fail;
    uint64_t session_surface_errors, total_surface_errors;
    uint64_t session_trim_fail, total_trim_fail;
    uint64_t session_bytes_allocated, total_bytes_allocated;
    uint64_t session_reclaimed_bytes, total_reclaimed_bytes;
    uint64_t session_outstanding_bytes;
    uint64_t session_peak_chunk_bytes, total_peak_chunk_bytes;
    uint64_t session_peak_outstanding_bytes, total_peak_outstanding_bytes;
    uint64_t peak_chunk_bytes_live, peak_chunk_bytes_record;
    uint64_t peak_outstanding_bytes_live, peak_outstanding_bytes_record;
    uint64_t total_sessions_live, total_sessions_record;
    /* Near-plane clipped draws merged into the ordered stage batch
     * (VITA_NEAR_SUBMIT_TRIM path). */
    uint64_t session_clipped_draws, total_clipped_draws;
    uint64_t session_clipped_vertices, total_clipped_vertices;
    uint64_t session_clipped_indices, total_clipped_indices;
    uint64_t session_clipped_triangles, total_clipped_triangles;
    uint64_t session_clip_spills, total_clip_spills;
    uint64_t session_clip_invalid, total_clip_invalid;
} draw_batch;

static inline int draw_batch_key_equal(const draw_batch_key *a,
                                       const draw_batch_key *b)
{
    return memcmp(a->texture, b->texture, sizeof a->texture) == 0 &&
           a->vertex_program == b->vertex_program &&
           a->fragment_program == b->fragment_program &&
           a->uniforms == b->uniforms &&
           a->target == b->target &&
           a->cull == b->cull &&
           a->depth_test == b->depth_test &&
           a->depth_write == b->depth_write &&
           a->blend == b->blend &&
           a->primitive == b->primitive &&
           a->index_format == b->index_format;
}

static inline void draw_batch_key_make(draw_batch_key *k,
                                       const void *texture16,
                                       const void *vp, const void *fp,
                                       uint32_t cull, uint32_t depth_test,
                                       uint32_t depth_write, uint32_t blend)
{
    memset(k, 0, sizeof *k);
    if (texture16) memcpy(k->texture, texture16, sizeof k->texture);
    k->vertex_program = vp;
    k->fragment_program = fp;
    k->uniforms = (const void *)(uintptr_t)0;
    k->target = (const void *)(uintptr_t)0;
    k->cull = cull;
    k->depth_test = depth_test;
    k->depth_write = depth_write;
    k->blend = blend;
    k->primitive = DRAW_BATCH_PRIMITIVE_TRIANGLES;
    k->index_format = DRAW_BATCH_INDEX_FORMAT_U16;
}

/* Session begin resets pending state and per-session counters while keeping
 * cumulative lifetime counters and per-mode high-water marks. */
static inline void draw_batch_session_begin_mode(draw_batch *b,
                                                 const uint16_t *linear_indices,
                                                 int recording)
{
    uint64_t tl = b->total_logical_draws, tp = b->total_physical_draws;
    uint64_t ts = b->total_saved_draws, tf = b->total_flushes;
    uint64_t tfb = b->total_fallbacks, te = b->total_errors;
    uint64_t tca = b->total_chunk_allocs, tcaf = b->total_chunk_alloc_fail;
    uint64_t tfaf = b->total_fallback_alloc_fail, tse = b->total_surface_errors;
    uint64_t ttf = b->total_trim_fail, tba = b->total_bytes_allocated;
    uint64_t trb = b->total_reclaimed_bytes, tpcc = b->total_peak_chunk_bytes;
    uint64_t tpoc = b->total_peak_outstanding_bytes;
    uint64_t pcl = b->peak_chunk_bytes_live, pcr = b->peak_chunk_bytes_record;
    uint64_t pol = b->peak_outstanding_bytes_live;
    uint64_t por = b->peak_outstanding_bytes_record;
    uint64_t tsl = b->total_sessions_live, tsr = b->total_sessions_record;
    uint64_t tcd = b->total_clipped_draws, tcv = b->total_clipped_vertices;
    uint64_t tci = b->total_clipped_indices, tcs = b->total_clip_spills;
    uint64_t tct = b->total_clipped_triangles;
    uint64_t tci_bad = b->total_clip_invalid;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    uint64_t ttiw = b->total_index_bytes_written;
    uint64_t ttsid = b->total_source_index_draws;
    uint64_t ttsib = b->total_source_index_bytes;
#endif
    memset(b, 0, sizeof *b);
    b->total_logical_draws = tl;
    b->total_physical_draws = tp;
    b->total_saved_draws = ts;
    b->total_flushes = tf;
    b->total_fallbacks = tfb;
    b->total_errors = te;
    b->total_chunk_allocs = tca;
    b->total_chunk_alloc_fail = tcaf;
    b->total_fallback_alloc_fail = tfaf;
    b->total_surface_errors = tse;
    b->total_trim_fail = ttf;
    b->total_bytes_allocated = tba;
    b->total_reclaimed_bytes = trb;
    b->total_peak_chunk_bytes = tpcc;
    b->total_peak_outstanding_bytes = tpoc;
    b->peak_chunk_bytes_live = pcl;
    b->peak_chunk_bytes_record = pcr;
    b->peak_outstanding_bytes_live = pol;
    b->peak_outstanding_bytes_record = por;
    b->total_sessions_live = tsl;
    b->total_sessions_record = tsr;
    b->total_clipped_draws = tcd;
    b->total_clipped_vertices = tcv;
    b->total_clipped_indices = tci;
    b->total_clipped_triangles = tct;
    b->total_clip_spills = tcs;
    b->total_clip_invalid = tci_bad;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    b->total_index_bytes_written = ttiw;
    b->total_source_index_draws = ttsid;
    b->total_source_index_bytes = ttsib;
#endif
    b->scope = 1;
    b->logical_cull = DRAW_BATCH_CULL_NONE;
    b->linear_indices = linear_indices;
    b->recording = recording ? 1 : 0;
    if (b->recording) b->total_sessions_record++;
    else b->total_sessions_live++;
}

static inline void draw_batch_session_begin(draw_batch *b,
                                            const uint16_t *linear_indices)
{
    draw_batch_session_begin_mode(b, linear_indices, 0);
}

static inline void draw_batch_peak_chunk(draw_batch *b, uint64_t bytes)
{
    if (bytes > b->session_peak_chunk_bytes) b->session_peak_chunk_bytes = bytes;
    if (bytes > b->total_peak_chunk_bytes) b->total_peak_chunk_bytes = bytes;
    if (b->recording) {
        if (bytes > b->peak_chunk_bytes_record) b->peak_chunk_bytes_record = bytes;
    } else {
        if (bytes > b->peak_chunk_bytes_live) b->peak_chunk_bytes_live = bytes;
    }
}

static inline void draw_batch_peak_outstanding(draw_batch *b)
{
    uint64_t bytes = b->session_outstanding_bytes;
    if (bytes > b->session_peak_outstanding_bytes)
        b->session_peak_outstanding_bytes = bytes;
    if (bytes > b->total_peak_outstanding_bytes)
        b->total_peak_outstanding_bytes = bytes;
    if (b->recording) {
        if (bytes > b->peak_outstanding_bytes_record)
            b->peak_outstanding_bytes_record = bytes;
    } else {
        if (bytes > b->peak_outstanding_bytes_live)
            b->peak_outstanding_bytes_live = bytes;
    }
}

static inline void draw_batch_note_surface_error(draw_batch *b)
{
    if (!b) return;
    b->session_surface_errors++;
    b->total_surface_errors++;
}

static inline void draw_batch_note_fallback_alloc_fail(draw_batch *b)
{
    if (!b) return;
    b->session_fallback_alloc_fail++;
    b->total_fallback_alloc_fail++;
}

static inline void draw_batch_note_cull(draw_batch *b, uint32_t cull)
{
    b->logical_cull = cull;
    b->touched = 1;
}
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
static inline void draw_batch_note_index_write(draw_batch *b, unsigned bytes)
{
    if (!b || !bytes) return;
    b->session_index_bytes_written += bytes;
    b->total_index_bytes_written += bytes;
}
#endif

static inline int draw_batch_plan(const draw_batch *b,
                                  const draw_batch_key *key,
                                  unsigned vertex_count,
                                  unsigned index_count)
{
    if (!vertex_count || !index_count || index_count < 3 || (index_count % 3) != 0)
        return DRAW_BATCH_DIRECT;
    if (vertex_count > DRAW_BATCH_MAX_VERTICES ||
        index_count > DRAW_BATCH_MAX_INDICES || vertex_count > 65535u)
        return DRAW_BATCH_DIRECT;
    if (!b->active)
        return DRAW_BATCH_START;
    if (!draw_batch_key_equal(&b->key, key) ||
        vertex_count > b->chunk_vertex_cap - b->vertex_count ||
        index_count > b->chunk_index_cap - b->index_count)
        return DRAW_BATCH_REPLACE;
    return DRAW_BATCH_APPEND;
}

/* Open a fresh GPU-visible chunk for a START plan.  Capacity is bounded
 * slack over the first draw so adjacent same-state draws merge; the caller
 * stages vertices directly into draw_batch_stage_vertices().  Returns 0 on
 * success, -1 when allocation failed (caller takes its stock path; no
 * pending state was changed). */
static inline int draw_batch_begin_chunk(draw_batch *b,
                                         const draw_batch_backend *be,
                                         unsigned vertex_bytes,
                                         unsigned vertex_count,
                                         unsigned index_count)
{
    if (!b || !be || !be->alloc || b->active || b->vertices || b->failed ||
        vertex_count > DRAW_BATCH_MAX_VERTICES ||
        index_count > DRAW_BATCH_MAX_INDICES || !vertex_bytes)
        return -1;
    unsigned cap_v = vertex_count * 4u;
    if (cap_v < vertex_count + 64u) cap_v = vertex_count + 64u;
    if (cap_v > DRAW_BATCH_MAX_VERTICES) cap_v = DRAW_BATCH_MAX_VERTICES;
    unsigned cap_i = index_count * 4u;
    if (cap_i < index_count + 64u) cap_i = index_count + 64u;
    if (cap_i > DRAW_BATCH_MAX_INDICES) cap_i = DRAW_BATCH_MAX_INDICES;
    uint64_t vbytes64 = (uint64_t)cap_v * vertex_bytes;
    vbytes64 = (vbytes64 + 15u) & ~(uint64_t)15u;
    uint64_t total64 = vbytes64 + (uint64_t)cap_i * sizeof(uint16_t);
    if (total64 > (uint64_t)UINT32_MAX - 15u) return -1;
    unsigned vbytes = (unsigned)vbytes64;
    unsigned total_bytes = (unsigned)((total64 + 15u) & ~(uint64_t)15u);
    /* The request is bounded by the vertex/index caps; keep a hard sanity
     * ceiling for arbitrary caller strides too (surface_vertex=80 gives
     * <= 688,128 bytes for the current cap pair). */
#ifndef DRAW_BATCH_MAX_CHUNK_BYTES
#define DRAW_BATCH_MAX_CHUNK_BYTES (4u * 1024u * 1024u)
#endif
    if (total_bytes > DRAW_BATCH_MAX_CHUNK_BYTES) return -1;
    void *block = be->alloc(be->user, total_bytes);
    if (!block) {
        b->session_fallbacks++;
        b->total_fallbacks++;
        b->session_chunk_alloc_fail++;
        b->total_chunk_alloc_fail++;
        return -1;
    }
    memset(&b->key, 0, sizeof b->key);
    b->vertices = block;
    b->indices = (uint16_t *)(void *)((uint8_t *)block + vbytes);
    b->vertex_bytes = vertex_bytes;
    b->chunk_vertex_cap = cap_v;
    b->chunk_index_cap = cap_i;
    b->chunk_bytes = total_bytes;
    b->vertex_count = b->index_count = b->pending_draws = 0;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->active = 0; /* becomes active on the first commit */
    b->session_chunk_allocs++;
    b->total_chunk_allocs++;
    b->session_bytes_allocated += total_bytes;
    b->total_bytes_allocated += total_bytes;
    b->session_outstanding_bytes += total_bytes;
    draw_batch_peak_chunk(b, total_bytes);
    draw_batch_peak_outstanding(b);
    return 0;
}

/* Staging destination for the next draw (offset 0 when no batch pending).
 * The compatibility form has an unknown staged extent so a later direct
 * fallback conservatively retains the whole vertex reservation. */
static inline void *draw_batch_stage_vertices(draw_batch *b)
{
    unsigned base = b->active ? b->vertex_count : 0u;
    b->staged = -1;
    b->staged_vertex_end = 0;
    return (void *)((uint8_t *)b->vertices + (size_t)base * b->vertex_bytes);
}

/* Bounded staging form used by room.c: records the exact vertex extent so
 * flush/abandon can reclaim every byte beyond data a GPU draw can read. */
static inline void *draw_batch_stage_vertices_n(draw_batch *b,
                                                unsigned vertex_count)
{
    unsigned base = b->active ? b->vertex_count : 0u;
    b->staged = 1;
    b->staged_vertex_end = base + vertex_count;
    return (void *)((uint8_t *)b->vertices + (size_t)base * b->vertex_bytes);
}

/* The staged draw is all-outside (no GPU draw will reference its vertices):
 * drop its extent so flush/abandon may reclaim that space immediately. */
static inline void draw_batch_discard_staged(draw_batch *b)
{
    if (b) { b->staged = 0; b->staged_vertex_end = 0; }
}

/* Commit a draw whose caller already wrote its vertices at the slot returned
 * by draw_batch_stage_vertices().  Remaps indices into the chunk with the
 * draw's vertex base.  Returns 0 on success, -1 if not committable (nothing
 * is committed; caller abandons the open chunk or falls back stock). */
static inline int draw_batch_commit_prepared(draw_batch *b,
                                             const draw_batch_key *key,
                                             const uint16_t *indices,
                                             unsigned vertex_count,
                                             unsigned index_count)
{
    if (!vertex_count || !indices || index_count < 3 || (index_count % 3) != 0)
        return -1;
    if (!b->vertices || !b->indices) return -1;
    unsigned base = b->active ? b->vertex_count : 0u;
    if (b->active) {
        if (!draw_batch_key_equal(&b->key, key) ||
            vertex_count > b->chunk_vertex_cap - b->vertex_count ||
            index_count > b->chunk_index_cap - b->index_count)
            return -1;
    } else {
        if (vertex_count > b->chunk_vertex_cap ||
            index_count > b->chunk_index_cap || vertex_count > 65535u)
            return -1;
    }
    if (base > 65535u || vertex_count > 65535u - base)
        return -1;
    int is_linear = 0;
    if (index_count == vertex_count && b->linear_indices) {
        /* The linear-index table is 0,1,2,... so an exact byte match proves
         * the draw indices are the sequential local run without a scalar
         * scan; the libc memcmp is vectorised on both host and Vita. */
        is_linear = memcmp(indices, b->linear_indices,
                           (size_t)index_count * sizeof(uint16_t)) == 0;
    }
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    if (b->active && b->source_backed) {
        /* A later same-key draw needs the pending draw's indices inside the
         * chunk.  Materialize the validated caller indices unchanged at
         * offset 0 (the old batch base is always 0) before appending. */
        memcpy(b->indices, b->source_indices,
               (size_t)b->index_count * sizeof(uint16_t));
        draw_batch_note_index_write(b,
            b->index_count * (unsigned)sizeof(uint16_t));
        b->source_backed = 0;
        b->source_indices = NULL;
        b->source_vertex_count = b->source_index_count = 0;
        b->linear = 0;
    }
    int source_backed_new = 0;
    if (!b->active && !is_linear) {
        /* Validate exactly as the stock remap loop would.  A valid
         * non-linear single draw is left referenced from the caller's
         * index pointer with no chunk index writes. */
        for (unsigned i = 0; i < index_count; ++i)
            if (indices[i] >= vertex_count)
                return -1;
        source_backed_new = 1;
    }
    int materialize_linear = b->active && b->linear && !is_linear;
    if (materialize_linear) {
        for (unsigned i = 0; i < index_count; ++i) {
            unsigned idx = indices[i];
            if (idx >= vertex_count || base + idx > 65535u)
                return -1;
        }
        for (unsigned i = 0; i < b->index_count; ++i)
            b->indices[i] = (uint16_t)i;
        draw_batch_note_index_write(b,
            b->index_count * (unsigned)sizeof(uint16_t));
    }
    uint16_t *dst = b->indices + b->index_count;
    if (!source_backed_new &&
        (materialize_linear || !(is_linear && (b->linear || !b->active)))) {
        if (is_linear) {
            for (unsigned i = 0; i < vertex_count; ++i)
                dst[i] = (uint16_t)(i + base);
            draw_batch_note_index_write(b,
                vertex_count * (unsigned)sizeof(uint16_t));
        } else {
            for (unsigned i = 0; i < index_count; ++i) {
                unsigned idx = indices[i];
                if (!materialize_linear && (idx >= vertex_count || base + idx > 65535u)) {
                    draw_batch_note_index_write(b,
                        i * (unsigned)sizeof(uint16_t));
                    return -1;
                }
                dst[i] = (uint16_t)(indices[i] + base);
            }
            draw_batch_note_index_write(b,
                index_count * (unsigned)sizeof(uint16_t));
        }
        if (materialize_linear) b->linear = 0;
    }
    if (!b->active) {
        b->key = *key;
        b->linear = is_linear;
        b->active = 1;
        if (source_backed_new) {
            b->source_backed = 1;
            b->source_indices = indices;
            b->source_vertex_count = vertex_count;
            b->source_index_count = index_count;
        }
    }
#else
    int materialize_linear = b->active && b->linear && !is_linear;
    if (materialize_linear) {
        /* A linear pending batch has no indices in its buffer yet.  Before
         * appending a non-linear same-state draw, validate that draw first
         * (so a failure leaves the linear batch untouched), then write the
         * previous 0..index_count-1 run into the chunk index area and remap
         * the new draw after it.  The plan/commit capacity checks already
         * proved old index_count + index_count fits. */
        for (unsigned i = 0; i < index_count; ++i) {
            unsigned idx = indices[i];
            if (idx >= vertex_count || base + idx > 65535u)
                return -1;
        }
        for (unsigned i = 0; i < b->index_count; ++i)
            b->indices[i] = (uint16_t)i;
    }
    uint16_t *dst = b->indices + b->index_count;
    if (materialize_linear || !(is_linear && (b->linear || !b->active))) {
        /* Non-linear combine (or linear draw appended to a non-linear
         * batch): remap into the chunk index area. */
        if (is_linear) {
            for (unsigned i = 0; i < vertex_count; ++i)
                dst[i] = (uint16_t)(i + base);
        } else {
            for (unsigned i = 0; i < index_count; ++i) {
                unsigned idx = indices[i];
                if (!materialize_linear && (idx >= vertex_count || base + idx > 65535u))
                    return -1;
                dst[i] = (uint16_t)(indices[i] + base);
            }
        }
        if (materialize_linear) b->linear = 0;
    }
    if (!b->active) {
        b->key = *key;
        b->linear = is_linear;
        b->active = 1;
    }
#endif
    b->vertex_count += vertex_count;
    b->index_count += index_count;
    b->pending_draws++;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->session_logical_draws++;
    b->total_logical_draws++;
    return 0;
}

/* Shrink the current chunk to the bytes actually referenced.  When chunk
 * indices are used they are compacted (memmove, before submission) right
 * after the kept vertex prefix; the kept prefix stays allocated for the GPU
 * and only the tail after it is returned to the backend. */
static inline void draw_batch_trim_to(draw_batch *b,
                                      const draw_batch_backend *be,
                                      unsigned keep_vertices,
                                      unsigned keep_indices,
                                      int chunk_indices)
{
    if (!b || !b->vertices || !b->chunk_bytes) return;
    if (keep_vertices > b->chunk_vertex_cap) keep_vertices = b->chunk_vertex_cap;
    if (keep_indices > b->chunk_index_cap) keep_indices = b->chunk_index_cap;
    unsigned vkeep = (keep_vertices * b->vertex_bytes + 15u) & ~15u;
    if (vkeep > b->chunk_bytes) vkeep = b->chunk_bytes;
    unsigned total_keep = vkeep;
    if (chunk_indices) {
        if (be && be->trim) {
            uint16_t *dst = (uint16_t *)(void *)((uint8_t *)b->vertices + vkeep);
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
            if (keep_indices && dst != b->indices) {
                memmove(dst, b->indices,
                        (size_t)keep_indices * sizeof(uint16_t));
                draw_batch_note_index_write(b,
                    keep_indices * (unsigned)sizeof(uint16_t));
            }
#else
            if (keep_indices && dst != b->indices)
                memmove(dst, b->indices,
                        (size_t)keep_indices * sizeof(uint16_t));
#endif
            b->indices = dst;
        }
        total_keep = vkeep + keep_indices * (unsigned)sizeof(uint16_t);
    }
    if (total_keep > b->chunk_bytes) total_keep = b->chunk_bytes;
    unsigned old = b->chunk_bytes;
    if (total_keep < old) {
        unsigned released = 0;
        if (be && be->trim)
            released = be->trim(be->user, b->vertices, old, total_keep);
        if (released > old - total_keep) released = old - total_keep;
        if (!released) {
            b->session_trim_fail++;
            b->total_trim_fail++;
        } else {
            b->session_reclaimed_bytes += released;
            b->total_reclaimed_bytes += released;
            b->session_outstanding_bytes =
                released <= b->session_outstanding_bytes
                    ? b->session_outstanding_bytes - released : 0u;
        }
    }
    b->chunk_bytes = total_keep;
}

/* Drop an open, uncommitted chunk without emitting it.  Used when a draw
 * staged for batching turns out near-clipped/inside-zero or has an invalid
 * index list and the caller executes it directly.  Returns the unused tail
 * (all bytes after the staged direct draw's vertex prefix) to the pool; the
 * referenced prefix remains allocated. */
static inline void draw_batch_abandon_chunk(draw_batch *b,
                                            const draw_batch_backend *be)
{
    if (!b || b->active) return; /* committed draws are never silently dropped */
    if (b->vertices) {
        if (b->staged < 0) {
            /* Unknown staged extent from the compatibility API: keep the
             * whole reservation mapped rather than risk releasing bytes a
             * direct draw may still read. */
        } else {
            unsigned keep_v = b->staged > 0 ? b->staged_vertex_end : 0u;
            draw_batch_trim_to(b, be, keep_v, 0u, 0);
        }
    }
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->vertices = NULL;
    b->indices = NULL;
    b->chunk_bytes = 0;
    b->chunk_vertex_cap = b->chunk_index_cap = 0;
    b->vertex_count = b->index_count = b->pending_draws = 0;
}

static inline void draw_batch_clear_pending(draw_batch *b)
{
    b->active = 0;
    b->linear = 0;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    b->source_backed = 0;
    b->source_indices = NULL;
    b->source_vertex_count = b->source_index_count = 0;
#endif
    b->vertices = NULL;
    b->indices = NULL;
    b->chunk_bytes = 0;
    b->staged = 0;
    b->staged_vertex_end = 0;
    b->chunk_vertex_cap = b->chunk_index_cap = 0;
    b->vertex_count = b->index_count = b->pending_draws = 0;
    memset(&b->key, 0, sizeof b->key);
}

static inline int draw_batch_emit_state(const draw_batch *b,
                                        const draw_batch_backend *be)
{
    if (be->set_cull &&
        (b->touched || b->key.cull != DRAW_BATCH_CULL_NONE))
        be->set_cull(be->user, b->key.cull);
    if (be->set_texture(be->user, b->key.texture) < 0)
        return -1;
    be->set_vp(be->user, b->key.vertex_program);
    be->set_fp(be->user, b->key.fragment_program);
    return 0;
}

/* Emit the committed batch as one state + stream + draw.  No allocation or
 * vertex copy occurs here: the chunk already holds the ordered vertices and
 * rebased indices. */
static inline int draw_batch_flush_pending(draw_batch *b,
                                           const draw_batch_backend *be)
{
    if (!b || !be || !b->active) return 0;
    if (b->failed) { draw_batch_clear_pending(b); return -1; }
    int rc = 0;
    unsigned draws = b->pending_draws;
    /* Reclaim unused capacity before submission.  Any staged direct draw
     * after the committed vertices is still referenced by the caller's
     * upcoming direct draw, so retain through its extent as well. */
    unsigned keep_v = b->vertex_count;
    if (b->staged > 0 && b->staged_vertex_end > keep_v)
        keep_v = b->staged_vertex_end;
    else if (b->staged < 0)
        keep_v = b->chunk_vertex_cap;
    int chunk_indices = !(b->linear && b->linear_indices);
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
    int use_source = b->source_backed && b->pending_draws == 1;
    if (use_source) chunk_indices = 0;
    draw_batch_trim_to(b, be, keep_v, use_source ? 0u : b->index_count,
                       chunk_indices ? 1 : 0);
#else
    draw_batch_trim_to(b, be, keep_v, b->index_count,
                       chunk_indices ? 1 : 0);
#endif
    if (draw_batch_emit_state(b, be) < 0) {
        rc = -1;
    } else if (be->set_stream(be->user, b->vertices) < 0 ||
               be->draw(be->user,
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
                        use_source ? (const void *)b->source_indices :
#endif
                        b->linear && b->linear_indices
                            ? (const void *)b->linear_indices
                            : (const void *)b->indices,
                        b->index_count) < 0) {
        be->restore(be->user);
        rc = -1;
    } else {
        be->restore(be->user);
    }
    if (rc < 0) {
        b->failed = 1;
        b->session_errors++;
        b->total_errors++;
    } else {
        b->session_flushes++;
        b->session_physical_draws++;
        if (draws > 1) b->session_saved_draws += draws - 1;
        b->total_flushes++;
        b->total_physical_draws++;
        if (draws > 1) b->total_saved_draws += draws - 1;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
        if (use_source) {
            uint64_t ib = (uint64_t)b->index_count * sizeof(uint16_t);
            b->session_source_index_draws++;
            b->total_source_index_draws++;
            b->session_source_index_bytes += ib;
            b->total_source_index_bytes += ib;
        }
#endif
    }
    draw_batch_clear_pending(b);
    return rc;
}

/* Flush pending draws, then make the actual GXM state match the current
 * logical cull mode before a stock direct draw/state sequence runs. */
static inline int draw_batch_before_direct(draw_batch *b,
                                           const draw_batch_backend *be)
{
    if (!b || !b->scope) return 0;
    if (b->failed) return -1;
    int rc = draw_batch_flush_pending(b, be);
    if (rc < 0) return rc;
    if (b->touched && be && be->set_cull)
        be->set_cull(be->user, b->logical_cull);
    return 0;
}

/* Close the stage-pass session: flush the final batch and restore the stock
 * end-of-draw_mesh cull state (NONE) when any cull change was suppressed. */
static inline int draw_batch_session_end(draw_batch *b,
                                         const draw_batch_backend *be)
{
    if (!b || !b->scope) return 0;
    int rc = 0;
    if (b->failed) rc = -1;
    if (b->active) {
        rc = draw_batch_flush_pending(b, be);
        if (rc < 0) b->failed = 1;
    }
    if (b->touched && be && be->set_cull)
        be->set_cull(be->user, DRAW_BATCH_CULL_NONE);
    b->scope = 0;
    draw_batch_clear_pending(b);
    return b->failed ? -1 : rc;
}

#endif /* VITA_STAGE_BATCH */
#endif /* OPENRECET_VITA_DRAW_BATCH_H */
