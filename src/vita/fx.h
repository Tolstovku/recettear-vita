#pragma once
#include "quad.h"

typedef float D3DMATRIX[16];
typedef vita2d_texture IDirect3DBaseTexture8;
typedef vita2d_texture IDirect3DTexture8;
typedef unsigned UINT;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
/* One two-triangle strip (four XYZ|DIFFUSE|TEX1 vertices), drawn exactly as
 * SetTransform(WORLD) + DrawPrimitiveUP.  0 = the caller must do that itself. */
int vita_shadow_blob(IDirect3DDevice8 *, const float world[16], const void *quad);
#endif
void IDirect3DDevice8_SetTexture(IDirect3DDevice8 *, int, vita2d_texture *);
void IDirect3DDevice8_SetTransform(IDirect3DDevice8 *, int, const D3DMATRIX *);
void IDirect3DDevice8_DrawPrimitiveUP(IDirect3DDevice8 *, int, unsigned, const void *, unsigned);
void vita_draw_effects(const float *view);

#include "mesh.h"
void vita_prepass_mesh(const mesh_t *mesh);
