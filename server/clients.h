/*
 * clients.h - client connections: submit, status, list, cancel (M3).
 */
#ifndef LANTASKER_CLIENTS_H
#define LANTASKER_CLIENTS_H

#include <stdint.h>

#include "conn.h"
#include "jobs.h"

/* Connection said HELLO{role=client}. Replies ACK or rejects (SERVER_FULL). */
void client_accept(conn_t *c);
void client_handle_packet(conn_t *c, const pkt_header_t *h,
                          const uint8_t *payload);
/* Connection is going away: abandon any unfinished upload, free the owner.
 * Jobs already queued keep running. */
void client_close(conn_t *c);

/* Send JOB_STATUS, with the result block if the job is final. */
void client_send_status(conn_t *c, const job_t *j);
/* Same, to whoever submitted the job, if still connected. */
void client_notify_submitter(const job_t *j);

#endif /* LANTASKER_CLIENTS_H */
