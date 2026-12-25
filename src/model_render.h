/*
 * model_render — the model enemies' draw (FUN_00456d48 → FUN_00404a20): the
 * enemy records with +0x20 == 1 draw their xfile2 model, posed like their
 * anchors (model_anchor_pose), through retail's unlit skinning shaders
 * (D3DINDEXEDVS: oD0 = the vertex colour, oT0 = uv; findings
 * skinned-mesh-render.md).  The port blends on the CPU — Σ w · (v · offset ·
 * combined) into world space — and draws with FFP lighting off.  COLOROP
 * MODULATE (ADDSIGNED while +0x1c is set); with +0x3dc < 255 the alpha comes
 * from TEXTUREFACTOR.
 */
#ifndef OPENRECET_MODEL_RENDER_H
#define OPENRECET_MODEL_RENDER_H

#include <stdint.h>

#if defined(_WIN32) || defined(__vita__)
struct IDirect3DDevice8;

/* FUN_00473c15's model loads: the models of the roster's kinds (after the
 * texture-cache clear) */
#ifdef __vita__
void model_render_unload(void);
#endif
void model_render_load(struct IDirect3DDevice8 *dev, const int32_t present[100]);
#ifdef __vita__
/* 1: this model was wanted but could not be loaded, its enemy is invisible */
int model_render_failed(int model);
#endif

/* FUN_00403ca7, run by every skinned-model load (FUN_00403b6e): device
 * states that stay set — dither, Z, no specular, normalised normals,
 * COLORVERTEX off, alpha blend SRCALPHA / INVSRCALPHA, ALPHATESTENABLE on,
 * ALPHAOP MODULATE (its projection and VS constant writes are redone every
 * frame) */
#ifdef __vita__
#include "mesh.h"
#include "actor_table.h"
/* Borrowed until the next pose. Copy vertices into the frame pool before then. */
int model_render_pose_mesh(actor_t *actor, mesh_t *out);
void vita_model_draw(struct IDirect3DDevice8 *dev, actor_t *actor, int pass);
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
/* VITA_MODEL_FAST: pose/bind once per actor, then snapshot only the
 * constant per-xmesh skin palette and fallback matrix for worker jobs. */
typedef struct model_fast_actor {
    int model;
    const mesh_t *mesh;
    const void *hier;
    const void *gfx;
    int xf_mesh_count;
    int submesh_count;
} model_fast_actor;
int model_render_fast_begin(actor_t *actor, model_fast_actor *out);
int model_render_fast_palette(const model_fast_actor *fa, int xmesh,
                              int *skin_count_out,
                              const void **influences_out,
                              int *influence_count_out,
                              float palette_out[64][16],
                              float fallback_out[16],
                              int *fallback_valid);
void vita_model_draw_pass_begin(struct IDirect3DDevice8 *dev, int pass);
void vita_model_draw_pass_add(struct IDirect3DDevice8 *dev, actor_t *actor, int pass);
void vita_model_draw_pass_end(struct IDirect3DDevice8 *dev, int pass);
#endif
#else
void model_render_loader_state(struct IDirect3DDevice8 *dev);
#endif

/* FUN_00459dfd's actor passes: 0 = the opaque ones (+0x3dc 255, from
 * FUN_004552d0), 1 = the rest unless +0xaf4 > 0 (from FUN_00456f56) */
void model_render_pass(struct IDirect3DDevice8 *dev, int pass);
#endif

#endif /* OPENRECET_MODEL_RENDER_H */
