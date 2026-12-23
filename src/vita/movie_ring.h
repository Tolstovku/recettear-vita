#pragma once
/* The opening movie, decoded ahead of time by worker threads.
 *
 * Every picture of the .vjm file is a JPEG of its own (movie_stream.h), so
 * several can be decoded at once. The workers fill a few buffers in normal
 * cached memory; the main thread only copies the picture that is due into the
 * texture, once per picture. It never waits for a decoder: while the next
 * picture is not ready the old one stays, and pictures that are already late
 * are left out.
 *
 * (Decoding on the main thread made the movie run at about 5 fps: one picture
 * takes longer than a simulation step, every catch-up step decoded one more.) */
#include "movie_stream.h"

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

enum {
    MOVIE_W = 640, MOVIE_H = 480, MOVIE_PITCH = MOVIE_W * 4,
    MOVIE_WORKERS = 3,
    MOVIE_SLOTS = 6,            /* 1.2 MB each; fewer when memory is short */
    MOVIE_FRAME_US = 40000      /* 25 pictures a second */
};

enum { MOVIE_FREE, MOVIE_BUSY, MOVIE_READY };

typedef struct {
    unsigned char *pixels;
    uint32_t frame;
    int state;
} movie_slot;

typedef struct movie_ring movie_ring;

typedef struct {
    movie_ring *ring;
    tjhandle decoder;
    unsigned char *packet;
    unsigned char *yuv;         /* the picture before the colour conversion */
    int started;
#if defined(__vita__)
    SceUID thread;
#else
    pthread_t thread;
#endif
} movie_worker;

struct movie_ring {
    movie_stream *stream;       /* file, count and offsets; read under io_lock */
    movie_slot slot[MOVIE_SLOTS];
    movie_worker worker[MOVIE_WORKERS];
    int slots, workers;
    uint32_t next;              /* the first picture nobody has taken yet */
    uint32_t due;               /* the picture that should be on screen now */
    uint32_t shown;              /* the picture in the texture; 0 at the start */
    int stop, failed;
    int ready;                  /* the locks exist */
#if defined(__vita__)
    SceUID lock, io_lock;
#else
    pthread_mutex_t lock, io_lock;
#endif
};

#if defined(__vita__)
#define MOVIE_LOCK(m)   ((void)sceKernelLockMutex((m), 1, NULL))
#define MOVIE_UNLOCK(m) ((void)sceKernelUnlockMutex((m), 1))
#define MOVIE_NAP()     ((void)sceKernelDelayThread(4000))
#else
#define MOVIE_LOCK(m)   ((void)pthread_mutex_lock(&(m)))
#define MOVIE_UNLOCK(m) ((void)pthread_mutex_unlock(&(m)))
#define MOVIE_NAP()     ((void)usleep(1000))
#endif

/* Full-range YUV with half-size colour (what the .vjm pictures hold) to RGBA.
 * The JPEG library can do this too, but on the Vita it has no NEON code and
 * needs most of the time of a picture for it. */
static void movie_colour(const unsigned char *y, const unsigned char *u, const unsigned char *v,
                         unsigned char *out)
{
    /* 512 * 1.402, 0.344136, 0.714136, 1.772 */
    enum { RV = 718, GU = 176, GV = 366, BU = 907 };
    for (int row = 0; row < MOVIE_H; row++) {
        const unsigned char *cu = u + (row >> 1) * (MOVIE_W / 2), *cv = v + (row >> 1) * (MOVIE_W / 2);
#if defined(__ARM_NEON)
        for (int x = 0; x < MOVIE_W; x += 16) {
            const uint8x16_t luma = vld1q_u8(y + x);
            const uint8x8_t half = vdup_n_u8(128);
            /* c * 64, so that vqrdmulh gives c * k / 512, rounded */
            const int16x8_t du = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vld1_u8(cu + x / 2), half)), 6);
            const int16x8_t dv = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vld1_u8(cv + x / 2), half)), 6);
            const int16x8_t r = vqrdmulhq_n_s16(dv, RV);
            const int16x8_t g = vnegq_s16(vaddq_s16(vqrdmulhq_n_s16(du, GU), vqrdmulhq_n_s16(dv, GV)));
            const int16x8_t b = vqrdmulhq_n_s16(du, BU);
            const int16x8x2_t r2 = vzipq_s16(r, r), g2 = vzipq_s16(g, g), b2 = vzipq_s16(b, b);
            const int16x8_t lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(luma)));
            const int16x8_t hi = vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(luma)));
            uint8x16x4_t px;
            px.val[0] = vcombine_u8(vqmovun_s16(vaddq_s16(lo, r2.val[0])), vqmovun_s16(vaddq_s16(hi, r2.val[1])));
            px.val[1] = vcombine_u8(vqmovun_s16(vaddq_s16(lo, g2.val[0])), vqmovun_s16(vaddq_s16(hi, g2.val[1])));
            px.val[2] = vcombine_u8(vqmovun_s16(vaddq_s16(lo, b2.val[0])), vqmovun_s16(vaddq_s16(hi, b2.val[1])));
            px.val[3] = vdupq_n_u8(255);
            vst4q_u8(out + 4 * x, px);
        }
#else
        for (int x = 0; x < MOVIE_W; x++) {
            const int du = (cu[x / 2] - 128) * 128, dv = (cv[x / 2] - 128) * 128;
            const int add[3] = { (dv * RV + 32768) >> 16,
                                 -(((du * GU + 32768) >> 16) + ((dv * GV + 32768) >> 16)),
                                 (du * BU + 32768) >> 16 };
            for (int c = 0; c < 3; c++) {
                const int value = y[x] + add[c];
                out[4 * x + c] = (unsigned char)(value < 0 ? 0 : value > 255 ? 255 : value);
            }
            out[4 * x + 3] = 255;
        }
#endif
        y += MOVIE_W;
        out += MOVIE_PITCH;
    }
}

/* Read and decode one picture. */
static int movie_decode(movie_ring *r, movie_worker *w, uint32_t frame, unsigned char *pixels)
{
    movie_stream *s = r->stream;
    const uint32_t size = s->offset[frame + 1] - s->offset[frame];
    const long at = (long)(8 + 4 * (s->count + 1) + s->offset[frame]);
    MOVIE_LOCK(r->io_lock);
    const int got = !fseek(s->file, at, SEEK_SET) && fread(w->packet, 1, size, s->file) == size;
    MOVIE_UNLOCK(r->io_lock);
    int width, height, subsamp, space;
    if (!got ||
        tjDecompressHeader3(w->decoder, w->packet, size, &width, &height, &subsamp, &space) ||
        width != MOVIE_W || height != MOVIE_H)
        return 0;
    if (subsamp != TJSAMP_420)      /* a movie somebody made in another way */
        return !tjDecompress2(w->decoder, w->packet, size, pixels, MOVIE_W, MOVIE_PITCH, MOVIE_H, TJPF_RGBA, 0);
    unsigned char *plane[3] = { w->yuv, w->yuv + MOVIE_W * MOVIE_H, w->yuv + MOVIE_W * MOVIE_H * 5 / 4 };
    int stride[3] = { MOVIE_W, MOVIE_W / 2, MOVIE_W / 2 };
    if (tjDecompressToYUVPlanes(w->decoder, w->packet, size, plane, MOVIE_W, stride, MOVIE_H, TJFLAG_FASTDCT))
        return 0;
    movie_colour(plane[0], plane[1], plane[2], pixels);
    return 1;
}

static void movie_work(movie_worker *w)
{
    movie_ring *r = w->ring;
    for (;;) {
        movie_slot *mine = NULL;
        MOVIE_LOCK(r->lock);
        if (r->stop || r->failed) {
            MOVIE_UNLOCK(r->lock);
            return;
        }
        /* fell behind: go on with the pictures that can still be in time */
        if (r->next < r->due) r->next = r->due;
        if (r->next < r->stream->count) {
            for (int i = 0; i < r->slots && !mine; i++)
                if (r->slot[i].state == MOVIE_FREE) mine = &r->slot[i];
        }
        if (mine) {
            mine->state = MOVIE_BUSY;
            mine->frame = r->next++;
        }
        MOVIE_UNLOCK(r->lock);
        if (!mine) {
            MOVIE_NAP();
            continue;
        }
        const int good = movie_decode(r, w, mine->frame, mine->pixels);
        MOVIE_LOCK(r->lock);
        mine->state = good ? MOVIE_READY : MOVIE_FREE;
        if (!good) r->failed = 1;
        MOVIE_UNLOCK(r->lock);
    }
}

#if defined(__vita__)
static int movie_entry(SceSize size, void *arg)
{
    (void)size;
    movie_work(*(movie_worker **)arg);
    return sceKernelExitThread(0);
}
#else
static void *movie_entry(void *arg)
{
    movie_work(arg);
    return NULL;
}
#endif

static int movie_start_worker(movie_worker *w, int index)
{
#if defined(__vita__)
    /* Below everything else: sound and drawing always go first. Two workers
     * stay off the main thread's core, the third takes what is left over. */
    static const int core[MOVIE_WORKERS] = {
        SCE_KERNEL_CPU_MASK_USER_1, SCE_KERNEL_CPU_MASK_USER_2, SCE_KERNEL_CPU_MASK_USER_ALL
    };
    w->thread = sceKernelCreateThread("OpenRecetMovie", movie_entry, 190, 128 * 1024, 0, core[index], NULL);
    if (w->thread < 0) return 0;
    if (sceKernelStartThread(w->thread, sizeof w, &w) >= 0) return 1;
    (void)sceKernelDeleteThread(w->thread);
    return 0;
#else
    (void)index;
    return !pthread_create(&w->thread, NULL, movie_entry, w);
#endif
}

/* Stop the workers and free everything but the stream. */
static void movie_ring_close(movie_ring *r)
{
    if (r->ready) {
        MOVIE_LOCK(r->lock);
        r->stop = 1;
        MOVIE_UNLOCK(r->lock);
    }
    for (int i = 0; i < MOVIE_WORKERS; i++) {
        movie_worker *w = &r->worker[i];
        if (w->started) {
#if defined(__vita__)
            (void)sceKernelWaitThreadEnd(w->thread, NULL, NULL);
            (void)sceKernelDeleteThread(w->thread);
#else
            (void)pthread_join(w->thread, NULL);
#endif
        }
        if (w->decoder) tjDestroy(w->decoder);
        free(w->packet);
        free(w->yuv);
    }
    for (int i = 0; i < MOVIE_SLOTS; i++) free(r->slot[i].pixels);
    if (r->ready) {
#if defined(__vita__)
        (void)sceKernelDeleteMutex(r->lock);
        (void)sceKernelDeleteMutex(r->io_lock);
#else
        (void)pthread_mutex_destroy(&r->lock);
        (void)pthread_mutex_destroy(&r->io_lock);
#endif
    }
    memset(r, 0, sizeof *r);
}

/* `s` is open and its first picture is already on screen. */
static int movie_ring_open(movie_ring *r, movie_stream *s)
{
    memset(r, 0, sizeof *r);
    r->stream = s;
    r->next = 1;
    uint32_t biggest = 0;
    for (uint32_t i = 0; i < s->count; i++) {
        const uint32_t size = s->offset[i + 1] - s->offset[i];
        if (size > biggest) biggest = size;
    }
#if defined(__vita__)
    r->lock = sceKernelCreateMutex("OpenRecetMovieM", 0, 0, NULL);
    if (r->lock < 0) return 0;
    r->io_lock = sceKernelCreateMutex("OpenRecetMovieF", 0, 0, NULL);
    if (r->io_lock < 0) {
        (void)sceKernelDeleteMutex(r->lock);
        return 0;
    }
#else
    if (pthread_mutex_init(&r->lock, NULL)) return 0;
    if (pthread_mutex_init(&r->io_lock, NULL)) {
        (void)pthread_mutex_destroy(&r->lock);
        return 0;
    }
#endif
    r->ready = 1;
    while (r->slots < MOVIE_SLOTS &&
           (r->slot[r->slots].pixels = malloc((size_t)MOVIE_PITCH * MOVIE_H)) != NULL)
        r->slots++;
    if (r->slots >= 2) {
        for (int i = 0; i < MOVIE_WORKERS; i++) {
            movie_worker *w = &r->worker[i];
            w->ring = r;
            w->packet = malloc(biggest);
            w->yuv = malloc(MOVIE_W * MOVIE_H * 3 / 2);
            w->decoder = tjInitDecompress();
            if (!w->packet || !w->yuv || !w->decoder || !movie_start_worker(w, i)) break;
            w->started = 1;
            r->workers++;
        }
    }
    if (r->workers) return 1;
    movie_ring_close(r);
    return 0;
}

/* Copy the picture for this moment into the texture if it is a new one and
 * ready. Returns 0 at the end of the movie or when a picture cannot be read. */
static int movie_ring_update(movie_ring *r, uint64_t elapsed_us, void *pixels, int pitch)
{
    const uint64_t due = elapsed_us / MOVIE_FRAME_US;
    if (due >= r->stream->count || !pixels || pitch < MOVIE_PITCH) return 0;
    movie_slot *best = NULL;
    MOVIE_LOCK(r->lock);
    r->due = (uint32_t)due;
    for (int i = 0; i < r->slots; i++) {
        movie_slot *s = &r->slot[i];
        if (s->state != MOVIE_READY || s->frame > due) continue;
        if (s->frame <= r->shown || (best && s->frame < best->frame)) {
            s->state = MOVIE_FREE;      /* too late for this one */
            continue;
        }
        if (best) best->state = MOVIE_FREE;
        best = s;
    }
    const int failed = r->failed;
    MOVIE_UNLOCK(r->lock);
    if (failed) return 0;
    if (best) {
        /* a READY slot belongs to this thread until it is set free */
        for (int y = 0; y < MOVIE_H; y++)
            memcpy((char *)pixels + (size_t)pitch * y, best->pixels + (size_t)MOVIE_PITCH * y, MOVIE_PITCH);
        MOVIE_LOCK(r->lock);
        r->shown = best->frame;
        best->state = MOVIE_FREE;
        MOVIE_UNLOCK(r->lock);
    }
    return 1;
}
