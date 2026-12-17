/*
 * workers.h - worker registry, dispatch hooks, results (M3).
 */
#ifndef LANTASKER_WORKERS_H
#define LANTASKER_WORKERS_H

#include <stdint.h>

#include "conn.h"
#include "dispatch.h"

/* How long until a powered-off or unplugged worker counts as lost. */
#define WORKER_DEAD_MS 30000

/* Local to the server; never on the wire. */
enum worker_state {
    WORKER_IDLE = 0,
    WORKER_BUSY
};

/* Hooks to pass to dispatch_init(). Neither does socket I/O. */
dispatch_hooks_t worker_hooks(void);

/* Connection said HELLO{role=worker}. Registers it, replies ACK, then calls
 * dispatch_try(); or rejects it (SERVER_FULL). */
void worker_accept(conn_t *c, const char *hostname);
void worker_handle_packet(conn_t *c, const pkt_header_t *h,
                          const uint8_t *payload);
/* Connection is going away: deregister, and requeue its job if it had one. */
void worker_close(conn_t *c);

/* Feed file data to every worker with room in its output buffer. Call once
 * per loop pass, before poll(). Returns 1 if a worker had to be dropped; its
 * replacement may need feeding too, so free closed connections and call again. */
int workers_pump(void);

#endif /* LANTASKER_WORKERS_H */
