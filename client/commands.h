/*
 * commands.h - the one-request, one-reply commands (M5).
 */
#ifndef LANTASKER_COMMANDS_H
#define LANTASKER_COMMANDS_H

#include <stdint.h>

/* Each returns the exit code for the client program. */
int cmd_status(const char *server, uint32_t job_id);
int cmd_list(const char *server);
int cmd_cancel(const char *server, uint32_t job_id);

#endif /* LANTASKER_COMMANDS_H */
