#pragma once
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "scene1_fog.h"
#include "surface_clamp.h"

typedef struct { float p[4], uv[4], scale[4], bias[4], fog[4]; } surface_vertex;
_Static_assert(sizeof(surface_vertex)==80, "GXM surface layout");

/* The base and TGA walkers inherit TEXTURE x DIFFUSE. Water and
 * hikari instead use TEXTURE x TFACTOR, even for a zero vertex alpha. */
static inline float stage_alpha(int pass, uint32_t diffuse, float factor)
{
    return pass==0 || pass==1 ? (diffuse>>24)/255.f : factor;
}

static inline float surface_fog(scene1_fog_values fog, float depth)
{
    if (!fog.enabled) return 0;
    if (fog.end == fog.start) return depth >= fog.end;
    return surface_clamp01((depth-fog.start)/(fog.end-fog.start));
}

/* Stage 0 ARG1 is diffuse and ARG2 is texture. Factor each channel
 * into texture * scale + bias. Fog affects RGB only. */
static inline void surface_channel(int mode, float diffuse,
                                   float *scale, float *bias)
{
    float a=0, b=0;
    switch ((mode%7+7)%7) {
        case 0: b=diffuse; break;
        case 1: a=diffuse; break;
        case 2: a=2*diffuse; break;
        case 3: a=1; b=diffuse; break;
        case 4: a=1; b=diffuse-.5f; break;
        case 5: a=-1; b=diffuse; break;
        case 6: a=1-diffuse; b=diffuse; break;
    }
    *scale=a;
    *bias=b;
}

static inline float surface_distance(const surface_vertex *v)
{
    return v->p[2]+v->p[3];
}

static inline surface_vertex surface_edge(const surface_vertex *a, const surface_vertex *b)
{
    float da=surface_distance(a), db=surface_distance(b);
    float t=da/(da-db);
    float x[20], y[20];
    memcpy(x,a,sizeof x);
    memcpy(y,b,sizeof y);
    for (int k=0;k<20;k++) x[k]+=t*(y[k]-x[k]);
    surface_vertex v;
    memcpy(&v,x,sizeof v);
    v.p[2]=-v.p[3];
    return v;
}

/* Use inside-to-outside interpolation for either winding. */
static inline int surface_clip(const surface_vertex *v, const uint16_t *idx, surface_vertex *out)
{
    int n=0;
    for (int i=0,j=2;i<3;j=i++) {
        const surface_vertex *a=v+idx[j], *b=v+idx[i];
        float da=surface_distance(a), db=surface_distance(b);
        if (da>0 && db<0) out[n++]=surface_edge(a,b);
        if (da<0 && db>0) out[n++]=surface_edge(b,a);
        if (db>=0) out[n++]=*b;
    }
    return n;
}
