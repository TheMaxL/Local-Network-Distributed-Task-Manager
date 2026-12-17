#include "test_harness.h"
#include "taskcfg.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *write_cfg(const char *content) {
    static char path[64];
    snprintf(path, sizeof(path), "/tmp/lant_cfg_%d.cfg", (int)getpid());
    FILE *fp = fopen(path, "w");
    fputs(content, fp);
    fclose(fp);
    return path;
}

static void test_basic(void) {
    const char *p = write_cfg("# comment\nCMD=echo hi\nInputs=a.txt,b.txt\nTimeout=10\n");
    taskcfg_t c;
    TEST_ASSERT_EQ(taskcfg_parse(p, &c), 0);
    TEST_ASSERT_EQ(taskcfg_validate(&c), 0);
    TEST_ASSERT(strcmp(c.cmd, "echo hi") == 0);
    TEST_ASSERT_EQ(c.n_inputs, 2);
    TEST_ASSERT(strcmp(c.inputs[0], "a.txt") == 0);
    TEST_ASSERT(strcmp(c.inputs[1], "b.txt") == 0);
    TEST_ASSERT_EQ(c.timeout_s, 10);
    taskcfg_free(&c);
    unlink(p);
}

static void test_missing_cmd(void) {
    const char *p = write_cfg("Inputs=a.txt\n");
    taskcfg_t c;
    TEST_ASSERT_EQ(taskcfg_parse(p, &c), 0);
    TEST_ASSERT_EQ(taskcfg_validate(&c), -1);
    taskcfg_free(&c);
    unlink(p);
}

static void test_default_timeout(void) {
    const char *p = write_cfg("CMD=true\n");
    taskcfg_t c;
    TEST_ASSERT_EQ(taskcfg_parse(p, &c), 0);
    TEST_ASSERT_EQ(c.timeout_s, DEFAULT_TIMEOUT_S);
    taskcfg_free(&c);
    unlink(p);
}

static void test_bad_filename(void) {
    const char *p = write_cfg("CMD=true\nInputs=../evil.txt\n");
    taskcfg_t c;
    TEST_ASSERT_EQ(taskcfg_parse(p, &c), 0);
    TEST_ASSERT_EQ(taskcfg_validate(&c), -1);
    taskcfg_free(&c);
    unlink(p);
}

static void test_timeout_too_large(void) {
    const char *p = write_cfg("CMD=true\nTimeout=99999\n");
    taskcfg_t c;
    TEST_ASSERT_EQ(taskcfg_parse(p, &c), 0);
    TEST_ASSERT_EQ(taskcfg_validate(&c), -1);
    taskcfg_free(&c);
    unlink(p);
}

int main(void) {
    RUN_TEST(test_basic);
    RUN_TEST(test_missing_cmd);
    RUN_TEST(test_default_timeout);
    RUN_TEST(test_bad_filename);
    RUN_TEST(test_timeout_too_large);
    TEST_SUMMARY();
}