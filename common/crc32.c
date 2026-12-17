#include "crc32.h"

static uint32_t crc32_table[256];
static int crc32_table_ready = 0;

static void crc32_init_table(void) {
    if (crc32_table_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            if (c & 1) {
                c = 0xEDB88320u ^ (c >> 1);
            } else {
                c >>= 1;
            }
        }
        crc32_table[i] = c;
    }
    crc32_table_ready = 1;
}

uint32_t crc32(const void *data, size_t len) {
    crc32_init_table();
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, header, PKT_HEADER_SIZE);
    if (len > 0 && payload != NULL) {
        crc = crc32_update(crc, payload, len);
    }
    crc = crc32_final(crc);
}