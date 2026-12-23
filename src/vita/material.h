#pragma once
#include "mesh_load.h"
#include "scene1_walker_pass_init.h"
#include "d3d_states.h"

/* The dungeon branch deliberately ignores shop decoration flags. */
static inline scene1_walker_slot_action vita_material_action(
    const mesh_tex_flags *f, int dungeon, int pass)
{
    if (pass < 0) return SCENE1_WALKER_SLOT_DEFAULT; /* sky and posed models */
    if (!dungeon)
        return scene1_walker_classify_slot(f->water, f->kabe_, f->yuka_,
            f->shop_jutan, f->ext_tga, f->hikari, pass);
    int target = f->water ? 2 : f->ext_tga ? 1 : f->hikari ? 3 : 0;
    if (pass != target) return SCENE1_WALKER_SLOT_SKIP;
    static const scene1_walker_slot_action actions[] = {
        SCENE1_WALKER_SLOT_DEFAULT, SCENE1_WALKER_SLOT_EXT_TGA,
        SCENE1_WALKER_SLOT_WATER, SCENE1_WALKER_SLOT_HIKARI
    };
    return actions[target];
}

typedef struct { int src, dst; unsigned alpha; } vita_overlay;
static inline vita_overlay vita_overlay_state(int pass, int add, int alpha)
{
    return (vita_overlay){add ? D3DBLEND_ONE : D3DBLEND_SRCALPHA,
        (add || pass == 3) ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA,
        (unsigned)alpha & 255u};
}

/* scene1_preload installs a hook for both animated passes. A null frame
 * means vertex lighting only. Never substitute the embedded bitmap. */
static inline int vita_animated_frame(unsigned tick, int count, int speed)
{
    if (count <= 0 || speed <= 0) return -1;
    int32_t frame = (int32_t)tick / speed % count;
    return frame >= 0 && frame < 100 ? frame : -1;
}
