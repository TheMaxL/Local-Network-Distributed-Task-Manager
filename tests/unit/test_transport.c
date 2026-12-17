#include "test_harness.h"
#include "transport.h"
#include "protocol.h"
#include "crc32.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

struct send_arg {
    int fd;
    uint8_t type;
    uint32_t job_id;
    const char *payload;
    uint32_t len;
    int result;
};

static void *sender_thread(void *arg) {
    struct send_arg *a = (struct send_arg *)arg;
    a->result = send_packet(a->fd, a->type, a->job_id, a->payload, a->len);
    return NULL;
}

static void test_packet_roundtrip(void) {
    int sv[2];
    TEST_ASSERT(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    const char *msg = "hello lan-tasker";
    struct send_arg arg = { sv[1], MSG_ACK, 42, msg, (uint32_t)strlen(msg), -1 };
    pthread_t th;
    pthread_create(&th, NULL, sender_thread, &arg);

    pkt_header_t hdr;
    uint8_t *payload = NULL;
    int rc = recv_packet(sv[0], &hdr, &payload);
    pthread_join(th, NULL);

    TEST_ASSERT_EQ(rc, TRANSPORT_OK);
    TEST_ASSERT_EQ(arg.result, TRANSPORT_OK);
    TEST_ASSERT_EQ(hdr.type, MSG_ACK);
    TEST_ASSERT_EQ(hdr.job_id, 42);
    TEST_ASSERT_EQ(hdr.payload_len, strlen(msg));
    TEST_ASSERT(payload != NULL && memcmp(payload, msg, hdr.payload_len) == 0);

    free(payload);
    close(sv[0]);
    close(sv[1]);
}

static void test_empty_payload(void) {
    int sv[2];
    TEST_ASSERT(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    struct send_arg arg = { sv[1], MSG_HELLO, 7, NULL, 0, -1 };
    pthread_t th;
    pthread_create(&th, NULL, sender_thread, &arg);

    pkt_header_t hdr;
    uint8_t *payload = NULL;
    int rc = recv_packet(sv[0], &hdr, &payload);
    pthread_join(th, NULL);

    TEST_ASSERT_EQ(rc, TRANSPORT_OK);
    TEST_ASSERT_EQ(hdr.type, MSG_HELLO);
    TEST_ASSERT_EQ(hdr.job_id, 7);
    TEST_ASSERT_EQ(hdr.payload_len, 0);
    TEST_ASSERT(payload == NULL);

    close(sv[0]);
    close(sv[1]);
}

static void test_crc_corruption(void) {
    int sv[2];
    TEST_ASSERT(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    /* Build a valid header but flip a payload byte before it's sent */
    pkt_header_t h;
    pkt_header_init(&h, MSG_ACK, 9, 5);
    uint8_t header[PKT_HEADER_SIZE];
    pkt_header_encode(&h, header);

    const char *payload = "hello";
    /* Compute correct CRC */
    uint8_t combined[PKT_HEADER_SIZE + 5];
    memcpy(combined, header, PKT_HEADER_SIZE);
    memcpy(combined + PKT_HEADER_SIZE, payload, 5);
    uint32_t crc = crc32(combined, sizeof(combined));
    pkt_header_set_crc(header, crc);

    /* Send header + deliberately corrupted payload */
    write(sv[1], header, PKT_HEADER_SIZE);
    write(sv[1], "HELLX", 5);

    pkt_header_t out_h;
    uint8_t *out = NULL;
    int rc = recv_packet(sv[0], &out_h, &out);
    TEST_ASSERT_EQ(rc, TRANSPORT_ERR_CRC);
    TEST_ASSERT(out == NULL);

    close(sv[0]);
    close(sv[1]);
}

static void test_file_roundtrip(void) {
    int sv[2];
    TEST_ASSERT(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    const char *src_path = "/tmp/lant_test_src.bin";
    const char *dst_path = "/tmp/lant_test_dst.bin";

    FILE *fp = fopen(src_path, "wb");
    TEST_ASSERT(fp != NULL);
    for (int i = 0; i < CHUNK_SIZE + 1234; i++) {
        fputc((i * 31) & 0xFF, fp);
    }
    fclose(fp);

    pid_t pid = fork();
    if (pid == 0) {
        close(sv[0]);
        int r = send_file(sv[1], 55, src_path);
        _exit(r == TRANSPORT_OK ? 0 : 1);
    }
    close(sv[1]);
    int r = recv_file(sv[0], 55, dst_path);
    int status = 0;
    waitpid(pid, &status, 0);

    TEST_ASSERT_EQ(r, TRANSPORT_OK);
    TEST_ASSERT(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    FILE *a = fopen(src_path, "rb");
    FILE *b = fopen(dst_path, "rb");
    TEST_ASSERT(a && b);
    int ca, cb;
    int same = 1;
    do {
        ca = fgetc(a); cb = fgetc(b);
        if (ca != cb) { same = 0; break; }
    } while (ca != EOF);
    TEST_ASSERT(same);
    fclose(a); fclose(b);

    unlink(src_path);
    unlink(dst_path);
    close(sv[0]);
}

int main(void) {
    RUN_TEST(test_packet_roundtrip);
    RUN_TEST(test_empty_payload);
    RUN_TEST(test_crc_corruption);
    RUN_TEST(test_file_roundtrip);
    TEST_SUMMARY();
}