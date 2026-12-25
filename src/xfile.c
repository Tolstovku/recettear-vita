/*
 * xfile.c — implementation of the .x text-format parser.
 *
 * Token-driven recursive descent. Tokenizer strips line and block
 * comments, preserves line numbers, then a recursive walker dispatches per
 * template type. Unknown templates are brace-skipped without comment.
 *
 * Matches docs/formats/xfile.md and the Python oracle at
 * tools/extract/xfile.py.
 */

#include "xfile.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
#include "x87.h"
#endif

/* ───── Token kinds ────────────────────────────────────────────────────── */

enum {
    T_IDENT = 1, T_INT, T_FLT, T_STR, T_UID,
    T_LBR, T_RBR, T_SEM, T_COM, T_EOF
};

typedef struct {
    int          kind;
    int          line;
    /* Only the field selected by kind is meaningful. Large animated
     * models contain over a million tokens. Keep each ARM token at 16 B. */
    union {
        int64_t ival;
        double fval;
        struct { const char *str; size_t slen; };
    };
} xtok;

/* ───── Parser state ──────────────────────────────────────────────────── */

typedef struct {
    xfile_t      *out;
    const xtok   *toks;
    size_t        ntoks;
    size_t        pos;

    /* skipped template counts are useful for diagnostics but not in the
     * public shape. We just print a one-line summary if any non-trivial
     * template gets dropped. */
} P;

static void set_error(xfile_t *x, int line, const char *fmt, ...)
{
    if (x->error[0]) return;   /* keep the first error */
    char tail[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tail, sizeof tail, fmt, ap);
    va_end(ap);
    /* %.80s caps the path so the result fits in error[256] even with
     * a long line + tail. */
    snprintf(x->error, sizeof x->error, "%.80s:%d: %s",
             x->path[0] ? x->path : "<mem>", line, tail);
}

/* ───── Tokenizer ─────────────────────────────────────────────────────── */

static int is_ident_start(int c) { return (isalpha(c) || c == '_'); }
static int is_ident_cont(int c)  { return (isalnum(c) || c == '_'); }

/* Strip line and block comments from src in place, replacing comment
 * characters with ' ' (newlines preserved so line numbers stay valid). */
static void strip_comments(char *src, size_t len)
{
    size_t i = 0;
    while (i < len) {
        if (i + 1 < len && src[i] == '/' && src[i+1] == '/') {
            while (i < len && src[i] != '\n') src[i++] = ' ';
        } else if (i + 1 < len && src[i] == '/' && src[i+1] == '*') {
            src[i++] = ' '; src[i++] = ' ';
            while (i + 1 < len) {
                if (src[i] == '*' && src[i+1] == '/') {
                    src[i++] = ' '; src[i++] = ' ';
                    break;
                }
                if (src[i] != '\n') src[i] = ' ';
                i++;
            }
        } else {
            i++;
        }
    }
}

/* Match an optional [+-] followed by digits, optional '.', digits, optional [eE][+-]digits.
 * Returns the number of characters consumed (>= 0). If a '.' or 'e/E' is in
 * the match, *is_float is set to 1. */
static size_t match_number(const char *p, size_t n, int *is_float)
{
    size_t i = 0;
    int saw_digit = 0, has_dot = 0, has_exp = 0;
    if (i < n && (p[i] == '+' || p[i] == '-')) i++;
    while (i < n && isdigit((unsigned char)p[i])) { i++; saw_digit = 1; }
    if (i < n && p[i] == '.') {
        has_dot = 1; i++;
        while (i < n && isdigit((unsigned char)p[i])) { i++; saw_digit = 1; }
    }
    if (saw_digit && i < n && (p[i] == 'e' || p[i] == 'E')) {
        size_t j = i + 1;
        if (j < n && (p[j] == '+' || p[j] == '-')) j++;
        if (j < n && isdigit((unsigned char)p[j])) {
            has_exp = 1;
            i = j;
            while (i < n && isdigit((unsigned char)p[i])) i++;
        }
    }
    if (!saw_digit) return 0;
    *is_float = (has_dot || has_exp) ? 1 : 0;
    return i;
}

static int tokenize(char *src, size_t len, xtok **out_toks, size_t *out_n,
                    xfile_t *err_sink)
{
    /* Two passes would let us size exactly, but we'd rather not parse
     * twice. Grow geometrically; .x files are 60-200 tokens per KB. */
    size_t cap = 64;
#ifdef __vita__
    /* Avoid keeping both old and new multi-megabyte buffers alive during
     * realloc. Punctuation and word starts conservatively estimate capacity. */
    if (len > 65536) {
        int word = 0;
        for (size_t k = 0; k < len; k++) {
            unsigned char c = (unsigned char)src[k];
            int delim = c == ';' || c == ',' || c == '{' || c == '}';
            int next = !delim && !isspace(c);
            cap += delim || (next && !word);
            word = next;
        }
    }
#endif
    xtok  *t   = (xtok *)malloc(cap * sizeof *t);
    if (!t) return -1;
    size_t n   = 0;

    int    line = 1;
    size_t i    = 0;

    #define EMIT(_k, _line) do { \
        if (n == cap) { \
            size_t nc = cap * 2; \
            xtok *nt = (xtok *)realloc(t, nc * sizeof *t); \
            if (!nt) { free(t); return -1; } \
            t = nt; cap = nc; \
        } \
        memset(&t[n], 0, sizeof t[n]); \
        t[n].kind = (_k); t[n].line = (_line); \
    } while (0)

    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n') { line++; i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }

        /* UUID <...> */
        if (c == '<') {
            size_t j = i + 1;
            while (j < len && src[j] != '>') j++;
            if (j >= len) {
                set_error(err_sink, line, "unterminated UUID");
                free(t); return -1;
            }
            EMIT(T_UID, line);
            t[n].str  = src + i + 1;
            t[n].slen = (j - i) - 1;
            n++;
            i = j + 1;
            continue;
        }

        /* String literal "..." */
        if (c == '"') {
            size_t j = i + 1;
            while (j < len && src[j] != '"') {
                if (src[j] == '\n') line++;
                j++;
            }
            if (j >= len) {
                set_error(err_sink, line, "unterminated string");
                free(t); return -1;
            }
            EMIT(T_STR, line);
            t[n].str  = src + i + 1;
            t[n].slen = (j - i) - 1;
            n++;
            i = j + 1;
            continue;
        }

        if (c == '{') { EMIT(T_LBR, line); n++; i++; continue; }
        if (c == '}') { EMIT(T_RBR, line); n++; i++; continue; }
        if (c == ';') { EMIT(T_SEM, line); n++; i++; continue; }
        if (c == ',') { EMIT(T_COM, line); n++; i++; continue; }

        /* Number? Must start with digit or +/-/. followed by digit. */
        {
            int    is_float = 0;
            size_t take     = match_number(src + i, len - i, &is_float);
            if (take > 0) {
                EMIT(is_float ? T_FLT : T_INT, line);
                if (is_float) {
                    /* Local copy to terminate for strtod */
                    char buf[64];
                    size_t cn = take < sizeof buf - 1 ? take : sizeof buf - 1;
                    memcpy(buf, src + i, cn);
                    buf[cn] = '\0';
                    t[n].fval = strtod(buf, NULL);
                } else {
                    char buf[32];
                    size_t cn = take < sizeof buf - 1 ? take : sizeof buf - 1;
                    memcpy(buf, src + i, cn);
                    buf[cn] = '\0';
                    t[n].ival = (int64_t)strtoll(buf, NULL, 10);
                }
                n++;
                i += take;
                continue;
            }
        }

        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < len && is_ident_cont((unsigned char)src[j])) j++;
            EMIT(T_IDENT, line);
            t[n].str  = src + i;
            t[n].slen = j - i;
            n++;
            i = j;
            continue;
        }

        /* Unknown character: silently drop. Mirrors the Python tokenizer's
         * handling of stray '-' inside identifiers (PDX02_-_Default). */
        i++;
    }

    EMIT(T_EOF, line);
    n++;

    *out_toks = t;
    *out_n    = n;
    return 0;
    #undef EMIT
}

/* ───── Token-stream helpers ──────────────────────────────────────────── */

static const xtok *peek(P *p)
{
    return &p->toks[p->pos];
}

static const xtok *advance(P *p)
{
    const xtok *t = &p->toks[p->pos];
    if (t->kind != T_EOF) p->pos++;
    return t;
}

static int eat_if(P *p, int kind)
{
    if (peek(p)->kind == kind) { p->pos++; return 1; }
    return 0;
}

static int expect(P *p, int kind, const char *what)
{
    const xtok *t = advance(p);
    if (t->kind != kind) {
        set_error(p->out, t->line, "expected %s, got token kind %d", what, t->kind);
        return 0;
    }
    return 1;
}

/* Read INT or FLT as double. */
static int eat_number(P *p, double *out)
{
    const xtok *t = advance(p);
    if (t->kind == T_INT) { *out = (double)t->ival; return 1; }
    if (t->kind == T_FLT) { *out = t->fval; return 1; }
    set_error(p->out, t->line, "expected number");
    return 0;
}

static int eat_int32(P *p, int32_t *out)
{
    const xtok *t = advance(p);
    if (t->kind == T_INT) { *out = (int32_t)t->ival; return 1; }
    if (t->kind == T_FLT) { *out = (int32_t)t->fval; return 1; }
    set_error(p->out, t->line, "expected integer");
    return 0;
}

/* Skip body of a {...} block whose LBR has been consumed. Stops AT the
 * matching RBR (without consuming it). */
static void skip_block_body(P *p)
{
    int depth = 1;
    while (depth > 0) {
        const xtok *t = peek(p);
        if (t->kind == T_EOF) {
            set_error(p->out, t->line, "unexpected EOF in skip_block_body");
            return;
        }
        if (t->kind == T_LBR) { depth++; advance(p); }
        else if (t->kind == T_RBR) {
            depth--;
            if (depth > 0) advance(p);
            /* leave the final RBR for caller's expect() */
        } else {
            advance(p);
        }
    }
}

/* Read an optional UUID (consumes it if present). */
static void skip_optional_uuid(P *p)
{
    eat_if(p, T_UID);
}

/* Consume zero-or-more consecutive IDENT tokens (handling the
 * hyphen-stitch case e.g. PDX02_-_Default) iff followed by LBR or UID.
 * Concatenates into `dst`. Returns 1 if a name was consumed. */
static int read_optional_instance_name(P *p, char *dst, size_t dstsz)
{
    if (peek(p)->kind != T_IDENT) { dst[0] = '\0'; return 0; }

    /* Look ahead for LBR or UID, with only IDENT tokens between. */
    size_t i = p->pos;
    while (i < p->ntoks) {
        int k = p->toks[i].kind;
        if (k == T_LBR || k == T_UID) break;
        if (k == T_IDENT) { i++; continue; }
        /* anything else means this sequence isn't an instance name */
        dst[0] = '\0';
        return 0;
    }
    /* Concatenate the IDENT tokens at [p->pos, i). */
    size_t used = 0;
    for (size_t j = p->pos; j < i; j++) {
        const xtok *t = &p->toks[j];
        size_t add = t->slen;
        if (used + add >= dstsz) add = dstsz - 1 - used;
        memcpy(dst + used, t->str, add);
        used += add;
        if (used >= dstsz - 1) break;
    }
    dst[used] = '\0';
    p->pos = i;
    return used > 0;
}

/* ───── Dynamic array grow ────────────────────────────────────────────── */

static int grow_array(void **arr, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return 1;
    size_t nc = *cap ? *cap : 4;
    while (nc < need) nc *= 2;
    void *na = realloc(*arr, nc * elem);
    if (!na) return 0;
    /* Zero the new tail. */
    memset((char *)na + (*cap) * elem, 0, (nc - *cap) * elem);
    *arr = na;
    *cap = nc;
    return 1;
}

/* ───── Read helpers for known struct shapes ──────────────────────────── */

static int read_vec3(P *p, xfile_vec3 *v)
{
    double x, y, z;
    if (!eat_number(p, &x) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &y) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &z) || !expect(p, T_SEM, ";")) return 0;
    v->x = (float)x; v->y = (float)y; v->z = (float)z;
    return 1;
}

static int read_vec2(P *p, xfile_vec2 *v)
{
    double u, w;
    if (!eat_number(p, &u) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &w) || !expect(p, T_SEM, ";")) return 0;
    v->u = (float)u; v->v = (float)w;
    return 1;
}

static int read_rgba(P *p, xfile_rgba *c)
{
    double r, g, b, a;
    if (!eat_number(p, &r) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &g) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &b) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &a) || !expect(p, T_SEM, ";")) return 0;
    c->r = (float)r; c->g = (float)g; c->b = (float)b; c->a = (float)a;
    return 1;
}

static int read_rgb(P *p, xfile_rgb *c)
{
    double r, g, b;
    if (!eat_number(p, &r) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &g) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_number(p, &b) || !expect(p, T_SEM, ";")) return 0;
    c->r = (float)r; c->g = (float)g; c->b = (float)b;
    return 1;
}

static int read_matrix16(P *p, float out[16])
{
    for (int i = 0; i < 16; i++) {
        double v;
        if (!eat_number(p, &v)) return 0;
        out[i] = (float)v;
        if (i < 15) {
            if (!expect(p, T_COM, ",")) return 0;
        } else {
            /* trailing ;; — two consecutive SEM */
            if (!expect(p, T_SEM, ";")) return 0;
            if (!expect(p, T_SEM, ";")) return 0;
        }
    }
    return 1;
}

static int read_mesh_face(P *p, xfile_face *f)
{
    int32_t cnt;
    if (!eat_int32(p, &cnt) || !expect(p, T_SEM, ";")) return 0;
    if (cnt < 0 || cnt > XFILE_MAX_FACE_VERTS) {
        set_error(p->out, p->toks[p->pos].line,
                  "face vertex count %d out of range [0,%d]", cnt, XFILE_MAX_FACE_VERTS);
        return 0;
    }
    f->count = cnt;
    for (int i = 0; i < cnt; i++) {
        if (!eat_int32(p, &f->verts[i])) return 0;
        if (i < cnt - 1) {
            if (!expect(p, T_COM, ",")) return 0;
        }
    }
    /* trailing ; (single, between this face and the next or closing the array) */
    if (!expect(p, T_SEM, ";")) return 0;
    return 1;
}

/* ───── Texture-name dedupe (per-file) ─────────────────────────────────── */

static void record_texture(xfile_t *x, const char *name, size_t *cap)
{
    if (!name || !name[0]) return;
    for (int32_t i = 0; i < x->texture_count; i++) {
        if (strcmp(x->textures[i], name) == 0) return;
    }
    if (!grow_array((void **)&x->textures, cap, (size_t)x->texture_count + 1,
                    sizeof *x->textures))
        return;
    size_t n = strlen(name);
    if (n >= XFILE_TEXTURE_MAX) n = XFILE_TEXTURE_MAX - 1;
    memcpy(x->textures[x->texture_count], name, n);
    x->textures[x->texture_count][n] = '\0';
    x->texture_count++;
}

/* ───── Per-template parsers ──────────────────────────────────────────── */
/* Convention: caller has consumed LBR; parser stops AT the matching RBR
 * (does NOT consume it). On error, set p->out->error and return 0. */

static int parse_texture_filename(P *p, char dst[XFILE_TEXTURE_MAX])
{
    skip_optional_uuid(p);
    const xtok *t = peek(p);
    if (t->kind == T_STR) {
        size_t n = t->slen < XFILE_TEXTURE_MAX - 1 ? t->slen : XFILE_TEXTURE_MAX - 1;
        memcpy(dst, t->str, n);
        dst[n] = '\0';
        advance(p);
        if (!expect(p, T_SEM, ";")) return 0;
        return 1;
    }
    /* drain to RBR */
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) advance(p);
    dst[0] = '\0';
    return 1;
}

static int parse_material_body(P *p, xfile_material *m)
{
    skip_optional_uuid(p);
    if (!read_rgba(p, &m->diffuse))   return 0;
    if (!expect(p, T_SEM, ";"))        return 0;  /* second ; of ;; */
    double pow;
    if (!eat_number(p, &pow))          return 0;
    m->power = (float)pow;
    if (!expect(p, T_SEM, ";"))        return 0;
    if (!read_rgb(p, &m->specular))    return 0;
    if (!expect(p, T_SEM, ";"))        return 0;
    if (!read_rgb(p, &m->emissive))    return 0;
    if (!expect(p, T_SEM, ";"))        return 0;

    m->texture[0] = '\0';
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_IDENT && t->slen == strlen("TextureFilename")
            && memcmp(t->str, "TextureFilename", t->slen) == 0) {
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (!expect(p, T_LBR, "{")) return 0;
            if (!parse_texture_filename(p, m->texture)) return 0;
            if (!expect(p, T_RBR, "}")) return 0;
        } else if (t->kind == T_IDENT) {
            /* unknown nested template */
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (peek(p)->kind == T_LBR) {
                advance(p);
                skip_block_body(p);
                if (!expect(p, T_RBR, "}")) return 0;
            }
        } else {
            advance(p);
        }
    }
    return 1;
}

static int parse_mesh_normals(P *p, xfile_mesh *m)
{
    skip_optional_uuid(p);
    int32_t n;
    if (!eat_int32(p, &n) || !expect(p, T_SEM, ";")) return 0;
    m->normal_count = n;
    if (n > 0) {
        m->normals = (xfile_vec3 *)calloc((size_t)n, sizeof *m->normals);
        if (!m->normals) { set_error(p->out, 0, "oom normals"); return 0; }
        for (int32_t i = 0; i < n; i++) {
            if (!read_vec3(p, &m->normals[i])) return 0;
            if (i < n - 1) {
                if (!expect(p, T_COM, ",")) return 0;
            } else {
                if (!expect(p, T_SEM, ";")) return 0;   /* trailing ;; */
            }
        }
    }

    int32_t nf;
    if (!eat_int32(p, &nf) || !expect(p, T_SEM, ";")) return 0;
    if (nf > 0) {
        m->face_normals = (xfile_face *)calloc((size_t)nf, sizeof *m->face_normals);
        if (!m->face_normals) { set_error(p->out, 0, "oom face_normals"); return 0; }
        for (int32_t i = 0; i < nf; i++) {
            if (!read_mesh_face(p, &m->face_normals[i])) return 0;
            if (i < nf - 1) {
                if (!expect(p, T_COM, ",")) return 0;
            } else {
                /* Already consumed the ; inside read_mesh_face; trailing ;; means a second ; here. */
                if (!expect(p, T_SEM, ";")) return 0;
            }
        }
    }
    /* trailing unknowns */
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_IDENT) {
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (peek(p)->kind == T_LBR) {
                advance(p); skip_block_body(p);
                if (!expect(p, T_RBR, "}")) return 0;
            }
        } else advance(p);
    }
    return 1;
}

static int parse_mesh_texture_coords(P *p, xfile_mesh *m)
{
    skip_optional_uuid(p);
    int32_t n;
    if (!eat_int32(p, &n) || !expect(p, T_SEM, ";")) return 0;
    m->uv_count = n;
    if (n > 0) {
        m->uvs = (xfile_vec2 *)calloc((size_t)n, sizeof *m->uvs);
        if (!m->uvs) { set_error(p->out, 0, "oom uvs"); return 0; }
        for (int32_t i = 0; i < n; i++) {
            if (!read_vec2(p, &m->uvs[i])) return 0;
            if (i < n - 1) {
                if (!expect(p, T_COM, ",")) return 0;
            } else {
                if (!expect(p, T_SEM, ";")) return 0;
            }
        }
    }
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_IDENT) {
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (peek(p)->kind == T_LBR) {
                advance(p); skip_block_body(p);
                if (!expect(p, T_RBR, "}")) return 0;
            }
        } else advance(p);
    }
    return 1;
}

static int parse_mesh_vertex_colors(P *p, xfile_mesh *m)
{
    /* docs/formats/xfile.md "quirk 1": exporter polymorphism between
     * items. Each record is:
     *   <vertex_index>; r;g;b;a;;
     * with the inter-record separator being either ';' or ','.
     *
     * Storage is sized at vertex_count (not the on-disk header N) so
     * the consumer can look up colours by vertex-index directly.
     * Vertices not touched by the block default to opaque white. */
    skip_optional_uuid(p);
    int32_t n;
    if (!eat_int32(p, &n) || !expect(p, T_SEM, ";")) return 0;
    m->vertex_color_count = n;

    if (m->vertex_count > 0 && m->vertex_colors == NULL) {
        m->vertex_colors = (xfile_rgba *)calloc((size_t)m->vertex_count,
                                                sizeof *m->vertex_colors);
        if (!m->vertex_colors) {
            set_error(p->out, 0, "oom vertex_colors");
            return 0;
        }
        for (int32_t i = 0; i < m->vertex_count; i++) {
            m->vertex_colors[i].r = 1.0f;
            m->vertex_colors[i].g = 1.0f;
            m->vertex_colors[i].b = 1.0f;
            m->vertex_colors[i].a = 1.0f;
        }
    }

    for (int32_t i = 0; i < n; i++) {
        int32_t idx;
        xfile_rgba color;
        if (!eat_int32(p, &idx) || !expect(p, T_SEM, ";")) return 0;
        if (!read_rgba(p, &color)) return 0;
        if (m->vertex_colors && idx >= 0 && idx < m->vertex_count) {
            m->vertex_colors[idx] = color;
        }
        /* drain any trailing SEMIs (the second ; of ;; styles) */
        while (peek(p)->kind == T_SEM) advance(p);
        /* optional inter-item COMMA */
        if (peek(p)->kind == T_COM) advance(p);
    }
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_IDENT) {
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (peek(p)->kind == T_LBR) {
                advance(p); skip_block_body(p);
                if (!expect(p, T_RBR, "}")) return 0;
            }
        } else advance(p);
    }
    return 1;
}

static int parse_mesh_material_list(P *p, xfile_mesh *m,
                                    xfile_material **gmats, int32_t *ngmats, size_t *gmats_cap,
                                    size_t *texcap)
{
    skip_optional_uuid(p);
    int32_t nmat, nfi;
    if (!eat_int32(p, &nmat) || !expect(p, T_SEM, ";")) return 0;
    if (!eat_int32(p, &nfi)  || !expect(p, T_SEM, ";")) return 0;
    m->material_count       = nmat;
    m->face_material_count  = nfi;

    /* docs/formats/xfile.md "quirk 2": array terminator variance. Read N
     * values; each is followed by EITHER ; OR ,. After the last, an
     * optional second ;. */
    if (nfi > 0) {
        m->face_material_indexes = (int32_t *)calloc((size_t)nfi, sizeof *m->face_material_indexes);
        if (!m->face_material_indexes) { set_error(p->out, 0, "oom fmi"); return 0; }
        for (int32_t i = 0; i < nfi; i++) {
            if (!eat_int32(p, &m->face_material_indexes[i])) return 0;
            const xtok *sep = advance(p);
            if (sep->kind != T_SEM && sep->kind != T_COM) {
                set_error(p->out, sep->line, "expected ; or , in face_material_indexes");
                return 0;
            }
        }
        if (peek(p)->kind == T_SEM) advance(p);
    } else {
        advance(p);  /* at least one terminator */
        if (peek(p)->kind == T_SEM) advance(p);
    }

    /* Loop over reference blocks (`{Name}`) and inline Materials. */
    size_t refs_cap = 0, inl_cap = 0;
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_LBR) {
            /* reference block — concat all tokens to a name (handles
             * hyphen-stitch quirk #4 since the - drops out and the IDENTs
             * concatenate naturally). */
            advance(p);
            char namebuf[XFILE_NAME_MAX];
            size_t used = 0;
            namebuf[0] = '\0';
            while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
                const xtok *tt = advance(p);
                if (tt->kind == T_IDENT) {
                    size_t add = tt->slen;
                    if (used + add >= sizeof namebuf) add = sizeof namebuf - 1 - used;
                    memcpy(namebuf + used, tt->str, add);
                    used += add;
                    namebuf[used] = '\0';
                }
            }
            if (!expect(p, T_RBR, "}")) return 0;

            if (!grow_array((void **)&m->material_refs, &refs_cap,
                            (size_t)m->material_ref_count + 1, sizeof *m->material_refs))
                { set_error(p->out, 0, "oom mat refs"); return 0; }
            strncpy(m->material_refs[m->material_ref_count], namebuf, XFILE_NAME_MAX - 1);
            m->material_refs[m->material_ref_count][XFILE_NAME_MAX - 1] = '\0';
            m->material_ref_count++;

        } else if (t->kind == T_IDENT
                   && t->slen == strlen("Material")
                   && memcmp(t->str, "Material", t->slen) == 0) {
            advance(p);
            char iname[XFILE_NAME_MAX] = {0};
            read_optional_instance_name(p, iname, sizeof iname);
            skip_optional_uuid(p);
            if (!expect(p, T_LBR, "{")) return 0;

            if (!grow_array((void **)&m->inline_materials, &inl_cap,
                            (size_t)m->inline_material_count + 1, sizeof *m->inline_materials))
                { set_error(p->out, 0, "oom inl mats"); return 0; }
            xfile_material *mat = &m->inline_materials[m->inline_material_count];
            memset(mat, 0, sizeof *mat);
            strncpy(mat->name, iname, XFILE_NAME_MAX - 1);
            if (!parse_material_body(p, mat)) return 0;
            if (!expect(p, T_RBR, "}")) return 0;
            m->inline_material_count++;

            record_texture(p->out, mat->texture, texcap);

            /* named inline materials are also added to the global pool */
            if (iname[0]) {
                if (!grow_array((void **)gmats, gmats_cap,
                                (size_t)(*ngmats) + 1, sizeof **gmats))
                    { set_error(p->out, 0, "oom gmats"); return 0; }
                memcpy(&(*gmats)[*ngmats], mat, sizeof *mat);
                (*ngmats)++;
            }
        } else if (t->kind == T_IDENT) {
            /* unknown nested */
            advance(p);
            char ignored[XFILE_NAME_MAX];
            read_optional_instance_name(p, ignored, sizeof ignored);
            skip_optional_uuid(p);
            if (peek(p)->kind == T_LBR) {
                advance(p); skip_block_body(p);
                if (!expect(p, T_RBR, "}")) return 0;
            }
        } else {
            advance(p);
        }
    }
    return 1;
}

/* SkinWeights { "bone"; n; idx,…; w,…; offset16;; } — the caller consumed LBR */
static int parse_skin_weights(P *p, xfile_mesh *m)
{
    skip_optional_uuid(p);
    xfile_skin sk;
    memset(&sk, 0, sizeof sk);
    const xtok *t = advance(p);
    if (t->kind != T_STR) { set_error(p->out, t->line, "SkinWeights: expected bone name"); return 0; }
    size_t n = t->slen < XFILE_NAME_MAX - 1 ? t->slen : XFILE_NAME_MAX - 1;
    memcpy(sk.bone, t->str, n);
    if (!expect(p, T_SEM, ";")) return 0;
    if (!eat_int32(p, &sk.n) || !expect(p, T_SEM, ";")) return 0;
    if (sk.n < 0) { set_error(p->out, 0, "SkinWeights: bad count"); return 0; }
    if (sk.n > 0) {
        sk.idx = (int32_t *)calloc((size_t)sk.n, sizeof *sk.idx);
        sk.w = (float *)calloc((size_t)sk.n, sizeof *sk.w);
        if (!sk.idx || !sk.w) { free(sk.idx); free(sk.w); set_error(p->out, 0, "oom skin"); return 0; }
        for (int32_t i = 0; i < sk.n; i++) {
            if (!eat_int32(p, &sk.idx[i])) goto fail;
            if (!expect(p, i < sk.n - 1 ? T_COM : T_SEM, i < sk.n - 1 ? "," : ";")) goto fail;
        }
        for (int32_t i = 0; i < sk.n; i++) {
            double v;
            if (!eat_number(p, &v)) goto fail;
            sk.w[i] = (float)v;
            if (!expect(p, i < sk.n - 1 ? T_COM : T_SEM, i < sk.n - 1 ? "," : ";")) goto fail;
        }
    }
    if (!read_matrix16(p, sk.offset)) goto fail;
    {
        xfile_skin *ns = (xfile_skin *)realloc(m->skins, (size_t)(m->skin_count + 1) * sizeof *ns);
        if (!ns) goto fail;
        m->skins = ns;
        m->skins[m->skin_count++] = sk;
    }
    return 1;
fail:
    free(sk.idx);
    free(sk.w);
    return 0;
}

static int parse_mesh_body(P *p, const char *name, const char *frame_path,
                           xfile_mesh **out_meshes, int32_t *out_n, size_t *out_cap,
                           xfile_material **gmats, int32_t *ngmats, size_t *gmats_cap,
                           size_t *texcap)
{
    skip_optional_uuid(p);

    if (!grow_array((void **)out_meshes, out_cap, (size_t)(*out_n) + 1, sizeof **out_meshes))
        { set_error(p->out, 0, "oom meshes"); return 0; }
    xfile_mesh *m = &(*out_meshes)[*out_n];
    memset(m, 0, sizeof *m);
    if (name) strncpy(m->name, name, XFILE_NAME_MAX - 1);
    if (frame_path) strncpy(m->frame_path, frame_path, sizeof m->frame_path - 1);
    (*out_n)++;

    int32_t nv;
    if (!eat_int32(p, &nv) || !expect(p, T_SEM, ";")) return 0;
    m->vertex_count = nv;
    if (nv > 0) {
        m->vertices = (xfile_vec3 *)calloc((size_t)nv, sizeof *m->vertices);
        if (!m->vertices) { set_error(p->out, 0, "oom verts"); return 0; }
        for (int32_t i = 0; i < nv; i++) {
            if (!read_vec3(p, &m->vertices[i])) return 0;
            if (i < nv - 1) {
                if (!expect(p, T_COM, ",")) return 0;
            } else {
                if (!expect(p, T_SEM, ";")) return 0;
            }
        }
    }

    int32_t nf;
    if (!eat_int32(p, &nf) || !expect(p, T_SEM, ";")) return 0;
    m->face_count = nf;
    if (nf > 0) {
        m->faces = (xfile_face *)calloc((size_t)nf, sizeof *m->faces);
        if (!m->faces) { set_error(p->out, 0, "oom faces"); return 0; }
        for (int32_t i = 0; i < nf; i++) {
            if (!read_mesh_face(p, &m->faces[i])) return 0;
            if (i < nf - 1) {
                if (!expect(p, T_COM, ",")) return 0;
            } else {
                if (!expect(p, T_SEM, ";")) return 0;
            }
        }
    }

    /* nested templates */
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind != T_IDENT) { advance(p); continue; }

        const char *tname = t->str;
        size_t tlen = t->slen;
        advance(p);
        char iname[XFILE_NAME_MAX] = {0};
        read_optional_instance_name(p, iname, sizeof iname);
        skip_optional_uuid(p);
        if (peek(p)->kind != T_LBR) {
            /* declaration without body — odd, skip */
            continue;
        }
        advance(p);  /* consume LBR */

        #define IS(tag) (tlen == strlen(tag) && memcmp(tname, tag, tlen) == 0)
        if (IS("MeshNormals")) {
            if (!parse_mesh_normals(p, m)) return 0;
        } else if (IS("MeshTextureCoords")) {
            if (!parse_mesh_texture_coords(p, m)) return 0;
        } else if (IS("MeshMaterialList")) {
            if (!parse_mesh_material_list(p, m, gmats, ngmats, gmats_cap, texcap)) return 0;
        } else if (IS("MeshVertexColors")) {
            if (!parse_mesh_vertex_colors(p, m)) return 0;
        } else if (IS("SkinWeights")) {
            if (!parse_skin_weights(p, m)) return 0;
        } else {
            skip_block_body(p);
        }
        #undef IS
        if (!expect(p, T_RBR, "}")) return 0;
    }
    return 1;
}

static int parse_frame_body(P *p, const char *frame_name, const char *parent_path,
                            xfile_mesh **meshes, int32_t *nmeshes, size_t *meshes_cap,
                            xfile_frame **frames, int32_t *nframes, size_t *frames_cap,
                            xfile_material **gmats, int32_t *ngmats, size_t *gmats_cap,
                            size_t *texcap)
{
    skip_optional_uuid(p);

    if (!grow_array((void **)frames, frames_cap, (size_t)(*nframes) + 1, sizeof **frames))
        { set_error(p->out, 0, "oom frames"); return 0; }
    xfile_frame *fr = &(*frames)[*nframes];
    memset(fr, 0, sizeof *fr);
    strncpy(fr->name, frame_name, XFILE_NAME_MAX - 1);
    /* identity transform */
    for (int i = 0; i < 16; i++) fr->transform[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    int32_t my_idx = *nframes;
    (*nframes)++;

    /* Build child path: parent_path + "/" + frame_name. */
    char child_path[256];
    if (parent_path && parent_path[0]) {
        snprintf(child_path, sizeof child_path, "%s/%s", parent_path, frame_name);
    } else {
        snprintf(child_path, sizeof child_path, "%s", frame_name);
    }

    int32_t local_child_count = 0;
    int32_t local_mesh_count  = 0;
    size_t  children_cap = 0;

    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind != T_IDENT) { advance(p); continue; }

        const char *tname = t->str;
        size_t tlen = t->slen;
        advance(p);
        char iname[XFILE_NAME_MAX] = {0};
        read_optional_instance_name(p, iname, sizeof iname);
        skip_optional_uuid(p);
        if (peek(p)->kind != T_LBR) continue;
        advance(p);

        #define IS(tag) (tlen == strlen(tag) && memcmp(tname, tag, tlen) == 0)
        if (IS("FrameTransformMatrix")) {
            skip_optional_uuid(p);
            if (!read_matrix16(p, (*frames)[my_idx].transform)) return 0;
            (*frames)[my_idx].has_transform = 1;
            /* drain stray */
            while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) advance(p);
        } else if (IS("Frame")) {
            /* recurse */
            if (!grow_array((void **)&(*frames)[my_idx].children_names, &children_cap,
                            (size_t)local_child_count + 1,
                            sizeof *(*frames)[my_idx].children_names))
                { set_error(p->out, 0, "oom kids"); return 0; }
            strncpy((*frames)[my_idx].children_names[local_child_count], iname,
                    XFILE_NAME_MAX - 1);
            (*frames)[my_idx].children_names[local_child_count][XFILE_NAME_MAX - 1] = '\0';
            local_child_count++;
            if (!parse_frame_body(p, iname, child_path,
                                  meshes, nmeshes, meshes_cap,
                                  frames, nframes, frames_cap,
                                  gmats, ngmats, gmats_cap, texcap)) return 0;
        } else if (IS("Mesh")) {
            if (!parse_mesh_body(p, iname, child_path,
                                 meshes, nmeshes, meshes_cap,
                                 gmats, ngmats, gmats_cap, texcap)) return 0;
            local_mesh_count++;
        } else {
            skip_block_body(p);
        }
        #undef IS
        if (!expect(p, T_RBR, "}")) return 0;
    }
    (*frames)[my_idx].child_count = local_child_count;
    (*frames)[my_idx].mesh_count  = local_mesh_count;
    return 1;
}

/* ───── Top-level driver ──────────────────────────────────────────────── */

static int parse_header(xfile_t *x, const char *data, size_t len)
{
    if (len < 16) {
        snprintf(x->error, sizeof x->error, "%.80s: file too short for xof header",
                 x->path[0] ? x->path : "<mem>");
        return 0;
    }
    if (memcmp(data, "xof ", 4) != 0) {
        snprintf(x->error, sizeof x->error, "%.80s: not a .x file (bad magic)",
                 x->path[0] ? x->path : "<mem>");
        return 0;
    }
    memcpy(x->header_version,  data + 4, 4); x->header_version[4]  = '\0';
    memcpy(x->header_encoding, data + 8, 3); x->header_encoding[3] = '\0';
    char fs[5] = {data[12], data[13], data[14], data[15], '\0'};
    x->header_float_size = (int)strtol(fs, NULL, 10);
    if (memcmp(x->header_encoding, "txt", 3) != 0) {
        snprintf(x->error, sizeof x->error,
                 "%.80s: only txt-encoded .x supported (got %.3s)",
                 x->path[0] ? x->path : "<mem>", x->header_encoding);
        return 0;
    }
    return 1;
}

/* xfile_parse has no use for AnimationSet blocks, but in the big boss models
 * they are nearly the whole file: their tokens needed one 25 MB block, which
 * the Vita often could not give, and the boss was then invisible.  Overwrite
 * the inside of each block with spaces (newlines stay, for line numbers).
 * A block without an end is left alone, so its error stays the same. */
static void blank_animation_sets(char *src, size_t len)
{
    static const char tag[] = "AnimationSet";
    const size_t tl = sizeof tag - 1;
    size_t i = 0;
    while (i < len) {
        if (src[i] == '"') {
            for (i++; i < len && src[i] != '"'; i++) {}
            i++;
            continue;
        }
        if (!is_ident_start((unsigned char)src[i])) { i++; continue; }
        size_t j = i + 1;
        while (j < len && is_ident_cont((unsigned char)src[j])) j++;
        const int hit = j - i == tl && memcmp(src + i, tag, tl) == 0;
        i = j;
        if (!hit) continue;
        /* an optional name, then the block */
        while (j < len && src[j] != '{' && src[j] != '}' && src[j] != ';' &&
               src[j] != ',' && src[j] != '"' && src[j] != '<') j++;
        if (j >= len || src[j] != '{') continue;
        const size_t from = j + 1;
        int depth = 1;
        for (j = from; j < len; j++) {
            if (src[j] == '"') {
                for (j++; j < len && src[j] != '"'; j++) {}
            } else if (src[j] == '{') {
                depth++;
            } else if (src[j] == '}' && --depth == 0) {
                break;
            }
        }
        if (depth != 0 || j >= len) return;
        for (size_t k = from; k < j; k++)
            if (src[k] != '\n') src[k] = ' ';
        i = j;
    }
}

xfile_t *xfile_parse(const char *data, size_t len, const char *path_for_errors)
{
    xfile_t *x = (xfile_t *)calloc(1, sizeof *x);
    if (!x) return NULL;
    if (path_for_errors) {
        strncpy(x->path, path_for_errors, sizeof x->path - 1);
    }
    x->size_bytes = len;

    if (!parse_header(x, data, len)) return x;

    /* Stripped working copy of the source. Stays alive for the whole
     * parse since tokens hold pointers into it. We free it before
     * returning, after copying out everything the parser needs (names
     * land in xfile_t buffers via copy_str). */
    char *work = (char *)malloc(len);
    if (!work) { snprintf(x->error, sizeof x->error, "oom"); return x; }
    memcpy(work, data, len);
    strip_comments(work, len);
    blank_animation_sets(work, len);

    xtok  *toks = NULL;
    size_t ntoks = 0;
    if (tokenize(work, len, &toks, &ntoks, x) < 0) {
        if (!x->error[0]) snprintf(x->error, sizeof x->error, "oom in tokenize");
        free(work);
        return x;
    }

    P p = { .out = x, .toks = toks, .ntoks = ntoks, .pos = 0 };

    /* Skip header tokens. They tokenize as IDENT 'xof', INT 0303,
     * IDENT 'txt', INT 0032 with no following LBR — handled by the
     * stray-IDENT path in the top loop. */

    /* Dynamic accumulators. */
    size_t meshes_cap = 0, frames_cap = 0, gmats_cap = 0, texcap = 0;

    while (peek(&p)->kind != T_EOF) {
        const xtok *t = peek(&p);

        if (t->kind == T_SEM || t->kind == T_COM || t->kind == T_UID
            || t->kind == T_INT || t->kind == T_FLT || t->kind == T_STR) {
            advance(&p);
            continue;
        }
        if (t->kind != T_IDENT) { advance(&p); continue; }

        const char *tname = t->str;
        size_t tlen = t->slen;
        advance(&p);

        /* template { ... } — type declaration; skip */
        if (tlen == strlen("template") && memcmp(tname, "template", tlen) == 0) {
            /* template Name <UUID> { ... } */
            if (peek(&p)->kind == T_IDENT) advance(&p);
            skip_optional_uuid(&p);
            if (peek(&p)->kind == T_LBR) {
                advance(&p);
                skip_block_body(&p);
                if (!expect(&p, T_RBR, "}")) goto done;
            }
            continue;
        }

        /* instance */
        char iname[XFILE_NAME_MAX] = {0};
        read_optional_instance_name(&p, iname, sizeof iname);
        skip_optional_uuid(&p);
        if (peek(&p)->kind != T_LBR) {
            /* stray identifier (e.g. xof header line tokens) — fine */
            continue;
        }
        advance(&p);  /* consume LBR */

        #define IS(tag) (tlen == strlen(tag) && memcmp(tname, tag, tlen) == 0)
        if (IS("Material")) {
            if (!grow_array((void **)&x->global_materials, &gmats_cap,
                            (size_t)x->global_material_count + 1, sizeof *x->global_materials))
                { set_error(x, 0, "oom gmats"); break; }
            xfile_material *mat = &x->global_materials[x->global_material_count];
            memset(mat, 0, sizeof *mat);
            strncpy(mat->name, iname, XFILE_NAME_MAX - 1);
            if (!parse_material_body(&p, mat)) goto done;
            x->global_material_count++;
            record_texture(x, mat->texture, &texcap);
        } else if (IS("Frame")) {
            if (!parse_frame_body(&p, iname, "",
                                  &x->meshes, &x->mesh_count, &meshes_cap,
                                  &x->frames, &x->frame_count, &frames_cap,
                                  &x->global_materials, &x->global_material_count, &gmats_cap,
                                  &texcap)) goto done;
        } else if (IS("Mesh")) {
            if (!parse_mesh_body(&p, iname, "",
                                 &x->meshes, &x->mesh_count, &meshes_cap,
                                 &x->global_materials, &x->global_material_count, &gmats_cap,
                                 &texcap)) goto done;
        } else if (IS("Header")) {
            skip_block_body(&p);
        } else {
            skip_block_body(&p);
        }
        #undef IS
        if (!expect(&p, T_RBR, "}")) break;
    }

done:
    /* Now we still need to record textures pulled in by global Materials
     * that came BEFORE we knew about the texture buffer growth helper —
     * but record_texture is called at material parse time, so we're
     * already correct. Same for inline materials inside MeshMaterialList. */

    free(toks);
    free(work);
    return x;
}

void xfile_free(xfile_t *x)
{
    if (!x) return;
    for (int32_t i = 0; i < x->mesh_count; i++) {
        xfile_mesh *m = &x->meshes[i];
        free(m->vertices);
        free(m->faces);
        free(m->normals);
        free(m->face_normals);
        free(m->uvs);
        free(m->vertex_colors);
        free(m->face_material_indexes);
        free(m->material_refs);
        free(m->inline_materials);
        for (int32_t k = 0; k < m->skin_count; k++) { free(m->skins[k].idx); free(m->skins[k].w); }
        free(m->skins);
    }
    free(x->meshes);
    for (int32_t i = 0; i < x->frame_count; i++) {
        free(x->frames[i].children_names);
    }
    free(x->frames);
    free(x->global_materials);
    free(x->textures);
    free(x);
}

/* ───── The SkinnedMesh frame tree (FUN_00402551's loader) ─────────────────
 * The DX8 SDK SkinnedMesh sample's loader, as retail links it: every Frame /
 * AnimationSet / Animation becomes an SFrame (FUN_004013c2: matRot, matTrans,
 * matRotOrig identity), added to its parent as the SECOND child (a new child
 * goes after the first); each Animation is pushed on the front of the
 * hierarchy's animation list.  FrameTransformMatrix sets the owning frame's
 * matRot and matRotOrig.  Meshes are not needed here (the anchor pass reads
 * the frames only); retail loads them in the same pass. */

static xfile_sframe *sframe_new(void)
{
    xfile_sframe *f = (xfile_sframe *)calloc(1, sizeof *f);
    if (!f) return NULL;
    for (int i = 0; i < 16; i++) {
        const float v = (i % 5 == 0) ? 1.0f : 0.0f;
        f->rot[i] = f->trans[i] = f->rot_orig[i] = v;
    }
    return f;
}

#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
static float *precompute_track(const void *keys, size_t stride, uint32_t n, uint8_t *mono)
{
    *mono = 1;
    if (n == 0 || n > UINT32_MAX / sizeof(float)) return NULL;
    float *ft = (float *)malloc((size_t)n * sizeof *ft);
    if (!ft) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t tv;
        memcpy(&tv, (const uint8_t *)keys + (size_t)i * stride, sizeof tv);
        ft[i] = spill32((long double)tv);
        if (i && ft[i] < ft[i - 1]) *mono = 0;
    }
    return ft;
}

static void sframe_precompute(xfile_sframe *f)
{
    if (f->scale && !f->scale_ft)
        f->scale_ft = precompute_track(f->scale, sizeof *f->scale, f->nscale, &f->scale_mono);
    if (f->rotk && !f->rotk_ft)
        f->rotk_ft = precompute_track(f->rotk, sizeof *f->rotk, f->nrot, &f->rotk_mono);
    if (f->pos && !f->pos_ft)
        f->pos_ft = precompute_track(f->pos, sizeof *f->pos, f->npos, &f->pos_mono);
    if (f->matk && !f->matk_ft)
        f->matk_ft = precompute_track(f->matk, sizeof *f->matk, f->nmat, &f->matk_mono);
}
#endif

static void sframe_add(xfile_sframe *parent, xfile_sframe *f)
{
    if (parent->child) {
        f->sibling = parent->child->sibling;
        parent->child->sibling = f;
    } else {
        parent->child = f;
    }
}

/* FUN_0040205c: own name, then the child subtree, then the sibling subtree */
xfile_sframe *xfile_find_frame(xfile_sframe *f, const char *name)
{
    if (!f) return NULL;
    if (f->name && strcmp(f->name, name) == 0) return f;
    xfile_sframe *r = xfile_find_frame(f->child, name);
    if (r) return r;
    return xfile_find_frame(f->sibling, name);
}

static char *dup_name(const char *s)
{
    if (!s || !s[0]) return NULL;           /* GetName size 0: the name stays NULL */
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

#if !defined(VITA_ANCHOR_PRELOAD) || !VITA_ANCHOR_PRELOAD
/* the next number in a data block, separators skipped */
static int hier_num(P *p, double *out)
{
    for (;;) {
        const xtok *t = peek(p);
        if (t->kind == T_SEM || t->kind == T_COM) { advance(p); continue; }
        if (t->kind == T_INT) { advance(p); *out = (double)t->ival; return 1; }
        if (t->kind == T_FLT) { advance(p); *out = t->fval; return 1; }
        set_error(p->out, t->line, "expected number");
        return 0;
    }
}

/* a data object's header after its type: the instance name (IDENT runs; a
 * '-' before a digit tokenizes as a number — "Anim-1" — so number fragments
 * are skipped too), an optional UUID, then its LBR (consumed: returns 1) */
static int hier_obj_header(P *p, char *iname, size_t n)
{
    size_t used = 0;
    iname[0] = '\0';
    for (;;) {
        const xtok *t = peek(p);
        if (t->kind == T_IDENT) {
            size_t k = t->slen;
            if (used + k >= n) k = n - 1 - used;
            memcpy(iname + used, t->str, k);
            used += k;
            iname[used] = '\0';
            advance(p);
            continue;
        }
        if (t->kind == T_INT || t->kind == T_FLT || t->kind == T_UID) { advance(p); continue; }
        break;
    }
    if (peek(p)->kind != T_LBR) return 0;
    advance(p);
    return 1;
}


static int hier_load(P *p, xfile_hier *h, xfile_sframe *cur, const char *tname, size_t tlen,
                     const char *iname);

/* a data block's children (its LBR consumed), up to its RBR (left in place):
 * each child data object → `each`; references `{ name }` → `ref` */
typedef int (*hier_child_fn)(P *p, xfile_hier *h, xfile_sframe *f, const char *tname, size_t tlen,
                             const char *iname);
typedef int (*hier_ref_fn)(P *p, xfile_hier *h, xfile_sframe *f, const char *name);

static int hier_children(P *p, xfile_hier *h, xfile_sframe *f, hier_child_fn each, hier_ref_fn ref)
{
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) {
        const xtok *t = peek(p);
        if (t->kind == T_LBR) {             /* a reference { name [<uuid>] } */
            advance(p);
            char rname[XFILE_NAME_MAX] = {0};
            read_optional_instance_name(p, rname, sizeof rname);
            if (peek(p)->kind == T_IDENT) {     /* `{ name }`: the name ends at RBR */
                const xtok *n = advance(p);
                size_t k = n->slen < sizeof rname - 1 ? n->slen : sizeof rname - 1;
                memcpy(rname, n->str, k);
                rname[k] = '\0';
            }
            skip_optional_uuid(p);
            while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) advance(p);
            if (!expect(p, T_RBR, "}")) return 0;
            if (ref && !ref(p, h, f, rname)) return 0;
            continue;
        }
        if (t->kind != T_IDENT) { advance(p); continue; }
        const char *tname = t->str;
        const size_t tlen = t->slen;
        advance(p);
        char iname[XFILE_NAME_MAX];
        if (!hier_obj_header(p, iname, sizeof iname)) continue;
        if (each) {
            if (!each(p, h, f, tname, tlen, iname)) return 0;
        } else {
            skip_block_body(p);
        }
        if (!expect(p, T_RBR, "}")) return 0;
    }
    return 1;
}

#define HIS(tag) (tlen == strlen(tag) && memcmp(tname, tag, tlen) == 0)

/* FUN_00402f9a's reference: the animated frame, found from the root */
static int anim_ref(P *p, xfile_hier *h, xfile_sframe *f, const char *name)
{
    if (f->to_animate) { set_error(p->out, 0, "animation: second frame reference"); return 0; }
    f->to_animate = xfile_find_frame(h->root, name);
    if (!f->to_animate) { set_error(p->out, 0, "animation: no frame %s", name); return 0; }
    return 1;
}

/* FUN_00402f9a's data children: a Frame (loaded under the animation frame),
 * AnimationOptions (ignored), AnimationKey (rotation 0 / scale 1 / position
 * 2 / matrix 4; a second key block of a kind, or another kind, fails) */
static int anim_child(P *p, xfile_hier *h, xfile_sframe *f, const char *tname, size_t tlen,
                      const char *iname)
{
    if (HIS("Frame")) return hier_load(p, h, f, tname, tlen, iname);
    if (!HIS("AnimationKey")) { skip_block_body(p); return 1; }
    double v;
    if (!hier_num(p, &v)) return 0;
    const int type = (int)v;
    if (!hier_num(p, &v)) return 0;
    const uint32_t n = (uint32_t)v;
    if ((type == 0 && f->rotk) || (type == 1 && f->scale) || (type == 2 && f->pos) ||
        (type == 4 && f->matk) || (type != 0 && type != 1 && type != 2 && type != 4)) {
        set_error(p->out, 0, "AnimationKey: kind %d", type);
        return 0;
    }
    if (type == 0) f->rotk = (xfile_keyq *)calloc(n ? n : 1, sizeof *f->rotk);
    else if (type == 4) f->matk = (xfile_keym *)calloc(n ? n : 1, sizeof *f->matk);
    else if (type == 1) f->scale = (xfile_key3 *)calloc(n ? n : 1, sizeof *f->scale);
    else f->pos = (xfile_key3 *)calloc(n ? n : 1, sizeof *f->pos);
    for (uint32_t k = 0; k < n; k++) {
        double tv, nv;
        if (!hier_num(p, &tv) || !hier_num(p, &nv)) return 0;
        float vals[16] = {0};
        const int nvals = (int)nv;
        for (int j = 0; j < nvals; j++) {
            if (!hier_num(p, &v)) return 0;
            if (j < 16) vals[j] = (float)v;
        }
        const uint32_t t = (uint32_t)(int64_t)tv;
        if (type == 0) {                    /* file w, x, y, z → x, y, z, w */
            f->rotk[k].t = t;
            f->rotk[k].q[0] = vals[1]; f->rotk[k].q[1] = vals[2];
            f->rotk[k].q[2] = vals[3]; f->rotk[k].q[3] = vals[0];
        } else if (type == 4) {
            f->matk[k].t = t;
            memcpy(f->matk[k].m, vals, sizeof f->matk[k].m);
        } else {
            xfile_key3 *kk = type == 1 ? &f->scale[k] : &f->pos[k];
            kk->t = t;
            kk->v[0] = vals[0]; kk->v[1] = vals[1]; kk->v[2] = vals[2];
        }
    }
    if (type == 0) f->nrot = n;
    else if (type == 4) f->nmat = n;
    else if (type == 1) f->nscale = n;
    else f->npos = n;
#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
    sframe_precompute(f);
#endif
    while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) advance(p);
    return 1;
}

/* FUN_00402e1b's children: only Animation data objects load */
static int animset_child(P *p, xfile_hier *h, xfile_sframe *f, const char *tname, size_t tlen,
                         const char *iname)
{
    if (HIS("Animation")) return hier_load(p, h, f, tname, tlen, iname);
    skip_block_body(p);
    return 1;
}

static int frame_child(P *p, xfile_hier *h, xfile_sframe *f, const char *tname, size_t tlen,
                       const char *iname)
{
    return hier_load(p, h, f, tname, tlen, iname);
}

/* FUN_0040284f: one data object (its LBR consumed) under frame `cur` */
static int hier_load(P *p, xfile_hier *h, xfile_sframe *cur, const char *tname, size_t tlen,
                     const char *iname)
{
    if (HIS("FrameTransformMatrix")) {
        float m[16];
        if (!read_matrix16(p, m)) return 0;
        memcpy(cur->rot, m, sizeof m);
        memcpy(cur->rot_orig, m, sizeof m);
        while (peek(p)->kind != T_RBR && peek(p)->kind != T_EOF) advance(p);
        return 1;
    }
    if (HIS("Frame") || HIS("AnimationSet") || HIS("Animation")) {
        xfile_sframe *f = sframe_new();
        if (!f) { set_error(p->out, 0, "oom"); return 0; }
        sframe_add(cur, f);
        if (HIS("Frame")) {
            f->name = dup_name(iname);
            return hier_children(p, h, f, frame_child, NULL);
        }
        f->is_anim = 1;
        if (HIS("AnimationSet")) {
            f->name = dup_name(iname);
            return hier_children(p, h, f, animset_child, NULL);
        }
        f->anim_next = h->anim_head;        /* FUN_00402f9a: pushed on the front */
        h->anim_head = f;
        return hier_children(p, h, f, anim_child, anim_ref);
    }
    if (HIS("Mesh")) {                      /* its frame: the container's draw matrix */
        if (h->nmesh == h->mesh_cap) {
            const int32_t cap = h->mesh_cap ? 2 * h->mesh_cap : 16;
            xfile_sframe **nf = (xfile_sframe **)realloc(h->mesh_frame, (size_t)cap * sizeof *nf);
            if (!nf) { set_error(p->out, 0, "oom"); return 0; }
            h->mesh_frame = nf;
            h->mesh_cap = cap;
        }
        h->mesh_frame[h->nmesh++] = cur;
    }
    skip_block_body(p);                     /* Mesh, Header, … */
    return 1;
}
#undef HIS
#endif /* !VITA_ANCHOR_PRELOAD */


static void sframe_free(xfile_sframe *f)
{
    while (f) {
        xfile_sframe *next = f->sibling;
        sframe_free(f->child);
        free(f->pos); free(f->rotk); free(f->scale); free(f->matk); free(f->name);
#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
        free(f->pos_ft); free(f->rotk_ft); free(f->scale_ft); free(f->matk_ft);
#endif
        free(f);
        f = next;
    }
}

void xfile_hier_free(xfile_hier *h)
{
    if (!h) return;
    sframe_free(h->root);
    free(h->mesh_frame);
#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
    free(h->anchor_priv);
#endif
    free(h);
}

#if defined(VITA_ANCHOR_PRELOAD) && VITA_ANCHOR_PRELOAD
/* ───── Fast streaming hierarchy parser (VITA_ANCHOR_PRELOAD) ─────────────
 * Same token rules and parse tree as the token-array parser above, but reads
 * tokens on demand without a multi-megabyte token array, converts common
 * decimal numbers without libc strtod/strtoll (falling back to the exact old
 * copy+libc path when the fast path cannot prove the same result), and skips
 * non-hierarchy bodies without tokenizing their numbers. */

typedef struct {
    int       kind;
    const char *start;
    size_t    len;
} ftok;

typedef struct {
    const char *cur;
    const char *end;
    ftok        tok;
    xfile_t    *err;
} flexer;

static int ft_isalpha(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
static int ft_isdigit(unsigned char c) { return c >= '0' && c <= '9'; }
static int ft_isalnum(unsigned char c) { return ft_isalpha(c) || ft_isdigit(c); }

static size_t ft_match_number(const char *p, size_t n, int *is_float)
{
    size_t i = 0;
    int saw_digit = 0, has_dot = 0, has_exp = 0;
    if (i < n && (p[i] == '+' || p[i] == '-')) i++;
    while (i < n && ft_isdigit((unsigned char)p[i])) { i++; saw_digit = 1; }
    if (i < n && p[i] == '.') {
        has_dot = 1; i++;
        while (i < n && ft_isdigit((unsigned char)p[i])) { i++; saw_digit = 1; }
    }
    if (saw_digit && i < n && (p[i] == 'e' || p[i] == 'E')) {
        size_t j = i + 1;
        if (j < n && (p[j] == '+' || p[j] == '-')) j++;
        if (j < n && ft_isdigit((unsigned char)p[j])) {
            has_exp = 1;
            i = j;
            while (i < n && ft_isdigit((unsigned char)p[i])) i++;
        }
    }
    if (!saw_digit) return 0;
    *is_float = (has_dot || has_exp) ? 1 : 0;
    return i;
}

static inline int ft_ws(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void ft_next(flexer *lx)
{
    const char *p = lx->cur, *end = lx->end;
    for (;;) {
        while (p < end && ft_ws((unsigned char)*p)) p++;
        if (p >= end) {
            lx->cur = end;
            lx->tok.kind = T_EOF;
            lx->tok.start = end;
            lx->tok.len = 0;
            return;
        }
        const char *start = p;
        unsigned char c = (unsigned char)*p;
        switch (c) {
        case '<': {
            const char *q = p + 1;
            while (q < end && *q != '>') q++;
            if (q >= end) {
                set_error(lx->err, 0, "unterminated UUID");
                lx->cur = end;
                lx->tok.kind = T_EOF;
                lx->tok.start = end;
                lx->tok.len = 0;
                return;
            }
            p = q + 1;
            lx->tok.kind = T_UID;
            lx->tok.start = start;
            lx->tok.len = (size_t)(p - start);
            lx->cur = p;
            return;
        }
        case '"': {
            const char *q = p + 1;
            while (q < end && *q != '"') q++;
            if (q >= end) {
                set_error(lx->err, 0, "unterminated string");
                lx->cur = end;
                lx->tok.kind = T_EOF;
                lx->tok.start = end;
                lx->tok.len = 0;
                return;
            }
            p = q + 1;
            lx->tok.kind = T_STR;
            lx->tok.start = start;
            lx->tok.len = (size_t)(p - start);
            lx->cur = p;
            return;
        }
        case '{': lx->tok.kind = T_LBR; lx->tok.start = start; lx->tok.len = 1; lx->cur = p + 1; return;
        case '}': lx->tok.kind = T_RBR; lx->tok.start = start; lx->tok.len = 1; lx->cur = p + 1; return;
        case ';': lx->tok.kind = T_SEM; lx->tok.start = start; lx->tok.len = 1; lx->cur = p + 1; return;
        case ',': lx->tok.kind = T_COM; lx->tok.start = start; lx->tok.len = 1; lx->cur = p + 1; return;
        default: break;
        }

        int is_float = 0;
        size_t take = ft_match_number(p, (size_t)(end - p), &is_float);
        if (take > 0) {
            lx->tok.kind = is_float ? T_FLT : T_INT;
            lx->tok.start = start;
            lx->tok.len = take;
            lx->cur = p + take;
            return;
        }
        if (ft_isalpha(c) || c == '_') {
            const char *q = p + 1;
            while (q < end && (ft_isalnum((unsigned char)*q) || *q == '_')) q++;
            lx->tok.kind = T_IDENT;
            lx->tok.start = start;
            lx->tok.len = (size_t)(q - start);
            lx->cur = q;
            return;
        }
        /* Unknown character: dropped, as the stock tokenizer does. */
        p++;
    }
}

static void f_lex_init(flexer *lx, const char *buf, size_t len, xfile_t *err)
{
    lx->cur = buf;
    lx->end = buf + len;
    lx->err = err;
    lx->tok.kind = T_EOF;
    lx->tok.start = buf;
    lx->tok.len = 0;
    ft_next(lx);
}

static void ft_advance(flexer *lx)
{
    if (lx->tok.kind != T_EOF) ft_next(lx);
}

static int ft_eat_if(flexer *lx, int kind)
{
    if (lx->tok.kind == kind) { ft_advance(lx); return 1; }
    return 0;
}

static int ft_expect(flexer *lx, int kind, const char *what)
{
    ftok t = lx->tok;
    ft_advance(lx);
    if (t.kind != kind) {
        set_error(lx->err, 0, "expected %s, got token kind %d", what, t.kind);
        return 0;
    }
    return 1;
}

static int64_t ft_tok_int64(const ftok *t)
{
    const char *s = t->start;
    size_t len = t->len;
    if (len > 31) len = 31;
    /* <= 18 digits (plus sign) fits int64 exactly without strtoll. */
    size_t digits = len;
    const char *d = s;
    if (digits && (*d == '+' || *d == '-')) { digits--; d++; }
    if (digits <= 18) {
        uint64_t v = 0;
        int neg = 0;
        if (t->len && *s == '-') neg = 1;
        if (*s == '+' || *s == '-') s++;
        while (s < t->start + t->len) v = v * 10u + (uint64_t)(*s++ - '0');
        return neg ? -(int64_t)v : (int64_t)v;
    }
    char buf[32];
    memcpy(buf, t->start, len);
    buf[len] = '\0';
    return (int64_t)strtoll(buf, NULL, 10);
}

/* Exact decimal -> double fast path (Clinger): mantissa < 2^53 and decimal
 * exponent in [-22,22] gives the correctly rounded strtod result with one
 * IEEE multiply/divide by an exact power of ten.  Anything else uses strtod
 * on the exact same truncated buffer as the stock tokenizer. */
static double ft_tok_double(const ftok *t)
{
    if (t->kind == T_INT) return (double)ft_tok_int64(t);

    const char *s = t->start;
    size_t len = t->len;
    int fast = len <= 63;
    if (fast) {
        const char *p = s, *e = s + len;
        int neg = 0;
        if (p < e && (*p == '+' || *p == '-')) { neg = (*p == '-'); p++; }
        uint64_t mant = 0;
        int frac = 0, seen_dot = 0;
        while (p < e && *p != 'e' && *p != 'E') {
            if (*p == '.') { seen_dot = 1; p++; continue; }
            if (*p < '0' || *p > '9') { fast = 0; break; }
            unsigned d = (unsigned)(*p - '0');
            if (seen_dot) frac++;
            if (mant == 0 && d == 0) { p++; continue; }
            if (mant > (9007199254740991ULL - d) / 10u) { fast = 0; break; }
            mant = mant * 10u + d;
            p++;
        }
        int exp10 = 0;
        if (fast && p < e && (*p == 'e' || *p == 'E')) {
            p++;
            int eneg = 0;
            if (p < e && (*p == '+' || *p == '-')) { eneg = (*p == '-'); p++; }
            int ev = 0, ed = 0;
            while (p < e) {
                if (*p < '0' || *p > '9') { fast = 0; break; }
                if (ed++ > 5) { fast = 0; break; }
                ev = ev * 10 + (*p - '0');
                p++;
            }
            if (fast) exp10 = eneg ? -ev : ev;
        }
        if (fast) {
            exp10 -= frac;
            if (exp10 >= -22 && exp10 <= 22) {
                if (mant == 0) return neg ? -0.0 : 0.0;
                static const double kpow10[23] = {
                    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
                    1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                    1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
                };
                double v = (double)mant;
                if (exp10 >= 0) v = v * kpow10[exp10];
                else            v = v / kpow10[-exp10];
                return neg ? -v : v;
            }
        }
    }
    char buf[64];
    size_t cn = len < sizeof buf - 1 ? len : sizeof buf - 1;
    memcpy(buf, t->start, cn);
    buf[cn] = '\0';
    return strtod(buf, NULL);
}

static int ft_eat_number(flexer *lx, double *out)
{
    ftok t = lx->tok;
    ft_advance(lx);
    if (t.kind == T_INT) { *out = (double)ft_tok_int64(&t); return 1; }
    if (t.kind == T_FLT) { *out = ft_tok_double(&t); return 1; }
    set_error(lx->err, 0, "expected number");
    return 0;
}

static int ft_read_matrix16(flexer *lx, float out[16])
{
    for (int i = 0; i < 16; i++) {
        double v;
        if (!ft_eat_number(lx, &v)) return 0;
        out[i] = (float)v;
        if (i < 15) {
            if (!ft_expect(lx, T_COM, ",")) return 0;
        } else {
            if (!ft_expect(lx, T_SEM, ";")) return 0;
            if (!ft_expect(lx, T_SEM, ";")) return 0;
        }
    }
    return 1;
}

static int ft_read_optional_instance_name(flexer *lx, char *dst, size_t dstsz)
{
    if (lx->tok.kind != T_IDENT) { dst[0] = '\0'; return 0; }
    flexer save = *lx;
    size_t used = 0;
    int ok = 0;
    for (;;) {
        int k = lx->tok.kind;
        if (k == T_LBR || k == T_UID) { ok = 1; break; }
        if (k != T_IDENT) break;
        size_t add = lx->tok.len;
        if (used + add >= dstsz) add = dstsz - 1 - used;
        memcpy(dst + used, lx->tok.start, add);
        used += add;
        dst[used] = '\0';
        ft_advance(lx);
    }
    if (!ok) {
        *lx = save;
        dst[0] = '\0';
        return 0;
    }
    return used > 0;
}

static void ft_skip_block_body(flexer *lx)
{
    if (lx->tok.kind == T_EOF) {
        set_error(lx->err, 0, "unexpected EOF in skip_block_body");
        return;
    }
    const char *q = lx->tok.start, *end = lx->end;
    int depth = 1;
    while (q < end) {
        char c = *q;
        if (c == '"') {
            q++;
            while (q < end && *q != '"') q++;
            if (q >= end) {
                set_error(lx->err, 0, "unterminated string");
                lx->cur = end;
                lx->tok.kind = T_EOF;
                lx->tok.start = end;
                lx->tok.len = 0;
                return;
            }
            q++;
            continue;
        }
        if (c == '<') {
            q++;
            while (q < end && *q != '>') q++;
            if (q >= end) {
                set_error(lx->err, 0, "unterminated UUID");
                lx->cur = end;
                lx->tok.kind = T_EOF;
                lx->tok.start = end;
                lx->tok.len = 0;
                return;
            }
            q++;
            continue;
        }
        if (c == '{') { depth++; q++; continue; }
        if (c == '}') {
            depth--;
            if (depth == 0) {
                lx->cur = q + 1;
                lx->tok.kind = T_RBR;
                lx->tok.start = q;
                lx->tok.len = 1;
                return;
            }
            q++;
            continue;
        }
        q++;
    }
    set_error(lx->err, 0, "unexpected EOF in skip_block_body");
    lx->cur = end;
    lx->tok.kind = T_EOF;
    lx->tok.start = end;
    lx->tok.len = 0;
}

static int ft_hier_obj_header(flexer *lx, char *iname, size_t n)
{
    size_t used = 0;
    iname[0] = '\0';
    for (;;) {
        int k = lx->tok.kind;
        if (k == T_IDENT) {
            size_t add = lx->tok.len;
            if (used + add >= n) add = n - 1 - used;
            memcpy(iname + used, lx->tok.start, add);
            used += add;
            iname[used] = '\0';
            ft_advance(lx);
            continue;
        }
        if (k == T_INT || k == T_FLT || k == T_UID) { ft_advance(lx); continue; }
        break;
    }
    if (lx->tok.kind != T_LBR) return 0;
    ft_advance(lx);
    return 1;
}

static const unsigned char ft_skip_tab[256] = {
    [' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1, [';'] = 1, [','] = 1
};

#if defined(__GNUC__) || defined(__clang__)
#define FT_FORCE_INLINE static inline __attribute__((always_inline))
#else
#define FT_FORCE_INLINE static inline
#endif

FT_FORCE_INLINE int ft_raw_num_fast(const char **pp, const char *end, double *out)
{
    const char *p = *pp;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }
    if (p >= end) return 0;
    unsigned d = (unsigned)(unsigned char)*p - '0';
    if (d > 9) return 0;
    uint64_t mant = d;
    int digits = 1;
    p++;
    while (p < end) {
        d = (unsigned)(unsigned char)*p - '0';
        if (d > 9) break;
        if (digits >= 18) return 0;
        mant = mant * 10ULL + d;
        digits++;
        p++;
    }
    if (p < end && *p == '.' ) {
        p++;
        int frac = 0;
        while (p < end) {
            d = (unsigned)(unsigned char)*p - '0';
            if (d > 9) break;
            if (digits >= 18 || frac >= 22) return 0;
            mant = mant * 10ULL + d;
            digits++;
            frac++;
            p++;
        }
        if (p < end && (*p == 'e' || *p == 'E')) return 0;
        if (mant >= 9007199254740992ULL) return 0;
        if (mant == 0) { *out = neg ? -0.0 : 0.0; *pp = p; return 1; }
        static const double kpow10[23] = {
            1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
            1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
            1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
        };
        double v = (double)mant / kpow10[frac];
        *out = neg ? -v : v;
        *pp = p;
        return 1;
    }
    if (p < end && (*p == 'e' || *p == 'E')) return 0;
    int64_t iv = (int64_t)mant;
    if (neg) iv = -iv;
    *out = (double)iv;
    *pp = p;
    return 1;
}

static int ft_raw_hier_num_slow(const char **pp, const char *end, double *out, xfile_t *err)
{
    const char *p = *pp;
    for (;;) {
        if (p >= end) {
            set_error(err, 0, "expected number");
            return 0;
        }
        while (p < end && ft_skip_tab[(unsigned char)*p]) p++;
        if (p >= end) {
            set_error(err, 0, "expected number");
            return 0;
        }
        unsigned char c = (unsigned char)*p;
        const char *s = p;
        int neg = 0;
        if (c == '+' || c == '-') { neg = (c == '-'); p++; }
        uint64_t mant = 0;
        int digits = 0, overflow = 0;
        while (p < end) {
            unsigned d = (unsigned)(unsigned char)*p - '0';
            if (d > 9) break;
            if (digits < 18) mant = mant * 10ULL + d;
            else overflow = 1;
            digits++;
            p++;
        }
        int frac = 0, seen_dot = 0;
        if (p < end && *p == '.') {
            seen_dot = 1;
            p++;
            while (p < end) {
                unsigned d = (unsigned)(unsigned char)*p - '0';
                if (d > 9) break;
                if (digits < 18) mant = mant * 10ULL + d;
                else overflow = 1;
                digits++;
                frac++;
                p++;
            }
        }
        if (digits == 0) {
            p = s;
            c = (unsigned char)*p;
            if (c == '<' || c == '"' || c == '{' || c == '}' ||
                ft_isalpha(c) || c == '_') {
                set_error(err, 0, "expected number");
                return 0;
            }
            p++;
            continue;
        }
        int has_exp = 0, exp10 = 0, exp_ok = 1;
        if (p < end && (*p == 'e' || *p == 'E')) {
            const char *q = p + 1;
            int eneg = 0;
            if (q < end && (*q == '+' || *q == '-')) { eneg = (*q == '-'); q++; }
            if (q < end && (unsigned)(unsigned char)*q - '0' <= 9) {
                has_exp = 1;
                int ev = 0, ed = 0;
                while (q < end) {
                    unsigned d = (unsigned)(unsigned char)*q - '0';
                    if (d > 9) break;
                    if (ed < 6) ev = ev * 10 + (int)d;
                    else exp_ok = 0;
                    ed++;
                    q++;
                }
                exp10 = eneg ? -ev : ev;
                p = q;
            }
        }
        const size_t len = (size_t)(p - s);
        if (!seen_dot && !has_exp) {
            if (!overflow && len <= 31) {
                int64_t v = (int64_t)mant;
                if (neg) v = -v;
                *out = (double)v;
            } else {
                char buf[32];
                size_t cn = len < sizeof buf - 1 ? len : sizeof buf - 1;
                memcpy(buf, s, cn);
                buf[cn] = '\0';
                *out = (double)(int64_t)strtoll(buf, NULL, 10);
            }
        } else if (!overflow && len <= 63 && mant < 9007199254740992ULL && exp_ok) {
            const int exp = exp10 - frac;
            if (exp >= -22 && exp <= 22) {
                if (mant == 0) {
                    *out = neg ? -0.0 : 0.0;
                } else {
                    static const double kpow10[23] = {
                        1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
                        1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                        1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
                    };
                    double v = (double)mant;
                    if (exp >= 0) v = v * kpow10[exp];
                    else          v = v / kpow10[-exp];
                    *out = neg ? -v : v;
                }
            } else {
                char buf[64];
                size_t cn = len < sizeof buf - 1 ? len : sizeof buf - 1;
                memcpy(buf, s, cn);
                buf[cn] = '\0';
                *out = strtod(buf, NULL);
            }
        } else {
            char buf[64];
            size_t cn = len < sizeof buf - 1 ? len : sizeof buf - 1;
            memcpy(buf, s, cn);
            buf[cn] = '\0';
            *out = strtod(buf, NULL);
        }
        *pp = p;
        return 1;
    }
}

FT_FORCE_INLINE int ft_raw_hier_num(const char **pp, const char *end, double *out, xfile_t *err)
{
    const char *p = *pp;
    for (;;) {
        while (p < end && ft_skip_tab[(unsigned char)*p]) p++;
        if (p >= end) {
            set_error(err, 0, "expected number");
            return 0;
        }
        unsigned char c = (unsigned char)*p;
        if ((unsigned)(c - '0') <= 9 || c == '-' || c == '+' || c == '.') {
            if (ft_raw_num_fast(&p, end, out)) {
                *pp = p;
                return 1;
            }
            *pp = p;
            return ft_raw_hier_num_slow(pp, end, out, err);
        }
        if (c == '<' || c == '"' || c == '{' || c == '}' ||
            ft_isalpha(c) || c == '_') {
            set_error(err, 0, "expected number");
            return 0;
        }
        p++;
    }
}

static int ft_hier_load(flexer *lx, xfile_hier *h, xfile_sframe *cur,
                        const char *tname, size_t tlen, const char *iname);

typedef int (*ft_child_fn)(flexer *lx, xfile_hier *h, xfile_sframe *f,
                           const char *tname, size_t tlen, const char *iname);
typedef int (*ft_ref_fn)(flexer *lx, xfile_hier *h, xfile_sframe *f, const char *name);

static int ft_hier_children(flexer *lx, xfile_hier *h, xfile_sframe *f,
                            ft_child_fn each, ft_ref_fn ref)
{
    while (lx->tok.kind != T_RBR && lx->tok.kind != T_EOF) {
        int k = lx->tok.kind;
        if (k == T_LBR) {
            ft_advance(lx);
            char rname[XFILE_NAME_MAX] = {0};
            (void)ft_read_optional_instance_name(lx, rname, sizeof rname);
            if (lx->tok.kind == T_IDENT) {
                ftok n = lx->tok;
                ft_advance(lx);
                size_t kk = n.len < sizeof rname - 1 ? n.len : sizeof rname - 1;
                memcpy(rname, n.start, kk);
                rname[kk] = '\0';
            }
            if (lx->tok.kind == T_UID) ft_advance(lx);
            while (lx->tok.kind != T_RBR && lx->tok.kind != T_EOF) ft_advance(lx);
            if (!ft_expect(lx, T_RBR, "}")) return 0;
            if (ref && !ref(lx, h, f, rname)) return 0;
            continue;
        }
        if (k != T_IDENT) { ft_advance(lx); continue; }
        ftok nt = lx->tok;
        const char *tname = nt.start;
        size_t tlen = nt.len;
        ft_advance(lx);
        char iname[XFILE_NAME_MAX];
        if (!ft_hier_obj_header(lx, iname, sizeof iname)) continue;
        if (each) {
            if (!each(lx, h, f, tname, tlen, iname)) return 0;
        } else {
            ft_skip_block_body(lx);
        }
        if (!ft_expect(lx, T_RBR, "}")) return 0;
    }
    return 1;
}

#define FT_HIS(tag) (tlen == sizeof(tag) - 1 && memcmp(tname, tag, tlen) == 0)

static int ft_anim_ref(flexer *lx, xfile_hier *h, xfile_sframe *f, const char *name)
{
    if (f->to_animate) { set_error(lx->err, 0, "animation: second frame reference"); return 0; }
    f->to_animate = xfile_find_frame(h->root, name);
    if (!f->to_animate) { set_error(lx->err, 0, "animation: no frame %s", name); return 0; }
    return 1;
}

static int ft_anim_child(flexer *lx, xfile_hier *h, xfile_sframe *f,
                         const char *tname, size_t tlen, const char *iname)
{
    if (FT_HIS("Frame")) return ft_hier_load(lx, h, f, tname, tlen, iname);
    if (!FT_HIS("AnimationKey")) { ft_skip_block_body(lx); return 1; }
    const char *rp = lx->tok.kind == T_EOF ? lx->cur : lx->tok.start;
    const char *rend = lx->end;
    double v;
    if (!ft_raw_hier_num(&rp, rend, &v, lx->err)) return 0;
    const int type = (int)v;
    if (!ft_raw_hier_num(&rp, rend, &v, lx->err)) return 0;
    const uint32_t n = (uint32_t)v;
    if ((type == 0 && f->rotk) || (type == 1 && f->scale) || (type == 2 && f->pos) ||
        (type == 4 && f->matk) || (type != 0 && type != 1 && type != 2 && type != 4)) {
        set_error(lx->err, 0, "AnimationKey: kind %d", type);
        return 0;
    }
    if (type == 0) f->rotk = (xfile_keyq *)calloc(n ? n : 1, sizeof *f->rotk);
    else if (type == 4) f->matk = (xfile_keym *)calloc(n ? n : 1, sizeof *f->matk);
    else if (type == 1) f->scale = (xfile_key3 *)calloc(n ? n : 1, sizeof *f->scale);
    else f->pos = (xfile_key3 *)calloc(n ? n : 1, sizeof *f->pos);
    if ((type == 0 && !f->rotk) || (type == 4 && !f->matk) ||
        (type == 1 && !f->scale) || (type == 2 && !f->pos)) {
        set_error(lx->err, 0, "oom keys");
        return 0;
    }
    for (uint32_t k = 0; k < n; k++) {
        double tv, nv;
        if (!ft_raw_hier_num(&rp, rend, &tv, lx->err) ||
            !ft_raw_hier_num(&rp, rend, &nv, lx->err)) return 0;
        float vals[16] = {0};
        const int nvals = (int)nv;
        for (int j = 0; j < nvals; j++) {
            if (!ft_raw_hier_num(&rp, rend, &v, lx->err)) return 0;
            if (j < 16) vals[j] = (float)v;
        }
        const uint32_t t = (uint32_t)(int64_t)tv;
        if (type == 0) {
            f->rotk[k].t = t;
            f->rotk[k].q[0] = vals[1]; f->rotk[k].q[1] = vals[2];
            f->rotk[k].q[2] = vals[3]; f->rotk[k].q[3] = vals[0];
        } else if (type == 4) {
            f->matk[k].t = t;
            memcpy(f->matk[k].m, vals, sizeof f->matk[k].m);
        } else {
            xfile_key3 *kk = type == 1 ? &f->scale[k] : &f->pos[k];
            kk->t = t;
            kk->v[0] = vals[0]; kk->v[1] = vals[1]; kk->v[2] = vals[2];
        }
    }
    if (type == 0) f->nrot = n;
    else if (type == 4) f->nmat = n;
    else if (type == 1) f->nscale = n;
    else f->npos = n;
#if defined(VITA_ANCHOR_FAST) && VITA_ANCHOR_FAST
    sframe_precompute(f);
#endif
    lx->cur = rp;
    ft_next(lx);
    while (lx->tok.kind != T_RBR && lx->tok.kind != T_EOF) ft_advance(lx);
    return 1;
}

static int ft_animset_child(flexer *lx, xfile_hier *h, xfile_sframe *f,
                            const char *tname, size_t tlen, const char *iname)
{
    if (FT_HIS("Animation")) return ft_hier_load(lx, h, f, tname, tlen, iname);
    ft_skip_block_body(lx);
    return 1;
}

static int ft_frame_child(flexer *lx, xfile_hier *h, xfile_sframe *f,
                          const char *tname, size_t tlen, const char *iname)
{
    return ft_hier_load(lx, h, f, tname, tlen, iname);
}

static int ft_hier_load(flexer *lx, xfile_hier *h, xfile_sframe *cur,
                        const char *tname, size_t tlen, const char *iname)
{
    if (FT_HIS("FrameTransformMatrix")) {
        float m[16];
        if (!ft_read_matrix16(lx, m)) return 0;
        memcpy(cur->rot, m, sizeof m);
        memcpy(cur->rot_orig, m, sizeof m);
        while (lx->tok.kind != T_RBR && lx->tok.kind != T_EOF) ft_advance(lx);
        return 1;
    }
    if (FT_HIS("Frame") || FT_HIS("AnimationSet") || FT_HIS("Animation")) {
        xfile_sframe *f = sframe_new();
        if (!f) { set_error(lx->err, 0, "oom"); return 0; }
        sframe_add(cur, f);
        if (FT_HIS("Frame")) {
            f->name = dup_name(iname);
            return ft_hier_children(lx, h, f, ft_frame_child, NULL);
        }
        f->is_anim = 1;
        if (FT_HIS("AnimationSet")) {
            f->name = dup_name(iname);
            return ft_hier_children(lx, h, f, ft_animset_child, NULL);
        }
        f->anim_next = h->anim_head;
        h->anim_head = f;
        return ft_hier_children(lx, h, f, ft_anim_child, ft_anim_ref);
    }
    if (FT_HIS("Mesh")) {
        if (h->nmesh == h->mesh_cap) {
            const int32_t cap = h->mesh_cap ? 2 * h->mesh_cap : 16;
            xfile_sframe **nf = (xfile_sframe **)realloc(h->mesh_frame, (size_t)cap * sizeof *nf);
            if (!nf) { set_error(lx->err, 0, "oom"); return 0; }
            h->mesh_frame = nf;
            h->mesh_cap = cap;
        }
        h->mesh_frame[h->nmesh++] = cur;
    }
    ft_skip_block_body(lx);
    return 1;
}
#undef FT_HIS

static int ft_has_comment_marker(const char *s, size_t n)
{
    const char *p = s, *end = s + n;
    while (p + 1 < end) {
        const char *slash = (const char *)memchr(p, '/', (size_t)(end - p - 1));
        if (!slash) return 0;
        if (slash[1] == '/' || slash[1] == '*') return 1;
        p = slash + 1;
    }
    return 0;
}

static xfile_hier *xfile_parse_hier_fast(const char *data, size_t len)
{
    xfile_t err;
    memset(&err, 0, sizeof err);
    if (!parse_header(&err, data, len)) return NULL;
    const size_t blen = len - 16;
    char *work = NULL;
    const char *src = data + 16;
    if (ft_has_comment_marker(src, blen)) {
        work = (char *)malloc(blen + 1);
        if (!work) return NULL;
        memcpy(work, src, blen);
        strip_comments(work, blen);
        src = work;
    }
    flexer lx;
    f_lex_init(&lx, src, blen, &err);
    xfile_hier *h = (xfile_hier *)calloc(1, sizeof *h);
    int ok = h != NULL && (h->root = sframe_new()) != NULL;
    while (ok && lx.tok.kind != T_EOF) {
        if (lx.tok.kind != T_IDENT) { ft_advance(&lx); continue; }
        ftok nt = lx.tok;
        const char *tname = nt.start;
        const size_t tlen = nt.len;
        ft_advance(&lx);
        if (tlen == 8 && memcmp(tname, "template", 8) == 0) {
            if (lx.tok.kind == T_IDENT) ft_advance(&lx);
            (void)ft_eat_if(&lx, T_UID);
            if (lx.tok.kind == T_LBR) {
                ft_advance(&lx);
                ft_skip_block_body(&lx);
                if (!ft_expect(&lx, T_RBR, "}")) ok = 0;
            }
            continue;
        }
        char iname[XFILE_NAME_MAX];
        if (!ft_hier_obj_header(&lx, iname, sizeof iname)) continue;
        ok = ft_hier_load(&lx, h, h->root, tname, tlen, iname) && ft_expect(&lx, T_RBR, "}");
    }
    if (err.error[0]) ok = 0;
    free(work);
    if (!ok) { xfile_hier_free(h); return NULL; }
    return h;
}
#undef FT_FORCE_INLINE
#endif /* VITA_ANCHOR_PRELOAD */

xfile_hier *xfile_parse_hier(const char *data, size_t len)
{
#if defined(VITA_ANCHOR_PRELOAD) && VITA_ANCHOR_PRELOAD
    return xfile_parse_hier_fast(data, len);
#else
    xfile_t err;
    memset(&err, 0, sizeof err);
    if (!parse_header(&err, data, len)) return NULL;
    /* the tokens after the 16-byte "xof 0303txt 0032" header */
    const size_t blen = len - 16;
    char *work = (char *)malloc(blen + 1);
    if (!work) return NULL;
    memcpy(work, data + 16, blen);
    strip_comments(work, blen);
    xtok *toks = NULL;
    size_t ntoks = 0;
    if (tokenize(work, blen, &toks, &ntoks, &err) < 0) { free(work); return NULL; }
    P p = { .out = &err, .toks = toks, .ntoks = ntoks, .pos = 0 };
    xfile_hier *h = (xfile_hier *)calloc(1, sizeof *h);
    int ok = h != NULL && (h->root = sframe_new()) != NULL;
    while (ok && peek(&p)->kind != T_EOF) {
        const xtok *t = peek(&p);
        if (t->kind != T_IDENT) { advance(&p); continue; }
        const char *tname = t->str;
        const size_t tlen = t->slen;
        advance(&p);
        if (tlen == strlen("template") && memcmp(tname, "template", tlen) == 0) {
            if (peek(&p)->kind == T_IDENT) advance(&p);
            skip_optional_uuid(&p);
            if (peek(&p)->kind == T_LBR) {
                advance(&p);
                skip_block_body(&p);
                if (!expect(&p, T_RBR, "}")) ok = 0;
            }
            continue;
        }
        char iname[XFILE_NAME_MAX];
        if (!hier_obj_header(&p, iname, sizeof iname)) continue;
        ok = hier_load(&p, h, h->root, tname, tlen, iname) && expect(&p, T_RBR, "}");
    }
    if (err.error[0]) ok = 0;
    free(toks);
    free(work);
    if (!ok) { xfile_hier_free(h); return NULL; }
    return h;
#endif
}
