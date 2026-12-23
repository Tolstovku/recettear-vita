#pragma once
#include "tables_stage.h"
#include "scene1_render.h"

/* Diagnostic only. Retail 405d70 projects the stage point through
 * 490c78, truncates view Z to an integer and rejects nonnegative Z.
 * The sun and flare require positive 1 - distance / 448 (519388).
 * Moon uses only the depth gate. Do not invent art for null slot 100. */
static inline int sky_sprite_candidate(const stage_record_t *r,
                                       const float *view, const float *projection)
{
    if (!r || (!r->moonpos_set && !r->sunpos_mode)) return 0;
    const float *p = r->sun_pos;
    float z = p[0]*view[2]+p[1]*view[6]+p[2]*view[10]+view[14];
    if (!(z <= -1.f)) return 0;
    if (r->moonpos_set) return 1;
    float x, y;
    scene1_project_world_mat(view, projection, p[0],p[1],p[2], &x,&y,NULL);
    x -= 320.f;
    y -= 240.f;
    return x*x + y*y < 448.f*448.f;
}
