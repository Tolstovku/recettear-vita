#pragma once
/* A picture that failed to load is asked for again while the game wants to
 * draw it: after 30, 60, 120, 240 and 480 wanted pictures, then never again.
 * calls: a counter that starts at 0 whenever the picture is loaded normally. */
static inline int picture_retry_due(unsigned *calls)
{
    if (*calls > 480u) return 0;
    const unsigned n = ++*calls;
    return n == 30u || n == 60u || n == 120u || n == 240u || n == 480u;
}
