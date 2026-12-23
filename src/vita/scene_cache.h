/*
 * scene_cache.h — counted scene texture cache.
 *
 * Callers change descriptor state (for example room.c load_sheet sets POINT
 * on chr sheets while sysassets/preload expect LINEAR), so owners must not
 * share one descriptor.  The cache shares ONLY the immutable pixel memory: each entry owns one private
 * canonical texture (heavy pixel/memblock allocation, never returned to
 * callers), and every scene_cache_acquire() returns a fresh per-owner
 * descriptor clone via ops.clone_descriptor().  Callers may mutate their
 * own descriptor (filters, address modes, format, etc.) without affecting
 * other owners or the canonical base descriptor.  scene_cache_release()
 * frees the owner descriptor immediately and drops the canonical refcount;
 * the canonical pixel memory is freed once by ops.release(canonical) only
 * on LRU eviction (refs==0) or shutdown, after the integration callback has
 * waited for GPU completion (vita_sprite_destroy).
 *
 * Pixel-data writers must never receive a cached descriptor.   The
 * users of get_datap() are safe: vita_sprite.c writes only to a fresh
 * canonical texture inside ops.load, attract.c and font_upload.c write to
 * textures they made themselves, and main.c only reads.
 * scene_cache_acquire() never returns the canonical pointer for a cached
 * entry; bypass entries (too-long name / capacity full / clone failure
 * fallback) return an uncached canonical that no other owner can share and
 * whose release returns 0 so the caller frees it via the baseline path.
 *
 * Keys: exact asset name + mips mode.  Bounds: max_entries caps live+retained
 * entries; max_bytes caps unreferenced retained bytes after owners release
 * (live working-set textures are not evicted while referenced).  Eviction is
 * LRU over refs==0 entries only.  Failed loads are never cached (retry
 * reaches ops.load again).  No threads, file I/O or allocation in the cache
 * module itself (the clone callback in the integration allocates the small
 * owner descriptor; malloc failure fails acquire like a texture-create
 * failure and rolls back a miss without leaking canonical pixels).
 */
#ifndef OPENRECET_SCENE_CACHE_H
#define OPENRECET_SCENE_CACHE_H

#ifndef VITA_SCENE_CACHE
#define VITA_SCENE_CACHE 0
#endif

#include <stddef.h>
#include <stdint.h>

#define SC_KEY_MAX 128u
#define SC_MAX_ENTRIES 128u
#define SC_MAX_OWNERS 512u
#define SC_DEFAULT_MAX_ENTRIES 128u
#define SC_DEFAULT_MAX_BYTES (8u * 1024u * 1024u)

typedef struct scene_cache_ops {
    /* First-use load: file/fallback + decode + upload; returns a fresh
     * canonical texture owning pixel memory, or NULL on failure.  It is the
     * only descriptor handed to the upload/get_datap writer path and is
     * never returned to cache owners. */
    void *(*load)(const char *name, int mips, uint32_t *out_w,
                  uint32_t *out_h, uint64_t *out_bytes, void *user);
    /* Allocate an owner descriptor copying the canonical's base descriptor
     * state (SceGxmTexture) with independent mutable fields and no ownership
     * of the pixel allocation.  Returns NULL on allocation failure. */
    void *(*clone_descriptor)(const void *canonical, void *user);
    /* Free one owner descriptor (not the pixel allocation). */
    void (*release_descriptor)(void *owner_descriptor, void *user);
    /* Free canonical texture + pixel memory once, after GPU completion. */
    void (*release)(void *canonical, uint32_t w, uint32_t h, void *user);
    void *user;
} scene_cache_ops;

typedef struct scene_cache_entry {
    char key[SC_KEY_MAX];
    void *canonical;
    uint32_t width, height;
    uint32_t refs;             /* live owner descriptors */
    uint64_t bytes;
    uint64_t last_use;
    uint8_t mips;
    uint8_t occupied;
} scene_cache_entry;

typedef struct scene_cache_owner {
    void *descriptor;
    uint32_t entry;
    uint8_t occupied;
} scene_cache_owner;

typedef struct scene_cache {
    scene_cache_ops ops;
    scene_cache_entry entries[SC_MAX_ENTRIES];
    scene_cache_owner owners[SC_MAX_OWNERS];
    uint32_t max_entries;
    uint64_t max_bytes;
    uint64_t tick;
    uint8_t initialized;
    uint32_t live_owners;
    uint32_t hits;
    uint32_t misses;
    uint32_t load_calls;
    uint32_t load_failures;
    uint32_t clone_failures;
    uint32_t descriptor_clones;
    uint32_t descriptor_releases;
    uint32_t evictions;
    uint32_t bypass_capacity;
    uint32_t bypass_long_name;
    uint64_t loaded_bytes;
    uint64_t evicted_bytes;
} scene_cache;

typedef struct scene_cache_stats {
    uint32_t entries;
    uint32_t referenced_entries;
    uint32_t live_owners;
    uint64_t retained_bytes;       /* live + unreferenced cached pixel bytes */
    uint64_t live_bytes;           /* canonical bytes with refs > 0 */
    uint64_t unreferenced_bytes;   /* retained after owners released */
    uint32_t max_entries;
    uint64_t max_bytes;
    uint32_t hits;
    uint32_t misses;
    uint32_t load_calls;
    uint32_t load_failures;
    uint32_t clone_failures;
    uint32_t descriptor_clones;
    uint32_t descriptor_releases;
    uint32_t evictions;
    uint32_t bypass_capacity;
    uint32_t bypass_long_name;
    uint64_t loaded_bytes;
    uint64_t evicted_bytes;
} scene_cache_stats;

#if VITA_SCENE_CACHE

void scene_cache_init(scene_cache *c, const scene_cache_ops *ops,
                      uint32_t max_entries, uint64_t max_bytes);
/* Release every owner descriptor and canonical texture; clears stats. */
void scene_cache_shutdown(scene_cache *c);
/* Acquire an owner descriptor (fresh clone on hit/miss; canonical only for
 * an uncached bypass).  Returns NULL on load/clone failure. */
void *scene_cache_acquire(scene_cache *c, const char *name, int mips,
                          uint32_t *out_w, uint32_t *out_h,
                          uint64_t *out_bytes);
/* Release one owner descriptor.  Returns 1 if owned by the cache (descriptor
 * freed, resident canonical may remain retained), 0 if unknown/bypass
 * canonical (caller frees via baseline path). */
int scene_cache_release(scene_cache *c, void *descriptor);
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
/* Release every entry without an owner. */
void scene_cache_trim(scene_cache *c);
#endif
void scene_cache_get_stats(const scene_cache *c, scene_cache_stats *out);

#else

#define scene_cache_init(c, ops, n, b)           ((void)0)
#define scene_cache_shutdown(c)                  ((void)0)
#define scene_cache_acquire(c, n, m, w, h, by)   ((void *)0)
#define scene_cache_release(c, t)                (0)
#define scene_cache_get_stats(c, o)              ((void)0)

#endif /* VITA_SCENE_CACHE */

#endif /* OPENRECET_SCENE_CACHE_H */
