/*
 * shared_profile.h — optional, bounded, in-memory profiler for
 * the shared (non-geometry) part of the Recettear Vita frame loop.
 *
 * Build with -DVITA_SHARED_PROFILE (CMake: -DVITA_SHARED_PROFILE=ON).
 * When the macro is not defined every entry point below is a no-op macro,
 * so the production build contains no timestamps, no counters and no file
 * I/O.  Nothing here waits on the GPU and nothing writes a file from
 * inside a timed phase; records are buffered in BSS and flushed after a
 * frame has been closed (or at shutdown).
 *
 * PHASE CONTRACT (the main loop marks the phases in this exact order):
 *
 *   frame_begin
 *   ... simulation/input/music/logging block ...        mark(SIM)
 *   ... backdrop/fx begin, all scene + HUD drawing ...  mark(DRAW)
 *       (room_begin/room_end carve vita_draw_room out of DRAW)
 *   vita2d_end_drawing()                                 mark(END)
 *   gxm guard report + vita2d_wait_rendering_done()      mark(WAIT)
 *   font_slot_flush_retired()                            mark(RETIRE)
 *   vita2d_swap_buffers()                                mark(SWAP)
 *   fps tick + replay logging                            mark(TAIL)
 *   sceDisplayWaitVblankStart()                          mark(VBLANK)
 *   frame_end
 *
 * The SUM of sim_us + draw_us + room_us + reclaim_us + end_us + wait_us +
 * retire_us + swap_us + tail_us + vblank_us equals total_us (up to the
 * clock resolution) because every boundary is an exclusive timestamp.
 * `reclaim_us` is the GPU wait when it is moved after the simulation; it is
 * zero with the plain order.
 *
 * With the moved wait the order becomes:
 *   ... sim ... mark(SIM) -> deferred wait+retire -> mark(RECLAIM)
 *   -> drawing ... mark(DRAW) -> end -> mark(END) -> report -> swap
 *   -> mark(SWAP) -> tail -> mark(TAIL) -> vblank -> mark(VBLANK) -> end
 * (WAIT and RETIRE stay zero; their cost is in reclaim_us.  The small gxm
 * guard-report block sits between END and SWAP and is therefore counted in
 * swap_us in the variant.)
 *
 * WALL-ANCHORED ACCOUNTING.  Moving a wait from frame N's `wait_us` into
 * frame N+1's `reclaim_us` must not look like a speed-up on its own.  The
 * parser therefore reports TWO unbiased measures that do not depend on
 * where a wait is attributed:
 *   - `wall_us` = start_us(current) - start_us(previous): the true frame
 *     period (0 on the first record), and
 *   - `total_us` = frame_begin .. frame_end, whose sum across frames is the
 *     same as the sum of wall_us (up to the tiny loop gap).
 * Compare builds by `wall_us` (and total_us), never by `wait_us` alone.
 *
 * `gpu_wait_total_us` / `gpu_wait_calls` are measured by a link-time wrap
 * of vita2d_wait_rendering_done() (CMake adds
 * -Wl,--wrap=vita2d_wait_rendering_done when the profiler is enabled), so
 * waits hidden inside font retirement, backdrop/fx targets, sprite
 * destroy and loading are included and cannot masquerade as "draw" time.
 *
 * `state_hash` is free for a digest of the game state, set with
 * shared_profile_state_digest(); 0 = not recorded.
 *
 * `flags & SHARED_PROFILE_FLAG_DEFERRED` marks records with the moved wait.
 */
#ifndef OPENRECET_VITA_SHARED_PROFILE_H
#define OPENRECET_VITA_SHARED_PROFILE_H

#include <stdint.h>

#ifdef VITA_SHARED_PROFILE

#ifndef SHARED_PROFILE_CAPACITY
#define SHARED_PROFILE_CAPACITY 1024u
#endif

#define SHARED_PROFILE_MAGIC   0x4f435350u /* 'OCSP' little-endian */
#define SHARED_PROFILE_VERSION 2u

/* Header flags.  Synthetic fixtures set SYNTHETIC so the host parser can
 * refuse to mistake a fixture for hardware data. */
#define SHARED_PROFILE_HDR_SYNTHETIC 1u

/* Record flags. */
#define SHARED_PROFILE_FLAG_INGAME  1u
#define SHARED_PROFILE_FLAG_DUNGEON 2u
#define SHARED_PROFILE_FLAG_SHOP    4u
#define SHARED_PROFILE_FLAG_ROOM    8u
#define SHARED_PROFILE_FLAG_DEFERRED 16u
/* The previous frame's record flush happened between the two start_us stamps:
 * wall_us of this record includes the file write and is excluded from wall stats. */
#define SHARED_PROFILE_FLAG_FLUSH_GAP 32u
/* Record was still open at shutdown (loop exit / crash path). */
#define SHARED_PROFILE_FLAG_MISSING 0x80000000u

/* Sequential phase ids, passed to shared_profile_mark() with the meaning
 * "the phase that just elapsed has this id". */
enum shared_profile_phase {
    SHARED_PROFILE_SIM = 0,
    SHARED_PROFILE_DRAW,
    SHARED_PROFILE_RECLAIM,
    SHARED_PROFILE_END,
    SHARED_PROFILE_WAIT,
    SHARED_PROFILE_RETIRE,
    SHARED_PROFILE_SWAP,
    SHARED_PROFILE_TAIL,
    SHARED_PROFILE_VBLANK,
    SHARED_PROFILE_PHASE_COUNT
};

/* Binary record (little-endian on the Vita).  Keep the two groups in this
 * exact order: host parser format is '<20I14Q' (192 bytes). */
typedef struct shared_profile_record {
    /* uint32 group — 20 words = 80 bytes */
    uint32_t frame;          /* main loop frame id (unsigned frame) */
    uint32_t seq;            /* sequence number inside this process run */
    uint32_t scene;          /* g_scene_state when the frame started */
    uint32_t map_type;       /* mapcol_maptype(): 0 = HOUSE, >=1 = dungeon */
    uint32_t stage;          /* g_stage_b4dc (stage index) */
    uint32_t sim_frame;      /* g_sim_frame_count (simulation counter) */
    uint32_t flags;          /* SHARED_PROFILE_FLAG_* */
    uint32_t state_hash;     /* optional gameplay-state digest (0 = none) */
    uint32_t font_uploads;   /* glyph textures created during the frame */
    uint32_t font_retired;   /* glyph textures moved to the retire list */
    uint32_t surface_bytes;  /* surface_pool bytes used (room draw only) */
    uint32_t surface_pages;  /* surface_pool pages used (room draw only) */
    uint32_t pool_free_min;  /* min vita2d transient pool free space this frame */
    uint32_t gxm_failures;   /* gxm_guard failures this frame */
    uint32_t ui_errors;      /* vita_surface_errors() this frame */
    uint32_t gpu_wait_calls; /* all vita2d_wait_rendering_done() calls this frame */
    uint32_t reserved0;
    uint32_t reserved1;
    uint32_t reserved2;
    uint32_t reserved3;
    /* uint64 group — 14 quadwords = 112 bytes; microseconds */
    uint64_t start_us;       /* absolute sceKernelGetProcessTimeWide() at frame start */
    uint64_t wall_us;        /* start_us - previous start_us (0 on first record) */
    uint64_t sim_us;
    uint64_t draw_us;        /* everything between SIM and END minus room_us */
    uint64_t room_us;        /* vita_draw_room() only (carved out of draw_us) */
    uint64_t reclaim_us;     /* deferred wait window (variant build only) */
    uint64_t end_us;
    uint64_t wait_us;        /* gxm report + vita2d_wait_rendering_done() */
    uint64_t retire_us;      /* font_slot_flush_retired() */
    uint64_t swap_us;        /* vita2d_swap_buffers() */
    uint64_t tail_us;        /* fps tick + replay logging before vblank */
    uint64_t vblank_us;      /* sceDisplayWaitVblankStart() (+ replay delay) */
    uint64_t total_us;       /* frame_begin .. frame_end */
    uint64_t gpu_wait_total_us; /* time inside ALL wrapped wait calls this frame */
} shared_profile_record;

_Static_assert(sizeof(shared_profile_record) == 192,
               "shared_profile_record layout is part of the file format");

/* 40-byte block header written before every flushed block of records. */
typedef struct shared_profile_block_header {
    uint32_t magic;         /* SHARED_PROFILE_MAGIC */
    uint32_t version;       /* SHARED_PROFILE_VERSION */
    uint32_t record_size;   /* sizeof(shared_profile_record) == 192 */
    uint32_t record_count;  /* records following this header */
    uint32_t flags;         /* SHARED_PROFILE_HDR_* */
    char     tag[20];       /* workload tag, NUL padded (from .tag file) */
} shared_profile_block_header;

_Static_assert(sizeof(shared_profile_block_header) == 40,
               "shared_profile_block_header layout is part of the file format");

void shared_profile_init(const char *path, const char *tag_path);
void shared_profile_frame_begin(uint32_t frame, uint32_t scene,
                                uint32_t map_type, uint32_t stage,
                                uint32_t sim_frame);
void shared_profile_mark(int phase);
void shared_profile_room_begin(void);
void shared_profile_room_end(void);
void shared_profile_resources(uint32_t surface_bytes, uint32_t surface_pages);
void shared_profile_pool_sample(uint32_t pool_free);
void shared_profile_failures(uint32_t ui_errors, uint32_t gxm_failures);
void shared_profile_state_digest(uint32_t digest);
void shared_profile_font_upload(void);
void shared_profile_font_retire(void);
void shared_profile_frame_end(void);
void shared_profile_shutdown(void);
unsigned shared_profile_flush_failures(void);
/* Link wrapper target (defined only in non-host builds). */
void shared_profile_note_wait(uint64_t elapsed_us);

#else /* !VITA_SHARED_PROFILE */

#define shared_profile_init(path, tag_path)              ((void)0)
#define shared_profile_frame_begin(f, sc, mt, st, sf)    ((void)0)
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
enum { SHARED_PROFILE_SIM = 0, SHARED_PROFILE_DRAW, SHARED_PROFILE_RECLAIM, SHARED_PROFILE_END, SHARED_PROFILE_WAIT,
       SHARED_PROFILE_RETIRE, SHARED_PROFILE_SWAP, SHARED_PROFILE_TAIL, SHARED_PROFILE_VBLANK };
void perf_text_mark(int phase);            /* test builds: where a picture's time goes, on screen */
#define shared_profile_mark(phase)                       perf_text_mark((int)(phase))
#else
#define shared_profile_mark(phase)                       ((void)0)
#endif
#define shared_profile_room_begin()                      ((void)0)
#define shared_profile_room_end()                        ((void)0)
#define shared_profile_resources(b, p)                   ((void)0)
#define shared_profile_pool_sample(free_)                ((void)0)
#define shared_profile_failures(ui, gxm)                 ((void)0)
#define shared_profile_state_digest(h)                   ((void)0)
#define shared_profile_font_upload()                     ((void)0)
#define shared_profile_font_retire()                     ((void)0)
#define shared_profile_frame_end()                       ((void)0)
#define shared_profile_shutdown()                        ((void)0)
#define shared_profile_flush_failures()                  0u
#define shared_profile_note_wait(elapsed)                ((void)0)

#endif /* VITA_SHARED_PROFILE */

#endif /* OPENRECET_VITA_SHARED_PROFILE_H */
