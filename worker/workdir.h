/*
 * workdir.h - per-job temporary directory (M4).
 */
#ifndef LANTASKER_WORKDIR_H
#define LANTASKER_WORKDIR_H

#include <stddef.h>
#include <stdint.h>

/* Create ./workdir.XXXXXX with mkdtemp(). Returns 0 or -1. */
int workdir_create(char *path_out, size_t size);

/*
 * Receive n_files transfers (FILE_BEGIN + FILE_DATA...) for job_id from the
 * server socket and write them into dir. Rejects names that are not bare
 * file names. Returns 0, or -1 on any protocol/IO error (the caller should
 * drop the connection: the stream is no longer in sync).
 */
int workdir_receive_files(int fd, uint32_t job_id, const char *dir,
                          uint16_t n_files);

/* Remove every file in dir, then dir itself. Returns 0 or -1. */
int workdir_cleanup(const char *dir);

#endif /* LANTASKER_WORKDIR_H */
