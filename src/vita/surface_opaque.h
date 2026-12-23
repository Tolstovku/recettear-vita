#pragma once
/* VITA_OPAQUE_HSR host-testable proofs and selection for the opaque room
 * fragment program (surface_opaque_gxp.h). Included only when the option is
 * ON; everything here is pure C plus GXM texture getters so host tests can
 * exercise the production decisions with stubs.
 *
 * A texture is opaque only when the loader sets its sprite flag from
 * surface_pixels_opaque() on the decoded source of the upload.  The flag lives in sprite_t
 * (quad.h), is cleared by sprite_destroy() and recomputed by every
 * sprite_load_impl() assignment (including scene-cache descriptor clones).
 * Any other texture has no flag (0 = unknown = not opaque).
 *
 * Base level alpha 255 implies every filtered/mip sample is 255:
 * vita_mip_pack averages 2x2 texels with (a+b+c+d+2)>>2, which maps four
 * 255s to 255; wrapped uploads tile only 255 texels; repeat/mirror/clamp
 * address modes select existing texels.  CLAMP_FULL_BORDER is rejected
 * because it can return the border colour instead. */

#include <stdint.h>
#include <string.h>
#include <vita2d.h>
#include "mesh.h"
#include "surface_math.h"
#include "surface_effect.h"

enum surface_opaque_reason {
    SURFACE_OPAQUE_OK = 0,
    SURFACE_OPAQUE_REJECT_PROGRAM,       /* unblended program not available */
    SURFACE_OPAQUE_REJECT_SAMPLER,       /* no sampler bound */
    SURFACE_OPAQUE_REJECT_BLEND,         /* blend is not SURFACE_OVER */
    SURFACE_OPAQUE_REJECT_TABLE_FACTOR,  /* table pulse path */
    SURFACE_OPAQUE_REJECT_MOVER_FLASH,   /* mover flash path */
    SURFACE_OPAQUE_REJECT_BORDER,        /* CLAMP_FULL_BORDER can return border */
    SURFACE_OPAQUE_REJECT_TEXTURE,       /* texture alpha not proven 255 */
    SURFACE_OPAQUE_REJECT_VERTEX_ALPHA,  /* interpolated vertex alpha != 1 */
    SURFACE_OPAQUE_REJECT_REASON_COUNT
};

/* Decoded A8R8G8B8 pixels (BGRA bytes), the exact source of the uploaded base
 * level. Runs once per created texture, in cached memory. */
static inline int surface_pixels_opaque(const uint8_t *bgra, uint32_t w, uint32_t h)
{
    if (!bgra || !w || !h) return 0;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++)
        if (bgra[4 * i + 3] != 0xffu) return 0;
    return 1;
}

/* Direct-mapped per-submesh vertex-alpha cache.  Entries are keyed by the
 * exact vertex pointer, count and g_mesh_generation; a changed generation
 * clears the whole table before any lookup, so a freed/reloaded mesh whose
 * address and vertices are reused cannot return the old answer.  A hash
 * collision just rebuilds that entry.  No allocation, no per-frame work
 * beyond one lookup per draw. */
#ifndef SURFACE_OPAQUE_VERTEX_SLOTS
#define SURFACE_OPAQUE_VERTEX_SLOTS 512
#endif

typedef struct {
    const mesh_vertex *vertices;
    int32_t count;
    uint32_t generation;
    uint8_t opaque, valid;
} surface_opaque_vertex_entry;

typedef struct {
    surface_opaque_vertex_entry slot[SURFACE_OPAQUE_VERTEX_SLOTS];
    uint32_t generation;
    int active;
    uint32_t hits, builds;
} surface_opaque_vertex_cache;

static inline uint32_t surface_opaque_vertex_hash(const mesh_vertex *v, int32_t count,
                                                  uint32_t generation)
{
    uint64_t h = UINT64_C(1469598103934665603);
#define SO_MIX(x) do { h ^= (uint64_t)(x); h *= UINT64_C(1099511628211); } while (0)
    SO_MIX((uintptr_t)v);
    SO_MIX((uint32_t)count);
    SO_MIX(generation);
#undef SO_MIX
    return (uint32_t)(h >> 32) ^ (uint32_t)h;
}

/* stage_alpha() gives diffuse>>24 for passes 0/1 and the factor otherwise.
 * Passes 0/1 (and object passes 0/1) need every vertex diffuse alpha 255;
 * every other pass needs the factor exactly 1.0f.  With diffuse alpha 255
 * stage_alpha returns 255/255.f == 1.0f exactly. */
static inline int surface_opaque_vertex_alpha(surface_opaque_vertex_cache *cache,
                                              const mesh_vertex *vertices,
                                              int32_t count, uint32_t generation,
                                              int alpha_pass, float factor)
{
    if (alpha_pass != 0 && alpha_pass != 1)
        return factor == 1.0f;
    if (!cache || !vertices || count <= 0) return 0;
    if (!cache->active || cache->generation != generation) {
        memset(cache->slot, 0, sizeof cache->slot);
        cache->active = 1;
        cache->generation = generation;
    }
    uint32_t idx = surface_opaque_vertex_hash(vertices, count, generation) &
                   (SURFACE_OPAQUE_VERTEX_SLOTS - 1u);
    surface_opaque_vertex_entry *e = &cache->slot[idx];
    if (e->valid && e->vertices == vertices && e->count == count &&
        e->generation == generation) {
        cache->hits++;
        return e->opaque;
    }
    int opaque = 1;
    for (int32_t i = 0; i < count; i++) {
        if ((vertices[i].diffuse >> 24) != 255u) { opaque = 0; break; }
    }
    e->vertices = vertices;
    e->count = count;
    e->generation = generation;
    e->opaque = (uint8_t)opaque;
    e->valid = 1;
    cache->builds++;
    return opaque;
}

/* Every fallback condition in one place.  alpha_pass is the same value
 * surface_prep receives (object ? object_pass : pass); posed model draws
 * use -1 because model_vertex always writes the actor factor. */
static inline int surface_opaque_select(surface_opaque_vertex_cache *cache,
                                        const void *opaque_program,
                                        const SceGxmTexture *sampler,
                                        int texture_opaque,
                                        int blend, int table_factor, int mover_flash,
                                        const mesh_vertex *vertices, int vertex_count,
                                        uint32_t generation, int alpha_pass,
                                        float factor)
{
    if (!opaque_program) return SURFACE_OPAQUE_REJECT_PROGRAM;
    if (!sampler) return SURFACE_OPAQUE_REJECT_SAMPLER;
    if (blend != SURFACE_OVER) return SURFACE_OPAQUE_REJECT_BLEND;
    if (table_factor) return SURFACE_OPAQUE_REJECT_TABLE_FACTOR;
    if (mover_flash) return SURFACE_OPAQUE_REJECT_MOVER_FLASH;
    if (sceGxmTextureGetUAddrMode(sampler) == SCE_GXM_TEXTURE_ADDR_CLAMP_FULL_BORDER ||
        sceGxmTextureGetVAddrMode(sampler) == SCE_GXM_TEXTURE_ADDR_CLAMP_FULL_BORDER)
        return SURFACE_OPAQUE_REJECT_BORDER;
    if (!texture_opaque) return SURFACE_OPAQUE_REJECT_TEXTURE;
    if (!surface_opaque_vertex_alpha(cache, vertices, vertex_count, generation,
                                     alpha_pass, factor))
        return SURFACE_OPAQUE_REJECT_VERTEX_ALPHA;
    return SURFACE_OPAQUE_OK;
}
