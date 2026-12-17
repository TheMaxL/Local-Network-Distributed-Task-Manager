/*
 * test_conn.c - non-blocking framing, CRC and close handling (M3).
 */
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "conn.h"
#include "shim.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

static int peer; /* the other end of the socketpair */
static int got;
static pkt_header_t last;
static uint8_t last_payload[64];
static size_t reply_size; /* if set, on_packet answers with this many bytes */

static void on_packet(conn_t *c, const pkt_header_t *h, const uint8_t *p)
{
    static uint8_t reply[MAX_PAYLOAD];

    got++;
    last = *h;
    if (h->payload_len <= sizeof last_payload)
        memcpy(last_payload, p, h->payload_len);
    if (reply_size)
        conn_send(c, MSG_LIST_RESP, 0, reply, reply_size);
}

static conn_t *setup(void)
{
    int sv[2];

    got = 0;
    reply_size = 0;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(fcntl(sv[0], F_SETFL, O_NONBLOCK) == 0);
    CHECK(fcntl(sv[1], F_SETFL, O_NONBLOCK) == 0);
    peer = sv[1];
    return conn_add(sv[0], "test");
}

static void teardown(conn_t *c)
{
    conn_free(c);
    close(peer);
    CHECK(conn_count() == 0);
}

static size_t make_packet(uint8_t *out, uint8_t type, const void *p, size_t n)
{
    pkt_header_t h;

    pkt_header_init(&h, type, 7, (uint32_t)n);
    pkt_header_encode(&h, out);
    if (n)
        memcpy(out + PKT_HEADER_SIZE, p, n);
    pkt_header_set_crc(out, srv_crc32(0, out, PKT_HEADER_SIZE + n));
    return PKT_HEADER_SIZE + n;
}

static void feed(conn_t *c, const uint8_t *p, size_t n)
{
    CHECK(write(peer, p, n) == (ssize_t)n);
    conn_on_readable(c, on_packet);
}

/* Read one reply from the peer side and return its ERROR code, or -1. */
static int read_error(conn_t *c)
{
    uint8_t b[256];
    pkt_header_t h;
    ssize_t n;

    conn_on_writable(c, on_packet);
    n = read(peer, b, sizeof b);
    if (n < (ssize_t)PKT_HEADER_SIZE + 5 ||
        pkt_header_decode(b, &h) != ERR_NONE || h.type != MSG_ERROR)
        return -1;
    return get_u16(b + PKT_HEADER_SIZE + 1);
}

static void test_split_and_batched(void)
{
    conn_t *c = setup();
    uint8_t b[128];
    size_t n = make_packet(b, MSG_HELLO, "abc", 3);

    for (size_t i = 0; i < n; i++) {
        CHECK(got == 0);
        feed(c, b + i, 1);
    }
    CHECK(got == 1 && last.type == MSG_HELLO && last.job_id == 7);
    CHECK(last.payload_len == 3 && memcmp(last_payload, "abc", 3) == 0);

    n = make_packet(b, MSG_LIST_REQ, NULL, 0);
    n += make_packet(b + n, MSG_STATUS_REQ, NULL, 0);
    n += make_packet(b + n, MSG_CANCEL_REQ, NULL, 0);
    feed(c, b, n - 1); /* two whole packets and most of a third */
    CHECK(got == 3 && last.type == MSG_STATUS_REQ);
    feed(c, b + n - 1, 1);
    CHECK(got == 4 && last.type == MSG_CANCEL_REQ);
    CHECK(c->state == CONN_OPEN);
    teardown(c);
}

static void test_errors(void)
{
    uint8_t b[128];
    conn_t *c;
    size_t n;

    c = setup(); /* corrupt payload: ERROR, then close */
    n = make_packet(b, MSG_HELLO, "abc", 3);
    b[n - 1] ^= 1;
    feed(c, b, n);
    CHECK(got == 0 && c->state == CONN_FLUSHING);
    CHECK(read_error(c) == ERR_BAD_CRC);
    CHECK(c->state == CONN_LINGER);
    CHECK(read(peer, b, sizeof b) == 0); /* we shut down our side */
    feed(c, b, 10);                      /* late input is discarded */
    CHECK(c->state == CONN_LINGER && c->deadline_ms != 0);
    shutdown(peer, SHUT_WR);
    conn_on_readable(c, on_packet);
    CHECK(c->state == CONN_DEAD);
    teardown(c);

    c = setup(); /* bad magic: closed without a reply */
    n = make_packet(b, MSG_HELLO, NULL, 0);
    b[0] ^= 1;
    feed(c, b, n);
    CHECK(c->state == CONN_DEAD && conn_pending(c) == 0);
    teardown(c);

    c = setup(); /* bad version: same */
    n = make_packet(b, MSG_HELLO, NULL, 0);
    b[2] = PROTO_VERSION + 1;
    feed(c, b, n);
    CHECK(c->state == CONN_DEAD && conn_pending(c) == 0);
    teardown(c);

    c = setup(); /* oversized length is refused from the header alone */
    make_packet(b, MSG_HELLO, NULL, 0);
    put_u32(b + 8, MAX_PAYLOAD + 1);
    feed(c, b, PKT_HEADER_SIZE);
    CHECK(read_error(c) == ERR_TOO_LARGE && c->state == CONN_LINGER);
    teardown(c);

    c = setup(); /* unknown type: ERROR, connection stays open */
    n = make_packet(b, 0x7F, NULL, 0);
    feed(c, b, n);
    CHECK(got == 0 && read_error(c) == ERR_BAD_TYPE);
    n = make_packet(b, MSG_LIST_REQ, NULL, 0);
    feed(c, b, n);
    CHECK(got == 1 && c->state == CONN_OPEN);
    teardown(c);
}

/* A peer that asks but never reads must not grow our buffer without limit,
 * and its held-back requests must be served once it does read. */
static void test_backpressure(void)
{
    static uint8_t sink[65536];
    conn_t *c = setup();
    uint8_t b[PKT_HEADER_SIZE * 40];
    size_t n = 0;

    reply_size = 100000;
    for (int i = 0; i < 40; i++)
        n += make_packet(b + n, MSG_LIST_REQ, NULL, 0);
    feed(c, b, n);
    CHECK(got < 40);
    CHECK(conn_pending(c) <= CONN_HIGH_WATER + reply_size + PKT_HEADER_SIZE);
    CHECK(!(conn_events(c) & POLLIN) && (conn_events(c) & POLLOUT));

    for (int i = 0; i < 100000 && (got < 40 || conn_pending(c) > 0); i++) {
        conn_on_writable(c, on_packet);
        while (read(peer, sink, sizeof sink) > 0)
            ;
    }
    CHECK(got == 40 && conn_pending(c) == 0);
    CHECK(conn_events(c) == POLLIN);
    teardown(c);
}

static void test_table(void)
{
    conn_t *c = setup();
    uint32_t serial = c->serial;

    CHECK(conn_find(serial) == c && conn_find(0) == NULL);
    c->state = CONN_FLUSHING;
    CHECK(conn_find(serial) == NULL); /* closing: don't send to it */
    CHECK(conn_send(c, MSG_LIST_RESP, 0, NULL, 0) == -1);
    teardown(c);
    CHECK(conn_find(serial) == NULL);
    c = setup();
    CHECK(c->serial != serial); /* the fd repeats, the serial doesn't */
    teardown(c);
}

static void test_wire_str(void)
{
    const uint8_t b[] = {0, 2, 'h', 'i', 0, 9, 'x'};
    const uint8_t *s;
    uint16_t n;
    size_t off = 0;

    CHECK(wire_get_str(b, sizeof b, &off, &s, &n) == 0);
    CHECK(n == 2 && memcmp(s, "hi", 2) == 0 && off == 4);
    CHECK(wire_get_str(b, sizeof b, &off, &s, &n) == -1 && off == 4);
    off = 6;
    CHECK(wire_get_str(b, sizeof b, &off, &s, &n) == -1);
    off = 8; /* already past the end */
    CHECK(wire_get_str(b, sizeof b, &off, &s, &n) == -1);
}

int main(void)
{
    test_split_and_batched();
    test_errors();
    test_backpressure();
    test_table();
    test_wire_str();
    if (failures == 0)
        printf("test_conn: ok\n");
    return failures != 0;
}
