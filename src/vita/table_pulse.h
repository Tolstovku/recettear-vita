#pragma once
#include "x87.h"

/* GOG 0x458434: ADDSIGNED(texture, TFACTOR). Zero means normal shading.
 * Store the override per instance so later draws retain their stage mode. */
static inline int table_pulse(int mode, int selected, int table, uint32_t frame)
{
    if (mode != 2 || table != selected) return 0;
    static const float speed = 0.2f;
    float angle = spill32((long double)spill32((int32_t)frame) * speed);
    return (int)(143 + 16 * (long double)crt_sinf(angle));
}
