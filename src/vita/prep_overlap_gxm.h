/*
 * prep_overlap_gxm.h — production GXM command recorder / replay and
 * alternating owner banks for VITA_PREP_OVERLAP.
 *
 * Included by room.c before near_clip.h so the inline near_submit/near_draw
 * helpers in this translation unit route through the recorder while a prep
 * pass is active.  Outside recording every wrapper forwards directly to the
 * real libvita2d/GXM entry point.
 *
 * Without VITA_PREP_OVERLAP this header expands to nothing.
 */
#ifndef OPENRECET_PREP_OVERLAP_GXM_H
#define OPENRECET_PREP_OVERLAP_GXM_H

#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP

#include <vita2d.h>
#include "prep_overlap.h"

void prep_overlap_gxm_set_active(prep_overlap *o);
void prep_overlap_gxm_finish(void);

/* Maximum default-uniform reservations recorded in one prep pass.  House
 * pass 0 needs at most a few dozen; Hall pass 0 adds many fast-opaque GPU
 * draws, so VITA_HALL_PREP raises the bound (512 * 8 = 4 KiB static replay
 * state, not a heap/bank allocation).  Exceeding the bound safely fails the
 * prepared frame and falls back to the stock live path. */
#ifndef PREP_MAX_UNIFORM_SLOTS
#if defined(VITA_HALL_PREP) && VITA_HALL_PREP
#define PREP_MAX_UNIFORM_SLOTS 512u
#else
#define PREP_MAX_UNIFORM_SLOTS 64u
#endif
#endif

/* Choose and reset the owner bank for this frame.  With the frame pipeline
 * it is a bank whose last frame is proven complete (o->bank is updated), so
 * no wait is needed; -1 when there is none.  Does NOT call surface_reset():
 * that helper hazard-fences the pending previous frame. */
int prep_overlap_bank_begin(prep_overlap *o);
unsigned prep_overlap_bank_bytes(void);
unsigned prep_overlap_bank_pages(void);

int prep_overlap_gxm_recording(void);
void prep_overlap_gxm_record_begin(prep_overlap *o, int pass);
void prep_overlap_gxm_record_end(prep_overlap *o);

/* Allocation hooks used by room.c while recording.  Outside recording they
 * delegate to the stock surface_pool / libvita2d transient pool. */
void *prep_overlap_surface_buffer(unsigned bytes);
void *prep_overlap_pool_memalign(unsigned size, unsigned alignment);

/* While recording, return the unused tail of the most recent allocation in
 * the active owner bank (same top-only safety as surface_trim_tail).  The
 * kept prefix remains allocated in the bank for its full GPU lifetime.
 * Returns bytes released, or 0 outside recording / when not at the top. */
unsigned prep_overlap_trim_tail(void *block, unsigned old_bytes,
                                unsigned keep_bytes);

#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE
/* Within one preparation (recording pass, owner bank) return the prep-bank
 * copy of `count` elements (`bytes` total) already copied from `source`, or
 * allocate a fresh prep-bank copy and memcpy it.  Keyed on source pointer,
 * count, bytes, prep_seq, owner bank and the caller's cache epoch; returns
 * NULL outside recording or on allocation failure (caller falls back). */
void *prep_overlap_share_stream(const void *source, unsigned count,
                                unsigned bytes, unsigned epoch);
#endif

/* Replay one recorded pass through the real GXM calls.  Returns 0 when the
 * complete stream executed, -1 on the first failed call (same stop point as
 * the stock draw path). */
int prep_overlap_gxm_replay(prep_overlap *o, int pass, SceGxmContext *ctx);

/* GXM wrappers (real when not recording, recorded when recording). */
int prep_overlap_gxm_set_fragment_texture(SceGxmContext *ctx, unsigned int index,
                                          const SceGxmTexture *texture);
void prep_overlap_gxm_set_vertex_program(SceGxmContext *ctx,
                                         const SceGxmVertexProgram *program);
void prep_overlap_gxm_set_fragment_program(SceGxmContext *ctx,
                                           const SceGxmFragmentProgram *program);
void prep_overlap_gxm_set_cull_mode(SceGxmContext *ctx, SceGxmCullMode mode);
int prep_overlap_gxm_reserve_vertex_uniform(SceGxmContext *ctx, void **buffer);
int prep_overlap_gxm_reserve_fragment_uniform(SceGxmContext *ctx, void **buffer);
int prep_overlap_gxm_set_uniform_data(void *buffer,
                                      const SceGxmProgramParameter *parameter,
                                      unsigned int component_offset,
                                      unsigned int component_count,
                                      const float *source);
int prep_overlap_gxm_set_vertex_stream(SceGxmContext *ctx, unsigned int index,
                                       const void *data);
int prep_overlap_gxm_draw(SceGxmContext *ctx, SceGxmPrimitiveType primitive,
                          SceGxmIndexFormat format, const void *indices,
                          unsigned int count);

#ifndef PREP_OVERLAP_GXM_IMPL
#define sceGxmSetFragmentTexture prep_overlap_gxm_set_fragment_texture
#define sceGxmSetVertexProgram prep_overlap_gxm_set_vertex_program
#define sceGxmSetFragmentProgram prep_overlap_gxm_set_fragment_program
#define sceGxmSetCullMode prep_overlap_gxm_set_cull_mode
#define sceGxmReserveVertexDefaultUniformBuffer prep_overlap_gxm_reserve_vertex_uniform
#define sceGxmReserveFragmentDefaultUniformBuffer prep_overlap_gxm_reserve_fragment_uniform
#define sceGxmSetUniformDataF prep_overlap_gxm_set_uniform_data
#define sceGxmSetVertexStream prep_overlap_gxm_set_vertex_stream
#define sceGxmDraw prep_overlap_gxm_draw
#define vita2d_pool_memalign prep_overlap_pool_memalign
#endif

#endif /* VITA_PREP_OVERLAP */

#endif /* OPENRECET_PREP_OVERLAP_GXM_H */
