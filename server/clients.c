/*
 * clients.c - client requests (M3). See clients.h.
 */
#include "clients.h"

#include <stdlib.h>
#include <string.h>

#include "dispatch.h"
#include "shim.h"
#include "staging.h"

enum client_phase {
    CL_IDLE = 0,
    CL_UPLOADING, /* JOB_SUBMIT accepted, files arriving */
    CL_DISCARDING /* submit rejected, drop FILE_* until another type */
};

typedef struct {
    int          phase;
    job_t       *job; /* while CL_UPLOADING */
    staging_rx_t rx;
} client_t;

static int client_count;

void client_accept(conn_t *c)
{
    client_t *cl;

    if (client_count >= MAX_CLIENTS || !(cl = calloc(1, sizeof *cl))) {
        conn_reject(c, MSG_HELLO, 0, ERR_SERVER_FULL, "too many clients");
        return;
    }
    c->owner = cl;
    c->kind = CONN_CLIENT;
    c->deadline_ms = 0;
    client_count++;
    conn_send_ack(c, MSG_HELLO, 0, 0);
    SRV_LOG("%s: client connected", c->peer);
}

static void abort_upload(client_t *cl)
{
    if (cl->phase == CL_UPLOADING) {
        staging_rx_abort(&cl->rx);
        job_abandon(cl->job);
        cl->job = NULL;
    }
    cl->phase = CL_DISCARDING;
}

void client_close(conn_t *c)
{
    abort_upload(c->owner);
    free(c->owner);
    c->owner = NULL;
    client_count--;
    SRV_LOG("%s: client disconnected", c->peer);
}

/* ---- status ------------------------------------------------------------- */

void client_send_status(conn_t *c, const job_t *j)
{
    static const uint8_t empty[RESULT_FIXED_SIZE]; /* all zeros */
    job_info_t info;

    if (dispatch_job_info(j->id, &info) != 0)
        return;
    if (!proto_state_is_final(info.state))
        conn_send(c, MSG_JOB_STATUS, j->id, &info.state, 1);
    else if (j->result)
        conn_send2(c, MSG_JOB_STATUS, j->id, &info.state, 1, j->result,
                   j->result_len);
    else /* out of memory when the job ended */
        conn_send2(c, MSG_JOB_STATUS, j->id, &info.state, 1, empty,
                   sizeof empty);
}

void client_notify_submitter(const job_t *j)
{
    conn_t *c = conn_find(j->submitter);

    if (c)
        client_send_status(c, j);
}

/* ---- submit ------------------------------------------------------------- */

/* Abort the submit and tell the client. Closes it where protocol.md 5 says. */
static void fail_submit(conn_t *c, uint8_t type, int code, const char *msg)
{
    abort_upload(c->owner);
    if (code == ERR_TOO_LARGE || code == ERR_SERVER_FULL)
        conn_reject(c, type, 0, (uint16_t)code, msg);
    else
        conn_send_error(c, type, 0, (uint16_t)code, msg);
}

static void finish_submit(conn_t *c)
{
    client_t *cl = c->owner;
    job_t *j = cl->job;

    if (dispatch_job_commit(j->id) != 0) {
        fail_submit(c, MSG_JOB_SUBMIT, ERR_SERVER_FULL, "job queue full");
        return;
    }
    cl->phase = CL_IDLE;
    cl->job = NULL;
    SRV_LOG("job %lu: QUEUED (%u files) from %s", (unsigned long)j->id,
            (unsigned)j->n_files, c->peer);

    conn_send_ack(c, MSG_JOB_SUBMIT, j->id, j->id);
    client_send_status(c, j);
    dispatch_try();
}

static void on_submit(conn_t *c, const uint8_t *p, size_t len)
{
    client_t *cl = c->owner;
    char cmd[LIST_CMD_MAX + 1];
    uint16_t n_files;
    uint32_t cfg_len;
    job_t *j;

    if (len < 6 || get_u32(p + 2) != len - 6) {
        fail_submit(c, MSG_JOB_SUBMIT, ERR_BAD_PAYLOAD, "bad JOB_SUBMIT length");
        return;
    }
    n_files = get_u16(p);
    cfg_len = get_u32(p + 2);
    if (n_files > MAX_INPUTS) {
        fail_submit(c, MSG_JOB_SUBMIT, ERR_BAD_PAYLOAD, "too many input files");
        return;
    }
    if (cfg_len > MAX_CFG_SIZE ||
        srv_cfg_check(p + 6, cfg_len, cmd, sizeof cmd) != 0) {
        fail_submit(c, MSG_JOB_SUBMIT, ERR_BAD_CFG, "invalid task.cfg");
        return;
    }

    j = job_new(c->serial);
    if (!j) {
        fail_submit(c, MSG_JOB_SUBMIT, ERR_SERVER_FULL, "job table full");
        return;
    }
    if (staging_create(j->id, p + 6, cfg_len) != 0) {
        job_abandon(j);
        fail_submit(c, MSG_JOB_SUBMIT, ERR_SERVER_FULL, "cannot stage job");
        return;
    }
    memcpy(j->cmd, cmd, sizeof j->cmd);
    j->n_files = n_files;
    cl->job = j;
    cl->phase = CL_UPLOADING;
    staging_rx_init(&cl->rx, j->id, n_files, j->files);
    if (staging_rx_done(&cl->rx))
        finish_submit(c);
}

static void on_file(conn_t *c, const pkt_header_t *h, const uint8_t *p)
{
    client_t *cl = c->owner;
    int rc;

    if (cl->phase == CL_DISCARDING)
        return;
    if (cl->phase == CL_IDLE) {
        fail_submit(c, h->type, ERR_BAD_PAYLOAD, "file without JOB_SUBMIT");
        return;
    }
    if (h->type == MSG_FILE_BEGIN)
        rc = staging_rx_begin(&cl->rx, p, h->payload_len);
    else
        rc = staging_rx_data(&cl->rx, p, h->payload_len);

    if (rc == ERR_SERVER_FULL)
        fail_submit(c, h->type, rc, "cannot write staged file");
    else if (rc == ERR_TOO_LARGE)
        fail_submit(c, h->type, rc, "input file over MAX_INPUT_FILE");
    else if (rc != ERR_NONE)
        fail_submit(c, h->type, rc, h->type == MSG_FILE_BEGIN
                        ? "bad, duplicate or unexpected file"
                        : "unexpected file data");
    else if (staging_rx_done(&cl->rx))
        finish_submit(c);
}

/* ---- list / cancel ------------------------------------------------------ */

static int by_id(const void *a, const void *b)
{
    uint32_t x = (*(const job_t *const *)a)->id;
    uint32_t y = (*(const job_t *const *)b)->id;

    return (x > y) - (x < y);
}

static void on_list(conn_t *c)
{
    static uint8_t buf[2 + MAX_JOBS * (11 + LIST_CMD_MAX)];
    const job_t *sorted[MAX_JOBS];
    uint16_t count = 0;
    size_t n = 0, off = 2;

    _Static_assert(sizeof buf <= MAX_PAYLOAD, "LIST_RESP must fit in a packet");

    for (int i = 0; i < MAX_JOBS; i++) {
        if (job_at(i))
            sorted[n++] = job_at(i);
    }
    qsort(sorted, n, sizeof sorted[0], by_id);

    for (size_t i = 0; i < n; i++) {
        size_t cmd_len = strlen(sorted[i]->cmd);
        job_info_t info;

        if (dispatch_job_info(sorted[i]->id, &info) != 0)
            continue; /* still uploading */
        put_u32(buf + off, info.id);
        put_u8(buf + off + 4, info.state);
        put_u32(buf + off + 5, info.worker_id);
        put_u16(buf + off + 9, (uint16_t)cmd_len);
        memcpy(buf + off + 11, sorted[i]->cmd, cmd_len);
        off += 11 + cmd_len;
        count++;
    }
    put_u16(buf, count);
    conn_send(c, MSG_LIST_RESP, 0, buf, off);
}

static void on_status(conn_t *c, uint32_t job_id)
{
    const job_t *j = job_get(job_id);

    if (!j || dispatch_job_info(job_id, NULL) != 0)
        conn_send_error(c, MSG_STATUS_REQ, job_id, ERR_NO_SUCH_JOB,
                        "no such job");
    else
        client_send_status(c, j);
}

static void on_cancel(conn_t *c, uint32_t job_id)
{
    int rc = dispatch_job_cancel(job_id); /* ERR_*, never negative */
    uint8_t zeros[RESULT_FIXED_SIZE];
    job_t *j = job_get(job_id);

    if (rc != ERR_NONE || !j) {
        conn_send_error(c, MSG_CANCEL_REQ, job_id, (uint16_t)rc,
                        rc == ERR_NOT_CANCELLABLE ? "job is not queued"
                                                  : "no such job");
        return;
    }
    job_set_result(j, zeros, result_block_make(zeros, 0, 0, ""));
    staging_cleanup(job_id);
    SRV_LOG("job %lu: CANCELLED by %s", (unsigned long)job_id, c->peer);
    conn_send_ack(c, MSG_CANCEL_REQ, job_id, job_id);
    client_notify_submitter(j);
}

void client_handle_packet(conn_t *c, const pkt_header_t *h,
                          const uint8_t *payload)
{
    client_t *cl = c->owner;

    if (h->type == MSG_FILE_BEGIN || h->type == MSG_FILE_DATA) {
        on_file(c, h, payload);
        return;
    }
    if (cl->phase == CL_UPLOADING) {
        fail_submit(c, h->type, ERR_BAD_PAYLOAD, "upload not finished");
        return;
    }
    cl->phase = CL_IDLE;

    switch (h->type) {
    case MSG_JOB_SUBMIT:
        on_submit(c, payload, h->payload_len);
        break;
    case MSG_STATUS_REQ:
        on_status(c, h->job_id);
        break;
    case MSG_LIST_REQ:
        on_list(c);
        break;
    case MSG_CANCEL_REQ:
        on_cancel(c, h->job_id);
        break;
    case MSG_ACK:
    case MSG_ERROR: /* never answer an ERROR with an ERROR */
        break;
    default:
        conn_send_error(c, h->type, h->job_id, ERR_BAD_TYPE,
                        "not a client request");
    }
}
