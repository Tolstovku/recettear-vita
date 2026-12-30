#include "customer_hearts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_on, g_saved;
static char g_path[256];

int  customer_hearts_on(void)    { return g_on; }
void customer_hearts_set(int on) { g_on = on != 0; }

void customer_hearts_open(const char *path)
{
    g_on = g_saved = 0;
    g_path[0] = 0;
    if (!path || strlen(path) >= sizeof g_path) return;
    strcpy(g_path, path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    g_on = g_saved = fgetc(f) == '1';
    fclose(f);
}

void customer_hearts_save(void)
{
    if (g_on == g_saved || !g_path[0]) return;
    FILE *f = fopen(g_path, "wb");
    if (!f) return;
    const int ok = fputs(g_on ? "1\n" : "0\n", f) >= 0;
    if (fclose(f) == 0 && ok) g_saved = g_on;
}

int customer_hearts_level(int closeness)
{
    if (closeness < 0) return 0;
    const int level = closeness / 10;
    return level > CUSTOMER_HEARTS_MAX ? CUSTOMER_HEARTS_MAX : level;
}

/* ---- the characters 0..9 and the times sign ---------------------------------------
 * The button hints ("Item Details") are baked pictures with only the digits
 * 1..4, so these are our own strokes in the same style: thin round lines, white,
 * with a soft shadow to the lower right. Units: a digit is 13 high. Each row is
 * one cubic curve; { a, a, b, b } is a straight line. */
#define LINE(ax, ay, bx, by) { ax, ay, ax, ay, bx, by, bx, by }
static const struct { signed char c; float p[8]; } k_stroke[] = {
    { 0, { 0.8f, 6.5f, 0.8f, 2.6f, 2.0f, 0.8f, 4.1f, 0.8f } },
    { 0, { 4.1f, 0.8f, 6.2f, 0.8f, 7.4f, 2.6f, 7.4f, 6.5f } },
    { 0, { 7.4f, 6.5f, 7.4f, 10.4f, 6.2f, 12.2f, 4.1f, 12.2f } },
    { 0, { 4.1f, 12.2f, 2.0f, 12.2f, 0.8f, 10.4f, 0.8f, 6.5f } },
    { 1, LINE(1.5f, 2.8f, 4.5f, 0.9f) },
    { 1, LINE(4.5f, 0.9f, 4.5f, 12.2f) },
    { 2, { 0.9f, 1.7f, 2.0f, 1.0f, 3.0f, 0.8f, 3.8f, 0.8f } },
    { 2, { 3.8f, 0.8f, 5.6f, 0.8f, 6.8f, 1.9f, 6.8f, 3.6f } },
    { 2, { 6.8f, 3.6f, 6.8f, 6.4f, 3.0f, 8.4f, 1.1f, 12.2f } },
    { 2, LINE(1.1f, 12.2f, 7.4f, 12.2f) },
    { 3, { 1.0f, 1.4f, 2.0f, 0.9f, 3.0f, 0.8f, 3.7f, 0.8f } },
    { 3, { 3.7f, 0.8f, 5.4f, 0.8f, 6.5f, 1.7f, 6.5f, 3.3f } },
    { 3, { 6.5f, 3.3f, 6.5f, 5.0f, 5.0f, 6.1f, 2.6f, 6.1f } },
    { 3, { 2.6f, 6.1f, 5.5f, 6.1f, 7.1f, 7.2f, 7.1f, 9.0f } },
    { 3, { 7.1f, 9.0f, 7.1f, 11.0f, 5.6f, 12.2f, 3.5f, 12.2f } },
    { 3, { 3.5f, 12.2f, 2.6f, 12.2f, 1.6f, 12.0f, 0.9f, 11.6f } },
    { 4, LINE(5.7f, 12.2f, 5.7f, 1.0f) },
    { 4, LINE(5.7f, 1.0f, 0.8f, 8.8f) },
    { 4, LINE(0.8f, 8.8f, 7.6f, 8.8f) },
    { 5, LINE(6.7f, 0.8f, 1.8f, 0.8f) },
    { 5, LINE(1.8f, 0.8f, 1.7f, 5.8f) },
    { 5, { 1.7f, 5.8f, 4.6f, 5.3f, 7.0f, 6.2f, 7.0f, 8.8f } },
    { 5, { 7.0f, 8.8f, 7.0f, 11.0f, 5.3f, 12.2f, 3.3f, 12.2f } },
    { 5, { 3.3f, 12.2f, 2.4f, 12.2f, 1.6f, 12.0f, 1.0f, 11.7f } },
    { 6, { 6.7f, 1.2f, 6.2f, 0.9f, 5.7f, 0.8f, 5.2f, 0.8f } },
    { 6, { 5.2f, 0.8f, 2.5f, 0.8f, 0.9f, 3.6f, 0.9f, 7.6f } },
    { 6, { 0.9f, 7.6f, 0.9f, 10.6f, 2.2f, 12.2f, 4.1f, 12.2f } },
    { 6, { 4.1f, 12.2f, 6.0f, 12.2f, 7.3f, 10.8f, 7.3f, 8.9f } },
    { 6, { 7.3f, 8.9f, 7.3f, 7.0f, 6.1f, 5.8f, 4.5f, 5.8f } },
    { 6, { 4.5f, 5.8f, 2.8f, 5.8f, 1.3f, 6.8f, 1.0f, 8.4f } },
    { 7, LINE(0.8f, 0.8f, 7.3f, 0.8f) },
    { 7, { 7.3f, 0.8f, 5.2f, 4.0f, 3.2f, 8.0f, 2.7f, 12.2f } },
    { 8, { 1.4f, 3.6f, 1.4f, 1.8f, 2.6f, 0.8f, 4.1f, 0.8f } },
    { 8, { 4.1f, 0.8f, 5.6f, 0.8f, 6.8f, 1.8f, 6.8f, 3.5f } },
    { 8, { 6.8f, 3.5f, 6.8f, 6.3f, 0.8f, 6.0f, 0.8f, 9.4f } },
    { 8, { 0.8f, 9.4f, 0.8f, 11.2f, 2.2f, 12.2f, 4.1f, 12.2f } },
    { 8, { 4.1f, 12.2f, 6.0f, 12.2f, 7.4f, 11.2f, 7.4f, 9.4f } },
    { 8, { 7.4f, 9.4f, 7.4f, 6.4f, 1.4f, 6.2f, 1.4f, 3.6f } },
    { 9, { 1.5f, 11.8f, 2.0f, 12.1f, 2.5f, 12.2f, 3.0f, 12.2f } },
    { 9, { 3.0f, 12.2f, 5.7f, 12.2f, 7.3f, 9.4f, 7.3f, 5.4f } },
    { 9, { 7.3f, 5.4f, 7.3f, 2.4f, 6.0f, 0.8f, 4.1f, 0.8f } },
    { 9, { 4.1f, 0.8f, 2.2f, 0.8f, 0.9f, 2.2f, 0.9f, 4.1f } },
    { 9, { 0.9f, 4.1f, 0.9f, 6.0f, 2.1f, 7.2f, 3.7f, 7.2f } },
    { 9, { 3.7f, 7.2f, 5.4f, 7.2f, 6.9f, 6.2f, 7.2f, 4.6f } },
    /* the times sign: smaller than a letter x, and half way up the digit */
    { 10, LINE(0.9f, 4.2f, 5.5f, 8.8f) },
    { 10, LINE(5.5f, 4.2f, 0.9f, 8.8f) },
};

/* squared distance from (x, y) to character c */
static float stroke_dist2(int c, float x, float y)
{
    enum { STEPS = 10 };
    float best = 1e9f;
    for (size_t i = 0; i < sizeof k_stroke / sizeof *k_stroke; ++i) {
        const float *p = k_stroke[i].p;
        if (k_stroke[i].c != c) continue;
        const int line = p[0] == p[2] && p[1] == p[3], n = line ? 1 : STEPS;
        float ax = p[0], ay = p[1];
        for (int k = 1; k <= n; ++k) {
            const float t = (float)k / (float)n, u = 1 - t;
            const float b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
            const float bx = b0 * p[0] + b1 * p[2] + b2 * p[4] + b3 * p[6];
            const float by = b0 * p[1] + b1 * p[3] + b2 * p[5] + b3 * p[7];
            const float dx = bx - ax, dy = by - ay;
            float s = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
            s = s < 0 ? 0 : s > 1 ? 1 : s;
            const float ex = x - ax - s * dx, ey = y - ay - s * dy;
            if (ex * ex + ey * ey < best) best = ex * ex + ey * ey;
            ax = bx;
            ay = by;
        }
    }
    return best;
}

#define CHAR_HALF 0.82f     /* half a line: the ink of the hints' own "2" and "3" */

static float ramp(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* bmp/data_win.tga, the sheet of the button hints: its lower right is empty */
static void draw_characters(uint8_t *bgra)
{
    const float k = CUSTOMER_HEARTS_CHAR_UNIT;
    for (int c = 0; c < CUSTOMER_HEARTS_CHARS; ++c)
        for (int y = 0; y < CUSTOMER_HEARTS_CHAR_H; ++y)
            for (int x = 0; x < CUSTOMER_HEARTS_CHAR_W; ++x) {
                const float u = ((float)x + 0.5f - CUSTOMER_HEARTS_CHAR_PAD) / k;
                const float v = ((float)y + 0.5f - CUSTOMER_HEARTS_CHAR_PAD) / k;
                const float body = ramp(0.5f + (CHAR_HALF - sqrtf(stroke_dist2(c, u, v))) * k);
                const float dark = 0.6f * ramp((2.0f - sqrtf(stroke_dist2(c, u - 1.9f, v - 1.9f))) / 1.6f);
                const float a = body + dark * (1 - body);
                uint8_t *d = bgra + 4 * ((CUSTOMER_HEARTS_CHAR_V + y) * 512
                                         + CUSTOMER_HEARTS_CHAR_U + c * CUSTOMER_HEARTS_CHAR_W + x);
                /* as in the hints, the edge of a line is grey as well as thin */
                d[0] = d[1] = d[2] = (uint8_t)(255 * body + 0.5f);
                d[3] = (uint8_t)(255 * a + 0.5f);
            }
}

void customer_hearts_patch_image(const char *name, uint8_t *bgra, uint32_t width, uint32_t height)
{
    if (!name || !bgra || width != 512 || height != 512) return;
    if (!strcmp(name, "bmp/data_win.tga")) draw_characters(bgra);
    if (strcmp(name, "bmp/hpmp_base.tga")) return;
    /* one more pixel on each side: red without alpha, for the linear filter */
    for (int y = -1; y <= CUSTOMER_HEART_H; ++y)
        for (int x = -1; x <= CUSTOMER_HEART_W; ++x) {
            const uint8_t *s = bgra + 4 * ((54 + y) * 512 + 381 + x);
            uint8_t *d = bgra + 4 * ((CUSTOMER_HEART_V + y) * 512 + CUSTOMER_HEART_U + x);
            d[0] = d[1] = 0;
            d[2] = 255;
            /* pure red on white: what is not white is the heart */
            d[3] = s[2] > 250 && s[3] == 255 ? (uint8_t)(255 - s[1]) : 0;
        }
}
