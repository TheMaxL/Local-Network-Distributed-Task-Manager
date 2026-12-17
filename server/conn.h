/*
 * conn.h - one non-blocking TCP connection: framing, buffers, close (M3).
 *
 * Everything the server sends is queued here and flushed when poll() reports
 * POLLOUT, so no handler ever blocks or touches a socket. Closing is also
 * deferred: handlers only change `state`, and main.c frees the connection at
 * the end of the loop pass, so a conn_t pointer stays valid inside a handler.
 */
#ifndef LANTASKER_CONN_H
#define LANTASKER_CONN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "protocol.h"

/* Registered peers, plus room for connections still in HELLO or closing. */
#define MAX_CONNS        (MAX_WORKERS + MAX_CLIENTS + 32)
#define CONN_LOW_WATER   65536u            /* refill file streams below this */
#define CONN_HIGH_WATER  (1024u * 1024u)   /* stop reading the peer above this */
#define CONN_LINGER_MS   2000              /* max wait when sending then closing */
#define CONN_HELLO_MS    10000             /* a new peer must say HELLO by then */

#define SRV_LOG(...)                                                   \
    do {                                                               \
        fprintf(stderr, "[server] ");                                  \
        fprintf(stderr, __VA_ARGS__);                                  \
        fputc('\n', stderr);                                           \
    } while (0)

enum conn_state {
    CONN_OPEN = 0,
    CONN_FLUSHING, /* send what is queued, then shutdown(SHUT_WR) */
    CONN_LINGER,   /* discard input until the peer closes or the deadline */
    CONN_DEAD      /* free it at the end of this pass */
};

enum conn_kind {
    CONN_NEW = 0, /* no HELLO yet */
    CONN_CLIENT,  /* owner is a client_t */
    CONN_WORKER   /* owner is a worker_t */
};

typedef struct {
    int      fd;
    uint32_t serial; /* never reused, unlike fd: safe to remember */
    int      state;
    int      kind;
    void    *owner;
    int64_t  deadline_ms; /* 0 = none; the connection dies when it passes */
    char     peer[32];    /* "ip:port", for logs */

    uint8_t *in;
    size_t   in_len, in_cap;
    uint8_t *out;
    size_t   out_off, out_len, out_cap;
} conn_t;

typedef void (*conn_packet_fn)(conn_t *c, const pkt_header_t *h,
                               const uint8_t *payload);

int64_t now_ms(void); /* monotonic clock */

/* Connection table. conn_add takes ownership of a non-blocking fd. */
conn_t *conn_add(int fd, const char *peer); /* NULL if full / no memory */
conn_t *conn_at(int slot);                  /* slot 0..MAX_CONNS-1, or NULL */
conn_t *conn_find(uint32_t serial);         /* OPEN connections only */
int     conn_count(void);
void    conn_free(conn_t *c);               /* main loop only */

/* Socket events. */
short conn_events(const conn_t *c);
void  conn_on_readable(conn_t *c, conn_packet_fn fn);
void  conn_on_writable(conn_t *c, conn_packet_fn fn);

/* Queue packets. Dropped (-1) unless the connection is OPEN. */
size_t conn_pending(const conn_t *c); /* bytes queued but not yet sent */
int conn_send2(conn_t *c, uint8_t type, uint32_t job_id,
               const void *a, size_t a_len, const void *b, size_t b_len);
int conn_send(conn_t *c, uint8_t type, uint32_t job_id,
              const void *payload, size_t len);
int conn_send_ack(conn_t *c, uint8_t acked_type, uint32_t job_id, uint32_t id);
int conn_send_error(conn_t *c, uint8_t failed_type, uint32_t job_id,
                    uint16_t code, const char *msg);

/* Flush what is queued, then close. Nothing more is read or queued. */
void conn_close_flushed(conn_t *c);
/* Send an ERROR, then close as above (BAD_CRC, TOO_LARGE, SERVER_FULL). */
void conn_reject(conn_t *c, uint8_t failed_type, uint32_t job_id,
                 uint16_t code, const char *msg);

/*
 * Read a "str" (u16 length + bytes) at *off. On success returns 0, sets
 * s and s_len to the bytes inside buf, and advances *off.
 */
int wire_get_str(const uint8_t *buf, size_t len, size_t *off,
                 const uint8_t **s, uint16_t *s_len);

#endif /* LANTASKER_CONN_H */
