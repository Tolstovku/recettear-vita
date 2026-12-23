#ifndef OPENRECET_VITA_MIP_LAYOUT_H
#define OPENRECET_VITA_MIP_LAYOUT_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* GXM mirror and border require swizzled storage. A rectangular image
 * is a sequence of square Morton tiles along the longer dimension. */
static inline unsigned vita_mip_index(unsigned x, unsigned y, unsigned side)
{
    unsigned index = ((x | y) & ~(side-1)) * side;
    for (unsigned bit=1; bit<side; bit<<=1)
        index |= ((y & bit) | ((x & bit) << 1)) * bit;
    return index;
}

static inline unsigned vita_mip_layout(unsigned width, unsigned height, size_t *bytes)
{
    *bytes = 0;
    if (!width || !height || width > 4096 || height > 4096 ||
        (width & (width - 1)) || (height & (height - 1)))
        return 0;
    unsigned levels = 0;
    for (; width && height; width >>= 1, height >>= 1) {
        *bytes += 4u * width * height;
        ++levels;
    }
    return levels;
}

static inline void vita_mip_pack(uint8_t *dst, const uint8_t *bgra,
                                 unsigned width, unsigned height, unsigned levels,
                                 unsigned source_width, unsigned source_height)
{
    unsigned side = width < height ? width : height;
    for (unsigned y=0; y<height; ++y)
        for (unsigned x=0; x<width; ++x)
            memcpy(dst+4*vita_mip_index(x,y,side), bgra+4*((y%source_height)*source_width+x%source_width), 4);

    /* Four consecutive Morton texels form the exact 2x2 footprint of
     * the corresponding texel at the next level, including tile edges. */
    unsigned pixels = width * height;
    for (unsigned level=1; level<levels; ++level) {
        const uint8_t *src = dst;
        dst += pixels*4;
        pixels /= 4;
        for (unsigned i=0; i<pixels; ++i) {
            for (unsigned c=0; c<4; ++c) {
                const uint8_t *p = src+16*i+c;
                dst[4*i+c] = (p[0]+p[4]+p[8]+p[12]+2)>>2;
            }
        }
    }
}

#endif
