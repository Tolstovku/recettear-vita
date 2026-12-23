#pragma once
#include <stdint.h>
#include <string.h>
#include <vita2d.h>

static inline void mesh_uv_scale(const SceGxmTexture *texture, unsigned width, unsigned height,
                                 float *su, float *sv)
{
    *su = (float)width / sceGxmTextureGetWidth(texture);
    *sv = (float)height / sceGxmTextureGetHeight(texture);
}

static inline SceGxmCullMode mesh_cull(int pass, int two_sided)
{
    return pass >= 0 && !two_sided ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_NONE;
}

static inline SceGxmTextureAddrMode mesh_address(unsigned key)
{
    static const SceGxmTextureAddrMode modes[] = {
        SCE_GXM_TEXTURE_ADDR_REPEAT, SCE_GXM_TEXTURE_ADDR_MIRROR,
        SCE_GXM_TEXTURE_ADDR_CLAMP, SCE_GXM_TEXTURE_ADDR_CLAMP_FULL_BORDER
    };
    return modes[key < 3 ? key : 3];
}

/* Per-draw view. Preserve UI sampling on the original texture. */
static inline int mesh_sampler(SceGxmTexture *out, const SceGxmTexture *source,
                               int pass, int no_mips, unsigned u, unsigned v)
{
    *out = *source;
    int errors = 0;
    int mips = sceGxmTextureGetMipmapCount(source) > 1;
    if (mips && pass >= 0 && !no_mips) {
        errors += sceGxmTextureSetMipFilter(out,SCE_GXM_TEXTURE_MIP_FILTER_ENABLED)<0;
    } else if (mips) {
        /* Disabling mip interpolation alone still selects a nearest mip. */
        errors += sceGxmTextureSetMipmapCount(out,1)<0;
    }
    if (pass >= 0 || mips) {
        errors += sceGxmTextureSetMinFilter(out,SCE_GXM_TEXTURE_FILTER_LINEAR)<0;
        errors += sceGxmTextureSetMagFilter(out,SCE_GXM_TEXTURE_FILTER_LINEAR)<0;
    }
    errors += sceGxmTextureSetUAddrMode(out,mesh_address(u))<0;
    errors += sceGxmTextureSetVAddrMode(out,mesh_address(v))<0;
    return errors;
}


/* Bounded pure memoisation of mesh_sampler().  The output SceGxmTexture and
 * error count depend only on the complete source descriptor bytes and
 * (pass, no_mips, u, v); SceGxmTexture setters only rewrite the local output
 * descriptor (no GXM context state is touched here).  A key comparison covers
 * every input, so a reloaded/animated source texture, pass, mip setting or UV
 * address mode recomputes automatically; failed setter calls are never
 * memoised.  Direct-mapped fixed BSS, no allocation or I/O. */
#ifndef MESH_SAMPLER_CACHE_ENTRIES
#define MESH_SAMPLER_CACHE_ENTRIES 256
#endif
#if (MESH_SAMPLER_CACHE_ENTRIES & (MESH_SAMPLER_CACHE_ENTRIES - 1)) != 0
#error "MESH_SAMPLER_CACHE_ENTRIES must be a power of two"
#endif
typedef struct {
    SceGxmTexture source, out;
    int pass, no_mips, errors;
    unsigned u, v;
    uint8_t valid;
} mesh_sampler_entry;

typedef struct {
    mesh_sampler_entry entry[MESH_SAMPLER_CACHE_ENTRIES];
    uint64_t lookups, hits, builds;
} mesh_sampler_cache;

static inline uint32_t mesh_sampler_cache_hash(const SceGxmTexture *source,
                                               int pass, int no_mips,
                                               unsigned u, unsigned v)
{
    const uint8_t *p = (const uint8_t *)source;
    uint32_t h = UINT32_C(2166136261);
    for (size_t i = 0; i < sizeof *source; ++i) {
        h ^= p[i];
        h *= UINT32_C(16777619);
    }
    uint32_t tail = (uint32_t)pass * UINT32_C(131) ^
                    (uint32_t)no_mips * UINT32_C(17) ^
                    (u << 4) ^ (v << 12);
    h ^= tail;
    h *= UINT32_C(16777619);
    h ^= h >> 16;
    return h;
}

static inline int mesh_sampler_cached(mesh_sampler_cache *c, SceGxmTexture *out,
                                      const SceGxmTexture *source, int pass,
                                      int no_mips, unsigned u, unsigned v)
{
    if (!c || !out || !source)
        return mesh_sampler(out, source, pass, no_mips, u, v);
    c->lookups++;
    uint32_t idx = mesh_sampler_cache_hash(source, pass, no_mips, u, v) &
                   (MESH_SAMPLER_CACHE_ENTRIES - 1u);
    mesh_sampler_entry *e = &c->entry[idx];
    if (e->valid && e->pass == pass && e->no_mips == no_mips &&
        e->u == u && e->v == v &&
        memcmp(&e->source, source, sizeof *source) == 0) {
        c->hits++;
        *out = e->out;
        return e->errors;
    }
    SceGxmTexture tmp;
    int errors = mesh_sampler(&tmp, source, pass, no_mips, u, v);
    if (!errors) {
        e->source = *source;
        e->out = tmp;
        e->pass = pass;
        e->no_mips = no_mips;
        e->u = u;
        e->v = v;
        e->errors = 0;
        e->valid = 1;
        c->builds++;
    }
    *out = tmp;
    return errors;
}
