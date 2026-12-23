/* prep_overlap_gxm.c — production GXM recorder/replay + owner banks. */
#define PREP_OVERLAP_GXM_IMPL 1
#include "prep_overlap_gxm.h"
#include "surface_pool.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif

#include <string.h>

#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
extern surface_pool *frame_pipeline_surfaces_active;
#define surfaces (*frame_pipeline_surfaces_active)
#else
extern surface_pool surfaces;
#endif

static prep_overlap *g_ov;
static int g_recording;
static int g_record_pass;
static unsigned g_uniform_next;
static surface_pool g_banks[2];
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
/* Last frame whose recorded stream lived in each alternating owner bank.
 * Two banks suffice: frame N's preparation uses the bank opposite frame
 * N-1's, and any older owner (<= N-2) was proven complete by
 * frame_pipeline_before_prep() before this callback runs. */
static uint32_t g_bank_last_frame[2];
#endif

#define PREP_TOKEN_BASE ((uintptr_t)0x100u)

#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE
#ifndef PREP_STREAM_SHARE_ENTRIES
#define PREP_STREAM_SHARE_ENTRIES 64u
#endif
typedef struct {
    const void *source;
    unsigned count, bytes;
    uint32_t prep_seq;
    int bank;
    unsigned epoch;
    void *stream;
} prep_share_entry;
static struct {
    prep_share_entry entry[PREP_STREAM_SHARE_ENTRIES];
    unsigned entries;
    uint32_t prep_seq;
    int bank;
    int active;
} g_stream_share;

static void prep_share_reset(prep_overlap *o)
{
    g_stream_share.entries = 0;
    g_stream_share.prep_seq = o ? o->prep_seq : 0;
    g_stream_share.bank = o ? (o->bank & 1) : 0;
    g_stream_share.active = o != NULL;
}
#endif

void prep_overlap_gxm_set_active(prep_overlap *o)
{
    g_ov = o;
    g_recording = 0;
}

int prep_overlap_gxm_recording(void)
{
    return g_recording;
}

void prep_overlap_gxm_record_begin(prep_overlap *o, int pass)
{
    g_ov = o;
    g_record_pass = pass;
    g_uniform_next = 0;
    g_recording = 1;
    if (o) o->recording = 1;
#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE
    /* A new preparation never shares a prior frame's or prior pass's bank
     * copies, even if the caller reuses the same prep_overlap object. */
    prep_share_reset(o);
#endif
}

void prep_overlap_gxm_record_end(prep_overlap *o)
{
    g_recording = 0;
    if (o) o->recording = 0;
}

int prep_overlap_bank_begin(prep_overlap *o)
{
    if (!o || !o->initialized) return -1;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_surface_reset_allowed())
        return -1; /* never reset a prep bank while lifecycle is open/unknown */
#endif
    int bank = o->bank & 1;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    /* Guard against same-bank consecutive use (would imply the prior
     * frame's stream is still in flight).  32-bit wrap is harmless: the
     * guard only rejects the exact previous frame token. */
    if (frame_pipeline_is_active() && o->token != 0 &&
        g_bank_last_frame[bank] == o->token - 1u)
        return -1;
    g_bank_last_frame[bank] = o->token;
#endif
    surface_pool *pool = &g_banks[bank];
    /* No GPU hazard fence: the alternating owner bank was last read by the
     * frame two iterations ago whose completion is already recorded. */
    surface_clear_offsets(pool);
    return bank;
}

unsigned prep_overlap_bank_bytes(void)
{
    if (!g_ov) return 0;
    return g_banks[g_ov->bank & 1].bytes;
}

unsigned prep_overlap_bank_pages(void)
{
    if (!g_ov) return 0;
    return g_banks[g_ov->bank & 1].count;
}

static void *prep_bank_alloc(unsigned bytes, unsigned alignment)
{
    if (!g_ov || !bytes) return NULL;
    if (alignment <= 16u) alignment = 16u;
    unsigned extra = alignment > 16u ? alignment - 16u : 0u;
    surface_pool *pool = &g_banks[g_ov->bank & 1];
    void *raw = surface_alloc(pool, bytes + extra);
    if (!raw) {
        prep_overlap_fail(g_ov);
        return NULL;
    }
    uintptr_t p = ((uintptr_t)raw + (alignment - 1u)) & ~(uintptr_t)(alignment - 1u);
    return (void *)p;
}

void *prep_overlap_surface_buffer(unsigned bytes)
{
    if (g_recording && g_ov) return prep_bank_alloc(bytes, 16u);
    return surface_buffer(&surfaces, bytes);
}

void *prep_overlap_pool_memalign(unsigned size, unsigned alignment)
{
    if (g_recording && g_ov) return prep_bank_alloc(size, alignment);
    return vita2d_pool_memalign(size, alignment);
}

unsigned prep_overlap_trim_tail(void *block, unsigned old_bytes,
                                unsigned keep_bytes)
{
    if (!g_recording || !g_ov || !block) return 0u;
    surface_pool *pool = &g_banks[g_ov->bank & 1];
    return surface_trim_tail(pool, block, old_bytes, keep_bytes);
}

#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE
void *prep_overlap_share_stream(const void *source, unsigned count,
                                unsigned bytes, unsigned epoch)
{
    if (!g_recording || !g_ov || !source || !count || !bytes) return NULL;
    int bank = g_ov->bank & 1;
    if (!g_stream_share.active || g_stream_share.prep_seq != g_ov->prep_seq ||
        g_stream_share.bank != bank)
        prep_share_reset(g_ov);
    for (unsigned i = 0; i < g_stream_share.entries; ++i) {
        const prep_share_entry *e = &g_stream_share.entry[i];
        if (e->source == source && e->count == count && e->bytes == bytes &&
            e->prep_seq == g_ov->prep_seq && e->bank == bank &&
            e->epoch == epoch)
            return e->stream;
    }
    void *dst = prep_bank_alloc(bytes, 16u);
    if (!dst) return NULL;
    memcpy(dst, source, bytes);
    if (g_stream_share.entries < PREP_STREAM_SHARE_ENTRIES) {
        prep_share_entry *e = &g_stream_share.entry[g_stream_share.entries++];
        e->source = source;
        e->count = count;
        e->bytes = bytes;
        e->prep_seq = g_ov->prep_seq;
        e->bank = bank;
        e->epoch = epoch;
        e->stream = dst;
    }
    return dst;
}
#endif

static prep_cmd *record_cmd(int kind)
{
    if (!g_ov) return NULL;
    prep_cmd *c = prep_overlap_append(g_ov, g_record_pass, kind);
    if (!c) prep_overlap_fail(g_ov);
    return c;
}

int prep_overlap_gxm_set_fragment_texture(SceGxmContext *ctx, unsigned int index,
                                          const SceGxmTexture *texture)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_SET_FRAGMENT_TEXTURE);
        if (!c) return 0;
        c->i0 = (int32_t)index;
        if (texture) memcpy(c->tex, texture, PREP_TEXTURE_BYTES);
        return 0;
    }
    return sceGxmSetFragmentTexture(ctx, index, texture);
}

void prep_overlap_gxm_set_vertex_program(SceGxmContext *ctx,
                                         const SceGxmVertexProgram *program)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_SET_VERTEX_PROGRAM);
        if (c) c->p0 = program;
        return;
    }
    sceGxmSetVertexProgram(ctx, program);
}

void prep_overlap_gxm_set_fragment_program(SceGxmContext *ctx,
                                           const SceGxmFragmentProgram *program)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_SET_FRAGMENT_PROGRAM);
        if (c) c->p0 = program;
        return;
    }
    sceGxmSetFragmentProgram(ctx, program);
}

void prep_overlap_gxm_set_cull_mode(SceGxmContext *ctx, SceGxmCullMode mode)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_SET_CULL_MODE);
        if (c) c->i0 = (int32_t)mode;
        return;
    }
    sceGxmSetCullMode(ctx, mode);
}

static int record_reserve(int kind, void **buffer)
{
    if (!g_ov) return -1;
    unsigned slot = g_uniform_next++;
    if (slot >= PREP_MAX_UNIFORM_SLOTS) {
        prep_overlap_fail(g_ov);
        return -1;
    }
    prep_cmd *c = record_cmd(kind);
    if (!c) return -1;
    c->slot = (uint8_t)slot;
    c->i0 = (int32_t)slot;
    if (buffer) *buffer = (void *)(PREP_TOKEN_BASE + slot);
    return 0;
}

int prep_overlap_gxm_reserve_vertex_uniform(SceGxmContext *ctx, void **buffer)
{
    if (g_recording) return record_reserve(PREP_CMD_RESERVE_VERTEX_UNIFORM, buffer);
    return sceGxmReserveVertexDefaultUniformBuffer(ctx, buffer);
}

int prep_overlap_gxm_reserve_fragment_uniform(SceGxmContext *ctx, void **buffer)
{
    if (g_recording) return record_reserve(PREP_CMD_RESERVE_FRAGMENT_UNIFORM, buffer);
    return sceGxmReserveFragmentDefaultUniformBuffer(ctx, buffer);
}

int prep_overlap_gxm_set_uniform_data(void *buffer,
                                      const SceGxmProgramParameter *parameter,
                                      unsigned int component_offset,
                                      unsigned int component_count,
                                      const float *source)
{
    if (g_recording) {
        if (!g_ov) return -1;
        uintptr_t token = (uintptr_t)buffer;
        if (token < PREP_TOKEN_BASE || token >= PREP_TOKEN_BASE + PREP_MAX_UNIFORM_SLOTS ||
            component_count > PREP_UNIFORM_FLOATS || !source) {
            prep_overlap_fail(g_ov);
            return -1;
        }
        prep_cmd *c = record_cmd(PREP_CMD_SET_UNIFORM);
        if (!c) return -1;
        unsigned slot = (unsigned)(token - PREP_TOKEN_BASE);
        c->slot = (uint8_t)slot; /* low byte for diagnostics; replay uses i0 */
        c->i0 = (int32_t)slot;
        c->i1 = (int32_t)component_offset;
        c->i2 = (int32_t)component_count;
        c->p0 = parameter;
        memcpy(c->f, source, component_count * sizeof(float));
        return 0;
    }
    return sceGxmSetUniformDataF(buffer, parameter, component_offset,
                                 component_count, source);
}

int prep_overlap_gxm_set_vertex_stream(SceGxmContext *ctx, unsigned int index,
                                       const void *data)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_SET_VERTEX_STREAM);
        if (!c) return 0;
        c->stream = (uint8_t)index;
        c->i0 = (int32_t)index;
        c->p0 = data;
        return 0;
    }
    return sceGxmSetVertexStream(ctx, index, data);
}

int prep_overlap_gxm_draw(SceGxmContext *ctx, SceGxmPrimitiveType primitive,
                          SceGxmIndexFormat format, const void *indices,
                          unsigned int count)
{
    if (g_recording) {
        prep_cmd *c = record_cmd(PREP_CMD_DRAW);
        if (!c) return 0;
        c->i0 = (int32_t)primitive;
        c->i1 = (int32_t)format;
        c->i2 = (int32_t)count;
        c->p0 = indices;
        return 0;
    }
    return sceGxmDraw(ctx, primitive, format, indices, count);
}

int prep_overlap_gxm_replay(prep_overlap *o, int pass, SceGxmContext *ctx)
{
    if (!o || pass < 0 || pass >= PREP_PASS_COUNT || o->failed) return -1;
    const prep_stream *s = &o->pass[pass];
    if (s->overflow) return -1;
    static void *slots[PREP_MAX_UNIFORM_SLOTS];
    memset(slots, 0, sizeof slots);
    for (uint32_t i = 0; i < s->count; ++i) {
        const prep_cmd *c = &s->cmds[i];
        switch (c->kind) {
        case PREP_CMD_SET_FRAGMENT_TEXTURE:
            if (sceGxmSetFragmentTexture(ctx, (unsigned int)c->i0,
                    (const SceGxmTexture *)(const void *)c->tex) < 0)
                return -1;
            break;
        case PREP_CMD_SET_VERTEX_PROGRAM:
            sceGxmSetVertexProgram(ctx, (const SceGxmVertexProgram *)c->p0);
            break;
        case PREP_CMD_SET_FRAGMENT_PROGRAM:
            sceGxmSetFragmentProgram(ctx, (const SceGxmFragmentProgram *)c->p0);
            break;
        case PREP_CMD_SET_CULL_MODE:
            sceGxmSetCullMode(ctx, (SceGxmCullMode)c->i0);
            break;
        case PREP_CMD_RESERVE_VERTEX_UNIFORM:
            if (c->i0 < 0 || (unsigned)c->i0 >= PREP_MAX_UNIFORM_SLOTS ||
                sceGxmReserveVertexDefaultUniformBuffer(ctx, &slots[c->i0]) < 0)
                return -1;
            break;
        case PREP_CMD_RESERVE_FRAGMENT_UNIFORM:
            if (c->i0 < 0 || (unsigned)c->i0 >= PREP_MAX_UNIFORM_SLOTS ||
                sceGxmReserveFragmentDefaultUniformBuffer(ctx, &slots[c->i0]) < 0)
                return -1;
            break;
        case PREP_CMD_SET_UNIFORM:
            if (c->i0 < 0 || (unsigned)c->i0 >= PREP_MAX_UNIFORM_SLOTS || !slots[c->i0] ||
                c->i2 < 0 || c->i2 > (int32_t)PREP_UNIFORM_FLOATS ||
                sceGxmSetUniformDataF(slots[c->i0],
                    (const SceGxmProgramParameter *)c->p0,
                    (unsigned int)c->i1, (unsigned int)c->i2, c->f) < 0)
                return -1;
            break;
        case PREP_CMD_SET_VERTEX_STREAM:
            if (sceGxmSetVertexStream(ctx, (unsigned int)c->i0, c->p0) < 0)
                return -1;
            break;
        case PREP_CMD_DRAW:
            if (sceGxmDraw(ctx, (SceGxmPrimitiveType)c->i0,
                    (SceGxmIndexFormat)c->i1, c->p0,
                    (unsigned int)c->i2) < 0)
                return -1;
            break;
        default:
            return -1;
        }
    }
    return 0;
}

void prep_overlap_gxm_finish(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active() && !frame_pipeline_gpu_ops_allowed())
        return; /* retain GPU-mapped prep pages while lifecycle is unsafe */
#endif
#if defined(VITA_PREP_STREAM_SHARE) && VITA_PREP_STREAM_SHARE
    prep_share_reset(NULL);
#endif
    for (int b = 0; b < 2; ++b) {
        surface_pool *pool = &g_banks[b];
        while (pool->count) {
            surface_page *p = &pool->pages[--pool->count];
            sceGxmUnmapMemory(p->data);
            sceKernelFreeMemBlock(p->uid);
        }
        memset(pool, 0, sizeof *pool);
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        g_bank_last_frame[b] = 0;
#endif
    }
    g_ov = NULL;
    g_recording = 0;
}
