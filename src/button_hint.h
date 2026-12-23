/*
 * button_hint.h: on-screen instructions that name the control the player
 * really has to press on the Vita.
 *
 * The retail text says "Button 1".."Button 4", "ESC Key" and "cursor keys".
 * Those are engine button masks (0x10, 0x20, 0x40, 0x80) and the window's ESC.
 * On the Vita, input_vita.c feeds the pad through g_input_bindings, which the
 * player can edit in recet.ini, so every hint is looked up there. START is the
 * fixed ESC key.
 *
 * Triangle, circle, cross and square become icons drawn from our own shapes.
 * In text they are the single bytes 0x01..0x04 (unused by the game's text),
 * which the glyph cache turns into one more glyph of the font atlas. Text baked
 * into textures is corrected once, in the decoded pixels, before the upload:
 * no extra draws, no per-frame work, and the asset files stay untouched.
 */
#ifndef OPENRECET_BUTTON_HINT_H
#define OPENRECET_BUTTON_HINT_H

#include <stddef.h>
#include <stdint.h>

/* VITA_MATH_UNIT: the Mac host harness builds single files as __vita__ */
#if defined(__vita__) && !defined(VITA_MATH_UNIT) && !defined(BUTTON_HINTS)
#define BUTTON_HINTS 1
#endif
#ifndef BUTTON_HINTS
#define BUTTON_HINTS 0
#endif

enum button_hint_id {
    BUTTON_HINT_NONE = 0,
    BUTTON_HINT_CROSS,          /* 1..5 double as the text byte of the icon */
    BUTTON_HINT_CIRCLE,
    BUTTON_HINT_SQUARE,
    BUTTON_HINT_TRIANGLE,
    BUTTON_HINT_DPAD,
    BUTTON_HINT_LAST_ICON = BUTTON_HINT_DPAD,
    BUTTON_HINT_SELECT,
    BUTTON_HINT_L,
    BUTTON_HINT_R,
    BUTTON_HINT_RSTICK,
    BUTTON_HINT_START
};

/* The Vita control bound to one engine button mask (0x10 .. 0x100) in the
 * bindings in force, face buttons first; BUTTON_HINT_NONE when unbound. */
int button_hint_for_mask(unsigned mask);

/* Text form: "\1".."\5" for the icons, "START", "L", ... for the rest. */
const char *button_hint_text(int id);

/* Rewrites "Button 1".."Button 4" in `text` in place (never longer than the
 * original), plus the lines about custom.exe, which a Vita does not have. */
void button_hint_fix_text(char *text);

#define BUTTON_HINT_IS_ICON(b) ((b) >= 1 && (b) <= BUTTON_HINT_LAST_ICON)

/* The icon as a font glyph cell: straight-alpha 0xAARRGGBB, `pitch` in bytes. */
#define BUTTON_HINT_CELL_W   46
#define BUTTON_HINT_CELL_H   50
#define BUTTON_HINT_ADVANCE  46u     /* the slot's effective_width */
void button_hint_glyph(int id, uint8_t *dst, size_t pitch);

/* Correct the decoded, top-down BGRA pixels of one of the textures with baked
 * button names; any other name returns at once. */
void button_hint_patch_image(const char *name, uint8_t *bgra,
                             uint32_t width, uint32_t height);

#endif
