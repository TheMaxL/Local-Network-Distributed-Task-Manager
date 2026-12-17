/*
 * config.h - LAN-Tasker ports, sizes, limits and paths.
 *
 * Owner: M1. Every value can be overridden at build time, e.g.
 *   make CFLAGS_EXTRA='-DTCP_PORT=6001'
 */
#ifndef LANTASKER_CONFIG_H
#define LANTASKER_CONFIG_H

/* ---- Network ---- */
#ifndef TCP_PORT
#define TCP_PORT 50001                 /* clients + workers -> server */
#endif
#ifndef UDP_PORT
#define UDP_PORT 50000                 /* SERVER_HERE beacon (server -> LAN) */
#endif
#ifndef BEACON_INTERVAL_MS
#define BEACON_INTERVAL_MS 2000        /* SERVER_HERE period */
#endif

/* ---- Packet / transfer sizes (bytes) ---- */
#ifndef CHUNK_SIZE
#define CHUNK_SIZE 32768               /* max FILE_DATA payload */
#endif
#ifndef MAX_OUTPUT
#define MAX_OUTPUT 65536               /* stdout / stderr cap, each */
#endif
#ifndef MAX_PAYLOAD
#define MAX_PAYLOAD 262144             /* any single packet payload */
#endif
#ifndef MAX_CFG_SIZE
#define MAX_CFG_SIZE 4096              /* raw task.cfg */
#endif
#ifndef MAX_INPUT_FILE
#define MAX_INPUT_FILE (64u * 1024u * 1024u)  /* one input file */
#endif

/* ---- Limits ---- */
#ifndef MAX_WORKERS
#define MAX_WORKERS 32
#endif
#ifndef MAX_CLIENTS
#define MAX_CLIENTS 64
#endif
#ifndef MAX_JOBS
#define MAX_JOBS 256
#endif
#ifndef MAX_INPUTS
#define MAX_INPUTS 16                  /* files per task */
#endif
#ifndef MAX_FILENAME
#define MAX_FILENAME 255
#endif
#ifndef MAX_HOSTNAME
#define MAX_HOSTNAME 64
#endif
#ifndef LIST_CMD_MAX
#define LIST_CMD_MAX 64                /* cmd bytes shown per LIST_RESP entry */
#endif

/* ---- Execution ---- */
#ifndef DEFAULT_TIMEOUT_S
#define DEFAULT_TIMEOUT_S 60           /* when task.cfg has no Timeout */
#endif
#ifndef TIMEOUT_EXIT_CODE
#define TIMEOUT_EXIT_CODE 124          /* exit code reported on timeout */
#endif

/* ---- Paths (relative to each binary's working directory) ---- */
#ifndef STAGING_DIR
#define STAGING_DIR "staging"          /* server: staging/<job_id>/ */
#endif
#ifndef WORKDIR_TEMPLATE
#define WORKDIR_TEMPLATE "workdir.XXXXXX" /* worker: mkdtemp() template */
#endif

#endif /* LANTASKER_CONFIG_H */
