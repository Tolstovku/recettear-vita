#ifndef OPENRECET_VITA_TEXTURE_MATH_H
#define OPENRECET_VITA_TEXTURE_MATH_H
#include "d3d_states.h"
/* D3D8 stage math on unorm8 RGB. Alpha is independent. Round the half
 * step in signed addition toward the nearest even integer. */
static inline unsigned vita_stage_rgb(unsigned texel, unsigned diffuse, int op)
{
    int v;
    switch (op) {
    case D3DTOP_ADD: v = (int)texel + (int)diffuse; break;
    case D3DTOP_ADDSIGNED:
        v = (int)texel + (int)diffuse - 128;
        if (v > 0) v += v & 1;
        break;
    case D3DTOP_MODULATE4X: v = (4 * texel * diffuse + 127) / 255; break;
    case D3DTOP_MODULATE2X: v = (2 * texel * diffuse + 127) / 255; break;
    default: v = (texel * diffuse + 127) / 255; break;
    }
    return v < 0 ? 0u : v > 255 ? 255u : (unsigned)v;
}
#endif
