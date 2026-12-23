/* Host two-worker byte-identity and concurrency test for VITA_DEFER_VERTS.
 *
 * Runs the same deterministic random draws for OFF (one worker) and ON (two
 * workers), comparing every job output byte-for-byte with the serial
 * reference, including colour streams, prep, reused prep, geometry prep and
 * near crossing split/clip jobs.  A trace file written with the actual worker
 * bytes must be identical across worker counts.
 *
 * Optional argv[1]: draw count (default 20000).
 * Optional argv[2]: path to write the actual-output byte trace. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sched.h>
#include <time.h>

#include "vert_jobs.h"
#include "near_jobs.h"
#include "fast_hall.h"
#include "light_geom.h"

#define MAXV 24
#define BATCH 64

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); g_fail = 1; } } while (0)

static uint32_t g_rng = 0x51a7c0deu;
static uint32_t rnd32(void)
{
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return x;
}
static float rndf(float lo, float hi)
{
    return lo + (hi - lo) * ((float)(rnd32() & 0xffffffu) / 16777215.0f);
}

typedef struct { float u, v; } test_uv;

enum { MODE_PREP = 0, MODE_REUSED = 1, MODE_GEOM = 2, MODE_COLOUR = 3,
       MODE_NEAR = 4, MODE_COUNT = 5 };

typedef struct {
    int mode;
    int count;
    int index_count;
    uint16_t indices[MAXV * 2];
    mesh_vertex v[MAXV];
    test_uv uv[MAXV];
    float wvp[16], world[16];
    scene1_maplight_values_t light;
    scene1_fog_values fog;
    surface_prep_in in;
    surface_vertex serial[MAXV];
    surface_vertex out[MAXV];
    surface_reuse_vertex reuse_src[MAXV];
    surface_reuse_vertex expected_reuse[MAXV];
    surface_reuse_vertex *stream;
    surface_geom_vertex geom[MAXV];
    near_jobs_plan plan;
} draw_entry;

static draw_entry g_entries[BATCH];
static int g_batch_count;
static near_jobs_cache g_near_cache;
static fast_hall_cache g_hall;
static uint32_t g_generation;
static unsigned g_batch_epoch;
static FILE *g_trace;
static uint64_t g_digest;
static uint64_t g_exp_jobs, g_exp_vertices;
static uint64_t g_exp_mode[MODE_COUNT], g_exp_mode_vertices[MODE_COUNT];

static void digest_bytes(const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) {
        g_digest ^= b[i];
        g_digest *= UINT64_C(1099511628211);
    }
}

static void trace_bytes(const void *p, size_t n)
{
    if (g_trace && n) (void)fwrite(p, 1, n, g_trace);
}

static void *test_stream_alloc(void *user, unsigned bytes)
{
    (void)user;
    return malloc(bytes);
}

#if VERT_JOBS_WORKERS > 1
static int busy_ge(uint64_t target, uint64_t timeout_us);
#endif
static uint64_t now_us_simple(void);

static void note_expected(int mode, int count, int submitted)
{
    if (!submitted) return;
    g_exp_jobs++;
    g_exp_vertices += (uint64_t)count;
    g_exp_mode[mode]++;
    g_exp_mode_vertices[mode] += (uint64_t)count;
}

static void fill_common(draw_entry *e, int near_draw)
{
    for (int i = 0; i < 16; i++) {
        e->wvp[i] = near_draw ? 0.0f : rndf(-1.5f, 1.5f);
        e->world[i] = rndf(-1.0f, 1.0f);
    }
    if (near_draw) {
        e->wvp[0] = e->wvp[5] = e->wvp[10] = e->wvp[15] = 1.0f;
    } else if ((rnd32() & 3) == 0) {
        e->wvp[15] = 1.0f;
    }
    e->world[15] = 1.0f;
    for (int k = 0; k < 3; k++) {
        e->light.direction[k] = rndf(-1.0f, 1.0f);
        e->light.ambient[k] = rndf(0.0f, 1.0f);
        e->light.diffuse[k] = rndf(0.0f, 1.0f);
    }
    e->fog.enabled = (int)(rnd32() & 1);
    e->fog.start = rndf(-10.0f, 0.0f);
    e->fog.end = e->fog.start + rndf(1.0f, 20.0f);
    e->fog.argb = rnd32();
    e->in.wvp = e->wvp;
    e->in.world = e->world;
    e->in.vertices = e->v;
    e->in.uv = e->uv;
    e->in.uv_stride = sizeof e->uv[0];
    e->in.alpha = (rnd32() & 3) ? 1.0f : rndf(0.0f, 1.0f);
    e->in.alpha_pass = (int)(rnd32() & 3);
    e->in.fog_enabled = (int)(rnd32() & 1);
    e->in.light = (rnd32() & 1) ? &e->light : NULL;
    e->in.fog = e->fog;
    for (int k = 0; k < 3; k++) e->in.emission[k] = rndf(0.0f, 0.5f);
    e->in.inv = (rnd32() & 3) ? 1.0f : rndf(0.5f, 2.0f);
    e->in.mode = (int)(rnd32() % 7);
    e->in.table_factor = (rnd32() % 8 == 0) ? 128 : 0;
    e->in.mover_flash = (int)(rnd32() & 1);
}

static int make_draw(draw_entry *e, int mode)
{
    memset(e, 0, sizeof *e);
    e->mode = mode;
    int near_draw = mode == MODE_NEAR;
    int n = near_draw ? 3 * (1 + (int)(rnd32() % 8))
                      : 1 + (int)(rnd32() % MAXV);
    e->count = n;
    for (int i = 0; i < n; i++) {
        e->v[i] = (mesh_vertex){
            .x = rndf(-4.0f, 4.0f), .y = rndf(-4.0f, 4.0f),
            .z = rndf(-4.0f, 4.0f),
            .nx = rndf(-1.0f, 1.0f), .ny = rndf(-1.0f, 1.0f),
            .nz = rndf(-1.0f, 1.0f),
            .diffuse = rnd32(), .u = rndf(0.0f, 1.0f),
            .v = rndf(0.0f, 1.0f)
        };
        e->uv[i].u = rndf(0.0f, 1.0f);
        e->uv[i].v = rndf(0.0f, 1.0f);
    }
    fill_common(e, near_draw);
    if (near_draw) {
        e->v[0].z = 2.0f;
        e->v[1].z = -2.0f;
        e->v[2].z = -2.0f;
        e->index_count = 3 * (1 + (int)(rnd32() % 6));
        for (int i = 0; i < e->index_count; i++)
            e->indices[i] = (uint16_t)(rnd32() % (uint32_t)n);
        e->indices[0] = 0;
        e->indices[1] = 1;
        e->indices[2] = 2;
    }
    e->in.count = n;
    (void)surface_prep(&e->in, e->serial);

    if (mode == MODE_REUSED) {
        surface_reuse_build(&e->in, e->reuse_src);
        surface_vertex tmp[MAXV];
        (void)surface_prep_reused(&e->in, e->reuse_src, tmp);
        CHECK(memcmp(tmp, e->serial, (size_t)n * sizeof tmp[0]) == 0,
              "serial reused prep differs from full prep (n=%d)", n);
    } else if (mode == MODE_GEOM) {
        surface_geom_build_vertices(&e->in, e->geom);
    } else if (mode == MODE_COLOUR) {
        surface_reuse_build(&e->in, e->expected_reuse);
        for (int i = 0; i < n; i++) {
            CHECK(memcmp(e->expected_reuse[i].scale, e->serial[i].scale,
                         sizeof e->expected_reuse[i].scale) == 0,
                  "serial colour scale differs from full prep");
            CHECK(memcmp(e->expected_reuse[i].bias, e->serial[i].bias,
                         sizeof e->expected_reuse[i].bias) == 0,
                  "serial colour bias differs from full prep");
        }
    } else if (mode == MODE_NEAR) {
        g_generation++;
        CHECK(near_jobs_plan_build(&g_near_cache, &e->plan, &e->in, e, 0,
                                   g_generation) == 1,
              "near plan build failed");
        CHECK(e->plan.inside > 0 && e->plan.inside < e->count,
              "near fixture not crossing (inside=%d count=%d)",
              e->plan.inside, e->count);
        e->plan.in = &e->in;
    }
    return 1;
}

static int submit_draw(draw_entry *e)
{
    int ok = 0;
    g_batch_epoch++;
    switch (e->mode) {
    case MODE_PREP:
    case MODE_NEAR:
        ok = vert_jobs_submit_prep(&e->in, e->out);
        note_expected(MODE_PREP, e->count, ok);
        break;
    case MODE_REUSED:
        ok = vert_jobs_submit_prep_reused(&e->in, e->reuse_src, e->out);
        note_expected(MODE_REUSED, e->count, ok);
        break;
    case MODE_GEOM:
        ok = vert_jobs_submit_prep_geom(&e->in, e->geom, e->out);
        note_expected(MODE_GEOM, e->count, ok);
        break;
    case MODE_COLOUR:
        ok = vert_jobs_colour_stream(&g_hall, &e->in, e,
                                     (int)(e - g_entries), g_batch_epoch,
                                     test_stream_alloc, NULL, &e->stream);
        note_expected(MODE_COLOUR, e->count, ok);
        break;
    default:
        break;
    }
    CHECK(ok, "submit mode %d count %d failed", e->mode, e->count);
    return ok;
}

/* ---- order-preserving split log ------------------------------------- */
typedef struct {
    int kind, count, nidx;
    unsigned char *bytes;
    size_t nbytes;
    uint16_t *idx;
} rec_op;
typedef struct { rec_op op[512]; int nops, overflow; } rec_log;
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
            x->nbytes != y->nbytes || x->nidx != y->nidx) return 0;
        if (x->nbytes && memcmp(x->bytes, y->bytes, x->nbytes) != 0) return 0;
        if (x->nidx &&
            memcmp(x->idx, y->idx, (size_t)x->nidx * sizeof(uint16_t)) != 0)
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
static int sink_indexed(void *user, const surface_vertex *v,
                        const uint16_t *idx, int start, int count)
{
    log_indexed((rec_log *)user, v, idx, start, count);
    return 0;
}
static int sink_poly(void *user, const surface_vertex cut[4], int n)
{
    log_poly((rec_log *)user, cut, n);
    return 0;
}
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

static void verify_near(draw_entry *e)
{
    rec_log stock = { 0 }, opt = { 0 };
    stock_split(e->serial, e->indices, e->index_count, &stock);
    near_jobs_sink sink = { &opt, sink_indexed, sink_poly };
    near_jobs_cross_stats cs;
    int rc = near_jobs_split_optimized(&e->plan, e->out, e->indices,
                                       e->index_count, &e->in, &sink, &cs);
    CHECK(rc == 0, "near split rc=%d", rc);
    CHECK(rec_equal(&stock, &opt), "near split bytes differ from serial");
    rec_free(&stock);
    rec_free(&opt);
}

static void flush_batch(void)
{
    /* Let the worker(s) consume the recorded batch before join (which would
     * otherwise claim READY slots on main immediately). */
    uint64_t t0 = now_us_simple();
    while (vert_jobs_pending() && now_us_simple() - t0 < 20000u)
        (void)sched_yield();
    vert_jobs_join();
    for (int i = 0; i < g_batch_count; i++) {
        draw_entry *e = &g_entries[i];
        size_t bytes;
        if (e->mode == MODE_COLOUR) {
            if (!e->stream) { CHECK(0, "colour stream missing"); continue; }
            bytes = (size_t)e->count * sizeof(surface_reuse_vertex);
            CHECK(memcmp(e->stream, e->expected_reuse, bytes) == 0,
                  "batch %d colour output differs from serial (n=%d)", i,
                  e->count);
            trace_bytes(e->stream, bytes);
            digest_bytes(e->stream, bytes);
            free(e->stream);
            e->stream = NULL;
        } else if (e->mode == MODE_NEAR || e->mode == MODE_PREP ||
                   e->mode == MODE_REUSED || e->mode == MODE_GEOM) {
            bytes = (size_t)e->count * sizeof(surface_vertex);
            CHECK(memcmp(e->out, e->serial, bytes) == 0,
                  "batch %d mode %d output differs from serial (n=%d)", i,
                  e->mode, e->count);
            trace_bytes(e->out, bytes);
            digest_bytes(e->out, bytes);
        }
    }
    fast_hall_clear(&g_hall);
    g_batch_count = 0;
}

static uint64_t now_us_simple(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

#if VERT_JOBS_WORKERS > 1
static int busy_ge(uint64_t target, uint64_t timeout_us)
{
    uint64_t t0 = now_us_simple();
    for (;;) {
        vert_jobs_stats st;
        vert_jobs_get_stats(&st);
        if (st.jobs_worker >= target) return 1;
        if (now_us_simple() - t0 > timeout_us) return 0;
    }
}

static void wait_both_asleep(void)
{
#if VERT_JOBS_WORKERS > 1
    uint64_t t0 = now_us_simple();
    while (!vert_jobs_test_worker_asleep_id(0) ||
           !vert_jobs_test_worker_asleep_id(1)) {
        if (now_us_simple() - t0 > 3000000u) {
            CHECK(0, "workers did not sleep");
            return;
        }
    }
#endif
}
#endif

static void test_stream_dedup(void)
{
    g_batch_count = 0;
    draw_entry *e = &g_entries[0];
    make_draw(e, MODE_COLOUR);
    unsigned epoch = ++g_batch_epoch;
    surface_reuse_vertex *s1 = NULL, *s2 = NULL;
    int ok1 = vert_jobs_colour_stream(&g_hall, &e->in, e, 0, epoch,
                                      test_stream_alloc, NULL, &s1);
    int ok2 = vert_jobs_colour_stream(&g_hall, &e->in, e, 0, epoch,
                                      test_stream_alloc, NULL, &s2);
    CHECK(ok1 && ok2, "duplicate stream lookups failed");
    CHECK(s1 && s1 == s2, "same key/epoch returned a second stream pointer");
    e->stream = s1;
    note_expected(MODE_COLOUR, e->count, ok1);
    draw_entry *p = &g_entries[1];
    make_draw(p, MODE_PREP);
    CHECK(vert_jobs_submit_prep(&p->in, p->out), "dedup prep submit");
    note_expected(MODE_PREP, p->count, 1);
    g_batch_count = 2;
    flush_batch();
}
#if VERT_JOBS_WORKERS > 1

static void test_join_main_jobs(void)
{
    enum { N = 60 };
    FILE *saved_trace = g_trace;
    uint64_t saved_digest = g_digest;
    g_trace = NULL;
    g_batch_count = 0;
    vert_jobs_stats a, b;
    vert_jobs_get_stats(&a);
    vert_jobs_test_set_delay_us(1000);
    for (int i = 0; i < N; i++) {
        int mode = i % 4; /* PREP, REUSED, GEOM, COLOUR */
        draw_entry *e = &g_entries[g_batch_count];
        (void)make_draw(e, mode);
        (void)submit_draw(e);
        g_batch_count++;
    }
    CHECK(busy_ge(a.jobs_worker + 2, 3000000u),
          "workers did not claim jobs before join");
    vert_jobs_join();
    vert_jobs_test_set_delay_us(0);
    vert_jobs_get_stats(&b);
    CHECK(b.jobs_worker - a.jobs_worker >= 2, "workers did not run batch jobs");
    CHECK(b.jobs_main - a.jobs_main >= 1, "main did not run jobs at join");
    CHECK((b.jobs_worker - a.jobs_worker) +
          (b.jobs_main - a.jobs_main) == N, "join job accounting loss");
    CHECK(b.jobs_colour - a.jobs_colour == N / 4, "join colour count");
    CHECK(b.jobs_prep - a.jobs_prep == N / 4, "join prep count");
    CHECK(b.jobs_prep_reused - a.jobs_prep_reused == N / 4,
          "join reused count");
    CHECK(b.jobs_prep_geom - a.jobs_prep_geom == N / 4, "join geom count");
    flush_batch();
    g_trace = saved_trace;
    g_digest = saved_digest;
}

static void test_wake_policy(void)
{
    draw_entry *e = &g_entries[0];
    wait_both_asleep();
    vert_jobs_stats a, b;
    vert_jobs_get_stats(&a);
    make_draw(e, MODE_PREP);
    CHECK(vert_jobs_submit_prep(&e->in, e->out), "single wake submit");
    note_expected(MODE_PREP, e->count, 1);
    uint64_t single_t0 = now_us_simple();
    while (1) {
        vert_jobs_get_stats(&b);
        if (b.jobs - a.jobs >= 1) break;
        if (now_us_simple() - single_t0 > 2000000u) break;
    }
    vert_jobs_join();
    vert_jobs_get_stats(&b);
    CHECK(b.jobs - a.jobs == 1, "single wake job lost/double counted");
    CHECK(b.jobs_worker1 == a.jobs_worker1, "worker1 ran a single-job batch");
    CHECK(b.signals_sent - a.signals_sent == 1,
          "single job sent %llu worker signals (expected 1)",
          (unsigned long long)(b.signals_sent - a.signals_sent));
    CHECK(memcmp(e->out, e->serial, sizeof e->out) == 0, "single wake mismatch");
    wait_both_asleep();
    CHECK(vert_jobs_test_worker_asleep_id(1), "worker1 left asleep state");

    /* Threshold wake: hold worker0 on one job, then queue enough READY jobs
     * to reach VERT_JOBS_WAKE_SECOND_JOBS and require worker1 to run one. */
    wait_both_asleep();
    vert_jobs_get_stats(&a);
    make_draw(e, MODE_PREP);
    vert_jobs_test_set_hold_mask(1u);
    CHECK(vert_jobs_submit_prep(&e->in, e->out), "threshold first submit");
    note_expected(MODE_PREP, e->count, 1);
    {
        uint64_t t0 = now_us_simple();
        while (!(vert_jobs_test_held_mask() & 1u)) {
            if (now_us_simple() - t0 > 2000000u) {
                CHECK(0, "worker0 did not claim held first job");
                break;
            }
        }
    }
    int extra = (int)VERT_JOBS_WAKE_SECOND_JOBS;
    for (int i = 0; i < extra; i++) {
        draw_entry *q = &g_entries[2 + i];
        make_draw(q, MODE_PREP);
        CHECK(vert_jobs_submit_prep(&q->in, q->out), "threshold submit %d", i);
        note_expected(MODE_PREP, q->count, 1);
    }
    {
        uint64_t t0 = now_us_simple();
        int woke = 0;
        while (now_us_simple() - t0 < 2000000u) {
            vert_jobs_get_stats(&b);
            if (b.jobs_worker1 > a.jobs_worker1) { woke = 1; break; }
        }
        CHECK(woke, "threshold queue did not wake second worker");
    }
    vert_jobs_test_set_hold_mask(0u);
    vert_jobs_join();
    CHECK(memcmp(e->out, e->serial, sizeof e->out) == 0,
          "threshold held output mismatch");
    for (int i = 0; i < extra; i++) {
        draw_entry *q = &g_entries[2 + i];
        CHECK(memcmp(q->out, q->serial, sizeof q->out) == 0,
              "threshold queued output %d mismatch", i);
    }
}
#endif

int main(int argc, char **argv)
{
    int draws = 20000;
    const char *trace_path = NULL;
    if (argc > 1) draws = atoi(argv[1]);
    if (argc > 2) trace_path = argv[2];
    if (draws < 1) draws = 1;
    if (trace_path) {
        g_trace = fopen(trace_path, "wb");
        CHECK(g_trace != NULL, "cannot open trace %s", trace_path);
    }
    CHECK(fast_hall_init(&g_hall, 8192) == 0, "hall init");
    near_jobs_cache_reset(&g_near_cache);
    CHECK(vert_jobs_init(), "vert_jobs_init");
#if VERT_JOBS_WORKERS > 1
    {
        uint64_t t0 = now_us_simple();
        while (vert_jobs_test_worker_count() < VERT_JOBS_WORKERS) {
            if (now_us_simple() - t0 > 3000000u) {
                CHECK(0, "second worker did not start");
                break;
            }
        }
    }
#endif
    g_digest = UINT64_C(1469598103934665603);
    int done = 0;
    while (done < draws) {
        int n = draws - done;
        if (n > BATCH) n = BATCH;
        g_batch_count = 0;
        int near_idx[BATCH], near_n = 0;
        for (int i = 0; i < n; i++) {
            int r = (int)(rnd32() % 16);
            int mode = r == 0 ? MODE_NEAR
                     : r <= 4 ? MODE_PREP
                     : r <= 8 ? MODE_REUSED
                     : r <= 11 ? MODE_GEOM : MODE_COLOUR;
            draw_entry *e = &g_entries[g_batch_count];
            (void)make_draw(e, mode);
            (void)submit_draw(e);
            g_batch_count++;
            if (mode == MODE_NEAR) {
                near_idx[near_n++] = g_batch_count - 1;
            }
        }
        if (g_batch_count) flush_batch();
        /* as in the engine: nothing on main waits before the batch end */
        for (int i = 0; i < near_n; i++) verify_near(&g_entries[near_idx[i]]);
        done += n;
    }
    test_stream_dedup();
#if VERT_JOBS_WORKERS > 1
    test_join_main_jobs();
    test_wake_policy();
#endif
    vert_jobs_stats st;
    vert_jobs_get_stats(&st);
    vert_jobs_shutdown();
    vert_jobs_get_stats(&st);
    uint64_t exp_prep = g_exp_mode[MODE_PREP] + g_exp_mode[MODE_NEAR];
    uint64_t exp_prep_v = g_exp_mode_vertices[MODE_PREP] +
                          g_exp_mode_vertices[MODE_NEAR];
    CHECK(st.jobs == g_exp_jobs, "stats jobs %llu expected %llu",
          (unsigned long long)st.jobs, (unsigned long long)g_exp_jobs);
    CHECK(st.vertices == g_exp_vertices, "stats vertices %llu expected %llu",
          (unsigned long long)st.vertices, (unsigned long long)g_exp_vertices);
    CHECK(st.jobs_worker + st.jobs_main == st.jobs,
          "worker/main job split sum mismatch");
    CHECK(st.vertices_worker + st.vertices_main == st.vertices,
          "worker/main vertex split sum mismatch");
    CHECK(st.jobs_colour == g_exp_mode[MODE_COLOUR], "colour job count");
    CHECK(st.jobs_prep == exp_prep, "prep job count");
    CHECK(st.jobs_prep_reused == g_exp_mode[MODE_REUSED], "reused job count");
    CHECK(st.jobs_prep_geom == g_exp_mode[MODE_GEOM], "geom job count");
    CHECK(st.vertices_colour == g_exp_mode_vertices[MODE_COLOUR],
          "colour vertex count");
    CHECK(st.vertices_prep == exp_prep_v, "prep vertex count");
    CHECK(st.vertices_prep_reused == g_exp_mode_vertices[MODE_REUSED],
          "reused vertex count");
    CHECK(st.vertices_prep_geom == g_exp_mode_vertices[MODE_GEOM],
          "geom vertex count");
    CHECK(st.jobs_colour + st.jobs_prep + st.jobs_prep_reused +
          st.jobs_prep_geom == st.jobs, "kind job sum mismatch");
#if VERT_JOBS_WORKERS > 1
    CHECK(st.jobs_worker1 > 0, "second worker ran no jobs");
    CHECK(st.jobs_worker1 < st.jobs_worker,
          "first worker ran no jobs (worker=%llu worker1=%llu)",
          (unsigned long long)st.jobs_worker,
          (unsigned long long)st.jobs_worker1);
    CHECK(st.worker1_busy_us <= st.worker_busy_us,
          "worker1 busy split exceeds total");
#if defined(VITA_VJ_TWO_WORKERS) && VITA_VJ_TWO_WORKERS
    CHECK(st.workers_started == VERT_JOBS_WORKERS,
          "workers_started %d expected %d", st.workers_started,
          VERT_JOBS_WORKERS);
    CHECK(st.worker_error == 0, "worker_error %d", st.worker_error);
#endif
#else
    CHECK(st.jobs_worker > 0, "single worker ran no jobs");
#endif
    if (g_trace) fclose(g_trace);
    fast_hall_destroy(&g_hall);
    if (g_fail) {
        fprintf(stderr, "test_vert_jobs_two_workers: FAILED (workers=%d)\n",
                VERT_JOBS_WORKERS);
        return 1;
    }
    printf("test_vert_jobs_two_workers: OK workers=%d draws=%d jobs=%llu "
           "worker0=%llu worker1=%llu main=%llu digest=%016llx\n",
           VERT_JOBS_WORKERS, draws, (unsigned long long)st.jobs,
           (unsigned long long)(st.jobs_worker
#if VERT_JOBS_WORKERS > 1
               - st.jobs_worker1
#else
               - 0
#endif
           ),
           (unsigned long long)
#if VERT_JOBS_WORKERS > 1
               st.jobs_worker1
#else
               0
#endif
           ,
           (unsigned long long)st.jobs_main,
           (unsigned long long)g_digest);
    return 0;
}
