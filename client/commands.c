/*
 * commands.c - status, list and cancel (M5). See commands.h.
 */
#include "commands.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "jobstatus.h"
#include "session.h"
#include "shim.h" /* TEMPORARY: becomes "transport.h" once M6 is merged */

/* Bytes per job in LIST_RESP before the command text:
 * u32 job_id, u8 state, u32 worker_id, u16 command length. */
#define LIST_ENTRY_FIXED_SIZE 11u

/* These requests have no payload; the job id, if any, is in the header. */
static int send_request(int server_fd, uint8_t request_type, uint32_t job_id)
{
    if (send_packet(server_fd, request_type, job_id, NULL, 0) == TRANSPORT_OK)
        return 0;
    fprintf(stderr, "client: could not send the request\n");
    return -1;
}

/* ---- list ---------------------------------------------------------------- */

/* Control characters could mess up the terminal, so show them as '?'. */
static void print_command(const uint8_t *command, uint16_t command_len)
{
    for (uint16_t i = 0; i < command_len; i++) {
        int is_control = command[i] < 0x20 || command[i] == 0x7F;

        putchar(is_control ? '?' : command[i]);
    }
    putchar('\n');
}

/* Payload: u16 job count, then that many entries. Returns -1 if malformed. */
static int print_job_list(const uint8_t *payload, uint32_t payload_len)
{
    uint32_t offset = 2; /* where the next entry starts */
    uint16_t job_count;

    if (payload_len < 2)
        return -1;
    job_count = get_u16(payload);
    if (job_count == 0) {
        printf("no jobs\n");
        return 0;
    }

    printf("%-10s  %-9s  %-6s  %s\n", "JOB", "STATE", "WORKER", "COMMAND");
    for (uint16_t i = 0; i < job_count; i++) {
        const uint8_t *entry = payload + offset;
        uint32_t job_id, worker_id;
        uint16_t command_len;
        uint8_t state;

        if (payload_len - offset < LIST_ENTRY_FIXED_SIZE)
            return -1;
        job_id = get_u32(entry);
        state = get_u8(entry + 4);
        worker_id = get_u32(entry + 5);
        command_len = get_u16(entry + 9);
        if (payload_len - offset - LIST_ENTRY_FIXED_SIZE < command_len)
            return -1;

        printf("%-10lu  %-9s  ", (unsigned long)job_id,
               proto_state_name(state));
        if (worker_id == 0) /* not on a worker right now */
            printf("%-6s  ", "-");
        else
            printf("%-6lu  ", (unsigned long)worker_id);
        print_command(entry + LIST_ENTRY_FIXED_SIZE, command_len);

        offset += LIST_ENTRY_FIXED_SIZE + command_len;
    }
    return 0;
}

/* Ask for the list on an open connection and print it. */
static int request_list(int server_fd)
{
    pkt_header_t header;
    uint8_t *payload;
    int result;

    if (send_request(server_fd, MSG_LIST_REQ, 0) != 0 ||
        session_receive(server_fd, MSG_LIST_RESP, &header, &payload) != 0)
        return EXIT_FAILURE;

    result = print_job_list(payload, header.payload_len);
    free(payload);
    if (result != 0) {
        fprintf(stderr, "client: the server sent a malformed job list\n");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int cmd_list(const char *server)
{
    int server_fd = session_open(server);
    int exit_code;

    if (server_fd < 0)
        return EXIT_FAILURE;
    exit_code = request_list(server_fd);
    close(server_fd);
    return exit_code;
}

/* ---- status -------------------------------------------------------------- */

/* Ask for one job's status on an open connection and print it. */
static int request_status(int server_fd, uint32_t job_id)
{
    pkt_header_t header;
    job_status_t status;
    uint8_t *payload;
    int result;

    if (send_request(server_fd, MSG_STATUS_REQ, job_id) != 0 ||
        session_receive(server_fd, MSG_JOB_STATUS, &header, &payload) != 0)
        return EXIT_FAILURE;

    result = job_status_parse(payload, header.payload_len, &status);
    if (result == 0)
        result = job_status_print(job_id, &status);
    free(payload);
    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int cmd_status(const char *server, uint32_t job_id)
{
    int server_fd = session_open(server);
    int exit_code;

    if (server_fd < 0)
        return EXIT_FAILURE;
    exit_code = request_status(server_fd, job_id);
    close(server_fd);
    return exit_code;
}

/* ---- cancel -------------------------------------------------------------- */

/* Ask to cancel one job on an open connection. Only queued jobs can be. */
static int request_cancel(int server_fd, uint32_t job_id)
{
    uint32_t cancelled_id;

    if (send_request(server_fd, MSG_CANCEL_REQ, job_id) != 0 ||
        session_receive_ack(server_fd, MSG_CANCEL_REQ, &cancelled_id) != 0)
        return EXIT_FAILURE;
    printf("job %lu: CANCELLED\n", (unsigned long)cancelled_id);
    return EXIT_SUCCESS;
}

int cmd_cancel(const char *server, uint32_t job_id)
{
    int server_fd = session_open(server);
    int exit_code;

    if (server_fd < 0)
        return EXIT_FAILURE;
    exit_code = request_cancel(server_fd, job_id);
    close(server_fd);
    return exit_code;
}
