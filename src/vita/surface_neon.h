#pragma once
/* VITA_PREP_NEON: ARMv7-NEON per-vertex kernels for surface_prep.h,
 * surface_gpu.h and room.c's outside_screen().  The scalar functions in
 * surface_prep.h remain the reference; every lane uses the same operation
 * order (no FMA, no reciprocal estimates).  Divides/square roots stay in
 * scalar VFP because ARMv7 NEON has no vdiv/vsqrt.  Output is written
 * directly in 16-byte stores, in increasing address order, without ever
 * reading the destination (which may be uncached write-combined memory).
 */

#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#include "surface_prep.h"
#include "surface_math.h"
#include "stage_light.h"
#include "surface_effect.h"
#include "scene1_chr_sprite.h"

/* Correctly rounded (float)u / 255.f for every uint8_t u.  A multiply by
 * 1.f/255.f differs by one ulp for 126 of the 256 values, so it is not
 * used.  All 256 values were checked. */
#define SURFACE_NEON_S255(n) ((float)(n) / 255.f)
#define SURFACE_NEON_B8(n) \
    SURFACE_NEON_S255(n), SURFACE_NEON_S255((n)+1), \
    SURFACE_NEON_S255((n)+2), SURFACE_NEON_S255((n)+3), \
    SURFACE_NEON_S255((n)+4), SURFACE_NEON_S255((n)+5), \
    SURFACE_NEON_S255((n)+6), SURFACE_NEON_S255((n)+7)
static const float surface_neon_byte_over_255[256] = {
    SURFACE_NEON_B8(0),   SURFACE_NEON_B8(8),   SURFACE_NEON_B8(16),
    SURFACE_NEON_B8(24),  SURFACE_NEON_B8(32),  SURFACE_NEON_B8(40),
    SURFACE_NEON_B8(48),  SURFACE_NEON_B8(56),  SURFACE_NEON_B8(64),
    SURFACE_NEON_B8(72),  SURFACE_NEON_B8(80),  SURFACE_NEON_B8(88),
    SURFACE_NEON_B8(96),  SURFACE_NEON_B8(104), SURFACE_NEON_B8(112),
    SURFACE_NEON_B8(120), SURFACE_NEON_B8(128), SURFACE_NEON_B8(136),
    SURFACE_NEON_B8(144), SURFACE_NEON_B8(152), SURFACE_NEON_B8(160),
    SURFACE_NEON_B8(168), SURFACE_NEON_B8(176), SURFACE_NEON_B8(184),
    SURFACE_NEON_B8(192), SURFACE_NEON_B8(200), SURFACE_NEON_B8(208),
    SURFACE_NEON_B8(216), SURFACE_NEON_B8(224), SURFACE_NEON_B8(232),
    SURFACE_NEON_B8(240), SURFACE_NEON_B8(248),
};
#undef SURFACE_NEON_B8
#undef SURFACE_NEON_S255

/* Same bits as surface_max0/surface_clamp01, including NaN -> +0 and
 * -0 -> -0 (the inline variant and newlib fmaxf/fminf).  With
 * VITA_INLINE_CLAMP off the actual scalar variant is called lane by lane
 * so host/console libm differences for signed zero are preserved too. */
static inline float32x4_t surface_neon_max0_f32(float32x4_t x)
{
#ifdef VITA_INLINE_CLAMP
    float32x4_t z = vdupq_n_f32(0.f);
    return vbslq_f32(vcgeq_f32(x, z), x, z);
#else
    float32x4_t r = vdupq_n_f32(0.f);
    r = vsetq_lane_f32(surface_max0(vgetq_lane_f32(x, 0)), r, 0);
    r = vsetq_lane_f32(surface_max0(vgetq_lane_f32(x, 1)), r, 1);
    r = vsetq_lane_f32(surface_max0(vgetq_lane_f32(x, 2)), r, 2);
    r = vsetq_lane_f32(surface_max0(vgetq_lane_f32(x, 3)), r, 3);
    return r;
#endif
}

static inline float32x4_t surface_neon_clamp01_f32(float32x4_t x)
{
#ifdef VITA_INLINE_CLAMP
    float32x4_t z = vdupq_n_f32(0.f);
    float32x4_t o = vdupq_n_f32(1.f);
    float32x4_t m = vbslq_f32(vcgeq_f32(x, z), x, z);
    return vbslq_f32(vcgtq_f32(m, o), o, m);
#else
    float32x4_t r = vdupq_n_f32(0.f);
    r = vsetq_lane_f32(surface_clamp01(vgetq_lane_f32(x, 0)), r, 0);
    r = vsetq_lane_f32(surface_clamp01(vgetq_lane_f32(x, 1)), r, 1);
    r = vsetq_lane_f32(surface_clamp01(vgetq_lane_f32(x, 2)), r, 2);
    r = vsetq_lane_f32(surface_clamp01(vgetq_lane_f32(x, 3)), r, 3);
    return r;
#endif
}

static inline float32x4_t surface_neon_load3(const float *p)
{
    float32x4_t v = vdupq_n_f32(0.f);
    v = vsetq_lane_f32(p[0], v, 0);
    v = vsetq_lane_f32(p[1], v, 1);
    v = vsetq_lane_f32(p[2], v, 2);
    return v;
}

/* Per-draw colour constants, hoisted out of the vertex loop. */
typedef struct {
    int table_factor;
    int norm_mode;
    float table_diffuse;
    int lit;
    float inv;
    float32x4_t world0, world1, world2;
    float32x4_t ambient, diffuse, direction, emission;
} surface_neon_color_ctx;

static inline void surface_neon_color_ctx_init(surface_neon_color_ctx *c,
                                               const surface_prep_in *in)
{
    c->table_factor = in->table_factor != 0;
    c->table_diffuse = c->table_factor ? in->table_factor / 255.f : 0.f;
    if (!c->table_factor) {
        int m = in->mover_flash ? 3 : in->mode;
        c->norm_mode = ((m % 7) + 7) % 7;
    } else {
        c->norm_mode = 4;
    }
    c->lit = in->light != NULL;
    c->inv = in->inv;
    c->emission = surface_neon_load3(in->emission);
    if (c->lit) {
        c->world0 = surface_neon_load3(in->world + 0);
        c->world1 = surface_neon_load3(in->world + 4);
        c->world2 = surface_neon_load3(in->world + 8);
        c->ambient = surface_neon_load3(in->light->ambient);
        c->diffuse = surface_neon_load3(in->light->diffuse);
        c->direction = surface_neon_load3(in->light->direction);
    } else {
        c->world0 = c->world1 = c->world2 = vdupq_n_f32(0.f);
        c->ambient = c->diffuse = c->direction = vdupq_n_f32(0.f);
    }
}

static inline float32x4_t surface_neon_channels(uint32_t diffuse)
{
    float32x4_t c = vdupq_n_f32(0.f);
    c = vsetq_lane_f32(surface_neon_byte_over_255[(diffuse >> 16) & 255u], c, 0);
    c = vsetq_lane_f32(surface_neon_byte_over_255[(diffuse >> 8) & 255u], c, 1);
    c = vsetq_lane_f32(surface_neon_byte_over_255[diffuse & 255u], c, 2);
    return c;
}

static inline float surface_neon_stage_alpha(int pass, uint32_t diffuse, float factor)
{
    return pass == 0 || pass == 1 ? surface_neon_byte_over_255[diffuse >> 24] : factor;
}

static inline void surface_neon_mode(int mode, float32x4_t rgb,
                                     float32x4_t *scale, float32x4_t *bias)
{
    switch (mode) {
    case 0:
        *scale = vdupq_n_f32(0.f); *bias = rgb; break;
    case 1:
        *scale = rgb; *bias = vdupq_n_f32(0.f); break;
    case 2:
        *scale = vmulq_f32(vdupq_n_f32(2.f), rgb);
        *bias = vdupq_n_f32(0.f); break;
    case 3:
        *scale = vdupq_n_f32(1.f); *bias = rgb; break;
    case 4:
        *scale = vdupq_n_f32(1.f);
        *bias = vsubq_f32(rgb, vdupq_n_f32(0.5f)); break;
    case 5:
        *scale = vdupq_n_f32(-1.f); *bias = rgb; break;
    default:
        *scale = vsubq_f32(vdupq_n_f32(1.f), rgb);
        *bias = rgb; break;
    }
}

/* normals_nz_diff holds nx,ny,nz in lanes 0..2 (as loaded from &v->nx). */
static inline void surface_neon_color_apply(const surface_neon_color_ctx *c,
                                            uint32_t diffuse, float32x4_t normals_nz_diff,
                                            float32x4_t *scale, float32x4_t *bias)
{
    if (c->table_factor) {
        float b = c->table_diffuse - 0.5f;
        *scale = vdupq_n_f32(1.f);
        *bias = vdupq_n_f32(b);
        return;
    }
    float32x4_t rgb;
    if (c->lit) {
        float32x4_t nx = vdupq_lane_f32(vget_low_f32(normals_nz_diff), 0);
        float32x4_t ny = vdupq_lane_f32(vget_low_f32(normals_nz_diff), 1);
        float32x4_t nz = vdupq_lane_f32(vget_high_f32(normals_nz_diff), 0);
        float32x4_t n = vaddq_f32(
            vaddq_f32(vmulq_f32(nx, c->world0), vmulq_f32(ny, c->world1)),
            vmulq_f32(nz, c->world2));
        float32x4_t nd = vmulq_f32(n, c->direction);
        float sum = vgetq_lane_f32(nd, 0) + vgetq_lane_f32(nd, 1);
        sum = sum + vgetq_lane_f32(nd, 2);
        float invlen = inverse_length(vgetq_lane_f32(n, 0),
                                      vgetq_lane_f32(n, 1),
                                      vgetq_lane_f32(n, 2));
        float dot = surface_max0(-sum * c->inv * invlen);
        float32x4_t channels = surface_neon_channels(diffuse);
        float32x4_t term = vaddq_f32(c->ambient,
            vmulq_f32(c->diffuse, vdupq_n_f32(dot)));
        rgb = vaddq_f32(vmulq_f32(channels, term), c->emission);
        rgb = surface_neon_clamp01_f32(rgb);
    } else {
        rgb = surface_neon_clamp01_f32(surface_neon_channels(diffuse));
    }
    surface_neon_mode(c->norm_mode, rgb, scale, bias);
}

typedef struct {
    int mode;                 /* 0 off, 1 start==end, 2 linear divide */
    float start, end, denom;
} surface_neon_fog_plan;

static inline void surface_neon_fog_plan_init(surface_neon_fog_plan *p,
                                              const surface_prep_in *in)
{
    if (!in->fog_enabled || !in->fog.enabled) {
        p->mode = 0;
        p->start = p->end = p->denom = 0.f;
    } else if (in->fog.end == in->fog.start) {
        p->mode = 1;
        p->start = in->fog.start;
        p->end = in->fog.end;
        p->denom = 0.f;
    } else {
        p->mode = 2;
        p->start = in->fog.start;
        p->end = in->fog.end;
        p->denom = in->fog.end - in->fog.start;
    }
}

static inline float surface_neon_fog_eval(const surface_neon_fog_plan *p, float depth)
{
    if (p->mode == 1) return depth >= p->end ? 1.f : 0.f;
    if (p->mode == 2) return surface_clamp01((depth - p->start) / p->denom);
    return 0.f;
}

static inline float32x4_t surface_neon_fog_color(const scene1_fog_values *fog)
{
    float32x4_t c = vdupq_n_f32(0.f);
    c = vsetq_lane_f32(((fog->argb >> 16) & 255) / 255.f, c, 0);
    c = vsetq_lane_f32(((fog->argb >> 8) & 255) / 255.f, c, 1);
    c = vsetq_lane_f32((fog->argb & 255) / 255.f, c, 2);
    return c;
}

static inline float32x4_t surface_neon_uv(const surface_prep_in *in, int i)
{
    surface_uv t;
    memcpy(&t, (const uint8_t *)in->uv + (size_t)i * in->uv_stride, sizeof t);
    float32x4_t uv = vdupq_n_f32(0.f);
    uv = vsetq_lane_f32(t.u, uv, 0);
    uv = vsetq_lane_f32(t.v, uv, 1);
    uv = vsetq_lane_f32(1.f, uv, 3);
    return uv;
}

static inline int surface_neon_prep(const surface_prep_in *in, surface_vertex *out)
{
    if (in->count <= 0) return 0;
    const float *wvp = in->wvp;
    float32x4_t w0 = vld1q_f32(wvp + 0);
    float32x4_t w1 = vld1q_f32(wvp + 4);
    float32x4_t w2 = vld1q_f32(wvp + 8);
    float32x4_t w3 = vld1q_f32(wvp + 12);
    surface_neon_color_ctx color;
    surface_neon_color_ctx_init(&color, in);
    surface_neon_fog_plan fog_plan;
    surface_neon_fog_plan_init(&fog_plan, in);
    float32x4_t fog_color = surface_neon_fog_color(&in->fog);
    int inside = 0;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        float32x4_t xyz_nx = vld1q_f32(&v->x);
        float32x4_t normals_nz_diff = vld1q_f32(&v->nx);
        float32x4_t vx = vdupq_lane_f32(vget_low_f32(xyz_nx), 0);
        float32x4_t vy = vdupq_lane_f32(vget_low_f32(xyz_nx), 1);
        float32x4_t vz = vdupq_lane_f32(vget_high_f32(xyz_nx), 0);
        float32x4_t p = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(vx, w0), vmulq_f32(vy, w1)),
                vmulq_f32(vz, w2)),
            w3);
        float dist = vgetq_lane_f32(p, 2) + vgetq_lane_f32(p, 3);
        inside += dist >= 0;
        uint32_t diffuse = vgetq_lane_u32(vreinterpretq_u32_f32(normals_nz_diff), 3);
        float fog = surface_neon_fog_eval(&fog_plan, vgetq_lane_f32(p, 3));
        float32x4_t fogv = vmulq_f32(vdupq_n_f32(fog), fog_color);
        fogv = vsetq_lane_f32(1.f - fog, fogv, 3);
        float32x4_t scale, bias;
        surface_neon_color_apply(&color, diffuse, normals_nz_diff, &scale, &bias);
        float alpha = surface_neon_stage_alpha(in->alpha_pass, diffuse, in->alpha);
        scale = vsetq_lane_f32(alpha, scale, 3);
        bias = vsetq_lane_f32(0.f, bias, 3);
        float32x4_t uv = surface_neon_uv(in, i);
        vst1q_f32(&out[i].p[0], p);
        vst1q_f32(&out[i].uv[0], uv);
        vst1q_f32(&out[i].scale[0], scale);
        vst1q_f32(&out[i].bias[0], bias);
        vst1q_f32(&out[i].fog[0], fogv);
    }
    return inside;
}

static inline int surface_neon_prep_reused(const surface_prep_in *in,
                                           const surface_reuse_vertex *src,
                                           surface_vertex *out)
{
    if (in->count <= 0) return 0;
    const float *wvp = in->wvp;
    float32x4_t w0 = vld1q_f32(wvp + 0);
    float32x4_t w1 = vld1q_f32(wvp + 4);
    float32x4_t w2 = vld1q_f32(wvp + 8);
    float32x4_t w3 = vld1q_f32(wvp + 12);
    surface_neon_fog_plan fog_plan;
    surface_neon_fog_plan_init(&fog_plan, in);
    float32x4_t fog_color = surface_neon_fog_color(&in->fog);
    int inside = 0;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        float32x4_t xyz_nx = vld1q_f32(&v->x);
        float32x4_t vx = vdupq_lane_f32(vget_low_f32(xyz_nx), 0);
        float32x4_t vy = vdupq_lane_f32(vget_low_f32(xyz_nx), 1);
        float32x4_t vz = vdupq_lane_f32(vget_high_f32(xyz_nx), 0);
        float32x4_t p = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(vx, w0), vmulq_f32(vy, w1)),
                vmulq_f32(vz, w2)),
            w3);
        float dist = vgetq_lane_f32(p, 2) + vgetq_lane_f32(p, 3);
        inside += dist >= 0;
        float fog = surface_neon_fog_eval(&fog_plan, vgetq_lane_f32(p, 3));
        float32x4_t fogv = vmulq_f32(vdupq_n_f32(fog), fog_color);
        fogv = vsetq_lane_f32(1.f - fog, fogv, 3);
        float32x4_t scale = vld1q_f32(src[i].scale);
        float32x4_t bias = vld1q_f32(src[i].bias);
        float32x4_t uv = surface_neon_uv(in, i);
        vst1q_f32(&out[i].p[0], p);
        vst1q_f32(&out[i].uv[0], uv);
        vst1q_f32(&out[i].scale[0], scale);
        vst1q_f32(&out[i].bias[0], bias);
        vst1q_f32(&out[i].fog[0], fogv);
    }
    return inside;
}

static inline void surface_neon_reuse_build(const surface_prep_in *in,
                                            surface_reuse_vertex *dst)
{
    if (in->count <= 0) return;
    surface_neon_color_ctx color;
    surface_neon_color_ctx_init(&color, in);
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        float32x4_t normals_nz_diff = vld1q_f32(&v->nx);
        uint32_t diffuse = vgetq_lane_u32(vreinterpretq_u32_f32(normals_nz_diff), 3);
        float32x4_t scale, bias;
        surface_neon_color_apply(&color, diffuse, normals_nz_diff, &scale, &bias);
        float alpha = surface_neon_stage_alpha(in->alpha_pass, diffuse, in->alpha);
        scale = vsetq_lane_f32(alpha, scale, 3);
        bias = vsetq_lane_f32(0.f, bias, 3);
        vst1q_f32(&dst[i].scale[0], scale);
        vst1q_f32(&dst[i].bias[0], bias);
    }
}

/* VITA_LIGHT_SPLIT: src holds four floats per vertex, c[3] then dot. Same
 * operation order as stage_vertex_color() and surface_channel(). */
static inline void surface_neon_split_final(const surface_prep_in *in, const float *src,
                                            surface_reuse_vertex *dst)
{
    surface_neon_color_ctx color;
    surface_neon_color_ctx_init(&color, in);
    float32x4_t factor = vdupq_n_f32(color.table_diffuse - 0.5f);
    for (int i = 0; i < in->count; i++, src += 4) {
        float32x4_t s = vld1q_f32(src), scale, bias;
        if (color.table_factor) {
            scale = vdupq_n_f32(1.f);
            bias = factor;
        } else {
            float32x4_t rgb = s;
            if (color.lit) {
                float32x4_t term = vaddq_f32(color.ambient,
                    vmulq_lane_f32(color.diffuse, vget_high_f32(s), 1));
                rgb = vaddq_f32(vmulq_f32(s, term), color.emission);
            }
            surface_neon_mode(color.norm_mode, surface_neon_clamp01_f32(rgb), &scale, &bias);
        }
        float alpha = surface_neon_stage_alpha(in->alpha_pass, in->vertices[i].diffuse, in->alpha);
        vst1q_f32(&dst[i].scale[0], vsetq_lane_f32(alpha, scale, 3));
        vst1q_f32(&dst[i].bias[0], vsetq_lane_f32(0.f, bias, 3));
    }
}

static inline int surface_neon_gpu_inside(const surface_prep_in *in)
{
    if (in->count <= 0) return 0;
    const float *wvp = in->wvp;
    float32x4_t zx = vdupq_n_f32(wvp[2]), zy = vdupq_n_f32(wvp[6]);
    float32x4_t zz = vdupq_n_f32(wvp[10]), zc = vdupq_n_f32(wvp[14]);
    float32x4_t wx = vdupq_n_f32(wvp[3]), wy = vdupq_n_f32(wvp[7]);
    float32x4_t wz = vdupq_n_f32(wvp[11]), wc = vdupq_n_f32(wvp[15]);
    int inside = 0, i = 0;
    /* Four vertices per iteration: gather x/y/z with a 4x4 transpose so each
     * lane is one vertex and both clip rows use all four lanes. */
    for (; i + 4 <= in->count; i += 4) {
        const mesh_vertex *v = in->vertices + i;
        float32x4_t r0 = vld1q_f32(&v[0].x);
        float32x4_t r1 = vld1q_f32(&v[1].x);
        float32x4_t r2 = vld1q_f32(&v[2].x);
        float32x4_t r3 = vld1q_f32(&v[3].x);
        float32x4x2_t t0 = vtrnq_f32(r0, r1);
        float32x4x2_t t1 = vtrnq_f32(r2, r3);
        float32x4_t xv = vcombine_f32(vget_low_f32(t0.val[0]),
                                      vget_low_f32(t1.val[0]));
        float32x4_t yv = vcombine_f32(vget_low_f32(t0.val[1]),
                                      vget_low_f32(t1.val[1]));
        float32x4_t zv = vcombine_f32(vget_high_f32(t0.val[0]),
                                      vget_high_f32(t1.val[0]));
        float32x4_t pz = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(xv, zx), vmulq_f32(yv, zy)),
                vmulq_f32(zv, zz)),
            zc);
        float32x4_t pw = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(xv, wx), vmulq_f32(yv, wy)),
                vmulq_f32(zv, wz)),
            wc);
        inside += vgetq_lane_f32(pz, 0) + vgetq_lane_f32(pw, 0) >= 0;
        inside += vgetq_lane_f32(pz, 1) + vgetq_lane_f32(pw, 1) >= 0;
        inside += vgetq_lane_f32(pz, 2) + vgetq_lane_f32(pw, 2) >= 0;
        inside += vgetq_lane_f32(pz, 3) + vgetq_lane_f32(pw, 3) >= 0;
    }
    for (; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        float32x4_t xv = vdupq_n_f32(v->x);
        float32x4_t yv = vdupq_n_f32(v->y);
        float32x4_t zv = vdupq_n_f32(v->z);
        float32x4_t pz = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(xv, zx), vmulq_f32(yv, zy)),
                vmulq_f32(zv, zz)),
            zc);
        float32x4_t pw = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(xv, wx), vmulq_f32(yv, wy)),
                vmulq_f32(zv, wz)),
            wc);
        inside += vgetq_lane_f32(pz, 0) + vgetq_lane_f32(pw, 0) >= 0;
    }
    return inside;
}

static inline int surface_neon_outside_screen(const mesh_vertex *v, int n, const float *m)
{
    if (n <= 0) return 0;
    float32x4_t cx = vdupq_n_f32(0.f), cy = vdupq_n_f32(0.f);
    float32x4_t cz = vdupq_n_f32(0.f), c0 = vdupq_n_f32(0.f);
    cx = vsetq_lane_f32(m[3], cx, 0);
    cx = vsetq_lane_f32(m[0], cx, 1);
    cx = vsetq_lane_f32(m[1], cx, 2);
    cy = vsetq_lane_f32(m[7], cy, 0);
    cy = vsetq_lane_f32(m[4], cy, 1);
    cy = vsetq_lane_f32(m[5], cy, 2);
    cz = vsetq_lane_f32(m[11], cz, 0);
    cz = vsetq_lane_f32(m[8], cz, 1);
    cz = vsetq_lane_f32(m[9], cz, 2);
    c0 = vsetq_lane_f32(m[15], c0, 0);
    c0 = vsetq_lane_f32(m[12], c0, 1);
    c0 = vsetq_lane_f32(m[13], c0, 2);
    unsigned common = 15;
    for (int i = 0; i < n; ++i) {
        float32x4_t xyz = vld1q_f32(&v[i].x);
        float32x4_t vx = vdupq_lane_f32(vget_low_f32(xyz), 0);
        float32x4_t vy = vdupq_lane_f32(vget_low_f32(xyz), 1);
        float32x4_t vz = vdupq_lane_f32(vget_high_f32(xyz), 0);
        float32x4_t q = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(vx, cx), vmulq_f32(vy, cy)),
                vmulq_f32(vz, cz)),
            c0);
        float w = vgetq_lane_f32(q, 0);
        if (!(w > 0)) return 0;
        float px = vgetq_lane_f32(q, 1);
        float py = vgetq_lane_f32(q, 2);
        float edge = w * 1.01f + .001f;
        common &= (px < -edge) | ((px > edge) << 1) |
                  ((py < -edge) << 2) | ((py > edge) << 3);
        if (!common) return 0;
    }
    return n > 0 && common;
}

#if NEON_KERNELS && defined(__ARM_NEON)
/* ---- Vertex preparation kernels ------------------------------------
 * All lanes perform the same float operation order as the scalar reference
 * loops (left-associated mul/add chains, explicit /255 table, no FMA,
 * no reciprocal estimates).  The output writes are full 16-byte stores to
 * 4-byte-aligned surface_vertex fields in increasing address order. */

/* Build scale.rgb/bias.rgb for effect_color() and leave scale.a/bias.a zero.
 * Returns 0 for a valid op, -1 for an invalid op (caller takes the stock
 * error path).  The caller writes scale lane 3 from the alpha byte. */
static inline int surface_neon_effect_rgb(uint32_t argb, int op,
                                          float32x4_t *scale,
                                          float32x4_t *bias)
{
    float32x4_t c = vdupq_n_f32(0.f);
    c = vsetq_lane_f32(surface_neon_byte_over_255[(argb >> 16) & 255u], c, 0);
    c = vsetq_lane_f32(surface_neon_byte_over_255[(argb >> 8) & 255u], c, 1);
    c = vsetq_lane_f32(surface_neon_byte_over_255[argb & 255u], c, 2);
    switch (op) {
    case 0:
    case D3DTOP_MODULATE:
        *scale = c;
        *bias = vdupq_n_f32(0.f);
        return 0;
    case D3DTOP_MODULATE2X:
        *scale = vmulq_f32(c, vdupq_n_f32(2.f));
        *bias = vdupq_n_f32(0.f);
        return 0;
    case D3DTOP_MODULATE4X:
        *scale = vmulq_f32(c, vdupq_n_f32(4.f));
        *bias = vdupq_n_f32(0.f);
        return 0;
    case D3DTOP_ADD:
        *scale = vdupq_n_f32(1.f);
        *bias = c;
        return 0;
    case D3DTOP_ADDSIGNED:
        *scale = vdupq_n_f32(1.f);
        *bias = vsubq_f32(c, vdupq_n_f32(.5f));
        return 0;
    default:
        return -1;
    }
}

/* effect_color() for one ARGB value with valid op: fog={0,0,0,1},
 * scale={r,g,b,alpha/255}, bias={...}, matching a zero-initialised
 * surface_vertex.  Returns -1 for an invalid op. */
static inline int surface_neon_effect_color(uint32_t argb, int op,
                                            float32x4_t *scale,
                                            float32x4_t *bias)
{
    if (surface_neon_effect_rgb(argb, op, scale, bias) < 0) return -1;
    float alpha = surface_neon_byte_over_255[argb >> 24];
    *scale = vsetq_lane_f32(alpha, *scale, 3);
    *bias = vsetq_lane_f32(0.f, *bias, 3);
    return 0;
}

typedef struct {
    float x, y, z;
    uint32_t color;
    float u, v;
} surface_neon_fx_vertex;

static inline int surface_neon_effect_prep(const void *data, unsigned stride,
                                           unsigned count, const float *wvp,
                                           int color_op, surface_vertex *out,
                                           int *inside_total, int *gradient_total)
{
    int inside = 0, gradient = 0;
    uint32_t first = 0;
    if (count == 0) {
        if (inside_total) *inside_total = 0;
        if (gradient_total) *gradient_total = 0;
        return 0;
    }
    /* Reject invalid ops before writing anything: the stock loop has no
     * observable output on this error path either. */
    float32x4_t probe_scale, probe_bias;
    if (surface_neon_effect_rgb(0u, color_op, &probe_scale, &probe_bias) < 0)
        return -1;
    if (!data || !out || !wvp || stride != sizeof(surface_neon_fx_vertex))
        return -1;
    const float *rows = wvp;
    float32x4_t w0 = vld1q_f32(rows + 0);
    float32x4_t w1 = vld1q_f32(rows + 4);
    float32x4_t w2 = vld1q_f32(rows + 8);
    float32x4_t w3 = vld1q_f32(rows + 12);
    float32x4_t fogv = vsetq_lane_f32(1.f, vdupq_n_f32(0.f), 3);
    for (unsigned i = 0; i < count; i++) {
        surface_neon_fx_vertex v;
        memcpy(&v, (const uint8_t *)data + (size_t)i * (size_t)stride, sizeof v);
        float32x4_t px = vdupq_n_f32(v.x);
        float32x4_t py = vdupq_n_f32(v.y);
        float32x4_t pz = vdupq_n_f32(v.z);
        float32x4_t p = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(px, w0), vmulq_f32(py, w1)),
                vmulq_f32(pz, w2)),
            w3);
        float dist = vgetq_lane_f32(p, 2) + vgetq_lane_f32(p, 3);
        inside += dist >= 0;
        if (!i) first = v.color;
        gradient |= first != v.color;
        float32x4_t scale, bias;
        if (surface_neon_effect_color(v.color, color_op, &scale, &bias) < 0)
            return -1;
        float32x4_t uv = vdupq_n_f32(0.f);
        uv = vsetq_lane_f32(v.u, uv, 0);
        uv = vsetq_lane_f32(v.v, uv, 1);
        uv = vsetq_lane_f32(1.f, uv, 3);
        vst1q_f32(&out[i].p[0], p);
        vst1q_f32(&out[i].uv[0], uv);
        vst1q_f32(&out[i].scale[0], scale);
        vst1q_f32(&out[i].bias[0], bias);
        vst1q_f32(&out[i].fog[0], fogv);
    }
    if (inside_total) *inside_total = inside;
    if (gradient_total) *gradient_total = gradient;
    return 0;
}

/* actor_color() for an ADD/ADDSIGNED actor sprite vertex.  Writes the same
 * fields as submit_actor()'s zero-initialised surface_vertex.  Returns -1
 * for an unsupported op. */
static inline int surface_neon_actor_prep(const chr_sprite_vertex *cells, int count,
                                          const float *wvp, int op,
                                          const float *ambient,
                                          surface_vertex *out, int *inside_total)
{
    int inside = 0;
    if (op != D3DTOP_ADD && op != D3DTOP_ADDSIGNED) return -1;
    if (count <= 0) {
        if (inside_total) *inside_total = 0;
        return 0;
    }
    if (!cells || !out || !wvp) return -1;
    float32x4_t w0 = vld1q_f32(wvp + 0);
    float32x4_t w1 = vld1q_f32(wvp + 4);
    float32x4_t w2 = vld1q_f32(wvp + 8);
    float32x4_t w3 = vld1q_f32(wvp + 12);
    float32x4_t fogv = vsetq_lane_f32(1.f, vdupq_n_f32(0.f), 3);
    float32x4_t one = vdupq_n_f32(1.f);
    float32x4_t half = vdupq_n_f32(.5f);
    float32x4_t amb = vdupq_n_f32(0.f);
    if (ambient) {
        amb = vsetq_lane_f32(ambient[0], amb, 0);
        amb = vsetq_lane_f32(ambient[1], amb, 1);
        amb = vsetq_lane_f32(ambient[2], amb, 2);
    }
    for (int i = 0; i < count; i++) {
        const chr_sprite_vertex *v = cells + i;
        float32x4_t px = vdupq_n_f32(v->x);
        float32x4_t py = vdupq_n_f32(v->y);
        float32x4_t pz = vdupq_n_f32(v->z);
        float32x4_t p = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(px, w0), vmulq_f32(py, w1)),
                vmulq_f32(pz, w2)),
            w3);
        float dist = vgetq_lane_f32(p, 2) + vgetq_lane_f32(p, 3);
        inside += dist >= 0;
        uint32_t argb = v->diffuse;
        float32x4_t c = vdupq_n_f32(0.f);
        c = vsetq_lane_f32(surface_neon_byte_over_255[(argb >> 16) & 255u], c, 0);
        c = vsetq_lane_f32(surface_neon_byte_over_255[(argb >> 8) & 255u], c, 1);
        c = vsetq_lane_f32(surface_neon_byte_over_255[argb & 255u], c, 2);
        float32x4_t bias;
        if (op == D3DTOP_ADD) {
            bias = ambient ? vmulq_f32(c, amb) : c;
        } else {
            bias = vsubq_f32(ambient ? vmulq_f32(c, amb) : c, half);
        }
        bias = vsetq_lane_f32(0.f, bias, 3);
        float32x4_t scale = vsetq_lane_f32(
            surface_neon_byte_over_255[argb >> 24], one, 3);
        float32x4_t uv = vdupq_n_f32(0.f);
        uv = vsetq_lane_f32(v->u, uv, 0);
        uv = vsetq_lane_f32(v->v, uv, 1);
        uv = vsetq_lane_f32(1.f, uv, 3);
        vst1q_f32(&out[i].p[0], p);
        vst1q_f32(&out[i].uv[0], uv);
        vst1q_f32(&out[i].scale[0], scale);
        vst1q_f32(&out[i].bias[0], bias);
        vst1q_f32(&out[i].fog[0], fogv);
    }
    if (inside_total) *inside_total = inside;
    return 0;
}

/* model_vertex() batch for vita_model_draw(): effect_color() with the
 * caller's stage alpha factor and uv scales.  Returns -1 for an invalid op
 * so the caller can take the reference scalar model_vertex() loop. */
static inline int surface_neon_model_prep(const mesh_vertex *verts, int count,
                                          const float *vp, float su, float sv,
                                          int op, unsigned alpha,
                                          surface_vertex *out, int *inside_total)
{
    int inside = 0;
    if (count <= 0) {
        if (inside_total) *inside_total = 0;
        return 0;
    }
    float32x4_t probe_scale, probe_bias;
    if (surface_neon_effect_rgb(0u, op, &probe_scale, &probe_bias) < 0)
        return -1;
    if (!verts || !out || !vp) return -1;
    float32x4_t w0 = vld1q_f32(vp + 0);
    float32x4_t w1 = vld1q_f32(vp + 4);
    float32x4_t w2 = vld1q_f32(vp + 8);
    float32x4_t w3 = vld1q_f32(vp + 12);
    float32x4_t fogv = vsetq_lane_f32(1.f, vdupq_n_f32(0.f), 3);
    float alpha_f = alpha <= 255u
        ? surface_neon_byte_over_255[alpha]
        : (float)alpha / 255.f;
    for (int i = 0; i < count; i++) {
        const mesh_vertex *v = verts + i;
        float32x4_t px = vdupq_n_f32(v->x);
        float32x4_t py = vdupq_n_f32(v->y);
        float32x4_t pz = vdupq_n_f32(v->z);
        float32x4_t p = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(px, w0), vmulq_f32(py, w1)),
                vmulq_f32(pz, w2)),
            w3);
        float dist = vgetq_lane_f32(p, 2) + vgetq_lane_f32(p, 3);
        inside += dist >= 0;
        float32x4_t scale, bias;
        if (surface_neon_effect_color(v->diffuse, op, &scale, &bias) < 0)
            return -1;
        scale = vsetq_lane_f32(alpha_f, scale, 3);
        float32x4_t uv = vdupq_n_f32(0.f);
        uv = vsetq_lane_f32(v->u * su, uv, 0);
        uv = vsetq_lane_f32(v->v * sv, uv, 1);
        uv = vsetq_lane_f32(1.f, uv, 3);
        vst1q_f32(&out[i].p[0], p);
        vst1q_f32(&out[i].uv[0], uv);
        vst1q_f32(&out[i].scale[0], scale);
        vst1q_f32(&out[i].bias[0], bias);
        vst1q_f32(&out[i].fog[0], fogv);
    }
    if (inside_total) *inside_total = inside;
    return 0;
}
#endif /* NEON_KERNELS && __ARM_NEON */
