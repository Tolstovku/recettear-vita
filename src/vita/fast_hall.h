#pragma once
/* VITA_FAST_HALL: hash-indexed reusable lit-colour cache for every opaque
 * dungeon floor material.
 *
 * This is the Hall (dungeon) analogue of the house reuse cache in
 * surface_prep.h.  It caches exactly the same camera-independent values
 * (surface_reuse_vertex: scale.rgb/bias.rgb/scale.a, built by
 * surface_reuse_build) under the same bit-exact key, so the clip position,
 * near-plane count and fog are still recomputed per draw by
 * surface_prep_reused().  Nothing transformed, clipped or camera-dependent
 * is stored.
 *
 * Differences from the single-slot linear cache:
 *   - the room code may use every eligible opaque dungeon material (pass 0
 *     and the ext_tga pass 1, which share stage_alpha), not just one slot;
 *   - entries are looked up through an open-addressed hash table instead of
 *     a linear memcmp scan;
 *   - the whole cache is dropped at frame start when the stage light changes
 *     (dungeon maplight mode 1 animates every frame).  Old-light entries can
 *     never be reused anyway, and dropping them prevents a full table from
 *     turning every later draw into a fallback;
 *   - when the entry table or arena is full, existing entries keep serving
 *     hits and only the new key takes the reference surface_prep() path.
 *     There is no flush/re-fill thrash.
 *
 * Entry validity also follows g_mesh_generation (mesh lifetime/address
 * reuse) just like surface_reuse.  CPU-only arena; never handed to GXM. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "surface_prep.h"

/* VITA_OBJECT_GPU prerequisite guard. */
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU && \
    (!defined(VITA_FAST_OPAQUE) || !defined(VITA_FAST_HALL) || \
     !defined(VITA_LIGHT_GEOM) || !defined(VITA_SURFACE_REUSE) || \
     !defined(VITA_LIGHT_SPLIT))
#error "VITA_OBJECT_GPU requires VITA_FAST_OPAQUE, VITA_FAST_HALL, VITA_LIGHT_GEOM, VITA_SURFACE_REUSE and VITA_LIGHT_SPLIT"
#endif

/* VITA_FAST_HALL_OVERLAY extends this cache to overlay passes 2/3.  The
 * CMake option enforces VITA_FAST_HALL (and VITA_SURFACE_REUSE); keep the
 * same guard here so a direct compile cannot request the extension without
 * the cache and its opaque prerequisites. */
#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY && \
    (!defined(VITA_FAST_HALL) || !defined(VITA_SURFACE_REUSE))
#error "VITA_FAST_HALL_OVERLAY requires VITA_FAST_HALL and VITA_SURFACE_REUSE"
#endif

/* VITA_LIGHT_GEOM replaces the split tier below with a direction-independent
 * geometry/normal cache tier.  CMake enforces VITA_FAST_HALL and
 * VITA_LIGHT_SPLIT; repeat the guard here for direct compiles. */
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM && \
    (!defined(VITA_FAST_HALL) || !defined(VITA_LIGHT_SPLIT))
#error "VITA_LIGHT_GEOM requires VITA_FAST_HALL and VITA_LIGHT_SPLIT"
#endif

#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
/* Static objects add up to DOBJ_COUNT (512) rotated/translated draws
 * sharing one mesh.  4096 entries covers up to 8 submeshes per object plus
 * the stage floor; 95 Ki vertices per arena = 512 objects * 190 vertices,
 * and keeps the extra heap under 3 MB. */
#ifndef FAST_HALL_ENTRIES
#define FAST_HALL_ENTRIES 4096
#endif
#ifndef FAST_HALL_BUCKETS
#define FAST_HALL_BUCKETS 8192
#endif
#ifndef FAST_HALL_VERTICES
#define FAST_HALL_VERTICES (95u * 1024u)
#endif
#endif

#ifndef FAST_HALL_ENTRIES
#define FAST_HALL_ENTRIES 1024
#endif
#ifndef FAST_HALL_BUCKETS
#define FAST_HALL_BUCKETS 2048
#endif
#ifndef FAST_HALL_VERTICES
#define FAST_HALL_VERTICES (64u * 1024u)   /* 2 MiB of cached colour */
#endif

#if (FAST_HALL_BUCKETS & (FAST_HALL_BUCKETS - 1)) != 0
#error "FAST_HALL_BUCKETS must be a power of two"
#endif
_Static_assert(FAST_HALL_BUCKETS > FAST_HALL_ENTRIES,
               "hash table needs an empty slot at every entry count");

#ifdef VITA_LIGHT_SPLIT
/* Light split: the per-vertex clamped dot product and the converted vertex
 * colour channels depend on geometry and light direction, but not on the
 * pulsing diffuse/ambient colours.  Keyed by mesh, submesh, generation,
 * count, direction, inv and normal matrix (plus lit/vertices, which delimit
 * the computation) so mode 1 pulses can reuse it every frame. */
#ifndef FAST_HALL_SPLIT_ENTRIES
#define FAST_HALL_SPLIT_ENTRIES FAST_HALL_ENTRIES
#endif
#ifndef FAST_HALL_SPLIT_BUCKETS
#define FAST_HALL_SPLIT_BUCKETS FAST_HALL_BUCKETS
#endif
#if (FAST_HALL_SPLIT_BUCKETS & (FAST_HALL_SPLIT_BUCKETS - 1)) != 0
#error "FAST_HALL_SPLIT_BUCKETS must be a power of two"
#endif
_Static_assert(FAST_HALL_SPLIT_BUCKETS > FAST_HALL_SPLIT_ENTRIES,
               "split hash table needs an empty slot at every entry count");

typedef struct { float c[3]; float dot; } surface_split_vertex; /* 16 bytes */

typedef struct {
    const void *mesh, *vertices;
    uint32_t generation;
    int submesh, count, lit;
    float direction[3];
    float normal[9];
    float inv;
} surface_split_key;

typedef struct {
    surface_split_key key;
    uint32_t first;
} surface_split_entry;

typedef struct {
    surface_split_vertex *arena;      /* CPU-only; never handed to GXM */
    uint32_t capacity, used;          /* in vertices; capacity = init capacity */
    int entries, disabled, full;
    surface_split_entry entry[FAST_HALL_SPLIT_ENTRIES];
    int32_t table[FAST_HALL_SPLIT_BUCKETS];
    uint32_t hits, builds, fulls;
} fast_hall_split;
#endif

#if defined(VITA_LIGHT_SPLIT) && defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
#include "light_geom.h"
#endif

typedef struct {
    int lit;
    scene1_maplight_values_t light;
} fast_hall_light;

typedef struct {
    surface_reuse_vertex *arena;      /* CPU-only; never handed to GXM */
    uint32_t capacity, used;          /* in vertices */
    int entries, disabled;
    uint32_t generation;
    fast_hall_light light;
#ifdef VITA_LIGHT_SPLIT
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    fast_hall_geom geom;
#else
    fast_hall_split split;
#endif
#endif
    surface_reuse_entry entry[FAST_HALL_ENTRIES];
    int32_t table[FAST_HALL_BUCKETS]; /* entry index + 1, 0 = empty */
} fast_hall_cache;

#ifdef VITA_LIGHT_SPLIT
static inline void fast_hall_clear_colour(fast_hall_cache *c)
{
    c->used = 0;
    c->entries = 0;
    memset(c->table, 0, sizeof c->table);
}

#if !(defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM)
static inline int fast_hall_split_init(fast_hall_split *s, uint32_t capacity)
{
    memset(s, 0, sizeof *s);
    s->arena = capacity ? malloc((size_t)capacity * sizeof *s->arena) : NULL;
    if (!s->arena) { s->disabled = 1; return -1; }
    s->capacity = capacity;
    return 0;
}

static inline void fast_hall_split_destroy(fast_hall_split *s)
{
    free(s->arena);
    memset(s, 0, sizeof *s);
    s->disabled = 1;
}

static inline void fast_hall_split_clear(fast_hall_split *s)
{
    s->used = 0;
    s->entries = 0;
    s->full = 0;
    s->hits = s->builds = s->fulls = 0;
    memset(s->table, 0, sizeof s->table);
}

static inline void surface_split_build(const surface_prep_in *in,
                                       surface_split_vertex *dst)
{
    const int lit = in->light != NULL;
    const float *d = lit ? in->light->direction : NULL;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_split_vertex r;
        for (int k = 0; k < 3; k++)
            r.c[k] = ((v->diffuse >> (16 - 8 * k)) & 255) / 255.f;
        if (lit) {
            float n[3];
            for (int k = 0; k < 3; k++)
                n[k] = v->nx * in->world[k] + v->ny * in->world[4 + k] +
                       v->nz * in->world[8 + k];
            r.dot = surface_max0(
                -(n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) * in->inv *
                inverse_length(n[0], n[1], n[2]));
        } else {
            r.dot = 0.f;
        }
        dst[i] = r;
    }
}

/* Apply the current ambient/diffuse/emission, clamp and mode to the split
 * data.  Same operation order as stage_vertex_color()/surface_channel(). */
static inline void surface_split_final_build(const surface_prep_in *in,
                                             const surface_split_vertex *src,
                                             surface_reuse_vertex *dst)
{
#ifdef VITA_PREP_NEON
    if (in->count > 0) surface_neon_split_final(in, &src[0].c[0], dst);
#else
    int table_factor = in->table_factor;
    float table_diffuse = table_factor ? table_factor / 255.f : 0.f;
    int norm_mode = 0;
    if (!table_factor) {
        int m = in->mover_flash ? 3 : in->mode;
        norm_mode = ((m % 7) + 7) % 7;
    }
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_reuse_vertex r = {.scale = {0, 0, 0, in->alpha}};
        r.scale[3] = stage_alpha(in->alpha_pass, v->diffuse, in->alpha);
        for (int k = 0; k < 3; k++) {
            float c = src[i].c[k];
            if (in->light)
                c = c * (in->light->ambient[k] +
                         in->light->diffuse[k] * src[i].dot) + in->emission[k];
            float rgb = surface_clamp01(c);
            if (table_factor)
                surface_channel(4, table_diffuse, &r.scale[k], &r.bias[k]);
            else
                surface_channel(norm_mode, rgb, &r.scale[k], &r.bias[k]);
        }
        dst[i] = r;
    }
#endif
}

static inline uint32_t fast_hall_split_hash(const surface_split_key *key)
{
    const uint8_t *p = (const uint8_t *)key;
    uint64_t h = UINT64_C(1469598103934665603);
    size_t n = sizeof *key, i = 0;
    for (; i + sizeof(uint64_t) <= n; i += sizeof(uint64_t)) {
        uint64_t w;
        memcpy(&w, p + i, sizeof w);
        h = (h ^ w) * UINT64_C(1099511628211);
    }
    for (; i < n; i++) h = (h ^ p[i]) * UINT64_C(1099511628211);
    h ^= h >> 32;
    return (uint32_t)h;
}

/* Returns NULL when the split cache is disabled or full.  Existing split
 * entries keep serving hits; a new key simply bypasses the split cache and
 * the caller builds the derived colour with surface_reuse_build(). */
static inline const surface_split_vertex *fast_hall_split_lookup(
    fast_hall_cache *c, const surface_prep_in *in, const void *mesh, int submesh)
{
    fast_hall_split *s = &c->split;
    if (s->disabled || !s->arena) return NULL;
    surface_split_key key;
    memset(&key, 0, sizeof key);
    key.mesh = mesh;
    key.vertices = in->vertices;
    key.generation = c->generation;
    key.submesh = submesh;
    key.count = in->count;
    key.lit = in->light != NULL;
    key.inv = in->inv;
    if (in->light) {
        for (int k = 0; k < 3; k++) key.direction[k] = in->light->direction[k];
        for (int r = 0; r < 3; r++)
            for (int col = 0; col < 3; col++)
                key.normal[3 * r + col] = in->world[4 * r + col];
    }
    const uint32_t mask = FAST_HALL_SPLIT_BUCKETS - 1;
    uint32_t b = fast_hall_split_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_SPLIT_BUCKETS; ++probes) {
        int32_t slot = s->table[b];
        if (!slot) {
            if (s->entries >= FAST_HALL_SPLIT_ENTRIES ||
                (uint32_t)in->count > s->capacity - s->used) {
                s->full = 1;
                s->fulls++;
                return NULL;
            }
            int e = s->entries++;
            s->entry[e].key = key;
            s->entry[e].first = s->used;
            s->used += (uint32_t)in->count;
            surface_split_build(in, s->arena + s->entry[e].first);
            s->table[b] = e + 1;
            s->builds++;
            return s->arena + s->entry[e].first;
        }
        const surface_split_entry *e = &s->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            s->hits++;
            return s->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    s->full = 1;
    s->fulls++;
    return NULL;
}
#endif /* !VITA_LIGHT_GEOM */
#endif

static inline void fast_hall_light_set(fast_hall_light *dst, int lit,
                                       const scene1_maplight_values_t *light)
{
    memset(dst, 0, sizeof *dst);
    dst->lit = lit != 0;
    if (lit && light) dst->light = *light;
}

static inline int fast_hall_init(fast_hall_cache *c, uint32_t capacity)
{
    memset(c, 0, sizeof *c);
    c->arena = capacity ? malloc((size_t)capacity * sizeof *c->arena) : NULL;
    if (!c->arena) { c->disabled = 1; return -1; }
    c->capacity = capacity;
#ifdef VITA_LIGHT_SPLIT
    /* A failed split allocation only disables the split layer; the derived
     * colour cache then builds through surface_reuse_build() as before. */
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    fast_hall_geom_init(&c->geom, capacity);
#else
    fast_hall_split_init(&c->split, capacity);
#endif
#endif
    return 0;
}

static inline void fast_hall_destroy(fast_hall_cache *c)
{
#ifdef VITA_LIGHT_SPLIT
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    fast_hall_geom_destroy(&c->geom);
#else
    fast_hall_split_destroy(&c->split);
#endif
#endif
    free(c->arena);
    memset(c, 0, sizeof *c);
    c->disabled = 1;
}

static inline void fast_hall_clear(fast_hall_cache *c)
{
#ifdef VITA_LIGHT_SPLIT
    fast_hall_clear_colour(c);
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    fast_hall_geom_clear(&c->geom);
#else
    fast_hall_split_clear(&c->split);
#endif
#else
    c->used = 0;
    c->entries = 0;
    memset(c->table, 0, sizeof c->table);
#endif
}

/* Called once per room frame after stage_lighting().  A light change or a
 * mesh-generation change invalidates every entry because the key embeds the
 * light values and the generation.  Returns 1 when entries were dropped. */
static inline int fast_hall_frame(fast_hall_cache *c, uint32_t generation,
                                  const fast_hall_light *light)
{
#ifdef VITA_LIGHT_SPLIT
    if (c->disabled) return 0;
    int generation_changed = c->generation != generation;
    int light_changed = memcmp(&c->light, light, sizeof *light) != 0;
    int flush = c->entries && (generation_changed || light_changed);
    if (flush) fast_hall_clear_colour(c);
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    int geom_flush = 0;
#if defined(VITA_OBJECT_GPU) && VITA_OBJECT_GPU
    if (generation_changed) {
        int had = c->geom.entries || c->geom.used || c->geom.full;
        if (had) {
            fast_hall_geom_clear(&c->geom);
            c->geom.stats.generation_flushes++;
            geom_flush = 1;
        }
    }
#else
    if (generation_changed) {
        int had = c->geom.entries || c->geom.used || c->geom.full;
        if (had) {
            fast_hall_geom_clear(&c->geom);
            c->geom.stats.generation_flushes++;
            geom_flush = 1;
        }
    } else if (c->geom.full) {
        /* A saturated geometry tier used to fall back for every new key
         * until the next generation change.  Reclaim it at the frame
         * boundary: the current frame's visible keys are re-admitted and the
         * colour cache is unaffected, so output stays exact while the tier
         * cannot stay permanently wedged. */
        fast_hall_geom_clear(&c->geom);
        c->geom.stats.full_resets++;
        geom_flush = 1;
    }
#endif
    int direction_changed = c->light.lit != light->lit ||
        memcmp(c->light.light.direction, light->light.direction,
               sizeof light->light.direction) != 0;
    if (!generation_changed && direction_changed && c->geom.entries)
        c->geom.stats.direction_kept++;
    c->generation = generation;
    c->light = *light;
    return flush || geom_flush;
#else
    int split_flush = 0;
    /* Every entry of a frame shares one direction. A new direction (modes 0
     * and 1 follow the camera yaw) makes the old entries unreachable, so drop
     * them: otherwise a few turning frames would fill the arena until the
     * next mesh change. */
    int direction_changed = c->light.lit != light->lit ||
        memcmp(c->light.light.direction, light->light.direction,
               sizeof light->light.direction) != 0;
    if ((generation_changed || direction_changed) && c->split.entries) {
        fast_hall_split_clear(&c->split);
        split_flush = 1;
    }
    c->generation = generation;
    c->light = *light;
    return flush || split_flush;
#endif
#else
    if (c->disabled) return 0;
    int flush = c->entries && (c->generation != generation ||
                               memcmp(&c->light, light, sizeof *light) != 0);
    if (flush) fast_hall_clear(c);
    c->generation = generation;
    c->light = *light;
    return flush;
#endif
}

static inline uint32_t fast_hall_hash(const surface_reuse_key *key)
{
    const uint8_t *p = (const uint8_t *)key;
    uint64_t h = UINT64_C(1469598103934665603);
    size_t n = sizeof *key, i = 0;
    for (; i + sizeof(uint64_t) <= n; i += sizeof(uint64_t)) {
        uint64_t w;
        memcpy(&w, p + i, sizeof w);
        h = (h ^ w) * UINT64_C(1099511628211);
    }
    for (; i < n; i++) h = (h ^ p[i]) * UINT64_C(1099511628211);
    h ^= h >> 32;
    return (uint32_t)h;
}

#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
/* Same bytes as surface_reuse_key_make() for every field and zero padding,
 * but avoids the full-struct memset when a lit key overwrites the 52-byte
 * light payload immediately. */
static inline void surface_reuse_key_make_lean(surface_reuse_key *key,
                                               const surface_prep_in *in,
                                               const void *mesh, int submesh,
                                               uint32_t generation)
{
    key->mesh = mesh;
    key->vertices = in->vertices;
    key->generation = generation;
    key->submesh = submesh;
    key->count = in->count;
    key->lit = in->light != NULL;
    if (in->light) {
        memcpy(&key->light, in->light, sizeof key->light);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                key->normal[3 * r + c] = in->world[4 * r + c];
    } else {
        memset(&key->light, 0, sizeof key->light);
        memset(key->normal, 0, sizeof key->normal);
    }
    key->inv = in->inv;
    key->alpha = in->alpha;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    /* Passes 0 and 1 use the same vertex-alpha byte and the same final
     * colour rule; keep one bit-identical entry/stream for both passes. */
    key->alpha_pass = (in->alpha_pass == 0 || in->alpha_pass == 1)
        ? 0 : in->alpha_pass;
#else
    key->alpha_pass = in->alpha_pass;
#endif
    key->mode = in->mode;
    key->table_factor = in->table_factor;
    key->mover_flash = in->mover_flash;
    memcpy(key->emission, in->emission, sizeof key->emission);
    /* Zero any trailing ABI padding so memcmp never reads stack garbage. */
    const uint8_t *end = (const uint8_t *)(key->emission + 3);
    const uint8_t *base = (const uint8_t *)key;
    size_t used = (size_t)(end - base);
    if (used < sizeof *key)
        memset((uint8_t *)key + used, 0, sizeof *key - used);
}

/* Four-lane word hash for the larger colour key (same deterministic bucket
 * mapping, full key still compared on probe). */
static inline uint32_t fast_hall_hash_geom(const surface_reuse_key *key)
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
#endif

/* Find or build the cached colour for this draw.  The key is bit-exact with
 * surface_prep.h's surface_reuse_key, including the mesh address, submesh
 * index, generation, light, world normal matrix, emission, alpha and mode.
 * Returns NULL (status OFF or FULL) when the caller must use surface_prep. */
static inline const surface_reuse_vertex *fast_hall_lookup(
    fast_hall_cache *c, const surface_prep_in *in, const void *mesh, int submesh,
    int *status)
{
#ifdef VITA_LIGHT_SPLIT
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    fast_hall_geom_stats *st = &c->geom.stats;
    st->colour_lookups++;
    if (c->disabled || !c->arena || in->count <= 0) {
        *status = SURFACE_REUSE_OFF;
        st->colour_off++;
        return NULL;
    }
    surface_reuse_key key;
    surface_reuse_key_make_lean(&key, in, mesh, submesh, c->generation);
    const uint32_t mask = FAST_HALL_BUCKETS - 1;
    uint32_t b = fast_hall_hash_geom(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_BUCKETS; ++probes) {
        int32_t slot = c->table[b];
        if (!slot) {
            if (c->entries >= FAST_HALL_ENTRIES ||
                (uint32_t)in->count > c->capacity - c->used) {
                *status = SURFACE_REUSE_FULL;
                st->colour_full++;
                return NULL;
            }
            int e = c->entries++;
            c->entry[e].key = key;
            c->entry[e].first = c->used;
            c->used += (uint32_t)in->count;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
            {
                int dot_fresh = 0;
                const surface_geom_vertex *geom = fast_hall_geom_lookup_ex(
                    &c->geom, in, mesh, submesh, c->generation, &dot_fresh);
                if (geom) {
                    surface_geom_final_build_fresh(
                        in, geom, c->arena + c->entry[e].first, dot_fresh);
                    c->geom.stats.final_builds++;
                    c->geom.stats.final_vertices += (uint64_t)in->count;
                } else {
                    surface_reuse_build(in, c->arena + c->entry[e].first);
                }
            }
#else
            const surface_geom_vertex *geom =
                fast_hall_geom_lookup(&c->geom, in, mesh, submesh, c->generation);
            if (geom) {
                surface_geom_final_build(in, geom, c->arena + c->entry[e].first);
                c->geom.stats.final_builds++;
                c->geom.stats.final_vertices += (uint64_t)in->count;
            } else {
                surface_reuse_build(in, c->arena + c->entry[e].first);
            }
#endif
            c->table[b] = e + 1;
            *status = SURFACE_REUSE_BUILT;
            st->colour_builds++;
            return c->arena + c->entry[e].first;
        }
        const surface_reuse_entry *e = &c->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            *status = SURFACE_REUSE_HIT;
            st->colour_hits++;
            return c->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    *status = SURFACE_REUSE_FULL;
    st->colour_full++;
    return NULL;
#else
    if (c->disabled || !c->arena || in->count <= 0) {
        *status = SURFACE_REUSE_OFF;
        return NULL;
    }
    surface_reuse_key key;
    surface_reuse_key_make(&key, in, mesh, submesh, c->generation);
    const uint32_t mask = FAST_HALL_BUCKETS - 1;
    uint32_t b = fast_hall_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_BUCKETS; ++probes) {
        int32_t slot = c->table[b];
        if (!slot) {
            if (c->entries >= FAST_HALL_ENTRIES ||
                (uint32_t)in->count > c->capacity - c->used) {
                *status = SURFACE_REUSE_FULL;
                return NULL;
            }
            int e = c->entries++;
            c->entry[e].key = key;
            c->entry[e].first = c->used;
            c->used += (uint32_t)in->count;
            const surface_split_vertex *split =
                fast_hall_split_lookup(c, in, mesh, submesh);
            if (split)
                surface_split_final_build(in, split, c->arena + c->entry[e].first);
            else
                surface_reuse_build(in, c->arena + c->entry[e].first);
            c->table[b] = e + 1;
            *status = SURFACE_REUSE_BUILT;
            return c->arena + c->entry[e].first;
        }
        const surface_reuse_entry *e = &c->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            *status = SURFACE_REUSE_HIT;
            return c->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    *status = SURFACE_REUSE_FULL;
    return NULL;
#endif
#else
    if (c->disabled || !c->arena || in->count <= 0) {
        *status = SURFACE_REUSE_OFF;
        return NULL;
    }
    surface_reuse_key key;
    surface_reuse_key_make(&key, in, mesh, submesh, c->generation);
    const uint32_t mask = FAST_HALL_BUCKETS - 1;
    uint32_t b = fast_hall_hash(&key) & mask;
    for (uint32_t probes = 0; probes < FAST_HALL_BUCKETS; ++probes) {
        int32_t slot = c->table[b];
        if (!slot) {
            if (c->entries >= FAST_HALL_ENTRIES ||
                (uint32_t)in->count > c->capacity - c->used) {
                *status = SURFACE_REUSE_FULL;
                return NULL;
            }
            int e = c->entries++;
            c->entry[e].key = key;
            c->entry[e].first = c->used;
            c->used += (uint32_t)in->count;
            surface_reuse_build(in, c->arena + c->entry[e].first);
            c->table[b] = e + 1;
            *status = SURFACE_REUSE_BUILT;
            return c->arena + c->entry[e].first;
        }
        const surface_reuse_entry *e = &c->entry[slot - 1];
        if (memcmp(&e->key, &key, sizeof key) == 0) {
            *status = SURFACE_REUSE_HIT;
            return c->arena + e->first;
        }
        b = (b + 1) & mask;
    }
    *status = SURFACE_REUSE_FULL;
    return NULL;
#endif
}

/* Fill out[] through the Hall cache.  On OFF/FULL the output is the exact
 * reference surface_prep() result. */
static inline int fast_hall_prep(fast_hall_cache *c, const surface_prep_in *in,
                                 const void *mesh, int submesh,
                                 surface_vertex *out, int *status)
{
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    c->geom.stats.prep_calls++;
#endif
    const surface_reuse_vertex *src = fast_hall_lookup(c, in, mesh, submesh, status);
#if defined(VITA_LIGHT_GEOM) && VITA_LIGHT_GEOM
    if (!src) {
        c->geom.stats.prep_fallbacks++;
        return surface_prep(in, out);
    }
#endif
    return src ? surface_prep_reused(in, src, out) : surface_prep(in, out);
}

#if defined(VITA_FAST_HALL_OVERLAY) && VITA_FAST_HALL_OVERLAY
/* Which stage material passes may look up the Hall CPU colour cache when
 * overlay reuse is enabled: pass 2/3
 * (water/hikari) also joins passes 0/1 (which still require SURFACE_OVER).
 * The cache key already contains every input of the cached colour/alpha
 * (mesh, submesh, world normal matrix, light, inv, alpha, alpha_pass, mode,
 * table_factor, mover_flash, emission); blend selects only the fragment
 * state and clip position/fog are always recomputed per draw.  Passes 2/3
 * deliberately accept any blend value because SURFACE_OVER, ALPHA_ADD and
 * ADD are all fragment-state selections over the same cached vertex colour;
 * stage_alpha() uses in->alpha for these passes and the key stores it.
 * Objects (negative object passes), tables and other record/sky passes are
 * never eligible. */
static inline int fast_hall_stage_eligible(int pass, int object, int table_factor,
                                           int blend_is_over)
{
    if (object || table_factor) return 0;
    if (pass == 0 || pass == 1) return blend_is_over != 0;
    if (pass == 2 || pass == 3) return 1;
    return 0;
}
#endif
