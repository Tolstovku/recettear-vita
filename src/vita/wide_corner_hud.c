#include "wide_corner_hud.h"

#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD

#include <stddef.h>
#include <vita2d.h>
#include "wide_world.h"
#include "quad.h"
#include "render_quad.h"
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "gpu_late_cut.h"
#endif

static int g_frame_active;
static int g_scope_active;
static int g_scope_side;
static IDirect3DDevice8 *g_scope_dev;

static void corner_restore_clip(void)
{
    if (vita_wide_world_clip_active()) {
        /* Normal path: restore the exact VITA_WIDE_WORLD safe clip. */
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
    } else {
        /* Defensive/cleanup path: the wide clip has already ended (or was
         * never installed), so restore the application's baseline no-clip
         * state instead of leaving the 4:3 safe clip active. */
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
}

void vita_wide_corner_hud_frame_begin(int wide_frame)
{
    if (g_scope_active) {
        /* Defensive: frame_begin must not inherit an open scope. */
        vita_wide_corner_hud_scope_end(g_scope_dev);
    }
    g_frame_active = wide_frame ? 1 : 0;
}

void vita_wide_corner_hud_frame_end(void)
{
    if (g_scope_active)
        vita_wide_corner_hud_scope_end(g_scope_dev);
    g_frame_active = 0;
}

int vita_wide_corner_hud_scope_begin(void *dev, int side)
{
    if (!g_frame_active) return 0;
    if (g_scope_active) return 0;                 /* no nested scopes */
    if (side != VITA_WIDE_CORNER_HUD_LEFT &&
        side != VITA_WIDE_CORNER_HUD_RIGHT) return 0;

    IDirect3DDevice8 *d = (IDirect3DDevice8 *)dev;
    /* Never let a quad queued under the previous offset/clip cross the
     * boundary: emit the shared 2D batch under the old state first. */
    if (d != NULL && render_quad_vertex_count() != 0)
        render_quad_flush(d);
    vita_quad_batch_flush();

    g_scope_dev = d;
    g_scope_side = side;
    g_scope_active = 1;
    /* One shifted corner HUD group is drawn unclipped across the full native
     * 960x544 target; its rest rects stay inside [176/3, 2704/3] x [0, 543]. */
    vita2d_set_region_clip(SCE_GXM_REGION_CLIP_NONE,
                           0u, 0u,
                           VITA_WIDE_WORLD_NATIVE_W - 1u,
                           VITA_WIDE_WORLD_NATIVE_H - 1u);
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    glc_note_region_clip(0, 0u, 0u,
                         VITA_WIDE_WORLD_NATIVE_W - 1u,
                         VITA_WIDE_WORLD_NATIVE_H - 1u);
#endif
    return 1;
}

void vita_wide_corner_hud_scope_end(void *dev)
{
    if (!g_scope_active) return;

    IDirect3DDevice8 *d = dev != NULL ? (IDirect3DDevice8 *)dev : g_scope_dev;
    /* Emit the shifted group's remaining quads while the HUD offset and the
     * expanded clip are still in force, then restore both. */
    if (d != NULL && render_quad_vertex_count() != 0)
        render_quad_flush(d);
    vita_quad_batch_flush();

    g_scope_active = 0;
    g_scope_side = 0;
    g_scope_dev = NULL;
    corner_restore_clip();
}

float vita_wide_corner_hud_x_offset(void)
{
    if (!g_scope_active) return 0.0f;
    return g_scope_side == VITA_WIDE_CORNER_HUD_LEFT
        ? -VITA_WIDE_CORNER_HUD_SHIFT_LOGICAL
        :  VITA_WIDE_CORNER_HUD_SHIFT_LOGICAL;
}

int vita_wide_corner_hud_scope_active(void) { return g_scope_active; }
int vita_wide_corner_hud_frame_active(void) { return g_frame_active; }

#endif /* VITA_WIDE_CORNER_HUD */
