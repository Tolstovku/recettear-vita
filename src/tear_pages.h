/*
 * tear_pages.h — the text of Tear's menu pages 8 (News Summary) and 9
 * (Advance Order Summary), FUN_0040a765 0x40b3f9..0x40bbba.
 *
 * Device-free so the host suite can check the page content; the HUD
 * (scene1_hud.c) draws the frame and the strings.
 */
#ifndef OPENRECET_TEAR_PAGES_H
#define OPENRECET_TEAR_PAGES_H

#include <stdint.h>

/* The engine's sprintf buffer at [ebp-0x15c] (0x118 bytes up to the
 * frame's first named local at ebp-0x44). */
#define TEAR_TEXT_CAP 0x118
#define TEAR_NEWS_ENTRIES 20      /* bank +0x275c8, stride 0xc */
#define TEAR_ORDER_ENTRIES 10     /* bank +0x2a5f8, stride 0x14 */
#define TEAR_NEWS_MAX_LINES 5

/* Entry i's line, 0x40b50f..0x40b5c0.  Returns 0 when the entry's news id
 * is not positive (the engine skips it without moving the row). */
int tear_news_entry_text(const uint8_t *bank, int i, char buf[TEAR_TEXT_CAP]);

/* The word wrap at 0x40b5c3..0x40b6eb.  `measure` is FUN_0047d0ea at scale
 * 0.7.  Fills up to 5 line starts and their row offsets (added to the entry
 * row, before the page's +128); returns the line count and stores the next
 * entry's row offset in *advance (+24 after the last line). */
typedef float (*tear_measure_fn)(const char *s, void *user);
int tear_news_wrap(char buf[TEAR_TEXT_CAP], tear_measure_fn measure, void *user,
                   const char *line[TEAR_NEWS_MAX_LINES],
                   float line_dy[TEAR_NEWS_MAX_LINES], float *advance);

/* One order row, 0x40b9d3..0x40bbae. */
typedef struct {
    char     due[TEAR_TEXT_CAP];     /* "Due Date Passed" / "Today" / … */
    uint32_t due_color;              /* 0xffff3737 when past due, else white */
    char     orderee[TEAR_TEXT_CAP]; /* the customer's name */
    char     detail[TEAR_TEXT_CAP];  /* "%d %s" or "%d cold weather" */
    int      split;                  /* 1: a second "clothes" line at 0.6 */
} tear_order_row_t;

/* Returns 0 when order i's flag (bank +0x2a5f8 + i*0x14) is not 1. */
int tear_order_row(const uint8_t *bank, int i, tear_order_row_t *row);

/* 0x40b8f1: the fixed Caillou order shows while bank byte 0x2bcc9 is set
 * and 0x2bccb (SAVE_BANK_EVENT_FLAG_BYTE_OFF) is clear. */
int tear_order_caillou_row(const uint8_t *bank);

#endif
