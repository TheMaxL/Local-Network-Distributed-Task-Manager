/*
 * submit.c - submit a job and wait for its result (M5). See submit.h.
 *
 * Everything that can be checked on this computer is checked before
 * connecting, so a typo in task.cfg never reaches the server.
 */
#include "submit.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfgshim.h" /* TEMPORARY: becomes "taskcfg.h" once M6 is merged */
#include "jobstatus.h"
#include "session.h"
#include "shim.h"    /* TEMPORARY: becomes "transport.h" once M6 is merged */

#define PATH_SIZE   4096
#define EXIT_CTRL_C 130 /* what shells report for a program Ctrl-C stopped */

typedef struct {
    const char *cfg_path;
    char        cfg_text[MAX_CFG_SIZE + 1]; /* sent to the server unchanged */
    uint32_t    cfg_len;
    task_cfg_t  cfg;
    char        input_paths[MAX_INPUTS][PATH_SIZE];
} task_t;

/* ---- step 1: read and check everything locally --------------------------- */

static int read_cfg_file(task_t *task)
{
    FILE *file = fopen(task->cfg_path, "rb");
    size_t length;
    int read_failed;

    if (!file) {
        fprintf(stderr, "client: cannot open %s: %s\n", task->cfg_path,
                strerror(errno));
        return -1;
    }
    /* Asking for one byte more than allowed shows if the file is too big. */
    length = fread(task->cfg_text, 1, sizeof task->cfg_text, file);
    read_failed = ferror(file);
    fclose(file);

    if (read_failed) {
        fprintf(stderr, "client: cannot read %s\n", task->cfg_path);
        return -1;
    }
    if (length > MAX_CFG_SIZE) {
        fprintf(stderr, "client: %s is over %d bytes\n", task->cfg_path,
                MAX_CFG_SIZE);
        return -1;
    }
    if (memchr(task->cfg_text, '\0', length)) {
        fprintf(stderr, "client: %s is not a plain text file\n",
                task->cfg_path);
        return -1;
    }
    task->cfg_text[length] = '\0';
    task->cfg_len = (uint32_t)length;
    return 0;
}

/* Inputs are in the same folder as task.cfg: "jobs/a/task.cfg" and
 * "names.txt" give "jobs/a/names.txt". */
static int find_input(task_t *task, int index)
{
    const char *name = task->cfg.inputs[index];
    char *path = task->input_paths[index];
    const char *last_slash = strrchr(task->cfg_path, '/');
    int folder_len = last_slash ? (int)(last_slash - task->cfg_path) + 1 : 0;
    int path_len = snprintf(path, PATH_SIZE, "%.*s%s", folder_len,
                            task->cfg_path, name);
    struct stat info;

    if (path_len < 0 || path_len >= PATH_SIZE) {
        fprintf(stderr, "client: the path to %s is too long\n", name);
        return -1;
    }
    if (stat(path, &info) != 0 || access(path, R_OK) != 0) {
        fprintf(stderr, "client: cannot read input file %s: %s\n", path,
                strerror(errno));
        return -1;
    }
    if (!S_ISREG(info.st_mode)) {
        fprintf(stderr, "client: input %s is not a regular file\n", path);
        return -1;
    }
    if (info.st_size > (off_t)MAX_INPUT_FILE) {
        fprintf(stderr, "client: input file %s is over %lu bytes\n", path,
                (unsigned long)MAX_INPUT_FILE);
        return -1;
    }
    return 0;
}

static int load_task(task_t *task)
{
    if (read_cfg_file(task) != 0 ||
        cfg_parse(task->cfg_path, task->cfg_text, &task->cfg) != 0)
        return -1;
    for (int i = 0; i < task->cfg.input_count; i++) {
        if (find_input(task, i) != 0)
            return -1;
    }
    return 0;
}

/* ---- step 2: send the job ------------------------------------------------ */

/* JOB_SUBMIT payload: u16 file count, u32 config length, config text. */
static int send_job_submit(int server_fd, const task_t *task)
{
    uint8_t payload[2 + 4 + MAX_CFG_SIZE];

    put_u16(payload, (uint16_t)task->cfg.input_count);
    put_u32(payload + 2, task->cfg_len);
    memcpy(payload + 6, task->cfg_text, task->cfg_len);
    return send_packet(server_fd, MSG_JOB_SUBMIT, 0, payload,
                       6 + task->cfg_len);
}

/* The server gives out the job id later, so these packets use job id 0. */
static int upload_task(int server_fd, const task_t *task)
{
    if (send_job_submit(server_fd, task) != TRANSPORT_OK) {
        fprintf(stderr, "client: could not send the job\n");
        return -1;
    }
    for (int i = 0; i < task->cfg.input_count; i++) {
        if (send_file(server_fd, 0, task->input_paths[i]) != TRANSPORT_OK) {
            fprintf(stderr, "client: could not send %s\n",
                    task->input_paths[i]);
            return -1;
        }
    }
    return 0;
}

/* ---- step 3: wait for the result ------------------------------------------ */

static char stop_message[256]; /* what to print on Ctrl-C */

/* Runs on Ctrl-C. Only a few functions are safe to call in here, so the
 * message is prepared beforehand and printf is not used. */
static void on_ctrl_c(int signal_number)
{
    ssize_t ignored = write(STDERR_FILENO, stop_message, strlen(stop_message));

    (void)ignored;
    (void)signal_number;
    _exit(EXIT_CTRL_C);
}

/* If the server's computer dies or leaves the network, TCP does not tell us.
 * Ask the kernel to check on it, so we give up after about a minute. */
static void detect_dead_server(int server_fd)
{
    int enabled = 1, idle_seconds = 30, retry_seconds = 10, retries = 3;

    setsockopt(server_fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof enabled);
    setsockopt(server_fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle_seconds,
               sizeof idle_seconds);
    setsockopt(server_fd, IPPROTO_TCP, TCP_KEEPINTVL, &retry_seconds,
               sizeof retry_seconds);
    setsockopt(server_fd, IPPROTO_TCP, TCP_KEEPCNT, &retries, sizeof retries);
}

/* Turn the job's ending into our own exit code (a program's is 0 to 255). */
static int exit_code_for(const job_status_t *status)
{
    if (status->state == JOB_COMPLETED)
        return EXIT_SUCCESS;
    if (status->state == JOB_CANCELLED) /* it never ran, so it has no code */
        return EXIT_CLIENT_FAILED;
    if (status->flags & RES_TIMED_OUT)
        return TIMEOUT_EXIT_CODE;
    if (status->exit_code < 1 || status->exit_code > 255)
        return EXIT_FAILURE; /* would not fit, and must not become 0 */
    return status->exit_code;
}

/*
 * Receive one JOB_STATUS and print it. Returns 0, or -1 on failure. When the
 * job has ended, sets *is_done and *exit_code.
 */
static int receive_status(int server_fd, uint32_t job_id, int *is_done,
                          int *exit_code)
{
    pkt_header_t header;
    job_status_t status;
    uint8_t *payload;
    int result;

    if (session_receive(server_fd, MSG_JOB_STATUS, &header, &payload) != 0)
        return -1;
    result = job_status_parse(payload, header.payload_len, &status);
    if (result == 0) {
        *is_done = proto_state_is_final(status.state);
        *exit_code = exit_code_for(&status);
        if (*is_done)
            signal(SIGINT, SIG_DFL); /* "still running" is no longer true */
        result = job_status_print(job_id, &status);
    }
    free(payload);
    return result;
}

/* Returns the exit code for the client program. */
static int wait_for_result(int server_fd, const char *server, uint32_t job_id)
{
    int is_done = 0, exit_code = EXIT_CLIENT_FAILED;

    snprintf(stop_message, sizeof stop_message,
             "\nclient: stopped waiting; job %lu is still on the server.\n"
             "Check on it with: client --server %s status %lu\n",
             (unsigned long)job_id, server, (unsigned long)job_id);
    signal(SIGINT, on_ctrl_c);
    detect_dead_server(server_fd);

    fprintf(stderr, "job %lu: submitted, waiting for the result "
                    "(Ctrl-C stops the waiting, not the job)\n",
            (unsigned long)job_id);
    while (!is_done) {
        if (receive_status(server_fd, job_id, &is_done, &exit_code) != 0) {
            fprintf(stderr, "Check on the job with: "
                            "client --server %s status %lu\n",
                    server, (unsigned long)job_id);
            return EXIT_CLIENT_FAILED;
        }
    }
    return exit_code;
}

/* ---- all steps ------------------------------------------------------------ */

/* Returns the exit code for the client program. */
static int submit_task(int server_fd, const char *server, const task_t *task)
{
    uint32_t job_id;

    if (upload_task(server_fd, task) != 0) {
        /* The server may have said why before it hung up. Tell it we are done
         * sending, so this cannot wait forever, and print its answer. */
        shutdown(server_fd, SHUT_WR);
        (void)session_receive_ack(server_fd, MSG_JOB_SUBMIT, &job_id);
        return EXIT_CLIENT_FAILED;
    }
    if (session_receive_ack(server_fd, MSG_JOB_SUBMIT, &job_id) != 0)
        return EXIT_CLIENT_FAILED;
    return wait_for_result(server_fd, server, job_id);
}

int cmd_submit(const char *server, const char *cfg_path)
{
    static task_t task; /* static: too big to put on the stack */
    int server_fd, exit_code;

    /* If the server hangs up during an upload, let the send fail normally.
     * By default, Linux would end this program without a message. */
    signal(SIGPIPE, SIG_IGN);

    task.cfg_path = cfg_path;
    if (load_task(&task) != 0)
        return EXIT_CLIENT_FAILED;
    server_fd = session_open(server);
    if (server_fd < 0)
        return EXIT_CLIENT_FAILED;
    exit_code = submit_task(server_fd, server, &task);
    close(server_fd);
    return exit_code;
}
