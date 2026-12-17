#ifndef TASKCFG_H
#define TASKCFG_H

#include <stddef.h>
#include "config.h"

#define TASKCFG_MAX_TIMEOUT_S 86400

typedef struct {
    char  *cmd;                 /* CMD=... (required) */
    char **inputs;              /* Inputs=a,b,c (optional) */
    int    n_inputs;
    int    timeout_s;           /* Timeout=30 (default DEFAULT_TIMEOUT_S) */
} taskcfg_t;

/* Parse a task.cfg file. Returns 0 on success, -1 on error. */
int  taskcfg_parse(const char *path, taskcfg_t *out);

/* Validate: CMD non-empty, n_inputs <= MAX_INPUTS, inputs have no '/'. */
int  taskcfg_validate(const taskcfg_t *cfg);

/* Free dynamically allocated fields. */
void taskcfg_free(taskcfg_t *cfg);

#endif /* TASKCFG_H */