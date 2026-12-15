/*
 * dispatch.h - job slots, worker ring, and round-robin assign (M2).
 *
 * M3 installs hooks for IDLE checks and JOB_ASSIGN I/O. This module never
 * touches sockets or staging paths.
 */
#ifndef LANTASKER_DISPATCH_H
#define LANTASKER_DISPATCH_H

#include <stdint.h>

#include "protocol.h"

typedef int (*dispatch_idle_fn)(uint32_t worker_id, void *user);
typedef int (*dispatch_assign_fn)(uint32_t worker_id, uint32_t job_id,
                                  void *user);

typedef struct {
    dispatch_idle_fn   worker_is_idle; /* 1 = connected and IDLE */
    dispatch_assign_fn assign_job;     /* 0 = assign accepted; else fail */
    void              *user;
} dispatch_hooks_t;

typedef struct {
    uint32_t id;
    uint8_t  state;     /* enum job_state */
    uint32_t worker_id; /* 0 if none */
} job_info_t;

void     dispatch_init(const dispatch_hooks_t *hooks);
int      dispatch_worker_add(uint32_t worker_id);
uint32_t dispatch_worker_lost(uint32_t worker_id); /* requeued job_id or 0 */

uint32_t dispatch_job_reserve(void);               /* 1..MAX_JOBS or 0 if full */
int      dispatch_job_commit(uint32_t job_id);     /* -> QUEUED + push_back */
void     dispatch_job_abandon(uint32_t job_id);

int      dispatch_job_info(uint32_t job_id, job_info_t *out);
int      dispatch_job_cancel(uint32_t job_id);
int      dispatch_job_mark_running(uint32_t job_id, uint32_t worker_id);
int      dispatch_job_finish(uint32_t job_id, uint32_t worker_id,
                             uint8_t final_state);
int      dispatch_job_release(uint32_t job_id);

void     dispatch_try(void);

#endif /* LANTASKER_DISPATCH_H */
