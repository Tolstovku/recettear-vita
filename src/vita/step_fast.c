/* step_fast.c - see step_fast.h.
 *
 * Per collision slot a VSF_CELLS x VSF_CELLS grid over x/z, made when the
 * stage loader has built the slot.  Every triangle mapcol_ray() could report
 * for a level ray (dy = 0, dungeon maps) falls in one of three groups:
 *
 *   dropped  the types mapcol_ray() never reports, and triangles whose plane
 *            has no x and no z part: its facing test, (dx*0 + 0*n1) + dz*0 >= 0,
 *            always rejects them.
 *   floor    triangles facing up with a slope of at most 1.  mapcol_ray()
 *            divides the height above the plane by the descent along the ray
 *            and rejects a fraction above 1, so a start higher than
 *            reach * slope over the plane is safe.  Every cell the padded box
 *            touches keeps the greatest plane height (over that cell) and
 *            slope.  The ray's box and the triangle's box share a cell, and
 *            the start is at most reach from it on each axis.
 *   wall     all others, in every cell and height band that the triangle's
 *            own padded box touches.  mapcol_ray() rejects a triangle whose
 *            box does not touch the ray's box.
 *
 * The cell and band functions never decrease, so boxes that touch always
 * share a cell and a band.  Anything unusual answers "not proven". */
#include "step_fast.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../floor_layout.h"
#include "../map_collision.h"
#include "../x87.h"

#define VSF_CELLS 32
#define VSF_BANDS 32
#define VSF_REACH 4.0f      /* the longest feeler answered */
#define VSF_SLACK 0.01f     /* far above any rounding of the plane sums */

typedef struct { uint32_t wall; float floor_y, slope; } vsf_cell;
typedef struct {
    int valid;
    const mapcol_tri_t *tris;
    int32_t count;
    float lo[3], hi[3], inv[3];
    vsf_cell *cell;         /* VSF_CELLS rows (z) of VSF_CELLS (x) */
} vsf_grid;
static vsf_grid s_grid[MAPCOL_SLOTS];

static int vsf_at(float v, float lo, float inv, int n)
{
    const float f = (v - lo) * inv;
    if (!(f > 0.0f)) return 0;
    return f >= (float)n ? n - 1 : (int)f;
}

void vsf_slots_cleared(void)
{
    for (int i = 0; i < MAPCOL_SLOTS; i++) s_grid[i].valid = 0;
}

static int vsf_never_hit(int32_t type)     /* mapcol_ray's own list */
{
    return type == 5 || type == 6 || (type >= 8 && type <= 16);
}

void vsf_slot_built(int slot)
{
    if (slot < 0 || slot >= MAPCOL_SLOTS) return;
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    vsf_grid *g = &s_grid[slot];
    g->valid = 0;
    if (s->count <= 0 || !s->tris) return;
    for (int a = 0; a < 3; a++) { g->lo[a] = INFINITY; g->hi[a] = -INFINITY; }
    for (int32_t k = 0; k < s->count; k++) {
        const mapcol_tri_t *t = &s->tris[k];
        for (int a = 0; a < 3; a++) {
            if (!isfinite(t->bmin[a]) || !isfinite(t->bmax[a]) || !isfinite(t->plane[a])) return;
            if (t->bmin[a] < g->lo[a]) g->lo[a] = t->bmin[a];
            if (t->bmax[a] > g->hi[a]) g->hi[a] = t->bmax[a];
        }
        if (!isfinite(t->plane[3])) return;
    }
    for (int a = 0; a < 3; a++) {
        const float range = g->hi[a] - g->lo[a];
        if (!(range > 0.0f) || !(range < 4096.0f)) return;
        g->inv[a] = (float)(a == 1 ? VSF_BANDS : VSF_CELLS) / range;
    }
    if (!g->cell) g->cell = malloc(VSF_CELLS * VSF_CELLS * sizeof *g->cell);
    if (!g->cell) return;
    for (int c = 0; c < VSF_CELLS * VSF_CELLS; c++)
        g->cell[c] = (vsf_cell){0, -INFINITY, 0.0f};
    const float wx = 1.0f / g->inv[0], wz = 1.0f / g->inv[2];

    for (int32_t k = 0; k < s->count; k++) {
        const mapcol_tri_t *t = &s->tris[k];
        const float *n = t->plane;
        if (vsf_never_hit(t->type) || (n[0] == 0.0f && n[2] == 0.0f)) continue;
        const float tilt = fabsf(n[0]) + fabsf(n[2]);
        const int is_floor = n[1] > 1e-4f && tilt <= n[1];
        const int x0 = vsf_at(t->bmin[0], g->lo[0], g->inv[0], VSF_CELLS);
        const int x1 = vsf_at(t->bmax[0], g->lo[0], g->inv[0], VSF_CELLS);
        const int z0 = vsf_at(t->bmin[2], g->lo[2], g->inv[2], VSF_CELLS);
        const int z1 = vsf_at(t->bmax[2], g->lo[2], g->inv[2], VSF_CELLS);
        const int b0 = vsf_at(t->bmin[1], g->lo[1], g->inv[1], VSF_BANDS);
        const int b1 = vsf_at(t->bmax[1], g->lo[1], g->inv[1], VSF_BANDS);
        const uint32_t bands = (UINT32_MAX >> (VSF_BANDS - 1 - b1)) & (UINT32_MAX << b0);
        const double sx = -(double)n[0] / n[1], sz = -(double)n[2] / n[1], h0 = -(double)n[3] / n[1];
        for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++) {
                vsf_cell *c = &g->cell[z * VSF_CELLS + x];
                if (!is_floor) { c->wall |= bands; continue; }
                /* the plane's highest point over the cell, a little widened */
                const double px = g->lo[0] + ((double)x + (sx > 0 ? 1.01 : -0.01)) * wx;
                const double pz = g->lo[2] + ((double)z + (sz > 0 ? 1.01 : -0.01)) * wz;
                const float h = (float)(h0 + px * sx + pz * sz) + VSF_SLACK;
                if (h > c->floor_y) c->floor_y = h;
                if (tilt / n[1] > c->slope) c->slope = tilt / n[1];
            }
    }
    g->tris = s->tris;
    g->count = s->count;
    g->valid = 1;
}

/* no triangle of the slot can be hit from this local point */
static int vsf_slot_clear(int32_t slot, float lx, float ly, float lz, float reach)
{
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    const float xhi = spill32((long double)reach + lx), xlo = spill32((long double)lx - reach);
    const float zhi = spill32((long double)reach + lz), zlo = spill32((long double)lz - reach);
    if (s->aabb[0] > xhi || s->aabb[3] < xlo || s->aabb[2] > zhi || s->aabb[5] < zlo) return 1;
    const vsf_grid *g = &s_grid[slot];
    if (!g->valid || g->tris != s->tris || g->count != s->count) return 0;
    if (!(lx >= g->lo[0] && lx <= g->hi[0] && lz >= g->lo[2] && lz <= g->hi[2]) ||
        !(ly > -4096.0f && ly < 4096.0f))
        return 0;
    const int x0 = vsf_at(xlo, g->lo[0], g->inv[0], VSF_CELLS), x1 = vsf_at(xhi, g->lo[0], g->inv[0], VSF_CELLS);
    const int z0 = vsf_at(zlo, g->lo[2], g->inv[2], VSF_CELLS), z1 = vsf_at(zhi, g->lo[2], g->inv[2], VSF_CELLS);
    const uint32_t band = 1u << vsf_at(ly, g->lo[1], g->inv[1], VSF_BANDS);
    for (int z = z0; z <= z1; z++)
        for (int x = x0; x <= x1; x++) {
            const vsf_cell *c = &g->cell[z * VSF_CELLS + x];
            /* twice the reach: start to shared cell, and along the ray */
            if ((c->wall & band) || !(ly - c->floor_y > 2.0f * reach * c->slope + VSF_SLACK)) return 0;
        }
    return 1;
}

/* mapcol_ray's cell and wrap (map_collision.c, FUN_00433674) */
static const float k20 = 20.0f, km20 = -20.0f, k40 = 40.0f, km40 = -40.0f, k3 = 3.0f;
static int vsf_room(float x, float z)
{
    int cx = x87_ftol(((long double)x - k20) / km40);
    int cz = x87_ftol(((long double)z - k20) / km40);
    if (cx < 0) cx = 0;
    if (cx >= 14) cx = 14;
    if (cz < 0) cz = 0;
    if (cz >= 14) cz = 14;
    return cz * FLOOR_GRID_STRIDE + cx;
}
static float vsf_wrap(float v)
{
    const float q = spill32((long double)(x87_ftol(v) / 40));
    v = spill32((long double)v - (long double)q * k40);
    while (v > k20) v = spill32((long double)v - k40);
    while (v < km20) v = spill32((long double)v + k40);
    return v;
}

int vsf_level_rays_miss(float px, float py, float pz, float reach)
{
    if (mapcol_maptype() < 1 || !(reach >= 0.0f && reach <= VSF_REACH) ||
        !(fabsf(px) < 4096.0f && fabsf(pz) < 4096.0f))
        return 0;
    const floor_room_t *room = &g_floor_rooms[vsf_room(px, pz)];
    int32_t slot = room->type, obj = room->type;
    if (g_floor_c148 == 0) {
        px = vsf_wrap(px);
        pz = vsf_wrap(pz);
        float t;
        switch (room->pat) {        /* a quarter turn keeps |dx|, |dz| <= reach */
        case 1: t = px; px = pz; pz = -t; break;
        case 2: pz = -pz; px = -px; break;
        case 3: t = px; px = -pz; pz = t; break;
        default: break;
        }
    } else if (g_floor_c148 == 1) {
        slot = g_floor_rooms[FLOOR_GRID_STRIDE + 1].type;
        obj = 0;
    }
    if ((uint32_t)slot >= MAPCOL_SLOTS || (uint32_t)obj >= MAPCOL_OBJS ||
        g_mapcol_objs.rot[obj] != 0.0f)
        return 0;
    float lx = spill32((long double)px - g_mapcol_objs.x[obj]);
    float ly = spill32((long double)py - g_mapcol_objs.y[obj]);
    float lz = spill32((long double)pz - g_mapcol_objs.z[obj]);
    if (g_floor_c148 == 1) {
        lx = spill32((long double)lx + k40);
        lz = spill32((long double)lz + k40);
    }
    if (!vsf_slot_clear(slot, lx, ly, lz, reach)) return 0;
    const int32_t movers = g_mapcol_movers.on[0];
    if (movers >= MAPCOL_MOVERS) return 0;
    for (int32_t i = 1; i <= movers; i++) {
        if (g_mapcol_movers.on[i] == 0) continue;
        if (movers > 10 &&
            ((long double)g_mapcol_movers.x[i] - k3 > px || (long double)g_mapcol_movers.x[i] + k3 < px ||
             (long double)g_mapcol_movers.z[i] - k3 > pz || (long double)g_mapcol_movers.z[i] + k3 < pz))
            continue;
        slot = g_mapcol_movers.slot[i];
        if ((uint32_t)slot >= MAPCOL_SLOTS || g_mapcol_objs.rot[slot] != 0.0f) return 0;
        lx = spill32((long double)px - g_mapcol_movers.x[i]);
        ly = spill32((long double)py - g_mapcol_movers.y[i]);
        lz = spill32((long double)pz - g_mapcol_movers.z[i]);
        if (!vsf_slot_clear(slot, lx, ly, lz, reach)) return 0;
    }
    return 1;
}
