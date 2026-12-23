#ifndef OPENRECET_VITA_WIDE_CORNER_HUD_H
#define OPENRECET_VITA_WIDE_CORNER_HUD_H

/*
 * Outward horizontal shift for the existing free-roam corner HUD
 * groups on VITA_WIDE_WORLD frames (VITA_WIDE_CORNER_HUD, needs
 * VITA_WIDE_WORLD).  Only the five edge-aligned HUD groups move;
 * every menu / centred / full-screen / world-relative element keeps the stock
 * 4:3 composition under the stock 4:3 safe clip.
 *
 * 4:3 logical x maps to native 960x544 x as
 *     native_x = 480 + (logical_x - 320) * (544 / 480).
 * One side strip is (960 - 544*4/3) / 2 = 352/3 native px wide (117.333...).
 * Moving each side outward by half that strip is
 *     176/3 native px = (176/3) * (480/544) = 880/17 logical px
 * (51.7647059 logical px, 58.6666667 native px).  For the edge-flush rest
 * groups the resulting outer edge is at native x = 176/3 (left) or
 * 960 - 176/3 = 2704/3 (right), a symmetric 176/3-px inset from the display
 * edge and 50% of the available side strip.  Y, size, scale, animation and
 * internal spacing are unchanged.
 *
 * All five groups are drawn through render_quad's single draw_ui() vertex
 * path, so the shift is applied once to every primitive (quads, glyphs,
 * rotated clock hand, raw EXP fan, reserved minimap vertices).  The scope
 * opens the region clip from the 4:3 safe rectangle to the full native target
 * while one shifted group is drawn (flushing pending work first) and restores
 * the exact safe clip afterwards, so sliding menus / overlays stay clipped.
 *
 * When VITA_WIDE_CORNER_HUD is not defined the public runtime entry points
 * collapse to no-ops/zero.
 */

#ifndef VITA_WIDE_CORNER_HUD
#define VITA_WIDE_CORNER_HUD 0
#endif

#define VITA_WIDE_CORNER_HUD_SHIFT_LOGICAL (880.0f / 17.0f)
#define VITA_WIDE_CORNER_HUD_SHIFT_NATIVE  (176.0f / 3.0f)
#define VITA_WIDE_CORNER_HUD_LEFT  (-1)
#define VITA_WIDE_CORNER_HUD_RIGHT (1)

/* Normalised device x used by draw_ui() for one 4:3-logical x plus an
 * optional horizontal HUD offset.  Kept inline so the host tests exercise
 * the exact production expression. */
static inline float vita_wide_corner_hud_ui_x(float logical_x, float offset)
{
    const float qx = logical_x + offset;
    return (qx - 320.0f) * (544.0f / 480.0f) / 480.0f;
}

#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
void vita_wide_corner_hud_frame_begin(int wide_frame);
void vita_wide_corner_hud_frame_end(void);
int  vita_wide_corner_hud_scope_begin(void *dev, int side);
void vita_wide_corner_hud_scope_end(void *dev);
float vita_wide_corner_hud_x_offset(void);
int  vita_wide_corner_hud_scope_active(void);
int  vita_wide_corner_hud_frame_active(void);
#else
#define vita_wide_corner_hud_frame_begin(wide_frame) ((void)(wide_frame))
#define vita_wide_corner_hud_frame_end() ((void)0)
#define vita_wide_corner_hud_scope_begin(dev, side) (0)
#define vita_wide_corner_hud_scope_end(dev) ((void)(dev))
#define vita_wide_corner_hud_x_offset() (0.0f)
#define vita_wide_corner_hud_scope_active() (0)
#define vita_wide_corner_hud_frame_active() (0)
#endif

#endif /* OPENRECET_VITA_WIDE_CORNER_HUD_H */
