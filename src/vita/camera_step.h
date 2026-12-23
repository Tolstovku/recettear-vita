#pragma once
#include "scene1_camera.h"

/* Match scene1_render_camera_setup. Camera pose/angle state advances once per
 * simulation step (sim.c); this only rebuilds the view matrix from the current
 * eye/lookat for presentation. A hit pause keeps the prior pose. */
static inline void vita_camera_step(float view[16], int counter_998, int hit_pause)
{
    if (counter_998 == 0 && hit_pause == 0)
        scene1_camera_build_view_matrix(view);
}

#include "math3d.h"
#include <string.h>

/* Preserve D3D coordinates for HUD and actor culling. The Vita default
 * viewport uses depth = .5 + .5 * z/w, so pass 2*z - w to the GPU.
 * Apply this once to the projection columns before composing the WVP. */
static inline void vita_projection_gpu(float gpu[16], const float logical[16])
{
    memcpy(gpu, logical, 16 * sizeof(float));
    for (int r = 0; r < 16; r += 4) {
        gpu[r] *= (544.f * 4 / 3) / 960;
        gpu[r+2] = 2.f * logical[r+2] - logical[r+3];
    }
}

static inline void vita_projection_pair(float logical[16], float gpu[16],
                                        float degrees, float far_plane)
{
    mat4_perspective_fov_rh(logical, degrees * .017453292f, 4.f/3, 1.f, far_plane);
    vita_projection_gpu(gpu, logical);
}
