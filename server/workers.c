/*
 * workers.c - worker registry and job results (M3). See workers.h.
 */
#include "workers.h"

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "clients.h"
#include "jobs.h"
#include "staging.h"

typedef struct {
    uint32_t     id; /* never reused */
    int          state; /* enum worker_state */
    uint32_t     job_id; /* 0 when IDLE */
    conn_t      *conn;
    staging_tx_t tx;
    char         hostname[MAX_HOSTNAME + 1];
} worker_t;

static worker_t *registry[MAX_WORKERS];
static uint32_t next_worker_id = 1;

static worker_t *worker_by_id(uint32_t id)
{
    for (int i = 0; i < MAX_WORKERS; i++) {
        if (registry[i] && registry[i]->id == id)
            return registry[i];
    }
    return NULL;
}

/* ---- dispatch hooks ------------------------------------------------------ */

static int hook_is_idle(uint32_t worker_id, void *user)
{
    const worker_t *w = worker_by_id(worker_id);

    (void)user;
    return w && w->state == WORKER_IDLE && w->conn->state == CONN_OPEN;
}

/*
 * Only records the assignment; workers_pump() sends JOB_ASSIGN and the files.
 * With no I/O here, this hook can't fail midway or re-enter dispatch.
 */
static int hook_assign(uint32_t worker_id, uint32_t job_id, void *user)
{
    worker_t *w = worker_by_id(worker_id);

    (void)user;
    if (!w || w->state != WORKER_IDLE || w->conn->state != CONN_OPEN)
        return -1;
    w->state = WORKER_BUSY;
    w->job_id = job_id;
    staging_tx_start(&w->tx, job_id);
    SRV_LOG("job %lu: ASSIGNED to worker %lu (%s)", (unsigned long)job_id,
            (unsigned long)w->id, w->hostname);
    return 0;
}

dispatch_hooks_t worker_hooks(void)
{
    dispatch_hooks_t h;

    h.worker_is_idle = hook_is_idle;
    h.assign_job = hook_assign;
    h.user = NULL;
    return h;
}

/* ---- connect / disconnect ------------------------------------------------ */

/*
 * A dead machine sends no FIN, so poll() alone would never notice and its job
 * would hang. Keepalive covers an idle link; TCP_USER_TIMEOUT covers the case
 * where unacknowledged data is in flight, which keepalive does not probe.
 */
static void enable_dead_peer_detection(int fd)
{
    int idle = WORKER_DEAD_MS / 2000, intvl = WORKER_DEAD_MS / 6000, cnt = 3;
    int user_timeout = WORKER_DEAD_MS;

    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof intvl);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof cnt);
    setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &user_timeout,
               sizeof user_timeout);
}

void worker_accept(conn_t *c, const char *hostname)
{
    worker_t *w = NULL;
    int slot = 0;

    while (slot < MAX_WORKERS && registry[slot])
        slot++;
    if (slot < MAX_WORKERS)
        w = calloc(1, sizeof *w);
    if (!w || dispatch_worker_add(next_worker_id) != 0) {
        free(w);
        conn_reject(c, MSG_HELLO, 0, ERR_SERVER_FULL, "too many workers");
        return;
    }
    w->id = next_worker_id++;
    w->state = WORKER_IDLE;
    w->conn = c;
    w->tx.fd = -1;
    strncpy(w->hostname, hostname, MAX_HOSTNAME);
    registry[slot] = w;

    c->owner = w;
    c->kind = CONN_WORKER;
    c->deadline_ms = 0;
    enable_dead_peer_detection(c->fd);
    SRV_LOG("%s: worker %lu (%s) joined", c->peer, (unsigned long)w->id,
            w->hostname);

    conn_send_ack(c, MSG_HELLO, 0, w->id);
    dispatch_try();
}

void worker_close(conn_t *c)
{
    worker_t *w = c->owner;
    uint32_t id = w->id;

    staging_tx_stop(&w->tx);
    for (int i = 0; i < MAX_WORKERS; i++) {
        if (registry[i] == w)
            registry[i] = NULL;
    }
    SRV_LOG("%s: worker %lu (%s) left", c->peer, (unsigned long)id,
            w->hostname);
    if (w->job_id != 0)
        SRV_LOG("job %lu: back to the head of the queue",
                (unsigned long)w->job_id);
    c->owner = NULL;
    free(w);

    /* Last: this may hand the job to another worker straight away. Staged
     * files are still on disk for the rerun. */
    (void)dispatch_worker_lost(id);
}

/* ---- results -------------------------------------------------------------- */

/* Final state for w's job. Order follows dispatch.h; caller runs dispatch_try. */
static int finish_job(worker_t *w, const uint8_t *block, uint32_t len)
{
    uint8_t state = get_i32(block) == 0 && !(block[4] & RES_TIMED_OUT)
                        ? JOB_COMPLETED : JOB_FAILED;
    job_t *j = job_get(w->job_id);

    /* dispatch finishes RUNNING jobs only. A job that failed before fork()
     * never sent JOB_STARTED, so step through RUNNING here. No-op otherwise. */
    (void)dispatch_job_mark_running(w->job_id, w->id);
    if (!j || dispatch_job_finish(w->job_id, w->id, state) != 0)
        return -1;

    SRV_LOG("job %lu: %s (exit %ld)", (unsigned long)j->id,
            proto_state_name(state), (long)get_i32(block));
    job_set_result(j, block, len);
    staging_tx_stop(&w->tx);
    staging_cleanup(j->id);
    w->state = WORKER_IDLE;
    w->job_id = 0;
    client_notify_submitter(j);
    return 0;
}

void worker_handle_packet(conn_t *c, const pkt_header_t *h,
                          const uint8_t *payload)
{
    worker_t *w = c->owner;

    switch (h->type) {
    case MSG_JOB_STARTED:
    case MSG_JOB_RESULT:
        if (w->job_id == 0 || h->job_id != w->job_id) {
            conn_send_error(c, h->type, h->job_id, ERR_NO_SUCH_JOB,
                            "job is not assigned to this worker");
            return;
        }
        if (h->type == MSG_JOB_STARTED) {
            if (dispatch_job_mark_running(w->job_id, w->id) == 0)
                SRV_LOG("job %lu: RUNNING", (unsigned long)w->job_id);
            return;
        }
        if (!result_block_ok(payload, h->payload_len) ||
            finish_job(w, payload, h->payload_len) != 0) {
            conn_reject(c, h->type, h->job_id, ERR_BAD_PAYLOAD,
                        "bad result block");
            return;
        }
        dispatch_try();
        return;
    case MSG_ACK:
        return;
    case MSG_ERROR:
        SRV_LOG("%s: worker %lu sent ERROR %s", c->peer, (unsigned long)w->id,
                h->payload_len >= 3 ? proto_error_name(get_u16(payload + 1))
                                    : "(malformed)");
        if (w->state == WORKER_BUSY)
            c->state = CONN_DEAD; /* it can't finish the job: requeue */
        return;
    default:
        conn_send_error(c, h->type, h->job_id, ERR_BAD_TYPE,
                        "not a worker message");
    }
}

/* ---- streaming ------------------------------------------------------------ */

/*
 * A staged file is gone or damaged. Requeueing would fail the same way forever
 * and block the queue head, so fail the job. The worker may hold half a
 * transfer, so drop its connection; it will reconnect clean.
 */
static void fail_unreadable(worker_t *w)
{
    static const char msg[] = "lan-tasker: server could not read staged files\n";
    uint8_t block[RESULT_FIXED_SIZE + sizeof msg];

    conn_close_flushed(w->conn);
    (void)finish_job(w, block, result_block_make(block, 1, 0, msg));
}

int workers_pump(void)
{
    int dropped = 0;

    for (int i = 0; i < MAX_WORKERS; i++) {
        worker_t *w = registry[i];
        const job_t *j;

        if (!w || !w->tx.active || w->conn->state != CONN_OPEN)
            continue;
        j = job_get(w->job_id);
        if (!j || staging_send_job(&w->tx, j->files, j->n_files, w->conn) != 0) {
            fail_unreadable(w);
            dropped = 1;
        }
    }
    return dropped;
}
