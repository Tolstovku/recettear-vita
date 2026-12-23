/*
 * async_log.h — VITA_ASYNC_LOG: bounded in-memory queue and
 * low-priority writer thread for startup.jsonl events and shared_profile
 * binary blocks.  See async_log.c for the concurrency contract.
 *
 * Compiled only when VITA_ASYNC_LOG is defined (CMake -DVITA_ASYNC_LOG=ON).
 * Nothing here is referenced by the default build.
 */
#ifndef OPENRECET_VITA_ASYNC_LOG_H
#define OPENRECET_VITA_ASYNC_LOG_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef VITA_ASYNC_LOG

/* Bounded memory: ring text queue, formatting staging area and slot count.
 * Lines are stored in the ring with their trailing '\n' and written in FIFO
 * order.  The writer drains complete queued lines in bounded batches (one
 * flush per batch) and normal durable events reuse one append handle while
 * still waiting for every earlier queued byte and flushing before returning.
 * A line longer than ASYNC_LOG_LINE_MAX (or with less than the full line free
 * in the ring) falls back to a synchronous in-order write after all queued
 * events have drained. */
#define ASYNC_LOG_QUEUE_BYTES 65536u
#define ASYNC_LOG_LINE_MAX    32768u
#define ASYNC_LOG_MAX_BLOCKS  2u
#define ASYNC_LOG_BATCH_LINES 32u
#define ASYNC_LOG_BATCH_BYTES 8192u

/* Writer thread stack: no line is copied to the writer stack (it writes the
 * ring / caller block buffers in chunks); 64 KiB covers newlib stdio and
 * leaves margin over the largest known 8 KiB sim_cost line. */
#define ASYNC_LOG_THREAD_STACK 65536

/* Initialise the writer for `path` (startup.jsonl).  sync_startup != 0
 * keeps every event synchronous until async_log_enable_async() is called.
 * Returns 1 if the background thread is running, 0 if it could not be
 * created (direct synchronous writes are still used). */
int async_log_init(const char *path, int sync_startup);
void async_log_enable_async(void);

/* Queue one formatted line (format result + '\n'). */
void async_log_vprintf(const char *format, va_list ap);
void async_log_printf(const char *format, ...);

/* Durable event: all earlier queued text is flushed first, then this line is
 * written+closed synchronously on the calling thread. */
void async_log_vprintf_sync(const char *format, va_list ap);
void async_log_printf_sync(const char *format, ...);

/* Drain text events and shared_profile blocks (wait until flushed). */
void async_log_sync(void);

/* Drain, join the writer thread and close all handles.  Idempotent.  Any
 * later event is written synchronously directly to the saved path. */
void async_log_shutdown(void);

/* Shared-profile block writer (caller owns the two slot buffers).
 * Submits a block to the same writer thread; returns 1 when accepted, 0 if
 * the writer is unavailable (caller must write it synchronously). */
int async_log_block_submit(const char *path,
                           const void *header, size_t header_size,
                           const void *body, size_t body_size,
                           unsigned slot);
int async_log_block_busy(unsigned slot);
void async_log_block_wait(unsigned slot);
unsigned async_log_profile_failures(void);

#ifdef ASYNC_LOG_HOST
/* Host-test fault/slow-I/O injection hooks; unused in production. */
typedef struct async_log_host_hooks {
    void (*before_text_write)(size_t len);
    void (*before_profile_write)(size_t len);
    int (*fail_open)(const char *path, int is_profile);
    int (*fail_write)(const char *path, size_t len, int is_profile);
    int (*fail_flush)(const char *path, int is_profile);
    int (*fail_thread_start)(void);
} async_log_host_hooks;
void async_log_set_host_hooks(const async_log_host_hooks *hooks);

typedef struct async_log_host_stats {
    unsigned long long text_opens;
    unsigned long long text_closes;
    unsigned long long text_writes;
    unsigned long long text_flushes;
    unsigned long long text_batches;
    unsigned long long text_lines;
    unsigned long long sync_opens;
    unsigned long long sync_closes;
    unsigned long long sync_writes;
    unsigned long long sync_flushes;
    unsigned long long sync_fallbacks;
} async_log_host_stats;
void async_log_get_host_stats(async_log_host_stats *out);
void async_log_reset_host_stats(void);
#endif

#endif /* VITA_ASYNC_LOG */
#endif /* OPENRECET_VITA_ASYNC_LOG_H */
