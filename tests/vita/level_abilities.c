/*
 * Tests of src/level_abilities.c, the loader of lvab.dat, with a made-up
 * file: valid loading, missing file, every shorter length, wrong magic,
 * version, count and CRC, extra bytes, and a missing NUL in every text.
 */
#include "level_abilities.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IMAGE_SIZE (16u + LEVEL_ABILITY_COUNT * (4u + 32u + 3u * 64u))
#define PAYLOAD_SIZE (LEVEL_ABILITY_COUNT * (4u + 32u + 3u * 64u))
#define RECORD_SIZE (4u + 32u + 3u * 64u)

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Independent CRC32 implementation used by the tests to rebuild headers. */
static uint32_t test_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++)
            c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    }
    return ~c;
}

static uint8_t *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz ? (size_t)sz : 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = (size_t)sz;
    return buf;
}

static int write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    size_t put = fwrite(data, 1, len, f);
    int err = ferror(f);
    if (fclose(f) != 0)
        err = 1;
    return put == len && !err;
}

static int g_failures;

static void expect_result(const char *what, int got, int want)
{
    if (got != want) {
        if (g_failures < 20)
            fprintf(stderr, "selftest FAIL: %s: got %d want %d\n",
                    what, got, want);
        g_failures++;
    }
}

static void expect_reject(const char *path, const char *what, int preload_ok,
                          const char *valid_path)
{
    if (preload_ok && !level_abilities_load(valid_path)) {
        expect_result("preload valid before bad load", 0, 1);
        return;
    }
    int ok = level_abilities_load(path) ? 1 : 0;
    expect_result(what, ok, 0);
    expect_result("table empty after refusal",
                  level_abilities_table() != NULL ? 1 : 0, 0);
}

static int selftest(const char *valid_path, const char *tmp_path)
{
    size_t len = 0;
    uint8_t *valid = read_file(valid_path, &len);
    if (!valid || len != IMAGE_SIZE) {
        fprintf(stderr, "selftest: cannot read valid image of %u bytes\n",
                (unsigned)IMAGE_SIZE);
        free(valid);
        return 1;
    }

    expect_result("empty table before any load",
                  level_abilities_table() != NULL ? 1 : 0, 0);
    expect_result("NULL path rejected",
                  level_abilities_load(NULL) ? 1 : 0, 0);

    char absent[4096];
    if (snprintf(absent, sizeof absent, "%s.absent", tmp_path) >=
        (int)sizeof absent) {
        free(valid);
        return 1;
    }
    remove(absent);
    expect_reject(absent, "missing file rejected", 0, valid_path);

    expect_result("valid image accepted",
                  level_abilities_load(valid_path) ? 1 : 0, 1);
    expect_result("table present after valid load",
                  level_abilities_table() != NULL ? 1 : 0, 1);

    /* Every truncation length, including empty and one byte short. */
    for (size_t n = 0; n < len; n++) {
        if (!write_file(tmp_path, valid, n)) {
            fprintf(stderr, "selftest: cannot write truncated image\n");
            free(valid);
            return 1;
        }
        char label[64];
        snprintf(label, sizeof label, "truncated at %u rejected",
                 (unsigned)n);
        expect_reject(tmp_path, label, n == 0, valid_path);
    }

    /* Extra trailing bytes. */
    uint8_t *extra = (uint8_t *)malloc(len + 128);
    if (!extra) {
        free(valid);
        return 1;
    }
    memcpy(extra, valid, len);
    const size_t extra_lens[] = { 1, 2, 128 };
    for (size_t i = 0; i < sizeof extra_lens / sizeof extra_lens[0]; i++) {
        size_t elen = len + extra_lens[i];
        memset(extra + len, 0, extra_lens[i]);
        extra[len] = (uint8_t)(0xA5 + i);
        if (!write_file(tmp_path, extra, elen)) {
            free(extra);
            free(valid);
            return 1;
        }
        char label[64];
        snprintf(label, sizeof label, "extra trailing %u bytes rejected",
                 (unsigned)extra_lens[i]);
        expect_reject(tmp_path, label, 0, valid_path);
    }
    free(extra);

    uint8_t bad[IMAGE_SIZE];

    /* Wrong magic (each byte). */
    for (int pos = 0; pos < 4; pos++) {
        memcpy(bad, valid, IMAGE_SIZE);
        bad[pos] ^= 0xFFu;
        write_file(tmp_path, bad, IMAGE_SIZE);
        expect_reject(tmp_path, "wrong magic rejected", 0, valid_path);
    }

    /* Wrong version. */
    const uint32_t bad_versions[] = { 0u, 2u, 0xFFFFFFFFu };
    for (size_t i = 0; i < sizeof bad_versions / sizeof bad_versions[0]; i++) {
        memcpy(bad, valid, IMAGE_SIZE);
        put_u32(bad + 4, bad_versions[i]);
        write_file(tmp_path, bad, IMAGE_SIZE);
        expect_reject(tmp_path, "wrong version rejected", 0, valid_path);
    }

    /* Wrong count. */
    const uint32_t bad_counts[] = { 0u, 29u, 31u, 0xFFFFFFFFu };
    for (size_t i = 0; i < sizeof bad_counts / sizeof bad_counts[0]; i++) {
        memcpy(bad, valid, IMAGE_SIZE);
        put_u32(bad + 8, bad_counts[i]);
        write_file(tmp_path, bad, IMAGE_SIZE);
        expect_reject(tmp_path, "wrong count rejected", 0, valid_path);
    }

    /* Wrong CRC: stored CRC damaged, and payload damaged with CRC intact. */
    memcpy(bad, valid, IMAGE_SIZE);
    put_u32(bad + 12, get_u32(valid + 12) ^ 1u);
    write_file(tmp_path, bad, IMAGE_SIZE);
    expect_reject(tmp_path, "wrong stored CRC rejected", 0, valid_path);

    memcpy(bad, valid, IMAGE_SIZE);
    bad[16 + RECORD_SIZE + 7] ^= 0x01u;
    write_file(tmp_path, bad, IMAGE_SIZE);
    expect_reject(tmp_path, "damaged payload CRC rejected", 0, valid_path);

    /* Missing NUL in every name and every description field, with a
     * recomputed CRC so only the NUL check can reject it. */
    for (int k = 0; k < LEVEL_ABILITY_COUNT; k++) {
        size_t rec = 16u + (size_t)k * RECORD_SIZE;

        memcpy(bad, valid, IMAGE_SIZE);
        memset(bad + rec + 4, 'A', 32);
        put_u32(bad + 12, test_crc32(bad + 16, PAYLOAD_SIZE));
        write_file(tmp_path, bad, IMAGE_SIZE);
        expect_reject(tmp_path, "name missing NUL rejected", 0, valid_path);

        for (int j = 0; j < 3; j++) {
            memcpy(bad, valid, IMAGE_SIZE);
            memset(bad + rec + 36 + 64 * j, 'B', 64);
            put_u32(bad + 12, test_crc32(bad + 16, PAYLOAD_SIZE));
            write_file(tmp_path, bad, IMAGE_SIZE);
            expect_reject(tmp_path, "desc missing NUL rejected", 0,
                          valid_path);
        }
    }

    /* Valid image still loads after all the failures. */
    expect_result("valid image accepted after refusals",
                  level_abilities_load(valid_path) ? 1 : 0, 1);
    expect_result("table present after final valid load",
                  level_abilities_table() != NULL ? 1 : 0, 1);

    remove(absent);
    free(valid);
    if (g_failures) {
        fprintf(stderr, "selftest: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("selftest: OK\n");
    return 0;
}

int main(void)
{
    static uint8_t image[IMAGE_SIZE];
    memcpy(image, "LVAB", 4);
    put_u32(image + 4, 1);
    put_u32(image + 8, LEVEL_ABILITY_COUNT);
    for (int k = 0; k < LEVEL_ABILITY_COUNT; k++) {
        uint8_t *rec = image + 16 + (size_t)k * RECORD_SIZE;
        put_u32(rec, (uint32_t)(k + 1));
        snprintf((char *)rec + 4, 32, "Ability %d", k + 1);
        for (int j = 0; j < 3; j++)
            snprintf((char *)rec + 36 + 64 * j, 64, "Line %d of ability %d", j + 1, k + 1);
    }
    put_u32(image + 12, test_crc32(image + 16, PAYLOAD_SIZE));

    char valid[] = "/tmp/openrecet-test-XXXXXX", tmp[] = "/tmp/openrecet-test-XXXXXX";
    int a = mkstemp(valid), b = mkstemp(tmp);
    if (a < 0 || b < 0) { perror("temporary file"); return 1; }
    close(a);
    close(b);
    int rc = !write_file(valid, image, IMAGE_SIZE) || selftest(valid, tmp);
    const level_ability_t *t = level_abilities_table();
    if (!rc && (t[29].level != 30 || strcmp(t[29].name, "Ability 30") ||
                strcmp(t[29].desc[2], "Line 3 of ability 30")))
        rc = 1;
    remove(valid);
    remove(tmp);
    return rc;
}
