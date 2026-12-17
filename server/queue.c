/*
 * queue.c - ring-buffer FIFO of job ids (M2).
 */
#include "queue.h"

#include <string.h>

static uint32_t q_ids[MAX_JOBS];
static int q_head;  /* index of oldest element */
static int q_count;

void queue_init(void)
{
    memset(q_ids, 0, sizeof q_ids);
    q_head = 0;
    q_count = 0;
}

int queue_count(void)
{
    return q_count;
}

static int queue_index_of(uint32_t job_id)
{
    int i;

    for (i = 0; i < q_count; i++) {
        int idx = (q_head + i) % MAX_JOBS;
        if (q_ids[idx] == job_id)
            return i;
    }
    return -1;
}

int queue_contains(uint32_t job_id)
{
    if (job_id == 0)
        return 0;
    return queue_index_of(job_id) >= 0;
}

int queue_push_back(uint32_t job_id)
{
    int tail;

    if (job_id == 0 || q_count >= MAX_JOBS || queue_contains(job_id))
        return -1;

    tail = (q_head + q_count) % MAX_JOBS;
    q_ids[tail] = job_id;
    q_count++;
    return 0;
}

int queue_push_front(uint32_t job_id)
{
    if (job_id == 0 || q_count >= MAX_JOBS || queue_contains(job_id))
        return -1;

    q_head = (q_head - 1 + MAX_JOBS) % MAX_JOBS;
    q_ids[q_head] = job_id;
    q_count++;
    return 0;
}

int queue_pop_front(uint32_t *out)
{
    uint32_t id;

    if (q_count == 0)
        return -1;

    id = q_ids[q_head];
    q_ids[q_head] = 0;
    q_head = (q_head + 1) % MAX_JOBS;
    q_count--;
    if (out)
        *out = id;
    return 0;
}

int queue_remove(uint32_t job_id)
{
    int pos;
    int i;

    if (job_id == 0)
        return -1;

    pos = queue_index_of(job_id);
    if (pos < 0)
        return -1;

    /* Shift elements toward the head gap to close the hole. */
    for (i = pos; i < q_count - 1; i++) {
        int from = (q_head + i + 1) % MAX_JOBS;
        int to = (q_head + i) % MAX_JOBS;
        q_ids[to] = q_ids[from];
    }
    {
        int last = (q_head + q_count - 1) % MAX_JOBS;
        q_ids[last] = 0;
    }
    q_count--;
    return 0;
}

uint32_t queue_peek(int index)
{
    if (index < 0 || index >= q_count)
        return 0;
    return q_ids[(q_head + index) % MAX_JOBS];
}
