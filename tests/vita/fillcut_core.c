/* Proof, grid, texture-loader and telemetry tests for VITA_FILL_CUT. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vita/fillcut.h"
#include "bmp.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); failures++; } } while (0)

static void sv(surface_vertex *v, float scale, float bias_rgb)
{
    memset(v, 0, sizeof *v);
    v->p[0] = 0.0f; v->p[1] = 0.0f; v->p[2] = 0.0f; v->p[3] = 1.0f;
    v->uv[0] = 0.0f; v->uv[1] = 0.0f;
    for (int k = 0; k < 3; k++) { v->scale[k] = scale; v->bias[k] = bias_rgb; }
    v->scale[3] = 1.0f;
    v->bias[3] = 0.0f;
    v->fog[3] = 1.0f;
}

static fillcut_proof base_proof(void)
{
    fillcut_proof p;
    memset(&p, 0, sizeof p);
    p.part_a = 1; p.part_b = 1;
    p.keep_prog_mask = 0x7f; p.tint_prog_mask = 0x7f;
    p.texture_prog_mask = 0x7f;
    p.target_alpha_unused = 1;
    p.tex.opaque = 1;
    p.alpha_nonzero = 1;
    p.legacy_alpha_noop = 1;
    p.weak_noop = 1;
    p.tint_haze_identity = 1;
    p.tint_bias_zero = 1;
    p.tint_scale_const = 1;
    p.tint_const = 1;
    for (int k = 0; k < 4; k++) p.tint_color[k] = 1.0f;
    p.tint_identity = 1;
    return p;
}

static void test_pixels_and_bmp(void)
{
    uint8_t opaque[4 * 4];
    for (int i = 0; i < 16; i++) { opaque[i] = 255; }
    CHECK(fillcut_pixels_opaque(opaque, 2, 2), "opaque rejected");
    CHECK(fillcut_pixels_keyed_black(opaque, 2, 2), "opaque weak bound rejected");
    opaque[4 * 3 + 3] = 0; /* black transparent */
    opaque[4 * 3 + 0] = opaque[4 * 3 + 1] = opaque[4 * 3 + 2] = 0;
    CHECK(!fillcut_pixels_opaque(opaque, 2, 2), "transparent opaque accepted");
    CHECK(fillcut_pixels_keyed_black(opaque, 2, 2), "keyed black rejected");
    opaque[4 * 3 + 0] = 50;
    CHECK(!fillcut_pixels_keyed_black(opaque, 2, 2), "alpha0 colour accepted");
    opaque[4 * 3 + 0] = 0;
    opaque[4 * 2 + 3] = 120;
    opaque[4 * 2 + 0] = 200; /* RGB > alpha violates filter-safe bound */
    CHECK(!fillcut_pixels_keyed_black(opaque, 2, 2),
          "rgb>alpha accepted by filter-safe proof");

    /* 24-bit top-down BMP with one colour-keyed pure-green pixel. */
    {
        uint8_t bmp[14 + 40 + 2 * 8];
        memset(bmp, 0, sizeof bmp);
        bmp[0] = 'B'; bmp[1] = 'M';
        uint32_t total = sizeof bmp;
        memcpy(bmp + 2, &total, 4);
        uint32_t off = 54; memcpy(bmp + 10, &off, 4);
        uint32_t info = 40; memcpy(bmp + 14, &info, 4);
        int32_t w = 2, h = -2;
        memcpy(bmp + 18, &w, 4); memcpy(bmp + 22, &h, 4);
        uint16_t planes = 1, depth = 24;
        memcpy(bmp + 26, &planes, 2); memcpy(bmp + 28, &depth, 2);
        uint32_t compr = 0; memcpy(bmp + 30, &compr, 4);
        /* row 0: BGR (10,20,30), key green (0,255,0) */
        bmp[54 + 0] = 10; bmp[54 + 1] = 20; bmp[54 + 2] = 30;
        bmp[54 + 3] = 0;  bmp[54 + 4] = 255; bmp[54 + 5] = 0;
        /* row 1: BGR (40,50,60), (70,80,90) */
        bmp[54 + 8 + 0] = 40; bmp[54 + 8 + 1] = 50; bmp[54 + 8 + 2] = 60;
        bmp[54 + 8 + 3] = 70; bmp[54 + 8 + 4] = 80; bmp[54 + 8 + 5] = 90;
        bmp_image img = {0};
        CHECK(bmp_load_mem(bmp, sizeof bmp, 0x0000FF00u, &img),
              "24-bit BMP decode failed");
        if (img.pixels) {
            CHECK(img.width == 2 && img.height == 2, "BMP size");
            /* BGRA bytes: keyed pixel becomes all zero alpha0; others alpha255. */
            const uint8_t *p = img.pixels;
            CHECK(p[0] == 10 && p[1] == 20 && p[2] == 30 && p[3] == 255,
                  "non-key 24-bit alpha/colour wrong");
            CHECK(p[4] == 0 && p[5] == 0 && p[6] == 0 && p[7] == 0,
                  "keyed pixel not zero alpha/black");
            CHECK(fillcut_pixels_keyed_black(img.pixels, 2, 2),
                  "24-bit BMP keyed frame not filter-safe");
            CHECK(!fillcut_pixels_opaque(img.pixels, 2, 2),
                  "keyed frame reported opaque");
            fillcut_texinfo ti;
            fillcut_texinfo_build(&ti, img.pixels, 2, 2);
            CHECK(ti.keyed_black && !ti.opaque, "texinfo BMP proof flags");
            bmp_free(&img);
        }
    }
    /* 32-bit BMP with alpha0 and non-zero colour must be refused. */
    {
        uint8_t bmp[14 + 40 + 2 * 8];
        memset(bmp, 0, sizeof bmp);
        bmp[0] = 'B'; bmp[1] = 'M';
        uint32_t total = sizeof bmp; memcpy(bmp + 2, &total, 4);
        uint32_t off = 54; memcpy(bmp + 10, &off, 4);
        uint32_t info = 40; memcpy(bmp + 14, &info, 4);
        int32_t w = 2, h = -2;
        memcpy(bmp + 18, &w, 4); memcpy(bmp + 22, &h, 4);
        uint16_t planes = 1, depth = 32;
        memcpy(bmp + 26, &planes, 2); memcpy(bmp + 28, &depth, 2);
        /* top-left pixel: BGR=1,2,3 alpha=0 */
        bmp[54 + 0] = 1; bmp[54 + 1] = 2; bmp[54 + 2] = 3; bmp[54 + 3] = 0;
        bmp[54 + 4] = 4; bmp[54 + 5] = 5; bmp[54 + 6] = 6; bmp[54 + 7] = 255;
        bmp_image img = {0};
        CHECK(bmp_load_mem(bmp, sizeof bmp, 0x0000FF00u, &img),
              "32-bit BMP decode failed");
        if (img.pixels) {
            CHECK(img.pixels[3] == 0 && img.pixels[0] == 1,
                  "32-bit alpha0 colour not preserved by loader");
            CHECK(!fillcut_pixels_keyed_black(img.pixels, 2, 2),
                  "32-bit alpha0 colour accepted");
            bmp_free(&img);
        }
    }
}

static void test_grid_and_drops(void)
{
    uint8_t img[32 * 32 * 4];
    memset(img, 0, sizeof img);
    /* top half transparent alpha0; bottom half opaque. */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint8_t *p = img + 4 * (y * 32 + x);
            if (y >= 16) { p[0] = 10; p[1] = 20; p[2] = 30; p[3] = 255; }
        }
    fillcut_texinfo ti;
    fillcut_texinfo_build(&ti, img, 32, 32);
    CHECK(ti.valid && ti.cx == 16 && ti.cy == 16, "grid dims");
    CHECK(ti.flags[2 * 16 + 3] & FILLCUT_GRID_ALPHA0, "top transparent cell");
    CHECK(!(ti.flags[10 * 16 + 3] & FILLCUT_GRID_ALPHA0), "bottom opaque cell");
    CHECK(!(ti.flags[7 * 16 + 3] & FILLCUT_GRID_ALPHA0),
          "margin cell just above active half must be unsafe");
    CHECK(!fillcut_grid_uv_box_safe(&ti, FILLCUT_GRID_ALPHA0,
                                    0.1f, 0.2f, 0.8f, 0.8f),
          "box spanning active half accepted");
    CHECK(fillcut_grid_uv_box_safe(&ti, FILLCUT_GRID_ALPHA0,
                                   0.1f, 0.12f, 0.9f, 0.35f),
          "fully transparent top box rejected");
    CHECK(!fillcut_grid_uv_box_safe(&ti, FILLCUT_GRID_ALPHA0,
                                    0.1f, 0.05f, 0.9f, 0.35f),
          "top row touching repeat-wrapped active edge accepted");
    CHECK(!fillcut_grid_uv_box_safe(&ti, FILLCUT_GRID_ALPHA0,
                                    -0.1f, 0.0f, 0.2f, 0.2f),
          "out-of-range uv accepted");

    /* Edge wrap margin: active at texel (31,31) must taint the wrapped
     * last cells at top/left edges too (repeat/mirror). */
    memset(img, 0, sizeof img);
    uint8_t *corner = img + 4 * (31 * 32 + 31);
    corner[0] = corner[1] = corner[2] = 255; corner[3] = 255;
    fillcut_texinfo tw;
    fillcut_texinfo_build(&tw, img, 32, 32);
    CHECK(!(tw.flags[0 * 16 + 0] & (FILLCUT_GRID_ALPHA0 | FILLCUT_GRID_RGB0)),
          "repeat wrap margin did not taint opposite corner cell");
    CHECK(tw.flags[5 * 16 + 5] & FILLCUT_GRID_ALPHA0,
          "interior transparent cell after wrap test");

    /* Triangle-list filter drops only no-op triangles preserving order/bytes. */
    surface_vertex v[6];
    sv(&v[0], 1, 0); sv(&v[1], 1, 0); sv(&v[2], 1, 0);
    sv(&v[3], 1, 0); sv(&v[4], 1, 0); sv(&v[5], 1, 0);
    /* triangle 0 in transparent top area, triangle 1 in opaque bottom */
    v[0].uv[0] = 0.1f; v[0].uv[1] = 0.1f;
    v[1].uv[0] = 0.2f; v[1].uv[1] = 0.1f;
    v[2].uv[0] = 0.1f; v[2].uv[1] = 0.2f;
    v[3].uv[0] = 0.1f; v[3].uv[1] = 0.7f;
    v[4].uv[0] = 0.2f; v[4].uv[1] = 0.7f;
    v[5].uv[0] = 0.1f; v[5].uv[1] = 0.8f;
    v[4].p[0] = 0.25f; /* marker byte difference */
    surface_vertex orig[6];
    memcpy(orig, v, sizeof v);
    unsigned dropped = 0;
    unsigned n = fillcut_filter_triangles(v, 6, SURFACE_OVER, &ti, &dropped);
    CHECK(n == 3 && dropped == 1, "triangle filter n=%u dropped=%u", n, dropped);
    CHECK(memcmp(&v[0], &orig[3], sizeof v[0]) == 0 &&
          memcmp(&v[1], &orig[4], sizeof v[0]) == 0 &&
          memcmp(&v[2], &orig[5], sizeof v[0]) == 0,
          "surviving triangle bytes/order changed");

    /* All-noop triangles drop to zero. */
    surface_vertex all[6];
    memcpy(all, orig, sizeof all);
    for (int i = 0; i < 6; i++) { all[i].uv[0] = 0.15f; all[i].uv[1] = 0.15f; }
    dropped = 0;
    n = fillcut_filter_triangles(all, 6, SURFACE_OVER, &ti, &dropped);
    CHECK(n == 0 && dropped == 2, "all-noop filter n=%u dropped=%u", n, dropped);

    /* ADD blend uses rgb0 and bias/output-zero condition. */
    uint8_t addimg[16 * 16 * 4];
    memset(addimg, 0, sizeof addimg);
    for (int i = 0; i < 16 * 16; i++) {
        addimg[4 * i + 0] = 0; addimg[4 * i + 1] = 0;
        addimg[4 * i + 2] = 0; addimg[4 * i + 3] = 255;
    }
    addimg[4 * (8 * 16 + 8) + 0] = 255;
    fillcut_texinfo ta;
    fillcut_texinfo_build(&ta, addimg, 16, 16);
    CHECK(ta.flags[2 * 16 + 2] & FILLCUT_GRID_RGB0, "add black cell");
    CHECK(!(ta.flags[8 * 16 + 8] & FILLCUT_GRID_RGB0), "add active cell");
    surface_vertex av[3];
    sv(&av[0], 1, 0); sv(&av[1], 1, 0); sv(&av[2], 1, 0);
    av[0].uv[0] = 0.1f; av[0].uv[1] = 0.1f;
    av[1].uv[0] = 0.2f; av[1].uv[1] = 0.1f;
    av[2].uv[0] = 0.1f; av[2].uv[1] = 0.2f;
    dropped = 0;
    n = fillcut_filter_triangles(av, 3, SURFACE_ADD, &ta, &dropped);
    CHECK(n == 0 && dropped == 1, "ADD rgb0 drop failed");
    av[0].bias[0] = 0.25f; av[1].bias[0] = 0.25f; av[2].bias[0] = 0.25f;
    dropped = 0;
    n = fillcut_filter_triangles(av, 3, SURFACE_ADD, &ta, &dropped);
    CHECK(n == 3 && dropped == 0, "ADD with bias must not drop");

    /* Multiply white cell drops only with scale 1/bias 0/haze identity. */
    uint8_t white[16 * 16 * 4];
    memset(white, 255, sizeof white);
    fillcut_texinfo tm;
    fillcut_texinfo_build(&tm, white, 16, 16);
    CHECK(tm.flags[3 * 16 + 3] & FILLCUT_GRID_WHITE, "white cell");
    surface_vertex mv[3];
    sv(&mv[0], 1, 0); sv(&mv[1], 1, 0); sv(&mv[2], 1, 0);
    mv[0].uv[0] = 0.1f; mv[0].uv[1] = 0.1f;
    mv[1].uv[0] = 0.2f; mv[1].uv[1] = 0.1f;
    mv[2].uv[0] = 0.1f; mv[2].uv[1] = 0.2f;
    dropped = 0;
    n = fillcut_filter_triangles(mv, 3, SURFACE_MULTIPLY, &tm, &dropped);
    CHECK(n == 0 && dropped == 1, "multiply white drop failed");
    for (int i = 0; i < 3; i++) mv[i].bias[0] = 0.25f;
    dropped = 0;
    n = fillcut_filter_triangles(mv, 3, SURFACE_MULTIPLY, &tm, &dropped);
    CHECK(n == 0 && dropped == 1,
          "multiply white with nonnegative bias must be no-op");
    for (int i = 0; i < 3; i++) mv[i].bias[0] = -0.25f;
    dropped = 0;
    n = fillcut_filter_triangles(mv, 3, SURFACE_MULTIPLY, &tm, &dropped);
    CHECK(n == 3 && dropped == 0, "multiply negative bias must not drop");
}

static void test_refusal_reasons(void)
{
    fillcut_proof p;
    fillcut_decision d;
    surface_vertex v;
    sv(&v, 1, 0);

    d = fillcut_decide(NULL, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_PROGRAM_MISSING, "null reason");
    p = base_proof(); p.part_a = 0; p.part_b = 0;
    p.keep_prog_mask = 0; p.tint_prog_mask = 0; p.texture_prog_mask = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_STOCK &&
          d.reason == FILLCUT_REFUSE_DISABLED_PART, "disabled reason=%d", d.reason);
    p = base_proof(); p.keep_prog_mask = 0; p.tint_prog_mask = 0; p.texture_prog_mask = 0;
    p.allow_tint = 1; p.tint_const = 0; p.tint_haze_identity = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_PROGRAM_MISSING, "program missing reason=%d", d.reason);
    p = base_proof(); p.target_alpha_unused = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_TARGET_ALPHA, "target alpha reason=%d", d.reason);
    p = base_proof(); p.depth_writes = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_STOCK &&
          d.reason == FILLCUT_REFUSE_DEPTH_WRITE, "depth reason=%d", d.reason);
    p = base_proof(); p.tex.opaque = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_TEXTURE_UNPROVEN, "unproven reason=%d", d.reason);
    p = base_proof(); p.tex.border = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_BORDER, "border reason=%d", d.reason);
    p = base_proof(); p.tex.opaque = 0; p.tex.keyed_black = 1; p.tex.has_mips = 1;
    p.weak_noop = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_STOCK &&
          d.reason == FILLCUT_REFUSE_MIPS, "mips reason=%d", d.reason);
    p = base_proof(); p.alpha_nonzero = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_VERTEX_ALPHA, "vertex alpha reason=%d", d.reason);
    p = base_proof(); p.tex.opaque = 0; p.tex.keyed_black = 1;
    p.weak_noop = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_BLEND_NOOP_PROOF,
          "weak blend reason=%d", d.reason);
    p = base_proof(); p.allow_tint = 1; p.tint_const = 0;
    p.tex.opaque = 0; p.tex.keyed_black = 0;
    p.tint_haze_identity = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_HAZE, "haze reason=%d", d.reason);
    p.tint_haze_identity = 1; p.tint_bias_zero = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_BIAS, "bias reason=%d", d.reason);
    p.tint_bias_zero = 1; p.tint_scale_const = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.reason == FILLCUT_REFUSE_SCALE_NOT_CONSTANT,
          "scale reason=%d", d.reason);

    /* Strong/weak/legacy selection success. */
    p = base_proof(); p.allow_tint = 0;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_KEEP && d.keep_kind == FILLCUT_KEEP_STRONG,
          "strong keep not selected");
    p = base_proof(); p.allow_tint = 0; p.tex.opaque = 0; p.tex.keyed_black = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_KEEP && d.keep_kind == FILLCUT_KEEP_WEAK,
          "weak keep not selected");
    p = base_proof(); p.allow_tint = 0; p.tex.opaque = 0; p.tex.keyed_black = 0;
    p.legacy_alpha_noop = 1;
    d = fillcut_decide(&p, SURFACE_OVER);
    CHECK(d.path == FILLCUT_PATH_KEEP && d.keep_kind == FILLCUT_KEEP_LEGACY,
          "legacy keep not selected");
    /* Part B: tint vs texture_f, all blend factors */
    p = base_proof();
    p.allow_tint = 1;
    d = fillcut_decide(&p, SURFACE_ALPHA_INVERSE);
    CHECK(d.path == FILLCUT_PATH_TEXTURE, "texture_f not selected");
    p.tint_identity = 0; p.tint_color[0] = 0.5f;
    d = fillcut_decide(&p, SURFACE_ALPHA_INVERSE);
    CHECK(d.path == FILLCUT_PATH_TINT, "tint not selected");
    /* Tint weak proof needs depth writes off; strong proof does not. */
    p = base_proof(); p.tex.opaque = 0; p.tex.keyed_black = 1;
    p.allow_tint = 1;
    p.tint_identity = 0; p.tint_color[1] = 0.25f; p.depth_writes = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_STOCK &&
          d.reason == FILLCUT_REFUSE_DEPTH_WRITE,
          "weak tint accepted with depth writes: path=%d reason=%d",
          d.path, d.reason);
    p.tex.opaque = 1; p.tex.keyed_black = 0;
    p.allow_tint = 1;
    d = fillcut_decide(&p, SURFACE_ADD);
    CHECK(d.path == FILLCUT_PATH_TINT, "strong tint rejected depth on");

    /* Pre-prep weak proof (water pass2: fog off, mode 1 bias 0). */
    CHECK(fillcut_prep_weak_noop(SURFACE_ADD, 0, 1, 0, 0),
          "water weak prep proof failed");
    CHECK(fillcut_prep_weak_noop(SURFACE_ADD, 0, 2, 0, 0),
          "mode2 weak prep proof failed");
    CHECK(!fillcut_prep_weak_noop(SURFACE_ADD, 1, 1, 0, 0),
          "fog on accepted weak proof");
    CHECK(!fillcut_prep_weak_noop(SURFACE_ADD, 0, 3, 0, 0),
          "bias mode accepted weak proof");
    CHECK(!fillcut_prep_weak_noop(SURFACE_ADD, 0, 1, 5, 0),
          "table factor accepted weak proof");

    /* Water: 24-bit keyed frame -> weak keep for ADD;
     * mipped or fogged -> refuse; 32-bit alpha0 colour -> refuse. */
    {
        fillcut_proof wp = base_proof();
        wp.allow_tint = 0;
        wp.tex.opaque = 0; wp.tex.keyed_black = 1;
        wp.weak_noop = fillcut_prep_weak_noop(SURFACE_ADD, 0, 1, 0, 0);
        d = fillcut_decide(&wp, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_KEEP && d.keep_kind == FILLCUT_KEEP_WEAK,
              "water weak keep not selected");
        wp.tex.has_mips = 1;
        d = fillcut_decide(&wp, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK && d.reason == FILLCUT_REFUSE_MIPS,
              "mipped water accepted");
        wp.tex.has_mips = 0;
        wp.weak_noop = fillcut_prep_weak_noop(SURFACE_ADD, 1, 1, 0, 0);
        d = fillcut_decide(&wp, SURFACE_ADD);
        CHECK(d.path == FILLCUT_PATH_STOCK &&
              d.reason == FILLCUT_REFUSE_BLEND_NOOP_PROOF,
              "fogged water accepted reason=%d", d.reason);
        wp.tex.keyed_black = 0;
        d = fillcut_decide(&wp, SURFACE_ADD);
        CHECK(d.reason == FILLCUT_REFUSE_TEXTURE_UNPROVEN,
              "32-bit water accepted reason=%d", d.reason);
    }
}

static void test_telemetry(void)
{
    fillcut_stats_reset();
    fillcut_note_draw(FILLCUT_PATH_KEEP, SURFACE_ADD, FILLCUT_CLASS_STAGE,
                      4, 0, 0);
    fillcut_note_draw(FILLCUT_PATH_STOCK, SURFACE_ADD, FILLCUT_CLASS_STAGE,
                      6, 1, FILLCUT_REFUSE_DEPTH_WRITE);
    fillcut_note_draw(FILLCUT_PATH_TINT, SURFACE_OVER, FILLCUT_CLASS_HUD,
                      12, 0, 0);
    fillcut_note_draw(FILLCUT_PATH_TEXTURE, SURFACE_MULTIPLY,
                      FILLCUT_CLASS_SHADOW, 8, 1, 0);
    fillcut_note_drop(5, FILLCUT_CLASS_HUD);
    fillcut_note_water(FILLCUT_PATH_STOCK, 1, (float[]){1, 0.5f, 0.25f},
                       (float[]){0, 0, 0}, 0.5f);
    const fillcut_stats *s = fillcut_stats_get();
    CHECK(s->draws == 4 && s->triangles == 30, "totals %llu %llu",
          (unsigned long long)s->draws, (unsigned long long)s->triangles);
    CHECK(s->keep_draws[SURFACE_ADD] == 1 &&
          s->keep_triangles[SURFACE_ADD] == 4, "keep counters");
    CHECK(s->stock_draws == 1 && s->tint_draws == 1 &&
          s->texture_draws == 1, "path counters");
    CHECK(s->large_draws == 2 && s->large_refused == 1 &&
          s->refuse[FILLCUT_REFUSE_DEPTH_WRITE] == 1, "large/refusal counters");
    CHECK(s->dropped_triangles == 5, "dropped counter");
    CHECK(s->class_draws[FILLCUT_CLASS_HUD][FILLCUT_PATH_TINT] == 1,
          "class counter");
    CHECK(s->water_seen && s->waterdrawcode == 1 &&
          s->water_scale[1] == 0.5f && s->water_bias[0] == 0.0f &&
          s->water_alpha == 0.5f, "water telemetry");
    CHECK(strcmp(fillcut_refuse_name(FILLCUT_REFUSE_DEPTH_WRITE),
                 "depth_write") == 0, "reason name");
    CHECK(strcmp(fillcut_path_name(FILLCUT_PATH_TEXTURE), "texture") == 0,
          "path name");
    fillcut_stats_reset();
    CHECK(fillcut_stats_get()->draws == 0, "reset");
    fillcut_texinfo_cache_reset();
    CHECK(fillcut_texinfo_cache_lookup((const void *)(uintptr_t)1, 16, 16) == NULL,
          "missing grid lookup did not return NULL");
}

int main(void)
{
    test_pixels_and_bmp();
    test_grid_and_drops();
    test_refusal_reasons();
    test_telemetry();
    if (failures) {
        fprintf(stderr, "core proofs: %d failures\n", failures);
        return 1;
    }
    printf("core proofs: PASS (refusals, grid margin, water BMP, telemetry)\n");
    return 0;
}
