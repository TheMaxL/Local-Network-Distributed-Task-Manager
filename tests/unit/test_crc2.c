/*
 * test_crc2.c - unit tests for common/crc32.c (M6).
 */
#include "test_harness.h"

#include "crc32.h"

/* The standard check value for CRC-32; zlib and the server agree on it. */
static void test_known_value(void)
{
    TEST_ASSERT_EQ(crc32("123456789", 9), 0xCBF43926u);
}

static void test_empty(void)
{
    TEST_ASSERT_EQ(crc32("", 0), 0);
}

/* send_packet() feeds the header and the payload in separately. */
static void test_in_two_parts(void)
{
    uint32_t checksum = 0xFFFFFFFFu;

    checksum = crc32_update(checksum, "1234", 4);
    checksum = crc32_update(checksum, "56789", 5);
    TEST_ASSERT_EQ(crc32_final(checksum), 0xCBF43926u);
}

int main(void)
{
    RUN_TEST(test_known_value);
    RUN_TEST(test_empty);
    RUN_TEST(test_in_two_parts);
    TEST_SUMMARY();
}
