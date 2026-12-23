#pragma once
#include "../actor_table.h"
#include "../tables_enemy.h"
#include "../scene1_chr_prepass.h"

typedef struct {
    int slot, sheet;
    unsigned color;
    float scale;
} people_sprite;

/* Section C of FUN_0045672a. The Win32 accessor still returns NULL.
 * Filtering before the stable sort preserves ties in actor slot order. */
static inline int people_collect(const actor_t *actors, const enemy_record_t *types,
                                 people_sprite out[ACTOR_COUNT])
{
    int32_t keys[ACTOR_COUNT], slots[ACTOR_COUNT];
    int count = 0;
    for (int i=0; i<ACTOR_COUNT; ++i) {
        const actor_t *a = &actors[i];
        if (!act_geti(a,ACT_INUSE)) continue;
        int type = act_geti(a,ACT_TYPE);
        if ((unsigned)type >= ENEMY_COUNT || types[type].flags) continue;
        int alpha = act_geti(a,0x3dc);
        if (alpha == 255) continue;
        float key = act_getf(a,0x450);
        if (!(key >= -2147483648.f && key < 2147483648.f)) continue;
        keys[count] = (int32_t)key;
        slots[count++] = i;
    }
    chr_prepass_sort(keys,slots,count);
    int n = 0;
    for (int i=0; i<count; ++i) {
        const actor_t *a = &actors[slots[i]];
        const enemy_record_t *desc = &types[act_geti(a,ACT_TYPE)];
        float alpha = act_geti(a,0x3dc) * act_getf(a,0xaf8);
        if (!(alpha >= 1.f && alpha < 2147483648.f)) continue;
        unsigned color = ((uint32_t)alpha << 24) | 0x7f7f7fu;
        if (color >> 24)
            out[n++] = (people_sprite){slots[i],desc->unknown_24,color,.05f*desc->runtime_floats[0]};
    }
    return n;
}
