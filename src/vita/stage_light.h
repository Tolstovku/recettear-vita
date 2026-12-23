#pragma once
#include "scene1_maplight.h"

/* The light pulse reads the old draw counter. The animated texture
 * selector reads the incremented value later in the same draw. */
static inline int stage_begin_light(const stage_record_t *stage, int target, float phase,
                                    scene1_maplight_values_t *light, uint32_t *tick)
{
    int lit=scene1_maplight_compute(stage,target,phase,light);
    ++*tick;
    return lit;
}

#include <math.h>
#include "mesh.h"
#include "surface_clamp.h"

static inline float inverse_length(float x, float y, float z)
{
    float n = x*x + y*y + z*z;
    return n > 0 ? 1.f / sqrtf(n) : 0.f;
}


/* Animated and static objects can scale their axes independently.
 * The signed cofactor matrix is proportional to the inverse transpose.
 * The positive scale factor cancels when normalizing the normal. */
static inline void object_normal_matrix(float out[16],const float m[16])
{
    for(int i=0;i<3;i++) for(int j=0;j<3;j++) {
        int a=4*((i+1)%3), b=4*((i+2)%3), c=(j+1)%3, d=(j+2)%3;
        out[4*i+j]=m[a+c]*m[b+d]-m[a+d]*m[b+c];
    }
    float det=m[0]*out[0]+m[1]*out[1]+m[2]*out[2];
    if(det<0)
        for(int i=0;i<3;i++) for(int j=0;j<3;j++) out[4*i+j]*=-1;
}

/* Stage transforms consist of a reflected uniform scale and a rotation.
 * Normalization cancels the common scale from the inverse transpose. */
static inline void stage_vertex_color(const scene1_maplight_values_t *light,
                                      const float *world, const mesh_vertex *v,
                                      const float emission[3], float inv, float rgb[3])
{
    float dot=0;
    if (light) {
        const float *d=light->direction;
        float n[3];
        for (int k=0;k<3;k++)
            n[k]=v->nx*world[k]+v->ny*world[4+k]+v->nz*world[8+k];
        dot=surface_max0(-(n[0]*d[0]+n[1]*d[1]+n[2]*d[2])*inv*inverse_length(n[0],n[1],n[2]));
    }
    for (int k=0;k<3;k++) {
        float c=((v->diffuse>>(16-8*k))&255)/255.f;
        if (light) c=c*(light->ambient[k]+light->diffuse[k]*dot)+emission[k];
        rgb[k]=surface_clamp01(c);
    }
}
