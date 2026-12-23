/*
 * font_upload.h — Win32 D3D8 glyph texture upload (FUN_0047cf22).
 *
 * The engine's approach: build a 32-bpp TGA image in memory and load
 * it through D3DXCreateTextureFromFileInMemoryEx. We skip the TGA
 * dance and call IDirect3DDevice8::CreateTexture + LockRect directly
 * with D3DFMT_A8R8G8B8. Same on-GPU result, no D3DX dependency.
 *
 * Per-pixel format (matches what the engine writes into the TGA):
 *
 *   glyph_byte → { B = high_nibble << 4,
 *                  G = high_nibble << 4,
 *                  R = high_nibble << 4,
 *                  A = low_nibble  << 4 }
 *
 * High nibble (0..15) is the GGO_GRAY4 alpha or the dilation "edge"
 * marker bit; low nibble (0..15) is the edge halo intensity OR the
 * 0xf "body pixel" marker the blit installs.
 *
 * The downstream draw call alpha-blends this against the destination
 * — RGB carries the font's grayscale brightness, A carries the
 * coverage. White body + dark halo combine into the familiar
 * outlined-glyph look.
 *
 * Pure-C helper `font_upload_expand_pixel` is exposed so the pixel
 * encoding can be unit-tested without a D3D device.
 */

#ifndef OPENRECET_FONT_UPLOAD_H
#define OPENRECET_FONT_UPLOAD_H

#include <stdint.h>

/*
 * Convert one encoded glyph byte into an ARGB pixel.
 *
 * Mirrors the engine pixel writer at FUN_0047cf22 lines 80-91:
 *   alpha = (byte >> 4) & 0xf       → RGB = alpha << 4 (replicate)
 *   edge  = byte & 0xf              → A   = edge  << 4
 *
 * Returns a 32-bit value laid out as 0xAARRGGBB (D3DFMT_A8R8G8B8).
 */
uint32_t font_upload_expand_pixel(uint8_t glyph_byte);

#if defined(_WIN32) || defined(__vita__)
/* Forward — avoids dragging d3d8.h into headers that don't need it. */
struct IDirect3DDevice8;

/*
 * Allocate and upload a GPU texture for one glyph cache slot. Reads
 * the glyph's fontidx record + raw bytes out of g_font_atlas, expands
 * each byte into an A8R8G8B8 pixel, and stores the resulting texture
 * handle in g_font.textures[slot_id].
 *
 * If g_font.textures[slot_id] already holds a non-null pointer, it
 * is released before being overwritten — this matches the engine's
 * texture lifecycle (allocator nulls the pointer on evict, upload
 * fills it on new-alloc, but we still defend the order in case the
 * Release callback got skipped).
 *
 * Returns 1 on success (texture installed), 0 on any failure (slot
 * left null, error logged). Returns 1 with texture=NULL for empty
 * glyphs (data_size == 0) — the draw path treats null as "skip".
 *
 * `dev` must be the same IDirect3DDevice8 the renderer uses; pass
 * g_dev from main.c.
 */
int font_slot_upload(int slot_id, struct IDirect3DDevice8 *dev);

/*
 * Release the GPU texture in g_font.textures[slot_id] (if non-null)
 * and null the pointer. Hook this into the allocator via
 * g_font_alloc_release_cb so eviction frees GPU memory.
 */
void font_slot_release(int slot_id);
#ifdef __vita__
/* Shared glyph atlas (Vita).  Consecutive glyph quads then reference
 * one immutable atlas texture, so VITA_FONT_ADJACENT_BATCH / VITA_QUAD_BATCH
 * can merge them into one draw instead of flushing once per glyph texture. */
#define FONT_GLYPH_ATLAS 1
#define FONT_GLYPH_ATLAS_WIDTH  512u
#define FONT_GLYPH_ATLAS_HEIGHT 1024u
#define FONT_GLYPH_ATLAS_CELL   64u
#define FONT_GLYPH_ATLAS_COLS   8u
#define FONT_GLYPH_ATLAS_ROWS   16u
#define FONT_GLYPH_ATLAS_CELLS  (FONT_GLYPH_ATLAS_COLS * FONT_GLYPH_ATLAS_ROWS)
/* One replicated texel border on every side emulates the original per-cell
 * CLAMP sampler for linear filtering at the cell edges. */
#define FONT_GLYPH_ATLAS_MAX_INTERIOR (FONT_GLYPH_ATLAS_CELL - 2u)
/* Atlas-mode glyph source rectangle: fills src[0..3] in atlas texel
 * coordinates suitable for render_quad_add(..., *tex_w, *tex_h, ...) and
 * returns 1 when slot_id holds an atlas glyph; returns 0 for a standalone
 * glyph texture (caller keeps the stock 42x42 rect {1,1,41,41}). */
int font_slot_quad_src(int slot_id, float src[4],
                       uint32_t *tex_w, uint32_t *tex_h);
/* Free any glyph textures retired during the frame once GXM finishes. */
void font_slot_flush_retired(void);
/* Same release loop for a caller that has already completed the GPU wait
 * (for example the late-present finish -> retire callback or post-finish
 * cleanup); avoids issuing a redundant second GXM finish. */
void font_slot_flush_retired_completed(void);
#endif
#endif

#endif /* OPENRECET_FONT_UPLOAD_H */
