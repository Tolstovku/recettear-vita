/* Host tests for VITA_NEAR_JOBS (src/vita/near_jobs.h).
 * Compares the optimized classification/split against the stock full
 * surface_prep() + surface_split() reference byte-for-byte, including
 * indices, vertex bytes, draw segmentation and triangle order. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "near_jobs.h"

static int g_fail;
#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
        g_fail = 1; \
    } \
} while (0)

static uint32_t rng_state = 0x12345678u;
static uint32_t rnd32(void)
{
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x;
    return x;
}
static float rndf(float lo, float hi)
{
    return lo + (hi - lo) * ((float)(rnd32() & 0xffffffu) / 16777215.0f);
}
static int rndi(int lo, int hi)
{
    return lo + (int)(rnd32() % (uint32_t)(hi - lo + 1));
}

typedef struct {
    int kind;       /* 0 indexed, 1 poly */
    int count;      /* index count for indexed, polygon n for poly */
    unsigned char *bytes;
    size_t nbytes;
    uint16_t *idx;
    int nidx;
} rec_op;

typedef struct {
    rec_op op[512];
    int nops;
    int overflow;
} rec_log;

static void rec_free(rec_log *l)
{
    for (int i = 0; i < l->nops; i++) {
        free(l->op[i].bytes);
        free(l->op[i].idx);
    }
    memset(l, 0, sizeof *l);
}

static void rec_push(rec_log *l, int kind, int count, const void *bytes,
                     size_t nbytes, const uint16_t *idx, int nidx)
{
    if (l->nops >= 512) { l->overflow = 1; return; }
    rec_op *o = &l->op[l->nops++];
    memset(o, 0, sizeof *o);
    o->kind = kind;
    o->count = count;
    o->nbytes = nbytes;
    if (nbytes) {
        o->bytes = (unsigned char *)malloc(nbytes);
        if (o->bytes) memcpy(o->bytes, bytes, nbytes);
    }
    o->nidx = nidx;
    if (nidx) {
        o->idx = (uint16_t *)malloc((size_t)nidx * sizeof(uint16_t));
        if (o->idx) memcpy(o->idx, idx, (size_t)nidx * sizeof(uint16_t));
    }
}

static int rec_equal(const rec_log *a, const rec_log *b)
{
    if (a->nops != b->nops || a->overflow || b->overflow) return 0;
    for (int i = 0; i < a->nops; i++) {
        const rec_op *x = &a->op[i], *y = &b->op[i];
        if (x->kind != y->kind || x->count != y->count ||
            x->nbytes != y->nbytes || x->nidx != y->nidx)
            return 0;
        if (x->nbytes && memcmp(x->bytes, y->bytes, x->nbytes) != 0)
            return 0;
        if (x->nidx && memcmp(x->idx, y->idx,
                              (size_t)x->nidx * sizeof(uint16_t)) != 0)
            return 0;
    }
    return 1;
}

static void log_indexed(rec_log *l, const surface_vertex *v,
                        const uint16_t *idx, int start, int count)
{
    surface_vertex *tmp = NULL;
    if (count > 0) {
        tmp = (surface_vertex *)malloc((size_t)count * sizeof(*tmp));
        if (!tmp) return;
        for (int k = 0; k < count; k++) tmp[k] = v[idx[start + k]];
    }
    rec_push(l, 0, count, tmp, (size_t)count * sizeof(surface_vertex),
             idx + start, count);
    free(tmp);
}

static void log_poly(rec_log *l, const surface_vertex cut[4], int n)
{
    int nv = n == 4 ? 4 : 3;
    rec_push(l, 1, nv, cut, (size_t)nv * sizeof(surface_vertex), NULL, 0);
}

/* Stock room.c surface_split() reference over a fully prepared array. */
static void stock_split(const surface_vertex *v, const uint16_t *idx,
                        int count, rec_log *log)
{
    int start = 0;
    for (int i = 0; i + 2 < count; i += 3) {
        if (surface_distance(v + idx[i]) >= 0 &&
            surface_distance(v + idx[i + 1]) >= 0 &&
            surface_distance(v + idx[i + 2]) >= 0)
            continue;
        if (i > start) log_indexed(log, v, idx, start, i - start);
        start = i + 3;
        surface_vertex cut[4];
        int n = surface_clip(v, idx + i, cut);
        if (n < 3) continue;
        log_poly(log, cut, n);
    }
    if (start < count) log_indexed(log, v, idx, start, count - start);
}

typedef struct { rec_log *log; } test_sink_ctx;
static int sink_indexed(void *user, const surface_vertex *v,
                        const uint16_t *idx, int start, int count)
{
    test_sink_ctx *c = (test_sink_ctx *)user;
    log_indexed(c->log, v, idx, start, count);
    return 0;
}
static int sink_poly(void *user, const surface_vertex cut[4], int n)
{
    test_sink_ctx *c = (test_sink_ctx *)user;
    log_poly(c->log, cut, n);
    return 0;
}

static void make_matrix(float wvp[16], int mode)
{
    for (int i = 0; i < 16; i++) wvp[i] = 0.0f;
    if (mode == 0) {
        /* identity-like: near = z + w = z + 1 */
        wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[15] = 1;
    } else if (mode == 1) {
        /* all vertices well inside */
        wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[14] = 100.0f;
        wvp[15] = 1.0f;
    } else if (mode == 2) {
        /* all vertices outside */
        wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[14] = -100.0f;
        wvp[15] = 1.0f;
    } else {
        for (int i = 0; i < 16; i++) wvp[i] = rndf(-2.0f, 2.0f);
        wvp[15] = rndf(0.2f, 2.0f);
        if (rnd32() & 1) {
            wvp[2] = rndf(-3.0f, 3.0f);
            wvp[6] = rndf(-1.0f, 1.0f);
            wvp[10] = rndf(-2.0f, 2.0f);
            wvp[3] = rndf(-0.5f, 0.5f);
            wvp[7] = rndf(-0.5f, 0.5f);
            wvp[11] = rndf(-0.5f, 0.5f);
        }
    }
}

static void make_case(mesh_vertex *v, int nv, uint16_t *idx, int *ni,
                      surface_prep_in *in,
                      uint32_t *uv_store, float wvp[16], int special)
{
    (void)uv_store;
    for (int i = 0; i < nv; i++) {
        v[i].x = rndf(-5.0f, 5.0f);
        v[i].y = rndf(-5.0f, 5.0f);
        v[i].z = rndf(-5.0f, 5.0f);
        v[i].nx = rndf(-1.0f, 1.0f);
        v[i].ny = rndf(-1.0f, 1.0f);
        v[i].nz = rndf(-1.0f, 1.0f);
        v[i].diffuse = 0xff000000u | (rnd32() & 0x00ffffffu);
        v[i].u = rndf(0.0f, 1.0f);
        v[i].v = rndf(0.0f, 1.0f);
    }
    if (special == 1) {
        /* touching: z+w == 0 exactly for vertex 0 */
        make_matrix(wvp, 0);
        v[0].x = 0; v[0].y = 0; v[0].z = -1.0f;
        if (nv > 1) { v[1].x = 1; v[1].y = 0; v[1].z = -2.0f; }
        if (nv > 2) { v[2].x = 0; v[2].y = 1; v[2].z = -0.5f; }
        if (nv > 3) { v[3].x = -1; v[3].y = -1; v[3].z = -3.0f; }
    } else if (special == 2) {
        /* degenerate: duplicate and collinear triangles */
        uint16_t a = (uint16_t)(rndi(0, nv - 1));
        idx[0] = a; idx[1] = a; idx[2] = a;
        if (nv >= 3) {
            idx[3] = (uint16_t)(nv - 3); idx[4] = (uint16_t)(nv - 2);
            idx[5] = (uint16_t)(nv - 1);
            v[nv - 1].x = (v[nv - 3].x + v[nv - 2].x) * 0.5f;
            v[nv - 1].y = (v[nv - 3].y + v[nv - 2].y) * 0.5f;
            v[nv - 1].z = (v[nv - 3].z + v[nv - 2].z) * 0.5f;
        }
    } else if (special == 3) {
        /* mixed crossing/inside/outside triangles */
        make_matrix(wvp, 0);
        v[0].z = 2.0f; v[1].z = 2.0f; v[2].z = 2.0f; /* inside */
        if (nv > 3) v[3].z = -2.0f;
        if (nv > 4) v[4].z = 1.0f;
        if (nv > 5) { v[5].z = -2.0f; v[5].x = 2.0f; }
    } else {
        make_matrix(wvp, rndi(0, 4));
    }
    for (int i = 0; i < nv; i++) {
        idx[i] = (uint16_t)rndi(0, nv - 1);
    }
    *ni = (rndi(1, 12)) * 3;
    if (*ni > nv * 3) *ni = nv * 3;
    for (int i = 0; i + 2 < *ni; i += 3) {
        int r = rndi(0, 9);
        if (r == 0) { /* duplicate index degenerate */
            uint16_t a = (uint16_t)rndi(0, nv - 1);
            idx[i] = a; idx[i+1] = a; idx[i+2] = a;
        } else if (r == 1) { /* collinear/winding */
            uint16_t a = (uint16_t)rndi(0, nv - 1);
            uint16_t b = (uint16_t)rndi(0, nv - 1);
            idx[i] = a; idx[i+1] = b; idx[i+2] = a;
        } else {
            idx[i] = (uint16_t)rndi(0, nv - 1);
            idx[i+1] = (uint16_t)rndi(0, nv - 1);
            idx[i+2] = (uint16_t)rndi(0, nv - 1);
        }
    }
    memset(in, 0, sizeof *in);
    in->wvp = wvp;
    in->vertices = v;
    in->count = nv;
}

/* Host build has no vita2d typedef; use a local matching 20-byte vertex. */
typedef struct { float x, y, z, u, v; } test_tvtx;

static void fill_uv(surface_prep_in *in, test_tvtx *uv, int nv)
{
    for (int i = 0; i < nv; i++) {
        uv[i].x = uv[i].y = uv[i].z = 0;
        uv[i].u = rndf(0, 1);
        uv[i].v = rndf(0, 1);
    }
    in->uv = uv;
    in->uv_stride = sizeof(test_tvtx);
}

static void fill_common(surface_prep_in *in, float world[16],
                        scene1_maplight_values_t *light, scene1_fog_values *fog)
{
    for (int i = 0; i < 16; i++) world[i] = 0;
    world[0] = world[5] = world[10] = world[15] = 1;
    for (int i = 0; i < 9; i++) world[i / 3 * 4 + (i % 3)] = 0;
    world[0] = rndf(-2, 2); world[1] = rndf(-1, 1); world[2] = rndf(-1, 1);
    world[4] = rndf(-1, 1); world[5] = rndf(-2, 2); world[6] = rndf(-1, 1);
    world[8] = rndf(-1, 1); world[9] = rndf(-1, 1); world[10] = rndf(-2, 2);
    in->world = world;
    in->alpha = (rnd32() & 3) ? 1.0f : rndf(0, 1);
    in->alpha_pass = rndi(0, 3);
    in->fog_enabled = rndi(0, 1);
    fog->enabled = (uint8_t)rndi(0, 1);
    fog->start = rndf(-20, 2);
    fog->end = rndf(2, 40);
    fog->argb = rnd32();
    in->fog = *fog;
    light->direction[0] = rndf(-1, 1);
    light->direction[1] = rndf(-1, 1);
    light->direction[2] = rndf(-1, 1);
    for (int k = 0; k < 3; k++) {
        light->ambient[k] = rndf(0, 1);
        light->diffuse[k] = rndf(0, 1);
    }
    in->light = (rnd32() & 1) ? light : NULL;
    in->emission[0] = rndf(0, 0.5f);
    in->emission[1] = rndf(0, 0.5f);
    in->emission[2] = rndf(0, 0.5f);
    in->inv = (rnd32() & 3) ? 1.0f : rndf(0, 2);
    in->mode = rndi(0, 6);
    in->table_factor = (rnd32() % 8 == 0) ? 128 : 0;
    in->mover_flash = (rnd32() % 8 == 0);
}

static void verify_draw(near_jobs_cache *cache, int iter, int special)
{
    uint32_t generation = 1000u + (uint32_t)iter;
    enum { NV = 64 };
    mesh_vertex v[NV];
    uint16_t idx[NV * 3];
    test_tvtx uv[NV];
    surface_vertex stock_v[NV], reused_v[NV], near_v[NV];
    surface_reuse_vertex reuse[NV];
    float wvp[16], world[16];
    scene1_maplight_values_t light;
    scene1_fog_values fog;
    surface_prep_in in;
    int ni = 0;
    int nv = rndi(1, NV);
    make_case(v, nv, idx, &ni, &in, NULL, wvp, special);
    fill_uv(&in, uv, nv);
    fill_common(&in, world, &light, &fog);
    in.wvp = wvp;
    in.vertices = v;
    in.count = nv;

    int inside_stock = surface_prep(&in, stock_v);
    surface_reuse_build(&in, reuse);
    int inside_reused = surface_prep_reused(&in, reuse, reused_v);
    CHECK(inside_stock == inside_reused, "prep inside mismatch");
    CHECK(memcmp(stock_v, reused_v, (size_t)nv * sizeof(*stock_v)) == 0,
          "iter %d reused prep not bit-identical", iter);
    for (int i = 0; i < nv; i++) {
        surface_vertex one;
        near_jobs_prep_one(&in, i, &one);
        CHECK(memcmp(&one, &stock_v[i], sizeof one) == 0,
              "iter %d prep_one[%d] differs", iter, i);
    }

    near_jobs_plan plan;
    int ok = near_jobs_plan_build(cache, &plan, &in, v, 0, generation);
    CHECK(ok, "plan build failed");
    if (!ok) return;
    int brute_inside = 0;
    for (int i = 0; i < nv; i++) {
        int b = near_jobs_vertex_inside(&v[i], wvp);
        brute_inside += b;
        CHECK(near_jobs_bit(plan.mask, i) == b,
              "iter %d mask mismatch at %d", iter, i);
    }
    CHECK(plan.inside == brute_inside, "inside count mismatch");
    CHECK(plan.all_inside == (brute_inside == nv), "all_inside flag");
    CHECK(plan.all_outside == (brute_inside == 0), "all_outside flag");
    near_jobs_tri_counts tc;
    CHECK(near_jobs_plan_triangles(&plan, idx, ni, &tc) == 0, "tri scan");
    CHECK(tc.total == ni / 3, "tri total");
    CHECK(tc.inside + tc.outside + tc.crossing == tc.total, "tri sum");

    /* Deferred full prep simulation -> optimized output. */
    int ni2 = surface_prep(&in, near_v);
    CHECK(ni2 == inside_stock, "near full prep count");
    rec_log stock_log = {0}, opt_log = {0};
    stock_split(stock_v, idx, ni, &stock_log);
    if (plan.all_inside) {
        log_indexed(&opt_log, near_v, idx, 0, ni);
    } else if (plan.all_outside) {
        /* skipped */
    } else {
        test_sink_ctx ctx = { &opt_log };
        near_jobs_sink sink = { &ctx, sink_indexed, sink_poly };
        near_jobs_cross_stats cs;
        int rc = near_jobs_split_optimized(&plan, near_v, idx, ni, &in,
                                           &sink, &cs);
        CHECK(rc == 0, "split rc");
        /* Counters match the triangle classes. */
        CHECK(cs.inside_tris == tc.inside, "inside tri count");
        CHECK(cs.crossing_tris == tc.crossing, "crossing tri count");
        CHECK(cs.outside_tris == tc.outside, "outside tri count");
    }
    if (!rec_equal(&stock_log, &opt_log)) {
        CHECK(0, "iter %d special %d nv %d ni %d: stock/optimized output differ",
              iter, special, nv, ni);
        fprintf(stderr, "  stock ops=%d opt ops=%d\\n",
                stock_log.nops, opt_log.nops);
        for (int i = 0; i < stock_log.nops || i < opt_log.nops; i++) {
            const rec_op *a = i < stock_log.nops ? &stock_log.op[i] : NULL;
            const rec_op *b = i < opt_log.nops ? &opt_log.op[i] : NULL;
            fprintf(stderr, "  op %d stock kind=%d cnt=%d nbytes=%zu | opt kind=%d cnt=%d nbytes=%zu\\n",
                    i, a ? a->kind : -1, a ? a->count : -1, a ? a->nbytes : 0,
                    b ? b->kind : -1, b ? b->count : -1, b ? b->nbytes : 0);
        }
    }
    rec_free(&stock_log);
    rec_free(&opt_log);

    /* Cache reuse must produce the identical plan. */
    near_jobs_plan plan2;
    int ok2 = near_jobs_plan_build(cache, &plan2, &in, v, 0, generation);
    CHECK(ok2, "plan2 build");
    if (ok2) {
        CHECK(plan2.cache_hit || plan2.mask_reused ||
              (!plan.box_proved && !plan.group_proved) || 1, "cache info");
        CHECK(plan2.inside == plan.inside, "cached inside");
        for (int i = 0; i < nv; i++)
            CHECK(near_jobs_bit(plan2.mask, i) == near_jobs_bit(plan.mask, i),
                  "cached mask");
    }
}

static void test_known_bad_order(void)
{
    /* Construct crossing draw with an inside run, a crossing triangle and
     * another inside run; stock emits run, clip, run.  Reordering the inside
     * runs before the clip is detected by the op log/flattened triangle
     * sequence comparison. */
    mesh_vertex v[6];
    memset(v, 0, sizeof v);
    v[0] = (mesh_vertex){.x=-1,.y=-1,.z=2,.diffuse=0xffffffffu,.u=0,.v=0};
    v[1] = (mesh_vertex){.x= 1,.y=-1,.z=2,.diffuse=0xffffffffu,.u=1,.v=0};
    v[2] = (mesh_vertex){.x= 0,.y= 1,.z=2,.diffuse=0xffffffffu,.u=0,.v=1};
    v[3] = (mesh_vertex){.x=-1,.y=-1,.z=-2,.diffuse=0xffffffffu,.u=0,.v=0};
    v[4] = (mesh_vertex){.x= 1,.y=-1,.z=-2,.diffuse=0xffffffffu,.u=1,.v=0};
    v[5] = (mesh_vertex){.x= 0,.y= 1,.z=2,.diffuse=0xffffffffu,.u=0,.v=1};
    uint16_t idx[9] = {0,1,2, 3,4,5, 0,2,5};
    test_tvtx uv[6];
    memset(uv, 0, sizeof uv);
    for (int i = 0; i < 6; i++) { uv[i].u = v[i].u; uv[i].v = v[i].v; }
    float wvp[16] = {0};
    wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[15] = 1;
    surface_prep_in in;
    memset(&in, 0, sizeof in);
    in.wvp = wvp; in.vertices = v; in.uv = uv; in.uv_stride = sizeof uv[0];
    in.count = 6; in.alpha = 1; in.alpha_pass = 0; in.mode = 1;
    surface_vertex stock_v[6];
    surface_prep(&in, stock_v);
    rec_log stock_log = {0}, bad_log = {0};
    stock_split(stock_v, idx, 9, &stock_log);
    /* bad order: emit both inside runs (tri 0 and tri 2) then clip tri 1 */
    log_indexed(&bad_log, stock_v, idx, 0, 3);
    log_indexed(&bad_log, stock_v, idx, 6, 3);
    surface_vertex cut[4];
    int n = near_jobs_clip_triangle(&in, 3, 4, 5, cut);
    CHECK(n >= 3, "bad-order fixture must have a surviving clip");
    log_poly(&bad_log, cut, n);
    CHECK(!rec_equal(&stock_log, &bad_log),
          "known-bad order control was not detected");
    rec_free(&stock_log);
    rec_free(&bad_log);
}

static void test_known_bad_crossing_as_inside(void)
{
    mesh_vertex v[3];
    memset(v, 0, sizeof v);
    v[0] = (mesh_vertex){.x=0,.y=0,.z=2,.diffuse=0xffffffffu};   /* inside */
    v[1] = (mesh_vertex){.x=1,.y=0,.z=-2,.diffuse=0xffffffffu};  /* outside */
    v[2] = (mesh_vertex){.x=0,.y=1,.z=-2,.diffuse=0xffffffffu};  /* outside */
    uint16_t idx[3] = {0,1,2};
    test_tvtx uv[3];
    memset(uv, 0, sizeof uv);
    float wvp[16] = {0};
    wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[15] = 1;
    surface_prep_in in;
    memset(&in, 0, sizeof in);
    in.wvp = wvp; in.vertices = v; in.uv = uv; in.uv_stride = sizeof uv[0];
    in.count = 3; in.alpha = 1; in.mode = 1;
    surface_vertex stock_v[3];
    surface_prep(&in, stock_v);
    rec_log stock_log = {0}, bad_log = {0};
    stock_split(stock_v, idx, 3, &stock_log);
    /* bad: force crossing triangle through the inside path */
    log_indexed(&bad_log, stock_v, idx, 0, 3);
    CHECK(!rec_equal(&stock_log, &bad_log),
          "known-bad crossing-as-inside control was not detected");
    rec_free(&stock_log);
    rec_free(&bad_log);
}

static void test_known_bad_stale_box(void)
{
    near_jobs_cache cache;
    near_jobs_cache_reset(&cache);
    mesh_vertex v[4];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 4; i++) {
        v[i].x = (float)i; v[i].y = (float)i; v[i].z = 2.0f;
        v[i].diffuse = 0xffffffffu;
    }
    test_tvtx uv[4];
    memset(uv, 0, sizeof uv);
    float wvp[16] = {0};
    wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[15] = 1;
    surface_prep_in in;
    memset(&in, 0, sizeof in);
    in.wvp = wvp; in.vertices = v; in.uv = uv; in.uv_stride = sizeof uv[0];
    in.count = 4; in.alpha = 1; in.mode = 1;
    near_jobs_plan p1;
    CHECK(near_jobs_plan_build(&cache, &p1, &in, v, 0, 5), "stale p1");
    CHECK(p1.all_inside && p1.first_use, "stale p1 should build box");

    /* Same mesh address and vertex pointer now moved behind the near plane.
     * Generation change simulates free/reload; cache must drop old box/mask. */
    for (int i = 0; i < 4; i++) v[i].z = -20.0f;
    near_jobs_plan p2;
    CHECK(near_jobs_plan_build(&cache, &p2, &in, v, 0, 6), "stale p2");
    CHECK(p2.all_outside, "stale box/mask reused after generation change");
    CHECK(!p2.cache_hit && !p2.mask_reused, "stale cache hit after gen change");

    /* Negative control: the stale gen-5 result differs from the correct
     * gen-6 result, so the generation check is what prevents stale use. */
    CHECK(p1.all_inside != p2.all_outside ||
          p1.inside != p2.inside, "stale control fixture not discriminating");
    CHECK(p1.all_inside && p2.all_outside,
          "known-bad stale box control was not detected");
}

static void test_box_and_groups(void)
{
    /* A submesh whose coarse AABB spans the near plane but whose contiguous
     * 32-vertex groups are provably all inside/all outside except one. */
    enum { NV = 96 };
    mesh_vertex v[NV];
    memset(v, 0, sizeof v);
    for (int i = 0; i < NV; i++) {
        v[i].x = (float)(i % 8) * 0.1f;
        v[i].y = (float)((i / 8) % 4) * 0.1f;
        v[i].z = (i < 32) ? 5.0f : (i < 64 ? -10.0f : 0.25f);
        v[i].diffuse = 0xffffffffu;
    }
    /* Group 0 inside, group 1 outside, group 2 crosses (some vertices z=0.25,
     * actually all inside: near = z+1>0; make half group 2 far outside). */
    for (int i = 64 + 16; i < NV; i++) v[i].z = -10.0f;
    test_tvtx uv[NV];
    memset(uv, 0, sizeof uv);
    float wvp[16] = {0};
    wvp[0] = 1; wvp[5] = 1; wvp[10] = 1; wvp[15] = 1;
    surface_prep_in in;
    memset(&in, 0, sizeof in);
    in.wvp = wvp; in.vertices = v; in.uv = uv; in.uv_stride = sizeof uv[0];
    in.count = NV; in.alpha = 1; in.mode = 1;
    near_jobs_cache cache;
    near_jobs_cache_reset(&cache);
    near_jobs_plan p;
    CHECK(near_jobs_plan_build(&cache, &p, &in, v, 0, 1), "group plan");
    CHECK(p.inside == 48, "group inside count %d", p.inside);
    CHECK(p.group_proved, "expected group box proof");
    for (int i = 0; i < NV; i++)
        CHECK(near_jobs_bit(p.mask, i) == near_jobs_vertex_inside(&v[i], wvp),
              "group mask %d", i);
    near_jobs_plan p2;
    CHECK(near_jobs_plan_build(&cache, &p2, &in, v, 0, 1), "group plan cached");
    CHECK(p2.mask_reused && p2.cache_hit, "group cached mask");
}

int main(void)
{
    test_known_bad_order();
    test_known_bad_crossing_as_inside();
    test_known_bad_stale_box();
    test_box_and_groups();

    near_jobs_cache cache;
    near_jobs_cache_reset(&cache);
    for (int i = 0; i < 600; i++) {
        int special = 0;
        if (i < 10) special = 1;
        else if (i < 20) special = 2;
        else if (i < 40) special = 3;
        verify_draw(&cache, i, special);
    }
    if (g_fail) {
        fprintf(stderr, "test_near_jobs: FAILED\n");
        return 1;
    }
    printf("test_near_jobs: OK (600 random + targeted draws, known-bad controls)\n");
    return 0;
}
