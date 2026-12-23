/* diff_test.c — old vs new map_collision.c in one process, 3,000,000 queries. */
#include "test_api.h"
#include "stage_gen.h"
#include "stages.h"
#include "x87.h"

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SIZEOF_LONG_DOUBLE__) && __SIZEOF_LONG_DOUBLE__ != 8
#error "host long double must be 64-bit double (console arithmetic)"
#endif
_Static_assert(sizeof(long double) == 8, "console long double is 64-bit double");

#define N_CFG 12
#define SLOT_INF 4
#define SLOT_WIDE 5
#define SLOT_CROWD2500 6

typedef struct {
    int maptype, c148, wallpass;
    mapcol_objs_t objs;
    mapcol_movers_t movers;
    floor_room_t rooms[FLOOR_GRID_CELLS];
} world_cfg_t;

static world_cfg_t g_cfg[N_CFG];
static uint64_t g_ground_count, g_ray_count;

static const uint64_t STAGE_SEED_FEATURE = UINT64_C(0x51a7e001);
static const uint64_t STAGE_SEED_CROWD600 = UINT64_C(0x51a7e002);
static const uint64_t STAGE_SEED_CROWD2000 = UINT64_C(0x51a7e003);
static const uint64_t STAGE_SEED_FEATURE2500 = UINT64_C(0x51a7e004);
static const uint64_t STAGE_SEED_INF = UINT64_C(0x51a7e005);
static const uint64_t STAGE_SEED_REBUILD = UINT64_C(0x51a7e006);
static const uint64_t STAGE_SEED_WIDE = UINT64_C(0x51a7e007);
static const uint64_t STAGE_SEED_CROWD2500 = UINT64_C(0x51a7e008);
static const uint64_t CONFIG_SEED = UINT64_C(0xc0f16e01);
static const uint64_t QUERY_SEED = UINT64_C(0x9e3779b97f4a7c15);

static void sync_cfg(const world_cfg_t *c)
{
    old_g_mapcol_objs = c->objs;
    new_g_mapcol_objs = c->objs;
    old_g_mapcol_movers = c->movers;
    new_g_mapcol_movers = c->movers;
    old_g_mapcol_wall_pass = c->wallpass;
    new_g_mapcol_wall_pass = c->wallpass;
    g_floor_c148 = c->c148;
    memcpy(g_floor_rooms, c->rooms, sizeof c->rooms);
    g_stage_palette_house.mode = c->maptype;
    g_stage_palette = &g_stage_palette_house;
}

static uint32_t fbits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float bitsf(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static void dump_hit(const char *tag, const mapcol_hit_t *h)
{
    unsigned char b[sizeof *h];
    memcpy(b, h, sizeof b);
    fprintf(stderr, "%s out bytes:", tag);
    for (size_t i = 0; i < sizeof b; i++) fprintf(stderr, " %02x", b[i]);
    fprintf(stderr, "\n");
}

static void report_ground_mismatch(uint64_t seq, const world_cfg_t *c,
                                   float x, float y, float z,
                                   int ro, int rn, const mapcol_hit_t *ho, const mapcol_hit_t *hn)
{
    fprintf(stderr,
            "MISMATCH ground seq=%" PRIu64 " maptype=%d c148=%d wall=%d "
            "in=(%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ") ret old=%d new=%d\n",
            seq, c->maptype, c->c148, c->wallpass, fbits(x), fbits(y), fbits(z), ro, rn);
    dump_hit("old", ho);
    dump_hit("new", hn);
    exit(1);
}

static void report_ray_mismatch(uint64_t seq, const world_cfg_t *c,
                                float px, float py, float pz, float dx, float dy, float dz,
                                int ro, int rn, float fo, float fn,
                                const mapcol_hit_t *ho, const mapcol_hit_t *hn)
{
    fprintf(stderr,
            "MISMATCH ray seq=%" PRIu64 " maptype=%d c148=%d wall=%d "
            "p=(%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ") "
            "d=(%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ") ret old=%d new=%d "
            "frac old=%08" PRIx32 " new=%08" PRIx32 "\n",
            seq, c->maptype, c->c148, c->wallpass,
            fbits(px), fbits(py), fbits(pz), fbits(dx), fbits(dy), fbits(dz),
            ro, rn, fbits(fo), fbits(fn));
    dump_hit("old", ho);
    dump_hit("new", hn);
    if (ro && ho->slot >= 0 && ho->slot < MAPCOL_SLOTS &&
        old_g_mapcol_slot[ho->slot].tris && ho->tri >= 0 &&
        ho->tri < old_g_mapcol_slot[ho->slot].count) {
        const mapcol_tri_t *t = &old_g_mapcol_slot[ho->slot].tris[ho->tri];
        fprintf(stderr, "old hit slot=%d tri=%d obj=%d count=%d type=%d "
                "bmin=(%g,%g,%g) bmax=(%g,%g,%g) nlen2=%g\n",
                ho->slot, ho->tri, ho->obj, old_g_mapcol_slot[ho->slot].count, t->type,
                t->bmin[0], t->bmin[1], t->bmin[2], t->bmax[0], t->bmax[1], t->bmax[2],
                t->nlen2);
        fprintf(stderr, "  v A=(%g,%g,%g) B=(%g,%g,%g) C=(%g,%g,%g) plane=(%g,%g,%g,%g)\n",
                t->vx[0], t->vy[0], t->vz[0], t->vx[1], t->vy[1], t->vz[1],
                t->vx[2], t->vy[2], t->vz[2],
                t->plane[0], t->plane[1], t->plane[2], t->plane[3]);
    }
    if (ro && ho->obj >= 0 && ho->obj < 20)
        fprintf(stderr, "obj%d pos=(%g,%g,%g) rot=%g n1=%d n2=%d\n",
                ho->obj, c->objs.x[ho->obj], c->objs.y[ho->obj], c->objs.z[ho->obj],
                c->objs.rot[ho->obj], c->objs.n1, c->objs.n2);
    exit(1);
}

static void q_ground(const world_cfg_t *c, float x, float y, float z, uint64_t seq)
{
    if (c->maptype >= 1 && c->c148 == 0) {
        /* The original mc_wrap() loops forever on infinite or enormous x/z;
         * keep such values in y (unwrapped), in directions, and in the
         * non-wrapping maptype 0 / c148 1 scenarios. */
        if (isinf(x)) x = NAN; else if (fabsf(x) > 1000.0f) x = copysignf(80.0f, x);
        if (isinf(z)) z = NAN; else if (fabsf(z) > 1000.0f) z = copysignf(80.0f, z);
    }
    mapcol_hit_t ho, hn;
    memset(&ho, 0xA5, sizeof ho);
    memset(&hn, 0xA5, sizeof hn);
    const int ro = old_mapcol_ground(x, y, z, &ho);
    const int rn = new_mapcol_ground(x, y, z, &hn);
    g_ground_count++;
    if (ro != rn || memcmp(&ho, &hn, sizeof ho) != 0)
        report_ground_mismatch(seq, c, x, y, z, ro, rn, &ho, &hn);
}

static void q_ray(const world_cfg_t *c,
                  float px, float py, float pz, float dx, float dy, float dz, uint64_t seq)
{
    if (c->maptype >= 1 && c->c148 == 0) {
        if (isinf(px)) px = NAN; else if (fabsf(px) > 1000.0f) px = copysignf(80.0f, px);
        if (isinf(pz)) pz = NAN; else if (fabsf(pz) > 1000.0f) pz = copysignf(80.0f, pz);
    }
    mapcol_hit_t ho, hn;
    memset(&ho, 0xA5, sizeof ho);
    memset(&hn, 0xA5, sizeof hn);
    float fo = bitsf(UINT32_C(0xCDCDCDCD));
    float fn = bitsf(UINT32_C(0xCDCDCDCD));
    const int ro = old_mapcol_ray(px, py, pz, dx, dy, dz, &fo, &ho);
    const int rn = new_mapcol_ray(px, py, pz, dx, dy, dz, &fn, &hn);
    g_ray_count++;
    if (ro != rn || memcmp(&fo, &fn, sizeof fo) != 0 || memcmp(&ho, &hn, sizeof ho) != 0)
        report_ray_mismatch(seq, c, px, py, pz, dx, dy, dz, ro, rn, fo, fn, &ho, &hn);
}

static int load_both(int slot, const char *text, size_t len, int large_pad)
{
    const int ro = old_mapcol_load_x(slot, text, len, large_pad);
    const int rn = new_mapcol_load_x(slot, text, len, large_pad);
    if (ro != rn || ro != 1) {
        fprintf(stderr, "LOAD MISMATCH slot=%d old=%d new=%d\n", slot, ro, rn);
        exit(1);
    }
    if (old_g_mapcol_slot[slot].count != new_g_mapcol_slot[slot].count ||
        old_g_mapcol_slot[slot].count2 != new_g_mapcol_slot[slot].count2) {
        fprintf(stderr, "LOAD COUNT MISMATCH slot=%d old=%d/%d new=%d/%d\n", slot,
                old_g_mapcol_slot[slot].count, old_g_mapcol_slot[slot].count2,
                new_g_mapcol_slot[slot].count, new_g_mapcol_slot[slot].count2);
        exit(1);
    }
    return ro;
}

static void install_stage(int slot, sg_mesh_t *m, int large_pad, const char *what)
{
    if (!m) { fprintf(stderr, "stage %s allocation failed\n", what); exit(1); }
    size_t len = 0;
    char *text = sg_build_x(m, &len);
    if (!text || len == 0 || len > SG_MAX_TEXT) {
        fprintf(stderr, "stage %s serialize failed (len=%zu)\n", what, len);
        exit(1);
    }
    load_both(slot, text, len, large_pad);
    free(text);
    sg_free(m);
    free(m);
}

static int setup_stages(void)
{
    sg_mesh_t *m;
    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_feature(m, 400, STAGE_SEED_FEATURE)) return 0;
    install_stage(0, m, 1, "feature400");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_crowd(m, 600, STAGE_SEED_CROWD600)) return 0;
    install_stage(1, m, 0, "crowd600");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_crowd(m, 2000, STAGE_SEED_CROWD2000)) return 0;
    install_stage(2, m, 1, "crowd2000");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_feature(m, 2500, STAGE_SEED_FEATURE2500)) return 0;
    install_stage(3, m, 1, "feature2500");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_inf(m, STAGE_SEED_INF)) return 0;
    install_stage(SLOT_INF, m, 1, "inf");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_wide(m, STAGE_SEED_WIDE)) return 0;
    install_stage(SLOT_WIDE, m, 0, "wide");

    m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) return 0;
    if (!stages_build_crowd(m, 2500, STAGE_SEED_CROWD2500)) return 0;
    install_stage(SLOT_CROWD2500, m, 1, "crowd2500");
    return 1;
}

/* Canonical dungeon setup: all floor cells use slot 0, pattern 0, no movers,
 * object 0 at the origin with rot 0.  This makes the duplicate equal-height
 * floors and the word-1 triangles reachable by direct queries. */
static void canonical_queries(world_cfg_t *c, uint64_t *seq)
{
    memset(c, 0, sizeof *c);
    c->maptype = 1;
    c->c148 = 0;
    c->wallpass = 1;
    for (int i = 0; i < FLOOR_GRID_CELLS; i++) {
        c->rooms[i].type = 0;
        c->rooms[i].pat = 0;
    }
    memset(&c->objs, 0, sizeof c->objs);
    memset(&c->movers, 0, sizeof c->movers);
    sync_cfg(c);
    q_ray(c, 3.0f, 5.0f, 3.0f, 0.0f, -10.0f, 0.0f, (*seq)++);
    q_ray(c, 4.0f, 6.0f, 4.0f, 0.0f, -3.0f, 0.0f, (*seq)++);
    q_ground(c, 3.0f, 2.0f, 3.0f, (*seq)++);
    q_ray(c, 0.0f, 5.0f, 0.0f, 200.0f, 0.0f, 0.0f, (*seq)++);
    q_ray(c, -20.0f, 8.0f, 17.0f, 40.0f, 0.0f, 0.0f, (*seq)++);
    q_ray(c, -20.0f, 8.0f, -20.0f, 40.0f, 0.0f, 40.0f, (*seq)++);
    const mapcol_slot_t *s = &old_g_mapcol_slot[0];
    if (s->tris && s->count > 0) {
        for (int k = 0; k < s->count && k < 96; k++) {
            const mapcol_tri_t *t = &s->tris[k];
            const float cx = spill32(((long double)t->vx[0] + t->vx[1] + t->vx[2]) / 3.0L);
            const float cy = spill32(((long double)t->vy[0] + t->vy[1] + t->vy[2]) / 3.0L);
            const float cz = spill32(((long double)t->vz[0] + t->vz[1] + t->vz[2]) / 3.0L);
            q_ground(c, cx, spill32((long double)cy + 2.0), cz, (*seq)++);
            q_ray(c, cx, spill32((long double)cy + 5.0), cz, 0.0f, -10.0f, 0.0f, (*seq)++);
            q_ray(c, cx, spill32((long double)cy + 5.0), cz, 10.0f, 0.0f, 0.0f, (*seq)++);
        }
    }
}

static void wide_queries(uint64_t *seq)
{
    world_cfg_t c;
    memset(&c, 0, sizeof c);
    c.maptype = 0;
    c.wallpass = 1;
    c.objs.n1 = 1;
    c.objs.slot[0] = SLOT_WIDE;
    sync_cfg(&c);
    q_ground(&c, -99.0f, 1.0f, -99.0f, (*seq)++);
    q_ground(&c, -100.0f, 0.5f, -100.0f, (*seq)++);
    q_ray(&c, -99.0f, 5.0f, -99.0f, 0.0f, -10.0f, 0.0f, (*seq)++);
    q_ray(&c, -100.0f, 1.0f, -100.0f, 200.0f, -200.0f, 200.0f, (*seq)++);
    q_ray(&c, -110.0f, 1.0f, -110.0f, 200.0f, -200.0f, 200.0f, (*seq)++);
    /* hit at t=1 in the rightmost query cell: catches range off-by-one */
    q_ray(&c, -100.0f, 200.0f, -100.0f, 200.0f, -200.0f, 200.0f, (*seq)++);
}

static void rebuild_slot0(void)
{
    sg_mesh_t *m = (sg_mesh_t *)malloc(sizeof *m);
    if (!m) { fprintf(stderr, "rebuild alloc failed\n"); exit(1); }
    if (!stages_build_rebuild(m, 500, STAGE_SEED_REBUILD)) {
        fprintf(stderr, "rebuild stage build failed\n"); exit(1);
    }
    install_stage(0, m, 0, "rebuild500");
}

static void build_rooms(floor_room_t rooms[FLOOR_GRID_CELLS], int variant)
{
    for (int y = 0; y < FLOOR_GRID_STRIDE; y++) {
        for (int x = 0; x < FLOOR_GRID_STRIDE; x++) {
            floor_room_t *r = &rooms[y * FLOOR_GRID_STRIDE + x];
            const int sel = (x * 5 + y * 7 + variant * 3) % 30;
            r->type = sel < 12 ? 0 : sel < 21 ? 1 : sel < 25 ? 2 :
                      sel < 27 ? 3 : sel < 28 ? 4 : sel < 29 ? 5 : 6;
            r->pat = (x + 2 * y + variant) % 5;   /* 0,1,2,3 and default 4 */
            r->var = (x * y + variant) % 7;
            r->pad = 0;
        }
    }
}

static void make_configs(void)
{
    uint64_t st = CONFIG_SEED;
    static const int slot_cycle[] = { 0, 1, 0, 2, 1, 0, 3, 1, 0, 4, 5, 6 };
    static const float rot_choices[] = {
        0.0f, 0.0f, 1.57079632679f, -1.57079632679f,
        0.7f, -2.3f, 3.14159265f
    };
    static const int mover_counts[] = { 0, 1, 5, 10, 11, 20 };
    for (int ci = 0; ci < N_CFG; ci++) {
        world_cfg_t *c = &g_cfg[ci];
        memset(c, 0, sizeof *c);
        c->maptype = ci % 3;
        c->c148 = (ci / 3) % 2;
        c->wallpass = (ci / 6) % 2;
        build_rooms(c->rooms, ci * 7 + 3);
        mapcol_objs_t *o = &c->objs;
        o->n1 = 5;
        o->n2 = 3 + (ci % 4);
        for (int j = 0; j < 20; j++) {
            o->slot[j] = slot_cycle[(j * 3 + ci) % 12];
            o->rot[j] = rot_choices[(j * 3 + ci) % 7];
            if (ci == 7 && j == 3) o->rot[j] = NAN;
            o->x[j] = -12.0f + 24.0f * stages_rand01(&st);
            o->y[j] = 0.5f + 3.0f * stages_rand01(&st);
            o->z[j] = -12.0f + 24.0f * stages_rand01(&st);
        }
        mapcol_movers_t *mv = &c->movers;
        mv->on[0] = mover_counts[ci % 6];
        for (int i = 1; i < 100; i++) {
            mv->on[i] = (i <= mv->on[0] && ((i + ci) % 4 != 0)) ? 1 : 0;
            mv->slot[i] = slot_cycle[(i * 2 + ci) % 12];
        }
        for (int i = 0; i < MAPCOL_MOVERS; i++) {
            mv->x[i] = -15.0f + 30.0f * stages_rand01(&st);
            mv->y[i] = 0.2f + 2.0f * stages_rand01(&st);
            mv->z[i] = -15.0f + 30.0f * stages_rand01(&st);
            mv->f6c8[i] = 1.0f;
            mv->f790[i] = stages_rand01(&st);
        }
    }
}

static const float SPECIAL_VALS[] = {
    0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 20.0f, -20.0f, 40.0f, -40.0f,
    0.001f, -0.001f, 39.999f, -39.999f, 1e-30f, 1e30f,
    NAN, INFINITY, -INFINITY
};
#define N_SPECIAL (sizeof SPECIAL_VALS / sizeof SPECIAL_VALS[0])

static void edge_queries(const world_cfg_t *c, uint64_t *seq)
{
    /* Special values in every coordinate; ground and rays. */
    for (size_t ix = 0; ix < N_SPECIAL; ix++) {
        for (size_t iz = 0; iz < N_SPECIAL; iz++) {
            const float x = SPECIAL_VALS[ix], z = SPECIAL_VALS[iz];
            q_ground(c, x, 2.0f, z, (*seq)++);
            q_ground(c, x, SPECIAL_VALS[ix], z, (*seq)++);
        }
    }
    static const float dirvals[] = {
        0.0f, -0.0f, 1.0f, -1.0f, 5.0f, -20.0f, 40.0f, 100.0f,
        NAN, INFINITY, -INFINITY
    };
    const size_t nd = sizeof dirvals / sizeof dirvals[0];
    for (size_t ip = 0; ip < N_SPECIAL; ip++) {
        const float p = SPECIAL_VALS[ip];
        for (size_t id = 0; id < nd; id++) {
            const float d = dirvals[id];
            q_ray(c, p, 2.0f, 1.5f, d, 0.0f, 0.0f, (*seq)++);      /* axis x */
            q_ray(c, p, 2.0f, 1.5f, 0.0f, 0.0f, d, (*seq)++);      /* axis z */
            q_ray(c, 1.5f, p, 1.5f, 0.0f, d, 0.0f, (*seq)++);      /* axis y */
            q_ray(c, p, p, p, d, d, d, (*seq)++);                  /* diagonal */
        }
    }
    q_ray(c, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, (*seq)++);        /* zero length */
    q_ray(c, 1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f, (*seq)++);
    q_ray(c, 3.0f, 5.0f, 3.0f, 0.0f, -10.0f, 0.0f, (*seq)++);      /* tie ray */
    q_ray(c, 3.0f, 5.0f, 3.0f, 0.0f, -1.0f, 0.0f, (*seq)++);
    q_ray(c, 0.0f, 5.0f, 0.0f, 200.0f, 0.0f, 0.0f, (*seq)++);      /* very long */
    q_ray(c, -20.0f, 5.0f, 0.0f, 40.0f, 0.0f, 0.0f, (*seq)++);

    /* Actual loaded triangle vertices, edge midpoints and centroids. */
    for (int slot = 0; slot < MAPCOL_SLOTS; slot++) {
        const mapcol_slot_t *s = &old_g_mapcol_slot[slot];
        if (!s->tris || s->count <= 0) continue;
        const int step = s->count > 24 ? s->count / 24 : 1;
        for (int k = 0; k < s->count; k += step) {
            const mapcol_tri_t *t = &s->tris[k];
            for (int j = 0; j < 3; j++) {
                const float vx = t->vx[j], vy = t->vy[j], vz = t->vz[j];
                q_ground(c, vx, spill32((long double)vy + 1.5), vz, (*seq)++);
                q_ray(c, vx, spill32((long double)vy + 2.0), vz, 0.0f, -10.0f, 0.0f, (*seq)++);
            }
            const float mx = spill32(((long double)t->vx[0] + t->vx[1]) * 0.5L);
            const float my = spill32(((long double)t->vy[0] + t->vy[1]) * 0.5L);
            const float mz = spill32(((long double)t->vz[0] + t->vz[1]) * 0.5L);
            q_ground(c, mx, spill32((long double)my + 1.6), mz, (*seq)++);
            q_ray(c, mx, spill32((long double)my + 3.0), mz, 0.0f, -5.0f, 0.0f, (*seq)++);
            const float cx = spill32(((long double)t->vx[0] + t->vx[1] + t->vx[2]) / 3.0L);
            const float cy = spill32(((long double)t->vy[0] + t->vy[1] + t->vy[2]) / 3.0L);
            const float cz = spill32(((long double)t->vz[0] + t->vz[1] + t->vz[2]) / 3.0L);
            q_ground(c, cx, spill32((long double)cy + 2.0), cz, (*seq)++);
            q_ray(c, cx, spill32((long double)cy + 3.0), cz, 0.0f, -20.0f, 0.0f, (*seq)++);
        }
    }

    /* Query points on the 64-cell index boundaries (from the slot AABB). */
    for (int slot = 1; slot <= 3; slot++) {
        const mapcol_slot_t *s = &old_g_mapcol_slot[slot];
        if (!s->tris || s->count <= 0) continue;
        float xlo = INFINITY, xhi = -INFINITY, zlo = INFINITY, zhi = -INFINITY;
        for (int32_t k = 0; k < s->count; k++) {
            const mapcol_tri_t *t = &s->tris[k];
            if (t->bmin[0] < xlo) xlo = t->bmin[0];
            if (t->bmax[0] > xhi) xhi = t->bmax[0];
            if (t->bmin[2] < zlo) zlo = t->bmin[2];
            if (t->bmax[2] > zhi) zhi = t->bmax[2];
        }
        if (!isfinite(xlo) || !isfinite(xhi) || !isfinite(zlo) || !isfinite(zhi)) continue;
        for (int k = 0; k <= 64; k++) {
            const float fx = (float)k / 64.0f;
            const float x = spill32((long double)xlo + (long double)(xhi - xlo) * fx);
            const float z = spill32((long double)zlo + (long double)(zhi - zlo) * fx);
            q_ground(c, x, 1.0f, z, (*seq)++);
            q_ground(c, x, 4.0f, spill32((long double)zlo + (long double)(zhi - zlo) * (1.0f - fx)), (*seq)++);
            q_ray(c, x, 3.0f, z, 5.0f, 0.0f, 5.0f, (*seq)++);
            q_ray(c, x, 3.0f, z, -1.0f, 0.0f, 0.0f, (*seq)++);
        }
    }
}

static void sample_special_float(uint64_t *st, float *out)
{
    switch (stages_splitmix64(st) % 64) {
    case 0: *out = bitsf(UINT32_C(0x7fc00000)); break;      /* qNaN */
    case 1: *out = bitsf(UINT32_C(0xffc00001)); break;      /* -NaN payload */
    case 2: *out = bitsf(UINT32_C(0x7f800000)); break;      /* +inf */
    case 3: *out = bitsf(UINT32_C(0xff800000)); break;      /* -inf */
    case 4: *out = bitsf(UINT32_C(0x80000000)); break;      /* -0 */
    case 5: *out = bitsf(UINT32_C(0x00000001)); break;      /* denormal */
    case 6: *out = bitsf(UINT32_C(0x7f7fffff)); break;      /* FLT_MAX */
    default: break;
    }
}

static void random_ray(uint64_t *st, uint64_t i, float *px, float *py, float *pz,
                       float *dx, float *dy, float *dz)
{
    *px = -28.0f + 56.0f * stages_rand01(st);
    *py = -8.0f + 18.0f * stages_rand01(st);
    *pz = -28.0f + 56.0f * stages_rand01(st);
    /* Weighted mix: every category appears, with fewer very long rays so
     * the full 3M-query old-vs-new run stays well inside the 60 s limit. */
    const uint64_t r = (i / 2) % 64;
    const uint64_t shape = (r < 3) ? 0 : (r < 5) ? 1 : (r < 6) ? 2 :
                           (r < 7) ? 3 : (r < 8) ? 4 : (r < 33) ? 5 :
                           (r < 34) ? 6 : (r < 44) ? 7 : (r < 54) ? 8 : 9;
    const float len = (shape == 0) ? 1.0f : (shape == 1) ? 5.0f :
                      (shape == 2) ? 20.0f : (shape == 3) ? 40.0f :
                      (shape == 4) ? 120.0f : 8.0f;
    *dx = 0.0f; *dy = 0.0f; *dz = 0.0f;
    switch (shape) {
    case 0: case 1: case 2: case 3: case 4: {
        float ux = stages_rand01(st) * 2.0f - 1.0f;
        float uy = stages_rand01(st) * 2.0f - 1.0f;
        float uz = stages_rand01(st) * 2.0f - 1.0f;
        float m = sqrtf(ux * ux + uy * uy + uz * uz);
        if (!(m > 0.0f)) { ux = 1.0f; m = 1.0f; }
        *dx = ux / m * len; *dy = uy / m * len; *dz = uz / m * len;
        break;
    }
    case 5: /* horizontal, typical actor_ai ray */
        *dx = len * (stages_rand01(st) * 2.0f - 1.0f);
        *dz = len * (stages_rand01(st) * 2.0f - 1.0f);
        break;
    case 6: /* axis parallel x or z, very long */
        if (stages_splitmix64(st) & 1) *dx = (stages_splitmix64(st) & 1) ? 200.0f : -200.0f;
        else *dz = (stages_splitmix64(st) & 1) ? 200.0f : -200.0f;
        break;
    case 7: /* vertical */
        *dy = (stages_splitmix64(st) & 1) ? 40.0f : -40.0f;
        break;
    case 8: /* tiny */
        *dx = (stages_rand01(st) * 2.0f - 1.0f) * 0.001f;
        *dy = (stages_rand01(st) * 2.0f - 1.0f) * 0.001f;
        *dz = (stages_rand01(st) * 2.0f - 1.0f) * 0.001f;
        break;
    default: /* zero length or NaN/Inf */
        if (stages_splitmix64(st) & 1) {
            *dx = *dy = *dz = 0.0f;
        } else {
            *dx = bitsf(UINT32_C(0x7fc00000));
            *dy = bitsf(UINT32_C(0x7f800000));
            *dz = bitsf(UINT32_C(0xff800000));
        }
        break;
    }
    /* Inject NaN/Inf/denormal into inputs occasionally. */
    if ((i % 4093) == 0) sample_special_float(st, px);
    if ((i % 4099) == 0) sample_special_float(st, py);
    if ((i % 4103) == 0) sample_special_float(st, pz);
    if ((i % 4111) == 0) sample_special_float(st, dx);
    if ((i % 4127) == 0) sample_special_float(st, dy);
    if ((i % 4129) == 0) sample_special_float(st, dz);
}

static void bulk_run(uint64_t total, int quick)
{
    uint64_t qst = QUERY_SEED;
    uint64_t seq = 0;
    const uint64_t block = quick ? 5000 : 10000;
    const uint64_t rebuild_at = total / 2;
    int rebuilt = 0;
    int cfg_idx = -1;
    for (uint64_t i = 0; i < total; i++) {
        if (i == rebuild_at && !rebuilt) {
            rebuild_slot0();
            rebuilt = 1;
            cfg_idx = -1;
        }
        const int want_cfg = (int)(((i / block) * 5 + 3) % N_CFG);
        if (want_cfg != cfg_idx) {
            cfg_idx = want_cfg;
            sync_cfg(&g_cfg[cfg_idx]);
        }
        if ((i & 1) == 0) {
            float x = -30.0f + 60.0f * stages_rand01(&qst);
            float y = -10.0f + 20.0f * stages_rand01(&qst);
            float z = -30.0f + 60.0f * stages_rand01(&qst);
            if ((i % 4091) == 0) sample_special_float(&qst, &x);
            if ((i % 4093) == 0) sample_special_float(&qst, &y);
            if ((i % 4099) == 0) sample_special_float(&qst, &z);
            if ((i % 8191) == 0) { x = bitsf(UINT32_C(0x80000000)); y = 1.0f; z = 0.0f; }
            q_ground(&g_cfg[cfg_idx], x, y, z, seq++);
        } else {
            float px, py, pz, dx, dy, dz;
            random_ray(&qst, i, &px, &py, &pz, &dx, &dy, &dz);
            q_ray(&g_cfg[cfg_idx], px, py, pz, dx, dy, dz, seq++);
        }
    }
    if (!rebuilt) rebuild_slot0();
}

int main(int argc, char **argv)
{
    const int quick = argc > 1 && strcmp(argv[1], "--quick") == 0;
    printf("diff_test: mode=%s long_double_bytes=%zu double_bytes=%zu LDBL_MANT_DIG=%d\n",
           quick ? "quick" : "full", sizeof(long double), sizeof(double), LDBL_MANT_DIG);
    printf("seeds: query=0x%016" PRIx64 " config=0x%016" PRIx64
           " feature=0x%016" PRIx64 " crowd600=0x%016" PRIx64
           " crowd2000=0x%016" PRIx64 " feature2500=0x%016" PRIx64
           " inf=0x%016" PRIx64 " rebuild=0x%016" PRIx64 " wide=0x%016" PRIx64
           " crowd2500=0x%016" PRIx64 "\n",
           QUERY_SEED, CONFIG_SEED, STAGE_SEED_FEATURE, STAGE_SEED_CROWD600,
           STAGE_SEED_CROWD2000, STAGE_SEED_FEATURE2500, STAGE_SEED_INF,
           STAGE_SEED_REBUILD, STAGE_SEED_WIDE, STAGE_SEED_CROWD2500);
    if (!setup_stages()) { fprintf(stderr, "setup_stages failed\n"); return 1; }
    make_configs();
    uint64_t seq = 0;
    {
        world_cfg_t canon;
        canonical_queries(&canon, &seq);
    }
    wide_queries(&seq);
    for (int ci = 0; ci < N_CFG; ci++) {
        sync_cfg(&g_cfg[ci]);
        edge_queries(&g_cfg[ci], &seq);
    }
    const uint64_t bulk = quick ? 20000u : 3000000u;
    bulk_run(bulk, quick);
    printf("PASS queries=%" PRIu64 " ground=%" PRIu64 " ray=%" PRIu64 " (total=%" PRIu64 ")\n",
           g_ground_count + g_ray_count, g_ground_count, g_ray_count,
           g_ground_count + g_ray_count);
    if (quick) return 0;
    if (g_ground_count + g_ray_count < 3000000u) {
        fprintf(stderr, "FAIL: fewer than 3,000,000 queries\n");
        return 1;
    }
    return 0;
}
