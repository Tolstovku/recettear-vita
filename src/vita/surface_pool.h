#pragma once
#include <stdint.h>
#include <string.h>
#include <psp2/kernel/sysmem.h>
#include <vita2d.h>
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif

/* Each draw needs contiguous memory. Keep mapped pages across frames and
 * leave libvita2d's pool available for indices, actors and the 2D passes.
 * Bounded free ranges let a caller return the unused tail of a just-finished
 * batch chunk even when another allocation (e.g. a prep-bank geometry copy)
 * was made after it; only unreferenced bytes are ever placed in this list. */
#ifndef SURFACE_POOL_MAX_FREE
#define SURFACE_POOL_MAX_FREE 128u
#endif
typedef struct {
    SceUID uid;
    uint8_t *data;
    unsigned size, used;
} surface_page;
typedef struct {
    unsigned page, offset, size;   /* aligned bytes within pages[page].data */
} surface_free_range;
typedef struct {
    surface_page pages[32];
    unsigned count, cursor, bytes;
    unsigned free_count;
    surface_free_range free_ranges[SURFACE_POOL_MAX_FREE];
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    unsigned min_page;   /* 0 = stock 1 MiB minimum page; pipeline banks 64 KiB */
#endif
} surface_pool;

static inline void surface_clear_offsets(surface_pool *pool)
{
    for (unsigned i=0;i<pool->count;i++) pool->pages[i].used=0;
    pool->cursor=pool->bytes=0;
    pool->free_count=0;
}

static inline void surface_reset(surface_pool *pool)
{
    /* Caller must wait for the previous frame's GXM work before reuse. */
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        if (!frame_pipeline_surface_reset_allowed()) return;
        frame_pipeline_hazard_fence();
    } else {
#if LATE_PRESENT_ENABLED
        late_present_hazard_fence();
#endif
    }
#else
#if LATE_PRESENT_ENABLED
    late_present_hazard_fence();
#endif
#endif
    surface_clear_offsets(pool);
}

static inline void surface_destroy(surface_pool *pool)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain GPU-mapped pages while scene lifecycle is unsafe */
#endif
#if LATE_PRESENT_ENABLED
    /* Unmapping/freeing GPU-mapped pages requires completion. */
    if (pool->count) late_present_hazard_fence();
#endif
    while (pool->count) {
        surface_page *p=&pool->pages[--pool->count];
        sceGxmUnmapMemory(p->data);
        sceKernelFreeMemBlock(p->uid);
    }
    memset(pool,0,sizeof(*pool));
}

static inline int surface_free_add(surface_pool *pool, unsigned page,
                                   unsigned offset, unsigned size)
{
    if (!size) return 1;
    for (unsigned i = 0; i < pool->free_count; ) {
        surface_free_range *r = &pool->free_ranges[i];
        if (r->page == page && r->offset + r->size == offset) {
            offset = r->offset;
            size += r->size;
            for (unsigned j = i; j + 1 < pool->free_count; ++j)
                pool->free_ranges[j] = pool->free_ranges[j + 1];
            pool->free_count--;
            continue;
        }
        if (r->page == page && offset + size == r->offset) {
            size += r->size;
            for (unsigned j = i; j + 1 < pool->free_count; ++j)
                pool->free_ranges[j] = pool->free_ranges[j + 1];
            pool->free_count--;
            continue;
        }
        ++i;
    }
    if (pool->free_count >= SURFACE_POOL_MAX_FREE) return 0;
    pool->free_ranges[pool->free_count++] =
        (surface_free_range){page, offset, size};
    return 1;
}

static inline void *surface_alloc(surface_pool *pool, unsigned bytes)
{
    if (!bytes || bytes>4u*1024*1024) return NULL;
    bytes=(bytes+15u)&~15u;
    /* Reuse a previously returned unused tail first (best fit). */
    unsigned best = pool->free_count, best_size = 0xffffffffu;
    for (unsigned i = 0; i < pool->free_count; ++i) {
        const surface_free_range *r = &pool->free_ranges[i];
        if (r->size >= bytes && r->size < best_size) {
            best = i;
            best_size = r->size;
        }
    }
    if (best < pool->free_count) {
        surface_free_range *r = &pool->free_ranges[best];
        void *ptr = pool->pages[r->page].data + r->offset;
        if (r->size == bytes) {
            for (unsigned j = best; j + 1 < pool->free_count; ++j)
                pool->free_ranges[j] = pool->free_ranges[j + 1];
            pool->free_count--;
        } else {
            r->offset += bytes;
            r->size -= bytes;
        }
        pool->bytes += bytes;
        return ptr;
    }
    unsigned start=pool->cursor<pool->count?pool->cursor:0;
    for (unsigned n=0;n<pool->count;n++) {
        unsigned i=start+n;
        if (i>=pool->count) i-=pool->count;
        surface_page *p=&pool->pages[i];
        if (bytes>p->size-p->used) continue;
        void *ptr=p->data+p->used;
        p->used+=bytes;
        pool->bytes+=bytes;
        pool->cursor=i;
        return ptr;
    }
    if (pool->count>=sizeof pool->pages/sizeof pool->pages[0]) return NULL;
    unsigned size=(bytes+4095u)&~4095u;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    {
        /* Pipeline live banks start at 64 KiB lazy pages so two frames of
         * typical surface data stay small (measured dungeon peak 651 KiB).
         * As the 32-page table fills, grow later pages geometrically so the
         * total capacity at a full table is never below the stock 32 x 1 MiB
         * table and heavy floors/bosses cannot lose draws to the old 2 MiB
         * ceiling.  (Last five pages: 1+2+4+8+16 MiB = 31 MiB plus the 27
         * preceding 64 KiB pages = 32.6875 MiB >= 32 MiB stock.) */
        unsigned min_page = pool->min_page ? pool->min_page : 1024u*1024u;
        if (size < min_page) size = min_page;
        if (pool->min_page) {
            const unsigned slots =
                (unsigned)(sizeof pool->pages / sizeof pool->pages[0]);
            const unsigned grow_start = slots > 5u ? slots - 5u : 0u;
            unsigned idx = pool->count;
            if (idx >= grow_start) {
                unsigned shift = idx - grow_start;
                if (shift > 12u) shift = 12u;
                unsigned long long grow =
                    ((unsigned long long)(1024u * 1024u)) << shift;
                if (grow > 0x7fffffffull) grow = 0x7fffffffull;
                if ((unsigned long long)size < grow) size = (unsigned)grow;
            }
        }
    }
#else
    if (size<1024*1024) size=1024*1024;
#endif
    SceUID uid=sceKernelAllocMemBlock("OpenRecetSurface",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW,size,NULL);
    if (uid<0) return NULL;
    void *data=NULL;
    if (sceKernelGetMemBlockBase(uid,&data)<0 ||
        sceGxmMapMemory(data,size,SCE_GXM_MEMORY_ATTRIB_READ)<0) {
        sceKernelFreeMemBlock(uid);
        return NULL;
    }
    pool->cursor=pool->count;
    pool->pages[pool->count++]=(surface_page){uid,data,size,bytes};
    pool->bytes+=bytes;
    return data;
}

/* Return the unused tail of an allocation: bytes [ptr+keep_bytes,
 * ptr+old_bytes).  The kept prefix stays mapped/allocated for its full GPU
 * lifetime (callers must never trim bytes referenced by submitted or
 * submitting GXM work).  At the top of a page the bump offset shrinks and
 * any adjacent free suffix is absorbed; otherwise a bounded free range is
 * recorded for later reuse.  No page is unmapped or freed here.  Returns the
 * bytes released, or 0 for invalid arguments/overlap/free-table exhaustion. */
static inline unsigned surface_trim_tail(surface_pool *pool, void *ptr,
                                         unsigned old_bytes, unsigned keep_bytes)
{
    if (!pool || !ptr || !old_bytes || keep_bytes > old_bytes) return 0u;
    unsigned old_aligned = (old_bytes + 15u) & ~15u;
    unsigned keep_aligned = (keep_bytes + 15u) & ~15u;
    if (keep_aligned > old_aligned) keep_aligned = old_aligned;
    unsigned cut = old_aligned - keep_aligned;
    if (!cut) return 0u;
    uintptr_t at = (uintptr_t)ptr;
    for (unsigned i = 0; i < pool->count; ++i) {
        surface_page *p = &pool->pages[i];
        uintptr_t base = (uintptr_t)p->data;
        if (at < base || at > base + p->used) continue;
        uintptr_t offset_u = at - base;
        if (offset_u > 0xffffffffu) return 0u;
        unsigned offset = (unsigned)offset_u;
        if (offset + old_aligned > p->used) return 0u;
        unsigned keep_end = offset + keep_aligned;
        unsigned end = offset + old_aligned;
        for (unsigned f = 0; f < pool->free_count; ++f) {
            const surface_free_range *r = &pool->free_ranges[f];
            if (r->page != i) continue;
            if (r->offset < end && offset < r->offset + r->size)
                return 0u; /* overlaps an already-released range */
        }
        if (cut > p->used || cut > pool->bytes) return 0u;
        if (end == p->used) {
            unsigned new_top = keep_end;
            for (;;) {
                unsigned found = pool->free_count;
                for (unsigned f = 0; f < pool->free_count; ++f) {
                    const surface_free_range *r = &pool->free_ranges[f];
                    if (r->page == i && r->offset + r->size == new_top) {
                        found = f;
                        new_top = r->offset;
                        break;
                    }
                }
                if (found == pool->free_count) break;
                for (unsigned j = found; j + 1 < pool->free_count; ++j)
                    pool->free_ranges[j] = pool->free_ranges[j + 1];
                pool->free_count--;
            }
            p->used = new_top;
        } else {
            if (!surface_free_add(pool, i, keep_end, cut)) return 0u;
        }
        pool->bytes -= cut;
        return cut;
    }
    return 0u;
}

/* The shared pool uses the same end-of-frame wait as mapped pages.
 * Running out of pages must never silently change the texture operation. */
static inline void *surface_buffer(surface_pool *pool,unsigned bytes)
{
    void *p=surface_alloc(pool,bytes);
    if (p || !bytes || bytes>vita2d_pool_free_space()) return p;
    return vita2d_pool_memalign(bytes,16);
}
