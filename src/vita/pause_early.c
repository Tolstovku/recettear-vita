/* pause_early.c - see pause_early.h.  Host-testable with pthreads. */
#include "pause_early.h"

#include <stdlib.h>
#include <string.h>

#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
/* Below the main thread (160) and the music and sound threads (180); just
 * above the filename voice loader (191). */
#define PAUSE_EARLY_PRIORITY 190
#define PAUSE_EARLY_STACK (128u * 1024u)
#else
#include <pthread.h>
#endif

enum {
    S_EMPTY,    /* main: no texture yet                        */
    S_PENDING,  /* shared: texture exists, waiting to be taken */
    S_WORKER,   /* worker owns the texture                     */
    S_MAIN,     /* main owns the texture (drain)               */
    S_FILLED,   /* main: ready to publish                      */
    S_BAD,      /* main: fill failed, must be aborted          */
    S_DONE,
    S_FAILED
};

struct pause_early {
    pause_early_ops ops;
#if defined(__vita__)
    SceUID mutex, cond, thread;
#else
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    pthread_t thread;
#endif
    /* Everything below is protected by the mutex. */
    uint8_t state[PAUSE_EARLY_SLOTS];
    int hold, quit;
    pause_early_stats stats;
};

#if defined(__vita__)
static void lock(pause_early *p)   { (void)sceKernelLockMutex(p->mutex, 1, NULL); }
static void unlock(pause_early *p) { (void)sceKernelUnlockMutex(p->mutex, 1); }
static void wake(pause_early *p)   { (void)sceKernelSignalCondAll(p->cond); }
static void sleep_on(pause_early *p) { (void)sceKernelWaitCond(p->cond, NULL); }
#else
static void lock(pause_early *p)   { (void)pthread_mutex_lock(&p->mutex); }
static void unlock(pause_early *p) { (void)pthread_mutex_unlock(&p->mutex); }
static void wake(pause_early *p)   { (void)pthread_cond_broadcast(&p->cond); }
static void sleep_on(pause_early *p) { (void)pthread_cond_wait(&p->cond, &p->mutex); }
#endif

static uint64_t now(const pause_early *p)
{
    return p->ops.now_us ? p->ops.now_us(p->ops.user) : 0;
}

/* Caller holds the lock. */
static int first_in(const pause_early *p, int state)
{
    for (unsigned i = 0; i < PAUSE_EARLY_SLOTS; ++i)
        if (p->state[i] == state) return (int)i;
    return -1;
}

static int last_in(const pause_early *p, int state)
{
    for (unsigned i = PAUSE_EARLY_SLOTS; i-- > 0;)
        if (p->state[i] == state) return (int)i;
    return -1;
}

static int settled(const pause_early *p)
{
    for (unsigned i = 0; i < PAUSE_EARLY_SLOTS; ++i)
        if (p->state[i] != S_DONE && p->state[i] != S_FAILED) return 0;
    return 1;
}

static void worker_loop(pause_early *p)
{
    lock(p);
    for (;;) {
        int slot = -1;
        while (!p->quit && (p->hold || (slot = first_in(p, S_PENDING)) < 0))
            sleep_on(p);
        if (p->quit) break;
        p->state[slot] = S_WORKER;
        unlock(p);

        const uint64_t t0 = now(p);
        const int ok = p->ops.fill((unsigned)slot, p->ops.user);
        const uint64_t dt = now(p) - t0;
        /* The pixel writes must be visible before the slot changes hands. */
        __sync_synchronize();

        lock(p);
        p->stats.worker_fills++;
        p->stats.worker_fill_us += dt;
        p->state[slot] = ok ? S_FILLED : S_BAD;
        wake(p);
    }
    unlock(p);
}

#if defined(__vita__)
static int worker_entry(SceSize args, void *argp)
{
    pause_early *p = NULL;
    if (args >= sizeof p && argp) memcpy(&p, argp, sizeof p);
    if (p) worker_loop(p);
    return 0;
}
#else
static void *worker_entry(void *arg)
{
    worker_loop((pause_early *)arg);
    return NULL;
}
#endif

static int os_create(pause_early *p)
{
#if defined(__vita__)
    p->mutex = sceKernelCreateMutex("OpenRecetPauseM", 0, 0, NULL);
    if (p->mutex < 0) return 0;
    p->cond = sceKernelCreateCond("OpenRecetPauseC", 0, p->mutex, NULL);
    if (p->cond >= 0) {
        p->thread = sceKernelCreateThread("OpenRecetPause", worker_entry,
                                          PAUSE_EARLY_PRIORITY, PAUSE_EARLY_STACK,
                                          0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
        if (p->thread >= 0) {
            if (sceKernelStartThread(p->thread, sizeof p, &p) >= 0) return 1;
            (void)sceKernelDeleteThread(p->thread);
        }
        (void)sceKernelDeleteCond(p->cond);
    }
    (void)sceKernelDeleteMutex(p->mutex);
    return 0;
#else
    if (pthread_mutex_init(&p->mutex, NULL) != 0) return 0;
    if (pthread_cond_init(&p->cond, NULL) == 0) {
        if (pthread_create(&p->thread, NULL, worker_entry, p) == 0) return 1;
        (void)pthread_cond_destroy(&p->cond);
    }
    (void)pthread_mutex_destroy(&p->mutex);
    return 0;
#endif
}

static void os_join(pause_early *p)
{
#if defined(__vita__)
    (void)sceKernelWaitThreadEnd(p->thread, NULL, NULL);
    (void)sceKernelDeleteThread(p->thread);
    (void)sceKernelDeleteCond(p->cond);
    (void)sceKernelDeleteMutex(p->mutex);
#else
    (void)pthread_join(p->thread, NULL);
    (void)pthread_cond_destroy(&p->cond);
    (void)pthread_mutex_destroy(&p->mutex);
#endif
}

pause_early *pause_early_create(const pause_early_ops *ops)
{
    if (!ops || !ops->begin || !ops->fill || !ops->publish || !ops->abort)
        return NULL;
    pause_early *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->ops = *ops;
    if (!os_create(p)) {
        free(p);
        return NULL;
    }
    return p;
}

static void set_state(pause_early *p, int slot, int state)
{
    lock(p);
    p->state[slot] = (uint8_t)state;
    if (state == S_DONE) p->stats.done_mask |= 1u << slot;
    if (state == S_FAILED) p->stats.failed_mask |= 1u << slot;
    wake(p);
    unlock(p);
}

/* Main.  Publish or release everything that is finished.  Neither state is
 * ever touched by the worker, so the callbacks run without the lock. */
static void collect(pause_early *p)
{
    for (;;) {
        lock(p);
        int slot = first_in(p, S_FILLED);
        const int filled = slot >= 0;
        if (!filled) slot = first_in(p, S_BAD);
        unlock(p);
        if (slot < 0) return;
        if (filled && p->ops.publish((unsigned)slot, p->ops.user)) {
            set_state(p, slot, S_DONE);
        } else {
            p->ops.abort((unsigned)slot, p->ops.user);
            set_state(p, slot, S_FAILED);
        }
    }
}

/* Main.  Create the texture for one empty slot.  Returns 0 when none is left. */
static int begin_one(pause_early *p)
{
    lock(p);
    const int slot = first_in(p, S_EMPTY);
    unlock(p);
    if (slot < 0) return 0;
    const uint64_t t0 = now(p);
    const int ok = p->ops.begin((unsigned)slot, p->ops.user);
    const uint64_t dt = now(p) - t0;
    lock(p);
    p->stats.begin_calls++;
    p->stats.begin_us += dt;
    unlock(p);
    set_state(p, slot, ok ? S_PENDING : S_FAILED);
    return 1;
}

int pause_early_poll(pause_early *p, int may_begin, int hold)
{
    if (!p) return 1;
    const uint64_t t0 = now(p);
    lock(p);
    if (p->hold != (hold != 0)) {
        p->hold = hold != 0;
        wake(p);
    }
    unlock(p);
    collect(p);
    if (may_begin) (void)begin_one(p);
    const uint64_t dt = now(p) - t0;
    lock(p);
    const int done = settled(p);
    p->stats.polls++;
    if (dt > p->stats.max_poll_us) p->stats.max_poll_us = (uint32_t)dt;
    unlock(p);
    return done;
}

void pause_early_drain(pause_early *p)
{
    if (!p) return;
    const uint64_t t0 = now(p);
    lock(p);
    if (settled(p)) {
        unlock(p);
        return;
    }
    p->stats.drains++;
    const int held = p->hold;
    p->hold = 0;
    wake(p);
    unlock(p);

    while (begin_one(p)) { }
    for (;;) {
        collect(p);
        lock(p);
        const int slot = last_in(p, S_PENDING);
        if (slot < 0) {
            /* Nothing left to take: wait for the worker's last image. */
            while (first_in(p, S_WORKER) >= 0 && first_in(p, S_FILLED) < 0 &&
                   first_in(p, S_BAD) < 0) {
                p->stats.drain_waits++;
                sleep_on(p);
            }
            const int done = settled(p);
            unlock(p);
            if (done) break;
            continue;
        }
        p->state[slot] = S_MAIN;
        unlock(p);
        const uint64_t f0 = now(p);
        const int ok = p->ops.fill((unsigned)slot, p->ops.user);
        const uint64_t dt = now(p) - f0;
        lock(p);
        p->stats.main_fills++;
        p->stats.main_fill_us += dt;
        unlock(p);
        set_state(p, slot, ok ? S_FILLED : S_BAD);
    }

    lock(p);
    p->hold = held;
    p->stats.drain_us += (uint32_t)(now(p) - t0);
    unlock(p);
}

void pause_early_get_stats(pause_early *p, pause_early_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!p) return;
    lock(p);
    *out = p->stats;
    unlock(p);
}

void pause_early_destroy(pause_early *p, pause_early_stats *final_stats)
{
    if (final_stats) memset(final_stats, 0, sizeof *final_stats);
    if (!p) return;
    lock(p);
    p->quit = 1;
    wake(p);
    unlock(p);
    os_join(p);
    /* The worker is gone, so no texture can still be written. */
    for (unsigned i = 0; i < PAUSE_EARLY_SLOTS; ++i)
        if (p->state[i] == S_PENDING || p->state[i] == S_FILLED || p->state[i] == S_BAD)
            p->ops.abort(i, p->ops.user);
    if (final_stats) *final_stats = p->stats;
    free(p);
}
