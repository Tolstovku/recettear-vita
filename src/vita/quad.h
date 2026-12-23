#ifndef OPENRECET_VITA_QUAD_H
#define OPENRECET_VITA_QUAD_H

#ifndef VITA_QUAD_BATCH
#define VITA_QUAD_BATCH 0
#endif

#include <vita2d.h>

typedef struct {
    vita2d_texture *tex;
    uint32_t width, height;
#ifdef VITA_OPAQUE_HSR
    /* 1 only when surface_pixels_opaque() proved the decoded source
     * all alpha 255.  Cleared with the struct on destroy and recomputed on
     * every sprite_load_impl assignment; 0 means unknown = not opaque. */
    unsigned char opaque;
#endif
} sprite_t;

typedef struct IDirect3DDevice8 {
    const sprite_t *bound;
    int color_op, src_blend, dst_blend;
    int bridge_dialogue_box;
    int min_filter,mag_filter;
} IDirect3DDevice8;

#include "d3d_states.h"
void vita_surface_frame_begin(void);
void vita_surface_target_finished(void);
unsigned vita_surface_errors(void);
int vita_quad_init(void);
void vita_quad_finish(void);
void IDirect3DDevice8_SetRenderState(IDirect3DDevice8 *device, int state, int value);
void IDirect3DDevice8_SetTextureStageState(IDirect3DDevice8 *device, int stage, int state, int op);
int sprite_load(IDirect3DDevice8 *device, const char *name, uint32_t width,
                uint32_t height, sprite_t *sprite);
int sprite_load_wrapped(const char *name, sprite_t *sprite);
int sprite_load_mipped(IDirect3DDevice8 *device, const char *name, uint32_t width,
                       uint32_t height, sprite_t *sprite);
void sprite_destroy(sprite_t *sprite);

#if defined(VITA_FAST_PAUSE_PRELOAD) && VITA_FAST_PAUSE_PRELOAD
/* VITA_FAST_PAUSE_PRELOAD: bounded, row-chunked creation of one texture
 * that is not visible to rendering until sprite_stage_commit().  The caller
 * (main/render thread only) calls begin once, copy_rows sequentially for
 * every row, then commit into a zeroed destination sprite_t (or abort on
 * failure/cancel).  No GPU call is ever made from a worker thread. */
typedef struct sprite_stage {
    vita2d_texture *tex;
    uint8_t *data;
    size_t pitch;
    size_t row_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t row;
#ifdef VITA_OPAQUE_HSR
    uint8_t opaque;
#endif
} sprite_stage;

int  sprite_stage_begin(sprite_stage *stage, uint32_t width, uint32_t height);
#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
/* Same, but tries the physically contiguous memory first. */
int  sprite_stage_begin_phycont(sprite_stage *stage, uint32_t width, uint32_t height);
#endif
int  sprite_stage_copy_rows(sprite_stage *stage, uint32_t row,
                            const uint8_t *src, uint32_t rows);
int  sprite_stage_commit(sprite_stage *stage, sprite_t *dst);
void sprite_stage_abort(sprite_stage *stage);
#endif
void render_quad_bind(IDirect3DDevice8 *device, const sprite_t *sprite);
void render_quad_state_setup(IDirect3DDevice8 *device);
void render_quad_draw_rotated(IDirect3DDevice8 *dev, float x, float y, float half,
                              float angle, const float uv[4], uint32_t color);
void render_quad_draw_rotated_rect(IDirect3DDevice8 *dev, float x, float y, float angle,
                                   const float dst[4], const float uv[4], uint32_t color);
void vita_draw_fan(IDirect3DDevice8 *dev, int triangles);
void render_quad_flush(IDirect3DDevice8 *device);

#if defined(VITA_SCENE_CACHE) && VITA_SCENE_CACHE
struct scene_cache_stats;
/* Snapshot cache counters/retained bytes before vita_quad_finish() frees. */
void vita_quad_cache_stats(struct scene_cache_stats *out);
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
void vita_quad_cache_trim(void);
#endif
#endif

#if VITA_QUAD_BATCH
/* Flush any deferred compatible UI draw before external GXM work, a target
 * switch, a texture mutation, or at the end of a UI section.  The
 * macro is a no-op when VITA_QUAD_BATCH == 0. */
void vita_quad_batch_flush(void);
/* Called by the common sceGxmDraw wrapper before every external direct draw;
 * skipped during the batcher's own emit (re-entrancy guard). */
void vita_quad_batch_pre_draw(void);
#else
#define vita_quad_batch_flush() ((void)0)
#endif

#endif
