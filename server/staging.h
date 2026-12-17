/*
 * staging.h - staging/<job_id>/ on disk: receive, stream out, clean up (M3).
 *
 * Layout: staging/<job_id>/task.cfg plus one file per input, flat.
 * Only M3 code touches this directory. Nothing in it survives a restart.
 */
#ifndef LANTASKER_STAGING_H
#define LANTASKER_STAGING_H

#include <stddef.h>
#include <stdint.h>

#include "conn.h"
#include "protocol.h"

#define STAGING_CFG_NAME "task.cfg"

typedef struct {
    char     name[MAX_FILENAME + 1];
    uint32_t size;
} staged_file_t;

/* Create STAGING_DIR and delete job directories left by an earlier run. Call
 * only after bind() succeeded, so a second server cannot wipe a live one. */
int  staging_init(void);
int  staging_create(uint32_t job_id, const void *cfg, size_t cfg_len);
void staging_cleanup(uint32_t job_id); /* rm -rf staging/<job_id>/ */
void staging_cleanup_all(void);

/* Bare file name: no '/', no NUL, not "." or "..", 1..MAX_FILENAME bytes. */
int  staging_name_ok(const uint8_t *name, size_t len);

/* ---- receiving inputs from a client ------------------------------------ */

typedef struct {
    uint32_t       job_id;
    uint16_t       n_files; /* expected */
    uint16_t       n_begun;
    int            fd;      /* file being written, or -1 */
    uint32_t       left;    /* bytes still missing from it */
    staged_file_t *files;   /* caller's array of MAX_INPUTS, filled in */
} staging_rx_t;

void staging_rx_init(staging_rx_t *rx, uint32_t job_id, uint16_t n_files,
                     staged_file_t *files);
/* FILE_BEGIN / FILE_DATA payloads. ERR_NONE or the code to send; ERR_SERVER_FULL
 * means the server could not write the file. */
int  staging_rx_begin(staging_rx_t *rx, const uint8_t *payload, size_t len);
int  staging_rx_data(staging_rx_t *rx, const uint8_t *payload, size_t len);
int  staging_rx_done(const staging_rx_t *rx); /* 1 when every file is complete */
void staging_rx_abort(staging_rx_t *rx);      /* close the open file */

/* ---- streaming a job to a worker --------------------------------------- */

typedef struct {
    int      active;
    uint32_t job_id;
    int      assign_sent;
    uint16_t next; /* index of the next file to begin */
    int      fd;   /* file being read, or -1 */
    uint32_t left;
} staging_tx_t;

void staging_tx_start(staging_tx_t *tx, uint32_t job_id);
void staging_tx_stop(staging_tx_t *tx);
/*
 * Queue JOB_ASSIGN and file chunks on c until its output buffer holds
 * CONN_LOW_WATER bytes or the job is fully sent (tx->active becomes 0).
 * Returns -1 if a staged file can't be read: the job can never run.
 */
int  staging_send_job(staging_tx_t *tx, const staged_file_t *files,
                      uint16_t n_files, conn_t *c);

#endif /* LANTASKER_STAGING_H */
