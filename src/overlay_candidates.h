#pragma once
#include "scene1_overlay.h"

/* Rebuild for each render call. The dispatcher reads the slots without
 * spawning or modifying them. Preserve outer texture order and slot IDs. */
enum { OVERLAY_WORDS = (SCENE1_OVERLAY_SLOT_COUNT + 31) / 32 };
typedef struct { uint32_t bits[OVERLAY_WORDS]; } overlay_candidates;

static inline void overlay_collect(overlay_candidates *set, int layer, int mode)
{
#ifdef VITA_OVERLAY_ACTIVE_SET
    const int16_t *idx = 0;
    int n = 0;
    if (scene1_overlay_active_set_begin(&idx, &n)) {
        for (int w = 0; w < OVERLAY_WORDS; ++w) set->bits[w] = 0;
        for (int k = 0; k < n; ++k) {
            const int s = idx[k];
            if (s < 0 || s >= SCENE1_OVERLAY_SLOT_COUNT) continue;
            const int32_t *slot =
                g_scene1_overlay_slots + s * SCENE1_OVERLAY_SLOT_STRIDE;
            if (slot[SCENE1_OVERLAY_OFF_ACTIVE] != -1 &&
                slot[SCENE1_OVERLAY_OFF_LAYER] == layer &&
                slot[SCENE1_OVERLAY_OFF_MODE] == mode)
                set->bits[s >> 5] |= UINT32_C(1) << (s & 31);
        }
        return;
    }
#endif
    for (int w=0; w<OVERLAY_WORDS; ++w) {
        uint32_t mask=0;
        for (int i=0; i<32 && w*32+i<SCENE1_OVERLAY_SLOT_COUNT; ++i) {
            const int32_t *s=g_scene1_overlay_slots+(w*32+i)*SCENE1_OVERLAY_SLOT_STRIDE;
            if (s[SCENE1_OVERLAY_OFF_ACTIVE]!=-1 &&
                s[SCENE1_OVERLAY_OFF_LAYER]==layer &&
                s[SCENE1_OVERLAY_OFF_MODE]==mode)
                mask |= UINT32_C(1)<<i;
        }
        set->bits[w]=mask;
    }
}

static inline int overlay_next(const overlay_candidates *set, int start)
{
    if (start>=SCENE1_OVERLAY_SLOT_COUNT) return SCENE1_OVERLAY_SLOT_COUNT;
    int w=start/32;
    uint32_t mask=set->bits[w] & (UINT32_MAX << (start%32));
    while (!mask) {
        if (++w==OVERLAY_WORDS) return SCENE1_OVERLAY_SLOT_COUNT;
        mask=set->bits[w];
    }
    return w*32+__builtin_ctz(mask);
}

#if defined(VITA_POST_FAST) && VITA_POST_FAST
/* The slots one render call draws, in its order: texture group, then slot.
 * Each candidate passes the tests of scene1_overlay_should_emit() here, once,
 * instead of a walk of all candidate words for every group.  When the bounded
 * active set has overflowed (it stays so until the next reset) the active
 * mask of the particle tick names the slots; every set bit is checked against
 * the slot.  A dirty mask: the full scan. */
typedef struct {
    int n;
    uint16_t slot[SCENE1_OVERLAY_SLOT_COUNT];
    uint8_t group[SCENE1_OVERLAY_SLOT_COUNT];
} overlay_draw_list;
_Static_assert(SCENE1_OVERLAY_LAYER_COUNT_MAX <= 256, "group fits a byte");

static void overlay_draw_list_build(overlay_draw_list *out, int layer, int mode, int groups)
{
    static uint16_t found[SCENE1_OVERLAY_SLOT_COUNT];
    static uint8_t found_group[SCENE1_OVERLAY_SLOT_COUNT];
    uint16_t at[SCENE1_OVERLAY_LAYER_COUNT_MAX + 1];
    uint32_t bits[OVERLAY_WORDS];
    const uint32_t *mask = NULL;
    int n = 0, sorted = 1;
#ifdef VITA_OVERLAY_ACTIVE_SET
    const int16_t *idx = NULL;
    int count = 0;
    if (scene1_overlay_active_set_begin(&idx, &count)) {
        if (!count) { out->n = 0; return; }
        memset(bits, 0, sizeof bits);
        for (int k = 0; k < count; ++k)
            if (idx[k] >= 0 && idx[k] < SCENE1_OVERLAY_SLOT_COUNT)
                bits[idx[k] >> 5] |= UINT32_C(1) << (idx[k] & 31);
        mask = bits;
    }
#endif
#if defined(VITA_TICKSUB_OVERLAY_ACTIVE_MASK) && VITA_TICKSUB_OVERLAY_ACTIVE_MASK
    if (!mask && s_overlay_active_mask_valid) mask = s_overlay_active_mask;
#endif
    (void)bits;
    for (int w = 0; w < OVERLAY_WORDS; ++w) {
        for (uint32_t m = mask ? mask[w] : UINT32_MAX; m; m &= m - 1u) {
            const int s = w * 32 + __builtin_ctz(m);
            const int32_t *slot = g_scene1_overlay_slots + s * SCENE1_OVERLAY_SLOT_STRIDE;
            if (slot[SCENE1_OVERLAY_OFF_ACTIVE] == -1 ||
                slot[SCENE1_OVERLAY_OFF_LAYER] != layer ||
                slot[SCENE1_OVERLAY_OFF_MODE] != mode ||
                slot[SCENE1_OVERLAY_OFF_AGE] < 0)
                continue;
            const int32_t type = slot[SCENE1_OVERLAY_OFF_TEXTURE_TYPE];
            if (type < 0 || type >= SCENE1_OVERLAY_SHAPE_COUNT) continue;
            const int32_t group = g_scene1_overlay_shapes[
                type * SCENE1_OVERLAY_SHAPE_STRIDE + SCENE1_OVERLAY_SHAPE_OFF_TEX_GROUP];
            if (group < 0 || group >= groups) continue;
            if (n && group < found_group[n - 1]) sorted = 0;
            found[n] = (uint16_t)s;
            found_group[n++] = (uint8_t)group;
        }
    }
    out->n = n;
    if (sorted) {
        memcpy(out->slot, found, (size_t)n * sizeof *found);
        memcpy(out->group, found_group, (size_t)n);
        return;
    }
    memset(at, 0, sizeof at);
    for (int k = 0; k < n; ++k) at[found_group[k] + 1]++;
    for (int g = 0; g < SCENE1_OVERLAY_LAYER_COUNT_MAX; ++g) at[g + 1] = (uint16_t)(at[g + 1] + at[g]);
    for (int k = 0; k < n; ++k) {
        const int to = at[found_group[k]]++;
        out->slot[to] = found[k];
        out->group[to] = found_group[k];
    }
}
#endif
