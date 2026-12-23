/*
 * map_collision.c — see map_collision.h.  Line refs are retail VAs (the
 * disassembly; the IDA decompile drops the x87 compare operands).
 */
#include "map_collision.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "floor_layout.h"    /* g_floor_rooms (DAT_073e03ac), g_floor_c148 */
#include "math3d.h"          /* the D3DX8 SSE mirrors */
#include "stage_palette.h"   /* g_stage_palette (DAT_068dd2f0) */
#include "x87.h"


#ifdef VITA_MAPCOL_FAST
#ifndef VITA_MAPCOL_INDEX
#error "VITA_MAPCOL_FAST requires VITA_MAPCOL_INDEX"
#endif
#endif

_Static_assert(sizeof(mapcol_tri_t) == 0x98, "mapcol_tri_t is FUN_00432ac6's 0x98-byte record");
_Static_assert(offsetof(mapcol_tri_t, vx) == 0x18 && offsetof(mapcol_tri_t, ex) == 0x48 &&
               offsetof(mapcol_tri_t, bmin) == 0x78 && offsetof(mapcol_tri_t, type) == 0x90,
               "mapcol_tri_t field offsets");
_Static_assert(sizeof(mapcol_objs_t) == 0x198, "DAT_0438bfb0..0x438c147");
_Static_assert(offsetof(mapcol_movers_t, slot) == 0x190 && offsetof(mapcol_movers_t, x) == 0x320 &&
               offsetof(mapcol_movers_t, z) == 0x4b0, "DAT_0438c150/c2e0/c470/c600");
_Static_assert(offsetof(mapcol_hit_t, flag) == 0x1c && offsetof(mapcol_hit_t, plane) == 0x34 &&
               sizeof(mapcol_hit_t) == 0x44, "FUN_00432e50 output layout");

mapcol_slot_t   g_mapcol_slot[MAPCOL_SLOTS];
mapcol_objs_t   g_mapcol_objs;
mapcol_movers_t g_mapcol_movers;
int32_t         g_mapcol_wall_pass;

/* retail .rdata constants (m32 operands) */
static const float k20 = 20.0f, km20 = -20.0f, k40 = 40.0f, km40 = -40.0f;
static const float k0p2 = 0.2f, k0p5 = 0.5f, k1 = 1.0f, k1p5 = 1.5f, k3 = 3.0f, k5 = 5.0f, k10 = 10.0f;
static const float k0p001 = 0.001f, km10000 = -10000.0f, k1000 = 1000.0f;

int32_t mapcol_maptype(void)
{
    return g_stage_palette ? g_stage_palette->mode : 0;
}

/* ───── FUN_00471d45 work areas ─────────────────────────────────────────── */

typedef struct { int32_t v[3]; int32_t type; uint8_t mat[4]; } mc_face_t;   /* DAT_04348754, 0x14 */
static float     s_vpool[MAPCOL_MAX_VERTS][3];   /* DAT_0432a754 (x, y, z) */
static mc_face_t s_faces[MAPCOL_MAX_TRIS];
/* Copy A (DAT_00946434 + slot·0x2f8020): only the x/z vertex floats the slot AABB
 * reads.  It persists across builds like retail's: FUN_0043289b's AABB loop runs
 * over [0, all faces), and the records past the kept (non type-4) ones are
 * whatever an earlier build of the slot left there (zero before the first). */
static float   (*s_copya[MAPCOL_SLOTS])[6];
static int32_t   s_copya_cap[MAPCOL_SLOTS];

void mapcol_clear_all(void)
{
    for (int i = 0; i < MAPCOL_SLOTS; i++) g_mapcol_slot[i].count = 0;
    for (int i = 0; i < MAPCOL_MAX_TRIS; i++) s_faces[i].type = 0;
}

/* MSVC text-mode fgets over a memory image: CRLF → LF, 0x1a ends the file,
 * at most n-1 chars, the newline kept. */
typedef struct { const unsigned char *p, *end; } mc_stream_t;
static char *mc_fgets(char *buf, int n, mc_stream_t *s)
{
    int i = 0;
    while (i < n - 1 && s->p < s->end) {
        unsigned char c = *s->p;
        if (c == 0x1a) { s->end = s->p; break; }
        s->p++;
        if (c == '\r' && s->p < s->end && *s->p == '\n') { s->p++; c = '\n'; }
        buf[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = 0;
    return buf;
}

/* CRT atoi 0x503d03 */
static int32_t mc_atoi(const char *p)
{
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    int neg = 0;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10u + (uint32_t)(*p++ - '0');
    return neg ? -(int32_t)v : (int32_t)v;
}

/* CRT atof 0x503c2b, then `fstp m32` */
static float mc_atof(const char *p) { return spill32(strtod(p, NULL)); }

/* scan to `c` and step past it, staying inside the 512-byte line buffer
 * (retail's scan is unbounded; the corpus always has the delimiter) */
static const char *mc_past(const char *p, const char *end, char c)
{
    while (p < end && *p != c) p++;
    return p < end ? p + 1 : p;
}

/* FUN_00471d45's material keyword chain (state 18).  `gake` stores edx, which
 * still holds the 1 loaded at the top of the line loop (0x471dd6). */
static int32_t mc_classify(const char *q)
{
    static const struct { const char *kw; int32_t type; } chain[] = {
        { "mizu", 5 }, { "gake", 1 }, { "toumei", 7 }, { "kabe", 7 }, { "yuki_", 6 },
        { "dame", 2 }, { "Plane", 2 }, { "hit", 3 }, { "hikari", 4 }, { "nohit", 4 },
        { "crystal", 15 }, { "taimatu", 16 }, { "takara", 13 }, { "taru", 12 },
        { "shokudai", 14 }, { "tree01", 8 }, { "tree02", 9 }, { "kusa01", 10 }, { "kusa02", 11 },
    };
    for (size_t i = 0; i < sizeof chain / sizeof chain[0]; i++)
        if (!strncmp(q, chain[i].kw, strlen(chain[i].kw))) return chain[i].type;
    return 0;
}

/* FUN_00432ac6: one triangle record from vertex-pool indices a (A), b (B), c (C). */
static void mc_tri_build(mapcol_tri_t *t, int32_t a, int32_t b, int32_t c, int large_pad)
{
    /* retail indexes the pool unchecked; out-of-range faces read vertex 0 here */
    if ((uint32_t)a >= MAPCOL_MAX_VERTS) a = 0;
    if ((uint32_t)b >= MAPCOL_MAX_VERTS) b = 0;
    if ((uint32_t)c >= MAPCOL_MAX_VERTS) c = 0;
    const float ax = spill32(-(long double)s_vpool[a][0]), ay = s_vpool[a][1], az = s_vpool[a][2];
    const float cx = spill32(-(long double)s_vpool[c][0]), cy = s_vpool[c][1], cz = s_vpool[c][2];
    const float bx = spill32(-(long double)s_vpool[b][0]), by = s_vpool[b][1], bz = s_vpool[b][2];
    t->vx[0] = ax; t->vy[0] = ay; t->vz[0] = az;
    t->vx[2] = cx; t->vy[2] = cy; t->vz[2] = cz;
    t->vx[1] = bx; t->vy[1] = by; t->vz[1] = bz;

    /* 0x432b74: min/max, A then B then C (strict compares) */
    t->bmin[0] = ax; if (ax > bx) t->bmin[0] = bx; if (t->bmin[0] > cx) t->bmin[0] = cx;
    t->bmax[0] = ax; if (ax < bx) t->bmax[0] = bx; if (t->bmax[0] < cx) t->bmax[0] = cx;
    t->bmin[1] = ay; if (ay > by) t->bmin[1] = by; if (t->bmin[1] > cy) t->bmin[1] = cy;
    t->bmax[1] = ay; if (ay < by) t->bmax[1] = by; if (t->bmax[1] < cy) t->bmax[1] = cy;
    t->bmin[2] = az; if (az > bz) t->bmin[2] = bz; if (t->bmin[2] > cz) t->bmin[2] = cz;
    t->bmax[2] = az; if (az < bz) t->bmax[2] = bz; if (t->bmax[2] < cz) t->bmax[2] = cz;
    if (large_pad) {   /* maptype of stage DAT_0438b4dc >= 1 */
        t->bmin[0] = spill32((long double)t->bmin[0] - k1);
        t->bmax[0] = spill32((long double)t->bmax[0] + k1);
        t->bmin[1] = spill32((long double)t->bmin[1] - k5);
        t->bmax[1] = spill32((long double)t->bmax[1] + k10);
        t->bmin[2] = spill32((long double)t->bmin[2] - k1);
        t->bmax[2] = spill32((long double)t->bmax[2] + k1);
    } else {
        t->bmin[0] = spill32((long double)t->bmin[0] - k0p5);
        t->bmax[0] = spill32((long double)t->bmax[0] + k0p5);
        t->bmin[1] = spill32((long double)t->bmin[1] - k0p5);
        t->bmax[1] = spill32((long double)t->bmax[1] + k3);
        t->bmin[2] = spill32((long double)t->bmin[2] - k0p5);
        t->bmax[2] = spill32((long double)t->bmax[2] + k0p5);
    }

    /* 0x432d61: edges spill to m32 before the cross products */
    const float ex0 = spill32((long double)bx - ax), ey0 = spill32((long double)by - ay), ez0 = spill32((long double)bz - az);
    const float ex1 = spill32((long double)cx - bx), ey1 = spill32((long double)cy - by), ez1 = spill32((long double)cz - bz);
    t->ex[0] = ex0; t->ey[0] = ey0; t->ez[0] = ez0;
    t->ex[1] = ex1; t->ey[1] = ey1; t->ez[1] = ez1;
    t->ex[2] = spill32((long double)ax - cx);
    t->ey[2] = spill32((long double)ay - cy);
    t->ez[2] = spill32((long double)az - cz);

    const float nx = spill32((long double)ey1 * ez0 - (long double)ez1 * ey0);
    const float ny = spill32((long double)ez1 * ex0 - (long double)ex1 * ez0);
    const float nz = spill32((long double)ex1 * ey0 - (long double)ey1 * ex0);
    t->plane[0] = nx; t->plane[1] = ny; t->plane[2] = nz;
    t->plane[3] = spill32(-(((long double)nz * az + (long double)ny * ay) + (long double)nx * ax));
    t->nlen2 = spill32(((long double)nz * nz + (long double)ny * ny) + (long double)nx * nx);
}

#ifdef VITA_MAPCOL_INDEX
#ifndef VITA_MAPCOL_FAST
/* Broad phase for the two queries (VITA_MAPCOL_INDEX).  Per slot, MC_CELLS x
 * columns and MC_CELLS z rows, each a bitset of the triangles whose padded AABB
 * spans it.  A query visits (OR of its columns) & (OR of its rows) in ascending
 * triangle order and runs the unchanged per-triangle tests, so ties and the
 * last-writer flag/slope_h results stay those of the full scan.
 *
 * mc_axis_cell is non-decreasing in v and serves both the bounds and the query:
 * bmin <= hi && bmax >= lo implies the cell ranges overlap, with no margin
 * needed.  NaN compares false in the retail tests (= not rejected), so a NaN
 * bound spans every cell and a NaN query uses the full scan.  So does a slot
 * whose index is missing or no longer describes tris/count. */
#define MC_CELLS 64
typedef struct {
    const mapcol_tri_t *tris;   /* the array indexed; NULL = no index */
    int32_t count, words;
    float lo[2], inv[2];        /* x, z */
    uint32_t *bits;             /* [2][MC_CELLS][words] */
    size_t cap;
} mc_index_t;
static mc_index_t s_index[MAPCOL_SLOTS];

static int mc_axis_cell(const mc_index_t *ix, int axis, float v)
{
    const float f = (v - ix->lo[axis]) * ix->inv[axis];
    if (!(f > 0.0f)) return 0;
    return f >= (float)(MC_CELLS - 1) ? MC_CELLS - 1 : (int)f;
}

static void mc_index_build(int slot)
{
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    mc_index_t *ix = &s_index[slot];
    ix->tris = NULL;
    if (s->count <= 0) return;
    for (int axis = 0; axis < 2; axis++) {
        float lo = INFINITY, hi = -INFINITY;
        for (int32_t k = 0; k < s->count; k++) {
            const float a = s->tris[k].bmin[axis * 2], b = s->tris[k].bmax[axis * 2];
            if (a < lo) lo = a;
            if (b > hi) hi = b;
        }
        const float range = hi - lo;
        if (!isfinite(lo) || !isfinite(hi) || !isfinite(range) || range < 0.0f) return;
        ix->lo[axis] = lo;
        ix->inv[axis] = range > 0.001f ? (float)MC_CELLS / range : 0.0f;
    }
    const int32_t words = (s->count + 31) / 32;
    const size_t need = (size_t)2 * MC_CELLS * (size_t)words;
    if (need > ix->cap) {
        uint32_t *p = (uint32_t *)realloc(ix->bits, need * sizeof *p);
        if (!p) return;
        ix->bits = p;
        ix->cap = need;
    }
    memset(ix->bits, 0, need * sizeof *ix->bits);
    for (int32_t k = 0; k < s->count; k++) {
        for (int axis = 0; axis < 2; axis++) {
            const float a = s->tris[k].bmin[axis * 2], b = s->tris[k].bmax[axis * 2];
            const int c0 = isnan(a) ? 0 : mc_axis_cell(ix, axis, a);
            const int c1 = isnan(b) ? MC_CELLS - 1 : mc_axis_cell(ix, axis, b);
            for (int c = c0; c <= c1; c++)
                ix->bits[(size_t)(axis * MC_CELLS + c) * (size_t)words + (size_t)(k / 32)] |= UINT32_C(1) << (k % 32);
        }
    }
    ix->count = s->count;
    ix->words = words;
    ix->tris = s->tris;
}

typedef struct {
    const uint32_t *col, *row;   /* col NULL = full scan */
    int32_t cols, rows, words, word, k, count;
    uint32_t bits;
} mc_scan_t;

static mc_scan_t mc_scan(int32_t slot, float xlo, float xhi, float zlo, float zhi)
{
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    const mc_index_t *ix = &s_index[slot];
    mc_scan_t q = { 0 };
    q.count = s->count;
    if (!ix->tris || ix->tris != s->tris || ix->count != s->count ||
        isnan(xlo) || isnan(xhi) || isnan(zlo) || isnan(zhi))
        return q;
    const int x0 = mc_axis_cell(ix, 0, xlo), z0 = mc_axis_cell(ix, 1, zlo);
    q.words = ix->words;
    q.cols = mc_axis_cell(ix, 0, xhi) - x0 + 1;
    q.rows = mc_axis_cell(ix, 1, zhi) - z0 + 1;
    q.col = ix->bits + (size_t)x0 * (size_t)q.words;
    q.row = ix->bits + (size_t)(MC_CELLS + z0) * (size_t)q.words;
    return q;
}

/* next triangle index, ascending; -1 at the end */
static inline int32_t mc_scan_next(mc_scan_t *q)
{
    if (!q->col) return q->k < q->count ? q->k++ : -1;
    while (!q->bits) {
        if (q->word >= q->words) return -1;
        const uint32_t *c = q->col + q->word, *r = q->row + q->word;
        uint32_t cb = 0, rb = 0;
        for (int32_t i = 0; i < q->cols; i++, c += q->words) cb |= *c;
        if (cb) for (int32_t i = 0; i < q->rows; i++, r += q->words) rb |= *r;
        q->bits = cb & rb;
        q->word++;
    }
    const int32_t k = (q->word - 1) * 32 + __builtin_ctz(q->bits);
    q->bits &= q->bits - 1;
    return k;
}
#else  /* VITA_MAPCOL_FAST */
/*
 * VITA_MAPCOL_FAST (requires VITA_MAPCOL_INDEX):
 *  - the original padded 64x64 x/z cell bitsets (same storage as the old
 *    index) answer guard/ground queries and short-ray fallbacks;
 *  - ray traversal uses a per-cell triangle list built from each triangle's
 *    ACTUAL vertex x/z bounding box: long rays walk the grid cells crossed
 *    by their local x/z segment (three parallel walks at 0 and +/-1/8 cell
 *    plus 1/8 cell end extensions inside a finite/small-scale envelope) and
 *    set bits for the listed triangles.  Short rays use the old axis box;
 *    degenerate/non-finite/oversized triangles are always added from the
 *    unsafe bitset;
 *  - a compact 44-byte rejection record (bmin/bmax/plane/type/flags) holds
 *    the rejection-test inputs for slots up to MC_FAST_COMPACT_MAX triangles;
 *    accepted triangles still run the original arithmetic on mapcol_tri_t.
 * Allocation happens only in mc_index_build; allocation failure or a
 * missing/stale index takes the unchanged full-scan path.  Extra memory is
 * kept under MC_FAST_MEM_BUDGET (200000 bytes).
 */
#define MC_FAST_MAX_CELLS      64
#define MC_FAST_MAX_WORDS      ((MAPCOL_MAX_TRIS + 31) / 32)
#define MC_FAST_MAX_CHUNKS     ((MC_FAST_MAX_WORDS + 63) / 64)
#define MC_FAST_COMPACT_MAX    3000
#define MC_FAST_FINE_MAX_CELLS 16
#define MC_FAST_TRAV_CELLS     64
#define MC_FAST_COARSE_CELLS   8
#define MC_FAST_TRAV_SHIFT     0
#define MC_FAST_COARSE_SHIFT   3
#define MC_FAST_MEM_BUDGET     ((size_t)200000)
#define MC_FAST_MARGIN_CELLS   0.05f
#define MC_FAST_Y_MARGIN_CELLS 0.25f
#define MC_FAST_FLAG_WALL      1u
#define MC_FAST_FLAG_SLOPE     2u
#define MC_FAST_FLAG_EXCLUDED  4u

typedef struct {
    float bmin[3];
    float bmax[3];
    float plane[4];
    uint8_t type;
    uint8_t flags;
    uint16_t pad;
} mc_fast_tri_t;
_Static_assert(sizeof(mc_fast_tri_t) == 44, "compact rejection record");

typedef struct {
    const mapcol_tri_t *tris;       /* array indexed; NULL = no index */
    int32_t count, words, cells, swords;
    int32_t compact_ok, lists_ok;
    float lo[2], inv[2], range[2];
    uint32_t *bits;                 /* padded [2][cells][words] */
    uint64_t *wmasks;               /* padded [2][cells][swords] */
    uint32_t *unsafe;               /* [words] degenerate/non-finite/oversized */
    float *ybounds;                 /* [2*count] tight local y min/max */
    uint32_t *list_off;             /* [cells*cells + 1] */
    uint16_t *list_ent;             /* [entries] triangle indices */
    uint32_t *coff;                 /* coarse 8x8 cell offsets [65] */
    uint16_t *cent;                 /* coarse triangle indices */
    float *cell_ymax;               /* [cells*cells] optional per-cell max ymax */
    float *ccell_ymax;              /* [64] optional coarse cell max ymax */
    uint64_t occ[MC_FAST_MAX_CELLS]; /* row bitmask of non-empty fine cells */
    void *compact_raw;
    mc_fast_tri_t *compact;
    size_t bits_cap, wmasks_cap, unsafe_cap, ybounds_cap;
    size_t list_off_cap, list_ent_cap, coff_cap, cent_cap;
    size_t cell_ymax_cap, ccell_ymax_cap, compact_raw_cap;
} mc_index_t;
static mc_index_t s_index[MAPCOL_SLOTS];

static inline int mc_fast_axis_cell(const mc_index_t *ix, int axis, float v)
{
    const float f = (v - ix->lo[axis]) * ix->inv[axis];
    if (!(f > 0.0f)) return 0;
    return f >= (float)(ix->cells - 1) ? ix->cells - 1 : (int)f;
}

static inline int mc_fast_axis_cell_eps(const mc_index_t *ix, int axis, float v, float d)
{
    const float f = (v - ix->lo[axis]) * ix->inv[axis] + d;
    if (!(f > 0.0f)) return 0;
    return f >= (float)(ix->cells - 1) ? ix->cells - 1 : (int)f;
}

static int mc_fast_tri_bad(const mapcol_tri_t *t)
{
    return !isfinite(t->nlen2) || !(t->nlen2 > 1e-12f) ||
        !isfinite(t->bmin[0]) || !isfinite(t->bmin[1]) || !isfinite(t->bmin[2]) ||
        !isfinite(t->bmax[0]) || !isfinite(t->bmax[1]) || !isfinite(t->bmax[2]) ||
        !isfinite(t->plane[0]) || !isfinite(t->plane[1]) ||
        !isfinite(t->plane[2]) || !isfinite(t->plane[3]) ||
        !isfinite(t->vx[0]) || !isfinite(t->vx[1]) || !isfinite(t->vx[2]) ||
        !isfinite(t->vz[0]) || !isfinite(t->vz[1]) || !isfinite(t->vz[2]) ||
        !isfinite(t->vy[0]) || !isfinite(t->vy[1]) || !isfinite(t->vy[2]);
}

static void mc_fast_tight_cells(const mc_index_t *ix, const mapcol_tri_t *t,
                                int *x0, int *x1, int *z0, int *z1)
{
    float mx = t->vx[0], Mx = t->vx[0], mz = t->vz[0], Mz = t->vz[0];
    for (int j = 1; j < 3; j++) {
        if (t->vx[j] < mx) mx = t->vx[j];
        if (t->vx[j] > Mx) Mx = t->vx[j];
        if (t->vz[j] < mz) mz = t->vz[j];
        if (t->vz[j] > Mz) Mz = t->vz[j];
    }
    const float e = MC_FAST_MARGIN_CELLS;
    *x0 = mc_fast_axis_cell_eps(ix, 0, mx, -e);
    *x1 = mc_fast_axis_cell_eps(ix, 0, Mx, e);
    *z0 = mc_fast_axis_cell_eps(ix, 1, mz, -e);
    *z1 = mc_fast_axis_cell_eps(ix, 1, Mz, e);
    if (*x1 < *x0) { int q = *x0; *x0 = *x1; *x1 = q; }
    if (*z1 < *z0) { int q = *z0; *z0 = *z1; *z1 = q; }
}

static void mc_index_build(int slot)
{
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    mc_index_t *ix = &s_index[slot];
    ix->tris = NULL;
    ix->compact = NULL;
    ix->compact_ok = 0;
    ix->lists_ok = 0;
    free(ix->cell_ymax);
    ix->cell_ymax = NULL;
    ix->cell_ymax_cap = 0;
    free(ix->ccell_ymax);
    ix->ccell_ymax = NULL;
    ix->ccell_ymax_cap = 0;
    if (s->count <= 0 || s->count > MAPCOL_MAX_TRIS) return;
    for (int axis = 0; axis < 2; axis++) {
        float lo = INFINITY, hi = -INFINITY;
        for (int32_t k = 0; k < s->count; k++) {
            const float a = s->tris[k].bmin[axis * 2], b = s->tris[k].bmax[axis * 2];
            if (a < lo) lo = a;
            if (b > hi) hi = b;
        }
        const float range = hi - lo;
        if (!isfinite(lo) || !isfinite(hi) || !isfinite(range) || range < 0.0f) return;
        ix->lo[axis] = lo;
        ix->range[axis] = range;
        ix->inv[axis] = range > 0.001f ? (float)MC_FAST_MAX_CELLS / range : 0.0f;
    }
    const int32_t words = (s->count + 31) / 32;
    const int32_t swords = (words + 63) / 64;
    const size_t cells = MC_FAST_MAX_CELLS;
    const size_t need_bits = (size_t)2 * cells * (size_t)words;
    const size_t need_wm = (size_t)2 * cells * (size_t)swords;
#define MC_ENSURE(ptr, cap, need, type) do { \
        if ((need) > (cap)) { \
            type *p_ = (type *)realloc((ptr), (need) * sizeof(type)); \
            if (!p_) return; \
            (ptr) = p_; \
            (cap) = (need); \
        } \
    } while (0)
    MC_ENSURE(ix->bits, ix->bits_cap, need_bits, uint32_t);
    MC_ENSURE(ix->wmasks, ix->wmasks_cap, need_wm, uint64_t);
    MC_ENSURE(ix->unsafe, ix->unsafe_cap, (size_t)words, uint32_t);
#undef MC_ENSURE
    if (s->count <= MC_FAST_COMPACT_MAX) {
        const size_t need_yb = (size_t)s->count * 2u;
        if (need_yb > ix->ybounds_cap) {
            float *p = (float *)realloc(ix->ybounds, need_yb * sizeof *p);
            if (!p) { ix->ybounds = NULL; ix->ybounds_cap = 0; }
            else { ix->ybounds = p; ix->ybounds_cap = need_yb; }
        }
    }
    if (s->count <= MC_FAST_COMPACT_MAX) {
        const size_t need_raw = (size_t)s->count * sizeof(mc_fast_tri_t) + 64u;
        if (need_raw > ix->compact_raw_cap) {
            void *p = realloc(ix->compact_raw, need_raw);
            if (p) {
                ix->compact_raw = p;
                ix->compact_raw_cap = need_raw;
            }
        }
        if (ix->compact_raw) {
            uintptr_t base = (uintptr_t)ix->compact_raw;
            uintptr_t aligned = (base + 63u) & ~(uintptr_t)63u;
            ix->compact = (mc_fast_tri_t *)aligned;
            ix->compact_ok = 1;
        }
    }
    ix->count = s->count;
    ix->words = words;
    ix->swords = swords;
    ix->cells = (int32_t)cells;
    memset(ix->bits, 0, need_bits * sizeof *ix->bits);
    memset(ix->wmasks, 0, need_wm * sizeof *ix->wmasks);
    memset(ix->unsafe, 0, (size_t)words * sizeof *ix->unsafe);
    for (int32_t k = 0; k < s->count; k++) {
        const mapcol_tri_t *t = &s->tris[k];
        const int is_bad = mc_fast_tri_bad(t);
        if (is_bad) ix->unsafe[k >> 5] |= UINT32_C(1) << (k & 31);
        for (int axis = 0; axis < 2; axis++) {
            const float a = t->bmin[axis * 2], b = t->bmax[axis * 2];
            const int c0 = isnan(a) ? 0 : mc_fast_axis_cell(ix, axis, a);
            const int c1 = isnan(b) ? (int)cells - 1 : mc_fast_axis_cell(ix, axis, b);
            for (int c = c0; c <= c1; c++)
                ix->bits[((size_t)axis * cells + (size_t)c) * (size_t)words + (size_t)(k >> 5)]
                    |= UINT32_C(1) << (k & 31);
        }
        if (ix->compact) {
            mc_fast_tri_t *ft = &ix->compact[k];
            ft->bmin[0] = t->bmin[0]; ft->bmin[1] = t->bmin[1]; ft->bmin[2] = t->bmin[2];
            ft->bmax[0] = t->bmax[0]; ft->bmax[1] = t->bmax[1]; ft->bmax[2] = t->bmax[2];
            ft->plane[0] = t->plane[0]; ft->plane[1] = t->plane[1];
            ft->plane[2] = t->plane[2]; ft->plane[3] = t->plane[3];
            ft->type = (uint8_t)(t->type >= 0 && t->type <= 255 ? t->type : 255);
            uint32_t fl = 0;
            if (t->type == 7) fl |= MC_FAST_FLAG_WALL;
            if (t->type == 5 || t->type == 6) fl |= MC_FAST_FLAG_SLOPE;
            if (t->type == 15 || (t->type >= 8 && t->type <= 14) || t->type == 16)
                fl |= MC_FAST_FLAG_EXCLUDED;
            ft->flags = (uint8_t)fl;
            ft->pad = 0;
        }
        if (ix->ybounds) {
            if (is_bad) {
                ix->ybounds[2 * k] = -INFINITY;
                ix->ybounds[2 * k + 1] = INFINITY;
            } else {
                float ymin = t->vy[0], ymax = t->vy[0];
                if (t->vy[1] < ymin) ymin = t->vy[1];
                if (t->vy[1] > ymax) ymax = t->vy[1];
                if (t->vy[2] < ymin) ymin = t->vy[2];
                if (t->vy[2] > ymax) ymax = t->vy[2];
                ix->ybounds[2 * k] = ymin;
                ix->ybounds[2 * k + 1] = ymax;
            }
        }
    }
    for (int axis = 0; axis < 2; axis++) {
        for (size_t c = 0; c < cells; c++) {
            const uint32_t *bc = ix->bits +
                ((size_t)axis * cells + c) * (size_t)words;
            uint64_t *wm = ix->wmasks +
                ((size_t)axis * cells + c) * (size_t)swords;
            for (int32_t w = 0; w < words; w++)
                if (bc[w]) wm[w >> 6] |= (uint64_t)1 << (w & 63);
        }
    }
    /* small tight-bbox triangles -> fine 64x64 cell lists;
     * large tight-bbox triangles -> coarse 8x8 cell lists */
    size_t entries = 0, c_entries = 0;
    for (int32_t k = 0; k < s->count; k++) {
        if ((ix->unsafe[k >> 5] >> (k & 31)) & 1u) continue;
        int x0, x1, z0, z1;
        mc_fast_tight_cells(ix, &s->tris[k], &x0, &x1, &z0, &z1);
        const int tx0 = x0 >> MC_FAST_TRAV_SHIFT, tx1 = x1 >> MC_FAST_TRAV_SHIFT;
        const int tz0 = z0 >> MC_FAST_TRAV_SHIFT, tz1 = z1 >> MC_FAST_TRAV_SHIFT;
        const size_t nc = (size_t)(tx1 - tx0 + 1) * (size_t)(tz1 - tz0 + 1);
        if (nc <= MC_FAST_FINE_MAX_CELLS) {
            entries += nc;
        } else {
            c_entries += (size_t)((x1 >> 3) - (x0 >> 3) + 1) *
                         (size_t)((z1 >> 3) - (z0 >> 3) + 1);
        }
    }
    const size_t trav = MC_FAST_TRAV_CELLS;
    const size_t ncell = trav * trav;
    const size_t off_bytes = (ncell + 1) * sizeof(uint32_t);
    const size_t wm_bytes = need_wm * sizeof(uint64_t);
    const size_t coarse_cells = (size_t)MC_FAST_COARSE_CELLS * MC_FAST_COARSE_CELLS;
    const size_t coff_bytes = (coarse_cells + 1) * sizeof(uint32_t);
    const size_t cent_bytes = c_entries * sizeof(uint16_t);
    const size_t unsafe_bytes = (size_t)words * sizeof(uint32_t);
    size_t compact_bytes = ix->compact ? (size_t)s->count * sizeof(mc_fast_tri_t) + 64u : 0;
    size_t yb_bytes = ix->ybounds ? (size_t)s->count * 2u * sizeof(float) : 0;
    size_t total_extra = off_bytes + wm_bytes + coff_bytes + cent_bytes +
                         unsafe_bytes + compact_bytes + yb_bytes +
                         sizeof ix->occ + entries * sizeof(uint16_t);
    if (total_extra > MC_FAST_MEM_BUDGET) {
        if (ix->compact) {
            ix->compact = NULL;
            ix->compact_ok = 0;
            free(ix->compact_raw);
            ix->compact_raw = NULL;
            ix->compact_raw_cap = 0;
            compact_bytes = 0;
            total_extra = off_bytes + wm_bytes + coff_bytes + cent_bytes +
                          unsafe_bytes + compact_bytes + yb_bytes +
                          sizeof ix->occ + entries * sizeof(uint16_t);
        }
    }
    memset(ix->occ, 0, sizeof ix->occ);
    if (total_extra <= MC_FAST_MEM_BUDGET) {
        int ok = 1;
        if (ncell + 1 > ix->list_off_cap) {
            uint32_t *p = (uint32_t *)realloc(ix->list_off, off_bytes);
            if (!p) ok = 0;
            else { ix->list_off = p; ix->list_off_cap = ncell + 1; }
        }
        if (ok && entries > ix->list_ent_cap) {
            uint16_t *p = (uint16_t *)realloc(ix->list_ent, entries * sizeof(uint16_t));
            if (!p) ok = 0;
            else { ix->list_ent = p; ix->list_ent_cap = entries; }
        }
        if (ok && coarse_cells + 1 > ix->coff_cap) {
            uint32_t *p = (uint32_t *)realloc(ix->coff, coff_bytes);
            if (!p) ok = 0;
            else { ix->coff = p; ix->coff_cap = coarse_cells + 1; }
        }
        if (ok && c_entries > ix->cent_cap) {
            uint16_t *p = (uint16_t *)realloc(ix->cent, c_entries * sizeof(uint16_t));
            if (!p) ok = 0;
            else { ix->cent = p; ix->cent_cap = c_entries; }
        }
        uint32_t *cur = ok ? (uint32_t *)malloc(ncell * sizeof(uint32_t)) : NULL;
        if (!ok || !cur) {
            free(cur);
        } else {
            memset(ix->list_off, 0, off_bytes);
            for (int32_t k = 0; k < s->count; k++) {
                if ((ix->unsafe[k >> 5] >> (k & 31)) & 1u) continue;
                int x0, x1, z0, z1;
                mc_fast_tight_cells(ix, &s->tris[k], &x0, &x1, &z0, &z1);
                const int tx0 = x0 >> MC_FAST_TRAV_SHIFT, tx1 = x1 >> MC_FAST_TRAV_SHIFT;
                const int tz0 = z0 >> MC_FAST_TRAV_SHIFT, tz1 = z1 >> MC_FAST_TRAV_SHIFT;
                const size_t nc = (size_t)(tx1 - tx0 + 1) * (size_t)(tz1 - tz0 + 1);
                if (nc > MC_FAST_FINE_MAX_CELLS) continue;
                for (int z = tz0; z <= tz1; z++)
                    for (int x = tx0; x <= tx1; x++)
                        ix->list_off[(size_t)z * trav + (size_t)x]++;
            }
            uint32_t total = 0;
            for (size_t i = 0; i < ncell; i++) {
                const uint32_t c = ix->list_off[i];
                ix->list_off[i] = total;
                cur[i] = total;
                total += c;
            }
            ix->list_off[ncell] = total;
            for (int32_t k = 0; k < s->count; k++) {
                if ((ix->unsafe[k >> 5] >> (k & 31)) & 1u) continue;
                int x0, x1, z0, z1;
                mc_fast_tight_cells(ix, &s->tris[k], &x0, &x1, &z0, &z1);
                const int tx0 = x0 >> MC_FAST_TRAV_SHIFT, tx1 = x1 >> MC_FAST_TRAV_SHIFT;
                const int tz0 = z0 >> MC_FAST_TRAV_SHIFT, tz1 = z1 >> MC_FAST_TRAV_SHIFT;
                const size_t nc = (size_t)(tx1 - tx0 + 1) * (size_t)(tz1 - tz0 + 1);
                if (nc > MC_FAST_FINE_MAX_CELLS) continue;
                for (int z = tz0; z <= tz1; z++)
                    for (int x = tx0; x <= tx1; x++) {
                        const size_t idx = (size_t)z * trav + (size_t)x;
                        ix->list_ent[cur[idx]++] = (uint16_t)k;
                    }
            }
            if (ix->ybounds) {
                const float *yb = ix->ybounds;
                for (size_t ci = 0; ci < ncell; ci++) {
                    const uint32_t a = ix->list_off[ci];
                    const uint32_t b = ix->list_off[ci + 1];
                    const uint32_t len = b - a;
                    if (len < 2) continue;
                    uint16_t *e = ix->list_ent + a;
                    for (uint32_t gap = len / 2; gap > 0; gap /= 2) {
                        for (uint32_t i = gap; i < len; i++) {
                            const uint16_t v = e[i];
                            const float vy = yb[2 * v + 1];
                            uint32_t j = i;
                            while (j >= gap && yb[2 * e[j - gap] + 1] < vy) {
                                e[j] = e[j - gap];
                                j -= gap;
                            }
                            e[j] = v;
                        }
                    }
                }
            }
            for (size_t i = 0; i < ncell; i++)
                if (ix->list_off[i + 1] > ix->list_off[i])
                    ix->occ[i >> 6] |= (uint64_t)1 << (i & 63);
            /* fill coarse 8x8 cell lists */
            memset(ix->coff, 0, (coarse_cells + 1) * sizeof(uint32_t));
            for (int32_t k = 0; k < s->count; k++) {
                if ((ix->unsafe[k >> 5] >> (k & 31)) & 1u) continue;
                int x0, x1, z0, z1;
                mc_fast_tight_cells(ix, &s->tris[k], &x0, &x1, &z0, &z1);
                const int tx0 = x0 >> MC_FAST_TRAV_SHIFT, tx1 = x1 >> MC_FAST_TRAV_SHIFT;
                const int tz0 = z0 >> MC_FAST_TRAV_SHIFT, tz1 = z1 >> MC_FAST_TRAV_SHIFT;
                const size_t nc = (size_t)(tx1 - tx0 + 1) * (size_t)(tz1 - tz0 + 1);
                if (nc <= MC_FAST_FINE_MAX_CELLS) continue;
                for (int cz = z0 >> 3; cz <= (z1 >> 3); cz++)
                    for (int cx = x0 >> 3; cx <= (x1 >> 3); cx++)
                        ix->coff[(size_t)cz * MC_FAST_COARSE_CELLS + (size_t)cx]++;
            }
            uint32_t ctot = 0;
            for (size_t i = 0; i < coarse_cells; i++) {
                const uint32_t c = ix->coff[i];
                ix->coff[i] = ctot;
                cur[i] = ctot;
                ctot += c;
            }
            ix->coff[coarse_cells] = ctot;
            for (int32_t k = 0; k < s->count; k++) {
                if ((ix->unsafe[k >> 5] >> (k & 31)) & 1u) continue;
                int x0, x1, z0, z1;
                mc_fast_tight_cells(ix, &s->tris[k], &x0, &x1, &z0, &z1);
                const int tx0 = x0 >> MC_FAST_TRAV_SHIFT, tx1 = x1 >> MC_FAST_TRAV_SHIFT;
                const int tz0 = z0 >> MC_FAST_TRAV_SHIFT, tz1 = z1 >> MC_FAST_TRAV_SHIFT;
                const size_t nc = (size_t)(tx1 - tx0 + 1) * (size_t)(tz1 - tz0 + 1);
                if (nc <= MC_FAST_FINE_MAX_CELLS) continue;
                for (int cz = z0 >> 3; cz <= (z1 >> 3); cz++)
                    for (int cx = x0 >> 3; cx <= (x1 >> 3); cx++) {
                        const size_t idx = (size_t)cz * MC_FAST_COARSE_CELLS + (size_t)cx;
                        ix->cent[cur[idx]++] = (uint16_t)k;
                    }
            }
            if (ix->ybounds) {
                const float *yb = ix->ybounds;
                for (size_t ci = 0; ci < coarse_cells; ci++) {
                    const uint32_t a = ix->coff[ci], b = ix->coff[ci + 1];
                    const uint32_t len = b - a;
                    if (len < 2) continue;
                    uint16_t *e = ix->cent + a;
                    for (uint32_t gap = len / 2; gap > 0; gap /= 2) {
                        for (uint32_t i = gap; i < len; i++) {
                            const uint16_t v = e[i];
                            const float vy = yb[2 * v + 1];
                            uint32_t j = i;
                            while (j >= gap && yb[2 * e[j - gap] + 1] < vy) {
                                e[j] = e[j - gap];
                                j -= gap;
                            }
                            e[j] = v;
                        }
                    }
                }
            }
            const size_t cym_bytes = ncell * sizeof(float);
            if (total_extra + cym_bytes <= MC_FAST_MEM_BUDGET && ix->ybounds) {
                if (ncell > ix->cell_ymax_cap) {
                    float *p = (float *)realloc(ix->cell_ymax, cym_bytes);
                    if (p) { ix->cell_ymax = p; ix->cell_ymax_cap = ncell; }
                    else ix->cell_ymax = NULL;
                }
                if (ix->cell_ymax) {
                    const float *yb = ix->ybounds;
                    for (size_t ci = 0; ci < ncell; ci++) {
                        float ym = -INFINITY;
                        const uint32_t a = ix->list_off[ci], b = ix->list_off[ci + 1];
                        for (uint32_t e = a; e < b; e++) {
                            const float y = yb[2 * (uint32_t)ix->list_ent[e] + 1];
                            if (y > ym) ym = y;
                        }
                        ix->cell_ymax[ci] = ym;
                    }
                }
            }
            const size_t ccym_bytes = coarse_cells * sizeof(float);
            if (total_extra + cym_bytes + ccym_bytes <= MC_FAST_MEM_BUDGET && ix->ybounds) {
                if (coarse_cells > ix->ccell_ymax_cap) {
                    float *p = (float *)realloc(ix->ccell_ymax, ccym_bytes);
                    if (p) { ix->ccell_ymax = p; ix->ccell_ymax_cap = coarse_cells; }
                    else ix->ccell_ymax = NULL;
                }
                if (ix->ccell_ymax) {
                    const float *yb = ix->ybounds;
                    for (size_t ci = 0; ci < coarse_cells; ci++) {
                        float ym = -INFINITY;
                        const uint32_t a = ix->coff[ci], b = ix->coff[ci + 1];
                        for (uint32_t e = a; e < b; e++) {
                            const float y = yb[2 * (uint32_t)ix->cent[e] + 1];
                            if (y > ym) ym = y;
                        }
                        ix->ccell_ymax[ci] = ym;
                    }
                }
            }
            free(cur);
            ix->lists_ok = 1;
        }
    }
    ix->tris = s->tris;
}

typedef struct {
    const mc_index_t *ix;
    int32_t count, full, k;
    int32_t tri_word;
    uint32_t tri_bits;
    int32_t trav, nwords;
    int32_t cp, cx, cz;
    int32_t mchunks;
    uint64_t wordmask[MC_FAST_MAX_CHUNKS];
    int32_t tight_cand;
    float margin;
    const float *ybounds;
    const uint32_t *tbits;
    const mc_fast_tri_t *compact;
} mc_scan_t;

static inline mc_scan_t mc_scan_base(int32_t slot, float xlo, float xhi, float zlo, float zhi)
{
    mc_scan_t q;
    memset(&q, 0, sizeof q);
    if (slot < 0) {         /* outside the map (room type -1): no triangles */
        q.full = 1;
        return q;
    }
    const mapcol_slot_t *s = &g_mapcol_slot[slot];
    const mc_index_t *ix = &s_index[slot];
    q.count = s->count;
    q.full = 1;
    if (!ix->tris || ix->tris != s->tris || ix->count != s->count ||
        isnan(xlo) || isnan(xhi) || isnan(zlo) || isnan(zhi))
        return q;
    q.full = 0;
    q.ix = ix;
    q.nwords = ix->words;
    q.mchunks = (ix->words + 63) / 64;
    q.compact = ix->compact_ok ? ix->compact : NULL;
    q.ybounds = ix->ybounds;
    return q;
}

static uint32_t s_trav_bits[MC_FAST_MAX_WORDS];
static uint64_t s_trav_rows[MC_FAST_MAX_CELLS];
#define MC_FAST_MAX_CHUNKS ((MC_FAST_MAX_WORDS + 63) / 64)

static void mc_fast_build_box(const mc_index_t *ix,
                              uint64_t rows[MC_FAST_MAX_CELLS],
                              uint32_t *out, uint64_t *wmask)
{
    const int32_t words = ix->words, swords = ix->swords, cells = ix->cells;
    const uint32_t *xbits = ix->bits;
    const uint32_t *zbits = ix->bits + (size_t)cells * (size_t)words;
    const uint64_t *xwm = ix->wmasks;
    const uint64_t *zwm = ix->wmasks + (size_t)cells * (size_t)swords;
    memset(out, 0, (size_t)words * sizeof *out);
    memset(wmask, 0, (size_t)((words + 63) / 64) * sizeof *wmask);
    for (int32_t r = 0; r < cells; r++) {
        uint64_t rb = rows[r];
        rows[r] = 0;
        if (!rb) continue;
        const uint32_t *zr = zbits + (size_t)r * (size_t)words;
        const uint64_t *zw = zwm + (size_t)r * (size_t)swords;
        if ((rb & (rb - 1)) == 0) {
            const int c = __builtin_ctzll(rb);
            const uint32_t *xc = xbits + (size_t)c * (size_t)words;
            const uint64_t *xw = xwm + (size_t)c * (size_t)swords;
            for (int32_t sw = 0; sw < swords; sw++) {
                uint64_t act = xw[sw] & zw[sw];
                while (act) {
                    const int b = __builtin_ctzll(act);
                    act &= act - 1;
                    const int32_t w = sw * 64 + b;
                    if (w >= words) break;
                    const uint32_t v = xc[w] & zr[w];
                    if (v) { out[w] |= v; wmask[w >> 6] |= (uint64_t)1 << (w & 63); }
                }
            }
            continue;
        }
        for (int32_t sw = 0; sw < swords; sw++) {
            uint64_t zact = zw[sw];
            if (!zact) continue;
            uint64_t xact = 0;
            for (uint64_t t = rb; t; t &= t - 1) {
                const int c = __builtin_ctzll(t);
                xact |= xwm[(size_t)c * (size_t)swords + (size_t)sw];
            }
            uint64_t act = xact & zact;
            while (act) {
                const int b = __builtin_ctzll(act);
                act &= act - 1;
                const int32_t w = sw * 64 + b;
                if (w >= words) break;
                uint32_t xu = 0;
                for (uint64_t t = rb; t; t &= t - 1) {
                    const int c = __builtin_ctzll(t);
                    xu |= xbits[(size_t)c * (size_t)words + (size_t)w];
                }
                const uint32_t v = xu & zr[w];
                if (v) { out[w] |= v; wmask[w >> 6] |= (uint64_t)1 << (w & 63); }
            }
        }
    }
    for (int32_t w = 0; w < words; w++) {
        if (ix->unsafe[w]) {
            out[w] |= ix->unsafe[w];
            wmask[w >> 6] |= (uint64_t)1 << (w & 63);
        }
    }
}

static inline void mc_fast_build_trav(const mc_index_t *ix,
                               uint64_t rows[MC_FAST_MAX_CELLS], uint64_t rowmask,
                               uint32_t *out, uint64_t *wmask,
                               const float *ybounds,
                               float ylo, float yhi, float margin)
{
    const int32_t words = ix->words;
    const int32_t cells = MC_FAST_TRAV_CELLS;
    memset(out, 0, (size_t)words * sizeof *out);
    memset(wmask, 0, (size_t)((words + 63) / 64) * sizeof *wmask);
    const uint32_t *off = ix->list_off;
    const uint16_t *ent = ix->list_ent;
    const float *const cym = ix->cell_ymax;
    const float *const ccym = ix->ccell_ymax;
    const uint32_t *const coff = ix->coff;
    const uint16_t *const cent = ix->cent;
    const uint64_t *const occ = ix->occ;
    uint64_t crows[MC_FAST_COARSE_CELLS];
    memset(crows, 0, sizeof crows);
    while (rowmask) {
        const int r = __builtin_ctzll(rowmask);
        rowmask &= rowmask - 1;
        uint64_t bits = rows[r];
        rows[r] = 0;
        if (!bits) continue;
        uint64_t cm = 0;
        if ((bits & (bits - 1)) == 0) {
            cm = (uint64_t)1 << (__builtin_ctzll(bits) >> MC_FAST_COARSE_SHIFT);
        } else {
            if (bits & UINT64_C(0x00000000000000ff)) cm |= 1u << 0;
            if (bits & UINT64_C(0x000000000000ff00)) cm |= 1u << 1;
            if (bits & UINT64_C(0x0000000000ff0000)) cm |= 1u << 2;
            if (bits & UINT64_C(0x00000000ff000000)) cm |= 1u << 3;
            if (bits & UINT64_C(0x000000ff00000000)) cm |= 1u << 4;
            if (bits & UINT64_C(0x0000ff0000000000)) cm |= 1u << 5;
            if (bits & UINT64_C(0x00ff000000000000)) cm |= 1u << 6;
            if (bits & UINT64_C(0xff00000000000000)) cm |= 1u << 7;
        }
        crows[r >> MC_FAST_COARSE_SHIFT] |= cm;
        uint64_t fb = bits & occ[r];
        while (fb) {
            const int c = __builtin_ctzll(fb);
            fb &= fb - 1;
            const size_t idx = (size_t)r * (size_t)cells + (size_t)c;
            if (cym && cym[idx] < ylo - margin) continue;
            const uint32_t a = off[idx], b = off[idx + 1];
            for (uint32_t e = a; e < b; e++) {
                const uint32_t k = ent[e];
                if (ybounds) {
                    if (ybounds[2 * k + 1] < ylo - margin) break;
                    if (ybounds[2 * k] > yhi + margin) continue;
                }
                out[k >> 5] |= UINT32_C(1) << (k & 31);
                wmask[k >> 11] |= (uint64_t)1 << ((k >> 5) & 63);
            }
        }
    }
    for (int cr = 0; cr < MC_FAST_COARSE_CELLS; cr++) {
        uint64_t cb = crows[cr];
        while (cb) {
            const int cx = __builtin_ctzll(cb);
            cb &= cb - 1;
            const size_t ci = (size_t)cr * MC_FAST_COARSE_CELLS + (size_t)cx;
            if (ccym && ccym[ci] < ylo - margin) continue;
            const uint32_t a = coff[ci], b = coff[ci + 1];
            for (uint32_t e = a; e < b; e++) {
                const uint32_t k = cent[e];
                if (ybounds) {
                    if (ybounds[2 * k + 1] < ylo - margin) break;
                    if (ybounds[2 * k] > yhi + margin) continue;
                }
                out[k >> 5] |= UINT32_C(1) << (k & 31);
                wmask[k >> 11] |= (uint64_t)1 << ((k >> 5) & 63);
            }
        }
    }
    for (int32_t w = 0; w < words; w++) {
        if (ix->unsafe[w]) {
            out[w] |= ix->unsafe[w];
            wmask[w >> 6] |= (uint64_t)1 << (w & 63);
        }
    }
}

static mc_scan_t mc_scan(int32_t slot, float xlo, float xhi, float zlo, float zhi)
{
    mc_scan_t q = mc_scan_base(slot, xlo, xhi, zlo, zhi);
    if (q.full) return q;
    const mc_index_t *ix = q.ix;
    const int x0 = mc_fast_axis_cell(ix, 0, xlo), x1 = mc_fast_axis_cell(ix, 0, xhi);
    const int z0 = mc_fast_axis_cell(ix, 1, zlo), z1 = mc_fast_axis_cell(ix, 1, zhi);
    q.k = 0;
    if (x1 < x0 || z1 < z0) {
        q.cp = 1; q.cx = 0; q.cz = 0; q.nwords = 0;
        return q;
    }
    if (x0 == x1 && z0 == z1) {
        q.cp = 1; q.cx = x0; q.cz = z0;
        return q;
    }
    q.trav = 1;
    q.tbits = s_trav_bits;
    uint64_t rows[MC_FAST_MAX_CELLS];
    memset(rows, 0, (size_t)ix->cells * sizeof rows[0]);
    const uint64_t xmask = (x1 >= 63 ? ~UINT64_C(0) : ((UINT64_C(1) << (x1 + 1)) - 1)) &
                           (~UINT64_C(0) << x0);
    for (int r = z0; r <= z1; r++) rows[r] = xmask;
    mc_fast_build_box(ix, rows, s_trav_bits, q.wordmask);
    return q;
}

static inline __attribute__((always_inline)) int mc_mark_line(uint64_t rows[MC_FAST_MAX_CELLS], uint64_t *rowmask,
                        int32_t cells, float x0, float y0, float x1, float y1)
{
    if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1)) return 0;
    const float ghi = (float)cells;
    if (x0 < 0.0f) x0 = 0.0f; else if (x0 > ghi) x0 = ghi;
    if (x1 < 0.0f) x1 = 0.0f; else if (x1 > ghi) x1 = ghi;
    if (y0 < 0.0f) y0 = 0.0f; else if (y0 > ghi) y0 = ghi;
    if (y1 < 0.0f) y1 = 0.0f; else if (y1 > ghi) y1 = ghi;
    int cx = (int)floorf(x0), cz = (int)floorf(y0);
    int ex = (int)floorf(x1), ez = (int)floorf(y1);
    if (cx >= cells) cx = cells - 1;
    if (cz >= cells) cz = cells - 1;
    if (ex >= cells) ex = cells - 1;
    if (ez >= cells) ez = cells - 1;
    *rowmask |= (uint64_t)1 << cz;
    rows[cz] |= (uint64_t)1 << cx;
    const float dgx = x1 - x0, dgz = y1 - y0;
    const int sx = dgx > 0.0f ? 1 : (dgx < 0.0f ? -1 : 0);
    const int sz = dgz > 0.0f ? 1 : (dgz < 0.0f ? -1 : 0);
    const float tsx = dgx != 0.0f ? (1.0f / fabsf(dgx)) : INFINITY;
    const float tsz = dgz != 0.0f ? (1.0f / fabsf(dgz)) : INFINITY;
    float tmx = dgx != 0.0f ? (((sx > 0 ? (float)(cx + 1) : (float)cx) - x0) / dgx) : INFINITY;
    float tmz = dgz != 0.0f ? (((sz > 0 ? (float)(cz + 1) : (float)cz) - y0) / dgz) : INFINITY;
    int guard = 0;
    const int guard_max = 4 * cells + 16;
    while ((cx != ex || cz != ez) && guard++ < guard_max) {
        if ((cx != ex) && (cz == ez || tmx <= tmz)) { cx += sx; tmx += tsx; }
        else { cz += sz; tmz += tsz; }
        rows[cz] |= (uint64_t)1 << cx;
        *rowmask |= (uint64_t)1 << cz;
    }
    return guard < guard_max;
}

/* Conservative segment prefilter for rays: clip the local x/z segment to the
 * continuous grid [0,cells]^2, walk three parallel copies offset by +/-1/8
 * cell (plus 1/8 cell end extensions), and take the listed triangles of the
 * visited cells.  The 1/8-cell margin is ~scale/2048 at the scale limit.
 * Degenerate/non-finite/oversized triangles are always ORed in. */
static inline mc_scan_t mc_scan_ray(int32_t slot, float lx, float ly, float lz,
                             float tdx, float tdy, float tdz,
                             float xlo, float xhi, float zlo, float zhi,
                             float ylo, float yhi)
{
    mc_scan_t q = mc_scan_base(slot, xlo, xhi, zlo, zhi);
    if (q.full) return q;
    const mc_index_t *ix = q.ix;
    const int32_t cells = MC_FAST_TRAV_CELLS, words = ix->words;
    q.trav = 1;
    q.tbits = s_trav_bits;
    q.k = 0;
    const int x0 = mc_fast_axis_cell(ix, 0, xlo), x1 = mc_fast_axis_cell(ix, 0, xhi);
    const int z0 = mc_fast_axis_cell(ix, 1, zlo), z1 = mc_fast_axis_cell(ix, 1, zhi);
    if (x1 < x0 || z1 < z0) {
        memset(s_trav_bits, 0, (size_t)words * sizeof s_trav_bits[0]);
        return q;
    }
    const float ex = spill32((long double)lx + tdx);
    const float ez = spill32((long double)lz + tdz);
    int use_trav = ix->lists_ok &&
                   isfinite(lx) && isfinite(ly) && isfinite(lz) &&
                   isfinite(tdx) && isfinite(tdy) && isfinite(tdz) &&
                   isfinite(ylo) && isfinite(yhi) &&
                   isfinite(ex) && isfinite(ez) &&
                   ix->inv[0] > 0.0f && ix->inv[1] > 0.0f &&
                   isfinite(ix->inv[0]) && isfinite(ix->inv[1]) &&
                   isfinite(ix->lo[0]) && isfinite(ix->lo[1]);
    float gx0 = 0.0f, gz0 = 0.0f, gx1 = 0.0f, gz1 = 0.0f;
    float tight_margin = 0.0f;
    if (use_trav) {
        const float inv_hi = ix->inv[0] > ix->inv[1] ? ix->inv[0] : ix->inv[1];
        const float cellw = 1.0f / inv_hi;
        float scale = 1.0f;
        float av;
        av = fabsf(lx); if (av > scale) scale = av;
        av = fabsf(lz); if (av > scale) scale = av;
        av = fabsf(ex); if (av > scale) scale = av;
        av = fabsf(ez); if (av > scale) scale = av;
        av = fabsf(tdx); if (av > scale) scale = av;
        av = fabsf(tdz); if (av > scale) scale = av;
        av = fabsf(ix->lo[0]); if (av > scale) scale = av;
        av = fabsf(ix->lo[1]); if (av > scale) scale = av;
        if (!(cellw > 0.0f) || !isfinite(cellw) || !isfinite(scale) ||
            scale > 256.0f * cellw)
            use_trav = 0;
        tight_margin = MC_FAST_MARGIN_CELLS * cellw;   /* traversal end extension */
        if (use_trav) {
            gx0 = (lx - ix->lo[0]) * ix->inv[0];
            gz0 = (lz - ix->lo[1]) * ix->inv[1];
            gx1 = (ex - ix->lo[0]) * ix->inv[0];
            gz1 = (ez - ix->lo[1]) * ix->inv[1];
            if (!isfinite(gx0) || !isfinite(gz0) || !isfinite(gx1) || !isfinite(gz1))
                use_trav = 0;
        }
    }
    uint64_t *rows = s_trav_rows;
    uint64_t rowmask = 0;
    if (use_trav) {
        const float loB = 0.0f, hiB = (float)cells;
        const float dgx = gx1 - gx0, dgz = gz1 - gz0;
        float ct0 = 0.0f, ct1 = 1.0f;
        int clip_ok = 1;
        if (dgx == 0.0f) {
            if (gx0 < loB || gx0 > hiB) clip_ok = 0;
        } else {
            float a = (loB - gx0) / dgx, b = (hiB - gx0) / dgx;
            if (a > b) { float tmp = a; a = b; b = tmp; }
            if (a > ct0) ct0 = a;
            if (b < ct1) ct1 = b;
            if (ct0 > ct1) clip_ok = 0;
        }
        if (dgz == 0.0f) {
            if (gz0 < loB || gz0 > hiB) clip_ok = 0;
        } else {
            float a = (loB - gz0) / dgz, b = (hiB - gz0) / dgz;
            if (a > b) { float tmp = a; a = b; b = tmp; }
            if (a > ct0) ct0 = a;
            if (b < ct1) ct1 = b;
            if (ct0 > ct1) clip_ok = 0;
        }
        if (!clip_ok) use_trav = 0;
        if (use_trav) {
            const float c0x = gx0 + dgx * ct0, c0z = gz0 + dgz * ct0;
            const float c1x = gx0 + dgx * ct1, c1z = gz0 + dgz * ct1;
            const float len = sqrtf(dgx * dgx + dgz * dgz);
            if (!(len > 0.0f) || !isfinite(len)) {
                use_trav = 0;
            } else {
                const float ux = dgx / len, uz = dgz / len;
                const float m = MC_FAST_MARGIN_CELLS;
                const float ax = c0x - ux * m, az = c0z - uz * m;
                const float bx = c1x + ux * m, bz = c1z + uz * m;
                use_trav = mc_mark_line(rows, &rowmask, cells, ax, az, bx, bz);
                if (!use_trav) {
                    while (rowmask) {
                        const int r = __builtin_ctzll(rowmask);
                        rowmask &= rowmask - 1;
                        rows[r] = 0;
                    }
                }
            }
        }
    }
    if (use_trav) {
        q.tight_cand = (ix->ybounds != NULL);
        q.margin = tight_margin;
        mc_fast_build_trav(ix, rows, rowmask, s_trav_bits, q.wordmask,
                           ix->ybounds, ylo, yhi, MC_FAST_Y_MARGIN_CELLS * (1.0f / (ix->inv[0] > ix->inv[1] ? ix->inv[0] : ix->inv[1])));
    } else {
        const uint64_t xmask = (x1 >= 63 ? ~UINT64_C(0) : ((UINT64_C(1) << (x1 + 1)) - 1)) &
                               (~UINT64_C(0) << x0);
        for (int r = z0; r <= z1; r++) rows[r] = xmask;
        mc_fast_build_box(ix, rows, s_trav_bits, q.wordmask);
    }
    return q;
}

static inline __attribute__((always_inline)) int32_t mc_scan_next(mc_scan_t *q)
{
    if (q->full) return q->k < q->count ? q->k++ : -1;
    if (q->cp) {
        while (!q->tri_bits) {
            if (q->k >= q->nwords) return -1;
            const mc_index_t *ix = q->ix;
            const int32_t w = q->k++;
            q->tri_word = w;
            const size_t base = (size_t)ix->cells * (size_t)ix->words;
            q->tri_bits = ix->bits[(size_t)q->cx * (size_t)ix->words + (size_t)w] &
                          ix->bits[base + (size_t)q->cz * (size_t)ix->words + (size_t)w];
            if (q->tri_bits) {
            }
        }
    } else {
        while (!q->tri_bits) {
            if (q->k >= q->mchunks) return -1;
            while (q->k < q->mchunks && q->wordmask[q->k] == 0) q->k++;
            if (q->k >= q->mchunks) return -1;
            const uint64_t m = q->wordmask[q->k];
            const int b = __builtin_ctzll(m);
            q->wordmask[q->k] = m & (m - 1);
            const int32_t w = q->k * 64 + b;
            if (w >= q->nwords) { q->k = q->mchunks; return -1; }
            q->tri_word = w;
            q->tri_bits = q->tbits[w];
            if (q->tri_bits) {
            }
        }
    }
    const uint32_t b = q->tri_bits;
    q->tri_bits = b & (b - 1);
    return q->tri_word * 32 + __builtin_ctz(b);
}
#endif /* VITA_MAPCOL_FAST */
#endif

static void mc_reserve(int slot, int32_t ntri, int32_t nfaces)
{
    mapcol_slot_t *s = &g_mapcol_slot[slot];
    if (ntri > s->cap) {
        s->tris = (mapcol_tri_t *)realloc(s->tris, (size_t)ntri * sizeof *s->tris);
        s->cap = ntri;
    }
    int32_t need = nfaces > 0 ? nfaces : 1;   /* record 0 seeds the AABB */
    if (need > s_copya_cap[slot]) {
        s_copya[slot] = (float (*)[6])realloc(s_copya[slot], (size_t)need * sizeof *s_copya[slot]);
        memset(s_copya[slot] + s_copya_cap[slot], 0, (size_t)(need - s_copya_cap[slot]) * sizeof *s_copya[slot]);
        s_copya_cap[slot] = need;
    }
}

/* FUN_0043289b(0, nfaces, slot) */
static void mc_build_slot(int slot, int32_t nfaces, int large_pad)
{
    mapcol_slot_t *s = &g_mapcol_slot[slot];
    int32_t kept = 0;
    for (int32_t i = 0; i < nfaces; i++) kept += s_faces[i].type != 4;
    mc_reserve(slot, kept, nfaces);
    s->count = 0;
    for (int32_t i = 0; i < nfaces; i++) {
        const mc_face_t *f = &s_faces[i];
        if (f->type == 4) continue;
        mapcol_tri_t *t = &s->tris[s->count];
        mc_tri_build(t, f->v[0], f->v[1], f->v[2], large_pad);
        t->type = f->type;
        t->_pad94 = 0;
        float *a = s_copya[slot][s->count];
        a[0] = t->vx[0]; a[1] = t->vx[1]; a[2] = t->vx[2];
        a[3] = t->vz[0]; a[4] = t->vz[1]; a[5] = t->vz[2];
        s->count++;
    }
    s->count2 = kept;
    float (*a)[6] = s_copya[slot];
    s->aabb[0] = s->aabb[3] = a[0][0];
    s->aabb[2] = s->aabb[5] = a[0][3];
    for (int32_t i = 0; i < nfaces; i++) {
        for (int k = 0; k < 3; k++) if (s->aabb[0] > a[i][k]) s->aabb[0] = a[i][k];
        for (int k = 0; k < 3; k++) if (s->aabb[3] < a[i][k]) s->aabb[3] = a[i][k];
        for (int k = 3; k < 6; k++) if (s->aabb[2] > a[i][k]) s->aabb[2] = a[i][k];
        for (int k = 3; k < 6; k++) if (s->aabb[5] < a[i][k]) s->aabb[5] = a[i][k];
    }
#ifdef VITA_MAPCOL_INDEX
    mc_index_build(slot);
#endif
}

int mapcol_load_x(int slot, const void *text, size_t len, int large_pad)
{
    if (slot < 0 || slot >= MAPCOL_SLOTS) return 0;
    for (int i = 0; i < MAPCOL_MAX_TRIS; i++) s_faces[i].type = 0;

    int st = -1;                                       /* [ebp-0x8] */
    int32_t nverts = 0, vread = 0, vtotal = 0;         /* -0x38, -0x20, -0x30 */
    int32_t nfaces = 0, fcnt = 0, ftotal = 0, vbase = 0; /* -0x18, -0xc, -0x24, -0x28 */
    int32_t fbase = 0, mlst = 0, mfaces = 0, mcount = 0, mmax = 0; /* -0x1c, -0x14, -0x34, -0x4, -0x10 */
    float top[16] = { 0 }, child[16] = { 0 }, cur[16];  /* -0x84, -0xc4, -0x1dc */
    int32_t types[50] = { 0 };                          /* -0x19c (0xc8 bytes to the next local) */
    mat4_identity(cur);

    mc_stream_t s = { (const unsigned char *)text, (const unsigned char *)text + len };
    char line[513];                   /* [512] stays NUL: a scan that runs off the line reads "" */
    const char *end = line + 512;
    line[512] = 0;
    while (mc_fgets(line, 512, &s)) {
        if (line[0] == '\r' || line[0] == '\n') continue;
        const char *p = line;
        while (*p == ' ') p++;
        if (st == -1) { if (!strncmp(p, "Frame ", 6)) st = 0; continue; }
        if (st == 0) { st = 1; continue; }
        if (st >= 1 && st <= 4) {             /* the root FrameTransformMatrix rows */
            for (int k = 0; k < 4; k++) {
                top[(st - 1) * 4 + k] = mc_atof(p);
                if (k != 3) p = mc_past(p, end, ',');
            }
            st++;
            continue;
        }
        if (st == 5) {
            if (!strncmp(p, "Frame ", 6)) { st = 6; mat4_identity(cur); }
            continue;
        }
        if (st == 6) { st = 7; continue; }
        if (st >= 7 && st <= 10) {            /* a child frame's rows: cur = child × cur */
            for (int k = 0; k < 4; k++) {
                child[(st - 7) * 4 + k] = mc_atof(p);
                if (k != 3) p = mc_past(p, end, ',');
            }
            if (++st == 11) mat4_mul(cur, child, cur);
            continue;
        }
        switch (st) {
        case 11:
            if (!strncmp(p, "Mesh ", 5)) st = 12;
            if (!strncmp(p, "Frame ", 6)) st = 6;
            break;
        case 12:                              /* vertex count; cur = cur × root, per Mesh */
            nverts = mc_atoi(p);
            vread = 0;
            st = 13;
            mat4_mul(cur, cur, top);
            break;
        case 13: {                            /* "x;y;z;," → D3DXVec3Transform × 0.2f */
            float v[3], o[4];
            for (int k = 0; k < 3; k++) { v[k] = mc_atof(p); p = mc_past(p, end, ';'); }
            vec3_transform(o, v, cur);
            if (vtotal < MAPCOL_MAX_VERTS) {
                s_vpool[vtotal][0] = spill32((long double)o[0] * k0p2);
                s_vpool[vtotal][1] = spill32((long double)o[1] * k0p2);
                s_vpool[vtotal][2] = spill32((long double)o[2] * k0p2);
            }
            vtotal++;
            if (++vread == nverts) st = 14;
            break;
        }
        case 14:
            nfaces = mc_atoi(p);
            if (nfaces > 0) { fcnt = 0; st = 15; g_mapcol_slot[slot].count2 = nfaces; }
            break;
        case 15:                              /* "3;a,b,c;," */
            p = mc_past(p, end, ';');
            for (int k = 0; k < 3; k++) {
                int32_t v = mc_atoi(p) + vbase;
                if (ftotal < MAPCOL_MAX_TRIS) s_faces[ftotal].v[k] = v;
                if (k != 2) p = mc_past(p, end, ',');
            }
            fcnt++;
            ftotal++;
            if (fcnt >= nfaces) { fcnt = 0; vbase += vread; st = 16; }
            break;
        case 16:
            st = 17;
            mlst = 0;
            break;
        case 17: {                            /* MeshMaterialList: count; nindices; indices */
            int32_t fi = fbase + fcnt, done = 0;
            do {
                int32_t val = mc_atoi(p);
                while (p < end && *p != ';' && *p != ',' && *p != '\r' && *p != '\n') p++;
                if (p >= end) break;          /* retail would read stale buffer bytes */
                const char c = p[1];
                p++;
                if (c == '\r' || c == '\n' || c == ' ') done = 1;
                if (mlst == 0) {
                    mlst = 1;
                } else if (mlst == 1) {
                    mlst = 2;
                    mfaces = val;
                    mcount = 0;
                    mmax = 0;
                    for (int32_t j = 0; j < nfaces; j++)
                        if (fbase + j < MAPCOL_MAX_TRIS) s_faces[fbase + j].type = 0;
                } else {
                    if (mmax < val) mmax = val;
                    fcnt++;
                    if (fi < MAPCOL_MAX_TRIS) s_faces[fi].type = val;
                    fi++;
                    if (fcnt >= mfaces) done = 2;
                }
            } while (done == 0);
            if (done == 2) st = 18;
            break;
        }
        case 18: {                            /* "{MaterialName}" per material index */
            const char c = *p;
            if (c == 0 || c == '\r' || c == '\n') break;
            const char *q = p;
            if (c != '{') { do q++; while (q < end && *q != '{'); }
            q = q < end ? q + 1 : q;
            if (mcount < 50) types[mcount] = mc_classify(q);
            mcount++;
            if (mmax != 0) { mmax--; break; }
            for (int32_t j = 0; j < nfaces; j++) {
                mc_face_t *f = &s_faces[fbase + j];
                if (fbase + j < MAPCOL_MAX_TRIS) f->type = (f->type >= 0 && f->type < 50) ? types[f->type] : 0;
            }
            fbase += nfaces;
            fcnt = 0;
            st = 5;
            break;
        }
        default:                              /* 0x4727c2 (no state reaches it) */
            mc_atoi(p);
            if (++fcnt >= nfaces) { fcnt = 0; st = 5; }
            break;
        }
    }
    mc_build_slot(slot, ftotal < MAPCOL_MAX_TRIS ? ftotal : MAPCOL_MAX_TRIS, large_pad);
    return 1;
}

/* ───── the queries ─────────────────────────────────────────────────────── */

/* The probe's floor cell: (v − 20) / −40 truncated, clamped to 0..14. */
static int mc_cell(float x, float z)
{
    int cx = x87_ftol(((long double)x - k20) / km40);
    int cz = x87_ftol(((long double)z - k20) / km40);
    if (cx < 0) cx = 0;
    if (cx >= 14) cx = 14;
    if (cz < 0) cz = 0;
    if (cz >= 14) cz = 14;
    return cz * FLOOR_GRID_STRIDE + cx;
}

static float mc_wrap(float v)
{
    while (v > k20) v = spill32((long double)v - k40);
    while (v < km20) v = spill32((long double)v + k40);
    return v;
}

/* the winning triangle's normal: cross of its edges AB, BC; unit, y negated */
static void mc_normal(const mapcol_tri_t *t, mapcol_hit_t *out)
{
    const float n0 = spill32((long double)t->ey[0] * t->ez[1] - (long double)t->ey[1] * t->ez[0]);
    const float n1 = spill32((long double)t->ex[1] * t->ez[0] - (long double)t->ez[1] * t->ex[0]);
    const float n2 = spill32((long double)t->ey[1] * t->ex[0] - (long double)t->ey[0] * t->ex[1]);
    out->n[0] = n0; out->n[1] = n1; out->n[2] = n2;
    const float len2 = spill32(((long double)n2 * n2 + (long double)n1 * n1) + (long double)n0 * n0);
    const float len = spill32(sqrt((double)len2));   /* CRT sqrt 0x5031e4 */
    out->n[0] = spill32((long double)out->n[0] / len);
    out->n[1] = spill32(-((long double)out->n[1] / len));
    out->n[2] = spill32((long double)out->n[2] / len);
}

/* RotY(−rot) about the object origin: T(p)·R·T(−p), as the D3DX calls build it */
#ifdef VITA_MAPCOL_FAST
#define MC_ROT_CACHE_N 16
typedef struct {
    uint32_t key;
    int valid;
    float r[16];    /* mat4_rotation_y(out, -rot) as called by D3DX */
    float ri[16];   /* mat4_mul(out, r, identity): the ray path's matrix */
} mc_rot_cache_t;
static mc_rot_cache_t s_rot_cache[MC_ROT_CACHE_N];

static const mc_rot_cache_t *mc_rot_lookup(float rot)
{
    uint32_t key;
    memcpy(&key, &rot, sizeof key);
    const unsigned idx = (unsigned)((key * UINT32_C(2654435761)) >> 28) & (MC_ROT_CACHE_N - 1);
    mc_rot_cache_t *e = &s_rot_cache[idx];
    if (e->valid && e->key == key) return e;
    float m[16], r[16];
    mat4_translation(m, 0.0f, 0.0f, 0.0f);
    mat4_rotation_y(r, -rot);
    mat4_mul(m, r, m);
    memcpy(e->r, r, sizeof r);
    memcpy(e->ri, m, sizeof m);
    e->key = key;
    e->valid = 1;
    return e;
}
#endif

static void mc_unrotate(float rot, float *lx, float *ly, float *lz)
{
#ifdef VITA_MAPCOL_FAST
    const mc_rot_cache_t *e = mc_rot_lookup(rot);
    float m[16], t[16];
    mat4_translation(m, -*lx, -*ly, -*lz);
    mat4_mul(m, e->r, m);
    mat4_translation(t, *lx, *ly, *lz);
    mat4_mul(m, t, m);
    *lx = spill32((long double)m[12] + *lx);
    *ly = spill32((long double)m[13] + *ly);
    *lz = spill32((long double)m[14] + *lz);
#else
    float m[16], r[16], t[16];
    mat4_translation(m, -*lx, -*ly, -*lz);
    mat4_rotation_y(r, -rot);
    mat4_mul(m, r, m);
    mat4_translation(t, *lx, *ly, *lz);
    mat4_mul(m, t, m);
    *lx = spill32((long double)m[12] + *lx);
    *ly = spill32((long double)m[13] + *ly);
    *lz = spill32((long double)m[14] + *lz);
#endif
}

static int mc_excluded(int32_t type)   /* 15, 8..11, 16, 12..14 */
{
    return type == 15 || (type >= 8 && type <= 14) || type == 16;
}

static int mc_edges_xz(const mapcol_tri_t *t, float lx, float lz)
{
    for (int j = 0; j < 3; j++)
        if (((long double)lz - t->vz[j]) * t->ex[j] - ((long double)lx - t->vx[j]) * t->ez[j] < 0) return 0;
    return 1;
}

int mapcol_ground(float a1, float a2, float a3, mapcol_hit_t *out)
{
    /* Stage palette mode and wall-pass flag are invariant for the
     * duration of a query (no writes happen in this function).  Read them
     * once instead of on every pass/object/triangle iteration. */
    const int32_t mc_maptype_cached = mapcol_maptype();
    const int32_t mc_wallpass_cached = g_mapcol_wall_pass;
#define MC_MAPT() mc_maptype_cached
#define MC_WALLPASS() mc_wallpass_cached
    float off_x = 0.0f, off_z = 0.0f;                  /* [ebp-0x24], [ebp-0x20] */
    const floor_room_t *cell = &g_floor_rooms[mc_cell(a1, a3)];
    int32_t obj = cell->type, slot = cell->type;       /* [ebp-0x1c], [ebp-0x10] */
    if (MC_MAPT() >= 1 && g_floor_c148 == 0) {
        a1 = mc_wrap(a1);
        a3 = mc_wrap(a3);
        float t;
        switch (cell->pat) {
        case 1: t = a1; a1 = a3; a3 = -t; break;
        case 2: a3 = -a3; a1 = -a1; break;
        case 3: t = a1; a1 = -a3; a3 = t; break;
        default: break;
        }
    }

    for (int pass = 0;; ) {                            /* [ebp-0xc] */
        float best = km10000;                          /* [ebp-0x28] */
        int32_t best_slot = 0, best_tri = 0;           /* [ebp-0x34], [ebp-0x14] */
        out->flag = 0;
        const int32_t maptype = MC_MAPT();
        int32_t nobj = 1;
        if (maptype == 0) nobj = g_mapcol_objs.n1 + g_mapcol_objs.n2;
        else if (g_mapcol_movers.on[0] > 0) nobj = g_mapcol_movers.on[0] + 1;

        for (int32_t i = 0; i < nobj; i++) {
            const int32_t mt = MC_MAPT();
            if (mt == 0) {
                if (i >= g_mapcol_objs.n1) { obj = i - g_mapcol_objs.n1 + 5; slot = g_mapcol_objs.slot[obj]; }
                else { obj = i; slot = g_mapcol_objs.slot[i]; }
            } else if (i > 0) {
                slot = obj = g_mapcol_movers.slot[i];
            } else if (g_floor_c148 == 1) {
                slot = g_floor_rooms[FLOOR_GRID_STRIDE + 1].type;   /* DAT_073e04ac */
                obj = 0;
            }   /* else: obj/slot as left (the cell's, or the last pass's last object) */
            float yoff = 0.0f;                         /* [ebp-0x38] */
            float lx = spill32(((long double)a1 - g_mapcol_objs.x[obj]) + off_x);
            float ly = spill32((long double)a2 - g_mapcol_objs.y[obj]);
            float lz = spill32(((long double)a3 - g_mapcol_objs.z[obj]) + off_z);
            if (mt > 0) {
                if (i == 0) {
                    if (g_floor_c148 == 1) {
                        lx = spill32((long double)lx + k40);
                        lz = spill32((long double)lz + k40);
                    }
                } else {
                    if (g_mapcol_movers.on[i] == 0) {
                        continue;
                    }
                    if (g_mapcol_movers.on[0] > 10 &&
                        ((long double)g_mapcol_movers.x[i] - k3 > a1 || (long double)g_mapcol_movers.x[i] + k3 < a1 ||
                         (long double)g_mapcol_movers.z[i] - k3 > a3 || (long double)g_mapcol_movers.z[i] + k3 < a3))
                        continue;
                    lx = spill32((long double)a1 - g_mapcol_movers.x[i]);
                    ly = spill32((long double)a2 - g_mapcol_movers.y[i]);
                    lz = spill32((long double)a3 - g_mapcol_movers.z[i]);
                    yoff = g_mapcol_movers.y[i];
                }
            }
            {
                const float rot = g_mapcol_objs.rot[obj];
#ifdef VITA_MAPCOL_SKIP_ZERO_ROT
                if (rot != 0.0f) mc_unrotate(rot, &lx, &ly, &lz);
#else
                mc_unrotate(rot, &lx, &ly, &lz);
#endif
            }
            ly = spill32((long double)ly + k1p5);

            const mapcol_slot_t *s = &g_mapcol_slot[slot];
            if (s->aabb[0] > lx || s->aabb[3] < lx || s->aabb[2] > lz || s->aabb[5] < lz) {
                continue;
            }
#ifdef VITA_MAPCOL_INDEX
            mc_scan_t q = mc_scan(slot, lx, lx, lz, lz);
            for (int32_t k; (k = mc_scan_next(&q)) >= 0; ) {
#else
            for (int32_t k = 0; k < s->count; k++) {
#endif
#ifdef VITA_MAPCOL_FAST
                const mc_fast_tri_t *ft = q.compact ? &q.compact[k] : NULL;
                const mapcol_tri_t *t = ft ? NULL : &s->tris[k];
                const float *bmin = ft ? ft->bmin : t->bmin;
                const float *bmax = ft ? ft->bmax : t->bmax;
                const int32_t ttype = ft ? ft->type : t->type;
                if (bmin[0] > lx || bmax[0] < lx || bmin[1] > ly || bmax[1] < ly ||
                    bmin[2] > lz || bmax[2] < lz)
                    continue;
                if (MC_WALLPASS() == 0 && ttype == 7) continue;
                if (ft ? ((ft->flags & MC_FAST_FLAG_EXCLUDED) != 0) : mc_excluded(ttype)) continue;
                const float *plane = ft ? ft->plane : t->plane;
                if (ttype == 5 || ttype == 6) {
                    const float sd = spill32(((((long double)ly + k1p5) * plane[1] + (long double)lz * plane[2]) +
                                              (long double)lx * plane[0]) + plane[3]);
                    if (!(sd > 0.0f)) continue;
                    const mapcol_tri_t *tt = ft ? &s->tris[k] : t;
                    if (!mc_edges_xz(tt, lx, lz)) continue;
                    if (tt->plane[1] != 0.0f)
                        out->slope_h = spill32(-((((long double)lz * tt->plane[2] + (long double)lx * tt->plane[0]) +
                                                  tt->plane[3]) / tt->plane[1]));
                    if (ttype == 5) { if ((long double)ly - k1p5 < out->slope_h) out->flag = 1; }
                    else out->flag = 2;
                    continue;
                }
                const float sd = spill32((((long double)lz * plane[2] + (long double)ly * plane[1]) +
                                          (long double)lx * plane[0]) + plane[3]);
                if (!(sd > 0.0f)) continue;
                {
                    const mapcol_tri_t *tt = ft ? &s->tris[k] : t;
                    if (!mc_edges_xz(tt, lx, lz)) continue;
                    if (tt->plane[1] == 0.0f) continue;
                    const float h = spill32((long double)yoff - (((long double)lz * tt->plane[2] + (long double)lx * tt->plane[0]) +
                                                                  tt->plane[3]) / tt->plane[1]);
                    if (best < h) { best = h; best_slot = slot; best_tri = k; }
                }
#else
                const mapcol_tri_t *t = &s->tris[k];
                if (t->bmin[0] > lx || t->bmax[0] < lx || t->bmin[1] > ly || t->bmax[1] < ly ||
                    t->bmin[2] > lz || t->bmax[2] < lz)
                    continue;
                if (MC_WALLPASS() == 0 && t->type == 7) continue;
                if (mc_excluded(t->type)) continue;
                if (t->type == 5 || t->type == 6) {
                    const float sd = spill32(((((long double)ly + k1p5) * t->plane[1] + (long double)lz * t->plane[2]) +
                                              (long double)lx * t->plane[0]) + t->plane[3]);
                    if (!(sd > 0.0f) || !mc_edges_xz(t, lx, lz)) continue;
                    if (t->plane[1] != 0.0f)
                        out->slope_h = spill32(-((((long double)lz * t->plane[2] + (long double)lx * t->plane[0]) +
                                                  t->plane[3]) / t->plane[1]));
                    if (t->type == 5) { if ((long double)ly - k1p5 < out->slope_h) out->flag = 1; }
                    else out->flag = 2;
                    continue;
                }
                const float sd = spill32((((long double)lz * t->plane[2] + (long double)ly * t->plane[1]) +
                                          (long double)lx * t->plane[0]) + t->plane[3]);
                if (!(sd > 0.0f) || !mc_edges_xz(t, lx, lz)) continue;
                if (t->plane[1] == 0.0f) continue;
                const float h = spill32((long double)yoff - (((long double)lz * t->plane[2] + (long double)lx * t->plane[0]) +
                                                              t->plane[3]) / t->plane[1]);
                if (best < h) { best = h; best_slot = slot; best_tri = k; }
#endif
            }
        }

        /* 0x43352a: pass 0 needs ground within 5 below; passes 1 and 2 are discarded;
         * pass 3 (= pass 0's offsets) and pass 4 take any ground */
        int ok = 0;
        if (pass == 0) {
            if ((long double)a2 - k5 < best) ok = 1;
            else { pass = 1; off_x = k0p001; off_z = 0.0f; }
        } else {
            pass++;
            if (pass == 2) { off_x = k0p001; off_z = k0p001; }
            else if (pass == 3) { off_x = 0.0f; off_z = 0.0f; }
            else if (best != km10000) ok = 1;
            else if (pass != 4) return 0;
            else { off_x = k0p001; off_z = k0p001; }
        }
        if (ok) {
            out->slot = best_slot;
            out->height = best;
            out->tri = best_tri;
            const mapcol_tri_t *t = &g_mapcol_slot[best_slot].tris[best_tri];
            mc_normal(t, out);
            for (int k = 0; k < 4; k++) out->plane[k] = t->plane[k];
            return 1;
        }
    }
#undef MC_MAPT
#undef MC_WALLPASS
}

static float mc_abs(float v) { return v >= 0.0f ? v : -v; }   /* fcomp 0; jae keep */

int mapcol_ray(float px, float py, float pz, float dx, float dy, float dz, float *frac, mapcol_hit_t *out)
{
    const int32_t mc_maptype_cached = mapcol_maptype();
    const int32_t mc_wallpass_cached = g_mapcol_wall_pass;
#define MC_MAPT() mc_maptype_cached
#define MC_WALLPASS() mc_wallpass_cached
    const floor_room_t *cell = &g_floor_rooms[mc_cell(px, pz)];
    const int32_t maptype = MC_MAPT();
    int32_t obj = cell->type, slot = cell->type;       /* ebx, [ebp-0x1c] */
    if (maptype >= 1 && g_floor_c148 == 0) {
        float q = spill32((long double)(x87_ftol(px) / 40));
        px = spill32((long double)px - (long double)q * k40);
        q = spill32((long double)(x87_ftol(pz) / 40));
        pz = spill32((long double)pz - (long double)q * k40);
        px = mc_wrap(px);
        pz = mc_wrap(pz);
        float t;
        switch (cell->pat) {
        case 1: t = px; px = pz; pz = -t; t = dx; dx = dz; dz = -t; break;
        case 2: pz = -pz; dz = -dz; px = -px; dx = -dx; break;
        case 3: t = px; px = -pz; pz = t; t = dx; dx = -dz; dz = t; break;
        default: break;
        }
    }

    float best = k1000;                                /* [ebp-0x8] */
    int32_t best_slot = 0, best_tri = 0, best_obj = 0; /* -0x40, -0x30, -0xc */
    int32_t nobj = 1, house_extra = 0;                 /* -0x24, -0x3c */
    if (maptype == 0) nobj = g_mapcol_objs.n1 + g_mapcol_objs.n2;
    else if (g_mapcol_movers.on[0] > 0) nobj = g_mapcol_movers.on[0] + 1;
    const float sdx = dx, sdy = dy, sdz = dz;          /* -0x48, -0x34, -0x50 */
    if (nobj == 0) return 0;

    for (int32_t i = 0; i < nobj; i++) {
        const int32_t mt = MC_MAPT();
        if (mt == 0) {
            if (i >= 1) house_extra = 1;
            if (i >= g_mapcol_objs.n1) { obj = i - g_mapcol_objs.n1 + 5; slot = g_mapcol_objs.slot[obj]; }
            else { obj = i; slot = g_mapcol_objs.slot[i]; }
        } else if (i > 0) {
            slot = obj = g_mapcol_movers.slot[i];
            if (g_mapcol_movers.on[0] > 10 &&
                ((long double)g_mapcol_movers.x[i] - k3 > px || (long double)g_mapcol_movers.x[i] + k3 < px ||
                 (long double)g_mapcol_movers.z[i] - k3 > pz || (long double)g_mapcol_movers.z[i] + k3 < pz))
                continue;
        } else if (g_floor_c148 == 1) {
            slot = g_floor_rooms[FLOOR_GRID_STRIDE + 1].type;
            obj = 0;
        }
        float lx = spill32((long double)px - g_mapcol_objs.x[obj]);
        float ly = spill32((long double)py - g_mapcol_objs.y[obj]);
        float lz = spill32((long double)pz - g_mapcol_objs.z[obj]);
        if (mt > 0) {
            if (i == 0) {
                if (g_floor_c148 == 1) {
                    lx = spill32((long double)lx + k40);
                    lz = spill32((long double)lz + k40);
                }
            } else {
                if (g_mapcol_movers.on[i] == 0) {
                    continue;
                }
                lx = spill32((long double)px - g_mapcol_movers.x[i]);
                ly = spill32((long double)py - g_mapcol_movers.y[i]);
                lz = spill32((long double)pz - g_mapcol_movers.z[i]);
            }
        }
        float tdx = sdx, tdy = sdy, tdz = sdz;
        if (g_mapcol_objs.rot[obj] != 0.0f) {         /* p·R and d·R through the D3DX calls */
#ifdef VITA_MAPCOL_FAST
            const mc_rot_cache_t *e = mc_rot_lookup(g_mapcol_objs.rot[obj]);
            float m[16], t[16];
            mat4_translation(t, lx, ly, lz);
            mat4_mul(m, t, e->ri);
            lx = m[12]; ly = m[13]; lz = m[14];
            mat4_translation(t, sdx, sdy, sdz);
            mat4_mul(m, t, e->ri);
            tdx = m[12]; tdy = m[13]; tdz = m[14];
#else
            float m[16], r[16], t[16];
            mat4_translation(m, 0.0f, 0.0f, 0.0f);
            mat4_rotation_y(r, -g_mapcol_objs.rot[obj]);
            mat4_mul(m, r, m);
            mat4_translation(t, lx, ly, lz);
            mat4_mul(m, t, m);
            lx = m[12]; ly = m[13]; lz = m[14];
            mat4_translation(m, 0.0f, 0.0f, 0.0f);
            mat4_rotation_y(r, -g_mapcol_objs.rot[obj]);
            mat4_mul(m, r, m);
            mat4_translation(t, sdx, sdy, sdz);
            mat4_mul(m, t, m);
            tdx = m[12]; tdy = m[13]; tdz = m[14];
#endif
        }
        const float ax = mc_abs(tdx), ay = mc_abs(tdy), az = mc_abs(tdz);
        const float xhi = spill32((long double)ax + lx), xlo = spill32((long double)lx - ax);
        const float yhi = spill32((long double)ay + ly), ylo = spill32((long double)ly - ay);
        const float zhi = spill32((long double)az + lz), zlo = spill32((long double)lz - az);

        const mapcol_slot_t *s = &g_mapcol_slot[slot];
        if (s->aabb[0] > xhi || s->aabb[3] < xlo || s->aabb[2] > zhi || s->aabb[5] < zlo) {
            continue;
        }
#ifdef VITA_MAPCOL_INDEX
#ifdef VITA_MAPCOL_FAST
        mc_scan_t q = mc_scan_ray(slot, lx, ly, lz, tdx, tdy, tdz, xlo, xhi, zlo, zhi, ylo, yhi);
#else
        mc_scan_t q = mc_scan(slot, xlo, xhi, zlo, zhi);
#endif
        for (int32_t k; (k = mc_scan_next(&q)) >= 0; ) {
#else
        for (int32_t k = 0; k < s->count; k++) {
#endif
#ifdef VITA_MAPCOL_FAST
            const mc_fast_tri_t *ft = q.compact ? &q.compact[k] : NULL;
            const mapcol_tri_t *t = ft ? NULL : &s->tris[k];
            const int32_t ttype = ft ? (int32_t)ft->type : t->type;
            if (MC_WALLPASS() == 0 && ttype == 7) continue;
            {
                const float *bmin = ft ? ft->bmin : t->bmin;
                const float *bmax = ft ? ft->bmax : t->bmax;
                if (bmin[0] > xhi || bmax[0] < xlo || bmin[2] > zhi || bmax[2] < zlo ||
                    bmin[1] > yhi || bmax[1] < ylo)
                    continue;
            }
            if (!house_extra && (ft ? ((ft->flags & (MC_FAST_FLAG_SLOPE | MC_FAST_FLAG_EXCLUDED)) != 0)
                                    : (ttype == 5 || ttype == 6 || mc_excluded(ttype))))
                continue;
            const float *plane = ft ? ft->plane : t->plane;
            const float sd = spill32((((long double)lx * plane[0] + (long double)lz * plane[2]) +
                                      (long double)ly * plane[1]) + plane[3]);
            if (sd < 0.0f) continue;
            if (((long double)tdx * plane[0] + (long double)tdy * plane[1]) + (long double)tdz * plane[2] >= 0)
                continue;
            const mapcol_tri_t *tt = ft ? &s->tris[k] : t;
            int j = 0;
            for (; j < 3; j++) {
                const long double e =
                    ((long double)tdy * tt->ez[j] - (long double)tdz * tt->ey[j]) * ((long double)lx - tt->vx[j]) +
                    ((long double)tdx * tt->ey[j] - (long double)tdy * tt->ex[j]) * ((long double)lz - tt->vz[j]) +
                    ((long double)tdz * tt->ex[j] - (long double)tdx * tt->ez[j]) * ((long double)ly - tt->vy[j]);
                if (e < 0) break;
            }
            if (j != 3) continue;
            const float fr = spill32(-((long double)sd / ((((long double)tdy * plane[1]) + (long double)tdz * plane[2]) +
                                                          (long double)tdx * plane[0])));
            if (fr > k1) continue;
            if (!(best > fr)) continue;
            best = fr; best_slot = slot; best_tri = k; best_obj = i;
#else
            const mapcol_tri_t *t = &s->tris[k];
            if (MC_WALLPASS() == 0 && t->type == 7) continue;
            if (t->bmin[0] > xhi || t->bmax[0] < xlo || t->bmin[2] > zhi || t->bmax[2] < zlo ||
                t->bmin[1] > yhi || t->bmax[1] < ylo)
                continue;
            if (!house_extra && (t->type == 5 || t->type == 6 || mc_excluded(t->type))) continue;
            const float sd = spill32((((long double)lx * t->plane[0] + (long double)lz * t->plane[2]) +
                                      (long double)ly * t->plane[1]) + t->plane[3]);
            if (sd < 0.0f) continue;
            if (((long double)tdx * t->plane[0] + (long double)tdy * t->plane[1]) + (long double)tdz * t->plane[2] >= 0)
                continue;
            int j = 0;
            for (; j < 3; j++) {
                const long double e =
                    ((long double)tdy * t->ez[j] - (long double)tdz * t->ey[j]) * ((long double)lx - t->vx[j]) +
                    ((long double)tdx * t->ey[j] - (long double)tdy * t->ex[j]) * ((long double)lz - t->vz[j]) +
                    ((long double)tdz * t->ex[j] - (long double)tdx * t->ez[j]) * ((long double)ly - t->vy[j]);
                if (e < 0) break;
            }
            if (j != 3) continue;
            const float fr = spill32(-((long double)sd / ((((long double)tdy * t->plane[1]) + (long double)tdz * t->plane[2]) +
                                                          (long double)tdx * t->plane[0])));
            if (fr > k1) continue;
            if (!(best > fr)) continue;
            best = fr; best_slot = slot; best_tri = k; best_obj = i;
#endif
        }
    }
    if (best == k1000) return 0;
    *frac = best;
    out->tri = best_tri;
    out->slot = best_slot;
    out->obj = best_obj;
    const mapcol_tri_t *t = &g_mapcol_slot[best_slot].tris[best_tri];
    mc_normal(t, out);
    for (int k = 0; k < 4; k++) out->plane[k] = t->plane[0];
    return 1;
#undef MC_MAPT
#undef MC_WALLPASS
}
