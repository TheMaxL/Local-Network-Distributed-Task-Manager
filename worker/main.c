/*
 * main.c - LAN-Tasker worker daemon (M4).
 *
 *   ./worker                 discover the server from its UDP beacon
 *   ./worker <ip> [port]     skip discovery and connect directly
 *
 * Phase 0: discover -> TCP connect -> HELLO{role=1, hostname} -> ACK.
 * Phase 3: JOB_ASSIGN -> workdir + input files -> fork (JOB_STARTED)
 *          -> JOB_RESULT -> remove workdir -> wait for the next job.
 * If the connection drops, go back to discovery and reconnect.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "discover.h"
#include "exec.h"
#include "protocol.h"
#include "shim.h"
#include "workdir.h"

#define RECONNECT_DELAY_S 2

typedef struct {
    int      fd;
    uint32_t job_id;
} started_ctx_t;

static void usage(const char *prog)
{
    fprintf(stderr, "usage: %s [server_ip [tcp_port]]\n", prog);
}

static void send_error(int fd, uint8_t failed_type, uint32_t job_id,
                       uint16_t code, const char *msg)
{
    uint8_t p[3 + 2 + 128];
    size_t n = strlen(msg);

    if (n > 128)
        n = 128;
    put_u8(p, failed_type);
    put_u16(p + 1, code);
    put_u16(p + 3, (uint16_t)n);
    memcpy(p + 5, msg, n);
    wrk_send_packet(fd, MSG_ERROR, job_id, p, (uint32_t)(5 + n));
}

/* HELLO{u8 role, str hostname}, then wait for ACK{HELLO, worker_id}. */
static int say_hello(int fd, uint32_t *worker_id)
{
    char host[MAX_HOSTNAME + 1] = "worker";
    uint8_t p[1 + 2 + MAX_HOSTNAME];
    pkt_header_t h;
    uint8_t *reply = NULL;
    size_t n;

    gethostname(host, sizeof host);
    host[MAX_HOSTNAME] = '\0';
    n = strlen(host);

    put_u8(p, ROLE_WORKER);
    put_u16(p + 1, (uint16_t)n);
    memcpy(p + 3, host, n);
    if (wrk_send_packet(fd, MSG_HELLO, 0, p, (uint32_t)(3 + n)) != WRK_OK)
        return -1;

    if (wrk_recv_packet(fd, &h, &reply) != WRK_OK)
        return -1;
    if (h.type == MSG_ACK && h.payload_len >= 5 && reply[0] == MSG_HELLO) {
        *worker_id = get_u32(reply + 1);
        free(reply);
        return 0;
    }
    if (h.type == MSG_ERROR && h.payload_len >= 3)
        fprintf(stderr, "worker: server refused HELLO: %s\n",
                proto_error_name(get_u16(reply + 1)));
    else
        fprintf(stderr, "worker: unexpected reply to HELLO: %s\n",
                proto_type_name(h.type));
    free(reply);
    return -1;
}

static void on_started(void *arg)
{
    started_ctx_t *ctx = arg;

    wrk_send_packet(ctx->fd, MSG_JOB_STARTED, ctx->job_id, NULL, 0);
}

/* Result block: i32 exit, u8 flags, u32 out_len + out, u32 err_len + err. */
static int send_result(int fd, uint32_t job_id, const exec_result_t *r)
{
    uint32_t len = 4 + 1 + 4 + r->out_len + 4 + r->err_len;
    uint8_t *p = malloc(len), *q = p;
    int rc;

    if (!p)
        return -1;
    put_i32(q, r->exit_code);  q += 4;
    put_u8(q, r->flags);       q += 1;
    put_u32(q, r->out_len);    q += 4;
    if (r->out_len) memcpy(q, r->out, r->out_len);
    q += r->out_len;
    put_u32(q, r->err_len);    q += 4;
    if (r->err_len) memcpy(q, r->err, r->err_len);

    rc = wrk_send_packet(fd, MSG_JOB_RESULT, job_id, p, len);
    free(p);
    return rc == WRK_OK ? 0 : -1;
}

/* A job that could not run: report it as FAILED with a message on stderr. */
static int send_failure(int fd, uint32_t job_id, const char *msg)
{
    exec_result_t r;

    memset(&r, 0, sizeof r);
    r.exit_code = 1;
    r.err = (uint8_t *)msg;
    r.err_len = (uint32_t)strlen(msg);
    wrk_send_packet(fd, MSG_JOB_STARTED, job_id, NULL, 0);
    return send_result(fd, job_id, &r);
}

/*
 * JOB_ASSIGN payload: u16 n_files, u32 cfg_len, cfg bytes; then n_files
 * file transfers. Returns 0 to keep the connection, -1 to drop it.
 */
static int handle_assign(int fd, uint32_t job_id,
                         const uint8_t *p, uint32_t len)
{
    char dir[sizeof WORKDIR_TEMPLATE];
    wrk_cfg_t cfg;
    exec_result_t res;
    started_ctx_t ctx = { fd, job_id };
    uint16_t n_files;
    uint32_t cfg_len;
    int rc = 0;

    if (len < 6) {
        send_error(fd, MSG_JOB_ASSIGN, job_id, ERR_BAD_PAYLOAD, "short JOB_ASSIGN");
        return -1;
    }
    n_files = get_u16(p);
    cfg_len = get_u32(p + 2);
    if (6u + cfg_len != len || cfg_len > MAX_CFG_SIZE || n_files > MAX_INPUTS) {
        send_error(fd, MSG_JOB_ASSIGN, job_id, ERR_BAD_PAYLOAD, "bad JOB_ASSIGN");
        return -1;          /* file packets may follow: stream out of sync */
    }

    printf("worker: job %u assigned (%u file(s))\n", job_id, n_files);
    fflush(stdout);

    if (workdir_create(dir, sizeof dir) != 0) {
        /* We cannot store the files; drop so the server requeues the job. */
        return -1;
    }
    if (workdir_receive_files(fd, job_id, dir, n_files) != 0) {
        workdir_cleanup(dir);
        return -1;
    }

    if (wrk_cfg_parse(p + 6, cfg_len, &cfg) != 0) {
        rc = send_failure(fd, job_id, "worker: invalid task.cfg\n");
    } else if (exec_run(cfg.cmd, cfg.timeout_s, dir, on_started, &ctx,
                        &res) != 0) {
        rc = send_failure(fd, job_id, "worker: could not start the command\n");
    } else {
        printf("worker: job %u finished, exit %d%s\n", job_id, res.exit_code,
               (res.flags & RES_TIMED_OUT) ? " (timed out)" : "");
        fflush(stdout);
        rc = send_result(fd, job_id, &res);
        exec_result_free(&res);
    }

    workdir_cleanup(dir);
    return rc;
}

/* Serve jobs until the connection breaks. */
static void serve(int fd)
{
    for (;;) {
        pkt_header_t h;
        uint8_t *p = NULL;
        int rc = wrk_recv_packet(fd, &h, &p);

        if (rc == WRK_ERR_CRC) {
            send_error(fd, 0, h.job_id, ERR_BAD_CRC, "bad crc");
            return;
        }
        if (rc != WRK_OK) {
            if (rc == WRK_ERR_CLOSED)
                fprintf(stderr, "worker: server closed the connection\n");
            else
                fprintf(stderr, "worker: receive failed (%d)\n", rc);
            return;
        }

        switch (h.type) {
        case MSG_JOB_ASSIGN:
            rc = handle_assign(fd, h.job_id, p, h.payload_len);
            break;
        case MSG_ACK:
            break;
        case MSG_ERROR:
            if (h.payload_len >= 3)
                fprintf(stderr, "worker: server error %s for %s\n",
                        proto_error_name(get_u16(p + 1)),
                        proto_type_name(p[0]));
            break;
        default:
            send_error(fd, h.type, h.job_id, ERR_BAD_TYPE, "unexpected type");
            break;
        }
        free(p);
        if (rc != 0)
            return;
    }
}

int main(int argc, char **argv)
{
    const char *fixed_ip = NULL;
    uint16_t fixed_port = TCP_PORT;

    if (argc > 3 || (argc > 1 && strcmp(argv[1], "-h") == 0)) {
        usage(argv[0]);
        return 2;
    }
    if (argc >= 2)
        fixed_ip = argv[1];
    if (argc == 3) {
        long port = strtol(argv[2], NULL, 10);

        if (port <= 0 || port > 65535) {
            usage(argv[0]);
            return 2;
        }
        fixed_port = (uint16_t)port;
    }

    /* A dropped server connection must not kill the worker (portable
     * replacement for MSG_NOSIGNAL, which macOS lacks). */
    signal(SIGPIPE, SIG_IGN);

    for (;;) {
        char ip[64];
        uint16_t port;
        uint32_t worker_id = 0;
        int fd;

        if (fixed_ip) {
            snprintf(ip, sizeof ip, "%s", fixed_ip);
            port = fixed_port;
        } else if (discover_server(ip, sizeof ip, &port) != 0) {
            return 1;
        }

        fd = wrk_tcp_connect(ip, port);
        if (fd < 0) {
            fprintf(stderr, "worker: cannot connect to %s:%u, retrying\n",
                    ip, port);
            sleep(RECONNECT_DELAY_S);
            continue;
        }
        if (say_hello(fd, &worker_id) != 0) {
            close(fd);
            sleep(RECONNECT_DELAY_S);
            continue;
        }
        printf("worker: registered with %s:%u as worker %u\n",
               ip, port, worker_id);
        fflush(stdout);

        serve(fd);
        close(fd);
        sleep(RECONNECT_DELAY_S);
    }
}
