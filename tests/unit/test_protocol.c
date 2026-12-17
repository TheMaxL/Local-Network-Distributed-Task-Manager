/*
 * test_protocol.c - checks the wire header and byte-order helpers in
 * common/protocol.h. CRC tests live with crc32.c (M6).
 */
#include <stdio.h>
#include <string.h>

#include "protocol.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

static void test_byte_order(void)
{
    uint8_t b[4];

    put_u16(b, 0x1234);
    CHECK(b[0] == 0x12 && b[1] == 0x34);
    CHECK(get_u16(b) == 0x1234);

    put_u32(b, 0xDEADBEEFu);
    CHECK(b[0] == 0xDE && b[1] == 0xAD && b[2] == 0xBE && b[3] == 0xEF);
    CHECK(get_u32(b) == 0xDEADBEEFu);

    put_i32(b, -1);
    CHECK(b[0] == 0xFF && b[3] == 0xFF);
    CHECK(get_i32(b) == -1);

    put_i32(b, TIMEOUT_EXIT_CODE);
    CHECK(get_i32(b) == TIMEOUT_EXIT_CODE);

    put_i32(b, INT32_MIN);
    CHECK(get_i32(b) == INT32_MIN);
}

static void test_header_layout(void)
{
    pkt_header_t h;
    uint8_t buf[PKT_HEADER_SIZE];
    static const uint8_t expected[PKT_HEADER_SIZE] = {
        0x4C, 0x54,             /* magic "LT" */
        0x01,                   /* version */
        0x30,                   /* JOB_ASSIGN */
        0x00, 0x00, 0x01, 0x02, /* job_id 258 */
        0x00, 0x00, 0x80, 0x00, /* payload_len 32768 */
        0xAA, 0xBB, 0xCC, 0xDD  /* crc32 */
    };

    pkt_header_init(&h, MSG_JOB_ASSIGN, 258, 32768);
    pkt_header_encode(&h, buf);
    pkt_header_set_crc(buf, 0xAABBCCDDu);
    CHECK(memcmp(buf, expected, sizeof buf) == 0);
}

static void test_header_roundtrip(void)
{
    pkt_header_t in, out;
    uint8_t buf[PKT_HEADER_SIZE];

    pkt_header_init(&in, MSG_JOB_RESULT, 0xCAFEF00Du, MAX_PAYLOAD);
    in.crc32 = 0x01020304u;
    pkt_header_encode(&in, buf);

    CHECK(pkt_header_decode(buf, &out) == ERR_NONE);
    CHECK(out.magic == PROTO_MAGIC);
    CHECK(out.version == PROTO_VERSION);
    CHECK(out.type == MSG_JOB_RESULT);
    CHECK(out.job_id == 0xCAFEF00Du);
    CHECK(out.payload_len == MAX_PAYLOAD);
    CHECK(out.crc32 == 0x01020304u);
}

static void test_header_rejects(void)
{
    pkt_header_t h, out;
    uint8_t buf[PKT_HEADER_SIZE];

    pkt_header_init(&h, MSG_HELLO, 0, 10);
    pkt_header_encode(&h, buf);
    buf[0] ^= 0xFF;
    CHECK(pkt_header_decode(buf, &out) == ERR_BAD_MAGIC);

    pkt_header_encode(&h, buf);
    buf[2] = PROTO_VERSION + 1;
    CHECK(pkt_header_decode(buf, &out) == ERR_BAD_VERSION);

    pkt_header_init(&h, MSG_HELLO, 0, (uint32_t)MAX_PAYLOAD + 1u);
    pkt_header_encode(&h, buf);
    CHECK(pkt_header_decode(buf, &out) == ERR_TOO_LARGE);
}

static void test_names(void)
{
    CHECK(strcmp(proto_type_name(MSG_JOB_ASSIGN), "JOB_ASSIGN") == 0);
    CHECK(strcmp(proto_type_name(MSG_FILE_DATA), "FILE_DATA") == 0);
    CHECK(strcmp(proto_type_name(0xEE), "UNKNOWN") == 0);
    CHECK(strcmp(proto_state_name(JOB_ASSIGNED), "ASSIGNED") == 0);
    CHECK(strcmp(proto_state_name(JOB_RUNNING), "RUNNING") == 0);
    CHECK(strcmp(proto_error_name(ERR_SERVER_FULL), "SERVER_FULL") == 0);
    CHECK(proto_type_known(MSG_SERVER_HERE));
    CHECK(proto_type_known(MSG_JOB_STARTED));
    CHECK(!proto_type_known(0x51)); /* unassigned id */
    CHECK(!proto_type_known(0x60)); /* unassigned id */
    CHECK(proto_state_is_final(JOB_CANCELLED));
    CHECK(!proto_state_is_final(JOB_ASSIGNED));
    CHECK(!proto_state_is_final(JOB_RUNNING));
}

int main(void)
{
    test_byte_order();
    test_header_layout();
    test_header_roundtrip();
    test_header_rejects();
    test_names();

    if (failures) {
        fprintf(stderr, "test_protocol: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_protocol: ok\n");
    return 0;
}
