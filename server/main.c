/*
 * main.c - LAN-Tasker server: poll() loop and lifecycle (M3).
 *
 * Each pass: feed file streams, poll, beacon, accept, socket I/O, then free
 * connections that closed. Handlers never block and never free a connection.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "beacon.h"
#include "clients.h"
#include "conn.h"
#include "dispatch.h"
#include "jobs.h"
#include "staging.h"
#include "workers.h"

#define ACCEPT_RETRY_MS 1000 /* pause after running out of descriptors */

static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

static void install_signals(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &sa, NULL);
}

static int set_nonblocking(int fd)
{
    return fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
           fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 ? 0 : -1;
}

static int open_listener(void)
{
    struct sockaddr_in a;
    int on = 1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(TCP_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 ||
        listen(fd, SOMAXCONN) != 0 || set_nonblocking(fd) != 0) {
        int e = errno;

        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

/* ---- accept and HELLO ---------------------------------------------------- */

/* Returns 0, or -1 if accepting should pause for a moment. */
static int accept_peers(int listener)
{
    while (conn_count() < MAX_CONNS) {
        struct sockaddr_in a;
        socklen_t len = sizeof a;
        char ip[INET_ADDRSTRLEN] = "?", peer[32];
        int on = 1;
        int fd = accept(listener, (struct sockaddr *)&a, &len);

        if (fd < 0) {
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS ||
                errno == ENOMEM) {
                SRV_LOG("accept: %s", strerror(errno));
                return -1;
            }
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            return 0; /* EAGAIN: no more waiting */
        }
        inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
        snprintf(peer, sizeof peer, "%s:%u", ip, (unsigned)ntohs(a.sin_port));
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
        if (set_nonblocking(fd) != 0 || !conn_add(fd, peer))
            close(fd);
    }
    return 0;
}

static void handle_hello(conn_t *c, const pkt_header_t *h, const uint8_t *p)
{
    char host[MAX_HOSTNAME + 1];
    const uint8_t *s;
    uint16_t n;
    size_t off = 1;

    if (h->type != MSG_HELLO) {
        conn_reject(c, h->type, h->job_id, ERR_BAD_TYPE,
                    "first packet must be HELLO");
        return;
    }
    if (wire_get_str(p, h->payload_len, &off, &s, &n) != 0 ||
        off != h->payload_len || n > MAX_HOSTNAME ||
        (p[0] != ROLE_WORKER && p[0] != ROLE_CLIENT)) {
        conn_send_error(c, h->type, 0, ERR_BAD_PAYLOAD, "bad HELLO");
        return;
    }
    for (uint16_t i = 0; i < n; i++) /* it ends up in our log */
        host[i] = s[i] > 0x20 && s[i] < 0x7F ? (char)s[i] : '?';
    host[n] = '\0';

    if (p[0] == ROLE_WORKER)
        worker_accept(c, host);
    else
        client_accept(c);
}

static void handle_packet(conn_t *c, const pkt_header_t *h, const uint8_t *p)
{
    if (c->kind == CONN_WORKER)
        worker_handle_packet(c, h, p);
    else if (c->kind == CONN_CLIENT)
        client_handle_packet(c, h, p);
    else
        handle_hello(c, h, p);
}

/* ---- loop ---------------------------------------------------------------- */

static void detach(conn_t *c)
{
    if (!c->owner)
        return;
    if (c->kind == CONN_WORKER)
        worker_close(c);
    else
        client_close(c);
}

static void reap(void)
{
    int64_t now = now_ms();

    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t *c = conn_at(i);

        if (!c)
            continue;
        if (c->deadline_ms != 0 && now >= c->deadline_ms)
            c->state = CONN_DEAD;
        if (c->state != CONN_OPEN)
            detach(c); /* requeue now; don't wait for the linger to end */
        if (c->state == CONN_DEAD)
            conn_free(c);
    }
}

static int poll_timeout(int64_t next_beacon, int64_t accept_after)
{
    int64_t now = now_ms(), until = next_beacon;

    if (accept_after > now && accept_after < until)
        until = accept_after;
    for (int i = 0; i < MAX_CONNS; i++) {
        const conn_t *c = conn_at(i);

        if (c && c->deadline_ms != 0 && c->deadline_ms < until)
            until = c->deadline_ms;
    }
    return until > now ? (int)(until - now) : 0;
}

static int run(int listener, int udp)
{
    static struct pollfd pfd[MAX_CONNS + 1];
    static conn_t *who[MAX_CONNS + 1];
    int64_t next_beacon = now_ms(), accept_after = 0;

    while (!stop) {
        nfds_t n = 0;
        int rc;

        if (workers_pump()) {
            reap();
            continue;
        }

        pfd[n].fd = conn_count() < MAX_CONNS && now_ms() >= accept_after
                        ? listener : -1; /* poll() skips negative fds */
        pfd[n].events = POLLIN;
        pfd[n++].revents = 0;
        for (int i = 0; i < MAX_CONNS; i++) {
            conn_t *c = conn_at(i);

            if (!c)
                continue;
            who[n] = c;
            pfd[n].fd = c->fd;
            pfd[n].events = conn_events(c);
            pfd[n++].revents = 0;
        }

        rc = poll(pfd, n, poll_timeout(next_beacon, accept_after));
        if (rc < 0 && errno != EINTR) {
            SRV_LOG("poll: %s", strerror(errno));
            return -1;
        }

        if (now_ms() >= next_beacon) {
            beacon_send(udp, TCP_PORT);
            next_beacon = now_ms() + BEACON_INTERVAL_MS;
        }
        if (rc <= 0) {
            reap();
            continue;
        }

        for (nfds_t i = 1; i < n; i++) {
            if (pfd[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))
                conn_on_readable(who[i], handle_packet);
            if (pfd[i].revents & POLLOUT)
                conn_on_writable(who[i], handle_packet);
        }
        if ((pfd[0].revents & POLLIN) && accept_peers(listener) != 0)
            accept_after = now_ms() + ACCEPT_RETRY_MS;
        reap();
    }
    return 0;
}

int main(void)
{
    dispatch_hooks_t hooks = worker_hooks();
    int listener, udp, rc;

    install_signals();
    listener = open_listener();
    if (listener < 0) {
        SRV_LOG("cannot listen on TCP %d: %s", TCP_PORT, strerror(errno));
        return 1;
    }
    udp = beacon_open();
    if (udp < 0) {
        SRV_LOG("cannot open UDP socket: %s", strerror(errno));
        close(listener);
        return 1;
    }
    if (staging_init() != 0) {
        close(udp);
        close(listener);
        return 1;
    }
    dispatch_init(&hooks);
    SRV_LOG("listening on TCP %d, beacon to UDP %d every %d ms", TCP_PORT,
            UDP_PORT, BEACON_INTERVAL_MS);

    rc = run(listener, udp);

    SRV_LOG("shutting down");
    dispatch_init(NULL); /* so closing workers does not reassign their jobs */
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t *c = conn_at(i);

        if (c) {
            detach(c);
            conn_free(c);
        }
    }
    jobs_free_all();
    staging_cleanup_all();
    close(udp);
    close(listener);
    return rc == 0 ? 0 : 1;
}
