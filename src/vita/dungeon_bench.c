/*
 * dungeon_bench.c — VITA_DUNGEON_BENCH diagnostic implementation.
 *
 * Flow (all in memory, no save writes):
 *   IDLE       wait until the normal Hall route reaches Hall floor 0, the
 *              floor intro is over and input has been quiet for
 *              DUNGEON_BENCH_QUIET_FRAMES frames.
 *   REQUEST    choose the next target from the fixed compiled-in list (or
 *              the optional read-only file); prepare the in-memory work record
 *              (story mode 2 + the story/event flags the target's state
 *              machine needs), set the in-memory dungeon id and call the
 *              game's own sim_stage_load_request() at the safe point after
 *              shared_profile_frame_end().
 *   LOADING    wait for load_stage() to actually run (dungeon_bench_note_stage_
 *              loaded), the worker/nowloading/fade to settle and the floor
 *              intro countdown to reach 0.
 *   PLACE      once per loaded target, move the party (leader and followers,
 *              positions, velocities and ground state) onto ground verified
 *              with the real mapcol_ground / mapcol_ray checks beside a
 *              deterministically chosen living enemy in the same room cell of
 *              the real floor layout.  Enemy state/AI/count/damage/timing are
 *              never touched.  Logged as a dungeon_bench_place event.
 *   SETTLE     wait for consecutive live frames (actor_pass really ran, no
 *              dialogue/choice/equip/floor-intro/ticker/pause/portal/floor-end/
 *              fade/loading), bounded by DUNGEON_BENCH_LIVE_WAIT_FRAMES; then
 *   WINDOW     DUNGEON_BENCH_WINDOW_FRAMES measured frames.  Every frame is
 *              classified live / blocked.  A boss defeat, floor end, HP zero,
 *              dungeon exit or all enemies gone stops the run cleanly and
 *              reports it (without chaining into results/pause/town/next floor).
 *   DONE       no more requests; one dungeon_bench_done line.
 */
#include "vita/dungeon_bench.h"
#include "vita/dungeon_bench_signal.h"

#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH

#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
#if !(defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS)
#error "VITA_BENCH_SPECIAL needs VITA_BENCH_BOSS"
#endif
#endif

/* Area target diagnostic selection (VITA_BENCH_HALL / VITA_BENCH_SHOP).
 * Without them the floor list below is used. */
#if defined(VITA_BENCH_HALL) && VITA_BENCH_HALL
#define DB_AREA_HALL 1
#else
#define DB_AREA_HALL 0
#endif
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
#define DB_AREA_SHOP 1
#else
#define DB_AREA_SHOP 0
#endif
#define DB_AREA_ENABLED (DB_AREA_HALL || DB_AREA_SHOP)
/* Area builds always run the existing 30+600 capacity code because their
 * result line carries the capacity movement proof and vsync state. */
#if ((defined(VITA_DUNGEON_CAPACITY) && VITA_DUNGEON_CAPACITY) || DB_AREA_ENABLED)
#define DB_CAPACITY_ENABLED 1
#else
#define DB_CAPACITY_ENABLED 0
#endif

#include <stdio.h>
#include <string.h>
#include <math.h>

#include "actor_table.h"
#include "choice_box.h"
#include "dungeon_flow.h"
#include "dungeon_objects.h"
#include "fade.h"
#include "floor_layout.h"
#include "input.h"
#include "map_collision.h"
#include "news_daily.h"
#include "nowloading.h"
#include "party.h"
#include "rng.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vita/vert_jobs.h"
#endif
#include "save_work.h"
#include "scene.h"
#include "scene1_combat_sm.h"
#include "scene1_intro_dialogue.h"
#include "scene1_sim.h"
#include "sim.h"
#include "stage_gate.h"
#include "stage_palette.h"
#include "tables_enemy.h"
#include "tables_enemylist.h"
#include "worker_load.h"
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
#include "scene1_camera.h"
#include "stage_post_load.h"
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
#include "fillcut.h"
#endif
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
#include "customer_service.h"
#include "scene1_player_ctrl.h"
#endif
#if DB_CAPACITY_ENABLED
#include <vita2d.h>
#endif
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
#include "vita/dungeon_tour.h"
#include "scene_pause.h"
#include "stage_post_load.h"
#if defined(VITA_DUNGEON_CAPACITY) && VITA_DUNGEON_CAPACITY
#error "VITA_DUNGEON_TOUR and VITA_DUNGEON_CAPACITY are mutually exclusive"
#endif
#endif

/* Fixed compiled-in target list:
 * EVERY regular, non-boss, non-special floor of Jade Way, Amber Garden,
 * Obsidian Tower, Lapis Ruins and Crystal Nightmare in safe ascending order
 * (185 floors).  Excluded: all Hall of Trials floors (non-combat tutorial),
 * every checkpoint/boss floor (f % 5 == 4), the Crystal Nightmare 30..59
 * boss-rush floors and its ambiguous start/return floors 29 and 59, and
 * special non-regular floors (Lapis 29 bombs / 79 prop cutscene already in
 * the %5==4 set).  Every entry has boss flag 0. */
static const dungeon_bench_target_t k_compiled_targets[] = {
    { 1,  0, 0 },   /* [  0] Jade Way 1F */
    { 1,  1, 0 },   /* [  1] Jade Way 2F */
    { 1,  2, 0 },   /* [  2] Jade Way 3F */
    { 1,  3, 0 },   /* [  3] Jade Way 4F */
    { 1,  5, 0 },   /* [  4] Jade Way 6F */
    { 1,  6, 0 },   /* [  5] Jade Way 7F */
    { 1,  7, 0 },   /* [  6] Jade Way 8F */
    { 1,  8, 0 },   /* [  7] Jade Way 9F */
    { 1, 10, 0 },   /* [  8] Jade Way 11F */
    { 1, 11, 0 },   /* [  9] Jade Way 12F */
    { 1, 12, 0 },   /* [ 10] Jade Way 13F */
    { 1, 13, 0 },   /* [ 11] Jade Way 14F */
    { 2,  0, 0 },   /* [ 12] Amber Garden 1F */
    { 2,  1, 0 },   /* [ 13] Amber Garden 2F */
    { 2,  2, 0 },   /* [ 14] Amber Garden 3F */
    { 2,  3, 0 },   /* [ 15] Amber Garden 4F */
    { 2,  5, 0 },   /* [ 16] Amber Garden 6F */
    { 2,  6, 0 },   /* [ 17] Amber Garden 7F */
    { 2,  7, 0 },   /* [ 18] Amber Garden 8F */
    { 2,  8, 0 },   /* [ 19] Amber Garden 9F */
    { 2, 10, 0 },   /* [ 20] Amber Garden 11F */
    { 2, 11, 0 },   /* [ 21] Amber Garden 12F */
    { 2, 12, 0 },   /* [ 22] Amber Garden 13F */
    { 2, 13, 0 },   /* [ 23] Amber Garden 14F */
    { 2, 15, 0 },   /* [ 24] Amber Garden 16F */
    { 2, 16, 0 },   /* [ 25] Amber Garden 17F */
    { 2, 17, 0 },   /* [ 26] Amber Garden 18F */
    { 2, 18, 0 },   /* [ 27] Amber Garden 19F */
    { 2, 20, 0 },   /* [ 28] Amber Garden 21F */
    { 2, 21, 0 },   /* [ 29] Amber Garden 22F */
    { 2, 22, 0 },   /* [ 30] Amber Garden 23F */
    { 2, 23, 0 },   /* [ 31] Amber Garden 24F */
    { 2, 25, 0 },   /* [ 32] Amber Garden 26F */
    { 2, 26, 0 },   /* [ 33] Amber Garden 27F */
    { 2, 27, 0 },   /* [ 34] Amber Garden 28F */
    { 2, 28, 0 },   /* [ 35] Amber Garden 29F */
    { 3,  0, 0 },   /* [ 36] Obsidian Tower 1F */
    { 3,  1, 0 },   /* [ 37] Obsidian Tower 2F */
    { 3,  2, 0 },   /* [ 38] Obsidian Tower 3F */
    { 3,  3, 0 },   /* [ 39] Obsidian Tower 4F */
    { 3,  5, 0 },   /* [ 40] Obsidian Tower 6F */
    { 3,  6, 0 },   /* [ 41] Obsidian Tower 7F */
    { 3,  7, 0 },   /* [ 42] Obsidian Tower 8F */
    { 3,  8, 0 },   /* [ 43] Obsidian Tower 9F */
    { 3, 10, 0 },   /* [ 44] Obsidian Tower 11F */
    { 3, 11, 0 },   /* [ 45] Obsidian Tower 12F */
    { 3, 12, 0 },   /* [ 46] Obsidian Tower 13F */
    { 3, 13, 0 },   /* [ 47] Obsidian Tower 14F */
    { 3, 15, 0 },   /* [ 48] Obsidian Tower 16F */
    { 3, 16, 0 },   /* [ 49] Obsidian Tower 17F */
    { 3, 17, 0 },   /* [ 50] Obsidian Tower 18F */
    { 3, 18, 0 },   /* [ 51] Obsidian Tower 19F */
    { 3, 20, 0 },   /* [ 52] Obsidian Tower 21F */
    { 3, 21, 0 },   /* [ 53] Obsidian Tower 22F */
    { 3, 22, 0 },   /* [ 54] Obsidian Tower 23F */
    { 3, 23, 0 },   /* [ 55] Obsidian Tower 24F */
    { 3, 25, 0 },   /* [ 56] Obsidian Tower 26F */
    { 3, 26, 0 },   /* [ 57] Obsidian Tower 27F */
    { 3, 27, 0 },   /* [ 58] Obsidian Tower 28F */
    { 3, 28, 0 },   /* [ 59] Obsidian Tower 29F */
    { 3, 30, 0 },   /* [ 60] Obsidian Tower 31F */
    { 3, 31, 0 },   /* [ 61] Obsidian Tower 32F */
    { 3, 32, 0 },   /* [ 62] Obsidian Tower 33F */
    { 3, 33, 0 },   /* [ 63] Obsidian Tower 34F */
    { 3, 35, 0 },   /* [ 64] Obsidian Tower 36F */
    { 3, 36, 0 },   /* [ 65] Obsidian Tower 37F */
    { 3, 37, 0 },   /* [ 66] Obsidian Tower 38F */
    { 3, 38, 0 },   /* [ 67] Obsidian Tower 39F */
    { 3, 40, 0 },   /* [ 68] Obsidian Tower 41F */
    { 3, 41, 0 },   /* [ 69] Obsidian Tower 42F */
    { 3, 42, 0 },   /* [ 70] Obsidian Tower 43F */
    { 3, 43, 0 },   /* [ 71] Obsidian Tower 44F */
    { 3, 45, 0 },   /* [ 72] Obsidian Tower 46F */
    { 3, 46, 0 },   /* [ 73] Obsidian Tower 47F */
    { 3, 47, 0 },   /* [ 74] Obsidian Tower 48F */
    { 3, 48, 0 },   /* [ 75] Obsidian Tower 49F */
    { 4,  0, 0 },   /* [ 76] Lapis Ruins 1F */
    { 4,  1, 0 },   /* [ 77] Lapis Ruins 2F */
    { 4,  2, 0 },   /* [ 78] Lapis Ruins 3F */
    { 4,  3, 0 },   /* [ 79] Lapis Ruins 4F */
    { 4,  5, 0 },   /* [ 80] Lapis Ruins 6F */
    { 4,  6, 0 },   /* [ 81] Lapis Ruins 7F */
    { 4,  7, 0 },   /* [ 82] Lapis Ruins 8F */
    { 4,  8, 0 },   /* [ 83] Lapis Ruins 9F */
    { 4, 10, 0 },   /* [ 84] Lapis Ruins 11F */
    { 4, 11, 0 },   /* [ 85] Lapis Ruins 12F */
    { 4, 12, 0 },   /* [ 86] Lapis Ruins 13F */
    { 4, 13, 0 },   /* [ 87] Lapis Ruins 14F */
    { 4, 15, 0 },   /* [ 88] Lapis Ruins 16F */
    { 4, 16, 0 },   /* [ 89] Lapis Ruins 17F */
    { 4, 17, 0 },   /* [ 90] Lapis Ruins 18F */
    { 4, 18, 0 },   /* [ 91] Lapis Ruins 19F */
    { 4, 20, 0 },   /* [ 92] Lapis Ruins 21F */
    { 4, 21, 0 },   /* [ 93] Lapis Ruins 22F */
    { 4, 22, 0 },   /* [ 94] Lapis Ruins 23F */
    { 4, 23, 0 },   /* [ 95] Lapis Ruins 24F */
    { 4, 25, 0 },   /* [ 96] Lapis Ruins 26F */
    { 4, 26, 0 },   /* [ 97] Lapis Ruins 27F */
    { 4, 27, 0 },   /* [ 98] Lapis Ruins 28F */
    { 4, 28, 0 },   /* [ 99] Lapis Ruins 29F */
    { 4, 30, 0 },   /* [100] Lapis Ruins 31F */
    { 4, 31, 0 },   /* [101] Lapis Ruins 32F */
    { 4, 32, 0 },   /* [102] Lapis Ruins 33F */
    { 4, 33, 0 },   /* [103] Lapis Ruins 34F */
    { 4, 35, 0 },   /* [104] Lapis Ruins 36F */
    { 4, 36, 0 },   /* [105] Lapis Ruins 37F */
    { 4, 37, 0 },   /* [106] Lapis Ruins 38F */
    { 4, 38, 0 },   /* [107] Lapis Ruins 39F */
    { 4, 40, 0 },   /* [108] Lapis Ruins 41F */
    { 4, 41, 0 },   /* [109] Lapis Ruins 42F */
    { 4, 42, 0 },   /* [110] Lapis Ruins 43F */
    { 4, 43, 0 },   /* [111] Lapis Ruins 44F */
    { 4, 45, 0 },   /* [112] Lapis Ruins 46F */
    { 4, 46, 0 },   /* [113] Lapis Ruins 47F */
    { 4, 47, 0 },   /* [114] Lapis Ruins 48F */
    { 4, 48, 0 },   /* [115] Lapis Ruins 49F */
    { 4, 50, 0 },   /* [116] Lapis Ruins 51F */
    { 4, 51, 0 },   /* [117] Lapis Ruins 52F */
    { 4, 52, 0 },   /* [118] Lapis Ruins 53F */
    { 4, 53, 0 },   /* [119] Lapis Ruins 54F */
    { 4, 55, 0 },   /* [120] Lapis Ruins 56F */
    { 4, 56, 0 },   /* [121] Lapis Ruins 57F */
    { 4, 57, 0 },   /* [122] Lapis Ruins 58F */
    { 4, 58, 0 },   /* [123] Lapis Ruins 59F */
    { 4, 60, 0 },   /* [124] Lapis Ruins 61F */
    { 4, 61, 0 },   /* [125] Lapis Ruins 62F */
    { 4, 62, 0 },   /* [126] Lapis Ruins 63F */
    { 4, 63, 0 },   /* [127] Lapis Ruins 64F */
    { 4, 65, 0 },   /* [128] Lapis Ruins 66F */
    { 4, 66, 0 },   /* [129] Lapis Ruins 67F */
    { 4, 67, 0 },   /* [130] Lapis Ruins 68F */
    { 4, 68, 0 },   /* [131] Lapis Ruins 69F */
    { 4, 70, 0 },   /* [132] Lapis Ruins 71F */
    { 4, 71, 0 },   /* [133] Lapis Ruins 72F */
    { 4, 72, 0 },   /* [134] Lapis Ruins 73F */
    { 4, 73, 0 },   /* [135] Lapis Ruins 74F */
    { 4, 75, 0 },   /* [136] Lapis Ruins 76F */
    { 4, 76, 0 },   /* [137] Lapis Ruins 77F */
    { 4, 77, 0 },   /* [138] Lapis Ruins 78F */
    { 4, 78, 0 },   /* [139] Lapis Ruins 79F */
    { 4, 80, 0 },   /* [140] Lapis Ruins 81F */
    { 4, 81, 0 },   /* [141] Lapis Ruins 82F */
    { 4, 82, 0 },   /* [142] Lapis Ruins 83F */
    { 4, 83, 0 },   /* [143] Lapis Ruins 84F */
    { 4, 85, 0 },   /* [144] Lapis Ruins 86F */
    { 4, 86, 0 },   /* [145] Lapis Ruins 87F */
    { 4, 87, 0 },   /* [146] Lapis Ruins 88F */
    { 4, 88, 0 },   /* [147] Lapis Ruins 89F */
    { 4, 90, 0 },   /* [148] Lapis Ruins 91F */
    { 4, 91, 0 },   /* [149] Lapis Ruins 92F */
    { 4, 92, 0 },   /* [150] Lapis Ruins 93F */
    { 4, 93, 0 },   /* [151] Lapis Ruins 94F */
    { 4, 95, 0 },   /* [152] Lapis Ruins 96F */
    { 4, 96, 0 },   /* [153] Lapis Ruins 97F */
    { 4, 97, 0 },   /* [154] Lapis Ruins 98F */
    { 4, 98, 0 },   /* [155] Lapis Ruins 99F */
    { 5,  0, 0 },   /* [156] Crystal Nightmare 1F */
    { 5,  1, 0 },   /* [157] Crystal Nightmare 2F */
    { 5,  2, 0 },   /* [158] Crystal Nightmare 3F */
    { 5,  3, 0 },   /* [159] Crystal Nightmare 4F */
    { 5,  4, 0 },   /* [160] Crystal Nightmare 5F */
    { 5,  5, 0 },   /* [161] Crystal Nightmare 6F */
    { 5,  6, 0 },   /* [162] Crystal Nightmare 7F */
    { 5,  7, 0 },   /* [163] Crystal Nightmare 8F */
    { 5,  8, 0 },   /* [164] Crystal Nightmare 9F */
    { 5,  9, 0 },   /* [165] Crystal Nightmare 10F */
    { 5, 10, 0 },   /* [166] Crystal Nightmare 11F */
    { 5, 11, 0 },   /* [167] Crystal Nightmare 12F */
    { 5, 12, 0 },   /* [168] Crystal Nightmare 13F */
    { 5, 13, 0 },   /* [169] Crystal Nightmare 14F */
    { 5, 14, 0 },   /* [170] Crystal Nightmare 15F */
    { 5, 15, 0 },   /* [171] Crystal Nightmare 16F */
    { 5, 16, 0 },   /* [172] Crystal Nightmare 17F */
    { 5, 17, 0 },   /* [173] Crystal Nightmare 18F */
    { 5, 18, 0 },   /* [174] Crystal Nightmare 19F */
    { 5, 19, 0 },   /* [175] Crystal Nightmare 20F */
    { 5, 20, 0 },   /* [176] Crystal Nightmare 21F */
    { 5, 21, 0 },   /* [177] Crystal Nightmare 22F */
    { 5, 22, 0 },   /* [178] Crystal Nightmare 23F */
    { 5, 23, 0 },   /* [179] Crystal Nightmare 24F */
    { 5, 24, 0 },   /* [180] Crystal Nightmare 25F */
    { 5, 25, 0 },   /* [181] Crystal Nightmare 26F */
    { 5, 26, 0 },   /* [182] Crystal Nightmare 27F */
    { 5, 27, 0 },   /* [183] Crystal Nightmare 28F */
    { 5, 28, 0 },   /* [184] Crystal Nightmare 29F */
};

#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
/* Optional boss-floor targets (VITA_BENCH_BOSS).  Appended after
 * the 185 regular floors so every existing index 0..184 is unchanged; all
 * entries carry boss flag 1 and are proven by the existing boss rules
 * (boss_present_frames, boss_ai_changes, boss_attacks/contacts).
 * Included: every real checkpoint/story boss floor of Jade Way (4,9,14),
 * Amber Garden (4,9,14,19,24,29), Obsidian Tower (4..49 step 5) and Lapis
 * Ruins (4..99 step 5 except the two non-boss scripted specials below).
 * Excluded because they cannot be benchmarked by this direct floor-load
 * harness: Crystal Nightmare 30..58 Boss Rush floors (require the guild
 * Boss Rush mode DAT_0438b4d0 / run position DAT_0438b4d4 and are not
 * ordinary single-floor loads), Crystal Nightmare 29/59 start/return portal
 * floors (no boss actor), and Lapis Ruins 29 (bomb survival) / 79 (prop
 * cutscene), which sit at checkpoint indices but spawn no boss (see
 * stage_gate_scripted_boss_floor and dungeon4_stage_setup). */
static const dungeon_bench_target_t k_boss_targets[] = {
    { 1,  4, 1 },   /* Jade Way 5F */
    { 1,  9, 1 },   /* Jade Way 10F */
    { 1, 14, 1 },   /* Jade Way 15F (Charme) */
    { 2,  4, 1 },   /* Amber Garden 5F */
    { 2,  9, 1 },   /* Amber Garden 10F */
    { 2, 14, 1 },   /* Amber Garden 15F */
    { 2, 19, 1 },   /* Amber Garden 20F */
    { 2, 24, 1 },   /* Amber Garden 25F */
    { 2, 29, 1 },   /* Amber Garden 30F (Tielle) */
    { 3,  4, 1 },   /* Obsidian Tower 5F */
    { 3,  9, 1 },   /* Obsidian Tower 10F */
    { 3, 14, 1 },   /* Obsidian Tower 15F */
    { 3, 19, 1 },   /* Obsidian Tower 20F (Golem) */
    { 3, 24, 1 },   /* Obsidian Tower 25F */
    { 3, 29, 1 },   /* Obsidian Tower 30F (Griff) */
    { 3, 34, 1 },   /* Obsidian Tower 35F */
    { 3, 39, 1 },   /* Obsidian Tower 40F */
    { 3, 44, 1 },   /* Obsidian Tower 45F */
    { 3, 49, 1 },   /* Obsidian Tower 50F (Griff / Arm) */
    { 4,  4, 1 },   /* Lapis Ruins 5F */
    { 4,  9, 1 },   /* Lapis Ruins 10F */
    { 4, 14, 1 },   /* Lapis Ruins 15F */
    { 4, 19, 1 },   /* Lapis Ruins 20F */
    { 4, 24, 1 },   /* Lapis Ruins 25F */
    { 4, 34, 1 },   /* Lapis Ruins 35F */
    { 4, 39, 1 },   /* Lapis Ruins 40F */
    { 4, 44, 1 },   /* Lapis Ruins 45F */
    { 4, 49, 1 },   /* Lapis Ruins 50F (Arma) */
    { 4, 54, 1 },   /* Lapis Ruins 55F */
    { 4, 59, 1 },   /* Lapis Ruins 60F */
    { 4, 64, 1 },   /* Lapis Ruins 65F */
    { 4, 69, 1 },   /* Lapis Ruins 70F (Dark Golem) */
    { 4, 74, 1 },   /* Lapis Ruins 75F */
    { 4, 84, 1 },   /* Lapis Ruins 85F */
    { 4, 89, 1 },   /* Lapis Ruins 90F */
    { 4, 94, 1 },   /* Lapis Ruins 95F */
    { 4, 99, 1 },   /* Lapis Ruins 100F (final) */
};
#define DB_BOSS_TARGET_COUNT ((int)(sizeof k_boss_targets / sizeof k_boss_targets[0]))
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
/* Optional special-floor targets (VITA_BENCH_SPECIAL, needs VITA_BENCH_BOSS).
 * Appended after the 37 boss targets (after index 221) so all
 * older indices 0..221 are unchanged:
 *   [222] Lapis Ruins 30F (d4 floor 29): 20 bombs 37..40 spawned together by
 *         dungeon4_stage_setup (dungeon_flow.c:2462..2478); regular fight, no
 *         boss actor, so boss flag 0.
 *   [223] Boss Rush floor 41 (gorem): 3 heavy golem models 61..63 spawned by
 *         dungeon5_stage_setup case 41 (dungeon_flow.c:1653..1662).
 *   [224] Boss Rush floor 48 (kingahriman): Ahriman 54 at floor >= 45 has the
 *         largest minion cap (8, floor >= 45 arm, actor_ai.c:2666..2673),
 *         giving up to 9 simultaneous enemies.
 *   [225] Boss Rush floor 49 (omu): Ohm 67 has bee cap 8 when stage id >= 4
 *         (actor_ai.c:2499..2503), up to 9 simultaneous enemies.
 *   [226] Boss Rush floor 56 (gorem): 3 dark golem models 64..66
 *         (dungeon_flow.c:1653..1662).
 *   [227] Boss Rush floor 58 (arma2): final boss, 4 heavy models 73..76
 *         (dungeon_flow.c:1605..1651).
 * Floors 34/43 tie floor 49's 9-enemy Ohm cap; 48/49 are the two distinct
 * maximum-enemy arms and 41/56/58 the three heaviest multi-part 3D model arms. */
static const dungeon_bench_target_t k_special_targets[] = {
    { 4, 29, 0 },   /* [222] Lapis Ruins 30F (20 bombs) */
    { 5, 41, 1 },   /* [223] Boss Rush floor 41 (Golem parts 61..63) */
    { 5, 48, 1 },   /* [224] Boss Rush floor 48 (Ahriman, cap 8 minions) */
    { 5, 49, 1 },   /* [225] Boss Rush floor 49 (Ohm, cap 8 bees) */
    { 5, 56, 1 },   /* [226] Boss Rush floor 56 (Dark Golem parts 64..66) */
    { 5, 58, 1 },   /* [227] Boss Rush floor 58 (Arma golem 73..76) */
};
#define DB_SPECIAL_TARGET_COUNT ((int)(sizeof k_special_targets / sizeof k_special_targets[0]))
#define DB_COMPILED_TARGET_COUNT \
    ((int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]) + DB_BOSS_TARGET_COUNT + DB_SPECIAL_TARGET_COUNT)
#else
#define DB_SPECIAL_TARGET_COUNT 0
#define DB_COMPILED_TARGET_COUNT \
    ((int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]) + DB_BOSS_TARGET_COUNT)
#endif
static int db_compiled_target_at_index(int k, dungeon_bench_target_t *out)
{
    const int n = (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]);
    if (k < 0) return 0;
    if (k < n) { *out = k_compiled_targets[k]; return 1; }
    if (k - n < DB_BOSS_TARGET_COUNT) { *out = k_boss_targets[k - n]; return 1; }
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    if (k - n - DB_BOSS_TARGET_COUNT < DB_SPECIAL_TARGET_COUNT) {
        *out = k_special_targets[k - n - DB_BOSS_TARGET_COUNT];
        return 1;
    }
#endif
    return 0;
}
#else
#define DB_BOSS_TARGET_COUNT 0
#define DB_COMPILED_TARGET_COUNT \
    ((int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]))
#endif

#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
/* Per-target mode setup for the special floors.  The guild's Boss Rush path
 * sets DAT_0438b4d0 (mode 1..4: boss count 3/5/8/13, dungeon_flow.c:462..471)
 * and DAT_0438b4d4 (0-based position inside the run); floor=base+position
 * where base is 30/33/38/46 for mode 1/2/3/4.  Lapis 30F is a regular
 * dungeon 4 floor: mode -1 and run position -1. */
typedef struct {
    int32_t mode;
    int32_t run_pos;
} db_special_cfg_t;

static int db_is_special_target(const dungeon_bench_target_t *t)
{
    if (!t) return 0;
    if (t->dungeon == 4 && t->floor == 29) return 1;
    if (t->dungeon == 5 && t->floor >= 30 && t->floor <= 58) return 1;
    return 0;
}

static int db_special_config_for(const dungeon_bench_target_t *t, db_special_cfg_t *cfg)
{
    if (!t || !cfg) return 0;
    if (t->dungeon == 4 && t->floor == 29) {
        cfg->mode = -1;
        cfg->run_pos = -1;
        return 1;
    }
    if (t->dungeon != 5 || t->floor < 30 || t->floor > 58) return 0;
    int32_t mode, base;
    if (t->floor <= 32)      { mode = 1; base = 30; }
    else if (t->floor <= 37) { mode = 2; base = 33; }
    else if (t->floor <= 45) { mode = 3; base = 38; }
    else                     { mode = 4; base = 46; }
    cfg->mode = mode;
    cfg->run_pos = t->floor - base;
    return 1;
}

static int32_t g_special_saved_mode;
static int32_t g_special_saved_pos;
static int g_special_saved_ok;

static void db_special_mode_restore(void)
{
    if (!g_special_saved_ok) return;
    stage_post_load_set_mode_b4d0(g_special_saved_mode);
    g_dat_0438b4d4 = g_special_saved_pos;
    g_special_saved_ok = 0;
}

static void db_special_mode_apply(const dungeon_bench_target_t *t)
{
    db_special_mode_restore();
    db_special_cfg_t cfg;
    if (!db_special_config_for(t, &cfg)) return;
    g_special_saved_mode = stage_post_load_get_mode_b4d0();
    g_special_saved_pos = g_dat_0438b4d4;
    g_special_saved_ok = 1;
    stage_post_load_set_mode_b4d0(cfg.mode);
    g_dat_0438b4d4 = cfg.run_pos;
}

/* Normal playing camera: the floor's scripted intro/camera beat must have
 * finished (controls released) and the camera must be in its playing class.
 * Boss arena floors use class 2 after the 240-tick intro (class 1 is the
 * scripted event camera), except Crystal Nightmare floor 58 whose own event
 * switches the playing arena camera to class 3 (dungeon_flow.c:1750). */
static int db_special_camera_normal(const dungeon_bench_target_t *t)
{
    if (!db_is_special_target(t)) return 1;
    if (g_ctrl_lock != -1) return 0;
    if (g_scene1_camera_stage_class == 1) return 0;
    if (t->dungeon == 5 && t->floor == 58)
        return g_scene1_camera_stage_class == 3;
    return g_scene1_camera_stage_class == 2;
}
#endif

enum {
    DB_IDLE = 0,
    DB_REQUEST,
    DB_LOADING,
    DB_SETTLE,
    DB_WINDOW,
    DB_DONE
#if DB_CAPACITY_ENABLED
    , DB_CAP_GUARD
    , DB_CAP_FREE
#endif
};

enum {
    BLK_DIALOGUE   = 1u << 0,
    BLK_CHOICE     = 1u << 1,
    BLK_EQUIP      = 1u << 2,
    BLK_FLOOR_INTRO= 1u << 3,
    BLK_TICKER     = 1u << 4,
    BLK_PAUSE      = 1u << 5,
    BLK_PORTAL     = 1u << 6,
    BLK_FLOOR_END  = 1u << 7,
    BLK_FADE       = 1u << 8,
    BLK_SCENE      = 1u << 9,
    BLK_SLOWMO     = 1u << 10
#if DB_AREA_ENABLED
    , BLK_MENU     = 1u << 11
#endif
};

typedef struct {
    int      valid;
    int32_t  type;
    int32_t  sig[8];
    float    px, pz, hp;
    int      boss;
} db_actor_snap_t;

typedef struct {
    int32_t enemy_attack_records;
    int32_t boss_attack_records;
    int32_t enemy_contacts;
    int32_t boss_contacts;
    int32_t enemy_damage_events;
    int32_t enemy_damage_total;
    int32_t party_hits_on_enemy;
    int32_t keepalive_events;
    int32_t save_block_attempts;
} db_totals_t;

typedef struct {
    int ok;
    int actor;
    int type;
    int tries;
    int ground_checks;
    int ray_checks;
    float dist;
    float ex, ez, ey;
    float px, pz, gy;
    int room_col, room_row, room_type;
} db_place_t;

/* in-memory work-record preparation (restored at shutdown) */
static const uint32_t k_flag_bytes[] = {
    0x2bce2, 0x2bce3, 0x2bce4, 0x2bce5, 0x2bce6, 0x2bce7, 0x2bcf4, 0x2bcf5,
    0x2bcf6, 0x2bcf7, 0x2bcf8, 0x2bcfe, 0x2bcff, 0x2bd00, 0x2bd01, 0x2bd02,
    0x2bd12, 0x2bd13, 0x2bd14, 0x2bd16, 0x2bd20, 0x2bcba, 0x2bc8c, 0x2bc8d,
    0x2bc80, 0x2bc81, 0x2bc82, 0x2bc83
};
static const uint8_t k_flag_values[] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 0, 0, 0, 0,
    0, 0, 0, 0
};
#define FLAG_N (int)(sizeof k_flag_bytes / sizeof k_flag_bytes[0])
static uint8_t g_flag_saved[FLAG_N];
static int g_flag_saved_ok;
static int32_t g_mode_saved;
static uint8_t *g_work_rec;

static int g_active;
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
static dungeon_tour_t g_dungeon_tour;
static int g_dungeon_tour_load_pending;
static int g_dungeon_tour_placed;
static void dungeon_tour_try_load(unsigned frame);
#endif
static void (*g_logger)(const char *) = NULL;
static dungeon_bench_signal_t g_signal;
static dungeon_bench_target_t g_targets[DUNGEON_BENCH_MAX_TARGETS];
static int g_target_count;
static int g_target_source;          /* 0 compiled, 1 file, 2 bad file->compiled */
static int g_init_logged;

static int g_state;
static uint32_t g_idx;
static uint32_t g_request_frame;
static uint32_t g_load_frame;
static uint32_t g_load_started_frame;
static uint32_t g_settle_left;
static uint32_t g_live_wait;
static uint32_t g_window_first, g_window_last, g_window_frames;
static uint32_t g_prev_frame;
static uint32_t g_quiet_frames;
static uint32_t g_load_expected_stage;
static int g_load_seen;
static int g_load_ok;
static int g_aborted;
static int g_started;
static uint32_t g_emitted_count;
static int g_halted;
static const char *g_halt_reason = "";
/* Deterministic-layout state.  g_layout_seed is the fixed seed derived
 * from the current target's (dungeon, floor); g_window_seed_pending asks the
 * next simulation-tick boundary to re-apply it (window / capacity start). */
static uint32_t g_layout_seed;
static int g_window_seed_pending;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
static frame_pipeline_stats g_fp_stats_prev;
static int g_fp_stats_have_prev;
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
static vert_jobs_stats g_vj_stats_prev;
static int g_vj_stats_have_prev;
static void db_log(const char *line);
static void emit_vert_jobs_event(uint32_t frame, const char *window)
{
    if (!g_active || g_idx >= (uint32_t)g_target_count) return;
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    vert_jobs_stats cur;
    vert_jobs_get_stats(&cur);
    char buf[2048];
    if (vert_jobs_format_stats_event(buf, sizeof buf, frame, g_idx,
            g_target_count, t->dungeon, t->floor, window, &cur,
            g_vj_stats_have_prev ? &g_vj_stats_prev : NULL)) {
        db_log(buf);
        g_vj_stats_prev = cur;
        g_vj_stats_have_prev = 1;
    }
}
#endif
static int g_actor_pass_calls;
static int g_frame_actor_pass;
/* Timing proof: all 900 presented frames are counted for timing, while
 * live simulation/activity is counted in real simulation ticks (g_sim_frame_count
 * advances once per simulation tick, including the game's intentional hit-stop
 * ticks where actor_pass is skipped). */
static uint32_t g_prev_sim_frame;
static uint32_t g_window_sim_ticks, g_live_sim_ticks;
static int32_t g_zero_tick_frames, g_one_tick_frames, g_double_tick_frames;
static int32_t g_multi_tick_frames, g_max_ticks_per_frame, g_actor_pass_ticks;

#if DB_CAPACITY_ENABLED
/* Capacity diagnostic state (VITA_DUNGEON_CAPACITY).  The existing 900-frame
 * DB_WINDOW path above/below is untouched: only after a target's normal
 * window has been closed and summarised do we enter DB_CAP_GUARD (30 frames
 * with vsync off) then DB_CAP_FREE (600 measured frames with vsync off).
 * Vsync is restored before advancing/leaving the floor and on every abort,
 * stop, failure, shutdown and early-exit path. */
#define DUNGEON_BENCH_CAP_GUARD_FRAMES 30u
#define DUNGEON_BENCH_CAP_WINDOW_FRAMES 600u
static int g_cap_vsync_off;
static uint32_t g_cap_window_last;
static uint32_t g_cap_guard_first, g_cap_guard_seen;
static uint32_t g_cap_first, g_cap_last, g_cap_frames;
#if DB_AREA_ENABLED
static int g_area_vsync_restored = 1;
#endif

static void capacity_set_vsync(int off)
{
    if (off) {
        if (!g_cap_vsync_off) {
            vita2d_set_vblank_wait(0);
            g_cap_vsync_off = 1;
#if DB_AREA_ENABLED
            g_area_vsync_restored = 0;
#endif
        }
    } else if (g_cap_vsync_off) {
        vita2d_set_vblank_wait(1);
        g_cap_vsync_off = 0;
#if DB_AREA_ENABLED
        g_area_vsync_restored = 1;
#endif
    }
}

static void capacity_restore_vsync(void)
{
    capacity_set_vsync(0);
}
#endif

/* placement state (per target) */
static db_place_t g_place;
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
/* Boss-floor placement retry state (VITA_BENCH_BOSS only). */
#define DB_BOSS_PLACE_WAIT_FRAMES 240u
#define DB_BOSS_SPAWN_WAIT_FRAMES 240u
static uint32_t g_place_wait_frames;
static uint32_t g_place_attempts;
#endif

/* window accumulators */
static int32_t g_living_max, g_living_min, g_living_end;
static int32_t g_ai_changes, g_ai_moved;
static int32_t g_boss_present_frames, g_boss_changes;
static float   g_party_hp_min;
static int32_t g_boss_seen;
static int32_t g_enemies_gone;
static int32_t g_windows_living_start;
static int32_t g_actor_pass_frames, g_live_frames, g_blocked_frames;
static int32_t g_blocked_dialogue, g_blocked_choice, g_blocked_equip, g_blocked_floor_intro;
static int32_t g_blocked_ticker, g_blocked_pause, g_blocked_portal, g_blocked_floor_end;
static int32_t g_blocked_fade, g_blocked_scene, g_blocked_slowmo;
static int g_stopped;
static const char *g_stop_reason = "";
static db_totals_t g_base_totals;
static db_actor_snap_t g_snap[ACTOR_COUNT];
static db_actor_snap_t g_window_snap[ACTOR_COUNT];
static int g_gone_recorded[ACTOR_COUNT];

static db_totals_t g_totals;

#if DB_AREA_ENABLED
enum {
    DB_AREA_KIND_NONE = 0,
    DB_AREA_KIND_HALL = 1,
    DB_AREA_KIND_SHOP = 2
};
static int g_area_kind = DB_AREA_KIND_NONE;
static int g_area_started;
static int g_area_scene_init_logged;
static int g_area_scene_loaded_seen;
static int g_house_loaded;
static int g_area_house_changed;
static int g_area_scene_changed;
static int g_area_wrong_scene;
static int32_t g_area_moving_frames;
static double g_area_path_length;
static int32_t g_area_cap_moving_frames;
static double g_area_cap_path_length;
static int32_t g_area_customer_frames;
static const char *g_area_cap_stop_reason = "";
static uint32_t g_area_blocked_seen_mask;
static uint32_t g_area_settle_blocked_mask;

typedef struct {
    int have_prev;
    int pos_ok, hist_ok;
    float px, pz, hx, hz;
} db_area_motion_t;
static db_area_motion_t g_area_win_motion, g_area_cap_motion;

typedef struct {
    uint32_t window_first, window_last, window_frames;
    int32_t actor_pass_frames, live_frames, blocked_frames;
    uint32_t sim_ticks, live_sim_ticks;
    int32_t actor_pass_ticks;
    int32_t zero_tick_frames, one_tick_frames, double_tick_frames;
    int32_t multi_tick_frames, max_ticks_per_frame;
    int32_t blocked_dialogue, blocked_choice, blocked_equip, blocked_floor_intro;
    int32_t blocked_ticker, blocked_pause, blocked_portal, blocked_floor_end;
    int32_t blocked_fade, blocked_scene, blocked_slowmo, blocked_menu;
    int32_t living_max, living_min, living_end, enemies_gone;
    int32_t ai_changes, ai_moved;
    int32_t boss_present_frames, boss_changes, boss_seen;
    float party_hp_min;
} db_area_window_snap_t;
static db_area_window_snap_t g_area_win_snap;
static int g_area_win_snap_valid;
static int32_t g_blocked_menu;
/* Scripted area walk: deterministic game-step loop.  Directions are normal
 * controller d-pad bits only (RIGHT/DOWN/LEFT/UP = 0x1/0x8/0x2/0x4); no
 * action/menu/cancel bit is ever written.  Each leg lasts 45 game steps, or
 * turns to the next direction after 10 game steps without a position change
 * (a wall). */
#define DB_AREA_WALK_LEG_STEPS 45u
#define DB_AREA_WALK_STUCK_STEPS 10u
#define DB_AREA_WALK_MOVE_EPS 0.0001
static const uint16_t k_area_walk_masks[4] = {
    0x0001u, /* RIGHT */
    0x0008u, /* DOWN  */
    0x0002u, /* LEFT  */
    0x0004u  /* UP    */
};
static int g_area_result_written;
static int g_area_walk_have_step;
static uint32_t g_area_walk_last_step;
static int g_area_walk_dir;
static uint32_t g_area_walk_leg_steps;
static uint32_t g_area_walk_stuck_steps;
static float g_area_walk_last_x, g_area_walk_last_z;
static int g_area_walk_pos_valid;

static void area_walk_reset(void)
{
    g_area_walk_have_step = 0;
    g_area_walk_last_step = 0;
    g_area_walk_dir = 0;
    g_area_walk_leg_steps = 0;
    g_area_walk_stuck_steps = 0;
    g_area_walk_last_x = 0.0f;
    g_area_walk_last_z = 0.0f;
    g_area_walk_pos_valid = 0;
}

void dungeon_bench_area_walk_input(void)
{
    if (!g_active || g_area_kind == DB_AREA_KIND_NONE || !g_area_started)
        return;
    if (g_state == DB_DONE || g_area_result_written)
        return;
    const uint32_t step = g_sim_frame_count;
    const float x = g_party.pos[0][0];
    const float z = g_party.pos[0][2];
    const int pos_ok = isfinite(x) && isfinite(z);
    if (!g_area_walk_have_step) {
        g_area_walk_have_step = 1;
        g_area_walk_last_step = step;
        g_area_walk_dir = 0;
        g_area_walk_leg_steps = 0;
        g_area_walk_stuck_steps = 0;
        g_area_walk_last_x = x;
        g_area_walk_last_z = z;
        g_area_walk_pos_valid = pos_ok;
    } else if (step != g_area_walk_last_step) {
        int moved = 0;
        if (pos_ok && g_area_walk_pos_valid) {
            const double dx = (double)x - (double)g_area_walk_last_x;
            const double dz = (double)z - (double)g_area_walk_last_z;
            const double eps = DB_AREA_WALK_MOVE_EPS;
            moved = (dx * dx + dz * dz) > eps * eps;
        }
        g_area_walk_last_step = step;
        g_area_walk_last_x = x;
        g_area_walk_last_z = z;
        g_area_walk_pos_valid = pos_ok;
        if (moved) {
            g_area_walk_stuck_steps = 0;
        } else if (g_area_walk_stuck_steps < 1000000u) {
            g_area_walk_stuck_steps++;
        }
        if (g_area_walk_leg_steps < 1000000u)
            g_area_walk_leg_steps++;
        if (g_area_walk_stuck_steps >= DB_AREA_WALK_STUCK_STEPS ||
            g_area_walk_leg_steps >= DB_AREA_WALK_LEG_STEPS) {
            g_area_walk_dir = (g_area_walk_dir + 1) & 3;
            g_area_walk_leg_steps = 0;
            g_area_walk_stuck_steps = 0;
        }
    }
    g_input_state[0].buttons = k_area_walk_masks[g_area_walk_dir];
}
#endif

#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
static int is_boss_type(int32_t t)
{
    if (t < 0 || t >= ENEMY_COUNT) return 0;
    if (g_enemy[t].flags == 1) return 1;
    switch (t) {
    case 23: case 24: case 25: case 27: case 28: case 41: case 54:
    case 59: case 60: case 61: case 62: case 63: case 64: case 65: case 66:
    case 67: case 68: case 69: case 70: case 71: case 72: case 73: case 74:
    case 75: case 76: case 77: case 78:
        return 1;
    default:
        return 0;
    }
}
/* Types 43/49/55 are in stage_gate_boss_id_allowed() (0x2b/0x31/0x37) and
 * have boss death handling in actor_dying(), but also exist as ordinary
 * records.  Mark one as boss only on a real 3x3 boss arena when it carries
 * the boss-spawn state 8 (enemy_place_boss sets 0xa54=8; floor placement
 * leaves it 0) or was already latched as such while alive. */
static int8_t g_boss_extra_role[ACTOR_COUNT];
static int boss_extra_actor(const actor_t *a, int idx)
{
    const int32_t t = act_geti(a, ACT_TYPE);
    if (t != 43 && t != 49 && t != 55) return 0;
    if (!(g_floor_w == 3 && g_floor_h == 3)) return 0;
    if (idx >= 0 && idx < ACTOR_COUNT && g_boss_extra_role[idx]) return 1;
    if (act_geti(a, 0xa54) == 8) {
        if (idx >= 0 && idx < ACTOR_COUNT) g_boss_extra_role[idx] = 1;
        return 1;
    }
    return 0;
}
static int actor_is_boss_at(int idx, const actor_t *a)
{
    if (is_boss_type(act_geti(a, ACT_TYPE))) return 1;
    return boss_extra_actor(a, idx);
}
#else
static int is_boss_type(int32_t t)
{
    if (t < 0 || t >= ENEMY_COUNT) return 0;
    if (g_enemy[t].flags != 0) return 1;
    switch (t) {
    case 25: case 27: case 28: case 41: case 61: case 64:
    case 72: case 73: case 74: case 75: case 76:
        return 1;
    default:
        return 0;
    }
}
#endif

static int is_actor_ptr(const void *p)
{
    const unsigned char *b = (const unsigned char *)p;
    const unsigned char *lo = (const unsigned char *)&g_actor[0];
    const unsigned char *hi = (const unsigned char *)&g_actor[ACTOR_COUNT];
    return b >= lo && b < hi && ((size_t)(b - lo) % sizeof(actor_t)) == 0;
}

#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
static int actor_ptr_is_boss(const void *p)
{
    if (!is_actor_ptr(p)) return 0;
    const actor_t *a = (const actor_t *)p;
    const int idx = (int)(a - &g_actor[0]);
    return actor_is_boss_at(idx, a);
}
#else
static int actor_ptr_is_boss(const void *p)
{
    if (!is_actor_ptr(p)) return 0;
    const actor_t *a = (const actor_t *)p;
    return is_boss_type(act_geti(a, ACT_TYPE));
}
#endif

static void db_log(const char *line)
{
    if (g_logger) g_logger(line);
}

/* ---------------- Deterministic layout: seed + stable hashes ---------- */

/* Fixed seed derived only from (dungeon, floor).  FNV-1a over the two
 * little-endian words with a domain tag and a final avalanche. */
uint32_t dungeon_bench_layout_seed_for(int32_t dungeon, int32_t floor)
{
    uint32_t h = 2166136261u;
    const uint32_t words[3] = {
        0x424d4932u,                 /* domain tag; fixes the layouts */
        (uint32_t)dungeon,
        (uint32_t)floor,
    };
    for (int w = 0; w < 3; w++) {
        for (int i = 0; i < 4; i++) {
            h ^= (words[w] >> (8 * i)) & 0xffu;
            h *= 16777619u;
        }
    }
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    if (h == 0) h = 1u;
    return h;
}

static uint64_t db_hash_u32(uint64_t h, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        h ^= (uint64_t)((v >> (8 * i)) & 0xffu);
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t db_hash_i32(uint64_t h, int32_t v)
{
    return db_hash_u32(h, (uint32_t)v);
}

static uint64_t db_hash_f32(uint64_t h, float v)
{
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    return db_hash_u32(h, bits);
}

/* Stable canonical hash of the floor layout globals (no padding / no
 * visited flags: room.pad is runtime state written during play). */
static uint64_t db_layout_hash(void)
{
    uint64_t h = 14695981039346656037ULL;
    const uint32_t tag = 0x4c41594fu;   /* "LAYO" */
    h = db_hash_u32(h, tag);
    h = db_hash_i32(h, g_floor_w);
    h = db_hash_i32(h, g_floor_h);
    h = db_hash_i32(h, g_floor_ncells);
    h = db_hash_i32(h, g_floor_rooms_total);
    h = db_hash_i32(h, g_floor_extra_n);
    h = db_hash_i32(h, g_floor_c148);
    h = db_hash_i32(h, g_floor_origin[0]);
    h = db_hash_i32(h, g_floor_origin[1]);
    /* The grid is stored compactly (stride W); entries outside W*H are
     * stale from an earlier floor, so hash only the live rectangle. */
    int32_t gw = g_floor_w, gh = g_floor_h;
    if (gw < 0) gw = 0;
    if (gw > FLOOR_GRID_STRIDE) gw = FLOOR_GRID_STRIDE;
    if (gh < 0) gh = 0;
    if (gh > FLOOR_GRID_STRIDE) gh = FLOOR_GRID_STRIDE;
    for (int32_t y = 0; y < gh; y++)
        for (int32_t x = 0; x < gw; x++)
            h = db_hash_i32(h, g_floor_grid[y * gw + x]);
    for (int i = 0; i < FLOOR_GRID_CELLS; i++)
        h = db_hash_i32(h, g_floor_maze[i]);
    for (int i = 0; i < FLOOR_GRID_CELLS; i++) {
        const floor_room_t *rm = &g_floor_rooms[i];
        h = db_hash_i32(h, rm->type);
        h = db_hash_i32(h, rm->pat);
        h = db_hash_i32(h, rm->var);
    }
    h = db_hash_i32(h, g_floor_marks[0][0]);
    h = db_hash_i32(h, g_floor_marks[0][1]);
    h = db_hash_i32(h, g_floor_marks[1][0]);
    h = db_hash_i32(h, g_floor_marks[1][1]);
    for (int32_t i = 0; i < g_floor_extra_n && 2 + i < FLOOR_MARKS_MAX; i++) {
        h = db_hash_i32(h, g_floor_marks[2 + i][0]);
        h = db_hash_i32(h, g_floor_marks[2 + i][1]);
    }
    int list_n = g_floor_ncells;
    if (list_n < 0) list_n = 0;
    if (list_n > FLOOR_LIST_MAX) list_n = FLOOR_LIST_MAX;
    for (int i = 0; i < list_n; i++) {
        h = db_hash_i32(h, g_floor_list[i][0]);
        h = db_hash_i32(h, g_floor_list[i][1]);
    }
    for (int i = 0; i < FLOOR_PICK_MAX; i++) {
        if (g_floor_pick_type[i] == 0) break;
        h = db_hash_i32(h, g_floor_pick_cell[i][0]);
        h = db_hash_i32(h, g_floor_pick_cell[i][1]);
        h = db_hash_i32(h, g_floor_pick_type[i]);
        h = db_hash_i32(h, g_floor_pick_flag[i]);
        h = db_hash_f32(h, g_floor_pick_pos[i][0]);
        h = db_hash_f32(h, g_floor_pick_pos[i][1]);
        h = db_hash_f32(h, g_floor_pick_pos[i][2]);
    }
    h = db_hash_f32(h, g_scene1_stage_player_default_pos[0]);
    h = db_hash_f32(h, g_scene1_stage_player_default_pos[1]);
    h = db_hash_f32(h, g_scene1_stage_player_default_pos[2]);
    return h;
}

/* Stable canonical hash of living enemy types + positions in actor-table
 * order (enemy type, placement variant, exact IEEE-754 position bits). */
static uint64_t db_enemy_hash(int32_t *living_out)
{
    uint64_t h = 14695981039346656037ULL;
    const uint32_t tag = 0x454e4d59u;   /* "ENMY" */
    h = db_hash_u32(h, tag);
    int32_t living = 0;
    int32_t enemies = 0;
    for (int i = 0; i < ACTOR_COUNT; i++) {
        const actor_t *a = &g_actor[i];
        if (act_geti(a, ACT_INUSE) != 1 || act_getf(a, ACT_HP) <= 0.0f) continue;
        living++;
        const int32_t type = act_geti(a, ACT_TYPE);
        if (type < 0 || type >= ENEMY_COUNT) continue;
        enemies++;
        h = db_hash_i32(h, i);
        h = db_hash_i32(h, type);
        h = db_hash_i32(h, act_geti(a, ACT_GROUP_VAR));
        h = db_hash_f32(h, act_getf(a, ACT_POS + 0));
        h = db_hash_f32(h, act_getf(a, ACT_POS + 4));
        h = db_hash_f32(h, act_getf(a, ACT_POS + 8));
    }
    h = db_hash_i32(h, enemies);
    if (living_out) *living_out = living;
    return h;
}

void dungeon_bench_layout_hashes(uint64_t *layout_hash, uint64_t *enemy_hash,
                                 int32_t *living_out)
{
    int32_t living = 0;
    uint64_t lh = db_layout_hash();
    uint64_t eh = db_enemy_hash(&living);
    if (layout_hash) *layout_hash = lh;
    if (enemy_hash) *enemy_hash = eh;
    if (living_out) *living_out = living;
}

static void emit_layout_event(const char *phase, uint32_t frame)
{
    if (!g_active || g_idx >= (uint32_t)g_target_count) return;
    const dungeon_bench_target_t *t = &g_targets[g_idx];
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (phase && (strcmp(phase, "window_start") == 0 ||
                  strcmp(phase, "capacity_start") == 0))
        fillcut_stats_reset();
#endif
    int32_t living = 0;
    uint64_t lh = 0, eh = 0;
    dungeon_bench_layout_hashes(&lh, &eh, &living);
    uint64_t sh = lh ^ (eh * 0x9e3779b97f4a7c15ULL);
    sh ^= sh >> 29;
    sh *= 0xbf58476d1ce4e5b9ULL;
    sh ^= sh >> 32;
    char buf[768];
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_layout\",\"schema\":\"dungeon_bench.v1\","
             "\"phase\":\"%s\",\"frame\":%u,\"tick\":%u,\"index\":%u,"
             "\"dungeon\":%d,\"floor\":%d,\"stage\":%d,"
             "\"stage_expected\":%u,\"stage_actual\":%d,"
             "\"seed\":%u,\"living\":%d,"
             "\"layout_hash\":\"%016llx\",\"enemy_hash\":\"%016llx\","
             "\"state_hash\":\"%016llx\"}",
             phase ? phase : "", frame, (unsigned)g_sim_frame_count, g_idx,
             t->dungeon, t->floor, (int)g_stage_b4dc,
             g_load_expected_stage, (int)g_stage_b4dc,
             (unsigned)g_layout_seed, living,
             (unsigned long long)lh, (unsigned long long)eh,
             (unsigned long long)sh);
    db_log(buf);
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    if (phase && strcmp(phase, "window_end") == 0)
        emit_vert_jobs_event(frame, "window");
    else if (phase && strcmp(phase, "capacity_end") == 0)
        emit_vert_jobs_event(frame, "capacity");
#endif
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT
    if (phase && (strcmp(phase, "window_end") == 0 ||
                  strcmp(phase, "capacity_end") == 0)) {
        const fillcut_stats *s = fillcut_stats_get();
        const char *win = strcmp(phase, "window_end") == 0
                              ? "window" : "capacity";
        char fc[4096];
        snprintf(fc, sizeof fc,
            "{\"event\":\"fill_cut\",\"schema\":\"dungeon_bench.v1\","
            "\"frame\":%u,\"index\":%u,\"dungeon\":%d,\"floor\":%d,"
            "\"window\":\"%s\",\"path_order\":\"stock,keep,tint,texture\","
            "\"draws\":%llu,\"triangles\":%llu,"
            "\"keep_draws\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu],"
            "\"keep_triangles\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu],"
            "\"keep_strong\":%llu,\"keep_weak\":%llu,\"keep_legacy\":%llu,"
            "\"tint_draws\":%llu,\"tint_triangles\":%llu,"
            "\"texture_draws\":%llu,\"texture_triangles\":%llu,"
            "\"stock_draws\":%llu,\"stock_triangles\":%llu,"
            "\"large_draws\":%llu,\"large_refused\":%llu,"
            "\"dropped_triangles\":%llu,"
            "\"refuse\":{\"disabled_part\":%llu,\"program_missing\":%llu,"
            "\"target_alpha\":%llu,\"depth_write\":%llu,"
            "\"texture_unproven\":%llu,\"border_mode\":%llu,\"mips\":%llu,"
            "\"vertex_alpha\":%llu,\"blend_noop_proof\":%llu,\"haze\":%llu,"
            "\"bias\":%llu,\"scale_not_constant\":%llu,"
            "\"no_grid\":%llu,\"grid_not_safe\":%llu},"
            "\"class_draws\":{\"stage\":[%llu,%llu,%llu,%llu],"
            "\"hud\":[%llu,%llu,%llu,%llu],"
            "\"overlay\":[%llu,%llu,%llu,%llu],"
            "\"effect\":[%llu,%llu,%llu,%llu],"
            "\"shadow\":[%llu,%llu,%llu,%llu],"
            "\"actor\":[%llu,%llu,%llu,%llu],"
            "\"model\":[%llu,%llu,%llu,%llu]},"
            "\"water_pass2\":{\"seen\":%d,\"path\":\"%s\","
            "\"reason\":\"%s\",\"draws\":%llu,\"stock_draws\":%llu,"
            "\"waterdrawcode\":%d,\"alpha\":%.7g,"
            "\"scale\":[%.7g,%.7g,%.7g],"
            "\"bias\":[%.7g,%.7g,%.7g]}}",
            frame, g_idx, t->dungeon, t->floor, win,
            (unsigned long long)s->draws, (unsigned long long)s->triangles,
            (unsigned long long)s->keep_draws[0], (unsigned long long)s->keep_draws[1],
            (unsigned long long)s->keep_draws[2], (unsigned long long)s->keep_draws[3],
            (unsigned long long)s->keep_draws[4], (unsigned long long)s->keep_draws[5],
            (unsigned long long)s->keep_draws[6],
            (unsigned long long)s->keep_triangles[0], (unsigned long long)s->keep_triangles[1],
            (unsigned long long)s->keep_triangles[2], (unsigned long long)s->keep_triangles[3],
            (unsigned long long)s->keep_triangles[4], (unsigned long long)s->keep_triangles[5],
            (unsigned long long)s->keep_triangles[6],
            (unsigned long long)s->keep_strong,
            (unsigned long long)s->keep_weak,
            (unsigned long long)s->keep_legacy,
            (unsigned long long)s->tint_draws,
            (unsigned long long)s->tint_triangles,
            (unsigned long long)s->texture_draws,
            (unsigned long long)s->texture_triangles,
            (unsigned long long)s->stock_draws,
            (unsigned long long)s->stock_triangles,
            (unsigned long long)s->large_draws,
            (unsigned long long)s->large_refused,
            (unsigned long long)s->dropped_triangles,
            (unsigned long long)s->refuse[FILLCUT_REFUSE_DISABLED_PART],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_PROGRAM_MISSING],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_TARGET_ALPHA],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_DEPTH_WRITE],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_TEXTURE_UNPROVEN],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_BORDER],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_MIPS],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_VERTEX_ALPHA],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_BLEND_NOOP_PROOF],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_HAZE],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_BIAS],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_SCALE_NOT_CONSTANT],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_NO_GRID],
            (unsigned long long)s->refuse[FILLCUT_REFUSE_GRID_NOT_SAFE],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_STAGE][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_STAGE][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_STAGE][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_STAGE][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_HUD][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_HUD][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_HUD][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_HUD][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_OVERLAY][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_OVERLAY][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_OVERLAY][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_OVERLAY][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_EFFECT][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_EFFECT][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_EFFECT][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_EFFECT][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_SHADOW][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_SHADOW][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_SHADOW][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_SHADOW][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_ACTOR][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_ACTOR][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_ACTOR][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_ACTOR][3],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_MODEL][0],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_MODEL][1],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_MODEL][2],
            (unsigned long long)s->class_draws[FILLCUT_CLASS_MODEL][3],
            s->water_seen,
            fillcut_path_name(s->water_path),
            fillcut_refuse_name(s->water_reason),
            (unsigned long long)s->water_draws,
            (unsigned long long)s->water_stock_draws,
            s->waterdrawcode, (double)s->water_alpha,
            (double)s->water_scale[0], (double)s->water_scale[1],
            (double)s->water_scale[2], (double)s->water_bias[0],
            (double)s->water_bias[1], (double)s->water_bias[2]);
        db_log(fc);
    }
#endif
}

/* Called at the very top of load_stage(), before any load-time RNG draw
 * (floor layout, actor_spawn_reset, enemy placement).  No-op unless the
 * bench is loading its current target. */
void dungeon_bench_before_stage_load(void)
{
#if DB_AREA_ENABLED
    if (g_active && g_area_started && g_state != DB_DONE)
        g_area_scene_changed = 1;
#endif
    if (!g_active) return;
    if (g_state != DB_LOADING || g_idx >= (uint32_t)g_target_count) return;
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    if (g_stage_b4dc != (int32_t)g_load_expected_stage) return;
    if (g_scene1_combat_stage_id != t->dungeon ||
        stage_gate_get_next() != t->floor) return;
    g_layout_seed = dungeon_bench_layout_seed_for(t->dungeon, t->floor);
    rng_seed(g_layout_seed);
    g_window_seed_pending = 0;
}

/* Called at the start of sim_step_a(): a real simulation-tick boundary,
 * before this tick consumes any RNG.  Re-applies the window/capacity seed
 * armed at the end of the preceding presented frame. */
void dungeon_bench_tick_boundary(void)
{
    if (!g_active || !g_window_seed_pending) return;
    if (g_idx >= (uint32_t)g_target_count) {
        g_window_seed_pending = 0;
        return;
    }
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    g_layout_seed = dungeon_bench_layout_seed_for(t->dungeon, t->floor);
    rng_seed(g_layout_seed);
    g_window_seed_pending = 0;
}

static int valid_floor(int d, int f)
{
    if (d < 0 || d > 5) return 0;
    return f >= 0 && f < floor_layout_floor_count(d);
}

static int find_compiled(int d, int f)
{
    int n = (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]);
    for (int i = 0; i < n; i++)
        if (k_compiled_targets[i].dungeon == d && k_compiled_targets[i].floor == f)
            return i;
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    for (int i = 0; i < DB_BOSS_TARGET_COUNT; i++)
        if (k_boss_targets[i].dungeon == d && k_boss_targets[i].floor == f)
            return n + i;
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    for (int i = 0; i < DB_SPECIAL_TARGET_COUNT; i++)
        if (k_special_targets[i].dungeon == d && k_special_targets[i].floor == f)
            return n + DB_BOSS_TARGET_COUNT + i;
#endif
#endif
    return -1;
}

#if DB_AREA_ENABLED
static void area_configure_target(int kind)
{
    g_area_kind = kind;
    g_targets[0].dungeon = (kind == DB_AREA_KIND_HALL) ? 0 : -1;
    g_targets[0].floor = (kind == DB_AREA_KIND_HALL) ? 0 : -1;
    g_targets[0].boss = 0;
    g_target_count = 1;
}

/* Area targets file: the format is unchanged (optional read-only text file,
 * blank/comment lines skipped), but the only accepted content is the single
 * line matching this build's area (`hall` for VITA_BENCH_HALL, `shop` for
 * VITA_BENCH_SHOP).  Anything else is malformed (target_source=2) and keeps
 * the compiled-in single area target, exactly like the dungeon loader. */
static int area_parse_target_line(const char *p, int *kind_out)
{
    char tok[32];
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (n + 1 >= sizeof tok) return 0;
        tok[n++] = *p++;
    }
    tok[n] = '\0';
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '\0' || n == 0) return 0;
    if (strcmp(tok, "hall") == 0 && DB_AREA_HALL) {
        *kind_out = DB_AREA_KIND_HALL;
        return 1;
    }
    if (strcmp(tok, "shop") == 0 && DB_AREA_SHOP) {
        *kind_out = DB_AREA_KIND_SHOP;
        return 1;
    }
    return 0;
}

static void load_area_target_from_file(const char *path)
{
    if (!path || !path[0]) return;
    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    int kind = DB_AREA_HALL ? DB_AREA_KIND_HALL : DB_AREA_KIND_SHOP;
    int n = 0, bad = 0;
    char line[256];
    while (fgets(line, sizeof line, fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '\0' || *p == '#') continue;
        int k = DB_AREA_KIND_NONE;
        if (!area_parse_target_line(p, &k) || n >= 1) { bad = 1; break; }
        kind = k;
        n++;
    }
    fclose(fp);
    if (bad || n != 1) {
        g_target_source = 2;
        return;
    }
    area_configure_target(kind);
    g_target_source = 1;
}
#endif

static void load_targets_from_file(const char *path)
{
    if (!path || !path[0]) return;
    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    dungeon_bench_target_t tmp[DUNGEON_BENCH_MAX_TARGETS];
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    int seen[DB_COMPILED_TARGET_COUNT] = { 0 };
#else
    int seen[(int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0])] = { 0 };
#endif
    int n = 0, bad = 0;
    char line[256];
    while (fgets(line, sizeof line, fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '\0' || *p == '#') continue;
        int a = -1, b = -1, c = -1;
        if (sscanf(p, "%d %d %d", &a, &b, &c) >= 2) {
            int k = find_compiled(a, b);
            if (k < 0 || seen[k] || n >= DUNGEON_BENCH_MAX_TARGETS) { bad = 1; break; }
            /* The optional file may select a smoke subset of the compiled
             * targets, but it may never downgrade a boss target or duplicate
             * one: the compiled boss flag is authoritative and c, if given,
             * must agree with it. */
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
            {
                dungeon_bench_target_t picked;
                if (!db_compiled_target_at_index(k, &picked)) { bad = 1; break; }
                if (c >= 0 && (c ? 1 : 0) != picked.boss) { bad = 1; break; }
                seen[k] = 1;
                tmp[n] = picked;
                n++;
            }
#else
            if (c >= 0 && (c ? 1 : 0) != k_compiled_targets[k].boss) { bad = 1; break; }
            seen[k] = 1;
            tmp[n] = k_compiled_targets[k];
            n++;
#endif
        } else if (sscanf(p, "%d", &a) == 1) {
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
            int k = DB_COMPILED_TARGET_COUNT;
            dungeon_bench_target_t picked;
            if (a < 0 || a >= k || seen[a] || n >= DUNGEON_BENCH_MAX_TARGETS ||
                !db_compiled_target_at_index(a, &picked)) { bad = 1; break; }
            seen[a] = 1;
            tmp[n++] = picked;
#else
            int k = (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]);
            if (a < 0 || a >= k || seen[a] || n >= DUNGEON_BENCH_MAX_TARGETS) { bad = 1; break; }
            seen[a] = 1;
            tmp[n++] = k_compiled_targets[a];
#endif
        } else {
            bad = 1;
            break;
        }
    }
    fclose(fp);
    if (bad || n == 0) {
        g_target_source = 2;
        return;
    }
    memcpy(g_targets, tmp, sizeof(tmp[0]) * (size_t)n);
    g_target_count = n;
    g_target_source = 1;
}

void dungeon_bench_set_logger(void (*fn)(const char *line))
{
    g_logger = fn;
}

/* Prepare the in-memory work record for a benchmark target.  Only RAM is
 * touched; save_io.c blocks every save write while the diagnostic is active.
 * Story mode 2 (+0x2dd64) skips the story dialogues; the event flags hold the
 * per-floor state machines at their fight entry instead of a story beat:
 *   +0x2bce2=0 +0x2bcf8=0  dungeon 3 first-trip / return beats off
 *   +0x2bce4=0 +0x2bce5=0 +0x2bce7=0  Griff first-time/beaten flags clear
 *   +0x2bcfe=0  Lapis 30F boss suppression / d4 event arm off
 *   +0x2bd12=0  Tielle not marked beaten
 *   +0x2bd20=0  floor enemy spawning allowed
 *   +0x2bd16=1  hurry-up dialogue already seen (regular floors)
 *   +0x2bd00=0 +0x2bcff=0 +0x2bd13=0 +0x2bd14=0 Lapis event first-visit flags
 *   +0x2bcba=0 +0x2bc8c=0 +0x2bc8d=0 story-seen flags
 */
static void prepare_work_record(void)
{
    uint8_t *rec = save_work_bank_at(save_work_active_slot());
    if (!rec) return;
    if (!g_flag_saved_ok) {
        g_work_rec = rec;
        for (int i = 0; i < FLAG_N; i++) g_flag_saved[i] = rec[k_flag_bytes[i]];
        memcpy(&g_mode_saved, rec + 0x2dd64, 4);
        g_flag_saved_ok = 1;
    }
    for (int i = 0; i < FLAG_N; i++) rec[k_flag_bytes[i]] = k_flag_values[i];
    int32_t mode = 2;
    memcpy(rec + 0x2dd64, &mode, 4);
}

static void restore_work_record(void)
{
    if (!g_flag_saved_ok || !g_work_rec) return;
    for (int i = 0; i < FLAG_N; i++) g_work_rec[k_flag_bytes[i]] = g_flag_saved[i];
    memcpy(g_work_rec + 0x2dd64, &g_mode_saved, 4);
    g_flag_saved_ok = 0;
    g_work_rec = NULL;
}

void dungeon_bench_init(const char *target_file)
{
#if DB_AREA_ENABLED
    (void)db_signal_init(&g_signal,
                         DUNGEON_BENCH_SIGNAL_REQ_PATH,
                         DUNGEON_BENCH_SIGNAL_TMP_PATH,
                         DUNGEON_BENCH_SIGNAL_DONE_PATH);
    area_configure_target(DB_AREA_HALL ? DB_AREA_KIND_HALL : DB_AREA_KIND_SHOP);
    g_target_source = 0;
    if (target_file) load_area_target_from_file(target_file);
#else
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    int n = DB_COMPILED_TARGET_COUNT;
#else
    int n = (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]);
#endif
    (void)db_signal_init(&g_signal,
                         DUNGEON_BENCH_SIGNAL_REQ_PATH,
                         DUNGEON_BENCH_SIGNAL_TMP_PATH,
                         DUNGEON_BENCH_SIGNAL_DONE_PATH);
    memcpy(g_targets, k_compiled_targets, sizeof(k_compiled_targets));
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    memcpy(g_targets + (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]),
           k_boss_targets, sizeof(k_boss_targets));
#endif
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    memcpy(g_targets + (int)(sizeof k_compiled_targets / sizeof k_compiled_targets[0]) +
                              DB_BOSS_TARGET_COUNT,
           k_special_targets, sizeof(k_special_targets));
#endif
    g_target_count = n;
    g_target_source = 0;
    if (target_file) load_targets_from_file(target_file);
#endif
    g_active = 1;
    g_init_logged = 0;
    g_state = DB_IDLE;
    g_started = 0;
    g_aborted = 0;
    g_halted = 0;
    g_halt_reason = "";
    g_actor_pass_calls = 0;
    g_frame_actor_pass = 0;
    g_settle_left = 0;
    g_live_wait = 0;
    g_quiet_frames = 0;
    g_idx = 0;
    g_emitted_count = 0;
    g_layout_seed = 0;
    g_window_seed_pending = 0;
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    db_special_mode_restore();
    g_special_saved_ok = 0;
    g_special_saved_mode = 0;
    g_special_saved_pos = 0;
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    memset(&g_fp_stats_prev, 0, sizeof g_fp_stats_prev);
    g_fp_stats_have_prev = 0;
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    memset(&g_vj_stats_prev, 0, sizeof g_vj_stats_prev);
    g_vj_stats_have_prev = 0;
#endif
    g_stopped = 0;
    g_stop_reason = "";
    memset(&g_place, 0, sizeof g_place);
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    g_place_wait_frames = 0;
    g_place_attempts = 0;
    memset(g_boss_extra_role, 0, sizeof g_boss_extra_role);
    (void)valid_floor;
#endif
    memset(&g_totals, 0, sizeof g_totals);
    memset(g_snap, 0, sizeof g_snap);
    memset(g_window_snap, 0, sizeof g_window_snap);
    memset(g_gone_recorded, 0, sizeof g_gone_recorded);
#if DB_AREA_ENABLED
    g_area_started = 0;
    g_area_scene_init_logged = 0;
    g_area_scene_loaded_seen = 0;
    g_house_loaded = 0;
    g_area_house_changed = 0;
    g_area_scene_changed = 0;
    g_area_wrong_scene = 0;
    g_area_moving_frames = 0;
    g_area_path_length = 0.0;
    g_area_cap_moving_frames = 0;
    g_area_cap_path_length = 0.0;
    g_area_customer_frames = 0;
    g_area_cap_stop_reason = "";
    g_area_blocked_seen_mask = 0;
    g_area_settle_blocked_mask = 0;
    memset(&g_area_win_motion, 0, sizeof g_area_win_motion);
    memset(&g_area_cap_motion, 0, sizeof g_area_cap_motion);
    memset(&g_area_win_snap, 0, sizeof g_area_win_snap);
    g_area_win_snap_valid = 0;
    g_blocked_menu = 0;
    g_area_result_written = 0;
    area_walk_reset();
#if DB_CAPACITY_ENABLED
    g_area_vsync_restored = 1;
#endif
#endif
    /* Do not snapshot/rewrite the working record here: at boot this runs
     * before the save has been loaded into the working arena.  The snapshot
     * is taken lazily at the first request_target(), after load and after
     * the normal route has used the unmodified save, and restored by
     * dungeon_bench_shutdown(). */
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    {
        int n = 0;
        const dungeon_tour_stop_t *stops = dungeon_tour_stops(&n);
        if (n > DUNGEON_BENCH_MAX_TARGETS) n = DUNGEON_BENCH_MAX_TARGETS;
        g_target_count = n;
        for (int i = 0; i < n; i++) {
            g_targets[i].dungeon = stops[i].dungeon;
            g_targets[i].floor = stops[i].floor;
            g_targets[i].boss = 0;
        }
        g_idx = 0;
        g_target_source = 0;
        dungeon_tour_init(&g_dungeon_tour, g_sim_frame_count);
        g_dungeon_tour_load_pending = 0;
        g_dungeon_tour_placed = 0;
        (void)valid_floor;
    }
#endif
}

void dungeon_bench_shutdown(void)
{
#if DB_CAPACITY_ENABLED
    capacity_restore_vsync();
#endif
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    db_special_mode_restore();
#endif
    restore_work_record();
    g_window_seed_pending = 0;
    g_active = 0;
    g_halted = 0;
}

int dungeon_bench_active(void) { return g_active; }
int dungeon_bench_save_blocked(void) { return g_active; }
int dungeon_bench_sim_halted(void) { return g_active && g_halted; }
int dungeon_bench_block_transition(void) { return g_active && g_halted; }

void dungeon_bench_note_save_block(void)
{
    if (g_active) g_totals.save_block_attempts++;
}

int dungeon_bench_note_party_damage(float *hp)
{
    if (!g_active || !hp) return 0;
    if (*hp < 1.0f) {
        *hp = 1.0f;
        g_totals.keepalive_events++;
        return 1;
    }
    return 0;
}

void dungeon_bench_note_keepalive(void)
{
    if (g_active) g_totals.keepalive_events++;
}

void dungeon_bench_note_actor_pass(void)
{
    if (g_active) {
        g_actor_pass_calls++;
#if DB_CAPACITY_ENABLED
        if (g_state == DB_WINDOW || g_state == DB_CAP_FREE) g_actor_pass_ticks++;
#else
        if (g_state == DB_WINDOW) g_actor_pass_ticks++;
#endif
    }
}

void dungeon_bench_note_stage_loaded(int32_t stage)
{
#if DB_AREA_ENABLED
    if (g_active) {
        if (g_area_started && g_state != DB_DONE) g_area_scene_changed = 1;
        else if (!g_area_started) g_area_scene_loaded_seen = 1;
        return;
    }
#endif
    if (!g_active || g_state != DB_LOADING) return;
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    if (stage != (int32_t)g_load_expected_stage) return;
#elif defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    if (stage != (int32_t)g_load_expected_stage) return;
#else
    if (stage != g_load_expected_stage) return;
#endif
    if (g_scene1_combat_stage_id != g_targets[g_idx].dungeon) return;
    if (stage_gate_get_next() != g_targets[g_idx].floor) return;
    g_load_seen = 1;
    g_load_frame = g_prev_frame + 1;
    emit_layout_event("load_complete", g_load_frame);
}

#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
void dungeon_bench_note_house_loaded(void)
{
    if (!g_active || g_area_kind != DB_AREA_KIND_SHOP) return;
    g_house_loaded = 1;
    if (g_area_started && g_state != DB_DONE) g_area_house_changed = 1;
}
#endif

void dungeon_bench_note_enemy_attack_record(const void *owner, int32_t rtype)
{
    (void)rtype;
    if (!g_active) return;
    g_totals.enemy_attack_records++;
    if (actor_ptr_is_boss(owner)) g_totals.boss_attack_records++;
}

void dungeon_bench_note_enemy_contact(const void *owner, int32_t rtype,
                                      int32_t hit, int32_t guard)
{
    (void)rtype;
    if (!g_active) return;
    g_totals.enemy_contacts++;
    if (actor_ptr_is_boss(owner)) g_totals.boss_contacts++;
    if (hit > 0 && guard == 0) {
        g_totals.enemy_damage_events++;
        g_totals.enemy_damage_total += hit;
    }
}

void dungeon_bench_note_party_hit_enemy(int32_t dmg)
{
    (void)dmg;
    if (!g_active) return;
    g_totals.party_hits_on_enemy++;
}

static void emit_init(uint32_t frame)
{
    char buf[768];
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_init\",\"schema\":\"dungeon_bench.v1\","
             "\"frame\":%u,\"flag\":\"VITA_DUNGEON_BENCH\",\"target_count\":%d,"
             "\"target_source\":%d,\"window_frames\":%u,\"settle_frames\":%u,"
             "\"load_timeout_frames\":%u,\"load_allowance_frames\":%u,"
             "\"quiet_frames\":%u,\"live_wait_frames\":%u,\"min_live_frames\":%u,"
             "\"party_keepalive\":1,\"levelup_blocked\":1,\"save_writes_blocked\":1,"
             "\"in_memory_only\":1,\"min_living_enemies\":1,\"work_mode\":2,"
             "\"work_flags_prepared\":1,\"placement\":1,\"live_required\":1,"
             "\"blocked_checks\":1,\"signal_enabled\":%d}",
             frame, g_target_count, g_target_source,
             DUNGEON_BENCH_WINDOW_FRAMES, DUNGEON_BENCH_SETTLE_FRAMES,
             DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES, DUNGEON_BENCH_LOAD_ALLOWANCE_FRAMES,
             DUNGEON_BENCH_QUIET_FRAMES, DUNGEON_BENCH_LIVE_WAIT_FRAMES,
             DUNGEON_BENCH_WINDOW_FRAMES, g_signal.enabled ? 1 : 0);
    db_log(buf);
}

static void snapshot_actor(db_actor_snap_t *s, const actor_t *a)
{
    s->valid = 1;
    s->type = act_geti(a, ACT_TYPE);
    static const size_t offs[8] = { 0xa54, 0xaf4, 0xb40, 0x1c, 0xa58, 0x440, 0xb18, 0xae4 };
    for (int k = 0; k < 8; k++) s->sig[k] = act_geti(a, offs[k]);
    s->px = act_getf(a, ACT_POS + 0);
    s->pz = act_getf(a, ACT_POS + 8);
    s->hp = act_getf(a, ACT_HP);
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    s->boss = actor_is_boss_at((int)(a - &g_actor[0]), a);
#else
    s->boss = is_boss_type(s->type);
#endif
}

static int snap_changed(const db_actor_snap_t *a, const db_actor_snap_t *b)
{
    if (!a->valid || a->type != b->type) return 1;
    for (int k = 0; k < 8; k++)
        if (a->sig[k] != b->sig[k]) return 1;
    if (fabsf(a->px - b->px) > 0.0001f || fabsf(a->pz - b->pz) > 0.0001f) return 1;
    if (fabsf(a->hp - b->hp) > 0.0001f) return 1;
    return 0;
}

/* ---------------- live / blocked classification ---------------- */
static uint32_t blocked_mask_now(void)
{
    uint32_t m = 0;
    if (scene1_intro_dialogue_busy() || scene1_intro_dialogue_active())
        m |= BLK_DIALOGUE;
    if (choice_box_active() || choice_box_anim() > 0)
        m |= BLK_CHOICE;
    if (g_equip_prompt > 0) m |= BLK_EQUIP;
    if (g_floor_intro > 0) m |= BLK_FLOOR_INTRO;
    if (g_news_ticker_timer != 0) m |= BLK_TICKER;
    if (g_scene1_ingame_paused_flag != 0 || sim_get_counter_998() != 0 ||
        g_scene_state == 9)
        m |= BLK_PAUSE;
    if (g_portal_prompt > 0) m |= BLK_PORTAL;
    if (g_floor_end_kind != 0 || g_floor_end_timer != 0) m |= BLK_FLOOR_END;
    if (g_fade_phase != 0 || g_fade_counter != 0 || !fade_in_settled())
        m |= BLK_FADE;
    if (g_scene_state != SCENE_STATE_INGAME || worker_load_busy() ||
        nowloading_is_active() || sim_stage_load_pending())
        m |= BLK_SCENE;
    if (g_dat_0438becc > 0) m |= BLK_SLOWMO;
    return m;
}

#if DB_AREA_ENABLED
/* ---------------- area target helpers (VITA_BENCH_HALL/SHOP) ---------------- */
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
static int area_customer_active_now(void)
{
    if (g_area_kind != DB_AREA_KIND_SHOP) return 0;
    return customer_service_active() || player_ctrl_cc08() == 4;
}
#else
static int area_customer_active_now(void) { return 0; }
#endif

static int area_player_valid_now(void)
{
    if (g_party.chr[0] < 0) return 0;
    return isfinite(g_party.pos[0][0]) && isfinite(g_party.pos[0][1]) &&
           isfinite(g_party.pos[0][2]);
}

static int area_scene_identity_ok_now(void)
{
    /* State 9 is the in-game pause menu (classified as blocked_pause by
     * blocked_mask_now); any other non-INGAME state is a wrong scene. */
    if (g_scene_state != SCENE_STATE_INGAME && g_scene_state != 9) return 0;
    if (g_area_scene_changed) return 0;
    if (g_area_kind == DB_AREA_KIND_HALL) {
        return g_scene1_combat_stage_id == 0 &&
               stage_gate_get_next() == 0 &&
               mapcol_maptype() >= 1 &&
               g_stage_b4dc == 4;
    }
    if (g_area_kind == DB_AREA_KIND_SHOP) {
        return g_house_loaded && !g_area_house_changed &&
               mapcol_maptype() == 0 &&
               g_stage_b4dc == 0;
    }
    return 0;
}

static int area_scene_settled_now(void)
{
    return area_scene_identity_ok_now() &&
           area_player_valid_now() &&
           !worker_load_busy() &&
           !nowloading_is_active() &&
           !sim_stage_load_pending() &&
           fade_in_settled() &&
           dungeon_bench_save_blocked();
}

static uint32_t area_blocked_mask_now(void)
{
    uint32_t m = blocked_mask_now();
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
    if (g_area_kind == DB_AREA_KIND_SHOP && !area_customer_active_now()) {
        if (player_ctrl_cc08() != 1 || player_ctrl_cc04() != 0)
            m |= BLK_MENU;
    }
#endif
    return m;
}

static void area_motion_reset_phase(db_area_motion_t *m)
{
    const float x = g_party.pos[0][0], z = g_party.pos[0][2];
    const float hx = g_party.pos_hist[0][0], hz = g_party.pos_hist[0][2];
    m->pos_ok = isfinite(x) && isfinite(z);
    m->hist_ok = isfinite(hx) && isfinite(hz);
    m->px = m->pos_ok ? x : 0.0f;
    m->pz = m->pos_ok ? z : 0.0f;
    m->hx = m->hist_ok ? hx : 0.0f;
    m->hz = m->hist_ok ? hz : 0.0f;
    m->have_prev = 1;
}

static void area_reset_motion(int cap)
{
    if (cap) {
        g_area_cap_moving_frames = 0;
        g_area_cap_path_length = 0.0;
        area_motion_reset_phase(&g_area_cap_motion);
    } else {
        g_area_moving_frames = 0;
        g_area_path_length = 0.0;
        area_motion_reset_phase(&g_area_win_motion);
    }
}

static void area_motion_sample(db_area_motion_t *m, int32_t *moving, double *path)
{
    const float x = g_party.pos[0][0], z = g_party.pos[0][2];
    const float hx = g_party.pos_hist[0][0], hz = g_party.pos_hist[0][2];
    const int xok = isfinite(x) && isfinite(z);
    const int hok = isfinite(hx) && isfinite(hz);
    double dxp = 0.0, dzp = 0.0, dxh = 0.0, dzh = 0.0;
    if (xok && m->pos_ok) { dxp = (double)x - (double)m->px; dzp = (double)z - (double)m->pz; }
    if (hok && m->hist_ok) { dxh = (double)hx - (double)m->hx; dzh = (double)hz - (double)m->hz; }
    const double dp = hypot(dxp, dzp);
    const double dh = hypot(dxh, dzh);
    const double d = (dp >= dh) ? dp : dh;
    if (d > 1e-3) {
        (*moving)++;
        if (isfinite(d)) *path += d;
    }
    if (xok) { m->px = x; m->pz = z; }
    if (hok) { m->hx = hx; m->hz = hz; }
    m->pos_ok = xok;
    m->hist_ok = hok;
}

static void area_sample_motion(void)
{
    if (g_area_kind == DB_AREA_KIND_NONE) return;
    if (g_state == DB_CAP_FREE)
        area_motion_sample(&g_area_cap_motion, &g_area_cap_moving_frames,
                           &g_area_cap_path_length);
    else
        area_motion_sample(&g_area_win_motion, &g_area_moving_frames,
                           &g_area_path_length);
}

static void area_capture_window_summary(void)
{
    g_area_win_snap.window_first = g_window_first;
    g_area_win_snap.window_last = g_window_last;
    g_area_win_snap.window_frames = g_window_frames;
    g_area_win_snap.actor_pass_frames = g_actor_pass_frames;
    g_area_win_snap.live_frames = g_live_frames;
    g_area_win_snap.blocked_frames = g_blocked_frames;
    g_area_win_snap.sim_ticks = g_window_sim_ticks;
    g_area_win_snap.live_sim_ticks = g_live_sim_ticks;
    g_area_win_snap.actor_pass_ticks = g_actor_pass_ticks;
    g_area_win_snap.zero_tick_frames = g_zero_tick_frames;
    g_area_win_snap.one_tick_frames = g_one_tick_frames;
    g_area_win_snap.double_tick_frames = g_double_tick_frames;
    g_area_win_snap.multi_tick_frames = g_multi_tick_frames;
    g_area_win_snap.max_ticks_per_frame = g_max_ticks_per_frame;
    g_area_win_snap.blocked_dialogue = g_blocked_dialogue;
    g_area_win_snap.blocked_choice = g_blocked_choice;
    g_area_win_snap.blocked_equip = g_blocked_equip;
    g_area_win_snap.blocked_floor_intro = g_blocked_floor_intro;
    g_area_win_snap.blocked_ticker = g_blocked_ticker;
    g_area_win_snap.blocked_pause = g_blocked_pause;
    g_area_win_snap.blocked_portal = g_blocked_portal;
    g_area_win_snap.blocked_floor_end = g_blocked_floor_end;
    g_area_win_snap.blocked_fade = g_blocked_fade;
    g_area_win_snap.blocked_scene = g_blocked_scene;
    g_area_win_snap.blocked_slowmo = g_blocked_slowmo;
    g_area_win_snap.blocked_menu = g_blocked_menu;
    g_area_win_snap.living_max = g_living_max;
    g_area_win_snap.living_min = g_living_min;
    g_area_win_snap.living_end = g_living_end;
    g_area_win_snap.enemies_gone = g_enemies_gone;
    g_area_win_snap.ai_changes = g_ai_changes;
    g_area_win_snap.ai_moved = g_ai_moved;
    g_area_win_snap.boss_present_frames = g_boss_present_frames;
    g_area_win_snap.boss_changes = g_boss_changes;
    g_area_win_snap.boss_seen = g_boss_seen;
    g_area_win_snap.party_hp_min = g_party_hp_min;
    g_area_win_snap_valid = 1;
}
#endif

/* ---------------- deterministic party placement ---------------- */
static int floor_cell_of(float x, float z)
{
    /* same mapping as map_collision.c mc_cell() */
    int cx = (int)((x - 20.0f) / -40.0f);
    int cz = (int)((z - 20.0f) / -40.0f);
    if (cx < 0) cx = 0;
    if (cx >= 14) cx = 14;
    if (cz < 0) cz = 0;
    if (cz >= 14) cz = 14;
    return cz * FLOOR_GRID_STRIDE + cx;
}

static int portal_near(float x, float z)
{
    for (int n = 0; n < DOBJ_COUNT; n++) {
        const dobj_t *o = &g_dobj[n];
        const int32_t kind = o->i[DOBJ_KIND];
        if (kind != 6 && kind != 8) continue;
        if (kind == 6 && o->i[DOBJ_STATE] != 1) continue;
        if (o->i[DOBJ_STATE] == 3) continue;
        float dx = x - o->f[DOBJ_POS + 0], dz = z - o->f[DOBJ_POS + 2];
        if (dx * dx + dz * dz < 2.5f * 2.5f) return 1;
    }
    return 0;
}

static int ground_at(float x, float probe_y, float z, float *out_h)
{
    mapcol_hit_t h;
    memset(&h, 0, sizeof h);
    if (mapcol_ground(x, probe_y, z, &h) != 1) return 0;
    *out_h = h.height;
    return 1;
}

/* Find the real floor under a point without assuming an actor's current Y is
 * the floor height.  Spawned enemies can legitimately start well above the
 * ground (enemy_place_boss spawns the crown slime / type 23 at y=15), while
 * mapcol_ground pads dungeon triangle AABBs in Y by -5/+10 and rejects a
 * probe whose y+1.5 is outside that padded box (roughly -6.5..+8.5 from the
 * surface).  Try the actor's own altitude first; if that finds no ground,
 * step the probe in bounded 12-unit increments above and below it (the
 * padded box is 15 units tall, so the steps overlap and cover the floor
 * range deterministically).  Actor state is never modified. */
static int ground_near_actor(float x, float actor_y, float z, float *out_h)
{
    if (ground_at(x, actor_y + 0.5f, z, out_h)) return 1;
    for (int step = 1; step <= 10; step++) {
        const float dy = (float)step * 12.0f;
        if (ground_at(x, actor_y + 0.5f - dy, z, out_h)) return 1;
        if (ground_at(x, actor_y + 0.5f + dy, z, out_h)) return 1;
    }
    return 0;
}

static int ray_clear(float x0, float y0, float z0, float x1, float z1, mapcol_hit_t *out)
{
    float frac = 0.0f;
    mapcol_hit_t h;
    memset(&h, 0, sizeof h);
    int r = mapcol_ray(x0, y0, z0, x1 - x0, 0.0f, z1 - z0, &frac, &h);
    if (out) *out = h;
    return (r == 0) || (frac >= 1.0f);
}

/* Try one living enemy actor: probe its real floor (never assuming its
 * current altitude is the floor), then try 16 bearings in fixed order at
 * distance 3.0 (followers 3.8 / 4.6 behind the leader) and accept the first
 * triangle whose three positions are in the enemy's room cell of the real
 * layout, whose mapcol_ground heights match the enemy's ground within 0.5,
 * and whose mapcol_ray from the enemy is clear.  Does not modify any actor
 * field; g_place records the attempt (success or the failure progress). */
static int try_place_beside_actor(int chosen, actor_t *a)
{
    memset(&g_place, 0, sizeof g_place);
    g_place.actor = chosen;
    g_place.type = act_geti(a, ACT_TYPE);
    const float ex = act_getf(a, ACT_POS + 0);
    const float ey = act_getf(a, ACT_POS + 4);
    const float ez = act_getf(a, ACT_POS + 8);
    g_place.ex = ex; g_place.ey = ey; g_place.ez = ez;

    /* enemy ground reference (real mapcol_ground, altitude-independent) */
    float base = 0.0f;
    if (!ground_near_actor(ex, ey, ez, &base)) return 0;
    int cell = floor_cell_of(ex, ez);
    floor_room_t *room = &g_floor_rooms[cell];
    if (room->type == -1) return 0;
    g_place.room_col = cell % FLOOR_GRID_STRIDE;
    g_place.room_row = cell / FLOOR_GRID_STRIDE;
    g_place.room_type = room->type;

    static const float k_2pi = 6.2831854820251465f;
    for (int k = 0; k < 16; k++) {
        g_place.tries = k + 1;
        float ang = (float)k * k_2pi / 16.0f;
        float sx = sinf(ang), sz = cosf(ang);
        float px = ex + sx * DUNGEON_BENCH_PLACE_DIST;
        float pz = ez + sz * DUNGEON_BENCH_PLACE_DIST;
        float f1x = ex + sx * (DUNGEON_BENCH_PLACE_DIST + 0.8f);
        float f1z = ez + sz * (DUNGEON_BENCH_PLACE_DIST + 0.8f);
        float f2x = ex + sx * (DUNGEON_BENCH_PLACE_DIST + 1.6f);
        float f2z = ez + sz * (DUNGEON_BENCH_PLACE_DIST + 1.6f);
        if (floor_cell_of(px, pz) != cell || floor_cell_of(f1x, f1z) != cell ||
            floor_cell_of(f2x, f2z) != cell)
            continue;
        if (portal_near(px, pz) || portal_near(f1x, f1z) || portal_near(f2x, f2z))
            continue;
        float h[3];
        g_place.ground_checks = 0;
        int gok = 1;
        const float xs[3] = { px, f1x, f2x }, zs[3] = { pz, f1z, f2z };
        for (int i = 0; i < 3; i++) {
            g_place.ground_checks++;
            if (!ground_at(xs[i], base + 0.5f, zs[i], &h[i]) ||
                fabsf(h[i] - base) > 0.5f) { gok = 0; break; }
        }
        if (!gok) continue;
        g_place.ray_checks = 0;
        int rok = 1;
        for (int i = 0; i < 3; i++) {
            g_place.ray_checks++;
            if (!ray_clear(ex, base + 0.3f, ez, xs[i], zs[i], NULL)) { rok = 0; break; }
        }
        if (!rok) continue;

        /* place leader and followers: position, zero velocity, real ground state */
        for (int i = 0; i < 3; i++) {
            g_party.pos[i][0] = xs[i];
            g_party.pos[i][1] = h[i];
            g_party.pos[i][2] = zs[i];
            g_party.vel[i][0] = 0.0f;
            g_party.vel[i][1] = 0.0f;
            g_party.vel[i][2] = 0.0f;
            g_party.ground_y[i] = h[i];
            g_party.ground_y2[i] = h[i];
            memset(&g_party.hit[i], 0, sizeof g_party.hit[i]);
            mapcol_ground(xs[i], h[i] + 0.5f, zs[i], &g_party.hit[i]);
        }
        g_party.pos_hist[0][0] = px;
        g_party.pos_hist[0][1] = h[0];
        g_party.pos_hist[0][2] = pz;
        g_place.ok = 1;
        g_place.dist = DUNGEON_BENCH_PLACE_DIST;
        g_place.px = px; g_place.pz = pz; g_place.gy = h[0];
        return 1;
    }
    return 0;
}

/* Choose the first living enemy actor in actor-table order whose floor,
 * room cell, ground checks and collision rays let the party be placed
 * beside it.  If the first candidate is unusable (e.g. in a room whose
 * collision cell has no ground, or all bearings are blocked), keep the
 * best failure progress and try the next living enemy so one bad spawn
 * cannot abort the whole target.  Never modifies actor fields. */
static void place_party_beside_enemy(void)
{
    db_place_t best;
    int have_best = 0;
    memset(&best, 0, sizeof best);
    memset(&g_place, 0, sizeof g_place);
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        if (act_geti(a, ACT_INUSE) != 1 || act_getf(a, ACT_HP) <= 0.0f) continue;
        const int32_t type = act_geti(a, ACT_TYPE);
        if (type < 0 || type >= ENEMY_COUNT) continue;
        if (try_place_beside_actor(i, a)) return;
        if (!have_best || g_place.tries > best.tries ||
            (g_place.tries == best.tries && best.room_type == 0 &&
             g_place.room_type != 0)) {
            best = g_place;
            have_best = 1;
        }
    }
    if (have_best) g_place = best;
}

#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
/* Boss placement (VITA_BENCH_BOSS only).  Unlike the older helper this does
 * not require a collision triangle directly beneath the boss: crown slimes
 * (type 23) and scripted bosses can hover above unwalkable geometry while
 * standing over the room floor elsewhere.  It first finds real ground within
 * the boss's own room cell (preferring the boss's exact column through the
 * existing ground_near_actor altitude search), then tries the same bearing
 * order as the regular helper at DUNGEON_BENCH_PLACE_DIST and, if needed, a
 * bounded range of further distances.  Every party position is still checked
 * with the real mapcol_ground / mapcol_ray and room-cell tests. */
static int boss_actor_alive(const actor_t *a, int idx)
{
    if (act_geti(a, ACT_INUSE) != 1 || act_getf(a, ACT_HP) <= 0.0f) return 0;
    const int32_t t = act_geti(a, ACT_TYPE);
    return t >= 0 && t < ENEMY_COUNT && actor_is_boss_at(idx, a);
}

static int boss_any_boss_alive(void)
{
    for (int i = 0; i < ACTOR_COUNT; i++)
        if (boss_actor_alive(&g_actor[i], i)) return 1;
    return 0;
}

static int boss_try_place_beside_actor(int chosen, actor_t *a)
{
    memset(&g_place, 0, sizeof g_place);
    g_place.actor = chosen;
    g_place.type = act_geti(a, ACT_TYPE);
    const float ex = act_getf(a, ACT_POS + 0);
    const float ey = act_getf(a, ACT_POS + 4);
    const float ez = act_getf(a, ACT_POS + 8);
    g_place.ex = ex; g_place.ey = ey; g_place.ez = ez;

    const int cell = floor_cell_of(ex, ez);
    const floor_room_t *room = &g_floor_rooms[cell];
    if (room->type == -1) return 0;
    g_place.room_col = cell % FLOOR_GRID_STRIDE;
    g_place.room_row = cell / FLOOR_GRID_STRIDE;
    g_place.room_type = room->type;

    /* Reference ground height: the actor's own column first, then a bounded
     * ring search inside the same room cell. */
    float base = 0.0f;
    int anchor_ok = ground_near_actor(ex, ey, ez, &base);
    if (!anchor_ok) {
        static const float k_2pi = 6.2831854820251465f;
        for (int r = 2; r <= 20 && !anchor_ok; r += 2) {
            for (int k = 0; k < 16; k++) {
                const float ang = (float)k * k_2pi / 16.0f;
                const float px = ex + sinf(ang) * (float)r;
                const float pz = ez + cosf(ang) * (float)r;
                if (floor_cell_of(px, pz) != cell) continue;
                g_place.ground_checks++;
                if (ground_near_actor(px, ey, pz, &base)) { anchor_ok = 1; break; }
            }
        }
        if (!anchor_ok) return 0;
    }

    static const float k_2pi = 6.2831854820251465f;
    for (int di = 0; di < 16; di++) {
        const float dist = DUNGEON_BENCH_PLACE_DIST + (float)di * 0.8f;
        for (int k = 0; k < 16; k++) {
            g_place.tries++;
            const float ang = (float)k * k_2pi / 16.0f;
            const float sx = sinf(ang), sz = cosf(ang);
            const float px = ex + sx * dist;
            const float pz = ez + sz * dist;
            const float f1x = ex + sx * (dist + 0.8f);
            const float f1z = ez + sz * (dist + 0.8f);
            const float f2x = ex + sx * (dist + 1.6f);
            const float f2z = ez + sz * (dist + 1.6f);
            if (floor_cell_of(px, pz) != cell || floor_cell_of(f1x, f1z) != cell ||
                floor_cell_of(f2x, f2z) != cell)
                continue;
            if (portal_near(px, pz) || portal_near(f1x, f1z) || portal_near(f2x, f2z))
                continue;
            float h[3];
            g_place.ground_checks = 0;
            int gok = 1;
            const float xs[3] = { px, f1x, f2x }, zs[3] = { pz, f1z, f2z };
            for (int i = 0; i < 3; i++) {
                g_place.ground_checks++;
                if (!ground_at(xs[i], base + 0.5f, zs[i], &h[i]) ||
                    fabsf(h[i] - base) > 0.5f) { gok = 0; break; }
            }
            if (!gok) continue;
            g_place.ray_checks = 0;
            int rok = 1;
            for (int i = 0; i < 3; i++) {
                g_place.ray_checks++;
                if (!ray_clear(ex, base + 0.3f, ez, xs[i], zs[i], NULL)) { rok = 0; break; }
            }
            if (!rok) continue;

            for (int i = 0; i < 3; i++) {
                g_party.pos[i][0] = xs[i];
                g_party.pos[i][1] = h[i];
                g_party.pos[i][2] = zs[i];
                g_party.vel[i][0] = 0.0f;
                g_party.vel[i][1] = 0.0f;
                g_party.vel[i][2] = 0.0f;
                g_party.ground_y[i] = h[i];
                g_party.ground_y2[i] = h[i];
                memset(&g_party.hit[i], 0, sizeof g_party.hit[i]);
                mapcol_ground(xs[i], h[i] + 0.5f, zs[i], &g_party.hit[i]);
            }
            g_party.pos_hist[0][0] = px;
            g_party.pos_hist[0][1] = h[0];
            g_party.pos_hist[0][2] = pz;
            g_place.ok = 1;
            g_place.dist = dist;
            g_place.px = px; g_place.pz = pz; g_place.gy = h[0];
            return 1;
        }
    }
    return 0;
}

static void boss_place_party_beside_enemy(void)
{
    db_place_t best;
    int have_best = 0;
    memset(&best, 0, sizeof best);
    memset(&g_place, 0, sizeof g_place);
    /* Pass 1: living boss actors first (any part of a multi-part boss). */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < ACTOR_COUNT; i++) {
            actor_t *a = &g_actor[i];
            if (act_geti(a, ACT_INUSE) != 1 || act_getf(a, ACT_HP) <= 0.0f) continue;
            const int32_t type = act_geti(a, ACT_TYPE);
            if (type < 0 || type >= ENEMY_COUNT) continue;
            const int is_b = actor_is_boss_at(i, a);
            if (pass == 0 ? !is_b : is_b) continue;
            if (boss_try_place_beside_actor(i, a)) return;
            if (!have_best || g_place.tries > best.tries ||
                (g_place.tries == best.tries && best.room_type == 0 &&
                 g_place.room_type != 0)) {
                best = g_place;
                have_best = 1;
            }
        }
    }
    if (have_best) g_place = best;
}

/* One DB_LOADING frame of boss placement.  Returns 1 when resolved (success
 * or bounded wait expired), 0 while still waiting/retrying. */
static int boss_place_step(void)
{
    const int boss_alive = boss_any_boss_alive();
    if (!boss_alive && g_place_wait_frames < DB_BOSS_SPAWN_WAIT_FRAMES) {
        g_place_wait_frames++;
        return 0;
    }
    g_place_attempts++;
    boss_place_party_beside_enemy();
    if (g_place.ok) return 1;
    if (g_place_wait_frames < DB_BOSS_PLACE_WAIT_FRAMES) {
        g_place_wait_frames++;
        return 0;
    }
    return 1;
}
#endif

static void emit_place(uint32_t frame)
{
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    char buf[640];
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_place\",\"schema\":\"dungeon_bench.v1\","
             "\"index\":%u,\"dungeon\":%d,\"floor\":%d,\"frame\":%u,\"ok\":%d,"
             "\"actor\":%d,\"actor_type\":%d,\"tries\":%d,\"dist\":%.2f,"
             "\"enemy_x\":%.2f,\"enemy_z\":%.2f,\"party_x\":%.2f,\"party_z\":%.2f,"
             "\"ground_y\":%.2f,\"ground_checks\":%d,\"ray_checks\":%d,"
             "\"room_col\":%d,\"room_row\":%d,\"room_type\":%d,"
             "\"place_attempts\":%u,\"place_wait_frames\":%u}",
             g_idx, t->dungeon, t->floor, frame, g_place.ok,
             g_place.actor, g_place.type, g_place.tries, (double)g_place.dist,
             (double)g_place.ex, (double)g_place.ez, (double)g_place.px, (double)g_place.pz,
             (double)g_place.gy, g_place.ground_checks, g_place.ray_checks,
             g_place.room_col, g_place.room_row, g_place.room_type,
             (unsigned)g_place_attempts, (unsigned)g_place_wait_frames);
#else
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_place\",\"schema\":\"dungeon_bench.v1\","
             "\"index\":%u,\"dungeon\":%d,\"floor\":%d,\"frame\":%u,\"ok\":%d,"
             "\"actor\":%d,\"actor_type\":%d,\"tries\":%d,\"dist\":%.2f,"
             "\"enemy_x\":%.2f,\"enemy_z\":%.2f,\"party_x\":%.2f,\"party_z\":%.2f,"
             "\"ground_y\":%.2f,\"ground_checks\":%d,\"ray_checks\":%d,"
             "\"room_col\":%d,\"room_row\":%d,\"room_type\":%d}",
             g_idx, t->dungeon, t->floor, frame, g_place.ok,
             g_place.actor, g_place.type, g_place.tries, (double)g_place.dist,
             (double)g_place.ex, (double)g_place.ez, (double)g_place.px, (double)g_place.pz,
             (double)g_place.gy, g_place.ground_checks, g_place.ray_checks,
             g_place.room_col, g_place.room_row, g_place.room_type);
#endif
    db_log(buf);
}

/* Sample one frame; updates per-window counters.  Returns live actor count. */
static void sample_frame(int window)
{
    int32_t living = 0, bosses = 0;
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        int32_t inuse = act_geti(a, ACT_INUSE);
        int32_t type = act_geti(a, ACT_TYPE);
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
        (void)type;
#elif defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
        (void)type;
#endif
        float hp = act_getf(a, ACT_HP);
        int alive = (inuse == 1 && hp > 0.0f);
        if (!alive) {
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
            g_boss_extra_role[i] = 0;
#endif
            if (window) {
                if (g_window_snap[i].valid && !g_gone_recorded[i]) {
                    g_gone_recorded[i] = 1;
                    g_enemies_gone++;
                }
                g_window_snap[i].valid = 0;
            }
            g_snap[i].valid = 0;
            continue;
        }
        db_actor_snap_t cur;
        snapshot_actor(&cur, a);
        living++;
        if (cur.boss) bosses++;
        if (window) {
            if (g_window_snap[i].valid && snap_changed(&g_window_snap[i], &cur)) {
                g_ai_changes++;
                if (cur.boss) g_boss_changes++;
                if (fabsf(g_window_snap[i].px - cur.px) > 0.0001f ||
                    fabsf(g_window_snap[i].pz - cur.pz) > 0.0001f)
                    g_ai_moved++;
            }
            g_window_snap[i] = cur;
        }
        g_snap[i] = cur;
    }
    if (!window) return;
#if DB_AREA_ENABLED
    if (g_area_kind != DB_AREA_KIND_NONE) area_sample_motion();
#endif
    if (living > g_living_max) g_living_max = living;
    if (living < g_living_min) g_living_min = living;
    g_living_end = living;
    if (bosses > 0) {
        g_boss_present_frames++;
        g_boss_seen = 1;
    }
    float hp = PW(0x56db0bcu).f;
    if (hp < g_party_hp_min) g_party_hp_min = hp;
    (void)g_windows_living_start;
}

static void reset_window(void)
{
    g_living_max = 0;
    g_living_min = 0x7fffffff;
    g_living_end = 0;
    g_ai_changes = g_ai_moved = 0;
    g_boss_present_frames = g_boss_changes = 0;
    g_party_hp_min = PW(0x56db0bcu).f;
    g_boss_seen = 0;
    g_enemies_gone = 0;
    g_actor_pass_frames = g_live_frames = g_blocked_frames = 0;
    g_window_sim_ticks = g_live_sim_ticks = 0;
    g_zero_tick_frames = g_one_tick_frames = g_double_tick_frames = 0;
    g_multi_tick_frames = g_max_ticks_per_frame = g_actor_pass_ticks = 0;
    g_prev_sim_frame = g_sim_frame_count;
    g_blocked_dialogue = g_blocked_choice = g_blocked_equip = g_blocked_floor_intro = 0;
    g_blocked_ticker = g_blocked_pause = g_blocked_portal = g_blocked_floor_end = 0;
    g_blocked_fade = g_blocked_scene = g_blocked_slowmo = 0;
#if DB_AREA_ENABLED
    g_blocked_menu = 0;
    if (g_area_kind != DB_AREA_KIND_NONE)
        area_reset_motion(g_state == DB_CAP_GUARD);
#endif
    g_stopped = 0;
    g_stop_reason = "";
    g_windows_living_start = 0;
    memset(g_gone_recorded, 0, sizeof g_gone_recorded);
    g_base_totals = g_totals;
    memset(g_window_snap, 0, sizeof g_window_snap);
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        if (act_geti(a, ACT_INUSE) == 1 && act_getf(a, ACT_HP) > 0.0f) {
            snapshot_actor(&g_window_snap[i], a);
            g_windows_living_start++;
        }
    }
    /* Fix the RNG for this measured / capacity window.  The seed is
     * applied now (frame boundary) and re-applied at the next simulation-tick
     * boundary via dungeon_bench_tick_boundary(), so the first tick of the
     * window always starts from the target's fixed (dungeon, floor) seed. */
    if (g_active && g_idx < (uint32_t)g_target_count) {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        g_layout_seed = dungeon_bench_layout_seed_for(t->dungeon, t->floor);
        rng_seed(g_layout_seed);
        g_window_seed_pending = 1;
    } else {
        g_window_seed_pending = 0;
    }
}

/* Mirror of the parser's independent proof rule; keep exactly in sync. */
static void build_reason(const dungeon_bench_target_t *t, int32_t actual_stage,
                         int32_t actual_dungeon, int32_t actual_floor, int32_t map_type,
                         int32_t atk, int32_t batk, int32_t con, int32_t bcon,
                         int32_t living_max, int32_t living_min, int32_t ai_changes,
                         int32_t boss_present, int32_t boss_changes,
                         char *reason, size_t cap, int *proven_out)
{
    reason[0] = '\0';
#define RR(tag) do { if (reason[0]) strncat(reason, ",", cap - strlen(reason) - 1); \
        strncat(reason, tag, cap - strlen(reason) - 1); } while (0)
#if DB_AREA_ENABLED
    if (g_area_kind != DB_AREA_KIND_NONE) {
        const int have = g_area_win_snap_valid;
        const uint32_t wf = have ? g_area_win_snap.window_frames : g_window_frames;
        const int32_t bf = have ? g_area_win_snap.blocked_frames : g_blocked_frames;
        const uint32_t seen = g_area_blocked_seen_mask |
            ((wf == 0) ? g_area_settle_blocked_mask : 0u);
        if (!dungeon_bench_save_blocked()) RR("saves_not_blocked");
        if (g_area_wrong_scene) RR("wrong_scene");
        if (wf < DUNGEON_BENCH_WINDOW_FRAMES) {
            if (wf == 0) RR("never_live");
            else RR("window_incomplete");
        }
        if ((have ? g_area_win_snap.blocked_dialogue : g_blocked_dialogue) > 0 || (seen & BLK_DIALOGUE))
            RR("blocked_dialogue");
        if ((have ? g_area_win_snap.blocked_choice : g_blocked_choice) > 0 || (seen & BLK_CHOICE))
            RR("blocked_choice");
        if ((have ? g_area_win_snap.blocked_equip : g_blocked_equip) > 0 || (seen & BLK_EQUIP))
            RR("blocked_equip");
        if ((have ? g_area_win_snap.blocked_floor_intro : g_blocked_floor_intro) > 0 || (seen & BLK_FLOOR_INTRO))
            RR("blocked_floor_intro");
        if ((have ? g_area_win_snap.blocked_ticker : g_blocked_ticker) > 0 || (seen & BLK_TICKER))
            RR("blocked_ticker");
        if ((have ? g_area_win_snap.blocked_pause : g_blocked_pause) > 0 || (seen & BLK_PAUSE))
            RR("blocked_pause");
        if ((have ? g_area_win_snap.blocked_portal : g_blocked_portal) > 0 || (seen & BLK_PORTAL))
            RR("blocked_portal");
        if ((have ? g_area_win_snap.blocked_floor_end : g_blocked_floor_end) > 0 || (seen & BLK_FLOOR_END))
            RR("blocked_floor_end");
        if ((have ? g_area_win_snap.blocked_fade : g_blocked_fade) > 0 || (seen & BLK_FADE))
            RR("blocked_fade");
        if ((have ? g_area_win_snap.blocked_scene : g_blocked_scene) > 0 || (seen & BLK_SCENE))
            RR("blocked_scene");
        if ((have ? g_area_win_snap.blocked_slowmo : g_blocked_slowmo) > 0 || (seen & BLK_SLOWMO))
            RR("blocked_slowmo");
        if ((have ? g_area_win_snap.blocked_menu : g_blocked_menu) > 0 || (seen & BLK_MENU))
            RR("blocked_menu");
        if (bf > 0 && !seen && !reason[0]) RR("blocked_frames");
        if (g_area_moving_frames < 300 || !(g_area_path_length > 1.0))
            RR("player_not_moving");
        if (g_area_cap_moving_frames < 200 || !(g_area_cap_path_length > 1.0))
            RR("cap_player_not_moving");
        if (g_area_customer_frames > 0) RR("customer_active");
#if DB_CAPACITY_ENABLED
        if (!g_area_vsync_restored || g_cap_vsync_off) RR("vsync_not_restored");
#endif
        if (g_area_cap_stop_reason[0] && !strstr(reason, g_area_cap_stop_reason))
            RR(g_area_cap_stop_reason);
        if (g_stopped && g_stop_reason[0] && !strstr(reason, g_stop_reason))
            RR(g_stop_reason);
        *proven_out = reason[0] == '\0';
        return;
    }
#endif
    int live_min = DUNGEON_BENCH_WINDOW_FRAMES;
    if (!g_load_ok) RR("load_not_finished");
    if (g_load_ok && !g_place.ok) RR("placement_failed");
    if (g_load_ok && g_place.ok && g_window_frames == 0) RR("never_live");
    if (actual_stage != (int32_t)g_load_expected_stage || actual_dungeon != t->dungeon || actual_floor != t->floor)
        RR("wrong_floor");
    if (map_type < 1) RR("not_dungeon_map");
    if (living_max < 1 || living_min < 1) RR("no_living_enemies");
    if (ai_changes <= 0) RR("no_ai_state_change");
    if (atk <= 0 && con <= 0) RR("no_enemy_attack");
    if (t->boss) {
        if (boss_present <= 0) RR("boss_not_present");
        if (boss_changes <= 0) RR("boss_ai_not_running");
        if (batk <= 0 && bcon <= 0) RR("no_boss_attack");
    }
    if (g_blocked_dialogue > 0) RR("blocked_dialogue");
    if (g_blocked_choice > 0) RR("blocked_choice");
    if (g_blocked_equip > 0) RR("blocked_equip");
    if (g_blocked_floor_intro > 0) RR("blocked_floor_intro");
    if (g_blocked_ticker > 0) RR("blocked_ticker");
    if (g_blocked_pause > 0) RR("blocked_pause");
    if (g_blocked_portal > 0) RR("blocked_portal");
    if (g_blocked_floor_end > 0) RR("blocked_floor_end");
    if (g_blocked_fade > 0) RR("blocked_fade");
    if (g_blocked_scene > 0) RR("blocked_scene");
    if (g_blocked_slowmo > 0) RR("blocked_slowmo");
    if (g_window_frames > 0 &&
        (g_blocked_frames > 0 || g_live_sim_ticks < (uint32_t)live_min))
        RR("too_few_live");
    if (g_stopped && g_stop_reason[0]) RR(g_stop_reason);
    *proven_out = reason[0] == '\0';
#undef RR
}

static void emit_summary(uint32_t frame)
{
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    int32_t d_atk = g_totals.enemy_attack_records - g_base_totals.enemy_attack_records;
    int32_t b_atk = g_totals.boss_attack_records - g_base_totals.boss_attack_records;
    int32_t d_con = g_totals.enemy_contacts - g_base_totals.enemy_contacts;
    int32_t b_con = g_totals.boss_contacts - g_base_totals.boss_contacts;
    int32_t d_dmg = g_totals.enemy_damage_events - g_base_totals.enemy_damage_events;
    int32_t d_dmgt = g_totals.enemy_damage_total - g_base_totals.enemy_damage_total;
    int32_t p_hit = g_totals.party_hits_on_enemy - g_base_totals.party_hits_on_enemy;
    int32_t keep = g_totals.keepalive_events - g_base_totals.keepalive_events;
    int32_t saveb = g_totals.save_block_attempts;

    int actual_stage = g_stage_b4dc;
    int actual_dungeon = g_scene1_combat_stage_id;
    int actual_floor = stage_gate_get_next();
    int map_type = mapcol_maptype();
    int living_min = (g_living_min == 0x7fffffff) ? 0 : g_living_min;

    /* A window containing any blocked frame cannot claim live simulation
     * work, regardless of how many sim ticks occurred on its other frames.
     * Keep this identical to the host parser's independent raw.bin rule. */
    g_live_sim_ticks = (g_blocked_frames == 0) ? g_window_sim_ticks : 0;
    uint32_t s_window_first = g_window_first, s_window_last = g_window_last;
    uint32_t s_window_frames = g_window_frames;
    int32_t s_actor_pass_frames = g_actor_pass_frames;
    int32_t s_live_frames = g_live_frames, s_blocked_frames = g_blocked_frames;
    uint32_t s_sim_ticks = g_window_sim_ticks, s_live_sim_ticks = g_live_sim_ticks;
    int32_t s_actor_pass_ticks = g_actor_pass_ticks;
    int32_t s_zero_tick_frames = g_zero_tick_frames, s_one_tick_frames = g_one_tick_frames;
    int32_t s_double_tick_frames = g_double_tick_frames, s_multi_tick_frames = g_multi_tick_frames;
    int32_t s_max_ticks_per_frame = g_max_ticks_per_frame;
    int32_t s_blocked_dialogue = g_blocked_dialogue, s_blocked_choice = g_blocked_choice;
    int32_t s_blocked_equip = g_blocked_equip, s_blocked_floor_intro = g_blocked_floor_intro;
    int32_t s_blocked_ticker = g_blocked_ticker, s_blocked_pause = g_blocked_pause;
    int32_t s_blocked_portal = g_blocked_portal, s_blocked_floor_end = g_blocked_floor_end;
    int32_t s_blocked_fade = g_blocked_fade, s_blocked_scene = g_blocked_scene;
    int32_t s_blocked_slowmo = g_blocked_slowmo;
    int32_t s_living_max = g_living_max, s_living_end = g_living_end;
    int32_t s_enemies_gone = g_enemies_gone;
    int32_t s_ai_changes = g_ai_changes, s_ai_moved = g_ai_moved;
    int32_t s_boss_present_frames = g_boss_present_frames;
    int32_t s_boss_changes = g_boss_changes, s_boss_seen = g_boss_seen;
    float s_party_hp_min = g_party_hp_min;
#if DB_AREA_ENABLED
    if (g_area_kind != DB_AREA_KIND_NONE) {
        if (!g_area_win_snap_valid) area_capture_window_summary();
        s_window_first = g_area_win_snap.window_first;
        s_window_last = g_area_win_snap.window_last;
        s_window_frames = g_area_win_snap.window_frames;
        s_actor_pass_frames = g_area_win_snap.actor_pass_frames;
        s_live_frames = g_area_win_snap.live_frames;
        s_blocked_frames = g_area_win_snap.blocked_frames;
        s_sim_ticks = g_area_win_snap.sim_ticks;
        s_live_sim_ticks = g_area_win_snap.live_sim_ticks;
        s_actor_pass_ticks = g_area_win_snap.actor_pass_ticks;
        s_zero_tick_frames = g_area_win_snap.zero_tick_frames;
        s_one_tick_frames = g_area_win_snap.one_tick_frames;
        s_double_tick_frames = g_area_win_snap.double_tick_frames;
        s_multi_tick_frames = g_area_win_snap.multi_tick_frames;
        s_max_ticks_per_frame = g_area_win_snap.max_ticks_per_frame;
        s_blocked_dialogue = g_area_win_snap.blocked_dialogue;
        s_blocked_choice = g_area_win_snap.blocked_choice;
        s_blocked_equip = g_area_win_snap.blocked_equip;
        s_blocked_floor_intro = g_area_win_snap.blocked_floor_intro;
        s_blocked_ticker = g_area_win_snap.blocked_ticker;
        s_blocked_pause = g_area_win_snap.blocked_pause;
        s_blocked_portal = g_area_win_snap.blocked_portal;
        s_blocked_floor_end = g_area_win_snap.blocked_floor_end;
        s_blocked_fade = g_area_win_snap.blocked_fade;
        s_blocked_scene = g_area_win_snap.blocked_scene;
        s_blocked_slowmo = g_area_win_snap.blocked_slowmo;
        s_living_max = g_area_win_snap.living_max;
        living_min = (g_area_win_snap.living_min == 0x7fffffff) ? 0 : g_area_win_snap.living_min;
        s_living_end = g_area_win_snap.living_end;
        s_enemies_gone = g_area_win_snap.enemies_gone;
        s_ai_changes = g_area_win_snap.ai_changes;
        s_ai_moved = g_area_win_snap.ai_moved;
        s_boss_present_frames = g_area_win_snap.boss_present_frames;
        s_boss_changes = g_area_win_snap.boss_changes;
        s_boss_seen = g_area_win_snap.boss_seen;
        s_party_hp_min = g_area_win_snap.party_hp_min;
        s_live_sim_ticks = (s_blocked_frames == 0) ? s_sim_ticks : 0;
    }
#endif
    char reason[512];
    int proven = 0;
    build_reason(t, actual_stage, actual_dungeon, actual_floor, map_type,
                 d_atk, b_atk, d_con, b_con, g_living_max, living_min,
                 g_ai_changes, g_boss_present_frames, g_boss_changes,
                 reason, sizeof reason, &proven);

    char buf[2400];
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_target\",\"schema\":\"dungeon_bench.v1\","
             "\"frame\":%u,\"index\":%u,\"count\":%d,\"dungeon\":%d,\"floor\":%d,\"boss_expected\":%d,"
             "\"stage_expected\":%u,\"stage_actual\":%d,\"dungeon_actual\":%d,\"floor_actual\":%d,"
             "\"map_type\":%d,\"loaded\":%d,\"load_frames\":%u,\"load_seen\":%d,"
             "\"window_first\":%u,\"window_last\":%u,\"window_frames\":%u,"
             "\"actor_pass_frames\":%d,\"live_frames\":%d,\"blocked_frames\":%d,"
             "\"sim_ticks\":%u,\"live_sim_ticks\":%u,\"actor_pass_ticks\":%d,"
             "\"zero_tick_frames\":%d,\"one_tick_frames\":%d,\"double_tick_frames\":%d,"
             "\"multi_tick_frames\":%d,\"max_ticks_per_frame\":%d,"
             "\"blocked_dialogue\":%d,\"blocked_choice\":%d,\"blocked_equip\":%d,"
             "\"blocked_floor_intro\":%d,\"blocked_ticker\":%d,\"blocked_pause\":%d,"
             "\"blocked_portal\":%d,\"blocked_floor_end\":%d,\"blocked_fade\":%d,"
             "\"blocked_scene\":%d,\"blocked_slowmo\":%d,"
             "\"place_ok\":%d,\"place_actor\":%d,\"place_actor_type\":%d,\"place_tries\":%d,"
             "\"place_dist\":%.2f,\"place_ground_y\":%.2f,"
             "\"living_max\":%d,\"living_min\":%d,\"living_end\":%d,\"enemies_gone\":%d,"
             "\"ai_state_changes\":%d,\"ai_moved_frames\":%d,"
             "\"boss_present_frames\":%d,\"boss_ai_changes\":%d,\"boss_seen\":%d,"
             "\"enemy_attack_records\":%d,\"boss_attack_records\":%d,"
             "\"enemy_contacts\":%d,\"boss_contacts\":%d,"
             "\"enemy_damage_events\":%d,\"enemy_damage_total\":%d,"
             "\"party_hits_on_enemy\":%d,\"party_hp_min\":%.2f,\"keepalive_events\":%d,"
             "\"save_block_attempts\":%d,\"stopped\":%d,\"stop_reason\":\"%s\","
             "\"event_stage\":%d,\"event_tick\":%d,"
             "\"proven\":%d,\"reason\":\"%s\"}",
             frame, g_idx, g_target_count, t->dungeon, t->floor, t->boss,
             g_load_expected_stage, actual_stage, actual_dungeon, actual_floor,
             map_type, g_load_ok ? 1 : 0,
             g_load_frame > g_request_frame ? (g_load_frame - g_request_frame) :
             (g_load_ok ? 0u : (frame >= g_request_frame ? frame - g_request_frame : 0u)),
             g_load_seen,
             s_window_first, s_window_last, s_window_frames,
             s_actor_pass_frames, s_live_frames, s_blocked_frames,
             s_sim_ticks, s_live_sim_ticks, s_actor_pass_ticks,
             s_zero_tick_frames, s_one_tick_frames, s_double_tick_frames,
             s_multi_tick_frames, s_max_ticks_per_frame,
             s_blocked_dialogue, s_blocked_choice, s_blocked_equip, s_blocked_floor_intro,
             s_blocked_ticker, s_blocked_pause, s_blocked_portal, s_blocked_floor_end,
             s_blocked_fade, s_blocked_scene, s_blocked_slowmo,
             g_place.ok, g_place.actor, g_place.type, g_place.tries,
             (double)g_place.dist, (double)g_place.gy,
             s_living_max, living_min, s_living_end, s_enemies_gone,
             s_ai_changes, s_ai_moved,
             s_boss_present_frames, s_boss_changes, s_boss_seen,
             d_atk, b_atk, d_con, b_con, d_dmg, d_dmgt, p_hit,
             (double)s_party_hp_min, keep, saveb, g_stopped ? 1 : 0,
             g_stopped ? g_stop_reason : "",
             g_event_stage, g_event_tick, proven, reason);
#if DB_AREA_ENABLED
    if (g_area_kind != DB_AREA_KIND_NONE) {
        size_t len = strlen(buf);
        if (len > 0 && buf[len - 1] == '}') buf[--len] = '\0';
        int vsync_ok = 1;
#if DB_CAPACITY_ENABLED
        vsync_ok = (g_area_vsync_restored && !g_cap_vsync_off) ? 1 : 0;
#endif
        snprintf(buf + len, sizeof buf - len,
                 ",\"area\":\"%s\",\"moving_frames\":%d,\"path_length\":%.4f,"
                 "\"cap_moving_frames\":%d,\"cap_path_length\":%.4f,"
                 "\"customer_frames\":%d,\"vsync_restored\":%d}",
                 g_area_kind == DB_AREA_KIND_HALL ? "hall" : "shop",
                 (int)g_area_moving_frames, g_area_path_length,
                 (int)g_area_cap_moving_frames, g_area_cap_path_length,
                 (int)g_area_customer_frames, vsync_ok);
        g_area_result_written = 1;
    }
#endif
    db_log(buf);
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    {
        /* Additive non-timed per-target summary of the frame pipeline
         * counters since the previous target (max_outstanding is the delta
         * of the monotonic running peak). */
        frame_pipeline_stats cur;
        frame_pipeline_get_stats(&cur);
        char fp_buf[768];
        if (frame_pipeline_format_stats_event(fp_buf, sizeof fp_buf,
                frame, g_idx, g_target_count, t->dungeon, t->floor,
                &cur, g_fp_stats_have_prev ? &g_fp_stats_prev : NULL)) {
            db_log(fp_buf);
            g_fp_stats_prev = cur;
            g_fp_stats_have_prev = 1;
        }
    }
#endif
    if (g_emitted_count <= g_idx) g_emitted_count = g_idx + 1;
}

#if DB_CAPACITY_ENABLED
/* Emit one capacity event per target.  When the measured window never
 * started (failed/unproven/stopped target or abort during the 30 guard
 * frames) every free-window counter is zero; free_first/free_last are 0.
 * A partial measured window after an abort reports its real partial frames,
 * counters and reason with measured=0 so the parser reports NOT_MEASURED. */
static void emit_capacity(uint32_t frame, int measured, const char *reason)
{
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    const int have_meas = g_cap_frames > 0;
    int32_t d_atk = 0, b_atk = 0, d_con = 0, b_con = 0;
    int32_t d_dmg = 0, d_dmgt = 0, p_hit = 0, keep = 0;
    int32_t living_max = 0, living_min = 0, living_end = 0, enemies_gone = 0;
    int32_t ai_changes = 0, ai_moved = 0, boss_pf = 0, boss_ch = 0, boss_seen = 0;
    int32_t apt = 0, apf = 0, lf = 0, bf = 0;
    int32_t b_dialogue = 0, b_choice = 0, b_equip = 0, b_floor_intro = 0;
    int32_t b_ticker = 0, b_pause = 0, b_portal = 0, b_floor_end = 0;
    int32_t b_fade = 0, b_scene = 0, b_slowmo = 0;
    uint32_t sim_ticks = 0, live_sim_ticks = 0;
    int32_t zero = 0, one = 0, dbl = 0, multi = 0, max_t = 0;
    double hp_min = 0.0;
    if (have_meas) {
        d_atk = g_totals.enemy_attack_records - g_base_totals.enemy_attack_records;
        b_atk = g_totals.boss_attack_records - g_base_totals.boss_attack_records;
        d_con = g_totals.enemy_contacts - g_base_totals.enemy_contacts;
        b_con = g_totals.boss_contacts - g_base_totals.boss_contacts;
        d_dmg = g_totals.enemy_damage_events - g_base_totals.enemy_damage_events;
        d_dmgt = g_totals.enemy_damage_total - g_base_totals.enemy_damage_total;
        p_hit = g_totals.party_hits_on_enemy - g_base_totals.party_hits_on_enemy;
        keep = g_totals.keepalive_events - g_base_totals.keepalive_events;
        living_max = g_living_max;
        living_min = (g_living_min == 0x7fffffff) ? 0 : g_living_min;
        living_end = g_living_end;
        enemies_gone = g_enemies_gone;
        ai_changes = g_ai_changes;
        ai_moved = g_ai_moved;
        boss_pf = g_boss_present_frames;
        boss_ch = g_boss_changes;
        boss_seen = g_boss_seen;
        apt = g_actor_pass_ticks;
        apf = g_actor_pass_frames;
        lf = g_live_frames;
        bf = g_blocked_frames;
        b_dialogue = g_blocked_dialogue;
        b_choice = g_blocked_choice;
        b_equip = g_blocked_equip;
        b_floor_intro = g_blocked_floor_intro;
        b_ticker = g_blocked_ticker;
        b_pause = g_blocked_pause;
        b_portal = g_blocked_portal;
        b_floor_end = g_blocked_floor_end;
        b_fade = g_blocked_fade;
        b_scene = g_blocked_scene;
        b_slowmo = g_blocked_slowmo;
        sim_ticks = g_window_sim_ticks;
        live_sim_ticks = (g_blocked_frames == 0) ? g_window_sim_ticks : 0;
        zero = g_zero_tick_frames;
        one = g_one_tick_frames;
        dbl = g_double_tick_frames;
        multi = g_multi_tick_frames;
        max_t = g_max_ticks_per_frame;
        hp_min = (double)g_party_hp_min;
    }
    char buf[2400];
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_capacity\",\"schema\":\"dungeon_bench.v1\","
             "\"frame\":%u,\"index\":%u,\"count\":%d,\"dungeon\":%d,\"floor\":%d,"
             "\"window_last\":%u,\"measured\":%d,\"reason\":\"%s\","
             "\"guard_first\":%u,\"guard_frames\":%u,"
             "\"free_first\":%u,\"free_last\":%u,\"free_frames\":%u,"
             "\"sim_ticks\":%u,\"live_sim_ticks\":%u,\"actor_pass_ticks\":%d,"
             "\"actor_pass_frames\":%d,\"live_frames\":%d,\"blocked_frames\":%d,"
             "\"zero_tick_frames\":%d,\"one_tick_frames\":%d,\"double_tick_frames\":%d,"
             "\"multi_tick_frames\":%d,\"max_ticks_per_frame\":%d,"
             "\"blocked_dialogue\":%d,\"blocked_choice\":%d,\"blocked_equip\":%d,"
             "\"blocked_floor_intro\":%d,\"blocked_ticker\":%d,\"blocked_pause\":%d,"
             "\"blocked_portal\":%d,\"blocked_floor_end\":%d,\"blocked_fade\":%d,"
             "\"blocked_scene\":%d,\"blocked_slowmo\":%d,"
             "\"living_max\":%d,\"living_min\":%d,\"living_end\":%d,\"enemies_gone\":%d,"
             "\"ai_state_changes\":%d,\"ai_moved_frames\":%d,"
             "\"boss_present_frames\":%d,\"boss_ai_changes\":%d,\"boss_seen\":%d,"
             "\"enemy_attack_records\":%d,\"boss_attack_records\":%d,"
             "\"enemy_contacts\":%d,\"boss_contacts\":%d,"
             "\"enemy_damage_events\":%d,\"enemy_damage_total\":%d,"
             "\"party_hits_on_enemy\":%d,\"party_hp_min\":%.2f,\"keepalive_events\":%d}",
             frame, g_idx, g_target_count, t->dungeon, t->floor,
             g_cap_window_last, measured ? 1 : 0, reason ? reason : "",
             g_cap_guard_first, g_cap_guard_seen,
             g_cap_first, g_cap_last, g_cap_frames,
             sim_ticks, live_sim_ticks, apt, apf, lf, bf,
             zero, one, dbl, multi, max_t,
             b_dialogue, b_choice, b_equip, b_floor_intro, b_ticker, b_pause,
             b_portal, b_floor_end, b_fade, b_scene, b_slowmo,
             living_max, living_min, living_end, enemies_gone,
             ai_changes, ai_moved, boss_pf, boss_ch, boss_seen,
             d_atk, b_atk, d_con, b_con, d_dmg, d_dmgt, p_hit, hp_min, keep);
    db_log(buf);
}

static void capacity_emit_skipped(uint32_t frame)
{
    capacity_restore_vsync();
    g_cap_window_last = g_window_last;
    g_cap_guard_first = 0;
    g_cap_guard_seen = 0;
    g_cap_first = 0;
    g_cap_last = 0;
    g_cap_frames = 0;
    emit_capacity(frame, 0, "not_reached");
}

static void capacity_begin_window(void)
{
    capacity_set_vsync(1);
    g_cap_window_last = g_window_last;
    g_cap_guard_first = g_window_last + 1u;
    g_cap_guard_seen = 0;
    g_cap_first = 0;
    g_cap_last = 0;
    g_cap_frames = 0;
    g_state = DB_CAP_GUARD;
}

static const char *capacity_mask_tag(uint32_t m)
{
    if (m & BLK_DIALOGUE) return "blocked_dialogue";
    if (m & BLK_CHOICE) return "blocked_choice";
    if (m & BLK_EQUIP) return "blocked_equip";
    if (m & BLK_FLOOR_INTRO) return "blocked_floor_intro";
    if (m & BLK_TICKER) return "blocked_ticker";
    if (m & BLK_PAUSE) return "blocked_pause";
    if (m & BLK_PORTAL) return "blocked_portal";
    if (m & BLK_FLOOR_END) return "blocked_floor_end";
    if (m & BLK_FADE) return "blocked_fade";
    if (m & BLK_SCENE) return "blocked_scene";
    if (m & BLK_SLOWMO) return "blocked_slowmo";
#if DB_AREA_ENABLED
    if (m & BLK_MENU) return "blocked_menu";
#endif
    return "blocked";
}

static int capacity_living_now(void)
{
    int n = 0;
    for (int i = 0; i < ACTOR_COUNT; i++) {
        actor_t *a = &g_actor[i];
        if (act_geti(a, ACT_INUSE) == 1 && act_getf(a, ACT_HP) > 0.0f) n++;
    }
    return n;
}
#endif

static void reset_target_summary_zero(uint32_t frame, int loaded)
{
    g_window_first = g_window_last = frame;
    g_window_frames = 0;
    g_living_max = g_living_min = g_living_end = 0;
    g_ai_changes = g_ai_moved = 0;
    g_boss_present_frames = g_boss_changes = g_boss_seen = 0;
    g_enemies_gone = 0;
    g_actor_pass_frames = g_live_frames = g_blocked_frames = 0;
    g_window_sim_ticks = g_live_sim_ticks = 0;
    g_zero_tick_frames = g_one_tick_frames = g_double_tick_frames = 0;
    g_multi_tick_frames = g_max_ticks_per_frame = g_actor_pass_ticks = 0;
    g_prev_sim_frame = g_sim_frame_count;
    g_blocked_dialogue = g_blocked_choice = g_blocked_equip = g_blocked_floor_intro = 0;
    g_blocked_ticker = g_blocked_pause = g_blocked_portal = g_blocked_floor_end = 0;
    g_blocked_fade = g_blocked_scene = g_blocked_slowmo = 0;
#if DB_AREA_ENABLED
    g_blocked_menu = 0;
#endif
    g_party_hp_min = PW(0x56db0bcu).f;
    g_base_totals = g_totals;
    g_stopped = 0;
    g_stop_reason = "";
    if (!loaded) g_load_ok = 0;
}

static void advance_after_target(uint32_t frame)
{
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    db_special_mode_restore();
#endif
    g_idx++;
    if (g_idx >= (uint32_t)g_target_count) {
        /* targets_emitted is count when all emitted */
        g_state = DB_DONE;
        char b[512];
        snprintf(b, sizeof b,
                 "{\"event\":\"dungeon_bench_done\",\"schema\":\"dungeon_bench.v1\","
                 "\"frame\":%u,\"targets\":%d,\"targets_emitted\":%u,\"last_frame\":%u,"
                 "\"aborted\":%d,\"stopped\":0,\"stop_reason\":\"\","
                 "\"window_frames\":%u,\"settle_frames\":%u,\"load_allowance_frames\":%u,"
                 "\"live_wait_frames\":%u,\"min_live_frames\":%u,"
                 "\"save_block_attempts\":%d,\"keepalive_events\":%d}",
                 frame, g_target_count, g_emitted_count, frame, g_aborted,
                 DUNGEON_BENCH_WINDOW_FRAMES, DUNGEON_BENCH_SETTLE_FRAMES,
                 DUNGEON_BENCH_LOAD_ALLOWANCE_FRAMES, DUNGEON_BENCH_LIVE_WAIT_FRAMES,
                 DUNGEON_BENCH_WINDOW_FRAMES,
                 g_totals.save_block_attempts, g_totals.keepalive_events);
        db_log(b);
        /* Published only after the terminal done event was durably logged and
         * all measured windows (including the final capacity window) ended. */
        (void)db_signal_publish(&g_signal,
                                DUNGEON_BENCH_SIGNAL_TMP_PATH,
                                DUNGEON_BENCH_SIGNAL_DONE_PATH,
                                frame, g_target_count, (int)g_emitted_count,
                                g_aborted, 0);
    } else {
        g_state = DB_REQUEST;
    }
}

static void emit_done_stopped(uint32_t frame)
{
    char b[512];
    snprintf(b, sizeof b,
             "{\"event\":\"dungeon_bench_done\",\"schema\":\"dungeon_bench.v1\","
             "\"frame\":%u,\"targets\":%d,\"targets_emitted\":%u,\"last_frame\":%u,"
             "\"aborted\":%d,\"stopped\":1,\"stop_reason\":\"%s\","
             "\"window_frames\":%u,\"settle_frames\":%u,\"load_allowance_frames\":%u,"
             "\"live_wait_frames\":%u,\"min_live_frames\":%u,"
             "\"save_block_attempts\":%d,\"keepalive_events\":%d}",
             frame, g_target_count, g_emitted_count, frame, g_aborted,
             g_halt_reason ? g_halt_reason : "",
             DUNGEON_BENCH_WINDOW_FRAMES, DUNGEON_BENCH_SETTLE_FRAMES,
             DUNGEON_BENCH_LOAD_ALLOWANCE_FRAMES, DUNGEON_BENCH_LIVE_WAIT_FRAMES,
             DUNGEON_BENCH_WINDOW_FRAMES,
             g_totals.save_block_attempts, g_totals.keepalive_events);
    db_log(b);
    (void)db_signal_publish(&g_signal,
                            DUNGEON_BENCH_SIGNAL_TMP_PATH,
                            DUNGEON_BENCH_SIGNAL_DONE_PATH,
                            frame, g_target_count, (int)g_emitted_count,
                            g_aborted, 1);
}

static void stop_cleanly(uint32_t frame, const char *why)
{
    g_stopped = 1;
    g_stop_reason = why;
    g_halted = 1;
    g_halt_reason = why;
#if DB_CAPACITY_ENABLED
    capacity_restore_vsync();
#endif
    if (g_state == DB_WINDOW)
        emit_layout_event("window_end", frame);
    emit_summary(frame);
#if DB_CAPACITY_ENABLED
    capacity_emit_skipped(frame);
#endif
    g_emitted_count = g_idx + 1;
    g_idx = g_emitted_count;
    g_state = DB_DONE;
    emit_done_stopped(frame);
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    db_special_mode_restore();
#endif
}

static void request_target(uint32_t frame)
{
    const dungeon_bench_target_t *t = &g_targets[g_idx];
    int group = floor_layout_boss_group(t->dungeon, t->floor);
    int stage = stage_index_for_id(group);
    g_load_expected_stage = (uint32_t)stage;
    g_load_seen = 0;
    g_load_ok = 0;
    g_load_frame = 0;
    g_request_frame = frame;
    memset(&g_place, 0, sizeof g_place);
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    g_place_wait_frames = 0;
    g_place_attempts = 0;
    memset(g_boss_extra_role, 0, sizeof g_boss_extra_role);
#endif
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
    db_special_mode_apply(t);
#endif
    prepare_work_record();

    g_scene1_combat_stage_id = t->dungeon;
    int accepted = 0;
    if (!worker_load_busy() && !sim_stage_load_pending()) {
        sim_stage_load_request(stage, 0, 0, t->floor);
        accepted = sim_stage_load_pending();
    }
    if (accepted) {
        g_state = DB_LOADING;
        g_load_started_frame = frame;
    }
}

#if DB_AREA_ENABLED
static void area_emit_scene_init(uint32_t frame)
{
    const dungeon_bench_target_t *t = &g_targets[0];
    char buf[640];
    snprintf(buf, sizeof buf,
             "{\"event\":\"dungeon_bench_scene_init\",\"schema\":\"dungeon_bench.v1\","
             "\"frame\":%u,\"scene_kind\":\"%s\",\"scene\":%d,\"map_type\":%d,"
             "\"stage\":%d,\"dungeon\":%d,\"floor\":%d,"
             "\"window_frames\":%u,\"capacity_guard_frames\":%u,"
             "\"capacity_window_frames\":%u,\"save_writes_blocked\":1,"
             "\"in_memory_only\":1,\"live_required\":1}",
             frame, g_area_kind == DB_AREA_KIND_HALL ? "hall" : "shop",
             (int)g_scene_state, (int)mapcol_maptype(), (int)g_stage_b4dc,
             t->dungeon, t->floor, DUNGEON_BENCH_WINDOW_FRAMES,
             DUNGEON_BENCH_CAP_GUARD_FRAMES, DUNGEON_BENCH_CAP_WINDOW_FRAMES);
    db_log(buf);
}

static void area_begin_target(uint32_t frame)
{
    const dungeon_bench_target_t *t = &g_targets[0];
    g_started = 1;
    g_area_started = 1;
    g_area_scene_init_logged = 1;
    g_area_scene_loaded_seen = 0;
    g_load_expected_stage = (g_area_kind == DB_AREA_KIND_HALL) ? 4u : 0u;
    g_load_seen = 1;
    g_load_ok = 1;
    g_load_frame = 0;
    g_request_frame = frame;
    g_load_started_frame = frame;
    memset(&g_place, 0, sizeof g_place);
    reset_target_summary_zero(frame, 1);
    g_area_moving_frames = 0;
    g_area_path_length = 0.0;
    g_area_cap_moving_frames = 0;
    g_area_cap_path_length = 0.0;
    g_area_customer_frames = area_customer_active_now() ? 1 : 0;
    g_area_cap_stop_reason = "";
    g_area_wrong_scene = 0;
    g_area_scene_changed = 0;
    g_area_house_changed = 0;
    g_area_blocked_seen_mask = 0;
    g_area_settle_blocked_mask = 0;
    g_blocked_menu = 0;
    g_area_result_written = 0;
    area_walk_reset();
    memset(&g_area_win_motion, 0, sizeof g_area_win_motion);
    memset(&g_area_cap_motion, 0, sizeof g_area_cap_motion);
    area_motion_reset_phase(&g_area_win_motion);
    area_motion_reset_phase(&g_area_cap_motion);
    memset(&g_area_win_snap, 0, sizeof g_area_win_snap);
    g_area_win_snap_valid = 0;
    /* Seed exactly like the existing hooks: fixed (dungeon, floor) seed, and
     * reset_window() later arms the same seed at the window/tick boundary. */
    g_layout_seed = dungeon_bench_layout_seed_for(t->dungeon, t->floor);
    rng_seed(g_layout_seed);
    g_window_seed_pending = 0;
    g_settle_left = DUNGEON_BENCH_SETTLE_FRAMES;
    g_live_wait = 0;
    area_emit_scene_init(frame);
    g_state = DB_SETTLE;
}

static void area_finish_after_capacity(uint32_t frame, int measured, const char *why)
{
#if DB_CAPACITY_ENABLED
    capacity_restore_vsync();
#endif
    if (why && why[0]) {
        g_area_cap_stop_reason = why;
        if (strcmp(why, "wrong_scene") == 0) g_area_wrong_scene = 1;
    } else {
        g_area_cap_stop_reason = "";
    }
#if DB_CAPACITY_ENABLED
    emit_capacity(frame, measured, why ? why : "");
#endif
    emit_summary(frame);
    advance_after_target(frame);
}
#endif

#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
static int dungeon_tour_target_loaded(void)
{
    if (!g_active || g_target_count <= 0) return 0;
    const int idx = dungeon_tour_index(&g_dungeon_tour);
    if (idx < 0 || idx >= g_target_count) return 0;
    const dungeon_bench_target_t *t = &g_targets[idx];
    return g_scene_state == SCENE_STATE_INGAME &&
           g_scene1_combat_stage_id == t->dungeon &&
           stage_gate_get_next() == t->floor &&
           g_stage_b4dc == (int32_t)g_load_expected_stage &&
           mapcol_maptype() >= 1 &&
           !worker_load_busy() &&
           !nowloading_is_active() &&
           !sim_stage_load_pending() &&
           fade_in_settled() &&
           g_floor_intro == 0;
}

static int dungeon_tour_player_can_move(void)
{
    if (!dungeon_tour_target_loaded()) return 0;
    if (scene1_intro_dialogue_busy()) return 0;
    if (g_ctrl_lock != -1) return 0;
    return blocked_mask_now() == 0;
}

static int dungeon_tour_left_floor(void)
{
    if (!g_active || g_target_count <= 0) return 0;
    const int idx = dungeon_tour_index(&g_dungeon_tour);
    if (idx < 0 || idx >= g_target_count) return 0;
    const dungeon_bench_target_t *t = &g_targets[idx];
    if (g_scene_state == 9 && g_pause_action == 0) return 0;
    if (g_scene_state == 9 && g_pause_action != 0) return 1;
    if (g_floor_end_kind != 0 || g_floor_end_timer != 0) return 1;
    if (g_scene_state != SCENE_STATE_INGAME) return 1;
    if (g_scene1_combat_stage_id != t->dungeon) return 1;
    if (stage_gate_get_next() != t->floor) return 1;
    if (g_stage_b4dc != (int32_t)g_load_expected_stage) return 1;
    if (mapcol_maptype() < 1) return 1;
    if (worker_load_busy() || nowloading_is_active() || sim_stage_load_pending())
        return 1;
    return 0;
}

static void dungeon_tour_try_load(unsigned frame)
{
    if (!g_dungeon_tour_load_pending) return;
    if (g_scene_state != SCENE_STATE_INGAME) return;
    if (worker_load_busy() || sim_stage_load_pending()) return;
    const int idx = dungeon_tour_index(&g_dungeon_tour);
    if (idx < 0 || idx >= g_target_count) {
        g_dungeon_tour_load_pending = 0;
        return;
    }
    g_idx = (uint32_t)idx;
    /* The benchmark entry state normally comes from the guild departure:
     * regular floor mode (-1/-1), no first-visit floor intro, no story
     * dialogue or equip prompt blocking the 30 seconds. */
    stage_post_load_set_mode_b4d0(-1);
    g_dat_0438b4d4 = -1;
    stage_post_load_set_dat_0438b4c4(0);
    g_equip_prompt = 0;
    if (choice_box_active() || choice_box_anim() > 0) choice_box_reset();
    scene1_intro_dialogue_reset();
    g_dungeon_tour_placed = 0;
    g_load_seen = 0;
    request_target(frame);
    if (sim_stage_load_pending()) g_dungeon_tour_load_pending = 0;
}

void dungeon_bench_dungeon_tour_frame(unsigned frame)
{
    if (!g_active || g_target_count <= 0) return;
    uint32_t flags = 0;
    const int st = dungeon_tour_state(&g_dungeon_tour);
    if (st == DUNGEON_TOUR_WAIT_START) {
        if (g_scene_state == SCENE_STATE_INGAME &&
            !worker_load_busy() && !nowloading_is_active() &&
            !sim_stage_load_pending() && fade_in_settled())
            flags |= DUNGEON_TOUR_FRAME_CAN_START;
    } else if (st == DUNGEON_TOUR_LOADING) {
        dungeon_tour_try_load(frame);
        if (dungeon_tour_target_loaded()) {
            if (!g_dungeon_tour_placed) {
                place_party_beside_enemy();
                g_dungeon_tour_placed = 1;
            }
            if (dungeon_tour_player_can_move())
                flags |= DUNGEON_TOUR_FRAME_LOAD_READY;
        }
    } else if (st == DUNGEON_TOUR_LIVE) {
        if (g_scene_state == 9 && g_pause_action == 0)
            flags |= DUNGEON_TOUR_FRAME_PAUSED;
        else if (dungeon_tour_left_floor())
            flags |= DUNGEON_TOUR_FRAME_LEFT_FLOOR;
    }
    const int action = dungeon_tour_frame(&g_dungeon_tour, g_sim_frame_count, flags);
    if (action == DUNGEON_TOUR_ACTION_LOAD) {
        g_dungeon_tour_load_pending = 1;
        g_dungeon_tour_placed = 0;
        dungeon_tour_try_load(frame);
    }
}

int dungeon_bench_tour_overlay_text(char *buf, int cap)
{
    if (!g_active || !buf || cap <= 0) return 0;
    if (dungeon_tour_state(&g_dungeon_tour) != DUNGEON_TOUR_LIVE) return 0;
    return dungeon_tour_overlay_text(&g_dungeon_tour, buf, (size_t)cap);
}

int dungeon_bench_tour_quiet(void)
{
    return g_active && dungeon_tour_is_live(&g_dungeon_tour);
}
#endif

void dungeon_bench_frame(unsigned frame)
{
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    if (g_active) return;
#endif
    if (!g_active) return;
    g_frame_actor_pass = g_actor_pass_calls > 0;
    g_actor_pass_calls = 0;
    if (!g_init_logged) {
        g_init_logged = 1;
        emit_init(frame);
    }
    g_prev_frame = frame;
#if DB_AREA_ENABLED
    if (g_area_kind != DB_AREA_KIND_NONE && g_area_started && g_state != DB_DONE) {
        if (area_customer_active_now()) g_area_customer_frames++;
        if (!area_scene_identity_ok_now() || !area_player_valid_now())
            g_area_wrong_scene = 1;
    }
#endif

    switch (g_state) {
    case DB_IDLE: {
#if DB_AREA_ENABLED
        if (g_area_kind != DB_AREA_KIND_NONE) {
            int ready = area_scene_settled_now();
            int wrong = 0;
            if (!ready) {
                int seen = (g_area_kind == DB_AREA_KIND_HALL) ?
                           g_area_scene_loaded_seen : g_house_loaded;
                if (seen && g_scene_state == SCENE_STATE_INGAME &&
                    area_player_valid_now() && !worker_load_busy() &&
                    !nowloading_is_active() && !sim_stage_load_pending() &&
                    fade_in_settled() && dungeon_bench_save_blocked()) {
                    ready = 1;
                    wrong = 1;
                }
            }
            if (ready && g_frame_actor_pass && area_blocked_mask_now() == 0) {
                area_begin_target(frame);
                if (wrong) g_area_wrong_scene = 1;
            }
            break;
        }
#endif
        int hall_ok = g_scene_state == SCENE_STATE_INGAME &&
                      mapcol_maptype() >= 1 &&
                      g_scene1_combat_stage_id == 0 &&
                      stage_gate_get_next() == 0 &&
                      !worker_load_busy() &&
                      !nowloading_is_active() &&
                      fade_in_settled() &&
                      g_floor_intro == 0 &&
                      !sim_stage_load_pending();
        if (hall_ok && g_input_state[0].buttons == 0) {
            if (++g_quiet_frames >= DUNGEON_BENCH_QUIET_FRAMES) g_state = DB_REQUEST;
        } else {
            g_quiet_frames = 0;
        }
        break;
    }
    case DB_REQUEST:
        g_started = 1;
        request_target(frame);
        break;
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
    case DB_LOADING: {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        int complete = g_load_seen &&
                       g_scene1_combat_stage_id == t->dungeon &&
                       stage_gate_get_next() == t->floor &&
                       mapcol_maptype() >= 1 &&
                       !worker_load_busy() &&
                       !nowloading_is_active() &&
                       fade_in_settled() &&
                       !sim_stage_load_pending();
        if (complete && (g_floor_intro == 0 || frame - g_load_started_frame <= DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES)) {
            g_load_ok = 1;
            if (!t->boss) {
                /* Non-boss targets keep the original single-shot placement. */
                place_party_beside_enemy();
                emit_place(frame);
                if (!g_place.ok) {
                    reset_target_summary_zero(frame, 1);
                    emit_summary(frame);
#if DB_CAPACITY_ENABLED
                    capacity_emit_skipped(frame);
#endif
                    advance_after_target(frame);
                    break;
                }
                g_settle_left = DUNGEON_BENCH_SETTLE_FRAMES;
                g_live_wait = 0;
                g_state = DB_SETTLE;
                break;
            }
            /* Boss floors: wait for a scripted/late boss actor, retry the
             * placement on real ground for a bounded number of frames. */
            if (!boss_place_step()) break;
            emit_place(frame);
            if (!g_place.ok) {
                reset_target_summary_zero(frame, 1);
                emit_summary(frame);
#if DB_CAPACITY_ENABLED
                capacity_emit_skipped(frame);
#endif
                advance_after_target(frame);
                break;
            }
            g_settle_left = DUNGEON_BENCH_SETTLE_FRAMES;
            g_live_wait = 0;
            g_state = DB_SETTLE;
        } else if (frame - g_load_started_frame > DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES) {
            g_load_ok = 0;
            reset_target_summary_zero(frame, 0);
            emit_summary(frame);
#if DB_CAPACITY_ENABLED
            capacity_emit_skipped(frame);
#endif
            advance_after_target(frame);
        }
        break;
    }
#else
    case DB_LOADING: {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        int complete = g_load_seen &&
                       g_scene1_combat_stage_id == t->dungeon &&
                       stage_gate_get_next() == t->floor &&
                       mapcol_maptype() >= 1 &&
                       !worker_load_busy() &&
                       !nowloading_is_active() &&
                       fade_in_settled() &&
                       !sim_stage_load_pending();
        if (complete && (g_floor_intro == 0 || frame - g_load_started_frame <= DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES)) {
            g_load_ok = 1;
            /* place the party once, after load and before the settle time */
            place_party_beside_enemy();
            emit_place(frame);
            if (!g_place.ok) {
                reset_target_summary_zero(frame, 1);
                emit_summary(frame);
#if DB_CAPACITY_ENABLED
                capacity_emit_skipped(frame);
#endif
                advance_after_target(frame);
                break;
            }
            g_settle_left = DUNGEON_BENCH_SETTLE_FRAMES;
            g_live_wait = 0;
            g_state = DB_SETTLE;
        } else if (frame - g_load_started_frame > DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES) {
            g_load_ok = 0;
            reset_target_summary_zero(frame, 0);
            emit_summary(frame);
#if DB_CAPACITY_ENABLED
            capacity_emit_skipped(frame);
#endif
            advance_after_target(frame);
        }
        break;
    }
#endif
    case DB_SETTLE: {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        int ok;
        uint32_t mask;
#if DB_AREA_ENABLED
        if (g_area_kind != DB_AREA_KIND_NONE) {
            if (!area_scene_identity_ok_now() || !area_player_valid_now()) {
                g_area_wrong_scene = 1;
                stop_cleanly(frame, "wrong_scene");
                break;
            }
            ok = area_scene_settled_now();
            mask = area_blocked_mask_now();
            g_area_settle_blocked_mask |= mask;
        } else
#endif
        {
            ok = g_scene1_combat_stage_id == t->dungeon &&
                 stage_gate_get_next() == t->floor &&
                 mapcol_maptype() >= 1 &&
                 !worker_load_busy() && !nowloading_is_active() &&
                 fade_in_settled() && g_floor_intro == 0;
            mask = blocked_mask_now();
        }
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
        if (ok && db_is_special_target(t) && !db_special_camera_normal(t))
            ok = 0;
#endif
        int live_now = g_frame_actor_pass && mask == 0;
        if (ok && live_now) {
            g_live_wait = 0;
            if (g_settle_left > 0) g_settle_left--;
            if (g_settle_left == 0) {
                reset_window();
                g_window_first = frame + 1;
                g_window_last = frame + 1;
                g_window_frames = 0;
                emit_layout_event("window_start", frame);
                g_state = DB_WINDOW;
            }
        } else {
            if (++g_live_wait > DUNGEON_BENCH_LIVE_WAIT_FRAMES) {
                reset_target_summary_zero(frame, 1);
                emit_summary(frame);
#if DB_CAPACITY_ENABLED
                capacity_emit_skipped(frame);
#endif
                advance_after_target(frame);
            }
        }
        break;
    }
    case DB_WINDOW: {
        if (frame < g_window_first) break;
        g_window_last = frame;
        g_window_frames++;
        sample_frame(1);
#if DB_AREA_ENABLED
        uint32_t mask = area_blocked_mask_now();
        if (g_area_kind != DB_AREA_KIND_NONE) g_area_blocked_seen_mask |= mask;
#else
        uint32_t mask = blocked_mask_now();
#endif
        {
            uint32_t fticks = g_sim_frame_count - g_prev_sim_frame;
            g_prev_sim_frame = g_sim_frame_count;
            g_window_sim_ticks += fticks;
            if (!mask) g_live_sim_ticks += fticks;
            if (fticks == 0) g_zero_tick_frames++;
            else if (fticks == 1) g_one_tick_frames++;
            else {
                g_multi_tick_frames++;
                if (fticks == 2) g_double_tick_frames++;
            }
            if ((int32_t)fticks > g_max_ticks_per_frame)
                g_max_ticks_per_frame = (int32_t)fticks;
        }
        if (g_frame_actor_pass) g_actor_pass_frames++;
        if (mask) {
            g_blocked_frames++;
            if (mask & BLK_DIALOGUE) g_blocked_dialogue++;
            if (mask & BLK_CHOICE) g_blocked_choice++;
            if (mask & BLK_EQUIP) g_blocked_equip++;
            if (mask & BLK_FLOOR_INTRO) g_blocked_floor_intro++;
            if (mask & BLK_TICKER) g_blocked_ticker++;
            if (mask & BLK_PAUSE) g_blocked_pause++;
            if (mask & BLK_PORTAL) g_blocked_portal++;
            if (mask & BLK_FLOOR_END) g_blocked_floor_end++;
            if (mask & BLK_FADE) g_blocked_fade++;
            if (mask & BLK_SCENE) g_blocked_scene++;
            if (mask & BLK_SLOWMO) g_blocked_slowmo++;
#if DB_AREA_ENABLED
            if (mask & BLK_MENU) g_blocked_menu++;
#endif
        }
        if (g_frame_actor_pass && mask == 0) g_live_frames++;

        const dungeon_bench_target_t *t = &g_targets[g_idx];
        const char *why = NULL;
#if DB_AREA_ENABLED
        if (g_area_kind != DB_AREA_KIND_NONE) {
            if (!area_scene_identity_ok_now() || !area_player_valid_now()) {
                why = "wrong_scene";
                g_area_wrong_scene = 1;
            }
        } else
#endif
        {
        /* every way HP can reach zero / the run can leave the dungeon / a
         * boss or all enemies can stop */
        float hp = PW(0x56db0bcu).f;
#if defined(VITA_BENCH_BOSS) && VITA_BENCH_BOSS
        int boss_hp_zero = 0, boss_alive_now = 0;
        for (int i = 0; i < ACTOR_COUNT; i++) {
            actor_t *a = &g_actor[i];
            if (!actor_is_boss_at(i, a)) continue;
            int inuse = act_geti(a, ACT_INUSE);
            if (inuse == 1 && act_getf(a, ACT_HP) > 0.0f) boss_alive_now++;
            if (inuse != 0 && act_getf(a, ACT_HP) <= 0.0f) boss_hp_zero = 1;
        }
        int all_gone = (g_living_end == 0 && g_windows_living_start > 0);
        int boss_gone = t->boss && g_boss_seen && boss_alive_now == 0 && boss_hp_zero == 0;
        int boss_defeated_now = t->boss && boss_alive_now == 0 &&
                                (boss_hp_zero || g_boss_seen);
        if (hp <= 0.0f) why = "hp_zero";
        else if (g_floor_end_kind != 0 || g_floor_end_timer != 0) why = "floor_ended";
        else if (g_portal_prompt > 0) why = "floor_ended";
        else if (g_stage_b4dc != (int32_t)g_load_expected_stage ||
                 g_scene1_combat_stage_id != t->dungeon ||
                 stage_gate_get_next() != t->floor ||
                 g_scene_state != SCENE_STATE_INGAME ||
                 worker_load_busy() || nowloading_is_active() ||
                 sim_stage_load_pending())
            why = "left_dungeon";
        else if (boss_defeated_now || (t->boss && !boss_alive_now && boss_gone && boss_hp_zero))
            why = "boss_defeated";
        else if (all_gone) why = "enemies_depleted";
#else
        int boss_hp_zero = 0, boss_alive_now = 0;
        for (int i = 0; i < ACTOR_COUNT; i++) {
            actor_t *a = &g_actor[i];
            int32_t type = act_geti(a, ACT_TYPE);
            if (!is_boss_type(type)) continue;
            int inuse = act_geti(a, ACT_INUSE);
            if (inuse == 1 && act_getf(a, ACT_HP) > 0.0f) boss_alive_now++;
            if (inuse != 0 && act_getf(a, ACT_HP) <= 0.0f) boss_hp_zero = 1;
        }
        int all_gone = (g_living_end == 0 && g_windows_living_start > 0);
        int boss_gone = t->boss && g_boss_seen && boss_alive_now == 0 && boss_hp_zero == 0;
        if (hp <= 0.0f) why = "hp_zero";
        else if (g_floor_end_kind != 0 || g_floor_end_timer != 0) why = "floor_ended";
        else if (g_portal_prompt > 0) why = "floor_ended";
        else if (g_stage_b4dc != (int32_t)g_load_expected_stage ||
                 g_scene1_combat_stage_id != t->dungeon ||
                 stage_gate_get_next() != t->floor ||
                 g_scene_state != SCENE_STATE_INGAME ||
                 worker_load_busy() || nowloading_is_active() ||
                 sim_stage_load_pending())
            why = "left_dungeon";
        else if (t->boss && (boss_hp_zero || boss_gone)) why = "boss_defeated";
        else if (all_gone) why = "enemies_depleted";
#endif
        }
#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
        if (!why && db_is_special_target(t) && !db_special_camera_normal(t))
            why = "camera_scene";
#endif
        if (why) {
            stop_cleanly(frame, why);
            break;
        }
        if (g_window_frames >= DUNGEON_BENCH_WINDOW_FRAMES) {
            emit_layout_event("window_end", frame);
#if DB_AREA_ENABLED
            if (g_area_kind != DB_AREA_KIND_NONE) {
                area_capture_window_summary();
                capacity_begin_window();
            } else
#endif
            {
            emit_summary(frame);
#if DB_CAPACITY_ENABLED
            capacity_begin_window();
#else
            advance_after_target(frame);
#endif
            }
        }
        break;
    }
#if DB_CAPACITY_ENABLED
    case DB_CAP_GUARD: {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        g_cap_guard_seen++;
        const char *why = NULL;
#if DB_AREA_ENABLED
        uint32_t mask = area_blocked_mask_now();
        if (g_area_kind != DB_AREA_KIND_NONE) g_area_blocked_seen_mask |= mask;
#else
        uint32_t mask = blocked_mask_now();
#endif
#if DB_AREA_ENABLED
        if (g_area_kind != DB_AREA_KIND_NONE) {
            if (!area_scene_identity_ok_now() || !area_player_valid_now())
                why = "wrong_scene";
            else if (mask != 0)
                why = capacity_mask_tag(mask);
        } else
#endif
        {
            if (PW(0x56db0bcu).f <= 0.0f) why = "hp_zero";
            else if (g_floor_end_kind != 0 || g_floor_end_timer != 0 || g_portal_prompt > 0)
                why = "floor_ended";
            else if (g_scene1_combat_stage_id != t->dungeon ||
                     stage_gate_get_next() != t->floor ||
                     g_stage_b4dc != (int32_t)g_load_expected_stage ||
                     mapcol_maptype() < 1 ||
                     g_scene_state != SCENE_STATE_INGAME ||
                     worker_load_busy() || nowloading_is_active() ||
                     sim_stage_load_pending())
                why = "left_dungeon";
            else if (capacity_living_now() < 1) why = "enemies_depleted";
            else if (mask != 0) why = capacity_mask_tag(mask);
        }
        if (why) {
#if DB_AREA_ENABLED
            if (g_area_kind != DB_AREA_KIND_NONE) {
                area_finish_after_capacity(frame, 0, why);
                break;
            }
#endif
            capacity_restore_vsync();
            emit_capacity(frame, 0, why);
            advance_after_target(frame);
            break;
        }
        if (g_cap_guard_seen >= DUNGEON_BENCH_CAP_GUARD_FRAMES) {
            reset_window();
            g_cap_first = frame + 1;
            g_cap_last = frame + 1;
            g_cap_frames = 0;
            emit_layout_event("capacity_start", frame);
            g_state = DB_CAP_FREE;
        }
        break;
    }
    case DB_CAP_FREE: {
        const dungeon_bench_target_t *t = &g_targets[g_idx];
        if (frame < g_cap_first) break;
        g_cap_last = frame;
        g_cap_frames++;
        sample_frame(1);
#if DB_AREA_ENABLED
        uint32_t mask = area_blocked_mask_now();
        if (g_area_kind != DB_AREA_KIND_NONE) g_area_blocked_seen_mask |= mask;
#else
        uint32_t mask = blocked_mask_now();
#endif
        {
            uint32_t fticks = g_sim_frame_count - g_prev_sim_frame;
            g_prev_sim_frame = g_sim_frame_count;
            g_window_sim_ticks += fticks;
            if (!mask) g_live_sim_ticks += fticks;
            if (fticks == 0) g_zero_tick_frames++;
            else if (fticks == 1) g_one_tick_frames++;
            else {
                g_multi_tick_frames++;
                if (fticks == 2) g_double_tick_frames++;
            }
            if ((int32_t)fticks > g_max_ticks_per_frame)
                g_max_ticks_per_frame = (int32_t)fticks;
        }
        if (g_frame_actor_pass) g_actor_pass_frames++;
        if (mask) {
            g_blocked_frames++;
            if (mask & BLK_DIALOGUE) g_blocked_dialogue++;
            if (mask & BLK_CHOICE) g_blocked_choice++;
            if (mask & BLK_EQUIP) g_blocked_equip++;
            if (mask & BLK_FLOOR_INTRO) g_blocked_floor_intro++;
            if (mask & BLK_TICKER) g_blocked_ticker++;
            if (mask & BLK_PAUSE) g_blocked_pause++;
            if (mask & BLK_PORTAL) g_blocked_portal++;
            if (mask & BLK_FLOOR_END) g_blocked_floor_end++;
            if (mask & BLK_FADE) g_blocked_fade++;
            if (mask & BLK_SCENE) g_blocked_scene++;
            if (mask & BLK_SLOWMO) g_blocked_slowmo++;
#if DB_AREA_ENABLED
            if (mask & BLK_MENU) g_blocked_menu++;
#endif
        }
        if (g_frame_actor_pass && mask == 0) g_live_frames++;
        const char *why = NULL;
#if DB_AREA_ENABLED
        if (g_area_kind != DB_AREA_KIND_NONE) {
            if (!area_scene_identity_ok_now() || !area_player_valid_now())
                why = "wrong_scene";
            else if (mask != 0)
                why = capacity_mask_tag(mask);
        } else
#endif
        {
            if (PW(0x56db0bcu).f <= 0.0f) why = "hp_zero";
            else if (g_floor_end_kind != 0 || g_floor_end_timer != 0 || g_portal_prompt > 0)
                why = "floor_ended";
            else if (g_scene1_combat_stage_id != t->dungeon ||
                     stage_gate_get_next() != t->floor ||
                     g_stage_b4dc != (int32_t)g_load_expected_stage ||
                     mapcol_maptype() < 1 ||
                     g_scene_state != SCENE_STATE_INGAME ||
                     worker_load_busy() || nowloading_is_active() ||
                     sim_stage_load_pending())
                why = "left_dungeon";
            else if (g_living_end < 1) why = "enemies_depleted";
            else if (mask != 0) why = capacity_mask_tag(mask);
        }
        if (!why && g_cap_frames >= DUNGEON_BENCH_CAP_WINDOW_FRAMES) {
#if DB_AREA_ENABLED
            if (g_area_kind == DB_AREA_KIND_NONE) {
#endif
            int lmin = (g_living_min == 0x7fffffff) ? 0 : g_living_min;
            if (g_living_max < 1 || lmin < 1) why = "no_living_enemies";
            else if (g_ai_changes <= 0) why = "no_ai_state_change";
#if DB_AREA_ENABLED
            }
#endif
        }
        if (why) {
            if (g_cap_frames > 0) emit_layout_event("capacity_end", frame);
#if DB_AREA_ENABLED
            if (g_area_kind != DB_AREA_KIND_NONE) {
                area_finish_after_capacity(frame, 0, why);
                break;
            }
#endif
            capacity_restore_vsync();
            emit_capacity(frame, 0, why);
            advance_after_target(frame);
            break;
        }
        if (g_cap_frames >= DUNGEON_BENCH_CAP_WINDOW_FRAMES) {
            emit_layout_event("capacity_end", frame);
#if DB_AREA_ENABLED
            if (g_area_kind != DB_AREA_KIND_NONE) {
                area_finish_after_capacity(frame, 1, "");
                break;
            }
#endif
            capacity_restore_vsync();
            emit_capacity(frame, 1, "");
            advance_after_target(frame);
        }
        break;
    }
#endif
    case DB_DONE:
    default:
        break;
    }
}

#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
int dungeon_bench_target_count(void) { return g_target_count; }

int dungeon_bench_target_at(int index, dungeon_bench_target_t *out)
{
    if (index < 0 || index >= g_target_count || !out) return 0;
    *out = g_targets[index];
    return 1;
}

int dungeon_bench_special_config_for(int32_t dungeon, int32_t floor,
                                     int32_t *mode, int32_t *run_pos)
{
    const dungeon_bench_target_t t = { dungeon, floor, 0 };
    db_special_cfg_t cfg;
    if (!db_special_config_for(&t, &cfg)) return 0;
    if (mode) *mode = cfg.mode;
    if (run_pos) *run_pos = cfg.run_pos;
    return 1;
}
#endif

#endif /* VITA_DUNGEON_BENCH */
