#pragma once
/*
 * fillcut_gxm.h — GXM/libvita2d glue for VITA_FILL_CUT.
 * Included only inside `#if defined(VITA_FILL_CUT) && VITA_FILL_CUT` blocks
 * in quad.c / room.c.  All helpers fall back cleanly (NULL program) when a
 * patcher call fails; no setup failure can abort startup or change stock.
 */
#if !defined(VITA_FILL_CUT) || !VITA_FILL_CUT
#error "fillcut_gxm.h included with VITA_FILL_CUT off"
#endif

#include <stdint.h>
#include <string.h>
#include <vita2d.h>

#include "fillcut.h"
#include "surface_effect.h"

extern SceGxmVertexProgram *surface_vp;
extern SceGxmFragmentProgram *surface_fp[SURFACE_PROGRAMS];
extern SceGxmFragmentProgram *surface_fp_keep[SURFACE_PROGRAMS];
extern SceGxmFragmentProgram *_vita2d_textureFragmentProgram;
extern SceGxmFragmentProgram *_vita2d_textureTintFragmentProgram;
extern const SceGxmProgramParameter *_vita2d_textureTintColorParam;

/* Created in quad.c (registered once via libvita2d's texture_f/tint_f ids),
 * paired with the existing surface_v vertex program. */
extern SceGxmFragmentProgram *fillcut_texture_fp[SURFACE_PROGRAMS];
extern SceGxmFragmentProgram *fillcut_tint_fp[SURFACE_PROGRAMS];

static inline const SceGxmBlendFactor (*fillcut_blend_factors(void))[2]
{
    static const SceGxmBlendFactor factors[SURFACE_PROGRAMS][2] = {
        [SURFACE_OVER] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
        [SURFACE_ALPHA_ADD] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_ADD] = {SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_MULTIPLY] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_SRC_COLOR},
        [SURFACE_INVERSE] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_INVERSE] = {SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_MASK] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA}
    };
    return factors;
}

/* Create all seven no-discard keep fragment programs.  Same keep GXP as
 * VITA_NODISCARD_BLEND, same factor pairs as surface_setup(); any failure
 * leaves that slot NULL so selection falls back per draw. */
static inline int fillcut_keep_setup_all(SceGxmShaderPatcher *patch,
                                         const SceGxmProgram *keep,
                                         const SceGxmProgram *vertex_program,
                                         SceGxmShaderPatcherId *program_id,
                                         int *registered,
                                         SceGxmFragmentProgram **slots)
{
    if (registered) *registered = 0;
    if (slots) for (int i = 0; i < SURFACE_PROGRAMS; ++i) slots[i] = NULL;
    if (!patch || !keep || !vertex_program || !program_id || !registered ||
        !slots)
        return -1;
    if (sceGxmProgramCheck(keep) < 0) return -1;
    if (sceGxmShaderPatcherRegisterProgram(patch, keep, program_id) < 0)
        return -1;
    *registered = 1;
    const SceGxmBlendFactor (*factors)[2] = fillcut_blend_factors();
    SceGxmBlendInfo blend = {
        .colorFunc = SCE_GXM_BLEND_FUNC_ADD, .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
        .colorSrc = SCE_GXM_BLEND_FACTOR_ZERO, .colorDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .alphaSrc = SCE_GXM_BLEND_FACTOR_ONE, .alphaDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .colorMask = SCE_GXM_COLOR_MASK_ALL
    };
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        blend.colorSrc = factors[i][0];
        blend.colorDst = factors[i][1];
        if (sceGxmShaderPatcherCreateFragmentProgram(patch, *program_id,
                SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                SCE_GXM_MULTISAMPLE_NONE, &blend, vertex_program,
                &slots[i]) < 0 || !slots[i]) {
            slots[i] = NULL;
        }
    }
    return 0;
}

static inline void fillcut_quad_program_release(SceGxmShaderPatcher *patch)
{
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        if (fillcut_texture_fp[i]) {
            sceGxmShaderPatcherReleaseFragmentProgram(patch,
                                                      fillcut_texture_fp[i]);
            fillcut_texture_fp[i] = NULL;
        }
        if (fillcut_tint_fp[i]) {
            sceGxmShaderPatcherReleaseFragmentProgram(patch,
                                                      fillcut_tint_fp[i]);
            fillcut_tint_fp[i] = NULL;
        }
    }
}

/* Create the texture_f and texture_tint_f variants paired with surface_v.
 * Called from vita_quad_init() after libvita2d's three program ids are
 * registered.  Each failure leaves its slot NULL (stock fallback). */
static inline void fillcut_quad_program_setup(SceGxmShaderPatcher *patch,
                                              SceGxmShaderPatcherId texture_id,
                                              SceGxmShaderPatcherId tint_id,
                                              const SceGxmProgram *surface_v_prog)
{
    const SceGxmBlendFactor (*factors)[2] = fillcut_blend_factors();
    SceGxmBlendInfo blend = {
        .colorFunc = SCE_GXM_BLEND_FUNC_ADD, .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
        .colorSrc = SCE_GXM_BLEND_FACTOR_ZERO, .colorDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .alphaSrc = SCE_GXM_BLEND_FACTOR_ONE, .alphaDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .colorMask = SCE_GXM_COLOR_MASK_ALL
    };
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        fillcut_texture_fp[i] = NULL;
        fillcut_tint_fp[i] = NULL;
    }
    if (!patch || !surface_v_prog) return;
    for (int i = 0; i < SURFACE_PROGRAMS; ++i) {
        blend.colorSrc = factors[i][0];
        blend.colorDst = factors[i][1];
        if (sceGxmShaderPatcherCreateFragmentProgram(patch, texture_id,
                SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                &blend, surface_v_prog, &fillcut_texture_fp[i]) < 0)
            fillcut_texture_fp[i] = NULL;
        if (sceGxmShaderPatcherCreateFragmentProgram(patch, tint_id,
                SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                &blend, surface_v_prog, &fillcut_tint_fp[i]) < 0)
            fillcut_tint_fp[i] = NULL;
    }
}

static inline unsigned fillcut_program_mask(SceGxmFragmentProgram *const *slots)
{
    unsigned m = 0;
    if (!slots) return 0;
    for (int i = 0; i < SURFACE_PROGRAMS; ++i)
        if (slots[i]) m |= 1u << i;
    return m;
}

static inline unsigned fillcut_keep_mask(void)
{
    return fillcut_program_mask(surface_fp_keep);
}

static inline fillcut_tex_proof fillcut_tex_proof_gxm(const SceGxmTexture *tex,
                                                      int opaque)
{
    fillcut_tex_proof p = {0};
    if (!tex) return p;
    p.opaque = opaque != 0;
    const fillcut_texinfo *ti = fillcut_texinfo_cache_lookup(
        sceGxmTextureGetData(tex), sceGxmTextureGetWidth(tex),
        sceGxmTextureGetHeight(tex));
    if (ti) {
        p.keyed_black = ti->keyed_black != 0;
        if (!p.opaque) p.opaque = ti->opaque != 0;
    }
    p.border = sceGxmTextureGetUAddrMode(tex) == SCE_GXM_TEXTURE_ADDR_CLAMP_FULL_BORDER ||
               sceGxmTextureGetVAddrMode(tex) == SCE_GXM_TEXTURE_ADDR_CLAMP_FULL_BORDER;
    p.has_mips = sceGxmTextureGetMipmapCount(tex) > 1;
    return p;
}

/* Reserve and fill the fragment default uniform for texture_tint_f.  Under
 * a prep recording translation unit the GXM macros in prep_overlap_gxm.h
 * turn both calls into recorded commands in stock order. */
static inline int fillcut_set_tint_uniform(SceGxmContext *ctx,
                                           const float color[4])
{
    void *buffer = NULL;
    if (!ctx || !color || !_vita2d_textureTintColorParam) return -1;
    if (sceGxmReserveFragmentDefaultUniformBuffer(ctx, &buffer) < 0 ||
        !buffer)
        return -1;
    return sceGxmSetUniformDataF(buffer, _vita2d_textureTintColorParam,
                                0, 4, color) < 0 ? -1 : 0;
}

/* Bind the vertex/fragment programs and (for tint) the uniform for one
 * draw.  Returns 0 on success; -1 on uniform failure leaves the caller to
 * restore state / account the error. */
static inline int fillcut_bind_program(SceGxmContext *ctx,
                                       SceGxmVertexProgram *vp,
                                       const fillcut_decision *d, int blend,
                                       const float tint_color[4])
{
    if (!ctx || !vp || !d) return -1;
    sceGxmSetVertexProgram(ctx, vp);
    if (d->path == FILLCUT_PATH_TINT) {
        if (!fillcut_tint_fp[blend]) return -1;
        sceGxmSetFragmentProgram(ctx, fillcut_tint_fp[blend]);
        return fillcut_set_tint_uniform(ctx, tint_color);
    }
    if (d->path == FILLCUT_PATH_TEXTURE) {
        if (!fillcut_texture_fp[blend]) return -1;
        sceGxmSetFragmentProgram(ctx, fillcut_texture_fp[blend]);
        return 0;
    }
    if (d->path == FILLCUT_PATH_KEEP) {
        if (!surface_fp_keep[blend]) return -1;
        sceGxmSetFragmentProgram(ctx, surface_fp_keep[blend]);
        return 0;
    }
    sceGxmSetFragmentProgram(ctx, surface_fp[blend]);
    return 0;
}

/* Program that stock surface selection leaves bound for this draw (used to
 * restore exactly the stock post-draw program after a tint/texture draw). */
static inline SceGxmFragmentProgram *fillcut_stock_bind_program(int blend,
                                                                int keep_ok,
                                                                int depth_writes)
{
    if (blend < 0 || blend >= SURFACE_PROGRAMS) return NULL;
    if (keep_ok && !depth_writes && surface_fp_keep[blend])
        return surface_fp_keep[blend];
    return surface_fp[blend];
}
