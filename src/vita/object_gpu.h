#pragma once
/* VITA_OBJECT_GPU: static dungeon-object eligibility, moving-world tracking
 * and shared object preparation inputs for the Hall opaque path.
 *
 * It requires the Hall colour cache with the
 * direction-independent geometry tier and the conservative fast-opaque AABB
 * classifier (VITA_FAST_OPAQUE + VITA_FAST_HALL + VITA_LIGHT_GEOM; the Hall
 * cache itself needs VITA_SURFACE_REUSE/VITA_LIGHT_SPLIT).
 *
 * OBJECT_STATIC draws through draw_surface() use the same GPU transform and
 * cached lighting tiers as the stage floor passes only when object_pass is
 * 0/1, blend is SURFACE_OVER, alpha is 1, there is no table factor or mover
 * flash, and the object's world matrix is bit-identical to the matrix drawn
 * in the previous frame.  A changed/missing previous world (moving or newly
 * spawned object) stays on the exact CPU path, so no stale cached colour,
 * geometry, clip position or fog is ever used.
 *
 * The world tracker is a fixed open-addressed table keyed by the world
 * pointer with the full 16-float matrix stored; a full table returns "not
 * stable" (stock path) and never clears or evicts live entries. */

#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
#if !defined(VITA_FAST_OPAQUE) || !defined(VITA_FAST_HALL) || \
    !defined(VITA_LIGHT_GEOM) || !defined(VITA_SURFACE_REUSE) || \
    !defined(VITA_LIGHT_SPLIT)
#error "VITA_OBJECT_GPU requires VITA_FAST_OPAQUE, VITA_FAST_HALL, VITA_LIGHT_GEOM, VITA_SURFACE_REUSE and VITA_LIGHT_SPLIT"
#endif

#include "surface_prep.h"
#include "object_batch.h"
#include "surface_effect.h"

#ifndef OBJECT_GPU_WORLD_ENTRIES
#define OBJECT_GPU_WORLD_ENTRIES 512
#endif
#ifndef OBJECT_GPU_WORLD_BUCKETS
#define OBJECT_GPU_WORLD_BUCKETS 1024
#endif
#if (OBJECT_GPU_WORLD_BUCKETS & (OBJECT_GPU_WORLD_BUCKETS - 1)) != 0
#error "OBJECT_GPU_WORLD_BUCKETS must be a power of two"
#endif
_Static_assert(OBJECT_GPU_WORLD_BUCKETS > OBJECT_GPU_WORLD_ENTRIES,
               "world tracker needs an empty hash slot");

typedef struct {
    const float *world;
    uint32_t frame;
    uint8_t valid, stable;
    float matrix[16];
} object_gpu_world_entry;

typedef struct {
    object_gpu_world_entry entry[OBJECT_GPU_WORLD_ENTRIES];
    int32_t table[OBJECT_GPU_WORLD_BUCKETS]; /* entry index + 1, 0 = empty */
    int used;
} object_gpu_world_cache;

static inline void object_gpu_world_reset(object_gpu_world_cache *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
}

static inline uint32_t object_gpu_world_hash(const float *world)
{
    uint64_t h = (uint64_t)(uintptr_t)world;
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return (uint32_t)h;
}

/* Record this frame's world for `world` and return 1 only when it is
 * bit-identical to the previous frame's matrix for the same world pointer
 * (or to the same frame's earlier stable sighting).  Any new pointer, changed
 * matrix, skipped frame, wrapped/reset frame or full table returns 0. */
static inline int object_gpu_world_stable(object_gpu_world_cache *c,
                                          const float *world, uint32_t frame)
{
    if (!c || !world) return 0;
    const uint32_t mask = OBJECT_GPU_WORLD_BUCKETS - 1;
    uint32_t b = object_gpu_world_hash(world) & mask;
    for (uint32_t probes = 0; probes < OBJECT_GPU_WORLD_BUCKETS; ++probes) {
        int32_t slot = c->table[b];
        object_gpu_world_entry *e;
        if (!slot) {
            if (c->used >= OBJECT_GPU_WORLD_ENTRIES) return 0;
            int idx = c->used++;
            e = &c->entry[idx];
            e->world = world;
            e->frame = frame;
            e->valid = 1;
            e->stable = 0;
            memcpy(e->matrix, world, 16 * sizeof(float));
            c->table[b] = idx + 1;
            return 0;
        }
        e = &c->entry[slot - 1];
        if (e->world == world) {
            const int same = memcmp(e->matrix, world, 16 * sizeof(float)) == 0;
            const int32_t age = (int32_t)(frame - e->frame);
            int stable = 0;
            if (same) {
                if (age == 0) stable = e->stable != 0;
                else if (age == 1) stable = 1;
            }
            e->frame = frame;
            e->stable = (uint8_t)stable;
            if (!same) memcpy(e->matrix, world, 16 * sizeof(float));
            return stable;
        }
        b = (b + 1) & mask;
    }
    return 0;
}

static inline int object_gpu_draw_eligible(int pass, int object_pass,
                                           float alpha, int blend,
                                           int table_factor, int mover_flash,
                                           int world_stable, int vertex_count,
                                           int surface_wvp_ready)
{
    return pass == OBJECT_STATIC &&
           (object_pass == 0 || object_pass == 1) &&
           alpha == 1.f && blend == SURFACE_OVER &&
           !table_factor && !mover_flash && world_stable &&
           vertex_count > 0 && surface_wvp_ready;
}

/* Build the exact surface_prep_in for an eligible static object draw.
 * Compared with the stage floor draws the mode is always 1, the world matrix
 * passed to lighting is object_normal_matrix() (or the original world when
 * unlit), alpha_pass is object_pass, fog follows object_pass < 2 and emission
 * is the submesh material's emissive colour. */
static inline void object_gpu_prep_in(surface_prep_in *in,
                                      const float *wvp, const float *normal_world,
                                      const mesh_vertex *vertices, const void *uv,
                                      unsigned uv_stride, int count,
                                      int object_pass, int fog_enabled, int lit,
                                      const scene1_maplight_values_t *light,
                                      scene1_fog_values fog,
                                      const float emission[3], float inv)
{
    memset(in, 0, sizeof *in);
    in->wvp = wvp;
    in->world = normal_world;
    in->vertices = vertices;
    in->uv = uv;
    in->uv_stride = uv_stride;
    in->count = count;
    in->alpha = 1.f;
    in->alpha_pass = object_pass;
    in->fog_enabled = fog_enabled;
    in->light = lit ? light : NULL;
    in->fog = fog;
    in->emission[0] = emission[0];
    in->emission[1] = emission[1];
    in->emission[2] = emission[2];
    in->inv = inv;
    in->mode = 1;
    in->table_factor = 0;
    in->mover_flash = 0;
}
#endif /* VITA_OBJECT_GPU */
