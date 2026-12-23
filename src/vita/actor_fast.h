#ifndef OPENRECET_VITA_ACTOR_FAST_H
#define OPENRECET_VITA_ACTOR_FAST_H
/* VITA_ACTOR_FAST: cheaper CPU work per actor, shadow and stage
 * object with bit-identical vertices, state and order.  Main thread only.
 * Nothing here points into GPU-visible memory. */
#include <stdint.h>
#include <string.h>
#include "../dungeon_objects.h"
#include "../math3d.h"

/* ---- live stage objects, listed once per picture ----------------------
 * Valid only between begin and end (vita_draw_room): the simulation, the only
 * writer of g_dobj, does not run there.  Outside it every slot is visited. */
extern int16_t vaf_dobj_index[DOBJ_COUNT];
extern int vaf_dobj_count;              /* -1 = not listed */

static inline void vaf_dobj_begin(void)
{
    int n = 0;
    for (int i = 0; i < DOBJ_COUNT; i++) {
        if (g_dobj[i].i[DOBJ_KIND] == -1 || g_dobj[i].i[DOBJ_STATE] == 3) continue;
        vaf_dobj_index[n++] = (int16_t)i;
    }
    vaf_dobj_count = n;
}
static inline void vaf_dobj_end(void) { vaf_dobj_count = -1; }
static inline int vaf_dobj_total(void)
{
    return vaf_dobj_count < 0 ? DOBJ_COUNT : vaf_dobj_count;
}
static inline int vaf_dobj_at(int n)
{
    return vaf_dobj_count < 0 ? n : vaf_dobj_index[n];
}

/* ---- matrices ---------------------------------------------------------- */
/* mat4_mul(Scaling(sx,sy,sz), Translation(x,y,z)).  The + 0.0f reproduces the
 * sums' -0 -> +0; anything not finite takes the general product. */
static inline void vaf_scale_translate(float out[16], float sx, float sy, float sz,
                                       float x, float y, float z)
{
    if (!(sx*0.0f + sy*0.0f + sz*0.0f + x*0.0f + y*0.0f + z*0.0f == 0.0f)) {
        float s[16], t[16];
        mat4_translation(t, x, y, z);
        mat4_scaling(s, sx, sy, sz);
        mat4_mul(out, s, t);
        return;
    }
    memset(out, 0, 16 * sizeof *out);
    out[0] = sx + 0.0f; out[5] = sy + 0.0f; out[10] = sz + 0.0f;
    out[12] = x + 0.0f; out[13] = y + 0.0f; out[14] = z + 0.0f; out[15] = 1.0f;
}

/* The blob projection depends only on the floor normal (light and plane point
 * are constants); most of a floor shares one.  Keyed on all its bits. */
static inline const float *vaf_shadow_projection(const float n[3])
{
    static float key[3], sh[16];
    static int valid;
    if (!valid || memcmp(key, n, sizeof key) != 0) {
        const float point[3] = { 0.0f, 0.2f, 0.0f };
        const float light[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
        float plane[4];
        plane_from_point_normal(plane, point, n);
        mat4_shadow(sh, light, plane);
        memcpy(key, n, sizeof key);
        valid = 1;
    }
    return sh;
}
static inline void vaf_shadow_world(float out[16], float x, float y, float z,
                                    float s, const float n[3])
{
    float w1[16];
    vaf_scale_translate(w1, -s, s, s, x, y, z);
    mat4_mul(out, vaf_shadow_projection(n), w1);
}
#endif
