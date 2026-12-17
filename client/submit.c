/*
 * submit.c - submit a job and wait for its result (M5). See submit.h.
 */
#include "submit.h"

#include <stdio.h>
#include <stdlib.h>

int cmd_submit(const char *server, const char *cfg_path)
{
    /* TODO: placeholder until the connection code exists. */
    fprintf(stderr, "submit %s to %s: not implemented yet\n", cfg_path, server);
    return EXIT_FAILURE;
}
