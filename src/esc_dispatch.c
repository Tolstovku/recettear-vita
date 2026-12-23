/*
 * esc_dispatch.c — see esc_dispatch.h. Pure C; no Win32 dependency.
 */
#include "esc_dispatch.h"

#include "scene.h"                 /* g_scene_state, SCENE_STATE_TITLE */
#include "scene_pause.h"           /* pause_dispatch() — the in-game pause menu */
#include "scene_title.h"           /* g_scene_title_anim — FUN_0049a585's two counters */
#include "worker_load.h"           /* worker_load_busy() — engine's ESC gate */

int g_esc_disabled = 0;   /* DAT_06a49954 */

esc_result_t esc_pressed(void)
{
    /* The WndProc ESC arm (FUN_0047b2e7): FUN_00452911 (DAT_06a49954, the
     * primary load busy) swallows it; in game → FUN_0045337b = FUN_00453384(0)
     * (pause_dispatch: the skip boxes, the beeps, the pause toggle). */
    if (g_esc_disabled || worker_load_busy())
        return ESC_RESULT_SWALLOW;
    if (g_scene_state != SCENE_STATE_TITLE) {
        pause_dispatch(0);
        return ESC_RESULT_SWALLOW;
    }

    /* (C)/(D) Title (0x47b5b7): FUN_0049a585 opens the quit-confirm box only
     * while DAT_09643520 (the submenu slide, cursor_anim) and DAT_09643544
     * (the post-A select pulse) are both 0 — i.e. the bare main menu.  Any
     * open or sliding submenu, or a choice already being committed, swallows
     * the key. */
    if (g_scene_title_anim.cursor_anim != 0 || g_scene_title_anim.select_phase != 0)
        return ESC_RESULT_SWALLOW;
    return ESC_RESULT_QUIT;
}

#if defined(VITA_START_NO_TITLE_QUIT) && VITA_START_NO_TITLE_QUIT
int esc_start_quits(esc_result_t result, int scene_state)
{
    return result == ESC_RESULT_QUIT && scene_state != SCENE_STATE_TITLE;
}
#endif
