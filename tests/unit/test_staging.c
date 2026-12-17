/*
 * test_staging.c - staging directory, receive checks, streaming out (M3).
 * Runs in its own temp directory, because STAGING_DIR is relative.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "staging.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

static staged_file_t files[MAX_INPUTS];
static staging_rx_t rx;

static int exists(const char *path)
{
    struct stat st;

    return lstat(path, &st) == 0;
}

static void touch(const char *path)
{
    FILE *f = fopen(path, "w");

    CHECK(f != NULL);
    if (f)
        fclose(f);
}

static int begin(const char *name, uint32_t size)
{
    uint8_t p[512];
    size_t n = strlen(name);

    put_u32(p, size);
    put_u16(p + 4, (uint16_t)n);
    memcpy(p + 6, name, n);
    return staging_rx_begin(&rx, p, 6 + n);
}

static int data(const char *s)
{
    return staging_rx_data(&rx, (const uint8_t *)s, strlen(s));
}

static void start(uint32_t job_id, uint16_t n_files)
{
    CHECK(staging_create(job_id, "CMD=ls\n", 7) == 0);
    staging_rx_init(&rx, job_id, n_files, files);
}

static void finish(uint32_t job_id)
{
    staging_rx_abort(&rx);
    staging_cleanup(job_id);
}

static void test_names(void)
{
    char longest[MAX_FILENAME + 2];

    memset(longest, 'a', sizeof longest);
    CHECK(staging_name_ok((const uint8_t *)"a.txt", 5));
    CHECK(staging_name_ok((const uint8_t *)"...", 3));
    CHECK(staging_name_ok((const uint8_t *)".x", 2));
    CHECK(staging_name_ok((const uint8_t *)longest, MAX_FILENAME));
    CHECK(!staging_name_ok((const uint8_t *)longest, MAX_FILENAME + 1));
    CHECK(!staging_name_ok((const uint8_t *)"", 0));
    CHECK(!staging_name_ok((const uint8_t *)".", 1));
    CHECK(!staging_name_ok((const uint8_t *)"..", 2));
    CHECK(!staging_name_ok((const uint8_t *)"../x", 4));
    CHECK(!staging_name_ok((const uint8_t *)"/etc/x", 6));
    CHECK(!staging_name_ok((const uint8_t *)"a\0b", 3));
}

static void test_receive(void)
{
    static uint8_t big[CHUNK_SIZE + 1];

    start(1, 2);
    CHECK(!staging_rx_done(&rx));
    CHECK(data("x") == ERR_BAD_PAYLOAD); /* no FILE_BEGIN yet */
    CHECK(begin("a", 5) == ERR_NONE);
    CHECK(begin("b", 0) == ERR_BAD_PAYLOAD); /* "a" is unfinished */
    CHECK(data("hel") == ERR_NONE);
    CHECK(data("") == ERR_BAD_PAYLOAD);
    CHECK(data("lo!") == ERR_BAD_PAYLOAD); /* more than declared */
    CHECK(data("lo") == ERR_NONE);
    CHECK(!staging_rx_done(&rx));
    CHECK(begin("empty", 0) == ERR_NONE);
    CHECK(staging_rx_done(&rx));
    CHECK(begin("extra", 0) == ERR_BAD_PAYLOAD);
    CHECK(exists("staging/1/a") && exists("staging/1/empty"));
    CHECK(files[0].size == 5 && strcmp(files[1].name, "empty") == 0);
    finish(1);
    CHECK(!exists("staging/1"));

    start(2, 3);
    CHECK(begin("a", 0) == ERR_NONE);
    CHECK(begin("a", 0) == ERR_BAD_PAYLOAD);        /* duplicate */
    CHECK(begin("task.cfg", 0) == ERR_BAD_PAYLOAD); /* taken */
    CHECK(begin("../up", 0) == ERR_BAD_PAYLOAD);
    CHECK(begin("big", MAX_INPUT_FILE + 1) == ERR_TOO_LARGE);
    CHECK(staging_rx_begin(&rx, big, 3) == ERR_BAD_PAYLOAD); /* too short */
    CHECK(begin("big", MAX_INPUT_FILE) == ERR_NONE);
    CHECK(staging_rx_data(&rx, big, sizeof big) == ERR_BAD_PAYLOAD);
    finish(2);
    CHECK(!exists("staging/2"));
}

static void test_leftovers(void)
{
    mkdir("staging/12", 0700);
    touch("staging/12/task.cfg");
    mkdir("staging/notes", 0700);
    mkdir("staging/007", 0700);
    touch("staging/99"); /* a file, not a job directory */
    mkdir("outside", 0700);
    touch("outside/keep");
    CHECK(symlink("../outside", "staging/5") == 0);

    CHECK(staging_init() == 0);
    CHECK(!exists("staging/12"));
    CHECK(exists("staging/notes") && exists("staging/007"));
    CHECK(exists("staging/99") && exists("outside/keep"));
}

/* Stream a job into a socketpair and check the packets that come out. */
static void test_send(void)
{
    uint8_t b[512];
    staging_tx_t tx;
    pkt_header_t h;
    size_t off = 0;
    ssize_t n;
    int sv[2];
    conn_t *c;

    start(3, 2);
    CHECK(begin("a", 5) == ERR_NONE && data("hello") == ERR_NONE);
    CHECK(begin("empty", 0) == ERR_NONE);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    c = conn_add(sv[0], "test");

    staging_tx_start(&tx, 3);
    CHECK(staging_send_job(&tx, files, 2, c) == 0 && !tx.active);
    conn_on_writable(c, NULL);
    n = read(sv[1], b, sizeof b);

    CHECK(pkt_header_decode(b, &h) == ERR_NONE);
    CHECK(h.type == MSG_JOB_ASSIGN && h.job_id == 3 && h.payload_len == 13);
    CHECK(get_u16(b + 16) == 2 && get_u32(b + 18) == 7);
    CHECK(memcmp(b + 22, "CMD=ls\n", 7) == 0);
    off += PKT_HEADER_SIZE + h.payload_len;
    CHECK(pkt_header_decode(b + off, &h) == ERR_NONE);
    CHECK(h.type == MSG_FILE_BEGIN && get_u32(b + off + 16) == 5);
    off += PKT_HEADER_SIZE + h.payload_len;
    CHECK(pkt_header_decode(b + off, &h) == ERR_NONE);
    CHECK(h.type == MSG_FILE_DATA && memcmp(b + off + 16, "hello", 5) == 0);
    off += PKT_HEADER_SIZE + h.payload_len;
    CHECK(pkt_header_decode(b + off, &h) == ERR_NONE);
    CHECK(h.type == MSG_FILE_BEGIN && get_u32(b + off + 16) == 0);
    off += PKT_HEADER_SIZE + h.payload_len;
    CHECK(n == (ssize_t)off);

    CHECK(unlink("staging/3/a") == 0); /* file vanished: report it */
    staging_tx_start(&tx, 3);
    CHECK(staging_send_job(&tx, files, 2, c) == -1);
    staging_tx_stop(&tx);

    conn_free(c);
    close(sv[1]);
    finish(3);
}

int main(void)
{
    char dir[] = "/tmp/lantasker-test.XXXXXX";

    if (!mkdtemp(dir) || chdir(dir) != 0) {
        perror("mkdtemp");
        return 1;
    }
    CHECK(staging_init() == 0);
    test_names();
    test_receive();
    test_send();
    test_leftovers();

    unlink("staging/5");
    unlink("staging/99");
    rmdir("staging/notes");
    rmdir("staging/007");
    rmdir("staging");
    unlink("outside/keep");
    rmdir("outside");
    if (chdir("/") == 0)
        CHECK(rmdir(dir) == 0);

    if (failures == 0)
        printf("test_staging: ok\n");
    return failures != 0;
}
