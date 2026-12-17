/*
 * discover.h - find the server from its UDP SERVER_HERE beacon (M4).
 */
#ifndef LANTASKER_DISCOVER_H
#define LANTASKER_DISCOVER_H

#include <stddef.h>
#include <stdint.h>

/*
 * Block on UDP_PORT until a valid SERVER_HERE arrives. Fills ip_out with the
 * sender's IPv4 address (from recvfrom) and *tcp_port_out with the port in
 * the payload. Returns 0, or -1 if the socket could not be set up.
 */
int discover_server(char *ip_out, size_t ip_len, uint16_t *tcp_port_out);

#endif /* LANTASKER_DISCOVER_H */
