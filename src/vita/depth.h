#pragma once
#include <vita2d.h>
#include "d3d_states.h"

/* One GXM context is shared by the local device wrappers. Preserve the
 * requested write bit while testing is off. ALWAYS alone still writes. */
typedef struct { int test, write; } vita_depth_state;
extern vita_depth_state vita_depth;

static inline void vita_depth_set(int test, int write)
{
    vita_depth=(vita_depth_state){!!test,!!write};
    SceGxmContext *ctx=vita2d_get_context();
    SceGxmDepthFunc f=test ? SCE_GXM_DEPTH_FUNC_LESS_EQUAL : SCE_GXM_DEPTH_FUNC_ALWAYS;
    SceGxmDepthWriteMode m=test && write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
    sceGxmSetFrontDepthFunc(ctx,f);
    sceGxmSetBackDepthFunc(ctx,f);
    sceGxmSetFrontDepthWriteEnable(ctx,m);
    sceGxmSetBackDepthWriteEnable(ctx,m);
}

static inline int vita_depth_change(int state,int value)
{
    if (state==D3DRS_ZENABLE) vita_depth_set(value,vita_depth.write);
    else if (state==D3DRS_ZWRITEENABLE) vita_depth_set(vita_depth.test,value);
    else return 0;
    return 1;
}
