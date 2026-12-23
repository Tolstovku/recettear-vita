#include "wide_world.h"

#if VITA_WIDE_WORLD

#include <vita2d.h>
#include "quad.h"
#include "render_quad.h"
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "gpu_late_cut.h"
#endif

static int g_wide_world_active;
static int g_wide_world_clip_active;
static int g_wide_world_unclip_depth;

static void wide_ui_flush(void *dev)
{
    IDirect3DDevice8 *d = (IDirect3DDevice8 *)dev;
    if (d != NULL && render_quad_vertex_count() != 0u)
        render_quad_flush(d);
    vita_quad_batch_flush();
}

int vita_wide_world_active(void)
{
    return g_wide_world_active;
}

void vita_wide_world_set_active(int active)
{
    g_wide_world_active = active ? 1 : 0;
}

int vita_wide_world_eligible(int ingame, int maptype, int loading,
                             int dialogue_active, int fade_active,
                             int ramp_active, int carried, int capture)
{
    if (!ingame) return 0;
    if (!vita_wide_world_map_supported(maptype)) return 0;
    if (loading || dialogue_active || fade_active) return 0;
    if (ramp_active || carried || capture) return 0;
    return 1;
}

int vita_wide_world_prep_matches(int prepared_mode, int current_mode)
{
    return (prepared_mode != 0) == (current_mode != 0);
}

int vita_wide_world_should_clip(int drawn_wide)
{
    return drawn_wide != 0;
}

int vita_wide_world_should_paint_bars(int drawn_wide)
{
    return !drawn_wide;
}

int vita_wide_world_clip_begin(void)
{
    if (g_wide_world_clip_active) return 1;
    /* Pending batched quads were queued under the previous clip state. */
    vita_quad_batch_flush();
    /* SCE_GXM_REGION_CLIP_OUTSIDE keeps fragments inside [min,max];
     * bounds are inclusive native pixels (960x544 display target). */
    vita2d_set_region_clip(SCE_GXM_REGION_CLIP_OUTSIDE,
                           VITA_WIDE_WORLD_SAFE_X_MIN,
                           VITA_WIDE_WORLD_SAFE_Y_MIN,
                           VITA_WIDE_WORLD_SAFE_X_MAX,
                           VITA_WIDE_WORLD_SAFE_Y_MAX);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    glc_note_region_clip(1, VITA_WIDE_WORLD_SAFE_X_MIN,
                         VITA_WIDE_WORLD_SAFE_Y_MIN,
                         VITA_WIDE_WORLD_SAFE_X_MAX,
                         VITA_WIDE_WORLD_SAFE_Y_MAX);
#endif
    g_wide_world_clip_active = 1;
    g_wide_world_unclip_depth = 0;
    return 1;
}

void vita_wide_world_clip_end(void)
{
    if (!g_wide_world_clip_active) return;
    /* Flush the clipped 2D batch before restoring the baseline no-clip
     * state so queued UI quads stay inside the safe rectangle. */
    vita_quad_batch_flush();
    /* Restore the application's baseline region-clip state (no clipping,
     * full native bounds), exactly as pixel_diag/world_scale_diag do. */
    vita2d_set_region_clip(SCE_GXM_REGION_CLIP_NONE,
                           0u, 0u,
                           VITA_WIDE_WORLD_NATIVE_W - 1u,
                           VITA_WIDE_WORLD_NATIVE_H - 1u);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    glc_note_region_clip(0, 0u, 0u,
                         VITA_WIDE_WORLD_NATIVE_W - 1u,
                         VITA_WIDE_WORLD_NATIVE_H - 1u);
#endif
    g_wide_world_clip_active = 0;
    g_wide_world_unclip_depth = 0;
}

int vita_wide_world_clip_active(void)
{
    return g_wide_world_clip_active;
}

int vita_wide_world_unclip_begin(void *dev)
{
    if (!g_wide_world_clip_active) return 0;
    if (g_wide_world_unclip_depth == 0) {
        wide_ui_flush(dev);
        vita2d_set_region_clip(SCE_GXM_REGION_CLIP_NONE,
                               0u, 0u,
                               VITA_WIDE_WORLD_NATIVE_W - 1u,
                               VITA_WIDE_WORLD_NATIVE_H - 1u);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
        glc_note_region_clip(0, 0u, 0u,
                             VITA_WIDE_WORLD_NATIVE_W - 1u,
                             VITA_WIDE_WORLD_NATIVE_H - 1u);
#endif
    }
    g_wide_world_unclip_depth++;
    return 1;
}

void vita_wide_world_unclip_end(void *dev)
{
    if (g_wide_world_unclip_depth <= 0) return;
    g_wide_world_unclip_depth--;
    if (g_wide_world_unclip_depth == 0 && g_wide_world_clip_active) {
        wide_ui_flush(dev);
        vita2d_set_region_clip(SCE_GXM_REGION_CLIP_OUTSIDE,
                               VITA_WIDE_WORLD_SAFE_X_MIN,
                               VITA_WIDE_WORLD_SAFE_Y_MIN,
                               VITA_WIDE_WORLD_SAFE_X_MAX,
                               VITA_WIDE_WORLD_SAFE_Y_MAX);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
        glc_note_region_clip(1, VITA_WIDE_WORLD_SAFE_X_MIN,
                             VITA_WIDE_WORLD_SAFE_Y_MIN,
                             VITA_WIDE_WORLD_SAFE_X_MAX,
                             VITA_WIDE_WORLD_SAFE_Y_MAX);
#endif
    }
}

int vita_wide_world_unclip_active(void)
{
    return g_wide_world_unclip_depth > 0;
}

const char *vita_wide_world_options(void)
{
    return "hor+ 960x544 shop+hall";
}

#endif /* VITA_WIDE_WORLD */
