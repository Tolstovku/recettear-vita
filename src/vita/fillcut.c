#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#include "fillcut.h"

fillcut_stats g_fillcut_stats;

#ifndef FILLCUT_TEXINFO_ENTRIES
#define FILLCUT_TEXINFO_ENTRIES 1024
#endif
static struct {
    const void *data;
    fillcut_texinfo info;
    uint8_t used;
} g_fillcut_texinfo[FILLCUT_TEXINFO_ENTRIES];
static unsigned g_fillcut_texinfo_count;

void fillcut_stats_reset(void)
{
    memset(&g_fillcut_stats, 0, sizeof g_fillcut_stats);
}

const fillcut_stats *fillcut_stats_get(void)
{
    return &g_fillcut_stats;
}

void fillcut_note_draw(int path, int blend, int cls, uint64_t triangles,
                       int large, int refuse_reason)
{
    fillcut_stats *s = &g_fillcut_stats;
    if (cls < 0 || cls >= FILLCUT_CLASS_COUNT) cls = FILLCUT_CLASS_UNKNOWN;
    if (path < 0 || path >= FILLCUT_PATH_COUNT) path = FILLCUT_PATH_STOCK;
    s->draws++;
    s->triangles += triangles;
    switch (path) {
    case FILLCUT_PATH_KEEP:
        if (blend >= 0 && blend < SURFACE_PROGRAMS) {
            s->keep_draws[blend]++;
            s->keep_triangles[blend] += triangles;
        }
        break;
    case FILLCUT_PATH_TINT:
        s->tint_draws++;
        s->tint_triangles += triangles;
        break;
    case FILLCUT_PATH_TEXTURE:
        s->texture_draws++;
        s->texture_triangles += triangles;
        break;
    default:
        s->stock_draws++;
        s->stock_triangles += triangles;
        break;
    }
    s->class_draws[cls][path]++;
    s->class_triangles[cls][path] += triangles;
    if (large) {
        s->large_draws++;
        if (path == FILLCUT_PATH_STOCK) {
            s->large_refused++;
            if (refuse_reason > 0 && refuse_reason < FILLCUT_REFUSE_COUNT)
                s->refuse[refuse_reason]++;
            else
                s->refuse[FILLCUT_REFUSE_BLEND_NOOP_PROOF]++;
        }
    }
}

void fillcut_note_drop(uint64_t triangles, int cls)
{
    if (cls < 0 || cls >= FILLCUT_CLASS_COUNT) cls = FILLCUT_CLASS_UNKNOWN;
    g_fillcut_stats.dropped_triangles += triangles;
}

void fillcut_note_water(int path, int waterdrawcode, const float scale[3],
                        const float bias[3], float alpha)
{
    fillcut_stats *s = &g_fillcut_stats;
    s->water_seen = 1;
    s->water_draws++;
    if (path == FILLCUT_PATH_STOCK) s->water_stock_draws++;
    s->water_path = path;
    s->waterdrawcode = waterdrawcode;
    for (int k = 0; k < 3; k++) {
        s->water_scale[k] = scale ? scale[k] : 0.0f;
        s->water_bias[k] = bias ? bias[k] : 0.0f;
    }
    s->water_alpha = alpha;
}

const char *fillcut_refuse_name(int reason)
{
    switch (reason) {
    case FILLCUT_REFUSE_NONE: return "none";
    case FILLCUT_REFUSE_DISABLED_PART: return "disabled_part";
    case FILLCUT_REFUSE_PROGRAM_MISSING: return "program_missing";
    case FILLCUT_REFUSE_TARGET_ALPHA: return "target_alpha";
    case FILLCUT_REFUSE_DEPTH_WRITE: return "depth_write";
    case FILLCUT_REFUSE_TEXTURE_UNPROVEN: return "texture_unproven";
    case FILLCUT_REFUSE_BORDER: return "border_mode";
    case FILLCUT_REFUSE_MIPS: return "mips";
    case FILLCUT_REFUSE_VERTEX_ALPHA: return "vertex_alpha";
    case FILLCUT_REFUSE_BLEND_NOOP_PROOF: return "blend_noop_proof";
    case FILLCUT_REFUSE_HAZE: return "haze";
    case FILLCUT_REFUSE_BIAS: return "bias";
    case FILLCUT_REFUSE_SCALE_NOT_CONSTANT: return "scale_not_constant";
    case FILLCUT_REFUSE_NO_GRID: return "no_grid";
    case FILLCUT_REFUSE_GRID_NOT_SAFE: return "grid_not_safe";
    default: return "unknown";
    }
}

const char *fillcut_path_name(int path)
{
    switch (path) {
    case FILLCUT_PATH_KEEP: return "keep";
    case FILLCUT_PATH_TINT: return "tint";
    case FILLCUT_PATH_TEXTURE: return "texture";
    case FILLCUT_PATH_STOCK: return "stock";
    default: return "unknown";
    }
}

/* Pointer hash over the entry array: 0 = empty, else entry index + 1.
 * Rebuilt when an entry is forgotten (rare: texture free). */
#define FILLCUT_TEXINFO_HASH 2048u
static uint16_t g_fillcut_hash[FILLCUT_TEXINFO_HASH];

static unsigned fillcut_hash_slot(const void *data)
{
    uint32_t x = (uint32_t)((uintptr_t)data >> 4) * 2654435761u;
    return x >> 21;
}

static void fillcut_hash_add(unsigned entry)
{
    unsigned h = fillcut_hash_slot(g_fillcut_texinfo[entry].data);
    while (g_fillcut_hash[h]) h = (h + 1u) & (FILLCUT_TEXINFO_HASH - 1u);
    g_fillcut_hash[h] = (uint16_t)(entry + 1u);
}

static int fillcut_hash_find(const void *data)
{
    unsigned h = fillcut_hash_slot(data);
    while (g_fillcut_hash[h]) {
        unsigned e = g_fillcut_hash[h] - 1u;
        if (g_fillcut_texinfo[e].data == data) return (int)e;
        h = (h + 1u) & (FILLCUT_TEXINFO_HASH - 1u);
    }
    return -1;
}

#if defined(VITA_POST_FAST) && VITA_POST_FAST
uint32_t fillcut_texinfo_generation;   /* moves with every change of the table */
#endif
void fillcut_texinfo_cache_reset(void)
{
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    fillcut_texinfo_generation++;
#endif
    memset(g_fillcut_texinfo, 0, sizeof g_fillcut_texinfo);
    memset(g_fillcut_hash, 0, sizeof g_fillcut_hash);
    g_fillcut_texinfo_count = 0;
}

void fillcut_texinfo_cache_register(const void *data, const uint8_t *bgra,
                                    uint32_t w, uint32_t h)
{
    if (!data) return;
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    fillcut_texinfo_generation++;
#endif
    if (!bgra || !w || !h) { fillcut_texinfo_cache_forget(data); return; }
    int slot = fillcut_hash_find(data);
    if (slot < 0) {
        if (g_fillcut_texinfo_count >= FILLCUT_TEXINFO_ENTRIES) return;
        slot = (int)g_fillcut_texinfo_count++;
        g_fillcut_texinfo[slot].data = data;
        fillcut_hash_add((unsigned)slot);
    }
    g_fillcut_texinfo[slot].used = 1;
    fillcut_texinfo_build(&g_fillcut_texinfo[slot].info, bgra, w, h);
}

/* The address is being freed, or reused by a texture without known pixels. */
void fillcut_texinfo_cache_forget(const void *data)
{
    int slot = data ? fillcut_hash_find(data) : -1;
    if (slot < 0) return;
#if defined(VITA_POST_FAST) && VITA_POST_FAST
    fillcut_texinfo_generation++;
#endif
    unsigned last = --g_fillcut_texinfo_count;
    if ((unsigned)slot != last)
        g_fillcut_texinfo[slot] = g_fillcut_texinfo[last];
    memset(&g_fillcut_texinfo[last], 0, sizeof g_fillcut_texinfo[last]);
    memset(g_fillcut_hash, 0, sizeof g_fillcut_hash);
    for (unsigned i = 0; i < last; i++) fillcut_hash_add(i);
}

const fillcut_texinfo *fillcut_texinfo_cache_lookup(const void *data,
                                                    uint32_t w, uint32_t h)
{
    int e = data ? fillcut_hash_find(data) : -1;
    if (e < 0) return NULL;
    const fillcut_texinfo *ti = &g_fillcut_texinfo[e].info;
    return ti->valid && (w == 0 || ti->width == w) &&
           (h == 0 || ti->height == h) ? ti : NULL;
}

#endif /* VITA_FILL_CUT */
