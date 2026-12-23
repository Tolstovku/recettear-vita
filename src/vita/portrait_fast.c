/* portrait_fast.c: see portrait_fast.h. */
#include "portrait_fast.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>

#include "frame_pipeline.h"

#define PORTRAIT_FAST_BLOCKS 3
#define PORTRAIT_FAST_BYTES  (1024u * 1024u)

typedef struct {
    void *data;              /* mapped CDRAM block, NULL = not taken */
    SceUID uid;
    const void *source;      /* pixels it is a copy of, NULL = none */
    unsigned frame;          /* last picture that used it */
    int used;
    vita2d_texture texture;  /* the source's descriptor with our address */
    sprite_t sprite;
} portrait_block;

static portrait_block blocks[PORTRAIT_FAST_BLOCKS];

/* User CDRAM is mapped at 0x60000000, ordinary memory from 0x80000000 up. */
static int in_cdram(const void *p)
{
    return ((uintptr_t)p >> 28) == 6u;
}

static int take_block(portrait_block *b)
{
    void *data = NULL;
    SceUID uid = sceKernelAllocMemBlock("OpenRecetPortrait",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, PORTRAIT_FAST_BYTES, NULL);
    if (uid < 0) return 0;
    if (sceKernelGetMemBlockBase(uid, &data) >= 0 && data &&
        sceGxmMapMemory(data, PORTRAIT_FAST_BYTES, SCE_GXM_MEMORY_ATTRIB_READ) >= 0) {
        b->data = data;
        b->uid = uid;
        return 1;
    }
    sceKernelFreeMemBlock(uid);
    return 0;
}

void portrait_fast_forget(void)
{
    for (int i = 0; i < PORTRAIT_FAST_BLOCKS; ++i) blocks[i].source = NULL;
}

/* 1 when every block is there. */
static int take_blocks(void)
{
    for (int i = 0; i < PORTRAIT_FAST_BLOCKS; ++i) {
        if (blocks[i].data) continue;
        blocks[i].used = 0;
        if (!take_block(&blocks[i])) return 0;
    }
    return 1;
}

void portrait_fast_page_load(int opening)
{
    portrait_fast_forget();
    /* No room (after a dungeon, for example): let go of the pictures of other
     * scenes that are only kept for a quick reload.  Their memory is free a few
     * pictures later, when pick() asks again. */
    if (!take_blocks() && opening) vita_quad_cache_trim();
}

/* A block is rewritten only when the GPU has finished the last picture that
 * used it; a picture still being recorded never counts as finished. */
static int block_idle(const portrait_block *b, unsigned frame)
{
    return b->data && (!b->used ||
        (b->frame != frame && frame_pipeline_frame_complete(b->frame)));
}

static const sprite_t *pick(const sprite_t *source)
{
    const SceGxmTexture *tex = &source->tex->gxm_tex;
    const void *data = sceGxmTextureGetData(tex);
    if (!data || in_cdram(data) || !frame_pipeline_is_active()) return source;
    const unsigned frame = frame_pipeline_current_frame();
    if (frame % 32u == 0u) (void)take_blocks();
    portrait_block *b = NULL;
    for (int i = 0; i < PORTRAIT_FAST_BLOCKS; ++i) {
        if (blocks[i].data && blocks[i].source == data) { b = &blocks[i]; break; }
        if (block_idle(&blocks[i], frame) &&
            (!b || !blocks[i].used || (b->used && (int)(blocks[i].frame - b->frame) < 0)))
            b = &blocks[i];
    }
    if (!b) return source;
    if (b->source != data) {
        const size_t bytes = (size_t)source->width * source->height * 4u;
        if (bytes > PORTRAIT_FAST_BYTES || (source->width & 7u) ||
            sceGxmTextureGetType(tex) != SCE_GXM_TEXTURE_LINEAR ||
            sceGxmTextureGetFormat(tex) != SCE_GXM_TEXTURE_FORMAT_A8R8G8B8 ||
            sceGxmTextureGetMipmapCount(tex) > 1)
            return source;
        b->source = NULL;
        memset(&b->texture, 0, sizeof b->texture);
        b->texture.gxm_tex = *tex;
        if (sceGxmTextureSetData(&b->texture.gxm_tex, b->data) < 0) return source;
        memcpy(b->data, data, bytes);
        b->sprite = *source;
        b->sprite.tex = &b->texture;
        b->source = data;
    }
    b->used = 1;
    b->frame = frame;
    return &b->sprite;
}

#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
static struct { int index; const void *from, *drawn; } shown[2];

static char place(const void *p) { return !p ? '-' : in_cdram(p) ? 'C' : 'M'; }

int portrait_fast_text(char *out, size_t size)
{
    if (!shown[0].from && !shown[1].from) return 0;
    SceKernelFreeMemorySizeInfo mem;
    memset(&mem, 0, sizeof mem);
    mem.size = (int)sizeof mem;
    (void)sceKernelGetFreeMemorySize(&mem);
    int have = 0;
    for (int i = 0; i < PORTRAIT_FAST_BLOCKS; ++i) have += blocks[i].data != NULL;
    snprintf(out, size, "left %d %c%c right %d %c%c blocks %d cdram %d main %d",
             shown[0].index, place(shown[0].from), place(shown[0].drawn),
             shown[1].index, place(shown[1].from), place(shown[1].drawn),
             have, (int)(mem.size_cdram >> 10), (int)(mem.size_user >> 10));
    memset(shown, 0, sizeof shown);
    return 1;
}
#endif

const sprite_t *portrait_fast_pick(const sprite_t *source, int side, int index)
{
    if (!source || !source->tex) return source;
    const sprite_t *draw = source;
        draw = pick(source);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    shown[side & 1].index = index;
    shown[side & 1].from = sceGxmTextureGetData(&source->tex->gxm_tex);
    shown[side & 1].drawn = sceGxmTextureGetData(&draw->tex->gxm_tex);
#else
    (void)side;
    (void)index;
#endif
    return draw;
}
