/*
 * test_shim.c - the temporary crc32/taskcfg stand-ins (M3).
 * Delete together with server/shim.c once M6's versions are in.
 */
#include <stdio.h>
#include <string.h>

#include "shim.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

static char cmd[16];

static int check_cfg(const char *s)
{
    return srv_cfg_check((const uint8_t *)s, strlen(s), cmd, sizeof cmd);
}

int main(void)
{
    CHECK(srv_crc32(0, "123456789", 9) == 0xCBF43926u);
    CHECK(srv_crc32(srv_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926u);
    CHECK(srv_crc32(0, "", 0) == 0);

    CHECK(check_cfg("CMD=echo a=b\n") == 0 && strcmp(cmd, "echo a=b") == 0);
    CHECK(check_cfg("# note\r\n\r\n CMD : ls \r\nInputs=a,b\nTimeout = 5") == 0 &&
          strcmp(cmd, "ls") == 0);
    CHECK(check_cfg("CMD=a very long command line\n") == 0 &&
          strcmp(cmd, "a very long com") == 0);

    CHECK(check_cfg("") == -1);
    CHECK(check_cfg("Timeout=5\n") == -1);
    CHECK(check_cfg("CMD=\n") == -1);
    CHECK(check_cfg("CMD=ls\nnonsense\n") == -1);
    CHECK(check_cfg("CMD=ls\nTimeout=0\n") == -1);
    CHECK(check_cfg("CMD=ls\nTimeout=-1\n") == -1);
    CHECK(check_cfg("CMD=ls\nTimeout=9999999999\n") == -1);
    CHECK(srv_cfg_check((const uint8_t *)"CMD=l\0s", 7, cmd, sizeof cmd) == -1);

    if (failures == 0)
        printf("test_shim: ok\n");
    return failures != 0;
}
