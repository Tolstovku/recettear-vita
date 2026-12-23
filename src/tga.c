#include "tga.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* VITA_TGA_DIRECT_DECODE=1 decodes bottom-up TGA rows straight into their
 * final top-down rows (no temporary full-image BGRA allocation and no second
 * full-image row copy).  0 keeps the original two-buffer path. */
#ifndef VITA_TGA_DIRECT_DECODE
#define VITA_TGA_DIRECT_DECODE 0
#endif

/* Fast row decoder (one output buffer, unrolled 24-bit expansion, segmented
 * RLE rows).  Comes with VITA_TGA_DIRECT_DECODE;
 * -DOPENRECET_FAST_IMAGE_DECODE=0 leaves it out. */
#ifndef OPENRECET_FAST_IMAGE_DECODE
#if VITA_TGA_DIRECT_DECODE
#define OPENRECET_FAST_IMAGE_DECODE 1
#else
#define OPENRECET_FAST_IMAGE_DECODE 0
#endif
#endif

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* Copy one source pixel (24- or 32-bit BGR(A) little-endian) to dst as
 * BGRA, synthesizing alpha=0xFF for 24-bit. */
static void copy_pixel(uint8_t *dst, const uint8_t *src, int bpp_src)
{
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
    dst[3] = (bpp_src == 4) ? src[3] : 0xFF;
}

#if OPENRECET_FAST_IMAGE_DECODE
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define TGA_FAST_LE 1
#else
#define TGA_FAST_LE 0
#endif

/* Convert one row segment of 24- or 32-bit BGR(A) source pixels to BGRA.
 * 24-bit expands four pixels (12 bytes) into four BGRA words (16 bytes) via
 * three unaligned 32-bit loads; the scalar tail and non-little-endian path
 * are byte-exact. */
static inline void tga_copy_row_fast(uint8_t *dst, const uint8_t *src,
                                     uint32_t w, int bpp_src)
{
    if (bpp_src == 4) {
        memcpy(dst, src, (size_t)w * 4u);
        return;
    }

    uint32_t x = 0;
#if TGA_FAST_LE
    for (; x + 4u <= w; x += 4u) {
        uint32_t a, b, c;
        memcpy(&a, src, 4);
        memcpy(&b, src + 4, 4);
        memcpy(&c, src + 8, 4);
        uint32_t out[4];
        out[0] = (a & 0x00FFFFFFu) | 0xFF000000u;
        out[1] = ((a >> 24) | ((b & 0x0000FFFFu) << 8)) | 0xFF000000u;
        out[2] = ((b >> 16) | ((c & 0x000000FFu) << 16)) | 0xFF000000u;
        out[3] = (c >> 8) | 0xFF000000u;
        memcpy(dst, out, 16);
        src += 12;
        dst += 16;
    }
#endif
    for (; x < w; ++x) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = 0xFFu;
        src += 3;
        dst += 4;
    }
}

/* Repeat one packed BGRA pixel `n` times. */
static inline void tga_fill_pixels(uint8_t *dst, const uint8_t px[4],
                                   uint32_t n)
{
#if TGA_FAST_LE
    uint32_t v;
    memcpy(&v, px, 4);
    while (n >= 4u) {
        uint32_t out[4];
        out[0] = v;
        out[1] = v;
        out[2] = v;
        out[3] = v;
        memcpy(dst, out, 16);
        dst += 16;
        n -= 4u;
    }
    while (n--) {
        memcpy(dst, &v, 4);
        dst += 4;
    }
#else
    while (n--) {
        memcpy(dst, px, 4);
        dst += 4;
    }
#endif
}

static int tga_load_mem_fast(const void *buf, size_t size, tga_image *img)
{
    if (size < 18) return 0;
    const uint8_t *p = (const uint8_t *)buf;
    const uint8_t *end = p + size;

    uint8_t  id_len = p[0];
    uint8_t  cmap_t = p[1];
    uint8_t  img_t  = p[2];
    uint32_t w      = rd16(p + 12);
    uint32_t h      = rd16(p + 14);
    uint8_t  depth  = p[16];
    uint8_t  desc   = p[17];

    if (cmap_t != 0) return 0;
    if (img_t != 2 && img_t != 10) return 0;
    if (depth != 24 && depth != 32) return 0;
    if (w == 0 || h == 0 || w > 8192 || h > 8192) return 0;

    p += 18;
    if ((size_t)(end - p) < id_len) return 0;
    p += id_len;

    int bpp_src = depth / 8;
    int top_down = (desc & 0x20) != 0;
    size_t row_dst = (size_t)w * 4u;
    size_t pix_total = (size_t)w * h;

    /* One output buffer only: bottom-up rows are written straight to their
     * final top-down row, so there is no second full-image buffer or flip. */
    uint8_t *dst = (uint8_t *)malloc(pix_total * 4u);
    if (!dst) return 0;

    if (img_t == 2) {
        if ((size_t)(end - p) < pix_total * (size_t)bpp_src) {
            free(dst);
            return 0;
        }
        if (bpp_src == 4 && top_down) {
            memcpy(dst, p, pix_total * 4u);
        } else {
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t *src_row =
                    p + (size_t)y * w * (size_t)bpp_src;
                uint8_t *dst_row =
                    dst + (size_t)(top_down ? y : h - 1u - y) * row_dst;
                tga_copy_row_fast(dst_row, src_row, w, bpp_src);
            }
        }
    } else {
        size_t i = 0;
        uint32_t row = 0, col = 0;
        ptrdiff_t row_step = top_down ? (ptrdiff_t)row_dst
                                      : -(ptrdiff_t)row_dst;
        uint8_t *dst_row =
            dst + (size_t)(top_down ? 0u : h - 1u) * row_dst;

        while (i < pix_total) {
            if (p >= end) {
                free(dst);
                return 0;
            }
            uint8_t hdr = *p++;
            uint32_t count = (uint32_t)(hdr & 0x7Fu) + 1u;
            if ((size_t)count > pix_total - i)
                count = (uint32_t)(pix_total - i);

            if (hdr & 0x80u) {
                if ((size_t)(end - p) < (size_t)bpp_src) {
                    free(dst);
                    return 0;
                }
                uint8_t px[4];
                copy_pixel(px, p, bpp_src);
                p += bpp_src;
                uint32_t left = count;
                while (left) {
                    uint32_t seg = w - col;
                    if (seg > left) seg = left;
                    tga_fill_pixels(dst_row + (size_t)col * 4u, px, seg);
                    col += seg;
                    left -= seg;
                    i += seg;
                    if (col == w) {
                        col = 0;
                        row++;
                        if (row < h) dst_row += row_step;
                    }
                }
            } else {
                if ((size_t)(end - p) <
                    (size_t)count * (size_t)bpp_src) {
                    free(dst);
                    return 0;
                }
                uint32_t left = count;
                while (left) {
                    uint32_t seg = w - col;
                    if (seg > left) seg = left;
                    tga_copy_row_fast(dst_row + (size_t)col * 4u,
                                      p, seg, bpp_src);
                    p += (size_t)seg * (size_t)bpp_src;
                    col += seg;
                    left -= seg;
                    i += seg;
                    if (col == w) {
                        col = 0;
                        row++;
                        if (row < h) dst_row += row_step;
                    }
                }
            }
        }
    }

    img->width  = w;
    img->height = h;
    img->pixels = dst;
    return 1;
}
#endif /* OPENRECET_FAST_IMAGE_DECODE */

int tga_load_mem(const void *buf, size_t size, tga_image *img)
{
#if OPENRECET_FAST_IMAGE_DECODE
    return tga_load_mem_fast(buf, size, img);
#else
    if (size < 18) return 0;
    const uint8_t *p = (const uint8_t *)buf;
    const uint8_t *end = p + size;

    uint8_t  id_len   = p[0];
    uint8_t  cmap_t   = p[1];
    uint8_t  img_t    = p[2];
    uint32_t w        = rd16(p + 12);
    uint32_t h        = rd16(p + 14);
    uint8_t  depth    = p[16];
    uint8_t  desc     = p[17];

    if (cmap_t != 0) return 0;
    if (img_t != 2 && img_t != 10) return 0;
    if (depth != 24 && depth != 32) return 0;
    if (w == 0 || h == 0 || w > 8192 || h > 8192) return 0;

    /* Skip image-id field. */
    p += 18;
    if ((size_t)(end - p) < id_len) return 0;
    p += id_len;

    int bpp_src   = depth / 8;
    int top_down  = (desc & 0x20) != 0;
    size_t row_dst = (size_t)w * 4;
    size_t pix_total = (size_t)w * h;

    uint8_t *dst = (uint8_t *)malloc(pix_total * 4);
    if (!dst) return 0;

#if !VITA_TGA_DIRECT_DECODE
    /* Decode into a top-down BGRA buffer at `tmp`. After decoding, flip
     * vertically if the source was bottom-up. */
    uint8_t *tmp = (top_down) ? dst : (uint8_t *)malloc(pix_total * 4);
    if (!tmp) { free(dst); return 0; }
#endif

    if (img_t == 2) {
        /* Uncompressed: w*h pixels of bpp_src bytes each. */
        if ((size_t)(end - p) < pix_total * bpp_src) {
#if !VITA_TGA_DIRECT_DECODE
            if (tmp != dst) free(tmp);
#endif
            free(dst);
            return 0;
        }
#if VITA_TGA_DIRECT_DECODE
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *src_row = p + (size_t)y * w * bpp_src;
            uint8_t *dst_row = dst + (size_t)(top_down ? y : h - 1 - y) * row_dst;
            for (uint32_t x = 0; x < w; x++)
                copy_pixel(dst_row + (size_t)x * 4,
                           src_row + (size_t)x * bpp_src, bpp_src);
        }
#else
        for (size_t i = 0; i < pix_total; i++) {
            copy_pixel(tmp + i * 4, p + i * bpp_src, bpp_src);
        }
#endif
    } else {
        /* Type 10 RLE: a stream of packets.
         *   header byte: top bit = run kind, low 7 bits = count - 1.
         *     0xxxxxxx → raw packet, next (count) pixels are literal.
         *     1xxxxxxx → RLE packet, next 1 pixel is repeated (count) times.
         * Packets may straddle scanlines (treat the whole image as a
         * single flat stream). */
        size_t i = 0;
        while (i < pix_total) {
            if (p >= end) {
#if !VITA_TGA_DIRECT_DECODE
                if (tmp != dst) free(tmp);
#endif
                free(dst);
                return 0;
            }
            uint8_t hdr = *p++;
            uint32_t count = (uint32_t)(hdr & 0x7F) + 1;
            if (count > pix_total - i) count = pix_total - i;

            if (hdr & 0x80) {
                /* RLE: read one source pixel, repeat. */
                if ((size_t)(end - p) < (size_t)bpp_src) {
#if !VITA_TGA_DIRECT_DECODE
                    if (tmp != dst) free(tmp);
#endif
                    free(dst);
                    return 0;
                }
                uint8_t px[4];
                copy_pixel(px, p, bpp_src);
                p += bpp_src;
#if VITA_TGA_DIRECT_DECODE
                for (uint32_t k = 0; k < count; k++) {
                    size_t pos = i + k;
                    size_t di = top_down ? pos
                        : ((size_t)(h - 1 - (uint32_t)(pos / w)) * w + pos % w);
                    memcpy(dst + di * 4, px, 4);
                }
#else
                for (uint32_t k = 0; k < count; k++) {
                    memcpy(tmp + (i + k) * 4, px, 4);
                }
#endif
            } else {
                /* Raw: count source pixels. */
                if ((size_t)(end - p) < (size_t)count * bpp_src) {
#if !VITA_TGA_DIRECT_DECODE
                    if (tmp != dst) free(tmp);
#endif
                    free(dst);
                    return 0;
                }
#if VITA_TGA_DIRECT_DECODE
                for (uint32_t k = 0; k < count; k++) {
                    size_t pos = i + k;
                    size_t di = top_down ? pos
                        : ((size_t)(h - 1 - (uint32_t)(pos / w)) * w + pos % w);
                    copy_pixel(dst + di * 4, p + (size_t)k * bpp_src, bpp_src);
                }
#else
                for (uint32_t k = 0; k < count; k++) {
                    copy_pixel(tmp + (i + k) * 4, p + k * bpp_src, bpp_src);
                }
#endif
                p += (size_t)count * bpp_src;
            }
            i += count;
        }
    }

#if !VITA_TGA_DIRECT_DECODE
    if (!top_down) {
        /* Flip rows: tmp is bottom-up, dst is top-down. */
        for (uint32_t y = 0; y < h; y++) {
            memcpy(dst + (size_t)y * row_dst,
                   tmp + (size_t)(h - 1 - y) * row_dst,
                   row_dst);
        }
        free(tmp);
    }
#endif

    img->width  = w;
    img->height = h;
    img->pixels = dst;
    return 1;
#endif /* OPENRECET_FAST_IMAGE_DECODE */
}

int tga_load_file(const char *path, tga_image *img)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;

    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0; }
    long sz = ftell(fp);
    if (sz <= 0) { fclose(fp); return 0; }
    rewind(fp);

    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return 0; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); return 0;
    }
    fclose(fp);

    int ok = tga_load_mem(buf, (size_t)sz, img);
    free(buf);
    return ok;
}

void tga_free(tga_image *img)
{
    if (img->pixels) {
        free(img->pixels);
        img->pixels = NULL;
    }
    img->width = img->height = 0;
}
