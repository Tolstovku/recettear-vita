#pragma once
#include <stdint.h>

/* Character cells use point sampling from half a texel inside both edges.
 * Cover alpha > 0 with disjoint rectangles so transparent pixels never
 * write depth. At most 16 distinct runs on each of 32 rows. */
typedef struct { uint8_t left, top, right, bottom; } sprite_rect;
static inline int sprite_mask(const uint8_t *pixels, unsigned stride, sprite_rect out[512])
{
    int last[32], count = 0;
    for (int x = 0; x < 32; x++) last[x] = -1;
    for (int y = 0; y < 32; y++) {
        const uint8_t *row = pixels + y*stride;
        for (int x = 0; x < 32; ) {
            if (!row[4*x+3]) { ++x; continue; }
            int left = x;
            while (x < 32 && row[4*x+3]) ++x;
            int i = last[left];
            if (i >= 0 && out[i].bottom == y && out[i].right == x) {
                out[i].bottom++;
            } else {
                last[left] = count;
                out[count++] = (sprite_rect){left, y, x, y+1};
            }
        }
    }
    return count;
}

static inline float sprite_edge(int edge)
{
    return edge == 0 ? 0.f : edge == 32 ? 1.f : (edge - .5f) / 31.f;
}
