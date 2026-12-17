/*
 * exec.h - run one job's command with fork/exec, timeout and capture (M4).
 */
#ifndef LANTASKER_EXEC_H
#define LANTASKER_EXEC_H

#include <stdint.h>

typedef struct {
    int32_t  exit_code;     /* TIMEOUT_EXIT_CODE on timeout, 128+sig if killed */
    uint8_t  flags;         /* RES_TIMED_OUT | RES_STDOUT_TRUNC | RES_STDERR_TRUNC */
    uint8_t *out;           /* malloc'd, out_len bytes (<= MAX_OUTPUT) */
    uint32_t out_len;
    uint8_t *err;           /* malloc'd, err_len bytes (<= MAX_OUTPUT) */
    uint32_t err_len;
} exec_result_t;

/* Called in the parent right after a successful fork() (send JOB_STARTED). */
typedef void (*exec_started_fn)(void *arg);

/*
 * Run "/bin/sh -c cmd" inside workdir. Captures stdout and stderr (each
 * truncated to MAX_OUTPUT), kills the whole process group with SIGKILL after
 * timeout_s seconds. Returns 0 with *res filled (free with exec_result_free),
 * or -1 if the job could not be started (pipe/fork/malloc failure).
 */
int exec_run(const char *cmd, int timeout_s, const char *workdir,
             exec_started_fn started, void *arg, exec_result_t *res);

void exec_result_free(exec_result_t *res);

#endif /* LANTASKER_EXEC_H */
