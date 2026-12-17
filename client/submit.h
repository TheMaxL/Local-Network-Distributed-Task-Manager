/*
 * submit.h - submit a job and wait for its result (M5).
 */
#ifndef LANTASKER_SUBMIT_H
#define LANTASKER_SUBMIT_H

/* Returns the exit code for the client program. */
int cmd_submit(const char *server, const char *cfg_path);

#endif /* LANTASKER_SUBMIT_H */
