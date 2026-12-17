#ifndef TRANSPORT_H
#define TRANSPORT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "protocol.h"
#include "config.h"

/* Return codes for transport functions */
#define TRANSPORT_OK          0
#define TRANSPORT_ERR        -1
#define TRANSPORT_ERR_CRC    -2
#define TRANSPORT_ERR_CLOSED -3
#define TRANSPORT_ERR_TOOBIG -4
#define TRANSPORT_ERR_IO     -5

/* --- Socket setup --- */
int tcp_listen(uint16_t port, int backlog);
int tcp_connect(const char *ip, uint16_t port);
int tcp_accept(int listen_fd, char *peer_ip_out, size_t peer_ip_len);

int udp_open_broadcast(uint16_t port);
int udp_open_listen(uint16_t port);
int udp_send_broadcast(int fd, uint16_t port, const void *buf, size_t len);
ssize_t udp_recv(int fd, void *buf, size_t len);

int set_nonblocking(int fd);

/* --- Low-level full-buffer TCP helpers --- */
int send_all(int fd, const void *buf, size_t len);
int recv_all(int fd, void *buf, size_t len);

/*
 * --- Framed packet I/O (protocol.h 16-byte header) ---
 *
 * send_packet:
 *   Builds header (magic, version, type, job_id, payload_len, crc32=0),
 *   computes CRC32 over the 16-byte encoded header + payload,
 *   stores CRC in header, and sends header + payload.
 *
 * recv_packet:
 *   Reads 16-byte header, validates magic/version/payload_len, reads
 *   payload, recomputes CRC32 over header (crc field zeroed) + payload,
 *   compares to header.crc32.
 *
 *   On success: *hdr_out is filled, *payload_out is malloc'd (or NULL if
 *               payload_len == 0), returns TRANSPORT_OK.
 *   On failure: returns TRANSPORT_ERR_*; caller should close connection
 *               on ERR_BAD_MAGIC / ERR_BAD_VERSION / ERR_CLOSED.
 */
int send_packet(int fd, uint8_t type, uint32_t job_id,
                const void *payload, uint32_t len);

int recv_packet(int fd, pkt_header_t *hdr_out,
                uint8_t **payload_out);

/*
 * --- Chunked file transfer using MSG_FILE_BEGIN + MSG_FILE_DATA ---
 *
 * Wire behavior:
 *   MSG_FILE_BEGIN payload:
 *       u32 file_size
 *       u16 name_len  +  name bytes (no NUL)
 *   followed by zero or more MSG_FILE_DATA packets, each with
 *   payload_len <= CHUNK_SIZE, all carrying the same job_id.
 *   Transfer ends when total bytes sent == file_size.
 *
 * send_file:
 *   Sends FILE_BEGIN then DATA chunks for the named file.
 *   The filename sent on the wire is basename(path).
 *
 * recv_file:
 *   Reads FILE_BEGIN, then DATA chunks until file_size bytes received,
 *   writing to out_path. Rejects unexpected message types.
 */
int send_file(int fd, uint32_t job_id, const char *path);
int recv_file(int fd, uint32_t expected_job_id, const char *out_path);

/*
 * Helper: read the next packet, verify it belongs to expected_job_id
 * and has expected type; if not, returns TRANSPORT_ERR (caller may
 * inspect hdr_out for details).
 */
int recv_packet_expect(int fd, uint8_t expected_type, uint32_t expected_job_id,
                       pkt_header_t *hdr_out, uint8_t **payload_out);

#endif /* TRANSPORT_H */