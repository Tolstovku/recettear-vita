#pragma once
/* Per-vertex preparation for draw_surface, kept free of GXM so host tests
 * can compare the reference loop with the reuse path bit for bit.
 *
 * surface_prep() is the original loop. surface_reuse_* caches the parts
 * that do not depend on the camera: the lit, mode-factored colour
 * (scale.rgb, bias.rgb) and the vertex alpha (scale.a). The clip position,
 * the near-plane count and fog are recomputed every draw, so a cached entry
 * never carries a transformed vertex. An entry is only used when every
 * input of the cached values is bit-identical (surface_reuse_key). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "surface_math.h"
#include "stage_light.h"

typedef struct { float u, v; } surface_uv;   /* vita2d_texture_vertex u,v */

typedef struct {
    const float *wvp;
    const float *world;                      /* normal matrix source */
    const mesh_vertex *vertices;             /* m->vertices + sub->vertex_offset */
    const void *uv;                          /* vita2d_texture_vertex array */
    unsigned uv_stride;
    int count;
    float alpha;
    int alpha_pass;                          /* object ? object_pass : pass */
    int fog_enabled;
    const scene1_maplight_values_t *light;   /* NULL when unlit */
    scene1_fog_values fog;
    float emission[3];
    float inv;                               /* inverse_length(light direction) */
    int mode, table_factor, mover_flash;
} surface_prep_in;

#ifdef VITA_PREP_NEON
static inline int surface_neon_prep(const surface_prep_in *in, surface_vertex *out);
#endif

static inline surface_uv surface_prep_uv(const surface_prep_in *in, int i)
{
    surface_uv t;
    memcpy(&t, (const uint8_t *)in->uv + (size_t)i * in->uv_stride, sizeof t);
    return t;
}

/* Reference: the loop draw_surface has always run. Returns the number of
 * vertices on or in front of the near plane. */
static inline int surface_prep(const surface_prep_in *in, surface_vertex *out)
{
#ifdef VITA_PREP_NEON
    return surface_neon_prep(in, out);
#else
    const float *wvp = in->wvp;
    int inside = 0;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_uv t = surface_prep_uv(in, i);
        surface_vertex s = {.uv={t.u,t.v,0,1},.scale={0,0,0,in->alpha}};
        for (int k=0;k<4;k++)
            s.p[k]=v->x*wvp[k]+v->y*wvp[4+k]+v->z*wvp[8+k]+wvp[12+k];
        inside+=surface_distance(&s)>=0;
        s.scale[3]=stage_alpha(in->alpha_pass,v->diffuse,in->alpha);
        float fog=in->fog_enabled ? surface_fog(in->fog,s.p[3]) : 0;
        s.fog[3]=1-fog;
        float rgb[3];
        stage_vertex_color(in->light,in->world,v,in->emission,in->inv,rgb);
        for (int k=0;k<3;k++) {
            float color=((in->fog.argb>>(16-8*k))&255)/255.f;
            if (in->table_factor)
                surface_channel(4,in->table_factor/255.f,s.scale+k,s.bias+k);
            else
                surface_channel(in->mover_flash ? 3 : in->mode,rgb[k],s.scale+k,s.bias+k);
            s.fog[k]=fog*color;
        }
        out[i]=s;
    }
    return inside;
#endif
}

/* ---- colour reuse ------------------------------------------------------ */

/* Everything the cached scale/bias depend on. Built with memset so padding
 * is zero and compared with memcmp: -0.0 vs 0.0 or a NaN only cost a miss. */
typedef struct {
    const void *mesh, *vertices;
    uint32_t generation;
    int submesh, count;
    int lit;
    scene1_maplight_values_t light;   /* zero when unlit */
    float normal[9];                  /* world 3x3, zero when unlit (unused) */
    float inv;
    float alpha;
    int alpha_pass, mode, table_factor, mover_flash;
    float emission[3];
} surface_reuse_key;

typedef struct { float scale[4], bias[4]; } surface_reuse_vertex;   /* 32 bytes */

#ifdef VITA_PREP_NEON
static inline int surface_neon_prep_reused(const surface_prep_in *in,
                                           const surface_reuse_vertex *src,
                                           surface_vertex *out);
static inline void surface_neon_reuse_build(const surface_prep_in *in,
                                            surface_reuse_vertex *dst);
#endif

typedef struct {
    surface_reuse_key key;
    uint32_t first;                   /* index into the arena */
} surface_reuse_entry;

#ifndef SURFACE_REUSE_ENTRIES
#define SURFACE_REUSE_ENTRIES 128
#endif
typedef struct {
    surface_reuse_vertex *arena;      /* CPU-only; never handed to GXM */
    uint32_t capacity, used;          /* in vertices */
    int entries, overflowed, disabled;
    uint32_t generation;
    surface_reuse_entry entry[SURFACE_REUSE_ENTRIES];
} surface_reuse;

static inline void surface_reuse_key_make(surface_reuse_key *key, const surface_prep_in *in,
                                          const void *mesh, int submesh, uint32_t generation)
{
    memset(key, 0, sizeof *key);
    key->mesh = mesh;
    key->vertices = in->vertices;
    key->generation = generation;
    key->submesh = submesh;
    key->count = in->count;
    key->lit = in->light != NULL;
    if (in->light) {
        key->light = *in->light;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) key->normal[3*r+c] = in->world[4*r+c];
    }
    key->inv = in->inv;
    key->alpha = in->alpha;
#if defined(VITA_STAGE_FAST) && VITA_STAGE_FAST
    /* stage_alpha() and the final colour builders treat passes 0 and 1
     * identically (vertex diffuse alpha byte), so the cached colour/alpha
     * for pass 1 is bit-identical to pass 0.  Canonicalise the key so the
     * second pass reuses the first pass's cached stream/arena entry. */
    key->alpha_pass = (in->alpha_pass == 0 || in->alpha_pass == 1)
        ? 0 : in->alpha_pass;
#else
    key->alpha_pass = in->alpha_pass;
#endif
    key->mode = in->mode;
    key->table_factor = in->table_factor;
    key->mover_flash = in->mover_flash;
    memcpy(key->emission, in->emission, sizeof key->emission);
}

/* Allocate once. A failed allocation leaves the cache disabled and every
 * draw on the reference path. */
static inline int surface_reuse_init(surface_reuse *c, uint32_t capacity)
{
    memset(c, 0, sizeof *c);
    c->arena = capacity ? malloc((size_t)capacity * sizeof *c->arena) : NULL;
    if (!c->arena) { c->disabled = 1; return -1; }
    c->capacity = capacity;
    return 0;
}

static inline void surface_reuse_destroy(surface_reuse *c)
{
    free(c->arena);
    memset(c, 0, sizeof *c);
    c->disabled = 1;
}

static inline void surface_reuse_clear(surface_reuse *c)
{
    c->used = 0;
    c->entries = 0;
    c->overflowed = 0;
}

/* Called once per room frame. Drops everything when any mesh was freed
 * since the last frame (addresses may be reused) or the cache overflowed.
 * Returns 1 when it flushed. */
static inline int surface_reuse_frame(surface_reuse *c, uint32_t generation)
{
    if (c->disabled) return 0;
    int flush = (c->generation != generation && c->entries) || c->overflowed;
    c->generation = generation;
    if (flush) surface_reuse_clear(c);
    else c->overflowed = 0;
    return flush;
}

static inline void surface_reuse_build(const surface_prep_in *in, surface_reuse_vertex *dst)
{
#ifdef VITA_PREP_NEON
    surface_neon_reuse_build(in, dst);
#else
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_reuse_vertex r = {.scale={0,0,0,in->alpha}};
        r.scale[3]=stage_alpha(in->alpha_pass,v->diffuse,in->alpha);
        float rgb[3];
        stage_vertex_color(in->light,in->world,v,in->emission,in->inv,rgb);
        for (int k=0;k<3;k++) {
            if (in->table_factor)
                surface_channel(4,in->table_factor/255.f,r.scale+k,r.bias+k);
            else
                surface_channel(in->mover_flash ? 3 : in->mode,rgb[k],r.scale+k,r.bias+k);
        }
        dst[i]=r;
    }
#endif
}

/* The camera-dependent remainder of surface_prep with cached colour. */
static inline int surface_prep_reused(const surface_prep_in *in, const surface_reuse_vertex *src,
                                      surface_vertex *out)
{
#ifdef VITA_PREP_NEON
    return surface_neon_prep_reused(in, src, out);
#else
    const float *wvp = in->wvp;
    float color[3];
    for (int k=0;k<3;k++) color[k]=((in->fog.argb>>(16-8*k))&255)/255.f;
    int inside = 0;
    for (int i = 0; i < in->count; i++) {
        const mesh_vertex *v = in->vertices + i;
        surface_uv t = surface_prep_uv(in, i);
        surface_vertex s = {.uv={t.u,t.v,0,1}};
        for (int k=0;k<4;k++)
            s.p[k]=v->x*wvp[k]+v->y*wvp[4+k]+v->z*wvp[8+k]+wvp[12+k];
        inside+=surface_distance(&s)>=0;
        memcpy(s.scale, src[i].scale, sizeof s.scale);
        memcpy(s.bias, src[i].bias, sizeof s.bias);
        float fog=in->fog_enabled ? surface_fog(in->fog,s.p[3]) : 0;
        s.fog[3]=1-fog;
        for (int k=0;k<3;k++) s.fog[k]=fog*color[k];
        out[i]=s;
    }
    return inside;
#endif
}

enum { SURFACE_REUSE_HIT, SURFACE_REUSE_BUILT, SURFACE_REUSE_OFF, SURFACE_REUSE_FULL };

/* Find or build the cached colour for this draw. Returns NULL (status OFF or
 * FULL) when the cache cannot serve it; the caller then uses surface_prep. */
static inline const surface_reuse_vertex *surface_reuse_lookup(surface_reuse *c, const surface_prep_in *in,
                                                               const void *mesh, int submesh, int *status)
{
    if (c->disabled || in->count <= 0) {
        *status = SURFACE_REUSE_OFF;
        return NULL;
    }
    surface_reuse_key key;
    surface_reuse_key_make(&key, in, mesh, submesh, c->generation);
    for (int e = 0; e < c->entries; e++)
        if (!memcmp(&c->entry[e].key, &key, sizeof key)) {
            *status = SURFACE_REUSE_HIT;
            return c->arena + c->entry[e].first;
        }
    if (c->entries >= SURFACE_REUSE_ENTRIES || (uint32_t)in->count > c->capacity - c->used) {
        c->overflowed = 1;
        *status = SURFACE_REUSE_FULL;
        return NULL;
    }
    surface_reuse_entry *e = &c->entry[c->entries++];
    e->key = key;
    e->first = c->used;
    c->used += (uint32_t)in->count;
    surface_reuse_build(in, c->arena + e->first);
    *status = SURFACE_REUSE_BUILT;
    return c->arena + e->first;
}

/* Fill out[] for this draw through the cache. *status says which way; on
 * OFF and FULL the caller's output came from surface_prep (the reference). */
static inline int surface_prep_cached(surface_reuse *c, const surface_prep_in *in,
                                      const void *mesh, int submesh, surface_vertex *out,
                                      int *status)
{
    const surface_reuse_vertex *src = surface_reuse_lookup(c, in, mesh, submesh, status);
    return src ? surface_prep_reused(in, src, out) : surface_prep(in, out);
}

#ifdef VITA_PREP_NEON
#include "surface_neon.h"
#endif
