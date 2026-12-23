#ifndef OPENRECET_VITA_FAST_PAUSE_H
#define OPENRECET_VITA_FAST_PAUSE_H

/*
 * VITA_FAST_PAUSE.
 *
 * Two bounded, pure-C helpers for the mode-9 pause open path:
 *
 *  1. pause_fast_commit_ready() turns the engine's
 *     `if (sim_get_counter_998() == 3)` pause-open commit into a one-shot
 *     event per ramp cycle.  The ramp counter is pumped once per presented
 *     frame by main.c, while the timing adapter may dispatch several
 *     simulation ticks for that same frame during catch-up.  Without the
 *     latch every catch-up tick re-runs pause_menu_setup() and
 *     worker_load_spawn(), and the deferred worker loads the 20 pause
 *     sprites once per duplicate spawn.
 *
 *  2. pause_fast_ensure() keeps the fixed 20-slot pause sprite set
 *     resident.  It skips a slot only when its sidecar bit is set, the
 *     destination handle is still valid, and (for slot 0, whose filename
 *     depends on the stage selector) the requested variant matches.
 *     Failed or externally cleared slots are retried on the next call; the
 *     cache is a fixed-size struct owned by the caller, never unbounded.
 *
 * No clocks, allocation, I/O, threads, or GPU calls live here.  The
 * production callbacks in scene_pause.c only run on the render/main thread
 * from the existing deferred worker path.
 */

#include <stdint.h>

#define PAUSE_FAST_SLOT_COUNT 20u

typedef struct pause_fast_commit {
    uint8_t latched;
} pause_fast_commit;

void pause_fast_commit_reset(pause_fast_commit *c);
/* Return 1 exactly once for a ramp reaching counter_998 == 3.  Clears the
 * latch whenever the counter is not 3, so a later open/close cycle commits
 * again. */
int pause_fast_commit_ready(pause_fast_commit *c, int counter_998);

typedef int (*pause_fast_slot_load_fn)(int slot, void *userdata);
typedef int (*pause_fast_slot_ready_fn)(int slot, void *userdata);
typedef void (*pause_fast_slot_destroy_fn)(int slot, void *userdata);

typedef struct pause_fast_assets {
    uint32_t loaded_mask;
    int32_t variant;
    uint32_t calls;
    uint32_t slot_loads;
    uint32_t slot_skips;
    uint32_t full_loads;
    uint32_t warm_calls;
    uint32_t partial_loads;
    uint32_t load_failures;
    uint32_t invalidations;
} pause_fast_assets;

typedef struct pause_fast_stats {
    uint32_t calls;
    uint32_t slot_loads;
    uint32_t slot_skips;
    uint32_t full_loads;
    uint32_t warm_calls;
    uint32_t partial_loads;
    uint32_t load_failures;
    uint32_t invalidations;
    uint32_t loaded_mask;
    int32_t variant;
} pause_fast_stats;

/* Clear residency/counters without calling any slot callback (no GPU work). */
void pause_fast_assets_reset(pause_fast_assets *a);
void pause_fast_invalidate(pause_fast_assets *a);

/* Ensure all 20 slots are resident for `variant` (0 = normal pause.tga,
 * 1 = pause_endless.tga).  `slot_ready` must report whether the destination
 * handle is still valid; `slot_load` must return non-zero only when the
 * destination became valid.  Returns the number of slots loaded by this call
 * (0 when every slot was already resident), or -1 on invalid arguments. */
int pause_fast_ensure(pause_fast_assets *a, int variant,
                      pause_fast_slot_load_fn slot_load,
                      pause_fast_slot_ready_fn slot_ready,
                      void *userdata);

/* Release every slot through `destroy_slot` (called for all 20 slots; the
 * production callback calls sprite_destroy, which is NULL-safe) and clear
 * residency so the next ensure reloads.  Used on return-to-title, shutdown
 * and tests. */
void pause_fast_release(pause_fast_assets *a,
                        pause_fast_slot_destroy_fn destroy_slot,
                        void *userdata);

void pause_fast_get_stats(const pause_fast_assets *a, pause_fast_stats *out);

#endif /* OPENRECET_VITA_FAST_PAUSE_H */
