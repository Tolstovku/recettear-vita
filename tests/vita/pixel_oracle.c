/* Software pixel oracle for VITA_FILL_CUT part A (keep) and part B
 * (texture_f / texture_tint_f), all seven surface blends, random + corner
 * values, and filtered texels.  Also contains controlled failures that MUST
 * reject a selection or show a pixel difference. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vita/fillcut.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); failures++; } } while (0)

static uint32_t rng_state = 0x12345678u;
static uint32_t rnd32(void)
{
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x;
    return x;
}
static float rndf(void) { return (float)(rnd32() >> 8) * (1.0f / 16777216.0f); }

static float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
static uint8_t unorm8(float x)
{
    float v = clamp01(x) * 255.0f;
    int i = (int)floorf(v + 0.5f);
    return (uint8_t)(i < 0 ? 0 : (i > 255 ? 255 : i));
}
static float from_unorm(uint8_t v) { return (float)v / 255.0f; }

/* Exact surface_f_REAL.cg semantics: optional discard, saturate RGB,
 * haze, unorm4 output. */
static int frag_surface(const float texel[4], const float mult[4],
                        const float bias[4], const float haze[4],
                        int keep_nodiscard, uint8_t out[4])
{
    if (!keep_nodiscard && texel[3] * mult[3] == 0.0f) return 0; /* discard */
    float s[4];
    for (int k = 0; k < 3; k++) s[k] = texel[k] * mult[k] + bias[k];
    s[3] = texel[3] * mult[3] + bias[3];
    for (int k = 0; k < 3; k++)
        out[k] = unorm8(clamp01(s[k]) * haze[3] + haze[k]);
    out[3] = unorm8(s[3]);
    return 1;
}

/* libvita2d texture_f / texture_tint_f (unorm4 output, multiply). */
static void frag_texture(const float texel[4], const float tint[4],
                         int is_tint, uint8_t out[4])
{
    for (int k = 0; k < 4; k++)
        out[k] = unorm8(is_tint ? texel[k] * tint[k] : texel[k]);
}

static float blend_factor(int factor, const float src[4], int ch, int alpha)
{
    switch (factor) {
    case 0: return 0.0f;                         /* ZERO */
    case 1: return 1.0f;                         /* ONE */
    case 2: return alpha ? src[3] : src[ch];     /* SRC_COLOR */
    case 3: return alpha ? 1.0f - src[3] : 1.0f - src[ch]; /* ONE_MINUS_SRC_COLOR */
    case 4: return src[3];                       /* SRC_ALPHA */
    case 5: return 1.0f - src[3];                /* ONE_MINUS_SRC_ALPHA */
    default: return 0.0f;
    }
}
/* color factors from surface_program.h: {src,dst} */
static const int k_factors[7][2] = {
    [SURFACE_OVER] = {4, 5},
    [SURFACE_ALPHA_ADD] = {4, 1},
    [SURFACE_ADD] = {1, 1},
    [SURFACE_MULTIPLY] = {0, 2},
    [SURFACE_INVERSE] = {0, 3},
    [SURFACE_ALPHA_INVERSE] = {4, 3},
    [SURFACE_ALPHA_MASK] = {0, 5},
};

static void blend_rgb_alpha(int mode, int discard, const uint8_t src8[4],
                            const uint8_t dst8[4], uint8_t out[4])
{
    if (discard) { memcpy(out, dst8, 4); return; }
    float src[4], dst[4];
    for (int k = 0; k < 4; k++) {
        src[k] = from_unorm(src8[k]);
        dst[k] = from_unorm(dst8[k]);
    }
    for (int k = 0; k < 3; k++) {
        float fs = blend_factor(k_factors[mode][0], src, k, 0);
        float fd = blend_factor(k_factors[mode][1], src, k, 0);
        out[k] = unorm8(clamp01(src[k] * fs + dst[k] * fd));
    }
    out[3] = unorm8(src[3]); /* alphaSrc=ONE, alphaDst=ZERO */
}

static void test_strong_keep_pixels(void)
{
    for (int iter = 0; iter < 20000; iter++) {
        float texel[4], mult[4], bias[4], haze[4];
        for (int k = 0; k < 3; k++) {
            texel[k] = (iter < 27) ? (float)((iter + k) % 3) : rndf();
            mult[k] = (iter < 27) ? (float)((iter + 2 * k) % 3) : rndf();
            bias[k] = (iter < 27) ? (float)((iter + k) % 2) : rndf() - 0.5f;
            haze[k] = (iter < 27) ? (float)(k & 1) : rndf() * 0.3f;
        }
        texel[3] = (iter < 27) ? 1.0f : (0.2f + 0.8f * rndf());
        mult[3] = 0.05f + 0.95f * rndf();
        bias[3] = 0.0f;
        haze[3] = 0.7f + 0.3f * rndf();
        uint8_t st[4], kp[4];
        int kept = frag_surface(texel, mult, bias, haze, 0, st);
        int kept2 = frag_surface(texel, mult, bias, haze, 1, kp);
        CHECK(kept == 1 && kept2 == 1, "strong opaque discard fired");
        CHECK(memcmp(st, kp, 4) == 0, "strong keep differs iter=%d", iter);
        for (int mode = 0; mode < SURFACE_PROGRAMS; mode++) {
            uint8_t dst[4] = { (uint8_t)rnd32(), (uint8_t)rnd32(),
                               (uint8_t)rnd32(), (uint8_t)rnd32() };
            uint8_t a[4], b[4];
            blend_rgb_alpha(mode, !kept, st, dst, a);
            blend_rgb_alpha(mode, !kept2, kp, dst, b);
            CHECK(memcmp(a, b, 4) == 0, "strong blend differs mode=%d", mode);
        }
    }
}

/* Weak keyed-black xfade: filtered texel keeps the implication a==0=>rgb==0. */
static void filter_keyed_black(const uint8_t tex[4][4], float u, float v,
                               float out[4])
{
    /* 2x2 bilinear on unit square texel centres 0.5/1.5, clamp. */
    float x = clamp01(u) * 2.0f - 0.5f, y = clamp01(v) * 2.0f - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int cx0 = x0 < 0 ? 0 : (x0 > 1 ? 1 : x0);
    int cy0 = y0 < 0 ? 0 : (y0 > 1 ? 1 : y0);
    int cx1 = x0 + 1 < 0 ? 0 : (x0 + 1 > 1 ? 1 : x0 + 1);
    int cy1 = y0 + 1 < 0 ? 0 : (y0 + 1 > 1 ? 1 : y0 + 1);
    const uint8_t *p00 = tex[cy0 * 2 + cx0];
    const uint8_t *p10 = tex[cy0 * 2 + cx1];
    const uint8_t *p01 = tex[cy1 * 2 + cx0];
    const uint8_t *p11 = tex[cy1 * 2 + cx1];
    for (int c = 0; c < 4; c++) {
        float a = from_unorm(p00[c]) * (1 - fx) * (1 - fy) +
                  from_unorm(p10[c]) * fx * (1 - fy) +
                  from_unorm(p01[c]) * (1 - fx) * fy +
                  from_unorm(p11[c]) * fx * fy;
        out[c] = from_unorm(unorm8(a));
    }
}

static void test_filtered_and_weak_keep(void)
{
    /* keyed-black 2x2: two transparent black texels, two coloured opaque. */
    const uint8_t tex[4][4] = {
        {0, 0, 0, 0}, {200, 10, 50, 255},
        {120, 60, 40, 180}, {0, 0, 0, 0}
    };
    for (int iter = 0; iter < 2000; iter++) {
        float u = rndf(), v = rndf();
        float texel[4];
        filter_keyed_black(tex, u, v, texel);
        if (texel[3] == 0.0f) {
            CHECK(texel[0] == 0.0f && texel[1] == 0.0f && texel[2] == 0.0f,
                  "filtered alpha0 carried colour u=%g v=%g", u, v);
        }
        float mult[4], bias[4] = {0, 0, 0, 0};
        float haze[4] = {0, 0, 0, 1};
        for (int k = 0; k < 3; k++) mult[k] = rndf();
        mult[3] = 0.05f + 0.95f * rndf();
        uint8_t st[4], kp[4];
        int d_st = !frag_surface(texel, mult, bias, haze, 0, st);
        int d_kp = !frag_surface(texel, mult, bias, haze, 1, kp);
        CHECK(!d_kp, "keep must not discard");
        if (texel[3] == 0.0f) {
            CHECK(d_st, "stock discard expected for filtered alpha0");
            for (int mode = 0; mode < SURFACE_PROGRAMS; mode++) {
                if (mode == SURFACE_MULTIPLY) continue; /* not weak-noop */
                uint8_t dst[4] = { 17, 99, 201, 255 };
                uint8_t a[4], b[4];
                blend_rgb_alpha(mode, d_st, st, dst, a);
                blend_rgb_alpha(mode, d_kp, kp, dst, b);
                /* destination alpha is unused on every current target;
                 * RGB is the exact contract of the no-discard proof. */
                CHECK(memcmp(a, b, 3) == 0,
                      "weak keep differs mode=%d u=%g v=%g", mode, u, v);
            }
        } else {
            CHECK(!d_st && memcmp(st, kp, 4) == 0,
                  "non-discard stock/keep differ");
        }
    }
    {
        /* Filtering counterexample (must be refused): alpha 120 with bright
         * RGB violates rgb<=alpha; bilinear can round alpha to 0 while RGB
         * rounds to 1.  The texel-level "alpha0=>black" test alone would
         * wrongly accept this texture. */
        const uint8_t bad[4][4] = {
            {0, 0, 0, 0}, {200, 10, 50, 255},
            {30, 180, 70, 120}, {0, 0, 0, 0}
        };
        const uint8_t flat[16] = {
            0, 0, 0, 0, 200, 10, 50, 255,
            30, 180, 70, 120, 0, 0, 0, 0
        };
        CHECK(!fillcut_pixels_keyed_black(flat, 2, 2),
              "bright low-alpha texel accepted by filter-safe proof");
        float ft[4];
        filter_keyed_black(bad, 0.0587923f, 0.2515f, ft);
        CHECK(ft[3] == 0.0f && (ft[0] != 0.0f || ft[1] != 0.0f),
              "filter counterexample no longer shows alpha0 colour");
    }
    /* Legacy blends: destination RGB unchanged even if zero-alpha carries
     * colour, as long as bias.a==0. */
    for (int iter = 0; iter < 5000; iter++) {
        float texel[4], mult[4], bias[4], haze[4];
        for (int k = 0; k < 4; k++) {
            texel[k] = rndf(); mult[k] = rndf();
            bias[k] = k == 3 ? 0.0f : rndf(); haze[k] = rndf();
        }
        if ((iter & 3) == 0) { texel[3] = 0.0f; texel[0] = rndf(); }
        if ((iter & 3) == 1) mult[3] = 0.0f;
        uint8_t st[4], kp[4], dst[4] = {5, 6, 7, 8};
        int d_st = !frag_surface(texel, mult, bias, haze, 0, st);
        frag_surface(texel, mult, bias, haze, 1, kp);
        static const int legacy[] = { SURFACE_OVER, SURFACE_ALPHA_ADD,
                                      SURFACE_ALPHA_MASK };
        for (unsigned j = 0; j < 3; j++) {
            uint8_t a[4], b[4];
            blend_rgb_alpha(legacy[j], d_st, st, dst, a);
            blend_rgb_alpha(legacy[j], 0, kp, dst, b);
            CHECK(memcmp(a, b, 3) == 0,
                  "legacy blend differs mode=%d iter=%d", legacy[j], iter);
        }
    }
}

static void test_tint_texture_oracle(void)
{
    for (int iter = 0; iter < 20000; iter++) {
        float texel[4], tint[4], mult[4], bias[4] = {0, 0, 0, 0};
        float haze[4] = {0, 0, 0, 1};
        for (int k = 0; k < 4; k++) {
            texel[k] = (iter < 20) ? (float)((iter + k) % 3) : rndf();
            tint[k] = (iter < 20) ? (float)((iter % 3) - 1) : rndf() * 1.5f;
            if (iter >= 20 && (iter & 7) == 0) tint[k] *= 2.0f;
            if (iter >= 20 && (iter & 31) == 1) tint[k] = -tint[k];
            mult[k] = tint[k];
        }
        uint8_t stock[4], texout[4], tintout[4];
        frag_surface(texel, mult, bias, haze, 1, stock);
        frag_texture(texel, tint, 0, texout);
        frag_texture(texel, tint, 1, tintout);
        CHECK(memcmp(stock, tintout, 4) == 0,
              "tint oracle differs iter=%d", iter);
        float ones[4] = {1, 1, 1, 1};
        if (memcmp(tint, ones, sizeof ones) == 0) {
            CHECK(memcmp(stock, texout, 4) == 0,
                  "texture_f oracle differs iter=%d", iter);
        }
        for (int mode = 0; mode < SURFACE_PROGRAMS; mode++) {
            uint8_t dst[4] = { (uint8_t)rnd32(), (uint8_t)rnd32(),
                               (uint8_t)rnd32(), (uint8_t)rnd32() };
            uint8_t a[4], b[4];
            blend_rgb_alpha(mode, 0, stock, dst, a);
            blend_rgb_alpha(mode, 0, tintout, dst, b);
            CHECK(memcmp(a, b, 4) == 0,
                  "tint blend differs mode=%d iter=%d", mode, iter);
        }
    }
}

/* Known-bad controls: these must be rejected or visibly differ. */
static void make_surface_vertex(surface_vertex *v, float scale, float bias_rgb)
{
    memset(v, 0, sizeof *v);
    v->p[3] = 1.0f;
    v->uv[0] = 0.0f; v->uv[1] = 0.0f;
    for (int k = 0; k < 3; k++) { v->scale[k] = scale; v->bias[k] = bias_rgb; }
    v->scale[3] = 1.0f;
    v->bias[3] = 0.0f;
    v->fog[3] = 1.0f;
}

static void test_known_bad_controls(void)
{
    uint8_t tex[4 * 4];
    memset(tex, 0, sizeof tex);
    tex[0] = 200; tex[1] = 10; tex[2] = 5; tex[3] = 0; /* alpha0 colour */
    fillcut_texinfo ti;
    fillcut_texinfo_build(&ti, tex, 4, 4);
    CHECK(!ti.opaque && !ti.keyed_black, "alpha0 colour accepted as proof");
    {
        /* Pixel oracle shows stock(discard) vs keep differs for ADD. */
        float texel[4] = {from_unorm(200), from_unorm(10), from_unorm(5), 0};
        float mult[4] = {1, 1, 1, 1}, bias[4] = {0, 0, 0, 0};
        float haze[4] = {0, 0, 0, 1};
        uint8_t st[4], kp[4];
        int d = !frag_surface(texel, mult, bias, haze, 0, st);
        frag_surface(texel, mult, bias, haze, 1, kp);
        uint8_t dst[4] = {10, 20, 30, 40}, a[4], b[4];
        blend_rgb_alpha(SURFACE_ADD, d, st, dst, a);
        blend_rgb_alpha(SURFACE_ADD, 0, kp, dst, b);
        CHECK(memcmp(a, b, 3) != 0, "alpha0 colour did not change ADD");
    }
    {
        fillcut_proof p;
        surface_vertex v;
        make_surface_vertex(&v, 1.0f, 0.0f);
        fillcut_tex_proof tp = {0};
        fillcut_proof_from_surface(&p, &tp, &v, 1, SURFACE_ADD,
            false, 0x7f, 0x7f, 0x7f, 0);
        p.tex = (fillcut_tex_proof){.opaque = 0, .keyed_black = 0};
        fillcut_decision d = fillcut_decide(&p, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK &&
              d.reason == FILLCUT_REFUSE_TEXTURE_UNPROVEN,
              "alpha0 colour accepted for ADD path=%d reason=%d",
              d.path, d.reason);
    }
    {
        fillcut_proof p;
        surface_vertex v;
        make_surface_vertex(&v, 1.0f, 0.0f);
        fillcut_tex_proof tp = {.opaque = 1};
        fillcut_proof_from_surface(&p, &tp, &v, 1, SURFACE_ADD,
            true, 0x7f, 0x7f, 0x7f, 0);
        fillcut_decision d = fillcut_decide(&p, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK &&
              d.reason == FILLCUT_REFUSE_DEPTH_WRITE,
              "depth write on accepted keep path=%d reason=%d",
              d.path, d.reason);
    }
    {
        surface_vertex v;
        make_surface_vertex(&v, 1.0f, 0.25f); /* bias not 0 */
        fillcut_proof p;
        fillcut_tex_proof tp = {0};
        fillcut_proof_from_surface(&p, &tp, &v, 1, SURFACE_ADD,
            false, 0x7f, 0x7f, 0x7f, 1);
        fillcut_decision d = fillcut_decide(&p, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK && d.reason == FILLCUT_REFUSE_BIAS,
              "bias not 0 accepted tint path=%d reason=%d", d.path, d.reason);
    }
    {
        surface_vertex v;
        make_surface_vertex(&v, 1.0f, 0.0f);
        v.fog[0] = v.fog[1] = v.fog[2] = 0.2f;
        v.fog[3] = 0.8f; /* fog on -> haze not identity */
        fillcut_proof p;
        fillcut_tex_proof tp = {0};
        fillcut_proof_from_surface(&p, &tp, &v, 1, SURFACE_ADD,
            false, 0x7f, 0x7f, 0x7f, 1);
        fillcut_decision d = fillcut_decide(&p, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK && d.reason == FILLCUT_REFUSE_HAZE,
              "fog on accepted tint path=%d reason=%d", d.path, d.reason);
    }
    {
        surface_vertex v[2];
        make_surface_vertex(&v[0], 1.0f, 0.0f);
        make_surface_vertex(&v[1], 0.5f, 0.0f); /* one vertex another colour */
        fillcut_proof p;
        fillcut_tex_proof tp = {0};
        fillcut_proof_from_surface(&p, &tp, v, 2, SURFACE_ADD,
            false, 0x7f, 0x7f, 0x7f, 1);
        fillcut_decision d = fillcut_decide(&p, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK &&
              d.reason == FILLCUT_REFUSE_SCALE_NOT_CONSTANT,
              "mixed colour accepted tint path=%d reason=%d", d.path, d.reason);
    }
    {
        /* Missing bilinear margin control: active texel adjacent to an
         * all-transparent texel makes that cell unsafe; only dropping the
         * margin would misclassify it. */
        uint8_t img[16 * 16 * 4];
        memset(img, 0, sizeof img);
        /* active texel at (15,15) */
        size_t off = 4u * (15u * 16u + 15u);
        img[off + 0] = 255; img[off + 1] = 255; img[off + 2] = 255;
        img[off + 3] = 255;
        fillcut_texinfo ti2;
        fillcut_texinfo_build(&ti2, img, 16, 16);
        unsigned f = ti2.flags[14 * FILLCUT_GRID_MAX + 14];
        CHECK(!(f & FILLCUT_GRID_ALPHA0),
              "cell adjacent to active texel marked no-op without margin");
        unsigned far = ti2.flags[12 * FILLCUT_GRID_MAX + 12];
        CHECK(far & FILLCUT_GRID_ALPHA0,
              "far transparent cell unexpectedly unsafe");
        CHECK(!fillcut_grid_uv_box_safe(&ti2, FILLCUT_GRID_ALPHA0,
                                        0.90f, 0.90f, 0.99f, 0.99f),
              "uv box touching active cell accepted");
        CHECK(fillcut_grid_uv_box_safe(&ti2, FILLCUT_GRID_ALPHA0,
                                       0.1f, 0.1f, 0.5f, 0.5f),
              "far safe uv box rejected");
    }
}

int main(void)
{
    test_strong_keep_pixels();
    test_filtered_and_weak_keep();
    test_tint_texture_oracle();
    test_known_bad_controls();
    if (failures) {
        fprintf(stderr, "pixel oracle: %d failures\n", failures);
        return 1;
    }
    printf("pixel oracle: PASS (all blends, random/corner/filtered values)\n");
    return 0;
}
