#ifndef OPENRECET_SPRITE_IMAGE_H
#define OPENRECET_SPRITE_IMAGE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t width;
    uint32_t height;
    uint8_t *pixels;
} sprite_image;

/* Decodes a BMP or TGA to tightly packed, top-down BGRA. The caller frees pixels. */
int sprite_image_decode(const void *data, size_t size, sprite_image *image);

#endif
