#pragma once
/* Keep the immutable part of draw_mesh's frame copy
 * (positions, per-material scaled UVs, indices) in GPU-mapped memory across
 * frames instead of rebuilding it in the vita2d pool every frame.
 *
 * Nothing camera-, light- or instance-dependent is stored: draw_surface still
 * transforms, lights and fogs every vertex each draw. An entry is valid only
 * for the same mesh address, the same g_mesh_generation and the same UV scale
 * of every submesh; otherwise the frame copy is used.
 *
 * Memory: entries are carved from a caller-supplied allocator (mapped pages in
 * production, malloc in tests). Entries are dropped in persist_invalidate();
 * the space is only recycled by persist_recycle(), which the caller must run
 * where the previous GPU work is known complete (the surface pool's reset
 * points). */
#include <stdint.h>
#include <string.h>
#include "mesh.h"

typedef struct { float x, y, z, u, v; } persist_vertex;   /* = vita2d_texture_vertex */

/* The frame copy as draw_mesh has always built it (795b2a0), given the UV
 * scale per submesh (1,1 when the submesh has no scaled texture). */
static inline void persist_build(const mesh_t *m, const mesh_t *source, const float *su,
                                 const float *sv, persist_vertex *verts, uint16_t *indices)
{
    memcpy(indices, m->indices, m->index_count * sizeof(*indices));
    for (int i = 0; i < m->vertex_count; ++i) {
        const mesh_vertex *v = &m->vertices[i];
        verts[i] = (persist_vertex){v->x, v->y, v->z, v->u, v->v};
    }
    for (int j=0; j<source->submesh_count; ++j) {
        const mesh_submesh *part = &source->submeshes[j];
        if (su[j] == 1.f && sv[j] == 1.f) continue;
        for (int k=0; k<part->vertex_count; ++k) {
            verts[part->vertex_offset+k].u *= su[j];
            verts[part->vertex_offset+k].v *= sv[j];
        }
    }
}

#define PERSIST_ENTRIES 32
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
#define PERSIST_MAX_SUBMESH 128  /* the biggest shop's room has more than 64 */
#else
#define PERSIST_MAX_SUBMESH 64
#endif
#define PERSIST_DEFAULT_BUDGET (2u * 1024u * 1024u)

typedef struct {
    const mesh_t *mesh, *source;
    uint32_t generation;
    int submeshes;
    float su[PERSIST_MAX_SUBMESH], sv[PERSIST_MAX_SUBMESH];
    persist_vertex *verts;
    uint16_t *indices;
} persist_entry;

typedef void *(*persist_alloc_fn)(void *user, unsigned bytes);

typedef struct {
    persist_entry entry[PERSIST_ENTRIES];
    int entries;
    unsigned bytes, budget;        /* bytes carved since the last recycle */
    int recycle_pending;           /* entries dropped, space not yet reusable */
    uint32_t generation;
    uint8_t budget_set;            /* explicit persist_init() budget supplied */
#if defined(VITA_PREP_PERSIST) && VITA_PREP_PERSIST
    uint32_t epoch;                /* increments whenever recycled pages reset */
#endif
} persist_cache;

enum { PERSIST_HIT, PERSIST_BUILT, PERSIST_MISS_FULL, PERSIST_MISS_ALLOC, PERSIST_MISS_SHAPE, PERSIST_MISS_PENDING };

static inline void persist_init(persist_cache *c, unsigned budget)
{
    memset(c, 0, sizeof *c);
    c->budget = budget;
    c->budget_set = 1;
}

/* Drop every entry (mesh freed, or a scale changed). Space stays owned by
 * possibly in-flight GPU work until persist_recycle. */
static inline void persist_invalidate(persist_cache *c)
{
    if (c->entries) c->recycle_pending = 1;
    c->entries = 0;
}

/* Only where the previous frame's GXM work has completed. Returns 1 when the
 * caller must reset its allocator. */
static inline int persist_recycle(persist_cache *c)
{
    if (!c->recycle_pending) return 0;
    c->recycle_pending = 0;
    c->bytes = 0;
#if defined(VITA_PREP_PERSIST) && VITA_PREP_PERSIST
    c->epoch++;
#endif
    return 1;
}

#if defined(VITA_PREP_PERSIST) && VITA_PREP_PERSIST
static inline uint32_t persist_epoch(const persist_cache *c)
{
    return c->epoch;
}

/* Hall pass-0 preparation may resolve persistent entries while recording.
 * Entry bytes are immutable until persist_recycle() runs at a GPU-idle
 * point, and a new entry only carves fresh never-submitted space. */
static inline int persist_prep_geometry_enabled(int recording, int prep_active)
{
    return !recording || prep_active;
}

/* A prepared stream holding a persistent pointer is accepted only while the
 * entry memory has not been recycled since it was recorded. */
static inline int persist_prep_ready(int used, uint32_t current_epoch,
                                     uint32_t prep_epoch)
{
    return !used || current_epoch == prep_epoch;
}
#endif

static inline void persist_frame(persist_cache *c, uint32_t generation)
{
    /* The room hook calls persist_frame before the lazy persist_lookup
     * initializer; give a zero-initialized cache its default budget here so
     * a later persist_init() cannot clobber the generation just recorded.
     * Explicit persist_init(..., 0) still keeps a zero budget. */
    if (!c->budget_set) { c->budget = PERSIST_DEFAULT_BUDGET; c->budget_set = 1; }
    if (c->generation != generation) persist_invalidate(c);
    c->generation = generation;
}

/* Find or build the persistent copy. On any miss the verts and indices outputs are left
 * untouched and the caller builds the frame copy exactly as before. */
static inline int persist_get(persist_cache *c, const mesh_t *m, const mesh_t *source,
                              const float *su, const float *sv, persist_alloc_fn alloc, void *user,
                              persist_vertex **verts, uint16_t **indices)
{
    if (source->submesh_count > PERSIST_MAX_SUBMESH || source->submesh_count < 0)
        return PERSIST_MISS_SHAPE;
    if (m->vertex_count < 0 || m->index_count < 0)
        return PERSIST_MISS_SHAPE;
    unsigned n = (unsigned)source->submesh_count;
    for (int e = 0; e < c->entries; e++) {
        persist_entry *p = &c->entry[e];
        if (p->mesh != m || p->source != source || p->generation != c->generation) continue;
        if ((unsigned)p->submeshes == n && !memcmp(p->su, su, n * sizeof *su) &&
            !memcmp(p->sv, sv, n * sizeof *sv)) {
            *verts = p->verts;
            *indices = p->indices;
            return PERSIST_HIT;
        }
        /* Same mesh, different texture scale: the old copy may still be read by
         * this frame's earlier draws, so drop everything and wait for recycle. */
        persist_invalidate(c);
        return PERSIST_MISS_PENDING;
    }
    if (c->recycle_pending) return PERSIST_MISS_PENDING;
    if (c->entries >= PERSIST_ENTRIES) return PERSIST_MISS_FULL;
    uint64_t vb = ((uint64_t)(unsigned)m->vertex_count * sizeof(persist_vertex) + 15u) & ~(uint64_t)15u;
    uint64_t ib = ((uint64_t)(unsigned)m->index_count * sizeof(uint16_t) + 15u) & ~(uint64_t)15u;
    if (vb > 0xffffffffu || ib > 0xffffffffu ||
        vb + ib > (uint64_t)c->budget - (uint64_t)c->bytes)
        return PERSIST_MISS_FULL;
    unsigned vbytes = (unsigned)vb;
    unsigned ibytes = (unsigned)ib;
    persist_vertex *v = alloc(user, vbytes);
    uint16_t *i = v ? alloc(user, ibytes) : NULL;
    if (!v || !i) {
        if (v) {
            /* The allocator has no per-block free.  Drop entries and ask the
             * caller to recycle at the next GPU-idle point so the partial
             * carve cannot be leaked indefinitely. */
            persist_invalidate(c);
            c->recycle_pending = 1;
        }
        return PERSIST_MISS_ALLOC;
    }
    c->bytes += vbytes + ibytes;
    persist_build(m, source, su, sv, v, i);
    persist_entry *p = &c->entry[c->entries++];
    p->mesh = m;
    p->source = source;
    p->generation = c->generation;
    p->submeshes = (int)n;
    memcpy(p->su, su, n * sizeof *su);
    memcpy(p->sv, sv, n * sizeof *sv);
    p->verts = v;
    p->indices = i;
    *verts = v;
    *indices = i;
    return PERSIST_BUILT;
}
