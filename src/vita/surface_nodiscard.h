#pragma once
/* VITA_NODISCARD_BLEND: select the no-discard fragment program
 * for qualifying blended surface draws when depth writes are disabled.
 *
 * Equivalence: discard fires exactly when
 * texel.a * multiplier.a == 0.0 and runs before the colour combine. The
 * no-discard program then writes destination alpha = surface.a = bias.a
 * (zero in every surface_vertex producer) and arbitrary RGB. With OVER,
 * ALPHA_ADD and ALPHA_MASK, source alpha 0 makes the source colour term zero
 * and the destination factor exactly one, so destination RGB is unchanged.
 * Destination alpha differs (old survives vs 0); it is only safe on targets
 * whose alpha is never sampled (true for all targets).
 *
 * The stock surface_fp[] programs are always created and remain the fallback
 * for every non-qualifying state, target or setup failure. */
#ifdef VITA_NODISCARD_BLEND

#include <stdint.h>
#include <vita2d.h>
#include "depth.h"

enum {
    SURFACE_TARGET_ALPHA_UNUSED = 0, /* alpha is never read from this target */
    SURFACE_TARGET_ALPHA_READ = 1    /* keep stock programs */
};

extern SceGxmFragmentProgram *surface_fp[SURFACE_PROGRAMS];
extern SceGxmFragmentProgram *surface_fp_keep[SURFACE_PROGRAMS];
extern uint32_t surface_nodiscard_draws, surface_stock_draws;

/* Zero-alpha fragment leaves destination RGB unchanged only for these
 * colour factor pairs (surface_program.h): OVER SRC_ALPHA/1-SRC_ALPHA,
 * ALPHA_ADD SRC_ALPHA/ONE, ALPHA_MASK ZERO/1-SRC_ALPHA. */
static inline int surface_nodiscard_blend_ok(int blend)
{
    return blend == SURFACE_OVER || blend == SURFACE_ALPHA_ADD ||
           blend == SURFACE_ALPHA_MASK;
}

/* depth.h: GXM depth writes are enabled only when test && write. */
static inline int surface_depth_writes(void)
{
    return vita_depth.test && vita_depth.write;
}

/* Pure selection: stock program unless blend qualifies, depth writes are off,
 * the target alpha is provably unread, and the keep variant was set up. */
static inline SceGxmFragmentProgram *surface_select_fp(int blend, int target_kind)
{
    if (blend < 0 || blend >= SURFACE_PROGRAMS) return 0;
    if (surface_nodiscard_blend_ok(blend) &&
        !surface_depth_writes() &&
        target_kind == SURFACE_TARGET_ALPHA_UNUSED &&
        surface_fp_keep[blend])
        return surface_fp_keep[blend];
    return surface_fp[blend];
}

/* Cheap per-logical-draw counters reported in the existing sim_cost log
 * event (window deltas) when VITA_SIM_COST is enabled. */
static inline void surface_count_fp(const SceGxmFragmentProgram *fp, int blend)
{
    if (blend >= 0 && blend < SURFACE_PROGRAMS && surface_fp_keep[blend] &&
        fp == surface_fp_keep[blend])
        ++surface_nodiscard_draws;
    else
        ++surface_stock_draws;
}

/* Create the no-discard keep.gxp fragment programs. Stock surface_fp[] is
 * already set up by surface_setup(); any failure here is non-fatal and leaves
 * the affected keep slot NULL so selection falls back to stock per program.
 * The caller owns the shader patcher id/registered flag pair. */
static inline int surface_keep_setup(const SceGxmProgram *keep,
                                     const SceGxmProgram *vertex_program,
                                     SceGxmShaderPatcherId *program_id,
                                     int *registered)
{
    /* Same factor pairs as surface_program.h's surface_setup() table. */
    static const SceGxmBlendFactor factors[SURFACE_PROGRAMS][2] = {
        [SURFACE_OVER] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
        [SURFACE_ALPHA_ADD] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_ADD] = {SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_MULTIPLY] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_SRC_COLOR},
        [SURFACE_INVERSE] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_INVERSE] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_MASK] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA}
    };
    SceGxmShaderPatcher *patch = vita2d_get_shader_patcher();
    SceGxmBlendInfo blend = {
        .colorFunc = SCE_GXM_BLEND_FUNC_ADD, .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
        .alphaSrc = SCE_GXM_BLEND_FACTOR_ONE, .alphaDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .colorMask = SCE_GXM_COLOR_MASK_ALL
    };
    *registered = 0;
    if (sceGxmProgramCheck(keep) < 0) return -1;
    if (sceGxmShaderPatcherRegisterProgram(patch, keep, program_id) < 0) return -1;
    *registered = 1;
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        if (!surface_nodiscard_blend_ok(i)) continue;
        blend.colorSrc = factors[i][0];
        blend.colorDst = factors[i][1];
        if (sceGxmShaderPatcherCreateFragmentProgram(patch, *program_id,
                SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                &blend, vertex_program, &surface_fp_keep[i]) < 0)
            surface_fp_keep[i] = NULL;
    }
    return 0;
}

static inline void surface_keep_release(SceGxmShaderPatcher *patch,
                                        SceGxmShaderPatcherId program_id,
                                        int *registered)
{
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        if (surface_fp_keep[i]) sceGxmShaderPatcherReleaseFragmentProgram(patch, surface_fp_keep[i]);
        surface_fp_keep[i] = NULL;
    }
    if (*registered) sceGxmShaderPatcherUnregisterProgram(patch, program_id);
    *registered = 0;
}

#endif /* VITA_NODISCARD_BLEND */
