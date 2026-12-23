#include "gxm_guard.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#include "blend_batch.h"
#endif
#if VITA_QUAD_BATCH
#include "gxm_draw_hook.h"
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vert_jobs.h"
#endif

#include <psp2/gxm.h>
#include <string.h>

int __real_sceGxmBeginScene(SceGxmContext *context, unsigned int flags,
                            const SceGxmRenderTarget *renderTarget,
                            const SceGxmValidRegion *validRegion,
                            SceGxmSyncObject *vertexSyncObject,
                            SceGxmSyncObject *fragmentSyncObject,
                            const SceGxmColorSurface *colorSurface,
                            const SceGxmDepthStencilSurface *depthStencil);
int __real_sceGxmEndScene(SceGxmContext *context,
                          const SceGxmNotification *vertexNotification,
                          const SceGxmNotification *fragmentNotification);
int __real_sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext *context, void **uniformBuffer);
int __real_sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext *context, void **uniformBuffer);

/* Only reached after a failed reservation. Its contents are never read
 * by the GPU: a draw after a failed reservation is itself rejected. */
static uint32_t scratch[GXM_GUARD_SCRATCH_BYTES / 4] __attribute__((aligned(16)));
static gxm_guard_report report;

static int record(int call, int result)
{
    if (result < 0) {
        if (!report.failures[call]++) report.first_error[call] = result;
        report.last_error[call] = result;
    }
    return result;
}

unsigned gxm_guard_take(gxm_guard_report *out)
{
    unsigned total = 0;
    for (int i = 0; i < GXM_GUARD_CALLS; i++) total += report.failures[i];
    if (out) *out = report;
    memset(&report, 0, sizeof report);
    return total;
}

int __wrap_sceGxmBeginScene(SceGxmContext *context, unsigned int flags,
                            const SceGxmRenderTarget *renderTarget,
                            const SceGxmValidRegion *validRegion,
                            SceGxmSyncObject *vertexSyncObject,
                            SceGxmSyncObject *fragmentSyncObject,
                            const SceGxmColorSurface *colorSurface,
                            const SceGxmDepthStencilSurface *depthStencil)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_note_begin_scene();
#endif
    int __rc_result = record(GXM_GUARD_BEGIN_SCENE,
        __real_sceGxmBeginScene(context, flags, renderTarget, validRegion, vertexSyncObject,
                                fragmentSyncObject, colorSurface, depthStencil));
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_note_begin_scene_result(__rc_result);
#endif
    return __rc_result;
}

int __wrap_sceGxmEndScene(SceGxmContext *context,
                          const SceGxmNotification *vertexNotification,
                          const SceGxmNotification *fragmentNotification)
{
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    vert_jobs_join();
#endif
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    SceGxmNotification pipeline_fragment;
    if (frame_pipeline_end_scene_notification(&pipeline_fragment)) {
        fragmentNotification = &pipeline_fragment;
    }
#endif
    int __rc_result = record(GXM_GUARD_END_SCENE,
        __real_sceGxmEndScene(context, vertexNotification, fragmentNotification));
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_note_end_scene_result(__rc_result);
#endif
    return __rc_result;
}

static int reserve(int call, int result, void **uniformBuffer)
{
    if (result < 0 && uniformBuffer) *uniformBuffer = scratch;
    return record(call, result);
}

int __wrap_sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext *context, void **uniformBuffer)
{
#if VITA_QUAD_BATCH
    /* A pending UI batch must not consume this draw's default uniform reservation. */
    vita_gxm_pre_draw();
#endif
    int __rc_result = reserve(GXM_GUARD_RESERVE_VERTEX,
        __real_sceGxmReserveVertexDefaultUniformBuffer(context, uniformBuffer), uniformBuffer);
    return __rc_result;
}

int __wrap_sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext *context, void **uniformBuffer)
{
#if VITA_QUAD_BATCH
    /* A pending UI batch must not consume this draw's default uniform reservation. */
    vita_gxm_pre_draw();
#endif
    int __rc_result = reserve(GXM_GUARD_RESERVE_FRAGMENT,
        __real_sceGxmReserveFragmentDefaultUniformBuffer(context, uniformBuffer), uniformBuffer);
    return __rc_result;
}
