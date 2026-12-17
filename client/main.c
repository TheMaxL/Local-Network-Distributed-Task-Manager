/*
 * main.c - LAN-Tasker client: command-line entry point (M5).
 *
 * Reads the arguments and calls the matching function. No networking here:
 * submit is in submit.c; status, list and cancel are in commands.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "submit.h"

#define DEFAULT_SERVER "127.0.0.1" /* this computer */
#define EXIT_USAGE     2           /* the command was typed wrong */

static int usage(void)
{
    fprintf(stderr,
            "usage: client [--server IP] submit <task.cfg>\n"
            "       client [--server IP] status <job_id>\n"
            "       client [--server IP] list\n"
            "       client [--server IP] cancel <job_id>\n"
            "The server defaults to " DEFAULT_SERVER " (this computer).\n");
    return EXIT_USAGE;
}

/* Turn "7" into 7. Returns 0, or -1 if text is not a whole number from 1 up. */
static int parse_job_id(const char *text, uint32_t *job_id)
{
    uint64_t value = 0; /* the number read so far */

    for (int i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9')
            return -1;
        value = value * 10 + (uint64_t)(text[i] - '0');
        if (value > UINT32_MAX) /* job ids are u32 on the wire */
            return -1;
    }
    if (value == 0) /* also catches empty text; 0 means "no job" */
        return -1;
    *job_id = (uint32_t)value;
    return 0;
}

int main(int argc, char **argv)
{
    const char *server = DEFAULT_SERVER;
    const char *command, *argument;
    uint32_t job_id;
    int i = 1; /* argv[0] is the program name */

    if (i < argc && strcmp(argv[i], "--server") == 0) {
        if (i + 1 >= argc)
            return usage();
        server = argv[i + 1];
        i += 2;
    }
    if (i >= argc)
        return usage();
    command = argv[i++];

    if (strcmp(command, "list") == 0)
        return i == argc ? cmd_list(server) : usage();

    /* Every other command takes exactly one argument. */
    if (i + 1 != argc)
        return usage();
    argument = argv[i];

    if (strcmp(command, "submit") == 0)
        return cmd_submit(server, argument);

    if (strcmp(command, "status") == 0 || strcmp(command, "cancel") == 0) {
        if (parse_job_id(argument, &job_id) != 0) {
            fprintf(stderr, "client: '%s' is not a valid job id\n", argument);
            return EXIT_USAGE;
        }
        if (strcmp(command, "status") == 0)
            return cmd_status(server, job_id);
        return cmd_cancel(server, job_id);
    }
    return usage();
}
