/*
 * shim.h - TEMPORARY stand-ins for M6's common/crc32 and common/taskcfg (M3).
 *
 * NOTE(M6): once common/crc32.c and common/taskcfg.c are merged, replace the
 * two function bodies in shim.c with calls to them (or delete the shim and
 * call them directly from conn.c, beacon.c and clients.c). The srv_ prefix
 * keeps these names from clashing with yours at link time.
 *
 * The server does not use send_packet()/recv_packet() from transport.c: they
 * block, and one slow peer would then stall the whole poll() loop. Framing for
 * non-blocking sockets lives in conn.c.
 */
#ifndef LANTASKER_SHIM_H
#define LANTASKER_SHIM_H

#include <stddef.h>
#include <stdint.h>

/*
 * Standard CRC-32 (IEEE 802.3, same as zlib). Start with crc = 0 and pass the
 * previous return value to continue over another buffer.
 * Check value: "123456789" -> 0xCBF43926. The worker and client must match.
 */
uint32_t srv_crc32(uint32_t crc, const void *buf, size_t len);

/*
 * Minimal task.cfg check: one "KEY = value" (or "KEY: value") per line, blank
 * lines and # comments allowed. CMD must be present and non-empty; Timeout, if
 * present, must be a positive integer. Copies CMD into cmd (truncated to fit,
 * always NUL-terminated). Returns 0 if valid, -1 if not (ERR_BAD_CFG).
 */
int srv_cfg_check(const uint8_t *raw, size_t len, char *cmd, size_t cmd_size);

#endif /* LANTASKER_SHIM_H */
