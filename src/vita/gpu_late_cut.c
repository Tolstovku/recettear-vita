/*
 * gpu_late_cut.c — VITA_GPU_LATE_CUT runtime clip tracker and counters.
 * Compiled only when VITA_GPU_LATE_CUT=ON (see CMakeLists.txt).
 */
#include "gpu_late_cut.h"

glc_stats g_glc_stats;

static glc_clip g_clip = {0, 0u, 0u, GLC_NATIVE_W - 1u, GLC_NATIVE_H - 1u};

void glc_stats_reset(void)
{
    int i;
    unsigned char *p = (unsigned char *)&g_glc_stats;
    for (i = 0; i < (int)sizeof g_glc_stats; i++) p[i] = 0;
}

const glc_stats *glc_stats_get(void)
{
    return &g_glc_stats;
}

void glc_note_region_clip(int enabled, unsigned xmin, unsigned ymin,
                          unsigned xmax, unsigned ymax)
{
    glc_clip c;
    if (glc_clip_make(&c, enabled, xmin, ymin, xmax, ymax) < 0) {
        /* Invalid bounds never installed by a caller; keep the last valid
         * state rather than culling against a degenerate rectangle. */
        return;
    }
    g_clip = c;
}

glc_clip glc_clip_current(void)
{
    return g_clip;
}

void glc_note_zero_quad(void)
{
    g_glc_stats.zero_quads++;
}

void glc_note_backdrop_prior_skip(void)
{
    g_glc_stats.backdrop_prior_skips++;
}

void glc_note_stage_overlay_skip(void)
{
    g_glc_stats.stage_overlay_skips++;
}
