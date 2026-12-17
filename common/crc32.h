#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

/*
 * Standard IEEE 802.3 CRC32 (polynomial 0xEDB88320).
 * crc32("123456789", 9) == 0xCBF43926u.
 */
uint32_t crc32(const void *data, size_t len);

/*
 * Incremental API:
 *   uint32_t crc = 0xFFFFFFFFu;
 *   crc = crc32_update(crc, part1, len1);
 *   crc = crc32_update(crc, part2, len2);
 *   uint32_t final = crc32_final(crc);
 */
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t crc32_final(uint32_t crc);

#endif /* CRC32_H */