#ifndef ROOM_STAGE_PLAN
/* Room stage CPU plan: static floor transforms, per-mesh slot plans,
 * shared wvp, texture-sampler memoisation and unlit normal-matrix skip.
 * -DROOM_STAGE_PLAN=0 restores the stock loops. */
#define ROOM_STAGE_PLAN 1
#endif
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY && \
    (!defined(VITA_FAST_HALL) || !defined(VITA_SURFACE_REUSE))
#error "VITA_FAST_HALL_OVERLAY requires VITA_FAST_HALL and VITA_SURFACE_REUSE"
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH && \
    (!defined(VITA_QUAD_BATCH) || !VITA_QUAD_BATCH)
#error "VITA_BLEND_BATCH requires VITA_QUAD_BATCH"
#endif
#if defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE && \
    (!defined(VITA_BLEND_BATCH) || !VITA_BLEND_BATCH)
#error "VITA_BLEND_BATCH_LATE requires VITA_BLEND_BATCH"
#endif
#if defined(VITA_PREP_PERSIST) && VITA_PREP_PERSIST && \
    defined(VITA_PERSISTENT_GEOMETRY) && \
    defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
#define ROOM_PREP_PERSIST 1
#endif
#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE && \
    defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
#define ROOM_PREP_STREAM_SHARE 1
#endif
#include "depth.h"
#include "actor_ai.h"
#include "room.h"
#include "fx.h"
#include "scene1_chr_shadow.h"
#include "scene1_chr_prepass.h"
#include "scene1_overlay.h"
#include "scene1_effects.h"
#include "scene1_top_hud.h"
#include <math.h>
#include "scene1_bg_npc.h"
#include "story_visitor.h"
#include "scene1_shop_walker.h"
#include "scene1_records.h"
#include "scene1_day_close.h"
#include "map_collision.h"
#include "floor_layout.h"
#include "stage_light.h"
#include <stdio.h>
#include "scene1_wide_followup.h"
#include "save_bank.h"
#include "save_work.h"
#include "sysassets.h"
#include "tables_item.h"
#include "scene1_render.h"
static float scene_view[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
static float scene_proj[16];
static float scene_fov = 45.f;
float scene1_render_fov_deg(void) { return scene_fov; }
void scene1_render_set_fov_deg(float degrees) { scene_fov = degrees; }
float *scene1_render_view_matrix(void) { return scene_view; }
const float *scene1_render_proj_matrix(void) { return scene_proj; }

void scene1_project_world(float x, float y, float z, float *sx, float *sy, float *vz)
{
    scene1_project_world_mat(scene_view, scene_proj, x, y, z, sx, sy, vz);
}
#include "scene1_shop_display.h"
#include "table_pulse.h"
#include "stage_movers.h"
#include "scene_table.h"
#include "scene_floor.h"
#include "scene_walls.h"
#include "scene_jutan.h"
#include "quad.h"
#include "mesh_draw.h"
#include "mesh_load.h"
#include "object_batch.h"
#include "mesh_sampler.h"
#include "people.h"
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
#include "prep_overlap_gxm.h"
#endif
#if defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
#include "draw_batch.h"
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#include "blend_batch.h"
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "gpu_late_cut.h"
#endif
#include "near_clip.h"
#include "fps_profile.h"
#include "surface_prep.h"
#ifdef VITA_SIM_COST
#include "sim_cost.h"
#endif
#ifdef VITA_FAST_HALL
#include "fast_hall.h"
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vert_jobs.h"
#define ROOM_DEFER_PARAM , int inside_known
#define ROOM_DEFER_ARG , inside_known
#else
#define ROOM_DEFER_PARAM
#define ROOM_DEFER_ARG
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
#include "near_jobs.h"
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS && \
    (!defined(VITA_DEFER_VERTS) || !VITA_DEFER_VERTS || \
     !defined(VITA_OBJECT_GPU) || !VITA_OBJECT_GPU || \
     !defined(VITA_FAST_HALL) || !VITA_FAST_HALL || \
     !defined(VITA_GPU_TRANSFORM) || !VITA_GPU_TRANSFORM)
#error "VITA_NEAR_JOBS requires VITA_DEFER_VERTS, VITA_OBJECT_GPU, VITA_FAST_HALL and VITA_GPU_TRANSFORM"
#endif
#define ROOM_NEAR_PARAM , near_jobs_plan *near_plan
#define ROOM_NEAR_ARG , near_plan
#define ROOM_NEAR_GPU_GUARD !near_cross &&
#else
#define ROOM_NEAR_PARAM
#define ROOM_NEAR_ARG
#define ROOM_NEAR_GPU_GUARD
#endif
#ifdef VITA_FAST_OPAQUE
#include "fast_opaque.h"
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
#include "object_gpu.h"
#endif
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
#include "stage_fast.h"
#define ROOM_SF_PARAM , const near_jobs_prep_accel *sf_accel
#define ROOM_SF_ARG , &sf_accel
/* Pure result caches: every entry is keyed by the complete input bytes of
 * the reference function, so light, camera, mesh-generation and object
 * changes miss naturally without an invalidation hook. */
static stage_fast_wvp_cache g_sf_wvp;
static stage_fast_normal_cache g_sf_normal;
#if defined(VITA_FAST_OPAQUE)
static stage_fast_class_cache g_sf_class;
static int room_sf_classify(const fast_opaque_aabb *box, const float *wvp,
                            int count, fast_opaque_work *work)
{
    if (box) {
        int cls;
        if (stage_fast_class_get(&g_sf_class, box, box->min, box->max,
                                 wvp, count, &cls))
            return cls;
        cls = fast_opaque_classify(box, wvp, count, work);
        stage_fast_class_put(&g_sf_class, box, box->min, box->max,
                             wvp, count, cls);
        return cls;
    }
    return fast_opaque_classify(box, wvp, count, work);
}
#endif
#else
#define ROOM_SF_PARAM
#define ROOM_SF_ARG
#endif
#include "persist_geometry.h"
#include "surface_effect.h"
#include "model_vertex.h"
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
#include "actor_fast.h"
#include "actor_prep.h"
#endif
#ifdef VITA_TEST_REPLAY
#include "sky_gate.h"
#endif
extern SceGxmVertexProgram *surface_vp;
extern SceGxmFragmentProgram *surface_fp[SURFACE_PROGRAMS];
#ifdef VITA_NODISCARD_BLEND
#include "surface_nodiscard.h"
static inline SceGxmFragmentProgram *room_select_fp(int blend)
{
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    /* VITA_ROOM_PREP_ALL records every depth setter in stock order, so
     * vita_depth is the replayed state there and normal selection is valid. */
    /* Pre-recorded static pass 0 replays after finish_subpass(ctx,1) with
     * depth writes enabled; at record time the global depth state is still
     * (0,0), so never select a no-discard program while recording. */
    if (prep_overlap_gxm_recording()) return surface_fp[blend];
#endif
    return surface_select_fp(blend, SURFACE_TARGET_ALPHA_UNUSED);
}
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#include "fillcut_gxm.h"
typedef struct {
    fillcut_decision fd;
    SceGxmFragmentProgram *fp;
    int valid;
    int blend, pass, alpha_pass, mode;
    float alpha;
} room_fillcut_sel;
static room_fillcut_sel g_room_fc;

static int room_fc_must_stock(void)
{
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    /* Pre-recorded pass 0 replays after finish_subpass(ctx,1) with depth
     * writes enabled; at record time the global depth state is still (0,0).
     * Never select a no-discard/tint program into that stream. */
    if (prep_overlap_gxm_recording()) return 1;
#endif
    return 0;
}

static int room_fc_mesh_alpha_nonzero(const mesh_vertex *v, int count,
                                      int alpha_pass, float alpha)
{
    const float min_texel_alpha = 1.0f / 255.0f;
    if (!v || count <= 0) return 0;
    if (alpha_pass == 0 || alpha_pass == 1) {
        for (int i = 0; i < count; i++) {
            unsigned a = v[i].diffuse >> 24;
            if (a == 0) return 0;
            float f = (float)a / 255.0f;
            if (!isfinite(f) || !(f * min_texel_alpha != 0.0f)) return 0;
        }
        return 1;
    }
    return isfinite(alpha) && alpha != 0.0f &&
           alpha * min_texel_alpha != 0.0f;
}

static fillcut_decision room_fc_decide_prep(const SceGxmTexture *texture,
                                            int texture_opaque,
                                            const mesh_vertex *verts, int count,
                                            int alpha_pass, float alpha,
                                            int blend, int fog_enabled,
                                            int mode, int table_factor,
                                            int mover_flash, int allow_tint)
{
    fillcut_decision stock = {.path = FILLCUT_PATH_STOCK,
                              .keep_kind = FILLCUT_KEEP_NONE,
                              .reason = FILLCUT_REFUSE_DISABLED_PART};
    if (room_fc_must_stock()) return stock;
    fillcut_proof p;
    memset(&p, 0, sizeof p);
    p.part_a = VITA_FILL_CUT_A ? 1 : 0;
    p.part_b = VITA_FILL_CUT_B ? 1 : 0;
    p.keep_prog_mask = fillcut_keep_mask();
    p.tint_prog_mask = fillcut_program_mask(fillcut_tint_fp);
    p.texture_prog_mask = fillcut_program_mask(fillcut_texture_fp);
    p.depth_writes = vita_depth.test && vita_depth.write;
    p.target_alpha_unused = 1;
    p.allow_tint = allow_tint != 0;
    if (texture)
        p.tex = fillcut_tex_proof_gxm(texture, texture_opaque);
    /* The vertex scan is only needed where the legacy source-alpha proof does
     * not apply; world passes 0/1 are always OVER. */
    p.alpha_nonzero = !fillcut_is_legacy_blend(blend) && !p.depth_writes &&
        room_fc_mesh_alpha_nonzero(verts, count, alpha_pass, alpha);
    p.legacy_alpha_noop = 1; /* every surface_prep vertex has bias.a == 0 */
    p.weak_noop = fillcut_prep_weak_noop(blend, fog_enabled, mode,
                                          table_factor, mover_flash);
    /* Prep path has no prepared surface_vertex array, so Part B (constant
     * tint) is unavailable here; allow_tint callers pass 0. */
    p.tint_const = 0;
    return fillcut_decide(&p, blend);
}

static fillcut_decision room_fc_decide_surface(const SceGxmTexture *texture,
                                               int texture_opaque,
                                               const surface_vertex *v, int n,
                                               int blend, int allow_tint)
{
    fillcut_tex_proof tp = {0};
    if (texture) tp = fillcut_tex_proof_gxm(texture, texture_opaque);
    fillcut_proof p;
    if (fillcut_is_legacy_blend(blend) && !allow_tint) {
        /* bias.a is 0 in every surface_vertex producer (surface_nodiscard.h),
         * so nothing has to be read back from the uncached vertex pool. */
        memset(&p, 0, sizeof p);
        p.part_a = VITA_FILL_CUT_A ? 1 : 0;
        p.keep_prog_mask = fillcut_keep_mask();
        p.depth_writes = vita_depth.test && vita_depth.write;
        p.target_alpha_unused = 1;
        p.tex = tp;
        p.legacy_alpha_noop = 1;
        return fillcut_decide(&p, blend);
    }
    fillcut_proof_from_surface(&p, &tp, v, n, blend,
        vita_depth.test && vita_depth.write, fillcut_keep_mask(),
        fillcut_program_mask(fillcut_tint_fp),
        fillcut_program_mask(fillcut_texture_fp), allow_tint);
    return fillcut_decide(&p, blend);
}

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
/* Exact accumulation of the fillcut_proof vertex predicates while the caller
 * still holds each vertex in a local register/stack value.  This produces the
 * same fields/decisions as fillcut_proof_from_surface() without ever reading
 * the prepared vertices back from the uncached mapped vertex pool. */
typedef struct {
    int alpha_nonzero;
    int bias_alpha_zero;
    int rgb_zero_valid, rgb_zero_nonpos, rgb_zero_haze_w;
    int rgb_white_valid, rgb_white_id, rgb_white_haze;
    int haze_identity, bias_zero;
    int scale_const, have_scale;
    float scale0[4];
} room_proof_acc;

static void room_proof_acc_init(room_proof_acc *a)
{
    memset(a, 0, sizeof *a);
    a->alpha_nonzero = 1;
    a->bias_alpha_zero = 1;
    a->rgb_zero_valid = 1;
    a->rgb_zero_nonpos = 1;
    a->rgb_zero_haze_w = 1;
    a->rgb_white_valid = 1;
    a->rgb_white_id = 1;
    a->rgb_white_haze = 1;
    a->haze_identity = 1;
    a->bias_zero = 1;
    a->scale_const = 1;
    a->have_scale = 0;
}

static void room_proof_acc_add(room_proof_acc *a, const surface_vertex *s)
{
    const float min_texel_alpha = 1.0f / 255.0f;
    float alpha = s->scale[3];
    if (!isfinite(alpha) || alpha == 0.0f ||
        !(alpha * min_texel_alpha != 0.0f))
        a->alpha_nonzero = 0;
    if (s->bias[3] != 0.0f) a->bias_alpha_zero = 0;
    for (int k = 0; k < 4; k++)
        if (s->bias[k] != 0.0f) a->bias_zero = 0;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(s->scale[k]) || !isfinite(s->bias[k]) ||
            !isfinite(s->fog[k]) || !isfinite(s->fog[3])) {
            a->rgb_zero_valid = 0;
        } else {
            if (s->fog[k] != 0.0f) a->rgb_zero_valid = 0;
            if (s->bias[k] > 0.0f) a->rgb_zero_nonpos = 0;
        }
        if (s->fog[k] != 0.0f) a->haze_identity = 0;
    }
    if (s->fog[3] != 0.0f) a->rgb_zero_haze_w = 0;
    if (s->fog[3] != 1.0f) a->haze_identity = 0;
    for (int k = 0; k < 4; k++)
        if (!isfinite(s->scale[k]) || !isfinite(s->bias[k]) ||
            !isfinite(s->fog[k]))
            a->rgb_white_valid = 0;
    int id = s->fog[0] == 0.0f && s->fog[1] == 0.0f &&
             s->fog[2] == 0.0f && s->fog[3] == 1.0f &&
             s->bias[0] >= 1.0f && s->bias[1] >= 1.0f && s->bias[2] >= 1.0f;
    int hz = s->fog[0] == 1.0f && s->fog[1] == 1.0f &&
             s->fog[2] == 1.0f && s->fog[3] == 0.0f;
    if (!id) a->rgb_white_id = 0;
    if (!hz) a->rgb_white_haze = 0;
    if (!a->have_scale) {
        a->have_scale = 1;
        for (int k = 0; k < 4; k++) {
            if (!isfinite(s->scale[k])) a->scale_const = 0;
            a->scale0[k] = s->scale[k];
        }
    } else {
        for (int k = 0; k < 4; k++)
            if (!isfinite(s->scale[k]) || s->scale[k] != a->scale0[k])
                a->scale_const = 0;
    }
}

static fillcut_decision room_fc_decide_acc(const room_proof_acc *a, int n,
                                           const SceGxmTexture *texture,
                                           int texture_opaque, int blend,
                                           int allow_tint)
{
    if (fillcut_is_legacy_blend(blend) && !allow_tint) {
        fillcut_proof p;
        memset(&p, 0, sizeof p);
        p.part_a = VITA_FILL_CUT_A ? 1 : 0;
        p.keep_prog_mask = fillcut_keep_mask();
        p.depth_writes = vita_depth.test && vita_depth.write;
        p.target_alpha_unused = 1;
        if (texture)
            p.tex = fillcut_tex_proof_gxm(texture, texture_opaque);
        p.legacy_alpha_noop = 1;
        return fillcut_decide(&p, blend);
    }
    fillcut_proof p;
    memset(&p, 0, sizeof p);
    p.part_a = VITA_FILL_CUT_A ? 1 : 0;
    p.part_b = VITA_FILL_CUT_B ? 1 : 0;
    p.keep_prog_mask = fillcut_keep_mask();
    p.tint_prog_mask = fillcut_program_mask(fillcut_tint_fp);
    p.texture_prog_mask = fillcut_program_mask(fillcut_texture_fp);
    p.depth_writes = vita_depth.test && vita_depth.write;
    p.target_alpha_unused = 1;
    p.allow_tint = allow_tint != 0;
    if (texture) p.tex = fillcut_tex_proof_gxm(texture, texture_opaque);
    int valid_n = n > 0 && a != NULL;
    p.alpha_nonzero = valid_n && a->alpha_nonzero;
    p.legacy_alpha_noop = valid_n && a->bias_alpha_zero;
    int rgb_zero = valid_n && a->rgb_zero_valid &&
                   (a->rgb_zero_nonpos || a->rgb_zero_haze_w);
    int rgb_white = valid_n && a->rgb_white_valid &&
                    (a->rgb_white_id || a->rgb_white_haze);
    switch (blend) {
    case SURFACE_OVER:
    case SURFACE_ALPHA_ADD:
    case SURFACE_ALPHA_MASK:
        p.weak_noop = p.legacy_alpha_noop; break;
    case SURFACE_ADD:
    case SURFACE_INVERSE:
    case SURFACE_ALPHA_INVERSE:
        p.weak_noop = rgb_zero; break;
    case SURFACE_MULTIPLY:
        p.weak_noop = rgb_white; break;
    default:
        p.weak_noop = 0; break;
    }
    p.tint_haze_identity = valid_n && a->haze_identity;
    p.tint_bias_zero = valid_n && a->bias_zero;
    p.tint_scale_const = valid_n && a->scale_const;
    if (a && a->have_scale)
        for (int k = 0; k < 4; k++) p.tint_color[k] = a->scale0[k];
    p.tint_const = p.tint_haze_identity && p.tint_bias_zero &&
                   p.tint_scale_const;
    p.tint_identity = p.tint_const &&
        p.tint_color[0] == 1.0f && p.tint_color[1] == 1.0f &&
        p.tint_color[2] == 1.0f && p.tint_color[3] == 1.0f;
    return fillcut_decide(&p, blend);
}

static fillcut_decision room_fc_decide_actor(const SceGxmTexture *texture,
                                             int texture_opaque,
                                             const chr_sprite_vertex *cells,
                                             int count, int op,
                                             const float *ambient, int blend)
{
    if (fillcut_is_legacy_blend(blend))
        return room_fc_decide_surface(texture, texture_opaque, NULL, 0,
                                      blend, 0);
    room_proof_acc acc;
    room_proof_acc_init(&acc);
    for (int i = 0; i < count; i++) {
        surface_vertex s;
        memset(&s, 0, sizeof s);
        if (actor_color(&s, cells[i].diffuse, op, ambient) < 0)
            return room_fc_decide_surface(texture, texture_opaque, NULL, 0,
                                          blend, 0);
        room_proof_acc_add(&acc, &s);
    }
    return room_fc_decide_acc(&acc, count, texture, texture_opaque, blend, 0);
}

static fillcut_decision room_fc_decide_model(const SceGxmTexture *texture,
                                             int texture_opaque,
                                             const mesh_vertex *verts,
                                             int count, int op, unsigned alpha,
                                             int blend)
{
    if (fillcut_is_legacy_blend(blend))
        return room_fc_decide_surface(texture, texture_opaque, NULL, 0,
                                      blend, 0);
    room_proof_acc acc;
    room_proof_acc_init(&acc);
    for (int i = 0; i < count; i++) {
        surface_vertex s;
        memset(&s, 0, sizeof s);
        if (effect_color(&s, verts[i].diffuse, op) < 0)
            return room_fc_decide_surface(texture, texture_opaque, NULL, 0,
                                          blend, 0);
        s.scale[3] = alpha / 255.f;
        room_proof_acc_add(&acc, &s);
    }
    return room_fc_decide_acc(&acc, count, texture, texture_opaque, blend, 0);
}
#endif

static SceGxmFragmentProgram *room_fc_program(const fillcut_decision *fd,
                                              int blend)
{
    if (fd->path == FILLCUT_PATH_KEEP && blend >= 0 &&
        blend < SURFACE_PROGRAMS && surface_fp_keep[blend])
        return surface_fp_keep[blend];
    return surface_fp[blend];
}

static void room_fc_record(const fillcut_decision *fd, int blend, int cls,
                           unsigned index_count, int pass, int large,
                           const float scale[3], const float bias[3],
                           float alpha, int waterdrawcode)
{
    unsigned tris = index_count / 3u;
    fillcut_note_draw(fd->path, blend, cls, tris, large, fd->reason);
    if (pass == 2) {
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        /* Never read back scale/bias from the uncached prepared vertex pool;
         * these two fields are diagnostic telemetry only, never a decision. */
        (void)scale; (void)bias;
        fillcut_note_water(fd->path, waterdrawcode, NULL, NULL, alpha);
#else
        fillcut_note_water(fd->path, waterdrawcode, scale, bias, alpha);
#endif
        g_fillcut_stats.water_reason =
            fd->path == FILLCUT_PATH_STOCK ? fd->reason : FILLCUT_REFUSE_NONE;
    }
}

typedef struct { float x, y, z; uint32_t color; float u, v; } room_fx_vertex;

static int room_fc_color_op_bias_zero(int color_op)
{
    return color_op == 0 || color_op == D3DTOP_MODULATE ||
           color_op == D3DTOP_MODULATE2X || color_op == D3DTOP_MODULATE4X;
}

static fillcut_decision room_fc_decide_fx_raw(const void *data,
                                              unsigned stride,
                                              unsigned count, int blend,
                                              int color_op,
                                              const fillcut_tex_proof *tp,
                                              int allow_tint,
                                              float tint_out[4])
{
    fillcut_decision stock = {.path = FILLCUT_PATH_STOCK,
                              .keep_kind = FILLCUT_KEEP_NONE,
                              .reason = FILLCUT_REFUSE_DISABLED_PART};
    if (!data || !count || stride < sizeof(room_fx_vertex) || !tp ||
        room_fc_must_stock())
        return stock;
    fillcut_proof p;
    memset(&p, 0, sizeof p);
    p.part_a = VITA_FILL_CUT_A ? 1 : 0;
    p.part_b = VITA_FILL_CUT_B ? 1 : 0;
    p.keep_prog_mask = fillcut_keep_mask();
    p.tint_prog_mask = fillcut_program_mask(fillcut_tint_fp);
    p.texture_prog_mask = fillcut_program_mask(fillcut_texture_fp);
    p.depth_writes = vita_depth.test && vita_depth.write;
    p.target_alpha_unused = 1;
    p.allow_tint = allow_tint != 0;
    p.tex = *tp;
    const float min_texel_alpha = 1.0f / 255.0f;
    int all_alpha = 1, same_color = 1, bias_zero = 1, bias_ge1 = 1;
    uint32_t first = 0;
    for (unsigned i = 0; i < count; i++) {
        uint32_t color;
        memcpy(&color, (const uint8_t *)data + (size_t)i * stride + 12u,
               sizeof color);
        if (!i) first = color;
        else if (color != first) same_color = 0;
        unsigned a = color >> 24;
        if (!a) all_alpha = 0;
        else {
            float f = (float)a / 255.0f;
            if (!isfinite(f) || !(f * min_texel_alpha != 0.0f))
                all_alpha = 0;
        }
        unsigned r = (color >> 16) & 255u;
        unsigned g = (color >> 8) & 255u;
        unsigned b = color & 255u;
        if (color_op == D3DTOP_ADDSIGNED) {
            if (r > 127u || g > 127u || b > 127u) bias_zero = 0;
        }
        if (color_op == D3DTOP_ADD) {
            if (r != 255u || g != 255u || b != 255u) bias_ge1 = 0;
        }
    }
    if (!room_fc_color_op_bias_zero(color_op)) {
        if (color_op == D3DTOP_ADDSIGNED) bias_ge1 = 0;
        else if (color_op == D3DTOP_ADD) bias_zero = 0;
        else { bias_zero = 0; bias_ge1 = 0; }
    } else {
        bias_zero = 1;
        bias_ge1 = 0;
    }
    p.alpha_nonzero = all_alpha;
    p.legacy_alpha_noop = 1; /* effect_color leaves bias.a == 0 */
    if (blend == SURFACE_OVER || blend == SURFACE_ALPHA_ADD ||
        blend == SURFACE_ALPHA_MASK)
        p.weak_noop = 1;
    else if (blend == SURFACE_ADD || blend == SURFACE_INVERSE ||
             blend == SURFACE_ALPHA_INVERSE)
        p.weak_noop = bias_zero;
    else if (blend == SURFACE_MULTIPLY)
        p.weak_noop = bias_ge1;
    else
        p.weak_noop = 0;
    p.tint_haze_identity = 1; /* effect_color sets fog = (0,0,0,1) */
    p.tint_bias_zero = bias_zero;
    p.tint_scale_const = all_alpha && bias_zero && same_color;
    if (p.tint_scale_const) {
        surface_vertex s;
        memset(&s, 0, sizeof s);
        if (effect_color(&s, first, color_op) < 0) {
            p.tint_scale_const = 0;
        } else {
            for (int k = 0; k < 4; k++)
                if (!isfinite(s.scale[k])) p.tint_scale_const = 0;
            memcpy(p.tint_color, s.scale, sizeof p.tint_color);
        }
    }
    p.tint_const = p.tint_haze_identity && p.tint_bias_zero &&
                   p.tint_scale_const;
    p.tint_identity = p.tint_const &&
                      p.tint_color[0] == 1.0f && p.tint_color[1] == 1.0f &&
                      p.tint_color[2] == 1.0f && p.tint_color[3] == 1.0f;
    if (tint_out) {
        if (p.tint_const) memcpy(tint_out, p.tint_color, 16);
        else memset(tint_out, 0, 16);
    }
    return fillcut_decide(&p, blend);
}

static SceGxmFragmentProgram *room_fc_fx_program(const fillcut_decision *fd,
                                                 int blend)
{
    if (fd->path == FILLCUT_PATH_TINT && fillcut_tint_fp[blend])
        return fillcut_tint_fp[blend];
    if (fd->path == FILLCUT_PATH_TEXTURE && fillcut_texture_fp[blend])
        return fillcut_texture_fp[blend];
    return room_fc_program(fd, blend);
}

/* Whole-strip Part C test from the raw fx vertex stream (used before the
 * blend batch key is formed, so batching order is untouched). */
static unsigned room_fc_fx_whole_strip_drop(const void *data, unsigned stride,
                                            unsigned tris, int blend,
                                            int color_op,
                                            const fillcut_texinfo *ti)
{
    if (!data || !ti || !ti->valid || !tris) return 0;
    int prop = 0;
    if (blend == SURFACE_OVER || blend == SURFACE_ALPHA_MASK ||
        blend == SURFACE_ALPHA_ADD)
        prop = FILLCUT_GRID_ALPHA0;
    else if ((blend == SURFACE_ADD || blend == SURFACE_INVERSE ||
              blend == SURFACE_ALPHA_INVERSE) &&
             room_fc_color_op_bias_zero(color_op))
        prop = FILLCUT_GRID_RGB0;
    if (!prop) return 0;
    for (unsigned t = 0; t < tris; t++) {
        unsigned ia = t + (t & 1u);
        unsigned ib = t + 1u - (t & 1u);
        unsigned ic = t + 2u;
        const room_fx_vertex *a = (const room_fx_vertex *)
            ((const uint8_t *)data + (size_t)ia * stride);
        const room_fx_vertex *b = (const room_fx_vertex *)
            ((const uint8_t *)data + (size_t)ib * stride);
        const room_fx_vertex *c = (const room_fx_vertex *)
            ((const uint8_t *)data + (size_t)ic * stride);
        float u0 = a->u, u1 = a->u, v0 = a->v, v1 = a->v;
        if (b->u < u0) u0 = b->u; if (b->u > u1) u1 = b->u;
        if (c->u < u0) u0 = c->u; if (c->u > u1) u1 = c->u;
        if (b->v < v0) v0 = b->v; if (b->v > v1) v1 = b->v;
        if (c->v < v0) v0 = c->v; if (c->v > v1) v1 = c->v;
        if (!fillcut_grid_uv_box_safe(ti, prop, u0, v0, u1, v1)) return 0;
    }
    return tris;
}

#if !defined(VITA_NEAR_JOBS) || !VITA_NEAR_JOBS
static unsigned room_fc_filter_strip_idx(uint16_t *idx, unsigned tri_count,
                                         const surface_vertex *v,
                                         unsigned vertex_count, int blend,
                                         const fillcut_texinfo *ti,
                                         unsigned *dropped_out)
{
    if (!idx || !v || !ti || !ti->valid || !tri_count) return tri_count * 3u;
    int prop = fillcut_draw_noop_prop(v, (int)vertex_count, blend);
    if (!prop) return tri_count * 3u;
    unsigned out = 0, dropped = 0;
    for (unsigned t = 0; t < tri_count; t++) {
        unsigned a = idx[3u * t], b = idx[3u * t + 1u], c = idx[3u * t + 2u];
        if (a < vertex_count && b < vertex_count && c < vertex_count &&
            fillcut_surface_tri_drop(v, a, b, c, blend, ti, prop)) {
            dropped++;
            continue;
        }
        if (out != 3u * t) {
            idx[out] = (uint16_t)a;
            idx[out + 1u] = (uint16_t)b;
            idx[out + 2u] = (uint16_t)c;
        }
        out += 3u;
    }
    if (dropped_out) *dropped_out += dropped;
    return out;
}
#endif

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
/* Same grid drop proof as fillcut_draw_noop_prop()/fillcut_surface_tri_drop()
 * but computed from the cached DrawPrimitiveUP source strip instead of the
 * prepared vertices in the uncached mapped pool.  effect_color() writes the
 * exact scale/bias/fog fields the prepared vertices have, and the triangle
 * UV box uses the same raw u,v values copied to out[].uv. */
static unsigned room_fc_filter_strip_idx_cached(uint16_t *idx,
        unsigned tri_count, const void *data, unsigned stride,
        unsigned vertex_count, int blend, const fillcut_texinfo *ti,
        int color_op, unsigned *dropped_out)
{
    if (!idx || !data || !ti || !ti->valid || !tri_count)
        return tri_count * 3u;
    int prop = 0;
    if (blend == SURFACE_OVER || blend == SURFACE_ALPHA_MASK ||
        blend == SURFACE_ALPHA_ADD) {
        prop = FILLCUT_GRID_ALPHA0;
    } else if (blend == SURFACE_ADD || blend == SURFACE_INVERSE ||
               blend == SURFACE_ALPHA_INVERSE) {
        room_proof_acc acc;
        room_proof_acc_init(&acc);
        for (unsigned i = 0; i < vertex_count; i++) {
            uint32_t color;
            memcpy(&color, (const uint8_t *)data + (size_t)i * stride + 12u,
                   sizeof color);
            surface_vertex sv;
            memset(&sv, 0, sizeof sv);
            if (effect_color(&sv, color, color_op) < 0) return tri_count * 3u;
            room_proof_acc_add(&acc, &sv);
        }
        int rgb_zero = vertex_count > 0 && acc.rgb_zero_valid &&
                       (acc.rgb_zero_nonpos || acc.rgb_zero_haze_w);
        if (rgb_zero) prop = FILLCUT_GRID_RGB0;
    } else if (blend == SURFACE_MULTIPLY) {
        int white = vertex_count > 0;
        for (unsigned i = 0; i < vertex_count && white; i++) {
            uint32_t color;
            memcpy(&color, (const uint8_t *)data + (size_t)i * stride + 12u,
                   sizeof color);
            surface_vertex sv;
            memset(&sv, 0, sizeof sv);
            if (effect_color(&sv, color, color_op) < 0) { white = 0; break; }
            if (sv.fog[0] != 0.0f || sv.fog[1] != 0.0f ||
                sv.fog[2] != 0.0f || sv.fog[3] != 1.0f) { white = 0; break; }
            for (int k = 0; k < 3; k++)
                if (sv.scale[k] != 1.0f || !(sv.bias[k] >= 0.0f) ||
                    !isfinite(sv.bias[k])) { white = 0; break; }
        }
        if (white) prop = FILLCUT_GRID_WHITE;
    }
    if (!prop) return tri_count * 3u;
    unsigned out = 0, dropped = 0;
    for (unsigned t = 0; t < tri_count; t++) {
        unsigned a = idx[3u * t], b = idx[3u * t + 1u], c = idx[3u * t + 2u];
        if (a < vertex_count && b < vertex_count && c < vertex_count) {
            float uv[3][2];
            const unsigned ii[3] = {a, b, c};
            for (int k = 0; k < 3; k++)
                memcpy(uv[k], (const uint8_t *)data +
                       (size_t)ii[k] * stride + 16u, sizeof uv[k]);
            float u0 = uv[0][0], u1 = uv[0][0];
            float v0 = uv[0][1], v1 = uv[0][1];
            for (int k = 1; k < 3; k++) {
                if (uv[k][0] < u0) u0 = uv[k][0];
                if (uv[k][0] > u1) u1 = uv[k][0];
                if (uv[k][1] < v0) v0 = uv[k][1];
                if (uv[k][1] > v1) v1 = uv[k][1];
            }
            if (fillcut_grid_uv_box_safe(ti, prop, u0, v0, u1, v1)) {
                dropped++;
                continue;
            }
        }
        if (out != 3u * t) {
            idx[out] = (uint16_t)a;
            idx[out + 1u] = (uint16_t)b;
            idx[out + 2u] = (uint16_t)c;
        }
        out += 3u;
    }
    if (dropped_out) *dropped_out += dropped;
    return out;
}
#endif

static const fillcut_texinfo *room_fc_texinfo_for(const vita2d_texture *tex)
{
    if (!tex) return NULL;
    /* Mip minification can sample texels outside the base-level cell+margin;
     * only the unmipped grid proof is used. */
    if (sceGxmTextureGetMipmapCount(&tex->gxm_tex) > 1) return NULL;
    return fillcut_texinfo_cache_lookup(
        sceGxmTextureGetData(&tex->gxm_tex),
        sceGxmTextureGetWidth(&tex->gxm_tex),
        sceGxmTextureGetHeight(&tex->gxm_tex));
}

static float room_fc_fx_raw_area(const void *data, unsigned stride,
                                 unsigned count, const float wvp[16])
{
    if (!data || !count) return 0.0f;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (unsigned i = 0; i < count; i++) {
        room_fx_vertex v;
        memcpy(&v, (const uint8_t *)data + (size_t)i * stride, sizeof v);
        float px = v.x * wvp[0] + v.y * wvp[4] + v.z * wvp[8] + wvp[12];
        float py = v.x * wvp[1] + v.y * wvp[5] + v.z * wvp[9] + wvp[13];
        float pw = v.x * wvp[3] + v.y * wvp[7] + v.z * wvp[11] + wvp[15];
        if (pw == 0.0f) continue;
        float nx = px / pw, ny = py / pw;
        float sx = (nx * 0.5f + 0.5f) * 960.0f;
        float sy = (0.5f - ny * 0.5f) * 544.0f;
        if (sx < x0) x0 = sx;
        if (sx > x1) x1 = sx;
        if (sy < y0) y0 = sy;
        if (sy > y1) y1 = sy;
    }
    float w = x1 > x0 ? x1 - x0 : 0.0f;
    float h = y1 > y0 ? y1 - y0 : 0.0f;
    if (!isfinite(w) || !isfinite(h)) return 0.0f;
    return w * h;
}
#endif
#ifdef VITA_OPAQUE_HSR
#include "surface_opaque.h"
extern SceGxmFragmentProgram *surface_opaque_fp;
#define ROOM_OPAQUE_PARAM , int texture_opaque
#define ROOM_OPAQUE_ARG , texture_opaque
#define ROOM_OPAQUE_SPRITE_ARG(s) , ((s)->opaque != 0)
#else
#define ROOM_OPAQUE_PARAM
#define ROOM_OPAQUE_ARG
#define ROOM_OPAQUE_SPRITE_ARG(s)
#endif
/* Program for a draw that is not proven opaque. */
#ifdef VITA_NODISCARD_BLEND
#define ROOM_BLEND_PROGRAM(blend) room_select_fp(blend)
#define ROOM_COUNT_PROGRAM(fp,blend) surface_count_fp(fp,blend)
#else
#define ROOM_BLEND_PROGRAM(blend) surface_fp[blend]
#define ROOM_COUNT_PROGRAM(fp,blend) ((void)0)
#endif
#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
#include "surface_gpu.h"
extern SceGxmVertexProgram *surface_wvp_vp;
extern const SceGxmProgramParameter *surface_wvp_param[3];
#endif
#include "surface_pool.h"
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
extern surface_pool *frame_pipeline_surfaces_active;
#define surfaces (*frame_pipeline_surfaces_active)
#else
extern surface_pool surfaces;
#endif
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
static inline void *room_surface_buffer(unsigned bytes)
{
    if (prep_overlap_gxm_recording()) return prep_overlap_surface_buffer(bytes);
    return surface_buffer(&surfaces, bytes);
}
#define ROOM_SURFACE_BUFFER(bytes) room_surface_buffer(bytes)
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
static void *room_vert_stream_alloc(void *user, unsigned bytes)
{
    (void)user;
    return ROOM_SURFACE_BUFFER(bytes);
}
#endif
#else
#define ROOM_SURFACE_BUFFER(bytes) surface_buffer(&surfaces, (bytes))
#endif
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM
/* Smaller vertex copies at the near plane (near_submit_trim.h).  Uses only
 * the caller's ordinary surface allocation. */
#define NEAR_SUBMIT_TRIM_ALLOC(bytes) ROOM_SURFACE_BUFFER(bytes)
#define NEAR_SUBMIT_TRIM_SUBMIT(context, vertices, indices, count) \
    near_submit((SceGxmContext *)(context), (vertices), (indices), (unsigned)(count), 0)
#include "near_submit_trim.h"
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS && VITA_STAGE_CLIP_BATCH && \
    defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
#include "near_plan_batch.h"
#define ROOM_NEAR_CLIP_BATCH 1
#if defined(VITA_NEAR_FAST) && VITA_NEAR_FAST
#include "near_fast.h"
static near_fast room_near_fast;    /* the draw being cut; main thread only */
#endif
#endif
#undef NEAR_SUBMIT_TRIM_SUBMIT
#undef NEAR_SUBMIT_TRIM_ALLOC
#endif
#include "scene_map_meshes.h"
#include "camera_step.h"
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
#include "wide_world.h"
#endif
#include "sim.h"
#include "dungeon_flow.h"
#include "scene1_walker_pass_init.h"
#include "math3d.h"
#include <string.h>
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
#include "dungeon_group_cull.h"
static dungeon_cull_bounds_cache dungeon_group_bounds;
static dungeon_cull_work dungeon_group_work;
/* Whole-mesh group test: world and wvp use the exact draw_mesh convention
 * (row-vector p[k] = local*wvp[k] + ... + wvp[12+k]).  A rejected group has
 * every vertex beyond one screen plane or behind the near plane, so it can
 * contribute no visible fragment in any material pass. */
static int dungeon_group_cull_wvp(const mesh_t *mesh, const float *wvp)
{
    if (!mesh || !mesh->vertices || mesh->vertex_count <= 0 || !wvp)
        return 0;
    const dungeon_cull_aabb *box = dungeon_cull_bounds_get(&dungeon_group_bounds,
        mesh, -1, 0, mesh->vertex_count, g_mesh_generation, &dungeon_group_work);
    return dungeon_cull_classify(box, wvp, mesh->vertex_count, &dungeon_group_work)
           != DUNGEON_CULL_VISIBLE;
}

static int dungeon_group_cull_world(const mesh_t *mesh, const float *world, const float *vp)
{
    if (!mesh || !mesh->vertices || mesh->vertex_count <= 0 || !world || !vp)
        return 0;
    float wvp[16];
    mat4_mul(wvp, world, vp);
    return dungeon_group_cull_wvp(mesh, wvp);
}
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
int sprite_load_swizzled(IDirect3DDevice8 *device, const char *name, uint32_t width,
                         uint32_t height, sprite_t *sprite);
#endif

extern SceGxmVertexProgram *_vita2d_textureVertexProgram;
extern SceGxmFragmentProgram *_vita2d_textureFragmentProgram;
extern const SceGxmProgramParameter *_vita2d_textureWvpParam;

/* FUN_00474a9a and FUN_00457714 use the stage animation rather than
 * the mesh's placeholder bitmap for water. */
static sprite_t water[100];
static int water_count, water_loaded, water_speed, water_period;
static uint32_t render_tick;
uint32_t scene1_render_draw_counter(void) { return render_tick; }
int vita_room_water_count(void) { return water_count; }
int vita_room_water_loaded(void) { return water_loaded; }

void vita_room_water(IDirect3DDevice8 *dev)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    for (int i = 0; i < water_count; i++) sprite_destroy(&water[i]);
    water_count = water_loaded = water_speed = water_period = 0;
    const stage_record_t *r = scene1_current_stage_record();
    if (!dev || !r || !mapcol_maptype() || r->wateranimspeed <= 0 || r->wateranimnum <= 0) return;
    water_period = r->wateranimnum;
    water_count = r->wateranimnum > 100 ? 100 : r->wateranimnum;
    water_speed = r->wateranimspeed;
    for (int i = 0; i < water_count; ++i) {
        char path[sizeof r->waterfile + 16];
        snprintf(path, sizeof path, "%s%02d.bmp", r->waterfile, i);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
        water_loaded += !!sprite_load_swizzled(dev,path,r->watersize,r->watersize,&water[i]);
#else
        water_loaded += !!sprite_load(dev,path,r->watersize,r->watersize,&water[i]);
#endif
    }
}

/* A floor reuses the same mesh for many cells and material passes.
 * These pointers are valid only within one vita2d frame. */
typedef struct {
    vita2d_texture_vertex *vertices;
    uint16_t *indices;
    const mesh_t *source;
    int object_pass;
    int table_factor, mover_flash;
    int persistent;      /* Immutable copy may persist across frames */
#ifdef VITA_FAST_OPAQUE
    int moving;          /* mover instance: keep exact CPU path */
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    int object_world_stable; /* static object: same world bits as last frame */
#endif
} frame_geometry;

static struct room_stats stats;
#define ROOM_FAST_OPAQUE_PASS(pass) pass==0
#if defined(ROOM_PREP_STREAM_SHARE)
static unsigned g_prep_stream_epoch;
#endif
#ifdef VITA_OPAQUE_HSR
static surface_opaque_vertex_cache opaque_vertex_cache;
static inline void opaque_count(int opaque, unsigned index_count)
{
    if (opaque) {
        stats.opaque_draws++;
        stats.opaque_triangles += index_count / 3u;
    } else {
        stats.stock_draws++;
        stats.stock_triangles += index_count / 3u;
    }
}
#endif
extern SceGxmFragmentProgram *_vita2d_textureTintFragmentProgram;
extern const SceGxmProgramParameter *_vita2d_textureTintColorParam;

/* The reference alpha walker uses texture alpha times the palette byte. */
static vita_overlay overlay_state(int pass)
{
    const stage_record_t *r = scene1_current_stage_record();
    int light = pass == 3;
    return vita_overlay_state(pass,
        r ? (light ? r->hikariadd : r->wateradd) : 0,
        r ? (light ? r->hikarialpha : r->wateralpha) : (light ? 255 : 0));
}

static int begin_overlay(SceGxmContext *ctx, int pass)
{
    vita_overlay state=overlay_state(pass);
    IDirect3DDevice8 blend = {.src_blend = state.src};
    IDirect3DDevice8_SetRenderState(&blend, D3DRS_DESTBLEND, state.dst);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureTintFragmentProgram);
    float tint[] = {1, 1, 1, state.alpha / 255.0f};
    void *buffer;
    if (sceGxmReserveFragmentDefaultUniformBuffer(ctx, &buffer) < 0) return -1;
    return sceGxmSetUniformDataF(buffer, _vita2d_textureTintColorParam, 0, 4, tint);
}

extern SceGxmVertexProgram *_vita2d_colorVertexProgram;
extern SceGxmFragmentProgram *_vita2d_colorFragmentProgram;
extern const SceGxmProgramParameter *_vita2d_colorWvpParam;

static scene1_maplight_values_t stage_light;
static scene1_fog_values stage_fog;
static int stage_lit, stage_mode;
#if ROOM_STAGE_PLAN
static float stage_light_inv;
static stage_mesh_plan_cache stage_mesh_plans;
static stage_floor_transform_cache floor_transforms;
static mesh_sampler_cache room_sampler_cache;
#define STAGE_LIGHT_INV stage_light_inv
static void stage_light_refresh_inv(void)
{
    const float *d = stage_light.direction;
    stage_light_inv = inverse_length(d[0], d[1], d[2]);
}
#else
#define STAGE_LIGHT_INV \
    inverse_length(stage_light.direction[0], stage_light.direction[1], \
                   stage_light.direction[2])
#endif

static void stage_lighting(void)
{
    const stage_record_t *r=scene1_current_stage_record();
    const uint32_t *bank=save_work_dwords_at(save_work_active_slot());
    stage_light=(scene1_maplight_values_t){0};
    stage_lit=stage_begin_light(r,bank ? (int)bank[SAVE_BANK_FIELD_CLOCK_TARGET] : 0,
                                      scene1_top_hud_clock_phase(),&stage_light,&render_tick);
    stage_fog=scene1_fog_from_stage(r,0,1);
    stage_mode=r ? r->drawcode : 0;
#if ROOM_STAGE_PLAN
    stage_light_refresh_inv();
    stage_floor_transform_frame(&floor_transforms, g_mesh_generation,
                                scene1_current_stage_record(), mapcol_maptype(),
                                g_floor_w, g_floor_h, g_floor_c148);
#endif
}

static int surface_split(SceGxmContext *ctx, const surface_vertex *v,
                         const uint16_t *idx, int count);

/* Preserve triangle order when a near-plane cut splits the indexed run. */
static int surface_submit(SceGxmContext *ctx, const surface_vertex *v,
                          const uint16_t *idx, int count, int inside, int total)
{
    if (!inside) return 0;
    if (inside==total) {
        FPS_BEGIN(FPS_T_SUBMIT);
        int rc=near_submit(ctx,v,idx,count,0);
        FPS_END(FPS_T_SUBMIT);
        return rc;
    }
    FPS_BEGIN(FPS_T_CLIP);
    int rc=surface_split(ctx,v,idx,count);
    FPS_END(FPS_T_CLIP);
    return rc;
}

static int surface_split(SceGxmContext *ctx, const surface_vertex *v,
                         const uint16_t *idx, int count)
{
    int start=0;
    for (int i=0;i+2<count;i+=3) {
        if (surface_distance(v+idx[i])>=0 && surface_distance(v+idx[i+1])>=0 &&
            surface_distance(v+idx[i+2])>=0) continue;
        if (i>start && near_submit(ctx,v,idx+start,i-start,0)<0) return -1;
        start=i+3;
        surface_vertex cut[4];
        FPS_ADD(clipped_triangles,1);
        int n=surface_clip(v,idx+i,cut);
        if (n<3) continue;
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM
        /* 4-vertex clipped polygon: copy the four distinct vertices and
         * submit the same two triangles through an inline 6-index table
         * instead of copying duplicated vertices to six slots. */
        if (n==4) {
            if (near_submit_trim_quad(ctx, cut)<0) return -1;
            continue;
        }
#endif
        int size=n==4 ? 6 : 3;
        surface_vertex *out=ROOM_SURFACE_BUFFER(size*sizeof(*out));
        if (!out) return -1;
        memcpy(out,cut,3*sizeof(*out));
        if (n==4) { out[3]=cut[0]; out[4]=cut[2]; out[5]=cut[3]; }
        if (near_submit(ctx,out,vita2d_get_linear_indices(),size,0)<0) return -1;
    }
    return start<count ? near_submit(ctx,v,idx+start,count-start,0) : 0;
}

enum { RECORD_PREPASS = -4, RECORD_UNLIT = -5, RECORD_LIT = -6 };

/* Only reject a convex hull wholly beyond ONE screen plane. A primitive
 * with no visible vertices can still cover the whole screen. Same order
 * and precision as draw_surface. Leave the near plane to surface_submit. */
static inline int outside_screen(const mesh_vertex *v,int n,const float *m)
{
#ifdef VITA_PREP_NEON
    return surface_neon_outside_screen(v, n, m);
#else
    unsigned common=15;
    for (int i=0;i<n;++i) {
        float x=v[i].x, y=v[i].y, z=v[i].z;
        float w=x*m[3]+y*m[7]+z*m[11]+m[15];
        if (!(w>0)) return 0;
        float px=x*m[0]+y*m[4]+z*m[8]+m[12];
        float py=x*m[1]+y*m[5]+z*m[9]+m[13];
        float edge=w*1.01f+.001f;
        common &= (px < -edge) | ((px > edge)<<1) |
                  ((py < -edge)<<2) | ((py > edge)<<3);
        if (!common) return 0;
    }
    return n>0 && common;
#endif
}

#ifdef VITA_SURFACE_REUSE
/* Reuse the lit colour of ONE opaque base-pass dungeon material
 * across instances and frames (surface_prep.h). The material is the
 * texture slot with the most base-pass vertices in the first dungeon frame
 * after a mesh change; reuse_census picks it. */
static surface_reuse reuse;
static int reuse_ready, reuse_dungeon, reuse_slot = -1;
static uint32_t reuse_census[MESH_TEX_CACHE_CAP];
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
/* Cached per-mesh/submesh bounds, per-group boxes, near-plane masks and
 * a small actor point-sample descriptor cache. */
static near_jobs_cache near_jobs_room_cache;
typedef struct {
    SceGxmTexture source;
    SceGxmTexture sample;
    int valid;
} room_actor_sample_entry;
#define ROOM_ACTOR_SAMPLE_SLOTS 32
static room_actor_sample_entry room_actor_samples[ROOM_ACTOR_SAMPLE_SLOTS];
#endif
#ifdef VITA_FAST_HALL
/* Hall: every opaque dungeon material reuses its lit colour through a
 * hash-indexed cache.  See fast_hall.h. */
static fast_hall_cache hall_reuse;
static int hall_ready;
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
const fast_hall_geom_stats *vita_light_geom_stats(void)
{
    return hall_ready ? &hall_reuse.geom.stats : NULL;
}

void vita_light_geom_stats_reset(void)
{
    if (hall_ready) fast_hall_geom_reset_stats(&hall_reuse.geom);
}
#endif
#endif
#ifdef VITA_FAST_OPAQUE
/* Static Hall pass-0 submesh bounds + classification counters. */
static fast_opaque_bounds_cache opaque_bounds;
static fast_opaque_work opaque_work;
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
/* Static-object work counters and per-world moving detector. */
static fast_opaque_work object_opaque_work;
static object_gpu_world_cache object_world_cache;
#endif
#define ROOM_FAST_OPAQUE_WORK(pass) &opaque_work
#endif
#ifdef VITA_REUSE_HOUSE
/* Outside dungeons every texture slot may use the cache: the house light only
 * changes with the time of day. Dungeons keep the single chosen slot. */
#define REUSE_FRAME 1
#define REUSE_PICK(slot) ((unsigned)(slot)<MESH_TEX_CACHE_CAP && (!reuse_dungeon || (slot)==reuse_slot))
#define SURFACE_REUSE_VERTICES (32u * 1024u)   /* 1 MiB */
#else
#define REUSE_FRAME reuse_dungeon
#define REUSE_PICK(slot) (slot==reuse_slot)
#define SURFACE_REUSE_VERTICES (16u * 1024u)   /* 512 KiB of cached colour */
#endif

#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
void perf_text_reuse(unsigned out[4])
{
    static unsigned flushes, max_e, max_u;
    if (reuse.overflowed) flushes++;
    if ((unsigned)reuse.entries > max_e) max_e = (unsigned)reuse.entries;
    if (reuse.used > max_u) max_u = reuse.used;
    out[0] = (unsigned)reuse.entries; out[1] = reuse.used; out[2] = flushes; out[3] = max_u;
}
#endif
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
/* The shop and town use the dungeon drawing paths (same bytes: the colour
 * cache key holds light, normal matrix, material and alpha), instead of
 * lighting and clipping every surface on the CPU for every picture. */
#define ROOM_FAST_MAP(dungeon) 1
#else
#define ROOM_FAST_MAP(dungeon) (dungeon)
#endif
static void reuse_frame_begin(int dungeon)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    /* True hazard: surface_reuse_frame clears/reuses the house colour arena
     * on mesh generation change or overflow. */
    if (reuse_ready &&
        ((reuse.generation != g_mesh_generation && reuse.entries) ||
         reuse.overflowed))
        vert_jobs_join();
#endif
    if (!reuse_ready) {
        reuse_ready = 1;
        surface_reuse_init(&reuse, SURFACE_REUSE_VERTICES);
    }
    if (reuse.generation != g_mesh_generation) reuse_slot = -1;
#if defined(ROOM_PREP_STREAM_SHARE)
    if (surface_reuse_frame(&reuse, g_mesh_generation)) {
        FPS_REASON(FPS_R_REUSE_FLUSH);
        g_prep_stream_epoch++;
    }
#else
    if (surface_reuse_frame(&reuse, g_mesh_generation)) FPS_REASON(FPS_R_REUSE_FLUSH);
#endif
#ifdef VITA_FAST_HALL
    if (ROOM_FAST_MAP(dungeon) && !hall_ready) {
        hall_ready = 1;
        fast_hall_init(&hall_reuse, FAST_HALL_VERTICES);
    }
#endif
    dungeon = ROOM_FAST_MAP(dungeon);
    reuse_dungeon = dungeon;
    memset(reuse_census, 0, sizeof reuse_census);
}

static void reuse_frame_end(void)
{
    if (!reuse_dungeon || reuse_slot >= 0) return;
    uint32_t best = 0;
    for (int i = 0; i < MESH_TEX_CACHE_CAP; i++)
        if (reuse_census[i] > best) { best = reuse_census[i]; reuse_slot = i; }
}
#endif

#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS && \
    defined(VITA_SURFACE_REUSE) && defined(VITA_FAST_HALL)
/* Main thread only looks up existing colour or geometry-tier entries; all
 * final colour arithmetic and clip/fog preparation runs on the worker. */
static int room_defer_hall_prep(const surface_prep_in *in, const mesh_t *m,
                                const mesh_submesh *sub, surface_vertex *out,
                                int *status)
{
    const int subidx = (int)(sub - m->submeshes);
    const surface_reuse_vertex *src = NULL;
    if (vert_jobs_hall_colour_hit(&hall_reuse, in, m, subidx, &src)) {
        if (vert_jobs_submit_prep_reused(in, src, out)) {
            if (status) *status = SURFACE_REUSE_HIT;
            return 1;
        }
        return 0;
    }
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    int geom_dot_fresh = 0;
    const void *geom = vert_jobs_geom_lookup_fresh(&hall_reuse, in, m, subidx,
                                                   &geom_dot_fresh);
    if (geom && vert_jobs_submit_prep_geom_ex(in, geom, out, geom_dot_fresh)) {
        if (status) *status = SURFACE_REUSE_BUILT;
        return 1;
    }
#else
    const void *geom = vert_jobs_geom_lookup(&hall_reuse, in, m, subidx);
    if (geom && vert_jobs_submit_prep_geom(in, geom, out)) {
        if (status) *status = SURFACE_REUSE_BUILT;
        return 1;
    }
#endif
    return 0;
}
#endif

#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
/* The reused material's base pass with every vertex in front of
 * the near plane: stream 0 = this draw's geometry (x,y,z,u,v), stream 1 = the
 * cached colour copied into the surface pool (the reuse arena itself is CPU
 * memory and is rewritten after a flush). Returns 1 when drawn, 0 to take the
 * CPU path, -1 on a GXM error. Same state, order and fragment program as the
 * CPU path; only the vertex program and streams differ. inside_known=1 means
 * VITA_FAST_OPAQUE's conservative AABB proof already established that every
 * vertex is on/in front of the near plane. */
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
static int draw_surface_gpu(SceGxmContext *ctx, const mesh_t *m, const mesh_submesh *sub,
                            const float *world, const float *wvp, const vita2d_texture_vertex *uv,
                            const uint16_t *indices, const SceGxmTexture *texture, int fog_enabled, int lit,
                            int mode, int alpha_pass, int inside_known ROOM_OPAQUE_PARAM)
#else
static int draw_surface_gpu(SceGxmContext *ctx, const mesh_t *m, const mesh_submesh *sub,
                            const float *world, const float *wvp, const vita2d_texture_vertex *uv,
                            const uint16_t *indices, const SceGxmTexture *texture, int fog_enabled, int lit,
                            int inside_known ROOM_OPAQUE_PARAM)
#endif
{
    const xfile_material *mat=&m->materials[sub->material_index];
    surface_prep_in in={.wvp=wvp,.world=world,.vertices=m->vertices+sub->vertex_offset,
        .uv=&uv[0].u,.uv_stride=sizeof(*uv),.count=sub->vertex_count,.alpha=1,
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
        .alpha_pass=alpha_pass,.fog_enabled=fog_enabled,
#else
        .alpha_pass=0,.fog_enabled=fog_enabled,
#endif
        .light=lit ? &stage_light : NULL,.fog=stage_fog,
        .emission={mat->emissive.r,mat->emissive.g,mat->emissive.b},.inv=STAGE_LIGHT_INV,
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
        .mode=mode,.table_factor=0,.mover_flash=0};
#else
        .mode=stage_mode,.table_factor=0,.mover_flash=0};
#endif
    FPS_BEGIN(FPS_T_PREP);
    if (!inside_known && surface_gpu_inside(&in)!=in.count) { FPS_END(FPS_T_PREP); return 0; }
    int status;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    surface_reuse_vertex *stream = NULL;
    if (reuse_dungeon) {
        unsigned vj_epoch = 0;
#if defined(ROOM_PREP_STREAM_SHARE)
        vj_epoch = g_prep_stream_epoch;
#endif
        if (vert_jobs_colour_stream(&hall_reuse, &in, m,
                (int)(sub - m->submeshes), vj_epoch,
                room_vert_stream_alloc, NULL, &stream))
            status = SURFACE_REUSE_BUILT;
    }
    if (!stream) {
        const surface_reuse_vertex *col = reuse_dungeon
            ? fast_hall_lookup(&hall_reuse,&in,m,(int)(sub-m->submeshes),&status)
            : surface_reuse_lookup(&reuse,&in,m,(int)(sub-m->submeshes),&status);
        if (col && !stream) {
#if defined(ROOM_PREP_STREAM_SHARE)
            if (prep_overlap_gxm_recording()) {
                stream=prep_overlap_share_stream(col,(unsigned)in.count,
                    (unsigned)in.count*sizeof(*stream),g_prep_stream_epoch);
            } else
#endif
            {
                stream=ROOM_SURFACE_BUFFER(in.count*sizeof(*stream));
                if (stream) memcpy(stream,col,in.count*sizeof(*stream));
            }
        }
    }
#else
#ifdef VITA_FAST_HALL
    /* Dungeons use the all-material Hall cache; the house keeps its existing
     * reuse cache (hall_reuse is only initialised for dungeon frames). */
    const surface_reuse_vertex *col=reuse_dungeon
        ? fast_hall_lookup(&hall_reuse,&in,m,(int)(sub-m->submeshes),&status)
        : surface_reuse_lookup(&reuse,&in,m,(int)(sub-m->submeshes),&status);
#else
    const surface_reuse_vertex *col=surface_reuse_lookup(&reuse,&in,m,(int)(sub-m->submeshes),&status);
#endif
#if defined(ROOM_PREP_STREAM_SHARE)
    surface_reuse_vertex *stream=NULL;
    if (col) {
        if (prep_overlap_gxm_recording()) {
            stream=prep_overlap_share_stream(col,(unsigned)in.count,
                (unsigned)in.count*sizeof(*stream),g_prep_stream_epoch);
        } else {
            stream=ROOM_SURFACE_BUFFER(in.count*sizeof(*stream));
            if (stream) memcpy(stream,col,in.count*sizeof(*stream));
        }
    }
#else
    surface_reuse_vertex *stream=col ? ROOM_SURFACE_BUFFER(in.count*sizeof(*stream)) : NULL;
    if (stream) memcpy(stream,col,in.count*sizeof(*stream));
#endif
#endif
    FPS_END(FPS_T_PREP);
    if (!stream) return 0;
#ifdef VITA_REUSE_HOUSE
    if (reuse_dungeon)
#endif
    if ((unsigned)reuse_slot<MESH_TEX_CACHE_CAP)
        reuse_census[reuse_slot]+=(uint32_t)in.count;
    FPS_REASON(status==SURFACE_REUSE_HIT ? FPS_R_REUSE_HIT : FPS_R_REUSE_BUILD);
    FPS_REASON(FPS_R_GPU_DRAW);
    FPS_ADD(vertices,(uint32_t)in.count);
    FPS_ADD(bytes,(uint64_t)in.count*sizeof(*stream));
    FPS_ADD(indices,(uint32_t)sub->index_count);
    float u[SURFACE_GPU_UNIFORMS];
    surface_gpu_pack(&in,u);
#ifdef VITA_OPAQUE_HSR
    int opaque=surface_opaque_select(&opaque_vertex_cache,surface_opaque_fp,texture,
        texture_opaque,SURFACE_OVER,0,0,m->vertices+sub->vertex_offset,sub->vertex_count,
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
        g_mesh_generation,alpha_pass,1.f)==SURFACE_OPAQUE_OK;
#else
        g_mesh_generation,0,1.f)==SURFACE_OPAQUE_OK;
#endif
#endif
    FPS_BEGIN(FPS_T_STATE);
    if (sceGxmSetFragmentTexture(ctx,0,texture)<0) return -1;
    sceGxmSetVertexProgram(ctx,surface_wvp_vp);
#if defined(VITA_OPAQUE_HSR) || defined(VITA_NODISCARD_BLEND)
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        SceGxmFragmentProgram *fp = g_room_fc.valid ? g_room_fc.fp
                                                     : ROOM_BLEND_PROGRAM(SURFACE_OVER);
#else
        SceGxmFragmentProgram *fp=ROOM_BLEND_PROGRAM(SURFACE_OVER);
#endif
#ifdef VITA_OPAQUE_HSR
        if (opaque) fp=surface_opaque_fp;
#endif
        ROOM_COUNT_PROGRAM(fp,SURFACE_OVER);
        sceGxmSetFragmentProgram(ctx,fp);
    }
#else
    sceGxmSetFragmentProgram(ctx,surface_fp[SURFACE_OVER]);
#endif
    void *buffer;
    int rc=sceGxmReserveVertexDefaultUniformBuffer(ctx,&buffer)<0 ||
        sceGxmSetUniformDataF(buffer,surface_wvp_param[0],0,16,u+SURFACE_GPU_WVP)<0 ||
        sceGxmSetUniformDataF(buffer,surface_wvp_param[1],0,4,u+SURFACE_GPU_FOG_PARAMS)<0 ||
        sceGxmSetUniformDataF(buffer,surface_wvp_param[2],0,4,u+SURFACE_GPU_FOG_COLOR)<0 ? -1 : 0;
    FPS_END(FPS_T_STATE);
    if (!rc) {
        FPS_BEGIN(FPS_T_SUBMIT);
        rc=sceGxmSetVertexStream(ctx,0,uv)<0 || sceGxmSetVertexStream(ctx,1,stream)<0 ||
           sceGxmDraw(ctx,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,indices,sub->index_count)<0 ? -1 : 0;
        FPS_END(FPS_T_SUBMIT);
#ifdef VITA_OPAQUE_HSR
        opaque_count(opaque,(unsigned)sub->index_count);
#endif
    }
    sceGxmSetVertexProgram(ctx,_vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx,_vita2d_textureFragmentProgram);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (g_room_fc.valid) {
        fillcut_decision fd = g_room_fc.fd;
#ifdef VITA_OPAQUE_HSR
        if (opaque) fd.path = FILLCUT_PATH_STOCK;
#endif
        room_fc_record(&fd, SURFACE_OVER, FILLCUT_CLASS_STAGE,
            sub->index_count, g_room_fc.pass, 0, NULL, NULL,
            g_room_fc.alpha, g_room_fc.mode);
    }
#endif
    return rc<0 ? -1 : 1;
}
#endif

#if defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
/* Adjacent identical-state room stage draw batching.  The
 * GPU-visible chunk is allocated lazily per batch from the existing prep
 * owner bank (during recording) or live surface pool; surface_prep writes
 * directly into it and draw_batch_flush_pending() emits one state + stream +
 * draw with the exact stock vertex bytes and ordered triangle indices.
 * See draw_batch.h. */
static draw_batch stage_draw_batch;
static draw_batch_backend stage_batch_backend;

static int stage_batch_set_texture(void *user, const uint8_t tex[16])
{
    SceGxmTexture t;
    memcpy(&t, tex, sizeof t);
    return sceGxmSetFragmentTexture((SceGxmContext *)user, 0, &t) < 0 ? -1 : 0;
}
static void stage_batch_set_vp(void *user, const void *p)
{
    sceGxmSetVertexProgram((SceGxmContext *)user, (const SceGxmVertexProgram *)p);
}
static void stage_batch_set_fp(void *user, const void *p)
{
    sceGxmSetFragmentProgram((SceGxmContext *)user, (const SceGxmFragmentProgram *)p);
}
static void stage_batch_set_cull(void *user, uint32_t cull)
{
    sceGxmSetCullMode((SceGxmContext *)user, (SceGxmCullMode)cull);
}
static int stage_batch_set_stream(void *user, const void *vertices)
{
    return sceGxmSetVertexStream((SceGxmContext *)user, 0, vertices) < 0 ? -1 : 0;
}
static int stage_batch_draw(void *user, const void *indices, unsigned count)
{
    return sceGxmDraw((SceGxmContext *)user, SCE_GXM_PRIMITIVE_TRIANGLES,
                      SCE_GXM_INDEX_FORMAT_U16, indices, count) < 0 ? -1 : 0;
}
static void stage_batch_restore(void *user)
{
    SceGxmContext *ctx = user;
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}
static void *stage_batch_alloc(void *user, unsigned bytes)
{
    (void)user;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    /* Recording chunks must live in the alternating prep owner bank. */
    if (prep_overlap_gxm_recording())
        return prep_overlap_surface_buffer(bytes);
#endif
    /* Live chunks must come only from the trim-capable surface pool: a
     * vita2d_pool fallback chunk is invisible to surface_trim_tail(), so its
     * 4x slack reservation would stay trapped in the shared transient pool
     * until frame end and can starve later room/UI allocations.  On pool
     * exhaustion return NULL so draw_batch falls back to the stock per-draw
     * path, whose smaller allocations may still fit. */
    return surface_alloc(&surfaces, bytes);
}

static unsigned stage_batch_trim(void *user, void *block,
                                 unsigned old_bytes, unsigned keep_bytes)
{
    (void)user;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_overlap_gxm_recording())
        return prep_overlap_trim_tail(block, old_bytes, keep_bytes);
#endif
    return surface_trim_tail(&surfaces, block, old_bytes, keep_bytes);
}

static void stage_batch_note_surface_error(void)
{
    draw_batch_note_surface_error(&stage_draw_batch);
}

static void stage_batch_note_fallback_alloc_fail(void)
{
    draw_batch_note_fallback_alloc_fail(&stage_draw_batch);
}

static void stage_batch_begin(SceGxmContext *ctx)
{
    _Static_assert(sizeof(surface_vertex) == 80, "surface_v stream layout");
    memset(&stage_batch_backend, 0, sizeof stage_batch_backend);
    stage_batch_backend.set_texture = stage_batch_set_texture;
    stage_batch_backend.set_vp = stage_batch_set_vp;
    stage_batch_backend.set_fp = stage_batch_set_fp;
    stage_batch_backend.set_cull = stage_batch_set_cull;
    stage_batch_backend.set_stream = stage_batch_set_stream;
    stage_batch_backend.draw = stage_batch_draw;
    stage_batch_backend.restore = stage_batch_restore;
    stage_batch_backend.alloc = stage_batch_alloc;
    stage_batch_backend.trim = stage_batch_trim;
    stage_batch_backend.user = ctx;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    draw_batch_session_begin_mode(&stage_draw_batch,
                                  vita2d_get_linear_indices(),
                                  prep_overlap_gxm_recording());
#else
    draw_batch_session_begin_mode(&stage_draw_batch,
                                  vita2d_get_linear_indices(), 0);
#endif
}

static int stage_batch_before_direct(SceGxmContext *ctx)
{
    if (!stage_draw_batch.scope) return 0;
    stage_batch_backend.user = ctx;
    return draw_batch_before_direct(&stage_draw_batch, &stage_batch_backend);
}

static void stage_batch_mesh_cull(SceGxmContext *ctx, SceGxmCullMode mode)
{
    if (stage_draw_batch.scope) {
        draw_batch_note_cull(&stage_draw_batch, (uint32_t)mode);
        return;
    }
    sceGxmSetCullMode(ctx, mode);
}

static int draw_surface_cpu_emit(SceGxmContext *ctx, const surface_vertex *out,
                                 const uint16_t *indices, int count,
                                 int inside, int total,
                                 const SceGxmTexture *texture,
                                 int opaque, int blend)
{
    (void)opaque;
    FPS_BEGIN(FPS_T_STATE);
    if (sceGxmSetFragmentTexture(ctx, 0, texture) < 0) return -1;
    sceGxmSetVertexProgram(ctx, surface_vp);
#if defined(VITA_OPAQUE_HSR) || defined(VITA_NODISCARD_BLEND)
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        SceGxmFragmentProgram *fp = g_room_fc.valid ? g_room_fc.fp
                                                     : ROOM_BLEND_PROGRAM(blend);
#else
        SceGxmFragmentProgram *fp = ROOM_BLEND_PROGRAM(blend);
#endif
#ifdef VITA_OPAQUE_HSR
        if (opaque) fp = surface_opaque_fp;
#endif
        ROOM_COUNT_PROGRAM(fp, blend);
        sceGxmSetFragmentProgram(ctx, fp);
    }
#else
    sceGxmSetFragmentProgram(ctx, surface_fp[blend]);
#endif
    FPS_END(FPS_T_STATE);
    if (!inside) FPS_REASON(FPS_R_REJECT_NEAR);
#ifdef VITA_OPAQUE_HSR
    if (inside) opaque_count(opaque, (unsigned)count);
#endif
    int rc = surface_submit(ctx, out, indices, count, inside, total);
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (g_room_fc.valid) {
        fillcut_decision fd = g_room_fc.fd;
        fd.path = (opaque && surface_opaque_fp) ? FILLCUT_PATH_STOCK : fd.path;
        room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE, (unsigned)count,
            g_room_fc.pass, 0, out ? out[0].scale : NULL,
            out ? out[0].bias : NULL, g_room_fc.alpha, g_room_fc.mode);
    }
#endif
    return rc;
}

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
static int room_near_sink_indexed(void *user, const surface_vertex *v,
                                  const uint16_t *idx, int start, int count)
{
    SceGxmContext *ctx = (SceGxmContext *)user;
    return near_submit(ctx, v, idx + start, count, 0) < 0 ? -1 : 0;
}

static int room_near_sink_poly(void *user, const surface_vertex cut[4], int n)
{
    SceGxmContext *ctx = (SceGxmContext *)user;
    if (n == 4) {
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM
        if (near_submit_trim_quad(ctx, cut) < 0) return -1;
#else
        surface_vertex *out = ROOM_SURFACE_BUFFER(6 * sizeof(*out));
        if (!out) return -1;
        memcpy(out, cut, 3 * sizeof(*out));
        out[3] = cut[0];
        out[4] = cut[2];
        out[5] = cut[3];
        if (near_submit(ctx, out, vita2d_get_linear_indices(), 6, 0) < 0)
            return -1;
#endif
    } else {
        surface_vertex *out = ROOM_SURFACE_BUFFER(3 * sizeof(*out));
        if (!out) return -1;
        memcpy(out, cut, 3 * sizeof(*out));
        if (near_submit(ctx, out, vita2d_get_linear_indices(), 3, 0) < 0)
            return -1;
    }
    return 0;
}

/* Emit a crossing draw through the exact order-preserving near split.  The
 * full vertex array `out` was filled off the main thread by a deferred job;
 * only the crossing triangles' vertices are prepared on the CPU here. */
static int draw_surface_cpu_emit_nearjobs(SceGxmContext *ctx,
                                          const surface_vertex *out,
                                          const uint16_t *indices,
                                          int index_count,
                                          const near_jobs_plan *plan,
                                          const SceGxmTexture *texture,
                                          int opaque, int blend
                                          ROOM_SF_PARAM)
{
    (void)opaque;
    FPS_BEGIN(FPS_T_STATE);
    if (sceGxmSetFragmentTexture(ctx, 0, texture) < 0) return -1;
    sceGxmSetVertexProgram(ctx, surface_vp);
#if defined(VITA_OPAQUE_HSR) || defined(VITA_NODISCARD_BLEND)
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        SceGxmFragmentProgram *fp = g_room_fc.valid ? g_room_fc.fp
                                                     : ROOM_BLEND_PROGRAM(blend);
#else
        SceGxmFragmentProgram *fp = ROOM_BLEND_PROGRAM(blend);
#endif
#ifdef VITA_OPAQUE_HSR
        if (opaque) fp = surface_opaque_fp;
#endif
        ROOM_COUNT_PROGRAM(fp, blend);
        sceGxmSetFragmentProgram(ctx, fp);
    }
#else
    sceGxmSetFragmentProgram(ctx, surface_fp[blend]);
#endif
    FPS_END(FPS_T_STATE);
#ifdef VITA_OPAQUE_HSR
    if (plan->inside) opaque_count(opaque, (unsigned)index_count);
#endif
    near_jobs_sink sink = {ctx, room_near_sink_indexed, room_near_sink_poly};
    near_jobs_cross_stats cs;
    FPS_BEGIN(FPS_T_SUBMIT);
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    int rc;
#if defined(VITA_NEAR_FAST) && VITA_NEAR_FAST
    if (plan->fast)
        rc = near_fast_split(plan->fast, plan, out, indices, index_count,
                             plan->in, &sink, &cs);
    else
#endif
    if (sf_accel)
        rc = near_jobs_split_optimized_sf(plan, out, indices, index_count,
                                          plan->in, sf_accel, &sink, &cs);
    else
        rc = near_jobs_split_optimized(plan, out, indices, index_count,
                                       plan->in, &sink, &cs);
#else
    int rc = near_jobs_split_optimized(plan, out, indices, index_count,
                                       plan->in, &sink, &cs);
#endif
    FPS_END(FPS_T_SUBMIT);
    FPS_ADD(clipped_triangles,
            (uint32_t)(cs.crossing_tris + cs.outside_tris));
    vert_jobs_note_near_split((unsigned)cs.prepared_vertices,
                              (unsigned)cs.clipped_polys,
                              (unsigned)cs.emitted_vertices);
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (g_room_fc.valid) {
        fillcut_decision fd = g_room_fc.fd;
        fd.path = (opaque && surface_opaque_fp) ? FILLCUT_PATH_STOCK : fd.path;
        room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE, (unsigned)index_count,
            g_room_fc.pass, 0, out[0].scale, out[0].bias,
            g_room_fc.alpha, g_room_fc.mode);
    }
#endif
    return rc;
}
#endif

#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
/* Queue a crossing draw's full vertex array: the Hall colour/geometry tier
 * where stock fast_hall_prep() would be used and has an entry (identical
 * bytes, far less light work on the worker), otherwise the full preparation. */
static int room_near_submit(const surface_prep_in *in, const mesh_t *m,
                            const mesh_submesh *sub, surface_vertex *out,
                            int pass, int object, int table_factor, int blend,
                            int slot
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                            , int object_gpu_ok
#endif
                            )
{
#if defined(VITA_SURFACE_REUSE) && defined(VITA_FAST_HALL)
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
    int hall = reuse_dungeon &&
        fast_hall_stage_eligible(pass, object, table_factor, blend==SURFACE_OVER) &&
        (unsigned)slot<MESH_TEX_CACHE_CAP;
#else
    int hall = reuse_dungeon && (pass==0 || pass==1) && !object &&
        !table_factor && blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (object_gpu_ok) hall = 1;
#endif
    int status;
    if (hall && room_defer_hall_prep(in, m, sub, out, &status)) return 1;
#endif
    return vert_jobs_submit_prep(in, out);
}
#endif

/* Called from draw_surface() only inside a draw_stage_pass session.  It
 * performs the exact stock CPU prep directly into the batch chunk, defers
 * complete draws into the ordered batch, and executes the stock sequence
 * immediately (after flushing any pending batch) for near-clipped/direct
 * draws without an extra vertex copy. */
static int draw_surface_cpu_staged(SceGxmContext *ctx, const mesh_t *m,
                                   const mesh_submesh *sub,
                                   const float *world, const float *wvp,
                                   const vita2d_texture_vertex *uv,
                                   const uint16_t *indices,
                                   const SceGxmTexture *texture, int pass,
                                   int object_pass, int table_factor,
                                   int mover_flash, int slot, int mode,
                                   int blend, float alpha, int object,
                                   int fog_enabled, int lit
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                                   , int object_gpu_ok
#endif
                                   ROOM_OPAQUE_PARAM ROOM_DEFER_PARAM ROOM_NEAR_PARAM)
{
    float inv = STAGE_LIGHT_INV;
    const xfile_material *mat = &m->materials[sub->material_index];
    surface_prep_in in = {.wvp=wvp, .world=world,
        .vertices=m->vertices+sub->vertex_offset,
        .uv=&uv[0].u, .uv_stride=sizeof(*uv), .count=sub->vertex_count,
        .alpha=alpha, .alpha_pass=object ? object_pass : pass,
        .fog_enabled=fog_enabled, .light=lit ? &stage_light : NULL,
        .fog=stage_fog,
        .emission={mat->emissive.r, mat->emissive.g, mat->emissive.b},
        .inv=inv, .mode=mode, .table_factor=table_factor,
        .mover_flash=mover_flash};
#ifdef VITA_OPAQUE_HSR
    int opaque = surface_opaque_select(&opaque_vertex_cache, surface_opaque_fp,
        texture, texture_opaque, blend, table_factor, mover_flash,
        m->vertices + sub->vertex_offset, sub->vertex_count, g_mesh_generation,
        object ? object_pass : pass, alpha) == SURFACE_OPAQUE_OK;
#else
    int opaque = 0;
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    SceGxmFragmentProgram *fp = g_room_fc.valid ? g_room_fc.fp
                                                 : ROOM_BLEND_PROGRAM(blend);
#else
    SceGxmFragmentProgram *fp = ROOM_BLEND_PROGRAM(blend);
#endif
#ifdef VITA_OPAQUE_HSR
    if (opaque) fp = surface_opaque_fp;
#endif
    draw_batch_key key;
    draw_batch_key_make(&key, texture, surface_vp, fp,
                        (uint32_t)stage_draw_batch.logical_cull,
                        (uint32_t)vita_depth.test, (uint32_t)vita_depth.write,
                        (uint32_t)blend);
    int plan = draw_batch_plan(&stage_draw_batch, &key,
                               (unsigned)sub->vertex_count,
                               (unsigned)sub->index_count);
    if (plan == DRAW_BATCH_REPLACE) {
        if (draw_batch_flush_pending(&stage_draw_batch, &stage_batch_backend) < 0) {
            stage_batch_note_surface_error();
            return -1;
        }
        plan = DRAW_BATCH_START;
    }
    surface_vertex *out = NULL;
    int staged = 0;
    int fresh_chunk = 0;
    int direct_alloc = 0;
    int chunk_failed = 0;
    if (plan == DRAW_BATCH_DIRECT) {
        direct_alloc = 1;
    } else if (plan == DRAW_BATCH_START) {
        if (draw_batch_begin_chunk(&stage_draw_batch, &stage_batch_backend,
                                   (unsigned)sizeof(surface_vertex),
                                   (unsigned)sub->vertex_count,
                                   (unsigned)sub->index_count) < 0) {
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
            if (stage_draw_batch.recording) {
                /* The prep owner bank allocation already failed the prepared
                 * frame (prep_overlap_fail).  A per-draw fallback cannot make
                 * this recording replayable: abort it cleanly so the host
                 * runs the stock live path for this frame. */
                stage_batch_note_surface_error();
                return -1;
            }
#endif
            /* Live chunk allocation failed: draw this item through the
             * stock per-draw pool allocation (which may still fit). */
            direct_alloc = 1;
            chunk_failed = 1;
        } else {
            out = (surface_vertex *)draw_batch_stage_vertices_n(&stage_draw_batch,
                                                               (unsigned)sub->vertex_count);
            staged = 1;
        }
    } else {
        out = (surface_vertex *)draw_batch_stage_vertices_n(&stage_draw_batch,
                                                           (unsigned)sub->vertex_count);
        staged = 1;
    }
    if (direct_alloc) {
        if (stage_batch_before_direct(ctx) < 0) {
            stage_batch_note_surface_error();
            return -1;
        }
        FPS_BEGIN(FPS_T_ALLOC);
        out = ROOM_SURFACE_BUFFER(sub->vertex_count*sizeof(*out));
        FPS_END(FPS_T_ALLOC);
        if (!out) {
            FPS_REASON(FPS_R_ALLOC_FAIL);
            if (chunk_failed) stage_batch_note_fallback_alloc_fail();
            stage_batch_note_surface_error();
            return -1;
        }
    }
    /* A START chunk already has the maximum per-draw slack; retrying a spill
     * there would open an identically sized fresh chunk and deterministically
     * spill again.  Only an APPEND spill can benefit
     * from a fresh chunk sized for this draw. */
    fresh_chunk = (staged && plan == DRAW_BATCH_START);
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    if (near_plan) {
        near_plan->in = &in;
        if (room_near_submit(&in, m, sub, out, pass, object, table_factor, blend,
                             slot
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                             , object_gpu_ok
#endif
                             )) {
            FPS_BEGIN(FPS_T_PREP);
            FPS_END(FPS_T_PREP);
            FPS_ADD(vertices, (uint32_t)sub->vertex_count);
            FPS_ADD(bytes, (uint64_t)sub->vertex_count * sizeof(*out));
            FPS_ADD(indices, (uint32_t)sub->index_count);
#ifdef ROOM_NEAR_CLIP_BATCH
            /* As stock: append the clipped stream to the open same-state
             * batch.  Spill, no surviving triangle or a failed batch take the
             * direct split below; the staged extent is retained there because
             * the vertex job may still be writing it. */
#if defined(VITA_NEAR_FAST) && VITA_NEAR_FAST
            if (staged && (near_plan->fast
                    ? near_fast_commit(&stage_draw_batch, &key, near_plan->fast,
                        near_plan, &in, near_plan->cpu_indices,
                        (unsigned)sub->vertex_count, (unsigned)sub->index_count)
                    : draw_batch_commit_clipped_planned(&stage_draw_batch,
                        &key, near_plan, &in, indices, (unsigned)sub->vertex_count,
                        (unsigned)sub->index_count)) == 1) {
#else
            if (staged && draw_batch_commit_clipped_planned(&stage_draw_batch,
                    &key, near_plan, &in, indices, (unsigned)sub->vertex_count,
                    (unsigned)sub->index_count) == 1) {
#endif
                ROOM_COUNT_PROGRAM(fp, blend);
#ifdef VITA_OPAQUE_HSR
                opaque_count(opaque, (unsigned)sub->index_count);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
                if (g_room_fc.valid) {
                    fillcut_decision fd = g_room_fc.fd;
                    if (opaque && surface_opaque_fp) fd.path = FILLCUT_PATH_STOCK;
                    room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE,
                        (unsigned)sub->index_count, g_room_fc.pass, 0,
                        out[0].scale, out[0].bias, g_room_fc.alpha,
                        g_room_fc.mode);
                }
#endif
                return 0;
            }
#endif
            if (staged) {
                if (stage_batch_before_direct(ctx) < 0) {
                    stage_batch_note_surface_error();
                    return -1;
                }
                if (!stage_draw_batch.active)
                    draw_batch_abandon_chunk(&stage_draw_batch, &stage_batch_backend);
            }
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
            near_jobs_prep_accel sf_accel;
            memset(&sf_accel, 0, sizeof sf_accel);
#if STAGE_FAST_GEOM
            if (reuse_dungeon && hall_ready) {
                int sf_df = 0;
                const surface_geom_vertex *sf_g = fast_hall_geom_peek(
                    &hall_reuse.geom, &in, m, (int)(sub - m->submeshes),
                    g_mesh_generation, &sf_df);
                if (sf_g) { sf_accel.geom = sf_g; sf_accel.dot_fresh = sf_df; }
            }
#endif
#endif
            return draw_surface_cpu_emit_nearjobs(ctx, out, indices,
                sub->index_count, near_plan, texture, opaque, blend
                ROOM_SF_ARG);
        }
        vert_jobs_note_near_fallback();
        near_plan = NULL;
    }
#endif
    FPS_BEGIN(FPS_T_PREP);
    int inside;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    if (reuse_dungeon && !inside_known)
        vert_jobs_note_main_near((unsigned)sub->vertex_count);
#ifdef VITA_SURFACE_REUSE
    int eligible = REUSE_FRAME && pass==0 && !object && !table_factor &&
                   blend==SURFACE_OVER;
    if (eligible && (unsigned)slot<MESH_TEX_CACHE_CAP)
        reuse_census[slot]+=(uint32_t)sub->vertex_count;
#ifdef VITA_FAST_HALL
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
    int hall_eligible = reuse_dungeon &&
        fast_hall_stage_eligible(pass, object, table_factor, blend==SURFACE_OVER) &&
        (unsigned)slot<MESH_TEX_CACHE_CAP;
#else
    int hall_eligible = reuse_dungeon && (pass==0 || pass==1) && !object &&
        !table_factor && blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (object_gpu_ok) hall_eligible = 1;
#endif
    if (hall_eligible) {
        int status;
        if (inside_known) {
            int deferred = room_defer_hall_prep(&in, m, sub, out, &status);
            if (deferred) {
                inside = sub->vertex_count;
            } else {
                inside = fast_hall_prep(&hall_reuse,&in,m,
                                        (int)(sub-m->submeshes),out,&status);
            }
        } else {
            inside = fast_hall_prep(&hall_reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        }
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (eligible && REUSE_PICK(slot)) {
        int status;
        inside = surface_prep_cached(&reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (inside_known) {
        (void)vert_jobs_submit_prep(&in, out);
        inside = sub->vertex_count;
    } else {
        inside = surface_prep(&in,out);
    }
#else
#ifdef VITA_SURFACE_REUSE
    int eligible = REUSE_FRAME && pass==0 && !object && !table_factor &&
                   blend==SURFACE_OVER;
    if (eligible && (unsigned)slot<MESH_TEX_CACHE_CAP)
        reuse_census[slot]+=(uint32_t)sub->vertex_count;
#ifdef VITA_FAST_HALL
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
    int hall_eligible = reuse_dungeon &&
        fast_hall_stage_eligible(pass, object, table_factor, blend==SURFACE_OVER) &&
        (unsigned)slot<MESH_TEX_CACHE_CAP;
#else
    int hall_eligible = reuse_dungeon && (pass==0 || pass==1) && !object &&
        !table_factor && blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (object_gpu_ok) hall_eligible = 1;
#endif
    if (hall_eligible) {
        int status;
        inside = fast_hall_prep(&hall_reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (eligible && REUSE_PICK(slot)) {
        int status;
        inside = surface_prep_cached(&reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    inside = surface_prep(&in,out);
#endif
    FPS_END(FPS_T_PREP);
    FPS_ADD(vertices,(uint32_t)sub->vertex_count);
    FPS_ADD(bytes,(uint64_t)sub->vertex_count*sizeof(*out));
    FPS_ADD(indices,(uint32_t)sub->index_count);
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM && \
    defined(VITA_STAGE_CLIP_BATCH) && VITA_STAGE_CLIP_BATCH && \
    defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
    int clip_ret = 0;
#ifdef VITA_FPS_PROFILE
    uint64_t clipped_before = stage_draw_batch.session_clipped_triangles;
#endif
    /* Near-plane crossing draw: append the clipped/runs stream in exact
     * triangle order to the open same-state batch instead of flushing the
     * pending batch and emitting a separate allocation + draw per clipped
     * polygon/run.  On capacity spill, flush once and retry in a fresh
     * bounded chunk below; otherwise fall through to the stock direct split
     * path (which flushes any pending batch first). */
    if (staged && inside > 0 && inside < sub->vertex_count) {
        clip_ret = draw_batch_commit_clipped_prepared(&stage_draw_batch, &key,
                    out, indices, (unsigned)sub->vertex_count,
                    (unsigned)sub->index_count);
        if (clip_ret == 1) {
#ifdef VITA_FPS_PROFILE
            FPS_ADD(clipped_triangles,
                    (uint32_t)(stage_draw_batch.session_clipped_triangles -
                               clipped_before));
#endif
            ROOM_COUNT_PROGRAM(fp, blend);
#ifdef VITA_OPAQUE_HSR
            opaque_count(opaque, (unsigned)sub->index_count);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            if (g_room_fc.valid) {
                fillcut_decision fd = g_room_fc.fd;
                if (opaque && surface_opaque_fp) fd.path = FILLCUT_PATH_STOCK;
                room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE,
                    sub->index_count, g_room_fc.pass, 0, out[0].scale,
                    out[0].bias, g_room_fc.alpha, g_room_fc.mode);
            }
#endif
            return 0;
        }
    }
#endif
    if (!staged)
        return draw_surface_cpu_emit(ctx, out, indices, sub->index_count,
                                     inside, sub->vertex_count, texture,
                                     opaque, blend);
    int invalid_draw = 0;
    if (inside == sub->vertex_count) {
        if (draw_batch_commit_prepared(&stage_draw_batch, &key, indices,
                                       (unsigned)sub->vertex_count,
                                       (unsigned)sub->index_count) == 0) {
            ROOM_COUNT_PROGRAM(fp, blend);
#ifdef VITA_OPAQUE_HSR
            if (inside) opaque_count(opaque, (unsigned)sub->index_count);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            if (g_room_fc.valid) {
                fillcut_decision fd = g_room_fc.fd;
                if (opaque && surface_opaque_fp) fd.path = FILLCUT_PATH_STOCK;
                room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE,
                    sub->index_count, g_room_fc.pass, 0, out[0].scale,
                    out[0].bias, g_room_fc.alpha, g_room_fc.mode);
            }
#endif
            return 0;
        }
        /* A staged draw with valid indices and planned chunk capacity always
         * commits; failure means a corrupted index list or failed batch.
         * Never hand that list to the unvalidated stock split path. */
        invalid_draw = 1;
    }
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM && \
    defined(VITA_STAGE_CLIP_BATCH) && VITA_STAGE_CLIP_BATCH && \
    defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
    if (clip_ret == -1) invalid_draw = 1;
#endif
    /* Staged but not committed (near-clipped, all-outside or invalid index
     * list).  Flush any earlier committed draws in this chunk, then execute
     * the stock direct sequence using the already-prepared vertices in the
     * GPU-visible chunk slot; no second copy or allocation is needed. */
    if (inside == 0 || invalid_draw) {
        /* No GXM draw will read these staged vertices (surface_submit
         * returns immediately for inside==0; an invalid draw fails closed),
         * so they are reclaimable. */
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
        /* A deferred job may still be writing this vertex range: retain it
         * in the chunk (never join) until the frame pool reset after the
         * EndScene join. */
        if (!inside_known)
#endif
            draw_batch_discard_staged(&stage_draw_batch);
    }
    if (stage_batch_before_direct(ctx) < 0) {
        stage_batch_note_surface_error();
        return -1;
    }
    if (!stage_draw_batch.active)
        draw_batch_abandon_chunk(&stage_draw_batch, &stage_batch_backend);
#if defined(VITA_NEAR_SUBMIT_TRIM) && VITA_NEAR_SUBMIT_TRIM && \
    defined(VITA_STAGE_CLIP_BATCH) && VITA_STAGE_CLIP_BATCH && \
    defined(VITA_STAGE_BATCH) && VITA_STAGE_BATCH
    if (clip_ret == 2 && staged && !fresh_chunk &&
        inside > 0 && inside < sub->vertex_count) {
        /* Capacity spill: the pending batch has just been flushed (its trim
         * retained this draw's staged vertex prefix) or the empty staged
         * chunk was abandoned.  Retry the exact same prepared draw in a fresh
         * bounded chunk; older draws are already emitted, so order and pixels
         * are unchanged.  If the fresh chunk cannot fit it either, fall back
         * to the stock direct split path using the original `out`. */
        if (draw_batch_begin_chunk(&stage_draw_batch, &stage_batch_backend,
                                   (unsigned)sizeof(surface_vertex),
                                   (unsigned)sub->vertex_count,
                                   (unsigned)sub->index_count) == 0) {
            surface_vertex *retry = (surface_vertex *)
                draw_batch_stage_vertices_n(&stage_draw_batch,
                                            (unsigned)sub->vertex_count);
            if (retry) {
                memcpy(retry, out, (size_t)sub->vertex_count * sizeof(*retry));
                int cr2 = draw_batch_commit_clipped_prepared(&stage_draw_batch,
                    &key, retry, indices, (unsigned)sub->vertex_count,
                    (unsigned)sub->index_count);
                if (cr2 == 1) {
#ifdef VITA_FPS_PROFILE
                    FPS_ADD(clipped_triangles,
                            (uint32_t)(stage_draw_batch.session_clipped_triangles -
                                       clipped_before));
#endif
                    ROOM_COUNT_PROGRAM(fp, blend);
#ifdef VITA_OPAQUE_HSR
                    opaque_count(opaque, (unsigned)sub->index_count);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
                    if (g_room_fc.valid) {
                        fillcut_decision fd = g_room_fc.fd;
                        if (opaque && surface_opaque_fp) fd.path = FILLCUT_PATH_STOCK;
                        room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE,
                            sub->index_count, g_room_fc.pass, 0, out[0].scale,
                            out[0].bias, g_room_fc.alpha, g_room_fc.mode);
                    }
#endif
                    return 0;
                }
                if (cr2 == -1) invalid_draw = 1;
            }
            draw_batch_abandon_chunk(&stage_draw_batch, &stage_batch_backend);
        }
    }
#endif
    if (invalid_draw) {
        /* Invalid index/state in the staged batch path: fail closed instead
         * of reading past the prepared vertex buffer in stock surface_split
         * (out-of-bounds CPU reads) or submitting invalid U16 indices. */
        stage_batch_note_surface_error();
        return -1;
    }
    return draw_surface_cpu_emit(ctx, out, indices, sub->index_count,
                                 inside, sub->vertex_count, texture,
                                 opaque, blend);
}
#endif

static int draw_surface(SceGxmContext *ctx, const mesh_t *m, const mesh_submesh *sub,
                        const float *world, const float *wvp, const vita2d_texture_vertex *uv,
                        const uint16_t *indices, const SceGxmTexture *texture, int pass, int object_pass, int table_factor, int mover_flash, int moving, int slot
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                        , int object_world_stable
#endif
                        ROOM_OPAQUE_PARAM)
{
    (void)slot;
#ifndef VITA_FAST_OPAQUE
    (void)moving;
#endif
    int mode=stage_mode, blend=SURFACE_OVER;
    float alpha=1;
    int object=pass==OBJECT_STATIC || pass==OBJECT_POSED;
    int fog_enabled=pass>=0 ? pass<2 : object && object_pass<2;
    int lit=stage_lit;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    int inside_known=0;
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    near_jobs_plan near_plan_local;
    near_jobs_plan *near_plan = NULL;
    unsigned near_reason = 0;
    int near_cross = 0;
    if (pass == OBJECT_STATIC || pass == OBJECT_POSED)
        near_reason |= VJ_NEAR_REASON_OBJECT;
#endif
    float normal_matrix[16]={0};
#if !ROOM_STAGE_PLAN
    if (pass<0) {
        object_normal_matrix(normal_matrix,world);
        world=normal_matrix;
    }
#endif
    if (object) {
        const stage_record_t *r=scene1_current_stage_record();
        lit=lit && r && r->maplight;
        mode=1;
        if (object_pass>=2) alpha=overlay_state(3).alpha/255.f;
        if (object_pass==3) blend=SURFACE_ADD;
    } else if (pass==RECORD_UNLIT || pass==RECORD_LIT) {
        lit=pass==RECORD_LIT && stage_lit;
        mode=pass==RECORD_LIT ? 3 : 1;
    } else if (pass==RECORD_PREPASS) {
        mode=3;
        blend=SURFACE_ADD;
    } else if (pass>=2) {
        const stage_record_t *r=scene1_current_stage_record();
        vita_overlay state=overlay_state(pass);
        mode=r ? (pass==2 ? r->waterdrawcode : r->hikaridrawcode) : 0;
        alpha=state.alpha/255.f;
        if (state.src==D3DBLEND_ONE) blend=SURFACE_ADD;
        else if (state.dst==D3DBLEND_ONE) blend=SURFACE_ALPHA_ADD;
    }
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    /* Alpha-0 water/hikari overlay and object pass-2/3 submeshes produce
     * scale.a == 0, so every fragment is discarded by the shipped surface
     * fragment programs (and the qualifying no-discard variants are exact
     * RGB no-ops for source alpha 0).  Skip before allocation/state changes. */
    if (glc_stage_overlay_alpha_noop(alpha)) {
        glc_note_stage_overlay_skip();
        return 0;
    }
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    memset(&g_room_fc, 0, sizeof g_room_fc);
    g_room_fc.fd = room_fc_decide_prep(texture, texture_opaque,
        m->vertices + sub->vertex_offset, sub->vertex_count,
        object ? object_pass : pass, alpha, blend, fog_enabled, mode,
        table_factor, mover_flash, 0);
    g_room_fc.fp = room_fc_program(&g_room_fc.fd, blend);
    g_room_fc.valid = 1;
    g_room_fc.blend = blend;
    g_room_fc.pass = pass;
    g_room_fc.alpha_pass = object ? object_pass : pass;
    g_room_fc.mode = mode;
    g_room_fc.alpha = alpha;
#endif
#if ROOM_STAGE_PLAN
    /* The normal matrix only feeds lighting; unlit RECORD_UNLIT sky and
     * unlit object draws never read in->world, so skip the per-submesh
     * cofactor transform when lit is false. */
    if (pass<0 && lit) {
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
        if (!stage_fast_normal_get(&g_sf_normal, world, normal_matrix)) {
            object_normal_matrix(normal_matrix, world);
            stage_fast_normal_put(&g_sf_normal, world, normal_matrix);
        }
#else
        object_normal_matrix(normal_matrix,world);
#endif
        world=normal_matrix;
    }
#endif
#ifdef VITA_FAST_OPAQUE
    int fast_attempted_gpu=0;
    /* Static Hall opaque pass 0: use the persistent local AABB to skip
     * provably offscreen/behind-near submeshes and hand provably in-front
     * submeshes to the existing GPU transform. Anything uncertain keeps the
     * exact per-vertex reference path below.
     * VITA_FAST_OPAQUE_P1: the opaque ext_tga pass 1 has the same
     * SURFACE_OVER blend, alpha=1 (stage_alpha(1)==stage_alpha(0)) and
     * stage_mode; draw_surface_gpu() therefore builds the identical cached
     * colour/alpha stream and state for it.  Apply the same proof there. */
    int fast_eligible = reuse_dungeon && ROOM_FAST_OPAQUE_PASS(pass) && !object && !table_factor &&
        blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP &&
        !mover_flash && !moving && alpha==1 &&
        mode==stage_mode && sub->vertex_count>0 && surface_wvp_vp;
    if (fast_eligible) {
        /* This draw has already been classified conservatively; do not let
         * the legacy single-slot GPU branch scan it a second time. */
        fast_attempted_gpu=1;
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        fast_opaque_work *nwork = ROOM_FAST_OPAQUE_WORK(pass);
        uint32_t nb0 = nwork->bounds_build;
#endif
        const fast_opaque_aabb *box = fast_opaque_bounds_get(&opaque_bounds, m, sub,
            (int)(sub-m->submeshes), g_mesh_generation, ROOM_FAST_OPAQUE_WORK(pass));
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
        int cls = room_sf_classify(box, wvp, sub->vertex_count,
                                   ROOM_FAST_OPAQUE_WORK(pass));
#else
        int cls = fast_opaque_classify(box, wvp, sub->vertex_count,
                                       ROOM_FAST_OPAQUE_WORK(pass));
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
        if (cls != FAST_OPAQUE_REJECT_SCREEN && cls != FAST_OPAQUE_REJECT_NEAR)
            inside_known = vert_jobs_aabb_in_front(box->min, box->max, wvp);
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        if (cls != FAST_OPAQUE_REJECT_SCREEN && cls != FAST_OPAQUE_REJECT_NEAR &&
            !inside_known) {
            if (!box) near_reason |= VJ_NEAR_REASON_NO_BOX;
            else {
                int rel = near_jobs_aabb_relation(box->min, box->max, wvp);
                if (rel == NEAR_JOBS_BOX_CROSS)
                    near_reason |= VJ_NEAR_REASON_BOX_CROSS;
                else if (rel != NEAR_JOBS_BOX_FRONT &&
                         rel != NEAR_JOBS_BOX_BEHIND)
                    near_reason |= VJ_NEAR_REASON_BOX_COARSE;
            }
            if (nwork->bounds_build != nb0)
                near_reason |= VJ_NEAR_REASON_FIRST;
        }
#endif
        if (cls==FAST_OPAQUE_REJECT_SCREEN) {
            FPS_REASON(FPS_R_REJECT_SCREEN);
            return 0;
        }
        if (cls==FAST_OPAQUE_REJECT_NEAR) {
            FPS_REASON(FPS_R_REJECT_NEAR);
            return 0;
        }
        if (cls==FAST_OPAQUE_GPU) {
#ifdef VITA_STAGE_BATCH
            if (stage_batch_before_direct(ctx)<0) return -1;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
            int g=draw_surface_gpu(ctx,m,sub,world,wvp,uv,indices,texture,fog_enabled,lit,stage_mode,pass,1 ROOM_OPAQUE_ARG);
#else
            int g=draw_surface_gpu(ctx,m,sub,world,wvp,uv,indices,texture,fog_enabled,lit,1 ROOM_OPAQUE_ARG);
#endif
            if (g) return g<0 ? -1 : 0;
#ifdef VITA_SIM_COST
            /* The GPU draw failed (e.g. Hall colour cache full): report the
             * vertices under the CPU path actually taken below. */
            if (opaque_work.gpu) opaque_work.gpu--;
            opaque_work.vertices_gpu -= (uint64_t)sub->vertex_count;
            opaque_work.cpu++;
            opaque_work.vertices_cpu += (uint64_t)sub->vertex_count;
#endif
            FPS_REASON(FPS_R_GPU_FALLBACK);
        }
    }
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    /* Static dungeon objects on pass 0/1 with an unchanged world use the
     * same conservative local-AABB proof, cached geometry/final colour and
     * GPU clip/fog transform as the Hall opaque floor passes.  Moving objects,
     * unproved submeshes and full caches fall back to the exact CPU path. */
    int object_gpu_ok = object_gpu_draw_eligible(pass, object_pass, alpha,
        blend, table_factor, mover_flash, object_world_stable,
        sub->vertex_count, surface_wvp_vp != NULL) &&
        reuse_dungeon && mode == 1 && (unsigned)slot < MESH_TEX_CACHE_CAP;
    if (object_gpu_ok) {
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        uint32_t ob0 = object_opaque_work.bounds_build;
#endif
        const fast_opaque_aabb *box = fast_opaque_bounds_get(&opaque_bounds, m, sub,
            (int)(sub-m->submeshes), g_mesh_generation, &object_opaque_work);
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
        int cls = room_sf_classify(box, wvp, sub->vertex_count,
                                   &object_opaque_work);
#else
        int cls = fast_opaque_classify(box, wvp, sub->vertex_count,
                                       &object_opaque_work);
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
        if (cls != FAST_OPAQUE_REJECT_SCREEN && cls != FAST_OPAQUE_REJECT_NEAR)
            inside_known = vert_jobs_aabb_in_front(box->min, box->max, wvp);
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        if (cls != FAST_OPAQUE_REJECT_SCREEN && cls != FAST_OPAQUE_REJECT_NEAR &&
            !inside_known) {
            if (!box) near_reason |= VJ_NEAR_REASON_NO_BOX;
            else {
                int rel = near_jobs_aabb_relation(box->min, box->max, wvp);
                if (rel == NEAR_JOBS_BOX_CROSS)
                    near_reason |= VJ_NEAR_REASON_BOX_CROSS;
                else if (rel != NEAR_JOBS_BOX_FRONT &&
                         rel != NEAR_JOBS_BOX_BEHIND)
                    near_reason |= VJ_NEAR_REASON_BOX_COARSE;
            }
            if (object_opaque_work.bounds_build != ob0)
                near_reason |= VJ_NEAR_REASON_FIRST;
        }
#endif
        if (cls==FAST_OPAQUE_REJECT_SCREEN) {
            FPS_REASON(FPS_R_REJECT_SCREEN);
            return 0;
        }
        if (cls==FAST_OPAQUE_REJECT_NEAR) {
            FPS_REASON(FPS_R_REJECT_NEAR);
            return 0;
        }
        if (cls==FAST_OPAQUE_GPU) {
#ifdef VITA_STAGE_BATCH
            if (stage_batch_before_direct(ctx)<0) return -1;
#endif
            int g=draw_surface_gpu(ctx,m,sub,world,wvp,uv,indices,texture,
                fog_enabled,lit,1,object_pass,1 ROOM_OPAQUE_ARG);
            if (g) return g<0 ? -1 : 0;
            if (object_opaque_work.gpu) object_opaque_work.gpu--;
            object_opaque_work.vertices_gpu -= (uint64_t)sub->vertex_count;
            object_opaque_work.cpu++;
            object_opaque_work.vertices_cpu += (uint64_t)sub->vertex_count;
            FPS_REASON(FPS_R_GPU_FALLBACK);
        }
    }
#endif
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
    /* Extend the conservative group cull to negative RECORD_PREPASS
     * / RECORD_UNLIT / RECORD_LIT passes as well as stage/object passes.
     * Fast-opaque pass 0/1 classification above is unchanged. */
#if defined(VITA_FAST_OPAQUE)
    if (!fast_eligible && mapcol_maptype() >= 1)
#else
    if (mapcol_maptype() >= 1)
#endif
    {
        FPS_BEGIN(FPS_T_CULL);
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        uint32_t db0 = dungeon_group_work.bounds_build;
#endif
        const dungeon_cull_aabb *cull_box = dungeon_cull_bounds_get(&dungeon_group_bounds,
            m, (int)(sub - m->submeshes), sub->vertex_offset, sub->vertex_count,
            g_mesh_generation, &dungeon_group_work);
        int cull = dungeon_cull_classify(cull_box, wvp, sub->vertex_count,
                                         &dungeon_group_work);
        FPS_END(FPS_T_CULL);
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
        if (cull == DUNGEON_CULL_VISIBLE)
            inside_known = vert_jobs_aabb_in_front(cull_box->min, cull_box->max, wvp);
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        if (cull == DUNGEON_CULL_VISIBLE && !inside_known) {
            if (!cull_box) near_reason |= VJ_NEAR_REASON_NO_BOX;
            else {
                int rel = near_jobs_aabb_relation(cull_box->min, cull_box->max, wvp);
                if (rel == NEAR_JOBS_BOX_CROSS)
                    near_reason |= VJ_NEAR_REASON_BOX_CROSS;
                else if (rel != NEAR_JOBS_BOX_FRONT &&
                         rel != NEAR_JOBS_BOX_BEHIND)
                    near_reason |= VJ_NEAR_REASON_BOX_COARSE;
            }
            if (dungeon_group_work.bounds_build != db0)
                near_reason |= VJ_NEAR_REASON_FIRST;
        }
#endif
        if (cull == DUNGEON_CULL_REJECT_SCREEN) {
            FPS_REASON(FPS_R_REJECT_SCREEN);
            return 0;
        }
        if (cull == DUNGEON_CULL_REJECT_NEAR) {
            FPS_REASON(FPS_R_REJECT_NEAR);
            return 0;
        }
    }
#endif
    if (ROOM_FAST_OPAQUE_PASS(pass) && !object && sub->vertex_count>0) {
        FPS_BEGIN(FPS_T_CULL);
        int beyond=outside_screen(m->vertices+sub->vertex_offset,sub->vertex_count,wvp);
        FPS_END(FPS_T_CULL);
        if (beyond) { FPS_REASON(FPS_R_REJECT_SCREEN); return 0; }
    }
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    if (reuse_dungeon && !inside_known && sub->vertex_count > 0 && m->vertices &&
        indices && sub->index_count > 0) {
        surface_prep_in near_in;
        memset(&near_in, 0, sizeof near_in);
        near_in.wvp = wvp;
        near_in.vertices = m->vertices + sub->vertex_offset;
        near_in.count = sub->vertex_count;
        if (near_jobs_plan_build(&near_jobs_room_cache, &near_plan_local,
                &near_in, m, (int)(sub - m->submeshes), g_mesh_generation)) {
            near_plan_local.reason = (int)near_reason;
            near_jobs_tri_counts ntc;
#if defined(VITA_NEAR_FAST) && VITA_NEAR_FAST
            int base_ok = near_plan_local.all_inside || near_plan_local.all_outside;
            if (!base_ok) {
                int usable;
                /* `indices` is a copy of these in GPU memory (uncached) */
                const uint16_t *own = m->indices + sub->index_offset;
                base_ok = near_fast_scan(&room_near_fast, &near_plan_local, own,
                                         sub->index_count, &ntc, &usable) == 0;
                if (base_ok && usable) {
                    near_plan_local.fast = &room_near_fast;
                    near_plan_local.cpu_indices = own;
                }
            }
#else
            int base_ok = near_plan_local.all_inside || near_plan_local.all_outside ||
                near_jobs_plan_triangles(&near_plan_local, indices,
                                         sub->index_count, &ntc) == 0;
#endif
            if (base_ok) {
                if (!near_reason) near_reason = VJ_NEAR_REASON_NO_BOX;
                near_plan_local.reason = (int)near_reason;
                vert_jobs_note_near_cache(0u, 0u,
                    near_plan_local.mask_reused ? 1u : 0u);
                if (near_plan_local.all_outside) {
                    vert_jobs_note_near_draw((unsigned)sub->vertex_count,
                        near_reason, VJ_NEAR_RESULT_OUTSIDE, 0, 0, 0,
                        0, 0, near_plan_local.cache_hit,
                        near_plan_local.first_use, near_plan_local.box_proved,
                        near_plan_local.group_proved,
                        near_plan_local.scanned ? (unsigned)sub->vertex_count : 0u);
                    FPS_REASON(FPS_R_REJECT_NEAR);
                    return 0;
                } else if (near_plan_local.all_inside) {
                    vert_jobs_note_near_draw((unsigned)sub->vertex_count,
                        near_reason, VJ_NEAR_RESULT_INSIDE, 0, 0, 0,
                        0, 0, near_plan_local.cache_hit,
                        near_plan_local.first_use, near_plan_local.box_proved,
                        near_plan_local.group_proved,
                        near_plan_local.scanned ? (unsigned)sub->vertex_count : 0u);
                    inside_known = 1;
                } else {
                    vert_jobs_note_near_draw((unsigned)sub->vertex_count,
                        near_reason, VJ_NEAR_RESULT_CROSS,
                        (unsigned)ntc.inside, (unsigned)ntc.crossing,
                        (unsigned)ntc.outside, 0, 0,
                        near_plan_local.cache_hit, near_plan_local.first_use,
                        near_plan_local.box_proved,
                        near_plan_local.group_proved,
                        near_plan_local.scanned ? (unsigned)sub->vertex_count : 0u);
                    near_plan = &near_plan_local;
                    near_cross = 1;
                }
            } else {
                near_reason |= VJ_NEAR_REASON_FALLBACK;
                near_plan_local.reason = (int)near_reason;
                vert_jobs_note_near_draw((unsigned)sub->vertex_count,
                    near_reason, VJ_NEAR_RESULT_FALLBACK, 0, 0, 0, 0, 0,
                    0, 0, 0, 0, (unsigned)sub->vertex_count);
            }
        } else {
            near_reason |= VJ_NEAR_REASON_FALLBACK;
            vert_jobs_note_near_draw((unsigned)sub->vertex_count,
                near_reason, VJ_NEAR_RESULT_FALLBACK, 0, 0, 0, 0, 0,
                0, 0, 0, 0, (unsigned)sub->vertex_count);
        }
    }
#endif
#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
    /* Same eligibility as the reuse branch below, restricted to the chosen slot. */
#ifdef VITA_FAST_OPAQUE
    if (ROOM_NEAR_GPU_GUARD !fast_attempted_gpu && surface_wvp_vp && REUSE_FRAME && pass==0 && !object && !table_factor && blend==SURFACE_OVER &&
        slot>=0 && REUSE_PICK(slot) && !mover_flash && alpha==1 && mode==stage_mode) {
#else
    if (ROOM_NEAR_GPU_GUARD surface_wvp_vp && REUSE_FRAME && pass==0 && !object && !table_factor && blend==SURFACE_OVER &&
        slot>=0 && REUSE_PICK(slot) && !mover_flash && alpha==1 && mode==stage_mode) {
#endif
#ifdef VITA_STAGE_BATCH
        if (stage_batch_before_direct(ctx)<0) return -1;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
        int g=draw_surface_gpu(ctx,m,sub,world,wvp,uv,indices,texture,fog_enabled,lit,stage_mode,pass,0 ROOM_OPAQUE_ARG);
#else
        int g=draw_surface_gpu(ctx,m,sub,world,wvp,uv,indices,texture,fog_enabled,lit,0 ROOM_OPAQUE_ARG);
#endif
        if (g) return g<0 ? -1 : 0;
        FPS_REASON(FPS_R_GPU_FALLBACK);
    }
#endif
#ifdef VITA_STAGE_BATCH
    if (stage_draw_batch.scope)
        return draw_surface_cpu_staged(ctx,m,sub,world,wvp,uv,indices,texture,
                                       pass,object_pass,table_factor,mover_flash,
                                       slot,mode,blend,alpha,object,fog_enabled,
                                       lit
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                                       ,object_gpu_ok
#endif
                                       ROOM_OPAQUE_ARG ROOM_DEFER_ARG ROOM_NEAR_ARG);
#endif
    FPS_BEGIN(FPS_T_ALLOC);
#ifdef VITA_FPS_PROFILE
    unsigned pool_before=surfaces.bytes;
#endif
    surface_vertex *out=ROOM_SURFACE_BUFFER(sub->vertex_count*sizeof(*out));
    FPS_END(FPS_T_ALLOC);
#ifdef VITA_FPS_PROFILE
    if (out && surfaces.bytes==pool_before) FPS_REASON(FPS_R_ALLOC_POOL);
#endif
    if (!out) { FPS_REASON(FPS_R_ALLOC_FAIL); return -1; }
    float inv=STAGE_LIGHT_INV;
    const xfile_material *mat=&m->materials[sub->material_index];
    surface_prep_in in={.wvp=wvp,.world=world,.vertices=m->vertices+sub->vertex_offset,
        .uv=&uv[0].u,.uv_stride=sizeof(*uv),.count=sub->vertex_count,.alpha=alpha,
        .alpha_pass=object ? object_pass : pass,.fog_enabled=fog_enabled,
        .light=lit ? &stage_light : NULL,.fog=stage_fog,
        .emission={mat->emissive.r,mat->emissive.g,mat->emissive.b},.inv=inv,
        .mode=mode,.table_factor=table_factor,.mover_flash=mover_flash};
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    /* The sky's frame copy scales the UVs of non-square images only; for the
     * rest read the mesh's own cached UVs, not the uncached mapped copy. */
    if (pass==RECORD_UNLIT && (unsigned)slot<(unsigned)g_mesh_tex_cache.count) {
        const sprite_t *image=g_mesh_tex_cache.entries[slot].sprite;
        if (image && image->width==image->height) {
            in.uv=&in.vertices[0].u;
            in.uv_stride=sizeof(*in.vertices);
        }
    }
#endif
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    if (near_plan) {
        near_plan->in = &in;
        if (vert_jobs_submit_prep(&in, out)) {
            FPS_BEGIN(FPS_T_PREP);
            FPS_END(FPS_T_PREP);
            FPS_ADD(vertices, (uint32_t)sub->vertex_count);
            FPS_ADD(bytes, (uint64_t)sub->vertex_count * sizeof(*out));
            FPS_ADD(indices, (uint32_t)sub->index_count);
#ifdef VITA_OPAQUE_HSR
            int nopaque = surface_opaque_select(&opaque_vertex_cache, surface_opaque_fp,
                texture, texture_opaque, blend, table_factor, mover_flash,
                m->vertices + sub->vertex_offset, sub->vertex_count,
                g_mesh_generation, object ? object_pass : pass,
                alpha) == SURFACE_OPAQUE_OK;
#else
            int nopaque = 0;
#endif
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
            near_jobs_prep_accel sf_accel;
            memset(&sf_accel, 0, sizeof sf_accel);
#if STAGE_FAST_GEOM
            if (reuse_dungeon && hall_ready) {
                int sf_df = 0;
                const surface_geom_vertex *sf_g = fast_hall_geom_peek(
                    &hall_reuse.geom, &in, m, (int)(sub - m->submeshes),
                    g_mesh_generation, &sf_df);
                if (sf_g) { sf_accel.geom = sf_g; sf_accel.dot_fresh = sf_df; }
            }
#endif
#endif
            return draw_surface_cpu_emit_nearjobs(ctx, out, indices,
                sub->index_count, near_plan, texture, nopaque, blend
                ROOM_SF_ARG);
        }
        vert_jobs_note_near_fallback();
        near_plan = NULL;
    }
#endif
    FPS_BEGIN(FPS_T_PREP);
    int inside;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    if (reuse_dungeon && !inside_known)
        vert_jobs_note_main_near((unsigned)sub->vertex_count);
#ifdef VITA_SURFACE_REUSE
    int eligible=REUSE_FRAME && pass==0 && !object && !table_factor && blend==SURFACE_OVER;
    if (eligible && (unsigned)slot<MESH_TEX_CACHE_CAP) reuse_census[slot]+=(uint32_t)sub->vertex_count;
#ifdef VITA_FAST_HALL
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
    int hall_eligible=reuse_dungeon &&
        fast_hall_stage_eligible(pass, object, table_factor, blend==SURFACE_OVER) &&
        (unsigned)slot<MESH_TEX_CACHE_CAP;
#else
    int hall_eligible=reuse_dungeon && (pass==0 || pass==1) && !object &&
        !table_factor && blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (object_gpu_ok) hall_eligible = 1;
#endif
    if (hall_eligible) {
        int status = SURFACE_REUSE_OFF;
        int deferred = inside_known &&
            room_defer_hall_prep(&in, m, sub, out, &status);
        if (deferred) inside = sub->vertex_count;
        else inside = fast_hall_prep(&hall_reuse,&in,m,
                                     (int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (eligible && REUSE_PICK(slot)) {
        int status;
        inside=surface_prep_cached(&reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (inside_known && vert_jobs_submit_prep(&in, out)) {
        inside = sub->vertex_count;
    } else {
        inside=surface_prep(&in,out);
    }
#else
#ifdef VITA_SURFACE_REUSE
    int eligible=REUSE_FRAME && pass==0 && !object && !table_factor && blend==SURFACE_OVER;
    if (eligible && (unsigned)slot<MESH_TEX_CACHE_CAP) reuse_census[slot]+=(uint32_t)sub->vertex_count;
#ifdef VITA_FAST_HALL
    /* Every eligible dungeon floor material uses the cache.  Pass 1 is the
     * ext_tga pass: it keeps SURFACE_OVER blending and stage_alpha(1) is
     * identical to stage_alpha(0), and the key still contains alpha_pass and
     * the light/mode/mover inputs.  Water (2) and hikari (3) keep their
     * overlay alpha/blend path unless VITA_FAST_HALL_OVERLAY opts them into
     * the same colour cache (the key includes alpha/alpha_pass/mode; blend
     * stays per-draw).  Clip position and fog are still recomputed. */
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
    int hall_eligible=reuse_dungeon &&
        fast_hall_stage_eligible(pass, object, table_factor, blend==SURFACE_OVER) &&
        (unsigned)slot<MESH_TEX_CACHE_CAP;
#else
    int hall_eligible=reuse_dungeon && (pass==0 || pass==1) && !object &&
        !table_factor && blend==SURFACE_OVER && (unsigned)slot<MESH_TEX_CACHE_CAP;
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (object_gpu_ok) hall_eligible = 1;
#endif
    if (hall_eligible) {
        int status;
        inside=fast_hall_prep(&hall_reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    if (eligible && REUSE_PICK(slot)) {
        int status;
        inside=surface_prep_cached(&reuse,&in,m,(int)(sub-m->submeshes),out,&status);
        if (status==SURFACE_REUSE_HIT) FPS_REASON(FPS_R_REUSE_HIT);
        else if (status==SURFACE_REUSE_BUILT) FPS_REASON(FPS_R_REUSE_BUILD);
        else if (status==SURFACE_REUSE_FULL) FPS_REASON(FPS_R_REUSE_FULL);
        else FPS_REASON(FPS_R_REUSE_OFF);
    } else
#endif
    inside=surface_prep(&in,out);
#endif
    FPS_END(FPS_T_PREP);
    FPS_ADD(vertices,(uint32_t)sub->vertex_count);
    FPS_ADD(bytes,(uint64_t)sub->vertex_count*sizeof(*out));
    FPS_ADD(indices,(uint32_t)sub->index_count);
#ifdef VITA_OPAQUE_HSR
    int opaque=surface_opaque_select(&opaque_vertex_cache,surface_opaque_fp,texture,
        texture_opaque,blend,table_factor,mover_flash,m->vertices+sub->vertex_offset,
        sub->vertex_count,g_mesh_generation,object ? object_pass : pass,
        alpha)==SURFACE_OPAQUE_OK;
#endif
    FPS_BEGIN(FPS_T_STATE);
    if (sceGxmSetFragmentTexture(ctx,0,texture)<0) return -1;
    sceGxmSetVertexProgram(ctx,surface_vp);
#if defined(VITA_OPAQUE_HSR) || defined(VITA_NODISCARD_BLEND)
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        SceGxmFragmentProgram *fp = g_room_fc.valid ? g_room_fc.fp
                                                     : ROOM_BLEND_PROGRAM(blend);
#else
        SceGxmFragmentProgram *fp=ROOM_BLEND_PROGRAM(blend);
#endif
#ifdef VITA_OPAQUE_HSR
        if (opaque) fp=surface_opaque_fp;
#endif
        ROOM_COUNT_PROGRAM(fp,blend);
        sceGxmSetFragmentProgram(ctx,fp);
    }
#else
    sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
    FPS_END(FPS_T_STATE);
    if (!inside) FPS_REASON(FPS_R_REJECT_NEAR);
#ifdef VITA_OPAQUE_HSR
    if (inside) opaque_count(opaque,(unsigned)sub->index_count);
#endif
    int rc=surface_submit(ctx,out,indices,sub->index_count,inside,sub->vertex_count);
    sceGxmSetVertexProgram(ctx,_vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx,_vita2d_textureFragmentProgram);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (g_room_fc.valid) {
        fillcut_decision fd = g_room_fc.fd;
        if (opaque && surface_opaque_fp) fd.path = FILLCUT_PATH_STOCK;
        room_fc_record(&fd, blend, FILLCUT_CLASS_STAGE, sub->index_count,
            g_room_fc.pass, 0, out[0].scale, out[0].bias,
            g_room_fc.alpha, g_room_fc.mode);
    }
#endif
    return rc;
}

/* A null stage texture hook selects the diffuse stream. The walker uses
 * reflected uniform scale and rotation, so normalize the world normal. */
static int draw_untextured(SceGxmContext *ctx, const mesh_t *m,
    const mesh_submesh *sub, const float *world, float *wvp, uint16_t *indices, int pass)
{
    if (!world || sub->vertex_count <= 0 || !m->materials ||
        (unsigned)sub->material_index >= (unsigned)m->material_count) return -1;
    float inv = STAGE_LIGHT_INV;
    const xfile_material *mat = &m->materials[sub->material_index];
    float emission[] = {mat->emissive.r, mat->emissive.g, mat->emissive.b};
    vita2d_color_vertex *out = vita2d_pool_memalign(sub->vertex_count * sizeof(*out), 16);
    if (!out) return -1;
    for (int i = 0; i < sub->vertex_count; i++) {
        const mesh_vertex *v = &m->vertices[sub->vertex_offset + i];
        float rgb[3];
        stage_vertex_color(stage_lit ? &stage_light : NULL,world,v,emission,inv,rgb);
        unsigned color = v->diffuse & 0xff000000u;
        float fog = pass<2 ? surface_fog(stage_fog,
            v->x*wvp[3]+v->y*wvp[7]+v->z*wvp[11]+wvp[15]) : 0;
        for (int k=0;k<3;k++) {
            float target=((stage_fog.argb>>(16-8*k))&255)/255.f;
            color |= (unsigned)(255*(rgb[k]+fog*(target-rgb[k]))+.5f) << (k*8);
        }
        out[i] = (vita2d_color_vertex){v->x, v->y, v->z, color};
    }
    sceGxmSetVertexProgram(ctx, _vita2d_colorVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_colorFragmentProgram);
    void *uniforms;
    int failed = sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms) < 0 ||
        sceGxmSetUniformDataF(uniforms, _vita2d_colorWvpParam, 0, 16, wvp) < 0 ||
        near_draw(ctx, wvp, out, sub->vertex_count,
                  indices + sub->index_offset, sub->index_count, 0, 1) < 0;
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    if (pass<2) sceGxmSetFragmentProgram(ctx,_vita2d_textureFragmentProgram);
    if (failed || (pass>=2 && begin_overlay(ctx, pass) < 0)) return -1;
    return 0;
}

/* A registered hook replaces the cached texture even when it returns
 * NULL. Never fall back to the embedded bitmap for an invalid selector. */
static int stage_texture_override(scene1_walker_slot_action action, sprite_t **out)
{
    int k;
    switch (action) {
    case SCENE1_WALKER_SLOT_WATER:
    case SCENE1_WALKER_SLOT_HIKARI:
        k=vita_animated_frame(render_tick,water_period,water_speed);
        *out=(unsigned)k<(unsigned)water_count ? &water[k] : NULL;
        break;
    case SCENE1_WALKER_SLOT_KABE:
        k=g_scene_walls_selector;
        *out=(unsigned)k<SCENE_WALLS_COUNT ? &g_scene_walls[k] : NULL;
        break;
    case SCENE1_WALKER_SLOT_YUKA:
        k=g_scene_floor_selector;
        *out=(unsigned)k<SCENE_FLOOR_COUNT ? &g_scene_floor[k] : NULL;
        break;
    case SCENE1_WALKER_SLOT_JUTAN:
        k=g_scene_jutan_selector;
        *out=(unsigned)k<SCENE_JUTAN_COUNT ? &g_scene_jutan[k] : NULL;
        break;
    default:
        return 0;
    }
    return 1;
}

#ifdef VITA_PERSISTENT_GEOMETRY
/* Mapped pages owned here; recycled only at the surface
 * pool's reset points, where the previous GXM work has completed. */
static persist_cache persist;
static surface_pool persist_pages;
#define PERSIST_BUDGET (2u * 1024u * 1024u)
#if defined(ROOM_PREP_PERSIST)
static int g_prep_persist_active;  /* Hall pass-0 prep recording may hit cache */
static int g_prep_persist_used;    /* current prep recorded a persistent pointer */
#endif

static void *persist_alloc(void *user, unsigned bytes) { return surface_alloc(user, bytes); }

void vita_room_gpu_idle(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        if (!persist.recycle_pending) return; /* pure reads/fresh builds: no wait */
        if (!frame_pipeline_scene_closed()) return; /* retry at next closed boundary */
        /* Recycle resets persist_pages offsets and may overwrite entries an
         * older in-flight frame still samples: full-drain at closed boundary. */
        frame_pipeline_fallback();
        if (persist_recycle(&persist)) surface_clear_offsets(&persist_pages);
        return;
    }
#endif
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
    if (persist_recycle(&persist)) surface_reset(&persist_pages);
}

/* Shutdown, after vita_room_shader_finish waited for the GPU (CX01 P4). */
void vita_room_geometry_finish(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain persistent pages while lifecycle is unsafe */
#endif
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
    persist_invalidate(&persist);
    persist.recycle_pending = 0;
    persist.bytes = 0;
#if defined(ROOM_PREP_PERSIST)
    persist.epoch++;
#endif
    surface_destroy(&persist_pages);
}

static int persist_lookup(const mesh_t *m, const mesh_t *source,
                          vita2d_texture_vertex **verts, uint16_t **indices)
{
    if (!persist.budget) persist_init(&persist, PERSIST_BUDGET);
    if (source->submesh_count > PERSIST_MAX_SUBMESH) return PERSIST_MISS_SHAPE;
    float su[PERSIST_MAX_SUBMESH], sv[PERSIST_MAX_SUBMESH];
    for (int j=0; j<source->submesh_count; ++j) {
        su[j] = sv[j] = 1.f;
        int slot = mesh_resolve_texture_slot(source, source->submeshes[j].material_index);
        if (slot < 0) continue;
        const sprite_t *image = g_mesh_tex_cache.entries[slot].sprite;
        if (!image || !image->tex || image->width == image->height) continue;
        mesh_uv_scale(&image->tex->gxm_tex,image->width,image->height,&su[j],&sv[j]);
    }
    persist_vertex *v = NULL;
    int status = persist_get(&persist, m, source, su, sv, persist_alloc, &persist_pages, &v, indices);
    if (status == PERSIST_HIT || status == PERSIST_BUILT) *verts = (vita2d_texture_vertex *)v;
    return status;
}
#else
void vita_room_gpu_idle(void) {}
#endif

static int draw_mesh(SceGxmContext *ctx, const mesh_t *m, float *wvp,
                     int pass, frame_geometry *geometry, const float *world, int selected)
{
    if (!m || m->vertex_count <= 0 || m->index_count <= 0) return 0;
    vita2d_texture_vertex *verts = geometry->vertices;
    uint16_t *indices = geometry->indices;
#ifdef VITA_PERSISTENT_GEOMETRY
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
#if defined(ROOM_PREP_PERSIST)
    if (!verts && geometry->persistent &&
        persist_prep_geometry_enabled(prep_overlap_gxm_recording(), g_prep_persist_active)) {
#else
    /* While recording a prep pass, never hand GXM a pointer into the live
     * persistent cache: that pool is recycled/updated after the deferred
     * finish and belongs to the live frame's lifetime.  Build the same frame
     * copy in the prep owner bank instead (same bytes, bank lifetime). */
    if (!verts && geometry->persistent && !prep_overlap_gxm_recording()) {
#endif
#else
    if (!verts && geometry->persistent) {
#endif
        int status = persist_lookup(m, geometry->source ? geometry->source : m, &verts, &indices);
        if (status == PERSIST_HIT) FPS_REASON(FPS_R_GEOM_HIT);
        else if (status == PERSIST_BUILT) FPS_REASON(FPS_R_GEOM_BUILD);
        else FPS_REASON(FPS_R_GEOM_MISS);
        if (verts) {
            geometry->vertices = verts;
            geometry->indices = indices;
#if defined(ROOM_PREP_PERSIST)
            if (prep_overlap_gxm_recording() && g_prep_persist_active)
                g_prep_persist_used = 1;
#endif
        }
    }
#endif
    if (!verts) {
        FPS_REASON(FPS_R_GEOM_COPY);
        FPS_ADD(copy_bytes,(uint64_t)m->vertex_count*sizeof(*verts)+(uint64_t)m->index_count*sizeof(*indices));
        verts = vita2d_pool_memalign(m->vertex_count * sizeof(*verts), 16);
        indices = vita2d_pool_memalign(m->index_count * sizeof(*indices), 16);
        if (!verts || !indices) return -1;
        memcpy(indices, m->indices, m->index_count * sizeof(*indices));
        for (int i = 0; i < m->vertex_count; ++i) {
            const mesh_vertex *v = &m->vertices[i];
            verts[i] = (vita2d_texture_vertex){v->x, v->y, v->z, v->u, v->v};
        }
        /* Mesh vertices are disjoint per submesh. Scale UVs once on the
         * frame copy, never mutate shared geometry after submission. */
        const mesh_t *source = geometry->source ? geometry->source : m;
        for (int j=0; j<source->submesh_count; ++j) {
            const mesh_submesh *part = &source->submeshes[j];
            int slot = mesh_resolve_texture_slot(source, part->material_index);
            if (slot < 0) continue;
            const sprite_t *image = g_mesh_tex_cache.entries[slot].sprite;
            if (!image || !image->tex || image->width == image->height) continue;
            float su, sv;
            mesh_uv_scale(&image->tex->gxm_tex,image->width,image->height,&su,&sv);
            if (su == 1.f && sv == 1.f) continue;
            for (int k=0; k<part->vertex_count; ++k) {
                verts[part->vertex_offset+k].u *= su;
                verts[part->vertex_offset+k].v *= sv;
            }
        }
        geometry->vertices = verts;
        geometry->indices = indices;
    }
    int draws = 0;
    SceGxmCullMode cull = SCE_GXM_CULL_NONE;
#if ROOM_STAGE_PLAN
    /* Selected-slot draws use the mesh plan's compact submesh list (exact
     * original submesh order) instead of rescanning every submesh for each
     * (instance, slot) pair.  A plan miss keeps the stock scan. */
    const stage_mesh_plan *plan = NULL;
    int plan_begin = 0, plan_end = 0;
    if (selected >= 0) {
        plan = stage_mesh_plan_get(&stage_mesh_plans, m, &g_mesh_tex_cache,
                                   g_mesh_generation);
        if (plan && !stage_mesh_plan_slot_range(plan, selected, &plan_begin, &plan_end))
            plan = NULL;
    }
    int sub_count = plan ? plan_end - plan_begin : m->submesh_count;
#else
    int sub_count = m->submesh_count;
#endif
    for (int k = 0; k < sub_count; ++k) {
#if ROOM_STAGE_PLAN
        int i = plan ? (int)plan->slot_order[plan_begin + k] : k;
        const mesh_submesh *sub = &m->submeshes[i];
        int slot = plan ? selected : mesh_resolve_texture_slot(m, sub->material_index);
#else
        const mesh_submesh *sub = &m->submeshes[k];
        int slot = mesh_resolve_texture_slot(m, sub->material_index);
#endif
        if (sub->index_count < 3 || sub->vertex_count <= 0) continue;
        if (selected >= 0 && slot != selected) continue;
        if (slot < 0) {
            int mi = sub->material_index;
            /* A material with no TextureFilename has no cache slot by design. */
            if (pass <= 0 && mi >= 0 && mi < m->material_count &&
                m->materials && m->materials[mi].texture[0]) stats.missing_textures++;
            continue;
        }
        sprite_t *sprite = g_mesh_tex_cache.entries[slot].sprite;
        const mesh_tex_flags *flags = &g_mesh_tex_cache.entries[slot].flags;
        scene1_walker_slot_action action = vita_material_action(flags, mapcol_maptype() >= 1, pass);
        if (action == SCENE1_WALKER_SLOT_SKIP) continue;
        /* The reference emitter culls counter-clockwise faces unless the
         * material name contains w_. Both viewers use the original indices. */
        int sampler_pass = (pass==OBJECT_STATIC || pass==RECORD_PREPASS || pass==RECORD_UNLIT || pass==RECORD_LIT) ? 0 : pass;
        SceGxmCullMode material_cull = pass == OBJECT_POSED ? SCE_GXM_CULL_CCW :
            mesh_cull(sampler_pass, flags->has_w_);
#ifdef VITA_STAGE_BATCH
        if (material_cull != cull) {
            stage_batch_mesh_cull(ctx, material_cull);
            cull = material_cull;
        }
#else
        if (material_cull != cull) {
            sceGxmSetCullMode(ctx, material_cull);
            cull = material_cull;
        }
#endif
        int hooked = stage_texture_override(action,&sprite);
        if (!sprite || !sprite->tex) {
            if (!hooked || sprite) {
                stats.missing_textures++;
                stats.failed_slot = slot + 1;
            }
            if (!hooked) continue;
#ifdef VITA_STAGE_BATCH
            if (stage_batch_before_direct(ctx)<0) {
                stats.draw_errors++;
                draws=-1;
                break;
            }
#endif
            if (draw_untextured(ctx,m,sub,world,wvp,indices,pass)<0) {
                stats.draw_errors++;
                draws=-1;
                break;
            }
            stats.material_draws[pass]++;
            draws++;
            continue;
        }
        SceGxmTexture material;
#if ROOM_STAGE_PLAN
        stats.sampler_errors += mesh_sampler_cached(&room_sampler_cache, &material,
                                                    &sprite->tex->gxm_tex, sampler_pass,
                                                    flags->has_n_, flags->u_index,
                                                    flags->v_index);
#else
        stats.sampler_errors += mesh_sampler(&material, &sprite->tex->gxm_tex, sampler_pass,
                                             flags->has_n_, flags->u_index, flags->v_index);
#endif
        if (pass != -1 && world && m->materials &&
            (unsigned)sub->material_index < (unsigned)m->material_count) {
#ifdef VITA_FAST_OPAQUE
            int moving=geometry->moving;
#else
            int moving=0;
#endif
            if (draw_surface(ctx,m,sub,world,wvp,verts+sub->vertex_offset,
                             indices+sub->index_offset,&material,pass,geometry->object_pass,geometry->table_factor,geometry->mover_flash,moving,slot
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
                             ,geometry->object_world_stable
#endif
                             ROOM_OPAQUE_SPRITE_ARG(sprite))<0) {
                stats.draw_errors++;
                draws=-1;
                break;
            }
            if (pass>=0) stats.material_draws[pass]++;
            draws++;
            continue;
        }
#ifdef VITA_STAGE_BATCH
        if (stage_batch_before_direct(ctx)<0) {
            stats.draw_errors++;
            draws = -1;
            break;
        }
#endif
        void *uniforms;
        if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms) < 0 ||
            sceGxmSetUniformDataF(uniforms, _vita2d_textureWvpParam, 0, 16, wvp) < 0 ||
            sceGxmSetFragmentTexture(ctx, 0, &material) < 0 ||
            near_draw(ctx, wvp, verts + sub->vertex_offset, sub->vertex_count,
                      indices + sub->index_offset, sub->index_count, 0, 0) < 0) {
            stats.draw_errors++;
            draws = -1;
            break;
        }
        if (pass >= 0) stats.material_draws[pass]++;
        draws++;
    }
#ifdef VITA_STAGE_BATCH
    if (cull != SCE_GXM_CULL_NONE)
        stage_batch_mesh_cull(ctx, SCE_GXM_CULL_NONE);
#else
    if (cull != SCE_GXM_CULL_NONE)
        sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
#endif
    return draws;
}

#include "scene1_player_ctrl.h"
#include "scene1_particles_tick.h"
#include "scene1_chr_sprite.h"
#include "chr_sprite_meta.h"
#include <stdio.h>

#include "actor_table.h"
#include "model_render.h"
#include "scene1_chr_walker.h"
#include "tables_enemy.h"
#include "chara_equip.h"
#define SHEETS 100
static sprite_t sheets[SHEETS];

const struct room_stats *vita_room_stats(void) { return &stats; }

static void load_sheet(IDirect3DDevice8 *dev, int id)
{
    if ((unsigned)id >= SHEETS || sheets[id].tex) return;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    char path[64];
    snprintf(path, sizeof path, "bmp/chr/chr%02d.bmp", id);
    if (sprite_load(dev, path, 0, 0, &sheets[id]))
        vita2d_texture_set_filters(sheets[id].tex, SCE_GXM_TEXTURE_FILTER_POINT,
                                   SCE_GXM_TEXTURE_FILTER_POINT);
}

void vita_room_load_actors(IDirect3DDevice8 *dev)
{
    for (int i = 0; i < 3; ++i) load_sheet(dev, i);
}

void vita_room_floor_sheets(IDirect3DDevice8 *dev, const int32_t *present)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    static const int adventurer[] = {3,27,28,30,40,31,41,42};
    int who = chara_equip_get_current_chara();
    int needed[SHEETS] = {1,1,1};
    needed[adventurer[(unsigned)who < 8 ? who : 7]] = 1;
    for (int i = 0; i < ENEMY_COUNT; ++i) {
        int id = g_enemy[i].unknown_24;
        if (present[i] && g_enemy[i].flags == 0 && (unsigned)id < SHEETS)
            needed[id] = 1;
    }
    for (int i = 3; i < SHEETS; ++i) {
        if (needed[i]) load_sheet(dev, i);
        else if (sheets[i].tex) sprite_destroy(&sheets[i]);
    }
}

void vita_room_drop_actors(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    vita_room_water(NULL);
    for (int i = 0; i < SHEETS; ++i) sprite_destroy(&sheets[i]);
}

static int submit_actor(SceGxmContext *ctx,const float *wvp,const sprite_t *sheet,
                        const chr_sprite_vertex *cells,int count,int op,int blend,const float *ambient
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
                        ,const chr_sprite_shape *shape
#endif
                        )
{
    if (blend<0 || blend>=SURFACE_PROGRAMS) return -1;
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
    /* Conservative whole-sprite reject for dungeon/Hall character
     * and boss billboards.  Return the normal success code so drawn/missing
     * accounting and caller flow match the stock all-offscreen result. */
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    if (shape) {
        const dungeon_cull_aabb box = {{shape->min[0], shape->min[1], 0.0f},
                                       {shape->max[0], shape->max[1], 0.0f}};
        if (mapcol_maptype() >= 1 &&
            dungeon_cull_classify(&box, wvp, count, &dungeon_group_work) !=
                DUNGEON_CULL_VISIBLE)
            return 1;
    } else
#endif
    if (mapcol_maptype() >= 1 &&
        dungeon_cull_classify_points(cells, count, sizeof(*cells), wvp,
                                     &dungeon_group_work) != DUNGEON_CULL_VISIBLE)
        return 1;
#endif
    surface_vertex *out=ROOM_SURFACE_BUFFER(count*sizeof(*out));
    if (!out) return -1;
    int inside=0;
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    if (shape) {
        if (vaf_actor_prep(shape->quads,shape->count,wvp,cells[0].diffuse,op,
                           ambient,out,&inside)<0) return -1;
    } else
#endif
#if NEON_KERNELS && defined(__ARM_NEON)
    if (surface_neon_actor_prep(cells,count,wvp,op,ambient,out,&inside)<0)
        return -1;
#else
    for (int i=0;i<count;i++) {
        const chr_sprite_vertex *v=cells+i;
        surface_vertex s={.uv={v->u,v->v,0,1}};
        for (int k=0;k<4;k++)
            s.p[k]=v->x*wvp[k]+v->y*wvp[4+k]+v->z*wvp[8+k]+wvp[12+k];
        if (actor_color(&s,v->diffuse,op,ambient)<0) return -1;
        inside+=surface_distance(&s)>=0;
        out[i]=s;
    }
#endif
    /* Point sampling and fragment rejection preserve the original atlas
     * geometry without subdividing opaque pixels into rectangles. */
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
    SceGxmTexture sample;
    room_actor_sample_entry *ase = &room_actor_samples[
        ((uintptr_t)sheet->tex >> 5) & (ROOM_ACTOR_SAMPLE_SLOTS - 1)];
    if (ase->valid &&
        memcmp(&ase->source, &sheet->tex->gxm_tex, sizeof sample) == 0) {
        sample = ase->sample;
    } else {
        sample = sheet->tex->gxm_tex;
        if (sceGxmTextureSetMinFilter(&sample,SCE_GXM_TEXTURE_FILTER_POINT)<0 ||
            sceGxmTextureSetMagFilter(&sample,SCE_GXM_TEXTURE_FILTER_POINT)<0)
            return -1;
        ase->source = sheet->tex->gxm_tex;
        ase->sample = sample;
        ase->valid = 1;
    }
    if (sceGxmSetFragmentTexture(ctx,0,&sample)<0) return -1;
#else
    SceGxmTexture sample=sheet->tex->gxm_tex;
    if (sceGxmTextureSetMinFilter(&sample,SCE_GXM_TEXTURE_FILTER_POINT)<0 ||
        sceGxmTextureSetMagFilter(&sample,SCE_GXM_TEXTURE_FILTER_POINT)<0 ||
        sceGxmSetFragmentTexture(ctx,0,&sample)<0) return -1;
#endif
    sceGxmSetVertexProgram(ctx,surface_vp);
#ifdef VITA_NODISCARD_BLEND
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
        fillcut_decision fd = room_fc_decide_actor(&sheet->tex->gxm_tex,
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
            /* equal vertices: the proof of one is the proof of all */
            sheet->opaque != 0, cells, shape ? 1 : count, op, ambient, blend);
#else
            sheet->opaque != 0, cells, count, op, ambient, blend);
#endif
#else
        fillcut_decision fd = room_fc_decide_surface(&sheet->tex->gxm_tex,
            sheet->opaque != 0, out, count, blend, 0);
#endif
        SceGxmFragmentProgram *fp = room_fc_program(&fd, blend);
        surface_count_fp(fp, blend);
        sceGxmSetFragmentProgram(ctx, fp);
        int fc_rc = surface_submit(ctx, out, vita2d_get_linear_indices(),
                                   count, inside, count);
        room_fc_record(&fd, blend, FILLCUT_CLASS_ACTOR, (unsigned)count,
                       0, 0, out[0].scale, out[0].bias, 0.0f, 0);
        sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
        sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
        return fc_rc < 0 ? -1 : 1;
#else
        SceGxmFragmentProgram *fp=room_select_fp(blend);
        surface_count_fp(fp,blend);
        sceGxmSetFragmentProgram(ctx,fp);
#endif
    }
#else
    sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
    int rc=surface_submit(ctx,out,vita2d_get_linear_indices(),count,inside,count);
    sceGxmSetVertexProgram(ctx,_vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx,_vita2d_textureFragmentProgram);
    return rc<0 ? -1 : 1;
}

static int draw_sprite(SceGxmContext *ctx, const float *vp, const int32_t *record,
                       int id, const float *world, unsigned color, int blend, int character_light)
{
    static chr_sprite_vertex cells[CHR_SPRITE_MAX_VERTS];
    if ((unsigned)id >= SHEETS || !sheets[id].tex || !record) return 0;
    const sprite_t *sheet = &sheets[id];
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    const chr_sprite_shape *shape = NULL;
    int n = chr_sprite_shape_get(&shape, &color, record, id, g_chr_formdata,
        g_chr_formdata_size, sheet->width, sheet->height);
    if (n >= 0) cells[0] = (chr_sprite_vertex){.diffuse = color};
    else n = chr_sprite_build_quads(
#else
    int n = chr_sprite_build_quads(
#endif
       cells, CHR_SPRITE_MAX_VERTS, record,
        id, color, g_chr_formdata, g_chr_formdata_size, sheet->width, sheet->height);
    if (n <= 0) return 0;
    if (n > CHR_SPRITE_MAX_QUADS) return -1;
    int op=((record[CHR_ACTOR_FLAG8]<1 || record[CHR_ACTOR_FLAG9]!=0) &&
            record[CHR_ACTOR_FLAG7]>0) ? D3DTOP_ADD : D3DTOP_ADDSIGNED;
    float wvp[16];
    mat4_mul(wvp,world,vp);
    const stage_record_t *stage=scene1_current_stage_record();
    const float *ambient=character_light && stage_lit && stage && stage->maplight
        ? stage_light.chr_ambient : NULL;
    return submit_actor(ctx,wvp,sheet,cells,n*6,op,blend,ambient
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
                        ,shape
#endif
                        );
}

static int draw_actor(SceGxmContext *ctx, const float *vp, const int32_t *record,
                      int id, float sx, float sy, const float *pos, unsigned color, int blend, int character_light)
{
    if (sx <= 0 || sy <= 0) return 0;
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    float world[16], tmp[16];
    vaf_scale_translate(tmp, sx, sy, sx, pos[0], pos[1], pos[2]);
#else
    float world[16], scale[16], tmp[16];
    mat4_translation(tmp, pos[0], pos[1], pos[2]);
    mat4_scaling(scale, sx, sy, sx);
    mat4_mul(tmp, scale, tmp);
#endif
    mat4_mul(world, g_scene1_camera_orient, tmp);
    return draw_sprite(ctx, vp, record, id, world, color, blend, character_light);
}

static int street_off;
static IDirect3DDevice8 *shop_device;

static void draw_browsers(SceGxmContext *ctx, const float *vp)
{
    /* OpenRecet scene1_customer_npc_sprite_render. These are separate
     * from both the party and the pedestrians beyond the windows. */
    int cap = scene1_customer_npc_cap();
    for (int i = 0; i < cap; ++i) {
        int32_t *slot = scene1_customer_npc_slot(i);
        if (!slot || slot[CS_NPC_OFF_ACTIVE] == -1) continue;
        int id = scene1_bg_npc_type_to_char(slot[CS_NPC_OFF_TYPE_IDX]);
        if (id < 0) continue;
        stats.customer_candidates++;
        float pos[3], scale;
        memcpy(pos, slot + CS_NPC_OFF_POS_X, sizeof pos);
        memcpy(&scale, slot + CS_NPC_OFF_SCALE17, sizeof scale);
        if (id == 0x42) pos[1] += 2.5f;
        scale *= .03f;
        load_sheet(shop_device, id);
        if (draw_actor(ctx, vp, slot, id, scale, scale, pos, 0xff7f7f7fu, SURFACE_OVER, 1) == 1)
            stats.customers_drawn++;
    }
}

void vita_room_street(IDirect3DDevice8 *dev, int disabled)
{
    shop_device = dev;
    street_off = disabled;
    scene1_bg_npc_set_toorioff(disabled);
    /* The first six are BG_NPC_TYPE_TABLE. The final two are the
     * stationary visitor variants selected by the story record. */
    static const int types[] = {0,1,6,7,9,8,14,16};
    for (unsigned i=0; i<sizeof types/sizeof types[0]; ++i)
        load_sheet(dev, scene1_bg_npc_type_to_char(types[i]));
}

static void draw_street_people(SceGxmContext *ctx, const float *vp)
{
    if (day_close_b4e0()) return;
    const uint8_t *rec = save_work_bank_at(save_work_active_slot());
    for (int i=0; i<SCENE1_BG_NPC_COUNT; ++i) {
        const scene1_bg_npc_t *m = &g_scene1_bg_npc[i];
        if (m->visible == -1) continue;
        if (m->dir ? street_off == 1 : !(rec && (rec[0x2bced] || rec[0x2bcfd]))) continue;
        int id = scene1_bg_npc_type_to_char(m->type);
        if (id < 0) continue;
        float pos[] = {m->x,m->y,m->z};
        /* Dungeon roster changes can release a sheet loaded at shop entry.
         * Retry here as scene1_bg_npc_sprite_render does on a cache miss. */
        load_sheet(shop_device, id);
        stats.street_candidates++;
        if (draw_actor(ctx, vp, m->arec, id, .03f, .03f, pos, 0xff7f7f7fu, SURFACE_OVER, 1) == 1)
            stats.street_drawn++;
    }
}

/* GOG 4706e3 -> 470d44. The day-8 sprites follow pedestrians but do
 * not inherit their street visibility gate. Both appear during handoff. */
static int draw_story_visitors(SceGxmContext *ctx, const float *vp)
{
    if (!story_visitor_active()) return 0;
    for (int i=0; i<2; ++i) {
        if (!g_story_visitor[0x24+i]) continue;
        const int id = 47+i;
        load_sheet(shop_device, id);
        int result = draw_actor(ctx, vp, g_story_visitor_chr[i], id, .028f, .028f,
                                g_story_visitor_pos[i], 0xff7f7f7fu, SURFACE_OVER, 1);
        if (result < 0) return -1;
    }
    return 0;
}

static int draw_party(SceGxmContext *ctx, const float *vp)
{
    int draws = 0;
    float scale;
    int count=scene1_party_layout(&scale);
    for (int i = 0; i < count; ++i) {
        int n = draw_actor(ctx, vp, player_ctrl_actor_record(i), player_ctrl_actor_char(i),
                           scale * player_ctrl_actor_scale_xz(i), scale * player_ctrl_actor_scale_y(i),
                           g_scene1_actor_pos[i], scene1_party_colour(i), SURFACE_OVER, 1);
        if (n < 0) return -1;
        draws += n;
    }
    return draws;
}

static void draw_translucent_people(SceGxmContext *ctx, const float *vp)
{
    people_sprite sprites[ACTOR_COUNT];
    int count = people_collect(g_actor, g_enemy, sprites);
    for (int i=0; i<count; ++i) {
        const people_sprite *s = &sprites[i];
        const actor_t *a = &g_actor[s->slot];
        float pos[] = {act_getf(a,ACT_POS), act_getf(a,ACT_POS+4), act_getf(a,ACT_POS+8)};
        stats.in_view++;
        int n = draw_actor(ctx, vp, (const int32_t *)(const void *)a->b, s->sheet,
                           s->scale, s->scale, pos, s->color, SURFACE_OVER, 0);
        if (n == 1) stats.drawn++;
        else stats.missing++;
        if (n < 0) stats.draw_errors++;
    }
}

/* Sprite enemy pass from scene1_shop_walker. Count model actors separately
 * so a missing model path cannot be mistaken for an empty room. */
static void draw_enemies(SceGxmContext *ctx, const float *vp)
{
    IDirect3DDevice8 blend = {.src_blend=D3DBLEND_SRCALPHA, .dst_blend=D3DBLEND_INVSRCALPHA};
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        if (!act_geti(a, ACT_INUSE)) continue;
        stats.active++;
        int type = act_geti(a, ACT_TYPE);
        if ((unsigned)type >= ENEMY_COUNT) { stats.missing++; continue; }
        const enemy_record_t *e = &g_enemy[type];
        if (e->flags == 1) continue;
        if (e->flags != 0) { stats.missing++; continue; }
        if (act_geti(a, 0xaf4) > 0 || act_geti(a, 0x3dc) != 255) continue;
        float depth = act_getf(a, 0x450);
        if (!(depth >= -75.f)) continue;
        int alpha = chr_walker_npc_alpha(depth, act_getf(a, 0xaf8));
        if (alpha <= 0) continue;
        stats.in_view++;
        int shadow = act_geti(a, 0xac8) != 0;
        int src = shadow ? D3DBLEND_ZERO : D3DBLEND_SRCALPHA;
        if (src != blend.src_blend)
            IDirect3DDevice8_SetRenderState(&blend, D3DRS_SRCBLEND, src);
        unsigned color = ((unsigned)alpha << 24) | (shadow ? 0 : 0x7f7f7fu);
        float pos[] = {act_getf(a, ACT_POS), act_getf(a, ACT_POS+4), act_getf(a, ACT_POS+8)};
        float scale = .05f * e->runtime_floats[0];
        int n = draw_actor(ctx, vp, (const int32_t *)(const void *)a->b, e->unknown_24,
                           scale * act_getf(a, 0xac0) * act_getf(a, 0xabc),
                           scale * act_getf(a, 0xac4) * act_getf(a, 0xabc), pos, color,
                           shadow ? SURFACE_ALPHA_MASK : SURFACE_OVER, 1);
        if (n == 1) stats.drawn++;
        else stats.missing++;
    }
    IDirect3DDevice8_SetRenderState(&blend, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
}

static int party_count;
int vita_room_party_count(void) { return party_count; }

/* The batch is rebuilt once per frame. Reuse geometry for repeated floor
 * tiles, and compute transforms once even if a tile spans many materials. */
typedef struct {
    const mesh_t *mesh;
    frame_geometry *geometry;
    float world[16], wvp[16];
    int mover;
} stage_instance;

typedef struct {
    SceGxmContext *ctx;
    int count, disable_light;
    stage_instance items[FLOOR_GRID_CELLS + MAPCOL_MOVERS];
    stage_slots used[FLOOR_GRID_CELLS + MAPCOL_MOVERS];
} stage_batch;

_Static_assert(SCENE1_WALKER_PHASE1_MAX + SCENE1_WALKER_PHASE2_MAX <= FLOOR_GRID_CELLS,
               "stage batch must hold every house instance");

static void stage_add_wvp(stage_batch *batch, const mesh_t *mesh, frame_geometry *geometry,
                          const float *world, const float *wvp)
{
    if (!mesh) return;
    int i = batch->count++;
    stage_instance *item = &batch->items[i];
    item->mesh = mesh;
    item->geometry = geometry;
    item->mover = 0;
    memcpy(item->world, world, sizeof item->world);
    memcpy(item->wvp, wvp, sizeof item->wvp);
    batch->used[i] = (stage_slots){0};
#if ROOM_STAGE_PLAN
    const stage_mesh_plan *plan = stage_mesh_plan_get(&stage_mesh_plans, mesh,
                                                      &g_mesh_tex_cache,
                                                      g_mesh_generation);
    if (plan) {
        batch->used[i] = plan->used;
        stats.missing_textures += plan->missing_textures;
        return;
    }
#endif
    for (int j = 0; j < mesh->submesh_count; ++j) {
        const mesh_submesh *sub = &mesh->submeshes[j];
        if (sub->index_count < 3 || sub->vertex_count <= 0) continue;
        int mi = sub->material_index;
        int slot = mesh_resolve_texture_slot(mesh, mi);
        if (slot < 0 && mi >= 0 && mi < mesh->material_count &&
            mesh->materials && mesh->materials[mi].texture[0]) stats.missing_textures++;
        stage_mark(&batch->used[i], slot);
    }
}

static void stage_add(stage_batch *batch, const mesh_t *mesh, frame_geometry *geometry,
                      const float *world, const float *vp)
{
    if (!mesh) return;
    float wvp[16];
    mat4_mul(wvp, world, vp);
    stage_add_wvp(batch, mesh, geometry, world, wvp);
}

#if defined(VITA_PERF_TEXT) && defined(VITA_FPS_PROFILE)
extern void perf_trace_draw(int i, int pass, int slot, int n, int verts, unsigned us);
#endif
static int stage_draw(void *user, int i, int pass, int slot)
{
    stage_batch *batch = user;
    stage_instance *item = &batch->items[i];
    /* Geometry can be shared with a floor tile or another mover. */
    item->geometry->mover_flash = item->mover && g_mapcol_movers.slot[50 + item->mover] > 0;
#ifdef VITA_FAST_OPAQUE
    item->geometry->moving = item->mover != 0;
#endif
#if defined(VITA_PERF_TEXT) && defined(VITA_FPS_PROFILE)
    const uint64_t trace_t0 = fps_profile_now();
#endif
    int n = draw_mesh(batch->ctx, item->mesh, item->wvp, pass, item->geometry, item->world, slot);
#if defined(VITA_PERF_TEXT) && defined(VITA_FPS_PROFILE)
    perf_trace_draw(i, pass, slot, n, item->mesh->vertex_count, (unsigned)(fps_profile_now() - trace_t0));
#endif
    item->geometry->mover_flash = 0;
#ifdef VITA_FAST_OPAQUE
    item->geometry->moving = 0;
#endif
    return n;
}

static int draw_stage_pass(stage_batch *batch, int dungeon, int pass, int *draws)
{
    if (pass >= 2 && begin_overlay(batch->ctx, pass) < 0) {
        stats.draw_errors++;
        return *draws = -1;
    }
    if (dungeon) mover_pass_begin(&g_mapcol_movers);
    /* Other passes bind their own lights, even on a dark stage. */
    int saved_light = stage_lit;
    if (batch->disable_light) stage_lit = 0;
#ifdef VITA_STAGE_BATCH
    stage_batch_begin(batch->ctx);
#endif
    int n = stage_walk(&g_mesh_tex_cache, batch->used, batch->count, dungeon,
                       pass, stage_draw, batch);
    stage_lit = saved_light;
#ifdef VITA_STAGE_BATCH
    {
        int sr = draw_batch_session_end(&stage_draw_batch, &stage_batch_backend);
        if (n >= 0 && sr < 0) {
            stats.draw_errors++;
            n = -1;
        }
    }
#endif
    if (n < 0) return *draws = -1;
    *draws += n;
    return 0;
}

static void gather_floor(stage_batch *batch, const float *vp, frame_geometry *cache)
{
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    const float wide_radius = vita_wide_world_stage_radius_scale(vita_wide_world_active());
#endif
    for (int row = 0; row < g_floor_h && row < FLOOR_GRID_STRIDE; ++row)
        for (int col = 0; col < g_floor_w && col < FLOOR_GRID_STRIDE; ++col) {
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
            if (!stage_visible_scaled(row, col, g_scene1_camera_eye[0], g_scene1_camera_eye[2],
                                      g_scene1_camera_stage_class, g_floor_c148,
                                      wide_radius)) continue;
#else
            if (!stage_visible(row, col, g_scene1_camera_eye[0], g_scene1_camera_eye[2],
                               g_scene1_camera_stage_class, g_floor_c148)) continue;
#endif
            const floor_room_t *cell = &g_floor_rooms[row * FLOOR_GRID_STRIDE + col];
            int slot = cell->type == -1 ? 11 : cell->type;
            if ((unsigned)slot >= SCENE_MAP_MESH_SLOTS) continue;
#if ROOM_STAGE_PLAN
            const float *world = stage_floor_transform_world(&floor_transforms,
                                                             row, col, cell->type,
                                                             cell->pat);
            if (!world) continue;
            cache[slot].persistent = 1;
            float wvp[16];
            mat4_mul(wvp, world, vp);
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
            const mesh_t *cell_mesh = scene_map_meshes_get(slot);
            if (!cell_mesh) continue;
            if (dungeon_group_cull_wvp(cell_mesh, wvp)) continue;
            stage_add_wvp(batch, cell_mesh, &cache[slot], world, wvp);
#else
            stage_add_wvp(batch, scene_map_meshes_get(slot), &cache[slot], world, wvp);
#endif
#else
            float world[16], tmp[16];
            cache[slot].persistent = 1;
            mat4_translation(world, -40.f * col, 0.f, -40.f * row);
            if (cell->type != -1) {
                mat4_rotation_y(tmp, -cell->pat * 1.57079637f);
                mat4_mul(world, tmp, world);
            }
            mat4_scaling(tmp, -.2f, .2f, .2f);
            mat4_mul(world, tmp, world);
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
            const mesh_t *cell_mesh = scene_map_meshes_get(slot);
            if (!cell_mesh) continue;
            float wvp[16];
            mat4_mul(wvp, world, vp);
            if (dungeon_group_cull_wvp(cell_mesh, wvp)) continue;
            stage_add_wvp(batch, cell_mesh, &cache[slot], world, wvp);
#else
            stage_add(batch, scene_map_meshes_get(slot), &cache[slot], world, vp);
#endif
#endif
        }
    /* 0x457c0a draws active movers after the cells of each texture.
     * Their world coordinates are independent of floor distance culling. */
    for (int i = 1; i <= mover_count(&g_mapcol_movers); ++i) {
        if (!g_mapcol_movers.on[i]) continue;
        int slot = g_mapcol_movers.slot[i];
        if ((unsigned)slot >= SCENE_MAP_MESH_SLOTS) continue;
        const mesh_t *mesh = scene_map_meshes_get(slot);
        if (!mesh) continue;
        float world[16];
        mover_world(&g_mapcol_movers, i, world);
#if ROOM_STAGE_PLAN
        float wvp[16];
        mat4_mul(wvp, world, vp);
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
        if (dungeon_group_cull_wvp(mesh, wvp)) continue;
#endif
        stage_add_wvp(batch, mesh, &cache[slot], world, wvp);
#elif defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
        float wvp[16];
        mat4_mul(wvp, world, vp);
        if (dungeon_group_cull_wvp(mesh, wvp)) continue;
        stage_add_wvp(batch, mesh, &cache[slot], world, wvp);
#else
        stage_add(batch, mesh, &cache[slot], world, vp);
#endif
        batch->items[batch->count-1].mover = i;
    }
}

typedef struct {
    SceGxmContext *ctx;
    const float *vp;
    int pass;
    const mesh_t *mesh[23];
    frame_geometry geometry[23];
} object_batch;

static object_queue static_objects;

static void object_result(int type, int count)
{
    if (count > 0) stats.object_drawn++;
    else {
        stats.object_missing++;
        stats.object_missing_types |= 1u << type;
    }
}

/* Logical D3D state survives the GXM reset at the end of each mesh. */
static model_material_state opaque_model_state;

static int submit_object(void *user, int i, int pass, int slot)
{
    object_batch *batch = user;
    object_instance *item = &static_objects.items[i];
    opaque_model_state = object_inherit_state(opaque_model_state,
        &g_mesh_tex_cache, slot, batch->pass, item->culled,
        &stats.object_cull_state_updates, &stats.object_cull_state_changes);
    if (item->culled)
        return 0;
    float wvp[16];
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    if (!stage_fast_wvp_get(&g_sf_wvp, item->world, batch->vp, wvp)) {
        mat4_mul(wvp, item->world, batch->vp);
        stage_fast_wvp_put(&g_sf_wvp, item->world, batch->vp, wvp);
    }
#else
    mat4_mul(wvp, item->world, batch->vp);
#endif
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    frame_geometry *geometry = &batch->geometry[item->type];
    geometry->object_world_stable =
        (batch->pass == 0 || batch->pass == 1) &&
        object_gpu_world_stable(&object_world_cache, item->world, render_tick);
#endif
    int n = draw_mesh(batch->ctx, item->mesh, wvp, pass,
                      &batch->geometry[item->type], item->world, slot);
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    geometry->object_world_stable = 0;
#endif
    if (n < 0) return -1;
    item->draws += n;
    return n;
}

static void draw_object(void *user, int type, const mesh_t *mesh,
                        const xfile_hier *pose, const float *world)
{
    object_batch *batch = user;
    stats.object_visible++;
    stats.object_types |= 1u << type;
    frame_geometry *cache = &batch->geometry[type];
    if (batch->mesh[type] != mesh) {
        *cache = (frame_geometry){0};
        batch->mesh[type] = mesh;
#if ROOM_STAGE_PLAN
        /* Static dungeon objects share immutable mesh geometry across frames;
         * posed objects keep the per-frame copy (their world is NULL).  The
         * shared persistent budget is entered after floor pass 0 so this
         * cannot displace floor geometry entries. */
        cache->persistent = world != NULL;
#endif
    }
    cache->object_pass=batch->pass;
    if (world) {
        int culled = 0;
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
        if (mesh && dungeon_group_cull_world(mesh, world, batch->vp)) culled = 1;
#endif
        /* Queue even a proved-invisible object: its pass-1 submit step still
         * inherits material state in stock stage_walk order. */
        if (object_queue_add_ex(&static_objects, type, mesh, world, culled) < 0) {
            stats.draw_errors++;
            object_result(type, 0);
        }
        return;
    }
    int count = 0;
    if (mesh && pose && pose->root) {
        cache->source = mesh;
        mesh_t part = *mesh;
        part.submesh_count = 1;
        for (int i = 0; i < mesh->submesh_count; ++i) {
            part.submeshes = &mesh->submeshes[i];
            const xfile_sframe *f = xfile_find_frame(pose->root, part.submeshes->frame);
            if (!f) f = pose->root;
            float wvp[16];
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
            if (!stage_fast_wvp_get(&g_sf_wvp, f->combined, batch->vp, wvp)) {
                mat4_mul(wvp, f->combined, batch->vp);
                stage_fast_wvp_put(&g_sf_wvp, f->combined, batch->vp, wvp);
            }
#else
            mat4_mul(wvp, f->combined, batch->vp);
#endif
            int n = draw_mesh(batch->ctx, &part, wvp, OBJECT_POSED, cache, f->combined, -1);
            if (n < 0) { count = -1; break; }
            count += n;
        }
    }
    object_result(type, count);
}

static void draw_objects(object_batch *batch, int pass)
{
    vita2d_set_blend_mode_add(pass == 3);
    sceGxmSetFragmentProgram(batch->ctx, _vita2d_textureFragmentProgram);
    batch->pass=pass;
    static_objects.count = 0;
    scene1_walker_dobj_render(draw_object, batch, pass);
    if (object_queue_walk(&static_objects, &g_mesh_tex_cache, submit_object, batch) < 0)
        stats.draw_errors++;
    for (int i = 0; i < static_objects.count; ++i) {
        const object_instance *item = &static_objects.items[i];
        if (item->culled) {
            stats.object_culled++;
            continue;
        }
        object_result(item->type, item->draws);
    }
}

#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
static blend_batch blend_batch_state;
static int blend_batch_emitting;

static int blend_batch_room_set_texture(void *user, const uint8_t tex[16])
{
    SceGxmTexture t;
    memcpy(&t, tex, sizeof t);
    return sceGxmSetFragmentTexture((SceGxmContext *)user, 0, &t) < 0 ? -1 : 0;
}
static void blend_batch_room_set_vp(void *user, const void *p)
{
    sceGxmSetVertexProgram((SceGxmContext *)user,
                           (const SceGxmVertexProgram *)p);
}
static void blend_batch_room_set_fp(void *user, const void *p)
{
    sceGxmSetFragmentProgram((SceGxmContext *)user,
                             (const SceGxmFragmentProgram *)p);
}
static int blend_batch_room_submit(void *user, const void *vertices,
                                   const void *indices, unsigned count)
{
    return near_submit((SceGxmContext *)user, vertices,
                       (const uint16_t *)indices, count, 0) < 0 ? -1 : 0;
}
static void blend_batch_room_restore(void *user)
{
    SceGxmContext *ctx = (SceGxmContext *)user;
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
static int blend_batch_room_set_tint(void *user, const float color[4])
{
    return fillcut_set_tint_uniform((SceGxmContext *)user, color);
}
#endif
static void *blend_batch_room_alloc(void *user, unsigned bytes)
{
    (void)user;
    /* Blend chunks reserve speculative slack and trim it back to the
     * referenced prefix at flush/abandon.  Like the stage-batch
     * allocator, they must never come from libvita2d's shared transient pool
     * where surface_trim_tail() cannot reclaim the unused tail (pinning up to
     * 688,128 bytes/frame).  Recording uses the alternating prep owner bank;
     * live chunks use only the trim-capable mapped surface pool.  On mapped
     * exhaustion return NULL so room.c takes the stock per-call direct path
     * requesting only the exact bytes each draw uses. */
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_overlap_gxm_recording())
        return prep_overlap_surface_buffer(bytes);
#endif
    return surface_alloc(&surfaces, bytes);
}
static unsigned blend_batch_room_trim(void *user, void *block,
                                      unsigned old_bytes, unsigned keep_bytes)
{
    (void)user;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_overlap_gxm_recording())
        return prep_overlap_trim_tail(block, old_bytes, keep_bytes);
#endif
    return surface_trim_tail(&surfaces, block, old_bytes, keep_bytes);
}
static blend_batch_backend blend_batch_room_backend = {
    .set_vp = blend_batch_room_set_vp,
    .set_fp = blend_batch_room_set_fp,
    .set_texture = blend_batch_room_set_texture,
    .submit = blend_batch_room_submit,
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    .set_tint = blend_batch_room_set_tint,
#endif
    .restore = blend_batch_room_restore,
    .alloc = blend_batch_room_alloc,
    .trim = blend_batch_room_trim,
    .user = NULL
};

static int blend_batch_room_flush_internal(void)
{
    if (blend_batch_emitting || !blend_batch_state.active) return 0;
    blend_batch_room_backend.user = vita2d_get_context();
    unsigned pending = blend_batch_pending_draws(&blend_batch_state);
    blend_batch_emitting = 1;
    int rc = blend_batch_flush_pending(&blend_batch_state,
                                       &blend_batch_room_backend);
    blend_batch_emitting = 0;
    if (rc < 0 && pending) {
        /* The merged submission failed: mirror stock effect_errors/draws
         * for every logical DrawPrimitiveUP call it carried. */
        stats.effect_errors += (int)pending;
        if (stats.effect_draws >= (int)pending)
            stats.effect_draws -= (int)pending;
        else
            stats.effect_draws = 0;
    }
    return rc;
}

void vita_blend_batch_flush(void)
{
    (void)blend_batch_room_flush_internal();
}

static void blend_batch_room_emit_direct(SceGxmContext *ctx,
                                         const surface_vertex *vertices,
                                         const uint16_t *idx,
                                         unsigned vertex_count,
                                         unsigned index_count,
                                         int inside, int blend,
                                         const void *fp,
                                         const SceGxmTexture *texture)
{
    (void)blend;
    sceGxmSetVertexProgram(ctx, surface_vp);
    sceGxmSetFragmentProgram(ctx, (const SceGxmFragmentProgram *)fp);
    if (sceGxmSetFragmentTexture(ctx, 0, texture) < 0 ||
        surface_submit(ctx, vertices, idx, (int)index_count, inside,
                       (int)vertex_count) < 0)
        stats.effect_errors++;
    else
        stats.effect_draws++;
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
static void blend_batch_room_emit_direct_fc(SceGxmContext *ctx,
                                            const surface_vertex *vertices,
                                            const uint16_t *idx,
                                            unsigned vertex_count,
                                            unsigned index_count,
                                            int inside, int blend,
                                            const fillcut_decision *fd,
                                            const float tint[4],
                                            const void *fp,
                                            const SceGxmTexture *texture)
{
    sceGxmSetVertexProgram(ctx, surface_vp);
    const SceGxmFragmentProgram *fallback =
        (const SceGxmFragmentProgram *)room_fc_program(fd, blend);
    if (fd->path == FILLCUT_PATH_TINT && fillcut_tint_fp[blend]) {
        sceGxmSetFragmentProgram(ctx, fillcut_tint_fp[blend]);
        if (fillcut_set_tint_uniform(ctx, tint) < 0)
            sceGxmSetFragmentProgram(ctx, fallback);
    } else if (fd->path == FILLCUT_PATH_TEXTURE &&
               fillcut_texture_fp[blend]) {
        sceGxmSetFragmentProgram(ctx, fillcut_texture_fp[blend]);
    } else {
        sceGxmSetFragmentProgram(ctx, (const SceGxmFragmentProgram *)fp);
    }
    if (sceGxmSetFragmentTexture(ctx, 0, texture) < 0 ||
        surface_submit(ctx, vertices, idx, (int)index_count, inside,
                       (int)vertex_count) < 0)
        stats.effect_errors++;
    else
        stats.effect_draws++;
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}
#endif
#endif
/* Effect geometry inherits the world matrix, texture and blend state
 * across DrawPrimitiveUP calls. Keep these separate from HUD bindings. */
static struct effect_state {
    float world[16], view[16], projection[16], vp[16];
    vita2d_texture *texture;
} fx;

const sprite_t *scene1_preload_chr_sheet(int id)
{
    return (unsigned)id < SHEETS ? &sheets[id] : NULL;
}

void scene1_preload_load_chr_sheet(int id)
{
    load_sheet(shop_device, id);
}

void scene1_chr_sprite_render(IDirect3DDevice8 *dev, const int32_t *actor, int id,
    const float world[16], uint32_t color, int width, int height)
{
    const sprite_t *sheet = scene1_preload_chr_sheet(id);
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (!dev || !world || !sheet || !sheet->tex || sheet->width != (uint32_t)width ||
        sheet->height != (uint32_t)height || draw_sprite(vita2d_get_context(), fx.vp,
                                              actor, id, world, color,
                                              effect_blend(dev->src_blend,dev->dst_blend), 0) < 0)
#else
    if (!dev || !world || !sheet || !sheet->tex || sheet->width != width ||
        sheet->height != height || draw_sprite(vita2d_get_context(), fx.vp,
                                              actor, id, world, color,
                                              effect_blend(dev->src_blend,dev->dst_blend), 0) < 0)
#endif
        stats.draw_errors++;
}

#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
static void vita_model_draw_slow(struct IDirect3DDevice8 *dev, actor_t *actor, int pass)
#else
void vita_model_draw(struct IDirect3DDevice8 *dev, actor_t *actor, int pass)
#endif
{
    SceGxmContext *ctx = vita2d_get_context();
    unsigned alpha = (unsigned)act_geti(actor, 0x3dc) & 255;
    if (!alpha) return;
    stats.models++;
    stats.in_view++;
    mesh_t posed;
    int status = model_render_pose_mesh(actor, &posed);
    int count = 0;
    int blend=pass ? effect_blend(dev->src_blend,dev->dst_blend) : SURFACE_OVER;
    int op=act_geti(actor,0x1c) ? D3DTOP_ADDSIGNED : D3DTOP_MODULATE;
    if (status==1 && blend>=0) {
        /* Inherit depth writes. The character walker starts read-only
         * and restores writes when the player sweep runs. */
        SceGxmCullMode cull = pass ? SCE_GXM_CULL_CCW :
                              mesh_cull(0, opaque_model_state.two_sided);
        sceGxmSetCullMode(ctx, cull);
        sceGxmSetVertexProgram(ctx,surface_vp);
#ifdef VITA_NODISCARD_BLEND
        {
            SceGxmFragmentProgram *fp=room_select_fp(blend);
            surface_count_fp(fp,blend);
            sceGxmSetFragmentProgram(ctx,fp);
        }
#else
        sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
#ifdef VITA_OPAQUE_HSR
        SceGxmFragmentProgram *blended=ROOM_BLEND_PROGRAM(blend), *opaque_bound=blended;
#endif
        for (int j=0;j<posed.submesh_count;j++) {
            const mesh_submesh *part=posed.submeshes+j;
            int n=part->vertex_count/3*3;
            if (n<3) continue;
            int slot=mesh_resolve_texture_slot(&posed,part->material_index);
            const sprite_t *image=slot<0 ? NULL : g_mesh_tex_cache.entries[slot].sprite;
            if (!image || !image->tex) {
                stats.missing_textures++;
                count=-1;
                break;
            }
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
            /* Posed (skinned) model/boss geometry is generated in
             * world space every frame.  Prove the fresh submesh AABB wholly
             * offscreen or behind the near plane before allocating or
             * submitting; uncertain/invalid shapes keep the stock path.
             * count++ preserves stock drawn/model_status accounting. */
            if (mapcol_maptype() >= 1) {
                dungeon_cull_aabb model_box;
                if (dungeon_cull_points_aabb(&model_box,
                        posed.vertices + part->vertex_offset, n,
                        sizeof(mesh_vertex)) &&
                    dungeon_cull_classify(&model_box, fx.vp, n,
                                          &dungeon_group_work) != DUNGEON_CULL_VISIBLE) {
                    count++;
                    continue;
                }
            }
#endif
            SceGxmTexture sample;
            /* The late walker explicitly disables mipmaps. Both model
             * passes use linear filters and the caller's restored wrap. */
#if ROOM_STAGE_PLAN
            if (mesh_sampler_cached(&room_sampler_cache, &sample,
                                    &image->tex->gxm_tex, 0,
                                    pass || opaque_model_state.no_mips, 0, 0) ||
                sceGxmSetFragmentTexture(ctx,0,&sample)<0) {
#else
            if (mesh_sampler(&sample,&image->tex->gxm_tex,0,
                             pass || opaque_model_state.no_mips,0,0) ||
                sceGxmSetFragmentTexture(ctx,0,&sample)<0) {
#endif
                stats.sampler_errors++;
                count=-1;
                break;
            }
            float su,sv;
            mesh_uv_scale(&sample,image->width,image->height,&su,&sv);
            surface_vertex *out=ROOM_SURFACE_BUFFER(n*sizeof(*out));
            if (!out) { count=-1; break; }
            int inside=0;
#if NEON_KERNELS && defined(__ARM_NEON)
            int neon_rc = surface_neon_model_prep(posed.vertices+part->vertex_offset,
                                                  n,fx.vp,su,sv,op,alpha,out,&inside);
            if (neon_rc < 0) {
                inside = 0;
                for (int i=0;i<n;i++) {
                    const mesh_vertex *v=posed.vertices+part->vertex_offset+i;
                    out[i]=model_vertex(v,fx.vp,su,sv,op,alpha);
                    inside+=surface_distance(out+i)>=0;
                }
            }
#else
            for (int i=0;i<n;i++) {
                const mesh_vertex *v=posed.vertices+part->vertex_offset+i;
                out[i]=model_vertex(v,fx.vp,su,sv,op,alpha);
                inside+=surface_distance(out+i)>=0;
            }
#endif
#ifdef VITA_OPAQUE_HSR
            int opaque=surface_opaque_select(&opaque_vertex_cache,surface_opaque_fp,&sample,
                image->opaque != 0,blend,0,0,posed.vertices+part->vertex_offset,n,
                g_mesh_generation,-1,alpha/255.f)==SURFACE_OPAQUE_OK;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
            fillcut_decision fd = room_fc_decide_model(&sample,
                image->opaque != 0, posed.vertices + part->vertex_offset,
                n, op, alpha, blend);
#else
            fillcut_decision fd = room_fc_decide_surface(&sample,
                image->opaque != 0, out, n, blend, 0);
#endif
            SceGxmFragmentProgram *program = opaque ? surface_opaque_fp
                                             : room_fc_program(&fd, blend);
            if (!opaque) surface_count_fp(program, blend);
#else
            SceGxmFragmentProgram *program=opaque ? surface_opaque_fp : blended;
#endif
            if (program != opaque_bound) {
                sceGxmSetFragmentProgram(ctx,program);
                opaque_bound=program;
            }
            if (inside) opaque_count(opaque,(unsigned)n);
#endif
            if (surface_submit(ctx,out,vita2d_get_linear_indices(),n,inside,n)<0) {
                count=-1;
                break;
            }
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            {
                fillcut_decision rfd = fd;
                if (opaque) rfd.path = FILLCUT_PATH_STOCK;
                room_fc_record(&rfd, blend, FILLCUT_CLASS_MODEL,
                               (unsigned)n, 0, 0, out[0].scale, out[0].bias,
                               alpha / 255.0f, 0);
            }
#endif
            count++;
        }
        sceGxmSetCullMode(ctx,SCE_GXM_CULL_NONE);
        sceGxmSetVertexProgram(ctx,_vita2d_textureVertexProgram);
    }
    if (count<0 || blend<0) stats.draw_errors++;
    stats.model_status = status == 1 ? count : status;
    if (count > 0) stats.drawn++;
    else stats.missing++;
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}

#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
/* VITA_MODEL_FAST batch: all selected model actors of one picture pass are
 * posed/snapshotted on the main thread, their skinning + clip/colour vertex
 * work runs on the existing vert_jobs workers, and the exact stock GXM draw
 * order/state is submitted after one vert_jobs_join().  Every vertex byte is
 * produced by vert_model_job_run() using the stock model_skin_point() and
 * model_vertex() arithmetic in the original order. */
#define MF_MAX_ACTORS 128
#define MF_MAX_DRAWS 256
#define MF_PAL_FLOATS (64u * 1024u)   /* 256 KiB palette snapshot arena */

typedef struct {
    surface_vertex *out;
    const mesh_vertex *rest_verts;
    const sprite_t *image;
    int n, pass, blend, op;
    unsigned alpha;
    float su, sv;
    float vp[16];
    int inside;
    int box_valid;
    float box_min[3], box_max[3];
} mf_draw;

typedef struct {
    actor_t *actor;
    int fallback;
    int pass;
    int first_draw, draw_count;
    int tail_missing;
    int tail_failed;
} mf_actor;

static struct {
    int actors_n, draws_n;
    int jobs_submitted;
    unsigned pal_used;
    mf_actor actors[MF_MAX_ACTORS];
    mf_draw draws[MF_MAX_DRAWS];
    float pal_arena[MF_PAL_FLOATS];
} g_mf;

static void mf_reset_batch(void)
{
    g_mf.actors_n = 0;
    g_mf.draws_n = 0;
    g_mf.jobs_submitted = 0;
    g_mf.pal_used = 0;
}

void vita_model_draw_pass_begin(struct IDirect3DDevice8 *dev, int pass)
{
    (void)dev;
    (void)pass;
    mf_reset_batch();
}

static int mf_actor_feasible(const model_fast_actor *fa)
{
    if (!fa || !fa->mesh) return 0;
    const mesh_t *m = fa->mesh;
    if (m->submesh_count > 0 && !m->submeshes) return 0;
    for (int j = 0; j < m->submesh_count; j++) {
        const mesh_submesh *part = &m->submeshes[j];
        int n = part->vertex_count / 3 * 3;
        if (n < 3) continue;
        if (part->xmesh < 0 || part->xmesh >= fa->xf_mesh_count) return 0;
        if (part->vertex_offset < 0 ||
            part->vertex_offset > m->vertex_count - part->vertex_count)
            return 0;
        /* The stock model_draw writes submesh skinning into one shared
         * vertex buffer in order; overlapping drawn ranges can make an
         * earlier submesh read a later skin result.  Keep that rare shape
         * on the exact stock path. */
        for (int k = 0; k < j; k++) {
            const mesh_submesh *q = &m->submeshes[k];
            if (q->vertex_count < 3) continue;
            int64_t a0 = q->vertex_offset;
            int64_t a1 = a0 + q->vertex_count;
            int64_t b0 = part->vertex_offset;
            int64_t b1 = b0 + part->vertex_count;
            if (a0 < b1 && b0 < a1) return 0;
        }
    }
    return 1;
}

void vita_model_draw_pass_add(struct IDirect3DDevice8 *dev, actor_t *actor, int pass)
{
    if (!dev || !actor) return;
    unsigned alpha = (unsigned)act_geti(actor, 0x3dc) & 255;
    if (!alpha) return;                    /* stock returns before stats/GXM */
    if (g_mf.actors_n >= MF_MAX_ACTORS) return; /* impossible: <= ACTOR_COUNT */
    mf_actor *ar = &g_mf.actors[g_mf.actors_n++];
    memset(ar, 0, sizeof *ar);
    ar->actor = actor;
    ar->pass = pass;
    ar->first_draw = g_mf.draws_n;

    int blend = pass ? effect_blend(dev->src_blend, dev->dst_blend) : SURFACE_OVER;
    int op = act_geti(actor, 0x1c) ? D3DTOP_ADDSIGNED : D3DTOP_MODULATE;
    model_fast_actor fa;
    memset(&fa, 0, sizeof fa);
    int status = model_render_fast_begin(actor, &fa);
    if (status != 1 || blend < 0 || !mf_actor_feasible(&fa)) {
        ar->fallback = 1;                  /* replay exact stock path at submit */
        return;
    }
    const mesh_t *mesh = fa.mesh;
    int pal_xi = -1;
    int pal_nsk = 0, pal_nv = 0;
    const void *pal_infl = NULL;
    const float *pal_ptr = NULL;
    const float *fb_ptr = NULL;
    float pal_tmp[64][16];
    float fb_tmp[16];
    int fb_valid = 0;
    for (int j = 0; j < mesh->submesh_count; j++) {
        const mesh_submesh *part = &mesh->submeshes[j];
        int n = part->vertex_count / 3 * 3;
        if (n < 3) continue;
        int slot = mesh_resolve_texture_slot(mesh, part->material_index);
        const sprite_t *image = slot < 0 ? NULL : g_mesh_tex_cache.entries[slot].sprite;
        if (!image || !image->tex) {
            ar->tail_missing = 1;          /* stock: stats.missing_textures++, count=-1 */
            break;
        }
        int xi = part->xmesh;
        if (xi != pal_xi) {
            if (model_render_fast_palette(&fa, xi, &pal_nsk, &pal_infl,
                                          &pal_nv, pal_tmp, fb_tmp,
                                          &fb_valid) < 0) {
                ar->fallback = 1;
                ar->draw_count = 0;
                return;
            }
            unsigned need = (unsigned)pal_nsk * 16u + 16u;
            if (g_mf.pal_used + need > MF_PAL_FLOATS) {
                ar->fallback = 1;
                ar->draw_count = 0;
                return;
            }
            float *dst = &g_mf.pal_arena[g_mf.pal_used];
            for (int k = 0; k < pal_nsk * 16; k++)
                dst[k] = (&pal_tmp[0][0])[k];
            for (int k = 0; k < 16; k++)
                dst[pal_nsk * 16 + k] = fb_tmp[k];
            pal_ptr = dst;
            fb_ptr = fb_valid ? dst + pal_nsk * 16 : NULL;
            g_mf.pal_used += need;
            pal_xi = xi;
        }
        if (g_mf.draws_n >= MF_MAX_DRAWS) {
            ar->fallback = 1;
            ar->draw_count = 0;
            return;
        }
        surface_vertex *out = ROOM_SURFACE_BUFFER((unsigned)n * sizeof(*out));
        if (!out) { ar->tail_failed = 1; break; }
        mf_draw *d = &g_mf.draws[g_mf.draws_n];
        memset(d, 0, sizeof *d);
        d->out = out;
        d->rest_verts = mesh->vertices + part->vertex_offset;
        d->image = image;
        d->n = n;
        d->pass = pass;
        d->blend = blend;
        d->op = op;
        d->alpha = alpha;
        mesh_uv_scale(&image->tex->gxm_tex, image->width, image->height,
                      &d->su, &d->sv);
        memcpy(d->vp, fx.vp, sizeof d->vp);
        vert_model_job job;
        memset(&job, 0, sizeof job);
        job.vertices = mesh->vertices;
        job.src_vertex = mesh->src_vertex;
        job.influences = pal_infl;
        job.influence_count = pal_nv;
        job.vertex_offset = part->vertex_offset;
        job.count = n;
        job.skin_count = pal_nsk;
        job.palette = pal_ptr;
        job.fallback = fb_ptr;
        job.vp = d->vp;
        job.su = d->su;
        job.sv = d->sv;
        job.op = op;
        job.alpha = alpha;
        job.out = out;
        job.inside_out = &d->inside;
        job.box_valid_out = &d->box_valid;
        job.box_min_out = d->box_min;
        job.box_max_out = d->box_max;
        if (!vert_jobs_submit_model(&job)) {
            ar->fallback = 1;
            ar->draw_count = 0;
            return;
        }
        g_mf.jobs_submitted = 1;
        g_mf.draws_n++;
        ar->draw_count++;
    }
}

static void mf_submit_actor(struct IDirect3DDevice8 *dev, const mf_actor *ar)
{
    if (ar->fallback) {
        vita_model_draw_slow(dev, ar->actor, ar->pass);
        return;
    }
    SceGxmContext *ctx = vita2d_get_context();
    actor_t *actor = ar->actor;
    unsigned alpha = (unsigned)act_geti(actor, 0x3dc) & 255;
    if (!alpha) return;
    stats.models++;
    stats.in_view++;
    int status = 1;
    int count = 0;
    int blend = ar->pass ? effect_blend(dev->src_blend, dev->dst_blend) : SURFACE_OVER;
    int op = act_geti(actor, 0x1c) ? D3DTOP_ADDSIGNED : D3DTOP_MODULATE;
    (void)op;
    int broke = 0;
    if (status == 1 && blend >= 0) {
        SceGxmCullMode cull = ar->pass ? SCE_GXM_CULL_CCW :
                              mesh_cull(0, opaque_model_state.two_sided);
        sceGxmSetCullMode(ctx, cull);
        sceGxmSetVertexProgram(ctx, surface_vp);
#ifdef VITA_NODISCARD_BLEND
        {
            SceGxmFragmentProgram *fp = room_select_fp(blend);
            surface_count_fp(fp, blend);
            sceGxmSetFragmentProgram(ctx, fp);
        }
#else
        sceGxmSetFragmentProgram(ctx, surface_fp[blend]);
#endif
#ifdef VITA_OPAQUE_HSR
        SceGxmFragmentProgram *blended = ROOM_BLEND_PROGRAM(blend);
        SceGxmFragmentProgram *opaque_bound = blended;
#endif
        for (int k = 0; k < ar->draw_count; k++) {
            mf_draw *d = &g_mf.draws[ar->first_draw + k];
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
            if (mapcol_maptype() >= 1 && d->box_valid) {
                dungeon_cull_aabb model_box;
                model_box.min[0] = d->box_min[0];
                model_box.min[1] = d->box_min[1];
                model_box.min[2] = d->box_min[2];
                model_box.max[0] = d->box_max[0];
                model_box.max[1] = d->box_max[1];
                model_box.max[2] = d->box_max[2];
                if (dungeon_cull_classify(&model_box, fx.vp, d->n,
                                          &dungeon_group_work) !=
                    DUNGEON_CULL_VISIBLE) {
                    count++;
                    continue;
                }
            }
#endif
            SceGxmTexture sample;
#if ROOM_STAGE_PLAN
            if (mesh_sampler_cached(&room_sampler_cache, &sample,
                                    &d->image->tex->gxm_tex, 0,
                                    ar->pass || opaque_model_state.no_mips,
                                    0, 0) ||
                sceGxmSetFragmentTexture(ctx, 0, &sample) < 0) {
#else
            if (mesh_sampler(&sample, &d->image->tex->gxm_tex, 0,
                             ar->pass || opaque_model_state.no_mips, 0, 0) ||
                sceGxmSetFragmentTexture(ctx, 0, &sample) < 0) {
#endif
                stats.sampler_errors++;
                count = -1;
                broke = 1;
                break;
            }
            int inside = d->inside;
#ifdef VITA_OPAQUE_HSR
            int opaque = surface_opaque_select(&opaque_vertex_cache,
                surface_opaque_fp, &sample, d->image->opaque != 0, blend, 0, 0,
                d->rest_verts, d->n, g_mesh_generation, -1,
                alpha / 255.f) == SURFACE_OPAQUE_OK;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
            fillcut_decision fd = room_fc_decide_model(&sample,
                d->image->opaque != 0, d->rest_verts, d->n, op, alpha, blend);
#else
            fillcut_decision fd = room_fc_decide_surface(&sample,
                d->image->opaque != 0, d->out, d->n, blend, 0);
#endif
            SceGxmFragmentProgram *program = opaque ? surface_opaque_fp
                                             : room_fc_program(&fd, blend);
            if (!opaque) surface_count_fp(program, blend);
#else
            SceGxmFragmentProgram *program = opaque ? surface_opaque_fp : blended;
#endif
            if (program != opaque_bound) {
                sceGxmSetFragmentProgram(ctx, program);
                opaque_bound = program;
            }
            if (inside) opaque_count(opaque, (unsigned)d->n);
#endif
            if (surface_submit(ctx, d->out, vita2d_get_linear_indices(),
                               d->n, inside, d->n) < 0) {
                count = -1;
                broke = 1;
                break;
            }
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
            {
                fillcut_decision rfd = fd;
                if (opaque) rfd.path = FILLCUT_PATH_STOCK;
                room_fc_record(&rfd, blend, FILLCUT_CLASS_MODEL,
                               (unsigned)d->n, 0, 0, d->out[0].scale,
                               d->out[0].bias, alpha / 255.0f, 0);
            }
#endif
            count++;
        }
        if (!broke && ar->tail_missing) {
            stats.missing_textures++;
            count = -1;
        } else if (!broke && ar->tail_failed) {
            count = -1;
        }
        sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
        sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    }
    if (count < 0 || blend < 0) stats.draw_errors++;
    stats.model_status = status == 1 ? count : status;
    if (count > 0) stats.drawn++;
    else stats.missing++;
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
}

void vita_model_draw_pass_end(struct IDirect3DDevice8 *dev, int pass)
{
    (void)pass;
    if (g_mf.jobs_submitted) {
        /* True data dependency: the vertex result and its inside/AABB proof
         * are needed before GXM submission for this pass. */
        vert_jobs_join();
    }
    for (int i = 0; i < g_mf.actors_n; i++)
        mf_submit_actor(dev, &g_mf.actors[i]);
    mf_reset_batch();
}

void vita_model_draw(struct IDirect3DDevice8 *dev, actor_t *actor, int pass)
{
    vita_model_draw_pass_begin(dev, pass);
    vita_model_draw_pass_add(dev, actor, pass);
    vita_model_draw_pass_end(dev, pass);
}
#endif

void IDirect3DDevice8_SetTexture(IDirect3DDevice8 *dev, int stage, vita2d_texture *tex)
{
    (void)dev;
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    if (stage == 0) {
#if defined(VITA_BLEND_BATCH_LATE) && VITA_BLEND_BATCH_LATE
        if (!blend_batch_texture_bind_noop(&blend_batch_state, fx.texture, tex,
                tex ? (const uint8_t *)(const void *)&tex->gxm_tex : NULL))
            vita_blend_batch_flush();
#else
        vita_blend_batch_flush();
#endif
    }
#endif
    if (stage == 0) fx.texture = tex;
}

void IDirect3DDevice8_SetTransform(IDirect3DDevice8 *dev, int state, const D3DMATRIX *m)
{
    (void)dev;
    if (state == D3DTS_WORLD) { memcpy(fx.world, m, sizeof fx.world); return; }
    if (state == D3DTS_VIEW) memcpy(fx.view, m, sizeof fx.view);
    else if (state == D3DTS_PROJECTION) {
        vita_projection_gpu(fx.projection, *m);
    } else return;
    mat4_mul(fx.vp, fx.view, fx.projection);
}

void scene1_render_push_projection(IDirect3DDevice8 *dev, float far_plane)
{
    if (!dev) return;
    vita_projection_pair(scene_proj, fx.projection, scene_fov, far_plane);
    mat4_mul(fx.vp, fx.view, fx.projection);
}

#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
/* Conservative whole-strip reject for world-space effect/overlay
 * quads (weapon trails, exit circles, projectiles, table A/B effects,
 * follow-up billboards, screen particles in dungeon/Hall maps).  A strip
 * whose every vertex lies wholly beyond one screen plane or wholly behind
 * the near plane cannot affect a pixel; skip allocation and GXM state/draw
 * while mirroring the reference effect error/gradient/draw accounting.
 * Invalid shape/stride/coordinates fail open to the stock path. */
typedef struct {
    float x, y, z;
    uint32_t color;
    float u, v;
} dungeon_cull_strip_vertex;   /* = fx_vertex, 24 bytes */

static int dungeon_cull_effect_strip(const void *data, unsigned stride,
                                     unsigned count, const float *wvp, int color_op)
{
    if (mapcol_maptype() < 1 || !data || !count ||
        stride != sizeof(dungeon_cull_strip_vertex))
        return 0;
    if (dungeon_cull_classify_points(data, (int)count, stride, wvp,
                                     &dungeon_group_work) == DUNGEON_CULL_VISIBLE)
        return 0;
    int gradient = 0;
    uint32_t first = 0;
    for (unsigned i = 0; i < count; i++) {
        dungeon_cull_strip_vertex v;
        memcpy(&v, (const uint8_t *)data + (size_t)i * stride, sizeof v);
        surface_vertex s = {.uv = {v.u, v.v, 0, 1}};
        if (effect_color(&s, v.color, color_op) < 0) {
            stats.effect_errors++;
            return 1;
        }
        if (!i) first = v.color;
        gradient |= first != v.color;
    }
    stats.effect_gradients += gradient;
    stats.effect_draws++;
    return 1;
}
#endif

#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
/* Pre-scan raw fx_vertex strips for triangles whose three vertices are exact
 * RGB no-ops for the active blend/color-op.  Mirrors the stock strip
 * expansion indices {i+(i&1), i+1-(i&1), i+2}. */
static unsigned glc_fx_active_tris(const void *data, unsigned stride,
                                   unsigned tris, int blend, int color_op)
{
    unsigned active = 0;
    for (unsigned t = 0; t < tris; t++) {
        unsigned a = t + (t & 1u);
        unsigned b = t + 1u - (t & 1u);
        unsigned c = t + 2u;
        uint32_t ca, cb, cc;
        memcpy(&ca, (const uint8_t *)data + (size_t)a * stride + 12u, sizeof ca);
        memcpy(&cb, (const uint8_t *)data + (size_t)b * stride + 12u, sizeof cb);
        memcpy(&cc, (const uint8_t *)data + (size_t)c * stride + 12u, sizeof cc);
        if (glc_fx_vertex_noop_rgb(blend, ca, color_op) &&
            glc_fx_vertex_noop_rgb(blend, cb, color_op) &&
            glc_fx_vertex_noop_rgb(blend, cc, color_op))
            continue;
        active++;
    }
    return active;
}

static void glc_fx_fill_indices(uint16_t *idx, const void *data,
                                unsigned stride, unsigned tris, int blend,
                                int color_op)
{
    unsigned out = 0;
    for (unsigned t = 0; t < tris; t++) {
        unsigned a = t + (t & 1u);
        unsigned b = t + 1u - (t & 1u);
        unsigned c = t + 2u;
        uint32_t ca, cb, cc;
        memcpy(&ca, (const uint8_t *)data + (size_t)a * stride + 12u, sizeof ca);
        memcpy(&cb, (const uint8_t *)data + (size_t)b * stride + 12u, sizeof cb);
        memcpy(&cc, (const uint8_t *)data + (size_t)c * stride + 12u, sizeof cc);
        if (glc_fx_vertex_noop_rgb(blend, ca, color_op) &&
            glc_fx_vertex_noop_rgb(blend, cb, color_op) &&
            glc_fx_vertex_noop_rgb(blend, cc, color_op))
            continue;
        idx[out++] = (uint16_t)a;
        idx[out++] = (uint16_t)b;
        idx[out++] = (uint16_t)c;
    }
}
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#if defined(VITA_POST_FAST) && VITA_POST_FAST && defined(VITA_FILL_CUT) && VITA_FILL_CUT
/* What the fill cut knows about the last strip's texture.  It depends on the
 * texture words and on the texture-info table only; the key is both (the
 * table's generation moves with every load and free). */
typedef struct {
    int valid;
    uint32_t generation;
    SceGxmTexture gxm;
    const fillcut_texinfo *ti;
    fillcut_tex_proof tp;
} room_fc_strip_tex;
static const room_fc_strip_tex *room_fc_strip_tex_get(const SceGxmTexture *gxm,
                                                      const vita2d_texture *tex)
{
    static room_fc_strip_tex last;
    if (!last.valid || last.generation != fillcut_texinfo_generation ||
        memcmp(&last.gxm, gxm, sizeof last.gxm) != 0) {
        last.ti = room_fc_texinfo_for(tex);
        last.tp = fillcut_tex_proof_gxm(gxm, last.ti ? last.ti->opaque : 0);
        if (last.ti) last.tp.keyed_black = last.ti->keyed_black;
        last.gxm = *gxm;
        last.generation = fillcut_texinfo_generation;
        last.valid = 1;
    }
    return &last;
}
#endif
void IDirect3DDevice8_DrawPrimitiveUP(IDirect3DDevice8 *dev, int primitive,
                                    unsigned tris, const void *data, unsigned stride)
{
    typedef struct { float x,y,z; uint32_t color; float u,v; } fx_vertex;
    if (!tris) return;
    if (!data || !fx.texture || primitive != D3DPT_TRIANGLESTRIP ||
        tris > 65533 || stride != sizeof(fx_vertex)) { stats.effect_errors++; return; }
    int blend=effect_blend(dev->src_blend,dev->dst_blend);
    if (blend<0) { stats.effect_errors++; return; }
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    unsigned active_tris = glc_fx_active_tris(data, stride, tris, blend,
                                              dev->color_op);
    g_glc_stats.fx_draws_in++;
    g_glc_stats.fx_triangles_in += tris;
    if (!active_tris) return;
    g_glc_stats.fx_draws_out++;
    g_glc_stats.fx_triangles_out += active_tris;
#endif
    float wvp[16];
    mat4_mul(wvp,fx.world,fx.vp);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    float fc_tint[4] = {0, 0, 0, 0};
    if (0) blend_batch_room_emit_direct(0, 0, 0, 0, 0, 0, 0, 0, 0);
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    const room_fc_strip_tex *fc_st = room_fc_strip_tex_get(&fx.texture->gxm_tex, fx.texture);
    const fillcut_texinfo *fc_ti = fc_st->ti;
    fillcut_tex_proof fc_tp = fc_st->tp;
#else
    const fillcut_texinfo *fc_ti = room_fc_texinfo_for(fx.texture);
    fillcut_tex_proof fc_tp = fillcut_tex_proof_gxm(&fx.texture->gxm_tex,
        fc_ti ? fc_ti->opaque : 0);
    if (fc_ti) fc_tp.keyed_black = fc_ti->keyed_black;
#endif
    fillcut_decision fc_fd = room_fc_decide_fx_raw(data, stride, tris + 2u,
        blend, dev->color_op, &fc_tp, 1, fc_tint);
    if ((fc_fd.path == FILLCUT_PATH_TINT ||
         fc_fd.path == FILLCUT_PATH_TEXTURE) && blend_batch_state.active) {
        int same = blend_batch_state.key.fillcut_path ==
                   (uint32_t)fc_fd.path;
        if (same && fc_fd.path == FILLCUT_PATH_TINT) {
            float pending[4];
            memcpy(pending, blend_batch_state.key.fillcut_tint, sizeof pending);
            same = memcmp(pending, fc_tint, sizeof pending) == 0;
        }
        if (!same)
            fc_fd = room_fc_decide_fx_raw(data, stride, tris + 2u, blend,
                dev->color_op, &fc_tp, 0, fc_tint);
    }
    float fc_area = (VITA_FILL_CUT_C && fc_ti)
        ? room_fc_fx_raw_area(data, stride, tris + 2u, wvp) : 0.0f;
    int fc_large = fc_area > (float)FILLCUT_LARGE_PIXELS;
    int fc_cls = blend == SURFACE_MULTIPLY ? FILLCUT_CLASS_SHADOW
                                           : FILLCUT_CLASS_EFFECT;
    if (VITA_FILL_CUT_C && fc_ti && fc_large) {
        unsigned drop = room_fc_fx_whole_strip_drop(data, stride, tris,
            blend, dev->color_op, fc_ti);
        if (drop) {
            fillcut_note_drop(drop, fc_cls);
            return;
        }
    }
#endif
    unsigned count=tris+2;
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    unsigned index_count=3*active_tris;
#else
    unsigned index_count=3*tris;
#endif
    /* Older pending UI quad-batch draws must stay before this strip. */
    vita_quad_batch_pre_draw();
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
    if (dungeon_cull_effect_strip(data, stride, count, wvp, dev->color_op))
        return;
#endif
    SceGxmContext *ctx=vita2d_get_context();
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    SceGxmFragmentProgram *fp = room_fc_fx_program(&fc_fd, blend);
#else
    SceGxmFragmentProgram *fp=ROOM_BLEND_PROGRAM(blend);
#endif
    blend_batch_key key;
    blend_batch_key_make(&key, fx.texture, &fx.texture->gxm_tex, surface_vp, fp,
                         (uint32_t)vita_depth.test, (uint32_t)vita_depth.write,
                         (uint32_t)blend, (uint32_t)dev->color_op);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    key.fillcut_path = (uint32_t)fc_fd.path;
    key.fillcut_depth_sensitive = 1;
    if (fc_fd.path == FILLCUT_PATH_TINT)
        memcpy(key.fillcut_tint, fc_tint, sizeof key.fillcut_tint);
#endif
    int can_batch = 1;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_overlap_gxm_recording()) can_batch = 0;
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    if (active_tris != tris) can_batch = 0;
#endif
    int plan = can_batch ? blend_batch_plan(&blend_batch_state, &key, count,
                                            index_count) : BLEND_BATCH_DIRECT;
    if (plan == BLEND_BATCH_REPLACE) {
        (void)blend_batch_room_flush_internal();
        plan = BLEND_BATCH_START;
    }
    surface_vertex *out = NULL;
    uint16_t *idx = NULL;
    int staged = 0;
    int direct_alloc = 0;
    if (plan == BLEND_BATCH_DIRECT) {
        direct_alloc = 1;
    } else if (plan == BLEND_BATCH_START) {
        if (blend_batch_begin_chunk(&blend_batch_state, &blend_batch_room_backend,
                                    (unsigned)sizeof(surface_vertex), count,
                                    index_count) < 0) {
            direct_alloc = 1;
        } else {
            out = (surface_vertex *)blend_batch_stage_vertices(&blend_batch_state,
                                                               count);
            if (out) staged = 1;
            else { blend_batch_abandon_chunk(&blend_batch_state,
                                             &blend_batch_room_backend);
                   direct_alloc = 1; }
        }
    } else {
        out = (surface_vertex *)blend_batch_stage_vertices(&blend_batch_state,
                                                           count);
        if (out) staged = 1;
        else {
            (void)blend_batch_room_flush_internal();
            direct_alloc = 1;
        }
    }
    if (direct_alloc) {
        (void)blend_batch_room_flush_internal();
        out = ROOM_SURFACE_BUFFER(count*sizeof(*out));
        idx = ROOM_SURFACE_BUFFER(3*tris*sizeof(*idx));
        if (!out || !idx) { stats.effect_errors++; return; }
        staged = 0;
    }
    int inside=0, gradient=0;
#if NEON_KERNELS && defined(__ARM_NEON)
    if (surface_neon_effect_prep(data,stride,count,wvp,dev->color_op,out,
                                 &inside,&gradient)<0) {
        if (staged) {
            blend_batch_discard_staged(&blend_batch_state);
            if (!blend_batch_state.active)
                blend_batch_abandon_chunk(&blend_batch_state,
                                          &blend_batch_room_backend);
        }
        stats.effect_errors++;
        return;
    }
#else
    uint32_t first=0;
    for (unsigned i=0;i<count;i++) {
        fx_vertex v;
        memcpy(&v,(const uint8_t *)data+i*stride,sizeof v);
        surface_vertex s={.uv={v.u,v.v,0,1}};
        for (int k=0;k<4;k++)
            s.p[k]=v.x*wvp[k]+v.y*wvp[4+k]+v.z*wvp[8+k]+wvp[12+k];
        if (effect_color(&s,v.color,dev->color_op)<0) {
            if (staged) {
                blend_batch_discard_staged(&blend_batch_state);
                if (!blend_batch_state.active)
                    blend_batch_abandon_chunk(&blend_batch_state,
                                              &blend_batch_room_backend);
            }
            stats.effect_errors++;
            return;
        }
        if (!i) first=v.color;
        gradient|=first!=v.color;
        inside+=surface_distance(&s)>=0;
        out[i]=s;
    }
#endif
    stats.effect_gradients+=gradient;
    ROOM_COUNT_PROGRAM(fp,blend);
    if (!staged) {
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
        if (active_tris == tris) blend_batch_fill_strip(idx,0,tris);
        else glc_fx_fill_indices(idx,data,stride,tris,blend,dev->color_op);
#else
        blend_batch_fill_strip(idx,0,tris);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        unsigned fc_dropped = 0;
        if (VITA_FILL_CUT_C && fc_ti && fc_large) {
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
            index_count = room_fc_filter_strip_idx_cached(idx, active_tris,
                data, stride, count, blend, fc_ti, dev->color_op, &fc_dropped);
#else
            index_count = room_fc_filter_strip_idx(idx, active_tris, out,
                count, blend, fc_ti, &fc_dropped);
#endif
            if (fc_dropped) fillcut_note_drop(fc_dropped, fc_cls);
        }
        (void)fc_dropped;
        if (!index_count) return;
        blend_batch_room_emit_direct_fc(ctx,out,idx,count,index_count,
                                        inside,blend,&fc_fd,fc_tint,fp,
                                        &fx.texture->gxm_tex);
        room_fc_record(&fc_fd,blend,fc_cls,index_count,0,fc_large,
                       NULL,NULL,0,0);
#else
        blend_batch_room_emit_direct(ctx,out,idx,count,index_count,
                                     inside,blend,fp,&fx.texture->gxm_tex);
#endif
        return;
    }
    if (inside == (int)count &&
        blend_batch_commit_strip(&blend_batch_state,&key,count,tris) == 0) {
        stats.effect_draws++;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        room_fc_record(&fc_fd,blend,fc_cls,index_count,0,fc_large,
                       NULL,NULL,0,0);
#endif
        return;
    }
    /* Clipped/all-outside/not committable: keep this strip's staged vertex
       bytes mapped, flush older pending geometry first, then execute the
       stock direct sequence with its original near-clip boundary. */
    if (blend_batch_state.active) {
        (void)blend_batch_room_flush_internal();
    } else {
        blend_batch_abandon_chunk(&blend_batch_state, &blend_batch_room_backend);
    }
    idx = ROOM_SURFACE_BUFFER(3*tris*sizeof(*idx));
    if (!idx) { stats.effect_errors++; return; }
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    if (active_tris == tris) blend_batch_fill_strip(idx,0,tris);
    else glc_fx_fill_indices(idx,data,stride,tris,blend,dev->color_op);
#else
    blend_batch_fill_strip(idx,0,tris);
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    {
        unsigned fc_dropped = 0;
        if (VITA_FILL_CUT_C && fc_ti && fc_large) {
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
            index_count = room_fc_filter_strip_idx_cached(idx, active_tris,
                data, stride, count, blend, fc_ti, dev->color_op, &fc_dropped);
#else
            index_count = room_fc_filter_strip_idx(idx, active_tris, out,
                count, blend, fc_ti, &fc_dropped);
#endif
            if (fc_dropped) fillcut_note_drop(fc_dropped, fc_cls);
        }
        (void)fc_dropped;
        if (!index_count) return;
    }
    blend_batch_room_emit_direct_fc(ctx,out,idx,count,index_count,
                                    inside,blend,&fc_fd,fc_tint,fp,
                                    &fx.texture->gxm_tex);
    room_fc_record(&fc_fd,blend,fc_cls,index_count,0,fc_large,
                   NULL,NULL,0,0);
#else
    blend_batch_room_emit_direct(ctx,out,idx,count,index_count,
                                 inside,blend,fp,&fx.texture->gxm_tex);
#endif
}
#else
void IDirect3DDevice8_DrawPrimitiveUP(IDirect3DDevice8 *dev, int primitive,
                                    unsigned tris, const void *data, unsigned stride)
{
    typedef struct { float x,y,z; uint32_t color; float u,v; } fx_vertex;
    if (!tris) return;
    if (!data || !fx.texture || primitive != D3DPT_TRIANGLESTRIP ||
        tris > 65533 || stride != sizeof(fx_vertex)) { stats.effect_errors++; return; }
    int blend=effect_blend(dev->src_blend,dev->dst_blend);
    if (blend<0) { stats.effect_errors++; return; }
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    unsigned active_tris = glc_fx_active_tris(data, stride, tris, blend,
                                              dev->color_op);
    g_glc_stats.fx_draws_in++;
    g_glc_stats.fx_triangles_in += tris;
    if (!active_tris) return;
    g_glc_stats.fx_draws_out++;
    g_glc_stats.fx_triangles_out += active_tris;
#endif
    float wvp[16];
    mat4_mul(wvp,fx.world,fx.vp);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    float fc_tint[4] = {0, 0, 0, 0};
    const fillcut_texinfo *fc_ti = room_fc_texinfo_for(fx.texture);
    fillcut_tex_proof fc_tp = fillcut_tex_proof_gxm(&fx.texture->gxm_tex,
        fc_ti ? fc_ti->opaque : 0);
    if (fc_ti) fc_tp.keyed_black = fc_ti->keyed_black;
    fillcut_decision fc_fd = room_fc_decide_fx_raw(data, stride, tris + 2u,
        blend, dev->color_op, &fc_tp, 1, fc_tint);
    float fc_area = (VITA_FILL_CUT_C && fc_ti)
        ? room_fc_fx_raw_area(data, stride, tris + 2u, wvp) : 0.0f;
    int fc_large = fc_area > (float)FILLCUT_LARGE_PIXELS;
    int fc_cls = blend == SURFACE_MULTIPLY ? FILLCUT_CLASS_SHADOW
                                           : FILLCUT_CLASS_EFFECT;
    if (VITA_FILL_CUT_C && fc_ti && fc_large) {
        unsigned drop = room_fc_fx_whole_strip_drop(data, stride, tris,
            blend, dev->color_op, fc_ti);
        if (drop) {
            fillcut_note_drop(drop, fc_cls);
            return;
        }
    }
#endif
    unsigned count=tris+2;
#if defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
    if (dungeon_cull_effect_strip(data, stride, count, wvp, dev->color_op))
        return;
#endif
    surface_vertex *vertices=ROOM_SURFACE_BUFFER(count*sizeof(*vertices));
    uint16_t *idx=ROOM_SURFACE_BUFFER(3*tris*sizeof(*idx));
    if (!vertices || !idx) { stats.effect_errors++; return; }
    int inside=0, gradient=0;
#if NEON_KERNELS && defined(__ARM_NEON)
    if (surface_neon_effect_prep(data,stride,count,wvp,dev->color_op,
                                 vertices,&inside,&gradient)<0) {
        stats.effect_errors++;
        return;
    }
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    glc_fx_fill_indices(idx,data,stride,tris,blend,dev->color_op);
#else
    for (unsigned i=0;i<tris;i++) effect_triangle(idx+3*i,i);
#endif
#else
    uint32_t first=0;
    for (unsigned i=0;i<count;i++) {
        fx_vertex v;
        memcpy(&v,(const uint8_t *)data+i*stride,sizeof v);
        surface_vertex s={.uv={v.u,v.v,0,1}};
        for (int k=0;k<4;k++)
            s.p[k]=v.x*wvp[k]+v.y*wvp[4+k]+v.z*wvp[8+k]+wvp[12+k];
        if (effect_color(&s,v.color,dev->color_op)<0) { stats.effect_errors++; return; }
        if (!i) first=v.color;
        gradient|=first!=v.color;
        inside+=surface_distance(&s)>=0;
        vertices[i]=s;
#if !(defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT)
        if (i<tris) effect_triangle(idx+3*i,i);
#endif
    }
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#if !(NEON_KERNELS && defined(__ARM_NEON))
    glc_fx_fill_indices(idx,data,stride,tris,blend,dev->color_op);
#endif
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    unsigned fc_index_count = 3u * active_tris;
    {
        unsigned fc_dropped = 0;
        if (VITA_FILL_CUT_C && fc_ti && fc_large) {
#if defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS
            fc_index_count = room_fc_filter_strip_idx_cached(idx, active_tris,
                data, stride, count, blend, fc_ti, dev->color_op, &fc_dropped);
#else
            fc_index_count = room_fc_filter_strip_idx(idx, active_tris,
                vertices, count, blend, fc_ti, &fc_dropped);
#endif
            if (fc_dropped) fillcut_note_drop(fc_dropped, fc_cls);
        }
        (void)fc_dropped;
    }
    if (!fc_index_count) return;
#endif
    stats.effect_gradients+=gradient;
    SceGxmContext *ctx=vita2d_get_context();
    sceGxmSetVertexProgram(ctx,surface_vp);
#ifdef VITA_NODISCARD_BLEND
    {
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
        SceGxmFragmentProgram *fp = room_fc_fx_program(&fc_fd, blend);
        const SceGxmFragmentProgram *fallback = room_fc_program(&fc_fd, blend);
        if (fc_fd.path == FILLCUT_PATH_TINT && fillcut_tint_fp[blend]) {
            sceGxmSetFragmentProgram(ctx, fillcut_tint_fp[blend]);
            if (fillcut_set_tint_uniform(ctx, fc_tint) < 0)
                sceGxmSetFragmentProgram(ctx, fallback);
        } else if (fc_fd.path == FILLCUT_PATH_TEXTURE &&
                   fillcut_texture_fp[blend]) {
            sceGxmSetFragmentProgram(ctx, fillcut_texture_fp[blend]);
        } else {
            sceGxmSetFragmentProgram(ctx, fp);
        }
#else
        SceGxmFragmentProgram *fp=room_select_fp(blend);
        surface_count_fp(fp,blend);
        sceGxmSetFragmentProgram(ctx,fp);
#endif
    }
#else
    sceGxmSetFragmentProgram(ctx,surface_fp[blend]);
#endif
    if (sceGxmSetFragmentTexture(ctx,0,&fx.texture->gxm_tex)<0 ||
        surface_submit(ctx,vertices,idx,
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
                       fc_index_count,
#else
                       3*active_tris,
#endif
#else
                       3*tris,
#endif
                       inside,count)<0) stats.effect_errors++;
    else stats.effect_draws++;
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    room_fc_record(&fc_fd,blend,fc_cls,fc_index_count,0,fc_large,
                   vertices[0].scale,vertices[0].bias,0,0);
#endif
    sceGxmSetVertexProgram(ctx,_vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx,_vita2d_textureFragmentProgram);
}
#endif

#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
/* Shadow blobs: 30-50 strips per picture that differ only in their world
 * matrix (and rarely in colour).  Everything DrawPrimitiveUP derives from the
 * strip, texture and state is kept for the last strip, keyed on all of it and
 * dropped at every picture; the GXM calls, their order and the bytes written
 * are those of DrawPrimitiveUP. */
#if NEON_KERNELS && defined(__ARM_NEON) && \
    defined(VITA_FILL_CUT) && VITA_FILL_CUT && \
    defined(VITA_NODISCARD_BLEND) && \
    defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT && \
    defined(VITA_NEAR_JOBS) && VITA_NEAR_JOBS && \
    defined(VITA_DUNGEON_GROUP_CULL) && VITA_DUNGEON_GROUP_CULL
#define ROOM_BLOB_FAST 1
typedef struct {
    room_fx_vertex quad[4];
    const vita2d_texture *texture;
    SceGxmTexture gxm;
    int blend, op, depth_test, depth_write;
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    uint32_t texinfo;           /* generation of the texture-info table */
#endif
} room_blob_key;
static struct {
    int valid, ok;
    room_blob_key key;
    const fillcut_texinfo *ti;
    fillcut_decision fd;
    SceGxmFragmentProgram *fp;
    dungeon_cull_aabb box;
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    blend_batch_key batch;
#endif
} room_blob;
static void room_blob_frame(void) { room_blob.valid = 0; }

static int room_blob_derive(const room_blob_key *k)
{
    const void *q = k->quad;
    const unsigned st = sizeof k->quad[0];
    float tint[4];
    uint16_t idx[6];
    unsigned dropped = 0;
    for (int i = 1; i < 4; i++)
        if (k->quad[i].color != k->quad[0].color) return 0;
    if (k->blend < 0 || glc_fx_active_tris(q, st, 2, k->blend, k->op) != 2 ||
        !dungeon_cull_points_aabb(&room_blob.box, q, 4, st))
        return 0;
    room_blob.ti = room_fc_texinfo_for(k->texture);
    fillcut_tex_proof tp = fillcut_tex_proof_gxm(&k->texture->gxm_tex,
        room_blob.ti ? room_blob.ti->opaque : 0);
    if (room_blob.ti) tp.keyed_black = room_blob.ti->keyed_black;
    room_blob.fd = room_fc_decide_fx_raw(q, st, 4, k->blend, k->op, &tp, 1, tint);
    if (room_blob.fd.path == FILLCUT_PATH_TINT ||
        room_blob.fd.path == FILLCUT_PATH_TEXTURE)
        return 0;
    room_blob.fp = room_fc_fx_program(&room_blob.fd, k->blend);
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    blend_batch_key_make(&room_blob.batch, k->texture, &k->gxm, surface_vp,
                         room_blob.fp, (uint32_t)k->depth_test,
                         (uint32_t)k->depth_write, (uint32_t)k->blend,
                         (uint32_t)k->op);
    room_blob.batch.fillcut_path = (uint32_t)room_blob.fd.path;
    room_blob.batch.fillcut_depth_sensitive = 1;
#endif
    /* A texture grid that could drop triangles of a large strip: stock. */
    glc_fx_fill_indices(idx, q, st, 2, k->blend, k->op);
    return !(VITA_FILL_CUT_C && room_blob.ti) ||
        (!room_fc_fx_whole_strip_drop(q, st, 2, k->blend, k->op, room_blob.ti) &&
         room_fc_filter_strip_idx_cached(idx, 2, q, st, 4, k->blend, room_blob.ti,
                                         k->op, &dropped) == 6);
}

#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
/* The batched DrawPrimitiveUP from its blend_batch_plan() on, for a whole
 * four-vertex strip of one colour: same chunks, flushes, calls and bytes. */
static void room_blob_batch(const void *quad, const float wvp[16], int blend,
                            int op, int large)
{
    static const float no_tint[4];
    const int cls = blend == SURFACE_MULTIPLY ? FILLCUT_CLASS_SHADOW
                                              : FILLCUT_CLASS_EFFECT;
    surface_vertex *out = NULL;
    uint16_t *idx = NULL;
    int inside = 0, gradient = 0;
    int plan = blend_batch_plan(&blend_batch_state, &room_blob.batch, 4, 6);
    if (plan == BLEND_BATCH_REPLACE) {
        (void)blend_batch_room_flush_internal();
        plan = BLEND_BATCH_START;
    }
    if (plan == BLEND_BATCH_APPEND ||
        blend_batch_begin_chunk(&blend_batch_state, &blend_batch_room_backend,
                                (unsigned)sizeof(*out), 4, 6) == 0)
        out = blend_batch_stage_vertices(&blend_batch_state, 4);
    const int staged = out != NULL;
    if (!staged) {
        if (blend_batch_state.active) (void)blend_batch_room_flush_internal();
        else blend_batch_abandon_chunk(&blend_batch_state, &blend_batch_room_backend);
        out = ROOM_SURFACE_BUFFER(4 * sizeof(*out));
        idx = ROOM_SURFACE_BUFFER(6 * sizeof(*idx));
        if (!out || !idx) { stats.effect_errors++; return; }
    }
    if (surface_neon_effect_prep(quad, sizeof(room_fx_vertex), 4, wvp, op, out,
                                 &inside, &gradient) < 0) {
        if (staged) {
            blend_batch_discard_staged(&blend_batch_state);
            if (!blend_batch_state.active)
                blend_batch_abandon_chunk(&blend_batch_state,
                                          &blend_batch_room_backend);
        }
        stats.effect_errors++;
        return;
    }
    ROOM_COUNT_PROGRAM(room_blob.fp, blend);
    if (staged && inside == 4 &&
        blend_batch_commit_strip(&blend_batch_state, &room_blob.batch, 4, 2) == 0) {
        stats.effect_draws++;
        room_fc_record(&room_blob.fd, blend, cls, 6, 0, large, NULL, NULL, 0, 0);
        return;
    }
    if (staged) {
        /* Near plane: older strips first, then this one on its own. */
        if (blend_batch_state.active) (void)blend_batch_room_flush_internal();
        else blend_batch_abandon_chunk(&blend_batch_state, &blend_batch_room_backend);
        idx = ROOM_SURFACE_BUFFER(6 * sizeof(*idx));
        if (!idx) { stats.effect_errors++; return; }
    }
    blend_batch_fill_strip(idx, 0, 2);
    blend_batch_room_emit_direct_fc(vita2d_get_context(), out, idx, 4, 6, inside,
                                    blend, &room_blob.fd, no_tint, room_blob.fp,
                                    &fx.texture->gxm_tex);
    room_fc_record(&room_blob.fd, blend, cls, 6, 0, large, NULL, NULL, 0, 0);
}
#endif

int vita_shadow_blob(IDirect3DDevice8 *dev, const float world[16], const void *quad)
{
    if (!fx.texture) return 0;
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_overlap_gxm_recording()) return 0;
#endif
    room_blob_key key;
    memset(&key, 0, sizeof key);
    memcpy(key.quad, quad, sizeof key.quad);
    key.texture = fx.texture;
    key.gxm = fx.texture->gxm_tex;
    key.blend = effect_blend(dev->src_blend, dev->dst_blend);
    key.op = dev->color_op;
    key.depth_test = vita_depth.test;
    key.depth_write = vita_depth.write;
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    key.texinfo = fillcut_texinfo_generation;
#endif
    if (!room_blob.valid || memcmp(&key, &room_blob.key, sizeof key) != 0) {
        room_blob.key = key;
        room_blob.ok = room_blob_derive(&key);
        room_blob.valid = 1;
    }
    if (!room_blob.ok) return 0;
    const int blend = key.blend;
    memcpy(fx.world, world, sizeof fx.world);
    g_glc_stats.fx_draws_in++;
    g_glc_stats.fx_triangles_in += 2;
    g_glc_stats.fx_draws_out++;
    g_glc_stats.fx_triangles_out += 2;
    float wvp[16];
    mat4_mul(wvp, fx.world, fx.vp);
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_quad_batch_pre_draw();
#endif
    if (mapcol_maptype() >= 1 &&
        dungeon_cull_classify(&room_blob.box, wvp, 4, &dungeon_group_work) !=
            DUNGEON_CULL_VISIBLE) {
        stats.effect_draws++;
        return 1;
    }
    const int large = VITA_FILL_CUT_C && room_blob.ti &&
        room_fc_fx_raw_area(quad, sizeof key.quad[0], 4, wvp) >
            (float)FILLCUT_LARGE_PIXELS;
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    room_blob_batch(quad, wvp, blend, key.op, large);
#else
    surface_vertex *vertices = ROOM_SURFACE_BUFFER(4 * sizeof(*vertices));
    uint16_t *idx = ROOM_SURFACE_BUFFER(6 * sizeof(*idx));
    if (!vertices || !idx) { stats.effect_errors++; return 1; }
    int inside = 0, gradient = 0;
    if (surface_neon_effect_prep(quad, sizeof key.quad[0], 4, wvp, key.op,
                                 vertices, &inside, &gradient) < 0) {
        stats.effect_errors++;
        return 1;
    }
    static const uint16_t strip[6] = {0, 1, 2, 2, 1, 3};
    memcpy(idx, strip, sizeof strip);
    SceGxmContext *ctx = vita2d_get_context();
    sceGxmSetVertexProgram(ctx, surface_vp);
    sceGxmSetFragmentProgram(ctx, room_blob.fp);
    if (sceGxmSetFragmentTexture(ctx, 0, &fx.texture->gxm_tex) < 0 ||
        surface_submit(ctx, vertices, idx, 6, inside, 4) < 0) stats.effect_errors++;
    else stats.effect_draws++;
    room_fc_record(&room_blob.fd, blend,
                   blend == SURFACE_MULTIPLY ? FILLCUT_CLASS_SHADOW : FILLCUT_CLASS_EFFECT,
                   6, 0, large, vertices[0].scale, vertices[0].bias, 0, 0);
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
#endif
    return 1;
}
#else
static void room_blob_frame(void) {}
int vita_shadow_blob(IDirect3DDevice8 *dev, const float world[16], const void *quad)
{
    (void)dev; (void)world; (void)quad;
    return 0;
}
#endif
#endif

/* The reference emitter walks cache slots first, then all matching
 * subsets. Use a single instance so repeated textures share geometry. */
static int record_submit(void *user,int i,int pass,int slot)
{
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    (void)i;
#endif
    stage_instance *item=user;
    return draw_mesh(vita2d_get_context(),item->mesh,item->wvp,pass,
                     item->geometry,item->world,slot);
}

static int record_mesh(const mesh_t *mesh,int pass)
{
    if (!mesh) return -1;
    frame_geometry geometry={0};
    stage_instance item={.mesh=mesh,.geometry=&geometry};
    memcpy(item.world,fx.world,sizeof item.world);
    mat4_mul(item.wvp,item.world,fx.vp);
    stage_slots used={0};
#if ROOM_STAGE_PLAN
    const stage_mesh_plan *plan = stage_mesh_plan_get(&stage_mesh_plans, mesh,
                                                      &g_mesh_tex_cache,
                                                      g_mesh_generation);
    if (plan) {
        used = plan->used;
        stats.missing_textures += plan->missing_textures;
    } else
#endif
    {
        for (int i=0;i<mesh->submesh_count;i++) {
            const mesh_submesh *sub=mesh->submeshes+i;
            if (sub->vertex_count<=0 || sub->index_count<3) continue;
            int slot=mesh_resolve_texture_slot(mesh,sub->material_index);
            if (slot<0 && (unsigned)sub->material_index<(unsigned)mesh->material_count &&
                mesh->materials && mesh->materials[sub->material_index].texture[0])
                stats.missing_textures++;
            stage_mark(&used,slot);
        }
    }
    return stage_walk(&g_mesh_tex_cache,&used,1,1,pass,record_submit,&item);
}

void scene1_emit_record(IDirect3DDevice8 *dev, const mesh_t *mesh)
{
    opaque_model_state = model_record_state(&g_mesh_tex_cache, mesh);
    int pass=dev->color_op==D3DTOP_ADD ? RECORD_LIT : RECORD_UNLIT;
    if (record_mesh(mesh,pass)<=0) stats.draw_errors++;
}

void vita_prepass_mesh(const mesh_t *mesh)
{
    if (record_mesh(mesh,RECORD_PREPASS)<=0) stats.effect_errors++;
    else stats.prepass_draws++;
}

static void finish_subpass(SceGxmContext *ctx, int write_depth)
{
    vita2d_set_blend_mode_add(0);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
    vita_depth_set(1,write_depth);
}

void vita_draw_effects(const float *view)
{
    IDirect3DDevice8 device = {.color_op = D3DTOP_MODULATE};
    fx.texture = NULL;
    memcpy(fx.view, view, sizeof fx.view);
    mat4_identity(fx.world);
    scene1_render_push_projection(&device, 2000.f);
    scene1_effects_tick_148();
    wf_pass_c_set_pre_matrix(g_scene1_camera_orient);
    IDirect3DDevice8_SetRenderState(&device, D3DRS_ZWRITEENABLE, 0);
    IDirect3DDevice8_SetRenderState(&device, D3DRS_SRCBLEND, D3DBLEND_ZERO);
    IDirect3DDevice8_SetRenderState(&device, D3DRS_DESTBLEND, D3DBLEND_INVSRCCOLOR);
    scene1_overlay_render(&device, 4, 0);
    IDirect3DDevice8_SetRenderState(&device, D3DRS_DESTBLEND, D3DBLEND_ONE);
    IDirect3DDevice8_SetRenderState(&device, D3DRS_SRCBLEND, D3DBLEND_ONE);
    scene1_overlay_render(&device, 0, 0);
    scene1_effects_exit_circle(&device);
    scene1_effects_table_b(&device);
    scene1_render_push_projection(&device, 350.f);
}

/* scene1_render_overlay: HUD-space particles have their own camera.
 * Keep blend changes local to this pass and preserve the gameplay view. */
void vita_screen_particles(void)
{
    struct effect_state saved=fx;
    IDirect3DDevice8 device={.color_op=D3DTOP_MODULATE};
    fx.texture=NULL;
    scene1_overlay_setup(&device);
    IDirect3DDevice8_SetRenderState(&device,D3DRS_ZENABLE,0);
    IDirect3DDevice8_SetRenderState(&device,D3DRS_ZWRITEENABLE,0);
    device.src_blend=D3DBLEND_SRCALPHA;
    device.dst_blend=D3DBLEND_INVSRCCOLOR;
    scene1_overlay_render(&device,1,1);
    device.src_blend=device.dst_blend=D3DBLEND_ONE;
    scene1_overlay_render(&device,0,1);
    device.src_blend=D3DBLEND_SRCALPHA;
    device.dst_blend=D3DBLEND_INVSRCCOLOR;
    scene1_overlay_render(&device,2,1);
    device.src_blend=D3DBLEND_ZERO;
    scene1_overlay_render(&device,3,1);
    IDirect3DDevice8_SetRenderState(&device,D3DRS_ZWRITEENABLE,1);
    fx=saved;
    stats.surface_bytes=surfaces.bytes;
    stats.surface_pages=surfaces.count;
}

#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP

/* ------------------------------------------------------------------ *
 * VITA_PREP_OVERLAP / VITA_HALL_PREP: record ONLY the static stage pass 0
 * (house opaque base materials, and with VITA_HALL_PREP the Hall opaque
 * base-material floor/mover pass) during the previous frame's deferred GPU
 * wait, then replay it in stock order after late_present_after_sim() has
 * finished frame N-1, retired glyphs and swapped, and after
 * vita_surface_frame_begin() reset the live transient pools.
 *
 * Passes 2/3 call begin_overlay() -> IDirect3DDevice8_SetRenderState(),
 * which mutates libvita2d's additive/program globals and is not a GXM
 * command; recording it ahead of the live frame would reorder those side
 * effects (and recorded pass>0 reset/tint/color program pointers would be
 * captured before live shadow/actor/widefollow/prepass SetRenderState
 * calls change the globals in stock order).  Passes 1..3 therefore stay
 * live in their stock positions; only pass 0 is recorded/replayed.
 * CPU preparation of pass 0 touches only CPU caches plus the alternating
 * prep owner bank (prep_overlap_gxm.c), never the live surface pool,
 * libvita2d's transient pool or the GXM context.
 * ------------------------------------------------------------------ */
static stage_batch g_prep_batch;

typedef struct {
    int valid;
    int dungeon;        /* 0 = house pass 0, 1 = Hall pass 0 (VITA_HALL_PREP) */
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    int wide_world;     /* mode in force when this frame was prepared */
#endif
    int count, tables;
    float view[16], vp[16];
    float matrices[16 * SCENE1_WALKER_PHASE1_MAX];
    float furniture[16 * SCENE1_WALKER_PHASE2_MAX];
    frame_geometry cache[SCENE_MAP_MESH_SLOTS];
    frame_geometry table_cache[SCENE1_WALKER_PHASE2_MAX];
    object_batch objects;
    int pass_draws[4];
    const mesh_t *sky_mesh;
    float sky_world[16], sky_wvp[16];
    struct room_stats saved_stats;
    uint32_t saved_render_tick;
    uint32_t token;
    /* Complete pre-prep snapshot for side-effect restore on rollback/discard:
     * failed, aborted or transition-rejected preparation must leave the same
     * global state as if it had never run, before the stock path executes. */
    struct effect_state saved_fx;
    float saved_scene_view[16], saved_scene_proj[16];
    int saved_party_count;
    int saved_stage_lit, saved_stage_mode;
    scene1_fog_values saved_stage_fog;
    scene1_maplight_values_t saved_stage_light;
    /* Identity of the prepared frame inputs; a mesh-generation, map-type or
     * stage-record change between prep and draw rejects the prepared state. */
    uint32_t generation;
    int32_t mapcol_type;
    const stage_record_t *stage_record;
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
    mapcol_movers_t saved_movers;
#ifdef VITA_FAST_OPAQUE
    fast_opaque_work saved_opaque_work;
#endif
#endif
#if defined(ROOM_PREP_PERSIST)
    int persist_used;
    uint32_t persist_epoch;
#endif
} prep_room_state;

static prep_overlap g_room_prep;
static prep_room_state g_prep_state;

static void prep_room_save_side_state(prep_room_state *st)
{
    st->saved_stats = stats;
    st->saved_render_tick = render_tick;
    st->saved_fx = fx;
    memcpy(st->saved_scene_view, scene_view, sizeof st->saved_scene_view);
    memcpy(st->saved_scene_proj, scene_proj, sizeof st->saved_scene_proj);
    st->saved_party_count = party_count;
    st->saved_stage_lit = stage_lit;
    st->saved_stage_mode = stage_mode;
    st->saved_stage_fog = stage_fog;
    st->saved_stage_light = stage_light;
    st->generation = g_mesh_generation;
    st->mapcol_type = mapcol_maptype();
    st->stage_record = scene1_current_stage_record();
}

static void prep_room_restore_side_state(void)
{
    stats = g_prep_state.saved_stats;
    render_tick = g_prep_state.saved_render_tick;
    fx = g_prep_state.saved_fx;
    memcpy(scene_view, g_prep_state.saved_scene_view, sizeof scene_view);
    memcpy(scene_proj, g_prep_state.saved_scene_proj, sizeof scene_proj);
    party_count = g_prep_state.saved_party_count;
    stage_lit = g_prep_state.saved_stage_lit;
    stage_mode = g_prep_state.saved_stage_mode;
    stage_fog = g_prep_state.saved_stage_fog;
    stage_light = g_prep_state.saved_stage_light;
#if ROOM_STAGE_PLAN
    stage_light_refresh_inv();
#endif
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
    if (g_prep_state.dungeon) {
        g_mapcol_movers = g_prep_state.saved_movers;
#ifdef VITA_FAST_OPAQUE
        opaque_work = g_prep_state.saved_opaque_work;
#endif
    }
#endif
}

static void prep_room_rollback(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    prep_room_restore_side_state();
    g_prep_state.valid = 0;
    prep_overlap_abort(&g_room_prep);
}

static int prep_room_ready(void)
{
    if (!g_prep_state.valid || !prep_overlap_ready(&g_room_prep, g_prep_state.token))
        return 0;
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    /* A wide/4:3 mode change between preparation and draw rejects the
     * prepared stream; the stock live path then runs in the current mode. */
    if (!vita_wide_world_prep_matches(g_prep_state.wide_world, vita_wide_world_active()))
        return 0;
#endif
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
    /* A stage/transition, map-type, mesh-generation or mesh-lifetime change
     * between prep and draw invalidates the prepared stream and cached mesh
     * pointers (house and Hall record different batches/paths); the stock
     * live path then runs from the restored pre-prep state. */
    if (mapcol_maptype() != g_prep_state.mapcol_type ||
        (mapcol_maptype() >= 1) != (g_prep_state.dungeon != 0) ||
        g_mesh_generation != g_prep_state.generation ||
        scene1_current_stage_record() != g_prep_state.stage_record)
        return 0;
#endif
#if defined(ROOM_PREP_PERSIST)
    /* A prepared stream that recorded persistent geometry pointers must not
     * replay after the persistent cache recycled/reused its entry memory. */
    if (!persist_prep_ready(g_prep_state.persist_used,
                            persist_epoch(&persist),
                            g_prep_state.persist_epoch))
        return 0;
#endif
    return 1;
}

static void prep_room_consume(void)
{
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
    /* Prepared frames deliberately skip sim_cost room markers ; do not let pass-0 fast-opaque work
     * counters leak into the next stock-reported frame. */
    if (g_prep_state.valid && g_prep_state.dungeon) {
#ifdef VITA_FAST_OPAQUE
        opaque_work = g_prep_state.saved_opaque_work;
#endif
    }
#endif
    g_prep_state.valid = 0;
    prep_overlap_clear(&g_room_prep);
}

static void prep_room_discard(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (g_prep_state.valid) prep_room_restore_side_state();
    g_prep_state.valid = 0;
    prep_overlap_clear(&g_room_prep);
}

#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
/* Hall (dungeon) static stage pass 0.  Same preparation as stock draw_room
 * up to and including draw_stage_pass(pass=0), but all GXM calls are
 * recorded and every allocation goes to the alternating prep owner bank
 * already used by the house path.  The live path below performs the remaining
 * stock work (sky, objects, shadow, actors, live passes 1..3) in stock order.
 *
 * Hall-specific safety:
 *  - persistent geometry lookup is suppressed while recording (draw_mesh
 *    copies identical vertex bytes into the prep bank) so no live persistent
 *    page/cache lookup or pointer lifetime is touched or recorded;
 *  - fast_hall/fast_opaque are CPU-only caches; generation/light rules stay
 *    identical and rollback restores the diagnostic opaque_work counters;
 *  - draw_stage_pass(pass=0) would decrement mover flash counts; the whole
 *    g_mapcol_movers state is saved and restored before returning, and the
 *    prepared live path performs the single stock mover_pass_begin before
 *    replaying pass 0, so fallback/rollback never double-decrements;
 *  - pass 2/3 begin_overlay()/SetRenderState side effects and pass 1..3 stay
 *    live in exact stock order (no global changes before the GPU wait). */
static int prep_hall_prepare(int nolight, unsigned frame)
{
    if (!g_room_prep.initialized) {
        if (prep_overlap_init(&g_room_prep, 16384u) < 0) return 0;
        prep_overlap_gxm_set_active(&g_room_prep);
    }
    if (prep_overlap_begin(&g_room_prep, frame) < 0) return 0;
    if (prep_overlap_bank_begin(&g_room_prep) < 0) {
        prep_overlap_abort(&g_room_prep);
        return 0;
    }
    prep_room_state *st = &g_prep_state;
    memset(st, 0, sizeof *st);
    st->dungeon = 1;
    st->token = frame;
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    st->wide_world = vita_wide_world_active();
#endif
    prep_room_save_side_state(st);
    st->saved_movers = g_mapcol_movers;
#ifdef VITA_FAST_OPAQUE
    st->saved_opaque_work = opaque_work;
#endif
#ifdef VITA_SURFACE_REUSE
    reuse_frame_begin(1);
#endif
#ifdef VITA_FAST_OPAQUE
    fast_opaque_frame(&opaque_bounds, g_mesh_generation);
#endif
    IDirect3DDevice8 subpass = {.color_op = D3DTOP_MODULATE};
    vita_camera_step(scene_view, sim_get_counter_998(), g_dat_06a46fa4);
    memcpy(st->view, scene_view, sizeof st->view);
    memcpy(fx.view, st->view, sizeof fx.view);
    scene1_render_push_projection(&subpass, 2000.f);
    party_count = 0;
    st->count = 0;
    st->tables = 0;
    stats = (struct room_stats){0};
#ifdef VITA_TEST_REPLAY
    stats.sky_candidate = sky_sprite_candidate(scene1_current_stage_record(), st->view, scene_proj);
#endif
    st->sky_mesh = scene_map_meshes_mapbg();
    if (st->sky_mesh) {
        mat4_scaling(st->sky_world, -2.8f, 2.8f, 2.8f);
        mat4_mul(st->sky_wvp, st->sky_world, fx.vp);
    }
    actor_view_plane();
    stage_lighting();
#ifdef VITA_FAST_HALL
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    /* True hazard: fast_hall_frame may clear/reuse the colour/geometry arenas
     * that pending jobs point into (light or generation change, full reset). */
    vert_jobs_join();
#endif
    if (hall_ready) {
        fast_hall_light key;
        fast_hall_light_set(&key, stage_lit, &stage_light);
#if defined(ROOM_PREP_STREAM_SHARE)
        if (fast_hall_frame(&hall_reuse, g_mesh_generation, &key)) {
            FPS_REASON(FPS_R_REUSE_FLUSH);
            g_prep_stream_epoch++;
        }
#else
        if (fast_hall_frame(&hall_reuse, g_mesh_generation, &key))
            FPS_REASON(FPS_R_REUSE_FLUSH);
#endif
    }
#endif
    memset(st->cache, 0, sizeof st->cache);
    scene1_render_push_projection(&subpass, 350.f);
    memcpy(st->vp, fx.vp, sizeof st->vp);
    memset(&st->objects, 0, sizeof st->objects);
    st->objects.ctx = vita2d_get_context();
    st->objects.vp = st->vp;
    memset(&g_prep_batch, 0, sizeof g_prep_batch);
    g_prep_batch.ctx = st->objects.ctx;
    /* Stock dungeon draw_room uses nolight (not nolight_s). */
    g_prep_batch.disable_light = nolight != 0;
    g_prep_batch.count = 0;
    gather_floor(&g_prep_batch, st->vp, st->cache);
    int ok = 1;
#if defined(ROOM_PREP_PERSIST)
    /* Resolve persistent entries for this preparation's generation before
     * recording.  A generation change invalidates old entries; a pending
     * recycle is left to the next GPU-idle point (never fenced here). */
    persist_frame(&persist, st->generation);
    st->persist_epoch = persist_epoch(&persist);
    g_prep_persist_used = 0;
#endif
    {
        int pd = 0;
        prep_overlap_gxm_record_begin(&g_room_prep, 0);
#if defined(ROOM_PREP_PERSIST)
        g_prep_persist_active = 1;
#endif
        int r = draw_stage_pass(&g_prep_batch, 1, 0, &pd);
#if defined(ROOM_PREP_PERSIST)
        g_prep_persist_active = 0;
        st->persist_used = g_prep_persist_used;
#endif
        prep_overlap_gxm_record_end(&g_room_prep);
        /* Undo the pass-0 mover countdown decrement during prep.  The live
         * prepared path repeats it once at the stock pass-0 position; a
         * failed prep lets the stock live draw_room do the single decrement. */
        g_mapcol_movers = st->saved_movers;
        if (r < 0) ok = 0;
        else st->pass_draws[0] = pd;
    }
    if (!ok || !prep_overlap_finish_prep(&g_room_prep)) {
        prep_room_rollback();
        return 0;
    }
    st->valid = 1;
    return 1;
}
#endif

int vita_room_prepare(int nolight, int nolight_s, unsigned frame)
{
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
    if (g_prep_state.valid) prep_room_discard();
#else
    g_prep_state.valid = 0;
#endif
    /* Without VITA_HALL_PREP, dungeon gather_floor/persistent geometry and
     * fast-hall paths keep the stock live draw path. */
    if (mapcol_maptype() >= 1) {
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
        return prep_hall_prepare(nolight, frame);
#else
        prep_overlap_clear(&g_room_prep);
        return 0;
#endif
    }
    if (!g_room_prep.initialized) {
        if (prep_overlap_init(&g_room_prep, 16384u) < 0) return 0;
        prep_overlap_gxm_set_active(&g_room_prep);
    }
    if (prep_overlap_begin(&g_room_prep, frame) < 0) return 0;
    if (prep_overlap_bank_begin(&g_room_prep) < 0) {
        prep_overlap_abort(&g_room_prep);
        return 0;
    }
    prep_room_state *st = &g_prep_state;
    memset(st, 0, sizeof *st);
    st->dungeon = 0;
    st->token = frame;
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    st->wide_world = vita_wide_world_active();
#endif
    prep_room_save_side_state(st);
#ifdef VITA_SURFACE_REUSE
    reuse_frame_begin(0);
#endif
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
    fast_opaque_frame(&opaque_bounds, g_mesh_generation);
#endif
    IDirect3DDevice8 subpass = {.color_op = D3DTOP_MODULATE};
    vita_camera_step(scene_view, sim_get_counter_998(), g_dat_06a46fa4);
    memcpy(st->view, scene_view, sizeof st->view);
    memcpy(fx.view, st->view, sizeof fx.view);
    scene1_render_push_projection(&subpass, 2000.f);
    party_count = 0;
    st->count = scene1_walker_phase1_compute(st->matrices);
    stats = (struct room_stats){0};
#ifdef VITA_TEST_REPLAY
    stats.sky_candidate = sky_sprite_candidate(scene1_current_stage_record(), st->view, scene_proj);
#endif
    house_walker_mapcol_slots();
    st->sky_mesh = scene_map_meshes_mapbg();
    if (st->sky_mesh) {
        mat4_scaling(st->sky_world, -2.8f, 2.8f, 2.8f);
        mat4_mul(st->sky_wvp, st->sky_world, fx.vp);
    }
    actor_view_plane();
    stage_lighting();
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
    /* as in prep_hall_prepare: the cache may be emptied here */
    vert_jobs_join();
    if (hall_ready) {
        fast_hall_light key;
        fast_hall_light_set(&key, stage_lit, &stage_light);
        if (fast_hall_frame(&hall_reuse, g_mesh_generation, &key)) {
            FPS_REASON(FPS_R_REUSE_FLUSH);
            g_prep_stream_epoch++;
        }
    }
#endif
    memset(st->cache, 0, sizeof st->cache);
    memset(st->table_cache, 0, sizeof st->table_cache);
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
    for (int i = 0; i < SCENE_MAP_MESH_SLOTS; ++i) st->cache[i].persistent = 1;
    for (int i = 0; i < SCENE1_WALKER_PHASE2_MAX; ++i) st->table_cache[i].persistent = 1;
#endif
    scene1_render_push_projection(&subpass, 350.f);
    memcpy(st->vp, fx.vp, sizeof st->vp);
    memset(&st->objects, 0, sizeof st->objects);
    st->objects.ctx = vita2d_get_context();
    st->objects.vp = st->vp;
    st->tables = scene1_walker_phase2_compute(st->furniture);
    memset(&g_prep_batch, 0, sizeof g_prep_batch);
    g_prep_batch.ctx = st->objects.ctx;
    g_prep_batch.disable_light = nolight_s != 0;
    g_prep_batch.count = 0;
    for (int i = 0; i < st->count; ++i) {
        int slot = g_scene1_walker_phase1_mesh_index[i];
        if ((unsigned)slot < SCENE_MAP_MESH_SLOTS)
            stage_add(&g_prep_batch, scene_map_meshes_get(slot), &st->cache[slot],
                      st->matrices + i * 16, st->vp);
    }
    for (int i = 0; !g_scene1_walker_status_screen_open && i < st->tables; ++i) {
        int use_table;
        int slot = scene1_walker_draw_b_mesh_index(g_scene1_walker_phase2_mesh_type[i],
                    shop_display_table_flag(i), g_scene_table_selector, &use_table);
        if (slot < 0) continue;
        const mesh_t *m = use_table ? g_scene_table[slot] : scene_map_meshes_get(slot);
        st->table_cache[i].table_factor = table_pulse(player_ctrl_cc08(), shop_display_move_table(), i, g_sim_frame_count);
        stage_add(&g_prep_batch, m, &st->table_cache[i], st->furniture + i * 16, st->vp);
    }
    int ok = 1;
    {
        int pd = 0;
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
        persist_frame(&persist, st->generation);
        st->persist_epoch = persist_epoch(&persist);
        g_prep_persist_used = 0;
        g_prep_persist_active = 1;
#endif
        prep_overlap_gxm_record_begin(&g_room_prep, 0);
        int r = draw_stage_pass(&g_prep_batch, 0, 0, &pd);
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
        g_prep_persist_active = 0;
        st->persist_used = g_prep_persist_used;
#endif
        prep_overlap_gxm_record_end(&g_room_prep);
        if (r < 0) ok = 0;
        else st->pass_draws[0] = pd;
    }
    if (!ok || !prep_overlap_finish_prep(&g_room_prep)) {
        prep_room_rollback();
        return 0;
    }
    st->valid = 1;
    return 1;
}

#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
extern void perf_part(int k);
#endif
static int draw_room_prepared(void)
{
    prep_room_state *st = &g_prep_state;
    SceGxmContext *ctx = st->objects.ctx;
    int dungeon = st->dungeon;
    float vp[16];
    object_batch objects;
    if (dungeon) {
        memcpy(vp, st->vp, sizeof vp);
        memset(&objects, 0, sizeof objects);
        objects.ctx = ctx;
        objects.vp = vp;
    }
    IDirect3DDevice8 subpass = {.color_op = D3DTOP_MODULATE};
    memcpy(fx.view, st->view, sizeof fx.view);
    scene1_render_push_projection(&subpass, 2000.f);
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
    int draws = 0;
    if (st->sky_mesh) {
        vita_depth_set(0, 0);
        stats.sky = draw_mesh(ctx, st->sky_mesh, st->sky_wvp, RECORD_UNLIT,
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
                              /* immutable: no new copy every picture */
                              &(frame_geometry){.persistent = 1}, st->sky_world, -1);
#else
                              &(frame_geometry){0}, st->sky_world, -1);
#endif
    }
    finish_subpass(ctx, 1);
    /* Stock pass 0 begins with this dungeon mover countdown before drawing. */
    if (dungeon) mover_pass_begin(&g_mapcol_movers);
    if (prep_overlap_gxm_replay(&g_room_prep, 0, ctx) < 0) {
        stats.draw_errors++;
        draws = -1;
        goto restore;
    }
    draws += st->pass_draws[0];
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(1);
#endif
    memcpy(fx.vp, st->vp, sizeof fx.vp);
    if (dungeon) draw_objects(&objects, 0);
    {
        int before = stats.effect_draws;
        scene1_chr_shadow_render(&subpass);
        stats.shadow_draws = stats.effect_draws - before;
        stats.effect_draws = before;
    }
    finish_subpass(ctx, 1);
    opaque_model_state = (model_material_state){0};
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(2);
#endif
    if (dungeon) draw_objects(&objects, 1);
    scene1_render_push_projection(&subpass, 2000.f);
    vita_shop_meshes(&subpass);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(3);
#endif
    scene1_render_push_projection(&subpass, scene1_actor_far_plane());
    float actor_vp[16];
    memcpy(actor_vp, fx.vp, sizeof actor_vp);
    party_count = draw_party(ctx, actor_vp);
    if (party_count < 0) { draws = -1; goto restore; }
    if (dungeon) draw_enemies(ctx, actor_vp);
    else {
        draw_browsers(ctx, actor_vp);
        draw_street_people(ctx, actor_vp);
        if (draw_story_visitors(ctx, actor_vp) < 0) { draws = -1; goto restore; }
    }
    memcpy(fx.vp, actor_vp, sizeof fx.vp);
    fx.texture = NULL;
    finish_subpass(ctx, 0);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(4);
#endif
    scene1_wide_followup(&subpass);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(5);
#endif
    scene1_render_push_projection(&subpass, 350.f);
    finish_subpass(ctx, 0);
    /* Passes 1..3 execute live in exact stock positions: their overlay
     * state changes and per-draw fragment programs must happen in the
     * normal frame order.  Geometry cached in the prep owner bank by pass
     * 0 may be reused by these live draws; anything first needed here is
     * allocated from the live pools exactly as stock. */
    if (dungeon) {
        if (draw_stage_pass(&g_prep_batch, 1, 1, &draws) < 0) goto restore;
    } else if (draw_stage_pass(&g_prep_batch, 0, 1, &draws) < 0) goto restore;
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(6);
#endif
    scene1_chr_prepass_render(&subpass);
    finish_subpass(ctx, 0);
    if (dungeon) {
        draw_translucent_people(ctx, fx.vp);
        finish_subpass(ctx, 0);
    }
    if (dungeon) {
        if (draw_stage_pass(&g_prep_batch, 1, 2, &draws) < 0) goto restore;
        if (draw_stage_pass(&g_prep_batch, 1, 3, &draws) < 0) goto restore;
        vita_depth_set(1, 1);
        draw_objects(&objects, 2);
        draw_objects(&objects, 3);
    } else {
        if (draw_stage_pass(&g_prep_batch, 0, 2, &draws) < 0) goto restore;
        if (draw_stage_pass(&g_prep_batch, 0, 3, &draws) < 0) goto restore;
    }
    finish_subpass(ctx, 0);
    scene1_render_push_projection(&subpass, 2000.f);
    scene1_chr_walker_render(&subpass);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_part(7);
#endif
    vita_draw_effects(st->view);
restore:
#if defined(VITA_OPAQUE_HSR) && defined(VITA_SIM_COST)
    {
        sim_cost_opaque_hsr oc = {stats.opaque_draws, stats.stock_draws,
                                  stats.opaque_triangles, stats.stock_triangles};
        sim_cost_room_opaque_hsr(&oc);
    }
#endif
    vita2d_set_blend_mode_add(0);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
    vita_depth_set(0, 0);
    stats.surface_bytes = surfaces.bytes + prep_overlap_bank_bytes();
    stats.surface_pages = surfaces.count + prep_overlap_bank_pages();
    return draws;
}

void vita_room_prep_clear(void)
{
    prep_room_discard();
}

void vita_room_prep_shutdown(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (g_room_prep.initialized) {
        prep_overlap_gxm_finish();
        prep_overlap_destroy(&g_room_prep);
    }
    memset(&g_prep_state, 0, sizeof g_prep_state);
}
#endif

static int draw_room(int nolight, int nolight_s);

int vita_draw_room(int nolight, int nolight_s)
{
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
    if (prep_room_ready()) {
        FPS_BEGIN(FPS_T_ROOM);
#ifdef VITA_FAST_OPAQUE
        fast_opaque_frame(&opaque_bounds, g_mesh_generation);
#endif
#ifdef VITA_PERSISTENT_GEOMETRY
        persist_frame(&persist, g_mesh_generation);
#endif
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
        vaf_dobj_begin();
        room_blob_frame();
#endif
        int pdraws = draw_room_prepared();
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
        vaf_dobj_end();
#endif
        prep_room_consume();
#ifdef VITA_SURFACE_REUSE
        reuse_frame_end();
#endif
        FPS_END(FPS_T_ROOM);
#ifdef VITA_FPS_PROFILE
#ifdef VITA_SURFACE_REUSE
        g_fps_profile.reuse_slot = reuse_slot;
#else
        g_fps_profile.reuse_slot = -1;
#endif
#endif
        return pdraws;
    }
    if (g_prep_state.valid) prep_room_discard();
    else prep_room_consume();
#endif
    FPS_BEGIN(FPS_T_ROOM);
#ifdef VITA_SURFACE_REUSE
    reuse_frame_begin(mapcol_maptype() >= 1);
#endif
#ifdef VITA_FAST_OPAQUE
    fast_opaque_frame(&opaque_bounds, g_mesh_generation);
#endif
#ifdef VITA_PERSISTENT_GEOMETRY
    persist_frame(&persist, g_mesh_generation);
#endif
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    vaf_dobj_begin();
    room_blob_frame();
#endif
    int draws = draw_room(nolight, nolight_s);
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
    vaf_dobj_end();
#endif
#ifdef VITA_SURFACE_REUSE
    reuse_frame_end();
#endif
    FPS_END(FPS_T_ROOM);
#ifdef VITA_FPS_PROFILE
    g_fps_profile.dungeon_frames += mapcol_maptype() >= 1;
#ifdef VITA_SURFACE_REUSE
    g_fps_profile.reuse_slot = reuse_slot;
#else
    g_fps_profile.reuse_slot = -1;
#endif
#endif
    return draws;
}

static int draw_room(int nolight, int nolight_s)
{
    float view[16], vp[16], wvp[16];
#ifdef VITA_SIM_COST
    sim_cost_room_begin();
#endif
    /* Refresh the highest occupied slot in each sparse table once per
     * room frame. The day-end renderer supplies its own counts. */
    vita_camera_step(scene_view, sim_get_counter_998(), g_dat_06a46fa4);
    memcpy(view, scene_view, sizeof view);
    memcpy(fx.view, view, sizeof fx.view);
    IDirect3DDevice8 subpass = {.color_op = D3DTOP_MODULATE};
    scene1_render_push_projection(&subpass, 2000.f);
    float matrices[16 * SCENE1_WALKER_PHASE1_MAX];
    int dungeon = mapcol_maptype() >= 1;
    party_count = 0;
    int count = dungeon ? 0 : scene1_walker_phase1_compute(matrices);
    stats = (struct room_stats){0};
#ifdef VITA_TEST_REPLAY
    stats.sky_candidate = sky_sprite_candidate(scene1_current_stage_record(), view, scene_proj);
#endif
    if (!dungeon) house_walker_mapcol_slots();
    SceGxmContext *ctx = vita2d_get_context();
    sceGxmSetVertexProgram(ctx, _vita2d_textureVertexProgram);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
    int draws = 0;
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_SKY);
#endif
    {
        const mesh_t *bg = scene_map_meshes_mapbg();
        if (bg) {
            float world[16];
            mat4_scaling(world, -2.8f, 2.8f, 2.8f);
            mat4_mul(wvp, world, fx.vp);
            vita_depth_set(0,0);
            /* scene1_walk_initial_asset uses scene1_emit_record with
             * lighting and fog off, texture × diffuse and material culling. */
#if defined(VITA_ACTOR_FAST) && VITA_ACTOR_FAST
            stats.sky = draw_mesh(ctx, bg, wvp, RECORD_UNLIT,
                                  &(frame_geometry){.persistent = 1}, world, -1);
#else
            stats.sky = draw_mesh(ctx, bg, wvp, RECORD_UNLIT, &(frame_geometry){0}, world, -1);
#endif
        }
    }
    /* GOG 405d77 snapshots the current camera even when the sun is
     * invisible. The object walker calls actor_view_cull after this. */
    actor_view_plane();
    /* scene1_render restores both depth states even on maps without a sky.
     * day_end_render can leave writes disabled on the previous frame. */
    finish_subpass(ctx, 1);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_LIGHT);
#endif
    stage_lighting();
#ifdef VITA_FAST_HALL
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    /* True hazard: light/generation cache clear or arena reuse. */
    vert_jobs_join();
#endif
    if (hall_ready) {
        fast_hall_light key;
        fast_hall_light_set(&key, stage_lit, &stage_light);
#if defined(ROOM_PREP_STREAM_SHARE)
        if (fast_hall_frame(&hall_reuse, g_mesh_generation, &key)) {
            FPS_REASON(FPS_R_REUSE_FLUSH);
            g_prep_stream_epoch++;
        }
#else
        if (fast_hall_frame(&hall_reuse, g_mesh_generation, &key))
            FPS_REASON(FPS_R_REUSE_FLUSH);
#endif
    }
#endif
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_BATCH);
#endif
    frame_geometry cache[SCENE_MAP_MESH_SLOTS] = {0};
    scene1_render_push_projection(&subpass, 350.f);
    memcpy(vp, fx.vp, sizeof vp);
    object_batch objects = {.ctx = ctx, .vp = vp};
    frame_geometry table_cache[SCENE1_WALKER_PHASE2_MAX] = {0};
#if defined(VITA_SHOP_FAST) && VITA_SHOP_FAST
    if (!dungeon) {
        for (int i = 0; i < SCENE_MAP_MESH_SLOTS; ++i) cache[i].persistent = 1;
        for (int i = 0; i < SCENE1_WALKER_PHASE2_MAX; ++i) table_cache[i].persistent = 1;
    }
#endif
    float furniture[16 * SCENE1_WALKER_PHASE2_MAX];
    int tables = dungeon ? 0 : scene1_walker_phase2_compute(furniture);
    static stage_batch batch;
    batch.ctx = ctx;
    /* GOG 45775d / 457d4f disable light 0 and D3DRS_LIGHTING. */
    batch.disable_light = dungeon ? nolight != 0 : nolight_s != 0;
    batch.count = 0;
    if (dungeon) gather_floor(&batch, vp, cache);
    for (int i = 0; i < count; ++i) {
        int slot = g_scene1_walker_phase1_mesh_index[i];
        if ((unsigned)slot < SCENE_MAP_MESH_SLOTS)
            stage_add(&batch, scene_map_meshes_get(slot), &cache[slot], matrices + i * 16, vp);
    }
    for (int i = 0; !g_scene1_walker_status_screen_open && i < tables; ++i) {
        int use_table;
        int slot = scene1_walker_draw_b_mesh_index(g_scene1_walker_phase2_mesh_type[i],
                    shop_display_table_flag(i), g_scene_table_selector, &use_table);
        if (slot < 0) continue;
        const mesh_t *m = use_table ? g_scene_table[slot] : scene_map_meshes_get(slot);
        table_cache[i].table_factor = table_pulse(player_ctrl_cc08(),shop_display_move_table(),i,g_sim_frame_count);
        stage_add(&batch, m, &table_cache[i], furniture + i * 16, vp);
    }
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_PASS0);
#endif
    if (draw_stage_pass(&batch, dungeon, 0, &draws) < 0) goto restore;
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_OBJECTS0);
#endif
    if (dungeon) draw_objects(&objects, 0);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_SHADOW);
#endif
    memcpy(fx.vp, vp, sizeof fx.vp);
    int before = stats.effect_draws;
    scene1_chr_shadow_render(&subpass);
    stats.shadow_draws = stats.effect_draws - before;
    stats.effect_draws = before;
    finish_subpass(ctx, 1);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_OBJECTS1);
#endif
    opaque_model_state = (model_material_state){0};
    if (dungeon) draw_objects(&objects, 1);
    /* scene1_shop_walker uses the character projection before
     * scene1_wide_followup and the narrow alpha prepass. */
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_ACTORS);
#endif
    scene1_render_push_projection(&subpass, 2000.f);
    vita_shop_meshes(&subpass);
    scene1_render_push_projection(&subpass, scene1_actor_far_plane());
    float actor_vp[16];
    memcpy(actor_vp, fx.vp, sizeof actor_vp);
    party_count = draw_party(ctx, actor_vp);
    if (party_count < 0) { draws = -1; goto restore; }
    if (!dungeon) {
        draw_browsers(ctx, actor_vp);
        draw_street_people(ctx, actor_vp);
        if (draw_story_visitors(ctx, actor_vp) < 0) { draws = -1; goto restore; }
    }
    if (dungeon) draw_enemies(ctx, actor_vp);
    /* A world-transform update also recomputes view × projection.
     * Keep both matrices consistent with the actor pass. */
    memcpy(fx.vp, actor_vp, sizeof fx.vp);
    fx.texture = NULL;
    /* sw_pass_g leaves writes off even when no enemies were visible. */
    finish_subpass(ctx, 0);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_ALPHA);
#endif
    scene1_wide_followup(&subpass);
    /* The alpha and character prepasses use the narrow projection. */
    scene1_render_push_projection(&subpass, 350.f);
    /* scene1_walk_alpha_pre submits the TGA materials before the
     * record and people pass. Only the subsequent water and hikari
     * materials belong to scene1_alpha_walker. */
    finish_subpass(ctx, 0);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_PASS1);
#endif
    if (draw_stage_pass(&batch, dungeon, 1, &draws) < 0) goto restore;
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_PREPASS);
#endif
    scene1_chr_prepass_render(&subpass);
    finish_subpass(ctx, 0);
    if (dungeon) {
        draw_translucent_people(ctx, fx.vp);
        finish_subpass(ctx, 0);
    }
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_PASS2);
#endif
    if (draw_stage_pass(&batch, dungeon, 2, &draws) < 0) goto restore;
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_PASS3);
#endif
    if (draw_stage_pass(&batch, dungeon, 3, &draws) < 0) goto restore;
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_OBJECTS23);
#endif
    if (dungeon) {
        vita_depth_set(1,1);
        draw_objects(&objects, 2);
        draw_objects(&objects, 3);
    }
    finish_subpass(ctx, 0);
#ifdef VITA_SIM_COST
    sim_cost_room_phase(SC_ROOM_POST);
#endif
    scene1_render_push_projection(&subpass, 2000.f);
    scene1_chr_walker_render(&subpass);
    vita_draw_effects(view);
restore:
#if defined(VITA_OPAQUE_HSR) && defined(VITA_SIM_COST)
    {
        sim_cost_opaque_hsr oc = {stats.opaque_draws, stats.stock_draws,
                                  stats.opaque_triangles, stats.stock_triangles};
        sim_cost_room_opaque_hsr(&oc);
    }
#endif
#ifdef VITA_SIM_COST
#ifdef VITA_FAST_OPAQUE
    {
        sim_cost_opaque oc = {
            opaque_work.classified, opaque_work.gpu, opaque_work.cpu,
            opaque_work.reject_screen, opaque_work.reject_near,
            opaque_work.bounds_hit, opaque_work.bounds_build, opaque_work.bounds_full,
            opaque_work.vertices_gpu, opaque_work.vertices_cpu,
            opaque_work.vertices_skipped_screen, opaque_work.vertices_skipped_near
        };
        sim_cost_room_opaque(&oc);
        memset(&opaque_work, 0, sizeof opaque_work);
    }
#endif
    sim_cost_room_phase(SC_ROOM_RESTORE);
#endif
    vita2d_set_blend_mode_add(0);
    sceGxmSetFragmentProgram(ctx, _vita2d_textureFragmentProgram);
    vita_depth_set(0,0);
    stats.surface_bytes=surfaces.bytes;
    stats.surface_pages=surfaces.count;
#ifdef VITA_SIM_COST
    sim_cost_room_end();
#endif
    return draws;
}
