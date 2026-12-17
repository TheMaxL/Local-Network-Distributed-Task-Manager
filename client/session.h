/*
 * session.h - connect to the server, say HELLO, receive replies (M5).
 */
#ifndef LANTASKER_SESSION_H
#define LANTASKER_SESSION_H

#include <stdint.h>

#include "protocol.h"

/*
 * Returns a socket that is ready for requests; the caller must close() it.
 * On failure, prints the reason and returns -1.
 */
int session_open(const char *server_ip);

/*
 * Wait for the next packet, which should be of expected_type. Returns 0 and
 * the packet; the caller must free(*payload_out), which is NULL if empty.
 * On anything else, including an ERROR, prints the reason and returns -1.
 */
int session_receive(int server_fd, uint8_t expected_type,
                    pkt_header_t *header_out, uint8_t **payload_out);

#endif /* LANTASKER_SESSION_H */
