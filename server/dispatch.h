/*
 * dispatch.h - job slots, worker ring, and round-robin assign (M2).
 *
 * M3 installs hooks for IDLE checks and JOB_ASSIGN I/O. This module never
 * touches sockets or staging paths.
 *
 * Return codes
 *   dispatch_worker_add / commit / mark_running / finish / release:
 *     0 on success, -1 on failure.
 *   dispatch_job_cancel:
 *     ERR_NONE, ERR_NO_SUCH_JOB, or ERR_NOT_CANCELLABLE (never negative —
 *     do not use `if (cancel(...) < 0)`).
 *   dispatch_job_reserve:
 *     nonzero job id, or 0 if the slot table is full OR the u32 id space is
 *     exhausted (after UINT32_MAX was issued). Released ids are never reused.
 *     Abandoning an unpublished reservation of the final id (UINT32_MAX)
 *     restores that id so the next reserve can succeed again.
 *   dispatch_worker_lost:
 *     the job id that was requeued, or 0. That id may already be ASSIGNED
 *     again if another idle worker took it inside the call.
 *
 * When to call dispatch_try (M3)
 *   Worker HELLO:     worker_add → dispatch_try
 *   Submit staged:    commit → send JOB_STATUS{QUEUED} → dispatch_try
 *   JOB_RESULT:       finish → mark worker IDLE → final status → dispatch_try
 *   Disconnect:       close fd → worker_lost (calls dispatch_try itself)
 *
 * assign_job must not assume it is safe to ignore reentry: if it calls
 * worker_lost (e.g. on EPIPE), nested dispatch_try is deferred until the
 * outer try unwinds. On success, assign_job must leave the worker BUSY.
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
    uint8_t  state;     /* enum job_state (wire states only in info) */
    uint32_t worker_id; /* 0 if none */
} job_info_t;

void     dispatch_init(const dispatch_hooks_t *hooks);
int      dispatch_worker_add(uint32_t worker_id); /* 0 / -1 */
uint32_t dispatch_worker_lost(uint32_t worker_id); /* requeued job_id or 0 */

uint32_t dispatch_job_reserve(void); /* monotonic id, or 0 if full/exhausted */
int      dispatch_job_commit(uint32_t job_id); /* 0 / -1; QUEUED + push_back */
void     dispatch_job_abandon(uint32_t job_id); /* drop reserved; may restore id */

/* Unit tests only: set next id to issue (0 = exhausted). */
void     dispatch_debug_set_next_job_id(uint32_t id);

int      dispatch_job_info(uint32_t job_id, job_info_t *out); /* 0 / -1 */
int      dispatch_job_cancel(uint32_t job_id); /* ERR_* above */
int      dispatch_job_mark_running(uint32_t job_id, uint32_t worker_id);
int      dispatch_job_finish(uint32_t job_id, uint32_t worker_id,
                             uint8_t final_state); /* RUNNING only */
int      dispatch_job_release(uint32_t job_id); /* free terminal slot; id retired */

void     dispatch_try(void);

#endif /* LANTASKER_DISPATCH_H */
