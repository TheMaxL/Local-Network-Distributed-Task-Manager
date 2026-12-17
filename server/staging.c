/*
 * staging.c - on-disk staging of task.cfg and input files (M3). See staging.h.
 */
#include "staging.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH_SIZE 1024

static int job_path(char *out, uint32_t job_id, const char *name)
{
    int n = snprintf(out, PATH_SIZE, "%s/%lu%s%s", STAGING_DIR,
                     (unsigned long)job_id, name ? "/" : "", name ? name : "");

    return n > 0 && n < PATH_SIZE ? 0 : -1;
}

static int write_all(int fd, const uint8_t *p, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, p, len);

        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int read_all(int fd, uint8_t *p, size_t len)
{
    while (len > 0) {
        ssize_t n = read(fd, p, len);

        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

/* O_EXCL rejects duplicate names, including an input called task.cfg. */
static int create_file(uint32_t job_id, const char *name)
{
    char path[PATH_SIZE];

    if (job_path(path, job_id, name) != 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                0600);
}

/* ---- directories -------------------------------------------------------- */

void staging_cleanup(uint32_t job_id)
{
    char dir[PATH_SIZE];
    struct dirent *e;
    DIR *d;

    if (job_path(dir, job_id, NULL) != 0)
        return;
    d = opendir(dir);
    if (!d)
        return;
    while ((e = readdir(d)) != NULL) { /* flat: we never create subdirs */
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        (void)unlinkat(dirfd(d), e->d_name, 0);
    }
    closedir(d);
    if (rmdir(dir) != 0)
        SRV_LOG("cannot remove %s: %s", dir, strerror(errno));
}

/* A name we could have created: decimal u32, no leading zero. 0 if not. */
static uint32_t parse_job_dir(const char *s)
{
    uint64_t v = 0;

    if (*s < '1' || *s > '9')
        return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9')
            return 0;
        v = v * 10 + (uint64_t)(*s - '0');
        if (v > UINT32_MAX)
            return 0;
    }
    return (uint32_t)v;
}

void staging_cleanup_all(void)
{
    struct dirent *e;
    DIR *d = opendir(STAGING_DIR);

    if (!d)
        return;
    while ((e = readdir(d)) != NULL) {
        uint32_t id = parse_job_dir(e->d_name);
        struct stat st;

        if (id != 0 &&
            fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(st.st_mode))
            staging_cleanup(id);
    }
    closedir(d);
}

int staging_init(void)
{
    if (mkdir(STAGING_DIR, 0700) != 0 && errno != EEXIST) {
        SRV_LOG("cannot create %s: %s", STAGING_DIR, strerror(errno));
        return -1;
    }
    staging_cleanup_all(); /* job ids restart at 1 */
    return 0;
}

int staging_create(uint32_t job_id, const void *cfg, size_t cfg_len)
{
    char dir[PATH_SIZE];
    int fd, rc;

    if (job_path(dir, job_id, NULL) != 0 || mkdir(dir, 0700) != 0) {
        SRV_LOG("cannot create staging for job %lu: %s",
                (unsigned long)job_id, strerror(errno));
        return -1;
    }
    fd = create_file(job_id, STAGING_CFG_NAME);
    if (fd < 0) {
        staging_cleanup(job_id);
        return -1;
    }
    rc = write_all(fd, cfg, cfg_len);
    if (close(fd) != 0)
        rc = -1;
    if (rc != 0)
        staging_cleanup(job_id);
    return rc;
}

int staging_name_ok(const uint8_t *name, size_t len)
{
    if (len == 0 || len > MAX_FILENAME)
        return 0;
    if (memchr(name, '/', len) || memchr(name, 0, len))
        return 0;
    if (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.')))
        return 0;
    return 1;
}

/* ---- receive ------------------------------------------------------------ */

void staging_rx_init(staging_rx_t *rx, uint32_t job_id, uint16_t n_files,
                     staged_file_t *files)
{
    memset(rx, 0, sizeof *rx);
    rx->job_id = job_id;
    rx->n_files = n_files;
    rx->files = files;
    rx->fd = -1;
}

void staging_rx_abort(staging_rx_t *rx)
{
    if (rx->fd >= 0)
        close(rx->fd);
    rx->fd = -1;
}

int staging_rx_done(const staging_rx_t *rx)
{
    return rx->n_begun == rx->n_files && rx->fd < 0;
}

static int rx_finish_file(staging_rx_t *rx)
{
    int rc = close(rx->fd);

    rx->fd = -1;
    return rc == 0 ? ERR_NONE : ERR_SERVER_FULL;
}

int staging_rx_begin(staging_rx_t *rx, const uint8_t *payload, size_t len)
{
    const uint8_t *name;
    uint16_t name_len;
    staged_file_t *f;
    size_t off = 4;

    if (rx->fd >= 0 || rx->n_begun >= rx->n_files) /* previous one unfinished */
        return ERR_BAD_PAYLOAD;
    if (wire_get_str(payload, len, &off, &name, &name_len) != 0 || off != len)
        return ERR_BAD_PAYLOAD;
    if (!staging_name_ok(name, name_len))
        return ERR_BAD_PAYLOAD;
    if (get_u32(payload) > MAX_INPUT_FILE)
        return ERR_TOO_LARGE;

    f = &rx->files[rx->n_begun];
    memcpy(f->name, name, name_len);
    f->name[name_len] = '\0';
    f->size = get_u32(payload);

    rx->fd = create_file(rx->job_id, f->name);
    if (rx->fd < 0)
        return errno == EEXIST ? ERR_BAD_PAYLOAD : ERR_SERVER_FULL;
    rx->n_begun++;
    rx->left = f->size;
    return rx->left == 0 ? rx_finish_file(rx) : ERR_NONE;
}

int staging_rx_data(staging_rx_t *rx, const uint8_t *payload, size_t len)
{
    if (rx->fd < 0 || len == 0 || len > CHUNK_SIZE || len > rx->left)
        return ERR_BAD_PAYLOAD;
    if (write_all(rx->fd, payload, len) != 0)
        return ERR_SERVER_FULL;
    rx->left -= (uint32_t)len;
    return rx->left == 0 ? rx_finish_file(rx) : ERR_NONE;
}

/* ---- stream to worker --------------------------------------------------- */

void staging_tx_start(staging_tx_t *tx, uint32_t job_id)
{
    memset(tx, 0, sizeof *tx);
    tx->active = 1;
    tx->job_id = job_id;
    tx->fd = -1;
}

void staging_tx_stop(staging_tx_t *tx)
{
    if (tx->active && tx->fd >= 0)
        close(tx->fd);
    tx->fd = -1;
    tx->active = 0;
}

/* Open a staged file and check it still has the size we recorded. */
static int open_staged(uint32_t job_id, const char *name, uint32_t *size,
                       int check_size)
{
    char path[PATH_SIZE];
    struct stat st;
    int fd;

    if (job_path(path, job_id, name) != 0)
        return -1;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        (check_size && st.st_size != (off_t)*size)) {
        close(fd);
        return -1;
    }
    if (!check_size)
        *size = st.st_size > MAX_CFG_SIZE ? MAX_CFG_SIZE + 1u
                                          : (uint32_t)st.st_size;
    return fd;
}

static int send_assign(staging_tx_t *tx, uint16_t n_files, conn_t *c)
{
    uint8_t p[6 + MAX_CFG_SIZE];
    uint32_t size = 0;
    int fd = open_staged(tx->job_id, STAGING_CFG_NAME, &size, 0);
    int rc;

    if (fd < 0)
        return -1;
    rc = size <= MAX_CFG_SIZE ? read_all(fd, p + 6, size) : -1;
    close(fd);
    if (rc != 0)
        return -1;
    put_u16(p, n_files);
    put_u32(p + 2, size);
    conn_send(c, MSG_JOB_ASSIGN, tx->job_id, p, 6u + size);
    tx->assign_sent = 1;
    return 0;
}

int staging_send_job(staging_tx_t *tx, const staged_file_t *files,
                     uint16_t n_files, conn_t *c)
{
    static uint8_t chunk[CHUNK_SIZE];

    while (tx->active && c->state == CONN_OPEN &&
           conn_pending(c) < CONN_LOW_WATER) {
        if (!tx->assign_sent) {
            if (send_assign(tx, n_files, c) != 0)
                return -1;
        } else if (tx->fd >= 0) {
            uint32_t n = tx->left < CHUNK_SIZE ? tx->left : CHUNK_SIZE;

            if (n > 0) {
                if (read_all(tx->fd, chunk, n) != 0)
                    return -1;
                conn_send(c, MSG_FILE_DATA, tx->job_id, chunk, n);
                tx->left -= n;
            }
            if (tx->left == 0) {
                close(tx->fd);
                tx->fd = -1;
            }
        } else if (tx->next < n_files) {
            const staged_file_t *f = &files[tx->next];
            size_t name_len = strlen(f->name);
            uint8_t p[6];

            tx->left = f->size;
            tx->fd = open_staged(tx->job_id, f->name, &tx->left, 1);
            if (tx->fd < 0)
                return -1;
            put_u32(p, f->size);
            put_u16(p + 4, (uint16_t)name_len);
            conn_send2(c, MSG_FILE_BEGIN, tx->job_id, p, sizeof p, f->name,
                       name_len);
            tx->next++;
        } else {
            tx->active = 0;
        }
    }
    return 0;
}
