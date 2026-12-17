/*
 * discover.c - find the server from its UDP SERVER_HERE beacon (M4).
 *
 * Phase 0: the server broadcasts SERVER_HERE{u16 tcp_port} on UDP_PORT every
 * BEACON_INTERVAL_MS. We take the server's IP from recvfrom().
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE   /* expose SO_REUSEPORT on macOS */
#endif

#include "discover.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.h"
#include "shim.h"

int discover_server(char *ip_out, size_t ip_len, uint16_t *tcp_port_out)
{
    struct sockaddr_in addr;
    int fd, on = 1;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("worker: udp socket");
        return -1;
    }
    /* Several workers on one machine may listen for the same beacon. */
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(UDP_PORT);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        perror("worker: bind udp");
        close(fd);
        return -1;
    }

    printf("worker: waiting for SERVER_HERE on UDP %d...\n", UDP_PORT);
    fflush(stdout);

    for (;;) {
        uint8_t buf[PKT_HEADER_SIZE + 64];
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        pkt_header_t h;
        ssize_t n;

        n = recvfrom(fd, buf, sizeof buf, 0,
                     (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("worker: recvfrom");
            close(fd);
            return -1;
        }
        if (wrk_packet_check(buf, (size_t)n, &h) != WRK_OK)
            continue;                         /* not ours / corrupted */
        if (h.type != MSG_SERVER_HERE || h.payload_len < 2)
            continue;
        if (!inet_ntop(AF_INET, &from.sin_addr, ip_out, (socklen_t)ip_len))
            continue;

        *tcp_port_out = get_u16(buf + PKT_HEADER_SIZE);
        close(fd);
        return 0;
    }
}
