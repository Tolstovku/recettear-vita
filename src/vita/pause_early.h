/*
 * pause_early.h - VITA_PAUSE_EARLY: fill the 20 pause textures from the title.
 *
 * Replaces the one-buffer hand-off of pause_preload.h.  The main thread creates one empty
 * texture per frame; one low-priority worker reads, decodes and copies each
 * image into its own texture, which nothing can draw until the main thread
 * publishes it.  The worker therefore keeps going while the main thread is
 * blocked in a scene load.  If pause opens early, pause_early_drain() lets the
 * main thread take slots from the far end while the worker finishes its own,
 * so no finished work is thrown away.
 *
 * Ownership: a slot belongs to exactly one thread at a time (see the states in
 * pause_early.c).  The GPU callbacks (begin, publish, abort) run only on the
 * main thread.  fill() runs on whichever thread owns the slot.  A failed slot
 * is released and left to the stock loader.
 */
#ifndef OPENRECET_VITA_PAUSE_EARLY_H
#define OPENRECET_VITA_PAUSE_EARLY_H

#include <stdint.h>

#define PAUSE_EARLY_SLOTS 20u

typedef struct pause_early_ops {
    int  (*begin)(unsigned slot, void *user);    /* main: create the texture   */
    int  (*fill)(unsigned slot, void *user);     /* owner: read, decode, copy  */
    int  (*publish)(unsigned slot, void *user);  /* main: make it drawable     */
    void (*abort)(unsigned slot, void *user);    /* main: free an unpublished one */
    uint64_t (*now_us)(void *user);              /* may be NULL                */
    void *user;
} pause_early_ops;

typedef struct pause_early_stats {
    uint32_t done_mask, failed_mask;
    uint32_t begin_calls, polls, max_poll_us;
    uint32_t worker_fills, main_fills;
    uint32_t drains, drain_us, drain_waits;
    uint64_t worker_fill_us, main_fill_us, begin_us;
} pause_early_stats;

typedef struct pause_early pause_early;

/* NULL when the worker or its locks cannot be created: use the stock loader. */
pause_early *pause_early_create(const pause_early_ops *ops);

/* Main, once per frame.  Publishes finished slots and creates at most one
 * texture when may_begin is set.  hold stops the worker from STARTING another
 * image.  Never waits for a decode.  Returns 1 when every slot is settled. */
int pause_early_poll(pause_early *p, int may_begin, int hold);

/* Main, at pause open.  Returns with every slot published or failed. */
void pause_early_drain(pause_early *p);

/* Main.  Joins the worker (at most one image), then frees unpublished slots. */
void pause_early_destroy(pause_early *p, pause_early_stats *final_stats);

void pause_early_get_stats(pause_early *p, pause_early_stats *out);

#endif
