/*
 * shared_profile.c — see shared_profile.h.
 *
 * No per-frame file writes, no GPU waits initiated
 * here, bounded in-memory samples.  A flushed "block" is:
 *   [40-byte shared_profile_block_header][record_count * 192 bytes]
 * append-only, so one file can contain several blocks.
 */
#include "shared_profile.h"

#ifdef VITA_SHARED_PROFILE

#include <stdio.h>
#include <string.h>

#ifdef VITA_ASYNC_LOG
#include "async_log.h"
#endif

#ifdef SHARED_PROFILE_HOST
/* Host self-test supplies this. */
uint64_t shared_profile_host_clock(void);
static uint64_t prof_clock(void) { return shared_profile_host_clock(); }
#else
#include <psp2/kernel/processmgr.h>
static uint64_t prof_clock(void) { return (uint64_t)sceKernelGetProcessTimeWide(); }
#endif

#ifdef VITA_ASYNC_LOG
/* Double buffer: slot 0/1 alternate between filling on the main thread and
 * being written by async_log's writer thread. */
static shared_profile_record g_records[2][SHARED_PROFILE_CAPACITY];
static shared_profile_block_header g_block_headers[2];
static unsigned g_buf_index;
#define PROFILE_RECORDS (g_records[g_buf_index])
#else
static shared_profile_record g_records[SHARED_PROFILE_CAPACITY];
#define PROFILE_RECORDS g_records
#endif
static shared_profile_record g_pending;
static unsigned g_record_count;
static unsigned g_sequence;
static unsigned g_flush_failures;
static int g_open;
static int g_initialised;
static const char *g_path;
static char g_tag[20];
static int g_have_prev;
static uint64_t g_prev_start;

static uint64_t g_phase_start;
static uint64_t g_room_start;
static uint64_t g_room_accum;

static uint32_t g_cur_font_uploads;
static uint32_t g_cur_font_retired;
static uint32_t g_cur_surface_bytes;
static uint32_t g_cur_surface_pages;
static uint32_t g_cur_pool_free_min;
static uint32_t g_cur_ui_errors;
static uint32_t g_cur_gxm_failures;
static uint32_t g_cur_state_hash;
static uint32_t g_cur_wait_calls;
static uint64_t g_cur_wait_us;
static int g_flush_pending;

#ifdef VITA_ASYNC_LOG
static void profile_write_sync(const shared_profile_block_header *header,
                               const shared_profile_record *records,
                               unsigned count)
{
    FILE *f = fopen(g_path, "ab");
    if (!f) {
        g_flush_failures++;
        return;
    }
    if (fwrite(header, sizeof *header, 1, f) == 1)
        (void)fwrite(records, sizeof records[0], count, f);
    fclose(f);
}

/* Returns 1 when this flush blocked the main thread between two frame start
 * stamps (writer busy wait or synchronous fallback), 0 for a plain async
 * handoff.  Only a real main-thread gap sets SHARED_PROFILE_FLAG_FLUSH_GAP. */
static int profile_flush(void)
{
    if (!g_record_count || !g_path) return 0;
    unsigned slot = g_buf_index;
    unsigned other = slot ^ 1u;
    shared_profile_block_header *header = &g_block_headers[slot];
    memset(header, 0, sizeof *header);
    header->magic = SHARED_PROFILE_MAGIC;
    header->version = SHARED_PROFILE_VERSION;
    header->record_size = (uint32_t)sizeof(shared_profile_record);
    header->record_count = g_record_count;
    header->flags = 0;
    memcpy(header->tag, g_tag, sizeof header->tag);
    int blocked = 0;
    /* If the other slot is still being written, wait before switching the
     * fill pointer to it: never lose or overwrite a block. */
    if (async_log_block_busy(other)) {
        async_log_block_wait(other);
        blocked = 1;
    }
    unsigned count = g_record_count;
    g_record_count = 0;
    if (!async_log_block_submit(g_path, header, sizeof *header,
                                g_records[slot], sizeof g_records[slot][0] * count,
                                slot)) {
        profile_write_sync(header, g_records[slot], count);
        blocked = 1;
    } else {
        g_buf_index = other;
    }
    return blocked;
}
#else
static void profile_flush(void)
{
    if (!g_record_count || !g_path) return;
    FILE *f = fopen(g_path, "ab");
    if (!f) {
        /* A failed flush drops the block rather than growing the buffer
         * without bound.  Missing hardware samples then show up in the
         * host parser's frame-id gap report. */
        g_flush_failures++;
        g_record_count = 0;
        return;
    }
    shared_profile_block_header header;
    memset(&header, 0, sizeof header);
    header.magic = SHARED_PROFILE_MAGIC;
    header.version = SHARED_PROFILE_VERSION;
    header.record_size = (uint32_t)sizeof(shared_profile_record);
    header.record_count = g_record_count;
    header.flags = 0;
    memcpy(header.tag, g_tag, sizeof header.tag);
    if (fwrite(&header, sizeof header, 1, f) == 1)
        (void)fwrite(g_records, sizeof g_records[0], g_record_count, f);
    fclose(f);
    g_record_count = 0;
}
#endif

static int profile_push(shared_profile_record *r)
{
    int flushed = 0;
    r->seq = g_sequence++;
    if (g_record_count >= SHARED_PROFILE_CAPACITY) {
#ifdef VITA_ASYNC_LOG
        flushed = profile_flush();
#else
        profile_flush(); flushed = 1;
#endif
    }
    PROFILE_RECORDS[g_record_count++] = *r;
    if (g_record_count >= SHARED_PROFILE_CAPACITY) {
#ifdef VITA_ASYNC_LOG
        flushed = profile_flush();
#else
        profile_flush(); flushed = 1;
#endif
    }
    return flushed;
}

void shared_profile_init(const char *path, const char *tag_path)
{
    g_path = path;
    g_record_count = 0;
    g_sequence = 0;
    g_flush_failures = 0;
    g_open = 0;
    g_have_prev = 0;
    g_prev_start = 0;
    g_phase_start = g_room_start = g_room_accum = 0;
    g_cur_font_uploads = g_cur_font_retired = 0;
    g_cur_surface_bytes = g_cur_surface_pages = g_cur_pool_free_min = 0;
    g_cur_ui_errors = g_cur_gxm_failures = g_cur_state_hash = 0;
    g_cur_wait_calls = 0;
    g_cur_wait_us = 0;
    g_flush_pending = 0;
    g_initialised = 1;
#ifdef VITA_ASYNC_LOG
    g_buf_index = 0;
    memset(g_block_headers, 0, sizeof g_block_headers);
#endif
    memset(g_tag, 0, sizeof g_tag);
    memset(&g_pending, 0, sizeof g_pending);
    if (tag_path) {
        FILE *tag = fopen(tag_path, "r");
        if (tag) {
            size_t n = fread(g_tag, 1, sizeof g_tag - 1, tag);
            fclose(tag);
            while (n > 0 && (g_tag[n - 1] == '\n' || g_tag[n - 1] == '\r' ||
                             g_tag[n - 1] == ' '))
                g_tag[--n] = '\0';
        }
    }
    if (path) {
        /* A fresh process run replaces the previous run's file. */
        FILE *f = fopen(path, "wb");
        if (f) fclose(f);
    }
}

void shared_profile_font_upload(void) { g_cur_font_uploads++; }
void shared_profile_font_retire(void) { g_cur_font_retired++; }

void shared_profile_resources(uint32_t surface_bytes, uint32_t surface_pages)
{
    g_cur_surface_bytes = surface_bytes;
    g_cur_surface_pages = surface_pages;
}

void shared_profile_pool_sample(uint32_t pool_free)
{
    if (g_cur_pool_free_min == 0 || pool_free < g_cur_pool_free_min)
        g_cur_pool_free_min = pool_free;
}

void shared_profile_failures(uint32_t ui_errors, uint32_t gxm_failures)
{
    g_cur_ui_errors = ui_errors;
    g_cur_gxm_failures = gxm_failures;
}

void shared_profile_state_digest(uint32_t digest) { g_cur_state_hash = digest; }

void shared_profile_note_wait(uint64_t elapsed_us)
{
    if (!g_open) return;
    g_cur_wait_calls++;
    g_cur_wait_us += elapsed_us;
}

#ifndef SHARED_PROFILE_HOST
extern void __real_vita2d_wait_rendering_done(void);
/* The link wrapper (-Wl,--wrap=vita2d_wait_rendering_done) catches every
 * call in the image, including calls inside libvita2d / font_upload /
 * backdrop / quad, which a probe at the main.c call site cannot see. */
void __wrap_vita2d_wait_rendering_done(void)
{
    uint64_t t0 = prof_clock();
    __real_vita2d_wait_rendering_done();
    shared_profile_note_wait(prof_clock() - t0);
}
#endif

static uint32_t profile_classify(uint32_t scene, uint32_t map_type)
{
    uint32_t flags = 0;
    if (scene == 1) {                       /* SCENE_STATE_INGAME */
        flags |= SHARED_PROFILE_FLAG_INGAME;
        /* mapcol_maptype() is stage_palette->mode: 0 = HOUSE (the shop),
         * >=1 = DUNGEON.  The Merchant's Guild is scene 6, not scene 1,
         * so scene alone must never be used to name a workload. */
        if (map_type == 0) flags |= SHARED_PROFILE_FLAG_SHOP;
        else               flags |= SHARED_PROFILE_FLAG_DUNGEON;
    }
    return flags;
}

/* Copy the per-frame counters into the pending record.  Called once when
 * the record closes. */
static void profile_seal(void)
{
    g_pending.font_uploads = g_cur_font_uploads;
    g_pending.font_retired = g_cur_font_retired;
    g_pending.surface_bytes = g_cur_surface_bytes;
    g_pending.surface_pages = g_cur_surface_pages;
    g_pending.pool_free_min = g_cur_pool_free_min;
    g_pending.ui_errors = g_cur_ui_errors;
    g_pending.gxm_failures = g_cur_gxm_failures;
    g_pending.state_hash = g_cur_state_hash;
    g_pending.gpu_wait_calls = g_cur_wait_calls;
    g_pending.gpu_wait_total_us = g_cur_wait_us;
}

void shared_profile_frame_begin(uint32_t frame, uint32_t scene,
                                uint32_t map_type, uint32_t stage,
                                uint32_t sim_frame)
{
    if (!g_initialised) return;
    if (g_open) {
        /* The previous frame never reached frame_end (loop exit path).
         * Keep the partial sample, but never let it look complete. */
        g_pending.total_us = prof_clock() - g_pending.start_us;
        g_pending.flags |= SHARED_PROFILE_FLAG_MISSING;
        profile_seal();
        if (profile_push(&g_pending)) g_flush_pending = 1;
        g_open = 0;
    }
    memset(&g_pending, 0, sizeof g_pending);
    g_pending.frame = frame;
    g_pending.scene = scene;
    g_pending.map_type = map_type;
    g_pending.stage = stage;
    g_pending.sim_frame = sim_frame;
    g_pending.flags = profile_classify(scene, map_type);
    if (g_flush_pending) {
        g_pending.flags |= SHARED_PROFILE_FLAG_FLUSH_GAP;
        g_flush_pending = 0;
    }
    g_pending.start_us = prof_clock();
    g_pending.wall_us = g_have_prev ? (g_pending.start_us - g_prev_start) : 0;
    g_prev_start = g_pending.start_us;
    g_have_prev = 1;
    g_phase_start = g_pending.start_us;
    g_room_accum = 0;
    g_cur_font_uploads = g_cur_font_retired = 0;
    g_cur_surface_bytes = g_cur_surface_pages = g_cur_pool_free_min = 0;
    g_cur_ui_errors = g_cur_gxm_failures = g_cur_state_hash = 0;
    g_cur_wait_calls = 0;
    g_cur_wait_us = 0;
    g_open = 1;
}

void shared_profile_mark(int phase)
{
    if (!g_open) return;
    uint64_t now = prof_clock();
    uint64_t dt = now - g_phase_start;
    g_phase_start = now;
    switch (phase) {
    case SHARED_PROFILE_SIM:     g_pending.sim_us = dt; break;
    case SHARED_PROFILE_DRAW: {
        /* DT covers the whole drawing window; room_us was carved out by
         * room_begin/room_end, so draw_us = all other drawing. */
        uint64_t room = g_room_accum;
        g_pending.draw_us = dt > room ? dt - room : 0;
        g_room_accum = 0;
        break;
    }
    case SHARED_PROFILE_RECLAIM: g_pending.reclaim_us = dt; break;
    case SHARED_PROFILE_END:     g_pending.end_us = dt; break;
    case SHARED_PROFILE_WAIT:    g_pending.wait_us = dt; break;
    case SHARED_PROFILE_RETIRE:  g_pending.retire_us = dt; break;
    case SHARED_PROFILE_SWAP:    g_pending.swap_us = dt; break;
    case SHARED_PROFILE_TAIL:    g_pending.tail_us = dt; break;
    case SHARED_PROFILE_VBLANK:  g_pending.vblank_us = dt; break;
    default: break;
    }
}

void shared_profile_room_begin(void)
{
    if (!g_open) return;
    g_room_start = prof_clock();
}

void shared_profile_room_end(void)
{
    if (!g_open) return;
    uint64_t dt = prof_clock() - g_room_start;
    g_room_accum += dt;
    g_pending.room_us += dt;
    g_pending.flags |= SHARED_PROFILE_FLAG_ROOM;
}

void shared_profile_frame_end(void)
{
    if (!g_open) return;
    g_pending.total_us = prof_clock() - g_pending.start_us;
    profile_seal();
    if (profile_push(&g_pending)) g_flush_pending = 1;
    g_open = 0;
}

unsigned shared_profile_flush_failures(void) {
#ifdef VITA_ASYNC_LOG
    return g_flush_failures + async_log_profile_failures();
#else
    return g_flush_failures;
#endif
}

void shared_profile_shutdown(void)
{
    if (!g_initialised) return;
    if (g_open) {
        g_pending.total_us = prof_clock() - g_pending.start_us;
        g_pending.flags |= SHARED_PROFILE_FLAG_MISSING;
        profile_seal();
        (void)profile_push(&g_pending);
        g_open = 0;
    }
    profile_flush();
#ifdef VITA_ASYNC_LOG
    for (unsigned slot = 0; slot < 2u; ++slot)
        async_log_block_wait(slot);
#endif
    g_initialised = 0;
}

#endif /* VITA_SHARED_PROFILE */
