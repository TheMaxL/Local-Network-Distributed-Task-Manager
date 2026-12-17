/*
 * commands.c - status, list and cancel (M5). See commands.h.
 */
#include "commands.h"

#include <stdio.h>
#include <stdlib.h>

/* TODO: placeholders until the connection code exists. */

int cmd_status(const char *server, uint32_t job_id)
{
    fprintf(stderr, "status of job %lu on %s: not implemented yet\n",
            (unsigned long)job_id, server);
    return EXIT_FAILURE;
}

int cmd_list(const char *server)
{
    fprintf(stderr, "list jobs on %s: not implemented yet\n", server);
    return EXIT_FAILURE;
}

int cmd_cancel(const char *server, uint32_t job_id)
{
    fprintf(stderr, "cancel job %lu on %s: not implemented yet\n",
            (unsigned long)job_id, server);
    return EXIT_FAILURE;
}
