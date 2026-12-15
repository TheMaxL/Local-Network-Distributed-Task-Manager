/*
 * test_dispatch.c - round-robin dispatch and disconnect requeue (M2).
 */
#include <stdio.h>
#include <string.h>

#include "dispatch.h"
#include "queue.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

/* ---- mock hooks -------------------------------------------------------- */

#define MOCK_MAX_W 32
#define MOCK_MAX_ASSIGN 64

static int mock_idle[MOCK_MAX_W + 1]; /* indexed by worker_id */
static uint32_t assign_w[MOCK_MAX_ASSIGN];
static uint32_t assign_j[MOCK_MAX_ASSIGN];
static int assign_n;
static int assign_fail_worker; /* if nonzero, that worker_id fails assign */

static int mock_is_idle(uint32_t worker_id, void *user)
{
    (void)user;
    if (worker_id == 0 || worker_id > MOCK_MAX_W)
        return 0;
    return mock_idle[worker_id];
}

static int mock_assign(uint32_t worker_id, uint32_t job_id, void *user)
{
    (void)user;
    if (assign_fail_worker != 0 && (int)worker_id == assign_fail_worker)
        return -1;
    if (assign_n < MOCK_MAX_ASSIGN) {
        assign_w[assign_n] = worker_id;
        assign_j[assign_n] = job_id;
        assign_n++;
    }
    if (worker_id <= MOCK_MAX_W)
        mock_idle[worker_id] = 0; /* BUSY */
    return 0;
}

static void mock_reset(void)
{
    memset(mock_idle, 0, sizeof mock_idle);
    assign_n = 0;
    assign_fail_worker = 0;
}

static void setup(void)
{
    dispatch_hooks_t h;

    mock_reset();
    h.worker_is_idle = mock_is_idle;
    h.assign_job = mock_assign;
    h.user = NULL;
    dispatch_init(&h);
}

static uint32_t commit_new(void)
{
    uint32_t id = dispatch_job_reserve();
    CHECK(id != 0);
    CHECK(dispatch_job_commit(id) == 0);
    return id;
}

/* ---- tests ------------------------------------------------------------- */

static void test_commit_waits_for_try(void)
{
    job_info_t info;
    uint32_t id;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    id = commit_new();
    CHECK(dispatch_job_info(id, &info) == 0);
    CHECK(info.state == JOB_QUEUED);
    CHECK(assign_n == 0);

    dispatch_try();
    CHECK(assign_n == 1);
    CHECK(assign_w[0] == 1 && assign_j[0] == id);
    CHECK(dispatch_job_info(id, &info) == 0);
    CHECK(info.state == JOB_ASSIGNED);
    CHECK(info.worker_id == 1);
}

static void test_one_idle_second_stays_queued(void)
{
    job_info_t info;
    uint32_t a, b;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    a = commit_new();
    b = commit_new();
    dispatch_try();
    CHECK(assign_n == 1);
    CHECK(assign_j[0] == a);
    CHECK(dispatch_job_info(b, &info) == 0);
    CHECK(info.state == JOB_QUEUED);
}

static void test_two_idle_ring_order(void)
{
    uint32_t a, b;

    setup();
    mock_idle[1] = 1;
    mock_idle[2] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    CHECK(dispatch_worker_add(2) == 0);
    a = commit_new();
    b = commit_new();
    dispatch_try();
    CHECK(assign_n == 2);
    CHECK(assign_w[0] == 1 && assign_j[0] == a);
    CHECK(assign_w[1] == 2 && assign_j[1] == b);
}

static void test_skip_busy_middle(void)
{
    uint32_t a, b, c;

    setup();
    mock_idle[1] = 1;
    mock_idle[2] = 0; /* BUSY */
    mock_idle[3] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    CHECK(dispatch_worker_add(2) == 0);
    CHECK(dispatch_worker_add(3) == 0);
    a = commit_new();
    b = commit_new();
    dispatch_try();
    CHECK(assign_n == 2);
    CHECK(assign_w[0] == 1 && assign_j[0] == a);
    CHECK(assign_w[1] == 3 && assign_j[1] == b);

    /* After worker 2 becomes idle, next job continues around the ring. */
    mock_idle[1] = 0;
    mock_idle[2] = 1;
    mock_idle[3] = 0;
    c = commit_new();
    assign_n = 0;
    dispatch_try();
    CHECK(assign_n == 1);
    CHECK(assign_w[0] == 2 && assign_j[0] == c);
}

static void test_empty_and_no_idle(void)
{
    setup();
    mock_idle[1] = 0;
    CHECK(dispatch_worker_add(1) == 0);
    dispatch_try();
    CHECK(assign_n == 0);

    (void)commit_new();
    dispatch_try();
    CHECK(assign_n == 0);
    CHECK(queue_count() == 1);
}

static void test_failed_assign_tries_next(void)
{
    job_info_t info;
    uint32_t id;

    setup();
    mock_idle[1] = 1;
    mock_idle[2] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    CHECK(dispatch_worker_add(2) == 0);
    assign_fail_worker = 1;
    id = commit_new();
    dispatch_try();
    CHECK(assign_n == 1);
    CHECK(assign_w[0] == 2 && assign_j[0] == id);
    CHECK(dispatch_job_info(id, &info) == 0);
    CHECK(info.state == JOB_ASSIGNED);
    CHECK(info.worker_id == 2);
}

static void test_all_assign_fail_leaves_queued(void)
{
    job_info_t info;
    uint32_t id;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    assign_fail_worker = 1;
    id = commit_new();
    dispatch_try();
    CHECK(assign_n == 0);
    CHECK(dispatch_job_info(id, &info) == 0);
    CHECK(info.state == JOB_QUEUED);
    CHECK(queue_peek(0) == id);
}

static void test_worker_lost_push_front(void)
{
    job_info_t info;
    uint32_t a, b;
    uint32_t rq;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    a = commit_new();
    dispatch_try();
    CHECK(assign_n == 1);

    b = commit_new(); /* waiting behind */
    rq = dispatch_worker_lost(1);
    CHECK(rq == a);
    CHECK(dispatch_job_info(a, &info) == 0);
    CHECK(info.state == JOB_QUEUED);
    CHECK(info.worker_id == 0);
    CHECK(queue_peek(0) == a);
    CHECK(queue_peek(1) == b);
}

static void test_worker_lost_running_reassigns(void)
{
    job_info_t info;
    uint32_t a;
    uint32_t rq;

    setup();
    mock_idle[1] = 1;
    mock_idle[2] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    CHECK(dispatch_worker_add(2) == 0);
    a = commit_new();
    dispatch_try();
    CHECK(dispatch_job_mark_running(a, 1) == 0);

    assign_n = 0;
    mock_idle[1] = 0;
    mock_idle[2] = 1;
    rq = dispatch_worker_lost(1);
    CHECK(rq == a);
    CHECK(assign_n == 1);
    CHECK(assign_w[0] == 2 && assign_j[0] == a);
    CHECK(dispatch_job_info(a, &info) == 0);
    CHECK(info.state == JOB_ASSIGNED);
    CHECK(info.worker_id == 2);
}

static void test_idle_disconnect_and_double_lost(void)
{
    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    CHECK(dispatch_worker_lost(1) == 0);
    CHECK(dispatch_worker_lost(1) == 0);
    CHECK(assign_n == 0);
}

static void test_cancel(void)
{
    job_info_t info;
    uint32_t id, other;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    id = commit_new();
    CHECK(dispatch_job_cancel(id) == ERR_NONE);
    CHECK(dispatch_job_info(id, &info) == 0);
    CHECK(info.state == JOB_CANCELLED);
    CHECK(queue_contains(id) == 0);

    other = commit_new();
    dispatch_try();
    CHECK(dispatch_job_cancel(other) == ERR_NOT_CANCELLABLE);
    CHECK(dispatch_job_cancel(999) == ERR_NO_SUCH_JOB);
}

static void test_finish_then_dispatch(void)
{
    job_info_t info;
    uint32_t a, b;

    setup();
    mock_idle[1] = 1;
    CHECK(dispatch_worker_add(1) == 0);
    a = commit_new();
    b = commit_new();
    dispatch_try();
    CHECK(dispatch_job_finish(a, 1, JOB_COMPLETED) == 0);
    CHECK(dispatch_job_info(a, &info) == 0);
    CHECK(info.state == JOB_COMPLETED);
    CHECK(info.worker_id == 0);
    CHECK(assign_n == 1); /* b still queued; finish does not auto-try */

    mock_idle[1] = 1;
    assign_n = 0;
    dispatch_try();
    CHECK(assign_n == 1);
    CHECK(assign_j[0] == b);
    CHECK(dispatch_job_release(a) == 0);
    CHECK(dispatch_job_info(a, &info) == -1);
}

static void test_reserve_full_and_abandon(void)
{
    uint32_t ids[MAX_JOBS];
    uint32_t i;
    uint32_t extra;

    setup();
    for (i = 0; i < MAX_JOBS; i++) {
        ids[i] = dispatch_job_reserve();
        CHECK(ids[i] != 0);
    }
    CHECK(dispatch_job_reserve() == 0);

    extra = ids[0];
    dispatch_job_abandon(extra);
    CHECK(dispatch_job_reserve() == extra);

    /* Second commit of a free/unknown id fails; reserved then commit once. */
    CHECK(dispatch_job_commit(extra) == 0);
    CHECK(dispatch_job_commit(extra) == -1);
}

int main(void)
{
    test_commit_waits_for_try();
    test_one_idle_second_stays_queued();
    test_two_idle_ring_order();
    test_skip_busy_middle();
    test_empty_and_no_idle();
    test_failed_assign_tries_next();
    test_all_assign_fail_leaves_queued();
    test_worker_lost_push_front();
    test_worker_lost_running_reassigns();
    test_idle_disconnect_and_double_lost();
    test_cancel();
    test_finish_then_dispatch();
    test_reserve_full_and_abandon();

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
