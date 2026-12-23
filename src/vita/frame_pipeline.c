/*
 * frame_pipeline.c — VITA_FRAME_PIPELINE state machine.
 *
 * Host-testable: GXM scene/notification calls, kernel map/unmap for the
 * private pool banks and the swap/retire/full-finish callbacks are the only
 * external operations; production links the real GXM/kernel/libvita2d
 * functions, host tests link an asynchronous fake runtime.
 */
#include "frame_pipeline.h"

#if FRAME_PIPELINE_ENABLED

#include <psp2/gxm.h>
#if defined(__vita__)
#include <psp2/kernel/processmgr.h>
#endif
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "shared_profile.h"
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vert_jobs.h"
#endif

#define FP_SLOT_COUNT 2u
#define FP_SEQ_MASK   0x0FFFFFFFu

typedef enum {
    FP_SCENE_CLOSED = 0,
    FP_SCENE_OPEN = 1,
    FP_SCENE_UNKNOWN = 2
} fp_scene_state;

typedef struct {
    uint32_t frame;
    uint32_t token;
    int slot;
    int armed;
    int uses_stock;
} fp_entry;

typedef struct {
    void *texture;
    uint32_t frame;
} fp_retired;

typedef struct fp_retired_overflow {
    void *texture;
    uint32_t frame;
    struct fp_retired_overflow *next;
} fp_retired_overflow;

static frame_pipeline_ops s_ops;
static int s_initialized;
static int s_active;
static int s_teardown_pending;
static int s_recovery_required;
static int s_begin_refused;
static unsigned s_refused_run;
static int s_frame_counted;
static int s_frame_refused_picture;

static volatile uint32_t *s_region;
static volatile uint32_t *s_words[FP_SLOT_COUNT];
static uint32_t s_tag;
static uint32_t s_seq;

static fp_scene_state s_scene = FP_SCENE_CLOSED;
static uint32_t s_cur_frame;
static int s_frame_started;
static int s_frame_fallback;
static int s_frame_failed;
static int s_frame_refused;
static unsigned s_frame_scene_begins;
static unsigned s_frame_scene_ends;
static unsigned s_frame_begin_ok;
static int s_frame_token_prepared;
static int s_frame_token_slot;
static uint32_t s_frame_token;
static int s_frame_armed;
static int s_frame_submitted;
static int s_frame_swapped;
static int s_frame_uses_stock;
static int s_frame_bank_selected;
static int s_begin_was_closed;
static int s_frame_bank;
static uint32_t s_frame_bank_frame;

static fp_entry s_out[FP_OUT_MAX];
static int s_out_n;

static fp_retired s_retired[FP_RETIRED_MAX];
static int s_retired_n;
static fp_retired_overflow *s_retired_overflow;
static int s_retire_drain_requested;
static int s_floor_load_window;
static int s_in_mark_completed;

static int s_completed_valid;
static uint32_t s_completed_frame;
static int s_unknown_stock_use;

static frame_pipeline_stats s_stats;

static uint64_t fp_now_us(void)
{
#if defined(__vita__)
    return (uint64_t)sceKernelGetProcessTimeWide();
#else
    return 0;
#endif
}

static int fp_full_finish(int includes_current);

static void fp_note_wait_time(uint64_t elapsed)
{
    shared_profile_note_wait(elapsed);
}

static void fp_update_completed(uint32_t frame)
{
    if (!s_completed_valid || (int32_t)(frame - s_completed_frame) > 0) {
        s_completed_valid = 1;
        s_completed_frame = frame;
    }
}

static void fp_free_texture(void *texture)
{
    if (!texture) return;
    vita2d_free_texture((vita2d_texture *)texture);
    s_stats.retired_freed++;
}

static void fp_flush_retired_queue(void)
{
    if (!s_completed_valid) return;
    if (s_retired_n > 0) {
        int keep = 0;
        for (int i = 0; i < s_retired_n; ++i) {
            fp_retired r = s_retired[i];
            if ((int32_t)(s_completed_frame - r.frame) >= 0) {
                fp_free_texture(r.texture);
            } else {
                s_retired[keep++] = r;
            }
        }
        s_retired_n = keep;
    }
    fp_retired_overflow **pp = &s_retired_overflow;
    while (*pp) {
        fp_retired_overflow *node = *pp;
        if ((int32_t)(s_completed_frame - node->frame) >= 0) {
            *pp = node->next;
            fp_free_texture(node->texture);
            free(node);
        } else {
            pp = &node->next;
        }
    }
    if (!s_retired_overflow) s_retire_drain_requested = 0;
}

/* Raise s_completed_frame and flush anything whose tag is now complete. */
static void fp_mark_completed(uint32_t frame)
{
    fp_update_completed(frame);
    s_in_mark_completed++;
    fp_flush_retired_queue();
    if (s_ops.retire) s_ops.retire();
    fp_flush_retired_queue();
    s_in_mark_completed--;
}

int frame_pipeline_retire_texture(void *texture)
{
    if (!texture) return 1;
    if (!s_active || !s_initialized) return 0;
    if (s_floor_load_window) {
        /* Floor load runs at a closed boundary after older work drained and
         * before the current frame has drawn anything: a retired texture is
         * not referenced by the current frame, so it can be freed at once
         * and never coexist with the incoming floor's new textures. */
        s_stats.retired_queued++;
        fp_free_texture(texture);
        return 1;
    }
    if (s_completed_valid && (int32_t)(s_completed_frame - s_cur_frame) >= 0) {
        /* GPU work for the current frame is already proven complete (e.g. a
         * full drain just happened at cleanup/fallback). */
        s_stats.retired_queued++;
        fp_free_texture(texture);
        return 1;
    }
    if (s_retired_n >= FP_RETIRED_MAX) {
        /* Primary queue full: flush any entries whose frame completed. */
        fp_flush_retired_queue();
    }
    if (s_retired_n < FP_RETIRED_MAX) {
        s_retired[s_retired_n].texture = texture;
        s_retired[s_retired_n].frame = s_cur_frame;
        s_retired_n++;
        s_stats.retired_queued++;
        return 1;
    }
    /* Queue still full.  At a closed boundary complete all older-frame work
     * now and retry; only current-frame-tagged entries remain (they can be
     * freed only once this frame itself completes at frame_end). */
    if (s_scene == FP_SCENE_CLOSED && !s_in_mark_completed) {
        if (fp_full_finish(0)) {
            s_stats.drained_frames++;
            fp_flush_retired_queue();
        }
        if (s_retired_n < FP_RETIRED_MAX) {
            s_retired[s_retired_n].texture = texture;
            s_retired[s_retired_n].frame = s_cur_frame;
            s_retired_n++;
            s_stats.retired_queued++;
            return 1;
        }
    }
    /* While a scene is open/unknown a full finish is illegal (and current
     * frame entries must survive until frame end).  Retain the pointer in
     * the overflow list and drain it at the next closed boundary
     * (frame_pipeline_frame_end / before_prep / recovery); never drop it. */
    fp_retired_overflow *node =
        (fp_retired_overflow *)malloc(sizeof *node);
    if (node) {
        node->texture = texture;
        node->frame = s_cur_frame;
        node->next = NULL;
        fp_retired_overflow **pp = &s_retired_overflow;
        while (*pp) pp = &(*pp)->next;
        *pp = node;
        s_retire_drain_requested = 1;
        s_stats.retired_queued++;
        s_stats.retired_retained++;
        return 1;
    }
    /* Allocation failure in the overflow fault path: still never drop or
     * free early.  A later closed boundary/full finish cannot see this
     * pointer, so report failure and let the caller retain ownership. */
    s_stats.retired_retained++;
    return 0;
}

static void fp_drop_outstanding_prefix(int count)
{
    if (count <= 0) return;
    if (count >= s_out_n) { s_out_n = 0; return; }
    for (int i = count; i < s_out_n; ++i) s_out[i - count] = s_out[i];
    s_out_n -= count;
}

static int fp_wait_entry_notification(const fp_entry *e, int open_scene)
{
    if (!e || !e->armed || !s_words[e->slot]) return 0;
    SceGxmNotification n;
    n.address = s_words[e->slot];
    n.value = e->token;
    uint64_t t0 = fp_now_us();
    int rc = sceGxmNotificationWait(&n);
    uint64_t t1 = fp_now_us();
    uint64_t dt = t1 > t0 ? t1 - t0 : 0;
    s_stats.notification_waits++;
    if (open_scene) s_stats.waits_in_open_scene++;
    fp_note_wait_time(dt);
    return rc >= 0 ? 1 : 0;
}

/* Account one finished picture for the always-built longest-refused-run
 * stat.  A picture is refused when its recording bank or frame state was
 * refused by the state machine. */
static void fp_note_picture_end(void)
{
    if (s_frame_counted) return;
    s_frame_counted = 1;
    if (s_frame_refused_picture || s_frame_refused) {
        s_refused_run++;
        if ((uint64_t)s_refused_run > s_stats.longest_refused_run)
            s_stats.longest_refused_run = (uint64_t)s_refused_run;
    } else {
        s_refused_run = 0;
    }
}

/* Called only after a full GPU finish at a known CLOSED scene boundary.
 * Once the GPU is idle there is no refused/blocked resource state to keep:
 * clear it so the next picture can overlap again. */
static void fp_note_full_finish_closed(void)
{
    if (s_scene != FP_SCENE_CLOSED) return;
    s_begin_refused = 0;
    s_recovery_required = 0;
    s_unknown_stock_use = 0;
    fp_pool_state_note_gpu_complete();
}

/* Full GPU finish.  Legal only when the GXM scene lifecycle is CLOSED.
 * includes_current != 0 means the current frame's submitted work is also
 * complete (frame end / cleanup); otherwise only strictly older frames
 * become provably complete (start of frame / before-prep drain). */
static int fp_full_finish(int includes_current)
{
    if (s_scene != FP_SCENE_CLOSED) {
        s_stats.finish_refused_open++;
        return 0;
    }
    if (s_ops.hazard_wait) s_ops.hazard_wait();
    else if (s_ops.wait) s_ops.wait();
    s_stats.full_finishes++;
    s_out_n = 0;
    s_unknown_stock_use = 0;
    fp_note_full_finish_closed();
    if (includes_current) {
        fp_mark_completed(s_cur_frame);
    } else if (s_cur_frame > 0u) {
        fp_mark_completed(s_cur_frame - 1u);
    }
    /* Frame 0 with !includes_current: there is no older frame whose
     * completion can be claimed.  Marking frame 0 complete here would let a
     * later retire in frame 0 free a texture the frame can still sample. */
    return 1;
}

void frame_pipeline_note_raw_finish(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_active) return;
    if (s_scene != FP_SCENE_CLOSED) {
        s_stats.finish_refused_open++;
        return;
    }
    /* A caller performed a full finish at a closed boundary (e.g.
     * finish_target() after end_drawing of an offscreen scene).  Every
     * submitted GPU frame up to now is complete; the current frame may
     * still draw a display scene afterwards, so its retired resources stay
     * tagged until the current frame itself completes. */
    s_stats.full_finishes++;
    s_out_n = 0;
    fp_note_full_finish_closed();
    if (s_cur_frame > 0u)
        fp_mark_completed(s_cur_frame - 1u);
}

static void fp_swap_once(void)
{
    if (s_frame_swapped) return;
    s_frame_swapped = 1;
    s_stats.swaps++;
    if (s_ops.swap) s_ops.swap();
}

int frame_pipeline_init(const frame_pipeline_ops *ops)
{
    if (!ops || !ops->swap || (!ops->wait && !ops->hazard_wait)) return 0;
    if (s_active || s_initialized) return 0;
    s_ops = *ops;
    s_initialized = 0;
    s_active = 0;
    s_teardown_pending = 0;
    s_recovery_required = 0;
    s_begin_refused = 0;
    s_refused_run = 0;
    s_frame_counted = 0;
    s_frame_refused_picture = 0;
    s_scene = FP_SCENE_CLOSED;
    s_cur_frame = 0;
    s_frame_started = s_frame_fallback = s_frame_failed = s_frame_refused = 0;
    s_frame_scene_begins = s_frame_scene_ends = s_frame_begin_ok = 0;
    s_frame_token_prepared = s_frame_token_slot = s_frame_armed = 0;
    s_frame_submitted = s_frame_swapped = s_frame_uses_stock = 0;
    s_frame_bank_selected = s_frame_bank = 0;
    s_frame_bank_frame = 0;
    s_frame_token = 0;
    s_out_n = 0;
    s_retired_n = 0;
    s_retired_overflow = NULL;
    s_retire_drain_requested = 0;
    s_floor_load_window = 0;
    s_in_mark_completed = 0;
    s_completed_valid = 0;
    s_completed_frame = 0;
    s_unknown_stock_use = 0;
    memset(&s_stats, 0, sizeof s_stats);

    s_region = (volatile uint32_t *)sceGxmGetNotificationRegion();
    if (!s_region) return 0;
    /* Two distinct words after headroom's word 0. */
    s_words[0] = s_region + 1;
    s_words[1] = s_region + 2;
    uint32_t bad0 = (s_region[0] >> 28) & 0xFu;
    uint32_t bad1 = (s_region[1] >> 28) & 0xFu;
    uint32_t bad2 = (s_region[2] >> 28) & 0xFu;
    uint32_t tag = 0;
    for (uint32_t t = 1; t < 16u; ++t) {
        if (t == 4u || t == bad0 || t == bad1 || t == bad2) continue;
        tag = t;
        break;
    }
    if (!tag) return 0;
    s_tag = tag << 28;
    s_seq = 0;

    if (frame_pipeline_pool_init() < 0) return 0;
    s_initialized = 1;
    s_active = 1;
    return 1;
}

int frame_pipeline_is_active(void) { return s_active && s_initialized; }

int frame_pipeline_scene_closed(void) { return s_scene == FP_SCENE_CLOSED; }

int frame_pipeline_gpu_ops_allowed(void)
{
    if (!s_active || !s_initialized) return 1;
    return s_scene == FP_SCENE_CLOSED && !s_teardown_pending && !s_begin_refused;
}

int frame_pipeline_surface_reset_allowed(void)
{
    if (!s_active || !s_initialized) return 1;
    return s_scene == FP_SCENE_CLOSED && !s_teardown_pending && !s_begin_refused;
}

int frame_pipeline_teardown_deferred(void)
{
    if (!s_active || !s_initialized) return 0;
    return s_teardown_pending || s_scene != FP_SCENE_CLOSED;
}

unsigned frame_pipeline_current_frame(void) { return s_cur_frame; }

int fp_pool_outstanding_uses_stock(void)
{
    if (s_unknown_stock_use) return 1;
    for (int i = 0; i < s_out_n; ++i)
        if (s_out[i].uses_stock) return 1;
    return 0;
}

void fp_pool_state_note_stock_spill(void)
{
    if (!s_active) return;
    if (!s_frame_uses_stock) {
        s_frame_uses_stock = 1;
        s_stats.stock_spills++;
    }
}

void fp_pool_state_note_null_alloc(void)
{
    s_stats.pool_null_allocs++;
}

void frame_pipeline_get_stats(frame_pipeline_stats *out)
{
    if (out) *out = s_stats;
}

void frame_pipeline_frame_begin(unsigned frame)
{
    if (!s_active) return;
    s_cur_frame = (uint32_t)frame;
    s_frame_started = 1;
    s_frame_fallback = 0;
    s_frame_failed = 0;
    s_frame_refused = 0;
    s_frame_scene_begins = 0;
    s_frame_scene_ends = 0;
    s_frame_begin_ok = 0;
    s_frame_token_prepared = 0;
    s_frame_token_slot = 0;
    s_frame_token = 0;
    s_frame_armed = 0;
    s_frame_submitted = 0;
    s_frame_swapped = 0;
    s_frame_uses_stock = 0;
    s_frame_bank_selected = 0;
    s_begin_was_closed = 0;
    s_frame_bank = 0;
    s_frame_bank_frame = 0;
    s_frame_counted = 0;
    s_frame_refused_picture = 0;
    s_stats.frames++;
    if (s_scene != FP_SCENE_CLOSED) {
        /* Previous failed scene not known closed: refuse all bank reuse and
         * draw this recovery frame into fresh never-reused memory. */
        s_frame_refused = 1;
        s_begin_refused = 1;
        s_frame_fallback = 1;
        s_frame_failed = 1;
        s_frame_refused_picture = 1;
        fp_pool_force_blocked();
    } else if (s_begin_refused) {
        /* Stale refusal at a closed boundary: treat this picture as the
         * recovery picture; its closed boundary full finish clears state. */
        s_frame_refused = 1;
        s_frame_fallback = 1;
        s_frame_refused_picture = 1;
        fp_pool_force_blocked();
    }
}

int frame_pipeline_begin_recording_frame(void)
{
    if (!s_active) return -1;
    if (s_begin_refused || s_scene != FP_SCENE_CLOSED || s_frame_refused) {
        s_begin_refused = 1;
        s_frame_refused = 1;
        s_frame_fallback = 1;
        s_frame_armed = 0;
        s_frame_token_prepared = 0;
        s_frame_refused_picture = 1;
        fp_pool_force_blocked();
        return -1;
    }
    if (s_frame_bank_selected && s_frame_bank_frame == s_cur_frame)
        return s_frame_bank;
    int bank = (int)(s_cur_frame & 1u);
    if (fp_pool_select_bank(bank) < 0) {
        s_begin_refused = 1;
        s_frame_refused = 1;
        s_frame_fallback = 1;
        s_frame_armed = 0;
        s_frame_token_prepared = 0;
        s_frame_refused_picture = 1;
        fp_pool_force_blocked();
        return -1;
    }
    s_frame_bank = bank;
    s_frame_bank_frame = s_cur_frame;
    s_frame_bank_selected = 1;
    return bank;
}

/* Called by frame_pipeline_start_drawing() before the real libvita2d call.
 * Returns 0 = normal private bank, 1 = recovery frame using fresh stock pool,
 * 2 = blocked append-only (no real start_drawing / no stock reset). */
int fp_pool_state_begin_drawing(int *stock_fresh, int *blocked_append)
{
    *stock_fresh = 0;
    *blocked_append = 0;
    if (!s_active) return -1;
    if (s_scene == FP_SCENE_CLOSED && !s_frame_refused && !s_recovery_required) {
        if (fp_pool_outstanding_uses_stock()) {
            /* A previous frame used the stock pool; libvita2d's
             * start_drawing inlines a reset of that pool, so complete all
             * outstanding work at this closed boundary first. */
            if (!fp_full_finish(0)) return 2;
            s_stats.drained_frames++;
        }
        return 0;
    }
    if (s_scene == FP_SCENE_CLOSED && s_recovery_required) {
        if (!fp_full_finish(1)) return 2;
        s_recovery_required = 0;
        s_frame_refused = 0;
        s_begin_refused = 0;
        s_frame_fallback = 0;
        s_frame_failed = 0;
        return 0;
    }
    /* Unknown/open lifecycle: never reset a bank the GPU may still read.
     * If no older outstanding frame used the stock pool, the stock pool can
     * safely be reset by real start_drawing and serve this recovery frame;
     * otherwise append into fresh private-bank bytes without resetting. */
    if (!fp_pool_outstanding_uses_stock()) {
        *stock_fresh = 1;
        return 1;
    }
    *blocked_append = 1;
    return 2;
}

void frame_pipeline_note_begin_scene(void)
{
    if (!s_active) return;
    s_begin_was_closed = (s_scene == FP_SCENE_CLOSED);
    unsigned begins = s_frame_scene_begins;
    s_frame_scene_begins++;
    if (begins >= 1u) {
        /* More than one scene in this frame: an offscreen/capture/multi-
         * scene frame.  Drain at this closed boundary, disarm the frame and
         * let it finish serially; overlap resumes next frame. */
        s_stats.multi_scene_drains++;
        s_frame_fallback = 1;
        s_frame_armed = 0;
        s_frame_token_prepared = 0;
        if (s_scene == FP_SCENE_CLOSED) {
            (void)fp_full_finish(0);
            s_stats.drained_frames++;
        }
    }
}

void frame_pipeline_note_begin_scene_result(int result)
{
    if (!s_active) return;
    if (result < 0) {
        /* Failed BeginScene: never arm a notification.  If the lifecycle was
         * CLOSED before the call, GXM did not open a scene (nothing was
         * submitted to the GPU); stay CLOSED so the frame ends with a full
         * finish instead of freezing.  A failure while a previous scene is
         * open/unknown stays UNKNOWN. */
        s_stats.failed_scenes++;
        s_frame_failed = 1;
        s_frame_fallback = 1;
        s_frame_token_prepared = 0;
        if (s_begin_was_closed) {
            s_scene = FP_SCENE_CLOSED;
            s_recovery_required = 1;
        } else {
            s_scene = FP_SCENE_UNKNOWN;
        }
        return;
    }
    if (s_scene == FP_SCENE_UNKNOWN) {
        /* A successful BeginScene after an unknown scene is a recovery
         * attempt: keep it unarmed and plan a closed-boundary full finish. */
        s_frame_fallback = 1;
        s_frame_token_prepared = 0;
        s_recovery_required = 1;
    }
    s_scene = FP_SCENE_OPEN;
    s_frame_begin_ok++;
}

int frame_pipeline_end_scene_notification(void *notification_storage)
{
    if (!s_active || !notification_storage) return 0;
    if (s_scene != FP_SCENE_OPEN || !s_frame_started ||
        s_frame_fallback || s_frame_failed || s_frame_refused || s_begin_refused ||
        s_frame_token_prepared || s_frame_scene_begins != 1u ||
        s_frame_scene_ends != 0u || s_recovery_required || !s_region)
        return 0;
    int slot = (int)(s_cur_frame & 1u);
    /* Never overwrite the word of an unfinished frame in this slot. */
    for (int i = 0; i < s_out_n; ++i) {
        if (s_out[i].slot == slot) {
            s_begin_refused = 1;
            s_frame_fallback = 1;
            return 0;
        }
    }
    if (s_seq >= FP_SEQ_MASK) return 0;
    s_seq++;
    uint32_t value = s_tag | (s_seq & FP_SEQ_MASK);
    if ((value & FP_SEQ_MASK) == 0u) return 0;
    SceGxmNotification *n = (SceGxmNotification *)notification_storage;
    n->address = s_words[slot];
    n->value = value;
    s_frame_token = value;
    s_frame_token_slot = slot;
    s_frame_token_prepared = 1;
    return 1;
}

void frame_pipeline_note_end_scene_result(int result)
{
    if (!s_active) return;
    s_frame_scene_ends++;
    fp_scene_state before = s_scene;
    if (result < 0) {
        s_stats.failed_scenes++;
        s_frame_failed = 1;
        s_frame_fallback = 1;
        s_frame_token_prepared = 0;
        s_frame_armed = 0;
        if (before == FP_SCENE_CLOSED) {
            /* No scene was open for this EndScene (for example BeginScene
             * failed earlier this frame); no GPU scene was submitted.  The
             * lifecycle is known closed and recovers via a full finish. */
            s_recovery_required = 1;
            s_scene = FP_SCENE_CLOSED;
        } else {
            s_scene = FP_SCENE_UNKNOWN;
        }
        return;
    }
    s_scene = FP_SCENE_CLOSED;
    if (before == FP_SCENE_UNKNOWN) {
        s_stats.recovered_scenes++;
        s_recovery_required = 1;
        s_frame_fallback = 1;
        s_frame_token_prepared = 0;
        return;
    }
    if (before == FP_SCENE_CLOSED && s_frame_failed) {
        /* EndScene succeeded after a failed BeginScene: drain at this
         * closed boundary before reusing anything. */
        s_recovery_required = 1;
        s_frame_fallback = 1;
        s_frame_token_prepared = 0;
        return;
    }
    if (s_frame_failed || s_frame_fallback || s_frame_refused) {
        s_frame_token_prepared = 0;
        return;
    }
    if (s_frame_token_prepared && s_frame_scene_begins == 1u &&
        s_frame_scene_ends == 1u) {
        if (s_out_n >= FP_OUT_MAX) {
            /* Cannot track more; fail closed and full-finish at frame end. */
            s_frame_failed = 1;
            s_frame_fallback = 1;
            s_frame_token_prepared = 0;
            return;
        }
        fp_entry *e = &s_out[s_out_n++];
        e->frame = s_cur_frame;
        e->token = s_frame_token;
        e->slot = s_frame_token_slot;
        e->armed = 1;
        e->uses_stock = s_frame_uses_stock;
        s_frame_armed = 1;
        s_frame_submitted = 1;
        s_stats.armed_frames++;
        if ((uint64_t)s_out_n > s_stats.max_outstanding)
            s_stats.max_outstanding = (uint64_t)s_out_n;
    } else {
        s_frame_token_prepared = 0;
    }
}

void frame_pipeline_before_prep(void)
{
    if (!s_active) return;
    if (s_scene != FP_SCENE_CLOSED) {
        /* Recovery/unknown lifecycle: never finish inside an open/unknown
         * scene and never wait on a notification that may not have been
         * armed by a failed frame. */
        fp_pool_force_blocked();
        return;
    }
    if (s_recovery_required || s_begin_refused) {
        if (!fp_full_finish(0)) {
            fp_pool_force_blocked();
            return;
        }
        s_recovery_required = 0;
        s_begin_refused = 0;
        s_frame_refused = 0;
        s_frame_fallback = 1;
        s_stats.drained_frames++;
        return;
    }
    if (!s_frame_refused) {
        if (s_retire_drain_requested) {
            /* The retire queue overflowed while a scene was open/unknown.
             * This is the next closed boundary: finish outstanding work and
             * free the retiring textures instead of leaking them. */
            if (fp_full_finish(0)) s_stats.drained_frames++;
            fp_flush_retired_queue();
        }
        while (s_out_n > 0 &&
               (int32_t)(s_cur_frame - s_out[0].frame) >= 2) {
            fp_entry e = s_out[0];
            if (!e.armed || !fp_wait_entry_notification(&e, 0)) {
                if (!fp_full_finish(0)) break;
            } else {
                fp_drop_outstanding_prefix(1);
                fp_mark_completed(e.frame);
            }
        }
        /* Retired resources tagged <= completed_frame are freed; font retire
         * array entries are moved into the frame-tagged queue. */
        if (s_completed_valid) fp_flush_retired_queue();
        s_in_mark_completed++;
        if (s_ops.retire) s_ops.retire();
        fp_flush_retired_queue();
        s_in_mark_completed--;
    }
    /* At most frame N-1 may still be executing while frame N records. */
}

void frame_pipeline_fallback(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_active) return;
    s_frame_fallback = 1;
    s_frame_armed = 0;
    s_frame_token_prepared = 0;
    if (s_scene == FP_SCENE_CLOSED) {
        (void)fp_full_finish(0);
        s_stats.drained_frames++;
    }
    /* If called while a scene is open (rare fx/backdrop end path), the full
     * finish is deferred to the closed-scene boundary at frame_end; the
     * frame is already disarmed above. */
}

void frame_pipeline_hazard_fence(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_active) return;
    if (s_scene == FP_SCENE_UNKNOWN) {
        /* Cannot finish an unknown scene; wait any armed older frames via
         * their own notification words (valid without closing). */
        while (s_out_n > 0 && s_out[0].armed &&
               s_out[0].frame < s_cur_frame) {
            fp_entry e = s_out[0];
            if (!fp_wait_entry_notification(&e, 0)) break;
            fp_drop_outstanding_prefix(1);
            fp_mark_completed(e.frame);
        }
        fp_pool_force_blocked();
        return;
    }
    if (s_scene == FP_SCENE_OPEN) {
        s_stats.hazard_waits++;
        /* Hazards inside an open scene wait on the notification word of the
         * older frame(s); sceGxmNotificationWait is valid while a scene is
         * open, sceGxmFinish is not.  Hazards against current-frame data are
         * deferred by the callers' frame-tagged retire queues. */
        while (s_out_n > 0 && s_out[0].armed &&
               s_out[0].frame < s_cur_frame) {
            fp_entry e = s_out[0];
            if (!fp_wait_entry_notification(&e, 1)) break;
            fp_drop_outstanding_prefix(1);
            fp_mark_completed(e.frame);
        }
        return;
    }
    /* Closed boundary: wait every outstanding armed older frame by its own
     * notification; unarmed/failed work falls back to a full finish. */
    s_stats.hazard_waits++;
    while (s_out_n > 0) {
        fp_entry e = s_out[0];
        if (!e.armed) {
            if (!fp_full_finish(0)) break;
            return;
        }
        if (!fp_wait_entry_notification(&e, 0)) {
            (void)fp_full_finish(0);
            return;
        }
        fp_drop_outstanding_prefix(1);
        fp_mark_completed(e.frame);
    }
    fp_flush_retired_queue();
}

void frame_pipeline_frame_end(void)
{
    if (!s_active) return;
    if (!s_frame_started) return;
    fp_note_picture_end();
    if (s_scene == FP_SCENE_CLOSED) {
        if (s_recovery_required || s_begin_refused) {
            if (s_frame_begin_ok > 0u) fp_swap_once();
            s_stats.fallback_frames++;
            s_stats.drained_frames++;
            if (!fp_full_finish(1)) {
                s_teardown_pending = 1;
                return;
            }
            s_recovery_required = 0;
            s_frame_refused = 0;
            s_begin_refused = 0;
            s_frame_fallback = 0;
            s_frame_failed = 0;
            return;
        }
        if (s_frame_fallback || !s_frame_armed) {
            if (s_frame_begin_ok > 0u) fp_swap_once();
            if (!fp_full_finish(1)) {
                s_teardown_pending = 1;
                return;
            }
            s_stats.fallback_frames++;
            s_stats.drained_frames++;
            s_begin_refused = 0;
            s_frame_refused = 0;
            s_frame_failed = 0;
            s_frame_fallback = 0;
            return;
        }
        /* Steady overlap frame: present right after end_drawing; the
         * notification entry stays outstanding for the next frame's
         * before-prep wait. */
        fp_swap_once();
        if (s_retire_drain_requested) {
            /* Retire overflow happened while this frame's scene was open.
             * At this closed boundary finish the frame and free all retired
             * textures; overlap resumes next frame. */
            s_stats.drained_frames++;
            if (!fp_full_finish(1)) {
                s_teardown_pending = 1;
                return;
            }
        }
        return;
    }
    if (s_scene == FP_SCENE_OPEN) {
        /* Defensive: frame ended without a successful EndScene call (e.g. an
         * early loop exit).  Do not finish or swap inside an open scene. */
        s_frame_failed = 1;
        s_scene = FP_SCENE_UNKNOWN;
        s_stats.failed_scenes++;
        s_begin_refused = 1;
        if (s_frame_uses_stock) s_unknown_stock_use = 1;
        return;
    }
    /* FP_SCENE_UNKNOWN: EndScene/BeginScene failed; no swap (its display sync
     * object was never submitted) and no finish inside an unknown scene.
     * Next frames draw into fresh memory until a successful EndScene closes
     * the scene; then recovery_required triggers the full finish. */
    if (s_frame_uses_stock) s_unknown_stock_use = 1;
}

void frame_pipeline_cleanup(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_active) return;
    if (s_scene == FP_SCENE_CLOSED) {
        (void)fp_full_finish(1);
        fp_mark_completed(s_cur_frame);
        fp_flush_retired_queue();
        /* Any still-retained queue entries are freed after the completed
         * frame encompasses them. */
        s_completed_frame = UINT32_MAX;
        s_completed_valid = 1;
        fp_flush_retired_queue();
        s_retire_drain_requested = 0;
        return;
    }
    /* Open/unknown scene at exit: no legal finish.  Retain all GPU memory and
     * defer every teardown that could unmap or free it. */
    s_teardown_pending = 1;
}

int frame_pipeline_shutdown(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_initialized) {
        frame_pipeline_pool_shutdown();
        return 1;
    }
    if (s_teardown_pending || s_scene != FP_SCENE_CLOSED) return 0;
    if (s_active) {
        if (s_out_n > 0) (void)fp_full_finish(1);
        s_completed_frame = UINT32_MAX;
        s_completed_valid = 1;
        fp_flush_retired_queue();
        s_retire_drain_requested = 0;
    }
    fp_flush_retired_queue();
    while (s_retired_overflow) {
        fp_retired_overflow *node = s_retired_overflow;
        s_retired_overflow = node->next;
        fp_free_texture(node->texture);
        free(node);
    }
    s_retire_drain_requested = 0;
    s_floor_load_window = 0;
    frame_pipeline_pool_shutdown();
    s_active = 0;
    s_initialized = 0;
    s_out_n = 0;
    s_retired_n = 0;
    return 1;
}

int frame_pipeline_frame_complete(uint32_t frame)
{
    if (!s_active || !s_initialized) return 1;
    return s_completed_valid && (int32_t)(s_completed_frame - frame) >= 0;
}

void frame_pipeline_floor_load_begin(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_active || !s_initialized) return;
    if (s_scene != FP_SCENE_CLOSED) return;
    /* Old floor resources may still be sampled by the deferred previous
     * frame.  Complete all older work at this closed boundary and free the
     * retired queue before the new floor allocates any texture. */
    if (s_out_n > 0 || s_retire_drain_requested || s_begin_refused ||
        s_recovery_required ||
        s_retired_n > 0 || s_retired_overflow) {
        if (fp_full_finish(0)) s_stats.drained_frames++;
    }
    fp_flush_retired_queue();
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    /* Room for the private pool banks is mapped here at the closed floor-load
     * boundary (never inside a draw) and kept mapped until shutdown. */
    (void)frame_pipeline_pool_room_prepare();
#endif
    s_floor_load_window = 1;
}

void frame_pipeline_floor_load_end(void)
{
    if (!s_active || !s_initialized) return;
    s_floor_load_window = 0;
}

static uint64_t fp_stat_delta(uint64_t cur, uint64_t prev)
{
    return cur >= prev ? cur - prev : cur;
}

int frame_pipeline_format_stats_event(char *buf, size_t cap,
        unsigned frame, unsigned index, int count, int dungeon, int floor,
        const frame_pipeline_stats *cur, const frame_pipeline_stats *prev)
{
    if (!buf || cap == 0) return 0;
    frame_pipeline_stats zero;
    memset(&zero, 0, sizeof zero);
    if (!cur) cur = &zero;
    if (!prev) prev = &zero;
    int n = snprintf(buf, cap,
        "{\"event\":\"frame_pipeline_stats\",\"schema\":\"frame_pipeline_stats.v1\","
        "\"frame\":%u,\"index\":%u,\"count\":%d,\"dungeon\":%d,\"floor\":%d,"
        "\"armed\":%llu,\"fallback\":%llu,\"drained\":%llu,"
        "\"full_finishes\":%llu,\"hazard_waits\":%llu,\"stock_spills\":%llu,"
        "\"retired_queued\":%llu,\"retired_freed\":%llu,"
        "\"retired_retained\":%llu,\"max_outstanding\":%llu,"
        "\"longest_refused_run\":%llu,\"pool_null_allocs\":%llu}",
        frame, index, count, dungeon, floor,
        (unsigned long long)fp_stat_delta(cur->armed_frames, prev->armed_frames),
        (unsigned long long)fp_stat_delta(cur->fallback_frames, prev->fallback_frames),
        (unsigned long long)fp_stat_delta(cur->drained_frames, prev->drained_frames),
        (unsigned long long)fp_stat_delta(cur->full_finishes, prev->full_finishes),
        (unsigned long long)fp_stat_delta(cur->hazard_waits, prev->hazard_waits),
        (unsigned long long)fp_stat_delta(cur->stock_spills, prev->stock_spills),
        (unsigned long long)fp_stat_delta(cur->retired_queued, prev->retired_queued),
        (unsigned long long)fp_stat_delta(cur->retired_freed, prev->retired_freed),
        (unsigned long long)fp_stat_delta(cur->retired_retained, prev->retired_retained),
        (unsigned long long)fp_stat_delta(cur->max_outstanding, prev->max_outstanding),
        (unsigned long long)fp_stat_delta(cur->longest_refused_run, prev->longest_refused_run),
        (unsigned long long)fp_stat_delta(cur->pool_null_allocs, prev->pool_null_allocs));
    return n > 0 && (size_t)n < cap ? 1 : 0;
}

#endif /* FRAME_PIPELINE_ENABLED */
