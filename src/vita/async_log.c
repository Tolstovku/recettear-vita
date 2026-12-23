/*
 * async_log.c — see async_log.h.
 *
 * Concurrency and ordering contract:
 *   - The main thread formats a line into a bounded BSS staging buffer,
 *     copies it into a bounded byte ring under one mutex and signals the
 *     writer.  It never touches a FILE object on the normal path.
 *   - One background writer thread (lowest user priority, any user core)
 *     drains the
 *     ring FIFO.  It writes complete lines with fwrite/fflush, never
 *     interleaves lines and never calls GXM/vita2d.
 *   - A synchronous event waits until every earlier queued byte has been
 *     written and flushed, then opens/appends/vfprintf/closes the path on
 *     the calling thread exactly like the stock boot_event().  A synchronous
 *     call therefore cannot overtake or be overtaken by queued text.
 *   - Queue-full / overlong-line fallback uses that same synchronous path
 *     after draining, so nothing is dropped or reordered.  If the writer
 *     thread could not start, all events use the synchronous path.
 *   - Shared_profile blocks are handed to the same writer thread as a
 *     separate small FIFO of descriptors pointing at the caller's double
 *     buffer; the writer opens/appends/closes shared_profile.bin per block
 *     (same append semantics/file bytes as stock).  The caller waits for a
 *     slot only when it needs to reuse it.
 */
#include "async_log.h"

#ifdef VITA_ASYNC_LOG

#include <stdio.h>
#include <string.h>

#ifdef ASYNC_LOG_HOST
#include <pthread.h>
#else
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

#define ASYNC_LOG_PATH_MAX 512u
#define ASYNC_LOG_JOB_QUEUE 4u

/* User priorities run from 64 (most urgent) to 191 (least); the main thread
 * default is 160. A log writer must never preempt it, so use the lowest. The
 * alternative is the same level in the relative form (default + 31). */
#define ASYNC_LOG_VITA_PRIORITY     191
#define ASYNC_LOG_VITA_PRIORITY_ALT 0x1000011F
_Static_assert(ASYNC_LOG_VITA_PRIORITY > 160 && ASYNC_LOG_VITA_PRIORITY <= 191,
               "log writer must run below the main thread");

struct async_block_job {
    const char *path;
    const void *header;
    size_t header_size;
    const void *body;
    size_t body_size;
    unsigned slot;
};

/* Protected by the OS mutex below. */
static char g_ring[ASYNC_LOG_QUEUE_BYTES];
static char g_stage[ASYNC_LOG_LINE_MAX];
static size_t g_head, g_tail, g_used;
static uint64_t g_enqueued_bytes, g_written_bytes, g_flushed_bytes;
static struct async_block_job g_jobs[ASYNC_LOG_JOB_QUEUE];
static unsigned g_job_head, g_job_tail, g_job_count;
static unsigned char g_block_busy[ASYNC_LOG_MAX_BLOCKS];
static unsigned g_profile_failures;
static int g_stop;
static int g_sync_mode;
static int g_initialized;
static int g_thread_started;
static int g_os_ready;
static char g_path[ASYNC_LOG_PATH_MAX];
static int g_have_path;

/* Writer-thread owned (touched only after the writer is started, closed
 * after join except in the synchronous path which runs with g_lock held
 * and no text write in flight). */
static FILE *g_text_fp;
/* Main-thread/durable append handle: only used while g_lock is held (or
 * before/after the writer thread exists), always flushed before return. */
static FILE *g_sync_fp;

#ifdef ASYNC_LOG_HOST
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_thread;
static const async_log_host_hooks *g_hooks;
static async_log_host_stats g_host_stats;
static void os_lock(void) { pthread_mutex_lock(&g_mutex); }
static void os_unlock(void) { pthread_mutex_unlock(&g_mutex); }
static void os_cond_wait(void) { pthread_cond_wait(&g_cond, &g_mutex); }
static void os_cond_broadcast(void) { pthread_cond_broadcast(&g_cond); }
static void *writer_entry(void *unused);
static int os_thread_start(void)
{
    if (g_hooks && g_hooks->fail_thread_start && g_hooks->fail_thread_start())
        return 0;
    if (pthread_create(&g_thread, NULL, writer_entry, NULL) != 0) return 0;
    return 1;
}
static void os_thread_join(void) { pthread_join(g_thread, NULL); }
static void os_setup(void) { g_os_ready = 1; }
#else
static SceUID g_mutex = -1;
static SceUID g_cond = -1;
static SceUID g_thread = -1;
static void os_lock(void) { (void)sceKernelLockMutex(g_mutex, 1, NULL); }
static void os_unlock(void) { (void)sceKernelUnlockMutex(g_mutex, 1); }
static void os_cond_wait(void) { (void)sceKernelWaitCond(g_cond, NULL); }
static void os_cond_broadcast(void) { (void)sceKernelSignalCondAll(g_cond); }
static int writer_entry(SceSize args, void *argp);
static int os_thread_start(void)
{
    static const int priorities[2] = {
        ASYNC_LOG_VITA_PRIORITY, ASYNC_LOG_VITA_PRIORITY_ALT
    };
    for (unsigned i = 0; i < 2; ++i) {
        g_thread = sceKernelCreateThread("OpenRecetAsyncLog", writer_entry,
                                         priorities[i],
                                         ASYNC_LOG_THREAD_STACK, 0,
                                         SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
        if (g_thread >= 0) break;
    }
    if (g_thread < 0) return 0;
    if (sceKernelStartThread(g_thread, 0, NULL) < 0) {
        (void)sceKernelDeleteThread(g_thread);
        g_thread = -1;
        return 0;
    }
    return 1;
}
static void os_thread_join(void)
{
    (void)sceKernelWaitThreadEnd(g_thread, NULL, NULL);
    (void)sceKernelDeleteThread(g_thread);
    g_thread = -1;
}
static void os_setup(void)
{
    if (g_os_ready) return;
    g_mutex = sceKernelCreateMutex("OpenRecetAsyncLogM", 0, 0, NULL);
    g_cond = sceKernelCreateCond("OpenRecetAsyncLogC", 0, g_mutex, NULL);
    /* Keep the primitives for process lifetime; only the thread is joined. */
    g_os_ready = (g_mutex >= 0 && g_cond >= 0);
}
#endif

/* ── I/O layer (host test hooks added only under ASYNC_LOG_HOST) ────── */

static FILE *io_text_open(void)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.text_opens++;
    if (g_hooks && g_hooks->fail_open && g_hooks->fail_open(g_path, 0))
        return NULL;
#endif
    return fopen(g_path, "a");
}

static int io_text_write(FILE *f, const char *data, size_t len)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.text_writes++;
    if (g_hooks && g_hooks->before_text_write)
        g_hooks->before_text_write(len);
    if (g_hooks && g_hooks->fail_write && g_hooks->fail_write(g_path, len, 0))
        return 0;
#endif
    return fwrite(data, 1, len, f) == len;
}

static int io_text_flush(FILE *f)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.text_flushes++;
    if (g_hooks && g_hooks->fail_flush && g_hooks->fail_flush(g_path, 0))
        return 0;
#endif
    return fflush(f) == 0;
}

static void io_text_close(FILE *f)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.text_closes++;
#endif
    fclose(f);
}

static int io_write_all(FILE *f, const void *data, size_t len)
{
    return len == 0 || fwrite(data, 1, len, f) == len;
}

static int io_block_write(const struct async_block_job *job)
{
#ifdef ASYNC_LOG_HOST
    if (g_hooks && g_hooks->fail_open && g_hooks->fail_open(job->path, 1))
        return 0;
    if (g_hooks && g_hooks->before_profile_write)
        g_hooks->before_profile_write(job->header_size + job->body_size);
    if (g_hooks && g_hooks->fail_write &&
        g_hooks->fail_write(job->path, job->header_size + job->body_size, 1))
        return 0;
#endif
    FILE *f = fopen(job->path, "ab");
    if (!f) return 0;
    int ok = io_write_all(f, job->header, job->header_size) &&
             io_write_all(f, job->body, job->body_size);
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* Durable/sync append I/O.  The persistent handle removes a per-event
 * open/close from ordinary durable events (scene transitions and the
 * benchmark window boundary) while every call still flushes before it
 * returns.  If the persistent handle cannot be opened, the original
 * one-shot open/append/close path is attempted once.  A write/flush failure
 * after the line was handed to stdio closes the handle and drops that line
 * (replaying it could duplicate a line already flushed by fclose). */
static FILE *io_sync_open(void)
{
    if (!g_have_path) return NULL;
#ifdef ASYNC_LOG_HOST
    g_host_stats.sync_opens++;
    if (g_hooks && g_hooks->fail_open && g_hooks->fail_open(g_path, 0))
        return NULL;
#endif
    return fopen(g_path, "a");
}

static int io_sync_flush(FILE *f)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.sync_flushes++;
    if (g_hooks && g_hooks->fail_flush && g_hooks->fail_flush(g_path, 0))
        return 0;
#endif
    return fflush(f) == 0;
}

static void io_sync_close(FILE *f)
{
#ifdef ASYNC_LOG_HOST
    g_host_stats.sync_closes++;
#endif
    fclose(f);
}

static void direct_write_locked(const char *format, va_list ap)
{
    if (!g_have_path) return;

    if (!g_sync_fp) g_sync_fp = io_sync_open();
    if (g_sync_fp) {
        va_list copy;
        va_copy(copy, ap);
        int wrote = vfprintf(g_sync_fp, format, copy);
        va_end(copy);
#ifdef ASYNC_LOG_HOST
        g_host_stats.sync_writes++;
#endif
        int ok = wrote >= 0 && fputc('\n', g_sync_fp) != EOF;
        if (ok && io_sync_flush(g_sync_fp))
            return;
        io_sync_close(g_sync_fp);
        g_sync_fp = NULL;
        return;
    }

    /* Stock one-shot fallback used when the persistent handle could not be
     * opened.  A failed open/write still drops the event like stock. */
#ifdef ASYNC_LOG_HOST
    g_host_stats.sync_fallbacks++;
#endif
    FILE *report = io_sync_open();
    if (!report) return;
    va_list copy;
    va_copy(copy, ap);
#ifdef ASYNC_LOG_HOST
    g_host_stats.sync_writes++;
#endif
    vfprintf(report, format, copy);
    va_end(copy);
    fputc('\n', report);
    io_sync_close(report);
}

/* ── writer thread ──────────────────────────────────────────────────── */

struct async_text_line {
    size_t start;
    size_t len;
};

/* Collect up to cap complete queued lines / ASYNC_LOG_BATCH_BYTES from the
 * ring in FIFO order.  Always returns at least one line when g_used > 0. */
static unsigned collect_text_batch_locked(struct async_text_line *out,
                                          unsigned cap, size_t *bytes_out,
                                          int *drained_out)
{
    unsigned n = 0;
    size_t total = 0;
    size_t pos = g_head;
    size_t left = g_used;
    while (n < cap && left > 0) {
        size_t len = 1;
        size_t p = pos;
        while (len <= left) {
            if (g_ring[p] == '\n') break;
            if (++p == ASYNC_LOG_QUEUE_BYTES) p = 0;
            ++len;
        }
        if (len > left) len = left; /* defensive: incomplete tail */
        if (n > 0 && total + len > ASYNC_LOG_BATCH_BYTES) break;
        out[n].start = pos;
        out[n].len = len;
        ++n;
        total += len;
        pos = (pos + len) % ASYNC_LOG_QUEUE_BYTES;
        left -= len;
        if (total >= ASYNC_LOG_BATCH_BYTES) break;
    }
    *bytes_out = total;
    *drained_out = (total == g_used) ? 1 : 0;
    return n;
}

/* Write one batch.  Lines are written in FIFO order while the handle stays
 * open; one flush covers the batch.  A failed line is dropped (like stock
 * fopen/fwrite failure) and the next line attempts a fresh open; a failed
 * flush closes the handle and consumes the batch without hanging waiters. */
static void write_text_lines(const struct async_text_line *lines, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        if (!g_text_fp) {
            g_text_fp = io_text_open();
            if (!g_text_fp) continue;
        }
        size_t start = lines[i].start;
        size_t len = lines[i].len;
        size_t first = ASYNC_LOG_QUEUE_BYTES - start;
        if (first > len) first = len;
        int ok = io_text_write(g_text_fp, g_ring + start, first);
        if (ok && len > first)
            ok = io_text_write(g_text_fp, g_ring, len - first);
        if (!ok) {
            io_text_close(g_text_fp);
            g_text_fp = NULL;
        }
    }
    if (g_text_fp && !io_text_flush(g_text_fp)) {
        io_text_close(g_text_fp);
        g_text_fp = NULL;
    }
}

static void writer_loop(void)
{
    struct async_text_line batch[ASYNC_LOG_BATCH_LINES];
    const unsigned batch_cap = ASYNC_LOG_BATCH_LINES;
    for (;;) {
        int task = 0; /* 1 = text, 2 = block */
        unsigned nlines = 0;
        size_t len = 0;
        int drained = 0;
        struct async_block_job job;
        memset(&job, 0, sizeof job);
        os_lock();
        for (;;) {
            if (g_used > 0) {
                task = 1;
                nlines = collect_text_batch_locked(batch, batch_cap,
                                                   &len, &drained);
                break;
            }
            if (g_job_count > 0) {
                task = 2;
                job = g_jobs[g_job_head];
                g_job_head = (g_job_head + 1u) % ASYNC_LOG_JOB_QUEUE;
                --g_job_count;
                break;
            }
            if (g_stop) {
                os_unlock();
                return;
            }
            os_cond_wait();
        }
        os_unlock();

        if (task == 1) {
            write_text_lines(batch, nlines);
            /* Nothing else was queued when the batch was taken: close, as
             * stock does after each line, so other readers see it complete.
             * Closed before the flushed counter moves, so a synchronous
             * caller never sees it change hands. */
            if (drained && g_text_fp) {
                io_text_close(g_text_fp);
                g_text_fp = NULL;
            }
            os_lock();
            g_head = (g_head + len) % ASYNC_LOG_QUEUE_BYTES;
            g_used -= len;
            g_written_bytes += len;
#ifdef ASYNC_LOG_HOST
            g_host_stats.text_batches++;
            g_host_stats.text_lines += nlines;
#endif
            /* Failed writes are consumed/dropped like stock fopen failure;
             * advancing the flushed counter keeps synchronous waiters and
             * shutdown from hanging. */
            g_flushed_bytes = g_written_bytes;
            os_cond_broadcast();
            os_unlock();
        } else {
            int ok = io_block_write(&job);
            os_lock();
            if (job.slot < ASYNC_LOG_MAX_BLOCKS)
                g_block_busy[job.slot] = 0;
            if (!ok) ++g_profile_failures;
            os_cond_broadcast();
            os_unlock();
        }
    }
}

#ifdef ASYNC_LOG_HOST
static void *writer_entry(void *unused)
{
    (void)unused;
    writer_loop();
    return NULL;
}
#else
static int writer_entry(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    writer_loop();
    return 0;
}
#endif

/* ── public API ─────────────────────────────────────────────────────── */

int async_log_init(const char *path, int sync_startup)
{
    if (g_initialized || g_thread_started || g_sync_fp || g_text_fp)
        async_log_shutdown();
    g_have_path = 0;
    if (path) {
        size_t n = strlen(path);
        if (n < sizeof g_path) {
            memcpy(g_path, path, n + 1u);
            g_have_path = 1;
        }
    }
    g_head = g_tail = g_used = 0;
    g_enqueued_bytes = g_written_bytes = g_flushed_bytes = 0;
    g_job_head = g_job_tail = g_job_count = 0;
    memset(g_block_busy, 0, sizeof g_block_busy);
    g_profile_failures = 0;
    g_stop = 0;
    g_sync_mode = sync_startup ? 1 : 0;
    g_initialized = 1;
    g_text_fp = NULL;
    g_sync_fp = NULL;
    os_setup();
#ifdef ASYNC_LOG_HOST
    g_thread_started = 0;
    g_thread_started = os_thread_start();
#else
    g_thread_started = g_os_ready ? os_thread_start() : 0;
#endif
    return g_thread_started;
}

void async_log_enable_async(void)
{
    if (!g_os_ready) return;
    os_lock();
    g_sync_mode = 0;
    os_unlock();
}

void async_log_vprintf_sync(const char *format, va_list ap)
{
    if (!g_initialized || !g_os_ready || !g_thread_started) {
        direct_write_locked(format, ap);
        return;
    }
    os_lock();
    while (g_flushed_bytes != g_enqueued_bytes)
        os_cond_wait();
    /* No text write is in flight and the lock keeps new events out.  Close
     * the long-lived append handle so the direct stock open/append/close
     * uses one handle and sees the same file end. */
    if (g_text_fp) {
        io_text_close(g_text_fp);
        g_text_fp = NULL;
    }
    direct_write_locked(format, ap);
    os_unlock();
}

void async_log_vprintf(const char *format, va_list ap)
{
    if (!g_initialized || !g_os_ready || !g_thread_started) {
        direct_write_locked(format, ap);
        return;
    }
    int sync;
    os_lock();
    sync = g_sync_mode || g_stop;
    os_unlock();
    if (sync) {
        async_log_vprintf_sync(format, ap);
        return;
    }

    va_list copy;
    va_copy(copy, ap);
    int needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0) {
        async_log_vprintf_sync(format, ap);
        return;
    }
    size_t text_len = (size_t)needed;
    size_t line_len = text_len + 1u; /* formatted line + '\n' */
    if (line_len > ASYNC_LOG_LINE_MAX || line_len > ASYNC_LOG_QUEUE_BYTES) {
        async_log_vprintf_sync(format, ap);
        return;
    }

    os_lock();
    if (g_sync_mode || g_stop ||
        g_used + line_len > ASYNC_LOG_QUEUE_BYTES) {
        os_unlock();
        async_log_vprintf_sync(format, ap);
        return;
    }
    va_copy(copy, ap);
    int n = vsnprintf(g_stage, sizeof g_stage, format, copy);
    va_end(copy);
    if (n < 0 || (size_t)n != text_len) {
        os_unlock();
        async_log_vprintf_sync(format, ap);
        return;
    }
    g_stage[text_len] = '\n';
    size_t pos = g_tail;
    size_t first = ASYNC_LOG_QUEUE_BYTES - pos;
    if (first > line_len) first = line_len;
    memcpy(g_ring + pos, g_stage, first);
    if (line_len > first)
        memcpy(g_ring, g_stage + first, line_len - first);
    g_tail = (pos + line_len) % ASYNC_LOG_QUEUE_BYTES;
    g_used += line_len;
    g_enqueued_bytes += line_len;
    os_cond_broadcast();
    os_unlock();
}

void async_log_printf(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    async_log_vprintf(format, ap);
    va_end(ap);
}

void async_log_printf_sync(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    async_log_vprintf_sync(format, ap);
    va_end(ap);
}

void async_log_sync(void)
{
    if (!g_initialized || !g_os_ready || !g_thread_started) return;
    os_lock();
    while (g_flushed_bytes != g_enqueued_bytes || g_job_count > 0 ||
           g_block_busy[0] || (ASYNC_LOG_MAX_BLOCKS > 1 && g_block_busy[1]))
        os_cond_wait();
    os_unlock();
}

void async_log_shutdown(void)
{
    if (!g_initialized && !g_thread_started && !g_sync_fp && !g_text_fp)
        return;
    if (g_thread_started) {
        os_lock();
        g_stop = 1;
        os_cond_broadcast();
        os_unlock();
        os_thread_join();
        g_thread_started = 0;
    }
    if (g_text_fp) {
        io_text_close(g_text_fp);
        g_text_fp = NULL;
    }
    if (g_sync_fp) {
        (void)io_sync_flush(g_sync_fp);
        io_sync_close(g_sync_fp);
        g_sync_fp = NULL;
    }
    if (g_os_ready) {
        os_lock();
        g_initialized = 0;
        g_stop = 0;
        g_sync_mode = 0;
        g_head = g_tail = g_used = 0;
        g_enqueued_bytes = g_written_bytes = g_flushed_bytes = 0;
        g_job_head = g_job_tail = g_job_count = 0;
        memset(g_block_busy, 0, sizeof g_block_busy);
        os_cond_broadcast();
        os_unlock();
    } else {
        g_initialized = 0;
    }
}

int async_log_block_submit(const char *path,
                           const void *header, size_t header_size,
                           const void *body, size_t body_size,
                           unsigned slot)
{
    if (!g_initialized || !g_os_ready || !g_thread_started || !path ||
        slot >= ASYNC_LOG_MAX_BLOCKS)
        return 0;
    os_lock();
    if (g_job_count >= ASYNC_LOG_JOB_QUEUE || g_block_busy[slot]) {
        os_unlock();
        return 0;
    }
    struct async_block_job *j = &g_jobs[g_job_tail];
    j->path = path;
    j->header = header;
    j->header_size = header_size;
    j->body = body;
    j->body_size = body_size;
    j->slot = slot;
    g_job_tail = (g_job_tail + 1u) % ASYNC_LOG_JOB_QUEUE;
    ++g_job_count;
    g_block_busy[slot] = 1;
    os_cond_broadcast();
    os_unlock();
    return 1;
}

int async_log_block_busy(unsigned slot)
{
    if (slot >= ASYNC_LOG_MAX_BLOCKS || !g_os_ready) return 0;
    os_lock();
    int busy = g_block_busy[slot] != 0;
    os_unlock();
    return busy;
}

void async_log_block_wait(unsigned slot)
{
    if (slot >= ASYNC_LOG_MAX_BLOCKS || !g_os_ready) return;
    os_lock();
    while (g_block_busy[slot]) os_cond_wait();
    os_unlock();
}

unsigned async_log_profile_failures(void)
{
    if (!g_os_ready) return g_profile_failures;
    os_lock();
    unsigned n = g_profile_failures;
    os_unlock();
    return n;
}

#ifdef ASYNC_LOG_HOST
void async_log_set_host_hooks(const async_log_host_hooks *hooks)
{
    g_hooks = hooks;
}
void async_log_get_host_stats(async_log_host_stats *out)
{
    if (out) *out = g_host_stats;
}
void async_log_reset_host_stats(void)
{
    memset(&g_host_stats, 0, sizeof g_host_stats);
}
#endif

#endif /* VITA_ASYNC_LOG */
