/*
 * pause_preload.c — see pause_preload.h.
 *
 * Host-testable (pthread) and Vita (one low-priority sceKernel thread).
 * The module never touches files, assets or GPU APIs itself: every I/O,
 * decode, upload and publish operation is an injected callback.  All GPU
 * callbacks run synchronously on the calling (main/render) thread from
 * pause_preload_poll(); only decode/free_pixels may run on the worker.
 */
#include "pause_preload.h"

#include <stdlib.h>
#include <string.h>

#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#define PAUSE_PRELOAD_VITA_PRIORITY 180
#define PAUSE_PRELOAD_VITA_STACK (128u * 1024u)
#else
#include <pthread.h>
#endif

#define PAUSE_PRELOAD_NAME_MAX 128u

typedef struct pause_preload_slot {
    char name[PAUSE_PRELOAD_NAME_MAX];
    uint32_t width;
    uint32_t height;
} pause_preload_slot;

struct pause_preload {
    pause_preload_ops ops;

#if defined(__vita__)
    SceUID mutex_id;
    SceUID cond_id;
    SceUID thread_id;
#else
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    pthread_t thread;
#endif

    /* Immutable slot metadata for the current request (filled by main in
     * start() before the worker is allowed to use it). */
    pause_preload_slot slots[PAUSE_PRELOAD_SLOTS];
    int variant;

    /* OS-context initialized flag. */
    int os_ready;

    /* ── lock-protected shared state ─────────────────────────────────── */
    int thread_started;
    int quit;
    uint32_t req_gen;
    int req_active;
    uint32_t attempted_mask;
    uint32_t failed_mask;
    uint32_t done_mask;

    /* Decoded buffer handoff.  `stage_pixels` is non-NULL from the moment
     * the worker publishes until the main thread frees it and clears
     * `stage_owned`.  Only one buffer may exist at a time. */
    uint8_t *stage_pixels;
    uint32_t stage_bytes;
    unsigned stage_slot;
    uint32_t stage_w;
    uint32_t stage_h;
    int handoff_ready;
    int stage_owned;
    uint32_t live_stage_bytes;

    pause_preload_stats stats;

    /* ── main-thread-only upload state ───────────────────────────────── */
    int uploading;
    int up_phase;       /* 0 = begin, 1 = copy rows, 2 = finish */
    unsigned up_slot;
    uint32_t up_w;
    uint32_t up_h;
    uint32_t up_row;
    uint32_t up_bytes;
    uint8_t *up_pixels;

    int thread_create_failed;
};

static void os_lock(pause_preload *p)
{
#if defined(__vita__)
    (void)sceKernelLockMutex(p->mutex_id, 1, NULL);
#else
    (void)pthread_mutex_lock(&p->mutex);
#endif
}

static void os_unlock(pause_preload *p)
{
#if defined(__vita__)
    (void)sceKernelUnlockMutex(p->mutex_id, 1);
#else
    (void)pthread_mutex_unlock(&p->mutex);
#endif
}

static void os_signal(pause_preload *p)
{
#if defined(__vita__)
    (void)sceKernelSignalCondAll(p->cond_id);
#else
    (void)pthread_cond_broadcast(&p->cond);
#endif
}

static void os_wait(pause_preload *p)
{
#if defined(__vita__)
    (void)sceKernelWaitCond(p->cond_id, NULL);
#else
    (void)pthread_cond_wait(&p->cond, &p->mutex);
#endif
}

static void stats_init(pause_preload_stats *s)
{
    memset(s, 0, sizeof *s);
    s->request_gen = 0;
}

static uint64_t op_now(const pause_preload *p)
{
    return p->ops.now_us ? p->ops.now_us(p->ops.user) : 0;
}

static uint64_t op_elapsed(const pause_preload *p, uint64_t start)
{
    uint64_t end = op_now(p);
    return (end >= start) ? end - start : 0;
}

/* Complete a request once every slot has been attempted and no decoded
 * buffer is still owned by the main thread.  Caller holds the lock. */
static int complete_locked(pause_preload *p)
{
    if (!p->req_active) return 0;
    if (p->attempted_mask != PAUSE_PRELOAD_ALL_MASK) return 0;
    if (p->handoff_ready || p->stage_owned) return 0;
    p->req_active = 0;
    p->stats.completed_requests++;
    os_signal(p);
    return 1;
}

/* Main thread: free the one decoded staging buffer after the GPU has
 * finished copying/aborting.  Memory is released BEFORE clearing ownership
 * so the worker cannot allocate the next buffer while this one still exists
 * (strict one-buffer peak). */
static void release_stage_main(pause_preload *p, uint8_t *pixels, uint32_t bytes)
{
    if (pixels && p->ops.free_pixels)
        p->ops.free_pixels(pixels, bytes, p->ops.user);
    os_lock(p);
    p->stage_pixels = NULL;
    p->stage_bytes = 0;
    p->stage_slot = 0;
    p->stage_w = 0;
    p->stage_h = 0;
    p->handoff_ready = 0;
    p->stage_owned = 0;
    p->live_stage_bytes = 0;
    os_signal(p);
    os_unlock(p);
}

static void worker_loop(pause_preload *p)
{
    uint32_t local_gen = 0;
    unsigned next_slot = 0;

    for (;;) {
        os_lock(p);
        while (!p->quit) {
            if (p->req_active) {
                if (local_gen != p->req_gen) {
                    local_gen = p->req_gen;
                    next_slot = 0;
                }
                if (next_slot < PAUSE_PRELOAD_SLOTS)
                    break;
            }
            os_wait(p);
        }
        if (p->quit) {
            os_unlock(p);
            break;
        }

        /* Do not start the next decode until the main thread has released
         * the previous decoded buffer; keeps the staging peak at one image. */
        while (!p->quit && p->req_active && local_gen == p->req_gen &&
               p->stage_owned)
            os_wait(p);
        if (p->quit) {
            os_unlock(p);
            break;
        }
        if (!p->req_active || local_gen != p->req_gen) {
            os_unlock(p);
            continue;
        }

        const uint32_t gen = local_gen;
        const unsigned slot = next_slot;
        char name[PAUSE_PRELOAD_NAME_MAX];
        memcpy(name, p->slots[slot].name, sizeof name);
        name[sizeof name - 1u] = '\0';
        const uint32_t expected_w = p->slots[slot].width;
        const uint32_t expected_h = p->slots[slot].height;
        os_unlock(p);

        uint8_t *pixels = NULL;
        uint32_t width = 0, height = 0, bytes = 0;
        uint64_t decode_t0 = op_now(p);
        int ok = p->ops.decode(name, expected_w, expected_h,
                               &pixels, &width, &height, &bytes,
                               p->ops.user);
        uint64_t decode_dt = op_elapsed(p, decode_t0);
        if (!ok && pixels) {
            /* A failing decoder must not leak a partial buffer. */
            uint8_t *bad = pixels;
            uint32_t bad_bytes = bytes;
            pixels = NULL;
            p->ops.free_pixels(bad, bad_bytes, p->ops.user);
        }

        os_lock(p);
        p->stats.decode_calls++;
        p->stats.decode_us += decode_dt;
        if (p->quit || !p->req_active || p->req_gen != gen) {
            os_unlock(p);
            if (pixels) p->ops.free_pixels(pixels, bytes, p->ops.user);
            continue;
        }

        uint64_t expected_bytes64 = (uint64_t)expected_w * expected_h * 4u;
        int valid = ok && pixels && expected_w > 0 && expected_h > 0 &&
                    expected_bytes64 > 0 &&
                    expected_bytes64 <= PAUSE_PRELOAD_MAX_STAGE_BYTES &&
                    width == expected_w && height == expected_h &&
                    (uint64_t)bytes == expected_bytes64;
        if (!valid) {
            if (!ok)
                p->stats.decode_failures++;
            else
                p->stats.decode_rejected++;
            p->stats.failed_mask |= (1u << slot);
            p->failed_mask |= (1u << slot);
            p->stats.failed_slots++;
            p->stats.attempted_mask |= (1u << slot);
            p->attempted_mask |= (1u << slot);
            os_unlock(p);
            if (pixels) p->ops.free_pixels(pixels, bytes, p->ops.user);
            next_slot++;
            continue;
        }

        p->stage_pixels = pixels;
        p->stage_bytes = bytes;
        p->stage_slot = slot;
        p->stage_w = width;
        p->stage_h = height;
        p->live_stage_bytes = bytes;
        if (bytes > p->stats.peak_stage_bytes)
            p->stats.peak_stage_bytes = bytes;
        p->handoff_ready = 1;
        p->stage_owned = 1;
        p->attempted_mask |= (1u << slot);
        p->stats.attempted_mask |= (1u << slot);
        p->stats.decode_bytes += bytes;
        os_signal(p);

        while (!p->quit && p->req_active && p->req_gen == gen &&
               p->stage_owned)
            os_wait(p);
        int advance = !p->quit && p->req_active && p->req_gen == gen &&
                      !p->stage_owned;
        os_unlock(p);
        if (advance)
            next_slot++;
    }
}

#if defined(__vita__)
static int worker_entry(SceSize args, void *argp)
{
    pause_preload *p = NULL;
    if (args >= sizeof p && argp)
        memcpy(&p, argp, sizeof p);
    if (p) worker_loop(p);
    return 0;
}
#else
static void *worker_entry(void *arg)
{
    pause_preload *p = (pause_preload *)arg;
    if (p) worker_loop(p);
    return NULL;
}
#endif

static int thread_start(pause_preload *p)
{
#if defined(__vita__)
    SceUID id = sceKernelCreateThread("OpenRecetPausePre", worker_entry,
                                      PAUSE_PRELOAD_VITA_PRIORITY,
                                      PAUSE_PRELOAD_VITA_STACK, 0,
                                      SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (id < 0) return 0;
    if (sceKernelStartThread(id, sizeof p, &p) < 0) {
        (void)sceKernelDeleteThread(id);
        return 0;
    }
    p->thread_id = id;
    return 1;
#else
    if (pthread_create(&p->thread, NULL, worker_entry, p) != 0) return 0;
    return 1;
#endif
}

static void thread_join(pause_preload *p)
{
#if defined(__vita__)
    if (p->thread_id >= 0) {
        (void)sceKernelWaitThreadEnd(p->thread_id, NULL, NULL);
        (void)sceKernelDeleteThread(p->thread_id);
        p->thread_id = -1;
    }
#else
    (void)pthread_join(p->thread, NULL);
#endif
}

pause_preload *pause_preload_create(const pause_preload_ops *ops)
{
    if (!ops) return NULL;
    pause_preload *p = (pause_preload *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->ops = *ops;
    p->stage_slot = 0;
    stats_init(&p->stats);
    p->thread_create_failed = 0;
#if defined(__vita__)
    p->mutex_id = sceKernelCreateMutex("OpenRecetPausePreM", 0, 0, NULL);
    p->cond_id = p->mutex_id >= 0
        ? sceKernelCreateCond("OpenRecetPausePreC", 0, p->mutex_id, NULL) : -1;
    p->thread_id = -1;
    if (p->mutex_id < 0 || p->cond_id < 0) {
        if (p->cond_id >= 0) (void)sceKernelDeleteCond(p->cond_id);
        if (p->mutex_id >= 0) (void)sceKernelDeleteMutex(p->mutex_id);
        free(p);
        return NULL;
    }
#else
    if (pthread_mutex_init(&p->mutex, NULL) != 0) {
        free(p);
        return NULL;
    }
    if (pthread_cond_init(&p->cond, NULL) != 0) {
        (void)pthread_mutex_destroy(&p->mutex);
        free(p);
        return NULL;
    }
#endif
    p->os_ready = 1;
    return p;
}

static int ops_valid(const pause_preload *p)
{
    return p && p->ops.info && p->ops.decode && p->ops.free_pixels &&
           p->ops.gpu_begin && p->ops.gpu_copy && p->ops.gpu_finish &&
           p->ops.gpu_abort;
}

int pause_preload_start(pause_preload *p, int variant)
{
    if (!p || !p->os_ready || !ops_valid(p)) return 0;

    pause_preload_slot slots[PAUSE_PRELOAD_SLOTS];
    memset(slots, 0, sizeof slots);
    for (unsigned i = 0; i < PAUSE_PRELOAD_SLOTS; ++i) {
        if (!p->ops.info(i, slots[i].name, sizeof slots[i].name,
                         &slots[i].width, &slots[i].height, p->ops.user))
            return 0;
        if (!slots[i].name[0] || slots[i].width == 0 || slots[i].height == 0)
            return 0;
        if ((uint64_t)slots[i].width * slots[i].height * 4u >
            PAUSE_PRELOAD_MAX_STAGE_BYTES)
            return 0;
        slots[i].name[sizeof slots[i].name - 1u] = '\0';
    }

    os_lock(p);
    if (p->req_active || p->uploading || p->handoff_ready || p->stage_owned ||
        p->stage_pixels) {
        os_unlock(p);
        return 0;
    }
    if (p->thread_create_failed) {
        p->stats.start_failures++;
        os_unlock(p);
        return 0;
    }
    memcpy(p->slots, slots, sizeof slots);
    p->variant = variant;
    p->req_gen++;
    if (p->req_gen == 0) p->req_gen = 1;
    p->req_active = 1;
    p->attempted_mask = 0;
    p->failed_mask = 0;
    p->done_mask = 0;
    p->stats.attempted_mask = 0;
    p->stats.failed_mask = 0;
    p->stats.done_mask = 0;
    p->stats.request_gen = p->req_gen;
    p->stats.request_active = 1;
    p->stats.start_requests++;
    const int create_thread = !p->thread_started;
    if (create_thread) p->thread_started = 1;
    os_signal(p);
    os_unlock(p);

    if (create_thread) {
        if (!thread_start(p)) {
            os_lock(p);
            p->thread_started = 0;
            p->thread_create_failed = 1;
            p->req_active = 0;
            p->stats.request_active = 0;
            p->stats.start_failures++;
            os_unlock(p);
            return 0;
        }
    }
    return 1;
}

int pause_preload_poll(pause_preload *p, uint32_t max_copy_bytes)
{
    if (!p || !p->os_ready || !ops_valid(p)) return 0;
    const uint64_t poll_t0 = op_now(p);
    int completed_slot = 0;

    os_lock(p);
    p->stats.poll_calls++;
    if (!p->req_active) {
        complete_locked(p); /* defensive no-op when already inactive */
        p->stats.request_active = 0;
        os_unlock(p);
        return 0;
    }

    if (!p->uploading) {
        if (!p->handoff_ready) {
            complete_locked(p);
            p->stats.request_active = p->req_active ? 1u : 0u;
            os_unlock(p);
            return 0;
        }
        p->handoff_ready = 0;
        p->uploading = 1;
        p->up_phase = 0;
        p->up_slot = p->stage_slot;
        p->up_w = p->stage_w;
        p->up_h = p->stage_h;
        p->up_row = 0;
        p->up_bytes = p->stage_bytes;
        p->up_pixels = p->stage_pixels;
    }
    p->stats.poll_busy_calls++;
    os_unlock(p);

    const unsigned slot = p->up_slot;
    const uint32_t width = p->up_w;
    const uint32_t height = p->up_h;
    const uint32_t row_bytes = width * 4u;

    if (p->up_phase == 0) {
        uint64_t t0 = op_now(p);
        int ok = p->ops.gpu_begin(slot, width, height, p->ops.user);
        uint64_t dt = op_elapsed(p, t0);
        os_lock(p);
        p->stats.begin_calls++;
        p->stats.begin_us += dt;
        if (ok) {
            p->up_phase = 1;
        } else {
            p->stats.begin_failures++;
            p->stats.failed_slots++;
            p->stats.failed_mask |= (1u << slot);
            p->failed_mask |= (1u << slot);
        }
        os_unlock(p);
        if (!ok) {
            release_stage_main(p, p->up_pixels, p->up_bytes);
            p->uploading = 0;
            p->up_phase = 0;
            p->up_pixels = NULL;
            completed_slot = 1;
        }
    } else if (p->up_phase == 1) {
        uint32_t rows = row_bytes ? max_copy_bytes / row_bytes : 0;
        if (rows == 0) rows = 1;
        if (rows > height - p->up_row) rows = height - p->up_row;
        const uint8_t *src = p->up_pixels + (size_t)p->up_row * row_bytes;
        const uint32_t row = p->up_row;
        uint64_t t0 = op_now(p);
        int ok = p->ops.gpu_copy(slot, row, src, rows, p->ops.user);
        uint64_t dt = op_elapsed(p, t0);
        os_lock(p);
        p->stats.copy_calls++;
        p->stats.copy_us += dt;
        if (ok) {
            p->up_row += rows;
            p->stats.bytes_copied += rows * row_bytes;
            if (p->up_row >= height) p->up_phase = 2;
        } else {
            p->stats.copy_failures++;
            p->stats.failed_slots++;
            p->stats.failed_mask |= (1u << slot);
            p->failed_mask |= (1u << slot);
        }
        os_unlock(p);
        if (!ok) {
            p->ops.gpu_abort(slot, p->ops.user);
            os_lock(p);
            p->stats.gpu_aborts++;
            os_unlock(p);
            release_stage_main(p, p->up_pixels, p->up_bytes);
            p->uploading = 0;
            p->up_phase = 0;
            p->up_pixels = NULL;
            completed_slot = 1;
        }
    } else {
        uint64_t t0 = op_now(p);
        int ok = p->ops.gpu_finish(slot, width, height, p->ops.user);
        uint64_t dt = op_elapsed(p, t0);
        if (!ok)
            p->ops.gpu_abort(slot, p->ops.user);
        os_lock(p);
        p->stats.finish_calls++;
        p->stats.finish_us += dt;
        if (ok) {
            p->stats.done_slots++;
            p->stats.done_mask |= (1u << slot);
            p->done_mask |= (1u << slot);
        } else {
            p->stats.finish_failures++;
            p->stats.failed_slots++;
            p->stats.failed_mask |= (1u << slot);
            p->failed_mask |= (1u << slot);
        }
        if (!ok) p->stats.gpu_aborts++;
        os_unlock(p);
        release_stage_main(p, p->up_pixels, p->up_bytes);
        p->uploading = 0;
        p->up_phase = 0;
        p->up_pixels = NULL;
        completed_slot = 1;
    }

    os_lock(p);
    complete_locked(p);
    p->stats.request_active = p->req_active ? 1u : 0u;
    p->stats.live_stage_bytes = p->live_stage_bytes;
    os_unlock(p);

    if (p->ops.now_us) {
        uint64_t poll_dt = op_elapsed(p, poll_t0);
        os_lock(p);
        if (poll_dt > p->stats.max_poll_us) p->stats.max_poll_us = poll_dt;
        os_unlock(p);
    }
    return completed_slot;
}

void pause_preload_cancel(pause_preload *p)
{
    if (!p || !p->os_ready) return;
    uint8_t *pixels = NULL;
    uint32_t bytes = 0;
    int had_upload = 0;
    unsigned slot = 0;

    os_lock(p);
    if (p->req_active || p->handoff_ready || p->stage_owned ||
        p->stage_pixels || p->uploading) {
        p->stats.cancelled_requests++;
        p->req_gen++;
        if (p->req_gen == 0) p->req_gen = 1;
    }
    p->req_active = 0;
    pixels = p->stage_pixels;
    bytes = p->stage_bytes;
    had_upload = p->uploading;
    slot = p->up_slot;
    p->stage_pixels = NULL;
    p->stage_bytes = 0;
    p->stage_slot = 0;
    p->stage_w = 0;
    p->stage_h = 0;
    p->handoff_ready = 0;
    p->stage_owned = 0;
    p->live_stage_bytes = 0;
    p->uploading = 0;
    p->up_phase = 0;
    p->up_pixels = NULL;
    p->stats.request_gen = p->req_gen;
    p->stats.request_active = 0;
    p->stats.live_stage_bytes = 0;
    os_signal(p);
    os_unlock(p);

    if (had_upload && p->ops.gpu_abort)
        p->ops.gpu_abort(slot, p->ops.user);
    if (had_upload) {
        os_lock(p);
        p->stats.gpu_aborts++;
        os_unlock(p);
    }
    if (pixels && p->ops.free_pixels)
        p->ops.free_pixels(pixels, bytes, p->ops.user);
}

void pause_preload_shutdown(pause_preload *p)
{
    if (!p || !p->os_ready) return;
    pause_preload_cancel(p);
    os_lock(p);
    p->quit = 1;
    os_signal(p);
    int started = p->thread_started;
    p->thread_started = 0;
    os_unlock(p);
    if (started)
        thread_join(p);
}

void pause_preload_get_stats(const pause_preload *p_const,
                             pause_preload_stats *out)
{
    if (!out) return;
    stats_init(out);
    if (!p_const) return;
    pause_preload *p = (pause_preload *)p_const;
    if (!p->os_ready) return;
    os_lock(p);
    complete_locked(p);
    p->stats.request_active = p->req_active ? 1u : 0u;
    p->stats.live_stage_bytes = p->live_stage_bytes;
    *out = p->stats;
    out->done_mask = p->done_mask;
    out->failed_mask = p->failed_mask;
    out->attempted_mask = p->attempted_mask;
    out->request_gen = p->req_gen;
    os_unlock(p);
}

int pause_preload_request_active(const pause_preload *p_const)
{
    if (!p_const) return 0;
    pause_preload *p = (pause_preload *)p_const;
    if (!p->os_ready) return 0;
    os_lock(p);
    complete_locked(p);
    int active = p->req_active;
    os_unlock(p);
    return active;
}

void pause_preload_destroy(pause_preload *p)
{
    if (!p) return;
    if (p->os_ready)
        pause_preload_shutdown(p);
#if defined(__vita__)
    if (p->os_ready) {
        if (p->cond_id >= 0) (void)sceKernelDeleteCond(p->cond_id);
        if (p->mutex_id >= 0) (void)sceKernelDeleteMutex(p->mutex_id);
    }
#else
    if (p->os_ready) {
        (void)pthread_cond_destroy(&p->cond);
        (void)pthread_mutex_destroy(&p->mutex);
    }
#endif
    free(p);
}
