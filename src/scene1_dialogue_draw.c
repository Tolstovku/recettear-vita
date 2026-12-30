/*
 * scene1_dialogue_draw.c — opening-prologue dialogue RENDER pass. See the
 * header. Port of the DRAW body of FUN_0046c9a2.
 *
 * Win32-only: the body is D3D8 draw calls (via render_quad + font_draw). The
 * pure-C helpers it depends on (the mirror quad, the box open/close wobble, the
 * reveal-truncation char count) live in render_quad.c / scene1_dialogue_run.c /
 * font_draw.c so the unit suite exercises them on the host.
 *
 * Built incrementally (docs/plans/vectorized-scribbling-backus.md):
 *   Layer 1 (here): the painted 2D background. Standees / box / nameplate / text
 *   land in Layers 2-4. Assets load on the first draw of each script (the sim
 *   tick has no D3D device), keyed by the driver's script generation counter.
 */
#include "scene1_dialogue_draw.h"

#if defined(_WIN32) || defined(__vita__)

#include "render_quad.h"   /* render_quad_* + <d3d8.h> (IDirect3DDevice8) */
#include "story_pictures.h"
#include "sprite.h"        /* sprite_t, sprite_load, sprite_destroy        */
#include "font_draw.h"     /* font_draw_text (glyph blit)                  */
#include "sysassets.h"     /* g_sysassets.data_win_tga — the skip-tip atlas */
#include "scene1_intro_dialogue.h"
#include "scene1_dialogue_run.h"
#include "skip_event.h"    /* skip_event_open() — gate the choice-box draw  */
#include "choice_box.h"    /* choice_box_draw() — the ESC skip prompt       */
#include "title_save_dialog.h" /* title_save_dialog_cursor_render (FUN_00435747) */
#include "x87.h"           /* spill32 / x87_crt_sin / x87_ftol — the flicker */
#include "rng.h"           /* rng_next15() — chr/bg-shake jitter (rmb)      */

#include <string.h>
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
#include "vita/portrait_fast.h"
#endif
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
#include "vita/wide_world.h"
#endif
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
#include "vita/perf_mem.h"
#endif

/* ─── loaded assets (one set per running script) ─────────────────────────
 * Reloaded when the driver's script generation changes (iv1_1 → iv1_2). */
static sprite_t  g_bg[IVE_MAX_NAMES];   /* DAT_073571f0 — bg images (by slot)   */
static int       g_bg_count   = 0;
static sprite_t  g_window;              /* DAT_0735dc30 — bmp/ivent/ive_window.tga */
static sprite_t  g_nameplate;           /* DAT_073a3dd8 — bmp/ivent/chrname.tga    */
static int       g_ui_loaded  = 0;      /* window+nameplate are script-independent */
static unsigned  g_loaded_gen = (unsigned)-1;

static void free_assets(void)
{
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
    portrait_fast_forget();
#endif
    for (int i = 0; i < g_bg_count; i++)
        sprite_destroy(&g_bg[i]);
    memset(g_bg, 0, sizeof g_bg);
    g_bg_count = 0;
    story_pictures_free();
}

/* FUN_0046bf38 (bg subset): load each parsed bg name into its slot. The engine
 * loads ive_window.tga / chrname.tga / chr graphics here too — added with the
 * box (Layer 3) and standee (Layer 2) passes. Proprietary art, loaded from the
 * user's install via the storage layer; never redistributed. */
static void ensure_assets(IDirect3DDevice8 *dev, const struct ive_program *prog)
{
    /* The window-frame + nameplate textures are the same for every script
     * (FUN_0046bf38 loads them unconditionally); load once. */
    if (!g_ui_loaded) {
        sprite_load(dev, "bmp/ivent/ive_window.tga", 0x200, 0x200, &g_window);
        sprite_load(dev, "bmp/ivent/chrname.tga",    0x200, 0x200, &g_nameplate);
        g_ui_loaded = 1;
    }

    unsigned gen = scene1_intro_dialogue_generation();
    if (gen == g_loaded_gen)
        return;
    free_assets();

    int n = prog->n_bg;
    if (n > IVE_MAX_NAMES) n = IVE_MAX_NAMES;
    for (int i = 0; i < n; i++) {
        /* Engine expects 0x400×0x200 (1024×512); sprite_load keeps the decoded
         * native size for UV normalisation (src is divided by s->width/height). */
        if (sprite_load(dev, prog->bg[i], 0x400, 0x200, &g_bg[i]))
            g_bg_count = i + 1;
    }

    /* chr standee graphics (FUN_0046bf38 third loop): each registered grp name
     * → its slot, with the script-declared W,H as the expected dims. */
    story_pictures_load(dev, prog);
    g_loaded_gen = gen;
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_mem_event("story");
#endif
}

/* ─── background (FUN_0046c9a2 lines 75-127) ─────────────────────────────── */
/* lighton's flicker (FUN_0046c9a2, after the bg inside its DAT_073a3df0 block):
 * system.bmp's white (1,1)-(7,7) over the screen at alpha ftol((sin(++n ·
 * rate) + 1) · depth) clamped 0..255, n = DAT_073a3e3c — a render-side counter
 * never reset (debt-gameover-restart f25500: the game over's spotlight) */
static int32_t s_light_ctr;   /* DAT_073a3e3c */

static void draw_light(IDirect3DDevice8 *dev, const struct ive_runtime *rt)
{
    if (rt->scene.bg_fade == 0)       /* DAT_073a3df4 */
        return;
    float a = spill32((float)++s_light_ctr);
    a = spill32((long double)a * g_ive_light_freq);
    a = spill32(x87_crt_sin((double)a));
    int v = x87_ftol(((long double)a + 1.0) * g_ive_light_amp);
    if (v > 255) v = 255;
    if (v < 0) v = 0;
    const sprite_t *sys = &g_sysassets.system_bmp;
    if (sys->tex == NULL)
        return;
    const float dst[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
    const float src[4] = { 1.0f, 1.0f, 7.0f, 7.0f };
    render_quad_bind(dev, sys);
    render_quad_add(dst, src, sys->width, sys->height, 0xffffffu | ((uint32_t)v << 24));
    render_quad_flush(dev);
}

static void draw_background(IDirect3DDevice8 *dev,
                            const struct ive_runtime *rt,
                            const struct ive_program *prog)
{
    if (prog->n_bg <= 0)              /* DAT_073a3df0 — no bg set */
        return;
    int idx = rt->scene.bg_index;    /* DAT_073a6d90 */
    if (idx < 0 || idx >= g_bg_count || g_bg[idx].tex == NULL) {
        draw_light(dev, rt);
        return;
    }
    const sprite_t *bg = &g_bg[idx];
    render_quad_bind(dev, bg);

    if (rt->scene.bg_scroll == 0 && rt->scene.bg_mode == 0) {
        /* Static: one full-screen quad, sampling the left 640×480. */
        const float dst[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
        const float src[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
        render_quad_add(dst, src, bg->width, bg->height, 0xffffffffu);
    } else {
        /* Scroll: three 1024-wide tiles offset by bg_scroll/1000. bg-shake
         * (rmb:a,_): one RNG draw (NOT per-tile) jitters the shared tile Y by
         * (rng_next15()&0x1f)-16 while shake_bg is live (engine FUN_0046c9a2
         * L67507). Only the scroll path shakes — the static bg above does not.
         * Untested: the scroll path is unexercised until a scrolling
         * prologue bg is exercised; the prologue caps are static. */
        int sx = rt->scene.bg_scroll / 1000;
        float sy = 0.0f;
        if (rt->scene.shake_bg != 0)
            sy = (float)((int)(rng_next15() & 0x1f) - 16);
        for (int t = -1; t <= 1; t++) {
            const float x = (float)(sx + t * 0x400);
            const float dst[4] = { x, sy, 1024.0f, 480.0f };
            const float src[4] = { 0.0f, 0.0f, 1024.0f, 480.0f };
            render_quad_add(dst, src, bg->width, bg->height, 0xffffffffu);
        }
    }
    render_quad_flush(dev);
    draw_light(dev, rt);
}

#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
/* ─── figures on a wide picture ──────────────────────────────────────────
 * The scripts park a figure just outside the 4:3 picture and slide it to its
 * place.  Wide shows logical x -103.5..743.5, so the drawn x is stretched
 * outside the span of the figure's resting places: a figure that 4:3 hides is
 * hidden here too, it takes the same ticks and it rests on the same spot.
 * Built once per script from its commands; script state is only read. */
#define WIDE_EDGE_L (-104.0f)
#define WIDE_EDGE_R 744.0f

struct wide_path { float rest_l, rest_r, k_l, k_r; };
static struct wide_path g_wide_path[IVE_STANDEE_COUNT];
static int      g_wide;                          /* this picture is wide */
static unsigned g_wide_path_gen = (unsigned)-1;

/* first and past-the-last drawn column of the 512-wide figures, by the number
 * their file name starts with; news_messe is iv0_8's running headline.
 * A mirrored figure swaps its margins. */
static void wide_art_span(const struct ive_program *prog, int g, int mirrored, float *l, float *r)
{
    static const int16_t k_span[13][2] = {
        {   0, 512 }, { 157, 380 }, { 117, 412 }, { 145, 423 }, { 123, 441 },
        { 146, 378 }, { 164, 377 }, {  83, 418 }, { 134, 399 }, { 114, 430 },
        {  65, 458 }, { 128, 397 }, { 104, 454 },
    };
    const char *slash = strrchr(prog->chrname[g], '/');
    const char *n = slash ? slash + 1 : prog->chrname[g];
    *l = 0.0f;
    *r = (float)prog->chr_w[g];
    if (strncmp(n, "news_messe", 10) == 0) {
        *l = 35.0f;
        *r = 584.0f;
    } else if (prog->chr_w[g] == 512 && n[0] >= '0' && n[0] <= '9' && n[1] >= '0' && n[1] <= '9') {
        const int id = (n[0] - '0') * 10 + (n[1] - '0');
        if (id < 13) {
            *l = (float)k_span[id][0];
            *r = (float)k_span[id][1];
        }
    }
    if (mirrored) {
        const float ml = (float)prog->chr_w[g] - *r;
        *r = (float)prog->chr_w[g] - *l;
        *l = ml;
    }
}

static int wide_is_figure(const struct ive_program *prog, int g)
{
    return g >= 0 && g < prog->n_chrname && g < IVE_MAX_NAMES &&
           prog->chr_w[g] >= 512 && prog->chr_w[g] <= 640;
}

static void wide_paths_build(const struct ive_program *prog)
{
    const unsigned gen = scene1_intro_dialogue_generation();
    if (gen == g_wide_path_gen)
        return;
    g_wide_path_gen = gen;
    for (int i = 0; i < IVE_STANDEE_COUNT; i++)
        g_wide_path[i] = (struct wide_path){ 0.0f, 0.0f, 1.0f, 1.0f };
    for (int c = 0; c < prog->n_cmds; c++) {
        const int n = prog->cmds[c].a1;
        if (prog->cmds[c].op != IVE_OP_CHR_ANIM || n < 0 || n >= IVE_STANDEE_COUNT ||
            !wide_is_figure(prog, prog->cmds[c].a2))
            continue;
        int first = 1;                           /* do each figure once */
        for (int k = 0; k < c && first; k++)
            if (prog->cmds[k].op == IVE_OP_CHR_ANIM && prog->cmds[k].a1 == n &&
                wide_is_figure(prog, prog->cmds[k].a2))
                first = 0;
        if (!first)
            continue;
        /* A slot can show several figures: the narrowest margins find the
         * parking places, and the steepest stretch any of them needs wins. */
        float al = 0.0f, ar = 640.0f, step = 2.0f;
        int facing = 0;                          /* bit 0 as painted, bit 1 mirrored */
        for (int k = 0; k < prog->n_cmds; k++)
            if (prog->cmds[k].op == IVE_OP_CHR_DIR && prog->cmds[k].a1 == n)
                facing |= prog->cmds[k].a2 == 1 ? 2 : 1;
        if (facing == 0) facing = 1;
        for (int k = 0; k < prog->n_cmds; k++) {
            const struct ive_cmd *m = &prog->cmds[k];
            if (m->a1 != n) continue;
            if (m->op == IVE_OP_CHR_ANIM && wide_is_figure(prog, m->a2)) {
                for (int d = 0; d < 2; d++) {
                    float l, r;
                    if (!(facing & (1 << d))) continue;
                    wide_art_span(prog, m->a2, d, &l, &r);
                    if (l > al) al = l;
                    if (r < ar) ar = r;
                }
            } else if (m->op == IVE_OP_CHR_SPEED) {
                const float s = (float)(m->a2 & 0xffff) / 1000.0f;
                if (s > step) step = s;
            }
        }
        /* resting places, and the nearest parking place on each side */
        float rl = 1e6f, rr = -1e6f, pl = -1e6f, pr = 1e6f;
        for (int k = 0; k < prog->n_cmds; k++) {
            const struct ive_cmd *m = &prog->cmds[k];
            if (m->a1 != n || (m->op != IVE_OP_CHR_MOVE_X && m->op != IVE_OP_CHR_MOVETO_X))
                continue;
            const float x = (float)m->a2;
            if (x + ar <= 100.0f) {
                if (x > pl) pl = x;
            } else if (x + al >= 600.0f) {
                if (x < pr) pr = x;
            } else {
                if (x < rl) rl = x;
                if (x > rr) rr = x;
            }
        }
        if (rl > rr) {                           /* passes through, or never comes in */
            rl = rr = ((pl < -1e5f ? -512.0f : pl) + (pr > 1e5f ? 640.0f : pr)) * 0.5f;
        } else {                                 /* a slide stops within one step */
            rl -= step;
            rr += step;
        }
        struct wide_path *p = &g_wide_path[n];
        p->rest_l = rl;
        p->rest_r = rr;
        for (int k = 0; k < prog->n_cmds; k++) {
            const struct ive_cmd *m = &prog->cmds[k];
            if (m->op != IVE_OP_CHR_ANIM || m->a1 != n || !wide_is_figure(prog, m->a2))
                continue;
            for (int d = 0; d < 2; d++) {
                float l, r;
                if (!(facing & (1 << d))) continue;
                wide_art_span(prog, m->a2, d, &l, &r);
                /* hidden by 4:3 from here on, or from its parking place on */
                const float hl = -r > pl ? -r : pl, hr = 640.0f - l < pr ? 640.0f - l : pr;
                if (hl < rl) {
                    const float q = (rl - (WIDE_EDGE_L - r)) / (rl - hl);
                    if (q > p->k_l) p->k_l = q;
                }
                if (hr > rr) {
                    const float q = ((WIDE_EDGE_R - l) - rr) / (hr - rr);
                    if (q > p->k_r) p->k_r = q;
                }
            }
        }
    }
}

/* A figure's drawn x and width.  Smaller pictures (sweat drops, cards) keep
 * their place; plain screen fills and iv0_8's news strip span the width. */
static void wide_standee_span(const struct ive_program *prog, int i, int g, float *x, float *w)
{
    if (prog->chr_w[g] == 640 && *x == 0.0f &&
        (prog->chr_h[g] == 480 || strstr(prog->chrname[g], "news_bg") != NULL)) {
        *x = VITA_WIDE_WORLD_FULL_LOGICAL_X;
        *w = VITA_WIDE_WORLD_FULL_LOGICAL_W;
    } else if (wide_is_figure(prog, g)) {
        const struct wide_path *p = &g_wide_path[i];
        if (*x < p->rest_l && p->k_l > 1.0f)
            *x = p->rest_l + (*x - p->rest_l) * p->k_l;
        else if (*x > p->rest_r && p->k_r > 1.0f)
            *x = p->rest_r + (*x - p->rest_r) * p->k_r;
    }
}
#endif
/* ─── character standees (FUN_0046c9a2 lines 153-209) ────────────────────── */
static void draw_standees(IDirect3DDevice8 *dev,
                          const struct ive_runtime *rt,
                          const struct ive_program *prog)
{
    for (int i = 0; i < IVE_STANDEE_COUNT; i++) {
        const struct ive_standee *s = &rt->scene.standees[i];
        if (s->field[IVE_ST_ACTIVE] == 0)              /* not displayed */
            continue;
        int g = s->field[IVE_ST_GRAPHIC];
        if (g < 0 || g >= prog->n_chrname || prog->chrname[g][0] == '\0')
            continue;                                  /* no graphic registered */
        const sprite_t *tex = story_picture(g);
        if (tex == NULL)
            continue;                                  /* texture failed to load */
        float w = (float)prog->chr_w[g];
        float h = (float)prog->chr_h[g];
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
        /* a large figure on the picture comes from graphics memory */
        if (tex->width == 512 && tex->height == 512 &&
            ive_word_f(s->field[1]) > -512.0f && ive_word_f(s->field[1]) < 640.0f)
            tex = portrait_fast_pick(tex, i & 1, g);
#endif

        render_quad_bind(dev, tex);

        /* Colour: ftol the 4 channel floats, repack exactly as the engine does
         * (color = ch18<<24 | ch15<<16 | ch16<<8 | ch17). */
        int c15 = (int)ive_word_f(s->field[15]);
        int c16 = (int)ive_word_f(s->field[16]);
        int c17 = (int)ive_word_f(s->field[17]);
        int c18 = (int)ive_word_f(s->field[18]);
        uint32_t color = ((uint32_t)c18 << 24) | ((uint32_t)c15 << 16)
                       | ((uint32_t)c16 << 8)  |  (uint32_t)c17;

        /* Blend mode (field 27): >=2 = additive (SRCALPHA/ONE), else normal
         * (SRCALPHA/INVSRCALPHA); bit0 picks COLOROP ADD vs MODULATE. */
        int blend = s->field[IVE_ST_BLEND];
        if (blend >= 2) {
            IDirect3DDevice8_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_ONE);
            IDirect3DDevice8_SetRenderState(dev, D3DRS_SRCBLEND,  D3DBLEND_SRCALPHA);
        } else {
            IDirect3DDevice8_SetRenderState(dev, D3DRS_SRCBLEND,  D3DBLEND_SRCALPHA);
            IDirect3DDevice8_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        }
        IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP,
            (blend & 1) ? D3DTOP_ADD : D3DTOP_MODULATE);

        /* dst (x = field1, y = field2). chr-shake (rmb:_,b): while the
         * countdown is live, jitter Y by (rng_next15()&0x1f)-16 — one RNG draw
         * per DRAWN standee, in draw order (engine FUN_0046c9a2 L67606). X is
         * NOT jittered. engine-quirks §105. */
        float y = (float)(int)ive_word_f(s->field[2]);
        if (rt->scene.shake_chr != 0)
            y += (float)((int)(rng_next15() & 0x1f) - 16);
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
        float dst[4] = { ive_word_f(s->field[1]), y, w + 0.5f, h + 0.5f };
        if (g_wide) wide_standee_span(prog, i, g, &dst[0], &dst[2]);
#else
        const float dst[4] = { ive_word_f(s->field[1]), y, w + 0.5f, h + 0.5f };
#endif
        const float src[4] = { 0.0f, 0.0f, w, h };
        if (s->field[IVE_ST_MIRROR] == 1)
            render_quad_add_mirrored(dst, src, tex->width, tex->height, color);
        else
            render_quad_add(dst, src, tex->width, tex->height, color);
        render_quad_flush(dev);
    }
}

/* The reveal speed DAT_005c78dc (g_ive_reveal_speed): ive_scene_state_reset
 * loads it from DAT_005c78e0[Message Speed DAT_056e5784] = {16, 32, 1024}. */

/* FUN_00405a52 — draw one text row truncated to `max_chars` logical (SJIS-aware)
 * characters; returns the engine's char count (iVar3: chars before the final).
 * The truncated row is rendered via font_draw_text_fade at scale 1.0 — which
 * equals FUN_0047d464's 0.65·(76/100) glyph scale (the font-size global
 * _DAT_0052912c defaults to 76, the same 0.76 baked into font_draw_text) —
 * with max_chars as the per-CHAR reveal-fade budget (FUN_0047d464's param_6):
 * char i draws at alpha·clamp((max_chars−i)·0.2, ..1.0], so the trailing ~5
 * revealed chars ramp 0.2/0.4/0.6/0.8/1.0 — the typewriter fade-in. */
static int dialogue_draw_row(IDirect3DDevice8 *dev, float x, float y,
                             const char *row, uint32_t color, int max_chars)
{
    char buf[256];
    int i1 = 0, i2 = 0, i3 = 0;
    if (max_chars != 0 && row[0] != '\0') {
        for (;;) {
            if (i3 < max_chars) buf[i2] = row[i1];
            if ((signed char)row[i1] < 1) {          /* SJIS lead / control → 2 bytes */
                if (i3 < max_chars) { buf[i2 + 1] = row[i1 + 1]; i2 += 2; }
                i1 += 2;
            } else {
                i1 += 1;
                if (i3 < max_chars) i2 += 1;
            }
            if (row[i1] == '\0') break;
            i3 += 1;
        }
    }
    buf[i2] = '\0';
    font_draw_text_fade(dev, x, y, buf, color, 1.0f, max_chars);
    return i3;
}

/* ─── dialogue window box + text (FUN_0046c9a2 lines 210-388) ───────────────
 * The box and the glyph text share `local_c` (the speaker-relative centre), so
 * they're ported together to mirror the engine's flow. */
static void draw_box_and_text(IDirect3DDevice8 *dev, const struct ive_runtime *rt,
                              const struct ive_program *prog)
{
    if (g_window.tex == NULL)
        return;

    /* Top banner (windowset; DAT_005c797c >= 0). Rare in the prologue. */
    int wctr = rt->scene.window_open_ctr;
    if (wctr >= 0) {
        render_quad_bind(dev, &g_window);
        const float dst[4] = { 0.0f, (float)((0x78 - wctr) * 4), 640.0f, 160.0f };
        const float src[4] = { 0.0f, 0.0f, 640.0f, 160.0f };
        render_quad_add(dst, src, g_window.width, g_window.height, 0xffffffffu);
        render_quad_flush(dev);
    }

    float local_c = 16.0f;                     /* engine default (line 224) */
    int box_open  = rt->box_open;              /* DAT_073a3e14 */
    int mode      = rt->scene.box_pos_mode;    /* DAT_005c7984 */

#ifdef __vita__
    /* Presentation only. Keep script timing, waits and text reveal unchanged. */
    if (dev->bridge_dialogue_box && mode != 2) box_open = 15;
#endif
    if (box_open >= 1) {
        float sx = 1.0f, sy = 1.0f;
        int alpha = 0xff;
        ive_box_scale(box_open, &sx, &sy, &alpha, rt->line_row < 0);

        /* Centre reference: half the speaker standee's graphic width + its x ±
         * its centre offset (field 7). */
        int spk = rt->speaker;
        if (spk >= 0 && spk < IVE_STANDEE_COUNT) {
            const struct ive_standee *s = &rt->scene.standees[spk];
            int g = s->field[IVE_ST_GRAPHIC];
            float halfw = (g >= 0 && g < prog->n_chrname) ? (float)(prog->chr_w[g] / 2) : 0.0f;
            float x   = ive_word_f(s->field[1]);
            float ctr = ive_word_f(s->field[7]);
            local_c = (s->field[12] == 0) ? (halfw + x + ctr) : (halfw + x - ctr);
        } else {
            local_c = 0.0f;
        }

        float off    = (float)rt->scene.box_pos_off;
        uint32_t col = ((uint32_t)alpha << 24) | 0xffffffu;
        float dy     = (off + 88.0f) - sy * 88.0f;
        render_quad_bind(dev, &g_window);

        if (mode == 2) {
            /* text-only narration box — no frame body (0x46d300) */
            local_c -= 32.0f;
        } else if (mode == -1) {                  /* left-aligned */
            local_c = (local_c - 416.0f) + 32.0f;
            const float dst[4] = { (local_c + 208.0f) - sx * 208.0f, dy, sx * 416.0f, sy * 176.0f };
            const float src[4] = { 0.0f, 0.0f, 416.0f, 176.0f };
            render_quad_add(dst, src, g_window.width, g_window.height, col);
            render_quad_flush(dev);
        } else if (mode != 0) {                   /* mirrored frame */
            local_c -= 32.0f;
            const float dst[4] = { (local_c + 208.0f) - sx * 208.0f, dy, sx * 416.0f, sy * 176.0f };
            const float src[4] = { 0.0f, 0.0f, 416.0f, 176.0f };
            render_quad_add_mirrored(dst, src, g_window.width, g_window.height, col);
            render_quad_flush(dev);               /* MUST flush — else the next bind
                                                   * (nameplate) draws this box quad
                                                   * with the wrong texture. */
        } else {                                  /* mode 0 — centre box, lower strip */
            local_c -= 64.0f;
            const float dst[4] = { (local_c + 208.0f) - sx * 208.0f, dy, sx * 416.0f, sy * 176.0f };
            const float src[4] = { 0.0f, 176.0f, 416.0f, 352.0f };
            render_quad_add(dst, src, g_window.width, g_window.height, col);
            render_quad_flush(dev);
        }
        local_c += 80.0f;                         /* LAB_0046d30c */

        /* ── speaker nameplate + next-line arrow (lines 283-345) ── */
        int nalpha = (box_open - 4) * 0x3c;       /* (box_open-4)*60, clamp 255 */
        if (nalpha > 0xff) nalpha = 0xff;
        /* bVar1: mode 0 + non-choice draws NO nameplate (the centre box has no
         * name tab); every other mode does. */
        int draw_plate = !(mode == 0 && rt->scene.choice_mode < 0);
        if (mode != 2 && rt->line_row >= 0 && nalpha > 0) {
            uint32_t ncol = ((uint32_t)nalpha << 24) | 0xffffffu;

            if (draw_plate && g_nameplate.tex) {
                float sl, st, sr, sb;
                if (rt->scene.choice_mode < 0) {  /* name image from the 7-tall grid */
                    int idx = rt->portrait;       /* DAT_073a3e10 */
                    int col = idx / 7;
                    float ty = (float)((idx % 7) * 32);
                    if (idx > 0x15) {
                        col = (idx - 0x16) / 8;
                        ty  = (float)(((idx - 0x16) % 8) << 5) + 256.0f;
                    }
                    float tx = (float)(col * 128);
                    sl = tx; st = ty; sr = tx + 128.0f; sb = ty + 32.0f;
                } else {                          /* choice prompt cell */
                    sl = 640.0f; st = 224.0f; sr = 768.0f; sb = 256.0f;
                }
                float nx = (mode == 1) ? (local_c + 72.0f) : (local_c + 56.0f);
                float ny = (float)(rt->scene.box_pos_off + 0xc);
                const float dst[4] = { nx, ny, 128.0f, 32.0f };
                const float src[4] = { sl, st, sr, sb };
                render_quad_bind(dev, &g_nameplate);
                render_quad_add(dst, src, g_nameplate.width, g_nameplate.height, ncol);
                render_quad_flush(dev);
            }

            /* the blinking next-line arrow: DAT_073a3e04 as the previous frame's
             * text pass left it (this frame's pass, below, publishes the next) —
             * a line that finishes revealing shows its arrow one frame later
             * (debt-gameover-restart f25000); DAT_073a3e0c steps while it shows */
            struct ive_scene_state *ds = scene1_intro_dialogue_draw_state();
            if (ds != NULL && ds->drawn_revealed != 0 && g_window.tex) {
                int cell = (ds->blink / 5) % 0x14;
                if (cell > 4) cell = 0;
                ds->blink++;
                float nx = local_c + 256.0f;
                float ny = (float)(rt->scene.box_pos_off + 0x68);
                const float dst[4] = { nx, ny, 64.0f, 64.0f };
                const float src[4] = { 416.0f, (float)(cell << 6), 480.0f, (float)((cell + 1) * 0x40) };
                render_quad_bind(dev, &g_window);
                render_quad_add(dst, src, g_window.width, g_window.height, ncol);
                render_quad_flush(dev);
            }
        }
    }

    /* ── glyph text (lines 350-388) ── */
    if (rt->line_row < 0)
        return;
    {   /* the pass's DAT_073a3e04 (the tick's ive_completion computed it) */
        struct ive_scene_state *ds = scene1_intro_dialogue_draw_state();
        if (ds != NULL) ds->drawn_revealed = rt->revealed;
    }
    float budget = (float)((rt->reveal - 4) * g_ive_reveal_speed) / 32.0f;
    if (budget <= 0.0f)
        return;
    float base_y = (float)rt->scene.box_pos_off + 48.0f;
    float text_x = local_c - 16.0f;
    uint32_t color = (rt->scene.choice_mode >= 0) ? 0xffffff00u : 0xffffffffu;
    float row_y = 0.0f;
    for (int r = 0; r < rt->line_rows; r++) {
        int gi = rt->line_row + r;
        if (gi < 0 || gi >= IVE_MAX_ROWS) break;
        int max_chars = (int)budget;
        /* Reveal fade is PER CHARACTER, inside the row drawer (FUN_0047d464:
         * the budget is reloaded per glyph at 0x47d528 and decremented at
         * 0x47d60e — the earlier per-ROW reading of a278101 misread the init
         * at 0x47d4d4 as the only load).  dialogue_draw_row passes max_chars
         * as the fade budget; the row's color goes through untouched. */
        int consumed = dialogue_draw_row(dev, text_x, row_y + base_y + 8.0f,
                                         prog->glyph[gi], color, max_chars);
        budget -= (float)consumed;
        if (budget <= 0.0f) break;
        row_y += 30.0f;                           /* 0x1e */
    }
}

/* ─── the script fade (FUN_0046c9a2 after the text, DAT_073a6da4) ───────────
 * system.bmp's (1,1)-(7,7) over the screen in the fade colour, its alpha the
 * colour's times 255·t/n rising (1 / 3) or 255 − 255·t/n falling (2 / 4),
 * t = DAT_073a3e40, n = DAT_073a6dac (dungeon3-run f34600: black) */
static void draw_fade(IDirect3DDevice8 *dev, const struct ive_runtime *rt)
{
    const int m = rt->scene.choice_fade;
    const int n = rt->scene.fade_frames;
    if (m == 0 || n == 0)              /* retail divides by n */
        return;
    int v = (m == 1 || m == 3) ? 255 * rt->scene.fade_ctr / n : 255 - 255 * rt->scene.fade_ctr / n;
    if (v > 255) v = 255;
    if (v < 0) v = 0;
    const uint32_t c = rt->scene.fade_color;
    const uint32_t a = (uint32_t)(v * (int)(c >> 24) / 255);
    const sprite_t *sys = &g_sysassets.system_bmp;
    if (sys->tex == NULL)
        return;
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
    const float dst[4] = { g_wide ? VITA_WIDE_WORLD_FULL_LOGICAL_X : 0.0f, 0.0f,
                           g_wide ? VITA_WIDE_WORLD_FULL_LOGICAL_W : 640.0f, 480.0f };
#else
    const float dst[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
#endif
    const float src[4] = { 1.0f, 1.0f, 7.0f, 7.0f };
    render_quad_bind(dev, sys);
    render_quad_add(dst, src, sys->width, sys->height, (c & 0xffffffu) | a << 24);
    render_quad_flush(dev);
}

/* ─── "ESC Key Event Skip" tip (FUN_0046c9a2 lines 67831-67843, the draw tail) ─
 * The very last quad of the draw: a fixed bottom strip from data_win.tga,
 * gated on `DAT_073a3e18 > 1` (≥2 dialogue frames elapsed) AND
 * `DAT_073a6db0 == 0` (no skipoff: FUN_0046d8fc, IDA's FUN_0046d900). The
 * texture is the boot-time system atlas g_sysassets.data_win_tga, so no
 * per-script load is needed. src (288,384)-(488,416) → dst (440,440) 200×32. */
static void draw_skip_tip(IDirect3DDevice8 *dev, const struct ive_runtime *rt)
{
    if (rt->scene.skip_prompt <= 1 || rt->scene.skip_disable != 0)
        return;
    sprite_t *tip = &g_sysassets.data_win_tga;
    if (tip->tex == NULL)
        return;
    const float dst[4] = { 440.0f, 440.0f, 200.0f, 32.0f };
    const float src[4] = { 288.0f, 384.0f, 488.0f, 416.0f };
    render_quad_bind(dev, tip);
    render_quad_add(dst, src, tip->width, tip->height, 0xffffffffu);
    render_quad_flush(dev);
}

/* A figure on the screen whose picture failed to load gets a few more chances. */
static void retry_standees(IDirect3DDevice8 *dev, const struct ive_runtime *rt,
                           const struct ive_program *prog)
{
    for (int i = 0; i < IVE_STANDEE_COUNT; i++) {
        const struct ive_standee *s = &rt->scene.standees[i];
        const int g = s->field[IVE_ST_GRAPHIC];
        if (s->field[IVE_ST_ACTIVE] == 0 || story_picture(g) != NULL) continue;
        if (!story_picture_retry(dev, prog, g)) continue;
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
        portrait_fast_forget();     /* the new pixels can have an old address */
#endif
    }
}

void scene1_dialogue_draw(IDirect3DDevice8 *dev)
{
    const struct ive_runtime *rt = scene1_intro_dialogue_runtime();
    if (rt == NULL)
        return;   /* no active script — nothing to draw */
    const struct ive_program *prog = scene1_intro_dialogue_program();
    if (prog == NULL)
        return;

    ensure_assets(dev, prog);
    retry_standees(dev, rt, prog);

#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
    /* Only a room picture that is wide has the 4:3 clip open: 0 on every 4:3
     * picture and in every other scene, which stay stock. */
    g_wide = vita_wide_world_unclip_begin(dev);
    if (g_wide) wide_paths_build(prog);
#endif
    render_quad_state_setup(dev);   /* FUN_0049b425 — 2D alpha-blend preset */
    draw_background(dev, rt, prog);
    draw_standees(dev, rt, prog);
    draw_box_and_text(dev, rt, prog);
    draw_fade(dev, rt);
    draw_skip_tip(dev, rt);
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
    if (g_wide) vita_wide_world_unclip_end(dev);
    g_wide = 0;
#endif

    /* FUN_0046c090 tail: when the ESC skip prompt is open (DAT_073a3dec==1),
     * the engine draws the choice box (FUN_0043537e + FUN_00435747) over the
     * dialogue. The box freezes the dialogue tick (sim.c), so `rt` is the
     * settled line underneath.  The cursor is the explicit pair member —
     * choice_box_draw no longer draws it inline (retail-site structure,
     * RE §21.26). */
    if (skip_event_open()) {
        choice_box_draw(dev);
        title_save_dialog_cursor_render(dev);
    }

    /* Remaining Layer 4: rmb screen-shake RNG reads. */
}

#endif /* _WIN32 */
