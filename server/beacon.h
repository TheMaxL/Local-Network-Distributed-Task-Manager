/*
 * beacon.h - SERVER_HERE UDP broadcast (M3).
 *
 * NOTE(M4): listen on UDP_PORT bound to INADDR_ANY, and set SO_REUSEADDR
 * before bind() so several workers can run on one machine. The server sends on
 * every interface and on loopback, so on the server's own machine you may hear
 * the same beacon from several addresses; connect to whichever comes first.
 * The payload is u16 tcp_port; take the IP from recvfrom().
 */
#ifndef LANTASKER_BEACON_H
#define LANTASKER_BEACON_H

#include <stdint.h>

int  beacon_open(void);                      /* UDP socket, or -1 */
void beacon_send(int fd, uint16_t tcp_port); /* call every BEACON_INTERVAL_MS */

#endif /* LANTASKER_BEACON_H */
