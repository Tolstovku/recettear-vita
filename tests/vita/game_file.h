/* Files of the original game for the tests that need them.
 *
 * `make -C tests OPENRECET_GAME_DIR=...` unpacks them below tests/build.
 * Without them the test program says so and ends without an error. */
#ifndef TEST_GAME_FILE_H
#define TEST_GAME_FILE_H
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static inline size_t game_file(const char *name, unsigned char *buf, size_t cap)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/extract/%s", OPENRECET_ROOT, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("skipped: needs %s of the game (OPENRECET_GAME_DIR)\n", name);
        exit(0);
    }
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    assert(n && n < cap);
    return n;
}

/* Work in a new empty folder, so that no save file is left behind. */
static inline char *enter_temp_dir(void)
{
    static char dir[] = "/tmp/openrecet-test-XXXXXX";
    if (!mkdtemp(dir) || chdir(dir)) { perror("temporary folder"); exit(1); }
    return dir;
}
static inline void leave_temp_dir(const char *dir)
{
    remove("save.dat");
    remove("_save.dat");
    if (chdir("/") || rmdir(dir)) perror(dir);
}
#endif
