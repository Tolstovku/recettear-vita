#pragma once
/* VITA_PORTRAIT_FAST: the two large customer-talk portraits are drawn from
 * graphics memory (CDRAM).  libvita2d puts a texture in ordinary memory without
 * a word when CDRAM is full, where the GPU reads it more slowly.  Three blocks
 * of 1 MiB are taken at the start of the game, for shop, story and dungeon
 * talks; the portrait on screen is copied there when it changes:
 * same bytes, layout, filter and size, so the same picture. */
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
#include <stddef.h>
#include "quad.h"

/* Before a portrait page is loaded: take the blocks still missing and forget
 * every copy (a new page can reuse the address of an old one). */
void portrait_fast_page_load(int opening);
/* The portraits' textures were or will be released: forget every copy. */
void portrait_fast_forget(void);
/* The sprite to draw for `source`: its copy, or `source` itself when it already
 * is in CDRAM or no block is free yet.  side: 0 left, 1 right. */
const sprite_t *portrait_fast_pick(const sprite_t *source, int side, int index);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
/* One line about the portraits of the last picture; 0 when there were none. */
int portrait_fast_text(char *out, size_t size);
#endif
#endif
