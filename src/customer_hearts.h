#ifndef OPENRECET_CUSTOMER_HEARTS_H
#define OPENRECET_CUSTOMER_HEARTS_H

/* Our own addition, not in the original game: "Customer Hearts" in the Options.
 * ON shows a heart and "times N" while a customer is at the counter; N is the full
 * levels (0..8) of the relationship the game keeps anyway.  It only reads, so
 * no game result depends on it.  The setting has its own small file because
 * save.dat must stay the original's. */
#include <stdint.h>

#define CUSTOMER_HEARTS_MAX 8

int  customer_hearts_on(void);
void customer_hearts_set(int on);

/* Reads the setting and remembers the file; no file or a damaged one = OFF.
 * NULL: no file, OFF (tests). */
void customer_hearts_open(const char *path);
/* Writes the file if the setting changed since the last read or write. */
void customer_hearts_save(void);

/* Full hearts of a relationship value (10 points a level). */
int customer_hearts_level(int closeness);

/* The heart is the one of the bubble that pops up over a pleased customer
 * (bmp/hpmp_base.tga, cell (368,48)-(416,96)).  Copied without its white bubble
 * to an empty place of the same picture when that is decoded (BGRA, top-down). */
#define CUSTOMER_HEART_U 484
#define CUSTOMER_HEART_V 100
#define CUSTOMER_HEART_W 25
#define CUSTOMER_HEART_H 21
void customer_hearts_patch_image(const char *name, uint8_t *bgra, uint32_t width, uint32_t height);

/* "0".."8" and the times sign (number 9) in bmp/data_win.tga, in the style of the button
 * hints there and at their size: cells of CHAR_W x CHAR_H, CHAR_UNIT pixels to a unit (a digit is
 * 13 units high), the character CHAR_PAD from the cell's corner. */
#define CUSTOMER_HEARTS_CHAR_U    290
#define CUSTOMER_HEARTS_CHAR_V    440
#define CUSTOMER_HEARTS_CHAR_W    16
#define CUSTOMER_HEARTS_CHAR_H    20
#define CUSTOMER_HEARTS_CHAR_UNIT 1.0f
#define CUSTOMER_HEARTS_CHAR_PAD  2.0f

#endif
