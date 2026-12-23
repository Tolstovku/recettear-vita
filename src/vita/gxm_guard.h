#ifndef OPENRECET_VITA_GXM_GUARD_H
#define OPENRECET_VITA_GXM_GUARD_H

/* Link-level guard for the GXM calls libvita2d makes without checking the
 * result (-Wl,--wrap in CMakeLists.txt).
 *
 * vita2d_start_drawing ignores sceGxmBeginScene's return value and every
 * vita2d_draw_* ignores sceGxmReserve*DefaultUniformBuffer's. A failed
 * reservation leaves the output pointer uninitialised and vita2d then writes
 * the matrix through it (seen as a data abort in SceGxm). The guard gives a failed reservation a
 * private scratch buffer, so the draw degrades to a GXM error instead of a
 * wild write, and records each failure so the main loop can report it.
 * It does not retry, wait or skip anything. */

#include <stdint.h>

enum {
    GXM_GUARD_BEGIN_SCENE,
    GXM_GUARD_END_SCENE,
    GXM_GUARD_RESERVE_VERTEX,
    GXM_GUARD_RESERVE_FRAGMENT,
    GXM_GUARD_CALLS
};

typedef struct gxm_guard_report {
    unsigned failures[GXM_GUARD_CALLS]; /* failed calls since the last take */
    int first_error[GXM_GUARD_CALLS];   /* first error code of each call, 0 if none */
    int last_error[GXM_GUARD_CALLS];
} gxm_guard_report;

/* Copy the failures recorded since the previous call into *out and reset.
 * Returns the total number of failures (0 when every call succeeded). */
unsigned gxm_guard_take(gxm_guard_report *out);

/* Largest default uniform buffer the scratch can stand in for, in bytes.
 * vita2d's programs use at most a 4x4 matrix (64 bytes). */
#define GXM_GUARD_SCRATCH_BYTES 1024u

#endif
