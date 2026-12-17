/*
 * conn.c - non-blocking packet framing over TCP (M3). See conn.h.
 */
#include "conn.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "shim.h"

#define READ_SIZE 65536

static conn_t *table[MAX_CONNS];
static int table_count;
static uint32_t next_serial = 1;

int64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- table -------------------------------------------------------------- */

conn_t *conn_add(int fd, const char *peer)
{
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t *c;

        if (table[i])
            continue;
        c = calloc(1, sizeof *c);
        if (!c)
            return NULL;
        c->fd = fd;
        c->serial = next_serial++;
        if (next_serial == 0) /* 0 means "no connection" */
            next_serial = 1;
        c->deadline_ms = now_ms() + CONN_HELLO_MS;
        snprintf(c->peer, sizeof c->peer, "%s", peer);
        table[i] = c;
        table_count++;
        return c;
    }
    return NULL;
}

conn_t *conn_at(int slot)
{
    return slot >= 0 && slot < MAX_CONNS ? table[slot] : NULL;
}

conn_t *conn_find(uint32_t serial)
{
    if (serial == 0)
        return NULL;
    for (int i = 0; i < MAX_CONNS; i++) {
        if (table[i] && table[i]->serial == serial)
            return table[i]->state == CONN_OPEN ? table[i] : NULL;
    }
    return NULL;
}

int conn_count(void)
{
    return table_count;
}

void conn_free(conn_t *c)
{
    for (int i = 0; i < MAX_CONNS; i++) {
        if (table[i] == c) {
            table[i] = NULL;
            table_count--;
            break;
        }
    }
    close(c->fd);
    free(c->in);
    free(c->out);
    free(c);
}

/* ---- sending ------------------------------------------------------------ */

size_t conn_pending(const conn_t *c)
{
    return c->out_len;
}

/* Make room for n more output bytes. */
static int out_reserve(conn_t *c, size_t n)
{
    size_t cap;
    uint8_t *p;

    if (c->out_off + c->out_len + n <= c->out_cap)
        return 0;
    if (c->out_off > 0) {
        memmove(c->out, c->out + c->out_off, c->out_len);
        c->out_off = 0;
        if (c->out_len + n <= c->out_cap)
            return 0;
    }
    cap = c->out_cap ? c->out_cap : 1024;
    while (cap < c->out_len + n)
        cap *= 2;
    p = realloc(c->out, cap);
    if (!p)
        return -1;
    c->out = p;
    c->out_cap = cap;
    return 0;
}

int conn_send2(conn_t *c, uint8_t type, uint32_t job_id,
               const void *a, size_t a_len, const void *b, size_t b_len)
{
    size_t len = a_len + b_len;
    pkt_header_t h;
    uint8_t *p;

    if (c->state != CONN_OPEN || len > MAX_PAYLOAD)
        return -1;
    if (out_reserve(c, PKT_HEADER_SIZE + len) != 0) {
        SRV_LOG("%s: out of memory, dropping connection", c->peer);
        c->state = CONN_DEAD;
        return -1;
    }

    p = c->out + c->out_off + c->out_len;
    pkt_header_init(&h, type, job_id, (uint32_t)len);
    pkt_header_encode(&h, p);
    if (a_len > 0)
        memcpy(p + PKT_HEADER_SIZE, a, a_len);
    if (b_len > 0)
        memcpy(p + PKT_HEADER_SIZE + a_len, b, b_len);
    pkt_header_set_crc(p, srv_crc32(0, p, PKT_HEADER_SIZE + len));
    c->out_len += PKT_HEADER_SIZE + len;
    return 0;
}

int conn_send(conn_t *c, uint8_t type, uint32_t job_id,
              const void *payload, size_t len)
{
    return conn_send2(c, type, job_id, payload, len, NULL, 0);
}

int conn_send_ack(conn_t *c, uint8_t acked_type, uint32_t job_id, uint32_t id)
{
    uint8_t p[5];

    put_u8(p, acked_type);
    put_u32(p + 1, id);
    return conn_send(c, MSG_ACK, job_id, p, sizeof p);
}

int conn_send_error(conn_t *c, uint8_t failed_type, uint32_t job_id,
                    uint16_t code, const char *msg)
{
    uint8_t p[5];
    size_t n = strlen(msg);

    SRV_LOG("%s: ERROR %s for %s: %s", c->peer, proto_error_name(code),
            proto_type_name(failed_type), msg);
    put_u8(p, failed_type);
    put_u16(p + 1, code);
    put_u16(p + 3, (uint16_t)n);
    return conn_send2(c, MSG_ERROR, job_id, p, sizeof p, msg, n);
}

/*
 * Closing while unread input is waiting makes TCP send a reset, and the peer
 * could then lose the ERROR. So: flush, shut down our side, and discard input
 * until the peer closes too (bounded by CONN_LINGER_MS).
 */
void conn_close_flushed(conn_t *c)
{
    if (c->state != CONN_OPEN)
        return;
    c->state = CONN_FLUSHING;
    c->deadline_ms = now_ms() + CONN_LINGER_MS;
}

void conn_reject(conn_t *c, uint8_t failed_type, uint32_t job_id,
                 uint16_t code, const char *msg)
{
    if (c->state != CONN_OPEN)
        return;
    (void)conn_send_error(c, failed_type, job_id, code, msg);
    conn_close_flushed(c); /* no-op if sending ran out of memory */
}

/* ---- receiving ---------------------------------------------------------- */

static int packet_crc_ok(const uint8_t *raw, const uint8_t *payload,
                         const pkt_header_t *h)
{
    uint8_t hdr[PKT_HEADER_SIZE];
    uint32_t crc;

    memcpy(hdr, raw, sizeof hdr);
    pkt_header_set_crc(hdr, 0);
    crc = srv_crc32(0, hdr, sizeof hdr);
    return srv_crc32(crc, payload, h->payload_len) == h->crc32;
}

/* Handle every complete packet in the input buffer. */
static void process_input(conn_t *c, conn_packet_fn fn)
{
    size_t off = 0;

    /* Above the high-water mark, wait: POLLOUT calls this again. */
    while (c->state == CONN_OPEN && conn_pending(c) <= CONN_HIGH_WATER) {
        const uint8_t *raw = c->in + off;
        const uint8_t *payload;
        pkt_header_t h;
        int rc;

        if (c->in_len - off < PKT_HEADER_SIZE)
            break;
        rc = pkt_header_decode(raw, &h);
        if (rc == ERR_TOO_LARGE) {
            conn_reject(c, h.type, h.job_id, ERR_TOO_LARGE,
                        "payload over MAX_PAYLOAD");
            break;
        }
        if (rc != ERR_NONE) { /* stream untrusted: close without a reply */
            SRV_LOG("%s: %s, closing", c->peer,
                    proto_error_name((uint16_t)rc));
            c->state = CONN_DEAD;
            break;
        }
        if (c->in_len - off - PKT_HEADER_SIZE < h.payload_len)
            break;
        payload = raw + PKT_HEADER_SIZE;
        off += PKT_HEADER_SIZE + h.payload_len;

        if (!packet_crc_ok(raw, payload, &h)) {
            conn_reject(c, h.type, h.job_id, ERR_BAD_CRC, "CRC mismatch");
            break;
        }
        if (!proto_type_known(h.type)) {
            conn_send_error(c, h.type, h.job_id, ERR_BAD_TYPE,
                            "unknown message type");
            continue;
        }
        fn(c, &h, payload);
    }

    if (off > 0) {
        c->in_len -= off;
        memmove(c->in, c->in + off, c->in_len);
    }
}

static int in_append(conn_t *c, const uint8_t *p, size_t n)
{
    if (c->in_len + n > c->in_cap) {
        size_t cap = c->in_cap ? c->in_cap : 1024;
        uint8_t *q;

        while (cap < c->in_len + n)
            cap *= 2;
        q = realloc(c->in, cap);
        if (!q)
            return -1;
        c->in = q;
        c->in_cap = cap;
    }
    memcpy(c->in + c->in_len, p, n);
    c->in_len += n;
    return 0;
}

/* One recv() per call, so a fast uploader cannot starve other connections. */
void conn_on_readable(conn_t *c, conn_packet_fn fn)
{
    static uint8_t buf[READ_SIZE];
    ssize_t n;

    if (c->state == CONN_DEAD)
        return;
    n = recv(c->fd, buf, sizeof buf, 0);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            c->state = CONN_DEAD;
        return;
    }
    if (n == 0) {
        c->state = CONN_DEAD;
        return;
    }
    if (c->state != CONN_OPEN)
        return; /* closing: discard */
    if (in_append(c, buf, (size_t)n) != 0) {
        SRV_LOG("%s: out of memory, dropping connection", c->peer);
        c->state = CONN_DEAD;
        return;
    }
    process_input(c, fn);
}

void conn_on_writable(conn_t *c, conn_packet_fn fn)
{
    while (c->state != CONN_DEAD && c->out_len > 0) {
        ssize_t n = send(c->fd, c->out + c->out_off, c->out_len, MSG_NOSIGNAL);

        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                c->state = CONN_DEAD;
            break;
        }
        c->out_off += (size_t)n;
        c->out_len -= (size_t)n;
    }
    if (c->out_len == 0)
        c->out_off = 0;

    if (c->state == CONN_FLUSHING && c->out_len == 0) {
        shutdown(c->fd, SHUT_WR);
        c->state = CONN_LINGER;
    }
    process_input(c, fn); /* packets held back by the high-water mark */
}

short conn_events(const conn_t *c)
{
    short ev = 0;

    if (c->state != CONN_OPEN || conn_pending(c) <= CONN_HIGH_WATER)
        ev |= POLLIN;
    if (c->out_len > 0 || c->state == CONN_FLUSHING)
        ev |= POLLOUT;
    return ev;
}

/* ---- wire helpers ------------------------------------------------------- */

int wire_get_str(const uint8_t *buf, size_t len, size_t *off,
                 const uint8_t **s, uint16_t *s_len)
{
    uint16_t n;

    if (len < *off || len - *off < 2)
        return -1;
    n = get_u16(buf + *off);
    if (len - *off - 2 < n)
        return -1;
    *s = buf + *off + 2;
    *s_len = n;
    *off += 2u + n;
    return 0;
}
