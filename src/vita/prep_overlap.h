/*
 * prep_overlap.h — VITA_PREP_OVERLAP bounded CPU-preparation / GPU-submit
 * split for the house room's static stage pass 0 (and, with VITA_HALL_PREP,
 * the Hall/dungeon static stage pass 0).
 *
 * Host-testable core: no VitaSDK/GXM headers.  The production GXM command
 * recorder/replay lives in prep_overlap_gxm.c; tests exercise this bounded
 * command stream and the one-frame scheduling contract with mock backends.
 *
 * Safety model:
 *   - CPU preparation never touches the live surface pool, the libvita2d
 *     transient pool, or the GXM context.  It records presentation commands
 *     and writes prepared geometry into one of the owner banks.
 *   - Frame N is prepared before the wait for frame N-2.  So with the frame
 *     pipeline there are three banks, and prep_overlap_bank_begin() takes one
 *     whose last frame is proven complete.  The live surface
 *     pool and the deferred finish -> retire -> swap pair stay in stock order.
 *   - At most one prepared frame exists.  A new begin() invalidates the old
 *     one; replay is accepted only for the exact frame token.  Overflow or
 *     allocation failure marks the frame failed and nothing is replayed.
 */
#ifndef OPENRECET_PREP_OVERLAP_H
#define OPENRECET_PREP_OVERLAP_H

#include <stdint.h>
#include <stddef.h>

enum prep_cmd_kind {
    PREP_CMD_SET_FRAGMENT_TEXTURE = 0,
    PREP_CMD_SET_VERTEX_PROGRAM,
    PREP_CMD_SET_FRAGMENT_PROGRAM,
    PREP_CMD_SET_CULL_MODE,
    PREP_CMD_RESERVE_VERTEX_UNIFORM,
    PREP_CMD_RESERVE_FRAGMENT_UNIFORM,
    PREP_CMD_SET_UNIFORM,
    PREP_CMD_SET_VERTEX_STREAM,
    PREP_CMD_DRAW
};

#define PREP_UNIFORM_FLOATS 16u
#define PREP_TEXTURE_BYTES  16u   /* sizeof(SceGxmTexture) == 16 */

typedef struct prep_cmd {
    uint8_t kind;
    uint8_t slot;       /* reserve/uniform slot */
    uint8_t stream;     /* vertex stream index */
    uint8_t reserved;
    int32_t i0, i1, i2;
    const void *p0, *p1;
    uint8_t tex[PREP_TEXTURE_BYTES];
    float f[PREP_UNIFORM_FLOATS];
} prep_cmd;

typedef struct prep_stream {
    prep_cmd *cmds;
    uint32_t count, capacity;
    int overflow;
} prep_stream;

#define PREP_PASS_COUNT 4

typedef struct prep_overlap {
    int initialized;
    int prepared;       /* a complete prepared frame is ready for replay */
    int failed;         /* overflow/allocation/setup failure in this frame */
    int recording;      /* recorder currently accepting commands */
    int bank;           /* owner bank of this frame */
    uint32_t token;     /* main-loop frame token */
    uint32_t prep_seq;  /* increments on every begin() */
    prep_stream pass[PREP_PASS_COUNT];
    void *raw[PREP_PASS_COUNT]; /* allocation bases for destroy() */
} prep_overlap;

/* Allocate four bounded pass command streams.  Returns 0 on success, -1 on
 * allocation failure (object stays disabled). */
int prep_overlap_init(prep_overlap *o, uint32_t capacity_per_pass);
void prep_overlap_destroy(prep_overlap *o);

/* Start preparation for `token`.  Selects the alternating owner bank
 * (prep_seq & 1), clears the previous prepared state/streams and returns the
 * bank index, or -1 when uninitialised. */
int prep_overlap_begin(prep_overlap *o, uint32_t token);

/* Mark the current frame failed (allocation/overflow); no replay will run. */
void prep_overlap_fail(prep_overlap *o);

/* Close recording and commit: prepared=1 only when nothing failed and no
 * stream overflowed.  Returns prepared. */
int prep_overlap_finish_prep(prep_overlap *o);

/* Cancel without committing (used when prep setup throws an error). */
void prep_overlap_abort(prep_overlap *o);

/* True only for the exact prepared frame token.  Does not consume. */
int prep_overlap_ready(const prep_overlap *o, uint32_t token);

/* Consume the exact prepared frame token.  Returns 1 only on a match; a
 * stale/mismatched token never consumes a later frame's prepared state. */
int prep_overlap_take(prep_overlap *o, uint32_t token);

/* Drop prepared state, close recording and mark the frame failed so the
 * raw replay API cannot execute a consumed/discarded stream; the next
 * begin() resets failed.  Does not change bank/token. */
void prep_overlap_clear(prep_overlap *o);

/* Append one zero-initialised command to pass stream.  On capacity or pass
 * error the stream overflows and the frame is marked failed, returning NULL. */
prep_cmd *prep_overlap_append(prep_overlap *o, int pass, int kind);

uint32_t prep_overlap_total_commands(const prep_overlap *o);

#endif /* OPENRECET_PREP_OVERLAP_H */
