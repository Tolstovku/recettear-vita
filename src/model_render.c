/*
 * model_render.c — see model_render.h.
 */
#include "model_render.h"

#if defined(_WIN32) || defined(__vita__)

#define COBJMACROS
#define CINTERFACE
#ifdef _WIN32
#include <d3d8.h>
#endif

#include <stdlib.h>
#include <string.h>

#include "actor_table.h"
#include "call_trace.h"
#include "math3d.h"
#include "mesh.h"
#include "mesh_load.h"
#include "model_anchor.h"
#include "scene_map_meshes.h"   /* DAT_073a96a8, the golem crystal */
#include "sprite.h"
#include "tables_enemy.h"
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
#include "vita/vert_jobs.h"
#endif
#define MODEL_RENDER_ONLY 1
#include "vita/model_vertex.h"
#include "xfile.h"

#define MODEL_GFX 32
#define MAX_INF   MODEL_MAX_INFLUENCES

typedef struct {
    int32_t nv;
    model_influence *v;             /* compact per-vertex influences */
} infl_t;

typedef struct {
    int       tried;
    int       pose_covers_all;      /* submeshes cover every vertex */
    mesh_t   *mesh;                 /* unbaked: each Mesh in its Frame's space */
    xfile_t  *xf;                   /* the skins */
    infl_t   *infl;                 /* per .x Mesh */
    const xfile_hier *bound;        /* the tree the bone pointers below belong to */
    xfile_sframe ***bones;          /* per .x Mesh: its skins' bone frames */
    xfile_sframe **frame;           /* per .x Mesh: its own frame (rigid) */
} model_gfx_t;

static model_gfx_t s_gfx[MODEL_GFX];

static void gfx_free(model_gfx_t *g)
{
    if (g->xf) {
        for (int i = 0; i < g->xf->mesh_count; i++) {
            if (g->infl) free(g->infl[i].v);
            if (g->bones) free(g->bones[i]);
        }
        xfile_free(g->xf);
    }
    free(g->infl);
    free(g->bones);
    free(g->frame);
    if (g->mesh) mesh_free(g->mesh);
    memset(g, 0, sizeof *g);
}

static void gfx_load(IDirect3DDevice8 *dev, int model)
{
    model_gfx_t *g = &s_gfx[model];
    gfx_free(g);
    g->tried = 1;
    const char *path = model_anchor_file(model);
    if (path == NULL) return;
#if defined(VITA_ANCHOR_PRELOAD) && VITA_ANCHOR_PRELOAD
    mesh_t *m = NULL;
    if (mesh_load_model_pair(path, &m, &g->xf)) {
        if (m == NULL) return;
        if (m->error[0]) { mesh_free(m); return; }
        if (dev) (void)mesh_load_finalize_win32(m, (struct IDirect3DDevice8 *)dev);
        g->mesh = m;
        if (g->xf == NULL) goto fail;
    } else {
        m = mesh_load_hier(path);
        if (m == NULL) return;
        if (m->error[0]) { mesh_free(m); return; }
        if (dev) (void)mesh_load_finalize_win32(m, (struct IDirect3DDevice8 *)dev);
        g->mesh = m;
        g->xf = mesh_load_parse_xfile(path);
        if (g->xf == NULL) goto fail;
    }
#else
    mesh_t *m = mesh_load_hier(path);
    if (m == NULL) return;
    if (m->error[0]) { mesh_free(m); return; }
    if (dev) (void)mesh_load_finalize_win32(m, (struct IDirect3DDevice8 *)dev);
    g->mesh = m;
    g->xf = mesh_load_parse_xfile(path);
    if (g->xf == NULL) goto fail;
#endif
    g->pose_covers_all = model_pose_covers_all(m, g->xf->mesh_count);
    const int nx = g->xf->mesh_count;
    g->infl = (infl_t *)calloc((size_t)nx, sizeof *g->infl);
    g->bones = (xfile_sframe ***)calloc((size_t)nx, sizeof *g->bones);
    g->frame = (xfile_sframe **)calloc((size_t)nx, sizeof *g->frame);
    if (!g->infl || !g->bones || !g->frame) goto fail;
    for (int i = 0; i < nx; i++) {
        const xfile_mesh *xm = &g->xf->meshes[i];
        infl_t *f = &g->infl[i];
        f->nv = xm->vertex_count;
        if (xm->skin_count == 0 || f->nv <= 0) continue;
        if ((size_t)f->nv > SIZE_MAX / sizeof *f->v) goto fail;
        f->v = calloc((size_t)f->nv, sizeof *f->v);
        if (!f->v) goto fail;
        for (int k = 0; k < xm->skin_count; k++) {
            const xfile_skin *sk = &xm->skins[k];
            for (int j = 0; j < sk->n; j++) {
                const int v = sk->idx[j];
                if (v < 0 || v >= f->nv || f->v[v].n >= MAX_INF) continue;
                f->v[v].bone[f->v[v].n] = (int16_t)k;
                f->v[v].w[f->v[v].n] = sk->w[j];
                f->v[v].n++;
            }
        }
#if NEON_KERNELS
        for (int v = 0; v < f->nv; v++) model_influence_normalize(&f->v[v]);
#endif
    }
    return;
fail:
    gfx_free(g);
    g->tried = 1;
}

#ifdef _WIN32
void model_render_loader_state(struct IDirect3DDevice8 *dev_in)
{
    IDirect3DDevice8 *dev = (IDirect3DDevice8 *)dev_in;
    if (dev == NULL) return;
    IDirect3DDevice8_SetRenderState(dev, D3DRS_DITHERENABLE, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SPECULARENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_NORMALIZENORMALS, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_COLORVERTEX, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
}

#endif

#ifdef __vita__
static mesh_vertex *s_pose_buf;
static int32_t s_pose_cap;

void model_render_unload(void)
{
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    vert_jobs_join();
#endif
    for (int i = 0; i < MODEL_GFX; ++i)
        if (s_gfx[i].tried) gfx_free(&s_gfx[i]);
    free(s_pose_buf);
    s_pose_buf = NULL;
    s_pose_cap = 0;
    model_anchor_unload();
}
#endif

#ifdef __vita__
int model_render_failed(int model)
{
    return (unsigned)model < MODEL_GFX && s_gfx[model].tried && s_gfx[model].mesh == NULL;
}
#endif

void model_render_load(struct IDirect3DDevice8 *dev, const int32_t present[100])
{
    uint8_t want[MODEL_GFX] = {0};
    for (int t = 0; t < 100 && t < ENEMY_COUNT; t++)
        if (present[t] && g_enemy[t].flags == 1 && g_enemy[t].unknown_24 >= 0 &&
            g_enemy[t].unknown_24 < MODEL_GFX)
            want[g_enemy[t].unknown_24] = 1;
#ifdef __vita__
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    vert_jobs_join();
#endif
    for (int k = 0; k < MODEL_GFX; k++)
        if (s_gfx[k].tried) gfx_free(&s_gfx[k]);
    model_anchor_retain(want, MODEL_GFX);
#if defined(VITA_ANCHOR_PRELOAD) && VITA_ANCHOR_PRELOAD
    model_anchor_preload(want, MODEL_GFX);
#endif
#endif
    for (int k = 0; k < MODEL_GFX; k++)
        if (want[k]) {
            gfx_load((IDirect3DDevice8 *)dev, k);
#ifdef _WIN32
            model_render_loader_state(dev);   /* FUN_00403b6e → FUN_00403ca7 */
#endif
            /* the golems' crystal, DAT_073a96a8 (FUN_004552d0's pass A) */
            if (k == 3)
                scene_map_meshes_load_misc_slot(dev, 2, "xfile2/golem_g/golem_crystal01.x");
            else if (k == 6)
                scene_map_meshes_load_misc_slot(dev, 2, "xfile2/d_golem_g/golem_crystal01.x");
        }
}

/* the bone / frame pointers of the tree the model is posed in */
static int gfx_bind(model_gfx_t *g, const xfile_hier *h)
{
    if (g->xf == NULL) return 0;
    if (g->bound == h) return 1;
    g->bound = NULL;
    for (int i = 0; i < g->xf->mesh_count; i++) {
        free(g->bones[i]);
        g->bones[i] = NULL;
        g->frame[i] = NULL;
    }
    for (int i = 0; i < g->xf->mesh_count; i++) {
        const xfile_mesh *xm = &g->xf->meshes[i];
        /* the frame the Mesh sits in (the tree's file order — most of the
         * meshes sit in unnamed frames: by name they fell back to the root and
         * drew in the rest pose, Ohm curled up while retail's lay flat) */
        if (i < h->nmesh) {
            g->frame[i] = h->mesh_frame[i];
        } else {
            const char *fp = xm->frame_path, *slash = strrchr(fp, '/');
            g->frame[i] = fp[0] ? xfile_find_frame(h->root, slash ? slash + 1 : fp) : h->root;
            if (g->frame[i] == NULL) g->frame[i] = h->root;
        }
        if (xm->skin_count == 0) continue;
        g->bones[i] = (xfile_sframe **)calloc((size_t)xm->skin_count, sizeof *g->bones[i]);
        if (g->bones[i] == NULL) {
            for (int j = 0; j < i; j++) {
                free(g->bones[j]);
                g->bones[j] = NULL;
            }
            for (int j = 0; j <= i; j++) g->frame[j] = NULL;
            return 0;
        }
        for (int k = 0; k < xm->skin_count; k++)
            g->bones[i][k] = xfile_find_frame(h->root, xm->skins[k].bone);
    }
    g->bound = h;
    return 1;
}

/* FUN_00456d48 → FUN_00404a20: the unlit skinning shaders (oD0 = the vertex
 * colour, oT0 = uv) — here the blend on the CPU into world space:
 * Σ w · (v · offset · combined) */
#ifdef __vita__
static void model_draw(mesh_t *posed, model_gfx_t *g, const xfile_hier *h)
#else
static void model_draw(IDirect3DDevice8 *dev, model_gfx_t *g, const xfile_hier *h)
#endif
{
    mesh_t *m = g->mesh;
    if (m == NULL || g->xf == NULL || g->infl == NULL || !g->bones || !g->frame) return;
    if (!gfx_bind(g, h)) return;
    if (m->vertex_count <= 0 ||
        (size_t)m->vertex_count > SIZE_MAX / sizeof(mesh_vertex)) return;
#ifdef __vita__
    if (s_pose_cap < m->vertex_count) {
        mesh_vertex *nb = (mesh_vertex *)realloc(s_pose_buf, (size_t)m->vertex_count * sizeof *nb);
        if (nb == NULL) return;
        s_pose_buf = nb;
        s_pose_cap = m->vertex_count;
    }
    mesh_vertex *buf = s_pose_buf;
#if NEON_KERNELS
    if (!g->pose_covers_all)
#endif
        memcpy(buf, m->vertices, (size_t)m->vertex_count * sizeof *buf);
    *posed = *m;
    posed->vertices = buf;
#else
    static mesh_vertex *buf;
    static int32_t cap;
    if (cap < m->vertex_count) {
        mesh_vertex *nb = (mesh_vertex *)realloc(buf, (size_t)m->vertex_count * sizeof *nb);
        if (nb == NULL) return;
        buf = nb;
        cap = m->vertex_count;
    }
#endif
    /* the per-skin palettes offset · combined */
    static float pal[64][16];
#if NEON_KERNELS
    int pal_xi = -1;
#endif
    for (int32_t s = 0; s < m->submesh_count; s++) {
        const mesh_submesh *sm = &m->submeshes[s];
        if (sm->vertex_count < 3) continue;
        const int xi = sm->xmesh;
        if (xi < 0 || xi >= g->xf->mesh_count) continue;
        const xfile_mesh *xm = &g->xf->meshes[xi];
        const infl_t *f = &g->infl[xi];
        const int nsk = xm->skin_count < 64 ? xm->skin_count : 64;
#if NEON_KERNELS
        if (xi != pal_xi) {
            pal_xi = xi;
#else
        {
#endif
            for (int k = 0; k < nsk; k++) {
                const xfile_sframe *b = g->bones[xi] ? g->bones[xi][k] : NULL;
                if (b) mat4_mul(pal[k], xm->skins[k].offset, b->combined);
                else mat4_identity(pal[k]);
            }
        }
        const float *fallback = g->frame[xi] ? g->frame[xi]->combined
                                             : (h->root ? h->root->combined : NULL);
        for (int32_t v = sm->vertex_offset; v < sm->vertex_offset + sm->vertex_count; v++) {
            mesh_vertex out = m->vertices[v];
            const float p[3] = { out.x, out.y, out.z };
            const int32_t src = m->src_vertex ? m->src_vertex[v] : -1;
            const model_influence *inf =
                (nsk > 0 && f->v && src >= 0 && src < f->nv && f->v[src].n > 0)
                ? &f->v[src] : NULL;
            float r[3];
            model_skin_point(r, p, nsk, inf, pal, fallback);
            out.x = r[0]; out.y = r[1]; out.z = r[2];
            buf[v] = out;
        }
#ifdef _WIN32
        IDirect3DBaseTexture8 *tex = NULL;
        const int mi = sm->material_index;
        if (m->texture_slots && mi >= 0 && mi < m->material_count) {
            const int slot = m->texture_slots[mi];
            if (slot >= 0 && slot < g_mesh_tex_cache.count && g_mesh_tex_cache.entries[slot].sprite)
                tex = (IDirect3DBaseTexture8 *)((sprite_t *)g_mesh_tex_cache.entries[slot].sprite)->tex;
        }
        IDirect3DDevice8_SetTexture(dev, 0, tex);
        IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, (UINT)(sm->vertex_count / 3),
                                         &buf[sm->vertex_offset], sizeof(mesh_vertex));
#endif
    }
}

#ifdef __vita__
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
int model_render_fast_begin(actor_t *actor, model_fast_actor *out)
{
    if (!actor || !out) return -1;
    int model = -1;
    const xfile_hier *h = model_anchor_pose(actor, &model);
    if (!h || !h->root || (unsigned)model >= MODEL_GFX) return -1;
    model_gfx_t *g = &s_gfx[model];
    if (!g->mesh) return -2;
    if (!g->xf) return -3;
    if (!g->mesh->vertices || !g->infl || !g->bones || !g->frame)
        return 0;
    if (!gfx_bind(g, h)) return 0;
    if (g->mesh->vertex_count <= 0 ||
        (size_t)g->mesh->vertex_count > SIZE_MAX / sizeof(mesh_vertex))
        return 0;
    out->model = model;
    out->mesh = g->mesh;
    out->hier = h;
    out->gfx = g;
    out->xf_mesh_count = g->xf->mesh_count;
    out->submesh_count = g->mesh->submesh_count;
    return 1;
}

int model_render_fast_palette(const model_fast_actor *fa, int xmesh,
                              int *skin_count_out,
                              const void **influences_out,
                              int *influence_count_out,
                              float palette_out[64][16],
                              float fallback_out[16],
                              int *fallback_valid)
{
    if (!fa || !fa->gfx || !fa->mesh || !palette_out || !fallback_out)
        return -1;
    model_gfx_t *g = (model_gfx_t *)(void *)fa->gfx;
    const xfile_hier *h = (const xfile_hier *)fa->hier;
    if (!g->xf || xmesh < 0 || xmesh >= g->xf->mesh_count) return -1;
    const xfile_mesh *xm = &g->xf->meshes[xmesh];
    const infl_t *f = g->infl ? &g->infl[xmesh] : NULL;
    const int nsk = xm->skin_count < 64 ? xm->skin_count : 64;
    for (int k = 0; k < nsk; k++) {
        const xfile_sframe *b = (g->bones && g->bones[xmesh])
            ? g->bones[xmesh][k] : NULL;
        if (b) mat4_mul(palette_out[k], xm->skins[k].offset, b->combined);
        else mat4_identity(palette_out[k]);
    }
    const float *fb = (g->frame && g->frame[xmesh])
        ? g->frame[xmesh]->combined
        : (h && h->root ? h->root->combined : NULL);
    if (fb) memcpy(fallback_out, fb, 16 * sizeof(float));
    else memset(fallback_out, 0, 16 * sizeof(float));
    if (fallback_valid) *fallback_valid = fb != NULL;
    if (skin_count_out) *skin_count_out = nsk;
    if (influences_out)
        *influences_out = (nsk > 0 && f && f->v) ? (const void *)f->v : NULL;
    if (influence_count_out) *influence_count_out = f ? f->nv : 0;
    return 0;
}
#endif

int model_render_pose_mesh(actor_t *actor, mesh_t *out)
{
    int model = -1;
    const xfile_hier *h = model_anchor_pose(actor, &model);
    if (!h || !h->root || (unsigned)model >= MODEL_GFX) return -1;
    if (!s_gfx[model].mesh) return -2;
    if (!s_gfx[model].xf) return -3;
    *out = (mesh_t){0};
    model_draw(out, &s_gfx[model], h);
    return out->vertices != NULL;
}
#endif
void model_render_pass(struct IDirect3DDevice8 *dev_in, int pass)
{
    if (!dev_in) return;
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    vita_model_draw_pass_begin(dev_in, pass);
#endif
#ifdef _WIN32
    IDirect3DDevice8 *dev = (IDirect3DDevice8 *)dev_in;
    float id[16];
    mat4_identity(id);
#endif
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        if (act_geti(a, ACT_INUSE) == 0) continue;
        const int32_t type = act_geti(a, ACT_TYPE);
        if (type < 0 || type >= ENEMY_COUNT || g_enemy[type].flags != 1) continue;
        const int opaque = act_geti(a, 0x3dc) == 255;
        if (pass == 0 ? !opaque : (opaque || act_geti(a, 0xaf4) > 0)) continue;
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
        vita_model_draw_pass_add(dev_in, a, pass);
        continue;
#endif
#ifdef __vita__
        vita_model_draw(dev_in, a, pass);
#else
        int model = -1;
        const xfile_hier *h = model_anchor_pose(a, &model);
        if (h == NULL || model < 0 || model >= MODEL_GFX || s_gfx[model].mesh == NULL) continue;
        /* FUN_00454f03(1) + LIGHTING off, or (4) while +0x1c is set */
        if (act_geti(a, 0x1c) == 0) {
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        } else {
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_ADDSIGNED);
        }
        IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
        const int32_t alpha = act_geti(a, 0x3dc);
        if (alpha != 255) {
            IDirect3DDevice8_SetRenderState(dev, D3DRS_TEXTUREFACTOR, 0xffffffu | ((uint32_t)alpha << 24));
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
        }
        IDirect3DDevice8_SetVertexShader(dev, MESH_FVF_XYZ_NORMAL_DIFFUSE_TEX1);
        IDirect3DDevice8_SetTransform(dev, D3DTS_WORLD, (const D3DMATRIX *)id);
        model_draw(dev, &s_gfx[model], h);
        if (alpha != 255)
            IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
#endif
    }
#if defined(VITA_MODEL_FAST) && VITA_MODEL_FAST
    vita_model_draw_pass_end(dev_in, pass);
#endif
}
#endif /* _WIN32 || __vita__ */
