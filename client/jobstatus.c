/*
 * jobstatus.c - read and print a JOB_STATUS packet (M5). See jobstatus.h.
 */
#include "jobstatus.h"

#include <stdio.h>
#include <string.h>

/* ---- reading ------------------------------------------------------------- */

/*
 * Read "u32 length + bytes" at *offset and move *offset past it.
 * Returns -1 if the payload ends too early.
 */
static int read_output(const uint8_t *payload, uint32_t payload_len,
                       uint32_t *offset, const uint8_t **text,
                       uint32_t *text_len)
{
    if (payload_len - *offset < 4)
        return -1;
    *text_len = get_u32(payload + *offset);
    *offset += 4;
    if (payload_len - *offset < *text_len)
        return -1;
    *text = payload + *offset;
    *offset += *text_len;
    return 0;
}

/* Result block: i32 exit_code, u8 flags, then stdout and stderr. */
static int read_result(const uint8_t *payload, uint32_t payload_len,
                       job_status_t *status)
{
    uint32_t offset = 1; /* just after the state */

    if (payload_len - offset < 5)
        return -1;
    status->exit_code = get_i32(payload + offset);
    status->flags = get_u8(payload + offset + 4);
    offset += 5;

    if (read_output(payload, payload_len, &offset, &status->output,
                    &status->output_len) != 0 ||
        read_output(payload, payload_len, &offset, &status->error_output,
                    &status->error_output_len) != 0)
        return -1;
    return offset == payload_len ? 0 : -1; /* nothing may be left over */
}

int job_status_parse(const uint8_t *payload, uint32_t payload_len,
                     job_status_t *status)
{
    int result = -1;

    memset(status, 0, sizeof *status);
    if (payload_len >= 1) {
        status->state = get_u8(payload);
        if (proto_state_is_final(status->state))
            result = read_result(payload, payload_len, status);
        else
            result = payload_len == 1 ? 0 : -1;
    }
    if (result != 0)
        fprintf(stderr, "client: the server sent a malformed job status\n");
    return result;
}

/* ---- printing ------------------------------------------------------------ */

static int print_output(FILE *stream, const uint8_t *text, uint32_t text_len)
{
    if (text_len == 0)
        return 0;
    if (fwrite(text, 1, text_len, stream) != text_len || fflush(stream) != 0)
        return -1;
    /* Start our own line on a new one, without adding to the job's stdout. */
    if (text[text_len - 1] != '\n')
        fputc('\n', stderr);
    return 0;
}

int job_status_print(uint32_t job_id, const job_status_t *status)
{
    unsigned long id = job_id;
    int result = 0;

    if (print_output(stdout, status->output, status->output_len) != 0 ||
        print_output(stderr, status->error_output,
                     status->error_output_len) != 0) {
        fprintf(stderr, "client: could not write the job's output\n");
        result = -1;
    }
    if (status->flags & RES_STDOUT_TRUNC)
        fprintf(stderr, "job %lu: stdout was cut off at %d bytes\n", id,
                MAX_OUTPUT);
    if (status->flags & RES_STDERR_TRUNC)
        fprintf(stderr, "job %lu: stderr was cut off at %d bytes\n", id,
                MAX_OUTPUT);

    fprintf(stderr, "job %lu: %s", id, proto_state_name(status->state));
    if (status->flags & RES_TIMED_OUT)
        fprintf(stderr, " (timed out)");
    else if (status->state == JOB_COMPLETED || status->state == JOB_FAILED)
        fprintf(stderr, " (exit code %ld)", (long)status->exit_code);
    fputc('\n', stderr);
    return result;
}
