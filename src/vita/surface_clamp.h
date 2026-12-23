#pragma once
#include <math.h>

/* fmaxf(0,x) and fminf(1,fmaxf(0,x)). ARMv7 has no instruction with the C
 * NaN rules, so GCC calls newlib, which classifies both arguments each time.
 * VITA_INLINE_CLAMP gives the same bits as newlib, including NaN -> 0 and
 * -0 -> -0, without the calls. */
#ifdef VITA_INLINE_CLAMP
static inline float surface_max0(float x) { return x >= 0 ? x : 0.f; }
static inline float surface_clamp01(float x)
{
    float m = surface_max0(x);
    return m > 1 ? 1.f : m;
}
#else
/* macros, so that OFF preprocesses to the original expressions */
#define surface_max0(x) fmaxf(0, x)
#define surface_clamp01(x) fminf(1, fmaxf(0, x))
#endif
