#pragma once
/* VITA_GPU_TRANSFORM: CPU side of the surface_wvp_v program, free of
 * GXM so host tests can check it against surface_prep.
 * The program computes the clip position and fog that surface_prep writes
 * into each 80-byte surface_vertex; colour comes from the reuse cache.
 * The CPU keeps the near-plane classification. A draw goes to the GPU only
 * when every vertex is on or in front of the near plane; any other draw
 * keeps the CPU path (surface_split) unchanged. */
#include "surface_prep.h"

/* Default uniform buffer layout, from the Sony GXP reflection
 * (wvp: resource 0, 4 x float4; fog_params: 16; fog_color: 20). */
enum { SURFACE_GPU_WVP = 0, SURFACE_GPU_FOG_PARAMS = 16, SURFACE_GPU_FOG_COLOR = 20, SURFACE_GPU_UNIFORMS = 24 };

static inline void surface_gpu_pack(const surface_prep_in *in, float u[SURFACE_GPU_UNIFORMS])
{
    memcpy(u + SURFACE_GPU_WVP, in->wvp, 16 * sizeof *u);
    u[SURFACE_GPU_FOG_PARAMS + 0] = in->fog.start;
    u[SURFACE_GPU_FOG_PARAMS + 1] = in->fog.end;
    u[SURFACE_GPU_FOG_PARAMS + 2] = in->fog_enabled && in->fog.enabled;
    u[SURFACE_GPU_FOG_PARAMS + 3] = in->fog.end == in->fog.start;
    for (int k = 0; k < 3; k++) u[SURFACE_GPU_FOG_COLOR + k] = ((in->fog.argb >> (16 - 8 * k)) & 255) / 255.f;
    u[SURFACE_GPU_FOG_COLOR + 3] = 0;
}

/* Same expressions and order as surface_prep's p[2] and p[3], so the
 * classification is bit-identical to the CPU path's. */
static inline int surface_gpu_inside(const surface_prep_in *in)
{
#ifdef VITA_PREP_NEON
    return surface_neon_gpu_inside(in);
#else
    const float *wvp = in->wvp;
    int inside = 0;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        float z = v->x*wvp[2]+v->y*wvp[6]+v->z*wvp[10]+wvp[14];
        float w = v->x*wvp[3]+v->y*wvp[7]+v->z*wvp[11]+wvp[15];
        inside += z+w>=0;
    }
    return inside;
#endif
}

/* Stream 0 is the draw's geometry (x,y,z,u,v; 20 bytes): draw_mesh's frame
 * copy or persistent copy, both built from the same mesh_t as
 * in->vertices (room.c draw_mesh, persist_build). The CPU path already relies
 * on this for its UVs; the program additionally reads x,y,z from it. */
