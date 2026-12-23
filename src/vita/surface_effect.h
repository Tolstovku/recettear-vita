#pragma once
#include "surface_math.h"
#include "d3d_states.h"

/* CPU hot-loop optimisations (enabled with VITA_PREP_NEON;
 * without it the exact reference scalar loops are compiled).  The lookups below replace runtime u/255.f divides
 * with the correctly rounded results of that same IEEE division. */
#if defined(VITA_PREP_NEON) && VITA_PREP_NEON
#define NEON_KERNELS 1
#else
#define NEON_KERNELS 0
#endif

#if NEON_KERNELS
/* Correctly rounded (float)u / 255.f for every uint8_t u.  A multiply by
 * 1.f/255.f differs by one ulp for 126 of the 256 values, so it is not
 * used.  All 256 entries were checked against the division. */
#define NEON_S255(n) ((float)(n) / 255.f)
#define NEON_B8(n) \
    NEON_S255(n), NEON_S255((n)+1), NEON_S255((n)+2), NEON_S255((n)+3), \
    NEON_S255((n)+4), NEON_S255((n)+5), NEON_S255((n)+6), NEON_S255((n)+7)
static const float byte_over_255[256] __attribute__((unused)) = {
    NEON_B8(0),   NEON_B8(8),   NEON_B8(16),  NEON_B8(24),
    NEON_B8(32),  NEON_B8(40),  NEON_B8(48),  NEON_B8(56),
    NEON_B8(64),  NEON_B8(72),  NEON_B8(80),  NEON_B8(88),
    NEON_B8(96),  NEON_B8(104), NEON_B8(112), NEON_B8(120),
    NEON_B8(128), NEON_B8(136), NEON_B8(144), NEON_B8(152),
    NEON_B8(160), NEON_B8(168), NEON_B8(176), NEON_B8(184),
    NEON_B8(192), NEON_B8(200), NEON_B8(208), NEON_B8(216),
    NEON_B8(224), NEON_B8(232), NEON_B8(240), NEON_B8(248),
};
#undef NEON_B8
#undef NEON_S255
#endif

enum { SURFACE_OVER, SURFACE_ALPHA_ADD, SURFACE_ADD, SURFACE_MULTIPLY,
       SURFACE_INVERSE, SURFACE_ALPHA_INVERSE, SURFACE_ALPHA_MASK, SURFACE_PROGRAMS };

static inline int effect_blend(int src,int dst)
{
    if (src==D3DBLEND_ONE && dst==D3DBLEND_ONE) return SURFACE_ADD;
    if (src==D3DBLEND_SRCALPHA && dst==D3DBLEND_ONE) return SURFACE_ALPHA_ADD;
    if (src==D3DBLEND_ZERO && dst==D3DBLEND_SRCCOLOR) return SURFACE_MULTIPLY;
    if (src==D3DBLEND_ZERO && dst==D3DBLEND_INVSRCCOLOR) return SURFACE_INVERSE;
    if (src==D3DBLEND_SRCALPHA && dst==D3DBLEND_INVSRCCOLOR) return SURFACE_ALPHA_INVERSE;
    if (src==D3DBLEND_ZERO && dst==D3DBLEND_INVSRCALPHA) return SURFACE_ALPHA_MASK;
    if ((!src || src==D3DBLEND_SRCALPHA) && (!dst || dst==D3DBLEND_INVSRCALPHA))
        return SURFACE_OVER;
    return -1;
}

static inline int effect_color(surface_vertex *s,uint32_t argb,int op)
{
#if NEON_KERNELS
    s->fog[3]=1;
    s->scale[3]=byte_over_255[argb>>24];
    float r=byte_over_255[(argb>>16)&255u];
    float g=byte_over_255[(argb>>8)&255u];
    float b=byte_over_255[argb&255u];
    switch(op) {
    case 0: case D3DTOP_MODULATE:
        s->scale[0]=r; s->scale[1]=g; s->scale[2]=b; break;
    case D3DTOP_MODULATE2X:
        s->scale[0]=2*r; s->scale[1]=2*g; s->scale[2]=2*b; break;
    case D3DTOP_MODULATE4X:
        s->scale[0]=4*r; s->scale[1]=4*g; s->scale[2]=4*b; break;
    case D3DTOP_ADD:
        s->scale[0]=1; s->scale[1]=1; s->scale[2]=1;
        s->bias[0]=r; s->bias[1]=g; s->bias[2]=b; break;
    case D3DTOP_ADDSIGNED:
        s->scale[0]=1; s->scale[1]=1; s->scale[2]=1;
        s->bias[0]=r-.5f; s->bias[1]=g-.5f; s->bias[2]=b-.5f; break;
    default: return -1;
    }
    return 0;
#else
    s->fog[3]=1;
    s->scale[3]=(argb>>24)/255.f;
    for (int k=0;k<3;k++) {
        float c=((argb>>(16-8*k))&255)/255.f;
        switch(op) {
        case 0: case D3DTOP_MODULATE: s->scale[k]=c; break;
        case D3DTOP_MODULATE2X: s->scale[k]=2*c; break;
        case D3DTOP_MODULATE4X: s->scale[k]=4*c; break;
        case D3DTOP_ADD: s->scale[k]=1; s->bias[k]=c; break;
        case D3DTOP_ADDSIGNED: s->scale[k]=1; s->bias[k]=c-.5f; break;
        default: return -1;
        }
    }
    return 0;
#endif
}

/* XYZ/DIFFUSE/TEX1 billboards have no normals. The character light's
 * ambient component modulates COLOR1 before ADD or ADDSIGNED. */
static inline int actor_color(surface_vertex *s,uint32_t argb,int op,const float *ambient)
{
    if (op!=D3DTOP_ADD && op!=D3DTOP_ADDSIGNED) return -1;
#if NEON_KERNELS
    s->fog[3]=1;
    s->scale[3]=byte_over_255[argb>>24];
    float c[3] = {
        byte_over_255[(argb>>16)&255u],
        byte_over_255[(argb>>8)&255u],
        byte_over_255[argb&255u]
    };
    const float half = op==D3DTOP_ADDSIGNED ? .5f : 0;
    for (int k=0;k<3;k++) {
        s->scale[k]=1;
        s->bias[k]=ambient ? c[k]*ambient[k]-half : c[k]-half;
    }
    return 0;
#else
    effect_color(s,argb,op);
    if (ambient) for (int k=0;k<3;k++) {
        float c=((argb>>(16-8*k))&255)/255.f;
        s->bias[k]=c*ambient[k]-(op==D3DTOP_ADDSIGNED ? .5f : 0);
    }
    return 0;
#endif
}

static inline void effect_triangle(uint16_t *idx,unsigned i)
{
    idx[0]=i+(i&1);
    idx[1]=i+1-(i&1);
    idx[2]=i+2;
}
