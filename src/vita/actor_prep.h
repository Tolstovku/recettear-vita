#ifndef OPENRECET_VITA_ACTOR_PREP_H
#define OPENRECET_VITA_ACTOR_PREP_H
/* VITA_ACTOR_FAST: surface vertices of a one-colour sprite.  Include after
 * surface_effect.h / surface_neon.h. */
#include "../scene1_chr_sprite.h"

/* Same result as the per-vertex loop of submit_actor() over the six vertices
 * chr_sprite_build_quads() makes of each quad (corners 0 1 2 3 0 2): four
 * transforms instead of six, colour once.  Returns -1 for a bad op. */
static inline int vaf_actor_prep(const chr_sprite_quad *q, int quads,
                                 const float *wvp, uint32_t argb, int op,
                                 const float *ambient, surface_vertex *out,
                                 int *inside_total)
{
    static const uint8_t corner[6] = {0, 1, 2, 3, 0, 2};
    int inside = 0;
#if NEON_KERNELS && defined(__ARM_NEON)
    surface_vertex s;
    chr_sprite_vertex one = {.diffuse = argb};
    if (surface_neon_actor_prep(&one, 1, wvp, op, ambient, &s, NULL) < 0) return -1;
    const float32x4_t scale = vld1q_f32(s.scale), bias = vld1q_f32(s.bias);
    const float32x4_t fog = vld1q_f32(s.fog);
    const float32x4_t w0 = vld1q_f32(wvp), w1 = vld1q_f32(wvp + 4);
    const float32x4_t w3 = vld1q_f32(wvp + 12);
    const float32x4_t zw = vmulq_f32(vdupq_n_f32(0.f), vld1q_f32(wvp + 8));
    const float32x4_t uv0 = vsetq_lane_f32(1.f, vdupq_n_f32(0.f), 3);
    for (int i = 0; i < quads; i++, q++) {
        const float32x4_t xa = vmulq_n_f32(w0, q->x[0]), xb = vmulq_n_f32(w0, q->x[1]);
        const float32x4_t yt = vmulq_n_f32(w1, q->y[0]), yb = vmulq_n_f32(w1, q->y[1]);
        const float32x4_t p[4] = {
            vaddq_f32(vaddq_f32(vaddq_f32(xa, yt), zw), w3),
            vaddq_f32(vaddq_f32(vaddq_f32(xa, yb), zw), w3),
            vaddq_f32(vaddq_f32(vaddq_f32(xb, yb), zw), w3),
            vaddq_f32(vaddq_f32(vaddq_f32(xb, yt), zw), w3),
        };
        const float32x4_t ua = vsetq_lane_f32(q->u[0], uv0, 0);
        const float32x4_t ub = vsetq_lane_f32(q->u[1], uv0, 0);
        const float32x4_t uv[4] = {
            vsetq_lane_f32(q->v[0], ua, 1), vsetq_lane_f32(q->v[1], ua, 1),
            vsetq_lane_f32(q->v[1], ub, 1), vsetq_lane_f32(q->v[0], ub, 1),
        };
        for (int k = 0; k < 4; k++) {
            const float32x2_t h = vget_high_f32(p[k]);
            inside += (vget_lane_f32(h, 0) + vget_lane_f32(h, 1) >= 0) << !(k & 1);
        }
        for (int k = 0; k < 6; k++, out++) {
            vst1q_f32(out->p, p[corner[k]]);
            vst1q_f32(out->uv, uv[corner[k]]);
            vst1q_f32(out->scale, scale);
            vst1q_f32(out->bias, bias);
            vst1q_f32(out->fog, fog);
        }
    }
#else
    surface_vertex s = {.uv = {0, 0, 0, 1}};
    if (actor_color(&s, argb, op, ambient) < 0) return -1;
    for (int i = 0; i < quads; i++, q++) {
        surface_vertex c[4];
        for (int k = 0; k < 4; k++) {
            const float x = q->x[k >> 1], y = q->y[k == 1 || k == 2];
            c[k] = s;
            c[k].uv[0] = q->u[k >> 1];
            c[k].uv[1] = q->v[k == 1 || k == 2];
            for (int j = 0; j < 4; j++)
                c[k].p[j] = x*wvp[j] + y*wvp[4+j] + 0.0f*wvp[8+j] + wvp[12+j];
            inside += (surface_distance(&c[k]) >= 0) << !(k & 1);
        }
        for (int k = 0; k < 6; k++) *out++ = c[corner[k]];
    }
#endif
    *inside_total = inside;
    return 0;
}
#endif
