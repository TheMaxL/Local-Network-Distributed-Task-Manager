/*
 * shim.h - TEMPORARY stand-ins for M6's common/crc32, common/transport and
 * common/taskcfg (M4, worker only).
 *
 * NOTE(M6 merge): once common/crc32.c, transport.c and taskcfg.c are on main,
 * replace the wrk_* calls with the real ones (crc32, tcp_connect,
 * send_packet, recv_packet, taskcfg_*) and delete shim.c / shim.h.
 * The wrk_ prefix keeps these names from clashing with M6's at link time.
 *
 * Return codes mirror M6's transport.h (TRANSPORT_OK, TRANSPORT_ERR_*).
 */
#ifndef LANTASKER_WORKER_SHIM_H
#define LANTASKER_WORKER_SHIM_H

#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#define WRK_OK          0
#define WRK_ERR        -1
#define WRK_ERR_CRC    -2
#define WRK_ERR_CLOSED -3
#define WRK_ERR_TOOBIG -4
#define WRK_ERR_IO     -5

/*
 * Standard CRC-32 (IEEE 802.3, same as zlib). Start with crc = 0 and pass
 * the previous return value to continue. "123456789" -> 0xCBF43926.
 */
uint32_t wrk_crc32(uint32_t crc, const void *buf, size_t len);

/* Loop until all bytes are sent / received. */
int wrk_send_all(int fd, const void *buf, size_t len);
int wrk_recv_all(int fd, void *buf, size_t len);

/* Returns a connected TCP socket, or WRK_ERR. */
int wrk_tcp_connect(const char *ip, uint16_t port);

/* Send one framed packet (header + payload, CRC filled in). */
int wrk_send_packet(int fd, uint8_t type, uint32_t job_id,
                    const void *payload, uint32_t len);

/*
 * Receive one framed packet and verify its CRC. On WRK_OK the caller must
 * free(*payload_out), which is NULL when the payload is empty.
 */
int wrk_recv_packet(int fd, pkt_header_t *h, uint8_t **payload_out);

/*
 * Check a whole packet that is already in memory (a UDP datagram):
 * header sanity, exact length and CRC. Returns WRK_OK or WRK_ERR*.
 */
int wrk_packet_check(const uint8_t *raw, size_t len, pkt_header_t *h);

/* Parsed task.cfg: only what the worker needs. */
typedef struct {
    char cmd[MAX_CFG_SIZE + 1];
    int  timeout_s;
} wrk_cfg_t;

/*
 * Parse task.cfg: one "KEY = value" (or "KEY: value") per line; blank lines
 * and # comments allowed; keys are case-insensitive. CMD is required;
 * Timeout, if present, must be a positive integer (default
 * DEFAULT_TIMEOUT_S). Inputs is ignored here (the files arrive separately).
 * Returns 0 on success, -1 if invalid.
 */
int wrk_cfg_parse(const uint8_t *raw, size_t len, wrk_cfg_t *out);

#endif /* LANTASKER_WORKER_SHIM_H */
