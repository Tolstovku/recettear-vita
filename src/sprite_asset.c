#include "sprite_asset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "button_hint.h"
#include "storage.h"

#define SPRITE_FAIL_MEMO 1

#if SPRITE_FAIL_MEMO
#define SPRITE_FAIL_MAX       256u
#define SPRITE_FAIL_NAME_MAX  128u
static char     g_fail_key[SPRITE_FAIL_MAX][SPRITE_FAIL_NAME_MAX];
static unsigned g_fail_gen[SPRITE_FAIL_MAX];
static unsigned g_fail_count;
static unsigned long long g_fail_hits;
static unsigned long long g_fail_lookups;
static unsigned long long g_fail_inserts;

/* Build the failure identity from both lookup names.  A supplied path is
 * tried first and the archive entry is the fallback, so two calls with the
 * same loose path but different archive entries are distinct lookups.  When
 * both name the same asset (the common game call shape) the key stays the
 * single name so long paths still fit.  Returns 0 when no bounded key can be
 * formed (the caller then simply skips the memo for this lookup). */
static int sprite_memo_build_key(char *out, size_t cap,
                                 const char *loose_path, const char *entry)
{
    const char *a = (loose_path && loose_path[0]) ? loose_path : NULL;
    const char *b = (entry && entry[0]) ? entry : NULL;
    if (a && b && strcmp(a, b) == 0) b = NULL;
    if (!a) { a = b; b = NULL; }
    if (!a) return 0;
    if (!b) {
        size_t n = strlen(a);
        if (n >= cap) return 0;
        memcpy(out, a, n + 1u);
        return 1;
    }
    int n = snprintf(out, cap, "%u:%s|%s", (unsigned)strlen(a), a, b);
    return n > 0 && (size_t)n < cap;
}

static int sprite_memo_find_locked(const char *key, unsigned gen)
{
    for (unsigned i = 0; i < g_fail_count; ++i)
        if (g_fail_gen[i] == gen && strcmp(g_fail_key[i], key) == 0)
            return (int)i;
    return -1;
}

static void sprite_memo_remove_locked(const char *key)
{
    for (unsigned i = 0; i < g_fail_count; ) {
        if (strcmp(g_fail_key[i], key) == 0) {
            unsigned last = g_fail_count - 1u;
            if (i != last) {
                memcpy(g_fail_key[i], g_fail_key[last], SPRITE_FAIL_NAME_MAX);
                g_fail_gen[i] = g_fail_gen[last];
            }
            g_fail_count--;
        } else {
            ++i;
        }
    }
}

/* Drop entries left over from an earlier storage generation so a re-init can
 * never exhaust the bounded table with stale failures. */
static void sprite_memo_prune_stale_locked(unsigned gen)
{
    for (unsigned i = 0; i < g_fail_count; ) {
        if (g_fail_gen[i] != gen) {
            unsigned last = g_fail_count - 1u;
            if (i != last) {
                memcpy(g_fail_key[i], g_fail_key[last], SPRITE_FAIL_NAME_MAX);
                g_fail_gen[i] = g_fail_gen[last];
            }
            g_fail_count--;
        } else {
            ++i;
        }
    }
}

void sprite_asset_memo_reset(void)
{
    storage_asset_lock();
    g_fail_count = 0;
    g_fail_hits = 0;
    g_fail_lookups = 0;
    g_fail_inserts = 0;
    storage_asset_unlock();
}

unsigned sprite_asset_memo_entries(void) { return g_fail_count; }
unsigned long long sprite_asset_memo_hits(void) { return g_fail_hits; }
unsigned long long sprite_asset_memo_lookups(void) { return g_fail_lookups; }
unsigned long long sprite_asset_memo_inserts(void) { return g_fail_inserts; }
#endif

static uint8_t *read_loose(const char *path, size_t *size)
{
#ifdef __vita__
    FILE *file = storage_open_loose(path);
#else
    FILE *file = fopen(path, "rb");
#endif
    if (!file)
        return NULL;

    long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : 0;
    uint8_t *data = NULL;
    if (length > 0 && fseek(file, 0, SEEK_SET) == 0) {
        data = malloc((size_t)length);
        if (data && fread(data, 1, (size_t)length, file) == (size_t)length) {
            *size = (size_t)length;
        } else {
            free(data);
            data = NULL;
        }
    }
    fclose(file);
    return data;
}

int sprite_asset_load(const char *loose_path, const char *entry, sprite_image *image)
{
#if SPRITE_FAIL_MEMO
    char keybuf[SPRITE_FAIL_NAME_MAX] = {0};
    const char *key = keybuf;
    unsigned gen = storage_generation();
    int have_key = sprite_memo_build_key(keybuf, sizeof keybuf,
                                         loose_path, entry);
    if (have_key) {
        storage_asset_lock();
        g_fail_lookups++;
        int hit = sprite_memo_find_locked(key, gen) >= 0;
        if (hit) g_fail_hits++;
        storage_asset_unlock();
        if (hit) return 0;
    }
#endif
    size_t size = 0;
    uint8_t *data = loose_path ? read_loose(loose_path, &size) : NULL;
    if (!data) {
        size = storage_get_size(entry);
        if (!size) {
#if SPRITE_FAIL_MEMO
            if (have_key) {
                storage_asset_lock();
                if (g_fail_count >= SPRITE_FAIL_MAX)
                    sprite_memo_prune_stale_locked(gen);
                if (g_fail_count < SPRITE_FAIL_MAX &&
                    sprite_memo_find_locked(key, gen) < 0) {
                    memcpy(g_fail_key[g_fail_count], key, strlen(key) + 1u);
                    g_fail_gen[g_fail_count] = gen;
                    g_fail_count++;
                    g_fail_inserts++;
                }
                storage_asset_unlock();
            }
#endif
            return 0;
        }
        data = malloc(size);
        if (!data) {
            /* Allocation failure is transient; do not memoize it as a
             * permanent missing/corrupt asset. */
            return 0;
        }
        size = storage_read(entry, data);
    }

    int decoded = size && sprite_image_decode(data, size, image);
    free(data);
#if BUTTON_HINTS
    if (decoded)
        button_hint_patch_image(entry, image->pixels, image->width, image->height);
#endif
#if SPRITE_FAIL_MEMO
    if (have_key) {
        storage_asset_lock();
        if (!decoded) {
            if (g_fail_count >= SPRITE_FAIL_MAX)
                sprite_memo_prune_stale_locked(gen);
            if (g_fail_count < SPRITE_FAIL_MAX &&
                sprite_memo_find_locked(key, gen) < 0) {
                memcpy(g_fail_key[g_fail_count], key, strlen(key) + 1u);
                g_fail_gen[g_fail_count] = gen;
                g_fail_count++;
                g_fail_inserts++;
            }
        } else {
            sprite_memo_remove_locked(key);
        }
        storage_asset_unlock();
    }
#endif
    return decoded;
}
