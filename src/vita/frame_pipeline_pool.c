/*
 * frame_pipeline_pool.c — VITA_FRAME_PIPELINE libvita2d transient-pool
 * double bank and safe stock-pool spill.
 *
 * libvita2d has one 4 MiB transient pool reset inlined in
 * vita2d_start_drawing (disassembly 0xd50..0xdea) and used by every
 * vita2d_draw_* call through vita2d_pool_memalign/malloc.  While the
 * pipeline is active those calls are link-wrapped
 * (-Wl,--wrap=vita2d_pool_malloc/memalign/free_space/reset) and served from
 * one of two private mapped banks (2 x FP_POOL_BANK_BYTES = 256 KiB total).
 * A bank is reset only for the frame parity that owns it after
 * frame_pipeline_before_prep() has proven the frame that last used it
 * complete.
 *
 * Safe spill: if a single frame needs more than one private bank, the rest
 * of that frame's allocations come from libvita2d's stock pool.  At the next
 * frame's start_drawing, frame_pipeline_state_begin_drawing() sees the
 * outstanding stock use and full-finishes at the closed boundary before the
 * real start_drawing resets the stock pool, serializing only that rare frame.
 * While a scene lifecycle is UNKNOWN/refused, banks are never reset or
 * reused: allocations append to fresh bytes of the retained private bank and
 * an emergency bank allocated lazily only in that fault path.
 */
#include "frame_pipeline.h"

#if FRAME_PIPELINE_ENABLED

#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <string.h>
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vert_jobs.h"
#endif

#define FP_GPU_MEMBLOCK_TYPE 0x0C20D060u /* same type as libvita2d pool gpu_alloc */
#ifndef FP_EMERGENCY_BYTES
#define FP_EMERGENCY_BYTES (256u * 1024u)
#endif
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
#ifndef FP_POOL_ROOM_EXTRA_BYTES
#define FP_POOL_ROOM_EXTRA_BYTES (256u * 1024u)
#endif
#if FP_POOL_ROOM_EXTRA_BYTES > 256u * 1024u
#error "VITA_POOL_ROOM may add at most 256 KiB per parity bank (512 KiB total)"
#endif
#endif

extern void *__real_vita2d_pool_malloc(unsigned int size);
extern void *__real_vita2d_pool_memalign(unsigned int size, unsigned int alignment);
extern unsigned int __real_vita2d_pool_free_space(void);
extern void __real_vita2d_pool_reset(void);

typedef struct {
    SceUID uid;
    uint8_t *base;
    unsigned size;
    unsigned index;
    int mapped;
} fp_pool_bank;

static fp_pool_bank s_banks[2] = {
    { .uid = -1, .mapped = 0 },
    { .uid = -1, .mapped = 0 },
};
static fp_pool_bank s_emergency = { .uid = -1, .mapped = 0 };
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
/* VITA_POOL_ROOM: one extra 256 KiB chunk per parity bank, mapped lazily or
 * ahead of play at floor load and kept mapped until shutdown. */
static fp_pool_bank s_room_extra[2] = {
    { .uid = -1, .mapped = 0 },
    { .uid = -1, .mapped = 0 },
};
#endif
static int s_pool_active;
static int s_current_bank;
static int s_spill_stock;
static int s_blocked;

#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
static int fp_room_upgrade_bank(int bank, int drained);
#endif

static void fp_bank_clear(fp_pool_bank *b)
{
    b->uid = -1;
    b->base = NULL;
    b->size = 0;
    b->index = 0;
    b->mapped = 0;
}

static int fp_bank_alloc(fp_pool_bank *b, const char *name, unsigned size)
{
    fp_bank_clear(b);
    SceUID uid = sceKernelAllocMemBlock(name, (SceKernelMemBlockType)FP_GPU_MEMBLOCK_TYPE,
                                        size, NULL);
    if (uid < 0) return -1;
    void *base = NULL;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 || !base) {
        sceKernelFreeMemBlock(uid);
        return -1;
    }
    if (sceGxmMapMemory(base, size, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        sceKernelFreeMemBlock(uid);
        return -1;
    }
    b->uid = uid;
    b->base = (uint8_t *)base;
    b->size = size;
    b->index = 0;
    b->mapped = 1;
    return 0;
}

static void fp_bank_free(fp_pool_bank *b)
{
    if (b->uid >= 0) {
        if (b->mapped && b->base) sceGxmUnmapMemory(b->base);
        sceKernelFreeMemBlock(b->uid);
    }
    fp_bank_clear(b);
}

int frame_pipeline_pool_init(void)
{
    s_pool_active = 0;
    s_current_bank = 0;
    s_spill_stock = 0;
    s_blocked = 0;
    fp_bank_clear(&s_emergency);
    for (int i = 0; i < 2; ++i) fp_bank_clear(&s_banks[i]);
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    for (int i = 0; i < 2; ++i) fp_bank_clear(&s_room_extra[i]);
#endif
    for (int i = 0; i < 2; ++i) {
        const char *name = i == 0 ? "OpenRecetPipePool0" : "OpenRecetPipePool1";
        if (fp_bank_alloc(&s_banks[i], name, (unsigned)FP_POOL_BANK_BYTES) < 0) {
            for (int j = 0; j < 2; ++j) fp_bank_free(&s_banks[j]);
            return -1;
        }
    }
    s_pool_active = 1;
    return 0;
}

void frame_pipeline_pool_shutdown(void)
{
    for (int i = 0; i < 2; ++i) fp_bank_free(&s_banks[i]);
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    for (int i = 0; i < 2; ++i) fp_bank_free(&s_room_extra[i]);
#endif
    fp_bank_free(&s_emergency);
    s_pool_active = 0;
    s_current_bank = 0;
    s_spill_stock = 0;
    s_blocked = 0;
}

int fp_pool_select_bank(int bank)
{
    if (!s_pool_active || bank < 0 || bank > 1) return -1;
    s_current_bank = bank;
    s_spill_stock = 0;
    s_blocked = 0;
    s_banks[bank].index = 0;
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    if (s_room_extra[bank].mapped) s_room_extra[bank].index = 0;
    (void)fp_room_upgrade_bank(bank, 0);
#endif
    return 0;
}

void fp_pool_force_blocked(void)
{
    if (!s_pool_active) return;
    /* Keep the current bank index and append fresh never-reused bytes. */
    s_blocked = 1;
    s_spill_stock = 0;
}

void fp_pool_state_note_gpu_complete(void)
{
    if (!s_pool_active) return;
    /* A full finish at a closed scene boundary means the GPU is idle: no
     * bank needs append-only blocking or stock spilling any more. */
    s_blocked = 0;
    s_spill_stock = 0;
}

static void fp_pool_set_stock_fresh(void)
{
    if (!s_pool_active) return;
    s_blocked = 0;
    s_spill_stock = 1;
    s_current_bank = (int)(frame_pipeline_current_frame() & 1u);
    fp_pool_state_note_stock_spill();
}

static int fp_emergency_ready(void)
{
    if (s_emergency.mapped) return 0;
    return fp_bank_alloc(&s_emergency, "OpenRecetPipeEmerg",
                         (unsigned)FP_EMERGENCY_BYTES);
}

static void *fp_pool_private_alloc(fp_pool_bank *b, unsigned size,
                                   unsigned alignment, int aligned)
{
    if (!b || !b->mapped || !b->base) return NULL;
    uint64_t new_index;
    if (aligned) {
        if (alignment == 0u) return NULL;
        new_index = ((uint64_t)b->index + (uint64_t)alignment - 1u) &
                    ~((uint64_t)alignment - 1u);
    } else {
        new_index = (uint64_t)b->index;
    }
    uint64_t end = new_index + (uint64_t)size;
    /* Match libvita2d's strict '<' capacity bound. */
    if (end < (uint64_t)b->size) {
        void *addr = (void *)(b->base + (unsigned)new_index);
        b->index = (unsigned)end;
        return addr;
    }
    return NULL;
}

#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
static int fp_room_bank_probe(const fp_pool_bank *b, unsigned size,
                              unsigned alignment, int aligned,
                              uint64_t *end_out)
{
    if (!b || !b->mapped || !b->base) return 0;
    uint64_t new_index;
    if (aligned) {
        if (alignment == 0u) return 0;
        new_index = ((uint64_t)b->index + (uint64_t)alignment - 1u) &
                    ~((uint64_t)alignment - 1u);
    } else {
        new_index = (uint64_t)b->index;
    }
    uint64_t end = new_index + (uint64_t)size;
    if (end < (uint64_t)b->size) {
        if (end_out) *end_out = end;
        return 1;
    }
    return 0;
}

static int fp_room_extra_map(int bank)
{
    if (bank < 0 || bank > 1) return -1;
    if (s_room_extra[bank].mapped) return 0;
    const char *name = bank == 0 ? "OpenRecetPipeRoom0" : "OpenRecetPipeRoom1";
    return fp_bank_alloc(&s_room_extra[bank], name,
                         (unsigned)FP_POOL_ROOM_EXTRA_BYTES);
}

/* Best-fit across the primary bank and its extra chunk.  The two chunks
 * have independent bump cursors, so a failed large request in one never
 * reuses bytes of the other; both are reset together only by
 * fp_pool_select_bank() after the owning frame was proven complete. */
static void *fp_room_alloc_pair(int bank, fp_pool_bank *primary,
                                fp_pool_bank *extra,
                                unsigned size, unsigned alignment, int aligned)
{
    uint64_t pend = 0, eend = 0;
    int pfit = fp_room_bank_probe(primary, size, alignment, aligned, &pend);
    int efit = fp_room_bank_probe(extra, size, alignment, aligned, &eend);
    if (!pfit && !efit && extra && !extra->mapped) {
        if (fp_room_extra_map(bank) == 0)
            efit = fp_room_bank_probe(extra, size, alignment, aligned, &eend);
    }
    if (pfit && efit) {
        /* Use the chunk that wastes less remaining space. */
        unsigned pleft = (unsigned)((uint64_t)primary->size - pend);
        unsigned eleft = (unsigned)((uint64_t)extra->size - eend);
        if (eleft < pleft) pfit = 0;
        else efit = 0;
    }
    if (pfit) return fp_pool_private_alloc(primary, size, alignment, aligned);
    if (efit) return fp_pool_private_alloc(extra, size, alignment, aligned);
    return NULL;
}

/* Grow one parity bank from 128 KiB to 384 KiB (the baseline bank plus the
 * full 256 KiB VITA_POOL_ROOM budget) as one contiguous mapped block.  The
 * old 128 KiB block is freed only when no allocation from it can still be
 * referenced: either floor load drained all older frames, or the bank was
 * just selected for a new frame (previous same-parity frame proven complete).
 * Keeping the enlarged block contiguous prevents two-chunk bin-packing
 * waste at the 380 KiB boss-frame demand; the block stays mapped until
 * shutdown.  Returns 0 when the bank has the enlarged capacity. */
static int s_room_failed[2];
static int fp_room_upgrade_bank(int bank, int drained)
{
    if (bank < 0 || bank > 1) return -1;
    unsigned target = (unsigned)FP_POOL_BANK_BYTES +
                      (unsigned)FP_POOL_ROOM_EXTRA_BYTES;
    fp_pool_bank *b = &s_banks[bank];
    if (b->mapped && b->size >= target) return 0;
    /* A failed upgrade is retried only at the next floor load, never per picture. */
    if (!drained && s_room_failed[bank]) return -1;
    s_room_failed[bank] = 0;
    if (s_room_extra[bank].mapped) fp_bank_free(&s_room_extra[bank]);
    if (!b->mapped) return -1;
    if (!drained && b->index != 0) return -1;
    fp_bank_free(b);
    const char *name = bank == 0 ? "OpenRecetPipePool0" : "OpenRecetPipePool1";
    if (fp_bank_alloc(b, name, target) < 0) {
        s_room_failed[bank] = 1;
        (void)fp_bank_alloc(b, name, (unsigned)FP_POOL_BANK_BYTES);
        return -1;
    }
    return 0;
}

int frame_pipeline_pool_room_prepare(void)
{
    if (!s_pool_active) return -1;
    int rc = 0;
    for (int i = 0; i < 2; ++i)
        if (fp_room_upgrade_bank(i, 1) < 0) rc = -1;
    return rc;
}
#endif

static void *fp_pool_blocked_alloc(unsigned size, unsigned alignment, int aligned)
{
    void *p = fp_pool_private_alloc(&s_banks[s_current_bank & 1],
                                    size, alignment, aligned);
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    if (!p)
        p = fp_room_alloc_pair(s_current_bank & 1,
                               &s_banks[s_current_bank & 1],
                               &s_room_extra[s_current_bank & 1],
                               size, alignment, aligned);
#endif
    if (p) return p;
    if (fp_emergency_ready() == 0)
        p = fp_pool_private_alloc(&s_emergency, size, alignment, aligned);
    return p;
}

/* This picture's own bank (with its VITA_POOL_ROOM extension when built). */
static void *fp_pool_bank_alloc(unsigned size, unsigned alignment, int aligned)
{
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    return fp_room_alloc_pair(s_current_bank & 1, &s_banks[s_current_bank & 1],
                              &s_room_extra[s_current_bank & 1],
                              size, alignment, aligned);
#else
    return fp_pool_private_alloc(&s_banks[s_current_bank & 1], size,
                                 alignment, aligned);
#endif
}

void *__wrap_vita2d_pool_malloc(unsigned int size)
{
    void *p;
    if (!s_pool_active) {
        p = __real_vita2d_pool_malloc(size);
    } else if (s_blocked) {
        p = fp_pool_blocked_alloc(size, 1u, 0);
    } else if (s_spill_stock) {
        p = __real_vita2d_pool_malloc(size);
    } else {
        p = fp_pool_bank_alloc(size, 1u, 0);
        if (!p) {
            s_spill_stock = 1;
            fp_pool_state_note_stock_spill();
            p = __real_vita2d_pool_malloc(size);
        }
    }
    if (!p) fp_pool_state_note_null_alloc();
    return p;
}

void *__wrap_vita2d_pool_memalign(unsigned int size, unsigned int alignment)
{
    void *p;
    if (!s_pool_active) {
        p = __real_vita2d_pool_memalign(size, alignment);
    } else if (s_blocked) {
        p = fp_pool_blocked_alloc(size, alignment, 1);
    } else if (s_spill_stock) {
        p = __real_vita2d_pool_memalign(size, alignment);
    } else {
        p = fp_pool_bank_alloc(size, alignment, 1);
        if (!p) {
            s_spill_stock = 1;
            fp_pool_state_note_stock_spill();
            p = __real_vita2d_pool_memalign(size, alignment);
        }
    }
    if (!p) fp_pool_state_note_null_alloc();
    return p;
}

unsigned int __wrap_vita2d_pool_free_space(void)
{
    if (!s_pool_active) return __real_vita2d_pool_free_space();
    if (s_spill_stock) return __real_vita2d_pool_free_space();
    fp_pool_bank *b = &s_banks[s_current_bank & 1];
    unsigned free_bytes = b->index < b->size ? b->size - b->index : 0u;
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    {
        const fp_pool_bank *x = &s_room_extra[s_current_bank & 1];
        if (x->mapped && x->index < x->size)
            free_bytes += x->size - x->index;
    }
#endif
    if (s_blocked && s_emergency.mapped)
        free_bytes += s_emergency.index < s_emergency.size ?
            s_emergency.size - s_emergency.index : 0u;
    return free_bytes;
}

void __wrap_vita2d_pool_reset(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!s_pool_active) { __real_vita2d_pool_reset(); return; }
    if (s_blocked) return; /* never rewind a bank the GPU may still read */
    if (s_spill_stock) { __real_vita2d_pool_reset(); return; }
    s_banks[s_current_bank & 1].index = 0;
#if defined(VITA_POOL_ROOM) && VITA_POOL_ROOM
    if (s_room_extra[s_current_bank & 1].mapped)
        s_room_extra[s_current_bank & 1].index = 0;
#endif
}

void frame_pipeline_start_drawing(void)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
    if (!frame_pipeline_is_active()) {
        vita2d_start_drawing();
        return;
    }
    int stock_fresh = 0, blocked_append = 0;
    int decision = fp_pool_state_begin_drawing(&stock_fresh, &blocked_append);
    (void)stock_fresh;
    (void)blocked_append;
    if (decision == 0) {
        (void)fp_pool_select_bank((int)(frame_pipeline_current_frame() & 1u));
        vita2d_start_drawing();
    } else if (decision == 1) {
        fp_pool_set_stock_fresh();
        vita2d_start_drawing();
    } else if (decision == 2) {
        fp_pool_force_blocked();
        /* Deliberately skip real start_drawing: it would inline-reset the
         * stock pool that an unknown/failed frame may still be reading.
         * The frame's draws still reach sceGxmEndScene, which is allowed to
         * close the unknown scene and trigger recovery. */
    } else {
        vita2d_start_drawing();
    }
}

#endif /* FRAME_PIPELINE_ENABLED */
