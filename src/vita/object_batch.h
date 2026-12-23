#pragma once
#include "stage_batch.h"
#include "dungeon_objects.h"

/* Animated containers draw immediately because their poses share mutable
 * bones. Static transforms live in the walker's array until the next pass. */
enum { OBJECT_STATIC = -2, OBJECT_POSED = -3 };
typedef struct {
    int type, draws;
    const mesh_t *mesh;
    const float *world;
    /* The whole-mesh group cull proved this static object invisible.
     * It stays queued so its pass-1 material state inheritance happens in
     * the exact stock stage_walk order; submit_object skips only its draw. */
    int culled;
} object_instance;

typedef struct {
    int count;
    object_instance items[DOBJ_COUNT];
    stage_slots used[DOBJ_COUNT];
} object_queue;

static inline int object_queue_add_ex(object_queue *q, int type, const mesh_t *mesh,
                                      const float *world, int culled)
{
    if (q->count < 0 || q->count >= DOBJ_COUNT) return -1;
    int i = q->count++;
    q->items[i] = (object_instance){type, 0, mesh, world, culled != 0};
    q->used[i] = (stage_slots){0};
    if (mesh && mesh->texture_slots) {
        for (int j = 0; j < mesh->submesh_count; ++j) {
            int mi = mesh->submeshes[j].material_index;
            if (mi >= 0 && mi < mesh->material_count)
                stage_mark(&q->used[i], mesh->texture_slots[mi]);
        }
    }
    return i;
}

static inline int object_queue_add(object_queue *q, int type, const mesh_t *mesh,
                                   const float *world)
{
    return object_queue_add_ex(q, type, mesh, world, 0);
}

static inline int object_queue_walk(const object_queue *q, const mesh_tex_cache_t *textures,
                                    stage_submit submit, void *user)
{
    /* The object's type already chose its pass. Do not classify its
     * material again as floor water, light or transparency. */
    return stage_walk(textures, q->used, q->count, 1, OBJECT_STATIC, submit, user);
}
