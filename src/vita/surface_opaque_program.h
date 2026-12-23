#pragma once
/* VITA_OPAQUE_HSR: optional no-discard, no-blend fragment program
 * (surface_opaque_f in surface_opaque_gxp.h).  Included only by quad.c when
 * VITA_OPAQUE_HSR is ON.
 *
 * Any setup failure leaves surface_opaque_fp NULL and all draws keep the
 * stock surface_fp[blend] programs.  It is patched against surface_v exactly
 * like surface_fp and shares the same fragment outputs/varyings, so the
 * surface_wvp_v GPU-transform path binds this same pointer (room.c
 * draw_surface_gpu). */
#include "surface_opaque_gxp.h"

SceGxmFragmentProgram *surface_opaque_fp;
static SceGxmShaderPatcherId surface_opaque_fi;
static int surface_registered_opaque;

static inline void surface_opaque_release(SceGxmShaderPatcher *patch)
{
    if (surface_opaque_fp)
        sceGxmShaderPatcherReleaseFragmentProgram(patch,surface_opaque_fp);
    if (surface_registered_opaque)
        sceGxmShaderPatcherUnregisterProgram(patch,surface_opaque_fi);
    surface_opaque_fp=NULL;
    surface_opaque_fi=NULL;
    surface_registered_opaque=0;
}

static inline int surface_opaque_setup(SceGxmShaderPatcher *patch,
                                       const SceGxmProgram *v)
{
    const SceGxmProgram *f=(const void*)surface_opaque_f;
    surface_opaque_fp=NULL;
    surface_opaque_fi=NULL;
    surface_registered_opaque=0;
    if (sceGxmProgramCheck(f)<0 || sceGxmProgramIsDiscardUsed(f)) return -1;
    if (sceGxmShaderPatcherRegisterProgram(patch,f,&surface_opaque_fi)<0)
        return -1;
    surface_registered_opaque=1;
    if (sceGxmShaderPatcherCreateFragmentProgram(patch,surface_opaque_fi,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,
            NULL,v,&surface_opaque_fp)<0 || !surface_opaque_fp) {
        surface_opaque_fp=NULL;
        sceGxmShaderPatcherUnregisterProgram(patch,surface_opaque_fi);
        surface_opaque_fi=NULL;
        surface_registered_opaque=0;
        return -1;
    }
    return 0;
}
