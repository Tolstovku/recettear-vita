#pragma once
/* A stand-in for the JPEG library: a "picture" is its number, and decoding it
 * takes g_decode_us. The number (below 256) is the grey of all its pixels. */
#include <stdint.h>
#include <string.h>
#include <unistd.h>
typedef void *tjhandle;
enum { TJPF_RGBA = 7, TJSAMP_420 = 2, TJFLAG_FASTDCT = 2048 };
static volatile unsigned g_decode_us;
static tjhandle tjInitDecompress(void) { static int one; return &one; }
static int tjDestroy(tjhandle h) { (void)h; return 0; }
static int tjDecompressHeader3(tjhandle h, const unsigned char *p, unsigned long n,
                               int *w, int *hh, int *sub, int *space)
{
    (void)h; (void)n; *w = 640; *hh = 480; *sub = 2; *space = 1;
    return p[0] == 0xff ? -1 : 0;           /* 0xff = a damaged picture */
}
static int tjDecompress2(tjhandle h, const unsigned char *p, unsigned long n, unsigned char *out,
                         int w, int pitch, int hh, int format, int flags)
{
    (void)h; (void)n; (void)format; (void)flags;
    uint32_t id;
    memcpy(&id, p + 1, 4);
    id = id * 0x10101u | 0xff000000u;
    for (int y = 0; y < hh; y++) {
        for (int x = 0; x < w; x++) memcpy(out + (size_t)pitch * y + 4 * x, &id, 4);
        if (y == hh / 2) usleep(g_decode_us);
    }
    return 0;
}
static int tjDecompressToYUVPlanes(tjhandle h, const unsigned char *p, unsigned long n, unsigned char **plane,
                                   int w, int *stride, int hh, int flags)
{
    (void)h; (void)n; (void)flags;
    for (int y = 0; y < hh; y++) {
        memset(plane[0] + (size_t)stride[0] * y, p[1], (size_t)w);
        if (y == hh / 2) usleep(g_decode_us);
    }
    for (int y = 0; y < hh / 2; y++) {
        memset(plane[1] + (size_t)stride[1] * y, 128, (size_t)w / 2);
        memset(plane[2] + (size_t)stride[2] * y, 128, (size_t)w / 2);
    }
    return 0;
}
