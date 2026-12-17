/*
 * beacon.c - SERVER_HERE UDP broadcast (M3). See beacon.h.
 */
#define _DEFAULT_SOURCE /* IFF_BROADCAST */
#include "beacon.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "conn.h"
#include "protocol.h"
#include "shim.h"

/*
 * The socket is not bound to UDP_PORT: that is the port we send to, and
 * holding it would clash with a worker on the same machine.
 */
int beacon_open(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int on = 1;

    if (fd < 0)
        return -1;
    if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof on) != 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int send_to(int fd, const uint8_t *pkt, size_t len, struct in_addr ip)
{
    struct sockaddr_in to;

    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(UDP_PORT);
    to.sin_addr = ip;
    return sendto(fd, pkt, len, 0, (struct sockaddr *)&to, sizeof to) < 0 ? -1
                                                                          : 0;
}

/*
 * 255.255.255.255 needs a default route, which an offline LAN may not have, so
 * send to each interface's own broadcast address. Interfaces are read every
 * time, so a cable plugged in later is picked up.
 */
void beacon_send(int fd, uint16_t tcp_port)
{
    static int warned;
    uint8_t pkt[PKT_HEADER_SIZE + 2];
    struct ifaddrs *list = NULL, *i;
    struct in_addr loopback;
    pkt_header_t h;

    pkt_header_init(&h, MSG_SERVER_HERE, 0, 2);
    pkt_header_encode(&h, pkt);
    put_u16(pkt + PKT_HEADER_SIZE, tcp_port);
    pkt_header_set_crc(pkt, srv_crc32(0, pkt, sizeof pkt));

    loopback.s_addr = htonl(0x7FFFFFFFu); /* 127.255.255.255 */
    (void)send_to(fd, pkt, sizeof pkt, loopback);

    if (getifaddrs(&list) != 0)
        list = NULL;
    for (i = list; i; i = i->ifa_next) {
        const struct sockaddr_in *b;

        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET ||
            !(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST) ||
            !i->ifa_broadaddr)
            continue;
        b = (const struct sockaddr_in *)(const void *)i->ifa_broadaddr;
        if (send_to(fd, pkt, sizeof pkt, b->sin_addr) != 0 && !warned) {
            warned = 1; /* once: this runs every 2 s */
            SRV_LOG("beacon on %s failed: %s", i->ifa_name, strerror(errno));
        }
    }
    if (list)
        freeifaddrs(list);
}
