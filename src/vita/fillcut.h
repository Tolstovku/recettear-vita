#pragma once
/*
 * fillcut.h — VITA_FILL_CUT host-testable core.
 *
 * Four independently removable parts (all default 1 when VITA_FILL_CUT is
 * enabled; compile with -DVITA_FILL_CUT_A=0 etc. to switch one part off):
 *   A  no-discard keep programs for every blend, selected only with proof
 *   B  libvita2d texture_tint_f / texture_f selection for constant draws
 *   C  per-texture coarse no-op grids, drop only proved no-op geometry
 *   D  water frames loaded through the existing swizzled/CDRAM loader
 *
 * This header is pure C (no GXM/VitaSDK calls) so the same proofs and the
 * software pixel oracle run on the host.  It is included only by files that
 * guard the include with `#if defined(VITA_FILL_CUT) && VITA_FILL_CUT`.
 */

#if !defined(VITA_FILL_CUT) || !VITA_FILL_CUT
#error "fillcut.h included with VITA_FILL_CUT off"
#endif

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "surface_effect.h"   /* surface_vertex, SURFACE_* blend enum */

#ifndef VITA_FILL_CUT_A
#define VITA_FILL_CUT_A 1
#endif
#ifndef VITA_FILL_CUT_B
#define VITA_FILL_CUT_B 1
#endif
/* Off: on the console it dropped no triangle in any dungeon. */
#ifndef VITA_FILL_CUT_C
#define VITA_FILL_CUT_C 0
#endif
#ifndef VITA_FILL_CUT_D
#define VITA_FILL_CUT_D 1
#endif

#define FILLCUT_LARGE_PIXELS 4000u /* C grid threshold; refusals reported above */

enum fillcut_path {
    FILLCUT_PATH_STOCK = 0,
    FILLCUT_PATH_KEEP = 1,
    FILLCUT_PATH_TINT = 2,
    FILLCUT_PATH_TEXTURE = 3,
    FILLCUT_PATH_COUNT = 4
};

enum fillcut_class {
    FILLCUT_CLASS_UNKNOWN = 0,
    FILLCUT_CLASS_STAGE,
    FILLCUT_CLASS_HUD,
    FILLCUT_CLASS_OVERLAY,
    FILLCUT_CLASS_EFFECT,
    FILLCUT_CLASS_SHADOW,
    FILLCUT_CLASS_ACTOR,
    FILLCUT_CLASS_MODEL,
    FILLCUT_CLASS_COUNT
};

enum fillcut_keep_kind {
    FILLCUT_KEEP_NONE = 0,
    FILLCUT_KEEP_LEGACY,   /* OVER/ALPHA_ADD/MASK source alpha 0 no-op */
    FILLCUT_KEEP_STRONG,   /* opaque texture, discard can never fire */
    FILLCUT_KEEP_WEAK      /* keyed-black: zero alpha implies no-op */
};

enum fillcut_refuse {
    FILLCUT_REFUSE_NONE = 0,
    FILLCUT_REFUSE_DISABLED_PART,
    FILLCUT_REFUSE_PROGRAM_MISSING,
    FILLCUT_REFUSE_TARGET_ALPHA,
    FILLCUT_REFUSE_DEPTH_WRITE,
    FILLCUT_REFUSE_TEXTURE_UNPROVEN,
    FILLCUT_REFUSE_BORDER,
    FILLCUT_REFUSE_MIPS,
    FILLCUT_REFUSE_VERTEX_ALPHA,
    FILLCUT_REFUSE_BLEND_NOOP_PROOF,
    FILLCUT_REFUSE_HAZE,
    FILLCUT_REFUSE_BIAS,
    FILLCUT_REFUSE_SCALE_NOT_CONSTANT,
    FILLCUT_REFUSE_NO_GRID,
    FILLCUT_REFUSE_GRID_NOT_SAFE,
    FILLCUT_REFUSE_COUNT
};

enum fillcut_grid_prop {
    FILLCUT_GRID_ALPHA0 = 1u,
    FILLCUT_GRID_RGB0 = 2u,
    FILLCUT_GRID_WHITE = 4u
};

#define FILLCUT_GRID_MAX 16

typedef struct {
    uint32_t width, height;
    uint16_t cx, cy;
    uint8_t flags[FILLCUT_GRID_MAX * FILLCUT_GRID_MAX];
    uint8_t valid;
    uint8_t opaque;
    uint8_t keyed_black;
    uint32_t generation;
} fillcut_texinfo;

typedef struct {
    uint64_t draws, triangles;
    uint64_t keep_draws[SURFACE_PROGRAMS];
    uint64_t keep_triangles[SURFACE_PROGRAMS];
    uint64_t tint_draws, tint_triangles;
    uint64_t texture_draws, texture_triangles;
    uint64_t stock_draws, stock_triangles;
    uint64_t class_draws[FILLCUT_CLASS_COUNT][FILLCUT_PATH_COUNT];
    uint64_t class_triangles[FILLCUT_CLASS_COUNT][FILLCUT_PATH_COUNT];
    uint64_t keep_strong, keep_weak, keep_legacy;
    uint64_t dropped_triangles;
    uint64_t large_draws, large_refused;
    uint64_t refuse[FILLCUT_REFUSE_COUNT];
    uint64_t water_draws, water_stock_draws;
    int water_seen;
    int waterdrawcode;
    int water_path;
    int water_reason;
    float water_alpha;
    float water_scale[3], water_bias[3];
} fillcut_stats;

extern fillcut_stats g_fillcut_stats;

void fillcut_stats_reset(void);
const fillcut_stats *fillcut_stats_get(void);
void fillcut_note_draw(int path, int blend, int cls, uint64_t triangles,
                       int large, int refuse_reason);
void fillcut_note_drop(uint64_t triangles, int cls);
void fillcut_note_water(int path, int waterdrawcode, const float scale[3],
                        const float bias[3], float alpha);
const char *fillcut_refuse_name(int reason);
const char *fillcut_path_name(int path);

/* Once-per-texture grid cache keyed by the GXM data pointer (registration
 * overwrites any stale entry for that pointer, including scene-cache clones
 * which share the immutable pixel block).  Lookup also checks dimensions;
 * a full table or unknown texture returns NULL and the draw is untouched. */
void fillcut_texinfo_cache_reset(void);
void fillcut_texinfo_cache_register(const void *data, const uint8_t *bgra,
                                    uint32_t w, uint32_t h);
void fillcut_texinfo_cache_forget(const void *data);
#if defined(VITA_POST_FAST) && VITA_POST_FAST
extern uint32_t fillcut_texinfo_generation;
#endif
const fillcut_texinfo *fillcut_texinfo_cache_lookup(const void *data,
                                                    uint32_t w, uint32_t h);

/* ---- decoded-pixel proofs ------------------------------------------------ */

static inline int fillcut_pixels_opaque(const uint8_t *bgra, uint32_t w, uint32_t h)
{
    if (!bgra || !w || !h) return 0;
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++)
        if (bgra[4 * i + 3] != 0xffu) return 0;
    return 1;
}

/* Filter-safe "zero alpha implies no-op" texel bound.  Every texel satisfies
 * rgb <= alpha per channel in 8-bit unorm (which includes alpha 0 => rgb 0).
 * With non-negative bilinear/mirror weights and the same per-channel weight
 * and rounding threshold, filtered rgb <= filtered alpha, so a filtered
 * alpha of 0 guarantees filtered RGB 0.  BMP colour-keyed 24-bit pixels are
 * stored as BGRA=0 and every non-key pixel has alpha 255, so 24-bit keyed
 * frames satisfy this; a 32-bit BMP with alpha 0 and colour, or bright
 * texels with low alpha (filtering can round alpha to 0 while RGB rounds
 * up), is refused.  Mip chains are refused separately (box downsample can
 * break the bound). */
static inline int fillcut_pixels_keyed_black(const uint8_t *bgra, uint32_t w, uint32_t h)
{
    if (!bgra || !w || !h) return 0;
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = bgra + 4 * i;
        if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) return 0;
    }
    return 1;
}

/* Union of clamp / repeat / mirror candidates for a one-texel margin index
 * (only used for indices -1 and n at the texture edge). */
static inline int fillcut_margin_candidates(int idx, unsigned n, int out[3])
{
    if (!n) return 0;
    if (idx >= 0 && idx < (int)n) { out[0] = idx; return 1; }
    int k = 0;
    int c = idx < 0 ? 0 : (int)n - 1;
    out[k++] = c;
    int m = idx % (int)n;
    if (m < 0) m += (int)n;
    if (m != c && k < 3) out[k++] = m;
    int alt = 0;
    if (idx < 0) alt = n > 1 ? 1 : 0;
    else alt = n > 1 ? (int)n - 2 : 0;
    if (alt != out[0] && (k < 2 || alt != out[1]) && k < 3) out[k++] = alt;
    return k;
}

static inline void fillcut_texel_flags(const uint8_t *bgra, uint32_t w, uint32_t h,
                                       int x, int y, unsigned *flags)
{
    (void)h;
    const uint8_t *p = bgra + 4u * ((size_t)y * w + (size_t)x);
    unsigned f = *flags;
    if (p[3] != 0) f &= ~(unsigned)FILLCUT_GRID_ALPHA0;
    if (p[0] | p[1] | p[2]) f &= ~(unsigned)FILLCUT_GRID_RGB0;
    if (!(p[0] == 255u && p[1] == 255u && p[2] == 255u))
        f &= ~(unsigned)FILLCUT_GRID_WHITE;
    *flags = f;
}

/* Build the once-per-texture 16x16 (or min(16,w) x min(16,h)) grid from the
 * decoded BGRA source.  Each cell is marked safe only if every texel in the
 * cell AND a one-texel margin on every side satisfies the predicate under
 * every address mapping (clamp, repeat, mirror).  CLAMP_FULL_BORDER is
 * refused at draw time because it can return an arbitrary border colour.
 * Bilinear filtering is thus covered: any uv whose sampled texel footprint
 * falls in the cell sees only safe texels (and repeat/mirror wraps too). */
static inline void fillcut_texinfo_build(fillcut_texinfo *out,
                                         const uint8_t *bgra,
                                         uint32_t w, uint32_t h)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!bgra || !w || !h) return;
    out->width = w;
    out->height = h;
    out->opaque = (uint8_t)fillcut_pixels_opaque(bgra, w, h);
    out->keyed_black = (uint8_t)fillcut_pixels_keyed_black(bgra, w, h);
    out->cx = (uint16_t)(w < FILLCUT_GRID_MAX ? w : FILLCUT_GRID_MAX);
    out->cy = (uint16_t)(h < FILLCUT_GRID_MAX ? h : FILLCUT_GRID_MAX);
    for (uint32_t cy = 0; cy < out->cy; cy++) {
        unsigned y0 = (unsigned)(((uint64_t)cy * h) / out->cy);
        unsigned y1 = (unsigned)(((uint64_t)(cy + 1u) * h) / out->cy);
        if (y1 <= y0) y1 = y0 + 1u;
        for (uint32_t cx = 0; cx < out->cx; cx++) {
            unsigned x0 = (unsigned)(((uint64_t)cx * w) / out->cx);
            unsigned x1 = (unsigned)(((uint64_t)(cx + 1u) * w) / out->cx);
            if (x1 <= x0) x1 = x0 + 1u;
            unsigned flags = FILLCUT_GRID_ALPHA0 | FILLCUT_GRID_RGB0 |
                             FILLCUT_GRID_WHITE;
            for (int ty = (int)y0 - 1; ty <= (int)y1 && flags; ty++) {
                int ys[3];
                int ny = fillcut_margin_candidates(ty, h, ys);
                for (int tx = (int)x0 - 1; tx <= (int)x1 && flags; tx++) {
                    int xs[3];
                    int nx = fillcut_margin_candidates(tx, w, xs);
                    for (int yi = 0; yi < ny && flags; yi++)
                        for (int xi = 0; xi < nx && flags; xi++)
                            fillcut_texel_flags(bgra, w, h, xs[xi], ys[yi],
                                                &flags);
                }
            }
            out->flags[cy * FILLCUT_GRID_MAX + cx] = (uint8_t)flags;
        }
    }
    out->valid = 1;
    out->generation++;
}

/* True when every uv in the axis-aligned box [u0,u1]x[v0,v1] maps only to
 * cells whose complete texel + margin footprint satisfies `prop`.
 * Outside-texture coordinates (repeat/mirror tiling) are conservatively
 * refused.  The box is the convex hull of the triangle/polygon's vertex
 * UVs, so perspective/affine interpolation cannot leave it. */
static inline int fillcut_grid_uv_box_safe(const fillcut_texinfo *ti, int prop,
                                           float u0, float v0,
                                           float u1, float v1)
{
    if (!ti || !ti->valid || !(prop & (int)(FILLCUT_GRID_ALPHA0 |
                                            FILLCUT_GRID_RGB0 |
                                            FILLCUT_GRID_WHITE)))
        return 0;
    if (!isfinite(u0) || !isfinite(v0) || !isfinite(u1) || !isfinite(v1))
        return 0;
    if (u1 < u0) { float t = u0; u0 = u1; u1 = t; }
    if (v1 < v0) { float t = v0; v0 = v1; v1 = t; }
    if (u0 < 0.0f || v0 < 0.0f || u1 > 1.0f || v1 > 1.0f) return 0;
    int x0 = (int)(u0 * ti->cx);
    int x1 = (int)(u1 * ti->cx);
    int y0 = (int)(v0 * ti->cy);
    int y1 = (int)(v1 * ti->cy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= ti->cx) x1 = ti->cx - 1;
    if (y1 >= ti->cy) y1 = ti->cy - 1;
    if (x0 > x1 || y0 > y1) return 0;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
            if (!(ti->flags[y * FILLCUT_GRID_MAX + x] & (unsigned)prop))
                return 0;
    return 1;
}

/* ---- surface vertex proof helpers --------------------------------------- */

static inline int fillcut_vertices_bias_alpha_zero(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    for (int i = 0; i < n; i++)
        if (v[i].bias[3] != 0.0f) return 0;
    return 1;
}

static inline int fillcut_vertices_haze_identity(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    for (int i = 0; i < n; i++) {
        if (v[i].fog[0] != 0.0f || v[i].fog[1] != 0.0f ||
            v[i].fog[2] != 0.0f || v[i].fog[3] != 1.0f) return 0;
    }
    return 1;
}

static inline int fillcut_vertices_bias_zero(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 4; k++)
            if (v[i].bias[k] != 0.0f) return 0;
    return 1;
}

static inline int fillcut_vertices_scale_constant(const surface_vertex *v, int n,
                                                  float out[4])
{
    if (!v || n <= 0) return 0;
    for (int k = 0; k < 4; k++) {
        if (!isfinite(v[0].scale[k])) return 0;
        out[k] = v[0].scale[k];
    }
    for (int i = 1; i < n; i++)
        for (int k = 0; k < 4; k++)
            if (!isfinite(v[i].scale[k]) || v[i].scale[k] != out[k]) return 0;
    return 1;
}

/* All vertex alphas are finite and non-zero AND multiplying the smallest
 * positive unorm8 texel alpha (1/255) still cannot underflow to zero. */
static inline int fillcut_vertices_alpha_nonzero(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    const float min_texel_alpha = 1.0f / 255.0f;
    for (int i = 0; i < n; i++) {
        float a = v[i].scale[3];
        if (!isfinite(a) || a == 0.0f) return 0;
        if (!(a * min_texel_alpha != 0.0f)) return 0;
    }
    return 1;
}

static inline int fillcut_mesh_alpha_nonzero(const uint32_t *diffuse, int n,
                                             int alpha_pass, float factor)
{
    if (!diffuse || n <= 0) return 0;
    const float min_texel_alpha = 1.0f / 255.0f;
    if (alpha_pass == 0 || alpha_pass == 1) {
        for (int i = 0; i < n; i++) {
            unsigned a = diffuse[i] >> 24;
            if (a == 0) return 0;
            float f = (float)a / 255.0f;
            if (!isfinite(f) || !(f * min_texel_alpha != 0.0f)) return 0;
        }
        return 1;
    }
    return isfinite(factor) && factor != 0.0f &&
           factor * min_texel_alpha != 0.0f;
}

/* True when the fragment output RGB at a zero-alpha texel is exactly 0 for
 * every fragment of the draw (sufficient conditions that are preserved by
 * convex interpolation of bias/haze). */
static inline int fillcut_vertices_output_rgb_zero(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    int all_bias_nonpos = 1;
    int all_haze_w_zero = 1;
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 3; k++) {
            if (!isfinite(v[i].bias[k]) || !isfinite(v[i].fog[k]) ||
                !isfinite(v[i].fog[3]) || !isfinite(v[i].scale[k]))
                return 0;
            if (v[i].fog[k] != 0.0f) return 0; /* haze.rgb must be 0 */
            if (v[i].bias[k] > 0.0f) all_bias_nonpos = 0;
        }
        if (v[i].fog[3] != 0.0f) all_haze_w_zero = 0;
    }
    return all_bias_nonpos || all_haze_w_zero;
}

/* True when the fragment output RGB at a zero-alpha texel is exactly white
 * for every fragment of the draw. */
static inline int fillcut_vertices_output_rgb_white(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    int all_identity_bias1 = 1;
    int all_haze_rgb1 = 1;
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 4; k++)
            if (!isfinite(v[i].scale[k]) || !isfinite(v[i].bias[k]) ||
                !isfinite(v[i].fog[k]))
                return 0;
        int id = v[i].fog[0] == 0.0f && v[i].fog[1] == 0.0f &&
                 v[i].fog[2] == 0.0f && v[i].fog[3] == 1.0f &&
                 v[i].bias[0] >= 1.0f && v[i].bias[1] >= 1.0f &&
                 v[i].bias[2] >= 1.0f;
        int hz = v[i].fog[0] == 1.0f && v[i].fog[1] == 1.0f &&
                 v[i].fog[2] == 1.0f && v[i].fog[3] == 0.0f;
        if (!id) all_identity_bias1 = 0;
        if (!hz) all_haze_rgb1 = 0;
    }
    return all_identity_bias1 || all_haze_rgb1;
}

/* Sufficient condition for Part C multiply drops: haze identity, scale 1 and
 * bias >= 0, so a white texel saturates to RGB (1,1,1) through convex
 * interpolation (bias 0 is the common special case). */
static inline int fillcut_vertices_mul_white_all(const surface_vertex *v, int n)
{
    if (!v || n <= 0) return 0;
    for (int i = 0; i < n; i++) {
        if (v[i].fog[0] != 0.0f || v[i].fog[1] != 0.0f ||
            v[i].fog[2] != 0.0f || v[i].fog[3] != 1.0f) return 0;
        for (int k = 0; k < 3; k++)
            if (v[i].scale[k] != 1.0f || !(v[i].bias[k] >= 0.0f) ||
                !isfinite(v[i].bias[k]))
                return 0;
    }
    return 1;
}

typedef struct {
    int opaque;        /* every base texel alpha 255 (sprite flag) */
    int keyed_black;   /* every alpha-0 texel has rgb 0 */
    int has_mips;      /* mipped texture: weak proof refused */
    int border;        /* CLAMP_FULL_BORDER can return border colour */
} fillcut_tex_proof;

typedef struct {
    /* compile-time part enables copied by the caller (runtime 0 when a
     * part is compiled out) and per-blend setup availability masks */
    int part_a, part_b;
    unsigned keep_prog_mask, tint_prog_mask, texture_prog_mask;
    int depth_writes;
    int target_alpha_unused;
    int allow_tint;
    fillcut_tex_proof tex;
    int alpha_nonzero;
    int legacy_alpha_noop; /* all bias.a == 0: OVER/ALPHA_ADD/MASK proof */
    int weak_noop;         /* zero-alpha fragment is a blend no-op */
    int tint_haze_identity;
    int tint_bias_zero;
    int tint_scale_const;
    int tint_const;
    int tint_identity;
    float tint_color[4];
} fillcut_proof;

typedef struct {
    int path;
    int keep_kind;
    int reason;
} fillcut_decision;

static inline int fillcut_is_legacy_blend(int blend)
{
    return blend == SURFACE_OVER || blend == SURFACE_ALPHA_ADD ||
           blend == SURFACE_ALPHA_MASK;
}

/* Legacy proof (existing surface_nodiscard.h): source alpha 0 is a no-op
 * for these factor pairs.  It does not depend on texel RGB. */
static inline int fillcut_weak_blend_noop_vertices(const surface_vertex *v, int n,
                                                    int blend)
{
    if (!v || n <= 0) return 0;
    switch (blend) {
    case SURFACE_OVER:
    case SURFACE_ALPHA_ADD:
    case SURFACE_ALPHA_MASK:
        return fillcut_vertices_bias_alpha_zero(v, n);
    case SURFACE_ADD:
    case SURFACE_INVERSE:
    case SURFACE_ALPHA_INVERSE:
        return fillcut_vertices_output_rgb_zero(v, n);
    case SURFACE_MULTIPLY:
        return fillcut_vertices_output_rgb_white(v, n);
    default:
        return 0;
    }
}

/* Pre-prep weak proof: fog off gives identity haze; mode 1/2 with no
 * table/mover override gives zero bias RGB for every vertex. */
static inline int fillcut_prep_weak_noop(int blend, int fog_enabled, int mode,
                                         int table_factor, int mover_flash)
{
    if (fog_enabled) return 0;
    if (table_factor || mover_flash) return 0;
    if (blend == SURFACE_OVER || blend == SURFACE_ALPHA_ADD ||
        blend == SURFACE_ALPHA_MASK)
        return 1; /* legacy proof, bias.a is always 0 in surface_prep */
    if (blend == SURFACE_ADD || blend == SURFACE_INVERSE ||
        blend == SURFACE_ALPHA_INVERSE)
        return mode == 1 || mode == 2; /* surface_channel leaves bias 0 */
    return 0; /* SURFACE_MULTIPLY needs output (1,1,1) */
}

static inline void fillcut_proof_from_surface(fillcut_proof *p,
                                              const fillcut_tex_proof *tex,
                                              const surface_vertex *v, int n,
                                              int blend, int depth_writes,
                                              unsigned keep_mask,
                                              unsigned tint_mask,
                                              unsigned texture_mask,
                                              int allow_tint)
{
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->part_a = VITA_FILL_CUT_A ? 1 : 0;
    p->part_b = VITA_FILL_CUT_B ? 1 : 0;
    p->keep_prog_mask = keep_mask;
    p->tint_prog_mask = tint_mask;
    p->texture_prog_mask = texture_mask;
    p->depth_writes = depth_writes != 0;
    p->target_alpha_unused = 1;
    p->allow_tint = allow_tint != 0;
    if (tex) p->tex = *tex;
    p->alpha_nonzero = fillcut_vertices_alpha_nonzero(v, n);
    p->legacy_alpha_noop = fillcut_vertices_bias_alpha_zero(v, n);
    p->weak_noop = fillcut_weak_blend_noop_vertices(v, n, blend);
    p->tint_haze_identity = fillcut_vertices_haze_identity(v, n);
    p->tint_bias_zero = fillcut_vertices_bias_zero(v, n);
    p->tint_scale_const = fillcut_vertices_scale_constant(v, n, p->tint_color);
    p->tint_const = p->tint_haze_identity && p->tint_bias_zero &&
                    p->tint_scale_const;
    p->tint_identity = p->tint_const &&
                       p->tint_color[0] == 1.0f &&
                       p->tint_color[1] == 1.0f &&
                       p->tint_color[2] == 1.0f &&
                       p->tint_color[3] == 1.0f;
}

/* Shared refusal classifier for a path that needs texture/alpha proof. */
static inline int fillcut_texture_refusal(const fillcut_proof *p, int blend,
                                          int require_depth_off,
                                          int *strong_ok, int *weak_ok)
{
    (void)blend;
    int strong = p->tex.opaque && !p->tex.border && p->alpha_nonzero;
    int weak = p->tex.keyed_black && !p->tex.border && !p->tex.has_mips &&
               p->alpha_nonzero && p->weak_noop;
    if (strong_ok) *strong_ok = strong;
    if (weak_ok) *weak_ok = weak;
    if (require_depth_off && p->depth_writes && (strong || weak))
        return FILLCUT_REFUSE_DEPTH_WRITE;
    if (p->tex.border) return FILLCUT_REFUSE_BORDER;
    if (strong) return FILLCUT_REFUSE_NONE;
    if (weak) return FILLCUT_REFUSE_NONE;
    if (!p->alpha_nonzero) return FILLCUT_REFUSE_VERTEX_ALPHA;
    if (p->tex.keyed_black && p->tex.has_mips) return FILLCUT_REFUSE_MIPS;
    if (!p->tex.opaque && !p->tex.keyed_black)
        return FILLCUT_REFUSE_TEXTURE_UNPROVEN;
    if (p->tex.keyed_black && !p->alpha_nonzero)
        return FILLCUT_REFUSE_VERTEX_ALPHA;
    return FILLCUT_REFUSE_BLEND_NOOP_PROOF;
}

static inline fillcut_decision fillcut_decide(const fillcut_proof *p, int blend)
{
    fillcut_decision d = {.path = FILLCUT_PATH_STOCK,
                          .keep_kind = FILLCUT_KEEP_NONE,
                          .reason = FILLCUT_REFUSE_NONE};
    if (!p || blend < 0 || blend >= SURFACE_PROGRAMS) {
        d.reason = FILLCUT_REFUSE_PROGRAM_MISSING;
        return d;
    }
    if (!p->target_alpha_unused) {
        d.reason = FILLCUT_REFUSE_TARGET_ALPHA;
        return d;
    }

    int reason_best = FILLCUT_REFUSE_DISABLED_PART;
    int any = 0;

    /* Part B first: texture_f/tint_f is cheaper than the general surface
     * program when its stricter constant-draw conditions hold. */
    if (VITA_FILL_CUT_B && p->part_b && p->allow_tint) {
        any = 1;
        int prog_ok = p->tint_identity
            ? (p->texture_prog_mask & (1u << blend))
            : (p->tint_prog_mask & (1u << blend));
        if (!prog_ok) {
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART)
                reason_best = FILLCUT_REFUSE_PROGRAM_MISSING;
        } else if (!p->tint_const) {
            /* distinguish haze/bias/scale for refusal telemetry */
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART) {
                if (!p->tint_haze_identity)
                    reason_best = FILLCUT_REFUSE_HAZE;
                else if (!p->tint_bias_zero)
                    reason_best = FILLCUT_REFUSE_BIAS;
                else
                    reason_best = FILLCUT_REFUSE_SCALE_NOT_CONSTANT;
            }
        } else {
            int strong = 0, weak = 0;
            int ref = fillcut_texture_refusal(p, blend, 0, &strong, &weak);
            /* Strong proof means discard never fires: safe even with depth
             * writes on.  Weak proof needs no depth writes. */
            int legacy = fillcut_is_legacy_blend(blend) &&
                         p->legacy_alpha_noop && !p->depth_writes;
            /* OVER/ALPHA_ADD/ALPHA_MASK: source alpha 0 leaves RGB unchanged
             * for any texel colour, the same proof as the keep program. */
            int ok = strong || (weak && !p->depth_writes) || legacy;
            if (ok) {
                d.path = p->tint_identity ? FILLCUT_PATH_TEXTURE
                                          : FILLCUT_PATH_TINT;
                d.reason = FILLCUT_REFUSE_NONE;
                return d;
            }
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART) {
                if (weak && p->depth_writes)
                    reason_best = FILLCUT_REFUSE_DEPTH_WRITE;
                else if (ref == FILLCUT_REFUSE_NONE)
                    reason_best = FILLCUT_REFUSE_BLEND_NOOP_PROOF;
                else
                    reason_best = ref;
            }
            (void)ref;
        }
    }

    /* Part A: no-discard keep programs for every blend, only with depth
     * writes off and a proof that keeps destination RGB identical. */
    if (VITA_FILL_CUT_A && p->part_a) {
        any = 1;
        int prog_ok = (p->keep_prog_mask & (1u << blend)) != 0;
        if (!prog_ok) {
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART)
                reason_best = FILLCUT_REFUSE_PROGRAM_MISSING;
        } else if (p->depth_writes) {
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART) {
                int strong = p->tex.opaque && !p->tex.border && p->alpha_nonzero;
                int weak = p->tex.keyed_black && !p->tex.border &&
                           !p->tex.has_mips && p->alpha_nonzero && p->weak_noop;
                reason_best = (strong || weak || (fillcut_is_legacy_blend(blend) &&
                                                  p->legacy_alpha_noop))
                    ? FILLCUT_REFUSE_DEPTH_WRITE : FILLCUT_REFUSE_TEXTURE_UNPROVEN;
            }
        } else if (fillcut_is_legacy_blend(blend) && p->legacy_alpha_noop) {
            d.path = FILLCUT_PATH_KEEP;
            d.keep_kind = FILLCUT_KEEP_LEGACY;
            d.reason = FILLCUT_REFUSE_NONE;
            return d;
        } else if (p->tex.opaque && !p->tex.border && p->alpha_nonzero) {
            d.path = FILLCUT_PATH_KEEP;
            d.keep_kind = FILLCUT_KEEP_STRONG;
            d.reason = FILLCUT_REFUSE_NONE;
            return d;
        } else if (p->tex.keyed_black && !p->tex.border &&
                   !p->tex.has_mips && p->alpha_nonzero && p->weak_noop) {
            d.path = FILLCUT_PATH_KEEP;
            d.keep_kind = FILLCUT_KEEP_WEAK;
            d.reason = FILLCUT_REFUSE_NONE;
            return d;
        } else {
            int strong = 0, weak = 0;
            int ref = fillcut_texture_refusal(p, blend, 0, &strong, &weak);
            if (reason_best == FILLCUT_REFUSE_DISABLED_PART) {
                if (ref == FILLCUT_REFUSE_NONE)
                    reason_best = !p->alpha_nonzero ? FILLCUT_REFUSE_VERTEX_ALPHA
                                                    : FILLCUT_REFUSE_BLEND_NOOP_PROOF;
                else
                    reason_best = ref;
            }
        }
    }

    if (!any) d.reason = FILLCUT_REFUSE_DISABLED_PART;
    else if (reason_best == FILLCUT_REFUSE_DISABLED_PART)
        d.reason = FILLCUT_REFUSE_BLEND_NOOP_PROOF;
    else d.reason = reason_best;
    return d;
}

/* Detailed refusal reason for a non-qualifying tint draw (for telemetry). */
static inline int fillcut_tint_refusal_reason(const surface_vertex *v, int n,
                                              int blend, const fillcut_proof *p)
{
    (void)blend;
    if (!v || !p) return FILLCUT_REFUSE_TEXTURE_UNPROVEN;
    if (!fillcut_vertices_haze_identity(v, n)) return FILLCUT_REFUSE_HAZE;
    if (!fillcut_vertices_bias_zero(v, n)) return FILLCUT_REFUSE_BIAS;
    float tmp[4];
    if (!fillcut_vertices_scale_constant(v, n, tmp))
        return FILLCUT_REFUSE_SCALE_NOT_CONSTANT;
    return FILLCUT_REFUSE_TEXTURE_UNPROVEN;
}

/* ---- Part C draw-time no-op predicate ----------------------------------- */

/* Which conservative texture predicate is a no-op for this blend draw. */
static inline int fillcut_draw_noop_prop(const surface_vertex *v, int n,
                                         int blend)
{
    if (!v || n <= 0) return 0;
    switch (blend) {
    case SURFACE_OVER:
    case SURFACE_ALPHA_MASK:
    case SURFACE_ALPHA_ADD:
        if (fillcut_vertices_bias_alpha_zero(v, n)) return FILLCUT_GRID_ALPHA0;
        if (blend == SURFACE_ALPHA_ADD &&
            fillcut_vertices_output_rgb_zero(v, n))
            return FILLCUT_GRID_RGB0;
        return 0;
    case SURFACE_ADD:
    case SURFACE_INVERSE:
    case SURFACE_ALPHA_INVERSE:
        return fillcut_vertices_output_rgb_zero(v, n) ? FILLCUT_GRID_RGB0 : 0;
    case SURFACE_MULTIPLY:
        return fillcut_vertices_mul_white_all(v, n) ? FILLCUT_GRID_WHITE : 0;
    default:
        return 0;
    }
}

static inline int fillcut_surface_triangle_grid_safe(const fillcut_texinfo *ti,
                                                      int prop,
                                                      const surface_vertex *a,
                                                      const surface_vertex *b,
                                                      const surface_vertex *c)
{
    if (!ti || !prop) return 0;
    float u0 = a->uv[0], u1 = a->uv[0];
    float v0 = a->uv[1], v1 = a->uv[1];
#define FILLCUT_MINMAX(uv, vv) do { \
    if ((uv) < u0) u0 = (uv); if ((uv) > u1) u1 = (uv); \
    if ((vv) < v0) v0 = (vv); if ((vv) > v1) v1 = (vv); \
} while (0)
    FILLCUT_MINMAX(b->uv[0], b->uv[1]);
    FILLCUT_MINMAX(c->uv[0], c->uv[1]);
#undef FILLCUT_MINMAX
    return fillcut_grid_uv_box_safe(ti, prop, u0, v0, u1, v1);
}

/* Filter a triangle-list surface vertex array in place.  Drops only whole
 * triangles whose complete UV box is safe; surviving vertices keep their
 * exact order/bytes (linear indices remain valid after compaction). */
static inline unsigned fillcut_filter_triangles(surface_vertex *v, unsigned count,
                                                int blend, const fillcut_texinfo *ti,
                                                unsigned *dropped_out)
{
    if (!v || count < 3 || !ti || !ti->valid) return count;
    int prop = fillcut_draw_noop_prop(v, (int)count, blend);
    if (!prop) return count;
    unsigned out = 0;
    unsigned dropped = 0;
    for (unsigned g = 0; g + 2u < count; g += 3u) {
        if (fillcut_surface_triangle_grid_safe(ti, prop, &v[g], &v[g+1u],
                                               &v[g+2u])) {
            dropped++;
            continue;
        }
        if (out != g) {
            v[out] = v[g];
            v[out + 1u] = v[g + 1u];
            v[out + 2u] = v[g + 2u];
        }
        out += 3u;
    }
    if (dropped_out) *dropped_out += dropped;
    return out;
}

/* True when one fx/DrawPrimitiveUP triangle (given its three surface
 * vertices) is a proved no-op for the coarse grid + blend. */
static inline int fillcut_surface_tri_drop(const surface_vertex *v,
                                           unsigned ia, unsigned ib, unsigned ic,
                                           int blend, const fillcut_texinfo *ti,
                                           int draw_prop)
{
    if (!ti || !ti->valid || !draw_prop) return 0;
    (void)blend;
    return fillcut_surface_triangle_grid_safe(ti, draw_prop, &v[ia], &v[ib],
                                              &v[ic]);
}
