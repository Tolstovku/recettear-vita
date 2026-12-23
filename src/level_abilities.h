/*
 * level_abilities.h — the Level Abilities page's level/name/description
 * table, loaded at runtime from the player's own lvab.dat (extracted from
 * their recettear.exe by tools/prepare_game.py).
 *
 * No game text is stored in this source or binary.  A missing or damaged
 * file leaves the table empty and the page shows "List not installed".
 */
#ifndef OPENRECET_LEVEL_ABILITIES_H
#define OPENRECET_LEVEL_ABILITIES_H

#include <stdbool.h>
#include <stdint.h>

#define LEVEL_ABILITY_COUNT 30

typedef struct {
    int32_t level;
    char name[32];
    char desc[3][64];
} level_ability_t;

/* Load and validate `path` (little-endian LVAB v1 image).  On success the
 * table is available through level_abilities_table() and this returns true.
 * On any failure the table is cleared, no allocation is kept, and false is
 * returned.  Safe to call again; each call replaces the previous table. */
bool level_abilities_load(const char *path);

/* Read-only accessor: the 30 loaded records, or NULL when no valid file is
 * loaded (the empty state). */
const level_ability_t *level_abilities_table(void);

#endif /* OPENRECET_LEVEL_ABILITIES_H */
