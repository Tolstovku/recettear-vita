/* button_hint.c: see button_hint.h. Pure C, host-tested. */
#include "button_hint.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "font_atlas.h"
#include "input.h"

/* ---- which control ---------------------------------------------------- */

/* The order of slot_buttons[] in vita/input_vita.c. A binding value is the
 * slot + 0x28 (0x27 + slot, one-based). */
static const uint8_t k_slot_hint[] = {
    BUTTON_HINT_NONE, BUTTON_HINT_NONE, BUTTON_HINT_NONE, BUTTON_HINT_NONE,
    BUTTON_HINT_CROSS, BUTTON_HINT_CIRCLE, BUTTON_HINT_SQUARE, BUTTON_HINT_TRIANGLE,
    BUTTON_HINT_SELECT, BUTTON_HINT_L, BUTTON_HINT_R,
    BUTTON_HINT_RSTICK, BUTTON_HINT_RSTICK, BUTTON_HINT_RSTICK,
};

int button_hint_for_mask(unsigned mask)
{
    int best = 0;
    for (int block = 0; block < 2; ++block)             /* player 1 */
        for (int k = 0; k < INPUT_BINDING_SLOTS; ++k) {
            const int slot = g_input_bindings[block][k] - 0x28;
            if (input_binding_mask[k] != mask || slot < 4 ||
                slot >= (int)sizeof k_slot_hint) continue;
            if (!best || slot < best) best = slot;
        }
    return best ? k_slot_hint[best] : BUTTON_HINT_NONE;
}

const char *button_hint_text(int id)
{
    static const char *const names[] = {
        "", "\1", "\2", "\3", "\4", "\5", "SELECT", "L", "R", "R-stick", "START"
    };
    return (unsigned)id < sizeof names / sizeof *names ? names[id] : "";
}

/* ---- text ------------------------------------------------------------- */

static void replace(char *at, size_t old_len, const char *with)
{
    const size_t n = strlen(with);
    if (n > old_len) return;
    memcpy(at, with, n);
    memmove(at + n, at + old_len, strlen(at + old_len) + 1);
}

void button_hint_fix_text(char *text)
{
    for (char *p = text; (p = strstr(p, "Button ")) != NULL; ) {
        if (p[7] >= '1' && p[7] <= '4') {
            const int id = button_hint_for_mask(0x10u << (p[7] - '1'));
            if (id) replace(p, 8, button_hint_text(id));
        }
        ++p;
    }
    /* The settings program of the PC release; the Vita port reads the same
     * settings from recet.ini. */
    for (char *p = text; (p = strstr(p, "custom.exe")) != NULL; ) {
        replace(p, 10, "recet.ini");
        if ((p = strstr(p, "program")) != NULL) replace(p, 7, "file");
        else break;
    }
    /* The tutorial event (iv1_4): the button that puts an item on a counter. */
    char *p = strstr(text, "\"primary\"");
    const int id = button_hint_for_mask(0x10);
    if (p && id) replace(p, 9, button_hint_text(id));
    p = strstr(text, "Primary... button?");
    if (p && id) replace(p, 7, button_hint_text(id));
}

/* ---- shapes ----------------------------------------------------------- */

typedef struct { float r, g, b, a; } rgba;

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
    const float dx = bx - ax, dy = by - ay;
    const float t = clamp01(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy));
    return hypotf(px - ax - t * dx, py - ay - t * dy);
}

static rgba over(rgba s, rgba d)
{
    const float a = s.a + d.a * (1 - s.a);
    if (a <= 0) return (rgba){0, 0, 0, 0};
    const float k = d.a * (1 - s.a);
    return (rgba){ (s.r * s.a + d.r * k) / a, (s.g * s.a + d.g * k) / a,
                   (s.b * s.a + d.b * k) / a, a };
}

static rgba paint(uint32_t rgb, float cover)
{
    return (rgba){ (float)(rgb >> 16 & 255), (float)(rgb >> 8 & 255), (float)(rgb & 255),
                   clamp01(cover) };
}

/* One pixel of an icon of radius `r`; x, y relative to its centre. */
static rgba icon_pixel(int id, float x, float y, float r)
{
    const float u = x / r, v = y / r, d = hypotf(u, v);
    if (id == BUTTON_HINT_DPAD) {
        const float ax = fabsf(u), ay = fabsf(v);
        const float h = fmaxf(ax - 0.92f, ay - 0.34f), w = fmaxf(ax - 0.34f, ay - 0.92f);
        const float e = fminf(h, w);
        return over(paint(0xf2f4f8, 0.5f - (e + 0.16f) * r), paint(0x15171c, 0.5f - e * r));
    }
    rgba px = over(paint(0x23262e, 0.5f - (d - 0.88f) * r), paint(0xc4c9d4, 0.5f - (d - 1) * r));
    float e = 1;
    uint32_t col = 0;
    switch (id) {
    case BUTTON_HINT_CROSS:
        col = 0x8db8ff;
        e = fminf(seg_dist(u, v, -0.42f, -0.42f, 0.42f, 0.42f),
                  seg_dist(u, v, -0.42f, 0.42f, 0.42f, -0.42f));
        break;
    case BUTTON_HINT_CIRCLE:
        col = 0xff6b6b;
        e = fabsf(d - 0.48f);
        break;
    case BUTTON_HINT_SQUARE:
        col = 0xff9ad2;
        e = fabsf(fmaxf(fabsf(u), fabsf(v)) - 0.42f);
        break;
    case BUTTON_HINT_TRIANGLE:
        col = 0x4fe0ae;
        e = fminf(seg_dist(u, v, 0, -0.55f, 0.52f, 0.34f),
                  fminf(seg_dist(u, v, 0, -0.55f, -0.52f, 0.34f),
                        seg_dist(u, v, -0.52f, 0.34f, 0.52f, 0.34f)));
        break;
    default: return px;
    }
    return over(paint(col, 0.5f - (e - 0.12f) * r), px);
}

static rgba load(const uint8_t *p) { return (rgba){ p[2], p[1], p[0], p[3] / 255.0f }; }

static void store(uint8_t *p, rgba c)
{
    p[0] = (uint8_t)(c.b + 0.5f);
    p[1] = (uint8_t)(c.g + 0.5f);
    p[2] = (uint8_t)(c.r + 0.5f);
    p[3] = (uint8_t)(c.a * 255.0f + 0.5f);
}

void button_hint_glyph(int id, uint8_t *dst, size_t pitch)
{
    for (int y = 0; y < BUTTON_HINT_CELL_H; ++y)
        for (int x = 0; x < BUTTON_HINT_CELL_W; ++x)
            store(dst + (size_t)y * pitch + (size_t)x * 4,
                  icon_pixel(id, (float)x + 0.5f - 23, (float)y + 0.5f - 24.5f, 18.5f));
}

/* ---- baked text ------------------------------------------------------- */

typedef struct { uint8_t *px; int w, h; } image;

static uint8_t *at(const image *im, int x, int y)
{
    return im->px + ((size_t)y * (size_t)im->w + (size_t)x) * 4;
}

static void draw_icon(const image *im, int id, float cx, float cy, float r)
{
    for (int y = (int)(cy - r) - 1; y <= (int)(cy + r) + 1; ++y)
        for (int x = (int)(cx - r) - 1; x <= (int)(cx + r) + 1; ++x)
            if (x >= 0 && y >= 0 && x < im->w && y < im->h)
                store(at(im, x, y), over(icon_pixel(id, (float)x + 0.5f - cx,
                                                    (float)y + 0.5f - cy, r),
                                         load(at(im, x, y))));
}

/* A short label in the game's own font (body in the high nibble, dark halo in
 * the low one), scaled to a cap height of `cap` pixels. Returns its width;
 * draws only when im is given. */
static float draw_label(const image *im, const char *s, float x, float top, float cap)
{
    const float k = cap / 34.0f;             /* capitals are 34 rows of a 50-row cell */
    const float x_start = x;
    for (; *s; ++s) {
        if ((size_t)(uint8_t)*s >= g_font_atlas.fontidx_count) continue;
        const struct font_atlas_record *r = &g_font_atlas.fontidx[(uint8_t)*s];
        const int gw = r->tex_width, gh = r->tex_height;
        if (gw <= 0 || gh <= 0 || (uint32_t)(gw * gh) != r->data_size ||
            (size_t)r->data_offset + r->data_size > g_font_atlas.fontdata_size) continue;
        const uint8_t *g = g_font_atlas.fontdata + r->data_offset;
        const float y0 = top + (float)(r->ascent - r->origin_y - 6) * k;
        int eff = 0;
        for (int i = 0; i < gw * gh; ++i)
            if ((g[i] & 0xf0) && (g[i] & 15) && i % gw >= eff) eff = i % gw + 1;
        for (int y = (int)y0; im && y < (int)(y0 + (float)gh * k) + 1; ++y)
            for (int px = (int)x; px < (int)(x + (float)gw * k) + 1; ++px) {
                if (px < 0 || y < 0 || px >= im->w || y >= im->h) continue;
                float body = 0, halo = 0;
                for (int j = 0; j < 16; ++j) {       /* 4x4 box samples */
                    const int sx = (int)floorf(((float)px + ((float)(j & 3) + 0.5f) / 4 - x) / k);
                    const int sy = (int)floorf(((float)y + ((float)(j >> 2) + 0.5f) / 4 - y0) / k);
                    if (sx < 0 || sy < 0 || sx >= gw || sy >= gh) continue;
                    const uint8_t v = g[sy * gw + sx];
                    body += (float)(v >> 4) * (float)(v & 15) / 225.0f;
                    halo += (float)(v & 15) / 15.0f;
                }
                halo /= 16;
                if (halo <= 0) continue;
                const float c = body / 16 / halo * 255;
                store(at(im, px, y), over((rgba){c, c, c, clamp01(halo)}, load(at(im, px, y))));
            }
        x += (float)(eff - 3) * k;
    }
    return x - x_start;
}

/* bmp/data_win.tga: seven 200x32 strips "<label>: <action>". The action stays
 * where it is; the new label ends just before the colon. */
static void patch_data_win(const image *im)
{
    static const struct { short top, colon; short mask; } line[] = {
        { 200, 369, 0x10 }, { 233, 340, 0x10 }, { 264, 369, 0x20 }, { 297, 353, 0x20 },
        { 329, 369, 0x40 }, { 360, 352, 0x80 }, { 393, 363, 0 },
    };
    if (im->w != 512 || im->h != 512) return;
    for (size_t i = 0; i < sizeof line / sizeof *line; ++i) {
        const int id = line[i].mask ? button_hint_for_mask((unsigned)line[i].mask)
                                    : BUTTON_HINT_START;
        if (!id) continue;
        const int y0 = 192 + 32 * (int)i;
        for (int y = y0; y < y0 + 32; ++y)
            memset(at(im, 289, y), 0, (size_t)(line[i].colon - 1 - 289) * 4);
        if (id <= BUTTON_HINT_LAST_ICON) {
            draw_icon(im, id, (float)line[i].colon - 13, (float)line[i].top + 6.5f, 9.5f);
        } else {
            const char *s = button_hint_text(id);
            const float w = draw_label(NULL, s, 0, 0, 13);
            draw_label(im, s, (float)line[i].colon - 4 - w, (float)line[i].top, 13);
        }
    }
}

/* The eight "Character Controls" pages. */
struct sousa_line { char file[4]; short mask, x0, x1, rest, end, y0, y1, strip_dx; };
static const struct sousa_line k_sousa[] = {
#include "button_hint_sousa.inc"
};

static int differs(const uint8_t *a, const uint8_t *b)
{
    return abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]) > 45;
}

static void patch_sousa(const image *im, const char *file)
{
    enum { STRIP_Y = 346, STRIP_H = 14, PAD = 1, END = 3 };   /* a text-free strip of the skill panel */
    if (im->w != 1024 || im->h != 512) return;
    for (size_t i = 0; i < sizeof k_sousa / sizeof *k_sousa; ++i) {
        const struct sousa_line *l = &k_sousa[i];
        if (memcmp(l->file, file, 3)) continue;
        const int id = l->mask ? button_hint_for_mask((unsigned)l->mask) : BUTTON_HINT_DPAD;
        if (!id) continue;
        const int small = !l->mask && l->rest == l->x1 + 1;   /* the pages with a longer text */
        const float cap = small ? 8 : 9, r = small ? 6.0f : 7.0f;
        int width = id <= BUTTON_HINT_LAST_ICON ? (int)(2 * r + 0.5f)
                  : (int)(draw_label(NULL, button_hint_text(id), 0, 0, cap) + 1.5f);
        /* Close the gap: the rest of the line follows the new label at the
         * word distance it had. */
        int dx = l->x1 - l->x0 - width;
        if (dx < 0) dx = 0;
        for (int y = l->y0; y < l->y1; ++y) {
            const int sy = STRIP_Y + (y - l->y0) % STRIP_H;
            for (int x = l->x0 - PAD; x < l->end + END; ++x) {
                const uint8_t *bg = at(im, x - l->strip_dx, sy);
                const int from = x + dx;
                const uint8_t *src = bg;
                if (from >= l->rest - PAD && from < l->end + END) {
                    const uint8_t *moved = at(im, from, y);
                    if (differs(moved, at(im, from - l->strip_dx, sy))) src = moved;
                }
                memmove(at(im, x, y), src, 4);
            }
        }
        const float mid = (float)l->y0 + (small ? 6.0f : 7.5f);
        if (id <= BUTTON_HINT_LAST_ICON)
            draw_icon(im, id, (float)l->x0 + r, mid, r);
        else
            draw_label(im, button_hint_text(id), (float)l->x0, mid - cap / 2, cap);
    }
}

/* bmp/title_fuki.tga: the Exit bubble says "Exit game and / return to
 * Windows". Keep "Exit game", centred in the bubble. */
static void patch_title_fuki(const image *im)
{
    enum { X0 = 24, X1 = 176, Y0 = 760, Y1 = 806, CUT = 117, ROWS = 23, DOWN = 11, RIGHT = 17 };
    if (im->w != 512 || im->h != 1024) return;
    for (int y = Y1 - 1; y >= Y0; --y)
        for (int x = X1 - 1; x >= X0; --x) {
            const int sx = x - RIGHT, sy = y - DOWN;
            if (sx >= X0 && sx < CUT && sy >= Y0 && sy < Y0 + ROWS)
                memcpy(at(im, x, y), at(im, sx, sy), 4);
            else
                memset(at(im, x, y), 0, 4);
        }
}

void button_hint_patch_image(const char *name, uint8_t *bgra, uint32_t width, uint32_t height)
{
    if (!name || !bgra || strncmp(name, "bmp/", 4)) return;
    const image im = { bgra, (int)width, (int)height };
    if (!strcmp(name, "bmp/data_win.tga")) patch_data_win(&im);
    else if (!strcmp(name, "bmp/title_fuki.tga")) patch_title_fuki(&im);
    else if (!strncmp(name, "bmp/sousa_", 10) && strlen(name) == 17) patch_sousa(&im, name + 10);
}
