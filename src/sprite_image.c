#include "sprite_image.h"

#include "bmp.h"
#include "tga.h"

#define BMP_COLOR_KEY 0x0000FF00u

int sprite_image_decode(const void *data, size_t size, sprite_image *image)
{
    if (!data || !image)
        return 0;

    const uint8_t *bytes = data;
    if (size >= 2 && bytes[0] == 'B' && bytes[1] == 'M') {
        bmp_image bmp = {0};
        if (!bmp_load_mem(data, size, BMP_COLOR_KEY, &bmp))
            return 0;
        *image = (sprite_image){bmp.width, bmp.height, bmp.pixels};
        return 1;
    }

    tga_image tga = {0};
    if (!tga_load_mem(data, size, &tga))
        return 0;
    *image = (sprite_image){tga.width, tga.height, tga.pixels};
    return 1;
}
