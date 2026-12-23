#ifdef __vita__
#include "vita_sprite.h"

#include <psp2/kernel/sysmem.h>
#include <stdlib.h>
#include <string.h>

#include "sprite_image.h"
#include "vita/mip_layout.h"
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vita/vert_jobs.h"
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "vita/frame_pipeline.h"
#endif

static void sprite_free_texture(vita_sprite *sprite)
{
    if (!sprite->texture) return;
    vita2d_free_texture(sprite->texture);
    sprite->texture = NULL;
}

void vita_sprite_destroy_completed(vita_sprite *sprite)
{
    if (!sprite || !sprite->texture) return;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* "completed" is not implied after late_present_after_sim(): the
         * pipeline can still have the previous frame in flight.  Queue the
         * texture with the current frame tag; never free it here. */
        if (frame_pipeline_retire_texture(sprite->texture))
            sprite->texture = NULL;
        return;
    }
#endif
    sprite_free_texture(sprite);
}

void vita_sprite_destroy(vita_sprite *sprite)
{
    if (!sprite || !sprite->texture) return;
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* Pipeline-active destroy: no full finish.  The texture is retired
         * with a tag at least as late as any draw flushed by the caller. */
        if (frame_pipeline_retire_texture(sprite->texture))
            sprite->texture = NULL;
        return;
    }
#endif
    vita2d_wait_rendering_done();
    sprite_free_texture(sprite);
}

int vita_sprite_create(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height)
{
    vita_sprite_destroy(sprite);
    if (!bgra || width == 0 || height == 0 || width > 4096 || height > 4096)
        return 0;

    vita2d_texture *texture = vita2d_create_empty_texture_format(
        width, height, SCE_GXM_TEXTURE_FORMAT_A8R8G8B8);
    if (!texture)
        return 0;
#if defined(VITA_CLEAR_TEXTURE_OWNERS) && VITA_CLEAR_TEXTURE_OWNERS
    /* vita2d_create_empty_texture_format leaves the render-target and depth
     * ownership fields uninitialised; clear them so a later free cannot act
     * on recycled heap values. */
    texture->gxm_rtgt = NULL;
    texture->depth_UID = 0;
#endif

    size_t row_bytes = (size_t)width * 4;
    size_t pitch = vita2d_texture_get_stride(texture);
    uint8_t *dst = vita2d_texture_get_datap(texture);
    if (pitch == row_bytes) {
        memcpy(dst, bgra, row_bytes * (size_t)height);
    } else {
        for (uint32_t y = 0; y < height; ++y)
            memcpy(dst + y * pitch, bgra + y * row_bytes, row_bytes);
    }

    sprite->texture = texture;
    return 1;
}

static int upload_mips(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height,
                       uint32_t source_width, uint32_t source_height)
{
    size_t bytes;
    unsigned levels = vita_mip_layout(width, height, &bytes);
    if (!bgra || !levels)
        return 0;

    vita_sprite_destroy(sprite);
    vita2d_texture *texture = calloc(1, sizeof(*texture));
    if (!texture)
        return 0;

    const size_t mapped_size = (bytes + 4095u) & ~4095u;
    /* Match vita2d's data_UID ownership. vita2d_free_texture unmaps and
     * frees the memblock once the renderer has finished with it. */
    SceUID uid = sceKernelAllocMemBlock("OpenRecetMeshTexture",
                                       SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW,
                                       mapped_size, NULL);
    if (uid >= 0) {
        void *data = NULL;
        if (sceKernelGetMemBlockBase(uid, &data) >= 0 &&
            sceGxmMapMemory(data, mapped_size, SCE_GXM_MEMORY_ATTRIB_READ) >= 0) {
            memset(data, 0, mapped_size);
            vita_mip_pack(data, bgra, width, height, levels, source_width, source_height);
            if (sceGxmTextureInitSwizzled(&texture->gxm_tex, data,
                    SCE_GXM_TEXTURE_FORMAT_A8R8G8B8, width, height, levels) >= 0) {
                texture->data_UID = uid;
                sprite->texture = texture;
                return 1;
            }
            sceGxmUnmapMemory(data);
        }
        sceKernelFreeMemBlock(uid);
    }
    free(texture);
    return 0;
}

#if defined(VITA_FILL_CUT) && VITA_FILL_CUT && (!defined(VITA_FILL_CUT_D) || VITA_FILL_CUT_D)
/* Single-level swizzled storage for power-of-two unmipped world textures.
 * The pixels are packed with the same vita_mip_index Morton order used by
 * the mipped path, but with exactly one level: the descriptor reports
 * one mip level, so per-draw samplers keep the baseline "no mips" filtering
 * and only the texel storage layout changes.  Non-power-of-two input, or
 * any allocation/GXM failure, falls back to the exact baseline linear
 * vita_sprite_create(). */
int vita_sprite_create_swizzled(vita_sprite *sprite, const uint8_t *bgra,
                                uint32_t width, uint32_t height)
{
    size_t full_bytes;
    unsigned full_levels = vita_mip_layout(width, height, &full_bytes);
    if (!bgra || !full_levels || width == 0 || height == 0 ||
        width > 4096 || height > 4096)
        return vita_sprite_create(sprite, bgra, width, height);

    const size_t bytes = (size_t)width * (size_t)height * 4u;
    const size_t mapped_size = (bytes + 4095u) & ~4095u;
    vita_sprite_destroy(sprite);
    vita2d_texture *texture = calloc(1, sizeof(*texture));
    if (!texture)
        return 0;

    SceUID uid = sceKernelAllocMemBlock("OpenRecetSpriteSwizzled",
                                       SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW,
                                       mapped_size, NULL);
    if (uid >= 0) {
        void *data = NULL;
        if (sceKernelGetMemBlockBase(uid, &data) >= 0 &&
            sceGxmMapMemory(data, mapped_size, SCE_GXM_MEMORY_ATTRIB_READ) >= 0) {
            memset(data, 0, mapped_size);
            vita_mip_pack(data, bgra, width, height, 1u, width, height);
            if (sceGxmTextureInitSwizzled(&texture->gxm_tex, data,
                    SCE_GXM_TEXTURE_FORMAT_A8R8G8B8, width, height, 1u) >= 0) {
                texture->data_UID = uid;
                sprite->texture = texture;
                return 1;
            }
            sceGxmUnmapMemory(data);
        }
        sceKernelFreeMemBlock(uid);
    }
    free(texture);
    return vita_sprite_create(sprite, bgra, width, height);
}
#endif

int vita_sprite_create_mipped(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height)
{
    return upload_mips(sprite,bgra,width,height,width,height) ||
           vita_sprite_create(sprite,bgra,width,height);
}

/* Vita3K limits uploaded levels to bit_width(min(width,height)).
 * For repeat materials, tile the short axis and compensate its UVs.
 * Keep the original dimensions on allocation failure. */
int vita_sprite_create_wrapped(vita_sprite *sprite, const uint8_t *bgra, uint32_t width, uint32_t height)
{
    uint32_t side = width > height ? width : height;
    size_t bytes;
    if (width != height && side <= 512 && vita_mip_layout(width,height,&bytes) &&
        upload_mips(sprite,bgra,side,side,width,height)) return 1;
    return vita_sprite_create_mipped(sprite,bgra,width,height);
}

int vita_sprite_load(vita_sprite *sprite, const void *data, size_t size)
{
    sprite_image image = {0};
    if (!sprite_image_decode(data, size, &image)) {
        vita_sprite_destroy(sprite);
        return 0;
    }

    int loaded = vita_sprite_create(sprite, image.pixels, image.width, image.height);
    free(image.pixels);
    return loaded;
}

void vita_sprite_draw(const vita_sprite *sprite, float x, float y, float x_scale, float y_scale)
{
    if (sprite->texture)
        vita2d_draw_texture_scale(sprite->texture, x, y, x_scale, y_scale);
}
#endif
