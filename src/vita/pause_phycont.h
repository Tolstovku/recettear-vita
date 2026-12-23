#pragma once
/* VITA_PAUSE_PHYCONT: the 8 control pages and 8 status portraits of the pause
 * menu (24 MiB, drawn only while paused) live in the physically contiguous
 * budget, which nothing else uses, instead of filling graphics memory. */

#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
#include <stdint.h>
#include <vita2d.h>

/* A linear A8R8G8B8 texture with the descriptor, stride and ownership of
 * vita2d_create_empty_texture_format(): one memory block per texture, released
 * by vita2d_free_texture() like any other.  NULL when there is no room; the
 * caller then takes the ordinary path.  Main thread only. */
vita2d_texture *pause_phycont_texture(uint32_t width, uint32_t height);
/* How many textures were made (for the test log). */
int pause_phycont_made(void);
#endif
