#ifndef OPENRECET_VITA_SPRITE_H
#define OPENRECET_VITA_SPRITE_H

#include <stddef.h>
#include <stdint.h>
#include <vita2d.h>

typedef struct {
    vita2d_texture *texture;
} vita_sprite;

/* Initialize to zero. Replace or destroy sprites between drawing scenes. */
int vita_sprite_create(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height);
int vita_sprite_create_mipped(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height);
int vita_sprite_create_wrapped(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height);
#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
int vita_sprite_create_swizzled(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height);
#endif
int vita_sprite_load(vita_sprite *sprite, const void *data, size_t size);
void vita_sprite_destroy(vita_sprite *sprite);
/* Release the texture when the caller has already completed the GPU wait
 * (late-present finish/hazard fence); avoids a second GXM finish. */
void vita_sprite_destroy_completed(vita_sprite *sprite);

/* Draw a single-level sprite inside a vita2d scene. */
void vita_sprite_draw(const vita_sprite *sprite, float x, float y, float x_scale, float y_scale);

#endif
