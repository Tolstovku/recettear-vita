/*
 * dungeon_bench_signal.h — optional, atomic completion signal for
 * VITA_DUNGEON_BENCH.
 *
 * When no valid request file exists at
 * dungeon_bench_init(), no signal file is read, created, removed or written.
 *
 * Protocol (one line, ASCII, exact length):
 *   request : "dungeon_bench_signal.v1 <64 lowercase hex token>\n"
 *   response: "dungeon_bench_signal.v1 <token> complete <last_frame> <targets>
 *              <targets_emitted> <aborted> <stopped>\n"
 *
 * The response is written only after the terminal dungeon_bench_done event
 * has been logged (after the final measured window/capacity window).  It is
 * first written and closed in a temporary file and then renamed into place,
 * so FTP readers can only observe either no response or one complete line,
 * never a partial/interleaved write.
 */
#ifndef OPENRECET_DUNGEON_BENCH_SIGNAL_H
#define OPENRECET_DUNGEON_BENCH_SIGNAL_H

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define DUNGEON_BENCH_SIGNAL_SCHEMA "dungeon_bench_signal.v1"
#define DUNGEON_BENCH_SIGNAL_TOKEN_LEN 64
#define DUNGEON_BENCH_SIGNAL_LINE_MAX 192

#ifndef DUNGEON_BENCH_SIGNAL_ROOT
#define DUNGEON_BENCH_SIGNAL_ROOT "ux0:data/VSBT00001"
#endif
#define DUNGEON_BENCH_SIGNAL_REQ_PATH  DUNGEON_BENCH_SIGNAL_ROOT "/dungeon_bench.signal.req"
#define DUNGEON_BENCH_SIGNAL_TMP_PATH  DUNGEON_BENCH_SIGNAL_ROOT "/dungeon_bench.signal.tmp"
#define DUNGEON_BENCH_SIGNAL_DONE_PATH DUNGEON_BENCH_SIGNAL_ROOT "/dungeon_bench.signal.done"

typedef struct {
    int enabled;
    int published;
    char token[DUNGEON_BENCH_SIGNAL_TOKEN_LEN + 1];
} dungeon_bench_signal_t;

#ifdef DUNGEON_BENCH_SIGNAL_TEST_HOOKS
/* Host tests: called after the complete temporary file is closed and before
 * it is renamed onto the final path. */
void dungeon_bench_signal_test_before_rename(const char *tmp_path,
                                             const char *done_path);
void dungeon_bench_signal_test_before_write(const char *tmp_path);
#endif

static int db_signal_token_valid(const char *s)
{
    if (!s) return 0;
    for (int i = 0; i < DUNGEON_BENCH_SIGNAL_TOKEN_LEN; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return s[DUNGEON_BENCH_SIGNAL_TOKEN_LEN] == '\0';
}

/* Strict parse of one complete request line.  Returns 1 and copies the
 * token only for exact schema + 64 lowercase hex + single trailing '\n'. */
static int db_signal_parse_request(const char *buf, size_t len, char *token_out)
{
    static const char schema[] = DUNGEON_BENCH_SIGNAL_SCHEMA;
    const size_t slen = sizeof schema - 1;
    const size_t want = slen + 1 + DUNGEON_BENCH_SIGNAL_TOKEN_LEN + 1;
    if (!buf || !token_out || len != want) return 0;
    if (memcmp(buf, schema, slen) != 0) return 0;
    if (buf[slen] != ' ') return 0;
    const char *tok = buf + slen + 1;
    for (int i = 0; i < DUNGEON_BENCH_SIGNAL_TOKEN_LEN; i++) {
        char c = tok[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    if (tok[DUNGEON_BENCH_SIGNAL_TOKEN_LEN] != '\n') return 0;
    memcpy(token_out, tok, DUNGEON_BENCH_SIGNAL_TOKEN_LEN);
    token_out[DUNGEON_BENCH_SIGNAL_TOKEN_LEN] = '\0';
    return 1;
}

static int db_signal_read_request(const char *path, char *token_out)
{
    if (!path || !token_out) return 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    char buf[DUNGEON_BENCH_SIGNAL_LINE_MAX + 1];
    size_t n = fread(buf, 1, sizeof buf, fp);
    int err = ferror(fp);
    fclose(fp);
    if (err || n > DUNGEON_BENCH_SIGNAL_LINE_MAX) return 0;
    return db_signal_parse_request(buf, n, token_out);
}

static int db_signal_init(dungeon_bench_signal_t *s,
                          const char *req_path,
                          const char *tmp_path,
                          const char *done_path)
{
    if (!s) return 0;
    memset(s, 0, sizeof *s);
    if (!db_signal_read_request(req_path, s->token)) return 0;
    s->enabled = 1;
    /* A response from an earlier launch must never be visible to this one. */
    if (tmp_path) (void)remove(tmp_path);
    if (done_path) (void)remove(done_path);
    return 1;
}

static int db_signal_write_atomic(const char *tmp_path,
                                  const char *done_path,
                                  const char *data,
                                  size_t len)
{
    if (!tmp_path || !done_path || !data || len == 0) return 0;
#ifdef DUNGEON_BENCH_SIGNAL_TEST_HOOKS
    dungeon_bench_signal_test_before_write(tmp_path);
#endif
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return 0;
    int ok = fwrite(data, 1, len, fp) == len;
    if (ok && fflush(fp) != 0) ok = 0;
    if (fclose(fp) != 0) ok = 0;
    if (!ok) {
        (void)remove(tmp_path);
        return 0;
    }
#ifdef DUNGEON_BENCH_SIGNAL_TEST_HOOKS
    dungeon_bench_signal_test_before_rename(tmp_path, done_path);
#endif
    if (rename(tmp_path, done_path) != 0) {
        /* Some FAT implementations refuse rename over an existing entry.  The
         * temporary file is already complete, so removing the stale name and
         * retrying never exposes a partial final file. */
        (void)remove(done_path);
        if (rename(tmp_path, done_path) != 0) {
            (void)remove(tmp_path);
            return 0;
        }
    }
    return 1;
}

static int db_signal_publish(dungeon_bench_signal_t *s,
                             const char *tmp_path,
                             const char *done_path,
                             unsigned last_frame,
                             int targets,
                             int targets_emitted,
                             int aborted,
                             int stopped)
{
    if (!s || !s->enabled || s->published) return 0;
    if (!db_signal_token_valid(s->token) || targets <= 0 || targets_emitted < 0 ||
        targets_emitted > targets || last_frame == 0) return 0;
    char line[DUNGEON_BENCH_SIGNAL_LINE_MAX + 1];
    int n = snprintf(line, sizeof line,
                     DUNGEON_BENCH_SIGNAL_SCHEMA " %s complete %u %d %d %d %d\n",
                     s->token, last_frame, targets, targets_emitted,
                     aborted ? 1 : 0, stopped ? 1 : 0);
    if (n <= 0 || (size_t)n >= sizeof line) return 0;
    if (!db_signal_write_atomic(tmp_path, done_path, line, (size_t)n)) return 0;
    s->published = 1;
    return 1;
}

#endif /* OPENRECET_DUNGEON_BENCH_SIGNAL_H */
