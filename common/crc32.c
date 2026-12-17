#include "crc32.h"

static uint32_t crc32_table[256];
static int crc32_table_ready = 0;

static void crc32_init_table(void) {
    if (crc32_table_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        crc32_table[i] = c;
    }
    crc32_table_ready = 1;
}

uint32_t crc32_update(uint32_t crc, const void *data, size_t len) {
    crc32_init_table();
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        crc = crc32_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

uint32_t crc32_final(uint32_t crc) {
    return crc ^ 0xFFFFFFFFu;
}

uint32_t crc32(const void *data, size_t len) {
    uint32_t crc = crc32_update(0xFFFFFFFFu, data, len);
    return crc32_final(crc);
}