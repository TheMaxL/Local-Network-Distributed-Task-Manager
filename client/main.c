/*
 * main.c - LAN-Tasker client: command-line entry point (M5).
 *
 * Starting point only: prints the planned commands. Submit will live in
 * submit.c; status, list and cancel in commands.c.
 */
#include <stdio.h>

int main(void)
{
    fprintf(stderr,
            "usage: client submit <task.cfg>\n"
            "       client status <job_id>\n"
            "       client list\n"
            "       client cancel <job_id>\n"
            "(not implemented yet)\n");
    return 1;
}
