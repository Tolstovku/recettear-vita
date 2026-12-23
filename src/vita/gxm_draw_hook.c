/*
 * gxm_draw_hook.c — sole __wrap_sceGxmDraw definition.
 *
 * Every direct GXM draw (port room.c/effects/model draws and libvita2d
 * archive internal draws) reaches the wrapper through GNU ld --wrap.  The
 * pending quad batch is flushed before the real draw, so baseline GPU order
 * A,S,B is preserved instead of submitting S,A,B.
 */
#include "gxm_draw_hook.h"
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
#include "blend_batch.h"
#endif

#include <vita2d.h>

#if VITA_QUAD_BATCH
void vita_quad_batch_pre_draw(void);
#endif

void vita_gxm_pre_draw(void)
{
#if defined(VITA_BLEND_BATCH) && VITA_BLEND_BATCH
    vita_blend_batch_flush();
#endif
#if VITA_QUAD_BATCH
    vita_quad_batch_pre_draw();
#endif
}

/* CMake adds this file and the --wrap link flags with VITA_QUAD_BATCH. */
int __real_sceGxmDraw(SceGxmContext *context,
                      SceGxmPrimitiveType primType,
                      SceGxmIndexFormat indexType,
                      const void *indexData,
                      unsigned int indexCount);

int __wrap_sceGxmDraw(SceGxmContext *context,
                      SceGxmPrimitiveType primType,
                      SceGxmIndexFormat indexType,
                      const void *indexData,
                      unsigned int indexCount)
{
    int rc;
    /* Barrier first: a pending UI batch must be emitted before this draw. */
    vita_gxm_pre_draw();
    rc = __real_sceGxmDraw(context, primType, indexType, indexData, indexCount);
    return rc;
}

/* State changes from outside would replace the bindings of a waiting batch,
 * so they flush it first. */
#if VITA_QUAD_BATCH

int __real_sceGxmSetVertexProgram(SceGxmContext *c, const SceGxmVertexProgram *p);
void __wrap_sceGxmSetVertexProgram(SceGxmContext *c, const SceGxmVertexProgram *p)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetVertexProgram(c, p);
}

int __real_sceGxmSetFragmentProgram(SceGxmContext *c, const SceGxmFragmentProgram *p);
void __wrap_sceGxmSetFragmentProgram(SceGxmContext *c, const SceGxmFragmentProgram *p)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetFragmentProgram(c, p);
}

int __real_sceGxmSetVertexStream(SceGxmContext *c, unsigned idx, const void *data);
int __wrap_sceGxmSetVertexStream(SceGxmContext *c, unsigned idx, const void *data)
{
    vita_gxm_pre_draw();
    return __real_sceGxmSetVertexStream(c, idx, data);
}

int __real_sceGxmSetFragmentTexture(SceGxmContext *c, unsigned idx, const SceGxmTexture *t);
int __wrap_sceGxmSetFragmentTexture(SceGxmContext *c, unsigned idx, const SceGxmTexture *t)
{
    vita_gxm_pre_draw();
    return __real_sceGxmSetFragmentTexture(c, idx, t);
}

int __real_sceGxmSetCullMode(SceGxmContext *c, SceGxmCullMode m);
void __wrap_sceGxmSetCullMode(SceGxmContext *c, SceGxmCullMode m)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetCullMode(c, m);
}

int __real_sceGxmSetFrontDepthFunc(SceGxmContext *c, SceGxmDepthFunc f);
void __wrap_sceGxmSetFrontDepthFunc(SceGxmContext *c, SceGxmDepthFunc f)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetFrontDepthFunc(c, f);
}

int __real_sceGxmSetBackDepthFunc(SceGxmContext *c, SceGxmDepthFunc f);
void __wrap_sceGxmSetBackDepthFunc(SceGxmContext *c, SceGxmDepthFunc f)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetBackDepthFunc(c, f);
}

int __real_sceGxmSetFrontDepthWriteEnable(SceGxmContext *c, SceGxmDepthWriteMode m);
void __wrap_sceGxmSetFrontDepthWriteEnable(SceGxmContext *c, SceGxmDepthWriteMode m)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetFrontDepthWriteEnable(c, m);
}

int __real_sceGxmSetBackDepthWriteEnable(SceGxmContext *c, SceGxmDepthWriteMode m);
void __wrap_sceGxmSetBackDepthWriteEnable(SceGxmContext *c, SceGxmDepthWriteMode m)
{
    vita_gxm_pre_draw();
    __real_sceGxmSetBackDepthWriteEnable(c, m);
}

int __real_sceGxmSetUniformDataF(void *uniformBuffer,
                                 const SceGxmProgramParameter *parameter,
                                 unsigned componentOffset,
                                 unsigned componentCount,
                                 const float *sourceData);
int __wrap_sceGxmSetUniformDataF(void *uniformBuffer,
                                 const SceGxmProgramParameter *parameter,
                                 unsigned componentOffset,
                                 unsigned componentCount,
                                 const float *sourceData)
{
    vita_gxm_pre_draw();
    return __real_sceGxmSetUniformDataF(uniformBuffer, parameter, componentOffset,
                                        componentCount, sourceData);
}
#endif /* VITA_QUAD_BATCH */
