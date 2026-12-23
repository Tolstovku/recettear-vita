#include "attract.h"
#include "movie_ring.h"
#include "effects.h"
#include "storage.h"
#include <psp2/kernel/processmgr.h>
#include <vita2d.h>
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif

static movie_stream frames;
static movie_ring ring;
static vita2d_texture *image;
static uint64_t start_us;

int attract_active(void) { return image!=NULL; }

void attract_stop(void)
{
    if (image) {
        movie_ring_close(&ring);          /* its workers read `frames` */
        vita_music_stop();
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        if (frame_pipeline_is_active()) {
            /* Frame-tagged retire: free only after every frame that could
             * still sample the movie texture has completed. */
            (void)frame_pipeline_retire_texture(image);
            image = NULL;
            stream_close(&frames);
            return;
        }
#endif
#if LATE_PRESENT_ENABLED
        /* Previous deferred frame may still sample the movie texture. */
        late_present_hazard_fence();
#endif
        vita2d_free_texture(image);
        image=NULL;
    }
    stream_close(&frames);
}

/* the first picture; all others come from the workers */
static int decode_first(void)
{
    return stream_frame(&frames,0,vita2d_texture_get_datap(image),
                        vita2d_texture_get_stride(image));
}

int attract_start(const char *name, int32_t volume)
{
    if (!name || strcmp(name,"recet_op.wmv") ||
        !stream_open(&frames,storage_open_loose("recet_op.vjm"))) return 0;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_fallback();
#endif
    image=vita2d_create_empty_texture(640,480);
#if defined(VITA_CLEAR_TEXTURE_OWNERS) && VITA_CLEAR_TEXTURE_OWNERS
    if (image) {
        /* Non-render-target movie texture: clear uninitialised ownership
         * fields so the failure path / stop cannot act on stale heap values. */
        image->gxm_rtgt = NULL;
        image->depth_UID = 0;
    }
#endif
    if (!image || !decode_first() || !movie_ring_open(&ring,&frames)) {
        if (image) vita2d_free_texture(image);
        image=NULL;
        stream_close(&frames);
        return 0;
    }
    vita2d_texture_set_filters(image,SCE_GXM_TEXTURE_FILTER_LINEAR,SCE_GXM_TEXTURE_FILTER_LINEAR);
    vita_music_stop();
    if (vita_music_play(storage_open_loose("recet_op.wav"),false))
        vita_music_gain(volume);
    start_us=sceKernelGetProcessTimeWide();
    return 1;
}

int attract_update(int32_t volume)
{
    vita_music_gain(volume);
#if LATE_PRESENT_ENABLED
    /* movie_ring_update() overwrites existing movie texture pixels; fence the pending
     * previous frame before the first write this simulation iteration. */
    if (image) late_present_hazard_fence();
#endif
    return movie_ring_update(&ring,sceKernelGetProcessTimeWide()-start_us,
                             vita2d_texture_get_datap(image),vita2d_texture_get_stride(image));
}

void attract_draw(void)
{
    vita2d_set_blend_mode_add(0);
    vita2d_draw_texture_scale(image,117,0,726.f/640,544.f/480);
}
