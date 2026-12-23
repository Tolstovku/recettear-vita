#pragma once
#include <stddef.h>
#include "../mesh.h"
#include "../mesh_load.h"
#ifndef MODEL_RENDER_ONLY
#include "surface_effect.h"
#else
#if defined(VITA_PREP_NEON) && VITA_PREP_NEON
#define NEON_KERNELS 1
#else
#define NEON_KERNELS 0
#endif
#endif

#if NEON_KERNELS && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define MODEL_MAX_INFLUENCES 8

/* Skinning layout: one compact, contiguous record per skinned vertex
 * (52 bytes, 4-byte aligned) instead of three separate n/bone/w arrays.
 * Every field is read/written with ordinary scalar loads/stores, so packed
 * allocation alignment (malloc/calloc) is sufficient. */
typedef struct {
    float w[MODEL_MAX_INFLUENCES];
    int16_t bone[MODEL_MAX_INFLUENCES];
    uint8_t n;
} model_influence;
_Static_assert(offsetof(model_influence, n) == 48, "influence count offset");
_Static_assert(sizeof(model_influence) == 52, "influence record size");

/* Reference D3DXVector-style affine transform used by model_render.c. */
static inline void model_xform_ref(float out[3], const float p[3], const float m[16])
{
    out[0] = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
    out[1] = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
    out[2] = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14];
}

/* Pre-normalise up to MODEL_MAX_INFLUENCES weights in place with the exact
 * reference operation order (sum low-to-high, wsum<=0 -> 1, w/wsum).  The
 * loader calls this once; the reference draw recomputed the same sum and
 * divide for every vertex every frame. */
static inline void model_influence_normalize(model_influence *inf)
{
    int n = inf->n;
    if (n <= 0) return;
    float wsum = 0;
    for (int j = 0; j < n; j++) wsum += inf->w[j];
    if (wsum <= 0) wsum = 1;
    for (int j = 0; j < n; j++) inf->w[j] = inf->w[j] / wsum;
}

/* Compute one skinned point.  inf == NULL means the rigid fallback matrix.
 * With NEON_KERNELS the caller has normalised inf->w once at load and NEON
 * is used on ARM; otherwise the original per-vertex sum/divide and scalar
 * xform run.  All additions are left-associated and no
 * FMA is emitted (-ffp-contract=off is part of the target build). */
static inline void model_skin_point(float r[3], const float p[3], int nsk,
                                    const model_influence *inf,
                                    const float (*pal)[16],
                                    const float *fallback)
{
#if NEON_KERNELS && defined(__ARM_NEON)
    float32x4_t rv = vdupq_n_f32(0.f);
    float32x4_t px = vdupq_n_f32(p[0]);
    float32x4_t py = vdupq_n_f32(p[1]);
    float32x4_t pz = vdupq_n_f32(p[2]);
    if (nsk > 0 && inf && inf->n > 0) {
        for (int j = 0; j < (int)inf->n; j++) {
            const int bi = inf->bone[j];
            if (bi >= nsk || bi < 0) continue;
            const float *m = pal[bi];
            float32x4_t t = vaddq_f32(
                vaddq_f32(
                    vaddq_f32(vmulq_f32(px, vld1q_f32(m + 0)),
                              vmulq_f32(py, vld1q_f32(m + 4))),
                    vmulq_f32(pz, vld1q_f32(m + 8))),
                vld1q_f32(m + 12));
            rv = vaddq_f32(rv, vmulq_f32(vdupq_n_f32(inf->w[j]), t));
        }
    } else if (fallback) {
        rv = vaddq_f32(
            vaddq_f32(
                vaddq_f32(vmulq_f32(px, vld1q_f32(fallback + 0)),
                          vmulq_f32(py, vld1q_f32(fallback + 4))),
                vmulq_f32(pz, vld1q_f32(fallback + 8))),
            vld1q_f32(fallback + 12));
    }
    r[0] = vgetq_lane_f32(rv, 0);
    r[1] = vgetq_lane_f32(rv, 1);
    r[2] = vgetq_lane_f32(rv, 2);
#else
    float rr[3] = {0.f, 0.f, 0.f};
    if (nsk > 0 && inf && inf->n > 0) {
#if !NEON_KERNELS
        float wsum = 0;
        for (int j = 0; j < (int)inf->n; j++) wsum += inf->w[j];
        if (wsum <= 0) wsum = 1;
#endif
        for (int j = 0; j < (int)inf->n; j++) {
            const int bi = inf->bone[j];
            if (bi >= nsk || bi < 0) continue;
            float t[3];
            model_xform_ref(t, p, pal[bi]);
#if NEON_KERNELS
            const float w = inf->w[j];
#else
            const float w = inf->w[j] / wsum;
#endif
            rr[0] += w * t[0];
            rr[1] += w * t[1];
            rr[2] += w * t[2];
        }
    } else if (fallback) {
        model_xform_ref(rr, p, fallback);
    }
    r[0] = rr[0];
    r[1] = rr[1];
    r[2] = rr[2];
#endif
}

/* True when model_draw()'s processed submesh ranges safely cover every
 * vertex [0, mesh->vertex_count).  In that case the whole-mesh rest-pose
 * memcpy before skinning is redundant: every vertex is overwritten by the
 * skinning loop.  A gap, overlap-with-gap, invalid/empty submesh or any
 * out-of-range range returns 0 so the caller keeps the stock memcpy. */
static inline int model_pose_covers_all(const mesh_t *m, int xf_mesh_count)
{
    if (!m || !m->vertices || m->vertex_count <= 0 ||
        m->submesh_count <= 0 || !m->submeshes)
        return 0;
    for (int i = 0; i < m->submesh_count; i++) {
        const mesh_submesh *sm = &m->submeshes[i];
        if (sm->vertex_count < 3) continue;
        if (sm->xmesh < 0 || sm->xmesh >= xf_mesh_count) continue;
        const int64_t off = sm->vertex_offset;
        const int64_t end = off + sm->vertex_count;
        if (off < 0 || end > m->vertex_count) return 0;
    }
    for (int v = 0; v < m->vertex_count; v++) {
        int covered = 0;
        for (int i = 0; i < m->submesh_count; i++) {
            const mesh_submesh *sm = &m->submeshes[i];
            if (sm->vertex_count < 3) continue;
            if (sm->xmesh < 0 || sm->xmesh >= xf_mesh_count) continue;
            if ((int64_t)sm->vertex_offset <= v &&
                (int64_t)v < (int64_t)sm->vertex_offset + sm->vertex_count) {
                covered = 1;
                break;
            }
        }
        if (!covered) return 0;
    }
    return 1;
}

#ifndef MODEL_RENDER_ONLY
/* Posed coordinates are already in world space. Stage alpha selects
 * texture alpha or texture alpha times TFACTOR, independent of diffuse. */
static inline surface_vertex model_vertex(const mesh_vertex *v,const float *vp,
                                          float su,float sv,int op,unsigned alpha)
{
    surface_vertex s={.uv={v->u*su,v->v*sv,0,1}};
    for (int k=0;k<4;k++)
        s.p[k]=v->x*vp[k]+v->y*vp[4+k]+v->z*vp[8+k]+vp[12+k];
    effect_color(&s,v->diffuse,op);
    s.scale[3]=alpha/255.f;
    return s;
}

/* model_draw only binds textures. The preceding static-object walker
 * applies state for each used slot, whereas scene1_emit_record walks
 * the entire cache, including entries with no matching subset. Both
 * restore U and V to WRAP. The preamble resets to CCW and linear mips. */
typedef struct {
    int two_sided, no_mips;
} model_material_state;

static inline model_material_state model_inherited_state(
        const mesh_tex_cache_t *cache, int slot)
{
    if ((unsigned)slot >= (unsigned)cache->count || slot >= MESH_TEX_CACHE_CAP)
        return (model_material_state){0};
    const mesh_tex_flags *f = &cache->entries[slot].flags;
    return (model_material_state){f->has_w_, f->has_n_};
}

static inline model_material_state model_record_state(
        const mesh_tex_cache_t *cache, const mesh_t *mesh)
{
    int last = mesh && mesh->submesh_count > 0 ? cache->count - 1 : -1;
    return model_inherited_state(cache, last);
}

/* One static-object submit step for pass 1.  The stock walker applies
 * the slot's inherited material state before drawing; a queued cull skip
 * must keep that update at the same position in stage_walk order so later
 * opaque enemy models see the exact same cull mode / mip selection.  Invalid
 * or missing cache slots inherit the zero state, as before. */
static inline model_material_state object_inherit_state(
        model_material_state current, const mesh_tex_cache_t *cache, int slot,
        int object_pass, int culled, int *state_updates, int *state_changes)
{
    if (object_pass != 1) return current;
    model_material_state next = model_inherited_state(cache, slot);
    if (culled) {
        if (state_updates) ++*state_updates;
        if (state_changes &&
            (next.two_sided != current.two_sided ||
             next.no_mips != current.no_mips))
            ++*state_changes;
    }
    return next;
}
#endif /* !MODEL_RENDER_ONLY */
