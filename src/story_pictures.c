/* story_pictures.c: see story_pictures.h. */
#include "story_pictures.h"

#include <string.h>

#include "picture_retry.h"

static sprite_t g_picture[IVE_MAX_NAMES];
static int      g_owner[IVE_MAX_NAMES];     /* the slot that holds the picture; itself if first */
static unsigned g_calls[IVE_MAX_NAMES];
static int      g_count;

static int load_slot(struct IDirect3DDevice8 *dev, const struct ive_program *prog, int i)
{
    return sprite_load(dev, prog->chrname[i],
                       (uint32_t)prog->chr_w[i], (uint32_t)prog->chr_h[i], &g_picture[i]);
}

void story_pictures_free(void)
{
    for (int i = 0; i < g_count; i++)
        if (g_picture[i].tex != NULL)       /* only owners have one */
            sprite_destroy(&g_picture[i]);
    memset(g_picture, 0, sizeof g_picture);
    memset(g_calls, 0, sizeof g_calls);
    g_count = 0;
}

void story_pictures_load(struct IDirect3DDevice8 *dev, const struct ive_program *prog)
{
    story_pictures_free();
    int n = prog->n_chrname;
    if (n < 0) n = 0;
    if (n > IVE_MAX_NAMES) n = IVE_MAX_NAMES;
    g_count = n;
    for (int i = 0; i < n; i++) {
        g_owner[i] = i;
        if (prog->chrname[i][0] == '\0') continue;
        for (int j = 0; j < i; j++)
            if (g_owner[j] == j && strcmp(prog->chrname[j], prog->chrname[i]) == 0) {
                g_owner[i] = j;
                break;
            }
        if (g_owner[i] == i)
            (void)load_slot(dev, prog, i);
    }
}

const sprite_t *story_picture(int slot)
{
    if (slot < 0 || slot >= g_count) return NULL;
    const sprite_t *s = &g_picture[g_owner[slot]];
    return s->tex != NULL ? s : NULL;
}

int story_picture_retry(struct IDirect3DDevice8 *dev, const struct ive_program *prog, int slot)
{
    if (slot < 0 || slot >= g_count || slot >= prog->n_chrname) return 0;
    const int i = g_owner[slot];
    if (g_picture[i].tex != NULL || prog->chrname[i][0] == '\0') return 0;
    return picture_retry_due(&g_calls[i]) && load_slot(dev, prog, i) && g_picture[i].tex != NULL;
}
