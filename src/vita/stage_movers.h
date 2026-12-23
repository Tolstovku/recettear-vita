#pragma once
#include "map_collision.h"
#include "math3d.h"

/* GOG 0x4578b3. Slot zero holds the count. The parallel position
 * arrays have 50 elements including that reserved index. */
static inline int mover_count(const mapcol_movers_t *m)
{
    int n = m->on[0];
    return n < 0 ? 0 : n < MAPCOL_MOVERS ? n : MAPCOL_MOVERS - 1;
}

static inline void mover_pass_begin(mapcol_movers_t *m)
{
    for (int i = 1; i <= mover_count(m); ++i)
        if (m->slot[50+i] > 0) --m->slot[50+i];
}

static inline void mover_world(const mapcol_movers_t *m, int i, float *world)
{
    float tmp[16];
    float scale = 0.2f * m->f6c8[i];
    mat4_translation(world, m->x[i], m->y[i], m->z[i]);
    mat4_scaling(tmp, -scale, scale, scale);
    mat4_mul(world, tmp, world);
    mat4_rotation_y(tmp, m->f790[i]);
    mat4_mul(world, tmp, world);
}
