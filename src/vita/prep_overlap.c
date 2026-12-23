/* prep_overlap.c — bounded command stream/scheduling core (host-testable). */
#include "prep_overlap.h"

#include <stdlib.h>
#include <string.h>

int prep_overlap_init(prep_overlap *o, uint32_t capacity_per_pass)
{
    if (!o || !capacity_per_pass) return -1;
    memset(o, 0, sizeof *o);
    for (int p = 0; p < PREP_PASS_COUNT; ++p) {
        size_t bytes = (size_t)capacity_per_pass * sizeof(prep_cmd) + 16u;
        void *raw = malloc(bytes);
        if (!raw) {
            prep_overlap_destroy(o);
            return -1;
        }
        uintptr_t aligned = ((uintptr_t)raw + 15u) & ~(uintptr_t)15u;
        o->raw[p] = raw;
        o->pass[p].cmds = (prep_cmd *)aligned;
        o->pass[p].capacity = capacity_per_pass;
        o->pass[p].count = 0;
        o->pass[p].overflow = 0;
    }
    o->initialized = 1;
    return 0;
}

void prep_overlap_destroy(prep_overlap *o)
{
    if (!o) return;
    for (int p = 0; p < PREP_PASS_COUNT; ++p) {
        free(o->raw[p]);
        o->raw[p] = NULL;
        o->pass[p].cmds = NULL;
        o->pass[p].capacity = 0;
        o->pass[p].count = 0;
        o->pass[p].overflow = 0;
    }
    o->initialized = 0;
    o->prepared = 0;
    o->failed = 0;
    o->recording = 0;
}

int prep_overlap_begin(prep_overlap *o, uint32_t token)
{
    if (!o || !o->initialized) return -1;
    o->token = token;
    o->prep_seq++;
    o->bank = (int)(o->prep_seq & 1u);
    o->prepared = 0;
    o->failed = 0;
    o->recording = 0;
    for (int p = 0; p < PREP_PASS_COUNT; ++p) {
        o->pass[p].count = 0;
        o->pass[p].overflow = 0;
    }
    return o->bank;
}

void prep_overlap_fail(prep_overlap *o)
{
    if (!o) return;
    o->failed = 1;
    o->prepared = 0;
}

int prep_overlap_finish_prep(prep_overlap *o)
{
    if (!o || !o->initialized) return 0;
    o->recording = 0;
    if (o->failed) {
        o->prepared = 0;
        return 0;
    }
    for (int p = 0; p < PREP_PASS_COUNT; ++p) {
        if (o->pass[p].overflow) {
            o->failed = 1;
            o->prepared = 0;
            return 0;
        }
    }
    o->prepared = 1;
    return 1;
}

void prep_overlap_abort(prep_overlap *o)
{
    if (!o) return;
    o->recording = 0;
    o->prepared = 0;
    o->failed = 1;
    for (int p = 0; p < PREP_PASS_COUNT; ++p)
        o->pass[p].count = 0;
}

int prep_overlap_ready(const prep_overlap *o, uint32_t token)
{
    if (!o || !o->initialized) return 0;
    return o->prepared && !o->failed && o->token == token;
}

int prep_overlap_take(prep_overlap *o, uint32_t token)
{
    if (!prep_overlap_ready(o, token)) return 0;
    o->prepared = 0;
    return 1;
}

void prep_overlap_clear(prep_overlap *o)
{
    if (!o) return;
    o->recording = 0;
    o->prepared = 0;
    /* A cleared frame must not be replayable through the raw stream API;
     * the next begin() resets failed, overflow and all pass counts. */
    o->failed = 1;
}

prep_cmd *prep_overlap_append(prep_overlap *o, int pass, int kind)
{
    if (!o || !o->initialized || pass < 0 || pass >= PREP_PASS_COUNT) {
        if (o) prep_overlap_fail(o);
        return NULL;
    }
    prep_stream *s = &o->pass[pass];
    if (s->count >= s->capacity || s->overflow) {
        s->overflow = 1;
        o->failed = 1;
        return NULL;
    }
    prep_cmd *c = &s->cmds[s->count++];
    memset(c, 0, sizeof *c);
    c->kind = (uint8_t)kind;
    return c;
}

uint32_t prep_overlap_total_commands(const prep_overlap *o)
{
    if (!o) return 0;
    uint32_t n = 0;
    for (int p = 0; p < PREP_PASS_COUNT; ++p) n += o->pass[p].count;
    return n;
}
