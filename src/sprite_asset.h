#ifndef OPENRECET_SPRITE_ASSET_H
#define OPENRECET_SPRITE_ASSET_H

#include "sprite_image.h"

/* Try the loose path if provided, then the named entry in the open archive. */
int sprite_asset_load(const char *loose_path, const char *entry, sprite_image *image);

/* Bounded, thread-safe negative memo for repeated failed texture decodes
 * (missing/corrupt assets).  Assets are immutable for one storage generation;
 * a successful load or storage re-init clears/ignores stale failures. */
void sprite_asset_memo_reset(void);
unsigned sprite_asset_memo_entries(void);
unsigned long long sprite_asset_memo_hits(void);
unsigned long long sprite_asset_memo_lookups(void);
unsigned long long sprite_asset_memo_inserts(void);

#endif
