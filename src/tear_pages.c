/*
 * tear_pages.c — see tear_pages.h.  Retail FUN_0040a765 (GOG disasm
 * 0x40b3f9..0x40bbba).
 */
#include "tear_pages.h"

#include <stdio.h>
#include <string.h>

#include "tables_item.h"   /* g_item, FUN_004681f6 */
#include "tables_news.h"   /* g_news (DAT_056e0e00 rows) */
#include "tables_oder.h"   /* g_oder (DAT_06a5db98, stride 0x4c) */
#include "tables_kyaku.h"  /* g_kyaku (DAT_06a5ea90, stride 0x2c670) */

#define NEWS_ENTRY_OFF  0x275c8   /* {i32 target, i32 news id, u8 trend, …} */
#define ORDER_ENTRY_OFF 0x2a5f8   /* {i32 flag, i32 oder, i32 days, i16 slot, i16 kyaku, i32 count} */
#define NEWS_PRICE_DROP 500       /* 0x40b51a */

static int32_t rd32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }
static int16_t rd16(const uint8_t *p) { int16_t v; memcpy(&v, p, 2); return v; }

/* &DAT_095d381a + slot*0x2cc: the item's singular name.  Retail has no
 * bounds check (a slot the lookup missed reads the row below records[0]);
 * the port gives "" there. */
static const char *item_singular(int slot)
{
    if (slot < 0 || slot >= ITEM_MAX_RECORDS)
        return "";
    return g_item.records[slot].singular;
}

int tear_news_entry_text(const uint8_t *bank, int i, char buf[TEAR_TEXT_CAP])
{
    const uint8_t *e = bank + NEWS_ENTRY_OFF + i * 0xc;
    const int32_t target = rd32(e), id = rd32(e + 4);
    buf[0] = '\0';
    if (id <= 0)
        return 0;
    if (id == NEWS_PRICE_DROP) {
        const int slot = target > 10 ? tables_item_find_slot_by_id(&g_item, target) : target;
        snprintf(buf, TEAR_TEXT_CAP, "Price of %s has dropped.", item_singular(slot));
        return 1;
    }
    /* 0x56e0d44 + id*0xbc = records[id-1]; ids past the populated table
     * read zeroed engine BSS, an empty body.  Never index past the count. */
    const char *body = id <= g_news.count ? g_news.records[id - 1].body : "";
    if (target == -1) {
        snprintf(buf, TEAR_TEXT_CAP, "%s", body);
        return 1;
    }
    /* 0x40b555: the lookup only for a target past 10 whose trend byte is set. */
    const int slot = (target > 10 && e[8] != 0) ? tables_item_find_slot_by_id(&g_item, target) : target;
    const char *name = item_singular(slot);
    /* 0x40b569..0x40b5ac: copy the body; '<' (one SJIS char, 2 more source
     * bytes) becomes the item name.  The just-written byte is re-tested. */
    const char *src = body;
    int a = 0;
    buf[0] = src[0];
    while (buf[a] != '\0' && a < TEAR_TEXT_CAP - 1) {
        if (buf[a] == '<') {
            src += 2;
            for (const char *n = name; *n != '\0' && a < TEAR_TEXT_CAP - 1; n++)
                buf[a++] = *n;
        } else {
            a++;
        }
        src++;
        buf[a] = *src;
    }
    buf[TEAR_TEXT_CAP - 1] = '\0';
    return 1;
}

int tear_news_wrap(char buf[TEAR_TEXT_CAP], tear_measure_fn measure, void *user,
                   const char *line[TEAR_NEWS_MAX_LINES],
                   float line_dy[TEAR_NEWS_MAX_LINES], float *advance)
{
    float dy = 0.0f;
    int n = 0;
    if (!(measure(buf, user) > 320.0f)) {          /* 0x40b5df: jbe → one line */
        line[0] = buf;
        line_dy[0] = 0.0f;
        *advance = 24.0f;
        return 1;
    }
    int start = 0;
    for (n = 0; n < TEAR_NEWS_MAX_LINES; n++) {
        char *ls = buf + start;
        if (!(measure(ls, user) > 320.0f)) {       /* 0x40b619: the rest fits */
            line[n] = ls;
            line_dy[n] = dy;
            *advance = dy + 24.0f;
            return n + 1;
        }
        /* 0x40b62a: the first prefix wider than 320 (absolute index). */
        int over = 0;
        for (int k = start + 1; k != 0x100; k++) {
            const char c = buf[k];
            buf[k] = '\0';
            const int wide = measure(ls, user) > 320.0f;
            buf[k] = c;
            if (wide) { over = k; break; }
        }
        /* 0x40b67f: back to a space, down to index 1 of the whole buffer. */
        int cut = 0;
        for (int k = over; k != 0; k--)
            if (buf[k] == ' ') { buf[k] = '\0'; cut = k; break; }
        line[n] = ls;
        line_dy[n] = dy;
        dy += 16.0f;
        start = cut + 1;
    }
    *advance = dy + 24.0f;                         /* 0x40b6eb → 0x40b733 */
    return n;
}

int tear_order_row(const uint8_t *bank, int i, tear_order_row_t *row)
{
    const uint8_t *e = bank + ORDER_ENTRY_OFF + i * 0x14;
    if (rd32(e) != 1)
        return 0;
    const int32_t oder = rd32(e + 4), days = rd32(e + 8), count = rd32(e + 0x10);
    const int kyaku = rd16(e + 0xe);
    row->due_color = 0xffffffffu;
    if (days < 0) {
        snprintf(row->due, sizeof row->due, "Due Date Passed");
        row->due_color = 0xffff3737u;
    } else if (days == 0) {
        snprintf(row->due, sizeof row->due, "Today");
    } else if (days == 1) {
        snprintf(row->due, sizeof row->due, "by tomorrow");
    } else {
        snprintf(row->due, sizeof row->due, "in %d days", days);
    }
    /* 0x6a5ea94 + kyaku*0x2c670: the customer's name (+4 of the record). */
    snprintf(row->orderee, sizeof row->orderee, "%s",
             kyaku >= 0 && kyaku < KYAKU_COUNT ? g_kyaku.records[kyaku].singular : "");
    /* 0x6a5db98 + oder*0x4c + 0x20: the plural; FUN_00479f4d(name,
     * "cold weather clothes", strlen(name)) is a prefix memcmp. */
    const char *name = oder >= 0 && oder < ODER_MAX_ENTRIES ? g_oder.entries[oder].name_plural : "";
    static const char k_cold[] = "cold weather clothes";
    size_t len = strlen(name);
    if (len > sizeof k_cold)      /* past the literal's NUL the result is already fixed */
        len = sizeof k_cold;
    row->split = memcmp(name, k_cold, len) == 0;
    if (row->split)
        snprintf(row->detail, sizeof row->detail, "%d cold weather", count);
    else
        snprintf(row->detail, sizeof row->detail, "%d %s", count, name);
    return 1;
}

int tear_order_caillou_row(const uint8_t *bank)
{
    return bank[0x2bcc9] != 0 && bank[0x2bccb] == 0;
}
