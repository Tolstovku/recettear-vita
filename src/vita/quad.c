#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
#include "wide_corner_hud.h"
#endif
#include "depth.h"
#include "fx.h"
#include "surface_program.h"
#include "surface_pool.h"
#include "room.h"
#include "render_quad.h"
#include "sprite_asset.h"
#include "vita_sprite.h"
#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
#include "pause_phycont.h"
#endif
#include "quad_batch.h"
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vert_jobs.h"
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "gpu_late_cut.h"
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#include "blend_batch.h"
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH && \
    defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE
/* Conservative no-op classification used only when VITA_BLEND_BATCH_LATE is
 * ON.  Unknown states return 0 (flush).  Depth states deliberately return 0:
 * IDirect3DDevice8_SetRenderState() emits GXM depth commands for them, so
 * they keep the normal ordered flush-before-state-change behaviour. */
static int blend_batch_texstate_unchanged(const IDirect3DDevice8 *device,
                                          int state, int op)
{
    return blend_batch_texstate_noop(state, op, device->color_op,
                                     device->min_filter, device->mag_filter);
}
static int blend_batch_blendstate_unchanged(const IDirect3DDevice8 *device,
                                            int state, int value)
{
    return blend_batch_blendstate_noop(state, value, device->src_blend,
                                       device->dst_blend);
}
#endif
#ifdef VITA_OPAQUE_HSR
#include "surface_opaque.h"
#include "surface_opaque_program.h"
#endif
#if VITA_SCENE_CACHE
#include "scene_cache.h"
#endif
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#ifdef VITA_NODISCARD_BLEND
#include "surface_keep_gxp.h"
#include "surface_nodiscard.h"
SceGxmFragmentProgram *surface_fp_keep[SURFACE_PROGRAMS];
uint32_t surface_nodiscard_draws, surface_stock_draws;
static SceGxmShaderPatcherId surface_keep_fi;
static int surface_registered_keep;
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#include "fillcut_gxm.h"
SceGxmFragmentProgram *fillcut_texture_fp[SURFACE_PROGRAMS];
SceGxmFragmentProgram *fillcut_tint_fp[SURFACE_PROGRAMS];
#endif

#if VITA_QUAD_BATCH
static quad_batch g_qb;
static uint64_t g_qb_texture_epoch = 1;
static const void *g_qb_target_epoch = (const void *)(uintptr_t)1;
static unsigned ui_errors;
static int g_qb_emitting;
static void quad_batch_flush_pending(void);

static void quad_batch_ensure_init(void)
{
    if (!g_qb.max_vertices) qb_reset(&g_qb, QB_MAX_VERTICES);
}

void vita_quad_batch_flush(void)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
    quad_batch_flush_pending();
}

/* Called by gxm_draw_hook.c before EVERY sceGxmDraw not emitted by the
 * batcher.  Re-entrant draws from the batcher's own merged/replay/single
 * emit path are guarded by g_qb_emitting and must not flush recursively. */
void vita_quad_batch_pre_draw(void)
{
    if (g_qb_emitting) return;
    quad_batch_ensure_init();
    quad_batch_flush_pending();
}

static SceGxmPrimitiveType quad_batch_primitive(int primitive)
{
    return primitive == QB_PRIMITIVE_TRIANGLE_STRIP
        ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP : SCE_GXM_PRIMITIVE_TRIANGLES;
}

/* Submit one non-batched draw exactly as the uncached draw_ui tail does.
 * Min/mag filter mutations on the local sampler were already attempted by
 * the caller; programs/texture/stream/draw keep the same short-circuit. */
static void quad_batch_emit_single(int blend, const SceGxmTexture *sampler,
                                   const void *vertices, unsigned count, int strip)
{
    SceGxmContext *ctx = vita2d_get_context();
    int saved_emitting = g_qb_emitting;
    g_qb_emitting = 1;
    sceGxmSetVertexProgram(ctx, surface_vp);
#ifdef VITA_NODISCARD_BLEND
    sceGxmSetFragmentProgram(ctx, surface_select_fp(blend, SURFACE_TARGET_ALPHA_UNUSED));
#else
    sceGxmSetFragmentProgram(ctx, surface_fp[blend]);
#endif
    if (sceGxmSetFragmentTexture(ctx, 0, sampler) < 0 ||
        sceGxmSetVertexStream(ctx, 0, vertices) < 0 ||
        sceGxmDraw(ctx, strip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP
                              : SCE_GXM_PRIMITIVE_TRIANGLES,
                   SCE_GXM_INDEX_FORMAT_U16, vita2d_get_linear_indices(), count) < 0)
        ++ui_errors;
    g_qb_emitting = saved_emitting;
}

#ifdef VITA_NODISCARD_BLEND
/* Depth state can change between queueing a batch and flushing it
 * (vita_depth_set does not flush). A no-discard program must never run with
 * depth writes on, so choose again from the state the draw will really use. */
static SceGxmFragmentProgram *quad_batch_program(const quad_batch_key *k)
{
    if (surface_depth_writes()) return surface_fp[k->blend_program];
    return (SceGxmFragmentProgram *)k->fragment_program;
}
#define QUAD_BATCH_PROGRAM(k) quad_batch_program(k)
#else
#define QUAD_BATCH_PROGRAM(k) (SceGxmFragmentProgram *)k->fragment_program
#endif

#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
/* Tint/texture programs are patched against surface_v and differ from the
 * stock selection; bind them with the matching uniform and restore the
 * stock post-draw bound program so later uncached draws see the same GXM
 * state as the stock path.  Any uniform-reservation failure falls back to
 * the stock/keep program for that draw. */
static int quad_batch_bind_fillcut(SceGxmContext *ctx, const quad_batch_key *k,
                                   int *used_tint)
{
    *used_tint = 0;
    if (k->fillcut_path == FILLCUT_PATH_TINT ||
        k->fillcut_path == FILLCUT_PATH_TEXTURE) {
        int path = k->fillcut_path;
        if (k->fillcut_depth_sensitive && surface_depth_writes())
            path = FILLCUT_PATH_STOCK;
        if (path == FILLCUT_PATH_TINT) {
            float tint[4];
            memcpy(tint, k->fillcut_tint, sizeof tint);
            sceGxmSetFragmentProgram(ctx,
                (SceGxmFragmentProgram *)k->fragment_program);
            if (fillcut_set_tint_uniform(ctx, tint) == 0) {
                *used_tint = 1;
                return 0;
            }
            sceGxmSetFragmentProgram(ctx, surface_fp[k->blend_program]);
            return 0;
        }
        if (path == FILLCUT_PATH_TEXTURE) {
            sceGxmSetFragmentProgram(ctx,
                (SceGxmFragmentProgram *)k->fragment_program);
            *used_tint = 1;
            return 0;
        }
        sceGxmSetFragmentProgram(ctx, surface_fp[k->blend_program]);
        return 0;
    }
    sceGxmSetFragmentProgram(ctx, QUAD_BATCH_PROGRAM(k));
    return 0;
}

static void quad_batch_restore_fillcut(SceGxmContext *ctx,
                                       const quad_batch_key *k, int used_tint)
{
    if (!used_tint) return;
    sceGxmSetVertexProgram(ctx, surface_vp);
    sceGxmSetFragmentProgram(ctx, surface_fp[k->blend_program]);
}

static void quad_batch_emit_single_fc(int blend,
                                      const SceGxmTexture *sampler,
                                      const void *vertices, unsigned count,
                                      int strip, int path,
                                      const float tint[4],
                                      SceGxmFragmentProgram *restore_fp)
{
    SceGxmContext *ctx = vita2d_get_context();
    int saved_emitting = g_qb_emitting;
    g_qb_emitting = 1;
    sceGxmSetVertexProgram(ctx, surface_vp);
    int used_special = 0;
    if (path == FILLCUT_PATH_TINT && fillcut_tint_fp[blend]) {
        sceGxmSetFragmentProgram(ctx, fillcut_tint_fp[blend]);
        if (fillcut_set_tint_uniform(ctx, tint) == 0) {
            used_special = 1;
        } else {
            sceGxmSetFragmentProgram(ctx, restore_fp);
        }
    } else if (path == FILLCUT_PATH_TEXTURE && fillcut_texture_fp[blend]) {
        sceGxmSetFragmentProgram(ctx, fillcut_texture_fp[blend]);
        used_special = 1;
    } else {
        sceGxmSetFragmentProgram(ctx, restore_fp);
    }
    if (sceGxmSetFragmentTexture(ctx, 0, sampler) < 0 ||
        sceGxmSetVertexStream(ctx, 0, vertices) < 0 ||
        sceGxmDraw(ctx, strip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP
                              : SCE_GXM_PRIMITIVE_TRIANGLES,
                   SCE_GXM_INDEX_FORMAT_U16, vita2d_get_linear_indices(),
                   count) < 0)
        ++ui_errors;
    if (used_special) {
        sceGxmSetVertexProgram(ctx, surface_vp);
        sceGxmSetFragmentProgram(ctx, restore_fp);
    }
    g_qb_emitting = saved_emitting;
}
#endif

static int quad_batch_try_merged(const quad_batch *b)
{
    const quad_batch_key *k = &b->key;
    SceGxmContext *ctx = vita2d_get_context();
    SceGxmTexture sampler;
    memcpy(&sampler, k->sampler, sizeof sampler);
    sceGxmSetVertexProgram(ctx, (SceGxmVertexProgram *)k->vertex_program);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    int used_tint = 0;
    quad_batch_bind_fillcut(ctx, k, &used_tint);
    int ok = sceGxmSetFragmentTexture(ctx, 0, &sampler) >= 0 &&
             sceGxmSetVertexStream(ctx, 0, b->vertices) >= 0 &&
             sceGxmDraw(ctx, quad_batch_primitive(k->primitive),
                        SCE_GXM_INDEX_FORMAT_U16, k->index_data, b->count) >= 0;
    quad_batch_restore_fillcut(ctx, k, used_tint);
    return ok;
#else
    sceGxmSetFragmentProgram(ctx, QUAD_BATCH_PROGRAM(k));
    return sceGxmSetFragmentTexture(ctx, 0, &sampler) >= 0 &&
           sceGxmSetVertexStream(ctx, 0, b->vertices) >= 0 &&
           sceGxmDraw(ctx, quad_batch_primitive(k->primitive),
                      SCE_GXM_INDEX_FORMAT_U16, k->index_data, b->count) >= 0;
#endif
}

/* Replay the original per-draw boundaries when the merged draw reports a
 * failure, so error accounting and attempt semantics match the uncached
 * path; if every span succeeds the transient batch failure is recovered. */
static void quad_batch_flush_pending(void)
{
    if (!g_qb.active) return;
    quad_batch b = g_qb;
    qb_clear(&g_qb);
    int saved_emitting = g_qb_emitting;
    g_qb_emitting = 1;
    if (quad_batch_try_merged(&b)) { g_qb_emitting = saved_emitting; return; }
    const quad_batch_key *k = &b.key;
    SceGxmContext *ctx = vita2d_get_context();
    SceGxmTexture sampler;
    memcpy(&sampler, k->sampler, sizeof sampler);
    sceGxmSetVertexProgram(ctx, (SceGxmVertexProgram *)k->vertex_program);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    int used_tint = 0;
    quad_batch_bind_fillcut(ctx, k, &used_tint);
#else
    sceGxmSetFragmentProgram(ctx, QUAD_BATCH_PROGRAM(k));
#endif
    for (unsigned i = 0; i < b.span_count; i++) {
        if (sceGxmSetFragmentTexture(ctx, 0, &sampler) < 0 ||
            sceGxmSetVertexStream(ctx, 0, b.spans[i].base) < 0 ||
            sceGxmDraw(ctx, quad_batch_primitive(k->primitive),
                       SCE_GXM_INDEX_FORMAT_U16, k->index_data,
                       b.spans[i].count) < 0)
            ++ui_errors;
    }
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    quad_batch_restore_fillcut(ctx, k, used_tint);
#endif
    g_qb_emitting = saved_emitting;
}

static quad_batch_key quad_batch_make_key(IDirect3DDevice8 *dev, int blend,
                                          const SceGxmTexture *sampler, int strip)
{
    quad_batch_key k;
    memset(&k, 0, sizeof k);
    k.sprite = dev->bound;
    k.texture = dev->bound->tex;
    k.texture_generation = g_qb_texture_epoch;
    _Static_assert(sizeof(SceGxmTexture) == sizeof k.sampler,
                   "SceGxmTexture must be 16 bytes");
    memcpy(k.sampler, sampler, sizeof k.sampler);
    k.vertex_program = surface_vp;
    k.fragment_program = surface_fp[blend];
    k.index_data = vita2d_get_linear_indices();
    k.uniforms = (const void *)(uintptr_t)0;
    k.clip = (const void *)(uintptr_t)0;
    k.target = g_qb_target_epoch;
    k.blend_src = (uint32_t)dev->src_blend;
    k.blend_dst = (uint32_t)dev->dst_blend;
    k.blend_program = (uint32_t)blend;
    k.color_op = (uint32_t)dev->color_op;
    k.min_filter = (uint32_t)dev->min_filter;
    k.mag_filter = (uint32_t)dev->mag_filter;
    k.cull = 0;
    k.depth_test = (uint32_t)vita_depth.test;
    k.depth_write = (uint32_t)vita_depth.write;
    k.stencil = 0;
    k.primitive = strip ? QB_PRIMITIVE_TRIANGLE_STRIP : QB_PRIMITIVE_TRIANGLES;
    k.index_format = QB_INDEX_U16;
    k.linear_indices = 1;
    k.strip = strip;
    return k;
}
#endif

#ifdef VITA_OPAQUE_HSR
/* Opacity is decided once, from the decoded pixels, when a texture is
 * created. Scene-cache clones share the pixel address, so they find the same
 * answer without reading slow GPU memory. Creation always rewrites the entry
 * for its address, so a reused address cannot keep an old answer. A full
 * table means unknown, which keeps the stock program. */
static struct { const void *data; unsigned char opaque; } g_opacity[1024];
static unsigned g_opacity_count;

static void texture_opacity_set(const vita2d_texture *tex, int opaque)
{
    const void *data = sceGxmTextureGetData(&tex->gxm_tex);
    unsigned i = 0;
    while (i < g_opacity_count && g_opacity[i].data != data) ++i;
    if (i == g_opacity_count) { /* absent already means not opaque */
        if (!opaque || i == sizeof g_opacity / sizeof g_opacity[0]) return;
        ++g_opacity_count;
    }
    g_opacity[i].data = data;
    g_opacity[i].opaque = opaque != 0;
}

static unsigned char texture_opacity_get(const vita2d_texture *tex)
{
    const void *data = sceGxmTextureGetData(&tex->gxm_tex);
    for (unsigned i = 0; i < g_opacity_count; ++i)
        if (g_opacity[i].data == data) return g_opacity[i].opaque;
    return 0;
}
#endif

#if VITA_SCENE_CACHE
static scene_cache g_scene_cache;
static int g_scene_cache_ready;

static void *scene_cache_load_impl(const char *name, int mips,
                                   uint32_t *out_w, uint32_t *out_h,
                                   uint64_t *out_bytes, void *user)
{
    (void)user;
    sprite_image image = {0};
    if (!sprite_asset_load(name, name, &image))
        return NULL;
    vita_sprite resource = {0};
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
    int ok = mips == 3 ? vita_sprite_create_swizzled(&resource, image.pixels, image.width, image.height)
                  : mips == 2 ? vita_sprite_create_wrapped(&resource, image.pixels, image.width, image.height)
                  : mips ? vita_sprite_create_mipped(&resource, image.pixels, image.width, image.height)
                  : vita_sprite_create(&resource, image.pixels, image.width, image.height);
#else
    int ok = mips == 2 ? vita_sprite_create_wrapped(&resource, image.pixels, image.width, image.height)
                  : mips ? vita_sprite_create_mipped(&resource, image.pixels, image.width, image.height)
                  : vita_sprite_create(&resource, image.pixels, image.width, image.height);
#endif
#ifdef VITA_OPAQUE_HSR
    if (ok && resource.texture)
        texture_opacity_set(resource.texture,
            surface_pixels_opaque(image.pixels, image.width, image.height));
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (ok && resource.texture)
        fillcut_texinfo_cache_register(
            sceGxmTextureGetData(&resource.texture->gxm_tex),
            image.pixels, image.width, image.height);
#endif
    free(image.pixels);
    if (!ok || !resource.texture)
        return NULL;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
    if (mips && mips != 3 && image.width > 1 && image.height > 1 &&
        sceGxmTextureGetMipmapCount(&resource.texture->gxm_tex) <= 1)
#else
    if (mips && image.width > 1 && image.height > 1 &&
        sceGxmTextureGetMipmapCount(&resource.texture->gxm_tex) <= 1)
#endif
        fprintf(stderr, "sprite_load_mipped: using base level for '%s'\n", name);
    *out_w = image.width;
    *out_h = image.height;
    /* Resident-payload estimate (BGRA base level); actual mipped layouts
     * can differ and are reported as an estimate. */
    *out_bytes = (uint64_t)image.width * (uint64_t)image.height * 4u;
    return resource.texture;
}

/* Every owner gets its own descriptor clone; only immutable pixel
 * memory is shared through the private canonical texture.  Copy only the
 * SceGxmTexture descriptor state and leave data_UID/palette/render-target
 * ownership fields zero so freeing this descriptor never frees pixels. */
static void *scene_cache_clone_descriptor_impl(const void *canonical, void *user)
{
    (void)user;
    if (!canonical) return NULL;
    const vita2d_texture *src = (const vita2d_texture *)canonical;
    vita2d_texture *dst = (vita2d_texture *)malloc(sizeof *dst);
    if (!dst) return NULL;
    memset(dst, 0, sizeof *dst);
    dst->gxm_tex = src->gxm_tex;
    return dst;
}

static void scene_cache_release_descriptor_impl(void *descriptor, void *user)
{
    (void)user;
    free(descriptor);
}

/* Canonical pixel/texture release (eviction or shutdown only, after GPU
 * completion wait inside vita_sprite_destroy). */
static void scene_cache_release_impl(void *texture, uint32_t w, uint32_t h,
                                     void *user)
{
    (void)w; (void)h; (void)user;
    if (!texture) return;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    fillcut_texinfo_cache_forget(sceGxmTextureGetData(&((vita2d_texture *)texture)->gxm_tex));
#endif
    vita_sprite resource = {(vita2d_texture *)texture};
    vita_sprite_destroy(&resource);
}

static void scene_cache_ensure(void)
{
    if (g_scene_cache_ready) return;
    const scene_cache_ops ops = {
        scene_cache_load_impl, scene_cache_clone_descriptor_impl,
        scene_cache_release_descriptor_impl, scene_cache_release_impl, NULL
    };
    scene_cache_init(&g_scene_cache, &ops, SC_DEFAULT_MAX_ENTRIES,
                     SC_DEFAULT_MAX_BYTES);
    g_scene_cache_ready = 1;
}

#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
/* Release every cached texture that no sprite uses. */
void vita_quad_cache_trim(void)
{
    if (!g_scene_cache_ready) return;
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_flush_pending();
    g_qb_texture_epoch++;
#endif
    scene_cache_trim(&g_scene_cache);
}
#endif

void vita_quad_cache_stats(scene_cache_stats *out)
{
    scene_cache_get_stats(&g_scene_cache, out);
}
#endif

void sprite_destroy(sprite_t *sprite)
{
    if (!sprite) return;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* Pipeline mode: exactly this path.  Flush pending batches first so
         * every draw that can sample the texture is recorded before it is
         * tagged for retirement; no full finish or wait is issued here.  The
         * frame tag is the current frame, at least as late as any draw
         * flushed inside this function. */
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
        vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
        quad_batch_flush_pending();
        g_qb_texture_epoch++;
#endif
#if VITA_SCENE_CACHE
        if (sprite->tex && g_scene_cache_ready &&
            scene_cache_release(&g_scene_cache, sprite->tex)) {
            *sprite = (sprite_t){0};
            return;
        }
#endif
        if (sprite->tex) {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            const void *fc_data = sceGxmTextureGetData(&sprite->tex->gxm_tex);
#endif
            if (!frame_pipeline_retire_texture(sprite->tex))
                return; /* keep pointer if retirement could not be tracked */
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            fillcut_texinfo_cache_forget(fc_data);
#endif
        }
        *sprite = (sprite_t){0};
        return;
    }
#endif
#if LATE_PRESENT_ENABLED
    /* Could run inside the simulation window (worker load/scene reset).
     * Finish the pending previous frame before flushing any batch or
     * releasing/evicting a GPU-visible texture. */
    (void)late_present_hazard_fence();
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_flush_pending();
    g_qb_texture_epoch++;
#endif
#if VITA_SCENE_CACHE
    if (sprite->tex && g_scene_cache_ready &&
        scene_cache_release(&g_scene_cache, sprite->tex)) {
        *sprite = (sprite_t){0};
        return;
    }
#endif
    if (sprite->tex) {
        /* The batch flushes above may submit NEW GXM draws after the hazard
         * fence.  Wait unconditionally here so those draws can never sample
         * a texture freed below. */
        vita2d_wait_rendering_done();
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        fillcut_texinfo_cache_forget(sceGxmTextureGetData(&sprite->tex->gxm_tex));
#endif
        vita_sprite resource = {sprite->tex};
        vita_sprite_destroy_completed(&resource);
    }
    *sprite = (sprite_t){0};
}

#if defined(VITA_FAST_PAUSE_PRELOAD) && VITA_FAST_PAUSE_PRELOAD
/* VITA_FAST_PAUSE_PRELOAD: row-chunked pending texture staging.  All
 * functions run on the main/render thread; the pending texture is never bound
 * or drawn until sprite_stage_commit(), so no drawable GPU resource is ever
 * touched off-thread. */
static void sprite_stage_free_pending(vita2d_texture *tex)
{
    if (!tex) return;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    /* Same completion boundary as sprite_destroy(): finish an in-flight
     * frame (hazard fence preserves the pending swap in late-present mode)
     * before freeing the pending GXM memblock.  Only called on begin failure
     * or rare abort/cancel, never on the normal commit path. */
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* Pending staging texture was never published or submitted to GXM;
         * no GPU job can reference it, so freeing it needs no wait. */
        vita2d_free_texture(tex);
        return;
    }
#endif
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#else
    vita2d_wait_rendering_done();
#endif
    vita2d_free_texture(tex);
}

#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
static int stage_begin_in(sprite_stage *stage, uint32_t width, uint32_t height, int phycont);

int sprite_stage_begin(sprite_stage *stage, uint32_t width, uint32_t height)
{
    return stage_begin_in(stage, width, height, 0);
}

int sprite_stage_begin_phycont(sprite_stage *stage, uint32_t width, uint32_t height)
{
    return stage_begin_in(stage, width, height, 1);
}

static int stage_begin_in(sprite_stage *stage, uint32_t width, uint32_t height, int phycont)
#else
int sprite_stage_begin(sprite_stage *stage, uint32_t width, uint32_t height)
#endif
{
    if (!stage) return 0;
    memset(stage, 0, sizeof *stage);
#ifdef VITA_OPAQUE_HSR
    stage->opaque = 1;
#endif
    if (width == 0 || height == 0 || width > 4096 || height > 4096)
        return 0;
#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
    vita2d_texture *tex = phycont ? pause_phycont_texture(width, height) : NULL;
    if (!tex)
        tex = vita2d_create_empty_texture_format(
            width, height, SCE_GXM_TEXTURE_FORMAT_A8R8G8B8);
#else
    vita2d_texture *tex = vita2d_create_empty_texture_format(
        width, height, SCE_GXM_TEXTURE_FORMAT_A8R8G8B8);
#endif
    if (!tex) return 0;
#if defined(VITA_PAUSE_EARLY) && VITA_PAUSE_EARLY && \
    defined(VITA_CLEAR_TEXTURE_OWNERS) && VITA_CLEAR_TEXTURE_OWNERS
    /* Same two fields as vita_sprite_create(): vita2d leaves them unset. */
    tex->gxm_rtgt = NULL;
    tex->depth_UID = 0;
#endif
    const size_t row_bytes = (size_t)width * 4u;
    const size_t pitch = vita2d_texture_get_stride(tex);
    uint8_t *data = vita2d_texture_get_datap(tex);
    if (!data || pitch < row_bytes) {
        sprite_stage_free_pending(tex);
        return 0;
    }
    stage->tex = tex;
    stage->data = data;
    stage->pitch = pitch;
    stage->row_bytes = row_bytes;
    stage->width = width;
    stage->height = height;
    stage->row = 0;
    return 1;
}

int sprite_stage_copy_rows(sprite_stage *stage, uint32_t row,
                           const uint8_t *src, uint32_t rows)
{
    if (!stage || !stage->tex || !stage->data || !src || rows == 0 ||
        row != stage->row || row > stage->height ||
        rows > stage->height - row)
        return 0;
#ifdef VITA_OPAQUE_HSR
    if (stage->opaque &&
        !surface_pixels_opaque(src, stage->width, rows))
        stage->opaque = 0;
#endif
    if (stage->pitch == stage->row_bytes) {
        memcpy(stage->data + (size_t)row * stage->pitch, src,
               (size_t)rows * stage->row_bytes);
    } else {
        for (uint32_t y = 0; y < rows; ++y) {
            memcpy(stage->data + (size_t)(row + y) * stage->pitch,
                   src + (size_t)y * stage->row_bytes, stage->row_bytes);
        }
    }
    stage->row += rows;
    return 1;
}

int sprite_stage_commit(sprite_stage *stage, sprite_t *dst)
{
    if (!stage || !stage->tex || !dst || dst->tex != NULL ||
        stage->row != stage->height || stage->width == 0 ||
        stage->height == 0)
        return 0;
    vita2d_texture_set_filters(stage->tex, SCE_GXM_TEXTURE_FILTER_LINEAR,
                              SCE_GXM_TEXTURE_FILTER_LINEAR);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    fillcut_texinfo_cache_forget(sceGxmTextureGetData(&stage->tex->gxm_tex));
#endif
    dst->tex = stage->tex;
    dst->width = stage->width;
    dst->height = stage->height;
#ifdef VITA_OPAQUE_HSR
    dst->opaque = stage->opaque;
    texture_opacity_set(stage->tex, stage->opaque ? 1 : 0);
#endif
    memset(stage, 0, sizeof *stage);
    return 1;
}

void sprite_stage_abort(sprite_stage *stage)
{
    if (!stage || !stage->tex) return;
    /* Pending texture was never published/submitted, but abort is rare
     * (failure/cancel); use the same completion boundary as sprite_destroy
     * so freeing its GXM memblock can never race an in-flight frame. */
    sprite_stage_free_pending(stage->tex);
    memset(stage, 0, sizeof *stage);
}
#endif

static int sprite_load_impl(const char *name, sprite_t *sprite, int mips)
{
#if VITA_SCENE_CACHE
    sprite_destroy(sprite);
    scene_cache_ensure();
    uint32_t width = 0, height = 0;
    uint64_t bytes = 0;
    void *texture = scene_cache_acquire(&g_scene_cache, name, mips,
                                        &width, &height, &bytes);
    if (!texture)
        return 0;
    *sprite = (sprite_t){(vita2d_texture *)texture, width, height};
    vita2d_texture_set_filters(sprite->tex, SCE_GXM_TEXTURE_FILTER_LINEAR,
                              SCE_GXM_TEXTURE_FILTER_LINEAR);
#ifdef VITA_OPAQUE_HSR
    sprite->opaque = texture_opacity_get(sprite->tex);
#endif
    return 1;
#else
    sprite_destroy(sprite);
    sprite_image image = {0};
    if (!sprite_asset_load(name, name, &image))
        return 0;
    vita_sprite resource = {0};
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
    int ok = mips == 3 ? vita_sprite_create_swizzled(&resource, image.pixels, image.width, image.height)
                  : mips == 2 ? vita_sprite_create_wrapped(&resource, image.pixels, image.width, image.height)
                  : mips ? vita_sprite_create_mipped(&resource, image.pixels, image.width, image.height)
                  : vita_sprite_create(&resource, image.pixels, image.width, image.height);
#else
    int ok = mips == 2 ? vita_sprite_create_wrapped(&resource, image.pixels, image.width, image.height)
                  : mips ? vita_sprite_create_mipped(&resource, image.pixels, image.width, image.height)
                  : vita_sprite_create(&resource, image.pixels, image.width, image.height);
#endif
#ifdef VITA_OPAQUE_HSR
    if (ok)
        texture_opacity_set(resource.texture,
            surface_pixels_opaque(image.pixels, image.width, image.height));
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (ok && resource.texture)
        fillcut_texinfo_cache_register(
            sceGxmTextureGetData(&resource.texture->gxm_tex),
            image.pixels, image.width, image.height);
#endif
    free(image.pixels);
    if (ok) {
        *sprite = (sprite_t){resource.texture, image.width, image.height};
        vita2d_texture_set_filters(sprite->tex, SCE_GXM_TEXTURE_FILTER_LINEAR,
                                  SCE_GXM_TEXTURE_FILTER_LINEAR);
#ifdef VITA_OPAQUE_HSR
        sprite->opaque = texture_opacity_get(sprite->tex);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
        if (mips && mips != 3 && image.width > 1 && image.height > 1 &&
            sceGxmTextureGetMipmapCount(&sprite->tex->gxm_tex) <= 1)
#else
        if (mips && image.width > 1 && image.height > 1 &&
            sceGxmTextureGetMipmapCount(&sprite->tex->gxm_tex) <= 1)
#endif
            fprintf(stderr, "sprite_load_mipped: using base level for '%s'\n", name);
    }
    return ok;
#endif
}

int sprite_load(IDirect3DDevice8 *device, const char *name, uint32_t width,
                uint32_t height, sprite_t *sprite)
{
    (void)device;
    (void)width;
    (void)height;
    return sprite_load_impl(name, sprite, 0);
}

int sprite_load_mipped(IDirect3DDevice8 *device, const char *name, uint32_t width,
                       uint32_t height, sprite_t *sprite)
{
    (void)device;
    (void)width;
    (void)height;
    return sprite_load_impl(name, sprite, 1);
}

int sprite_load_wrapped(const char *name, sprite_t *sprite)
{
    return sprite_load_impl(name, sprite, 2);
}

#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
int sprite_load_swizzled(IDirect3DDevice8 *device, const char *name, uint32_t width,
                         uint32_t height, sprite_t *sprite)
{
    (void)device;
    (void)width;
    (void)height;
    return sprite_load_impl(name, sprite, 3);
}
#endif

void IDirect3DDevice8_SetTextureStageState(IDirect3DDevice8 *device, int stage, int state, int op)
{
    if (stage != 0) return;
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#if defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE
    if (!blend_batch_texstate_unchanged(device, state, op))
#endif
        vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    if (g_qb.active) {
        int changes = (state == D3DTSS_COLOROP && op != device->color_op) ||
                      (state == D3DTSS_MINFILTER && op != device->min_filter) ||
                      (state == D3DTSS_MAGFILTER && op != device->mag_filter);
        if (changes) quad_batch_flush_pending();
    }
#endif
    if (state == D3DTSS_COLOROP) device->color_op=op;
    if (state == D3DTSS_MINFILTER) device->min_filter=op;
    if (state == D3DTSS_MAGFILTER) device->mag_filter=op;
}

void render_quad_bind(IDirect3DDevice8 *device, const sprite_t *sprite)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    if (g_qb.active && (const void *)device->bound != (const void *)sprite)
        quad_batch_flush_pending();
#endif
    device->bound = sprite;
}

void render_quad_state_setup(IDirect3DDevice8 *device)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    quad_batch_flush_pending();
#endif
    vita2d_set_blend_mode_add(0);
    device->src_blend = D3DBLEND_SRCALPHA;
    device->dst_blend = D3DBLEND_INVSRCALPHA;
    device->color_op = D3DTOP_MODULATE;
    device->min_filter=device->mag_filter=D3DTEXF_LINEAR;
    device->bound = NULL;
    render_quad_reset();
}

#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
surface_pool frame_pipeline_surfaces[2];
surface_pool *frame_pipeline_surfaces_active = &frame_pipeline_surfaces[0];
#define surfaces (*frame_pipeline_surfaces_active)
static unsigned frame_pipeline_surfaces_frame;
#else
surface_pool surfaces;
#endif
#if !VITA_QUAD_BATCH
static unsigned ui_errors;
#endif

#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
int vita_room_shader_init(void)
{
    int rc=surface_setup();
#ifdef VITA_NODISCARD_BLEND
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (!rc)
        (void)fillcut_keep_setup_all(vita2d_get_shader_patcher(),
            (const SceGxmProgram *)surface_f_keep,
            (const SceGxmProgram *)surface_v,
            &surface_keep_fi,&surface_registered_keep,surface_fp_keep);
#else
    if (!rc)
        (void)surface_keep_setup((const SceGxmProgram *)surface_f_keep,
                                 (const SceGxmProgram *)surface_v,
                                 &surface_keep_fi,&surface_registered_keep);
#endif
#endif
    SceGxmShaderPatcher *patch=vita2d_get_shader_patcher();
    if (!rc && surface_wvp_setup(patch)<0) surface_wvp_release(patch);
#ifdef VITA_OPAQUE_HSR
    if (!rc) (void)surface_opaque_setup(patch,(const SceGxmProgram *)(const void *)surface_v);
#endif
    return rc;
}
#else
#if defined(VITA_NODISCARD_BLEND) || defined(VITA_OPAQUE_HSR)
int vita_room_shader_init(void)
{
    int rc=surface_setup();
#ifdef VITA_NODISCARD_BLEND
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (!rc)
        (void)fillcut_keep_setup_all(vita2d_get_shader_patcher(),
            (const SceGxmProgram *)surface_f_keep,
            (const SceGxmProgram *)surface_v,
            &surface_keep_fi,&surface_registered_keep,surface_fp_keep);
#else
    if (!rc)
        (void)surface_keep_setup((const SceGxmProgram *)surface_f_keep,
                                 (const SceGxmProgram *)surface_v,
                                 &surface_keep_fi,&surface_registered_keep);
#endif
#endif
#ifdef VITA_OPAQUE_HSR
    if (!rc) (void)surface_opaque_setup(vita2d_get_shader_patcher(),
        (const SceGxmProgram *)(const void *)surface_v);
#endif
    return rc;
}
#else
int vita_room_shader_init(void) { return surface_setup(); }
#endif
#endif
void vita_room_shader_finish(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain GPU-visible room resources while unsafe */
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    quad_batch_flush_pending();
#endif
    vita2d_wait_rendering_done();
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    vita_room_prep_shutdown();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() || frame_pipeline_surfaces_active != &frame_pipeline_surfaces[0] ||
        frame_pipeline_surfaces[0].count || frame_pipeline_surfaces[1].count) {
        surface_destroy(&frame_pipeline_surfaces[0]);
        surface_destroy(&frame_pipeline_surfaces[1]);
        frame_pipeline_surfaces_active = &frame_pipeline_surfaces[0];
        frame_pipeline_surfaces_frame = 0;
    } else {
        surface_destroy(&surfaces);
    }
#else
    surface_destroy(&surfaces);
#endif
#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
    surface_wvp_release(vita2d_get_shader_patcher());
#endif
#ifdef VITA_PERSISTENT_GEOMETRY
    vita_room_geometry_finish();
#endif
#ifdef VITA_OPAQUE_HSR
    surface_opaque_release(vita2d_get_shader_patcher());
#endif
#ifdef VITA_NODISCARD_BLEND
    surface_keep_release(vita2d_get_shader_patcher(),surface_keep_fi,&surface_registered_keep);
#endif
    surface_release();
}

void vita_room_gpu_idle(void);

void vita_surface_frame_begin(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_surfaces[0].min_page == 0) {
        /* 64 KiB lazy pages for the two live banks: steady dungeon frames
         * use only a few hundred KiB, keeping the second bank well inside
         * the 3 MiB pipeline memory budget without changing allocations.
         * surface_pool grows later pages as the table fills so capacity is
         * never below the stock 32 x 1 MiB table. */
        frame_pipeline_surfaces[0].min_page = 64u * 1024u;
        frame_pipeline_surfaces[1].min_page = 64u * 1024u;
    }
    if (frame_pipeline_is_active()) {
        int bank = frame_pipeline_begin_recording_frame();
        if (bank >= 0) {
            frame_pipeline_surfaces_active =
                &frame_pipeline_surfaces[bank & 1];
            unsigned frame = frame_pipeline_current_frame();
            if (frame != frame_pipeline_surfaces_frame) {
                /* before_prep already awaited the frame that last used this
                 * parity bank; clear offsets without a GPU wait. */
                surface_clear_offsets(&surfaces);
                frame_pipeline_surfaces_frame = frame;
            }
        } else {
            /* Unknown/refused lifecycle: leave offsets untouched so new
             * allocations append fresh bytes and never overwrite GPU data. */
            frame_pipeline_surfaces_active = &frame_pipeline_surfaces[0];
        }
    } else {
        late_present_hazard_fence();
        surface_clear_offsets(&frame_pipeline_surfaces[0]);
    }
#else
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    quad_batch_flush_pending();
    g_qb_target_epoch = (const void *)((uintptr_t)g_qb_target_epoch + 1);
#endif
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
    surface_reset(&surfaces);
#endif
    vita_room_gpu_idle();
    ui_errors=0;
}

/* The offscreen target has finished its GXM wait. Reuse its pages,
 * keeping submission failures visible until the final frame log. */
void vita_surface_target_finished(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* finish_target() already full-finished the offscreen pass at a
         * closed boundary; the display scene currently open has not yet
         * allocated from the live bank, so clearing offsets is safe without
         * hazard wait or pool reset. */
        surface_clear_offsets(&surfaces);
    }
#endif
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#else
    if (!frame_pipeline_is_active()) {
#if LATE_PRESENT_ENABLED
        late_present_hazard_fence();
#endif
        surface_clear_offsets(&surfaces);
    }
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    quad_batch_flush_pending();
    g_qb_target_epoch = (const void *)((uintptr_t)g_qb_target_epoch + 1);
#endif
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
    surface_reset(&surfaces);
#endif
    vita_room_gpu_idle();
}

unsigned vita_surface_errors(void) { return ui_errors; }

#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
/* Convert one cached render_quad vertex into a surface vertex.  Used by the
 * late-cut streaming path so filtering happens on cached data and each
 * surviving vertex is written to the mapped surface buffer once. */
static int ui_make_surface_vertex(const render_quad_vtx_t *q, int color_op,
                                  surface_vertex *v)
{
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
    const float ui_x = vita_wide_corner_hud_ui_x(
        q->x, vita_wide_corner_hud_x_offset());
    *v = (surface_vertex){.p={ui_x,
                              1.f-q->y/240.f,0,1},
                          .uv={q->u,q->v,0,1}};
#else
    *v = (surface_vertex){.p={(q->x-320.f)*(544.f/480.f)/480.f,
                              1.f-q->y/240.f,0,1},
                          .uv={q->u,q->v,0,1}};
#endif
    return effect_color(v, q->diffuse, color_op);
}
#endif

#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
/* Native-pixel bounding-box area of a prepared UI vertex list (same 960x544
 * mapping as the late-cut clip helper) for the Part C large-draw threshold. */
static float fillcut_ui_bbox_area(const surface_vertex *v, unsigned count)
{
    if (!v || !count) return 0.0f;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (unsigned i = 0; i < count; i++) {
        float w = v[i].p[3];
        if (w == 0.0f) w = 1.0f;
        float nx = v[i].p[0] / w;
        float ny = v[i].p[1] / w;
        float x = (nx * 0.5f + 0.5f) * 960.0f;
        float y = (0.5f - ny * 0.5f) * 544.0f;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    float w = x1 > x0 ? x1 - x0 : 0.0f;
    float h = y1 > y0 ? y1 - y0 : 0.0f;
    if (!isfinite(w) || !isfinite(h)) return 0.0f;
    return w * h;
}

static int fillcut_ui_filter(surface_vertex *v, unsigned *count, int strip,
                             int blend, const fillcut_texinfo *ti)
{
    if (!v || !count || !*count || !ti || !ti->valid) return 0;
    int prop = fillcut_draw_noop_prop(v, (int)*count, blend);
    if (!prop) return 0;
    if (strip) {
        if (*count < 3u) return 0;
        unsigned tris = *count - 2u;
        for (unsigned i = 0; i < tris; i++) {
            if (!fillcut_surface_triangle_grid_safe(ti, prop, &v[i],
                                                    &v[i + 1u], &v[i + 2u]))
                return 0;
        }
        *count = 0;
        return (int)tris;
    }
    unsigned dropped = 0;
    *count = fillcut_filter_triangles(v, *count, blend, ti, &dropped);
    return (int)dropped;
}

#endif

static void draw_ui(IDirect3DDevice8 *dev,const render_quad_vtx_t *buf,
                    unsigned count,int strip,int fan)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
    if (!dev->bound || !dev->bound->tex || !count) {
#if VITA_QUAD_BATCH
        quad_batch_ensure_init();
        quad_batch_flush_pending();
#endif
        return;
    }
    int blend=effect_blend(dev->src_blend,dev->dst_blend);
    if (blend<0 || count>65535) {
#if VITA_QUAD_BATCH
        quad_batch_ensure_init();
        quad_batch_flush_pending();
#endif
        ++ui_errors; return;
    }
    surface_vertex *vertices=surface_buffer(&surfaces,count*sizeof(*vertices));
    if (!vertices) {
#if VITA_QUAD_BATCH
        quad_batch_ensure_init();
        quad_batch_flush_pending();
#endif
        ++ui_errors; return;
    }
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    /* The pool is uncached: reading vertices back for the proofs costs about
     * 0.1 us per word.  Build and inspect them in cached memory, then copy. */
    static surface_vertex fillcut_scratch[1536];
    surface_vertex *fillcut_gpu_vertices = NULL;
    if (count <= sizeof fillcut_scratch / sizeof fillcut_scratch[0]) {
        fillcut_gpu_vertices = vertices;
        vertices = fillcut_scratch;
    }
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    /* Filtering happens on the cached render_quad buffer before any mapped
     * (uncached/CDRAM) surface store: only surviving vertices are written
     * sequentially, with bytes identical to convert-then-filter in place. */
    {
        unsigned out = 0;
        glc_clip clip = glc_clip_current();
        if (strip) {
            if (count < 3u) {
                for (unsigned i = 0; i < count; i++) {
                    const render_quad_vtx_t *q =
                        &buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
                    surface_vertex v;
                    if (ui_make_surface_vertex(q, dev->color_op, &v) < 0) {
#if VITA_QUAD_BATCH
                        quad_batch_ensure_init();
                        quad_batch_flush_pending();
#endif
                        ++ui_errors; return;
                    }
                    vertices[out++] = v;
                }
            } else {
                float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
                int all_noop = 1;
                for (unsigned i = 0; i < count; i++) {
                    const render_quad_vtx_t *q =
                        &buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
                    surface_vertex v;
                    if (ui_make_surface_vertex(q, dev->color_op, &v) < 0) {
#if VITA_QUAD_BATCH
                        quad_batch_ensure_init();
                        quad_batch_flush_pending();
#endif
                        ++ui_errors; return;
                    }
                    float x, y;
                    glc_ui_vertex_native(&v, &x, &y);
                    if (x < x0) x0 = x;
                    if (x > x1) x1 = x;
                    if (y < y0) y0 = y;
                    if (y > y1) y1 = y;
                    if (!glc_vertex_noop_rgb(blend, v.scale, v.bias))
                        all_noop = 0;
                }
                if (glc_surface_strip_keep(x0, y0, x1, y1, all_noop, clip)) {
                    for (unsigned i = 0; i < count; i++) {
                        const render_quad_vtx_t *q =
                            &buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
                        surface_vertex v;
                        if (ui_make_surface_vertex(q, dev->color_op, &v) < 0) {
#if VITA_QUAD_BATCH
                            quad_batch_ensure_init();
                            quad_batch_flush_pending();
#endif
                            ++ui_errors; return;
                        }
                        vertices[out++] = v;
                    }
                }
            }
        } else {
            unsigned groups = count / 3u;
            for (unsigned g = 0; g < groups; g++) {
                surface_vertex t[3];
                for (unsigned k = 0; k < 3; k++) {
                    unsigned i = 3u * g + k;
                    const render_quad_vtx_t *q =
                        &buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
                    if (ui_make_surface_vertex(q, dev->color_op, &t[k]) < 0) {
#if VITA_QUAD_BATCH
                        quad_batch_ensure_init();
                        quad_batch_flush_pending();
#endif
                        ++ui_errors; return;
                    }
                }
                if (glc_surface_triangle_keep(&t[0], &t[1], &t[2], blend, clip)) {
                    vertices[out++] = t[0];
                    vertices[out++] = t[1];
                    vertices[out++] = t[2];
                }
            }
            for (unsigned i = groups * 3u; i < count; i++) {
                const render_quad_vtx_t *q =
                    &buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
                surface_vertex tmp;
                if (ui_make_surface_vertex(q, dev->color_op, &tmp) < 0) {
#if VITA_QUAD_BATCH
                    quad_batch_ensure_init();
                    quad_batch_flush_pending();
#endif
                    ++ui_errors; return;
                }
            }
        }
        count = out;
    }
    if (!count) {
#if VITA_QUAD_BATCH
        quad_batch_ensure_init();
        quad_batch_flush_pending();
#endif
        return;
    }
#else
    for (unsigned i=0;i<count;i++) {
        const render_quad_vtx_t *q=&buf[fan ? (i%3 ? i/3+i%3 : 0) : i];
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
        const float ui_x = vita_wide_corner_hud_ui_x(
            q->x, vita_wide_corner_hud_x_offset());
        surface_vertex v={.p={ui_x,
                             1.f-q->y/240.f,0,1},.uv={q->u,q->v,0,1}};
#else
        surface_vertex v={.p={(q->x-320.f)*(544.f/480.f)/480.f,
                             1.f-q->y/240.f,0,1},.uv={q->u,q->v,0,1}};
#endif
        if (effect_color(&v,q->diffuse,dev->color_op)<0) {
#if VITA_QUAD_BATCH
            quad_batch_ensure_init();
            quad_batch_flush_pending();
#endif
            ++ui_errors; return;
        }
        vertices[i]=v;
    }
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#if VITA_QUAD_BATCH
    if (0) quad_batch_emit_single(0, 0, 0, 0, 0);
#endif
    SceGxmFragmentProgram *prog = surface_fp[blend];
    SceGxmFragmentProgram *fillcut_batch_fp = surface_fp[blend];
    SceGxmFragmentProgram *fillcut_restore_fp = NULL;
    fillcut_decision fillcut_dec = {.path = FILLCUT_PATH_STOCK,
                                    .keep_kind = FILLCUT_KEEP_NONE,
                                    .reason = FILLCUT_REFUSE_NONE};
    int fillcut_path = FILLCUT_PATH_STOCK;
    int fillcut_depth_sensitive = 1;
    int fillcut_large = 0;
    float fillcut_tint[4] = {0, 0, 0, 0};
    {
        float area = fillcut_ui_bbox_area(vertices, count);
        fillcut_large = area > (float)FILLCUT_LARGE_PIXELS;
        const fillcut_texinfo *ti = NULL;
        if (VITA_FILL_CUT_C && fillcut_large && dev->bound && dev->bound->tex)
            if (sceGxmTextureGetMipmapCount(&dev->bound->tex->gxm_tex) <= 1)
                ti = fillcut_texinfo_cache_lookup(
                    sceGxmTextureGetData(&dev->bound->tex->gxm_tex),
                    dev->bound->width, dev->bound->height);
        if (VITA_FILL_CUT_C && ti) {
            int dropped = fillcut_ui_filter(vertices, &count, strip, blend, ti);
            if (dropped > 0)
                fillcut_note_drop((uint64_t)dropped, FILLCUT_CLASS_HUD);
        }
        if (!count) {
#if VITA_QUAD_BATCH
            quad_batch_ensure_init();
            quad_batch_flush_pending();
#endif
            return;
        }
        fillcut_tex_proof tp = {0};
        if (dev->bound && dev->bound->tex)
            tp = fillcut_tex_proof_gxm(&dev->bound->tex->gxm_tex,
                                       dev->bound->opaque != 0);
        fillcut_proof proof;
        fillcut_proof_from_surface(&proof, &tp, vertices, (int)count, blend,
            vita_depth.test && vita_depth.write, fillcut_keep_mask(),
            fillcut_program_mask(fillcut_tint_fp),
            fillcut_program_mask(fillcut_texture_fp), 1);
        fillcut_dec = fillcut_decide(&proof, blend);
#if VITA_QUAD_BATCH
        /* Adding the constant tint colour to an open quad-batch key must not
         * split a run of stock-compatible quads: if a pending batch cannot
         * accept this colour, fall back to the base keep/stock program. */
        if ((fillcut_dec.path == FILLCUT_PATH_TINT ||
             fillcut_dec.path == FILLCUT_PATH_TEXTURE) && g_qb.active) {
            int same = g_qb.key.fillcut_path == (uint32_t)fillcut_dec.path;
            if (same && fillcut_dec.path == FILLCUT_PATH_TINT) {
                float pending_tint[4];
                memcpy(pending_tint, g_qb.key.fillcut_tint,
                       sizeof pending_tint);
                same = memcmp(pending_tint, proof.tint_color,
                              sizeof pending_tint) == 0;
            }
            if (!same) {
                proof.allow_tint = 0;
                fillcut_dec = fillcut_decide(&proof, blend);
            }
        }
#endif
        fillcut_path = fillcut_dec.path;
        fillcut_proof base = proof;
        base.allow_tint = 0;
        fillcut_decision bd = fillcut_decide(&base, blend);
        int strong = proof.tex.opaque && !proof.tex.border &&
                     proof.alpha_nonzero;
        fillcut_depth_sensitive = (fillcut_path == FILLCUT_PATH_KEEP) ||
            ((fillcut_path == FILLCUT_PATH_TINT ||
              fillcut_path == FILLCUT_PATH_TEXTURE) && !strong);
        fillcut_restore_fp = (bd.path == FILLCUT_PATH_KEEP &&
                              surface_fp_keep[blend])
                                 ? surface_fp_keep[blend]
                                 : surface_fp[blend];
        prog = fillcut_restore_fp;
        fillcut_batch_fp = prog;
        if (fillcut_path == FILLCUT_PATH_TINT && fillcut_tint_fp[blend]) {
            fillcut_batch_fp = fillcut_tint_fp[blend];
            memcpy(fillcut_tint, proof.tint_color, sizeof fillcut_tint);
        } else if (fillcut_path == FILLCUT_PATH_TEXTURE &&
                   fillcut_texture_fp[blend]) {
            fillcut_batch_fp = fillcut_texture_fp[blend];
        } else if (fillcut_path == FILLCUT_PATH_TINT ||
                   fillcut_path == FILLCUT_PATH_TEXTURE) {
            /* Missing program -> stock fallback. */
            fillcut_path = FILLCUT_PATH_STOCK;
            fillcut_dec.path = FILLCUT_PATH_STOCK;
            fillcut_batch_fp = prog;
        }
        unsigned tris = strip ? (count >= 3u ? count - 2u : 0u)
                              : count / 3u;
        fillcut_note_draw(fillcut_path, blend, FILLCUT_CLASS_HUD, tris,
                          fillcut_large, fillcut_dec.reason);
        if (fillcut_gpu_vertices) {
            memcpy(fillcut_gpu_vertices, vertices, count * sizeof *vertices);
            vertices = fillcut_gpu_vertices;
        }
    }
#endif
#ifdef VITA_NODISCARD_BLEND
#if !(defined(VITA_FILL_CUT) && VITA_FILL_CUT)
    SceGxmFragmentProgram *prog=surface_select_fp(blend,SURFACE_TARGET_ALPHA_UNUSED);
#endif
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    SceGxmContext *ctx=vita2d_get_context();
    SceGxmTexture sampler=dev->bound->tex->gxm_tex;
    if (sceGxmTextureSetMinFilter(&sampler,dev->min_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0 ||
        sceGxmTextureSetMagFilter(&sampler,dev->mag_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0) {
        quad_batch_flush_pending();
        /* Match the uncached program-state side effect on this failed draw. */
        sceGxmSetVertexProgram(ctx,surface_vp);
#ifdef VITA_NODISCARD_BLEND
        sceGxmSetFragmentProgram(ctx,prog);
#else
        sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
        ++ui_errors; return;
    }
    quad_batch_key key=quad_batch_make_key(dev,blend,&sampler,strip);
#ifdef VITA_NODISCARD_BLEND
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    key.fragment_program=fillcut_batch_fp;
    key.fillcut_path=(uint32_t)fillcut_path;
    key.fillcut_depth_sensitive=(uint32_t)fillcut_depth_sensitive;
    if (fillcut_path == FILLCUT_PATH_TINT)
        memcpy(key.fillcut_tint,fillcut_tint,sizeof key.fillcut_tint);
#else
    key.fragment_program=prog;
#endif
    surface_count_fp(prog,blend);
#endif
    enum quad_batch_action action=qb_plan(&g_qb,&key,vertices,count,sizeof(*vertices));
    if (action == QB_ACTION_APPEND) {
        if (qb_append(&g_qb,vertices,count)) return;
        action = QB_ACTION_REPLACE;
    }
    if (action == QB_ACTION_START) {
        if (qb_start(&g_qb,&key,vertices,count,sizeof(*vertices))) return;
        action = QB_ACTION_DIRECT;
    }
    if (action == QB_ACTION_REPLACE) {
        quad_batch_flush_pending();
        if (qb_start(&g_qb,&key,vertices,count,sizeof(*vertices))) return;
        action = QB_ACTION_DIRECT;
    }
    /* QB_ACTION_DIRECT: strips, oversized/unusual counts, or a start that
     * could not fit the fixed capacity fall back to the original single draw
     * after flushing any pending compatible run. */
    quad_batch_flush_pending();
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    quad_batch_emit_single_fc(blend,&sampler,vertices,count,strip,
                              fillcut_path,fillcut_tint,prog);
#else
    quad_batch_emit_single(blend,&sampler,vertices,count,strip);
#endif
#else
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    SceGxmContext *ctx=vita2d_get_context();
    SceGxmTexture sampler=dev->bound->tex->gxm_tex;
    if (sceGxmTextureSetMinFilter(&sampler,dev->min_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0 ||
        sceGxmTextureSetMagFilter(&sampler,dev->mag_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0) {
        sceGxmSetVertexProgram(ctx,surface_vp);
        sceGxmSetFragmentProgram(ctx,prog);
        ++ui_errors; return;
    }
    int fc_used = 0;
    if (fillcut_path == FILLCUT_PATH_TINT ||
        fillcut_path == FILLCUT_PATH_TEXTURE) {
        if (fillcut_bind_program(ctx,surface_vp,&fillcut_dec,blend,
                                 fillcut_tint) == 0) {
            fc_used = 1;
        } else {
            sceGxmSetVertexProgram(ctx,surface_vp);
            sceGxmSetFragmentProgram(ctx,prog);
        }
    } else {
        sceGxmSetVertexProgram(ctx,surface_vp);
        sceGxmSetFragmentProgram(ctx,prog);
    }
    if (sceGxmSetFragmentTexture(ctx,0,&sampler)<0 ||
        sceGxmSetVertexStream(ctx,0,vertices)<0 ||
        sceGxmDraw(ctx,strip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP : SCE_GXM_PRIMITIVE_TRIANGLES,
                   SCE_GXM_INDEX_FORMAT_U16,vita2d_get_linear_indices(),count)<0)
        ++ui_errors;
    if (fc_used) {
        sceGxmSetVertexProgram(ctx,surface_vp);
        sceGxmSetFragmentProgram(ctx,prog);
    }
    (void)fillcut_depth_sensitive;
    (void)fillcut_batch_fp;
#else
    SceGxmContext *ctx=vita2d_get_context();
    sceGxmSetVertexProgram(ctx,surface_vp);
#ifdef VITA_NODISCARD_BLEND
    surface_count_fp(prog,blend);
    sceGxmSetFragmentProgram(ctx,prog);
#else
    sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
    SceGxmTexture sampler=dev->bound->tex->gxm_tex;
    if (sceGxmTextureSetMinFilter(&sampler,dev->min_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0 ||
        sceGxmTextureSetMagFilter(&sampler,dev->mag_filter==1 ?
            SCE_GXM_TEXTURE_FILTER_POINT : SCE_GXM_TEXTURE_FILTER_LINEAR)<0 ||
        sceGxmSetFragmentTexture(ctx,0,&sampler)<0 ||
        sceGxmSetVertexStream(ctx,0,vertices)<0 ||
        sceGxmDraw(ctx,strip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP : SCE_GXM_PRIMITIVE_TRIANGLES,
                   SCE_GXM_INDEX_FORMAT_U16,vita2d_get_linear_indices(),count)<0)
        ++ui_errors;
#endif
#endif
}

void render_quad_flush(IDirect3DDevice8 *device)
{
    unsigned count=render_quad_vertex_count();
    draw_ui(device,render_quad_buffer(),count-count%3,0,0);
    render_quad_reset();
}

/* libvita2d's additive preset uses ONE/ONE. D3D8 also uses source
 * alpha plus destination, and masks that multiply the destination. */
extern SceGxmFragmentProgram *_vita2d_textureFragmentProgram;
extern SceGxmFragmentProgram *_vita2d_textureTintFragmentProgram;
extern SceGxmFragmentProgram *_vita2d_colorFragmentProgram;
extern const SceGxmProgram color_v_gxp_start, color_f_gxp_start;
extern const SceGxmProgram texture_v_gxp_start, texture_f_gxp_start, texture_tint_f_gxp_start;

typedef struct {
    int src, dst;
    SceGxmBlendFactor color_src, color_dst, alpha_dst;
    SceGxmFragmentProgram *program[3];
} quad_blend;

static quad_blend modes[] = {
    {D3DBLEND_ZERO, D3DBLEND_INVSRCALPHA, SCE_GXM_BLEND_FACTOR_ZERO,
     SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, {0}},
    {D3DBLEND_SRCALPHA, D3DBLEND_ONE, SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
     SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_ONE, {0}},
    {D3DBLEND_ZERO, D3DBLEND_SRCCOLOR, SCE_GXM_BLEND_FACTOR_ZERO,
     SCE_GXM_BLEND_FACTOR_SRC_COLOR, SCE_GXM_BLEND_FACTOR_SRC_ALPHA, {0}},
    {D3DBLEND_ZERO, D3DBLEND_INVSRCCOLOR, SCE_GXM_BLEND_FACTOR_ZERO,
     SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, {0}},
    {D3DBLEND_SRCALPHA, D3DBLEND_INVSRCCOLOR, SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
     SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, {0}}
};
static SceGxmShaderPatcherId ids[3];
static int registered;

void vita_quad_finish(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain shader/texture resources while unsafe */
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    quad_batch_flush_pending();
#endif
    vita2d_wait_rendering_done();
#if VITA_SCENE_CACHE
    if (g_scene_cache_ready) {
        scene_cache_shutdown(&g_scene_cache);
        g_scene_cache_ready = 0;
    }
#endif
    vita2d_set_blend_mode_add(0);
    SceGxmShaderPatcher *patcher = vita2d_get_shader_patcher();
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    fillcut_quad_program_release(patcher);
#endif
    for (unsigned i=0; i<sizeof modes/sizeof modes[0]; ++i)
        for (int j=0; j<3; ++j) {
            if (modes[i].program[j])
                sceGxmShaderPatcherReleaseFragmentProgram(patcher, modes[i].program[j]);
            modes[i].program[j] = NULL;
        }
    while (registered) sceGxmShaderPatcherUnregisterProgram(patcher, ids[--registered]);
}

int vita_quad_init(void)
{
    SceGxmShaderPatcher *patcher = vita2d_get_shader_patcher();
    const SceGxmProgram *fragments[] = {&texture_f_gxp_start, &texture_tint_f_gxp_start, &color_f_gxp_start};
    for (int j=0; j<3; ++j) {
        if (sceGxmShaderPatcherRegisterProgram(patcher, fragments[j], &ids[j]) < 0)
            return 0;
        ++registered;
        for (unsigned i=0; i<sizeof modes/sizeof modes[0]; ++i) {
            quad_blend *m = &modes[i];
            SceGxmBlendInfo info = {
                .colorFunc=SCE_GXM_BLEND_FUNC_ADD, .alphaFunc=SCE_GXM_BLEND_FUNC_ADD,
                .colorSrc=m->color_src, .colorDst=m->color_dst,
                .alphaSrc=m->color_src, .alphaDst=m->alpha_dst,
                .colorMask=SCE_GXM_COLOR_MASK_ALL
            };
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher, ids[j],
                    SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                    &info, j == 2 ? &color_v_gxp_start : &texture_v_gxp_start, &m->program[j]) < 0) return 0;
        }
    }
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    fillcut_quad_program_setup(patcher, ids[0], ids[1],
        (const SceGxmProgram *)(const void *)surface_v);
#endif
    return 1;
}

void IDirect3DDevice8_SetRenderState(IDirect3DDevice8 *device, int state, int value)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#if defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE
    if (!blend_batch_blendstate_unchanged(device, state, value))
#endif
        vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    quad_batch_ensure_init();
    if (g_qb.active) {
        int changes = 0;
        if (state == D3DRS_SRCBLEND && value != device->src_blend) changes = 1;
        else if (state == D3DRS_DESTBLEND && value != device->dst_blend) changes = 1;
        else if (state == D3DRS_ZENABLE && (!!value) != vita_depth.test) changes = 1;
        else if (state == D3DRS_ZWRITEENABLE && (!!value) != vita_depth.write) changes = 1;
        if (changes) quad_batch_flush_pending();
    }
#endif
    if (vita_depth_change(state,value)) return;
    if (state == D3DRS_SRCBLEND) device->src_blend = value;
    else if (state == D3DRS_DESTBLEND) device->dst_blend = value;
    else return;
    vita2d_set_blend_mode_add(device->src_blend == D3DBLEND_ONE && device->dst_blend == D3DBLEND_ONE);
    for (unsigned i=0; i<sizeof modes/sizeof modes[0]; ++i) {
        const quad_blend *m = &modes[i];
        if (m->program[0] && m->program[1] && m->program[2] && m->src == device->src_blend && m->dst == device->dst_blend) {
            _vita2d_colorFragmentProgram = m->program[2];
            _vita2d_textureFragmentProgram = m->program[0];
            _vita2d_textureTintFragmentProgram = m->program[1];
            break;
        }
    }
}

void render_quad_draw_rotated(IDirect3DDevice8 *dev, float x, float y, float half,
                              float angle, const float uv[4], uint32_t color)
{
    if (!dev->bound || !dev->bound->tex) return;
    render_quad_fill_rotated_vbuf(x,y,half,angle,uv,color);
    draw_ui(dev,render_quad_vbuf(),4,1,0);
    render_quad_reset();
}

void render_quad_draw_rotated_rect(IDirect3DDevice8 *dev, float x, float y, float angle,
                                   const float dst[4], const float uv[4], uint32_t color)
{
    if (!dev->bound || !dev->bound->tex) return;
    render_quad_vtx_t *v=render_quad_vbuf();
    float c=cosf(angle),s=sinf(angle);
    for (int i=0;i<4;i++) {
        int ix=i&2,iy=1+(i&1)*2;
        v[i].x=x+c*dst[iy]-s*dst[ix];
        v[i].y=y+c*dst[ix]+s*dst[iy];
        v[i].u=uv[ix];
        v[i].v=uv[iy];
        v[i].diffuse=color;
    }
    draw_ui(dev,v,4,1,0);
    render_quad_reset();
}

void vita_draw_fan(IDirect3DDevice8 *dev, int triangles)
{
    if (!dev->bound || !dev->bound->tex || triangles <= 0) return;
    if (triangles>RENDER_QUAD_MAX_VERTICES-2) { ++ui_errors; return; }
    draw_ui(dev,render_quad_vbuf(),3u*triangles,0,1);
}
