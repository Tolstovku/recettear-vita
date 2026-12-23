/*
 * Tests of the opening movie's player (src/vita/movie_ring.h) in real time,
 * with a decoder that is as slow as we like (vita/movie/turbojpeg.h).
 *
 * The loop is the game's: up to 4 simulation steps for each drawn frame, each
 * step asks for the picture of this moment.  "old" is the player before the
 * worker threads (stream_frame on the main thread); it must fail the speed
 * check, or the check proves nothing.
 */
#include <pthread.h>
#include <time.h>
#include "movie_ring.h"

static int g_failures;
#define CHECK(c, ...) do { if (!(c)) { g_failures++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* `bad` = the number of a damaged picture, -1 = none */
static FILE *make_movie(uint32_t count, int bad)
{
    FILE *f = tmpfile();
    fwrite("VJM1", 1, 4, f);
    fwrite(&count, 4, 1, f);
    for (uint32_t i = 0; i <= count; i++) { uint32_t at = 5 * i; fwrite(&at, 4, 1, f); }
    for (uint32_t i = 0; i < count; i++) {
        unsigned char p[5] = { (int)i == bad ? 0xff : 0 };
        memcpy(p + 1, &i, 4);
        fwrite(p, 1, 5, f);
    }
    rewind(f);
    return f;
}

typedef struct { double fps; uint32_t shown; uint32_t worst_late; uint64_t longest_us, played_us; } result;

static result play(uint32_t count, int bad, unsigned decode_us, uint64_t stop_us, int old)
{
    static uint32_t texture[MOVIE_W * MOVIE_H];
    movie_stream s;
    movie_ring r;
    result out = {0};
    g_decode_us = decode_us;
    CHECK(stream_open(&s, make_movie(count, bad)), "open");
    CHECK(stream_frame(&s, 0, texture, MOVIE_PITCH), "first picture");
    if (!old) CHECK(movie_ring_open(&r, &s), "ring");
    const uint64_t start = now_us();
    uint64_t next_tick = start, frames = 0;
    uint32_t last = 0;
    int running = 1;
    out.shown = 1;
    while (running) {
        const uint64_t begin = now_us();
        if (stop_us && begin - start > stop_us) break;
        for (int step = 0; step < 4 && now_us() >= next_tick && running; step++) {
            next_tick += 16667;
            const uint64_t t = now_us() - start;
            running = old ? stream_frame(&s, t, texture, MOVIE_PITCH)
                          : movie_ring_update(&r, t, texture, MOVIE_PITCH);
        }
        if (now_us() > next_tick + 16667) next_tick = now_us();     /* the rest is dropped */
        if (!running) break;
        const uint32_t id = texture[0] & 0xff;
        for (int i = 0; i < MOVIE_W * MOVIE_H; i++)
            if (texture[i] != (id * 0x10101u | 0xff000000u)) { CHECK(0, "torn picture %u / %08x", id, texture[i]); break; }
        CHECK(id >= last, "went back from %u to %u", last, id);
        if (id != last) out.shown++;
        last = id;
        const uint32_t due = (uint32_t)((now_us() - start) / MOVIE_FRAME_US);
        if (due > id && due - id > out.worst_late) out.worst_late = due - id;
        frames++;
        const uint64_t end = begin + 16667, n = now_us();
        if (n < end) usleep((unsigned)(end - n));
        if (now_us() - begin > out.longest_us) out.longest_us = now_us() - begin;
    }
    out.played_us = now_us() - start;
    out.fps = frames * 1e6 / (double)out.played_us;
    if (!old) movie_ring_close(&r);
    stream_close(&s);
    printf("%s decode %3u ms: %5.1f fps, %u of %u pictures, worst late %u, longest frame %.1f ms, %.2f s\n",
           old ? "old" : "new", decode_us / 1000, out.fps, out.shown, count, out.worst_late,
           out.longest_us / 1000.0, out.played_us / 1e6);
    return out;
}

/* the colours against the exact formula */
static void colours(void)
{
    static unsigned char yuv[MOVIE_W * MOVIE_H * 3 / 2], out[MOVIE_PITCH * MOVIE_H];
    unsigned seed = 1;
    for (size_t i = 0; i < sizeof yuv; i++) { seed = seed * 1103515245u + 12345u; yuv[i] = (unsigned char)(seed >> 16); }
    const unsigned char *u = yuv + MOVIE_W * MOVIE_H, *v = u + MOVIE_W * MOVIE_H / 4;
    movie_colour(yuv, u, v, out);
    double worst = 0;
    for (int y = 0; y < MOVIE_H; y++)
        for (int x = 0; x < MOVIE_W; x++) {
            const int c = (y / 2) * (MOVIE_W / 2) + x / 2;
            const double l = yuv[y * MOVIE_W + x], du = u[c] - 128.0, dv = v[c] - 128.0;
            const double want[3] = { l + 1.402 * dv, l - 0.344136 * du - 0.714136 * dv, l + 1.772 * du };
            const unsigned char *p = out + MOVIE_PITCH * y + 4 * x;
            for (int k = 0; k < 3; k++) {
                const double w = want[k] < 0 ? 0 : want[k] > 255 ? 255 : want[k], d = p[k] > w ? p[k] - w : w - p[k];
                if (d > worst) worst = d;
            }
            if (p[3] != 255) worst = 999;
        }
    printf("colours: worst difference %.2f of 255\n", worst);
    CHECK(worst < 1.2, "colours");
}

/* A loop that waits for the decoder does 5 a second here. The test machine's usleep may
 * oversleep by several ms, so a healthy loop is 40..60. */
#define LOOPS_MIN 30

int main(void)
{
    colours();
    result a = play(75, -1, 50000, 0, 1);
    CHECK(a.fps < 15, "the old player is fast here: this test proves nothing");

    a = play(75, -1, 50000, 0, 0);
    CHECK(a.fps > LOOPS_MIN, "slow");
    CHECK(a.shown >= 70, "pictures left out");
    CHECK(a.worst_late <= 2, "late");
    CHECK(a.played_us > 2900000 && a.played_us < 3200000, "wrong length");

    a = play(75, -1, 90000, 0, 0);
    CHECK(a.fps > LOOPS_MIN && a.shown >= 65, "90 ms a picture");

    /* a hopeless decoder: fewer pictures, but nothing waits for it */
    a = play(75, -1, 300000, 0, 0);
    CHECK(a.fps > LOOPS_MIN && a.shown >= 8, "300 ms a picture");

    a = play(75, 40, 5000, 0, 0);
    CHECK(a.played_us < 1900000, "a damaged picture ends the movie");
    for (int i = 0; i < 20; i++) a = play(75, -1, 20000, 1000u + 7000u * (unsigned)i, 0);
    CHECK(a.played_us < 400000, "a button ends the movie at once");
    a = play(1, -1, 1000, 0, 0);
    CHECK(a.played_us < 200000, "one picture");
    puts(g_failures ? "movie: FAILED" : "movie: all passed");
    return g_failures != 0;
}
