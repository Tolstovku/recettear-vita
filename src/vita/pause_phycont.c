/* pause_phycont.c: see pause_phycont.h. */
#include "pause_phycont.h"

#include <stdlib.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>

/* Blocks of this memory type come in whole MiB.  The pause pictures are exactly
 * 2 MiB (1024x512) and 1 MiB (512x512), so a block for each wastes nothing and
 * needs no owner of its own. */
#define PAUSE_PHYCONT_STEP (1024u * 1024u)

static int made;

int pause_phycont_made(void) { return made; }

vita2d_texture *pause_phycont_texture(uint32_t width, uint32_t height)
{
    if (!width || !height || width > 4096u || height > 4096u) return NULL;
    const uint32_t bytes = ((width + 7u) & ~7u) * 4u * height;
    const uint32_t size = (bytes + PAUSE_PHYCONT_STEP - 1u) & ~(PAUSE_PHYCONT_STEP - 1u);
    /* zeroed: no palette, render target or depth block to release later */
    vita2d_texture *tex = calloc(1, sizeof *tex);
    if (!tex) return NULL;
    SceUID uid = sceKernelAllocMemBlock("OpenRecetPause",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, size, NULL);
    if (uid >= 0) {
        void *data = NULL;
        if (sceKernelGetMemBlockBase(uid, &data) >= 0 && data &&
            sceGxmMapMemory(data, size, SCE_GXM_MEMORY_ATTRIB_READ) >= 0) {
            /* mip count 0, as libvita2d passes it */
            if (sceGxmTextureInitLinear(&tex->gxm_tex, data,
                    SCE_GXM_TEXTURE_FORMAT_A8R8G8B8, width, height, 0) >= 0) {
                tex->data_UID = uid;
                ++made;
                return tex;
            }
            sceGxmUnmapMemory(data);
        }
        sceKernelFreeMemBlock(uid);
    }
    free(tex);
    return NULL;
}
