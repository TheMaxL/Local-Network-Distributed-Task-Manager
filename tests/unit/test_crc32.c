#include "test_harness.h"
#include "crc32.h"

#include <string.h>

static void test_known_vector(void) {
    const char *s = "123456789";
    TEST_ASSERT_EQ(crc32(s, strlen(s)), 0xCBF43926u);
}

static void test_empty(void) {
    TEST_ASSERT_EQ(crc32("", 0), 0x00000000u);
}

static void test_different_inputs(void) {
    uint32_t a = crc32("hello", 5);
    uint32_t b = crc32("world", 5);
    TEST_ASSERT(a != b);
}

static void test_single_bit_flip(void) {
    unsigned char buf[16];
    memset(buf, 0xAA, sizeof(buf));
    uint32_t c1 = crc32(buf, sizeof(buf));
    buf[7] ^= 0x01;
    uint32_t c2 = crc32(buf, sizeof(buf));
    TEST_ASSERT(c1 != c2);
}

int main(void) {
    RUN_TEST(test_known_vector);
    RUN_TEST(test_empty);
    RUN_TEST(test_different_inputs);
    RUN_TEST(test_single_bit_flip);
    TEST_SUMMARY();
}