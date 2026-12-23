#pragma once
#ifndef ROOM_STAGE_PLAN
#define ROOM_STAGE_PLAN 1
#endif
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "material.h"
#include "floor_layout.h"
#include "math3d.h"

/* Match the reference's rounded distance test. Squaring the threshold
 * instead loses boundary cells when the final sqrt rounds down. */
static inline int stage_visible(int row, int col, float eye_x, float eye_z,
                                int camera_class, int single)
{
    if (single) return row == 1 && col == 1;
    float dx = -40.f * col - eye_x;
    float dz = (-40.f * row - eye_z) * .5f;
    float d = (float)sqrt((double)dz * dz + (double)dx * dx);
    return d <= (camera_class ? 120.f : 60.f);
}

#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
/* Distance threshold with an explicit scale (wide mode uses >1; the
 * original stage_visible path is unchanged and equivalent to scale 1). */
static inline int stage_visible_scaled(int row, int col, float eye_x, float eye_z,
                                       int camera_class, int single, float scale)
{
    if (single) return row == 1 && col == 1;
    float dx = -40.f * col - eye_x;
    float dz = (-40.f * row - eye_z) * .5f;
    float d = (float)sqrt((double)dz * dz + (double)dx * dx);
    return d <= (camera_class ? 120.f : 60.f) * scale;
}
#endif

typedef struct {
    uint32_t slots[(MESH_TEX_CACHE_CAP + 31) / 32];
} stage_slots;

static inline void stage_mark(stage_slots *used, int slot)
{
    if ((unsigned)slot < MESH_TEX_CACHE_CAP)
        used->slots[slot / 32] |= UINT32_C(1) << (slot % 32);
}

typedef int (*stage_submit)(void *user, int instance, int pass, int slot);


#if ROOM_STAGE_PLAN
/* Room stage mesh plan cache: resolves each mesh's material -> texture slot
 * mapping once per (mesh, generation, texture-cache count) instead of once
 * per instance, draw and material pass.  A plan stores:
 *   - the exact stage_slots bitmask stage_add would OR for this mesh;
 *   - the count of missing textures stage_add would report;
 *   - active submesh indices grouped by resolved slot in ascending submesh
 *     order (the exact order draw_mesh emits for selected >= 0).
 * Any shape outside the fixed bounds (or a full table) returns NULL and the
 * caller keeps its unchanged stock loop.  No allocation, no I/O. */
#ifndef STAGE_MESH_PLAN_ENTRIES
#define STAGE_MESH_PLAN_ENTRIES 32
#endif
#ifndef STAGE_MESH_PLAN_MAX_SUB
#define STAGE_MESH_PLAN_MAX_SUB 128
#endif
#if (STAGE_MESH_PLAN_ENTRIES & (STAGE_MESH_PLAN_ENTRIES - 1)) != 0
#error "STAGE_MESH_PLAN_ENTRIES must be a power of two"
#endif

typedef struct {
    const mesh_t *mesh;
    const mesh_vertex *vertices;
    const int32_t *texture_slots;
    const mesh_submesh *submeshes;
    const xfile_material *materials;
    uint32_t generation;
    int32_t submesh_count, material_count, tex_count;
    uint16_t slot_begin[MESH_TEX_CACHE_CAP + 1];
    uint16_t slot_order[STAGE_MESH_PLAN_MAX_SUB];
    stage_slots used;
    int32_t missing_textures;
} stage_mesh_plan;

typedef struct {
    stage_mesh_plan entry[STAGE_MESH_PLAN_ENTRIES];
    uint8_t valid[STAGE_MESH_PLAN_ENTRIES];
    uint32_t generation;
    int32_t tex_count;
    int active;
    uint64_t lookups, hits, builds, fallbacks, generation_clears;
} stage_mesh_plan_cache;

/* Same result as mesh_resolve_texture_slot(m, mi) for the global cache,
 * without the cross-TU call. */
static inline int stage_plan_resolve_slot(const mesh_t *m,
                                          const mesh_tex_cache_t *tex,
                                          int material_index)
{
    if (!m || material_index < 0 || material_index >= m->material_count)
        return -1;
    if (!m->texture_slots || !tex) return -1;
    int slot = (int)m->texture_slots[material_index];
    if (slot < 0 || slot >= tex->count) return -1;
    return slot;
}

static inline uint32_t stage_plan_hash(const mesh_t *m,
                                       const mesh_tex_cache_t *tex,
                                       uint32_t generation)
{
    uint64_t h = UINT64_C(1469598103934665603);
#define SP_MIX(x) do { uint64_t _w = (uint64_t)(x); \
    h = (h ^ _w) * UINT64_C(1099511628211); } while (0)
    SP_MIX((uintptr_t)m);
    SP_MIX((uintptr_t)(m ? m->vertices : NULL));
    SP_MIX((uintptr_t)(m ? m->submeshes : NULL));
    SP_MIX((uintptr_t)(m ? m->texture_slots : NULL));
    SP_MIX((uintptr_t)(m ? m->materials : NULL));
    SP_MIX(generation);
    SP_MIX(m ? (uint32_t)m->submesh_count : 0u);
    SP_MIX(m ? (uint32_t)m->material_count : 0u);
    SP_MIX(tex ? (uint32_t)tex->count : 0u);
#undef SP_MIX
    h ^= h >> 32;
    return (uint32_t)h;
}

static inline int stage_mesh_plan_matches(const stage_mesh_plan *p,
                                          const mesh_t *m,
                                          const mesh_tex_cache_t *tex,
                                          uint32_t generation)
{
    return p->mesh == m && p->vertices == m->vertices &&
           p->texture_slots == m->texture_slots &&
           p->submeshes == m->submeshes && p->materials == m->materials &&
           p->generation == generation &&
           p->submesh_count == m->submesh_count &&
           p->material_count == m->material_count &&
           p->tex_count == tex->count;
}

/* Return a cached plan or NULL (stock path).  Entries are invalidated
 * wholesale when mesh generation or the texture-cache count changes, and
 * each key also embeds every field whose change alters the plan. */
static inline const stage_mesh_plan *stage_mesh_plan_get(stage_mesh_plan_cache *c,
                                                         const mesh_t *m,
                                                         const mesh_tex_cache_t *tex,
                                                         uint32_t generation)
{
    if (!c) return NULL;
    if (!c->active || c->generation != generation ||
        (tex && c->tex_count != tex->count)) {
        memset(c->valid, 0, sizeof c->valid);
        c->generation = generation;
        c->tex_count = tex ? tex->count : -1;
        c->active = 1;
        c->generation_clears++;
    }
    c->lookups++;
    if (!m || !tex || !m->submeshes || m->submesh_count <= 0 ||
        m->submesh_count > STAGE_MESH_PLAN_MAX_SUB ||
        m->material_count < 0 || tex->count < 0 ||
        tex->count > MESH_TEX_CACHE_CAP) {
        c->fallbacks++;
        return NULL;
    }
    const uint32_t mask = STAGE_MESH_PLAN_ENTRIES - 1;
    uint32_t b = stage_plan_hash(m, tex, generation) & mask;
    for (uint32_t probes = 0; probes < STAGE_MESH_PLAN_ENTRIES; ++probes) {
        if (!c->valid[b]) {
            stage_mesh_plan *p = &c->entry[b];
            memset(p, 0, sizeof *p);
            p->mesh = m;
            p->vertices = m->vertices;
            p->texture_slots = m->texture_slots;
            p->submeshes = m->submeshes;
            p->materials = m->materials;
            p->generation = generation;
            p->submesh_count = m->submesh_count;
            p->material_count = m->material_count;
            p->tex_count = tex->count;
            /* Pass 1: active submesh slot histogram, used bitset and the
             * exact missing-texture count stage_add reports. */
            for (int i = 0; i < m->submesh_count; ++i) {
                const mesh_submesh *sub = &m->submeshes[i];
                if (sub->index_count < 3 || sub->vertex_count <= 0) continue;
                int mi = sub->material_index;
                int slot = stage_plan_resolve_slot(m, tex, mi);
                if (slot < 0) {
                    if (mi >= 0 && mi < m->material_count && m->materials &&
                        m->materials[mi].texture[0])
                        p->missing_textures++;
                } else {
                    p->slot_begin[slot + 1]++;
                    stage_mark(&p->used, slot);
                }
            }
            for (int s = 0; s < MESH_TEX_CACHE_CAP; ++s)
                p->slot_begin[s + 1] += p->slot_begin[s];
            /* Pass 2: fill each slot's slice in ascending submesh order. */
            int cursor[MESH_TEX_CACHE_CAP];
            for (int s = 0; s < MESH_TEX_CACHE_CAP; ++s)
                cursor[s] = p->slot_begin[s];
            for (int i = 0; i < m->submesh_count; ++i) {
                const mesh_submesh *sub = &m->submeshes[i];
                if (sub->index_count < 3 || sub->vertex_count <= 0) continue;
                int slot = stage_plan_resolve_slot(m, tex, sub->material_index);
                if (slot < 0) continue;
                p->slot_order[cursor[slot]++] = (uint16_t)i;
            }
            c->valid[b] = 1;
            c->builds++;
            return p;
        }
        if (stage_mesh_plan_matches(&c->entry[b], m, tex, generation)) {
            c->hits++;
            return &c->entry[b];
        }
        b = (b + 1) & mask;
    }
    c->fallbacks++;
    return NULL;
}

static inline int stage_mesh_plan_slot_range(const stage_mesh_plan *p, int slot,
                                             int *begin, int *end)
{
    if (!p || slot < 0 || slot >= MESH_TEX_CACHE_CAP || !begin || !end) return 0;
    *begin = p->slot_begin[slot];
    *end = p->slot_begin[slot + 1];
    return 1;
}

/* Static floor-cell world transforms.  A cell's world matrix depends only on
 * (row, col, type, pat): type -1 skips the pattern rotation, pat is the
 * integer pattern index and every coordinate uses the original -40/0.2
 * constants.  The cache is cleared on mesh-generation, map-type, stage-record,
 * grid-size or single-cell-mode changes and each cell is rebuilt whenever its
 * type/pat differs.  Movers never use this cache (their world animates). */
typedef struct {
    int32_t type, pat;
    uint8_t valid;
    float world[16];
} stage_floor_transform_entry;

typedef struct {
    int active;
    uint32_t generation;
    const void *scene;
    int32_t map_type, grid_w, grid_h, single;
    stage_floor_transform_entry cell[FLOOR_GRID_CELLS];
    uint64_t hits, builds, scene_clears, cell_invalidations;
} stage_floor_transform_cache;

static inline void stage_floor_transform_frame(stage_floor_transform_cache *c,
                                               uint32_t generation,
                                               const void *scene, int32_t map_type,
                                               int32_t grid_w, int32_t grid_h,
                                               int32_t single)
{
    if (!c) return;
    if (!c->active || c->generation != generation || c->scene != scene ||
        c->map_type != map_type || c->grid_w != grid_w ||
        c->grid_h != grid_h || c->single != single) {
        if (c->active) {
            for (int i = 0; i < FLOOR_GRID_CELLS; ++i) c->cell[i].valid = 0;
            c->scene_clears++;
        }
        c->generation = generation;
        c->scene = scene;
        c->map_type = map_type;
        c->grid_w = grid_w;
        c->grid_h = grid_h;
        c->single = single;
        c->active = 1;
    }
}

/* Exact stock gather_floor transform sequence on a miss.  Returns NULL only
 * for disabled cache or out-of-range row/col. */
static inline const float *stage_floor_transform_world(stage_floor_transform_cache *c,
                                                       int row, int col,
                                                       int type, int pat)
{
    if (!c || row < 0 || col < 0 || row >= FLOOR_GRID_STRIDE ||
        col >= FLOOR_GRID_STRIDE)
        return NULL;
    stage_floor_transform_entry *e = &c->cell[row * FLOOR_GRID_STRIDE + col];
    if (e->valid && e->type == type && e->pat == pat) {
        c->hits++;
        return e->world;
    }
    if (e->valid) c->cell_invalidations++;
    float world[16], tmp[16];
    mat4_translation(world, -40.f * col, 0.f, -40.f * row);
    if (type != -1) {
        mat4_rotation_y(tmp, -pat * 1.57079637f);
        mat4_mul(world, tmp, world);
    }
    mat4_scaling(tmp, -.2f, .2f, .2f);
    mat4_mul(world, tmp, world);
    memcpy(e->world, world, sizeof world);
    e->type = type;
    e->pat = pat;
    e->valid = 1;
    c->builds++;
    return e->world;
}
#endif /* ROOM_STAGE_PLAN */

/* Reference order is texture, then instance, then submesh. Keep row-major
 * dungeon order and house fixtures before furniture within each texture. */
static inline int stage_walk(const mesh_tex_cache_t *textures, const stage_slots *used,
                             int count, int dungeon, int pass, stage_submit submit, void *user)
{
    int draws = 0;
#if ROOM_STAGE_PLAN
    /* Visit only texture slots referenced by at least one instance, in the
     * same ascending slot / instance order as the reference loop. */
    int limit = textures->count < MESH_TEX_CACHE_CAP ? textures->count
                                                     : MESH_TEX_CACHE_CAP;
    if (limit < 0) limit = 0;
    const int words = (limit + 31) / 32;
    uint32_t used_union[(MESH_TEX_CACHE_CAP + 31) / 32] = {0};
    if (count > 0 && words > 0) {
        for (int i = 0; i < count; ++i)
            for (int w = 0; w < words; ++w)
                used_union[w] |= used[i].slots[w];
    }
    for (int w = 0; w < words; ++w) {
        uint32_t bits = used_union[w];
        if (!bits) continue;
        for (int bit = 0; bit < 32; ++bit) {
            if (!(bits & (UINT32_C(1) << bit))) continue;
            int slot = w * 32 + bit;
            if (slot >= limit) continue;
            if (vita_material_action(&textures->entries[slot].flags, dungeon, pass) ==
                SCENE1_WALKER_SLOT_SKIP) continue;
            uint32_t b = UINT32_C(1) << (slot % 32);
            for (int i = 0; i < count; ++i) {
                if (!(used[i].slots[slot / 32] & b)) continue;
                int n = submit(user, i, pass, slot);
                if (n < 0) return -1;
                draws += n;
            }
        }
    }
#else
    for (int slot = 0; slot < textures->count && slot < MESH_TEX_CACHE_CAP; ++slot) {
        if (vita_material_action(&textures->entries[slot].flags, dungeon, pass) ==
            SCENE1_WALKER_SLOT_SKIP) continue;
        uint32_t bit = UINT32_C(1) << (slot % 32);
        for (int i = 0; i < count; ++i) {
            if (!(used[i].slots[slot / 32] & bit)) continue;
            int n = submit(user, i, pass, slot);
            if (n < 0) return -1;
            draws += n;
        }
    }
#endif
    return draws;
}
