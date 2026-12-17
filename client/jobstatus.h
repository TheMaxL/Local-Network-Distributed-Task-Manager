/*
 * jobstatus.h - read and print a JOB_STATUS packet (M5).
 */
#ifndef LANTASKER_JOBSTATUS_H
#define LANTASKER_JOBSTATUS_H

#include <stdint.h>

#include "protocol.h"

typedef struct {
    uint8_t        state; /* enum job_state */

    /* The result. Only filled in when the state is final, otherwise zero. */
    int32_t        exit_code;
    uint8_t        flags;            /* RES_* bits */
    const uint8_t *output;           /* what the job wrote to stdout */
    uint32_t       output_len;
    const uint8_t *error_output;     /* what the job wrote to stderr */
    uint32_t       error_output_len;
} job_status_t;

/*
 * Read a JOB_STATUS payload. Returns 0, or -1 after printing that it is
 * malformed. The output pointers point into payload, so free it last.
 */
int job_status_parse(const uint8_t *payload, uint32_t payload_len,
                     job_status_t *status);

/*
 * Print the job's stdout to our stdout and its stderr to our stderr, then one
 * line about the job. That line goes to stderr, so "client ... > file" saves
 * exactly what the job wrote. Returns -1 if writing failed (disk full, say).
 */
int job_status_print(uint32_t job_id, const job_status_t *status);

#endif /* LANTASKER_JOBSTATUS_H */
