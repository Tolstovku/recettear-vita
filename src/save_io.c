/*
 * save_io.c — see save_io.h.
 *
 * Engine source: FUN_004902fe @ 0x4902fe (682 bytes): the current layout and
 * the two older ones, by file size.
 */

#include "save_io.h"

#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
#include "vita/dungeon_bench.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__vita__) || defined(OPENRECET_TEST_VITA_SAVE_IO)
#include <sys/stat.h>
#define SAVE_IO_VITA_RECOVERY 1
#endif

#include "save_bank.h"
#include "save_work.h"   /* the live working arena (commit source) */

int g_save_loaded_known_format = 0;

/* ─── arena scan ─────────────────────────────────────────────────────── */

void save_io_scan_for_title_menu(scene_title_save_t *out)
{
    memset(out, 0, sizeof *out);

    /* GOG 0x49a4d4 tests the word at DAT_056e5788. The next two
     * header bytes are independent of the title unlock. */
    const uint8_t *header = save_arena_base();
    out->hidden_char_unlocked = header[0x18] || header[0x19];

    /* Per-bank scan — engine FUN_0049a324 + FUN_0049a43d, fused.
     *
     *   has_any_score:        any bank[2] (int32) > 0
     *   has_any_adv_cleared:  any bank[2] > 0 AND bank[0xb759] == 3
     *   has_any_adv8_cleared: any item in the above bank's items list
     *                         (bank[6..6+ITEM_COUNT-1]) has (item >> 6)
     *                         in the [0xd49, 0xd50] range
     *
     * The engine drives this on init then caches into local_8 = uVar1
     * bitmask. We expose the three flags individually instead.
     */
    for (int b = 0; b < SAVE_BANK_COUNT; b++) {
        uint32_t *bank = save_bank_dwords_at(b);
        if (!bank) continue;

        int32_t score = (int32_t)bank[2];
        if (score <= 0) continue;

        out->has_any_score = 1;

        if (bank[0xb759] != 3) continue;

        out->has_any_adv_cleared = 1;

        if (save_bank_postgame_eligible(bank))
            out->has_any_adv8_cleared = 1;
    }
}

/* ─── file probe ─────────────────────────────────────────────────────── */

static int read_whole_file(const char *path, uint8_t **out_buf, long *out_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;

    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0; }
    long size = ftell(fp);
    if (size <= 0) { fclose(fp); return 0; }
#ifdef SAVE_IO_VITA_RECOVERY
    if (size != SAVE_IO_MAX_SIZE && size != SAVE_IO_MODERN_SIZE &&
        size != SAVE_IO_ANCIENT_SIZE) {
        fprintf(stderr, "save_io: skipping incomplete or unknown save %s (%ld bytes)\n",
                path, size);
        fclose(fp);
        return 0;
    }
#endif
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 0; }

    uint8_t *buf = (uint8_t *)malloc((size_t)size);
    if (!buf) { fclose(fp); return 0; }

    size_t got = fread(buf, 1, (size_t)size, fp);
    fclose(fp);

    if (got != (size_t)size) {
        free(buf);
        return 0;
    }

#ifdef SAVE_IO_VITA_RECOVERY
    if (size == SAVE_IO_MAX_SIZE) {
        uint32_t magic;
        memcpy(&magic, buf, sizeof magic);
        if (magic != SAVE_BANK_MAGIC) {
            fprintf(stderr, "save_io: skipping invalid save header in %s\n", path);
            free(buf);
            return 0;
        }
    }
#endif

    *out_buf  = buf;
    *out_size = size;
    return 1;
}

#ifdef SAVE_IO_VITA_RECOVERY
/* Never re-import a save over an intentionally empty slot. Empty slots
 * can have an unstamped checksum, so use the stored playtime and stamp
 * to distinguish them from a damaged committed slot. */
static void recover_damaged_slots(const char *const *paths, size_t count)
{
    unsigned char damaged[SAVE_BANK_COUNT] = {0};
    unsigned remaining = 0;
    for (int slot = 0; slot < SAVE_BANK_COUNT; ++slot) {
        const uint32_t *bank = save_bank_dwords_at(slot);
        if ((bank[SAVE_BANK_FIELD_PLAYTIME] || bank[SAVE_BANK_FIELD_CHECKSUM]) &&
            (bank[SAVE_BANK_FIELD_MAGIC] != SAVE_BANK_MAGIC || !save_bank_checksum_ok(slot))) {
            damaged[slot] = 1;
            ++remaining;
        }
    }
    if (!remaining) return;

    uint32_t *copy = malloc(SAVE_BANK_STRIDE_BYTES);
    if (!copy) return;
    for (size_t i = 0; i < count && remaining != 0; ++i) {
        if (!paths[i]) continue;
        FILE *file = fopen(paths[i], "rb");
        if (!file) continue;
        uint32_t magic;
        if (fseek(file, 0, SEEK_END) == 0 && ftell(file) == SAVE_BANK_ARENA_BYTES &&
            fseek(file, 0, SEEK_SET) == 0 && fread(&magic, sizeof magic, 1, file) == 1 &&
            magic == SAVE_BANK_MAGIC) {
            for (int slot = 0; slot < SAVE_BANK_COUNT && remaining != 0; ++slot) {
                if (!damaged[slot]) continue;
                const long offset = SAVE_BANK_HEADER_BYTES + (long)slot * SAVE_BANK_STRIDE_BYTES;
                if (fseek(file, offset, SEEK_SET) != 0 ||
                    fread(copy, SAVE_BANK_STRIDE_BYTES, 1, file) != 1)
                    continue;
                if (copy[SAVE_BANK_FIELD_MAGIC] != SAVE_BANK_MAGIC ||
                    !save_bank_data_checksum_ok(copy))
                    continue;
                memcpy(save_bank_dwords_at(slot), copy, SAVE_BANK_STRIDE_BYTES);
                damaged[slot] = 0;
                --remaining;
                fprintf(stderr, "save_io: recovered slot %d from %s\n", slot, paths[i]);
            }
        }
        fclose(file);
    }
    free(copy);
}
#endif

/* The two older layouts of FUN_004902fe.  Each bank is taken over when its own
 * checksum holds, else seeded fresh; either way it is stamped again.
 *   0x11efce0 (0x4903b4): stride 0x2de94, 0xb78d dwords carried over;
 *   0x0f30ae0 (0x490472): stride 0x26e14, 12800 items (the rest of the list
 *                         empty), then 0x697f dwords from behind the list. */
static void convert_old_layout(const uint8_t *file, int oldest)
{
    const size_t stride = oldest ? 0x26e14u : 0x2de94u;
    const int summed = oldest ? 0x9b83 : 0xb7a3;
    memcpy(save_arena_base(), file, SAVE_BANK_HEADER_BYTES);
    for (int slot = 0; slot < SAVE_BANK_COUNT; ++slot) {
        const uint32_t *old = (const uint32_t *)(const void *)
            (file + SAVE_BANK_HEADER_BYTES + (size_t)slot * stride);
        uint32_t *bank = save_bank_dwords_at(slot);
        uint32_t sum = 0;
        for (int i = 0; i < summed; ++i) sum += old[i];
        memset(bank, 0, SAVE_BANK_STRIDE_BYTES);
        if (old[1] != SAVE_BANK_MAGIC || sum != old[stride / 4 - 1]) {
            save_bank_init_record(bank);
        } else if (!oldest) {
            memcpy(bank, old, 0xb78du * 4u);
        } else {
            memcpy(bank, old, 6u * 4u);
            memset(bank + 0xc814 / 4, 0xff, 0x1c21u * 4u);
            memcpy(bank + 6, old + 6, 0x3200u * 4u);
            memcpy(bank + 0x13898 / 4, old + 0xc818 / 4, 0x697fu * 4u);
        }
        save_bank_stamp_checksum(slot);
    }
}

int save_io_try_load(const char *primary, const char *backup)
{
#ifdef SAVE_IO_VITA_RECOVERY
    char previous_primary[656], previous_backup[656];
    const char *paths[] = { primary, NULL, backup, NULL };
    if (primary && snprintf(previous_primary, sizeof previous_primary,
                            "%s.prev", primary) < (int)sizeof previous_primary)
        paths[1] = previous_primary;
    if (backup && snprintf(previous_backup, sizeof previous_backup,
                           "%s.prev", backup) < (int)sizeof previous_backup)
        paths[3] = previous_backup;
#else
    const char *paths[] = { primary, backup };
#endif

    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        if (!paths[i]) continue;

        uint8_t *buf  = NULL;
        long     size = 0;
        if (!read_whole_file(paths[i], &buf, &size)) {
            /* fopen failed OR file unreadable — try the next path.
             * Engine behaviour: file missing also calls save_bank_init_all
             * + scratch-copy; we skip that because the caller already
             * invoked save_bank_init_all to seed the arena. */
            continue;
        }

        uint8_t *arena = save_arena_base();

        if ((uint32_t)size > SAVE_IO_MAX_SIZE) {
            fprintf(stderr,
                    "save_io: %s — size=%ld > arena max (%u); "
                    "discarding and re-init'ing arena\n",
                    paths[i], size, SAVE_IO_MAX_SIZE);
            save_bank_init_all();
            free(buf);
            return 1;
        }

        if ((uint32_t)size == SAVE_IO_MODERN_SIZE ||
            (uint32_t)size == SAVE_IO_ANCIENT_SIZE) {
            convert_old_layout(buf, (uint32_t)size == SAVE_IO_ANCIENT_SIZE);
            g_save_loaded_known_format = 1;
            /* DAT_095d3728 = 1: the verify sweep stays off */
            save_bank_set_skip_verify(1);
            save_bank_init_all();
        } else {
            /* Engine's third bucket — "any other size <= arena_bytes".
             * The CF EN Steam release writes saves that land exactly
             * here (size == SAVE_BANK_ARENA_BYTES = 0x011f7530). */
            memcpy(arena, buf, (size_t)size);
#ifdef SAVE_IO_VITA_RECOVERY
            free(buf);
            buf = NULL;
            recover_damaged_slots(paths + i + 1, sizeof paths / sizeof paths[0] - i - 1);
            g_save_loaded_known_format = 0;
            save_bank_set_skip_verify(0);
#endif
            /* g_save_loaded_known_format stays 0 — matches engine.
             *
             * NO verify-sweep gate here: FUN_004902fe writes DAT_095d3728 only
             * in the two legacy buckets (IDA). This bucket is memcpy →
             * FUN_00499583 → FUN_004901c2 with the gate 0, so the sweep RESETS
             * every bank whose stored checksum is stale. rhost (2026-10-13):
             * a crafted bank (valid magic, word100 changed, checksum 0) comes
             * back as the canonical reset pattern; the seed's never-committed
             * banks already ARE that pattern, which is why gating looked
             * right (6c9c85d3) — it diverges for any other stale bank. */
            save_bank_init_all();
        }

        fprintf(stderr,
                "save_io: loaded %s (%ld bytes)\n",
                paths[i], size);
        free(buf);
        return 1;
    }

    /* Neither file was readable. The arena keeps its caller-provided
     * baseline (save_bank_init_all output). */
    return 0;
}

/* ─── disk write ─────────────────────────────────────────────────────── */

/* Optional write-redirect dir (set by save_io_set_write_dir). When non-empty,
 * every save_io_write_arena output path is rewritten to <dir>/<basename> — so a
 * trace replay's save writes land in a sandbox instead of the user's real
 * save.dat/_save.dat. The whole point: NEVER overwrite the real save during
 * replay (and capture what was written, for divergence verification). */
static char g_save_io_write_dir[512] = {0};

void save_io_set_write_dir(const char *dir)
{
    if (!dir || !dir[0]) {
        g_save_io_write_dir[0] = '\0';
        return;
    }
    /* Strip a trailing slash so we can append "/<name>" uniformly. */
    size_t n = strlen(dir);
    while (n > 0 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) n--;
    if (n >= sizeof g_save_io_write_dir) n = sizeof g_save_io_write_dir - 1;
    memcpy(g_save_io_write_dir, dir, n);
    g_save_io_write_dir[n] = '\0';
}

/* Last path component of `path` (after the final '/' or '\\'), or `path`. */
static const char *path_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base;
}

static int write_arena_contents(const char *path)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;
    size_t wrote = fwrite(save_arena_base(), 1, SAVE_BANK_ARENA_BYTES, fp);
    int closed = fclose(fp);
    return wrote == SAVE_BANK_ARENA_BYTES && closed == 0;
}

#ifdef SAVE_IO_VITA_RECOVERY
static int write_arena_staged(const char *path)
{
    char pending[656], previous[656];
    if (snprintf(pending, sizeof pending, "%s.next", path) >= (int)sizeof pending ||
        snprintf(previous, sizeof previous, "%s.prev", path) >= (int)sizeof previous)
        return 0;
    if (!write_arena_contents(pending)) return 0;

    /* Vita's rename cannot replace an existing file. Until the new file
     * is installed, leave the old one available under its recovery name. */
    struct stat info;
    if (stat(path, &info) == 0) {
        if (!S_ISREG(info.st_mode)) return 0;
        if (remove(previous) != 0 && errno != ENOENT) return 0;
        if (rename(path, previous) != 0) return 0;
    } else if (errno != ENOENT) {
        return 0;
    }
    if (rename(pending, path) != 0) return 0;
    remove(previous);
    return 1;
}
#endif

static int write_arena_to(const char *path)
{
    if (!path) return 0;

#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
    if (dungeon_bench_save_blocked()) {
        dungeon_bench_note_save_block();
        return 0;
    }
#endif

    /* Redirect into the sandbox dir when one is set (replay write-protection). */
    char redirected[640];
    if (g_save_io_write_dir[0]) {
        if (snprintf(redirected, sizeof redirected, "%s/%s",
                     g_save_io_write_dir, path_basename(path)) >= (int)sizeof redirected)
            return 0;
        path = redirected;
    }

#ifdef SAVE_IO_VITA_RECOVERY
    return write_arena_staged(path);
#else
    return write_arena_contents(path);
#endif
}

/* Optional write-notify (set by save_io_set_write_notify). Fires once per
 * save_io_write_arena AFTER the write — the recorder uses it to capture each
 * save the game makes during a recording (req: multiple saves per trace, each to
 * its own file) for replay/divergence verification. NULL = no notify. */
static void (*g_save_io_write_notify)(void *user) = NULL;
static void  *g_save_io_write_notify_user         = NULL;

void save_io_set_write_notify(void (*fn)(void *user), void *user)
{
    g_save_io_write_notify      = fn;
    g_save_io_write_notify_user = user;
}

int save_io_write_arena(const char *primary, const char *backup)
{
    /* Preserve the reference's two copies. The Vita path stages each
     * copy before replacing it, so either copy can survive an interruption. */
    int ok_primary = write_arena_to(primary);
#ifdef SAVE_IO_VITA_RECOVERY
    /* An older primary (including its recovery copy) would hide a
     * newer backup at boot. Keep the existing pair if primary failed. */
    int ok_backup = ok_primary || !primary ? write_arena_to(backup) : 0;
#else
    int ok_backup = write_arena_to(backup);
#endif

    if (g_save_io_write_notify) {
        g_save_io_write_notify(g_save_io_write_notify_user);
    }

    if (ok_primary || ok_backup) {
        fprintf(stderr,
                "save_io: wrote arena (%u bytes) → %s%s%s\n",
                (unsigned)SAVE_BANK_ARENA_BYTES,
                ok_primary ? (primary ? primary : "?") : "",
                (ok_primary && ok_backup) ? " + " : "",
                ok_backup ? (backup ? backup : "?") : "");
    } else {
        fprintf(stderr,
                "save_io: arena write failed — no files written "
                "(primary=%s backup=%s)\n",
                primary ? primary : "(null)",
                backup  ? backup  : "(null)");
    }
    return ok_primary || ok_backup;
}

int save_io_commit_slot(int slot)
{
    if (slot < -1 || slot >= SAVE_BANK_COUNT) return 0;
    /* FUN_004905a8 head (param_1 != -1): merge the live working bank (the
     * active stage, DAT_0438b1e0) into save bank `slot`, then re-stamp that
     * bank's checksum. The engine copies 0xb7f2 dwords working→slot and sums
     * the first 0xb7f0 into [0xb7f1]; save_bank_stamp_checksum does the sum,
     * so we just memcpy the whole bank first (the magic at 0xb7f0 carries
     * over with the copy, exactly as the engine's full-bank loop does). */
    if (slot >= 0) {
        const uint32_t *src = save_work_dwords_at(save_work_active_slot());
        uint32_t       *dst = save_bank_dwords_at(slot);
        if (src && dst) {
            memcpy(dst, src, (size_t)SAVE_BANK_STRIDE_DWORDS * 4);
            save_bank_stamp_checksum(slot);
        }
    }

    /* FUN_004905a8 tail: write save.dat + _save.dat (the write-dir sandbox
     * redirect keeps replays off the user's real save). */
    return save_io_write_arena("save.dat", "_save.dat");
}

int save_io_clear_all(void)
{
    /* FUN_004902aa: the header magic DAT_056e5770 = 0, FUN_004901c2 re-seeds the
     * whole arena (every bank fresh), the arena -> the working copy, then
     * save.dat alone (fopen "wb", no _save.dat) */
    uint8_t *h = save_bank_header_bytes();
    if (h) memset(h, 0, 4);
    save_bank_init_all();
    save_work_sync_from_save();
    return save_io_write_arena("save.dat", NULL);
}
