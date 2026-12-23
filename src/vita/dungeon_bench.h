/*
 * dungeon_bench.h — VITA_DUNGEON_BENCH diagnostic.
 *
 * A benchmark controller for dungeon and boss floors.  It uses the normal
 * timing and drawing and unlocks nothing in the save.  All state is in memory.  Every save write through save_io.c is
 * blocked while the option is enabled.  The party is kept alive (HP clamped to
 * 1) and in-memory level-up is suppressed in this diagnostic build only.
 */
#ifndef OPENRECET_DUNGEON_BENCH_H
#define OPENRECET_DUNGEON_BENCH_H

#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH

#include <stdint.h>

#define DUNGEON_BENCH_MAX_TARGETS 256   /* 185 regular floors + room */
#define DUNGEON_BENCH_WINDOW_FRAMES 900u
#define DUNGEON_BENCH_SETTLE_FRAMES 30u
#define DUNGEON_BENCH_LOAD_TIMEOUT_FRAMES 3600u
#define DUNGEON_BENCH_QUIET_FRAMES 600u
/* Bounded wait for the floor to become live (no dialogue/choice/equip/portal/
 * floor-end/fade/pause/ticker/floor-intro; actor_pass really runs) before a
 * window may start. */
#define DUNGEON_BENCH_LIVE_WAIT_FRAMES 1800u
/* Expected load time per target, used by the controller to compute the quiet
 * period from the init line (it must cover normal loads on the console). */
#define DUNGEON_BENCH_LOAD_ALLOWANCE_FRAMES 600u
#define DUNGEON_BENCH_PLACE_DIST 3.0f

typedef struct {
    int32_t dungeon;
    int32_t floor;
    int32_t boss;
} dungeon_bench_target_t;

/* Read optional read-only target file once at startup.  Missing file or NULL
 * path keeps the fixed compiled-in list.  A malformed file is reported in the
 * init event and keeps the compiled-in list (never unlocks or writes). */
void dungeon_bench_set_logger(void (*fn)(const char *line));
void dungeon_bench_init(const char *target_file);
void dungeon_bench_shutdown(void);

/* Safe-point hook called once per completed frame AFTER
 * shared_profile_frame_end(), so summary lines are never written inside a
 * measured target window. */
void dungeon_bench_frame(unsigned frame);

/* True once the benchmark diagnostic is enabled and initialised. */
int  dungeon_bench_active(void);
int  dungeon_bench_save_blocked(void);
void dungeon_bench_note_save_block(void);
int  dungeon_bench_note_party_damage(float *hp);
void dungeon_bench_note_keepalive(void);

/* Real game-code hooks. */
void dungeon_bench_note_stage_loaded(int32_t stage);
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
/* Called from the house branch of load_stage_common() after the house has
 * loaded.  No-op unless the bench is active (shop area diagnostic only). */
void dungeon_bench_note_house_loaded(void);
#endif
#if (defined(VITA_BENCH_HALL) && VITA_BENCH_HALL) || (defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP)
/* Feed the deterministic scripted area walk into g_input_state[0].buttons.
 * Must be called after the pad read and before sim_step_a, once per game
 * step.  No-op outside an active area target (before the start and after the
 * result are written). */
void dungeon_bench_area_walk_input(void);
#endif
void dungeon_bench_note_enemy_attack_record(const void *owner, int32_t rtype);
void dungeon_bench_note_enemy_contact(const void *owner, int32_t rtype, int32_t hit, int32_t guard);
void dungeon_bench_note_party_hit_enemy(int32_t dmg);
void dungeon_bench_note_actor_pass(void);

/* Deterministic-layout hooks.  All are complete no-ops unless the bench
 * is active AND the controller is in the matching state. */
void dungeon_bench_before_stage_load(void);
void dungeon_bench_tick_boundary(void);
uint32_t dungeon_bench_layout_seed_for(int32_t dungeon, int32_t floor);
void dungeon_bench_layout_hashes(uint64_t *layout_hash, uint64_t *enemy_hash,
                                 int32_t *living_out);

/* After a clean stop (boss defeat / floor end / leaving the dungeon) the
 * diagnostic blocks further sim ticks and dungeon transitions so the run
 * cannot chain into results, pause menu, town or the next floor. */
int  dungeon_bench_sim_halted(void);
int  dungeon_bench_block_transition(void);

#if defined(VITA_BENCH_SPECIAL) && VITA_BENCH_SPECIAL
/* VITA_BENCH_SPECIAL inspection helpers (host tests and diagnostics). */
int  dungeon_bench_target_count(void);
int  dungeon_bench_target_at(int index, dungeon_bench_target_t *out);
int  dungeon_bench_special_config_for(int32_t dungeon, int32_t floor,
                                      int32_t *mode, int32_t *run_pos);
#endif

#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
#include "vita/dungeon_tour.h"
/* VITA_DUNGEON_TOUR: once-per-presented-frame update called from main before
 * drawing; returns overlay text while the first-3-seconds line is due and
 * reports whether the 30-second no-file-access window is active. */
void dungeon_bench_dungeon_tour_frame(unsigned frame);
int  dungeon_bench_tour_overlay_text(char *buf, int cap);
int  dungeon_bench_tour_quiet(void);
#endif

#endif /* VITA_DUNGEON_BENCH */

#endif /* OPENRECET_DUNGEON_BENCH_H */
