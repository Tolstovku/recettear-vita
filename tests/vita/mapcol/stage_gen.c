/* stage_gen.c — synthetic .x text builder matching map_collision.c's parser. */
#include "stage_gen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sg_init(sg_mesh_t *m)
{
    if (!m) return;
    memset(m, 0, sizeof *m);
}

void sg_free(sg_mesh_t *m)
{
    if (!m) return;
    free(m->verts);
    free(m->fa);
    free(m->fb);
    free(m->fc);
    free(m->fmat);
    memset(m, 0, sizeof *m);
}

int sg_reserve_verts(sg_mesh_t *m, int32_t n)
{
    if (!m || n < 0 || (uint32_t)n > SG_MAX_VERTS) return 0;
    if (n <= m->vcap) return 1;
    int32_t cap = m->vcap ? m->vcap : 64;
    while (cap < n) {
        if (cap > (int32_t)SG_MAX_VERTS / 2) { cap = (int32_t)SG_MAX_VERTS; break; }
        cap *= 2;
    }
    sg_vec3_t *p = (sg_vec3_t *)realloc(m->verts, (size_t)cap * sizeof *p);
    if (!p) return 0;
    m->verts = p;
    m->vcap = cap;
    return 1;
}

int sg_reserve_faces(sg_mesh_t *m, int32_t n)
{
    if (!m || n < 0 || (uint32_t)n > SG_MAX_FACES) return 0;
    if (n <= m->fcap) return 1;
    int32_t cap = m->fcap ? m->fcap : 64;
    while (cap < n) {
        if (cap > (int32_t)SG_MAX_FACES / 2) { cap = (int32_t)SG_MAX_FACES; break; }
        cap *= 2;
    }
    int32_t *na = (int32_t *)realloc(m->fa, (size_t)cap * sizeof *na);
    if (!na) return 0;
    m->fa = na;
    int32_t *nb = (int32_t *)realloc(m->fb, (size_t)cap * sizeof *nb);
    if (!nb) return 0;
    m->fb = nb;
    int32_t *nc = (int32_t *)realloc(m->fc, (size_t)cap * sizeof *nc);
    if (!nc) return 0;
    m->fc = nc;
    uint8_t *nm = (uint8_t *)realloc(m->fmat, (size_t)cap * sizeof *nm);
    if (!nm) return 0;
    m->fmat = nm;
    m->fcap = cap;
    return 1;
}

int sg_add_vert(sg_mesh_t *m, float x, float y, float z)
{
    if (!m || (uint32_t)m->nverts >= SG_MAX_VERTS) return -1;
    if (!sg_reserve_verts(m, m->nverts + 1)) return -1;
    sg_vec3_t *v = &m->verts[m->nverts];
    v->v[0] = x; v->v[1] = y; v->v[2] = z;
    return m->nverts++;
}

int sg_add_face(sg_mesh_t *m, int32_t a, int32_t b, int32_t c, int mat_type)
{
    if (!m || mat_type < 0 || mat_type > 16) return -1;
    if ((uint32_t)m->nfaces >= SG_MAX_FACES) return -1;
    if (a < 0 || b < 0 || c < 0 || a >= m->nverts || b >= m->nverts || c >= m->nverts) return -1;
    if (!sg_reserve_faces(m, m->nfaces + 1)) return -1;
    const int32_t i = m->nfaces++;
    m->fa[i] = a; m->fb[i] = b; m->fc[i] = c; m->fmat[i] = (uint8_t)mat_type;
    return i;
}

typedef struct {
    char *p;
    size_t len, cap;
    int ok;
} sbuf_t;

static void sb_need(sbuf_t *b, size_t add)
{
    if (!b->ok) return;
    if (add > SG_MAX_TEXT || b->len > SG_MAX_TEXT - add) { b->ok = 0; return; }
    if (b->len + add + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 1024;
    while (cap < b->len + add + 1) {
        if (cap > SG_MAX_TEXT / 2) { cap = SG_MAX_TEXT + 1; break; }
        cap *= 2;
    }
    char *p = (char *)realloc(b->p, cap);
    if (!p) { b->ok = 0; return; }
    b->p = p;
    b->cap = cap;
}

static void sb_puts(sbuf_t *b, const char *s)
{
    size_t n = strlen(s);
    sb_need(b, n);
    if (!b->ok) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void sb_num(sbuf_t *b, float x)
{
    char buf[48];
    if (isnan(x)) strcpy(buf, "nan");
    else if (isinf(x)) strcpy(buf, x < 0 ? "-inf" : "inf");
    else snprintf(buf, sizeof buf, "%.9g", (double)x);
    sb_puts(b, buf);
}

static const char *const sg_mat_names[17] = {
    "zero", "gake", "dame", "hit", "hikari", "mizu", "yuki_", "kabe",
    "tree01", "tree02", "kusa01", "kusa02", "taru", "takara", "shokudai",
    "crystal", "taimatu"
};

char *sg_build_x(const sg_mesh_t *m, size_t *len_out)
{
    if (len_out) *len_out = 0;
    if (!m || m->nverts <= 0 || m->nfaces <= 0) return NULL;
    if ((uint32_t)m->nverts > SG_MAX_VERTS || (uint32_t)m->nfaces > SG_MAX_FACES) return NULL;
    int max_mat = 0;
    for (int32_t i = 0; i < m->nfaces; i++) {
        if (m->fmat[i] > 16 || m->fa[i] < 0 || m->fb[i] < 0 || m->fc[i] < 0 ||
            m->fa[i] >= m->nverts || m->fb[i] >= m->nverts || m->fc[i] >= m->nverts)
            return NULL;
        if (m->fmat[i] > max_mat) max_mat = m->fmat[i];
    }
    const int nmat = max_mat + 1;
    sbuf_t b = { NULL, 0, 0, 1 };
    sb_puts(&b, "Frame root {\nFrameTransformMatrix {\n");
    sb_puts(&b, "1.0,0.0,0.0,0.0,\n0.0,1.0,0.0,0.0,\n0.0,0.0,1.0,0.0,\n0.0,0.0,0.0,1.0,\n");
    sb_puts(&b, "Frame child {\nFrameTransformMatrix {\n");
    sb_puts(&b, "1.0,0.0,0.0,0.0,\n0.0,1.0,0.0,0.0,\n0.0,0.0,1.0,0.0,\n0.0,0.0,0.0,1.0,\n");
    sb_puts(&b, "Mesh {\n");
    char line[64];
    snprintf(line, sizeof line, "%d;\n", (int)m->nverts);
    sb_puts(&b, line);
    for (int32_t i = 0; i < m->nverts; i++) {
        /* loader scales by 0.2f and negates art x (mc_tri_build), so file x
         * is -5 * desired world x; y,z are 5 * desired world. */
        sb_num(&b, -m->verts[i].v[0] * 5.0f); sb_puts(&b, ";");
        sb_num(&b, m->verts[i].v[1] * 5.0f); sb_puts(&b, ";");
        sb_num(&b, m->verts[i].v[2] * 5.0f); sb_puts(&b, ";,\n");
    }
    snprintf(line, sizeof line, "%d;\n", (int)m->nfaces);
    sb_puts(&b, line);
    for (int32_t i = 0; i < m->nfaces; i++) {
        snprintf(line, sizeof line, "3;%d,%d,%d;\n", (int)m->fa[i], (int)m->fb[i], (int)m->fc[i]);
        sb_puts(&b, line);
    }
    sb_puts(&b, "MeshMaterialList {\n");
    snprintf(line, sizeof line, "%d;%d;", nmat, (int)m->nfaces);
    sb_puts(&b, line);
    for (int32_t i = 0; i < m->nfaces; i++) {
        snprintf(line, sizeof line, "%d%s", (int)m->fmat[i], i + 1 < m->nfaces ? "," : ";\n");
        sb_puts(&b, line);
    }
    for (int i = 0; i < nmat; i++) {
        sb_puts(&b, "{");
        sb_puts(&b, sg_mat_names[i]);
        sb_puts(&b, "}\n");
    }
    sb_puts(&b, "}\n}\n}\n}\n");
    if (!b.ok) { free(b.p); return NULL; }
    if (len_out) *len_out = b.len;
    return b.p;
}
