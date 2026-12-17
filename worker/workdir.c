/*
 * workdir.c - per-job temporary directory (M4).
 *
 * Files travel server -> worker as FILE_BEGIN{u32 size, str name} followed by
 * FILE_DATA chunks until size bytes have arrived (docs/protocol.md 4).
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE   /* macOS hides mkdtemp() under strict POSIX */
#endif

#include "workdir.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"
#include "shim.h"

#define WORKDIR_PATH_MAX 1024

int workdir_create(char *path_out, size_t size)
{
    if (size < sizeof WORKDIR_TEMPLATE)
        return -1;
    strcpy(path_out, WORKDIR_TEMPLATE);
    if (!mkdtemp(path_out)) {
        perror("worker: mkdtemp");
        return -1;
    }
    return 0;
}

/* Bare file name only: no '/', not "." or "..", 1..MAX_FILENAME bytes. */
static int name_ok(const uint8_t *name, size_t len)
{
    if (len == 0 || len > MAX_FILENAME)
        return 0;
    if (memchr(name, '/', len) || memchr(name, '\0', len))
        return 0;
    if ((len == 1 && name[0] == '.') ||
        (len == 2 && name[0] == '.' && name[1] == '.'))
        return 0;
    return 1;
}

static int write_all(int fd, const uint8_t *p, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, p, len);

        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int receive_one(int fd, uint32_t job_id, const char *dir)
{
    char path[WORKDIR_PATH_MAX];
    pkt_header_t h;
    uint8_t *p = NULL;
    uint32_t size, got = 0;
    uint16_t name_len;
    int out;

    if (wrk_recv_packet(fd, &h, &p) != WRK_OK)
        return -1;
    if (h.type != MSG_FILE_BEGIN || h.job_id != job_id || h.payload_len < 6) {
        fprintf(stderr, "worker: expected FILE_BEGIN, got %s\n",
                proto_type_name(h.type));
        free(p);
        return -1;
    }
    size = get_u32(p);
    name_len = get_u16(p + 4);
    if (6u + name_len != h.payload_len || !name_ok(p + 6, name_len)) {
        fprintf(stderr, "worker: bad file name in FILE_BEGIN\n");
        free(p);
        return -1;
    }
    if (size > MAX_INPUT_FILE) {
        fprintf(stderr, "worker: input file too large\n");
        free(p);
        return -1;
    }
    snprintf(path, sizeof path, "%s/%.*s", dir, (int)name_len,
             (const char *)(p + 6));
    free(p);

    out = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        perror("worker: open input file");
        return -1;
    }

    while (got < size) {
        if (wrk_recv_packet(fd, &h, &p) != WRK_OK)
            goto fail;
        if (h.type != MSG_FILE_DATA || h.job_id != job_id ||
            h.payload_len == 0 || h.payload_len > size - got) {
            fprintf(stderr, "worker: bad FILE_DATA\n");
            free(p);
            goto fail;
        }
        if (write_all(out, p, h.payload_len) != 0) {
            perror("worker: write input file");
            free(p);
            goto fail;
        }
        got += h.payload_len;
        free(p);
    }
    close(out);
    return 0;

fail:
    close(out);
    return -1;
}

int workdir_receive_files(int fd, uint32_t job_id, const char *dir,
                          uint16_t n_files)
{
    for (uint16_t i = 0; i < n_files; i++)
        if (receive_one(fd, job_id, dir) != 0)
            return -1;
    return 0;
}

int workdir_cleanup(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int rc = 0;

    if (!d)
        return -1;
    /* Inputs are flat, but the command may create subdirectories too. */
    while ((e = readdir(d)) != NULL) {
        char path[WORKDIR_PATH_MAX];
        struct stat st;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (workdir_cleanup(path) != 0)
                rc = -1;
        } else if (unlink(path) != 0) {
            rc = -1;
        }
    }
    closedir(d);
    if (rmdir(dir) != 0)
        rc = -1;
    return rc;
}
