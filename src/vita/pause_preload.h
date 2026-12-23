/*
 * pause_preload.h — load the pause pictures before the first pause.
 *
 * Works on top of VITA_FAST_PAUSE, which still owns the authoritative
 * 20-slot resident pause sprite set and its one-shot open latch.  This module
 * only prepares those fixed 20 slots ahead of the first pause open:
 *
 *   - one low-priority background CPU thread reads and decodes one pause
 *     sprite at a time (no GPU calls, no rendering state);
 *   - the main thread performs all GPU work, in tiny bounded slices during
 *     the existing pre-presentation GPU finish wait: one texture allocation
 *     per slot, at most `max_copy_bytes` of row copies per poll, then one
 *     publish.  No new GPU thread is created and no frame is presented or
 *     simulated differently.
 *
 * Peak staging is bounded to ONE decoded sprite (the largest pause sprite is
 * 1024x512 BGRA = 2 MiB); the module waits until the main thread has
 * committed and released that buffer before decoding the next slot.  The 20
 * published textures are exactly the fixed pause destinations that
 * VITA_FAST_PAUSE keeps resident after the first open.
 *
 * Failure is never fatal: a failed decode/allocation/copy leaves
 * that slot absent from the resident mask, so the ensure path of VITA_FAST_PAUSE
 * loads it synchronously with the stock loader and visuals are unchanged.  Cancel
 * (return-to-title/unload/pause-open) invalidates the request generation, so a
 * late background decode is freed without publishing and never races GPU work.
 */
#ifndef OPENRECET_VITA_PAUSE_PRELOAD_H
#define OPENRECET_VITA_PAUSE_PRELOAD_H

#include <stddef.h>
#include <stdint.h>

#define PAUSE_PRELOAD_SLOTS 20u
#define PAUSE_PRELOAD_ALL_MASK ((1u << PAUSE_PRELOAD_SLOTS) - 1u)
/* Largest fixed pause slot is 1024x512 BGRA.  Decodes outside the expected
 * dimensions/byte count are rejected and freed (the stock loader then loads them). */
#define PAUSE_PRELOAD_MAX_STAGE_BYTES (2u * 1024u * 1024u)

typedef struct pause_preload_ops {
    void *user;

    /* Main thread only, during start(): fill the fixed filename and expected
     * dimensions for one slot.  Return non-zero on success. */
    int (*info)(unsigned slot, char *name, size_t name_cap,
                uint32_t *width, uint32_t *height, void *user);

    /* Background worker thread only: read + decode one asset into a newly
     * allocated tightly-packed top-down BGRA buffer.  Return non-zero on
     * success and set pixels/width/height/bytes.  Must not call GPU/vita2d.
     * The module validates the returned dimensions/byte count and calls
     * free_pixels() if they do not match the expected slot metadata. */
    int (*decode)(const char *name, uint32_t expected_width,
                  uint32_t expected_height, uint8_t **pixels,
                  uint32_t *width, uint32_t *height, uint32_t *bytes,
                  void *user);

    /* May be called from either thread (only for a buffer that thread owns).
     * Production is free(); tests can account exact live allocations. */
    void (*free_pixels)(uint8_t *pixels, uint32_t bytes, void *user);

    /* Main thread only: create an empty GPU texture for `slot` in a private
     * pending staging object (not yet assigned to any drawable destination).
     * Return non-zero on success.  A failed begin needs no gpu_abort(). */
    int (*gpu_begin)(unsigned slot, uint32_t width, uint32_t height,
                     void *user);

    /* Main thread only: copy `rows` complete BGRA rows starting at `row` from
     * `src` into the pending texture.  Return non-zero on success. */
    int (*gpu_copy)(unsigned slot, uint32_t row, const uint8_t *src,
                    uint32_t rows, void *user);

    /* Main thread only: publish the fully copied pending texture into the
     * fixed destination for `slot` and set its resident mask bit.  Return
     * non-zero on success.  On failure the module calls gpu_abort(). */
    int (*gpu_finish)(unsigned slot, uint32_t width, uint32_t height,
                      void *user);

    /* Main thread only: release a pending (never-submitted) texture after a
     * gpu_copy/gpu_finish failure or cancel.  NULL-safe. */
    void (*gpu_abort)(unsigned slot, void *user);

    /* Optional monotonic microsecond clock for diagnostic timing only; may be
     * NULL.  Never used for pacing or correctness decisions. */
    uint64_t (*now_us)(void *user);
} pause_preload_ops;

typedef struct pause_preload_stats {
    uint32_t start_requests;
    uint32_t start_failures;
    uint32_t completed_requests;
    uint32_t cancelled_requests;
    uint32_t poll_calls;
    uint32_t poll_busy_calls;
    uint32_t decode_calls;
    uint32_t decode_failures;
    uint32_t decode_rejected;      /* bad dimensions/count/oversize */
    uint32_t decode_bytes;
    uint32_t done_slots;           /* GPU_finish succeeded, total */
    uint32_t failed_slots;         /* decode or GPU failure, total */
    uint32_t begin_calls;
    uint32_t begin_failures;
    uint32_t copy_calls;
    uint32_t copy_failures;
    uint32_t bytes_copied;
    uint32_t finish_calls;
    uint32_t finish_failures;
    uint32_t gpu_aborts;
    uint32_t peak_stage_bytes;     /* highest simultaneously-owned decoded bytes */
    uint32_t live_stage_bytes;     /* current decoded buffer bytes (0 or <=2MiB) */
    uint32_t done_mask;            /* last/current request slots published */
    uint32_t failed_mask;          /* last/current request slots failed */
    uint32_t attempted_mask;       /* last/current request worker attempts */
    uint32_t request_gen;
    uint32_t request_active;       /* 1 while a request is in flight or awaiting completion */
    uint64_t decode_us;            /* worker decode callback elapsed (if clock) */
    uint64_t begin_us;
    uint64_t copy_us;
    uint64_t finish_us;
    uint64_t max_poll_us;
} pause_preload_stats;

typedef struct pause_preload pause_preload;

/* Allocate the opaque state (host tests may inspect sizeof via the API only;
 * production owns one static instance and never frees until shutdown). */
pause_preload *pause_preload_create(const pause_preload_ops *ops);
void pause_preload_destroy(pause_preload *p);

/* Main thread.  Start one preload request for `variant` (0 normal pause.tga,
 * 1 endless pause_endless.tga).  Lazily starts the single persistent worker
 * thread on first successful call.  Returns 1 if a request was started, 0 on
 * invalid state/failure (no crash; caller falls back to VITA_FAST_PAUSE).  Does not wait
 * for any decode. */
int pause_preload_start(pause_preload *p, int variant);

/* Main thread, called once per presented frame from the existing pre-wait
 * slot.  If a decoded slot is handed off, performs at most one gpu_begin(),
 * copies at most `max_copy_bytes` worth of whole rows with gpu_copy(), and
 * when the final row is copied calls gpu_finish() (or gpu_abort() on error).
 * Returns 1 if a slot was completed (finish or failure) by this call, 0
 * otherwise.  Never blocks waiting for the worker.  max_copy_bytes==0 uses
 * at least one row per call when a slot is ready. */
int pause_preload_poll(pause_preload *p, uint32_t max_copy_bytes);

/* Main thread.  Invalidate any in-flight request without joining the worker:
 * aborts an in-progress pending GPU stage, frees any decoded buffer owned by
 * the main side, increments the request generation, and clears active state.
 * A late worker decode result is discarded/freed by the worker itself. */
void pause_preload_cancel(pause_preload *p);

/* Main thread.  Cancel + signal quit + join the worker thread and release
 * primitives.  Safe to call repeatedly and before start()/after destroy(NULL).
 * Must not be called from the worker thread. */
void pause_preload_shutdown(pause_preload *p);

/* Thread-safe snapshot; also completes a request whose final slot has been
 * attempted and whose main-side staging is released (sets request_active=0).
 * Safe to call before start()/after shutdown. */
void pause_preload_get_stats(const pause_preload *p, pause_preload_stats *out);

int pause_preload_request_active(const pause_preload *p);

#endif /* OPENRECET_VITA_PAUSE_PRELOAD_H */
