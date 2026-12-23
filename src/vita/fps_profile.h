#pragma once
/* Room draw profiler (-DVITA_FPS_PROFILE=ON). Counters live in one
 * static struct and are written out once per window by the main loop, after
 * the frame is presented, never per draw. Without the option every macro is
 * empty and no code, data or call is emitted. */
#include <stdint.h>

enum {
    FPS_T_ROOM,      /* whole vita_draw_room */
    FPS_T_SURFACE,   /* whole draw_surface */
    FPS_T_CULL,      /* outside_screen rejection test */
    FPS_T_ALLOC,     /* surface_buffer */
    FPS_T_PREP,      /* per-vertex preparation into the mapped buffer */
    FPS_T_STATE,     /* texture + program binds */
    FPS_T_SUBMIT,    /* sceGxmSetVertexStream + sceGxmDraw, unclipped */
    FPS_T_CLIP,      /* near-plane split path, including its draws */
    FPS_T_COUNT
};

enum {
    FPS_R_REJECT_SCREEN,  /* whole submesh beyond one XY plane */
    FPS_R_REJECT_NEAR,    /* no vertex in front of the near plane */
    FPS_R_ALLOC_POOL,     /* surface pages full, fell back to the vita2d pool */
    FPS_R_ALLOC_FAIL,     /* no memory: draw error */
    FPS_R_REUSE_HIT,      /* lighting taken from the reuse cache */
    FPS_R_REUSE_BUILD,    /* cache entry built this draw */
    FPS_R_REUSE_OFF,      /* eligible material, cache disabled (no arena) */
    FPS_R_REUSE_FULL,     /* eligible material, arena or table full */
    FPS_R_REUSE_FLUSH,    /* whole cache invalidated (mesh generation, overflow) */
    FPS_R_GEOM_COPY,      /* draw_mesh built the per-frame geometry copy */
    FPS_R_GEOM_HIT,       /* persistent geometry reused */
    FPS_R_GEOM_BUILD,     /* persistent geometry built */
    FPS_R_GEOM_MISS,      /* persistent geometry unavailable (full, alloc, shape, pending) */
    FPS_R_GPU_DRAW,       /* Draw transformed on the GPU */
    FPS_R_GPU_FALLBACK,   /* Eligible draw kept the CPU path (near plane, cache, alloc) */
    FPS_R_COUNT
};

typedef struct {
    uint32_t frames;
    uint32_t calls[FPS_T_COUNT];
    uint64_t usec[FPS_T_COUNT];
    uint32_t reasons[FPS_R_COUNT];
    uint32_t vertices, indices, clipped_triangles;
    uint64_t bytes;          /* surface vertex bytes written */
    uint64_t copy_bytes;     /* draw_mesh frame-copy bytes (vertices + indices) */
    uint32_t timer_reads;
    uint32_t dungeon_frames;    /* room frames with mapcol_maptype() >= 1; the rest are shop/house */
    int32_t reuse_slot;         /* texture slot the colour reuse selected, -1 none */
} fps_profile;

#ifdef VITA_FPS_PROFILE
extern fps_profile g_fps_profile;
uint64_t fps_profile_now(void);
#define FPS_BEGIN(t) uint64_t fps_t0_##t = fps_profile_now()
#define FPS_END(t) do { g_fps_profile.usec[t] += fps_profile_now() - fps_t0_##t; \
                        g_fps_profile.calls[t]++; g_fps_profile.timer_reads += 2; } while (0)
#define FPS_REASON(r) (g_fps_profile.reasons[r]++)
#define FPS_ADD(field, n) (g_fps_profile.field += (n))
#else
#define FPS_BEGIN(t) do {} while (0)
#define FPS_END(t) do {} while (0)
#define FPS_REASON(r) do {} while (0)
#define FPS_ADD(field, n) do {} while (0)
#endif
