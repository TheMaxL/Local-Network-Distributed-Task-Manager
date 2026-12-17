/*
 * jobs.c - job metadata and results (M3). See jobs.h.
 */
#include "jobs.h"

#include <stdlib.h>
#include <string.h>

#include "dispatch.h"

static job_t jobs[MAX_JOBS];
static uint64_t next_finish_seq = 1;

static void slot_clear(job_t *j)
{
    free(j->result);
    memset(j, 0, sizeof *j);
}

static int release_oldest_finished(void)
{
    job_t *old = NULL;

    for (int i = 0; i < MAX_JOBS; i++) {
        job_t *j = &jobs[i];

        if (j->id != 0 && j->finish_seq != 0 &&
            (!old || j->finish_seq < old->finish_seq))
            old = j;
    }
    if (!old || dispatch_job_release(old->id) != 0)
        return -1;
    slot_clear(old);
    return 0;
}

job_t *job_new(uint32_t submitter)
{
    uint32_t id = dispatch_job_reserve();

    if (id == 0 && release_oldest_finished() == 0)
        id = dispatch_job_reserve();
    if (id == 0)
        return NULL;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == 0) {
            jobs[i].id = id;
            jobs[i].submitter = submitter;
            return &jobs[i];
        }
    }
    dispatch_job_abandon(id); /* unreachable: both tables hold MAX_JOBS */
    return NULL;
}

job_t *job_get(uint32_t job_id)
{
    if (job_id == 0)
        return NULL;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].id == job_id)
            return &jobs[i];
    }
    return NULL;
}

job_t *job_at(int slot)
{
    return slot >= 0 && slot < MAX_JOBS && jobs[slot].id ? &jobs[slot] : NULL;
}

void job_abandon(job_t *j)
{
    staging_cleanup(j->id);
    dispatch_job_abandon(j->id);
    slot_clear(j);
}

void job_set_result(job_t *j, const uint8_t *block, uint32_t len)
{
    free(j->result);
    j->result = malloc(len);
    j->result_len = 0;
    if (j->result) {
        memcpy(j->result, block, len);
        j->result_len = len;
    } else {
        SRV_LOG("job %lu: out of memory, output lost", (unsigned long)j->id);
    }
    j->finish_seq = next_finish_seq++;
}

void jobs_free_all(void)
{
    for (int i = 0; i < MAX_JOBS; i++)
        slot_clear(&jobs[i]);
}

/* ---- result block (protocol.md section 3) ------------------------------- */

uint32_t result_block_make(uint8_t *out, int32_t exit_code, uint8_t flags,
                           const char *err)
{
    uint32_t n = (uint32_t)strlen(err);

    put_i32(out, exit_code);
    put_u8(out + 4, flags);
    put_u32(out + 5, 0);
    put_u32(out + 9, n);
    memcpy(out + RESULT_FIXED_SIZE, err, n);
    return RESULT_FIXED_SIZE + n;
}

int result_block_ok(const uint8_t *buf, size_t len)
{
    uint32_t out_len, err_len;

    if (len < RESULT_FIXED_SIZE)
        return 0;
    out_len = get_u32(buf + 5);
    if (out_len > MAX_OUTPUT || len < RESULT_FIXED_SIZE + (size_t)out_len)
        return 0;
    err_len = get_u32(buf + 9 + out_len);
    return err_len <= MAX_OUTPUT &&
           len == RESULT_FIXED_SIZE + (size_t)out_len + err_len;
}
