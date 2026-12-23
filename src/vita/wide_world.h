#ifndef OPENRECET_VITA_WIDE_WORLD_H
#define OPENRECET_VITA_WIDE_WORLD_H

/*
 * Wide (Hor+) picture for the shop and the dungeons.
 *   - wide mode is part of the prepared-frame key in room.c;
 *   - the 2D layer is clipped to the centred 4:3 safe rectangle on wide
 *     frames with the project's existing SCE_GXM_REGION_CLIP mechanism;
 *   - VITA_WIDE_WORLD_BARS (needs VITA_WIDE_WORLD) performs all
 *     wide rendering work but paints the two stock side bars at frame end so
 *     the normal benchmark controller can validate and measure the wide cost.
 *
 * Native Vita display is 960x544.  The stock renderer builds a 4:3 logical
 * view projection (45-degree vertical FOV) and maps it with GPU x scale
 * (544*4/3)/960 = 34/45 into the centred 725.33x544 safe area.  That GPU
 * matrix is already the true Hor+ 960/544 projection (same vertical FOV,
 * square pixels, same centre), so wide mode leaves the GPU/logical matrices
 * untouched and widens only the render-only CPU culls that used 4:3 bounds.
 *
 * When VITA_WIDE_WORLD is not defined the public runtime entry points collapse
 * to no-ops/zero.
 */

#ifndef VITA_WIDE_WORLD
#define VITA_WIDE_WORLD 0
#endif

#define VITA_WIDE_WORLD_NATIVE_W 960u
#define VITA_WIDE_WORLD_NATIVE_H 544u
#define VITA_WIDE_WORLD_SAFE_ASPECT (4.f / 3.f)
#define VITA_WIDE_WORLD_ASPECT (30.f / 17.f) /* 960/544 */
/* Existing 4:3 logical -> full native target x scale: (544*4/3)/960 = 34/45. */
#define VITA_WIDE_WORLD_SAFE_X_SCALE ((544.f * 4.f / 3.f) / 960.f)
/* Horizontal FOV growth of Hor+: (960/544)/(4/3) = 45/34. */
#define VITA_WIDE_WORLD_CULL_RADIUS_SCALE (VITA_WIDE_WORLD_ASPECT / VITA_WIDE_WORLD_SAFE_ASPECT)

/* Native safe-area pixels covered by the stock 4:3 framing.  The borders are
 * rectangles [0,117) and [843,960); the 2D quads map 0..640 to x
 * 117.333..842.667, so inclusive columns 117..842 are exactly the visible
 * 4:3 target.  Region clip bounds are inclusive native pixels. */
#define VITA_WIDE_WORLD_SAFE_X_MIN 117u
#define VITA_WIDE_WORLD_SAFE_Y_MIN 0u
#define VITA_WIDE_WORLD_SAFE_X_MAX 842u
#define VITA_WIDE_WORLD_SAFE_Y_MAX 543u

/* Full-native 960x544 rectangle expressed in 4:3 logical draw_ui coordinates.
 * draw_ui maps native_x = 480 + (logical_x - 320) * (544/480); the exact
 * native 0..960 span is logical -1760/17 .. 12640/17 (width 14400/17).
 * render_quad_add truncates a positive/negative logical top-left toward zero
 * (`(int)dst[0]`), so a fractional negative x would leave a sub-pixel gap at
 * the left edge.  Use the next integer left (-104) and a width that reaches
 * the exact right edge after truncation (overscan ~0.5 native px each side;
 * the GPU target clips the excess).  Height 480 logical maps to native 544. */
#define VITA_WIDE_WORLD_FULL_LOGICAL_X (-104.0f)
#define VITA_WIDE_WORLD_FULL_LOGICAL_W ((float)(14400.0 / 17.0) + 1.0f)

/* Only the stable shop/Hall map types opt in; every other map falls back. */
static inline int vita_wide_world_map_supported(int maptype)
{
    return maptype == 0 || maptype == 1;
}

static inline float vita_wide_world_projection_aspect(int active)
{
    return active ? VITA_WIDE_WORLD_ASPECT : VITA_WIDE_WORLD_SAFE_ASPECT;
}

/* Logical 4:3 -> GPU x scale for the stock safe-area projection.  Wide
 * world draws already carry the 960/544 aspect in their logical projection,
 * so they use x scale 1 (pixel scale stays 272*fovcot per unit in x and y). */
static inline float vita_wide_world_gpu_x_scale(int active)
{
    return active ? 1.f : VITA_WIDE_WORLD_SAFE_X_SCALE;
}

/* actor_view_plane snapshots the 4:3 scene_proj.  Widen only the render-only
 * frustum test's horizontal side plane by Pwide0/P43_0 = 34/45. */
static inline float vita_wide_world_cull_x_scale(int active)
{
    return active ? VITA_WIDE_WORLD_SAFE_X_SCALE : 1.f;
}

/* Render-only floor-cell radius threshold expansion.  The stock stage cull
 * uses a radial approximation; scale it by the Hor+ horizontal growth so
 * cells newly inside the wide side frustum are not omitted. */
static inline float vita_wide_world_stage_radius_scale(int active)
{
    return active ? VITA_WIDE_WORLD_CULL_RADIUS_SCALE : 1.f;
}

#if VITA_WIDE_WORLD
int vita_wide_world_active(void);
void vita_wide_world_set_active(int active);
/* Stable gameplay only: INGAME, maptype 0/1, no loading/dialogue/fade/ramp. */
int vita_wide_world_eligible(int ingame, int maptype, int loading,
                             int dialogue_active, int fade_active,
                             int ramp_active, int carried, int capture);
/* Prepared-frame key check: the wide mode in force when room preparation
 * recorded a frame must equal the mode in force when it is drawn. */
int vita_wide_world_prep_matches(int prepared_mode, int current_mode);
/* True when the prepared/drawn frame is wide and its 2D layer must be
 * clipped to the centred 4:3 safe rectangle. */
int vita_wide_world_should_clip(int drawn_wide);
/* True when the two stock side bars must be painted at frame end.  With
 * VITA_WIDE_WORLD_BARS this is always 1 (all wide work still runs). */
int vita_wide_world_should_paint_bars(int drawn_wide);
/* Clip the 2D layer to the 4:3 safe rectangle when wide.  Uses the project's
 * existing vita2d_set_region_clip mechanism; flushes any pending quad batch
 * before changing clip state and restores the baseline no-clip state on end.
 * Both are idempotent and safe to call when no clip is active. */
int vita_wide_world_clip_begin(void);
void vita_wide_world_clip_end(void);
int vita_wide_world_clip_active(void);
/* Temporarily lift the wide 4:3 safe clip for a wide-only full-bleed overlay
 * or world-projected marker.  No-op returning 0 outside an active wide clip
 * (so 4:3 frames stay exactly stock); flushes pending 2D work before every
 * clip-state change and restores the exact safe clip on close. */
int vita_wide_world_unclip_begin(void *dev);
void vita_wide_world_unclip_end(void *dev);
int vita_wide_world_unclip_active(void);
const char *vita_wide_world_options(void);
#else
#define vita_wide_world_active() (0)
#define vita_wide_world_set_active(a) ((void)(a))
#define vita_wide_world_eligible(ingame, maptype, loading, dialogue_active, \
                                 fade_active, ramp_active, carried, capture) (0)
#define vita_wide_world_prep_matches(prepared_mode, current_mode) (1)
#define vita_wide_world_should_clip(drawn_wide) (0)
#define vita_wide_world_should_paint_bars(drawn_wide) (1)
#define vita_wide_world_clip_begin() (0)
#define vita_wide_world_clip_end() ((void)0)
#define vita_wide_world_clip_active() (0)
#define vita_wide_world_unclip_begin(dev) (0)
#define vita_wide_world_unclip_end(dev) ((void)(dev))
#define vita_wide_world_unclip_active() (0)
#define vita_wide_world_options() "off"
#endif

#endif /* OPENRECET_VITA_WIDE_WORLD_H */
