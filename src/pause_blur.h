#pragma once
#include <stdint.h>

static inline uint32_t pause_blur_clear(int action)
{
    return action == 0 ? 0xff173c8cu : 0xff3c3c3cu;
}

static inline float pause_blur_inset(int action, int i)
{
    return (float)(4 + i * (action == 0 ? 4 : 2));
}

static inline int pause_blur_alpha(int ramp)
{
    if (ramp < 3 || ramp > 19) return 0;
    int alpha = ramp * 22;
    if (alpha > 255) alpha = 255;
    if (ramp > 12) alpha -= (ramp - 12) * 32;
    return alpha;
}
