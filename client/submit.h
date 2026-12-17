/*
 * submit.h - submit a job and wait for its result (M5).
 */
#ifndef LANTASKER_SUBMIT_H
#define LANTASKER_SUBMIT_H

/* Exit code of "client submit" when there is no job result to report. */
#define EXIT_CLIENT_FAILED 125

/*
 * Returns the exit code for the client program:
 *   0      the job completed
 *   1-255  the job failed with this exit code (124: it timed out)
 *   125    the client failed, or the job was cancelled before it ran
 * Ctrl-C while waiting ends the program with 130; the job keeps going.
 */
int cmd_submit(const char *server, const char *cfg_path);

#endif /* LANTASKER_SUBMIT_H */
