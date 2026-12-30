/* Portraits of story scenes and of customers when loads fail: nothing crashes,
 * leaks or is freed twice, a picture named twice is one picture, and a failed
 * one comes back.  story_pictures.c and scene_buy.c with a made-up loader. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "story_pictures.h"
#include "scene_buy.h"
#include "worker_load.h"
#include "vita/portrait_fast.h"

static int bad, live, loads, fail_percent, fail_next;
static void (*ae8)(void), (*b13)(void);
static void check(int ok, const char *what) { if (!ok) { printf("FAIL %s\n", what); ++bad; } }

int sprite_load(IDirect3DDevice8 *dev, const char *name, uint32_t w, uint32_t h, sprite_t *s)
{
    (void)dev;
    sprite_destroy(s);
    ++loads;
    if (fail_next ? fail_next-- > 0 : rand() % 100 < fail_percent) return 0;
    s->tex = calloc(1, sizeof *s->tex);         /* the sanitizer sees a leak or a double free */
    s->width = w; s->height = h;
    ++live;
    return name[0] != 0;
}
void sprite_destroy(sprite_t *s) { if (s->tex) { free(s->tex); --live; } memset(s, 0, sizeof *s); }
void portrait_fast_forget(void) {}
void portrait_fast_page_load(int opening) { (void)opening; }
void worker_load_set_sec_body(int id, void (*fn)(void)) { if (id == WORKER_LOAD_SEC_BODY_AE8) ae8 = fn; else b13 = fn; }

/* What the drawing code does with a picture: look at it only if it is there. */
static int draw(const sprite_t *s) { return s && s->tex ? s->tex->dummy == 0 && s->width == 512 : 0; }

static void story(void)
{
    static struct ive_program p;
    const char *names[] = { "13", "15", "13", "01", "", "13" };
    p.n_chrname = 6;
    for (int i = 0; i < 6; ++i) { strcpy(p.chrname[i], names[i]); p.chr_w[i] = p.chr_h[i] = 512; }
    IDirect3DDevice8 dev = {0};
    story_pictures_load(&dev, &p);
    check(loads == 3, "a name that stands there three times is loaded once");
    check(story_picture(0) == story_picture(2) && draw(story_picture(5)), "its numbers give one picture");
    check(!story_picture(4) && !story_picture(-1) && !story_picture(6) && !story_picture(1 << 30), "no picture: NULL");
    fail_next = 1;
    story_pictures_load(&dev, &p);
    check(!story_picture(0) && !story_picture(2) && story_picture(1), "only the failed one is missing");
    int n = 0;
    while (!story_picture_retry(&dev, &p, 2) && n < 1000) ++n;
    check(n == 29 && draw(story_picture(0)) && draw(story_picture(2)), "it comes back after half a second");
    fail_percent = 100;
    story_pictures_load(&dev, &p);
    loads = 0;
    for (n = 0; n < 100000; ++n) check(!story_picture_retry(&dev, &p, 0), "it cannot load");
    check(loads == 5, "a broken picture is tried five times, not for ever");
    for (n = 0; n < 20000; ++n) {               /* random scenes with random faults */
        fail_percent = rand() % 101;
        p.n_chrname = rand() % (IVE_MAX_NAMES + 8);     /* also more than there is room for */
        const int used = p.n_chrname > IVE_MAX_NAMES ? IVE_MAX_NAMES : p.n_chrname;
        for (int i = 0; i < used; ++i) { sprintf(p.chrname[i], "%d", rand() % 20); p.chr_w[i] = p.chr_h[i] = 512; }
        story_pictures_load(&dev, &p);
        for (int k = 0; k < 40; ++k) { int g = rand() % 80 - 8; if (!story_picture(g)) story_picture_retry(&dev, &p, g); draw(story_picture(g)); }
        if (rand() % 4 == 0) story_pictures_free();
    }
    story_pictures_free();
    story_pictures_free();
    check(live == 0, "story: every picture was released");
}

static void shop(void)
{
    IDirect3DDevice8 dev = {0};
    scene_buy_init(&dev);
    for (int p = 0; p < 3; ++p) {
        g_scene_buy_valid[p] = 1;
        g_scene_buy_count[p] = 10;
        for (int s = 0; s < 10; ++s) sprintf(g_scene_buy_names[p][s], "ivent/%d_%02d.tga", p, s);
    }
    loads = fail_percent = 0;
    for (int k = 0; k < 1000; ++k) scene_buy_retry_slot(1, 8);
    check(loads == 0, "a page that is not loaded is left alone");
    g_scene_buy_current_page = 1;
    fail_next = 0; b13();
    sprite_destroy(&g_scene_buy_sprites[1][8]);          /* = this one failed */
    int n = 0;
    while (!draw(&g_scene_buy_sprites[1][8]) && n < 1000) { scene_buy_retry_slot(1, 8); ++n; }
    check(n == 30, "a missing expression comes back while she talks");
    scene_buy_release_customer_pages();
    check(live == 0, "customer gone: released");
    loads = 0;
    for (int k = 0; k < 1000; ++k) scene_buy_retry_slot(1, 8);
    check(loads == 0, "after the release nothing is loaded again");
    scene_buy_retry_slot(-1, 0); scene_buy_retry_slot(0, 10); scene_buy_retry_slot(1 << 30, 1 << 30);
    for (n = 0; n < 20000; ++n) {
        fail_percent = rand() % 101;
        if (rand() % 3 == 0) ae8();
        g_scene_buy_current_page = rand() % 3;
        b13();
        for (int k = 0; k < 60; ++k) { int p = rand() % 3, s = rand() % 10; scene_buy_retry_slot(p, s); draw(&g_scene_buy_sprites[p][s]); }
        if (rand() % 2) scene_buy_release_customer_pages();
    }
    scene_buy_release_customer_pages();
    for (int s = 0; s < 10; ++s) sprite_destroy(&g_scene_buy_sprites[0][s]);
    sprite_destroy(&g_scene_buy_chrname); sprite_destroy(&g_scene_buy_shopmode);
    check(live == 0, "shop: every picture was released");
}

int main(void)
{
    srand(1);
    story();
    shop();
    printf("talk pictures: %s\n", bad ? "FAILED" : "all passed");
    return bad != 0;
}
