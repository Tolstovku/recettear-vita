/*
 * gpu_late_cut.h — VITA_GPU_LATE_CUT: exact late-fill cuts.
 *
 * The helpers here only ever remove GPU work whose fragment output is
 * provably identical (RGB) for every possible texel of the bound texture:
 *
 *  - triangles/quads completely outside the active region-clip rectangle
 *    (or the native 960x544 viewport when no region clip is active);
 *  - zero-area triangles and zero-width/height quads;
 *  - triangles whose three vertices all multiply the texture contribution
 *    to zero (or a constant blend no-op) for the active surface blend mode:
 *      vertex alpha == 0 (scale.a == 0, bias.a == 0):
 *          shipped surface_f programs discard every fragment, and the
 *          qualifying no-discard programs exist only for OVER/ALPHA_ADD/
 *          ALPHA_MASK where source alpha 0 leaves destination RGB unchanged;
 *      SURFACE_ADD: scale.rgb == 0 && bias.rgb == 0 -> dst + 0 == dst
 *      SURFACE_INVERSE / SURFACE_ALPHA_INVERSE:
 *          scale.rgb == 0 && bias.rgb == 0 -> dst * (1 - 0) == dst
 *      SURFACE_MULTIPLY:
 *          scale.rgb == 0 && bias.rgb == 1 -> dst * 1 == dst
 *    The GXM surface programs write alpha = saturate(texel.a * scale.a)
 *    with alphaSrc=ONE/alphaDst=ZERO, but every render target consumer in
 *    this project either displays RGB or samples captures as X8 (opaque_view
 *    in backdrop.c), so alpha is never read.  The pixel oracle therefore
 *    compares RGB values and explicitly checks the X8 consumer contract.
 *  - the redundant full-screen "prior frame" draw in backdrop.c's
 *    vita_fx_end() when the immediately following opaque capture draw covers
 *    the same 960x544 target with alpha 255;
 *  - stage overlay (water/hikari, object pass 2) submeshes with alpha 0 and
 *    a blend mode where alpha 0 is an exact no-op;
 *  - the region-clip state is tracked at each vita2d_set_region_clip site so
 *    draw_ui can drop fully clipped quads without changing surviving quads.
 */
#ifndef OPENRECET_VITA_GPU_LATE_CUT_H
#define OPENRECET_VITA_GPU_LATE_CUT_H

#include <stdint.h>
#include "surface_math.h"
#include "surface_effect.h"

typedef struct {
    int enabled;                 /* 0 = no region clip (native viewport) */
    unsigned xmin, ymin, xmax, ymax; /* inclusive native pixel bounds */
} glc_clip;

typedef struct {
    uint64_t ui_triangles_in, ui_triangles_out;
    uint64_t ui_strip_draws_in, ui_strip_draws_out;
    uint64_t fx_triangles_in, fx_triangles_out;
    uint64_t fx_draws_in, fx_draws_out;
    uint64_t stage_overlay_skips;
    uint64_t backdrop_prior_skips;
    uint64_t zero_quads;
} glc_stats;

extern glc_stats g_glc_stats;

void glc_stats_reset(void);
const glc_stats *glc_stats_get(void);
void glc_note_region_clip(int enabled, unsigned xmin, unsigned ymin,
                          unsigned xmax, unsigned ymax);
glc_clip glc_clip_current(void);
void glc_note_zero_quad(void);
void glc_note_backdrop_prior_skip(void);
void glc_note_stage_overlay_skip(void);

#define GLC_NATIVE_W 960u
#define GLC_NATIVE_H 544u

static inline int glc_clip_make(glc_clip *c, int enabled,
                                unsigned xmin, unsigned ymin,
                                unsigned xmax, unsigned ymax)
{
    if (!c) return 0;
    if (!enabled) {
        c->enabled = 0;
        c->xmin = 0; c->ymin = 0;
        c->xmax = GLC_NATIVE_W - 1u;
        c->ymax = GLC_NATIVE_H - 1u;
        return 0;
    }
    if (xmax >= GLC_NATIVE_W) xmax = GLC_NATIVE_W - 1u;
    if (ymax >= GLC_NATIVE_H) ymax = GLC_NATIVE_H - 1u;
    if (xmin > xmax || ymin > ymax) return -1;
    c->enabled = 1;
    c->xmin = xmin; c->ymin = ymin;
    c->xmax = xmax; c->ymax = ymax;
    return 1;
}

/* Conservative visibility test in continuous native pixel coordinates.
 * A fragment can only survive the inclusive pixel scissor if its triangle
 * bounding box overlaps [xmin, xmax+1) x [ymin, ymax+1).  Touching the
 * boundary exactly (x1 == xmin) cannot cover any allowed pixel centre, so
 * a fully-outside bounding box is exactly no fragments. */
static inline int glc_bbox_visible(glc_clip c,
                                   float x0, float y0, float x1, float y1)
{
    if (!(x1 > (float)c.xmin)) return 0;
    if (!(x0 < (float)(c.xmax + 1u))) return 0;
    if (!(y1 > (float)c.ymin)) return 0;
    if (!(y0 < (float)(c.ymax + 1u))) return 0;
    return 1;
}

/* Native top-left pixel coordinates of a draw_ui surface vertex. */
static inline void glc_ui_vertex_native(const surface_vertex *v,
                                        float *x, float *y)
{
    float w = v->p[3];
    if (w == 0.0f) w = 1.0f;
    float nx = v->p[0] / w;
    float ny = v->p[1] / w;
    *x = (nx * 0.5f + 0.5f) * (float)GLC_NATIVE_W;
    *y = (0.5f - ny * 0.5f) * (float)GLC_NATIVE_H;
}

static inline int glc_rgb_zero(const float rgb[3])
{
    return rgb[0] == 0.0f && rgb[1] == 0.0f && rgb[2] == 0.0f;
}

static inline int glc_rgb_one(const float rgb[3])
{
    return rgb[0] == 1.0f && rgb[1] == 1.0f && rgb[2] == 1.0f;
}

/* True when a vertex provably contributes nothing to the destination RGB
 * under the given surface blend program for every possible texel. */
static inline int glc_vertex_noop_rgb(int blend,
                                      const float scale[4],
                                      const float bias[4])
{
    /* Shipped surface fragment programs discard when texel.a * scale.a == 0
     * (scale.a == 0 discards every fragment for any blend).  The only
     * no-discard variants exist for OVER/ALPHA_ADD/ALPHA_MASK, where
     * source alpha 0 also leaves destination RGB unchanged. */
    if (scale[3] == 0.0f && bias[3] == 0.0f) return 1;
    switch (blend) {
    case SURFACE_OVER:
    case SURFACE_ALPHA_ADD:
    case SURFACE_ALPHA_MASK:
        return 0;
    case SURFACE_ADD:
        return glc_rgb_zero(scale) && glc_rgb_zero(bias);
    case SURFACE_INVERSE:
    case SURFACE_ALPHA_INVERSE:
        return glc_rgb_zero(scale) && glc_rgb_zero(bias);
    case SURFACE_MULTIPLY:
        return glc_rgb_zero(scale) && glc_rgb_one(bias);
    default:
        return 0;
    }
}

static inline int glc_triangle_noop_rgb(int blend,
                                        const surface_vertex *a,
                                        const surface_vertex *b,
                                        const surface_vertex *c)
{
    return glc_vertex_noop_rgb(blend, a->scale, a->bias) &&
           glc_vertex_noop_rgb(blend, b->scale, b->bias) &&
           glc_vertex_noop_rgb(blend, c->scale, c->bias);
}

/* backdrop.c vita_fx_end(): the prior full-screen draw is completely
 * overwritten by the immediately following opaque 255-alpha full-screen
 * capture draw (X8 opaque view, same 960x544 target). */
static inline int glc_backdrop_prior_redundant(int have_prior,
                                               int capture_alpha)
{
    return have_prior && capture_alpha == 255;
}

/* draw_surface(): overlay water/hikari/object pass alpha 0. */
static inline int glc_stage_overlay_alpha_noop(float alpha)
{
    return alpha == 0.0f;
}

/* Collapse perpendicular zero-area triangles in native pixel space. */
static inline int glc_triangle_zero_area(const surface_vertex *a,
                                         const surface_vertex *b,
                                         const surface_vertex *c)
{
    float ax, ay, bx, by, cx, cy;
    glc_ui_vertex_native(a, &ax, &ay);
    glc_ui_vertex_native(b, &bx, &by);
    glc_ui_vertex_native(c, &cx, &cy);
    double cross = ((double)bx - (double)ax) * ((double)cy - (double)ay) -
                   ((double)by - (double)ay) * ((double)cx - (double)ax);
    return cross == 0.0;
}

/* Exact per-triangle keep predicate and stats for a triangle list. */
static inline int glc_surface_triangle_keep(const surface_vertex *a,
                                            const surface_vertex *b,
                                            const surface_vertex *c,
                                            int blend, glc_clip clip)
{
    g_glc_stats.ui_triangles_in++;
    float ax, ay, bx, by, cx, cy;
    glc_ui_vertex_native(a, &ax, &ay);
    glc_ui_vertex_native(b, &bx, &by);
    glc_ui_vertex_native(c, &cx, &cy);
    float x0 = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    float x1 = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    float y0 = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    float y1 = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    if (!glc_bbox_visible(clip, x0, y0, x1, y1)) return 0;
    if (glc_triangle_noop_rgb(blend, a, b, c)) return 0;
    if (glc_triangle_zero_area(a, b, c)) return 0;
    g_glc_stats.ui_triangles_out++;
    return 1;
}

/* Whole-strip keep predicate and stats (caller has count >= 3 and already
 * computed the strip bounding box and all-noop flag). */
static inline int glc_surface_strip_keep(float x0, float y0,
                                         float x1, float y1,
                                         int all_noop, glc_clip clip)
{
    g_glc_stats.ui_strip_draws_in++;
    if (!glc_bbox_visible(clip, x0, y0, x1, y1) || all_noop)
        return 0;
    g_glc_stats.ui_strip_draws_out++;
    return 1;
}

/* In-place filter for a cached draw_ui surface vertex list.  For triangle
 * lists (is_strip == 0) each triangle is kept or dropped independently and
 * the surviving triangles keep their order, vertices and exact bytes.  For
 * strips only the whole strip can be dropped (topology is preserved). */
static inline unsigned glc_filter_surface_list(surface_vertex *v,
                                               unsigned count,
                                               int is_strip,
                                               int blend,
                                               glc_clip clip)
{
    if (!v || !count) return 0;
    if (is_strip) {
        if (count < 3) return count;
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        int all_noop = 1;
        for (unsigned i = 0; i < count; i++) {
            float x, y;
            glc_ui_vertex_native(&v[i], &x, &y);
            if (x < x0) x0 = x; if (x > x1) x1 = x;
            if (y < y0) y0 = y; if (y > y1) y1 = y;
            if (!glc_vertex_noop_rgb(blend, v[i].scale, v[i].bias))
                all_noop = 0;
        }
        if (!glc_surface_strip_keep(x0, y0, x1, y1, all_noop, clip))
            return 0;
        return count;
    }
    unsigned groups = count / 3u;
    unsigned out = 0;
    for (unsigned g = 0; g < groups; g++) {
        surface_vertex *a = &v[3u * g];
        surface_vertex *b = a + 1;
        surface_vertex *c = a + 2;
        if (!glc_surface_triangle_keep(a, b, c, blend, clip)) continue;
        if (out != 3u * g) {
            v[out] = *a;
            v[out + 1u] = *b;
            v[out + 2u] = *c;
        }
        out += 3u;
    }
    return out;
}

/* Cached-source -> mapped-destination emission used by draw_ui.  Filtering
 * reads only the cached source list and each surviving vertex is written to
 * dst once, sequentially, with the exact bytes of the in-place filter's
 * surviving prefix.  dst bytes beyond the returned count are never touched. */
static inline unsigned glc_filter_surface_emit(surface_vertex *dst,
                                               const surface_vertex *src,
                                               unsigned count,
                                               int is_strip,
                                               int blend,
                                               glc_clip clip)
{
    if (!dst || !src || !count) return 0;
    if (is_strip) {
        if (count < 3) {
            for (unsigned i = 0; i < count; i++) dst[i] = src[i];
            return count;
        }
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        int all_noop = 1;
        for (unsigned i = 0; i < count; i++) {
            float x, y;
            glc_ui_vertex_native(&src[i], &x, &y);
            if (x < x0) x0 = x; if (x > x1) x1 = x;
            if (y < y0) y0 = y; if (y > y1) y1 = y;
            if (!glc_vertex_noop_rgb(blend, src[i].scale, src[i].bias))
                all_noop = 0;
        }
        if (!glc_surface_strip_keep(x0, y0, x1, y1, all_noop, clip))
            return 0;
        for (unsigned i = 0; i < count; i++) dst[i] = src[i];
        return count;
    }
    unsigned groups = count / 3u;
    unsigned out = 0;
    for (unsigned g = 0; g < groups; g++) {
        const surface_vertex *a = &src[3u * g];
        const surface_vertex *b = a + 1;
        const surface_vertex *c = a + 2;
        if (!glc_surface_triangle_keep(a, b, c, blend, clip)) continue;
        dst[out] = *a;
        dst[out + 1u] = *b;
        dst[out + 2u] = *c;
        out += 3u;
    }
    return out;
}

/* Raw DrawPrimitiveUP (fx_vertex) per-vertex no-op test using the exact
 * production effect_color() conversion. */
static inline int glc_fx_vertex_noop_rgb(int blend, uint32_t argb, int color_op)
{
    surface_vertex s = {0};
    if (effect_color(&s, argb, color_op) < 0) return 0;
    return glc_vertex_noop_rgb(blend, s.scale, s.bias);
}

#endif /* OPENRECET_VITA_GPU_LATE_CUT_H */
