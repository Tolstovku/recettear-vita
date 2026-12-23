#pragma once
#include "surface_gxp.h"
#include "surface_effect.h"

SceGxmVertexProgram *surface_vp;
SceGxmFragmentProgram *surface_fp[SURFACE_PROGRAMS];
static SceGxmShaderPatcherId surface_vi,surface_fi;
static int surface_registered_v, surface_registered_f;

static inline void surface_release(void)
{
    SceGxmShaderPatcher *patch=vita2d_get_shader_patcher();
    for (int i=0;i<SURFACE_PROGRAMS;++i) {
        if (surface_fp[i]) sceGxmShaderPatcherReleaseFragmentProgram(patch,surface_fp[i]);
        surface_fp[i]=NULL;
    }
    if (surface_vp) sceGxmShaderPatcherReleaseVertexProgram(patch,surface_vp);
    if (surface_registered_f) sceGxmShaderPatcherUnregisterProgram(patch,surface_fi);
    if (surface_registered_v) sceGxmShaderPatcherUnregisterProgram(patch,surface_vi);
    surface_vp=NULL;
    surface_registered_v=surface_registered_f=0;
}

static inline int surface_setup(void)
{
#define CHECK(call) do { if((call)<0) return __LINE__; } while(0)
    const SceGxmProgram *v=(const void*)surface_v,*f=(const void*)surface_f;
    SceGxmShaderPatcher *patch=vita2d_get_shader_patcher();

    CHECK(sceGxmProgramCheck(v));
    CHECK(sceGxmProgramCheck(f));
    CHECK(sceGxmShaderPatcherRegisterProgram(patch,v,&surface_vi));
    surface_registered_v=1;
    CHECK(sceGxmShaderPatcherRegisterProgram(patch,f,&surface_fi));
    surface_registered_f=1;
    SceGxmVertexAttribute attr[5]={0};
    for(int i=0;i<5;i++) {
        attr[i].offset=16*i;
        attr[i].regIndex=4*i;
        attr[i].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
        attr[i].componentCount=4;
    }
    SceGxmVertexStream stream={.stride=sizeof(surface_vertex),.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    CHECK(sceGxmShaderPatcherCreateVertexProgram(patch,surface_vi,attr,5,&stream,1,&surface_vp));
    SceGxmBlendInfo blend={.colorFunc=SCE_GXM_BLEND_FUNC_ADD,.alphaFunc=SCE_GXM_BLEND_FUNC_ADD,
        .colorSrc=SCE_GXM_BLEND_FACTOR_SRC_ALPHA,.colorDst=SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaSrc=SCE_GXM_BLEND_FACTOR_ONE,.alphaDst=SCE_GXM_BLEND_FACTOR_ZERO,.colorMask=SCE_GXM_COLOR_MASK_ALL};
    static const SceGxmBlendFactor factors[SURFACE_PROGRAMS][2]={
        [SURFACE_OVER]={SCE_GXM_BLEND_FACTOR_SRC_ALPHA,SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
        [SURFACE_ALPHA_ADD]={SCE_GXM_BLEND_FACTOR_SRC_ALPHA,SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_ADD]={SCE_GXM_BLEND_FACTOR_ONE,SCE_GXM_BLEND_FACTOR_ONE},
        [SURFACE_MULTIPLY]={SCE_GXM_BLEND_FACTOR_ZERO,SCE_GXM_BLEND_FACTOR_SRC_COLOR},
        [SURFACE_INVERSE]={SCE_GXM_BLEND_FACTOR_ZERO,SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_INVERSE]={SCE_GXM_BLEND_FACTOR_SRC_ALPHA,SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        [SURFACE_ALPHA_MASK]={SCE_GXM_BLEND_FACTOR_ZERO,SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA}
    };
    for (int i=0;i<SURFACE_PROGRAMS;++i) {
        blend.colorSrc=factors[i][0];
        blend.colorDst=factors[i][1];
        CHECK(sceGxmShaderPatcherCreateFragmentProgram(patch,surface_fi,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE,&blend,v,&surface_fp[i]));
    }
#undef CHECK
    return 0;
}

#if defined(VITA_GPU_TRANSFORM) || defined(VITA_FAST_OPAQUE)
/* Clip position and fog on the GPU (surface_gpu.h). Optional: if any
 * step fails, surface_wvp_vp stays NULL and every draw keeps the CPU path.
 * Kept below surface_setup (its CHECK returns __LINE__) and called from
 * quad.c, so the default image is unchanged. surface_wvp_v writes the same
 * outputs as surface_v (identical vertex output records in the Sony GXPs),
 * so surface_fp[] serves both. */
#include "surface_wvp_gxp.h"
SceGxmVertexProgram *surface_wvp_vp;
const SceGxmProgramParameter *surface_wvp_param[3];   /* wvp, fog_params, fog_color */
static SceGxmShaderPatcherId surface_wvp_vi;
static int surface_registered_wvp;

static inline void surface_wvp_release(SceGxmShaderPatcher *patch)
{
    if (surface_wvp_vp) sceGxmShaderPatcherReleaseVertexProgram(patch,surface_wvp_vp);
    if (surface_registered_wvp) sceGxmShaderPatcherUnregisterProgram(patch,surface_wvp_vi);
    surface_wvp_vp=NULL;
    surface_registered_wvp=0;
}

static inline int surface_wvp_setup(SceGxmShaderPatcher *patch)
{
    const SceGxmProgram *p=(const void*)surface_wvp_v;
    if (sceGxmProgramCheck(p)<0) return -1;
    static const struct { const char *name; unsigned short stream, offset; unsigned char count; } in[4]={
        {"position",0,0,3},{"uv",0,12,2},{"scale",1,0,4},{"offset",1,16,4}};
    SceGxmVertexAttribute attr[4]={0};
    for (int i=0;i<4;i++) {
        const SceGxmProgramParameter *param=sceGxmProgramFindParameterByName(p,in[i].name);
        if (!param || sceGxmProgramParameterGetCategory(param)!=SCE_GXM_PARAMETER_CATEGORY_ATTRIBUTE) return -1;
        attr[i].streamIndex=in[i].stream;
        attr[i].offset=in[i].offset;
        attr[i].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
        attr[i].componentCount=in[i].count;
        attr[i].regIndex=sceGxmProgramParameterGetResourceIndex(param);
    }
    static const char *uniforms[3]={"wvp","fog_params","fog_color"};
    static const unsigned at[3]={0,16,20};   /* surface_gpu.h SURFACE_GPU_* */
    for (int i=0;i<3;i++) {
        const SceGxmProgramParameter *param=sceGxmProgramFindParameterByName(p,uniforms[i]);
        if (!param || sceGxmProgramParameterGetCategory(param)!=SCE_GXM_PARAMETER_CATEGORY_UNIFORM ||
            sceGxmProgramParameterGetResourceIndex(param)!=at[i]) return -1;
        surface_wvp_param[i]=param;
    }
    SceGxmVertexStream streams[2]={{.stride=20,.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT},
                                   {.stride=32,.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT}};
    if (sceGxmShaderPatcherRegisterProgram(patch,p,&surface_wvp_vi)<0) return -1;
    surface_registered_wvp=1;
    if (sceGxmShaderPatcherCreateVertexProgram(patch,surface_wvp_vi,attr,4,streams,2,&surface_wvp_vp)<0) {
        surface_wvp_vp=NULL;
        return -1;
    }
    return 0;
}
#endif
