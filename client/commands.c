/*
 * commands.c - status, list and cancel (M5). See commands.h.
 */
#include "commands.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "session.h"

/* TODO: status and cancel are placeholders; list only connects so far. */

int cmd_status(const char *server, uint32_t job_id)
{
    fprintf(stderr, "status of job %lu on %s: not implemented yet\n",
            (unsigned long)job_id, server);
    return EXIT_FAILURE;
}

int cmd_list(const char *server)
{
    int server_fd = session_open(server);

    if (server_fd < 0)
        return EXIT_FAILURE;
    fprintf(stderr, "connected to %s; list is not implemented yet\n", server);
    close(server_fd);
    return EXIT_FAILURE;
}

int cmd_cancel(const char *server, uint32_t job_id)
{
    fprintf(stderr, "cancel job %lu on %s: not implemented yet\n",
            (unsigned long)job_id, server);
    return EXIT_FAILURE;
}
