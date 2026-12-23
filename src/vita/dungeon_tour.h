/*
 * dungeon_tour.h — VITA_DUNGEON_TOUR controller (diagnostic).
 *
 * The tour visits five dungeon stops in a fixed order, 30 seconds
 * (1800 game steps at 60 steps/s) per stop, and repeats forever.  Loading
 * and placement happen outside the 30 seconds: the counter starts on the
 * presented frame at which the floor is loaded and the player can move.
 *
 * This module is pure C (no game or VitaSDK dependencies) so the exact
 * stop order, step accounting, repeat and early-leave transitions are
 * host-testable.  dungeon_bench.c supplies the game state flags and
 * performs the actual floor load requests.
 */
#ifndef OPENRECET_DUNGEON_TOUR_H
#define OPENRECET_DUNGEON_TOUR_H

#include <stddef.h>
#include <stdint.h>

#define DUNGEON_TOUR_STOP_COUNT 5
#define DUNGEON_TOUR_STEPS_PER_SECOND 60u
#define DUNGEON_TOUR_STOP_SECONDS 30u
#define DUNGEON_TOUR_STOP_STEPS (DUNGEON_TOUR_STEPS_PER_SECOND * DUNGEON_TOUR_STOP_SECONDS)
#define DUNGEON_TOUR_OVERLAY_SECONDS 3u
#define DUNGEON_TOUR_OVERLAY_STEPS (DUNGEON_TOUR_STEPS_PER_SECOND * DUNGEON_TOUR_OVERLAY_SECONDS)
#define DUNGEON_TOUR_TEXT_MAX 96

typedef struct {
    int32_t dungeon;          /* g_scene1_combat_stage_id (1..5) */
    int32_t floor;            /* zero-based floor code (target_table floor) */
    const char *dungeon_name;
    const char *floor_label;
} dungeon_tour_stop_t;

typedef struct dungeon_tour {
    int state;
    int stop_index;
    uint32_t stop_steps;
    uint32_t last_sim_steps;
    uint32_t load_requests;
} dungeon_tour_t;

enum {
    DUNGEON_TOUR_WAIT_START = 0, /* title not left yet / first host load not ready */
    DUNGEON_TOUR_LOADING,        /* target requested or being loaded / placed */
    DUNGEON_TOUR_LIVE            /* player can move; game steps are counted */
};

/* Per-presented-frame observations supplied by the host integration. */
enum {
    DUNGEON_TOUR_FRAME_CAN_START  = 1u << 0, /* post-title scene is safe to load stop 0 */
    DUNGEON_TOUR_FRAME_LOAD_READY = 1u << 1, /* current target loaded + player can move */
    DUNGEON_TOUR_FRAME_LEFT_FLOOR = 1u << 2, /* player left the current target floor early */
    DUNGEON_TOUR_FRAME_PAUSED     = 1u << 3  /* pause menu is open; freeze count */
};

enum {
    DUNGEON_TOUR_ACTION_NONE = 0,
    DUNGEON_TOUR_ACTION_LOAD = 1  /* host must request stop_index (retry until accepted) */
};

/* Fixed built-in stop table.  Returns the pointer and writes count=5. */
const dungeon_tour_stop_t *dungeon_tour_stops(int *count);

void dungeon_tour_init(dungeon_tour_t *t, uint32_t sim_steps_now);

/* Advance one presented frame.  sim_steps_now is the game's monotonic
 * simulation-step counter (g_sim_frame_count): the step delta since the
 * previous call is what is counted while LIVE, so 1 step/picture, 2
 * steps/picture and 0-step pictures all advance the 30 seconds by game
 * steps only.  Returns DUNGEON_TOUR_ACTION_LOAD when the host must load
 * t->stop_index (first start, next stop after 1800 steps, or next stop
 * after leaving the floor early). */
int dungeon_tour_frame(dungeon_tour_t *t, uint32_t sim_steps_now, uint32_t flags);

int dungeon_tour_state(const dungeon_tour_t *t);
int dungeon_tour_index(const dungeon_tour_t *t);
uint32_t dungeon_tour_stop_steps(const dungeon_tour_t *t);
int dungeon_tour_is_live(const dungeon_tour_t *t);
int dungeon_tour_is_loading(const dungeon_tour_t *t);

/* Overlay visibility/text.  Visible for the first 180 game steps (3 s) of
 * each live stop.  Text is "<dungeon> <floor> <A|B>" where A means
 * VITA_FRAME_PIPELINE is enabled and B means it is off. */
int dungeon_tour_overlay_visible(const dungeon_tour_t *t);
int dungeon_tour_overlay_text(const dungeon_tour_t *t, char *buf, size_t cap);

#endif /* OPENRECET_DUNGEON_TOUR_H */
