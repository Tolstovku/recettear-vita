#include <vita2d.h>
#include <math.h>
#include "backdrop.h"
#include "depth.h"
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "gpu_late_cut.h"
#endif
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
#include "quad.h"
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
#include "wide_world.h"
#endif
#endif

vita_depth_state vita_depth;
#include "pause_blur.h"

/* vita2d uses a fixed 960x544 orthographic matrix. Keep the targets at
 * display size and use the upper left 640x256 of the reduction target. */
static vita2d_texture *small, *composite, *release_target;
static int ready, capturing, captured, rise_ready;
static int rise_tick, wobble_alpha;
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
static int rise_stepped;
#endif
static vita2d_texture *fx_target;
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
static int direct_wobble;
#endif

void vita_backdrop_free(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain GPU targets while scene lifecycle is unsafe */
#endif
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        if (small) (void)frame_pipeline_retire_texture(small);
        if (composite) (void)frame_pipeline_retire_texture(composite);
        if (release_target) (void)frame_pipeline_retire_texture(release_target);
    } else {
        if (small) vita2d_free_texture(small);
        if (composite) vita2d_free_texture(composite);
        if (release_target) vita2d_free_texture(release_target);
    }
#else
    if (small) vita2d_free_texture(small);
    if (composite) vita2d_free_texture(composite);
    if (release_target) vita2d_free_texture(release_target);
#endif
    small = composite = release_target = NULL;
    fx_target = NULL;
    ready = capturing = captured = wobble_alpha = rise_tick = rise_ready = 0;
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    rise_stepped = 0;
#endif
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
    direct_wobble = 0;
#endif
}

static vita2d_texture *target(void)
{
    vita2d_texture *t = vita2d_create_empty_texture_rendertarget(
        960, 544, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8);
    if (t) vita2d_texture_set_filters(t, SCE_GXM_TEXTURE_FILTER_LINEAR,
                                       SCE_GXM_TEXTURE_FILTER_LINEAR);
    return t;
}

#if defined(VITA_PAUSE_EARLY) && VITA_PAUSE_EARLY
/* Creating the two pause targets costs about 100 ms.  Do it before the first
 * frame instead of on the first pause.  The stock path still creates whatever
 * is missing, and frees them at the same points. */
int vita_backdrop_prepare(void)
{
    if (!small) small = target();
    if (!composite) composite = target();
    return small && composite;
}
#endif

/* Sample captured scenes and the blurred composite with constant alpha 1.0,
 * matching Windows D3DFMT_X8R8G8B8 (RT#56) and preventing 12-tap alpha decay. */
static void opaque_view(vita2d_texture *out, const vita2d_texture *src)
{
    *out = *src;
    sceGxmTextureSetFormat(&out->gxm_tex, SCE_GXM_TEXTURE_FORMAT_X8U8U8U8_1BGR);
}

static int wrap_prior(vita2d_texture *prior)
{
    void *fb = vita2d_get_current_fb();
    if (!fb || sceGxmTextureInitLinear(&prior->gxm_tex, fb,
            SCE_GXM_TEXTURE_FORMAT_X8U8U8U8_1BGR, 960, 544, 1) < 0) return -1;
    vita2d_texture_set_filters(prior, SCE_GXM_TEXTURE_FILTER_LINEAR,
                               SCE_GXM_TEXTURE_FILTER_LINEAR);
    return 0;
}

/* libvita2d draws a triangle to clear. Give it an unconditional
 * depth write, independent of the last overlay or payment screen. */
void vita_clear_target(void)
{
    SceGxmContext *ctx = vita2d_get_context();
    sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetBackDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    vita2d_clear_screen();
    vita_depth_set(0,0);
}

static void begin_target(vita2d_texture *t, uint32_t argb)
{
    vita2d_pool_reset();
    vita2d_start_drawing_advanced(t, 0);
    vita2d_set_clear_color(RGBA8((argb>>16)&255, (argb>>8)&255, argb&255, 255));
    vita_clear_target();
}

static void finish_target(void)
{
    vita2d_end_drawing();
    vita2d_wait_rendering_done();
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_note_raw_finish();
#endif
}

/* Called before the normal display scene. Ramp 2 captures the scene into
 * composite (matching Windows RT#56 before later overlays). Ramp 3 builds the
 * 2-pass radial blur from that capture. Ramps 3..12 carry the prior frame. */
int vita_backdrop_begin(int ramp, int action, int plain)
{
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#endif
    if (plain) {
        /* sfnouse (DAT_0438b1b0 == 1): GOG 454835 skips the ramp-2 capture
         * and 454191 draws a system.bmp tint over the prior frame, which
         * ramps 3..12 leave uncleared. Restore only that prior frame. */
        ready = capturing = captured = 0;
        if (ramp < 3 || ramp > 12) return 0;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_fallback();
#endif
        vita2d_texture prior = {0};
        if (wrap_prior(&prior) < 0) return -1;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_start_drawing();
#else
        vita2d_start_drawing();
#endif
        vita_depth_set(0,0);
        vita2d_set_blend_mode_add(0);
        vita2d_draw_texture(&prior, 0, 0);
        return 1;
    }
    /* main waits for the previous frame before starting the next one.
     * Drop the temporary target as soon as the pause fade is over. */
    if (release_target && (ramp <= 12 || ramp > 19)) {
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_fallback();
        if (frame_pipeline_is_active()) {
            (void)frame_pipeline_retire_texture(release_target);
        } else
#endif
        vita2d_free_texture(release_target);
        release_target = NULL;
    }
    if (ramp >= 2 && ramp <= 12) rise_ready = 0;
    if (ramp < 2) { ready = capturing = captured = 0; return 0; }
    if (ramp == 2) {
        ready = capturing = captured = 0;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_fallback();
#endif
        if (!small) small = target();
        if (!composite) composite = target();
        if (!small || !composite) { vita_backdrop_free(); return -1; }
        begin_target(composite, 0xff000000u);
        capturing = 1;
        return 1;
    }
    if (ramp > 12) return 0;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_fallback();
#endif
    vita2d_texture prior = {0};
    if (wrap_prior(&prior) < 0) return -1;
    vita2d_set_blend_mode_add(0);
    if (ramp == 3) {
        ready = 0;
        if (!small) small = target();
        if (!composite) composite = target();
        if (!small || !composite) { vita_backdrop_free(); return -1; }
        vita2d_texture src = {0};
        if (captured) {
            opaque_view(&src, composite);
            captured = 0;
        } else {
            src = prior;
        }
        const float width = 544.f * 4.f / 3.f;
        begin_target(small, 0xff0000c8u);
        vita2d_draw_texture_tint_part_scale(&src, 0, 0, (960-width)/2, 0,
            width, 544, 640/width, 256.f/544, 0xffffffffu);
        finish_target();
        begin_target(composite, pause_blur_clear(action));
        for (int i=0; i<12; i++) {
            float s = pause_blur_inset(action, i);
            float w = 640-2*s, h = 256-s;
            vita2d_draw_texture_tint_part_scale(small, (960-width)/2, 0,
                s, s/2, w, h, width/w, 544/h, RGBA8(220,220,220,20));
        }
        finish_target();
        ready = 1;
    }
    if (!ready) return 0;
    /* Restore the previous frame explicitly across rotating back buffers. */
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_start_drawing();
#else
    vita2d_start_drawing();
#endif
    vita_depth_set(0,0);
    vita2d_draw_texture(&prior, 0, 0);
    return 1;
}

int vita_backdrop_end(void)
{
    if (!capturing) return 0;
    finish_target();
    capturing = 0;
    captured = 1;
    vita2d_texture prior = {0};
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_start_drawing();
#else
    vita2d_start_drawing();
#endif
    vita_depth_set(0,0);
    if (wrap_prior(&prior) == 0) {
        vita2d_set_blend_mode_add(0);
        vita2d_draw_texture(&prior, 0, 0);
    }
    return 1;
}

void vita_backdrop_draw(int ramp)
{
    int alpha = pause_blur_alpha(ramp);
    if (ready && alpha) {
        vita2d_texture view;
        opaque_view(&view, composite);
        vita2d_set_blend_mode_add(0);
        vita2d_draw_texture_tint(&view, 0, 0, RGBA8(255,255,255,alpha));
    }
}

#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
void vita_fx_note_step(void)
{
    rise_stepped = 1;
}
#endif

/* GOG 454828 snapshots the scene when dobj_rise_tick first reaches 2.
 * 454600 fades the snapshot over live geometry through tick 31. The
 * afterimage pass at 45404b blends the result onto the prior display.
 * Reuse pause buffers outside capture. A shared first frame needs only
 * one target. Later overlapping frames must never sample their own target. */
int vita_fx_begin(int ramp, int disabled, int rise, int wobble, int period)
{
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#endif
    fx_target = NULL;
    wobble_alpha = rise_tick = 0;
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    const int stepped = rise_stepped;
    rise_stepped = 0;
    const int repeat_rise2 = rise == 2 && rise_ready && !stepped;
#endif
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
    direct_wobble = 0;
#endif
    if (disabled || (ramp >= 2 && ramp <= 12)) {
        rise_ready = 0;
        return 0;
    }
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    if (repeat_rise2) {
        /* A 0-step picture repeated the already captured counter-2 state:
         * keep the one snapshot and show it opaque again in vita_fx_end(). */
        rise_ready = 1;
        rise_tick = 2;
        return 0;
    }
    (void)stepped;
#endif
    if (rise <= 2 || rise >= 32) rise_ready = 0;
    if (rise == 2 || rise_ready) rise_tick = rise;
    if (wobble > 0 && wobble < period) {
        /* The 200 multiplier at 519650 is missing from the Win32 stub. */
        float theta = (wobble * 3.1415927f) / period;
        wobble_alpha = 255 - (int)(200.f * sinf(theta));
    }
    if (!wobble_alpha && rise_tick != 2) return 0;
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
    /* Pure wobble: the normal display scene can render the live picture
     * directly; vita_fx_end() overlays the prior display picture.  Rise
     * snapshot/fade, pause ramps, sfnouse, carried backdrops and allocation
     * failures keep the old offscreen path. */
    if (ramp == 0 && wobble_alpha != 0 && rise_tick != 2 &&
        !(rise_ready && rise_tick > 2)) {
        direct_wobble = 1;
        return 0;
    }
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_fallback();
#endif
    /* During pause release the blur still reads composite and the rise
     * reads small. Capture the afterimage separately until both are drawn.
     * On allocation failure the caller draws live, retaining blur and rise. */
    vita2d_texture **slot = &small;
    if (rise_ready)
        slot = ready && pause_blur_alpha(ramp) ? &release_target : &composite;
    if (!*slot) *slot = target();
    if (!*slot) {
        wobble_alpha = 0;
        if (rise_tick == 2) rise_tick = 0;
        return -1;
    }
    fx_target = *slot;
    begin_target(fx_target, 0xff000000u);
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    /* Main uses this distinct code to keep wide mode and its matching room
     * preparation for the rise snapshot and any live capture during the
     * rise fade (e.g. wobble+rise composite); unrelated wobble/pause captures
     * still return 1 and force the old 4:3 path. */
    return (rise_tick >= 2 && rise_tick < 32) ? VITA_FX_CAPTURE_RISE : 1;
#else
    return 1;
#endif
}

#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
int vita_fx_drops_wide(int carried, int capture)
{
    return carried > 0 || (capture > 0 && capture != VITA_FX_CAPTURE_RISE);
}
#endif

static void draw_capture(vita2d_texture *src, int alpha)
{
    vita2d_texture view;
    opaque_view(&view, src);
    vita2d_set_blend_mode_add(0);
    vita2d_draw_texture_tint(&view, 0, 0, RGBA8(255,255,255,alpha));
}

int vita_fx_end(void)
{
#if !(defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE)
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#endif
#if defined(VITA_WOBBLE_DIRECT) && VITA_WOBBLE_DIRECT
    if (direct_wobble) {
        int alpha;
        direct_wobble = 0;
        alpha = wobble_alpha;
        /* Flush pending UI/text batches before the full-screen overlay, and
         * lift the wide-world safe-area clip so it cannot cut the overlay.
         * The clip is put back below; depth and cull match the fresh display
         * scene the old path opened here. */
        vita_quad_batch_flush();
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
        const int had_clip = vita_wide_world_clip_active();
        vita_wide_world_clip_end();
#else
        vita2d_set_region_clip(SCE_GXM_REGION_CLIP_NONE, 0u, 0u, 959u, 543u);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
        glc_note_region_clip(0, 0u, 0u, 959u, 543u);
#endif
#endif
        vita_depth_set(0, 0);
        vita2d_set_blend_mode_add(0);
        sceGxmSetCullMode(vita2d_get_context(), SCE_GXM_CULL_NONE);
        if (alpha != 255) {
            vita2d_texture prior = {0};
            if (wrap_prior(&prior) == 0) {
                vita2d_texture view;
                opaque_view(&view, &prior);
                vita2d_draw_texture_tint(&view, 0, 0,
                    RGBA8(255, 255, 255, 255 - alpha));
            }
        }
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
        /* What is drawn next (fades, pop-ups) keeps the ordinary wide-frame clip. */
        if (had_clip) (void)vita_wide_world_clip_begin();
#endif
        return 0;
    }
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (rise_ready && rise_tick > 2) frame_pipeline_fallback();
#endif
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    if (rise_ready && rise_tick >= 2) {
        int alpha = rise_tick == 2 ? 255 : 255 - 8 * rise_tick;
        draw_capture(small, alpha);
    }
#else
    if (rise_ready && rise_tick > 2)
        draw_capture(small, 255 - 8 * rise_tick);
#endif
    if (!fx_target) return 0;
    finish_target();
    if (rise_tick == 2) rise_ready = 1;
    vita2d_texture prior = {0};
    int have_prior = wobble_alpha && wrap_prior(&prior) == 0;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_start_drawing();
#else
    vita2d_start_drawing();
#endif
    vita_depth_set(0,0);
    vita2d_set_blend_mode_add(0);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    {
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
        int capture_alpha = rise_tick == 2 ? 255 :
                            (have_prior ? wobble_alpha : 255);
#else
        int capture_alpha = have_prior ? wobble_alpha : 255;
#endif
        int opaque_over = glc_backdrop_prior_redundant(have_prior, capture_alpha);
        if (opaque_over) glc_note_backdrop_prior_skip();
        if (have_prior && !opaque_over) vita2d_draw_texture(&prior, 0, 0);
        draw_capture(fx_target, capture_alpha);
    }
#else
    if (have_prior) vita2d_draw_texture(&prior, 0, 0);
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
    /* The counter-2 picture always shows the captured scene opaque, even if
     * a screen wobble is active in the same picture. */
    draw_capture(fx_target, rise_tick == 2 ? 255 :
                 (have_prior ? wobble_alpha : 255));
#else
    draw_capture(fx_target, have_prior ? wobble_alpha : 255);
#endif
#endif
    fx_target = NULL;
    return 1;
}
