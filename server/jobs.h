/*
 * jobs.h - per-job data that dispatch.c does not hold (M3).
 *
 * dispatch.c (M2) owns the state machine and the assigned worker. This table
 * adds what the I/O side needs: the command text, the staged files, who
 * submitted the job, and its result. Ids always come from dispatch.
 */
#ifndef LANTASKER_JOBS_H
#define LANTASKER_JOBS_H

#include <stddef.h>
#include <stdint.h>

#include "protocol.h"
#include "staging.h"

#define RESULT_FIXED_SIZE 13u /* i32 exit, u8 flags, u32 out_len, u32 err_len */

typedef struct {
    uint32_t      id;        /* 0 = free slot */
    uint32_t      submitter; /* conn_t serial; the client may be gone */
    char          cmd[LIST_CMD_MAX + 1];
    uint16_t      n_files;
    staged_file_t files[MAX_INPUTS];
    uint8_t      *result;    /* raw result block; NULL until the job ends */
    uint32_t      result_len;
    uint64_t      finish_seq; /* order of finishing; 0 = not finished */
} job_t;

/*
 * Reserve an id and a slot. Finished jobs are kept for STATUS_REQ; when all
 * MAX_JOBS slots are in use the one that finished first is released to make
 * room. NULL if every job is still unfinished (ERR_SERVER_FULL).
 */
job_t *job_new(uint32_t submitter);
job_t *job_get(uint32_t job_id); /* includes jobs still uploading */
job_t *job_at(int slot);         /* slot 0..MAX_JOBS-1, or NULL if free */
void   job_abandon(job_t *j);    /* upload failed: drop id, slot and staging */

/* Store the result block of a job that just became final. */
void   job_set_result(job_t *j, const uint8_t *block, uint32_t len);
void   jobs_free_all(void);

/* Build a result block with empty stdout. Returns its length. cap must be at
 * least RESULT_FIXED_SIZE + strlen(err). */
uint32_t result_block_make(uint8_t *out, int32_t exit_code, uint8_t flags,
                           const char *err);
/* 1 if buf is exactly one well-formed result block. */
int result_block_ok(const uint8_t *buf, size_t len);

#endif /* LANTASKER_JOBS_H */
