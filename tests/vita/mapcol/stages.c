/* stages.c — deterministic synthetic stages. Sizes are validated before alloc. */
#include "stages.h"

#include <math.h>
#include <stdlib.h>

uint64_t stages_splitmix64(uint64_t *s)
{
    uint64_t z = (*s += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

float stages_rand01(uint64_t *s)
{
    return (float)(stages_splitmix64(s) >> 40) * (1.0f / 16777216.0f);
}

static int add_tri(sg_mesh_t *m,
                   float ax, float ay, float az,
                   float bx, float by, float bz,
                   float cx, float cy, float cz, int type)
{
    int a = sg_add_vert(m, ax, ay, az);
    int b = sg_add_vert(m, bx, by, bz);
    int c = sg_add_vert(m, cx, cy, cz);
    if (a < 0 || b < 0 || c < 0) return 0;
    return sg_add_face(m, a, b, c, type) >= 0;
}

static int add_floor_quad(sg_mesh_t *m, float x0, float z0, float x1, float z1,
                          float y, int type)
{
    /* upward normal: (C-B)x(B-A) has +y */
    if (!add_tri(m, x0, y, z0, x1, y, z0, x1, y, z1, type)) return 0;
    if (!add_tri(m, x0, y, z0, x1, y, z1, x0, y, z1, type)) return 0;
    return 1;
}

static int add_wall_quad(sg_mesh_t *m, float x, float z0, float z1, float y0, float y1, int type)
{
    if (!add_tri(m, x, y0, z0, x, y0, z1, x, y1, z1, type)) return 0;
    if (!add_tri(m, x, y0, z0, x, y1, z1, x, y1, z0, type)) return 0;
    return 1;
}

int stages_build_feature(sg_mesh_t *m, int target_faces, uint64_t seed)
{
    if (!m || target_faces < 80 || target_faces > 3000) return 0;
    sg_init(m);
    /* flat floor quad at y=0 */
    if (!add_floor_quad(m, 0, 0, 10, 10, 0.0f, 0)) return 0;
    /* overlapping equal-height floors (ties) */
    if (!add_tri(m, 2, 0, 2, 8, 0, 2, 8, 0, 8, 2)) return 0;
    if (!add_tri(m, 2, 0, 2, 8, 0, 8, 2, 0, 8, 3)) return 0;
    if (!add_tri(m, 0, 0, 0, 10, 0, 0, 10, 0, 10, 3)) return 0; /* duplicate */
    /* slopes type 5 and 6, both windings */
    if (!add_tri(m, 0, 1, 0, 6, 1, 0, 0, 3, 6, 5)) return 0;
    if (!add_tri(m, 0, 1, 0, 0, 3, 6, 6, 1, 0, 5)) return 0;
    if (!add_tri(m, -4, 1, -4, -4, 2, 2, 2, 2, -4, 6)) return 0;
    if (!add_tri(m, -4, 1, -4, 2, 2, -4, -4, 2, 2, 6)) return 0;
    /* walls (type 7 and 1) */
    if (!add_wall_quad(m, 5, 0, 5, 0, 5, 7)) return 0;
    if (!add_wall_quad(m, -5, -5, 5, 0, 4, 1)) return 0;
    /* floors at other heights: near (ground pass 0 boundary), low (-8 pass 4) */
    if (!add_floor_quad(m, -10, -10, -4, -4, 2.5f, 0)) return 0;
    if (!add_floor_quad(m, 10, -10, 16, -4, -8.0f, 2)) return 0;
    if (!add_floor_quad(m, -16, 8, -10, 14, 5.0f, 3)) return 0;
    /* every material type 0..16 */
    for (int t = 0; t <= 16; t++) {
        float x = -18.0f + 2.2f * (float)t;
        float y = 1.0f + 0.5f * (float)(t % 4);
        if (!add_tri(m, x, y, -16, x + 1.5f, y, -16, x + 0.8f, y + 0.4f, -14.5f, t)) return 0;
    }
    /* degenerate triangles: collinear and repeated vertex */
    if (!add_tri(m, 0, 2, 0, 1, 2, 0, 2, 2, 0, 0)) return 0;
    if (!add_tri(m, 4, 2, 4, 4, 2, 4, 4, 2, 4, 3)) return 0;
    if (!add_tri(m, -2, 2, 4, -2, 2, 4, -1, 3, 5, 2)) return 0;
    /* NaN triangles (fully NaN and partially NaN) */
    if (!add_tri(m, NAN, NAN, NAN, 1, 0, 0, 0, 0, 1, 0)) return 0;
    if (!add_tri(m, NAN, 1, 2, 3, 1, 2, 4, 2, 3, 2)) return 0;
    /* cell-edge aligned floor fragments */
    for (int i = 0; i < 8; i++) {
        float a = -20.0f + 5.0f * (float)i;
        if (!add_floor_quad(m, a, 14.0f, a + 5.0f, 20.0f, 0.5f * (float)(i & 1), (i & 1) ? 2 : 0))
            return 0;
    }
    /* random filler to reach target_faces */
    uint64_t st = seed ? seed : UINT64_C(1);
    static const int types[] = { 0, 0, 0, 1, 2, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 4 };
    while (m->nfaces < target_faces) {
        float x = -20.0f + 40.0f * stages_rand01(&st);
        float z = -20.0f + 40.0f * stages_rand01(&st);
        float y = -6.0f + 12.0f * stages_rand01(&st);
        int type = types[stages_splitmix64(&st) % (sizeof types / sizeof types[0])];
        float w = 0.5f + 3.0f * stages_rand01(&st);
        float h = 0.5f + 3.0f * stages_rand01(&st);
        int shape = (int)(stages_splitmix64(&st) % 3);
        if (shape == 0) { /* horizontal floor */
            if (m->nfaces + 1 <= target_faces) {
                if (!add_tri(m, x, y, z, x + w, y, z, x + w, y, z + h, type)) return 0;
            } else break;
        } else if (shape == 1) { /* vertical wall */
            if (!add_tri(m, x, y, z, x, y, z + h, x, y + w, z + h, type)) return 0;
        } else { /* tilted */
            if (!add_tri(m, x, y, z, x + w, y + 0.5f, z, x, y + 1.0f, z + h, type)) return 0;
        }
    }
    return 1;
}

int stages_build_crowd(sg_mesh_t *m, int target_faces, uint64_t seed)
{
    if (!m || target_faces < 100 || target_faces > 3000) return 0;
    sg_init(m);
    uint64_t st = seed ? seed : UINT64_C(2);
    /* A few large floor quads cover the room (the floor is not tessellated
     * into thousands of tiles); the remaining triangles are small props,
     * wall panels and slopes clustered around points in the room. */
    if (!add_floor_quad(m, -20, -20, 0, 0, 0.0f, 0)) return 0;
    if (!add_floor_quad(m, 0, -20, 20, 0, 0.0f, 0)) return 0;
    if (!add_floor_quad(m, -20, 0, 0, 20, 0.0f, 0)) return 0;
    if (!add_floor_quad(m, 0, 0, 20, 20, 0.0f, 0)) return 0;
    /* perimeter walls */
    for (int side = 0; side < 4; side++) {
        if (side == 0 && !add_wall_quad(m, -20, -20, 20, 0, 5, 7)) return 0;
        if (side == 1 && !add_wall_quad(m, 20, -20, 20, 0, 5, 7)) return 0;
        if (side == 2 && !add_wall_quad(m, -20, -20, 20, 0, 5, 7)) return 0;
        if (side == 3 && !add_wall_quad(m, 20, -20, 20, 0, 5, 7)) return 0;
    }
    static const int types[] = { 0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    while (m->nfaces < target_faces) {
        /* 8x8 cluster centres with jitter */
        const int ci = (int)(stages_splitmix64(&st) % 64);
        const float bx = -16.0f + 4.0f * (float)(ci & 7) + 2.0f * (stages_rand01(&st) - 0.5f);
        const float bz = -16.0f + 4.0f * (float)(ci >> 3) + 2.0f * (stages_rand01(&st) - 0.5f);
        const float w = 0.25f + 0.9f * stages_rand01(&st);
        const float h = 0.25f + 0.9f * stages_rand01(&st);
        const int type = types[stages_splitmix64(&st) % (sizeof types / sizeof types[0])];
        const int shape = (int)(stages_splitmix64(&st) % 3);
        if (shape == 0) {
            if (!add_tri(m, bx, 0.0f, bz, bx + w, 0.0f, bz, bx + w, 0.0f, bz + h, type)) return 0;
        } else if (shape == 1) {
            if (!add_tri(m, bx, 0.0f, bz, bx, 0.0f, bz + h, bx, w, bz + h, type)) return 0;
        } else {
            const float y = 0.5f + 2.0f * stages_rand01(&st);
            if (!add_tri(m, bx, y, bz, bx + w, y + 0.25f, bz, bx, y + 0.5f, bz + h, type)) return 0;
        }
    }
    return 1;
}

int stages_build_rebuild(sg_mesh_t *m, int target_faces, uint64_t seed)
{
    if (!m || target_faces < 100 || target_faces > 3000) return 0;
    sg_init(m);
    uint64_t st = seed ? seed : UINT64_C(3);
    if (!add_floor_quad(m, -8, -8, 8, 8, 1.25f, 2)) return 0;
    if (!add_wall_quad(m, 3, -6, 6, 0, 4, 7)) return 0;
    if (!add_tri(m, -6, 1, -6, 6, 2, -6, 0, 3, 6, 5)) return 0;
    if (!add_tri(m, -6, 1, -6, 0, 3, 6, 6, 2, -6, 6)) return 0;
    static const int types[] = { 0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 4, 4 };
    while (m->nfaces < target_faces) {
        float x = -18.0f + 36.0f * stages_rand01(&st);
        float z = -18.0f + 36.0f * stages_rand01(&st);
        float y = -4.0f + 8.0f * stages_rand01(&st);
        float w = 1.0f + 2.0f * stages_rand01(&st);
        int type = types[stages_splitmix64(&st) % (sizeof types / sizeof types[0])];
        if (!add_tri(m, x, y, z, x + w, y, z, x, y, z + w, type)) return 0;
    }
    return 1;
}

int stages_build_inf(sg_mesh_t *m, uint64_t seed)
{
    if (!m) return 0;
    (void)seed;
    sg_init(m);
    if (!add_floor_quad(m, -6, -6, 6, 6, 0.0f, 0)) return 0;
    if (!add_tri(m, -4, 1, 0, 4, 1, 0, 0, 2, 4, 2)) return 0;
    if (!add_tri(m, INFINITY, 0, 0, 1, 0, 0, 0, 0, 1, 3)) return 0;
    if (!add_tri(m, 0, -INFINITY, 0, 1, 0, 0, 0, 0, 1, 0)) return 0;
    return 1;
}

int stages_build_wide(sg_mesh_t *m, uint64_t seed)
{
    if (!m) return 0;
    sg_init(m);
    uint64_t st = seed ? seed : UINT64_C(4);
    /* tiny upward floors spread over [-300,300]^2 so the 64-cell grid cell
     * width (~9.4) exceeds the padded triangle width (~1.2). */
    const int n = 80;
    for (int i = 0; i < n; i++) {
        float cx, cz;
        if (i == 0) { cx = -300.0f; cz = -300.0f; }
        else if (i == 1) { cx = 300.0f; cz = 300.0f; }
        else if (i == 2) { cx = -99.0f; cz = -99.0f; }   /* near start target */
        else if (i == 3) { cx = 100.0f; cz = 100.0f; }   /* near end target */
        else {
            cx = -290.0f + 580.0f * stages_rand01(&st);
            cz = -290.0f + 580.0f * stages_rand01(&st);
        }
        const float h = (i == 2 || i == 3) ? 0.1f : 0.2f;
        if (!add_tri(m, cx - h, 0.0f, cz - h, cx + h, 0.0f, cz - h, cx + h, 0.0f, cz + h, 0)) return 0;
        if (!add_tri(m, cx - h, 0.0f, cz - h, cx + h, 0.0f, cz + h, cx - h, 0.0f, cz + h, 0)) return 0;
    }
    return 1;
}
