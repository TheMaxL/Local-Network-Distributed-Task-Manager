/*
 * queue.h - FIFO job-id queue for the LAN-Tasker server (M2).
 *
 * Capacity is MAX_JOBS. Production caller is dispatch.c; unit tests call
 * these entry points directly. M3 should use dispatch.h, not this header.
 */
#ifndef LANTASKER_QUEUE_H
#define LANTASKER_QUEUE_H

#include <stdint.h>

#include "config.h"

void     queue_init(void);
int      queue_count(void);
int      queue_push_back(uint32_t job_id);  /* 0 ok; -1 if 0, dup, or full */
int      queue_push_front(uint32_t job_id); /* Phase 5 / failed-assign restore */
int      queue_pop_front(uint32_t *out);    /* 0 ok; -1 empty */
int      queue_remove(uint32_t job_id);     /* 0 removed; -1 absent */
int      queue_contains(uint32_t job_id);
uint32_t queue_peek(int index);            /* 0 = head; returns 0 if OOR */

#endif /* LANTASKER_QUEUE_H */
