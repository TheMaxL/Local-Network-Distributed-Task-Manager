#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

/* Start with 0xFFFFFFFF, call update for each buffer, then final. */
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t crc32_final(uint32_t crc);

/* All of the above for a single buffer. */
uint32_t crc32(const void *data, size_t len);

#endif /* CRC32_H */
