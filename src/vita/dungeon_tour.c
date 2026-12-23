/*
 * dungeon_tour.c — pure controller for the VITA_DUNGEON_TOUR diagnostic.
 *
 * See dungeon_tour.h.  No game globals, no file I/O, no timers.
 */
#include "vita/dungeon_tour.h"

#include <stdio.h>

static const dungeon_tour_stop_t k_dungeon_tour_stops[DUNGEON_TOUR_STOP_COUNT] = {
    { 1,  0, "Jade Way",         "1F"  },
    { 2,  0, "Amber Garden",     "1F"  },
    { 3,  0, "Obsidian Tower",   "1F"  },
    { 4, 48, "Lapis Ruins",      "49F" },
    { 5, 21, "Crystal Nightmare","22F" }
};

const dungeon_tour_stop_t *dungeon_tour_stops(int *count)
{
    if (count) *count = DUNGEON_TOUR_STOP_COUNT;
    return k_dungeon_tour_stops;
}

void dungeon_tour_init(dungeon_tour_t *t, uint32_t sim_steps_now)
{
    if (!t) return;
    t->state = DUNGEON_TOUR_WAIT_START;
    t->stop_index = 0;
    t->stop_steps = 0;
    t->last_sim_steps = sim_steps_now;
    t->load_requests = 0;
}

static int dungeon_tour_next_index(int idx)
{
    idx++;
    if (idx >= DUNGEON_TOUR_STOP_COUNT || idx < 0) idx = 0;
    return idx;
}

int dungeon_tour_frame(dungeon_tour_t *t, uint32_t sim_steps_now, uint32_t flags)
{
    if (!t) return DUNGEON_TOUR_ACTION_NONE;

    /* The delta is unsigned-wrap safe for the monotonic game step count. */
    const uint32_t delta = sim_steps_now - t->last_sim_steps;
    t->last_sim_steps = sim_steps_now;

    switch (t->state) {
    case DUNGEON_TOUR_WAIT_START:
        if (flags & DUNGEON_TOUR_FRAME_CAN_START) {
            t->state = DUNGEON_TOUR_LOADING;
            t->stop_steps = 0;
            t->load_requests++;
            return DUNGEON_TOUR_ACTION_LOAD;
        }
        return DUNGEON_TOUR_ACTION_NONE;

    case DUNGEON_TOUR_LOADING:
        if (flags & DUNGEON_TOUR_FRAME_LOAD_READY) {
            t->state = DUNGEON_TOUR_LIVE;
            t->stop_steps = 0;
        }
        return DUNGEON_TOUR_ACTION_NONE;

    case DUNGEON_TOUR_LIVE:
        if (flags & DUNGEON_TOUR_FRAME_LEFT_FLOOR) {
            t->stop_index = dungeon_tour_next_index(t->stop_index);
            t->state = DUNGEON_TOUR_LOADING;
            t->stop_steps = 0;
            t->load_requests++;
            return DUNGEON_TOUR_ACTION_LOAD;
        }
        if (flags & DUNGEON_TOUR_FRAME_PAUSED)
            return DUNGEON_TOUR_ACTION_NONE;
        {
            const uint64_t total = (uint64_t)t->stop_steps + (uint64_t)delta;
            if (total >= (uint64_t)DUNGEON_TOUR_STOP_STEPS) {
                t->stop_index = dungeon_tour_next_index(t->stop_index);
                t->state = DUNGEON_TOUR_LOADING;
                t->stop_steps = 0;
                t->load_requests++;
                return DUNGEON_TOUR_ACTION_LOAD;
            }
            t->stop_steps = (uint32_t)total;
        }
        return DUNGEON_TOUR_ACTION_NONE;

    default:
        t->state = DUNGEON_TOUR_WAIT_START;
        return DUNGEON_TOUR_ACTION_NONE;
    }
}

int dungeon_tour_state(const dungeon_tour_t *t)
{
    return t ? t->state : DUNGEON_TOUR_WAIT_START;
}

int dungeon_tour_index(const dungeon_tour_t *t)
{
    if (!t) return 0;
    if (t->stop_index < 0 || t->stop_index >= DUNGEON_TOUR_STOP_COUNT) return 0;
    return t->stop_index;
}

uint32_t dungeon_tour_stop_steps(const dungeon_tour_t *t)
{
    return t ? t->stop_steps : 0u;
}

int dungeon_tour_is_live(const dungeon_tour_t *t)
{
    return t && t->state == DUNGEON_TOUR_LIVE;
}

int dungeon_tour_is_loading(const dungeon_tour_t *t)
{
    return t && t->state == DUNGEON_TOUR_LOADING;
}

int dungeon_tour_overlay_visible(const dungeon_tour_t *t)
{
    return t && t->state == DUNGEON_TOUR_LIVE &&
           t->stop_steps < (uint32_t)DUNGEON_TOUR_OVERLAY_STEPS;
}

int dungeon_tour_overlay_text(const dungeon_tour_t *t, char *buf, size_t cap)
{
    if (!t || !buf || cap == 0) return 0;
    buf[0] = '\0';
    if (!dungeon_tour_overlay_visible(t)) return 0;
    const dungeon_tour_stop_t *s = &k_dungeon_tour_stops[dungeon_tour_index(t)];
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    const char pipeline = 'A';
#else
    const char pipeline = 'B';
#endif
    (void)snprintf(buf, cap, "%s %s %c", s->dungeon_name, s->floor_label,
                   pipeline);
    return 1;
}
