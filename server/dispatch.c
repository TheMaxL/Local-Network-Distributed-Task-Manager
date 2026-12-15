/*
 * dispatch.c - FIFO dequeue + round-robin assign + disconnect requeue (M2).
 */
#include "dispatch.h"

#include <string.h>

#include "queue.h"

/* Internal slot state 0 = reserved (not a wire state). Free slots have id==0. */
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

static int job_valid_id(uint32_t job_id)
{
    return job_id >= 1 && job_id <= MAX_JOBS;
}

static job_slot_t *job_slot(uint32_t job_id)
{
    if (!job_valid_id(job_id))
        return NULL;
    return &jobs[job_id - 1];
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

void dispatch_init(const dispatch_hooks_t *h)
{
    memset(jobs, 0, sizeof jobs);
    memset(ring, 0, sizeof ring);
    ring_count = 0;
    ring_cursor = 0;
    queue_init();
    if (h)
        hooks = *h;
    else
        memset(&hooks, 0, sizeof hooks);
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

static uint32_t find_job_held_by(uint32_t worker_id)
{
    int i;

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
        job_slot_t *s = job_slot(held);
        s->state = JOB_QUEUED;
        s->worker_id = 0;
        (void)queue_push_front(held);
        requeued = held;
    }

    /* Compact the ring and keep the next survivor as the next cursor. */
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
        /* if cursor < idx, unchanged */
    }

    dispatch_try();
    return requeued;
}

uint32_t dispatch_job_reserve(void)
{
    uint32_t i;

    for (i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == 0) {
            jobs[i].id = i + 1;
            jobs[i].state = 0; /* reserved */
            jobs[i].worker_id = 0;
            return jobs[i].id;
        }
    }
    return 0;
}

int dispatch_job_commit(uint32_t job_id)
{
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id || s->state != 0)
        return -1;
    if (queue_push_back(job_id) != 0)
        return -1;
    s->state = JOB_QUEUED;
    s->worker_id = 0;
    return 0;
}

void dispatch_job_abandon(uint32_t job_id)
{
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id || s->state != 0)
        return;
    memset(s, 0, sizeof *s);
}

int dispatch_job_info(uint32_t job_id, job_info_t *out)
{
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id || s->state == 0)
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
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id || s->state == 0)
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
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id)
        return -1;
    if (s->state != JOB_ASSIGNED || s->worker_id != worker_id)
        return -1;
    s->state = JOB_RUNNING;
    return 0;
}

int dispatch_job_finish(uint32_t job_id, uint32_t worker_id,
                        uint8_t final_state)
{
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id)
        return -1;
    if (s->state != JOB_ASSIGNED && s->state != JOB_RUNNING)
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
    job_slot_t *s = job_slot(job_id);

    if (!s || s->id != job_id)
        return -1;
    if (s->state != JOB_COMPLETED && s->state != JOB_FAILED &&
        s->state != JOB_CANCELLED)
        return -1;
    memset(s, 0, sizeof *s);
    return 0;
}

void dispatch_try(void)
{
    /* failed_assign[i] = 1 if ring[i] already rejected assign this call. */
    uint8_t failed_assign[MAX_WORKERS];

    memset(failed_assign, 0, sizeof failed_assign);

    while (queue_count() > 0) {
        int tried;
        int found = 0;
        uint32_t worker_id = 0;
        uint32_t job_id;
        job_slot_t *s;
        int wi = 0;

        if (ring_count == 0)
            return;

        for (tried = 0; tried < ring_count; tried++) {
            int idx = (ring_cursor + tried) % ring_count;
            uint32_t wid = ring[idx];

            if (failed_assign[idx])
                continue;
            if (!hook_is_idle(wid))
                continue;
            if (worker_holds_active(wid))
                continue;

            worker_id = wid;
            wi = idx;
            found = 1;
            break;
        }

        if (!found)
            return;

        if (queue_pop_front(&job_id) != 0)
            return;

        s = job_slot(job_id);
        if (!s || s->id != job_id || s->state != JOB_QUEUED) {
            /* Drop a corrupt head so later queued jobs can still assign. */
            continue;
        }

        if (hook_assign(worker_id, job_id) != 0) {
            (void)queue_push_front(job_id);
            failed_assign[wi] = 1;
            continue;
        }

        s->state = JOB_ASSIGNED;
        s->worker_id = worker_id;
        ring_cursor = (wi + 1) % ring_count;
    }
}
