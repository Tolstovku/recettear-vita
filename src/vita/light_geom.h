#pragma once
/* VITA_LIGHT_GEOM: direction-independent lighting geometry tier for the
 * Hall CPU colour cache (fast_hall.h).
 *
 * The existing VITA_LIGHT_SPLIT layer caches each vertex's diffuse channels
 * and clamped dot product keyed by mesh, normal matrix, light direction and
 * inv.  Dynamic dungeon lighting (maplight mode 1) pulses diffuse/ambient
 * every frame, which invalidates the derived colour cache on every frame.
 * Whenever the camera yaw also changes, the light direction changes and the
 * split cache is flushed as well, so the transformed normal, inverse length,
 * diffuse decode and dot are rebuilt for every draw on every frame.
 *
 * This tier keeps the geometry-only inputs (per-vertex diffuse channels,
 * world-transformed normal components and their inverse length) keyed
 * WITHOUT direction or inv.  A per-entry tag records the direction/inv whose
 * dot product is currently stored.  If the tag matches, dot is reused (the
 * same fast path as VITA_LIGHT_SPLIT); if only the direction/inv changed,
 * dot is recomputed from the cached normal data and the tag updated.  The
 * final colour application is specialized for the common lit/unlit,
 * table-factor and mode cases and for the constant overlay alpha
 * (alpha_pass 2/3), preserving the exact operation order, clamp/saturation,
 * mode mapping and vertex order of surface_split_final_build().
 *
 * Nothing camera-dependent (clip position, near-plane count, fog) is stored
 * here: surface_prep_reused() still computes those per draw in order.  All
 * geometry/dot/final values are bit-identical to the reference functions;
 * any disabled, invalid, entry-full, arena-full or table-full condition
 * bails out to the caller's unchanged surface_reuse_build() fallback. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "surface_prep.h"

#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM && \
    (!defined(VITA_FAST_HALL) || !defined(VITA_LIGHT_SPLIT))
#error "VITA_LIGHT_GEOM requires VITA_FAST_HALL and VITA_LIGHT_SPLIT"
#endif

/* VITA_OBJECT_GPU prerequisite guard. */
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU && \
    (!defined(VITA_FAST_OPAQUE) || !defined(VITA_FAST_HALL) || \
     !defined(VITA_LIGHT_GEOM) || !defined(VITA_SURFACE_REUSE) || \
     !defined(VITA_LIGHT_SPLIT))
#error "VITA_OBJECT_GPU requires VITA_FAST_OPAQUE, VITA_FAST_HALL, VITA_LIGHT_GEOM, VITA_SURFACE_REUSE and VITA_LIGHT_SPLIT"
#endif

#ifndef FAST_HALL_GEOM_ENTRIES
#define FAST_HALL_GEOM_ENTRIES FAST_HALL_ENTRIES
#endif
#ifndef FAST_HALL_GEOM_BUCKETS
#define FAST_HALL_GEOM_BUCKETS FAST_HALL_BUCKETS
#endif
#if (FAST_HALL_GEOM_BUCKETS & (FAST_HALL_GEOM_BUCKETS - 1)) != 0
#error "FAST_HALL_GEOM_BUCKETS must be a power of two"
#endif
_Static_assert(FAST_HALL_GEOM_BUCKETS > FAST_HALL_GEOM_ENTRIES,
               "geometry hash table needs an empty slot at every entry count");

/* One cached vertex.  c[3] and dot are the first 16 bytes so the NEON
 * finalizer can load them with one vld1q_f32; n[3]/invlen are the cached
 * direction-independent geometry used to refresh dot after a turn. */
typedef struct {
    float c[3];      /* diffuse channels: exact ((byte)/255.f) */
    float dot;       /* clamped N.L dot for last_dir/last_inv */
    float n[3];      /* world-transformed normal, exact baseline bits */
    float invlen;    /* inverse_length(n[0], n[1], n[2]) */
} surface_geom_vertex;
_Static_assert(sizeof(surface_geom_vertex) == 32, "geometry vertex layout");

typedef struct {
    const void *mesh, *vertices;
    uint32_t generation;
    int submesh, count, lit;
    float normal[9]; /* world normal matrix, zero when unlit (unused) */
} surface_geom_key;

typedef struct {
    surface_geom_key key;
    uint32_t first;
    float last_dir[3];   /* direction for which dot is valid */
    float last_inv;      /* inv for which dot is valid */
    int last_lit;
    int dot_valid;
} surface_geom_entry;

/* Explicit cumulative counters/bailout reasons (never reset by clear; use
 * fast_hall_geom_reset_stats or vita_light_geom_stats_reset). */
typedef struct {
    uint64_t lookups;          /* geometry lookup calls */
    uint64_t key_hits;         /* key found (dot_hits + dot_rebuilds) */
    uint64_t dot_hits;         /* key + dot tag hit: dot reused, no dot loop */
    uint64_t dot_rebuilds;     /* key hit, dot tag stale: dot refreshed */
    uint64_t builds;           /* new geometry entries built from the mesh */
    uint64_t fulls;            /* bailouts because entry/arena/table full */
    uint64_t bail_disabled;    /* cache disabled or arena NULL */
    uint64_t bail_bad_arg;     /* count<=0 or NULL vertices */
    uint64_t bail_full_entries;/* entry table full */
    uint64_t bail_full_arena;  /* vertex arena full */
    uint64_t bail_full_table;  /* hash probe exhausted */
    uint64_t fallback_reference; /* lookups returning NULL -> surface_reuse_build */
    uint64_t build_vertices;   /* vertices built from mesh */
    uint64_t dot_rebuild_vertices; /* vertices whose dot was refreshed */
    uint64_t dot_hit_vertices; /* vertices whose cached dot was reused */
    uint64_t final_builds;     /* final colour writes through this tier */
    uint64_t final_vertices;   /* vertices finalized through this tier */
    uint64_t clears;           /* structural clears (generation/init/clear) */
    uint64_t generation_flushes; /* frame clears caused by mesh generation */
    uint64_t full_resets;      /* frame clears reclaiming a saturated geom cache */
    uint64_t direction_kept;   /* frames retaining cache across dir change */
    /* Hall colour-tier hit/build/fallback instrumentation (GEOM path only):
     * colour_lookups == colour_hits + colour_builds + colour_full +
     * colour_off.  prep_fallbacks counts fast_hall_prep() calls that took
     * the reference preparation path; prep_calls counts all calls. */
    uint64_t colour_lookups;
    uint64_t colour_hits;
    uint64_t colour_builds;
    uint64_t colour_full;      /* entry/arena/probe full -> reference prep */
    uint64_t colour_off;       /* disabled/bad arg -> reference prep */
    uint64_t prep_calls;
    uint64_t prep_fallbacks;
} fast_hall_geom_stats;

typedef struct {
    surface_geom_vertex *arena;/* CPU-only; never handed to GXM */
    uint32_t capacity, used;   /* in vertices */
    int entries, disabled, full;
    surface_geom_entry entry[FAST_HALL_GEOM_ENTRIES];
    int32_t table[FAST_HALL_GEOM_BUCKETS]; /* entry index + 1, 0 = empty */
    fast_hall_geom_stats stats;
} fast_hall_geom;

/* room.c exports the cumulative counters when the option is ON. */
const fast_hall_geom_stats *vita_light_geom_stats(void);
void vita_light_geom_stats_reset(void);

static inline void fast_hall_geom_init_stats(fast_hall_geom_stats *st)
{
    memset(st, 0, sizeof *st);
}

static inline int fast_hall_geom_init(fast_hall_geom *g, uint32_t capacity)
{
    memset(g, 0, sizeof *g);
    g->arena = capacity ? malloc((size_t)capacity * sizeof *g->arena) : NULL;
    if (!g->arena) { g->disabled = 1; return -1; }
    g->capacity = capacity;
    return 0;
}

static inline void fast_hall_geom_destroy(fast_hall_geom *g)
{
    free(g->arena);
    memset(g, 0, sizeof *g);
    g->disabled = 1;
}

static inline void fast_hall_geom_clear(fast_hall_geom *g)
{
    g->used = 0;
    g->entries = 0;
    g->full = 0;
    memset(g->table, 0, sizeof g->table);
    g->stats.clears++;
}

static inline void fast_hall_geom_reset_stats(fast_hall_geom *g)
{
    fast_hall_geom_init_stats(&g->stats);
}

static inline void surface_geom_build_vertices(const surface_prep_in *in,
                                               surface_geom_vertex *dst)
{
    const int lit = in->light != NULL;
    const float *d = lit ? in->light->direction : NULL;
    const float inv = in->inv;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_geom_vertex g;
        for (int k = 0; k < 3; k++)
            g.c[k] = ((v->diffuse >> (16 - 8 * k)) & 255) / 255.f;
        if (lit) {
            float n[3];
            for (int k = 0; k < 3; k++)
                n[k] = v->nx * in->world[k] + v->ny * in->world[4 + k] +
                       v->nz * in->world[8 + k];
            const float il = inverse_length(n[0], n[1], n[2]);
            g.n[0] = n[0]; g.n[1] = n[1]; g.n[2] = n[2];
            g.invlen = il;
            g.dot = surface_max0(
                -(n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) * inv * il);
        } else {
            g.n[0] = 0.f; g.n[1] = 0.f; g.n[2] = 0.f;
            g.invlen = 0.f;
            g.dot = 0.f;
        }
        dst[i] = g;
    }
}

static inline void surface_geom_refresh_dot(const surface_prep_in *in,
                                            surface_geom_vertex *dst, int count)
{
    const int lit = in->light != NULL;
    const float *d = lit ? in->light->direction : NULL;
    const float inv = in->inv;
    for (int i = 0; i < count; i++) {
        if (lit) {
            const float n0 = dst[i].n[0];
            const float n1 = dst[i].n[1];
            const float n2 = dst[i].n[2];
            dst[i].dot = surface_max0(
                -(n0 * d[0] + n1 * d[1] + n2 * d[2]) * inv * dst[i].invlen);
        } else {
            dst[i].dot = 0.f;
        }
    }
}

/* Exact scalar final colour application.  All expressions, operation order,
 * clamp/saturation and mode mapping match surface_split_final_build()/
 * surface_channel().  table_factor outputs do not depend on the lit colour,
 * so that branch only writes the constant scale/bias and alpha. */
static inline void surface_geom_final_scalar(const surface_prep_in *in,
                                             const surface_geom_vertex *src,
                                             surface_reuse_vertex *dst)
{
    const int count = in->count;
    if (count <= 0) return;
    const int alpha_per_vertex = (in->alpha_pass == 0 || in->alpha_pass == 1);
    const int table_factor = in->table_factor;
    if (table_factor) {
        const float table_diffuse = table_factor / 255.f;
        const float bias_value = table_diffuse - 0.5f;
        for (int i = 0; i < count; i++) {
            surface_reuse_vertex r;
            r.scale[0] = 1.f; r.scale[1] = 1.f; r.scale[2] = 1.f;
            r.scale[3] = alpha_per_vertex
                ? ((in->vertices[i].diffuse >> 24) / 255.f) : 0.f;
            r.bias[0] = bias_value; r.bias[1] = bias_value;
            r.bias[2] = bias_value; r.bias[3] = 0.f;
            dst[i] = r;
            if (!alpha_per_vertex)
                memcpy(&dst[i].scale[3], &in->alpha, sizeof in->alpha);
        }
        return;
    }
    const int lit = in->light != NULL;
    const float *ambient = lit ? in->light->ambient : NULL;
    const float *diffuse = lit ? in->light->diffuse : NULL;
    const int m = in->mover_flash ? 3 : in->mode;
    const int norm_mode = ((m % 7) + 7) % 7;

#define SURFACE_GEOM_LOOP(LIGHT_CODE, MODE_BODY) \
    for (int i = 0; i < count; i++) { \
        const surface_geom_vertex *g = src + i; \
        surface_reuse_vertex r; \
        r.scale[0] = 0.f; r.scale[1] = 0.f; r.scale[2] = 0.f; \
        r.scale[3] = alpha_per_vertex \
            ? ((in->vertices[i].diffuse >> 24) / 255.f) : 0.f; \
        r.bias[0] = 0.f; r.bias[1] = 0.f; r.bias[2] = 0.f; r.bias[3] = 0.f; \
        for (int k = 0; k < 3; k++) { \
            float c = g->c[k]; \
            LIGHT_CODE \
            const float rgb = surface_clamp01(c); \
            MODE_BODY; \
        } \
        dst[i] = r; \
        if (!alpha_per_vertex) \
            memcpy(&dst[i].scale[3], &in->alpha, sizeof in->alpha); \
    }
#define SURFACE_GEOM_MODE_0 r.bias[k] = rgb
#define SURFACE_GEOM_MODE_1 r.scale[k] = rgb
#define SURFACE_GEOM_MODE_2 r.scale[k] = 2.f * rgb
#define SURFACE_GEOM_MODE_3 do { r.scale[k] = 1.f; r.bias[k] = rgb; } while (0)
#define SURFACE_GEOM_MODE_4 do { r.scale[k] = 1.f; r.bias[k] = rgb - 0.5f; } while (0)
#define SURFACE_GEOM_MODE_5 do { r.scale[k] = -1.f; r.bias[k] = rgb; } while (0)
#define SURFACE_GEOM_MODE_6 do { r.scale[k] = 1.f - rgb; r.bias[k] = rgb; } while (0)
#define SURFACE_GEOM_LIT_CODE \
    c = c * (ambient[k] + diffuse[k] * g->dot) + in->emission[k];
#define SURFACE_GEOM_CASE(LIGHT_CODE, MODE) \
    case MODE: SURFACE_GEOM_LOOP(LIGHT_CODE, SURFACE_GEOM_MODE_##MODE) break;

    if (lit) {
        switch (norm_mode) {
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 0)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 1)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 2)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 3)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 4)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 5)
            SURFACE_GEOM_CASE(SURFACE_GEOM_LIT_CODE, 6)
        }
    } else {
        switch (norm_mode) {
            SURFACE_GEOM_CASE(/* no light */, 0)
            SURFACE_GEOM_CASE(/* no light */, 1)
            SURFACE_GEOM_CASE(/* no light */, 2)
            SURFACE_GEOM_CASE(/* no light */, 3)
            SURFACE_GEOM_CASE(/* no light */, 4)
            SURFACE_GEOM_CASE(/* no light */, 5)
            SURFACE_GEOM_CASE(/* no light */, 6)
        }
    }
#undef SURFACE_GEOM_CASE
#undef SURFACE_GEOM_LIT_CODE
#undef SURFACE_GEOM_MODE_6
#undef SURFACE_GEOM_MODE_5
#undef SURFACE_GEOM_MODE_4
#undef SURFACE_GEOM_MODE_3
#undef SURFACE_GEOM_MODE_2
#undef SURFACE_GEOM_MODE_1
#undef SURFACE_GEOM_MODE_0
#undef SURFACE_GEOM_LOOP
}

#ifdef VITA_PREP_NEON
/* Exact NEON counterpart of the scalar tier, matching
 * surface_neon_split_final()'s operation order and byte/255 table.  The
 * lit/unlit, mode and table-factor branches are hoisted out of the vertex
 * loop; alpha stays the same per-vertex table lookup for passes 0/1 and the
 * same constant factor for overlay passes 2/3. */
static inline void surface_neon_geom_final(const surface_prep_in *in,
                                           const surface_geom_vertex *src,
                                           surface_reuse_vertex *dst)
{
    const int count = in->count;
    if (count <= 0) return;
    const int alpha_per_vertex = (in->alpha_pass == 0 || in->alpha_pass == 1);
    if (in->table_factor) {
        const float table_diffuse = in->table_factor / 255.f;
        const float32x4_t one = vdupq_n_f32(1.f);
        const float32x4_t biasv = vsetq_lane_f32(
            0.f, vdupq_n_f32(table_diffuse - 0.5f), 3);
        for (int i = 0; i < count; i++) {
            const float alpha = alpha_per_vertex
                ? surface_neon_byte_over_255[in->vertices[i].diffuse >> 24]
                : in->alpha;
            vst1q_f32(&dst[i].scale[0], vsetq_lane_f32(alpha, one, 3));
            vst1q_f32(&dst[i].bias[0], biasv);
        }
        return;
    }
    surface_neon_color_ctx color;
    surface_neon_color_ctx_init(&color, in);
    const float32x4_t zero = vdupq_n_f32(0.f);
    const float32x4_t one = vdupq_n_f32(1.f);
    const float32x4_t minus_one = vdupq_n_f32(-1.f);

#define SURFACE_NEON_GEOM_LOOP(LIGHT_CODE, MODE_BODY) \
    for (int i = 0; i < count; i++) { \
        const float32x4_t s = vld1q_f32(&src[i].c[0]); \
        float32x4_t rgb = s; \
        LIGHT_CODE \
        rgb = surface_neon_clamp01_f32(rgb); \
        float32x4_t scale, bias; \
        MODE_BODY; \
        const float alpha = alpha_per_vertex \
            ? surface_neon_byte_over_255[in->vertices[i].diffuse >> 24] \
            : in->alpha; \
        vst1q_f32(&dst[i].scale[0], vsetq_lane_f32(alpha, scale, 3)); \
        vst1q_f32(&dst[i].bias[0], vsetq_lane_f32(0.f, bias, 3)); \
    }
#define SURFACE_NEON_GEOM_MODE_0 scale = zero; bias = rgb
#define SURFACE_NEON_GEOM_MODE_1 scale = rgb; bias = zero
#define SURFACE_NEON_GEOM_MODE_2 scale = vmulq_f32(vdupq_n_f32(2.f), rgb); bias = zero
#define SURFACE_NEON_GEOM_MODE_3 scale = one; bias = rgb
#define SURFACE_NEON_GEOM_MODE_4 scale = one; bias = vsubq_f32(rgb, vdupq_n_f32(0.5f))
#define SURFACE_NEON_GEOM_MODE_5 scale = minus_one; bias = rgb
#define SURFACE_NEON_GEOM_MODE_6 scale = vsubq_f32(vdupq_n_f32(1.f), rgb); bias = rgb
#define SURFACE_NEON_GEOM_LIT_CODE \
    const float32x4_t term = vaddq_f32(color.ambient, \
        vmulq_lane_f32(color.diffuse, vget_high_f32(s), 1)); \
    rgb = vaddq_f32(vmulq_f32(s, term), color.emission);
#define SURFACE_NEON_GEOM_CASE(LIGHT_CODE, MODE) \
    case MODE: SURFACE_NEON_GEOM_LOOP(LIGHT_CODE, SURFACE_NEON_GEOM_MODE_##MODE) break;

    if (color.lit) {
        switch (color.norm_mode) {
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 0)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 1)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 2)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 3)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 4)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 5)
            SURFACE_NEON_GEOM_CASE(SURFACE_NEON_GEOM_LIT_CODE, 6)
        }
    } else {
        switch (color.norm_mode) {
            SURFACE_NEON_GEOM_CASE(/* no light */, 0)
            SURFACE_NEON_GEOM_CASE(/* no light */, 1)
            SURFACE_NEON_GEOM_CASE(/* no light */, 2)
            SURFACE_NEON_GEOM_CASE(/* no light */, 3)
            SURFACE_NEON_GEOM_CASE(/* no light */, 4)
            SURFACE_NEON_GEOM_CASE(/* no light */, 5)
            SURFACE_NEON_GEOM_CASE(/* no light */, 6)
        }
    }
#undef SURFACE_NEON_GEOM_CASE
#undef SURFACE_NEON_GEOM_LIT_CODE
#undef SURFACE_NEON_GEOM_MODE_6
#undef SURFACE_NEON_GEOM_MODE_5
#undef SURFACE_NEON_GEOM_MODE_4
#undef SURFACE_NEON_GEOM_MODE_3
#undef SURFACE_NEON_GEOM_MODE_2
#undef SURFACE_NEON_GEOM_MODE_1
#undef SURFACE_NEON_GEOM_MODE_0
#undef SURFACE_NEON_GEOM_LOOP
}
#endif

static inline void surface_geom_final_build(const surface_prep_in *in,
                                            const surface_geom_vertex *src,
                                            surface_reuse_vertex *dst)
{
#ifdef VITA_PREP_NEON
    surface_neon_geom_final(in, src, dst);
#else
    surface_geom_final_scalar(in, src, dst);
#endif
}

/* Four independent FNV-style lanes over 64-bit words: same deterministic
 * key->bucket mapping (equal keys always hash equal; collisions are resolved
 * by full memcmp), but the multiply dependency chain is 4x shorter. */
static inline uint32_t fast_hall_geom_hash(const surface_geom_key *key)
{
    const uint8_t *p = (const uint8_t *)key;
    const size_t n = sizeof *key;
    size_t i = 0;
    uint64_t h0 = UINT64_C(1469598103934665603);
    uint64_t h1 = UINT64_C(0x9e3779b97f4a7c15);
    uint64_t h2 = UINT64_C(0xc2b2ae3d27d4eb4f);
    uint64_t h3 = UINT64_C(0x165667b19e3779f9);
    for (; i + 32 <= n; i += 32) {
        uint64_t w0, w1, w2, w3;
        memcpy(&w0, p + i, 8); memcpy(&w1, p + i + 8, 8);
        memcpy(&w2, p + i + 16, 8); memcpy(&w3, p + i + 24, 8);
        h0 = (h0 ^ w0) * UINT64_C(1099511628211);
        h1 = (h1 ^ w1) * UINT64_C(1099511628211);
        h2 = (h2 ^ w2) * UINT64_C(1099511628211);
        h3 = (h3 ^ w3) * UINT64_C(1099511628211);
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h0 = (h0 ^ w) * UINT64_C(1099511628211);
    }
    for (; i < n; i++)
        h0 = (h0 ^ p[i]) * UINT64_C(1099511628211);
    h0 ^= h1;
    h2 ^= h3;
    h0 ^= h2;
    h0 ^= h0 >> 32;
    return (uint32_t)h0;
}

/* Returns the geometry/dot stream for a key, or NULL on any bailout so the
 * caller takes its unchanged reference surface_reuse_build() path.  On a key
 * hit with a stale direction/inv tag, dot is refreshed in place from the
 * cached normals and the tag updated. */
static inline const surface_geom_vertex *fast_hall_geom_lookup(
    fast_hall_geom *g, const surface_prep_in *in, const void *mesh, int submesh,
    uint32_t generation)
{
    fast_hall_geom_stats *st = &g->stats;
    st->lookups++;
    if (g->disabled || !g->arena) {
        st->bail_disabled++;
        st->fallback_reference++;
        return NULL;
    }
    if (in->count <= 0 || !in->vertices) {
        st->bail_bad_arg++;
        st->fallback_reference++;
        return NULL;
    }
    const int lit = in->light != NULL;
    surface_geom_key key;
    key.mesh = mesh;
    key.vertices = in->vertices;
    key.generation = generation;
    key.submesh = submesh;
    key.count = in->count;
    key.lit = lit;
    if (lit) {
        for (int r = 0; r < 3; r++)
            for (int col = 0; col < 3; col++)
                key.normal[3 * r + col] = in->world[4 * r + col];
    } else {
        memset(key.normal, 0, sizeof key.normal);
    }
    /* Zero trailing ABI padding (not the filled fields) for deterministic
     * memcmp/hash across frames. */
    {
        const uint8_t *base = (const uint8_t *)&key;
        const uint8_t *end = (const uint8_t *)(key.normal + 9);
        size_t used = (size_t)(end - base);
        if (used < sizeof key) memset((uint8_t *)&key + used, 0, sizeof key - used);
    }
    const uint32_t mask = FAST_HALL_GEOM_BUCKETS - 1;
    uint32_t b = fast_hall_geom_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_GEOM_BUCKETS; ++probes) {
        int32_t slot = g->table[b];
        if (!slot) {
            if (g->entries >= FAST_HALL_GEOM_ENTRIES) {
                g->full = 1;
                st->fulls++;
                st->bail_full_entries++;
                st->fallback_reference++;
                return NULL;
            }
            if ((uint32_t)in->count > g->capacity - g->used) {
                g->full = 1;
                st->fulls++;
                st->bail_full_arena++;
                st->fallback_reference++;
                return NULL;
            }
            const int e = g->entries++;
            surface_geom_entry *en = &g->entry[e];
            en->key = key;
            en->first = g->used;
            g->used += (uint32_t)in->count;
            surface_geom_build_vertices(in, g->arena + en->first);
            en->last_lit = lit;
            en->dot_valid = 1;
            if (lit) {
                memcpy(en->last_dir, in->light->direction, sizeof en->last_dir);
                en->last_inv = in->inv;
            } else {
                memset(en->last_dir, 0, sizeof en->last_dir);
                en->last_inv = 0.f;
            }
            g->table[b] = e + 1;
            st->builds++;
            st->build_vertices += (uint64_t)in->count;
            return g->arena + en->first;
        }
        surface_geom_entry *e = &g->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            st->key_hits++;
            int valid = e->dot_valid && e->last_lit == lit;
            if (valid && lit) {
                valid = memcmp(e->last_dir, in->light->direction,
                               sizeof e->last_dir) == 0 &&
                        memcmp(&e->last_inv, &in->inv,
                               sizeof e->last_inv) == 0;
            }
            if (!valid) {
                surface_geom_refresh_dot(in, g->arena + e->first, in->count);
                e->last_lit = lit;
                e->dot_valid = 1;
                if (lit) {
                    memcpy(e->last_dir, in->light->direction,
                           sizeof e->last_dir);
                    e->last_inv = in->inv;
                } else {
                    memset(e->last_dir, 0, sizeof e->last_dir);
                    e->last_inv = 0.f;
                }
                st->dot_rebuilds++;
                st->dot_rebuild_vertices += (uint64_t)in->count;
            } else {
                st->dot_hits++;
                st->dot_hit_vertices += (uint64_t)in->count;
            }
            return g->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    g->full = 1;
    st->fulls++;
    st->bail_full_table++;
    st->fallback_reference++;
    return NULL;
}

#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
/* ---- VITA_STAGE_FAST: deferred dot refresh + read-only geometry peek ----
 * The geometry tier stores direction-independent data (channels, world
 * normals, inverse lengths) and a cached dot tagged with the direction/inv
 * it was built for.  The legacy fast_hall_geom_lookup() refreshes a stale dot
 * for the whole submesh on the main thread.  Under VITA_STAGE_FAST the main
 * thread only looks the entry up: worker jobs finish the colour with the
 * stale dot recomputed on the worker (surface_geom_final_build_fresh), and
 * main-thread near-clip preparation recomputes only the crossing vertices
 * it needs.  Every expression keeps the exact operation order of
 * surface_geom_refresh_dot() and the existing finalizers. */

static inline void fast_hall_geom_key_make(surface_geom_key *key,
                                           const surface_prep_in *in,
                                           const void *mesh, int submesh,
                                           uint32_t generation, int lit)
{
    key->mesh = mesh;
    key->vertices = in->vertices;
    key->generation = generation;
    key->submesh = submesh;
    key->count = in->count;
    key->lit = lit;
    if (lit) {
        for (int r = 0; r < 3; r++)
            for (int col = 0; col < 3; col++)
                key->normal[3 * r + col] = in->world[4 * r + col];
    } else {
        memset(key->normal, 0, sizeof key->normal);
    }
    const uint8_t *base = (const uint8_t *)key;
    const uint8_t *end = (const uint8_t *)(key->normal + 9);
    size_t used = (size_t)(end - base);
    if (used < sizeof *key)
        memset((uint8_t *)key + used, 0, sizeof *key - used);
}

static inline int surface_geom_dot_is_fresh(const surface_geom_entry *e,
                                            const surface_prep_in *in, int lit)
{
    int valid = e->dot_valid && e->last_lit == lit;
    if (valid && lit) {
        valid = memcmp(e->last_dir, in->light->direction,
                       sizeof e->last_dir) == 0 &&
                memcmp(&e->last_inv, &in->inv, sizeof e->last_inv) == 0;
    }
    return valid;
}

/* Exactly surface_geom_refresh_dot()'s per-vertex expression. */
static inline float surface_geom_dot_fresh_value(const surface_geom_vertex *g,
                                                 const float *d, float inv)
{
    const float n0 = g->n[0];
    const float n1 = g->n[1];
    const float n2 = g->n[2];
    return surface_max0(-(n0 * d[0] + n1 * d[1] + n2 * d[2]) * inv * g->invlen);
}

/* Read-only lookup: never builds and never refreshes the cached dot.
 * Returns NULL on disabled/bad/cache-full.  On a hit *dot_fresh tells the
 * caller whether g->dot matches the current direction/inv/lit. */
static inline const surface_geom_vertex *fast_hall_geom_peek(
    fast_hall_geom *g, const surface_prep_in *in, const void *mesh,
    int submesh, uint32_t generation, int *dot_fresh)
{
    if (dot_fresh) *dot_fresh = 0;
    if (!g || g->disabled || !g->arena || !in || in->count <= 0 ||
        !in->vertices)
        return NULL;
    const int lit = in->light != NULL;
    if (lit && !in->world) return NULL;
    surface_geom_key key;
    fast_hall_geom_key_make(&key, in, mesh, submesh, generation, lit);
    const uint32_t mask = FAST_HALL_GEOM_BUCKETS - 1;
    uint32_t b = fast_hall_geom_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_GEOM_BUCKETS; ++probes) {
        int32_t slot = g->table[b];
        if (!slot) return NULL;
        const surface_geom_entry *e = &g->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            if (dot_fresh)
                *dot_fresh = surface_geom_dot_is_fresh(e, in, lit);
            return g->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    return NULL;
}

/* Lookup/build without the whole-submesh main-thread dot refresh.  On a hit
 * *dot_fresh indicates whether the cached dot can be used directly; when 0
 * the caller/worker must finish with surface_geom_final_build_fresh(). */
static inline const surface_geom_vertex *fast_hall_geom_lookup_ex(
    fast_hall_geom *g, const surface_prep_in *in, const void *mesh,
    int submesh, uint32_t generation, int *dot_fresh)
{
    if (dot_fresh) *dot_fresh = 0;
    fast_hall_geom_stats *st = &g->stats;
    st->lookups++;
    if (g->disabled || !g->arena) {
        st->bail_disabled++;
        st->fallback_reference++;
        return NULL;
    }
    if (in->count <= 0 || !in->vertices) {
        st->bail_bad_arg++;
        st->fallback_reference++;
        return NULL;
    }
    const int lit = in->light != NULL;
    if (lit && !in->world) {
        st->bail_bad_arg++;
        st->fallback_reference++;
        return NULL;
    }
    surface_geom_key key;
    fast_hall_geom_key_make(&key, in, mesh, submesh, generation, lit);
    const uint32_t mask = FAST_HALL_GEOM_BUCKETS - 1;
    uint32_t b = fast_hall_geom_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_GEOM_BUCKETS; ++probes) {
        int32_t slot = g->table[b];
        if (!slot) {
            if (g->entries >= FAST_HALL_GEOM_ENTRIES) {
                g->full = 1;
                st->fulls++;
                st->bail_full_entries++;
                st->fallback_reference++;
                return NULL;
            }
            if ((uint32_t)in->count > g->capacity - g->used) {
                g->full = 1;
                st->fulls++;
                st->bail_full_arena++;
                st->fallback_reference++;
                return NULL;
            }
            const int e = g->entries++;
            surface_geom_entry *en = &g->entry[e];
            en->key = key;
            en->first = g->used;
            g->used += (uint32_t)in->count;
            surface_geom_build_vertices(in, g->arena + en->first);
            en->last_lit = lit;
            en->dot_valid = 1;
            if (lit) {
                memcpy(en->last_dir, in->light->direction,
                       sizeof en->last_dir);
                en->last_inv = in->inv;
            } else {
                memset(en->last_dir, 0, sizeof en->last_dir);
                en->last_inv = 0.f;
            }
            g->table[b] = e + 1;
            st->builds++;
            st->build_vertices += (uint64_t)in->count;
            if (dot_fresh) *dot_fresh = 1;
            return g->arena + en->first;
        }
        surface_geom_entry *e = &g->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            st->key_hits++;
            const int fresh = surface_geom_dot_is_fresh(e, in, lit);
            if (fresh) {
                st->dot_hits++;
                st->dot_hit_vertices += (uint64_t)in->count;
            }
            if (dot_fresh) *dot_fresh = fresh;
            return g->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    g->full = 1;
    st->fulls++;
    st->bail_full_table++;
    st->fallback_reference++;
    return NULL;
}

/* Final colour builder that computes fresh dots for stale geometry entries
 * in bounded chunks using the existing exact finalizer (scalar or NEON).
 * When dot_fresh is nonzero (or unlit / table-factor) it is identical to
 * surface_geom_final_build().  Chunking never changes a per-vertex result:
 * every finalizer iteration is independent per vertex. */
static inline void surface_geom_final_build_fresh(const surface_prep_in *in,
                                                 const surface_geom_vertex *src,
                                                 surface_reuse_vertex *dst,
                                                 int dot_fresh)
{
    if (!in || !src || !dst || in->count <= 0) return;
    if (dot_fresh || !in->light || in->table_factor) {
        surface_geom_final_build(in, src, dst);
        return;
    }
    const float *d = in->light->direction;
    const float inv = in->inv;
    surface_geom_vertex tmp[32];
    int base = 0;
    while (base < in->count) {
        int n = in->count - base;
        if (n > (int)(sizeof tmp / sizeof tmp[0]))
            n = (int)(sizeof tmp / sizeof tmp[0]);
        for (int j = 0; j < n; j++)
            tmp[j] = src[base + j];
        for (int j = 0; j < n; j++)
            tmp[j].dot = surface_geom_dot_fresh_value(&src[base + j], d, inv);
        surface_prep_in sub = *in;
        sub.vertices = in->vertices + base;
        sub.uv = (const uint8_t *)in->uv +
                 (size_t)base * (size_t)in->uv_stride;
        sub.count = n;
        surface_geom_final_build(&sub, tmp, dst + base);
        base += n;
    }
}
#endif /* VITA_STAGE_FAST */
