/*
 * level_abilities.c — LVAB v1 loader (see level_abilities.h).
 *
 * Fixed little-endian image:
 *   "LVAB" | u32 version=1 | u32 count=30 | u32 CRC32(payload)
 *   30 * { i32 level, char name[32], char desc[3][64] }
 * All strings are NUL-terminated in their fixed-size fields.
 */
#include "level_abilities.h"

#include <stdio.h>
#include <string.h>

#define LVAB_HEADER_SIZE  16u
#define LVAB_RECORD_SIZE  (4u + 32u + 3u * 64u)
#define LVAB_PAYLOAD_SIZE (LEVEL_ABILITY_COUNT * LVAB_RECORD_SIZE)
#define LVAB_IMAGE_SIZE   (LVAB_HEADER_SIZE + LVAB_PAYLOAD_SIZE)

static level_ability_t g_level_abilities[LEVEL_ABILITY_COUNT];
static int g_level_abilities_loaded;

static uint32_t lvab_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t lvab_crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return ~crc;
}

static bool lvab_string_terminated(const uint8_t *field, size_t size)
{
    return memchr(field, '\0', size) != NULL;
}

static void lvab_clear(void)
{
    memset(g_level_abilities, 0, sizeof g_level_abilities);
    g_level_abilities_loaded = 0;
}

bool level_abilities_load(const char *path)
{
    lvab_clear();
    if (path == NULL)
        return false;

    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;

    uint8_t image[LVAB_IMAGE_SIZE + 1u];
    size_t got = fread(image, 1, sizeof image, f);
    int read_error = ferror(f);
    fclose(f);
    if (read_error || got != LVAB_IMAGE_SIZE)
        return false;

    if (memcmp(image, "LVAB", 4) != 0)
        return false;
    if (lvab_u32(image + 4) != 1u)
        return false;
    if (lvab_u32(image + 8) != LEVEL_ABILITY_COUNT)
        return false;
    if (lvab_u32(image + 12) != lvab_crc32(image + LVAB_HEADER_SIZE,
                                           LVAB_PAYLOAD_SIZE))
        return false;

    const uint8_t *payload = image + LVAB_HEADER_SIZE;
    for (int k = 0; k < LEVEL_ABILITY_COUNT; k++) {
        const uint8_t *rec = payload + (size_t)k * LVAB_RECORD_SIZE;
        if (!lvab_string_terminated(rec + 4, 32))
            return false;
        for (int j = 0; j < 3; j++)
            if (!lvab_string_terminated(rec + 36 + 64 * j, 64))
                return false;
    }

    for (int k = 0; k < LEVEL_ABILITY_COUNT; k++) {
        const uint8_t *rec = payload + (size_t)k * LVAB_RECORD_SIZE;
        g_level_abilities[k].level =
            (int32_t)lvab_u32(rec);
        memcpy(g_level_abilities[k].name, rec + 4, 32);
        memcpy(g_level_abilities[k].desc, rec + 36, 3 * 64);
    }
    g_level_abilities_loaded = 1;
    return true;
}

const level_ability_t *level_abilities_table(void)
{
    return g_level_abilities_loaded ? g_level_abilities : NULL;
}
