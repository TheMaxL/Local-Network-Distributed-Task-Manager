/*
 * dispatch.c - FIFO dequeue + round-robin assign + disconnect requeue (M2).
 */
#include "dispatch.h"

#include <string.h>

#include "queue.h"

/* Internal: id != 0 and state == JOB_STATE_RESERVED means reserved, not on wire. */
#define JOB_STATE_RESERVED 0

typedef struct {
    uint32_t id;
    uint8_t  state;
    uint32_t worker_id;
} job_slot_t;

static job_slot_t jobs[MAX_JOBS];
static uint32_t ring[MAX_WORKERS];
static int ring_count;
static int ring_cursor; /* next worker index to try */
static dispatch_hooks_t hooks;

/* Monotonic job ids (skip 0). Released ids are never reused. */
static uint32_t next_job_id = 1;

/* Reentry: assign_job may call worker_lost; nest try until outer unwinds. */
static int try_depth;
static int deferred_try;

static job_slot_t *job_slot_by_id(uint32_t job_id)
{
    int i;

    if (job_id == 0)
        return NULL;
    for (i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == job_id)
            return &jobs[i];
    }
    return NULL;
}

static int worker_holds_active(uint32_t worker_id)
{
    int i;

    if (worker_id == 0)
        return 0;
    for (i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == 0)
            continue;
        if (jobs[i].worker_id != worker_id)
            continue;
        if (jobs[i].state == JOB_ASSIGNED || jobs[i].state == JOB_RUNNING)
            return 1;
    }
    return 0;
}

static uint32_t find_job_held_by(uint32_t worker_id)
{
    int i;

    if (worker_id == 0)
        return 0;
    for (i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == 0)
            continue;
        if (jobs[i].worker_id != worker_id)
            continue;
        if (jobs[i].state == JOB_ASSIGNED || jobs[i].state == JOB_RUNNING)
            return jobs[i].id;
    }
    return 0;
}

static int ring_find(uint32_t worker_id)
{
    int i;

    for (i = 0; i < ring_count; i++) {
        if (ring[i] == worker_id)
            return i;
    }
    return -1;
}

static int hook_is_idle(uint32_t worker_id)
{
    if (!hooks.worker_is_idle)
        return 0;
    return hooks.worker_is_idle(worker_id, hooks.user) ? 1 : 0;
}

static int hook_assign(uint32_t worker_id, uint32_t job_id)
{
    if (!hooks.assign_job)
        return -1;
    return hooks.assign_job(worker_id, job_id, hooks.user);
}

/* next_job_id == 0 means the u32 id space is exhausted (after UINT32_MAX). */
static int advance_next_job_id(void)
{
    if (next_job_id == UINT32_MAX) {
        next_job_id = 0;
        return 0; /* exhausted */
    }
    next_job_id++;
    return 1;
}

void dispatch_init(const dispatch_hooks_t *h)
{
    memset(jobs, 0, sizeof jobs);
    memset(ring, 0, sizeof ring);
    ring_count = 0;
    ring_cursor = 0;
    next_job_id = 1;
    try_depth = 0;
    deferred_try = 0;
    queue_init();
    if (h)
        hooks = *h;
    else
        memset(&hooks, 0, sizeof hooks);
}

/* Unit-test seam: set the next id to hand out (0 = already exhausted). */
void dispatch_debug_set_next_job_id(uint32_t id)
{
    next_job_id = id;
}

int dispatch_worker_add(uint32_t worker_id)
{
    if (worker_id == 0 || ring_count >= MAX_WORKERS)
        return -1;
    if (ring_find(worker_id) >= 0)
        return -1;
    ring[ring_count++] = worker_id;
    return 0;
}

static void ring_remove_at(int idx)
{
    int i;

    for (i = idx; i < ring_count - 1; i++)
        ring[i] = ring[i + 1];
    ring[ring_count - 1] = 0;
    ring_count--;
    if (ring_count == 0)
        ring_cursor = 0;
    else if (ring_cursor > idx)
        ring_cursor--;
    else if (ring_cursor == idx)
        ring_cursor = idx % ring_count;
}

uint32_t dispatch_worker_lost(uint32_t worker_id)
{
    int idx;
    uint32_t held;
    uint32_t requeued = 0;

    idx = ring_find(worker_id);
    if (idx < 0)
        return 0;

    held = find_job_held_by(worker_id);
    if (held != 0) {
        job_slot_t *s = job_slot_by_id(held);

        s->state = JOB_QUEUED;
        s->worker_id = 0;
        if (!queue_contains(held))
            (void)queue_push_front(held);
        requeued = held;
    }

    ring_remove_at(idx);

    if (try_depth > 0)
        deferred_try = 1;
    else
        dispatch_try();

    return requeued;
}

uint32_t dispatch_job_reserve(void)
{
    int i;

    if (next_job_id == 0)
        return 0; /* id space exhausted */

    for (i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == 0) {
            uint32_t id = next_job_id;

            jobs[i].id = id;
            jobs[i].state = JOB_STATE_RESERVED;
            jobs[i].worker_id = 0;
            (void)advance_next_job_id();
            return id;
        }
    }
    return 0;
}

int dispatch_job_commit(uint32_t job_id)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s || s->state != JOB_STATE_RESERVED)
        return -1;
    if (queue_push_back(job_id) != 0)
        return -1;
    s->state = JOB_QUEUED;
    s->worker_id = 0;
    return 0;
}

void dispatch_job_abandon(uint32_t job_id)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s || s->state != JOB_STATE_RESERVED)
        return;
    /* Never published: restore this id as the next to hand out. */
    if (job_id + 1 == next_job_id ||
        (job_id == UINT32_MAX && next_job_id == 0))
        next_job_id = job_id;
    memset(s, 0, sizeof *s);
}

int dispatch_job_info(uint32_t job_id, job_info_t *out)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s || s->state == JOB_STATE_RESERVED)
        return -1;
    if (out) {
        out->id = s->id;
        out->state = s->state;
        out->worker_id = s->worker_id;
    }
    return 0;
}

int dispatch_job_cancel(uint32_t job_id)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s || s->state == JOB_STATE_RESERVED)
        return ERR_NO_SUCH_JOB;
    if (s->state != JOB_QUEUED)
        return ERR_NOT_CANCELLABLE;
    if (queue_remove(job_id) != 0)
        return ERR_NO_SUCH_JOB;
    s->state = JOB_CANCELLED;
    s->worker_id = 0;
    return ERR_NONE;
}

int dispatch_job_mark_running(uint32_t job_id, uint32_t worker_id)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s)
        return -1;
    if (s->state != JOB_ASSIGNED || s->worker_id != worker_id)
        return -1;
    s->state = JOB_RUNNING;
    return 0;
}

int dispatch_job_finish(uint32_t job_id, uint32_t worker_id,
                        uint8_t final_state)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s)
        return -1;
    if (s->state != JOB_RUNNING)
        return -1;
    if (s->worker_id != worker_id)
        return -1;
    if (final_state != JOB_COMPLETED && final_state != JOB_FAILED)
        return -1;
    s->state = final_state;
    s->worker_id = 0;
    return 0;
}

int dispatch_job_release(uint32_t job_id)
{
    job_slot_t *s = job_slot_by_id(job_id);

    if (!s)
        return -1;
    if (s->state != JOB_COMPLETED && s->state != JOB_FAILED &&
        s->state != JOB_CANCELLED)
        return -1;
    /* Retire the id: slot freed, next_job_id unchanged so id is not reused. */
    memset(s, 0, sizeof *s);
    return 0;
}

static int failed_contains(const uint32_t *failed, int n, uint32_t wid)
{
    int i;

    for (i = 0; i < n; i++) {
        if (failed[i] == wid)
            return 1;
    }
    return 0;
}

void dispatch_try(void)
{
    uint32_t failed_ids[MAX_WORKERS];
    int failed_n = 0;

    if (try_depth > 0) {
        deferred_try = 1;
        return;
    }

    try_depth = 1;
    /* Keep failed_ids for the whole outer call, including deferred retries. */
    failed_n = 0;

again:
    deferred_try = 0;

    while (queue_count() > 0) {
        int tried;
        int found = 0;
        uint32_t worker_id = 0;
        uint32_t job_id;
        job_slot_t *s;
        int rc;

        if (ring_count == 0)
            break;

        for (tried = 0; tried < ring_count; tried++) {
            int idx = (ring_cursor + tried) % ring_count;
            uint32_t wid = ring[idx];

            if (failed_contains(failed_ids, failed_n, wid))
                continue;
            if (!hook_is_idle(wid))
                continue;
            if (worker_holds_active(wid))
                continue;

            worker_id = wid;
            found = 1;
            break;
        }

        if (!found)
            break;

        if (queue_pop_front(&job_id) != 0)
            break;

        s = job_slot_by_id(job_id);
        if (!s || s->state != JOB_QUEUED)
            continue;

        rc = hook_assign(worker_id, job_id);
        if (rc != 0) {
            if (!queue_contains(job_id))
                (void)queue_push_front(job_id);
            if (failed_n < MAX_WORKERS &&
                !failed_contains(failed_ids, failed_n, worker_id))
                failed_ids[failed_n++] = worker_id;
            continue;
        }

        /* Hook returned success: only commit if the worker is still in the ring. */
        if (ring_find(worker_id) < 0) {
            if (!queue_contains(job_id))
                (void)queue_push_front(job_id);
            continue;
        }

        s->state = JOB_ASSIGNED;
        s->worker_id = worker_id;
        {
            int cur = ring_find(worker_id);

            if (ring_count > 0 && cur >= 0)
                ring_cursor = (cur + 1) % ring_count;
        }
    }

    if (deferred_try)
        goto again;

    try_depth = 0;
}
