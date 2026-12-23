/*
 * font_upload.c — Win32 D3D glyph texture upload.
 *
 * See font_upload.h for the high-level format + signature. The
 * pure-C `font_upload_expand_pixel` lives outside the _WIN32 guard
 * so tests can exercise the byte→ARGB mapping on Linux.
 *
 * Two upload strategies coexist here, selected at compile time by
 * FONT_USE_CELL_PADDED_TEX:
 *
 *   1 (default) — engine-faithful: upload a `cell_inc_x × line_height`
 *     cell texture with the glyph bitmap at `(col 0, row ascent -
 *     origin_y)` and zero-fill everywhere else. Memory cost up to ~2×
 *     the optimized path but matches retail exactly under any draw
 *     sampling pattern.
 *
 *   0 — memory-optimized: upload only the `tex_width × tex_height`
 *     glyph bitmap (no cell pad). Smaller GPU footprint per slot, but
 *     narrow glyphs (i / l / .) render horizontally stretched because
 *     the engine's cell width is `cell_inc_x` (not `tex_width`) — the
 *     transparent right-pad area can't be reproduced without it. Kept
 *     as opt-in dead code in case someone wants to tune memory later.
 */

#include "font_upload.h"

#include <stdio.h>
#include <string.h>

#include "font.h"
#include "font_atlas.h"
#include "button_hint.h"
#include "vita/shared_profile.h"

#ifndef FONT_USE_CELL_PADDED_TEX
#define FONT_USE_CELL_PADDED_TEX 1
#endif

uint32_t font_upload_expand_pixel(uint8_t glyph_byte)
{
    /* Engine math at FUN_0047cf22 lines 81-90:
     *   alpha (high nibble) is replicated into R/G/B as (alpha << 4)
     *   edge  (low nibble)  becomes the alpha channel  as (edge  << 4)
     *
     * Both nibbles get left-shifted by 4 (multiplied by 16), so 15
     * → 240 not 255. Slightly dimmer than ideal but matches the
     * engine's exact bit pattern. */
    uint32_t alpha = (glyph_byte >> 4) & 0xf;
    uint32_t edge  =  glyph_byte       & 0xf;
    uint32_t rgb_byte = alpha << 4;       /* 0, 16, 32, ..., 240 */
    uint32_t a_byte   = edge  << 4;
    return (a_byte << 24) | (rgb_byte << 16) | (rgb_byte << 8) | rgb_byte;
}

#ifdef _WIN32

#define COBJMACROS
#include <d3d8.h>

void font_slot_release(int slot_id)
{
    if (slot_id < 0 || slot_id >= FONT_SLOT_COUNT) return;
    IDirect3DTexture8 *tex = (IDirect3DTexture8 *)g_font.textures[slot_id];
    if (tex) {
        IDirect3DTexture8_Release(tex);
        g_font.textures[slot_id] = NULL;
    }
}

int font_slot_upload(int slot_id, struct IDirect3DDevice8 *dev_)
{
    IDirect3DDevice8 *dev = (IDirect3DDevice8 *)dev_;
    if (!dev) return 0;
    if (slot_id < 0 || slot_id >= FONT_SLOT_COUNT) return 0;

    uint32_t record_id = g_font.slots[slot_id].record_id;
    if ((size_t)record_id >= g_font_atlas.fontidx_count) {
        fprintf(stderr,
            "font_upload: record_id %u out of range (%lu)\n",
            (unsigned)record_id, (unsigned long)g_font_atlas.fontidx_count);
        return 0;
    }
    struct font_atlas_record *rec = &g_font_atlas.fontidx[record_id];

    /* Release any existing texture in the slot — defensive: the
     * allocator's release callback should have done this already
     * during eviction, but on a fresh allocation into a previously
     * freed slot the pointer might still be set (e.g. mid-frame
     * upload retry). */
    font_slot_release(slot_id);

    /* Empty glyph (size 0) — common for ASCII non-printables that
     * GDI rasterizes to nothing. Texture stays NULL; draw path skips. */
    if (rec->data_size == 0 || rec->tex_width <= 0 || rec->tex_height <= 0) {
        return 1;
    }

    /* Bounds check the glyph bytes against the loaded atlas. */
    size_t end = (size_t)rec->data_offset + (size_t)rec->data_size;
    if (end > g_font_atlas.fontdata_size) {
        fprintf(stderr,
            "font_upload: record %u glyph bytes overrun atlas "
            "(off=%u size=%u atlas=%lu)\n",
            (unsigned)record_id,
            (unsigned)rec->data_offset,
            (unsigned)rec->data_size,
            (unsigned long)g_font_atlas.fontdata_size);
        return 0;
    }
    const uint8_t *glyph = g_font_atlas.fontdata + rec->data_offset;
    int tex_w = rec->tex_width;
    int tex_h = rec->tex_height;

    /* Caller passed glyph buffer that's exactly tex_w * tex_h bytes —
     * verify so a malformed atlas can't read past its data. */
    if ((uint32_t)(tex_w * tex_h) != rec->data_size) {
        fprintf(stderr,
            "font_upload: record %u tex_w*tex_h=%d but data_size=%u\n",
            (unsigned)record_id, tex_w * tex_h, (unsigned)rec->data_size);
        return 0;
    }

#if FONT_USE_CELL_PADDED_TEX
    /* Engine-faithful path: CreateTexture(cell_inc_x, line_height),
     * zero-fill, then write the glyph bitmap at (col 0, row y0). */
    int cell_w   = rec->cell_inc_x;
    int cell_h   = rec->line_height;
    int glyph_y0 = rec->ascent - rec->origin_y;

    if (cell_w <= 0 || cell_h <= 0 ||
        tex_w > cell_w || glyph_y0 < 0 ||
        (glyph_y0 + tex_h) > cell_h) {
        fprintf(stderr,
            "font_upload: record %u cell dims invalid "
            "(cell=%dx%d glyph=%dx%d y0=%d)\n",
            (unsigned)record_id, cell_w, cell_h, tex_w, tex_h, glyph_y0);
        return 0;
    }

    IDirect3DTexture8 *tex = NULL;
    HRESULT hr = IDirect3DDevice8_CreateTexture(
        dev,
        (UINT)cell_w, (UINT)cell_h,
        /*Levels*/1, /*Usage*/0,
        D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex);
    if (FAILED(hr) || !tex) {
        fprintf(stderr,
            "font_upload: CreateTexture failed (slot=%d cell=%dx%d hr=0x%08lx)\n",
            slot_id, cell_w, cell_h, (unsigned long)hr);
        return 0;
    }

    D3DLOCKED_RECT lr;
    hr = IDirect3DTexture8_LockRect(tex, 0, &lr, NULL, 0);
    if (FAILED(hr)) {
        IDirect3DTexture8_Release(tex);
        fprintf(stderr,
            "font_upload: LockRect failed (slot=%d hr=0x%08lx)\n",
            slot_id, (unsigned long)hr);
        return 0;
    }

    uint8_t *dst_base = (uint8_t *)lr.pBits;

    /* Zero the whole cell first — engine does the same with a dword
     * loop at FUN_0047cbcb:166. Matters because the engine samples
     * src=(1,1,41,41) which reaches beyond the glyph bitmap into the
     * pad area; transparent zeros there are what produce the
     * correctly-thin "i"/"l" on retail. */
    for (int y = 0; y < cell_h; y++) {
        memset(dst_base + (size_t)y * lr.Pitch, 0, (size_t)cell_w * 4);
    }

    /* Track the engine's per-glyph "effective width": the rightmost
     * column (1-indexed) where the pixel has BOTH a non-zero alpha
     * nibble AND a non-zero edge nibble. Drives per-character advance
     * in draw_text. FUN_0047cbcb:184-191 (same walk, different dst). */
    uint32_t effective_width = 0;

    for (int y = 0; y < tex_h; y++) {
        uint32_t *row = (uint32_t *)(dst_base
                        + (size_t)(y + glyph_y0) * lr.Pitch);
        const uint8_t *src_row = glyph + (size_t)y * tex_w;
        for (int x = 0; x < tex_w; x++) {
            uint8_t g = src_row[x];
            row[x] = font_upload_expand_pixel(g);
            if ((g & 0xf0) != 0 && (g & 0x0f) != 0) {
                uint32_t col = (uint32_t)x + 1;
                if (col > effective_width) effective_width = col;
            }
        }
    }
    IDirect3DTexture8_UnlockRect(tex, 0);

#else
    /* DEAD CODE — memory-optimized small-texture path. See file header
     * comment for caveats. */
    IDirect3DTexture8 *tex = NULL;
    HRESULT hr = IDirect3DDevice8_CreateTexture(
        dev,
        (UINT)tex_w, (UINT)tex_h,
        1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex);
    if (FAILED(hr) || !tex) {
        fprintf(stderr,
            "font_upload: CreateTexture failed (slot=%d w=%d h=%d hr=0x%08lx)\n",
            slot_id, tex_w, tex_h, (unsigned long)hr);
        return 0;
    }
    D3DLOCKED_RECT lr;
    hr = IDirect3DTexture8_LockRect(tex, 0, &lr, NULL, 0);
    if (FAILED(hr)) {
        IDirect3DTexture8_Release(tex);
        fprintf(stderr,
            "font_upload: LockRect failed (slot=%d hr=0x%08lx)\n",
            slot_id, (unsigned long)hr);
        return 0;
    }

    uint32_t effective_width = 0;
    uint8_t *dst_base = (uint8_t *)lr.pBits;
    for (int y = 0; y < tex_h; y++) {
        uint32_t *row = (uint32_t *)(dst_base + (size_t)y * lr.Pitch);
        const uint8_t *src_row = glyph + (size_t)y * tex_w;
        for (int x = 0; x < tex_w; x++) {
            uint8_t g = src_row[x];
            row[x] = font_upload_expand_pixel(g);
            if ((g & 0xf0) != 0 && (g & 0x0f) != 0) {
                uint32_t col = (uint32_t)x + 1;
                if (col > effective_width) effective_width = col;
            }
        }
    }
    IDirect3DTexture8_UnlockRect(tex, 0);
#endif

    /* Preserve an alloc-time pin (the ASCII ' ' = 0x18 / full-width space =
     * 0x0d) when the glyph is blank: a 0 measure must not clobber it (else the
     * advance goes negative and the spacing collapses). */
    if (effective_width != 0)
        g_font.slots[slot_id].effective_width = effective_width;
    g_font.textures[slot_id] = tex;
    return 1;
}

#elif defined(__vita__)

#include "vita/quad.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "vita/frame_pipeline.h"
#endif
#include <stdlib.h>

static sprite_t g_vita_font_sprites[FONT_SLOT_COUNT];
enum { FONT_RETIRED_INLINE = 256 };
static vita2d_texture *retired_inline[FONT_RETIRED_INLINE];
static vita2d_texture **g_vita_font_retired = retired_inline;
static size_t g_vita_font_retired_count;
static size_t retired_capacity = FONT_RETIRED_INLINE;

/* 256-entry pixel-expansion LUT: the raw nibble encoding is immutable, so
 * expanding a glyph row is a table load instead of recomputing shifts/masks
 * per pixel.  Built once on the render thread on first upload. */
static uint32_t s_font_expand_lut[256];
static int s_font_expand_lut_ready;

static void font_expand_lut_init(void)
{
    if (s_font_expand_lut_ready) return;
    for (unsigned i = 0; i < 256u; i++)
        s_font_expand_lut[i] = font_upload_expand_pixel((uint8_t)i);
    s_font_expand_lut_ready = 1;
}

#if FONT_GLYPH_ATLAS
enum {
    FONT_SLOT_KIND_NONE = 0,
    FONT_SLOT_KIND_ATLAS = 1,
    FONT_SLOT_KIND_STANDALONE = 2
};
enum {
    FONT_CELL_FREE = 0,
    FONT_CELL_USED = 1,
    FONT_CELL_PENDING = 2  /* retired this frame; free at the next flush */
};
static sprite_t g_vita_font_atlas_sprite;
static vita2d_texture *g_vita_font_atlas;
static uint8_t g_font_cell_state[FONT_GLYPH_ATLAS_CELLS];
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
static uint32_t g_font_cell_frame[FONT_GLYPH_ATLAS_CELLS];
#endif
static uint8_t g_font_slot_kind[FONT_SLOT_COUNT];
static uint8_t g_font_slot_cell[FONT_SLOT_COUNT];
static uint16_t g_font_slot_cw[FONT_SLOT_COUNT];
static uint16_t g_font_slot_ch[FONT_SLOT_COUNT];
static int g_font_atlas_live_slots;
static unsigned g_font_cell_next;
#endif

/* Fill a cell rectangle (cell_w x cell_h) at (cell_x, cell_y) in an A8R8G8B8
 * surface.  Every cell pixel is written exactly once: rows outside the glyph
 * bitmap are zero, glyph rows get the expanded glyph bytes followed by zero
 * right padding.  *effective_width receives the rightmost column with both
 * nibbles non-zero (the engine's advance metric), 1-based. */
static void font_fill_cell(uint8_t *base, size_t pitch,
                           unsigned cell_x, unsigned cell_y,
                           int cell_w, int cell_h,
                           const uint8_t *glyph, int tex_w, int tex_h,
                           int glyph_y0, uint32_t *effective_width)
{
    font_expand_lut_init();
    uint32_t eff = 0;
    const size_t glyph_row_bytes = (size_t)tex_w;
    for (int y = 0; y < cell_h; y++) {
        uint32_t *row = (uint32_t *)(base + (size_t)(cell_y + (unsigned)y) * pitch
                                     + (size_t)cell_x * 4u);
        const int gy = y - glyph_y0;
        if (gy < 0 || gy >= tex_h) {
            memset(row, 0, (size_t)cell_w * 4u);
            continue;
        }
        const uint8_t *src_row = glyph + (size_t)gy * glyph_row_bytes;
        for (int x = 0; x < tex_w; x++) {
            const uint8_t g = src_row[x];
            row[x] = s_font_expand_lut[g];
            if ((g & 0xf0) != 0 && (g & 0x0f) != 0) {
                const uint32_t col = (uint32_t)x + 1u;
                if (col > eff) eff = col;
            }
        }
        if (tex_w < cell_w)
            memset(row + tex_w, 0, (size_t)(cell_w - tex_w) * 4u);
    }
    if (effective_width) *effective_width = eff;
}

/* Reserve space for every occupied slot before publishing a new texture.
 * Release callbacks can then run without allocating or waiting inside a scene. */
static int reserve_retired_slots(void)
{
    if (retired_capacity - g_vita_font_retired_count >= FONT_SLOT_COUNT) return 1;
    if (retired_capacity > SIZE_MAX / 2 / sizeof(*g_vita_font_retired)) return 0;
    size_t capacity = retired_capacity * 2;
    vita2d_texture **next = malloc(capacity * sizeof(*next));
    if (!next) return 0;
    memcpy(next, g_vita_font_retired, g_vita_font_retired_count * sizeof(*next));
    if (g_vita_font_retired != retired_inline) free(g_vita_font_retired);
    g_vita_font_retired = next;
    retired_capacity = capacity;
    return 1;
}

#if FONT_GLYPH_ATLAS
static void font_maybe_free_atlas(void)
{
    if (!g_vita_font_atlas) return;
    if (g_font_atlas_live_slots > 0) return;
    /* No slot references the atlas any more (shutdown / full release).  The
     * caller has already completed the frame's GPU wait. */
    vita2d_free_texture(g_vita_font_atlas);
    g_vita_font_atlas = NULL;
    g_vita_font_atlas_sprite = (sprite_t){0};
    memset(g_font_cell_state, 0, sizeof g_font_cell_state);
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    memset(g_font_cell_frame, 0, sizeof g_font_cell_frame);
#endif
    g_font_cell_next = 0;
}
#endif

/* Any GPU-visible retirement work still pending for the
 * stock (waiting) flush path.  In atlas builds a released glyph can leave a
 * PENDING cell, or the last release can retire the whole atlas, even when no
 * standalone glyph texture was queued in g_vita_font_retired. */
static int font_retire_has_work(void)
{
    if (g_vita_font_retired_count > 0) return 1;
#if FONT_GLYPH_ATLAS
    if (g_vita_font_atlas && g_font_atlas_live_slots <= 0) return 1;
    for (unsigned i = 0; i < FONT_GLYPH_ATLAS_CELLS; i++)
        if (g_font_cell_state[i] == FONT_CELL_PENDING) return 1;
#endif
    return 0;
}

#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
/* Pipeline-active retirement: no GPU wait here.  Standalone glyph textures
 * and an unreferenced atlas go through the frame-tagged retire queue, and a
 * PENDING atlas cell becomes FREE only once its release frame is complete. */
static void font_pipeline_flush_retired(void)
{
    if (g_vita_font_retired_count > 0) {
        size_t keep = 0;
        for (size_t i = 0; i < g_vita_font_retired_count; i++) {
            vita2d_texture *tex = g_vita_font_retired[i];
            if (!tex) continue;
            if (frame_pipeline_retire_texture(tex)) continue;
            g_vita_font_retired[keep++] = tex;
        }
        for (size_t i = keep; i < g_vita_font_retired_count; i++)
            g_vita_font_retired[i] = NULL;
        g_vita_font_retired_count = keep;
        if (keep == 0) {
            if (g_vita_font_retired != retired_inline) free(g_vita_font_retired);
            g_vita_font_retired = retired_inline;
            retired_capacity = FONT_RETIRED_INLINE;
        }
    }
#if FONT_GLYPH_ATLAS
    for (unsigned i = 0; i < FONT_GLYPH_ATLAS_CELLS; i++) {
        if (g_font_cell_state[i] == FONT_CELL_PENDING &&
            frame_pipeline_frame_complete(g_font_cell_frame[i])) {
            g_font_cell_state[i] = FONT_CELL_FREE;
            g_font_cell_frame[i] = 0;
        }
    }
    if (g_vita_font_atlas && g_font_atlas_live_slots <= 0) {
        /* The unreferenced atlas may still be sampled by frames in flight;
         * retire it with a frame tag instead of freeing it immediately. */
        if (frame_pipeline_retire_texture(g_vita_font_atlas)) {
            g_vita_font_atlas = NULL;
            g_vita_font_atlas_sprite = (sprite_t){0};
            memset(g_font_cell_state, 0, sizeof g_font_cell_state);
            memset(g_font_cell_frame, 0, sizeof g_font_cell_frame);
            g_font_cell_next = 0;
        }
    }
#endif
}
#endif

/* Caller has already completed the GPU wait (late-present finish/hazard
 * fence, frame-sync pair, or shutdown): free retired standalone glyph
 * textures and clear PENDING atlas cells / an unreferenced atlas without
 * issuing a redundant second GXM finish. */
void font_slot_flush_retired_completed(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        font_pipeline_flush_retired();
        return;
    }
#endif
    if (g_vita_font_retired_count > 0) {
        for (size_t i = 0; i < g_vita_font_retired_count; i++) {
            if (g_vita_font_retired[i])
                vita2d_free_texture(g_vita_font_retired[i]);
            g_vita_font_retired[i] = NULL;
        }
        g_vita_font_retired_count = 0;
        if (g_vita_font_retired != retired_inline) free(g_vita_font_retired);
        g_vita_font_retired = retired_inline;
        retired_capacity = FONT_RETIRED_INLINE;
    }
#if FONT_GLYPH_ATLAS
    /* Atlas cells are never rewritten while the frame that sampled them can
     * still run: a released cell stays PENDING until this retire point, which
     * is reached only after the GXM finish wait. */
    for (unsigned i = 0; i < FONT_GLYPH_ATLAS_CELLS; i++)
        if (g_font_cell_state[i] == FONT_CELL_PENDING)
            g_font_cell_state[i] = FONT_CELL_FREE;
    font_maybe_free_atlas();
#endif
}

void font_slot_flush_retired(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        font_pipeline_flush_retired();
        return;
    }
#endif
    if (!font_retire_has_work()) return;
    vita2d_wait_rendering_done();
    font_slot_flush_retired_completed();
}

void font_slot_release(int slot_id)
{
    if (slot_id < 0 || slot_id >= FONT_SLOT_COUNT) return;
#if FONT_GLYPH_ATLAS
    const int atlas_slot = g_font_slot_kind[slot_id] == FONT_SLOT_KIND_ATLAS;
    if (atlas_slot) {
        const uint8_t cell = g_font_slot_cell[slot_id];
        if (cell < FONT_GLYPH_ATLAS_CELLS &&
            g_font_cell_state[cell] == FONT_CELL_USED)
            g_font_cell_state[cell] = FONT_CELL_PENDING;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        if (cell < FONT_GLYPH_ATLAS_CELLS &&
            g_font_cell_state[cell] == FONT_CELL_PENDING &&
            frame_pipeline_is_active())
            g_font_cell_frame[cell] = frame_pipeline_current_frame();
#endif
        if (g_font_atlas_live_slots > 0) g_font_atlas_live_slots--;
        g_font_slot_kind[slot_id] = FONT_SLOT_KIND_NONE;
        g_font_slot_cell[slot_id] = 0;
        g_font_slot_cw[slot_id] = 0;
        g_font_slot_ch[slot_id] = 0;
    } else if (g_font_slot_kind[slot_id] == FONT_SLOT_KIND_STANDALONE) {
        g_font_slot_kind[slot_id] = FONT_SLOT_KIND_NONE;
    }
#else
    const int atlas_slot = 0;
#endif
    if (atlas_slot || g_vita_font_sprites[slot_id].tex) {
        if (!atlas_slot) {
            g_vita_font_retired[g_vita_font_retired_count++] =
                g_vita_font_sprites[slot_id].tex;
        }
        shared_profile_font_retire();
        g_vita_font_sprites[slot_id] = (sprite_t){0};
    }
    g_font.textures[slot_id] = NULL;
}

#if FONT_GLYPH_ATLAS
static int atlas_alloc_cell(void)
{
    for (unsigned n = 0; n < FONT_GLYPH_ATLAS_CELLS; n++) {
        const unsigned i = (g_font_cell_next + n) % FONT_GLYPH_ATLAS_CELLS;
        if (g_font_cell_state[i] == FONT_CELL_FREE) {
            g_font_cell_state[i] = FONT_CELL_USED;
            g_font_cell_next = (i + 1u) % FONT_GLYPH_ATLAS_CELLS;
            return (int)i;
        }
    }
    return -1;
}

static void atlas_free_cell(int cell)
{
    if (cell >= 0 && cell < (int)FONT_GLYPH_ATLAS_CELLS)
        g_font_cell_state[cell] = FONT_CELL_FREE;
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (cell >= 0 && cell < (int)FONT_GLYPH_ATLAS_CELLS)
        g_font_cell_frame[cell] = 0;
#endif
}

static int atlas_ensure_texture(void)
{
    if (g_vita_font_atlas) return 1;
    vita2d_texture *tex = vita2d_create_empty_texture_format(
        FONT_GLYPH_ATLAS_WIDTH, FONT_GLYPH_ATLAS_HEIGHT,
        SCE_GXM_TEXTURE_FORMAT_A8R8G8B8);
    if (!tex) return 0;
#if defined(VITA_CLEAR_TEXTURE_OWNERS) && VITA_CLEAR_TEXTURE_OWNERS
    tex->gxm_rtgt = NULL;
    tex->depth_UID = 0;
#endif
    /* Glyph sampling used per-cell CLAMP; reproduce it for the atlas too.
     * The border texels around every cell keep linear edge taps identical. */
    if (sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0 ||
        sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0) {
        vita2d_free_texture(tex);
        return 0;
    }
    uint8_t *data = (uint8_t *)vita2d_texture_get_datap(tex);
    const size_t pitch = vita2d_texture_get_stride(tex);
    if (!data || pitch < (size_t)FONT_GLYPH_ATLAS_WIDTH * 4u) {
        vita2d_free_texture(tex);
        return 0;
    }
    memset(data, 0, pitch * (size_t)FONT_GLYPH_ATLAS_HEIGHT);
    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR,
                               SCE_GXM_TEXTURE_FILTER_LINEAR);
    g_vita_font_atlas = tex;
    g_vita_font_atlas_sprite = (sprite_t){0};
    g_vita_font_atlas_sprite.tex = tex;
    g_vita_font_atlas_sprite.width = FONT_GLYPH_ATLAS_WIDTH;
    g_vita_font_atlas_sprite.height = FONT_GLYPH_ATLAS_HEIGHT;
    return 1;
}

int font_slot_quad_src(int slot_id, float src[4],
                       uint32_t *tex_w, uint32_t *tex_h)
{
    if (slot_id < 0 || slot_id >= FONT_SLOT_COUNT || !src)
        return 0;
    if (!g_vita_font_atlas ||
        g_font_slot_kind[slot_id] != FONT_SLOT_KIND_ATLAS)
        return 0;
    const unsigned cell = g_font_slot_cell[slot_id];
    if (cell >= FONT_GLYPH_ATLAS_CELLS) return 0;
    const unsigned col = cell % FONT_GLYPH_ATLAS_COLS;
    const unsigned row = cell / FONT_GLYPH_ATLAS_COLS;
    const float bx = (float)(col * FONT_GLYPH_ATLAS_CELL + 1u);
    const float by = (float)(row * FONT_GLYPH_ATLAS_CELL + 1u);
    const float cw = (float)g_font_slot_cw[slot_id];
    const float ch = (float)g_font_slot_ch[slot_id];
    /* Stock glyph UVs are ((1+0.5)/42, (41)/42) of a cell texture.  Express
     * the same normalized range in atlas texels; render_quad_add adds the
     * +0.5 half-texel to src[0]/src[1], hence the -0.5 here. */
    src[0] = bx + (1.5f / 42.0f) * cw - 0.5f;
    src[1] = by + (1.5f / 42.0f) * ch - 0.5f;
    src[2] = bx + (41.0f / 42.0f) * cw;
    src[3] = by + (41.0f / 42.0f) * ch;
    if (tex_w) *tex_w = FONT_GLYPH_ATLAS_WIDTH;
    if (tex_h) *tex_h = FONT_GLYPH_ATLAS_HEIGHT;
    return 1;
}

/* Upload into the shared atlas.  Returns 1 on success (cell installed),
 * 0 when the cell/atlas is unavailable (caller falls back to a standalone
 * glyph texture). */
static int upload_vita_glyph_atlas(int slot_id, const struct font_atlas_record *rec,
                                   const uint8_t *glyph, int tex_w, int tex_h,
                                   int cell_w, int cell_h, int glyph_y0,
                                   uint32_t *effective_width_out)
{
    (void)rec;
    if (cell_w > (int)FONT_GLYPH_ATLAS_MAX_INTERIOR ||
        cell_h > (int)FONT_GLYPH_ATLAS_MAX_INTERIOR)
        return 0;
    if (!atlas_ensure_texture()) return 0;
    const int cell = atlas_alloc_cell();
    if (cell < 0) return 0;
    uint8_t *base = (uint8_t *)vita2d_texture_get_datap(g_vita_font_atlas);
    const size_t pitch = vita2d_texture_get_stride(g_vita_font_atlas);
    if (!base) {
        atlas_free_cell(cell);
        return 0;
    }
    const unsigned col = (unsigned)cell % FONT_GLYPH_ATLAS_COLS;
    const unsigned row = (unsigned)cell / FONT_GLYPH_ATLAS_COLS;
    const unsigned bx = col * FONT_GLYPH_ATLAS_CELL + 1u;
    const unsigned by = row * FONT_GLYPH_ATLAS_CELL + 1u;
    uint32_t effective_width = 0;
    font_fill_cell(base, pitch, bx, by, cell_w, cell_h, glyph,
                   tex_w, tex_h, glyph_y0, &effective_width);

    /* Replicate the interior edge texels into the 1-texel border so GXM
     * CLAMP-linear sampling at cell edges matches the standalone texture. */
    for (int y = 0; y < cell_h; y++) {
        uint8_t *rp = base + (size_t)(by + (unsigned)y) * pitch
                           + (size_t)(bx - 1u) * 4u;
        uint32_t first, last;
        memcpy(&first, rp + 4u, 4u);
        memcpy(&last, rp + (size_t)cell_w * 4u, 4u);
        memcpy(rp, &first, 4u);
        memcpy(rp + (size_t)(cell_w + 1) * 4u, &last, 4u);
    }
    const size_t row_span = (size_t)(cell_w + 2) * 4u;
    const uint8_t *top_src = base + (size_t)by * pitch + (size_t)(bx - 1u) * 4u;
    uint8_t *top_dst = base + (size_t)(by - 1u) * pitch + (size_t)(bx - 1u) * 4u;
    uint8_t *bot_dst = base + (size_t)(by + (unsigned)cell_h) * pitch
                            + (size_t)(bx - 1u) * 4u;
    const uint8_t *bot_src = base + (size_t)(by + (unsigned)cell_h - 1u) * pitch
                                  + (size_t)(bx - 1u) * 4u;
    memcpy(top_dst, top_src, row_span);
    memcpy(bot_dst, bot_src, row_span);

    g_font_slot_kind[slot_id] = FONT_SLOT_KIND_ATLAS;
    g_font_slot_cell[slot_id] = (uint8_t)cell;
    g_font_slot_cw[slot_id] = (uint16_t)cell_w;
    g_font_slot_ch[slot_id] = (uint16_t)cell_h;
    g_font_atlas_live_slots++;
    if (effective_width_out) *effective_width_out = effective_width;
    return 1;
}
#else /* !FONT_GLYPH_ATLAS */
int font_slot_quad_src(int slot_id, float src[4],
                       uint32_t *tex_w, uint32_t *tex_h)
{
    (void)slot_id; (void)src; (void)tex_w; (void)tex_h;
    return 0;
}
#endif /* FONT_GLYPH_ATLAS */

static int upload_vita_glyph(int slot_id)
{
    uint32_t record_id = g_font.slots[slot_id].record_id;
#if BUTTON_HINTS && FONT_GLYPH_ATLAS
    /* A button icon is one more cell of the shared glyph atlas: an empty
     * 46x50 glyph installs the slot, then the icon is drawn into it. The cell
     * has a clear margin, so its (zero) border texels are already right. */
    if (BUTTON_HINT_IS_ICON(g_font.slots[slot_id].cp_byte0)) {
        if (!upload_vita_glyph_atlas(slot_id, NULL, NULL, 0, 0, BUTTON_HINT_CELL_W,
                                     BUTTON_HINT_CELL_H, 0, NULL)) return 0;
        const unsigned cell = g_font_slot_cell[slot_id];
        const size_t pitch = vita2d_texture_get_stride(g_vita_font_atlas);
        button_hint_glyph(g_font.slots[slot_id].cp_byte0,
                          (uint8_t *)vita2d_texture_get_datap(g_vita_font_atlas) +
                          (size_t)(cell / FONT_GLYPH_ATLAS_COLS * FONT_GLYPH_ATLAS_CELL + 1u) * pitch +
                          (size_t)(cell % FONT_GLYPH_ATLAS_COLS * FONT_GLYPH_ATLAS_CELL + 1u) * 4u,
                          pitch);
        g_font.slots[slot_id].effective_width = BUTTON_HINT_ADVANCE;
        g_font.textures[slot_id] = &g_vita_font_atlas_sprite;
        shared_profile_font_upload();
        return 1;
    }
#endif
    if ((size_t)record_id >= g_font_atlas.fontidx_count) {
        fprintf(stderr,
            "font_upload: record_id %u out of range (%lu)\n",
            (unsigned)record_id, (unsigned long)g_font_atlas.fontidx_count);
        return 0;
    }
    struct font_atlas_record *rec = &g_font_atlas.fontidx[record_id];

    if (rec->data_size == 0 || rec->tex_width <= 0 || rec->tex_height <= 0) {
        return 1;
    }

    size_t end = (size_t)rec->data_offset + (size_t)rec->data_size;
    if (end > g_font_atlas.fontdata_size) {
        fprintf(stderr,
            "font_upload: record %u glyph bytes overrun atlas "
            "(off=%u size=%u atlas=%lu)\n",
            (unsigned)record_id,
            (unsigned)rec->data_offset,
            (unsigned)rec->data_size,
            (unsigned long)g_font_atlas.fontdata_size);
        return 0;
    }
    const uint8_t *glyph = g_font_atlas.fontdata + rec->data_offset;
    int tex_w = rec->tex_width;
    int tex_h = rec->tex_height;

    if ((uint32_t)(tex_w * tex_h) != rec->data_size) {
        fprintf(stderr,
            "font_upload: record %u tex_w*tex_h=%d but data_size=%u\n",
            (unsigned)record_id, tex_w * tex_h, (unsigned)rec->data_size);
        return 0;
    }

    int cell_w   = rec->cell_inc_x;
    int cell_h   = rec->line_height;
    int glyph_y0 = rec->ascent - rec->origin_y;

    if (cell_w <= 0 || cell_h <= 0 ||
        tex_w > cell_w || glyph_y0 < 0 ||
        (glyph_y0 + tex_h) > cell_h) {
        fprintf(stderr,
            "font_upload: record %u cell dims invalid "
            "(cell=%dx%d glyph=%dx%d y0=%d)\n",
            (unsigned)record_id, cell_w, cell_h, tex_w, tex_h, glyph_y0);
        return 0;
    }

    uint32_t effective_width = 0;
#if FONT_GLYPH_ATLAS
    if (upload_vita_glyph_atlas(slot_id, rec, glyph, tex_w, tex_h,
                                cell_w, cell_h, glyph_y0,
                                &effective_width) == 0)
#endif
    {
    if (!reserve_retired_slots()) return 0;
    vita2d_texture *tex = vita2d_create_empty_texture_format(
        (unsigned int)cell_w, (unsigned int)cell_h,
        SCE_GXM_TEXTURE_FORMAT_A8R8G8B8);
    if (!tex) {
        fprintf(stderr,
            "font_upload: texture alloc failed (slot=%d cell=%dx%d)\n",
            slot_id, cell_w, cell_h);
        return 0;
    }
#if defined(VITA_CLEAR_TEXTURE_OWNERS) && VITA_CLEAR_TEXTURE_OWNERS
    /* Non-render-target glyph texture: clear uninitialised ownership fields
     * so retirement/free cannot act on stale heap values. */
    tex->gxm_rtgt = NULL;
    tex->depth_UID = 0;
#endif

    /* Match font_draw_text_fade's ADDRESSU/V on the immutable glyph.
     * draw_ui copies this sampler before applying the current filters. */
    if (sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0 ||
        sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0) {
        g_vita_font_retired[g_vita_font_retired_count++] = tex;
        return 0;
    }
    uint8_t *dst_base = (uint8_t *)vita2d_texture_get_datap(tex);
    size_t pitch = vita2d_texture_get_stride(tex);

    font_fill_cell(dst_base, pitch, 0, 0, cell_w, cell_h, glyph,
                   tex_w, tex_h, glyph_y0, &effective_width);

    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR,
                               SCE_GXM_TEXTURE_FILTER_LINEAR);
    g_vita_font_sprites[slot_id] = (sprite_t){0};
    g_vita_font_sprites[slot_id].tex = tex;
    g_vita_font_sprites[slot_id].width = (uint32_t)cell_w;
    g_vita_font_sprites[slot_id].height = (uint32_t)cell_h;
#if FONT_GLYPH_ATLAS
    g_font_slot_kind[slot_id] = FONT_SLOT_KIND_STANDALONE;
#endif
    }
    shared_profile_font_upload();
    if (effective_width != 0)
        g_font.slots[slot_id].effective_width = effective_width;
#if FONT_GLYPH_ATLAS
    g_font.textures[slot_id] = g_font_slot_kind[slot_id] == FONT_SLOT_KIND_ATLAS
        ? &g_vita_font_atlas_sprite : &g_vita_font_sprites[slot_id];
#else
    g_font.textures[slot_id] = &g_vita_font_sprites[slot_id];
#endif
    return 1;
}

int font_slot_upload(int slot_id, struct IDirect3DDevice8 *dev_)
{
    if (!dev_) return 0;
    if (slot_id < 0 || slot_id >= FONT_SLOT_COUNT) return 0;

    font_slot_release(slot_id);
    if (upload_vita_glyph(slot_id)) return 1;
    /* Cache hits skip upload. Reopen a failed slot so the next draw
     * retries after transient allocation or sampler errors. Blank glyphs
     * succeed above and retain their spacing. */
    g_font.slots[slot_id].in_use = 0;
    return 0;
}

#endif /* _WIN32 / __vita__ */
