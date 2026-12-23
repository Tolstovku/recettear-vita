/* scene_cache.c — texture cache with one descriptor per user.
 * Pure C11; no allocation, file I/O, threads or SDK calls. */
#include "scene_cache.h"

#include <string.h>

#if VITA_SCENE_CACHE

static uint64_t sc_live_bytes(const scene_cache *c)
{
    uint64_t n = 0;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++)
        if (c->entries[i].occupied && c->entries[i].refs > 0)
            n += c->entries[i].bytes;
    return n;
}

static uint64_t sc_retained_bytes(const scene_cache *c)
{
    uint64_t n = 0;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++)
        if (c->entries[i].occupied) n += c->entries[i].bytes;
    return n;
}

static uint64_t sc_unreferenced_bytes(const scene_cache *c)
{
    uint64_t n = 0;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++)
        if (c->entries[i].occupied && c->entries[i].refs == 0)
            n += c->entries[i].bytes;
    return n;
}

static uint32_t sc_count(const scene_cache *c, int referenced_only)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++)
        if (c->entries[i].occupied &&
            (!referenced_only || c->entries[i].refs > 0)) n++;
    return n;
}

static int sc_find_owner(const scene_cache *c, const void *descriptor)
{
    for (uint32_t i = 0; i < SC_MAX_OWNERS; i++)
        if (c->owners[i].occupied && c->owners[i].descriptor == descriptor)
            return (int)i;
    return -1;
}

static int sc_free_owner_slot(const scene_cache *c)
{
    for (uint32_t i = 0; i < SC_MAX_OWNERS; i++)
        if (!c->owners[i].occupied) return (int)i;
    return -1;
}

void scene_cache_init(scene_cache *c, const scene_cache_ops *ops,
                      uint32_t max_entries, uint64_t max_bytes)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    if (ops) c->ops = *ops;
    if (max_entries > SC_MAX_ENTRIES) max_entries = SC_MAX_ENTRIES;
    c->max_entries = max_entries;
    c->max_bytes = max_bytes;
    c->initialized = 1;
}

static void sc_release_canonical(scene_cache *c, scene_cache_entry *e)
{
    if (e->occupied && c->ops.release)
        c->ops.release(e->canonical, e->width, e->height, c->ops.user);
    memset(e, 0, sizeof *e);
}

void scene_cache_shutdown(scene_cache *c)
{
    if (!c) return;
    /* Free all live owner descriptors first (no pixel ownership), then
     * release every canonical pixel allocation once. */
    for (uint32_t i = 0; i < SC_MAX_OWNERS; i++) {
        scene_cache_owner *o = &c->owners[i];
        if (!o->occupied) continue;
        if (c->ops.release_descriptor)
            c->ops.release_descriptor(o->descriptor, c->ops.user);
        c->descriptor_releases++;
        o->occupied = 0;
        o->descriptor = 0;
    }
    c->live_owners = 0;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++) {
        if (c->entries[i].occupied)
            sc_release_canonical(c, &c->entries[i]);
    }
    memset(c, 0, sizeof *c);
}

static int sc_key_matches(const scene_cache_entry *e, const char *name, int mips)
{
    return e->occupied && e->mips == (uint8_t)mips &&
           strncmp(e->key, name, SC_KEY_MAX) == 0;
}

/* Evict the least-recently-used unreferenced entry, if any. */
static int sc_evict_one(scene_cache *c)
{
    int best = -1;
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++) {
        scene_cache_entry *e = &c->entries[i];
        if (!e->occupied || e->refs != 0) continue;
        if (best < 0 || e->last_use < c->entries[best].last_use)
            best = (int)i;
    }
    if (best < 0) return 0;
    scene_cache_entry *e = &c->entries[best];
    c->evictions++;
    c->evicted_bytes += e->bytes;
    sc_release_canonical(c, e);
    return 1;
}

/* Bound retained bytes AFTER owners release: evict unreferenced LRU entries
 * until unreferenced_bytes <= max_bytes.  Referenced entries are never
 * evicted while live. */
static void sc_trim_retained(scene_cache *c)
{
    while (sc_unreferenced_bytes(c) > c->max_bytes) {
        if (!sc_evict_one(c)) break;
    }
}

#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
void scene_cache_trim(scene_cache *c)
{
    while (sc_evict_one(c)) {}
}
#endif

static int sc_reserve_slot(scene_cache *c)
{
    if (c->max_entries == 0) return -1;
    while (sc_count(c, 0) >= c->max_entries) {
        if (!sc_evict_one(c)) return -1;
    }
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++)
        if (!c->entries[i].occupied) return (int)i;
    return -1;
}

/* Create an owner clone of an occupied entry.  Returns descriptor or NULL.
 * On failure the caller rolls back (decrement refs on hit, or release/remove
 * canonical on a fresh miss). */
static void *sc_clone_owner(scene_cache *c, uint32_t entry_idx)
{
    scene_cache_entry *e = &c->entries[entry_idx];
    int owner_slot = sc_free_owner_slot(c);
    if (owner_slot < 0) {
        c->clone_failures++;
        return NULL;
    }
    void *descriptor = c->ops.clone_descriptor
        ? c->ops.clone_descriptor(e->canonical, c->ops.user) : NULL;
    if (!descriptor) {
        c->clone_failures++;
        return NULL;
    }
    scene_cache_owner *o = &c->owners[owner_slot];
    o->occupied = 1;
    o->descriptor = descriptor;
    o->entry = entry_idx;
    c->live_owners++;
    c->descriptor_clones++;
    e->refs++;
    return descriptor;
}

void *scene_cache_acquire(scene_cache *c, const char *name, int mips,
                          uint32_t *out_w, uint32_t *out_h,
                          uint64_t *out_bytes)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (out_bytes) *out_bytes = 0;
    if (!c || !c->initialized || !name || !*name) return 0;

    c->tick++;

    /* Hit: clone the canonical base descriptor for this owner. */
    for (uint32_t i = 0; i < SC_MAX_ENTRIES; i++) {
        scene_cache_entry *e = &c->entries[i];
        if (!sc_key_matches(e, name, mips)) continue;
        c->hits++;
        e->last_use = c->tick;
        void *desc = sc_clone_owner(c, i);
        if (!desc) return NULL; /* clone failure leaves refs/canonical intact */
        if (out_w) *out_w = e->width;
        if (out_h) *out_h = e->height;
        if (out_bytes) *out_bytes = e->bytes;
        return desc;
    }

    /* Miss: perform the exact first-use load into a fresh canonical. */
    c->misses++;
    c->load_calls++;
    uint32_t w = 0, h = 0;
    uint64_t bytes = 0;
    void *canonical = c->ops.load
        ? c->ops.load(name, mips, &w, &h, &bytes, c->ops.user) : 0;
    if (!canonical) {
        c->load_failures++;
        return 0;
    }
    c->loaded_bytes += bytes;

    size_t len = strlen(name);
    if (len >= SC_KEY_MAX) {
        /* Too long to key safely: return the private canonical uncached.
         * No other owner can receive it; release returns 0 so baseline
         * destroys it exactly once. */
        c->bypass_long_name++;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        if (out_bytes) *out_bytes = bytes;
        return canonical;
    }
    int slot = sc_reserve_slot(c);
    if (slot < 0) {
        /* Cannot retain: return private canonical uncached. */
        c->bypass_capacity++;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        if (out_bytes) *out_bytes = bytes;
        return canonical;
    }
    scene_cache_entry *e = &c->entries[slot];
    memset(e, 0, sizeof *e);
    memcpy(e->key, name, len + 1u);
    e->canonical = canonical;
    e->width = w;
    e->height = h;
    e->refs = 0;
    e->bytes = bytes;
    e->last_use = c->tick;
    e->mips = (uint8_t)mips;
    e->occupied = 1;

    void *desc = sc_clone_owner(c, (uint32_t)slot);
    if (!desc) {
        /* Roll back miss: release canonical once and remove entry; failure
         * leaves no resident entry and no leaked pixel memory. */
        sc_release_canonical(c, e);
        return NULL;
    }
    sc_trim_retained(c);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_bytes) *out_bytes = bytes;
    return desc;
}

int scene_cache_release(scene_cache *c, void *descriptor)
{
    if (!c || !c->initialized || !descriptor) return 0;
    int owner_idx = sc_find_owner(c, descriptor);
    if (owner_idx < 0) return 0; /* unknown or bypass canonical -> baseline */
    scene_cache_owner *o = &c->owners[owner_idx];
    uint32_t entry_idx = o->entry;
    o->occupied = 0;
    o->descriptor = 0;
    if (c->live_owners > 0) c->live_owners--;
    if (c->ops.release_descriptor)
        c->ops.release_descriptor(descriptor, c->ops.user);
    c->descriptor_releases++;
    if (entry_idx < SC_MAX_ENTRIES && c->entries[entry_idx].occupied) {
        scene_cache_entry *e = &c->entries[entry_idx];
        if (e->refs > 0) e->refs--;
        if (e->refs == 0) sc_trim_retained(c);
    }
    return 1;
}

void scene_cache_get_stats(const scene_cache *c, scene_cache_stats *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!c) return;
    out->entries = sc_count(c, 0);
    out->referenced_entries = sc_count(c, 1);
    out->live_owners = c->live_owners;
    out->retained_bytes = sc_retained_bytes(c);
    out->live_bytes = sc_live_bytes(c);
    out->unreferenced_bytes = sc_unreferenced_bytes(c);
    out->max_entries = c->max_entries;
    out->max_bytes = c->max_bytes;
    out->hits = c->hits;
    out->misses = c->misses;
    out->load_calls = c->load_calls;
    out->load_failures = c->load_failures;
    out->clone_failures = c->clone_failures;
    out->descriptor_clones = c->descriptor_clones;
    out->descriptor_releases = c->descriptor_releases;
    out->evictions = c->evictions;
    out->bypass_capacity = c->bypass_capacity;
    out->bypass_long_name = c->bypass_long_name;
    out->loaded_bytes = c->loaded_bytes;
    out->evicted_bytes = c->evicted_bytes;
}

#endif /* VITA_SCENE_CACHE */
