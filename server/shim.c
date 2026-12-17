/*
 * shim.c - TEMPORARY stand-ins for M6's crc32 and taskcfg (M3). See shim.h.
 */
#include "shim.h"

#include <string.h>

uint32_t srv_crc32(uint32_t crc, const void *buf, size_t len)
{
    static uint32_t table[256];
    static int ready;
    const uint8_t *p = buf;

    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;

            for (int k = 0; k < 8; k++)
                c = (c & 1u) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
            table[i] = c;
        }
        ready = 1;
    }

    crc = ~crc;
    while (len-- > 0)
        crc = table[(crc ^ *p++) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

static int is_blank(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static int key_is(const uint8_t *key, size_t len, const char *want)
{
    return len == strlen(want) && memcmp(key, want, len) == 0;
}

static int timeout_ok(const uint8_t *v, size_t len)
{
    uint32_t n = 0;

    if (len == 0 || len > 9) /* 9 digits always fit in an int32 */
        return 0;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9')
            return 0;
        n = n * 10 + (uint32_t)(v[i] - '0');
    }
    return n > 0;
}

int srv_cfg_check(const uint8_t *raw, size_t len, char *cmd, size_t cmd_size)
{
    size_t pos = 0;
    int have_cmd = 0;

    if (cmd_size == 0 || (len > 0 && memchr(raw, 0, len)))
        return -1;
    cmd[0] = '\0';

    while (pos < len) {
        size_t end = pos, key, key_end, val, val_end;

        while (end < len && raw[end] != '\n')
            end++;
        key = pos;
        val_end = end;
        pos = end + 1;

        while (key < val_end && is_blank(raw[key]))
            key++;
        while (val_end > key && is_blank(raw[val_end - 1]))
            val_end--;
        if (key == val_end || raw[key] == '#')
            continue;

        key_end = key;
        while (key_end < val_end && raw[key_end] != '=' && raw[key_end] != ':')
            key_end++;
        if (key_end == val_end)
            return -1; /* no separator */
        val = key_end + 1;
        while (key_end > key && is_blank(raw[key_end - 1]))
            key_end--;
        while (val < val_end && is_blank(raw[val]))
            val++;

        if (key_is(raw + key, key_end - key, "CMD")) {
            size_t n = val_end - val;

            if (n == 0)
                return -1;
            if (n > cmd_size - 1)
                n = cmd_size - 1;
            memcpy(cmd, raw + val, n);
            cmd[n] = '\0';
            have_cmd = 1;
        } else if (key_is(raw + key, key_end - key, "Timeout")) {
            if (!timeout_ok(raw + val, val_end - val))
                return -1;
        }
        /* Inputs and unknown keys are left to M6's real parser. */
    }
    return have_cmd ? 0 : -1;
}
