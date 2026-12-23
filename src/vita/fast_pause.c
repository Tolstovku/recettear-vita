#include "fast_pause.h"

#include <string.h>

void pause_fast_commit_reset(pause_fast_commit *c)
{
    if (c) c->latched = 0;
}

int pause_fast_commit_ready(pause_fast_commit *c, int counter_998)
{
    if (!c) return counter_998 == 3;
    if (counter_998 != 3) {
        c->latched = 0;
        return 0;
    }
    if (c->latched) return 0;
    c->latched = 1;
    return 1;
}

void pause_fast_assets_reset(pause_fast_assets *a)
{
    if (!a) return;
    memset(a, 0, sizeof *a);
    a->variant = -1;
}

void pause_fast_invalidate(pause_fast_assets *a)
{
    if (!a) return;
    a->loaded_mask = 0;
    a->variant = -1;
    a->invalidations++;
}

int pause_fast_ensure(pause_fast_assets *a, int variant,
                      pause_fast_slot_load_fn slot_load,
                      pause_fast_slot_ready_fn slot_ready,
                      void *userdata)
{
    if (!a || !slot_load || !slot_ready) return -1;

    a->calls++;
    unsigned loaded = 0;
    unsigned skipped = 0;
    unsigned failed = 0;

    for (unsigned slot = 0; slot < PAUSE_FAST_SLOT_COUNT; ++slot) {
        const uint32_t bit = 1u << slot;
        const int variant_matches = (slot != 0 || a->variant == variant);
        const int resident = (a->loaded_mask & bit) != 0 &&
                             variant_matches &&
                             slot_ready((int)slot, userdata) != 0;
        if (resident) {
            a->slot_skips++;
            skipped++;
            continue;
        }

        a->slot_loads++;
        const int ok = slot_load((int)slot, userdata) != 0;
        const int valid = ok && slot_ready((int)slot, userdata) != 0;
        if (valid) {
            a->loaded_mask |= bit;
            if (slot == 0) a->variant = variant;
            loaded++;
        } else {
            a->loaded_mask &= ~bit;
            if (slot == 0) a->variant = -1;
            a->load_failures++;
            failed++;
        }
    }

    if (loaded == PAUSE_FAST_SLOT_COUNT)
        a->full_loads++;
    else if (loaded == 0 && failed == 0 && skipped == PAUSE_FAST_SLOT_COUNT)
        a->warm_calls++;
    else
        a->partial_loads++;

    return (int)loaded;
}

void pause_fast_release(pause_fast_assets *a,
                        pause_fast_slot_destroy_fn destroy_slot,
                        void *userdata)
{
    if (!a) return;
    if (destroy_slot) {
        for (unsigned slot = 0; slot < PAUSE_FAST_SLOT_COUNT; ++slot)
            destroy_slot((int)slot, userdata);
    }
    pause_fast_invalidate(a);
}

void pause_fast_get_stats(const pause_fast_assets *a, pause_fast_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->variant = -1;
    if (!a) return;
    out->calls = a->calls;
    out->slot_loads = a->slot_loads;
    out->slot_skips = a->slot_skips;
    out->full_loads = a->full_loads;
    out->warm_calls = a->warm_calls;
    out->partial_loads = a->partial_loads;
    out->load_failures = a->load_failures;
    out->invalidations = a->invalidations;
    out->loaded_mask = a->loaded_mask;
    out->variant = a->variant;
}
